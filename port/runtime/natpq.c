/* NATIVE RENDERER: RenderWare's PTank particle quads (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md).

   0x8013ED8C(count r3, flags r4, data r5) is one of RW's hand-written GameCube PTank vertex routines (called through
   a table by the PTank render callback 0x8013C880 after it set GQR6 / GQR7): per particle a camera-facing quad,
   4 vertices written to the write-gather pipe. ~1.8% of the game thread at 240 Hz (the racers' effects).
   This hook does the same in C and appends the same bytes:
   - flags (PowerPC bit numbers): colour 13-15 (15 one per particle d+36 / +40 stride, 14 four per particle d+44 /
     +48, 13 four constants d+128..), UV 8-11 (11 two pairs per particle d+60 / +64, 10 four pairs d+68 / +72, 9 two
     constant pairs d+144, 8 four constant pairs d+144), 7 normals (d+20 / +24);
   - per particle (arrays: position d+4 / +8 stride, size d+28 / +32, rotation d+52 / +56; camera right / up 3 + 3
     floats at [d+76]; size scale at [[r13-31104]]; four pairs at [r13-31100]): the rotation folded by sign, two half
     axes A / B from the camera vectors, corners P - (A+B), P + (A-B), P + (A+B), P - (A-B);
   - per corner: position (GQR6, x y pair + z), normal (GQR7) if bit 7, colour word, UV pair (float); the UV path of
     bit 11 skips the normal load, so those normals are the position (as the guest's).
   Paired-single steps per lane in the guest's order (single precision; ps_madds = a double fma rounded to single,
   as the port's fast-float helpers); quantisation as the port's psq_st (snc_quant).
   SNC_NATPQ=0 off; =verify: native bytes kept (not sent), the guest runs (its bytes captured at the gather pipe,
   gx.c), compared. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_cpu.h"

void m_call_guest(CPUState* c, u32 func);
void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);
void gx_capture_begin(u8* buf, u32 max);
u32 gx_capture_end(void);
u32 gx_gather_pending(void);
#define FN 0x8013ED8Cu
#define R13 0x803F58A0u
#define GUEST_RET 0x80000104u

static int g_mode = -1;
static bool g_inside;
static u64 st_calls, st_native, st_parts, st_vcmp, st_vbad;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 W(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline float F(u32 a) { u32 v = W(a); float f; memcpy(&f, &v, 4); return f; }
static inline float sfm(float a, float c, float b) { return (float)snc_fma64((double)a, (double)c, (double)b); }

/* the FPRs as the guest routine leaves them: it saves / restores f14..f31 with stfd / lfd, which move ps0 only, so
   their ps1 keep what the last particle computed (game code may read them later: without this the physics
   check differed at tick 4543); f1, f4..f13 are scratch (both halves). mode per register: 1 = ps1, 3 = both. */
static float g_fr[32][2];
static u8 g_fset[32];
static inline void setr(int r, float a, float b, u8 m) { g_fr[r][0] = a; g_fr[r][1] = b; g_fset[r] = m; }
static u8* g_out;
static u32 g_on, g_ocap;
static inline void out_bytes(const void* p, u32 n) {
    if (g_on + n > g_ocap) { g_ocap = (g_on + n) * 2 + 4096; g_out = (u8*)realloc(g_out, g_ocap); }
    memcpy(g_out + g_on, p, n);
    g_on += n;
}
static inline void out_word(u32 v) { u32 be = __builtin_bswap32(v); out_bytes(&be, 4); }
static inline void out_float(float f) { out_word(snc_f32_store_bits((f64)f)); }
/* psq_st with a GQR: two values (w = 0) or one */
static inline void out_q(u32 gqr, float a, float b, bool w) {
    u32 type = gqr & 7u;
    if (type == 0) { out_float(a); if (!w) out_float(b); return; }
    u32 size = (type & 1) ? 2 : 1;
    u8 q[4];
    f64 mul = snc_pow2(snc_gqr_scale(gqr >> 8));
    snc_quant(q, type, (f64)a, mul);
    if (!w) snc_quant(q + size, type, (f64)b, mul);
    out_bytes(q, w ? size : 2 * size);
}

