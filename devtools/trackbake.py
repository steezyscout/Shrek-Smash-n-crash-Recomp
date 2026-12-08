"""Baked vertex lighting for the custom track's level model (docs/CUSTOM_TRACK_PLAN.md, lighting).

Stock levels carry their lighting in the vertex colours (attribute 11): measured 2026-11-15 on r04_suburbs, sunlit
floors average RGB (226, 192, 184), floors in shadow (48, 56, 83), walls facing about +z twice as bright as walls
facing away. The level's own light (r04_suburbs.ent EntityLevel, used by the karts) has m_v4Direction
(0, 0.5, 0.87): a sun about 30 degrees up, towards +z. The bake uses the same sun so baked shadows and the karts'
lighting agree:

  colour = AMBIENT + SUN_COLOUR * max(0, N.L) * lit (+ WALL_BOUNCE on walls)

where lit = 0 when a ray from the vertex towards the sun hits the track's own geometry (walls, hills, podium pad).
Every quad is cut across its width every ~STEP units first (the circuit's road is one quad 36 wide), so shadow
edges have vertices to land on. All in game space (the caller mirrors X afterwards).
"""
import math

SUN = (0.0, 0.5, 0.87)                     # towards the sun, game space (normalised below)
_l = math.sqrt(sum(c * c for c in SUN))
SUN = tuple(c / _l for c in SUN)
AMBIENT = (50, 57, 85)                     # stock shadowed floor (48, 56, 83)
SUN_COLOUR = (352, 272, 204)               # flat sunlit floor: AMBIENT + SUN_COLOUR * 0.5 = (226, 193, 187)
WALL_BOUNCE = (26, 22, 18)                 # light bounced off the road onto the walls' shaded faces
STEP = 4.0                                 # subdivision across a quad (units)
CELL = 8.0                                 # occluder grid cell (units, x / z)


def _sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def _cross(u, v):
    return (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])


def _dot(u, v):
    return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]


def _lerp(a, b, t):
    return tuple(a[k] + (b[k] - a[k]) * t for k in range(len(a)))


def _unit(v):
    ln = math.sqrt(_dot(v, v)) or 1.0
    return (v[0] / ln, v[1] / ln, v[2] / ln)


def normal(q):
    """Unit normal of a quad from testtrack.quads(): -(b-a)x(c-a) points up for floors and at the road for
    walls (the stock collision convention). Floors are forced upwards (the podium pad is not ordered)."""
    n = _cross(_sub(q[1], q[0]), _sub(q[2], q[0]))
    n = (-n[0], -n[1], -n[2])
    ln = math.sqrt(_dot(n, n)) or 1.0
    n = (n[0] / ln, n[1] / ln, n[2] / ln)
    if abs(n[1]) > 0.5 and n[1] < 0:
        n = (-n[0], -n[1], -n[2])
    return n


def subdivide(q, t):
    """Cut quad q (points a, b, c, d; a->b along the track, b->c across) into strips across, about STEP wide.
    Returns [(4 points, 4 uvs)] in the same orientation."""
    n = max(1, int(round(math.dist(q[1], q[2]) / STEP)))
    out = []
    for k in range(n):
        s0, s1 = k / n, (k + 1) / n
        pts = (_lerp(q[0], q[3], s0), _lerp(q[1], q[2], s0), _lerp(q[1], q[2], s1), _lerp(q[0], q[3], s1))
        uvs = (_lerp(t[0], t[3], s0), _lerp(t[1], t[2], s0), _lerp(t[1], t[2], s1), _lerp(t[0], t[3], s1))
        out.append((pts, uvs))
    return out


class Occluders:
    """Triangles in an x/z grid for shadow rays."""

    def __init__(self, quads):
        self.tris = []
        self.grid = {}
        self.top = -1e9
        for q in quads:
            for tri in ((q[0], q[1], q[2]), (q[0], q[2], q[3])):
                k = len(self.tris)
                self.tris.append(tri)
                xs = [p[0] for p in tri]
                zs = [p[2] for p in tri]
                self.top = max(self.top, max(p[1] for p in tri))
                for cx in range(int(math.floor(min(xs) / CELL)), int(math.floor(max(xs) / CELL)) + 1):
                    for cz in range(int(math.floor(min(zs) / CELL)), int(math.floor(max(zs) / CELL)) + 1):
                        self.grid.setdefault((cx, cz), []).append(k)

    def blocked(self, p, d):
        """True if the ray p + t d (t > 0) hits a triangle before rising above every occluder."""
        if d[1] <= 0:
            return False
        tmax = (self.top - p[1]) / d[1]
        if tmax <= 0:
            return False
        seen = set()
        step = CELL * 0.5
        t = 0.0
        while t <= tmax + step:
            x, z = p[0] + d[0] * t, p[2] + d[2] * t
            for k in self.grid.get((int(math.floor(x / CELL)), int(math.floor(z / CELL))), ()):
                if k in seen:
                    continue
                seen.add(k)
                if _hit(p, d, self.tris[k]):
                    return True
            t += step
        return False


def _hit(o, d, tri):
    """Moller-Trumbore, both faces, t > small."""
    a, b, c = tri
    e1, e2 = _sub(b, a), _sub(c, a)
    h = _cross(d, e2)
    det = _dot(e1, h)
    if abs(det) < 1e-9:
        return False
    inv = 1.0 / det
    s = _sub(o, a)
    u = _dot(s, h) * inv
    if u < 0 or u > 1:
        return False
    qv = _cross(s, e1)
    v = _dot(d, qv) * inv
    if v < 0 or u + v > 1:
        return False
    return _dot(e2, qv) * inv > 1e-3


