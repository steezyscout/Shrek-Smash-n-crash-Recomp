"""The themed piece kit (plan 4.3): pieces modelled to look like the tracks' own scenery, from the stock textures of
that track (named "<level>:<texture>", copied from the player's game when the track is installed; nothing of the
game's is in this file).

A piece is built in its own space: x across (its middle at 0), z forward (the way up, 0 at its start), y up (the
ground at 0). Every face is a convex polygon wound counter-clockwise seen from its front. UVs are the game's (v down:
v = 0 at the top of the picture). Light is baked into vertex colours the way the stock scenery has it (the road
baker's sun and ambient, darker at the foot of walls and under ledges).

    python tools/piecekit.py blender <kind> <out.json> [width length height]
        the piece as JSON for devtools/blender_piece.py (Blender preview: positions in Blender's Z-up space)
    python tools/trackbuild.py piecemesh <style> <kind> <width> <length> <height> <out mesh.sncm>
        the piece for the editor's 3D view (write_sncm)
"""
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SUB = 'r04_suburbs:'

# texture regions measured on the stock Suburbs walls (s_r04_070 and friends: 8.4 units a repeat, v down)
STONE = SUB + 'sub_stonefence'           # 256 x 128: cream coping band at v 0.02-0.26, stone blocks below 0.30
PANEL = SUB + 'sub_stonefenc1'           # 256 x 128: coping band, then a framed stone panel (v 0.30-0.98)
PILLAR = SUB + 'sub_fencepillar'         # 128 x 128: dressed stone blocks with an edge line
PAVING = SUB + 'sub_paving1'             # 256 x 256: random flagstones
PLANTER = SUB + 'sub_planterbox2'        # 128 x 128: white planter, garland frieze at the top
IRON = SUB + 'sub_wroughtironfence'      # 128 x 128, alpha: railings with spikes
SHRUB = SUB + 'Sub_Shrub1'               # 128 x 128, alpha: a round bush
GRASS = SUB + 'sub_grass1'
COPE_V = (0.03, 0.26)                    # the coping band
BLOCK_V = (0.30, 1.0)                    # the stone blocks (a band 6 units high)
REPEAT = 8.4                             # stock wall texture: units a repeat
ALPHA = {IRON, SHRUB}

_DEV = os.path.join(HERE, '..', '..', 'shrek_collision_tools', 'devtools')
sys.path.insert(0, _DEV if os.path.isdir(_DEV) else os.path.join(HERE, '..', 'devtools'))   # (public layout)
import trackbake as _TB                  # (the road baker's sun and ambient, as the roads are lit)


def _sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _norm(v):
    ln = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / ln for c in v)


def newell(pts):
    n = [0.0, 0.0, 0.0]
    for i, p in enumerate(pts):
        q = pts[(i + 1) % len(pts)]
        n[0] += (p[1] - q[1]) * (p[2] + q[2])
        n[1] += (p[2] - q[2]) * (p[0] + q[0])
        n[2] += (p[0] - q[0]) * (p[1] + q[1])
    return _norm(n)


class Model:
    """parts: {texture: {'pos', 'uv', 'nrm', 'ao', 'tris'}}; walls / floors: collision polygons (lists of points)."""

    def __init__(self, name):
        self.name, self.parts, self.floors, self.walls = name, {}, [], []

    TWO_GAP = 0.03

    def poly(self, tex, pts, uvs, two=False, ao=None, coll=None):
        """A convex polygon (counter-clockwise seen from the front). ao: per point (1 lit .. 0 dark), default by height
        above the ground; coll: 'floor' / 'wall' (also a collision polygon)."""
        if len(pts) < 3:
            return
        p = self.parts.setdefault(tex, {'pos': [], 'uv': [], 'nrm': [], 'ao': [], 'tris': []})
        n = newell(pts)
        if ao is None:
            ao = [foot_ao(q, n) for q in pts]
        ln = math.sqrt(sum(c * c for c in n)) or 1.0
        for side in ((1,) if not two else (1, -1)):
            base = len(p['pos'])
            seq = list(range(len(pts))) if side > 0 else list(range(len(pts)))[::-1]
            # (two-sided: each side TWO_GAP out along its own facing - back to back at one spot they fought over the
            #  depth and flickered, user 2026-12-10: "2D geometry such as fences, bushes, flicker")
            off = tuple(c / ln * self.TWO_GAP * side for c in n) if two else (0.0, 0.0, 0.0)
            for k in seq:
                p['pos'].append((pts[k][0] + off[0], pts[k][1] + off[1], pts[k][2] + off[2]))
                p['uv'].append(tuple(uvs[k]))
                p['nrm'].append(tuple(c * side for c in n))
                p['ao'].append(ao[k])
            for k in range(1, len(pts) - 1):
                p['tris'].append((base, base + k, base + k + 1))
        if coll == 'floor':
            self.floors.append([tuple(q) for q in pts])
        elif coll == 'wall':
            self.walls.append([tuple(q) for q in pts])

    def ntris(self):
        return sum(len(p['tris']) for p in self.parts.values())


