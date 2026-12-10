"""Read and rebuild the game's Packfile.dat (PAK, little-endian).

Layout (checked 2026-11-15 on G4IP52):
  +0x0  'PAK\\0'    +0x4 u32 end of the table area (0xEFE4)   +0x8 u32 first directory entry (0xC)
  directory entry: {u32 next, u32 first file, name\\0 (padded to 4)}
  file entry:      {u32 next, u32 stored size, u32 flag, u32 slot, name\\0 (padded to 4)}
                   flag: number of stored COPIES of the file (1..87; e.g. the language texts 2, the debug
                         models 29), probably placed near the levels that load them
                   slot: offset (in the table area) of `flag` consecutive u32 data offsets, one per copy (checked
                         for all 1023 files: slot spacing = 4 x flag). The game may read any copy, so put() points
                         every copy at the new data (2026-11-15: updating only the first copy left the game reading
                         the shipped language text from copy 2).
  data from 0xF000, every file 32-byte aligned; a stored file starting '!CMP' is u32 unpacked size + zlib.
Rebuild: unchanged files keep their bytes and offsets; changed files are appended at the end (32-aligned) and
their size and slot offset updated, so an unchanged rebuild is byte-identical to the original.

  python devtools/pak.py list   <Packfile.dat>
  python devtools/pak.py get    <Packfile.dat> <path in pack> <out file>       (unpacked)
  python devtools/pak.py put    <Packfile.dat> <path in pack> <new file> [--raw]  (in place; --raw: no zlib)
  python devtools/pak.py verify <Packfile.dat>                                  (every file unpacks)
"""
import struct
import sys
import zlib

LEVEL = 9     # zlib level of what is put in (packbuild: 1 for the level editor's Test, SNC_PACKFAST)


