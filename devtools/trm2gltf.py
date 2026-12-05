"""Export a .trm model (mesh, skin, skeleton, texture, animation clips) to glTF 2.0 (.gltf + .bin + .png) for
Blender, and read animations from a glTF back into .trm clips (gltf_clips).

  python devtools/trm2gltf.py export <Packfile.dat> <model path in pack> <out.gltf> [--tex <tex path in pack> <name>]
  python devtools/trm2gltf.py mongo <out dir>          (Mongo with all his built clips + the Suburbs texture)

Model layout (decoded 2026-11-15 on AnimMongo.trm; see trmclips.py for the header and animation block):
  header +0x98 atomic table: per atomic {u16 BE bone index the atomic follows, u16 BE atomic index, 0}
  RenderWare chunks after the animation block (little-endian headers {type, size, version 0x1803FFFF}):
    0x14 Atomic { struct 16, 0x0F Geometry { struct 40 (flags, tris, verts, morphs, bounding sphere),
                  0x08 MatList { material { struct, 0x06 Texture (name) } },
                  0x03 Ext { 0x50E BinMesh, 0x510 Native, [0x116 Skin] } }, ext }
    0x510 Native payload (after its 12-byte struct header): u32 6 (GameCube), u32 0x2C, u32 size, ...,
          +0x14 u32 BE attribute count, 8 bytes per attribute {u32 BE array offset (from the display list start),
          attr (9 position, 10 normal, 13 texcoord), element size (12 = 3 BE floats, 8 = 2 BE floats),
          index type (2 u8, 3 u16), 0}, 8 bytes {0, display list size}, the GX display list
          (0x90 triangles / 0x98 strip / 0xA0 fan, u16 BE count, count x one index per attribute), then the arrays.
    0x116 Skin payload (after its struct header): u32 6, u8 bone count, u8 used bones, u8 max weights (2), 0,
          used bone list, per position {u8 bone, u8 bone}, per position {u8 weight, u8 weight} (sum 128),
          bone count x 4x4 BE float inverse bind matrices (rows; 4th column junk). Checked: each inverse times the
          bone's bind world matrix (header) is the identity.
  Skinned atomic positions are in model space (bind pose); rigid atomics follow their table bone.
Texture dictionaries (.tex): see rwtex.py; native texture struct +88 raster format, +92 BE u16 width, height,
  +96 depth, mip levels, GX format (9 = CI8, 8 = CI4, ...), palette format (0 IA8, 1 RGB565, 2 RGB5A3),
  +104 palette (BE u16 entries), then u32 size and the GX tiled image.
"""
import base64
import json
import math
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trmclips as T                          # noqa: E402


# ---------------- geometry ----------------

def rw_chunks(d, at, end):
    while at + 12 <= end:
        t, size, ver = struct.unpack_from('<3I', d, at)
        if ver >> 16 != 0x1803:
            return
        yield t, at, size
        at += 12 + size


