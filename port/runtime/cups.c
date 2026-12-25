/* Custom cups (level editor plan RE-E16, 2026-12-14; user: "How do I make my own cups with the editor?").

   A cup pack (cup.json: a name and 3 track packs) becomes a cup after the game's 8: tools/packbuild.py adds its
   EntityStaticCupDescriptor (the name) to template.txt's cup list and a registry line 'cup <level> <level> <level>'
   (the race levels of its 3 tracks, pack tracks are 24..). The game plays cup N as the levels 3N, 3N+1, 3N+2 (the cup
   menu's race names, the chosen cup 0x80061254 -> game database +0x14 = 3N, the next race +1 at 0x8001BA60 until
   (level + 1) % 3 == 0, a retry from (level / 3) x 3): for a custom cup 8 + c those are 24 + 3c .. 24 + 3c + 2. Every
   read of the level list goes through GetLevel (0x80174480), so there, in a cup (game type 1, database +0x10), those
   indexes give the cup's own tracks' descriptors (cups_map) and the rest of the game follows.

   Registry patches (tools/registry_patches.py): GetLevel's index, the cup menu's count (min(cups, 8) -> 8 + custom
   cups), custom cups unlocked, their pictures (their tracks' menu pictures, not mirror ones), and no cup-won bit for
   them (the save's 8 cup bits at 0x803B2D3C; bit 8 would be another unlock). The won-cups count (0x8018571C) already
   ignores cups past 7. */
#include "machine.h"

#include <stdio.h>
#include <string.h>

#define GAMEDB 0x803B2C80u
#define CUPS_MAX 8

uint32_t g_snc_cups;                                     /* custom cups (registry.h): cup menu items 8 .. 8 + n - 1 */
static u32 g_cup[CUPS_MAX][3];                           /* their race levels */

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

void cups_clear(void) { g_snc_cups = 0; }

/* registry.txt 'cup <level> <level> <level>' (registry.c) */
void cups_parse(const char* s) {
    unsigned a, b, c;
    if (sscanf(s, "%u %u %u", &a, &b, &c) != 3 || a > 255 || b > 255 || c > 255) { fprintf(stderr, "packs: bad cup line: %s\n", s); return; }
    if (g_snc_cups >= CUPS_MAX) { fprintf(stderr, "packs: more than %d cups, %s left out\n", CUPS_MAX, s); return; }
    g_cup[g_snc_cups][0] = a; g_cup[g_snc_cups][1] = b; g_cup[g_snc_cups][2] = c;
    fprintf(stderr, "packs: cup %u: levels %u %u %u\n", 8 + g_snc_cups, a, b, c);
    g_snc_cups++;
}

/* GetLevel's index (registry patch 0x80174488): in a cup, a custom cup's level 24 + 3c + k is its track k's level */
u32 cups_map(u32 idx) {
    if (!g_snc_cups || idx < 24u || idx >= 24u + 3u * g_snc_cups) return idx;
    if (r32(GAMEDB + 0x10u) != 1u) return idx;           /* (race mode: the pack tracks themselves) */
    const u32 i = idx - 24u;
    return g_cup[i / 3u][i % 3u];
}

/* the cup menu's race pictures (0x80182080, cup mode: picture (item & 3) x 3 + k): a custom cup's track k's picture -
   a pack track's level L has picture L - 11 (the race menu's 'item - 11', trackmenu slots), a stock level L % 12 */
u32 cups_picture(u32 item, u32 k, u32 orig) {
    if (item < 8u || item >= 8u + g_snc_cups || k > 2u) return orig;
    const u32 l = g_cup[item - 8u][k];
    return l >= 24u ? l - 11u : l % 12u;
}

/* ... and its mirror flag (stock: item > 3) */
u32 cups_mirror(u32 item, u32 k, u32 orig) {
    if (item < 8u || item >= 8u + g_snc_cups || k > 2u) return orig;
    const u32 l = g_cup[item - 8u][k];
    return l >= 12u && l < 24u ? 1u : 0u;
}
