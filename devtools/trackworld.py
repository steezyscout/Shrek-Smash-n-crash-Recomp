"""The world around the custom track (docs/CUSTOM_TRACK_PLAN.md, decoration): ground terrain under and around the
lap, and Suburbs' own trees / shrubs / flowers scattered over it (stock level atomics 0..24 reused through new
instances and frames, see testtrack.level_header).

Terrain: a height field on a CELL grid over the lap's bounds plus MARGIN. Under the road and verges (centre-line
distance <= VERGE) it sits UNDER_ROAD below the road (hidden); outside the walls it starts at the verge top and
blends over BLEND units into the natural ground: low rolling noise near the lap, rising into a ring of hills from
HILLS_FROM out. Heights near the lap come from a distance-weighted average of nearby centre-line heights, so two parts
of the lap at different heights meet in a slope, not a step. Quads entirely under the road ribbon are skipped.
Game space (the level model mirrors X when storing).
"""
import math
import random

CELL = 20.0
MARGIN = 380.0
UNDER_ROAD = 2.5
BLEND = 140.0
HILLS_FROM = 230.0
TILE = 14                    # cells per terrain atomic side (at CELL 20; other cell sizes: tiles TILE * 20 units wide)
GRASS = 'sub_grass1'
GRASS_UV = 12.0              # grass texture repeat (units)
NEAR = 70.0                  # terrain within this of the walls gets sharp (refined) shadows; farther, per vertex

# stock Suburbs level atomics (local space, origin at the base) reused as props:
# (atomic, canopy radius, height, kind, draw distance)
TREES = [(0, 22.0, 82.0, 'pine', 600.0), (3, 16.0, 38.0, 'oak', 550.0), (4, 27.0, 79.0, 'oak', 600.0),
         (2, 9.0, 33.0, 'palm', 550.0), (5, 9.0, 48.0, 'palm', 550.0)]
SHRUBS = [(1, 4.0, 29.0, 'shrub', 400.0), (16, 4.0, 7.0, 'shrub', 350.0), (20, 4.0, 7.0, 'shrub', 350.0),
          (7, 4.0, 11.0, 'hedge', 350.0), (11, 3.0, 8.0, 'hedge', 350.0)]
SMALL = [(12, 11.0, 4.0, 'grass', 200.0), (13, 6.0, 3.0, 'grass', 200.0), (18, 4.0, 1.0, 'flower', 180.0)]
# (draw distances keep the visibility grid's index list under 65536 u16 starts: with ~1000 for trees it was 99725)
EXTRAS = [(14, 3.0, 3.0, 'bench', 300.0), (17, 2.0, 2.0, 'lamp', 300.0), (22, 6.0, 6.0, 'cart', 400.0),
          (23, 11.0, 16.0, 'statue', 500.0)]
KEEP_ATOMICS = range(0, 25)  # stock atomics kept as they are (props); generated geometry goes from 25 on
DRAW = {a: dd for a, _, _, _, dd in TREES + SHRUBS + SMALL + EXTRAS}


