/* Level logic log (level editor plan, Phase 5 online check, 2026-12-03): SNC_LOGICLOG=1 prints every call of the level
   logic inputs below - the ones the editor's rule cards and links end in - with the field, the input and where its
   entity stands, so two PCs' races (online) or two runs can be compared event by event:
     logic: field <n> <input> e=<entity address> [at (<x>, <y>, <z>)]
   The input functions (found by their names in main.dol's input tables, {function, "Entity..._Input_..."} pairs);
   r3 is the entity. The position is shown where it is known: +0x80 / +0x84 / +0x88 for world animations and spin-out
   triggers, +0xB0.. for area triggers (the exporter's game space). The game's own input goes on. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { u32 a; const char* name; u32 pos; } INPUTS[] = {
    {0x8002C09Cu, "Level LevelStartRace", 0},
    {0x80099F38u, "WorldAnimation ResumeForward", 0x80u},
    {0x80099F88u, "WorldAnimation ResumeBackward", 0x80u},
    {0x80099EFCu, "WorldAnimation ReverseAndResume", 0x80u},
    {0x800100D4u, "BoostTrigger TurnOn", 0},
    {0x800100F4u, "BoostTrigger TurnOff", 0},
    {0x8005B94Cu, "SpinoutTrigger Activate", 0x80u},
    {0x8005B9B4u, "SpinoutTrigger Deactivate", 0x80u},
    {0x8005B688u, "SpinoutTrigger Trigger", 0},
    {0x8015E5C8u, "AreaTrigger Activate", 0xB0u},
    {0x8015E5E8u, "AreaTrigger Deactivate", 0xB0u},
    {0x80166B10u, "Timer Start", 0},
    {0x80166B4Cu, "Timer Stop", 0},
    {0x80166B90u, "Timer Reset", 0},
    {0x801689CCu, "Accumulator Increment", 0},
    {0x80168A80u, "Accumulator Decrement", 0},
    {0x8004497Cu, "Pickup Enable", 0},
    {0x8003E008u, "ParticleEmitter Start", 0},
    {0x8003E0ACu, "ParticleEmitter Stop", 0},
};

static int g_on = -1;

static float rfl(u32 a) {
    const u8* p = g_m.cpu->ram + (a - 0x80000000u);
    u32 v = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    float f; memcpy(&f, &v, 4); return f;
}

/* machine.c: one of INPUTS was called (r3 its entity) */
bool logiclog_hook(CPUState* c, u32 a) {
    if (g_on < 0) { const char* e = getenv("SNC_LOGICLOG"); g_on = e && strcmp(e, "0"); }
    if (!g_on) return false;
    for (size_t i = 0; i < sizeof INPUTS / sizeof INPUTS[0]; i++) {
        if (INPUTS[i].a != a) continue;
        const u32 e = (u32)c->gpr[3];
        const u32 p = INPUTS[i].pos;
        if (p && e >= 0x80000000u && e + p + 12 <= SNC_GRAM_END)
            fprintf(stderr, "logic: field %llu %s e=%08X at (%.1f, %.1f, %.1f)%c", (unsigned long long)vi_fields(), INPUTS[i].name, e, rfl(e + p), rfl(e + p + 4), rfl(e + p + 8), 10);
        else
            fprintf(stderr, "logic: field %llu %s e=%08X%c", (unsigned long long)vi_fields(), INPUTS[i].name, e, 10);
        break;
    }
    return false;
}

/* SNC_LOGICWATCH="x,z;x,z;..." (Phase 5 online check): on an online client the level logic does not run (the host's
   does; the client's entities only get the game's replicated state), so the log above is empty there. This watch finds
   the logic objects by where they stand instead, on every PC alike. From 240 fields after a level appears, every 2 s
   for 80 s (the level loads), it looks through the game heap (from 0x82000000: the level text and model data lie
   below) for each x, z pair (floats 8 bytes apart, as in the entities' transforms), adding new finds, and prints
   every change of the 256 words round each find (from 0x200 before it), at most 40 per word:
     watch: target <t> find <k> at <address>          (once)
     watch: field <n> t<t>.<k> +<offset> <old> -> <new>
   Two PCs' prints then show when each object changed on each. */
