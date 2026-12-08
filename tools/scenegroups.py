"""Assembled scenery in a stock level model: the pieces (atomics) that make one thing (Swamp's big pipe loop, the
boot house), so the editor offers each as ONE piece. Read by the editor's asset cache (editor/tools/assetcache.py:
a merged mesh per group) and the exporter (trackbuild.place_scenery: the members placed one by one).

A group is a scenery "atomic" id of its own: GROUP_BASE + its first instance's index, so the editor's scenery
paths ("level:<l>;atomic:<n>") work for it unchanged.

Level header (testtrack.level_header): +0x98 instances x count[3] {u16 frame, u16 atomic, u32 tint}, then u16
parent per frame (count[5]), then the frames' 4x4 BE matrices (local to the parent; model space, X mirrored).
Two kinds of group (2026-12-04, r01_swamp: the loop is frame 893's subtree, 29 pieces, all frames translation only;
the boot is atomics 58 + 229 under different frames):
  - a frame subtree that is compact (2+ pieces, all scenery-sized, together within GROUP_MAX): the highest such;
  - pieces that touch (their boxes overlap) and share a texture few of the level's pieces use (<= RARE_USES).
Only pieces whose frames are plain moves (no turn, no scale) are grouped."""
import math
import struct

GROUP_BASE = 10000
SCENERY_MAX = 150.0          # a piece bigger than this is terrain (assetcache.SCENERY_MAX)
GROUP_MAX = 320.0            # a group's box diagonal at most
RARE_USES = 8

_CACHE = {}


def _frames(d, counts):
    ninst, nb = counts[3], counts[5]
    inst = [struct.unpack_from('>HHI', d, 0x98 + 8 * k)[:2] for k in range(ninst)]
    po = 0x98 + 8 * ninst
    par = struct.unpack_from('>%dh' % nb, d, po)
    mo = po + 2 * nb
    W = []                                                  # (plain move?, world position as stored)
    for b in range(nb):
        m = struct.unpack_from('>16f', d, mo + 64 * b)
        plain = all(abs(m[i] - (1.0 if i in (0, 5, 10) else 0.0)) < 1e-4 for i in (0, 1, 2, 4, 5, 6, 8, 9, 10))
        P = list(m[12:15])
        if 0 <= par[b] < b:
            pp, PP = W[par[b]]
            plain = plain and pp
            P = [P[k] + PP[k] for k in range(3)]            # (a parent that turns: not plain, not grouped)
        W.append((plain, P))
    return inst, par, W


def level_groups(key, data, counts, bounds):
    """[{'id', 'members': [(atomic, ox, oy, oz)], 'lo', 'hi'}] of a level model (`data` its .trm bytes, `counts` its
    header counts, `bounds(atomic)` -> (texture names, lo, hi as stored) or None); offsets in GAME space (x as the
    game has it) from the group's origin: the middle of its box across, its bottom; lo / hi: the group's box in that
    space. Cached by `key`."""
    if key in _CACHE:
        return _CACHE[key]
    inst, par, W = _frames(data, counts)
    nb = len(par)
    info = {}
    for k, (f, a) in enumerate(inst):
        if f >= nb or not W[f][0]:
            continue
        b = bounds(a)
        if b is None:
            continue
        names, lo, hi = b
        if math.dist(lo, hi) > SCENERY_MAX:
            continue
        P = W[f][1]
        info[k] = (a, f, names, [P[q] + lo[q] for q in range(3)], [P[q] + hi[q] for q in range(3)])
    def box(ks):
        lo = [min(info[k][3][q] for k in ks) for q in range(3)]
        hi = [max(info[k][4][q] for k in ks) for q in range(3)]
        return lo, hi
    kids = {}
    for b, p in enumerate(par):
        kids.setdefault(p, []).append(b)
    on = {}
    for k, (f, a) in enumerate(inst):
        if f < nb:
            on.setdefault(f, []).append(k)
    sub = {}

    def subtree(b):                                         # (instances under frame b, iteratively)
        if b in sub:
            return sub[b]
        out, st = [], [b]
        while st:
            x = st.pop()
            out += on.get(x, [])
            st += kids.get(x, [])
        sub[b] = out
        return out
    groups, used = [], set()
    st = list(kids.get(-1, []))
    while st:
        b = st.pop()
        ks = subtree(b)
        if len(ks) >= 2 and all(k in info for k in ks):
            lo, hi = box(ks)
            if math.dist(lo, hi) <= GROUP_MAX:
                groups.append(sorted(ks))
                used |= set(ks)
                continue
        st += kids.get(b, [])
    # touching pieces with a rare texture in common
    uses = {}
    for a in {v[0] for v in info.values()}:
        for n in bounds(a)[0]:
            uses[n] = uses.get(n, 0) + 1
    rest = sorted(k for k in info if k not in used)
    root = {k: k for k in rest}

    def find(k):
        while root[k] != k:
            root[k] = root[root[k]]
            k = root[k]
        return k
    rare = {k: {n for n in info[k][2] if uses.get(n, 0) <= RARE_USES} for k in rest}
    for i, k in enumerate(rest):
        if not rare[k]:
            continue
        for j in rest[i + 1:]:
            if rare[k] & rare[j] and all(info[k][3][q] <= info[j][4][q] + 0.5 and info[j][3][q] <= info[k][4][q] + 0.5 for q in range(3)):
                root[find(k)] = find(j)
    cl = {}
    for k in rest:
        cl.setdefault(find(k), []).append(k)
    for ks in cl.values():
        if len(ks) >= 2:
            lo, hi = box(ks)
            if math.dist(lo, hi) <= GROUP_MAX:
                groups.append(sorted(ks))
    out = []
    for ks in sorted(groups):
        lo, hi = box(ks)                                   # (as stored: x mirrored)
        gx, gy, gz = -(lo[0] + hi[0]) / 2, lo[1], (lo[2] + hi[2]) / 2
        mem = []
        for k in ks:
            a, f = info[k][0], info[k][1]
            P = W[f][1]
            mem.append((a, -P[0] - gx, P[1] - gy, P[2] - gz))
        w = (hi[0] - lo[0]) / 2, (hi[2] - lo[2]) / 2
        out.append({'id': GROUP_BASE + ks[0], 'members': mem, 'lo': [-w[0], 0.0, -w[1]], 'hi': [w[0], hi[1] - lo[1], w[1]],
                    'origin': [gx, gy, gz]})                # (game space: where the group's origin is in its level)
    _CACHE[key] = out
    return out


def group_by_id(groups, gid):
    return next((g for g in groups if g['id'] == gid), None)
