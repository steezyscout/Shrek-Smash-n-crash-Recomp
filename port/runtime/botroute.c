/* Bots on track packs, built again from scratch (2026-12-11; docs/LEVEL_EDITOR_PLAN.md "Bots: the new approach").
   Rule: the game's own AI drives. This file only tells the game which ways are a racer's; it never touches a racer's
   controls. Each step has its own switch and is kept only when the benchmark (E:/snc_budget/bots/bench.py, phys.py)
   shows the bots no worse than the game's own.

   How the game's AI finds its way (read from the code, 2026-12-11):
     - A racer's place on the racing line (its +0xC4 record: section, the link's first point, next point, next
       section) is looked up from its kart's position every frame, in the racer's own update (0x8004A4EC ->
       0x8018B440): the nearest link, links with bit 15 of their last field left out.
     - Its AI plans a route from that place (the record's next section) to the section of its next checkpoint: an
       A* (0x8018BDA4, one section a step) over the links; a link's cost is its first field plus a random 0 .. 128
       (that is how the game's own bots vary at forks); the sums are 16 bits. The route is a list of points; the
       steering target walks along it (0x8016C234).
     - It plans again at each checkpoint, and whenever its place is not on its route for a while (0x8016CCB8).
       So what decides a fork is the place: where the kart is nearest, a moment later the route follows.

   STEP 1, racing-line splits (splits.txt of a pack, written by tools/trackbuild.py splits_file):
     level <name>                   the pack's level
     fork <section> <link>          a fork: the race route's link there
     split <section> <link> <odds>  a split leaving there: its link, how often (%) the AI racers take it
   A racer rolls one way at each fork once per lap (the same on every machine: level, racer, lap, races begun), when
   it starts a plan (0x8016CC00; not while it is at that fork or on one of its ways). Then:
     - its route search (0x8018BDA4, r4 the search's slot = its planner's +0x54 job's +0xC): every way open, the
       fork's links it did not roll cost 0x1000 more for the length of its own steps (16-bit sums: 0x4000 would
       wrap after four forks). Never bit 15 there: a way shut in the search made racers run wide and turn round
       far from any fork (the old code; 116 respawns in 6 races against 10). The whole search runs in the frame
       it starts (the game: a step a frame);
     - the lookup of its place (0x8018B440 called from 0x8004A4EC, r5 = the racer's +0xC4), for that one lookup
       only: bit 15 on the fork's links it did not roll and on the links inside those ways' own sections
       (ways_mark; a hidden way's links back onto the racer's own sections stay open), so its place - and the
       route planned from it - stays on its way. Every link is as the game made it at all other times;
     - a kart that really is on another way becomes a racer of that way (ways_switch);
     - a checkpoint's section that lies on one way of a split: the plan's goal moves on to the trunk (trunk_goal);
     - a racer wedged with the gas down is respawned (unstick).
   SNC_BOTSPLITS=0 off (= the game's own bots); =shut / search / update / cost: the earlier tries (tests);
   SNC_BOTLOCATE=0, SNC_BOTWAYS=0, SNC_BOTEXITS=0, SNC_BOTSWITCH=0, SNC_BOTGOAL=0, SNC_BOTUNSTICK=0: one part off,
   SNC_BOTFAST=1: the search a step a frame (tests); SNC_BOTSEED=n other rolls; SNC_BOTROUTELOG=1 logs rolls,
   plans, switches and each racer's way ("botway:"); SNC_BOTAIM=x0,x1,z0,z1 each AI's aim in that box. */
#include "machine.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_PTR 0x8032819Cu
#define NEW_RACE_GAP 600u

