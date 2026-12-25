/* NATIVE RENDERER stage 4: the game's particle update loop in C (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md).

   0x80076750 updates a particle emitter every drawn frame (so 4x as often at 240 Hz as at 60 Hz): it spawns new
   particles (guest code: its helpers may use the game's random numbers), then the loop 0x80077444 .. 0x80077BE4
   moves every live particle into the emitter's new array - the hot part (~3.5% of the game thread at 240 Hz).
   This hook at 0x80077444 runs that loop natively and continues the guest function at 0x80077BE4 with what it
   leaves there (f27 = the largest squared distance from the emitter centre, f22 = the largest squared size, r17
   = the live count); everything else the loop touched is the guest's stack scratch, dead after it.

   Per particle (56 bytes: +0 position xyz + rotation, +16 velocity xyzw, +32 size x / y, +40 age, +44 frame time,
   +48 frame, +52 RGBA; the loop's r28 / r29 point 16 bytes in): age past the lifetime -> dropped (unless the
   template's +348 flag keeps particles); when the emitter simulates (cr4: its r31 flag): age += dt, life ratio,
   gravity (-9.81 x template+340 on velocity y), drag (template+320 x 60 x dt, at most 1) and position += velocity x
   dt, size keys (template+292 mode, +248.. rates by life ratio), colour keys (+288 mode: 3 ranges over +80 / +96 /
   +112 / +128 by +364 / +368, x tint) -> RGBA bytes (alpha <= 254), sprite frame advance (the emitter's animation
   +184: frame count / frame time); then the rotation wrapped into [-pi, pi], the particle written, the bounds grown.
   Every float step is the guest's single-precision step in its order (fmadds = a double fma rounded to single, as
   the port's fast-float helpers; the colour conversion's fsub is in double; fctiwz truncates, saturating).

   SNC_NATPART=0: off. SNC_NATPART=verify: native into RAM, results kept, RAM restored, the guest loop runs; at its
   exit (hook 0x80077BE4) the new array, f27, f22 and r17 are compared. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_fma.h"

extern u8 g_snc_hook_goto;
#define KB 0x802E0000u
static int g_mode = -1;
static u64 st_calls, st_native, st_parts, st_vcmp, st_vbad;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 W(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline u32 H(u32 a) { return (u32)(P(a)[0] << 8 | P(a)[1]); }
static inline void SW(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline float F(u32 a) { u32 v = W(a); float f; memcpy(&f, &v, 4); return f; }
static inline void SFl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); SW(a, v); }
static inline float K(s32 o) { return F(KB + (u32)o); }
static inline float fma1(float a, float c, float b) { return (float)snc_fma64((double)a, (double)c, (double)b); }
static inline u32 fctiwz(double v) {
    if (v != v) return 0x80000000u;
    if (v >= 2147483647.0) return 0x7FFFFFFFu;
    if (v <= -2147483648.0) return 0x80000000u;
    return (u32)(s32)v;
}
/* the colour conversion: float x 255 to an unsigned int (fctiwz, with the 2^31 step for large values) */
static inline u32 to_u(float x) {
    float f0 = x * K(-18660);
    double big = 2147483648.0;
    if ((double)f0 >= big || (double)f0 == big) return fctiwz((double)f0 - big) ^ 0x80000000u;
    return fctiwz((double)f0);
}

