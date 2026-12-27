/* THE SNC TOOL, BUILT IN (overlay.cpp is its panel; user 2026-11-22). The Dolphin tool (shrek_collision_tools:
   snc_viewer.py, dlbuild.py, wallview.py) read the game's RAM from outside and injected PowerPC code + GX display
   lists; here the port reads the RAM itself and draws with its own renderer.

   COLLISION TINT (dlbuild.py): the loaded track's collision mesh - world [0x803EDA74], mesh = world +0x0C: polygons
   at +0x44 (bytes +0x48: {normal xyz, ?, material +0x10, corner count +0x14, corner pointers}), corners at +0x38
   (count +0x3C, 16 bytes each). Every polygon is drawn on its collision plane (the stored normal through its first
   corner), coloured by slope (SLOPES), material (PALETTE) or speed (the surface table at 0x803B24F0: friction,
   resistance -> top speed); invisible walls (material 1) magenta; black outlines lifted LINE_EPS off the surface.
   WALL WARNINGS: broken polygons (an edge shorter than 0.005: no collision at all) yellow stripes; concave polygons
   (the game collides only inside every edge line, the convex core) cyan stripes on the part without collision and a
   cyan line around the core; thin walls (faces back to back closer than 0.25 that overlap by 3+ units both ways:
   the racer is pulled into them) orange stripes.
   DRAWN at the end of the race camera's 3D pass (hook 0x801051DC RwCameraEndUpdate -> a BP 0x75 marker in the GX
   stream -> gfx_gl.c gfx_tool_draw), with the inverse of the camera frame's world matrix (camera +0x20 is not
   world -> view) and the game's own projection registers; by default over everything (own depth: the collision shows through the scenery, as the old tool did).
   Only chunks (120 x 120 units) within Radius of the camera. */
#include "tool_int.h"
#include "colcheck.h"
#ifndef SNC_TOOL_DLL
#include "nmodel.h"                                       /* (round 3 #47: Show the physics) */
#endif

#include <stddef.h>

/* ---- settings (snc_tool.txt next to the exe): everything off until switched on in the panel ---- */
#ifdef SNC_TOOL_DLL
/* the drop-in tool (toolapi.h): g_tool is the game program's; its defaults are set by snc_tool_init */
static const ToolSettings TOOL_DEFAULTS = {.tint = TINT_OFF, .outlines = true, .radius = 300, .xray = true, .stacking = true,
                       .objects = OBJ_RACERS, .rate = 10, .game_ui = true, .boost_fov = true, .bump_shake = true,
                       .photo_speed = 20, .photo_turn = 90, .photo_smooth = 50, .photo_follow_smooth = 25,
                       .photo_aim_up = 1.5f, .photo_inv_y = true, .photo_far = true};   /* (up / down: user 2026-11-23) */
void tool_set_defaults(void) { g_tool = TOOL_DEFAULTS; }
#else
ToolSettings g_tool = {.tint = TINT_OFF, .outlines = true, .radius = 300, .xray = true, .stacking = true,
                       .objects = OBJ_RACERS, .rate = 10, .game_ui = true, .boost_fov = true, .bump_shake = true,
                       .photo_speed = 20, .photo_turn = 90, .photo_smooth = 50, .photo_follow_smooth = 25,
                       .photo_aim_up = 1.5f, .photo_inv_y = true, .photo_far = true};
#endif
const float TOOL_DIST[TOOL_NDIST] = {1.0f, 1.5f, 2.0f, 3.0f, 5.0f, 0.0f};
static u32 g_photo_at;
static int g_resp_green, g_resp_red;                     /* (tests: the Respawn tint's counts, SNC_TOOLLOG) */
static const char* SETTINGS = "snc_tool.txt";            /* SNC_TOOLCFG=<file> (tests) */
typedef struct { const char* name; char t; size_t off; bool saved; } SetDef;   /* t: b bool, i int, f float */
#define SP(d) ((void*)((char*)&g_tool + (d).off))                /* (offsets: g_tool may be the program's) */
#define SB(n, f) {n, 'b', offsetof(ToolSettings, f), true}
#define SI(n, f) {n, 'i', offsetof(ToolSettings, f), true}
#define SC(n, f) {n, 'b', offsetof(ToolSettings, f), false}                      /* cheats: read (tests), never saved */
#define SF(n, f) {n, 'f', offsetof(ToolSettings, f), true}
static const SetDef SETDEFS[] = {
    SI("tint", tint), SB("outlines", outlines), SI("radius", radius), SB("xray", xray), SB("stacking", stacking),
    SI("objects", objects), SB("broken", broken), SB("holes", holes), SB("thin", thin),
    SB("checkpoints", checkpoints), SB("cp_top", cp_top), SB("resp_x", resp_x), SB("boosts", boosts),
    SB("trig_cam", trig_cam), SB("trig_death", trig_death), SB("trig_damage", trig_damage),
    SB("trig_other", trig_other), SB("trig_links", trig_links), SB("trig_off", trig_off), SB("ents", ents),
    SB("ent_paths", ent_paths), SB("ent_aggro", ent_aggro), SI("rate", rate), SB("springs", springs), SB("body", body),
    SB("hud_coords", hud_coords), SB("hud_speed", hud_speed), SB("hud_boost", hud_boost), SB("hud_splits", hud_splits),
    SC("game_ui", game_ui), SB("boost_fov", boost_fov), SB("bump_shake", bump_shake), SB("wholemap", wholemap),
    SB("void_fill", void_fill), SI("drawdist", drawdist), SB("monkey", monkey), SB("mswap", mswap),
    SC("freefly", freefly), SC("noclip", noclip), SC("endless", fd_endless),
    SC("photo", photo), SC("photo_drive", photo_drive), SC("photo_lookat", photo_lookat),
    SC("photo_follow", photo_follow), SI("photo_speed", photo_speed), SI("photo_turn", photo_turn),
    SI("photo_smooth", photo_smooth), SI("photo_follow_smooth", photo_follow_smooth), SC("photo_follow_turn", photo_follow_turn),
    SB("photo_inv_x", photo_inv_x), SB("photo_inv_y", photo_inv_y), SF("photo_aim_up", photo_aim_up),
    SF("photo_aim_fwd", photo_aim_fwd), SB("photo_far", photo_far),
};
static void settings_load(void) {
    if (getenv("SNC_TOOLCFG")) SETTINGS = getenv("SNC_TOOLCFG");
    FILE* f = fopen(SETTINGS, "r");
    if (!f) return;
    char k[64]; float v;
    while (fscanf(f, "%63s %f", k, &v) == 2) {
        if (!strcmp(k, "photo_at")) { g_photo_at = (u32)v; continue; }          /* tests: photo mode at that game frame */
        /* Game UI off (hides the game's 2D drawing, for photos) is for this session only: saved, it came back at the
           next start and hid the health-and-safety screen and its prompt - the game looked frozen (2026-11-24).
           Older files may still have the line: read only from a test config (SNC_TOOLCFG). */
        if (!strcmp(k, "game_ui") && !getenv("SNC_TOOLCFG")) continue;
        for (size_t i = 0; i < sizeof SETDEFS / sizeof SETDEFS[0]; i++)
            if (!strcmp(k, SETDEFS[i].name)) {
                if (SETDEFS[i].t == 'b') *(bool*)SP(SETDEFS[i]) = v != 0;
                else if (SETDEFS[i].t == 'f') *(float*)SP(SETDEFS[i]) = v;
                else *(int*)SP(SETDEFS[i]) = (int)v;
            }
    }
    fclose(f);
    if (g_tool.tint < 0 || g_tool.tint > TINT_OFF) g_tool.tint = TINT_OFF;
    if (g_tool.drawdist < 0 || g_tool.drawdist >= TOOL_NDIST) g_tool.drawdist = 0;
    if (g_tool.rate != 30 && g_tool.rate != 60) g_tool.rate = 10;
    if (g_tool.photo_speed < 1 || g_tool.photo_speed > 200) g_tool.photo_speed = 20;
    if (g_tool.photo_turn < 10 || g_tool.photo_turn > 360) g_tool.photo_turn = 90;
    if (g_tool.photo_smooth < 0 || g_tool.photo_smooth > 95) g_tool.photo_smooth = 50;
    if (g_tool.photo_follow_smooth < 0 || g_tool.photo_follow_smooth > 100) g_tool.photo_follow_smooth = 25;
    if (!(g_tool.photo_aim_up >= -5 && g_tool.photo_aim_up <= 15)) g_tool.photo_aim_up = 1.5f;
    if (!(g_tool.photo_aim_fwd >= -15 && g_tool.photo_aim_fwd <= 15)) g_tool.photo_aim_fwd = 0;
}
static void settings_save(void) {
    FILE* f = fopen(SETTINGS, "w");
    if (!f) return;
    for (size_t i = 0; i < sizeof SETDEFS / sizeof SETDEFS[0]; i++)
        if (SETDEFS[i].saved) {
            if (SETDEFS[i].t == 'f') fprintf(f, "%s %g\n", SETDEFS[i].name, *(float*)SP(SETDEFS[i]));
            else fprintf(f, "%s %d\n", SETDEFS[i].name, SETDEFS[i].t == 'b' ? (int)*(bool*)SP(SETDEFS[i]) : *(int*)SP(SETDEFS[i]));
        }
    fclose(f);
}

