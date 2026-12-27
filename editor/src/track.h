// The editor's track: any number of roads through control points (one closed road is the race route), the project
// file (the format tools/trackbuild.py reads), the centre lines exactly as the exporter makes them (closed: as
// devtools/testtrack.py, Catmull-Rom 24 steps per segment, Chaikin twice, resampled every 6 units; open: the same with
// the ends kept), how the roads are built where they meet (tools/trackroads.py Network: keep the two in sync), and
// the checks.
#pragma once
#include "json.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

struct V3 { float x = 0, y = 0, z = 0; };
static inline float dist_xz(const V3& a, const V3& b) { return std::hypot(a.x - b.x, a.z - b.z); }

// a control point; jump: what joins it to the next point (0 road, 1 a ramp jump, 2 a jump from a launch pad)
struct Pt : V3 { int jump = 0; bool tunnel = false; int edge = 0; int wstyle = 0; float bank = 0;
    // the curve's own direction here (tan: its speed, tan_on) and the time to the next point (dur, 1 as usual): a point
    // added between two others keeps the road where it was (user 2026-12-09: "Adding new road points on between 2 placed
    // road points move the road"); none: the usual Catmull-Rom (trackroads road_curve, "tan" / "dur")
    bool tan_on = false; V3 tan{}; float dur = 1;
    Pt() {} Pt(const V3& v) : V3(v) {} };   // tunnel: a roof to the next point; bank: degrees into the turn
// edge (to the next point): 0 as the road, 1 open (no walls), 2 walls (trackroads: a point's "edge")
static const char* JUMP_NAMES[3] = {"", "ramp", "launch"};
// the walls' look (trackroads WALL_STYLES, a road's / point's "wall_style"); a point's wstyle: 0 as the road, else k + 1
static const char* WALL_STYLES[4] = {"wall", "fence", "rail", "barrier"};
static const float POST_EVERY = 4.0f;   // (trackroads: fence and rail posts along a side)
static inline int wall_style_of(const std::string& s) { for (int k = 0; k < 4; k++) if (s == WALL_STYLES[k]) return k; return 0; }
static const char* ROAD_TEX_KEYS[3] = {"road_tex", "verge_tex", "wall_tex"};
struct Road {
    bool closed = false;
    bool race = false;                   // the race route (laps, start, checkpoints); else the first closed road
    float width = 18;                    // half width of the road (the exporter's ROAD)
    std::string look;                    // its look (themes.json key); empty = the track's
    std::string surface;                 // its road's collision material (trackbuild SURFACES key); empty = its look's
    std::string verge_surface;           // its verges' (empty = its look's verge material; a trail's: the open ground's)
    std::string tex[3];                  // its own textures "<level>:<name>" for its road, verges, walls (empty = its look's;
                                         // "road_tex" / "verge_tex" / "wall_tex", trackbuild.ROAD_TEX_KEYS)
    bool open = false;                   // "edge": "open": no walls; racers can leave it and drive on the ground
    bool trail = false;                  // "edge": "trail": open, the theme's dirt and the ground's texture on its verge (open is set too)
    int wstyle = 0;                      // "wall_style": the walls' look (WALL_STYLES; collision stays the wall)
    std::string ai;                      // a branch off the race route: how often the AI takes it (trackroads.AI_ODDS: often,
                                         // rarely, never, length; empty = sometimes)
    float verge_w = 12;                  // "verge_width": its edges' width (0: none; under 2 flat, trackroads flat_verge)
    float tsize[3][2] = {{1, 1}, {1, 1}, {1, 1}};   // "tex_size": its road / verge / wall textures' repeat size (1: the look's)
    float tmove[3][3] = {};                          // "tex_move": the same moved (u, v) and turned (degrees; uv_move)
    bool tlink[3] = {false, false, false};          // "tex_link": width and length chained (one value; user 2026-12-08)
    float tfree[3][2] = {{1, 1}, {1, 1}, {1, 1}};   // "tex_size_free": the sizes kept while chained (back when unchained)
    float tshare[3] = {0, 0, 0};                    // "tex_size_link": the chained value kept while unchained (0: none yet)
    float wall_in = 0;                   // "wall_in": the walls stand this far in from the edge's outer side (on the edge or the
                                         // road; the strip behind them stays drawn; trackroads Road.win, user 2026-12-08)
    bool tex_stretch = false;            // "tex_stretch": its road and verge textures once across each, whatever the width (as
                                         // made); off: kept square (trackroads Road.stretch, 2026-12-05)
    std::vector<Pt> pts;                 // control points, game space (x, height, z), in driving order
    bool ghost = false;                  // (not saved) the race route of a track without a loop: no road (auto_route)
};
// an open room (trackroads.Room): a flat floor, a regular polygon round (x, z) at height y, walled round its edge
struct Room { float x = 0, y = 4, z = 0, radius = 60; int sides = 24; };
// an own respawn point (trackbuild.respawn_points): on the surface, facing yaw (degrees, forward (sin, cos) in x, z);
// the racer appears 5 above it
struct RespPt { float x = 0, y = 0, z = 0, yaw = 0; };
// an invisible wall drawn by hand (the Walls tool, user 2026-12-10: "a new mode that is meant to deal with invisible
// walls"): a line through pts (x, z; a loop when closed), standing on the ground there h high, reaching depth below it;
// collision only (trackbuild.place_inv_walls), "inv_walls"
struct InvWall { std::vector<std::array<float, 2>> pts; std::vector<std::array<float, 2>> off; float h = 30, depth = 4, thick = 2, lift = 0; bool closed = false, top = false, bottom = false; };   // (lift: its foot over the ground)
// (top / bottom: collision on its top (a floor: karts drive / slide on it) and under its bottom (a ceiling); user
//  2026-12-12: "currently 18 and 19 walls I use as surface you can slide on top of don't have collision on the top")
// (off: each corner's own {top, bottom} added to the wall's (h; -depth): the top higher / lower there, the bottom raised
//  / sunk - "custom shapes" (user 2026-12-10); empty: all 0; saved as a corner's 3rd and 4th value)
// A collision face switched off by hand (Collision > Edit faces; user 2026-12-12: "a manual one where you can click a
// face of an object or ground to decide if it has collision or not"): a polygon of the collision as built, by its
// corners (and its material, to draw it); trackbuild.col_faces_off leaves out what lies there. "col_off"
// [{"m": material, "p": [[x, y, z] ...]}]
struct ColOff { int mat = 0; std::vector<std::array<float, 3>> c; };
inline std::array<float, 2> iw_off(const InvWall& w, int i) { return i >= 0 && i < (int)w.off.size() ? w.off[i] : std::array<float, 2>{0, 0}; }
inline void iw_insert(InvWall& w, int at, std::array<float, 2> p, std::array<float, 2> o = {0, 0}) {
    if (!w.off.empty() || o[0] != 0 || o[1] != 0) { w.off.resize(w.pts.size()); w.off.insert(w.off.begin() + at, o); }
    w.pts.insert(w.pts.begin() + at, p);
}
inline void iw_erase(InvWall& w, int i) { if (i < (int)w.off.size()) w.off.erase(w.off.begin() + i); w.pts.erase(w.pts.begin() + i); }
// something on a road to avoid (trackroads.Hazard): a pit (a hole, a shaft down, respawn) or a spin patch
// a texture moved (u, v: parts of a repeat) and turned (degrees): ", \"key\": [u, v, deg]" when not all 0 (uv_move; the
// editor's texture Move / Turn, user 2026-12-09: "Moveable textures, texture rotation ... for everything that have the
// ability to change textures"); trackbuild / rwgeom apply the same move to the UVs the game draws with
inline std::string mv_json(const char* key, const float m[3]) {
    if (m[0] == 0 && m[1] == 0 && m[2] == 0) return "";
    char b[120]; snprintf(b, sizeof b, ", \"%s\": [%.4f, %.4f, %.2f]", key, m[0], m[1], m[2]); return b;
}
// the move on a uv (after its size): turned m[2] degrees about 0, then moved (m[0], m[1]) - as trackworld.uv_move
inline void uv_move(float uv[2], const float* m) {
    if (!m || (m[0] == 0 && m[1] == 0 && m[2] == 0)) return;
    const float r = m[2] * 0.017453293f, c = cosf(r), s = sinf(r), u = uv[0], v = uv[1];
    uv[0] = c * u - s * v + m[0]; uv[1] = s * u + c * v + m[1];
}
inline void mv_load(const Json& o, const char* key, float m[3]) {
    if (const Json* a = o.get(key); a && a->kind == Json::Arr && a->a.size() >= 3) for (int i = 0; i < 3; i++) m[i] = (float)a->a[i].n;
}
struct Hazard { int kind = 0; float x = 0, y = 4, z = 0, radius = 8; int mid = -1;   // kind 0 pit, 1 spin; mid: a spin patch's id
                                                    // (in the movers' id space) when a lever or a breakable turns it on
    // a pit's shape and look (tools/pitshape.py, UX 13): shape 0 round (an ellipse), 1 square, 2 custom (outline: its corners
    // across / along its middle, before the turn); w / d half sizes, yaw degrees; depth: its walls under the road; radius
    // = its reach (pit_sync: the farthest corner, what the checks and older code use)
    int shape = 0; float w = 8, d = 8, yaw = 0, depth = 20;
    std::vector<std::array<float, 2>> outline;
    std::string wall_tex, bottom_tex, tex;            // tex: a spin patch's own texture
    float wall_sz[2] = {1, 1}, bottom_sz[2] = {1, 1}, tex_sz[2] = {1, 1};
    float wall_mv[3] = {0, 0, 0}, bottom_mv[3] = {0, 0, 0}, tex_mv[3] = {0, 0, 0};   // their textures moved (u, v: parts of a repeat)
                                         // and turned (degrees): "wall_move", "bottom_move", "tex_move" (uv_move; 2026-12-09)
    bool bottom = false, fog = false; float bottom_depth = 20, fog_dark = 0.85f, fog_from = 2;
    bool wall_ln = false, bottom_ln = false, tex_ln = false;   // their sizes chained ("<key>_link")
};
static const float PIT_SIZE_MIN = 3.0f, PIT_SIZE_MAX = 60.0f, PIT_DEPTH_MIN = 2.0f, PIT_DEPTH_MAX = 120.0f;
// a pit's corners in (x, z), counter-clockwise (pitshape.outline); a spin patch: its square
static inline std::vector<std::array<float, 2>> pit_outline(const Hazard& h) {
    std::vector<std::array<float, 2>> loc, out;
    if (h.kind) { const float r = h.radius; return {{h.x - r, h.z - r}, {h.x + r, h.z - r}, {h.x + r, h.z + r}, {h.x - r, h.z + r}}; }
    const float w = std::clamp(h.w, PIT_SIZE_MIN, PIT_SIZE_MAX), d = std::clamp(h.d, PIT_SIZE_MIN, PIT_SIZE_MAX);
    if (h.shape == 1) loc = {{-w, -d}, {w, -d}, {w, d}, {-w, d}};
    else if (h.shape == 2 && h.outline.size() >= 3) loc = h.outline;
    else for (int k = 0; k < 48; k++) loc.push_back({w * std::cos(6.2831853f * k / 48), d * std::sin(6.2831853f * k / 48)});
    const float a = h.yaw * 0.01745329f, ux = std::cos(a), uz = -std::sin(a), vx = std::sin(a), vz = std::cos(a);
    for (auto& p : loc) out.push_back({h.x + p[0] * ux + p[1] * vx, h.z + p[0] * uz + p[1] * vz});
    float ar = 0; for (size_t i = 0; i < out.size(); i++) { auto& p = out[i]; auto& q = out[(i + 1) % out.size()]; ar += p[0] * q[1] - q[0] * p[1]; }
    if (ar < 0) std::reverse(out.begin(), out.end());
    return out;
}
static inline void pit_sync(Hazard& h) {               // its reach (radius) from its corners
    if (h.kind) return;
    float r = 0; for (auto& p : pit_outline(h)) r = std::max(r, std::hypot(p[0] - h.x, p[1] - h.z));
    h.radius = std::max(1.0f, r);
}
static inline bool poly_inside(const std::vector<std::array<float, 2>>& P, float x, float z) {
    bool c = false;
    for (size_t i = 0, j = P.size() - 1; i < P.size(); j = i++)
        if ((P[i][1] > z) != (P[j][1] > z) && x < (P[j][0] - P[i][0]) * (z - P[i][1]) / (P[j][1] - P[i][1]) + P[i][0]) c = !c;
    return c;
}
static inline float poly_dist(const std::vector<std::array<float, 2>>& P, float x, float z) {   // to its edges
    float best = 1e30f;
    for (size_t i = 0; i < P.size(); i++) {
        const auto& a = P[i]; const auto& b = P[(i + 1) % P.size()];
        const float ex = b[0] - a[0], ez = b[1] - a[1], l2 = ex * ex + ez * ez;
        const float t = l2 > 1e-9f ? std::clamp(((x - a[0]) * ex + (z - a[1]) * ez) / l2, 0.0f, 1.0f) : 0.0f;
        best = std::min(best, std::hypot(x - a[0] - ex * t, z - a[1] - ez * t));
    }
    return best;
}
// inside its outline or within m of it (pitshape.near)
static inline bool pit_near(const Hazard& h, float x, float z, float m) {
    if (std::hypot(x - h.x, z - h.z) > h.radius + m) return false;
    const auto P = pit_outline(h);
    return poly_inside(P, x, z) || poly_dist(P, x, z) <= m;
}
// triangles of a simple polygon (counter-clockwise; ear clipping), as index triples
static inline std::vector<std::array<int, 3>> poly_tris(const std::vector<std::array<float, 2>>& P) {
    std::vector<std::array<int, 3>> out; std::vector<int> idx; for (int i = 0; i < (int)P.size(); i++) idx.push_back(i);
    auto cr = [&](int a, int b, int c) { return (P[b][0] - P[a][0]) * (P[c][1] - P[a][1]) - (P[b][1] - P[a][1]) * (P[c][0] - P[a][0]); };
    int guard = 0;
    while (idx.size() > 3 && guard++ < 10000) {
        bool cut = false;
        for (size_t k = 0; k < idx.size() && !cut; k++) {
            const int a = idx[(k + idx.size() - 1) % idx.size()], b = idx[k], c = idx[(k + 1) % idx.size()];
            if (cr(a, b, c) <= 1e-9f) continue;
            bool clear = true;
            for (int q : idx) if (q != a && q != b && q != c && cr(a, b, q) >= 0 && cr(b, c, q) >= 0 && cr(c, a, q) >= 0) { clear = false; break; }
            if (!clear) continue;
            out.push_back({a, b, c}); idx.erase(idx.begin() + k); cut = true;
        }
        if (!cut) break;                                  // (a self-crossing outline: what is left as a fan)
    }
    for (size_t k = 1; k + 1 < idx.size(); k++) out.push_back({idx[0], idx[k], idx[k + 1]});
    return out;
}
static inline bool poly_convex(const std::vector<std::array<float, 2>>& P) {
    for (size_t i = 0; i < P.size(); i++) {
        const auto& a = P[i]; const auto& b = P[(i + 1) % P.size()]; const auto& c = P[(i + 2) % P.size()];
        if ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) < -1e-6f) return false;
    }
    return true;
}
// its convex parts (pitshape.convex_parts): itself when convex, else its triangles
static inline std::vector<std::vector<std::array<float, 2>>> pit_parts(const std::vector<std::array<float, 2>>& P) {
    if (poly_convex(P)) return {P};
    std::vector<std::vector<std::array<float, 2>>> out;
    for (auto& t : poly_tris(P)) out.push_back({P[t[0]], P[t[1]], P[t[2]]});
    return out;
}
// an area of any size (trackroads.Zone): kind 0 respawn (an invisible box), 1 lava, 2 water; y = its top (the surface),
// w / d half width / half length, yaw degrees (its length along (sin, cos) in x, z), round = an ellipse in the box;
// depth: a respawn box's height under its top, water's depth (its floor there); deep water: no floor, respawn under it;
// fill (water): a water level - no pool is dug, the water lies where the ground inside the zone is lower than its
// surface, and with deep racers respawn where it is deeper than depth (trackroads.Zone "fill")
struct Zone { int kind = 0; float x = 0, y = 4, z = 0, w = 20, d = 20, yaw = 0, depth = 10; bool round = false, deep = false, fill = false; std::string look;
    bool dig = false;   // (water / lava, not a water level: the ground under it dug down to its bed; off: left as it is - trackroads.Zone "dig")
    // a shape of its own (shape "custom", user 2026-12-09: "Allow shaping of water/lava zone the same way as pits"): outline =
    // its corners across / along its middle (before the turn), as a custom pit's; w / d follow them (zone_fit)
    bool custom = false; std::vector<std::array<float, 2>> outline;
    // UX 13 (trackroads.Zone "act" / "show"): one zone that respawns racers (act 0) or is water (1), shown as nothing (show 0),
    // water (1), lava (2) or a texture of its own (3, tex); tex_sz its size, speed its flow (1 = the texture's own); kind follows
    // (zone_sync: water -> 2, respawn shown as nothing -> 0 the invisible box, respawn shown -> 1 a surface that respawns, as lava)
    int act = 0, show = 0; std::string tex; float tex_sz[2] = {1, 1}; bool tex_ln = false; float speed = 1;
    float tex_mv[3] = {0, 0, 0};         // its texture moved and turned ("tex_move"; uv_move)
};
static const char* ZONE_KINDS[3] = {"respawn", "lava", "water"};
static inline bool zone_custom(const Zone& z) { return z.custom && z.outline.size() >= 3; }
static inline void zone_sync(Zone& z) {   // (act 2: nothing, only its look - "act": "none", 2026-12-10; kind as its look)
    if (z.show == 3 && z.tex.find(':') == std::string::npos) z.show = z.act ? 1 : 2;
    if (z.act == 2 && z.show == 0) z.show = 1;
    z.kind = z.act == 2 ? (z.show == 1 ? 2 : 1) : z.act == 1 ? 2 : z.show == 0 ? 0 : 1;
    if (z.act == 2) { z.deep = false; z.fill = false; }
    if (z.kind != 2) { z.deep = false; z.fill = false; }
}
// the sky, light and fog (project "atmosphere", trackbuild.mood): like a stock race level ("like"), and fields over it;
// vectors as the game stores them (colours w, r, g, b; sun_dir x, y, z)
static const char* MOOD_KEYS[8] = {"fog", "fog_start", "fog_end", "far_clip", "ambient", "sun_colour", "sun_dir", "glow"};
static const int MOOD_N[8] = {4, 1, 1, 1, 4, 4, 3, 1};
struct Atmos {
    std::string like; bool has[8] = {}; float v[8][4] = {};
    bool empty() const { if (!like.empty()) return false; for (bool h : has) if (h) return false; return true; }
};
// a placed object (trackbuild.object_entities): type item / potion / row / boost / launch / breakable; yaw in degrees
// (forward = (sin, cos) in x, z); force 1-16 = always that item; respawn -1 never, 0 as usual, N times; launch target
// a moving object's key (kind "object", trackbuild "motion"): at t seconds it is moved (right, up, forward) and turned
// (tip forward, turn round, lean; degrees) from where it is placed; between keys the values go straight (or smooth)
// the start camera (user 2026-12-26: "make your own flying camera that plays at the start of the race before countdown"):
// where it is, the way it looks (radians, as the view's camera) and the seconds from the point before
struct IntroKey { float secs = 3, pos[3] = {0, 0, 0}, yaw = 0, pitch = 0; };
struct MoveKey { float t = 0, move[3] = {0, 0, 0}, turn[3] = {0, 0, 0}; };
struct Obj {
    std::string type = "item", model; float x = 0, y = 4, z = 0, yaw = 0;
    int force = 0, respawn = 0, count = 3; float spacing = 10, size = 10, tx = 0, ty = 4, tz = 0;
    int odds = -1;                       // an odds table of its own (index into Track.odds); -1 = the track's
    bool pad_hidden = false, pad_anydir = false;   // a speed / launch pad: "hidden" (no glow), "any_direction" (works both ways)
    std::string kind;                    // a creature: knight (type "knight"), troll, peasant (type "creature")
    // repeat (user 2026-12-09: "Ability to extend fences, brick walls by dragging them from the sides ... a mode in the
    // object's settings to repeat the object ... could be a feature for all objects"): rep_n copies in all (1: off), the
    // way they go (rep_dir 0 +across, 1 -across, 2 +along, 3 -along), rep_gap between them; rep_step: one copy's move
    // (world; the editor works it out from the object's turned box and saves it, trackbuild expand_repeats places them).
    // rep_copy: a copy the editor shows (made by rep_sync, never saved), rep_parent its object's index
    int rep_n = 1, rep_dir = 2, rep_parent = -1; float rep_gap = 0, rep_step[3] = {0, 0, 0}; bool rep_copy = false, rep_on = false;
    // (user 2026-12-10) rep_bend: each copy turned this many degrees more than the one before, the row curving with it
    // ("bend"); rep_off: each copy shifted across / up from where the row would put it ("off": where the next one starts);
    // rep_at: each copy's move and turn (x, y, z, yaw) the editor works out (rep_sync), "at" for the exporter
    // rep_rise: each copy this many degrees further up (minus: down) than the one before - the row arcs up or down
    // ("rise"; user 2026-12-10, "curve the copies up or down"); rep_at then also each copy's own pitch and roll
    float rep_bend = 0, rep_rise = 0, rep_off[2] = {0, 0}; std::vector<std::array<float, 6>> rep_at;
    float s3[3] = {1, 1, 1};             // a game model's / custom model's own size across, up, along, times its "scale"
                                         // ("size3"; Shift + a resize handle: user 2026-12-09, "they keep proportions unless
                                         // you hold shift"; trackbuild obj_size3)
    std::string level; int atomic = -1; float scale = 1; bool collide = true;   // scenery: a stock level's atomic
    std::string colside;                                  // scenery: its collision's sides ("" auto, front, back, both; trackbuild obj_col_side)
    float roll = 0;                     // turned over about its front-back line, degrees (obj_flippable; "roll", 180: upside down;
                                        // the old "upside_down": true = 180): its box stays centred where it was, bottom on the ground
    bool visible = true;                // false ("visible": false): not drawn in the race - it still collides and works (user 2026-12-26); see-through in the editor
    float pitch = 0;                    // tipped forward about the level line across it, degrees (obj_flippable; "pitch"; 2026-12-05,
                                        // user: "rotate objects in any direction like in blender"): its turn is its facing (yaw),
                                        // turned over (roll) about its front-back line, then tipped (pitch) about the level line
                                        // across it - Rot(across, pitch) Rot(front, roll); kept centred, bottom where it was
    std::map<int, std::string> sface;    // a basic shape's faces with a texture of their own ("face_tex": {"<face>": "<level>:<name>"},
                                         // the faces in trackshape.polys' order; user 2026-12-09: "select a face of an object and
                                         // change that texture only")
    std::map<int, std::array<float, 3>> sfmv;   // ... their own texture Move / Turn ("face_move": {"<face>": [u, v, deg]}) and size
    std::map<int, std::array<float, 2>> sftile; //  ("face_tile": {"<face>": [w, l]}), in place of the shape's (user 2026-12-10:
                                         // "Rotation currently rotates all faces ... It should only rotate the face selected")
    std::map<std::string, std::string> retex;   // its textures swapped (user 2026-12-05: "select texture for kickers, ramps, ...
                                         // and all the game models"; "retex": {"<its texture's name>": "<level>:<name>"}; a
                                         // plain piece's keys "top" / "side"; trackbuild obj_retex): scenery, breakables,
                                         // pieces, houses
    std::vector<int> hide;               // a whole piece (scenery, atomic >= 10000): its parts taken off ("hide": their places in the
                                         // asset cache's groups.txt list, as scenegroups lists them; user 2026-12-04)
    bool autop = false;                  // placed by Auto Populate and not changed since (populating again replaces it)
    float hw = 24, hd = 16, roof = 7; int floors = 3, wall_tex = 0, roof_tex = 0, window_tex = 0;   // a house
                                         // (trackdeco.house_at); a plant: atomic (one of Suburbs' kept props), kind, scale
    std::string file, cmode = "box";     // a custom model (type "model"): its file (relative to the project's folder, or
                                         // full), collision "box" | "mesh" | "none" (trackbuild.place_models)
    std::vector<std::pair<float, float>> path;   // a knight's patrol: x, z points walked round in a loop
    bool area = false;                   // a sound (looping or once: its kind's, AmbientSound.once): started by its area (else
    float aw = 20, ad = 20, ayaw = 0;    // at the race start): a box at tx, tz, half sizes aw x ad, turned ayaw degrees
    bool variants = true;                // a one-shot with more recordings (oneshot_recordings) started by its area: they take turns
    bool variant_random = false;         //   ... or one at random each time (trackbuild "variant_order": "random")
    bool fx_off = false; float fx_every = 0;   // an effect: only rule cards start it ("start": "off"); started again every
                                               //   fx_every seconds ("every"; one-shot effects)
    float pw = 12, pl = 8, ph = 3;       // a piece (type "piece", its kind: PIECE_KINDS): width, length, height
    std::string pstyle;                  //   ... its "style" (PIECE_STYLES; empty: plain)
    std::string phide;                   //   ... the parts left off ("hide": PIECE_PARTS keys, here space separated in their order)
    bool rigid = false;                  //   ... "rigid": its own shape at its height (else bent onto what is under it, as before)
    std::string stex, ssurf;             // a basic shape (type "shape", kind: box / wedge / cylinder / sphere / cone / pyramid;
    float st_mv[3] = {0, 0, 0}, rt_mv[3] = {0, 0, 0};   // a shape's texture / its own textures ("retex") moved and turned
                                         // ("tex_move" / "retex_move": u, v parts of a repeat, degrees; uv_move, 2026-12-09)
    float stile_v = 8; bool stile_ln = true;   // a basic shape's texture size up / along z ("tile_v", "tile_link": UX 13)
    float rt_sz[2] = {1, 1}; bool rt_ln = true;   // a plain piece's "retex" top / side size, times PIECE_RETEX_TILE ("retex_size", "retex_link")
    float stile = 8;                     //   tools/trackshape.py): its size pw x ph x pl ("width", "height", "length"), its game
    int scol[3] = {255, 255, 255};       //   texture ("texture", empty: stone blocks), "tile" units a texture repeat, "color"
    bool solid = true;                   //   (times the texture), its floors' "surface" (SURFACES; empty: stone), "solid"
    int mid = -1;                        // a mover (type "mover", kind: MOVER_KINDS) or a pad a lever works: its id (levers name it in "opens")
    bool start_open = false;             //   ... open from the start (its levers close it)
    bool own_move = false;               //   ... a movement of its own (trackbuild mover "clip"): it takes mv_secs to open,
    float mv_secs = 2;                   //       mv_ease: smooth start and stop; the gate: mv_move (right, up, forward) and
    bool mv_ease = false;                //       mv_turn (tip forward, turn, lean; degrees); the trapdoor: mv_swing degrees
    float mv_move[3] = {0, 15, 0}, mv_turn[3] = {0, 0, 0}, mv_swing = 90;
    float mv_swing2 = 90;                //       the trapdoor's front leaf (mv_swing: its back leaf; the bridge: both raised by mv_swing)
    float cw = 60;                       // a finish line / checkpoint (type "finish" / "checkpoint"): its width ("width")
    float ch = 0;                        //   ... its trigger's height ("height"; 0: the kind's - a checkpoint 30
                                         //   (trackbuild CHECKPOINT_HIGH), the finish line the game's 42.9; user 2026-12-08)
    float mv_size = 1;                   //   ... the drawbridge's size ("size"; 1: 32 x 64, 0.4 .. 2.5; trackbuild.mover_size)
    bool own_hull = false;               //   ... the gate's own collision box ("hull"): hull_w x hull_h x hull_d, its bottom
    float hull_w = 13.8f, hull_h = 15.4f, hull_d = 0.8f, hull_at[3] = {0, 0, 0};   // middle at hull_at (right, up, forward)
    bool hull_shape = false;             //   ... the gate with a model of its own (file: "model", scale: "model_scale";
                                         //       trackbuild.mover_models): racers hit its shape ("hull": "shape"), else its bounds
    std::vector<MoveKey> mo_keys;        //   ... a moving object (kind "object"; its look: a game model "level" + "atomic", its own
    int mo_loop = 2;                     //       model "file", or the wooden gate): its keys ("motion"), mo_loop 0 once, 1 back and
    bool mo_race = true;                 //       forth, 2 round and round; mo_race: from the race start (else when set off: levers,
    mutable float mo_h = 0;              //       timers); smooth: mv_ease; mo_h its height (it turns about its middle; not saved)
    float mo_launch = 1;                 // a mover (any kind): how hard it launches the karts it hits ("launch", 0 - 3; port movehit.c)
    bool mo_had = false; float mo_was[5] = {0, 0, 0, 0, 0};   // (not saved) made a moving object in the editor: its tip, turn over and stretch before
    std::vector<int> opens;              // a lever (type "lever"): the movers it opens / pads / spin patches it turns on (ids); zone half
                                         // sizes aw x ad; a breakable: what it does so when a racer smashes it
    float otime = 5;                     //   ... for this many seconds (0: for good; a breakable's default)
    int ccount = 2; bool again = false;  // a counter (type "counter"): fires when its links have counted up to ccount (again: then from 0)
    float every = 10, delay = 0;         // a timer (type "timer"): every this many seconds (the first after delay + every from
                                         // the green light) it works its "opens" for otime seconds
    std::string text = "Sign", font = "bold";   // a text sign (type "sign", tools/tracksign.py): its text (lines), font,
    float sgw = 24, sgh = 8, lift = 5;    //   ... the board's width x height, its bottom this high over the ground,
    int sgres = 256;                      //   ... its texture's long side ("res": 128 / 256 / 512 / 1024); kind "picture": a picture
                                          //   object (the Game models' Picture: no text, see-through round it)
    int tcol[4] = {255, 255, 255, 255}, bcol[4] = {40, 60, 120, 255};   // text and background colours (background alpha
    bool outline = true, post = true, two_sided = true;                //   0: floating text), an outline, a post, both sides
    std::string layer;                   // its layer in the editor (Track.layers; empty: none)
    int link = 0;                        // linked objects (the editor's Link; "link": n, 0 none): picked, moved and turned as one
                                         // piece (user 2026-12-10)
    std::string picture;                 //   a picture on it (PNG / JPG; relative to the project's folder, else full): text under it
    mutable std::string sign_shown;      //   (the editor: its preview last read, shown while the new one is made)
    std::vector<std::array<float, 4>> lands;   // a launch pad's more landing spots: x, y, z, chance (%; trackbuild launch_spots:
    float lchance = 100;                 //   one at random as the chances say); lchance: its own spot's (tx, ty, tz) chance
};
// the finish line's and checkpoints' trigger sizes (trackbuild: the stock finish trigger 90.2 x 42.9, its bottom 3.26
// under the line's foot; a checkpoint CHECKPOINT_HIGH 30, its bottom 2 under); the walls moved in keep a way this wide
// either side of the road's middle
static const float FINISH_W = 90.2f, FINISH_H = 42.9f, CHECKPOINT_H = 30.0f, WALL_IN_KEEP = 4.0f;
static inline float gate_high(const Obj& o) { return o.ch > 0 ? o.ch : o.type == "finish" ? FINISH_H : CHECKPOINT_H; }
// a sign's settings as JSON fields (the project's; the editor's preview: modelimport.py sign)
inline std::string sign_fields(const Obj& o) {
    char c[300];
    snprintf(c, sizeof c, ", \"width\": %.2f, \"height\": %.2f, \"lift\": %.2f, \"text_color\": [%d, %d, %d, %d], \"bg_color\": [%d, %d, %d, %d], "
             "\"outline\": %s, \"post\": %s, \"two_sided\": %s", o.sgw, o.sgh, o.lift, o.tcol[0], o.tcol[1], o.tcol[2], o.tcol[3],
             o.bcol[0], o.bcol[1], o.bcol[2], o.bcol[3], o.outline ? "true" : "false", o.post ? "true" : "false", o.two_sided ? "true" : "false");
    return "\"text\": " + json_quote(o.text) + ", \"font\": " + json_quote(o.font) + c + (o.picture.empty() ? "" : ", \"picture\": " + json_quote(o.picture)) +
           (o.sgres != 256 ? ", \"res\": " + std::to_string(o.sgres) : std::string());
}
// a creature that stays where it is (no patrol path): Swamp's giant frog, Dragon's Lair's hammer knight statue
inline bool fixed_creature(const Obj& o) { return o.type == "creature" && (o.kind == "frog" || o.kind == "hammer"); }
// a size of its own ("scale"; trackbuild: breakables get scaled model copies and hit shapes; item boxes, potions and
// walking creatures are scaled by the port as they are drawn, sizes.txt / packsizes.c)
// can be turned upside down (user 2026-12-04: "Rotate objects upside down"): a stock scenery piece (not a whole
// piece: its level's own collision), a model, a sign (trackbuild place_scenery / place_models "upside_down")
// (and a breakable, a house: user 2026-12-05 "I don't see any rotation lines nor the rotation angles in on breakable
// objects and houses"; trackbuild: a breakable's entity Transform turned, a house's faces and walls turned)
// (and speed / launch pads: user 2026-12-09 "Boost and launch pads can't be angled up or downwards"; trackbuild: the
// pad's EntityBoostTrigger Transform turned about its middle)
// (whole stock pieces (scenery 10000+) and themed pieces - not a loop - too: user 2026-12-09, "Whole game model pieces don't
//  have visual zyx rotation spheres. Same for kickers, ramps etc."; a tipped piece is rigid: its own shape at its height)
inline bool obj_flippable(const Obj& o) { return o.type == "scenery" || o.type == "model" || o.type == "sign" || o.type == "shape" ||
                                                 (o.type == "piece" && o.kind != "loop" && (!o.pstyle.empty() || o.kind == "shack" || o.kind == "house")) ||
                                                 o.type == "breakable" || o.type == "house" || o.type == "boost" || o.type == "launch" || o.type == "effect" ||
                                                 o.type == "mover"; }   // (a moving object: user 2026-12-26, "can't be rotated without key framing"; the
                                                                         //  game's own - gate, trapdoor, drawbridge: 2026-12-27, "you can't rotate the opening and closing bridge upside down")
// can be made invisible in the race ("visible": false; pads: "hidden")
inline bool obj_hidable(const Obj& o) { for (const char* t : {"scenery", "model", "sign", "shape", "piece", "house", "plant", "breakable", "mover", "lever", "boost", "launch"}) if (o.type == t) return true; return false; }
inline bool obj_shown(const Obj& o) { return o.type == "boost" || o.type == "launch" ? !o.pad_hidden : o.visible; }
inline bool obj_sizable(const Obj& o) {   // (and the giant frog: user 2026-12-09, "frog can't be scaled"; trackbuild: its
    return o.type == "item" || o.type == "potion" || o.type == "row" || o.type == "breakable" ||   //  transform, 20 x its size)
           o.type == "knight" || (o.type == "creature" && (!fixed_creature(o) || o.kind == "frog"));
}
// what a lever works: movers (it opens them) and speed / launch pads (it turns them on; they start off)
inline bool lever_works(const Obj& o) { return o.type == "mover" || o.type == "launch" || o.type == "boost"; }
// movers (trackbuild.MOVERS): the stock tracks' moving pieces; a lever (a racer drives into its zone) opens them for a
// time. Sizes: their collision hulls (.col); w across, h up, d along the way it faces
struct MoverKind { const char* key; const char* name; float w, h, d, rise; const char* tip; float secs, swing; };
static const int MOVER_N = 4;
static const MoverKind MOVER_KINDS[MOVER_N] = {
    {"floodgate", "Gate", 13.8f, 15.4f, 0.8f, 15, "Fiona's Castle's floodgate: shut until a lever raises it.", 2.0f, 0},
    {"trapdoor", "Trapdoor", 15.9f, 0.8f, 19.3f, 0, "Swamp's trapdoor: its leaves swing down when a lever opens it.", 0.5f, 90},
    {"bridge", "Drawbridge", 32.0f, 2.0f, 64.0f, 0, "Suburbs' drawbridge: raised it is a jump; a lever lowers it.", 6.0f, 30},
    {"object", "Moving object", 13.8f, 15.4f, 0.8f, 0, "Any game model or your own model, moving the way you set: spinning, sliding, swinging...", 4.0f, 0}};
