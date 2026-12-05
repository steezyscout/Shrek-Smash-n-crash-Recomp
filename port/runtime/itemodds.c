/* Item odds of track packs (level editor plan 4.9, RE-E5): a pack made by the SnC Track Editor can carry
   itemodds.txt - odds tables (percent per item, per racer place) and the item boxes each one applies to, found by
   position. The game's own roll (0x800438F8: box r3, racer r4) is replaced for those boxes:
     - time trial (game mode [0x803B2C90] 3: fairy dust) and battle (4), a box with a forced item (+0xA0, +0xE0) and
       potion boxes (category +0xDC 0) keep the game's own rules;
     - otherwise the racer's place (racer +0xAD0, 0 = 1st; the game itself reads that raw as its probability set -
       with 8 racers, 7th and 8th would read the battle set and past the table; here places 6th and lower share the
       6th column) picks the column, or column 0 when the table does not depend on the place;
     - the roll is the game's own: its generator at 0x80303F80 (state = state * 1664525 + 1013904223, as 0x800AFA6C)
       stepped once, r = ((state >> 17) & 0x7FFF) * ((hi - lo) * K) + lo with the game's constants lo, hi
       (0x802CC164 / 68) and K (0x802E2498) as 0x800AFAD4 does, so online and replays stay in step (every PC has the
       same pack, the online contract hashes it);
     - the item whose running total passes r goes to SetType 0x80044050 (box, item), the roll's own last step.
   itemodds.txt (written by tools/trackbuild.py):
     table <index> <by place 0|1>
     odds <table> <column 0..5> <16 or 17 numbers: percent for items 1..16, 17 = Clobberin' Time with one throw>
     box <x> <y> <z> <table>          (game space, the box entity's position)
     single <x> <y> <z>               (a box that always gives Clobberin' Time with one throw)
   CLOBBERIN' TIME WITH ONE THROW (item 17 of the editor, user 2026-12-04: "one that has one use that throws it on the
   first press"): the game's 15 has 3 uses (m_nAmount; fire: swing, swing, then the throw - 0x80053008). Given by a
   "single" box or rolled as 17 (the box set to 15 and marked), its uses (racer +0x190, +0x194) become 1 as it is
   given (0x80054D8C (racer, box): its entry notes the box, 0x80054F84 - after the uses and the HUD icon are set,
   r31 racer, r27 type - sets them), so the first fire is the last use: the throw, and the item is used up.
*/
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RNG 0x80303F80u
#define GAME_MODE 0x803B2C90u

typedef struct { bool by_place; float p[6][18]; } OddsTable;
typedef struct { float x, y, z; } SingleBox;
static SingleBox* g_single;
static int g_nsingle, g_capsingle;
static u32 g_rolled1[32];                             /* boxes whose last roll was 17 (one throw) */
typedef struct { float x, y, z; int table; } OddsBox;
static OddsTable* g_tab;
static int g_ntab, g_captab;
static OddsBox* g_box;
static int g_nbox, g_capbox;
static int g_log = -1;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

/* a pack folder's itemodds.txt (mods.c, for every pack) */
void itemodds_load(const char* packdir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/itemodds.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    const int base = g_ntab;
    char line[512];
    int nb = 0;
    while (fgets(line, sizeof line, f)) {
        int t, c, bp;
        float x, y, z;
        if (sscanf(line, "table %d %d", &t, &bp) == 2 && t >= 0 && t < 256) {
            while (g_ntab <= base + t) {
                if (g_ntab == g_captab) { g_captab = g_captab ? g_captab * 2 : 8; g_tab = (OddsTable*)realloc(g_tab, sizeof *g_tab * (size_t)g_captab); }
                memset(&g_tab[g_ntab], 0, sizeof *g_tab);
                g_ntab++;
            }
            g_tab[base + t].by_place = bp != 0;
        } else if (sscanf(line, "odds %d %d", &t, &c) == 2 && t >= 0 && base + t < g_ntab && c >= 0 && c < 6) {
            const char* s = line + 4;
            for (int k = 0; k < 2; k++) { while (*s == ' ') s++; while (*s && *s != ' ') s++; }   /* past the two numbers */
            for (int i = 1; i <= 17; i++) { char* e; g_tab[base + t].p[c][i] = strtof(s, &e); if (e == s) break; s = e; }
        } else if (sscanf(line, "box %f %f %f %d", &x, &y, &z, &t) == 4 && t >= 0 && base + t < g_ntab) {
            if (g_nbox == g_capbox) { g_capbox = g_capbox ? g_capbox * 2 : 64; g_box = (OddsBox*)realloc(g_box, sizeof *g_box * (size_t)g_capbox); }
            g_box[g_nbox++] = (OddsBox){x, y, z, base + t};
            nb++;
        } else if (sscanf(line, "single %f %f %f", &x, &y, &z) == 3) {
            if (g_nsingle == g_capsingle) { g_capsingle = g_capsingle ? g_capsingle * 2 : 16; g_single = (SingleBox*)realloc(g_single, sizeof *g_single * (size_t)g_capsingle); }
            g_single[g_nsingle++] = (SingleBox){x, y, z};
        }
    }
    fclose(f);
    fprintf(stderr, "itemodds: %s: %d table(s), %d box(es), %d one-throw box(es)%c", packdir, g_ntab - base, nb, g_nsingle, 10);
}