/* ---- the mesh ---- */
typedef CcPoly Poly;                                      /* (colcheck.h: the checks shared with the level editor) */
static Poly* g_poly;
static int g_npoly;
static u32 g_mesh_key, g_seen_key;
static u64 g_seen_at;
static char g_status[160] = "no track";

static bool read_mesh(void) {
    u32 world = r32(0x803EDA74u);
    if (!ok(world, 0x10)) return false;
    u32 mesh = r32(world + 0x0C);
    if (!ok(mesh, 0x50)) return false;
    u32 pp = r32(mesh + 0x44), pb = r32(mesh + 0x48), vbase = r32(mesh + 0x38), nv = r32(mesh + 0x3C);
    if (!(pb > 0 && pb < 0x1000000) || !(nv > 0 && nv < 0x100000) || !ok(pp, pb) || !ok(vbase, nv * 16)) return false;
    int cap = (int)(pb / 0x1C) + 1, n = 0;
    Poly* ps = (Poly*)malloc(sizeof(Poly) * (size_t)cap);
    u32 i = 0;
    while (i + 0x18 <= pb && n < cap) {
        Poly* p = &ps[n];
        for (int k = 0; k < 3; k++) p->n[k] = rf(pp + i + 4 * k);
        p->mat = r32(pp + i + 0x10);
        u32 k = r32(pp + i + 0x14);
        if (k == 0 || k > 16 || i + 0x18 + 4 * k > pb) break;
        p->k = (int)k;
        for (u32 j = 0; j < k; j++) {
            u32 a = r32(pp + i + 0x18 + 4 * j);
            p->ptr[j] = a;
            if (!ok(a, 12)) { free(ps); return false; }
            for (int c = 0; c < 3; c++) p->c[j][c] = rf(a + 4 * c);
        }
        n++;
        i += 0x18 + 4 * k;
    }
    if (i != pb) { free(ps); return false; }                   /* stopped early: still loading */
    free(g_poly);
    g_poly = ps; g_npoly = n;
    return true;
}

/* ---- the checks and their colours: colcheck.c (shared with the level editor) ---- */
_Static_assert(sizeof(CcVtx) == sizeof(ToolVtx), "CcVtx = ToolVtx");

static float g_fric[64], g_res[64];
static int g_nmat;
static void read_speed_table(void) {
    g_nmat = 0;
    for (int i = 0; i < 64; i++) {
        u32 e = 0x803B24F0u + 0x30u * (u32)i;
        const u8* nm = g_m.cpu->ram + (e - 0x80000000u);
        if (!nm[0] || nm[0] > 0x7E) break;
        g_fric[i] = rf(e + 32); g_res[i] = rf(e + 40);
        g_nmat = i + 1;
    }
}

/* ---- the geometry the renderer draws (gfx_gl.c gfx_tool_draw) ---- */
static ToolGeom g_geom;
static u32 g_thin_pairs, g_thin_pieces;

/* everything into chunk order: fill / lines of chunk c are contiguous */
static void build(void) {
    read_speed_table();
    /* chunks by the polygon centre (XZ) */
    typedef struct { int cx, cz, i; } Key;
    Key* keys = malloc(sizeof(Key) * (size_t)g_npoly);
    for (int i = 0; i < g_npoly; i++) {
        const CcPoly* p = &g_poly[i];
        float x = 0, z = 0; for (int j = 0; j < p->k; j++) { x += p->c[j][0]; z += p->c[j][2]; }
        keys[i].cx = (int)floorf(x / p->k / CC_CHUNK); keys[i].cz = (int)floorf(z / p->k / CC_CHUNK); keys[i].i = i;
    }
    for (int i = 1; i < g_npoly; i++) {                           /* insertion sort by chunk (stable) */
        Key v = keys[i]; int j = i - 1;
        while (j >= 0 && (keys[j].cx > v.cx || (keys[j].cx == v.cx && keys[j].cz > v.cz))) { keys[j + 1] = keys[j]; j--; }
        keys[j + 1] = v;
    }
    CcBuf fill = {0}, lines = {0}, warn = {0}, wline = {0};
    u32 nconc = 0;
    free(g_geom.chunks);
    g_geom.chunks = NULL; g_geom.nchunks = 0;
    int capc = 0;
    g_resp_green = g_resp_red = 0;
    for (int s = 0; s < g_npoly;) {
        int e = s;
        while (e < g_npoly && keys[e].cx == keys[s].cx && keys[e].cz == keys[s].cz) e++;
        if (g_geom.nchunks == (u32)capc) { capc = capc ? capc * 2 : 256; g_geom.chunks = realloc(g_geom.chunks, sizeof(ToolChunk) * (size_t)capc); }
        ToolChunk* ch = &g_geom.chunks[g_geom.nchunks++];
        ch->f0 = fill.n; ch->l0 = lines.n; ch->w0 = warn.n; ch->wl0 = wline.n;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (int q = s; q < e; q++) {
            const CcPoly* p = &g_poly[keys[q].i];
            CcPg f, ln; f.n = ln.n = p->k;
            for (int j = 0; j < p->k; j++) {
                cc_project(p->n, p->c[0], p->c[j], 0, f.p[j]);
                cc_project(p->n, p->c[0], p->c[j], CC_LINE_EPS, ln.p[j]);
                for (int k = 0; k < 3; k++) { lo[k] = p->c[j][k] < lo[k] ? p->c[j][k] : lo[k]; hi[k] = p->c[j][k] > hi[k] ? p->c[j][k] : hi[k]; }
            }
            bool wall = p->mat == CC_WALL_MAT;
            u32 col;
            if (g_tool.tint == TINT_RESPAWN) {                     /* invisible walls hidden (as the old tool) */
                float cc[3] = {0, 0, 0};
                for (int j = 0; j < p->k; j++) for (int k = 0; k < 3; k++) cc[k] += p->c[j][k] / (float)p->k;
                col = wall ? 0 : world_resp_color(cc, p->n[1]);
                if (!wall && !col) col = CC_PAL_DEFAULT;
                if (!wall && col == cc_resp_color(true, p->n[1])) g_resp_red++; else if (!wall && col == cc_resp_color(false, p->n[1])) g_resp_green++;
            } else
                col = g_tool.tint == TINT_SLOPE ? (wall ? CC_WALL_FILL : cc_slope_color(p->n[1]))
                    : g_tool.tint == TINT_MATERIAL ? cc_mat_color(p->mat) : cc_speed_color(p->mat, g_fric, g_res, g_nmat);
            cc_fan(&fill, &f, col);
            if (!(wall && (g_tool.tint == TINT_RESPAWN || g_tool.tint == TINT_SPEED)))
                for (int j = 0; j < p->k; j++) cc_line(&lines, ln.p[j], ln.p[(j + 1) % p->k], wall ? CC_WALL_LINE : CC_OUTLINE);
            if (g_tool.broken && cc_is_broken(p)) {
                CcPg up = f; cc_lift(&up, p->n, CC_HOLE_EPS);
                CcPg tris[CC_MAXP];
                int nt = up.n > 3 ? cc_triangulate(&up, p->n, tris, CC_MAXP) : (tris[0] = up, 1);
                for (int t = 0; t < nt; t++) cc_stripes(&warn, &tris[t], p->n, CC_WARN, CC_WARN_B, CC_STRIPE);
                for (int j = 0; j < p->k; j++) cc_line(&wline, ln.p[j], ln.p[(j + 1) % p->k], CC_WARN);
            } else if (g_tool.holes)
                nconc += cc_concave(&warn, &wline, p);
        }
        ch->fn = fill.n - ch->f0; ch->ln = lines.n - ch->l0;
        ch->c[0] = (lo[0] + hi[0]) / 2; ch->c[1] = (lo[1] + hi[1]) / 2; ch->c[2] = (lo[2] + hi[2]) / 2;
        float r2 = 0;
        for (int k = 0; k < 3; k++) { float d = (hi[k] - lo[k]) / 2; r2 += d * d; }
        ch->r = sqrtf(r2) + 1.0f;
        ch->wn = warn.n - ch->w0; ch->wln = wline.n - ch->wl0;
        s = e;
    }
    /* thin walls: pairs cross chunks - one extra 'chunk' with them, always drawn when in range of anything */
    u32 tw0 = warn.n, twl0 = wline.n;
    if (g_tool.thin) cc_thin_walls(g_poly, g_npoly, &warn, &wline, &g_thin_pairs, &g_thin_pieces);
    g_geom.thin0 = tw0; g_geom.thinn = warn.n - tw0; g_geom.thinl0 = twl0; g_geom.thinln = wline.n - twl0;
    free(keys);
    free(g_geom.fill); free(g_geom.lines); free(g_geom.warn); free(g_geom.wline);
    g_geom.fill = (ToolVtx*)fill.v; g_geom.nfill = fill.n;
    g_geom.lines = (ToolVtx*)lines.v; g_geom.nlines = lines.n;
    g_geom.warn = (ToolVtx*)warn.v; g_geom.nwarn = warn.n;
    g_geom.wline = (ToolVtx*)wline.v; g_geom.nwline = wline.n;
    g_geom.gen++;
    if (getenv("SNC_TOOLLOG")) {
        u32 nb = 0; for (int i = 0; i < g_npoly; i++) nb += cc_is_broken(&g_poly[i]);
        const char* dp = getenv("SNC_TOOLDUMP");                  /* tests: the polygons, for dlbuild.py */
        FILE* df = dp ? fopen(dp, "w") : NULL;
        if (df) {
            for (int i = 0; i < g_npoly; i++) {
                const CcPoly* p = &g_poly[i];
                fprintf(df, "%.9g %.9g %.9g %u %d", p->n[0], p->n[1], p->n[2], p->mat, p->k);
                for (int j = 0; j < p->k; j++) fprintf(df, " %.9g %.9g %.9g", p->c[j][0], p->c[j][1], p->c[j][2]);
                fputc('\n', df);
            }
            fclose(df);
        }
        fprintf(stderr, "tool: built %d polygons, %u broken, %u concave, thin pairs %u (%u pieces), warn %u tris (thin %u), fill %u tris\n", g_npoly, nb, nconc, g_thin_pairs, g_thin_pieces,
                warn.n / 3, g_geom.thinn / 3, fill.n / 3);
        if (g_tool.tint == TINT_RESPAWN) fprintf(stderr, "tool: respawn tint %d polygons green, %d red\n", g_resp_green, g_resp_red);
    }
    snprintf(g_status, sizeof g_status, "%d polygons, %u chunks (%u tint triangles, %u warning triangles)", g_npoly,
             g_geom.nchunks, fill.n / 3, warn.n / 3);
}

