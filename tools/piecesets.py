"""Themed piece sets (user 2026-12-05 "Make a bunch of different pieces for each track's theme"; earlier: themed pieces
"must look like real models that came with the game, not simple shapes"): every track's own kicker, ramp, table-top
and bump, built from that track's stock textures ("<level>:<name>", copied from the player's game by the exporter's
tex_add recipe; nothing of the game's is in this file).

piecekit's conventions: x across (its middle at 0), y up (the ground at 0), z forward from 0 to L; every face a convex
polygon wound counter-clockwise seen from its front; v down. A piece is:
  - a deck on trackroads.piece_profile (exactly the plain piece's top): floors;
  - a coping along both edges (its top a floor, flush with the deck; its outer face a wall) and a skirt down to the
    ground under it (a wall), and at a kicker's or ramp's lip a coping across and a drop face below (walls);
  - a railing on the high parts where the theme has one (a wall, its front towards the deck);
  - posts at the lip (kicker, ramp), at the top's corners (table-top) or beside the middle (bump), small posts at the
    foot (walls);
  - the theme's dressing outside the coping (plants: no collision; solid things: walls).
A theme can change any of that for one kind ("by_kind": the Dragon's Lair bump is a heap of gold). Props are placed
by a random generator seeded with the piece's theme, kind and size, so a piece always looks the same.

A bridge (user 2026-12-05 "I'd like themed bridges, shacks and houses too") is that deck on the bridge profile, open
under its middle (0.3-0.7 of its length, when there is room under it): an arch with its ring and soffit between the
abutments (stone themes) or the deck's slab on beams and piles (wood and metal ones); posts beside both ends of the
open span; nothing of the dressing beside the open span (a road may pass under it). A shack or a house is a building
(building()): walls (a plinth, floors with a band between them, corner posts), a gable roof (or a flat one behind a
parapet), a door on its front (+z, the way the piece faces), windows, a chimney, a porch (a canopy, an awning, steps
or a sign) and the theme's dressing round it; walls collide, the roof is a floor.

Parts (user 2026-12-05: "an alternative option to not include all parts on those models"): build(..., hide) leaves
out any of PARTS that the kind has (KIND_PARTS): railings, posts, the dressing, a building's chimney or porch.

    python tools/piecesets.py sheet <out dir> [theme ...]   every theme's pieces as Blender JSON (tools/blender_piece.py)
"""
import math
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import piecekit as PK

FULL = (0.0, 1.0)
FULLR = (0.0, 0.0, 1.0, 1.0)
KINDS = ('kicker', 'ramp', 'tabletop', 'bump', 'bridge', 'shack', 'house')
BUILDINGS = ('shack', 'house')
PARTS = {'rail': 'Railings', 'posts': 'Posts and pillars', 'props': 'Decorations', 'chimney': 'Chimney', 'porch': 'Porch'}
KIND_PARTS = {'kicker': ('rail', 'posts', 'props'), 'ramp': ('rail', 'posts', 'props'), 'tabletop': ('rail', 'posts', 'props'),
              'bump': ('posts', 'props'), 'bridge': ('rail', 'posts', 'props'), 'shack': ('chimney', 'porch', 'props'),
              'house': ('chimney', 'porch', 'props')}
OPEN_SPAN = (0.3, 0.7)                  # a bridge: open under this part of its length
OPEN_MIN = 2.5                          # ... when its underside is this high there (else solid, as the plain one)


def _lv(level):
    return lambda n: level + ':' + n


SW, FO, HW, SU, DT = (_lv('r01_swamp'), _lv('r02_forest'), _lv('r03_hauntedwoods'), _lv('r04_suburbs'),
                      _lv('r05_downtown'))
FC, MP, DC, DL, FA = (_lv('r06_fionascastle'), _lv('r07_mountainpass'), _lv('r08_dragonscastle'),
                      _lv('r09_dragonslair'), _lv('r10_farmland'))
FE, FI = _lv('r11_fgmsfactoryexterior'), _lv('r12_fgmsfactoryinterior')


# ---------------------------------------------------------------- geometry helpers
def _v(a, b):
    return (b[0] - a[0], b[1] - a[1], b[2] - a[2])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _unit(a):
    ln = math.sqrt(_dot(a, a)) or 1.0
    return (a[0] / ln, a[1] / ln, a[2] / ln)


def _mid(pts):
    n = float(len(pts))
    return (sum(p[0] for p in pts) / n, sum(p[1] for p in pts) / n, sum(p[2] for p in pts) / n)


def _outward(pts, uvs, inside, ao=None):
    """pts / uvs (/ ao) wound so the face looks away from the point inside."""
    if _dot(PK.newell(pts), _v(inside, _mid(pts))) < 0:
        return pts[::-1], uvs[::-1], (ao[::-1] if ao else ao)
    return pts, uvs, ao


def _clip(poly, axis, lo, hi):
    """poly [(a, b, ...)] cut to lo <= p[axis] <= hi (every coordinate interpolated)."""
    for bound, inside in ((lo, lambda v: v >= lo - 1e-9), (hi, lambda v: v <= hi + 1e-9)):
        out = []
        for i in range(len(poly)):
            p, q = poly[i], poly[(i + 1) % len(poly)]
            pin, qin = inside(p[axis]), inside(q[axis])
            if pin:
                out.append(p)
            if pin != qin:
                t = (bound - p[axis]) / (q[axis] - p[axis])
                out.append(tuple(p[k] + (q[k] - p[k]) * t for k in range(len(p))))
        poly = out
        if len(poly) < 3:
            return []
    return poly


def _dedupe(poly):
    out = []
    for p in poly:
        if not out or abs(p[0] - out[-1][0]) + abs(p[1] - out[-1][1]) > 1e-6:
            out.append(p)
    if len(out) > 1 and abs(out[0][0] - out[-1][0]) + abs(out[0][1] - out[-1][1]) <= 1e-6:
        out.pop()
    return out if len(out) >= 3 else []


def vface(m, tex, a, b, ya0, ya1, yb0, yb1, vh, urep, ub=FULL, vb=FULL, uoff=0.0, ybase=0.0, top=False,
          stagger=0.0, coll=None, ao=None):
    """A vertical face on the foot line a -> b ((x, z); it faces (-dz, dx), as piecekit.wall_face), from ya0..ya1 at a
    to yb0..yb1 at b. The texture's region ub x vb repeats every urep along (from uoff + 0 at a) and every vh up: in
    rows ybase + k * vh (top=True: one row hanging from the face's top edge, the region's top there, vh for all of it).
    A part of a texture (not FULL) is cut where it repeats (no wrap); stagger: every other row moved along by that much
    of a repeat (bricks, bales). coll='wall': the whole face is a collision wall."""
    ln = math.hypot(b[0] - a[0], b[1] - a[1])
    if ln < 1e-6 or max(ya1 - ya0, yb1 - yb0) < 1e-5:
        return
    ux, uz = (b[0] - a[0]) / ln, (b[1] - a[1]) / ln
    poly = _dedupe([(0.0, ya0), (ln, yb0), (ln, yb1), (0.0, ya1)])
    if not poly:
        return
    P = lambda t, y: (a[0] + ux * t, y, a[1] + uz * t)
    if coll == 'wall':
        m.walls.append([P(t, y) for t, y in poly])
    if top:
        rows = [(0, poly)]
    else:
        ys = [p[1] for p in poly]
        j0 = int(math.floor((min(ys) - ybase) / vh + 1e-6))
        j1 = int(math.ceil((max(ys) - ybase) / vh - 1e-6))
        if vb == FULL and not stagger:
            rows = [(j0, poly)]
        else:
            rows = [(j, _clip(poly, 1, ybase + j * vh, ybase + (j + 1) * vh)) for j in range(j0, max(j0 + 1, j1))]
    for j, rp in rows:
        if len(rp) < 3:
            continue
        sh = uoff + (stagger * urep if stagger and j % 2 else 0.0)
        rpu = [(t + sh, y) for t, y in rp]
        us = [p[0] for p in rpu]
        i0 = int(math.floor(min(us) / urep + 1e-6))
        i1 = int(math.ceil(max(us) / urep - 1e-6))
        cols = [(i0, rpu)] if ub == FULL else [(i, _clip(rpu, 0, i * urep, (i + 1) * urep)) for i in range(i0, max(i0 + 1, i1))]
        for i, cp in cols:
            cp = _dedupe(cp)
            if not cp:
                continue
            pts, uvs = [], []
            for U, y in cp:
                t = U - sh
                fu = U / urep - i
                if top:
                    yt = ya1 + (yb1 - ya1) * t / ln
                    fv = (yt - y) / vh
                else:
                    fv = (ybase + (j + 1) * vh - y) / vh
                pts.append(P(t, y))
                uvs.append((ub[0] + (ub[1] - ub[0]) * fu, vb[0] + (vb[1] - vb[0]) * fv))
            m.poly(tex, pts, uvs, ao=None if ao is None else [ao] * len(pts))


def quad_uv(r):
    """uvs of a region (u0, v0, u1, v1) on [bottom left, bottom right, top right, top left]."""
    u0, v0, u1, v1 = r
    return [(u0, v1), (u1, v1), (u1, v0), (u0, v0)]


def card(m, tex, c, w, h, ang, r=FULLR, two=True, ao=(0.72, 1.0), lean=0.0):
    """A standing picture (a plant, a flag, a lamp): w wide, h high, its foot's middle at c (x, y, z), turned ang
    radians about y (0: across x), its top leaning lean units towards +z of its own."""
    cx, cy, cz = c
    dx, dz = math.cos(ang) * w / 2, math.sin(ang) * w / 2
    lx, lz = -math.sin(ang) * lean, math.cos(ang) * lean
    pts = [(cx - dx, cy, cz - dz), (cx + dx, cy, cz + dz), (cx + dx + lx, cy + h, cz + dz + lz), (cx - dx + lx, cy + h, cz - dz + lz)]
    m.poly(tex, pts, quad_uv(r), two=two, ao=[ao[0], ao[0], ao[1], ao[1]])


def plant(m, tex, c, w, h, r=FULLR, ang=0.35, n=2):
    """Crossed pictures, the stock way of a bush or a fern."""
    for k in range(n):
        card(m, tex, c, w, h, ang + math.pi * k / n, r)


def strip(m, tex, a, b, ya, yb, h, r, urep, two=True, ao=(0.8, 1.0)):
    """A picture hanging from the line a (x, z) at ya -> b at yb, h down (icing, icicles, moss, bunting): the region r's
    top along the line, repeating every urep."""
    ln = math.hypot(b[0] - a[0], b[1] - a[1])
    n = max(1, int(round(ln / urep)))
    for k in range(n):
        f0, f1 = k / n, (k + 1) / n
        p0 = (a[0] + (b[0] - a[0]) * f0, a[1] + (b[1] - a[1]) * f0)
        p1 = (a[0] + (b[0] - a[0]) * f1, a[1] + (b[1] - a[1]) * f1)
        y0, y1 = ya + (yb - ya) * f0, ya + (yb - ya) * f1
        pts = [(p0[0], y0 - h, p0[1]), (p1[0], y1 - h, p1[1]), (p1[0], y1, p1[1]), (p0[0], y0, p0[1])]
        m.poly(tex, pts, quad_uv(r), two=two, ao=[ao[0], ao[0], ao[1], ao[1]])


def cyl(m, tex, cx, cz, r, y0, y1, n=8, ub=FULL, vb=FULL, around=1, vrep=None, r1=None, cap=None, coll=None, ao=None):
    """An upright cylinder (radius r at y0, r1 at y1): the region ub round it `around` times, vb up it once (vrep: the
    full texture every vrep units up). cap: (tex, region) on its top (a disc); coll='wall': its sides."""
    r1 = r if r1 is None else r1
    ring = lambda rr, y, k: (cx + rr * math.cos(2 * math.pi * k / n), y, cz + rr * math.sin(2 * math.pi * k / n))
    for k in range(n):
        fa = around * k / n
        fa -= math.floor(fa + 1e-9)
        fb = fa + around / n
        ua, ubb = ub[0] + (ub[1] - ub[0]) * fa, ub[0] + (ub[1] - ub[0]) * fb
        if vrep:
            vt, vbm = -y1 / vrep, -y0 / vrep
        else:
            vt, vbm = vb
        pts = [ring(r, y0, k + 1), ring(r, y0, k), ring(r1, y1, k), ring(r1, y1, k + 1)]
        uvs = [(ubb, vbm), (ua, vbm), (ua, vt), (ubb, vt)]
        pts, uvs, _ = _outward(pts, uvs, (cx, (y0 + y1) / 2, cz))
        m.poly(tex, pts, uvs, ao=ao and [ao[0], ao[0], ao[1], ao[1]])
        if coll == 'wall':
            m.walls.append(list(pts))
    if cap and r1 > 1e-4:
        disc(m, cap[0], (cx, y1, cz), (0.0, 1.0, 0.0), r1, cap[1], n=n)


def disc(m, tex, c, nrm, r, reg=FULLR, n=12, two=False, ao=1.0, rz=None):
    """A flat round face at c facing nrm, the region reg as a circle on it (rz: its radius the other way, an oval)."""
    nrm = _unit(nrm)
    up = (0.0, 1.0, 0.0) if abs(nrm[1]) < 0.9 else (1.0, 0.0, 0.0)
    e1 = _unit(_cross(up, nrm))
    e2 = _cross(nrm, e1)
    rz = r if rz is None else rz
    cu, cv = (reg[0] + reg[2]) / 2, (reg[1] + reg[3]) / 2
    hu, hv = (reg[2] - reg[0]) / 2, (reg[3] - reg[1]) / 2
    pts, uvs = [], []
    for k in range(n):
        a = 2 * math.pi * k / n
        ca, sa = math.cos(a), math.sin(a)
        pts.append(tuple(c[i] + e1[i] * r * ca + e2[i] * rz * sa for i in range(3)))
        uvs.append((cu + hu * ca, cv - hv * sa))
    if _dot(PK.newell(pts), nrm) < 0:
        pts, uvs = pts[::-1], uvs[::-1]
    m.poly(tex, pts, uvs, two=two, ao=[ao] * n)


def tube(m, tex, p0, p1, r, n=6, ub=FULL, vb=FULL, vrep=None, ends=None, coll=None, ao=None, r1=None):
    """A cylinder lying from p0 to p1 (a log, a pipe, a rope): the region ub round it, vb along it (vrep: every vrep
    units along). ends: (tex, region) discs at both ends."""
    d = _v(p0, p1)
    ln = math.sqrt(_dot(d, d))
    if ln < 1e-6:
        return
    dn = _unit(d)
    up = (0.0, 1.0, 0.0) if abs(dn[1]) < 0.9 else (1.0, 0.0, 0.0)
    e1 = _unit(_cross(dn, up))
    e2 = _cross(e1, dn)
    r1 = r if r1 is None else r1
    ring = lambda p, rr, k: tuple(p[i] + rr * (math.cos(2 * math.pi * k / n) * e1[i] + math.sin(2 * math.pi * k / n) * e2[i]) for i in range(3))
    va, vbb = (0.0, ln / vrep) if vrep else vb
    for k in range(n):
        fa, fb = k / n, (k + 1) / n
        ua, ubb = ub[0] + (ub[1] - ub[0]) * fa, ub[0] + (ub[1] - ub[0]) * fb
        pts = [ring(p0, r, k), ring(p1, r1, k), ring(p1, r1, k + 1), ring(p0, r, k + 1)]
        uvs = [(ua, va), (ua, vbb), (ubb, vbb), (ubb, va)]
        c = _mid(pts)
        t = _dot(_v(p0, c), dn)
        pts, uvs, _ = _outward(pts, uvs, tuple(p0[i] + dn[i] * t for i in range(3)))
        m.poly(tex, pts, uvs, ao=ao and [ao] * 4)
        if coll == 'wall':
            m.walls.append(list(pts))
    if ends:
        disc(m, ends[0], p0, tuple(-x for x in dn), r, ends[1], n=n)
        disc(m, ends[0], p1, dn, r1, ends[1], n=n)


