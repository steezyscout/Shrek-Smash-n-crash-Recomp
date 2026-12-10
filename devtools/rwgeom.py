"""Write RenderWare GameCube geometry: native display lists, atomics, and whole level models (.trm).

Format (decoded 2026-11-15 on gcn/levels/r04_suburbs/r04_suburbs.trm; reader: trm2gltf.native_mesh / model_meshes):
  Atomic 0x14 { struct 16 (copied from a template: runtime words, flags 5), Geometry 0x0F {...}, Ext 0x03 {plugin
  0x0544F5201 'TOR' 28-byte payload: 6 x u32 0, f32 draw distance (400), f32 1/distance} }
  Geometry 0x0F { struct 40 {u32 flags 0x0101004F (bit 0 = strips: cleared for lists), u32 triangles, u32 vertices,
                  u32 morph targets 1, vec4 bounding sphere (x, y, z, r), u32 0, u32 0},
                  MatList 0x08 { struct {u32 count, count x s32 -1}, Material 0x07 x count },
                  Ext 0x03 { BinMesh 0x50E {u32 flags (1 strips, 0 lists), u32 meshes, u32 total indices,
                             meshes x {u32 indices, u32 material}}, Native 0x510 { struct 1 {payload} } } }
  Material 0x07 { struct 28 {u32 0, RGBA colour, u32 (runtime), u32 textured, f32 1, f32 1, f32 1},
                  Texture 0x06 { struct 4 {u32 0x00011104 filter/address}, String 0x02 name (NUL, padded to 4),
                                 String 0x02 mask, Ext }, Ext }
  Native payload: u32 LE 6, u32 LE header size (12 + 8 x attributes + 8 x display lists), u32 LE data size (all after the tables), u8 0, u8 0xFF,
  u16 BE serial (unique per geometry, 1-based), u32 BE 1, u32 BE attribute count, attributes {u32 BE offset, attr
  (9 position 12 B BE floats, 11 colour RGBA8, 13 UV 8 B BE floats), element size, index type (2 u8, 3 u16), 0},
  display lists {u32 BE offset, u32 BE size} (one per material), then the lists and arrays, each 32-byte aligned
  (offsets from the end of the tables). Display list: 0x90 triangles / 0x98 strip / 0xA0 fan, u16 BE count,
  count x one index per attribute.
"""
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trm2gltf as X          # noqa: E402

VER = 0x1803FFFF


def chunk(t, payload):
    return struct.pack('<3I', t, len(payload), VER) + payload


def _pad32(b):
    return b + bytes((-len(b)) % 32)


def _arr_bytes(attr, vals):
    if attr == 11:
        return b''.join(bytes(c) for c in vals)
    return b''.join(struct.pack('>%df' % len(v), *v) for v in vals)


ELEM = {9: 12, 10: 12, 11: 4, 13: 8}       # 10 = normals (3 BE floats; characters, e.g. Mongo's body)


def native_payload(mesh, serial, attrs=None):
    """Payload of a 0x510 chunk for mesh = {'arrays': {attr: values} (9 positions, optional 11 colours RGBA8,
    optional 13 UVs), 'corners': [index per attribute in attribute order], 'lists': per material, triangles as
    corner numbers}. Each attribute keeps its own array and index (u8 up to 256 entries, else u16), as the stock
    files; triangles are written as greedy 0x98 strips."""
    attrs = [a for a in (attrs or (9, 11, 13)) if mesh['arrays'].get(a) is not None]
    vals = [mesh['arrays'][a] for a in attrs]
    wide = [len(v) > 256 for v in vals]
    dls = []
    for tris in mesh['lists']:
        dl = bytearray()
        for strip in stripify(tris):
            dl += struct.pack('>BH', 0x98, len(strip))
            for c in strip:
                for k, i in enumerate(mesh['corners'][c]):
                    dl += struct.pack('>H' if wide[k] else '>B', i)
        dls.append(_pad32(bytes(dl)))
    data, dl_tab, at_tab = b'', [], []
    for dl in dls:
        dl_tab.append((len(data), len(dl)))
        data += dl
    for k, a in enumerate(attrs):
        at_tab.append((len(data), a, ELEM[a], 3 if wide[k] else 2))
        data += _pad32(_arr_bytes(a, vals[k]))
    # header size = the bytes the reader takes before the data: 12 + 8 per attribute + 8 per display list (checked on
    # 826 stock meshes; the reader at 0x80129928 reads exactly that many, then the data). A fixed 0x24 + 8 per list
    # (right only for 3 attributes) made 2-attribute meshes unreadable: null geometry, crash at 0x8014736C.
    head = struct.pack('<3I', 6, 12 + 8 * len(attrs) + 8 * len(dls), len(data)) +         struct.pack('>BBHII', 0, 0xFF, serial, 1, len(attrs))
    head += b''.join(struct.pack('>IBBBB', o, a, s, it, 0) for o, a, s, it in at_tab)
    head += b''.join(struct.pack('>II', o, s) for o, s in dl_tab)
    return head + data


