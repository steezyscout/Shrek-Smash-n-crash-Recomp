/* Native visibility pass (speed plan G1).

   The game's scene manager keeps its objects in a 2D grid of cells (at most 16 x 16). Once per camera update
   0x8014CE5C(scene r3, camera r4, view r5) walks the cells under the camera frustum's bounding box and, for every
   object in them (24-byte records: centre x y z, radius, draw distance squared, entity pointer), does

     - a frame stamp check ([entity + 24], an object can sit in several cells),
     - the distance to the camera, squared,
     - the frustum test 0x80144858 (the sphere against the camera's 6 planes: -1 outside, else the planes it crosses),
     - within its draw distance: the occluder test 0x8014C48C (hidden if the sphere is behind all 5 planes of one
       occluder volume); visible ones get their clip flags and distance and go to the list of their type
       (scene + 4620 + type * 28); type 12 objects also start / stop a fade when they cross their draw distance
       (0x8014BCF4 / 0x8014BD90, compared with the camera position of the previous update).

   This was 9% of the game thread at 240 Hz (the loop 2.3%, the frustum test 4.1%, the occluder test 1.5%, their
   call overhead), nearly all of it single-precision float work that the recompiled code does through the exact
   PowerPC float helpers.

   The hook sits at 0x8014D16C - after the guest's own set-up (frustum box -> cell range, clamps, conversions), at
   the head of the row loop - and does the row / cell / object loops natively, then continues at the loop's exit
   0x8014D438 (the guest's epilogue). The two tests are plain C on floats:

   EXACTNESS. Every value in the arithmetic is loaded as a single (lfs), and the guest's operations are single
   ones (fsubs, fmuls, fmadds, fadds): on values in the normal range these are the IEEE single operations, fmadds the
   fused one - the same results as float arithmetic with fmaf here (this file is built with -mfma and without
   contraction). The guards keep it in that range: positions, plane distances and the fade values must be 0 or
   2^-30 <= |x| < 2^41, plane normals 0 or 2^-50 <= |x| < 2^21. Then every product of two inputs is a multiple of
   2^-126 (their last bits: 2^-53 * 2^-73), so is every difference, sum and fused result, hence each is 0 or a
   normal number (no flush to zero in the guest's non-IEEE mode, no denormals here), and nothing comes near
   overflow. Values that are only compared (radius, draw distance) must not be NaN.
   Camera, planes and occluders are checked once per call (else the guest code runs as before); an object that
   fails, or any pointer outside RAM, hands the CURRENT ROW back to the guest (continue at the row loop 0x8014D174
   with its registers and stack slots: objects already done carry the frame stamp and are skipped). All checks of an
   object come before its first write. Not reproduced: the loop's dead stack slots, volatile registers, the FPSCR
   compare bits, and its cycles (not charged, as for the native atomics).

   SNC_NVIS=0: off. SNC_NVIS=verify: both versions run on the same state and the game's whole RAM is compared
   afterwards (hook 0x8014D438; except the stack below the function's frame): snapshot, native, keep the result,
   restore, guest, compare. SNC_NVIS_BAIL=n (tests): every nth object forces the hand-back. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_fma.h"

extern u8 g_snc_hook_goto;
void m_call_guest(CPUState* c, u32 func);

enum { NV_OFF, NV_ON, NV_VERIFY };
static int g_mode = -1;
static u32 g_bail_every;
static u64 st_calls, st_native, st_refused, st_bails, st_objs, st_visible, st_fades;
static u64 st_vcmp, st_vbad, st_vskip;
extern u64 g_snc_irqs;
static u64 g_irq0;

static u8* g_ram;
#define OKA(a, n) ((u32)((a) - 0x80000000u) <= SNC_RAM_SIZE - (u32)(n))
static inline u32 ld32(u32 a) { u32 v; memcpy(&v, g_ram + (a - 0x80000000u), 4); return __builtin_bswap32(v); }
static inline u32 ld16(u32 a) { u16 v; memcpy(&v, g_ram + (a - 0x80000000u), 2); return __builtin_bswap16(v); }
static inline void st32(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(g_ram + (a - 0x80000000u), &v, 4); }
static inline float fb(u32 bits) { float f; memcpy(&f, &bits, 4); return f; }
static inline u32 bf(float f) { u32 b; memcpy(&b, &f, 4); return b; }
/* a position / distance used in arithmetic: 0 or 2^-30 <= |x| < 2^41; a plane normal: 0 or 2^-50 <= |x| < 2^21 */
static inline bool ar(u32 bits) { u32 m = bits & 0x7FFFFFFFu; return m == 0 || m - 0x30800000u < 0x54000000u - 0x30800000u; }
static inline bool arn(u32 bits) { u32 m = bits & 0x7FFFFFFFu; return m == 0 || m - 0x26800000u < 0x4A000000u - 0x26800000u; }
static inline bool isnanb(u32 bits) { return (bits & 0x7FFFFFFFu) > 0x7F800000u; }

