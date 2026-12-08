"""Mongo's body mesh made left/right symmetric, like Blender's Mirror modifier (2026-11-17).

User: "smooth out mongo's right arm the same way the left arm currently is" (his right armpit kept folding; his left
was fine). His mesh is nearly symmetric already (395 / 399 vertices per half, every vertex has a mirror twin within
0.2-1.3 units in the symmetric stance), so his RIGHT half is rebuilt as a mirror copy of his LEFT half:

  mirror_left(trm bytes, stance_world) -> trm bytes
    stance_world: per bone (R, t) world transforms of the stance (giantgingy_assets.mongo_stance at t 0), where the
    mesh is mirrored (x -> -x; game +X = his left side).
  - his left half (stance x > EPS) is kept, centre vertices (|x| <= EPS) are snapped onto x = 0, his right half is
    dropped and replaced by mirrored copies of the left vertices: position, normal, texture coordinates (the same,
    so the left half of the texture is used on both sides), triangles with the winding reversed, and skin weights with
    every left bone swapped for its right twin (upper arm, forearm, hand, thigh, shin).
  - new rest-pose positions come from inverting the skinning in the stance: P = v * A + c with A = sum w IBM_R W_R,
    c = sum w (IBM_t W_R + W_t), so v = (P - c) * A^-1 (normals: n * A^-1, normalised).
  - the body atomic's native geometry (positions + normals with one shared index, UVs; one display list of strips),
    BinMesh, geometry struct counts and skin are rewritten; enclosing chunk sizes follow. Other atomics unchanged.
"""
import math
import struct

import mongoskin as S
import rwgeom
import trm2gltf as X
import trmclips as T

EPS = 0.3
KEEP_LOWER = (0x93303905, 0x054B084B, 0xD11E369A, 0x9E0AAA9D, 0xE66732A0)   # pelvis, thighs, shins
# his left bone -> his right twin, by name hash (code _R = his left)
TWIN = {0x64AB9689: 0x2BE4B883, 0x4CDEED50: 0xCAB75D8E, 0x169CAF0C: 0x0764575E,
        0x054B084B: 0x9E0AAA9D, 0xD11E369A: 0xE66732A0}


