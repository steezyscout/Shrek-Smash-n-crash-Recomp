"""Read a GameCube disc image (.iso / GCM): header, DOL, file system table.

  python devtools/gcdisc.py <disc.iso>        list the layout (files, offsets, sizes, free space)

GCM layout (big-endian): 0x000 boot.bin (0x440: game id at 0, name at 0x20, +0x420 DOL offset, +0x424 FST offset,
+0x428 FST size, +0x42C max FST size), 0x440 bi2.bin (0x2000), 0x2440 apploader (header: size at +0x14, trailer
size at +0x18, code from +0x20). FST: entries of 12 bytes {u8 flags (1 = directory), u24 name offset, u32 file
offset (dir: parent index), u32 size (dir: next index)}; entry 0 = root (its 'next' = entry count); the name
table follows the entries. DOL size = max(section offset + size) over the 18 sections.
"""
import struct
import sys

GCM_SIZE = 1459978240


def dol_size(head):
    h = struct.unpack_from('>18I18I18I', head, 0)
    return max(h[k] + h[36 + k] for k in range(18) if h[36 + k])


class Disc:
    def __init__(self, path):
        self.path = path
        self.f = open(path, 'rb')
        self.boot = self.read(0, 0x440)
        self.gameid = self.boot[:6].decode('latin1')
        self.dol_off, self.fst_off, self.fst_size, self.fst_max = struct.unpack_from('>4I', self.boot, 0x420)
        self.dol_len = dol_size(self.read(self.dol_off, 0x100))
        self.fst = self.read(self.fst_off, self.fst_size)
        self.entries = self._entries()

    def read(self, off, n):
        self.f.seek(off)
        return self.f.read(n)

    def _entries(self):
        d = self.fst
        n = struct.unpack_from('>I', d, 8)[0]
        names = 12 * n
        out = []                       # (index, path, is_dir, offset, size)
        stack = [(n, '')]
        for i in range(1, n):
            while stack and i >= stack[-1][0]:
                stack.pop()
            w, a, b = struct.unpack_from('>3I', d, 12 * i)
            isdir = w >> 24
            no = w & 0xFFFFFF
            name = d[names + no:d.index(b'\0', names + no)].decode('latin1')
            base = stack[-1][1] if stack else ''
            path = base + '/' + name if base else name
            out.append((i, path, bool(isdir), a, b))
            if isdir:
                stack.append((b, path))
        return out

    def file(self, path):
        for i, p, isdir, off, size in self.entries:
            if p == path and not isdir:
                return i, off, size
        raise KeyError(path)

    def used_end(self):
        """End of the last byte used by anything (system area, FST, DOL, files)."""
        ends = [0x2440, self.fst_off + self.fst_size, self.dol_off + self.dol_len]
        ends += [off + size for _, _, isdir, off, size in self.entries if not isdir]
        return max(ends)


def main(a):
    d = Disc(a[0])
    print('game', d.gameid, repr(d.boot[0x20:0x60].split(b'\0')[0].decode('latin1')))
    print('DOL at 0x%X, %d bytes; FST at 0x%X, %d bytes (max %d)' % (d.dol_off, d.dol_len, d.fst_off, d.fst_size,
                                                                     d.fst_max))
    files = sorted((off, size, p) for _, p, isdir, off, size in d.entries if not isdir)
    for off, size, p in files:
        print('  0x%09X %11d  %s' % (off, size, p))
    end = d.used_end()
    print('used up to 0x%X (%.1f MB); free after: %.1f MB of %.1f MB' % (end, end / 1e6, (GCM_SIZE - end) / 1e6,
                                                                       GCM_SIZE / 1e6))


if __name__ == '__main__':
    main(sys.argv[1:])
