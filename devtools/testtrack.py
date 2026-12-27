"""Phase 1 test circuit (docs/CUSTOM_TRACK_PLAN.md): new road geometry, collision and textures along Suburbs' racing
line, so the slot's starting grid, checkpoint gates, podium and AI line keep working. Test copy only.

  python devtools/testtrack.py preview <out dir>   build everything, write glTF + collision OBJ for Blender checks
  python devtools/testtrack.py install             put it into G4IP52_tracktest (r04_suburbs slot); originals in
                                                   blender/backup/
  python devtools/testtrack.py restore             the shipped Suburbs files back into the test copy

Coordinates: game space (collision, path and level geometry use it; the .ent file has X negated).
"""
import heapq
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pak                   # noqa: E402
import pathfile              # noqa: E402
import wcol                  # noqa: E402

MOD = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_mod', 'files', 'Packfile.dat')          # read the stock files from here
TEST = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_tracktest', 'files', 'Packfile.dat')   # write ONLY here
LID = 'r04_suburbs'
# the slot's gates (game coords, from r04_suburbs.ent): finish (Checkpoint1), Checkpoint2, Checkpoint
GATES = [(321.7, 365.6), (466.1, -163.8), (-167.4, 124.4)]


def lap_polyline(pa):
    """One lap of the racing line as [(x, y, z)]: shortest route finish -> cp2 -> cp3 -> finish over the link graph
    (each link = its start node, the node 'next' chain, then the target section)."""
    nodes, secs = pa.nodes, pa.sections
    edges = {}
    for s, (pos, links, pad) in enumerate(secs):
        for l in links:
            start, tgt = (l[1] >> 8) & 0xFF, l[1] & 0xFF
            pts, i, seen = [], start, set()
            while 0 <= i < len(nodes) and i not in seen:
                seen.add(i)
                pts.append(tuple(float(v) for v in nodes[i][:3]))
                i = nodes[i][3]
            pts.append(tuple(float(v) for v in secs[tgt][0]))
            ln = sum(math.dist(pts[k], pts[k + 1]) for k in range(len(pts) - 1)) + math.dist(pos, pts[0])
            edges.setdefault(s, []).append((tgt, ln, [tuple(float(v) for v in pos)] + pts))

    def nearest_section(g):
        return min(range(len(secs)), key=lambda s: math.dist((secs[s][0][0], secs[s][0][2]), g))

    def route(a, b):
        dist, prev = {a: 0.0}, {}
        q = [(0.0, a)]
        while q:
            d, s = heapq.heappop(q)
            if s == b and d > 0:
                break
            for t, ln, pts in edges.get(s, ()):
                if d + ln < dist.get(t, 1e18) or (t == b and b == a):
                    dist[t] = d + ln
                    prev[t] = (s, pts)
                    heapq.heappush(q, (d + ln, t))
        out, s = [], b
        chain = []
        while True:
            s0, pts = prev[s]
            chain.append(pts)
            s = s0
            if s == a:
                break
        for pts in reversed(chain):
            out += pts[:-1] if out else pts[:-1]
        return out
    g = [nearest_section(x) for x in GATES]
    poly = route(g[0], g[1]) + route(g[1], g[2]) + route(g[2], g[0])
    clean = [poly[0]]
    for p in poly[1:]:
        if math.dist(p, clean[-1]) > 1.0:
            clean.append(p)
    return clean


def resample(poly, step):
    """Closed polyline resampled every `step` units (xz arc length), Chaikin-smoothed twice first."""
    for _ in range(2):
        sm = []
        for i in range(len(poly)):
            a, b = poly[i], poly[(i + 1) % len(poly)]
            sm += [tuple(0.75 * x + 0.25 * y for x, y in zip(a, b)), tuple(0.25 * x + 0.75 * y for x, y in zip(a, b))]
        poly = sm
    seg = [math.dist((poly[i][0], poly[i][2]), (poly[(i + 1) % len(poly)][0], poly[(i + 1) % len(poly)][2]))
           for i in range(len(poly))]
    total = sum(seg)
    n = max(8, int(total / step))
    out, i, acc = [], 0, 0.0
    for k in range(n):
        t = total * k / n
        while acc + seg[i] < t:
            acc += seg[i]
            i += 1
        f = (t - acc) / seg[i] if seg[i] else 0.0
        a, b = poly[i], poly[(i + 1) % len(poly)]
        out.append(tuple(x + (y - x) * f for x, y in zip(a, b)))
    return out, total


