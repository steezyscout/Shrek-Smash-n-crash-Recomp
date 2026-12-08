"""Decoration for the custom track (docs/CUSTOM_TRACK_PLAN.md, lighting): houses just outside the striped walls
(level geometry: they cast baked shadows, devtools/trackbake.py) and breakable objects along the road (stock
Suburbs EntitySimpleDestructible blocks: street lights, planters, post boxes).

Houses use Suburbs' own textures (the level keeps Suburbs' texture dictionary): brick walls, tiled / shingle roofs,
windows and a door as panels 0.08 in front of the road-facing wall. A house: front face parallel to the track,
VERGE + GAP from the centre line, gable roof with the ridge along the track; the walls reach SKIRT below the verge
so the house does not float above nothing on raised parts of the lap. Sites are kept clear of every other part of
the road (and of the podium) and favour the sun side (+z, see trackbake.SUN), where a house's shadow falls across
the road. Game space throughout (the level model mirrors X when storing).
"""
import math
import random

GAP = 3.0                      # wall (at VERGE) -> house front
SKIRT = 30.0                   # house walls start this far below the verge
FLOOR = 7.0                    # storey height (window rows)
WALL_TEX = ('sub_building4_01', 'sub_building2_02', 'sub_building2_05')
ROOF_TEX = ('sub_roof_01', 'sub_roof_02')
WINDOW_TEX = ('sub_window03', 'sub_window06', 'sub_window01')
DOOR_TEX = 'sub_door02'
TILE = 8.0                     # wall / roof texture repeat (units)

# breakable objects: (stock model, every Nth site, offset from the centre line, stock scale)
PROPS = (('models|DestStreetLight.trm', 'DestStreetLight_DestStreetLight'),
         ('models|DestPlanter1.trm', None),
         ('models|DestPostBox.trm', None))


def _orient(q, n_out):
    """q ordered so -(b-a)x(c-a) points along n_out (trackbake.normal / the stock collision convention)."""
    a, b, c = q[0], q[1], q[2]
    u = [b[k] - a[k] for k in range(3)]
    v = [c[k] - a[k] for k in range(3)]
    cr = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    if -(cr[0] * n_out[0] + cr[1] * n_out[1] + cr[2] * n_out[2]) < 0:
        return (q[1], q[0], q[3], q[2]), True
    return q, False


def _min_dist(fr, x, z, skip):
    n = len(fr)
    best = 1e9
    for i in range(n):
        if i in skip:
            continue
        c = fr[i][0]
        best = min(best, math.hypot(c[0] - x, c[2] - z))
    return best