static bool g_dirty;
const ToolGeom* tool_geom(void) { return g_npoly ? &g_geom : NULL; }
int tool_npoly(void) { return g_npoly; }

/* GL thread, every shown frame */
void tool_tick(void) {
    static u64 last;                                              /* (from the panel and the 3D draw: once a frame) */
    u64 t0 = SDL_GetTicksNS();
    if (t0 - last < 4000000) return;
    last = t0;
    static bool loaded;
    if (!loaded) { settings_load(); loaded = true; }
    /* the track's mesh: rebuilt when it changed and has stayed the same for a second (still loading before) */
    u32 world = r32(0x803EDA74u), key = 0;
    if (ok(world, 0x10)) {
        u32 mesh = r32(world + 0x0C);
        if (ok(mesh, 0x50)) key = mesh ^ r32(mesh + 0x48) * 2654435761u ^ r32(mesh + 0x3C) * 40503u ^ r32(mesh + 0x44);
    }
    u64 now = SDL_GetTicks();
    if (key != g_seen_key) { g_seen_key = key; g_seen_at = now; }
    if (!key) {
        if (g_npoly || g_mesh_key) { g_npoly = 0; g_mesh_key = 0; snprintf(g_status, sizeof g_status, "no track"); world_reset(); }
    } else if ((key != g_mesh_key || g_dirty) && now - g_seen_at > 1000) {
        if (key != g_mesh_key) {
            if (read_mesh()) { g_mesh_key = key; world_reset(); world_setup(); }   /* (before the build: Respawn tint) */
            else g_npoly = 0;
        }
        if (g_npoly) build();
        g_dirty = false;
    }
    if (g_mesh_key) { world_tick(); hud_tick(); }
}
void tool_rebuild(void) { g_dirty = true; }

/* ---- CAMERA AND CHEATS (game thread). Ported from the Dolphin tool: noclip.py, fairy.py, wallview.py (freefly,
   spring_code, exe_body_code), snc_viewer.py body_segments. ---- */
#define PAD_PTR 0x803EDF28u                     /* [ ] + 0x20: PADStatus (buttons u16, stick x s8 +2) */
#define T_AGG 0x803445F8u                       /* kart +0x2E4: collision aggregate (+0x10 -> {count, -, -, array}) */
#define T_SPHERE 0x80344720u                    /* child: body sphere (kind +8 = 3, radius +0xC, centre +0x10) */
#define T_RAYS 0x803446D0u                      /* child: wheel rays (kind 1, count +0xC, top/bottom vec4 pairs +0x18) */
#define FF_BACK (-20.0f)
#define FF_RATE 0.15f
bool tool_net_on(void) { bool net_in_session(void); return net_in_session(); }
#define net_on tool_net_on
static bool cheats_on(void) { return !net_on(); }
static u32 g_me_kart;                           /* this frame's human kart (0: no race) */
static char g_cheat_msg[96];
static u32 g_msg_until;

/* the human player's kart (gcram.player_kart): the racer whose entity (kart +0x2EC car, car +0x2E0) is human */
u32 tool_player_kart(void) {
    u32 base = r32(RACERS_PTR);
    if (!ok(base, 0xEC)) return 0;
    u32 k0 = r32(base + 0xE8);
    if (!ok(k0, 0x980) || r32(k0 + 4) != RACER_TYPE) return 0;
    for (u32 n = 0; n < MAX_RACERS; n++) {
        u32 k = k0 + RACER_STRIDE * n;
        if (!ok(k, 0x980) || r32(k + 4) != RACER_TYPE) break;
        u32 car = r32(k + 0x2EC), ent = ok(car, 0x2E4) ? r32(car + 0x2E0) : 0;
        if (ok(ent, 0xAAC) && r32(ent + 0xAA8) == 1) return k;
    }
    return k0;
}
u32 tool_player_entity(u32 k) {
    u32 car = ok(k, 0x2F0) ? r32(k + 0x2EC) : 0, p = ok(car, 0x2E4) ? r32(car + 0x2E0) : 0;
    return ok(p, 0xB00) && r32(p) == CLASS_PLAYER && r32(p + 0xA94) < 12 ? p : 0;
}
#define player_kart tool_player_kart
#define player_entity tool_player_entity
static u32 pad_word(void) { u32 pad = r32(PAD_PTR); return ok(pad, 0x24) ? r32(pad + 0x20) : 0; }   /* buttons << 16 | stick x << 8 | y */
static void say(const char* m) { extern u32 g_game_frame; snprintf(g_cheat_msg, sizeof g_cheat_msg, "%s", m); g_msg_until = g_game_frame + 150; }

/* NOCLIP (noclip.py): the kart's collision list holds only the wheel rays ([rays, sphere], count 1), so the body
   sphere hits nothing while the wheels still ride on floors; off: [sphere, rays], count 2 */