def foot_ao(p, n):
    """Stock look: walls darken towards their foot (to ~0.55 at the ground), overhang undersides are dark."""
    if n[1] < -0.5:
        return 0.45
    if n[1] > 0.7:
        return 1.0
    return 0.55 + 0.45 * min(1.0, max(0.0, p[1]) / 3.0)


# ---------------------------------------------------------------- shapes (UVs in world units along the face)
def wall_face(m, tex, a, b, ya0, ya1, yb0, yb1, vband, vh, urep=REPEAT, u0=0.0, coll=None, ao=None):
    """A vertical face from foot line a -> b (x, z), heights ya0..ya1 at a and yb0..yb1 at b, facing (-dz, dx) for
    a -> b = (dx, dz) (a face at x = 1 facing +x runs a -> b towards -z). v: vband[0] at the top edge,
    going down vh units per band (the band repeated when taller: rows); u along a -> b, urep units a repeat."""
    ln = math.hypot(b[0] - a[0], b[1] - a[1])
    h = max(ya1 - ya0, yb1 - yb0)
    rows = max(1, int(math.ceil(h / vh - 1e-6)))
    for r in range(rows):
        f0, f1 = r / rows, (r + 1) / rows                   # (rows split the height evenly)
        ta0, ta1 = ya1 - (ya1 - ya0) * f0, ya1 - (ya1 - ya0) * f1
        tb0, tb1 = yb1 - (yb1 - yb0) * f0, yb1 - (yb1 - yb0) * f1
        va = (vband[0], vband[0] + (vband[1] - vband[0]) * min(1.0, (ta0 - ta1) / vh))
        vb = (vband[0], vband[0] + (vband[1] - vband[0]) * min(1.0, (tb0 - tb1) / vh))
        pa_top, pa_bot = (a[0], ta0, a[1]), (a[0], ta1, a[1])
        pb_top, pb_bot = (b[0], tb0, b[1]), (b[0], tb1, b[1])
        ua, ub = u0, u0 + ln / urep
        pts = [pa_bot, pb_bot, pb_top, pa_top]
        uvs = [(ua, va[1]), (ub, vb[1]), (ub, vb[0]), (ua, va[0])]
        if ta0 - ta1 < 1e-4:                                 # (a triangle where the face starts)
            pts, uvs = pts[1:], uvs[1:]
        elif tb0 - tb1 < 1e-4:
            pts, uvs = [pa_bot, pb_bot, pa_top], [uvs[0], uvs[1], uvs[3]]
        m.poly(tex, pts, uvs, coll=coll, ao=ao)


def box(m, x0, x1, y0, y1, z0, z1, sides, top=None, bottom=False, coll=None):
    """An axis box. sides: (tex, vband, vh, urep) for the 4 sides; top: (tex, (u0, v0, u1, v1)) or None. coll: the
    sides' collision ('wall')."""
    tex, vband, vh, urep = sides
    for a, b in (((x0, z0), (x0, z1)), ((x1, z0), (x0, z0)), ((x1, z1), (x1, z0)), ((x0, z1), (x1, z1))):
        wall_face(m, tex, a, b, y0, y1, y0, y1, vband, vh, urep, coll=coll)
    if top:
        t, (u0, v0, u1, v1) = top
        m.poly(t, [(x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0)], [(u0, v1), (u0, v0), (u1, v0), (u1, v1)],
               ao=[1.0] * 4)
    if bottom:
        m.poly(tex, [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], [(0, 0), (1, 0), (1, 1), (0, 1)], ao=[0.45] * 4)


