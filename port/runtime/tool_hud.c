/* THE SNC TOOL: HUD (GL thread, inside the ImGui frame; drawn also while the panel is closed).
   Ported from shrek_collision_tools speedo.py / splits.py / snc_viewer.update_surface; placed in the game's HUD space
   (x 0..640, y 0..528 upwards) over the picture.
   - speed: |kart velocity +0x210| (walls and ramps count), under the game's speed meter, white -> green -> lime ->
     orange -> brown -> red (~65+).
   - coordinates: kart +0x1F0 (game coordinates), top-left.
   - pixie dust: player entity +0xAF0 m_fHUDPickupBarValue (1.0 on pickup, -0.004 per frame while boosting) while
     +0xAF4 m_uHUDPickupType = 6.
   - splits: player entity +0xAC0 next checkpoint, +0x1A4 race time, +0xAD4 lap, +0xAE0 last lap time, +0xAA0 state
     (1 racing, 3 finished, 4 lap times); checkpoints in lap order from the level (class 0x802AE500) +0x244
     m_pFirstCheckPoint, each +0x54 m_pNextCheckPoint, the finish line last. A split closes when the next checkpoint
     changes; compared with the best of that split on this track (snc_splits.txt). The results screen gets a table
     of every lap's splits.
   - surface (panel): the material of the spring rays that hit (+0x340 + 0x60 r: +0x48 fraction >= 0, +0x5C material),
     its name / friction / resistance from the surface table 0x803B24F0, top speed ~61 / (1 + 2.1 x resistance). */
#include "tool_int.h"

#include <SDL3/SDL.h>

void ui_hud_rect(float x0, float y0, float x1, float y1, unsigned rgba);
void ui_hud_text(float x, float y, float size, unsigned rgba, const char* s);
float ui_hud_text_w(float size, const char* s);
u32 world_level(void);
int tool_npoly(void);

static float P0, P1, PW, PH, W43;                                /* the picture in window pixels; its 4:3 width */
static float hx(float x) { return P0 + x / 640.0f * W43; }                       /* left-anchored (as the game's HUD) */
static float hxr(float x) { return P0 + PW - (640.0f - x) / 640.0f * W43; }      /* right-anchored */
static float hxc(float x) { return P0 + PW / 2 + (x - 320.0f) / 640.0f * W43; }  /* centred */
static float hy(float y) { return P1 + (528.0f - y) / 528.0f * PH; }
static float hs(float v) { return v / 528.0f * PH; }

static u32 speed_rgb(float v) {
    static const struct { float v; int r, g, b; } S[] = {{0, 255, 255, 255}, {15, 40, 220, 40}, {30, 150, 255, 40},
                                                           {45, 255, 150, 0}, {55, 160, 82, 30}, {65, 235, 30, 20}};
    if (v <= 0) return 0xFFFFFFFFu;
    for (int i = 0; i + 1 < 6; i++)
        if (v <= S[i + 1].v) {
            float t = (v - S[i].v) / (S[i + 1].v - S[i].v);
            int r = S[i].r + (int)((float)(S[i + 1].r - S[i].r) * t), g = S[i].g + (int)((float)(S[i + 1].g - S[i].g) * t),
                b = S[i].b + (int)((float)(S[i + 1].b - S[i].b) * t);
            return (u32)r << 24 | (u32)g << 16 | (u32)b << 8 | 0xFF;
        }
    return 0xEB1E14FFu;
}

