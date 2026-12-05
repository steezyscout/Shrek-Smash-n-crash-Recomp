/* THE SNC TOOL: CAMERA AND GAME CHANGES (game thread). Ported from shrek_collision_tools camfx.py, wholemap.py,
   monkey.py, mounts.py, animview.py. The Dolphin tool patched code words; here the same is done with hooks.
   - Boost FOV off: every character's m_fFOVWarpMax (EntityStaticCharacter +0x98, stock 30; list [0x802B3830]
     +0x50 + 4 x type) = 0, so the chase camera's FOV stays 74 when boosting. Back on: their own values.
   - Bump shake off: the CameraShake player effect's only way to the camera, 0x800513D4(player, amount, time), returns
     at once (hook). Level-scripted CameraFX shakes stay.
   - Whole map: the level renderer 0x8014CE5C keeps everything: the cell range = the whole 16 x 16 grid (hook
     0x8014D114: [r1+0x20] = 0, r17 = 15, r19 = 0, r15 = 15), the frustum test 0x80144858 -> 0 (inside), the occluder
     test 0x8014C48C -> 1 (visible), entities' box tests 0x801449D8 -> 0 / 0x8014C5A8 -> 1, racers'
     RwCameraFrustumTestSphere 0x801053F0 -> 2 (inside); the native visibility pass (nvis.c) steps aside.
   - Draw distance: every instance record's own limit ([scene +0x11D0], count +0x11CC, 0x18 bytes: +0x10 distance^2;
     scene = [[0x80303F1C] + 4]) scaled (x1.5 .. x5) or unlimited (then also the entities' own distance: the skip at
     0x8014D53C is jumped over).
   - Suicidal Monkey: the cut item (type 14) uses the Dwarf Tossa case with its own interaction 20 (hook 0x800530CC:
     r30 == 14 -> r3 = r31, r4 = 20, continue at 0x80053244), its release event 5 throws (hook 0x80047768 -> 0x800477C4),
     and every item probability set (EntityStaticPickupProbability 0x802B5A30: +0x50 type, +0x54 %; 13 entries a set)
     gets the monkey in place of the 0% Clobberin' Time with half of Dwarf Tossa's chance. Re-applied every race.
   - Mount swap: the mount table 0x803450B0 (12 EntityStaticCar pointers by character) entries 4 (Puss in Boots,
     'mountbull') and 9 (Three Little Pigs, 'mountflyingcarpet') exchanged: from the next race.
   - Animation viewer: any clip of the player's character / mount (tool_clips.h). Full-body clips: the game's handle
     maker 0x80072D80(animation set, name, heap [0x80303FB4]) makes a handle per model (rider set player +0x27C, mount
     set car +0x118) in the logic update; it takes the idle handle's settings, time 0, and goes into slot 0 (player
     +0x2C0 / car +0x1C4) for two plays, then the idle handles come back. Upper-body clips (fewer channels than idle):
     the interaction player 0x8004B2F0(player, interaction, 0) with a borrowed EntityStaticCharacterInteraction entry
     (0x802B3960: +0x50 interaction, +0x54 character, +0x58 clip name) pointed at the clip's name for that call. */
#include "tool_int.h"
#include "tool_clips.h"

#include <ctype.h>

#ifndef SNC_TOOL_DLL
bool g_tool_wholemap_on;                                          /* nvis.c: the native visibility pass steps aside */
#else
extern bool g_tool_wholemap_on;                                   /* (the game program's: toolapi.h) */
#endif
#define NAME_BUF 0x80002ED0u                                      /* a clip name for the game (unused low memory) */

static char g_gmsg[128];
static u32 g_gmsg_until;
static void gsay(const char* m) { snprintf(g_gmsg, sizeof g_gmsg, "%s", m); g_gmsg_until = g_game_frame + 180; }