def mound(m, tex, cx, cz, rx, rz, h, tile, y0=0.0, n=12, rings=4, seed=None, jit=0.0, coll=False):
    """A heap (gold, snow, a boulder): rings rising to a round top, the texture laid on from above (tile units a
    repeat); jit: its rings pushed in and out a little (a rock). coll: its sides are walls (a boulder)."""
    rnd = random.Random(seed)
    js = [1.0 + rnd.uniform(-jit, jit) for _ in range(n)]
    pts = []
    for j in range(rings + 1):
        ph = (math.pi / 2) * j / rings
        rr, yy = math.cos(ph), y0 + h * math.sin(ph)
        pts.append([(cx + rx * rr * js[k] * math.cos(2 * math.pi * k / n), yy, cz + rz * rr * js[k] * math.sin(2 * math.pi * k / n))
                    for k in range(n)])
    centre = (cx, y0 - h * 0.2, cz)
    for j in range(rings):
        for k in range(n):
            k2 = (k + 1) % n
            q = [pts[j][k], pts[j][k2], pts[j + 1][k2], pts[j + 1][k]]
            if j == rings - 1:
                q = q[:3]
            uv = [(p[0] / tile, p[2] / tile) for p in q]
            ao = [0.62 + 0.38 * (p[1] - y0) / max(h, 1e-6) for p in q]
            q, uv, ao = _outward(q, uv, centre, ao)
            m.poly(tex, q, uv, ao=ao)
            if coll and j == 0:
                m.walls.append(list(q))


def ball(m, tex, c, r, reg=FULLR, n=10, rings=6):
    """A sphere, the region reg wrapped round it once (a snowman)."""
    cx, cy, cz = c
    P = lambda j, k: (cx + r * math.sin(math.pi * j / rings) * math.cos(2 * math.pi * k / n), cy - r * math.cos(math.pi * j / rings),
                      cz + r * math.sin(math.pi * j / rings) * math.sin(2 * math.pi * k / n))
    U = lambda k: reg[0] + (reg[2] - reg[0]) * k / n
    V = lambda j: reg[3] - (reg[3] - reg[1]) * j / rings
    for j in range(rings):
        for k in range(n):
            q = [P(j, k), P(j, k + 1), P(j + 1, k + 1), P(j + 1, k)]
            uv = [(U(k), V(j)), (U(k + 1), V(j)), (U(k + 1), V(j + 1)), (U(k), V(j + 1))]
            if j == 0:
                q, uv = q[1:], uv[1:]
            elif j == rings - 1:
                q, uv = q[:3], uv[:3]
            q, uv, _ = _outward(q, uv, c)
            m.poly(tex, q, uv)


def block(m, c, size, faces, yaw=0.0, coll=False, bottom=False):
    """A box: its foot's middle at c (x, y, z), size (w, h, d), turned yaw radians. faces: {'front' (-z of its own),
    'back', 'side', 'top'[, 'bottom']: (tex, region)} (a missing one: 'side'). coll: its four sides are walls."""
    cx, cy, cz = c
    w, h, d = size
    ca, sa = math.cos(yaw), math.sin(yaw)
    W = lambda lx, ly, lz: (cx + lx * ca + lz * sa, cy + ly, cz - lx * sa + lz * ca)
    x0, x1, z0, z1 = -w / 2, w / 2, -d / 2, d / 2
    sides = {'front': [(x0, 0, z0), (x1, 0, z0), (x1, h, z0), (x0, h, z0)],
             'back': [(x1, 0, z1), (x0, 0, z1), (x0, h, z1), (x1, h, z1)],
             'left': [(x0, 0, z1), (x0, 0, z0), (x0, h, z0), (x0, h, z1)],
             'right': [(x1, 0, z0), (x1, 0, z1), (x1, h, z1), (x1, h, z0)],
             'top': [(x0, h, z0), (x1, h, z0), (x1, h, z1), (x0, h, z1)],
             'bottom': [(x0, 0, z1), (x1, 0, z1), (x1, 0, z0), (x0, 0, z0)]}
    centre = W(0, h / 2, 0)
    for k, q in sides.items():
        if k == 'bottom' and not bottom:
            continue
        key = k if k in faces else ('side' if k in ('front', 'back', 'left', 'right') else 'top' if k == 'top' else 'side')
        tex, reg = faces.get(key) or faces['side']
        pts = [W(*p) for p in q]
        pts, uvs, _ = _outward(pts, quad_uv(reg), centre)
        m.poly(tex, pts, uvs, ao=None if k != 'top' else [1.0] * 4)
        if coll and k in ('front', 'back', 'left', 'right'):
            m.walls.append(list(pts))


def box_walls(m, x, z, r, h):
    """Collision walls round a round thing (a barrel, a snowman): a box 2r across, h high."""
    c = [(x - r, z - r), (x + r, z - r), (x + r, z + r), (x - r, z + r)]
    for k in range(4):
        a, b = c[k], c[(k + 1) % 4]
        q = [(a[0], 0.0, a[1]), (b[0], 0.0, b[1]), (b[0], h, b[1]), (a[0], h, a[1])]
        q, _, _ = _outward(q, [(0, 0)] * 4, (x, h / 2, z))
        m.walls.append(q)


# ---------------------------------------------------------------- the piece
class Ctx:
    """A piece being built: its theme, kind and size, the deck's rows (Z, Y on the profile, S along it)."""

    def __init__(self, key, th, kind, W, L, H, hide=()):
        import trackroads as TR
        self.key, self.th, self.kind, self.W, self.L, self.H = key, th, kind, W, L, H
        self.hide = set(hide or ())
        self.hw = W / 2
        cp = th['cope']
        self.cw, self.ch, self.ov = min(cp['w'], W * 0.2), min(cp['h'], max(0.25, H * 0.5)), cp['ov']
        self.prof = lambda z: TR.piece_profile(kind, min(1.0, max(0.0, z / L)), H)
        self.drop = kind in ('kicker', 'ramp')
        self.open, self.slab = None, th.get('bridge', {}).get('slab', 0.9)
        if kind == 'tabletop':
            cuts = [0.0, 0.3 * L, 0.7 * L, L]
        elif kind == 'bridge':
            z0, z1 = OPEN_SPAN[0] * L, OPEN_SPAN[1] * L
            cuts = sorted({0.0, z0, TR.BRIDGE_RAMP * L, (1 - TR.BRIDGE_RAMP) * L, z1, L})
            if self.prof(z0) - self.ch - self.slab >= OPEN_MIN and z1 - z0 >= 6.0:
                self.open = (z0, z1)
        else:
            cuts = [0.0, L]
        step = 3.0 if kind in ('ramp', 'tabletop', 'bridge') else 1.5
        Z = [0.0]
        for a, b in zip(cuts, cuts[1:]):
            n = max(2 if kind != 'ramp' else 4, int(math.ceil((b - a) / step)))
            if kind in ('kicker', 'bump'):
                n = max(n, 6)
            Z += [a + (b - a) * k / n for k in range(1, n + 1)]
        self.Z = Z
        self.Y = [self.prof(z) for z in Z]
        self.S = [0.0]
        for i in range(len(Z) - 1):
            self.S.append(self.S[-1] + math.hypot(Z[i + 1] - Z[i], self.Y[i + 1] - self.Y[i]))
        self.rnd = random.Random('%s %s %.2f %.2f %.2f' % (key, kind, W, L, H))

    def y(self, z):
        """The deck's height at z (as the rows draw it: straight between them)."""
        Z, Y = self.Z, self.Y
        if z <= 0:
            return Y[0]
        for i in range(len(Z) - 1):
            if z <= Z[i + 1]:
                return Y[i] + (Y[i + 1] - Y[i]) * (z - Z[i]) / max(1e-9, Z[i + 1] - Z[i])
        return Y[-1]

    def out(self, s, d):
        """x on side s (-1 / 1), d beyond the coping's outer edge."""
        return s * (self.hw + self.ov + d)

    def free(self, z, r=0.0):
        """Whether a thing r round at z keeps clear of a bridge's open span (a road may pass under it)."""
        return not self.open or z + r < self.open[0] or z - r > self.open[1]

    def spot(self, z, r):
        """z, or (in an open span) the nearest spot clear of it (before it where there is room)."""
        if self.free(z, r):
            return z
        z0, z1 = self.open
        return z0 - r - 0.5 if z0 - r - 0.5 >= r + 0.5 else z1 + r + 0.5

    def inside(self, z0, z1):
        """Whether the rows z0..z1 are under the open span."""
        return bool(self.open) and self.open[0] - 1e-6 <= z0 and z1 <= self.open[1] + 1e-6

    def high(self, ymin, z0=0.0, z1=None):
        """[(za, zb)]: where the deck is over ymin (between z0 and z1)."""
        z1 = self.L if z1 is None else z1
        out = []
        Z, Y = self.Z, self.Y
        for i in range(len(Z) - 1):
            a, b = max(Z[i], z0), min(Z[i + 1], z1)
            if b <= a:
                continue
            ya, yb = self.y(a), self.y(b)
            if ya < ymin and yb < ymin:
                continue
            if ya < ymin:
                a = a + (b - a) * (ymin - ya) / (yb - ya)
            elif yb < ymin:
                b = a + (b - a) * (ymin - ya) / (yb - ya)
            if out and abs(out[-1][1] - a) < 1e-6:
                out[-1] = (out[-1][0], b)
            else:
                out.append((a, b))
        return [(a, b) for a, b in out if b - a > 0.5]


def body(c, m):
    """Deck, copings, skirts, the lip and its drop face, the railing."""
    th = c.th
    hw, L, H, W = c.hw, c.L, c.H, c.W
    cw, ch, ov = c.cw, c.ch, c.ov
    Z, Y, S = c.Z, c.Y, c.S
    dtex, tu, tv, across = th['deck']
    xa, xb = -hw + cw, hw - cw
    nx = max(1, int(math.ceil((xb - xa) / 6.0)))
    X = [xa + (xb - xa) * j / nx for j in range(nx + 1)]
    for i in range(len(Z) - 1):
        for j in range(nx):
            q = [(X[j], Y[i], Z[i]), (X[j], Y[i + 1], Z[i + 1]), (X[j + 1], Y[i + 1], Z[i + 1]), (X[j + 1], Y[i], Z[i])]
            sv = (S[i], S[i + 1], S[i + 1], S[i])
            uv = [((s / tu, p[0] / tv) if across else (p[0] / tu, -s / tv)) for p, s in zip(q, sv)]
            m.poly(dtex, q, uv, ao=[1.0] * 4, coll='floor')
    cp = th['cope']
    ttex, tvb, turep = cp['top']
    ftex, fvb, furep = cp['face']
    sk = th['skirt']
    under = (fvb[1] - 0.02 * (fvb[1] - fvb[0]), fvb[1])
    for s in (-1, 1):
        xi, xo, xw = s * (hw - cw), s * (hw + ov), s * hw
        for i in range(len(Z) - 1):
            z0, z1, y0, y1 = Z[i], Z[i + 1], Y[i], Y[i + 1]
            q = [(xi, y0, z0), (xi, y1, z1), (xo, y1, z1), (xo, y0, z0)]
            uv = [(S[i] / turep, tvb[1]), (S[i + 1] / turep, tvb[1]), (S[i + 1] / turep, tvb[0]), (S[i] / turep, tvb[0])]
            if s < 0:
                q, uv = q[::-1], uv[::-1]
            m.poly(ttex, q, uv, ao=[1.0] * 4, coll='floor')
            if s > 0:
                a, b, ha, hb, uo, aw, bw = (xo, z1), (xo, z0), y1, y0, -z1, (xw, z1), (xw, z0)
            else:
                a, b, ha, hb, uo, aw, bw = (xo, z0), (xo, z1), y0, y1, z0, (xw, z0), (xw, z1)
            vface(m, ftex, a, b, max(0.0, ha - ch), ha, max(0.0, hb - ch), hb, ch, furep, vb=fvb, uoff=uo, top=True,
                  coll='wall' if max(ha, hb) > 0.5 else None)
            if max(y0, y1) - ch > 0.0:
                lo0, lo1 = max(0.0, y0 - ch), max(0.0, y1 - ch)
                q = [(xw, lo0, z0), (xo, lo0, z0), (xo, lo1, z1), (xw, lo1, z1)]
                m.poly(ftex, q if s > 0 else q[::-1], quad_uv((0.0, under[0], 0.1, under[1])), ao=[0.45] * 4)
                if not c.inside(z0, z1):                     # (a bridge's open span: under(), not a skirt)
                    vface(m, sk['tex'], aw, bw, 0.0, max(0.0, ha - ch), 0.0, max(0.0, hb - ch), sk['vh'], sk['urep'],
                          sk.get('ub', FULL), sk.get('vb', FULL), uoff=uo, stagger=sk.get('stagger', 0.0),
                          coll='wall' if max(ha, hb) - ch > 0.3 else None)
    if c.drop:
        m.poly(ttex, [(-hw - ov, H, L), (-hw - ov, H, L + ov), (hw + ov, H, L + ov), (hw + ov, H, L)],
               [(0, tvb[1]), (0, tvb[0]), (W / turep, tvb[0]), (W / turep, tvb[1])], ao=[1.0] * 4, coll='floor')
        vface(m, ftex, (-hw - ov, L + ov), (hw + ov, L + ov), H - ch, H, H - ch, H, ch, furep, vb=fvb, top=True,
              uoff=-hw - ov, coll='wall')
        m.poly(ftex, [(-hw - ov, H - ch, L + ov), (-hw - ov, H - ch, L), (hw + ov, H - ch, L), (hw + ov, H - ch, L + ov)],
               quad_uv((0.0, under[0], 0.1, under[1])), ao=[0.45] * 4)
        for s in (-1, 1):
            a, b = ((hw + ov, L + ov), (hw + ov, L)) if s > 0 else ((-hw - ov, L), (-hw - ov, L + ov))
            vface(m, ftex, a, b, H - ch, H, H - ch, H, ch, furep, vb=fvb, top=True)
        dr = th.get('drop') or sk
        hd = H - ch
        if hd > 0.01:
            urep = dr['urep']
            if dr.get('fit'):                                 # (a picture: whole ones across, its height stretched)
                urep = W / max(1, int(round(W / urep)))
            vface(m, dr['tex'], (-hw, L), (hw, L), 0.0, hd, 0.0, hd, hd if dr.get('fit') else dr['vh'], urep,
                  dr.get('ub', FULL), dr.get('vb', FULL), uoff=-hw, stagger=dr.get('stagger', 0.0), coll='wall')
    rl = th.get('rail')
    if rl and c.kind != 'bump' and 'rail' not in c.hide:
        zend = L - 1.0 if c.drop else L
        spans = c.high(th.get('rail_min', 1.2), 0.0, zend)
        for s in (-1, 1):
            if callable(rl):
                rl(c, m, s, spans)
                continue
            rtex, rvb, rurep, rh, inset = rl
            xr = s * (hw - inset)
            for za, zb in spans:
                zz = [za] + [z for z in Z if za < z < zb] + [zb]
                for z0, z1 in zip(zz, zz[1:]):
                    y0, y1 = c.y(z0), c.y(z1)
                    q = [(xr, y0, z0), (xr, y1, z1), (xr, y1 + rh, z1), (xr, y0 + rh, z0)]
                    uv = [(z0 / rurep, rvb[1]), (z1 / rurep, rvb[1]), (z1 / rurep, rvb[0]), (z0 / rurep, rvb[0])]
                    ao = [0.85, 0.85, 1.0, 1.0]
                    if s < 0:
                        q, uv, ao = q[::-1], uv[::-1], ao[::-1]
                    m.poly(rtex, q, uv, two=True, ao=ao, coll='wall')