static u32 g_nc_kart, g_nc_lst, g_nc_sphere, g_nc_rays;
static bool kart_shapes(u32 k, u32* lst, u32* arr, u32* n, u32 ch[2]) {
    u32 agg = r32(k + 0x2E4);
    if (!ok(agg, 0x14) || r32(agg + 4) != T_AGG) return false;
    *lst = r32(agg + 0x10);
    if (!ok(*lst, 0x10)) return false;
    *n = r32(*lst); *arr = r32(*lst + 0xC);
    if (*n < 1 || *n > 4 || !ok(*arr, 8)) return false;
    ch[0] = r32(*arr); ch[1] = r32(*arr + 4);
    return true;
}
static u32 shape_type(u32 c) { return ok(c, 8) ? r32(c + 4) : 0; }
static void noclip_step(bool on) {
    u32 lst, arr, n, ch[2];
    if (!on) {
        if (g_nc_kart && kart_shapes(g_nc_kart, &lst, &arr, &n, ch) && lst == g_nc_lst && n == 1 &&
            shape_type(ch[0]) == T_RAYS && shape_type(ch[1]) == T_SPHERE) {
            w32(arr, g_nc_sphere); w32(arr + 4, g_nc_rays); w32(lst, 2);
        }
        g_nc_kart = 0;
        return;
    }
    u32 k = g_me_kart;
    if (!k || !kart_shapes(k, &lst, &arr, &n, ch)) return;
    if (n == 2 && shape_type(ch[0]) == T_SPHERE && shape_type(ch[1]) == T_RAYS) {
        w32(arr, ch[1]); w32(lst, 1); w32(arr + 4, ch[0]);
        g_nc_kart = k; g_nc_lst = lst; g_nc_sphere = ch[0]; g_nc_rays = ch[1];
    } else if (n == 1 && shape_type(ch[0]) == T_RAYS && shape_type(ch[1]) == T_SPHERE && g_nc_kart != k) {
        g_nc_kart = k; g_nc_lst = lst; g_nc_sphere = ch[1]; g_nc_rays = ch[0];
    }
}

/* FREEFLY (wallview.py main code): every kart kept level (rows +0x60 right, +0x70 up, +0x80 forward from the
   flattened forward), the air timer +0x590 (respawn after ~12.8 s off the ground) held at 0, the horizontal velocity
   (+0x210 / +0x218) turned onto the heading so steering works in the air. The player's kart: R (jump) held = upward
   speed +0x214 15; A pulls the speed toward its top speed (boost top speed +0x5AC while boosting, +0x5B0 > 0, else
   the car template's m_fMaxSpeedKmH (car +0x1AC -> +0x68, +0x90) / 3.6), never down; B toward FF_BACK. In the
   physics step (hook 0x801C0C14) pitch / roll momentum is zeroed and the player's yaw comes from the stick; the chase
   camera is told the kart is grounded (hook 0x80092D6C called from 0x800461B4), else it aims along the velocity. */
static void freefly_frame(void) {
    u32 base = r32(RACERS_PTR);
    if (!ok(base, 0xEC)) return;
    u32 k0 = r32(base + 0xE8), bt = pad_word() >> 16;
    for (u32 i = 0; i < MAX_RACERS; i++) {
        u32 k = k0 + RACER_STRIDE * i;
        if (!ok(k, 0x980) || r32(k + 4) != RACER_TYPE) break;
        float fx = rf(k + 0x80), fz = rf(k + 0x88), n2 = fx * fx + fz * fz;
        if (!(n2 > 1e-6f)) continue;
        float s = 1.0f / sqrtf(n2); fx *= s; fz *= s;
        wf(k + 0x60, fz); wf(k + 0x64, 0); wf(k + 0x68, -fx);
        wf(k + 0x70, 0); wf(k + 0x74, 1); wf(k + 0x78, 0);
        wf(k + 0x80, fx); wf(k + 0x84, 0); wf(k + 0x88, fz);
        w32(k + 0x590, 0);
        float v = rf(k + 0x210) * fx + rf(k + 0x218) * fz;
        u32 b = k == g_me_kart ? bt : 0;
        if (b & 0x0100) {
            float top = 25;
            if ((s32)r32(k + 0x5B0) > 0) top = rf(k + 0x5AC);
            else {
                u32 car = r32(k + 0x2EC), st = ok(car, 0x1B0) ? r32(car + 0x1AC) : 0, tm = ok(st, 0x6C) ? r32(st + 0x68) : 0;
                if (ok(tm, 0x94)) top = rf(tm + 0x90) / 3.6f;
            }
            if (v < top) v += (top - v) * FF_RATE;
        } else if (b & 0x0200) v += (FF_BACK - v) * FF_RATE;
        wf(k + 0x210, v * fx); wf(k + 0x218, v * fz);
        if (b & 0x0020) wf(k + 0x214, 15.0f);
    }
}

/* FAIRY DUST (fairy.py): the pickup 0x80054D8C(player, box) run in the logic update (hook 0x8004BC1C, r3 = player)
   with one of the track's item boxes (EntityPickup 0x802B0120, +0xDC 1 = item box) forced to fairy dust for that
   call (+0xA0 m_bForceType 1, +0xE0 type 6); Endless: the FAIRY DUST template's (EntityStaticPickup 0x802B5710)
   m_fAmount +0x68 raised for that one call, and a new one given while racing with an empty slot (once a second). */
#define CLASS_BOX 0x802B0120u
#define CLASS_STATIC 0x802B5710u
#define PICKUP_FN 0x80054D8Cu
static u32 g_sg_item;
static u32 g_fd_box, g_fd_tmpl, g_fd_pending, g_fd_wait, g_fd_last;
static bool g_fd_inf;
static volatile int g_fd_ask;                   /* the panel's button (GL thread) */
static bool fairy_find(void) {
    if (ok(g_fd_box, 0xE4) && r32(g_fd_box) == CLASS_BOX && ok(g_fd_tmpl, 0x70) && r32(g_fd_tmpl) == CLASS_STATIC) return true;
    g_fd_box = g_fd_tmpl = 0;
    const u8* ram = g_m.cpu->ram;
    for (u32 o = 0; o + 0x100 <= SNC_GAME_RAM && (!g_fd_box || !g_fd_tmpl); o += 4) {
        if (ram[o] != 0x80 || ram[o + 1] != 0x2B) continue;
        u32 a = 0x80000000u + o, v = r32(a);
        if (!g_fd_box && v == CLASS_BOX && r32(a + 0xDC) == 1) g_fd_box = a;
        else if (!g_fd_tmpl && v == CLASS_STATIC) {
            u32 nm = r32(a + 0x6C);
            if (ok(nm, 11) && !memcmp(ram + (nm - 0x80000000u), "FAIRY DUST", 11)) g_fd_tmpl = a;
        }
    }
    return g_fd_box && g_fd_tmpl;
}
/* Endless in a TIME TRIAL (game mode [0x803B2C90] = 3; user 2026-11-23 "the pixie dust cheat doesn't work on time
   trial"): there every item box gives fairy dust, so the slot is almost never empty and the endless one (given only
   into an empty slot) never came - she kept picking up normal, short ones. While Endless is on in a time trial the
   template's amount (FAIRY DUST m_fAmount +0x68) stays at the endless value, so every pickup is endless (no computer
   racers there to share it); put back when Endless goes off or the mode changes. */
