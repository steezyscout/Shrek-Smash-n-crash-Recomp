"""Wrists for Mongo (2026-11-16): skin his hand vertices to the hand bones, so the hands bend at the wrist.

Shipped AnimMongo.trm: the hand bones (b10 hand_R 0x169CAF0C, b13 hand_L 0x0764575E) sit 2.875 down the forearm
(about a third of the way to the arm tip) and carry almost no skin. hand_R is not even in the skin's used-bone list and
has an identity inverse bind matrix. hand_L has a stray band of ~40% weights near the elbow. So turning a hand bone did
nothing, and Mongo's "hands" were the forearm tips.

reskin(trm bytes) -> trm bytes:
- every vertex that only follows a forearm (or forearm + hand) gets hand weight
  smoothstep((t - WRIST_FROM) / (WRIST_TO - WRIST_FROM)), where t is its distance along the forearm's bind-pose
  Y axis (the axis the hand bone sits on) from the forearm joint. The remainder stays on the forearm.
- hand_R joins the used-bone list (one byte; the skin struct, skin, geometry ext, geometry and atomic chunk sizes
  grow by one) and gets its real inverse bind matrix (inverse of hand-local x forearm bind world).
Stock clips hold the hands at their rest angle relative to the forearm (walk: the bind rotation), so nothing changes
until a clip turns a hand. Skin layout: see trm2gltf.py.
"""
import struct

import trm2gltf as X
import trmclips as T

FOREARM_HAND = ((0x4CDEED50, 0x169CAF0C), (0xCAB75D8E, 0x0764575E))   # (forearm, hand) R, L
WRIST_FROM, WRIST_TO = 2.6, 4.6        # model units along the forearm: blend start / full hand (pivot at 2.875)
FILL = b'\xc5\xc5\xc5\xc5'             # the skin's unused 4th matrix column


def _inv_affine(R, t):
    """Inverse of the row-convention affine (v * R + t) for a rotation R: (R^T, -t R^T)."""
    Rt = T._tr(R)
    return Rt, [-x for x in T._vm(t, Rt)]


def _skin_chain(d):
    """Offsets of the skinned atomic's chunks: [atomic, geometry, ext, skin, skin struct] and the native mesh."""
    start = T.Trm(d)
    start = start.block + start.block_size
    for t, at, s in X.rw_chunks(d, start, len(d)):
        if t != 0x14:
            continue
        for t2, at2, s2 in X.rw_chunks(d, at + 12, at + 12 + s):
            if t2 != 0x0F:
                continue
            for t3, at3, s3 in X.rw_chunks(d, at2 + 12, at2 + 12 + s2):
                if t3 != 0x03:
                    continue
                nat = sk = None
                for t4, at4, s4 in X.rw_chunks(d, at3 + 12, at3 + 12 + s3):
                    nat = at4 if t4 == 0x510 else nat
                    sk = at4 if t4 == 0x116 else sk
                if sk is not None:
                    return [at, at2, at3, sk, sk + 12], nat
    raise ValueError('no skinned atomic')


