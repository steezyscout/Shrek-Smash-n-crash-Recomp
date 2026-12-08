"""Racing-line files (.path, little-endian): read, write, and compare with the loaded track in RAM.

Layout (decoded 2026-11-15; the same image as the game's path object in RAM, see aipath.py, with file offsets
instead of pointers and little-endian):
  +0x00 u32 section count, u32 node count, u32 offset of the section offset table (0x10), u32 offset of the node
        array; the table: u16 per section = offset of that section from the file start
  nodes, 16 bytes: s16 x, y, z, s16 next node (-1 = end of chain), s16 direction x3, u16 flags (bit 15 = no
        respawn; the rest = width?)
  sections: s16 x, y, z, then links of 12 bytes {s16 start width?, s16 code = start node << 8 | target section,
        s16 direction x3, s16 length} ended by s16 -1 (the end marker's size is checked by the round trip)
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


class Path:
    def __init__(self, data=None):
        self.nodes, self.sections = [], []
        if data is not None:
            self.read(data)

    def read(self, d):
        ns, nn, toff, noff = struct.unpack_from('<4I', d, 0)
        self.header = (toff, noff)
        offs = struct.unpack_from('<%dH' % ns, d, toff)
        self.nodes = [struct.unpack_from('<8h', d, noff + 16 * i) for i in range(nn)]
        self.sections = []
        for k, o in enumerate(offs):
            end = offs[k + 1] if k + 1 < ns else len(d)
            pos = struct.unpack_from('<3h', d, o)
            links, q = [], o + 6
            while q + 2 <= end:
                w0 = struct.unpack_from('<h', d, q)[0]
                if w0 == -1:
                    q += 2
                    break
                links.append(struct.unpack_from('<6h', d, q))
                q += 12
            self.sections.append((pos, links, d[q:end]))   # keep any padding after the end marker

    def write(self):
        ns, nn = len(self.sections), len(self.nodes)
        toff = 0x10
        noff = toff + 2 * ns
        head = struct.pack('<4I', ns, nn, toff, noff)
        body = b''.join(struct.pack('<8h', *n) for n in self.nodes)
        secs, offs = b'', []
        base = noff + len(body)
        for pos, links, pad in self.sections:
            offs.append(base + len(secs))
            secs += struct.pack('<3h', *pos) + b''.join(struct.pack('<6h', *l) for l in links) + \
                struct.pack('<h', -1) + pad
        return head + struct.pack('<%dH' % ns, *offs) + body + secs


def main(a):
    import pak
    pk = pak.Pak(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_mod', 'files', 'Packfile.dat'))
    if a[0] == 'check':
        for p in sorted(f for f in pk.files if f.endswith('.path')):
            d = pk.get(p)
            pa = Path(d)
            pads = set(len(s[2]) for s in pa.sections)
            print('%-50s sections %3d nodes %4d links %4d pads %s roundtrip %s' % (
                p, len(pa.sections), len(pa.nodes), sum(len(s[1]) for s in pa.sections), sorted(pads),
                pa.write() == d))


if __name__ == '__main__':
    main(sys.argv[1:])
