"""Stock .col collision files (common/models/*.col) - read and write, byte for byte.

Layout (little-endian; the game's loader is at 0x80082C54, it byte-swaps everything):
  u32 magic            0xDCDC0008 (0xDCDC0007 = older, no 'npool' word)
  u32 npool            v8 only: the loader allocates npool+1 shape slots
  u32 nbox,   nbox  x vec3   box half sizes            (part type 0)
  u32 ncap,   ncap  x 2 f32  capsule? (no stock file)  (part type 1)
  u32 nsph,   nsph  x f32    sphere radius             (part type 2)
  u32 nhull, per hull:
      u32 nvert, u32 ntri, vec3 min, vec3 max,
      nvert x vec3 corners        - the only hull data the game keeps (convex point cloud)
      ntri x 3 u32 triangles      - read and skipped by the game
      ntri x vec3 face normals    - skipped
      ntri x u32 edge flags       - skipped (bit per real edge: 7 = all, 3/5 = quad halves)
  u32 unk                    (0 in all stock files)
  u32 nparts, per part:
      u32 type (0 box, 1 capsule?, 2 sphere, 3 hull), u32 index into that table,
      i32 flags (-1, 0, 7, 13, 19 - meaning not known yet), u32 skip (read and dropped),
      char name[32]              (the model node it follows, empty for dyn objects; C string; bytes after the NUL are left-over memory, kept as is)
      u32 extra,
      type 2: vec3 position      else: 4x4 f32 matrix (row-major, translation in the last row)
   colfile.py <file.col|dir> [...]   - prints a summary, and checks the round trip"""
import struct, sys, os

def _u(b, o, n=1): return list(struct.unpack_from('<%dI' % n, b, o))
def _f(b, o, n): return list(struct.unpack_from('<%df' % n, b, o))

def read(b):
    o = 0
    magic, = _u(b, 0); o = 4
    if magic not in (0xDCDC0007, 0xDCDC0008): raise ValueError('not a .col (magic %08X)' % magic)
    c = {'magic': magic}
    if magic == 0xDCDC0008: c['npool'], = _u(b, o); o += 4
    n, = _u(b, o); o += 4; c['boxes'] = [_f(b, o + i * 12, 3) for i in range(n)]; o += n * 12
    n, = _u(b, o); o += 4; c['capsules'] = [_f(b, o + i * 8, 2) for i in range(n)]; o += n * 8
    n, = _u(b, o); o += 4; c['spheres'] = _f(b, o, n); o += n * 4
    n, = _u(b, o); o += 4; c['hulls'] = []
    for _ in range(n):
        nv, nt = _u(b, o, 2); o += 8
        h = {'min': _f(b, o, 3), 'max': _f(b, o + 12, 3)}; o += 24
        h['verts'] = [_f(b, o + i * 12, 3) for i in range(nv)]; o += nv * 12
        h['tris'] = [_u(b, o + i * 12, 3) for i in range(nt)]; o += nt * 12
        h['normals'] = [_f(b, o + i * 12, 3) for i in range(nt)]; o += nt * 12
        h['edges'] = _u(b, o, nt); o += nt * 4
        c['hulls'].append(h)
    c['unk'], n = _u(b, o, 2); o += 8; c['parts'] = []
    for _ in range(n):
        p = dict(zip(('type', 'index', 'flags', 'skip'), struct.unpack_from('<IIiI', b, o))); o += 16
        p['name_raw'] = b[o:o + 32]; p['name'] = p['name_raw'].split(b'\0')[0].decode('latin1'); o += 32
        p['extra'], = _u(b, o); o += 4
        if p['type'] == 2: p['pos'] = _f(b, o, 3); o += 12
        else: p['matrix'] = _f(b, o, 16); o += 64
        c['parts'].append(p)
    if o != len(b): raise ValueError('%d bytes left over' % (len(b) - o))
    return c

