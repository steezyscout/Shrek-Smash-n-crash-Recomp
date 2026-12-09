/* Track packs' gates and the AI racers' way round them (level editor plan, Phase 5: "gate -> route change", 2026-12-03).
   A gate (a mover: an EntityWorldAnimation of the pack) on a way the racing line has another way round: while it is
   shut, the racing-line link it stands on has bit 15 of its last field set, which the AI's route planner skips (the
   A* at 0x8018BDA4; race positions still use the link, 0x8018DB64); open, the bit is clear. Whenever a gate opens or
   shuts every AI racer plans its way again (else one that planned through it drives into it shut).
   Hooks:
     0x80099F38 EntityWorldAnimation_Input_ResumeForward (a gate opens), 0x80099F88 ..._ResumeBackward (it shuts):
       r3 the entity; its position at +0x80 / +0x88 (x, z: the exporter's game space) says which gate it is;
     0x8000C880 an AI racer's update: r3 its controller; +132 its route planner (0 until its first plan of a race: a
       new race), +136 the checkpoint it last planned for (it plans when the racer's checkpoint differs: -1 there
       makes it plan this update).
   The racing line (0x8032819C: the .path as loaded): +0 section count, +8 a table of u16 offsets (from the start)
   of each section's links (from its +6), 12 bytes each {route, start node << 8 | target, direction x3, distance:
   bit 15 = not for the AI's plans}, ended by 0xFFFF.
   gates.txt of a track pack (written by tools/trackbuild.py gates_file):
     level <name>                            the pack's level (R_...): its gates apply only while it is raced
     gate <x> <z> <open> <section> <link>    a gate at (x, z), open at the start (1) or shut (0), on that link
   splits.txt of a track pack (racing-line splits drawn by hand with odds, UX 13; tools/trackbuild.py splits_file):
     level <name>                            the pack's level
     fork <section> <link>                   a fork: the race route's link there
     split <section> <link> <odds>           a split leaving there: its link, how often (%) the AI racers take it
   Each time an AI racer starts a route plan (0x8016CC00, its planner) it rolls one way at each fork (the odds; the way
   on takes the rest); in its own update and in its own route search's steps (0x8018C1D8 -> 0x8018BDA4, r4 the search's
   slot = its planner's +0x54 job's +0xC) the other ways there are marked with bit 15, so it keeps off them (the game's
   route costs did not decide a split as asked: 2026-12-08, asked 25 %, taken 15 of 15). The roll is the same on every
   machine (level, racer, its plans, races begun): no random state of the host's.
   A racer that asks for a respawn (custom tracks only, 2026-12-09, user: "if a bot happens to skip one of the points
   on the split racing line, it ... respawns to try to correct itself instead of continuing to the nearest racing
   line"): the AI asks for one when its progress along its planned route stays too low (its planner [ctl+132]: +132
   the progress kept as a running mean (0x8016B418: x 0.95 + +128 x 0.5 x dt), below its settings' [+104]+44 the stuck
   state 0x80328154 (0x8016A944) sets +68 = 1, which the update reads at 0x8000CEF8 (its AI component = planner+48,
   +20) and respawns the racer, 0x800465C4). A racer that skipped a point of its route is behind its plan, not
   stuck: on a pack's level, when the racer's kart is upright, moving (faster than REPLAN_SPEED, or REPLAN_MOVED
   from where it was REPLAN_SNAP..2 x REPLAN_SNAP fields ago: turning round slowly, backing off a loop) and on the
   racing line (a node within REPLAN_NEAR sideways, REPLAN_RISE up or down), the ask is dropped and the racer plans
   its way again from where it is (+136 = -1), its progress back at its settings' start value ([+104]+40). Asks
   less than REPLAN_GAP fields apart are one spell: after REPLAN_SPELL fields of it the racer respawns as the game
   does; a kart that is not moving respawns at once (stuck against something). SNC_AIREPLAN=0 turns it off (tests).
   The racing line's looseness (custom tracks only, 2026-12-09, user: "Make AI more dynamic on how loosely they follow
   the path ... have a setting on the racing line which is like the "Width" option"): loose.txt of a track pack
   (tools/trackbuild.py loose_file) gives racing-line nodes a width each side ("node <index> <width>"). While an AI
   racer looks ahead along its route (0x8016CD50: where to steer, 0x8016AD48: its items' aim; they read the nodes'
   places, and run apart from the racer's update 0x8000C880, so it has to be there) those nodes are moved across the line (square to the node's way) by width x the
   racer's own drift there (a smooth wave over the ground, its phases from the level, the racer's slot and the races
   begun: the same on every machine), so each racer drives its own line within the widths; they are put back at those
   functions' returns (0x8016B224, 0x8016D0DC), so nothing else (race positions, respawns, the player) sees them
   moved. SNC_AILOOSE=0 turns it off (tests);
   SNC_AILOOSELOG=1 logs every AI racer's way across the line (signed, + to the right) and the drift it was given
   there, every 30th field (tests).
   SNC_AIGATE=0 turns it off (tests); SNC_AIGATELOG=1 logs gates opening / shutting, AI racers planning again and their
   splits' rolls (and the respawns dropped). */