def native_mesh(d, nat):
    """{'pos', 'nrm', 'uv', 'tris': [(i0, i1, i2) of index tuples]} from a 0x510 chunk at `nat`."""
    # payload header: u32 LE 6, u32 LE header size (0x2C + 8 per extra display list), ...; +0x14 attribute count;
    # attributes; then one {u32 BE offset, u32 BE size} per display list (one per material of the geometry, in
    # material order; levels 2026-11-15: header 0x34 = 2 lists), then the lists and the arrays (offsets from there).
    # Attribute 11 = vertex colour (4 bytes RGBA, levels' baked lighting); levels have no normals.
    pl = nat + 24
    hsize = struct.unpack_from('<I', d, pl + 4)[0]
    na = struct.unpack_from('>I', d, pl + 0x14)[0]
    # the header is 0x18 + 8 per attribute + 8 per list, its size field 12 less (2026-12-02: a Haunted Woods atomic with
    # a second uv set - 4 attributes - was read as 2 lists when this assumed 3 attributes)
    ndl = max(1, (hsize + 12 - 0x18 - 8 * na) // 8)
    ents = [struct.unpack_from('>IBBBB', d, pl + 0x18 + 8 * k) for k in range(na)]
    sizes = [1 if e[3] == 2 else 2 for e in ents]
    dls = [struct.unpack_from('>II', d, pl + 0x18 + 8 * na + 8 * k) for k in range(ndl)]
    base = pl + 0x18 + 8 * na + 8 * ndl
    verts_seen = []
    dl_tris = []
    for doff, dsize in dls:
        q, end = base + doff, base + doff + dsize
        tris = []
        while q < end:
            op = d[q]
            if op == 0:
                q += 1
                continue
            kind = op & 0xF8
            assert kind in (0x90, 0x98, 0xA0), hex(op)
            cnt = struct.unpack_from('>H', d, q + 1)[0]
            q += 3
            vs = []
            for _ in range(cnt):
                idx = []
                for s in sizes:
                    idx.append(d[q] if s == 1 else struct.unpack_from('>H', d, q)[0])
                    q += s
                vs.append(tuple(idx))
            if kind == 0x90:
                tris += [(vs[i], vs[i + 1], vs[i + 2]) for i in range(0, cnt - 2, 3)]
            elif kind == 0x98:
                for i in range(cnt - 2):
                    tris.append((vs[i], vs[i + 1], vs[i + 2]) if i % 2 == 0 else (vs[i + 1], vs[i], vs[i + 2]))
            else:
                tris += [(vs[0], vs[i], vs[i + 1]) for i in range(1, cnt - 1)]
            verts_seen += vs
        dl_tris.append(tris)
    arrays = {}
    for k, e in enumerate(ents):
        n = max(v[k] for v in verts_seen) + 1 if verts_seen else 0
        if e[1] == 11:
            arrays[11] = [tuple(d[base + e[0] + e[2] * i:base + e[0] + e[2] * i + 4]) for i in range(n)]
        else:
            nf = e[2] // 4
            arrays[e[1]] = [struct.unpack_from('>%df' % nf, d, base + e[0] + e[2] * i) for i in range(n)]
    return dict(attrs=[e[1] for e in ents], arrays=arrays, tris=[t for ts in dl_tris for t in ts], dl_tris=dl_tris)


def skin_data(d, sk, with_mw=False):
    """(bone count, offset of the per-position bone indices[, weights per position]). Mongo stores 2 weights per
    position, Goldilocks 3 (u8 'max weights' in the skin header): bones then weights, mw bytes each per position."""
    p = sk + 24 + 4
    nb, nu, mw, _ = d[p:p + 4]
    p += 4 + nu
    return (nb, p, mw) if with_mw else (nb, p)


def model_meshes(trm):
    """[(atomic index, table bone, mesh, skin or None, texture name)] of a Trm."""
    d = trm.d
    na = trm.counts[2]
    table = {struct.unpack_from('>H', d, 0x98 + 8 * k + 2)[0]: struct.unpack_from('>H', d, 0x98 + 8 * k)[0]
             for k in range(na)}
    out = []
    ai = 0
    # level models (no clips) have about 10 KB of other data between the header arrays and the first atomic:
    # start at the first RenderWare chunk with the GCN version word
    start = trm.block + trm.block_size
    v = d.find(struct.pack('<I', 0x1803FFFF), start)
    while v >= 0 and struct.unpack_from('<I', d, v - 8)[0] != 0x14:
        v = d.find(struct.pack('<I', 0x1803FFFF), v + 4)
    if v >= 0:
        start = v - 8
    for t, at, size in rw_chunks(d, start, len(d)):
        if t != 0x14:
            continue
        mesh = skin = tex = None
        texs = []                                    # per material, in order (material without texture: None)

        def walk(a, e):
            nonlocal mesh, skin
            for t2, at2, s2 in rw_chunks(d, a, e):
                if t2 == 0x07:                           # material: its texture name, or None
                    texs.append(None)
                    walk(at2 + 12, at2 + 12 + s2)
                elif t2 in (0x0F, 0x08, 0x03):
                    walk(at2 + 12, at2 + 12 + s2)
                elif t2 == 0x510:
                    mesh = native_mesh(d, at2)
                elif t2 == 0x116:
                    skin = at2
                elif t2 == 0x06 and texs and texs[-1] is None:
                    for t3, at3, s3 in rw_chunks(d, at2 + 12, at2 + 12 + s2):
                        if t3 == 0x02:
                            texs[-1] = d[at3 + 12:at3 + 12 + s3].split(b'\0')[0].decode('latin1')
                            break
        walk(at + 12, at + 12 + size)
        tex = next((t for t in texs if t), None)
        if mesh:
            mesh['texs'] = texs
            sk = None
            if skin is not None:
                nb, p, mw = skin_data(d, skin, with_mw=True)
                npos = len(mesh['arrays'][9])
                bones = [tuple(d[p + mw * i:p + mw * i + mw]) for i in range(npos)]
                wts = [tuple(x / 128.0 for x in d[p + mw * npos + mw * i:p + mw * npos + mw * i + mw])
                       for i in range(npos)]
                q = p + 2 * mw * npos
                inv = [struct.unpack_from('>16f', d, q + 64 * b) for b in range(nb)]
                sk = dict(bones=bones, weights=wts, inv=inv)
            out.append((ai, table.get(ai), mesh, sk, tex))
        ai += 1
    return out


# ---------------- texture ----------------

def _c565(v):
    r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
    return (r * 255 // 31, g * 255 // 63, b * 255 // 31, 255)


def _c5a3(v):
    if v & 0x8000:
        r, g, b = (v >> 10) & 31, (v >> 5) & 31, v & 31
        return (r * 255 // 31, g * 255 // 31, b * 255 // 31, 255)
    a, r, g, b = (v >> 12) & 7, (v >> 8) & 15, (v >> 4) & 15, v & 15
    return (r * 17, g * 17, b * 17, a * 255 // 7)


def _cia8(v):
    return ((v & 255),) * 3 + ((v >> 8),)


def decode_texture(d, name):
    """(width, height, RGBA bytes) of texture `name` (CI8 / CI4 with a palette) from a .tex dictionary."""
    import rwtex
    for n, at, ln in rwtex.textures(d):
        if n.lower() != name.lower():
            continue
        b = at + 24
        w, h = struct.unpack_from('>HH', d, b + 92)
        depth, levels, gxf, palf = d[b + 96], d[b + 97], d[b + 98], d[b + 99]
        if gxf == 14:                                   # CMPR: u32 size at +104, data at +108
            return w, h, _cmpr(d, b + 108, w, h)
        conv = {0: _cia8, 1: _c565, 2: _c5a3}[palf]
        npal = 256 if gxf == 9 else 16
        pal = [conv(struct.unpack_from('>H', d, b + 104 + 2 * i)[0]) for i in range(npal)]
        p = b + 104 + 2 * npal + 4
        px = [None] * (w * h)
        if gxf == 9:                                    # CI8: 8x4 tiles
            for ty in range(0, h, 4):
                for tx in range(0, w, 8):
                    for y in range(4):
                        for x in range(8):
                            px[(ty + y) * w + tx + x] = pal[d[p]]
                            p += 1
        elif gxf == 8:                                  # CI4: 8x8 tiles, 2 pixels per byte
            for ty in range(0, h, 8):
                for tx in range(0, w, 8):
                    for y in range(8):
                        for x in range(0, 8, 2):
                            v = d[p]
                            px[(ty + y) * w + tx + x] = pal[v >> 4]
                            px[(ty + y) * w + tx + x + 1] = pal[v & 15]
                            p += 1
        else:
            raise ValueError('GX format %d not supported' % gxf)
        return w, h, b''.join(bytes(c) for c in px)
    raise KeyError(name)


def _cmpr(d, p, w, h):
    """GX CMPR (S3TC/DXT1 in 8x8 tiles of four 4x4 blocks; BE RGB565 endpoints, 2-bit indices MSB first)."""
    out = bytearray(w * h * 4)
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for sb in range(4):
                bx, by = tx + (sb & 1) * 4, ty + (sb >> 1) * 4
                c0, c1 = struct.unpack_from('>HH', d, p)
                bits = struct.unpack_from('>I', d, p + 4)[0]
                p += 8
                a, b_ = _c565(c0), _c565(c1)
                if c0 > c1:
                    cols = [a, b_, tuple((2 * x + y) // 3 for x, y in zip(a[:3], b_[:3])) + (255,),
                            tuple((x + 2 * y) // 3 for x, y in zip(a[:3], b_[:3])) + (255,)]
                else:
                    cols = [a, b_, tuple((x + y) // 2 for x, y in zip(a[:3], b_[:3])) + (255,), (0, 0, 0, 0)]
                for y in range(4):
                    for x in range(4):
                        k = (bits >> (30 - 2 * (y * 4 + x))) & 3
                        X, Y = bx + x, by + y
                        if X < w and Y < h:
                            out[(Y * w + X) * 4:(Y * w + X) * 4 + 4] = bytes(cols[k])
    return bytes(out)


def png(w, h, rgba):
    raw = b''.join(b'\0' + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))

    def ch(t, data):
        c = struct.pack('>I', len(data)) + t + data
        return c + struct.pack('>I', zlib.crc32(t + data) & 0xFFFFFFFF)
    return (b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
            ch(b'IDAT', zlib.compress(raw, 9)) + ch(b'IEND', b''))


# ---------------- glTF writer ----------------

def bone_name(i, h, names):
    if h is None:
        return 'b%02d' % i
    return 'b%02d_%s_%08X' % (i, names.get(h, 'bone'), h)


KNOWN_NAMES = {T.fnv1a(n): n for n in ('x_pelvis', 'x_spine1', 'x_spine2', 'x_head', 'x_root')}
KNOWN_NAMES.update({0x054B084B: 'thigh_R', 0xD11E369A: 'shin_R', 0x9E0AAA9D: 'thigh_L', 0xE66732A0: 'shin_L',
                    0x64AB9689: 'upperarm_R', 0x4CDEED50: 'forearm_R', 0x169CAF0C: 'hand_R',
                    0x2BE4B883: 'upperarm_L', 0xCAB75D8E: 'forearm_L', 0x0764575E: 'hand_L'})


def export(trm, clips, out_path, texture=None, names=KNOWN_NAMES):
    """Write `trm` (Trm) with `clips` (clip dicts with 'name') to out_path (.gltf, .bin and .png beside it)."""
    par, rest, bnames = T._rig(trm)
    nb = len(par)
    W = T._pose(trm, (par, rest, bnames), {}, 0.0)
    buf = bytearray()
    views, accs = [], []

    def add(data, comp, typ, count, target=None, minmax=None):
        while len(buf) % 4:
            buf.append(0)
        views.append(dict(buffer=0, byteOffset=len(buf), byteLength=len(data), **({'target': target} if target else {})))
        buf.extend(data)
        a = dict(bufferView=len(views) - 1, componentType=comp, count=count, type=typ)
        if minmax:
            a['min'], a['max'] = minmax
        accs.append(a)
        return len(accs) - 1

    nodes = []
    for b in range(nb):
        h = bnames.get(b)
        R, P = rest[b]
        q = T._m3q(R)
        nodes.append(dict(name=bone_name(b, h, names), rotation=list(q), translation=list(P),
                          extras={'bone': b, 'hash': h}))
    for b in range(nb):
        kids = [c for c in range(nb) if par[c] == b]
        if kids:
            nodes[b]['children'] = kids
    roots = [b for b in range(nb) if par[b] < 0]
    # inverse bind matrices (column-major for glTF = our row-vector matrices as stored)
    ibm = bytearray()
    for b in range(nb):
        R, P = W[b]
        Ri = T._tr(R)
        t = [-sum(P[k] * Ri[k][j] for k in range(3)) for j in range(3)]
        m = [Ri[0][0], Ri[0][1], Ri[0][2], 0, Ri[1][0], Ri[1][1], Ri[1][2], 0, Ri[2][0], Ri[2][1], Ri[2][2], 0,
             t[0], t[1], t[2], 1]
        ibm += struct.pack('<16f', *m)
    ibm_acc = add(bytes(ibm), 5126, 'MAT4', nb)
    skin = dict(joints=list(range(nb)), inverseBindMatrices=ibm_acc, skeleton=roots[0])
    images, textures_, materials = [], [], []
    if texture:
        w, h, rgba = texture
        pname = os.path.splitext(os.path.basename(out_path))[0] + '.png'
        open(os.path.join(os.path.dirname(out_path), pname), 'wb').write(png(w, h, rgba))
        images.append(dict(uri=pname))
        textures_.append(dict(source=0, sampler=0))
        materials.append(dict(name='Mongo', doubleSided=True, pbrMetallicRoughness=dict(
            baseColorTexture=dict(index=0), metallicFactor=0.0, roughnessFactor=1.0)))
    else:
        materials.append(dict(name='mat', doubleSided=True))
    meshes, mesh_nodes = [], []
    for ai, tbone, mesh, sk, tex in model_meshes(trm):
        attrs = mesh['attrs']
        ip, inn, iu = attrs.index(9), (attrs.index(10) if 10 in attrs else None), (attrs.index(13) if 13 in attrs else None)
        verts, vid, idx = [], {}, []
        for tri in mesh['tris']:
            for v in tri:
                if v not in vid:
                    vid[v] = len(verts)
                    verts.append(v)
                idx.append(vid[v])
        pos, nrm, uv, jts, wts = [], [], [], [], []
        Wb = W[tbone] if (sk is None and tbone is not None) else None
        rigid_local = False
        if Wb is not None:
            # rigid atomics: decide model vs bone-local space by the bounding box against the bone
            ps = mesh['arrays'][9]
            c = [sum(p[k] for p in ps) / len(ps) for k in range(3)]
            rigid_local = sum((c[k]) ** 2 for k in range(3)) < sum((c[k] - Wb[1][k]) ** 2 for k in range(3))
        for v in verts:
            p = list(mesh['arrays'][9][v[ip]])
            # the stored normals point inward (checked: against the centroid and against the triangle winding,
            # which faces outward); flipped, or Blender lights the inside (rendered nearly black)
            n = [-x for x in mesh['arrays'][10][v[inn]]] if inn is not None else [0.0, 1.0, 0.0]
            if rigid_local:
                p = [x + y for x, y in zip(T._vm(p, Wb[0]), Wb[1])]
                n = T._vm(n, Wb[0])
            pos.append(p)
            nrm.append(_unit(n))
            uv.append(list(mesh['arrays'][13][v[iu]]) if iu is not None else [0.0, 0.0])
            if sk:
                bb, ww = sk['bones'][v[ip]], sk['weights'][v[ip]]
                jts.append((list(bb) + [0, 0, 0])[:4])
                wts.append((list(ww) + [0.0, 0.0, 0.0])[:4])
            else:
                jts.append([tbone or 0, 0, 0, 0])
                wts.append([1.0, 0.0, 0.0, 0.0])
        mn = [min(p[k] for p in pos) for k in range(3)]
        mx = [max(p[k] for p in pos) for k in range(3)]
        prim = dict(attributes=dict(
            POSITION=add(b''.join(struct.pack('<3f', *p) for p in pos), 5126, 'VEC3', len(pos), 34962, (mn, mx)),
            NORMAL=add(b''.join(struct.pack('<3f', *n) for n in nrm), 5126, 'VEC3', len(pos), 34962),
            TEXCOORD_0=add(b''.join(struct.pack('<2f', *u) for u in uv), 5126, 'VEC2', len(pos), 34962),
            JOINTS_0=add(b''.join(struct.pack('<4H', *j) for j in jts), 5123, 'VEC4', len(pos), 34962),
            WEIGHTS_0=add(b''.join(struct.pack('<4f', *w) for w in wts), 5126, 'VEC4', len(pos), 34962)),
            indices=add(b''.join(struct.pack('<I', i) for i in idx), 5125, 'SCALAR', len(idx), 34963),
            material=0)
        meshes.append(dict(name='atomic%d' % ai, primitives=[prim]))
        nodes.append(dict(name='mesh_atomic%d' % ai, mesh=len(meshes) - 1, skin=0))
        mesh_nodes.append(len(nodes) - 1)
    # animations
    anims = []
    hidx = {h: i for i, h in bnames.items()}
    for c in clips:
        samplers, chans = [], []
        for bh, typ, keys in c['channels']:
            if bh not in hidx or typ > 7 or not keys:
                continue
            b = hidx[bh]
            times = [t for t, _ in keys]
            tacc = add(b''.join(struct.pack('<f', t) for t in times), 5126, 'SCALAR', len(times), None,
                       ([min(times)], [max(times)]))
            if typ & 4:
                qs, prev = [], None
                for _, kd in keys:
                    q = T.key_quat(kd)
                    n = math.sqrt(sum(x * x for x in q)) or 1.0
                    q = [x / n for x in q]
                    if prev and sum(a * b2 for a, b2 in zip(q, prev)) < 0:
                        q = [-x for x in q]
                    prev = q
                    qs.append(q)
                samplers.append(dict(input=tacc, output=add(b''.join(struct.pack('<4f', *q) for q in qs), 5126,
                                                             'VEC4', len(qs)), interpolation='LINEAR'))
                chans.append(dict(sampler=len(samplers) - 1, target=dict(node=b, path='rotation')))
            if typ & 2:
                o = 8 if typ & 4 else 0
                ts = [struct.unpack_from('<3f', kd, o) for _, kd in keys]
                samplers.append(dict(input=tacc, output=add(b''.join(struct.pack('<3f', *t) for t in ts), 5126,
                                                             'VEC3', len(ts)), interpolation='LINEAR'))
                chans.append(dict(sampler=len(samplers) - 1, target=dict(node=b, path='translation')))
        if chans:
            anims.append(dict(name=c['name'], samplers=samplers, channels=chans,
                              extras={'seconds': c['seconds'], 'events': c['events']}))
    binname = os.path.splitext(os.path.basename(out_path))[0] + '.bin'
    open(os.path.join(os.path.dirname(out_path), binname), 'wb').write(bytes(buf))
    g = dict(asset=dict(version='2.0', generator='shrek_collision_tools trm2gltf'),
             scene=0, scenes=[dict(nodes=roots + mesh_nodes)], nodes=nodes, meshes=meshes, skins=[skin],
             materials=materials, buffers=[dict(uri=binname, byteLength=len(buf))], bufferViews=views,
             accessors=accs, animations=anims)
    if images:
        g.update(images=images, textures=textures_, samplers=[dict(magFilter=9729, minFilter=9729)])
    json.dump(g, open(out_path, 'w'), indent=1)
    return g


def _unit(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v] if n > 1e-9 else [0.0, 1.0, 0.0]


# ---------------- glTF -> clips ----------------

def _read_acc(g, bins, a):
    acc = g['accessors'][a]
    bv = g['bufferViews'][acc['bufferView']]
    data = bins[bv['buffer']]
    off = bv.get('byteOffset', 0) + acc.get('byteOffset', 0)
    n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[acc['type']]
    fmt = {5126: 'f', 5123: 'H', 5125: 'I', 5121: 'B'}[acc['componentType']]
    size = struct.calcsize('<' + fmt)
    stride = bv.get('byteStride', size * n)
    return [struct.unpack_from('<%d%s' % (n, fmt), data, off + stride * i) for i in range(acc['count'])]


def load_gltf(path):
    """(json, [buffer bytes]) of a .gltf (external or data-URI buffers) or .glb."""
    raw = open(path, 'rb').read()
    if raw[:4] == b'glTF':
        jl = struct.unpack_from('<I', raw, 12)[0]
        g = json.loads(raw[20:20 + jl])
        o = 20 + jl
        bl = struct.unpack_from('<I', raw, o)[0]
        return g, [raw[o + 8:o + 8 + bl]]
    g = json.loads(raw)
    bins = []
    for b in g['buffers']:
        u = b['uri']
        if u.startswith('data:'):
            bins.append(base64.b64decode(u.split(',', 1)[1]))
        else:
            bins.append(open(os.path.join(os.path.dirname(path), u), 'rb').read())
    return g, bins


def gltf_clips(path, trm, offsets, names=None, fps=30.0, rest_translation=True):
    """{clip name: clip dict} from a glTF's animations, for `trm`'s bones (matched by the hash in the node name
    'bNN_name_HASH' or its extras). Rotations are resampled at `fps` from the glTF's samplers (LINEAR / STEP /
    CUBICSPLINE value parts); each bone gets a type 6 channel with `offsets` (own bone offsets) as translation unless
    the glTF animates that bone's translation (the pelvis drop). Only the animations in `names` (default all)."""
    g, bins = load_gltf(path)
    node_hash = {}
    for i, n in enumerate(g['nodes']):
        h = (n.get('extras') or {}).get('hash')
        if h is None and n.get('name', '').count('_') >= 2:
            try:
                h = int(n['name'].rsplit('_', 1)[1], 16)
            except ValueError:
                h = None
        if h is not None:
            node_hash[i] = h
    out = {}
    for a in g.get('animations', []):
        if names and a['name'] not in names:
            continue
        tracks = {}
        tmax = 0.0
        for ch in a['channels']:
            node = ch['target'].get('node')
            if node not in node_hash or ch['target']['path'] not in ('rotation', 'translation'):
                continue
            s = a['samplers'][ch['sampler']]
            ts = [x[0] for x in _read_acc(g, bins, s['input'])]
            vs = _read_acc(g, bins, s['output'])
            if s.get('interpolation') == 'CUBICSPLINE':
                vs = vs[1::3]
            tracks.setdefault(node_hash[node], {})[ch['target']['path']] = (ts, vs, s.get('interpolation', 'LINEAR'))
            tmax = max(tmax, ts[-1])
        seconds = (a.get('extras') or {}).get('seconds', tmax) or tmax
        n = max(1, int(round(seconds * fps)))
        chans = []
        for h, tr in tracks.items():
            if h not in offsets:
                continue
            keys, prev = [], None
            for i in range(n + 1):
                t = seconds * i / n
                if 'rotation' in tr:
                    q = _interp(tr['rotation'], t, True)
                else:
                    q = None
                if q is None:
                    continue
                if prev and sum(x * y for x, y in zip(q, prev)) < 0:
                    q = [-x for x in q]
                prev = q
                if 'translation' in tr:
                    tl = struct.pack('<3f', *_interp(tr['translation'], t, False))
                else:
                    tl = offsets[h]
                keys.append((t, T.quat_key(q) + tl))
            if keys:
                chans.append((h, 6, keys))
        ev = [tuple(e) for e in (a.get('extras') or {}).get('events', [])]
        out[a['name']] = dict(hash=T.fnv1a(a['name']), seconds=seconds, channels=chans, events=ev, name=a['name'])
    return out


def _interp(track, t, quat):
    ts, vs, mode = track
    if t <= ts[0]:
        v = vs[0]
    elif t >= ts[-1]:
        v = vs[-1]
    else:
        i = 1
        while ts[i] < t:
            i += 1
        a, b = vs[i - 1], vs[i]
        f = 0.0 if mode == 'STEP' else (t - ts[i - 1]) / (ts[i] - ts[i - 1])
        if quat and sum(x * y for x, y in zip(a, b)) < 0:
            b = [-x for x in b]
        v = [x + (y - x) * f for x, y in zip(a, b)]
    v = list(v)
    if quat:
        n = math.sqrt(sum(x * x for x in v)) or 1.0
        v = [x / n for x in v]
    return v


def _edited(old, new, until, tol=3.0):
    """True if `new` differs from `old` by more than `tol` degrees (rotation) or 0.01 units (translation) on any
    of old's bones at 60 samples per second up to `until` seconds."""
    nc = {h: keys for h, typ, keys in new['channels']}
    n = max(2, int(until * 60))
    for h, typ, keys in old['channels']:
        if h not in nc:
            return True
        for i in range(n + 1):
            t = until * i / n
            qa, ta = T._sample(keys, t, typ)
            qb, tb = T._sample(nc[h], t, 6)
            if qa and math.degrees(2 * math.acos(min(1.0, abs(sum(x * y for x, y in zip(qa, qb)))))) > tol:
                return True
            if ta and sum((x - y) ** 2 for x, y in zip(ta, tb)) > 1e-4:
                return True
    return False


def apply_overrides(clips, path, trm, offsets, fps=30.0):
    """`clips` (list of clip dicts) with every clip that `path` (a glTF / GLB saved from Blender) animates under the
    same name replaced, when it differs from the built clip by more than 3 degrees anywhere (the 30 fps resampling of
    off-grid keys moves fast limbs up to 2) (an untouched round trip through Blender stays
    exact). Each replacement keeps the built clip's bone set (upper-body clips must not touch the legs;
    Blender writes every bone), events and length (Blender rounds to its frame rate; a longer Blender action lengthens
    the clip). Returns (new list, [replaced names])."""
    by_name = {CLIP_NAMES.get(c['hash'], '%08X' % c['hash']): i for i, c in enumerate(clips)}
    back = gltf_clips(path, trm, offsets, names=set(by_name), fps=fps)
    out, done = list(clips), []
    for n, b in back.items():
        old = clips[by_name[n]]
        bones = {h for h, _, _ in old['channels']}
        # Blender ends an action on a whole frame (0.933 s -> 0.9): within a frame and a half keep the built length
        # and hold the last pose to it (stretching the keys shifted every pose, up to 13 degrees)
        seconds = old['seconds'] if abs(b['seconds'] - old['seconds']) < 1.5 / fps else b['seconds']
        if not _edited(old, b, min(b['seconds'], old['seconds'])):
            continue                                     # unchanged in Blender: keep the built clip exactly
        chans = []
        for h, typ, keys in b['channels']:
            if h not in bones:
                continue
            keys = [(t, kd) for t, kd in keys if t <= seconds + 1e-6]
            if keys[-1][0] < seconds - 1e-6:
                keys.append((seconds, keys[-1][1]))
            chans.append((h, typ, keys))
        if not chans:
            continue
        out[by_name[n]] = dict(hash=old['hash'], seconds=seconds, channels=chans, events=list(old['events']))
        done.append(n)
    return out, done


def level_frames(trm):
    """World matrices [(rows, position)] of a level model's frames. Level header (2026-11-15, r04_suburbs): the
    atomic table at +0x98 (8 bytes each {u16 frame, u16 atomic}), then a table of 8-byte records ({u16, u16,
    u32 ARGB}; 493 in Suburbs, meaning unknown), then the frames' u16 parents (-1 = root) and their 4x4 BE matrices
    (local to the parent; header count [5] frames), then other data up to the first atomic chunk. The matrices are
    found as the run of `frames` affine 4x4s (last column 0 0 0 1) and the parents just before them."""
    d = trm.d
    nb = trm.counts[5]
    start = 0x98 + 8 * trm.counts[2]

    def affine(o):
        m = struct.unpack_from('>16f', d, o)
        return m[3] == 0 and m[7] == 0 and m[11] == 0 and m[15] == 1.0
    mo = None
    o = start
    while o + 64 * nb <= len(d):
        if affine(o) and all(affine(o + 64 * k) for k in range(1, nb)):
            mo = o
            break
        o += 4
    assert mo is not None, 'level frames not found'
    par = struct.unpack_from('>%dh' % nb, d, mo - 2 * nb)
    W = []
    for b in range(nb):
        m = struct.unpack_from('>16f', d, mo + 64 * b)
        R, P = [list(m[0:3]), list(m[4:7]), list(m[8:11])], list(m[12:15])
        if par[b] >= 0:
            PR, PP = W[par[b]]
            R, P = T._mm(R, PR), [x + y for x, y in zip(T._vm(P, PR), PP)]
        W.append((R, P))
    return W


def export_static(trm, out_path, texdict=None):
    """A level (no skin, no clips) to glTF in GAME space (X negated: level models are stored X-mirrored relative to
    the collision and the game world; checked on Suburbs): every atomic placed by its frame (header atomic table -> bone),
    one material per texture name, textures decoded from `texdict` (.tex bytes) into PNGs beside the .gltf
    (formats the decoder does not know yet are left untextured). Returns (gltf dict, missing texture names)."""
    W = level_frames(trm)
    buf = bytearray()
    views, accs = [], []

    def add(data, comp, typ, count, target=None, minmax=None):
        while len(buf) % 4:
            buf.append(0)
        views.append(dict(buffer=0, byteOffset=len(buf), byteLength=len(data), **({'target': target} if target else {})))
        buf.extend(data)
        a = dict(bufferView=len(views) - 1, componentType=comp, count=count, type=typ)
        if minmax:
            a['min'], a['max'] = minmax
        accs.append(a)
        return len(accs) - 1

    base = os.path.splitext(os.path.basename(out_path))[0]
    folder = os.path.dirname(out_path)
    mats, mat_of, images, textures_, missing = [], {}, [], [], []

    def material(tex):
        if tex in mat_of:
            return mat_of[tex]
        m = dict(name=tex or 'none', doubleSided=True, pbrMetallicRoughness=dict(metallicFactor=0.0,
                                                                               roughnessFactor=1.0))
        if tex and texdict:
            try:
                w, h, rgba = decode_texture(texdict, tex)
                fn = '%s_%s.png' % (base, ''.join(c if c.isalnum() else '_' for c in tex))
                open(os.path.join(folder, fn), 'wb').write(png(w, h, rgba))
                images.append(dict(uri=fn))
                textures_.append(dict(source=len(images) - 1, sampler=0))
                m['pbrMetallicRoughness']['baseColorTexture'] = dict(index=len(textures_) - 1)
            except (KeyError, ValueError):
                missing.append(tex)
        mats.append(m)
        mat_of[tex] = len(mats) - 1
        return mat_of[tex]

    nodes, meshes = [], []
    for ai, tbone, mesh, sk, tex in model_meshes(trm):
        attrs = mesh['attrs']
        ip, iu = attrs.index(9), (attrs.index(13) if 13 in attrs else None)
        ic = attrs.index(11) if 11 in attrs else None
        R, P = W[tbone] if tbone is not None and tbone < len(W) else ([[1, 0, 0], [0, 1, 0], [0, 0, 1]], [0, 0, 0])
        texs = mesh.get('texs') or [tex]
        prims = []
        for li, tris in enumerate(mesh['dl_tris']):             # one primitive per display list = material
            verts, vid, idx = [], {}, []
            for tri in tris:
                for v in tri:
                    if v not in vid:
                        vid[v] = len(verts)
                        verts.append(v)
                    idx.append(vid[v])
            if not idx:
                continue
            pos, uv, col = [], [], []
            for v in verts:
                p = [x + y for x, y in zip(T._vm(mesh['arrays'][9][v[ip]], R), P)]
                pos.append([-p[0], p[1], p[2]])          # level models are X-mirrored vs the game world / .wcol
                uv.append(list(mesh['arrays'][13][v[iu]]) if iu is not None else [0.0, 0.0])
                if ic is not None:
                    col.append(mesh['arrays'][11][v[ic]])
            mn = [min(p[k] for p in pos) for k in range(3)]
            mx = [max(p[k] for p in pos) for k in range(3)]
            att = dict(
                POSITION=add(b''.join(struct.pack('<3f', *p) for p in pos), 5126, 'VEC3', len(pos), 34962, (mn, mx)),
                TEXCOORD_0=add(b''.join(struct.pack('<2f', *u) for u in uv), 5126, 'VEC2', len(pos), 34962))
            if col:                                          # baked vertex lighting (RGBA bytes)
                att['COLOR_0'] = add(b''.join(bytes(c) for c in col), 5121, 'VEC4', len(col), 34962)
                accs[att['COLOR_0']]['normalized'] = True
            t = texs[li] if li < len(texs) else tex
            prims.append(dict(attributes=att, material=material(t),
                              indices=add(b''.join(struct.pack('<I', i) for i in idx), 5125, 'SCALAR', len(idx),
                                          34963)))
        if not prims:
            continue
        meshes.append(dict(name='atomic%d' % ai, primitives=prims))
        nodes.append(dict(name='atomic%d_%s' % (ai, tex), mesh=len(meshes) - 1))
    binname = base + '.bin'
    open(os.path.join(folder, binname), 'wb').write(bytes(buf))
    g = dict(asset=dict(version='2.0', generator='shrek_collision_tools trm2gltf'), scene=0,
             scenes=[dict(nodes=list(range(len(nodes))))], nodes=nodes, meshes=meshes, materials=mats,
             buffers=[dict(uri=binname, byteLength=len(buf))], bufferViews=views, accessors=accs)
    if images:
        g.update(images=images, textures=textures_, samplers=[dict(magFilter=9729, minFilter=9729)])
    json.dump(g, open(out_path, 'w'), indent=1)
    return g, missing


def main(a):
    import pak
    if a[0] == 'level':                                     # level <id> <out dir>, e.g. level r04_suburbs blender/r04
        pk = pak.Pak(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_mod', 'files', 'Packfile.dat'))
        lid, out = a[1], a[2]
        os.makedirs(out, exist_ok=True)
        m = T.Trm(pk.get('gcn/levels/%s/%s.trm' % (lid, lid)))
        tex = pk.get('gcn/textures/%s/%s.tex' % (lid, lid))
        g, missing = export_static(m, os.path.join(out, lid + '.gltf'), tex)
        print('%s: %d meshes, %d materials, %d textures; not decoded: %d %s' % (
            lid, len(g['meshes']), len(g['materials']), len(g.get('images', [])), len(missing), missing[:8]))
        return
    if a[0] == 'mongo':
        import giantgingy_assets as G
        out = a[1]
        os.makedirs(out, exist_ok=True)
        pk = pak.Pak(G.PACK)
        m = T.Trm(pk.get(G.SELECT_MODEL))                   # Mongo with the built clips
        tex = decode_texture(pk.get(G.SUBURBS_TEX), 'Mongo')
        clips = []
        for c in m.clips:
            c = dict(c)
            c['name'] = CLIP_NAMES.get(c['hash'], '%08X' % c['hash'])
            clips.append(c)
        g = export(m, clips, os.path.join(out, 'mongo.gltf'), tex)
        print('%s: %d nodes, %d meshes, %d animations' % (os.path.join(out, 'mongo.gltf'), len(g['nodes']),
                                                          len(g['meshes']), len(g['animations'])))
    elif a[0] == 'export':
        pk = pak.Pak(a[1])
        m = T.Trm(pk.get(a[2]))
        tex = None
        if '--tex' in a:
            i = a.index('--tex')
            tex = decode_texture(pk.get(a[i + 1]), a[i + 2])
        clips = [dict(c, name=CLIP_NAMES.get(c['hash'], '%08X' % c['hash'])) for c in m.clips]
        export(m, clips, a[3], tex)


CLIP_NAMES = {T.fnv1a(n): n for n in (
    'walk', 'idle', 'jumpfromidle', 'jumpfromrun', 'freefall', 'landfromjump', 'victory', 'spin', 'boost', 'freeze',
    'shakefist', 'lookbackleft', 'lookbackright', 'meleeswing', 'meleethrow', 'softknockleft', 'softknockright',
    'neutral', 'landfromjumprun', 'run', 'reverse', 'skidstart', 'skidloop', 'skidend', 'cheer', 'stance')}

if __name__ == '__main__':
    main(sys.argv[1:])