def under(c, m):
    """A bridge's open span (c.open): between the abutments' faces (walls, facing into it), either an arch (th
    'bridge' 'arch': spandrels from the arch up to the copings, the arch's ring on them, its soffit) or the deck's slab
    (its sides and underside) on beams, with piles before the abutments."""
    th, hw, ch, sl = c.th, c.hw, c.ch, c.slab
    br = th.get('bridge', {})
    wl = br.get('wall') or th['skirt']
    ftex, fvb, furep = th['cope']['face']
    z0, z1 = c.open
    n = max(8, int(math.ceil((z1 - z0) / 2.0)))
    zs = [z0 + (z1 - z0) * k / n for k in range(n + 1)]
    top = lambda z: c.y(z) - ch                               # (under the coping)
    arched = br.get('arch', True)
    if arched:
        zm, hs = (z0 + z1) / 2, (z1 - z0) / 2
        yc = top(zm) - sl
        ys = yc * br.get('spring', 0.45)
        arch = lambda z: ys + (yc - ys) * math.sqrt(max(0.0, 1.0 - ((z - zm) / hs) ** 2))
    else:
        arch = lambda z: top(z) - sl
    for s in (-1, 1):
        xw, xr = s * hw, s * (hw + 0.03)
        for za, zb in zip(zs, zs[1:]):
            A, B = (zb, za) if s > 0 else (za, zb)            # (a -> b: the face looks out, as body()'s skirts)
            uo = -A if s > 0 else A
            if arched:
                vface(m, wl['tex'], (xw, A), (xw, B), arch(A), top(A), arch(B), top(B), wl['vh'], wl['urep'],
                      wl.get('ub', FULL), wl.get('vb', FULL), uoff=uo, stagger=wl.get('stagger', 0.0))
                rg = br.get('ring') or (ftex, fvb, furep)
                rh = br.get('ring_h', 0.9)
                vface(m, rg[0], (xr, A), (xr, B), arch(A), arch(A) + rh, arch(B), arch(B) + rh, rh, rg[2], vb=rg[1],
                      uoff=uo, top=True)
            else:
                fs = br.get('fascia') or (ftex, fvb, furep)
                vface(m, fs[0], (xw, A), (xw, B), arch(A), top(A), arch(B), top(B), sl, fs[2], vb=fs[1], uoff=uo, top=True)
    stex, stile = br.get('soffit') or (wl['tex'], wl['urep'])
    for za, zb in zip(zs, zs[1:]):                            # the soffit (facing down)
        q = [(-hw, arch(za), za), (hw, arch(za), za), (hw, arch(zb), zb), (-hw, arch(zb), zb)]
        uv = [(p[0] / stile, p[2] / stile) for p in q]
        q, uv, _ = _outward(q, uv, (0.0, arch((za + zb) / 2) + 5.0, (za + zb) / 2))
        m.poly(stex, q, uv, ao=[0.5] * 4)
    for zz, a, b in ((z0, (-hw, z0), (hw, z0)), (z1, (hw, z1), (-hw, z1))):   # the abutments' faces
        h = arch(zz)
        vface(m, wl['tex'], a, b, 0.0, h, 0.0, h, wl['vh'], wl['urep'], wl.get('ub', FULL), wl.get('vb', FULL),
              uoff=a[0] if zz == z0 else -a[0], stagger=wl.get('stagger', 0.0), coll='wall')
    if not arched:
        bm = br.get('beams')
        if bm:                                                # beams along under the slab
            tex, reg, r = bm
            for x in (-hw + 1.2, 0.0, hw - 1.2):
                for za, zb in zip(zs, zs[1:]):
                    tube(m, tex, (x, arch(za) - r, za), (x, arch(zb) - r, zb), r, n=6, ub=(reg[0], reg[2]),
                         vb=(reg[1], reg[3]))
        pl = br.get('piles')
        if pl:                                                # piles in front of the abutments
            tex, reg, r = pl
            nx = max(2, int(round(c.W / 5.0)) + 1)
            for zz, d in ((z0, 1), (z1, -1)):
                zp = zz + d * (r + 0.1)
                for j in range(nx):
                    x = -hw + 0.8 + (c.W - 1.6) * j / (nx - 1)
                    cyl(m, tex, x, zp, r, -0.2, arch(zp) - (bm[2] * 2 if bm else 0.0) + 0.05, n=7, ub=(reg[0], reg[2]),
                        vb=(reg[1], reg[3]), coll='wall')


def post_spots(c):
    """[(z, height, big)] where the posts stand (both sides)."""
    th, L, H = c.th, c.L, c.H
    pr, up, fh = th.get('post_r', 1.0), th.get('post_up', 2.2), th.get('foot_h', 2.2)
    if c.drop:
        out = [(L - pr - 0.25, H + up, True)]
        if L >= 12:
            out.append((pr * 0.7 + 0.6, fh, False))
        return out
    if c.kind == 'tabletop':
        out = [(0.3 * L, H + up, True), (0.7 * L, H + up, True)] if 0.4 * L > 2 * pr + 2 else [(0.5 * L, H + up, True)]
        if L >= 20:
            out += [(pr * 0.7 + 0.6, fh, False), (L - pr * 0.7 - 0.6, fh, False)]
        return out
    if c.kind == 'bridge':                                    # (beside both ends of the open span, clear of it)
        za, zb = (c.open[0] - pr - 0.4, c.open[1] + pr + 0.4) if c.open else (0.3 * L, 0.7 * L)
        out = [(za, c.y(za) + up, True), (zb, c.y(zb) + up, True)] if zb - za > 2 * pr + 2 else [(0.5 * L, H + up, True)]
        if L >= 20:
            out += [(pr * 0.7 + 0.6, fh, False), (L - pr * 0.7 - 0.6, fh, False)]
        return out
    return [(0.5 * L, max(fh, H + up * 0.6), False)]


def build(key, kind, W, L, H, hide=()):
    th = dict(THEMES[key])
    th.update(th.get('by_kind', {}).get(kind, {}))
    m = PK.Model('%s_%s' % (key, kind))
    if kind in BUILDINGS:
        building(BCtx(key, th, kind, W, L, H, hide), m)
        return m
    c = Ctx(key, th, kind, W, L, H, hide)
    body(c, m)
    if c.open:
        under(c, m)
    pf = th.get('post')
    if pf and 'posts' not in c.hide:
        pr = th.get('post_r', 1.0)
        for z, h, big in post_spots(c):
            for s in (-1, 1):
                r = pr if big else pr * 0.7
                pf(c, m, c.out(s, 0.3 + r), z, h, big, s)
    if th.get('props') and 'props' not in c.hide:
        th['props'](c, m)
    return m


def flank(c, step, z0=1.0, z1=None, jitter=0.4):
    """z spots along the sides, about step apart, from z0 to z1 (jittered); none beside a bridge's open span."""
    z1 = c.L - 1.0 if z1 is None else z1
    if z1 <= z0:
        return []
    n = max(1, int(round((z1 - z0) / step)))
    out = [z0 + (z1 - z0) * (k + 0.5 + c.rnd.uniform(-jitter, jitter) * 0.5) / n for k in range(n)]
    return [z for z in out if c.free(z, 1.5)]


def clear_of_posts(c, z, gap):
    pr = c.th.get('post_r', 1.0)
    if not c.th.get('post') or 'posts' in c.hide:
        return True
    return all(abs(z - pz) > gap + (pr if big else pr * 0.7) for pz, _, big in post_spots(c))


def rope_rail(post_tex, post_reg, rope_tex, rope_reg, post_r=0.22, h=1.7, ropes=(1.55, 0.85), rope_r=0.09, sag=0.18,
              step=3.6, inset=0.4, post_round=True):
    """A railing of posts with ropes (or poles) between their tops: posts every ~step along the high part, the ropes
    sagging; a collision wall from the deck to the top rope."""
    def rail(c, m, s, spans):
        xr = s * (c.hw - inset)
        for za, zb in spans:
            n = max(1, int(round((zb - za) / step)))
            zs = [za + (zb - za) * k / n for k in range(n + 1)]
            for z in zs:
                y = c.y(z)
                if post_round:
                    cyl(m, post_tex, xr, z, post_r, y - 0.1, y + h, n=6, ub=(post_reg[0], post_reg[2]),
                        vb=(post_reg[1], post_reg[3]), cap=(post_tex, post_reg))
                else:
                    block(m, (xr, y - 0.1, z), (post_r * 2, h + 0.1, post_r * 2), {'side': (post_tex, post_reg)})
            for z0, z1 in zip(zs, zs[1:]):
                y0, y1 = c.y(z0), c.y(z1)
                for rh in ropes:
                    k = 3
                    pts = [(xr, y0 + (y1 - y0) * f + rh - sag * math.sin(math.pi * f), z0 + (z1 - z0) * f)
                           for f in [i / k for i in range(k + 1)]]
                    for p, q in zip(pts, pts[1:]):
                        tube(m, rope_tex, p, q, rope_r, n=5, ub=(rope_reg[0], rope_reg[2]), vb=(rope_reg[1], rope_reg[3]))
                q = [(xr, y0, z0), (xr, y1, z1), (xr, y1 + ropes[0], z1), (xr, y0 + ropes[0], z0)]
                m.walls.append(q if s > 0 else q[::-1])
    return rail


# ---------------------------------------------------------------- Suburbs (the ramp: piecekit.suburbs_ramp)
def _sub_post(c, m, x, z, h, big, s):
    PK.pillar(m, x, z, 1.5 if big else 1.0, h, finial='ball' if big else 'point')


def _sub_props(c, m):
    for s in (-1, 1):
        if c.L >= 10:
            PK.planter(m, c.out(s, 1.6), min(c.L - 2.0, 4.4), 1.4, 1.9)
        for z in flank(c, 9.0, 7.0, c.L - 3.0):
            if clear_of_posts(c, z, 1.5):
                PK.shrub(m, c.out(s, 1.2 + c.rnd.uniform(0, 0.8)), 0.0, z, 1.6, 2.6)


# ---------------------------------------------------------------- Swamp: plank boardwalk, log rails and posts, ferns
def _swa_post(c, m, x, z, h, big, s):
    r = 0.75 if big else 0.5
    cyl(m, SW('swa_log'), x, z, r, -0.2, h, n=8, vrep=8.0, cap=(SW('swa_logend'), FULLR), coll='wall')
    if big:
        for k in range(2):
            card(m, SW('swa_moss'), (x, h - 2.6, z), r * 2.6, 2.6, 0.6 + k * 1.6, (0.0, 0.0, 1.0, 0.8))


def _swa_props(c, m):
    fern = SW('swa_plants2')
    for s in (-1, 1):
        for z in flank(c, 5.5, 1.5):
            if clear_of_posts(c, z, 0.8):
                reg = (0.0, 0.0, 0.36, 0.62) if c.rnd.random() < 0.6 else (0.36, 0.0, 0.66, 0.62)
                plant(m, fern, (c.out(s, 0.9 + c.rnd.uniform(0, 1.2)), 0.0, z), 2.6, 2.6, reg, ang=c.rnd.uniform(0, 3))
        plant(m, SW('swa_bush_green'), (c.out(s, 2.2), 0.0, 0.6), 3.8, 2.4, (0.0, 0.0, 1.0, 0.5))
        if c.L >= 14:
            z0 = c.spot(c.L * 0.3 + c.rnd.uniform(-1, 1) + 2.5, 3.0) - 2.5
            x = c.out(s, 1.4)
            tube(m, SW('swa_log'), (x, 0.42, z0), (x + s * 0.6, 0.42, z0 + 5.0), 0.42, n=7, vrep=6.0,
                 ends=(SW('swa_logend'), FULLR), coll='wall')
    if c.drop and c.H > 2.0:
        strip(m, SW('swa_moss'), (-c.hw, c.L + c.ov + 0.04), (c.hw, c.L + c.ov + 0.04), c.H - c.ch, c.H - c.ch,
              min(1.8, c.H - c.ch), (0.0, 0.0, 1.0, 0.7), 2.4)


# ---------------------------------------------------------------- Forest: gingerbread, candy trim, lollipops
def _for_post(c, m, x, z, h, big, s):
    r = 0.55 if big else 0.4
    cyl(m, FO('for_candpill'), x, z, r, -0.2, h, n=8, vrep=2.4, coll='wall')
    rr = 1.3 if big else 0.9
    disc(m, FO('for_lollipop'), (x, h + rr * 0.9, z), (0.0, 0.0, -1.0), rr, FULLR, n=14, two=True)
    tube(m, FO('for_candtrim2'), (x, h + rr * 0.9, z - 0.06), (x, h + rr * 0.9, z + 0.06), rr * 1.02, n=14,
         ub=(0.0, 1.0), vb=(0.1, 0.3))


def _for_props(c, m):
    for s in (-1, 1):
        for z in flank(c, 6.0, 1.5):
            if clear_of_posts(c, z, 0.8):
                plant(m, FO('for_plants'), (c.out(s, 1.0 + c.rnd.uniform(0, 1.0)), 0.0, z), 2.4, 2.4,
                      (0.0, 0.0, 0.36, 0.62), ang=c.rnd.uniform(0, 3))
        if c.L >= 14:                                         # a pile of logs
            z0, x = c.spot(c.L * 0.45 + 1.8, 2.3) - 1.8, c.out(s, 1.9)
            for k, (dx, y) in enumerate(((-0.45, 0.45), (0.45, 0.45), (0.0, 1.22))):
                tube(m, FO('for_logs'), (x + dx, y, z0), (x + dx, y, z0 + 3.6), 0.45, n=7, ub=(0.5, 1.0), vb=(0.0, 1.0),
                     ends=(FO('for_logs'), (0.0, 0.333 * k, 0.5, 0.333 * (k + 1))), coll='wall' if k < 2 else None)
        for za, zb in c.high(c.ch + 0.7):                     # icing dripping off the coping
            zz = [za] + [z for z in c.Z if za < z < zb] + [zb]
            x = s * (c.hw + c.ov + 0.03)
            for z0, z1 in zip(zz, zz[1:]):
                a, b = ((x, z1), (x, z0)) if s > 0 else ((x, z0), (x, z1))
                ya, yb = (c.y(z1), c.y(z0)) if s > 0 else (c.y(z0), c.y(z1))
                strip(m, FO('for_candtrim1'), a, b, ya - c.ch, yb - c.ch, 0.6, (0.0, 0.55, 1.0, 1.0), 2.0)
    if c.drop and c.H - c.ch > 1.2:
        strip(m, FO('for_candtrim1'), (-c.hw, c.L + 0.03), (c.hw, c.L + 0.03), c.H - c.ch, c.H - c.ch, 1.1,
              (0.0, 0.0, 1.0, 0.55), 2.4)


# ---------------------------------------------------------------- Haunted Woods: crypt stone, iron fences, graves
def _hwd_post(c, m, x, z, h, big, s):
    r = 0.9 if big else 0.6
    face = (HW('hwd_garg'), FULLR) if big else (HW('hwd_pawal'), FULLR)
    block(m, (x, -0.2, z), (r * 2, h + 0.2, r * 2), {'front': face, 'side': (HW('hwd_pawal'), FULLR),
                                                    'top': (HW('hwd_detwll'), (0.0, 0.1, 0.5, 0.5))}, coll=True)
    block(m, (x, h, z), (r * 2 + 0.5, 0.45, r * 2 + 0.5), {'side': (HW('hwd_detwll'), (0.0, 0.62, 0.5, 0.95)),
                                                         'top': (HW('hwd_detwll'), (0.0, 0.1, 0.5, 0.5))}, bottom=True)
    if big:                                                   # a lantern on an iron bracket
        block(m, (x, h + 0.45, z), (0.7, 1.0, 0.7), {'side': (HW('hwd_lgtpst'), (0.36, 0.55, 0.62, 1.0)),
                                                     'top': (HW('hwd_lgtpst'), (0.66, 0.6, 0.95, 0.9))})
        plant(m, HW('hwd_lgtpst'), (x, h + 1.4, z), 2.2, 1.8, (0.0, 0.0, 1.0, 0.5), ang=0.0)


def _grave(c, m, x, z, yaw):
    if c.rnd.random() < 0.5:
        reg, w, h = (0.30, 0.5, 0.72, 1.0), 1.5, 2.0
    else:
        reg, w, h = (0.0, 0.0, 0.42, 0.5), 1.4, 2.0
    block(m, (x, -0.1, z), (w, h, 0.32), {'front': (HW('hwd_grvstn1'), reg), 'back': (HW('hwd_grvstn1'), reg),
                                          'side': (HW('hwd_grvstn1'), (0.9, 0.55, 0.98, 0.95))}, yaw=yaw, coll=True)