def write(c):
    out = [struct.pack('<I', c['magic'])]
    if c['magic'] == 0xDCDC0008: out.append(struct.pack('<I', c.get('npool', 0)))
    P = lambda f, v: out.append(struct.pack('<' + f, *v))
    P('I', [len(c['boxes'])]); [P('3f', v) for v in c['boxes']]
    P('I', [len(c['capsules'])]); [P('2f', v) for v in c['capsules']]
    P('I', [len(c['spheres'])]); P('%df' % len(c['spheres']), c['spheres'])
    P('I', [len(c['hulls'])])
    for h in c['hulls']:
        P('2I', [len(h['verts']), len(h['tris'])]); P('3f', h['min']); P('3f', h['max'])
        [P('3f', v) for v in h['verts']]; [P('3I', t) for t in h['tris']]; [P('3f', v) for v in h['normals']]
        P('%dI' % len(h['edges']), h['edges'])
    P('2I', [c.get('unk', 0), len(c['parts'])])
    for p in c['parts']:
        P('IIiI', [p['type'], p['index'], p.get('flags', -1), p.get('skip', 0)])
        nm = p.get('name_raw') or b''
        if nm.split(b'\0')[0].decode('latin1') != p['name']: nm = b''
        out.append(nm if nm else p['name'].encode('latin1')[:31].ljust(32, b'\0'))
        P('I', [p.get('extra', 0)])
        P('3f', p['pos']) if p['type'] == 2 else P('16f', p['matrix'])
    return b''.join(out)

def hull_from_box(lo, hi):
    """A box hull (8 corners, 12 triangles) the way the stock floodgate .col is laid out."""
    (x0, y0, z0), (x1, y1, z1) = lo, hi
    v = [(x0, y0, z1), (x1, y0, z1), (x0, y1, z1), (x1, y1, z1), (x0, y1, z0), (x1, y1, z0), (x0, y0, z0), (x1, y0, z0)]
    t = [(0, 1, 2), (1, 3, 2), (2, 3, 4), (3, 5, 4), (4, 5, 6), (5, 7, 6), (6, 7, 0), (7, 1, 0), (1, 7, 3), (7, 5, 3), (6, 0, 4), (0, 2, 4)]
    def nrm(a, b, c):
        u = [v[b][i] - v[a][i] for i in range(3)]; w = [v[c][i] - v[a][i] for i in range(3)]
        n = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]]
        l = sum(x * x for x in n) ** 0.5 or 1; return [x / l for x in n]
    return {'min': list(lo), 'max': list(hi), 'verts': [list(p) for p in v], 'tris': [list(x) for x in t],
            'normals': [nrm(*x) for x in t], 'edges': [5, 3] * 6}

def summary(c):
    s = ['boxes %s' % c['boxes'] if c['boxes'] else '', 'capsules %s' % c['capsules'] if c['capsules'] else '',
         'spheres %s' % ['%.2f' % r for r in c['spheres']] if c['spheres'] else '']
    s += ['hull %d corners, %d tris, %s..%s' % (len(h['verts']), len(h['tris']), ['%.2f' % x for x in h['min']], ['%.2f' % x for x in h['max']]) for h in c['hulls']]
    s += ['part %s type %d #%d flags %d at %s' % (p['name'] or '-', p['type'], p['index'], p['flags'],
          ['%.2f' % x for x in (p['pos'] if p['type'] == 2 else p['matrix'][12:15])]) for p in c['parts']]
    return '; '.join(x for x in s if x)

if __name__ == '__main__':
    files = []
    for a in sys.argv[1:]:
        files += [os.path.join(a, f) for f in sorted(os.listdir(a)) if f.endswith('.col')] if os.path.isdir(a) else [a]
    same = 0
    for f in files:
        b = open(f, 'rb').read(); c = read(b); ok = write(c) == b; same += ok
        print('%-28s %5d %s  %s' % (os.path.basename(f), len(b), 'same' if ok else 'DIFFERENT', summary(c)))
    print('%d of %d rebuilt byte for byte' % (same, len(files)))
