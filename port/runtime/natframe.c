/* NATIVE RENDERER: RenderWare's frame-hierarchy LTM sync natively (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md).

   RwFrameGetLTM 0x800E6E5C: if the frame's root is dirty (root +3 bit 0x1) it calls 0x800EC98C(root):
     if root +3 & 0x4: LTM (+80) = modelling (+16) (16 words, the flags word too)
     0x800EC774(first child +152, root flags): per sibling (+156): fl = parent flags | +3; if fl & 0x4:
       RwMatrixMultiply 0x800E2024(LTM +80, modelling +16, parent (+4) LTM +80), then +3 &= ~0x4;
       the children with fl (the guest unrolls seven levels, then recurses)
     root +3 &= ~0x5 (the value read at the start)
   No object callbacks here (those are in the camera-begin sync 0x800EC5BC, which stays guest code: its time is in
   RpWorld's callbacks, the walk itself is ~0.1%).
   Hook 0x800EC98C: the same walk in C, the multiply instruction by instruction on the guest's own FPRs (so f0..f13
   end as the guest leaves them; f30 / f31 are restored as its psq_l / lfd pair does), guest cycles charged.
   SNC_NATFRAME=0 off; =verify: native, the touched bytes saved / restored, the guest runs, compared. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_cpu.h"

void m_call_guest(CPUState* c, u32 func);
#define FN 0x800EC98Cu
#define GUEST_RET 0x80000104u
#define MAXF 4096

static int g_mode = -1;
static bool g_inside;
static u64 st_calls, st_native, st_frames, st_muls, st_vcmp, st_vbad, st_decl;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 W(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline void SW(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline float F(u32 a) { u32 v = W(a); float f; memcpy(&f, &v, 4); return f; }
static inline void SF(u32 a, float f) { u32 v; memcpy(&v, &f, 4); SW(a, v); }

/* psq_l / psq_st with GQR0 = 0 (floats): w = one value (ps1 = 1.0) */
static inline void psl(CPUState* s, int r, u32 ea, bool w) { s->fpr[r] = (f64)F(ea); s->ps1[r] = w ? 1.0 : (f64)F(ea + 4); }
static inline void pst(const CPUState* s, int r, u32 ea, bool w) { SF(ea, (float)s->fpr[r]); if (!w) SF(ea + 4, (float)s->ps1[r]); }

/* RwMatrixMultiply 0x800E2024(d, a, b): d = a * b, the guest's instruction order (d is neither a nor b here) */
static void rw_mul(CPUState* s, u32 d, u32 a, u32 b) {
    psl(s, 8, b, 0); psl(s, 0, a, 0); psl(s, 2, a + 16, 0);
    snc_ps_muls_t(s, 12, 8, 0, 0, 0);
    psl(s, 9, b + 16, 0);
    snc_ps_muls_t(s, 13, 8, 2, 0, 0);
    psl(s, 4, a + 32, 0); psl(s, 6, a + 48, 0);
    snc_ps_muls_t(s, 30, 8, 4, 0, 0);
    psl(s, 11, b + 48, 0);
    snc_ps_madds_t(s, 12, 9, 0, 12, 1, 0);
    psl(s, 10, b + 32, 0);
    snc_ps_madds_t(s, 13, 9, 2, 13, 1, 0);
    snc_ps_madds_t(s, 31, 8, 6, 11, 0, 0);
    psl(s, 1, a + 8, 1);
    snc_ps_madds_t(s, 30, 9, 4, 30, 1, 0);
    psl(s, 3, a + 24, 1);
    snc_ps_madds_t(s, 12, 10, 1, 12, 0, 0);
    psl(s, 5, a + 40, 1);
    snc_ps_madds_t(s, 31, 9, 6, 31, 1, 0);
    psl(s, 7, a + 56, 1);
    snc_ps_madds_t(s, 13, 10, 3, 13, 0, 0);
    psl(s, 8, b + 8, 1);
    pst(s, 12, d + 0, 0);
    snc_ps_madds_t(s, 30, 10, 5, 30, 0, 0);
    snc_ps_madds_t(s, 31, 10, 7, 31, 0, 0);
    psl(s, 11, b + 56, 1);
    pst(s, 13, d + 16, 0);
    snc_ps_muls_t(s, 12, 8, 0, 0, 0);
    psl(s, 9, b + 24, 1);
    pst(s, 30, d + 32, 0);
    snc_ps_muls_t(s, 13, 8, 2, 0, 0);
    psl(s, 10, b + 40, 1);
    snc_ps_madds_t(s, 12, 9, 0, 12, 1, 0);
    u32 fl = W(a + 12) & W(b + 12);
    snc_ps_madds_t(s, 11, 8, 6, 11, 0, 0);
    snc_ps_muls_t(s, 30, 8, 4, 0, 0);
    pst(s, 31, d + 48, 0);
    snc_ps_madds_t(s, 13, 9, 2, 13, 1, 0);
    snc_ps_madds_t(s, 11, 9, 6, 11, 1, 0);
    SW(d + 12, fl);
    snc_ps_madds_t(s, 12, 10, 1, 12, 0, 0);
    snc_ps_madds_t(s, 8, 9, 4, 30, 1, 0);
    snc_ps_madds_t(s, 13, 10, 3, 13, 0, 0);
    pst(s, 12, d + 8, 1);
    snc_ps_madds_t(s, 11, 10, 7, 11, 0, 0);
    snc_ps_madds_t(s, 8, 10, 5, 8, 0, 0);
    pst(s, 13, d + 24, 1);
    pst(s, 8, d + 40, 1);
    pst(s, 11, d + 56, 1);
}