def make_mesh(pos, col, uv, lists):
    """A mesh dict for native_payload from per-corner data (one entry per triangle corner number used in `lists`):
    each attribute's values are de-duplicated on their own."""
    arrays, idx = {}, []
    for a, vals in ((9, pos), (11, col), (13, uv)):
        if vals is None:
            continue
        uniq, ids = {}, []
        for v in vals:
            v = tuple(v)
            if v not in uniq:
                uniq[v] = len(uniq)
            ids.append(uniq[v])
        arrays[a] = list(uniq)
        idx.append(ids)
    corners = list(zip(*idx))
    return dict(arrays=arrays, corners=corners, lists=lists)


def _same_winding(a, b):
    return b in ((a[0], a[1], a[2]), (a[1], a[2], a[0]), (a[2], a[0], a[1]))


_STRIPS = {}                     # (stripify's answers this run: geometry_chunk asks twice for each mesh)
_KEPT = None                     # strips_keep: [file, {digest: strips} read from it, {digest: strips} asked for this run]


def strips_keep(path):
    """Keep stripify's answers in the file `path` between runs (2026-12-09, the level editor's Test, user: "speed up
    the testing and loading the custom track from editor": 0.7 of an export's 6 s; most meshes of a track are the same
    from one test to the next). An answer is found by the triangles' digest and the stripper's own code (a changed
    _stripify asks nothing of old files), so a run with the file gives what a run without it gives. strips_save()
    writes the file at the end: the answers this run asked for, the others dropped."""
    global _KEPT
    import json
    have = {}
    try:
        with open(path, 'r') as f:
            have = json.load(f)
        if not isinstance(have, dict):
            have = {}
    except Exception:                                    # (no file yet, cut short, another version's)
        have = {}
    _KEPT = [path, have, {}]


def strips_save():
    import json
    import os
    if _KEPT is None or (_KEPT[2].keys() == _KEPT[1].keys()):
        return
    try:
        os.makedirs(os.path.dirname(_KEPT[0]) or '.', exist_ok=True)
        tmp = _KEPT[0] + '.tmp%d' % os.getpid()
        with open(tmp, 'w') as f:
            json.dump(_KEPT[2], f, separators=(',', ':'))
        os.replace(tmp, _KEPT[0])
    except OSError:
        pass


_CODE_SIG = None


def _code_sig(c):
    """A code object's bytes and constants, the same from run to run (a nested code object's repr has its address)."""
    return b'|'.join([c.co_code] + [_code_sig(k) if hasattr(k, 'co_code') else repr(k).encode() for k in c.co_consts])


def _strips_digest(tris):
    import hashlib
    global _CODE_SIG
    if _CODE_SIG is None:
        _CODE_SIG = hashlib.sha1(_code_sig(_stripify.__code__)).digest()
    return hashlib.sha1(_CODE_SIG + repr(tris).encode()).hexdigest()


def stripify(tris):
    """Greedy triangle strips with GX winding (strip triangle i = (v[i], v[i+1], v[i+2]) for even i,
    (v[i+1], v[i], v[i+2]) for odd i; trm2gltf.native_mesh reads them back that way). Returns vertex lists."""
    tris = [tuple(t) for t in tris]
    key = tuple(tris)
    if key in _STRIPS:
        return [list(s) for s in _STRIPS[key]]
    if len(_STRIPS) > 4000:
        _STRIPS.clear()
    dk = _strips_digest(tris) if _KEPT is not None else None
    strips = _KEPT[1].get(dk) if dk else None
    if strips is not None and not (isinstance(strips, list) and all(isinstance(s, list) for s in strips)):
        strips = None                                    # (not a strips list: made anew)
    if strips is None:
        strips = _stripify(tris)
    if dk:
        _KEPT[2][dk] = strips
    _STRIPS[key] = [list(s) for s in strips]
    return [list(s) for s in strips]