#include "machine.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_PTR 0x8032819Cu
#define NEW_RACE_GAP 600u          /* fields: a gate's opening this recently (the level's start) survives a new race's reset */

typedef struct { char level[40]; float x, z; int open0, sec, link; int open; u64 ev; } Gate;
static Gate* g_gate;
static int g_n, g_cap, g_on = -1, g_log;
static u32 g_gen = 1;              /* bumped when a gate opens or shuts: AI racers that saw an older one plan again */
static struct { u32 ctl, gen; } g_ctl[16];
static u64 g_reset;
typedef struct { char level[40]; int sec, link; float pc; } Way;   /* pc < 0: the race route's link at the fork */
static Way* g_way;
static int g_wn, g_wcap;
static struct { u32 ctl, planner, plans; int pick[64]; } g_rk[16];   /* an AI racer: its planner, plans begun, the way rolled at each fork (by its line's index & 63) */
static u32 g_smatch, g_smiss;
static u32 g_races;
static u64 g_sreset;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 8 | p[1]; }
static void w16(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
const char* ailoop_race_level(void);   /* ailoop.c: the level being raced */

static bool on(void) {
    if (g_on < 0) { const char* e = getenv("SNC_AIGATE"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_AIGATELOG") != NULL; }
    return (g_n || g_wn) && g_on;
}

/* a pack folder's gates.txt (mods.c, for every pack) */
static void splits_load(const char* packdir);
static void loose_load(const char* packdir);
void aigate_load(const char* packdir) {
    splits_load(packdir);
    loose_load(packdir);
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/gates.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Gate G;
        memset(&G, 0, sizeof G);
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (sscanf(line, "gate %f %f %d %d %d", &G.x, &G.z, &G.open0, &G.sec, &G.link) == 5 && level[0]) {
            memcpy(G.level, level, sizeof G.level);
            G.open = G.open0;
            if (g_n == g_cap) { g_cap = g_cap ? g_cap * 2 : 8; g_gate = (Gate*)realloc(g_gate, sizeof *g_gate * (size_t)g_cap); }
            g_gate[g_n++] = G;
            n++;
        }
    }
    fclose(f);
    fprintf(stderr, "aigate: %s: %d gate(s) on %s%c", packdir, n, level, 10);
}

/* a pack folder's splits.txt (aigate_load) */
static void splits_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/splits.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Way W;
        memset(&W, 0, sizeof W);
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (!level[0]) continue;
        if (sscanf(line, "fork %d %d", &W.sec, &W.link) == 2) W.pc = -1;
        else if (sscanf(line, "split %d %d %f", &W.sec, &W.link, &W.pc) == 3) { if (W.pc < 0) W.pc = 0; n++; }
        else continue;
        memcpy(W.level, level, sizeof W.level);
        if (g_wn == g_wcap) { g_wcap = g_wcap ? g_wcap * 2 : 8; g_way = (Way*)realloc(g_way, sizeof *g_way * (size_t)g_wcap); }
        g_way[g_wn++] = W;
    }
    fclose(f);
    fprintf(stderr, "aigate: %s: %d racing-line split(s) on %s%c", packdir, n, level, 10);
}

