"""Several roads for the SnC Track Editor's exporter (LEVEL_EDITOR_PLAN.md section 14; user 2026-11-29: "Road should
not be limited to only one", with Dragon's Lair as the example of what the editor should be able to make).

A project has any number of roads. One closed road is the race route (laps, the start, checkpoints, item rows); the
others are open or closed roads of their own width. Where road surfaces meet at about the same height they join:
  - a road whose end lies on another road is a fork / merge; roads crossing each other make a crossing;
  - walls are cut exactly where they enter another road's surface or verge, so the walls of two roads meet at a
    corner (no gap to fall through, no wall across the joint);
  - verges next to another road's surface are flattened (no 1-unit lip at the joint);
  - the road with the lower priority (the race route first, then the list order; on one road, the later part) eases
    its height to the other's surface, and its points inside the other's surface take that surface's height;
  - an open end that joins nothing gets a wall across it.
Parts at least BRIDGE_CLEAR apart in height pass over / under each other (bridges: a deck, the ground dips), as in
Phase 1. Parts running side by side at about the same height share a wall down the middle, as in Phase 1.

The racing line (.path) gets a branch for every road that leaves the network and joins it again (a shortcut or an
alternative route); checkpoints move off the race route's parts that a branch bypasses.

This module mirrors editor/src/track.h (the editor draws and checks the same); keep them in sync.
"""
import math
import os

WALL_IN_KEEP = 4.0   # walls moved in ("wall_in") keep a way this wide either side of the road's middle (editor track.h)
WALL_GAP = 1.5       # two back-to-back walls of a shared divide stay this far apart (faces under 0.25 apart trap the
                     # racer: the SnC tool's thin-wall rule)
WALL_TURN = 50.0     # a wall piece runs within this many degrees of the road's direction (no spikes into the road)
SPLIT_REACH = 30.0   # a racing-line split's ends: on the racing line within this (Network.attach_split; the editor snaps them)
SPLIT_RACE_BONUS = 3.0   # (attach_split: the race route before another split this much nearer)
BRIDGE_CLEAR = 8.0   # parts at least this far apart in height pass over / under each other: each keeps its own verges
                     # and walls. The kart's collision reaches ~6 above the road (sphere r 1.55 at +2.25 over the body
                     # origin, the wheels ~2 below it), as high as the lower road's wall tops (VERGE_RISE + WALL_H)
MIN_HALF = 1.0       # in a bend tighter than the road, the road's inside half narrows down to this at most
BEND_TAPER = 0.4     # ... and the narrowing changes by at most this much per unit along the road (an even inside edge)
CUT_SLOPE = 1.2      # the ground under a raised part of the road rises from a road beneath at most this steeply
DECK = 3.0           # a raised part's deck: this thick under the road, its sides 0.3 out from the walls
DECKS_ON = False     # (decks made at all: off since 2026-12-10, the user did not want them)
EASE = 0.12          # a road joining another at a different height eases to it at most this steeply (over 30 or more)
STEP = 6.0           # centre-line samples every STEP units (testtrack's resample)
FREE_PAD = 1e6       # a race route that follows the ground (Road.free): this far from every spot for the ground's
                     # heights, so it does not shape the ground (trackworld.Track.near's limits: under 1e8)
MIN_WIDTH, MAX_WIDTH = 2.0, 40.0     # a road's half width
GRID = 40.0
ROOM_MIN, ROOM_MAX = 20.0, 250.0   # a room's radius
PIT_ABOVE_CATCH, PIT_SLOPE = 6.0, 2.5   # the ground under a jump: a pit this far above the catch plane, sides this steep
NO_RESPAWN_BEFORE, NO_RESPAWN_AFTER = 36.0, 12.0   # no respawn on the racing line this far before / after a jump
RAMP_SAFE, PAD_SPEED, PAD_BACK = 45.0, 69.4, 40.0   # a ramp jump needing more than RAMP_SAFE (the AI was seen
                     # leaving a lip at 42) gets a blue speed pad (250 km/h) PAD_BACK before the edge
KART_G = 38.0        # a kart falls at about this in the air (measured on the jump test: median 36 from racers' heights
                     # every 0.5 s; the physics constant says 24.5, so the kart adds downforce)
LAND_PAST = 12.0     # a launch aims this far past the landing's edge (karts came down right at the edge)
LAUNCH_BACK, LAUNCH_RISE = 10.0, 0.25    # a launch pad this far before the edge; the arc's top this high per unit long
TUNNEL_H = 12.0      # a tunnel's walls go up to a roof this high over the road (a kart reaches ~6 above it)
TUNNEL_CLEAR = TUNNEL_H + 3.0   # a road over a tunnel clears its roof (the editor warns when lower)
HAZ_MIN, HAZ_MAX = 3.0, 30.0     # a hazard's radius (half size)
PIT_CELL = 1.5                   # floors round a pit are cut in cells this size (those inside the hole dropped)
PIT_SHAFT = 20.0                 # a pit's stone shaft goes this far down; its respawn box sits PIT_TRIGGER below the road
PIT_TRIGGER = 8.0
GRID_BACK, GRID_AHEAD = 100.0, 10.0   # the start grid's stretch of the race route (8 racers: up to ~70 behind)
STEER_GAP = 6.0                  # the racing line passes a hazard this far from its edge (when the road is wide enough)
BANK_MAX = 30.0      # a point's "bank": degrees, the road tilted into the turn there (- : the other way)
BANK_TURN = 3        # the turn's way at a point: from the samples this many either side
BANK_FADE = 30.0     # the start grid stays flat (GRID_BACK .. GRID_AHEAD), the bank easing in over this beyond it
KICK, KICK_LEN = 2.0, 4  # a ramp jump's lip: this much higher at the edge, over this many samples (~9 degrees there)
ZONE_MIN, ZONE_MAX = 2.0, 600.0  # a zone's half width / half length
ZONE_SHORE = 5.0    # the ground under a zone is dug down to its bed from this far inside its edge; nearer the edge less,
                    # at the edge to the surface (user 2026-12-09: "if you add a water hazard inside ground, it deepens
                    # the ground around it": the ground squares across the edge sloped from the bed up, under the water
                    # line outside it); the editor's ground.h the same
ZONE_DEPTH = {'respawn': 10.0, 'water': 3.0, 'lava': 0.0}   # default depth (respawn: the box's height under its top)
LAVA_ABOVE, LAVA_BELOW = 1.5, 10.0   # lava's respawn box: from this far over its surface (a kart driving on a road
                     # level with the lava is caught) to this far under it
DEEP_BELOW, DEEP_SPAN = 5.0, 12.0    # deep water: a racer sinking this far under the surface respawns (box this tall)
WATER_CELL = 8.0                     # a shallow pool's floor (collision) in cells this size; cells on a road left out
FILL_SPAN = 30.0                     # a water level ("fill") with "deep": its respawn box is this tall, from `depth` under
                                     # the surface down (racers respawn where the water is deeper than `depth`)
KART_UP = 3.0                        # a kart on a road reaches this high over it (for "does the zone touch the road")
ZONE_MARGIN = 5.0                    # the racing line keeps STEER_GAP from a deadly zone grown by this (racers drift off
                                     # the line: with 6 from a turned box's corner they still clipped it, 2026-12-02)


def _smooth(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


def catmull_open(P, n=24):
    """Open Catmull-Rom through the points (ends repeated), n steps per segment, the last point included."""
    m = len(P)
    if m < 2:
        return [tuple(p) for p in P]
    at = lambda i: P[max(0, min(m - 1, i))]
    out = []
    for i in range(m - 1):
        p0, p1, p2, p3 = at(i - 1), at(i), at(i + 1), at(i + 2)
        for k in range(n):
            t = k / n
            t2, t3 = t * t, t * t * t
            out.append(tuple(0.5 * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (-a + 3 * b - 3 * c + d) * t3)
                             for a, b, c, d in zip(p0, p1, p2, p3)))
    out.append(tuple(P[-1]))
    return out


def road_curve(spec_points, pts, closed, TT):
    """A road's curve through its points (24 steps a piece): the usual Catmull-Rom (testtrack.catmull / catmull_open),
    or where a point has its own direction ("tan": its speed) or time to the next point ("dur", 1 as usual; the editor
    sets them on a point added between two others so the road stays where it was, user 2026-12-09), Hermite pieces
    with each point's speed (its own, else (next - previous) / (the times either side)): the same curve without them."""
    tans = [sp.get('tan') if isinstance(sp.get('tan'), (list, tuple)) and len(sp.get('tan')) >= 3 else None for sp in spec_points]
    durs = []
    for sp in spec_points:
        try:
            durs.append(max(0.01, min(100.0, float(sp.get('dur', 1.0)))))
        except (TypeError, ValueError):
            durs.append(1.0)
    if len(pts) < 2 or (all(t is None for t in tans) and all(d == 1.0 for d in durs)):
        return TT.catmull(pts) if closed else catmull_open(pts)
    m = len(pts)

    def dur(i):
        return durs[i % m] if closed else durs[max(0, min(m - 2, i))]

    def vel(k):
        if tans[k] is not None:
            return tuple(float(v) for v in tans[k][:3])
        if closed:
            a, b, h = pts[(k - 1) % m], pts[(k + 1) % m], dur(k - 1) + dur(k)
        else:
            a, b = pts[max(0, k - 1)], pts[min(m - 1, k + 1)]
            h = 2 * dur(0) if k == 0 else 2 * dur(m - 2) if k == m - 1 else dur(k - 1) + dur(k)
        return tuple((y - x) / h for x, y in zip(a, b))
    out = []
    for i in range(m if closed else m - 1):
        j = (i + 1) % m
        h, v0, v1 = dur(i), vel(i), vel(j)
        for k in range(24):
            t = k / 24
            t2, t3 = t * t, t * t * t
            a, b, c, e = 2 * t3 - 3 * t2 + 1, (t3 - 2 * t2 + t) * h, -2 * t3 + 3 * t2, (t3 - t2) * h
            out.append(tuple(a * pts[i][q] + b * v0[q] + c * pts[j][q] + e * v1[q] for q in range(3)))
    if not closed:
        out.append(tuple(pts[-1]))
    return out


def resample_open(poly, step=STEP):
    """Open polyline: Chaikin twice (the ends kept), then every `step` units of xz arc length, both ends included."""
    for _ in range(2):
        sm = [poly[0]]
        for i in range(len(poly) - 1):
            a, b = poly[i], poly[i + 1]
            sm += [tuple(0.75 * x + 0.25 * y for x, y in zip(a, b)), tuple(0.25 * x + 0.75 * y for x, y in zip(a, b))]
        sm.append(poly[-1])
        poly = sm
    seg = [math.dist((poly[i][0], poly[i][2]), (poly[i + 1][0], poly[i + 1][2])) for i in range(len(poly) - 1)]
    total = sum(seg)
    n = max(2, int(round(total / step)))
    out, i, acc = [], 0, 0.0
    for k in range(n + 1):
        t = total * k / n
        while i < len(seg) - 1 and acc + seg[i] < t:
            acc += seg[i]
            i += 1
        f = min(1.0, (t - acc) / seg[i]) if seg[i] else 0.0
        a, b = poly[i], poly[i + 1]
        out.append(tuple(x + (y - x) * f for x, y in zip(a, b)))
    return out, total


def bend_radius(a, b, c):
    """Radius of the circle through three samples (xz)."""
    ab, bc, ac = math.dist((a[0], a[2]), (b[0], b[2])), math.dist((b[0], b[2]), (c[0], c[2])), math.dist((a[0], a[2]), (c[0], c[2]))
    cr = (b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])
    return ab * bc * ac / (2 * abs(cr)) if abs(cr) > 1e-4 else 1e9


def convex_xz(q, sign):
    """Convex in xz AND turning the expected way: a left-side quad (road edge i, i+1, verge i+1, i) turns positive, a
    right-side one negative. A quad whose outer edge has crossed to the far side of the bend's centre is convex but
    mirrored, and its wall doubles back (thin walls)."""
    s = []
    for k in range(len(q)):
        a, b, c = q[k], q[(k + 1) % len(q)], q[(k + 2) % len(q)]
        s.append(((b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])) * sign)
    return all(x > 1e-6 for x in s)


def _in_quad(q, x, z, eps):
    """Point strictly inside the convex xz quad q (either winding), at least eps from its edges."""
    s = 0
    for k in range(4):
        a, b = q[k], q[(k + 1) % 4]
        ex, ez = b[0] - a[0], b[1] - a[1]
        ln = math.hypot(ex, ez)
        if ln < 1e-9:
            continue
        c = (ex * (z - a[1]) - ez * (x - a[0])) / ln
        if abs(c) < eps:
            return False
        sg = 1 if c > 0 else -1
        if s == 0:
            s = sg
        elif sg != s:
            return False
    return s != 0


def _normal(q):
    a, b, c = q[0], q[1], q[2]
    u = [b[k] - a[k] for k in range(3)]
    v = [c[k] - a[k] for k in range(3)]
    return (-(u[1] * v[2] - u[2] * v[1]), -(u[2] * v[0] - u[0] * v[2]), -(u[0] * v[1] - u[1] * v[0]))


def _facing(q, t, want):
    nn = _normal(q)
    if nn[0] * want[0] + nn[1] * want[1] + nn[2] * want[2] < 0:
        return tuple(q[::-1]), tuple(t[::-1])
    return tuple(q), tuple(t)


def oval_points(points, width):
    """A loop of two points: an oval through them (each point's settings carry on to the side point after it), so a
    loop may have any number of points from two. The editor (track.h oval_points) makes the same."""
    a, b = points
    ax, az, bx, bz = float(a['x']), float(a['z']), float(b['x']), float(b['z'])
    d = math.hypot(bx - ax, bz - az) or 1.0
    nx, nz = -(bz - az) / d, (bx - ax) / d
    o = max(d / 4.0, 2.0 * float(width) + 10.0)
    my = (float(a.get('y', 0.0)) + float(b.get('y', 0.0))) / 2
    side = lambda p, k: dict({q: v for q, v in p.items() if q != 'jump'}, x=(ax + bx) / 2 + nx * o * k, y=my,
                             z=(az + bz) / 2 + nz * o * k)
    return [a, side(a, 1.0), b, side(b, -1.0)]


