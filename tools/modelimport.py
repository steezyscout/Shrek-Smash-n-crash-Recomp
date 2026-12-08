"""Custom models for the SnC Track Editor (LEVEL_EDITOR_PLAN.md 4.16): a modder's own model file read into plain
triangles with textures, for the exporter (level geometry, collision) and the editor's preview.

  python tools/modelimport.py preview <model file> <out folder>     mesh.sncm + tex/*.png + info.txt for the editor
  python tools/modelimport.py info <model file>                       triangles, parts, bounds
  python tools/modelimport.py sign <sign json / file> <out folder>    a text sign's preview (tools/tracksign.py)

Formats: .obj (+ .mtl, map_Kd textures), .gltf / .glb (glTF 2.0: meshes of triangles, the node tree's transforms,
baseColorTexture images - files or embedded - and baseColorFactor). Anything else Blender can open (.fbx, .blend,
.dae, .3ds, .ply, .stl, ...) goes through the user's own Blender in the background (SNC_BLENDER, else the usual
install folders) and comes back as .glb. Model space: Y up, as glTF and OBJ; units as the file's (the editor scales).

Model = {'parts': [{'image': PIL image or None, 'color': (r, g, b, a) 0-255, 'pos': [(x, y, z)], 'uv': [(u, v)],
'nrm': [(x, y, z)], 'tris': [(a, b, c)]}], 'lo': (x, y, z), 'hi': (x, y, z)}; uv origin top left (glTF's; OBJ's v is
flipped on reading).
"""
import base64
import glob
import hashlib
import json
import math
import os
import struct
import subprocess
import sys
import shutil
import tempfile

_CACHE = {}


# ---------------- OBJ ----------------

def load_obj(path):
    from PIL import Image
    folder = os.path.dirname(os.path.abspath(path))
    V, VT, VN = [], [], []
    mats, cur = {}, None
    groups = {}                     # material -> [(v, vt, vn) x 3]

    def read_mtl(p):
        m = None
        for line in open(p, encoding='latin1'):
            w = line.split()
            if not w:
                continue
            if w[0] == 'newmtl':
                m = ' '.join(w[1:])
                mats[m] = {'map': None, 'kd': (1.0, 1.0, 1.0), 'd': 1.0}
            elif m and w[0] == 'Kd' and len(w) >= 4:
                mats[m]['kd'] = tuple(float(x) for x in w[1:4])
            elif m and w[0] in ('d',) and len(w) >= 2:
                mats[m]['d'] = float(w[1])
            elif m and w[0] == 'map_Kd' and len(w) >= 2:
                mats[m]['map'] = os.path.join(os.path.dirname(p), w[-1])
    for line in open(path, encoding='latin1'):
        w = line.split()
        if not w:
            continue
        if w[0] == 'v':
            V.append(tuple(float(x) for x in w[1:4]))
        elif w[0] == 'vt':
            VT.append((float(w[1]), 1.0 - float(w[2]) if len(w) > 2 else 0.0))
        elif w[0] == 'vn':
            VN.append(tuple(float(x) for x in w[1:4]))
        elif w[0] == 'mtllib':
            p = os.path.join(folder, ' '.join(w[1:]))
            if os.path.exists(p):
                read_mtl(p)
        elif w[0] == 'usemtl':
            cur = ' '.join(w[1:])
        elif w[0] == 'f':
            idx = []
            for c in w[1:]:
                s = c.split('/')
                vi = int(s[0])
                ti = int(s[1]) if len(s) > 1 and s[1] else 0
                ni = int(s[2]) if len(s) > 2 and s[2] else 0
                idx.append((vi - 1 if vi > 0 else len(V) + vi, (ti - 1 if ti > 0 else len(VT) + ti) if ti else None,
                            (ni - 1 if ni > 0 else len(VN) + ni) if ni else None))
            for k in range(1, len(idx) - 1):                 # a fan
                groups.setdefault(cur, []).append((idx[0], idx[k], idx[k + 1]))
    parts = []
    for m, tris in groups.items():
        info = mats.get(m, {'map': None, 'kd': (1.0, 1.0, 1.0), 'd': 1.0})
        img = None
        if info['map'] and os.path.exists(info['map']):
            img = Image.open(info['map']).convert('RGBA')
        part = {'image': img, 'color': tuple(int(255 * max(0.0, min(1.0, c))) for c in info['kd']) + (int(255 * info['d']),),
                'pos': [], 'uv': [], 'nrm': [], 'tris': []}
        vid = {}
        for tri in tris:
            out = []
            for v in tri:
                if v not in vid:
                    vid[v] = len(part['pos'])
                    part['pos'].append(V[v[0]])
                    part['uv'].append(VT[v[1]] if v[1] is not None else (0.0, 0.0))
                    part['nrm'].append(VN[v[2]] if v[2] is not None else None)
                out.append(vid[v])
            part['tris'].append(tuple(out))
        parts.append(part)
    return parts


