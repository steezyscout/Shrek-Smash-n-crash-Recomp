"""Patch for sharing the mod (docs/PATCHER_PLAN.md): the player's own PAL disc + a small .snpatch -> a modded .iso.

  python devtools/modpatch.py make  <original.iso> <mod folder (G4IP52_mod)> <out.snpatch>
  python devtools/modpatch.py apply <original.iso> <patch.snpatch> [out.iso]
  python devtools/modpatch.py check <modded.iso> <mod folder>          every pack file + the DOL equal the mod's

Patch = b'SNCPATCH' + u32 version + u32 manifest length + manifest (JSON) + LZMA(blobs). It holds no original game
data: new files are stored as copy/insert deltas against the player's original files (or as their own content), the
DOL as a delta against the original DOL, plus the new Packfile.dat table.
The modded disc keeps the original size: the new DOL and Packfile.dat go into the empty gap after the FST, the old
Packfile.dat area is zeroed, the header (+0x420) and the FST entry point at the new copies.
"""
import hashlib
import json
import lzma
import os
import shutil
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gcdisc                  # noqa: E402

MAGIC, VERSION = b'SNCPATCH', 1
ALIGN = 0x8000


def sha1(b):
    return hashlib.sha1(b).hexdigest()


def _al(x, a):
    return (x + a - 1) // a * a


# ---------------- read-only pack access (a Packfile.dat inside a disc or a file) ----------------

class RPak:
    """Packfile.dat reader over (file object, base offset) (devtools/pak.py has the format)."""

    def __init__(self, f, base=0):
        self.f, self.base = f, base
        f.seek(base)
        head = f.read(12)
        assert head[:4] == b'PAK\0', 'not a Packfile'
        tsize = struct.unpack_from('<I', head, 4)[0]
        f.seek(base)
        self.table = f.read(max(0xF000, (tsize + 0x7FF) & ~0x7FF))
        t = self.table
        u = lambda o: struct.unpack_from('<I', t, o)[0]
        self.files = {}
        d = u(8)
        while d:
            dname = t[d + 8:t.index(b'\0', d + 8)].decode('latin1')
            e = u(d + 4)
            while e:
                nxt, size, flag, slot = struct.unpack_from('<4I', t, e)
                name = t[e + 16:t.index(b'\0', e + 16)].decode('latin1')
                self.files[dname + '/' + name] = (e, size, flag, slot)
                e = nxt
            d = u(d)

    def copies(self, p):
        e, size, flag, slot = self.files[p]
        return [struct.unpack_from('<I', self.table, slot + 4 * k)[0] for k in range(flag)]

    def stored(self, p):
        e, size, flag, slot = self.files[p]
        self.f.seek(self.base + self.copies(p)[0])
        return self.f.read(size)

    def get(self, p):
        d = self.stored(p)
        return zlib.decompress(d[8:]) if d[:4] == b'!CMP' else d


# ---------------- delta (copy / insert) ----------------

def delta(base, target, block=32):
    """Copy/insert operations rebuilding `target` from `base`: b'C' u32 offset u32 length / b'I' u32 length data."""
    idx = {}
    for i in range(0, len(base) - block + 1, block):
        idx.setdefault(base[i:i + block], i)
    out = bytearray()
    i, ins = 0, 0
    n = len(target)
    while i <= n - block:
        j = idx.get(target[i:i + block])
        if j is None:
            i += 1
            continue
        s, b0 = i, j                                   # extend back into the pending insert, then forward
        while s > ins and b0 > 0 and target[s - 1] == base[b0 - 1]:
            s -= 1
            b0 -= 1
        e, b1 = i + block, j + block
        while e < n and b1 < len(base):
            k = min(4096, n - e, len(base) - b1)
            if target[e:e + k] == base[b1:b1 + k]:
                e += k
                b1 += k
                continue
            while e < n and b1 < len(base) and target[e] == base[b1]:
                e += 1
                b1 += 1
            break
        if s > ins:
            out += b'I' + struct.pack('<I', s - ins) + target[ins:s]
        out += b'C' + struct.pack('<II', b0, e - s)
        i = ins = e
    if ins < n:
        out += b'I' + struct.pack('<I', n - ins) + target[ins:]
    return bytes(out)