typedef struct { char level[40]; int sec, link; float pc; } Way;   /* pc < 0: the race route's link at the fork */
static Way* g_way;
static int g_wn, g_wcap, g_on = -1, g_log, g_mode = 1;
static struct { u32 ctl, planner, plans, racer; int pick[64]; u32 lap[64]; u32 steps; u64 step0, step1; } g_rk[16];   /* lap: the lap (+ 1) each fork's way was rolled for */   /* an AI racer: its planner, plans begun, the way rolled at each fork */
static u32 g_smatch, g_smiss, g_races;
static struct { u32 ctl, pl; } g_pl[16];                             /* (tests) each racer's planner */
static u64 g_sreset;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 8 | p[1]; }
static void w16(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
const char* ailoop_race_level(void);   /* ailoop.c: the level being raced */

static bool on(void) {
    if (g_on < 0) { const char* e = getenv("SNC_BOTSPLITS"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_BOTROUTELOG") != NULL;
                    g_mode = e && !strcmp(e, "search") ? 2 : e && !strcmp(e, "update") ? 3 : e && !strcmp(e, "cost") ? 4 : e && !strcmp(e, "shut") ? 1 : 5; }   /* (tests) marks only in the search / the update */
    return g_wn && g_on;
}

/* a pack folder's splits.txt (mods.c, for every pack) */
void botroute_load(const char* packdir) {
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
    fprintf(stderr, "botroute: %s: %d racing-line split(s) on %s%c", packdir, n, level, 10);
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
static u32 mix32(u32 h, u32 v) { h ^= v + 0x9E3779B9u + (h << 6) + (h >> 2); h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16; return h; }

/* does the level raced have splits (every hook leaves any other level - the game's own too - alone) */
static bool lv_ways(const char* lv) {
    static char last[40]; static int has = 0, wn = -1;
    if (wn != g_wn || strcmp(last, lv)) {
        wn = g_wn; snprintf(last, sizeof last, "%s", lv); has = 0;
        for (int i = 0; i < g_wn && !has; i++) has = !strcasecmp(lv, g_way[i].level);
    }
    return has;
}
static int sp_racer(u32 ctl) {
    int k = 0;
    while (k < 16 && g_rk[k].ctl && g_rk[k].ctl != ctl) k++;
    if (k == 16) { memset(g_rk, 0, sizeof g_rk); k = 0; }
    g_rk[k].ctl = ctl;
    return k;
}
static void sp_apply2(int k, const char* lv, int how);
static void sp_apply(int k, const char* lv) { sp_apply2(k, lv, g_mode == 4 ? 1 : 0); }
static void sp_apply2(int k, const char* lv, int how) {   /* how 0: the ways not rolled shut (bit 15); 1: they cost more; 2: both cleared */     /* racer k's ways open, the others shut (k < 0 or no roll yet: all open) */
    for (int i = 0; i < g_wn; i++) {
        const Way* F = &g_way[i];
        if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;   /* each fork once: its way-on link's line */
        const int pick = k >= 0 && g_rk[k].plans ? g_rk[k].pick[i & 63] : -1;
        for (int j = 0; j < g_wn; j++) {
            const Way* S = &g_way[j];
            if (S->sec != F->sec || strcasecmp(lv, S->level)) continue;
            const u32 f = sec_link_flags(S->sec, S->link);
            if (!f) continue;
            /* by cost: the way stays open, a way not rolled costs 0x1000 more (the link's first field: a pack's is
               the link's length, well under that; the search's sums are 16 bits) */
            const u32 c0 = r16(f - 10), cw = how == 1 && pick >= 0 && j != pick ? (c0 | 0x1000u) : (c0 & 0x0FFFu);
            if (c0 != cw) w16(f - 10, cw);
            const u32 v = r16(f), want = how == 0 && pick >= 0 && j != pick ? (v | 0x8000u) : (v & 0x7FFFu);
            if (v != want) w16(f, want);
        }
    }
}


/* The plan's goal on the trunk. A racer plans to the section of its next checkpoint (its planner's +72: the game took
   the section nearest the checkpoint). On a pack's line that section can lie on a way some racers do not take (the
   user's track: 53 on a split's way, 74 on another's): then every plan is forced down that way whatever the racer
   rolled, and with that way shut no plan exists at all. The trunk: the sections every lap passes (without one of
   them the line has no lap left). A goal off the trunk becomes the first trunk section its way leads on to.
   SNC_BOTGOAL=0 off (tests). */
static struct { u32 base, n; unsigned char trunk[256]; } g_tr;
static int sec_links(u32 base, u32 s, u32* out, int cap) {
    const u32 tab = r32(base + 8);
    int n = 0;
    if (!okp(tab + 2 * s)) return 0;
    for (u32 l = base + r16(tab + 2 * s) + 6; n < cap && okp(l + 12) && r16(l) != 0xFFFFu; l += 12) out[n++] = r16(l + 2) & 0xFFu;
    return n;
}
static bool lap_without(u32 base, u32 n, u32 gone) {      /* is there still a cycle with that section taken out */
    unsigned char st[256]; memset(st, 0, sizeof st);     /* 0 new, 1 on the stack, 2 done */
    u32 stack[256], it[256];
    for (u32 r = 0; r < n; r++) {
        if (r == gone || st[r]) continue;
        int sp = 0; stack[0] = r; it[0] = 0; st[r] = 1;
        while (sp >= 0) {
            u32 t[8]; const int nl = sec_links(base, stack[sp], t, 8);
            if ((int)it[sp] >= nl) { st[stack[sp]] = 2; sp--; continue; }
            const u32 v = t[it[sp]++];
            if (v >= n || v == gone) continue;
            if (st[v] == 1) return true;
            if (!st[v] && sp < 255) { sp++; stack[sp] = v; it[sp] = 0; st[v] = 1; }
        }
    }
    return false;
}
static void trunk_ready(u32 base, u32 n) {
    if (g_tr.base == base && g_tr.n == n) return;
    g_tr.base = base; g_tr.n = n;
    int nt = 0;
    for (u32 s = 0; s < n; s++) { g_tr.trunk[s] = !lap_without(base, n, s); nt += g_tr.trunk[s]; }
    if (g_log) fprintf(stderr, "botroute: the line has %u sections, %d on the trunk%c", n, nt, 10);
    if (!nt) memset(g_tr.trunk, 1, sizeof g_tr.trunk);            /* (no lap at all: leave the goals alone) */
}
static u32 trunk_goal(u32 goal) {
    static int on_ = -1; if (on_ < 0) { const char* e = getenv("SNC_BOTGOAL"); on_ = !(e && !strcmp(e, "0")); }
    const u32 base = okp(PATH_PTR) ? r32(PATH_PTR) : 0;
    if (!on_ || !okp(base + 12)) return goal;
    const u32 n = r32(base);
    if (n == 0 || n > 255 || goal >= n) return goal;
    trunk_ready(base, n);
    u32 s = goal;
    for (int g = 0; g < 255 && !g_tr.trunk[s]; g++) {
        u32 t[8];
        if (!sec_links(base, s, t, 8) || t[0] >= n) return goal;
        s = t[0];
    }
    return s;
}

/* Each way's own sections: those reached from the way's first section before the trunk, less those another way of
   the same fork reaches too (the stretch after the ways meet again). A racer's place on the line is looked up by
   distance every frame (0x8018B440), and its route is planned again from that place: where two ways run side by
   side, or a kart runs wide in a bend at the fork, the place - and then the route - hopped onto the other way
   (the user's track: asked 40 % at a fork whose ways run 31 apart, 1 of 5 racers that rolled the split stayed on
   it). So in a racer's own lookup the own sections of the ways it did not roll are left out as well (bit 15 on
   their links), not only the fork's link. SNC_BOTWAYS=0: the fork's link alone (tests). */
#define SETB(a, s) ((a)[(s) >> 3] |= (unsigned char)(1u << ((s) & 7)))
#define GETB(a, s) ((a)[(s) >> 3] >> ((s) & 7) & 1u)
static struct { u32 base, n; int wn; char level[40]; unsigned char excl[64][32], reach[64][32], all[32]; } g_ws;
static void ways_build(const char* lv) {
    const u32 base = okp(PATH_PTR) ? r32(PATH_PTR) : 0, n = okp(base + 12) ? r32(base) : 0;
    if (g_ws.base == base && g_ws.n == n && g_ws.wn == g_wn && !strcmp(g_ws.level, lv)) return;
    g_ws.base = base; g_ws.n = n; g_ws.wn = g_wn; snprintf(g_ws.level, sizeof g_ws.level, "%s", lv);
    memset(g_ws.excl, 0, sizeof g_ws.excl); memset(g_ws.all, 0, sizeof g_ws.all);
    if (n == 0 || n > 255) return;
    trunk_ready(base, n);
    unsigned char (*reach)[32] = g_ws.reach;
    memset(g_ws.reach, 0, sizeof g_ws.reach);
    const int wn = g_wn < 64 ? g_wn : 64;
    for (int i = 0; i < wn; i++) {
        const Way* W = &g_way[i];
        const u32 f = strcasecmp(lv, W->level) ? 0 : sec_link_flags(W->sec, W->link);
        if (!f) continue;
        u32 stack[256]; int sp = 0;
        stack[sp++] = r16(f - 8) & 0xFFu;                               /* the link's target section */
        while (sp > 0) {
            const u32 s = stack[--sp];
            if (s >= n || g_tr.trunk[s] || GETB(reach[i], s)) continue;
            SETB(reach[i], s);
            u32 t[8]; const int nl = sec_links(base, s, t, 8);
            for (int q = 0; q < nl && sp < 255; q++) stack[sp++] = t[q];
        }
    }
    /* a way's own sections: those no lap reaches but through the way's link at the fork (from a trunk section, the
       line without that link). Not just "what the other way does not reach": the stretch after a split on a split
       joins the main way again is reached without passing that fork at all, and a racer that never came through the
       fork lost its place there (found: its place jumped 220 away, it braked, stuck and respawned) */
    int ns = 0;
    u32 root = 0;
    while (root < n && !g_tr.trunk[root]) root++;
    if (root >= n) root = 0;
    for (int i = 0; i < wn; i++) {
        const Way* W = &g_way[i];
        if (strcasecmp(lv, W->level) || !sec_link_flags(W->sec, W->link)) continue;
        unsigned char seen[32]; memset(seen, 0, sizeof seen);
        u32 stack[256]; int sp = 0;
        stack[sp++] = root;
        while (sp > 0) {
            const u32 s = stack[--sp];
            if (s >= n || GETB(seen, s)) continue;
            SETB(seen, s);
            u32 t[8]; const int nl = sec_links(base, s, t, 8);
            for (int q = 0; q < nl && sp < 255; q++)
                if (!(s == (u32)W->sec && q == W->link)) stack[sp++] = t[q];
        }
        for (u32 s = 0; s < n; s++)
            if (!GETB(seen, s)) { SETB(g_ws.excl[i], s); if (!GETB(g_ws.all, s)) ns++; SETB(g_ws.all, s); }
    }
    if (g_log) fprintf(stderr, "botroute: %d sections belong to one way of a fork%c", ns, 10);
}
/* racer k's lookup marks: the own sections of the ways it did not roll shut (shut false, k < 0 or no roll yet: all open) */
static void ways_mark(int k, const char* lv, bool shut) {
    static int on_ = -1; if (on_ < 0) { const char* e = getenv("SNC_BOTWAYS"); on_ = !(e && !strcmp(e, "0")); }
    if (!on_ || !lv_ways(lv)) return;
    ways_build(lv);
    if (g_ws.n == 0 || g_ws.n > 255) return;
    unsigned char H[32];
    memset(H, 0, sizeof H);
    const int wn = g_wn < 64 ? g_wn : 64;
    if (shut && k >= 0 && g_rk[k].plans)
        for (int i = 0; i < wn; i++) {
            const Way* F = &g_way[i];
            if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;
            const int pick = g_rk[k].pick[i & 63];
            for (int j = 0; j < wn; j++)
                if (j != pick && g_way[j].sec == F->sec && !strcasecmp(lv, g_way[j].level))
                    for (int b = 0; b < 32; b++) H[b] |= g_ws.excl[j][b];
        }
    /* a hidden way's links back onto the racer's own sections stay open (SNC_BOTEXITS=0: hidden too): where a way
       joins, the game's lookup puts a kart running wide of the join on the joining link, and aims it from there -
       with those hidden, karts came 2 - 4 further across to a gate after a join and hit its post (7 of 67 passes
       against 0 of 58) */
    static int exits = -1; if (exits < 0) { const char* e = getenv("SNC_BOTEXITS"); exits = !(e && !strcmp(e, "0")); }
    const u32 tab = r32(g_ws.base + 8);
    for (u32 s = 0; s < g_ws.n; s++) {
        if (!GETB(g_ws.all, s) || !okp(tab + 2 * s)) continue;
        const u32 hide = GETB(H, s);
        for (u32 l = g_ws.base + r16(tab + 2 * s) + 6; okp(l + 12) && r16(l) != 0xFFFFu; l += 12) {
            const u32 to = r16(l + 2) & 255u, shut_ = hide && !(exits && to < g_ws.n && !GETB(H, to));
            const u32 v = r16(l + 10), want = shut_ ? (v | 0x8000u) : (v & 0x7FFFu);
            if (v != want) w16(l + 10, want);
        }
    }
    /* (a fork on a way's own sections - a split on a split: the loop above opened all its links again) */
    if (shut && k >= 0 && g_rk[k].plans)
        for (int i = 0; i < wn; i++) {
            const Way* F = &g_way[i];
            if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;
            const int pick = g_rk[k].pick[i & 63];
            if (exits && F->sec >= 0 && (u32)F->sec < g_ws.n && GETB(H, F->sec)) continue;   /* (a fork on a hidden way: its links as above) */
            for (int j = 0; j < wn; j++) {
                if (j == pick || g_way[j].sec != F->sec || strcasecmp(lv, g_way[j].level)) continue;
                const u32 f = sec_link_flags(g_way[j].sec, g_way[j].link);
                if (f && !(r16(f) & 0x8000u)) w16(f, r16(f) | 0x8000u);
            }
        }
}

/* A kart that really is on another way than the one rolled (it ran wide in the bend at the fork, or was knocked
   over): kept on its roll, its place and its targets stay on a way it is not on, and it fights its way back, sticks
   and respawns (tried: 56 respawns in 3 races against 9). So the roll gives way: while the racer's place is at the
   fork or on its rolled way (not asked any more, see below), and its kart is within WAY_NEAR of another way's own line and further than WAY_FAR from
   its rolled way's line (all it reaches before the trunk) for WAY_FIELDS lookups running, that other way becomes its way at this fork for the lap.
   (Wherever its place is: a kart knocked or respawned onto a way it did not come to by the fork has no place near
   it at all.) Further than WAY_LOST from its own way: three times as fast. SNC_BOTSWITCH=0 off (tests). */
#define WAY_NEAR 10.0f
#define WAY_FAR 22.0f
#define WAY_LOST 60.0f
#define WAY_FIELDS 30
#define WAY_KART 3.0f      /* a kart's position is this far above the line it drives on */
#define WAY_UP 3.0f        /* height counts this much more in the distance from its own way: a kart carried up a ramp or
                              a loop beside its way (found: a racer of the main way ran onto the loop's ramp 14 beside it
                              and was half way up, with no route there, before it counted as off its way) */
static float rfl(u32 a);
static float rs16(u32 a) { return (float)(int16_t)r16(a); }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static float g_up = 1.0f;
static float seg_d2(const float* p, const float* a, const float* b) {
    const float ab[3] = {b[0] - a[0], (b[1] - a[1]) * g_up, b[2] - a[2]}, ap[3] = {p[0] - a[0], (p[1] - a[1]) * g_up, p[2] - a[2]};
    const float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    float t = l2 > 1e-6f ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    const float d[3] = {ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
}
/* a link's line: its section, its chain of points, the section it leads to */
static float link_d2(u32 base, u32 n, u32 s, u32 l, const float* p) {
    const u32 tab = r32(base + 8), nodes = r32(base + 12), nn = r32(base + 4);
    float best = 1e30f, a[3], b[3];
    const u32 so = base + r16(tab + 2 * s);
    a[0] = rs16(so); a[1] = rs16(so + 2); a[2] = rs16(so + 4);
    int j = (int)(r16(l + 2) >> 8);
    for (int g = 0; g < 64 && j >= 0 && (u32)j < nn && okp(nodes + 16u * (u32)j + 16); g++) {
        const u32 q = nodes + 16u * (u32)j;
        b[0] = rs16(q); b[1] = rs16(q + 2); b[2] = rs16(q + 4);
        const float d = seg_d2(p, a, b); if (d < best) best = d;
        memcpy(a, b, sizeof a);
        j = (int16_t)r16(q + 6);
    }
    const u32 t = r16(l + 2) & 0xFFu;
    if (t < n && okp(tab + 2 * t)) {
        const u32 to = base + r16(tab + 2 * t);
        b[0] = rs16(to); b[1] = rs16(to + 2); b[2] = rs16(to + 4);
        const float d = seg_d2(p, a, b); if (d < best) best = d;
    }
    return best;
}
/* way i's line: its link at the fork and the links of the sections in set (its own sections, or all it reaches) */
static float way_d2(int i, const unsigned char* set, const float* p) {
    const u32 base = g_ws.base, n = g_ws.n, tab = r32(base + 8);
    const u32 f = sec_link_flags(g_way[i].sec, g_way[i].link);
    float best = f ? link_d2(base, n, (u32)g_way[i].sec, f - 10, p) : 1e30f;
    for (u32 s = 0; s < n; s++) {
        if (!GETB(set, s) || !okp(tab + 2 * s)) continue;
        for (u32 l = base + r16(tab + 2 * s) + 6; okp(l + 12) && r16(l) != 0xFFFFu; l += 12) {
            const float d = link_d2(base, n, s, l, p); if (d < best) best = d;
        }
    }
    return best;
}
static unsigned char g_sw[16][64];                          /* lookups running with the kart on another way (racer, fork) */
static void ways_switch(int k, u32 racer, const char* lv) {
    static int on_ = -1; if (on_ < 0) { const char* e = getenv("SNC_BOTSWITCH"); on_ = !(e && !strcmp(e, "0")); }
    if (!on_ || k < 0 || !g_rk[k].plans || g_ws.n == 0 || g_ws.n > 255) return;
    const u32 car = okp(racer + 0xAC0) ? r32(racer + 0xABC) : 0, kart = okp(car + 0x118) ? r32(car + 0x114) : 0;
    if (!okp(kart + 0x1FC)) return;
    float p[3];
    for (int q = 0; q < 3; q++) { const u32 v = r32(kart + 0x1F0 + 4u * (u32)q); memcpy(&p[q], &v, 4); }
    if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2])) return;
    const u32 rsec = r32(racer + 0xC4) >> 24;
    const int wn = g_wn < 64 ? g_wn : 64;
    for (int i = 0; i < wn; i++) {
        const Way* F = &g_way[i];
        if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;
        const int pick = g_rk[k].pick[i & 63];
        bool hit = false;
        (void)rsec;
        if (pick >= 0 && pick < wn) {
            float own = -1;
            for (int j = 0; j < wn && !hit; j++) {
                if (j == pick || g_way[j].sec != F->sec || strcasecmp(lv, g_way[j].level)) continue;
                if (way_d2(j, g_ws.excl[j], p) >= WAY_NEAR * WAY_NEAR) continue;
                if (own < 0) { const float q[3] = {p[0], p[1] - WAY_KART, p[2]}; g_up = WAY_UP; own = way_d2(pick, g_ws.reach[pick], q); g_up = 1.0f; }
                if (own <= WAY_FAR * WAY_FAR) continue;
                hit = true;
                g_sw[k][i & 63] = (unsigned char)(g_sw[k][i & 63] + (own > WAY_LOST * WAY_LOST ? 3 : 1));
                if (g_sw[k][i & 63] >= WAY_FIELDS) {
                    if (g_log) fprintf(stderr, "botswitch: field %llu racer %d e %08X fork %d: its kart is on the %s (%.0f from its own way) at %.0f %.0f %.0f%c",
                                       (unsigned long long)vi_fields(), k, racer, F->sec, j == i ? "way on" : "split", sqrtf(own), p[0], p[1], p[2], 10);
                    g_rk[k].pick[i & 63] = j; g_sw[k][i & 63] = 0;       /* (kept for the lap: botroute_plan rolls a fork once a lap) */
                }
            }
        }
        if (!hit) g_sw[k][i & 63] = 0;
    }
}

/* an AI racer's update (0x8000C880, r3 its controller): a new race starts the rolls again; its own ways at the forks */
/* A racer wedged with the gas down: the game's own stuck check does not see it (found on a track with a loop: two
   racers that came off the loop stood against its frame at full throttle to the end of the race, 10700 and 3600
   fields, their place on the line not moving, no respawn). On a level with splits or a loop, a racer in the race that
   holds the gas and stays within STUCK_R for STUCK_T is respawned by the game's own respawn (fn_800465C4).
   SNC_BOTUNSTICK=0: off. (2026-12-29: it counted 360 updates, one a picture - 6 s at 60 FPS, but 1.5 s at 240 and a
   third of a second at 1000: bots were respawned on the spot at the start and after every knock.) */
#define STUCK_R 8.0f
#define STUCK_T 360.0        /* 6 s, in 60ths of the game's time */
static struct { float p[3]; double t, at; } g_st[16];
static void unstick(CPUState* c, int k, u32 e) {
    static int on_ = -1; if (on_ < 0) { const char* v = getenv("SNC_BOTUNSTICK"); on_ = !(v && !strcmp(v, "0")); }
    if (!on_ || k < 0 || k >= 16 || !okp(e + 0xB00)) return;
    const u32 car = r32(e + 0xABC), kart = okp(car + 0x118) ? r32(car + 0x114) : 0;
    if (!okp(kart + 0x5C8)) return;
    const float p[3] = {rfl(kart + 0x1F0), rfl(kart + 0x1F4), rfl(kart + 0x1F8)};
    const double now = vi_time60f(), dt = now - g_st[k].at;    /* (over 6: it was not updated for a while, a pause) */
    g_st[k].at = now;
    const float d[3] = {p[0] - g_st[k].p[0], p[1] - g_st[k].p[1], p[2] - g_st[k].p[2]};
    if (r32(e + 0xAA0) != 1 || rfl(kart + 0x5C0) < 0.5f || d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > STUCK_R * STUCK_R) {
        memcpy(g_st[k].p, p, sizeof p); g_st[k].t = 0;
        return;
    }
    if (dt > 0.0 && dt <= 6.0) g_st[k].t += dt;
    if (g_st[k].t < STUCK_T) return;
    g_st[k].t = 0;
    fprintf(stderr, "botroute: field %llu racer %08X wedged at (%.0f, %.0f, %.0f) with the gas down: respawned%c", (unsigned long long)vi_fields(), e, p[0], p[1], p[2], 10);
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = e;
    m_call_guest(c, 0x800465C4u);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}

bool botroute_ai(CPUState* c) {
    const bool act = on();
    const u32 ctl = (u32)c->gpr[3];
    if (!okp(ctl + 140)) return false;
    if (g_log) {   /* (tests, reads only) the AI's own way: its planner's section > next section, when it changes */
        static struct { u32 ctl, v; } seen[16];
        u32 pl = 0;
        for (int q = 0; q < 16; q++) if (g_pl[q].ctl == ctl) pl = g_pl[q].pl;
        if (okp(pl + 0x38)) {
            const u32 w = r32(pl + 0x34), v = (w >> 24) << 8 | (w & 255);
            int i = 0;
            while (i < 16 && seen[i].ctl && seen[i].ctl != ctl) i++;
            if (i == 16) { memset(seen, 0, sizeof seen); i = 0; }
            if (seen[i].ctl != ctl || seen[i].v != v) {
                seen[i].ctl = ctl; seen[i].v = v;
                fprintf(stderr, "botway: %llu %08X %u %u%c", (unsigned long long)vi_fields(), ctl, w >> 24, w & 255, 10);
            }
        }
        if (okp(pl + 0x68)) {   /* (tests, reads only) SNC_BOTAIM=x0,x1,z0,z1: in that box, each field: the AI's place, the direction of
                                   its steering target (planner +32..+40, of its last update) and its record */
            static int have = -1; static float bx[4];
            if (have < 0) { const char* e = getenv("SNC_BOTAIM"); have = e && sscanf(e, "%f,%f,%f,%f", &bx[0], &bx[1], &bx[2], &bx[3]) == 4; }
            const float x = rfl(pl), z = rfl(pl + 8);
            if (have && x >= bx[0] && x <= bx[1] && z >= bx[2] && z <= bx[3])
                fprintf(stderr, "botaim: %llu %08X %.1f %.1f %.1f %.3f %.3f %.3f %08X %08X %.2f%c", (unsigned long long)vi_fields(), r32(ctl + 24) - 12, x, rfl(pl + 4), z,
                        rfl(pl + 32), rfl(pl + 36), rfl(pl + 40), r32(pl + 0x34), r32(pl + 88), rfl(pl + 92), 10);
        }
    }
    if (!act) return false;
    const u64 now = vi_time60();
    if (r32(ctl + 132) == 0 && now - g_sreset > NEW_RACE_GAP) { g_sreset = now; g_races++; memset(g_rk, 0, sizeof g_rk); }
    {   const int k0 = sp_racer(ctl); const u32 e = r32(ctl + 24); g_rk[k0].racer = okp(e) ? e - 12 : 0;
        bool botloop_level(const char*);
        if (g_mode == 5 && okp(e) && (lv_ways(ailoop_race_level()) || botloop_level(ailoop_race_level()))) unstick(c, k0, e - 12); }
    if (g_mode != 5) sp_apply(g_mode == 2 ? -1 : sp_racer(ctl), ailoop_race_level());   /* (tests: the earlier tries marked here) */
    return false;
}

/* A racer's place on the racing line (0x8018B440: r5 its record, the racer's +0xC4; every frame, from the racer's own
   update, which is not its AI's): the lookup leaves out links with bit 15, and an AI racer's route is planned again
   from that record whenever the record is off its route for a while. So the marks must be the racer's own here: its
   AI's update is too early (by the racer's lookup another racer's marks were in the links, and the record - and then
   the route - took any way at a fork). Other callers (the player, respawn spots): every way open.
   SNC_BOTLOCATE=0 off (tests). */
bool botroute_locate(CPUState* c) {
    static int on_ = -1, in; if (on_ < 0) { const char* e = getenv("SNC_BOTLOCATE"); on_ = !(e && !strcmp(e, "0")); }
    if (in || !on_ || !g_wn || !on() || g_mode != 5 || c->lr != 0x8004A4F0u) return false;
    const char* lv = ailoop_race_level();
    if (!lv_ways(lv)) return false;
    const u32 racer = (u32)c->gpr[5] - 0xC4u;
    int k = -1;
    for (int i = 0; i < 16 && g_rk[i].ctl; i++) if (g_rk[i].racer == racer) { k = i; break; }
    if (k < 0 || !g_rk[k].plans) return false;                  /* (the player, a racer before its first plan: all open) */
    ways_build(lv);
    ways_switch(k, racer, lv);
    /* the marks last for this one lookup: the game's own lookup run from here, then every link as it was (the AI's
       update looks other things up on the line - with a racer's marks left in it, racers ran 6 wide of a narrow
       gate and stuck: 9 respawns there in 6 races against 1) */
    const u32 lr = c->lr;
    sp_apply2(k, lv, 0);
    ways_mark(k, lv, true);
    in = 1;
    m_call_guest(c, 0x8018B440u);
    in = 0;
    sp_apply2(-1, lv, 2);
    ways_mark(-1, lv, false);
    c->lr = lr; c->pc = lr;
    return true;
}

/* an AI racer's route plan (0x8016CC00, r4 its planner: +0x54 its search job, none yet: a new plan starts now; +0x64
   the racer's +0x90): its roll at each fork of the level raced, one per lap */
bool botroute_plan(CPUState* c) {
    const bool act = g_wn && on();
    {   /* (the way log) each racer's planner as the game hands it over */
        const u32 p = (u32)c->gpr[4], rp0 = okp(p + 0x68) ? r32(p + 0x64) : 0;
        if (g_log && okp(rp0)) {
            int q = 0;
            while (q < 16 && g_pl[q].ctl && g_pl[q].ctl != rp0 - 0x90u) q++;
            if (q == 16) { memset(g_pl, 0, sizeof g_pl); q = 0; }
            g_pl[q].ctl = rp0 - 0x90u; g_pl[q].pl = p;
        }
    }
    if (!act) return false;
    const u32 pl = (u32)c->gpr[4];
    if (!okp(pl + 0x68) || r32(pl + 0x54) != 0) return false;
    const u32 rp = r32(pl + 0x64);
    if (!okp(rp)) return false;
    const char* lv = ailoop_race_level();
    if (!lv_ways(lv)) return false;
    const int k = sp_racer(rp - 0x90);
    {   const u32 g0 = r32(pl + 72), g1 = trunk_goal(g0);
        if (g1 != g0) { u8* p = g_m.cpu->ram + (pl + 72 - 0x80000000u); p[0] = 0; p[1] = 0; p[2] = 0; p[3] = (u8)g1;
                        if (g_log) fprintf(stderr, "botplan: field %llu racer %d goal %u is on a way of a split: %u instead%c", (unsigned long long)vi_fields(), k, g0, g1, 10); }
    }
    if (g_log) fprintf(stderr, "botplan: field %llu racer %d from section %u (first point %u, next point %u, next section %u) goal %08X, +96 %08X +100>+4 %08X%c",
                       (unsigned long long)vi_fields(), k, r32(pl + 0x34) >> 24, r32(pl + 0x34) >> 16 & 255, r32(pl + 0x34) >> 8 & 255, r32(pl + 0x34) & 255,
                       r32(pl + 72), r32(pl + 96), okp(r32(pl + 100) + 8) ? r32(r32(pl + 100) + 4) : 0, 10);
    if (g_log && g_rk[k].steps) fprintf(stderr, "botplantime: racer %d plan %u: %u steps over %llu fields%c", k, g_rk[k].plans, g_rk[k].steps,
                                        (unsigned long long)(g_rk[k].step1 - g_rk[k].step0 + 1), 10);
    g_rk[k].steps = 0;
    g_rk[k].planner = pl;
    const u32 n = ++g_rk[k].plans;
    /* the roll's lap: one roll per fork and lap (2026-12-11, user: "Bots seem to often ... struggle deciding between 2
       paths and goes in zigzag" - a racer plans again at every checkpoint, about once a second, and each plan rolled
       anew, so near a fork it changed its mind back and forth); its racer entity's lap count (+0xAD4), or the plans
       when it cannot be read. SNC_BOTSPLITROLL=plan: a roll per plan (tests: as before) */
    static int per_plan = -1;
    if (per_plan < 0) { const char* e = getenv("SNC_BOTSPLITROLL"); per_plan = e && !strcmp(e, "plan"); }
    const u32 ctl = rp - 0x90, e24 = okp(ctl + 28) ? r32(ctl + 24) : 0, ent = e24 - 12u;
    const u32 lap = !per_plan && okp(e24) && okp(ent + 0xAD8) && r32(ent + 0xAD4) < 64 ? r32(ent + 0xAD4) : 0x10000u + n;
    u32 hl = 2166136261u;
    for (const char* p = lv; *p; p++) hl = (hl ^ (u32)(unsigned char)(*p | 0x20)) * 16777619u;
    for (int i = 0; i < g_wn; i++) {
        const Way* F = &g_way[i];
        if (F->pc >= 0 || strcasecmp(lv, F->level)) continue;
        /* once per lap, and not while the racer is at the fork or on one of its ways (a new lap's roll would shut
           the way it is on; a way its kart was found on - ways_switch - stays its way for the lap) */
        if (g_rk[k].lap[i & 63] == lap + 1u) continue;
        if (i < 64 && g_rk[k].lap[i & 63] && g_ws.n && !strcmp(g_ws.level, lv)) {
            const u32 rsec = r32(pl + 0x34) >> 24;
            bool in = rsec == (u32)F->sec;
            for (int j = 0; j < g_wn && j < 64 && !in; j++)
                in = g_way[j].sec == F->sec && !strcasecmp(lv, g_way[j].level) && rsec < 256 && GETB(g_ws.excl[j], rsec);
            if (in) continue;
        }
        g_rk[k].lap[i & 63] = lap + 1u;
        static int seed = -1; if (seed < 0) { const char* e = getenv("SNC_BOTSEED"); seed = e ? atoi(e) & 0xFFFF : 0; }   /* (tests: other rolls) */
        const u32 h = mix32(mix32(mix32(mix32(hl, (u32)k), lap), g_races + (u32)seed * 977u), (u32)F->sec);
        const float roll = (float)(h % 10000u) / 100.0f;      /* 0 .. 99.99 */
        float cum = 0; int pick = i;                          /* (the way on takes what the splits leave) */
        for (int j = 0; j < g_wn; j++) {
            const Way* S = &g_way[j];
            if (S->pc < 0 || S->sec != F->sec || strcasecmp(lv, S->level)) continue;
            cum += S->pc;
            if (roll < cum) { pick = j; break; }
        }
        g_rk[k].pick[i & 63] = pick;
        if (g_log) fprintf(stderr, "botsplit: field %llu racer %d (%08X) plan %u lap %u: fork %d -> %s (roll %.2f) e %08X%c", (unsigned long long)vi_fields(),
                           k, rp - 0x90, n, lap, F->sec, pick == i ? "way on" : "split", roll, g_rk[k].racer, 10);
    }
    return false;
}

/* one step of a route search (0x8018BDA4: r3 the searcher, r4 the search's slot): the ways of the racer whose search it
   is (its planner's job's +0xC is the slot); another search (not a racer's plan): all ways open */
static int g_in_fast;
bool botroute_search(CPUState* c) {
    if (g_in_fast || !g_wn || !on()) return false;
    const u32 slot = (u32)c->gpr[4];
    int k = 0;
    for (; k < 16 && g_rk[k].ctl; k++) {
        const u32 pl = g_rk[k].planner;
        if (!pl || !okp(pl + 0x58)) continue;
        const u32 job = r32(pl + 0x54);
        if (okp(job + 0x10) && r32(job + 0xC) == slot) break;
    }
    if (k == 16 || !g_rk[k].ctl) { k = -1; g_smiss++; } else g_smatch++;
    if (g_mode != 5) sp_apply(g_mode == 3 ? -1 : k, ailoop_race_level());          /* (tests: the earlier tries) */
    if (g_log && k >= 0) {   /* (tests) once per plan: the forks' links as this racer's search sees them, and the search's own state */
        static u32 lastp[16];
        if (lastp[k] != g_rk[k].plans) {
            lastp[k] = g_rk[k].plans;
            fprintf(stderr, "botsearch: field %llu racer %d plan %u slot %08X flags %08X goal %u rand %u:", (unsigned long long)vi_fields(), k, g_rk[k].plans, slot,
                    okp(slot + 44) ? r32(slot + 32) : 0, okp(slot + 44) ? r32(slot + 16) : 0, okp(slot + 44) ? r32(slot + 40) : 0);
            for (int i = 0; i < g_wn; i++) {
                const u32 f = sec_link_flags(g_way[i].sec, g_way[i].link);
                if (f) fprintf(stderr, " s%d/%d cost %u len %04X%s", g_way[i].sec, g_way[i].link, r16(f - 10), r16(f), g_rk[k].pick[i & 63] == i ? "" : "");
            }
            fprintf(stderr, "%c", 10);
        }
    }
    if (g_log && !((g_smatch + g_smiss) % 3000)) fprintf(stderr, "botsplit: search steps of a racer %u, others %u%c", g_smatch, g_smiss, 10);
    if (k >= 0) { if (!g_rk[k].steps++) g_rk[k].step0 = vi_fields(); g_rk[k].step1 = vi_fields(); }
    /* The game's search takes one section a step, a step a frame for each search: a plan over a line with several
       ways takes a second or more, and until it is done the racer steers by its last route, whose place along it no
       longer follows the kart (found: with the plans' goals moved on to the trunk - longer searches - racers fell
       off a jump far from any fork, 6 in 6 first laps against 0). On a level with splits the rest of the search is
       run at once: the same steps, the same result, no wait. SNC_BOTFAST=1: a step a frame as the game (tests). */
    static int fast = -1; if (fast < 0) { const char* e = getenv("SNC_BOTFAST"); fast = e && atoi(e) > 0 ? atoi(e) : 256; }
    if (g_mode == 5 && lv_ways(ailoop_race_level()) && okp(slot + 44)) {
        /* this racer's costs for the length of its steps only (run from here), then every link as it was */
        const char* lv = ailoop_race_level();
        u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer;
        f64 fpr[32], ps1[32];
        memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
        sp_apply2(k, lv, 1);
        g_in_fast = 1;
        for (int i = 0; i < fast; i++) {
            if (i && (int32_t)r32(slot + 32) < 0) break;                      /* (+32 turns negative when the search is done) */
            const u32 open = r32(slot + 24);
            if (i && (!okp(open + 12) || r32(open + 8) == 0)) break;          /* nothing left to look at */
            c->gpr[3] = gpr[3]; c->gpr[4] = gpr[4];
            m_call_guest(c, 0x8018BDA4u);
            if (k >= 0 && i) g_rk[k].steps++;
        }
        g_in_fast = 0;
        sp_apply2(-1, lv, 2);
        memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
        c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = lr;
        return true;
    }
    return false;
}