def _inv3(M):
    a, b, c = M[0]
    d, e, f = M[1]
    g, h, i = M[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return [[(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det],
            [(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det],
            [(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det]]


def _skin_parts(sk_inv, W, bw):
    """A (3x3) and c of P = v * A + c for weights bw {bone: w}."""
    A = [[0.0] * 3 for _ in range(3)]
    c = [0.0, 0.0, 0.0]
    for b, w in bw.items():
        M = sk_inv[b]
        R = [M[0:3], M[4:7], M[8:11]]
        RW = T._mm(R, W[b][0])
        tw = [x + y for x, y in zip(T._vm(M[12:15], W[b][0]), W[b][1])]
        for r in range(3):
            for k in range(3):
                A[r][k] += w * RW[r][k]
            c[r] += w * tw[r]
    return A, c


def mirror_left(data, W):
    d = bytes(data)
    m = T.Trm(d)
    par, rest, names = T._rig(m)
    idx = {h: b for b, h in names.items()}
    twin = {}
    for a, b in TWIN.items():
        twin[idx[a]] = idx[b]
        twin[idx[b]] = idx[a]
    chain, nat = S._skin_chain(d)
    at, geo, ext, sk, _ = chain
    mesh = X.native_mesh(d, nat)
    pos, nrm, uvs = mesh['arrays'][9], mesh['arrays'][10], mesh['arrays'][13]
    n = len(pos)
    p0 = sk + 24 + 4
    nb, nu, mw, z = d[p0:p0 + 4]
    used = list(d[p0 + 4:p0 + 4 + nu])
    pb = p0 + 4 + nu
    bones = [list(d[pb + 2 * i:pb + 2 * i + 2]) for i in range(n)]
    wts = [list(d[pb + 2 * n + 2 * i:pb + 2 * n + 2 * i + 2]) for i in range(n)]
    pm = pb + 4 * n
    inv = [struct.unpack_from('>16f', d, pm + 64 * b) for b in range(nb)]
    skin_end = sk + 12 + struct.unpack_from('<I', d, sk + 4)[0]
    trailer = d[pm + 64 * nb:skin_end]

    def bw(i):
        return {b: w / 128.0 for b, w in zip(bones[i], wts[i]) if w}

    # stance positions / normals
    P, N = [], []
    for i in range(n):
        A, c = _skin_parts(inv, W, bw(i))
        P.append([x + y for x, y in zip(T._vm(pos[i], A), c)])
        N.append(T._vm(nrm[i], A))
    # sides. In the stance his inner thighs touch at the middle (leg vertices down to |x| 0.02, y 8 - 12.6): a vertex
    # that follows only one leg belongs to that leg's side wherever it is, or the mirror would weld both thighs
    # together (user, 2026-11-17: "his thighs seem to be attached").
    leg_l = {idx[0x054B084B], idx[0xD11E369A]}             # his left thigh / shin (code R)
    leg_r = {idx[0x9E0AAA9D], idx[0xE66732A0]}             # his right thigh / shin (code L)

    def side_of(i):
        b = set(bw(i))
        if b and b <= leg_l:
            return 'L'
        if b and b <= leg_r:
            return 'R'
        return 'L' if P[i][0] > EPS else 'R' if P[i][0] < -EPS else 'C'
    side = [side_of(i) for i in range(n)]

    def centre_weights(bb, ww):
        """Symmetric weights for a vertex on the mirror plane: both legs -> half each; one leg (or arm) + a middle
        bone -> the middle bone only; middle bones only -> as they are."""
        w = {b: x for b, x in zip(bb, ww) if x}
        sided = {b for b in w if b in twin}
        if not sided:
            return bb, ww
        if len(w) == 2 and all(b in sided for b in w) and twin[list(w)[0]] == list(w)[1]:
            a, b = list(w)
            return [a, b], [64, 64]
        mid = [b for b in w if b not in sided]
        if mid:
            return [mid[0], mid[0]], [128, 0]
        a = list(w)[0]
        return [a, twin[a]], [64, 64]
    # LOWER BODY stays as shipped (user, 2026-11-17: "revert the change and just use the older version of mongo's
    # lower body"): vertices whose main bone is the pelvis or a leg keep their original shape and weights on both
    # sides; only the upper body (spine2, arms, head) is mirrored. At the waist, mirrored triangles that reach a lower
    # vertex use that vertex's original right-side twin (the nearest lower vertex to its mirror image).
    lower_bones = {idx[h] for h in KEEP_LOWER}

    def main_bone(i):
        return max(bw(i).items(), key=lambda e: e[1])[0]
    low = [main_bone(i) in lower_bones for i in range(n)]
    side = ['low' if low[i] else s_ for i, s_ in enumerate(side)]
    lows = [i for i in range(n) if low[i]]

    def low_twin(j):                                          # original lower vertex nearest to j's mirror image
        q = [-P[j][0], P[j][1], P[j][2]]
        return min(lows, key=lambda k: sum((x - y) ** 2 for x, y in zip(P[k], q)))
    # new vertex list: lower body + upper left + upper centre (original order), then mirror copies of the upper left
    keep = [i for i in range(n) if side[i] != 'R']
    new_of = {i: k for k, i in enumerate(keep)}
    left = [i for i in keep if side[i] == 'L']
    mir_of = {i: len(keep) + k for k, i in enumerate(left)}
    out_pos, out_nrm, out_bones, out_wts = [], [], [], []
    out_P = []                                            # stance positions (hole filling)

    def add(Pw, Nw, bb, ww):
        out_P.append(list(Pw))
        bwd = {b: w / 128.0 for b, w in zip(bb, ww) if w}
        A, c = _skin_parts(inv, W, bwd)
        Ai = _inv3(A)
        v = T._vm([x - y for x, y in zip(Pw, c)], Ai)
        nv = T._vm(Nw, Ai)
        ln = math.sqrt(sum(x * x for x in nv)) or 1.0
        out_pos.append(tuple(v))
        out_nrm.append(tuple(x / ln for x in nv))
        out_bones.append(bb)
        out_wts.append(ww)
    for i in keep:
        if side[i] == 'C':                                    # upper centre: onto the mirror plane, symmetric weights
            Pw = [0.0, P[i][1], P[i][2]]
            Nw = [0.0, N[i][1], N[i][2]] if abs(N[i][0]) < 0.99 else N[i]
            add(Pw, Nw, *centre_weights(bones[i], wts[i]))
        else:                                                 # lower body and upper left: as they are
            out_P.append(P[i])
            out_pos.append(tuple(pos[i]))
            out_nrm.append(tuple(nrm[i]))
            out_bones.append(bones[i])
            out_wts.append(wts[i])
    for i in left:
        bb = [twin.get(b, b) for b in bones[i]]
        add([-P[i][0], P[i][1], P[i][2]], [-N[i][0], N[i][1], N[i][2]], bb, wts[i])
    # triangles: corners (pos/nrm index, uv index)
    tris = []
    dropped = 0
    for tri in mesh['tris']:
        s_ = {side[c[0]] for c in tri}
        if 'R' in s_:
            dropped += 1
            continue
        tris.append([(new_of[c[0]], c[2]) for c in tri])
        if 'L' in s_:                                         # its mirror image (upper body), winding reversed
            mt = []
            for c in tri:
                if side[c[0]] == 'L':
                    mt.append((mir_of[c[0]], c[2]))
                elif side[c[0]] == 'low':
                    mt.append((new_of[low_twin(c[0])], c[2]))
                else:
                    mt.append((new_of[c[0]], c[2]))
            if len({x[0] for x in mt}) == 3:
                tris.append([mt[0], mt[2], mt[1]])
    # waist seam holes: small boundary loops (3-6 edges, in the waist band) that the shipped mesh did not have are
    # closed with a fan, wound like the neighbouring triangles, UVs taken from the neighbours' corners
    orig_open_pts = set()
    oe = {}
    for tri in mesh['tris']:
        ids = [c[0] for c in tri]
        for x_, y_ in ((ids[0], ids[1]), (ids[1], ids[2]), (ids[2], ids[0])):
            k = (min(x_, y_), max(x_, y_))
            oe[k] = oe.get(k, 0) + 1
    for (x_, y_), cnt in oe.items():
        if cnt == 1:
            orig_open_pts.add(tuple(round(v, 2) for v in P[x_]))
            orig_open_pts.add(tuple(round(v, 2) for v in P[y_]))
    filled = 0
    for _ in range(3):
        directed, uv_at = {}, {}
        for t in tris:
            for k in range(3):
                directed[(t[k][0], t[(k + 1) % 3][0])] = directed.get((t[k][0], t[(k + 1) % 3][0]), 0) + 1
                uv_at.setdefault(t[k][0], t[k][1])
        und = {}
        for (x_, y_), cnt in directed.items():
            k = (min(x_, y_), max(x_, y_))
            und[k] = und.get(k, 0) + cnt
        # boundary edges, directed the way the hole must be closed (opposite to their triangle)
        bnd = {}
        for (x_, y_), cnt in directed.items():
            if und[(min(x_, y_), max(x_, y_))] == 1:
                bnd.setdefault(y_, []).append(x_)
        seen, new_tris = set(), []
        for start in list(bnd):
            if start in seen:
                continue
            loop, v = [start], start
            while True:
                nx = [w for w in bnd.get(v, []) if w not in loop[1:]]
                if not nx:
                    break
                v = nx[0]
                if v == start:
                    break
                loop.append(v)
                if len(loop) > 6:
                    break
            if v != start or not 3 <= len(loop) <= 6:
                continue
            seen.update(loop)
            if all(tuple(round(c, 2) for c in out_P[q]) in orig_open_pts for q in loop):
                continue                                      # a hole the shipped mesh has too
            if not all(10.0 < out_P[q][1] < 24.0 for q in loop):
                continue                                      # only around the waist
            for k in range(1, len(loop) - 1):
                new_tris.append([(loop[0], uv_at[loop[0]]), (loop[k], uv_at[loop[k]]), (loop[k + 1], uv_at[loop[k + 1]])])
        if not new_tris:
            break
        tris += new_tris
        filled += len(new_tris)
    # open edges (holes) check: each edge of a closed mesh is used twice
    edges = {}
    for t in tris:
        for a, b in ((t[0][0], t[1][0]), (t[1][0], t[2][0]), (t[2][0], t[0][0])):
            e = (min(a, b), max(a, b))
            edges[e] = edges.get(e, 0) + 1
    open_edges = sum(1 for v in edges.values() if v == 1)
    orig_edges = {}
    for tri in mesh['tris']:
        ids = [c[0] for c in tri]
        for a, b in ((ids[0], ids[1]), (ids[1], ids[2]), (ids[2], ids[0])):
            e = (min(a, b), max(a, b))
            orig_edges[e] = orig_edges.get(e, 0) + 1
    orig_open = sum(1 for v in orig_edges.values() if v == 1)
    # corner table for the writer: (pos, nrm, uv) with pos == nrm
    corner_ids, corners = {}, []
    lists = []
    for t in tris:
        cs = []
        for p_i, u_i in t:
            key = (p_i, u_i)
            if key not in corner_ids:
                corner_ids[key] = len(corners)
                corners.append((p_i, p_i, u_i))
            cs.append(corner_ids[key])
        lists.append(tuple(cs))
    mesh_out = dict(arrays={9: out_pos, 10: out_nrm, 13: list(uvs)}, corners=corners, lists=[lists])
    serial = struct.unpack_from('>H', d, nat + 24 + 14)[0]     # payload: u32 6, u32 header, u32 data, 0, 0xFF, serial
    payload = bytearray(rwgeom.native_payload(mesh_out, serial, attrs=(9, 10, 13)))
    payload[12:20] = d[nat + 24 + 12:nat + 24 + 20]           # Mongo's own words here (01150266 0), not the levels'
    native = rwgeom.chunk(0x510, rwgeom.chunk(1, payload))
    strips = rwgeom.stripify(lists)
    nidx = sum(len(s) for s in strips)
    binmesh = rwgeom.chunk(0x50E, struct.pack('<5I', 1, 1, nidx, nidx, 0))
    m_n = len(out_pos)
    skin_payload = struct.pack('<I', 6) + bytes([nb, nu, mw, z]) + bytes(used)
    skin_payload += b''.join(bytes(b) for b in out_bones) + b''.join(bytes(w) for w in out_wts)
    skin_payload += d[pm:pm + 64 * nb] + trailer
    skin = rwgeom.chunk(0x116, rwgeom.chunk(1, skin_payload))
    ext_new = rwgeom.chunk(3, binmesh + native + skin)
    # geometry: struct (triangle / vertex counts), the material list as is, the new ext
    gsz = struct.unpack_from('<I', d, geo + 4)[0]
    parts = list(X.rw_chunks(d, geo + 12, geo + 12 + gsz))
    gstruct = bytearray(d[parts[0][1]:parts[0][1] + 12 + parts[0][2]])
    struct.pack_into('<I', gstruct, 12 + 4, len(lists))
    struct.pack_into('<I', gstruct, 12 + 8, m_n)
    matlist = b''.join(d[a2:a2 + 12 + s2] for t2, a2, s2 in parts if t2 == 0x08)
    geometry = rwgeom.chunk(0x0F, bytes(gstruct) + matlist + ext_new)
    asz = struct.unpack_from('<I', d, at + 4)[0]
    aparts = list(X.rw_chunks(d, at + 12, at + 12 + asz))
    atomic = rwgeom.chunk(0x14, b''.join(geometry if t2 == 0x0F else d[a2:a2 + 12 + s2] for t2, a2, s2 in aparts))
    out = d[:at] + atomic + d[at + 12 + asz:]
    info = dict(vertices=(n, m_n), triangles=(len(mesh['tris']), len(lists)), dropped=dropped, filled=filled,
                open_edges=(orig_open, open_edges))
    return out, info