# ---------------- glTF ----------------

def _mat_mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def _node_matrix(n):
    if 'matrix' in n:
        m = n['matrix']                                    # column major
        return [[m[c * 4 + r] for c in range(4)] for r in range(4)]
    t = n.get('translation', [0, 0, 0])
    q = n.get('rotation', [0, 0, 0, 1])
    s = n.get('scale', [1, 1, 1])
    x, y, z, w = q
    R = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[R[r][0] * s[0], R[r][1] * s[1], R[r][2] * s[2], t[r]] for r in range(3)] + [[0, 0, 0, 1]]


def load_gltf(path):
    from PIL import Image
    import io
    folder = os.path.dirname(os.path.abspath(path))
    data = open(path, 'rb').read()
    bin_chunk = None
    if data[:4] == b'glTF':                                # .glb: header, JSON chunk, BIN chunk
        o = 12
        js = None
        while o < len(data):
            ln, typ = struct.unpack_from('<II', data, o)
            body = data[o + 8:o + 8 + ln]
            if typ == 0x4E4F534A:
                js = json.loads(body.decode('utf-8'))
            elif typ == 0x004E4942:
                bin_chunk = body
            o += 8 + ln
        G = js
    else:
        G = json.loads(data.decode('utf-8'))
    buffers = []
    for b in G.get('buffers', []):
        uri = b.get('uri')
        if uri is None:
            buffers.append(bin_chunk or b'')
        elif uri.startswith('data:'):
            buffers.append(base64.b64decode(uri.split(',', 1)[1]))
        else:
            buffers.append(open(os.path.join(folder, uri), 'rb').read())

    def view_bytes(vi):
        v = G['bufferViews'][vi]
        b = buffers[v['buffer']]
        o = v.get('byteOffset', 0)
        return b, o, v.get('byteStride'), v['byteLength']

    def accessor(ai):
        a = G['accessors'][ai]
        n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[a['type']]
        fmt, size = {5126: ('f', 4), 5123: ('H', 2), 5125: ('I', 4), 5121: ('B', 1), 5122: ('h', 2), 5120: ('b', 1)}[a['componentType']]
        if 'bufferView' not in a:
            return [tuple([0] * n)] * a['count']
        b, o, stride, _ = view_bytes(a['bufferView'])
        o += a.get('byteOffset', 0)
        stride = stride or n * size
        out = []
        for i in range(a['count']):
            vals = struct.unpack_from('<%d%s' % (n, fmt), b, o + i * stride)
            if a.get('normalized'):
                mx = {5121: 255.0, 5123: 65535.0, 5120: 127.0, 5122: 32767.0}.get(a['componentType'], 1.0)
                vals = tuple(v / mx for v in vals)
            out.append(vals)
        return out
    images = {}

    def image(ii):
        if ii not in images:
            im = G['images'][ii]
            try:
                if 'uri' in im:
                    raw = base64.b64decode(im['uri'].split(',', 1)[1]) if im['uri'].startswith('data:') else \
                        open(os.path.join(folder, im['uri']), 'rb').read()
                else:
                    b, o, _, ln = view_bytes(im['bufferView'])
                    raw = b[o:o + ln]
                images[ii] = Image.open(io.BytesIO(raw)).convert('RGBA')
            except Exception:
                images[ii] = None
        return images[ii]
    parts = []

    def walk(ni, M):
        n = G['nodes'][ni]
        M = _mat_mul(M, _node_matrix(n))
        if 'mesh' in n:
            for pr in G['meshes'][n['mesh']]['primitives']:
                if pr.get('mode', 4) != 4 or 'POSITION' not in pr['attributes']:
                    continue
                P = accessor(pr['attributes']['POSITION'])
                UV = accessor(pr['attributes']['TEXCOORD_0']) if 'TEXCOORD_0' in pr['attributes'] else [(0.0, 0.0)] * len(P)
                NR = accessor(pr['attributes']['NORMAL']) if 'NORMAL' in pr['attributes'] else [None] * len(P)
                idx = [i[0] for i in accessor(pr['indices'])] if 'indices' in pr else list(range(len(P)))
                img, color = None, (255, 255, 255, 255)
                if 'material' in pr:
                    mt = G['materials'][pr['material']].get('pbrMetallicRoughness', {})
                    f = mt.get('baseColorFactor', [1, 1, 1, 1])
                    srgb = [1.055 * max(0.0, c) ** (1 / 2.4) - 0.055 if c > 0.0031308 else 12.92 * max(0.0, c) for c in f[:3]]
                    color = tuple(int(round(255 * max(0.0, min(1.0, c)))) for c in srgb + list(f[3:4]))   # (factors are linear)
                    if 'baseColorTexture' in mt:
                        tex = G['textures'][mt['baseColorTexture']['index']]
                        if 'source' in tex:
                            img = image(tex['source'])
                pos = [tuple(sum(M[r][k] * (p[k] if k < 3 else 1.0) for k in range(4)) for r in range(3)) for p in P]
                nrm = [tuple(sum(M[r][k] * q[k] for k in range(3)) for r in range(3)) if q else None for q in NR]
                parts.append({'image': img, 'color': color, 'pos': pos, 'uv': [tuple(u[:2]) for u in UV], 'nrm': nrm,
                              'tris': [tuple(idx[i:i + 3]) for i in range(0, len(idx) - 2, 3)]})
        for c in n.get('children', []):
            walk(c, M)
    I = [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]
    scene = G.get('scenes', [{}])[G.get('scene', 0)] if G.get('scenes') else {'nodes': list(range(len(G.get('nodes', []))))}
    for ni in scene.get('nodes', []):
        walk(ni, I)
    return parts


