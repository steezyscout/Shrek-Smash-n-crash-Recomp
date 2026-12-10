"""Pits' shapes and looks (level editor UX 13, user 2026-12-08: "Make pit resizeable", "Add Square shape as an option
for the pit. Width, length and height adjustable", "Add a custom shape option that let's you cut the shape of the pit",
"Smooth out pit hazard's corners where the road is cut for the pit", "Add option to change pit wall texture", "Add
option for pit's bottom. Height and texture", "Add option for pit to have a dark fog").

A pit (project "hazards" kind "pit"): "shape" round (an ellipse, half sizes w across / d along) | square (a rectangle)
| custom ("outline": [[u, v], ...] its corners, across / along its middle, before the turn), "yaw" degrees (its
length along (sin, cos) in x, z, as zones'), "depth" (its walls go this far under the road), "wall_tex" / "wall_size"
[w, l], "bottom" (a floor of its own, seen only: racers still fall to the respawn box) with "bottom_depth",
"bottom_tex", "bottom_size", "fog" (dark see-through layers down the shaft and its walls darker with depth) with
"fog_dark" (0..1 at the bottom) and "fog_from" (under the road). An old pit ("radius" only): round, w = d = radius.

The road's floor round a pit: cells PIT_CELL across (as before), now clipped along the outline (no staircase).
Pieces are convex; each goes out as quads (a triangle as a quad with an edge's middle as its fourth corner), pieces
smaller than MIN_AREA or thinner than MIN_THIN left out (no sliver polygons in the collision).
The editor (track.h pit_outline / pit_cut) does the same."""
import math

ROUND_SEGS = 48
MIN_AREA = 0.02
MIN_THIN = 0.03
DEPTH_MIN, DEPTH_MAX = 2.0, 120.0
SIZE_MIN, SIZE_MAX = 3.0, 60.0          # half sizes
FOG_LAYERS = 8
BOTTOM_TEX = 'r02_forest:for_riverbed'
FOG_TEX = 'r02_forest:for_riverbed'      # (any texture: the layers are black, their alpha the fog)


def _num(spec, key, d):
    try:
        return float(spec.get(key, d))
    except (TypeError, ValueError):
        return d


def _size(v):
    try:
        return (max(0.05, float(v[0])), max(0.05, float(v[1])))
    except (TypeError, ValueError, IndexError):
        return (1.0, 1.0)


def settings(spec, shaft):
    """A pit's settings from its project entry (shaft: the old fixed depth, trackroads.PIT_SHAFT)."""
    r = _num(spec, 'radius', 8.0)
    s = {'shape': spec.get('shape') if spec.get('shape') in ('round', 'square', 'custom') else 'round'}
    s['w'] = max(SIZE_MIN, min(SIZE_MAX, _num(spec, 'w', r)))
    s['d'] = max(SIZE_MIN, min(SIZE_MAX, _num(spec, 'd', r)))
    s['yaw'] = _num(spec, 'yaw', 0.0)
    s['depth'] = max(DEPTH_MIN, min(DEPTH_MAX, _num(spec, 'depth', shaft)))
    ol = []
    for p in spec.get('outline') or []:
        try:
            ol.append((float(p[0]), float(p[1])))
        except (TypeError, ValueError, IndexError):
            pass
    if s['shape'] == 'custom' and len(ol) < 3:
        s['shape'] = 'round'
    s['outline'] = ol
    s['wall_tex'] = str(spec.get('wall_tex') or '')
    s['wall_size'] = _size(spec.get('wall_size') or (1, 1))
    s['wall_move'] = __import__('trackworld').mv_of(spec.get('wall_move'))   # (moved / turned: uv_move)
    s['bottom'] = bool(spec.get('bottom', False))
    s['bottom_depth'] = max(1.0, min(DEPTH_MAX, _num(spec, 'bottom_depth', s['depth'])))
    s['bottom_tex'] = str(spec.get('bottom_tex') or '')
    s['bottom_size'] = _size(spec.get('bottom_size') or (1, 1))
    s['bottom_move'] = __import__('trackworld').mv_of(spec.get('bottom_move'))
    s['fog'] = bool(spec.get('fog', False))
    s['fog_dark'] = max(0.0, min(1.0, _num(spec, 'fog_dark', 0.85)))
    s['fog_from'] = max(0.0, min(DEPTH_MAX, _num(spec, 'fog_from', 2.0)))
    return s