static u32 g_fd_tt_tmpl, g_fd_tt_amount;
static void fairy_timetrial(u32 p) {
    bool want = g_tool.fd_endless && p && r32(0x803B2C90u) == 3;
    if (g_fd_tt_tmpl && (!want || g_fd_tt_tmpl != g_fd_tmpl)) {           /* put the template's own amount back */
        if (ok(g_fd_tt_tmpl, 0x70) && r32(g_fd_tt_tmpl) == CLASS_STATIC) w32(g_fd_tt_tmpl + 0x68, g_fd_tt_amount);
        g_fd_tt_tmpl = 0;
    }
    if (!want) return;
    static u32 tried;                                                   /* (a whole-RAM scan: at most once a second) */
    if (!g_fd_tt_tmpl && g_game_frame - tried < 60) return;
    tried = g_game_frame;
    if (!fairy_find()) return;
    if (!g_fd_tt_tmpl) { g_fd_tt_tmpl = g_fd_tmpl; g_fd_tt_amount = r32(g_fd_tmpl + 0x68); }
    wf(g_fd_tmpl + 0x68, 100000.0f);
}
static void fairy_frame(void) {
    extern u32 g_game_frame;
    u32 p = player_entity(g_me_kart);
    fairy_timetrial(p);
    if (g_fd_pending && g_game_frame - g_fd_wait > 30) { g_fd_pending = 0; say("The game did not take it (paused?)"); }
    bool ask = g_fd_ask != 0;
    bool keep = g_tool.fd_endless && p && r32(p + 0xAA0) == 1 && r32(p + 0xAF4) == 0 && g_game_frame - g_fd_last >= 60;
    if ((!ask && !keep) || g_fd_pending) return;
    g_fd_ask = 0;
    g_fd_last = g_game_frame;
    if (!p) { say("Start a race first"); return; }
    if (!fairy_find()) { say("No item box found on this track"); return; }
    g_fd_pending = p; g_fd_inf = g_tool.fd_endless; g_fd_wait = g_game_frame;
}
u32 tool_call_guest(CPUState* c, u32 func, const u32* args, int n) {    /* (behaviours.c call_guest_saved): r3 after */
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    for (int i = 0; i < n; i++) c->gpr[3 + i] = args[i];
    void m_call_guest(CPUState* c, u32 func);
    m_call_guest(c, func);
    u32 ret = (u32)c->gpr[3];
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
    return ret;
}
static void fairy_give(CPUState* c, u32 p) {
    u32 box = g_fd_box, tm = g_fd_tmpl;
    g_fd_pending = 0;
    if (!fairy_find() || box != g_fd_box || tm != g_fd_tmpl) { say("No item box found on this track"); return; }
    u32 ofo = r32(box + 0xA0), oty = r32(box + 0xE0), oam = r32(tm + 0x68);
    w32(box + 0xA0, 1); w32(box + 0xE0, g_sg_item ? g_sg_item : 6);
    if (g_fd_inf) wf(tm + 0x68, 100000.0f);
    u32 args[4] = {p, box, 0, 0};
    tool_call_guest(c, PICKUP_FN, args, 4);
    w32(box + 0xA0, ofo); w32(box + 0xE0, oty); w32(tm + 0x68, oam);
    if (g_sg_item) { fprintf(stderr, "spgive: item %u wanted, %u held%c", g_sg_item, r32(p + 0xAF4), 10); g_sg_item = 0; return; }
    if (r32(p + 0xAF4) != 6) say("The game did not give it (holding another item?)");
    else say(g_fd_inf ? "Fairy dust given (endless)" : "Fairy dust given");
}

/* (tests) SNC_SPGIVE=<item>[,<item>...][:<every n game frames>]: this PC's racer gets the next one whenever it has none
   (single player: the game's own item box code) */
static u32 g_sg_item;
static void spgive_frame(void) {
    static u8 it[16]; static int n = -1, ev = 90, k; static u32 last; extern u32 g_game_frame;
    if (n < 0) { const char* e = getenv("SNC_SPGIVE"); n = 0; while (e && *e >= '0' && *e <= '9' && n < 16) { char* q; it[n++] = (u8)strtoul(e, &q, 10); e = q; if (*e == ',') e++; else break; } if (e && *e == ':') ev = atoi(e + 1); }
    if (!n || g_fd_pending) return;
    u32 p = player_entity(g_me_kart);
    if (!p || r32(p + 0xAA0) != 1 || r32(p + 0xAF4) != 0 || g_game_frame - last < (u32)ev || !fairy_find()) return;
    last = g_game_frame; g_sg_item = it[k++ % n]; g_fd_pending = p; g_fd_inf = false; g_fd_wait = g_game_frame;
}
static void cheats_frame(void) {
    g_me_kart = player_kart();
    spgive_frame();
    {   extern u32 g_game_frame; if (g_photo_at && g_game_frame == g_photo_at) g_tool.photo = true; }
    bool on = cheats_on();
    noclip_step(on && g_tool.noclip);
    if (on && g_tool.freefly) freefly_frame();
    if (on) fairy_frame(); else g_fd_ask = 0;
    game_frame();
    {   extern u32 g_game_frame; if (g_cheat_msg[0] && (s32)(g_game_frame - g_msg_until) > 0) g_cheat_msg[0] = 0; }
    {   static int lg = -1; extern u32 g_game_frame; if (lg < 0) lg = getenv("SNC_TOOLLOG") != NULL;
        u32 k = g_me_kart, p = player_entity(k), lst, arr, n = 0, chs[2];
        if (lg && k && g_game_frame % 60 == 0) {
            if (!kart_shapes(k, &lst, &arr, &n, chs)) n = 0;
            fprintf(stderr, "tool: frame %u kart %08X pos %.1f %.1f %.1f vel %.1f %.1f %.1f up %.2f item %u shapes %u pad %08X msg '%s' rays %.2f %.2f %.2f %.2f\n",
                    g_game_frame, k, rf(k + 0x1F0), rf(k + 0x1F4), rf(k + 0x1F8), rf(k + 0x210), rf(k + 0x214), rf(k + 0x218),
                    rf(k + 0x74), p ? r32(p + 0xAF4) : 99, n, pad_word(), g_cheat_msg, rf(k + 0x388), rf(k + 0x3E8), rf(k + 0x448), rf(k + 0x4A8));
        }
    }
}

static void tool_cam_begin(CPUState* c);
static void tool_obj_draw(CPUState* c);
static void tool_skin_draw(CPUState* c);
static void tool_draw_other(CPUState* c);
static void tool_list_draw(CPUState* c, u32 a);
/* the hooks (machine.c): false = run the original */
bool tool_hook(CPUState* c, u32 a) {
    if (a == 0x80105204u) { tool_cam_begin(c); return false; }
    if (a == 0x80146438u) { tool_obj_draw(c); return false; }        /* one object of a world list: marks */
    if (a == 0x80287AB8u) { tool_skin_draw(c); return false; }       /* a skinned model: marks */
    if (a == 0x801388B4u || a == 0x8013ED8Cu) { tool_draw_other(c); return false; }
    if (a == 0x8014D92Cu || a == 0x8014DA20u || a == 0x8014DC64u || a == 0x801463B4u) { tool_list_draw(c, a); return false; }
    if (game_hook(c, a)) return true;
    if (a == 0x8004BC1Cu) game_anim_logic(c, (u32)c->gpr[3]);
    if (!cheats_on()) return false;
    if (a == 0x801C0C14u) {                                     /* rigid-body step, r3 = body */
        u32 b = (u32)c->gpr[3];
        if (g_tool.freefly && ok(b, 0x230) && r32(b + 4) == RACER_TYPE) {
            w32(b + 0x220, 0); w32(b + 0x228, 0);                    /* angular momentum x / z: stays level */
            if (b == g_me_kart) wf(b + 0x224, 3.0f * (float)(s8)(pad_word() >> 8) / 64.0f);   /* yaw from the stick */
        }
        return false;
    }
    if (a == 0x80092D6Cu) {                                     /* "kart grounded" getter */
        if (g_tool.freefly && (u32)c->lr == 0x800461B8u) { c->gpr[3] = 1; c->pc = c->lr; return true; }   /* the camera's call */
        return false;
    }
    if (a == 0x80045CC0u) {                                     /* chase camera update (r3 = player) */
        if (g_tool.photo) { c->pc = c->lr; return true; }          /* photo mode: the chase camera rests */
        return false;
    }
    if (a == 0x8004BC1Cu) {                                     /* the player's interaction update: the logic update */
        if (g_fd_pending && (u32)c->gpr[3] == g_fd_pending) fairy_give(c, g_fd_pending);
        {   /* (tests) SNC_SNDPLAY: the racer's pending reactions (+0x19C: 1 its attack hit, 2 it was hit) set / taken */
            static int on = -1; if (on < 0) on = getenv("SNC_SNDPLAY") != NULL;
            static u32 was[8]; static u64 at[8][2]; const u32 r = (u32)c->gpr[3], id = r32(r + 0xA90), v = r32(r + 0x19C);
            static u32 seen[8];
            if (on && id < 8 && seen[id] != r) { seen[id] = r; fprintf(stderr, "pend: racer %u is character %d%c", id, (int)r32(r + 0xA94), 10); }
            static u32 cs[8]; const u32 car = r32(r + 0xABC), st = car >= 0x80000000u && car < SNC_GRAM_END - 0x400u ? r32(car + 0x2A4) : 0;
            if (on && id < 8 && st != cs[id]) { cs[id] = st; fprintf(stderr, "pend: field %llu racer %u car state %d%c", (unsigned long long)vi_fields(), id, (int)st, 10); }
            if (on && id < 8 && v != was[id]) {
                for (int b = 0; b < 2; b++) if ((v ^ was[id]) >> b & 1) {
                    if (v >> b & 1) at[id][b] = vi_fields();
                    fprintf(stderr, "pend: field %llu racer %u %s %s%s (after %llu fields) action %d state %u flags %08X%c", (unsigned long long)vi_fields(), id, b ? "WASHIT" : "MYHIT",
                            v >> b & 1 ? "set" : "taken", "", (unsigned long long)(v >> b & 1 ? 0 : vi_fields() - at[id][b]), (int)r32(r + 0xAC8), r32(r + 0xAA0), r32(r + 0xB00), 10);
                }
                was[id] = v;
            }
        }
        return false;
    }
    return false;
}