def _stripify(tris):
    by_edge = {}
    for k, (a, b, c) in enumerate(tris):
        for e in ((a, b), (b, c), (c, a)):
            by_edge.setdefault(frozenset(e), []).append(k)
    used = [False] * len(tris)
    strips = []

    def grow(seq):
        while True:
            e = frozenset((seq[-2], seq[-1]))
            nxt = None
            for k in by_edge.get(e, ()):
                if used[k]:
                    continue
                d = [v for v in tris[k] if v not in e]
                if len(d) != 1:
                    continue
                cand = seq + [d[0]]
                i = len(cand) - 3
                t = (cand[i], cand[i + 1], cand[i + 2]) if i % 2 == 0 else (cand[i + 1], cand[i], cand[i + 2])
                if _same_winding(tris[k], t):
                    nxt = (k, d[0])
                    break
            if nxt is None:
                return seq
            used[nxt[0]] = True
            seq.append(nxt[1])

    order = sorted(range(len(tris)), key=lambda k: sum(1 for e in ((tris[k][0], tris[k][1]), (tris[k][1], tris[k][2]),
                                                                     (tris[k][2], tris[k][0]))
                                                         if len(by_edge[frozenset(e)]) > 1))
    for k in order:
        if used[k]:
            continue
        best = None
        for r in range(3):                                   # the start rotation that grows longest
            a, b, c = tris[k][r:] + tris[k][:r]
            used[k] = True
            snap = used[:]
            seq = grow([a, b, c])
            if best is None or len(seq) > len(best[0]):
                best = (seq, used[:])
            used[:] = snap
        strips.append(best[0])
        used[:] = best[1]
    return strips


def texture_chunk(name):
    def string(s):
        b = s.encode('latin1') + b'\0'
        return chunk(2, b + bytes((-len(b)) % 4))
    return chunk(6, chunk(1, struct.pack('<I', 0x00011104)) + string(name) + string('') + chunk(3, b''))


def material_chunk(tex, rgba=(255, 255, 255, 255)):
    st = struct.pack('<I', 0) + bytes(rgba) + struct.pack('<II3f', 0, 1 if tex else 0, 1.0, 1.0, 1.0)
    return chunk(7, chunk(1, st) + (texture_chunk(tex) if tex else b'') + chunk(3, b''))


MATFX_UVTRANSFORM = struct.pack('<3I', 5, 5, 0)   # MatFX plugin (0x120): effect type 5 (UV transform), effects 5 + 0
                                                   # (none): stock scrolling water / lava; the level's .uvanim drives it


def material_from(template, tex, uv_anim=False):
    """A stock material chunk with its texture name replaced (keeps the material struct, the texture's filter word and
    its extension plugins, e.g. 0x110 = 0x0FB0 on every Suburbs texture). uv_anim: its extension is the MatFX UV
    transform instead (as stock Suburbs water / Dragon's Lair lava: the texture scrolls as the .uvanim says; the
    atomic needs atomic_chunk(..., matfx=True))."""
    d = template
    parts = list(X.rw_chunks(d, 12, len(d)))
    out = b''
    if uv_anim:
        parts = [p for p in parts if p[0] != 3]
    for t, a, s in parts:
        if t == 6:
            tparts = list(X.rw_chunks(d, a + 12, a + 12 + s))
            strings = [k for k, (t2, _, _) in enumerate(tparts) if t2 == 2]
            body = b''
            for k, (t2, a2, s2) in enumerate(tparts):
                if strings and k == strings[0]:
                    b = tex.encode('latin1') + b'\0'
                    body += chunk(2, b + bytes((-len(b)) % 4))
                else:
                    body += d[a2:a2 + 12 + s2]
            out += chunk(6, body)
        else:
            out += d[a:a + 12 + s]
    if uv_anim:
        out += chunk(3, chunk(0x120, MATFX_UVTRANSFORM))
    return chunk(7, out)


def texture_name(material):
    """A material chunk's texture name (its Texture's first String), else None."""
    d = material
    for t, a, s in X.rw_chunks(d, 12, len(d)):
        if t == 6:
            for t2, a2, s2 in X.rw_chunks(d, a + 12, a + 12 + s):
                if t2 == 2:
                    return d[a2 + 12:a2 + 12 + s2].split(b'\0')[0].decode('latin1')
    return None