/* EntityWorldAnimation_Input_ResumeForward / Backward: a pack's gate opens / shuts */
bool aigate_anim(CPUState* c, bool fwd) {
    if (!on()) return false;
    const u32 e = (u32)c->gpr[3];
    if (!okp(e + 0x8C)) return false;
    const float x = rfl(e + 0x80), z = rfl(e + 0x88);
    const char* lv = NULL;
    for (int i = 0; i < g_n; i++) {
        Gate* G = &g_gate[i];
        if (fabsf(G->x - x) > 1.0f || fabsf(G->z - z) > 1.0f) continue;
        if (!lv) lv = ailoop_race_level();
        if (strcasecmp(lv, G->level)) continue;
        G->ev = vi_fields();
        if (G->open != (int)fwd) {
            G->open = fwd;
            g_gen++;
            if (g_log) fprintf(stderr, "aigate: field %llu gate %d at (%.0f, %.0f) %s%c", (unsigned long long)G->ev, i, x, z, fwd ? "opens" : "shuts", 10);
        }
    }
    return false;                                                    /* the game's input goes on */
}

/* the last field (its flags) of a section's link, in the racing line as loaded (0 if not there) */
static u32 sec_link_flags(int sec, int link) {
    const u32 base = r32(PATH_PTR);
    if (!okp(base + 12) || sec < 0 || (u32)sec >= r32(base) || link < 0) return 0;
    const u32 tab = r32(base + 8);
    if (!okp(tab + 2 * (u32)sec)) return 0;
    u32 l = base + r16(tab + 2 * (u32)sec) + 6;
    for (int k = 0; k < link; k++, l += 12)
        if (!okp(l) || r16(l) == 0xFFFFu) return 0;
    if (!okp(l + 12) || r16(l) == 0xFFFFu) return 0;
    return l + 10;
}
/* ... of the gate */
static u32 link_flags(const Gate* G) { return sec_link_flags(G->sec, G->link); }

static u32 mix32(u32 h, u32 v) { h ^= v + 0x9E3779B9u + (h << 6) + (h >> 2); h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16; return h; }

/* the AI racers' rolls at the forks (splits.txt): each racer rolls its way at every fork when it starts a plan
   (aigate_plan); that way is the only one open at its forks (the others get bit 15) in its own update (splits_ai) and in
   its own route search's steps (aigate_search). The game picks a split in both: in the search (Split 1 of the test) and
   in the racer's update (Split 2: the shared roll of a search alone was not kept there, 15 of 15 took a 25 % split).
   One roll per racer and plan, the same in both, so its plan never finds its way shut by another racer's roll (that
   made it plan again and roll again: the less taken way lost out, 25 % taken 2 of 32 times). */
static int sp_racer(u32 ctl) {
    int k = 0;
    while (k < 16 && g_rk[k].ctl && g_rk[k].ctl != ctl) k++;
    if (k == 16) { memset(g_rk, 0, sizeof g_rk); k = 0; }
    g_rk[k].ctl = ctl;
    return k;
}
static void sp_apply(int k, const char* lv) {     /* racer k's ways open, the others shut (k < 0 or no roll yet: all open) */
    for (int i = 0; i < g_wn; i++) {
        const Way* F = &g_way[i];
        if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;   /* each fork once: its way-on link's line */
        const int pick = k >= 0 && g_rk[k].plans ? g_rk[k].pick[i & 63] : -1;
        for (int j = 0; j < g_wn; j++) {
            const Way* S = &g_way[j];
            if (S->sec != F->sec || strcasecmp(lv, S->level)) continue;
            const u32 f = sec_link_flags(S->sec, S->link);
            if (!f) continue;
            const u32 v = r16(f), want = pick < 0 || j == pick ? (v & 0x7FFFu) : (v | 0x8000u);
            if (v != want) w16(f, want);
        }
    }
}

/* an AI racer's update, the splits: a new race starts the rolls again; its own ways at the forks */
static void splits_ai(u32 ctl, const char* lv, u64 now) {
    if (r32(ctl + 132) == 0 && now - g_sreset > NEW_RACE_GAP) { g_sreset = now; g_races++; memset(g_rk, 0, sizeof g_rk); }
    sp_apply(sp_racer(ctl), lv);
}

/* an AI racer's route plan (0x8016CC00, r4 its planner: +0x54 its search job, none yet: a new plan starts now; +0x64
   the racer's +0x90): a new roll at each fork of the level raced, the same on every machine (level, racer, its plans,
   races begun) */