class Road:
    """One road: centre samples c[i] = [x, h, z] (h may ease at joints), left vectors, arc lengths; per cross-section
    rd / vg = road half width / verge width [left, right], rise [left, right] (the verge's rise at its wall) and
    raised (a deck under it)."""

    def __init__(self, order, spec, TT, race=False):
        self.order, self.race, self.spec_index = order, race, spec.get('_index', order)
        # a race route that is no road (trackbuild.auto_route "ghost"): only the racing line, the start grid and the
        # checkpoints follow it; it has no surface, verges or walls and leaves the ground as it is (Network)
        self.ghost = bool(spec.get('ghost'))
        # ... and follows the ground (project "route_on_ground", ground placed by hand): it does not shape the ground
        # (frames_all: FREE_PAD) and its heights are the surface's under it (set_heights, trackbuild.route_heights)
        self.free = self.ghost and bool(spec.get('on_ground'))
        self.split = spec.get('_split')                  # a racing-line split drawn by hand (trackbuild.split_specs): its number
        w = spec.get('width', spec['points'][0].get('width', 18.0) if spec['points'] else 18.0)
        if spec.get('closed') and len(spec['points']) == 2:
            spec = dict(spec, points=oval_points(spec['points'], max(MIN_WIDTH, min(MAX_WIDTH, float(w)))))
        pts = [(float(p['x']), float(p.get('y', 0.0)), float(p['z'])) for p in spec['points']]
        self.road = max(MIN_WIDTH, min(MAX_WIDTH, float(w)))
        vw = float(spec.get('verge_width', 12.0))         # its edges' width (0: none, flat)
        self.verge = self.road + max(0.5, min(40.0, vw))
        self.flat_verge = vw < 2.0
        # its walls moved in: this far in from the edge's outer side, onto the edge or the road (the strip behind them
        # stays; "wall_in", the editor's Wall distance, user 2026-12-08); they keep WALL_IN_KEEP either side of the middle
        self.win = max(0.0, min(float(spec.get('wall_in', 0.0) or 0.0), self.verge - WALL_IN_KEEP))
        self.closed = bool(spec.get('closed', False)) and len(pts) >= 3
        self.ai = str(spec.get('ai', 'sometimes'))       # a branch: how often the AI takes it (AI_ODDS; RE-E7)
        self._spts = spec['points']                       # (road_curve: the points' own directions / times)
        if self.closed:
            c, self.length = TT.resample(road_curve(self._spts, pts, True, TT), STEP)
        else:
            c, self.length = resample_open(road_curve(self._spts, pts, False, TT), STEP)
        self.c = [list(p) for p in c]
        self.n = len(self.c)
        self.segs = self.n if self.closed else self.n - 1
        # jumps: a point marked "jump" ("ramp" or "launch") has no road from it to the next point. The sample nearest
        # each control point (in order) marks it; a ramp gets a lip (KICK higher at the edge, rising as a square)
        self.gap = [False] * self.segs
        self.jumps = []                                   # (takeoff sample, landing sample, kind)
        m = len(pts)
        cps = self.control_samples(pts, TT)
        for k, sp in enumerate(spec['points']):
            kind = sp.get('jump')
            if kind not in ('ramp', 'launch') or (not self.closed and k == m - 1):
                continue
            i0, i1 = cps[k], cps[(k + 1) % m]
            span = (i1 - i0) % self.n if self.closed else i1 - i0
            if span < 1:
                continue
            for d in range(span):
                self.gap[(i0 + d) % self.n if self.closed else i0 + d] = True
            self.jumps.append((i0, i1, kind))
            if kind == 'ramp':
                for d in range(1, KICK_LEN + 1):
                    i = i0 - KICK_LEN + d
                    if not self.closed and i < 0:
                        continue
                    self.c[i % self.n][1] += KICK * (d / KICK_LEN) ** 2
        self.tunnel = [False] * self.segs                 # segments under a roof (a point marked "tunnel": to the next)
        for k, sp in enumerate(spec['points']):
            if not sp.get('tunnel') or sp.get('jump') or (not self.closed and k == m - 1):
                continue
            i0, i1 = cps[k], cps[(k + 1) % m]
            span = (i1 - i0) % self.n if self.closed else i1 - i0
            for d in range(max(0, span)):
                self.tunnel[(i0 + d) % self.n if self.closed else i0 + d] = True
        # open edges (off-road tracks): the road's "edge": "open" (else walls), a point's "edge": "open" / "walls" to
        # the next point. An open segment has no walls, its verge stays flat and the ground beside it is drivable
        self.trail = spec.get('edge') == 'trail'             # a trail: open, the ground's look (trackbuild.apply_looks)
        # its road and verge textures across: kept square at any width (u in the same units as v: 36 a road texture,
        # 12 a verge's; trackbuild.apply_looks scales u as v), or "tex_stretch": once across each, whatever the width
        # (as it always was). (2026-12-05, user: "when changing edge width, Keep the edge texture consistent and don't
        # stretch it ... The setting to stretch the texture should be there but the default one should try to be non
        # stretched"; the editor's road mesh the same)
        self.stretch = bool(spec.get('tex_stretch'))
        self.open = [spec.get('edge') in ('open', 'trail') or self.ghost] * self.segs
        for k, sp in enumerate(spec['points']):
            e = sp.get('edge')
            if e not in ('open', 'walls') or (not self.closed and k == m - 1):
                continue
            i0, i1 = cps[k], cps[(k + 1) % m]
            span = (i1 - i0) % self.n if self.closed else i1 - i0
            for d in range(max(0, span)):
                self.open[(i0 + d) % self.n if self.closed else i0 + d] = e == 'open'
        # the walls' look (fences and rails): the road's "wall_style" ("wall", "fence", "rail", "barrier"), a point's
        # "wall_style" to the next point. Only the look: the collision stays the plain wall (WALL_STYLES)
        st = spec.get('wall_style') if spec.get('wall_style') in WALL_STYLES else 'wall'
        self.wstyle = [st] * self.segs
        for k, sp in enumerate(spec['points']):
            e = sp.get('wall_style')
            if e not in WALL_STYLES or (not self.closed and k == m - 1):
                continue
            i0, i1 = cps[k], cps[(k + 1) % m]
            span = (i1 - i0) % self.n if self.closed else i1 - i0
            for d in range(max(0, span)):
                self.wstyle[(i0 + d) % self.n if self.closed else i0 + d] = e
        self.in_gap = [self.gap[i] and self.gap[(i - 1) % self.segs] if (self.closed or 0 < i < self.n - 1) else False
                       for i in range(self.n)]
        self.h0 = [p[1] for p in self.c]
        self.arc = [0.0] * self.n
        for i in range(1, self.n):
            self.arc[i] = self.arc[i - 1] + math.dist((self.c[i][0], self.c[i][2]), (self.c[i - 1][0], self.c[i - 1][2]))
        if self.closed:
            self.length = self.arc[-1] + math.dist((self.c[-1][0], self.c[-1][2]), (self.c[0][0], self.c[0][2]))
        else:
            self.length = self.arc[-1]
        self.L = []
        for i in range(self.n):
            a, b = self.c[self.prv(i)], self.c[self.nxt(i)]
            tx, tz = b[0] - a[0], b[2] - a[2]
            ln = math.hypot(tx, tz) or 1.0
            self.L.append((-tz / ln, 0.0, tx / ln))
        self.tb = self.banks(spec, cps, TT) if any(p.get('bank') for p in spec['points']) else None
        self.rd = [[self.road, self.road] for _ in range(self.n)]
        self.vg = [[self.verge, self.verge] for _ in range(self.n)]
        self.rise = [[1.0, 1.0] for _ in range(self.n)]
        self.raised = [False] * self.n
        self.walls = [[[(0.0, 1.0)] for _ in range(self.segs)] for _ in range(2)]   # kept pieces per side, segment
        self.caps = []                                                               # open ends with a wall across

    def set_heights(self, hs):
        """Every cross-section's height (a race route that follows the ground: before the Network is made)."""
        for p, h in zip(self.c, hs):
            p[1] = h
        self.h0 = [p[1] for p in self.c]

    def banks(self, spec, cps, TT):
        """Banked turns: per sample, the tangent of the road's tilt (+: the left side up). A point's "bank" (degrees,
        up to BANK_MAX) tilts the road into the turn there (the outside up; - the other way, none where the road runs
        straight), eased (smoothstep) from point to point. The race route's start grid stays flat."""
        m = len(cps)
        t = []
        for k, sp in enumerate(spec['points']):
            b = max(-BANK_MAX, min(BANK_MAX, float(sp.get('bank') or 0.0)))
            i = cps[k]
            ia = (i - BANK_TURN) % self.n if self.closed else max(0, i - BANK_TURN)
            ib = (i + BANK_TURN) % self.n if self.closed else min(self.n - 1, i + BANK_TURN)
            ta = (self.c[i][0] - self.c[ia][0], self.c[i][2] - self.c[ia][2])
            tc = (self.c[ib][0] - self.c[i][0], self.c[ib][2] - self.c[i][2])
            cr = ta[0] * tc[1] - ta[1] * tc[0]
            nn = math.hypot(*ta) * math.hypot(*tc)
            way = 0.0 if nn < 1e-9 or abs(cr) / nn < 0.02 else (-1.0 if cr > 0 else 1.0)   # (a left turn: the right side up)
            t.append(math.radians(b) * way)
        tilt = [t[0]] * self.n
        last = m if self.closed else m - 1
        for k in range(last):
            i0, i1 = cps[k], cps[(k + 1) % m]
            span = (i1 - i0) % self.n if self.closed else i1 - i0
            for d in range(max(0, span) + 1):
                tilt[(i0 + d) % self.n] = t[k] + (t[(k + 1) % m] - t[k]) * _smooth(d / span if span else 1.0)
        if not self.closed:
            for i in range(cps[-1], self.n):
                tilt[i] = t[-1]
        if self.race and self.closed:                         # (the grid: a racer starts on a level road)
            k0 = int(round(TT.NEW_AT.get('start', 0.08) * self.n)) % self.n
            for i in range(self.n):
                ahead = (self.arc[i] - self.arc[k0]) % self.length
                e = min(ahead - GRID_AHEAD, self.length - ahead - GRID_BACK)
                tilt[i] *= 0.0 if e <= 0 else _smooth(min(1.0, e / BANK_FADE))
        return [math.tan(a) for a in tilt]

    def control_samples(self, pts, TT):
        """The sample of each control point: its share of the way along the Catmull-Rom curve (control point k is
        the curve's point 24 k) gives the sample (the resampling is even along the way), then the nearest of the
        samples around it."""
        dense = road_curve(self._spts, pts, self.closed, TT)
        cum = [0.0]
        for i in range(1, len(dense)):
            cum.append(cum[-1] + math.dist((dense[i][0], dense[i][2]), (dense[i - 1][0], dense[i - 1][2])))
        total = cum[-1] + (math.dist((dense[-1][0], dense[-1][2]), (dense[0][0], dense[0][2])) if self.closed else 0.0)
        span = self.n if self.closed else self.n - 1
        out = []
        for k, p in enumerate(pts):
            g = int(round(cum[min(24 * k, len(cum) - 1)] / (total or 1.0) * span))
            cands = [(g + d) % self.n if self.closed else max(0, min(self.n - 1, g + d)) for d in range(-6, 7)]
            out.append(min(cands, key=lambda i: math.hypot(self.c[i][0] - p[0], self.c[i][2] - p[2])))
        return out

    def sec_open(self, i):
        """Cross-section i is beside an open segment."""
        return (i < self.segs and self.open[i]) or ((self.closed or i > 0) and self.open[(i - 1) % self.segs])

    def nxt(self, i):
        return (i + 1) % self.n if self.closed else min(self.n - 1, i + 1)

    def prv(self, i):
        return (i - 1) % self.n if self.closed else max(0, i - 1)

    def seg_end(self, i):
        return (i + 1) % self.n

    def along(self, i, j):
        a = abs(self.arc[j] - self.arc[i])
        return min(a, self.length - a) if self.closed else a

    def other_part(self, i, j, d=None):
        """Samples i and j are different parts of this road (not the same bend): far apart along it, or (given their
        distance d) the road between them much longer than the gap, as a hairpin's two legs."""
        along = self.along(i, j)
        return along >= 2.5 * (2 * self.verge + 8) or (d is not None and along >= 2 * d + self.verge)

    def frames(self):
        """testtrack.frames: (centre (x, h, z), left (x, 0, z), arc)."""
        return [((p[0], p[1], p[2]), self.L[i], self.arc[i]) for i, p in enumerate(self.c)]

    def at(self, i, side, o, dy=0.0):
        """The point o out on side (0 left, 1 right) of cross-section i, dy above the centre."""
        c, l = self.c[i], self.L[i]
        sg = 1.0 if side == 0 else -1.0
        if self.tb and self.tb[i]:                           # (banked: the left side up by o tan)
            dy += o * sg * self.tb[i]
        return (c[0] + l[0] * o * sg, c[1] + dy, c[2] + l[2] * o * sg)

    def bank_dy(self, i, j, s, x, z):
        """The banked surface's height over the centre line at (x, z) beside segment i -> j (s along it)."""
        if not self.tb:
            return 0.0
        ci = self.c[i]
        cj = self.c[j]
        px, pz = ci[0] + (cj[0] - ci[0]) * s, ci[2] + (cj[2] - ci[2]) * s
        o = (x - px) * self.L[i][0] + (z - pz) * self.L[i][2]
        return o * (self.tb[i] + (self.tb[j] - self.tb[i]) * s)