def retexture(d, names):
    """A chunk (an atomic or a geometry, bytes) with its materials' textures renamed: names {old: new} (any case; SnC
    Track Editor: an object's own textures, "retex"). The material keeps its struct, filter word and extensions
    (material_from); the chunks round it are resized, their versions kept. No names: d as it is."""
    low = {str(k).lower(): v for k, v in (names or {}).items()}
    if not low:
        return d

    def walk(a, e):
        out = b''
        for t, at, s in X.rw_chunks(d, a, e):
            c = d[at:at + 12 + s]
            if t == 7:
                n = texture_name(c)
                if n is not None and n.lower() in low:
                    c = material_from(c, low[n.lower()])
            elif t in (0x14, 0x0F, 0x08):
                body = walk(at + 12, at + 12 + s)
                c = struct.pack('<3I', t, len(body), struct.unpack_from('<I', d, at + 8)[0]) + body
            out += c
        return out
    return walk(0, len(d))


def scale_uvs(d, names, size):
    """A chunk (an atomic or a geometry, bytes) with the UVs its materials of the textures `names` (any case) draw with
    divided by size (w, l): those textures look that many times larger (SnC Track Editor: an object's own textures'
    size, "retex_size", user 2026-12-09). Display list k draws material k (checked on the stock movers and lever); a
    UV the other materials share is scaled too. Floats only (8-byte UVs); anything else is left as it is."""
    low = {str(n).lower() for n in (names or ())}
    su, sv = float(size[0]), float(size[1])
    mv = tuple(float(x) for x in size[2:5]) if len(size) >= 5 and any(size[2:5]) else None   # (then turned + moved: uv_move)
    if not low or (su == 1.0 and sv == 1.0 and not mv) or su <= 0 or sv <= 0:
        return d
    d = bytearray(d)

    def mesh(pl, mats):
        hs, ds = struct.unpack_from('<2I', d, pl + 4)
        na, = struct.unpack_from('>I', d, pl + 20)
        tabs = [struct.unpack_from('>IBBBB', d, pl + 24 + 8 * i) for i in range(na)]
        nd = (hs - 12 - 8 * na) // 8
        dls = [struct.unpack_from('>II', d, pl + 24 + 8 * na + 8 * i) for i in range(nd)]
        base = pl + 12 + hs
        if any(it not in (2, 3) for _, _, _, it, _ in tabs):
            return
        widths = [1 if it == 2 else 2 for _, _, _, it, _ in tabs]
        k_uv = next((i for i, t in enumerate(tabs) if t[1] == 13), None)
        if k_uv is None or tabs[k_uv][2] != 8:
            return
        used = set()
        for m, (o, ln) in enumerate(dls):
            if m >= len(mats) or (mats[m] or '').lower() not in low:
                continue
            p, e = base + o, base + o + ln
            while p < e:
                op = d[p]
                if op in (0x90, 0x98, 0xA0) or (op & 0xF8) in (0x90, 0x98, 0xA0):
                    n, = struct.unpack_from('>H', d, p + 1)
                    p += 3
                    for _ in range(n):
                        q = p
                        for i, w in enumerate(widths):
                            if i == k_uv:
                                used.add(d[q] if w == 1 else struct.unpack_from('>H', d, q)[0])
                            q += w
                        p = q
                else:
                    p += 1                                   # (0: padding)
        starts = sorted([t[0] for t in tabs] + [o for o, _ in dls] + [ds])
        o = tabs[k_uv][0]
        end = min(v for v in starts if v > o)
        for i in used:
            a = base + o + 8 * i
            if a + 8 <= base + end:
                u, v = struct.unpack_from('>2f', d, a)
                u, v = u / su, v / sv
                if mv:
                    r = math.radians(mv[2])
                    u, v = math.cos(r) * u - math.sin(r) * v + mv[0], math.sin(r) * u + math.cos(r) * v + mv[1]
                struct.pack_into('>2f', d, a, u, v)

    def walk(a, e):
        for t, at, s in X.rw_chunks(bytes(d), a, e):
            if t == 0x0F:
                mats = [texture_name(m) for m in materials_of(bytes(d[at:at + 12 + s]))]
                for t2, x2, y2 in X.rw_chunks(bytes(d), at + 12, at + 12 + s):
                    if t2 == 3:
                        for t3, x3, y3 in X.rw_chunks(bytes(d), x2 + 12, x2 + 12 + y2):
                            if t3 == 0x510:
                                for t4, x4, y4 in X.rw_chunks(bytes(d), x3 + 12, x3 + 12 + y3):
                                    if t4 == 1:
                                        mesh(x4 + 12, mats)
            elif t == 0x14:
                walk(at + 12, at + 12 + s)
    if struct.unpack_from('<I', d, 0)[0] == 0x0F:
        walk(0, len(d))
    else:
        walk(12, len(d))
    return bytes(d)