/* ---- boost FOV ---- */
static struct { u32 c; float v; } g_fov[32];
static int g_nfov;
static void camfx_step(void) {
    u32 lst = rok(0x802B3830u);
    if (!ok(lst, 0x50 + 4 * 32)) return;
    for (u32 t = 0; t < 32; t++) {
        u32 c = r32(lst + 0x50 + 4 * t);
        if (!ok(c, 0xAC)) break;
        u32 nm = r32(c + 0xA8);
        if (!ok(nm, 8) || memcmp(ramp(nm), "models|", 7)) break;
        int i = 0; while (i < g_nfov && g_fov[i].c != c) i++;
        float cur = rf(c + 0x98);
        if (i == g_nfov) { if (g_nfov == 32) break; g_fov[g_nfov].c = c; g_fov[g_nfov].v = cur > 0 ? cur : 30.0f; g_nfov++; }
        float want = g_tool.boost_fov ? g_fov[i].v : 0.0f;
        if (cur != want) { wf(c + 0x98, want); if (getenv("SNC_TOOLLOG")) fprintf(stderr, "tool: character %u FOV warp %.1f\n", t, want); }
    }
}

/* ---- draw distance ---- */
/* the one in use: photo mode's "Draw the whole level" (default on) makes it unlimited while photo mode is on - from a
   camera up high or far away every piece is past the game's own limits (user 2026-11-23, Suburbs) */
static int drawdist_now(void) { return tool_photo_active() && g_tool.photo_far ? TOOL_NDIST - 1 : g_tool.drawdist; }
static struct { u32 sc, recs, n; float* orig; int mult; } g_dd;      /* mult: index written (0 = the game's) */
static void drawdist_step(void) {
    int dd = drawdist_now();
    u32 a = rok(0x80303F1Cu), sc = ok(a, 8) ? r32(a + 4) : 0;
    u32 recs = ok(sc, 0x11D4) ? r32(sc + 0x11D0) : 0, n = ok(sc, 0x11D4) ? r32(sc + 0x11CC) : 0, grid = ok(sc, 8) ? r32(sc + 4) : 0;
    if (!ok(recs, 0x18 * n) || !n || n >= 0x4000 || !ok(grid, 4) || r32(grid) != 16) { free(g_dd.orig); memset(&g_dd, 0, sizeof g_dd); return; }
    if (g_dd.orig && (g_dd.sc != sc || g_dd.recs != recs || g_dd.n != n)) { free(g_dd.orig); memset(&g_dd, 0, sizeof g_dd); }
    float m = TOOL_DIST[dd];
    if (g_dd.orig) {                                               /* still ours? (rebuilt by the game: read again) */
        float wrote = g_dd.mult == TOOL_NDIST - 1 ? 1e12f : g_dd.orig[0] * TOOL_DIST[g_dd.mult] * TOOL_DIST[g_dd.mult];
        if (fabsf(rf(recs + 0x10) - wrote) > 1e-3f * fmaxf(1.0f, wrote)) { free(g_dd.orig); memset(&g_dd, 0, sizeof g_dd); }
    }
    if (!g_dd.orig) {
        if (dd == 0) return;
        g_dd.orig = (float*)malloc(sizeof(float) * n);
        for (u32 k = 0; k < n; k++) g_dd.orig[k] = rf(recs + 0x18 * k + 0x10);
        g_dd.sc = sc; g_dd.recs = recs; g_dd.n = n; g_dd.mult = 0;
    }
    if (g_dd.mult == dd) return;
    for (u32 k = 0; k < n; k++) wf(recs + 0x18 * k + 0x10, m == 0 ? 1e12f : g_dd.orig[k] * m * m);
    g_dd.mult = dd;
    if (getenv("SNC_TOOLLOG")) fprintf(stderr, "tool: draw distance x%g on %u instances\n", m, n);
}

/* ---- Suicidal Monkey: item probability sets ---- */
#define PROB_CLASS 0x802B5A30u
static void monkey_probs(bool on) {
    u32 pr[512]; int np = 0;
    const u8* ram = g_m.cpu->ram;
    for (u32 o = 0x1000000; o + 0x58 < SNC_GAME_RAM && np < 512; o += 4) {
        if (ram[o] != 0x80 || ram[o + 1] != 0x2B || ram[o + 2] != 0x5A || ram[o + 3] != 0x30) continue;
        u32 a = 0x80000000u + o, t = r32(a + 0x50);
        float p = rf(a + 0x54);
        if (t >= 1 && t <= 16 && p >= 0 && p <= 100) pr[np++] = a;
    }
    int changed = 0;
    for (int s = 0; s + 13 <= np; s += 13) {
        u32 ent[17] = {0}; int distinct = 0; float sum = 0;
        for (int k = 0; k < 13; k++) { u32 t = r32(pr[s + k] + 0x50); if (!ent[t]) distinct++; ent[t] = pr[s + k]; sum += rf(pr[s + k] + 0x54); }
        if (distinct != 13 || fabsf(sum - 100) > 0.1f) continue;
        u32 d = ent[13];
        if (on && ent[15] && !ent[14] && d) {
            u32 m = ent[15];
            if (rf(m + 0x54) != 0.0f) continue;                       /* Clobberin' Time has a chance here: leave it */
            float half = rf(d + 0x54) / 2;
            wf(d + 0x54, half); wf(m + 0x54, half); w32(m + 0x50, 14);
            changed++;
        } else if (!on && ent[14] && d) {
            u32 m = ent[14];
            wf(d + 0x54, rf(d + 0x54) + rf(m + 0x54)); wf(m + 0x54, 0); w32(m + 0x50, 15);
            changed++;
        }
    }
    if (getenv("SNC_TOOLLOG")) fprintf(stderr, "tool: monkey %s in %d item sets\n", on ? "in" : "out", changed);
}