def _hwd_props(c, m):
    for s in (-1, 1):
        for z in flank(c, 4.5, 1.5):
            if clear_of_posts(c, z, 1.0):
                _grave(c, m, c.out(s, 1.3 + c.rnd.uniform(0, 1.4)), z, c.rnd.uniform(-0.3, 0.3) + (0.0 if s > 0 else math.pi))
        plant(m, HW('hwd_sca_brnch'), (c.out(s, 3.2), 0.0, c.spot(c.L * 0.5 + c.rnd.uniform(-2, 2), 2.5)), 4.0, 4.6, FULLR,
              ang=c.rnd.uniform(0, 3))
        plant(m, HW('hwd_sca_brnch'), (c.out(s, 2.2), 0.0, 0.8), 3.0, 3.4, FULLR, ang=c.rnd.uniform(0, 3))
        for pz, ph, big in post_spots(c):                     # cobwebs between the posts and the coping
            if big and 'posts' not in c.hide:
                pr = c.th.get('post_r', 1.0)
                x = s * (c.hw + c.ov + 0.25)
                yt = min(ph, c.y(pz) + 1.6)
                q = [(x, max(0.0, yt - 2.4), pz - pr - 1.4), (x + s * (pr * 1.2), max(0.0, yt - 2.4), pz - pr),
                     (x + s * (pr * 1.2), yt, pz - pr), (x, yt, pz - pr - 1.4)]
                m.poly(HW('hwd_web'), q, quad_uv(FULLR), two=True, ao=[0.8, 0.8, 1, 1])


# ---------------------------------------------------------------- Downtown (Far Far Away): bunting, banners, ivy
def _dnt_post(c, m, x, z, h, big, s):
    if big:
        cyl(m, DT('sub_post'), x, z, 0.28, -0.2, h + 5.0, n=8, vrep=3.0, coll='wall')
        ball(m, DT('sub_post'), (x, h + 5.15, z), 0.32, n=8, rings=5)
        tube(m, DT('sub_post'), (x, h + 4.6, z), (x + s * 2.2, h + 4.6, z), 0.08, n=5, vrep=2.0)
        card(m, DT('dnt_flag'), (x + s * 1.15, h + 1.4, z + 0.12), 1.8, 3.2, 0.0, FULLR)
    else:
        cyl(m, DT('sub_post'), x, z, 0.35, -0.2, 1.2, n=8, vrep=2.0, coll='wall')
        ball(m, DT('sub_post'), (x, 1.35, z), 0.3, n=8, rings=5)


def _dnt_props(c, m):
    for s in (-1, 1):                                         # bunting on poles along both sides
        x = c.out(s, 0.5)
        zs = [z for z in flank(c, 7.0, 1.5, c.L - 2.5, jitter=0.0) if clear_of_posts(c, z, 0.6)]
        tops = []
        for z in zs:
            h = c.y(z) + 4.2
            cyl(m, DT('sub_post'), x, z, 0.16, -0.1, h, n=6, vrep=3.0, coll='wall')
            tops.append((z, h - 0.2))
        for (z0, y0), (z1, y1) in zip(tops, tops[1:]):
            if z1 - z0 > 14.0:                                # (not across a bridge's open span)
                continue
            k = 4
            pts = [(z0 + (z1 - z0) * f, y0 + (y1 - y0) * f - 0.7 * math.sin(math.pi * f)) for f in [i / k for i in range(k + 1)]]
            for (za, ya), (zb, yb) in zip(pts, pts[1:]):
                strip(m, DT('bunting'), (x, za), (x, zb), ya, yb, 0.75, FULLR, 1.6)
        if c.L >= 10:                                         # a planter with a yellow bush at the foot
            px, pz = c.out(s, 1.9), min(4.0, c.L * 0.3)
            block(m, (px, 0.0, pz), (2.2, 1.2, 2.2), {'side': (DT('dnt_building4_02'), (0.0, 0.0, 1.0, 0.6)),
                                                      'top': (DT('dnt_footpath1'), (0.0, 0.0, 0.5, 0.5))}, coll=True)
            plant(m, DT('sub_bush_yellow'), (px, 1.1, pz), 2.8, 2.2, (0.0, 0.0, 1.0, 0.5))
        for z in flank(c, 11.0, 4.0, c.L - 4.0):              # ivy on the walls
            hz = c.y(z) - c.ch
            if hz > 1.6:
                xw = s * (c.hw + 0.04)
                a, b = ((xw, z + 1.6), (xw, z - 1.6)) if s > 0 else ((xw, z - 1.6), (xw, z + 1.6))
                strip(m, DT('dnt_ivy'), a, b, hz, hz, min(hz, 3.6), (0.0, 0.0, 1.0, 0.9), 3.2, two=False)


# ---------------------------------------------------------------- Fiona's Castle: balustrades, columns, topiaries
def _fcs_post(c, m, x, z, h, big, s):
    r = 0.85 if big else 0.6
    block(m, (x, -0.2, z), (r * 2 + 0.5, 0.8, r * 2 + 0.5), {'side': (FC('fcs_column'), (0.0, 0.0, 0.5, 0.5))}, coll=True)
    block(m, (x, 0.6, z), (r * 2, h - 0.6, r * 2), {'side': (FC('fcs_trim1'), FULLR), 'top': (FC('fcs_paving1'), FULLR)}, coll=True)
    block(m, (x, h, z), (r * 2 + 0.5, 0.5, r * 2 + 0.5), {'side': (FC('fcs_column'), (0.0, 0.5, 0.5, 1.0)),
                                                       'top': (FC('fcs_paving1'), (0.0, 0.0, 0.3, 0.3))}, bottom=True)
    block(m, (x, h + 0.5, z), (1.1, 0.7, 1.1), {'side': (FC('fcs_column'), (0.0, 0.0, 0.5, 0.5))})
    plant(m, FC('fcs_shrub_tall'), (x, h + 1.0, z), 2.0 if big else 1.5, 3.6 if big else 2.6, FULLR)


def _fcs_props(c, m):
    for s in (-1, 1):
        for z in flank(c, 8.0, 3.0, c.L - 3.0):               # topiaries in pots
            if clear_of_posts(c, z, 1.5):
                px = c.out(s, 1.6)
                block(m, (px, 0.0, z), (1.3, 0.9, 1.3), {'side': (FC('fcs_column'), (0.0, 0.0, 0.5, 0.5))}, coll=True)
                plant(m, FC('fcs_shrub_tall'), (px, 0.8, z), 2.0, 3.8, FULLR)
        for z in flank(c, 9.0, 4.0, c.L - 3.0):               # brass wall lamps
            hz = c.y(z) - c.ch
            if hz > 2.6:
                xw = s * (c.hw + 0.35)
                card(m, FC('fcs_lightpost2'), (xw, hz - 2.2, z), 1.6, 1.6, math.pi / 2, (0.0, 0.0, 1.0, 0.5))
    if c.drop and c.H - c.ch > 1.6:                           # drapes under the lip
        strip(m, FC('fcs_drape'), (-c.hw, c.L + 0.05), (c.hw, c.L + 0.05), c.H - c.ch, c.H - c.ch,
              min(2.4, c.H - c.ch - 0.2), FULLR, 4.0)


# ---------------------------------------------------------------- Mountain Pass: snow, icicles, a snowman
def _mps_post(c, m, x, z, h, big, s):
    r = 0.6 if big else 0.45
    block(m, (x, -0.2, z), (r * 2, h + 0.2, r * 2), {'side': (MP('mps_wodpil'), FULLR)}, coll=True)
    block(m, (x, h, z), (r * 2 + 0.3, 0.3, r * 2 + 0.3), {'side': (MP('mps_snow'), (0.0, 0.0, 1.0, 0.2)),
                                                       'top': (MP('mps_snow'), FULLR)}, bottom=True)
    mound(m, MP('mps_snow'), x, z, r + 0.1, r + 0.1, 0.45, 3.0, y0=h + 0.3, n=8, rings=2)


def _snowman(c, m, x, z):
    ball(m, MP('mps_snow'), (x, 1.05, z), 1.15, n=10, rings=6)
    ball(m, MP('mps_snowman'), (x, 2.7, z), 0.8, (0.3, 0.0, 1.0, 0.6), n=10, rings=6)
    ball(m, MP('mps_snowman'), (x, 3.85, z), 0.55, (0.3, 0.0, 1.0, 0.6), n=10, rings=6)
    tube(m, MP('mps_snowman'), (x, 3.85, z - 0.45), (x, 3.8, z - 1.15), 0.11, n=6, r1=0.01, ub=(0.0, 0.25), vb=(0.7, 0.98))
    box_walls(m, x, z, 1.0, 2.2)


def _mps_props(c, m):
    for s in (-1, 1):
        for z in flank(c, 6.5, 2.0):
            if clear_of_posts(c, z, 1.0):
                plant(m, MP('mps_bush1'), (c.out(s, 1.2 + c.rnd.uniform(0, 1.2)), 0.0, z), 3.2, 2.0,
                      (0.0, 0.0, 1.0, 0.5), ang=c.rnd.uniform(0, 3))
        for za, zb in c.high(c.ch + 1.3):                     # icicles under the snowy coping
            zz = [za] + [z for z in c.Z if za < z < zb] + [zb]
            x = s * (c.hw + c.ov + 0.03)
            for z0, z1 in zip(zz, zz[1:]):
                a, b = ((x, z1), (x, z0)) if s > 0 else ((x, z0), (x, z1))
                ya, yb = (c.y(z1), c.y(z0)) if s > 0 else (c.y(z0), c.y(z1))
                strip(m, MP('mps_icicles'), a, b, ya - c.ch, yb - c.ch, 1.1, (0.0, 0.0, 1.0, 0.55), 2.6)
    if c.L >= 14:
        _snowman(c, m, c.out(-1, 3.0), min(3.5, c.L * 0.25))
    if c.drop and c.H - c.ch > 1.3:
        strip(m, MP('mps_icicles'), (-c.hw - c.ov, c.L + c.ov + 0.03), (c.hw + c.ov, c.L + c.ov + 0.03), c.H - c.ch,
              c.H - c.ch, 1.1, (0.0, 0.0, 1.0, 0.55), 2.6)


# ---------------------------------------------------------------- Dragon's Castle: rope bridge, stone columns
def _dca_post(c, m, x, z, h, big, s):
    if big:
        cyl(m, DC('dca_columnbase'), x, z, 1.2, -0.2, 0.8, n=10, around=2, vb=(0.55, 1.0), coll='wall')
        cyl(m, DC('dca_column01'), x, z, 0.9, 0.8, h, n=10, around=2, vrep=6.0, coll='wall')
        cyl(m, DC('dca_columnbase'), x, z, 1.15, h, h + 0.55, n=10, around=2, vb=(0.1, 0.45),
            cap=(DC('dca_pav'), (0.0, 0.0, 0.4, 0.4)))
        cyl(m, DC('dca_candelabra'), x, z, 0.35, h + 0.55, h + 1.2, n=8, r1=0.8, ub=(0.0, 0.5), vb=(0.0, 1.0),
            cap=(DC('dca_candelabra'), (0.55, 0.55, 0.95, 0.95)))
    else:
        cyl(m, DC('dca_columncut'), x, z, 0.75, -0.2, h, n=10, vrep=5.0, cap=(DC('dca_columncut'), (0.1, 0.1, 0.6, 0.6)),
            coll='wall')


def _dca_props(c, m):
    for s in (-1, 1):
        for z in flank(c, 7.0, 2.0):
            if clear_of_posts(c, z, 1.5):
                r = c.rnd.uniform(0.9, 1.6)
                mound(m, DC('dca_rockwall'), c.out(s, 1.2 + r), z, r, r * c.rnd.uniform(0.8, 1.2), r * 1.1, 3.5,
                      y0=-0.1, n=8, rings=3, seed=c.rnd.random(), jit=0.25, coll=True)
    if c.drop and c.H > 2.0:                                  # ropes hanging off the lip
        for x in (-c.hw * 0.6, c.hw * 0.6):
            card(m, DC('dca_wodbrrope'), (x, max(0.0, c.H - c.ch - 2.6), c.L + 0.06), 0.6, min(2.6, c.H - c.ch),
                 0.0, (0.0, 0.0, 0.3, 1.0))


# ---------------------------------------------------------------- Dragon's Lair: gold, barrels, balustrades
def _dl_post(c, m, x, z, h, big, s):
    r = 0.9 if big else 0.6
    block(m, (x, -0.2, z), (r * 2, h + 0.2, r * 2), {'side': (DL('dl_walltrims'), FULLR)}, coll=True)
    block(m, (x, h, z), (r * 2 + 0.4, 0.4, r * 2 + 0.4), {'side': (DL('dl_parapet'), (0.0, 0.42, 1.0, 0.62)),
                                                       'top': (DL('dl_pav1'), (0.0, 0.0, 0.5, 0.5))}, bottom=True)
    if big:
        mound(m, DL('dl_coins1'), x, z, r + 0.1, r + 0.1, 0.9, 2.5, y0=h + 0.4, n=10, rings=3)


def _barrel(c, m, x, z, r=0.7, h=1.7):
    cyl(m, DL('dl_barrel'), x, z, r * 0.9, 0.0, h * 0.5, n=10, r1=r, ub=(0.0, 1.0), vb=(0.75, 1.0), around=2)
    cyl(m, DL('dl_barrel'), x, z, r, h * 0.5, h, n=10, r1=r * 0.9, ub=(0.0, 1.0), vb=(0.5, 0.75), around=2,
        cap=(DL('dl_barrel'), (0.0, 0.0, 0.5, 0.5)))
    box_walls(m, x, z, r, h)


def _dl_props(c, m):
    for s in (-1, 1):
        for k, z in enumerate(flank(c, 5.0, 1.5)):
            if not clear_of_posts(c, z, 1.2):
                continue
            x = c.out(s, 1.6 + c.rnd.uniform(0, 1.0))
            if k % 3 == 1:
                _barrel(c, m, x, z)
                if c.rnd.random() < 0.6:
                    _barrel(c, m, x + s * 1.5, z + c.rnd.uniform(-0.6, 0.6), 0.6, 1.4)
            else:
                r = c.rnd.uniform(1.2, 2.2)
                mound(m, DL('dl_coins1'), x + s * 0.4, z, r, r * c.rnd.uniform(0.8, 1.2), r * 0.6, 2.5, y0=-0.05, n=10, rings=3)
                for j in range(3):
                    a = c.rnd.uniform(0, 6.3)
                    px, pz, w = x + s * 0.4 + math.cos(a) * r * 1.3, z + math.sin(a) * r * 1.3, c.rnd.uniform(1.0, 1.6)
                    m.poly(DL('dl_coins2'), [(px - w, 0.06, pz - w), (px - w, 0.06, pz + w), (px + w, 0.06, pz + w), (px + w, 0.06, pz - w)],
                           quad_uv(FULLR), ao=[0.9] * 4)
        if c.L >= 12:                                         # a shield and a sword or two against the wall
            z = c.spot(c.L * 0.55, 1.0)
            x = c.out(s, 0.4)
            card(m, DL('dl_weapons'), (x, 0.0, z), 1.6, 1.9, math.pi / 2, (0.25, 0.25, 0.8, 0.78), lean=0.5 * s)


# ---------------------------------------------------------------- Farmland: hay bales, wooden fences, sunflowers
def _fam_post(c, m, x, z, h, big, s):
    r = 0.45 if big else 0.35
    block(m, (x, -0.2, z), (r * 2, h + 0.2, r * 2), {'side': (FA('fam_wodpil'), FULLR), 'top': (FA('fam_logend'), FULLR)}, coll=True)
    if big:
        _sunflower(c, m, x + s * 0.9, z + 0.6, h + 0.6)


def _sunflower(c, m, x, z, h):
    t = FA('fam_sunflower')
    for k in range(2):                                        # the stem
        card(m, t, (x, 0.0, z), 0.35, h, 0.4 + k * math.pi / 2, (0.86, 0.0, 1.0, 1.0))
    plant(m, t, (x, h * 0.25, z), 1.6, 1.2, (0.0, 0.66, 0.85, 1.0), ang=c.rnd.uniform(0, 3))
    card(m, t, (x, h - 0.2, z - 0.15), 2.0, 2.0, 0.0, (0.0, 0.0, 0.85, 0.62), lean=-0.4)