typedef struct { float f27, f22; u32 r17; } Out;
/* the loop; sp = the guest frame (r1) */
static void loop(CPUState* c, Out* o) {
    const u32 sp = (u32)c->gpr[1], r10 = (u32)c->gpr[10], r16 = (u32)c->gpr[16], r26 = (u32)c->gpr[26];
    const u32 r30 = (u32)c->gpr[30], r21 = (u32)c->gpr[21];
    u32 r17 = (u32)c->gpr[17];
    const bool sim = !((c->cr >> 12) & 2u);               /* cr4.eq clear: r31 != 0 */
    const float f29 = (float)c->fpr[29], f25 = (float)c->fpr[25];
    float f22 = (float)c->fpr[22];
    float f27 = K(-18680);
    const u32 limit = W(sp + 132), keep = W(sp + 128), nodist = W(sp + 124);
    if (!(r17 < r16) || !(r17 < limit)) { o->f27 = f27; o->f22 = f22; o->r17 = r17; return; }
    const float f23 = K(-18636), f24 = K(-18628), f31 = f27, one = K(-18664);
    SW(sp + 144, r30 + 248);
    u32 r29 = r10 + 16, r28 = (u32)c->gpr[4] + 16, cnt = W(sp + 136);
    const u32 r14 = r26 + 48;
    for (;;) {
        float f28 = F(r28 + 24);
        u32 r20 = W(r26 + 184);
        bool alive = true;
        if (!(f28 < f25) && keep == 0) alive = false;
        if (alive) {
            float pos[4], vel[4], sz0 = F(r28 + 16), sz1 = F(r28 + 20);
            for (int k = 0; k < 4; k++) { pos[k] = F(r28 - 16 + 4 * k); vel[k] = F(r28 + 4 * k); }
            float f30 = F(r28 + 28);
            u32 r25 = W(r28 + 32), r27 = W(r28 + 36);
            if (sim) {
                f28 = f28 + f29;
                float f5;
                if (keep == 0) { float f0 = f28 / f25; f5 = f0; if (one == f0 || one < f0) f5 = one; }
                else f5 = K(-18680);
                if (W(r30 + 336) != 0) {                           /* gravity */
                    float f9 = F(r30 + 340) * K(-18648), f10 = f29 * f31;
                    vel[0] = vel[0] + f10;
                    vel[1] = fma1(f9, f29, vel[1]);
                    vel[2] = vel[2] + f10;
                    vel[3] = vel[3] + f10;
                }
                {                                                  /* drag, then position */
                    float f0 = F(r30 + 320) * K(-18644);
                    f0 = f0 * f29;
                    float f13 = f0;
                    if (one == f0 || one < f0) f13 = one;
                    float d = one - f13;
                    vel[0] = vel[0] * d; vel[1] = vel[1] * d; vel[2] = vel[2] * d;
                    pos[0] = fma1(vel[0], f29, pos[0]);
                    pos[1] = fma1(vel[1], f29, pos[1]);
                    pos[2] = fma1(vel[2], f29, pos[2]);
                    pos[3] = fma1(vel[3], f29, pos[3]);
                }
                u32 sm = W(r30 + 292);                              /* size */
                if (sm != 0) {
                    float a, b;
                    if (sm == 1) { a = F(r30 + 248); b = F(r30 + 252); }
                    else if (f5 < F(r30 + 372)) { a = F(r30 + 248); b = F(r30 + 252); }
                    else if (f5 < F(r30 + 376)) { a = F(r30 + 256); b = F(r30 + 260); }
                    else { a = F(r30 + 264); b = F(r30 + 268); }
                    sz0 = fma1(a, f29, sz0);
                    sz1 = fma1(b, f29, sz1);
                }
                float col[4];
                u32 cm = W(r30 + 288);                              /* colour */
                if (cm == 0) {
                    col[0] = one - f5; col[1] = F(r21 + 4); col[2] = F(r21 + 8); col[3] = F(r21 + 12);
                } else if (cm == 1) {
                    float t0 = F(r30 + 364), t1 = F(r30 + 368), w, f6;
                    u32 ka, kb;                                     /* lerp(ka, kb, w): ka x (1 - w) + kb x w */
                    if (f5 < t0) {
                        float f0 = f5 / t0;
                        w = one; if (f0 == one || f0 < one) w = f0;
                        ka = 80; kb = 96;
                    } else if (f5 < t1) {
                        float f13 = t1 - t0, f0 = (f5 - t0) / f13, f12 = f31;
                        if (f0 == f31 || f0 > f31) f12 = f0;
                        w = one; if (f12 == one || f12 < one) w = f12;
                        ka = 96; kb = 112;
                    } else {
                        float f13 = f5 - t1, f0 = f13 / (one - t1), f11 = f31;
                        if (f0 == f31 || f0 > f31) f11 = f0;
                        w = one; if (f11 == one || f11 < one) w = f11;
                        ka = 112; kb = 128;
                    }
                    f6 = one - w;
                    for (int k = 0; k < 4; k++) col[k] = fma1(F(r30 + ka + 4 * k), f6, F(r30 + kb + 4 * k) * w);
                    col[1] = col[1] * F(r21 + 4); col[2] = col[2] * F(r21 + 8); col[3] = col[3] * F(r21 + 12);
                } else {
                    col[0] = col[1] = col[2] = col[3] = f31;
                }
                u32 a = to_u(col[0]), r = to_u(col[1]), g = to_u(col[2]), bl = to_u(col[3]);
                if (a > 254u) a = 254u;
                r27 = ((a << 24) & 0xFF000000u) | ((r << 16) & 0xFFFF0000u) | ((g << 8) & 0xFFFFFF00u) | bl;
                f30 = f30 + f29;
                {                                                   /* sprite frame (0x80081DE0 / 0x80081E50) */
                    u32 rec = W(W(r20 + 8) + 20) + H(r20) * 12u;
                    u32 nfr = H(rec + 2) - H(rec);
                    float ft = F(rec + 4);
                    if (ft > f31 && (f30 == ft || f30 > ft)) {
                        r25 += 1;
                        f30 = f30 - ft;
                        r25 = r25 - (nfr == 0 ? 0u : r25 / nfr) * nfr;
                    }
                }
            }
            /* the rotation into [-pi, pi] */
            float f13 = pos[3];
            f13 = f13 > K(-18640) ? f13 - f23 : f13 - f31;
            pos[3] = f13 < K(-18632) ? f13 + f23 : f13 + f31;
            for (int k = 0; k < 4; k++) { SFl(r29 - 16 + 4 * k, pos[k]); SFl(r29 + 4 * k, vel[k]); }
            SFl(r29 + 20, sz1); SFl(r29 + 16, sz0); SFl(r29 + 24, f28); SFl(r29 + 28, f30);
            SW(r29 + 32, r25); SW(r29 + 36, r27);
            /* the bounds */
            float d2;
            if (nodist == 0) {
                float dz0 = F(r29 - 12) - F(r14 + 4);
                float dx = F(r29 - 16) - F(r26 + 48);
                float dz = F(r29 - 8) - F(r14 + 8);
                d2 = fma1(dz, dz, fma1(dx, dx, dz0 * dz0));
            } else {
                float y = F(r29 - 12), x = F(r29 - 16), z = F(r29 - 8);
                d2 = fma1(z, z, fma1(x, x, y * y));
            }
            if (f27 == d2 || f27 > d2) d2 = f27;
            f27 = d2;
            float sy = F(r29 + 20) * f24, sx = F(r29 + 16) * f24;
            float s2 = fma1(sx, sx, sy * sy);
            if (f22 == s2 || f22 > s2) s2 = f22;
            f22 = s2;
            r29 += 56;
            r17 += 1;
            st_parts++;
        }
        cnt += 1;
        r28 += 56;
        if (!(cnt < r16) || !(r17 < limit)) break;
    }
    SW(sp + 136, cnt);
    o->f27 = f27; o->f22 = f22; o->r17 = r17;
}

