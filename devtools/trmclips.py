"""Animation clips in .trm models: read them and build a model with clips transplanted from other models.

Layout (decoded 2026-11-15 from AnimMongo.trm, CharacterGingerbreadMan.trm and others; offsets are file offsets,
the model starts with a RenderWare struct chunk {u32 LE type 1, u32 LE size, u32 LE version}):
  +0x0C  u32 0xBADA5535
  +0x10  12 x u16 BE: [0] 1, [1] ?, [2] atomics, [3] geometries, [4] materials, [5] bones, [6] named bones, [7] ?,
         [8] clips, [9] channels (all clips), [10] keys (all channels), [11] events (all clips)
  +0x28  8 x u32 BE: leftover export-tool addresses, except [7] = size of the animation block below
  +0x58  model name (64 bytes)
  +0x98  atomics x 8 bytes, named bones x {u32 FNV-1a hash of the bone name (BE), u32 bone index},
         [7] x 8 bytes {u32 hash, u32 index} (rigid world animations: AnimFionaFloodgate 1, AnimSwampTrapdoor 2,
         AnimSuburbsBridge 4; 0 in characters; skipped, 2026-12-03),
         bones x u16 parent index (-1 = none), bones x 0x40 bind matrices
  animation block (header word [7] bytes):
         clips x 0x20 {u32 name hash, u32 channel count, f32 seconds, 0, u32 0x10000 | event count,
                       u32 first channel, u32 first event, u32 leftover address}
         channels x 0x10 {u32 bone hash, u32 key count, u32 type, u32 first key}
             type bits: 4 = rotation, 2 = translation, 1 = scale (6 = rotation + translation)
         keys x 8 {f32 time, u32 byte offset into the key data}
         events x 8 {f32 time, u32 anim event id (table 0x802F0BE0: 4 / 5 = walk footsteps, ...)}
         key data: per key, rotation (4 x s16 LE, x y z w, 1.0 = 16384) if type & 4, then translation
                   (3 x f32 LE) if type & 2, then scale (f32) if type & 1; keys may share data
  then the RenderWare geometry chunks (unchanged here). The struct chunk size grows with the block.

A bone hash is the case-sensitive FNV-1a of the bone's name (x_AnimFionaFloodgate = 0x406E828B; fnv1a() below
lower-cases, which is right for clip names but not for bones). A .col part names the bone its hull follows.
Every animated stock model (242) rebuilds byte for byte with build(t, t.clips, keep_addr=True), 2026-12-03.
The game binds a clip's channels to the model's bones by bone hash (animation handle +0x28), so a clip from any
model on the same rig plays on another. Transplanted channels take the source's rotations and the target's own bone
offsets (the source's translations would squash or stretch the limbs; rotation-only type-4 channels make the game
place the bone at a zero offset, so the model collapses).
"""
import math
import struct

def key_size(typ):
    """Bytes per key: rotation 8 (type & 4), translation 12 (& 2), scale 4 (& 1), in that order."""
    return (8 if typ & 4 else 0) + (12 if typ & 2 else 0) + (4 if typ & 1 else 0)


def fnv1a(s):
    h = 0x811C9DC5
    for c in s.lower().encode():
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


class Trm:
    def __init__(self, data):
        d = self.d = bytes(data)
        assert d[12:16] == b'\xba\xda\x55\x35', 'not a .trm'
        c = struct.unpack_from('>12H', d, 16)
        self.counts = list(c)
        na, nb, nn, ncl, nch, nk, nev = c[2], c[5], c[6], c[8], c[9], c[10], c[11]
        self.bones = {h: i for h, i in (struct.unpack_from('>II', d, 0x98 + 8 * na + 8 * k) for k in range(nn))}
        self.extra = 8 * c[7]                        # (the [7] table after the named bones)
        self.block = 0x98 + 8 * na + 8 * nn + self.extra + 2 * nb + 0x40 * nb
        self.block_size = struct.unpack_from('>I', d, 0x44)[0]
        ch = self.block + 0x20 * ncl
        ki = ch + 0x10 * nch
        ev = ki + 8 * nk
        self.pool = ev + 8 * nev
        self.clips = []
        for k in range(ncl):
            h, n, dur, _, flags, fch, fev, addr = struct.unpack_from('>II4sIIIII', self.d, self.block + 0x20 * k)
            chans = []
            for j in range(n):
                bh, nkeys, typ, fk = struct.unpack_from('>4I', d, ch + 0x10 * (fch + j))
                keys = []
                for q in range(nkeys):
                    t, off = struct.unpack_from('>fI', d, ki + 8 * (fk + q))
                    keys.append((t, d[self.pool + off:self.pool + off + key_size(typ)]))
                chans.append((bh, typ, keys))
            events = [struct.unpack_from('>fI', d, ev + 8 * (fev + j)) for j in range(flags & 0xFFFF)]
            self.clips.append(dict(hash=h, seconds=struct.unpack('>f', dur)[0], channels=chans, events=events, addr=addr))

    def clip(self, name):
        h = fnv1a(name)
        for c in self.clips:
            if c['hash'] == h:
                return c
        raise KeyError(name)


def bone_offsets(clip):
    """{bone hash: translation key bytes (3 x f32 LE)} from a clip's first keys (the model's own bone offsets)."""
    out = {}
    for bh, typ, keys in clip['channels']:
        if typ & 2 and keys:
            k = keys[0][1]
            o = 8 if typ & 4 else 0
            out[bh] = k[o:o + 12]
    return out


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def qconj(q):
    return (-q[0], -q[1], -q[2], q[3])