# ---------------- other formats: the user's Blender ----------------

def find_blender():
    cand = [os.environ.get('SNC_BLENDER', '')]
    cand += [r'C:\Program Files (x86)\Steam\steamapps\common\Blender\blender.exe']
    cand += [shutil.which('blender') or '']
    cand += sorted(glob.glob(r'C:\Program Files\Blender Foundation\*\blender.exe'), reverse=True)
    cand += sorted(glob.glob(os.path.expanduser(r'~\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Steam\*\blender.exe')))
    for c in cand:
        if c and os.path.isfile(c):
            return c
    return None


BLENDER_IMPORT = {'.fbx': 'bpy.ops.import_scene.fbx(filepath=P)', '.dae': 'bpy.ops.wm.collada_import(filepath=P)',
                  '.3ds': 'bpy.ops.import_scene.autodesk_3ds(filepath=P)', '.ply': 'bpy.ops.wm.ply_import(filepath=P)',
                  '.stl': 'bpy.ops.wm.stl_import(filepath=P)', '.x3d': 'bpy.ops.import_scene.x3d(filepath=P)',
                  '.usd': 'bpy.ops.wm.usd_import(filepath=P)', '.usdz': 'bpy.ops.wm.usd_import(filepath=P)',
                  '.abc': 'bpy.ops.wm.alembic_import(filepath=P)'}


def via_blender(path):
    """The model converted to .glb by the user's Blender in the background (cached by the file's content)."""
    blender = find_blender()
    if not blender:
        raise SystemExit('%s: this format needs Blender (set SNC_BLENDER to blender.exe)' % path)
    h = hashlib.sha1(open(path, 'rb').read()).hexdigest()[:16]
    out = os.path.join(tempfile.gettempdir(), 'snc_models', h + '.glb')
    if os.path.exists(out):
        return out
    os.makedirs(os.path.dirname(out), exist_ok=True)
    ext = os.path.splitext(path)[1].lower()
    P = os.path.abspath(path).replace('\\', '/')
    O = out.replace('\\', '/')
    if ext == '.blend':
        script = "import bpy\nbpy.ops.export_scene.gltf(filepath=%r, export_format='GLB', export_apply=True)\n" % O
        args = [blender, '-b', P, '--python-expr', script]
    else:
        imp = BLENDER_IMPORT.get(ext)
        if not imp:
            raise SystemExit('%s: unknown model format %s' % (path, ext))
        script = ("import bpy\nbpy.ops.wm.read_factory_settings(use_empty=True)\nP=%r\n%s\n"
                  "bpy.ops.export_scene.gltf(filepath=%r, export_format='GLB', export_apply=True)\n" % (P, imp, O))
        args = [blender, '-b', '--factory-startup', '--python-expr', script]
    subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
    if not os.path.exists(out):
        raise SystemExit('%s: Blender could not convert it' % path)
    return out


