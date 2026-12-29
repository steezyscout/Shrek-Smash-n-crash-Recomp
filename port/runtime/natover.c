/* Two of the game's own slow loops natively (2026-12-29, "recheck the whole port"), with exactly the game's results.

   1. The transparent draw list's sort 0x8007FF70 (list r3: count +0, entries +0x14, "dirty" +0x10): a bubble sort far to near
      by the distance at entry +0x28, by texture (W(W(W(e+8)+0x18) + 4 H(e+4))) where two are within 0.0001. It always ran all
      n passes (n^2 / 2 steps: 4 % of the game thread, 10 % with four players: up to 263 entries). The same passes here, but
      a pass that swaps nothing ends it: the later passes compare the same neighbours again. (The comparison is not a
      real order - "within 0.0001" - so another algorithm could give another result.)

   2. The overlap pass 0x801667E8 (tree r3, r4 "enter" / r5 "stay" calls): every moving object's box against the boxes in the
      cells of the level's tree, 2000 - 3600 list walks a tick, most of them empty (4 - 14 % of the game thread). Here each
      object is walked first, only reading: without an overlap that would call something, it has no effect and is skipped (97 -
      99 %); else the game's own code runs for it, so callbacks run as before. (The walk down the tree keeps comparing with the
      START cell's plane, as the game does.)

   SNC_NATOVER=0 off; =verify: the sort is compared with the game's own, and the pass always runs in the game, with its overlaps
   counted (hooks 0x801665D8 and 0x801667E8, only in a test build's hook list) against the ones found here. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void m_call_guest(CPUState* c, u32 func);
#define GUEST_RET 0x80000104u
static int g_mode = -1;
static bool g_inside;
static u64 st_sort, st_el, st_pass, st_vbad, st_scan, st_skip, st_sub, st_subskip, st_found, st_guest, st_unknown, st_upskip, st_passes, st_gsum;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 W(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline u32 H(u32 a) { u16 v; memcpy(&v, P(a), 2); return __builtin_bswap16(v); }
static inline void SW(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline float F(u32 a) { u32 v = W(a); float f; memcpy(&f, &v, 4); return f; }
static bool on(void) {
    if (g_mode < 0) { const char* e = getenv("SNC_NATOVER"); g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0; }
    return g_mode && !g_inside;
}

/* ---- the sort ---- */
typedef struct { float k; u32 p, tex; } SE;
static SE* g_se;
static u32 g_secap;
static bool tex_of(SE* e) {                               /* (read when first needed: only near-equal distances ask) */
    if (e->tex != 0xFFFFFFFFu) return true;
    if (!okp(e->p, 48)) return false;
    const u32 a = W(e->p + 8);
    if (!okp(a, 32)) return false;
    const u32 t = W(a + 0x18) + 4 * H(e->p + 4);
    if (!okp(t, 4)) return false;
    e->tex = W(t);
    return true;
}
static bool sort_native(u32 base, u32 n) {
    if (n > g_secap) { g_secap = n * 2; g_se = (SE*)realloc(g_se, g_secap * sizeof *g_se); }
    for (u32 i = 0; i < n; i++) {
        const u32 p = W(base + 4 * i);
        if (!okp(p, 48)) return false;
        g_se[i].p = p; g_se[i].k = F(p + 0x28); g_se[i].tex = 0xFFFFFFFFu;
    }
    SE* const e = g_se;
    for (u32 i = 0; i < n; i++) {
        bool swapped = false;
        st_pass++;
        SE cur = e[n - 1];                                /* the entry on its way to the front */
        for (u32 j = n - 1; j > i; j--) {
            SE* const q = &e[j - 1];
            bool sw = cur.k > q->k;
            if (!sw) {
                float d = cur.k - q->k;
                if (!(d >= 0.0f)) d = -d;
                if (d <= 9.999999747378752e-05f) {
                    if (!tex_of(&cur) || !tex_of(q)) return false;
                    sw = cur.tex > q->tex;
                }
            }
            if (sw) { e[j] = *q; swapped = true; }
            else { e[j] = cur; cur = *q; }
        }
        e[i] = cur;
        if (!swapped) break;
    }
    return true;
}
static bool sort_hook(CPUState* c) {
    const u32 l = (u32)c->gpr[3];
    if (!okp(l, 24)) return false;
    const u32 n = W(l), base = W(l + 0x14);
    if ((s32)n <= 0 || n > 0x10000u || (base & 3u) || !okp(base, 4 * n)) return false;
    if (!sort_native(base, n)) return false;
    st_sort++; st_el += n;
    if (g_mode == 2) {
        const u32 lr = (u32)c->lr, sp = (u32)c->gpr[1];
        g_inside = true; m_call_guest(c, 0x8007FF70u); g_inside = false;
        if (W(sp + 4) == GUEST_RET) SW(sp + 4, lr);
        c->lr = lr;
        for (u32 i = 0; i < n; i++) if (W(base + 4 * i) != g_se[i].p) { if (st_vbad++ < 5) fprintf(stderr, "natover: sort DIFFERS at %u of %u%c", i, n, 10); break; }
        c->pc = lr;
        return true;
    }
    for (u32 i = 0; i < n; i++) SW(base + 4 * i, g_se[i].p);
    SW(l + 0x10, 0);
    c->gpr[0] = 0;
    c->pc = (u32)c->lr;
    return true;
}