/* ---- mount swap ---- */
static int mount_state(void) {                                    /* 0 normal, 1 swapped, -1 unknown */
    u32 a = rok(0x803450B0u + 16), b = rok(0x803450B0u + 36);
    char ma[48] = "", mb[48] = "";
    u32 na = ok(a, 0x70) ? r32(a + 0x6C) : 0, nb = ok(b, 0x70) ? r32(b + 0x6C) : 0;
    if (ok(na, 47)) { memcpy(ma, ramp(na), 47); ma[47] = 0; }
    if (ok(nb, 47)) { memcpy(mb, ramp(nb), 47); mb[47] = 0; }
    for (int i = 0; ma[i]; i++) ma[i] = (char)tolower((u8)ma[i]);
    for (int i = 0; mb[i]; i++) mb[i] = (char)tolower((u8)mb[i]);
    if (strstr(ma, "mountbull") && strstr(mb, "mountflyingcarpet")) return 0;
    if (strstr(ma, "mountflyingcarpet") && strstr(mb, "mountbull")) return 1;
    return -1;
}
static void mounts_step(bool on) {
    int st = mount_state();
    if (st < 0 || st == (on ? 1 : 0)) return;
    u32 a = r32(0x803450B0u + 16), b = r32(0x803450B0u + 36);
    w32(0x803450B0u + 16, b); w32(0x803450B0u + 36, a);
    if (getenv("SNC_TOOLLOG")) fprintf(stderr, "tool: mount table %s\n", on ? "swapped" : "back");
}

