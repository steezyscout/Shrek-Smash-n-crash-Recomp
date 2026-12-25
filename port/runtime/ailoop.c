/* The level being raced (packsizes.c, respawn.c, surfaces.c read it).
   This file held the port's AI racer changes for track packs (loops, tipped karts, turn assist, steering direction,
   bend slowdown). All of them were taken out on 2026-12-11 (user: "I think we should remove all the current Bot racer
   changes and go back to the default bot behavior and start from scratch"); the game's own AI drives again. The old
   code is kept outside the project in E:/snc_budget/ux28/bots/removed (ailoop.c, aigate.c) and its findings are in
   docs/LEVEL_EDITOR_PLAN.md. */
#include "machine.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define GAMEDB 0x803B2C80u
#define LEVEL_LIST 0x803EE048u
#define LEVEL_COUNT 0x803EE04Cu

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

/* the level being raced: the name of the level list's entry the game database selects (as quickrace.c reads
   them: the descriptor's first pointer to an R..._ / A..._ string) */
const char* ailoop_race_level(void) {
    static u32 seen_d;
    static char name[40];
    u32 cups_map(u32);                                   /* (a custom cup: its own tracks, cups.c) */
    const u32 list = r32(LEVEL_LIST), cnt = r32(LEVEL_COUNT), idx = cups_map(r32(GAMEDB + 0x14));
    if (!okp(list) || cnt > 256 || idx >= cnt) return "";
    const u32 d = r32(list + 4 * idx);
    if (d == seen_d) return name;
    seen_d = d; name[0] = 0;
    if (!okp(d)) return name;
    for (u32 o = 0; o < 0x100; o += 4) {
        u32 s = r32(d + o);
        if (!okp(s + 16)) continue;
        const char* p = (const char*)g_m.cpu->ram + (s - 0x80000000u);
        size_t k = 0;
        while (k < sizeof name - 1 && isprint((unsigned char)p[k])) k++;
        if (k >= 4 && k < sizeof name - 1 && p[k] == 0 && (p[0] == 'R' || p[0] == 'r') && memchr(p, '_', k)) {
            memcpy(name, p, k); name[k] = 0; break;
        }
    }
    return name;
}