bool aigate_plan(CPUState* c) {
    if (!g_wn || !on()) return false;
    const u32 pl = (u32)c->gpr[4];
    if (!okp(pl + 0x68) || r32(pl + 0x54) != 0) return false;
    const u32 rp = r32(pl + 0x64);
    if (!okp(rp)) return false;
    const char* lv = ailoop_race_level();
    const int k = sp_racer(rp - 0x90);
    g_rk[k].planner = pl;
    const u32 n = ++g_rk[k].plans;
    u32 hl = 2166136261u;
    for (const char* p = lv; *p; p++) hl = (hl ^ (u32)(unsigned char)(*p | 0x20)) * 16777619u;
    for (int i = 0; i < g_wn; i++) {
        const Way* F = &g_way[i];
        if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;
        const u32 h = mix32(mix32(mix32(mix32(hl, (u32)k), n), g_races), (u32)F->sec);
        const float roll = (float)(h % 10000u) / 100.0f;      /* 0 .. 99.99 */
        float cum = 0; int pick = i;                          /* (the way on takes what the splits leave) */
        for (int j = 0; j < g_wn; j++) {
            const Way* S = &g_way[j];
            if (S->pc < 0 || S->sec != F->sec || strcasecmp(lv, S->level)) continue;
            cum += S->pc;
            if (roll < cum) { pick = j; break; }
        }
        g_rk[k].pick[i & 63] = pick;
        if (g_log) fprintf(stderr, "aisplit: field %llu racer %d (%08X) plan %u: fork %d -> %s (roll %.2f)%c", (unsigned long long)vi_fields(),
                           k, rp - 0x90, n, F->sec, pick == i ? "way on" : "split", roll, 10);
    }
    return false;
}

/* one step of a route search (0x8018BDA4: r3 the searcher, r4 the search's slot): the ways of the racer whose search it
   is (its planner's job's +0xC is the slot); another search (not a racer's plan): all ways open */
bool aigate_search(CPUState* c) {
    if (!g_wn || !on()) return false;
    const u32 slot = (u32)c->gpr[4];
    int k = 0;
    for (; k < 16 && g_rk[k].ctl; k++) {
        const u32 pl = g_rk[k].planner;
        if (!pl || !okp(pl + 0x58)) continue;
        const u32 job = r32(pl + 0x54);
        if (okp(job + 0x10) && r32(job + 0xC) == slot) break;
    }
    if (k == 16 || !g_rk[k].ctl) { k = -1; g_smiss++; } else g_smatch++;
    sp_apply(k, ailoop_race_level());
    if (g_log && !((g_smatch + g_smiss) % 3000)) fprintf(stderr, "aisplit: search steps of a racer %u, others %u%c", g_smatch, g_smiss, 10);
    return false;
}