/* ---- animation viewer ---- */
static int g_clip_idx[16];
static volatile int g_anim_ask;
static struct { u32 p, car, slot[2], old[2]; int n; u32 until; } g_anim;
static u32 fnv_lower(const char* s) { u32 x = 0x811C9DC5u; for (; *s; s++) { x ^= (u8)tolower((u8)*s); x *= 0x01000193u; } return x; }
static u32 player_char(u32* pp) {
    u32 p = tool_player_entity(tool_player_kart());
    if (pp) *pp = p;
    return p ? r32(p + 0xA94) : 99;
}
static bool clip_rec_ok(u32 r) {
    if (!ok(r, 0x20) || r32(r + 0x10) >> 16 != 1 || !ok(r32(r + 0x14), 4)) return false;
    u32 n = r32(r + 4); float s = rf(r + 8);
    return n > 0 && n < 256 && s > 0 && s < 100;
}
/* the model's clip record for a hash (walking the table around the idle clip), and its looping idle handles */
static u32 model_rec(u32 base, u32 hash, u32* hs, int* nh) {
    if (nh) *nh = 0;
    u32 h0 = rok(base);
    if (!ok(h0, 0x18)) return 0;
    u32 idle = r32(h0 + 0x14);
    if (!ok(idle, 0x20)) return 0;
    if (hs) for (u32 k = 0; k < 64 && *nh < 8; k++) {
        u32 h = rok(base + 4 * k);
        if (ok(h, 0x18) && r32(h + 0x14) == idle && r32(h + 0x10) >> 16 == 0x7FFF) hs[(*nh)++] = h;
    }
    u32 a = idle;
    while (clip_rec_ok(a - 0x20)) a -= 0x20;
    for (int i = 0; i < 200 && clip_rec_ok(a); i++, a += 0x20) if (r32(a) == hash) return a;
    return 0;
}
static u32 find_inter(u32 ch) {                                   /* an interaction entry to borrow */
    static const u32 BORROW[5] = {1, 2, 22, 23, 24};
    u32 found[5] = {0}; int cnt[5] = {0};
    const u8* ram = g_m.cpu->ram;
    for (u32 o = 0; o + 0x5C < SNC_GAME_RAM; o += 4) {
        if (ram[o] != 0x80 || ram[o + 1] != 0x2B || ram[o + 2] != 0x39 || ram[o + 3] != 0x60) continue;
        u32 a = 0x80000000u + o;
        if (r32(a + 0x54) != ch) continue;
        for (int i = 0; i < 5; i++) if (r32(a + 0x50) == BORROW[i]) { found[i] = a; cnt[i]++; }
    }
    for (int i = 0; i < 5; i++) if (cnt[i] == 1) return found[i];
    return 0;
}
static void anim_play(CPUState* c, u32 p) {
    u32 ch = r32(p + 0xA94);
    if (ch >= sizeof TOOL_CLIPS / sizeof TOOL_CLIPS[0]) { gsay("No clip list for this character"); return; }
    const ToolClip* cl = &TOOL_CLIPS[ch].c[g_clip_idx[ch] % TOOL_CLIPS[ch].n];
    u32 car = r32(p + 0xABC);
    if (!ok(car, 0x1C8)) { gsay("Player not found"); return; }
    u32 h = fnv_lower(cl->play);
    size_t L = strlen(cl->play); if (L > 31) L = 31;
    for (size_t i = 0; i < 32; i++) g_m.cpu->ram[NAME_BUF - 0x80000000u + i] = i < L ? (u8)cl->play[i] : 0;
    u32 mhs[8]; int nmh = 0;
    u32 rr = cl->rider ? model_rec(p + 0x2C0, h, NULL, NULL) : 0;
    u32 mr = cl->mount ? model_rec(car + 0x1C4, h, mhs, &nmh) : 0;
    if (!nmh) mr = 0;
    u32 ridle = r32(p + 0x2C0);
    if (rr && ok(ridle, 0x18) && r32(rr + 4) < r32(r32(ridle + 0x14) + 4)) {   /* upper body: an interaction */
        u32 e = find_inter(ch);
        if (!e) { gsay("No interaction entry to borrow"); return; }
        u32 inter = r32(e + 0x50), old = r32(e + 0x58);
        w32(e + 0x58, NAME_BUF);
        u32 args[3] = {p, inter, 0};
        tool_call_guest(c, 0x8004B2F0u, args, 3);
        w32(e + 0x58, old);
        char b[96]; snprintf(b, sizeof b, r32(p + 0xAC4) == inter ? "Playing %s (on the rider)" : "%s did not start", cl->label);
        gsay(b);
        return;
    }
    u32 heap = rok(0x80303FB4u);
    u32 slots[2], sets[2], recs[2]; int nj = 0;
    if (rr) { slots[nj] = p + 0x2C0; sets[nj] = r32(p + 0x27C); recs[nj] = rr; nj++; }
    if (mr) { slots[nj] = car + 0x1C4; sets[nj] = r32(car + 0x118); recs[nj] = mr; nj++; }
    if (!nj) { char b[96]; snprintf(b, sizeof b, "%s: clip not found on the models", cl->label); gsay(b); return; }
    u32 hnd[2];
    for (int j = 0; j < nj; j++) { u32 args[3] = {sets[j], NAME_BUF, heap}; hnd[j] = tool_call_guest(c, 0x80072D80u, args, 3); }
    float secs = 0;
    g_anim.n = 0;
    for (int j = 0; j < nj; j++) {
        u32 old = r32(slots[j]);
        if (!ok(hnd[j], 0x24) || r32(hnd[j] + 0x14) != recs[j] || !ok(old, 0x24)) { gsay("The game could not make the clip"); return; }
    }
    for (int j = 0; j < nj; j++) {
        u32 old = r32(slots[j]), n = hnd[j];
        wf(n, 0); for (u32 o = 4; o < 0xC; o += 4) w32(n + o, r32(old + o));
        wf(n + 0xC, 0); w32(n + 0x10, r32(old + 0x10));
        w32(n + 0x1C, r32(old + 0x1C)); w32(n + 0x20, r32(old + 0x20));
        g_anim.slot[g_anim.n] = slots[j]; g_anim.old[g_anim.n] = old; g_anim.n++;
        float s = rf(recs[j] + 8); if (s > secs) secs = s;
    }
    for (int j = 0; j < nj; j++) w32(slots[j], hnd[j]);
    g_anim.p = p; g_anim.car = car;
    float hold = 2 * secs > 2.5f ? 2 * secs : 2.5f;
    g_anim.until = g_game_frame + (u32)(hold * 60);
    char b[96]; snprintf(b, sizeof b, "Playing %s (stand still)", cl->label); gsay(b);
}
static void anim_restore(void) {
    if (!g_anim.n) return;
    u32 p = g_anim.p, car = g_anim.car;
    if (ok(p, 0xAC0) && r32(p) == CLASS_PLAYER && r32(p + 0xABC) == car) {
        for (int j = 0; j < g_anim.n; j++) w32(g_anim.slot[j], g_anim.old[j]);
        u32 bases[2] = {p + 0x2C0, car + 0x1C4};
        for (int b = 0; b < 2; b++) { u32 hs[8]; int nh = 0; model_rec(bases[b], 0, hs, &nh); for (int i = 0; i < nh; i++) { wf(hs[i], 0); wf(hs[i] + 0xC, 0); } }
    }
    g_anim.n = 0;
}
void game_anim_logic(CPUState* c, u32 player) {
    if (!g_anim_ask) return;
    u32 p; player_char(&p);
    if (!p || player != p) return;
    g_anim_ask = 0;
    if (tool_net_on()) return;
    if (g_anim.n) anim_restore();
    anim_play(c, p);
}