def pillar(m, cx, cz, half, h, cap=True, finial='ball'):
    """A stone gate pillar (stock s_r04_070: 2.8 square, dressed stone shaft, stepped cap from the coping band)."""
    box(m, cx - half, cx + half, -0.3, h, cz - half, cz + half, (PILLAR, (0.0, 1.0), 8.4, half * 8 / 0.25 / 4), coll='wall')
    b = half + 0.25                                          # base moulding (the coping band), its top bevelled in
    box(m, cx - b, cx + b, -0.3, min(0.9, h * 0.3), cz - b, cz + b, (STONE, COPE_V, 1.2, REPEAT))
    yb = min(0.9, h * 0.3)
    cs = [(cx - b, cz - b), (cx + b, cz - b), (cx + b, cz + b), (cx - b, cz + b)]
    ci = [(cx - half, cz - half), (cx + half, cz - half), (cx + half, cz + half), (cx - half, cz + half)]
    for k in range(4):
        k2 = (k + 1) % 4
        m.poly(STONE, [(cs[k][0], yb, cs[k][1]), (ci[k][0], yb + 0.2, ci[k][1]), (ci[k2][0], yb + 0.2, ci[k2][1]), (cs[k2][0], yb, cs[k2][1])],
               [(0, 0.26), (0, 0.2), (0.4, 0.2), (0.4, 0.26)])
    if not cap:
        return
    c1, c2 = half + 0.4, half + 0.15
    box(m, cx - c1, cx + c1, h, h + 0.6, cz - c1, cz + c1, (STONE, COPE_V, 0.6, REPEAT), bottom=True)
    box(m, cx - c2, cx + c2, h + 0.6, h + 0.95, cz - c2, cz + c2, (STONE, COPE_V, 0.35, REPEAT),
        top=(PILLAR, (0.0, 0.0, 0.5, 0.5)))
    y = h + 0.95
    if finial == 'ball':                                     # a neck, a ball and a little point (8 sides)
        r_neck, r_ball = half * 0.28, half * 0.5
        ring = lambda r, yy: [(cx + r * math.cos(2 * math.pi * k / 8), yy, cz + r * math.sin(2 * math.pi * k / 8)) for k in range(8)]
        profile = [(r_neck * 1.9, y), (r_neck * 1.9, y + 0.12), (r_neck, y + 0.3), (r_neck * 0.9, y + 0.42)]
        for k in range(6):                                   # the ball's rings, bottom to top
            t = math.pi * (k + 1) / 7
            profile.append((r_ball * math.sin(t), y + 0.42 + r_ball * (1 - math.cos(t))))
        profile.append((0.0, y + 0.42 + 2 * r_ball + 0.03))
        for (r0, y0), (r1, y1) in zip(profile, profile[1:]):
            A, B = ring(r0, y0), ring(r1, y1)
            for k in range(8):
                k2 = (k + 1) % 8
                u0, u1 = k / 8 * 2, (k + 1) / 8 * 2
                v0, v1 = 0.2 + (y0 - y) / 4, 0.2 + (y1 - y) / 4
                if r1 < 1e-6:
                    m.poly(PILLAR, [A[k], B[k], A[k2]], [(u0, v0), (u0, v1), (u1, v0)], ao=[1.0] * 3)
                else:
                    m.poly(PILLAR, [A[k], A[k2], B[k2], B[k]][::-1], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)][::-1],
                           ao=[0.8, 0.8, 1.0, 1.0])
    elif finial == 'point':                                  # a low pyramid
        top = (cx, y + 0.7, cz)
        cs = [(cx - c2, y, cz - c2), (cx + c2, y, cz - c2), (cx + c2, y, cz + c2), (cx - c2, y, cz + c2)]
        for k in range(4):
            m.poly(STONE, [cs[k], top, cs[(k + 1) % 4]], [(0, 0.26), (0.25, 0.03), (0.5, 0.26)], ao=[1.0] * 3)