/* SPRING RAYS / RACER COLLISION (wallview.spring_code, exe_body_code): the player's kart's collision shapes in its
   body frame (rows +0x60 / +0x70 / +0x80, origin +0x90; ~2.24 below kart +0x1F0). Body (light blue): the sphere's
   three great circles and the wheel rays. Springs: each ray from its top to the hit point (+0x340 + 0x60 r: +0x48 hit
   fraction, < 0 = miss; +0x18 hit point, world) green, or to its bottom orange when it misses; all four missing red. */
#define BODY_COLOR 0x40C8FFFFu
static void dyn_line(ToolCam* t, const float* a, const float* b, u32 rgba) {
    if (t->ndyn + 2 > TOOL_DYN) return;
    ToolVtx* v = &t->dyn[t->ndyn];
    memcpy(v[0].p, a, 12); memcpy(v[1].p, b, 12);
    for (int i = 0; i < 2; i++) { v[i].c[0] = (u8)(rgba >> 24); v[i].c[1] = (u8)(rgba >> 16); v[i].c[2] = (u8)(rgba >> 8); v[i].c[3] = (u8)rgba; }
    t->ndyn += 2;
}
static void kart_xf(u32 k, const float* l, float* w) {
    for (u32 c = 0; c < 3; c++)
        w[c] = rf(k + 0x90 + 4 * c) + l[0] * rf(k + 0x60 + 4 * c) + l[1] * rf(k + 0x70 + 4 * c) + l[2] * rf(k + 0x80 + 4 * c);
}
static void dyn_build(ToolCam* t) {
    t->ndyn = 0;
    if (!g_tool.springs && !g_tool.body) return;
    u32 k = g_me_kart ? g_me_kart : player_kart();
    if (!k) return;
    u32 agg = r32(k + 0x2E4);
    if (!ok(agg, 0x14) || r32(agg + 4) != T_AGG) return;
    u32 node = r32(agg + 0x10);
    if (!ok(node, 0x10)) return;
    u32 n = r32(node), arr = r32(node + 0xC);
    if (n < 1 || n > 8 || !ok(arr, 4 * n)) return;
    for (int pass = 0; pass < 2; pass++)                          /* body first, the springs over it */
        for (u32 i = 0; i < n; i++) {
            u32 ch = r32(arr + 4 * i);
            if (!ok(ch, 0x20)) continue;
            u32 kind = r32(ch + 8);
            if (pass == 0 && kind == 3 && g_tool.body) {
                float r = rf(ch + 0xC), cc[3] = {rf(ch + 0x10), rf(ch + 0x14), rf(ch + 0x18)};
                static const int AX[3][2] = {{0, 1}, {1, 2}, {0, 2}};
                for (int ax = 0; ax < 3; ax++) {
                    float prev[3];
                    for (int s = 0; s <= 8; s++) {
                        float l[3] = {cc[0], cc[1], cc[2]}, w[3], an = 6.2831853f * (float)s / 8;
                        l[AX[ax][0]] += r * cosf(an); l[AX[ax][1]] += r * sinf(an);
                        kart_xf(k, l, w);
                        if (s) dyn_line(t, prev, w, BODY_COLOR);
                        memcpy(prev, w, 12);
                    }
                }
            }
            if (kind != 1) continue;
            u32 m = r32(ch + 0xC), pts = r32(ch + 0x18);
            if (m < 1 || m > 16 || !ok(pts, 32 * m)) continue;
            if (pass == 0 && g_tool.body)
                for (u32 j = 0; j < m; j++) {
                    float a[3] = {rf(pts + 32 * j), rf(pts + 32 * j + 4), rf(pts + 32 * j + 8)};
                    float b[3] = {rf(pts + 32 * j + 16), rf(pts + 32 * j + 20), rf(pts + 32 * j + 24)}, wa[3], wb[3];
                    kart_xf(k, a, wa); kart_xf(k, b, wb);
                    dyn_line(t, wa, wb, BODY_COLOR);
                }
            if (pass == 1 && g_tool.springs) {
                u32 rays = m < 4 ? m : 4, miss = 0;
                for (u32 j = 0; j < rays; j++) miss += (s32)r32(k + 0x340 + 0x60 * j + 0x48) < 0;
                u32 mc = miss == 4 ? 0xFF1010FFu : 0xFFA000FFu;
                for (u32 j = 0; j < rays; j++) {
                    u32 res = k + 0x340 + 0x60 * j;
                    float a[3] = {rf(pts + 32 * j), rf(pts + 32 * j + 4), rf(pts + 32 * j + 8)}, wa[3], wb[3];
                    kart_xf(k, a, wa);
                    if ((s32)r32(res + 0x48) >= 0) {
                        wb[0] = rf(res + 0x18); wb[1] = rf(res + 0x1C); wb[2] = rf(res + 0x20);
                        dyn_line(t, wa, wb, 0x40FF40FFu);
                    } else {
                        float b[3] = {rf(pts + 32 * j + 16), rf(pts + 32 * j + 20), rf(pts + 32 * j + 24)};
                        kart_xf(k, b, wb);
                        dyn_line(t, wa, wb, mc);
                    }
                }
            }
        }
}

/* ---- the camera (game thread) ----
   RwCameraEndUpdate 0x801051DC (r3 = camera), the race camera's 3D pass (projection type 1, recip view window +0x70
   >= 0.3; the HUD's pass uses a small window): a GX BP 0x75 marker TK_TINT (gfx_gl.c draws the tint, the warnings and
   the depth-tested overlays there), then a second marker TK_TOP: the live lines (spring rays, racer collision) and
   the overlays drawn over everything.
   OBJECTS OVER THE X-RAY TINT ("Drawn over the tint"): while the race camera draws, every object the world's list
   drawing hands to the object renderer 0x80146438(renderer, obj) from list 3 (solid models: racers, item boxes,
   breakables, signs) or 5 (their see-through parts) whose squared camera distance (obj +0x1C) is under the setting's
   (Racers: parts of a racer, by owner position; Nearby 100 units; All) is drawn between TK_MARK_ON / TK_MARK_OFF: gfx_gl.c writes stencil 1 where it
   is visible and the x-ray tint leaves those pixels alone. The list being drawn comes from the list draw hooks
   0x8014D92C / 0x8014DA20 / 0x8014DC64 (r5 = list) and 0x801463B4 (list 13). (Until 2026-11-24 the objects were
   drawn AGAIN after the tint, wallview.py's racer redraw; in the port that never ran - the level renderer's r5 it
   took for the renderer is the view index - and once fixed it hung: drawing a skinned racer twice in one frame makes
   the skin buffer pool wait for a draw-sync token of this same frame, which the GPU only reaches after it.)
   RwCameraBeginUpdate 0x80105204 (r3 = camera): TK_BEGIN3D (void fill: the picture cleared to dark green; the 2D
   pass shown again) / TK_BEGIN2D (Game UI off: the 2D pass - the game's HUD and menus - hidden). */
#define CAMS 64
static ToolCam g_cams[CAMS];
static u32 g_cam_n;
void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);
static void marker(CPUState* c, u32 seq, u32 kind) {
    snc_gx_gather8(c, 0x61u);
    snc_gx_gather32(c, (0x75u << 24) | (kind << 20) | (seq & 0xFFFFFu));
}
static u32 g_race_cam;
static bool g_in_race, g_marking;                                    /* inside the race camera's 3D pass; marks on */
static int g_mark_src;                                               /* what turned the marks on: 1 list object, 2 skin */
static u32 g_draw_list = ~0u;                                        /* the world list being drawn */
static bool marks_wanted(void) { return g_tool.objects != OBJ_OFF && g_tool.xray && g_tool.tint != TINT_OFF; }
static void mark(CPUState* c, bool on, int src) {
    if (on) g_mark_src = src;
    if (on == g_marking) return;
    g_marking = on;
    marker(c, 0, on ? TK_MARK_ON : TK_MARK_OFF);
}
/* hooks: a world list starts (r5 = list; 0x801463B4: list 13) / one object of it is drawn (r4 = obj) */
static void tool_list_draw(CPUState* c, u32 a) {
    g_draw_list = a == 0x801463B4u ? 13u : (u32)c->gpr[5];
    if (g_marking) mark(c, false, 0);
}
/* the racers' kart positions (kart +0x1F0) and the camera's, taken at the race camera's begin: a model is a racer's
   (kart, mount, rider) when it sits within 4 units of a kart - a list object by its owner (obj +0x2C, position
   first), a skinned model by its frame (measured 2026-11-24: the player's parts 0.0-1.3 units from the kart; the
   nearby tent's owner 25 units) */
