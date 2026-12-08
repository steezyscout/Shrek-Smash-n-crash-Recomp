"""Aim Mongo's arms by direction (2026-11-17, for the reworked roar).

Why: his stance holds the arms bent (upper arms 28-42 deg backwards, elbows ~55 deg) and differently per side, and
mongo_pose's arm settings rotate about fixed world axes - on a raised arm the forward / back swing spins it along
its length, which twisted the forearms. Here each arm bone gets the shortest rotation from its stance direction to
a target direction (no spin about its length), the same targets mirrored for both sides, so the arms match.

  aim(targets) -> {bone hash hex: (tilt, yaw, roll)}  for mongo_pose(bones=...)
  targets: {'upper': (out, up, fwd), 'fore': (out, up, fwd)} in degrees: 'out' is ignored (the direction points
  away from the body), up = angle above horizontal, fwd = angle toward his front; the same for both sides.
  python devtools/armaim.py up fwd fore_up fore_fwd      prints the overrides

Sides: his left arm = the code's *_R bones (8-10), his right = *_L (11-13) (user names sides from Mongo's view).
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import giantgingy_assets as G   # noqa: E402
import pak                      # noqa: E402
import trm2gltf as X            # noqa: E402
import trmclips as T            # noqa: E402

_CACHE = {}


def _setup():
    if _CACHE:
        return _CACHE
    p = pak.Pak(G.PACK)
    m = T.Trm(G.mongo_source(p.get('gcn/models/animmongo.trm')))
    walk = m.clip('walk')
    st = G.mongo_stance(m, walk, T.bone_offsets(walk))
    rig = T._rig(m)
    SW = T._pose(m, rig, {bh: (typ, ks) for bh, typ, ks in st['channels']}, 0.0)
    (_, _, mesh, sk, _), = [x for x in X.model_meshes(m) if x[3]]

    def tip(fa):                          # forearm tip (his hand) in the forearm's bone space
        M = sk['inv'][fa]
        R = [M[0:3], M[4:7], M[8:11]]
        vs = [i for i in range(len(sk['bones']))
              if dict(zip(sk['bones'][i], sk['weights'][i])).get(fa, 0) > .99]
        loc = sorted(([a + t for a, t in zip(T._vm(mesh['arrays'][9][i], R), M[12:15])] for i in vs),
                     key=lambda v: -sum(x * x for x in v))[:12]
        return [sum(v[k] for v in loc) / 12 for k in range(3)]
    for fa in (9, 12):
        _CACHE[('tip', fa)] = tip(fa)
    _CACHE.update(m=m, st=st, rig=rig, SW=SW)
    _CACHE['tip'] = tip
    return _CACHE


def _unit(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v]


def _dir(up, fwd, sign):
    u, f = math.radians(up), math.radians(fwd)
    return _unit([sign * math.cos(u) * math.cos(f), math.sin(u), math.cos(u) * math.sin(f)])


def euler_of(R):
    """(tilt, yaw, roll) with trmclips._euler_rows(tilt, yaw, roll) == R (as posetool._euler_of)."""
    C = T._tr(R)
    m23 = max(-1.0, min(1.0, C[1][2]))
    x = math.asin(-m23)
    if abs(m23) < 0.9999999:
        y = math.atan2(C[0][2], C[2][2])
        z = math.atan2(C[1][0], C[1][1])
    else:
        y = math.atan2(-C[2][0], C[0][0])
        z = 0.0
    return math.degrees(x), math.degrees(y), math.degrees(z)


def aim(up, fwd, fore_up, fore_fwd):
    """Bone overrides: both upper arms at (up, fwd), both forearms (and hands) at (fore_up, fore_fwd)."""
    c = _setup()
    SW = c['SW']
    out = {}
    for ua, fa, hd, sign in ((8, 9, 10, 1), (11, 12, 13, -1)):        # his left (+X), his right (-X)
        names = c['rig'][2]
        d_up = _unit([b - a for a, b in zip(SW[ua][1], SW[fa][1])])
        tipw = [T._vm(c[('tip', fa)], SW[fa][0])[k] + SW[fa][1][k] for k in range(3)]
        d_fo = _unit([b - a for a, b in zip(SW[fa][1], tipw)])
        Xu = T._arc(d_up, _dir(up, fwd, sign))
        Xf = T._arc(d_fo, _dir(fore_up, fore_fwd, sign))
        out['%08X' % names[ua]] = tuple(round(v, 1) for v in euler_of(Xu))
        out['%08X' % names[fa]] = tuple(round(v, 1) for v in euler_of(Xf))
        out['%08X' % names[hd]] = out['%08X' % names[fa]]
    return out


SIDES = {'his_left': (8, 9, 10, 1), 'his_right': (11, 12, 13, -1)}    # upper arm, forearm, hand, x sign


def world(pose):
    """Per bone (R, position) of a mongo_pose settings dict on the stance."""
    c = _setup()
    clip = T.pose_clip(c['m'], c['st'], 'x', 0.1, [G.pose_key(0, pose), G.pose_key(0.1, pose)], fps=10,
                       pelvis=G.M_PELVIS)
    return T._pose(c['m'], c['rig'], {bh: (typ, ks) for bh, typ, ks in clip['channels']}, 0.0)


def reach(side, W, target, pole, twist=0.0, upper_twist=0.0, hinge=False):
    """Bone overrides (mongo_pose bones=) for one arm so its hand end (the forearm tip) reaches `target` (world),
    from the shoulder where it is in pose W; the elbow bends toward `pole` (a world direction). Two-bone reach;
    targets out of range are pulled in. Bones turn the shortest way from their stance directions, then the forearm
    (and hand) turns `twist` degrees about its own length (to turn the palm; 2026-11-17, laugh: his left palm faced
    up); `upper_twist` turns the upper arm about its length the same way, so the elbow does not wring (the arm
    collapsed there with the whole turn on the forearm).
    hinge=True: both bones keep the elbow a pure hinge - each turns so its direction AND the elbow's bend axis (normal
    of the upper arm / forearm plane) go from stance to pose, so the forearm never twists against the upper arm
    (2026-11-17, laugh: the shortest-arc turns wrung his left elbow and forearm). The pole then sets the arm's roll."""
    c = _setup()
    SW = c['SW']
    ua, fa, hd, sign = SIDES[side]
    names = c['rig'][2]
    S = W[ua][1]
    a = math.dist(SW[ua][1], SW[fa][1])
    tipw = [T._vm(c[('tip', fa)], SW[fa][0])[k] + SW[fa][1][k] for k in range(3)]
    b = math.dist(SW[fa][1], tipw)
    v = [t - s for t, s in zip(target, S)]
    dist = min(math.sqrt(sum(x * x for x in v)), a + b - 0.05)
    u = _unit(v)
    ca = max(-1.0, min(1.0, (a * a + dist * dist - b * b) / (2 * a * dist)))
    sa = math.sqrt(1 - ca * ca)
    pr = [p - u[k] * sum(x * y for x, y in zip(pole, u)) for k, p in enumerate(pole)]   # pole without its u part
    n = _unit(pr)
    E = [S[k] + a * (ca * u[k] + sa * n[k]) for k in range(3)]
    Tt = [S[k] + dist * u[k] for k in range(3)]
    du = _unit([e - s for e, s in zip(E, S)])
    df = _unit([t - e for t, e in zip(Tt, E)])
    d_up = _unit([y - x for x, y in zip(SW[ua][1], SW[fa][1])])
    d_fo = _unit([y - x for x, y in zip(SW[fa][1], tipw)])
    if hinge:
        def frame(a, n):
            return [a, n, T._cross(a, n)]
        ns = _unit(T._cross(d_up, d_fo))
        npo = _unit(T._cross(du, df))
        Ru = T._mm(T._tr(frame(d_up, ns)), frame(du, npo))      # rows: v * R maps the stance frame to the pose
        Rf = T._mm(T._tr(frame(d_fo, ns)), frame(df, npo))
        Rf = T._mm(Rf, T._rot(df, math.radians(twist)))
        Ru = T._mm(Ru, T._rot(du, math.radians(upper_twist)))
        out = {'%08X' % names[ua]: tuple(round(x, 2) for x in euler_of(Ru)),
               '%08X' % names[fa]: tuple(round(x, 2) for x in euler_of(Rf))}
        out['%08X' % names[hd]] = out['%08X' % names[fa]]
        return out
    out = {'%08X' % names[ua]: tuple(round(x, 2) for x in euler_of(T._mm(T._arc(d_up, du),
                                                                         T._rot(du, math.radians(upper_twist))))),
           '%08X' % names[fa]: tuple(round(x, 2) for x in euler_of(T._mm(T._arc(d_fo, df),
                                                                         T._rot(df, math.radians(twist)))))}
    out['%08X' % names[hd]] = out['%08X' % names[fa]]
    return out