def shrub(m, cx, cy, cz, r, h):
    """A bush the stock way: two crossed quads with the alpha texture, both faces."""
    for ang in (0.35, 0.35 + math.pi / 2):
        dx, dz = math.cos(ang) * r, math.sin(ang) * r
        m.poly(SHRUB, [(cx - dx, cy, cz - dz), (cx + dx, cy, cz + dz), (cx + dx, cy + h, cz + dz), (cx - dx, cy + h, cz - dz)],
               [(0, 1), (1, 1), (1, 0), (0, 0)], two=True, ao=[0.7, 0.7, 1.0, 1.0])


def planter(m, cx, cz, half, h):
    """A white garden planter (the stock garland planter texture) with a bush in it."""
    box(m, cx - half, cx + half, 0.0, h, cz - half, cz + half, (PLANTER, (0.05, 0.98), h, half * 2), coll='wall')
    rim = half - 0.25
    m.poly(GRASS, [(cx - rim, h - 0.15, cz - rim), (cx - rim, h - 0.15, cz + rim), (cx + rim, h - 0.15, cz + rim),
                   (cx + rim, h - 0.15, cz - rim)], [(0, 0), (0, 0.5), (0.5, 0.5), (0.5, 0)], ao=[0.7] * 4)
    shrub(m, cx, h - 0.3, cz, half * 1.25, half * 2.6)


