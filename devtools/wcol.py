"""Static track collision files (.wcol, 'TSEC' v5, little-endian): read, write, rebuild the lookup grid.

Layout (decoded 2026-11-15 on r04_suburbs, checked on every track by `python devtools/wcol.py check`):
  +0x00 'TSEC', u32 version 5, u32 vertex count, u32 polygon count, u32 `extra` (see below), 12 bytes 0
  +0x20 vec4 centre (w 0.5), +0x30 vec4 half size (w 0.5): the vertices' box
  +0x40 vertices, vec4 (x, y, z, 1.0)
  polygons: {u32 material (common/globals/matattr.txt row), u32 n, n x u32 vertex index}
  grid: f32 origin x, f32 origin z (= centre - half size), f32 1/cell x, f32 1/cell z (1/6), u32 byte size of the
        cell list that follows, then cells {u16 cx, u16 cz, u32 count, count x u32 polygon reference}. Cell (cx, cz)
        covers origin + cell * (cx, cz) .. + cell. A polygon reference is the byte offset of that polygon in the
        list the game builds at load (each polygon {vec4 normal, u32 material, u32 n, n x vertex pointer}, 24 + 4n
        bytes; dump_collision.py reads that list in RAM). Only non-empty cells are stored, in hash order.
"""
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


class Wcol:
    def __init__(self, data=None):
        self.verts, self.polys, self.cells = [], [], []
        self.extra = 0
        self.cell_size = 6.0
        self.centre = self.half = (0.0, 0.0, 0.0)
        self.grid_origin = (0.0, 0.0)
        self.raw_header = None
        if data is not None:
            self.read(data)

    def read(self, d):
        magic, ver, nv, np_, self.extra = struct.unpack_from('<4sIIII', d, 0)
        assert magic == b'TSEC' and ver == 5, (magic, ver)
        self.raw_header = d[0:0x40]
        self.centre = struct.unpack_from('<3f', d, 0x20)
        self.half = struct.unpack_from('<3f', d, 0x30)
        self.verts = [struct.unpack_from('<3f', d, 0x40 + 16 * i) for i in range(nv)]
        o = 0x40 + 16 * nv
        self.polys = []
        for _ in range(np_):
            mat, n = struct.unpack_from('<II', d, o)
            self.polys.append((mat, list(struct.unpack_from('<%dI' % n, d, o + 8))))
            o += 8 + 4 * n
        ox, oz, ix, iz, size = struct.unpack_from('<4fI', d, o)
        self.grid_origin, self.cell_size = (ox, oz), 1.0 / ix
        self.grid_inv = (ix, iz)
        q, end = o + 20, o + 20 + size
        assert end == len(d), (end, len(d))
        offs = self.runtime_offsets()
        back = {v: k for k, v in enumerate(offs)}
        self.cells = []
        while q < end:
            cx, cz, n = struct.unpack_from('<HHI', d, q)
            refs = struct.unpack_from('<%dI' % n, d, q + 8)
            self.cells.append((cx, cz, [back[r] for r in refs]))
            q += 8 + 4 * n

    def runtime_offsets(self):
        """Byte offset of each polygon in the game's load-time polygon list (24 + 4n bytes each)."""
        out, o = [], 0
        for mat, ids in self.polys:
            out.append(o)
            o += 24 + 4 * len(ids)
        return out

    def write(self):
        offs = self.runtime_offsets()
        h = bytearray(self.raw_header) if self.raw_header else bytearray(0x40)
        struct.pack_into('<4sIIII', h, 0, b'TSEC', 5, len(self.verts), len(self.polys), self.extra)
        struct.pack_into('<3ff', h, 0x20, *self.centre, 0.5)
        struct.pack_into('<3ff', h, 0x30, *self.half, 0.5)
        out = bytearray(h)
        for v in self.verts:
            out += struct.pack('<4f', v[0], v[1], v[2], 1.0)
        for mat, ids in self.polys:
            out += struct.pack('<II', mat, len(ids)) + struct.pack('<%dI' % len(ids), *ids)
        body = bytearray()
        for cx, cz, ps in self.cells:
            body += struct.pack('<HHI', cx, cz, len(ps)) + struct.pack('<%dI' % len(ps), *(offs[p] for p in ps))
        ix, iz = getattr(self, 'grid_inv', (1.0 / self.cell_size, 1.0 / self.cell_size))
        out += struct.pack('<4fI', self.grid_origin[0], self.grid_origin[1], ix, iz, len(body)) + body
        return bytes(out)

    # ---- building ----
    def set_bounds(self):
        mn = [min(v[k] for v in self.verts) for k in range(3)]
        mx = [max(v[k] for v in self.verts) for k in range(3)]
        self.centre = tuple((a + b) / 2 for a, b in zip(mn, mx))
        self.half = tuple((b - a) / 2 for a, b in zip(mn, mx))
        self.grid_origin = (self.centre[0] - self.half[0], self.centre[2] - self.half[2])

    def build_cells(self, mode='box', pad=0.01):
        """Cells from the geometry: every polygon goes into each cell its xz bounding box overlaps ('box'), or
        that its xz outline actually overlaps ('exact', separating axes). The stock grids are 'box' (checked on all 28
        files: no extra entries, 0-65 misses of ~100000, all within 1 mm of a cell border = float rounding in the
        original tool); pad 0.01 covers those border cases."""
        cs = self.cell_size
        ox, oz = self.grid_origin
        grid = {}
        for k, (mat, ids) in enumerate(self.polys):
            pts = [(self.verts[i][0], self.verts[i][2]) for i in ids]
            x0 = min(p[0] for p in pts) - pad
            x1 = max(p[0] for p in pts) + pad
            z0 = min(p[1] for p in pts) - pad
            z1 = max(p[1] for p in pts) + pad
            for cx in range(max(0, int(math.floor((x0 - ox) / cs))), int(math.floor((x1 - ox) / cs)) + 1):
                for cz in range(max(0, int(math.floor((z0 - oz) / cs))), int(math.floor((z1 - oz) / cs)) + 1):
                    if mode == 'exact' and not _overlap(pts, ox + cx * cs, oz + cz * cs, cs):
                        continue
                    grid.setdefault((cx, cz), []).append(k)
        self.cells = [(cx, cz, ps) for (cx, cz), ps in sorted(grid.items())]