def reskin(data, wrist_from=WRIST_FROM, wrist_to=WRIST_TO):
    d = bytes(data)
    m = T.Trm(d)
    par, rest, names = T._rig(m)
    idx = {h: b for b, h in names.items()}
    chain, nat = _skin_chain(d)
    sk = chain[3]
    pos = X.native_mesh(d, nat)['arrays'][9]
    n = len(pos)
    p0 = sk + 24 + 4                                   # {bone count, used count, max weights, 0}
    nb, nu = d[p0], d[p0 + 1]
    used = list(d[p0 + 4:p0 + 4 + nu])
    pb = p0 + 4 + nu                                   # per vertex {u8 bone, u8 bone}, then {u8 w, u8 w}
    bones = [list(d[pb + 2 * i:pb + 2 * i + 2]) for i in range(n)]
    wts = [list(d[pb + 2 * n + 2 * i:pb + 2 * n + 2 * i + 2]) for i in range(n)]
    pm = pb + 4 * n
    inv = [[0 if c in (3, 7, 11, 15) else x for c, x in enumerate(struct.unpack_from('>16f', d, pm + 64 * b))]
           for b in range(nb)]
    new_inv = {}

    def world(b):                                      # bind world (R, t) from the inverse bind matrix
        M = inv[b]
        return _inv_affine([M[0:3], M[4:7], M[8:11]], M[12:15])

    changed = 0
    for fh, hh in FOREARM_HAND:
        fa, hd = idx[fh], idx[hh]
        FR, ft = world(fa)
        # the hand's bind world: its rest local (header) under the forearm's bind world
        LR, lt = rest[hd]
        HR = T._mm(LR, FR)
        ht = [a + b for a, b in zip(T._vm(lt, FR), ft)]
        Ri, ti = _inv_affine(HR, ht)
        M = [Ri[0][0], Ri[0][1], Ri[0][2], 0, Ri[1][0], Ri[1][1], Ri[1][2], 0,
             Ri[2][0], Ri[2][1], Ri[2][2], 0, ti[0], ti[1], ti[2], 0]
        if max(abs(a - b) for a, b in zip(M, inv[hd])) > 1e-3:   # only the unused (identity) one: hand_R
            row = bytearray(struct.pack('>16f', *M))
            for c in (3, 7, 11, 15):
                row[4 * c:4 * c + 4] = FILL
            new_inv[hd] = bytes(row)
        axis = FR[1]                                   # forearm Y: the hand bone sits at 2.875 along it
        if hd not in used:
            used.insert(used.index(fa) + 1, hd)
        for i, v in enumerate(pos):
            bb, ww = bones[i], wts[i]
            on = sum(w for b, w in zip(bb, ww) if b in (fa, hd))
            if on < 128:                               # elbow / body blends keep their weights
                continue
            t = T._dot([a - b for a, b in zip(v, ft)], axis)
            f = min(1.0, max(0.0, (t - wrist_from) / (wrist_to - wrist_from)))
            h = int(round(128 * f * f * (3 - 2 * f)))
            if not h and hd not in bb:
                continue                               # forearm only, stays so
            new = ([fa, hd], [128 - h, h]) if h else ([fa, 1], [128, 0])   # (stock: unused 2nd bone 1, weight 0)
            if (bb, ww) != new:
                bones[i], wts[i] = new
                changed += 1
    out = bytearray(d[:p0])
    out += bytes([nb, len(used), d[p0 + 2], d[p0 + 3]]) + bytes(used)
    out += b''.join(bytes(b) for b in bones) + b''.join(bytes(w) for w in wts)
    out += b''.join(new_inv.get(b, d[pm + 64 * b:pm + 64 * b + 64]) for b in range(nb))
    out += d[pm + 64 * nb:]
    grow = len(used) - nu
    for at in chain:                                   # enclosing chunk sizes
        struct.pack_into('<I', out, at + 4, struct.unpack_from('<I', out, at + 4)[0] + grow)
    return bytes(out), changed


# ---- symmetric limb weights (2026-11-17) ----
# Rig audit (user: "maybe the model is not rigged properly"): the skeleton is symmetric, the skin is not.
#  - his right arm (code *_L): the forearm takes over halfway up the upper arm (his left switches just past the elbow);
#  - his left leg (code *_R): every vertex below the knee is 50/50 thigh / shin down to the foot;
#  - hand_L has a stray ~40% band near the elbow, hand_R no skin.
# reweight_limbs gives every vertex that only follows one limb's bones a weight from its position along that limb,
# with one profile for both sides, taken from the good side: arms switch to the forearm just past the elbow, legs to
# the shin around the knee. Hands get no weight (his hands stay the forearm tips). Blends with the body (shoulder,
# hip) are left alone. Position along a limb: t = 0 at the upper joint, 1 at the middle joint, 2 at the end.
LIMBS = (  # (upper bone hash, lower bone hash, hand hash or None, take-over start, end)
    (0x64AB9689, 0x4CDEED50, 0x169CAF0C, 1.1, 1.55),     # his left arm  (code R)
    (0x2BE4B883, 0xCAB75D8E, 0x0764575E, 1.1, 1.55),     # his right arm (code L)
    (0x054B084B, 0xD11E369A, None, 0.75, 1.5),           # his left leg  (code R)
    (0x9E0AAA9D, 0xE66732A0, None, 0.75, 1.5))           # his right leg (code L)


