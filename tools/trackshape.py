"""Basic shapes (the editor's Game models: Shapes; user 2026-12-05 "Ability to Add basic shapes like spheres, squares,
triangles etc. Useful for manually creating walls. Should have selection for material, surface as well").

A shape object: {"type": "shape", "kind": box | wedge | cylinder | sphere | cone | pyramid, "x", "y", "z", "yaw",
"roll", "width" (x), "height" (y), "length" (z), "texture": "<level>:<name>" (a game texture, copied from the player's
game as the themed pieces' are), "tile": units a texture repeat, "color": [r, g, b] (times the texture),
"surface": a trackbuild.SURFACES name (its floors' collision material; its walls: the game's wall), "solid": false
(no collision)}.

Built in its own space: x across (its middle at 0), y up (its bottom at 0), z forward (its middle at 0); every face
a convex polygon wound counter-clockwise seen from outside (piecekit's convention). UVs in world units / tile (v down).
Placed as a piece (piecekit.placed): right (cos yaw, -sin yaw), forward (sin yaw, cos yaw), its bottom at "y"; turned
over by "roll" degrees about its front-back line through its middle, then lifted so its box's bottom stays at "y".
The editor (main.cpp shape_polys / shape_world) builds the same."""
import math

KINDS = ('box', 'wedge', 'cylinder', 'sphere', 'cone', 'pyramid')
DEFAULT_TEX = 'r04_suburbs:sub_fencepillar'
SEGS = 16            # round shapes: sides round
RINGS = 8            # the sphere: rings from bottom to top
SIZE_MIN, SIZE_MAX = 0.5, 400.0


def settings(o):
    k = str(o.get('kind') or 'box')
    s = {'kind': k if k in KINDS else 'box'}
    for key, d in (('width', 16.0), ('height', 8.0), ('length', 4.0)):
        try:
            v = float(o.get(key, d))
        except (TypeError, ValueError):
            v = d
        s[key] = min(SIZE_MAX, max(SIZE_MIN, v))
    try:
        s['tile'] = min(200.0, max(0.5, float(o.get('tile', 8.0))))
    except (TypeError, ValueError):
        s['tile'] = 8.0
    try:                     # (UX 13: its size up / along z, apart from "tile" unless chained: the editor's stile_v)
        s['tile_v'] = s['tile'] if o.get('tile_link') is not False else min(200.0, max(0.5, float(o.get('tile_v', s['tile']))))
    except (TypeError, ValueError):
        s['tile_v'] = s['tile']
    t = str(o.get('texture') or '')
    s['texture'] = t if ':' in t else DEFAULT_TEX
    c = o.get('color') or [255, 255, 255]
    s['color'] = tuple(max(0, min(255, int(c[i]))) if i < len(c) else 255 for i in range(3))
    s['roll'] = float(o.get('roll', 0.0) or 0.0)
    s['pitch'] = float(o.get('pitch', 0.0) or 0.0)       # (tipped forward after: about the line across, the editor's Rotation)
    s['solid'] = o.get('solid', True) is not False
    s['tex_move'] = __import__('trackworld').mv_of(o.get('tex_move'))
    s['faces'] = {}          # (faces with a texture of their own, "face_tex": {"<face>": "<level>:<name>"}; polys' order)
    ft = o.get('face_tex')
    if isinstance(ft, dict):
        for k, v in ft.items():
            try:
                k = int(k)
            except (TypeError, ValueError):
                continue
            if isinstance(v, str) and ':' in v:
                s['faces'][k] = v
    s['face_move'], s['face_tile'] = {}, {}   # (a face's own Move / Turn and size in place of the shape's: "face_move"
    for key, n in (('face_move', 3), ('face_tile', 2)):   #  {"<face>": [u, v, deg]}, "face_tile" {"<face>": [w, l]}; 2026-12-10)
        d = o.get(key)
        if not isinstance(d, dict):
            continue
        for k, v in d.items():
            try:
                k, v = int(k), [float(x) for x in v][:n]
            except (TypeError, ValueError):
                continue
            if len(v) == n:
                s[key][k] = __import__('trackworld').mv_of(v) if n == 3 else tuple(min(200.0, max(0.5, x)) for x in v)
    s['surface'] = str(o.get('surface') or '')
    return s