/* the frames of the walk, checked before anything is written (pointers in RAM, a sane depth / count) */
static u32 g_fr[MAXF];
static u32 g_nf;
static bool collect(u32 f, int depth) {
    for (; f; f = W(f + 156)) {
        if (depth > 256 || g_nf >= MAXF || !okp(f, 160) || (f & 3u)) return false;
        g_fr[g_nf++] = f;
        u32 par = W(f + 4);
        if (!okp(par, 144) || (par & 3u)) return false;
        u32 ch = W(f + 152);
        if (ch && !collect(ch, depth + 1)) return false;
    }
    return true;
}

static u32 st_cmul, st_cfr;
static void walk(CPUState* c, u32 f, u32 pfl) {
    for (; f; f = W(f + 156)) {
        u32 fl = pfl | *P(f + 3);
        st_cfr++;
        if (fl & 4u) {
            rw_mul(c, f + 80, f + 16, W(f + 4) + 80);
            *P(f + 3) &= (u8)~4u;
            st_cmul++;
        }
        u32 ch = W(f + 152);
        if (ch) walk(c, ch, fl);
    }
}

static void native(CPUState* c, u32 root) {
    f64 s30 = c->fpr[30], s31 = c->fpr[31];
    f64 p30 = (f64)(float)c->ps1[30], p31 = (f64)(float)c->ps1[31];   /* (psq_st / psq_l of the pair: singles) */
    u8 pr = *P(root + 3);
    if (pr & 4u) { memcpy(P(root + 80), P(root + 16), 64); void packsizes_root(u32); packsizes_root(root); }   /* (packs' sizes: packsizes.c) */
    st_cmul = st_cfr = 0;
    u32 ch = W(root + 152);
    bool mul = false;
    if (ch) { walk(c, ch, pr); mul = st_cmul != 0; }
    *P(root + 3) = (u8)(pr & ~5u);
    if (mul) { c->fpr[30] = s30; c->fpr[31] = s31; c->ps1[30] = p30; c->ps1[31] = p31; }
}

/* verify: the bytes the walk may write (each frame's +3 and LTM, the root's too) and the FPRs */
static u8 g_save[MAXF + 1][68];
static void save_bytes(u32 root) {
    for (u32 i = 0; i <= g_nf; i++) {
        u32 f = i < g_nf ? g_fr[i] : root;
        g_save[i][0] = *P(f + 3);
        memcpy(&g_save[i][4], P(f + 80), 64);
    }
}
static void swap_bytes(u32 root) {     /* RAM <-> g_save */
    for (u32 i = 0; i <= g_nf; i++) {
        u32 f = i < g_nf ? g_fr[i] : root;
        u8 t[68];
        t[0] = *P(f + 3); memcpy(&t[4], P(f + 80), 64);
        *P(f + 3) = g_save[i][0]; memcpy(P(f + 80), &g_save[i][4], 64);
        memcpy(g_save[i], t, 68);
    }
}