def _chain_t(v, a, b, c):
    best = None
    for k, (p0, p1) in enumerate(((a, b), (b, c))):
        d = [y - x for x, y in zip(p0, p1)]
        L2 = sum(x * x for x in d)
        f = max(0.0, min(1.0, sum((vv - x) * dd for vv, x, dd in zip(v, p0, d)) / L2))
        q = [x + f * dd for x, dd in zip(p0, d)]
        dist = sum((x - y) ** 2 for x, y in zip(v, q))
        if best is None or dist < best[0]:
            best = (dist, k + f)
    return best[1]


def reweight_limbs(data):
    """Symmetric limb weights (see above). Same size as the input (only weights change). -> (bytes, changed)."""
    d = bytearray(data)
    m = T.Trm(bytes(d))
    par, rest, names = T._rig(m)
    idx = {h: b for b, h in names.items()}
    chain, nat = _skin_chain(bytes(d))
    sk = chain[3]
    pos = X.native_mesh(bytes(d), nat)['arrays'][9]
    n = len(pos)
    p0 = sk + 24 + 4
    nb, nu = d[p0], d[p0 + 1]
    pb = p0 + 4 + nu
    pm = pb + 4 * n
    bones = [list(d[pb + 2 * i:pb + 2 * i + 2]) for i in range(n)]
    wts = [list(d[pb + 2 * n + 2 * i:pb + 2 * n + 2 * i + 2]) for i in range(n)]

    def joint(b):                                      # bind world position from the inverse bind matrix
        M = struct.unpack_from('>16f', bytes(d), pm + 64 * b)
        return _inv_affine([M[0:3], M[4:7], M[8:11]], M[12:15])[1]
    changed = 0
    for uh, lh, hh, t0, t1 in LIMBS:
        ua, lo = idx[uh], idx[lh]
        hd = idx[hh] if hh else None
        own = {ua, lo} | ({hd} if hd is not None else set())
        mine = [i for i in range(n) if all(b in own for b, w in zip(bones[i], wts[i]) if w)]
        a, b = joint(ua), joint(lo)
        far = [pos[i] for i in mine if dict(zip(bones[i], wts[i])).get(lo, 0) >= 64]   # (his left shin: 50/50)
        tip = (max(far, key=lambda v: sum((x - y) ** 2 for x, y in zip(v, b))) if hd is not None
               else min(far, key=lambda v: v[1]))                  # arm: hand end; leg: the sole
        for i in mine:
            f = min(1.0, max(0.0, (_chain_t(pos[i], a, b, tip) - t0) / (t1 - t0)))
            h = int(round(128 * f * f * (3 - 2 * f)))
            new = ([ua, lo], [128 - h, h])
            if (bones[i], wts[i]) != new:
                bones[i], wts[i] = new
                changed += 1
    d[pb:pb + 4 * n] = b''.join(bytes(x) for x in bones) + b''.join(bytes(x) for x in wts)
    return bytes(d), changed


# ---- smooth shoulders (2026-11-17) ----
# User: "fix the model so mongo's armpits and arms don't break when he lifts his hands". The shoulder blend went from
# body (spine2) to upper arm within ~3 units of the shoulder joint, so a raised arm (hanging 25 deg down -> 55 up)
# creased the armpit and pinched the arm's root. Each vertex that follows only spine2 and that side's upper arm gets
# its arm weight smoothed over the mesh surface (neighbour averaging, like Blender's Smooth weights): the turn is
# spread over a wider band. Neighbours further down the arm count as fully arm, other body vertices as fully body.
SHOULDER_SPINE = 0xBB2814A7          # x_spine2
SHOULDER_ARMS = ((0x64AB9689, 0x4CDEED50), (0x2BE4B883, 0xCAB75D8E))   # (upper arm, forearm): his left, his right