def _overlap(pts, x0, z0, s):
    """True if the 2D polygon `pts` overlaps the square [x0, x0+s] x [z0, z0+s] (separating axis test)."""
    sq = [(x0, z0), (x0 + s, z0), (x0 + s, z0 + s), (x0, z0 + s)]
    axes = [(1.0, 0.0), (0.0, 1.0)]
    for i in range(len(pts)):
        a, b = pts[i], pts[(i + 1) % len(pts)]
        ex, ez = b[0] - a[0], b[1] - a[1]
        if abs(ex) + abs(ez) > 1e-9:
            axes.append((-ez, ex))
    for ax, az in axes:
        p = [x * ax + z * az for x, z in pts]
        q = [x * ax + z * az for x, z in sq]
        if max(p) < min(q) - 1e-6 or max(q) < min(p) - 1e-6:
            return False
    return True


def main(a):
    import pak
    pk = pak.Pak(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_mod', 'files', 'Packfile.dat') if len(a) < 2 else a[1])
    if a[0] == 'check':
        for p in sorted(f for f in pk.files if f.endswith('.wcol')):
            d = pk.get(p)
            w = Wcol(d)
            same = w.write() == d
            stock = {(cx, cz): set(ps) for cx, cz, ps in w.cells}
            res = []
            for mode in ('box', 'exact'):
                w2 = Wcol(d)
                w2.build_cells(mode)
                got = {(cx, cz): set(ps) for cx, cz, ps in w2.cells}
                miss = sum(len(stock[c] - got.get(c, set())) for c in stock)
                extra = sum(len(got[c] - stock.get(c, set())) for c in got)
                res.append('%s miss %d extra %d' % (mode, miss, extra))
            sumn = sum(len(ids) for _, ids in w.polys)
            print('%-55s v%5d p%5d extra %5d (sum n %5d) roundtrip %s | %s' % (
                p, len(w.verts), len(w.polys), w.extra, sumn, same, ' | '.join(res)))


if __name__ == '__main__':
    main(sys.argv[1:])
