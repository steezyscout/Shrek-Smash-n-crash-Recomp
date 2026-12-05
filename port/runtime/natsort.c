/* NATIVE RENDERER stage 4/5: the draw-list sort natively (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md).

   The scene's list passes (0x8014D6AC / 0x8014D860) sort lists of entity pointers by distance with the C
   library's qsort 0x8024A774 (4.4BSD: Bentley-McIlroy partitioning, median of 3 / ninther above 40, insertion
   sort below 7 and when a pass swapped nothing; left part recursive, right part looped) and the comparison
   0x8014D630: 1 if [*a + 28] < [*b + 28] (the distance the visibility pass wrote), else -1 - never 0: far to
   near (back to front). ~2.5% of the
   game thread at 240 Hz. Hook 0x8024A774: for that comparison and 4-byte elements, the same algorithm in C on
   {distance, pointer} pairs (the distances do not change during a sort; an unordered compare is "not less", as
   fcmpu), so the order - ties included - is the guest's. Other callers keep the guest function.
   SNC_NATSORT=0 off; =verify: native into a copy, the guest sorts, compared. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void m_call_guest(CPUState* c, u32 func);
#define QSORT 0x8024A774u
#define CMP_DIST 0x8014D630u
#define GUEST_RET 0x80000104u

static int g_mode = -1;
static bool g_inside;
static u64 st_calls, st_native, st_elems, st_vcmp, st_vbad;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 W(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline void SW(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline float F(u32 a) { u32 v = W(a); float f; memcpy(&f, &v, 4); return f; }

typedef struct { float k; u32 p; } E;
static inline int cmp(const E* a, const E* b) { return a->k < b->k ? 1 : -1; }   /* (bclr 4,0: -1 unless a < b) */
static inline void swp(E* a, E* b) { E t = *a; *a = *b; *b = t; }
static inline void vecswap(E* a, E* b, size_t n) { for (size_t i = 0; i < n; i++) swp(a + i, b + i); }
static inline E* med3(E* a, E* b, E* c) {
    return cmp(a, b) < 0 ? (cmp(b, c) < 0 ? b : (cmp(a, c) < 0 ? c : a))
                         : (cmp(b, c) > 0 ? b : (cmp(a, c) < 0 ? a : c));
}
static void insertion(E* a, size_t n) {
    for (E* pm = a + 1; pm < a + n; pm++)
        for (E* pl = pm; pl > a && cmp(pl - 1, pl) > 0; pl--) swp(pl, pl - 1);
}
static void bsd_qsort(E* a, size_t n) {
loop:;
    int swap_cnt = 0;
    if (n < 7) { insertion(a, n); return; }
    E* pm = a + n / 2;
    if (n > 7) {
        E *pl = a, *pn = a + (n - 1);
        if (n > 40) {
            size_t d = n / 8;
            pl = med3(pl, pl + d, pl + 2 * d);
            pm = med3(pm - d, pm, pm + d);
            pn = med3(pn - 2 * d, pn - d, pn);
        }
        pm = med3(pl, pm, pn);
    }
    swp(a, pm);
    E *pa = a + 1, *pb = a + 1, *pc = a + (n - 1), *pd = a + (n - 1);
    for (;;) {
        int r;
        while (pb <= pc && (r = cmp(pb, a)) <= 0) {
            if (r == 0) { swap_cnt = 1; swp(pa, pb); pa++; }
            pb++;
        }
        while (pb <= pc && (r = cmp(pc, a)) >= 0) {
            if (r == 0) { swap_cnt = 1; swp(pc, pd); pd--; }
            pc--;
        }
        if (pb > pc) break;
        swp(pb, pc);
        swap_cnt = 1;
        pb++; pc--;
    }
    if (swap_cnt == 0) { insertion(a, n); return; }
    E* pn = a + n;
    size_t r = (size_t)(pa - a) < (size_t)(pb - pa) ? (size_t)(pa - a) : (size_t)(pb - pa);
    vecswap(a, pb - r, r);
    size_t r2 = (size_t)(pd - pc), r3 = (size_t)(pn - pd - 1);
    r = r2 < r3 ? r2 : r3;
    vecswap(pb, pn - r, r);
    if ((r = (size_t)(pb - pa)) > 1) bsd_qsort(a, r);
    if ((r = (size_t)(pd - pc)) > 1) { a = pn - r; n = r; goto loop; }
}

static E* g_buf;
static u32 g_cap;
/* the sort of n entity pointers at base into g_buf; false if a pointer is not in RAM */
static bool sort_native(u32 base, u32 n) {
    if (n > g_cap) { g_cap = n * 2 + 64; g_buf = (E*)realloc(g_buf, sizeof(E) * g_cap); }
    for (u32 i = 0; i < n; i++) {
        u32 p = W(base + 4 * i);
        if (!okp(p, 32)) return false;
        g_buf[i].p = p;
        g_buf[i].k = F(p + 28);
    }
    bsd_qsort(g_buf, n);
    return true;
}

/* hook 0x8024A774(base r3, n r4, size r5, compare r6) */
bool natsort_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NATSORT");
        g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0;
    }
    if (!g_mode || g_inside) return false;
    u32 base = (u32)c->gpr[3], n = (u32)c->gpr[4];
    if ((u32)c->gpr[6] != CMP_DIST || (u32)c->gpr[5] != 4 || (base & 3u) || n > 0x40000u || !okp(base, 4 * (n ? n : 1)))
        return false;
    st_calls++;
    if (!sort_native(base, n)) return false;
    if (g_mode == 2) {                                    /* the guest sorts, then compare */
        u32 lr = (u32)c->lr, sp = (u32)c->gpr[1];
        g_inside = true;
        m_call_guest(c, QSORT);
        g_inside = false;
        if (W(sp + 4) == GUEST_RET) SW(sp + 4, lr);
        c->lr = lr;
        st_vcmp++;
        for (u32 i = 0; i < n; i++)
            if (W(base + 4 * i) != g_buf[i].p) {
                if (st_vbad++ < 5) fprintf(stderr, "natsort: verify DIFFERS at %u of %u\n", i, n);
                break;
            }
        c->pc = lr;
        return true;
    }
    for (u32 i = 0; i < n; i++) SW(base + 4 * i, g_buf[i].p);
    st_native++;
    st_elems += n;
    c->pc = (u32)c->lr;
    return true;
}
void natsort_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native draw-list sort: %llu calls, %llu native, %llu elements", (unsigned long long)st_calls,
            (unsigned long long)st_native, (unsigned long long)st_elems);
    if (g_mode == 2) fprintf(stderr, ", %llu verified (%llu differ)", (unsigned long long)st_vcmp, (unsigned long long)st_vbad);
    fprintf(stderr, "\n");
}
