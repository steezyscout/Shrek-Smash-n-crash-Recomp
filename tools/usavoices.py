"""EU + USA voice lines together (2026-12-11): the USA disc's voice recordings that the EU (PAL) disc lacks, put into
the EU English banks from the player's own USA disc, so the game alternates between both versions' lines.

The game builds each character's voice choices from the recordings its sound descriptor
(common/audio/<character>.sounddescriptor) names that EXIST in the character's bank
(gcn/audio/<language>/playersfx<name>.fsb); a name with no recording is left out. The EU descriptors already name
almost every USA line, but the EU English banks dropped some recordings (e.g. Shrek's second "going fast" line
e_shrek_sounds_e_03.wav: USA alternates e_01 / e_03, EU only had e_01) and recorded other takes of some lines.
  - a USA recording whose name the EU bank lacks: added to the bank as it is (the descriptor picks it up);
  - a USA take of a line the EU bank has under the same name but with a different length (another performance):
    added as <name>u.wav, and the EU descriptor lists it next to the EU one wherever that one is named;
  - same name and same length: the same line (only encoded differently, e.g. Fiona's USA bank is PCM): the EU one.
The game's own pick (sound script op 5, "one of n, not the last") then alternates EU and USA lines.
Only voice recordings (e_*), only English (the French and German banks are other actors).

  python tools/usavoices.py import <USA disc.iso> [<game folder>]     (once; default game folder: snc_pc/game)
      writes <game folder>/usa_voices/: one <bank>__<name>.bin per recording (u32 header bytes, u32 data bytes, the
      FSB3 sample header, its data) and list.txt ('add <bank> <name> <file>', 'desc <descriptor> <EU name> <USA
      name>'). Nothing on either disc is changed; the files stay on this PC (never in a release: they are the USA
      disc's).
  packbuild.py then calls install(): the recordings go to the end of the EU English banks in the overlay (the base
  game's sound numbers do not move; banks stay stored raw: the sound library reads them straight from the pack)
  and the descriptors get their extra names. The port rebuilds the overlay when usa_voices/ changes (mods.c).

FSB3 (as the GameCube banks have it): 'FSB3', u32 samples, u32 sample header bytes, u32 data bytes, u32 version
(0x30001), u32 mode; then one header per sample (u16 size, name[30], u32 length in samples, u32 data bytes, loop
start/end, u32 mode, u32 rate, ..., for GC ADPCM the DSP coefficients); then the samples' data back to back.
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..'))
GAME_DIR = os.path.join(SNC, 'game')
SUB = 'usa_voices'

# character descriptor -> its English bank
CHARS = {'donkey': 'donkey', 'fiona': 'fiona', 'gingerbreadman': 'ginger', 'goldilocks': 'glocks',
         'humptydumpty': 'humpty', 'pinocchio': 'pinocchio', 'princecharming': 'charming', 'pussinboots': 'puss',
         'redridinghood': 'red', 'shrek': 'shrek', 'thelonious': 'thelonious', 'threelittlepigs': 'pigs'}


def fsb_split(d):
    if d[:4] != b'FSB3':
        raise ValueError('not an FSB3 bank')
    n, shsize, dsize, ver, mode = struct.unpack_from('<5I', d, 4)
    o, at, out = 24, 24 + shsize, []
    for _ in range(n):
        sz = struct.unpack_from('<H', d, o)[0]
        name = d[o + 2:o + 32].split(b'\0')[0].decode('latin1')
        clen = struct.unpack_from('<I', d, o + 36)[0]
        out.append((name, d[o:o + sz], d[at:at + clen]))
        o += sz
        at += clen
    return ver, mode, out


def fsb_join(ver, mode, samples):
    heads = b''.join(h for _, h, _ in samples)
    data = b''.join(x for _, _, x in samples)
    d = b'FSB3' + struct.pack('<5I', len(samples), len(heads), len(data), ver, mode) + heads + data
    return d + b'\0' * (-len(d) % 32)


def desc_names(text):
    """Recording names the descriptor uses (lines that are not comments)."""
    out = set()
    for ln in text.split('\n'):
        s = ln.strip()
        if not s.startswith('//'):
            out.update(re.findall(r'"([^"]+\.wav)"', s))
    return out


def renamed(head, name):
    b = name.encode('latin1')
    if len(b) > 29:
        raise ValueError('name too long for an FSB3 header: ' + name)
    return head[:2] + b + b'\0' * (30 - len(b)) + head[32:]


def do_import(iso, gamedir):
    sys.path.insert(0, os.path.join(SNC, '..', 'shrek_collision_tools', 'devtools'))
    sys.path.insert(0, os.path.join(SNC, 'devtools'))
    import gcdisc
    import pak
    disc = gcdisc.Disc(iso)
    if not disc.gameid.startswith('G4IE'):
        raise SystemExit('%s is %s, not the USA disc (G4IE52)' % (iso, disc.gameid))
    EU = pak.Pak(os.path.join(gamedir, 'files', 'Packfile.dat'))
    _, off, size = disc.file('Packfile.dat')
    import tempfile
    tmp = os.path.join(tempfile.gettempdir(), 'snc_usa_packfile_%d.dat' % os.getpid())
    with open(tmp, 'wb') as o:                       # (pak.Pak reads a file; only the table and the banks are used)
        disc.f.seek(off)
        left = size
        while left:
            c = disc.f.read(min(1 << 22, left))
            o.write(c)
            left -= len(c)
    try:
        US = pak.Pak(tmp)
        outdir = os.path.join(gamedir, SUB)
        if os.path.isdir(outdir):
            for f in os.listdir(outdir):
                os.remove(os.path.join(outdir, f))
        os.makedirs(outdir, exist_ok=True)
        lines = ['# EU + USA voice lines (tools/usavoices.py): add <bank> <name> <file> / desc <descriptor> <EU name> '
                 '<USA name>']
        total = 0
        for ch, bk in CHARS.items():
            bank = 'playersfx%s.fsb' % bk
            path = 'gcn/audio/english/' + bank
            desc = 'common/audio/%s.sounddescriptor' % ch
            if path not in EU.files or path not in US.files:
                continue
            _, _, eus = fsb_split(EU.get(path))
            _, _, uss = fsb_split(US.get(path))
            eu = {n: (h, x) for n, h, x in eus}
            used = desc_names(EU.get(desc).decode('latin1'))
            got = []
            for n, h, x in uss:
                if not n.startswith('e_'):
                    continue
                if n not in eu:
                    if n not in used:
                        continue                     # (named by no EU descriptor line: the game would not use it)
                    new = n
                elif struct.unpack_from('<I', eu[n][0], 32)[0] != struct.unpack_from('<I', h, 32)[0]:
                    new = n[:-4] + 'u.wav'           # another take of the line
                    h = renamed(h, new)
                    lines.append('desc %s %s %s' % (desc, n, new))
                else:
                    continue
                fn = '%s__%s.bin' % (bank, new)
                open(os.path.join(outdir, fn), 'wb').write(struct.pack('<2I', len(h), len(x)) + h + x)
                lines.append('add %s %s %s' % (bank, new, fn))
                got.append(new)
                total += len(x)
            if got:
                print('usavoices: %s: %s' % (ch, ', '.join(got)))
        US.f.close()
        open(os.path.join(outdir, 'list.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')
        print('usavoices: %d recordings, %.0f KB' % (sum(ln.startswith('add') for ln in lines), total / 1024))
    finally:
        os.remove(tmp)


def install(P, gamedir, log=print):
    """Add the imported USA recordings to the overlay's EU English banks and descriptors (packbuild.py)."""
    lst = os.path.join(gamedir or GAME_DIR, SUB, 'list.txt')
    if not os.path.exists(lst):
        return
    adds, descs = {}, {}
    for ln in open(lst):
        p = ln.split()
        if len(p) == 4 and p[0] == 'add':
            adds.setdefault(p[1], []).append((p[2], os.path.join(os.path.dirname(lst), p[3])))
        elif len(p) == 4 and p[0] == 'desc':
            descs.setdefault(p[1], []).append((p[2], p[3]))
    n = 0
    for bank, items in adds.items():
        path = 'gcn/audio/english/' + bank
        if path not in P.files:
            continue
        ver, mode, samples = fsb_split(P.get(path))
        names = {s[0] for s in samples}
        added = 0
        for nm, fn in items:
            if nm in names or not os.path.exists(fn):
                continue
            b = open(fn, 'rb').read()
            hl, dl = struct.unpack_from('<2I', b, 0)
            samples.append((nm, b[8:8 + hl], b[8 + hl:8 + hl + dl]))
            added += 1
        if added:
            P.put(path, fsb_join(ver, mode, samples), compress=False)   # (the sound library reads banks raw)
            n += added
    for desc, pairs in descs.items():
        if desc not in P.files:
            continue
        t = P.get(desc).decode('latin1')
        out = []
        for ln in t.split('\n'):
            if not ln.strip().startswith('//'):
                for old, new in pairs:
                    if '"%s"' % new not in ln:
                        ln = ln.replace('"%s"' % old, '"%s" "%s"' % (old, new))
            out.append(ln)
        P.put(desc, '\n'.join(out).encode('latin1'))
    log('usavoices: %d USA voice recordings added, %d descriptors with USA takes' % (n, len(descs)))


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == 'import':
        do_import(a[1], a[2] if len(a) > 2 else GAME_DIR)
    else:
        raise SystemExit(__doc__)