class Room:
    """An open room (Dragon's Lair's round and octagonal chambers): a flat floor, a regular polygon of `sides` sides
    round (x, z) at height y, walled round its edge. It comes before every road (roads ease to its floor, their walls
    stop at its edge, its wall opens where a road comes in)."""
    is_room = True

    def __init__(self, k, spec):
        self.order = -1000 + k
        self.spec_index = k
        self.x, self.y, self.z = float(spec['x']), float(spec.get('y', 0.0)), float(spec['z'])
        self.radius = max(ROOM_MIN, min(ROOM_MAX, float(spec.get('radius', 60.0))))
        self.sides = 8 if int(spec.get('sides', 24)) <= 8 else 24
        a0 = math.pi / self.sides                     # (an edge, not a corner, faces +x)
        self.poly = [(self.x + self.radius * math.cos(a0 + 2 * math.pi * k / self.sides), self.z +
                      self.radius * math.sin(a0 + 2 * math.pi * k / self.sides)) for k in range(self.sides)]
        self.walls = [[(0.0, 1.0)] for _ in range(self.sides)]
        self.in_gap = ()

    def inside(self, x, z, eps):
        """Strictly inside the floor (at least eps from its edge)."""
        n = self.sides
        for k in range(n):
            a, b = self.poly[k], self.poly[(k + 1) % n]
            ex, ez = b[0] - a[0], b[1] - a[1]
            if (ex * (z - a[1]) - ez * (x - a[0])) / (math.hypot(ex, ez) or 1.0) < eps:
                return False
        return True

    def frames(self, step=10.0):
        """Points covering the floor for the ground (trackworld: fake cross-sections, the ground stays under them)."""
        out = []
        r = self.radius
        k = int(r // step) + 1
        for i in range(-k, k + 1):
            for j in range(-k, k + 1):
                x, z = self.x + i * step, self.z + j * step
                if self.inside(x, z, -1.0):
                    out.append(((x, self.y, z), (1.0, 0.0, 0.0), 0.0))
        for a, b in zip(self.poly, self.poly[1:] + self.poly[:1]):
            n = max(1, int(math.dist(a, b) // 8))
            for t in range(n):
                out.append(((a[0] + (b[0] - a[0]) * t / n, self.y, a[1] + (b[1] - a[1]) * t / n), (1.0, 0.0, 0.0), 0.0))
        return out


def _pit_near(hz, x, z, m):
    """(x, z) in a pit's outline or within m of it."""
    import pitshape as PS
    return PS.near(hz.pts, x, z, m) if hz.pts else math.hypot(x - hz.x, z - hz.z) < hz.r + m


class Hazard:
    """Something on a road to avoid: a pit (a round hole, a shaft down, a respawn box in it) or a spin patch (a
    spin-out trigger, drawn in the wall's red and white stripes). Centre (x, z), radius r; its height is the road
    surface's there (the project's y, else the surface found)."""

    def __init__(self, k, spec):
        self.k = k
        self.kind = 'pit' if spec.get('kind') == 'pit' else 'spin'
        self.x, self.z = float(spec['x']), float(spec['z'])
        self.y = float(spec['y']) if 'y' in spec else None
        self.r = max(HAZ_MIN, min(HAZ_MAX, float(spec.get('radius', 8.0))))
        self.pit = None              # a pit's shape and looks (pitshape.settings; UX 13), pts its outline (x, z)
        self.pts = []
        import pitshape as PS
        if self.kind == 'pit':
            self.pit = PS.settings(spec, PIT_SHAFT)
            self.pts = PS.outline(self.x, self.z, self.pit)
            self.r = PS.reach(self.x, self.z, self.pts)      # (its reach: the checks and the racing line round it)
        self.spin_tex = str(spec.get('tex') or '') if self.kind == 'spin' else ''
        self.spin_size = PS._size(spec.get('tex_size') or (1, 1))
        self.spin_move = __import__('trackworld').mv_of(spec.get('tex_move')) if self.kind == 'spin' else None   # (moved / turned: uv_move)
        self.id = int(spec['id']) if 'id' in spec else -1   # (levers, breakables, timers name a spin patch in "opens"; links name either)
        self.off = False             # a spin patch a lever or a breakable turns on: off, and not striped, until then (trackbuild)


class Zone:
    """An area of any size (LEVEL_EDITOR_PLAN.md section 16, slice 3): kind "respawn" (an invisible box: a racer
    entering it goes back to the racing line), "lava" (a scrolling lava surface, no floor, a respawn box from
    LAVA_ABOVE over its surface to LAVA_BELOW under it) or "water" (a water surface, the game's water volume - the
    drag - from the surface down `depth`; a floor there, or "deep": no floor, racers sinking DEEP_BELOW respawn).
    (x, z) its middle, y its top (the surface), w / d its half width / half length, yaw in degrees (its length runs
    along (sin, cos) in x, z, as objects' yaw), shape box or round (an ellipse in the box), look a themes.json key.
    Water with "fill": a water level. No pool is dug and it has no bed or sides of its own: the water lies where the
    ground inside the zone is lower than its surface (trackbuild.fill_surface), the ground under it is driven on, and
    with "deep" racers respawn where the water is deeper than `depth`."""

    def __init__(self, k, spec):
        self.k = k
        kind = spec.get('kind')
        # (UX 13, user 2026-12-08: "one sizeable trigger that you can decide if it respawns you or if it acts as water.
        # Then an option for the look ... water, lava or custom texture. Option to change animation speed": "act"
        # respawn | water, "show" none | water | lava | custom ("tex", "tex_size"), "speed" (its scroll x; 1 = the
        # stock texture's own). Kinds as before: water acts as water; respawn shown as nothing is the invisible box,
        # shown as anything a surface that respawns racers who touch it (as lava))
        act, show = spec.get('act'), spec.get('show')
        self.inert = act == 'none'   # ("act" none: nothing happens there, only its look; 2026-12-10)
        if self.inert:
            if show not in ('water', 'lava', 'custom') or (show == 'custom' and ':' not in str(spec.get('tex') or '')):
                show = 'water' if show == 'water' else 'lava' if show == 'lava' else 'water'
            kind = 'water' if show == 'water' else 'lava'
            act = 'water' if kind == 'water' else 'respawn'
        if act in ('respawn', 'water'):
            if show not in ('none', 'water', 'lava', 'custom'):
                show = 'water' if act == 'water' else 'none'
            if show == 'custom' and ':' not in str(spec.get('tex') or ''):
                show = 'water' if act == 'water' else 'lava'
            kind = ('water' if show == 'water' else 'lava') if self.inert else 'water' if act == 'water' else 'respawn' if show == 'none' else 'lava'
        self.kind = kind if kind in ('respawn', 'lava', 'water') else 'respawn'
        self.show = show if act in ('respawn', 'water') else {'respawn': 'none', 'lava': 'lava', 'water': 'water'}[self.kind]
        self.tex = str(spec.get('tex') or '')
        try:
            ts = spec.get('tex_size') or (1, 1)
            self.tex_size = (max(0.05, float(ts[0])), max(0.05, float(ts[1])))
        except (TypeError, ValueError, IndexError):
            self.tex_size = (1.0, 1.0)
        self.tex_move = __import__('trackworld').mv_of(spec.get('tex_move'))   # (its texture moved / turned: uv_move)
        try:
            self.speed = max(0.0, min(20.0, float(spec.get('speed', 1.0))))
        except (TypeError, ValueError):
            self.speed = 1.0
        self.x, self.y, self.z = float(spec.get('x', 0.0)), float(spec.get('y', 0.0)), float(spec.get('z', 0.0))
        self.w = max(ZONE_MIN, min(ZONE_MAX, float(spec.get('w', 20.0))))
        self.d = max(ZONE_MIN, min(ZONE_MAX, float(spec.get('d', 20.0))))
        self.yaw = float(spec.get('yaw', 0.0))
        self.round = spec.get('shape') == 'round'
        # a shape of its own (shape "custom", "outline" [[u, v], ...] its corners across / along its middle, before the
        # turn, as a custom pit's; user 2026-12-09: "Allow shaping of water/lava zone the same way as pits"): w / d
        # its corners' reach
        self.poly = None
        if spec.get('shape') == 'custom':
            import pitshape as PS
            try:
                pts = [(float(p[0]), float(p[1])) for p in spec.get('outline') or ()]
            except (TypeError, ValueError, IndexError):
                pts = []
            if len(pts) >= 3:
                if PS.area2(pts) < 0:
                    pts.reverse()
                self.poly = pts
                self.w = max(ZONE_MIN, min(ZONE_MAX, max(abs(u) for u, _ in pts)))
                self.d = max(ZONE_MIN, min(ZONE_MAX, max(abs(v) for _, v in pts)))
        self.depth = max(0.5, float(spec.get('depth', ZONE_DEPTH[self.kind] or 1.0)))
        self.deep = bool(spec.get('deep', False)) and self.kind == 'water' and not self.inert
        self.fill = bool(spec.get('fill', False)) and self.kind == 'water' and not self.inert
        # "dig": the ground under it dug down to its bed (ground_cut; a shore at its edge, ZONE_SHORE). Off: the ground
        # stays as it is (user 2026-12-09: "Make the water, lava hazards to not change the ground at all. You can add
        # that as an option")
        self.dig = bool(spec.get('dig', False)) and self.kind != 'respawn' and not self.fill
        self.fill_depth = None       # (a water level: how far its deepest ground lies under it; trackbuild.fill_surface)
        self.look = spec.get('look') or ''
        a = math.radians(self.yaw)
        self.U = (math.cos(a), -math.sin(a))      # across (w)
        self.V = (math.sin(a), math.cos(a))       # along (d)

    def local(self, x, z):
        dx, dz = x - self.x, z - self.z
        return dx * self.U[0] + dz * self.U[1], dx * self.V[0] + dz * self.V[1]

    def world(self, u, v):
        return self.x + u * self.U[0] + v * self.V[0], self.z + u * self.U[1] + v * self.V[1]

    def edge_in(self, x, z):
        """How far (x, z) lies inside its edge (0 on it or outside; an ellipse: along its smaller half size)."""
        u, v = self.local(x, z)
        if self.poly:
            import pitshape as PS
            return PS.dist(self.poly, u, v) if PS.inside(self.poly, u, v) else 0.0
        if self.round:
            return max(0.0, (1.0 - math.hypot(u / self.w, v / self.d)) * min(self.w, self.d))
        return max(0.0, min(self.w - abs(u), self.d - abs(v)))

    def inside(self, x, z, margin=0.0):
        u, v = self.local(x, z)
        if self.poly:                                   # (margin > 0: within it of the edge; < 0: that far in)
            import pitshape as PS
            ins = PS.inside(self.poly, u, v)
            if margin > 0:
                return ins or PS.dist(self.poly, u, v) < margin
            if margin < 0:
                return ins and PS.dist(self.poly, u, v) > -margin
            return ins
        if self.round:
            return (u / (self.w + margin)) ** 2 + (v / (self.d + margin)) ** 2 <= 1.0
        return abs(u) <= self.w + margin and abs(v) <= self.d + margin

    @property
    def lethal(self):
        return not self.inert and (self.kind in ('respawn', 'lava') or self.deep)

    def span(self):
        """(bottom, top) of its respawn box, or None (shallow water, a zone that does nothing)."""
        if self.inert:
            return None
        if self.kind == 'respawn':
            return self.y - self.depth, self.y
        if self.kind == 'lava':
            return self.y - LAVA_BELOW, self.y + LAVA_ABOVE
        if self.fill:
            return (self.y - self.depth - FILL_SPAN, self.y - self.depth) if self.deep else None
        if self.deep:
            return self.y - DEEP_BELOW - DEEP_SPAN, self.y - DEEP_BELOW
        return None

    def bottom(self):
        """The lowest point it reaches (the catch plane stays under it)."""
        s = self.span()
        return min(self.y - self.depth, s[0] if s else self.y)

    def touches(self, h):
        """A kart on a surface at height h overlaps its respawn box."""
        s = self.span()
        return s is not None and h < s[1] and h + KART_UP > s[0]

    def boxes(self):
        """Boxes [(cx, cz, half u, half v)] (in its own axes) covering it: the box itself, or strips across an ellipse
        (each as wide as the ellipse at the strip's middle; a custom one: as wide as each span across it there)."""
        if self.poly:
            v0s, v1s = min(v for _, v in self.poly), max(v for _, v in self.poly)
            n = max(3, min(15, int((v1s - v0s) / 10.0) | 1))
            out = []
            for k in range(n):
                v0, v1 = v0s + (v1s - v0s) * k / n, v0s + (v1s - v0s) * (k + 1) / n
                vm = (v0 + v1) / 2
                us = []
                for i in range(len(self.poly)):
                    (au, av), (bu, bv) = self.poly[i], self.poly[i - 1]
                    if (av > vm) != (bv > vm):
                        us.append(au + (vm - av) * (bu - au) / (bv - av))
                us.sort()
                for a, b in zip(us[0::2], us[1::2]):
                    if b - a > 1.0:
                        cx, cz = self.world((a + b) / 2, vm)
                        out.append((cx, cz, (b - a) / 2, (v1 - v0) / 2))
            return out
        if not self.round:
            return [(self.x, self.z, self.w, self.d)]
        n = max(3, min(15, int(self.d / 5.0) | 1))
        out = []
        for k in range(n):
            v0, v1 = -self.d + 2 * self.d * k / n, -self.d + 2 * self.d * (k + 1) / n
            vm = (v0 + v1) / 2
            hu = self.w * math.sqrt(max(0.0, 1.0 - (vm / self.d) ** 2))
            if hu > 0.5:
                cx, cz = self.world(0.0, vm)
                out.append((cx, cz, hu, (v1 - v0) / 2))
        return out

    def world_boxes(self, step=3.0, most=80):
        """Boxes [(cx, cz, half x, half z)] square to the world, inside its edge (strips along world z, each only as
        wide as the zone is all along the strip): a respawn zone's triggers that need no turned box (user 2026-12-10:
        "it can still respawn me even when I'm clearly not close enough" - a turned zone's turned strips, each as wide as
        the zone at its middle line)."""
        P = self.outline(48)
        z0, z1 = min(p[1] for p in P), max(p[1] for p in P)
        n = max(1, min(most, int(math.ceil((z1 - z0) / step))))

        def spans(zz):
            xs = []
            for i in range(len(P)):
                (ax, az), (bx, bz) = P[i], P[i - 1]
                if (az > zz) != (bz > zz):
                    xs.append(ax + (zz - az) * (bx - ax) / (bz - az))
            xs.sort()
            return list(zip(xs[0::2], xs[1::2]))
        out = []
        for k in range(n):
            a, b = z0 + (z1 - z0) * k / n, z0 + (z1 - z0) * (k + 1) / n
            S = [spans(a + (b - a) * 1e-3), spans((a + b) / 2), spans(b - (b - a) * 1e-3)]
            if len(S[0]) == len(S[1]) == len(S[2]):
                ss = [(max(s[i][0] for s in S), min(s[i][1] for s in S)) for i in range(len(S[1]))]
            else:                                    # (a corner inside the strip: its middle line, a little in)
                ss = [(l + 0.5, r - 0.5) for l, r in S[1]]
            for l, r in ss:
                if r - l > 0.5:
                    out.append(((l + r) / 2, (a + b) / 2, (r - l) / 2, (b - a) / 2))
        return out

    def outline(self, n=48):
        """Its edge [(x, z)], counter-clockwise in (u, v)."""
        if self.poly:
            return [self.world(u, v) for u, v in self.poly]
        if self.round:
            return [self.world(self.w * math.cos(2 * math.pi * k / n), self.d * math.sin(2 * math.pi * k / n)) for k in range(n)]
        return [self.world(u, v) for u, v in ((-self.w, -self.d), (self.w, -self.d), (self.w, self.d), (-self.w, self.d))]

    def surface_quads(self, cell):
        """Its surface as quads of (u, v) corners (a polar grid for round, cells for a box; a custom one: cells cut along
        its outline, pitshape's way)."""
        out = []
        if self.poly:
            import pitshape as PS
            parts = PS.convex_parts(self.poly)
            u0s, u1s = min(u for u, _ in self.poly), max(u for u, _ in self.poly)
            v0s, v1s = min(v for _, v in self.poly), max(v for _, v in self.poly)
            nu, nv = max(1, min(60, int(math.ceil((u1s - u0s) / cell)))), max(1, min(60, int(math.ceil((v1s - v0s) / cell))))
            for i in range(nu):
                for j in range(nv):
                    a0, a1 = u0s + (u1s - u0s) * i / nu, u0s + (u1s - u0s) * (i + 1) / nu
                    b0, b1 = v0s + (v1s - v0s) * j / nv, v0s + (v1s - v0s) * (j + 1) / nv
                    for pt in parts:
                        pc = [(a0, b0, 0.0, 0.0), (a1, b0, 0.0, 0.0), (a1, b1, 0.0, 0.0), (a0, b1, 0.0, 0.0)]
                        for e in range(len(pt)):
                            pc = PS._clip(pc, pt[e], pt[(e + 1) % len(pt)], True)
                            if len(pc) < 3:
                                break
                        if len(pc) >= 3 and abs(PS._area2_any(pc)) > 1e-4:
                            out += [tuple((p[0], p[1]) for p in q) for q in PS.as_quads(pc)]
            return out
        if self.round:
            segs = max(16, min(64, int(2 * math.pi * max(self.w, self.d) / cell)))
            rings = max(2, min(24, int(max(self.w, self.d) / cell)))
            for i in range(rings):
                r0, r1 = i / rings, (i + 1) / rings
                for k in range(segs):
                    a0, a1 = 2 * math.pi * k / segs, 2 * math.pi * (k + 1) / segs
                    out.append(tuple((self.w * r * math.cos(a), self.d * r * math.sin(a))
                                     for r, a in ((r0, a0), (r1, a0), (r1, a1), (r0, a1))))
            return out
        nu, nv = max(1, min(60, int(math.ceil(2 * self.w / cell)))), max(1, min(60, int(math.ceil(2 * self.d / cell))))
        for i in range(nu):
            for j in range(nv):
                u0, u1 = -self.w + 2 * self.w * i / nu, -self.w + 2 * self.w * (i + 1) / nu
                v0, v1 = -self.d + 2 * self.d * j / nv, -self.d + 2 * self.d * (j + 1) / nv
                out.append(((u0, v0), (u1, v0), (u1, v1), (u0, v1)))
        return out


# Fences and rails (a road's "wall_style"): what racers see in place of a wall; the collision stays the wall (WALL_H
# high on the verge's edge). Each style: boxes along the wall's foot line, in (texture key, quad, uvs); the textures
# are made here (fence_textures: wood, metal, concrete; ours, no game files)
WALL_STYLES = ('wall', 'fence', 'rail', 'barrier')
POST_EVERY = 4.0


def _box(a, b, w0, w1, y0, y1, nrm, out_side=True):
    """A box along the line a -> b (x, y, z feet; y0, y1 over each foot), from w0 to w1 out from the line along nrm
    (x, z; negative = inward): its inner, outer and top faces (and both ends) as (quad, uvs), uvs in world units."""
    def P(p, w, y):
        return (p[0] - nrm[0] * w, p[1] + y, p[2] - nrm[1] * w)
    ln = math.dist((a[0], a[2]), (b[0], b[2]))
    h = y1 - y0
    t = abs(w1 - w0)
    faces = [((P(a, w0, y0), P(b, w0, y0), P(b, w0, y1), P(a, w0, y1)), (nrm[0], 0.0, nrm[1]), ln, h),
             ((P(b, w1, y0), P(a, w1, y0), P(a, w1, y1), P(b, w1, y1)), (-nrm[0], 0.0, -nrm[1]), ln, h),
             ((P(a, w0, y1), P(b, w0, y1), P(b, w1, y1), P(a, w1, y1)), (0.0, 1.0, 0.0), ln, t)]
    if out_side:
        faces += [((P(a, w1, y0), P(a, w0, y0), P(a, w0, y1), P(a, w1, y1)), (a[0] - b[0], 0.0, a[2] - b[2]), t, h),
                  ((P(b, w0, y0), P(b, w1, y0), P(b, w1, y1), P(b, w0, y1)), (b[0] - a[0], 0.0, b[2] - a[2]), t, h)]
    out = []
    for q, want, u, v in faces:
        out.append(_facing(q, ((0, v), (u, v), (u, 0), (0, 0)), want))
    return out


def fence_piece(style, p0, p1, inward, d0, ln):
    """The fence / rail / barrier quads for one wall piece p0 -> p1 (feet on the verge's edge), d0 along its side so
    far (posts every POST_EVERY along the side). [(texture key, (quad, uvs))]"""
    out = []
    def lerp(t):
        return tuple(p0[k] + (p1[k] - p0[k]) * t for k in range(3))
    def posts(half, top, key, back=0.0):
        k = math.floor(d0 / POST_EVERY) + 1
        while k * POST_EVERY <= d0 + ln + 1e-6:
            t = (k * POST_EVERY - d0) / ln
            c = lerp(t)
            dx, dz = (p1[0] - p0[0]) / ln * half, (p1[2] - p0[2]) / ln * half
            a, b = (c[0] - dx, c[1], c[2] - dz), (c[0] + dx, c[1], c[2] + dz)
            out.extend((key, q) for q in _box(a, b, back, back + 2 * half, -0.5, top, inward))
            k += 1
    if style == 'fence':                       # wooden: posts and two boards, the boards' inner face on the line
        posts(0.3, 3.4, 'wood', 0.05)
        for y0, y1 in ((1.0, 1.7), (2.3, 3.0)):
            out.extend(('wood', q) for q in _box(p0, p1, 0.0, 0.2, y0, y1, inward, False))
    elif style == 'rail':                      # a metal guard rail: posts and a deep beam at 1-2
        posts(0.15, 2.0, 'metal', 0.35)
        out.extend(('metal', q) for q in _box(p0, p1, 0.0, 0.3, 1.0, 2.0, inward, False))
    elif style == 'barrier':                   # a concrete block wall, 2.6 high and 1 thick
        out.extend(('concrete', q) for q in _box(p0, p1, 0.0, 1.0, -0.5, 2.6, inward, False))
    return out


def fence_textures():
    """The fences' textures (ours): [(key, name, w, h, RGBA bytes)], 64 x 64, ~4 units a repeat."""
    import random
    rnd = random.Random(11)
    out = []
    W = H = 64
    px = bytearray()                           # wood: brown with grain along u
    for y in range(H):
        g = rnd.randint(-12, 12)
        for x in range(W):
            n = g + rnd.randint(-6, 6) + (8 if (y // 5) % 3 == 0 else 0)
            px += bytes((max(0, min(255, 120 + n)), max(0, min(255, 82 + n)), max(0, min(255, 48 + n // 2)), 255))
    out.append(('wood', 'tt_fence_wood', W, H, bytes(px)))
    px = bytearray()                           # metal: light grey, a bright band and two dark grooves
    for y in range(H):
        for x in range(W):
            g = 175 + rnd.randint(-5, 5) + (35 if 24 <= y < 34 else 0) - (55 if y in (12, 13, 50, 51) else 0)
            px += bytes((max(0, min(255, g)), max(0, min(255, g + 2)), max(0, min(255, g + 8)), 255))
    out.append(('metal', 'tt_fence_metal', W, H, bytes(px)))
    px = bytearray()                           # concrete: grey grain, a dark joint every repeat, red and white top band
    for y in range(H):
        for x in range(W):
            g = 160 + rnd.randint(-14, 14)
            c = (g, g, g - 4)
            if x < 2:
                c = (90, 90, 88)
            if y < 8:
                c = (200, 40, 40) if (x // 16) % 2 == 0 else (235, 235, 230)
            px += bytes(c) + b'\xff'
    out.append(('concrete', 'tt_fence_concrete', W, H, bytes(px)))
    return out


# The piece kit (plan 4.3; objects of type "piece"): ramps and jumps the user places anywhere (on a road, a verge, a
# room or the ground), each {"kind", "x", "z", "yaw", "width", "length", "height"}: (x, z) its middle, yaw in degrees
# (the way up: forward = (sin, cos)). It sits on what is under it (each vertex on the surface / terrain there), so it
# follows a road's slope. Its top is road (the look's road material), its sides and a drop at its end are walls.
PIECE_KINDS = {                       # kind: (width, length, height) by default, its name
    'kicker': ((12.0, 8.0, 3.0), 'Kicker'),          # short and curving up steeply: a high little jump
    'ramp': ((16.0, 24.0, 5.0), 'Ramp'),             # a straight slope up to a drop: a long jump
    'tabletop': ((16.0, 48.0, 5.0), 'Table-top'),    # up, a flat top, down: jump it or drive over it
    'bump': ((14.0, 12.0, 1.5), 'Bump'),             # a smooth hump
    'loop': ((10.0, 24.0, 24.0), 'Loop'),            # a loop-the-loop (height: its diameter; length = height)
    'bridge': ((16.0, 100.0, 10.0), 'Bridge'),       # up, over, down (BRIDGE_RAMP, eased); a themed one is open under
                                                     # its middle (0.3-0.7 of its length): drive under it at 10 high
    'shack': ((10.0, 8.0, 4.0), 'Shack'),            # buildings (themed only, piecesets.py): height = to the eaves,
    'house': ((14.0, 12.0, 8.0), 'House'),           # the door on its front (forward)
}
BUILDING_KINDS = ('shack', 'house')
PIECE_LIMITS = {'width': (4.0, 60.0), 'length': (4.0, 120.0), 'height': (0.5, 40.0)}   # (height was 12 until 2026-12-04)
BUILDING_LIMITS = {'width': (4.0, 40.0), 'length': (4.0, 40.0), 'height': (2.5, 24.0)}
BRIDGE_RAMP = 0.38                    # a bridge's way up / down: this much of its length each, eased in and out
LOOP_LIMITS = {'width': (6.0, 24.0), 'height': (12.0, 60.0)}
LOOP_SEGS = 72                        # quads round a loop
LOOP_GAP = 6.0                        # the way out beside the way in: this far apart (their edges)
LOOP_LEAD = 12.0                      # the racing line keeps to the way out this far past the loop's far end
LOOP_AI = 'through'                   # the racing line at a loop: 'through' it (the way in, nodes round it, the way out;
                                      # the game's AI steers by the plan view and brakes once the top half points it
                                      # back, so the port keeps AI racers' throttle on in loops: port/runtime/ailoop.c
                                      # with the pack's loops.txt, 2026-12-03) or 'past' it (beside it, on the side
                                      # with more room: for a game without that fix)
LOOP_PASS = 10.0                      # 'past': the line this far from the loop's foot (with 6, AI racers pushed about
                                      # by the others still drove into its way in now and then)
LOOP_RUNUP = 40.0                     # 'past': the line keeps beside the loop's way in this far before it (its speed
                                      # pad: an AI racer on it at 69 could not turn off before the loop, 2026-12-03)
LOOP_NODE_STEP = math.pi / 4          # the racing line round a loop: a node every this much of the circle (in 3D: the
                                      # game's AI brakes when its next node is behind or under its nose, 2026-12-03)
LOOP_DIVIDER = (2.0, 4.0, 6.0)        # a low wall between the two ways: its height, from this far before the loop's
                                      # back end to this far past its front end
LOOP_RAIL = 1.5                       # the rails along both edges (towards the loop's middle)
PIECE_STEP = 1.5                      # along the piece: a row of quads every ~1.5
PIECE_LIFT = 0.03                     # over the surface (where the piece is level with it: no fighting)
PIECE_WALL_MIN = 0.5                  # side walls collide where the top is this far up (lower: driven over)


def piece_size(o):
    """(kind, width, length, height) of a "piece" object, defaults filled in and kept within PIECE_LIMITS."""
    kind = o.get('kind') if o.get('kind') in PIECE_KINDS else 'kicker'
    d = PIECE_KINDS[kind][0]
    out = [kind]
    for k, key in enumerate(('width', 'length', 'height')):
        lo, hi = (BUILDING_LIMITS if kind in BUILDING_KINDS else PIECE_LIMITS)[key]
        try:
            v = float(o.get(key, d[k]))
        except (TypeError, ValueError):
            v = d[k]
        out.append(max(lo, min(hi, v)))
    if kind == 'loop':                                    # (its own limits; as long as it is high)
        out[1] = max(LOOP_LIMITS['width'][0], min(LOOP_LIMITS['width'][1], out[1]))
        try:
            h = float(o.get('height', d[2]))
        except (TypeError, ValueError):
            h = d[2]
        out[3] = max(LOOP_LIMITS['height'][0], min(LOOP_LIMITS['height'][1], h))
        out[2] = out[3]
    return tuple(out)


def loop_frame(o, ground):
    """A loop piece's frame: (x, y0, z, fx, fz, R, W, D): its way in at (x, y0, z) on the road, forward (fx, fz),
    radius R, road width W, the way out D to the right of the way in (as loop_quads builds it)."""
    kind, W, L, H = piece_size(o)
    x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
    yaw = math.radians(float(o.get('yaw', 0.0)))
    y = float(o['y']) if (o.get('rigid') and 'y' in o) else ground(x, z)   # (at its own height: it can be lifted - user
    return x, y + PIECE_LIFT, z, math.sin(yaw), math.cos(yaw), H / 2, W, W + LOOP_GAP   # 2026-12-09, "Loop shape can't be lifted up in the air")


def loop_quads(o, ground):
    """A "loop" piece: (road, rails), each [(quad, uvs)]. The road goes round a vertical circle (diameter: its height)
    in the piece's forward direction, starting at its (x, z) on the ground and moving right as it goes (the way out
    width + LOOP_GAP right of the way in). Every quad's face (its -(b-a)x(c-a), the collision's convention) points
    into the loop: towards the circle's middle for the road, towards the road for the rails. The whole loop sits on
    the ground at (x, z)."""
    kind, W, L, H = piece_size(o)
    R = H / 2
    x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
    yaw = math.radians(float(o.get('yaw', 0.0)))
    fx, fz = math.sin(yaw), math.cos(yaw)
    rx, rz = fz, -fx
    y0 = loop_frame(o, ground)[1]                         # (rigid: its own height)
    D = W + LOOP_GAP

    def P(th, w, up=0.0):
        s, y = R * math.sin(th) - math.sin(th) * up, R * (1.0 - math.cos(th)) + math.cos(th) * up
        lat = D * th / (2 * math.pi) + w
        return (x + fx * s + rx * lat, y0 + y, z + fz * s + rz * lat)

    def facing(q, t, want):                               # the face -(b-a)x(c-a) along want
        a, b, c = q[0], q[1], q[2]
        u = [b[k] - a[k] for k in range(3)]
        v = [c[k] - a[k] for k in range(3)]
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        if -(n[0] * want[0] + n[1] * want[1] + n[2] * want[2]) < 0:
            return tuple(q[::-1]), tuple(t[::-1])
        return tuple(q), tuple(t)
    road, rails = [], []
    arc = 2 * math.pi * R / LOOP_SEGS
    for k in range(LOOP_SEGS):
        a, b = 2 * math.pi * k / LOOP_SEGS, 2 * math.pi * (k + 1) / LOOP_SEGS
        m = (a + b) / 2
        inward = (-math.sin(m) * fx, math.cos(m), -math.sin(m) * fz)
        q = (P(a, -W / 2), P(b, -W / 2), P(b, W / 2), P(a, W / 2))
        road.append(facing(q, ((-W / 2, k * arc), (-W / 2, (k + 1) * arc), (W / 2, (k + 1) * arc), (W / 2, k * arc)), inward))
        for sg in (-1.0, 1.0):
            q = (P(a, sg * W / 2), P(b, sg * W / 2), P(b, sg * W / 2, LOOP_RAIL), P(a, sg * W / 2, LOOP_RAIL))
            rails.append(facing(q, ((k * arc, LOOP_RAIL), ((k + 1) * arc, LOOP_RAIL), ((k + 1) * arc, 0.0), (k * arc, 0.0)),
                                (-sg * rx, 0.0, -sg * rz)))
    # the divider: a low wall (both faces) halfway between the two ways, along the loop's foot: karts out of the loop
    # do not drift onto the way in's start (level with the ground), karts on their way in do not drift under the way out
    dh, d0, d1 = LOOP_DIVIDER
    n = max(2, int(math.ceil((2 * R + d0 + d1) / 4.0)))
    for k in range(n):
        sa, sb = -R - d0 + (2 * R + d0 + d1) * k / n, -R - d0 + (2 * R + d0 + d1) * (k + 1) / n
        A = (x + fx * sa + rx * D / 2, z + fz * sa + rz * D / 2)
        B = (x + fx * sb + rx * D / 2, z + fz * sb + rz * D / 2)
        q = ((A[0], y0 - 0.5, A[1]), (B[0], y0 - 0.5, B[1]), (B[0], y0 + dh, B[1]), (A[0], y0 + dh, A[1]))
        t = ((sa, 0.0), (sb, 0.0), (sb, dh + 0.5), (sa, dh + 0.5))
        rails.append(facing(q, t, (rx, 0.0, rz)))
        rails.append(facing(q, t, (-rx, 0.0, -rz)))
    return road, rails


def piece_profile(kind, t, H):
    """The top's height over the surface at t (0 the start, 1 the end)."""
    if kind == 'kicker':
        return H * t * t
    if kind == 'ramp':
        return H * t
    if kind == 'tabletop':
        return H * min(1.0, t / 0.3, (1.0 - t) / 0.3)
    if kind == 'bridge':                                  # (eased: the slope grows over 0.3 of the way up, then shrinks)
        u, b = min(1.0, min(t, 1.0 - t) / BRIDGE_RAMP), 0.3
        s = 1.0 / (1.0 - b)
        if u < b:
            return H * s * u * u / (2 * b)
        if u > 1.0 - b:
            return H * (1.0 - s * (1.0 - u) ** 2 / (2 * b))
        return H * s * (u - b / 2)
    if kind in BUILDING_KINDS:                            # (a box: only ever drawn plain by mistake)
        return H
    return H * (1.0 - math.cos(2 * math.pi * t)) / 2      # bump


PIECE_REACH = 4.0      # a piece's corners follow surfaces at most this far under its own height (its middle's): a lower
                       # road under its end is not reached (user 2026-12-09: "ramps that go off the road stretch downwards
                       # if there's a road below them. Disable the stretching of the ramps, kickers, bumps, table-tops")


def piece_ground(o, ground):
    """ground(x, z) for a piece: the surface there, or its own height (rigid: its y, else the surface under its middle)
    where that lies more than PIECE_REACH lower."""
    x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
    ref = float(o['y']) if (o.get('rigid') and 'y' in o) else ground(x, z)

    def g(px, pz):
        v = ground(px, pz)
        return ref if v < ref - PIECE_REACH else v
    return g


def piece_quads(o, ground):
    """A "piece" object's quads: (top, sides, drop), each [(quad, uvs)] (uvs in world units), every quad facing out.
    ground(x, z) -> the surface height there."""
    ground = piece_ground(o, ground)
    kind, W, L, H = piece_size(o)
    x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
    yaw = math.radians(float(o.get('yaw', 0.0)))
    fx, fz = math.sin(yaw), math.cos(yaw)
    rx, rz = fz, -fx
    ns = max(4, int(math.ceil(L / PIECE_STEP)))
    nw = max(1, int(math.ceil(W / 6.0)))
    S = [L * i / ns for i in range(ns + 1)]
    Wk = [-W / 2 + W * j / nw for j in range(nw + 1)]
    base, top = [], []
    y0 = (float(o['y']) if 'y' in o else ground(x, z)) if o.get('rigid') else None   # "rigid": its own shape at its height
    for i, sv in enumerate(S):
        h = piece_profile(kind, i / ns, H) + PIECE_LIFT
        rb, rt = [], []
        for w in Wk:
            px, pz = x + fx * (sv - L / 2) + rx * w, z + fz * (sv - L / 2) + rz * w
            g = ground(px, pz)
            if y0 is not None:                                # (its sides reach down to the ground where that is lower)
                rb.append((px, min(g, y0), pz))
                rt.append((px, y0 + h, pz))
                continue
            rb.append((px, g, pz))
            rt.append((px, g + h, pz))
        base.append(rb)
        top.append(rt)
    tops, sides, drop = [], [], []
    ymax = max(p[1] for r in top for p in r)                  # (its sides' / end's v: down from its highest point, upright
    #                                                           on the wall - was the next column's height, sheared; user
    #                                                           2026-12-10: "Ramp side texture messed up")
    for i in range(ns):
        for j in range(nw):
            q = (top[i][j], top[i + 1][j], top[i + 1][j + 1], top[i][j + 1])
            tops.append(_facing(q, ((Wk[j], S[i]), (Wk[j], S[i + 1]), (Wk[j + 1], S[i + 1]), (Wk[j + 1], S[i])), (0.0, 1.0, 0.0)))
        for j, sg in ((0, -1.0), (nw, 1.0)):                  # the sides (down under the surface: no gap on a slope)
            a, b, c, d = base[i][j], base[i + 1][j], top[i + 1][j], top[i][j]
            q = ((a[0], a[1] - 0.5, a[2]), (b[0], b[1] - 0.5, b[2]), c, d)
            up = max(c[1] - b[1], d[1] - a[1]) - PIECE_LIFT
            sides.append((_facing(q, tuple((s_, ymax - p[1]) for s_, p in zip((S[i], S[i + 1], S[i + 1], S[i]), q)), (rx * sg, 0.0, rz * sg)), up))
    if kind in ('kicker', 'ramp'):                            # the drop at its end
        for j in range(nw):
            a, b, c, d = base[ns][j], base[ns][j + 1], top[ns][j + 1], top[ns][j]
            q = ((a[0], a[1] - 0.5, a[2]), (b[0], b[1] - 0.5, b[2]), c, d)
            drop.append(_facing(q, tuple((w_, ymax - p[1]) for w_, p in zip((Wk[j], Wk[j + 1], Wk[j + 1], Wk[j]), q)), (fx, 0.0, fz)))
    return tops, sides, drop


def piece_collision(o, ground):
    """A piece's collision: (floors, walls) [(quad, uvs)]: its top; its sides where they stand PIECE_WALL_MIN up, and
    its drop."""
    tops, sides, drop = piece_quads(o, ground)
    return tops, [q for q, up in sides if up >= PIECE_WALL_MIN] + drop


def piece_textures():
    """The pieces' textures (ours): [(key, name, w, h, RGBA bytes)], 64 x 64. top: planks across the way (u across,
    v along: a board every 1 of 4 units' repeat), a yellow edge band; side: darker wood."""
    import random
    rnd = random.Random(23)
    W = H = 64
    px = bytearray()
    for y in range(H):
        g = rnd.randint(-10, 10)
        for x in range(W):
            n = g + rnd.randint(-5, 5)
            c = (150 + n, 112 + n, 70 + n // 2)
            if y % 16 in (0, 1):
                c = (70, 50, 32)                              # (the gap between boards)
            px += bytes(max(0, min(255, v)) for v in c) + b'\xff'
    out = [('top', 'tt_piece_top', W, H, bytes(px))]
    px = bytearray()
    for y in range(H):
        for x in range(W):
            n = rnd.randint(-8, 8) + (10 if (x // 6) % 3 == 0 else 0)
            c = (96 + n, 66 + n, 40 + n // 2)
            if x % 32 in (0, 1):
                c = (50, 36, 24)
            px += bytes(max(0, min(255, v)) for v in c) + b'\xff'
    out.append(('side', 'tt_piece_side', W, H, bytes(px)))
    return out


# How often the AI takes a branch off the race route (RE-E7, 0x8018BDA4): when it passes a checkpoint it plans its way
# to the next one with an A* over the racing line where each link costs its route (the link's first field) plus a
# random 0..128 (0x800AFA90, the AI's settings: racer AI +0x94). So a branch is taken with the odds that its routes plus
# its links' random parts come to less than the race route's between the fork and the merge (normal approximation:
# each random part has mean 64 and variance 1386.7). The fork link's route is set so the odds come out as asked.
AI_ODDS = {'often': 0.75, 'sometimes': 0.4, 'rarely': 0.12, 'never': 0.0}
AI_RANDOM = 128


def ai_branch_odds(links, nrace, road, first, last, fork, merge):
    """Set the route of the fork link of `road` (a branch from race-route section `fork` to `merge`, sections first..last)
    so the AI takes it with AI_ODDS[road.ai] ('length': as its length says). Returns (road index, odds by length, odds)."""
    from statistics import NormalDist
    def link(si, tgt):
        return next(k for k, l in enumerate(links[si]) if (l[1] & 0xFF) == tgt)
    A, na, x = 0, 0, fork
    while True:                                   # the race route from the fork to the merge
        nx = (x + 1) % nrace
        A += links[x][link(x, nx)][0]
        na += 1
        x = nx
        if x == merge or na > nrace:
            break
    kf = link(fork, first)
    B = links[fork][kf][0] + sum(links[q][link(q, q + 1)][0] for q in range(first, last)) + links[last][link(last, merge)][0]
    nb = last - first + 2
    mean = AI_RANDOM / 2.0
    sd = (((AI_RANDOM + 1) ** 2 - 1) / 12.0 * (na + nb)) ** 0.5
    def p_take(extra):
        return 1.0 - NormalDist(A - B - extra + mean * (na - nb), sd).cdf(0.0)
    by_len = p_take(0)
    want = AI_ODDS.get(road.ai)
    if want is None:                              # a percentage ("55"), else 'length'
        try:
            want = min(0.99, max(0.0, float(road.ai.rstrip('%')) / 100.0))
        except ValueError:
            return road.spec_index, by_len, by_len
    l = links[fork][kf]
    if want <= 0.0:
        extra = 0x7FFF - l[0]
    else:
        extra = A - B + mean * (na - nb) - sd * NormalDist().inv_cdf(want)
    route = max(0, min(0x7FFF, int(round(l[0] + extra))))
    links[fork][kf] = (route,) + tuple(l[1:])
    return road.spec_index, by_len, p_take(route - l[0])


class Network:
    """All roads (race route first), the rooms, and how they meet."""

    def __init__(self, roads, TT, rooms=(), hazards=(), zones=()):
        self.TT, self.rooms = TT, list(rooms)
        self.zones = list(zones)
        self.hazards = []
        self.race = roads[0]
        self.all_roads = list(roads)                         # (with a ghost race route: it first)
        self.roads = [r for r in roads if not r.ghost]       # the roads that are built (a ghost route is not)
        self.others = [r for r in self.roads if r is not self.race]
        self.splits = [r for r in roads if getattr(r, 'split', None) is not None]   # (ghosts: branches only)
        self.vmax_all = max(r.verge for r in roads)
        self.grid = {}
        for r in self.roads:
            for i, p in enumerate(r.c):
                if r.in_gap[i]:
                    continue
                self.grid.setdefault((int(p[0] // GRID), int(p[2] // GRID)), []).append((r, i))
        self.notes = []
        # (a race route that follows the ground shapes nothing: not its heights either, unless there is nothing else -
        #  2026-12-08, moving the racing line moved a pit's floor; editor ground.h the same)
        shaping = [r for r in roads if not getattr(r, 'free', False)] or list(roads)
        self.catch_y = min([p[1] for r in shaping for p in r.c] + [rm.y for rm in self.rooms] +
                           [zn.bottom() for zn in self.zones]) - 25.0   # testtrack's catch plane
        self._sections()
        self._ease_heights()
        self._seg_grid()
        self._flatten()
        self._raised()
        self._clip_walls()
        self._clip_room_walls()
        self._open_edges()
        for hz in hazards:                                  # on the road surface found there (the highest)
            hits = [h for b, j, kind, h in self.surface(hz.x, hz.z, 0.0) if kind == 'road']
            if hz.y is None:
                hz.y = max(hits) if hits else None
            if hz.y is not None:
                self.hazards.append(hz)
        self._steer()

    # ---- neighbours
    def near(self, x, z, reach):
        r = int(reach // GRID) + 1
        cx, cz = int(x // GRID), int(z // GRID)
        for gx in range(cx - r, cx + r + 1):
            for gz in range(cz - r, cz + r + 1):
                for item in self.grid.get((gx, gz), ()):
                    yield item

    def other(self, a, i, b, j, d=None):
        return a is not b or a.other_part(i, j, d)

    def prio_less(self, b, j, a, i):
        """(b, j) comes before (a, i): an earlier road, or the earlier part of the same road."""
        return b.order < a.order or (b is a and j < i)

    # ---- cross-sections (trackbuild.sections, for every road)
    def _sections(self):
        roads = self.roads
        # where road surfaces overlap at about the same height (a joint or crossing), and the stretch around it: no
        # shared divide there (the walls are cut at the other road instead)
        zone = {id(r): [False] * r.n for r in roads}
        hit = {id(r): [] for r in roads}
        for a in roads:
            for i, p in enumerate(a.c):
                if a.in_gap[i]:
                    continue
                for b, j in self.near(p[0], p[2], a.road + MAX_WIDTH + 1):
                    q = b.c[j]
                    if abs(q[1] - p[1]) >= BRIDGE_CLEAR:
                        continue
                    d = math.hypot(q[0] - p[0], q[2] - p[2])
                    if d < a.road + b.road and self.other(a, i, b, j, d):
                        hit[id(a)].append(i)
                        break
        for a in roads:
            for i, p in enumerate(a.c):
                if any(rm.inside(p[0], p[2], -a.verge) and abs(rm.y - p[1]) < BRIDGE_CLEAR for rm in self.rooms):
                    hit[id(a)].append(i)                          # (in or at a room)
        for a in roads:
            pad = a.verge + self.vmax_all
            for i in hit[id(a)]:
                for k in range(a.n):
                    if a.along(i, k) <= pad:
                        zone[id(a)][k] = True
        self.joined = {id(r): bool(hit[id(r)]) for r in roads}
        # shared divides: another part close by at about the same height, side by side
        for a in roads:
            za = zone[id(a)]
            for i, p in enumerate(a.c):
                if a.in_gap[i]:
                    continue
                if za[i]:
                    continue
                li = a.L[i]
                for b, j in self.near(p[0], p[2], a.verge + self.vmax_all + WALL_GAP):
                    if zone[id(b)][j]:
                        continue
                    q = b.c[j]
                    if abs(q[1] - p[1]) >= BRIDGE_CLEAR:
                        continue
                    dx, dz = q[0] - p[0], q[2] - p[2]
                    d = math.hypot(dx, dz)
                    if d >= a.verge + b.verge + WALL_GAP or not self.other(a, i, b, j, d):
                        continue
                    side = 0 if dx * li[0] + dz * li[2] >= 0 else 1
                    share = d * a.verge / (a.verge + b.verge)
                    a.vg[i][side] = min(a.vg[i][side], max(a.road + 1.0, share - WALL_GAP / 2))
        for a in roads:
            self._bends(a)

    @staticmethod
    def _taper(a, side):
        """The inside narrowing changes by at most BEND_TAPER per unit along the road (both ways; a loop: twice
        round), so the road edge and the wall stay even: no step makes the next edge piece turn sharply."""
        n, rd, vg = a.n, a.rd, a.vg
        d = [math.dist((a.c[i][0], a.c[i][2]), (a.c[(i + 1) % n][0], a.c[(i + 1) % n][2])) * BEND_TAPER for i in range(n)]
        for v in (rd, vg):
            for _ in range(2 if a.closed else 1):
                for i in (range(n) if a.closed else range(1, n)):
                    v[i][side] = min(v[i][side], v[i - 1][side] + d[i - 1])
                for i in (range(n - 1, -1, -1) if a.closed else range(n - 2, -1, -1)):
                    v[i][side] = min(v[i][side], v[(i + 1) % n][side] + d[i])
            if v is rd:
                for i in range(n):
                    vg[i][side] = max(vg[i][side], rd[i][side] + 1.0)

    def _bends(self, a):
        """Tight bends narrow the inside verge, then the road's inside half, tapering in and out (_taper); the exact
        pass makes every half-road and verge quad convex and the right way round and every edge piece run within
        WALL_TURN of the road."""
        n, road = a.n, a.road
        rd, vg = a.rd, a.vg
        for i in range(n):
            if not a.closed and (i < 4 or i > n - 5):
                continue
            p, q, s = a.c[(i - 4) % n], a.c[i], a.c[(i + 4) % n]
            r = bend_radius(p, q, s)
            if r < a.verge + 3:
                mx, mz = (p[0] + s[0]) / 2 - q[0], (p[2] + s[2]) / 2 - q[2]
                side = 0 if mx * a.L[i][0] + mz * a.L[i][2] >= 0 else 1
                if r < road + 3:
                    rd[i][side] = min(rd[i][side], max(MIN_HALF, r - 3.0))
                vg[i][side] = min(vg[i][side], max(rd[i][side] + 1.0, r - 3.0))
        ok_dir = math.cos(math.radians(WALL_TURN))
        for side, sg in ((0, 1.0), (1, -1.0)):
            self._taper(a, side)
            def pt(k, o):
                c, l = a.c[k], a.L[k]
                return (c[0] + l[0] * o * sg, c[2] + l[2] * o * sg)

            def good(i, j, inner_i, inner_j, outer_i, outer_j):
                ei, ej = pt(i, outer_i), pt(j, outer_j)
                sx, sz = ej[0] - ei[0], ej[1] - ei[1]
                tx, tz = a.c[j][0] - a.c[i][0], a.c[j][2] - a.c[i][2]
                along = sx * tx + sz * tz >= ok_dir * math.hypot(sx, sz) * math.hypot(tx, tz)
                return along and convex_xz([pt(i, inner_i), pt(j, inner_j), ej, ei], sg)
            # (the failing pieces are found first, then pulled in: pulling in as it went made the next piece fail on the
            # step itself, and the narrowing ran on down the whole road - 2026-12-05, user: "Why does the right side of
            # the road have a thick grass edge and the left side doesn't?": the inside half after a hairpin 17.9 of 31
            # for 160 units; the taper makes the steps even between rounds)
            for _ in range(400):
                changed = False
                pull = set()
                for i in range(a.segs):
                    j = a.seg_end(i)
                    if not good(i, j, 0.0, 0.0, rd[i][side], rd[j][side]):
                        pull.update((i, j))
                for k in pull:
                    if rd[k][side] > MIN_HALF + 1e-4:
                        rd[k][side] = MIN_HALF + (rd[k][side] - MIN_HALF) * 0.75
                        changed = True
                for k in range(n):
                    vg[k][side] = max(vg[k][side], rd[k][side] + 1.0)
                pull = set()
                for i in range(a.segs):
                    j = a.seg_end(i)
                    if not good(i, j, rd[i][side], rd[j][side], vg[i][side], vg[j][side]):
                        pull.update((i, j))
                for k in pull:
                    fl = rd[k][side] + 1.0
                    if vg[k][side] > fl + 1e-4:
                        vg[k][side] = fl + (vg[k][side] - fl) * 0.75
                        changed = True
                if not changed:
                    break
                self._taper(a, side)

    # ---- footprints: the road-half and verge quads of every segment, found through a grid
    def _seg_grid(self):
        self.sgrid = {}
        for r in self.roads:
            r.edge = [[r.at(i, s, r.rd[i][s]) for s in (0, 1)] for i in range(r.n)]
            r.outer = [[r.at(i, s, r.vg[i][s]) for s in (0, 1)] for i in range(r.n)]
            for i in range(r.segs):
                if r.gap[i]:
                    continue                                     # (a jump: no road there)
                j = r.seg_end(i)
                ps = [r.outer[i][0], r.outer[i][1], r.outer[j][0], r.outer[j][1]]
                x0, x1 = min(p[0] for p in ps), max(p[0] for p in ps)
                z0, z1 = min(p[2] for p in ps), max(p[2] for p in ps)
                # (its box round every point of its quads, 1 over: surface() skips it when the point is outside -
                #  the same answers, fewer quad tests; 2026-12-09, faster exports)
                qs = ps + [r.c[i], r.c[j], r.edge[i][0], r.edge[i][1], r.edge[j][0], r.edge[j][1]]
                bx0, bx1 = min(p[0] for p in qs) - 1.0, max(p[0] for p in qs) + 1.0
                bz0, bz1 = min(p[2] for p in qs) - 1.0, max(p[2] for p in qs) + 1.0
                for gx in range(int(x0 // GRID), int(x1 // GRID) + 1):
                    for gz in range(int(z0 // GRID), int(z1 // GRID) + 1):
                        self.sgrid.setdefault((gx, gz), []).append((r, i, bx0, bx1, bz0, bz1))

    def surface(self, x, z, eps=0.05):
        """[(road, segment, 'road' / 'verge', surface height)] of every footprint the point lies in."""
        out = []
        for rm in self.rooms:
            if rm.inside(x, z, eps):
                out.append((rm, 0, 'road', rm.y))
        for r, i, bx0, bx1, bz0, bz1 in self.sgrid.get((int(x // GRID), int(z // GRID)), ()):
            if x < bx0 or x > bx1 or z < bz0 or z > bz1:
                continue
            j = r.seg_end(i)
            ci, cj = r.c[i], r.c[j]
            sx, sz = cj[0] - ci[0], cj[2] - ci[2]
            ln2 = sx * sx + sz * sz or 1.0
            s = max(0.0, min(1.0, ((x - ci[0]) * sx + (z - ci[2]) * sz) / ln2))
            h = ci[1] + (cj[1] - ci[1]) * s
            px, pz = ci[0] + sx * s, ci[2] + sz * s
            if math.hypot(x - px, z - pz) < 0.5 and min(r.rd[i]) > 0.5:
                out.append((r, i, 'road', h))                  # on the centre line (the two halves' shared edge)
                continue
            for side in (0, 1):
                Ei, Ej, Vi, Vj = r.edge[i][side], r.edge[j][side], r.outer[i][side], r.outer[j][side]
                if _in_quad(((ci[0], ci[2]), (cj[0], cj[2]), (Ej[0], Ej[2]), (Ei[0], Ei[2])), x, z, eps):
                    out.append((r, i, 'road', h + r.bank_dy(i, j, s, x, z) if r.tb else h))
                    break
                if _in_quad(((Ei[0], Ei[2]), (Ej[0], Ej[2]), (Vj[0], Vj[2]), (Vi[0], Vi[2])), x, z, eps):
                    # across the verge: the share of the way from the road edge to the wall
                    de = abs((Ej[0] - Ei[0]) * (z - Ei[2]) - (Ej[2] - Ei[2]) * (x - Ei[0])) / (math.dist((Ei[0], Ei[2]), (Ej[0], Ej[2])) or 1.0)
                    dv = abs((Vj[0] - Vi[0]) * (z - Vi[2]) - (Vj[2] - Vi[2]) * (x - Vi[0])) / (math.dist((Vi[0], Vi[2]), (Vj[0], Vj[2])) or 1.0)
                    f = de / (de + dv) if de + dv > 1e-9 else 0.0
                    rise = (r.rise[i][side] + (r.rise[j][side] - r.rise[i][side]) * s) * self.TT.VERGE_RISE
                    out.append((r, i, 'verge', h + rise * f + (r.bank_dy(i, j, s, x, z) if r.tb else 0.0)))
                    break
        return out

    def others_at(self, a, i, x, z, y, eps=0.05):
        """Footprints at (x, z) of other parts than road a's cross-section i, within BRIDGE_CLEAR of height y."""
        out = []
        for b, j, kind, h in self.surface(x, z, eps):
            if abs(h - y) >= BRIDGE_CLEAR:
                continue
            if b is a and not getattr(a, 'is_room', False) and not a.other_part(i, j, math.hypot(a.c[i][0] - b.c[j][0], a.c[i][2] - b.c[j][2])):
                continue
            out.append((b, j, kind, h))
        return out

    # ---- heights at joints: the later road eases to the earlier one's surface
    def _ease_heights(self):
        self._seg_grid()
        for b in self.roads:
            target = [None] * b.n
            for j, p in enumerate(b.c):
                if b.in_gap[j]:
                    continue
                best = None
                for a, i, kind, h in self.others_at(b, j, p[0], p[2], p[1]):
                    if not self.prio_less(a, i, b, j):
                        continue
                    if best is None or (a.order, i) < (best[0].order, best[1]):
                        best = (a, i, h)
                if best:
                    target[j] = best[2]
            known = [j for j in range(b.n) if target[j] is not None]
            if not known:
                continue
            delta = [0.0] * b.n
            for j in known:
                delta[j] = target[j] - b.c[j][1]
            new = list(delta)
            for j in range(b.n):
                if target[j] is not None:
                    continue
                best, bw = 0.0, 0.0
                for k in known:
                    s = b.along(j, k)
                    L = max(30.0, abs(delta[k]) / EASE)
                    w = _smooth(1.0 - s / L)
                    if w > bw:
                        best, bw = delta[k] * w, w
                new[j] = best
            moved = max(abs(x) for x in new)
            for j in range(b.n):
                b.c[j][1] += new[j]
            if moved > 0.5:
                self.notes.append((b, max(range(b.n), key=lambda j: abs(new[j])), moved))
            self._seg_grid()

    # ---- verges flattened next to another road's surface (no lip at a joint)
    def _flatten(self):
        for a in self.roads:
            flat = [[False, False] for _ in range(a.n)]
            for i in range(a.n):
                if a.in_gap[i]:
                    continue
                for side in (0, 1):
                    for o in (a.rd[i][side], (a.rd[i][side] + a.vg[i][side]) / 2, a.vg[i][side]):
                        p = a.at(i, side, o)
                        if any(k == 'road' for _, _, k, _ in self.others_at(a, i, p[0], p[2], a.c[i][1])):
                            flat[i][side] = True
                            break
            for side in (0, 1):
                fl = [i for i in range(a.n) if flat[i][side]]
                for i in range(a.n):
                    d = min((abs(i - k) if not a.closed else min(abs(i - k), a.n - abs(i - k)) for k in fl), default=99)
                    a.rise[i][side] = min(1.0, d / 2.0)
        self._seg_grid()

    # ---- raised parts (a deck; the ground dips beneath)
    def _raised(self):
        for a in self.roads:
            vm = [max(v) for v in a.vg]
            r = [False] * a.n
            for i, p in enumerate(a.c):
                if a.in_gap[i]:
                    continue
                for b, j in self.near(p[0], p[2], 2 * self.vmax_all + 1 + 150):
                    q = b.c[j]
                    dh = p[1] - q[1]
                    if dh < 3.0:
                        continue
                    d = math.hypot(p[0] - q[0], p[2] - q[2])
                    if d < vm[i] + max(b.vg[j]) + 0.5 + dh / CUT_SLOPE and self.other(a, i, b, j, d):
                        r[i] = True
                        break
            a.raised = [r[i] or r[a.prv(i)] or r[a.nxt(i)] for i in range(a.n)]

    # ---- walls cut where they enter another part's footprint; open ends capped
    def _clip_walls(self):
        for a in self.roads:
            for side in (0, 1):
                for i in range(a.segs):
                    if a.gap[i]:
                        continue
                    j = a.seg_end(i)
                    Vi, Vj = a.outer[i][side], a.outer[j][side]

                    def blocked(t):
                        x, z = Vi[0] + (Vj[0] - Vi[0]) * t, Vi[2] + (Vj[2] - Vi[2]) * t
                        y = a.c[i][1] + (a.c[j][1] - a.c[i][1]) * t
                        k = i if t < 0.5 else j
                        return bool(self.others_at(a, k, x, z, y, eps=0.01))
                    ts = [k / 8 for k in range(9)]
                    bs = [blocked(t) for t in ts]
                    if not any(bs):
                        continue
                    cuts = [0.0]
                    for k in range(8):
                        if bs[k] != bs[k + 1]:
                            lo, hi = ts[k], ts[k + 1]
                            for _ in range(16):
                                m = (lo + hi) / 2
                                if blocked(m) == bs[k]:
                                    lo = m
                                else:
                                    hi = m
                            cuts.append((lo + hi) / 2)
                    cuts.append(1.0)
                    pieces = []
                    for k in range(len(cuts) - 1):
                        t0, t1 = cuts[k], cuts[k + 1]
                        if not blocked((t0 + t1) / 2) and math.dist((Vi[0], Vi[2]), (Vj[0], Vj[2])) * (t1 - t0) > 0.1:
                            pieces.append((t0, t1))
                    a.walls[side][i] = pieces
            a.caps = []
            if not a.closed:
                for e in (0, a.n - 1):
                    p = a.c[e]
                    if not self.others_at(a, e, p[0], p[2], p[1]):
                        a.caps.append(e)

    def _open_edges(self):
        """Open segments (off-road): no walls; the verge flat (no rise) at their cross-sections; an open end there gets
        no wall across (the racers drive off onto the ground)."""
        for a in self.roads:
            if a.flat_verge:                             # (edges narrower than 2: flat, no lip)
                a.rise = [[0.0, 0.0] for _ in range(a.n)]
            if not any(a.open):
                continue
            for i in range(a.segs):
                if a.open[i]:
                    a.walls[0][i], a.walls[1][i] = [], []
            for i in range(a.n):
                if a.sec_open(i):
                    a.rise[i] = [0.0, 0.0]
            a.caps = [e for e in a.caps if not a.sec_open(e)]

    def open_frames(self):
        """[(frame, verge)] of every cross-section beside an open segment (trackbuild's drivable ground)."""
        out = []
        for a in self.all_roads:                              # (a ghost route too: the ground along it is driven on)
            for i, f in enumerate(a.frames()):
                if a.sec_open(i) and not a.in_gap[i]:
                    out.append((f, max(a.vg[i])))
        return out

    def _pit_cells(self, q, t):
        """A floor quad near a pit as cells about PIT_CELL across (bilinear in the quad), clipped along the pits'
        outlines (pitshape.cut_cell: smooth, no staircase; UX 13); None when no pit is near."""
        pits = [hz for hz in self.hazards if hz.kind == 'pit']
        if not pits:
            return None
        xs, zs = [p[0] for p in q], [p[2] for p in q]
        ys = [p[1] for p in q]
        near = [hz for hz in pits if min(xs) - hz.r < hz.x < max(xs) + hz.r and min(zs) - hz.r < hz.z < max(zs) + hz.r
                and min(ys) - BRIDGE_CLEAR < hz.y < max(ys) + BRIDGE_CLEAR]
        if not near:
            return None
        nu = max(1, int(math.ceil(math.dist(q[0], q[1]) / PIT_CELL)))
        nv = max(1, int(math.ceil(math.dist(q[1], q[2]) / PIT_CELL)))

        def P(L, u, v):
            a = [L[0][c] + (L[1][c] - L[0][c]) * u for c in range(len(L[0]))]
            b = [L[3][c] + (L[2][c] - L[3][c]) * u for c in range(len(L[0]))]
            return tuple(a[c] + (b[c] - a[c]) * v for c in range(len(a)))
        import pitshape as PS
        parts, boxes = PS.parts_of([hz.pts for hz in near])
        out = []
        for iu in range(nu):
            for iv in range(nv):
                u0, u1, v0, v1 = iu / nu, (iu + 1) / nu, iv / nv, (iv + 1) / nv
                uvs = ((u0, v0), (u1, v0), (u1, v1), (u0, v1))
                cell = [P(q, u, v) for u, v in uvs]
                pieces = PS.cut_cell([(c[0], c[2], u, v) for c, (u, v) in zip(cell, uvs)], parts, boxes)
                if pieces is None:
                    out.append((tuple(cell), tuple(P(t, u, v) for u, v in uvs)))
                    continue
                for pc in pieces:
                    for qd in PS.as_quads(pc):
                        out.append((tuple((p[0], P(q, p[2], p[3])[1], p[1]) for p in qd), tuple(P(t, p[2], p[3]) for p in qd)))
        return out

    def on_grid(self, hz, start_frac):
        """The hazard reaches onto the start grid (the race route from GRID_BACK behind the start line to GRID_AHEAD
        past it, verge to verge): a racer starting over a pit breaks the whole race (its kart's position went NaN and
        the race never started)."""
        a = self.race
        k0 = int(round(start_frac * a.n)) % a.n
        for k in range(a.n):
            ahead = (a.arc[k] - a.arc[k0]) % a.length
            if ahead > GRID_AHEAD and a.length - ahead > GRID_BACK:
                continue
            if math.hypot(a.c[k][0] - hz.x, a.c[k][2] - hz.z) < max(a.vg[k]) + hz.r and abs(a.c[k][1] - hz.y) < BRIDGE_CLEAR:
                return True
        return False

    def zone_on_grid(self, zn, start_frac):
        """A deadly zone reaching the start grid (as on_grid: a racer starting in a respawn box has nowhere to go)."""
        if not zn.lethal:
            return False
        a = self.race
        k0 = int(round(start_frac * a.n)) % a.n
        for k in range(a.n):
            ahead = (a.arc[k] - a.arc[k0]) % a.length
            if ahead > GRID_AHEAD and a.length - ahead > GRID_BACK:
                continue
            if zn.touches(a.c[k][1]) and zn.inside(a.c[k][0], a.c[k][2], max(a.vg[k])):
                return True
        return False

    def off_grid(self, start_frac):
        """Pits and deadly zones on the start grid left out (the editor marks them as a problem); returns those left out."""
        out = [hz for hz in self.hazards if hz.kind == 'pit' and self.on_grid(hz, start_frac)]
        zs = [zn for zn in self.zones if self.zone_on_grid(zn, start_frac)]
        if out:
            self.hazards = [hz for hz in self.hazards if hz not in out]
        if zs:
            self.zones = [zn for zn in self.zones if zn not in zs]
        if out or zs:
            self._steer()
        return out + zs

    def _pool_cells(self, zn):
        """A shallow pool's floor cells [(4 (x, z) corners)]: WATER_CELL cells (its own axes) with the middle inside it,
        left out where a road / room surface is there from just under the floor to over the water (that road is the
        floor there: a ford)."""
        if zn.kind != 'water' or zn.deep or zn.fill:
            return []
        bed = zn.y - zn.depth
        nu, nv = max(1, int(math.ceil(2 * zn.w / WATER_CELL))), max(1, int(math.ceil(2 * zn.d / WATER_CELL)))
        out = []
        for i in range(nu):
            for j in range(nv):
                u0, u1 = -zn.w + 2 * zn.w * i / nu, -zn.w + 2 * zn.w * (i + 1) / nu
                v0, v1 = -zn.d + 2 * zn.d * j / nv, -zn.d + 2 * zn.d * (j + 1) / nv
                cx, cz = zn.world((u0 + u1) / 2, (v0 + v1) / 2)
                if not zn.inside(cx, cz):
                    continue
                q = [zn.world(u, v) for u, v in ((u0, v0), (u1, v0), (u1, v1), (u0, v1))]
                if any(bed - 3.0 < h < zn.y + KART_UP for x, z in q + [(cx, cz)] for _, _, _, h in self.surface(x, z, 1.0)):
                    continue
                out.append(q)
        return out

    def water_floor(self, zn):
        """Collision: a shallow pool's floor (road material) at depth under its surface."""
        bed = zn.y - zn.depth
        return [(tuple((x, bed, z) for x, z in q), ((0, 0), (1, 0), (1, 1), (0, 1))) for q in self._pool_cells(zn)]

    def zone_model(self, zn, tex, colour, uv, side_tex, bed_tex):
        """A water / lava zone's visual (testtrack.MODELS entry, game space): its surface (tex, the vertex colour, uvs =
        world x, z / uv: the scroll runs the same way everywhere), sides down from its edge (side_tex: the edge never
        floats over lower ground), a shallow pool's floor (bed_tex). Respawn zones: None (invisible)."""
        if zn.kind == 'respawn':
            return None
        pos, col, uvs, lists, names = [], [], [], [], []

        def add(name, quads):
            if not quads:
                return
            if name not in names:
                names.append(name)
                lists.append([])
            tl = lists[names.index(name)]
            for q, cs, ts in quads:
                b = len(pos)
                pos.extend(q)
                col.extend(cs)
                uvs.extend(ts)
                tl += [(b, b + 1, b + 2), (b, b + 2, b + 3)]
        y = zn.y + 0.05
        top = []
        uu, uv2 = uv[:2] if isinstance(uv, tuple) else (uv, uv)
        mvf = __import__('trackworld').uv_move
        for q in zn.surface_quads(10.0 if zn.kind == 'water' else 12.0):
            P = [zn.world(u, v) for u, v in q]
            top.append(([(x, y, z) for x, z in P], [tuple(colour)] * 4, [mvf((x / uu, z / uv2), getattr(zn, 'tex_move', None)) for x, z in P]))
        add(tex, top)
        low = zn.y - (zn.depth if zn.kind == 'water' and not zn.deep else 8.0)
        edge = zn.outline(48)
        dark = tuple(int(c * 0.55) for c in colour[:3]) + (255,)
        if zn.kind == 'water':                         # (the pool's bed and sides: wet stones)
            light, dark = (150, 140, 125, 255), (95, 90, 80, 255)
        else:
            light = tuple(colour)
        sides = []
        run = 0.0
        pieces = []                                    # (the edge in pieces of ~6)
        for k in range(len(edge)):
            (x0, z0), (x1, z1) = edge[k], edge[(k + 1) % len(edge)]
            m = max(1, int(math.hypot(x1 - x0, z1 - z0) / 6.0))
            pieces += [((x0 + (x1 - x0) * q / m, z0 + (z1 - z0) * q / m), (x0 + (x1 - x0) * (q + 1) / m, z0 + (z1 - z0) * (q + 1) / m)) for q in range(m)]
        for (x0, z0), (x1, z1) in pieces:
            ln = math.hypot(x1 - x0, z1 - z0)
            mx, mz = (x0 + x1) / 2, (z0 + z1) / 2
            # none where a road / room runs through the edge (it would stand over the road like a kerb: a ford's edge)
            if not any(low - 3.0 < h < zn.y + KART_UP for _, _, _, h in self.surface(mx, mz, 1.0)):
                sides.append(([(x0, zn.y, z0), (x1, zn.y, z1), (x1, low, z1), (x0, low, z0)],
                              [light] * 2 + [dark] * 2,
                              [(run / 12.0, 0.0), ((run + ln) / 12.0, 0.0), ((run + ln) / 12.0, (zn.y - low) / 12.0), (run / 12.0, (zn.y - low) / 12.0)]))
            run += ln
        add(tex if zn.kind == 'lava' else side_tex, sides)
        bed = zn.y - zn.depth
        floor = [([(x, bed + 0.02, z) for x, z in q], [dark] * 4, [(x / 16.0, z / 16.0) for x, z in q]) for q in self._pool_cells(zn)]
        add(bed_tex, floor)
        return pos, col, uvs, lists, names

    def hazard_quads(self):
        """Visual only: each pit's stone shaft (facing in, PIT_SHAFT deep) and each spin patch (a square of the wall's
        red and white stripes just over the road)."""
        out = []
        for hz in self.hazards:
            if hz.kind == 'pit':
                if hz.pit['wall_tex'] or hz.pit['fog']:
                    continue                                 # (walls of its own texture: trackbuild.pit_models)
                n = len(hz.pts)
                dep = max(hz.pit['depth'], hz.pit['bottom_depth'] if hz.pit['bottom'] else 0.0)
                for k in range(n):
                    (x0, z0), (x1, z1) = hz.pts[k], hz.pts[(k + 1) % n]
                    p0, p1 = (x0, hz.y + 0.02, z0), (x1, hz.y + 0.02, z1)
                    q = (p0, p1, (p1[0], p1[1] - dep, p1[2]), (p0[0], p0[1] - dep, p0[2]))
                    # (facing in: towards the inside of a counter-clockwise outline, its edge's left)
                    out.append(_facing(q, ((k / 4, 0.97), ((k + 1) / 4, 0.97), ((k + 1) / 4, 1.0), (k / 4, 1.0)), (-(z1 - z0), 0.0, x1 - x0)))
            elif not hz.off and not hz.spin_tex:                                 # (one a lever / breakable turns on: unseen, as Swamp's outhouse's)
                r, y = hz.r, hz.y + 0.06
                q = ((hz.x - r, y, hz.z - r), (hz.x + r, y, hz.z - r), (hz.x + r, y, hz.z + r), (hz.x - r, y, hz.z + r))
                out.append(_facing(q, ((0, 0.1), (r / 4, 0.1), (r / 4, 0.9), (0, 0.9)), (0.0, 1.0, 0.0)))
        return out

    def _steer(self):
        """Lateral offsets of the racing line round hazards: per (road, sample), towards the side with more room, so
        it passes STEER_GAP from the edge, easing in and out over 30 along the road. Hazards it cannot pass (a
        road too narrow) are listed in self.blocked."""
        self.steer, self.blocked = {}, []
        for hz in self.hazards:
            for a in self.roads:
                ks = [k for k in range(a.n) if math.hypot(a.c[k][0] - hz.x, a.c[k][2] - hz.z) < hz.r + max(a.rd[k]) + 2
                      and abs(a.c[k][1] - hz.y) < BRIDGE_CLEAR]
                if not ks:
                    continue
                k0 = min(ks, key=lambda k: math.hypot(a.c[k][0] - hz.x, a.c[k][2] - hz.z))
                c, l = a.c[k0], a.L[k0]
                o = (hz.x - c[0]) * l[0] + (hz.z - c[2]) * l[2]               # the hazard's centre, + = left
                want = o - (hz.r + STEER_GAP) if o > 0 else o + hz.r + STEER_GAP
                room = a.rd[k0][1] - 3.0 if want < 0 else a.rd[k0][0] - 3.0
                if abs(want) > room:
                    other = o + hz.r + STEER_GAP if o > 0 else o - (hz.r + STEER_GAP)
                    room2 = a.rd[k0][1] - 3.0 if other < 0 else a.rd[k0][0] - 3.0
                    if abs(other) <= room2:
                        want = other
                    else:
                        self.blocked.append((hz, a))
                        want = max(-room, min(room, want))
                for k in range(a.n):
                    s_ = a.along(k, k0)
                    w = _smooth(1.0 - max(0.0, s_ - hz.r - 6.0) / 30.0)
                    if w > 0:
                        key = (id(a), k)
                        cur = self.steer.get(key, 0.0)
                        self.steer[key] = want * w if abs(want * w) > abs(cur) else cur
        self._steer_zones()
        self._steer_loops()

    def set_loops(self, objects):
        """The project's loop pieces: the racing line goes through them (_steer_loops). Returns notes [str] for loops
        it cannot take (not on a road, facing across or against it)."""
        self.loops = [o for o in objects or () if o.get('type') == 'piece' and o.get('kind') == 'loop']
        if self.loops:
            self._steer()
        return self.loop_notes

    def _steer_loops(self):
        """The racing line at each loop (LOOP_AI). 'past': beside the loop's foot (way in to way out) on the side with
        more room, LOOP_PASS from it, from LOOP_RUNUP before it, eased in and out over 40. 'through': the way in up to the
        loop's far end (eased in over 40 before it), then the way out up to LOOP_LEAD past it (eased out over 40); the
        divider (loop_quads) keeps racers out of the loop off the way in. (With the line on the way out from the
        entry on, racers on their way in turned right too early and stuck beside the way in, 2026-12-03.) Loops not
        along a road -> self.loop_notes."""
        self.loop_notes, self.loop_info = [], []
        for o in getattr(self, 'loops', ()):
            kind, W, L, H = piece_size(o)
            R, D = H / 2, W + LOOP_GAP
            x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
            yaw = math.radians(float(o.get('yaw', 0.0)))
            fx, fz = math.sin(yaw), math.cos(yaw)
            rx, rz = fz, -fx
            best = None
            for a in self.roads:
                for k in range(a.n):
                    d = math.hypot(a.c[k][0] - x, a.c[k][2] - z)
                    if d < max(a.rd[k]) + 2 and (best is None or d < best[0]):
                        best = (d, a, k)
            if best is None:
                self.loop_notes.append('the loop at (%.0f, %.0f) is not on a road: the racing line does not go through it' % (x, z))
                continue
            _, a, k0 = best
            l0 = a.L[k0]
            if l0[2] * fx - l0[0] * fz < 0.5:           # the road's forward (from its left): (l.z, -l.x)
                self.loop_notes.append('the loop at (%.0f, %.0f) does not face along road %d: the racing line goes past it'
                                       % (x, z, a.spec_index + 1))
                continue
            s0 = (x - a.c[k0][0]) * fx + (z - a.c[k0][2]) * fz      # the entry, from sample k0 along the road
            if LOOP_AI == 'past':
                self._steer_past_loop(a, k0, s0, x, z, rx, rz, W, R, D)
                continue
            self.loop_info.append(dict(a=a, k0=k0, s0=s0, x=x, z=z, fx=fx, fz=fz, rx=rx, rz=rz, R=R, D=D,
                                       y0=a.c[k0][1] + PIECE_LIFT))
            for k in range(a.n):
                ds = a.arc[k] - a.arc[k0]
                if a.closed:
                    ds = (ds + a.length / 2) % a.length - a.length / 2
                ds -= s0
                if ds > R:                               # (the way in up to the loop's far end)
                    px, pz, w = x + rx * D, z + rz * D, _smooth(1.0 - max(0.0, ds - R - LOOP_LEAD) / 40.0)
                else:
                    px, pz, w = x, z, _smooth(1.0 - max(0.0, -ds - R - LOOP_LEAD) / 40.0)
                if w > 0:
                    c, l = a.c[k], a.L[k]
                    self.steer[(id(a), k)] = ((px - c[0]) * l[0] + (pz - c[2]) * l[2]) * w

    def zone_on(self, a, k, margin=0.0):
        """The deadly zones (respawn, lava, deep water) that the road a's cross-section k reaches into, at its height."""
        c = a.c[k]
        reach = max(a.rd[k]) + margin
        return [zn for zn in self.zones if zn.lethal and zn.touches(c[1]) and zn.inside(c[0], c[2], reach)]

    def _steer_zones(self):
        """The racing line round the deadly zones that reach onto a road: per cross-section the offset nearest the
        middle with STEER_GAP clear of them on both sides (scanned across the road every unit), eased in and out over
        30 along the road as round hazards; a cross-section with no such offset -> self.zone_blocked (the AI will
        drive in: the editor warns)."""
        self.zone_blocked = []
        if not any(zn.lethal for zn in self.zones):
            return
        for a in self.roads:
            wants = {}
            for k in range(a.n):
                zs = self.zone_on(a, k, STEER_GAP)
                if not zs:
                    continue
                c, l = a.c[k], a.L[k]
                lo, hi = -(a.rd[k][1] - 3.0), a.rd[k][0] - 3.0
                # (across the road here and half a sample before / after it: a turned box's corner between samples;
                # ZONE_MARGIN round the zone: karts wander a few units off the line)
                bad = [o for o in range(int(math.floor(lo - STEER_GAP)), int(math.ceil(hi + STEER_GAP)) + 1)
                       if any(zn.inside(c[0] + l[0] * o + l[2] * s, c[2] + l[2] * o - l[0] * s, ZONE_MARGIN)
                              for zn in zs for s in (-STEP / 2, 0.0, STEP / 2))]
                if not bad:
                    continue
                cands = [o for o in range(int(math.ceil(lo)), int(math.floor(hi)) + 1)
                         if all(abs(o - b) >= STEER_GAP for b in bad)]
                if cands:
                    wants[k] = min(cands, key=abs)
                else:
                    self.zone_blocked.append((a, k))
            for k0, want in wants.items():
                if not want:
                    continue
                for k in range(a.n):
                    s_ = a.along(k, k0)
                    w = _smooth(1.0 - s_ / 30.0)
                    if w > 0:
                        key = (id(a), k)
                        cur = self.steer.get(key, 0.0)
                        self.steer[key] = want * w if abs(want * w) > abs(cur) else cur

    def _steer_past_loop(self, a, k0, s0, x, z, rx, rz, W, R, D):
        dh, d0, d1 = LOOP_DIVIDER
        sides = []
        for gap in (LOOP_PASS, STEER_GAP):        # (LOOP_PASS where the road has room, else STEER_GAP)
            for lat, sg in ((-W / 2 - LOOP_RAIL, 1.0), (D + W / 2 + LOOP_RAIL, -1.0)):     # its left edge (pass left), right
                ex, ez = x + rx * lat, z + rz * lat
                c, l = a.c[k0], a.L[k0]
                o = (ex - c[0]) * l[0] + (ez - c[2]) * l[2] + sg * gap
                room = a.rd[k0][0] - 3.0 if o > 0 else a.rd[k0][1] - 3.0
                sides.append((abs(o) > room, gap != LOOP_PASS, abs(o), lat, sg, gap))
        off, _, _, lat, sg, gap = min(sides)
        if off:
            self.loop_notes.append('the loop at (%.0f, %.0f) leaves no room on road %d: the AI racers leave the road to '
                                   'pass it' % (x, z, a.spec_index + 1))
        ex, ez = x + rx * lat, z + rz * lat
        for k in range(a.n):
            ds = a.arc[k] - a.arc[k0]
            if a.closed:
                ds = (ds + a.length / 2) % a.length - a.length / 2
            ds -= s0
            out = max(0.0, -R - d0 - LOOP_RUNUP - ds, ds - R - d1)   # outside the loop's foot and its run-up
            w = _smooth(1.0 - out / 40.0)
            if w > 0:
                c, l = a.c[k], a.L[k]
                want = (ex - c[0]) * l[0] + (ez - c[2]) * l[2] + sg * gap
                key = (id(a), k)
                cur = self.steer.get(key, 0.0)
                self.steer[key] = want * w if abs(want * w) > abs(cur) else cur

    def _clip_room_walls(self):
        """A room's wall opens where a road's surface or verge covers its edge (at about the room's height)."""
        for rm in self.rooms:
            for k in range(rm.sides):
                A, B = rm.poly[k], rm.poly[(k + 1) % rm.sides]

                def blocked(t):
                    x, z = A[0] + (B[0] - A[0]) * t, A[1] + (B[1] - A[1]) * t
                    return any(b is not rm and abs(h - rm.y) < BRIDGE_CLEAR for b, j, kind, h in self.surface(x, z, 0.01))
                ts = [q / 16 for q in range(17)]
                bs = [blocked(t) for t in ts]
                if not any(bs):
                    continue
                cuts = [0.0]
                for q in range(16):
                    if bs[q] != bs[q + 1]:
                        lo, hi = ts[q], ts[q + 1]
                        for _ in range(16):
                            m = (lo + hi) / 2
                            if blocked(m) == bs[q]:
                                lo = m
                            else:
                                hi = m
                        cuts.append((lo + hi) / 2)
                cuts.append(1.0)
                rm.walls[k] = [(t0, t1) for t0, t1 in zip(cuts, cuts[1:])
                               if not blocked((t0 + t1) / 2) and math.dist(A, B) * (t1 - t0) > 0.1]

    def room_quads(self, rm, visual):
        """A room's floor (rings of quads round a fan of quads; road material without its markings) and its walls,
        facing in. Collision: the floor in triangles."""
        TT = self.TT
        floor, wall = [], []
        n = rm.sides
        rings = max(1, int(rm.radius // 20))
        P = lambda k, f: (rm.x + (rm.poly[k % n][0] - rm.x) * f, rm.y, rm.z + (rm.poly[k % n][1] - rm.z) * f)
        uv = lambda p: (0.3, (p[0] + p[2]) / 36.0)
        f0 = 1.0 / rings
        C = (rm.x, rm.y, rm.z)
        for k in range(0, n, 2):                                   # the middle: quads of two fan triangles
            q = (C, P(k, f0), P(k + 1, f0), P(k + 2, f0))
            floor.append((q, tuple(uv(p) for p in q)))
        for r in range(1, rings):
            for k in range(n):
                q = (P(k, r * f0), P(k, (r + 1) * f0), P(k + 1, (r + 1) * f0), P(k + 1, r * f0))
                floor.append((q, tuple(uv(p) for p in q)))
        for k in range(n):
            A, B = P(k, 1.0), P(k + 1, 1.0)
            ln = math.dist((A[0], A[2]), (B[0], B[2]))
            for t0, t1 in rm.walls[k]:
                p0 = tuple(A[c] + (B[c] - A[c]) * t0 for c in range(3))
                p1 = tuple(A[c] + (B[c] - A[c]) * t1 for c in range(3))
                q = (p0, p1, (p1[0], p1[1] + TT.WALL_H, p1[2]), (p0[0], p0[1] + TT.WALL_H, p0[2]))
                mx, mz = (p0[0] + p1[0]) / 2, (p0[2] + p1[2]) / 2
                u0, u1 = t0 * ln / 10.0, t1 * ln / 10.0
                wall.append(_facing(q, ((u0, 1), (u1, 1), (u1, 0), (u0, 0)), (rm.x - mx, 0.0, rm.z - mz)))
        if not visual:
            floor = [((q[0], q[1], q[2]), t[:3]) for q, t in floor] + [((q[0], q[2], q[3]), (t[0], t[2], t[3])) for q, t in floor]
        return floor, wall

    # ---- geometry
    def snap(self, a, i, p, kind, visual):
        """A vertex of road a's cross-section i: inside an earlier part's footprint it takes that surface's height;
        for the level model, surfaces under another drop a little (no flicker where two overlap)."""
        y = p[1]
        hits = self.others_at(a, i, p[0], p[2], a.c[i][1], eps=0.01)
        first = None
        for b, j, k, h in hits:
            if self.prio_less(b, j, a, i) and (first is None or (b.order, j) < (first[0].order, first[1])):
                first = (b, j, k, h)
        if first:
            y = first[3]
        if visual and hits:
            on_road = any(k == 'road' for _, _, k, _ in hits)
            if kind == 'verge' and on_road:
                y -= 0.06
            elif first and (first[2] == 'road' or kind == 'verge'):
                y -= 0.03
        return (p[0], y, p[2])

    def quads(self, a, i0, i1, visual, fences=None):
        """testtrack.quads for road a, segments i0..i1-1: road, grass, wall lists of (points, uvs). Floors ordered so
        (b-a)x(c-a) points down, walls face the road. Collision (visual False): a floor quad bent by a joint is
        split into two triangles."""
        TT = self.TT
        road, grass, wall = [], [], []
        if a.ghost:                                           # (no road there)
            return road, grass, wall
        WH = TT.WALL_H
        for i in range(i0, i1):
            if a.gap[i]:
                continue
            j = a.seg_end(i)
            va = a.arc[i] / 36.0
            vb = (a.arc[j] if j else a.arc[i] + math.dist((a.c[i][0], a.c[i][2]), (a.c[j][0], a.c[j][2]))) / 36.0
            P = {}
            bent = False
            for k in (i, j):
                for s in (0, 1):
                    e = a.at(k, s, a.rd[k][s])
                    v = a.at(k, s, a.vg[k][s], a.rise[k][s] * TT.VERGE_RISE)
                    P[k, s, 'e'] = self.snap(a, k, e, 'road', visual)
                    P[k, s, 'v'] = self.snap(a, k, v, 'verge', visual)
                    bent = bent or P[k, s, 'e'][1] != e[1] or P[k, s, 'v'][1] != v[1]
            Ll, Rl, Lv, Rv = P[i, 0, 'e'], P[i, 1, 'e'], P[i, 0, 'v'], P[i, 1, 'v']
            Ll2, Rl2, Lv2, Rv2 = P[j, 0, 'e'], P[j, 1, 'e'], P[j, 0, 'v'], P[j, 1, 'v']
            fl = []
            g = 36.0 / 12.0
            if a.stretch:
                ur, ul, wl, wr = (0, 0), (1, 1), (1, 1), (1, 1)
            else:                                            # (square: across in the units along; centred on the road)
                ur = (0.5 - a.rd[i][1] / 36.0, 0.5 - a.rd[j][1] / 36.0)
                ul = (0.5 + a.rd[i][0] / 36.0, 0.5 + a.rd[j][0] / 36.0)
                wl = (max(0.0, a.vg[i][0] - a.rd[i][0]) / 12.0, max(0.0, a.vg[j][0] - a.rd[j][0]) / 12.0)
                wr = (max(0.0, a.vg[i][1] - a.rd[i][1]) / 12.0, max(0.0, a.vg[j][1] - a.rd[j][1]) / 12.0)
            fl.append((road, (Rl, Rl2, Ll2, Ll), ((ur[0], va), (ur[1], vb), (ul[1], vb), (ul[0], va))))
            fl.append((grass, (Ll, Ll2, Lv2, Lv), ((0, va * g), (0, vb * g), (wl[1], vb * g), (wl[0], va * g))))
            fl.append((grass, (Rv, Rv2, Rl2, Rl), ((wr[0], va * g), (wr[1], vb * g), (0, vb * g), (0, va * g))))
            for lst, q, t in fl:
                cut = self._pit_cells(q, t)
                if cut is not None:                          # round a pit: cells, those in the hole dropped
                    lst.extend(cut)
                    continue
                # collision: a floor bent by a joint (heights taken from another road) in two triangles
                lst.extend(self._split([(q, t)]) if bent and not visual else [(q, t)])
            tun = a.tunnel[i]
            walls_at = ((0, (Lv, Lv2)), (1, (Rv, Rv2)))
            if getattr(a, 'win', 0.0) > 0 and not tun:       # (moved in: their feet on the edge's or the road's surface)
                walls_at = ((0, (self.wall_foot(a, i, 0, visual), self.wall_foot(a, j, 0, visual))),
                            (1, (self.wall_foot(a, i, 1, visual), self.wall_foot(a, j, 1, visual))))
            for side, (A, B) in walls_at:
                for t0, t1 in a.walls[side][i]:
                    p0 = tuple(A[k] + (B[k] - A[k]) * t0 for k in range(3))
                    p1 = tuple(A[k] + (B[k] - A[k]) * t1 for k in range(3))
                    u0, u1 = (va + (vb - va) * t0) * 3.6, (va + (vb - va) * t1) * 3.6
                    # (a tunnel: up to the roof, TUNNEL_H over the road's centre; stone grey, the wall texture's band)
                    h0 = a.c[i][1] + (a.c[j][1] - a.c[i][1]) * t0 + TUNNEL_H if tun else p0[1] + WH
                    h1 = a.c[i][1] + (a.c[j][1] - a.c[i][1]) * t1 + TUNNEL_H if tun else p1[1] + WH
                    top0, top1 = (p0[0], h0, p0[2]), (p1[0], h1, p1[2])
                    if visual and not tun and a.wstyle[i] != 'wall':
                        if fences is not None:            # (a fence or rail in its place: Network.fences)
                            m = a.c[i]
                            fences.append((a.wstyle[i], side, p0, p1, (m[0], m[2])))
                        continue
                    vt, vb_ = (0.97, 1.0) if tun else (0, 1)
                    if side == 0:
                        wall.append(((p0, p1, top1, top0), ((u0, vb_), (u1, vb_), (u1, vt), (u0, vt))))
                    else:
                        wall.append(((top0, top1, p1, p0), ((u0, vt), (u1, vt), (u1, vb_), (u0, vb_))))
            if tun and not visual:
                wall.extend(self.roof(a, i))                  # (collision: the ceiling; the level model: decks())
        return road, grass, wall

    def wall_foot(self, a, k, s, visual):
        """Road a's wall foot at cross-section k, side s, moved in by a.win from the edge's outer side: on the edge (its
        rise there, linear from the road's edge to the wall) or on the road (editor main.cpp wfoot the same)."""
        d = max(0.0, a.vg[k][s] - a.win)
        rd = a.rd[k][s]
        f = min(1.0, max(0.0, (d - rd) / (a.vg[k][s] - rd))) if a.vg[k][s] > rd + 1e-3 else 0.0
        return self.snap(a, k, a.at(k, s, d, a.rise[k][s] * self.TT.VERGE_RISE * f), 'verge' if d > rd else 'road', visual)

    @staticmethod
    def _split(qs):
        out = []
        for q, t in qs:
            nn = _normal(q)
            ln = math.sqrt(sum(x * x for x in nn)) or 1.0
            dev = abs(sum((q[3][k] - q[0][k]) * nn[k] for k in range(3))) / ln
            if dev > 0.01:
                out.append(((q[0], q[1], q[2]), (t[0], t[1], t[2])))
                out.append(((q[0], q[2], q[3]), (t[0], t[2], t[3])))
            else:
                out.append((q, t))
        return out

    def caps_of(self, a):
        """A wall across each open end that joins nothing (facing back along the road)."""
        TT = self.TT
        out = []
        for e in a.caps:
            inward = a.c[a.nxt(e)] if e == 0 else a.c[a.prv(e)]
            want = (inward[0] - a.c[e][0], 0.0, inward[2] - a.c[e][2])
            prof = [a.at(e, 0, a.vg[e][0], a.rise[e][0] * TT.VERGE_RISE), a.at(e, 0, a.rd[e][0]),
                    a.at(e, 1, a.rd[e][1]), a.at(e, 1, a.vg[e][1], a.rise[e][1] * TT.VERGE_RISE)]
            prof = [self.snap(a, e, p, 'verge', False) for p in prof]
            for k in range(3):
                p0, p1 = prof[k], prof[k + 1]
                q = (p0, p1, (p1[0], p1[1] + TT.WALL_H, p1[2]), (p0[0], p0[1] + TT.WALL_H, p0[2]))
                out.append(_facing(q, ((0, 1), (1, 1), (1, 0), (0, 0)), want))
        return out

    def roof(self, a, i):
        """A tunnel segment's ceiling: TUNNEL_H over the road, from wall to wall (verge edge to verge edge), facing down
        (collision: it stops the racer; visual: stone grey)."""
        if not a.tunnel[i] or a.gap[i]:
            return []
        j = a.seg_end(i)
        q = (a.at(i, 0, a.vg[i][0], TUNNEL_H), a.at(j, 0, a.vg[j][0], TUNNEL_H), a.at(j, 1, a.vg[j][1], TUNNEL_H),
             a.at(i, 1, a.vg[i][1], TUNNEL_H))
        u0 = a.arc[i] / 20.0
        u1 = u0 + math.dist((a.c[i][0], a.c[i][2]), (a.c[j][0], a.c[j][2])) / 20.0
        return [_facing(q, ((u0, 0.97), (u1, 0.97), (u1, 1.0), (u0, 1.0)), (0.0, -1.0, 0.0))]

    def decks(self, a, i):
        """Under a raised section: a deck DECK thick from verge edge to verge edge, its outer sides (0.3 outside
        the walls, wall top down to the deck's bottom) and the caps on the walls (visual only)."""
        if a.gap[i]:
            return []
        if not a.raised[i] or not DECKS_ON:              # (no decks: user 2026-12-10, "Roads have an odd grey side wall
            return self.roof(a, i)                       #  that goes down from the road's edge" - "Remove it")
        TT = self.TT
        j = a.seg_end(i)
        u0 = a.arc[i] / 20.0
        u1 = u0 + math.dist((a.c[i][0], a.c[i][2]), (a.c[j][0], a.c[j][2])) / 20.0
        uv = ((u0, 0.97), (u1, 0.97), (u1, 1.0), (u0, 1.0))
        op = a.open[i]                                   # (no walls: the sides only up to the road and no caps; user
        top = 0.0 if op else TT.VERGE_RISE + TT.WALL_H   #  2026-12-04: "No walls" roads still got grey walls there)
        out = []
        L = (a.vg[i][0], a.vg[j][0])
        R = (a.vg[i][1], a.vg[j][1])
        bot = (a.at(i, 0, L[0] + 0.3, -DECK), a.at(j, 0, L[1] + 0.3, -DECK), a.at(j, 1, R[1] + 0.3, -DECK), a.at(i, 1, R[0] + 0.3, -DECK))
        out.append(_facing(bot, uv, (0, -1, 0)))
        for side, V in ((0, L), (1, R)):
            sg = 1 if side == 0 else -1
            lx, lz = (a.L[i][0] + a.L[j][0]) * sg, (a.L[i][2] + a.L[j][2]) * sg
            sd = (a.at(i, side, V[0] + 0.3, top), a.at(j, side, V[1] + 0.3, top), a.at(j, side, V[1] + 0.3, -DECK), a.at(i, side, V[0] + 0.3, -DECK))
            out.append(_facing(sd, uv, (lx, 0, lz)))
            if op:
                continue
            cp = (a.at(i, side, V[0], top), a.at(j, side, V[1], top), a.at(j, side, V[1] + 0.3, top), a.at(i, side, V[0] + 0.3, top))
            out.append(_facing(cp, uv, (0, 1, 0)))
        return out + self.roof(a, i)

    # ---- jumps
    def launches(self):
        """Purple boosts for the jumps marked "launch": [(trigger position, forward unit (x, z), half width, aim
        point)]. The trigger sits LAUNCH_BACK before the edge; the aim point (the boost's jump frame) is the top of
        the arc from the edge to the landing: LAUNCH_RISE x the gap's length (at least 6) above the higher end, as far
        along as a thrown body is when it gets that high (the game launches towards the frame: Dragon's Lair's tower
        launch aims at a point 175 high halfway along a jump from 7 to 71)."""
        g = 24.525
        out = []
        for a in self.roads:
            for i0, i1, kind in a.jumps:
                if kind != 'launch':
                    continue
                k = i0
                back = 0.0
                while back < LAUNCH_BACK and (a.closed or k > 0):
                    back += math.dist((a.c[k][0], a.c[k][2]), (a.c[a.prv(k)][0], a.c[a.prv(k)][2]))
                    k = a.prv(k)
                j, past = i1, 0.0
                while past < LAND_PAST and (a.closed or j < a.n - 1):
                    past += math.dist((a.c[j][0], a.c[j][2]), (a.c[a.nxt(j)][0], a.c[a.nxt(j)][2]))
                    j = a.nxt(j)
                A, B = a.c[i0], a.c[j]
                D = math.dist((A[0], A[2]), (B[0], B[2])) or 1.0
                top = max(A[1], B[1]) + max(6.0, LAUNCH_RISE * D)
                t1, t2 = math.sqrt(2 * (top - A[1]) / g), math.sqrt(2 * (top - B[1]) / g)
                f = t1 / (t1 + t2)
                aim = (A[0] + (B[0] - A[0]) * f, top, A[2] + (B[2] - A[2]) * f)
                fx, fz = -a.L[k][2], a.L[k][0]                      # forward = left rotated back (left = (-tz, 0, tx))
                out.append(((a.c[k][0], a.c[k][1], a.c[k][2]), (fx, fz), min(a.rd[k]), aim))
        return out

    def ramp_speed(self, a, i0, i1):
        """The speed a ramp jump needs: thrown along its lip (the last piece of road before the edge), the racer is at
        least 1 above the landing's edge when it gets there (None: no speed will do)."""
        A, P, B = a.c[i0], a.c[a.prv(i0)], a.c[i1]
        l = math.dist((A[0], A[2]), (P[0], P[2])) or 1.0
        th = math.atan2(A[1] - P[1], l)
        D = math.dist((A[0], A[2]), (B[0], B[2])) or 1.0
        rise = D * math.tan(th) - (B[1] + 1.0 - A[1])
        if rise <= 0:
            return None
        return math.sqrt(KART_G * D * D / (2 * math.cos(th) ** 2 * rise))

    def speed_pads(self):
        """Blue speed pads before ramp jumps that need more than RAMP_SAFE: [(position, forward (x, z), half width)]."""
        out = []
        for a in self.roads:
            for i0, i1, kind in a.jumps:
                if kind != 'ramp':
                    continue
                v = self.ramp_speed(a, i0, i1)
                if v is not None and v <= RAMP_SAFE:
                    continue
                k, back = i0, 0.0
                while back < PAD_BACK and (a.closed or k > 0):
                    back += math.dist((a.c[k][0], a.c[k][2]), (a.c[a.prv(k)][0], a.c[a.prv(k)][2]))
                    k = a.prv(k)
                out.append(((a.c[k][0], a.c[k][1], a.c[k][2]), (-a.L[k][2], a.L[k][0]), min(a.rd[k]), v))
        return out

    # ---- what testtrack takes
    def fences(self):
        """The walls shown as fences or rails (WALL_STYLES): {(style, texture key): [(quad, uvs)]}, built along each
        wall's foot line (the verge's edge, as the collision wall: karts are stopped where the fence stands)."""
        out = {}
        for a in self.roads:
            lst = []
            self.quads(a, 0, a.segs, True, fences=lst)
            run = {}                                     # per side: distance along, for the posts' spacing
            for style, side, p0, p1, mid in lst:
                ln = math.dist((p0[0], p0[2]), (p1[0], p1[2]))
                if ln < 1e-4:
                    continue
                dx, dz = (p1[0] - p0[0]) / ln, (p1[2] - p0[2]) / ln
                nx, nz = -dz, dx                          # one side of the line; inward: towards the road's middle
                if (mid[0] - p0[0]) * nx + (mid[1] - p0[2]) * nz < 0:
                    nx, nz = -nx, -nz
                d0 = run.get(side, 0.0)
                run[side] = d0 + ln
                for key, q in fence_piece(style, p0, p1, (nx, nz), d0, ln):
                    out.setdefault(key, []).append(q)
        return out

    def race_quads(self, fr, i0, i1, visual):
        return self.quads(self.race, i0, i1, visual)

    def race_underside(self, fr, i):
        return self.decks(self.race, i)

    def extra(self, seg=20):
        """testtrack.EXTRA: the other roads' collision, visual pieces (skirts, decks and end walls in) and points."""
        import trackworld as Wd
        col = ([], [], [])
        cown = ([], [], [])                                   # per collision quad: its road's spec index, -1 rooms / pools
        csrc = ([], [], [])                                   # per collision quad: 'r' road (roads, rooms), 'g' ground (pools)
        pieces = []
        owner = []                                            # per piece: its road's spec index, -1 rooms / hazards
        points = []
        for a in self.others:
            points += [tuple(p) for p in a.c]
            r, g, w = self.quads(a, 0, a.segs, False)
            caps = self.caps_of(a)
            col[0].extend(r)
            col[1].extend(g)
            col[2].extend(w + caps)
            for j, n in enumerate((len(r), len(g), len(w) + len(caps))):
                cown[j].extend([a.spec_index] * n)
                csrc[j].extend(['r'] * n)
            for k0 in range(0, a.segs, seg):
                k1 = min(a.segs, k0 + seg)
                r, g, w = self.quads(a, k0, k1, True)
                if k0 == 0:
                    w = w + caps                              # (the end walls go with the road's first piece)
                sk = []
                for q, t in w:
                    q2 = Wd.skirt(q)
                    if q2:
                        uu0, uu1 = t[0][0], t[1][0]
                        sk.append((q2, ((uu1, 0.97), (uu0, 0.97), (uu0, 1.0), (uu1, 1.0))))
                sk += [qt for i in range(k0, k1) for qt in self.decks(a, i)]
                pieces.append((r, g, w + sk))
                owner.append(a.spec_index)
        import trackworld as Wd
        for rm in self.rooms:
            points += [(p[0], rm.y, p[1]) for p in rm.poly]
            fl, w = self.room_quads(rm, False)
            col[0].extend(fl)
            col[2].extend(w)
            cown[0].extend([-1] * len(fl))
            cown[2].extend([-1] * len(w))
            csrc[0].extend(['r'] * len(fl))
            csrc[2].extend(['r'] * len(w))
            fl, w = self.room_quads(rm, True)
            sk = []
            for q, t in w:
                q2 = Wd.skirt(q)
                if q2:
                    sk.append((q2, ((t[1][0], 0.97), (t[0][0], 0.97), (t[0][0], 1.0), (t[1][0], 1.0))))
            pieces.append((fl, [], w + sk))
            owner.append(-1)
        hq = self.hazard_quads()
        if hq:
            pieces.append(([], [], hq))
            owner.append(-1)
        for zn in self.zones:                                 # (the catch plane and the bounds reach under them)
            points += [(x, zn.bottom(), z) for x, z in zn.outline(8)]
            wf = self.water_floor(zn)
            col[0].extend(wf)
            cown[0].extend([-1] * len(wf))
            csrc[0].extend(['g'] * len(wf))
        ns = type('Extra', (), {})()
        ns.collision, ns.pieces, ns.points, ns.owner = col, pieces, points, owner
        ns.col_owner = cown
        ns.col_src = csrc
        return ns

    def frames_all(self):
        """The cross-sections of every road (race route first), and per section its verge minus the race route's."""
        fr, pad, owner = [], [], []
        for a in self.all_roads:
            for i, f in enumerate(a.frames()):
                fr.append(f)
                # (a ghost route: never under a road, the ground runs on over it at its height)
                # (one that follows the ground: far from everything, the ground is not shaped by it)
                pad.append(-FREE_PAD if getattr(a, 'free', False) else -(self.race.verge + 1.0) if a.ghost
                           else a.verge - self.race.verge)
                owner.append((a, i))
        for rm in self.rooms:
            for i, f in enumerate(rm.frames()):
                fr.append(f)
                pad.append(8.0 - self.race.verge)                 # (under the floor within 8.5 of a point)
                owner.append((rm, i))
        return fr, pad, owner

    def ground_cut(self):
        """trackworld.CUT over every road -> (height, shows) or None:
          - under a road on a steep slope: the lowest of the nearby cross-sections whose verges cover the spot;
          - near a road passing under another part: the ground stays below that road and rises from its verge edge
            at most CUT_SLOPE steeply (the raised part floats there on its deck); the ground shows."""
        import trackworld as Wd
        fr, pad, owner = self.frames_all()
        hs = [f[0][1] for f in fr]
        vmax = [8.0 if getattr(a, 'is_room', False) else max(a.vg[i]) for a, i in owner]
        # under an open road the ground stays only UNDER_OPEN below (it meets the flat verge: off-road tracks)
        under = [Wd.UNDER_OPEN if getattr(a, 'sec_open', None) and a.sec_open(i) else Wd.UNDER_ROAD for a, i in owner]
        start = {}
        k = 0
        for a in self.all_roads:
            start[id(a)] = k
            k += a.n
        free_g = [getattr(a, 'free', False) for a, i in owner]   # (a race route that follows the ground: shapes nothing)
        keep = [g for g in range(len(fr)) if not free_g[g]] or list(range(len(fr)))
        reach = max(vmax[g] for g in keep) + 0.5 + (max(hs[g] for g in keep) - min(hs[g] for g in keep)) / CUT_SLOPE + 1.0
        r = int(reach // 40) + 1
        stacked = any(any(a.raised) for a in self.roads)

        floor = self.catch_y + PIT_ABOVE_CATCH

        def cut(tr, x, z, g0, y, free=False):
            out = None
            lim = y
            a0, i0 = owner[g0]
            for hz in self.hazards:                           # under a pit: down to just above the catch plane
                if hz.kind == 'pit' and floor < lim and math.hypot(x - hz.x, z - hz.z) < hz.r + 3.0 and _pit_near(hz, x, z, 3.0):
                    return (floor, True)
            for zn in self.zones:                             # under water / lava: below its surface (its bed)
                if zn.kind != 'respawn' and not zn.fill and zn.dig and zn.inside(x, z):
                    v = zn.y - (zn.depth + 0.5 if zn.kind == 'water' and not zn.deep else 3.0 if zn.kind == 'lava' else DEEP_BELOW + 4.0)
                    v = zn.y - (zn.y - v) * min(1.0, zn.edge_in(x, z) / ZONE_SHORE)   # (a shore: no dip outside the edge)
                    if v < lim:
                        lim, out = v, (v, True)
            if getattr(a0, 'is_room', False):
                return None                                       # (the ground stays under the floor)
            if getattr(a0, 'ghost', False):
                return out                                        # (a race route that is no road: the ground as it is)
            if a0.in_gap[i0] or (a0.gap[i0 % a0.segs] and a0.gap[(i0 - 1) % a0.segs]):
                # under a jump: a pit down to just above the catch plane (a racer falling in hits the respawn
                # trigger there), its sides rising PIT_SLOPE steeply from the verge's edge
                c = fr[g0][0]
                v = floor + PIT_SLOPE * max(0.0, math.hypot(c[0] - x, c[2] - z) - vmax[g0] - 1.0)
                if v < lim:
                    lim = v
                    out = (v, True)
            for d in range(-3, 4) if not free else ():      # (free: a joined corner on no road, not under these; 'band':
                                                            #  under the verge's edge, Wd.EDGE_BAND - the edits move it)
                i = (i0 + d) % a0.n if a0.closed else i0 + d
                if not 0 <= i < a0.n:
                    continue
                g = start[id(a0)] + i
                c = fr[g][0]
                if math.hypot(c[0] - x, c[2] - z) <= vmax[g] + 0.5 and hs[g] - under[g] < lim:
                    lim = hs[g] - under[g]
                    out = (lim, False)
            if not stacked or (free and free != 'band'):  # (free: no cut from roads stacked over each other either -
                                                         #  'band', the seam by a verge's edge: still these;
                return out                               #  2026-12-09, == the editor's ground.h)
            c0 = fr[g0][0]
            cx, cz = int(x // 40), int(z // 40)
            for gx in range(cx - r, cx + r + 1):
                for gz in range(cz - r, cz + r + 1):
                    for s in tr.grid.get((gx, gz), ()):
                        h = hs[s] - under[s]
                        if h >= lim:
                            continue
                        c = fr[s][0]
                        v = h + CUT_SLOPE * max(0.0, math.hypot(c[0] - x, c[2] - z) - vmax[s] - 0.5)
                        b, j = owner[s]
                        if getattr(b, 'is_room', False) or free_g[s]:
                            continue
                        if v < lim and self.other(a0, i0, b, j, math.hypot(c[0] - c0[0], c[2] - c0[2])):
                            lim = v
                            out = (v, True)
            return out
        return cut

    def inside_any(self, x, z, margin=0.0, skip_race=False):
        """Within margin of any road's verges or room (xz only)."""
        for rm in self.rooms:
            if rm.inside(x, z, -margin - 1.0):
                return True
        for a, i in self.near(x, z, self.vmax_all + margin + 10):
            if skip_race and a is self.race:
                continue
            c = a.c[i]
            if math.hypot(c[0] - x, c[2] - z) < max(a.vg[i]) + margin:
                return True
        return False

    # ---- the racing line
    def attach(self, a, e):
        """The road (another part, the earliest) whose surface or verge the end sample e of open road a lies on:
        (road, sample)."""
        p = a.c[e]
        best = None
        for b, j, kind, h in self.others_at(a, e, p[0], p[2], p[1]):
            if getattr(b, 'is_room', False):
                # ends in a room: on the nearest road through the room (its sample in the room nearest this end)
                cands = [(math.dist((r.c[k][0], r.c[k][2]), (p[0], p[2])), r, k) for r in self.roads if r is not a
                         for k in range(r.n) if b.inside(r.c[k][0], r.c[k][2], 0.0)]
                if cands:
                    _, r, k = min(cands, key=lambda t: t[0])
                    if best is None or r.order < best[0].order:
                        best = (r, k)
                continue
            jj = j if math.dist((b.c[j][0], b.c[j][2]), (p[0], p[2])) <= math.dist((b.c[b.seg_end(j)][0], b.c[b.seg_end(j)][2]), (p[0], p[2])) else b.seg_end(j)
            if best is None or b.order < best[0].order:
                best = (b, jj)
        return best

    def attach_split(self, a, e):
        """A racing-line split's end sample e on the racing line or on another split (a split on a split, user
        2026-12-08: "You should be able to make forks on forks too"): (road, sample) - the nearest sample within
        SPLIT_REACH of the race route, another road the line takes or another split (the editor snaps the ends onto
        the line); the race route wins by SPLIT_RACE_BONUS (two splits leaving at one place both leave the race
        route). None: on none."""
        p = a.c[e]
        best = None
        for b in [self.race] + self.others + [s for s in self.splits if s is not a]:
            bonus = SPLIT_RACE_BONUS if b is self.race else 0.0
            for k, c in enumerate(b.c):
                d = math.hypot(c[0] - p[0], c[2] - p[2])
                if d <= SPLIT_REACH and abs(c[1] - p[1]) <= SPLIT_REACH and (best is None or d - bonus < best[0]):
                    best = (d - bonus, b, k)
        return (best[1], best[2]) if best else None

    def split_backwards(self, a, i, j):
        """A split drawn by hand that goes round more than half the lap (its ends at the race route's samples i, j):
        drawn against the race (True: driven the other way round), or a long shortcut (user 2026-12-26: "why are the
        bots refusing to take the split route even when it is set to 100% chance?" - theirs leaves at 22 % of the lap
        and joins at 82 %; it was turned round, so it led bots from its end back to its start)? As its ends lie
        along the line: where it leaves and where it joins, its way with the race's way there."""
        r, m, near = self.race, a.n, 25.0
        def way(P, k, step, n, closed):                     # the way at sample k, over about 25 units from it on
            q = k
            for _ in range(n):
                nx = (q + step) % n if closed else q + step
                if not 0 <= nx < n:
                    break
                q = nx
                if math.hypot(P[q][0] - P[k][0], P[q][2] - P[k][2]) >= near:
                    break
            d = (step * (P[q][0] - P[k][0]), step * (P[q][2] - P[k][2]))
            L = math.hypot(*d) or 1.0
            return d[0] / L, d[1] / L
        s0, s1 = way(a.c, 0, 1, m, False), way(a.c, m - 1, -1, m, False)
        r0, r1 = way(r.c, i, 1, r.n, True), way(r.c, j, -1, r.n, True)
        return s0[0] * r0[0] + s0[1] * r0[1] + s1[0] * r1[0] + s1[1] * r1[1] < 0.0

    def branches(self):
        """Roads the racing line takes besides the race route: open roads whose two ends lie on roads already in it,
        driven from their first point to their last (on the race route, the way round that bypasses less).
        [(road, reversed, (from road, sample), (to road, sample))]"""
        net = {id(self.race)}
        out = []
        changed = True
        while changed:
            changed = False
            for a in self.others + self.splits:
                if id(a) in net or a.closed:
                    continue
                if a.split is not None:
                    s, e = self.attach_split(a, 0), self.attach_split(a, a.n - 1)
                else:
                    s, e = self.attach(a, 0), self.attach(a, a.n - 1)
                if not s or not e or id(s[0]) not in net or id(e[0]) not in net:
                    continue
                rev = False
                if s[0] is self.race and e[0] is self.race:
                    n = self.race.n
                    fwd = (e[1] - s[1]) % n
                    rev = fwd > n - fwd
                    if rev and a.split is not None:
                        rev = self.split_backwards(a, s[1], e[1])
                if rev:
                    s, e = e, s
                out.append((a, rev, s, e))
                net.add(id(a))
                changed = True
        self.split_missed = [(a.split, 'its two ends are not both on the racing line (or on a split joined to it): left out') for a in self.splits if id(a) not in net]
        return out

    def bypassed(self):
        """Lap fractions [(from, to)] of the race route that a branch (or a chain of them) goes round."""
        spans = []
        n = self.race.n
        for a, rev, s, e in self.branches():
            if s[0] is self.race and e[0] is self.race:
                spans.append((s[1] / n, e[1] / n))
        return spans

    def gate_links(self, x, z, reach=12.0):
        """The racing-line link a gate (a mover) at (x, z) stands on (path() first): (section, link index, target
        section, has another way, hold) - the link whose points pass nearest, within `reach`; "another way": the
        racing line still leads from its section to its target without it (else the AI racers must wait at it);
        hold: (x, z, fx, fz) where the way to the gate starts (the first section after the fork that leads to it: the
        exporter's hold zone). None if no link passes near."""
        geo = getattr(self, 'path_geo', None)
        if not geo:
            return None
        best = None
        for si, ls in enumerate(geo):
            for li, (tgt, pts) in enumerate(ls):
                for p, q in zip(pts, pts[1:]):
                    dx, dz = q[0] - p[0], q[2] - p[2]
                    L2 = dx * dx + dz * dz
                    t = 0.0 if L2 == 0 else max(0.0, min(1.0, ((x - p[0]) * dx + (z - p[2]) * dz) / L2))
                    d = math.hypot(p[0] + t * dx - x, p[2] + t * dz - z)
                    if best is None or d < best[0]:
                        best = (d, si, li, tgt)
        if best is None or best[0] > reach:
            return None
        _, si, li, tgt = best
        ins = {}
        for a, ls in enumerate(geo):
            for b, _ in ls:
                ins.setdefault(b, []).append(a)
        fork = si                                # the way the gate is on: from the fork where it leaves another way
        for _ in range(len(geo)):
            if len(geo[fork]) > 1 or len(ins.get(fork, [])) != 1:
                break
            fork = ins[fork][0]
        merge = tgt                              # ... to the merge where it meets one again
        for _ in range(len(geo)):
            if len(ins.get(merge, [])) > 1 or len(geo[merge]) != 1:
                break
            merge = geo[merge][0][0]
        seen, todo = {fork}, [fork]              # another way: the fork still leads to the merge without this link
        while todo:
            a = todo.pop()
            for k, (b, _) in enumerate(geo[a]):
                if (a, k) != (si, li) and b not in seen:
                    seen.add(b)
                    todo.append(b)
        alt = len(geo[fork]) > 1 and len(ins.get(merge, [])) > 1 and merge in seen
        s0 = si                                  # back along a single way to where it leaves another
        for _ in range(len(geo)):
            pr = ins.get(s0, [])
            if len(pr) != 1 or len(geo[pr[0]]) != 1:
                break
            s0 = pr[0]
        if s0 == si and len(geo[si]) > 1:        # (the gate's link is the fork's own: hold zone just before the gate)
            pts = geo[si][li][1]
            d0 = math.hypot(pts[1][0] - pts[0][0], pts[1][2] - pts[0][2]) or 1.0
            ux, uz = (pts[1][0] - pts[0][0]) / d0, (pts[1][2] - pts[0][2]) / d0
            hold = (x - ux * 20.0, z - uz * 20.0, ux, uz)
        else:
            p = geo[s0][0][1]
            d0 = math.hypot(p[1][0] - p[0][0], p[1][2] - p[0][2]) or 1.0
            hold = (p[0][0], p[0][2], (p[1][0] - p[0][0]) / d0, (p[1][2] - p[0][2]) / d0)
        return si, li, tgt, alt, hold

    def path(self, every=8):
        """The racing line (.path): sections every `every` samples on the race route (testtrack.path_layout) and on
        each branch, a link from the race route's section before a branch's start to the branch, and from the
        branch's last section to the section after its end. Node: s16 position, next node (-1 = last), unit
        direction to the next point x 4096, distance to the next point. Link: (route length, start node << 8 |
        target section, unit direction to the target x 4096, straight distance)."""
        import pathfile
        branches = self.branches()
        total = self.race.n + sum(a.n for a, _, _, _ in branches)
        loops = [lp for lp in getattr(self, 'loop_info', ()) if lp['a'] is self.race]
        n_loop = int(math.ceil(2 * math.pi / LOOP_NODE_STEP))
        while (total // every + 1) * 2 + 8 * len(branches) + n_loop * len(loops) > 254:      # node numbers are 8 bits
            every += 1
        pa = pathfile.Path()

        def loop_ds(lp, k):           # sample k along the road from the loop's entry
            a = lp['a']
            ds = a.arc[k] - a.arc[lp['k0']]
            if a.closed:
                ds = (ds + a.length / 2) % a.length - a.length / 2
            return ds - lp['s0']

        def loop_at(lp, th, up=0.1):  # a point on the loop's road (testtrack's frame: y up)
            R = lp['R']
            sv, y, lat = (R - up) * math.sin(th), R * (1.0 - math.cos(th)) + math.cos(th) * up, lp['D'] * th / (2 * math.pi)
            return tuple(int(round(v)) for v in (lp['x'] + lp['fx'] * sv + lp['rx'] * lat, lp['y0'] + y,
                                                 lp['z'] + lp['fz'] * sv + lp['rz'] * lat))

        def P(a, k):                  # the sample, moved sideways round hazards (_steer)
            for lp in loops:          # (on a loop's way in: on its road, going up)
                if lp['a'] is a and 0 < loop_ds(lp, k) <= lp['R']:
                    return loop_at(lp, math.asin(min(1.0, loop_ds(lp, k) / lp['R'])))
            o = self.steer.get((id(a), k), 0.0)
            if a.tb:                                          # (banked: on the tilted surface)
                return tuple(int(round(v)) for v in a.at(k, 0, o, 0.1))
            return tuple(int(round(v)) for v in (a.c[k][0] + a.L[k][0] * o, a.c[k][1] + 0.1, a.c[k][2] + a.L[k][2] * o))
        nrpos = set()                 # racing-line points with no respawn: over a jump, and the run-up to it
        loop_dir = {}                 # points round a loop: their direction (the AI reads a loop's doubling back
                                      # as a hairpin and brakes: they point straight on, the loop's forward)
        for a in self.all_roads:
            for i0, i1, kind in a.jumps:
                for k in range(a.n):
                    da = (a.arc[i0] - a.arc[k]) % a.length if a.closed else a.arc[i0] - a.arc[k]
                    inside = a.gap[k % a.segs] and (a.closed or k < a.segs)
                    db = (a.arc[k] - a.arc[i1]) % a.length if a.closed else a.arc[k] - a.arc[i1]
                    if inside or 0 <= da <= NO_RESPAWN_BEFORE or 0 <= db <= NO_RESPAWN_AFTER:
                        nrpos.add(P(a, k))
        for hz in self.hazards:           # nobody respawns right by a pit
            if hz.kind != 'pit':
                continue
            for a in self.all_roads:
                for k in range(a.n):
                    if abs(a.c[k][1] - hz.y) < BRIDGE_CLEAR and _pit_near(hz, a.c[k][0], a.c[k][2], 12.0):
                        nrpos.add(P(a, k))
        for a in self.all_roads:              # nor in or right by a deadly zone on the road
            for k in range(a.n):
                if self.zone_on(a, k, 12.0):
                    nrpos.add(P(a, k))
        for lp in loops:                  # nor in a loop, its run-up and its way out
            for k in range(lp['a'].n):
                if -lp['R'] - 30.0 <= loop_ds(lp, k) <= lp['R'] + 12.0:
                    nrpos.add(P(lp['a'], k))
        for lx, ly, lz, fx, fz, LR, LW, LD in getattr(self, 'stock_loops', None) or ():   # a stock loop (trackbuild.
            rx, rz = fz, -fx                                                            # stock_loops_route): the lines
            fwd = [int(round(4095 * fx)), 0, int(round(4095 * fz))]                     # up on it point straight on, and
            lo, hi = min(0.0, LD) - LW / 2 - 3.0, max(0.0, LD) + LW / 2 + 3.0           # nobody respawns there
            for a in self.all_roads:
                for k in range(a.n):
                    p = P(a, k)
                    dx, dz, h = p[0] - lx, p[2] - lz, p[1] - ly
                    s, lat = dx * fx + dz * fz, dx * rx + dz * rz
                    if -LR - 2.0 <= s <= LR + 2.0 and lo <= lat <= hi and 3.0 < h <= 2 * LR + 4.0:
                        loop_dir[p] = fwd
                        nrpos.add(p)

        def unit(p, q):
            d = [q[i] - p[i] for i in range(3)]
            ln = math.sqrt(sum(x * x for x in d)) or 1.0
            return [int(round(4095 * x / ln)) for x in d], ln
        secs = {}                     # road id -> [(sample, section index)]
        odds = []                     # branches off the race route: [road, first, last, fork section, merge section]
        chains = []                   # (section index, [points], target section)
        R = self.race
        for si, k in enumerate(range(0, R.n - every // 2, every)):
            secs.setdefault(id(R), []).append((k, si))
        order = list(range(0, R.n - every // 2, every))
        for si, k in enumerate(order):
            chains.append((si, [P(R, k), P(R, k + every // 2)], (si + 1) % len(order)))
        for lp in loops:              # round each loop: nodes on its circle after the last one on its way in
            cands = [(loop_ds(lp, kk), si, j) for si, k in enumerate(order) for j, kk in enumerate((k, k + every // 2))
                     if -lp['R'] - 2 * every * STEP < loop_ds(lp, kk) <= lp['R']]
            if not cands:
                continue
            ds, si, j = max(cands)
            th0 = math.asin(min(1.0, ds / lp['R'])) if ds > 0 else 0.0
            ths = []
            th = th0 + LOOP_NODE_STEP
            while th < 2 * math.pi - LOOP_NODE_STEP / 2:
                ths.append(th)
                th += LOOP_NODE_STEP
            pts = [loop_at(lp, t) for t in ths]
            chains[si][1][j + 1:j + 1] = pts
            nrpos.update(pts)
            fwd = [int(round(4095 * lp['fx'])), 0, int(round(4095 * lp['fz']))]
            for p in pts + [P(lp['a'], kk) for kk in range(lp['a'].n) if 0 < loop_ds(lp, kk) <= lp['R']]:
                loop_dir[p] = fwd
        nsec = len(order)
        ridx, rend = {}, {}                   # a split's samples in driving order; a branch's two ends (splits on splits)
        for a, rev, s, e in branches:
            idx = list(range(a.n))[::-1] if rev else list(range(a.n))
            ridx[id(a)] = idx
            rend[id(a)] = (s, e)
            ks = idx[every // 2: len(idx) - every // 2: every] or [idx[len(idx) // 2]]
            first = nsec
            secs[id(a)] = [(k, nsec + m) for m, k in enumerate(ks)]
            for m, k in enumerate(ks):
                pos = idx.index(k)
                mid = idx[min(len(idx) - 1, pos + every // 2)]
                if m + 1 < len(ks):
                    chains.append((nsec + m, [P(a, k), P(a, mid)], nsec + m + 1))
            last = nsec + len(ks) - 1
            nsec += len(ks)
            branch_secs = (first, last, ks, idx)
            if (s[0] is R and e[0] is R) or getattr(a, 'split', None) is not None:
                odds.append([a, first, last, None, None, s[0] is R and e[0] is R])
            chains.append(('fork', s, branch_secs, a))
            chains.append(('merge', e, branch_secs, a))
        # sections: positions
        pos = [None] * nsec
        for rid, lst in secs.items():
            road = next(r for r in self.all_roads if id(r) == rid)
            for k, si in lst:
                pos[si] = P(road, k)
        links = [[] for _ in range(nsec)]
        geo = [[] for _ in range(nsec)]   # per link (as links): (target section, its points to the target's)

        on_deck = getattr(self, 'on_deck', None)   # (trackbuild: a point on a drawbridge's deck)

        def add(si, pts, tgt, first=False, cost=None):
            na = len(pa.nodes)
            for m, p in enumerate(pts):
                q = pts[m + 1] if m + 1 < len(pts) else pos[tgt]
                d, ln = unit(p, q)
                d = loop_dir.get(p, d)
                if p not in loop_dir and on_deck and on_deck(p) and (d[0] or d[2]):   # (a drawbridge's raised
                    hl = math.hypot(d[0], d[2])                                     #  deck: its pitch is no
                    d = [int(round(4095 * d[0] / hl)), 0, int(round(4095 * d[2] / hl))]   #  bend to the AI)
                fl = min(0x7FFF, int(round(ln))) - (0x8000 if p in nrpos else 0)     # (bit 15: no respawn; s16)
                pa.nodes.append(p + ((na + m + 1) if m + 1 < len(pts) else -1,) + tuple(d) + (fl,))
            route = sum(math.dist(pts[m], pts[m + 1] if m + 1 < len(pts) else pos[tgt]) for m in range(len(pts)))
            dl, ld = unit(pts[0], pos[tgt])
            code = (na << 8) | tgt
            code = code - 0x10000 if code >= 0x8000 else code       # (s16 in the file: nodes 128+ read negative)
            links[si].insert(0 if first else len(links[si]),
                             (min(0x7FFF, int(round(route if cost is None else cost))), code, dl[0], dl[1], dl[2], min(0x7FFF, int(round(ld)))))
            geo[si].insert(0 if first else len(geo[si]), (tgt, list(pts) + [pos[tgt]]))

        def section_before(road, k, depth=0):
            lst = secs[id(road)]
            if road is R:
                cands = [(kk, si) for kk, si in lst if kk <= k]
                return (cands[-1] if cands else lst[-1])
            if getattr(road, 'split', None) is not None and id(road) in ridx:   # (a split on a split: its section before k;
                idx = ridx[id(road)]                                              #  before the first one, where that split leaves)
                cands = [(kk, si) for kk, si in lst if idx.index(kk) <= idx.index(k)]
                if cands:
                    return cands[-1]
                s0 = rend[id(road)][0]
                if depth < 8 and s0[0] is not road:
                    return section_before(s0[0], s0[1], depth + 1)
            ks = [(kk, si) for kk, si in lst]
            return ks[0]

        def section_after(road, k, depth=0):
            lst = secs[id(road)]
            if road is R:
                cands = [(kk, si) for kk, si in lst if kk > k]
                return (cands[0] if cands else lst[0])
            if getattr(road, 'split', None) is not None and id(road) in ridx:   # (its section after k; past the last one,
                idx = ridx[id(road)]                                              #  where that split joins)
                cands = [(kk, si) for kk, si in lst if idx.index(kk) > idx.index(k)]
                if cands:
                    return cands[0]
                e0 = rend[id(road)][1]
                if depth < 8 and e0[0] is not road:
                    return section_after(e0[0], e0[1], depth + 1)
            return lst[-1]

        def along(road, k_from, k_to):        # a split's samples from k_from (not it) up to k_to, every third (link points)
            idx = ridx.get(id(road))
            if idx is None or k_from not in idx or k_to not in idx:
                return []
            return [P(road, idx[m]) for m in range(idx.index(k_from) + 2, idx.index(k_to) + 1, 3)]
        for c in chains:
            if c[0] == 'fork':
                _, (road, k), (first, last, ks, idx), a = c
                k0, si = section_before(road, k)
                pts = [pos[si]]
                if road is R:
                    for kk in range(k0 + 2, k0 + ((k - k0) % road.n) + 1, 3):
                        pts.append(P(road, kk % road.n))
                elif getattr(road, 'split', None) is not None and secs.get(id(road)) and any(si == s2 for _, s2 in secs[id(road)]):
                    pts += along(road, k0, k)
                pts += [P(a, idx[m]) for m in range(0, idx.index(ks[0]), 3)]
                add(si, pts, first)
                for o in odds:
                    if o[0] is a: o[3] = si
            elif c[0] == 'merge':
                _, (road, k), (first, last, ks, idx), a = c
                k1, si = section_after(road, k)
                pts = [pos[last]] + [P(a, idx[m]) for m in range(idx.index(ks[-1]) + 2, len(idx), 3)]
                if road is R:
                    for kk in range(k, k + ((k1 - k) % road.n), 3):
                        pts.append(P(road, kk % road.n))
                elif getattr(road, 'split', None) is not None and any(si == s2 for _, s2 in secs.get(id(road), ())):
                    pts += [P(road, k)] + along(road, k, k1)[:-1]
                add(last, pts, si)
                for o in odds:
                    if o[0] is a: o[4] = si
            else:
                si, pts, tgt = c
                add(si, pts, tgt)
        self.ai_odds = []
        self.split_links = []                 # racing-line splits the port rolls each racer's way at (aigate.c splits.txt)
        for a, first, last, fork, merge, on_race in odds:      # how often the AI takes each branch off the race route
            sp = getattr(a, 'split', None)
            if sp is not None and not on_race:  # (a split on a split: the port's odds; no estimate by length)
                if a.ai not in ('length', 'never', '0'):
                    self.ai_odds.append((a.spec_index, None, None))
                    self.split_links.append((sp, fork, first, max(0.0, min(100.0, float(a.ai)))))
                continue
            if sp is not None and a.ai not in ('length', 'never', '0'):
                # (a split drawn by hand with odds, UX 13: its costs stay as its length says - the game's route search
                #  did not follow them on a split (2026-12-08: asked 25 %, taken 15 of 15) - and the port picks each
                #  racer's way by those odds whenever it plans, keeping the other way out of that racer's search)
                ai, a.ai = a.ai, 'length'
                ri, by_len, _ = ai_branch_odds(links, len(order), a, first, last, fork, merge)
                a.ai = ai
                self.ai_odds.append((ri, by_len, None))
                self.split_links.append((sp, fork, first, max(0.0, min(100.0, float(ai)))))
                continue
            self.ai_odds.append(ai_branch_odds(links, len(order), a, first, last, fork, merge))
        def link_at(si, tgt):
            return next((k for k, l in enumerate(links[si]) if (l[1] & 0xFF) == tgt), -1)
        def main_link(si):                    # the way on at a fork: its first link that is no split's (the race route's
            firsts = {f for _, s2, f, _ in self.split_links if s2 == si}   # or the split's it leaves)
            return next((k for k, l in enumerate(links[si]) if (l[1] & 0xFF) not in firsts), -1)
        self.split_links = [(sp, fork, main_link(fork), link_at(fork, first), pc)
                            for sp, fork, first, pc in self.split_links]
        for si in range(nsec):
            pa.sections.append((pos[si], links[si], b''))
        self.path_geo = geo                   # (gate_links)
        if len(pa.nodes) >= 256 or nsec >= 256:
            raise SystemExit('The racing line is too long for the game (%d sections, %d points; at most 255): use '
                             'fewer or shorter roads that the race can take.' % (nsec, len(pa.nodes)))
        return pa.write(), nsec, len(branches)