/* ---- per game frame ---- */
static u32 g_race_key, g_race_at;
static bool g_monkey_done, g_monkey_was;
void game_frame(void) {
    bool net = tool_net_on();
    {   static int at = -1, idx; if (at < 0) { const char* e = getenv("SNC_TOOLANIM"); at = e ? atoi(e) : 0; idx = e && strchr(e, ':') ? atoi(strchr(e, ':') + 1) : 0; }
        if (at > 0 && g_game_frame == (u32)at) { u32 p; u32 ch = player_char(&p); if (ch < 16) g_clip_idx[ch] = idx; g_anim_ask = 1; }   /* tests: SNC_TOOLANIM=frame:clip */
        static char last[128]; if (getenv("SNC_TOOLLOG") && g_gmsg[0] && strcmp(last, g_gmsg)) { snprintf(last, sizeof last, "%s", g_gmsg); fprintf(stderr, "tool: game message '%s'\n", g_gmsg); }
    }
    g_tool_wholemap_on = g_tool.wholemap;
    drawdist_step();                                               /* (every frame: photo mode switches it) */
    if (g_gmsg[0] && (s32)(g_game_frame - g_gmsg_until) > 0) g_gmsg[0] = 0;
    if (g_anim.n && (s32)(g_game_frame - g_anim.until) > 0) anim_restore();
    if (g_game_frame % 30 == 0) {
        camfx_step();
        if (!net) mounts_step(g_tool.mswap);
    }
    /* item sets: every race (they live in the game heap), and when the setting changes */
    u32 w = rok(0x803EDA74u), key = ok(w, 0x10) ? r32(w + 0x0C) : 0;
    if (key != g_race_key) { g_race_key = key; g_race_at = g_game_frame; g_monkey_done = false; }
    if (key && !net && (!g_monkey_done || g_monkey_was != g_tool.monkey) && g_game_frame - g_race_at > 120) {
        if (g_tool.monkey || g_monkey_done) monkey_probs(g_tool.monkey);
        g_monkey_done = true; g_monkey_was = g_tool.monkey;
    }
}