def ground_heights(pts, w):
    """Stock collision height under each point (highest polygon below point + 30), for keeping entity heights."""
    grid = {}
    for cx, cz, ps in w.cells:
        grid[(cx, cz)] = ps
    ox, oz = w.grid_origin
    out = []
    for x, y, z in pts:
        cx, cz = int((x - ox) // w.cell_size), int((z - oz) // w.cell_size)
        best = None
        for k in grid.get((cx, cz), ()):
            mat, ids = w.polys[k]
            vs = [w.verts[i] for i in ids]
            for j in range(1, len(vs) - 1):
                h = _tri_height(vs[0], vs[j], vs[j + 1], x, z)
                if h is not None and h <= y + 30 and (best is None or h > best):
                    best = h
        out.append(best if best is not None else y - 1.0)
    return out


def _tri_height(a, b, c, x, z):
    d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
    if abs(d) < 1e-9:
        return None
    l1 = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d
    l2 = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d
    l3 = 1 - l1 - l2
    if min(l1, l2, l3) < -1e-4:
        return None
    return l1 * a[1] + l2 * b[1] + l3 * c[1]


# ---------------- building ----------------
ROAD, VERGE, WALL_H, VERGE_RISE = 18.0, 30.0, 5.0, 1.0
MAT_ROAD, MAT_GRASS, MAT_WALL = 13, 8, 12            # common/globals/matattr.txt: STONE, GRASS (slower), BRICK
SEG = 20                                             # cross-sections per visual segment (atomic)
DRAW_DISTANCE = 1500.0                               # per-atomic draw distance (stock level atomics 100-400)
GRID_REACH = 1000.0                                  # generated pieces are listed in grid cells within this (keeps the u16 index list < 65536)
LEVEL_FIELDS = {'m_fFarClip': 1500.0, 'm_fFogStart': 600.0, 'm_fFogEnd': 1400.0}   # stock Suburbs 500 / 200 / 500
TEXNAMES = ('tt_road', 'tt_grass', 'tt_wall')
LOOKS = None         # (SnC Track Editor) [(3 texture names: road, verge, wall; 3 uv scales (su, sv))]: the roads' looks
PIECE_LOOK = None    # (SnC Track Editor) f(kind 'seg' / 'xseg', k) -> index into LOOKS (None: TEXNAMES, uvs as made)
PIECE_MAT = None     # (SnC Track Editor) f(owner) -> (road, verge, wall) collision materials of a road (owner: the race
                     # route None, EXTRA.col_owner for the others, -1 rooms / pools); None: MAT_ROAD, MAT_GRASS, MAT_WALL
DECO = True                                          # houses + breakable objects (devtools/trackdeco.py)
GROUND = None        # (SnC Track Editor) the terrain round the track (hills): None = as DECO
GROUND_DRIVE = None  # (SnC Track Editor) f(terrain tiles, trackworld.Track) -> (floors, walls, back): drivable ground and
                     # the play area's edge (quads), added to the collision (off-road tracks); back(road walls) -> outward
                     # walls behind the ones the ground reaches (walls have one face: from behind a racer drives through)
HOUSES = None        # (SnC Track Editor) [(faces, collision walls)] (trackdeco.house_at) instead of DECO's houses
PLANTS = None        # (SnC Track Editor) f(tr, keep-clear [(x, z, r)]) -> [trackworld.scatter tuples] instead of DECO's scatter


def frames(pts, hs):
    """Cross-sections: (centre (x, h, z), left unit vector (x, 0, z), arc length) per sample (closed loop)."""
    out, arc = [], 0.0
    n = len(pts)
    for i in range(n):
        a, b = pts[(i - 1) % n], pts[(i + 1) % n]
        tx, tz = b[0] - a[0], b[2] - a[2]
        ln = math.hypot(tx, tz) or 1.0
        tx, tz = tx / ln, tz / ln
        if i:
            arc += math.dist((pts[i][0], pts[i][2]), (pts[i - 1][0], pts[i - 1][2]))
        out.append(((pts[i][0], hs[i], pts[i][2]), (-tz, 0.0, tx), arc))
    return out


VERGE_AT = None      # optional [(left verge, right verge)] per cross-section (SnC Track Editor: a narrower verge and
                     # the wall short of halfway where another part of the road runs close); None = VERGE everywhere
ROAD_AT = None       # optional [(left, right)] road half widths per cross-section (SnC Track Editor: the inside half
                     # narrows in a bend tighter than the road, instead of folding); None = ROAD everywhere
UNDERSIDE = None     # optional f(fr, i) -> [(quad, uvs)] extra visual quads (wall material) for sections i..i+1 (SnC
                     # Track Editor: the deck under a raised part of the road); no collision
QUADS = None         # optional f(fr, i0, i1, visual) -> (road, grass, wall) replacing quads() (SnC Track Editor: walls
                     # opened at junctions with other roads, verges flattened there; visual = for the level model)
SCENERY = ()         # (SnC Track Editor) placed stock scenery: [(x, y, z, yaw, scale)]; level_model reserves the last free
SCENERY_OF = None    # (SnC Track Editor) per SCENERY placement: the index of its source (placements of the same piece
                     # share one slot; the slots go in source order); None = a slot each
SCENERY_DRAW = {}    # (SnC Track Editor) source index -> draw distance (default DRAW_DISTANCE)
SCENERY_SLOTS = []   # atomic slots for them (zero-area placeholders the pack's trm_add recipe fills from the player's
                     # game) and instances them; SCENERY_SLOTS = those slots, in order
MODELS = ()          # (SnC Track Editor) custom models: [(positions (game space), colours RGBA8, uvs, [triangles per
                     # texture], texture names[, options])], each one atomic in a free slot, drawn where it is (level_model);
                     # options {"flags": the TOR render flags (7 = see-through, as stock water), "scroll": texture names
                     # that scroll (MatFX UV transform: the .uvanim moves them)}
STOCK_SRC = ()       # (SnC Track Editor) per STOCK_POLYS entry: 'r' road / 'o' object (respawn surfaces); default 'o'
STOCK_POLYS = ()     # (SnC Track Editor) [(material, polygon)] a stock level's own collision polygons, placed (whole
                     # stock pieces: trackbuild.scenery_group_collision), kept as wound with their own materials
ORIENTED = ()        # (SnC Track Editor) [(list 0 road / 1 grass / 2 wall, polygon)] collision kept as wound (its face
                     # -(b-a)x(c-a)): a loop's road faces its middle, also upside down
HEIGHT_AT = None     # (SnC Track Editor) f(x, z) -> the road surface's height there or None (banked roads: item box
                     # rows across the road sit on the tilt); None: the frames' centre height
EXTRA_TEXTURES = ()  # (SnC Track Editor) [(name, w, h, RGBA bytes)] added to the level's texture dictionary (tex_dict)
EXTRA = None         # optional object (SnC Track Editor's other roads): .collision -> (road, grass, wall) quad lists,
                     # .pieces -> [(road, grass, wall) per visual atomic, skirts and decks included], .points -> [(x, h,
                     # z)] for the bounds and the catch plane; None = the lap only


def profile(c, l, side, verge=None, road=None):
    """Points of one side of the cross-section: road edge, verge outer, wall top (side = +1 left, -1 right)."""
    v = VERGE if verge is None else verge
    r = ROAD if road is None else road

    def at(o, dy):
        return (c[0] + l[0] * o * side, c[1] + dy, c[2] + l[2] * o * side)
    return at(r, 0.0), at(v, VERGE_RISE), at(v, VERGE_RISE + WALL_H)


def quads(fr, i0, i1):
    """Quads per surface between consecutive cross-sections i0..i1 (inclusive, wrapping): road, grass, wall lists of
    (4 points, 4 uvs). Floors are ordered so (b-a)x(c-a) points down, as the stock collision; walls face the road."""
    if QUADS:
        return QUADS(fr, i0, i1, False)
    n = len(fr)
    road, grass, wall = [], [], []
    for i in range(i0, i1):
        A, B = fr[i % n], fr[(i + 1) % n]
        va, vb = A[2] / 36.0, B[2] / 36.0 if (i + 1) % n else (A[2] + math.dist((A[0][0], A[0][2]), (B[0][0], B[0][2]))) / 36.0
        va_, vb_ = (VERGE_AT[i % n], VERGE_AT[(i + 1) % n]) if VERGE_AT else ((None, None), (None, None))
        ra_, rb_ = (ROAD_AT[i % n], ROAD_AT[(i + 1) % n]) if ROAD_AT else ((None, None), (None, None))
        Ll, Lv, Lw = profile(A[0], A[1], 1, va_[0], ra_[0])
        Rl, Rv, Rw = profile(A[0], A[1], -1, va_[1], ra_[1])
        Ll2, Lv2, Lw2 = profile(B[0], B[1], 1, vb_[0], rb_[0])
        Rl2, Rv2, Rw2 = profile(B[0], B[1], -1, vb_[1], rb_[1])
        road.append(((Rl, Rl2, Ll2, Ll), ((0, va), (0, vb), (1, vb), (1, va))))
        g = 36.0 / 12.0
        grass.append(((Ll, Ll2, Lv2, Lv), ((0, va * g), (0, vb * g), (1, vb * g), (1, va * g))))
        grass.append(((Rv, Rv2, Rl2, Rl), ((1, va * g), (1, vb * g), (0, vb * g), (0, va * g))))
        wall.append(((Lv, Lv2, Lw2, Lw), ((va * 3.6, 1), (vb * 3.6, 1), (vb * 3.6, 0), (va * 3.6, 0))))
        wall.append(((Rw, Rw2, Rv2, Rv), ((va * 3.6, 0), (vb * 3.6, 0), (vb * 3.6, 1), (va * 3.6, 1))))
    return road, grass, wall


def _down(q):
    a, b, c = q[0], q[1], q[2]
    u = [b[k] - a[k] for k in range(3)]
    v = [c[k] - a[k] for k in range(3)]
    return u[2] * v[0] - u[0] * v[2] < 0


FLAT_OFF = 0.02      # a collision quad with a corner further than this off the plane of the others: two triangles


def flat_parts(q):
    """A quad as the collision wants it: itself, or - bent (raised / lowered ground, a twisted road) - the two triangles
    it is drawn as (trackworld.join_tris: across 0-2). The game keeps one plane a polygon (its load-time list: a normal,
    then the corners), so a bent quad's floor was up to 5.6 off the ground drawn (user 2026-12-26: "painted geometry has
    bad collision ... camera position 229 27 -411": 2000 of the track's ground cells over 0.02 off, racers bumped on steps
    that are not there and sank in)."""
    if len(q) != 4:
        return [q]
    a, b, c, d = q
    u, x = [b[k] - a[k] for k in range(3)], [c[k] - a[k] for k in range(3)]
    n = (u[1] * x[2] - u[2] * x[1], u[2] * x[0] - u[0] * x[2], u[0] * x[1] - u[1] * x[0])
    ln = math.sqrt(sum(v * v for v in n))
    if ln < 1e-9 or abs(sum(n[k] * (d[k] - a[k]) for k in range(3))) / ln <= FLAT_OFF:
        return [q]
    import trackworld as Wd
    return [tuple(q[i] for i in t) for t in Wd.join_tris(q)]


def collision(fr, hs, extra=(), houses=(), drive=((), ())):
    """A Wcol: road / verges / walls (road-facing) and a grass catch plane 25 below the lowest point."""
    w = wcol.Wcol()
    vid = {}

    def v(p):
        k = tuple(round(x, 3) for x in p)
        if k not in vid:
            vid[k] = len(w.verts)
            w.verts.append(k)
        return vid[k]
    road, grass, wall = quads(fr, 0, len(fr))
    own = [[None] * len(road), [None] * len(grass), [None] * len(wall)]
    src = [['r'] * len(road), ['r'] * len(grass), ['w'] * len(wall)]   # (w.src: what each polygon is, for respawn)
    if EXTRA:
        road, grass, wall = road + EXTRA.collision[0], grass + EXTRA.collision[1], wall + EXTRA.collision[2]
        co = getattr(EXTRA, 'col_owner', None)
        cs = getattr(EXTRA, 'col_src', None)
        for j in range(3):
            # (pieces added after net.extra() made the owners, as placed models' and scenery's boxes: no road, -1;
            # before 2026-12-03 the zip below cut them off and they never reached the game)
            own[j] += (list(co[j]) + [-1] * (len(EXTRA.collision[j]) - len(co[j]))) if co else [-1] * len(EXTRA.collision[j])
            # (col_src: 'r' / 'g' / 'o' per quad as listed; the rest objects)
            s = list(cs[j]) if cs else []
            src[j] += [('w' if j == 2 else c) for c in s[:len(EXTRA.collision[j])]] + \
                ['w' if j == 2 else 'o'] * (len(EXTRA.collision[j]) - len(s))
    w.src = []
    for j, (mat0, qs, floor) in enumerate(((MAT_ROAD, road, True), (MAT_GRASS, grass, True), (MAT_WALL, wall, False))):
        for (q, _), o, sc in zip(qs, own[j], src[j]):
            w.src.append(sc)
            mat = PIECE_MAT(o)[j] if PIECE_MAT else mat0
            if floor:
                for part in flat_parts(q):
                    w.polys.append((mat, [v(p) for p in (part if _down(part) else part[::-1])]))
                w.src += [sc] * (len(w.polys) - len(w.src))
            else:
                # walls: one face, towards the road (quads() orders them so -(b-a)x(c-a) points at the road, the
                # stock normal convention); both faces snagged the karts (2026-11-15)
                for part in _wall_parts(q):
                    w.polys.append((mat, [v(p) for p in part]))
                w.src += [sc] * (len(w.polys) - len(w.src))
    for j, q in ORIENTED:                                 # (as wound: a loop's road)
        w.polys.append((PIECE_MAT(-1)[j] if PIECE_MAT else (MAT_ROAD, MAT_GRASS, MAT_WALL)[j], [v(p) for p in q]))
        w.src.append('w' if j == 2 else 'r')
    for k, (mat, q) in enumerate(STOCK_POLYS):            # (as wound: whole stock pieces' own collision)
        w.polys.append((mat, [v(p) for p in q]))
        w.src.append(STOCK_SRC[k] if k < len(STOCK_SRC) else 'o')
    for q in extra:                                       # podium pad
        q = q if _down(q) else q[::-1]
        w.polys.append((MAT_ROAD, [v(p) for p in q]))
        w.src.append('r')
    for _, walls in houses:                               # house walls, facing out (devtools/trackdeco.py)
        for q in walls:
            w.polys.append((MAT_WALL, [v(p) for p in q]))
            w.src.append('w')
    for q in drive[0]:                                    # drivable ground (GROUND_DRIVE): quads, or (quad, material)
        q, mat = (q[0], q[1]) if len(q) == 2 else (q, MAT_GRASS)
        for part in flat_parts(q):
            w.polys.append((mat, [v(p) for p in (part if _down(part) else part[::-1])]))
            w.src.append('g')
    for q in drive[1]:                                    # the play area's edge (facing in)
        w.polys.append((MAT_WALL, [v(p) for p in q]))
        w.src.append('w')
    if len(drive) > 2 and drive[2]:                       # the road walls' backs where the ground beside them is driven on
        for q in drive[2]([q for q, _ in wall]):
            w.polys.append((MAT_WALL, [v(p) for p in q]))
            w.src.append('w')
    xs = [p[0][0] for p in fr] + ([p[0] for p in EXTRA.points] if EXTRA else [])
    zs = [p[0][2] for p in fr] + ([p[2] for p in EXTRA.points] if EXTRA else [])
    y0 = min(list(hs) + ([p[1] for p in EXTRA.points] if EXTRA else []) +
             [p[1] for q in drive[0] for p in (q[0] if len(q) == 2 else q)]) - 25.0    # (below the lowest drivable ground)
    plane = [(min(xs) - 300, y0, min(zs) - 300), (max(xs) + 300, y0, min(zs) - 300),
             (max(xs) + 300, y0, max(zs) + 300), (min(xs) - 300, y0, max(zs) + 300)]
    plane = plane if _down(plane) else plane[::-1]
    w.polys.append((MAT_GRASS, [v(p) for p in plane]))
    w.src.append('w')                                     # (the catch plane: under a respawn box)
    _drop_degenerate(w)
    w.extra = sum(len(ids) for _, ids in w.polys)
    w.raw_header = None
    w.set_bounds()
    w.grid_inv = (1.0 / 6.0, 1.0 / 6.0)
    w.build_cells('box')
    return w, y0


def _wall_parts(q):
    """A wall quad as flat_parts, across 0-2 (upright: join_tris looks from above)."""
    p = flat_parts(q)
    return p if len(p) == 1 else [(q[0], q[1], q[2]), (q[0], q[2], q[3])]


def _drop_degenerate(w):
    """Polygons with no area are left out of the collision, and a corner given twice is given once (a quad with two
    corners on one point is a triangle). The game's own normal of such a polygon is 0 / 0: a kart touching it goes
    NaN (user 2026-12-09: "on camera position 653 56 -110 on my track, playing as donkey, I respawn when I go over
    that spot" - placed ground's triangle (652.69, 54.04, -109.25) twice + (650, 53.16, -105): a corner joined onto
    the road's edge landed on its neighbour, both rounded to one vertex). Same test as the objects' slivers
    (trackbuild): area normal under 1e-4, an edge under 0.01, or under 0.01 across."""
    import math
    keep_p, keep_s, dropped = [], [], 0
    src = getattr(w, 'src', None)
    for k, (mat, ids) in enumerate(w.polys):
        q = [i for j, i in enumerate(ids) if i != ids[j - 1]] if len(ids) > 1 else list(ids)
        ok = len(set(q)) >= 3
        if ok:
            vs = [w.verts[i] for i in q]
            n = [0.0, 0.0, 0.0]
            for j in range(len(vs)):
                a, b = vs[j], vs[(j + 1) % len(vs)]
                n[0] += (a[1] - b[1]) * (a[2] + b[2])
                n[1] += (a[2] - b[2]) * (a[0] + b[0])
                n[2] += (a[0] - b[0]) * (a[1] + b[1])
            L = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
            es = [math.dist(vs[j], vs[(j + 1) % len(vs)]) for j in range(len(vs))]
            ok = not (L < 1e-4 or min(es) < 0.01 or L / max(es) < 0.01)
        if ok:
            keep_p.append((mat, q))
            if src is not None and k < len(src):
                keep_s.append(src[k])
        else:
            dropped += 1
    if dropped:
        w.polys = keep_p
        if src is not None:
            w.src = keep_s
    w.degenerate_dropped = dropped


def textures():
    """(name, w, h, RGBA) for the road, grass and wall."""
    import random
    rnd = random.Random(7)
    out = []
    W = H = 128
    px = bytearray()
    for y in range(H):
        for x in range(W):
            g = 70 + rnd.randint(-10, 10)
            c = (g, g, g + 4)
            if abs(x - 64) < 2 and (y // 16) % 2 == 0:
                c = (235, 235, 230)
            if x < 4 or x > 123:
                c = (235, 235, 230)
            px += bytes(c) + b'\xff'
    out.append(('tt_road', W, H, bytes(px)))
    px = bytearray()
    for y in range(H):
        for x in range(W):
            g = rnd.randint(-18, 18)
            px += bytes((60 + g // 2, 140 + g, 50 + g // 2, 255))
    out.append(('tt_grass', W, H, bytes(px)))
    px = bytearray()
    for y in range(H):
        for x in range(W):
            red = (x // 32) % 2 == 0
            c = (200, 40, 40) if red else (235, 235, 235)
            if y < 6 or y > 121:
                c = (90, 90, 90)
            px += bytes(c) + b'\xff'
    out.append(('tt_wall', W, H, bytes(px)))
    return out


def level_model(stock, fr, extra=(), houses=(), world=None):
    """The slot's level .trm: stock atomics 0..24 kept (Suburbs' trees, shrubs, flowers... reused as props, see
    devtools/trackworld.py), generated geometry in the atomics from 25 on (the circuit segments: road, grass, wall
    materials; the houses; the terrain tiles), every other atomic a single zero-area triangle (the file keeps its
    atomic and frame counts and header tables). world = (terrain tiles, props) from trackworld, or None."""
    import rwgeom as G
    import trackworld as W
    d = bytes(stock)
    ats = G.atomics(d)
    tmpl0 = d[ats[0][0]:ats[0][0] + ats[0][1]]
    base_mat = G.materials_of(tmpl0)[0]
    mats = [G.material_from(base_mat, t) for t in TEXNAMES]
    n = len(fr)
    nseg = (n + SEG - 1) // SEG
    tiles, props, under = world if world else ([], [], ())
    slots = [k for k in range(len(ats)) if k not in W.KEEP_ATOMICS]
    pieces = [('seg', k) for k in range(nseg)] + [('house', k) for k in range(len(houses)) if houses[k][0]] + \
             [('ground', k) for k in range(len(tiles))] + [('xseg', k) for k in range(len(EXTRA.pieces) if EXTRA else 0)]
    nsrc = (max(SCENERY_OF) + 1 if SCENERY_OF else 0) if SCENERY_OF is not None else len(SCENERY)
    # soft texture edges (trackworld.FRINGE): see-through atomics after every other piece; with few atomics left,
    # fewer and larger ones
    fringe = [f for f in (getattr(W, 'FRINGE_TILES', None) or []) if f] if tiles else []
    smooth = W.smooth_normals(tiles) if tiles and getattr(W, 'SMOOTH', False) else None   # (smooth ground lighting)
    free = len(slots) - (len(pieces) + nsrc + len(MODELS))
    if len(fringe) > free:
        fewer = [[] for _ in range(max(0, free))]
        for k, f in enumerate(fringe):
            if fewer:
                fewer[k * len(fewer) // len(fringe)].extend(f)
        if not fewer:
            print('soft texture edges: left out (no atomic is free for them)')
        fringe = [f for f in fewer if f]
    # painted paths (trackworld.PATHS): one see-through atomic each, after the soft edges (drawn over them); with few
    # atomics left, several in one (and the soft edges fewer first)
    pths = list(getattr(W, 'PATHS', None) or []) if tiles else []
    if pths:
        room = max(0, free - (1 if fringe else 0))
        if len(pths) > room:
            grp = [[] for _ in range(room)]
            for k, pa in enumerate(pths):
                if grp:
                    grp[k * len(grp) // len(pths)].append(pa)
            if not grp:
                print('ground paths: left out (no atomic is free for them)')
            pths = [g for g in grp if g]
        else:
            pths = [[pa] for pa in pths]
        if fringe and len(fringe) > free - len(pths):
            fewer = [[] for _ in range(max(0, free - len(pths)))]
            for k, f in enumerate(fringe):
                if fewer:
                    fewer[k * len(fewer) // len(fringe)].extend(f)
            fringe = [f for f in fewer if f]
    fringe_slots = []
    pieces += [('fringe', k) for k in range(len(fringe))]
    pieces += [('path', k) for k in range(len(pths))]
    verges = []                                               # (the paths lie on the roads' verges too)
    if pths:
        for k in range(nseg):
            verges += (QUADS(fr, k * SEG, min(n, (k + 1) * SEG), True) if QUADS else quads(fr, k * SEG, min(n, (k + 1) * SEG)))[1]
        if EXTRA:
            for piece in EXTRA.pieces:
                verges += piece[1]
    assert len(pieces) + nsrc + len(MODELS) <= len(slots), (len(pieces), nsrc, len(MODELS), len(slots))
    global SCENERY_SLOTS
    SCENERY_SLOTS = slots[len(pieces):len(pieces) + nsrc] if SCENERY else []
    model_slots = slots[len(pieces) + nsrc:len(pieces) + nsrc + len(MODELS)]
    new = {}
    # baked lighting (devtools/trackbake.py): the lap's surfaces, the houses and the tree canopies cast the shadows
    import trackbake as B
    allq = [q for qs in (QUADS(fr, 0, n, True) if QUADS else quads(fr, 0, n)) for q, _ in qs] + list(extra)
    if EXTRA:
        allq += [q for piece in EXTRA.pieces for qs in piece for q, _ in qs]
    if UNDERSIDE:
        allq += [q for i in range(n) for q, _ in UNDERSIDE(fr, i)]
    allq += [f[1] for faces, _ in houses for f in faces if f[4] != 'panel']
    allq += W.tree_proxies(props)
    occ = B.Occluders(allq)
    bk = B.Baker(occ, under)
    gen = {}
    for (kind, k), s in zip(pieces, slots):
        if kind in ('seg', 'xseg'):
          lt, lu = (LOOKS[PIECE_LOOK(kind, k) if PIECE_LOOK else 0] if LOOKS else (TEXNAMES, None))
          if kind == 'xseg':
            surf = EXTRA.pieces[k]                            # (another road: skirts and decks already in)
          else:
            i0, i1 = k * SEG, min(n, (k + 1) * SEG)
            surf = QUADS(fr, i0, i1, True) if QUADS else quads(fr, i0, i1)
            if k == 0 and extra:                              # the podium pad goes with the road material
                surf = (surf[0] + [(q, ((0, 0), (1, 0), (1, 1), (0, 1))) for q in extra],) + tuple(surf[1:])
            # wall skirts: 5 below each wall's bottom edge, grey band of the wall texture (the terrain outside meets
            # the wall lower than the verge top)
            sk = []
            for q, t in surf[2]:
                q2 = W.skirt(q)
                if q2:
                    u0, u1 = t[0][0], t[1][0]
                    sk.append((q2, ((u1, 0.97), (u0, 0.97), (u0, 1.0), (u1, 1.0))))
            if UNDERSIDE:
                sk += [qt for i in range(i0, i1) for qt in UNDERSIDE(fr, i)]
            surf = (surf[0], surf[1], surf[2] + sk)
          pos, col, uv, lists = [], [], [], []
          for m, qs in enumerate(surf):
              tris = []
              for q0, t0 in qs:
                  nrm = B.normal(q0)
                  for q1, t1 in B.subdivide(q0, t0):
                      for q, t, cs in bk.refine(q1, t1, nrm, m == 2):
                          base = len(pos)
                          for pp, tt, cc in zip(q, t, cs):
                              # level models are stored with X mirrored relative to the collision and the game
                              # world (stock Suburbs: visual vertices match the .wcol only with x negated;
                              # 2026-11-15 the unmirrored first build was drawn across x = 0 from its collision)
                              pos.append((-pp[0], pp[1], pp[2]))
                              uv.append(tt if lu is None else (tt[0] * lu[m][0], tt[1] * lu[m][1]) if len(lu[m]) < 5 else
                                        __import__('trackworld').uv_move((tt[0] * lu[m][0], tt[1] * lu[m][1]), lu[m][2:5]))
                              col.append(cc)
                          for tri in ((0, 1, 2), (0, 2, 3)):
                              tris.append(tuple(base + j for j in tri))
                              tris.append(tuple(base + j for j in tri[::-1]))
              lists.append(tris)
          mesh = G.make_mesh(pos, col, uv, lists)
          g = G.geometry_chunk(mesh, list(lt) if LOOKS else TEXNAMES, s + 1, flags=0x0101004F,
                               materials=[G.material_from(base_mat, t) for t in lt] if LOOKS else mats)
        elif kind == 'house':
            g = _house_geometry(G, B, bk, base_mat, houses[k][0], s + 1)
        elif kind == 'fringe':
            g = _fringe_geometry(G, B, bk, base_mat, fringe[k], s + 1, W.FRINGE_LIFT, smooth,
                                 W.join_move if getattr(W, 'JOIN_MOVE', None) else None)
            fringe_slots.append(s)
        elif kind == 'path':
            g = _path_geometry(G, B, bk, base_mat, pths[k], tiles, s + 1, W.PATH_LIFT, smooth,
                               W.join_move if getattr(W, 'JOIN_MOVE', None) else None, verges)
            fringe_slots.append(s)
        else:
            tint = getattr(W, 'TINT', None)                     # (SnC Track Editor: painted textures' tints)
            g = _house_geometry(G, B, bk, base_mat, [(nm, q, W.tex_uv(nm, t), None,
                                                     'ground' if near else 'ground_far', tint(q) if tint else None)
                                                     for q, t, near in tiles[k]
                                                     for nm in [(W.PAINT(q) if W.PAINT else None) or W.GRASS]], s + 1, smooth,
                                W.join_move if getattr(W, 'JOIN_MOVE', None) else None)
        gen[s] = g
    model_opts = {s: dict(flags=7, matfx=False) for s in fringe_slots}   # (see-through: TOR flags 7, as water)
    for m, s in zip(MODELS, model_slots):              # custom models: X mirrored, both windings
        mpos, mcol, muv, mlists, mtex = m[:5]
        opts = m[5] if len(m) > 5 else {}
        scroll = set(opts.get('scroll', ()))
        lists = [[t for tri in tris for t in (tri, tri[::-1])] for tris in mlists]
        mesh = G.make_mesh([(-p[0], p[1], p[2]) for p in mpos], mcol, muv, lists)
        gen[s] = G.geometry_chunk(mesh, list(mtex), s + 1, flags=0x0101004F,
                                  materials=[G.material_from(base_mat, t, uv_anim=t in scroll) for t in mtex])
        if opts:
            model_opts[s] = dict(flags=int(opts.get('flags', 0)), matfx=bool(scroll))
    for s in range(len(ats)):
        a, ln = ats[s]
        tmpl = d[a:a + ln]
        if s in gen:
            new[s] = G.atomic_chunk(tmpl, gen[s], draw_distance=DRAW_DISTANCE, **model_opts.get(s, {}))
        elif s in W.KEEP_ATOMICS:
            if s in W.DRAW:                                   # a reused prop: its own geometry, a longer draw distance
                geo = next(tmpl[x:x + 12 + y] for t, x, y in G.X.rw_chunks(tmpl, 12, len(tmpl)) if t == 0x0F)
                new[s] = G.atomic_chunk(tmpl, geo, draw_distance=W.DRAW[s])
        else:
            mesh = dict(arrays={9: [(0.0, 0.0, 0.0)], 11: [(0, 0, 0, 0)], 13: [(0.0, 0.0)]},
                        corners=[(0, 0, 0)], lists=[[(0, 0, 0)]])
            g = G.geometry_chunk(mesh, None, s + 1, flags=0x0101004F, materials=G.materials_of(tmpl)[:1])
            new[s] = G.atomic_chunk(tmpl, g)
    inst = [(None, s, 0xFFFFFFFF) for s in sorted(gen)]
    if SCENERY_OF is None:
        inst += [(pl, s, 0xFFFFFFFF) for pl, s in zip(SCENERY, SCENERY_SLOTS)]
    else:
        inst += [(pl, SCENERY_SLOTS[i], 0xFFFFFFFF) for pl, i in zip(SCENERY, SCENERY_OF)]
    # props: tint from the sun at the top of the plant (stock levels shade instances the same way: lit ones white,
    # shaded ones blue-grey); the ray starts above the tree's own canopy proxy
    for a_, x, y, z, yaw, sc, r, h, kind in props:
        top = (x, y + h + 0.6, z)
        lit = not occ.blocked(top, B.SUN)
        inst.append(((x, y, z, yaw, sc), a_, 0xFFFFFFFF if lit else 0xFF8A8C9E))
    out = G.replace_atomics(d, new)
    draw = dict(W.DRAW)
    draw.update({SCENERY_SLOTS[i]: dd for i, dd in SCENERY_DRAW.items() if i < len(SCENERY_SLOTS)})
    return level_header(out, inst, fr, draw), nseg


def _house_geometry(G, B, bk, base_mat, faces, serial, smooth=None, move=None):
    """One house (devtools/trackdeco.py faces) as a geometry chunk: a display list per texture, baked colours. (Also
    the terrain tiles: with smooth = trackworld.smooth_normals the ground is lit with a normal per corner.)"""
    texs = sorted({f[0] for f in faces})
    pos, col, uv, lists = [], [], [], [[] for _ in texs]
    for f in faces:
        tex, q0, t0, n_out, kind = f[:5]
        tint = f[5] if len(f) > 5 else None                   # (an optional tint (r, g, b): multiplied into the colours)
        nrm = tuple(smooth[round(p[0], 2), round(p[2], 2)] for p in q0) if smooth else B.normal(q0)
        for q1, t1 in (B.subdivide(q0, t0) if not kind.startswith('ground') else [(q0, t0)]):
          for q, t, cs in bk.refine(q1, t1, nrm, kind not in ('roof', 'ground', 'ground_far'),
                                    {'ground': 5.0, 'ground_far': 1e9}.get(kind, B.MIN_SIZE)):
            base = len(pos)
            split = ((0, 1, 2), (0, 2, 3))
            if move:                                          # (the ground: joined corners on the roads' edges)
                import trackworld as Wm
                q = [move(p) for p in q]
                split = Wm.join_tris(q)
            for p, tt, cc in zip(q, t, cs):
                pos.append((-p[0], p[1], p[2]))               # level models are X-mirrored (see level_model)
                uv.append(tt)
                col.append(cc if not tint else (cc[0] * tint[0] // 255, cc[1] * tint[1] // 255, cc[2] * tint[2] // 255) + tuple(cc[3:]))
            for tri in split:
                lists[texs.index(tex)].append(tuple(base + j for j in tri))
                if not kind.startswith('ground'):
                    # terrain is one-sided: stock ground triangles are all wound one way (stored (b-a)x(c-a) up,
                    # 234/234 on Suburbs' ground atomics); terrain quads give that winding once X is mirrored
                    lists[texs.index(tex)].append(tuple(base + j for j in tri[::-1]))
    mesh = G.make_mesh(pos, col, uv, lists)
    return G.geometry_chunk(mesh, texs, serial, flags=0x0101004F,
                            materials=[G.material_from(base_mat, t) for t in texs])


def _fringe_geometry(G, B, bk, base_mat, faces, serial, lift, smooth=None, move=None):
    """Soft texture edges (trackworld.FRINGE: faces (texture, 4 points, 4 uvs, 4 alphas, near)) as a geometry chunk:
    each a copy of the ground quad under it - the same cuts (the bake's refine), the same baked colours, `lift`
    higher - with the alphas spread over it (bilinear in x, z); a display list per texture, in the textures' order
    (the later ones lie over the earlier ones); one face, as the ground."""
    texs = sorted({f[0] for f in faces})
    pos, col, uv, lists = [], [], [], [[] for _ in texs]
    for f in faces:
        tex, q0, t0, al, near = f[:5]
        tint = f[5] if len(f) > 5 else None                   # (SnC Track Editor: a tint, or the colour-only paint's colour)
        dl = 0.03 if tex == 'zz_colour' else 0.0              # (the colour-only paint: over the soft edges)
        t0 = __import__('trackworld').tex_uv(tex, t0)    # (its size: trackworld.TEX_UV)
        nrm = tuple(smooth[round(p[0], 2), round(p[2], 2)] for p in q0) if smooth else B.normal(q0)
        x0, x1 = min(p[0] for p in q0), max(p[0] for p in q0)
        z0, z1 = min(p[2] for p in q0), max(p[2] for p in q0)
        A = {(p[0] > (x0 + x1) / 2, p[2] > (z0 + z1) / 2): a for p, a in zip(q0, al)}
        for q, t, cs in bk.refine(q0, t0, nrm, False, 5.0 if near else 1e9):
            base = len(pos)
            split = ((0, 1, 2), (0, 2, 3))
            if move:                                          # (as the ground under it)
                import trackworld as Wm
                split = Wm.join_tris([move(p) for p in q])
            for p, tt, cc in zip(q, t, cs):
                fx, fz = (p[0] - x0) / ((x1 - x0) or 1.0), (p[2] - z0) / ((z1 - z0) or 1.0)
                a = (A.get((False, False), 0.0) * (1 - fx) * (1 - fz) + A.get((True, False), 0.0) * fx * (1 - fz) +
                     A.get((False, True), 0.0) * (1 - fx) * fz + A.get((True, True), 0.0) * fx * fz)
                if move:
                    p = move(p)
                pos.append((-p[0], p[1] + lift + dl, p[2]))   # level models are X-mirrored (see level_model)
                uv.append(tt)
                if tint:
                    cc = (cc[0] * tint[0] // 255, cc[1] * tint[1] // 255, cc[2] * tint[2] // 255)
                col.append((cc[0], cc[1], cc[2], max(0, min(255, int(round(255 * a))))))
            for tri in split:
                lists[texs.index(tex)].append(tuple(base + j for j in tri))
    mesh = G.make_mesh(pos, col, uv, lists)
    return G.geometry_chunk(mesh, texs, serial, flags=0x0101004F,
                            materials=[G.material_from(base_mat, t) for t in texs])


def _clip_tri(poly, a, b, c):
    """A convex polygon [(x, z)] cut down to the triangle a b c (x / z, either winding)."""
    o = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    for p, q in ((a, b), (b, c), (c, a)):
        if not poly:
            break
        ex, ez = q[0] - p[0], q[1] - p[1]
        f = [o * (ex * (v[1] - p[1]) - ez * (v[0] - p[0])) for v in poly]
        out = []
        for k in range(len(poly)):
            v, w, fv, fw = poly[k], poly[(k + 1) % len(poly)], f[k], f[(k + 1) % len(poly)]
            if fv >= 0:
                out.append(v)
            if (fv >= 0) != (fw >= 0):
                t = fv / (fv - fw)
                out.append((v[0] + (w[0] - v[0]) * t, v[1] + (w[1] - v[1]) * t))
        poly = out
    return poly


def _bary(p, a, b, c):
    """p's weights in the triangle a b c (x / z), or None (no area)."""
    d = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    if abs(d) < 1e-12:
        return None
    wb = ((p[0] - a[0]) * (c[1] - a[1]) - (p[1] - a[1]) * (c[0] - a[0])) / d
    wc = ((b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])) / d
    return (1.0 - wb - wc, wb, wc)


def path_faces(ribbon, tris):
    """A path's ribbon (trackworld.PATHS) laid on ground triangles [(3 points, 3 colours)]: [(3 points, 3 uvs, 3
    colours (the ground's, the ribbon's alpha))] - every part of the ribbon over a triangle, on its plane, wound as it
    is. == the editor's ground.h path_lay (on the editor's own ground triangles)."""
    cell = 8.0
    grid = {}
    for n, t in enumerate(ribbon):
        xs, zs = [v[0] for v in t], [v[1] for v in t]
        for i in range(math.floor(min(xs) / cell), math.floor(max(xs) / cell) + 1):
            for j in range(math.floor(min(zs) / cell), math.floor(max(zs) / cell) + 1):
                grid.setdefault((i, j), []).append(n)
    out = []
    for P, cs in tris:
        g = [(p[0], p[2]) for p in P]
        og = (g[1][0] - g[0][0]) * (g[2][1] - g[0][1]) - (g[1][1] - g[0][1]) * (g[2][0] - g[0][0])
        if abs(og) < 1e-9:
            continue
        xs, zs = [p[0] for p in g], [p[1] for p in g]
        near = set()
        for i in range(math.floor(min(xs) / cell), math.floor(max(xs) / cell) + 1):
            for j in range(math.floor(min(zs) / cell), math.floor(max(zs) / cell) + 1):
                near.update(grid.get((i, j), ()))
        for n in sorted(near):
            r = ribbon[n]
            rr = [(v[0], v[1]) for v in r]
            poly = _clip_tri(list(g), *rr)
            if len(poly) < 3:
                continue
            vs = []
            for p in poly:
                wg, wr = _bary(p, *g), _bary(p, *rr)
                if wg is None or wr is None:
                    break
                y = sum(w * q[1] for w, q in zip(wg, P))
                col = tuple(max(0, min(255, int(round(sum(w * cc[k] for w, cc in zip(wg, cs)))))) for k in range(3))
                a = max(0, min(255, int(round(255 * sum(w * v[4] for w, v in zip(wr, r))))))
                vs.append(((p[0], y, p[1]), (sum(w * v[2] for w, v in zip(wr, r)), sum(w * v[3] for w, v in zip(wr, r))), col + (a,)))
            else:
                for k in range(1, len(vs) - 1):
                    t = (vs[0], vs[k], vs[k + 1])
                    o = (t[1][0][0] - t[0][0][0]) * (t[2][0][2] - t[0][0][2]) - (t[1][0][2] - t[0][0][2]) * (t[2][0][0] - t[0][0][0])
                    if abs(o) < 1e-9:
                        continue
                    if o < 0:                                 # (wound as the ground: -(b-a)x(c-a) up, _up)
                        t = (t[0], t[2], t[1])
                    out.append(tuple(zip(*t)))
    return out


def _path_geometry(G, B, bk, base_mat, group, tiles, serial, lift, smooth=None, move=None, verges=()):
    """Painted paths (trackworld.PATHS, a group of them) as a geometry chunk: each laid on the ground as it is drawn
    (_house_geometry's ground: the bake's refine, the joined corners moved, the same split) and on the roads' verges as
    they are drawn (verges: their quads; level_model's subdivide and refine), `lift` higher, with their baked colours
    and the ribbon's alpha; a display list per path. Not on the roads themselves: a path ends cleanly at the road."""
    import trackworld as Wm
    texs = sorted({t for t, _ in group})
    pos, col, uv, lists = [], [], [], [[] for _ in texs]
    for tex, ribbon in group:
        xs = [v[0] for t in ribbon for v in t]
        zs = [v[1] for t in ribbon for v in t]
        bx0, bx1, bz0, bz1 = min(xs), max(xs), min(zs), max(zs)
        gt = []
        for tile in tiles:
            for q0, t0, near in tile:
                if (max(p[0] for p in q0) < bx0 - 1 or min(p[0] for p in q0) > bx1 + 1 or
                        max(p[2] for p in q0) < bz0 - 1 or min(p[2] for p in q0) > bz1 + 1):
                    continue
                nrm = tuple(smooth[round(p[0], 2), round(p[2], 2)] for p in q0) if smooth else B.normal(q0)
                for q, t, cs in bk.refine(q0, t0, nrm, False, 5.0 if near else 1e9):
                    split = ((0, 1, 2), (0, 2, 3))
                    if move:
                        q = [move(p) for p in q]
                        split = Wm.join_tris(q)
                    for tri in split:
                        gt.append((tuple(q[j] for j in tri), tuple(cs[j] for j in tri)))
        for q0, t0 in verges:
            if (max(p[0] for p in q0) < bx0 - 1 or min(p[0] for p in q0) > bx1 + 1 or
                    max(p[2] for p in q0) < bz0 - 1 or min(p[2] for p in q0) > bz1 + 1):
                continue
            nrm = B.normal(q0)
            for q1, t1 in B.subdivide(q0, t0):
                for q, t, cs in bk.refine(q1, t1, nrm, False):
                    for tri in ((0, 1, 2), (0, 2, 3)):
                        gt.append((tuple(q[j] for j in tri), tuple(cs[j] for j in tri)))
        faces = path_faces(ribbon, gt)
        area = sum(abs((f[0][1][0] - f[0][0][0]) * (f[0][2][2] - f[0][0][2]) - (f[0][1][2] - f[0][0][2]) * (f[0][2][0] - f[0][0][0])) / 2
                   for f in faces)
        ym = (sum(sum(p[1] for p in f[0]) / 3 * abs((f[0][1][0] - f[0][0][0]) * (f[0][2][2] - f[0][0][2]) - (f[0][1][2] - f[0][0][2]) *
                                                   (f[0][2][0] - f[0][0][0])) / 2 for f in faces) / area) if area > 0 else 0.0
        print('ground path (%s): %d triangles on the ground, area %.2f, mean height %.3f' % (tex, len(faces), area, ym))
        for P, T, Cs in faces:
            base = len(pos)
            for p, tt, cc in zip(P, T, Cs):
                pos.append((-p[0], p[1] + lift, p[2]))        # level models are X-mirrored (see level_model)
                uv.append(tt)
                col.append(cc)
            lists[texs.index(tex)].append((base, base + 1, base + 2))
    if not pos:                                               # (no ground under them: one empty triangle)
        pos, col, uv = [(0.0, 0.0, 0.0)], [(0, 0, 0, 0)], [(0.0, 0.0)]
    lists = [ls or [(0, 0, 0)] for ls in lists]               # (a path with nothing on the ground: an empty triangle)
    mesh = G.make_mesh(pos, col, uv, lists)
    return G.geometry_chunk(mesh, texs, serial, flags=0x0101004F,
                            materials=[G.material_from(base_mat, t) for t in texs])


def level_header(d, inst, fr=None, draw=None):
    """Write the level's render instances and visibility grid.
    Level header (decoded 2026-11-15 from the loader 0x80147760 and r04_suburbs):
      +0x98 instances x count[3] (1019), 8 bytes {u16 frame, u16 atomic, u32 ARGB tint}: what is drawn (an atomic
            at a frame, tinted; one atomic can have many instances), then u16 parent per frame (count[5] 1094;
            frame 0 = root, -1), then the frame matrices (16 BE floats, rows right / up / at / position, model
            space, i.e. X mirrored),
      then count at file +0x28 (u16) x 84-byte OCCLUDER records (below),
      then the visibility block, size at file +0x4C: u32 16, f32 origin x, f32 cell x, f32 origin z, f32 cell z,
            256 x {u16 start, u16 count}, u16 instance indices; the camera's cell lists the instances to draw.
      +4 = header struct size (first atomic - 16).
    inst: [(placement, atomic, tint)]: placement None = frame 0 (identity; generated geometry is already in place),
    or (x, y, z, yaw, scale) in game space: a frame of its own, parent 0 (frames are taken from those the stock
    instances used). The grid is refitted to the lap (+160) and each cell lists the instances whose bounding sphere
    comes within its draw distance (`draw` {atomic: distance}, default DRAW_DISTANCE); cells farther than 120 from
    the centre line (no camera goes there) list nothing, which keeps the index list within u16 starts."""
    import rwgeom as G
    import trmclips as T
    d = bytearray(d)
    m = T.Trm(bytes(d))
    ninst, nb = m.counts[3], m.counts[5]
    par = 0x98 + 8 * ninst
    o = par + 2 * nb                                    # frame matrices
    stock_frames = sorted({struct.unpack_from('>H', d, 0x98 + 8 * k)[0] for k in range(ninst)} - {0})
    if len(inst) > ninst or sum(1 for it in inst if it[0] is not None) > len(stock_frames):
        # (SnC Track Editor: more plants than the level has room for) the last placed ones are left out
        keep, used = [], 0
        for it in inst:
            if len(keep) >= ninst:
                break
            if it[0] is not None:
                if used >= len(stock_frames):
                    continue
                used += 1
            keep.append(it)
        print('level model: %d of %d placed pieces left out (room for %d instances, %d frames)' %
              (len(inst) - len(keep), len(inst), ninst, len(stock_frames)))
        inst = keep
    free = iter(stock_frames)
    spheres = {}
    for k, (a, ln) in enumerate(G.atomics(bytes(d))):
        for t, x, y in G.X.rw_chunks(bytes(d), a + 12, a + ln):
            if t == 0x0F:
                spheres[k] = struct.unpack_from('<4f', d, x + 40)
                break
    cen = []
    for k, (pl, a, tint) in enumerate(inst):
        f = 0
        sx, sy, sz, sr = spheres[a]
        if pl is not None:
            x, y, z, yaw, sc = pl[:5]
            f = next(free)
            cy, sn = math.cos(yaw) * sc, math.sin(yaw) * sc
            if len(pl) > 5:                             # (SnC Track Editor "roll": the frame's 16 values given, model
                rows = pl[5]                            #  space; trackbuild.place_scenery / roll_place)
                struct.pack_into('>16f', d, o + 64 * f, *rows)
                wx = sx * rows[0] + sy * rows[4] + sz * rows[8] + rows[12]
                wz = sx * rows[2] + sy * rows[6] + sz * rows[10] + rows[14]
            else:
                struct.pack_into('>16f', d, o + 64 * f, cy, 0, -sn, 0, 0, sc, 0, 0, sn, 0, cy, 0, -x, y, z, 1)
                # world sphere (model space): rotate the local centre by the yaw, scale, move
                wx = -x + (sx * cy + sz * sn)
                wz = z + (-sx * sn + sz * cy)
            struct.pack_into('>h', d, par + 2 * f, 0)
            cen.append((wx, wz, sr * sc, (draw or {}).get(a, DRAW_DISTANCE)))
        else:
            cen.append((sx, sz, sr, GRID_REACH))
        struct.pack_into('>HHI', d, 0x98 + 8 * k, f, a, tint)
    for k in range(len(inst), ninst):                 # the remaining stock instances: never listed in the grid
        pass
    nrec = struct.unpack_from('>H', d, 0x28)[0]
    # the 84-byte records are OCCLUDER quads (21 floats: centre, half sizes, axis, 4 corners; model space): the
    # renderer skips instances hidden behind one unless the camera is close. Suburbs' record 0 spans model x
    # -252..200, z 294..522 and hid the custom lap's segment before the start straight until the kart was nearly on
    # it (2026-11-15). Collapsed to a zero-size point far below the map, keeping the file layout.
    for k in range(nrec):
        struct.pack_into('>21f', d, o + 64 * nb + 84 * k, 0.0, -5000.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0,
                         *([0.0, -5000.0, 0.0] * 4))
    vis = o + 64 * nb + 84 * nrec
    vsize = struct.unpack_from('>I', d, 0x4C)[0]
    assert struct.unpack_from('>I', d, vis)[0] == 16, 'visibility block'
    n = len(inst)
    if fr is None:
        head = bytes(d[vis:vis + 20])
        block = head + b''.join(struct.pack('>HH', 0, n) for _ in range(256)) + struct.pack('>%dH' % n, *range(n))
    else:
        tx = [-c[0][0] for c in fr]                    # the lap in model space
        tz = [c[0][2] for c in fr]
        GM = 400.0                                     # grid covers the whole terrain (trackworld MARGIN 380) + 20
        ox, oz = min(tx) - GM, min(tz) - GM
        cx, cz = (max(tx) + GM - ox) / 16, (max(tz) + GM - oz) / 16
        head = struct.pack('>I4f', 16, ox, cx, oz, cz)
        # each 2x2 block of cells shares one list (the union of its cells'): drawing a few extra instances is
        # harmless (the renderer still culls each by view and draw distance) and it quarters the u16 index list,
        # which overflowed 65536 with ~650 props (2026-11-16)
        sets = {}
        for j in range(16):                              # cell order: z rows of x (checked: Suburbs' lists match
            for i in range(16):                          # instances near the cell this way round)
                # EVERY cell gets its list: the game looks the cell up from a point ahead of the camera, so
                # cells away from the road are used too (2026-11-16: empty infield cells made the whole level vanish
                # when facing the infield from the road)
                x0, z0 = ox + i * cx, oz + j * cz
                lst = set()
                for k, (wx, wz, r, dd) in enumerate(cen):
                    gap = math.hypot(max(x0 - wx, 0, wx - x0 - cx), max(z0 - wz, 0, wz - z0 - cz))
                    # (no distance limit any more: the lookup point runs ahead of the camera, so trees near the
                    # camera were missing from the looked-up cell and whole groups vanished as the kart drew near,
                    # 2026-11-16; the renderer still culls each instance by its draw distance and the view)
                    if gap < 1e9:
                        lst.add(k)
                sets[i, j] = lst
        cells, idx, done = [None] * 256, [], {}
        for j in range(16):
            for i in range(16):
                bk = (i // 2, j // 2)
                if bk not in done:
                    u = sorted(set().union(*(sets[i2, j2] for i2 in (2 * bk[0], 2 * bk[0] + 1)
                                             for j2 in (2 * bk[1], 2 * bk[1] + 1))))
                    done[bk] = (len(idx), len(u))
                    idx += u
                cells[j * 16 + i] = done[bk]
        assert len(idx) < 65536, len(idx)
        assert all(c[1] for c in cells), "an empty visibility cell"
        block = head + b''.join(struct.pack('>HH', s0, c0) for s0, c0 in cells) + struct.pack('>%dH' % len(idx), *idx)
    block += bytes((-len(block)) % 4)
    out = d[:vis] + block + d[vis + vsize:]
    struct.pack_into('>I', out, 0x4C, len(block))
    struct.pack_into('<I', out, 4, struct.unpack_from('<I', d, 4)[0] + len(block) - vsize)
    out = bytes(out)
    assert G.atomics(out)[0][0] - 16 == struct.unpack_from('<I', out, 4)[0]
    return out


def tex_dict(stock):
    import rwtex
    ch = rwtex.chunks_of(stock)
    for name, w, h, px in list(textures()) + list(EXTRA_TEXTURES):
        ch[name] = rwtex.encode_ci8(name, w, h, px)
    return rwtex.build_dict(list(ch.values()), device=struct.unpack_from('<H', stock, 26)[0])


KEEP = {'EntityLevel', 'EntityCheckPoint', 'EntityStartingGrid', 'EntityPodium', 'EntityCamera',
        'EntityFlyThroughController', 'EntityStandardPreloads', 'EntityAreaTrigger', 'EntityRespawnPlayer',
        'EntityFrame', 'EntityAiInterestPoint', 'EntityPickup'}
KEEP_ANIMS = {'AnimStartFlags_AnimStartFlags', 'WORLDANIMATION_WORLDANIMATION4'}


def entities(stock_text, fr, y0):
    """The slot's .ent with only what a race needs: level, gates (checkpoints + their area triggers), starting
    grid, podium (+ frames, cameras), intro fly-through (controller, camera, its world animation), start flags,
    preloads, AI interest points, item boxes within 20 units of the centre line. The respawn trigger
    (AREATRIGGER2) is moved to cover the catch plane. Connections between kept entities only."""
    import re
    import entfile
    e = entfile.Ent(stock_text)
    centre = [(p[0][0], p[0][2]) for p in fr]
    keep = set()
    parts = []
    for p in e.parts:
        if p[0] == 'raw':
            parts.append(p)
            continue
        cls, name, block = p[1], p[2], p[3]
        ok = cls in KEEP or name in KEEP_ANIMS
        if ok and cls == 'EntityPickup':
            m = re.search(r'Transform\s*\{\s*([^}]*)\}', block)
            v = [float(x) for x in m.group(1).split()]
            gx, gz = -v[12], v[14]                       # .ent X is mirrored
            ok = min(math.hypot(gx - x, gz - z) for x, z in centre) < 20.0
        if ok and name == 'AREATRIGGER_AREATRIGGER2':
            xs = [c[0] for c in centre]
            zs = [c[1] for c in centre]
            cx, cz = (min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2
            block = re.sub(r'Transform\s*\{[^}]*\}', 'Transform\n\t\t{\n\t\t\t1.000000 0.000000 0.000000 0.000000\n'
                           '\t\t\t0.000000 1.000000 0.000000 0.000000\n\t\t\t0.000000 0.000000 1.000000 0.000000\n'
                           '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (-cx, y0 + 2.0, cz), block)
            block = re.sub(r'm_v4Extent = .*', 'm_v4Extent = %.6f 6.000000 %.6f 0' % (
                (max(xs) - min(xs)) / 2 + 300, (max(zs) - min(zs)) / 2 + 300), block)
        if ok and cls == 'EntityLevel':
            for f, val in LEVEL_FIELDS.items():
                block = re.sub(r'(fp32 %s = )\S+' % f, lambda m: m.group(1) + '%.6f' % val, block)
        if ok:
            keep.add(name)
            parts.append(('ent', cls, name, block))
    e.parts = parts
    text = e.text()
    i = text.find('CONNECTIONS')
    head, conn = text[:i], text[i:]
    lines = []
    for ln in conn.splitlines(keepends=True):
        names = re.findall(r'\|_ENTITIES\|(\S+)', ln)
        if len(names) == 2 and not all(n in keep for n in names):
            continue
        lines.append(ln)
    return head + ''.join(lines), keep


# ---------------- Phase 2: entities and racing line for a new layout ----------------
GROUPS = {   # stock entity groups moved together (rigid yaw + translation), anchored on Suburbs' racing line
    'start': ['AREATRIGGER_AREATRIGGER', 'Checkpoint_Checkpoint1', 'STARTINGGRID_STARTINGGRID1',
              'AnimStartFlags_AnimStartFlags', 'FlyThroughController_FlyThroughController', 'CAMERA_CAMERA',
              'WORLDANIMATION_WORLDANIMATION4'],
    'cp2': ['AREATRIGGER_AREATRIGGER3', 'Checkpoint_Checkpoint2'],
    'cp3': ['AREATRIGGER_AREATRIGGER1', 'Checkpoint_Checkpoint'],
    'podium': ['podium_podium', 'Frame_Loser1', 'Frame_Loser2', 'Frame_Loser3', 'CAMERA_PODIUM', 'CAMERA_STATS_A',
               'CAMERA_STATS_B'],
}
STOCK_ANCHOR = {'start': GATES[0], 'cp2': GATES[1], 'cp3': GATES[2], 'podium': (226.7, -133.2)}
NEW_AT = {'start': 0.08, 'cp2': 0.08 + 1 / 3, 'cp3': 0.08 + 2 / 3}   # lap fraction of each gate (start 8 % into the straight: the grid behind it stays on the straight)
PODIUM_PAD = 26.0                                              # half size of the podium pad
ITEM_ROWS = (0.12, 0.30, 0.47, 0.62, 0.80, 0.92)               # lap fractions of the item box rows (3 across)


def _yaw_rows(d_from, d_to):
    """3x3 row matrix R (v' = v R) turning the xz direction d_from into d_to (yaw only)."""
    a = math.atan2(d_to[1], d_to[0]) - math.atan2(d_from[1], d_from[0])
    c, s = math.cos(a), math.sin(a)
    R = [[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]]
    v = (d_from[0] * R[0][0] + d_from[1] * R[2][0], d_from[0] * R[0][2] + d_from[1] * R[2][2])
    if math.hypot(v[0] - d_to[0], v[1] - d_to[1]) > 1e-3 * math.hypot(*d_to):
        R = [[c, 0.0, -s], [0.0, 1.0, 0.0], [s, 0.0, c]]
    return R


def _stock_frame(poly, g):
    """Position (x, y, z) and xz race direction of Suburbs' lap polyline nearest the xz point g."""
    k = min(range(len(poly)), key=lambda i: math.dist((poly[i][0], poly[i][2]), g))
    a, b = poly[k - 1], poly[(k + 1) % len(poly)]
    d = (b[0] - a[0], b[2] - a[2])
    n = math.hypot(*d)
    return poly[k], (d[0] / n, d[1] / n)


def _new_frame(fr, frac):
    k = int(round(frac * len(fr))) % len(fr)
    c, l, _ = fr[k]
    return c, (l[2], -l[0]), k                  # left (-tz, tx) -> tangent (tx, tz)


def _transform_block(block, R, src, dst):
    """Entity block with its own Transform moved: game-space rows R (yaw), stock anchor src -> new anchor dst
    (the .ent file stores X negated; nested transforms - grid positions - stay relative)."""
    import re
    m = re.search(r'Transform\s*\{\s*([^}]*)\}', block)
    v = [float(x) for x in m.group(1).split()]
    F = [-1.0, 1.0, 1.0]
    rows = [[v[4 * r + c] * F[c] * F[r] for c in range(3)] for r in range(3)]       # file -> game
    pos = [v[12] * F[0], v[13], v[14]]
    rows = [[sum(rows[r][k] * R[k][c] for k in range(3)) for c in range(3)] for r in range(3)]
    rel = [pos[0] - src[0], pos[1] - src[1], pos[2] - src[2]]
    pos = [sum(rel[k] * R[k][c] for k in range(3)) + dst[c] for c in range(3)]
    out = []
    for r in range(3):
        out.append(' '.join('%.6f' % (rows[r][c] * F[c] * F[r]) for c in range(3)) + ' %.6f' % v[4 * r + 3])
    out.append('%.6f %.6f %.6f %.6f' % (pos[0] * F[0], pos[1], pos[2], v[15]))
    new = 'Transform\n\t\t{\n' + ''.join('\t\t\t%s\n' % o for o in out) + '\t\t}'
    return block[:m.start()] + new + block[m.end():]


def _centre_grid(block, fr):
    """The starting grid moved sideways so its slots are centred on the road (Suburbs' grid is not centred on its
    racing line: moved rigidly, the slots sat 1-20 from the new centre line)."""
    import re
    m = re.search(r'Transform\s*\{\s*([^}]*)\}', block)
    v = [float(x) for x in m.group(1).split()]
    slots = []
    for g2 in re.finditer(r'm_pGridPos\d\s*\{\s*Transform\s*\{\s*([^}]*)\}', block):
        g = [float(x) for x in g2.group(1).split()]
        slots.append((-(g[12] * v[0] + g[13] * v[4] + g[14] * v[8] + v[12]), g[12] * v[2] + g[13] * v[6] + g[14] * v[10] + v[14]))
    lat = []
    for x, z in slots:
        k = min(range(len(fr)), key=lambda i: math.hypot(fr[i][0][0] - x, fr[i][0][2] - z))
        c, l = fr[k][0], fr[k][1]
        lat.append(((x - c[0]) * l[0] + (z - c[2]) * l[2], l))
    off = sum(a for a, _ in lat) / len(lat)
    l = lat[0][1]
    gx, gz = -v[12] - off * l[0], v[14] - off * l[2]          # game space
    nums = m.group(1).split()
    nums[12], nums[14] = '%.6f' % -gx, '%.6f' % gz
    rows = [' '.join(nums[4 * r:4 * r + 4]) for r in range(4)]
    new = 'Transform\n\t\t{\n' + ''.join('\t\t\t%s\n' % r for r in rows) + '\t\t}'
    return block[:m.start()] + new + block[m.end():]


def podium_spot(fr):
    """A flat spot inside the loop beside the start straight: 15% of the way from the start towards the loop's
    centre, at least 70 from the road. Returns (x, y, z), heading."""
    cx = sum(p[0][0] for p in fr) / len(fr)
    cz = sum(p[0][2] for p in fr) / len(fr)
    c, t, k = _new_frame(fr, 0.06)
    for f in (0.15, 0.2, 0.25, 0.3, 0.4):
        x, z = c[0] + (cx - c[0]) * f, c[2] + (cz - c[2]) * f
        if min(math.hypot(x - p[0][0], z - p[0][2]) for p in fr) > 70:
            break
    return (x, c[1], z), t


def entities_layout(stock_text, fr, y0, props=()):
    """The slot's .ent for the new layout: the race entities moved group by group to the new road (GROUPS), item
    boxes in rows across the road, the respawn trigger over the catch plane; everything else dropped."""
    import re
    import entfile
    pk = pak.Pak(MOD)
    poly = lap_polyline(pathfile.Path(pk.get('common/levels/%s/%s.path' % (LID, LID))))
    e = entfile.Ent(stock_text)
    member = {n: g for g, ns in GROUPS.items() for n in ns}
    moves = {}
    for g in GROUPS:
        sp, sd = _stock_frame(poly, STOCK_ANCHOR[g]) if g != 'podium' else ((226.7, 1.5, -133.2), (1.0, 0.0))
        if g == 'podium':
            dp, dd = podium_spot(fr)
            dp = (dp[0], dp[1] + 0.2, dp[2])
        else:
            dp, dd, _ = _new_frame(fr, NEW_AT[g])
        moves[g] = (_yaw_rows(sd, dd), sp, dp)
    keep, parts, pickup_tmpl, prop_tmpl = set(), [], None, {}
    for p in e.parts:
        if p[0] == 'raw':
            parts.append(p)
            continue
        cls, name, block = p[1], p[2], p[3]
        if cls == 'EntityPickup' and pickup_tmpl is None and 'm_uCategory = Item' in block:
            pickup_tmpl = block
        if cls == 'EntitySimpleDestructible':
            m = re.search(r'm_szGraphicsModelName = "([^"]+)"', block)
            if m and m.group(1) not in prop_tmpl:
                prop_tmpl[m.group(1)] = block
        ok = cls in ('EntityLevel', 'EntityStandardPreloads') or name in member or name in (
            'AREATRIGGER_AREATRIGGER2', 'RespawnPlayer_RespawnPlayer')
        if not ok:
            continue
        if name in member:
            R, sp, dp = moves[member[name]]
            block = _transform_block(block, R, sp, dp)
            if cls == 'EntityStartingGrid':
                block = _centre_grid(block, fr)
        if name == 'AREATRIGGER_AREATRIGGER2':
            xs = [c[0][0] for c in fr]
            zs = [c[0][2] for c in fr]
            cx, cz = (min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2
            block = re.sub(r'Transform\s*\{[^}]*\}', 'Transform\n\t\t{\n\t\t\t1.000000 0.000000 0.000000 0.000000\n'
                           '\t\t\t0.000000 1.000000 0.000000 0.000000\n\t\t\t0.000000 0.000000 1.000000 0.000000\n'
                           '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (-cx, y0 + 2.0, cz), block)
            block = re.sub(r'm_v4Extent = .*', 'm_v4Extent = %.6f 6.000000 %.6f 0' % (
                (max(xs) - min(xs)) / 2 + 300, (max(zs) - min(zs)) / 2 + 300), block)
        if cls == 'EntityLevel':
            for f, val in LEVEL_FIELDS.items():
                block = re.sub(r'(fp32 %s = )\S+' % f, lambda m: m.group(1) + '%.6f' % val, block)
        keep.add(name)
        parts.append(('ent', cls, name, block))
    # item boxes: rows of three across the road (inserted inside PLACEMENTS, before its closing brace)
    new_items = []
    n = 0
    for frac in ITEM_ROWS:
        c, d, k = _new_frame(fr, frac)
        l = fr[k][1]
        for off in (-10.0, 0.0, 10.0):
            x, y, z = c[0] + l[0] * off, c[1] + 3.0, c[2] + l[2] * off
            if HEIGHT_AT and HEIGHT_AT(x, z) is not None:
                y = HEIGHT_AT(x, z) + 3.0
            blk = re.sub(r'^\t\w+ \|_ENTITIES\|\S+', '\tEntityPickup |_ENTITIES|PickupItem_TT%d' % n, pickup_tmpl)
            blk = re.sub(r'Transform\s*\{[^}]*\}', 'Transform\n\t\t{\n\t\t\t1.000000 0.000000 0.000000 0.000000\n'
                         '\t\t\t0.000000 1.000000 0.000000 0.000000\n\t\t\t0.000000 0.000000 1.000000 0.000000\n'
                         '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (-x, y, z), blk)
            new_items.append(blk)
            keep.add('PickupItem_TT%d' % n)
            n += 1
    # breakable objects (devtools/trackdeco.py prop_spots): stock blocks, renamed and moved; the stock scale is
    # kept (the upper 3x3's row lengths), the yaw faces the road. .ent X is negated (game X = -file X), so the
    # position is written with -x and the yaw mirrored.
    import trackdeco as D
    for k, (kind, x, y, z, yaw) in enumerate(props):
        blk = prop_tmpl[D.PROPS[kind][0]]
        rows = re.search(r'Transform\s*\{([^}]*)\}', blk).group(1).split()
        sc = math.sqrt(float(rows[0]) ** 2 + float(rows[2]) ** 2)
        sy = float(rows[5])
        cy, sn = math.cos(-yaw), math.sin(-yaw)
        blk = re.sub(r'^\t\w+ \|_ENTITIES\|\S+', '\tEntitySimpleDestructible |_ENTITIES|DestProp_TT%d' % k, blk)
        blk = re.sub(r'Transform\s*\{[^}]*\}', 'Transform\n\t\t{\n\t\t\t%.6f 0.000000 %.6f 0.000000\n'
                     '\t\t\t0.000000 %.6f 0.000000 0.000000\n\t\t\t%.6f 0.000000 %.6f 0.000000\n'
                     '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (sc * cy, -sc * sn, sy, sc * sn, sc * cy, -x, y, z),
                     blk, count=1)
        new_items.append(blk)
        keep.add('DestProp_TT%d' % k)
    e.parts = parts
    text = e.text()
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join('\n' + b + '\n' for b in new_items) + text[close:]
    i = text.find('CONNECTIONS')
    head_t, conn = text[:i], text[i:]
    lines = []
    for ln in conn.splitlines(keepends=True):
        names = re.findall(r'\|_ENTITIES\|(\S+)', ln)
        if len(names) == 2 and not all(nm in keep for nm in names):
            continue
        lines.append(ln)
    return head_t + ''.join(lines), keep, moves


def path_layout(fr, every=8):
    """A racing line (.path) for the closed centre line: a section every `every` samples, each with one link to
    the next section; the link's chain = its start node (at the section) and a middle node. Node: s16 position,
    next node (-1 = last), unit direction to the next point x 4096, distance to the next point (bit 15 clear =
    respawn allowed). Link: (route length, start node << 8 | target, unit direction to the target x 4096, straight
    distance) - field meanings from Suburbs' file (devtools/pathfile.py)."""
    pa = pathfile.Path()
    n = len(fr)
    secs = list(range(0, n - every // 2, every))
    P = lambda k: tuple(int(round(v)) for v in (fr[k % n][0][0], fr[k % n][0][1] + 0.1, fr[k % n][0][2]))

    def unit(a, b):
        d = [b[i] - a[i] for i in range(3)]
        ln = math.sqrt(sum(x * x for x in d)) or 1.0
        return [int(round(4095 * x / ln)) for x in d], ln
    for si, k in enumerate(secs):
        a, mid = P(k), P(k + every // 2)
        tgt = P(secs[(si + 1) % len(secs)])
        na = len(pa.nodes)
        d1, l1 = unit(a, mid)
        d2, l2 = unit(mid, tgt)
        pa.nodes.append(a + (na + 1,) + tuple(d1) + (min(0x7FFF, int(round(l1))),))
        pa.nodes.append(mid + (-1,) + tuple(d2) + (min(0x7FFF, int(round(l2))),))
        dl, ld = unit(a, tgt)
        link = (int(round(l1 + l2)), (na << 8) | ((si + 1) % len(secs)), dl[0], dl[1], dl[2], int(round(ld)))
        pa.sections.append((a, [link], b''))
    assert len(pa.nodes) < 256 and len(pa.sections) < 256, (len(pa.nodes), len(pa.sections))
    return pa.write()


def build():
    pk = pak.Pak(MOD)
    pts, hs = main([])
    fr = frames(pts, hs)
    extra = pad_quads(fr) if ROUTE == 'layout' else []
    houses, props, world = [], [], None
    drive = ((), ())
    if ROUTE == 'layout' and (DECO or (GROUND if GROUND is not None else DECO) or HOUSES):
        import trackdeco as D
        avoid = [podium_spot(fr)[0], _new_frame(fr, 0.06)[0]]
        houses = list(HOUSES) if HOUSES is not None else D.houses(fr, ROAD, VERGE, VERGE_RISE, avoid) if DECO else []
        props = D.prop_spots(fr, ROAD, VERGE, VERGE_RISE, avoid=avoid) if DECO else []
        import trackworld as Wd
        tiles, tr, under = Wd.terrain(fr, VERGE, VERGE_RISE)
        drive = GROUND_DRIVE(tiles, tr) if GROUND_DRIVE else ((), ())
        Wd.FRINGE_TILES = Wd.FRINGE(tiles, tr) if getattr(Wd, 'FRINGE', None) else None   # (soft texture edges)
        fps = []
        for faces, walls in houses:
            xs = [pp[0] for q in walls for pp in q]
            zs = [pp[2] for q in walls for pp in q]
            fps.append(((min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2,
                        math.hypot(max(xs) - min(xs), max(zs) - min(zs)) / 2 + 4))
        fps.append((podium_spot(fr)[0][0], podium_spot(fr)[0][2], 30.0))
        plants = PLANTS(tr, fps) if PLANTS is not None else Wd.scatter(fr, tr, VERGE, VERGE_RISE, fps) if DECO else []
        if getattr(Wd, 'CELLS', None) is not None:      # (ground placed by hand: the automatic ones only on it)
            if PLANTS is None:
                plants = [p for p in plants if Wd.placed(p[1], p[3])]
            if HOUSES is None:
                houses = [hs_ for hs_ in houses if Wd.placed(sum(p[0] for q in hs_[1] for p in q) / max(1, sum(len(q) for q in hs_[1])),
                                                            sum(p[2] for q in hs_[1] for p in q) / max(1, sum(len(q) for q in hs_[1])))]
        if GROUND is False:
            tiles, under = [], ()
            Wd.FRINGE_TILES = None
        world = (tiles, plants, under)
    w, y0 = collision(fr, hs, extra, houses, drive)
    trm, nseg = level_model(pk.get('gcn/levels/%s/%s.trm' % (LID, LID)), fr, extra, houses, world)
    tex = tex_dict(pk.get('gcn/textures/%s/%s.tex' % (LID, LID)))
    stock_ent = pk.get('common/levels/%s/%s.ent' % (LID, LID)).decode('latin1')
    path = None
    if ROUTE == 'layout':
        ent, keep, moves = entities_layout(stock_ent, fr, y0, props)
        path = path_layout(fr)
    else:
        ent, keep = entities(stock_ent, fr, y0)
    print('collision: %d verts, %d polys, %d cells; level model %d bytes, %d segments; textures %d bytes; '
          'entities kept %d; houses %d, props %d' % (len(w.verts), len(w.polys), len(w.cells), len(trm), nseg,
                                                    len(tex), len(keep), len(houses), len(props)))
    out = dict(wcol=w.write(), trm=trm, tex=tex, ent=ent.encode('latin1'), w=w)
    if path:
        out['path'] = path
    return out


def pad_quads(fr):
    """The podium pad (a flat stone square) as one floor quad (x, y, z points)."""
    (x, y, z), d = podium_spot(fr)
    h = PODIUM_PAD
    return [((x - h, y, z - h), (x + h, y, z - h), (x + h, y, z + h), (x - h, y, z + h))]


FILES = {'wcol': 'common/levels/%s/%s.wcol', 'trm': 'gcn/levels/%s/%s.trm', 'tex': 'gcn/textures/%s/%s.tex',
         'ent': 'common/levels/%s/%s.ent', 'path': 'common/levels/%s/%s.path'}
BACKUP = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'blender', 'backup')


# Phase 2 layout (2026-11-15): control points (game x, height, game z), driven in this order, closed Catmull-Rom.
# Designed offline: long start / finish straight (west), sweeper, a climb to a 46-high crest, a hairpin, an
# S-section and a fast final curve; scaled to Suburbs' lap length and relaxed until every bend has a centre-line
# radius >= 46 (the verges reach 30 out); no two parts of the road closer than 131. Inside the level's visibility
# grid (game x -880..493, z -470..863).
LAYOUT = [(146.0, 4, 434.0), (-64.0, 4, 446.0), (-274.0, 4, 440.0), (-448.0, 6, 410.0), (-520.0, 14, 308.0), (-480.4, 30, 201.8), (-408.2, 46, 114.9), (-432.3, 34, 16.3), (-492.5, 16, -71.2), (-465.9, 8, -153.4), (-394.6, 6, -172.1), (-326.4, 8, -142.9), (-244.0, 12, -106.0), (-154.0, 10, -148.0), (-64.0, 6, -178.0), (44.0, 6, -130.0), (72.3, 10, -22.9), (22.4, 16, 73.9), (68.0, 14, 170.0), (176.0, 8, 230.0), (200.0, 6, 338.0)]
ROUTE = 'layout'                                     # 'layout' (Phase 2) or 'suburbs' (Phase 1: Suburbs' line)


def catmull(P, n=24):
    out = []
    for i in range(len(P)):
        p0, p1, p2, p3 = P[i - 1], P[i], P[(i + 1) % len(P)], P[(i + 2) % len(P)]
        for k in range(n):
            t = k / n
            t2, t3 = t * t, t * t * t
            out.append(tuple(0.5 * (2 * p1[j] + (-p0[j] + p2[j]) * t + (2 * p0[j] - 5 * p1[j] + 4 * p2[j] - p3[j]) * t2 +
                                    (-p0[j] + 3 * p1[j] - 3 * p2[j] + p3[j]) * t3) for j in range(3)))
    return out


def main(a):
    if ROUTE == 'layout':
        pts, total = resample(catmull(LAYOUT), 6.0)
        hs = [p[1] for p in pts]
        print('layout: %d samples, lap %.0f, height %.1f .. %.1f' % (len(pts), total, min(hs), max(hs)))
        return pts, hs
    pk = pak.Pak(MOD)
    pa = pathfile.Path(pk.get('common/levels/%s/%s.path' % (LID, LID)))
    w = wcol.Wcol(pk.get('common/levels/%s/%s.wcol' % (LID, LID)))
    poly = lap_polyline(pa)
    pts, total = resample(poly, 6.0)
    # road height = the racing line's own height (median 0.1 above the stock ground), lightly smoothed. The first
    # build used the highest stock polygon under each point (ground_heights): it picked bridges / roofs (+27) and
    # holes (-16), making walls and gaps in the road, and the karts ended up on the catch plane (2026-11-15).
    ys = [p[1] - 0.1 for p in pts]
    for _ in range(3):
        ys = [(ys[i - 1] + 2 * ys[i] + ys[(i + 1) % len(ys)]) / 4 for i in range(len(ys))]
    hs = ys
    print('lap polyline %d points, resampled %d, length %.0f; height %.1f .. %.1f' % (
        len(poly), len(pts), total, min(hs), max(hs)))
    return pts, hs


def cli(a):
    if a[0] == 'preview':
        import trmclips as T
        import trm2gltf as X
        out = a[1]
        os.makedirs(out, exist_ok=True)
        b = build()
        # export a copy with identity frames: the game draws the circuit through instances on frame 0 (identity),
        # while export_static still places atomics by the (unreliable) frame lookup
        d = bytearray(b['trm'])
        m = T.Trm(b['trm'])
        nb = m.counts[5]
        o = 0x98 + 8 * m.counts[3] + 2 * nb
        for k in range(nb):
            struct.pack_into('>16f', d, o + 64 * k, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        g, missing = X.export_static(T.Trm(bytes(d)), os.path.join(out, 'testtrack.gltf'), b['tex'])
        with open(os.path.join(out, 'testtrack_col.obj'), 'w') as f:
            for v in b['w'].verts:
                f.write('v %f %f %f\n' % v)
            for m, ids in b['w'].polys:
                f.write('f ' + ' '.join(str(i + 1) for i in ids) + '\n')
        print('preview: %d meshes exported, textures missing %s' % (len(g['meshes']), missing))
    elif a[0] == 'install':
        b = build()
        pk = pak.Pak(TEST)
        os.makedirs(BACKUP, exist_ok=True)
        for k, p in FILES.items():
            p = p % (LID, LID)
            f = os.path.join(BACKUP, p.replace('/', '_'))
            if not os.path.exists(f):
                open(f, 'wb').write(pak.Pak(MOD).get(p))
        for k, p in FILES.items():
            p = p % (LID, LID)
            data = b.get(k) or open(os.path.join(BACKUP, p.replace('/', '_')), 'rb').read()   # stock path if none
            if pk.get(p) != data:
                pk.put(p, data)
                pk = pak.Pak(TEST)
            assert pk.get(p) == data, p
        print('installed into the test copy:', ', '.join(p % (LID, LID) for p in FILES.values()))
    elif a[0] == 'restore':
        pk = pak.Pak(TEST)
        for p in FILES.values():
            p = p % (LID, LID)
            d = open(os.path.join(BACKUP, p.replace('/', '_')), 'rb').read()
            if pk.get(p) != d:
                pk.put(p, d)
                pk = pak.Pak(TEST)
        print('restored the shipped Suburbs files in the test copy')


if __name__ == '__main__':
    cli(sys.argv[1:])
