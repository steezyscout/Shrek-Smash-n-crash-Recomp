/* AI racers at high refresh rates (the game's own AI, made to behave as at 60 Hz).
   This file also held the port's AI racer changes for track packs (gates, racing-line splits, the looseness band,
   the steering target): all taken out on 2026-12-11 (user: "I think we should remove all the current Bot racer
   changes and go back to the default bot behavior and start from scratch"). The old code is kept outside the
   project in E:/snc_budget/ux28/bots/removed (aigate.c, ailoop.c); its findings are in docs/LEVEL_EDITOR_PLAN.md. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

/* AI PROGRESS AT HIGH REFRESH RATES (2026-12-11, user: Donkey "respawning repeatedly" on the results screen; their
   F5 savestate: 849 respawns in 50 s at 240 Hz, 3 at 60 Hz). The game updates its AI racers once per drawn field with
   that field's time step (0x8002E554 -> 0x8016D894 -> 0x8016B334(list, dt)), and each AI's progress is a running mean
   (+132 = +132 x 0.95 + +128 x 0.5 x dt, at 0x8016B418) that its stuck check (0x8016A944: below its settings'
   [+104]+44) turns into a respawn ask (+68 -> the update's 0x8000CEF8 -> 0x800465C4). The added part scales with dt,
   the 0.95 does not: at 240 Hz the mean settles about 4 x lower, and racers cruising after the finish read as stuck
   and respawn over and over (a GameCube always ran this at 60). Above 60 Hz the decay is made per time instead -
   0.95 per 60th of a second, the added part scaled so a steady progress keeps the 60 Hz mean; at 60 Hz the game's own
   code runs. SNC_AIMEAN=0 turns it off (tests). Hook 0x8016B418: r30 = the AI, f31 = dt, f29 = 0.95, f30 = 0.5. */
bool aigate_progress_mean(CPUState* c) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_AIMEAN"); on = !(e && !strcmp(e, "0")); }
    u32 vi_get_hz(void);
    if (!on || vi_get_hz() <= 60) return false;
    const u32 ai = (u32)c->gpr[30];
    const double dt = c->fpr[31], keep = c->fpr[29], add = c->fpr[30];
    if (!okp(ai + 132) || !(dt > 0.0 && dt < 0.1) || !(keep > 0.0 && keep < 1.0)) return false;
    const double k = dt * 60.0, a = pow(keep, k);
    const double scale = (1.0 - a) / ((1.0 - keep) * k);            /* a steady progress: the same mean as at 60 Hz */
    const float mean = (float)(rfl(ai + 132) * a + rfl(ai + 128) * add * dt * scale);
    u32 v; memcpy(&v, &mean, 4); w32(ai + 132, v);
    c->pc = 0x8016B430u;                                           /* on to the AI's timers */
    extern u8 g_snc_hook_goto; g_snc_hook_goto = 1;
    return true;
}
