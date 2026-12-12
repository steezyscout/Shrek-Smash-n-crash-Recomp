// The ground round the track as the exporter makes it (devtools/trackworld.py terrain / height, tools/trackroads.py
// Network.ground_cut, tools/trackbuild.py ground_edits: keep them in sync) and the Ground tool's brushes. The editor
// draws it and paints / sculpts on it; the exported heights come from the Python side.
#pragma once
#include "track.h"

#include <limits>

namespace gnd {
static const float MARGIN = 380.0f, BLEND = 140.0f, HILLS_FROM = 230.0f, UNDER_ROAD = 2.5f, UNDER_OPEN = 0.6f;
static const float EDGE_BAND = 1.0f;   // corners under a road less than this inside its verge's edge take the edits (the seam
                                       // you see; user 2026-12-10: a corner by the road "can't be raised, lowered"; trackworld)
static const float REACH = 240.0f, TGRID = 40.0f;                 // trackworld.Track.near
static const float CUT_SLOPE = 1.2f, PIT_ABOVE_CATCH = 6.0f, PIT_SLOPE = 2.5f;   // trackroads
static const float OVERPASS_CLEAR = 4.0f;   // (trackworld.OVERPASS_CLEAR) ground this far under a raised part's bottom: beneath a bridge
static const float EDIT_MAX = 250.0f;                             // a raise / level this far from the ground at most

static inline double smooth(double t) { t = std::max(0.0, std::min(1.0, t)); return t * t * (3 - 2 * t); }
static inline double hash(double ix, double iz, int seed) { double h = std::sin(ix * 127.1 + iz * 311.7 + seed * 74.7) * 43758.5453; return h - std::floor(h); }
static inline double vnoise(double x, double z, double scale, int seed) {
    double gx = x / scale, gz = z / scale, ix = std::floor(gx), iz = std::floor(gz);
    double fx = smooth(gx - ix), fz = smooth(gz - iz);
    double a = hash(ix, iz, seed), b = hash(ix + 1, iz, seed), c = hash(ix, iz + 1, seed), d = hash(ix + 1, iz + 1, seed);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fz;
}
static inline double fbm(double x, double z, int seed = 1) {
    return vnoise(x, z, 220, seed) * 0.55 + vnoise(x, z, 90, seed + 1) * 0.3 + vnoise(x, z, 37, seed + 2) * 0.15;
}
static inline double natural(double x, double z, double d) {
    double y = 2.0 + 10.0 * (fbm(x, z) - 0.5);
    if (d > HILLS_FROM) y += std::min(120.0, (d - HILLS_FROM) * 0.42) * (0.55 + 0.9 * fbm(x * 0.7, z * 0.7, 7));
    return y;
}
}  // namespace gnd

// is the ground built (trackbuild: placed by hand: where placed; automatic: "ground", else "scenery"; always with open roads)
static inline bool ground_on(const Track& t, const Net& N) {
    if (!t.ground_auto) return !t.ground_edits.cells.empty() || terrain_brings_ground(t);   // (a terrain shape brings its own)
    for (const RoadN& A : N.R) for (char o : A.open) if (o) return true;
    return t.ground < 0 ? t.scenery : t.ground == 1;
}

// "Join to the road's edge" (ground_edits "join"; trackbuild.join_snap the same): a corner of a joined cell at (x, z)
// on a road (inside a road or verge quad, Net::surface): moved onto that road's verge edge, the nearest point of it on
// the corner's side (the segments 3 either way, not in a jump), at the edge's height (the verge's rise and bank) -
// returns 1 and the point; 0: on no road (or only on a raised part: the ground runs on under it); 2: on a road but
// left where it is (a room's floor, where two roads meet, or more than 1.5 cells from the edge).
// Tucked in (2026-12-05, user: "It now attaches to the road's side but it leaves a very small gap"): a square's side
// between two corners on the edge is straight, the edge between them bends out (a slit up to ~0.1 wide at 0.02 - 0.1
// out); so the point is JOIN_TUCK in from the edge on the verge, JOIN_UNDER under its surface: the ground runs on a
// little under the verge's edge (trackbuild.join_snap the same)
static inline float join_tuck() { return std::clamp(0.06f * GROUND_CELL, 0.3f, 1.2f); }
static const float JOIN_UNDER = 0.03f;
static inline int ground_join_at(const Net& N, float x, float z, V3* out) {
    std::vector<Hit> hs; N.surface(x, z, 0.05f, hs);
    int road = -1, seg = -1;
    for (const Hit& h : hs) {
        if (h.r < 0) return 2;                                   // (a room's floor)
        const RoadN& A = N.R[h.r];
        if (A.hidden) continue;
        const int j = A.seg_end(h.seg);
        if (((size_t)h.seg < A.raised.size() && A.raised[h.seg]) || ((size_t)j < A.raised.size() && A.raised[j])) continue;
        if (road >= 0 && road != h.r) return 2;                  // (where two roads meet)
        if (road < 0) { road = h.r; seg = h.seg; }
    }
    if (road < 0) return 0;
    const RoadN& A = N.R[road];
    const int s = ((x - A.c[seg].x) * A.L[seg].x + (z - A.c[seg].z) * A.L[seg].z) >= 0 ? 0 : 1;
    double best = 1e30; V3 bp{0, 0, 0};
    auto tucked = [&](int k) {                                   // (the verge's surface JOIN_TUCK in from its edge)
        const float rd = A.rd[k][s], vg = A.vg[k][s], o = std::max(rd, vg - join_tuck()), w = vg - rd;
        return A.at(k, s, o, A.rise[k][s] * VERGE_RISE * (w > 1e-4f ? (o - rd) / w : 1.0f) - JOIN_UNDER);
    };
    for (int d = -3; d <= 3; d++) {
        int k = seg + d;
        if (A.closed) k = ((k % A.segs) + A.segs) % A.segs;
        else if (k < 0 || k >= A.segs) continue;
        if (A.gap[k]) continue;
        const int j = A.seg_end(k);
        const V3 P = A.at(k, s, A.vg[k][s], A.rise[k][s] * VERGE_RISE), Q = A.at(j, s, A.vg[j][s], A.rise[j][s] * VERGE_RISE);
        const double ex = (double)Q.x - P.x, ez = (double)Q.z - P.z, l2 = ex * ex + ez * ez;
        const double t = l2 > 1e-12 ? std::clamp(((x - (double)P.x) * ex + (z - (double)P.z) * ez) / l2, 0.0, 1.0) : 0.0;
        const double px = P.x + ex * t, pz = P.z + ez * t, dd = std::hypot(px - x, pz - z);
        if (dd < best) {
            best = dd;
            const V3 P2 = tucked(k), Q2 = tucked(j);
            bp = V3{(float)(P2.x + ((double)Q2.x - P2.x) * t), (float)(P2.y + ((double)Q2.y - P2.y) * t), (float)(P2.z + ((double)Q2.z - P2.z) * t)};
        }
    }
    // an open road's two ends: the cross line there, verge edge to verge edge (2026-12-08, user: "Stitching tool is
    // unreliable when used on a road piece from backside ... Doesn't stitch into the backside and frontside of the road"
    // / "I can't figure out how to connect the grass ground to the road"): a corner nearer it than the side edges goes
    // onto it, JOIN_TUCK in along the road, JOIN_UNDER under its surface (trackbuild.join_snap the same)
    if (!A.closed && A.n >= 2) {
        for (int e : {0, A.n - 1}) {
            const int es = e == 0 ? 0 : A.segs - 1, in = e == 0 ? 1 : A.n - 2;
            if (std::abs(es - seg) > 3 || A.gap[es]) continue;
            float fx = A.c[in].x - A.c[e].x, fz = A.c[in].z - A.c[e].z;   // (into the road)
            const float fl = std::hypot(fx, fz);
            if (fl < 1e-4f) continue;
            fx /= fl; fz /= fl;
            const float u = std::clamp((x - A.c[e].x) * A.L[e].x + (z - A.c[e].z) * A.L[e].z, -A.vg[e][1], A.vg[e][0]);
            const int s2 = u >= 0 ? 0 : 1;
            const float o = std::fabs(u);
            const V3 q = A.at(e, s2, o);
            const double dd = std::hypot((double)q.x - x, (double)q.z - z);
            if (dd < best) {
                const float rd = A.rd[e][s2], vg = A.vg[e][s2], w = vg - rd;
                const float dy = o > rd ? A.rise[e][s2] * VERGE_RISE * (w > 1e-4f ? std::min(1.0f, (o - rd) / w) : 1.0f) : 0.0f;
                const V3 p = A.at(e, s2, o, dy - JOIN_UNDER);
                best = dd; bp = V3{p.x + fx * join_tuck(), p.y, p.z + fz * join_tuck()};
            }
        }
    }
    if (best > 1.5 * GROUND_CELL) return 2;
    *out = bp;
    return 1;
}

// a corner of a joined cell on no road's surface at all (no road, verge or room quad; a race route that is no road does
// not count): ground, whatever the roads' sections round it say - not under the road, edits reach it, no cut from those
// sections (2026-12-05, user: "at camera position 649 55 -110 the ground can't be raised because of the stitching": in a
// tight bend the sections' circles (the verge each side) reach past the drawn verge's edge, 1 - 3 units on the inside,
// and the corners there next to the joined edge were held under the road; trackbuild.join_free the same).
// A raised part overhead does not count either (2026-12-08, user: "in camera position 390 15-33 I can't figure out how
// to connect the grass ground to the road": the road's own raised part at y 54 ran over its open end at y 9, so the
// corners just past the end were held under the end's sections, 1.3 below it; ground_join_at skips raised parts too)
static inline bool ground_off_roads(const Net& N, float x, float z) {
    std::vector<Hit> hs; N.surface(x, z, 0.05f, hs);
    for (const Hit& h : hs) {
        if (h.r < 0) return false;
        const RoadN& A = N.R[h.r];
        if (A.hidden) continue;
        const int j = A.seg_end(h.seg);
        if (((size_t)h.seg < A.raised.size() && A.raised[h.seg]) || ((size_t)j < A.raised.size() && A.raised[j])) continue;
        return false;
    }
    return true;
}

// a quad's split (trackworld.join_tris): across 1-3 (true) where it is bent in at corner 0 or 2 (joined corners moved onto
// a road edge that zigzags: across 0-2 would leave a sliver open), else across 0-2 as always
static inline bool quad_split13(const V3* q) {
    auto side = [](const V3& a, const V3& b, const V3& c) { return (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x); };
    if (side(q[0], q[2], q[1]) * side(q[0], q[2], q[3]) < 0) return false;
    return side(q[1], q[3], q[0]) * side(q[1], q[3], q[2]) < 0;
}