static Out g_vout;
static u8* g_vsnap;
static u32 g_vaddr, g_vlen;
static bool g_vpending;

/* hook 0x80077444 */
bool natpart_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NATPART");
        g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0;
    }
    if (!g_mode) return false;
    const u32 sp = (u32)c->gpr[1], r10 = (u32)c->gpr[10], r4 = (u32)c->gpr[4], r16 = (u32)c->gpr[16];
    const u32 r26 = (u32)c->gpr[26], r30 = (u32)c->gpr[30], r21 = (u32)c->gpr[21];
    if (!okp(sp, 160) || !okp(r26, 192) || !okp(r30, 384) || !okp(r21, 16)) return false;
    u32 n = r16, lim = W(sp + 132);
    if (n > 0x10000u || lim > 0x10000u) return false;
    if (!okp(r10, 56 * (n ? n : 1)) || !okp(r4, 56 * (n ? n : 1))) return false;
    if (n && (!okp(W(r26 + 184), 12) || !okp(W(W(r26 + 184) + 8), 24))) return false;
    st_calls++;
    Out o;
    if (g_mode == 2) {
        g_vaddr = r10; g_vlen = 56u * (n ? n : 1) + 4u;
        u8* save = (u8*)malloc(g_vlen + 8);
        memcpy(save, P(g_vaddr), g_vlen);
        u32 c136 = W(sp + 136);
        loop(c, &o);
        free(g_vsnap);
        g_vsnap = (u8*)malloc(g_vlen);
        memcpy(g_vsnap, P(g_vaddr), g_vlen);
        g_vout = o;
        memcpy(P(g_vaddr), save, g_vlen);
        SW(sp + 136, c136);
        free(save);
        g_vpending = true;
        return false;                                         /* the guest loop runs; compared at 0x80077BE4 */
    }
    loop(c, &o);
    c->fpr[27] = o.f27;
    c->fpr[22] = o.f22;
    c->gpr[17] = o.r17;
    st_native++;
    c->pc = 0x80077BE4u;
    g_snc_hook_goto = 1;
    return true;
}
/* hook 0x80077BE4 (verify mode) */
bool natpart_exit_hook(CPUState* c) {
    if (!g_vpending) return false;
    g_vpending = false;
    st_vcmp++;
    bool bad = memcmp(g_vsnap, P(g_vaddr), g_vlen) != 0 || (float)c->fpr[27] != g_vout.f27 ||
               (float)c->fpr[22] != g_vout.f22 || (u32)c->gpr[17] != g_vout.r17;
    if (bad && st_vbad++ < 8) {
        u32 k = 0;
        while (k < g_vlen && g_vsnap[k] == P(g_vaddr)[k]) k++;
        fprintf(stderr, "natpart: verify DIFFERS: first byte %u of %u (particle %u +%u) native %02X guest %02X; f27 %g/%g "
                "f22 %g/%g r17 %u/%u\n", k, g_vlen, k / 56, k % 56, k < g_vlen ? g_vsnap[k] : 0, k < g_vlen ? P(g_vaddr)[k] : 0,
                g_vout.f27, (float)c->fpr[27], g_vout.f22, (float)c->fpr[22], g_vout.r17, (u32)c->gpr[17]);
    }
    return false;
}
void natpart_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native particles: %llu updates, %llu native, %llu particles",
            (unsigned long long)st_calls, (unsigned long long)st_native, (unsigned long long)st_parts);
    if (g_mode == 2) fprintf(stderr, ", %llu verified (%llu differ)", (unsigned long long)st_vcmp, (unsigned long long)st_vbad);
    fprintf(stderr, "\n");
}