/* the whole routine into g_out; false if it cannot run natively */
static bool run(CPUState* c, u32 n, u32 fl, u32 d) {
    g_on = 0;
    memset(g_fset, 0, sizeof g_fset);
    u32 g6 = c->gqr[6], g7 = c->gqr[7];
    if (((g6 & 7u) - 1u) < 3u || ((g7 & 7u) - 1u) < 3u) return false;   /* (types 1-3: undefined) */
    if (c->gqr[0] != 0) return false;                         /* (the arrays are read and the UVs written with GQR0: floats) */
    const bool col = (fl & 0x00070000u) != 0, uv = (fl & 0x00F00000u) != 0, nrm = (fl & 0x01000000u) != 0;
    const bool b15 = fl & 0x00010000u, b14 = fl & 0x00020000u, b13 = fl & 0x00040000u;
    const bool b11 = fl & 0x00100000u, b10 = fl & 0x00200000u, b9 = fl & 0x00400000u, b8 = fl & 0x00800000u;
    u32 sc = W(R13 - 31104u), kp = W(R13 - 31100u), cam = W(d + 76);
    if (!okp(sc, 4) || !okp(kp, 32) || !okp(cam, 24)) return false;
    u32 pos = W(d + 4), pst = W(d + 8), siz = W(d + 28), sst = W(d + 32), rot = W(d + 52), rst = W(d + 56);
    u32 nrp = 0, nst = 0, cp = 0, cst = 0, up = 0, ust = 0;
    u32 kc[4] = {0, 0, 0, 0};
    float U[4][2] = {{0}};                                        /* corner 0..3 UVs (f20, f23, f22, f21) */
    if (col) {
        if (b15) { cp = W(d + 36); cst = W(d + 40); }
        else if (b14) { cp = W(d + 44); cst = W(d + 48); }
        else if (b13) for (int k = 0; k < 4; k++) kc[k] = W(d + 128 + 4 * k);
    }
    if (uv) {
        if (b11) { up = W(d + 60); ust = W(d + 64); }
        else if (b10) { up = W(d + 68); ust = W(d + 72); }
        else if (b9) {
            float a0 = F(d + 144), a1 = F(d + 148), c0 = F(d + 152), c1 = F(d + 156);
            U[1][0] = a0; U[1][1] = a1; U[3][0] = c0; U[3][1] = c1;   /* f23, f21 */
            U[2][0] = a0; U[2][1] = c1; U[0][0] = c0; U[0][1] = a1;   /* f22 = merge01(f23, f21), f20 = merge01(f21, f23) */
        } else if (b8) {
            U[1][0] = F(d + 144); U[1][1] = F(d + 148); U[2][0] = F(d + 152); U[2][1] = F(d + 156);
            U[3][0] = F(d + 160); U[3][1] = F(d + 164); U[0][0] = F(d + 168); U[0][1] = F(d + 172);
        }
    }
    if (nrm) { nrp = W(d + 20); nst = W(d + 24); }
    const float s = F(sc);
    const float k10[2] = {F(kp), F(kp + 4)}, k11[2] = {F(kp + 8), F(kp + 12)}, k12[2] = {F(kp + 16), F(kp + 20)};
    const float k13 = F(kp + 24);
    setr(10, k10[0], k10[1], 3); setr(11, k11[0], k11[1], 3); setr(12, k12[0], k12[1], 3); setr(13, k13, F(kp + 28), 3);
    if (uv && !b11 && !b10 && (b9 || b8)) {
        setr(23, U[1][0], U[1][1], 1); setr(22, U[2][0], U[2][1], 1); setr(21, U[3][0], U[3][1], 1); setr(20, U[0][0], U[0][1], 1);
    }
    const float m0 = F(cam), m1 = F(cam + 4), m2 = F(cam + 8), m3 = F(cam + 12), m4 = F(cam + 16), m5 = F(cam + 20);
    for (u32 i = 0; i < n; i++) {
        if (!okp(pos, 12) || !okp(siz, 8) || !okp(rot, 4)) return false;
        float r = F(rot);
        float f17[2], f16[2];
        for (int l = 0; l < 2; l++) {
            f17[l] = sfm(k12[l], r, k11[l]);
            f16[l] = f17[l] >= 0.0f ? -k10[l] : k10[l];
            f17[l] = f17[l] + f16[l];
        }
        float sz0 = F(siz) * s, sz1 = F(siz + 4) * s;
        for (int l = 0; l < 2; l++) {
            float nab = -fabsf(f17[l]);
            float t = f17[l] * k13;
            f16[l] = sfm(k12[l], k10[1], nab);
            f17[l] = f16[l] * t;
        }
        float px = F(pos), py = F(pos + 4), pz = F(pos + 8);
        /* the half axes (only the stored lanes) */
        float a0 = sfm(-m3, f17[0], m0 * f17[1]), a1 = sfm(-m4, f17[0], m1 * f17[1]), a2 = sfm(-m5, f17[0], m2 * f17[1]);
        float b0 = sfm(m3, f17[1], m0 * f17[0]), b1 = sfm(m4, f17[1], m1 * f17[0]), b2 = sfm(m5, f17[1], m2 * f17[0]);
        a0 = a0 * sz0; a1 = a1 * sz0; a2 = a2 * sz0;
        b0 = b0 * sz1; b1 = b1 * sz1; b2 = b2 * sz1;
        float s0 = a0 + b0, s1 = a1 + b1, s2 = a2 + b2, d0 = a0 - b0, d1 = a1 - b1, d2 = a2 - b2;
        float C[4][3] = {{px - s0, py - s1, pz - s2}, {px + d0, py + d1, pz + d2},
                         {px + s0, py + s1, pz + s2}, {px - d0, py - d1, pz - d2}};
        u32 cw[4] = {kc[0], kc[1], kc[2], kc[3]};
        if (col && b15) { if (!okp(cp, 4)) return false; cw[0] = cw[1] = cw[2] = cw[3] = W(cp); }
        else if (col && b14) { if (!okp(cp, 16)) return false; for (int k = 0; k < 4; k++) cw[k] = W(cp + 4 * k); }
        float N[3] = {px, py, pz};
        bool skipn = false;
        if (uv && b11) {
            if (!okp(up, 16)) return false;
            float e0 = F(up), e1 = F(up + 4), g0 = F(up + 8), g1 = F(up + 12);
            U[1][0] = e0; U[1][1] = e1; U[3][0] = g0; U[3][1] = g1;
            U[2][0] = e0; U[2][1] = g1; U[0][0] = g0; U[0][1] = e1;
            skipn = true;
        } else if (uv && b10) {
            if (!okp(up, 32)) return false;
            U[1][0] = F(up); U[1][1] = F(up + 4); U[2][0] = F(up + 8); U[2][1] = F(up + 12);
            U[3][0] = F(up + 16); U[3][1] = F(up + 20); U[0][0] = F(up + 24); U[0][1] = F(up + 28);
        }
        if (nrm && !skipn) { if (!okp(nrp, 12)) return false; N[0] = F(nrp); N[1] = F(nrp + 4); N[2] = F(nrp + 8); }
        for (int k = 0; k < 4; k++) {
            out_q(g6, C[k][0], C[k][1], false);
            out_q(g6, C[k][2], 0, true);
            if (nrm) { out_q(g7, N[0], N[1], false); out_q(g7, N[2], 0, true); }
            if (col) out_word(cw[k]);
            if (uv) { out_float(U[k][0]); out_float(U[k][1]); }
        }
        siz += sst; rot += rst; pos += pst;
        if (nrm) nrp += nst;
        if (col) cp += cst;
        if (uv) up += ust;
        {   /* the registers after this particle (the last one's stay) */
            float a21 = sfm(-1.0f, f17[0], f17[1]) * sz0, b21 = sfm(1.0f, f17[1], f17[0]) * sz1;
            float f14b = a21 + b21, f16b = a21 - b21;
            setr(1, s, 1.0f, 3); setr(4, -m5, -1.0f, 3); setr(5, -m3, -m4, 3); setr(6, m5, 1.0f, 3);
            setr(7, m3, m4, 3); setr(8, m2, 1.0f, 3); setr(9, m0, m1, 3);
            setr(14, s2, f14b, 1); setr(15, s0, s1, 1); setr(16, d2, f16b, 1); setr(17, d0, d1, 1);
            setr(31, px - s0, py - s1, 1); setr(30, pz - s2, 1.0f - f14b, 1);
            setr(29, px + d0, py + d1, 1); setr(28, pz + d2, 1.0f + f16b, 1);
            setr(27, px + s0, py + s1, 1); setr(26, pz + s2, 1.0f + f14b, 1);
            setr(25, px - d0, py - d1, 1); setr(24, pz - d2, 1.0f - f16b, 1);
            if (nrm && !skipn) { setr(19, N[0], N[1], 1); setr(18, N[2], 1.0f, 1); }
            else { setr(19, px, py, 1); setr(18, pz, 1.0f, 1); }
            if (uv && (b11 || b10)) {
                setr(23, U[1][0], U[1][1], 1); setr(22, U[2][0], U[2][1], 1); setr(21, U[3][0], U[3][1], 1);
                setr(20, U[0][0], U[0][1], 1);
            }
        }
        st_parts++;
    }
    return true;
}