# ---------------------------------------------------------------- the pieces
def suburbs_ramp(W=16.0, L=24.0, H=5.0, hide=()):
    """A Suburbs garden ramp: a paved deck between stone garden walls rising to a drop, gate pillars with ball finials
    at the lip, wrought-iron railings along the upper part, low posts and garland planters at the foot. hide: parts
    left off ('rail', 'posts', 'props': piecesets.PARTS)."""
    m = Model('suburbs_ramp')
    hide = set(hide or ())
    hw = W / 2
    cw, ch, ov = 1.0, 0.55, 0.25                             # coping: width on the deck, height, overhang outside
    yd = lambda z: H * z / L                                 # the deck's height
    nz = max(4, int(math.ceil(L / 3.0)))                     # rows along (ground following, smooth light)
    Z = [L * i / nz for i in range(nz + 1)]
    # deck: paving between the copings (a floor)
    nx = max(1, int(math.ceil((W - 2 * cw) / 6.0)))
    X = [-hw + cw + (W - 2 * cw) * j / nx for j in range(nx + 1)]
    for i in range(nz):
        for j in range(nx):
            q = [(X[j], yd(Z[i]), Z[i]), (X[j], yd(Z[i + 1]), Z[i + 1]), (X[j + 1], yd(Z[i + 1]), Z[i + 1]), (X[j + 1], yd(Z[i]), Z[i])]
            m.poly(PAVING, q, [(p[0] / 12, -p[2] / 12) for p in q], ao=[1.0] * 4, coll='floor')
    zw = L * min(1.0, (ch + 0.8) / H)                        # the side wall starts where the deck is over plinth + coping
    for s in (-1, 1):                                        # s: the side (x sign)
        xi, xo = s * (hw - cw), s * (hw + ov)                # coping inner edge (on the deck), outer edge
        xw = s * hw                                          # the wall's face
        for i in range(nz):
            z0, z1 = Z[i], Z[i + 1]
            y0, y1 = yd(z0), yd(z1)
            # coping top (a floor, flush with the deck)
            q = [(xi, y0, z0), (xi, y1, z1), (xo, y1, z1), (xo, y0, z0)]
            uv = [(z0 / REPEAT, COPE_V[1]), (z1 / REPEAT, COPE_V[1]), (z1 / REPEAT, COPE_V[0]), (z0 / REPEAT, COPE_V[0])]
            m.poly(STONE, q if s > 0 else q[::-1], uv if s > 0 else uv[::-1], ao=[1.0] * 4, coll='floor')
            # coping face (outside): from the deck down ch (to the ground near the start)
            a, b = ((xo, z1), (xo, z0)) if s > 0 else ((xo, z0), (xo, z1))
            ya, yb = (y1, y0) if s > 0 else (y0, y1)
            wall_face(m, STONE, a, b, max(0.0, ya - ch), ya, max(0.0, yb - ch), yb, COPE_V, ch,
                      u0=-a[1] / REPEAT if s > 0 else a[1] / REPEAT, coll='wall' if max(ya, yb) > 0.5 else None)
            # coping underside
            if y1 - ch > 0.0:
                lo0, lo1 = max(0.0, y0 - ch), y1 - ch
                q = [(xw, lo0, z0), (xo, lo0, z0), (xo, lo1, z1), (xw, lo1, z1)]
                m.poly(STONE, q if s > 0 else q[::-1], [(0, 0.27), (0.03, 0.27), (0.03, 0.29), (0, 0.29)] if s > 0 else
                       [(0, 0.29), (0.03, 0.29), (0.03, 0.27), (0, 0.27)], ao=[0.45] * 4)
            # the wall below the coping, on the plinth (from zw on)
            if z1 > zw:
                za = max(z0, zw)
                ta, tb = max(0.8, yd(za) - ch), max(0.8, y1 - ch)
                a, b = ((xw, z1), (xw, za)) if s > 0 else ((xw, za), (xw, z1))
                ha, hb = (tb, ta) if s > 0 else (ta, tb)
                wall_face(m, STONE, a, b, 0.8, ha, 0.8, hb, BLOCK_V, 6.0, u0=-(a[1] / REPEAT) if s > 0 else a[1] / REPEAT, coll='wall')
        # plinth along the wall's foot: from zw to the lip (the front wraps round below)
        px = s * (hw + 0.3)
        box_x0, box_x1 = (hw - 0.2, hw + 0.3) if s > 0 else (-hw - 0.3, -hw + 0.2)
        box(m, box_x0, box_x1, -0.2, 0.8, zw, L + 0.3, (STONE, COPE_V, 1.0, REPEAT),
            top=(STONE, (0.0, COPE_V[0], (L - zw) / REPEAT, COPE_V[0] + 0.08)))
        # gate pillar at the lip (beside the wall), low post at the foot
        if 'posts' not in hide:
            pillar(m, s * (hw + 1.6), L - 1.6, 1.5, H + 2.2, finial='ball')
            pillar(m, s * (hw + 1.1), 1.2, 1.0, 2.2, finial='point')
        # garland planter with a bush behind the foot post
        if 'props' not in hide:
            planter(m, s * (hw + 1.6), 4.4, 1.4, 1.9)
        # wrought-iron railing on the coping, from where the deck is 1.2 up to the gate pillar (both faces; a wall)
        zr0, zr1 = L * 1.2 / H, L - 3.1
        if zr1 > zr0 + 1 and 'rail' not in hide:
            n = max(1, int(math.ceil((zr1 - zr0) / 4.0)))
            xr = s * (hw - 0.45)
            for k in range(n):
                za, zb = zr0 + (zr1 - zr0) * k / n, zr0 + (zr1 - zr0) * (k + 1) / n
                q = [(xr, yd(za), za), (xr, yd(zb), zb), (xr, yd(zb) + 2.3, zb), (xr, yd(za) + 2.3, za)]
                uv = [(za / 4.6, 1.0), (zb / 4.6, 1.0), (zb / 4.6, 0.0), (za / 4.6, 0.0)]
                ao = [0.85, 0.85, 1.0, 1.0]
                if s < 0:                                    # (its front, the collision side, towards the deck)
                    q, uv, ao = q[::-1], uv[::-1], ao[::-1]
                m.poly(IRON, q, uv, two=True, ao=ao, coll='wall')
    # the drop: coping across the lip (overhanging forward), the framed panel wall below it, plinth in front
    m.poly(STONE, [(-hw - ov, H, L), (-hw - ov, H, L + ov), (hw + ov, H, L + ov), (hw + ov, H, L)],
           [(0, COPE_V[1]), (0, COPE_V[0]), (W / REPEAT, COPE_V[0]), (W / REPEAT, COPE_V[1])], ao=[1.0] * 4, coll='floor')
    wall_face(m, STONE, (-hw - ov, L + ov), (hw + ov, L + ov), H - ch, H, H - ch, H, COPE_V, ch, coll='wall')
    m.poly(STONE, [(-hw - ov, H - ch, L + ov), (-hw - ov, H - ch, L), (hw + ov, H - ch, L), (hw + ov, H - ch, L + ov)],
           [(0, 0.27), (0, 0.29), (1, 0.29), (1, 0.27)], ao=[0.45] * 4)
    npan = max(1, int(round(W / 8.0)))
    wall_face(m, PANEL, (-hw, L), (hw, L), 0.8, H - ch, 0.8, H - ch, BLOCK_V, max(1.0, H - ch - 0.8), urep=W / npan, coll='wall')
    box(m, -hw - 0.3, hw + 0.3, -0.2, 0.8, L, L + 0.3, (STONE, COPE_V, 1.0, REPEAT))
    return m