def polys(s):
    """[(points, uvs)]: the shape's faces in its own space."""
    W, H, L, T = s['width'], s['height'], s['length'], s['tile']
    TV = s.get('tile_v', T)
    x0, x1, z0, z1 = -W / 2, W / 2, -L / 2, L / 2
    out = []

    def side(pts, T=T, TV=TV):   # a face standing up: u along it (from its first point), v down from its top
        n = len(pts)
        top = max(p[1] for p in pts)
        a = pts[0]
        b = next((p for p in pts[1:] if math.hypot(p[0] - a[0], p[2] - a[2]) > 1e-6), pts[1])
        dx, dz = b[0] - a[0], b[2] - a[2]
        ln = math.hypot(dx, dz) or 1.0
        return [((((p[0] - a[0]) * dx + (p[2] - a[2]) * dz) / ln) / T, (top - p[1]) / TV) for p in pts[:n]]

    def flat(pts, T=T, TV=TV):   # a face lying down: u along x, v along z
        return [(p[0] / T, -p[2] / TV) for p in pts]
    k = s['kind']
    if k in ('box', 'wedge'):
        yb = H if k == 'box' else 0.0        # (the wedge: rises from its front (z0) to its back (z1))
        P = {'000': (x0, 0.0, z0), '100': (x1, 0.0, z0), '001': (x0, 0.0, z1), '101': (x1, 0.0, z1),
             '010': (x0, yb, z0), '110': (x1, yb, z0), '011': (x0, H, z1), '111': (x1, H, z1)}
        q = lambda *ks: [P[c] for c in ks]
        out.append((q('000', '100', '101', '001'), None))                     # bottom (seen from below)
        out.append((q('001', '101', '111', '011'), None))                     # back (+z)
        if k == 'box':
            out.append((q('100', '000', '010', '110'), None))                 # front (-z)
            out.append((q('010', '011', '111', '110'), None))                 # top
            out.append((q('000', '001', '011', '010'), None))                 # left (-x)
            out.append((q('101', '100', '110', '111'), None))                 # right (+x)
        else:
            out.append((q('000', '011', '111', '100'), None))                 # the slope
            out.append((q('000', '001', '011'), None))                        # left
            out.append((q('101', '100', '111'), None))                        # right
    elif k in ('cylinder', 'cone', 'pyramid'):
        n = 4 if k == 'pyramid' else SEGS
        ring = []
        for i in range(n):
            a = 2 * math.pi * (i + (0.5 if k == 'pyramid' else 0.0)) / n
            ring.append((W / 2 * math.cos(a) * (math.sqrt(2) if k == 'pyramid' else 1.0),
                         L / 2 * math.sin(a) * (math.sqrt(2) if k == 'pyramid' else 1.0)))
        out.append(([(ring[i][0], 0.0, ring[i][1]) for i in range(n)], None))           # bottom (seen from below)
        if k == 'cylinder':
            out.append(([(ring[i][0], H, ring[i][1]) for i in range(n)][::-1], None))   # top
            for i in range(n):
                a, b = ring[i], ring[(i + 1) % n]
                out.append(([(b[0], 0.0, b[1]), (a[0], 0.0, a[1]), (a[0], H, a[1]), (b[0], H, b[1])], None))
        else:
            for i in range(n):
                a, b = ring[i], ring[(i + 1) % n]
                out.append(([(b[0], 0.0, b[1]), (a[0], 0.0, a[1]), (0.0, H, 0.0)], None))
    else:                                                                      # sphere (an ellipsoid in its box)
        def P(r, i):
            th = math.pi * r / RINGS - math.pi / 2
            ph = 2 * math.pi * i / SEGS
            return (W / 2 * math.cos(th) * math.cos(ph), H / 2 + H / 2 * math.sin(th), L / 2 * math.cos(th) * math.sin(ph))
        for r in range(RINGS):
            for i in range(SEGS):
                a, b, c, d = P(r, i), P(r, i + 1), P(r + 1, i + 1), P(r + 1, i)
                if r == 0:
                    pts = [a, c, d]
                elif r == RINGS - 1:
                    pts = [a, b, d]
                else:
                    pts = [a, b, c, d]
                out.append((pts[::-1], None))
    res = []
    fmv, ftl = s.get('face_move') or {}, s.get('face_tile') or {}
    for i, (pts, uv) in enumerate(out):
        n = newell(pts)
        t = ftl.get(i, (T, TV))
        uv = uv or (flat(pts, *t) if abs(n[1]) > 0.7 else side(pts, *t))
        mv = fmv[i] if i in fmv else s.get('tex_move')
        if mv:                   # (moved / turned: the editor's texture Move / Turn, trackworld.uv_move)
            uv = [__import__('trackworld').uv_move(t, mv) for t in uv]
        res.append((pts, uv))
    return res