struct Ground {
    bool on = false;
    float x0 = 0, z0 = 0, V = 30;        // the grid's corner (a multiple of GROUND_CELL), the race route's verge
    int i0 = 0, j0 = 0, nx = 0, nz = 0;  // vertex (i0 + a, j0 + b), a 0..nx, b 0..nz
    std::vector<float> B, D, cap, H;     // per vertex: the ground as made, distance past the verge, the cut's limit, as shown
    std::vector<char> cshow;             // per vertex: the cut's limit is a "shows" one (a pit, a pool's bed, a jump's pit,
                                         // the dip under a raised part: trackroads.ground_cut (v, True))
    std::vector<float> Ds;               // per vertex: D as drawn (apply: past the verge where a "shows" cut lowers it,
                                         // trackworld.height's max(d, verge + 1))
    std::vector<float> B0;               // per vertex: the ground as made before the terrain shapes (B = B0 + the shapes)
    std::vector<char> under;             // per vertex: under a road / room (edits do not reach it)
    bool placed = false;                 // placed by hand (trackworld.CELLS): only the placed cells (pc) are ground
    bool road_level = false;             // placed, "ground_road_level": made level with the roads (trackworld.ROAD_LEVEL)
    bool sided = false;                  // placed, "ground_sided": the road rules (sided verges, hide margin; trackworld.SIDE)
    bool smooth_border = false;          // placed, "ground_border" smooth: outside corners cut (cut_corner; trackworld.BORDER_SMOOTH)
    std::vector<char> pc, has;           // per cell: placed; per vertex: a corner of a placed cell (its height worked out)
    std::vector<char> bk;                // per cell: backdrop (placed, seen, not driven on); empty when there is none
    std::vector<char> jm, jh;            // joined to the roads (ground_edits "join"): per vertex moved onto a road's edge
    std::vector<V3> jp;                  // (to jp: ground_join_at), per cell not drawn (joined, all on a road); empty: none
    std::vector<unsigned char> gk;       // per placed cell: its ground group's k (2, 4: its grid k times GROUND_CELL), 0 none
    std::vector<char> jcv;               // per vertex: a corner of a joined cell (ground_edits "join"); empty: none
    int cell_gk(int a, int b) const { return gk.empty() || a < 0 || b < 0 || a >= nx || b >= nz ? 0 : gk[(size_t)a * nz + b]; }
    // a vertex the ground groups may use (trackworld.terrain's ok): a placed cell's corner, off the roads (as drawn), not
    // a joined cell's corner, not unstitched
    bool coarse_ok(int a, int b) const {
        if (a < 0 || b < 0 || a > nx || b > nz) return false;
        const int v = vi(a, b);
        return has[v] && Ds[v] > V + 0.5f && (jcv.empty() || !jcv[v]) && (jfree.empty() || !jfree[v]);
    }
    // the ground groups' heights (trackworld.coarse_heights): a corner not on its group's grid takes the height between
    // its block's corners (bilinear; on a side: straight between that side's two corners); the largest grid first
    void coarse_apply() {
        if (gk.empty() || H.empty()) return;
        std::vector<char> done(H.size(), 0);
        auto fd = [](int x, int k) { return (int)std::floor((double)x / k) * k; };
        for (int k : {4, 2})
            for (int a = 0; a <= nx; a++)
                for (int b = 0; b <= nz; b++) {
                    const int v = vi(a, b), i = i0 + a, j = j0 + b;
                    if (done[v] || (fd(i, k) == i && fd(j, k) == j) || !coarse_ok(a, b)) continue;
                    static const int CN[4][2] = {{-1, -1}, {0, -1}, {-1, 0}, {0, 0}};
                    for (auto& c : CN) {
                        const int ca = a + c[0], cb = b + c[1];
                        if (cell_gk(ca, cb) != k || !cell_placed(ca, cb)) continue;
                        const int ba = fd(i0 + ca, k) - i0, bb = fd(j0 + cb, k) - j0;
                        if (!coarse_ok(ba, bb) || !coarse_ok(ba + k, bb) || !coarse_ok(ba, bb + k) || !coarse_ok(ba + k, bb + k)) continue;
                        const double tx = (double)(a - ba) / k, tz = (double)(b - bb) / k;
                        H[v] = (float)(H[vi(ba, bb)] * (1 - tx) * (1 - tz) + H[vi(ba + k, bb)] * tx * (1 - tz) + H[vi(ba, bb + k)] * (1 - tx) * tz + H[vi(ba + k, bb + k)] * tx * tz);
                        done[v] = 1;
                        break;
                    }
                }
    }
    // the ground groups' blocks drawn as one quad (trackworld.terrain's merged): per cell, a block's first cell its k, a
    // cell inside one -1, else 0; empty: none. The corners inside a block are laid on the quad as drawn (split (0, 0) -
    // (k, k)), so the cells there are the quad's own pieces (paths, picking, the fringes)
    std::vector<int> mb;
    int cell_mb(int a, int b) const { return mb.empty() || a < 0 || b < 0 || a >= nx || b >= nz ? 0 : mb[(size_t)a * nz + b]; }
    void block_quad(int a, int b, int k, V3* q) const { q[0] = vpos(a, b); q[1] = vpos(a + k, b); q[2] = vpos(a + k, b + k); q[3] = vpos(a, b + k); }
    void coarse_merge() {
        mb.clear();
        if (gk.empty() || H.empty()) return;
        mb.assign((size_t)nx * nz, 0);
        auto fd = [](int x, int k) { return (int)std::floor((double)x / k) * k; };
        static const int C4[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        int nm = 0;
        for (int a = 0; a < nx; a++)
            for (int b = 0; b < nz; b++) {
                const int k = gk[(size_t)a * nz + b];
                if (k < 2 || mb[(size_t)a * nz + b] || fd(i0 + a, k) != i0 + a || fd(j0 + b, k) != j0 + b || a + k > nx || b + k > nz) continue;
                bool good = true;
                const bool back = cell_back(a, b);
                for (int p = 0; p < k && good; p++)
                    for (int r = 0; r < k && good; r++) {
                        const int ca = a + p, cb = b + r;
                        if (!cell_placed(ca, cb) || cell_gk(ca, cb) != k || cell_back(ca, cb) != back) { good = false; break; }
                        if (any_cut() && cut_wanted(ca, cb)) {   // (a cell of it would be cut: trackworld's count)
                            int n = 0;
                            for (auto& c : C4) {
                                const int da = c[0] ? 1 : -1, db = c[1] ? 1 : -1;
                                if (!cell_placed(ca + da, cb) && !cell_placed(ca, cb + db) && !cell_placed(ca + da, cb + db)) n++;
                            }
                            if (n == 1) good = false;
                        }
                    }
                for (int p = 0; p <= k && good; p++)
                    for (int r = 0; r <= k && good; r++) good = coarse_ok(a + p, b + r);
                if (!good) continue;
                for (int p = 0; p < k; p++) for (int r = 0; r < k; r++) mb[(size_t)(a + p) * nz + (b + r)] = -1;
                mb[(size_t)a * nz + b] = k;
                nm++;
                const float h00 = H[vi(a, b)], hk0 = H[vi(a + k, b)], hkk = H[vi(a + k, b + k)], h0k = H[vi(a, b + k)];
                for (int p = 0; p <= k; p++)
                    for (int r = 0; r <= k; r++) {
                        if ((p == 0 || p == k) && (r == 0 || r == k)) continue;
                        const float tx = (float)p / k, tz = (float)r / k;
                        H[vi(a + p, b + r)] = tx >= tz ? h00 + tx * (hk0 - h00) + tz * (hkk - hk0) : h00 + tz * (h0k - h00) + tx * (hkk - h0k);
                    }
            }
        if (!nm) mb.clear();
    }
    std::vector<char> jfree;             // per vertex: a joined cell's corner on no road's surface (ground_off_roads), or an
                                         // unstitched cell's corner (ground_edits "free"): ground, not under the road
    V3 vpos(int a, int b) const {        // a vertex as drawn (after apply; joined: on the road's edge)
        const int v = vi(a, b);
        return !jm.empty() && jm[v] ? V3{jp[v].x, H[v], jp[v].z} : V3{x0 + a * GROUND_CELL, H[v], z0 + b * GROUND_CELL};
    }
    int vi(int a, int b) const { return a * (nz + 1) + b; }
    bool cell_placed(int a, int b) const { return !placed || (a >= 0 && b >= 0 && a < nx && b < nz && pc[(size_t)a * nz + b]); }
    bool cell_back(int a, int b) const { return !bk.empty() && a >= 0 && b >= 0 && a < nx && b < nz && bk[(size_t)a * nz + b]; }
    bool back_at(float x, float z) const {               // backdrop ground at (x, z)
        return !bk.empty() && cell_back((int)std::floor((x - x0) / GROUND_CELL), (int)std::floor((z - z0) / GROUND_CELL));
    }
    bool inside(int i, int j) const { return i >= i0 && j >= j0 && i <= i0 + nx && j <= j0 + nz; }
    // the smooth border's cut (trackworld.BORDER_SMOOTH): the corner (0 (0, 0), 1 (1, 0), 2 (1, 1), 3 (0, 1)) of a placed cell
    // at an outside corner of the placed ground - its two sides and the cell across it empty, the only such corner, away from
    // the roads, not joined - or -1
    std::map<std::pair<int, int>, char> cmark;   // (apply: GroundEdits.corner - cut or kept square by hand)
    bool any_cut() const { return placed && (smooth_border || !cmark.empty()); }
    bool cut_wanted(int a, int b) const { auto it = cmark.find({i0 + a, j0 + b}); return it != cmark.end() ? it->second != 0 : smooth_border; }
    int cut_corner(int a, int b) const {
        if (!any_cut() || D.empty() || !cut_wanted(a, b)) return -1;
        static const int C4[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        int k0 = -1, n = 0;
        for (int k = 0; k < 4; k++) {
            const int da = C4[k][0] ? 1 : -1, db = C4[k][1] ? 1 : -1;
            if (!cell_placed(a + da, b) && !cell_placed(a, b + db) && !cell_placed(a + da, b + db)) { k0 = k; n++; }
        }
        if (n != 1) return -1;
        const int v = vi(a + C4[k0][0], b + C4[k0][1]);
        // (painted "cut" by hand: anywhere past the verge's edge, unstitched corners too - user 2026-12-10, "Many ground
        //  polygons can't be cut even when there's no road close to them"; the automatic rule keeps a cell from the roads)
        auto it = cmark.find({i0 + a, j0 + b}); const bool hand = it != cmark.end() && it->second;
        if ((!jm.empty() && jm[v]) || (!hand && !jfree.empty() && jfree[v]) || D[v] < V + (hand ? 0.5f : GROUND_CELL)) return -1;
        return k0;
    }
    // a cell's corners as drawn (vpos; a cut corner on the middle of the diagonal: the cell a triangle)
    void cell_quad(int a, int b, V3* q) const {
        q[0] = vpos(a, b); q[1] = vpos(a + 1, b); q[2] = vpos(a + 1, b + 1); q[3] = vpos(a, b + 1);
        const int k = cut_corner(a, b);
        if (k >= 0) { const V3 p0 = q[(k + 3) & 3], p1 = q[(k + 1) & 3]; q[k] = V3{(p0.x + p1.x) / 2, (p0.y + p1.y) / 2, (p0.z + p1.z) / 2}; }
    }

    // the sections the ground follows (trackroads.Network.frames_all): every road's, then the rooms' points
    struct Sec { float x, y, z, pad, vmax, under; int road, i;    // road -1 - k: room k
                 float lx = 0, lz = 0, p0 = 0, p1 = 0; char sided = 0, raised = 0; };   // (road_level: its left, its
                 // verge on each side minus V (narrowed in bends, beside another part), raised over another road;
                 // trackbuild.ground_sides / trackworld.SIDE)
    float pad_at(const Sec& c, float x, float z) const {
        return c.sided ? (((double)x - c.x) * c.lx + ((double)z - c.z) * c.lz >= 0 ? c.p0 : c.p1) : c.pad;
    }
    std::vector<Sec> S;
    std::unordered_map<long long, std::vector<int>> grid;
    static long long key(int gx, int gz) { return ((long long)gx << 32) ^ (unsigned)gz; }

    void nearest(float x, float z, float* d, float* h, float* hw, int* last) const {
        double best = 1e9, bh = 0, sw = 0, sh = 0, lw = 0, lh = 0; int bl = -1;
        const int r = (int)(gnd::REACH / gnd::TGRID) + 1, cx = (int)std::floor(x / gnd::TGRID), cz = (int)std::floor(z / gnd::TGRID);
        for (int gx = cx - r; gx <= cx + r; gx++)
            for (int gz = cz - r; gz <= cz + r; gz++) {
                auto it = grid.find(key(gx, gz));
                if (it == grid.end()) continue;
                for (int s : it->second) {
                    const Sec& c = S[s];
                    double dd = std::max(0.0, std::hypot((double)c.x - x, (double)c.z - z) - pad_at(c, x, z));
                    if (dd < best || (dd == best && s < bl)) { best = dd; bh = c.y; bl = s; }
                    if (dd < gnd::REACH) {
                        double w = 1.0 / std::pow(dd * dd + 400.0, 2); sw += w; sh += w * c.y;
                        if (!c.raised) { lw += w; lh += w * c.y; }   // (road_level: raised parts left out)
                    }
                }
            }
        if (bl < 0)
            for (int s = 0; s < (int)S.size(); s++) {
                double dd = std::max(0.0, std::hypot((double)S[s].x - x, (double)S[s].z - z) - pad_at(S[s], x, z));
                if (dd < best) { best = dd; bh = S[s].y; bl = s; }
            }
        *d = (float)best; *h = (float)bh; *hw = (float)(sided && lw > 0 ? lh / lw : sw > 0 ? sh / sw : bh); *last = bl;
    }

    void build(const Track& t, const Net& N) {
        S.clear(); grid.clear(); B.clear(); B0.clear(); D.clear(); cap.clear(); H.clear(); under.clear(); pc.clear(); has.clear(); bk.clear(); nx = nz = 0;
        jm.clear(); jh.clear(); jp.clear(); jfree.clear(); gk.clear(); jcv.clear(); mb.clear();
        GROUND_CELL = ground_cell_of(t.ground_cell);
        placed = !t.ground_auto;
        road_level = placed && t.ground_road_level;
        sided = placed && t.ground_sided;
        smooth_border = placed && t.ground_border;
        on = ground_on(t, N);
        if (N.R.empty()) { on = false; return; }
        V = N.R[0].verge;
        const bool free = route_free(t);          // (the race route follows the ground: it does not shape it, trackroads FREE_PAD)
        bool all_free = free;                     // nothing but such a route: the ground is as made everywhere
        for (int r = 0; r < (int)N.R.size(); r++) {
            const RoadN& A = N.R[r];
            if (!(A.hidden && free) && A.n > 0) all_free = false;
            for (int i = 0; i < A.n; i++) {
                const bool op = A.sec_open(i);
                // (a race route that is no road, trackroads frames_all: never under a road, the ground runs on over it)
                S.push_back(Sec{A.c[i].x, A.c[i].y, A.c[i].z, A.hidden ? (free ? -1e6f : -(V + 1.0f)) : A.verge - V, std::max(A.vg[i][0], A.vg[i][1]), op ? gnd::UNDER_OPEN : gnd::UNDER_ROAD, r, i});
                if (sided && !A.hidden) {
                    Sec& q = S.back(); q.sided = 1; q.lx = A.L[i].x; q.lz = A.L[i].z; q.p0 = A.vg[i][0] - V; q.p1 = A.vg[i][1] - V;
                    q.raised = (size_t)i < A.raised.size() && A.raised[i] ? 1 : 0;
                }
            }
        }
        if (!N.rooms.empty()) all_free = false;
        for (int k = 0; k < (int)N.rooms.size(); k++) {                        // (trackroads.Room.frames)
            const RoomN& m = N.rooms[k];
            const int kk = (int)(m.radius / 10.0f) + 1;
            for (int a = -kk; a <= kk; a++)
                for (int b = -kk; b <= kk; b++) {
                    const float x = m.x + a * 10.0f, z = m.z + b * 10.0f;
                    if (m.inside(x, z, 1.0f)) S.push_back(Sec{x, m.y, z, 8.0f - V, 8.0f, gnd::UNDER_ROAD, -1 - k, 0});
                }
            for (int q = 0; q < m.sides; q++) {
                auto &a = m.poly[q], &b = m.poly[(q + 1) % m.sides];
                const int n = std::max(1, (int)(std::hypot(b.first - a.first, b.second - a.second) / 8.0f));
                for (int s = 0; s < n; s++)
                    S.push_back(Sec{a.first + (b.first - a.first) * s / n, m.y, a.second + (b.second - a.second) * s / n, 8.0f - V, 8.0f, gnd::UNDER_ROAD, -1 - k, 0});
            }
        }
        if (S.empty()) { on = false; return; }
        // a race route that follows the ground shapes nothing: its heights count for no catch plane, pit floor or
        // cut reach either (2026-12-08, user: "The racing line is still morphing the ground when changing it" - moving
        // a point lowered the route's lowest spot and with it the pit 700 units away; trackroads the same)
        auto free_sec = [&](const Sec& c) { return free && c.road >= 0 && N.R[c.road].hidden; };
        bool any_shaping = false; for (const Sec& c : S) any_shaping = any_shaping || !free_sec(c);
        float lx = 1e9f, hx = -1e9f, lz = 1e9f, hz = -1e9f, lowy = 1e9f;
        for (int s = 0; s < (int)S.size(); s++) {
            const Sec& c = S[s];
            grid[key((int)std::floor(c.x / gnd::TGRID), (int)std::floor(c.z / gnd::TGRID))].push_back(s);
            lx = std::min(lx, c.x); hx = std::max(hx, c.x); lz = std::min(lz, c.z); hz = std::max(hz, c.z);
            if (!any_shaping || !free_sec(c)) lowy = std::min(lowy, c.y);   // (nothing else: as before)
        }
        const float C = GROUND_CELL;
        if (placed) {                                                          // (the placed cells' bounds)
            const std::set<std::pair<int, int>> cells = ground_cells_all(t);  // (by hand, and the terrain shapes' own)
            if (cells.empty()) { on = false; return; }
            int ia = 1 << 30, ib = -(1 << 30), ja = 1 << 30, jb = -(1 << 30);
            for (auto& c : cells) { ia = std::min(ia, c.first); ib = std::max(ib, c.first); ja = std::min(ja, c.second); jb = std::max(jb, c.second); }
            i0 = ia; j0 = ja; x0 = i0 * C; z0 = j0 * C; nx = ib - ia + 1; nz = jb - ja + 1;
            pc.assign((size_t)nx * nz, 0); has.assign((size_t)(nx + 1) * (nz + 1), 0);
            for (auto& c : cells) {
                const int a = c.first - i0, b = c.second - j0; pc[(size_t)a * nz + b] = 1;
                has[vi(a, b)] = has[vi(a + 1, b)] = has[vi(a, b + 1)] = has[vi(a + 1, b + 1)] = 1;
            }
            if (!t.ground_edits.join.empty()) {
                jcv.assign((size_t)(nx + 1) * (nz + 1), 0);
                for (auto& c : t.ground_edits.join)
                    if (cells.count(c)) { const int a = c.first - i0, b = c.second - j0; jcv[vi(a, b)] = jcv[vi(a + 1, b)] = jcv[vi(a, b + 1)] = jcv[vi(a + 1, b + 1)] = 1; }
            }
            if (!t.ground_edits.back.empty()) {
                bk.assign((size_t)nx * nz, 0);
                for (auto& c : t.ground_edits.back) if (t.ground_edits.cells.count(c)) bk[(size_t)(c.first - i0) * nz + (c.second - j0)] = 1;
            }
            if (!t.ground_edits.join.empty()) {                // joined to the roads: their corners on a road (ground_join_at)
                std::vector<char> st((size_t)(nx + 1) * (nz + 1), -1);
                jm.assign(st.size(), 0); jp.assign(st.size(), V3{0, 0, 0}); jh.assign((size_t)nx * nz, 0); jfree.assign(st.size(), 0);
                for (auto& c : t.ground_edits.join) {
                    if (!t.ground_edits.cells.count(c)) continue;
                    const int a = c.first - i0, b = c.second - j0;
                    bool all = true;
                    for (int da = 0; da <= 1; da++)
                        for (int db = 0; db <= 1; db++) {
                            const int v = vi(a + da, b + db);
                            if (st[v] < 0) {
                                V3 p; st[v] = (char)ground_join_at(N, (c.first + da) * C, (c.second + db) * C, &p);
                                if (st[v] == 1) { jm[v] = 1; jp[v] = p; }
                                else if (st[v] == 0) jfree[v] = ground_off_roads(N, (c.first + da) * C, (c.second + db) * C);
                            }
                            all = all && st[v] != 0;
                        }
                    if (all) jh[(size_t)a * nz + b] = 1;                // (all on a road: not drawn)
                }
            }
            if (!t.ground_edits.free.empty()) {                // unstitched: their corners never under a road (as jfree)
                if (jfree.empty()) jfree.assign((size_t)(nx + 1) * (nz + 1), 0);
                for (auto& c : t.ground_edits.free) {
                    if (!t.ground_edits.cells.count(c)) continue;
                    const int a = c.first - i0, b = c.second - j0;
                    jfree[vi(a, b)] = jfree[vi(a + 1, b)] = jfree[vi(a, b + 1)] = jfree[vi(a + 1, b + 1)] = 1;
                }
            }
            // past an open road's end (2026-12-08, user: "in camera position 390 15-33 I can't figure out how to connect
            // the grass ground to the road"): the end's sections reach out behind it as far as the verge, and held placed
            // ground there under a road that is not there (1.3 - 2.5 below the end, a dip all along it). A corner of
            // placed ground behind an open end (not a jump's, not raised), within the verge's reach and on no road's
            // surface: ground, as jfree (trackbuild.past_end / trackworld.PAST_END the same)
            for (const RoadN& A : N.R) {
                if (A.hidden || A.closed || A.n < 2) continue;
                for (int e : {0, A.n - 1}) {
                    const int es = e == 0 ? 0 : A.segs - 1, in = e == 0 ? 1 : A.n - 2;
                    if (A.gap[es] || ((size_t)e < A.raised.size() && A.raised[e])) continue;
                    float fx = A.c[in].x - A.c[e].x, fz = A.c[in].z - A.c[e].z;   // (into the road)
                    const float fl = std::hypot(fx, fz);
                    if (fl < 1e-4f) continue;
                    fx /= fl; fz /= fl;
                    const float R = std::max(A.vg[e][0], A.vg[e][1]) + 1.0f;
                    const int a0 = std::max(0, (int)std::floor((A.c[e].x - R) / C) - i0), a1 = std::min(nx, (int)std::ceil((A.c[e].x + R) / C) - i0);
                    const int b0 = std::max(0, (int)std::floor((A.c[e].z - R) / C) - j0), b1 = std::min(nz, (int)std::ceil((A.c[e].z + R) / C) - j0);
                    for (int a = a0; a <= a1; a++)
                        for (int b = b0; b <= b1; b++) {
                            const int v = vi(a, b);
                            if (!has[v]) continue;
                            const float px = (i0 + a) * C, pz = (j0 + b) * C, dx = px - A.c[e].x, dz = pz - A.c[e].z;
                            if (dx * fx + dz * fz > -0.01f || std::hypot(dx, dz) > R) continue;
                            if (!ground_off_roads(N, px, pz)) continue;
                            if (jfree.empty()) jfree.assign((size_t)(nx + 1) * (nz + 1), 0);
                            jfree[v] = 1;
                        }
                }
            }
        } else {
            i0 = (int)std::floor((lx - gnd::MARGIN) / C); j0 = (int)std::floor((lz - gnd::MARGIN) / C);
            x0 = i0 * C; z0 = j0 * C;
            nx = (int)((hx + gnd::MARGIN - x0) / C) + 1; nz = (int)((hz + gnd::MARGIN - z0) / C) + 1;
        }
        // the cut's catch plane (trackroads.Network.catch_y): the lowest road / room / zone bottom - 25
        float catch_y = lowy;
        for (const Zone& z : t.zones) {                                        // (trackroads.Zone.bottom)
            float lo, hi; catch_y = std::min(catch_y, std::min(z.y - z.depth, zone_span(z, &lo, &hi) ? lo : z.y));
        }
        const float floor_y = catch_y - 25.0f + gnd::PIT_ABOVE_CATCH;
        bool stacked = false; for (const RoadN& A : N.R) for (char r : A.raised) stacked |= r != 0;
        float hmin = 1e9f, hmax = -1e9f, vm = 0;
        for (auto& c : S) if (!any_shaping || !free_sec(c)) { hmin = std::min(hmin, c.y); hmax = std::max(hmax, c.y); vm = std::max(vm, c.vmax); }
        const float creach = vm + 0.5f + (hmax - hmin) / gnd::CUT_SLOPE + 1.0f;
        std::vector<ZoneG> zg; for (const Zone& z : t.zones) zg.push_back(zone_frame(z));
        const size_t nv = (size_t)(nx + 1) * (nz + 1);
        B.assign(nv, 0); D.assign(nv, placed ? 1e9f : 0.0f); cap.assign(nv, std::numeric_limits<float>::infinity()); under.assign(nv, 0); cshow.assign(nv, 0); Ds.clear();
        std::vector<char> ovr(nv, 0);                                       // (under a raised part, not free: maybe a bridge's)
        for (int a = 0; a <= nx; a++)
            for (int b = 0; b <= nz; b++) {
                if (placed && !has[vi(a, b)]) continue;                       // (not a corner of placed ground)
                const float x = x0 + a * C, z = z0 + b * C;
                float d, h, hw; int g0;
                if (all_free) { d = 1e6f; h = hw = S[0].y; g0 = 0; }          // (no road or room anywhere: nothing to look for)
                else nearest(x, z, &d, &h, &hw, &g0);
                const bool fr = !jfree.empty() && jfree[vi(a, b)];            // (joined, on no road: ground, just past the verge)
                if (fr) d = std::max(d, V + 1.0f);
                const Sec& s0 = S[g0];
                const bool op = s0.road >= 0 && N.R[s0.road].sec_open(s0.i);
                const float rise = op ? 0.0f : VERGE_RISE;
                if (s0.road >= 0 && !N.R[s0.road].tb.empty()) {   // (banked: the ground follows the tilt; trackworld.BANK)
                    const RoadN& Ab = N.R[s0.road]; const int ib = s0.i;
                    const float o = (x - Ab.c[ib].x) * Ab.L[ib].x + (z - Ab.c[ib].z) * Ab.L[ib].z;
                    const float bo = std::clamp(o, -Ab.vg[ib][1], Ab.vg[ib][0]) * Ab.tb[ib];
                    h += bo; hw += bo;
                }
                float y;
                if (d <= V + 0.5f) { y = h - (op ? gnd::UNDER_OPEN : gnd::UNDER_ROAD); under[vi(a, b)] = 1; ovr[vi(a, b)] = s0.raised && !fr; }
                else {
                    const double tt = gnd::smooth((d - V) / gnd::BLEND);
                    const double base = (d < V + 10 && !s0.raised ? std::max(hw, h) : hw) + rise;   // (raised: sided only)
                    y = road_level && d < 1e5f ? (float)base                             // (level with the roads; not by a race
                                                                                          //  route that follows the ground)
                      : (float)(base + (gnd::natural(x, z, placed ? 0.0 : d) - base) * tt);   // (placed: no hills, trackworld.HILLS)
                }
                B[vi(a, b)] = y; D[vi(a, b)] = d;
                const bool band = !fr && d <= V + 0.5f && d > V - gnd::EDGE_BAND;   // (the seam: no cut from the road, like fr)
                // the cut (trackroads.Network.ground_cut): its limit; the ground is min(ground, limit)
                float lim = std::numeric_limits<float>::infinity();
                char shw = 0;                                               // (the lowest limit's: shows)
                auto low = [&](float v, char sh) { if (v < lim) { lim = v; shw = sh; } };
                auto keep = [&]() { cap[vi(a, b)] = lim; cshow[vi(a, b)] = shw; };
                bool done = false;
                for (const Hazard& hz : t.hazards)
                    if (hz.kind == 0 && pit_near(hz, x, z, 3.0f)) { low(floor_y, 1); done = true; }   // (its outline: pitshape, trackroads ground_cut)
                if (done) { keep(); continue; }
                for (size_t k = 0; k < t.zones.size(); k++) {
                    const Zone& zn = t.zones[k];
                    if (zn.kind == 0 || (zn.kind == 2 && zn.fill) || !zn.dig || !zone_inside(zg[k], x, z)) continue;   // (a water level digs no pool; "dig" off: none)
                    const float dig = zn.kind == 2 && !zn.deep ? zn.depth + 0.5f : zn.kind == 1 ? 3.0f : DEEP_BELOW + 4.0f;
                    low(zn.y - dig * std::min(1.0f, zone_edge_in(zg[k], x, z) / 5.0f), 1);   // (a shore: trackroads ZONE_SHORE)
                }
                if (s0.road < 0) continue;                                  // (rooms: no cut, the ground stays under the floor;
                                                                            //  trackroads ground_cut returns None)
                const RoadN& A0 = N.R[s0.road];
                if (A0.hidden) { keep(); continue; }                        // (a race route that is no road: the ground as it is, trackroads ground_cut)
                const int i0s = s0.i;
                if (!A0.in_gap.empty() && !A0.gap.empty() && A0.segs > 0 &&
                    (A0.in_gap[i0s] || (A0.gap[i0s % A0.segs] && A0.gap[((i0s - 1) % A0.segs + A0.segs) % A0.segs])))
                    low(floor_y + gnd::PIT_SLOPE * std::max(0.0f, std::hypot(s0.x - x, s0.z - z) - s0.vmax - 1.0f), 1);
                const int base0 = g0 - s0.i;                                // (the road's first section)
                for (int dd = fr || band ? 4 : -3; dd <= 3; dd++) {                 // (joined, on no road: not under these sections)
                    int i = A0.closed ? ((i0s + dd) % A0.n + A0.n) % A0.n : i0s + dd;
                    if (i < 0 || i >= A0.n) continue;
                    const Sec& c = S[base0 + i];
                    if (std::hypot(c.x - x, c.z - z) <= c.vmax + 0.5f) low(c.y - c.under, 0);
                }
                // (free - joined on no road, unstitched, past an open end: no cut from roads stacked over each other
                // either; 2026-12-09, user: "Can't raise ground on camera position 410 11 -40": the road's raised part
                // at y 54 is the nearest there, so its own low open end at y 9 counted as another road under it and
                // held the ground past that end; trackroads.ground_cut the same)
                if (stacked && !fr) {                                       // (the seam too: roads stacked over it still cut)
                    const int r = (int)(creach / gnd::TGRID) + 1, cx = (int)std::floor(x / gnd::TGRID), cz = (int)std::floor(z / gnd::TGRID);
                    for (int gx = cx - r; gx <= cx + r; gx++)
                        for (int gz = cz - r; gz <= cz + r; gz++) {
                            auto it = grid.find(key(gx, gz));
                            if (it == grid.end()) continue;
                            for (int s : it->second) {
                                const Sec& c = S[s];
                                if (c.road < 0 || free_sec(c)) continue;      // (rooms; a route that follows the ground)
                                const float v = c.y - c.under + gnd::CUT_SLOPE * std::max(0.0f, std::hypot(c.x - x, c.z - z) - c.vmax - 0.5f);
                                if (v < lim && N.other(s0.road, s0.i, c.road, c.i, std::hypot(c.x - s0.x, c.z - s0.z))) low(v, 1);
                            }
                        }
                }
                keep();
            }
        // ground well under a raised part (a bridge, an overpass): the cut's height shows there; it is ground, not
        // under the road - edits and the terrain shapes act on it, up to the road's bottom (2026-12-09, user: "On
        // camera position 413 15 -67 the ground can't be raised or lowered, removing the ground and placing it again
        // here also always makes it the same shape": the road's raised part at y 54 is the nearest there, so the
        // corners 45 below it were "under the road" and took the cut's height without the edits;
        // trackworld.height the same)
        for (size_t v = 0; v < nv; v++)
            if (ovr[v] && under[v] && cshow[v] && cap[v] < B[v] - gnd::OVERPASS_CLEAR) {
                under[v] = 0; const float top = B[v]; B[v] = cap[v]; cap[v] = top; D[v] = std::max(D[v], V + 1.0f);
            }
        B0 = B;
        shape(t);
    }
    // the terrain shapes laid on the ground as made (trackworld.SHAPES): B = B0 + their heights, beyond the verges only
    void shape(const Track& t) {
        B = B0;
        if (B.empty() || t.terrain.empty()) return;
        const double C = GROUND_CELL;
        std::vector<double> acc(B.size(), 0.0);
        for (const TerrainEval& e : terrain_evals(t.terrain)) {
            const int a0 = std::max(0, (int)std::floor((e.x - e.R) / C) - i0 - 1), a1 = std::min(nx, (int)std::ceil((e.x + e.R) / C) - i0 + 1);
            const int b0 = std::max(0, (int)std::floor((e.z - e.R) / C) - j0 - 1), b1 = std::min(nz, (int)std::ceil((e.z + e.R) / C) - j0 + 1);
            for (int a = a0; a <= a1; a++)
                for (int b = b0; b <= b1; b++) {
                    const double x = (double)x0 + a * C, z = (double)z0 + b * C, dx = x - e.x, dz = z - e.z;
                    if (dx > e.R || dx < -e.R || dz > e.R || dz < -e.R) continue;
                    const double u = dx * e.cs - dz * e.sn, v = dx * e.sn + dz * e.cs;
                    acc[vi(a, b)] += terrain_add(e, u, v, terrain_r(e.kind, u, v, e.a, e.b));
                }
        }
        for (size_t k = 0; k < B.size(); k++) {
            if (under[k] || acc[k] == 0.0 || (placed && !has[k])) continue;
            B[k] = (float)((double)B0[k] + acc[k]);
        }
    }
    // the placed ground's height at (x, z) as its mesh has it and the exporter's race line takes it
    // (trackbuild.ground_mesh_height): the cell by floor, bilinear between its corners; false off the placed cells
    bool mesh_at(float x, float z, float* y) const {
        if (!on || H.empty() || !placed) return false;
        const double fx = (double)x / GROUND_CELL, fz = (double)z / GROUND_CELL;
        const int i = (int)std::floor(fx), j = (int)std::floor(fz), a = i - i0, b = j - j0;
        if (a < 0 || b < 0 || a >= nx || b >= nz || !pc[(size_t)a * nz + b]) return false;
        const double tx = fx - i, tz = fz - j;
        *y = (float)(H[vi(a, b)] * (1 - tx) * (1 - tz) + H[vi(a + 1, b)] * tx * (1 - tz) + H[vi(a, b + 1)] * (1 - tx) * tz + H[vi(a + 1, b + 1)] * tx * tz);
        return true;
    }

    // a vertex's height before the cut, with the edits (trackbuild.ground_edits: at a vertex, its own edit)
    bool held(int v) const { return under[v] && D[v] <= V - gnd::EDGE_BAND; }   // (under a road, the edits left out)
    float edited(int a, int b, const GroundEdits& g) const {
        const std::pair<int, int> k{i0 + a, j0 + b};
        if (held(vi(a, b))) return B[vi(a, b)];
        if (auto it = g.level.find(k); it != g.level.end()) return it->second;
        if (auto it = g.raise.find(k); it != g.raise.end()) return B[vi(a, b)] + it->second;
        return B[vi(a, b)];
    }
    void apply(const GroundEdits& g) {
        cmark = g.corner;
        H.assign(B.size(), 0);
        if (B.empty()) return;                           // (no roads yet: no ground grid - a new track)
        Ds = D;
        for (int a = 0; a <= nx; a++)
            for (int b = 0; b <= nz; b++) {
                const int v = vi(a, b);
                const float e = edited(a, b, g);
                H[v] = std::min(e, cap[v]);
                if (!jm.empty() && jm[v]) H[v] = jp[v].y;     // (joined: on the road's edge)
                if (cshow[v] && cap[v] < e - 0.01f) Ds[v] = std::max(D[v], V + 1.0f);   // (trackworld.height: shows)
            }
        gk.clear();                                       // ground groups: the placed cells' k (apply: they change without
        if (placed && !g.coarse.empty()) {                // the cells changing)
            gk.assign((size_t)nx * nz, 0);
            for (auto& kv : g.coarse) {
                const int a = kv.first.first - i0, b = kv.first.second - j0;
                if ((kv.second == 2 || kv.second == 4) && a >= 0 && b >= 0 && a < nx && b < nz && pc[(size_t)a * nz + b]) gk[(size_t)a * nz + b] = (unsigned char)kv.second;
            }
        }
        coarse_apply();
        coarse_merge();
    }
    // the shown height at (x, z) (bilinear between the vertices); false outside the grid
    bool at(float x, float z, float* y) const {
        if (!on || H.empty()) return false;
        const float fx = (x - x0) / GROUND_CELL, fz = (z - z0) / GROUND_CELL;
        if (fx < 0 || fz < 0 || fx > nx || fz > nz) return false;
        const int a = std::min(nx - 1, (int)fx), b = std::min(nz - 1, (int)fz);
        if (!cell_placed(a, b)) return false;
        const float tx = fx - a, tz = fz - b;
        *y = H[vi(a, b)] * (1 - tx) * (1 - tz) + H[vi(a + 1, b)] * tx * (1 - tz) + H[vi(a, b + 1)] * (1 - tx) * tz + H[vi(a + 1, b + 1)] * tx * tz;
        return true;
    }
    // the first ground along a ray (eye e, unit direction d, up to tmax) as ground_geometry draws it: the shown cells'
    // two triangles each (joined corners where they are drawn: vpos; the same split), either face (drawn both sides).
    // The cells under the ray's line on the ground walked in order (Amanatides-Woo), each with those round it (joined
    // corners move up to 1.5 cells: 2 round); stops once the cells walked lie past the nearest hit. (2026-12-05, user:
    // "There's spots where I don't understand why I can't modify the ground": the brushes found the ground from its
    // heights on the grid - a ray grazing it from a low camera landed 3 - 10 units off or nowhere; joined cells and
    // cells hidden under a road were found where they are not drawn)
    mutable std::vector<unsigned> rstamp; mutable unsigned rgen = 0;
    bool ray_hit(const float* e, const float* d, float tmax, V3* hit) const {
        if (!on || H.empty() || nx <= 0 || nz <= 0) return false;
        const float C = GROUND_CELL;
        if (rstamp.size() != (size_t)nx * nz) { rstamp.assign((size_t)nx * nz, 0); rgen = 0; }
        if (++rgen == 0) { std::fill(rstamp.begin(), rstamp.end(), 0u); rgen = 1; }
        const int R = jm.empty() ? 0 : 2;
        float best = tmax;
        auto tri = [&](const V3& p0, const V3& p1, const V3& p2) {
            const float e1[3] = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}, e2[3] = {p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
            const float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
            const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
            if (std::fabs(det) < 1e-12f) return;
            const float tv[3] = {e[0] - p0.x, e[1] - p0.y, e[2] - p0.z}, u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) / det;
            if (u < -1e-5f || u > 1 + 1e-5f) return;
            const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
            const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) / det;
            if (v < -1e-5f || u + v > 1 + 1e-5f) return;
            const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) / det;
            if (t > 0.05f && t < best) best = t;
        };
        auto cell = [&](int a, int b) {
            if (a < 0 || b < 0 || a >= nx || b >= nz) return;
            unsigned& st = rstamp[(size_t)a * nz + b];
            if (st == rgen) return;
            st = rgen;
            if (!cell_shown(a, b)) return;
            V3 q[4]; cell_quad(a, b, q);
            if (!jm.empty() && quad_split13(q)) { tri(q[1], q[2], q[3]); tri(q[1], q[3], q[0]); }
            else { tri(q[0], q[1], q[2]); tri(q[0], q[2], q[3]); }
        };
        // the ray's line on the ground, clipped to the grid (and R cells round it)
        const float bx0 = x0 - R * C, bx1 = x0 + nx * C + R * C, bz0 = z0 - R * C, bz1 = z0 + nz * C + R * C;
        float t0 = 0, t1 = tmax;
        for (int k = 0; k < 2; k++) {
            const float o = k ? e[2] : e[0], dd = k ? d[2] : d[0], lo = k ? bz0 : bx0, hi = k ? bz1 : bx1;
            if (std::fabs(dd) < 1e-9f) { if (o < lo || o > hi) return false; continue; }
            float ta = (lo - o) / dd, tb = (hi - o) / dd; if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta); t1 = std::min(t1, tb);
        }
        if (t0 > t1) return false;
        const float sx = e[0] + d[0] * t0, sz = e[2] + d[2] * t0;
        int a = (int)std::floor((sx - x0) / C), b = (int)std::floor((sz - z0) / C);
        const int stx = d[0] > 0 ? 1 : -1, stz = d[2] > 0 ? 1 : -1;
        const float big = 1e30f;
        float tnx = std::fabs(d[0]) < 1e-9f ? big : (x0 + (a + (stx > 0 ? 1 : 0)) * C - e[0]) / d[0];
        float tnz = std::fabs(d[2]) < 1e-9f ? big : (z0 + (b + (stz > 0 ? 1 : 0)) * C - e[2]) / d[2];
        const float dtx = std::fabs(d[0]) < 1e-9f ? big : C / std::fabs(d[0]), dtz = std::fabs(d[2]) < 1e-9f ? big : C / std::fabs(d[2]);
        float tin = t0;
        for (int guard = 0; guard < 4 * (nx + nz + 4 * R + 8) && tin <= t1; guard++) {
            if (tin > best) break;                                  // (the cells from here on lie past the nearest hit)
            for (int da = -R; da <= R; da++) for (int db = -R; db <= R; db++) cell(a + da, b + db);
            if (tnx < tnz) { tin = tnx; tnx += dtx; a += stx; } else { tin = tnz; tnz += dtz; b += stz; }
        }
        if (best >= tmax) return false;
        *hit = V3{e[0] + d[0] * best, e[1] + d[1] * best, e[2] + d[2] * best};
        return true;
    }
    // a cell is drawn when it is placed, also under a road (trackworld.terrain; user 2026-12-09: "Remove the check for ground
    // to become invisible below a road. It's constantly causing issues when trying to make ground under a road or when
    // stitching"), unless it is joined with all its corners on a road
    bool cell_shown(int a, int b) const {
        if (!cell_placed(a, b)) return false;
        if (!jh.empty() && jh[(size_t)a * nz + b]) return false;       // (joined, all on a road)
        return true;
    }
};