def local_outline(s):
    """Its corners (u across, v along), counter-clockwise in (x, z) once placed."""
    if s['shape'] == 'square':
        w, d = s['w'], s['d']
        pts = [(-w, -d), (w, -d), (w, d), (-w, d)]
    elif s['shape'] == 'custom':
        pts = list(s['outline'])
    else:
        pts = [(s['w'] * math.cos(2 * math.pi * k / ROUND_SEGS), s['d'] * math.sin(2 * math.pi * k / ROUND_SEGS)) for k in range(ROUND_SEGS)]
    return pts


def frame(x, z, yaw):
    a = math.radians(yaw)
    return (math.cos(a), -math.sin(a)), (math.sin(a), math.cos(a))     # across (u), along (v)


def outline(x, z, s):
    """World (x, z) corners, counter-clockwise (positive area in x, z)."""
    U, V = frame(x, z, s['yaw'])
    pts = [(x + u * U[0] + v * V[0], z + u * U[1] + v * V[1]) for u, v in local_outline(s)]
    if area2(pts) < 0:
        pts.reverse()
    return pts


def area2(p):
    return sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))


def reach(x, z, pts):
    """How far its farthest corner is from (x, z)."""
    return max(math.hypot(px - x, pz - z) for px, pz in pts)


def inside(pts, x, z):
    c = False
    n = len(pts)
    for i in range(n):
        ax, az = pts[i]
        bx, bz = pts[i - 1]
        if (az > z) != (bz > z) and x < (bx - ax) * (z - az) / (bz - az) + ax:
            c = not c
    return c


def dist(pts, x, z):
    """Distance from (x, z) to the outline's edges."""
    best = 1e30
    n = len(pts)
    for i in range(n):
        ax, az = pts[i]
        bx, bz = pts[(i + 1) % n]
        dx, dz = bx - ax, bz - az
        L = dx * dx + dz * dz
        t = max(0.0, min(1.0, ((x - ax) * dx + (z - az) * dz) / L)) if L > 0 else 0.0
        best = min(best, math.hypot(ax + dx * t - x, az + dz * t - z))
    return best


def near(pts, x, z, m):
    """In it, or within m of it."""
    return inside(pts, x, z) or dist(pts, x, z) < m


def _convex(p):
    n = len(p)
    for i in range(n):
        a, b, c = p[i], p[(i + 1) % n], p[(i + 2) % n]
        if (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]) < -1e-9:
            return False
    return True


def convex_parts(pts):
    """Convex pieces covering the (counter-clockwise, simple) outline: itself if convex, else ear-clipped triangles."""
    if _convex(pts):
        return [list(pts)]
    idx = list(range(len(pts)))
    tris = []
    guard = 0
    while len(idx) > 3 and guard < 10000:
        guard += 1
        n = len(idx)
        cut = False
        for k in range(n):
            i0, i1, i2 = idx[k - 1], idx[k], idx[(k + 1) % n]
            a, b, c = pts[i0], pts[i1], pts[i2]
            if (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) <= 1e-9:
                continue
            if any(_in_tri(pts[j], a, b, c) for j in idx if j not in (i0, i1, i2)):
                continue
            tris.append([a, b, c])
            idx.pop(k)
            cut = True
            break
        if not cut:
            break
    if len(idx) == 3:
        tris.append([pts[i] for i in idx])
    return tris


def _in_tri(p, a, b, c):
    def s(p1, p2, p3):
        return (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1])
    d1, d2, d3 = s(p, a, b), s(p, b, c), s(p, c, a)
    return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))