static float g_rpos[MAX_RACERS][3], g_campos[3];
static int g_nrpos;
static const float OBJ_D2[4] = {0, 0, 10000.0f, 1e12f};            /* beside the racers: Nearby 100 units; All */
static void racers_collect(u32 cam) {
    g_nrpos = 0;
    u32 fr = r32(cam + 4);
    for (int j = 0; j < 3; j++) g_campos[j] = ok(fr, 0x90) ? rf(fr + 0x80 + 4u * (u32)j) : 0;
    u32 base = r32(RACERS_PTR);
    if (!ok(base, 0xEC)) return;
    u32 k0 = r32(base + 0xE8);
    for (u32 n = 0; n < MAX_RACERS; n++) {
        u32 k = k0 + RACER_STRIDE * n;
        if (!ok(k, 0x980) || r32(k + 4) != RACER_TYPE) break;
        for (int j = 0; j < 3; j++) g_rpos[g_nrpos][j] = rf(k + 0x1F0 + 4u * (u32)j);
        g_nrpos++;
    }
}
static bool near_racer(float x, float y, float z) {
    for (int i = 0; i < g_nrpos; i++) {
        float dx = x - g_rpos[i][0], dy = y - g_rpos[i][1], dz = z - g_rpos[i][2];
        if (dx * dx + dy * dy + dz * dz < 16.0f) return true;
    }
    return false;
}
static void tool_obj_draw(CPUState* c) {
    if (!g_in_race || !marks_wanted()) { if (g_marking) mark(c, false, 0); return; }
    u32 o = (u32)c->gpr[4], w = ok(o, 0x30) ? r32(o + 0x2C) : 0;
    bool on = (g_draw_list == 3 || g_draw_list == 5) && ok(o, 0x30) &&
              ((ok(w, 0x0C) && near_racer(rf(w), rf(w + 4), rf(w + 8))) || rf(o + 0x1C) < OBJ_D2[g_tool.objects & 3]);
    mark(c, on, 1);
}
/* hook 0x80287AB8 (skin.c): a skinned model (atomic r30, its frame's world position at frame +0x80) is about to be
   drawn - the characters and mounts the world lists do not draw. A list object's own decision stands. */
static void tool_skin_draw(CPUState* c) {
    if (!g_in_race || !marks_wanted()) { if (g_marking) mark(c, false, 0); return; }
    if (g_marking && g_mark_src == 1) return;
    u32 at = (u32)c->gpr[30], fr = ok(at, 8) ? r32(at + 4) : 0;
    bool on = false;
    if (ok(fr, 0x90)) {
        float x = rf(fr + 0x80), y = rf(fr + 0x84), z = rf(fr + 0x88);
        float dx = x - g_campos[0], dy = y - g_campos[1], dz = z - g_campos[2];
        on = near_racer(x, y, z) || dx * dx + dy * dy + dz * dz < OBJ_D2[g_tool.objects & 3];
    }
    mark(c, on, 2);
}
/* hooks 0x801388B4 (a model of the default pipeline) / 0x8013ED8C (particle quads): a skinned model's marks end */
static void tool_draw_other(CPUState* c) {
    if (g_marking && g_mark_src == 2) mark(c, false, 0);
}

static void tool_cam_begin(CPUState* c) {
    extern bool g_gfx_on;
    if (!g_gfx_on) return;
    u32 cam = (u32)c->gpr[3];
    if (!ok(cam, 0x80)) return;
    bool hud = r32(cam + 0x14) != 1 || !(rf(cam + 0x70) >= 0.3f);   /* the HUD's pass: parallel, or a small window */
    g_in_race = !hud && cam == g_race_cam;
    g_draw_list = ~0u;
    if (g_in_race && marks_wanted()) racers_collect(cam);
    if (hud) { if (!g_tool.game_ui) marker(c, 0, TK_BEGIN2D); }
    else {
        if (cam == g_race_cam && cheats_on()) tool_photo_frame(cam);   /* photo mode: the camera is ours */
        if ((g_tool.void_fill || !g_tool.game_ui) && cam == g_race_cam) marker(c, 0, TK_BEGIN3D);
    }
}

void tool_cam_end(CPUState* c) {
    extern bool g_gfx_on;
    if (!g_gfx_on) return;
    if (g_marking) mark(c, false, 0);
    g_in_race = false;
    u32 cam = (u32)c->gpr[3];
    {   static int lg = -1, cnt; if (lg < 0) lg = getenv("SNC_TOOLLOG") != NULL;
        if (lg && ok(cam, 0x80) && r32(cam + 0x14) == 1 && cnt++ < 20) fprintf(stderr, "tool: camera end %08X type %u recip %.3f %.3f key %08X\n", cam, r32(cam + 0x14), rf(cam + 0x70), rf(cam + 0x74), g_seen_key); }
    u32 world = r32(0x803EDA74u);
    if (!ok(cam, 0x80) || !ok(world, 0x10)) return;                  /* a track is loaded */
    if (r32(cam + 0x14) != 1 || !(rf(cam + 0x70) >= 0.3f)) return;   /* the 3D pass */
    u32 fr = r32(cam + 4);
    if (!ok(fr, 0x90)) return;
    u32 seq = g_cam_n++ & 0xFFFFFu;
    ToolCam* t = &g_cams[seq % CAMS];
    /* the view from the camera frame's world matrix (RwFrame LTM at frame +0x50: rows right, up, at, position):
       view[4k + j] = axis j's component k, view[12 + j] = -axis j . position (gfx_gl.c builds the GL matrix) */
    float ax[3][3], P[3];
    for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) ax[j][k] = rf(fr + 0x50 + 16u * (u32)j + 4u * (u32)k);
    for (int k = 0; k < 3; k++) P[k] = rf(fr + 0x80 + 4u * (u32)k);
    memset(t->view, 0, sizeof t->view);
    for (int j = 0; j < 3; j++) {
        for (int k = 0; k < 3; k++) t->view[4 * k + j] = ax[j][k];
        t->view[12 + j] = -(ax[j][0] * P[0] + ax[j][1] * P[1] + ax[j][2] * P[2]);
    }
    t->view[15] = 1;
    {   static int cl = -1; static u32 cn; if (cl < 0) { const char* e = getenv("SNC_CAMLOG"); cl = e && *e ? atoi(e) : 0; }   /* (tests) the 3D camera every n passes */
        if (cl > 0 && cn++ % (u32)cl == 0) { u64 vi_fields(void); fprintf(stderr, "camlog: field %llu at %.2f %.2f %.2f right %.3f %.3f %.3f up %.3f %.3f %.3f fwd %.3f %.3f %.3f win %.3f%c", (unsigned long long)vi_fields(), P[0], P[1], P[2],
            ax[0][0], ax[0][1], ax[0][2], ax[1][0], ax[1][1], ax[1][2], ax[2][0], ax[2][1], ax[2][2], rf(cam + 0x70), 10); }
    }
    t->seq = seq; t->cam = cam; t->kind = TK_TINT;
    g_race_cam = cam;
    {   static u32 last = ~0u;
        if (g_game_frame != last) { last = g_game_frame; cheats_frame(); }   /* (split screen: one 3D pass per view) */
    }
    dyn_build(t);
    marker(c, seq, TK_TINT);
    marker(c, seq, TK_TOP);
}
/* gx.c: a marker was decoded (game thread, in stream order) */
void tool_forward(u32 data) {
    void gfxq_tool(const void* cam, u32 bytes);
    u32 kind = (data >> 20) & 15, seq = data & 0xFFFFFu;
    if (kind >= TK_BEGIN3D) {
        static ToolCam b;
        b.kind = kind; b.ndyn = 0;
        gfxq_tool(&b, TOOLCAM_BYTES(&b));
        return;
    }
    ToolCam* t = &g_cams[seq % CAMS];
    if (t->seq != seq) return;
    t->kind = kind;
    u32 n = t->ndyn;
    if (kind == TK_TINT) t->ndyn = 0;                              /* (the live lines go with TK_TOP) */
    gfxq_tool(t, TOOLCAM_BYTES(t));
    t->ndyn = n;
}