// the play area's visible edge (trackbuild.edge_geometry): quads, both faces drawn; style 1 a fence, 2 rocks
static const float FENCE_H = 5.0f;
struct EdgeQuad { V3 p[4]; float uv[4][2]; };
static inline std::vector<EdgeQuad> edge_geometry(int style, const std::vector<std::array<V3, 2>>& segs, const std::vector<std::array<V3, 2>>& outw, const Ground& G,
                                                  const std::vector<EdgeSet>* sets = nullptr) {
    std::vector<EdgeQuad> out;
    auto ground = [&](float x, float z, float dflt) { float y; return G.at(x, z, &y) ? y : dflt; };
    for (size_t s = 0; s < segs.size() && s < outw.size(); s++) {
        const V3 a = segs[s][0], b = segs[s][1];
        const float ln = std::hypot(b.x - a.x, b.z - a.z);
        if (ln < 0.05f) continue;
        const float ya = ground(a.x, a.z, a.y), yb = ground(b.x, b.z, b.y);
        // (its own settings - the Edges mode - else the style's: a fence FENCE_H high, rocks 6-14; their foot 0.5 / 1.5 under)
        const int st = sets && s < sets->size() ? (*sets)[s].style : style;
        const float fh = sets && s < sets->size() ? (*sets)[s].h : st == 1 ? FENCE_H : 10.0f, dp = sets && s < sets->size() ? (*sets)[s].depth : st == 1 ? 0.5f : 1.5f;
        if (st == 0) continue;
        if (st == 1) {
            const float k = std::max(1.0f, std::nearbyint(ln / 10.0f));
            out.push_back(EdgeQuad{{{a.x, ya - dp, a.z}, {b.x, yb - dp, b.z}, {b.x, yb + fh, b.z}, {a.x, ya + fh, a.z}}, {{0, 1}, {k, 1}, {k, 0}, {0, 0}}});
            continue;
        }
        const float k = std::max(1.0f, std::nearbyint(ln / 16.0f));
        V3 P[2][3];
        for (int e = 0; e < 2; e++) {
            const V3 p = e ? b : a; const float y = e ? yb : ya; const V3 n = outw[s][e];
            const double ix = std::nearbyint(p.x * 4.0), iz = std::nearbyint(p.z * 4.0);
            const float h1 = (float)gnd::hash(ix, iz, 11), h2 = (float)gnd::hash(ix, iz, 12), h3 = (float)gnd::hash(ix, iz, 13);
            const float tx = p.x + n.x * (2.0f + 1.5f * h2), tz = p.z + n.z * (2.0f + 1.5f * h2);
            const float fx = p.x + n.x * (7.0f + 2.0f * h3), fz = p.z + n.z * (7.0f + 2.0f * h3);
            // (the foot outside at the edge's own height: past the placed ground the land can lie far below - user 2026-12-10,
            //  "many of the walls stretch downwards into the void")
            P[e][0] = V3{p.x, y - dp, p.z}; P[e][1] = V3{tx, y + fh * (0.6f + 0.8f * h1), tz}; P[e][2] = V3{fx, y - dp, fz};
        }
        const V3 &ia = P[0][0], &ta = P[0][1], &oa = P[0][2], &ib = P[1][0], &tb = P[1][1], &ob = P[1][2];
        out.push_back(EdgeQuad{{ia, ib, tb, ta}, {{0, (tb.y - ib.y) / 12.0f}, {k, (tb.y - ib.y) / 12.0f}, {k, 0}, {0, 0}}});
        out.push_back(EdgeQuad{{ta, tb, ob, oa}, {{0, 0}, {k, 0}, {k, (tb.y - ob.y) / 12.0f}, {0, (ta.y - oa.y) / 12.0f}}});
    }
    return out;
}