/* hook 0x800EC98C(root r3) */
bool natframe_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NATFRAME");
        g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0;
    }
    if (!g_mode || g_inside) return false;
    u32 root = (u32)c->gpr[3];
    st_calls++;
    if (c->gqr[0] != 0 || !okp(root, 160) || (root & 3u)) { st_decl++; return false; }
    g_nf = 0;
    u32 ch = W(root + 152);
    if (ch && !collect(ch, 0)) { st_decl++; return false; }
    u32 lr = (u32)c->lr, sp = (u32)c->gpr[1];
    if (g_mode == 2) {
        static CPUState pre, nat;
        memcpy(pre.fpr, c->fpr, sizeof pre.fpr); memcpy(pre.ps1, c->ps1, sizeof pre.ps1);
        u8 pre_r = *P(root + 3);
        save_bytes(root);                       /* g_save = before */
        native(c, root);
        memcpy(nat.fpr, c->fpr, sizeof nat.fpr); memcpy(nat.ps1, c->ps1, sizeof nat.ps1);
        u32 muls = st_cmul, frs = st_cfr;
        swap_bytes(root);                       /* RAM = before, g_save = native */
        memcpy(c->fpr, pre.fpr, sizeof pre.fpr); memcpy(c->ps1, pre.ps1, sizeof pre.ps1);
        g_inside = true;
        u64 cyc0 = g_m.cycles;
        m_call_guest(c, FN);
        u64 used = g_m.cycles - cyc0;
        g_inside = false;
        if (W(sp + 4) == GUEST_RET) SW(sp + 4, lr);
        c->lr = lr;
        {   static int nlog, nlog2;
            static int nlog3;
            if (frs ? nlog2++ < 40 : (pre_r & 4u) ? nlog++ < 6 : nlog3++ < 6)
                fprintf(stderr, "natframe: sample %u frames %u multiplies copy %u: %llu cycles\n", frs, muls, pre_r & 4u,
                        (unsigned long long)used);
        }
        st_frames += frs; st_muls += muls;
        st_vcmp++;
        int bad = -1;
        for (u32 i = 0; i <= g_nf && bad < 0; i++) {
            u32 f = i < g_nf ? g_fr[i] : root;
            if (*P(f + 3) != g_save[i][0] || memcmp(P(f + 80), &g_save[i][4], 64)) bad = (int)i;
        }
        int rb = -1;
        for (int r = 0; r < 32 && rb < 0; r++)
            if (memcmp(&c->fpr[r], &nat.fpr[r], 8) || memcmp(&c->ps1[r], &nat.ps1[r], 8)) rb = r;
        if ((bad >= 0 || rb >= 0) && st_vbad++ < 8)
            fprintf(stderr, "natframe: verify DIFFERS: frame %d of %u, register f%d\n", bad, g_nf, rb);
        c->pc = lr;
        return true;
    }
    /* roots with child frames: the guest (none in boot, menus or a race - 536k calls - so the walk above is only
       run, and checked, in verify mode until a run shows it exact) */
    if (ch) { st_decl++; return false; }
    u8 pr = *P(root + 3);
    native(c, root);
    SW(sp + 4, lr);                             /* (the guest's LR save) */
    /* the guest's cycles (verify-mode samples at fixed ticks: 481 with the copy; ~190 without, by instruction count) */
    c->downcount -= (pr & 4u) ? 481 : 190;
    st_native++;
    st_frames += st_cfr;
    st_muls += st_cmul;
    c->pc = lr;
    return true;
}
void natframe_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native frame sync: %llu calls, %llu native, %llu declined, %llu frames, %llu multiplies",
            (unsigned long long)st_calls, (unsigned long long)st_native, (unsigned long long)st_decl,
            (unsigned long long)st_frames, (unsigned long long)st_muls);
    if (g_mode == 2) fprintf(stderr, ", %llu verified (%llu differ)", (unsigned long long)st_vcmp, (unsigned long long)st_vbad);
    fprintf(stderr, "\n");
}