def undelta(base, ops):
    out = bytearray()
    p = 0
    while p < len(ops):
        t = ops[p:p + 1]
        if t == b'C':
            o, ln = struct.unpack_from('<II', ops, p + 1)
            out += base[o:o + ln]
            p += 9
        else:
            ln = struct.unpack_from('<I', ops, p + 1)[0]
            out += ops[p + 5:p + 5 + ln]
            p += 5 + ln
    return bytes(out)


def _cmp(data):
    return b'!CMP' + struct.pack('<I', len(data)) + zlib.compress(data, 9)


def _base_candidates(path):
    out = [path]
    for lid in ('r25_custom', 'r26_testmap'):
        if lid in path:
            out.append(path.replace(lid, 'r04_suburbs'))
    return out


# ---------------- make ----------------

def make(iso, mod_dir, out_path):
    disc = gcdisc.Disc(iso)
    assert disc.gameid == 'G4IP52', disc.gameid
    _, poff, psize = disc.file('Packfile.dat')
    O = RPak(disc.f, poff)
    orig_dol = disc.read(disc.dol_off, disc.dol_len)
    mf = open(os.path.join(mod_dir, 'files', 'Packfile.dat'), 'rb')
    M = RPak(mf)
    tlen = len(M.table)
    # the compact pack: the mod's table, the original data after it, the live new data appended
    disc.f.seek(poff + tlen)
    table = bytearray(M.table)
    # original stored data by content (for files that only moved, e.g. mus_credits.fsb), beyond the new table
    orig_by_hash = {}
    for p in O.files:
        offs = O.copies(p)
        orig_by_hash.setdefault(sha1(O.stored(p)), (p, offs[0], O.files[p][1]))
    tail, placed, at = [], {}, _al(psize, 32)
    for p in sorted(M.files):
        e, size, flag, slot = M.files[p]
        offs = M.copies(p)
        for k, o in enumerate(offs):
            if o < psize:
                continue
            mf.seek(o)
            X = mf.read(size)
            h = sha1(X)
            hit = orig_by_hash.get(h)
            if hit and hit[1] >= tlen:                 # identical to original data still in place
                struct.pack_into('<I', table, slot + 4 * k, hit[1])
                continue
            if o in placed:
                struct.pack_into('<I', table, slot + 4 * k, placed[o])
                continue
            rec = dict(path=p, off=at, stored_len=size)
            if hit:                                    # moved original data (copied from the player's disc)
                rec.update(recipe='orig', src=hit[1], src_len=hit[2])
            else:
                cmp_ok = X[:4] == b'!CMP' and _cmp(zlib.decompress(X[8:])) == X
                content = zlib.decompress(X[8:]) if cmp_ok else X
                rec.update(cmp=cmp_ok, sha1=sha1(content), size=len(content))
                best = None
                for b in _base_candidates(p):
                    if b in O.files:
                        base = O.get(b) if cmp_ok else O.stored(b)
                        ops = delta(base, content)
                        if best is None or len(ops) < len(best[1]):
                            best = (b, ops)
                if best and len(best[1]) < 0.9 * len(content):
                    rec.update(recipe='delta', base=best[0], data=best[1])
                else:
                    rec.update(recipe='raw', data=content)
            tail.append(rec)
            placed[o] = at
            struct.pack_into('<I', table, slot + 4 * k, at)
            at = _al(at + size, 32)
            print('  %-55s %-5s %9d -> %8d' % (p, rec['recipe'], size, len(rec.get('data', b''))), flush=True)
    total = at
    # blobs: table, per-file data, DOL delta
    blobs = bytearray()

    def blob(b):
        s = len(blobs)
        blobs.extend(b)
        return [s, len(b)]
    mod_dol = open(os.path.join(mod_dir, 'sys', 'main.dol'), 'rb').read()
    man = dict(version=VERSION, game='G4IP52', disc_size=os.path.getsize(iso),
               orig=dict(pack_size=psize, pack_sha1=_sha1_region(disc.f, poff, psize), dol_sha1=sha1(orig_dol),
                         dol_size=len(orig_dol)),
               pack=dict(size=total, table=blob(bytes(table)), table_len=tlen, tail=[]),
               dol=dict(size=len(mod_dol), sha1=sha1(mod_dol), delta=blob(delta(orig_dol, mod_dol))))
    for r in tail:
        r = dict(r)
        if 'data' in r:
            r['blob'] = blob(r.pop('data'))
        man['pack']['tail'].append(r)
    payload = lzma.compress(bytes(blobs), preset=9 | lzma.PRESET_EXTREME)
    mj = json.dumps(man).encode()
    with open(out_path, 'wb') as f:
        f.write(MAGIC + struct.pack('<II', VERSION, len(mj)) + mj + payload)
    print('patch %s: %d bytes (%d tail files, pack %d bytes)' % (out_path, os.path.getsize(out_path), len(tail),
                                                                total))