// the Ground tool's brushes on the edits (one step of dt seconds at (x, z), radius r)
static bool GROUND_PLACE_BACK = false;   // Place (brush and area) puts down backdrop ground: seen, not driven on
static bool GROUND_JOIN = false;         // Place (brush and area): "Join to the road's edge" (ground_join_cells)
// placed ground's leftovers (fixed 2026-12-05: ground removed kept its heights and paint, and ground placed there again,
// even much later, came back with them: spikes and cliffs). With ground placed by hand (GROUND_TIDY, set with
// GROUND_OWN = the terrain shapes' own cells before Place / Remove), a cell that becomes ground or stops being ground
// loses its paint and the height edits at its corners that no other ground shares: new ground starts as made.
static bool GROUND_TIDY = false;
static std::set<std::pair<int, int>> GROUND_OWN;
// (GROUND_OWN: all the shapes' cells; those taken away by hand are in g.unshape)
static inline bool ground_shape_cell(const GroundEdits& g, const std::pair<int, int>& k) { return GROUND_OWN.count(k) && !g.unshape.count(k); }
static inline bool ground_is_cell(const GroundEdits& g, int i, int j) { return g.cells.count({i, j}) || ground_shape_cell(g, {i, j}); }
static inline void ground_tidy_cell(GroundEdits& g, const std::pair<int, int>& k) {
    if (!GROUND_TIDY) return;
    g.paint.erase(k);
    g.colour.erase(k);
    g.surf.erase(k);
    g.join.erase(k);
    g.free.erase(k);
    for (int s = 0; s < 4; s++) g.edges.erase({k.first, k.second, s});
    for (int a = 0; a <= 1; a++)
        for (int b = 0; b <= 1; b++) {
            const int i = k.first + a, j = k.second + b;
            bool used = false;
            for (int p = i - 1; p <= i && !used; p++)
                for (int q = j - 1; q <= j && !used; q++)
                    if ((p != k.first || q != k.second) && ground_is_cell(g, p, q)) used = true;
            if (!used) { g.raise.erase({i, j}); g.level.erase({i, j}); }
        }
}
// a cell removed by hand (Remove): true when it was there
// (a terrain shape's own cell too: it goes on the "unshape" list)
static inline bool ground_remove_cell(GroundEdits& g, const std::pair<int, int>& k) {
    const bool shp = ground_shape_cell(g, k);
    if (!g.cells.erase(k) && !shp) return false;
    if (shp) g.unshape.insert(k);
    g.back.erase(k);
    g.corner.erase(k);
    g.join.erase(k);
    g.free.erase(k);
    for (int s = 0; s < 4; s++) g.edges.erase({k.first, k.second, s});
    g.surf.erase(k);
    g.coarse.erase(k);
    ground_tidy_cell(g, k);
    return true;
}
// a cell placed (or placed again) as the Place option says: backdrop, or ground to drive on; true when it changed
static inline bool ground_place_cell(GroundEdits& g, const std::pair<int, int>& k) {
    if (!ground_is_cell(g, k.first, k.second)) ground_tidy_cell(g, k);
    bool ch = g.unshape.erase(k) > 0;                  // (a shape's own cell taken away: back)
    ch |= g.cells.insert(k).second;
    if (GROUND_PLACE_BACK) ch |= g.back.insert(k).second; else ch |= g.back.erase(k) > 0;
    return ch;
}
// the Ground tool's "Join to the road's edge" (Place, brush and Area; 2026-12-05, the user: "The stitching tool should
// be a switch that only affects the brush area ... Could the stitching tool instead make the polygons to attach to the
// side of the road?"). Only the cells in `area` (the brush's, the area's): along every road's verge edges (both sides,
// not in a jump, not raised over another road), a ray every 0.25 along the edge, out from 0.5 inside it while in the
// area: past any ground already at the edge, the cells of the gap before placed ground are placed (the cells the edge
// runs through among them; ground to drive on, or backdrop where the ground reached is backdrop); then every cell
// placed by hand in the area with a corner on a road is joined (ground_edits "join": Ground.build moves those corners
// onto the road's edge, ground_join_at; a joined cell all on a road is not drawn). Set GROUND_TIDY / GROUND_OWN first
// (ground_tidy_prep). Returns how many cells changed (placed or joined).
static inline int ground_join_cells(const Net& N, GroundEdits& g, const std::set<std::pair<int, int>>& area) {
    if (area.empty()) return 0;
    const float C = GROUND_CELL;
    auto cell = [&](float x, float z) { return std::pair<int, int>{(int)std::floor(x / C), (int)std::floor(z / C)}; };
    int ia = 1 << 30, ib = -(1 << 30), ja = 1 << 30, jb = -(1 << 30);
    for (auto& c : area) { ia = std::min(ia, c.first); ib = std::max(ib, c.first); ja = std::min(ja, c.second); jb = std::max(jb, c.second); }
    const float bx0 = ia * C, bx1 = (ib + 1) * C, bz0 = ja * C, bz1 = (jb + 1) * C;
    const bool back0 = GROUND_PLACE_BACK;
    int n = 0;
    auto rays = [&](const V3& P, const V3& Q, float ox, float oz) {   // (out of the edge P-Q, a ray every 0.25 along it)
        const float ex = Q.x - P.x, ez = Q.z - P.z, el = std::hypot(ex, ez);
        if (el < 1e-4f) return;
        const int m = std::max(1, (int)std::ceil(el / 0.25f));
        for (int q = 0; q <= m; q++) {
            const float t = (float)q / m, px = P.x + ex * t, pz = P.z + ez * t;
            std::vector<std::pair<int, int>> way;
            int found = -1;                                 // (-1 none, 0 ground to drive on, 1 backdrop)
            for (float o = -0.5f; o <= 400.0f; o += 0.25f) {
                const std::pair<int, int> k = cell(px + ox * o, pz + oz * o);
                if (!area.count(k)) break;
                if (ground_is_cell(g, k.first, k.second)) {
                    if (!way.empty()) { found = g.back.count(k) ? 1 : 0; break; }
                    continue;                               // (ground already at the edge: the gap, if any, is past it)
                }
                if (way.empty() || way.back() != k) way.push_back(k);
            }
            if (found < 0) continue;
            GROUND_PLACE_BACK = found == 1;
            for (auto& k : way) if (!ground_is_cell(g, k.first, k.second)) { ground_place_cell(g, k); n++; }
        }
    };
    for (const RoadN& A : N.R) {
        if (A.hidden || A.n < 2) continue;
        if (!A.closed) {                                    // an open road's two ends: out of the cross line (ground_join_at)
            for (int e : {0, A.n - 1}) {
                const int es = e == 0 ? 0 : A.segs - 1, in = e == 0 ? 1 : A.n - 2;
                if (A.gap[es] || ((size_t)e < A.raised.size() && A.raised[e])) continue;
                const float fx = A.c[in].x - A.c[e].x, fz = A.c[in].z - A.c[e].z, fl = std::hypot(fx, fz);
                const V3 P = A.at(e, 0, A.vg[e][0], A.rise[e][0] * VERGE_RISE), Q = A.at(e, 1, A.vg[e][1], A.rise[e][1] * VERGE_RISE);
                if (fl < 1e-4f || std::max(P.x, Q.x) < bx0 - 1 || std::min(P.x, Q.x) > bx1 + 1 || std::max(P.z, Q.z) < bz0 - 1 || std::min(P.z, Q.z) > bz1 + 1) continue;
                rays(P, Q, -fx / fl, -fz / fl);
            }
        }
        for (int i = 0; i < A.segs; i++) {
            if (A.gap[i]) continue;
            const int j = A.seg_end(i);
            if (((size_t)i < A.raised.size() && A.raised[i]) || ((size_t)j < A.raised.size() && A.raised[j])) continue;
            for (int s = 0; s < 2; s++) {
                const V3 P = A.at(i, s, A.vg[i][s]), Q = A.at(j, s, A.vg[j][s]);
                if (std::max(P.x, Q.x) < bx0 - 1 || std::min(P.x, Q.x) > bx1 + 1 || std::max(P.z, Q.z) < bz0 - 1 || std::min(P.z, Q.z) > bz1 + 1) continue;
                const float ex = Q.x - P.x, ez = Q.z - P.z, el = std::hypot(ex, ez);
                if (el < 1e-4f) continue;
                float ox = ez / el, oz = -ex / el;              // (out: across the edge, away from the road's middle)
                const float mx = (P.x + Q.x - A.c[i].x - A.c[j].x) * 0.5f, mz = (P.z + Q.z - A.c[i].z - A.c[j].z) * 0.5f;
                if (ox * mx + oz * mz < 0) { ox = -ox; oz = -oz; }
                rays(P, Q, ox, oz);
            }
        }
    }
    GROUND_PLACE_BACK = back0;
    std::map<std::pair<int, int>, int> st;                      // (per corner: ground_join_at)
    for (auto& k : area) {                                       // (a terrain shape's own cell joined becomes placed ground)
        if (!ground_is_cell(g, k.first, k.second) || g.join.count(k)) continue;
        bool on = false;
        for (int da = 0; da <= 1 && !on; da++)
            for (int db = 0; db <= 1 && !on; db++) {
                const std::pair<int, int> v{k.first + da, k.second + db};
                auto it = st.find(v);
                if (it == st.end()) { V3 p; it = st.emplace(v, ground_join_at(N, v.first * C, v.second * C, &p)).first; }
                on = it->second != 0;
            }
        if (on) { g.cells.insert(k); g.join.insert(k); n++; }
    }
    return n;
}
// the brush's cells for "Join to the road's edge": those whose middle is within the brush (as Place) and a cell more
static inline std::set<std::pair<int, int>> ground_brush_cells(float x, float z, float r) {
    const float C = GROUND_CELL, rr = std::max(r, C * 0.5f) + C * 0.75f;
    std::set<std::pair<int, int>> in;
    for (int i = (int)std::floor((x - rr) / C); i <= (int)std::floor((x + rr) / C); i++)
        for (int j = (int)std::floor((z - rr) / C); j <= (int)std::floor((z + rr) / C); j++)
            if (std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) <= rr) in.insert({i, j});
    return in;
}
static inline int ground_join_brush(const Net& N, GroundEdits& g, float x, float z, float r) {
    return ground_join_cells(N, g, ground_brush_cells(x, z, r));
}
// the Ground tool's Stitch mode (2026-12-05, user: "Can the stitching feature become it's own tool? It also needs way to
// unstitch as I'd like some geometry be slightly above a road so I can make a path go over the road"). Stitch: the
// brush's cells joined to the roads' edges (ground_join_cells: the gap filled, corners on a road moved onto its edge)
// and no longer free. Unstitch: the placed cells in the brush with a corner on a road's surface stop being joined and
// become free (ground_edits "free": never held under the road; at the verge's height to start with, to be raised over
// the road as one likes). Returns how many cells changed.
static inline int ground_stitch_brush(const Net& N, GroundEdits& g, float x, float z, float r, bool stitch) {
    const std::set<std::pair<int, int>> in = ground_brush_cells(x, z, r);
    int n = 0;
    if (stitch) {
        for (auto& k : in) n += (int)g.free.erase(k);
        return n + ground_join_cells(N, g, in);
    }
    const float C = GROUND_CELL;
    for (auto& k : in) {
        if (!ground_is_cell(g, k.first, k.second)) continue;
        bool on = false;
        for (int da = 0; da <= 1 && !on; da++)
            for (int db = 0; db <= 1 && !on; db++) on = !ground_off_roads(N, (k.first + da) * C, (k.second + db) * C);
        n += (int)g.join.erase(k);
        if (on) { g.cells.insert(k); n += (int)g.free.insert(k).second; }   // (a terrain shape's own cell: placed ground now)
    }
    return n;
}
// ---- painted paths (the Ground tool's Paths; project "ground_paths": trackbuild path_line / path_ribbon and testtrack
// path_faces do the same sums in doubles - keep them in sync)
static const double PATH_STEP = 2.0;
struct PathV { double x, z, u, v, a; };
// the centre line: a smooth curve through the points (Catmull-Rom, the ends doubled), each span cut into pieces about
// PATH_STEP long
static inline void path_line(const GroundPath& P, std::vector<std::array<double, 2>>& out) {
    out.clear();
    const int n = (int)P.pts.size();
    if (n < 2) return;
    out.push_back({P.pts[0][0], P.pts[0][1]});
    for (int i = 0; i < n - 1; i++) {
        const auto& p0 = P.pts[std::max(0, i - 1)]; const auto& p1 = P.pts[i]; const auto& p2 = P.pts[i + 1]; const auto& p3 = P.pts[std::min(n - 1, i + 2)];
        const int m = std::max(1, (int)std::ceil(std::hypot((double)p2[0] - p1[0], (double)p2[1] - p1[1]) / PATH_STEP - 1e-9));
        for (int k = 1; k <= m; k++) {
            const double t = (double)k / m, t2 = t * t, t3 = t2 * t;
            std::array<double, 2> q;
            for (int c = 0; c < 2; c++)
                q[c] = 0.5 * (2.0 * p1[c] + ((double)p2[c] - p0[c]) * t + (2.0 * p0[c] - 5.0 * p1[c] + 4.0 * p2[c] - p3[c]) * t2 +
                              (3.0 * p1[c] - p0[c] - 3.0 * p2[c] + p3[c]) * t3);
            out.push_back(q);
        }
    }
}
// the ribbon: triangles in x / z with u, v and alpha (trackbuild.path_ribbon): columns across at -1, -(1 - soft), 1 - soft,
// 1 of the half width (alpha 0 at the outer two when soft > 0), the ends fading over soft x the half width
static inline void path_ribbon(const GroundPath& P, std::vector<std::array<PathV, 3>>& tris) {
    tris.clear();
    std::vector<std::array<double, 2>> c; path_line(P, c);
    const int n = (int)c.size();
    if (n < 2) return;
    std::vector<double> s(n, 0.0);
    for (int k = 1; k < n; k++) s[k] = s[k - 1] + std::hypot(c[k][0] - c[k - 1][0], c[k][1] - c[k - 1][1]);
    const double S = s[n - 1], W = P.width, soft = P.soft, T = P.tile, TW = P.tile_ln ? P.tile : P.tile_w, half = W / 2, F = soft * half;
    std::vector<double> cols;
    if (soft <= 0) cols = {-1.0, 1.0}; else if (soft >= 1) cols = {-1.0, 0.0, 1.0}; else cols = {-1.0, -(1 - soft), 1 - soft, 1.0};
    const int nc = (int)cols.size();
    std::vector<PathV> rows((size_t)n * nc);
    for (int k = 0; k < n; k++) {
        const auto& a = c[std::max(0, k - 1)]; const auto& b = c[std::min(n - 1, k + 1)];
        const double tx = b[0] - a[0], tz = b[1] - a[1];
        double ln = std::hypot(tx, tz); if (ln == 0) ln = 1;
        const double lx = -tz / ln, lz = tx / ln;
        const double end = F > 0 ? std::max(0.0, std::min(std::min(1.0, s[k] / F), (S - s[k]) / F)) : 1.0;
        for (int j = 0; j < nc; j++) {
            const double t = cols[j];
            rows[(size_t)k * nc + j] = PathV{c[k][0] + lx * t * half, c[k][1] + lz * t * half, (t + 1) / 2 * W / TW, s[k] / T,
                                             (soft > 0 && std::fabs(t) >= 1.0 ? 0.0 : 1.0) * end};
            if (P.mv[0] != 0 || P.mv[1] != 0 || P.mv[2] != 0) {   // (its texture moved / turned: uv_move in doubles)
                PathV& r = rows[(size_t)k * nc + j]; const double a = P.mv[2] * 0.017453292519943295, cs = std::cos(a), sn = std::sin(a);
                const double u = r.u, v = r.v; r.u = cs * u - sn * v + P.mv[0]; r.v = sn * u + cs * v + P.mv[1];
            }
        }
    }
    for (int k = 0; k < n - 1; k++)
        for (int j = 0; j < nc - 1; j++) {
            const PathV &A = rows[(size_t)k * nc + j], &B = rows[(size_t)(k + 1) * nc + j], &C = rows[(size_t)(k + 1) * nc + j + 1], &D = rows[(size_t)k * nc + j + 1];
            tris.push_back({A, B, C}); tris.push_back({A, C, D});
        }
}
// how far (x, z) is from the path's centre line
static inline double path_dist(const std::vector<std::array<double, 2>>& c, double x, double z) {
    double best = 1e30;
    for (size_t k = 0; k + 1 < c.size(); k++) {
        const double ex = c[k + 1][0] - c[k][0], ez = c[k + 1][1] - c[k][1], l2 = ex * ex + ez * ez;
        const double t = l2 > 1e-12 ? std::clamp(((x - c[k][0]) * ex + (z - c[k][1]) * ez) / l2, 0.0, 1.0) : 0.0;
        best = std::min(best, std::hypot(c[k][0] + ex * t - x, c[k][1] + ez * t - z));
    }
    return best;
}
// a convex polygon (x, z) cut down to the triangle a b c (either winding; testtrack._clip_tri)
static inline void path_clip(std::vector<std::array<double, 2>>& poly, const double* a, const double* b, const double* c) {
    const double o = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    const double* E[3][2] = {{a, b}, {b, c}, {c, a}};
    std::vector<std::array<double, 2>> out; std::vector<double> f;
    for (auto& e : E) {
        if (poly.empty()) return;
        const double ex = e[1][0] - e[0][0], ez = e[1][1] - e[0][1];
        f.resize(poly.size());
        for (size_t k = 0; k < poly.size(); k++) f[k] = o * (ex * (poly[k][1] - e[0][1]) - ez * (poly[k][0] - e[0][0]));
        out.clear();
        for (size_t k = 0; k < poly.size(); k++) {
            const size_t w = (k + 1) % poly.size();
            if (f[k] >= 0) out.push_back(poly[k]);
            if ((f[k] >= 0) != (f[w] >= 0)) { const double t = f[k] / (f[k] - f[w]); out.push_back({poly[k][0] + (poly[w][0] - poly[k][0]) * t, poly[k][1] + (poly[w][1] - poly[k][1]) * t}); }
        }
        poly = out;
    }
}
static inline bool path_bary(const double* p, const double* a, const double* b, const double* c, double* w) {
    const double d = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    if (std::fabs(d) < 1e-12) return false;
    w[1] = ((p[0] - a[0]) * (c[1] - a[1]) - (p[1] - a[1]) * (c[0] - a[0])) / d;
    w[2] = ((b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])) / d;
    w[0] = 1 - w[1] - w[2];
    return true;
}
// the ribbon's parts over one ground triangle g (3 points), on its plane, wound as it is (testtrack.path_faces): emit(3
// points, 3 (u, v), 3 alphas, 3 weights of g's corners) per triangle; cand: the ribbon's triangles that may touch it
template <class Emit>
static inline void path_lay(const std::vector<std::array<PathV, 3>>& rb, const std::vector<int>& cand, const V3* g, Emit emit) {
    const double G2[3][2] = {{g[0].x, g[0].z}, {g[1].x, g[1].z}, {g[2].x, g[2].z}};
    const double og = (G2[1][0] - G2[0][0]) * (G2[2][1] - G2[0][1]) - (G2[1][1] - G2[0][1]) * (G2[2][0] - G2[0][0]);
    if (std::fabs(og) < 1e-9) return;
    std::vector<std::array<double, 2>> poly;
    struct Out { V3 p; float u, v, a; double w[3]; };
    std::vector<Out> vs;
    for (int n : cand) {
        const auto& r = rb[n];
        const double R2[3][2] = {{r[0].x, r[0].z}, {r[1].x, r[1].z}, {r[2].x, r[2].z}};
        poly = {{G2[0][0], G2[0][1]}, {G2[1][0], G2[1][1]}, {G2[2][0], G2[2][1]}};
        path_clip(poly, R2[0], R2[1], R2[2]);
        if (poly.size() < 3) continue;
        vs.clear(); bool ok = true;
        for (auto& p : poly) {
            double wg[3], wr[3];
            if (!path_bary(p.data(), G2[0], G2[1], G2[2], wg) || !path_bary(p.data(), R2[0], R2[1], R2[2], wr)) { ok = false; break; }
            Out o; o.p = V3{(float)p[0], (float)(wg[0] * g[0].y + wg[1] * g[1].y + wg[2] * g[2].y), (float)p[1]};
            o.u = (float)(wr[0] * r[0].u + wr[1] * r[1].u + wr[2] * r[2].u); o.v = (float)(wr[0] * r[0].v + wr[1] * r[1].v + wr[2] * r[2].v);
            o.a = (float)(wr[0] * r[0].a + wr[1] * r[1].a + wr[2] * r[2].a);
            for (int k = 0; k < 3; k++) o.w[k] = wg[k];
            vs.push_back(o);
        }
        if (!ok) continue;
        for (size_t k = 1; k + 1 < vs.size(); k++) {
            const Out *t0 = &vs[0], *t1 = &vs[k], *t2 = &vs[k + 1];
            const double o = ((double)t1->p.x - t0->p.x) * ((double)t2->p.z - t0->p.z) - ((double)t1->p.z - t0->p.z) * ((double)t2->p.x - t0->p.x);
            if (std::fabs(o) < 1e-9) continue;
            if (o < 0) std::swap(t1, t2);                // (wound as the game's ground: testtrack.path_faces)
            const V3 P[3] = {t0->p, t1->p, t2->p};
            const float UV[3][2] = {{t0->u, t0->v}, {t1->u, t1->v}, {t2->u, t2->v}}, A[3] = {t0->a, t1->a, t2->a};
            const double* W[3] = {t0->w, t1->w, t2->w};
            emit(P, UV, A, W);
        }
    }
}
// the ribbon's triangles in an x / z grid of PATH_GRID cells (path_lay's cand)
static const double PATH_GRID = 8.0;
static inline void path_grid(const std::vector<std::array<PathV, 3>>& rb, std::map<std::pair<int, int>, std::vector<int>>& grid) {
    grid.clear();
    for (int n = 0; n < (int)rb.size(); n++) {
        double x0 = 1e30, x1 = -1e30, z0 = 1e30, z1 = -1e30;
        for (auto& v : rb[n]) { x0 = std::min(x0, v.x); x1 = std::max(x1, v.x); z0 = std::min(z0, v.z); z1 = std::max(z1, v.z); }
        for (int i = (int)std::floor(x0 / PATH_GRID); i <= (int)std::floor(x1 / PATH_GRID); i++)
            for (int j = (int)std::floor(z0 / PATH_GRID); j <= (int)std::floor(z1 / PATH_GRID); j++) grid[{i, j}].push_back(n);
    }
}
// the Texture brush / Area paint's paint_k for the colour layer (GroundEdits.colour): PAINT_COLOUR + the colour's index; a
// colour of opacity 0 takes the layer off
static const int PAINT_COLOUR = 1 << 20;
static inline bool ground_colour_cell(GroundEdits& g, const std::pair<int, int>& k, int c) {
    if (c < 0 || c >= (int)g.colours.size() || g.colours[c].a == 0) return g.colour.erase(k) > 0;
    auto it = g.colour.find(k);
    if (it != g.colour.end() && it->second == c) return false;
    g.colour[k] = c; return true;
}
enum GroundBrush { GB_RAISE, GB_LOWER, GB_FLATTEN, GB_SMOOTH, GB_PAINT, GB_ERASE, GB_PLACE, GB_REMOVE, GB_ROUGHEN, GB_PATH, GB_RAMP,
                   GB_STITCH, GB_UNSTITCH,        // (the Stitch mode's two: ground_stitch_brush, not ground_brush)
                   GB_SCENERY, GB_SURFACE,        // (2026-12-08: Scenery - placed cells made backdrop, paint_k 1 / 0 (Alt) back to
                                                  // driven ground; Surface - paint_k the surface code, -1 (Alt) the default again)
                   GB_GRID,                       // (2026-12-09: Grid size - paint_k the group's k, 1 the Ground grid's own)
                   GB_CORNER };                   // (2026-12-10: Cut corners - paint_k 1 cut, 0 (Alt) square)                     // (2026-12-09: Grid size - paint_k the group's k, 1 the Ground grid's own)