def _bale(c, m, x, z, yaw, y=0.0):
    block(m, (x, y, z), (2.6, 1.3, 1.4), {'side': (FA('fam_pighay1'), FULLR), 'left': (FA('fam_pighay3'), FULLR),
                                          'right': (FA('fam_pighay3'), FULLR), 'top': (FA('fam_pighay1'), FULLR)},
          yaw=yaw, coll=y < 0.5)


def _fam_props(c, m):
    for s in (-1, 1):
        for k, z in enumerate(flank(c, 5.0, 1.5)):
            if not clear_of_posts(c, z, 1.0):
                continue
            x = c.out(s, 1.4 + c.rnd.uniform(0, 1.0))
            if k % 3 == 0:
                _sunflower(c, m, x, z, c.rnd.uniform(3.0, 4.2))
            elif k % 3 == 1:
                plant(m, FA('fam_wheatwall'), (x, 0.0, z), 2.6, 2.2, (0.0, 0.5, 1.0, 1.0), ang=c.rnd.uniform(0, 3))
            else:
                _bale(c, m, x + s * 0.4, z, c.rnd.uniform(-0.4, 0.4))
                if c.rnd.random() < 0.5:
                    _bale(c, m, x + s * 0.4, z, c.rnd.uniform(-0.3, 0.3), y=1.3)


# ---------------------------------------------------------------- Fairy Godmother's factory: brick, brass and gears
def _fac_post(c, m, x, z, h, big, s):
    if big:
        block(m, (x, -0.2, z), (2.0, h + 3.2, 2.0), {'side': (FE('fge_chimney01'), (0.0, 0.0, 1.0, 1.0))}, coll=True)
        block(m, (x, h + 3.0, z), (2.4, 0.5, 2.4), {'side': (FI('fgi_trims'), (0.0, 0.5, 1.0, 1.0)),
                                                   'top': (FI('fgi_metal'), (0.0, 0.0, 0.4, 0.4))}, bottom=True)
        disc(m, FI('fgi_vent'), (x, h + 1.5, z - 1.03), (0.0, 0.0, -1.0), 0.7, FULLR, n=12)
    else:
        cyl(m, FI('fgi_brass'), x, z, 0.4, -0.2, h, n=8, vrep=3.0, cap=(FI('fgi_metal'), (0.0, 0.0, 0.3, 0.3)), coll='wall')


def _fac_props(c, m):
    for s in (-1, 1):
        x = s * (c.hw + c.ov + 0.35)                          # a brass pipe along the foot (not beside an open span)
        for za, zb in ([(0.6, c.open[0] - 0.4), (c.open[1] + 0.4, c.L - 0.6)] if c.open else [(0.6, c.L - 0.6)]):
            if zb - za > 1.0:
                tube(m, FI('fgi_brass'), (x, 0.45, za), (x, 0.45, zb), 0.3, n=8, vrep=4.0)
        for z in flank(c, 6.0, 3.0, c.L - 3.0):               # gears on the walls
            hz = c.y(z) - c.ch
            if hz > 2.2:
                r = min(1.6, hz * 0.42)
                disc(m, FI('fgi_gear'), (s * (c.hw + 0.05), hz * 0.52 + 0.2, z), (s, 0.0, 0.0), r, FULLR, n=16)
        for z in flank(c, 10.0, 3.0, c.L - 3.0):              # crates
            if clear_of_posts(c, z, 1.2):
                cx = c.out(s, 2.0)
                block(m, (cx, 0.0, z), (1.8, 1.8, 1.8), {'side': (FI('fgi_convey1'), FULLR)}, yaw=c.rnd.uniform(-0.4, 0.4), coll=True)


# ---------------------------------------------------------------- buildings: a shack, a house
class BCtx:
    """A building being built (building()): its theme's spec for the kind (th[kind]); W across its front, L deep, H up
    to the eaves; the door on its front (z = L, the way the piece faces)."""

    def __init__(self, key, th, kind, W, L, H, hide=()):
        self.key, self.th, self.kind = key, th, kind
        self.b = b = th[kind]
        self.W, self.L, self.H = W, L, max(2.5, H)
        self.hw = W / 2
        self.hide = set(hide or ())
        self.rnd = random.Random('%s %s %.2f %.2f %.2f' % (key, kind, W, L, H))
        self.floors = max(1, min(b.get('floors', 1), int(self.H / 3.2)))
        self.fh = self.H / self.floors
        self.flat = b.get('roof_kind') == 'flat'
        self.ov = b.get('ov', 0.7)
        self.rise = 0.0 if self.flat else b.get('pitch', 0.6) * L / 2
        d, fr = b.get('door'), b.get('front')
        self.dw = min(d[2], W - 1.6) if d else 0.0
        self.dh = min(d[3], self.fh - 0.45) if d else 0.0
        self.pw = min(fr[2], W - 0.8) if fr else 0.0
        self.dx = 0.0 if (kind == 'house' or W < 8.0 or fr) else -self.hw * 0.3

    def roof_y(self, z):
        """The roof's height over z (a gable's ridge at z = L / 2)."""
        if self.flat:
            return self.H
        return self.H + self.rise * (1.0 - abs(z - self.L / 2) / (self.L / 2))

    def keep(self):
        """Half the width kept clear in front of the door (the door, or the front's picture)."""
        return (self.pw if self.b.get('front') else self.dw) / 2


def _sides(c):
    """The walls: (name, foot line a -> b (x, z) looking out, u along the walls at a, the outward normal)."""
    hw, L, W = c.hw, c.L, c.W
    return [('front', (-hw, L), (hw, L), 0.0, (0.0, 1.0)), ('right', (hw, L), (hw, 0.0), W, (1.0, 0.0)),
            ('back', (hw, 0.0), (-hw, 0.0), W + L, (0.0, -1.0)), ('left', (-hw, 0.0), (-hw, L), 2 * W + L, (-1.0, 0.0))]


def _lerp2(a, b, t):
    return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)


def _wall(m, sp, a, b, y0, y1, uoff, ybase=0.0, ya1=None, yb1=None):
    """A wall from y0 up to y1 (or a sloped top: ya1 at a, yb1 at b) in the spec sp ({'tex', 'vh', 'urep'[, 'ub', 'vb',
    'stagger']})."""
    vface(m, sp['tex'], a, b, y0, y1 if ya1 is None else ya1, y0, y1 if yb1 is None else yb1, sp['vh'], sp['urep'],
          sp.get('ub', FULL), sp.get('vb', FULL), uoff=uoff, ybase=ybase, stagger=sp.get('stagger', 0.0))


def _band(m, tex, vb, urep, a, b, nrm, y0, y1, out=0.1, uoff=0.0):
    """A band standing out of a wall (a plinth, a string course): its face `out` out from the foot line a -> b, past
    the corners by as much, its top a ledge."""
    ln = math.hypot(b[0] - a[0], b[1] - a[1])
    d = ((b[0] - a[0]) / ln, (b[1] - a[1]) / ln)
    A = (a[0] + (nrm[0] - d[0]) * out, a[1] + (nrm[1] - d[1]) * out)
    B = (b[0] + (nrm[0] + d[0]) * out, b[1] + (nrm[1] + d[1]) * out)
    vface(m, tex, A, B, y0, y1, y0, y1, y1 - y0, urep, vb=vb, uoff=uoff - out, top=True)
    q = [(a[0], y1, a[1]), (b[0], y1, b[1]), (B[0], y1, B[1]), (A[0], y1, A[1])]
    uv = [(0.0, vb[0]), (ln / urep, vb[0]), (ln / urep, vb[0] + 0.04), (0.0, vb[0] + 0.04)]
    q, uv, _ = _outward(q, uv, (a[0], y1 - 1.0, a[1]))
    m.poly(tex, q, uv, ao=[1.0] * 4)


def _yaw_of(d):
    """block()'s yaw that lays its own x along the direction d (x, z)."""
    return math.atan2(-d[1], d[0])


def building(c, m):
    """A shack or a house (th[kind]: 'wall' / 'upper' (floors over the first) / 'gable' specs, 'front' (a picture with
    its door: (tex, region, width)), 'base' (a plinth), 'band' (between floors), 'corner' (posts), 'roof' (tex, tile) and
    'roof_kind' ('flat': a 'parapet'), 'trim', 'eave' (a hanging strip), 'ridge', 'snow', 'door' / 'win' ((tex, region,
    width, height)), 'sill', 'chimney', 'porch' (a list), the theme's 'bitems' round it)."""
    b, hw, L, H, fh = c.b, c.hw, c.L, c.H, c.fh
    wall = b['wall']
    upper = b.get('upper') or wall
    gable = b.get('gable') or upper
    fr = b.get('front')
    for name, a, bb, u0, nrm in _sides(c):
        ln = math.hypot(bb[0] - a[0], bb[1] - a[1])
        for k in range(c.floors):
            sp = wall if k == 0 else upper
            y0, y1 = k * fh, (k + 1) * fh
            if name == 'front' and k == 0 and fr:            # (the picture with its door, the wall either side)
                p0, p1 = c.dx - c.pw / 2 + hw, c.dx + c.pw / 2 + hw
                if p0 > 0.05:
                    _wall(m, sp, a, _lerp2(a, bb, p0 / ln), y0, y1, u0)
                vface(m, fr[0], _lerp2(a, bb, p0 / ln), _lerp2(a, bb, p1 / ln), y0, y1, y0, y1, y1 - y0, c.pw,
                      (fr[1][0], fr[1][2]), (fr[1][1], fr[1][3]))
                if p1 < ln - 0.05:
                    _wall(m, sp, _lerp2(a, bb, p1 / ln), bb, y0, y1, u0 + p1)
            else:
                _wall(m, sp, a, bb, y0, y1, u0, ybase=y0)
        m.walls.append([(a[0], 0.0, a[1]), (bb[0], 0.0, bb[1]), (bb[0], H, bb[1]), (a[0], H, a[1])])
        if name in ('left', 'right') and not c.flat:          # the gables
            mid, yr = _lerp2(a, bb, 0.5), H + c.rise
            _wall(m, gable, a, mid, H, H, u0, ybase=H, ya1=H, yb1=yr)
            _wall(m, gable, mid, bb, H, H, u0 + ln / 2, ybase=H, ya1=yr, yb1=H)
            m.walls.append([(a[0], H, a[1]), (bb[0], H, bb[1]), (mid[0], yr, mid[1])])
    if b.get('base'):
        bs = b['base']
        for name, a, bb, u0, nrm in _sides(c):
            _band(m, bs['tex'], bs['vb'], bs.get('urep', 4.0), a, bb, nrm, 0.0, bs['h'], uoff=u0)
    if b.get('band') and c.floors > 1:
        tex, vb, urep, h = b['band']
        for k in range(1, c.floors):
            for name, a, bb, u0, nrm in _sides(c):
                _band(m, tex, vb, urep, a, bb, nrm, k * fh - h * 0.4, k * fh + h * 0.6, out=0.08, uoff=u0)
    if b.get('corner'):
        tex, reg, r, kind = b['corner']
        for x in (-hw, hw):
            for z in (0.0, L):
                if kind == 'cyl':
                    cyl(m, tex, x, z, r, -0.1, H + 0.05, n=8, ub=(reg[0], reg[2]), vb=(reg[1], reg[3]),
                        vrep=b.get('corner_vrep'), coll='wall')
                else:
                    block(m, (x, -0.1, z), (2 * r, H + 0.15, 2 * r), {'side': (tex, reg)}, coll=True)
    if c.flat:
        _flat_roof(c, m)
    else:
        _gable_roof(c, m)
    _door(c, m)
    _windows(c, m)
    if 'chimney' not in c.hide:
        _chimney(c, m)
    if 'porch' not in c.hide:
        for p in b.get('porch', ()):
            PORCHES[p['kind']](c, m, p)
    if 'props' not in c.hide and c.th.get('bitems'):
        items = c.th['bitems']
        for i, (x, z, s) in enumerate(bspots(c)):
            items[(i + c.rnd.randrange(len(items))) % len(items)](c, m, x, z, s)


def _gable_roof(c, m):
    b, hw, L, H, rise, ov = c.b, c.hw, c.L, c.H, c.rise, c.ov
    tex, tile = b['roof']
    X = hw + b.get('ovx', 0.45)
    zr, yr = L / 2, H + rise
    k = rise / (L / 2)
    th = 0.25
    ttex, tvb, turep = b.get('trim') or (tex, (0.0, 0.2), tile)
    ye = H - k * ov
    for sg in (1, -1):                                        # the front slope, the back one
        ze = zr + sg * (L / 2 + ov)
        sl = math.hypot(L / 2 + ov, rise + k * ov)
        q = [(-X, ye, ze), (X, ye, ze), (X, yr, zr), (-X, yr, zr)]
        uv = [(-X / tile, sl / tile), (X / tile, sl / tile), (X / tile, 0.0), (-X / tile, 0.0)]
        q2, uv2, _ = _outward(q, uv, (0.0, H, zr))
        m.poly(tex, q2, uv2, ao=[1.0] * 4, coll='floor')
        qd, uvd, _ = _outward([(p[0], p[1] - th, p[2]) for p in q], uv, (0.0, yr + 5.0, zr))   # (its underside)
        m.poly(tex, qd, uvd, ao=[0.45] * 4)
        a, bb = ((-X, ze), (X, ze)) if sg > 0 else ((X, ze), (-X, ze))
        vface(m, ttex, a, bb, ye - th, ye, ye - th, ye, th, turep, vb=tvb, top=True)
        for s in (-1, 1):                                     # the verges
            (za, ya), (zb, yb) = sorted([(ze, ye), (zr, yr)], reverse=s > 0)
            vface(m, ttex, (s * X, za), (s * X, zb), ya - th, ya, yb - th, yb, th, turep, vb=tvb, top=True)
        if b.get('eave'):
            etex, ereg, eh, eurep = b['eave']
            zz = ze + sg * 0.03
            strip(m, etex, (-X, zz), (X, zz), ye - th, ye - th, eh, ereg, eurep)
    if b.get('ridge') or b.get('snow'):
        tex2, reg = b.get('snow') or b['ridge']
        tube(m, tex2, (-X - 0.05, yr + 0.05, zr), (X + 0.05, yr + 0.05, zr), 0.45 if b.get('snow') else 0.2, n=8,
             ub=(reg[0], reg[2]), vb=(reg[1], reg[3]))


def _flat_roof(c, m):
    b, hw, L, H = c.b, c.hw, c.L, c.H
    tex, tile = b['roof']
    q = [(-hw, H, 0.0), (hw, H, 0.0), (hw, H, L), (-hw, H, L)]
    q, uv, _ = _outward(q, [(p[0] / tile, p[2] / tile) for p in q], (0.0, H - 1.0, L / 2))
    m.poly(tex, q, uv, ao=[0.85] * 4, coll='floor')
    ptex, pvb, purep, ph = b['parapet']
    for name, a, bb, u0, nrm in _sides(c):
        ln = math.hypot(bb[0] - a[0], bb[1] - a[1])
        d = ((bb[0] - a[0]) / ln, (bb[1] - a[1]) / ln)
        vface(m, ptex, a, bb, H, H + ph, H, H + ph, ph, purep, vb=pvb, uoff=u0, top=True, coll='wall')
        ai, bi = (a[0] - nrm[0] * 0.5, a[1] - nrm[1] * 0.5), (bb[0] - nrm[0] * 0.5, bb[1] - nrm[1] * 0.5)
        vface(m, ptex, bi, ai, H, H + ph, H, H + ph, ph, purep, vb=pvb, top=True)
        q = [(a[0], H + ph, a[1]), (bb[0], H + ph, bb[1]), (bi[0], H + ph, bi[1]), (ai[0], H + ph, ai[1])]
        q, uv, _ = _outward(q, [(0.0, pvb[0]), (ln / purep, pvb[0]), (ln / purep, pvb[0] + 0.1), (0.0, pvb[0] + 0.1)],
                            (a[0], H, a[1]))
        m.poly(ptex, q, uv, ao=[1.0] * 4)
        n = max(1, int(ln / 2.4))                             # merlons
        for i in range(n):
            p = _lerp2(a, bb, (i + 0.5) / n)
            block(m, (p[0] - nrm[0] * 0.25, H + ph, p[1] - nrm[1] * 0.25), (1.1, 0.7, 0.5),
                  {'side': (ptex, (0.0, pvb[0], 0.3, pvb[1]))}, yaw=_yaw_of(d))