/* the camera's planes in the guest's test order, with the bit a crossed plane sets */
static const u16 F_OFF[6] = {168, 148, 188, 228, 208, 248};
static const u8 F_BIT[6] = {0x02, 0x01, 0x04, 0x10, 0x08, 0x20};
#define MAX_OCC 64u

static bool run(CPUState* c) {
    g_ram = c->ram;
    const u32 sp = c->gpr[1], S = c->gpr[25], objs = c->gpr[18], camp = c->gpr[20], prevp = c->gpr[24];
    const u32 N4 = c->gpr[29] << 2, ix1 = c->gpr[17], iz1 = c->gpr[15];
    const u32 sh = c->gpr[14] & 0x3Fu, mask = sh < 32 ? 1u << sh : 0u;
    if (!OKA(sp, 64) || !OKA(S, 4620 + 256 * 28) || !OKA(camp, 12) || !OKA(prevp, 12) || !OKA(objs, 24)) return false;
    const u32 cam = ld32(sp + 24), F = ld32(sp + 28), ix0 = ld32(sp + 32), flag = ld32(sp + 40);
    u32 cellp = ld32(sp + 36), izn = c->gpr[19];                 /* this row's first cell; row + 1 */
    if (!OKA(cam, 56)) return false;
    const u32 W = ld32(cam + 52);
    if (!OKA(W, 268)) return false;
    float fr[6][4];
    for (int k = 0; k < 6; k++)
        for (int j = 0; j < 4; j++) {
            u32 b = ld32(W + F_OFF[k] + 4u * (u32)j);
            if (j < 3 ? !arn(b) : !ar(b)) return false;
            fr[k][j] = fb(b);
        }
    u32 cb[3], pb[3];
    for (int j = 0; j < 3; j++) {
        cb[j] = ld32(camp + 4u * (u32)j); pb[j] = ld32(prevp + 4u * (u32)j);
        if (!ar(cb[j]) || !ar(pb[j])) return false;
    }
    const float cx = fb(cb[0]), cy = fb(cb[1]), cz = fb(cb[2]), px = fb(pb[0]), py = fb(pb[1]), pz = fb(pb[2]);
    const u32 nocc = ld32(S + 4572), occ = ld32(S + 4576);
    static float oc[MAX_OCC * 20];
    if (nocc > MAX_OCC || (nocc && !OKA(occ, nocc * 80u))) return false;
    for (u32 i = 0; i < nocc * 20u; i++) {
        u32 b = ld32(occ + 4u * i);
        if ((i & 3) < 3 ? !arn(b) : !ar(b)) return false;
        oc[i] = fb(b);
    }
    if (!ar(ld32(0x802E46F0u))) return false;
    const float c29 = fb(ld32(0x802E46F0u));                     /* the fade margin constant (lfs 18160(0x802E0000)) */
    const u32 list = ld32(S + 12);
    static u64 bail_n;

    for (;;) {                                                   /* rows */
        u32 ix = ix0, cell = cellp;
        if (ix0 <= ix1) for (;;) {                               /* cells of the row */
            if (!OKA(cell, 4)) goto bail;
            const u32 count = ld16(cell + 2);
            u32 q = list + ld16(cell) * 2u;
            if (count && !OKA(q, count * 2u)) goto bail;
            for (u32 j = 0; j < count; j++, q += 2) {
                const u32 O = objs + ld16(q) * 24u;
                if (!OKA(O, 24)) goto bail;
                const u32 E = ld32(O + 20);
                if (!OKA(E, 36)) goto bail;
                if (ld32(E + 24) == F) continue;                 /* seen in another cell */
                const u32 bx = ld32(O), by = ld32(O + 4), bz = ld32(O + 8), br = ld32(O + 12), bd = ld32(O + 16);
                if (!ar(bx) || !ar(by) || !ar(bz) || isnanb(br) || isnanb(bd)) goto bail;
                if (g_bail_every && ++bail_n % g_bail_every == 0) goto bail;
                st_objs++;
                const float ox = fb(bx), oy = fb(by), oz = fb(bz), rad = fb(br), far2 = fb(bd);
                /* distance to the camera, squared: dz * dz + (dx * dx + dy * dy), the two outer steps fused */
                const float dx = cx - ox, dy = cy - oy, dz = cz - oz;
                const float d2 = snc_fma32(dz, dz, snc_fma32(dx, dx, dy * dy));
                /* 0x80144858: the sphere against the 6 planes */
                int clip = 0;
                {
                    const float nr = -rad;
                    for (int k = 0; k < 6; k++) {
                        float t = oy * fr[k][1];
                        t = snc_fma32(ox, fr[k][0], t);
                        t = snc_fma32(oz, fr[k][2], t);
                        t = t - fr[k][3];
                        if (t > rad) { clip = -1; break; }
                        if (t > nr) clip |= F_BIT[k];
                    }
                }
                if (clip < 0) { st32(E + 24, F); continue; }
                const u32 type = g_ram[E - 0x80000000u];
                const bool near = d2 < far2;
                if (!near && (type != 12 || !flag)) { st32(E + 24, F); continue; }
                /* type 12 with a known previous camera position: where it was relative to its draw distance */
                bool fade = false;
                if (type == 12 && flag) {
                    const u32 bfd = ld32(E + 32);
                    if (!ar(bfd)) goto bail;
                    const float qx = px - ox, qy = py - oy, qz = pz - oz;
                    float lim = fb(bfd) - c29;
                    const float p2 = snc_fma32(qz, qz, snc_fma32(qx, qx, qy * qy));
                    lim = lim * lim;
                    fade = d2 > lim && (near ? p2 > far2 : p2 < far2);
                }
                /* 0x8014C48C: hidden behind an occluder volume (all 5 planes at least a radius behind) */
                bool hidden = false;
                if (near || (ld32(E + 8) & mask) || fade) {      /* (far: decided again below, after the fade call) */
                    const float nr = -rad;
                    for (u32 i = 0; i < nocc && !hidden; i++) {
                        const float* p = oc + 20 * i;
                        hidden = true;
                        for (int k = 0; k < 5; k++, p += 4) {
                            float t = p[1] * oy;
                            t = snc_fma32(p[0], ox, t);
                            t = snc_fma32(p[2], oz, t);
                            t = t + p[3];
                            if (t > nr) { hidden = false; break; }
                        }
                    }
                }
                const u32 lp = S + 4620 + type * 28u;
                if (near) {
                    if (hidden) { st32(E + 24, F); continue; }
                    const u32 w = ld32(lp);
                    if (!OKA(w, 4)) goto bail;
                    st32(E + 24, F);
                    g_ram[E + 2 - 0x80000000u] = (u8)clip;
                    st32(E + 28, bf(d2));
                    st32(w, E);
                    st32(lp, w + 4);
                    st_visible++;
                    if (type != 12) continue;
                    if (flag) {
                        if (fade) {                              /* came into its draw distance: fade in */
                            c->gpr[3] = S; c->gpr[4] = E; c->gpr[5] = c->gpr[14];
                            m_call_guest(c, 0x8014BCF4u);
                            st_fades++;
                        }
                        if (ld32(E + 8) & mask) continue;
                    }
                    st32(E + 16, ld32(E + 16) | 0xFE000000u);
                } else {                                         /* past its draw distance: type 12 with flag only */
                    const u32 w = ld32(lp);
                    if (!OKA(w, 4)) goto bail;                   /* before the fade call: nothing was written yet */
                    st32(E + 24, F);
                    if (fade) {                                  /* left its draw distance: fade out */
                        c->gpr[3] = S; c->gpr[4] = E; c->gpr[5] = c->gpr[14];
                        m_call_guest(c, 0x8014BD90u);
                        st_fades++;
                    }
                    if (!(ld32(E + 8) & mask)) continue;
                    if (hidden) continue;
                    const u32 w2 = ld32(lp);                     /* (the call does not touch the lists) */
                    g_ram[E + 1 - 0x80000000u] |= 0x40;
                    g_ram[E + 2 - 0x80000000u] = (u8)clip;
                    st32(E + 28, bf(d2));
                    st32(w2, E);
                    st32(lp, w2 + 4);
                    st_visible++;
                }
            }
            ix++; cell += 4;
            if (ix > ix1) break;
        }
        const u32 row = izn;                                     /* the row just done, + 1 */
        izn++; cellp += N4;
        if (row > iz1) break;
    }
    c->pc = 0x8014D438u;
    g_snc_hook_goto = 1;
    return true;

bail:                                                            /* the guest finishes this row and the rest */
    st_bails++;
    st32(sp + 36, cellp);
    st32(sp + 56, N4);
    c->gpr[19] = izn;
    c->gpr[29] = N4;
    c->pc = 0x8014D174u;
    g_snc_hook_goto = 1;
    return true;
}

