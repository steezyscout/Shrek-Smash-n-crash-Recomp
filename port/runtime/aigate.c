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
   SNC_AIGATE=0 turns it off (tests); SNC_AIGATELOG=1 logs gates opening / shutting and AI racers planning again. */
#include "machine.h"

#include <math.h>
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

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 8 | p[1]; }
static void w16(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
const char* ailoop_race_level(void);   /* ailoop.c: the level being raced */

static bool on(void) {
    if (g_on < 0) { const char* e = getenv("SNC_AIGATE"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_AIGATELOG") != NULL; }
    return g_n && g_on;
}

/* a pack folder's gates.txt (mods.c, for every pack) */
void aigate_load(const char* packdir) {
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

/* the link's last field (its flags) of the gate, in the racing line as loaded (0 if not there) */
static u32 link_flags(const Gate* G) {
    const u32 base = r32(PATH_PTR);
    if (!okp(base + 12) || G->sec < 0 || (u32)G->sec >= r32(base) || G->link < 0) return 0;
    const u32 tab = r32(base + 8);
    if (!okp(tab + 2 * (u32)G->sec)) return 0;
    u32 l = base + r16(tab + 2 * (u32)G->sec) + 6;
    for (int k = 0; k < G->link; k++, l += 12)
        if (!okp(l) || r16(l) == 0xFFFFu) return 0;
    if (!okp(l + 12) || r16(l) == 0xFFFFu) return 0;
    return l + 10;
}

/* an AI racer's update: the racing line as the gates are now; a racer plans again after a gate opened or shut */
bool aigate_ai(CPUState* c) {
    if (!on()) return false;
    const u32 ctl = (u32)c->gpr[3];
    if (!okp(ctl + 140)) return false;
    const char* lv = ailoop_race_level();
    const u64 now = vi_fields();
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