def materials_of(atomic):
    """The material chunks (bytes) of an atomic, in order."""
    d = atomic
    out = []

    def walk(a, e):
        for t, at, s in X.rw_chunks(d, a, e):
            if t == 7:
                out.append(d[at:at + 12 + s])
            elif t in (0x0F, 0x08):
                walk(at + 12, at + 12 + s)
    walk(12, len(d))
    return out


def geometry_chunk(mesh, texnames, serial, flags=0x0101004F, materials=None):
    """materials: material chunks (bytes, one per list) used as they are; else made from texnames."""
    lists = mesh['lists']
    pos = mesh['arrays'][9]
    ntri = sum(len(t) for t in lists)
    used = sorted(set(mesh['corners'][c][0] for t in lists for tri in t for c in tri))
    c = [sum(pos[i][k] for i in used) / max(1, len(used)) for k in range(3)]
    r = max((math.sqrt(sum((pos[i][k] - c[k]) ** 2 for k in range(3))) for i in used), default=0.0)
    st = struct.pack('<4I4f2I', flags, ntri, len(mesh['corners']), 1, c[0], c[1], c[2], r, 0, 0)
    ml = chunk(1, struct.pack('<I', len(lists)) + struct.pack('<i', -1) * len(lists))
    ml = chunk(8, ml + b''.join(materials if materials else [material_chunk(t) for t in texnames]))
    nidx = [sum(len(s) for s in stripify(t)) for t in lists]
    bm = struct.pack('<3I', 1, len(lists), sum(nidx)) + b''.join(struct.pack('<II', n, k)
                                                                for k, n in enumerate(nidx))
    ext = chunk(3, chunk(0x50E, bm) + chunk(0x510, chunk(1, native_payload(mesh, serial))))
    return chunk(0x0F, chunk(1, st) + ml + ext)


def tor_ext(distance, flags=0, matfx=False):
    """Atomic extension with the 'TOR' plugin (0x0544F5201): struct {u32 0, u32 0, u32 flags, f32 draw distance,
    f32 1/distance, u32 0, u32 0}. Stock level atomics use 100-400; the game stops drawing the atomic beyond it
    (2026-11-15: test-circuit chunks vanished at 100-250). flags: 0 opaque; 7 on every stock water atomic (Suburbs,
    Swamp: drawn see-through by its vertex alpha), 5 / 6 on Dragon's Lair's light rays and clouds, 8 / 10 on grass
    and windows (2026-12-02 tally). matfx: the MatFX right-to-render (0x1F {0x120, 1}) and MatFX (0x120 {1}) plugins
    first, as every stock atomic whose material scrolls (material_from(..., uv_anim=True))."""
    fx = chunk(0x1F, struct.pack('<2I', 0x120, 1)) + chunk(0x120, struct.pack('<I', 1)) if matfx else b''
    return chunk(3, fx + chunk(0x0544F5201, chunk(1, struct.pack('<3I2f2I', 0, 0, flags, distance, 1.0 / distance, 0, 0))))


def atomic_chunk(template_atomic, geometry, draw_distance=None, flags=0, matfx=False):
    """An atomic: the template atomic's struct and extension (draw-distance plugin) around a new geometry; with
    draw_distance, a fresh plugin with that distance (and tor_ext's flags / matfx) instead."""
    d = template_atomic
    parts = list(X.rw_chunks(d, 12, len(d)))
    st = next(d[a:a + 12 + s] for t, a, s in parts if t == 1)
    ext = tor_ext(draw_distance, flags, matfx) if draw_distance else next(d[a:a + 12 + s] for t, a, s in parts if t == 3)
    return chunk(0x14, st + geometry + ext)