/* ---- splits ---- */
#define CP_CLASS 0x802AB300u
#define LEVEL_CLASS 0x802AE500u
typedef struct { int label; float split, delta; bool has_delta; float lap; } Recent;
static struct {
    u32 chain[64]; int n; u32 level;
    u32 next; bool have_next, synced, over;
    float t_last, T_prev;
    float cur[64]; int ncur;
    Recent recent[4]; int nrecent;
    float laps[16][65]; int nlaps;                               /* per lap: splits..., [64] = lap time */
    int lapn[16];
} SP;
typedef struct { char key[24]; int label; float t; } Best;
static Best* g_best; static int g_nbest; static bool g_best_loaded;
static const char* SPLITS_FILE = "snc_splits.txt";
void hud_splits_load(void) {
    g_best_loaded = true;
    if (getenv("SNC_SPLITSFILE")) SPLITS_FILE = getenv("SNC_SPLITSFILE");
    FILE* f = fopen(SPLITS_FILE, "r");
    if (!f) return;
    Best b;
    while (fscanf(f, "%23s %d %f", b.key, &b.label, &b.t) == 3) { g_best = realloc(g_best, sizeof(Best) * (size_t)(g_nbest + 1)); g_best[g_nbest++] = b; }
    fclose(f);
}
static void splits_save(void) {
    FILE* f = fopen(SPLITS_FILE, "w");
    if (!f) return;
    for (int i = 0; i < g_nbest; i++) fprintf(f, "%s %d %.3f\n", g_best[i].key, g_best[i].label, g_best[i].t);
    fclose(f);
}
static float* best_of(const char* key, int label, bool add) {
    for (int i = 0; i < g_nbest; i++) if (g_best[i].label == label && !strcmp(g_best[i].key, key)) return &g_best[i].t;
    if (!add) return NULL;
    g_best = realloc(g_best, sizeof(Best) * (size_t)(g_nbest + 1));
    Best* b = &g_best[g_nbest++];
    snprintf(b->key, sizeof b->key, "%s", key); b->label = label; b->t = -1;
    return &b->t;
}
static void splits_reset_race(void) { SP.nrecent = 0; SP.nlaps = 0; SP.ncur = 0; SP.over = false; SP.have_next = false; SP.synced = false; }
static bool find_chain(void) {
    if (SP.level && ok(SP.level, 0x248) && r32(SP.level) == LEVEL_CLASS && SP.n && r32(SP.chain[0]) == CP_CLASS) return true;
    SP.level = world_level(); SP.n = 0;
    if (!ok(SP.level, 0x248)) return false;
    for (u32 c = r32(SP.level + 0x244); ok(c, 0x58) && r32(c) == CP_CLASS && SP.n < 64; c = r32(c + 0x54)) {
        bool rep = false; for (int i = 0; i < SP.n; i++) rep |= SP.chain[i] == c;
        if (rep) break;
        SP.chain[SP.n++] = c;
    }
    return SP.n > 0;
}
static void cross(int idx, float T, const char* key) {
    int n = SP.n;
    if (!SP.synced) { SP.synced = true; SP.t_last = T; SP.ncur = idx < n - 1 ? idx + 1 : 0;
                      for (int i = 0; i < SP.ncur; i++) SP.cur[i] = -1; return; }
    int label = idx + 1;
    float split = T - SP.t_last;
    SP.t_last = T;
    if (split < 0.05f) return;
    if (SP.ncur < 64) SP.cur[SP.ncur++] = split;
    float* b = best_of(key, label, true);
    Recent r = {label, split, 0, false, -1};
    if (*b >= 0) { r.delta = split - *b; r.has_delta = true; }
    bool save = false;
    if (*b < 0 || split < *b) { *b = split; save = true; }
    if (idx == n - 1) {                                            /* the finish line: the lap is complete */
        float lt = 0; bool all = SP.ncur >= n;
        for (int i = SP.ncur - n; i < SP.ncur && all; i++) { if (i < 0 || SP.cur[i] < 0) all = false; else lt += SP.cur[i]; }
        u32 ent = tool_player_entity(tool_player_kart());
        float gl = ent ? rf(ent + 0xAE0) : 0;
        if (gl > 0.5f && (!all || fabsf(gl - lt) < 0.5f)) { lt = gl; all = true; }
        if (all) {
            r.lap = lt;
            float* bl = best_of(key, 0, true);
            if (*bl < 0 || lt < *bl) { *bl = lt; save = true; }
        }
        if (SP.nlaps < 16) {
            int L = SP.nlaps++;
            for (int i = 0; i < n && i < 64; i++) { int j = SP.ncur - n + i; SP.laps[L][i] = j >= 0 ? SP.cur[j] : -1; }
            SP.laps[L][64] = all ? lt : -1;
            SP.lapn[L] = L + 1;
        }
        SP.ncur = 0;
    }
    if (getenv("SNC_TOOLLOG")) fprintf(stderr, "tool: split %d of %d: %.2f%s lap %.2f\n", label, n, split, r.has_delta ? " (vs best)" : "", r.lap);
    memmove(&SP.recent[1], &SP.recent[0], sizeof(Recent) * 3);
    SP.recent[0] = r;
    if (SP.nrecent < 4) SP.nrecent++;
    if (save) splits_save();
}
static void splits_update(u32 ent, const char* key) {
    if (!find_chain()) return;
    u32 nx = r32(ent + 0xAC0), lap = r32(ent + 0xAD4), state = r32(ent + 0xAA0);
    float T = rf(ent + 0x1A4);
    int n = SP.n;
    if ((SP.have_next && T < SP.T_prev - 0.5f) || (SP.over && state < 3)) splits_reset_race();   /* a new race */
    SP.T_prev = T;
    if (!SP.have_next) {
        SP.have_next = true; SP.next = nx;
        SP.synced = lap == 0 && n > 0 && nx == SP.chain[0] && state < 3;
        SP.t_last = 0; SP.ncur = 0;
        SP.over = state >= 3 && SP.nlaps;
        return;
    }
    if (nx != SP.next) {
        u32 passed = SP.next; SP.next = nx;
        for (int i = 0; i < n; i++) if (SP.chain[i] == passed) { cross(i, T, key); break; }
    }
    if (state >= 3 && SP.nlaps) SP.over = true;
}
static void fmt(char* b, int n, float t) {
    if (t < 0) t = 0;
    int m = (int)(t / 60);
    if (m >= 1) snprintf(b, (size_t)n, "%d:%05.2f", m, t - 60.0f * (float)m); else snprintf(b, (size_t)n, "%.2f", t);
}
static void splits_draw(u32 ent) {
    float cw = 8, chh = 13;
    char rows[5][2][24]; u32 col[5]; int nr = 0;
    float running = SP.synced && !SP.over ? rf(ent + 0x1A4) - SP.t_last : -1;
    if (running >= 0) { fmt(rows[nr][0], 24, running); rows[nr][1][0] = 0; col[nr++] = 0xC0C0C0FF; }
    for (int i = 0; i < SP.nrecent && nr < 4; i++) {
        const Recent* r = &SP.recent[i];
        u32 c = !r->has_delta ? 0xFFFFFFFF : r->delta <= 0 ? 0x60FF60FF : 0xFF5050FF;
        if (r->lap >= 0 && nr < 4) { fmt(rows[nr][0], 24, r->lap); rows[nr][1][0] = 0; col[nr++] = 0xFFFFFFFF; }
        if (nr >= 4) break;
        fmt(rows[nr][0], 24, r->split);
        if (r->has_delta) snprintf(rows[nr][1], 24, "%c%.2f", r->delta < 0 ? '-' : '+', fabsf(r->delta)); else rows[nr][1][0] = 0;
        col[nr++] = c;
    }
    if (!nr) return;
    float width = 15 * cw + 8, lh = chh + 3, height = (float)nr * lh + 5, x0 = 628 - width, top = 518;
    ui_hud_rect(hxr(x0 - 4), hy(top + 2), hxr(x0 - 4 + width), hy(top - height), 0x00000090);
    for (int i = 0; i < nr; i++) {
        float y = top - (float)i * lh;
        ui_hud_text(hxr(x0), hy(y), hs(chh), col[i], rows[i][0]);
        if (rows[i][1][0]) ui_hud_text(hxr(x0 + 8 * cw), hy(y), hs(chh), col[i], rows[i][1]);
    }
}
static void end_table(void) {                                      /* results: every lap's splits */
    int laps = SP.nlaps, n = SP.n;
    if (!laps || !n) return;
    float colw = 80, lh = 20, top = 412, width = (float)laps * colw + 10, height = (float)(n + 3) * lh + 12;
    if (width < 260) width = 260;
    float x0 = 320 - width / 2;
    ui_hud_rect(hxc(x0 - 6), hy(top + 6), hxc(x0 + width + 6), hy(top - height), 0x101018FF);
    char b[24];
    float total = 0;
    for (int c = 0; c < laps; c++) {
        float x = x0 + (float)c * colw + 6;
        snprintf(b, sizeof b, "%d", SP.lapn[c]);
        ui_hud_text(hxc(x), hy(top), hs(13), 0xFFFFFFFF, b);
        for (int r = 0; r < n; r++) {
            if (SP.laps[c][r] >= 0) fmt(b, sizeof b, SP.laps[c][r]); else snprintf(b, sizeof b, "-");
            ui_hud_text(hxc(x), hy(top - (float)(r + 1) * lh), hs(13), 0xFFFFFFFF, b);
        }
        if (SP.laps[c][64] >= 0) { fmt(b, sizeof b, SP.laps[c][64]); total += SP.laps[c][64]; } else snprintf(b, sizeof b, "-");
        ui_hud_text(hxc(x), hy(top - (float)(n + 1) * lh), hs(13), 0x60FF60FF, b);
    }
    u32 ent = tool_player_entity(tool_player_kart());
    float gt = ent ? rf(ent + 0x1A4) : 0;
    fmt(b, sizeof b, gt > 0.5f ? gt : total);
    ui_hud_text(hxc(x0 + (float)(laps - 1) * colw + 6), hy(top - (float)(n + 2) * lh), hs(13), 0xE8D040FF, b);
}