static void rolled1_set(u32 b, bool on) {
    int free_i = -1;
    for (int i = 0; i < 32; i++) {
        if (g_rolled1[i] == b) { if (!on) g_rolled1[i] = 0; return; }
        if (!g_rolled1[i] && free_i < 0) free_i = i;
    }
    if (on) g_rolled1[free_i >= 0 ? free_i : (int)(b >> 4) & 31] = b;
}

/* 0x80054D8C (racer r3, box r4) entry and 0x80054F84 (r31 racer, r27 type; the uses and the icon are set): a box
   listed "single", or whose roll was 17, gives Clobberin' Time (15) with 1 use */
static u32 g_give_racer, g_give_box;
bool itemodds_give_hook(CPUState* c, u32 a) {
    if (a == 0x80054D8Cu) { g_give_racer = (u32)c->gpr[3]; g_give_box = (u32)c->gpr[4]; return false; }
    const u32 r = (u32)c->gpr[31], b = g_give_box;
    if (c->gpr[27] != 15u || r != g_give_racer || !okp(b + 0xE0) || !okp(r + 0x194)) return false;
    bool one = false;
    for (int i = 0; i < 32; i++) if (g_rolled1[i] == b) one = true;
    if (!one && g_nsingle) {
        const u32 t = r32(b + 0xC);
        if (okp(t + 0x7C)) {
            const float bx = rfl(t + 0x74), by = rfl(t + 0x78), bz = rfl(t + 0x7C);
            for (int i = 0; i < g_nsingle && !one; i++) {
                const float dx = g_single[i].x - bx, dy = g_single[i].y - by, dz = g_single[i].z - bz;
                one = dx * dx + dy * dy + dz * dz < 1.0f;
            }
        }
    }
    if (!one) return false;
    w32(r + 0x190, 1); w32(r + 0x194, 1);
    if (g_log < 0) g_log = getenv("SNC_ODDSLOG") ? 1 : 0;
    if (g_log || getenv("SNC_ITEMLOG")) fprintf(stderr, "itemodds: racer %08X: Clobberin' Time with one throw (box %08X)%c", r, b, 10);
    return false;
}

/* 0x800438F8 (box r3, racer r4): the pack's table for a listed box; false = the game's own roll */
bool itemodds_hook(CPUState* c) {
    if (!g_nbox) return false;
    if (g_log < 0) g_log = getenv("SNC_ODDSLOG") ? 1 : 0;
    const u32 b = (u32)c->gpr[3], r = (u32)c->gpr[4];
    if (!okp(b + 0xE0) || !okp(r + 0xAD0)) return false;
    const u32 mode = r32(GAME_MODE);
    if (mode == 3 || mode == 4) return false;                  /* time trial, battle: the game's rules */
    if (r32(b + 0xA0) != 0 || r32(b + 0xDC) != 1) return false;   /* a forced item; a potion box */
    const u32 t = r32(b + 0xC);
    if (!okp(t + 0x7C)) return false;
    const float bx = rfl(t + 0x74), by = rfl(t + 0x78), bz = rfl(t + 0x7C);
    int tab = -1;
    float best = 1.0f;                                          /* (within 1 unit: the exporter wrote these positions) */
    for (int i = 0; i < g_nbox; i++) {
        float dx = g_box[i].x - bx, dy = g_box[i].y - by, dz = g_box[i].z - bz, d = dx * dx + dy * dy + dz * dz;
        if (d < best) { best = d; tab = g_box[i].table; }
    }
    if (tab < 0) return false;
    const OddsTable* T = &g_tab[tab];
    int place = (int)r32(r + 0xAD0);
    if (place < 0) place = 0;
    const int col = T->by_place ? (place > 5 ? 5 : place) : 0;
    /* the game's generator, stepped once, and its float roll (0x800AFA6C, 0x800AFAD4) */
    u32 st = r32(RNG) * 1664525u + 1013904223u;
    w32(RNG, st);
    const float lo = rfl(0x802CC164u), hi = rfl(0x802CC168u), K = rfl(0x802E2498u);
    const float roll = (float)((st >> 17) & 0x7FFFu) * ((hi - lo) * K) + lo;
    float sum = 0.0f;
    int item = 0, last = 0;
    for (int i = 1; i <= 17; i++) {
        if (T->p[col][i] <= 0) continue;
        last = i;
        sum += T->p[col][i] * (hi - lo) / 100.0f;             /* (percent of the roll's range) */
        if (roll < sum) { item = i; break; }
    }
    if (!item) item = last;
    if (!item) return false;                                    /* an empty column: the game's roll */
    if (g_log) fprintf(stderr, "itemodds: box %.0f,%.0f,%.0f table %d place %d col %d roll %.2f -> %d%c", bx, by, bz, tab, place + 1, col, roll, item, 10);
    rolled1_set(b, item == 17);                                 /* (17: the game's 15, given with one use) */
    if (item == 17) item = 15;
    c->gpr[4] = (u32)item;
    c->pc = 0x80044050u;                                        /* SetType (box, item): the roll's last step */
    return true;
}