static inline void ground_regrid(GroundEdits& g, float from, float to);
// a placed cell's square: its ground group's block (k cells across), else the cell itself (k 1)
static inline void ground_square_of(const GroundEdits& g, int i, int j, int* bi, int* bj, int* k) {
    auto it = g.coarse.find({i, j});
    *k = it == g.coarse.end() || it->second < 2 ? 1 : it->second;
    *bi = (int)std::floor((double)i / *k) * *k; *bj = (int)std::floor((double)j / *k) * *k;
}
static inline bool ground_set_block(GroundEdits& g, std::pair<int, int> c, int k);
// Place at the Grid size: square (I, J) of k cells across; where any of it is new ground the whole square becomes a
// group of k (cells already there in it take its size too). Returns the cells placed
static inline int ground_place_square(GroundEdits& g, int I, int J, int k) {
    int n = 0;
    for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n += g.cells.count({I * k + a, J * k + b}) ? 0 : (int)ground_place_cell(g, {I * k + a, J * k + b});
    if (n && k > 1) ground_set_block(g, {I * k, J * k}, k);
    return n;
}
// Remove a square (bi, bj) of k cells across: its cells removed. Returns the cells removed
static inline int ground_remove_square(GroundEdits& g, int bi, int bj, int k) {
    int n = 0;
    for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n += (int)ground_remove_cell(g, {bi + a, bj + b});
    return n;
}
// the ground's base grid (the track's "ground_cell", no longer picked by hand: 2026-12-09, user: "remove the Ground
// Grid option and Instead have an option to select the Grid size when placing ground") follows the sizes in use. Finer:
// every placed cell keeps its size (its group's k times the ratio; a cell in none: a group of the ratio)
static inline void ground_base_finer(GroundEdits& g, float from, float to) {
    if (to >= from) return;
    const int r = (int)std::lround(from / to);
    const std::set<std::pair<int, int>> cells = g.cells;
    const std::map<std::pair<int, int>, int> old = g.coarse;
    ground_regrid(g, from, to);
    for (auto& c : cells)
        if (!old.count(c) && r >= 2)
            for (int a = 0; a < r; a++) for (int b = 0; b < r; b++) g.coarse[{c.first * r + a, c.second * r + b}] = r;
}
// coarser: as far as every cell (all: by hand and the terrain shapes' own) is in a group of m or more whose block of m
// is all placed - the base m times coarser, nothing changes shape. Returns the base
static inline float ground_base_fit(GroundEdits& g, const std::set<std::pair<int, int>>& all, float base) {
    for (auto it = g.coarse.begin(); it != g.coarse.end();) it = g.cells.count(it->first) ? std::next(it) : g.coarse.erase(it);
    auto fd = [](int x, int k) { return (int)std::floor((double)x / k) * k; };
    for (int m : {4, 2}) {
        if (base * m > 20.01f || all.empty()) continue;
        bool ok = true;
        for (auto& c : all) {
            auto it = g.coarse.find(c);
            if (it == g.coarse.end() || it->second < m || it->second % m) { ok = false; break; }
            const int bi = fd(c.first, m), bj = fd(c.second, m);
            for (int a = 0; a < m && ok; a++) for (int b = 0; b < m && ok; b++) ok = all.count({bi + a, bj + b}) > 0;
            if (!ok) break;
        }
        if (ok) { ground_regrid(g, base, base * m); return base * m; }
    }
    return base;
}
// the Grid size brush / area: cell c's block of k made a ground group (k 1: its block back to the Ground grid). Inside a
// coarser block a finer k splits that whole block into blocks of k; true when it changed
static inline bool ground_set_block(GroundEdits& g, std::pair<int, int> c, int k) {
    auto fd = [](int x, int k) { return (int)std::floor((double)x / k) * k; };
    if (k != 1 && k != 2 && k != 4) return false;
    if (k > 1 && k * GROUND_CELL > 20.01f) return false;   // (squares up to 20 across)
    bool ch = false;
    auto it = g.coarse.find(c);
    const int old = it == g.coarse.end() ? 0 : it->second;
    if (old > 1 && old != k) {                             // (its old block: back to the Ground grid, or split into blocks of k)
        const int bi = fd(c.first, old), bj = fd(c.second, old);
        for (int a = 0; a < old; a++)
            for (int b = 0; b < old; b++) {
                if (k > 1 && k < old) { auto& v = g.coarse[{bi + a, bj + b}]; ch |= v != k; v = k; }
                else ch |= g.coarse.erase({bi + a, bj + b}) > 0;
            }
    }
    if (k > 1) {
        const int bi = fd(c.first, k), bj = fd(c.second, k);
        for (int a = 0; a < k; a++)
            for (int b = 0; b < k; b++) {
                const std::pair<int, int> q{bi + a, bj + b};
                auto o = g.coarse.find(q);
                if (o != g.coarse.end() && o->second > 1 && o->second < k) {   // (a smaller block inside it: all of that block)
                    const int si = fd(q.first, o->second), sj = fd(q.second, o->second), ks = o->second;
                    for (int p = 0; p < ks; p++) for (int r = 0; r < ks; r++) g.coarse[{si + p, sj + r}] = k;
                }
                auto& v = g.coarse[q]; ch |= v != k; v = k;
            }
    }
    return ch;
}
// a brush's pull d from its middle (radius r): 1 at the middle, 0 at the edge; hard 0: soft all the way (as it always
// was), 1: full strength nearly to the edge
static inline float brush_w(float d, float r, float hard) {
    const double f = 1.0 - 0.85 * std::clamp(hard, 0.0f, 1.0f);
    return (float)gnd::smooth((1.0 - d / r) / f);
}
// the Roughen brush's bumps: about -0.75 .. 0.75, the same at a spot every time (strokes add up evenly)
static inline double ground_rough(double x, double z, double size) {
    size = std::max(4.0, size);
    return (gnd::vnoise(x, z, size, 31) - 0.5) + 0.5 * (gnd::vnoise(x, z, size / 2.3, 32) - 0.5);
}
static inline bool ground_brush(const Ground& G, GroundEdits& g, int kind, float x, float z, float r, float speed, float dt,
                                float target, int paint_k, float hard = 0, float bump = 30) {
    const float C = GROUND_CELL;
    if (kind == GB_PLACE) {                               // ground placed by hand: the squares (paint_k cells across, the
        bool changed = false;                             // Grid size) whose middle is under the brush
        const int k = std::max(1, paint_k);
        const float S = C * k, rr = std::max(r, S * 0.5f);   // (a brush smaller than a square still places the one under it)
        std::vector<std::pair<int, int>> fresh;           // (the cells placed now)
        for (int I = (int)std::floor((x - rr) / S); I <= (int)std::floor((x + rr) / S); I++)
            for (int J = (int)std::floor((z - rr) / S); J <= (int)std::floor((z + rr) / S); J++) {
                const bool in = std::hypot((I + 0.5f) * S - x, (J + 0.5f) * S - z) <= rr ||
                                ((int)std::floor(x / S) == I && (int)std::floor(z / S) == J);
                if (!in) continue;
                std::vector<std::pair<int, int>> was;
                for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) if (!g.cells.count({I * k + a, J * k + b})) was.push_back({I * k + a, J * k + b});
                if (ground_place_square(g, I, J, k) > 0) { changed = true; for (auto& c : was) if (g.cells.count(c)) fresh.push_back(c); }
            }
        // (new ground beside ground already there: its new corners at that ground's height - the near corners weighed
        //  more - not the natural ground's, which can be far lower; user 2026-12-10: "new ground should roughly be placed
        //  on the same height as the neighboring ground". Off with "New ground at the roads' height"; set as level edits,
        //  so the export makes the same)
        if (!fresh.empty() && !G.road_level) {
            std::set<std::pair<int, int>> fs(fresh.begin(), fresh.end());
            auto old_cell = [&](int i, int j) { return g.cells.count({i, j}) && !fs.count({i, j}); };
            auto old_vert = [&](int i, int j) { return old_cell(i - 1, j - 1) || old_cell(i, j - 1) || old_cell(i - 1, j) || old_cell(i, j); };
            auto vert_y = [&](int i, int j, float* y) {   // (a corner of the ground already there: as drawn, or its level edit)
                if (auto it = g.level.find({i, j}); it != g.level.end()) { *y = it->second; return true; }
                const int a = i - G.i0, b = j - G.j0;
                if (G.B.empty() || a < 0 || b < 0 || a > G.nx || b > G.nz) return false;
                *y = std::min(G.edited(a, b, g), G.cap.empty() ? 1e30f : G.cap[G.vi(a, b)]); return true;
            };
            // (in rings out from that ground: a corner takes the corners near it already set, so a wide square comes out
            //  level with it all the way across)
            const int R = 3; std::set<std::pair<int, int>> todo, src;
            for (auto& c : fresh) for (int q = 0; q < 4; q++) {
                const std::pair<int, int> v{c.first + (q & 1), c.second + (q >> 1)};
                if (!old_vert(v.first, v.second) && !g.level.count(v) && !g.raise.count(v)) todo.insert(v);
            }
            std::map<std::pair<int, int>, float> set_y;
            for (int pass = 0; pass < 64 && !todo.empty(); pass++) {
                std::vector<std::pair<std::pair<int, int>, float>> now;
                for (auto& v : todo) {
                    double sw = 0, sy = 0;
                    for (int di = -R; di <= R; di++) for (int dj = -R; dj <= R; dj++) {
                        if (!di && !dj) continue;
                        const std::pair<int, int> u{v.first + di, v.second + dj}; float y;
                        if (auto it = set_y.find(u); it != set_y.end()) y = it->second;
                        else if (!old_vert(u.first, u.second) || !vert_y(u.first, u.second, &y)) continue;
                        const double w = 1.0 / (di * di + dj * dj); sw += w; sy += w * y;
                    }
                    if (sw > 0) now.push_back({v, (float)(sy / sw)});
                }
                if (now.empty()) break;                       // (no ground near: the natural ground's height)
                for (auto& [v, ty] : now) { set_y[v] = ty; todo.erase(v); }
            }
            for (auto& [v, ty] : set_y) {
                const int a = v.first - G.i0, b = v.second - G.j0;
                const bool in = !G.B.empty() && a >= 0 && b >= 0 && a <= G.nx && b <= G.nz;
                if (in && std::fabs(G.B[G.vi(a, b)] - ty) < 0.5f) continue;   // (as made already)
                g.level[v] = ty;
            }
        }
        return changed;
    }
    if (kind == GB_REMOVE) {                              // the cells whose middle is under the brush; a bigger square (a
        bool changed = false;                             // ground group's block): when its middle is under it, all of it
        const float rr = std::max(r, C * 0.5f);
        for (int i = (int)std::floor((x - rr) / C); i <= (int)std::floor((x + rr) / C); i++)
            for (int j = (int)std::floor((z - rr) / C); j <= (int)std::floor((z + rr) / C); j++) {
                if (!ground_is_cell(g, i, j)) continue;
                int bi, bj, k; ground_square_of(g, i, j, &bi, &bj, &k);
                const bool in = std::hypot((bi + k * 0.5f) * C - x, (bj + k * 0.5f) * C - z) <= rr ||
                                ((int)std::floor(x / C) == i && (int)std::floor(z / C) == j);
                if (in) changed |= ground_remove_square(g, bi, bj, k) > 0;
            }
        return changed;
    }
    if (kind == GB_GRID) {                                // ground groups: the blocks of the cells under the brush
        bool changed = false;
        const float rr = std::max(r, C * 0.5f);
        for (int i = (int)std::floor((x - rr) / C); i <= (int)std::floor((x + rr) / C); i++)
            for (int j = (int)std::floor((z - rr) / C); j <= (int)std::floor((z + rr) / C); j++) {
                const bool in = std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) <= rr ||
                                ((int)std::floor(x / C) == i && (int)std::floor(z / C) == j);
                if (in && g.cells.count({i, j})) changed |= ground_set_block(g, {i, j}, paint_k);
            }
        return changed;
    }
    if (kind == GB_CORNER) {                              // placed cells' outside corners cut (paint_k 1) or kept square (0)
        bool changed = false;
        const float rr = std::max(r, C * 0.5f);
        for (int i = (int)std::floor((x - rr) / C); i <= (int)std::floor((x + rr) / C); i++)
            for (int j = (int)std::floor((z - rr) / C); j <= (int)std::floor((z + rr) / C); j++) {
                const bool in = std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) <= rr ||
                                ((int)std::floor(x / C) == i && (int)std::floor(z / C) == j);
                if (!in || !ground_is_cell(g, i, j)) continue;   // (a terrain shape's own ground too: user 2026-12-11, "Cut
                auto it = g.corner.find({i, j});                 //  corners brush doesn't work on put down ground shapes")
                if (it == g.corner.end() || it->second != (char)(paint_k ? 1 : 0)) { g.corner[{i, j}] = paint_k ? 1 : 0; changed = true; }
            }
        return changed;
    }
    if (kind == GB_SCENERY) {                             // placed cells made scenery (seen, no collision) or driven ground again
        bool changed = false;
        const float rr = std::max(r, C * 0.5f);
        for (int i = (int)std::floor((x - rr) / C); i <= (int)std::floor((x + rr) / C); i++)
            for (int j = (int)std::floor((z - rr) / C); j <= (int)std::floor((z + rr) / C); j++) {
                const bool in = std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) <= rr ||
                                ((int)std::floor(x / C) == i && (int)std::floor(z / C) == j);
                if (!in || !g.cells.count({i, j})) continue;
                if (paint_k) changed |= g.back.insert({i, j}).second; else changed |= g.back.erase({i, j}) > 0;
            }
        return changed;
    }
    if (!G.on || G.B.empty()) return false;
    const int ia = (int)std::floor((x - r) / C), ib = (int)std::ceil((x + r) / C), ja = (int)std::floor((z - r) / C), jb = (int)std::ceil((z + r) / C);
    bool changed = false;
    if (kind == GB_SURFACE) {                             // the cells' surface: how karts drive on them
        for (int i = ia; i <= ib; i++)
            for (int j = ja; j <= jb; j++) {
                if (std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) > r) continue;
                if (paint_k < 0) { changed |= g.surf.erase({i, j}) > 0; continue; }
                if (!G.inside(i, j) || !G.inside(i + 1, j + 1) || !G.cell_shown(i - G.i0, j - G.j0)) continue;
                auto it = g.surf.find({i, j});
                if (it == g.surf.end() || it->second != paint_k) { g.surf[{i, j}] = paint_k; changed = true; }
            }
        return changed;
    }
    if (kind == GB_PAINT || kind == GB_ERASE)
        for (int i = ia; i <= ib; i++)
            for (int j = ja; j <= jb; j++) {
                if (std::hypot((i + 0.5f) * C - x, (j + 0.5f) * C - z) > r) continue;
                if (kind == GB_PAINT && (!G.inside(i, j) || !G.inside(i + 1, j + 1) || !G.cell_shown(i - G.i0, j - G.j0))) continue;   // (under a road: never seen)
                if (kind == GB_PAINT && paint_k >= PAINT_COLOUR) changed |= ground_colour_cell(g, {i, j}, paint_k - PAINT_COLOUR);   // (the colour layer)
                else if (kind == GB_PAINT) { auto& v = g.paint[{i, j}]; if (!(g.paint.count({i, j}) && v == paint_k)) changed = true; v = paint_k; }
                else { changed |= g.paint.erase({i, j}) > 0; changed |= g.surf.erase({i, j}) > 0; changed |= g.colour.erase({i, j}) > 0; }
            }
    if (kind == GB_PAINT) return changed;
    std::vector<std::pair<std::pair<int, int>, float>> set_level, set_raise;
    for (int i = ia; i <= ib; i++)
        for (int j = ja; j <= jb; j++) {
            if (!G.inside(i, j)) continue;
            const int a = i - G.i0, b = j - G.j0;
            if (G.held(G.vi(a, b)) || (G.placed && !G.has[G.vi(a, b)])) continue;
            const float d = std::hypot(i * C - x, j * C - z);
            if (d > r) continue;
            const std::pair<int, int> k{i, j};
            if (kind == GB_ERASE) { changed |= g.raise.erase(k) > 0; changed |= g.level.erase(k) > 0; continue; }
            const float w = brush_w(d, r, hard), base = G.B[G.vi(a, b)], cur = G.edited(a, b, g);
            const bool lv = g.level.count(k) > 0;
            float nv = cur;
            if (kind == GB_RAISE || kind == GB_LOWER) nv = cur + (kind == GB_RAISE ? 1 : -1) * speed * w * dt;
            else if (kind == GB_ROUGHEN) nv = cur + (float)ground_rough(i * C, j * C, bump) * speed * 0.5f * w * dt;
            else if (kind == GB_FLATTEN) nv = cur + (target - cur) * std::min(1.0f, w * dt * 6.0f);
            else if (kind == GB_SMOOTH) {
                float sum = 0; int n = 0;
                for (auto [di, dj] : {std::pair<int, int>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
                    if (G.inside(i + di, j + dj)) { sum += G.edited(a + di, b + dj, g); n++; }
                if (n) nv = cur + (sum / n - cur) * std::min(1.0f, w * dt * 5.0f);
            }
            nv = std::clamp(nv, base - gnd::EDIT_MAX, base + gnd::EDIT_MAX);
            if (std::fabs(nv - cur) < 1e-4f) continue;
            if (kind == GB_FLATTEN || lv) set_level.push_back({k, nv});
            else set_raise.push_back({k, nv - base});
        }
    for (auto& [k, v] : set_level) { g.level[k] = v; g.raise.erase(k); changed = true; }
    for (auto& [k, v] : set_raise) { if (std::fabs(v) < 0.01f) g.raise.erase(k); else g.raise[k] = v; changed = true; }
    return changed;
}

// the ground's height with the edits g at (x, z) (bilinear between the vertices, as shown); false off the ground
static inline bool ground_edited_at(const Ground& G, const GroundEdits& g, float x, float z, float* y) {
    if (!G.on || G.B.empty()) return false;
    const float fx = (x - G.x0) / GROUND_CELL, fz = (z - G.z0) / GROUND_CELL;
    if (fx < 0 || fz < 0 || fx > G.nx || fz > G.nz) return false;
    const int a = std::min(G.nx - 1, (int)fx), b = std::min(G.nz - 1, (int)fz);
    if (!G.cell_placed(a, b)) return false;
    const float tx = fx - a, tz = fz - b;
    auto h = [&](int p, int q) { return std::min(G.edited(p, q, g), G.cap[G.vi(p, q)]); };
    *y = h(a, b) * (1 - tx) * (1 - tz) + h(a + 1, b) * tx * (1 - tz) + h(a, b + 1) * (1 - tx) * tz + h(a + 1, b + 1) * tx * tz;
    return true;
}
// the ground as made at a spot with no ground yet (no road near: the natural ground and the terrain shapes)
// (with "ground_road_level": the nearest road's height, as build makes it beyond the verge, without the verge's rise
// and a banked road's tilt)
static inline float ground_fresh(const Ground& G, const std::vector<TerrainEval>& sh, float x, float z) {
    if (G.road_level && !G.S.empty()) {
        float d, h, hw; int last; G.nearest(x, z, &d, &h, &hw, &last);
        if (d < 1e5f) return (float)((d < G.V + 10 && !(last >= 0 && G.S[last].raised) ? std::max(hw, h) : hw) + terrain_dy(sh, x, z));
    }
    return (float)(gnd::natural(x, z, 0.0) + terrain_dy(sh, x, z));
}
static inline float seg_dist(float x, float z, float ax, float az, float bx, float bz, float* t) {
    const float sx = bx - ax, sz = bz - az, l2 = sx * sx + sz * sz;
    *t = l2 > 1e-6f ? std::clamp(((x - ax) * sx + (z - az) * sz) / l2, 0.0f, 1.0f) : 0.0f;
    return std::hypot(x - (ax + sx * *t), z - (az + sz * *t));
}
// a strip of ground from A to B, level from side to side (the Path brush's steps, the Ramp): every vertex within r of
// the line is pulled to the line's height there (from A's to B's), fully within the strip's core and less out to r
// (hard 0: the core is 60 % of r; 1: 95 %). The heights it works from are those of `before` (the edits as the stroke
// began), and dmin keeps how near the stroke has come to each vertex so far: the nearest part of the stroke decides
// its height (a vertex ahead of the stroke is pulled by the stroke's end at first, then by the part that passes it),
// so a stroke of many strips comes out the same however many steps it took. A vertex with no ground yet (ground
// being laid) starts from the ground as made. Level edits.
static inline float strip_core(float r, float hard) { return r * (0.6f + 0.35f * std::clamp(hard, 0.0f, 1.0f)); }
static inline bool ground_strip(const Ground& G, GroundEdits& g, const GroundEdits& before, std::map<std::pair<int, int>, float>& dmin,
                                const std::vector<TerrainEval>& sh, float ax, float az, float ah, float bx, float bz, float bh, float r, float hard, bool fresh) {
    const float C = GROUND_CELL, core = strip_core(r, hard);
    bool changed = false;
    const bool have = G.on && !G.B.empty();
    for (int i = (int)std::floor((std::min(ax, bx) - r) / C); i <= (int)std::ceil((std::max(ax, bx) + r) / C); i++)
        for (int j = (int)std::floor((std::min(az, bz) - r) / C); j <= (int)std::ceil((std::max(az, bz) + r) / C); j++) {
            const float x = i * C, z = j * C;
            float t; const float d = seg_dist(x, z, ax, az, bx, bz, &t);
            if (d >= r) continue;
            const float w = d <= core ? 1.0f : (float)gnd::smooth((r - d) / std::max(1e-3f, r - core));
            const std::pair<int, int> k{i, j};
            const int a = i - G.i0, b = j - G.j0;
            float orig, lo = -1e9f, hi = 1e9f;
            if (have && G.inside(i, j) && (!G.placed || G.has[G.vi(a, b)])) {
                if (G.held(G.vi(a, b))) continue;                 // (under a road: the ground stays under it)
                orig = G.edited(a, b, before); lo = G.B[G.vi(a, b)] - gnd::EDIT_MAX; hi = G.B[G.vi(a, b)] + gnd::EDIT_MAX;
            } else if (fresh) orig = ground_fresh(G, sh, x, z);
            else continue;
            auto it = dmin.find(k);
            if (it != dmin.end() && it->second <= d) continue;    // (a part of the stroke as near had it already)
            dmin[k] = d;
            const float nv = std::clamp(orig + (ah + (bh - ah) * t - orig) * w, lo, hi);
            auto lv = g.level.find(k);
            if (lv != g.level.end() && std::fabs(lv->second - nv) < 1e-4f) continue;
            g.level[k] = nv; g.raise.erase(k); changed = true;
        }
    return changed;
}
// the cells along a strip: laid (their middle within r of the line) and / or painted (within paint_r)
static inline bool ground_strip_cells(const Ground& G, GroundEdits& g, float ax, float az, float bx, float bz, float r, bool lay, int paint_k, float paint_r) {
    const float C = GROUND_CELL;
    bool changed = false;
    for (int i = (int)std::floor((std::min(ax, bx) - r) / C); i <= (int)std::floor((std::max(ax, bx) + r) / C); i++)
        for (int j = (int)std::floor((std::min(az, bz) - r) / C); j <= (int)std::floor((std::max(az, bz) + r) / C); j++) {
            float t; const float d = seg_dist((i + 0.5f) * C, (j + 0.5f) * C, ax, az, bx, bz, &t);
            const std::pair<int, int> k{i, j};
            if (lay && d <= r) { changed |= g.cells.insert(k).second; changed |= g.back.erase(k) > 0; }   // (a path is driven on)
            if (paint_k >= 0 && d <= paint_r) {
                const bool there = g.cells.count(k) || (G.on && !G.B.empty() && G.inside(i, j) && G.inside(i + 1, j + 1) && G.cell_shown(i - G.i0, j - G.j0));
                if (!there) continue;
                auto it = g.paint.find(k);
                if (it == g.paint.end() || it->second != paint_k) { g.paint[k] = paint_k; changed = true; }
            }
        }
    return changed;
}
// the Path brush: dragged along where racers should drive, it makes the ground level from side to side and keeps
// the slope along the way: each step lays a strip from the last spot to this one, at the ground's own height along
// the way (as the stroke began, evened out over about the brush's radius ahead and behind)
struct PathStroke {
    bool has = false; float x = 0, z = 0, h = 0;          // the last step: where, and the path's height there
    GroundEdits before;                                    // the edits as the stroke began
    std::map<std::pair<int, int>, float> dmin;             // how near the stroke has come to each vertex
    void begin(const GroundEdits& g) { has = false; before = g; dmin.clear(); }
};
static inline bool ground_path(const Ground& G, GroundEdits& g, PathStroke& S, const std::vector<TerrainEval>& sh, float x, float z, float r,
                               float hard, bool lay, int paint_k) {
    const float C = GROUND_CELL;
    auto h0 = [&](float px, float pz) { float y; return ground_edited_at(G, S.before, px, pz, &y) ? y : ground_fresh(G, sh, px, pz); };
    if (!S.has) {
        S.has = true; S.x = x; S.z = z; S.h = h0(x, z);
        bool ch = ground_strip_cells(G, g, x, z, x, z, r, lay, paint_k, strip_core(r, hard));
        return ground_strip(G, g, S.before, S.dmin, sh, x, z, S.h, x, z, S.h, r, hard, lay) || ch;
    }
    const float moved = std::hypot(x - S.x, z - S.z);
    if (moved < std::max(1.0f, C * 0.25f)) return false;
    const float ux = (x - S.x) / moved, uz = (z - S.z) / moved, L = std::max(r, 2 * C) * 0.5f;
    float sum = 0;
    for (int q = -2; q <= 2; q++) sum += h0(x + ux * L * q * 0.5f, z + uz * L * q * 0.5f);   // (even ahead and behind: a steady slope stays)
    const float nh = sum / 5;
    bool ch = ground_strip_cells(G, g, S.x, S.z, x, z, r, lay, paint_k, strip_core(r, hard));
    ch = ground_strip(G, g, S.before, S.dmin, sh, S.x, S.z, S.h, x, z, nh, r, hard, lay) || ch;
    S.x = x; S.z = z; S.h = nh;
    return ch;
}
// the Ramp: an even slope from A to B (the ground's heights there), level from side to side, r to each side
static inline bool ground_ramp(const Ground& G, GroundEdits& g, const std::vector<TerrainEval>& sh, float ax, float az, float bx, float bz, float r,
                               float hard, bool lay, int paint_k) {
    auto h0 = [&](float px, float pz) { float y; return ground_edited_at(G, g, px, pz, &y) ? y : ground_fresh(G, sh, px, pz); };
    const float ah = h0(ax, az), bh = h0(bx, bz);
    const GroundEdits before = g;
    std::map<std::pair<int, int>, float> dmin;
    bool ch = ground_strip_cells(G, g, ax, az, bx, bz, r, lay, paint_k, strip_core(r, hard));
    return ground_strip(G, g, before, dmin, sh, ax, az, ah, bx, bz, bh, r, hard, lay) || ch;
}

// the Ground tool's areas: a rectangle (two opposite corners), a circle (its middle, a point on its edge) or an
// outline (3 or more points); what is done inside one: ground placed / removed (the cells whose middle is inside),
// the ground brought to one height (the vertices inside), painted, or its edits taken away
enum { GA_RECT, GA_CIRCLE, GA_OUTLINE };
enum { GA_PLACE, GA_REMOVE, GA_FLATTEN, GA_PAINT, GA_ERASE, GA_SCENERY, GA_SURFACE, GA_GRID };   // (Grid: paint_k the k)   // (Scenery: paint_k 1 makes scenery, 0 driven
                                                                                         // ground; Surface: paint_k the code, -1 none)
// ang: a rectangle's turn (radians; its sides along (cos, sin) and (-sin, cos)): the camera's as it was drawn, so it
// lies square to the view (2026-12-09, user: "Area ground tool rectangle outlines should be rotated with the camera")
struct GroundArea { int shape = GA_RECT; std::vector<std::pair<float, float>> p; float ang = 0; };
// a rectangle's four corners (p[0], along its first side, p[1], along its second)
static inline void area_rect_corners(const GroundArea& A, std::pair<float, float> c[4]) {
    const float cs = std::cos(A.ang), sn = std::sin(A.ang), dx = A.p[1].first - A.p[0].first, dz = A.p[1].second - A.p[0].second;
    const float u = dx * cs + dz * sn;                   // (along the first side)
    c[0] = A.p[0]; c[1] = {A.p[0].first + u * cs, A.p[0].second + u * sn}; c[2] = A.p[1]; c[3] = {A.p[1].first - u * cs, A.p[1].second - u * sn};
}
static inline bool area_ready(const GroundArea& A) { return A.shape == GA_OUTLINE ? A.p.size() >= 3 : A.p.size() >= 2; }
static inline bool area_inside(const GroundArea& A, float x, float z) {
    if (!area_ready(A)) return false;
    if (A.shape == GA_RECT) {
        const float cs = std::cos(A.ang), sn = std::sin(A.ang);
        const float qx = x - A.p[0].first, qz = z - A.p[0].second, dx = A.p[1].first - A.p[0].first, dz = A.p[1].second - A.p[0].second;
        const float qu = qx * cs + qz * sn, qv = -qx * sn + qz * cs, du = dx * cs + dz * sn, dv = -dx * sn + dz * cs;
        return qu >= std::min(0.0f, du) - 1e-4f && qu <= std::max(0.0f, du) + 1e-4f && qv >= std::min(0.0f, dv) - 1e-4f && qv <= std::max(0.0f, dv) + 1e-4f;
    }
    if (A.shape == GA_CIRCLE) return std::hypot(x - A.p[0].first, z - A.p[0].second) <= std::hypot(A.p[1].first - A.p[0].first, A.p[1].second - A.p[0].second);
    bool in = false;                                       // (the outline: crossings of a ray, even / odd)
    for (size_t k = 0, q = A.p.size() - 1; k < A.p.size(); q = k++) {
        const auto &a = A.p[k], &b = A.p[q];
        if ((a.second > z) != (b.second > z) && x < (b.first - a.first) * (z - a.second) / (b.second - a.second) + a.first) in = !in;
    }
    return in;
}
// the area's cells for "Join to the road's edge": its middle or a corner inside the area
static inline int ground_join_area(const Net& N, GroundEdits& g, const GroundArea& A);
static inline void area_bounds(const GroundArea& A, float* x0, float* z0, float* x1, float* z1) {
    *x0 = *z0 = 1e30f; *x1 = *z1 = -1e30f;
    if (A.shape == GA_CIRCLE && A.p.size() >= 2) {
        const float R = std::hypot(A.p[1].first - A.p[0].first, A.p[1].second - A.p[0].second);
        *x0 = A.p[0].first - R; *x1 = A.p[0].first + R; *z0 = A.p[0].second - R; *z1 = A.p[0].second + R; return;
    }
    if (A.shape == GA_RECT && A.p.size() >= 2) {
        std::pair<float, float> c[4]; area_rect_corners(A, c);
        for (auto& p : c) { *x0 = std::min(*x0, p.first); *x1 = std::max(*x1, p.first); *z0 = std::min(*z0, p.second); *z1 = std::max(*z1, p.second); }
        return;
    }
    for (auto& p : A.p) { *x0 = std::min(*x0, p.first); *x1 = std::max(*x1, p.first); *z0 = std::min(*z0, p.second); *z1 = std::max(*z1, p.second); }
}
// returns how many cells / vertices changed
static inline int ground_area(const Ground& G, GroundEdits& g, const GroundArea& A, int action, float target, int paint_k) {
    if (!area_ready(A)) return 0;
    const float C = GROUND_CELL;
    float x0, z0, x1, z1; area_bounds(A, &x0, &z0, &x1, &z1);
    if (x1 - x0 > 20000 || z1 - z0 > 20000) return 0;
    int n = 0;
    const bool have = G.on && !G.B.empty();
    if (action == GA_PLACE) {                             // squares of the Grid size (paint_k cells across) whose middle is in it
        const int k = std::max(1, paint_k);
        const float S = C * k;
        for (int I = (int)std::floor(x0 / S) - 1; I <= (int)std::floor(x1 / S) + 1; I++)
            for (int J = (int)std::floor(z0 / S) - 1; J <= (int)std::floor(z1 / S) + 1; J++)
                if (area_inside(A, (I + 0.5f) * S, (J + 0.5f) * S)) n += ground_place_square(g, I, J, k);
        return n;
    }
    if (action == GA_REMOVE) {                            // the cells in it; a group's square when its middle is in it
        for (int i = (int)std::floor(x0 / C) - 1; i <= (int)std::floor(x1 / C) + 1; i++)
            for (int j = (int)std::floor(z0 / C) - 1; j <= (int)std::floor(z1 / C) + 1; j++) {
                if (!ground_is_cell(g, i, j)) continue;
                int bi, bj, k; ground_square_of(g, i, j, &bi, &bj, &k);
                if (area_inside(A, (bi + k * 0.5f) * C, (bj + k * 0.5f) * C)) n += ground_remove_square(g, bi, bj, k);
            }
        return n;
    }
    if (action == GA_PAINT || action == GA_ERASE || action == GA_SCENERY || action == GA_SURFACE || action == GA_GRID)
        for (int i = (int)std::floor(x0 / C) - 1; i <= (int)std::floor(x1 / C) + 1; i++)
            for (int j = (int)std::floor(z0 / C) - 1; j <= (int)std::floor(z1 / C) + 1; j++) {
                if (!area_inside(A, (i + 0.5f) * C, (j + 0.5f) * C)) continue;
                const std::pair<int, int> k{i, j};
                if (action == GA_PLACE) n += ground_place_cell(g, k);
                else if (action == GA_REMOVE) n += ground_remove_cell(g, k);
                else if (action == GA_ERASE) n += (int)g.paint.erase(k) + (int)g.surf.erase(k) + (int)g.colour.erase(k);
                else if (action == GA_GRID) { if (g.cells.count(k)) n += ground_set_block(g, k, paint_k) ? 1 : 0; }
                else if (action == GA_SCENERY) { if (g.cells.count(k)) n += paint_k ? (int)g.back.insert(k).second : (int)g.back.erase(k); }
                else if (action == GA_SURFACE) {
                    if (paint_k < 0) n += (int)g.surf.erase(k);
                    else if (have && G.inside(i, j) && G.inside(i + 1, j + 1) && G.cell_shown(i - G.i0, j - G.j0)) {
                        auto it = g.surf.find(k);
                        if (it == g.surf.end() || it->second != paint_k) { g.surf[k] = paint_k; n++; }
                    }
                }
                else if (paint_k >= PAINT_COLOUR && have && G.inside(i, j) && G.inside(i + 1, j + 1) && G.cell_shown(i - G.i0, j - G.j0)) n += ground_colour_cell(g, k, paint_k - PAINT_COLOUR) ? 1 : 0;
                else if (paint_k >= 0 && have && G.inside(i, j) && G.inside(i + 1, j + 1) && G.cell_shown(i - G.i0, j - G.j0)) {
                    auto it = g.paint.find(k);
                    if (it == g.paint.end() || it->second != paint_k) { g.paint[k] = paint_k; n++; }
                }
            }
    if ((action == GA_FLATTEN || action == GA_ERASE) && have)
        for (int i = (int)std::floor(x0 / C) - 1; i <= (int)std::ceil(x1 / C) + 1; i++)
            for (int j = (int)std::floor(z0 / C) - 1; j <= (int)std::ceil(z1 / C) + 1; j++) {
                if (!G.inside(i, j) || !area_inside(A, i * C, j * C)) continue;
                const int a = i - G.i0, b = j - G.j0;
                if (G.held(G.vi(a, b)) || (G.placed && !G.has[G.vi(a, b)])) continue;
                const std::pair<int, int> k{i, j};
                if (action == GA_ERASE) { n += (int)g.raise.erase(k) + (int)g.level.erase(k); continue; }
                const float base = G.B[G.vi(a, b)], nv = std::clamp(target, base - gnd::EDIT_MAX, base + gnd::EDIT_MAX);
                auto lv = g.level.find(k);
                if (lv != g.level.end() && std::fabs(lv->second - nv) < 1e-4f) continue;
                g.level[k] = nv; g.raise.erase(k); n++;
            }
    return n;
}

// the race route follows the ground or not ("route_on_ground" changed): the ground's heights kept as they were. Ga:
// the ground as made before the change, Gb: after it (the same cells): every vertex's edit becomes one that gives the
// height it had (a levelled vertex stays; the others' raise = the old height minus the new ground as made)
static inline int ground_join_area(const Net& N, GroundEdits& g, const GroundArea& A) {
    if (!area_ready(A)) return 0;
    const float C = GROUND_CELL;
    float x0, z0, x1, z1; area_bounds(A, &x0, &z0, &x1, &z1);
    std::set<std::pair<int, int>> in;
    for (int i = (int)std::floor(x0 / C) - 1; i <= (int)std::floor(x1 / C) + 1; i++)
        for (int j = (int)std::floor(z0 / C) - 1; j <= (int)std::floor(z1 / C) + 1; j++) {
            bool any = area_inside(A, (i + 0.5f) * C, (j + 0.5f) * C);
            for (int da = 0; da <= 1 && !any; da++) for (int db = 0; db <= 1 && !any; db++) any = area_inside(A, (i + da) * C, (j + db) * C);
            if (any) in.insert({i, j});
        }
    return ground_join_cells(N, g, in);
}
static inline void ground_keep_shape(const Ground& Ga, const Ground& Gb, GroundEdits& g) {
    if (Ga.B.empty() || Gb.B.empty() || Ga.nx != Gb.nx || Ga.nz != Gb.nz || Ga.i0 != Gb.i0 || Ga.j0 != Gb.j0) return;
    for (int a = 0; a <= Ga.nx; a++)
        for (int b = 0; b <= Ga.nz; b++) {
            const int v = Ga.vi(a, b);
            if (Ga.placed && !Ga.has[v]) continue;
            const std::pair<int, int> k{Ga.i0 + a, Ga.j0 + b};
            if (g.level.count(k)) continue;
            const float was = Ga.edited(a, b, g);
            if (Gb.held(v)) { g.raise.erase(k); continue; }
            const float dy = was - Gb.B[v];
            if (std::fabs(dy) < 0.01f) g.raise.erase(k); else g.raise[k] = dy;
        }
}

// the ground's grid changed from `from` to `to` units (the Ground tool's Ground grid): the placed cells, heights and
// paint carried onto the new grid (finer: each old cell's parts, the heights in between blended; coarser: a new cell
// where any old one was, the heights of the vertices that stay)
static inline void ground_regrid(GroundEdits& g, float from, float to) {
    if (from == to) return;
    GroundEdits n; n.tex = g.tex; n.tex_soft = g.tex_soft; n.tex_tint = g.tex_tint; n.colours = g.colours;
    auto fl = [](float v) { return (int)std::floor(v + 1e-4f); };
    if (to < from) {
        const int k = (int)std::lround(from / to);
        for (auto& c : g.cells) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.cells.insert({c.first * k + a, c.second * k + b});
        for (auto& c : g.back) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.back.insert({c.first * k + a, c.second * k + b});
        for (auto& c : g.corner) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.corner[{c.first.first * k + a, c.first.second * k + b}] = c.second;
        for (auto& c : g.join) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.join.insert({c.first * k + a, c.second * k + b});
        for (auto& c : g.free) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.free.insert({c.first * k + a, c.second * k + b});
        for (auto& kv : g.paint) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.paint[{kv.first.first * k + a, kv.first.second * k + b}] = kv.second;
        for (auto& kv : g.colour) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.colour[{kv.first.first * k + a, kv.first.second * k + b}] = kv.second;
        for (auto& kv : g.surf) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.surf[{kv.first.first * k + a, kv.first.second * k + b}] = kv.second;
        for (auto& kv : g.coarse) if (kv.second * k <= 4) for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) n.coarse[{kv.first.first * k + a, kv.first.second * k + b}] = kv.second * k;
        for (auto& kv : g.edges) {                       // (a side: the new cells along it)
            const int i = kv.first[0] * k, j = kv.first[1] * k, s = kv.first[2];
            for (int t = 0; t < k; t++) n.edges[{s == 1 ? i + k - 1 : s == 3 ? i : i + t, s == 2 ? j + k - 1 : s == 0 ? j : j + t, s}] = kv.second;
        }
        // heights: a new vertex between old ones blends them (bilinear) when they are all edits of one kind
        std::set<std::pair<int, int>> todo;
        for (auto* m : {&g.raise, &g.level})
            for (auto& kv : *m) for (int a = -k + 1; a < k; a++) for (int b = -k + 1; b < k; b++) todo.insert({kv.first.first * k + a, kv.first.second * k + b});
        for (auto& v : todo) {
            const int i0 = (int)std::floor((float)v.first / k), j0 = (int)std::floor((float)v.second / k);
            const float tx = (float)(v.first - i0 * k) / k, tz = (float)(v.second - j0 * k) / k;
            for (int kind = 0; kind < 2; kind++) {
                const auto& m = kind ? g.level : g.raise;
                float sum = 0, wsum = 0; bool all = true;
                const float w[4] = {(1 - tx) * (1 - tz), tx * (1 - tz), (1 - tx) * tz, tx * tz};
                const std::pair<int, int> q[4] = {{i0, j0}, {i0 + 1, j0}, {i0, j0 + 1}, {i0 + 1, j0 + 1}};
                for (int c = 0; c < 4; c++) {
                    if (w[c] < 1e-6f) continue;
                    auto it = m.find(q[c]);
                    if (it == m.end()) { if (kind) all = false; continue; }   // (a raise missing: 0 there)
                    sum += w[c] * it->second; wsum += w[c];
                }
                if (kind ? (all && wsum > 0) : wsum > 0) { (kind ? n.level : n.raise)[v] = kind ? sum / wsum : sum; break; }
            }
        }
    } else {
        const int k = (int)std::lround(to / from);
        auto dn = [&](int v) { return (int)std::floor((float)v / k); };
        for (auto& c : g.cells) n.cells.insert({dn(c.first), dn(c.second)});
        for (auto& c : g.back) n.back.insert({dn(c.first), dn(c.second)});
        for (auto& c : g.corner) n.corner[{dn(c.first.first), dn(c.first.second)}] = c.second;
        for (auto& c : g.join) n.join.insert({dn(c.first), dn(c.second)});
        for (auto& c : g.cells) if (!g.back.count(c)) n.back.erase({dn(c.first), dn(c.second)});   // (any part driven on: the whole cell is)
        for (auto& c : g.free) n.free.insert({dn(c.first), dn(c.second)});
        for (auto& kv : g.paint) n.paint[{dn(kv.first.first), dn(kv.first.second)}] = kv.second;
        for (auto& kv : g.colour) n.colour[{dn(kv.first.first), dn(kv.first.second)}] = kv.second;
        for (auto& kv : g.surf) n.surf[{dn(kv.first.first), dn(kv.first.second)}] = kv.second;
        for (auto& kv : g.coarse) if (kv.second / k >= 2) n.coarse[{dn(kv.first.first), dn(kv.first.second)}] = kv.second / k;
        for (auto& kv : g.edges) n.edges[{dn(kv.first[0]), dn(kv.first[1]), kv.first[2]}] = kv.second;
        for (auto& kv : g.raise) if (kv.first.first % k == 0 && kv.first.second % k == 0) n.raise[{kv.first.first / k, kv.first.second / k}] = kv.second;
        for (auto& kv : g.level) if (kv.first.first % k == 0 && kv.first.second % k == 0) n.level[{kv.first.first / k, kv.first.second / k}] = kv.second;
        (void)fl;
    }
    for (auto& kv : n.level) n.raise.erase(kv.first);
    g = n;
}
// the Ground grid changed (the combo): switching back to a grid the ground had gives it back exactly as it was there
// (2026-12-08, user: "Changing Ground grid from 5 to 20 and back to 5 messes up the ground"): each switch keeps the
// edits it left; while nothing else was changed since, a switch to a kept grid takes those back instead of regridding
static std::map<float, GroundEdits> g_grid_kept;
static GroundEdits g_grid_after;
static inline void ground_regrid_keep(GroundEdits& g, float from, float to) {
    if (from == to) return;
    if (!(g == g_grid_after)) g_grid_kept.clear();      // (changed since the last switch: the kept ones are out of date)
    g_grid_kept[from] = g;
    auto it = g_grid_kept.find(to);
    if (it != g_grid_kept.end()) g = it->second; else ground_regrid(g, from, to);
    g_grid_after = g;
}
// the placed ground's outline (the Edges mode): every driven cell's side with no driven ground beyond it and no road,
// verge or room across it - (i, j, side), its ends a, b (on the ground plane, y 0) and its outward way
struct OutSide { int i, j, s; V3 a, b, out; };
static inline std::vector<OutSide> ground_outline(const Track& t, const Net& N, const Ground* G = nullptr) {
    std::vector<OutSide> out;
    const float C = ground_cell_of(t.ground_cell);
    std::set<std::pair<int, int>> cs = ground_cells_all(t);
    for (auto& c : t.ground_edits.back) if (t.ground_edits.cells.count(c)) cs.erase(c);
    std::vector<Hit> hits;
    static const int SD[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}}, CR[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (auto& c : cs) {
        const int i = c.first, j = c.second;
        const int m = G && G->any_cut() && G->inside(i, j) && G->inside(i + 1, j + 1) ? G->cut_corner(i - G->i0, j - G->j0) : -1;
        for (int s = 0; s < 4; s++) {
            int d[2] = {SD[s][0], SD[s][1]};
            if (cs.count({i + d[0], j + d[1]}) || s == m) continue;
            const int e = ((s + 1) & 3) == m ? (s + 2) & 3 : (s + 1) & 3;
            const float ax = (i + CR[s][0]) * C, az = (j + CR[s][1]) * C, bx = (i + CR[e][0]) * C, bz = (j + CR[e][1]) * C;
            if (((s + 1) & 3) == m) { d[0] += SD[m][0]; d[1] += SD[m][1]; }
            bool crossed = false;
            for (auto [px, pz] : {std::pair<float, float>{(ax + bx) / 2, (az + bz) / 2}, {ax, az}, {bx, bz}}) { hits.clear(); N.surface(px, pz, 0, hits); crossed |= !hits.empty(); }
            if (crossed) continue;
            out.push_back({i, j, s, V3{ax, 0, az}, V3{bx, 0, bz}, V3{(float)d[0], 0, (float)d[1]}});
        }
    }
    return out;
}
// the edge of the ground placed by hand (trackbuild.placed_ground): the placed cells' sides next to no ground, left
// out where a road, verge or room crosses them; outward: each piece's outward way (both ends). Backdrop ground is
// not driven on: the edge runs along the driven ground's outline. only_back (the edge style "none"): only the pieces
// with backdrop beyond them (an invisible wall there whatever the style: racers do not fall through seen ground)
static inline std::vector<std::array<V3, 2>> placed_edge(const Track& t, const Net& N, std::vector<std::array<V3, 2>>* outward, bool only_back = false, const Ground* G = nullptr) {
    std::vector<std::array<V3, 2>> out;
    const float C = ground_cell_of(t.ground_cell);
    std::set<std::pair<int, int>> cs = ground_cells_all(t);   // (by hand, and the terrain shapes' own)
    const std::set<std::pair<int, int>>& back = t.ground_edits.back;
    for (auto& c : back) if (t.ground_edits.cells.count(c)) cs.erase(c);
    std::vector<Hit> hits;
    for (auto& c : cs) {
        const int i = c.first, j = c.second;
        // its sides round it, from corner s to corner s + 1 (trackbuild placed_ground); the smooth border's cut corner m:
        // the side into it runs on to the corner after it (the diagonal), the side out of it is left out
        static const int SD[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}}, CR[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const int m = G && G->any_cut() && G->inside(i, j) && G->inside(i + 1, j + 1) ? G->cut_corner(i - G->i0, j - G->j0) : -1;
        for (int s = 0; s < 4; s++) {
            int d[2] = {SD[s][0], SD[s][1]};
            if (cs.count({i + d[0], j + d[1]})) continue;
            if (only_back && !(back.count({i + d[0], j + d[1]}) && t.ground_edits.cells.count({i + d[0], j + d[1]}))) continue;
            if (s == m) continue;
            const int e = ((s + 1) & 3) == m ? (s + 2) & 3 : (s + 1) & 3;
            const float ax = (i + CR[s][0]) * C, az = (j + CR[s][1]) * C, bx = (i + CR[e][0]) * C, bz = (j + CR[e][1]) * C;
            if (((s + 1) & 3) == m) { d[0] += SD[m][0]; d[1] += SD[m][1]; }
            bool crossed = false;
            for (auto [px, pz] : {std::pair<float, float>{(ax + bx) / 2, (az + bz) / 2}, {ax, az}, {bx, bz}}) { hits.clear(); N.surface(px, pz, 0, hits); crossed |= !hits.empty(); }
            if (crossed) continue;
            out.push_back({V3{ax, 0, az}, V3{bx, 0, bz}});
            if (outward) outward->push_back({V3{(float)d[0], 0, (float)d[1]}, V3{(float)d[0], 0, (float)d[1]}});
        }
    }
    return out;
}