/* ---- hooks (false = run the original) ---- */
bool game_hook(CPUState* c, u32 a) {
    switch (a) {
    case 0x800513D4u: if (!g_tool.bump_shake) { c->pc = c->lr; return true; } return false;
    case 0x80144858u: case 0x801449D8u: if (g_tool.wholemap) { c->gpr[3] = 0; c->pc = c->lr; return true; } return false;
    case 0x8014C48Cu: case 0x8014C5A8u: if (g_tool.wholemap) { c->gpr[3] = 1; c->pc = c->lr; return true; } return false;
    case 0x801053F0u: if (g_tool.wholemap) { c->gpr[3] = 2; c->pc = c->lr; return true; } return false;
    case 0x8014D114u:
        if (g_tool.wholemap) {
            u32 sp = (u32)c->gpr[1];
            if (ok(sp + 32, 4)) { w32(sp + 32, 0); c->gpr[17] = 15; c->gpr[19] = 0; c->gpr[15] = 15; }
        }
        return false;
    case 0x8014D53Cu: if (TOOL_DIST[drawdist_now()] == 0) { c->pc = 0x8014D540u; return true; } return false;
    case 0x800530CCu:
        if (g_tool.monkey && !tool_net_on() && (u32)c->gpr[30] == 14) { c->gpr[3] = c->gpr[31]; c->gpr[4] = 20; c->pc = 0x80053244u; return true; }
        return false;
    case 0x80047768u: if (g_tool.monkey && !tool_net_on()) { c->pc = 0x800477C4u; return true; } return false;
    default: return false;
    }
}

/* ---- panel ---- */
/* the panel's Camera tab */
void camera_panel(bool* ch) {
    *ch |= ui_check("Boost FOV", &g_tool.boost_fov);
    ui_tooltip("Off: the camera's field of view no longer widens at boost speed (200-250 km/h).");
    ui_same_line();
    *ch |= ui_check("Bump shake", &g_tool.bump_shake);
    ui_tooltip("Off: bumps (walls, racers, hits) no longer shake the camera. The level's own shakes stay.");
    *ch |= ui_check("Whole map", &g_tool.wholemap);
    ui_tooltip("Draws the track's scenery, entities and racers all around, not only what the camera looks at\n"
               "(for photo mode or freefly; costs more).");
    ui_same_line();
    *ch |= ui_check("Void fill", &g_tool.void_fill);
    ui_tooltip("Clears the picture to dark green every frame: outside the sky box old frames no longer smear.");
    {   static const char* NM[TOOL_NDIST] = {"game", "x1.5", "x2", "x3", "x5", "unlimited"};
        char b[48]; snprintf(b, sizeof b, "Draw distance: %s", NM[g_tool.drawdist]);
        if (ui_button(" - ") && g_tool.drawdist > 0) { g_tool.drawdist--; *ch = true; }
        ui_same_line();
        if (ui_button(" + ") && g_tool.drawdist < TOOL_NDIST - 1) { g_tool.drawdist++; *ch = true; }
        ui_same_line(); ui_text(b);
        ui_tooltip("Scales every scenery piece's own draw distance (unlimited: entities too).");
    }
}
/* the panel's Game tab */
void game_panel(bool* ch) {
    if (tool_net_on()) ui_text_dim("(Suicidal Monkey, mount swap and the animation viewer are off in online play.)");
    *ch |= ui_check("Suicidal Monkey", &g_tool.monkey);
    ui_tooltip("Restores the cut item: it can come out of item boxes (half of Dwarf Tossa's chance) and is thrown like the dwarf.");
    *ch |= ui_check("Mount swap", &g_tool.mswap);
    ui_tooltip("Puss in Boots rides the Flying Carpet and the Three Little Pigs the Bull (from the next race).");
    ui_separator();
    ui_text("Animation");
    u32 p; u32 chr = player_char(&p);
    if (chr < sizeof TOOL_CLIPS / sizeof TOOL_CLIPS[0]) {
        int n = TOOL_CLIPS[chr].n, i = g_clip_idx[chr] % n;
        const ToolClip* cl = &TOOL_CLIPS[chr].c[i];
        if (ui_button(" < ")) g_clip_idx[chr] = (i + n - 1) % n;
        ui_same_line();
        if (ui_button(" > ")) g_clip_idx[chr] = (i + 1) % n;
        ui_same_line();
        if (ui_button("Play")) { g_anim_ask = 1; gsay("Waiting for the game..."); }
        char b[160];
        snprintf(b, sizeof b, "%s  %s%.1f s, %s%s%s  [%d/%d]", cl->label, cl->unused ? "UNUSED, " : "", cl->secs,
                 cl->rider ? "rider" : "", cl->rider && cl->mount ? "+" : "", cl->mount ? "mount" : "", i + 1, n);
        ui_text(b);
    } else ui_text_dim(p ? "No clip list for this character." : "(in a race only)");
    if (g_gmsg[0]) ui_text_dim(g_gmsg);
}