def _door(c, m):
    d = c.b.get('door')
    if not d or c.b.get('front'):
        return
    z = c.L + (0.14 if c.b.get('base') else 0.04)
    x0, x1 = c.dx - c.dw / 2, c.dx + c.dw / 2
    m.poly(d[0], [(x0, 0.0, z), (x1, 0.0, z), (x1, c.dh, z), (x0, c.dh, z)], quad_uv(d[1]), ao=[0.75, 0.75, 1.0, 1.0])


def _windows(c, m):
    w = c.b.get('win')
    if not w:
        return
    tex, reg, ww, wh = w
    wh = min(wh, c.fh - 1.3)
    if wh < 0.8:
        return
    gap = c.b.get('win_gap', 2.2)
    for name, a, bb, u0, nrm in _sides(c):
        ln = math.hypot(bb[0] - a[0], bb[1] - a[1])
        d = ((bb[0] - a[0]) / ln, (bb[1] - a[1]) / ln)
        n = int((ln - 1.2) // (ww + gap))
        for k in range(c.floors):
            y0 = k * c.fh + max(0.9 if k == 0 else 0.6, (c.fh - wh) * 0.55)
            y0 = min(y0, (k + 1) * c.fh - 0.3 - wh)
            for i in range(n):
                t = ln * (i + 0.5) / n
                if name == 'front' and k == 0 and abs(-c.hw + t - c.dx) < c.keep() + ww / 2 + 0.4:
                    continue
                p = _lerp2(a, bb, t / ln)
                ca = (p[0] - d[0] * ww / 2 + nrm[0] * 0.05, p[1] - d[1] * ww / 2 + nrm[1] * 0.05)
                cb = (p[0] + d[0] * ww / 2 + nrm[0] * 0.05, p[1] + d[1] * ww / 2 + nrm[1] * 0.05)
                m.poly(tex, [(ca[0], y0, ca[1]), (cb[0], y0, cb[1]), (cb[0], y0 + wh, cb[1]), (ca[0], y0 + wh, ca[1])],
                       quad_uv(reg), ao=[0.85, 0.85, 1.0, 1.0])
                if c.b.get('sill'):
                    block(m, (p[0] + nrm[0] * 0.15, y0 - 0.2, p[1] + nrm[1] * 0.15), (ww + 0.3, 0.2, 0.3),
                          {'side': c.b['sill']}, yaw=_yaw_of(d))


def _chimney(c, m):
    ch = c.b.get('chimney')
    if not ch:
        return
    kind, tex, reg = ch.get('kind', 'block'), ch['tex'], ch.get('reg', FULLR)
    hw, L = c.hw, c.L
    top = c.H + c.rise + ch.get('up', 1.3)
    if kind == 'stack':                                       # a factory's stack beside it, from the ground
        x, z, w = hw + 1.6, L * 0.3, ch.get('w', 2.4)
        h = c.H + c.rise + ch.get('up', 7.0)
        block(m, (x, -0.2, z), (w, h + 0.2, w), {'side': (tex, reg)}, coll=True)
        if ch.get('cap'):
            block(m, (x, h, z), (w + 0.5, 0.6, w + 0.5), {'side': ch['cap'], 'top': ch.get('top', ch['cap'])}, bottom=True)
        return
    x, z = (hw * 0.6, L * 0.25) if c.flat else (hw * 0.5, L * 0.3)
    y0 = c.roof_y(z) - 0.4
    if kind == 'brazier':                                     # (a flat roof: a brazier on it)
        cyl(m, tex, x, z, 0.35, c.H, c.H + 1.2, n=8, r1=0.8, ub=(0.0, 0.5), vb=(0.0, 1.0), cap=(tex, (0.55, 0.55, 0.95, 0.95)))
        return
    if kind == 'pipe':
        r = ch.get('r', 0.35)
        cyl(m, tex, x, z, r, y0, top, n=8, ub=(reg[0], reg[2]), vb=(reg[1], reg[3]), coll='wall')
        cyl(m, tex, x, z, r * 1.7, top, top + 0.55, n=8, r1=0.05, ub=(reg[0], reg[2]), vb=(reg[1], reg[3]))
        return
    w = ch.get('w', 1.3)
    block(m, (x, y0, z), (w, top - y0, w), {'side': (tex, reg)}, coll=True)
    cap = ch.get('cap') or (tex, reg)
    block(m, (x, top, z), (w + 0.35, 0.3, w + 0.35), {'side': cap, 'top': cap}, bottom=True)


def _porch_canopy(c, m, p):
    """A lean-to over the door on two posts."""
    tex, tile = p.get('roof') or c.b['roof']
    ptex, preg, pr = p['post']
    x, w, d = c.dx, max(c.dw, c.keep() * 2) + 1.8, p.get('d', 1.9)
    yi = min(c.dh + 0.9, c.fh - 0.2, c.H - 0.2)
    yo = yi - 0.6
    z0, z1 = c.L + 0.05, c.L + d
    q = [(x - w / 2, yi, z0), (x + w / 2, yi, z0), (x + w / 2, yo, z1), (x - w / 2, yo, z1)]
    uv = [(p_[0] / tile, (p_[2] - z0) / tile) for p_ in q]
    q2, uv2, _ = _outward(q, uv, (x, yo - 2.0, (z0 + z1) / 2))
    m.poly(tex, q2, uv2, ao=[1.0] * 4)
    qd, uvd, _ = _outward([(p_[0], p_[1] - 0.15, p_[2]) for p_ in q], uv, (x, yi + 2.0, (z0 + z1) / 2))
    m.poly(tex, qd, uvd, ao=[0.5] * 4)
    vface(m, tex, (x - w / 2, z1), (x + w / 2, z1), yo - 0.15, yo, yo - 0.15, yo, 0.15, tile, vb=(0.0, 0.1), top=True)
    for s in (-1, 1):
        px, pz = x + s * (w / 2 - pr - 0.05), z1 - pr - 0.05
        if p.get('round', True):
            cyl(m, ptex, px, pz, pr, -0.1, yo - 0.1, n=6, ub=(preg[0], preg[2]), vb=(preg[1], preg[3]), coll='wall')
        else:
            block(m, (px, -0.1, pz), (2 * pr, yo, 2 * pr), {'side': (ptex, preg)}, coll=True)


def _porch_awning(c, m, p):
    """A striped awning (over the door, or 'wide': along the whole front)."""
    tex = p['tex']
    x, w = (0.0, c.W - 0.6) if p.get('wide') else (c.dx, c.dw + 1.4)
    yi = min(c.dh + 1.0, c.fh - 0.2)
    yo, z0, z1 = yi - 0.9, c.L + 0.05, c.L + 1.8
    q = [(x - w / 2, yi, z0), (x + w / 2, yi, z0), (x + w / 2, yo, z1), (x - w / 2, yo, z1)]
    uv = [(0.0, 0.0), (w / 2.5, 0.0), (w / 2.5, 0.72), (0.0, 0.72)]
    q, uv, _ = _outward(q, uv, (x, yo - 2.0, (z0 + z1) / 2))
    m.poly(tex, q, uv, two=True, ao=[1.0] * 4)
    strip(m, tex, (x - w / 2, z1), (x + w / 2, z1), yo, yo, 0.5, (0.0, 0.72, 1.0, 1.0), 2.5)


def _porch_steps(c, m, p):
    tex, reg = p['tex']
    w = max(c.dw, c.keep() * 2) + 1.0
    z = c.L + (0.1 if c.b.get('base') else 0.0)
    block(m, (c.dx, 0.0, z + 0.6), (w + 0.6, 0.22, 1.2), {'side': (tex, reg)})
    block(m, (c.dx, 0.0, z + 0.3), (w, 0.44, 0.6), {'side': (tex, reg)})


def _porch_sign(c, m, p):
    """A sign hanging off a bracket beside the door."""
    tex, reg = p['tex']
    w, h = p.get('w', 2.4), p.get('h', 2.4)
    x = c.dx + c.keep() + 1.1
    if x + 0.3 > c.hw:
        x = c.dx - c.keep() - 1.1
    y = min(c.dh + 1.0, c.fh - 0.3) if c.floors == 1 else c.fh - 0.4
    tube(m, p.get('bracket', tex), (x, y, c.L), (x, y, c.L + w + 0.5), 0.07, n=5)
    card(m, tex, (x, y - 0.1 - h, c.L + 0.35 + w / 2), w, h, math.pi / 2, reg)


def _porch_lollipops(c, m, p):
    for s in (-1, 1):
        x, z = c.dx + s * (c.keep() + 0.9), c.L + 0.7
        cyl(m, FO('for_candpill'), x, z, 0.18, -0.1, 2.4, n=6, vrep=2.4, coll='wall')
        disc(m, FO('for_lollipop'), (x, 3.1, z), (0.0, 0.0, 1.0), 0.8, FULLR, n=14, two=True)


PORCHES = {'canopy': _porch_canopy, 'awning': _porch_awning, 'steps': _porch_steps, 'sign': _porch_sign,
           'lollipops': _porch_lollipops}


def bspots(c):
    """Spots round a building for its dressing: (x, z, side): beside it (side -1 / 1), behind it and at the front's
    corners (0) clear of the door."""
    hw, L = c.hw, c.L
    out = [(s * (hw + 1.5), L * f, s) for s in (-1, 1) for f in (0.25, 0.72)]
    out += [(hw * f, -1.6, 0) for f in (-0.5, 0.5)]
    for s in (-1, 1):
        x = s * (hw - 1.0)
        if abs(x - c.dx) > c.keep() + 2.2:
            out.append((x, L + 1.6, 0))
    return out


def _it_plant(tex, regs, w, h):
    return lambda c, m, x, z, s: plant(m, tex, (x, 0.0, z), w, h, c.rnd.choice(regs), ang=c.rnd.uniform(0, 3))


def _it_log(tex, end, r=0.42, ln=4.0, reg=FULL):
    def f(c, m, x, z, s):
        a, b = ((x, r, z - ln / 2), (x, r, z + ln / 2)) if s else ((x - ln / 2, r, z), (x + ln / 2, r, z))
        tube(m, tex, a, b, r, n=7, ub=reg, vrep=6.0, ends=(end[0], end[1]), coll='wall')
    return f


def _it_crate(tex, reg=FULLR, size=1.8):
    def f(c, m, x, z, s):
        block(m, (x, 0.0, z), (size, size, size), {'side': (tex, reg)}, yaw=c.rnd.uniform(-0.4, 0.4), coll=True)
        if c.rnd.random() < 0.5:
            block(m, (x + c.rnd.uniform(-0.2, 0.2), size, z), (size * 0.7, size * 0.7, size * 0.7), {'side': (tex, reg)},
                  yaw=c.rnd.uniform(-0.6, 0.6))
    return f


def _it_heap(tex, tile, rr=(1.0, 1.8), hf=0.6, jit=0.0, coll=False):
    def f(c, m, x, z, s):
        r = c.rnd.uniform(*rr)
        mound(m, tex, x + s * 0.4 * r, z, r, r * c.rnd.uniform(0.8, 1.2), r * hf, tile, y0=-0.05, n=10, rings=3,
              seed=c.rnd.random(), jit=jit, coll=coll)
    return f


def _it_pot(c, m, x, z, s):                                   # (Fiona's Castle: a topiary in a pot)
    block(m, (x, 0.0, z), (1.3, 0.9, 1.3), {'side': (FC('fcs_column'), (0.0, 0.0, 0.5, 0.5))}, coll=True)
    plant(m, FC('fcs_shrub_tall'), (x, 0.8, z), 2.0, 3.8, FULLR)


def _it_planter(c, m, x, z, s):                               # (Downtown: a planter with a yellow bush)
    block(m, (x, 0.0, z), (2.0, 1.1, 2.0), {'side': (DT('dnt_building4_02'), (0.0, 0.0, 1.0, 0.6)),
                                           'top': (DT('dnt_footpath1'), (0.0, 0.0, 0.5, 0.5))}, coll=True)
    plant(m, DT('sub_bush_yellow'), (x, 1.0, z), 2.6, 2.0, (0.0, 0.0, 1.0, 0.5))


def _it_logpile(tex, end_regs, bark):
    def f(c, m, x, z, s):
        along = s != 0
        for k, (dx, y) in enumerate(((-0.45, 0.45), (0.45, 0.45), (0.0, 1.22))):
            if along:
                a, b = (x + dx, y, z - 1.8), (x + dx, y, z + 1.8)
            else:
                a, b = (x - 1.8, y, z + dx), (x + 1.8, y, z + dx)
            tube(m, tex, a, b, 0.45, n=7, ub=bark, vb=(0.0, 1.0), ends=(tex, end_regs[k % len(end_regs)]),
                 coll='wall' if k < 2 else None)
    return f


# ---------------------------------------------------------------- the themes
SUBURBS = {
    'name': 'Suburbs', 'deck': (PK.PAVING, 12.0, 12.0, False),
    'cope': {'top': (PK.STONE, PK.COPE_V, PK.REPEAT), 'face': (PK.STONE, PK.COPE_V, PK.REPEAT), 'w': 1.0, 'h': 0.55, 'ov': 0.25},
    'skirt': {'tex': PK.STONE, 'vb': PK.BLOCK_V, 'vh': 6.0, 'urep': PK.REPEAT},
    'drop': {'tex': PK.PANEL, 'vb': PK.BLOCK_V, 'urep': 8.0, 'fit': True},
    'rail': (PK.IRON, (0.0, 1.0), 4.6, 2.3, 0.45), 'post': _sub_post, 'post_r': 1.5, 'props': _sub_props,
}
SWAMP = {
    'name': 'Swamp', 'deck': (SW('swa_wdplnks'), 4.0, 8.0, True),
    'cope': {'top': (SW('swa_wdpols'), (0.05, 0.9), 6.0), 'face': (SW('swa_wdpols'), (0.05, 0.95), 6.0), 'w': 0.8, 'h': 0.6, 'ov': 0.2},
    'skirt': {'tex': SW('swa_wdplnks'), 'vh': 8.0, 'urep': 4.0},
    'rail': rope_rail(SW('swa_log'), FULLR, SW('swa_log'), FULLR, post_r=0.3, h=1.6, ropes=(1.45,), rope_r=0.24, sag=0.0,
                      step=4.0, inset=0.5),
    'post': _swa_post, 'post_r': 0.75, 'props': _swa_props,
    'by_kind': {'bump': {'deck': (SW('swa_genmud'), 8.0, 8.0, False),
                         'cope': {'top': (SW('swa_edggrass'), (0.0, 1.0), 6.0), 'face': (SW('swa_edggrass'), (0.0, 1.0), 6.0),
                                  'w': 1.2, 'h': 0.5, 'ov': 0.3},
                         'skirt': {'tex': SW('swa_genmud'), 'vh': 6.0, 'urep': 6.0}, 'post': None}},
}
FOREST = {
    'name': 'Forest', 'deck': (FO('for_parapetground'), 8.0, 8.0, False),
    'cope': {'top': (FO('for_candpill'), (0.12, 0.5), 3.0), 'face': (FO('for_candpill'), (0.12, 0.5), 3.0), 'w': 1.0, 'h': 0.6, 'ov': 0.3},
    'skirt': {'tex': FO('for_candwall'), 'vh': 5.0, 'urep': 5.0},
    'drop': {'tex': FO('for_candwall'), 'vh': 5.0, 'urep': 5.0},
    'rail': (FO('for_fence'), (0.0, 1.0), 5.0, 1.3, 0.5), 'post': _for_post, 'post_r': 0.55, 'props': _for_props,
}
HAUNTED = {
    'name': 'Haunted Woods', 'deck': (HW('hwd_cobgrnd'), 8.0, 8.0, False),
    'cope': {'top': (HW('hwd_detwll'), (0.05, 0.55), 6.0), 'face': (HW('hwd_detwll'), (0.6, 0.98), 6.0), 'w': 1.0, 'h': 0.7, 'ov': 0.3},
    'skirt': {'tex': HW('hwd_genwll'), 'ub': (0.0, 0.86), 'vh': 7.0, 'urep': 7.0},
    'drop': {'tex': HW('hwd_tmbs1'), 'urep': 6.0, 'fit': True},
    'rail': (HW('hwd_smlfnce'), (0.0, 1.0), 2.2, 2.0, 0.5), 'post': _hwd_post, 'post_r': 0.9, 'props': _hwd_props,
}
DOWNTOWN = {
    'name': 'Downtown', 'deck': (DT('dnt_paving1'), 10.0, 10.0, False),
    'cope': {'top': (DT('dnt_footpath1'), (0.0, 0.25), 2.5), 'face': (DT('dnt_building2_trim1'), (0.45, 1.0), 3.0), 'w': 1.0, 'h': 0.8, 'ov': 0.25},
    'skirt': {'tex': DT('dnt_building4_01'), 'vh': 4.0, 'urep': 4.0},
    'drop': {'tex': DT('dnt_decal01'), 'urep': 4.0, 'fit': True},
    'post': _dnt_post, 'post_r': 0.35, 'post_up': 0.0, 'foot_h': 1.2, 'props': _dnt_props,
}
CASTLE = {
    'name': "Fiona's Castle", 'deck': (FC('fcs_paving1'), 10.0, 10.0, False),
    'cope': {'top': (FC('fcs_paving1'), (0.0, 0.3), 3.0), 'face': (FC('fcs_building4_11'), (0.48, 1.0), 3.0), 'w': 1.0, 'h': 0.8, 'ov': 0.3},
    'skirt': {'tex': FC('fcs_building4_01'), 'vh': 4.0, 'urep': 4.0},
    'drop': {'tex': FC('fcs_building4_05'), 'urep': 5.0, 'fit': True},
    'rail': (FC('fcs_building4_10'), (0.0, 0.42), 3.0, 1.5, 0.5), 'post': _fcs_post, 'post_r': 0.85, 'props': _fcs_props,
}
MOUNTAIN = {
    'name': 'Mountain Pass', 'deck': (MP('mps_pav'), 8.0, 8.0, False),
    'cope': {'top': (MP('mps_snow'), (0.0, 1.0), 6.0), 'face': (MP('mps_snow'), (0.0, 0.5), 6.0), 'w': 1.2, 'h': 0.7, 'ov': 0.45},
    'skirt': {'tex': MP('mps_castlewall'), 'vh': 6.0, 'urep': 6.0},
    'post': _mps_post, 'post_r': 0.6, 'props': _mps_props,
    'by_kind': {'bump': {'deck': (MP('mps_snow'), 10.0, 10.0, False), 'skirt': {'tex': MP('mps_snow'), 'vh': 8.0, 'urep': 8.0},
                         'post': None}},
}
DRAGONCASTLE = {
    'name': "Dragon's Castle", 'deck': (DC('dca_wodbr'), 6.0, 6.0, False),
    'cope': {'top': (DC('dca_pav'), (0.0, 0.3), 4.0), 'face': (DC('dca_walltrims'), (0.4, 0.66), 6.0), 'w': 1.0, 'h': 0.7, 'ov': 0.3},
    'skirt': {'tex': DC('dca_castlewall'), 'vh': 6.0, 'urep': 6.0},
    'drop': {'tex': DC('dca_parapet'), 'vh': 6.0, 'urep': 6.0},
    'rail': rope_rail(DC('dca_wodbr'), (0.1, 0.1, 0.3, 0.9), DC('dca_rope'), FULLR, post_r=0.2, h=1.8, step=3.6, inset=0.4,
                      post_round=False),
    'post': _dca_post, 'post_r': 1.2, 'props': _dca_props,
}
DRAGONLAIR = {
    'name': "Dragon's Lair", 'deck': (DL('dl_pav1'), 10.0, 10.0, False),
    'cope': {'top': (DL('dl_walltrims'), (0.0, 0.4), 6.0), 'face': (DL('dl_walltrims'), (0.42, 0.68), 6.0), 'w': 1.0, 'h': 0.7, 'ov': 0.3},
    'skirt': {'tex': DL('dl_stone'), 'vh': 6.0, 'urep': 6.0},
    'drop': {'tex': DL('dl_parapet'), 'vh': 6.0, 'urep': 6.0},
    'rail': (DL('dl_rail'), (0.0, 0.45), 3.4, 1.6, 0.5), 'post': _dl_post, 'post_r': 0.9, 'props': _dl_props,
    'by_kind': {'bump': {'deck': (DL('dl_coins1'), 6.0, 6.0, False),
                         'cope': {'top': (DL('dl_coins1'), (0.0, 0.5), 6.0), 'face': (DL('dl_coins1'), (0.0, 0.3), 6.0), 'w': 1.0, 'h': 0.6, 'ov': 0.3},
                         'skirt': {'tex': DL('dl_coins1'), 'vh': 6.0, 'urep': 6.0}, 'post': None}},
}
FARMLAND = {
    'name': 'Farmland', 'deck': (FA('fam_woodwal'), 6.0, 6.0, True),
    'cope': {'top': (FA('fam_pighay1'), (0.0, 1.0), 3.0), 'face': (FA('fam_pighay1'), (0.0, 1.0), 3.0), 'w': 1.2, 'h': 1.0, 'ov': 0.35},
    'skirt': {'tex': FA('fam_pighay1'), 'vh': 1.5, 'urep': 3.0, 'stagger': 0.5},
    'rail': (FA('fam_fence'), (0.0, 1.0), 4.0, 1.4, 0.55), 'post': _fam_post, 'post_r': 0.45, 'post_up': 2.6, 'props': _fam_props,
    'by_kind': {'bump': {'deck': (FA('fam_pighay1'), 3.0, 3.0, False), 'post': None}},
}
FACTORY = {
    'name': 'Factory', 'deck': (FE('fge_ramp'), 6.0, 6.0, False),
    'cope': {'top': (FI('fgi_trims'), (0.0, 0.5), 4.0), 'face': (FI('fgi_trims'), (0.5, 1.0), 4.0), 'w': 0.9, 'h': 0.6, 'ov': 0.25},
    'skirt': {'tex': FE('fge_chimney01'), 'vh': 3.0, 'urep': 3.0},
    'drop': {'tex': FI('fgi_walltrms'), 'ub': (0.0, 0.62), 'urep': 3.0, 'fit': True},
    'rail': (FI('fgi_rail'), (0.0, 0.66), 3.2, 1.6, 0.5), 'post': _fac_post, 'post_r': 1.0, 'post_up': 0.5, 'props': _fac_props,
}

# ---------------------------------------------------------------- bridges, shacks and houses (user 2026-12-05)
def _w(tex, vh=4.0, urep=4.0, **k):
    return dict(tex=tex, vh=vh, urep=urep, **k)


SUBURBS.update({
    'bridge': {'ring': (PK.STONE, PK.COPE_V, PK.REPEAT), 'soffit': (PK.STONE, 6.0)},
    'house': {'floors': 2, 'wall': _w(SU('sub_building4_01')), 'base': {'tex': PK.STONE, 'vb': PK.COPE_V, 'h': 0.7, 'urep': PK.REPEAT},
              'band': (PK.STONE, PK.COPE_V, PK.REPEAT, 0.4), 'roof': (SU('sub_roof_01'), 4.0), 'trim': (PK.STONE, PK.COPE_V, PK.REPEAT),
              'door': (SU('sub_door03'), FULLR, 2.4, 3.6), 'win': (SU('sub_window03'), (0.203, 0.031, 0.797, 1.0), 1.5, 2.2),
              'sill': (PK.STONE, (0.0, 0.03, 0.3, 0.26)),
              'chimney': {'tex': SU('sub_building1_01'), 'cap': (PK.STONE, (0.0, 0.03, 0.5, 0.26))},
              'porch': [{'kind': 'steps', 'tex': (PK.STONE, (0.0, 0.03, 0.5, 0.26))},
                        {'kind': 'canopy', 'post': (PK.PILLAR, FULLR, 0.22), 'round': False}]},
    'shack': {'wall': _w(SU('sub_building1_01'), urep=2.0), 'roof': (SU('sub_roof_02'), 4.0),
              'door': (SU('sub_woodarcdoor'), FULLR, 2.4, 2.8), 'win': (SU('sub_window01'), (0.125, 0.008, 0.875, 1.0), 1.1, 1.8),
              'corner': (PK.PILLAR, FULLR, 0.3, 'block'), 'chimney': {'tex': SU('sub_building1_01'), 'w': 0.9},
              'porch': [{'kind': 'canopy', 'post': (SU('sub_wodpil'), FULLR, 0.18)}]},
    'bitems': [lambda c, m, x, z, s: PK.shrub(m, x, 0.0, z, 1.4, 2.4), lambda c, m, x, z, s: PK.planter(m, x, z, 1.1, 1.5)],
})
SWAMP.update({
    'bridge': {'arch': False, 'fascia': (SW('swa_wdpols'), (0.05, 0.95), 6.0), 'soffit': (SW('swa_wdplnks'), 4.0),
               'beams': (SW('swa_log'), FULLR, 0.45), 'piles': (SW('swa_log'), FULLR, 0.55), 'slab': 0.7},
    'house': {'floors': 2, 'wall': _w(SW('swa_shoehouse_1'), urep=3.0, ub=(0.0, 0.5), vb=(0.27, 1.0)),
              'front': (SW('swa_shoehouse_2'), (0.0, 0.2, 1.0, 1.0), 6.0),
              'win': (SW('swa_shoehouse_1'), (0.52, 0.3, 0.98, 1.0), 1.8, 2.3), 'roof': (SW('swa_gengrass'), 5.0),
              'trim': (SW('swa_wdpols'), (0.05, 0.95), 4.0), 'eave': (SW('swa_moss'), (0.0, 0.0, 1.0, 0.8), 1.3, 2.4),
              'corner': (SW('swa_log'), FULLR, 0.45, 'cyl'), 'band': (SW('swa_wdpols'), (0.05, 0.95), 4.0, 0.35),
              'chimney': {'kind': 'pipe', 'tex': SW('swa_wodpipe'), 'r': 0.5},
              'porch': [{'kind': 'steps', 'tex': (SW('swa_wdplnks'), FULLR)}]},
    'shack': {'wall': _w(SW('swa_shkhouse')), 'roof': (SW('swa_wdplnks'), 4.0), 'trim': (SW('swa_wdpols'), (0.05, 0.95), 4.0),
              'door': (SW('outhouse'), FULLR, 2.2, 3.2), 'corner': (SW('swa_log'), FULLR, 0.35, 'cyl'),
              'eave': (SW('swa_moss'), (0.0, 0.0, 1.0, 0.8), 1.0, 2.4), 'chimney': {'kind': 'pipe', 'tex': SW('swa_wodpipe'), 'r': 0.4},
              'porch': [{'kind': 'canopy', 'post': (SW('swa_log'), FULLR, 0.2)}]},
    'bitems': [_it_plant(SW('swa_plants2'), [(0.0, 0.0, 0.36, 0.62), (0.36, 0.0, 0.66, 0.62)], 2.6, 2.6),
               _it_plant(SW('swa_bush_green'), [(0.0, 0.0, 1.0, 0.5)], 3.6, 2.3),
               _it_log(SW('swa_log'), (SW('swa_logend'), FULLR))],
})
FOREST.update({
    'bridge': {'ring': (FO('for_candpill'), (0.12, 0.5), 3.0), 'soffit': (FO('for_candwall'), 5.0)},
    'house': {'floors': 2, 'wall': _w(FO('for_candwall')), 'roof': (FO('for_candroof'), 2.5), 'trim': (FO('for_candtrim1'), (0.0, 0.5), 2.0),
              'door': (FO('for_canddoor'), FULLR, 2.2, 3.4), 'win': (FO('for_candwindow'), (0.055, 0.008, 0.945, 0.984), 2.0, 2.2),
              'eave': (FO('for_candtrim1'), (0.0, 0.55, 1.0, 1.0), 0.7, 2.0), 'corner': (FO('for_candpill'), FULLR, 0.45, 'cyl'),
              'corner_vrep': 2.4, 'band': (FO('for_candtrim1'), (0.0, 0.5), 2.0, 0.45),
              'chimney': {'tex': FO('for_candpill')}, 'porch': [{'kind': 'lollipops'}]},
    'shack': {'wall': _w(FO('for_woodwal')), 'front': (FO('for_shk1'), FULLR, 6.5), 'roof': (FO('for_woodroof'), 4.0),
              'win': (FO('for_shk2'), (0.55, 0.28, 0.95, 0.62), 1.6, 1.5), 'chimney': {'tex': FO('for_castlewall'), 'w': 1.1},
              'porch': [{'kind': 'steps', 'tex': (FO('for_woodwal'), (0.0, 0.0, 1.0, 0.3))}]},
    'bitems': [_it_plant(FO('for_plants'), [(0.0, 0.0, 0.36, 0.62)], 2.4, 2.4),
               _it_logpile(FO('for_logs'), [(0.0, 0.0, 0.5, 0.333), (0.0, 0.333, 0.5, 0.666), (0.0, 0.666, 0.5, 1.0)], (0.5, 1.0))],
})
HAUNTED.update({
    'bridge': {'ring': (HW('hwd_detwll'), (0.6, 0.98), 6.0), 'soffit': (HW('hwd_genwll'), 7.0)},
    'house': {'floors': 2, 'wall': _w(HW('hwd_pawal')), 'upper': _w(HW('hwd_wodwl'), urep=2.0), 'front': (HW('hwd_padr'), FULLR, 6.0),
              'win': (HW('hwd_pawin'), FULLR, 2.6, 1.6), 'roof': (HW('hwd_parof'), 4.0), 'trim': (HW('hwd_detwll'), (0.6, 0.98), 6.0),
              'band': (HW('hwd_detwll'), (0.6, 0.98), 6.0, 0.5),
              'chimney': {'tex': HW('hwd_pawal'), 'cap': (HW('hwd_detwll'), (0.0, 0.62, 0.5, 0.95))},
              'porch': [{'kind': 'sign', 'tex': (HW('hwd_pasgn'), (0.031, 0.023, 0.969, 0.969)), 'bracket': HW('hwd_wodpil')}]},
    'shack': {'wall': _w(HW('hwd_wodwl'), urep=2.0), 'roof': (HW('hwd_rfshin'), 4.0), 'door': (HW('hwd_padr'), (0.62, 0.0, 0.98, 1.0), 1.8, 3.2),
              'win': (HW('hwd_pawin'), FULLR, 1.8, 1.1), 'corner': (HW('hwd_wodpil'), FULLR, 0.3, 'block'),
              'chimney': {'tex': HW('hwd_pawal'), 'w': 1.0}, 'porch': [{'kind': 'canopy', 'post': (HW('hwd_wodpil'), FULLR, 0.2)}]},
    'bitems': [lambda c, m, x, z, s: _grave(c, m, x, z, c.rnd.uniform(-0.3, 0.3) + (math.pi if s < 0 else 0.0)),
               _it_plant(HW('hwd_sca_brnch'), [FULLR], 3.0, 3.4)],
})
DOWNTOWN.update({
    'bridge': {'ring': (DT('dnt_building2_trim1'), (0.45, 1.0), 3.0), 'soffit': (DT('dnt_building4_01'), 4.0)},
    'house': {'floors': 2, 'wall': _w(DT('dnt_building4_01')), 'base': {'tex': DT('dnt_building4_03'), 'vb': (0.0, 0.5), 'h': 0.8},
              'band': (DT('dnt_building2_trim1'), (0.45, 1.0), 3.0, 0.5), 'roof': (DT('dnt_roof_01'), 4.0),
              'trim': (DT('dnt_footpath1'), (0.0, 0.25), 2.5), 'door': (DT('dnt_door02'), (0.0, 0.016, 1.0, 1.0), 2.4, 3.6),
              'win': (DT('dnt_window05'), (0.156, 0.031, 0.828, 1.0), 1.6, 2.2), 'chimney': {'tex': DT('dnt_building4_03')},
              'porch': [{'kind': 'awning', 'tex': DT('dnt_awnings4')}]},
    'shack': {'wall': _w(DT('dnt_building1_01'), urep=2.0), 'roof': (DT('dnt_roof_02'), 4.0), 'door': (DT('dnt_door13'), FULLR, 2.2, 3.2),
              'win': (DT('dnt_window03'), (0.203, 0.031, 0.797, 1.0), 1.4, 1.9), 'corner': (DT('dnt_building4_03'), FULLR, 0.3, 'block'),
              'chimney': {'tex': DT('dnt_building4_03'), 'w': 1.0}, 'porch': [{'kind': 'awning', 'tex': DT('dnt_awnings4'), 'wide': True}]},
    'bitems': [_it_planter, _it_plant(DT('sub_bush_yellow'), [(0.0, 0.0, 1.0, 0.5)], 2.8, 2.2)],
})
CASTLE.update({
    'bridge': {'ring': (FC('fcs_building4_11'), (0.48, 1.0), 3.0), 'soffit': (FC('fcs_building4_02'), 4.0)},
    'house': {'floors': 2, 'wall': _w(FC('fcs_building4_02')), 'corner': (FC('fcs_building4_03'), FULLR, 0.45, 'block'),
              'band': (FC('fcs_building4_11'), (0.48, 1.0), 3.0, 0.5), 'roof': (FC('fcs_roof_01'), 4.0), 'trim': (FC('fcs_paving1'), (0.0, 0.3), 3.0),
              'door': (FC('fcs_doors'), (0.0, 0.006, 0.5, 0.5), 2.6, 3.8), 'win': (FC('fcs_windows'), (0.004, 0.025, 0.496, 0.457), 1.8, 2.6),
              'chimney': {'tex': FC('fcs_building4_03')}, 'porch': [{'kind': 'steps', 'tex': (FC('fcs_stairs'), (0.0, 0.0, 1.0, 0.5))}]},
    'shack': {'wall': _w(FC('fcs_building4_03')), 'roof': (FC('fcs_roof_01'), 4.0), 'door': (FC('fcs_doors'), (0.625, 0.318, 0.875, 0.562), 1.8, 3.0),
              'win': (FC('fcs_windows'), (0.379, 0.5, 0.621, 0.748), 1.2, 1.9), 'chimney': {'tex': FC('fcs_building4_02'), 'w': 1.0},
              'porch': [{'kind': 'canopy', 'post': (FC('fcs_column'), (0.0, 0.0, 0.5, 0.5), 0.22)}]},
    'bitems': [_it_pot],
})
MOUNTAIN.update({
    'bridge': {'ring': (MP('mps_wall'), FULL, 4.0), 'soffit': (MP('mps_castlewall'), 6.0)},
    'house': {'floors': 2, 'wall': _w(MP('mps_castlewall')), 'upper': _w(MP('mps_shk3')), 'front': (MP('mps_shk2'), FULLR, 5.0),
              'win': (MP('mps_shk2'), (0.6, 0.33, 0.92, 0.62), 1.6, 1.4), 'roof': (MP('mps_rfshin'), 4.0),
              'eave': (MP('mps_icicles'), (0.0, 0.0, 1.0, 0.55), 1.1, 2.6), 'snow': (MP('mps_snow'), FULLR),
              'band': (MP('mps_wodpil'), FULL, 4.0, 0.4), 'chimney': {'tex': MP('mps_castlewall'), 'cap': (MP('mps_snow'), FULLR)}},
    'shack': {'wall': _w(MP('mps_shk3')), 'front': (MP('mps_shk2'), FULLR, 5.0), 'roof': (MP('mps_rfshin'), 4.0),
              'win': (MP('mps_shk2'), (0.6, 0.33, 0.92, 0.62), 1.4, 1.2), 'eave': (MP('mps_icicles'), (0.0, 0.0, 1.0, 0.55), 1.0, 2.6),
              'snow': (MP('mps_snow'), FULLR), 'chimney': {'tex': MP('mps_castlewall'), 'w': 1.0, 'cap': (MP('mps_snow'), FULLR)}},
    'bitems': [lambda c, m, x, z, s: _snowman(c, m, x, z), _it_plant(MP('mps_bush1'), [(0.0, 0.0, 1.0, 0.5)], 3.2, 2.0),
               _it_logpile(MP('mps_logs'), [(0.0, 0.0, 0.5, 0.333), (0.0, 0.333, 0.5, 0.666), (0.0, 0.666, 0.5, 1.0)], (0.5, 1.0))],
})
DRAGONCASTLE.update({
    'bridge': {'arch': False, 'fascia': (DC('dca_walltrims'), (0.4, 0.66), 6.0), 'soffit': (DC('dca_wodbr'), 6.0),
               'beams': (DC('dca_wodbr'), (0.1, 0.1, 0.3, 0.9), 0.35), 'piles': (DC('dca_columncut'), FULLR, 0.7)},
    'house': {'floors': 2, 'roof_kind': 'flat', 'wall': _w(DC('dca_castlewall'), 6.0, 6.0),
              'base': {'tex': DC('dca_walltrims'), 'vb': (0.4, 0.66), 'h': 0.9, 'urep': 6.0},
              'band': (DC('dca_walltrims'), (0.4, 0.66), 6.0, 0.5), 'roof': (DC('dca_pav'), 6.0),
              'parapet': (DC('dca_parapet'), (0.0, 0.5), 6.0, 1.2), 'door': (DC('dca_doorlrge'), FULLR, 2.8, 4.2),
              'win': (DC('dca_windows'), (0.0, 0.008, 0.5, 1.0), 1.8, 2.8), 'chimney': {'kind': 'brazier', 'tex': DC('dca_candelabra')},
              'porch': [{'kind': 'steps', 'tex': (DC('dca_pav'), (0.0, 0.0, 0.4, 0.4))}]},
    'shack': {'wall': _w(DC('dca_castlewall'), 6.0, 6.0), 'roof': (DL('dl_rfshin'), 4.0), 'door': (DC('dca_doorlrge'), FULLR, 2.2, 3.4),
              'win': (DC('dca_windows'), (0.523, 0.016, 0.734, 1.0), 0.7, 2.2), 'corner': (DC('dca_columncut'), FULLR, 0.4, 'cyl'),
              'chimney': {'tex': DC('dca_castlewall'), 'w': 1.0}},
    'bitems': [_it_heap(DC('dca_rockwall'), 3.5, (0.9, 1.6), 1.1, 0.25, True)],
})
DRAGONLAIR.update({
    'bridge': {'ring': (DL('dl_archstone'), (0.0, 0.5), 4.0), 'soffit': (DL('dl_stone'), 6.0)},
    'house': {'floors': 2, 'wall': _w(DL('dl_castlewall'), 5.0, 5.0), 'base': {'tex': DL('dl_facadetiler'), 'vb': (0.0, 1.0), 'h': 1.4, 'urep': 3.0},
              'band': (DL('dl_walltrims'), (0.42, 0.68), 6.0, 0.5), 'roof': (DL('dl_rfshin'), 4.0), 'trim': (DL('dl_walltrims'), (0.0, 0.4), 6.0),
              'door': (DC('dca_doorlrge'), FULLR, 2.8, 4.0), 'win': (DL('dl_windows'), (0.0, 0.008, 0.5, 1.0), 1.8, 2.8),
              'chimney': {'tex': DL('dl_castlewall'), 'cap': (DL('dl_parapet'), (0.0, 0.42, 1.0, 0.62))},
              'porch': [{'kind': 'steps', 'tex': (DL('dl_pav1'), (0.0, 0.0, 0.5, 0.5))}]},
    'shack': {'wall': _w(DL('dl_wood')), 'roof': (DL('dl_rfshin'), 4.0), 'door': (DC('dca_doorlrge'), FULLR, 2.0, 3.2),
              'win': (DL('dl_windows'), (0.523, 0.016, 0.734, 1.0), 0.7, 2.0), 'corner': (DL('dl_walltrims'), FULLR, 0.3, 'block'),
              'chimney': {'tex': DL('dl_castlewall'), 'w': 1.0}, 'porch': [{'kind': 'canopy', 'post': (DL('dl_wodpil'), FULLR, 0.2)}]},
    'bitems': [lambda c, m, x, z, s: _barrel(c, m, x, z), _it_heap(DL('dl_coins1'), 2.5, (1.2, 2.0), 0.6)],
})
FARMLAND.update({
    'bridge': {'arch': False, 'fascia': (FA('fam_woodwal'), (0.0, 0.3), 4.0), 'soffit': (FA('fam_woodwal'), 6.0),
               'beams': (FA('fam_log'), FULLR, 0.4), 'piles': (FA('fam_wodpil'), FULLR, 0.45)},
    'house': {'floors': 2, 'wall': _w(FA('fam_windmillwall'), 6.0, 6.0), 'base': {'tex': FA('fam_castlewall'), 'vb': (0.0, 1.0), 'h': 0.9},
              'corner': (FA('fam_wodpil'), FULLR, 0.3, 'block'), 'band': (FA('fam_wodpil'), FULL, 4.0, 0.35), 'roof': (FA('fam_woodroof'), 4.0),
              'door': (FA('fam_door05'), FULLR, 2.4, 3.4), 'win': (FA('fam_window07'), (0.094, 0.008, 0.938, 0.992), 1.1, 2.2),
              'chimney': {'tex': FA('fam_castlewall')}, 'porch': [{'kind': 'canopy', 'post': (FA('fam_wodpil'), FULLR, 0.2)}]},
    'shack': {'wall': _w(FA('fam_shk3')), 'front': (FA('fam_shk2'), FULLR, 5.0), 'roof': (FA('fam_pighay1'), 3.0),
              'win': (FA('fam_window07'), (0.094, 0.008, 0.938, 0.992), 0.9, 1.8), 'chimney': {'tex': FA('fam_castlewall'), 'w': 1.0}},
    'bitems': [lambda c, m, x, z, s: _bale(c, m, x, z, c.rnd.uniform(-0.4, 0.4)),
               lambda c, m, x, z, s: _sunflower(c, m, x, z, c.rnd.uniform(3.0, 4.2)),
               _it_plant(FA('fam_wheatwall'), [(0.0, 0.5, 1.0, 1.0)], 2.6, 2.2)],
})
FACTORY.update({
    'bridge': {'arch': False, 'fascia': (FI('fgi_trims'), (0.5, 1.0), 4.0), 'soffit': (FI('fgi_metal'), 6.0),
               'beams': (FI('fgi_brass'), FULLR, 0.3), 'piles': (FE('fge_chimney01'), FULLR, 0.8)},
    'house': {'floors': 2, 'wall': _w(FE('fge_chimney03'), 6.0, 3.0), 'base': {'tex': FI('fgi_exwall03'), 'vb': (0.0, 1.0), 'h': 1.0},
              'band': (FI('fgi_trims'), (0.5, 1.0), 4.0, 0.5), 'corner': (FI('fgi_exwall03'), FULLR, 0.45, 'block'),
              'roof': (FI('fgi_roof2'), 4.0), 'trim': (FI('fgi_trims'), (0.0, 0.5), 4.0), 'door': (FI('fgi_doors'), (0.5, 0.0, 1.0, 1.0), 2.4, 3.8),
              'win': (FI('fgi_windows'), (0.0, 0.008, 0.496, 0.992), 1.4, 2.8),
              'chimney': {'kind': 'stack', 'tex': FE('fge_chimney01'), 'cap': (FI('fgi_trims'), (0.0, 0.5, 1.0, 1.0)),
                          'top': (FI('fgi_metal'), (0.0, 0.0, 0.4, 0.4))},
              'porch': [{'kind': 'sign', 'tex': (FI('fgi_doors'), (0.285, 0.043, 0.465, 0.457)), 'w': 1.3, 'h': 2.6, 'bracket': FI('fgi_brass')}]},
    'shack': {'wall': _w(FI('fgi_exwall03')), 'roof': (FI('fgi_roof01'), 4.0), 'trim': (FI('fgi_trims'), (0.0, 0.5), 4.0),
              'door': (FI('fgi_doors'), (0.324, 0.5, 0.574, 1.0), 2.0, 3.4), 'win': (FI('fgi_windows'), (0.602, 0.508, 0.906, 0.996), 1.3, 1.8),
              'chimney': {'kind': 'pipe', 'tex': FI('fgi_brass'), 'r': 0.35},
              'porch': [{'kind': 'canopy', 'post': (FI('fgi_brass'), FULLR, 0.15), 'roof': (FI('fgi_metal'), 4.0)}]},
    'bitems': [_it_crate(FI('fgi_convey1'))],
})

THEMES = {'suburbs': SUBURBS, 'swamp': SWAMP, 'forest': FOREST, 'haunted': HAUNTED, 'downtown': DOWNTOWN, 'castle': CASTLE,
          'mountain': MOUNTAIN, 'dragonscastle': DRAGONCASTLE, 'dragonslair': DRAGONLAIR, 'farmland': FARMLAND,
          'factory': FACTORY}
ALPHA = {SW('swa_plants2'), SW('swa_bush_green'), SW('swa_moss'), FO('for_candtrim1'), FO('for_candtrim2'), FO('for_fence'),
         FO('for_plants'), HW('hwd_lgtpst'), HW('hwd_sca_brnch'), HW('hwd_web'), HW('hwd_smlfnce'), DT('bunting'), DT('dnt_ivy'),
         DT('sub_bush_yellow'), DT('dnt_building2_trim1'), FC('fcs_building4_10'), FC('fcs_lightpost2'), FC('fcs_drape'),
         FC('fcs_shrub_tall'), FC('fcs_building4_11'), MP('mps_icicles'), MP('mps_bush1'), DC('dca_wodbrrope'), DL('dl_rail'),
         DL('dl_coins2'), FA('fam_fence'), FA('fam_sunflower'), FA('fam_wheatwall'), FI('fgi_rail'), FI('fgi_vent'),
         SU('sub_door03'), SU('sub_window03'), SU('sub_woodarcdoor'), SU('sub_window01'), FO('for_candwindow'),
         DT('dnt_door02'), DT('dnt_door13'), DT('dnt_window05'), DT('dnt_window03'), DT('dnt_awnings4'), FC('fcs_doors'),
         FC('fcs_windows'), DC('dca_windows'), DL('dl_windows'), FA('fam_window07'), FI('fgi_doors'), FI('fgi_windows'),
         HW('hwd_pasgn')}


def _maker(key, kind):
    def make(W, L, H, hide=()):
        return build(key, kind, W, L, H, hide)
    make.__name__ = '%s_%s' % (key, kind)
    return make


STYLES = {key: {k: _maker(key, k) for k in KINDS} for key in THEMES}      # (piecekit keeps its own Suburbs ramp)
NAMES = {key: th['name'] for key, th in THEMES.items()}


def main(a):
    if len(a) >= 2 and a[0] == 'sheet':                       # sheet <dir> [theme ...] [--kinds k,k] [--hide p+p]
        import trackroads as TR
        os.makedirs(a[1], exist_ok=True)
        cache = os.environ.get('SNC_ASSET_CACHE', os.path.join(PK.HERE, '..', 'build_editor', 'cache'))
        opt = lambda n, d: a[a.index(n) + 1] if n in a[:-1] else d
        kinds = opt('--kinds', ','.join(KINDS)).split(',')
        hide = [p for p in opt('--hide', '').split('+') if p]
        keys = [k for k in a[2:] if k in THEMES]
        for key in (keys or THEMES):
            for k in kinds:
                W, L, H = TR.PIECE_KINDS[k][0]
                make = PK.STYLES[key][k]
                mdl = make(W, L, H, hide=hide)
                PK.blender_json(mdl, os.path.join(a[1], '%s_%s.json' % (key, k)), cache)
                print('%s %s: %d triangles, %d textures, %d floors, %d walls' % (key, k, mdl.ntris(), len(mdl.parts),
                                                                                len(mdl.floors), len(mdl.walls)))
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