def load(path):
    """The model's parts and bounds (cached by path and modification time)."""
    key = (os.path.abspath(path), os.path.getmtime(path))
    if key in _CACHE:
        return _CACHE[key]
    ext = os.path.splitext(path)[1].lower()
    if ext == '.obj':
        parts = load_obj(path)
    elif ext in ('.gltf', '.glb'):
        parts = load_gltf(path)
    else:
        parts = load_gltf(via_blender(path))
    parts = [p for p in parts if p['tris']]
    for p in parts:                                        # missing normals: the faces'
        if any(n is None for n in p['nrm']):
            acc = [[0.0, 0.0, 0.0] for _ in p['pos']]
            for a, b, c in p['tris']:
                A, B, C = p['pos'][a], p['pos'][b], p['pos'][c]
                u = [B[k] - A[k] for k in range(3)]
                v = [C[k] - A[k] for k in range(3)]
                n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
                for i in (a, b, c):
                    for k in range(3):
                        acc[i][k] += n[k]
            p['nrm'] = [tuple(x / (math.sqrt(sum(y * y for y in v)) or 1.0) for x in v) for v in acc]
    pts = [q for p in parts for q in p['pos']]
    if not pts:
        raise SystemExit('%s: no triangles' % path)
    model = {'parts': parts, 'lo': tuple(min(q[k] for q in pts) for k in range(3)),
             'hi': tuple(max(q[k] for q in pts) for k in range(3))}
    _CACHE[key] = model
    return model


def game_texture(img, max_size=256):
    """A texture the game's level dictionary can hold: power-of-two sides up to max_size (RGBA bytes, w, h)."""
    from PIL import Image
    w, h = img.size
    p2 = lambda v: max(8, min(max_size, 1 << max(0, int(round(math.log2(max(1, v)))))))
    im = img.resize((p2(w), p2(h)), Image.LANCZOS)
    return im.tobytes(), im.size[0], im.size[1]


def preview(path, out, m=None):
    """mesh.sncm (editor/tools/assetcache.write_sncm's format) in model space centred on its bounds' middle with its
    bottom at 0 (as the exporter places it), tex/*.png, info.txt (triangles, size x y z)."""
    if m is None:
        m = load(path)
    lo, hi = m['lo'], m['hi']
    cx, cz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
    os.makedirs(os.path.join(out, 'tex'), exist_ok=True)
    vb, ib, mats = bytearray(), bytearray(), []
    base = nidx = 0
    for k, p in enumerate(m['parts']):
        tex = ''
        if p['image'] is not None:
            rel = 'tex/t%d.png' % k
            p['image'].save(os.path.join(out, rel))
            tex = rel
        col = p['color'] if p['image'] is None else (255, 255, 255, 255)
        for q, t in zip(p['pos'], p['uv']):
            vb += struct.pack('<5f4B', q[0] - cx, q[1] - lo[1], q[2] - cz, t[0], t[1], *col)
        first = nidx
        for a, b, c in p['tris']:
            ib += struct.pack('<3I', a + base, b + base, c + base)
            nidx += 3
        mats.append((first, nidx - first, tex.encode('latin1')[:95]))
        base += len(p['pos'])
    data = struct.pack('<4s4I', b'SNCM', 1, base, nidx, len(mats)) + bytes(vb) + bytes(ib)
    for first, cnt, t in mats:
        data += struct.pack('<2I96s', first, cnt, t)
    open(os.path.join(out, 'mesh.sncm'), 'wb').write(data)
    open(os.path.join(out, 'info.txt'), 'w').write('%d %.4f %.4f %.4f\n' % (nidx // 3, hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]))
    return nidx // 3


def main(a):
    if len(a) >= 3 and a[0] == 'preview':
        try:
            n = preview(a[1], a[2])
        except SystemExit as e:
            print('error: %s' % e)
            return 1
        print('preview: %d triangles' % n)
        return 0
    if len(a) >= 3 and a[0] == 'sign':
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import tracksign
        try:
            n = preview('', a[2], tracksign.model(tracksign.load_arg(a[1])))
        except (ValueError, OSError) as e:
            print('error: %s' % e)
            return 1
        print('sign: %d triangles' % n)
        return 0
    if len(a) >= 2 and a[0] == 'info':
        m = load(a[1])
        print('%d parts, %d triangles, size %s' % (len(m['parts']), sum(len(p['tris']) for p in m['parts']),
                                                   tuple(round(m['hi'][k] - m['lo'][k], 2) for k in range(3))))
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