def _clip(poly, a, b, keep_left):
    """Sutherland-Hodgman: poly [(x, z, u, v)] cut by the line a -> b, the left side (keep_left) or the right kept."""
    def side(p):
        return (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])
    out = []
    n = len(poly)
    for i in range(n):
        p, q = poly[i], poly[(i + 1) % n]
        sp, sq = side(p), side(q)
        ip, iq = (sp >= 0) == keep_left, (sq >= 0) == keep_left
        if ip:
            out.append(p)
        if ip != iq and sp != sq:
            t = sp / (sp - sq)
            out.append(tuple(p[k] + (q[k] - p[k]) * t for k in range(4)))
    return out


def difference(poly, part):
    """poly minus a convex part (counter-clockwise): convex pieces."""
    pieces = []
    rest = poly
    n = len(part)
    for i in range(n):
        a, b = part[i], part[(i + 1) % n]
        outside = _clip(rest, a, b, False)
        if len(outside) >= 3:
            pieces.append(outside)
        rest = _clip(rest, a, b, True)
        if len(rest) < 3:
            break
    return pieces


def _area(p):
    return abs(sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))) / 2


def _thin(p):
    """Its narrowest width (the least over its edges of the farthest corner from that edge's line)."""
    best = 1e30
    n = len(p)
    for i in range(n):
        a, b = p[i], p[(i + 1) % n]
        L = math.hypot(b[0] - a[0], b[1] - a[1])
        if L < 1e-9:
            continue
        far = max(abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / L for c in p)
        best = min(best, far)
    return best


def _dedup(p):
    out = []
    for q in p:
        if not out or abs(q[0] - out[-1][0]) > 1e-6 or abs(q[1] - out[-1][1]) > 1e-6:
            out.append(q)
    while len(out) > 1 and abs(out[0][0] - out[-1][0]) <= 1e-6 and abs(out[0][1] - out[-1][1]) <= 1e-6:
        out.pop()
    return out


def as_quads(p):
    """A convex polygon as quads: consecutive corners in fours from the first; a triangle left over gets its longest
    edge's middle as a fourth corner."""
    out = []
    k = 1
    while k + 2 < len(p):
        out.append([p[0], p[k], p[k + 1], p[k + 2]])
        k += 2
    if k + 1 < len(p):
        a, b, c = p[0], p[k], p[k + 1]
        m = tuple((b[i] + c[i]) / 2 for i in range(len(b)))
        out.append([a, b, m, c])
    return out


def cut_cell(cell, parts, bbox):
    """A cell [(x, z, u, v)] x 4 (counter-clockwise or not) minus the pits' convex parts: convex pieces, None when it
    is clear of them (bbox: the parts' (x0, z0, x1, z1) each)."""
    xs, zs = [p[0] for p in cell], [p[1] for p in cell]
    hit = [pt for pt, bb in zip(parts, bbox) if min(xs) < bb[2] and max(xs) > bb[0] and min(zs) < bb[3] and max(zs) > bb[1]]
    if not hit:
        return None
    if _area2_any(cell) < 0:
        cell = cell[::-1]
    pieces = [cell]
    for part in hit:
        nxt = []
        for pc in pieces:
            nxt += difference(pc, part)
        pieces = nxt
        if not pieces:
            break
    return [p for p in (_dedup(q) for q in pieces) if len(p) >= 3 and _area(p) >= MIN_AREA and _thin(p) >= MIN_THIN]


def _area2_any(p):
    return sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))


def parts_of(outlines):
    """Every pit's convex parts and their boxes."""
    parts, boxes = [], []
    for pts in outlines:
        for pt in convex_parts(pts):
            parts.append(pt)
            boxes.append((min(p[0] for p in pt), min(p[1] for p in pt), max(p[0] for p in pt), max(p[1] for p in pt)))
    return parts, boxes


def triangles(pts):
    """The outline as triangles (for its bottom and fog layers)."""
    return convex_parts(pts) if not _convex(pts) else [[pts[0], pts[k], pts[k + 1]] for k in range(1, len(pts) - 1)]