KINDS = {'ramp': suburbs_ramp}
STYLES = {'suburbs': {'ramp': suburbs_ramp}}           # a piece's "style" -> the kinds it has (others: plain)
STYLE_NAMES = {'plain': 'Plain', 'suburbs': 'Suburbs'}


def _register_sets():
    """Every track's themed pieces (piecesets.py): its kicker, ramp, table-top and bump (Suburbs' ramp stays the one
    above)."""
    import piecesets as PS
    for key, kinds in PS.STYLES.items():
        have = STYLES.setdefault(key, {})
        for k, make in kinds.items():
            have.setdefault(k, make)
    for key, kinds in PS.STYLES.items():
        for k in kinds:
            KINDS['%s:%s' % (key, k)] = STYLES[key][k]
    STYLE_NAMES.update({k: v for k, v in PS.NAMES.items() if k not in STYLE_NAMES})
    ALPHA.update(PS.ALPHA)


def placed(m, x, z, yaw, L, ground, lift=0.03):
    """The piece in the track: its middle at (x, z), forward (sin yaw, cos yaw) (yaw in degrees), right (cos, -sin)
    (as trackroads.piece_quads); every vertex lifted onto ground(x, z) + lift. A rotation: windings and fronts
    kept, normals turned. Returns a Model (walls as (polygon, normal))."""
    a = math.radians(yaw)
    fx, fz = math.sin(a), math.cos(a)
    rx, rz = fz, -fx
    seen = {}

    def P(p):
        wx, wz = x + rx * p[0] + fx * (p[2] - L / 2), z + rz * p[0] + fz * (p[2] - L / 2)
        k = (round(wx, 3), round(wz, 3))
        if k not in seen:
            seen[k] = ground(wx, wz)
        return (wx, p[1] + seen[k] + lift, wz)

    def N(n):
        return (rx * n[0] + fx * n[2], n[1], rz * n[0] + fz * n[2])
    w = Model(m.name)
    for tex, p in m.parts.items():
        w.parts[tex] = {'pos': [P(q) for q in p['pos']], 'uv': list(p['uv']), 'nrm': [N(n) for n in p['nrm']],
                        'ao': list(p['ao']), 'tris': list(p['tris'])}
    w.floors = [[P(q) for q in f] for f in m.floors]
    w.walls = [([P(q) for q in f], N(newell(f))) for f in m.walls]
    return w


def game_models(worlds, max_tris):
    """testtrack.MODELS entries for placed pieces: (positions, colours, uvs, [triangles per texture], [texture names])
    (the stock names, no level), several pieces to an atomic while under max_tris."""
    out, cur, n = [], None, 0

    def flush():
        if cur and cur['tris']:
            names = sorted(cur['tris'])
            out.append((cur['pos'], cur['col'], cur['uv'], [cur['tris'][t] for t in names], [t.split(':', 1)[1] for t in names]))
    for w in worlds:
        if cur is None or (n and n + w.ntris() > max_tris):
            flush()
            cur, n = {'pos': [], 'col': [], 'uv': [], 'tris': {}}, 0
        cols = bake(w)
        for tex, p in w.parts.items():
            o = len(cur['pos'])
            cur['pos'] += p['pos']
            cur['col'] += cols[tex]
            cur['uv'] += p['uv']
            cur['tris'].setdefault(tex, []).extend((a + o, b + o, c + o) for a, b, c in p['tris'])
        n += w.ntris()
    flush()
    return out