def _sha1_region(f, off, n, chunk=1 << 22):
    h = hashlib.sha1()
    f.seek(off)
    while n > 0:
        b = f.read(min(chunk, n))
        h.update(b)
        n -= len(b)
    return h.hexdigest()


# ---------------- apply ----------------

def read_patch(path_or_bytes):
    d = open(path_or_bytes, 'rb').read() if isinstance(path_or_bytes, str) else path_or_bytes
    assert d[:8] == MAGIC, 'not a SnC mod patch'
    ver, mlen = struct.unpack_from('<II', d, 8)
    man = json.loads(d[16:16 + mlen])
    blobs = lzma.decompress(d[16 + mlen:])
    return man, blobs


def apply(iso, patch, out=None, log=print):
    man, blobs = read_patch(patch)
    B = lambda r: blobs[r[0]:r[0] + r[1]]
    log('checking the disc...')
    if os.path.getsize(iso) != man['disc_size']:
        raise SystemExit('This is not the expected disc image (size %d, expected %d: the PAL GameCube disc '
                         'G4IP52, a full 1.36 GiB .iso).' % (os.path.getsize(iso), man['disc_size']))
    disc = gcdisc.Disc(iso)
    if disc.gameid != man['game']:
        raise SystemExit('Wrong game: %s (needs %s, the PAL version).' % (disc.gameid, man['game']))
    pidx, poff, psize = disc.file('Packfile.dat')
    if psize != man['orig']['pack_size'] or _sha1_region(disc.f, poff, psize) != man['orig']['pack_sha1']:
        raise SystemExit('Packfile.dat on this disc is not the original one (modified or a different revision).')
    orig_dol = disc.read(disc.dol_off, disc.dol_len)
    if sha1(orig_dol) != man['orig']['dol_sha1']:
        raise SystemExit('The game code (main.dol) on this disc is not the original one.')
    O = RPak(disc.f, poff)
    # the new DOL
    dol = undelta(orig_dol, B(man['dol']['delta']))
    if sha1(dol) != man['dol']['sha1']:
        raise SystemExit('Internal error: rebuilt game code does not match.')
    # where things go: the gap after the FST, before the first file
    first = min(off for _, p, isdir, off, size in disc.entries if not isdir and p != 'Packfile.dat')
    dol_at = _al(disc.fst_off + disc.fst_size, ALIGN)
    pack_at = _al(dol_at + len(dol), ALIGN)
    if pack_at + man['pack']['size'] > first:
        raise SystemExit('Internal error: no room for the new Packfile.dat.')
    out = out or os.path.splitext(iso)[0] + ' (SnC mod).iso'
    log('copying the disc to %s...' % out)
    shutil.copyfile(iso, out)
    tail_by_off = {}
    with open(out, 'r+b') as f:
        f.seek(dol_at)
        f.write(dol)
        log('writing Packfile.dat...')
        table = B(man['pack']['table'])
        f.seek(pack_at)
        f.write(table)
        # the original pack data after the table
        disc.f.seek(poff + len(table))
        left = psize - len(table)
        while left > 0:
            chunk = disc.f.read(min(1 << 22, left))
            f.write(chunk)
            left -= len(chunk)
        for r in man['pack']['tail']:
            if r['recipe'] == 'orig':
                disc.f.seek(poff + r['src'])
                stored = disc.f.read(r['src_len'])
            else:
                if r['recipe'] == 'raw':
                    content = B(r['blob'])
                else:
                    base = O.get(r['base']) if r['cmp'] else O.stored(r['base'])
                    content = undelta(base, B(r['blob']))
                if sha1(content) != r['sha1']:
                    raise SystemExit('Internal error: rebuilt %s does not match.' % r['path'])
                stored = _cmp(content) if r['cmp'] else content
            f.seek(pack_at + r['off'])
            f.write(stored)
            tail_by_off[r['off']] = len(stored)
        end = pack_at + man['pack']['size']
        f.seek(0, 2)
        # sizes of re-compressed files can differ by zlib version: the table says what the game reads
        tab = bytearray(table)
        u = lambda o: struct.unpack_from('<I', tab, o)[0]
        d = u(8)
        while d:
            e = u(d + 4)
            while e:
                nxt, size, flag, slot = struct.unpack_from('<4I', tab, e)
                o = u(slot)
                if o in tail_by_off and tail_by_off[o] != size:
                    struct.pack_into('<I', tab, e + 4, tail_by_off[o])
                e = nxt
            d = u(d)
        if bytes(tab) != table:
            f.seek(pack_at)
            f.write(tab)
        # header and FST
        f.seek(0x420)
        f.write(struct.pack('>I', dol_at))
        f.seek(disc.fst_off + 12 * pidx + 4)
        f.write(struct.pack('>II', pack_at, man['pack']['size']))
        # zero the old Packfile.dat area
        log('cleaning up...')
        f.seek(poff)
        left = psize
        z = bytes(1 << 22)
        while left > 0:
            n = min(len(z), left)
            f.write(z[:n])
            left -= n
        assert end <= first
    verify(out, man, blobs, log)
    log('done: %s' % out)
    return out