/* an AI racer's ask for a respawn on a pack's level: a new plan instead when it is on the racing line (see the top) */
#define REPLAN_NEAR 45.0f
#define REPLAN_RISE 15.0f
#define REPLAN_GAP 300u
#define REPLAN_SPELL 600u
#define REPLAN_SPEED 8.0f
#define REPLAN_MOVED 4.0f
#define REPLAN_SNAP 30u
static struct { u32 ctl; u64 last, first, snap_f; float snap[3], prev[3]; bool hp; } g_rp[16];
static int g_rpon = -1;
bool ailoop_pack_level(void);
static void replan_not_respawn(u32 ctl) {
    if (g_rpon < 0) {
        const char* e = getenv("SNC_AIREPLAN"); g_rpon = !(e && !strcmp(e, "0"));
        if (g_on < 0) { const char* a = getenv("SNC_AIGATE"); g_on = !(a && !strcmp(a, "0")); g_log = getenv("SNC_AIGATELOG") != NULL; }
    }
    if (!g_rpon || !okp(ctl + 140)) return;
    const u32 pl = r32(ctl + 132);
    if (!okp(pl + 140) || !ailoop_pack_level()) return;
    const u32 e24 = r32(ctl + 24), ent = e24 - 12;
    const u32 car = okp(e24) && okp(ent + 0xABC) ? r32(ent + 0xABC) : 0, k = okp(car + 0x114) ? r32(car + 0x114) : 0;
    if (!okp(k + 0x1F8)) return;
    const float x = rfl(k + 0x1F0), y = rfl(k + 0x1F4), z = rfl(k + 0x1F8), upy = rfl(k + 0x74);
    const u64 now = vi_fields();
    int s = 0;
    while (s < 16 && g_rp[s].ctl && g_rp[s].ctl != ctl) s++;
    if (s == 16) { memset(g_rp, 0, sizeof g_rp); s = 0; }
    if (g_rp[s].ctl != ctl || now < g_rp[s].snap_f) { memset(&g_rp[s], 0, sizeof g_rp[s]); g_rp[s].ctl = ctl; g_rp[s].snap_f = now; }
    if (now - g_rp[s].snap_f >= REPLAN_SNAP || (!g_rp[s].hp && g_rp[s].snap_f == now)) {   /* where the kart was lately */
        memcpy(g_rp[s].prev, g_rp[s].snap, sizeof g_rp[s].prev);
        g_rp[s].hp = g_rp[s].snap_f != now;
        g_rp[s].snap[0] = x; g_rp[s].snap[1] = y; g_rp[s].snap[2] = z; g_rp[s].snap_f = now;
    }
    if (!r32(pl + 68)) return;
    const float vx = rfl(k + 0x210), vy = rfl(k + 0x214), vz = rfl(k + 0x218), sp = sqrtf(vx * vx + vy * vy + vz * vz);
    const float mx = x - g_rp[s].prev[0], my = y - g_rp[s].prev[1], mz = z - g_rp[s].prev[2];
    const float moved = g_rp[s].hp ? sqrtf(mx * mx + my * my + mz * mz) : 0.0f;
    if (!g_rp[s].last || now - g_rp[s].last >= REPLAN_GAP) g_rp[s].first = now;   /* a new spell of asks */
    g_rp[s].last = now;
    const char* why = NULL;
    float best = 1e30f;
    if (!(upy > 0.5f)) why = "tipped";
    else if (!(sp > REPLAN_SPEED) && !(moved > REPLAN_MOVED)) why = "not moving";
    else {
        const u32 path = okp(0x8032819Cu) ? r32(0x8032819Cu) : 0;
        const u32 nn = okp(path + 0xC) ? r32(path + 4) : 0, nd = nn ? r32(path + 0xC) : 0;
        for (u32 i = 0; i < nn && i < 4096 && okp(nd + 16u * i + 4); i++) {
            const u32 xy = r32(nd + 16u * i), zn = r32(nd + 16u * i + 4);
            const float dx = (float)(short)(xy >> 16) - x, dy = (float)(short)(xy & 0xFFFF) - y, dz = (float)(short)(zn >> 16) - z;
            if (fabsf(dy) > REPLAN_RISE) continue;
            const float d = dx * dx + dz * dz;
            if (d < best) best = d;
        }
        if (best > REPLAN_NEAR * REPLAN_NEAR) why = "off the racing line";
    }
    if (!why && now - g_rp[s].first >= REPLAN_SPELL) why = "asked for too long";
    const u32 set = r32(pl + 104);
    if (g_log) fprintf(stderr, "aireplan: field %llu AI %08X asks for a respawn at (%.1f, %.1f, %.1f) up.y %.2f speed %.1f moved %.1f, line %.1f away, "
                       "progress %.2f (+128 %.2f, stuck below %.2f): %s%c", (unsigned long long)now, ctl, x, y, z, upy, sp, moved,
                       best < 1e29f ? sqrtf(best) : -1.0f, rfl(pl + 132), rfl(pl + 128), okp(set + 44) ? rfl(set + 44) : -1.0f,
                       why ? why : "plans again instead", 10);
    if (why) return;
    w32(pl + 68, 0);
    w32(ctl + 136, 0xFFFFFFFFu);                                     /* plans again this update */
    if (okp(set + 44)) w32(pl + 132, r32(set + 40));                 /* its progress as at a plan's start */
}