#define LW_T 8
#define LW_K 12
#define LW_W 256
static struct { float x, z; int n; u32 at[LW_K]; u32 old[LW_K][LW_W]; u8 cnt[LW_K][LW_W]; } g_lw[LW_T];
static int g_lwn = -1;
static u32 g_lw_level; static u64 g_lw_seen;

static u32 lw_rd(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

void logiclog_watch_tick(void) {
    if (g_lwn < 0) {
        g_lwn = 0;
        const char* e = getenv("SNC_LOGICWATCH");
        while (e && *e && g_lwn < LW_T) {
            float x, z;
            if (sscanf(e, "%f,%f", &x, &z) == 2) { g_lw[g_lwn].x = x; g_lw[g_lwn].z = z; g_lwn++; }
            e = strchr(e, ';'); if (e) e++;
        }
    }
    if (!g_lwn) return;
    const u32 head = 0x802AE500u + 112, n = lw_rd(head);             /* the level entity (quickrace.c's LEVEL_CLASS) */
    const u32 lv = n != head && n >= 0x80000000u + 44u && n < SNC_GRAM_END ? n - 44u : 0;
    if (lv != g_lw_level) { fprintf(stderr, "watch: field %llu level %08X%c", (unsigned long long)vi_fields(), lv, 10); g_lw_level = lv; g_lw_seen = vi_fields(); for (int t = 0; t < g_lwn; t++) g_lw[t].n = -1; return; }
    if (!lv) return;
    if (vi_fields() >= g_lw_seen + 240 && vi_fields() <= g_lw_seen + 240 + 120 * 40 && (vi_fields() - g_lw_seen) % 120 == 0) {
        for (int t = 0; t < g_lwn; t++) {               /* (every 2 s: new finds as the level loads) */
            u32 bx, bz; memcpy(&bx, &g_lw[t].x, 4); memcpy(&bz, &g_lw[t].z, 4);
            if (g_lw[t].n < 0) g_lw[t].n = 0;
            for (u32 a = 0x82000000u; a + 12 < SNC_GRAM_END && g_lw[t].n < LW_K; a += 4) {
                if (lw_rd(a) != bx || lw_rd(a + 8) != bz) continue;
                int known = 0;
                for (int j = 0; j < g_lw[t].n; j++) known |= g_lw[t].at[j] == a;
                if (known) continue;
                const int k = g_lw[t].n++;
                g_lw[t].at[k] = a;
                for (int w = 0; w < LW_W; w++) { g_lw[t].old[k][w] = lw_rd(a - 0x200 + 4u * (u32)w); g_lw[t].cnt[k][w] = 0; }
                fprintf(stderr, "watch: target %d (%.1f, %.1f) find %d at %08X%c", t, g_lw[t].x, g_lw[t].z, k, a, 10);
            }
        }
    }
    for (int t = 0; t < g_lwn; t++)
        for (int k = 0; k < g_lw[t].n; k++)     /* (n is -1 until the first look) */
            for (int w = 0; w < LW_W; w++) {
                const u32 v = lw_rd(g_lw[t].at[k] - 0x200 + 4u * (u32)w);
                if (v == g_lw[t].old[k][w]) continue;
                if (g_lw[t].cnt[k][w] < 40)
                    fprintf(stderr, "watch: field %llu t%d.%d %+d %08X -> %08X%c", (unsigned long long)vi_fields(), t, k, 4 * w - 0x200, g_lw[t].old[k][w], v, 10);
                if (g_lw[t].cnt[k][w] < 255) g_lw[t].cnt[k][w]++;
                g_lw[t].old[k][w] = v;
            }
}