// the start camera's flight (as trackbuild.intro_pose): its length, and where it is at t seconds (x, y, z, yaw, pitch)
inline float intro_secs(const std::vector<IntroKey>& K) { float t = 0; for (size_t i = 1; i < K.size(); i++) t += std::max(0.1f, K[i].secs); return K.size() == 1 ? 3.0f : t; }
inline void intro_pose(const std::vector<IntroKey>& K, bool smooth, float t, float out[5]) {
    const int n = (int)K.size(); if (!n) return;
    std::vector<std::array<float, 5>> v(n); std::vector<float> T(n, 0.0f);
    for (int i = 0; i < n; i++) {
        float y = K[i].yaw;
        if (i) { const float p = v[i - 1][3]; y = p + remainderf(y - p, 6.2831853f); T[i] = T[i - 1] + std::max(0.1f, K[i].secs); }
        v[i] = {K[i].pos[0], K[i].pos[1], K[i].pos[2], y, K[i].pitch};
    }
    int i = 0; while (i + 2 < n && T[i + 1] <= t) i++;
    if (n < 2 || t <= 0) { for (int c = 0; c < 5; c++) out[c] = v[0][c]; return; }
    if (t >= T[n - 1]) { for (int c = 0; c < 5; c++) out[c] = v[n - 1][c]; return; }
    const float h = T[i + 1] - T[i], u = (t - T[i]) / h, u2 = u * u, u3 = u2 * u;
    auto tan = [&](int j, int c) { return j <= 0 || j >= n - 1 ? 0.0f : (v[j + 1][c] - v[j - 1][c]) / (T[j + 1] - T[j - 1]); };
    for (int c = 0; c < 5; c++)
        out[c] = !smooth ? v[i][c] + (v[i + 1][c] - v[i][c]) * u
                         : (2 * u3 - 3 * u2 + 1) * v[i][c] + (u3 - 2 * u2 + u) * h * tan(i, c) + (3 * u2 - 2 * u3) * v[i + 1][c] + (u3 - u2) * h * tan(i + 1, c);
}
// a moving object's movement at t seconds (its keys, straight or smooth between them; before the first / after the last: theirs)
inline float mo_total(const Obj& o) { return o.mo_keys.empty() ? 0.0f : std::max(0.1f, o.mo_keys.back().t); }
inline void mo_pose(const Obj& o, float t, float mv[3], float tn[3]) {
    for (int i = 0; i < 3; i++) mv[i] = tn[i] = 0;
    const auto& K = o.mo_keys;
    if (K.empty()) return;
    size_t i = 0;
    while (i + 1 < K.size() && K[i + 1].t <= t) i++;
    if (i + 1 >= K.size() || t <= K[i].t) { const MoveKey& k = t <= K[0].t ? K[0] : K[i]; for (int c = 0; c < 3; c++) { mv[c] = k.move[c]; tn[c] = k.turn[c]; } return; }
    float u = (t - K[i].t) / std::max(1e-4f, K[i + 1].t - K[i].t);
    if (o.mv_ease) u = u * u * (3 - 2 * u);
    for (int c = 0; c < 3; c++) { mv[c] = K[i].move[c] + (K[i + 1].move[c] - K[i].move[c]) * u; tn[c] = K[i].turn[c] + (K[i + 1].turn[c] - K[i].turn[c]) * u; }
}
// a point in a mover's frame (x right, y up, z forward) turned by turn (tip forward, turn round, lean; degrees) about piv,
// then moved by mv (as trackbuild.mover_clips: the model's x is mirrored, q = turn_quat(tip, -turn, -lean), v' = v * rows(q))
inline void mv_turn_point(const float turn[3], const float mv[3], const float in[3], const float piv[3], float out[3]) {
    auto q1 = [](int i, float deg, float q[4]) { q[0] = q[1] = q[2] = 0; q[i] = sinf(deg * 0.00872665f); q[3] = cosf(deg * 0.00872665f); };
    auto mul = [](const float a[4], const float b[4], float r[4]) {
        r[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1]; r[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        r[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3]; r[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]; };
    float qx[4], qy[4], qz[4], t[4], q[4];
    q1(0, turn[0], qx); q1(1, -turn[1], qy); q1(2, -turn[2], qz);
    mul(qy, qx, t); mul(qz, t, q);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float M[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                           {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                           {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
    const float v[3] = {-(in[0] - piv[0]), in[1] - piv[1], in[2] - piv[2]};
    float r[3];
    for (int c = 0; c < 3; c++) r[c] = v[0] * M[0][c] + v[1] * M[1][c] + v[2] * M[2][c];
    out[0] = -r[0] + piv[0] + mv[0]; out[1] = r[1] + piv[1] + mv[1]; out[2] = r[2] + piv[2] + mv[2];
}
// a mover part's point (in the mover's frame: x right, y up, z forward; the gate's from its bottom middle, the
// trapdoor's from its middle) at f (0 shut .. 1 open) of its own movement - as trackbuild.mover_clips makes the clip
// (the gate: the model's x is mirrored, turns scaled along the way: q = turn_quat(tip, -turn, -lean), v' = v * rows(q)
// + move; the trapdoor: leaf 0 (z < 0) hinged at its back edge, leaf 1 at its front edge, swinging down by mv_swing /
// mv_swing2; the bridge: its leaves hinged at z -32 / +32, raised mv_swing when shut, flat when open)
// A gate, trapdoor or drawbridge tipped / turned over (its Rotation; user 2026-12-27): the whole of it - its movement too -
// turned about its middle over its spot (mover_pivot: the gate's half height, the middle of a floor's thickness; a model
// of its own: half its height, mo_h) - as trackbuild.mover_place turns its entity.
inline float mover_pivot(const Obj& o) {
    const bool own = !o.file.empty();
    if (o.kind == "floodgate") return own ? o.mo_h / 2 : 7.7f;
    return (own ? -o.mo_h / 2 : o.kind == "bridge" ? -1.0f : 0.4f) * (o.kind == "bridge" ? o.mv_size : 1.0f);
}
inline void mover_stand(const Obj& o, float v[3]) {
    if (o.kind == "object" || (o.roll == 0 && o.pitch == 0)) return;
    const float no[3] = {0, 0, 0}, piv[3] = {0, mover_pivot(o), 0}, tr[3] = {0, 0, o.roll}, tp[3] = {o.pitch, 0, 0}; float a[3];
    mv_turn_point(tr, no, v, piv, a); mv_turn_point(tp, no, a, piv, v);
}
inline void mover_pose(const Obj& o, int part, float f, const float in[3], float out[3]);
inline void mover_point(const Obj& o, int part, float f, const float in[3], float out[3]) { mover_pose(o, part, f, in, out); mover_stand(o, out); }
inline void mover_pose(const Obj& o, int part, float f, const float in[3], float out[3]) {
    if (o.kind == "object") {                            // (a moving object: f of its keys' time, turned about its middle)
        float mv[3], tn[3]; mo_pose(o, f * mo_total(o), mv, tn);
        const float piv[3] = {0, o.mo_h / 2, 0};
        if (o.roll != 0 || o.pitch != 0) {               // (how it stands, its Rotation: turned over, then tipped - as roll_model -
            const float no[3] = {0, 0, 0}, tr[3] = {0, 0, o.roll}, tp[3] = {o.pitch, 0, 0}; float a[3], b[3];   //  its keys turn it from there)
            mv_turn_point(tr, no, in, piv, a); mv_turn_point(tp, no, a, piv, b); mv_turn_point(tn, mv, b, piv, out);
            return;
        }
        mv_turn_point(tn, mv, in, piv, out);
        return;
    }
    const float s = o.mv_ease ? f * f * (3 - 2 * f) : f;
    if (o.kind == "trapdoor" || o.kind == "bridge") {
        const bool br = o.kind == "bridge";
        const MoverKind& mk = MOVER_KINDS[br ? 2 : 1];
        const float sw = o.own_move ? (part == 0 || br ? o.mv_swing : o.mv_swing2) : mk.swing;
        const float u = (br ? sw * (1 - s) : -sw * s) * 0.01745329f, hz = mk.d / 2;   // the leaf's tip up by u
        const float d = part == 0 ? in[2] + hz : hz - in[2];          // from the hinge, inwards
        const float d2 = d * cosf(u) - in[1] * sinf(u), y2 = d * sinf(u) + in[1] * cosf(u);
        out[0] = in[0]; out[1] = y2; out[2] = part == 0 ? -hz + d2 : hz - d2;
        if (br) for (int i = 0; i < 3; i++) out[i] *= o.mv_size;   // (its size: the entity's transform scales all of it)
        return;
    }
    if (!o.own_move) { out[0] = in[0]; out[1] = in[1] + MOVER_KINDS[0].rise * s; out[2] = in[2]; return; }
    auto q1 = [](int i, float deg, float q[4]) { q[0] = q[1] = q[2] = 0; q[i] = sinf(deg * 0.00872665f); q[3] = cosf(deg * 0.00872665f); };
    auto mul = [](const float a[4], const float b[4], float r[4]) {
        r[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1]; r[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        r[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3]; r[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]; };
    float qx[4], qy[4], qz[4], t[4], q[4];
    q1(0, o.mv_turn[0] * s, qx); q1(1, -o.mv_turn[1] * s, qy); q1(2, -o.mv_turn[2] * s, qz);
    mul(qy, qx, t); mul(qz, t, q);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float M[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                           {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                           {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
    const float v[3] = {-in[0], in[1], in[2]};
    float r[3];
    for (int c = 0; c < 3; c++) r[c] = v[0] * M[0][c] + v[1] * M[1][c] + v[2] * M[2][c];
    out[0] = -(r[0] - o.mv_move[0] * s); out[1] = r[1] + o.mv_move[1] * s; out[2] = r[2] + o.mv_move[2] * s;
}
static inline int mover_kind_of(const std::string& k) { for (int i = 0; i < MOVER_N; i++) if (k == MOVER_KINDS[i].key) return i; return 0; }
static const float TIMER_MIN = 1, TIMER_MAX = 600;   // a timer's "every" (trackbuild TIMER_MIN / TIMER_MAX)
static const float LEVER_AW = 9, LEVER_AD = 6;   // a lever's zone, half sizes (across, along): trackbuild LEVER_ZONE
// the piece kit (trackroads PIECE_KINDS / piece_profile / PIECE_LIMITS): ramps and jumps placed anywhere, sitting on
// what is under them; forward (the way up) = (sin yaw, cos yaw)
struct PieceKind { const char* key; const char* name; float w, l, h; const char* tip; };
static const int PIECE_N = 8, PIECE_LOOP = 4, PIECE_BRIDGE = 5, PIECE_SHACK = 6, PIECE_HOUSE = 7;
static const PieceKind PIECE_KINDS[PIECE_N] = {
    {"kicker", "Kicker", 12, 8, 3, "A short, steep jump."},
    {"ramp", "Ramp", 16, 24, 5, "A long jump."},
    {"tabletop", "Table-top", 16, 48, 5, "Up, flat, down."},
    {"bump", "Bump", 14, 12, 1.5f, "A smooth hump."},
    {"loop", "Loop", 10, 24, 24, "Needs a speed pad 30-40 before it."},
    {"bridge", "Bridge", 16, 100, 10, "Up, over, down. A themed one is open under its middle: a road can pass under it."},
    {"shack", "Shack", 10, 8, 4, "A shack in the track's style (height: up to its eaves). The arrow points out of its door."},
    {"house", "House", 14, 12, 8, "A two-floor house in the track's style (height: up to its eaves). The arrow points out of its door."}};
static inline int piece_kind_of(const std::string& k) { for (int i = 0; i < PIECE_N; i++) if (k == PIECE_KINDS[i].key) return i; return 0; }
static inline bool piece_building(int kind) { return kind == PIECE_SHACK || kind == PIECE_HOUSE; }   // (always themed, keep their shape)
static const float BRIDGE_RAMP = 0.38f;    // (trackroads BRIDGE_RAMP: a bridge's way up / down, eased)
// the parts a themed piece can leave off (piecesets.PARTS / KIND_PARTS; user 2026-12-05): its "hide"
struct PiecePart { const char* key; const char* name; const char* tip; };
static const int PIECE_PART_N = 5;
static const PiecePart PIECE_PARTS[PIECE_PART_N] = {
    {"rail", "Railings", "The railings along its high parts."},
    {"posts", "Posts and pillars", "The posts, pillars, columns and lamps beside it."},
    {"props", "Decorations", "The plants, rocks, barrels and the like round it."},
    {"chimney", "Chimney", "Its chimney (the Factory's: the brick stack beside it)."},
    {"porch", "Porch", "What is at its door: a canopy, an awning, steps or a sign."}};
static inline bool piece_has_part(int kind, int part) {
    static const char* K[PIECE_N] = {"rail posts props", "rail posts props", "rail posts props", "posts props", "", "rail posts props",
                                     "chimney porch props", "chimney porch props"};
    return (std::string(" ") + K[kind] + " ").find(std::string(" ") + PIECE_PARTS[part].key + " ") != std::string::npos;
}
static inline bool piece_part_hidden(const std::string& hide, const char* key) {
    return (" " + hide + " ").find(std::string(" ") + key + " ") != std::string::npos;
}
// a loop (trackroads loop_quads): the road round a vertical circle, the way out LOOP_GAP right of the way in
static const float LOOP_GAP = 6, LOOP_RAIL = 1.5f, LOOP_DIV[3] = {2, 4, 6};   // (LOOP_DIVIDER: height, before, after)
static const int LOOP_SEGS = 72;
// a piece's look (piecekit.STYLES, tools/piecesets.py): plain (our wood) or modelled like a track's own scenery (its
// textures, from the player's game), for the kinds it has. The keys are the themes' (themes.json): a new piece takes
// the track's look.
struct PieceStyle { const char* key; const char* name; const char* kinds; const char* tip; };
static const int PIECE_STYLE_N = 12;
static const PieceStyle PIECE_STYLES[PIECE_STYLE_N] = {
    {"", "Plain", "kicker ramp tabletop bump bridge", "Plain wooden boards."},
    {"suburbs", "Suburbs", "kicker ramp tabletop bump bridge shack house", "Far Far Away's gardens: paving between stone garden walls, gate pillars with ball tops,\nwrought-iron railings, planters and bushes."},
    {"swamp", "Swamp", "kicker ramp tabletop bump bridge shack house", "Shrek's swamp: a plank boardwalk with log railings, log posts hung with moss,\nferns, bushes and fallen logs. The bump: a mud mound with grassy edges."},
    {"forest", "Forest", "kicker ramp tabletop bump bridge shack house", "The forest's gingerbread: cobbles, gingerbread walls with candy trim and icing,\ncandy pillars with lollipops, ferns and log piles."},
    {"haunted", "Haunted Woods", "kicker ramp tabletop bump bridge shack house", "A crypt: cobbles, vine-covered stone, tomb panels under the lip, spiked iron fences,\ngargoyle pillars with lanterns, gravestones, dead branches and cobwebs."},
    {"downtown", "Downtown", "kicker ramp tabletop bump bridge shack house", "Far Far Away town: paving, cream brick with arched trim, banners on flagpoles,\nbunting along the sides, planters with yellow bushes, ivy."},
    {"castle", "Fiona's Castle", "kicker ramp tabletop bump bridge shack house", "The castle grounds: paving, white brick, balustrades, fluted columns with topiaries,\nan arched panel and drapes under the lip, brass wall lamps."},
    {"mountain", "Mountain Pass", "kicker ramp tabletop bump bridge shack house", "Snow: cobbles between stone walls under snowy copings with icicles, wooden posts\nwith snow caps, snowy bushes and a snowman. The bump: a snow drift."},
    {"dragonscastle", "Dragon's Castle", "kicker ramp tabletop bump bridge shack house", "A rope bridge: wooden planks, rope railings on posts, castle walls,\nstone columns with braziers, boulders."},
    {"dragonslair", "Dragon's Lair", "kicker ramp tabletop bump bridge shack house", "The dragon's hoard: stone tiles, balustrades, pillars heaped with gold,\ncoin piles, barrels and a shield. The bump: a heap of gold."},
    {"farmland", "Farmland", "kicker ramp tabletop bump bridge shack house", "Hay: barn planks on stacked hay bales, wooden fences, sunflowers, wheat\nand loose bales. The bump: a hay pile."},
    {"factory", "Factory", "kicker ramp tabletop bump bridge shack house", "The Fairy Godmother's factory: the factory's ramp boards, brick walls with gears,\nmetal trims and railings, brick chimney stacks, brass pipes and crates."}};
static inline int piece_style_of(const std::string& s) { for (int i = 0; i < PIECE_STYLE_N; i++) if (s == PIECE_STYLES[i].key) return i; return 0; }
static inline bool piece_style_has(int st, const std::string& kind) {
    const std::string k = std::string(" ") + PIECE_STYLES[st].kinds + " ";
    return k.find(" " + kind + " ") != std::string::npos;
}
static const float PIECE_LIMIT[3][2] = {{4, 60}, {4, 120}, {0.5f, 40}};   // width, length, height (height 12 -> 40, 2026-12-04)
static const float LOOP_LIMIT[3][2] = {{6, 24}, {12, 60}, {12, 60}};       // (a loop: as long as it is high)
static const float BUILDING_LIMIT[3][2] = {{4, 40}, {4, 40}, {2.5f, 24}};  // (trackroads BUILDING_LIMITS)
static inline const float* piece_limit(int kind, int q) { return kind == PIECE_LOOP ? LOOP_LIMIT[q] : piece_building(kind) ? BUILDING_LIMIT[q] : PIECE_LIMIT[q]; }
static inline float piece_profile(int kind, float t, float H) {
    if (kind == 0) return H * t * t;
    if (kind == 1) return H * t;
    if (kind == 2) return H * std::min({1.0f, t / 0.3f, (1.0f - t) / 0.3f});
    if (kind == PIECE_BRIDGE) {                  // (trackroads.piece_profile: eased over 0.3 of the way up / down)
        const float b = 0.3f, s = 1.0f / (1.0f - b), u = std::min(1.0f, std::min(t, 1.0f - t) / BRIDGE_RAMP);
        return H * (u < b ? s * u * u / (2 * b) : u > 1 - b ? 1 - s * (1 - u) * (1 - u) / (2 * b) : s * (u - b / 2));
    }
    if (piece_building(kind)) return H;          // (a box until its model is made)
    return H * (1.0f - cosf(6.2831853f * t)) / 2;
}
// item odds (trackbuild.item_odds_file, port/runtime/itemodds.c): percent per item 1-17, per racer place 1st-6th
// (17: ITEM_ONE_THROW, saved only when used)
struct OddsTable { std::string name = "Track"; bool by_place = true; float p[6][17] = {}; };
// 17 is not a game item: the game's Clobberin' Time (15: 3 uses - swing, swing, throw) given with 1 use, so the first
// press throws it (trackbuild.ONE_THROW, port/runtime/itemodds.c)
static const int ITEM_ONE_THROW = 17, ITEM_LAST = 17;
static const char* ITEM_NAMES[18] = {"Random", "Speed", "Strength", "Cold Aura", "Whirl Wind", "Swamp Gas", "Fairy Dust", "Shield",
                                     "Winter's Chill", "Chicken Bomb", "Frog Balloon", "Pumpkin of Doom", "Jack in the Box", "Dwarf Tossa",
                                     "Suicidal Monkey (cut)", "Clobberin' Time", "Beanstalk", "Clobberin' Time (one throw)"};   // template_pickups.txt (14: "SUICIDAL MONKAAY", never given)
// the game's unused entities (object "unused", its kind; trackbuild.UNUSED_KINDS): code and template.txt settings that no
// stock track places, for testing; area: an area trigger sized by "size" (half width)
struct UnusedKind { const char* key; const char* name; bool area; const char* tip; };
static const int UNUSED_N = 8;
static const UnusedKind UNUSED_KINDS[UNUSED_N] = {
    {"mine", "Mine", false, "EntityMine: a pumpkin bomb (cut dropped item). Goes off when a racer touches it; tested: it bumps the kart but no spin (its settings record is missing)."},
    {"oilslick", "Oil slick", true, "EntityOilSlick: an area that reacts when racers enter it (it uses the lab tech model and a particle puff)."},
    {"particles", "Particle trigger", true, "EntityParticleTrigger: particles (chicken trail) while a racer is inside its area."},
    {"glow", "Glow volume", true, "EntityGlowVolume: changes the screen glow while you are inside its area."},
    {"dismount", "Vehicle dismount", true, "EntityVehicleDismount: a parking bay where the rider gets off / on the vehicle. Its marker model is not in the game."},
    {"switch", "Switch", false, "EntitySwitch: an on/off button racers hit. Its models are not in the game (may be invisible)."},
    {"sewerrat", "Sewer rat", false, "EntitySewerRat: a rat that leaps out of a manhole. Its model is not in the game (may be invisible)."},
    {"vulture", "Vulture", false, "EntityVulture: flies a loop round where it is placed. Its model (a witch) is not in the game (may be invisible)."}};
inline int unused_kind_of(const std::string& k) { for (int i = 0; i < UNUSED_N; i++) if (k == UNUSED_KINDS[i].key) return i; return 0; }
// ambient sounds (object "sound", its kind; trackbuild.AMBIENT_SOUNDS): looping samples of the stock world banks, full
// volume within `near` (the sample's own distance), fading past it
struct AmbientSound { const char* key; const char* name; float full; bool once = false; };   // once: ONESHOT_SOUNDS
static const AmbientSound AMBIENT[] = {
    {"lake", "Lake (lapping water)", 40}, {"river", "River", 30}, {"stream", "Stream", 50}, {"waterfall", "Waterfall", 50},
    {"geyser", "Geyser", 20}, {"lava_flow", "Lava flow", 30}, {"lava_erupt", "Lava eruptions", 30}, {"windmill", "Windmill", 60},
    {"waterwheel", "Water wheel", 50}, {"bigwheel", "Creaking big wheel", 50}, {"cyclone", "Whirlwind", 100},
    {"crowd", "Crowd cheering", 30}, {"beans", "Little crowd cheering", 25}, {"fireworks", "Fireworks", 40},
    {"flute", "Flute tune", 20}, {"rats", "Rats", 20}, {"boulder", "Rolling boulder", 100}, {"cart", "Horse cart", 50},
    {"bubbling", "Bubbling potion", 20},
    {"floodgate", "Floodgate opening", 50, true},
    {"drawbridge", "Drawbridge lowering", 80, true},
    {"drawbridge_shut", "Drawbridge slamming shut", 80, true},
    {"trapdoor", "Trapdoor", 90, true},
    {"lever", "Lever", 50, true},
    {"boot", "Giant boot opening", 50, true},
    {"frog", "Giant frog", 50, true},
    {"sheep", "Sheep", 25, true},
    {"log_swing", "Swinging log", 50, true},
    {"log_hit", "Log hit", 50, true},
    {"avalanche", "Avalanche", 100, true},
    {"rock_impact", "Rock impact", 25, true},
    {"lavaball_launch", "Lava ball launch", 100, true},
    {"lavaball_hit", "Lava ball impact", 70, true},
    {"statue_hammer", "Statue hammer", 70, true},
    {"chandelier", "Chandelier crash", 20, true},
    {"ice_crack", "Ice crack", 7, true},
    {"splat", "Splat", 50, true},
    {"pottery", "Pottery smash", 50, true},
    {"ghost", "Ghost wail", 50, true},
    {"evil_tree", "Evil tree", 50, true},
    {"troll", "Troll roar", 30, true},
    {"peasant", "Peasant shout", 50, true},
    {"knight", "Knight shout", 20, true},
    {"giant_step", "Giant footstep", 100, true}};
static const int N_AMBIENT = (int)(sizeof AMBIENT / sizeof AMBIENT[0]);
static inline const AmbientSound* ambient_of(const std::string& k) { for (auto& a : AMBIENT) if (k == a.key) return &a; return nullptr; }
// particle effects (object "effect", its kind: the game's EntityParticleEmitter effect, template_particles.txt; user
// 2026-12-09 "Particle effect support"): ones that keep going, then one-shot bursts (each start: fireworks every few s)
struct EffectKind { const char* key; const char* name; bool burst; uint32_t col; float h; };   // (col, h: the editor's marker)
static const EffectKind EFFECTS[] = {
    {"Flame1", "Fire", false, 0xFF8030FFu, 8}, {"Flame2", "Fire, bursting", false, 0xFF6020FFu, 8}, {"Flame3", "Torch flame", false, 0xFFA040FFu, 4},
    {"FlameCandle", "Candle", false, 0xFFD070FFu, 2}, {"HydraFire", "Fireballs", false, 0xFF5020FFu, 10},
    {"Lava_Blobs", "Lava blobs", false, 0xFF4010FFu, 30}, {"Lava_Steam", "Lava smoke", false, 0xB08070FFu, 20},
    {"Steam", "Steam", false, 0xD8D8D8FFu, 20}, {"Steam2", "Steam, thin", false, 0xD8D8D8FFu, 20},
    {"GeyserSteam", "Geyser steam", false, 0xE0E8F0FFu, 30}, {"GeyserSteam2", "Geyser steam, small", false, 0xE0E8F0FFu, 15},
    {"MudGeyser", "Mud geyser", false, 0x806040FFu, 14}, {"MudGeyser2", "Mud geyser spray", false, 0x806040FFu, 14},
    {"WaterSpray", "Water spray", false, 0x80C0FFFFu, 10}, {"WaterSpray2", "Water spray, small", false, 0x80C0FFFFu, 6},
    {"WaterMist", "Water mist", false, 0xB0D8FFFFu, 8}, {"WaterMist2", "Water mist, small", false, 0xB0D8FFFFu, 5},
    {"SmokeGrey", "Smoke, grey", false, 0xA0A0A0FFu, 30}, {"SmokeOrange", "Smoke, orange", false, 0xFF9030FFu, 30},
    {"SmokeGreen", "Smoke, green", false, 0x60D060FFu, 30}, {"SmokePink", "Smoke, pink", false, 0xFF80C0FFu, 30},
    {"SmokePurple", "Smoke, purple", false, 0xA060E0FFu, 30}, {"CheckpointCircle", "Smoke ring", false, 0xC0C0C0FFu, 6},
    {"FrogBalloonGas", "Swamp gas", false, 0x90C060FFu, 6}, {"Gnome_Trail", "Dust cloud", false, 0xC0A880FFu, 4},
    {"GoldSparkle", "Gold sparkles", false, 0xFFD040FFu, 3}, {"GenieBottleSparkles", "Slow sparkles", false, 0xFFF0A0FFu, 6},
    {"BoostMagic", "Pixie dust", false, 0xFFE070FFu, 4}, {"JumpMagic", "Jump pad magic", false, 0x80E0FFFFu, 4},
    {"FrogBalloonSparkles", "Rainbow sparkles", false, 0xFF80FFFFu, 4}, {"BeanTubIndicator", "Rainbow fountain", false, 0xC080FFFFu, 6},
    {"ParkingBay", "Magic ring", false, 0xC080FFFFu, 6}, {"FinalCheckpoint", "Finish magic", false, 0xFFE0A0FFu, 6},
    {"ChickenTrail", "Feathers", false, 0xF0F0E0FFu, 4}, {"StrengthA", "Rage", false, 0xFF4040FFu, 4},
    {"FireWork_Red", "Firework, red", true, 0xFF4040FFu, 6}, {"FireWork_Blue", "Firework, blue", true, 0x4080FFFFu, 6},
    {"FireWork_Yellow", "Firework, yellow", true, 0xFFE040FFu, 6}, {"WheatBurst", "Wheat burst", true, 0xE0C060FFu, 6},
    {"BarrelBang", "Smoke puff", true, 0xC0C0C0FFu, 6}, {"BarrelWoodChunks", "Wood chips", true, 0xA07040FFu, 6},
    {"PumpkinExplodeBits", "Pumpkin bits", true, 0xFF9020FFu, 6}, {"ChickenExplodeFeathers", "Feather burst", true, 0xF0F0E0FFu, 6},
    {"SwampTrollExplosionMine", "Explosion", true, 0xFF6020FFu, 6}, {"FrogBalloonExplodeGas", "Gas burst", true, 0x90C060FFu, 6},
    {"ColdSnapRays", "Snowflakes burst", true, 0xD0F0FFFFu, 6}, {"Jack_Vanish2", "Magic vanish", true, 0xFFF0A0FFu, 6}};
static const int N_EFFECTS = (int)(sizeof EFFECTS / sizeof EFFECTS[0]);
static inline const EffectKind* effect_of(const std::string& k) { for (auto& a : EFFECTS) if (k == a.key) return &a; return nullptr; }
// how many recordings a one-shot kind has (trackbuild ONESHOT_VARIANTS + 1)
static inline int oneshot_recordings(const std::string& k) {
    static const std::pair<const char*, int> R[] = {{"sheep", 2}, {"log_swing", 2}, {"avalanche", 3}, {"rock_impact", 3}, {"ice_crack", 3},
                                                    {"splat", 2}, {"evil_tree", 2}, {"peasant", 2}, {"knight", 2}, {"giant_step", 2}};
    for (auto& r : R) if (k == r.first) return r.second;
    return 1;
}
static const char* SUBURBS_BREAKABLES[5] = {"DestPlanter1", "DestPostBox", "DestRowBoat", "DestStreetLight", "DestUmbrella"};
// the Ground tool's edits (trackbuild.ground_edits) on the terrain grid: vertex (i, j) at (i, j) * GROUND_CELL, cell
// (i, j) from there; raise = added to the ground's height, level = the ground's height (flatten), paint = a texture
// ("<level>:<name>", index into tex); cells = the ground placed by hand (a track without the automatic ground)
static float GROUND_CELL = 20.0f;                // (the track's "ground_cell": set as the ground is built, Ground::build)
static const float GROUND_CELLS[3] = {20.0f, 10.0f, 5.0f};   // the grids to choose from (trackbuild GROUND_CELLS)
static inline float ground_cell_of(float c) { float b = GROUND_CELLS[0]; for (float g : GROUND_CELLS) if (std::fabs(g - c) < std::fabs(b - c)) b = g; return b; }
// a painted surface's code (GroundEdits.surf): the game's material id 0-63, or a custom surface - its top speed 0-200 %
// of a normal road's and its grip (friction) 0-100 % of a normal road's (trackbuild CUSTOM_SURFACES; the port's
// surfaces.c gives it the game's material slot the exporter picks)
static const int SURF_CUSTOM = 100000;
static inline int surf_custom(int speed, int fric) { return SURF_CUSTOM + std::clamp(speed, 0, 200) * 1000 + std::clamp(fric, 0, 100); }
static inline bool surf_is_custom(int c) { return c >= SURF_CUSTOM; }
static inline int surf_speed(int c) { return (c - SURF_CUSTOM) / 1000; }
static inline int surf_fric(int c) { return (c - SURF_CUSTOM) % 1000; }
// a wall on one side of a placed cell (the Ground tool's Edges mode, user 2026-12-10: "Rework Edge of the ground ... Should
// not affect every ground that there is. Maybe a selection mode to where put walls with adjustment settings"): style 0 an
// invisible wall, 1 a fence (the look's wall), 2 rocks; h its height as seen (fence / rocks), wall: how high it stops racers,
// depth: how far it reaches below the ground's edge
struct EdgeSet { int style = 1; float h = 5, wall = 30, depth = 1;
                 bool operator==(const EdgeSet& o) const { return style == o.style && h == o.h && wall == o.wall && depth == o.depth; } };
struct GroundEdits {
    std::map<std::pair<int, int>, float> raise, level;
    std::map<std::pair<int, int>, int> paint;
    std::vector<std::string> tex;
    std::vector<char> tex_soft;          // per tex entry: painted with "Soft edges" on ("paint_soft": the entries' indices; user
                                         // 2026-12-10, soft edges only where painted so, not the ground there already)
    std::vector<uint32_t> tex_tint;      // per tex entry: a tint 0xRRGGBB multiplied into it (0xFFFFFF: none; "paint_tint"
                                         // [[entry, r, g, b]]; user 2026-12-11, "Tint color for textures")
    struct Colour { uint8_t r = 255, g = 255, b = 255, a = 128; bool soft = false;
                    bool operator==(const Colour& o) const { return r == o.r && g == o.g && b == o.b && a == o.a && soft == o.soft; } };
    std::vector<Colour> colours;         // the colour-only paint ("colour_list" [[r, g, b, opacity 0..255, soft]]; user 2026-12-11,
    std::map<std::pair<int, int>, int> colour;   // "Texture that is just a color and opacity slider ... on top of already painted
                                         // texture"): cell -> its colour, a see-through layer over the cell's texture ("colour")
    std::set<std::pair<int, int>> cells;
    std::set<std::pair<int, int>> back;  // backdrop ("back"): placed cells that are seen and not driven on (no collision)
    std::map<std::pair<int, int>, char> corner;   // the Cut corners brush ("corners" [[i, j, 1 cut / 0 square]]): a placed cell
                                         // at an outside corner cut along its diagonal or kept square; cells not in it follow
                                         // "ground_border" (user 2026-12-10, "manually select which polygon has cut corners")
    std::set<std::pair<int, int>> join;  // joined to the roads ("join"; the Ground tool's "Join to the road's edge"): placed
                                         // cells whose corners on a road are moved onto its edge (ground.h ground_join_at)
    std::set<std::pair<int, int>> free;  // unstitched ("free"; the Ground tool's Stitch mode, Unstitch): placed cells on or by a
                                         // road that are never held under it - ground of their own, at the verge's height to
                                         // start with, raised over the road as the user likes (ground.h Ground.build;
                                         // trackworld FREE; 2026-12-05, user: "It also needs way to unstitch as I'd like
                                         // some geometry be slightly above a road so I can make a path go over the road")
    std::map<std::pair<int, int>, int> surf;   // painted surfaces ("surface"; the Ground tool's Surface mode, 2026-12-08: user, "A paint
                                         // tool could be used to paint over geometry that changes the surface"): cell -> the game's
                                         // material id (SURFACES), or a custom one: surf_custom(speed %, friction %)
    std::map<std::pair<int, int>, int> coarse;   // ground groups ("coarse"; the Ground tool's Grid size, 2026-12-09: user, "group
                                         // different parts of ground so some can use the setting of 5 and some the setting of
                                         // 20"): cell -> k (2 or 4), its area's grid k times the Ground grid; whole aligned
                                         // blocks (i / k * k ..). Heights there follow the blocks' corners and a block that is
                                         // all ground of one kind is one polygon (ground.h coarse_apply, trackworld.COARSE)
    std::set<std::pair<int, int>> unshape;   // a terrain shape's own cells taken away by hand ("unshape"; Remove, 2026-12-09:
                                         // user, "Ground can't be stitched, reshaped nor removed": the shapes' ground could not
                                         // be removed); placing them again brings them back (trackbuild.ground_grid)
    std::map<std::array<int, 3>, EdgeSet> edges;   // walls on the placed ground's edge ("edges" [[i, j, side, style, h, wall,
                                         // depth]]): cell (i, j)'s side 0 -z, 1 +x, 2 +z, 3 -x (trackbuild placed_ground)
    bool empty() const { return raise.empty() && level.empty() && paint.empty() && cells.empty() && surf.empty() && coarse.empty() && unshape.empty() && edges.empty() && colour.empty(); }
    bool operator==(const GroundEdits& o) const {
        return raise == o.raise && level == o.level && paint == o.paint && tex == o.tex && tex_soft == o.tex_soft && cells == o.cells && back == o.back && corner == o.corner &&
               join == o.join && free == o.free && surf == o.surf && coarse == o.coarse && unshape == o.unshape && edges == o.edges &&
               tex_tint == o.tex_tint && colours == o.colours && colour == o.colour;
    }
    int tex_index(const std::string& t, bool soft = false, uint32_t tint = 0xFFFFFFu) {
        tex_soft.resize(tex.size(), 0); tex_tint.resize(tex.size(), 0xFFFFFFu);
        for (int k = 0; k < (int)tex.size(); k++) if (tex[k] == t && (bool)tex_soft[k] == soft && tex_tint[k] == tint) return k;
        tex.push_back(t); tex_soft.push_back(soft); tex_tint.push_back(tint); return (int)tex.size() - 1;
    }
    bool soft_at(int k) const { return k >= 0 && k < (int)tex_soft.size() && tex_soft[k]; }
    uint32_t tint_at(int k) const { return k >= 0 && k < (int)tex_tint.size() ? tex_tint[k] : 0xFFFFFFu; }
    int colour_index(const Colour& c) {                  // (PAINT_COLOUR + this: the Texture brush paints the colour layer)
        for (int k = 0; k < (int)colours.size(); k++) if (colours[k] == c) return k;
        colours.push_back(c); return (int)colours.size() - 1;
    }
};
// a texture by rule (project "ground_rules", trackbuild.ground_edits): the ground's cells that were not painted by hand
// take the first rule's texture that holds: steeper than `value` degrees, higher or lower than the height `value`
struct GroundRule { std::string tex; int when = 0; float value = 20; };
static const char* RULE_KINDS[3] = {"steeper", "higher", "lower"};
// the Ground tool's terrain shapes (project "terrain"; trackbuild TERRAIN_KINDS, terrain_list, _terrain_r, _terrain_f,
// terrain_cells, terrain_shapes: the same sums in doubles, keep them in sync): a hill, plateau, ridge, valley, crater
// or terraces placed like an object; each adds its height to the ground as made, under the edits. Their values sit on
// steps the project file holds exactly (place, sizes and height 1/8, facing 0.5 degrees, flat top 1/64).
enum { TS_HILL, TS_PLATEAU, TS_RIDGE, TS_VALLEY, TS_CRATER, TS_TERRACES, TS_KINDS };
static const char* const TERRAIN_KEYS[TS_KINDS] = {"hill", "plateau", "ridge", "valley", "crater", "terraces"};
static const char* const TERRAIN_NAMES[TS_KINDS] = {"Hill", "Plateau", "Ridge", "Valley", "Crater", "Terraces"};
static const float TERRAIN_DEF[TS_KINDS][4] = {{80, 80, 30, 0}, {120, 120, 12, 0.6f}, {50, 200, 25, 0},   // width, length, height, flat top
                                               {60, 200, -15, 0.3f}, {120, 120, -12, 0.35f}, {160, 160, 24, 0}};
static const float TERRAIN_SIZE_MIN = 10, TERRAIN_SIZE_MAX = 2000, TERRAIN_HEIGHT_MAX = 250, TERRAIN_TOP_MAX = 0.9f;
static const int TERRAIN_STEPS_MIN = 2, TERRAIN_STEPS_MAX = 10;
struct TerrainShape {
    int kind = TS_HILL;
    float x = 0, z = 0, yaw = 0, width = 80, length = 80, height = 30, top = 0;
    int steps = 4;
    bool ground = true;                  // it brings its own ground (the cells under it are placed too)
    // tipped and lifted (user 2026-12-11: "ground should be able to be tilted, tipped over or rotated upside down"):
    // pitch (its front down) and roll (its right side up), degrees, as a basic shape's; tilted 60 degrees or less it
    // stays in the ground as a slope (terrain_dy: its middle part tilted, its edge still on the ground; y lifts its
    // middle the same way), past that a piece of its own (terrain_free: a mesh with its own collision, y its base's
    // middle's height in the world)
    float y = 0, pitch = 0, roll = 0;
};
static inline bool terrain_free(const TerrainShape& s) {
    return std::cos(s.pitch * (3.14159265358979323846 / 180.0)) * std::cos(s.roll * (3.14159265358979323846 / 180.0)) < 0.5 - 1e-6;
}
static inline float terrain_q(float v, float step) { return std::nearbyint(v / step) * step + 0.0f; }   // (+ 0: never -0)
static inline void terrain_snap(TerrainShape& s) {      // its values onto their steps, inside their limits
    s.kind = std::clamp(s.kind, 0, TS_KINDS - 1);
    s.x = terrain_q(s.x, 0.125f); s.z = terrain_q(s.z, 0.125f);
    s.width = std::clamp(terrain_q(s.width, 0.125f), TERRAIN_SIZE_MIN, TERRAIN_SIZE_MAX);
    s.length = std::clamp(terrain_q(s.length, 0.125f), TERRAIN_SIZE_MIN, TERRAIN_SIZE_MAX);
    s.height = std::clamp(terrain_q(s.height, 0.125f), -TERRAIN_HEIGHT_MAX, TERRAIN_HEIGHT_MAX);
    s.top = std::clamp(terrain_q(s.top, 1.0f / 64), 0.0f, 57.0f / 64);
    s.steps = std::clamp(s.steps, TERRAIN_STEPS_MIN, TERRAIN_STEPS_MAX);
    float a = terrain_q(s.yaw, 0.5f); while (a > 180) a -= 360; while (a <= -180) a += 360; s.yaw = a;
    s.y = std::clamp(terrain_q(s.y, 0.125f), -2000.0f, 2000.0f);
    for (float* t : {&s.pitch, &s.roll}) { float b = terrain_q(*t, 0.5f); while (b > 180) b -= 360; while (b <= -180) b += 360; *t = b; }
}
// the Ground tool's painted paths (project "ground_paths"; trackbuild path_list: the same checks): a strip with a texture
// laid on the ground along a smooth line through its points (ground.h path_ribbon), its sides fading out over `soft` of
// its half width; "surface": racers drive on it as on its texture (2026-12-05, user: "Could there be an alternative way
// to paint road paths on the ground? I want to make a small path go across to skip the hairpin portion of the road")
static const float PATH_W_MIN = 1, PATH_W_MAX = 80, PATH_T_MIN = 0.5f, PATH_T_MAX = 200;
struct GroundPath {
    std::vector<std::array<float, 2>> pts;   // x, z (on steps of 1/64)
    float width = 6, soft = 0.35f, tile = 6;
    float tile_w = 6;                        // its texture's size across ("tile_w"; tile: along it; UX 13)
    float mv[3] = {0, 0, 0};                 // its texture moved and turned ("tex_move"; uv_move)
    bool tile_ln = true;                     //   ... chained to tile ("tile_link")
    std::string tex;
    bool surface = true;
};
static inline void path_tidy(GroundPath& p) {            // trackbuild.path_list: the limits; points 0.01 apart at least
    p.width = std::clamp(p.width, PATH_W_MIN, PATH_W_MAX); p.soft = std::clamp(p.soft, 0.0f, 1.0f); p.tile = std::clamp(p.tile, PATH_T_MIN, PATH_T_MAX);
    p.tile_w = p.tile_ln ? p.tile : std::clamp(p.tile_w, PATH_T_MIN, PATH_T_MAX);
    std::vector<std::array<float, 2>> q;
    for (auto& a : p.pts) if (q.empty() || std::hypot(a[0] - q.back()[0], a[1] - q.back()[1]) >= 0.01f) q.push_back(a);
    p.pts = q;
}
static inline TerrainShape terrain_new(int kind, float x, float z) {
    TerrainShape s; s.kind = std::clamp(kind, 0, TS_KINDS - 1); s.x = x; s.z = z;
    s.width = TERRAIN_DEF[s.kind][0]; s.length = TERRAIN_DEF[s.kind][1]; s.height = TERRAIN_DEF[s.kind][2]; s.top = TERRAIN_DEF[s.kind][3];
    terrain_snap(s);
    return s;
}
struct TerrainEval { int kind; double x, z, cs, sn, a, b, h, top, R; int steps; bool own; double ly = 0, tu = 0, tv = 0; bool free = false; };   // (trackbuild.terrain_list)
static inline TerrainEval terrain_eval(const TerrainShape& s) {
    TerrainEval e;
    e.kind = std::clamp(s.kind, 0, TS_KINDS - 1);
    e.a = std::max(10.0, std::min(2000.0, (double)s.width)) / 2; e.b = std::max(10.0, std::min(2000.0, (double)s.length)) / 2;
    e.h = std::max(-250.0, std::min(250.0, (double)s.height));
    e.top = std::max(0.0, std::min(0.9, (double)s.top));
    e.steps = std::clamp(s.steps, TERRAIN_STEPS_MIN, TERRAIN_STEPS_MAX);
    double yaw = std::fmod((double)s.yaw, 360.0); if (yaw < 0) yaw += 360.0;
    const double q = yaw / 90.0;
    if (q == std::floor(q)) {                            // (right angles: exact)
        static const double CS[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        e.cs = CS[(int)q % 4][0]; e.sn = CS[(int)q % 4][1];
    } else { const double r = yaw * (3.14159265358979323846 / 180.0); e.cs = std::cos(r); e.sn = std::sin(r); }
    e.x = s.x; e.z = s.z; e.own = s.ground; e.R = std::hypot(e.a, e.b);
    e.free = terrain_free(s);
    if (!e.free) {                                       // (a slope: its middle part lifted and tilted)
        const double D = 3.14159265358979323846 / 180.0;
        e.ly = s.y; e.tu = s.roll != 0 ? std::tan(s.roll * D) : 0.0; e.tv = s.pitch != 0 ? std::tan(s.pitch * D) : 0.0;
    }
    return e;
}
static inline double terrain_sm(double t) { t = std::max(0.0, std::min(1.0, t)); return t * t * (3.0 - 2.0 * t); }
// how far out of a shape the spot u across, v along is (0 its middle, 1 its edge)
static inline double terrain_r(int kind, double u, double v, double a, double b) {
    if (kind == TS_PLATEAU) { const double ua = u / a, vb = v / b; return std::sqrt(std::sqrt(ua * ua * ua * ua + vb * vb * vb * vb)); }
    if ((kind == TS_RIDGE || kind == TS_VALLEY) && b > a) { const double dv = std::max(0.0, std::fabs(v) - (b - a)); return std::sqrt(u * u + dv * dv) / a; }
    const double ua = u / a, vb = v / b;
    return std::sqrt(ua * ua + vb * vb);
}
// the share of its height at r (a crater: 1 its floor, under 0 its rim)
static inline double terrain_f(int kind, double r, double top, int steps) {
    if (r >= 1.0) return 0.0;
    if (kind == TS_TERRACES) { const double q = (1.0 - r) * steps, k = std::floor(q); return std::min(1.0, (k + terrain_sm((q - k) / 0.3)) / steps); }
    if (kind == TS_CRATER) {
        const double e = 0.72, m = 0.8, hw = 0.2, rim = 0.35;
        const double f = r < e ? terrain_sm((e - r) / (e * (1.0 - top))) : 0.0, g = 1.0 - std::fabs(r - m) / hw;
        return f - rim * (g > 0.0 ? terrain_sm(g) : 0.0);
    }
    return terrain_sm((1.0 - r) / (1.0 - top));
}
static inline double terrain_r_at(const TerrainEval& e, double x, double z) {
    const double dx = x - e.x, dz = z - e.z;
    return terrain_r(e.kind, dx * e.cs - dz * e.sn, dx * e.sn + dz * e.cs, e.a, e.b);
}
// (the pieces of their own, terrain_free, are left out: they are not in the ground)
static inline std::vector<TerrainEval> terrain_evals(const std::vector<TerrainShape>& v) { std::vector<TerrainEval> o; for (auto& s : v) if (!terrain_free(s)) o.push_back(terrain_eval(s)); return o; }
// the height a shape adds at u across, v along (r: terrain_r there): its profile, and its lift and tilt (their share:
// 1 over its flat top, down to 0 at its edge)
static inline double terrain_add(const TerrainEval& e, double u, double v, double r) {
    if (r >= 1.0) return 0.0;
    double out = e.h * terrain_f(e.kind, r, e.top, e.steps);
    if (e.ly != 0.0 || e.tu != 0.0 || e.tv != 0.0) out += terrain_sm((1.0 - r) / (1.0 - e.top)) * (e.ly + u * e.tu - v * e.tv);
    return out;
}
// the height the shapes add at (x, z)
static inline double terrain_dy(const std::vector<TerrainEval>& sh, double x, double z) {
    double out = 0.0;
    for (const TerrainEval& e : sh) {
        const double dx = x - e.x, dz = z - e.z;
        if (dx > e.R || dx < -e.R || dz > e.R || dz < -e.R) continue;
        const double u = dx * e.cs - dz * e.sn, v = dx * e.sn + dz * e.cs;
        out += terrain_add(e, u, v, terrain_r(e.kind, u, v, e.a, e.b));
    }
    return out;
}
// the ground cells (C wide) the shapes bring with them: those whose middle is inside one, and the one under its middle
static inline void terrain_cells(const std::vector<TerrainEval>& sh, double C, std::set<std::pair<int, int>>& out) {
    for (const TerrainEval& e : sh) {
        if (!e.own) continue;
        out.insert({(int)std::floor(e.x / C), (int)std::floor(e.z / C)});
        for (int i = (int)std::floor((e.x - e.R) / C); i <= (int)std::floor((e.x + e.R) / C); i++)
            for (int j = (int)std::floor((e.z - e.R) / C); j <= (int)std::floor((e.z + e.R) / C); j++) {
                const double dx = (i + 0.5) * C - e.x, dz = (j + 0.5) * C - e.z;
                if (terrain_r(e.kind, dx * e.cs - dz * e.sn, dx * e.sn + dz * e.cs, e.a, e.b) <= 1.0 + 1e-9) out.insert({i, j});
            }
    }
}
// a shape's outline (its edge, r = 1), n points round it: u across, v along
static inline void terrain_outline(const TerrainEval& e, int n, std::vector<std::pair<double, double>>& uv) {
    uv.clear();
    for (int k = 0; k < n; k++) {
        const double th = 6.283185307179586 * k / n, c = std::cos(th), s = std::sin(th);
        double u, v;
        if (e.kind == TS_PLATEAU) { u = e.a * (c < 0 ? -1 : 1) * std::sqrt(std::fabs(c)); v = e.b * (s < 0 ? -1 : 1) * std::sqrt(std::fabs(s)); }
        else if ((e.kind == TS_RIDGE || e.kind == TS_VALLEY) && e.b > e.a) { u = e.a * c; v = e.a * s + (s < 0 ? -1 : 1) * (e.b - e.a); }
        else { u = e.a * c; v = e.b * s; }
        uv.push_back({u, v});
    }
}
static inline void terrain_world(const TerrainEval& e, double u, double v, float* x, float* z) {   // (u across, v along) -> the world
    *x = (float)(e.x + u * e.cs + v * e.sn); *z = (float)(e.z - u * e.sn + v * e.cs);
}
// a tipped-over shape's own piece (terrain_free; trackbuild.terrain_free_polys: the same): its faces in its own space
// (u across, y up from its base, v along; triangles, wound counter-clockwise seen from outside): its top as the ground
// would have it, a flat bottom TERRAIN_FREE_THICK under its lowest point, and its sides
static const double TERRAIN_FREE_THICK = 3.0;
static const int TERRAIN_FREE_SEGS = 32;
static inline void terrain_free_polys(const TerrainShape& s, std::vector<std::array<double, 9>>& out) {
    out.clear();
    TerrainEval e = terrain_eval(s);
    std::vector<std::pair<double, double>> ol; terrain_outline(e, TERRAIN_FREE_SEGS, ol);
    const int N = TERRAIN_FREE_SEGS, K = e.kind == TS_TERRACES ? std::max(12, e.steps * 4) : 12;
    auto top = [&](double u, double v) { return e.h * terrain_f(e.kind, terrain_r(e.kind, u, v, e.a, e.b), e.top, e.steps); };
    std::vector<std::array<double, 3>> P((size_t)K * N + 1);
    P[0] = {0.0, top(0, 0), 0.0};
    double lo = std::min(0.0, P[0][1]);
    for (int k = 1; k <= K; k++)
        for (int i = 0; i < N; i++) {
            const double sc = (double)k / K, u = ol[i].first * sc, v = ol[i].second * sc;
            auto& q = P[1 + (size_t)(k - 1) * N + i]; q = {u, k == K ? 0.0 : top(u, v), v};
            lo = std::min(lo, q[1]);
        }
    const double y0 = lo - TERRAIN_FREE_THICK;
    auto at = [&](int k, int i) { return k == 0 ? P[0] : P[1 + (size_t)(k - 1) * N + ((i % N) + N) % N]; };
    auto tri = [&](std::array<double, 3> a, std::array<double, 3> b, std::array<double, 3> c, double ox, double oy, double oz) {
        const double e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        if (n[0] * ox + n[1] * oy + n[2] * oz < 0) std::swap(b, c);   // (outwards: the way given)
        out.push_back({a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]});
    };
    for (int i = 0; i < N; i++) tri(at(0, 0), at(1, i), at(1, i + 1), 0, 1, 0);
    for (int k = 1; k < K; k++)
        for (int i = 0; i < N; i++) { tri(at(k, i), at(k, i + 1), at(k + 1, i + 1), 0, 1, 0); tri(at(k, i), at(k + 1, i + 1), at(k + 1, i), 0, 1, 0); }
    const std::array<double, 3> bc = {0.0, y0, 0.0};
    for (int i = 0; i < N; i++) {
        const auto a = at(K, i), b = at(K, i + 1), a0 = std::array<double, 3>{a[0], y0, a[2]}, b0 = std::array<double, 3>{b[0], y0, b[2]};
        tri(bc, a0, b0, 0, -1, 0);
        const double ox = (a[0] + b[0]) / 2, oz = (a[2] + b[2]) / 2;
        tri(a, b, b0, ox, 0, oz); tri(a, b0, a0, ox, 0, oz);
    }
}
// a tipped-over shape's own point (u, y, v) in the world: turned over (roll), tipped (pitch) about its base's middle,
// turned (yaw), its base's middle at (x, y, z) (as trackshape.placer turns a basic shape)
static inline void terrain_free_world(const TerrainShape& s, const TerrainEval& e, const double* p, float* w) {
    const double D = 3.14159265358979323846 / 180.0, cr = std::cos(s.roll * D), sr = std::sin(s.roll * D), ct = std::cos(s.pitch * D), st = std::sin(s.pitch * D);
    const double qx = p[0] * cr - p[1] * sr, qy = p[0] * sr + p[1] * cr, qz = p[2];
    const double y2 = qy * ct - qz * st, z2 = qy * st + qz * ct;
    w[0] = (float)(s.x + qx * e.cs + z2 * e.sn); w[1] = (float)(s.y + y2); w[2] = (float)(s.z - qx * e.sn + z2 * e.cs);
}
// a link of the Logic nodes (the Advanced view): an output of one thing to an input of another; refs "race", "o<id>"
// (an object's id), "h<id>" (a hazard's); pins in plain words (trackbuild LINK_OUT / LINK_IN)
struct Link { std::string from, out, to, in; };
struct Layer { std::string name; bool hidden = false, locked = false; };   // the editor's layers ("layers"; an object's "layer")
struct Track {
    std::string name = "New track", id, author;
    int laps = 3;
    bool scenery = true;                 // houses, trees and hills around the track
    std::vector<Road> roads = {Road{}};
    std::vector<Room> rooms;
    std::vector<Hazard> hazards;
    std::vector<Zone> zones;
    bool auto_items = false;             // the automatic rows of item boxes along the race route (off by default: user 2026-12-10)
    int ground = -1;                     // the hills and grass round the track: -1 = with "scenery", 0 off, 1 on
    std::string look, ground_look;       // the roads' and the ground's looks (themes.json keys; empty = the circuit / the roads')
    std::string ground_surface;          // the open ground's collision material (trackbuild SURFACES key); empty = its look's
    float play_margin = 150;             // off-road: the ground is drivable this far past an open road's verge (trackbuild PLAY_MARGIN)
    int edge_style = 3;                  // the edge of the ground as seen: 0 an invisible wall, 1 fence (the look's wall), 2 rocks, 3 none:
                                         // racers past the ground fall (trackbuild EDGE_STYLES; a project without it: none)
    bool ground_auto = false;            // the ground all round the track, made automatically (a project without "ground_auto": on, as
                                         // before); off: only the ground placed by hand (ground_edits.cells)
    float ground_cell = 10;              // the ground's grid (trackbuild GROUND_CELLS; a project without "ground_cell": 20)
    int test_mode = 0, test_char = 0;    // the Test's Quick Race (0) / Time Trial (1) and character ("editor_test": {"mode", "char"})
    float ai_catchup = 1, ai_reverse = 1;   // the AI's catch-up when behind / ahead ("ai_catchup", "ai_reverse_catchup": the level
                                         // descriptor's m_fpAiCatchupMultiplier / m_fpAiReverseCatchupMultiplier; stock 1, Swamp 0.25)
    bool spawn_on = false, spawn_test = false;   // the Test's start flag (project "editor_spawn" [x, y, z, yaw]); spawn_test: only
    float spawn[4] = {0, 0, 0, 0};       // in the Test's own project file, as "test_spawn" (trackbuild.test_spawn moves the grid there)
    int intro_mode = 0; bool intro_smooth = true, test_intro = false;   // the start camera: 0 automatic, 1 own (intro), 2 none; test_intro: a Test shows it
    std::vector<IntroKey> intro;
    bool cam_on = false;                 // the editor's camera when it was saved (project "editor_camera" [x, y, z, yaw, pitch, map
    float cam[7] = {0, 0, 0, 0, 0, 0, 900};   // view 0/1, map height]; user 2026-12-09 "Save camera position when saving the track")
    std::string sky, music;              // a stock race level whose sky; the music stream (trackbuild MUSIC_STREAMS); "" = Suburbs'
    Atmos atmos;                         // light and fog
    float pop_houses = 1, pop_plants = 1, pop_roadside = 1; int pop_rows = 6, pop_pads = 1, pop_seed = 0;   // Auto Populate
    std::string pop_theme = "suburbs";
    std::vector<Obj> objects;
    std::vector<OddsTable> odds;         // item odds tables; odds_track: the one every rolling box uses (-1: the game's)
    int odds_track = -1;
    GroundEdits ground_edits;            // the Ground tool: raise / lower / flatten / smooth, paint
    std::vector<GroundRule> ground_rules;   // textures by rule ("ground_rules")
    bool ground_soft = false;            // soft edges between the ground's textures ("ground_soft")
    bool ground_smooth = false;          // the ground lit smoothly: each corner by the slope round it ("ground_smooth")
    std::map<std::string, std::array<float, 3>> ground_tex_move;   // a ground texture moved (u, v) and turned ("ground_tex_move")
    std::map<std::string, std::array<float, 3>> ground_tex_size;   // a ground texture's size by its name: width, length times the
                                         // ground's 12 units a repeat, chained (1) or not ("ground_tex_size"; trackworld.TEX_UV; UX 13)
    bool ground_border = false;          // placed ground's outside corners cut along the diagonal ("ground_border": "smooth";
                                         // trackworld.BORDER_SMOOTH, Ground::cut_corner; UX 13)
    bool ground_road_level = true;       // ground placed by hand made level with the nearest road, not rising or falling
                                         // to the land's own height away from it ("ground_road_level", trackworld
                                         // ROAD_LEVEL; new tracks: on; a project without it: off, as it was made)
    bool ground_sided = true;            // the placed ground's road rules (each verge by its side, the ground well under
                                         // the road hidden, raised parts left out): set once, as "ground_road_level" was
                                         // when the project was made, and not changed by that switch, so the ground
                                         // already there stays as it is ("ground_sided", written only when it differs;
                                         // trackworld.SIDE)
    std::vector<TerrainShape> terrain;   // the Ground tool's terrain shapes (project "terrain")
    std::vector<GroundPath> ground_paths;   // the Ground tool's painted paths ("ground_paths")
    bool route_on_ground = true;         // a race route that is no road, on ground placed by hand: it follows the ground as
                                         // shaped and does not shape it ("route_on_ground"; a project without it: off, the
                                         // ground is made round the finish line's and checkpoints' heights as before)
    std::vector<V3> racing_line;         // the racing line drawn by hand ("racing_line": 3 or more points, a closed line in
                                         // their order; a track without a road loop: in place of the line through the
                                         // finish line and the checkpoints; trackbuild.hand_line)
    std::vector<float> racing_loose;     // per racing_line point: how far each side of the line the computer racers may drive
                                         // there (a point's "loose"; 0 or missing: on the line, as the game; trackbuild.loose_file;
                                         // user 2026-12-09 "Make AI more dynamic on how loosely they follow the path")
    struct RaceSplit { std::vector<V3> pts; int odds = 40; std::vector<float> loose; };   // a split of the racing line ("racing_splits": its points from
    std::vector<RaceSplit> racing_splits;   // the fork on the racing line to the merge on it, and how often (%) the AI racers
                                         // take it; trackbuild.split_specs: a branch that is no road; UX 13)
    std::vector<InvWall> inv_walls;      // invisible walls drawn by hand ("inv_walls"; the Walls tool)
    std::vector<ColOff> col_off;         // collision faces switched off by hand ("col_off"; Collision > Edit faces)
    std::vector<RespPt> respawn_points;  // own respawn points ("respawn_points"; none: the racing line's nodes, as the game;
                                         // trackbuild.respawn_file, port respawn.c)
    bool resp_road = true, resp_ground = true, resp_obj = true;   // the surfaces that update a racer's respawn ("respawn_on")
    std::vector<Link> links;             // the Logic nodes' links (trackbuild LINK_OUT / LINK_IN)
    std::map<std::string, std::pair<float, float>> node_pos;   // the Logic nodes' places, by ref ("race", "o<id>", "h<id>")
    std::vector<Layer> layers;           // the editor's layers: shown / hidden, locked (the race has every object)
    std::string menu_image;              // the track menu's picture ("menu_image": a PNG, relative to the project's folder; else drawn)
};
// the race route's index in t.roads (trackbuild.road_specs: marked "race" and closed, else the first closed one; a
// loop has 2+ points: two make an oval, oval_points), or -1 (the race route is then no road: auto_route)
static inline int race_index(const Track& t) {
    for (int k = 0; k < (int)t.roads.size(); k++) if (t.roads[k].race && t.roads[k].closed && t.roads[k].pts.size() >= 2) return k;
    for (int k = 0; k < (int)t.roads.size(); k++) if (t.roads[k].closed && t.roads[k].pts.size() >= 2) return k;
    return -1;
}

// the cells the terrain shapes bring (their own ground: all of them, and without those taken away by hand, "unshape"),
// and all the placed ground: by hand and theirs
static inline std::set<std::pair<int, int>> terrain_shape_cells(const Track& t) {
    std::set<std::pair<int, int>> out;
    if (t.ground_auto || t.terrain.empty()) return out;
    std::vector<TerrainEval> all; for (auto& s : t.terrain) all.push_back(terrain_eval(s));   // (tipped-over ones too: the ground under them stays)
    terrain_cells(all, ground_cell_of(t.ground_cell), out);
    return out;
}
static inline std::set<std::pair<int, int>> terrain_own_cells(const Track& t) {
    std::set<std::pair<int, int>> out = terrain_shape_cells(t);
    for (auto& c : t.ground_edits.unshape) out.erase(c);
    return out;
}
static inline std::set<std::pair<int, int>> ground_cells_all(const Track& t) {
    std::set<std::pair<int, int>> out = terrain_own_cells(t);
    out.insert(t.ground_edits.cells.begin(), t.ground_edits.cells.end());
    return out;
}
// (the checks run again when the placed ground or its backdrop part changes)
static inline size_t ground_cells_sig(const Track& t) { return t.ground_edits.cells.size() * 1000003u + t.ground_edits.back.size(); }
static inline bool terrain_brings_ground(const Track& t) { for (auto& s : t.terrain) if (s.ground) return true; return false; }
static inline bool route_free(const Track& t) { return t.route_on_ground && !t.ground_auto; }   // (trackbuild.auto_route "on_ground")
// a racing line drawn by hand (trackbuild.hand_line), and whether the race uses it (no road joined into a loop)
static inline bool hand_line(const Track& t) { return t.racing_line.size() >= 3; }
static inline bool hand_line_used(const Track& t) { return hand_line(t) && race_index(t) < 0; }
static inline std::string terrain_json(const std::vector<TerrainShape>& v) {
    std::string s = ",\n \"terrain\": [";
    char b[420];
    for (size_t k = 0; k < v.size(); k++) {
        const TerrainShape& t = v[k];
        char tl[96] = "";                                  // (lifted / tipped: only when it is)
        if (t.y != 0 || t.pitch != 0 || t.roll != 0) snprintf(tl, sizeof tl, ", \"y\": %.3f, \"pitch\": %.1f, \"roll\": %.1f", t.y, t.pitch, t.roll);
        snprintf(b, sizeof b, "%s\n  {\"kind\": \"%s\", \"x\": %.3f, \"z\": %.3f, \"yaw\": %.1f, \"width\": %.3f, \"length\": %.3f, \"height\": %.3f, \"top\": %.6f, \"steps\": %d%s%s}",
                 k ? "," : "", TERRAIN_KEYS[std::clamp(t.kind, 0, TS_KINDS - 1)], t.x, t.z, t.yaw, t.width, t.length, t.height, t.top, t.steps, t.ground ? "" : ", \"ground\": false", tl);
        s += b;
    }
    return s + "\n ]";
}
static inline std::string ground_edits_json(const GroundEdits& g) {
    // (textures nobody paints with any more are left out; the indices follow)
    std::vector<int> remap(g.tex.size(), -1); std::vector<std::string> used;
    for (auto& kv : g.paint) if (kv.second >= 0 && kv.second < (int)g.tex.size() && remap[kv.second] < 0) { remap[kv.second] = (int)used.size(); used.push_back(g.tex[kv.second]); }
    std::string s = ",\n \"ground_edits\": {";
    char b[64];
    auto list = [&](const char* name, const std::map<std::pair<int, int>, float>& m, bool first) {
        s += std::string(first ? "" : ",") + "\n  \"" + name + "\": [";
        int k = 0;
        for (auto& kv : m) { snprintf(b, sizeof b, "%s[%d, %d, %.2f]", k ? (k % 8 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, kv.second); s += b; k++; }
        s += "]";
    };
    list("raise", g.raise, true);
    list("level", g.level, false);
    s += ",\n  \"paint_tex\": [";
    for (size_t k = 0; k < used.size(); k++) s += (k ? ", " : "") + json_quote(used[k]);
    s += "]";
    {   std::string ps; for (size_t q = 0; q < remap.size(); q++) if (remap[q] >= 0 && g.soft_at((int)q)) ps += (ps.empty() ? "" : ", ") + std::to_string(remap[q]);
        if (!ps.empty()) s += ",\n  \"paint_soft\": [" + ps + "]"; }
    {   std::string pt; for (size_t q = 0; q < remap.size(); q++) if (remap[q] >= 0 && g.tint_at((int)q) != 0xFFFFFFu) {
            const uint32_t c = g.tint_at((int)q); char tb[64]; snprintf(tb, sizeof tb, "%s[%d, %u, %u, %u]", pt.empty() ? "" : ", ", remap[q], (c >> 16) & 255, (c >> 8) & 255, c & 255); pt += tb; }
        if (!pt.empty()) s += ",\n  \"paint_tint\": [" + pt + "]"; }
    {   std::vector<int> cm(g.colours.size(), -1); std::string cl, cs; int nc = 0, kc = 0;   // (the colour layer: colours in use)
        for (auto& kv : g.colour) {
            if (kv.second < 0 || kv.second >= (int)g.colours.size()) continue;
            if (cm[kv.second] < 0) { cm[kv.second] = nc++; const auto& c = g.colours[kv.second]; char tb[64];
                snprintf(tb, sizeof tb, "%s[%u, %u, %u, %u, %d]", cl.empty() ? "" : ", ", c.r, c.g, c.b, c.a, c.soft ? 1 : 0); cl += tb; }
            char tb[48]; snprintf(tb, sizeof tb, "%s[%d, %d, %d]", kc ? (kc % 10 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, cm[kv.second]); cs += tb; kc++;
        }
        if (nc) s += ",\n  \"colour_list\": [" + cl + "],\n  \"colour\": [" + cs + "]"; }
    s += ",\n  \"paint\": [";
    int k = 0;
    for (auto& kv : g.paint) {
        if (kv.second < 0 || kv.second >= (int)remap.size() || remap[kv.second] < 0) continue;
        snprintf(b, sizeof b, "%s[%d, %d, %d]", k ? (k % 10 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, remap[kv.second]); s += b; k++;
    }
    s += "]";
    if (!g.cells.empty()) {
        s += ",\n  \"cells\": [";
        k = 0;
        for (auto& c : g.cells) { snprintf(b, sizeof b, "%s[%d, %d]", k ? (k % 12 ? ", " : ",\n   ") : "", c.first, c.second); s += b; k++; }
        s += "]";
    }
    if (!g.back.empty()) {
        s += ",\n  \"back\": [";
        k = 0;
        for (auto& c : g.back) { if (!g.cells.count(c)) continue; snprintf(b, sizeof b, "%s[%d, %d]", k ? (k % 12 ? ", " : ",\n   ") : "", c.first, c.second); s += b; k++; }
        s += "]";
    }
    if (!g.corner.empty()) {
        s += ",\n  \"corners\": [";
        k = 0;
        for (auto& c : g.corner) { snprintf(b, sizeof b, "%s[%d, %d, %d]", k ? (k % 10 ? ", " : ",\n   ") : "", c.first.first, c.first.second, (int)c.second); s += b; k++; }
        s += "]";
    }
    if (!g.join.empty()) {
        s += ",\n  \"join\": [";
        k = 0;
        for (auto& c : g.join) { if (!g.cells.count(c)) continue; snprintf(b, sizeof b, "%s[%d, %d]", k ? (k % 12 ? ", " : ",\n   ") : "", c.first, c.second); s += b; k++; }
        s += "]";
    }
    if (!g.free.empty()) {
        s += ",\n  \"free\": [";
        k = 0;
        for (auto& c : g.free) { if (!g.cells.count(c)) continue; snprintf(b, sizeof b, "%s[%d, %d]", k ? (k % 12 ? ", " : ",\n   ") : "", c.first, c.second); s += b; k++; }
        s += "]";
    }
    if (!g.edges.empty()) {
        s += ",\n  \"edges\": [";
        k = 0;
        for (auto& kv : g.edges) { char eb[120]; snprintf(eb, sizeof eb, "%s[%d, %d, %d, %d, %.2f, %.2f, %.2f]", k ? (k % 5 ? ", " : ",\n   ") : "", kv.first[0], kv.first[1], kv.first[2],
                                                          kv.second.style, kv.second.h, kv.second.wall, kv.second.depth); s += eb; k++; }
        s += "]";
    }
    if (!g.unshape.empty()) {
        s += ",\n  \"unshape\": [";
        k = 0;
        for (auto& c : g.unshape) { snprintf(b, sizeof b, "%s[%d, %d]", k ? (k % 12 ? ", " : ",\n   ") : "", c.first, c.second); s += b; k++; }
        s += "]";
    }
    if (!g.coarse.empty()) {                      // [i, j, k]
        s += ",\n  \"coarse\": [";
        k = 0;
        for (auto& kv : g.coarse) { snprintf(b, sizeof b, "%s[%d, %d, %d]", k ? (k % 10 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, kv.second); s += b; k++; }
        s += "]";
    }
    if (!g.surf.empty()) {                        // [i, j, material] or [i, j, -1, speed %, friction %] (a custom surface)
        s += ",\n  \"surface\": [";
        k = 0;
        for (auto& kv : g.surf) {
            if (surf_is_custom(kv.second)) snprintf(b, sizeof b, "%s[%d, %d, -1, %d, %d]", k ? (k % 8 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, surf_speed(kv.second), surf_fric(kv.second));
            else snprintf(b, sizeof b, "%s[%d, %d, %d]", k ? (k % 10 ? ", " : ",\n   ") : "", kv.first.first, kv.first.second, kv.second);
            s += b; k++;
        }
        s += "]";
    }
    return s + "}";
}
static inline std::string track_to_json(const Track& t, bool with_ground = true) {
    std::string s = "{\n \"format\": 1,\n \"editor\": \"SnC Track Editor 0.2\",\n";
    s += " \"name\": " + json_quote(t.name) + ",\n \"id\": " + json_quote(t.id) + ",\n \"author\": " + json_quote(t.author) + ",\n";
    s += " \"laps\": " + std::to_string(t.laps) + ",\n \"scenery\": " + (t.scenery ? "true" : "false") + ",\n";
    s += " \"roads\": [";
    char b[200];
    for (size_t r = 0; r < t.roads.size(); r++) {
        const Road& R = t.roads[r];
        snprintf(b, sizeof b, "%s\n  {\"closed\": %s, \"race\": %s, \"width\": %.2f, \"points\": [", r ? "," : "",
                 R.closed ? "true" : "false", R.race ? "true" : "false", R.width);
        s += b;
        for (size_t i = 0; i < R.pts.size(); i++) {
            const int jk = R.pts[i].jump;
            const int ek = R.pts[i].edge;
            const int wk = R.pts[i].wstyle;
            std::string ws = wk ? std::string(", \"wall_style\": \"") + WALL_STYLES[wk - 1] + "\"" : "";
            if (R.pts[i].tan_on) { char tb[96]; snprintf(tb, sizeof tb, ", \"tan\": [%.5f, %.5f, %.5f]", R.pts[i].tan.x, R.pts[i].tan.y, R.pts[i].tan.z); ws += tb; }
            if (R.pts[i].dur != 1.0f) { char tb[48]; snprintf(tb, sizeof tb, ", \"dur\": %.5f", R.pts[i].dur); ws += tb; }
            snprintf(b, sizeof b, "%s\n   {\"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"width\": %.2f, \"bank\": %g%s%s%s%s%s%s}", i ? "," : "",
                     R.pts[i].x, R.pts[i].y, R.pts[i].z, R.width, (double)R.pts[i].bank, jk ? ", \"jump\": \"" : "", jk ? JUMP_NAMES[jk] : "", jk ? "\"" : "",
                     R.pts[i].tunnel && !jk ? ", \"tunnel\": true" : "", ek == 1 ? ", \"edge\": \"open\"" : ek == 2 ? ", \"edge\": \"walls\"" : "",
                     ws.c_str());
            s += b;
        }
        s += "\n  ]";
        if (!R.look.empty()) s += ", \"look\": " + json_quote(R.look);
        if (!R.surface.empty()) s += ", \"surface\": " + json_quote(R.surface);
        if (!R.verge_surface.empty()) s += ", \"verge_surface\": " + json_quote(R.verge_surface);
        for (int q = 0; q < 3; q++) if (!R.tex[q].empty()) s += std::string(", \"") + ROAD_TEX_KEYS[q] + "\": " + json_quote(R.tex[q]);
        if (!R.ai.empty()) s += ", \"ai\": " + json_quote(R.ai);
        if (R.verge_w != 12) { char vb[48]; snprintf(vb, sizeof vb, ", \"verge_width\": %.2f", R.verge_w); s += vb; }
        {   bool any = false; for (auto& q : R.tsize) any |= q[0] != 1 || q[1] != 1;
            if (any) { char tb[160]; snprintf(tb, sizeof tb, ", \"tex_size\": [[%.3f, %.3f], [%.3f, %.3f], [%.3f, %.3f]]", R.tsize[0][0], R.tsize[0][1],
                                              R.tsize[1][0], R.tsize[1][1], R.tsize[2][0], R.tsize[2][1]); s += tb; } }
        if (R.tex_stretch) s += ", \"tex_stretch\": true";
        {   bool any = false; for (auto& q : R.tmove) any |= q[0] != 0 || q[1] != 0 || q[2] != 0;
            if (any) { char tb[200]; snprintf(tb, sizeof tb, ", \"tex_move\": [[%.4f, %.4f, %.2f], [%.4f, %.4f, %.2f], [%.4f, %.4f, %.2f]]", R.tmove[0][0], R.tmove[0][1], R.tmove[0][2],
                                              R.tmove[1][0], R.tmove[1][1], R.tmove[1][2], R.tmove[2][0], R.tmove[2][1], R.tmove[2][2]); s += tb; } }
        if (R.tlink[0] || R.tlink[1] || R.tlink[2]) {
            char tb[240]; snprintf(tb, sizeof tb, ", \"tex_link\": [%d, %d, %d], \"tex_size_free\": [[%.3f, %.3f], [%.3f, %.3f], [%.3f, %.3f]]",
                                   (int)R.tlink[0], (int)R.tlink[1], (int)R.tlink[2], R.tfree[0][0], R.tfree[0][1], R.tfree[1][0], R.tfree[1][1], R.tfree[2][0], R.tfree[2][1]);
            s += tb;
        }
        if (R.tshare[0] > 0 || R.tshare[1] > 0 || R.tshare[2] > 0) { char tb[96]; snprintf(tb, sizeof tb, ", \"tex_size_link\": [%.3f, %.3f, %.3f]", R.tshare[0], R.tshare[1], R.tshare[2]); s += tb; }
        if (R.wall_in > 0.001f) { char tb[48]; snprintf(tb, sizeof tb, ", \"wall_in\": %.2f", R.wall_in); s += tb; }
        if (R.wstyle) s += ", \"wall_style\": " + json_quote(WALL_STYLES[R.wstyle]);
        if (R.trail) s += ", \"edge\": \"trail\"";
        else if (R.open) s += ", \"edge\": \"open\"";
        s += "}";
    }
    s += "\n ]";
    if (!t.rooms.empty()) {
        s += ",\n \"rooms\": [";
        for (size_t k = 0; k < t.rooms.size(); k++) {
            const Room& m = t.rooms[k];
            snprintf(b, sizeof b, "%s\n  {\"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"radius\": %.2f, \"sides\": %d}", k ? "," : "", m.x, m.y, m.z, m.radius, m.sides);
            s += b;
        }
        s += "\n ]";
    }
    if (!t.hazards.empty()) {
        s += ",\n \"hazards\": [";
        for (size_t k = 0; k < t.hazards.size(); k++) {
            const Hazard& h = t.hazards[k];
            snprintf(b, sizeof b, "%s\n  {\"kind\": \"%s\", \"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"radius\": %.2f", k ? "," : "", h.kind ? "spin" : "pit", h.x, h.y, h.z, h.radius);
            s += b;
            if (h.mid >= 0) s += ", \"id\": " + std::to_string(h.mid);
            auto size2 = [&](const char* key, const float* v) { if (v[0] != 1 || v[1] != 1) { snprintf(b, sizeof b, ", \"%s\": [%.3f, %.3f]", key, v[0], v[1]); s += b; } };
            if (h.kind == 0) {                            // its shape and look (pitshape.settings)
                static const char* SH[3] = {"round", "square", "custom"};
                snprintf(b, sizeof b, ", \"shape\": \"%s\", \"w\": %.3f, \"d\": %.3f, \"yaw\": %.2f, \"depth\": %.2f", SH[std::clamp(h.shape, 0, 2)], h.w, h.d, h.yaw, h.depth);
                s += b;
                if (h.shape == 2) {
                    s += ", \"outline\": [";
                    for (size_t q = 0; q < h.outline.size(); q++) { snprintf(b, sizeof b, "%s[%.3f, %.3f]", q ? ", " : "", h.outline[q][0], h.outline[q][1]); s += b; }
                    s += "]";
                }
                if (!h.wall_tex.empty()) s += ", \"wall_tex\": " + json_quote(h.wall_tex);
                size2("wall_size", h.wall_sz); s += mv_json("wall_move", h.wall_mv);
                if (h.bottom) { snprintf(b, sizeof b, ", \"bottom\": true, \"bottom_depth\": %.2f", h.bottom_depth); s += b; }
                if (!h.bottom_tex.empty()) s += ", \"bottom_tex\": " + json_quote(h.bottom_tex);
                size2("bottom_size", h.bottom_sz); s += mv_json("bottom_move", h.bottom_mv);
                if (h.fog) { snprintf(b, sizeof b, ", \"fog\": true, \"fog_dark\": %.3f, \"fog_from\": %.2f", h.fog_dark, h.fog_from); s += b; }
                if (h.wall_ln) s += ", \"wall_size_link\": true";
                if (h.bottom_ln) s += ", \"bottom_size_link\": true";
            } else {
                if (!h.tex.empty()) s += ", \"tex\": " + json_quote(h.tex);
                size2("tex_size", h.tex_sz); s += mv_json("tex_move", h.tex_mv);
                if (h.tex_ln) s += ", \"tex_size_link\": true";
            }
            s += "}";
        }
        s += "\n ]";
    }
    if (!t.zones.empty()) {
        s += ",\n \"zones\": [";
        for (size_t k = 0; k < t.zones.size(); k++) {
            const Zone& z = t.zones[k];
            snprintf(b, sizeof b, "%s\n  {\"kind\": \"%s\", \"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"w\": %.2f, \"d\": %.2f, \"yaw\": %.1f, \"shape\": \"%s\", \"depth\": %.2f",
                     k ? "," : "", ZONE_KINDS[std::clamp(z.kind, 0, 2)], z.x, z.y, z.z, z.w, z.d, z.yaw, zone_custom(z) ? "custom" : z.round ? "round" : "box", z.depth);
            s += b;
            if (zone_custom(z)) {
                s += ", \"outline\": [";
                for (size_t q = 0; q < z.outline.size(); q++) { snprintf(b, sizeof b, "%s[%.3f, %.3f]", q ? ", " : "", z.outline[q][0], z.outline[q][1]); s += b; }
                s += "]";
            }
            if (z.deep && z.kind == 2) s += ", \"deep\": true";
            if (z.fill && z.kind == 2) s += ", \"fill\": true";
            if (z.dig && z.kind != 0 && !(z.kind == 2 && z.fill)) s += ", \"dig\": true";
            if (!z.look.empty()) s += ", \"look\": " + json_quote(z.look);
            {   static const char* SHOW[4] = {"none", "water", "lava", "custom"};
                snprintf(b, sizeof b, ", \"act\": \"%s\", \"show\": \"%s\"", z.act == 2 ? "none" : z.act ? "water" : "respawn", SHOW[std::clamp(z.show, 0, 3)]); s += b;
                if (!z.tex.empty()) s += ", \"tex\": " + json_quote(z.tex);
                if (z.tex_sz[0] != 1 || z.tex_sz[1] != 1) { snprintf(b, sizeof b, ", \"tex_size\": [%.3f, %.3f]", z.tex_sz[0], z.tex_sz[1]); s += b; }
                if (z.tex_ln) s += ", \"tex_size_link\": true";
                s += mv_json("tex_move", z.tex_mv);
                if (z.speed != 1) { snprintf(b, sizeof b, ", \"speed\": %.3f", z.speed); s += b; }
            }
            s += "}";
        }
        s += "\n ]";
    }
    s += t.auto_items ? ",\n \"auto_items\": true" : ",\n \"auto_items\": false";   // (always written: the exporter still reads a missing one as on, for old projects)
    if (t.ground >= 0) s += std::string(",\n \"ground\": ") + (t.ground ? "true" : "false");
    if (!t.look.empty()) s += ",\n \"look\": " + json_quote(t.look);
    if (!t.ground_look.empty()) s += ",\n \"ground_look\": " + json_quote(t.ground_look);
    if (!t.ground_surface.empty()) s += ",\n \"ground_surface\": " + json_quote(t.ground_surface);
    if (t.play_margin != 150) { char pm[48]; snprintf(pm, sizeof pm, ",\n \"play_margin\": %.1f", t.play_margin); s += pm; }
    if (t.edge_style >= 0 && t.edge_style <= 2) s += std::string(",\n \"edge_style\": ") + (t.edge_style == 1 ? "\"fence\"" : t.edge_style == 2 ? "\"rocks\"" : "\"invisible\"");
    if (!t.ground_auto) s += ",\n \"ground_auto\": false";
    if (t.route_on_ground) s += ",\n \"route_on_ground\": true";
    if (!t.racing_line.empty()) {
        s += ",\n \"racing_line\": [";
        for (size_t k = 0; k < t.racing_line.size(); k++) {
            char b[160]; snprintf(b, sizeof b, "%s\n  {\"x\": %.3f, \"y\": %.3f, \"z\": %.3f", k ? "," : "", t.racing_line[k].x, t.racing_line[k].y, t.racing_line[k].z);
            s += b;
            if (with_ground && k < t.racing_loose.size() && t.racing_loose[k] > 0) { snprintf(b, sizeof b, ", \"loose\": %.1f", t.racing_loose[k]); s += b; }   // (not the geometry's: drawn on top)
            s += "}";
        }
        s += "\n ]";
    }
    if (!t.racing_splits.empty()) {
        s += ",\n \"racing_splits\": [";
        for (size_t k = 0; k < t.racing_splits.size(); k++) {
            const Track::RaceSplit& sp = t.racing_splits[k];
            char b[120]; snprintf(b, sizeof b, "%s\n  {\"odds\": %d, \"points\": [", k ? "," : "", sp.odds); s += b;
            for (size_t i = 0; i < sp.pts.size(); i++) {
                snprintf(b, sizeof b, "%s{\"x\": %.3f, \"y\": %.3f, \"z\": %.3f", i ? ", " : "", sp.pts[i].x, sp.pts[i].y, sp.pts[i].z); s += b;
                if (with_ground && i < sp.loose.size() && sp.loose[i] > 0) { snprintf(b, sizeof b, ", \"loose\": %.1f", sp.loose[i]); s += b; }
                s += "}";
            }
            s += "]}";
        }
        s += "\n ]";
    }
    if (!t.inv_walls.empty()) {
        s += ",\n \"inv_walls\": [";
        for (size_t k = 0; k < t.inv_walls.size(); k++) {
            const InvWall& w = t.inv_walls[k];
            char b[200]; snprintf(b, sizeof b, "%s\n  {\"h\": %.2f, \"depth\": %.2f, \"thick\": %.2f, \"lift\": %.2f, \"closed\": %s,%s%s \"pts\": [", k ? "," : "", w.h, w.depth, w.thick, w.lift, w.closed ? "true" : "false",
                              w.top ? " \"top\": true," : "", w.bottom ? " \"bottom\": true," : "");
            s += b;
            for (size_t i = 0; i < w.pts.size(); i++) { const auto o = iw_off(w, (int)i);
                if (o[0] != 0 || o[1] != 0) snprintf(b, sizeof b, "%s[%.3f, %.3f, %.3f, %.3f]", i ? ", " : "", w.pts[i][0], w.pts[i][1], o[0], o[1]);
                else snprintf(b, sizeof b, "%s[%.3f, %.3f]", i ? ", " : "", w.pts[i][0], w.pts[i][1]); s += b; }
            s += "]}";
        }
        s += "\n ]";
    }
    if (!t.col_off.empty()) {
        s += ",\n \"col_off\": [";
        for (size_t k = 0; k < t.col_off.size(); k++) {
            const ColOff& f = t.col_off[k];
            char b[120]; snprintf(b, sizeof b, "%s\n  {\"m\": %d, \"p\": [", k ? "," : "", f.mat); s += b;
            for (size_t i = 0; i < f.c.size(); i++) { snprintf(b, sizeof b, "%s[%.3f, %.3f, %.3f]", i ? ", " : "", f.c[i][0], f.c[i][1], f.c[i][2]); s += b; }
            s += "]}";
        }
        s += "\n ]";
    }
    if (!t.respawn_points.empty()) {
        s += ",\n \"respawn_points\": [";
        for (size_t k = 0; k < t.respawn_points.size(); k++) {
            const RespPt& q = t.respawn_points[k];
            char b[140]; snprintf(b, sizeof b, "%s\n  {\"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"yaw\": %.1f}", k ? "," : "", q.x, q.y, q.z, q.yaw);
            s += b;
        }
        s += "\n ]";
    }
    if (!t.resp_road || !t.resp_ground || !t.resp_obj) {
        char b[120]; snprintf(b, sizeof b, ",\n \"respawn_on\": {\"road\": %s, \"ground\": %s, \"objects\": %s}",
                              t.resp_road ? "true" : "false", t.resp_ground ? "true" : "false", t.resp_obj ? "true" : "false");
        s += b;
    }
    if (!t.ground_rules.empty()) {
        s += ",\n \"ground_rules\": [";
        for (size_t k = 0; k < t.ground_rules.size(); k++) {
            const GroundRule& r = t.ground_rules[k];
            char rb[96]; snprintf(rb, sizeof rb, ", \"when\": \"%s\", \"value\": %.2f}", RULE_KINDS[std::clamp(r.when, 0, 2)], r.value);
            s += std::string(k ? "," : "") + "\n  {\"tex\": " + json_quote(r.tex) + rb;
        }
        s += "\n ]";
    }
    if (t.ground_soft) s += ",\n \"ground_soft\": true";
    if (t.ground_smooth) s += ",\n \"ground_smooth\": true";
    if (t.ground_border) s += ",\n \"ground_border\": \"smooth\"";
    if (!t.ground_tex_move.empty()) {
        s += ",\n \"ground_tex_move\": {"; bool first = true;
        for (auto& [k, v] : t.ground_tex_move) { char b[96]; snprintf(b, sizeof b, ": [%.4f, %.4f, %.2f]", v[0], v[1], v[2]); s += (first ? "" : ", ") + json_quote(k) + b; first = false; }
        s += "}";
    }
    if (!t.ground_tex_size.empty()) {
        s += ",\n \"ground_tex_size\": {"; bool first = true;
        for (auto& [k, v] : t.ground_tex_size) { char b[96]; snprintf(b, sizeof b, ": [%.3f, %.3f, %d]", v[0], v[1], v[2] != 0 ? 1 : 0); s += (first ? "" : ", ") + json_quote(k) + b; first = false; }
        s += "}";
    }
    if (t.ground_road_level) s += ",\n \"ground_road_level\": true";
    if (t.ground_sided != t.ground_road_level) s += t.ground_sided ? ",\n \"ground_sided\": true" : ",\n \"ground_sided\": false";
    if (t.test_mode || t.test_char) {
        char tb[96]; snprintf(tb, sizeof tb, ",\n \"editor_test\": {\"mode\": \"%s\", \"char\": %d}", t.test_mode ? "tt" : "race", t.test_char); s += tb;
    }
    if (t.ai_catchup != 1 || t.ai_reverse != 1) {
        char ab[120]; snprintf(ab, sizeof ab, ",\n \"ai_catchup\": %.2f, \"ai_reverse_catchup\": %.2f", t.ai_catchup, t.ai_reverse); s += ab;
    }
    if (t.intro_mode || !t.intro.empty()) {
        s += std::string(",\n \"intro\": {\"mode\": \"") + (t.intro_mode == 1 ? "own" : t.intro_mode == 2 ? "none" : "auto") + "\", \"smooth\": " + (t.intro_smooth ? "true" : "false") + ", \"keys\": [";
        for (size_t k = 0; k < t.intro.size(); k++) {
            const IntroKey& q = t.intro[k]; char ib[200];
            snprintf(ib, sizeof ib, "%s{\"secs\": %.2f, \"at\": [%.2f, %.2f, %.2f], \"yaw\": %.2f, \"pitch\": %.2f}", k ? ", " : "", q.secs, q.pos[0], q.pos[1], q.pos[2], q.yaw * 57.29578f, q.pitch * 57.29578f); s += ib;
        }
        s += "]}";
    }
    if (t.test_intro) s += ",\n \"test_intro\": true";
    if (t.cam_on && with_ground) {
        char cb[200]; snprintf(cb, sizeof cb, ",\n \"editor_camera\": [%.2f, %.2f, %.2f, %.4f, %.4f, %d, %.0f]", t.cam[0], t.cam[1], t.cam[2], t.cam[3], t.cam[4], t.cam[5] != 0 ? 1 : 0, t.cam[6]); s += cb;
    }
    if (t.spawn_on) {
        char sp[200]; snprintf(sp, sizeof sp, ",\n \"editor_spawn\": [%.2f, %.2f, %.2f, %.1f]", t.spawn[0], t.spawn[1], t.spawn[2], t.spawn[3]); s += sp;
        if (t.spawn_test) { snprintf(sp, sizeof sp, ",\n \"test_spawn\": {\"x\": %.2f, \"y\": %.2f, \"z\": %.2f, \"yaw\": %.1f}", t.spawn[0], t.spawn[1], t.spawn[2], t.spawn[3]); s += sp; }
    }
    if (!t.menu_image.empty()) s += ",\n \"menu_image\": " + json_quote(t.menu_image);
    if (!t.layers.empty()) {
        s += ",\n \"layers\": [";
        for (size_t k = 0; k < t.layers.size(); k++)
            s += std::string(k ? ", " : "") + "{\"name\": " + json_quote(t.layers[k].name) + ", \"hidden\": " + (t.layers[k].hidden ? "true" : "false") +
                 ", \"locked\": " + (t.layers[k].locked ? "true" : "false") + "}";
        s += "]";
    }
    if (ground_cell_of(t.ground_cell) != 20.0f) { char gc[48]; snprintf(gc, sizeof gc, ",\n \"ground_cell\": %g", ground_cell_of(t.ground_cell)); s += gc; }
    if (with_ground) {                                   // (looks only: not part of the editor's geometry key)
        if (!t.sky.empty()) s += ",\n \"sky\": \"" + t.sky + "\"";
        if (!t.music.empty()) s += ",\n \"music\": \"" + t.music + "\"";
        if (!t.atmos.empty()) {
            s += ",\n \"atmosphere\": {";
            bool first = true;
            if (!t.atmos.like.empty()) { s += "\"like\": \"" + t.atmos.like + "\""; first = false; }
            for (int k = 0; k < 8; k++) {
                if (!t.atmos.has[k]) continue;
                char b[160]; int n = 0;
                if (MOOD_N[k] == 1) n = snprintf(b, sizeof b, "%s\"%s\": %g", first ? "" : ", ", MOOD_KEYS[k], t.atmos.v[k][0]);
                else {
                    n = snprintf(b, sizeof b, "%s\"%s\": [", first ? "" : ", ", MOOD_KEYS[k]);
                    for (int c = 0; c < MOOD_N[k]; c++) n += snprintf(b + n, sizeof b - n, "%s%g", c ? ", " : "", t.atmos.v[k][c]);
                    snprintf(b + n, sizeof b - n, "]");
                }
                s += b; first = false;
            }
            s += "}";
        }
    }
    {   char b[200];
        snprintf(b, sizeof b, ",\n \"populate\": {\"theme\": %s, \"houses\": %.2f, \"plants\": %.2f, \"roadside\": %.2f, \"item_rows\": %d, \"pads\": %d, \"seed\": %d}",
                 json_quote(t.pop_theme).c_str(), t.pop_houses, t.pop_plants, t.pop_roadside, t.pop_rows, t.pop_pads, t.pop_seed);
        s += b; }
    if (!t.objects.empty()) {
        s += ",\n \"objects\": [";
        for (size_t k = 0; k < t.objects.size(); k++) {
            const Obj& o = t.objects[k];
            if (o.rep_copy) continue;                    // (a repeat's copies: shown only; they sit after every object)
            char c[400];
            snprintf(c, sizeof c, "%s\n  {\"type\": %s, \"x\": %.3f, \"y\": %.3f, \"z\": %.3f, \"yaw\": %.1f", k ? "," : "", json_quote(o.type).c_str(), o.x, o.y, o.z, o.yaw);
            s += c;
            if (o.type == "item" || o.type == "potion" || o.type == "row") { snprintf(c, sizeof c, ", \"force\": %d, \"respawn\": %d", o.force, o.respawn); s += c; }
            if (o.type == "row") { snprintf(c, sizeof c, ", \"count\": %d, \"spacing\": %.2f", o.count, o.spacing); s += c; }
            if (o.type == "boost" || o.type == "launch") { snprintf(c, sizeof c, ", \"size\": %.2f", o.size); s += c;
                if (o.pad_hidden) s += ", \"hidden\": true"; }
            if (o.type == "finish" || o.type == "checkpoint") { snprintf(c, sizeof c, ", \"width\": %.1f", o.cw); s += c; }
            if (o.type == "finish" || (o.type == "checkpoint" && o.ch > 0)) { snprintf(c, sizeof c, ", \"height\": %.1f", gate_high(o)); s += c; }   // (a finish line
                                         //  with "height" has its own size in the game: trackbuild.finish_size; without, the game's)
            if (o.type == "launch") { snprintf(c, sizeof c, ", \"tx\": %.3f, \"ty\": %.3f, \"tz\": %.3f", o.tx, o.ty, o.tz); s += c; }
            if (o.type == "launch" && !o.lands.empty()) {
                snprintf(c, sizeof c, ", \"chance\": %.2f, \"landings\": [", o.lchance); s += c;
                for (size_t q = 0; q < o.lands.size(); q++) { snprintf(c, sizeof c, "%s[%.3f, %.3f, %.3f, %.2f]", q ? ", " : "", o.lands[q][0], o.lands[q][1], o.lands[q][2], o.lands[q][3]); s += c; }
                s += "]";
            }
            if (o.type == "breakable") s += ", \"model\": " + json_quote(o.model);
            if (o.type == "creature" || o.type == "plant" || o.type == "sound" || o.type == "effect" || o.type == "piece" || o.type == "mover" || o.type == "unused" || o.type == "shape" ||
                (o.type == "sign" && !o.kind.empty())) s += ", \"kind\": " + json_quote(o.kind);
            if (o.type == "unused" && UNUSED_KINDS[unused_kind_of(o.kind)].area) { snprintf(c, sizeof c, ", \"size\": %.2f", o.size); s += c; }
            if (o.type == "mover") {
                s += ", \"id\": " + std::to_string(o.mid); if (o.start_open && o.kind != "object") s += ", \"start\": \"open\"";
                if (o.kind == "object") {                   // (a moving object: its look and its keys)
                    if (!o.level.empty() && o.file.empty()) { snprintf(c, sizeof c, ", \"atomic\": %d, \"scale\": %.3f", o.atomic, o.scale); s += ", \"level\": " + json_quote(o.level) + c;
                                                              if (o.hull_shape && !o.own_hull) s += ", \"hull\": \"shape\""; }
                    s += std::string(", \"motion\": {\"loop\": \"") + (o.mo_loop == 0 ? "once" : o.mo_loop == 1 ? "back" : "round") + "\", \"start\": \"" +
                         (o.mo_race ? "race" : "set off") + "\", \"ease\": " + (o.mv_ease ? "true" : "false") + ", \"keys\": [";
                    for (size_t q = 0; q < o.mo_keys.size(); q++) {
                        const MoveKey& k = o.mo_keys[q];
                        snprintf(c, sizeof c, "%s{\"t\": %.3f, \"move\": [%.2f, %.2f, %.2f], \"turn\": [%.1f, %.1f, %.1f]}", q ? ", " : "", k.t,
                                 k.move[0], k.move[1], k.move[2], k.turn[0], k.turn[1], k.turn[2]); s += c;
                    }
                    s += "]}";
                }
                if (o.kind == "bridge" && o.mv_size != 1) { snprintf(c, sizeof c, ", \"size\": %.2f", o.mv_size); s += c; }
                if (o.mo_launch != 1) { snprintf(c, sizeof c, ", \"launch\": %.2f", o.mo_launch); s += c; }
                if (o.own_move && o.kind != "object") {
                    snprintf(c, sizeof c, ", \"clip\": {\"seconds\": %.2f, \"ease\": %s", o.mv_secs, o.mv_ease ? "true" : "false"); s += c;
                    if (o.kind == "trapdoor" && o.mv_swing2 != o.mv_swing) snprintf(c, sizeof c, ", \"swing\": [%.1f, %.1f]}", o.mv_swing, o.mv_swing2);
                    else if (o.kind != "floodgate") snprintf(c, sizeof c, ", \"swing\": %.1f}", o.mv_swing);
                    else snprintf(c, sizeof c, ", \"move\": [%.2f, %.2f, %.2f], \"turn\": [%.1f, %.1f, %.1f]}", o.mv_move[0], o.mv_move[1], o.mv_move[2],
                                  o.mv_turn[0], o.mv_turn[1], o.mv_turn[2]);
                    s += c;
                }
                if (!o.file.empty()) {
                    snprintf(c, sizeof c, ", \"model_scale\": %.3f", o.scale); s += ", \"model\": " + json_quote(o.file) + c;
                    if (o.hull_shape && !o.own_hull) s += ", \"hull\": \"shape\"";
                }
                if (o.own_hull && o.kind == "floodgate") {
                    snprintf(c, sizeof c, ", \"hull\": [[%.2f, %.2f, %.2f, %.2f, %.2f, %.2f]]", o.hull_at[0] - o.hull_w / 2, o.hull_at[1], o.hull_at[2] - o.hull_d / 2,
                             o.hull_at[0] + o.hull_w / 2, o.hull_at[1] + o.hull_h, o.hull_at[2] + o.hull_d / 2); s += c;
                }
            }
            if (o.type != "mover" && o.mid >= 0) s += ", \"id\": " + std::to_string(o.mid);   // (pads, spin patches' workers, linked things)
            if (o.type == "counter") { snprintf(c, sizeof c, ", \"count\": %d", o.ccount); s += c; if (o.again) s += ", \"again\": true"; }
            if (o.type == "breakable" && !o.opens.empty()) {
                s += ", \"opens\": ["; for (size_t q = 0; q < o.opens.size(); q++) s += (q ? ", " : "") + std::to_string(o.opens[q]);
                snprintf(c, sizeof c, "], \"time\": %.2f", o.otime); s += c;
            }
            if (o.type == "timer") {
                s += ", \"opens\": ["; for (size_t q = 0; q < o.opens.size(); q++) s += (q ? ", " : "") + std::to_string(o.opens[q]);
                snprintf(c, sizeof c, "], \"time\": %.2f, \"every\": %.2f, \"delay\": %.2f", o.otime, o.every, o.delay); s += c;
            }
            if (o.type == "lever") {
                s += ", \"opens\": ["; for (size_t q = 0; q < o.opens.size(); q++) s += (q ? ", " : "") + std::to_string(o.opens[q]);
                snprintf(c, sizeof c, "], \"time\": %.2f, \"aw\": %.2f, \"ad\": %.2f", o.otime, o.aw, o.ad); s += c;
            }
            if (o.type == "piece") { snprintf(c, sizeof c, ", \"width\": %.2f, \"length\": %.2f, \"height\": %.2f", o.pw, o.pl, o.ph); s += c; }
            if (o.type == "piece" && !o.pstyle.empty()) s += ", \"style\": " + json_quote(o.pstyle);
            if (o.type == "piece" && !o.phide.empty()) {
                s += ", \"hide\": [";
                size_t p0 = 0; bool first = true;
                while (p0 < o.phide.size()) {
                    size_t p1 = o.phide.find(' ', p0); if (p1 == std::string::npos) p1 = o.phide.size();
                    if (p1 > p0) { s += (first ? "" : ", ") + json_quote(o.phide.substr(p0, p1 - p0)); first = false; }
                    p0 = p1 + 1;
                }
                s += "]";
            }
            if (o.type == "piece" && o.rigid) s += ", \"rigid\": true";
            if (o.type == "piece") {                      // (a plain piece's faces with a look of their own, as a shape's: 0 its
                                                          //  top, 1 its left side, 2 its right side, 3 its end; sizes times
                                                          //  PIECE_RETEX_TILE as "retex_size"; user 2026-12-10)
                if (!o.sface.empty()) { s += ", \"face_tex\": {"; bool first = true;
                    for (auto& [fi, tx] : o.sface) { s += (first ? "" : ", ") + json_quote(std::to_string(fi)) + ": " + json_quote(tx); first = false; } s += "}"; }
                if (!o.sfmv.empty()) { s += ", \"face_move\": {"; bool first = true;
                    for (auto& [fi, m] : o.sfmv) { snprintf(c, sizeof c, "%s\"%d\": [%.4f, %.4f, %.2f]", first ? "" : ", ", fi, m[0], m[1], m[2]); s += c; first = false; } s += "}"; }
                if (!o.sftile.empty()) { s += ", \"face_tile\": {"; bool first = true;
                    for (auto& [fi, t] : o.sftile) { snprintf(c, sizeof c, "%s\"%d\": [%.3f, %.3f]", first ? "" : ", ", fi, t[0], t[1]); s += c; first = false; } s += "}"; }
            }
            if (o.type == "shape") {
                snprintf(c, sizeof c, ", \"width\": %.2f, \"height\": %.2f, \"length\": %.2f, \"tile\": %.2f, \"color\": [%d, %d, %d]", o.pw, o.ph, o.pl, o.stile,
                         o.scol[0], o.scol[1], o.scol[2]); s += c;
                if (!o.stex.empty()) s += ", \"texture\": " + json_quote(o.stex);
                if (!o.sface.empty()) {
                    s += ", \"face_tex\": {"; bool first = true;
                    for (auto& [fi, tx] : o.sface) { s += (first ? "" : ", ") + json_quote(std::to_string(fi)) + ": " + json_quote(tx); first = false; }
                    s += "}";
                }
                if (!o.sfmv.empty()) {
                    s += ", \"face_move\": {"; bool first = true;
                    for (auto& [fi, m] : o.sfmv) { snprintf(c, sizeof c, "%s\"%d\": [%.4f, %.4f, %.2f]", first ? "" : ", ", fi, m[0], m[1], m[2]); s += c; first = false; }
                    s += "}";
                }
                if (!o.sftile.empty()) {
                    s += ", \"face_tile\": {"; bool first = true;
                    for (auto& [fi, t] : o.sftile) { snprintf(c, sizeof c, "%s\"%d\": [%.2f, %.2f]", first ? "" : ", ", fi, t[0], t[1]); s += c; first = false; }
                    s += "}";
                }
                if (!o.ssurf.empty()) s += ", \"surface\": " + json_quote(o.ssurf);
                if (!o.solid) s += ", \"solid\": false";
                if (!o.stile_ln) { snprintf(c, sizeof c, ", \"tile_v\": %.2f, \"tile_link\": false", o.stile_v); s += c; }
            }
            if (o.type == "sound" && o.area) { snprintf(c, sizeof c, ", \"start\": \"enter\", \"area\": {\"x\": %.3f, \"z\": %.3f, \"w\": %.2f, \"d\": %.2f, \"yaw\": %.1f}",
                                                        o.tx, o.tz, o.aw, o.ad, o.ayaw); s += c; }
            if (o.type == "sound" && !o.variants) s += ", \"variants\": false";
            if (o.type == "sound" && o.variant_random) s += ", \"variant_order\": \"random\"";
            if (o.type == "effect" && o.fx_off) s += ", \"start\": \"off\"";
            if (o.type == "effect" && o.fx_every > 0) { snprintf(c, sizeof c, ", \"every\": %.2f", o.fx_every); s += c; }
            if (o.type == "house") { snprintf(c, sizeof c, ", \"w\": %.2f, \"d\": %.2f, \"floors\": %d, \"roof\": %.2f, \"wall_tex\": %d, \"roof_tex\": %d, \"window_tex\": %d",
                                              o.hw, o.hd, o.floors, o.roof, o.wall_tex, o.roof_tex, o.window_tex); s += c; }
            if (o.type == "plant") { snprintf(c, sizeof c, ", \"atomic\": %d, \"scale\": %.3f", o.atomic, o.scale); s += c;
                                     if (!o.level.empty() && o.level != "r04_suburbs") s += ", \"level\": " + json_quote(o.level); }
            if (o.autop) s += ", \"auto\": true";
            if (!o.visible && obj_hidable(o)) s += ", \"visible\": false";
            if (!o.layer.empty()) s += ", \"layer\": " + json_quote(o.layer);
            if (o.link > 0) s += ", \"link\": " + std::to_string(o.link);
            if (!o.retex.empty()) {
                s += ", \"retex\": {"; bool first = true;
                for (auto& [k, v] : o.retex) { s += (first ? "" : ", ") + json_quote(k) + ": " + json_quote(v); first = false; }
                s += "}";
                if ((o.type == "piece" || (o.type != "house" && !o.retex.empty())) && (o.rt_sz[0] != 1 || o.rt_sz[1] != 1 || !o.rt_ln)) {
                    snprintf(c, sizeof c, ", \"retex_size\": [%.3f, %.3f]%s", o.rt_sz[0], o.rt_sz[1], o.rt_ln ? "" : ", \"retex_link\": false"); s += c; }
            }
            if (o.roll != 0 && obj_flippable(o)) { snprintf(c, sizeof c, ", \"roll\": %.1f", o.roll); s += c; }
            if (o.pitch != 0 && obj_flippable(o)) { snprintf(c, sizeof c, ", \"pitch\": %.1f", o.pitch); s += c; }
            if (o.type == "scenery" && o.atomic >= 10000 && !o.hide.empty()) {
                s += ", \"hide\": [";
                for (size_t i = 0; i < o.hide.size(); i++) s += (i ? ", " : "") + std::to_string(o.hide[i]);
                s += "]";
            }
            if (o.type == "scenery") { snprintf(c, sizeof c, ", \"level\": %s, \"atomic\": %d, \"scale\": %.3f, \"collide\": %s",
                                                json_quote(o.level).c_str(), o.atomic, o.scale, o.collide ? "true" : "false"); s += c;
                                       if (!o.colside.empty()) s += ", \"col_side\": " + json_quote(o.colside); }
            if (o.type == "sign") s += ", " + sign_fields(o) + ", \"collide\": " + json_quote(o.cmode);
            if (o.type == "model") { snprintf(c, sizeof c, ", \"scale\": %.3f, \"collide\": ", o.scale);
                                     s += ", \"file\": " + json_quote(o.file) + c + json_quote(o.cmode); }
            if (o.odds >= 0) s += ", \"odds\": " + std::to_string(o.odds);
            if (obj_sizable(o) && o.scale != 1) { snprintf(c, sizeof c, ", \"scale\": %.3f", o.scale); s += c; }
            if (o.type == "shape") s += mv_json("tex_move", o.st_mv);
            if (!o.retex.empty()) s += mv_json("retex_move", o.rt_mv);
            if (o.rep_on) { snprintf(c, sizeof c, ", \"repeat\": {\"n\": %d, \"dir\": %d, \"gap\": %.3f, \"step\": [%.4f, %.4f, %.4f]",
                                        o.rep_n, o.rep_dir, o.rep_gap, o.rep_step[0], o.rep_step[1], o.rep_step[2]); s += c;
                            if (o.rep_bend != 0 || o.rep_rise != 0 || o.rep_off[0] != 0 || o.rep_off[1] != 0) {
                                snprintf(c, sizeof c, ", \"bend\": %.3f, \"off\": [%.3f, %.3f]", o.rep_bend, o.rep_off[0], o.rep_off[1]); s += c;
                                if (o.rep_rise != 0) { snprintf(c, sizeof c, ", \"rise\": %.3f", o.rep_rise); s += c; }
                                if (!o.rep_at.empty()) { s += ", \"at\": [";
                                    for (size_t i = 0; i < o.rep_at.size(); i++) { snprintf(c, sizeof c, "%s[%.4f, %.4f, %.4f, %.3f, %.3f, %.3f]", i ? ", " : "", o.rep_at[i][0], o.rep_at[i][1], o.rep_at[i][2], o.rep_at[i][3], o.rep_at[i][4], o.rep_at[i][5]); s += c; }
                                    s += "]"; }
                            }
                            s += "}"; }
            if ((o.type == "scenery" || o.type == "model") && (o.s3[0] != 1 || o.s3[1] != 1 || o.s3[2] != 1)) {
                snprintf(c, sizeof c, ", \"size3\": [%.4f, %.4f, %.4f]", o.s3[0], o.s3[1], o.s3[2]); s += c; }
            if (!o.path.empty()) {
                s += ", \"path\": [";
                for (size_t q = 0; q < o.path.size(); q++) { snprintf(c, sizeof c, "%s[%.2f, %.2f]", q ? ", " : "", o.path[q].first, o.path[q].second); s += c; }
                s += "]";
            }
            s += "}";
        }
        s += "\n ]";
    }
    if (!t.odds.empty()) {
        s += ",\n \"item_odds\": {\"track\": " + std::to_string(t.odds_track) + ", \"tables\": [";
        for (size_t k = 0; k < t.odds.size(); k++) {
            const OddsTable& T = t.odds[k];
            s += std::string(k ? "," : "") + "\n  {\"name\": " + json_quote(T.name) + ", \"by_place\": " + (T.by_place ? "true" : "false") + ", \"odds\": [";
            for (int c = 0; c < 6; c++) {
                s += c ? ", [" : "[";
                for (int i = 0; i < (T.p[c][16] != 0 ? 17 : 16); i++) { char b2[24]; snprintf(b2, sizeof b2, "%s%g", i ? ", " : "", T.p[c][i]); s += b2; }
                s += "]";
            }
            s += "]}";
        }
        s += "\n ]}";
    }
    if (!t.links.empty()) {
        s += ",\n \"links\": [";
        for (size_t k = 0; k < t.links.size(); k++) {
            const Link& L = t.links[k];
            s += std::string(k ? "," : "") + "\n  {\"from\": " + json_quote(L.from) + ", \"out\": " + json_quote(L.out) + ", \"to\": " + json_quote(L.to) + ", \"in\": " + json_quote(L.in) + "}";
        }
        s += "\n ]";
    }
    if (!t.node_pos.empty()) {
        s += ",\n \"nodes\": {";
        int k = 0;
        for (auto& kv : t.node_pos) { char b[96]; snprintf(b, sizeof b, "%s\"%s\": [%.0f, %.0f]", k++ ? ", " : "", kv.first.c_str(), kv.second.first, kv.second.second); s += b; }
        s += "}";
    }
    if (with_ground && !t.terrain.empty()) s += terrain_json(t.terrain);
    if (with_ground && !t.ground_paths.empty()) {
        s += ",\n \"ground_paths\": [";
        for (size_t k = 0; k < t.ground_paths.size(); k++) {
            const GroundPath& p = t.ground_paths[k];
            s += std::string(k ? "," : "") + "\n  {\"pts\": [";
            for (size_t i = 0; i < p.pts.size(); i++) { char b[64]; snprintf(b, sizeof b, "%s[%.4f, %.4f]", i ? ", " : "", p.pts[i][0], p.pts[i][1]); s += b; }
            char b[160]; snprintf(b, sizeof b, "], \"width\": %.3f, \"soft\": %.3f, \"tile\": %.3f, \"tex\": ", p.width, p.soft, p.tile);
            s += b + json_quote(p.tex);
            if (!p.tile_ln) { snprintf(b, sizeof b, ", \"tile_w\": %.3f, \"tile_link\": false", p.tile_w); s += b; }
            s += mv_json("tex_move", p.mv);
            s += p.surface ? "}" : ", \"surface\": false}";
        }
        s += "\n ]";
    }
    if (with_ground && !t.ground_edits.empty()) s += ground_edits_json(t.ground_edits);
    s += "\n}\n";
    return s;
}
static inline bool track_from_json(const std::string& text, Track& t, std::string* err) {
    Json j;
    if (!json_parse(text, j, err)) return false;
    if (j.kind != Json::Obj || j.num("format", 0) != 1) { if (err) *err = "not an SnC Track Editor project (format 1)"; return false; }
    Track n;
    n.name = j.str("name", "Track"); n.id = j.str("id", ""); n.author = j.str("author", "");
    n.laps = (int)j.num("laps", 3); n.scenery = j.boolean("scenery", true);
    n.roads.clear();
    const Json* roads = j.get("roads");
    if (roads && roads->kind == Json::Arr)
        for (const Json& r : roads->a) {
            Road R;
            R.closed = r.boolean("closed", false); R.race = r.boolean("race", false); R.look = r.str("look", ""); R.surface = r.str("surface", ""); R.verge_surface = r.str("verge_surface", ""); R.ai = r.str("ai", "");
            for (int q = 0; q < 3; q++) R.tex[q] = r.str(ROAD_TEX_KEYS[q], ""); R.wstyle = wall_style_of(r.str("wall_style", ""));
            R.trail = r.str("edge", "") == "trail"; R.open = R.trail || r.str("edge", "") == "open";
            R.verge_w = std::clamp((float)r.num("verge_width", 12), 0.0f, 40.0f); R.tex_stretch = r.boolean("tex_stretch", false);
            if (const Json* ts = r.get("tex_size"); ts && ts->kind == Json::Arr)
                for (int q = 0; q < 3 && q < (int)ts->a.size(); q++)
                    if (ts->a[q].kind == Json::Arr && ts->a[q].a.size() >= 2) for (int c = 0; c < 2; c++) R.tsize[q][c] = std::max(0.05f, (float)ts->a[q].a[c].n);
            if (const Json* tl = r.get("tex_link"); tl && tl->kind == Json::Arr)
                for (int q = 0; q < 3 && q < (int)tl->a.size(); q++) R.tlink[q] = tl->a[q].n != 0;
            if (const Json* tf = r.get("tex_size_free"); tf && tf->kind == Json::Arr)
                for (int q = 0; q < 3 && q < (int)tf->a.size(); q++)
                    if (tf->a[q].kind == Json::Arr && tf->a[q].a.size() >= 2) for (int c = 0; c < 2; c++) R.tfree[q][c] = std::max(0.05f, (float)tf->a[q].a[c].n);
            if (const Json* sh = r.get("tex_size_link"); sh && sh->kind == Json::Arr)
                for (int q = 0; q < 3 && q < (int)sh->a.size(); q++) R.tshare[q] = std::max(0.0f, (float)sh->a[q].n);
            if (const Json* tm = r.get("tex_move"); tm && tm->kind == Json::Arr)
                for (int q = 0; q < 3 && q < (int)tm->a.size(); q++)
                    if (tm->a[q].kind == Json::Arr && tm->a[q].a.size() >= 3) for (int c = 0; c < 3; c++) R.tmove[q][c] = (float)tm->a[q].a[c].n;
            R.wall_in = std::max(0.0f, (float)r.num("wall_in", 0));
            const Json* ps = r.get("points");
            float w0 = 18;
            if (ps && ps->kind == Json::Arr) {
                for (const Json& p : ps->a) {
                    Pt q(V3{(float)p.num("x", 0), (float)p.num("y", 0), (float)p.num("z", 0)});
                    std::string j = p.str("jump", ""); q.jump = j == "ramp" ? 1 : j == "launch" ? 2 : 0;
                    q.tunnel = p.boolean("tunnel", false) && !q.jump;
                    std::string e = p.str("edge", ""); q.edge = e == "open" ? 1 : e == "walls" ? 2 : 0;
                    if (p.get("wall_style")) q.wstyle = wall_style_of(p.str("wall_style", "")) + 1;
                    q.bank = std::clamp((float)p.num("bank", 0), -30.0f, 30.0f);
                    if (const Json* tn = p.get("tan"); tn && tn->kind == Json::Arr && tn->a.size() >= 3) { q.tan_on = true; q.tan = V3{(float)tn->a[0].n, (float)tn->a[1].n, (float)tn->a[2].n}; }
                    q.dur = std::clamp((float)p.num("dur", 1), 0.01f, 100.0f);
                    R.pts.push_back(q);
                }
                if (!ps->a.empty()) w0 = (float)ps->a[0].num("width", 18);
            }
            R.width = (float)r.num("width", w0);
            n.roads.push_back(R);
        }
    if (n.roads.empty()) n.roads.push_back(Road{});
    const Json* rooms = j.get("rooms");
    if (rooms && rooms->kind == Json::Arr)
        for (const Json& r : rooms->a)
            n.rooms.push_back(Room{(float)r.num("x", 0), (float)r.num("y", 4), (float)r.num("z", 0), (float)r.num("radius", 60), (int)r.num("sides", 24)});
    n.auto_items = j.boolean("auto_items", false);   // (off unless the track turned them on; user 2026-12-10, "it also should be turned off by default")
    if (const Json* g = j.get("ground"); g && g->kind == Json::Bool) n.ground = g->b ? 1 : 0;
    n.look = j.str("look", ""); n.ground_look = j.str("ground_look", ""); n.ground_surface = j.str("ground_surface", "");
    n.play_margin = (float)j.num("play_margin", 150);
    {   const std::string es = j.str("edge_style", ""); n.edge_style = es == "fence" ? 1 : es == "rocks" ? 2 : es == "invisible" ? 0 : 3; }
    n.ground_auto = j.boolean("ground_auto", true); n.ground_cell = ground_cell_of((float)j.num("ground_cell", 20));
    n.route_on_ground = j.boolean("route_on_ground", false);
    if (const Json* rl = j.get("racing_line"); rl && rl->kind == Json::Arr)
        for (const Json& p : rl->a) if (p.kind == Json::Obj) { n.racing_line.push_back(V3{(float)p.num("x", 0), (float)p.num("y", 0), (float)p.num("z", 0)}); n.racing_loose.push_back(std::clamp((float)p.num("loose", 0), 0.0f, 40.0f)); }
    if (const Json* rs = j.get("racing_splits"); rs && rs->kind == Json::Arr)
        for (const Json& e : rs->a) {
            if (e.kind != Json::Obj) continue;
            Track::RaceSplit sp; sp.odds = e.str("odds", "") == "length" ? -1 : std::clamp((int)lround(e.num("odds", 40)), -1, 100);   // (-1: by its length)
            if (const Json* ps = e.get("points"); ps && ps->kind == Json::Arr)
                for (const Json& p : ps->a) if (p.kind == Json::Obj) { sp.pts.push_back(V3{(float)p.num("x", 0), (float)p.num("y", 0), (float)p.num("z", 0)}); sp.loose.push_back(std::clamp((float)p.num("loose", 0), 0.0f, 40.0f)); }
            if (sp.pts.size() >= 2) n.racing_splits.push_back(sp);
        }
    if (const Json* iw = j.get("inv_walls"); iw && iw->kind == Json::Arr)
        for (const Json& e : iw->a) {
            if (e.kind != Json::Obj) continue;
            InvWall w; w.h = std::clamp((float)e.num("h", 30), 0.5f, 400.0f); w.depth = std::clamp((float)e.num("depth", 4), 0.0f, 100.0f);
            w.thick = std::clamp((float)e.num("thick", 2), 0.2f, 60.0f); w.lift = std::clamp((float)e.num("lift", 0), -100.0f, 400.0f); w.closed = e.boolean("closed", false);
            w.top = e.boolean("top", false); w.bottom = e.boolean("bottom", false);
            if (const Json* p = e.get("pts"); p && p->kind == Json::Arr)
                for (const Json& q : p->a) if (q.kind == Json::Arr && q.a.size() >= 2) {
                    w.pts.push_back({(float)q.a[0].n, (float)q.a[1].n});
                    if (q.a.size() >= 4 && (q.a[2].n != 0 || q.a[3].n != 0)) { w.off.resize(w.pts.size()); w.off.back() = {std::clamp((float)q.a[2].n, -400.0f, 400.0f), std::clamp((float)q.a[3].n, -100.0f, 400.0f)}; }
                }
            if (!w.off.empty()) w.off.resize(w.pts.size());
            if (w.pts.size() >= 2) n.inv_walls.push_back(w);
        }
    if (const Json* co = j.get("col_off"); co && co->kind == Json::Arr)
        for (const Json& e : co->a) {
            if (e.kind != Json::Obj) continue;
            ColOff f; f.mat = (int)e.num("m", 0);
            if (const Json* p = e.get("p"); p && p->kind == Json::Arr)
                for (const Json& q : p->a) if (q.kind == Json::Arr && q.a.size() >= 3) f.c.push_back({(float)q.a[0].n, (float)q.a[1].n, (float)q.a[2].n});
            if (f.c.size() >= 3) n.col_off.push_back(f);
        }
    if (const Json* rp = j.get("respawn_points"); rp && rp->kind == Json::Arr)
        for (const Json& p : rp->a) if (p.kind == Json::Obj) n.respawn_points.push_back(RespPt{(float)p.num("x", 0), (float)p.num("y", 0), (float)p.num("z", 0), (float)p.num("yaw", 0)});
    if (const Json* ro = j.get("respawn_on"); ro && ro->kind == Json::Obj) {
        n.resp_road = ro->boolean("road", true); n.resp_ground = ro->boolean("ground", true); n.resp_obj = ro->boolean("objects", true);
    }
    n.ground_soft = j.boolean("ground_soft", false);
    n.ground_smooth = j.boolean("ground_smooth", false);
    n.ground_border = j.str("ground_border", "") == "smooth";
    if (const Json* gm = j.get("ground_tex_move"); gm && gm->kind == Json::Obj)
        for (auto& kv : gm->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 3)
            n.ground_tex_move[kv.first] = {(float)kv.second.a[0].n, (float)kv.second.a[1].n, (float)kv.second.a[2].n};
    if (const Json* gs = j.get("ground_tex_size"); gs && gs->kind == Json::Obj)
        for (auto& kv : gs->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 2 && !kv.first.empty())
            n.ground_tex_size[kv.first] = {std::clamp((float)kv.second.a[0].n, 0.05f, 20.0f), std::clamp((float)kv.second.a[1].n, 0.05f, 20.0f),
                                           kv.second.a.size() > 2 ? (float)kv.second.a[2].n : 1.0f};
    n.ground_road_level = j.boolean("ground_road_level", false);
    n.ground_sided = j.boolean("ground_sided", n.ground_road_level);
    if (const Json* gr = j.get("ground_rules"); gr && gr->kind == Json::Arr)
        for (const Json& e : gr->a) {
            if (e.kind != Json::Obj) continue;
            GroundRule r; r.tex = e.str("tex", ""); r.value = (float)e.num("value", 0);
            const std::string w = e.str("when", "");
            r.when = w == "steeper" ? 0 : w == "higher" ? 1 : w == "lower" ? 2 : -1;
            if (!r.tex.empty() && r.when >= 0) n.ground_rules.push_back(r);
        }
    if (const Json* ts = j.get("terrain"); ts && ts->kind == Json::Arr)
        for (const Json& e : ts->a) {
            if (e.kind != Json::Obj) continue;
            const std::string kd = e.str("kind", "");
            int kind = -1; for (int k = 0; k < TS_KINDS; k++) if (kd == TERRAIN_KEYS[k]) kind = k;
            if (kind < 0) continue;
            TerrainShape sh = terrain_new(kind, (float)e.num("x", 0), (float)e.num("z", 0));
            sh.yaw = (float)e.num("yaw", 0); sh.width = (float)e.num("width", sh.width); sh.length = (float)e.num("length", sh.length);
            sh.height = (float)e.num("height", sh.height); sh.top = (float)e.num("top", sh.top); sh.steps = (int)e.num("steps", 4);
            sh.ground = e.boolean("ground", true);
            sh.y = (float)e.num("y", 0); sh.pitch = (float)e.num("pitch", 0); sh.roll = (float)e.num("roll", 0);
            terrain_snap(sh);
            n.terrain.push_back(sh);
        }
    if (const Json* gp = j.get("ground_paths"); gp && gp->kind == Json::Arr)
        for (const Json& e : gp->a) {
            if (e.kind != Json::Obj) continue;
            GroundPath p;
            if (const Json* ps = e.get("pts"); ps && ps->kind == Json::Arr)
                for (const Json& a : ps->a) if (a.kind == Json::Arr && a.a.size() >= 2) p.pts.push_back({(float)a.a[0].n, (float)a.a[1].n});
            p.width = (float)e.num("width", 6); p.soft = (float)e.num("soft", 0.35); p.tile = (float)e.num("tile", 6);
            p.tile_ln = e.boolean("tile_link", true); p.tile_w = (float)e.num("tile_w", p.tile); mv_load(e, "tex_move", p.mv);
            p.tex = e.str("tex", ""); p.surface = e.boolean("surface", true);
            path_tidy(p);
            if (p.pts.size() >= 2 && !p.tex.empty()) n.ground_paths.push_back(p);
        }
    if (const Json* et = j.get("editor_test"); et && et->kind == Json::Obj) {
        n.test_mode = et->str("mode", "race") == "tt" ? 1 : 0; n.test_char = std::clamp((int)et->num("char", 0), 0, 11);
    }
    n.ai_catchup = std::clamp((float)j.num("ai_catchup", 1), 0.0f, 3.0f); n.ai_reverse = std::clamp((float)j.num("ai_reverse_catchup", 1), 0.0f, 3.0f);
    if (const Json* ly = j.get("layers"); ly && ly->kind == Json::Arr)
        for (const Json& L : ly->a) if (L.kind == Json::Obj) { Layer l; l.name = L.str("name", "Layer"); l.hidden = L.boolean("hidden", false); l.locked = L.boolean("locked", false); n.layers.push_back(l); }
    if (const Json* it = j.get("intro"); it && it->kind == Json::Obj) {
        const std::string m = it->str("mode", "auto"); n.intro_mode = m == "own" ? 1 : m == "none" ? 2 : 0; n.intro_smooth = it->boolean("smooth", true);
        if (const Json* ks = it->get("keys"); ks && ks->kind == Json::Arr)
            for (const Json& e : ks->a) if (const Json* at = e.get("at"); at && at->kind == Json::Arr && at->a.size() >= 3) {
                IntroKey q; for (int k = 0; k < 3; k++) q.pos[k] = (float)at->a[k].n;
                q.secs = std::clamp((float)e.num("secs", 3), 0.1f, 60.0f); q.yaw = (float)e.num("yaw", 0) / 57.29578f; q.pitch = (float)e.num("pitch", 0) / 57.29578f;
                n.intro.push_back(q);
            }
    }
    if (const Json* cm = j.get("editor_camera"); cm && cm->kind == Json::Arr && cm->a.size() >= 5) {
        n.cam_on = true; for (int k = 0; k < 7 && k < (int)cm->a.size(); k++) n.cam[k] = (float)cm->a[k].n;
    }
    if (const Json* sp = j.get("editor_spawn"); sp && sp->kind == Json::Arr && sp->a.size() >= 4) { n.spawn_on = true; for (int k = 0; k < 4; k++) n.spawn[k] = (float)sp->a[k].n; }
    n.sky = j.str("sky", ""); n.music = j.str("music", "");
    n.menu_image = j.str("menu_image", "");
    if (const Json* a = j.get("atmosphere"); a && a->kind == Json::Obj) {
        n.atmos.like = a->str("like", "");
        for (int k = 0; k < 8; k++) {
            const Json* f = a->get(MOOD_KEYS[k]);
            if (!f) continue;
            if (f->kind == Json::Num) { n.atmos.v[k][0] = (float)f->n; n.atmos.has[k] = true; }
            else if (f->kind == Json::Arr) {
                for (int c = 0; c < MOOD_N[k] && c < (int)f->a.size(); c++) n.atmos.v[k][c] = (float)f->a[c].n;
                n.atmos.has[k] = true;
            }
        }
    }
    if (const Json* pp = j.get("populate"); pp && pp->kind == Json::Obj) {
        n.pop_houses = (float)pp->num("houses", 1); n.pop_plants = (float)pp->num("plants", 1); n.pop_roadside = (float)pp->num("roadside", 1);
        n.pop_theme = pp->str("theme", "suburbs");
        n.pop_rows = (int)pp->num("item_rows", 6); n.pop_pads = (int)pp->num("pads", 1); n.pop_seed = (int)pp->num("seed", 0);
    }
    const Json* ob = j.get("objects");
    if (ob && ob->kind == Json::Arr)
        for (const Json& o : ob->a) {
            Obj q; q.type = o.str("type", "item"); q.model = o.str("model", "");
            q.x = (float)o.num("x", 0); q.y = (float)o.num("y", 4); q.z = (float)o.num("z", 0); q.yaw = (float)o.num("yaw", 0);
            q.force = (int)o.num("force", 0); q.respawn = (int)o.num("respawn", 0); q.count = (int)o.num("count", 3);
            q.spacing = (float)o.num("spacing", 10); q.size = (float)o.num("size", 10);
            q.odds = (int)o.num("odds", -1);
            q.visible = o.boolean("visible", true); q.pad_hidden = o.boolean("hidden", false); q.pad_anydir = o.boolean("any_direction", false);
            q.cw = std::clamp((float)o.num("width", 60), 4.0f, 1000.0f);
            q.ch = o.get("height") ? std::clamp((float)o.num("height", 30), 4.0f, 400.0f) : 0.0f;
            if (q.type == "finish" && !o.get("height")) q.cw = FINISH_W;   // (made before it had a size: the game's, as it was)
            q.kind = o.str("kind", "");
            q.level = o.str("level", ""); q.atomic = (int)o.num("atomic", -1); q.scale = (float)o.num("scale", 1); q.collide = o.boolean("collide", true);
            q.colside = o.str("col_side", ""); if (q.colside == "auto") q.colside.clear();
            q.file = o.str("file", ""); q.cmode = o.str("collide", "box");
            q.autop = o.boolean("auto", false);
            q.roll = (float)o.num("roll", o.boolean("upside_down", false) ? 180.0 : 0.0); q.pitch = (float)o.num("pitch", 0.0);
            if (const Json* hd = o.get("hide"); hd && hd->kind == Json::Arr) for (const Json& v : hd->a) q.hide.push_back((int)v.n);
            if (const Json* rt = o.get("retex"); rt && rt->kind == Json::Obj)
                for (auto& kv : rt->o) if (kv.second.kind == Json::Str && kv.second.s.find(':') != std::string::npos && !kv.first.empty()) q.retex[kv.first] = kv.second.s;
            if (const Json* a = o.get("retex_size"); a && a->kind == Json::Arr && a->a.size() >= 2)
                for (int i = 0; i < 2; i++) q.rt_sz[i] = std::clamp((float)a->a[i].n, 0.05f, 20.0f);
            if (const Json* rp = o.get("repeat"); rp && rp->kind == Json::Obj) {
                q.rep_on = true; q.rep_n = std::clamp((int)rp->num("n", 1), 1, 200); q.rep_dir = std::clamp((int)rp->num("dir", 2), 0, 3);
                q.rep_gap = (float)rp->num("gap", 0); q.rep_bend = std::clamp((float)rp->num("bend", 0), -90.0f, 90.0f);
                q.rep_rise = std::clamp((float)rp->num("rise", 0), -90.0f, 90.0f);
                if (const Json* of = rp->get("off"); of && of->kind == Json::Arr && of->a.size() >= 2) for (int i = 0; i < 2; i++) q.rep_off[i] = (float)of->a[i].n;
                if (const Json* st = rp->get("step"); st && st->kind == Json::Arr && st->a.size() >= 3) for (int i = 0; i < 3; i++) q.rep_step[i] = (float)st->a[i].n;
            }
            mv_load(o, "tex_move", q.st_mv); mv_load(o, "retex_move", q.rt_mv);
            if (const Json* a = o.get("size3"); a && a->kind == Json::Arr && a->a.size() >= 3)
                for (int i = 0; i < 3; i++) q.s3[i] = std::clamp((float)a->a[i].n, 0.05f, 20.0f);
            q.rt_ln = o.boolean("retex_link", true);
            q.hw = (float)o.num("w", 24); q.hd = (float)o.num("d", 16); q.roof = (float)o.num("roof", 7); q.floors = (int)o.num("floors", 3);
            q.wall_tex = (int)o.num("wall_tex", 0); q.roof_tex = (int)o.num("roof_tex", 0); q.window_tex = (int)o.num("window_tex", 0);
            if (const Json* pa = o.get("path"); pa && pa->kind == Json::Arr)
                for (const Json& pt : pa->a) if (pt.kind == Json::Arr && pt.a.size() >= 2) q.path.push_back({(float)pt.a[0].n, (float)pt.a[1].n});
            q.tx = (float)o.num("tx", q.x); q.ty = (float)o.num("ty", q.y); q.tz = (float)o.num("tz", q.z);
            if (q.type == "launch") {
                q.lchance = std::clamp((float)o.num("chance", 100), 0.0f, 100.0f);
                if (const Json* la = o.get("landings"); la && la->kind == Json::Arr)
                    for (const Json& L : la->a) if (L.kind == Json::Arr && L.a.size() >= 3)
                        q.lands.push_back({(float)L.a[0].n, (float)L.a[1].n, (float)L.a[2].n, L.a.size() > 3 ? std::clamp((float)L.a[3].n, 0.0f, 100.0f) : 100.0f});
            }
            if (q.type == "shape") {                     // (trackshape.settings: the same limits)
                static const char* SK[6] = {"box", "wedge", "cylinder", "sphere", "cone", "pyramid"};
                bool known = false; for (const char* k : SK) known |= q.kind == k;
                if (!known) q.kind = "box";
                q.pw = std::clamp((float)o.num("width", 16), 0.5f, 400.0f); q.ph = std::clamp((float)o.num("height", 8), 0.5f, 400.0f);
                q.pl = std::clamp((float)o.num("length", 4), 0.5f, 400.0f); q.stile = std::clamp((float)o.num("tile", 8), 0.5f, 200.0f);
                q.stile_ln = o.boolean("tile_link", true); q.stile_v = q.stile_ln ? q.stile : std::clamp((float)o.num("tile_v", q.stile), 0.5f, 200.0f);
                q.stex = o.str("texture", ""); q.ssurf = o.str("surface", ""); q.solid = o.boolean("solid", true);
                if (const Json* ft = o.get("face_tex"); ft && ft->kind == Json::Obj)
                    for (auto& kv : ft->o) if (kv.second.kind == Json::Str && !kv.second.s.empty()) q.sface[atoi(kv.first.c_str())] = kv.second.s;
                if (const Json* fm = o.get("face_move"); fm && fm->kind == Json::Obj)
                    for (auto& kv : fm->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 3)
                        q.sfmv[atoi(kv.first.c_str())] = {(float)kv.second.a[0].n, (float)kv.second.a[1].n, (float)kv.second.a[2].n};
                if (const Json* fs = o.get("face_tile"); fs && fs->kind == Json::Obj)
                    for (auto& kv : fs->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 2)
                        q.sftile[atoi(kv.first.c_str())] = {std::clamp((float)kv.second.a[0].n, 0.5f, 200.0f), std::clamp((float)kv.second.a[1].n, 0.5f, 200.0f)};
                if (const Json* a = o.get("color"); a && a->kind == Json::Arr) for (size_t i = 0; i < 3 && i < a->a.size(); i++) q.scol[i] = std::clamp((int)a->a[i].n, 0, 255);
            }
            if (q.type == "piece") {
                const PieceKind& pk = PIECE_KINDS[piece_kind_of(q.kind)]; q.kind = pk.key;
                const int kd = piece_kind_of(q.kind);
                q.pw = std::clamp((float)o.num("width", pk.w), piece_limit(kd, 0)[0], piece_limit(kd, 0)[1]);
                q.pl = std::clamp((float)o.num("length", pk.l), piece_limit(kd, 1)[0], piece_limit(kd, 1)[1]);
                q.ph = std::clamp((float)o.num("height", pk.h), piece_limit(kd, 2)[0], piece_limit(kd, 2)[1]);
                if (kd == PIECE_LOOP) q.pl = q.ph;
                q.pstyle = o.str("style", ""); if (q.pstyle == "plain") q.pstyle.clear();
                q.rigid = o.boolean("rigid", false);
                if (const Json* ft = o.get("face_tex"); ft && ft->kind == Json::Obj)
                    for (auto& kv : ft->o) if (kv.second.kind == Json::Str && !kv.second.s.empty()) q.sface[atoi(kv.first.c_str())] = kv.second.s;
                if (const Json* fm = o.get("face_move"); fm && fm->kind == Json::Obj)
                    for (auto& kv : fm->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 3)
                        q.sfmv[atoi(kv.first.c_str())] = {(float)kv.second.a[0].n, (float)kv.second.a[1].n, (float)kv.second.a[2].n};
                if (const Json* fs = o.get("face_tile"); fs && fs->kind == Json::Obj)
                    for (auto& kv : fs->o) if (kv.second.kind == Json::Arr && kv.second.a.size() >= 2)
                        q.sftile[atoi(kv.first.c_str())] = {std::clamp((float)kv.second.a[0].n, 0.05f, 20.0f), std::clamp((float)kv.second.a[1].n, 0.05f, 20.0f)};
                q.phide.clear();
                if (const Json* a = o.get("hide"); a && a->kind == Json::Arr)
                    for (int p = 0; p < PIECE_PART_N; p++)
                        for (const Json& e : a->a) if (e.kind == Json::Str && e.s == PIECE_PARTS[p].key) { q.phide += (q.phide.empty() ? "" : " ") + e.s; break; }
                if (piece_building(kd)) { q.rigid = true; if (q.pstyle.empty()) q.pstyle = "suburbs"; }   // (always themed, their own shape)
            }
            if (q.type == "mover") {
                q.kind = MOVER_KINDS[mover_kind_of(q.kind)].key; q.mid = (int)o.num("id", -1); q.start_open = o.str("start", "") == "open";
                const MoverKind& mk = MOVER_KINDS[mover_kind_of(q.kind)];
                q.mv_secs = mk.secs; q.mv_swing = mk.swing; if (q.kind == "trapdoor") q.mv_move[1] = 0;
                q.file = o.str("model", ""); q.model.clear(); q.scale = (float)o.num("model_scale", 1); q.mv_swing2 = mk.swing;
                q.hull_shape = o.str("hull", "") == "shape";
                q.mv_size = q.kind == "bridge" ? std::clamp((float)o.num("size", 1), 0.4f, 2.5f) : 1.0f;
                q.mo_launch = std::clamp((float)o.num("launch", 1), 0.0f, 3.0f);
                if (q.kind == "object") {                    // (a moving object: its look, its keys)
                    q.level = o.str("level", ""); q.atomic = (int)o.num("atomic", -1);
                    if (q.file.empty() && !q.level.empty()) q.scale = std::clamp((float)o.num("scale", 1), 0.05f, 20.0f);
                    if (const Json* mo = o.get("motion"); mo && mo->kind == Json::Obj) {
                        const std::string lp = mo->str("loop", "round");
                        q.mo_loop = lp == "once" ? 0 : lp == "back" ? 1 : 2; q.mo_race = mo->str("start", "race") != "set off"; q.mv_ease = mo->boolean("ease", false);
                        if (const Json* ks = mo->get("keys"); ks && ks->kind == Json::Arr)
                            for (const Json& e : ks->a) {
                                if (e.kind != Json::Obj) continue;
                                MoveKey k; k.t = std::clamp((float)e.num("t", 0), 0.0f, 600.0f);
                                if (const Json* a = e.get("move"); a && a->kind == Json::Arr && a->a.size() == 3) for (int i = 0; i < 3; i++) k.move[i] = (float)a->a[i].n;
                                if (const Json* a = e.get("turn"); a && a->kind == Json::Arr && a->a.size() == 3) for (int i = 0; i < 3; i++) k.turn[i] = (float)a->a[i].n;
                                q.mo_keys.push_back(k);
                            }
                        std::stable_sort(q.mo_keys.begin(), q.mo_keys.end(), [](const MoveKey& a, const MoveKey& b) { return a.t < b.t; });
                    }
                }
                if (const Json* cl = o.get("clip"); q.kind != "object" && cl && cl->kind == Json::Obj) {
                    q.own_move = true;
                    q.mv_secs = std::clamp((float)cl->num("seconds", mk.secs), 0.1f, 60.0f); q.mv_ease = cl->boolean("ease", false);
                    q.mv_swing = q.mv_swing2 = std::clamp((float)cl->num("swing", mk.swing), -180.0f, 180.0f);
                    if (const Json* a = cl->get("swing"); a && a->kind == Json::Arr && a->a.size() == 2) {   // (the trapdoor's leaves: back, front)
                        q.mv_swing = std::clamp((float)a->a[0].n, -180.0f, 180.0f); q.mv_swing2 = std::clamp((float)a->a[1].n, -180.0f, 180.0f); }
                    if (const Json* a = cl->get("move"); a && a->kind == Json::Arr && a->a.size() == 3) for (int i = 0; i < 3; i++) q.mv_move[i] = (float)a->a[i].n;
                    if (const Json* a = cl->get("turn"); a && a->kind == Json::Arr && a->a.size() == 3) for (int i = 0; i < 3; i++) q.mv_turn[i] = (float)a->a[i].n;
                }
                if (const Json* h = o.get("hull"); h && h->kind == Json::Arr && h->a.size() == 1 && h->a[0].kind == Json::Arr && h->a[0].a.size() == 6) {
                    const auto& b = h->a[0].a;
                    q.own_hull = true;
                    q.hull_w = (float)std::fabs(b[3].n - b[0].n); q.hull_h = (float)std::fabs(b[4].n - b[1].n); q.hull_d = (float)std::fabs(b[5].n - b[2].n);
                    q.hull_at[0] = (float)(b[0].n + b[3].n) / 2; q.hull_at[1] = (float)std::min(b[1].n, b[4].n); q.hull_at[2] = (float)(b[2].n + b[5].n) / 2;
                }
            }
            if (q.type != "mover") q.mid = (int)o.num("id", -1);
            q.layer = o.str("layer", ""); q.link = std::max(0, (int)o.num("link", 0));
            if (q.type == "sign") {
                q.text = o.str("text", "Sign"); q.font = o.str("font", "bold"); q.cmode = o.str("collide", "none");
                q.sgw = std::clamp((float)o.num("width", 24), 0.5f, 400.0f); q.sgh = std::clamp((float)o.num("height", 8), 0.5f, 400.0f);
                q.lift = std::clamp((float)o.num("lift", 5), 0.0f, 200.0f);
                { const int r = (int)o.num("res", 256); q.sgres = r <= 128 ? 128 : r <= 256 ? 256 : r <= 512 ? 512 : 1024; }
                auto col = [&](const char* k, int* v) { if (const Json* a = o.get(k); a && a->kind == Json::Arr && a->a.size() >= 3)
                    for (size_t i = 0; i < 4; i++) v[i] = i < a->a.size() ? std::clamp((int)a->a[i].n, 0, 255) : 255; };
                col("text_color", q.tcol); col("bg_color", q.bcol);
                q.outline = o.boolean("outline", true); q.post = o.boolean("post", true); q.two_sided = o.boolean("two_sided", true);
                q.picture = o.str("picture", "");
            }
            if (q.type == "counter") { q.ccount = std::clamp((int)o.num("count", 2), 1, 999); q.again = o.boolean("again", false); }
            if (q.type == "breakable") {
                if (const Json* op = o.get("opens"); op && op->kind == Json::Arr) for (const Json& v : op->a) q.opens.push_back((int)v.n);
                q.otime = (float)o.num("time", 0);
            }
            if (q.type == "timer") {
                if (const Json* op = o.get("opens"); op && op->kind == Json::Arr) for (const Json& v : op->a) q.opens.push_back((int)v.n);
                q.every = std::clamp((float)o.num("every", 10), TIMER_MIN, TIMER_MAX); q.otime = (float)o.num("time", 3); q.delay = (float)o.num("delay", 0);
            }
            if (q.type == "lever") {
                if (const Json* op = o.get("opens"); op && op->kind == Json::Arr) for (const Json& v : op->a) q.opens.push_back((int)v.n);
                q.otime = (float)o.num("time", 5); q.aw = (float)o.num("aw", LEVER_AW); q.ad = (float)o.num("ad", LEVER_AD);
            }
            q.fx_off = o.str("start", "") == "off"; q.fx_every = std::max(0.0f, (float)o.num("every", 0));
            q.area = o.str("start", "") == "enter"; q.variants = o.boolean("variants", true); q.variant_random = o.str("variant_order", "") == "random";
            if (const Json* ar = o.get("area"); ar && ar->kind == Json::Obj) {
                q.tx = (float)ar->num("x", q.x); q.tz = (float)ar->num("z", q.z); q.aw = (float)ar->num("w", 20); q.ad = (float)ar->num("d", 20);
                q.ayaw = (float)ar->num("yaw", 0);
            }
            n.objects.push_back(q);
        }
    if (const Json* io = j.get("item_odds"); io && io->kind == Json::Obj) {
        n.odds_track = (int)io->num("track", -1);
        if (const Json* ts = io->get("tables"); ts && ts->kind == Json::Arr)
            for (const Json& tj : ts->a) {
                OddsTable T; T.name = tj.str("name", "Odds"); T.by_place = tj.boolean("by_place", true);
                if (const Json* od = tj.get("odds"); od && od->kind == Json::Arr)
                    for (int c = 0; c < 6 && c < (int)od->a.size(); c++)
                        for (int i = 0; i < 17 && i < (int)od->a[c].a.size(); i++) T.p[c][i] = (float)od->a[c].a[i].n;
                n.odds.push_back(T);
            }
    }
    if (const Json* ls = j.get("links"); ls && ls->kind == Json::Arr)
        for (const Json& L : ls->a) if (L.kind == Json::Obj) n.links.push_back(Link{L.str("from", ""), L.str("out", ""), L.str("to", ""), L.str("in", "")});
    if (const Json* np = j.get("nodes"); np && np->kind == Json::Obj)
        for (auto& kv : np->o) if (kv.second.kind == Json::Arr && kv.second.a.size() == 2) n.node_pos[kv.first] = {(float)kv.second.a[0].n, (float)kv.second.a[1].n};
    const Json* hz = j.get("hazards");
    if (hz && hz->kind == Json::Arr)
        for (const Json& h : hz->a)
        {
            n.hazards.push_back(Hazard{h.str("kind", "spin") == "pit" ? 0 : 1, (float)h.num("x", 0), (float)h.num("y", 4), (float)h.num("z", 0), (float)h.num("radius", 8)});
            Hazard& q = n.hazards.back();
            q.mid = (int)h.num("id", -1);
            auto size2 = [&](const char* key, float* v) { if (const Json* s = h.get(key); s && s->kind == Json::Arr && s->a.size() == 2) { v[0] = std::max(0.05f, (float)s->a[0].n); v[1] = std::max(0.05f, (float)s->a[1].n); } };
            if (q.kind == 0) {                            // (pitshape.settings; an old pit: round, w = d = radius)
                const std::string sh = h.str("shape", "round");
                q.shape = sh == "square" ? 1 : sh == "custom" ? 2 : 0;
                q.w = (float)h.num("w", q.radius); q.d = (float)h.num("d", q.radius); q.yaw = (float)h.num("yaw", 0);
                q.depth = (float)h.num("depth", 20);
                if (const Json* ol = h.get("outline"); ol && ol->kind == Json::Arr)
                    for (const Json& p : ol->a) if (p.kind == Json::Arr && p.a.size() == 2) q.outline.push_back({(float)p.a[0].n, (float)p.a[1].n});
                if (q.shape == 2 && q.outline.size() < 3) q.shape = 0;
                q.wall_tex = h.str("wall_tex", ""); size2("wall_size", q.wall_sz); mv_load(h, "wall_move", q.wall_mv);
                q.bottom = h.boolean("bottom", false); q.bottom_depth = (float)h.num("bottom_depth", q.depth);
                q.bottom_tex = h.str("bottom_tex", ""); size2("bottom_size", q.bottom_sz); mv_load(h, "bottom_move", q.bottom_mv);
                q.fog = h.boolean("fog", false); q.fog_dark = (float)h.num("fog_dark", 0.85); q.fog_from = (float)h.num("fog_from", 2);
                q.wall_ln = h.boolean("wall_size_link", false); q.bottom_ln = h.boolean("bottom_size_link", false);
                pit_sync(q);
            } else { q.tex = h.str("tex", ""); size2("tex_size", q.tex_sz); q.tex_ln = h.boolean("tex_size_link", false); mv_load(h, "tex_move", q.tex_mv); }
        }
    if (const Json* zs = j.get("zones"); zs && zs->kind == Json::Arr)
        for (const Json& e : zs->a) {
            Zone z; const std::string k = e.str("kind", "respawn");
            z.kind = k == "lava" ? 1 : k == "water" ? 2 : 0;
            z.x = (float)e.num("x", 0); z.y = (float)e.num("y", 4); z.z = (float)e.num("z", 0);
            z.w = (float)e.num("w", 20); z.d = (float)e.num("d", 20); z.yaw = (float)e.num("yaw", 0);
            z.depth = (float)e.num("depth", z.kind == 0 ? 10 : z.kind == 2 ? 3 : 1); z.round = e.str("shape", "box") == "round";
            if (e.str("shape", "") == "custom")
                if (const Json* ol = e.get("outline"); ol && ol->kind == Json::Arr) {
                    for (const Json& p : ol->a) if (p.kind == Json::Arr && p.a.size() >= 2) z.outline.push_back({(float)p.a[0].n, (float)p.a[1].n});
                    z.custom = z.outline.size() >= 3;
                }
            z.deep = e.boolean("deep", false) && z.kind == 2; z.look = e.str("look", "");
            z.fill = e.boolean("fill", false) && z.kind == 2;
            z.dig = e.boolean("dig", false);
            {   static const char* SHOW[4] = {"none", "water", "lava", "custom"};
                const std::string act = e.str("act", ""), show = e.str("show", "");
                if (act == "respawn" || act == "water" || act == "none") {
                    z.act = act == "none" ? 2 : act == "water"; z.show = z.act ? 1 : 0;
                    for (int q = 0; q < 4; q++) if (show == SHOW[q]) z.show = q;
                } else { z.act = z.kind == 2; z.show = z.kind == 0 ? 0 : z.kind == 1 ? 2 : 1; }
                z.tex = e.str("tex", ""); z.speed = (float)e.num("speed", 1); z.tex_ln = e.boolean("tex_size_link", false); mv_load(e, "tex_move", z.tex_mv);
                if (const Json* s = e.get("tex_size"); s && s->kind == Json::Arr && s->a.size() == 2) { z.tex_sz[0] = std::max(0.05f, (float)s->a[0].n); z.tex_sz[1] = std::max(0.05f, (float)s->a[1].n); }
                const bool deep = z.deep, fill = z.fill; zone_sync(z);
                if (z.kind == 2) { z.deep = deep || (e.boolean("deep", false)); z.fill = fill || e.boolean("fill", false); }
            }
            n.zones.push_back(z);
        }
    if (const Json* ge = j.get("ground_edits"); ge && ge->kind == Json::Obj) {
        auto rd = [&](const char* name, std::map<std::pair<int, int>, float>& m) {
            if (const Json* a = ge->get(name); a && a->kind == Json::Arr)
                for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 3) m[{(int)e.a[0].n, (int)e.a[1].n}] = (float)e.a[2].n;
        };
        rd("raise", n.ground_edits.raise); rd("level", n.ground_edits.level);
        for (auto& kv : n.ground_edits.level) n.ground_edits.raise.erase(kv.first);
        if (const Json* a = ge->get("paint_tex"); a && a->kind == Json::Arr) for (const Json& e : a->a) n.ground_edits.tex.push_back(e.s);
        n.ground_edits.tex_soft.assign(n.ground_edits.tex.size(), 0);
        if (const Json* a = ge->get("paint_soft"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if ((int)e.n >= 0 && (int)e.n < (int)n.ground_edits.tex_soft.size()) n.ground_edits.tex_soft[(int)e.n] = 1;
        n.ground_edits.tex_tint.assign(n.ground_edits.tex.size(), 0xFFFFFFu);
        if (const Json* a = ge->get("paint_tint"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 4 && (int)e.a[0].n >= 0 && (int)e.a[0].n < (int)n.ground_edits.tex_tint.size())
                n.ground_edits.tex_tint[(int)e.a[0].n] = ((uint32_t)std::clamp((int)e.a[1].n, 0, 255) << 16) | ((uint32_t)std::clamp((int)e.a[2].n, 0, 255) << 8) | (uint32_t)std::clamp((int)e.a[3].n, 0, 255);
        if (const Json* a = ge->get("colour_list"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 4) {
                GroundEdits::Colour c; c.r = (uint8_t)std::clamp((int)e.a[0].n, 0, 255); c.g = (uint8_t)std::clamp((int)e.a[1].n, 0, 255);
                c.b = (uint8_t)std::clamp((int)e.a[2].n, 0, 255); c.a = (uint8_t)std::clamp((int)e.a[3].n, 0, 255); c.soft = e.a.size() > 4 && e.a[4].n != 0;
                n.ground_edits.colours.push_back(c);
            }
        if (const Json* a = ge->get("colour"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 3 && (int)e.a[2].n >= 0 && (int)e.a[2].n < (int)n.ground_edits.colours.size())
                n.ground_edits.colour[{(int)e.a[0].n, (int)e.a[1].n}] = (int)e.a[2].n;
        if (n.ground_soft && !ge->get("paint_soft")) {   // (an older track with soft edges everywhere: its paint so far becomes soft
            n.ground_edits.tex_soft.assign(n.ground_edits.tex.size(), 1);   //  paint - the same look - and new paint follows the
            n.ground_soft = false;                                          //  brush's box; user 2026-12-10, "Soft edges ... when
        }                                                                   //  disabled, isn't painting texture with hard edges")
        if (const Json* a = ge->get("paint"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 3 && (int)e.a[2].n >= 0 && (int)e.a[2].n < (int)n.ground_edits.tex.size())
                    n.ground_edits.paint[{(int)e.a[0].n, (int)e.a[1].n}] = (int)e.a[2].n;
        if (const Json* a = ge->get("cells"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 2) n.ground_edits.cells.insert({(int)e.a[0].n, (int)e.a[1].n});
        if (const Json* a = ge->get("back"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 2 && n.ground_edits.cells.count({(int)e.a[0].n, (int)e.a[1].n})) n.ground_edits.back.insert({(int)e.a[0].n, (int)e.a[1].n});
        if (const Json* a = ge->get("corners"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 3) n.ground_edits.corner[{(int)e.a[0].n, (int)e.a[1].n}] = e.a[2].n != 0 ? 1 : 0;
        if (const Json* a = ge->get("join"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 2 && n.ground_edits.cells.count({(int)e.a[0].n, (int)e.a[1].n})) n.ground_edits.join.insert({(int)e.a[0].n, (int)e.a[1].n});
        if (const Json* a = ge->get("free"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 2 && n.ground_edits.cells.count({(int)e.a[0].n, (int)e.a[1].n})) n.ground_edits.free.insert({(int)e.a[0].n, (int)e.a[1].n});
        if (const Json* a = ge->get("edges"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 7) {
                EdgeSet es; es.style = std::clamp((int)e.a[3].n, 0, 2); es.h = (float)e.a[4].n; es.wall = (float)e.a[5].n; es.depth = (float)e.a[6].n;
                n.ground_edits.edges[{(int)e.a[0].n, (int)e.a[1].n, std::clamp((int)e.a[2].n, 0, 3)}] = es;
            }
        if (const Json* a = ge->get("unshape"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) if (e.kind == Json::Arr && e.a.size() >= 2) n.ground_edits.unshape.insert({(int)e.a[0].n, (int)e.a[1].n});
        if (const Json* a = ge->get("coarse"); a && a->kind == Json::Arr)
            for (const Json& e : a->a)
                if (e.kind == Json::Arr && e.a.size() >= 3 && ((int)e.a[2].n == 2 || (int)e.a[2].n == 4)) n.ground_edits.coarse[{(int)e.a[0].n, (int)e.a[1].n}] = (int)e.a[2].n;
        if (const Json* a = ge->get("surface"); a && a->kind == Json::Arr)
            for (const Json& e : a->a) {
                if (e.kind != Json::Arr || e.a.size() < 3) continue;
                const int m = (int)e.a[2].n;
                if (m >= 0 && m < 64) n.ground_edits.surf[{(int)e.a[0].n, (int)e.a[1].n}] = m;
                else if (m == -1 && e.a.size() >= 5) n.ground_edits.surf[{(int)e.a[0].n, (int)e.a[1].n}] = surf_custom((int)std::lround(e.a[3].n), (int)std::lround(e.a[4].n));
            }
    }
    t = n;
    return true;
}
// the level name the exporter gives the track (tools/trackbuild.py level_name_of)
static inline std::string level_name(const Track& t) {
    std::string raw = !t.id.empty() ? t.id : t.name, id;
    for (char c : raw) if (isalnum((unsigned char)c)) id += c;
    if (id.size() > 22) id.resize(22);
    return "R_" + (id.empty() ? std::string("Track") : id);
}

// ---- centre lines (testtrack.catmull + resample; trackroads.catmull_open + resample_open) ----
static inline std::vector<V3> catmull(const std::vector<V3>& P, bool closed, int n = 24) {
    std::vector<V3> out;
    const int m = (int)P.size();
    if (m < 2) return P;
    auto at = [&](int i) { if (closed) return P[((i % m) + m) % m]; return P[i < 0 ? 0 : i >= m ? m - 1 : i]; };
    const int segs = closed ? m : m - 1;
    for (int i = 0; i < segs; i++) {
        V3 p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        for (int k = 0; k < n; k++) {
            float t = (float)k / n, t2 = t * t, t3 = t2 * t;
            auto f = [&](float a, float b, float c, float d) {
                return 0.5f * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (-a + 3 * b - 3 * c + d) * t3); };
            out.push_back(V3{f(p0.x, p1.x, p2.x, p3.x), f(p0.y, p1.y, p2.y, p3.y), f(p0.z, p1.z, p2.z, p3.z)});
        }
    }
    if (!closed) out.push_back(P.back());
    return out;
}
static inline V3 lerp3(const V3& a, const V3& b, float f) { return V3{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f}; }
// closed: Chaikin twice, then every `step` units of xz arc length (the exporter's samples)
static inline std::vector<V3> resample_closed(std::vector<V3> poly, float step, float* total_out = nullptr) {
    for (int r = 0; r < 2; r++) {
        std::vector<V3> sm;
        for (size_t i = 0; i < poly.size(); i++) {
            const V3 &a = poly[i], &b = poly[(i + 1) % poly.size()];
            sm.push_back(lerp3(a, b, 0.25f)); sm.push_back(lerp3(a, b, 0.75f));
        }
        poly.swap(sm);
    }
    std::vector<float> seg(poly.size());
    float total = 0;
    for (size_t i = 0; i < poly.size(); i++) { seg[i] = dist_xz(poly[i], poly[(i + 1) % poly.size()]); total += seg[i]; }
    if (total_out) *total_out = total;
    int n = std::max(8, (int)(total / step));
    std::vector<V3> out;
    size_t i = 0; float acc = 0;
    for (int k = 0; k < n; k++) {
        float t = total * k / n;
        while (i + 1 < poly.size() && acc + seg[i] < t) { acc += seg[i]; i++; }
        float f = seg[i] > 0 ? (t - acc) / seg[i] : 0;
        out.push_back(lerp3(poly[i], poly[(i + 1) % poly.size()], f));
    }
    return out;
}
// open: Chaikin twice with the ends kept, then every `step` units, both ends included
static inline std::vector<V3> resample_open(std::vector<V3> poly, float step) {
    for (int r = 0; r < 2; r++) {
        std::vector<V3> sm{poly[0]};
        for (size_t i = 0; i + 1 < poly.size(); i++) { sm.push_back(lerp3(poly[i], poly[i + 1], 0.25f)); sm.push_back(lerp3(poly[i], poly[i + 1], 0.75f)); }
        sm.push_back(poly.back());
        poly.swap(sm);
    }
    std::vector<float> seg(poly.size() - 1);
    float total = 0;
    for (size_t i = 0; i + 1 < poly.size(); i++) { seg[i] = dist_xz(poly[i], poly[i + 1]); total += seg[i]; }
    int n = std::max(2, (int)std::lround(total / step));
    std::vector<V3> out;
    size_t i = 0; float acc = 0;
    for (int k = 0; k <= n; k++) {
        float t = total * k / n;
        while (i + 1 < seg.size() && acc + seg[i] < t) { acc += seg[i]; i++; }
        float f = seg[i] > 0 ? std::min(1.0f, (t - acc) / seg[i]) : 0;
        out.push_back(lerp3(poly[i], poly[i + 1], f));
    }
    return out;
}
// a road's curve through its points (trackroads.road_curve): the usual Catmull-Rom, or where a point has its own
// direction ("tan") or time ("dur"), Hermite pieces with each point's speed (its own, else (next - previous) / (the
// times either side)) - the same curve when none has them
static inline bool road_hermite(const std::vector<Pt>& P) { for (const Pt& p : P) if (p.tan_on || p.dur != 1.0f) return true; return false; }
static inline float road_dur(const std::vector<Pt>& P, bool closed, int i) {
    const int m = (int)P.size();
    i = closed ? ((i % m) + m) % m : std::clamp(i, 0, std::max(0, m - 2));
    return std::max(0.01f, P[i].dur);
}
static inline V3 road_vel(const std::vector<Pt>& P, bool closed, int k, bool own = true) {
    const int m = (int)P.size();
    if (own && P[k].tan_on) return P[k].tan;
    V3 a, b; float h;
    if (closed) { a = P[((k - 1) % m + m) % m]; b = P[(k + 1) % m]; h = road_dur(P, true, k - 1) + road_dur(P, true, k); }
    else { a = P[std::max(0, k - 1)]; b = P[std::min(m - 1, k + 1)];
           h = k == 0 ? 2 * road_dur(P, false, 0) : k == m - 1 ? 2 * road_dur(P, false, m - 2) : road_dur(P, false, k - 1) + road_dur(P, false, k); }
    return V3{(b.x - a.x) / h, (b.y - a.y) / h, (b.z - a.z) / h};
}
// piece i (point i to the next) at t in 0..1; *d: its change per t
static inline V3 road_seg(const std::vector<Pt>& P, bool closed, int i, float t, V3* d = nullptr) {
    const int m = (int)P.size(), j = (i + 1) % m;
    const float h = road_dur(P, closed, i), t2 = t * t, t3 = t2 * t;
    const V3 v0 = road_vel(P, closed, i), v1 = road_vel(P, closed, j);
    const float a = 2 * t3 - 3 * t2 + 1, b = (t3 - 2 * t2 + t) * h, c = -2 * t3 + 3 * t2, e = (t3 - t2) * h;
    if (d) { const float da = 6 * t2 - 6 * t, db = (3 * t2 - 4 * t + 1) * h, dc = -6 * t2 + 6 * t, de = (3 * t2 - 2 * t) * h;
             *d = V3{da * P[i].x + db * v0.x + dc * P[j].x + de * v1.x, da * P[i].y + db * v0.y + dc * P[j].y + de * v1.y, da * P[i].z + db * v0.z + dc * P[j].z + de * v1.z}; }
    return V3{a * P[i].x + b * v0.x + c * P[j].x + e * v1.x, a * P[i].y + b * v0.y + c * P[j].y + e * v1.y, a * P[i].z + b * v0.z + c * P[j].z + e * v1.z};
}
static inline std::vector<V3> road_curve(const std::vector<Pt>& P, bool closed, int n = 24) {
    if (P.size() < 2 || !road_hermite(P)) return catmull(std::vector<V3>(P.begin(), P.end()), closed, n);
    std::vector<V3> out;
    const int m = (int)P.size(), segs = closed ? m : m - 1;
    for (int i = 0; i < segs; i++) for (int k = 0; k < n; k++) out.push_back(road_seg(P, closed, i, (float)k / n));
    if (!closed) out.push_back(P.back());
    return out;
}
static inline std::vector<V3> centre_line(const Road& r, float* len = nullptr) {
    if (len) *len = 0;
    std::vector<V3> P(r.pts.begin(), r.pts.end());
    if (P.size() < 2) return P;
    if (r.closed && P.size() >= 3) return resample_closed(road_curve(r.pts, true), 6.0f, len);
    std::vector<V3> c = resample_open(road_curve(r.pts, false), 6.0f);
    if (len) for (size_t i = 1; i < c.size(); i++) *len += dist_xz(c[i - 1], c[i]);
    return c;
}

// ---- how the roads are built (trackroads.py; keep in sync) ----
static const float WALL_GAP = 1.5f;      // two back-to-back walls of a shared divide stay this far apart
static const float BRIDGE_CLEAR = 8.0f;  // parts this far apart in height pass over / under each other (a kart's
                                         // collision reaches ~6 above its road, as the walls do)
static const float LOW_BRIDGE = 12.0f;   // closer than this over another part: a warning (jumping karts may bump)
static const float MIN_HALF = 1.0f;      // the road's inside half narrows down to this at most
static const float BEND_TAPER = 0.4f;    // ... changing by at most this much per unit along the road (trackroads)
static const float CUT_SLOPE = 1.2f;     // the ground dips under a raised part, rising at most this steeply
static const float EASE = 0.12f;         // a road joining another at a different height eases at most this steeply
static const float VERGE_RISE = 1.0f, WALL_H = 5.0f, DECK = 3.0f;
static const float MIN_WIDTH = 2.0f, MAX_WIDTH = 40.0f;
static const float ROOM_MIN = 20.0f, ROOM_MAX = 250.0f;
static const float HAZ_MIN = 3.0f, HAZ_MAX = 30.0f, STEER_GAP = 6.0f, PIT_SHAFT = 20.0f;
static const float NGRID = 40.0f;
static const float TUNNEL_H = 12.0f, TUNNEL_CLEAR = 15.0f;   // trackroads: a tunnel's roof over the road; a road over it
static const float BANK_MAX = 30.0f, BANK_FADE = 30.0f; static const int BANK_TURN = 3;   // banked turns (trackroads BANK_*)
static const float GRID_BACK = 100.0f, GRID_AHEAD = 10.0f;     // the start grid's stretch (trackroads)
static const float KICK = 2.0f; static const int KICK_LEN = 4;   // a ramp jump's lip (trackroads KICK, KICK_LEN)
static const float LAUNCH_BACK = 10.0f, LAUNCH_RISE = 0.25f, GRAVITY = 24.525f;
static const float RAMP_SAFE = 45.0f, PAD_SPEED = 69.4f, PAD_BACK = 40.0f;   // trackroads: a ramp jump needing more than
                                         // RAMP_SAFE gets a blue speed pad (250 km/h) PAD_BACK before the edge
static const float KART_G = 38.0f;       // a kart falls at about this in the air (measured; the constant says 24.5)
static const float LAND_PAST = 12.0f;    // a launch aims this far past the landing's edge
// zones (trackroads.Zone)
static const float ZONE_MIN = 2.0f, ZONE_MAX = 600.0f;           // half width / half length
static const float LAVA_ABOVE = 1.5f, LAVA_BELOW = 10.0f;        // lava's respawn box round its surface
static const float DEEP_BELOW = 5.0f, DEEP_SPAN = 12.0f;         // deep water: respawn this far under the surface
static const float FILL_SPAN = 30.0f;                            // a deep water level's respawn box: this tall (trackroads)
static const float KART_UP = 3.0f, ZONE_MARGIN = 5.0f;           // a kart's height over its road; the line's extra room
struct ZoneG { float cx, cz, ux, uz, vx, vz, w, d; bool round; const std::vector<std::array<float, 2>>* poly = nullptr; }; // a zone's frame: across (u), along (v); poly: a custom one's corners
static inline ZoneG zone_frame(const Zone& z) {
    const float a = z.yaw * 0.01745329f;
    ZoneG g{z.x, z.z, cosf(a), -sinf(a), sinf(a), cosf(a), std::clamp(z.w, ZONE_MIN, ZONE_MAX), std::clamp(z.d, ZONE_MIN, ZONE_MAX), z.round && !zone_custom(z)};
    if (zone_custom(z)) g.poly = &z.outline;
    return g;
}
// its corners (u, v) counter-clockwise: a custom one's, a box's 4, an ellipse's n (trackroads.Zone.outline)
static inline std::vector<std::array<float, 2>> zone_local_outline(const Zone& z, int n = 48) {
    std::vector<std::array<float, 2>> out;
    const float w = std::clamp(z.w, ZONE_MIN, ZONE_MAX), d = std::clamp(z.d, ZONE_MIN, ZONE_MAX);
    if (zone_custom(z)) {
        out = z.outline;
        float ar = 0; for (size_t i = 0; i < out.size(); i++) { auto& p = out[i]; auto& q = out[(i + 1) % out.size()]; ar += p[0] * q[1] - q[0] * p[1]; }
        if (ar < 0) std::reverse(out.begin(), out.end());
    } else if (z.round) for (int q = 0; q < n; q++) out.push_back({w * cosf(6.2831853f * q / n), d * sinf(6.2831853f * q / n)});
    else out = {{-w, -d}, {w, -d}, {w, d}, {-w, d}};
    return out;
}
static inline void zone_fit(Zone& z) {                 // a custom one's w / d: its corners' reach across / along
    if (!zone_custom(z)) return;
    float w = 0, d = 0; for (auto& p : z.outline) { w = std::max(w, std::fabs(p[0])); d = std::max(d, std::fabs(p[1])); }
    z.w = std::clamp(w, ZONE_MIN, ZONE_MAX); z.d = std::clamp(d, ZONE_MIN, ZONE_MAX);
}
static inline bool zone_inside(const ZoneG& g, float x, float z, float m = 0) {
    const float dx = x - g.cx, dz = z - g.cz, u = dx * g.ux + dz * g.uz, v = dx * g.vx + dz * g.vz;
    if (g.poly) {                                      // (trackroads.Zone.inside: m > 0 within m of it, m < 0 that far in)
        const bool in = poly_inside(*g.poly, u, v);
        if (m > 0) return in || poly_dist(*g.poly, u, v) < m;
        if (m < 0) return in && poly_dist(*g.poly, u, v) > -m;
        return in;
    }
    if (g.round) { const float a = u / (g.w + m), b = v / (g.d + m); return a * a + b * b <= 1.0f; }
    return std::fabs(u) <= g.w + m && std::fabs(v) <= g.d + m;
}
// how far (x, z) lies inside its edge (0 on it or outside; an ellipse: along its smaller half size; trackroads Zone.edge_in)
static inline float zone_edge_in(const ZoneG& g, float x, float z) {
    const float dx = x - g.cx, dz = z - g.cz, u = dx * g.ux + dz * g.uz, v = dx * g.vx + dz * g.vz;
    if (g.poly) return poly_inside(*g.poly, u, v) ? poly_dist(*g.poly, u, v) : 0.0f;
    if (g.round) return std::max(0.0f, (1.0f - std::hypot(u / g.w, v / g.d)) * std::min(g.w, g.d));
    return std::max(0.0f, std::min(g.w - std::fabs(u), g.d - std::fabs(v)));
}
static inline V3 zone_world(const ZoneG& g, float u, float v, float y) { return V3{g.cx + u * g.ux + v * g.vx, y, g.cz + u * g.uz + v * g.vz}; }
static inline bool zone_lethal(const Zone& z) { return z.kind == 0 || z.kind == 1 || (z.kind == 2 && z.deep); }
// its respawn box (bottom, top), false for shallow water
static inline bool zone_span(const Zone& z, float* lo, float* hi) {
    if (z.kind == 0) { *lo = z.y - std::max(0.5f, z.depth); *hi = z.y; return true; }
    if (z.kind == 1) { *lo = z.y - LAVA_BELOW; *hi = z.y + LAVA_ABOVE; return true; }
    if (z.kind == 2 && z.fill) { if (!z.deep) return false; *lo = z.y - std::max(0.5f, z.depth) - FILL_SPAN; *hi = z.y - std::max(0.5f, z.depth); return true; }
    if (z.kind == 2 && z.deep) { *lo = z.y - DEEP_BELOW - DEEP_SPAN; *hi = z.y - DEEP_BELOW; return true; }
    return false;
}
static inline bool zone_touches(const Zone& z, float h) { float lo, hi; return zone_span(z, &lo, &hi) && h < hi && h + KART_UP > lo; }

static inline float bend_radius(const V3& a, const V3& b, const V3& d) {   // circle through three samples (xz)
    float ab = dist_xz(a, b), bd = dist_xz(b, d), ad = dist_xz(a, d);
    float cr = (b.x - a.x) * (d.z - a.z) - (b.z - a.z) * (d.x - a.x);
    return std::fabs(cr) > 1e-4f ? ab * bd * ad / (2 * std::fabs(cr)) : 1e9f;
}
static inline float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
// point strictly inside the convex xz quad (either winding), at least eps from its edges
static inline bool in_quad(const float q[4][2], float x, float z, float eps) {
    int s = 0;
    for (int k = 0; k < 4; k++) {
        const float *a = q[k], *b = q[(k + 1) % 4];
        float ex = b[0] - a[0], ez = b[1] - a[1], ln = std::hypot(ex, ez);
        if (ln < 1e-9f) continue;
        float c = (ex * (z - a[1]) - ez * (x - a[0])) / ln;
        if (std::fabs(c) < eps) return false;
        int sg = c > 0 ? 1 : -1;
        if (!s) s = sg; else if (sg != s) return false;
    }
    return s != 0;
}

struct RoadN {                           // one road as built (trackroads.Road)
    int order = 0, index = 0; bool closed = false, race = false;
    bool hidden = false;                 // the race route of a track without a loop: no road, the racing line only (auto_route; index -1)
    float road = 18, verge = 30, length = 0;
    float win = 0;                       // the walls this far in from the edge's outer side (Road.wall_in)
    bool flat_verge = false;             // edges under 2 wide: flat (trackroads flat_verge)
    std::vector<V3> c, L; std::vector<float> arc;
    int n = 0, segs = 0;
    std::vector<std::array<float, 2>> rd, vg, rise; std::vector<char> raised;
    std::vector<std::vector<std::pair<float, float>>> walls[2];
    std::vector<int> caps;
    std::vector<std::array<V3, 2>> edge, outer;
    std::vector<char> gap, in_gap;       // per segment: a jump, no road; per sample: inside a jump
    std::vector<char> tunnel;            // per segment: under a roof
    std::vector<char> open;              // per segment: open edges (no walls, flat verge; trackroads Road.open)
    std::vector<char> wstyle;            // per segment: the walls' look (WALL_STYLES; trackroads Road.wstyle)
    std::vector<float> tb;               // per sample: tan of the tilt, + the left side up (banked turns; empty: none)
    bool sec_open(int i) const { if (open.empty()) return false; return (i < segs && open[i]) || ((closed || i > 0) && open[((i - 1) % segs + segs) % segs]); }
    struct Jump { int i0, i1, kind; };   // takeoff sample, landing sample, 1 ramp / 2 launch
    std::vector<Jump> jumps;
    int nxt(int i) const { return closed ? (i + 1) % n : std::min(n - 1, i + 1); }
    int prv(int i) const { return closed ? (i - 1 + n) % n : std::max(0, i - 1); }
    int seg_end(int i) const { return (i + 1) % n; }
    float along(int i, int j) const { float a = std::fabs(arc[j] - arc[i]); return closed ? std::min(a, length - a) : a; }
    bool other_part(int i, int j, float d = -1) const {
        float al = along(i, j);
        return al >= 2.5f * (2 * verge + 8) || (d >= 0 && al >= 2 * d + verge);
    }
    // a race route that follows the ground ("route_on_ground"): its centre line's heights, and its edges with them
    void set_heights(const std::vector<float>& hs) {
        for (int i = 0; i < n && i < (int)hs.size(); i++) c[i].y = hs[i];
        for (int i = 0; i < n; i++)
            for (int sd = 0; sd < 2; sd++) {
                if (i < (int)edge.size()) edge[i][sd] = at(i, sd, rd[i][sd]);
                if (i < (int)outer.size()) outer[i][sd] = at(i, sd, vg[i][sd]);
            }
    }
    V3 at(int i, int side, float o, float dy = 0) const {
        float sg = side ? -1.0f : 1.0f;
        if (!tb.empty()) dy += o * sg * tb[i];
        return V3{c[i].x + L[i].x * o * sg, c[i].y + dy, c[i].z + L[i].z * o * sg};
    }
    float bank_dy(int i, int j, float s, float x, float z) const {   // the banked surface over the centre line at (x, z)
        if (tb.empty()) return 0;
        const float px = c[i].x + (c[j].x - c[i].x) * s, pz = c[i].z + (c[j].z - c[i].z) * s;
        return ((x - px) * L[i].x + (z - pz) * L[i].z) * (tb[i] + (tb[j] - tb[i]) * s);
    }
};
struct Hit { int r, seg; bool road; float h; };          // r < 0: room -1 - r
struct RoomN {                           // a room as built (trackroads.Room)
    float x, y, z, radius; int sides, order;
    std::vector<std::pair<float, float>> poly;
    std::vector<std::vector<std::pair<float, float>>> walls;
    bool inside(float px, float pz, float eps) const {
        for (int k = 0; k < sides; k++) {
            auto &a = poly[k], &b = poly[(k + 1) % sides];
            float ex = b.first - a.first, ez = b.second - a.second, l = std::hypot(ex, ez);
            if ((ex * (pz - a.second) - ez * (px - a.first)) / (l > 0 ? l : 1) < eps) return false;
        }
        return true;
    }
};
struct Branch { int r; bool rev; int s_road, s_k, e_road, e_k; };
struct Net {
    std::vector<RoadN> R;                // race route first
    std::vector<RoomN> rooms;
    int order_of(int r) const { return r < 0 ? rooms[-1 - r].order : R[r].order; }
    float vmax_all = 30;
    float start_at = -1;                 // a finish line placed by hand: the start's lap fraction (trackbuild.finish_fraction)
    std::unordered_map<long long, std::vector<std::pair<int, int>>> grid, sgrid;
    struct Eased { int r, i; float moved; };
    std::vector<Eased> eased;
    static long long key(float x, float z) { return ((long long)(int)std::floor(x / NGRID) << 32) ^ (unsigned)(int)std::floor(z / NGRID); }
    static long long keyi(int gx, int gz) { return ((long long)gx << 32) ^ (unsigned)gz; }
    template <class F> void around(float x, float z, float reach, F f) const {
        int r = (int)(reach / NGRID) + 1, cx = (int)std::floor(x / NGRID), cz = (int)std::floor(z / NGRID);
        for (int gx = cx - r; gx <= cx + r; gx++)
            for (int gz = cz - r; gz <= cz + r; gz++) {
                auto it = grid.find(keyi(gx, gz));
                if (it != grid.end()) for (auto& p : it->second) f(p.first, p.second);
            }
    }
    bool other(int a, int i, int b, int j, float d = -1) const { return a != b || R[a].other_part(i, j, d); }
    bool prio_less(int b, int j, int a, int i) const { return order_of(b) < order_of(a) || (b == a && j < i); }

    void seg_grid() {
        sgrid.clear();
        for (int ri = 0; ri < (int)R.size(); ri++) {
            RoadN& r = R[ri];
            r.edge.assign(r.n, {}); r.outer.assign(r.n, {});
            for (int i = 0; i < r.n; i++) for (int s = 0; s < 2; s++) { r.edge[i][s] = r.at(i, s, r.rd[i][s]); r.outer[i][s] = r.at(i, s, r.vg[i][s]); }
            if (r.hidden) continue;                      // (a race route that is no road: nothing to drive on)
            for (int i = 0; i < r.segs; i++) {
                if (r.gap[i]) continue;                  // (a jump: no road there)
                int j = r.seg_end(i);
                const V3 ps[4] = {r.outer[i][0], r.outer[i][1], r.outer[j][0], r.outer[j][1]};
                float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
                for (auto& p : ps) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); z0 = std::min(z0, p.z); z1 = std::max(z1, p.z); }
                for (int gx = (int)std::floor(x0 / NGRID); gx <= (int)std::floor(x1 / NGRID); gx++)
                    for (int gz = (int)std::floor(z0 / NGRID); gz <= (int)std::floor(z1 / NGRID); gz++) sgrid[keyi(gx, gz)].push_back({ri, i});
            }
        }
    }
    void surface(float x, float z, float eps, std::vector<Hit>& out) const {
        out.clear();
        for (int k = 0; k < (int)rooms.size(); k++) if (rooms[k].inside(x, z, eps)) out.push_back({-1 - k, 0, true, rooms[k].y});
        auto it = sgrid.find(key(x, z));
        if (it == sgrid.end()) return;
        for (auto& [ri, i] : it->second) {
            const RoadN& r = R[ri];
            int j = r.seg_end(i);
            const V3 &ci = r.c[i], &cj = r.c[j];
            float sx = cj.x - ci.x, sz = cj.z - ci.z, ln2 = sx * sx + sz * sz; if (ln2 <= 0) ln2 = 1;
            float s = std::clamp(((x - ci.x) * sx + (z - ci.z) * sz) / ln2, 0.0f, 1.0f);
            float h = ci.y + (cj.y - ci.y) * s;
            if (std::hypot(x - (ci.x + sx * s), z - (ci.z + sz * s)) < 0.5f && std::min(r.rd[i][0], r.rd[i][1]) > 0.5f) {
                out.push_back({ri, i, true, h}); continue;   // on the centre line (the two halves' shared edge)
            }
            for (int side = 0; side < 2; side++) {
                const V3 &Ei = r.edge[i][side], &Ej = r.edge[j][side], &Vi = r.outer[i][side], &Vj = r.outer[j][side];
                float qr[4][2] = {{ci.x, ci.z}, {cj.x, cj.z}, {Ej.x, Ej.z}, {Ei.x, Ei.z}};
                if (in_quad(qr, x, z, eps)) { out.push_back({ri, i, true, h + r.bank_dy(i, j, s, x, z)}); break; }
                float qv[4][2] = {{Ei.x, Ei.z}, {Ej.x, Ej.z}, {Vj.x, Vj.z}, {Vi.x, Vi.z}};
                if (in_quad(qv, x, z, eps)) {
                    float le = std::hypot(Ej.x - Ei.x, Ej.z - Ei.z), lv = std::hypot(Vj.x - Vi.x, Vj.z - Vi.z);
                    float de = std::fabs((Ej.x - Ei.x) * (z - Ei.z) - (Ej.z - Ei.z) * (x - Ei.x)) / (le > 0 ? le : 1);
                    float dv = std::fabs((Vj.x - Vi.x) * (z - Vi.z) - (Vj.z - Vi.z) * (x - Vi.x)) / (lv > 0 ? lv : 1);
                    float f = de + dv > 1e-9f ? de / (de + dv) : 0;
                    float rise = (r.rise[i][side] + (r.rise[j][side] - r.rise[i][side]) * s) * VERGE_RISE;
                    out.push_back({ri, i, false, h + rise * f + r.bank_dy(i, j, s, x, z)}); break;
                }
            }
        }
    }
    // footprints at (x, z) of other parts than road a's cross-section i, within BRIDGE_CLEAR of height y
    void others_at(int a, int i, float x, float z, float y, float eps, std::vector<Hit>& out) const {
        std::vector<Hit> all; surface(x, z, eps, all);
        out.clear();
        for (auto& h : all) {
            if (std::fabs(h.h - y) >= BRIDGE_CLEAR) continue;
            if (h.r == a && !R[a].other_part(i, h.seg, dist_xz(R[a].c[i], R[a].c[h.seg]))) continue;
            out.push_back(h);
        }
    }
    // a vertex of road a's cross-section i: inside an earlier part's footprint it takes that surface's height (the
    // level model also drops surfaces under another a little)
    V3 snap(int a, int i, V3 p, bool verge, bool visual) const {
        std::vector<Hit> hits; others_at(a, i, p.x, p.z, R[a].c[i].y, 0.01f, hits);
        const Hit* first = nullptr;
        for (auto& h : hits)
            if (prio_less(h.r, h.seg, a, i) && (!first || order_of(h.r) < order_of(first->r) || (h.r == first->r && h.seg < first->seg))) first = &h;
        if (first) p.y = first->h;
        if (visual && !hits.empty()) {
            bool on_road = false; for (auto& h : hits) on_road |= h.road;
            if (verge && on_road) p.y -= 0.06f;
            else if (first && (first->road || verge)) p.y -= 0.03f;
        }
        return p;
    }
    std::vector<Branch> branches() const;
    std::vector<std::pair<float, float>> bypassed() const;
};

// the inside narrowing changes by at most BEND_TAPER per unit along the road, both ways (a loop: twice round): an even
// edge and wall (trackroads.Network._taper)
static inline void road_taper(RoadN& a, int side) {
    const int n = a.n;
    std::vector<float> d(n);
    for (int i = 0; i < n; i++) d[i] = dist_xz(a.c[i], a.c[(i + 1) % n]) * BEND_TAPER;
    for (int w = 0; w < 2; w++) {
        auto& v = w == 0 ? a.rd : a.vg;
        for (int r = 0; r < (a.closed ? 2 : 1); r++) {
            for (int i = a.closed ? 0 : 1; i < n; i++) { int p = (i - 1 + n) % n; v[i][side] = std::min(v[i][side], v[p][side] + d[p]); }
            for (int i = a.closed ? n - 1 : n - 2; i >= 0; i--) v[i][side] = std::min(v[i][side], v[(i + 1) % n][side] + d[i]);
        }
        if (w == 0) for (int i = 0; i < n; i++) a.vg[i][side] = std::max(a.vg[i][side], a.rd[i][side] + 1.0f);
    }
}
static inline void road_bends(RoadN& a) {
    const int n = a.n;
    for (int i = 0; i < n; i++) {
        if (!a.closed && (i < 4 || i > n - 5)) continue;
        const V3 &p = a.c[(i - 4 + n) % n], &q = a.c[i], &s = a.c[(i + 4) % n];
        float r = bend_radius(p, q, s);
        if (r < a.verge + 3) {
            float mx = (p.x + s.x) / 2 - q.x, mz = (p.z + s.z) / 2 - q.z;
            int side = mx * a.L[i].x + mz * a.L[i].z >= 0 ? 0 : 1;
            if (r < a.road + 3) a.rd[i][side] = std::min(a.rd[i][side], std::max(MIN_HALF, r - 3.0f));
            a.vg[i][side] = std::min(a.vg[i][side], std::max(a.rd[i][side] + 1.0f, r - 3.0f));
        }
    }
    // exact: every half-road and verge quad convex in xz and the right way round (left +, right -), every road edge
    // and wall piece within 50 degrees of the road's direction; a failing piece pulls both its ends in
    const float ok_dir = std::cos(50.0f * 3.14159265f / 180.0f);
    for (int side = 0; side < 2; side++) {
        const float sg = side ? -1.0f : 1.0f;
        road_taper(a, side);
        auto pt = [&](int k, float o) { return std::pair<float, float>(a.c[k].x + a.L[k].x * o * sg, a.c[k].z + a.L[k].z * o * sg); };
        auto good = [&](int i, int j, float ii, float ij, float oi, float oj) {
            std::pair<float, float> q[4] = {pt(i, ii), pt(j, ij), pt(j, oj), pt(i, oi)};
            for (int k = 0; k < 4; k++) {
                auto &A = q[k], &B = q[(k + 1) % 4], &C = q[(k + 2) % 4];
                float s = ((B.first - A.first) * (C.second - B.second) - (B.second - A.second) * (C.first - B.first)) * sg;
                if (!(s > 1e-6f)) return false;
            }
            float sx = q[2].first - q[3].first, sz = q[2].second - q[3].second, tx = a.c[j].x - a.c[i].x, tz = a.c[j].z - a.c[i].z;
            return sx * tx + sz * tz >= ok_dir * std::hypot(sx, sz) * std::hypot(tx, tz);
        };
        // (the failing pieces found first, then pulled in: pulling in as it went ran the narrowing on down the road from a
        // hairpin - trackroads._bends, 2026-12-05)
        std::vector<char> pull((size_t)a.n);
        for (int it = 0; it < 400; it++) {
            bool changed = false;
            std::fill(pull.begin(), pull.end(), 0);
            for (int i = 0; i < a.segs; i++) {
                int j = a.seg_end(i);
                if (!good(i, j, 0, 0, a.rd[i][side], a.rd[j][side])) pull[i] = pull[j] = 1;
            }
            for (int k = 0; k < a.n; k++)
                if (pull[k] && a.rd[k][side] > MIN_HALF + 1e-4f) { a.rd[k][side] = MIN_HALF + (a.rd[k][side] - MIN_HALF) * 0.75f; changed = true; }
            for (int k = 0; k < a.n; k++) a.vg[k][side] = std::max(a.vg[k][side], a.rd[k][side] + 1.0f);
            std::fill(pull.begin(), pull.end(), 0);
            for (int i = 0; i < a.segs; i++) {
                int j = a.seg_end(i);
                if (!good(i, j, a.rd[i][side], a.rd[j][side], a.vg[i][side], a.vg[j][side])) pull[i] = pull[j] = 1;
            }
            for (int k = 0; k < a.n; k++) {
                if (!pull[k]) continue;
                float fl = a.rd[k][side] + 1.0f;
                if (a.vg[k][side] > fl + 1e-4f) { a.vg[k][side] = fl + (a.vg[k][side] - fl) * 0.75f; changed = true; }
            }
            if (!changed) break;
            road_taper(a, side);
        }
    }
}

// a loop of two points (trackroads.oval_points: keep the two in sync): an oval through them, each point's settings
// carried on to the side point after it
static inline std::vector<Pt> oval_points(const std::vector<Pt>& p, float width) {
    const Pt a = p[0], b = p[1];
    float d = std::hypot(b.x - a.x, b.z - a.z); if (d < 1e-6f) d = 1;
    const float nx = -(b.z - a.z) / d, nz = (b.x - a.x) / d, o = std::max(d / 4.0f, 2.0f * width + 10.0f);
    Pt s1 = a, s2 = b; s1.jump = s2.jump = 0;
    s1.x = (a.x + b.x) / 2 + nx * o; s1.z = (a.z + b.z) / 2 + nz * o; s1.y = (a.y + b.y) / 2;
    s2.x = (a.x + b.x) / 2 - nx * o; s2.z = (a.z + b.z) / 2 - nz * o; s2.y = s1.y;
    return {a, s1, b, s2};
}
// a track without a road joined into a loop (trackbuild.auto_route: keep the two in sync): the race route is no road
// ("ghost": no surface, verges or walls; the ground runs on over it and is driven on), only the line the start grid,
// the checkpoints and the AI's racing line follow: through the finish line and the checkpoints in their order;
// finish and one checkpoint: out one side and back the other; the finish alone: a circle (radius 150) leaving it the
// way it faces; nothing: a circle round the middle of the roads' points and the objects. A racing line drawn by hand
// (hand_line) takes the place of all of those: through its points, the finish line and checkpoints where they stand
static inline Road auto_route(const Track& t) {
    Road r; r.closed = r.race = r.open = r.ghost = true; r.width = 24;
    std::vector<const Obj*> marks;
    for (const Obj& o : t.objects) if (o.type == "finish") { marks.push_back(&o); break; }
    for (const Obj& o : t.objects) if (o.type == "checkpoint") marks.push_back(&o);
    std::vector<V3> P;
    for (const Obj* o : marks) P.push_back(V3{o->x, o->y, o->z});   // (they sit on the road / ground: the editor keeps them there)
    if (hand_line(t)) P = t.racing_line;
    else if (P.size() == 2) {
        const V3 a = P[0], b = P[1];
        float d = std::hypot(b.x - a.x, b.z - a.z); if (d < 1e-6f) d = 1;
        const float nx = -(b.z - a.z) / d, nz = (b.x - a.x) / d, o = std::max(40.0f, d / 3);
        const float mx = (a.x + b.x) / 2, mz = (a.z + b.z) / 2, my = (a.y + b.y) / 2;
        P = {a, V3{mx + nx * o, my, mz + nz * o}, b, V3{mx - nx * o, my, mz - nz * o}};
    } else if (P.size() < 2) {
        const float R = 150;
        float cx, cz, y0, ux, uz, fx, fz;
        if (!P.empty()) {
            const float a = marks[0]->yaw * 3.14159265f / 180;
            fx = std::sin(a); fz = std::cos(a);
            cx = P[0].x + fz * R; cz = P[0].z - fx * R; y0 = P[0].y;
            ux = P[0].x - cx; uz = P[0].z - cz;
        } else {
            float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
            auto add = [&](float x, float z) { x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z); };
            for (const Road& rd : t.roads) for (const Pt& p : rd.pts) add(p.x, p.z);
            for (const Obj& o : t.objects) add(o.x, o.z);
            cx = x0 <= x1 ? (x0 + x1) / 2 : 0; cz = z0 <= z1 ? (z0 + z1) / 2 : 0;
            y0 = 0; ux = -R; uz = 0; fx = 0; fz = 1;
        }
        P.clear();
        for (int k = 0; k < 8; k++) {
            const float th = 2 * 3.14159265f * k / 8;
            P.push_back(V3{cx + std::cos(th) * ux + std::sin(th) * R * fx, y0, cz + std::cos(th) * uz + std::sin(th) * R * fz});
        }
    }
    for (const V3& p : P) r.pts.push_back(Pt(p));
    return r;
}

// every road built as the exporter builds it (trackroads.Network)
static inline Net build_net(const Track& t) {
    Net N;
    int race = race_index(t);
    bool two = false; for (const Road& r : t.roads) two |= r.closed && r.pts.size() == 2;
    if (race < 0 || two) {                                // no loop: the race route is no road (index -1); 2-point loops: ovals
        Track t2 = t;
        for (Road& r : t2.roads) if (r.closed && r.pts.size() == 2) r.pts = oval_points(r.pts, std::clamp(r.width, MIN_WIDTH, MAX_WIDTH));
        if (race < 0) t2.roads.push_back(auto_route(t));
        N = build_net(t2);
        for (RoadN& A : N.R) if (A.hidden) A.index = -1;
        return N;
    }
    std::vector<int> order;
    if (race >= 0) order.push_back(race);
    for (int k = 0; k < (int)t.roads.size(); k++) if (k != race && t.roads[k].pts.size() >= 2) order.push_back(k);
    for (int o = 0; o < (int)order.size(); o++) {
        const Road& src = t.roads[order[o]];
        RoadN a; a.order = o; a.index = order[o]; a.race = order[o] == race; a.hidden = src.ghost;
        a.road = std::clamp(src.width, MIN_WIDTH, MAX_WIDTH); a.verge = a.road + std::clamp(src.verge_w, 0.5f, 40.0f); a.flat_verge = src.verge_w < 2;
        a.win = std::clamp(src.wall_in, 0.0f, std::max(0.0f, a.verge - WALL_IN_KEEP));
        a.closed = src.closed && src.pts.size() >= 3;
        a.c = centre_line(src, &a.length);
        a.n = (int)a.c.size(); a.segs = a.closed ? a.n : a.n - 1;
        if (a.n < 2) continue;
        a.arc.assign(a.n, 0);
        for (int i = 1; i < a.n; i++) a.arc[i] = a.arc[i - 1] + dist_xz(a.c[i - 1], a.c[i]);
        a.length = a.closed ? a.arc[a.n - 1] + dist_xz(a.c[a.n - 1], a.c[0]) : a.arc[a.n - 1];
        a.L.resize(a.n);
        for (int i = 0; i < a.n; i++) {
            const V3 &p = a.c[a.prv(i)], &q = a.c[a.nxt(i)];
            float tx = q.x - p.x, tz = q.z - p.z, l = std::hypot(tx, tz); if (l < 1e-6f) l = 1;
            a.L[i] = V3{-tz / l, 0, tx / l};
        }
        a.rd.assign(a.n, {a.road, a.road}); a.vg.assign(a.n, {a.verge, a.verge}); a.rise.assign(a.n, {1, 1}); a.raised.assign(a.n, 0);
        {   // jumps (trackroads.Road: control_samples, gaps, a ramp's lip)
            std::vector<V3> P(src.pts.begin(), src.pts.end());
            std::vector<V3> dense = road_curve(src.pts, a.closed);
            std::vector<float> cum{0};
            for (size_t i = 1; i < dense.size(); i++) cum.push_back(cum.back() + dist_xz(dense[i], dense[i - 1]));
            float total = cum.back() + (a.closed ? dist_xz(dense.back(), dense[0]) : 0);
            const int span = a.closed ? a.n : a.n - 1, m = (int)P.size();
            std::vector<int> cps;
            for (int k = 0; k < m; k++) {
                int g = (int)std::lround(cum[std::min<size_t>(24 * k, cum.size() - 1)] / (total > 0 ? total : 1) * span), best = -1; float bd = 1e30f;
                for (int d = -6; d <= 6; d++) {
                    int i = a.closed ? ((g + d) % a.n + a.n) % a.n : std::clamp(g + d, 0, a.n - 1);
                    float dd = dist_xz(a.c[i], P[k]); if (dd < bd) { bd = dd; best = i; }
                }
                cps.push_back(best);
            }
            a.gap.assign(a.segs, 0);
            for (int k = 0; k < m; k++) {
                int kind = src.pts[k].jump;
                if (!kind || (!a.closed && k == m - 1)) continue;
                int i0 = cps[k], i1 = cps[(k + 1) % m];
                int sp = a.closed ? ((i1 - i0) % a.n + a.n) % a.n : i1 - i0;
                if (sp < 1) continue;
                for (int d = 0; d < sp; d++) a.gap[a.closed ? (i0 + d) % a.n : i0 + d] = 1;
                a.jumps.push_back({i0, i1, kind});
                if (kind == 1)
                    for (int d = 1; d <= KICK_LEN; d++) {
                        int i = i0 - KICK_LEN + d;
                        if (!a.closed && i < 0) continue;
                        a.c[((i % a.n) + a.n) % a.n].y += KICK * (float)(d * d) / (KICK_LEN * KICK_LEN);
                    }
            }
            a.tunnel.assign(a.segs, 0);
            for (int k = 0; k < m; k++) {
                if (!src.pts[k].tunnel || src.pts[k].jump || (!a.closed && k == m - 1)) continue;
                int i0 = cps[k], i1 = cps[(k + 1) % m];
                int sp = a.closed ? ((i1 - i0) % a.n + a.n) % a.n : i1 - i0;
                for (int d = 0; d < sp; d++) a.tunnel[a.closed ? (i0 + d) % a.n : i0 + d] = 1;
            }
            a.open.assign(a.segs, (char)src.open);
            for (int k = 0; k < m; k++) {
                if (!src.pts[k].edge || (!a.closed && k == m - 1)) continue;
                int i0 = cps[k], i1 = cps[(k + 1) % m];
                int sp = a.closed ? ((i1 - i0) % a.n + a.n) % a.n : i1 - i0;
                for (int d = 0; d < sp; d++) a.open[a.closed ? (i0 + d) % a.n : i0 + d] = src.pts[k].edge == 1;
            }
            a.wstyle.assign(a.segs, (char)src.wstyle);
            for (int k = 0; k < m; k++) {
                if (!src.pts[k].wstyle || (!a.closed && k == m - 1)) continue;
                int i0 = cps[k], i1 = cps[(k + 1) % m];
                int sp = a.closed ? ((i1 - i0) % a.n + a.n) % a.n : i1 - i0;
                for (int d = 0; d < sp; d++) a.wstyle[a.closed ? (i0 + d) % a.n : i0 + d] = (char)(src.pts[k].wstyle - 1);
            }
            a.in_gap.assign(a.n, 0);
            for (int i = 0; i < a.n; i++)
                if (a.closed || (i > 0 && i < a.n - 1)) a.in_gap[i] = a.gap[i % a.segs] && a.gap[((i - 1) % a.segs + a.segs) % a.segs];
            bool banked = false; for (const Pt& p : src.pts) banked |= p.bank != 0;
            if (banked) {                    // banked turns (trackroads.Road.banks): into the turn at each point, eased between
                std::vector<float> tk;
                for (int k = 0; k < m; k++) {
                    const float b = std::clamp(src.pts[k].bank, -BANK_MAX, BANK_MAX);
                    const int i = cps[k], ia = a.closed ? ((i - BANK_TURN) % a.n + a.n) % a.n : std::max(0, i - BANK_TURN),
                              ib = a.closed ? (i + BANK_TURN) % a.n : std::min(a.n - 1, i + BANK_TURN);
                    const float tax = a.c[i].x - a.c[ia].x, taz = a.c[i].z - a.c[ia].z, tcx = a.c[ib].x - a.c[i].x, tcz = a.c[ib].z - a.c[i].z;
                    const float cr = tax * tcz - taz * tcx, nn = std::hypot(tax, taz) * std::hypot(tcx, tcz);
                    const float way = nn < 1e-9f || std::fabs(cr) / nn < 0.02f ? 0.0f : cr > 0 ? -1.0f : 1.0f;
                    tk.push_back(b * 0.01745329f * way);
                }
                std::vector<float> tilt(a.n, tk[0]);
                const int last = a.closed ? m : m - 1;
                for (int k = 0; k < last; k++) {
                    const int i0 = cps[k], i1 = cps[(k + 1) % m], sp = a.closed ? ((i1 - i0) % a.n + a.n) % a.n : i1 - i0;
                    for (int d = 0; d <= std::max(0, sp); d++) tilt[(i0 + d) % a.n] = tk[k] + (tk[(k + 1) % m] - tk[k]) * smooth01(sp ? (float)d / sp : 1.0f);
                }
                if (!a.closed) for (int i = cps[m - 1]; i < a.n; i++) tilt[i] = tk[m - 1];
                if (a.race && a.closed) {    // (the start grid stays flat)
                    const int k0 = (int)std::lround(0.08f * a.n) % a.n;
                    for (int i = 0; i < a.n; i++) {
                        const float ahead = std::fmod(a.arc[i] - a.arc[k0] + a.length, a.length), e = std::min(ahead - GRID_AHEAD, a.length - ahead - GRID_BACK);
                        tilt[i] *= e <= 0 ? 0.0f : smooth01(std::min(1.0f, e / BANK_FADE));
                    }
                }
                a.tb.resize(a.n);
                for (int i = 0; i < a.n; i++) a.tb[i] = std::tan(tilt[i]);
            }
        }
        for (int s = 0; s < 2; s++) a.walls[s].assign(a.segs, {{0.0f, 1.0f}});
        N.R.push_back(a);
    }
    for (int o = 0; o < (int)N.R.size(); o++) N.R[o].order = o;
    auto& R = N.R;
    if (R.empty()) return N;
    N.vmax_all = 0; for (auto& r : R) N.vmax_all = std::max(N.vmax_all, r.verge);
    for (int k = 0; k < (int)t.rooms.size(); k++) {
        const Room& m = t.rooms[k];
        RoomN rm{m.x, m.y, m.z, std::clamp(m.radius, ROOM_MIN, ROOM_MAX), m.sides <= 8 ? 8 : 24, -1000 + k, {}, {}};
        const float a0 = 3.14159265f / rm.sides;
        for (int q = 0; q < rm.sides; q++) rm.poly.push_back({rm.x + rm.radius * std::cos(a0 + 2 * 3.14159265f * q / rm.sides), rm.z + rm.radius * std::sin(a0 + 2 * 3.14159265f * q / rm.sides)});
        rm.walls.assign(rm.sides, {{0.0f, 1.0f}});
        N.rooms.push_back(rm);
    }
    for (int ri = 0; ri < (int)R.size(); ri++) for (int i = 0; i < R[ri].n; i++) if (!R[ri].in_gap[i] && !R[ri].hidden) N.grid[Net::key(R[ri].c[i].x, R[ri].c[i].z)].push_back({ri, i});
    // where road surfaces overlap at about the same height, and the stretch around it: no shared divide there
    std::vector<std::vector<char>> zone(R.size());
    for (int a = 0; a < (int)R.size(); a++) {
        zone[a].assign(R[a].n, 0);
        std::vector<int> hit;
        for (int i = 0; i < R[a].n; i++) {
            if (R[a].in_gap[i]) continue;
            const V3& p = R[a].c[i]; bool h = false;
            N.around(p.x, p.z, R[a].road + MAX_WIDTH + 1, [&](int b, int j) {
                if (h) return;
                const V3& q = R[b].c[j];
                if (std::fabs(q.y - p.y) >= BRIDGE_CLEAR) return;
                float d = dist_xz(p, q);
                if (d < R[a].road + R[b].road && N.other(a, i, b, j, d)) h = true;
            });
            if (h) hit.push_back(i);
        }
        for (int i = 0; i < R[a].n; i++)           // (in or at a room)
            for (auto& rm : N.rooms) if (rm.inside(R[a].c[i].x, R[a].c[i].z, -R[a].verge) && std::fabs(rm.y - R[a].c[i].y) < BRIDGE_CLEAR) { hit.push_back(i); break; }
        float pad = R[a].verge + N.vmax_all;
        for (int i : hit) for (int k = 0; k < R[a].n; k++) if (R[a].along(i, k) <= pad) zone[a][k] = 1;
    }
    // shared divides: another part close by at about the same height, side by side
    for (int a = 0; a < (int)R.size(); a++)
        for (int i = 0; i < R[a].n; i++) {
            if (zone[a][i] || R[a].in_gap[i]) continue;
            const V3& p = R[a].c[i]; const V3& li = R[a].L[i];
            N.around(p.x, p.z, R[a].verge + N.vmax_all + WALL_GAP, [&](int b, int j) {
                if (zone[b][j]) return;
                const V3& q = R[b].c[j];
                if (std::fabs(q.y - p.y) >= BRIDGE_CLEAR) return;
                float dx = q.x - p.x, dz = q.z - p.z, d = std::hypot(dx, dz);
                if (d >= R[a].verge + R[b].verge + WALL_GAP || !N.other(a, i, b, j, d)) return;
                int side = dx * li.x + dz * li.z >= 0 ? 0 : 1;
                float share = d * R[a].verge / (R[a].verge + R[b].verge);
                R[a].vg[i][side] = std::min(R[a].vg[i][side], std::max(R[a].road + 1.0f, share - WALL_GAP / 2));
            });
        }
    for (auto& a : R) road_bends(a);
    // heights at joints: the later road eases to the earlier one's surface
    N.seg_grid();
    std::vector<Hit> hits;
    for (int b = 0; b < (int)R.size(); b++) {
        RoadN& B = R[b];
        std::vector<float> target(B.n, NAN);
        for (int j = 0; j < B.n; j++) {
            if (B.in_gap[j]) continue;
            N.others_at(b, j, B.c[j].x, B.c[j].z, B.c[j].y, 0.05f, hits);
            const Hit* best = nullptr;
            for (auto& h : hits) {
                if (!N.prio_less(h.r, h.seg, b, j)) continue;
                if (!best || N.order_of(h.r) < N.order_of(best->r) || (h.r == best->r && h.seg < best->seg)) best = &h;
            }
            if (best) target[j] = best->h;
        }
        std::vector<int> known; for (int j = 0; j < B.n; j++) if (!std::isnan(target[j])) known.push_back(j);
        if (known.empty()) continue;
        std::vector<float> delta(B.n, 0);
        for (int j : known) delta[j] = target[j] - B.c[j].y;
        std::vector<float> nw = delta;
        for (int j = 0; j < B.n; j++) {
            if (!std::isnan(target[j])) continue;
            float best = 0, bw = 0;
            for (int k : known) {
                float s = B.along(j, k), L = std::max(30.0f, std::fabs(delta[k]) / EASE), w = smooth01(1 - s / L);
                if (w > bw) { bw = w; best = delta[k] * w; }
            }
            nw[j] = best;
        }
        float moved = 0; int at = 0;
        for (int j = 0; j < B.n; j++) { B.c[j].y += nw[j]; if (std::fabs(nw[j]) > moved) { moved = std::fabs(nw[j]); at = j; } }
        if (moved > 0.5f) N.eased.push_back({b, at, moved});
        N.seg_grid();
    }
    // verges flattened next to another road's surface
    for (int a = 0; a < (int)R.size(); a++) {
        RoadN& A = R[a];
        std::vector<std::array<char, 2>> flat(A.n, {0, 0});
        for (int i = 0; i < A.n; i++)
            for (int s = 0; s < 2 && !A.in_gap[i]; s++)
                for (float o : {A.rd[i][s], (A.rd[i][s] + A.vg[i][s]) / 2, A.vg[i][s]}) {
                    V3 p = A.at(i, s, o);
                    N.others_at(a, i, p.x, p.z, A.c[i].y, 0.05f, hits);
                    bool any = false; for (auto& h : hits) any |= h.road;
                    if (any) { flat[i][s] = 1; break; }
                }
        for (int s = 0; s < 2; s++) {
            std::vector<int> fl; for (int i = 0; i < A.n; i++) if (flat[i][s]) fl.push_back(i);
            for (int i = 0; i < A.n; i++) {
                int d = 99;
                for (int k : fl) { int dd = std::abs(i - k); if (A.closed) dd = std::min(dd, A.n - dd); d = std::min(d, dd); }
                A.rise[i][s] = std::min(1.0f, d / 2.0f);
            }
        }
    }
    N.seg_grid();
    // raised parts (a deck; the ground dips beneath)
    for (int a = 0; a < (int)R.size(); a++) {
        RoadN& A = R[a];
        std::vector<char> r(A.n, 0);
        for (int i = 0; i < A.n; i++) {
            if (A.in_gap[i]) continue;
            const V3& p = A.c[i]; float vmi = std::max(A.vg[i][0], A.vg[i][1]);
            N.around(p.x, p.z, 2 * N.vmax_all + 1 + 150, [&](int b, int j) {
                if (r[i]) return;
                const V3& q = R[b].c[j];
                float dh = p.y - q.y;
                if (dh < 3.0f) return;
                float d = dist_xz(p, q);
                if (d < vmi + std::max(R[b].vg[j][0], R[b].vg[j][1]) + 0.5f + dh / CUT_SLOPE && N.other(a, i, b, j, d)) r[i] = 1;
            });
        }
        for (int i = 0; i < A.n; i++) A.raised[i] = r[i] || r[A.prv(i)] || r[A.nxt(i)];
    }
    // walls cut where they enter another part's footprint; open ends capped
    for (int a = 0; a < (int)R.size(); a++) {
        RoadN& A = R[a];
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < A.segs; i++) {
                if (A.gap[i]) continue;
                int j = A.seg_end(i);
                const V3 Vi = A.outer[i][s], Vj = A.outer[j][s];
                auto blocked = [&](float t) {
                    float x = Vi.x + (Vj.x - Vi.x) * t, z = Vi.z + (Vj.z - Vi.z) * t, y = A.c[i].y + (A.c[j].y - A.c[i].y) * t;
                    N.others_at(a, t < 0.5f ? i : j, x, z, y, 0.01f, hits);
                    return !hits.empty();
                };
                bool bs[9]; bool anyb = false;
                for (int k = 0; k <= 8; k++) { bs[k] = blocked(k / 8.0f); anyb |= bs[k]; }
                if (!anyb) continue;
                std::vector<float> cuts{0.0f};
                for (int k = 0; k < 8; k++)
                    if (bs[k] != bs[k + 1]) {
                        float lo = k / 8.0f, hi = (k + 1) / 8.0f;
                        for (int it = 0; it < 16; it++) { float m = (lo + hi) / 2; if (blocked(m) == bs[k]) lo = m; else hi = m; }
                        cuts.push_back((lo + hi) / 2);
                    }
                cuts.push_back(1.0f);
                std::vector<std::pair<float, float>> pieces;
                float len = dist_xz(Vi, Vj);
                for (size_t k = 0; k + 1 < cuts.size(); k++)
                    if (!blocked((cuts[k] + cuts[k + 1]) / 2) && len * (cuts[k + 1] - cuts[k]) > 0.1f) pieces.push_back({cuts[k], cuts[k + 1]});
                A.walls[s][i] = pieces;
            }
        A.caps.clear();
        if (!A.closed)
            for (int e : {0, A.n - 1}) { N.others_at(a, e, A.c[e].x, A.c[e].z, A.c[e].y, 0.05f, hits); if (hits.empty()) A.caps.push_back(e); }
    }
    // a room's wall opens where a road's surface or verge covers its edge
    for (int k = 0; k < (int)N.rooms.size(); k++) {
        RoomN& rm = N.rooms[k];
        for (int q = 0; q < rm.sides; q++) {
            auto A = rm.poly[q], B = rm.poly[(q + 1) % rm.sides];
            auto blocked = [&](float t) {
                std::vector<Hit> hh; N.surface(A.first + (B.first - A.first) * t, A.second + (B.second - A.second) * t, 0.01f, hh);
                for (auto& h : hh) if (h.r != -1 - k && std::fabs(h.h - rm.y) < BRIDGE_CLEAR) return true;
                return false;
            };
            bool bs[17]; bool anyb = false;
            for (int u = 0; u <= 16; u++) { bs[u] = blocked(u / 16.0f); anyb |= bs[u]; }
            if (!anyb) continue;
            std::vector<float> cuts{0.0f};
            for (int u = 0; u < 16; u++)
                if (bs[u] != bs[u + 1]) {
                    float lo = u / 16.0f, hi = (u + 1) / 16.0f;
                    for (int it = 0; it < 16; it++) { float m = (lo + hi) / 2; if (blocked(m) == bs[u]) lo = m; else hi = m; }
                    cuts.push_back((lo + hi) / 2);
                }
            cuts.push_back(1.0f);
            float len = std::hypot(B.first - A.first, B.second - A.second);
            rm.walls[q].clear();
            for (size_t u = 0; u + 1 < cuts.size(); u++)
                if (!blocked((cuts[u] + cuts[u + 1]) / 2) && len * (cuts[u + 1] - cuts[u]) > 0.1f) rm.walls[q].push_back({cuts[u], cuts[u + 1]});
        }
    }
    // open edges (trackroads Network._open_edges): no walls, the verge flat, no wall across an open end
    for (RoadN& A : R) {
        if (A.flat_verge) for (int i = 0; i < A.n; i++) A.rise[i] = {0.0f, 0.0f};   // (edges under 2 wide: flat)
        if (A.open.empty() || std::find(A.open.begin(), A.open.end(), 1) == A.open.end()) continue;
        for (int i = 0; i < A.segs; i++) if (A.open[i]) { A.walls[0][i].clear(); A.walls[1][i].clear(); }
        for (int i = 0; i < A.n; i++) if (A.sec_open(i)) A.rise[i] = {0.0f, 0.0f};
        std::vector<int> keep; for (int e : A.caps) if (!A.sec_open(e)) keep.push_back(e);
        A.caps = keep;
    }
    if (!N.R.empty() && N.R[0].race && N.R[0].length > 0)   // (a finish line placed by hand: the start there, on the route)
        for (const Obj& o : t.objects) if (o.type == "finish") {
            const RoadN& A = N.R[0]; int bi = 0; float bd = 1e30f;
            for (int i = 0; i < A.n; i++) { const float d = (A.c[i].x - o.x) * (A.c[i].x - o.x) + (A.c[i].z - o.z) * (A.c[i].z - o.z); if (d < bd) { bd = d; bi = i; } }
            N.start_at = std::fmod(A.arc[bi] / A.length, 1.0f);
            break;
        }
    return N;
}

// a placed object's height (trackbuild.object_height): the highest surface there, else the nearest road's height
static inline float object_height(const Net& N, float x, float z) {
    std::vector<Hit> hits; N.surface(x, z, 0, hits);
    float best = -1e9f; for (auto& h : hits) best = std::max(best, h.h);
    if (best > -1e8f) return best;
    float bd = 1e30f; float y = 4;
    for (auto& A : N.R) for (auto& p : A.c) { float d = std::hypot(p.x - x, p.z - z); if (d < bd) { bd = d; y = p.y; } }
    return y;
}
// the direction of the nearest road at a point, as a yaw in degrees (forward = (sin, cos))
static inline float road_yaw(const Net& N, float x, float z) {
    float bd = 1e30f, yaw = 0;
    for (auto& A : N.R) for (int i = 0; i < A.n; i++) { float d = std::hypot(A.c[i].x - x, A.c[i].z - z); if (d < bd) { bd = d; yaw = std::atan2(A.L[i].z, -A.L[i].x) * 57.29578f; } }
    return yaw;
}

// the road (another part, the earliest) whose surface or verge the end sample e of open road a lies on: (road, sample) or (-1, -1)
static inline std::pair<int, int> net_attach(const Net& N, int a, int e) {
    std::vector<Hit> hits; const V3& p = N.R[a].c[e];
    N.others_at(a, e, p.x, p.z, p.y, 0.05f, hits);
    std::pair<int, int> best{-1, -1};
    for (auto& h : hits) {
        if (h.r < 0) {                       // ends in a room: on the nearest road through the room
            const RoomN& rm = N.rooms[-1 - h.r]; float bd = 1e30f; int br = -1, bk = -1;
            for (int r = 0; r < (int)N.R.size(); r++) {
                if (r == a) continue;
                for (int k = 0; k < N.R[r].n; k++)
                    if (rm.inside(N.R[r].c[k].x, N.R[r].c[k].z, 0) && dist_xz(N.R[r].c[k], p) < bd) { bd = dist_xz(N.R[r].c[k], p); br = r; bk = k; }
            }
            if (br >= 0 && (best.first < 0 || N.R[br].order < N.R[best.first].order)) best = {br, bk};
            continue;
        }
        const RoadN& b = N.R[h.r]; int j2 = b.seg_end(h.seg);
        int jj = dist_xz(b.c[h.seg], p) <= dist_xz(b.c[j2], p) ? h.seg : j2;
        if (best.first < 0 || N.R[h.r].order < N.R[best.first].order) best = {h.r, jj};
    }
    return best;
}
// roads the racing line takes besides the race route (trackroads.Network.branches)
inline std::vector<Branch> Net::branches() const {
    std::vector<Branch> out;
    if (R.empty() || !R[0].race) return out;
    std::vector<char> in(R.size(), 0); in[0] = 1;
    for (bool changed = true; changed;) {
        changed = false;
        for (int a = 1; a < (int)R.size(); a++) {
            if (in[a] || R[a].closed) continue;
            auto s = net_attach(*this, a, 0), e = net_attach(*this, a, R[a].n - 1);
            if (s.first < 0 || e.first < 0 || !in[s.first] || !in[e.first]) continue;
            bool rev = false;
            if (s.first == 0 && e.first == 0) { int n = R[0].n, fwd = ((e.second - s.second) % n + n) % n; rev = fwd > n - fwd; }
            if (rev) std::swap(s, e);
            out.push_back({a, rev, s.first, s.second, e.first, e.second});
            in[a] = 1; changed = true;
        }
    }
    return out;
}
inline std::vector<std::pair<float, float>> Net::bypassed() const {
    std::vector<std::pair<float, float>> sp;
    for (auto& b : branches()) if (b.s_road == 0 && b.e_road == 0) sp.push_back({(float)b.s_k / R[0].n, (float)b.e_k / R[0].n});
    return sp;
}
// the start and checkpoints' lap fractions (trackbuild.gate_fractions): moved off what a branch goes round and off the
// stretch just before a fork (the AI plans its way at a checkpoint, RE-E7): past the merge, else the nearest free place
static const float AI_PLAN_LEAD = 250.0f, AI_MERGE_PAST = 60.0f;   // (trackbuild's)
static inline std::array<float, 3> gate_fractions(const Net& N) {
    auto spans = N.bypassed();
    const float lap = N.R.empty() ? 0.0f : N.R[0].length;
    const float lead = lap > 0 ? AI_PLAN_LEAD / lap : 0.0f, after = lap > 0 ? AI_MERGE_PAST / lap : 0.03f;
    auto wrap = [](float x) { return std::fmod(std::fmod(x, 1.0f) + 1.0f, 1.0f); };
    auto span_of = [&](float f) -> int {
        for (int i = 0; i < (int)spans.size(); i++) {
            auto [s, e] = spans[i];
            float rel = wrap(f - s + lead), span = wrap(e - s);
            if (rel <= span + lead + 0.015f || rel >= 1.0f - 0.015f) return i;
        }
        return -1;
    };
    auto inside = [&](float f) { return span_of(f) >= 0; };
    const std::array<float, 3> base{0.08f, 0.08f + 1 / 3.0f, 0.08f + 2 / 3.0f};
    std::array<float, 3> out = base;
    for (int k0 = 0; k0 < 3; k0++) {
        const float f = base[k0];
        if (!inside(f)) continue;
        float g = -1, h = f;
        for (size_t n = 0; n <= spans.size(); n++) {           // past the merge (and past any span that starts right there)
            int sp = span_of(h);
            if (sp < 0) { g = h; break; }
            h = wrap(spans[sp].second + after);
        }
        if (g >= 0 && k0 > 0 && (wrap(g - out[k0 - 1]) < 0.04f || wrap(g - out[k0 - 1]) > wrap(f - out[k0 - 1]) + 0.30f))
            g = -1;                                           // (it would pass the next gate or crowd the last one)
        if (g < 0) {
            g = f;
            for (int k = 1; k < 200 && g == f; k++)
                for (int sg : {1, -1}) { float c = wrap(f + sg * k * 0.005f); if (!inside(c)) { g = c; break; } }
        }
        out[k0] = g;
    }
    if (N.start_at >= 0) out[0] = N.start_at;
    return out;
}

// a jump's flight: a ramp throws the racer at JUMP_SPEED along its lip; a launch pad (trackroads.launches) throws it
// through the aim point (the top of the arc). reaches: the arc gets to the landing's height at or past its edge
struct Flight { std::vector<V3> path; bool reaches = true; float length = 0, drop = 0, need = 0; int pad = -1; bool speed_pad = false; V3 aim; };
// the speed a ramp jump needs (trackroads.ramp_speed): thrown along its lip, at least 1 above the landing's edge
// when it gets there; -1: no speed will do
static inline float ramp_speed(const RoadN& a, int i0, int i1) {
    const V3 &A = a.c[i0], &P = a.c[a.prv(i0)], &B = a.c[i1];
    float l = std::max(1e-6f, dist_xz(A, P)), th = std::atan2(A.y - P.y, l), D = std::max(1.0f, dist_xz(A, B));
    float rise = D * std::tan(th) - (B.y + 1.0f - A.y);
    if (rise <= 0) return -1;
    return std::sqrt(KART_G * D * D / (2 * std::cos(th) * std::cos(th) * rise));
}
// a jump's flight: a ramp throws the racer along its lip (from a speed pad when it needs more than RAMP_SAFE); a
// launch pad (trackroads.launches) throws it through the aim point (the top of the arc)
static inline Flight jump_flight(const RoadN& a, const RoadN::Jump& J) {
    Flight F;
    const V3 &A = a.c[J.i0], &B = a.c[J.i1];
    F.length = std::max(1.0f, dist_xz(A, B)); F.drop = B.y - A.y;
    auto back_from = [&](int k, float want) { float back = 0; while (back < want && (a.closed || k > 0)) { back += dist_xz(a.c[k], a.c[a.prv(k)]); k = a.prv(k); } return k; };
    if (J.kind == 2) {
        F.pad = back_from(J.i0, LAUNCH_BACK);
        int j = J.i1; float past = 0;
        while (past < LAND_PAST && (a.closed || j < a.n - 1)) { past += dist_xz(a.c[j], a.c[a.nxt(j)]); j = a.nxt(j); }
        const V3& L = a.c[j];
        float D = std::max(1.0f, dist_xz(A, L)), top = std::max(A.y, L.y) + std::max(6.0f, LAUNCH_RISE * D);
        float t1 = std::sqrt(2 * (top - A.y) / KART_G), t2 = std::sqrt(2 * (top - L.y) / KART_G), T = t1 + t2;
        F.aim = lerp3(A, L, t1 / T); F.aim.y = top;
        for (int q = 0; q <= 24; q++) {
            float t = T * q / 24; V3 p = lerp3(A, L, t / T);
            p.y = A.y + KART_G * t1 * t - KART_G * t * t / 2; F.path.push_back(p);
        }
        return F;
    }
    F.need = ramp_speed(a, J.i0, J.i1);
    F.speed_pad = F.need < 0 || F.need > RAMP_SAFE;
    if (F.speed_pad) F.pad = back_from(J.i0, PAD_BACK);
    F.reaches = F.need >= 0 && F.need <= PAD_SPEED;
    const V3& P = a.c[a.prv(J.i0)];
    float dx = A.x - P.x, dz = A.z - P.z, l = std::hypot(dx, dz); if (l < 1e-6f) l = 1;
    const float v = F.speed_pad ? PAD_SPEED * 0.95f : RAMP_SAFE;
    float th = std::atan2(A.y - P.y, l), vh = v * std::cos(th), vy = v * std::sin(th), tD = F.length / vh;
    for (int q = 0; q <= 40; q++) {
        float t = tD * 1.6f * q / 40;
        V3 p{A.x + dx / l * vh * t, A.y + vy * t - KART_G * t * t / 2, A.z + dz / l * vh * t};
        F.path.push_back(p);
        if (t > tD && p.y < B.y) break;
    }
    return F;
}

// ---- checks (plan 4.15): plain words, places to show. level 2 = a problem (stops Test and Export), 1 = a warning
// (does not stop anything), 0 = a note. Issues of one kind share the kind's title and explanation ----
// Suburbs' props the level keeps (devtools/trackworld.py TREES, SHRUBS, SMALL, EXTRAS): "plant" objects (atomic,
// radius, height, kind); placed as render instances, no collision
struct PlantInfo { int a; float r, h; const char* kind; };
static const PlantInfo PLANT_INFO[] = {{0, 22, 82, "pine"}, {3, 16, 38, "oak"}, {4, 27, 79, "oak"}, {2, 9, 33, "palm"}, {5, 9, 48, "palm"},
                                       {1, 4, 29, "shrub"}, {16, 4, 7, "shrub"}, {20, 4, 7, "shrub"}, {7, 4, 11, "hedge"}, {11, 3, 8, "hedge"},
                                       {12, 11, 4, "grass"}, {13, 6, 3, "grass"}, {18, 4, 1, "flower"}, {14, 3, 3, "bench"}, {17, 2, 2, "lamp"},
                                       {22, 6, 6, "cart"}, {23, 11, 16, "statue"}};
static inline const PlantInfo* plant_info(int a) { for (auto& q : PLANT_INFO) if (q.a == a) return &q; return nullptr; }
// Auto Populate themes (tools/themes.json, read by the editor at start): their plants by (level, atomic)
struct Theme { std::string key, name, level, note; bool houses = false;
               std::string liquid[2]; uint32_t liquid_rgba[2] = {0, 0};   // themes.json "liquids": water, lava ("<level>:<texture>", RGBA)
               std::string look[4]; float uv[3][2] = {{1.5f, 2.25f}, {0.75f, 0.75f}, {2, 1}};   // road, verge, wall, ground
               std::string rock;                                          // look "rock": the play area's rocks (trackbuild.edge_look)
               int mat[3] = {13, 8, 12};                                  // look "mat": collision materials road, verge, wall
               int ground_mat = 8; };                                     // look "ground_mat": the open ground's (default the verge's)
// a road's surface (trackbuild SURFACES): its collision material (common/globals/matattr.txt friction / resistance)
struct Surface { const char* key; int mat; const char* name; const char* tip; };
static const Surface SURFACES[9] = {
    {"stone", 13, "Stone", "Normal grip."}, {"dirt", 17, "Dirt", "Normal grip."}, {"sand", 16, "Sand", "Normal grip."},
    {"snow", 23, "Snow", "Normal grip."}, {"wood", 7, "Wood", "Normal grip."},
    {"gravel", 18, "Gravel", "Less grip: karts slide a little in the bends and take longer to speed up and brake."},
    {"mud", 35, "Mud", "Slippery: karts slide in the bends, and bounce less off the walls."},
    {"ice", 24, "Ice", "Slippery: karts slide in the bends and take longer to speed up and brake."},
    {"grass", 8, "Grass", "Slower: karts are held back (and grip a little more). The off-road slowdown of grassy verges."}};
static inline const Surface* surface_of(int mat) { for (auto& q : SURFACES) if (q.mat == mat) return &q; return nullptr; }
static std::vector<Theme> g_themes;
static std::map<std::pair<std::string, int>, PlantInfo> g_theme_plants;
static std::map<std::pair<std::string, int>, std::string> g_theme_kind;
static inline const PlantInfo* plant_info(const std::string& level, int a) {
    if (level.empty() || level == "r04_suburbs") return plant_info(a);
    auto it = g_theme_plants.find({level, a});
    return it == g_theme_plants.end() ? nullptr : &it->second;
}
static inline void load_themes(const std::string& text) {
    Json j; std::string err;
    if (!json_parse(text, j, &err) || j.kind != Json::Obj) return;
    g_themes.clear(); g_theme_plants.clear(); g_theme_kind.clear();
    for (auto& kv : j.o) {
        if (kv.first.empty() || kv.first[0] == '_' || kv.second.kind != Json::Obj) continue;
        Theme t; t.key = kv.first; t.name = kv.second.str("name", kv.first); t.level = kv.second.str("level", "");
        t.houses = kv.second.boolean("houses", false); t.note = kv.second.str("_note", "");
        if (const Json* L = kv.second.get("look"); L && L->kind == Json::Obj) {
            const char* parts[4] = {"road", "verge", "wall", "ground"};
            for (int q = 0; q < 4; q++) t.look[q] = L->str(parts[q], "");
            t.rock = L->str("rock", "");
            if (const Json* m = L->get("mat"); m && m->kind == Json::Arr && m->a.size() == 3)
                for (int q = 0; q < 3; q++) t.mat[q] = (int)m->a[q].n;
            t.ground_mat = (int)L->num("ground_mat", t.mat[1]);
            if (const Json* uv = L->get("uv"); uv && uv->kind == Json::Obj)
                for (int q = 0; q < 3; q++) if (const Json* e = uv->get(parts[q]); e && e->kind == Json::Arr && e->a.size() == 2) { t.uv[q][0] = (float)e->a[0].n; t.uv[q][1] = (float)e->a[1].n; }
        }
        if (const Json* L = kv.second.get("liquids"); L && L->kind == Json::Obj)
            for (int q = 0; q < 2; q++)
                if (const Json* e = L->get(q ? "lava" : "water"); e && e->kind == Json::Arr && e->a.size() >= 2 && e->a[1].kind == Json::Arr && e->a[1].a.size() >= 4) {
                    t.liquid[q] = e->a[0].s;
                    for (int c = 0; c < 4; c++) t.liquid_rgba[q] = (t.liquid_rgba[q] << 8) | ((uint32_t)e->a[1].a[c].n & 0xFF);
                }
        g_themes.push_back(t);
        for (const char* layer : {"trees", "shrubs", "small", "extras"})
            if (const Json* L = kv.second.get(layer); L && L->kind == Json::Arr)
                for (const Json& e : L->a)
                    if (e.kind == Json::Arr && e.a.size() >= 4) {
                        auto& kd = g_theme_kind[{t.level, (int)e.a[0].n}]; kd = e.a[3].s;
                        g_theme_plants[{t.level, (int)e.a[0].n}] = PlantInfo{(int)e.a[0].n, (float)e.a[1].n, (float)e.a[2].n, kd.c_str()};
                    }
    }
    std::stable_sort(g_themes.begin(), g_themes.end(), [](const Theme& a, const Theme& b) { return a.level < b.level; });
}

// off-road (trackbuild.drive_ground): the ground within the play margin of an open part (past its verge) is drivable;
// the play area's edge is the contour where that distance reaches the margin (marching squares on EDGE_STEP), left out
// where a road / verge / room crosses it. Segments at the nearest open part's height (the editor has no ground heights).
static const char* TRAIL_TEX = "r10_farmland:fam_gengrnd";   // a trail's surface where the theme's road is generated (trackbuild)
static const float PLAY_MARGIN = 150.0f, PLAY_MARGIN_MIN = 30.0f, PLAY_MARGIN_MAX = 600.0f, EDGE_STEP = 10.0f;
static const char* EDGE_ROCK_TEX = "r07_mountainpass:mps_wall";   // rocks of themes without a "rock" texture (trackbuild)
// the play area (trackbuild.play_area): the drivable ground is where dist() (past the nearest open part's verge) < margin
struct PlayArea {
    struct OS { float x, z, vg; };
    std::vector<OS> os; float margin = 0;
    bool empty() const { return os.empty(); }
    float dist(float x, float z) const {
        float best = 1e30f;
        for (auto& o : os) best = std::min(best, std::max(0.0f, std::hypot(o.x - x, o.z - z) - o.vg));
        return best;
    }
    bool in(float x, float z, float r = 0) const { return !os.empty() && dist(x, z) < margin + r; }
};
static inline PlayArea play_area(const Net& N, float margin) {
    PlayArea P;
    for (const RoadN& A : N.R)
        for (int i = 0; i < A.n; i++)
            if (A.sec_open(i) && !A.in_gap[i]) P.os.push_back({A.c[i].x, A.c[i].z, std::max(A.vg[i][0], A.vg[i][1])});
    P.margin = std::clamp(margin, PLAY_MARGIN_MIN, PLAY_MARGIN_MAX);
    return P;
}
// outward (optional): per piece, the unit direction away from the open roads at its two ends (the distance's gradient)
static inline std::vector<std::array<V3, 2>> play_edge(const Net& N, float margin, std::vector<std::array<V3, 2>>* outward = nullptr) {
    std::vector<std::array<V3, 2>> out;
    struct OS { float x, y, z, vg; };
    std::vector<OS> os;
    for (const RoadN& A : N.R)
        for (int i = 0; i < A.n; i++)
            if (A.sec_open(i) && !A.in_gap[i]) os.push_back({A.c[i].x, A.c[i].y, A.c[i].z, std::max(A.vg[i][0], A.vg[i][1])});
    if (os.empty()) return out;
    margin = std::clamp(margin, PLAY_MARGIN_MIN, PLAY_MARGIN_MAX);
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f, vmax = 0;
    for (auto& o : os) { x0 = std::min(x0, o.x); x1 = std::max(x1, o.x); z0 = std::min(z0, o.z); z1 = std::max(z1, o.z); vmax = std::max(vmax, o.vg); }
    const float reach = margin + vmax + 2 * EDGE_STEP;
    x0 = std::floor((x0 - reach) / EDGE_STEP) * EDGE_STEP; z0 = std::floor((z0 - reach) / EDGE_STEP) * EDGE_STEP;
    const int nx = (int)((x1 + reach - x0) / EDGE_STEP) + 1, nz = (int)((z1 + reach - z0) / EDGE_STEP) + 1;
    std::vector<float> F((size_t)(nx + 1) * (nz + 1)), Y(F.size());
    auto dist = [&](float x, float z, float* y) {
        float best = 1e30f, by = 0;
        for (auto& o : os) { float d = std::max(0.0f, std::hypot(o.x - x, o.z - z) - o.vg); if (d < best) { best = d; by = o.y; } }
        if (y) *y = by;
        return best;
    };
    for (int i = 0; i <= nx; i++) for (int j = 0; j <= nz; j++) { size_t k = (size_t)i * (nz + 1) + j; F[k] = dist(x0 + i * EDGE_STEP, z0 + j * EDGE_STEP, &Y[k]) - margin; }
    auto at = [&](int i, int j) { return (size_t)i * (nz + 1) + j; };
    std::vector<Hit> hits;
    for (int i = 0; i < nx; i++) for (int j = 0; j < nz; j++) {
        const int ci[4] = {i, i + 1, i + 1, i}, cj[4] = {j, j, j + 1, j + 1};
        V3 pts[4]; int np = 0;
        for (int k = 0; k < 4; k++) {
            size_t a = at(ci[k], cj[k]), b = at(ci[(k + 1) % 4], cj[(k + 1) % 4]);
            if ((F[a] < 0) == (F[b] < 0)) continue;
            float t = F[a] / (F[a] - F[b]);
            pts[np++] = V3{x0 + (ci[k] + (ci[(k + 1) % 4] - ci[k]) * t) * EDGE_STEP, Y[a] + (Y[b] - Y[a]) * t, z0 + (cj[k] + (cj[(k + 1) % 4] - cj[k]) * t) * EDGE_STEP};
        }
        std::array<V3, 2> sg[2]; int ns = 0;
        if (np == 2) sg[ns++] = {pts[0], pts[1]};
        else if (np == 4) {
            float mid = (F[at(i, j)] + F[at(i + 1, j)] + F[at(i + 1, j + 1)] + F[at(i, j + 1)]) / 4;
            if ((mid < 0) == (F[at(i, j)] < 0)) { sg[ns++] = {pts[0], pts[1]}; sg[ns++] = {pts[2], pts[3]}; }
            else { sg[ns++] = {pts[0], pts[3]}; sg[ns++] = {pts[1], pts[2]}; }
        }
        for (int s = 0; s < ns; s++) {
            bool crossed = false;
            const V3 m{(sg[s][0].x + sg[s][1].x) / 2, 0, (sg[s][0].z + sg[s][1].z) / 2};
            for (const V3& p : {m, sg[s][0], sg[s][1]}) { hits.clear(); N.surface(p.x, p.z, 0.05f, hits); if (!hits.empty()) { crossed = true; break; } }
            if (crossed) continue;
            out.push_back(sg[s]);
            if (outward) {
                std::array<V3, 2> o;
                for (int e = 0; e < 2; e++) {
                    const float x = sg[s][e].x, z = sg[s][e].z;
                    float gx = dist(x + 1, z, nullptr) - dist(x - 1, z, nullptr), gz = dist(x, z + 1, nullptr) - dist(x, z - 1, nullptr), gl = std::hypot(gx, gz);
                    if (gl < 1e-6f) gl = 1;
                    o[e] = V3{gx / gl, 0, gz / gl};
                }
                outward->push_back(o);
            }
        }
    }
    return out;
}
struct Issue {
    std::string kind, text, place; V3 at; int level;
    bool error() const { return level >= 2; }
};
static const float HAND_FINISH_OFF = 20.0f;   // a racing line drawn by hand: the finish line this far from it is reported
static const float HAND_CP_HIGH = 30.0f;      // ... and it goes through a checkpoint within this height of it (its trigger's)
static const float HAND_CP_ALONG = 6.0f;      // ... within this of a trigger it does not cross: it runs along it or turns back at it
static inline std::string road_name(int index) { return index < 0 ? std::string("the racing line") : "road " + std::to_string(index + 1); }
static inline std::vector<Issue> check_track(const Track& t, const Net& N) {
    std::vector<Issue> out;
    int race = race_index(t);
    for (int k = 0; k < (int)t.roads.size(); k++)
        if (t.roads[k].pts.size() == 1)
            out.push_back({"Unfinished road", "This road has only one point; it is left out until it has more.", road_name(k), t.roads[k].pts[0], 1});
    if (N.R.empty() || N.R[0].c.empty()) return out;
    const RoadN& Rr = N.R[0];
    if (!t.ground_auto)                                  // (the race route is no road: racers drive the ground, which must be there)
        for (const RoadN& A : N.R) {
            if (!A.hidden) continue;
            const float C = ground_cell_of(t.ground_cell);
            const std::set<std::pair<int, int>> own = terrain_own_cells(t);   // (terrain shapes bring their own ground)
            int miss = 0; V3 at{}; std::vector<Hit> hs;
            auto on_road = [&](const V3& p) {               // a road, its verge or a room there, about at the line's height: no ground needed
                N.surface(p.x, p.z, 0.05f, hs);
                for (auto& h : hs) if ((h.r < 0 || !N.R[h.r].hidden) && std::fabs(h.h - p.y) < 10) return true;
                return false;
            };
            for (int i = 0; i < A.n; i += 2)
                if (((!t.ground_edits.cells.count({(int)std::floor(A.c[i].x / C), (int)std::floor(A.c[i].z / C)}) &&
                      !own.count({(int)std::floor(A.c[i].x / C), (int)std::floor(A.c[i].z / C)})) ||
                     t.ground_edits.back.count({(int)std::floor(A.c[i].x / C), (int)std::floor(A.c[i].z / C)})) && !on_road(A.c[i])) {   // (backdrop: not driven on)
                    if (!miss) at = A.c[i]; miss++;
                }
            if (miss && hand_line(t))
                out.push_back({"No ground under the racing line", "The racing line drawn by hand (dashed) has no ground where it leaves the roads "
                               "(the marker: the first place), and AI racers following it may fall there. A warning: Test and Export still work (fine "
                               "when a launch pad or jump carries racers across; backdrop ground does not count: it is not driven on). To fix: move the "
                               "racing line's points onto the ground (AI tool), place ground there (Ground tool, Place), or turn on the automatic ground.",
                               std::to_string(miss * 2 * 6) + " units without", at, 1});
            else if (miss) out.push_back({"No ground under the racing line", "No road is joined into a loop, so the racing line (dashed) is made "
                                     "from the finish line and checkpoints; where it leaves the roads it has no ground (the marker: the first "
                                     "place), and AI racers following it may fall there. A warning: Test and Export still work (fine when a "
                                     "launch pad or jump carries racers across; backdrop ground does not count: it is not driven on). To fix: place ground there (Ground tool, Place), draw "
                                     "the racing line by hand (AI tool), add checkpoints along the roads, or turn on the automatic ground.", std::to_string(miss * 2 * 6) + " units without", at, 1});
        }
    if (Rr.hidden && hand_line(t)) {                     // a racing line drawn by hand: the finish line and the checkpoints must be on it
        const RoadN& A = Rr;
        const float L = std::max(A.length, 1.0f);
        if (const Obj* f = [&]() -> const Obj* { for (const Obj& o : t.objects) if (o.type == "finish") return &o; return nullptr; }()) {
            float best = 1e30f; int bi = 0;
            for (int i = 0; i < A.n; i++) { const float d = std::hypot(A.c[i].x - f->x, A.c[i].z - f->z); if (d < best) { best = d; bi = i; } }
            const float s0 = A.arc[bi];                  // (trackbuild.finish_fraction: the start is the line's place nearest to it)
            if (best > HAND_FINISH_OFF) {
                char tx[420]; snprintf(tx, sizeof tx, "The race starts and finishes on the racing line, at its place nearest to the finish line: %.0f units from "
                                       "where the finish line stands. Move the finish line onto the racing line, or the racing line through it (AI tool).", best);
                out.push_back({"The finish line is off the racing line", tx, std::to_string((int)std::lround(best)) + " units off", V3{f->x, f->y, f->z}, 1});
            }
            // each checkpoint's trigger (its width across the way it faces): where the line goes through it, as lap
            // distances from the finish; the race takes the checkpoints in the list's order
            std::vector<const Obj*> cps; for (const Obj& o : t.objects) if (o.type == "checkpoint") cps.push_back(&o);
            std::vector<std::vector<float>> cross(cps.size());
            for (size_t k = 0; k < cps.size(); k++) {
                const Obj& o = *cps[k];
                const float a = o.yaw * 3.14159265f / 180, rx = std::cos(a), rz = -std::sin(a), hw = std::max(4.0f, o.cw) / 2;   // (right: (fz, -fx))
                for (int i = 0; i < A.segs; i++) {
                    const V3 &p = A.c[i], &q = A.c[A.seg_end(i)];
                    // p + u (q - p) = o + v r, 0 <= u < 1, |v| <= hw
                    const float dx = q.x - p.x, dz = q.z - p.z, den = dx * rz - dz * rx;
                    if (std::fabs(den) < 1e-9f) continue;
                    const float ox = o.x - p.x, oz = o.z - p.z;
                    const float u = (ox * rz - oz * rx) / den, v = (ox * dz - oz * dx) / den;
                    if (u < 0 || u >= 1 || std::fabs(v) > hw) continue;
                    if (std::fabs(p.y + (q.y - p.y) * u - o.y) > HAND_CP_HIGH) continue;   // (another level of the track)
                    const float sl = dist_xz(p, q);
                    cross[k].push_back(std::fmod(A.arc[i] + sl * u - s0 + 2 * L, L));
                }
                std::sort(cross[k].begin(), cross[k].end());
            }
            int missed = 0;
            for (size_t k = 0; k < cps.size(); k++)
                if (cross[k].empty()) {
                    const Obj& o = *cps[k];
                    const float a = o.yaw * 3.14159265f / 180, rx = std::cos(a), rz = -std::sin(a), hw = std::max(4.0f, o.cw) / 2;
                    float d = 1e30f, dt = 1e30f;             // from the checkpoint's middle; from its trigger's line across
                    for (int i = 0; i < A.n; i++) {
                        const float ox = A.c[i].x - o.x, oz = A.c[i].z - o.z, v = std::clamp(ox * rx + oz * rz, -hw, hw);
                        d = std::min(d, std::hypot(ox, oz)); dt = std::min(dt, std::hypot(ox - rx * v, oz - rz * v));
                    }
                    char tx[420];
                    if (dt < HAND_CP_ALONG) {
                        snprintf(tx, sizeof tx, "The racing line touches this checkpoint without crossing it: it runs along the checkpoint's width, or turns back at it. "
                                 "Lead the racing line across the checkpoint (AI tool: move its points before and after it), or turn the checkpoint (Rotation) "
                                 "to face the way racers drive.");
                        out.push_back({"The racing line does not cross a checkpoint", tx, "checkpoint " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
                    } else {
                        snprintf(tx, sizeof tx, "The racing line does not go through this checkpoint (it passes %.0f units from its middle; the checkpoint is "
                                 "%.0f wide). Computer racers follow the racing line: they would miss the checkpoint and their laps would not count. "
                                 "Move the racing line through it (AI tool), or move or widen the checkpoint.", d, 2 * hw);
                        out.push_back({"The racing line misses a checkpoint", tx, "checkpoint " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
                    }
                    missed++;
                }
            if (!missed && cps.size() >= 2) {            // in the list's order along the line? (each the first place after the one before)
                auto in_order = [&](bool rev) {
                    float last = 0;
                    for (size_t k = 0; k < cps.size(); k++) {
                        float nx = -1;
                        for (float c : cross[k]) { const float v = rev ? std::fmod(L - c, L) : c; if (v > last + 1e-3f && (nx < 0 || v < nx)) nx = v; }
                        if (nx < 0) return (int)k;
                        last = nx;
                    }
                    return -1;
                };
                const int bad = in_order(false);
                if (bad >= 0) {
                    const bool rev = in_order(true) < 0;
                    char tx[420];
                    if (rev) snprintf(tx, sizeof tx, "The racing line goes round the other way than the checkpoints' order (the list's order: 1, 2, ...): "
                                      "laps would not count. Reverse the racing line's direction (AI tool), or reorder the checkpoints.");
                    else if (bad > 0) snprintf(tx, sizeof tx, "From the finish line the racing line reaches checkpoint %d before checkpoint %d, but the race takes the "
                                               "checkpoints in the list's order (1, 2, ...): laps would not count. Move the racing line, or reorder the checkpoints.", bad + 1, bad);
                    else snprintf(tx, sizeof tx, "The racing line does not reach the checkpoints in the list's order (1, 2, ...) after the finish line: laps would "
                                  "not count. Move the racing line, or reorder the checkpoints.");
                    out.push_back({"Checkpoints out of order along the racing line", tx, rev ? "the other way round" : "checkpoint " + std::to_string(bad + 1),
                                   V3{cps[bad]->x, cps[bad]->y, cps[bad]->z}, 1});
                }
            }
        }
    }
    if (Rr.length < 500) out.push_back({"Short lap", "Laps under 500 units go by very fast.", std::to_string((int)Rr.length) + " units", Rr.c[0], 1});
    if (Rr.length > 6000) out.push_back({"Lap too long", "The game's racing line takes laps of at most 6000 units.", std::to_string((int)Rr.length) + " units", Rr.c[0], 2});
    // parts on top of each other: at about the same height they join (a note), a little higher a low bridge (warning)
    for (int a = 0; a < (int)N.R.size(); a++) {
        const RoadN& A = N.R[a];
        if (A.hidden) continue;
        int last_join = -100, last_low = -100;
        for (int i = 0; i < A.n; i += 2) {
            if (A.in_gap[i]) continue;
            float low = 1e9f; int with = -1;
            for (int b = 0; b <= a; b++) {
                const RoadN& B = N.R[b];
                if (B.hidden) continue;
                for (int j = 0; j < B.n; j += 2) {
                    if (b == a && j >= i) break;
                    if (B.in_gap[j]) continue;
                    float d = dist_xz(A.c[i], B.c[j]);
                    if (d < A.road + B.road + 4 && N.other(a, i, b, j, d) && std::fabs(A.c[i].y - B.c[j].y) < low) { low = std::fabs(A.c[i].y - B.c[j].y); with = b; }
                }
            }
            if (with < 0) continue;
            if (low < BRIDGE_CLEAR && i - last_join > 12) {
                out.push_back({"Roads meet", "Road surfaces meet here at about the same height: they join, the walls stop at the other road and the verges flatten.",
                               road_name(A.index) + (with == a ? " with itself" : " / " + road_name(N.R[with].index)), A.c[i], 0});
                last_join = i;
            } else if (low >= BRIDGE_CLEAR && low < LOW_BRIDGE && i - last_low > 10 && i - last_join > 10) {
                out.push_back({"Low bridge", "One part of the road passes low over another (less than " + std::to_string((int)LOW_BRIDGE) +
                               " between them). Karts fit under it, but karts that jump there may bump into it.", std::to_string((int)low) + " apart", A.c[i], 1});
                last_low = i;
            }
        }
    }
    for (auto& e : N.eased)
        if (e.moved > 2.0f)
            out.push_back({"Height eased", "A road meets another at a different height: it slopes up or down to meet it (at most 12 %).",
                           road_name(N.R[e.r].index) + ", " + std::to_string((int)std::round(e.moved)) + " up/down", N.R[e.r].c[e.i], 0});
    for (const RoadN& A : N.R) { if (A.hidden) continue;
        int last = -100;                 // very tight bends: the road narrows on the inside
        for (int i = 0; i < A.n; i++) {
            float m = std::min(A.rd[i][0], A.rd[i][1]);
            if (m < A.road - 0.5f && i - last > 10) {
                out.push_back({"Very tight bend", "The road narrows on the inside of these bends so it does not fold over itself.",
                               "road " + std::to_string((int)std::round(A.rd[i][0] + A.rd[i][1])) + " wide", A.c[i], 1});
                last = i;
            }
        }
        last = -100;                     // steep slopes
        for (int i = 0; i + (A.closed ? 0 : 2) < A.n; i++) {
            if (A.gap[i % A.segs] || A.gap[(i + 1) % A.segs]) continue;
            const V3 &p = A.c[i], &q = A.c[(i + 2) % A.n];
            float s = std::fabs(q.y - p.y) / std::max(0.01f, dist_xz(p, q));
            if (s > 0.18f && i - last > 10) { out.push_back({"Steep", "Karts slow down on slopes over 18 %; on much steeper climbs they may not make it up.", std::to_string((int)(s * 100)) + " %", p, 1}); last = i; }
        }
        for (int i = 0; i < A.n; i++) {  // bridges and raised parts beside a lower one
            if (!A.raised[i] || (A.raised[A.prv(i)] && A.prv(i) != i)) continue;
            int k = i; float dy = 0; int steps = 0;
            while (steps < A.n && A.raised[k]) {
                for (const RoadN& B : N.R) if (!B.hidden)
                    for (int j = 0; j < B.n; j += 2)
                        if (dist_xz(A.c[k], B.c[j]) < A.verge + B.verge + 2 && (&A != &B || A.other_part(k, j, dist_xz(A.c[k], B.c[j])))) dy = std::max(dy, A.c[k].y - B.c[j].y);
                int nk = A.nxt(k); if (nk == k) break; k = nk; steps++;
            }
            out.push_back({"Bridge", "The road passes over or beside a lower part here: it stands on a deck and the ground dips beneath.",
                           std::to_string((int)dy) + " higher", A.c[(i + steps / 2) % A.n], 0});
        }
    }
    // jumps
    for (const RoadN& A : N.R) if (!A.hidden)
        for (auto& J : A.jumps) {
            Flight F = jump_flight(A, J);
            char pl[64]; snprintf(pl, sizeof pl, "%d long, lands %d %s", (int)std::round(F.length), (int)std::round(std::fabs(F.drop)), F.drop < 0 ? "lower" : "higher");
            if (J.kind == 2) out.push_back({"Launch pad", "A purple boost throws the racers over the gap to the landing.", pl, A.c[J.i0], 0});
            else if (!F.reaches) out.push_back({"Jump too far", "Even from a speed pad, karts fall short of this landing: make the gap shorter or the landing lower, or use a launch pad.", pl, A.c[J.i0], 1});
            else if (F.speed_pad) out.push_back({"Jump with a speed pad", "This gap needs more speed than karts are sure to have (about " + std::to_string((int)RAMP_SAFE) + "): a blue speed pad before the lip gives it.", pl, A.c[J.i0], 0});
            else out.push_back({"Jump", "A gap in the road: racers fly over it from the lip at the edge (no respawn on the run-up and over the gap).", pl, A.c[J.i0], 0});
        }
    for (const RoadN& A : N.R) { if (A.hidden) continue;                 // tunnels: a note each; a road over one lower than its roof clears
        int last = -1000;
        for (int i = 0; i < A.segs; i++) {
            if (!A.tunnel[i] || ((i > 0 || A.closed) && A.tunnel[(i - 1 + A.segs) % A.segs])) continue;
            int k = i; float len = 0;
            while (k < i + A.segs && A.tunnel[k % A.segs]) { len += dist_xz(A.c[k % A.n], A.c[(k + 1) % A.n]); k++; if (!A.closed && k >= A.segs) break; }
            out.push_back({"Tunnel", "The road runs under a roof here (walls up to it, " + std::to_string((int)TUNNEL_H) + " over the road).",
                           std::to_string((int)len) + " long", A.c[(i + (k - i) / 2) % A.n], 0});
        }
        for (int i = 0; i < A.segs; i += 2) {
            if (!A.tunnel[i]) continue;
            for (const RoadN& B : N.R) if (!B.hidden)
                for (int j = 0; j < B.n; j += 2) {
                    if (&A == &B && !A.other_part(i, j, dist_xz(A.c[i], B.c[j]))) continue;
                    float dy = B.c[j].y - A.c[i].y, d = dist_xz(A.c[i], B.c[j]);
                    if (dy >= BRIDGE_CLEAR && dy < TUNNEL_CLEAR && d < A.road + B.road + 4 && i - last > 10) {
                        out.push_back({"Road through a tunnel roof", "A road passes over this tunnel lower than its roof: raise it to at least " +
                                       std::to_string((int)TUNNEL_CLEAR) + " above the tunnel's road.", std::to_string((int)dy) + " above", A.c[i], 1});
                        last = i;
                    }
                }
        }
    }
    // hazards: on a road? can the racing line pass beside them (trackroads._steer)?
    if (!N.R.empty() && N.R[0].race && N.R[0].closed && !N.R[0].tb.empty()) {   // a branch moved the start onto a banked stretch
        const RoadN& A = N.R[0]; const int k0 = (int)std::lround(gate_fractions(N)[0] * A.n) % A.n; int worst = -1;
        for (int i = 0; i < A.n; i++) {
            const float ahead = std::fmod(A.arc[i] - A.arc[k0] + A.length, A.length);
            if (ahead > GRID_AHEAD && A.length - ahead > GRID_BACK) continue;
            if (std::fabs(A.tb[i]) > 0.05f && (worst < 0 || std::fabs(A.tb[i]) > std::fabs(A.tb[worst]))) worst = i;
        }
        if (worst >= 0) out.push_back({"Banked start grid", "The start moved here (a branch goes round its usual place) and the road is banked: racers would start on the tilt. Make the points here flat (Bank 0).",
                                       road_name(A.index), A.c[worst], 1});
    }
    for (int k = 0; k < (int)t.hazards.size(); k++) {
        const Hazard& h = t.hazards[k];
        const float r = std::clamp(h.radius, HAZ_MIN, HAZ_MAX);
        std::vector<Hit> hits; N.surface(h.x, h.z, 0, hits);
        bool on = false; for (auto& x : hits) on |= x.road;
        const char* what = h.kind ? "Spin patch" : "Pit";
        if (!on) { out.push_back({"Hazard off the road", "Put pits and spin patches on a road (this one is left out).", std::string(what) + " " + std::to_string(k + 1), V3{h.x, h.y, h.z}, 1}); continue; }
        if (h.kind == 0 && !N.R.empty() && N.R[0].race) {       // on the start grid (trackroads.on_grid)
            const RoadN& A = N.R[0]; const int k0 = (int)std::lround(gate_fractions(N)[0] * A.n) % A.n; bool grid = false;
            for (int i = 0; i < A.n && !grid; i++) {
                float ahead = std::fmod(A.arc[i] - A.arc[k0] + A.length, A.length);
                if (ahead > 10 && A.length - ahead > 100) continue;
                grid = std::hypot(A.c[i].x - h.x, A.c[i].z - h.z) < std::max(A.vg[i][0], A.vg[i][1]) + r && std::fabs(A.c[i].y - h.y) < BRIDGE_CLEAR;
            }
            if (grid) { out.push_back({"Pit on the start grid", "A racer would start over the hole (the race cannot start). Move the pit away from the start line (100 behind it to 10 past it).",
                                       "Pit " + std::to_string(k + 1), V3{h.x, h.y, h.z}, 2}); continue; }
        }
        bool blocked = false;
        for (const RoadN& A : N.R) { if (A.hidden) continue;
            int k0 = -1; float bd = 1e30f;
            for (int i = 0; i < A.n; i++) { float d = std::hypot(A.c[i].x - h.x, A.c[i].z - h.z); if (d < r + std::max(A.rd[i][0], A.rd[i][1]) + 2 && std::fabs(A.c[i].y - h.y) < BRIDGE_CLEAR && d < bd) { bd = d; k0 = i; } }
            if (k0 < 0) continue;
            float o = (h.x - A.c[k0].x) * A.L[k0].x + (h.z - A.c[k0].z) * A.L[k0].z;
            float w1 = o > 0 ? o - (r + STEER_GAP) : o + r + STEER_GAP, w2 = o > 0 ? o + r + STEER_GAP : o - (r + STEER_GAP);
            auto fits = [&](float w) { return std::fabs(w) <= (w < 0 ? A.rd[k0][1] : A.rd[k0][0]) - 3.0f; };
            if (!fits(w1) && !fits(w2)) blocked = true;
        }
        if (blocked) out.push_back({"AI may hit this hazard", "The road is too narrow for the racing line to pass beside it: the AI may drive into it. Make it smaller or move it to a side.", std::string(what) + " " + std::to_string(k + 1), V3{h.x, h.y, h.z}, 1});
        else out.push_back({h.kind ? "Spin patch" : "Pit", h.kind ? "Racers who touch it spin out; the racing line passes beside it." :
                            "A hole in the road: racers who fall in respawn before it; the racing line passes beside it.", std::string(what) + " " + std::to_string(k + 1), V3{h.x, h.y, h.z}, 0});
    }
    // zones: deadly ones on the start grid (left out), on a road too wide to pass (trackroads._steer_zones), notes
    for (int k = 0; k < (int)t.zones.size(); k++) {
        const Zone& z = t.zones[k]; const ZoneG g = zone_frame(z);
        static const char* NAMES[3] = {"Respawn zone", "Lava", "Water"};
        const std::string place = std::string(NAMES[std::clamp(z.kind, 0, 2)]) + " " + std::to_string(k + 1);
        const V3 at{z.x, z.y, z.z};
        bool grid = false, touch = false, blocked = false;
        if (zone_lethal(z) && !N.R.empty() && N.R[0].race) {
            const RoadN& A = N.R[0]; const int k0 = (int)std::lround(gate_fractions(N)[0] * A.n) % A.n;
            for (int i = 0; i < A.n && !grid; i++) {
                float ahead = std::fmod(A.arc[i] - A.arc[k0] + A.length, A.length);
                if (ahead > 10 && A.length - ahead > 100) continue;
                grid = zone_touches(z, A.c[i].y) && zone_inside(g, A.c[i].x, A.c[i].z, std::max(A.vg[i][0], A.vg[i][1]));
            }
        }
        if (grid) { out.push_back({"Deadly zone on the start grid", "Racers would start inside it (the race cannot start): it is left out. Move it away from the start line (100 behind it to 10 past it).", place, at, 2}); continue; }
        if (zone_lethal(z))
            for (const RoadN& A : N.R) if (!A.hidden)
                for (int i = 0; i < A.n && !blocked; i++) {
                    const V3& c = A.c[i]; const V3& L = A.L[i];
                    if (!zone_touches(z, c.y) || !zone_inside(g, c.x, c.z, std::max(A.rd[i][0], A.rd[i][1]) + STEER_GAP)) continue;
                    const float lo = -(A.rd[i][1] - 3.0f), hi = A.rd[i][0] - 3.0f;
                    std::vector<int> bad;
                    for (int o = (int)std::floor(lo - STEER_GAP); o <= (int)std::ceil(hi + STEER_GAP); o++)
                        for (float s : {-3.0f, 0.0f, 3.0f})
                            if (zone_inside(g, c.x + L.x * o + L.z * s, c.z + L.z * o - L.x * s, ZONE_MARGIN)) { bad.push_back(o); break; }
                    if (bad.empty()) continue;
                    touch = true;
                    bool ok = false;
                    for (int o = (int)std::ceil(lo); o <= (int)std::floor(hi) && !ok; o++) {
                        bool clear = true; for (int b : bad) if (std::abs(o - b) < STEER_GAP) { clear = false; break; }
                        ok = clear;
                    }
                    blocked = !ok;
                }
        bool through = false; V3 through_at{};            // (a racing line that is no road: on the ground, through the zone)
        if (zone_lethal(z))
            for (const RoadN& A : N.R) if (A.hidden && A.race)
                for (int i = 0; i < A.n && !through; i++)
                    if (zone_touches(z, A.c[i].y) && zone_inside(g, A.c[i].x, A.c[i].z)) { through = true; through_at = A.c[i]; }
        if (through) { out.push_back({"The racing line goes through this zone", z.kind == 2 && z.fill ?
                                      "The racing line crosses water that is deeper than its respawn depth: racers (and the AI) following it respawn there. Raise the ground there, lower the water's surface, or let racers go deeper before they respawn." :
                                      "Racers (and the AI) following the racing line respawn there. Move the zone, or lead the racing line past it: draw the racing line by hand (AI tool), or place checkpoints.", place, through_at, 1}); continue; }
        if (blocked) { out.push_back({"AI drives into this zone", z.kind == 0 ? "It covers the road too far across for the racing line to pass beside it: racers (and the AI) driving there respawn. Make it narrower or move it to a side." :
                                      "It covers the road too far across for the racing line to pass beside it: racers (and the AI) driving there respawn. Make it narrower, move it to a side, or put the road over it (a bridge).", place, at, 1}); continue; }
        char sz[64]; snprintf(sz, sizeof sz, "%d x %d%s", (int)std::lround(2 * g.w), (int)std::lround(2 * g.d), z.round ? " round" : "");
        if (z.kind == 0) out.push_back({"Respawn zone", touch ? "Racers who enter this invisible box go back to the racing line. It reaches onto a road: the racing line keeps clear of it, but racers wander a few units off the line." :
                                        "Racers who enter this invisible box go back to the racing line (under a jump, off a ledge...).", place + ", " + sz, at, 0});
        else if (z.kind == 1) out.push_back({"Lava", touch ? "Racers who touch it respawn. It reaches onto a road: the racing line keeps clear of it." : "Racers who fall in respawn (no floor under it).", place + ", " + sz, at, 0});
        else if (z.fill) out.push_back({"Water level", z.deep ? "Water lies where the ground inside it is lower than its surface. Racers drive through it on the ground and respawn where it is deeper than " +
                                        std::to_string((int)std::lround(z.depth)) + "." :
                                        "Water lies where the ground inside it is lower than its surface. Racers drive through it on the ground (the game's water drag is gentle).", place + ", " + sz, at, 0});
        else if (z.deep) out.push_back({"Deep water", "Racers who fall in sink and respawn (no floor under it).", place + ", " + sz, at, 0});
        else out.push_back({"Water", "Slows racers whose middle is under its surface (the game's water drag is gentle: shallow water over a road barely slows them). Its floor is " +
                            std::to_string((int)std::lround(z.depth)) + " under the surface, except where a road runs through it.", place + ", " + sz, at, 0});
    }
    int nbox = 0;
    for (int k = 0; k < (int)t.objects.size(); k++) {
        const Obj& o = t.objects[k];
        nbox += o.type == "row" ? o.count : (o.type == "item" || o.type == "potion") ? 1 : 0;
        if ((o.type == "knight" || o.type == "creature") && !fixed_creature(o)) {   // creatures walk on collision: the ground has none yet (Phase 3)
            bool off = false; std::vector<Hit> hits;
            for (auto& pt : o.path) { N.surface(pt.first, pt.second, 0, hits); off |= hits.empty(); }
            N.surface(o.x, o.z, 0, hits); off |= hits.empty();
            if (off) out.push_back({"Knight off the track", "A knight walks only on roads, verges and rooms: the ground beyond the walls cannot hold it yet. "
                                    "Keep its square and its path points inside the walls.", "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
        }
        if (o.type == "piece" && piece_kind_of(o.kind) == PIECE_LOOP) {   // (trackroads._steer_loops: the racing line through it)
            const RoadN* best = nullptr; int bk = 0; float bd = 1e30f;
            for (const RoadN& A : N.R) if (!A.hidden)
                for (int i = 0; i < A.n; i++) {
                    const float d = std::hypot(A.c[i].x - o.x, A.c[i].z - o.z);
                    if (d < std::max(A.rd[i][0], A.rd[i][1]) + 2 && d < bd) { bd = d; best = &A; bk = i; }
                }
            const float yr = o.yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr);
            if (!best) out.push_back({"Loop off the road", "The racing line goes through a loop only when its way in (the circle) is on a road: the AI racers drive past this one. Put its way in on a road.",
                                      "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
            else if (best->L[bk].z * fx - best->L[bk].x * fz < 0.5f)
                out.push_back({"Loop facing across the road", "Turn the loop to face the way the racers drive (Facing): as it is, the racers would drive into it backwards.",
                               "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
            else {
                bool pad = false;                         // a speed pad on its way in, up to 60 before it
                for (const Obj& b : t.objects) {
                    const float dx = b.x - o.x, dz = b.z - o.z, s = dx * fx + dz * fz, w = dx * fz - dz * fx;
                    pad |= b.type == "boost" && s < 0 && s > -60 && std::fabs(w) < o.pw;
                }
                if (!pad) out.push_back({"Loop without a speed pad", "Karts need speed to get round a loop: put a speed pad (Gameplay) 30-40 before its way in.",
                                         "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
            }
        }
        if (o.type == "counter") {
            bool in = false; const std::string r = "o" + std::to_string(o.mid);
            for (const Link& L : t.links) in |= o.mid >= 0 && L.to == r;
            if (!in) out.push_back({"Counter counts nothing", "Link something to its \"count up\" (Logic nodes, Gameplay tool), e.g. breakables' \"smashed\".",
                                    "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
        }
        if (o.type == "timer") {                         // (trackbuild: a timer that works nothing is left out)
            bool any = false;
            for (const Obj& m : t.objects) if (lever_works(m)) for (int id : o.opens) any |= id == m.mid;
            for (const Hazard& h : t.hazards) if (h.kind && h.mid >= 0) for (int id : o.opens) any |= id == h.mid;
            for (const Link& L : t.links) any |= o.mid >= 0 && (L.from == "o" + std::to_string(o.mid) || L.to == "o" + std::to_string(o.mid));
            if (!any) out.push_back({"Timer works nothing", "Pick the gates, trapdoors, pads or spin patches this timer works (its settings, Gameplay tool).",
                                     "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
        }
        if (o.type == "lever") {                         // (trackbuild: a lever that opens nothing is left out)
            bool any = false;
            for (const Obj& m : t.objects) if (lever_works(m)) for (int id : o.opens) any |= id == m.mid;
            for (const Hazard& h : t.hazards) if (h.kind && h.mid >= 0) for (int id : o.opens) any |= id == h.mid;
            for (const Link& L : t.links) any |= o.mid >= 0 && (L.from == "o" + std::to_string(o.mid) || L.to == "o" + std::to_string(o.mid));
            if (!any) out.push_back({"Lever opens nothing", "Pick the gates, trapdoors, pads or spin patches this lever works (its settings, Gameplay tool).",
                                     "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
            std::vector<Hit> hits; N.surface(o.x, o.z, 0, hits); bool road = false; for (auto& h : hits) road |= h.road;
            if (!road) out.push_back({"Lever off the road", "A racer pulls a lever by driving into its zone (the orange box): put it on a road.",
                                      "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
        }
        if (o.type == "mover" && o.kind == "floodgate" && !o.start_open) {   // a closed gate on a road that no lever opens
            bool lev = false;
            for (const Obj& l : t.objects) if (l.type == "lever" || l.type == "breakable" || l.type == "timer") for (int id : l.opens) lev |= id == o.mid;
            for (const Link& L : t.links) lev |= L.to == "o" + std::to_string(o.mid) && (L.in == "open" || L.in == "flip");
            std::vector<Hit> hits; N.surface(o.x, o.z, 0, hits); bool road = false; for (auto& h : hits) road |= h.road;
            if (road && !lev) out.push_back({"Gate shut for good", "No lever opens this gate: the racers who drive this way stop at it. Add a lever before it, "
                                             "or tick Open at the start.", "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
        }
        if (o.type == "launch") {
            std::vector<Hit> hits; N.surface(o.tx, o.tz, 0, hits);
            if (hits.empty()) out.push_back({"Launch target off the road", "This launch pad throws the racers where there is no road: drag its purple target onto a road.",
                                             "object " + std::to_string(k + 1), V3{o.tx, o.ty, o.tz}, 1});
            for (const auto& L : o.lands) {
                std::vector<Hit> h2; N.surface(L[0], L[2], 0, h2);
                if (h2.empty() && L[3] > 0) out.push_back({"Launch target off the road", "One of this launch pad's landing spots is where there is no road: drag it onto a road.",
                                                "object " + std::to_string(k + 1), V3{L[0], L[1], L[2]}, 1});
            }
        }
    }
    for (const Link& L : t.links) {                      // the Logic nodes' links: both ends still there (trackbuild leaves others out)
        auto there = [&](const std::string& r) {
            if (r == "race") return true;
            if (r.size() < 2 || (r[0] != 'o' && r[0] != 'h')) return false;
            const int id = atoi(r.c_str() + 1);
            if (r[0] == 'o') { for (const Obj& o : t.objects) if (o.mid == id) return true; }
            else for (const Hazard& h : t.hazards) if (h.mid == id) return true;
            return false;
        };
        if (!there(L.from) || !there(L.to)) out.push_back({"Link to nothing", "A thing this link joined was deleted: remove the link (Logic nodes, Gameplay tool).",
                                                           L.from + " " + L.out + " -> " + L.to + " " + L.in, V3{0, 0, 0}, 1});
    }
    {   int on_road = 0, first = -1;                      // houses and plants on a road / verge / room
        for (int k = 0; k < (int)t.objects.size(); k++) {
            const Obj& o = t.objects[k];
            std::vector<Hit> hits;
            if (o.type == "house") {
                const float yr = o.yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr);
                bool hit = false;
                for (int q = 0; q < 5 && !hit; q++) {
                    const float a = q == 4 ? 0 : (q & 1 ? 0.5f : -0.5f) * o.hw, b = q == 4 ? 0 : (q & 2 ? 0.5f : -0.5f) * o.hd;
                    N.surface(o.x + fz * a + fx * b, o.z - fx * a + fz * b, 0, hits); hit = !hits.empty();
                }
                if (hit) out.push_back({"House on a road", "Its walls are solid: it blocks the road there. Move it beside the road.",
                                        "object " + std::to_string(k + 1), V3{o.x, o.y, o.z}, 1});
            }
            if (o.type == "plant") {
                const PlantInfo* pi = plant_info(o.level, o.atomic);
                N.surface(o.x, o.z, 0, hits);
                if (!hits.empty() && pi && pi->h > 5) { on_road++; if (first < 0) first = k; }
            }
        }
        if (on_road) out.push_back({"Plants on a road", std::to_string(on_road) + " tree(s) or bush(es) stand on a road, a verge or in a room. "
                                    "They are not solid: the racers drive through them.", "object " + std::to_string(first + 1),
                                    V3{t.objects[first].x, t.objects[first].y, t.objects[first].z}, 1});
    }
    if (!t.auto_items && nbox == 0) out.push_back({"No item boxes", "The automatic item rows are off and no item boxes are placed: nobody gets items.", "", V3{}, 1});
    for (auto& rm : N.rooms) {
        int open = 0; for (auto& w : rm.walls) open += w.size() != 1 || w[0].first > 0.001f || w[0].second < 0.999f;
        out.push_back({"Room", "An open room: walled round its edge, open where roads come in (they join it as roads join each other).",
                       std::to_string((int)rm.radius) + (rm.sides == 8 ? " octagon" : " round") + ", " + std::to_string(open) + " sides opened", V3{rm.x, rm.y, rm.z}, 0});
    }
    // the other roads: on the racing line (both ends on it), or off it
    auto br = N.branches();
    for (int a = 1; a < (int)N.R.size(); a++) {
        const RoadN& A = N.R[a];
        if (A.hidden) continue;
        bool on = false; for (auto& b : br) on |= b.r == a;
        if (on) out.push_back({"Another route", "Both ends of this road join the race: the racing line takes it too (racers who fall off here respawn on it). How often the AI racers take it: 'AI racers take this way' (Road, left; the export log says the odds).",
                               road_name(A.index), A.c[A.n / 2], 0});
        else out.push_back({"Off the racing line", "Racers can drive this road, but it is not on the racing line: racers who fall off here respawn on the race route. "
                            "Join both ends of an open road to the race route to make it a shortcut or another route.", road_name(A.index), A.c[A.n / 2], 0});
        if (!A.caps.empty()) out.push_back({"Dead end", "An end of this road joins nothing: a wall closes it.", road_name(A.index), A.c[A.caps[0]], 0});
    }
    for (const RoadN& A : N.R) { if (A.hidden) continue;                 // open edges (off-road): a note per road
        int nopen = 0, first = -1;
        for (int i = 0; i < A.segs; i++) if (!A.open.empty() && A.open[i] && !A.gap[i]) { nopen++; if (first < 0) first = i; }
        if (!nopen) continue;
        char pm[32]; snprintf(pm, sizeof pm, "%.0f", std::clamp(t.play_margin, PLAY_MARGIN_MIN, PLAY_MARGIN_MAX));
        static const char* EDGE[4] = {"an invisible wall stops them there", "a fence stops them there", "rocks stop them there",
                                      "past it there is nothing to drive on: they fall and respawn"};
        const std::string where = !t.ground_auto ? std::string("on the ground placed there (Ground tool, Place); its edge: ") + EDGE[std::clamp(t.edge_style, 0, 3)]
                                                 : std::string("on the ground out to the play area's edge, ") + pm + " past the road: " + EDGE[std::clamp(t.edge_style, 0, 3)];
        out.push_back({"Open edges", "No walls here: racers can leave the road and drive " + where + " (Ground tool, Edge of the ground). "
                       "The ground drives as its surface (Ground tool, Ground Surface: grass is slower)."
                       + std::string(t.ground_auto && t.ground == 0 ? " The hills and grass are on for it." : ""),
                       road_name(A.index) + ", " + std::to_string((int)(100.0f * nopen / std::max(1, A.segs))) + "% open", A.c[first], 0});
    }
    {   // Auto Populate's houses and plants on the drivable ground (populated before a road was opened): it now keeps them off
        const PlayArea P = play_area(N, t.play_margin);
        int nh = 0, np = 0; V3 at{};
        if (!P.empty())
            for (const Obj& o : t.objects)
                if (o.autop && (o.type == "house" || o.type == "plant") && P.in(o.x, o.z)) { (o.type == "house" ? nh : np)++; if (nh + np == 1) at = V3{o.x, o.y, o.z}; }
        if (nh + np)
            out.push_back({"Scenery on the ground", "Auto Populate put these houses and plants where racers can now drive (plants have no collision: "
                           "racers drive through them). Auto Populate again to keep them off the drivable ground; ones you placed or moved stay.",
                           std::to_string(nh) + " houses, " + std::to_string(np) + " plants", at, 0});
    }
    auto g = gate_fractions(N);
    const char* names[3] = {"start", "checkpoint 2", "checkpoint 3"};
    const float def[3] = {0.08f, 0.08f + 1 / 3.0f, 0.08f + 2 / 3.0f};
    bool own_fin = false, own_cp = false;
    for (const Obj& o : t.objects) { own_fin |= o.type == "finish"; own_cp |= o.type == "checkpoint"; }
    for (int k = 0; k < 3; k++)
        if (std::fabs(g[k] - def[k]) > 1e-4f && !(k == 0 ? own_fin : own_cp))
            out.push_back({"Checkpoint moved", "Another route goes round this part of the race route (or forks off just after it: the AI picks its way at a checkpoint), so the checkpoint moved past where the two ways meet again.",
                           names[k], Rr.c[std::min(Rr.n - 1, (int)std::lround(g[k] * Rr.n) % Rr.n)], 0});
    std::stable_sort(out.begin(), out.end(), [](const Issue& a, const Issue& b) { return a.level > b.level; });
    return out;
}