static void apply_regs(CPUState* c) {
    for (int r = 0; r < 32; r++) {
        if (g_fset[r] & 2) c->fpr[r] = (f64)g_fr[r][0];
        if (g_fset[r] & 1) c->ps1[r] = (f64)g_fr[r][1];
    }
}
static int regs_differ(const CPUState* c) {
    for (int r = 0; r < 32; r++) {
        if ((g_fset[r] & 2) && (float)c->fpr[r] != g_fr[r][0] && !(c->fpr[r] != c->fpr[r] && g_fr[r][0] != g_fr[r][0])) return r;
        if ((g_fset[r] & 1) && (float)c->ps1[r] != g_fr[r][1] && !(c->ps1[r] != c->ps1[r] && g_fr[r][1] != g_fr[r][1])) return 100 + r;
    }
    return -1;
}

/* hook 0x8013ED8C */
bool natpq_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NATPQ");
        g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0;
    }
    if (!g_mode || g_inside) return false;
    s32 n = (s32)c->gpr[3];
    u32 fl = (u32)c->gpr[4], d = (u32)c->gpr[5];
    if (n > 0x10000 || !okp(d, 176) || W(R13 - 19984u) != 0xCC008000u) return false;
    if (n <= 0) return false;                                     /* (the guest: only its prologue registers change) */
    st_calls++;
    if (!run(c, (u32)n, fl, d)) return false;
    if (g_mode == 2) {
        static u8* cap; static u32 capmax;
        if (capmax < g_on + 64) { capmax = g_on * 2 + 4096; cap = (u8*)realloc(cap, capmax); }
        u32 pend0 = gx_gather_pending();
        u32 lr = (u32)c->lr, sp = (u32)c->gpr[1];
        gx_capture_begin(cap, capmax);
        g_inside = true;
        u64 cyc0 = g_m.cycles;
        m_call_guest(c, FN);
        {   /* the guest routine's cycles: base + per particle, per flags value (tests: SNC_NATPQ=verify) */
            static u32 seen[16][3]; static int ns; u64 used = g_m.cycles - cyc0; int q = 0;
            {   static int nlog; if (nlog++ < 24) fprintf(stderr, "natpq: sample flags %08X n %d cycles %llu\n", fl, n, (unsigned long long)used); }
            while (q < ns && seen[q][0] != fl) q++;
            if (q == ns && ns < 16) {
                seen[ns][0] = fl; seen[ns][1] = (u32)used; seen[ns][2] = (u32)n; ns++;
                fprintf(stderr, "natpq: flags %08X: %d particles %llu cycles\n", fl, n, (unsigned long long)used);
            } else if (q < ns && seen[q][2] != (u32)n && seen[q][1]) {
                fprintf(stderr, "natpq: flags %08X: %d particles %llu cycles (and %u: %u)\n", fl, n, (unsigned long long)used,
                        seen[q][2], seen[q][1]);
                seen[q][1] = 0;
            }
        }
        g_inside = false;
        u32 got = gx_capture_end();
        if (W(sp + 4) == GUEST_RET) { u32 be = __builtin_bswap32(lr); memcpy(P(sp + 4), &be, 4); }
        c->lr = lr;
        st_vcmp++;
        int rd = regs_differ(c);
        if (rd >= 0 && st_vbad++ < 8) fprintf(stderr, "natpq: verify: register %s%d differs\n", rd >= 100 ? "ps1 f" : "f", rd % 100);
        if (got < pend0 || got - pend0 != g_on || memcmp(cap + pend0, g_out, g_on)) {
            if (st_vbad++ < 8) {
                u32 k = 0, gn = got >= pend0 ? got - pend0 : 0;
                while (k < g_on && k < gn && cap[pend0 + k] == g_out[k]) k++;
                fprintf(stderr, "natpq: verify DIFFERS (flags %08X, %d particles): %u native / %u guest bytes, first at %u\n",
                        fl, n, g_on, gn, k);
            }
        }
        c->pc = lr;
        return true;
    }
    u32 k = 0;
    for (; k + 4 <= g_on; k += 4) { u32 v; memcpy(&v, g_out + k, 4); snc_gx_gather32(c, __builtin_bswap32(v)); }
    for (; k < g_on; k++) snc_gx_gather8(c, g_out[k]);
    apply_regs(c);
    /* the guest routine's cycles (measured in verify mode: ~2750 a call + ~96 a particle; interrupts inside it
       come after it here), so the game's timing - other threads, interrupts - stays close to the guest's */
    c->downcount -= 2750 + 96 * (s64)n;
    st_native++;
    c->pc = (u32)c->lr;
    return true;
}
void natpq_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native particle quads: %llu calls, %llu native, %llu particles", (unsigned long long)st_calls,
            (unsigned long long)st_native, (unsigned long long)st_parts);
    if (g_mode == 2) fprintf(stderr, ", %llu verified (%llu differ)", (unsigned long long)st_vcmp, (unsigned long long)st_vbad);
    fprintf(stderr, "\n");
}