/* ---- surface ---- */
static char g_surface[160];
static void surface(u32 k) {
    int hits[4], nh = 0;
    for (u32 r = 0; r < 4; r++) if ((s32)r32(k + 0x340 + 0x60 * r + 0x48) >= 0) hits[nh++] = (int)r32(k + 0x340 + 0x60 * r + 0x5C);
    float v[3] = {rf(k + 0x210), rf(k + 0x214), rf(k + 0x218)}, sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!nh) { snprintf(g_surface, sizeof g_surface, "Surface: in the air      speed now %.1f", sp); return; }
    int best = hits[0], bc = 0;
    for (int i = 0; i < nh; i++) { int c = 0; for (int j = 0; j < nh; j++) c += hits[j] == hits[i]; if (c > bc) { bc = c; best = hits[i]; } }
    float uy = rf(k + 0x74);
    const char* where = uy >= 0.5f ? "" : uy > -0.5f ? " (wall)" : " (ceiling)";
    char name[33] = "?";
    float f = 1.5f, res = 0;
    if (best >= 0 && best < 64) {
        u32 e = 0x803B24F0u + 0x30u * (u32)best;
        memcpy(name, ramp(e), 32); name[32] = 0;
        for (int i = 0; name[i]; i++) if ((u8)name[i] < 32 || (u8)name[i] > 126) { name[i] = 0; break; }
        f = rf(e + 32); res = rf(e + 40);
    }
    float frac = 1.0f / (1.0f + 2.1f * (res > 0 ? res : 0));
    snprintf(g_surface, sizeof g_surface, "Surface: %s%s      speed now %.1f\nfriction %.2f, resistance %.2f, top speed ~%.0f (%.0f%%)",
             name, where, sp, f, res, 61.0f * frac, 100 * frac);
}