def _smooth(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


def _hash(ix, iz, seed):
    h = math.sin(ix * 127.1 + iz * 311.7 + seed * 74.7) * 43758.5453
    return h - math.floor(h)


def _vnoise(x, z, scale, seed):
    gx, gz = x / scale, z / scale
    ix, iz = math.floor(gx), math.floor(gz)
    fx, fz = _smooth(gx - ix), _smooth(gz - iz)
    a, b = _hash(ix, iz, seed), _hash(ix + 1, iz, seed)
    c, d = _hash(ix, iz + 1, seed), _hash(ix + 1, iz + 1, seed)
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fz


def fbm(x, z, seed=1):
    return (_vnoise(x, z, 220, seed) * 0.55 + _vnoise(x, z, 90, seed + 1) * 0.3 + _vnoise(x, z, 37, seed + 2) * 0.15)


class Track:
    """Nearest centre-line distance / height lookups (a 40-unit grid of section indices)."""

    def __init__(self, fr):
        self.fr = fr
        self.grid = {}
        self.last = 0
        self.pad = None                                 # optional per-section distance offset (a wider road: +)
        self._sd, self._sd_for = None, None             # (SIDE per section, worked out when SIDE is set)
        self.last_raised = False                        # the nearest section is a raised part (SIDE)
        for i, (c, _, _) in enumerate(fr):
            self.grid.setdefault((int(c[0] // 40), int(c[2] // 40)), []).append(i)
        xs = [c[0][0] for c in fr]
        zs = [c[0][2] for c in fr]
        self.bounds = (min(xs), max(xs), min(zs), max(zs))

    def _sides(self):
        if SIDE is None:
            return None
        if self._sd_for is not SIDE:
            self._sd, self._sd_for = [SIDE.get(tuple(f[0])) for f in self.fr], SIDE
        return self._sd

    def _dist(self, i, c, x, z, sd):
        dd = math.hypot(c[0] - x, c[2] - z)
        s = sd[i] if sd else None
        if s:                                           # (SIDE: the verge on the spot's side)
            return max(0.0, dd - (s[2] if (x - c[0]) * s[0] + (z - c[2]) * s[1] >= 0 else s[3]))
        if self.pad:
            dd = max(0.0, dd - self.pad[i])
        return dd

    def near(self, x, z, reach=240.0):
        """(nearest distance, its height, weighted height of sections within reach). With SIDE: the distance past
        each section's verge on the spot's side, and the weighted height without raised parts (when any other)."""
        sd = self._sides()
        best, bh = 1e9, 0.0
        sw = sh = lw = lh = 0.0
        r = int(reach // 40) + 1
        cx, cz = int(x // 40), int(z // 40)
        grid, fr, pad, hyp = self.grid, self.fr, self.pad, math.hypot
        for gx in range(cx - r, cx + r + 1):
            for gz in range(cz - r, cz + r + 1):
                for i in grid.get((gx, gz), ()):
                    c = fr[i][0]
                    s = sd[i] if sd else None           # (self._dist inline: the same sums, faster)
                    dd = hyp(c[0] - x, c[2] - z)
                    if s:
                        dd = max(0.0, dd - (s[2] if (x - c[0]) * s[0] + (z - c[2]) * s[1] >= 0 else s[3]))
                    elif pad:
                        dd = max(0.0, dd - pad[i])
                    if dd < best:
                        best, bh = dd, c[1]
                        self.last = i
                    if dd < reach:
                        w = 1.0 / (dd * dd + 400.0) ** 2
                        sw += w
                        sh += w * c[1]
                        if sd is not None and not (sd[i] and sd[i][4]):
                            lw += w
                            lh += w * c[1]
        if best > 1e8:                                  # far from everything: search all
            for i, (c, _, _) in enumerate(self.fr):
                dd = self._dist(i, c, x, z, sd)
                if dd < best:
                    best, bh = dd, c[1]
                    self.last = i
        self.last_raised = bool(sd and sd[self.last] and sd[self.last][4])
        if sd is not None and lw:
            return best, bh, lh / lw
        return best, bh, (sh / sw if sw else bh)


COARSE = None  # (SnC Track Editor, ground groups; ground_edits "coarse" [[i, j, k]]) {placed cell: k (2 or 4)}: the cell is in
               # an area with a grid k times the ground's (2026-12-09, user: "group different parts of ground so some can
               # use the setting of 5 and some the setting of 20"). Blocks are aligned: cells (i // k * k .. + k - 1, the same
               # for j). Heights there follow the block's corners only (coarse_heights), and a whole block that is alike
               # (MERGE_OK) is one quad. The editor's ground.h Ground.apply / main.cpp ground_geometry do the same.
MERGE_OK = None      # f(the block's cell quads, the quads of the placed cells round it) -> True when they may be one quad
COARSE_DEP = None    # what terrain made of COARSE for this build: {vertex: its height from its block's corners}
COARSE_MERGED = None  # {a merged block's first cell: k}
CELLS = None   # (SnC Track Editor) the ground placed by hand: a set of cells (i, j) (each from (i, j) * CELL, CELL wide);
               # None = the automatic ground all round the track (MARGIN)
HILLS = True   # hills beyond HILLS_FROM (the automatic ground; placed ground stays low: the user shapes it)
SIDE = None    # (SnC Track Editor, "ground_road_level") {a road's cross-section centre: (its left x, left z, its verge
#                on the left minus the race route's, on the right, raised over another road)}: the ground is under a
#                road only within the verge on its side (narrowed in tight bends: no gap inside a hairpin), and its
#                weighted height leaves raised parts out (no ground lifted beside a bridge); trackbuild.ground_sides
SIDED = False  # (SnC Track Editor, "ground_sided", else as "ground_road_level") SIDE is worked out (trackbuild.ground_sides)
BORDER_SMOOTH = False   # (SnC Track Editor, "ground_border": "smooth"; UX 13, user 2026-12-08: "change the borders of ground to make
#                     the edges look smoother"): a placed cell at an outside corner of the placed ground (its two sides and the
#                     cell across the corner empty, one such corner only, away from the roads) is cut along its diagonal - the
#                     staircase edge becomes 45-degree lines. Its quad keeps 4 points: the cut corner on the diagonal's middle
#                     (BORDER_CUT: {(i, j): the grid corner cut}; trackbuild drops that point from the floor, the edge follows the cut)
BORDER_CUT = {}
BORDER_MARK = {}   # (SnC Track Editor, the Ground tool's Cut corners brush; "corners") {(i, j): True cut / False square}: by
                   # hand, the cells not in it follow BORDER_SMOOTH (== the editor's ground.h cut_wanted)


def _cut_wanted(c):
    return BORDER_MARK.get(c, BORDER_SMOOTH)
ROAD_LEVEL = False  # (SnC Track Editor, "ground_road_level") placed ground made level with the nearest roads (their
#                     distance-weighted height), not blending into the natural ground's height away from them; not by
#                     a race route that follows the ground (its sections lie "1e6" away)


def placed(x, z):
    """Is there ground at (x, z): always with the automatic ground, else in a placed cell."""
    return CELLS is None or (math.floor(x / CELL), math.floor(z / CELL)) in CELLS


def natural(x, z, d):
    n = fbm(x, z)
    y = 2.0 + 10.0 * (n - 0.5)
    if HILLS and d > HILLS_FROM:
        y += min(120.0, (d - HILLS_FROM) * 0.42) * (0.55 + 0.9 * fbm(x * 0.7, z * 0.7, 7))
    return y


EXTRA_FRAMES = ()   # (SnC Track Editor) other roads' cross-sections, appended to the lap's for the ground
PAD = None          # (SnC Track Editor) per cross-section (lap's, then EXTRA_FRAMES'): its verge minus the lap's verge
OPEN = None   # (SnC Track Editor) f(section index) -> True beside an open road (no walls): the ground meets the verge
              # at its height (no rise) and stays only UNDER_OPEN under it (off-road tracks: the ground is driven on)
OVERPASS_CLEAR = 4.0  # (SnC Track Editor) ground this far under a raised part's bottom is beneath a bridge, not under the
#                       road: its edits act on it (height)
UNDER_OPEN = 0.6
EDGE_BAND = 1.0   # under a road, less than this inside its verge's edge: the edits apply (the seam seen; == ground.h)
JOIN = None   # (SnC Track Editor, "Join to the road's edge") (cells, f(x, z), free(x, z)): placed cells joined to the roads and
              # trackbuild.join_snap (a corner: 0 on no road, (x, y, z) moved onto a road's edge, 2 on a road, left)
FREE = None   # (SnC Track Editor, the Ground tool's Stitch mode, Unstitch) placed cells {(i, j)} whose corners are never
              # held under a road: height(free=True), as JOIN's corners on no road (== the editor's ground.h jfree)
PAST_END = None   # (SnC Track Editor) f(x, z) -> True: a corner of placed ground behind an open road's end, on no road's
                  # surface (trackbuild.past_end): height(free=True), as JOIN's corners on no road (== ground.h jfree)
JOIN_MOVE = None   # what terrain made of JOIN for this build: {(i, j) corner: (dx, dy, dz)} (join_move applies it)
EDIT = None   # (SnC Track Editor, the Ground tool) f(x, z, y) -> the ground's height there after the user's raise / lower /
              # flatten; only beyond the verges (under a road the ground stays under it)
SHAPES = None  # (SnC Track Editor, the Ground tool's terrain shapes: hills, plateaus, valleys ...) f(x, z) -> the
               # height they add to the ground there, before the edits; beyond the verges only, like EDIT
TEX_UV = {}   # (SnC Track Editor, "ground_tex_size"; UX 13) {texture name: (width, length)}: its uvs divided by these


TEX_MOVE = {}  # (SnC Track Editor, "ground_tex_move") {texture name: (u, v, degrees)}: its uvs then turned and moved


def mv_of(m):
    """A texture's move ("tex_move" & co: [u, v, degrees]) as a tuple, or None (none / all 0 / not numbers)."""
    try:
        m = tuple(float(x) for x in m)[:3]
    except (TypeError, ValueError):
        return None
    return m if len(m) == 3 and any(m) and all(math.isfinite(x) for x in m) else None


def uv_move(uv, m):
    """One uv (after its size) turned m[2] degrees about 0, then moved (m[0], m[1]) - the editor's uv_move (texture
    Move / Turn, user 2026-12-09)."""
    if not m:
        return uv
    r = math.radians(m[2])
    c, s = math.cos(r), math.sin(r)
    return (c * uv[0] - s * uv[1] + m[0], s * uv[0] + c * uv[1] + m[1])


def tex_uv(name, uv):
    """A ground quad's uvs for its texture (TEX_UV, then TEX_MOVE)."""
    s = TEX_UV.get(name)
    if s:
        uv = tuple((t[0] / s[0], t[1] / s[1]) for t in uv)
    m = TEX_MOVE.get(name)
    return tuple(uv_move(t, m) for t in uv) if m else uv


PAINT = None  # (SnC Track Editor, the Ground tool) f(terrain quad) -> its texture name, or None = GRASS
FRINGE = None  # (SnC Track Editor, soft texture edges) f(terrain tiles, Track) -> per tile [(texture, 4 points, 4 uvs,
               # 4 alphas 0 .. 1, near)]: see-through quads over the ground, where a texture fades into the cells
               # beside it
FRINGE_TILES = None   # what FRINGE gave for this build (testtrack.build sets it, level_model draws it)
FRINGE_LIFT = 0.03    # they lie this far over the ground (a 6th item, (r, g, b): their colours multiplied by it - a tint,
                      # or the colour-only paint's colour, texture "zz_colour", 0.03 higher still)
TINT = None   # (SnC Track Editor, "paint_tint") f(terrain quad) -> (r, g, b) multiplied into its colours, or None
PATHS = None   # (SnC Track Editor, the Ground tool's Paths) [(texture name, ribbon triangles [((x, z, u, v, alpha) * 3)])]:
               # painted paths, laid on the ground as drawn (testtrack.level_model, _path_faces), PATH_LIFT over it
PATH_LIFT = 0.06      # (over the soft edges too)
SMOOTH = False        # (SnC Track Editor, "ground_smooth") the ground lit smoothly: each corner by the mean slope of the
#                       ground round it (smooth_normals), not each square by its own slope
CUT = None    # optional f(tr, x, z, nearest section, height) -> (a lower height, shows) or None (SnC Track Editor: the
              # ground dips under a raised part of the road, so a road passing beneath is not buried, shows = True;
              # and stays under steep roads, shows = False: still under the road); None = no change


BANK = None   # (SnC Track Editor) f(section index, x, z) -> a banked road's height there over its centre line (the
              # tilt, out to the verge's edge): the ground follows the tilt under the road and beside it; None = flat


def height(tr, x, z, verge, rise, free=False):
    """free: a joined cell's corner on no road's surface (JOIN[2]): ground just past the verge, whatever the sections
    round it say, and no cut from them (== the editor's ground.h ground_off_roads)."""
    d, h, hw = tr.near(x, z)
    if free:
        d = max(d, verge + 1.0)
    op = bool(OPEN and OPEN(tr.last))
    if op:
        rise = 0.0
    if BANK:
        bo = BANK(tr.last, x, z)
        h, hw = h + bo, hw + bo
    if d <= verge + 0.5:
        y = h - (UNDER_OPEN if op else UNDER_ROAD)
        if CUT and not free and tr.last_raised:           # (well under a raised part: ground beneath a bridge, its
            c = CUT(tr, x, z, tr.last, y)                 #  edits and shapes on the cut's height, up to the road's
            if c is not None and c[1] and c[0] < y - OVERPASS_CLEAR:   # bottom; 2026-12-09, == the editor's ground.h)
                g = c[0] + (SHAPES(x, z) if SHAPES else 0.0)
                if EDIT:
                    g = EDIT(x, z, g)
                return min(g, y), max(d, verge + 1.0)
        if EDIT and d > verge - EDGE_BAND:
            y = EDIT(x, z, y)
    else:
        t = _smooth((d - verge) / BLEND)
        base = max(hw, h) + rise if d < verge + 10 and not (SIDE and tr.last_raised) else hw + rise
        y = base if ROAD_LEVEL and d < 1e5 else base + (natural(x, z, d) - base) * t
        if SHAPES:
            y += SHAPES(x, z)
        if EDIT:
            y = EDIT(x, z, y)
    if CUT:
        band = verge - EDGE_BAND < d <= verge + 0.5       # (the seam: no cut from the road either, == ground.h)
        c = CUT(tr, x, z, tr.last, y, True if free else 'band' if band else False)
        if c is not None and c[0] < y - 0.01:
            return c[0], (max(d, verge + 1.0) if c[1] else d)    # (shows: not under the road, drawn)
    return y, d


def coarse_heights(H, ok):
    """The ground groups' heights (COARSE): a placed cell's corner that is not on its group's grid takes the height
    between the corners of its block (bilinear; on the block's side: straight between the two corners there, so the
    blocks and finer cells beside them meet without a gap). The largest grid first; its corners can be such corners
    of a larger block's side. Only where the vertex and the block's 4 corners are ok (off the roads, not joined,
    not unstitched). H: {vertex: height} (every placed cell's corners). Returns {vertex: height}."""
    out, done = {}, set()
    for k in sorted({v for v in COARSE.values() if v >= 2}, reverse=True):
        for v in sorted(H):
            if v in done or (v[0] % k == 0 and v[1] % k == 0) or not ok(v):
                continue
            i, j = v
            for c in ((i - 1, j - 1), (i, j - 1), (i - 1, j), (i, j)):
                if COARSE.get(c) != k or c not in CELLS:
                    continue
                bi, bj = c[0] // k * k, c[1] // k * k
                cs = ((bi, bj), (bi + k, bj), (bi, bj + k), (bi + k, bj + k))
                if not all(q in H and ok(q) for q in cs):
                    continue
                tx, tz = (i - bi) / k, (j - bj) / k
                h = [out.get(q, H[q]) for q in cs]
                out[v] = h[0] * (1 - tx) * (1 - tz) + h[1] * tx * (1 - tz) + h[2] * (1 - tx) * tz + h[3] * tx * tz
                done.add(v)
                break
    return out


def terrain(fr, verge, rise):
    """Tiles of up-facing ground quads: [[(4 points, 4 uvs), ...] per tile]. Floors ordered like testtrack.quads
    (-(b-a)x(c-a) up)."""
    tr = Track(list(fr) + list(EXTRA_FRAMES))
    tr.pad = PAD
    tn = TILE if CELL == 20.0 else max(1, int(round(TILE * 20.0 / CELL)))
    global JOIN_MOVE, COARSE_DEP, COARSE_MERGED
    JOIN_MOVE = None
    COARSE_DEP, COARSE_MERGED = None, None
    BORDER_CUT.clear()
    if CELLS is not None:                                 # placed by hand: only those cells (their corners' heights)
        H, D, tiles = {}, {}, {}
        jc, js = (set(JOIN[0]) & CELLS, {}) if JOIN else (set(), {})
        for i, j in sorted(jc):                           # joined: their corners on a road (== ground.h Ground.build)
            for a, b in ((0, 0), (0, 1), (1, 1), (1, 0)):
                if (i + a, j + b) not in js:
                    js[i + a, j + b] = JOIN[1]((i + a) * CELL, (j + b) * CELL)
        jf = {k for k, s in js.items() if s == 0 and JOIN[2](k[0] * CELL, k[1] * CELL)}   # (on no road's surface)
        for i, j in (FREE or ()):                         # (unstitched: their corners never under a road)
            if (i, j) in CELLS:
                jf |= {(i, j), (i + 1, j), (i, j + 1), (i + 1, j + 1)}
        if PAST_END:                                      # (past an open road's end: not under it)
            for i, j in CELLS:
                for k in ((i, j), (i + 1, j), (i, j + 1), (i + 1, j + 1)):
                    if k not in jf and PAST_END(k[0] * CELL, k[1] * CELL):
                        jf.add(k)
        for i, j in sorted(CELLS):
            for a, b in ((0, 0), (0, 1), (1, 1), (1, 0)):
                if (i + a, j + b) not in H:
                    H[i + a, j + b], D[i + a, j + b] = height(tr, (i + a) * CELL, (j + b) * CELL, verge, rise, (i + a, j + b) in jf)
        merged, inside = {}, set()
        if COARSE:                                        # ground groups: their heights, and their blocks that are one quad
            def ok(v):
                return D[v] > verge + 0.5 and v not in js and v not in jf
            COARSE_DEP = coarse_heights(H, ok) or None
            H.update(COARSE_DEP or {})

            def quad(i, j, k=1):
                return tuple((((i + a * k) * CELL, H[i + a * k, j + b * k], (j + b * k) * CELL)) for a, b in ((0, 0), (0, 1), (1, 1), (1, 0)))
            for (i, j), k in sorted(COARSE.items()):
                if k < 2 or i % k or j % k:
                    continue
                cells = [(i + a, j + b) for a in range(k) for b in range(k)]
                if not all(c in CELLS and COARSE.get(c) == k and c not in jc for c in cells):
                    continue
                if not all((i + a, j + b) in H and ok((i + a, j + b)) for a in range(k + 1) for b in range(k + 1)):
                    continue
                if (BORDER_SMOOTH or BORDER_MARK) and any(_cut_wanted((ci, cj)) and sum(1 for a, b in ((0, 0), (0, 1), (1, 1), (1, 0))
                                             if not ({(ci + (1 if a else -1), cj), (ci, cj + (1 if b else -1)), (ci + (1 if a else -1), cj + (1 if b else -1))} & CELLS)) == 1
                                         for ci, cj in cells):
                    continue                              # (a cell of it would be cut: smooth border)
                ring = [(i + a, j + b) for a in range(-1, k + 1) for b in range(-1, k + 1)
                        if not (0 <= a < k and 0 <= b < k) and (i + a, j + b) in CELLS]
                if MERGE_OK and not MERGE_OK([quad(*c) for c in cells], [quad(*c) for c in ring]):
                    continue
                merged[i, j] = k
                inside.update(c for c in cells if c != (i, j))
            COARSE_MERGED = merged or None
        for i, j in sorted(CELLS):
            if (i, j) in inside:
                continue                                  # (in a block drawn as one quad)
            if (i, j) in merged:
                k = merged[i, j]
                P = [((i + a * k) * CELL, H[i + a * k, j + b * k], (j + b * k) * CELL) for a, b in ((0, 0), (0, 1), (1, 1), (1, 0))]
                uv = ground_uv(P)
                near = min(D[i + a, j + b] for a in (0, k) for b in (0, k)) < verge + NEAR
                tiles.setdefault((i // tn, j // tn), []).append((tuple(P), tuple(uv), near))
                continue
            # (a cell under the road ribbon is kept too: user 2026-12-09, "Remove the check for ground to become invisible
            # below a road. It's constantly causing issues when trying to make ground under a road or when stitching")
            if (i, j) in jc and all(js[i + a, j + b] != 0 for a, b in ((0, 0), (0, 1), (1, 1), (1, 0))):
                continue                                  # joined and all on a road (its corners moved onto the edge)
            P = [((i + a) * CELL, H[i + a, j + b], (j + b) * CELL) for a, b in ((0, 0), (0, 1), (1, 1), (1, 0))]
            if _cut_wanted((i, j)) and ((i, j) not in jc or BORDER_MARK.get((i, j)) is True):   # (painted: a joined cell too,
                outer = [k for k, (a, b) in enumerate(((0, 0), (0, 1), (1, 1), (1, 0)))
                         if not ({(i + (1 if a else -1), j), (i, j + (1 if b else -1)), (i + (1 if a else -1), j + (1 if b else -1))} & CELLS)]
                if len(outer) == 1:
                    k = outer[0]
                    a, b = ((0, 0), (0, 1), (1, 1), (1, 0))[k]
                    hand = BORDER_MARK.get((i, j)) is True          # (painted cut: past the verge's edge, unstitched too;
                    moved = (i, j) in jc and js.get((i + a, j + b), 0) != 0   #  not a corner moved onto a road's edge)
                    if D[i + a, j + b] >= verge + (0.5 if hand else CELL) and (hand or (i + a, j + b) not in jf) and not moved:
                        p0, p1 = P[k - 1], P[(k + 1) % 4]
                        P[k] = ((p0[0] + p1[0]) / 2, (p0[1] + p1[1]) / 2, (p0[2] + p1[2]) / 2)
                        BORDER_CUT[i, j] = (i + a, j + b)
            uv = ground_uv(P)
            near = min(D[i, j], D[i + 1, j], D[i, j + 1], D[i + 1, j + 1]) < verge + NEAR
            tiles.setdefault((i // tn, j // tn), []).append((tuple(P), tuple(uv), near))
        under = {(round(i * CELL, 2), round(j * CELL, 2)) for (i, j), dd in D.items() if dd <= verge + 0.5}
        mv = {k: (s[0] - k[0] * CELL, s[1] - H[k], s[2] - k[1] * CELL) for k, s in js.items() if isinstance(s, tuple)}
        JOIN_MOVE = mv or None
        return _up(tiles), tr, under
    x0, x1, z0, z1 = tr.bounds
    x0, z0 = math.floor((x0 - MARGIN) / CELL) * CELL, math.floor((z0 - MARGIN) / CELL) * CELL
    nx, nz = int((x1 + MARGIN - x0) / CELL) + 1, int((z1 + MARGIN - z0) / CELL) + 1
    H = {}
    D = {}
    for i in range(nx + 1):
        for j in range(nz + 1):
            x, z = x0 + i * CELL, z0 + j * CELL
            H[i, j], D[i, j] = height(tr, x, z, verge, rise)
    tiles = {}
    under = {(round(x0 + i * CELL, 2), round(z0 + j * CELL, 2)) for (i, j), dd in D.items() if dd <= verge + 0.5}
    for i in range(nx):
        for j in range(nz):
            # (a cell under the road ribbon is kept too, as above)
            P = [(x0 + (i + a) * CELL, H[i + a, j + b], z0 + (j + b) * CELL) for a, b in ((0, 0), (0, 1), (1, 1), (1, 0))]
            uv = ground_uv(P)
            near = min(D[i, j], D[i + 1, j], D[i, j + 1], D[i + 1, j + 1]) < verge + NEAR
            tiles.setdefault((i // tn, j // tn), []).append((tuple(P), tuple(uv), near))
    return _up(tiles), tr, under


STEEP_NY = 0.6   # a ground quad steeper than this (its normal's y under it: ~53 degrees) is textured as a wall is


def ground_uv(P):
    """A ground quad's uvs (GRASS_UV units a repeat): seen from above (x, z); a steep one - stitched up to a road far
    above or below, a cliff - from its side, (z, -y) or (x, -y) by which way it faces, so its texture is not stretched
    down the slope (user 2026-12-11: "Stitching when their is a big elevation difference stretches ground polygons
    which makes the texture look stretched"). The editor's ground_uv_axis does the same."""
    (x0, y0, z0), (x1, y1, z1), (x2, y2, z2), (x3, y3, z3) = P[:4]
    ux, uy, uz, vx, vy, vz = x2 - x0, y2 - y0, z2 - z0, x3 - x1, y3 - y1, z3 - z1
    nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    ln = math.sqrt(nx * nx + ny * ny + nz * nz)
    if ln < 1e-9 or abs(ny) >= STEEP_NY * ln:
        return [(p[0] / GRASS_UV, p[2] / GRASS_UV) for p in P]
    if abs(nx) >= abs(nz):
        return [(p[2] / GRASS_UV, -p[1] / GRASS_UV) for p in P]
    return [(p[0] / GRASS_UV, -p[1] / GRASS_UV) for p in P]


def join_move(p):
    """A point of the placed ground (its quads as terrain gives them, on the grid) where it is drawn and driven on,
    the joined corners moved onto the roads' edges (JOIN_MOVE): in a cell, its corners' moves blended (bilinear; on a
    cell's side only that side's two corners count: the same from either cell). Without moves: p itself."""
    mv = JOIN_MOVE
    if not mv:
        return p
    fx, fz = p[0] / CELL, p[2] / CELL
    i, j = math.floor(fx), math.floor(fz)
    tx, tz = fx - i, fz - j
    dx = dy = dz = 0.0
    hit = False
    for a, b, w in ((0, 0, (1 - tx) * (1 - tz)), (1, 0, tx * (1 - tz)), (0, 1, (1 - tx) * tz), (1, 1, tx * tz)):
        m = mv.get((i + a, j + b))
        if m is not None and w > 0:
            dx += w * m[0]
            dy += w * m[1]
            dz += w * m[2]
            hit = True
    return (p[0] + dx, p[1] + dy, p[2] + dz) if hit else p


def join_tris(q):
    """A quad's two triangles (its corners' numbers): across 0-2 (as the ground always is), or across 1-3 where a
    quad with joined corners (join_move) is bent in at corner 0 or 2 - 1 and 3 on one side of 0-2: that split would
    leave a sliver open (a road edge that zigzags). == the editor's ground.h quad_split13."""
    def side(a, b, c):
        return (b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])
    if side(q[0], q[2], q[1]) * side(q[0], q[2], q[3]) < 0:
        return ((0, 1, 2), (0, 2, 3))
    if side(q[1], q[3], q[0]) * side(q[1], q[3], q[2]) < 0:
        return ((1, 2, 3), (1, 3, 0))
    return ((0, 1, 2), (0, 2, 3))


def smooth_normals(tiles):
    """Smooth lighting (SMOOTH): {(x, z) rounded to 0.01: unit normal} for every corner of the terrain tiles' quads -
    the sum of the quads round it (each the cross of its diagonals, up: weighted by its size), made unit length."""
    acc = {}
    for tile in tiles:
        for q, t, near in tile:
            a, b, c, d = q
            u = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
            v = (d[0] - b[0], d[1] - b[1], d[2] - b[2])
            n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            if n[1] < 0:
                n = (-n[0], -n[1], -n[2])
            for p in q:
                k = (round(p[0], 2), round(p[2], 2))
                s = acc.get(k, (0.0, 0.0, 0.0))
                acc[k] = (s[0] + n[0], s[1] + n[1], s[2] + n[2])
    out = {}
    for k, s in acc.items():
        ln = math.sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2])
        out[k] = (s[0] / ln, s[1] / ln, s[2] / ln) if ln > 0 else (0.0, 1.0, 0.0)
    return out


def _up(tiles):
    """The tiles in order, each quad turned so that -(b-a)x(c-a) points up."""
    out = []
    for key in sorted(tiles):
        qs = []
        for q, t, near in tiles[key]:
            a, b, c = q[0], q[1], q[2]
            u = [b[k] - a[k] for k in range(3)]
            v = [c[k] - a[k] for k in range(3)]
            ny = u[2] * v[0] - u[0] * v[2]
            if -ny < 0:
                q, t = (q[1], q[0], q[3], q[2]), (t[1], t[0], t[3], t[2])
            qs.append((q, t, near))
        out.append(qs)
    return out


def scatter(fr, tr, verge, rise, houses_fp, seed=3, amount=(1.0, 1.0, 1.0), keep=None, tables=None):
    """Props on the ground outside the walls: [(atomic, x, y, z, yaw, scale, radius, height, kind)].
    houses_fp: [(x, z, radius)] areas to keep clear. (SnC Track Editor, Auto Populate) amount: trees, shrubs, small
    plants x their usual number; keep: f(x, z, radius) -> False to skip a spot; tables: (trees, shrubs, small) lists
    like TREES (a theme's own plants) instead of Suburbs'."""
    rnd = random.Random(seed)
    x0, x1, z0, z1 = tr.bounds
    out = []

    def clear(x, z, r):
        return all(math.hypot(x - hx, z - hz) > hr + r for hx, hz, hr in houses_fp)

    def place(cands, spacing, dens, dmin, dmax, budget):
        if budget <= 0 or not cands:
            return
        # candidate spots on a jittered grid, visited in random order so the budget spreads over the whole map (in
        # grid order the first build spent it all on one side, 2026-11-16)
        spots = []
        xs = x0 - MARGIN + spacing / 2
        while xs < x1 + MARGIN:
            zs = z0 - MARGIN + spacing / 2
            while zs < z1 + MARGIN:
                spots.append((xs + rnd.uniform(-0.45, 0.45) * spacing, zs + rnd.uniform(-0.45, 0.45) * spacing))
                zs += spacing
            xs += spacing
        rnd.shuffle(spots)
        n = 0
        for x, z in spots:
            d, _, _ = tr.near(x, z)
            a, r, h, kind, _ = rnd.choice(cands)
            s = rnd.uniform(0.8, 1.25)
            if not (dmin + r * s < d < dmax) or rnd.random() > dens(d) or not clear(x, z, r * s):
                continue
            if keep is not None and not keep(x, z, r * s):
                continue
            if any(math.hypot(x - o[1], z - o[3]) < (r * s + o[6]) * 0.6 for o in out):
                continue
            y, _ = height(tr, x, z, verge, rise)
            out.append((a, x, y - 0.3, z, rnd.uniform(0, 2 * math.pi), s, r * s, h * s, kind))
            n += 1
            if n >= budget:
                return
    def more(f, k):
        return f if amount[k] == 1.0 else (lambda d: min(1.0, f(d) * amount[k]))
    trees, shrubs, small = tables if tables is not None else (TREES, SHRUBS, SMALL)
    place(trees, 30.0, more(lambda d: 0.8 if d < 160 else 0.5 if d < 320 else 0.3, 0), verge + 8.0, 1e9, int(round(270 * amount[0])))
    place(shrubs, 26.0, more(lambda d: 0.5 if d < 140 else 0.15, 1), verge + 4.0, 260.0, int(round(140 * amount[1])))
    place(small, 16.0, more(lambda d: 0.55 if d < 90 else 0.12, 2), verge + 2.0, 160.0, int(round(240 * amount[2])))
    return out


def tree_proxies(props):
    """Shadow casters for the trees: an octahedron around each canopy (quads for trackbake.Occluders)."""
    qs = []
    for a, x, y, z, yaw, s, r, h, kind in props:
        if kind not in ('pine', 'oak', 'palm'):
            continue
        cy = y + h * (0.6 if kind != 'pine' else 0.45)
        ry = h * (0.32 if kind != 'pine' else 0.45)
        rr = r * 0.75
        top, bot = (x, cy + ry, z), (x, cy - ry, z)
        ring = [(x + rr, cy, z), (x, cy, z + rr), (x - rr, cy, z), (x, cy, z - rr)]
        for k in range(4):
            p, q = ring[k], ring[(k + 1) % 4]
            qs.append((top, p, q, q))
            qs.append((bot, q, p, p))
    return qs


def skirt(q, down=5.0):
    """A strip below a wall quad's bottom edge (same facing), closing the gap to the terrain seen from outside."""
    low = sorted(range(4), key=lambda k: q[k][1])[:2]          # the bottom edge (the lap slopes, so not equal y)
    for i in range(4):
        if {i, (i + 1) % 4} == set(low):
            a, b = q[i], q[(i + 1) % 4]
            return (b, a, (a[0], a[1] - down, a[2]), (b[0], b[1] - down, b[2]))
    return None