/* ---- verify ---- */
static u8* g_snap_a;
static u8* g_snap_n;
static int g_vpass;                                              /* 1: native result pending, 2: the guest's run */
static struct { u32 gpr[32], cr, lr, ctr, xer, fpscr, pc; f64 fpr[32], ps1[32]; } g_cpu_a;
static void cpu_save(const CPUState* c) {
    memcpy(g_cpu_a.gpr, c->gpr, sizeof g_cpu_a.gpr); memcpy(g_cpu_a.fpr, c->fpr, sizeof g_cpu_a.fpr);
    memcpy(g_cpu_a.ps1, c->ps1, sizeof g_cpu_a.ps1);
    g_cpu_a.cr = c->cr; g_cpu_a.lr = c->lr; g_cpu_a.ctr = c->ctr; g_cpu_a.xer = c->xer; g_cpu_a.fpscr = c->fpscr;
}
static void cpu_restore(CPUState* c) {
    memcpy(c->gpr, g_cpu_a.gpr, sizeof g_cpu_a.gpr); memcpy(c->fpr, g_cpu_a.fpr, sizeof g_cpu_a.fpr);
    memcpy(c->ps1, g_cpu_a.ps1, sizeof g_cpu_a.ps1);
    c->cr = g_cpu_a.cr; c->lr = g_cpu_a.lr; c->ctr = g_cpu_a.ctr; c->xer = g_cpu_a.xer; c->fpscr = g_cpu_a.fpscr;
}