def atomics(d):
    """[(offset, length)] of the atomic chunks of a .trm (characters and levels)."""
    v = d.find(struct.pack('<I', VER))
    while v >= 0 and struct.unpack_from('<I', d, v - 8)[0] != 0x14:
        v = d.find(struct.pack('<I', VER), v + 4)
    return [(a, 12 + s) for t, a, s in X.rw_chunks(d, v - 8, len(d)) if t == 0x14]


def scale_atomic(atomic, f):
    """An atomic (bytes) with its geometry scaled by f about its own origin: the positions (attribute 9, 3 BE floats)
    in its native mesh and the geometry struct's bounding sphere, in place (the sizes stay). SnC Track Editor: a
    drawbridge of another size (its bones' spots are scaled by the clip)."""
    d = bytearray(atomic)

    def walk(a, e):
        for t, at, s in X.rw_chunks(bytes(d), a, e):
            if t == 0x0F:
                st = next((x for t2, x, y in X.rw_chunks(bytes(d), at + 12, at + 12 + s) if t2 == 1 and y == 40), None)
                if st is not None:
                    sp = struct.unpack_from('<4f', d, st + 12 + 16)
                    struct.pack_into('<4f', d, st + 12 + 16, *[v * f for v in sp])
                walk(at + 12, at + 12 + s)
            elif t == 3:
                walk(at + 12, at + 12 + s)
            elif t == 0x510:
                for t2, x, y in X.rw_chunks(bytes(d), at + 12, at + 12 + s):
                    if t2 != 1:
                        continue
                    pl = x + 12
                    hs, ds = struct.unpack_from('<2I', d, pl + 4)
                    na, = struct.unpack_from('>I', d, pl + 20)
                    tabs = [struct.unpack_from('>IBBBB', d, pl + 24 + 8 * i) for i in range(na)]
                    nd = (hs - 12 - 8 * na) // 8
                    starts = sorted([o for o, _, _, _, _ in tabs] + [struct.unpack_from('>I', d, pl + 24 + 8 * na + 8 * i)[0] for i in range(nd)] + [ds])
                    base = pl + 12 + hs
                    for o, attr, size, _, _ in tabs:
                        if attr != 9:
                            continue
                        if size != 12:
                            raise ValueError('positions of %d bytes (not 3 floats)' % size)
                        end = min(v for v in starts if v > o)
                        for q in range(base + o, base + end - 11, 12):
                            struct.pack_into('>3f', d, q, *[v * f for v in struct.unpack_from('>3f', d, q)])
    walk(12, len(d))
    return bytes(d)


def replace_atomics(d, new):
    """The .trm `d` with atomic chunks replaced: new {atomic number: chunk bytes}. The word at +4 is the size of
    the header struct only (first atomic offset - 16, checked on levels and characters), so it stays."""
    out = bytearray()
    last = 0
    for k, (a, ln) in enumerate(atomics(d)):
        if k in new:
            out += d[last:a] + new[k]
            last = a + ln
    out += d[last:]
    return bytes(out)


def reencode(trm_bytes, atomic_index, mesh, texs):
    """Atomic `atomic_index` of a .trm re-encoded from a decoded mesh (trm2gltf.native_mesh dict), keeping its
    arrays, per-attribute indices and material chunks; the strips' degenerate triangles are dropped. For round-trip
    tests."""
    d = trm_bytes
    cid, corners, lists = {}, [], []
    for tris in mesh['dl_tris']:
        out = []
        for tri in tris:
            if len(set(tri)) < 3:
                continue
            t = []
            for v in tri:
                if v not in cid:
                    cid[v] = len(corners)
                    corners.append(v)
                t.append(cid[v])
            out.append(tuple(t))
        lists.append(out)
    m = dict(arrays={a: mesh['arrays'][a] for a in mesh['attrs']}, corners=corners, lists=lists)
    a, ln = atomics(d)[atomic_index]
    tmpl = d[a:a + ln]
    g = tmpl.find(struct.pack('<3I', 1, 40, VER))             # the stock geometry struct: keep its flags
    flags = struct.unpack_from('<I', tmpl, g + 12)[0]
    return atomic_chunk(tmpl, geometry_chunk(m, texs, atomic_index + 1, flags=flags, materials=materials_of(tmpl)))