/* ---- the overlap pass (reads only) ---- */
/* an object's box: 0x8015F7CC(o, 0, &box) = the first class up its line with a method +0x40; the two methods there are return
   a fixed place in the object. 0 = another method: the game does it */
static u32 box_of(u32 o) {
    if (!okp(o, 0x188)) return 0;
    u32 k = W(o);
    for (int g = 0; g < 32; g++) {
        if (!okp(k, 0x44)) return 0;
        const u32 fn = W(k + 0x40);
        if (fn == 0x8015E00Cu) return o + 0xD0;
        if (fn == 0x8015EE28u) return o + 0x168;
        if (fn) return 0;
        k = W(k);
    }
    return 0;
}
typedef struct { u32 self, cells; s32 count; u32 cb; float c[3], h[3], lo[3], hi[3]; int found; bool all; } Scan;   /* all: count every one */
static bool scan_cell(Scan* s, s32 i) {                   /* false: something the game must do itself */
    u32 nd = W(s->cells + 32 * (u32)i + 0x18);
    for (int g = 0; nd; g++) {
        const u32 o = nd - 0x64;
        if (g > 100000 || !okp(nd, 4)) return false;
        const u32 b = box_of(o);
        if (!b) return false;
        if (o != s->self) {
            bool hit = true;
            for (int a = 0; a < 3 && hit; a++) {
                float d = F(b + 4 * a) - s->c[a];
                if (!(d >= 0.0f)) d = -d;
                if (d > F(b + 0x10 + 4 * a) + s->h[a]) hit = false;
            }
            if (hit && W(W(o) + s->cb)) { s->found++; if (!s->all) return true; }
        }
        nd = W(nd);
    }
    return true;
}
static bool scan_tree(Scan* s, s32 i, int depth) {        /* 0x8016664C */
    if (depth > 40) return false;
    if (i >= s->count) return true;
    const u32 axis = W(s->cells + 32 * (u32)i);
    const float split = F(s->cells + 32 * (u32)i + 4);
    if (axis > 3) return false;
    for (;;) {
        if (i >= s->count) return true;
        if (!scan_cell(s, i)) return false;
        if (s->found && !s->all) return true;
        if (axis == 3) break;
        if (s->hi[axis] < split) i = 2 * i + 1;
        else if (s->lo[axis] > split) i = 2 * i + 2;
        else break;
    }
    const s32 l = 2 * i + 1;
    if (l >= s->count) return true;
    if (!scan_tree(s, l, depth + 1)) return false;
    if (s->found && !s->all) return true;
    return scan_tree(s, l + 1, depth + 1);
}
static bool scan_self(Scan* s, u32 self, u32 box) {
    if (!okp(box, 32)) return false;
    s->self = self;
    for (int a = 0; a < 3; a++) {
        s->c[a] = F(box + 4 * a); s->h[a] = F(box + 0x10 + 4 * a);
        s->lo[a] = s->c[a] - s->h[a]; s->hi[a] = s->c[a] + s->h[a];
    }
    return true;
}
/* one moving object of the pass (in the loop of 0x801667E8: object r30, cell r24, cells r27, tree r22, flags r25 / r26): the
   cells above its own, then the tree below it. No overlap that would call something: on to the next object */