class Pak:
    def __init__(self, path):
        self.path = path
        self.f = open(path, 'r+b')
        self.f.seek(0)
        head = self.f.read(12)
        tsize = struct.unpack_from('<I', head, 4)[0]            # table size, as the game reads it
        self.f.seek(0)
        self.table = bytearray(self.f.read(max(0xF000, (tsize + 0x7FF) & ~0x7FF)))
        if self.table[:4] != b'PAK\0':
            raise ValueError('not a PAK file')
        self.files = {}                    # path -> (entry offset, size, flag, slot)
        u = lambda o: struct.unpack_from('<I', self.table, o)[0]
        d = u(8)
        seen = set()
        while d and d not in seen:
            seen.add(d)
            nxt, first = u(d), u(d + 4)
            dname = self.table[d + 8:self.table.index(b'\0', d + 8)].decode('latin1')
            e = first
            while e and e not in seen:
                seen.add(e)
                enxt, size, flag, slot = struct.unpack_from('<4I', self.table, e)
                name = self.table[e + 16:self.table.index(b'\0', e + 16)].decode('latin1')
                self.files[dname + '/' + name] = (e, size, flag, slot)
                e = enxt
            d = nxt

    def offset(self, p):
        e, size, flag, slot = self.files[p]
        return struct.unpack_from('<I', self.table, slot)[0]

    def stored(self, p):
        e, size, flag, slot = self.files[p]
        self.f.seek(self.offset(p))
        return self.f.read(size)

    def get(self, p):
        d = self.stored(p)
        return zlib.decompress(d[8:]) if d[:4] == b'!CMP' else d

    def put(self, p, data, compress=True):
        """Replace a file: the new data goes at the end of the pack; entry size and slot offset updated."""
        e, size, flag, slot = self.files[p]
        if compress:
            data = b'!CMP' + struct.pack('<I', len(data)) + zlib.compress(data, LEVEL)
        self.f.seek(0, 2)
        end = self.f.tell()
        at = (end + 31) & ~31
        self.f.write(bytes(at - end) + data)
        pad = (-(at + len(data))) % 32
        self.f.write(bytes(pad))
        struct.pack_into('<I', self.table, e + 4, len(data))
        for k in range(flag):                             # every copy points at the new data
            struct.pack_into('<I', self.table, slot + 4 * k, at)
        self.files[p] = (e, len(data), flag, slot)
        self.f.seek(0)
        self.f.write(self.table)
        self.f.flush()

    # ---- adding files (2026-11-15, for new tracks) ----
    # The game reads the table as: 12-byte header, then u32 at +4 bytes (the whole table area, from offset 0) in one
    # go (loader 0x800059A0), so the table can grow: files whose data lies where the table grows are moved to the
    # end of the pack first (their slots updated).
    def _grow_table(self, need):
        end = struct.unpack_from('<I', self.table, 4)[0]
        new_end = (end + need + 3) & ~3
        limit = (new_end + 0x7FF) & ~0x7FF                 # table area kept below the first data byte
        moved = 0
        for p, (e, size, flag, slot) in list(self.files.items()):
            offs = self.copies(p)
            if any(o < limit for o in offs):
                data = self.stored(p)
                self.f.seek(0, 2)
                at0 = self.f.tell()
                at = (at0 + 31) & ~31
                self.f.write(bytes(at - at0) + data + bytes((-(at + len(data))) % 32))
                for k in range(flag):
                    struct.pack_into('<I', self.table, slot + 4 * k, at)
                moved += 1
        if len(self.table) < limit:
            self.table += bytes(limit - len(self.table))
        return end, new_end, moved

    def add_file(self, path, data, compress=True):
        """Add a new file (and its directory if missing) with one stored copy."""
        assert path not in self.files, path
        dname, name = path.rsplit('/', 1)
        u = lambda o: struct.unpack_from('<I', self.table, o)[0]
        dirs = {}
        d = u(8)
        last_dir = None
        while d:
            dirs[self.table[d + 8:self.table.index(b'\0', d + 8)].decode('latin1')] = d
            last_dir = d
            d = u(d)
        ent = lambda s: s.encode('latin1') + b'\0' + bytes((-(len(s) + 1)) % 4)
        need = 16 + len(ent(name)) + 4 + (8 + len(ent(dname)) if dname not in dirs else 0)
        end, new_end, moved = self._grow_table(need)
        o = end
        if dname not in dirs:
            dd = o
            self.table[dd:dd + 8] = struct.pack('<II', 0, 0)
            nb = ent(dname)
            self.table[dd + 8:dd + 8 + len(nb)] = nb
            o = dd + 8 + len(nb)
            struct.pack_into('<I', self.table, last_dir, dd)          # append to the directory chain
            dirs[dname] = dd
        dd = dirs[dname]
        slot = o
        o += 4
        fe = o
        nb = ent(name)
        self.table[fe:fe + 16 + len(nb)] = struct.pack('<4I', 0, 0, 1, slot) + nb
        o = fe + 16 + len(nb)
        f = u(dd + 4)                                                   # append to the directory's file chain
        if f == 0:
            struct.pack_into('<I', self.table, dd + 4, fe)
        else:
            while u(f):
                f = u(f)
            struct.pack_into('<I', self.table, f, fe)
        # the table size the game reads must be a multiple of 32 (DVD reads are 32-byte blocks: at 0xF124 the game
        # got only 0xF120 bytes, cutting the last name 'r25_custom.tex' -> the track's textures were not found and the
        # race start failed, 2026-11-15); the padding is zero and the next add_file starts after it
        o = (o + 31) & ~31
        assert o <= len(self.table)
        struct.pack_into('<I', self.table, 4, o)
        self.files[path] = (fe, 0, 1, slot)
        self.relink()
        self.put(path, data, compress)                                   # writes data, size, slot and the table
        return moved

    def relink(self):
        """Sort the directory chain and every directory's file chain by name. The game's lookup (0x80005294)
        walks a chain and gives up once it passes the name (strcmp < 0), so the chains must stay sorted, as in the
        shipped pack (2026-11-15: new directories appended after 'lcdata' were never found)."""
        u = lambda o: struct.unpack_from('<I', self.table, o)[0]
        nm = lambda o: self.table[o:self.table.index(b'\0', o)]
        dirs = []
        d = u(8)
        while d:
            dirs.append(d)
            d = u(d)
        dirs.sort(key=lambda o: nm(o + 8))
        struct.pack_into('<I', self.table, 8, dirs[0])
        for a, b in zip(dirs, dirs[1:] + [0]):
            struct.pack_into('<I', self.table, a, b)
        for d in dirs:
            fs = []
            e = u(d + 4)
            while e:
                fs.append(e)
                e = u(e)
            fs.sort(key=lambda o: nm(o + 16))
            struct.pack_into('<I', self.table, d + 4, fs[0] if fs else 0)
            for a, b in zip(fs, fs[1:] + [0]):
                struct.pack_into('<I', self.table, a, b)

    def copies(self, p):
        e, size, flag, slot = self.files[p]
        return [struct.unpack_from('<I', self.table, slot + 4 * k)[0] for k in range(flag)]

    def sync_copies(self, p):
        """Point every copy of a file at copy 0's data (repair for files put before put() did that). True if changed."""
        e, size, flag, slot = self.files[p]
        offs = self.copies(p)
        if len(set(offs)) == 1:
            return False
        for k in range(1, flag):
            struct.pack_into('<I', self.table, slot + 4 * k, offs[0])
        self.f.seek(0)
        self.f.write(self.table)
        self.f.flush()
        return True


def main(a):
    if a[0] == 'list':
        pk = Pak(a[1])
        for p, (e, size, flag, slot) in sorted(pk.files.items()):
            print('%10d %3d %10d  %s' % (size, flag, pk.offset(p), p))
        print(len(pk.files), 'files')
    elif a[0] == 'get':
        open(a[3], 'wb').write(Pak(a[1]).get(a[2]))
    elif a[0] == 'put':
        Pak(a[1]).put(a[2], open(a[3], 'rb').read(), '--raw' not in a)
    elif a[0] == 'verify':
        pk = Pak(a[1])
        bad = 0
        for p in pk.files:
            try:
                pk.get(p)
            except Exception as ex:
                bad += 1
                print('BAD', p, ex)
        print(len(pk.files), 'files,', bad, 'bad')


if __name__ == '__main__':
    main(sys.argv[1:])