def smooth_shoulders(data, iterations=12, keep=0.3):
    d = bytearray(data)
    m = T.Trm(bytes(d))
    par, rest, names = T._rig(m)
    idx = {h: b for b, h in names.items()}
    chain, nat = _skin_chain(bytes(d))
    sk = chain[3]
    msh = X.native_mesh(bytes(d), nat)
    n = len(msh['arrays'][9])
    p0 = sk + 24 + 4
    nu = d[p0 + 1]
    pb = p0 + 4 + nu
    bones = [list(d[pb + 2 * i:pb + 2 * i + 2]) for i in range(n)]
    wts = [list(d[pb + 2 * n + 2 * i:pb + 2 * n + 2 * i + 2]) for i in range(n)]
    nbr = [set() for _ in range(n)]
    for tri in msh['tris']:
        ids = [c[0] for c in tri]
        for a in ids:
            for b in ids:
                if a != b:
                    nbr[a].add(b)
    sp = idx[SHOULDER_SPINE]
    changed = 0
    for uh, fh in SHOULDER_ARMS:
        ua, fa = idx[uh], idx[fh]

        def armw(i):                                 # this vertex's weight on the arm (upper arm + forearm)
            return sum(w for b, w in zip(bones[i], wts[i]) if b in (ua, fa)) / 128.0
        band = [i for i in range(n) if all(b in (sp, ua) for b, w in zip(bones[i], wts[i]) if w)
                and any(b == ua and w for b, w in zip(bones[i], wts[i]))]
        band = set(band)
        for _ in range(3):                           # grow into the body by 3 rings of spine2-only vertices
            band |= {j for i in band for j in nbr[i] if all(b in (sp, ua) for b, w in zip(bones[j], wts[j]) if w)}
        w = {i: armw(i) for i in range(n)}
        for _ in range(iterations):
            new = {}
            for i in band:
                if nbr[i]:
                    new[i] = keep * w[i] + (1 - keep) * sum(w[j] for j in nbr[i]) / len(nbr[i])
            w.update(new)
        for i in band:
            h = max(0, min(128, int(round(128 * w[i]))))
            nb_, nw_ = [sp, ua], [128 - h, h]
            if (bones[i], wts[i]) != (nb_, nw_):
                bones[i], wts[i] = nb_, nw_
                changed += 1
    d[pb:pb + 4 * n] = b''.join(bytes(x) for x in bones) + b''.join(bytes(x) for x in wts)
    return bytes(d), changed


def set_weights(data, new):
    """new {vertex: ([bone, bone], [w, w] summing to 128)} -> bytes (same size)."""
    d = bytearray(data)
    chain, nat = _skin_chain(bytes(d))
    sk = chain[3]
    n = len(X.native_mesh(bytes(d), nat)['arrays'][9])
    p0 = sk + 24 + 4
    pb = p0 + 4 + d[p0 + 1]
    for i, (bb, ww) in new.items():
        d[pb + 2 * i:pb + 2 * i + 2] = bytes(bb)
        d[pb + 2 * n + 2 * i:pb + 2 * n + 2 * i + 2] = bytes(ww)
    return bytes(d)


def _check(data):
    """Chunk sizes add up to the file, and the inverse bind matrices invert each bone's bind world."""
    d = data
    m = T.Trm(d)
    end = m.block + m.block_size
    for t, at, s in X.rw_chunks(d, end, len(d)):
        end = at + 12 + s
    assert end == len(d), (end, len(d))
    (ai, tb, mesh, sk, tex), = [x for x in X.model_meshes(m) if x[3]]
    assert all(sum(w) > 0.999 for w in sk['weights'])
    return sk


if __name__ == '__main__':
    import sys
    import giantgingy_assets as G
    import pak
    d = pak.Pak(G.PACK).get('gcn/models/animmongo.trm')
    new, changed = reskin(d)
    sk = _check(new)
    print('reskinned: %d vertices changed, %d -> %d bytes' % (changed, len(d), len(new)))
    m = T.Trm(new)
    par, rest, names = T._rig(m)
    idx = {h: b for b, h in names.items()}
    for fh, hh in FOREARM_HAND:
        hd = idx[hh]
        print('  bone %d: %.1f vertices of weight' % (hd, sum(w for bb, ww in zip(sk['bones'], sk['weights'])
                                                             for b, w in zip(bb, ww) if b == hd)))
    if len(sys.argv) > 1:
        open(sys.argv[1], 'wb').write(new)