# ---------------------------------------------------------------- light and output
def bake(m, sun=None):
    """Vertex colours (RGBA 0-255) per part: the road baker's ambient + sun by the normal, times the ao."""
    sun = sun or _TB.SUN
    tint = getattr(m, 'tint', None) or (255, 255, 255)   # (a shape's "color": trackshape.py)
    out = {}
    for tex, p in m.parts.items():
        cols = []
        for n, ao in zip(p['nrm'], p['ao']):
            ndl = max(0.0, sum(n[k] * sun[k] for k in range(3)))
            c = [(_TB.AMBIENT[k] + _TB.SUN_COLOUR[k] * ndl) * ao * tint[k] / 255 for k in range(3)]
            cols.append(tuple(int(max(0, min(255, v))) for v in c) + (255,))
        out[tex] = cols
    return out


def tex_png(ref, cache):
    """A stock texture's PNG in the editor's asset cache (<cache>/tex/<level>/<name>.png), else None."""
    lv, nm = ref.split(':', 1)
    p = os.path.join(cache, 'tex', lv, nm + '.png')
    return p if os.path.exists(p) else None


def blender_json(m, out, cache):
    """The model for devtools/blender_piece.py: Blender space (x, -z, y), v flipped, colours 0-1, the texture files."""
    cols = bake(m)
    parts = []
    for tex, p in m.parts.items():
        parts.append({'name': tex.split(':')[1], 'texture': tex_png(tex, cache), 'alpha': tex in ALPHA,
                      'pos': [(q[0], -q[2], q[1]) for q in p['pos']], 'uv': [(t[0], 1.0 - t[1]) for t in p['uv']],
                      'col': [tuple(c / 255 for c in cc) for cc in cols[tex]], 'tris': p['tris']})
    json.dump({'name': m.name, 'parts': parts, 'tris': m.ntris(), 'floors': len(m.floors), 'walls': len(m.walls)},
              open(out, 'w'))


def write_sncm(m, path):
    """The piece for the editor's 3D view (.sncm, see assetcache.py write_sncm): in its own space (the editor puts each
    vertex on the ground as placed() does), lit as at yaw 0; textures "tex/<level>/<name>.png" (the asset cache's)."""
    import struct
    cols = bake(m)
    verts, idx, mats = bytearray(), [], []
    nv = 0
    for tex in sorted(m.parts):
        p = m.parts[tex]
        for q, t, c in zip(p['pos'], p['uv'], cols[tex]):
            verts += struct.pack('<5f4B', q[0], q[1], q[2], t[0], t[1], *c)
        first = len(idx)
        idx += [i + nv for tri in p['tris'] for i in tri]
        nv += len(p['pos'])
        lv, nm = tex.split(':', 1)
        mats.append((first, len(idx) - first, ('tex/%s/%s.png' % (lv, nm)).encode('latin1')))
    out = struct.pack('<4s4I', b'SNCM', 1, nv, len(idx), len(mats)) + bytes(verts) + struct.pack('<%dI' % len(idx), *idx)
    out += b''.join(struct.pack('<2I96s', f, c, t) for f, c, t in mats)
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    open(path + '.part', 'wb').write(out)
    os.replace(path + '.part', path)
    open(os.path.join(os.path.dirname(os.path.abspath(path)), 'info.txt'), 'w').write('%d\n' % m.ntris())


def main(a):
    if len(a) >= 3 and a[0] == 'blender':
        size = [float(v) for v in a[3:6]]
        m = KINDS[a[1]](*size)
        cache = os.environ.get('SNC_ASSET_CACHE', os.path.join(HERE, '..', 'trial', 'editor', 'cache_z3'))
        blender_json(m, a[2], cache)
        print('%s: %d triangles, %d textures, collision %d floors %d walls' % (m.name, m.ntris(), len(m.parts), len(m.floors), len(m.walls)))
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    import piecekit as _me                                   # (the module: piecesets imports it by name)
    sys.exit(_me.main(sys.argv[1:]))
else:
    _register_sets()