def mat_quat(m):
    """Quaternion (x, y, z, w) of a bind matrix whose rows are the bone's axes (16 floats, row major); it matches
    the key rotations (checked: Mongo's bind vs his walk's first keys)."""
    m00, m01, m02, m10, m11, m12, m20, m21, m22 = m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]
    t = m00 + m11 + m22
    if t > 0:
        s = (t + 1.0) ** 0.5 * 2
        q = ((m12 - m21) / s, (m20 - m02) / s, (m01 - m10) / s, 0.25 * s)
    elif m00 > m11 and m00 > m22:
        s = (1.0 + m00 - m11 - m22) ** 0.5 * 2
        q = (0.25 * s, (m01 + m10) / s, (m20 + m02) / s, (m12 - m21) / s)
    elif m11 > m22:
        s = (1.0 + m11 - m00 - m22) ** 0.5 * 2
        q = ((m01 + m10) / s, 0.25 * s, (m12 + m21) / s, (m20 - m02) / s)
    else:
        s = (1.0 + m22 - m00 - m11) ** 0.5 * 2
        q = ((m20 + m02) / s, (m12 + m21) / s, 0.25 * s, (m01 - m10) / s)
    n = sum(x * x for x in q) ** 0.5
    return tuple(x / n for x in q)


def bind_rotations(trm):
    """{bone hash: rest rotation (quaternion, in the parent's space)} from the model's bind matrices."""
    d = trm.d
    c = trm.counts
    na, nb, nn = c[2], c[5], c[6]
    mats = 0x98 + 8 * na + 8 * nn + trm.extra + 2 * nb
    return {h: mat_quat(struct.unpack_from('>16f', d, mats + 0x40 * i)) for h, i in trm.bones.items()}


def key_quat(k):
    return tuple(x / 16384.0 for x in struct.unpack_from('<4h', k, 0))


def quat_key(q):
    return struct.pack('<4h', *(max(-32767, min(32767, int(round(x * 16384)))) for x in q))


def transplant(clip, bones, offsets, src_rest, dst_rest, name=None, keep_events=True):
    """A copy of `clip` for another model on the same rig, with only the channels of bone hashes in `bones`.
    Rotations are retargeted: the source's change from its own rest pose, in the parent's space, applied to the
    target's rest pose (q = q_src * conj(q_src_rest) * q_dst_rest); the same-named bones of two models can rest
    turned differently (Gingy's head rests 180 degrees about Y from Mongo's). The translation is the target's own
    bone offset (`offsets`, from bone_offsets()), so channels are type 6: rotation-only channels (type 4) make the
    game place the bone at a zero offset (tested: Mongo collapsed)."""
    chans = []
    for bh, typ, keys in clip['channels']:
        if bh not in bones or bh not in offsets or not typ & 4 or typ > 7:
            continue
        fix = qmul(qconj(src_rest[bh]), dst_rest[bh])
        out, prev = [], None
        for t, k in keys:
            q = qmul(key_quat(k), fix)
            n = sum(x * x for x in q) ** 0.5
            q = tuple(x / n for x in q)
            if prev and sum(a * b for a, b in zip(q, prev)) < 0:
                q = tuple(-x for x in q)                    # same rotation, no sign flip between keys
            prev = q
            out.append((t, quat_key(q) + offsets[bh]))
        chans.append((bh, 6, out))
    return dict(hash=fnv1a(name) if name else clip['hash'], seconds=clip['seconds'], channels=chans,
                events=list(clip['events']) if keep_events else [])


def build(base, clips, keep_addr=False):
    """base (Trm) with its animation block replaced by `clips` (dicts as in Trm.clips). keep_addr: write each clip's
    leftover export-tool address back (build(t, t.clips, True) gives the file back byte for byte); else 0."""
    recs, chans, keys, events, pool = b'', b'', b'', b'', bytearray()
    nch = nk = nev = 0
    for c in clips:
        recs += struct.pack('>IIfIIIII', c['hash'], len(c['channels']), c['seconds'], 0,
                            0x10000 | len(c['events']), nch, nev, c.get('addr', 0) if keep_addr else 0)
        for bh, typ, ks in c['channels']:
            chans += struct.pack('>4I', bh, len(ks), typ, nk)
            for t, kd in ks:
                assert len(kd) == key_size(typ)
                keys += struct.pack('>fI', t, len(pool))
                pool += kd
            nch += 1
            nk += len(ks)
        for t, e in c['events']:
            events += struct.pack('>fI', t, e)
            nev += 1
    block = recs + chans + keys + events + bytes(pool)
    d = bytearray(base.d)
    old_end = base.block + base.block_size
    out = d[:base.block] + block + d[old_end:]
    struct.pack_into('>H', out, 16 + 2 * 8, len(clips))
    struct.pack_into('>H', out, 16 + 2 * 9, nch)
    struct.pack_into('>H', out, 16 + 2 * 10, nk)
    struct.pack_into('>H', out, 16 + 2 * 11, nev)
    struct.pack_into('>I', out, 0x44, len(block))
    size = struct.unpack_from('<I', out, 4)[0]
    struct.pack_into('<I', out, 4, size + len(block) - base.block_size)
    return bytes(out)


# ---- retargeting by world directions (rest poses differ: Gingy rests in a T-pose, Mongo mid-stride) ----

def qrows(q):
    """Rotation matrix (rows = axes, v_world = v_local * M) of a key quaternion (x, y, z, w)."""
    x, y, z, w = q
    return [[1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)],
            [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)],
            [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)]]