/* ---- the panel (GL thread, inside the ImGui frame): a row of tabs (user 2026-11-24: "reorganize the tool's
   settings"; the x-ray switch was not found under its old name). Settings and their saved names are unchanged. ---- */
static void tint_tab(bool* chp) {
    bool ch = false;
    int t = g_tool.tint;
    ui_text("Tint");
    ch |= ui_radio("Slope", &t, TINT_SLOPE); ui_same_line();
    ch |= ui_radio("Material", &t, TINT_MATERIAL); ui_same_line();
    ch |= ui_radio("Speed", &t, TINT_SPEED);
    ch |= ui_radio("Respawn", &t, TINT_RESPAWN); ui_same_line();
    ch |= ui_radio("Off", &t, TINT_OFF);
    ui_tooltip("Slope: green floor, orange steep, blue ceiling-ish, red upside down; magenta = invisible walls.\n"
               "Material: the surface id. Speed: green = full speed .. red = half speed or less.\n"
               "Respawn: red = ground where your respawn point does NOT update, green = it does.");
    if (t != g_tool.tint) { g_tool.tint = t; g_dirty = true; }
    ch |= ui_check("Tint on top of the scenery (x-ray)", &g_tool.xray);
    ui_tooltip("On: the tint is drawn over the game's scenery, so walls, trees and ground meshes never cover it\n"
               "(the nearest collision shows). Off: the scenery in front hides the tint.");
    ui_indent();
    ui_disabled_begin(!g_tool.xray);
    ui_text("Drawn over the tint");
    int o = g_tool.objects;
    ch |= ui_radio("None", &o, OBJ_OFF); ui_same_line();
    ch |= ui_radio("Racers", &o, OBJ_RACERS); ui_same_line();
    ch |= ui_radio("Nearby", &o, OBJ_NEARBY); ui_same_line();
    ch |= ui_radio("All", &o, OBJ_ALL);
    ui_tooltip("These are not tinted where you can see them:\n"
               "Racers = every racer (kart, mount and rider). Nearby = the racers and the item boxes, breakables,\n"
               "props within 100 units of the camera. All = the racers and every model (track pieces too).");
    g_tool.objects = o;
    ui_disabled_end();
    ui_unindent();
    ch |= ui_check("Outlines", &g_tool.outlines);
    ui_tooltip("Black lines around every collision polygon.");
    bool nostack = !g_tool.stacking;
    if (ui_check("No overlapping tint (slower)", &nostack)) { g_tool.stacking = !nostack; ch = true; }
    ui_tooltip("Overlapping polygons are tinted once (a depth pass first). Costs more: use a smaller radius.");
    ch |= ui_slider_i("Radius", &g_tool.radius, 50, 2000);
    ui_tooltip("Only chunks this close to the camera (2000 = everything).");
    ui_separator();
    ui_text("Wall warnings");
    bool b = g_tool.broken, h = g_tool.holes, th = g_tool.thin;
    ch |= ui_check("Broken walls (yellow)", &g_tool.broken);
    ui_tooltip("A polygon with an edge shorter than 0.005: no collision at all.");
    ch |= ui_check("Concave holes (cyan)", &g_tool.holes);
    ui_tooltip("The game collides only inside every edge line: the cyan part has no collision.");
    ch |= ui_check("Thin walls (orange)", &g_tool.thin);
    ui_tooltip("Faces back to back closer than 0.25 that overlap 3+ units: the racer is pulled into them.");
    if (b != g_tool.broken || h != g_tool.holes || th != g_tool.thin) g_dirty = true;
    ui_text_dim(g_status);
    *chp |= ch;
}
static void objects_tab(bool* ch) {
    world_objects_panel(ch);
    ui_separator();
    ui_text("Your kart (over everything)");
    *ch |= ui_check("Spring rays", &g_tool.springs);
    ui_tooltip("Your kart's 4 spring rays: green to the ground they hit, orange = that ray finds nothing, red = all four (no support).");
    *ch |= ui_check("Racer collision", &g_tool.body);
    ui_tooltip("Your kart's collision shapes (light blue): the body sphere and the wheel rays.");
}
static void cheats_tab(void) {
    if (net_on()) { ui_text_dim("Cheats are off in online play."); return; }
    ui_check("Freefly", &g_tool.freefly);
    ui_tooltip("Karts stay level and steer in the air. Hold R (jump) to fly up, A to speed up, B to slow down / reverse.");
    ui_check("Noclip", &g_tool.noclip);
    ui_tooltip("Your kart drives through walls; its wheels still ride on floors.");
    if (ui_button("Give fairy dust")) g_fd_ask = 1;
    ui_same_line();
    ui_check("Endless", &g_tool.fd_endless);
    ui_tooltip("Only your fairy dust lasts (the computer racers' stays 5 s); a new one when your item slot is empty.");
    if (g_cheat_msg[0]) ui_text_dim(g_cheat_msg);
    ui_text_dim("Cheats are not saved: off at the next start.");
}
#ifndef SNC_TOOL_DLL
/* THE PING SIMULATOR (netsock.c; user 2026-12-26: "We need better tools to simulate high ping"): for this copy's online
   game, both ways - one of the two copies / PCs is enough. Not saved. */
void ns_sim_get(int* v); void ns_sim_set(const int* v);
double net_mgr_rtt(int q); int net_mgr_me(void); int net_mgr_players(void);
static void online_tab(void) {
    int v[6]; ns_sim_get(v);
    bool on = v[0] != 0;
    static const struct { const char* name; int v[5]; } P[] = {
        {"Good", {60, 8, 0, 0, 5}}, {"Far away", {180, 20, 1, 0, 5}}, {"Very far", {320, 40, 2, 0, 5}}, {"Bad Wi-Fi", {90, 60, 5, 400, 4}}};
    if (ui_check("Simulate a worse connection", &on)) { v[0] = on; if (on && !v[1] && !v[2] && !v[3] && !v[4]) for (int k = 0; k < 5; k++) v[k + 1] = P[1].v[k]; }
    ui_tooltip("Slows this copy's online traffic down, both ways. Turn it on in one of the copies or PCs only.");
    ui_disabled_begin(!on);
    for (unsigned i = 0; i < sizeof P / sizeof *P; i++) { if (i) ui_same_line(); if (ui_button(P[i].name)) for (int k = 0; k < 5; k++) v[k + 1] = P[i].v[k]; }
    ui_slider_i("Ping (ms)", &v[1], 0, 600);
    ui_tooltip("Added to the real ping: there and back.");
    ui_slider_i("Jitter (ms)", &v[2], 0, 200);
    ui_tooltip("How much each packet's delay varies. Packets can then arrive out of order.");
    ui_slider_i("Packet loss (%)", &v[3], 0, 30);
    ui_slider_i("Stall (ms)", &v[4], 0, 2000);
    ui_tooltip("Now and then nothing gets through for this long, then everything at once.");
    ui_slider_i("Stall every (s)", &v[5], 1, 30);
    ui_disabled_end();
    ns_sim_set(v);
    char s[96];
    const int me = net_mgr_me();
    if (me < 0) ui_text_dim("Not in an online game now. It starts with the next one.");
    else for (int q = 0; q < 8; q++) if (q != me && net_mgr_rtt(q) > 0) { snprintf(s, sizeof s, "Ping to player %d now: %.0f ms", q + 1, net_mgr_rtt(q)); ui_text(s); }
}
#endif
void tool_panel(void) {
    if (!ui_begin("SnC Tool", 20, 20, 440, 560)) { ui_end(); return; }
    bool ch = false;
    if (ui_tabs_begin("tabs")) {
        if (ui_tab("Tint")) { tint_tab(&ch); ui_tab_end(); }
        if (ui_tab("Markers")) { world_panel(&ch); ui_tab_end(); }
        if (ui_tab("Objects")) { objects_tab(&ch); ui_tab_end(); }
        if (ui_tab("HUD")) { hud_panel(&ch); ui_tab_end(); }
        if (ui_tab("Camera")) { camera_panel(&ch); ui_tab_end(); }
        if (ui_tab("Game")) { game_panel(&ch); ui_tab_end(); }
        if (ui_tab("Photo")) { photo_panel(&ch); ui_tab_end(); }
        if (ui_tab("Cheats")) { cheats_tab(); ui_tab_end(); }
#ifndef SNC_TOOL_DLL
        if (ui_tab("Online")) { online_tab(); ui_tab_end(); }
#endif
        ui_tabs_end();
    }
    ui_separator();
    ui_text_dim("F1 closes this panel.");
    ui_end();
    if (ch) settings_save();
}