def sites(fr, road, verge, avoid=(), count=16, seed=11):
    """[(section index, side)] for houses: a site every ~len/count sections, side +1 (left) / -1 (right), the
    footprint clear of the rest of the road by verge + 6 and of `avoid` points by 45."""
    rnd = random.Random(seed)
    n = len(fr)
    out = []
    step = n // count
    for k in range(count):
        i = (k * step + step // 2) % n
        c, l, _ = fr[i]
        sides = sorted((1, -1), key=lambda s: -l[2] * s)      # the side towards +z (the sun) first
        if rnd.random() < 0.3:
            sides = sides[::-1]
        for s in sides:
            ok = True
            for along in (-14.0, 0.0, 14.0):
                for out_ in (verge + GAP, verge + GAP + 20.0):
                    f = (l[2], -l[0])
                    x = c[0] + l[0] * out_ * s + f[0] * along
                    z = c[2] + l[2] * out_ * s + f[1] * along
                    near = {(i + d) % n for d in range(-8, 9)}
                    if _min_dist(fr, x, z, near) < verge + 6.0:
                        ok = False
                    if any(math.hypot(x - a[0], z - a[2]) < 45.0 for a in avoid):
                        ok = False
            if ok:
                out.append((i, s))
                break
    return out


def house(fr, i, s, verge, rise, rnd):
    """Faces of one house: [(texture, quad points, quad uvs, outward normal, kind)] (kind 'wall' / 'roof' /
    'panel'), plus collision quads (the four walls, outward)."""
    W = rnd.uniform(20.0, 30.0)
    D = rnd.uniform(14.0, 20.0)
    floors = rnd.choice((2, 3, 3, 4))
    wt = rnd.choice(WALL_TEX)
    rh = rnd.uniform(5.0, 9.0)
    rt = rnd.choice(ROOF_TEX)
    wtex = rnd.choice(WINDOW_TEX)
    return house_shape(fr[i][0], fr[i][1], s, verge + GAP, fr[i][0][1] + rise, W, D, floors, rh, wt, rt, wtex)


def house_params(rnd):
    """A house's random choices, drawn as house() draws them: (W, D, floors, roof height, wall, roof, window
    texture index)."""
    W = rnd.uniform(20.0, 30.0)
    D = rnd.uniform(14.0, 20.0)
    floors = rnd.choice((2, 3, 3, 4))
    wt = rnd.randrange(len(WALL_TEX))
    rh = rnd.uniform(5.0, 9.0)
    rt = rnd.randrange(len(ROOF_TEX))
    wn = rnd.randrange(len(WINDOW_TEX))
    return W, D, floors, rh, wt, rt, wn


def house_at(x, gy, z, yaw, W, D, floors, rh, wall=0, roof=0, window=0):
    """A house placed as an object (SnC Track Editor "house"): its footprint's middle at (x, z), its front (door and
    windows) facing (sin yaw, cos yaw), its ground at gy. Same faces / collision as house()."""
    tx, tz = math.sin(yaw), math.cos(yaw)                   # towards the front
    c = (x + tx * D / 2, gy, z + tz * D / 2)                # (house_shape's "road" point, D / 2 in front)
    return house_shape(c, (-tx, 0.0, -tz), 1, 0.0, gy, W, D, int(floors), rh, WALL_TEX[wall % len(WALL_TEX)],
                       ROOF_TEX[roof % len(ROOF_TEX)], WINDOW_TEX[window % len(WINDOW_TEX)])


def house_shape(c, l, s, d0, gy, W, D, floors, rh, wt, rt, wtex):
    """house()'s faces and collision for a house whose front is d0 from point c along l * s, ground at gy."""
    f = (l[2], 0.0, -l[0])                                  # along the track
    out_ = (l[0] * s, 0.0, l[2] * s)                        # away from the road
    H = floors * FLOOR + 1.0                                # above the verge
    y0, y1 = gy - SKIRT, gy + H

    def P(along, off, y):
        return (c[0] + f[0] * along + out_[0] * off, y, c[2] + f[2] * along + out_[2] * off)
    fl, fr_, bl, br = P(-W / 2, d0, 0), P(W / 2, d0, 0), P(-W / 2, d0 + D, 0), P(W / 2, d0 + D, 0)

    def wall(a, b, n_out, length):
        q = ((a[0], y0, a[2]), (b[0], y0, b[2]), (b[0], y1, b[2]), (a[0], y1, a[2]))
        t = ((0, (y1 - y0) / TILE), (length / TILE, (y1 - y0) / TILE), (length / TILE, 0), (0, 0))
        q2, flipped = _orient(q, n_out)
        if flipped:
            t = (t[1], t[0], t[3], t[2])
        return q2, t
    toward = (-out_[0], 0.0, -out_[2])
    back = out_
    faces, col = [], []
    for a, b, n_out, ln in ((fl, fr_, toward, W), (br, bl, back, W), (bl, fl, (-f[0], 0, -f[2]), D),
                            (fr_, br, f, D)):
        q, t = wall(a, b, n_out, ln)
        faces.append((wt, q, t, n_out, 'wall'))
        col.append(q)
    # gable roof, ridge along the track
    ridge_a, ridge_b = P(-W / 2, d0 + D / 2, y1 + rh), P(W / 2, d0 + D / 2, y1 + rh)
    e = 1.2                                                  # eaves overhang
    flo, fro = P(-W / 2 - e, d0 - e, y1 - 0.6), P(W / 2 + e, d0 - e, y1 - 0.6)
    blo, bro = P(-W / 2 - e, d0 + D + e, y1 - 0.6), P(W / 2 + e, d0 + D + e, y1 - 0.6)
    ra = (ridge_a[0] - f[0] * e, ridge_a[1], ridge_a[2] - f[2] * e)
    rb = (ridge_b[0] + f[0] * e, ridge_b[1], ridge_b[2] + f[2] * e)
    slope = math.hypot(D / 2 + e, rh + 0.6)
    for q, n_out in (((flo, fro, rb, ra), (toward[0], 1.0, toward[2])), ((bro, blo, ra, rb), (back[0], 1.0, back[2]))):
        t = ((0, slope / TILE), ((W + 2 * e) / TILE, slope / TILE), ((W + 2 * e) / TILE, 0), (0, 0))
        q2, flipped = _orient(q, n_out)
        if flipped:
            t = (t[1], t[0], t[3], t[2])
        faces.append((rt, q2, t, n_out, 'roof'))
    for a, b, apex, n_out in ((P(-W / 2, d0, y1), P(-W / 2, d0 + D, y1), ridge_a, (-f[0], 0, -f[2])),
                              (P(W / 2, d0 + D, y1), P(W / 2, d0, y1), ridge_b, f)):
        q = (a, b, apex, apex)
        t = ((0, rh / TILE), (D / TILE, rh / TILE), (D / 2 / TILE, 0), (D / 2 / TILE, 0))
        q2, flipped = _orient(q, n_out)
        if flipped:
            t = (t[1], t[0], t[3], t[2])
        faces.append((wt, q2, t, n_out, 'wall'))
    # windows (and a door) on the road-facing wall, as panels 0.08 in front of it
    cols = max(2, int(W // 7))
    for r in range(floors):
        for k in range(cols):
            along = -W / 2 + (k + 0.5) * W / cols
            if r == 0 and k == cols // 2:
                tex, w, h, yb = DOOR_TEX, 4.0, 5.5, gy
            else:
                tex, w, h, yb = wtex, 3.0, 4.2, gy + r * FLOOR + 1.6
            q = (P(along - w / 2, d0 - 0.08, yb), P(along + w / 2, d0 - 0.08, yb),
                 P(along + w / 2, d0 - 0.08, yb + h), P(along - w / 2, d0 - 0.08, yb + h))
            t = ((0, 1), (1, 1), (1, 0), (0, 0))
            q2, flipped = _orient(q, toward)
            if flipped:
                t = (t[1], t[0], t[3], t[2])
            faces.append((tex, q2, t, toward, 'panel'))
    return faces, col


def houses(fr, road, verge, rise, avoid=(), seed=11):
    rnd = random.Random(seed)
    out = []
    for i, s in sites(fr, road, verge, avoid, seed=seed):
        out.append(house(fr, i, s, verge, rise, rnd))
    return out


def prop_spots(fr, road, verge, rise, every=10, avoid=(), seed=5):
    """[(model index into PROPS, x, y, z, yaw)] along both road edges: street lights every `every` sections,
    alternating sides, with a planter or post box between some of them."""
    rnd = random.Random(seed)
    n = len(fr)
    out = []
    for k, i in enumerate(range(0, n, every)):
        c, l, _ = fr[i]
        s = 1 if k % 2 else -1
        for kind, off in ((0, road + 3.0), (rnd.choice((1, 1, 2)), road + 6.5)):
            if kind and rnd.random() < 0.5:
                continue
            j = (i + (3 if kind else 0)) % n
            c, l, _ = fr[j]
            x, z = c[0] + l[0] * off * s, c[2] + l[2] * off * s
            if any(math.hypot(x - a[0], z - a[2]) < 30.0 for a in avoid):
                continue
            y = c[1] + (off - road) / (verge - road) * rise
            yaw = math.atan2(-l[0] * s, -l[2] * s)              # facing the road
            out.append((kind, x, y, z, yaw))
    return out