def _mm(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def _vm(v, m):
    return [sum(v[k] * m[k][j] for k in range(3)) for j in range(3)]


def _tr(m):
    return [[m[j][i] for j in range(3)] for i in range(3)]


def _norm(v):
    n = sum(x * x for x in v) ** 0.5
    return [x / n for x in v] if n > 1e-9 else [0.0, 1.0, 0.0]


def _arc(a, b):
    """Row matrix R with a * R = b (unit vectors), shortest rotation."""
    c = sum(x * y for x, y in zip(a, b))
    if c > 0.999999:
        return [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
    ax = [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
    if sum(x * x for x in ax) < 1e-12:
        ax = [1.0, 0.0, 0.0] if abs(a[0]) < 0.9 else [0.0, 1.0, 0.0]
        ax = _norm([a[1] * ax[2] - a[2] * ax[1], a[2] * ax[0] - a[0] * ax[2], a[0] * ax[1] - a[1] * ax[0]])
    ax = _norm(ax)
    s = (1 - c * c) ** 0.5
    x, y, z = ax
    t = 1 - c
    col = [[t * x * x + c, t * x * y - s * z, t * x * z + s * y],
           [t * x * y + s * z, t * y * y + c, t * y * z - s * x],
           [t * x * z - s * y, t * y * z + s * x, t * z * z + c]]
    return _tr(col)                                   # column rotation -> row convention


def _rig(trm):
    c = trm.counts
    na, nb, nn = c[2], c[5], c[6]
    par = struct.unpack_from('>%dh' % nb, trm.d, 0x98 + 8 * na + 8 * nn + trm.extra)
    mats = [struct.unpack_from('>16f', trm.d, 0x98 + 8 * na + 8 * nn + trm.extra + 2 * nb + 0x40 * b) for b in range(nb)]
    rest = [([[m[0], m[1], m[2]], [m[4], m[5], m[6]], [m[8], m[9], m[10]]], [m[12], m[13], m[14]]) for m in mats]
    names = {i: h for h, i in trm.bones.items()}
    return par, rest, names


def _sample(keys, t, typ):
    """(quat or None, translation or None) of a channel at time t (linear / normalized lerp between keys)."""
    if t <= keys[0][0]:
        a = b = keys[0]
        f = 0.0
    elif t >= keys[-1][0]:
        a = b = keys[-1]
        f = 0.0
    else:
        i = 1
        while keys[i][0] < t:
            i += 1
        a, b = keys[i - 1], keys[i]
        f = (t - a[0]) / (b[0] - a[0]) if b[0] > a[0] else 0.0
    q = tr = None
    o = 0
    if typ & 4:
        qa, qb = key_quat(a[1]), key_quat(b[1])
        if sum(x * y for x, y in zip(qa, qb)) < 0:
            qb = tuple(-x for x in qb)
        q = tuple(x + (y - x) * f for x, y in zip(qa, qb))
        n = sum(x * x for x in q) ** 0.5
        q = tuple(x / n for x in q)
        o = 8
    if typ & 2:
        ta = struct.unpack_from('<3f', a[1], o)
        tb = struct.unpack_from('<3f', b[1], o)
        tr = [x + (y - x) * f for x, y in zip(ta, tb)]
    return q, tr


def _pose(trm, rig, chans, t):
    """World (rotation rows, position) of every bone of `trm` at time t of a clip's channels."""
    par, rest, names = rig
    W = []
    for b in range(len(par)):
        R, P = rest[b]
        ch = chans.get(names.get(b))
        if ch:
            q, tr = _sample(ch[1], t, ch[0])
            if q:
                R = qrows(q)
            if tr:
                P = tr
        if par[b] < 0:
            W.append((R, list(P)))
        else:
            PR, PP = W[par[b]]
            W.append((_mm(R, PR), [x + y for x, y in zip(_vm(P, PR), PP)]))
    return W


def _rot(axis, ang):
    """Row matrix rotating by `ang` radians about the unit `axis` (v * R)."""
    c, s = math.cos(ang), math.sin(ang)
    x, y, z = axis
    t = 1 - c
    col = [[t * x * x + c, t * x * y - s * z, t * x * z + s * y],
           [t * x * y + s * z, t * y * y + c, t * y * z - s * x],
           [t * x * z - s * y, t * y * z + s * x, t * z * z + c]]
    return _tr(col)


def _cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _sub(a, b):
    return [x - y for x, y in zip(a, b)]


def _end_point(W, par, b, child):
    """Where bone b ends: its child's position, else its +Y axis for the length of its parent bone."""
    if child is not None:
        return W[child][1]
    R, P = W[b]
    ln = sum(x * x for x in _sub(P, W[par[b]][1])) ** 0.5 if par[b] >= 0 else 1.0
    return [P[k] + R[1][k] * ln for k in range(3)]


def hinge_axes(trm, clip, hinges, chain=None, samples=40):
    """{bone hash: hinge axis in that bone's local frame} for each (upper, lower) pair in `hinges` (elbow / knee),
    from the model's own clip (bend-weighted average of (lower - upper) x (end - lower) over the clip and the rest
    pose). Both the upper and the lower bone get the same hinge, each in its own frame."""
    rig = _rig(trm)
    par, rest, names = rig
    idx = {h: i for i, h in names.items()}
    chans = {bh: (typ, keys) for bh, typ, keys in clip['channels'] if typ <= 7 and keys}
    poses = [_pose(trm, rig, {}, 0.0)] + [_pose(trm, rig, chans, clip['seconds'] * i / samples)
                                          for i in range(samples + 1)]
    out = {}
    for up, lo in hinges:
        a, b = idx[up], idx[lo]
        kids = [c for c in range(len(par)) if par[c] == b and c in names]
        end = idx[chain[lo]] if chain and lo in chain else (kids[0] if kids else None)
        su, sl = [0.0] * 3, [0.0] * 3
        for W in poses:
            n = _cross(_sub(W[b][1], W[a][1]), _sub(_end_point(W, par, b, end), W[b][1]))
            su = [x + y for x, y in zip(su, _vm(n, _tr(W[a][0])))]
            sl = [x + y for x, y in zip(sl, _vm(n, _tr(W[b][0])))]
        out[up], out[lo] = _norm(su), _norm(sl)
    return out


def _m3q(M):
    return mat_quat([M[0][0], M[0][1], M[0][2], 0, M[1][0], M[1][1], M[1][2], 0, M[2][0], M[2][1], M[2][2], 0,
                     0, 0, 0, 1])


def _qscale(q, k):
    """Rotation q scaled to k times its angle (k = 0: none, 1: all)."""
    x, y, z, w = q if q[3] >= 0 else tuple(-v for v in q)
    a = 2 * math.acos(max(-1.0, min(1.0, w)))
    s = math.sin(a / 2)
    if s < 1e-9:
        return (0.0, 0.0, 0.0, 1.0)
    f = math.sin(k * a / 2) / s
    return (x * f, y * f, z * f, math.cos(k * a / 2))


def ref_pose(trm, clip, t):
    """World pose (as _pose) of a model at time t of one of its clips: a reference for retarget(ref=...)."""
    rig = _rig(trm)
    return _pose(trm, rig, {bh: (typ, keys) for bh, typ, keys in clip['channels'] if typ <= 7 and keys}, t)


def smooth_quats(qs, passes=1):
    """[1 2 1]/4 filter on a key list of quaternions (same hemisphere), ends kept."""
    for _ in range(passes):
        if len(qs) < 3:
            return qs
        o = [qs[0]]
        for i in range(1, len(qs) - 1):
            q = [(a + 2 * b + c) / 4 for a, b, c in zip(qs[i - 1], qs[i], qs[i + 1])]
            n = sum(x * x for x in q) ** 0.5
            o.append(tuple(x / n for x in q))
        o.append(qs[-1])
        qs = o
    return qs


def retarget(src, clip, dst, out_bones, offsets, name=None, fps=15.0, keep_events=True, chain=None, whole=(),
             hold=None, hinges=None, roll_limit=None, pelvis=None, smooth=0, ref=None, gain=None):
    """`clip` of model `src` re-posed onto model `dst`, frame by frame at `fps`, by matching each bone's world
    direction: toward its child (`chain` first), or for an end bone of `dst` (no child) its length axis +Y toward
    the source bone's own child (e.g. Gingy's foot below his knee). Bones in `whole` (the head) take the source's
    whole world rotation relative to its rest instead (D = D_rest * S_rest^T * S), so their facing carries over
    (direction matching leaves the turn about the bone free: Mongo's head faced the wrong way). Output: channels for
    the bone hashes in `out_bones` (type 6, `dst`'s own bone offsets as translation). Bones in `hold`
    {hash: quaternion} keep that local rotation; their children are still solved in world space against it (e.g.
    an upright torso under a source that leans forward).
    `hinges` {bone hash: local hinge axis} (hinge_axes()): after aiming, those bones also roll about their length
    so their hinge matches the source's elbow / knee bend plane (direction matching alone leaves the roll free and it
    wobbled: "flopping in the wind"); a nearly straight source limb keeps the previous frame's plane. The roll is
    softly limited to `roll_limit` {bone hash: degrees} away from the aim-only solution.
    `pelvis` (hash, scale): that bone also follows the source's height change from its rest (crouch on landing),
    scaled; translation keys then differ per frame.
    `smooth`: passes of a [1 2 1] filter over the output rotations.
    `ref` (source world pose, destination world pose) from ref_pose(): relative transfer instead of all the above
    (except `hold`): every bone takes the source's world rotation change from its reference pose, applied to the
    destination's reference pose (D = D_ref * S_ref^T * S), scaled per bone by `gain` {hash: 0..1}. With both
    references a matching stance (Thelonius's idle <-> Mongo's walk stance) Mongo keeps his own build (cookie arms
    out, legs under him) and only gains the motion; the roll is transferred too, so nothing spins freely. The
    `pelvis` lift is then measured from the source reference too."""
    hinges = hinges or {}
    roll_limit = roll_limit or {}
    if ref:
        SREF, DREF = ref
    poles = {}                                        # hinge chain (upper hash) -> previous frame's pole
    sr, dr = _rig(src), _rig(dst)
    spar, srest, snames = sr
    dpar, drest, dnames = dr
    sidx = {h: i for i, h in snames.items()}
    SREST, DREST = _pose(src, sr, {}, 0.0), _pose(dst, dr, {}, 0.0)
    # the source's own longest child of each bone (for end bones of dst)
    schild = {}
    for b in range(len(spar)):
        best = None
        for c in range(len(spar)):
            if spar[c] == b:
                ln = sum(x * x for x in srest[c][1])
                if best is None or ln > best[0]:
                    best = (ln, c)
        if best and best[0] > 1e-8:
            schild[b] = best[1]
    schans = {bh: (typ, keys) for bh, typ, keys in clip['channels'] if typ <= 7 and keys}
    # direction child per destination bone: `chain` {bone hash: child hash} first (a spine must aim at the next
    # spine bone or the head, not at a shoulder), else a child that also exists (by hash) in the source
    didx = {h: i for i, h in dnames.items()}
    dchild = {didx[a]: didx[b] for a, b in (chain or {}).items() if a in didx and b in didx and a in sidx and b in sidx}
    for b in range(len(dpar)):
        for c in range(len(dpar)):
            if b not in dchild and dpar[c] == b and dnames.get(c) in sidx and dnames.get(b) in sidx:
                dchild[b] = c
                break
    n = max(1, int(round(clip['seconds'] * fps)))
    times = [clip['seconds'] * i / n for i in range(n + 1)]
    out = {dnames[b]: [] for b in range(len(dpar)) if dnames.get(b) in out_bones}
    lift = {}

    def self_pole(b, s, SW):
        """The source's bend-plane normal for destination hinge bone b (source bone s), continuous over frames."""
        h = dnames[b]
        if b in dchild and dnames[dchild[b]] in hinges:          # upper bone: (b, child, child's end)
            lo = dchild[b]
            a, m = s, sidx[dnames[lo]]
        else:                                                    # lower bone: (parent, b, b's end)
            if dnames.get(dpar[b]) not in sidx:
                return None
            a, m = sidx[dnames[dpar[b]]], s
            lo = b
        if lo in dchild:
            e = SW[sidx[dnames[dchild[lo]]]][1]
        elif m in schild:
            e = SW[schild[m]][1]
        else:
            return None
        u, v = _sub(SW[m][1], SW[a][1]), _sub(e, SW[m][1])
        nu = (_dot(u, u) * _dot(v, v)) ** 0.5
        if nu < 1e-12:
            return poles.get(h)
        n = [x / nu for x in _cross(u, v)]                      # length = sin(bend)
        prev = poles.get(h)
        if prev is not None:
            if _dot(n, prev) < 0 and _dot(n, n) < 0.25:          # nearly straight and flipped: keep the old plane
                n = [-x for x in n]
            n = [x + 0.35 * y for x, y in zip(n, prev)]
        elif _dot(n, n) < 0.01:
            return None
        n = _norm(n)
        poles[h] = n
        return n

    for t in times:
        SW = _pose(src, sr, schans, t)
        DW = []
        for b in range(len(dpar)):
            L, P = drest[b]
            h = dnames.get(b)
            Rp = DW[dpar[b]][0] if dpar[b] >= 0 else [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
            Pp = DW[dpar[b]][1] if dpar[b] >= 0 else [0.0, 0.0, 0.0]
            if hold and h in hold:
                L = qrows(hold[h])
            elif ref and h in sidx:
                s = sidx[h]
                X = _mm(_tr(SREF[s][0]), SW[s][0])           # the source's world change from its reference pose
                k = (gain or {}).get(h, 1.0)
                if k != 1.0:
                    X = qrows(_qscale(_m3q(X), k))
                Rw = _mm(DREF[b][0], X)
                L = _mm(Rw, _tr(Rp))
            elif h in sidx and h in whole:
                s = sidx[h]
                Rw = _mm(_mm(DREST[b][0], _tr(SREST[s][0])), SW[s][0])
                L = _mm(Rw, _tr(Rp))
            elif h in sidx:
                s = sidx[h]
                Rw = _mm(L, Rp)
                if b in dchild:
                    c = dchild[b]
                    cur = _norm(_vm(drest[c][1], Rw))
                    sc = sidx[dnames[c]]
                    want = _norm([x - y for x, y in zip(SW[sc][1], SW[s][1])])
                elif s in schild:
                    cur = _norm(_vm([0.0, 1.0, 0.0], Rw))
                    want = _norm([x - y for x, y in zip(SW[schild[s]][1], SW[s][1])])
                else:
                    cur = _norm(_vm([0.0, 1.0, 0.0], Rw))
                    want = _norm(_vm([0.0, 1.0, 0.0], SW[s][0]))
                Rw = _mm(Rw, _arc(cur, want))
                if h in hinges:
                    pole = self_pole(b, s, SW)
                    if pole is not None:
                        hw = _vm(hinges[h], Rw)
                        hw = _sub(hw, [x * _dot(hw, want) for x in want])
                        pp = _sub(pole, [x * _dot(pole, want) for x in want])
                        if _dot(hw, hw) > 1e-10 and _dot(pp, pp) > 1e-10:
                            th = math.atan2(_dot(want, _cross(hw, pp)), _dot(hw, pp))
                            lim = math.radians(roll_limit.get(h, 180.0))
                            if lim < math.pi:
                                th = lim * math.tanh(th / lim)
                            Rw = _mm(Rw, _rot(want, th))
                L = _mm(Rw, _tr(Rp))
            if pelvis and h == pelvis[0] and h in sidx:
                s = sidx[h]
                dw = [(x - y) * pelvis[1] for x, y in zip(SW[s][1], (SREF if ref else SREST)[s][1])]
                P = [x + y for x, y in zip(struct.unpack('<3f', offsets[h]), _vm(dw, _tr(Rp)))]
                lift[t] = P
            Rw = _mm(L, Rp)
            DW.append((Rw, [x + y for x, y in zip(_vm(P, Rp), Pp)]))
            if h in out:
                q = mat_quat([L[0][0], L[0][1], L[0][2], 0, L[1][0], L[1][1], L[1][2], 0,
                              L[2][0], L[2][1], L[2][2], 0, 0, 0, 0, 1])
                out[h].append((t, q))
    chans = []
    for h, ks in out.items():
        prev, qs = None, []
        for t, q in ks:
            if prev and sum(a * b for a, b in zip(q, prev)) < 0:
                q = tuple(-x for x in q)
            prev = q
            qs.append(q)
        qs = smooth_quats(qs, smooth)
        keys = []
        for (t, _), q in zip(ks, qs):
            tr = struct.pack('<3f', *lift[t]) if pelvis and h == pelvis[0] and t in lift else offsets[h]
            keys.append((t, quat_key(q) + tr))
        chans.append((h, 6, keys))
    return dict(hash=fnv1a(name) if name else clip['hash'], seconds=clip['seconds'], channels=chans,
                events=list(clip['events']) if keep_events else [])


def still(clip, t, bones, seconds):
    """Channels holding `clip`'s pose at time t for the bone hashes in `bones` (two equal keys, 0 and `seconds`)."""
    chans = []
    for bh, typ, keys in clip['channels']:
        if bh not in bones or typ not in (2, 4, 6) or not keys:
            continue
        q, tr = _sample(keys, t, typ)
        kd = (quat_key(q) if q else b'') + (struct.pack('<3f', *tr) if tr else b'')
        chans.append((bh, typ, [(0.0, kd), (seconds, kd)]))
    return chans


def ease_ends(clip, rest_clip, rest_t, fade_in, fade_out):
    """`clip` blended (smoothstep) from `rest_clip`'s pose at rest_t over its first `fade_in` seconds and back to it
    over its last `fade_out` seconds, rotation and translation, so switching from / to that clip (the walk) does not
    pop. Channels (type 6) keep their key times."""
    rest = {bh: (typ, keys) for bh, typ, keys in rest_clip['channels']}
    T_ = clip['seconds']
    chans = []
    for bh, typ, keys in clip['channels']:
        if bh not in rest or typ != 6 or not keys:
            chans.append((bh, typ, keys))
            continue
        rq, rt = _sample(rest[bh][1], rest_t, rest[bh][0])
        out = []
        for t, kd in keys:
            w = 1.0
            if fade_in > 0 and t < fade_in:
                w = min(w, t / fade_in)
            if fade_out > 0 and t > T_ - fade_out:
                w = min(w, (T_ - t) / fade_out)
            w = max(0.0, min(1.0, w))
            w = w * w * (3 - 2 * w)
            q = key_quat(kd)
            if rq and w < 1.0:
                a = rq if sum(x * y for x, y in zip(rq, q)) >= 0 else tuple(-x for x in rq)
                q = [x + (y - x) * w for x, y in zip(a, q)]
                n = sum(x * x for x in q) ** 0.5
                q = tuple(x / n for x in q)
            tr = struct.unpack_from('<3f', kd, 8)
            if rt and w < 1.0:
                tr = [x + (y - x) * w for x, y in zip(rt, tr)]
            out.append((t, quat_key(q) + struct.pack('<3f', *tr)))
        chans.append((bh, typ, out))
    return dict(clip, channels=chans)


def retime(clip, points):
    """`clip` with time warped piecewise-linearly: points [(old time, new time), ...] (both increasing, starting at
    (0, 0) and ending at the clip's length -> the new length). Key and event times are mapped."""
    def warp(t):
        for (a0, b0), (a1, b1) in zip(points, points[1:]):
            if t <= a1 or (a1, b1) == points[-1]:
                f = 0.0 if a1 == a0 else (t - a0) / (a1 - a0)
                return b0 + f * (b1 - b0)
        return points[-1][1]
    return dict(clip, seconds=points[-1][1],
                channels=[(bh, typ, [(warp(t), kd) for t, kd in keys]) for bh, typ, keys in clip['channels']],
                events=[(warp(t), e) for t, e in clip['events']])


def stretch(clip, k):
    """`clip` played k times slower (key and event times scaled)."""
    return dict(clip, seconds=clip['seconds'] * k,
                channels=[(bh, typ, [(t * k, kd) for t, kd in keys]) for bh, typ, keys in clip['channels']],
                events=[(t * k, e) for t, e in clip['events']])


# ---- hand-made poses (2026-11-15: Mongo's stance and jumps) ----

def _frame(aim_l, lat_l, aim_w, lat_w):
    """Row matrix R (local -> world) taking local aim_l to world aim_w and local lat_l into the plane of
    (aim_w, lat_w) on lat_w's side (Gram-Schmidt on both)."""
    def basis(a, l):
        a = _norm(a)
        l = _norm(_sub(l, [x * _dot(l, a) for x in a]))
        return [a, l, _cross(a, l)]
    A, B = basis(aim_l, lat_l), basis(aim_w, lat_w)
    # R = A^T B as rows: v_local * R = v_world
    return [[sum(A[k][i] * B[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def stance_pose(trm, clip, t, spec, offsets, pelvis=None, ground=None):
    """A standing pose: `clip`'s pose at t with the bones in `spec` re-aimed in world space.
    spec {bone hash: (aim, aim_world, lateral_world[, lateral_local])}: aim = child bone hash (aim at it) or a local
    axis tuple; the bone's lateral axis (`lateral_local`, else its local axis most lateral in the clip's pose) is
    turned into the plane of (aim_world, lateral_world) on the side it is on in the clip's pose (removes twist). Bones not in spec keep their local rotation. `pelvis` (hash) with `ground`
    (foot end-point bone hashes, target height): the pelvis is moved up / down so the lowest foot is at that height.
    Returns a clip dict (2 equal keys per bone, type 6) named 'stance'."""
    rig = _rig(trm)
    par, rest, names = rig
    idx = {h: i for i, h in names.items()}
    chans = {bh: (typ, keys) for bh, typ, keys in clip['channels'] if typ <= 7 and keys}
    W0 = _pose(trm, rig, chans, t)
    local = {}
    for b in range(len(par)):
        h = names.get(b)
        if h in chans:
            q, _ = _sample(chans[h][1], t, chans[h][0])
            local[b] = qrows(q) if q else rest[b][0]
        else:
            local[b] = rest[b][0]
    W = []
    for b in range(len(par)):
        h = names.get(b)
        Rp = W[par[b]][0] if par[b] >= 0 else [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
        L = local[b]
        if h in spec:
            aim, aim_w, lat_w = spec[h][:3]
            if isinstance(aim, tuple):
                aim_l = list(aim)
            else:
                aim_l = list(struct.unpack('<3f', offsets[aim]))   # the child's offset in this bone's frame
            R0 = W0[b][0]
            if len(spec[h]) > 3:                             # explicit local lateral axis (e.g. the knee hinge)
                lat_l = list(spec[h][3])
            else:
                lat_l = max(([1.0, 0, 0], [0, 1.0, 0], [0, 0, 1.0]),
                            key=lambda ax: abs(_dot(_vm(ax, R0), [1.0, 0, 0])) - abs(_dot(_vm(ax, R0),
                                                                                          _norm(aim_w))))
            side = 1.0 if _dot(_vm(lat_l, R0), [1.0, 0, 0]) >= 0 else -1.0
            Rw = _frame(aim_l, lat_l, aim_w, [x * side for x in lat_w])
            L = _mm(Rw, _tr(Rp))
            local[b] = L
        W.append((_mm(L, Rp), None))
    tr = {names[b]: offsets[names[b]] for b in range(len(par)) if names.get(b) in offsets}
    if pelvis and ground:
        def chans_of():
            return {names[b]: (6, [(0.0, quat_key(_m3q(local[b])) + tr[names[b]])])
                    for b in range(len(par)) if names.get(b) in tr}
        Wp = _pose(trm, rig, chans_of(), 0.0)
        feet, height = ground
        low = min(_end_point(Wp, par, idx[f], None)[1] for f in feet)
        b = idx[pelvis]
        Rpw = Wp[par[b]][0] if par[b] >= 0 else [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
        P = [x + y for x, y in zip(struct.unpack('<3f', tr[pelvis]), _vm([0.0, height - low, 0.0], _tr(Rpw)))]
        tr[pelvis] = struct.pack('<3f', *P)
    out = []
    for b in range(len(par)):
        h = names.get(b)
        if h in tr:
            kd = quat_key(_m3q(local[b])) + tr[h]
            out.append((h, 6, [(0.0, kd), (1.0, kd)]))
    return dict(hash=fnv1a('stance'), seconds=1.0, channels=out, events=[])


def _euler_rows(tilt, yaw, roll):
    """World delta (row matrix) from degrees: tilt about +X (an up-pointing bone leans toward +Z, a down-pointing
    one swings toward -Z), yaw about +Y, roll about +Z (a +X-pointing bone rises toward +Y)."""
    R = _rot([0.0, 0.0, 1.0], math.radians(roll))
    R = _mm(R, _rot([1.0, 0.0, 0.0], math.radians(tilt)))
    return _mm(R, _rot([0.0, 1.0, 0.0], math.radians(yaw)))


def euler_of(R):
    """(tilt, yaw, roll) degrees with _euler_rows(tilt, yaw, roll) == R (the inverse of _euler_rows)."""
    C = _tr(R)
    m23 = max(-1.0, min(1.0, C[1][2]))
    x = math.asin(-m23)
    if abs(m23) < 0.9999999:
        y = math.atan2(C[0][2], C[2][2])
        z = math.atan2(C[1][0], C[1][1])
    else:
        y = math.atan2(-C[2][0], C[0][0])
        z = 0.0
    return math.degrees(x), math.degrees(y), math.degrees(z)


def _catmull(ps, i, f):
    p0, p1, p2, p3 = ps[max(i - 1, 0)], ps[i], ps[min(i + 1, len(ps) - 1)], ps[min(i + 2, len(ps) - 1)]
    f2, f3 = f * f, f * f * f
    return 0.5 * (2 * p1 + (-p0 + p2) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f2 + (-p0 + 3 * p1 - 3 * p2 + p3) * f3)


def pose_clip(trm, stance, name, seconds, keys, fps=30.0, pelvis=None, events=()):
    """A hand-keyed clip on top of a stance clip (stance_pose()). keys: [(time, {bone hash: (tilt, yaw, roll)},
    pelvis drop)], world deltas in degrees (_euler_rows) applied to the stance's world rotation of that bone; a bone
    keyed in no key follows its parent's delta rigidly (an arm keyed at the shoulder moves whole). Values are
    Catmull-Rom interpolated between keys (missing = 0 in that key); the pelvis (hash) drops by `drop` units.
    A key may carry a 4th item {'body': (tilt, yaw, roll), 'move': (x, y, z)} (2026-11-16, falls): the whole posed
    body turned by `body` (degrees, _euler_rows, about the pelvis joint) and the pelvis moved by `move` (world units,
    on top of `drop`)."""
    rig = _rig(trm)
    par, rest, names = rig
    stc = {bh: (typ, ks) for bh, typ, ks in stance['channels']}
    SW = _pose(trm, rig, stc, 0.0)
    keys = [tuple(k) + ({},) * (4 - len(k)) for k in keys]
    explicit = set()
    for _, d, _, _ in keys:
        explicit |= set(d)
    whole = any(k[3] for k in keys)
    I3 = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
    times = [k[0] for k in keys]
    n = max(1, int(round(seconds * fps)))
    out = {h: [] for h, _, _ in stance['channels']}
    for i in range(n + 1):
        t = seconds * i / n
        j = 0
        while j < len(times) - 2 and times[j + 1] <= t:
            j += 1
        f = 0.0 if times[j + 1] <= times[j] else max(0.0, min(1.0, (t - times[j]) / (times[j + 1] - times[j])))
        drop = _catmull([k[2] for k in keys], j, f)
        B = move = None
        if whole:
            B = _euler_rows(*[_catmull([k[3].get('body', (0, 0, 0))[c] for k in keys], j, f) for c in range(3)])
            move = [_catmull([k[3].get('move', (0, 0, 0))[c] for k in keys], j, f) for c in range(3)]
        X = {}
        DW = []
        for b in range(len(par)):
            h = names.get(b)
            if par[b] < 0:
                X[b] = I3                                  # the root stays (it has no channel)
            elif h in explicit:
                e = [_catmull([k[1].get(h, (0, 0, 0))[c] for k in keys], j, f) for c in range(3)]
                X[b] = _mm(_euler_rows(*e), B) if B else _euler_rows(*e)
            elif B and par[par[b]] < 0:
                X[b] = B                                   # the pelvis carries the whole-body turn
            else:
                X[b] = X[par[b]]
            Rw = _mm(SW[b][0], X[b])
            Rp = DW[par[b]] if par[b] >= 0 else [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
            DW.append(Rw)
            if h in out:
                L = _mm(Rw, _tr(Rp))
                q = _m3q(L)
                st = stc[h][1][0][1]
                tr = st[8:20]
                if pelvis and h == pelvis and (drop or move):
                    P = list(struct.unpack('<3f', tr))
                    w = [0.0, -drop, 0.0] if not move else [move[0], move[1] - drop, move[2]]
                    P = [x + y for x, y in zip(P, _vm(w, _tr(Rp)))]
                    tr = struct.pack('<3f', *P)
                out[h].append((t, q, tr))
    chans = []
    for h, ks in out.items():
        prev, kk = None, []
        for t, q, tr in ks:
            if prev and _dot(q, prev) < 0:
                q = tuple(-x for x in q)
            prev = q
            kk.append((t, quat_key(q) + tr))
        chans.append((h, 6, kk))
    return dict(hash=fnv1a(name), seconds=seconds, channels=chans, events=list(events))


def overlay(trm, base, t0, t1, name, seconds, keys, fps=30.0, pelvis=None, events=()):
    """A clip playing `base` from t0 to t1 (sped up to `seconds`) with hand-keyed world deltas on top (as
    pose_clip: keys [(time, {bone hash: (tilt, yaw, roll)}, drop)], Catmull-Rom). A keyed bone's extra rotation is
    applied in world space after its parent's (L' = L * Rp' * X * Rp'^T), so children follow it rigidly (key spine1
    to dip the whole upper body). The pelvis (hash) drops by `drop`. Used for the running landing: the walk stride
    keeps the feet stepping (no sliding) with the impact dip layered on."""
    rig = _rig(trm)
    par, rest, names = rig
    bc = {bh: (typ, ks) for bh, typ, ks in base['channels'] if typ <= 7 and ks}
    explicit = set()
    for _, d, _ in keys:
        explicit |= set(d)
    times = [k[0] for k in keys]
    n = max(1, int(round(seconds * fps)))
    out = {h: [] for h in bc}
    I3 = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
    for i in range(n + 1):
        t = seconds * i / n
        tb = t0 + (t1 - t0) * t / seconds
        tb = tb % base['seconds']                       # the base clip loops (a long overlay wraps it)
        j = 0
        while j < len(times) - 2 and times[j + 1] <= t:
            j += 1
        f = 0.0 if times[j + 1] <= times[j] else max(0.0, min(1.0, (t - times[j]) / (times[j + 1] - times[j])))
        drop = _catmull([k[2] for k in keys], j, f)
        Wn = []
        for b in range(len(par)):
            h = names.get(b)
            L = rest[b][0]
            tr = None
            if h in bc:
                q, tr = _sample(bc[h][1], tb, bc[h][0])
                if q:
                    L = qrows(q)
            Rp = Wn[par[b]] if par[b] >= 0 else I3
            if h in explicit:
                e = [_catmull([k[1].get(h, (0, 0, 0))[c] for k in keys], j, f) for c in range(3)]
                L = _mm(_mm(_mm(L, Rp), _euler_rows(*e)), _tr(Rp))
            Wn.append(_mm(L, Rp))
            if h in out:
                typ = bc[h][0]
                if tr is None:
                    tr = list(struct.unpack('<3f', bc[h][1][0][1][8:20])) if typ == 6 else [0.0, 0.0, 0.0]
                if pelvis and h == pelvis and drop:
                    tr = [x + y for x, y in zip(tr, _vm([0.0, -drop, 0.0], _tr(Rp)))]
                out[h].append((t, _m3q(L), tr))
    chans = []
    for h, ks in out.items():
        prev, kk = None, []
        for t, q, tr in ks:
            if prev and _dot(q, prev) < 0:
                q = tuple(-x for x in q)
            prev = q
            kk.append((t, quat_key(q) + struct.pack('<3f', *tr)))
        chans.append((h, 6, kk))
    return dict(hash=fnv1a(name), seconds=seconds, channels=chans, events=list(events))


def compose(name, seconds, events, *channel_lists):
    """One clip from several channel lists (the first list naming a bone wins)."""
    seen, chans = set(), []
    for cl in channel_lists:
        for ch in cl:
            if ch[0] not in seen:
                seen.add(ch[0])
                chans.append(ch)
    return dict(hash=fnv1a(name), seconds=seconds, channels=chans, events=list(events))