/* an AI racer's update: the racing line as the gates are now; a racer plans again after a gate opened or shut */
/* ---- the racing line's looseness (loose.txt; see the top) */
typedef struct { char level[40]; int node; float w; } Loose;
static Loose* g_loose;
static int g_ln, g_lcap, g_lon = -1;
static struct { u32 nd; int n; } g_lmoved;          /* the node table moved now, and how many of g_lsave */
static struct { int node; int16_t x, z; } g_lsave[1024];
static u32 g_lrk[16];                               /* the AI racers (their controller + 0x90) in the order first seen (their slot) */
static u32 g_lraces; static u64 g_lreset;

static void loose_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/loose.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Loose L;
        memset(&L, 0, sizeof L);
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (!level[0] || sscanf(line, "node %d %f", &L.node, &L.w) != 2 || L.node < 0 || !(fabsf(L.w) > 0)) continue;
        if (L.w > 40.0f) L.w = 40.0f; else if (L.w < -40.0f) L.w = -40.0f;   /* (negative: upside down, over a loop's top -
                                                                               the node's level way turns round there) */
        memcpy(L.level, level, sizeof L.level);
        if (g_ln == g_lcap) { g_lcap = g_lcap ? g_lcap * 2 : 64; g_loose = (Loose*)realloc(g_loose, sizeof *g_loose * (size_t)g_lcap); }
        g_loose[g_ln++] = L;
        n++;
    }
    fclose(f);
    fprintf(stderr, "aigate: %s: %d loose racing-line node(s) on %s%c", packdir, n, level, 10);
}

static bool loose_on(void) {
    if (g_lon < 0) { const char* e = getenv("SNC_AILOOSE"); g_lon = !(e && !strcmp(e, "0")); }
    return g_ln && g_lon;
}

/* the racing line as loaded: its node table and count (0: none) */
static u32 loose_nodes(u32* nn) {
    const u32 path = okp(PATH_PTR) ? r32(PATH_PTR) : 0;
    if (!okp(path + 0x10)) return 0;
    const u32 n = r32(path + 4), nd = r32(path + 0xC);
    if (!n || n > 8192u || !okp(nd) || !okp(nd + 16u * n - 4u)) return 0;
    *nn = n;
    return nd;
}

/* a racer's slot (by its controller + 0x90, in the order first seen this race) */
static int loose_slot(u32 racer) {
    int k = 0;
    while (k < 16 && g_lrk[k] && g_lrk[k] != racer) k++;
    if (k == 16) { memset(g_lrk, 0, sizeof g_lrk); k = 0; }
    g_lrk[k] = racer;
    return k;
}

/* racer k's drift at (x, z): a smooth wave over the ground (about 300 units from one side to the other), -1 .. 1; its
   phases from the level, the slot and the races begun (the same on every machine) */
static float loose_drift(const char* lv, int k, float x, float z) {
    u32 hl = 2166136261u;
    for (const char* p = lv; *p; p++) hl = (hl ^ (u32)tolower((unsigned char)*p)) * 16777619u;
    const u32 h = mix32(mix32(mix32(hl, 0x10053u), (u32)k), g_lraces);
    const float p1 = (float)(h & 1023u) * 0.00614f, p2 = (float)(h >> 10 & 1023u) * 0.00614f, p3 = (float)(h >> 20 & 1023u) * 0.00614f;
    float v = (sinf(x * 0.019f + p1) + sinf(z * 0.023f + p2) + sinf((x + z) * 0.011f + p3)) * 0.6f;
    return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
}

/* a node moved across by racer k's drift: where to (false: not moved). The racers steer about half way to a moved line
   (measured: slope 0.52 of where they drive across on the drift given); at 1.8 x they followed it (slope 0.91), but
   on top of their own wander (sd 10 with no looseness) they drove wider than the band (user 2026-12-09: "the bots
   are looser than the visual bands suggest ... reduce the looseness a bit"), so the nodes move 1.2 x as far: the width
   drawn in the editor is about where they drive (SNC_AILOOSEGAIN sets it, tests) */
static bool loose_target(const char* lv, int k, u32 a, float w, int16_t* nx, int16_t* nz) {
    static float gain = -1; if (gain < 0) { const char* e = getenv("SNC_AILOOSEGAIN"); gain = e ? (float)atof(e) : 1.2f; if (!(gain >= 0)) gain = 1.2f; }
    const int16_t x = (int16_t)r16(a), z = (int16_t)r16(a + 4);
    const float dx = (float)(int16_t)r16(a + 8), dz = (float)(int16_t)r16(a + 12), dl = sqrtf(dx * dx + dz * dz);
    if (dl < 100.0f) return false;
    float o = gain * w * loose_drift(lv, k, (float)x, (float)z);
    if (o > 60.0f) o = 60.0f; else if (o < -60.0f) o = -60.0f;
    *nx = (int16_t)lrintf((float)x + dz / dl * o); *nz = (int16_t)lrintf((float)z - dx / dl * o);
    return true;
}