bool hud_wanted(void) { return g_tool.hud_coords || g_tool.hud_speed || g_tool.hud_boost || g_tool.hud_splits; }
/* tool.c tool_tick (GL thread, every frame of a race, with or without the HUD drawn): splits and surface */
void hud_tick(void) {
    if (!g_best_loaded) hud_splits_load();
    u32 k = tool_player_kart(), ent = tool_player_entity(k);
    if (!k) { g_surface[0] = 0; return; }
    surface(k);
    char key[24]; snprintf(key, sizeof key, "track%d", tool_npoly());
    if (ent) splits_update(ent, key);
}
void hud_draw(float px, float py, float pw, float ph, float w43) {
    P0 = px; P1 = py; PW = pw; PH = ph; W43 = w43;
    u32 k = tool_player_kart(), ent = tool_player_entity(k);
    if (!k || !g_tool.game_ui) return;                                  /* (Game UI off hides ours too) */
    float chh = 14;
    if (g_tool.hud_coords) {
        float x0 = 14, top = 516, width = 9 * 11 + 8, height = 3 * chh + 2 * 5 + 10;
        ui_hud_rect(hx(x0 - 5), hy(top + 5), hx(x0 - 5 + width), hy(top - height + 5), 0x00000090);
        static const u32 C[3] = {0xFF6E6EFF, 0x78FF78FF, 0x78AAFFFF};
        for (int i = 0; i < 3; i++) {
            char b[32]; snprintf(b, sizeof b, "%c %.1f", "XYZ"[i], rf(k + 0x1F0 + 4 * (u32)i));
            ui_hud_text(hx(x0), hy(top - (float)i * (chh + 5)), hs(chh), C[i], b);
        }
    }
    if (g_tool.hud_boost && ent) {
        float v = r32(ent + 0xAF4) == 6 ? rf(ent + 0xAF0) : 0;
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        float x0 = 14, top = 446, bw = 86, bh = 12, height = bh + chh + 18;
        ui_hud_rect(hx(x0 - 5), hy(top + 5), hx(x0 + bw + 5), hy(top - height + 5), 0x00000090);
        ui_hud_rect(hx(x0), hy(top - 2), hx(x0 + bw), hy(top - 2 - bh), 0x402040FF);
        if (v > 0) ui_hud_rect(hx(x0), hy(top - 2), hx(x0 + bw * v), hy(top - 2 - bh), 0xFF70E0FF);
        char b[16]; snprintf(b, sizeof b, "%.3f", v);
        ui_hud_text(hx(x0), hy(top - 2 - bh - 4), hs(chh), 0xFFB0F0FF, b);
    }
    if (g_tool.hud_speed) {
        float v[3] = {rf(k + 0x210), rf(k + 0x214), rf(k + 0x218)}, sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        char b[16]; snprintf(b, sizeof b, "%.0f", sp);
        float size = hs(26), w = ui_hud_text_w(size, b);
        ui_hud_text(hx(84) - w / 2, hy(378), size, speed_rgb(sp), b);
    }
    if (g_tool.hud_splits && ent) {
        if (SP.over && r32(ent + 0xAA0) >= 3) end_table();
        else splits_draw(ent);
    }
}
void hud_panel(bool* ch) {
    *ch |= ui_check("Coordinates", &g_tool.hud_coords); ui_same_line();
    *ch |= ui_check("Speed", &g_tool.hud_speed); ui_same_line();
    *ch |= ui_check("Pixie dust", &g_tool.hud_boost); ui_same_line();
    *ch |= ui_check("Splits", &g_tool.hud_splits);
    ui_tooltip("Coordinates: your X / Y / Z, top-left. Speed: under the speed meter (full 3D speed).\n"
               "Pixie dust: what is left of your boost. Splits: time between checkpoints against your best\n"
               "on this track (green faster, red slower); the results screen gets every lap's splits.");
    *ch |= ui_check("Game UI", &g_tool.game_ui);
    ui_tooltip("Off: the game's HUD, its menus and the tool's HUD are hidden (the panel stays).");
    if (g_surface[0]) ui_text(g_surface);
}