def verify(path, man, blobs, log=print):
    log('verifying...')
    d = gcdisc.Disc(path)
    dol = d.read(d.dol_off, d.dol_len)
    if sha1(dol) != man['dol']['sha1']:
        raise SystemExit('Verification failed: game code')
    _, poff, psize = d.file('Packfile.dat')
    P = RPak(d.f, poff)
    for r in man['pack']['tail']:
        if 'sha1' in r and sha1(P.get(r['path'])) != r['sha1']:
            raise SystemExit('Verification failed: %s' % r['path'])
    log('verified: game code and %d new files OK' % len(man['pack']['tail']))


def check(iso, mod_dir):
    d = gcdisc.Disc(iso)
    _, poff, psize = d.file('Packfile.dat')
    P = RPak(d.f, poff)
    M = RPak(open(os.path.join(mod_dir, 'files', 'Packfile.dat'), 'rb'))
    assert sorted(P.files) == sorted(M.files), 'file lists differ'
    bad = [p for p in M.files if P.get(p) != M.get(p)]
    dol_ok = d.read(d.dol_off, d.dol_len) == open(os.path.join(mod_dir, 'sys', 'main.dol'), 'rb').read()[:d.dol_len]
    print('%d files, %d differ; DOL %s' % (len(M.files), len(bad), 'identical' if dol_ok else 'DIFFERS'), bad[:5])


if __name__ == '__main__':
    a = sys.argv[1:]
    {'make': lambda: make(a[1], a[2], a[3]), 'apply': lambda: apply(a[1], a[2], a[3] if len(a) > 3 else None),
     'check': lambda: check(a[1], a[2])}[a[0]]()