/* the nodes moved for a racer's look ahead put back (its end; the next one's start) */
bool aigate_loose_restore(CPUState* c) {
    (void)c;
    if (!g_lmoved.nd) return false;
    for (int i = 0; i < g_lmoved.n; i++) {
        const u32 a = g_lmoved.nd + 16u * (u32)g_lsave[i].node;
        w16(a, (uint16_t)g_lsave[i].x); w16(a + 4, (uint16_t)g_lsave[i].z);
    }
    g_lmoved.nd = 0; g_lmoved.n = 0;
    return false;
}

/* an AI racer looks ahead along its route: 0x8016CD50 (where to steer; r4 its steering object, + 0x64 the racer) and
   0x8016AD48 (its items' aim; r4 its route planner, + 0x68 the racer): the racing line's loose nodes moved across by the
   racer's own drift until it is done (0x8016D0DC / 0x8016B224: their returns) */
bool aigate_loose_shift(CPUState* c) {
    aigate_loose_restore(NULL);
    if (!loose_on()) return false;
    const u32 obj = (u32)c->gpr[4];
    if (!okp(obj + 0x68)) return false;
    const u32 racer = r32(obj + ((u32)c->pc == 0x8016CD50u ? 0x64u : 0x68u));
    if (!racer) return false;
    const char* lv = ailoop_race_level();
    if (!lv || !lv[0]) return false;
    u32 nn; const u32 nd = loose_nodes(&nn);
    if (!nd) return false;
    const int k = loose_slot(racer);
    /* slow (stuck on a rail, just respawned): less of its drift, none under 8 (full from 20; cruising is 35-45), so a
       racer pushed into a wall finds the line again instead of asking to respawn over and over (measured: 148 respawns
       at a narrow drop of the user's track with looseness 10, the same racers again and again) */
    float f = 1.0f;
    {   const u32 ctl = racer - 0x90u, ent = okp(ctl + 28) ? r32(ctl + 24) - 12u : 0, car = okp(ent + 0xABC) ? r32(ent + 0xABC) : 0,
                  kart = okp(car + 0x114) ? r32(car + 0x114) : 0;
        if (okp(kart + 0x218)) {
            const float vx = rfl(kart + 0x210), vz = rfl(kart + 0x218), sp = sqrtf(vx * vx + vz * vz);
            f = sp <= 8.0f ? 0.0f : sp >= 20.0f ? 1.0f : (sp - 8.0f) / 12.0f;
        }
    }
    if (f <= 0.0f) return false;
    int m = 0;
    for (int i = 0; i < g_ln && m < (int)(sizeof g_lsave / sizeof g_lsave[0]); i++) {
        const Loose* L = &g_loose[i];
        if ((u32)L->node >= nn || strcasecmp(lv, L->level)) continue;
        const u32 a = nd + 16u * (u32)L->node;
        int16_t tx, tz;
        if (!loose_target(lv, k, a, L->w * f, &tx, &tz)) continue;
        g_lsave[m].node = L->node; g_lsave[m].x = (int16_t)r16(a); g_lsave[m].z = (int16_t)r16(a + 4); m++;
        w16(a, (uint16_t)tx); w16(a + 4, (uint16_t)tz);
    }
    if (m) { g_lmoved.nd = nd; g_lmoved.n = m; }
    return false;
}

/* an AI racer's update (aigate_ai): a new race begins the slots again; (tests) SNC_AILOOSELOG=1 logs where it is across
   the line (signed, + to the right of the nodes' way) and where its drift puts the line there, every 30th field */