def newell(pts):
    n = [0.0, 0.0, 0.0]
    for i, p in enumerate(pts):
        q = pts[(i + 1) % len(pts)]
        n[0] += (p[1] - q[1]) * (p[2] + q[2])
        n[1] += (p[2] - q[2]) * (p[0] + q[0])
        n[2] += (p[0] - q[0]) * (p[1] + q[1])
    ln = math.sqrt(sum(c * c for c in n)) or 1.0
    return tuple(c / ln for c in n)


def placer(o, s):
    """(P(point) -> track point, N(normal) -> track normal) for the shape object o (settings s)."""
    W, H, L = s['width'], s['height'], s['length']
    r = math.radians(s['roll'])
    cr, sr = math.cos(r), math.sin(r)
    t = math.radians(s['pitch'])
    ct, st = math.cos(t), math.sin(t)

    def turn(p):
        y = p[1] - H / 2
        qx, qy, qz = p[0] * cr - y * sr, p[0] * sr + y * cr, p[2]
        if not s['pitch']:
            return (qx, H / 2 + qy, qz)
        return (qx, H / 2 + qy * ct - qz * st, qy * st + qz * ct)
    lift = 0.0                                       # (turned about its middle, which stays: trackbuild.roll_place;
                                                     #  2026-12-05 - its bottom kept on y moved it as it turned)
    a = math.radians(float(o.get('yaw', 0.0)))
    fx, fz = math.sin(a), math.cos(a)
    rx, rz = fz, -fx
    X, Y, Z = float(o.get('x', 0.0)), float(o.get('y', 0.0)), float(o.get('z', 0.0))

    def P(p):
        q = turn(p)
        return (X + rx * q[0] + fx * q[2], Y + lift + q[1], Z + rz * q[0] + fz * q[2])

    def N(n):
        m = (n[0] * cr - n[1] * sr, n[0] * sr + n[1] * cr, n[2])
        if s['pitch']:
            m = (m[0], m[1] * ct - m[2] * st, m[1] * st + m[2] * ct)
        return (rx * m[0] + fx * m[2], m[1], rz * m[0] + fz * m[2])
    return P, N


def model(o):
    """(piecekit.Model placed in the track (its texture's part), [collision polygons (as the game winds them: -(b-a)x(c-a)
    out), their normals]) for shape object o."""
    import piecekit as PK
    s = settings(o)
    P, N = placer(o, s)
    m = PK.Model('shape')
    cols = []
    for i, (pts, uv) in enumerate(polys(s)):
        wp = [P(p) for p in pts]
        m.poly(s['faces'].get(i, s['texture']), wp, uv, ao=[1.0] * len(wp))
        cols.append((wp[::-1], N(newell(pts))))
    return m, cols, s