static int g_pred;                                        /* verify: overlaps found for the objects of this pass so far */
static bool obj_hook(CPUState* c, u32 box) {
    Scan s; memset(&s, 0, sizeof s);
    s.cells = (u32)c->gpr[27]; s.all = g_mode == 2;
    const u32 t = (u32)c->gpr[22];
    if (!okp(t, 0x2C) || (!c->gpr[25] && !c->gpr[26])) return false;
    s.count = (s32)W(t + 0x24); s.cb = c->gpr[25] ? 0x38 : 0x3C;
    const s32 i = (s32)c->gpr[24];
    if (i < 0 || i >= s.count || s.count > 0x100000 || !okp(s.cells, 32 * (u32)s.count)) return false;
    st_scan++;
    if (!scan_self(&s, (u32)c->gpr[30], box)) { st_unknown++; return false; }
    for (s32 k = i; k > 0;) {
        k = (k - 1) >> 1;
        if (!scan_cell(&s, k)) { st_unknown++; return false; }
        if (s.found && !s.all) { st_found++; return false; }
    }
    if (!scan_tree(&s, i, 0)) { st_unknown++; return false; }
    if (g_mode == 2) { g_pred += s.found; return false; }
    if (s.found) { st_found++; return false; }
    st_skip++;
    c->pc = 0x801668C4u;
    return true;
}
/* the game does this object: at least the parts of its walk without overlaps are left out */
static bool up_hook(CPUState* c) {                        /* 0x80166878: the cell above r31 is next */
    if (g_mode == 2) return false;
    Scan s; memset(&s, 0, sizeof s);
    s.cells = (u32)c->gpr[27]; s.cb = c->gpr[25] ? 0x38 : 0x3C;
    if ((!c->gpr[25] && !c->gpr[26]) || !scan_self(&s, (u32)c->gpr[30], (u32)c->gpr[29])) return false;
    for (s32 k = (s32)c->gpr[31]; k > 0;) {
        k = (k - 1) >> 1;
        if (!okp(s.cells + 32 * (u32)k, 32) || !scan_cell(&s, k) || s.found) return false;
    }
    st_upskip++;
    c->pc = 0x801668A4u;
    return true;
}
static bool sub_hook(CPUState* c) {                       /* 0x8016664C(self r3, box r4, cells r5, count r6, cell r7, r8, r9) */
    if (g_mode == 2) return false;
    Scan s; memset(&s, 0, sizeof s);
    s.cells = (u32)c->gpr[5]; s.count = (s32)c->gpr[6];
    if (!c->gpr[8] && !c->gpr[9]) return false;
    s.cb = c->gpr[8] ? 0x38 : 0x3C;
    if (s.count <= 0 || s.count > 0x100000 || !okp(s.cells, 32 * (u32)s.count) || (s32)c->gpr[7] < 0) return false;
    st_sub++;
    if (!scan_self(&s, (u32)c->gpr[3], (u32)c->gpr[4]) || !scan_tree(&s, (s32)c->gpr[7], 0) || s.found) return false;
    st_subskip++;
    c->pc = (u32)c->lr;
    return true;
}

bool natover_hook(CPUState* c, u32 a) {
    if (!on()) return false;
    switch (a) {
    case 0x8007FF70u: return sort_hook(c);
    case 0x80166854u: { const u32 b = box_of((u32)c->gpr[30]); return b && obj_hook(c, b); }                 /* before the game asks for its box */
    case 0x80166870u: return !box_of((u32)c->gpr[30]) && obj_hook(c, W((u32)c->gpr[1] + 8));                  /* another method: its answer */
    case 0x80166878u: return up_hook(c);
    case 0x8016664Cu: return sub_hook(c);
    case 0x801665D8u: if (W(W((u32)c->gpr[31]) + (c->gpr[26] ? 0x38 : 0x3C))) st_guest++; return false;    /* (test build) */
    case 0x801667E8u:                                                                                        /* (test build: a pass begins) */
        if (g_mode == 2) { st_passes++; if ((u64)g_pred != st_guest && st_vbad++ < 10) fprintf(stderr, "natover: a pass had %d overlaps here, %llu in the game%c", g_pred, (unsigned long long)st_guest, 10);
                           st_gsum += st_guest; st_guest = 0; g_pred = 0; }
        return false;
    }
    return false;
}
void natover_report(void) {
    if (!st_sort && !st_scan) return;
    fprintf(stderr, "native transparent sort: %llu lists, %llu entries, %llu passes; native overlap test: %llu objects, %llu skipped, %llu with overlaps, "
                    "%llu left to the game; parts below %llu, %llu skipped, above %llu skipped", (unsigned long long)st_sort, (unsigned long long)st_el, (unsigned long long)st_pass,
            (unsigned long long)st_scan, (unsigned long long)st_skip, (unsigned long long)st_found, (unsigned long long)st_unknown,
            (unsigned long long)st_sub, (unsigned long long)st_subskip, (unsigned long long)st_upskip);
    if (g_mode == 2) fprintf(stderr, "; verify: %llu passes, %llu overlaps, %llu differ", (unsigned long long)st_passes, (unsigned long long)st_gsum, (unsigned long long)st_vbad);
    fprintf(stderr, "%c", 10);
}