static void loose_ai(u32 ctl) {
    if (!loose_on() || !okp(ctl + 140)) return;
    const u64 now = vi_fields();
    if (r32(ctl + 132) == 0 && now - g_lreset > NEW_RACE_GAP) { g_lreset = now; g_lraces++; memset(g_lrk, 0, sizeof g_lrk); }
    static int lg = -1; if (lg < 0) lg = getenv("SNC_AILOOSELOG") != NULL;
    if (!lg) return;
    const char* lv = ailoop_race_level();
    u32 nn; const u32 nd = loose_nodes(&nn);
    if (!lv || !lv[0] || !nd) return;
    const int k = loose_slot(ctl + 0x90u);
    if (now % 30u != (u64)k % 30u) return;
    const u32 ent = r32(ctl + 24) - 12u, car = okp(ent + 0xABC) ? r32(ent + 0xABC) : 0, kart = okp(car + 0x114) ? r32(car + 0x114) : 0;
    if (!okp(kart + 0x1F8)) return;
    const float kx = rfl(kart + 0x1F0), ky = rfl(kart + 0x1F4), kz = rfl(kart + 0x1F8);
    int bi = -1; float bd = 60.0f * 60.0f, bw = 0;
    for (int i = 0; i < g_ln; i++) {
        const Loose* L = &g_loose[i];
        if ((u32)L->node >= nn || strcasecmp(lv, L->level)) continue;
        const u32 a = nd + 16u * (u32)L->node;
        const float ex = (float)(int16_t)r16(a) - kx, ey = (float)(int16_t)r16(a + 2) - ky, ez = (float)(int16_t)r16(a + 4) - kz, d = ex * ex + ez * ez;
        if (fabsf(ey) < 15.0f && d < bd) { bd = d; bi = L->node; bw = L->w; }
    }
    if (bi < 0) return;
    const u32 a = nd + 16u * (u32)bi;
    const float x = (float)(int16_t)r16(a), z = (float)(int16_t)r16(a + 4);
    const float dx = (float)(int16_t)r16(a + 8), dz = (float)(int16_t)r16(a + 12), dl = sqrtf(dx * dx + dz * dz);
    if (dl < 100.0f) return;
    const float lat = ((kx - x) * dz - (kz - z) * dx) / dl, want = bw * loose_drift(lv, k, x, z);
    fprintf(stderr, "ailoose: field %llu racer %d node %d across %.1f given %.1f%c", (unsigned long long)now, k, bi, lat, want, 10);
}

bool aigate_ai(CPUState* c) {
    loose_ai((u32)c->gpr[3]);
    replan_not_respawn((u32)c->gpr[3]);
    if (!on()) return false;
    const u32 ctl = (u32)c->gpr[3];
    if (!okp(ctl + 140)) return false;
    const char* lv = ailoop_race_level();
    const u64 now = vi_fields();
    if (g_wn) splits_ai(ctl, lv, now);
    if (r32(ctl + 132) == 0 && now - g_reset > NEW_RACE_GAP) {       /* a new race: the gates as at its start */
        g_reset = now;
        for (int i = 0; i < g_n; i++)
            if (now - g_gate[i].ev > NEW_RACE_GAP) g_gate[i].open = g_gate[i].open0;
        memset(g_ctl, 0, sizeof g_ctl);
        g_gen++;
    }
    bool any = false;
    for (int i = 0; i < g_n; i++) {
        const Gate* G = &g_gate[i];
        if (strcasecmp(lv, G->level)) continue;
        any = true;
        const u32 f = link_flags(G);
        if (!f) continue;
        const u32 v = r16(f), want = G->open ? (v & 0x7FFFu) : (v | 0x8000u);
        if (v != want) w16(f, want);
    }
    if (!any) return false;
    int k = 0;
    while (k < 16 && g_ctl[k].ctl && g_ctl[k].ctl != ctl) k++;
    if (k == 16) { memset(g_ctl, 0, sizeof g_ctl); k = 0; }
    if (!g_ctl[k].ctl) { g_ctl[k].ctl = ctl; g_ctl[k].gen = g_gen; return false; }
    if (g_ctl[k].gen != g_gen) {
        g_ctl[k].gen = g_gen;
        if (r32(ctl + 132)) {
            w32(ctl + 136, 0xFFFFFFFFu);                             /* plans again this update */
            if (g_log) fprintf(stderr, "aigate: field %llu AI %08X plans again%c", (unsigned long long)now, ctl, 10);
        }
    }
    return false;
}