/* hook 0x8014D16C */
bool nvis_loop(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NVIS");
        g_mode = !e ? NV_ON : !strcmp(e, "verify") ? NV_VERIFY : atoi(e) ? NV_ON : NV_OFF;
        const char* b = getenv("SNC_NVIS_BAIL");
        g_bail_every = b ? (u32)atoi(b) : 0;
    }
    if (!g_mode) return false;
    { extern bool g_tool_wholemap_on; if (g_tool_wholemap_on) return false; }   /* the SnC tool's Whole map: the guest's tests (hooked) */
    st_calls++;
    if (g_mode == NV_VERIFY) {
        if (g_vpass == 2) return false;                          /* (not reached: pass 2 starts at the row loop) */
        if (!g_snap_a) { g_snap_a = (u8*)malloc(SNC_RAM_SIZE); g_snap_n = (u8*)malloc(SNC_RAM_SIZE); }
        memcpy(g_snap_a, c->ram, SNC_GAME_RAM);
        cpu_save(c);
        g_irq0 = g_snc_irqs;
        if (!run(c)) { st_refused++; return false; }
        st_native++;
        g_vpass = 1;
        return true;
    }
    if (!run(c)) { st_refused++; return false; }
    st_native++;
    return true;
}
/* hook 0x8014D438 (the loop's exit): verify mode's second half */
bool nvis_exit(CPUState* c) {
    if (g_mode != NV_VERIFY || !g_vpass) return false;
    if (g_vpass == 1) {                                          /* keep the native result, run the guest's loop */
        memcpy(g_snap_n, c->ram, SNC_GAME_RAM);
        memcpy(c->ram, g_snap_a, SNC_GAME_RAM);
        cpu_restore(c);
        g_ram = c->ram;
        c->gpr[29] <<= 2;                                        /* the two instructions at the hook */
        st32(c->gpr[1] + 56, c->gpr[29]);
        c->pc = 0x8014D174u;
        g_vpass = 2;
        g_snc_hook_goto = 1;
        return true;
    }
    g_vpass = 0;
    if (g_snc_irqs != g_irq0) { st_vskip++; return false; }      /* an interrupt ran in one of the two passes: its
                                                                    handler's writes differ, nothing to compare */
    st_vcmp++;
    /* the same RAM, except this function's frame and what lies below it (dead slots, callee frames) */
    const u32 sp = c->gpr[1] - 0x80000000u, lo = sp > 0x4000 ? sp - 0x4000 : 0, hi = sp + 192;
    u32 nd = 0, first = 0;
    for (u32 a = 0; a < SNC_GAME_RAM; a += 4) {
        if (a >= lo && a < hi) continue;
        if (memcmp(c->ram + a, g_snap_n + a, 4)) { if (!nd) first = a; nd++; }
    }
    if (nd && st_vbad++ < 10) {
        u32 g, n;
        memcpy(&g, c->ram + first, 4); memcpy(&n, g_snap_n + first, 4);
        fprintf(stderr, "NVISV call %llu: %u words differ, first at %08X: guest %08X native %08X (sp %08X)%c",
                (unsigned long long)st_calls, nd, first + 0x80000000u, __builtin_bswap32(g), __builtin_bswap32(n),
                c->gpr[1], 10);
    }
    return false;
}

void nvis_report(void) {
    if (!st_calls) return;
    printf("native visibility: %llu calls, %llu native (%llu refused by the guards), %llu rows handed back, %llu objects "
           "tested, %llu visible, %llu fade calls%c", (unsigned long long)st_calls, (unsigned long long)st_native,
           (unsigned long long)st_refused, (unsigned long long)st_bails, (unsigned long long)st_objs,
           (unsigned long long)st_visible, (unsigned long long)st_fades, 10);
    if (g_mode == NV_VERIFY)
        printf("native visibility verify: %llu calls compared with the guest's result (whole RAM), %llu differ; %llu not "
               "compared (an interrupt in the window)%c", (unsigned long long)st_vcmp, (unsigned long long)st_vbad,
               (unsigned long long)st_vskip, 10);
}