# The white icing stripe at each wrist ("palm" to the user, 2026-11-17): area-weighted normal of the white-textured
# triangles on the forearm, in that forearm's bone space (mongo_source mesh, Mongo texture). In the stance it faces
# forward. The hand bone turns with the forearm, so this is the hand's facing too.
STRIPE = {9: (0.97, 0.22, 0.09), 12: (-0.98, 0.15, 0.1)}


def reach_palm(side, W, target, want, steps=72):
    """reach(hinge=True) with the pole chosen (around the shoulder-target line) so the wrist stripe faces as close to
    the world direction `want` as it can: the arm rolls about its length, the elbow stays a hinge."""
    c = _setup()
    SW = c['SW']
    ua, fa, hd, sign = SIDES[side]
    names = c['rig'][2]
    S = W[ua][1]
    u = _unit([t - s for t, s in zip(target, S)])
    a = [1.0, 0.0, 0.0] if abs(u[0]) < 0.9 else [0.0, 1.0, 0.0]
    p1 = _unit(T._cross(u, a))
    p2 = T._cross(u, p1)
    want = _unit(want)
    base = T._vm(STRIPE[fa], SW[fa][0])
    best = None
    for k in range(steps):
        ang = 2 * math.pi * k / steps
        pole = [math.cos(ang) * x + math.sin(ang) * y for x, y in zip(p1, p2)]
        o = reach(side, W, target, pole, hinge=True)
        n = T._vm(base, T._euler_rows(*o['%08X' % names[fa]]))
        score = sum(x * y for x, y in zip(n, want))
        if best is None or score > best[0]:
            best = (score, o)
    return best[1]


if __name__ == '__main__':
    a = [float(v) for v in sys.argv[1:5]]
    print(aim(*a))