MIN_SIZE = 1.0                 # refinement stops at quads about this big (units)
EDGE = 24                      # corner / centre brightness difference that means a shadow edge runs through


class Baker:
    """Colours with a cache per (rounded position, surface normal), so a point shared by neighbouring quads of one
    surface gets one colour (the pull towards each quad's own centre gave neighbours different answers on a shadow
    edge: patchy edges, 2026-11-15), and adaptive refinement: a quad whose corners or centre disagree is cut in four
    until MIN_SIZE, so shadow edges get vertices close to where they really are (with ~6-unit quads the edges were
    smeared across a whole quad: hazy)."""

    def __init__(self, occ, unlit=()):
        self.occ = occ
        self.cache = {}
        self.unlit = set(unlit)          # (x, z) rounded to 0.01: points never seen (terrain under the road): no
        #                                  shadow test, so the road's shadow on them does not drive refinement

    def at(self, p, n, wall, centre):
        k = (round(p[0], 2), round(p[1], 2), round(p[2], 2), round(n[0], 2), round(n[1], 2), round(n[2], 2), wall)
        if k not in self.cache:
            if (round(p[0], 2), round(p[2], 2)) in self.unlit:
                self.cache[k] = colour(p, n, _NoOcc, wall, centre)
            else:
                self.cache[k] = colour(p, n, self.occ, wall, centre)
        return self.cache[k]

    def refine(self, q, t, n, wall, min_size=MIN_SIZE):
        """[(4 points, 4 uvs, 4 colours)] covering quad q (cut down to about min_size). n: the quad's normal, or
        (smooth lighting: trackworld.SMOOTH) 4 normals, one per corner, blended across the quad."""
        ns = n if isinstance(n[0], tuple) else None
        cen = tuple(sum(pp[j] for pp in q) / 4 for j in range(3))
        if ns:
            nc = _unit(tuple(sum(m[j] for m in ns) for j in range(3)))
            cols = [self.at(p, m, wall, cen) for p, m in zip(q, ns)]
        else:
            cols = [self.at(p, n, wall, cen) for p in q]
        size = max(math.dist(q[i], q[(i + 1) % 4]) for i in range(4))
        if size > min_size * 2:
            lum = [sum(c[:3]) / 3 for c in cols]
            cc = sum(self.at(cen, nc if ns else n, wall, cen)[:3]) / 3
            if max(lum) - min(lum) > EDGE or abs(cc - sum(lum) / 4) > EDGE:
                m01, m12, m23, m30 = (_lerp(q[0], q[1], .5), _lerp(q[1], q[2], .5), _lerp(q[2], q[3], .5),
                                      _lerp(q[3], q[0], .5))
                u01, u12, u23, u30 = (_lerp(t[0], t[1], .5), _lerp(t[1], t[2], .5), _lerp(t[2], t[3], .5),
                                      _lerp(t[3], t[0], .5))
                uc = tuple(sum(tt[j] for tt in t) / 4 for j in range(2))
                out = []
                subn = (n, n, n, n)
                if ns:
                    n01, n12, n23, n30 = (_unit(_lerp(ns[0], ns[1], .5)), _unit(_lerp(ns[1], ns[2], .5)),
                                          _unit(_lerp(ns[2], ns[3], .5)), _unit(_lerp(ns[3], ns[0], .5)))
                    subn = ((ns[0], n01, nc, n30), (n01, ns[1], n12, nc), (nc, n12, ns[2], n23), (n30, nc, n23, ns[3]))
                for (qq, tt), sn in zip((((q[0], m01, cen, m30), (t[0], u01, uc, u30)), ((m01, q[1], m12, cen), (u01, t[1], u12, uc)),
                                         ((cen, m12, q[2], m23), (uc, u12, t[2], u23)), ((m30, cen, m23, q[3]), (u30, uc, u23, t[3]))), subn):
                    out += self.refine(qq, tt, sn, wall, min_size)
                return out
        return [(q, t, cols)]


class _NoOcc:
    @staticmethod
    def blocked(p, d):
        return False


def _noise(p):
    """Small fixed variation (+-5) so large flat areas are not one colour."""
    h = math.sin(p[0] * 12.9898 + p[2] * 78.233 + p[1] * 37.719) * 43758.5453
    return int(((h - math.floor(h)) - 0.5) * 10)


def colour(p, n, occ, wall=False, centre=None):
    """RGBA8 baked colour of a vertex at p with normal n. The shadow test starts a little off the surface and pulled
    towards `centre` (the vertex's quad centre): a vertex on an edge shared with another surface (grass meeting the
    foot of a wall) otherwise starts on the wall's own plane, and the first build moved it towards the sun, i.e.
    through the wall, which left a lit strip along the wall foot (2026-11-15)."""
    ndl = _dot(n, SUN)
    lit = 0.0
    if ndl > 0:
        c = centre or p
        hits = 0
        fr = (0.06, 0.2)
        for f in fr:
            start = tuple(p[k] + (c[k] - p[k]) * f + n[k] * 0.1 for k in range(3))
            hits += occ.blocked(start, SUN)
        lit = ndl * (1.0 - hits / len(fr))
    j = _noise(p)
    out = []
    for k in range(3):
        v = AMBIENT[k] + SUN_COLOUR[k] * lit + (WALL_BOUNCE[k] if wall else 0) + j
        out.append(max(0, min(255, int(round(v)))))
    return tuple(out) + (255,)
