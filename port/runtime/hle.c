/* Native versions of hot guest routines, run from recompiler hooks (machine.c snc_hook), that keep EVERY effect
   the generated code has: the same registers (GPRs, FPR halves, CR fields, XER[CA], FPSCR bits the fast paths
   update), the same memory writes in the same order, the same cycle charges block by block, and the same exits
   (a loop whose cycle budget runs out stops at the same back-edge with the same state, so events and interrupts
   are taken at the same point). Power-on runs compared byte for byte with the generated code alone
   (SNC_STOPFIELD + SNC_DUMPRAM) are identical. Each one takes only the common case and declines (returns false:
   the generated code runs instead) whenever an operation would leave the generated code's fast path.

   Exits: g_snc_hook_goto = 1 makes the generated code continue at ctx->pc inside its chunk right away (where the
   guest code would have gone on without returning); 0 returns to the dispatcher (where it would have returned). */
#include "machine.h"

#include <stdio.h>

#include "snc_cpu.h"                     /* the same fast-path helpers the generated code inlines */
#include "generated.h"                   /* dolrecomp_f32_to_bits / _from_bits */
#undef mem_read32
#undef mem_write32

#define BUDGET 256                       /* DOLRECOMP_C_LOOP_CYCLE_BUDGET */

static u64 st_sqrtf, st_sqrtf_no;

static inline u8* ram_rw(u32 ea, u32 n) {
    u32 o = ea - 0x80000000u;
    return o <= SNC_RAM_SIZE - n ? SNC_RAM + o : NULL;
}
static inline u32 rd32be(const u8* p) { u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void wr32be(u8* p, u32 v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline u32 rotl32(u32 v, u32 n) { return n ? (v << n) | (v >> (32u - n)) : v; }
static inline u32 cmp_bits(s32 a, s32 b) { return a < b ? 8u : a > b ? 4u : 2u; }  /* XER[SO] is always 0 here */
static inline void set_crf(u32* cr, int f, u32 bits) { u32 sh = 4u * (7u - (u32)f); *cr = (*cr & ~(0xFu << sh)) | (bits << sh); }

/* ---- fdlibm sqrtf (0x800A226C, e_sqrtf.c: bit-by-bit integer square root) ----
   Common case only: positive normal finite input (special values, zero, negatives and denormals run the guest
   code). The hook fires at the first instruction, after the generated code charged the entry block (9). */
bool hle_sqrtf(CPUState* c) {
    if (!(c->msr & 0x2000u)) return false;                       /* FP unavailable: the guest code takes it */
    u32 bits = dolrecomp_f32_to_bits(c->fpr[1]);                 /* stfs f0(= f1), 8(r1) */
    u32 e = bits & 0x7F800000u;
    if ((s32)bits <= 0 || e == 0 || e == 0x7F800000u) { st_sqrtf_no++; return false; }
    st_sqrtf++;
    u32 sp = c->gpr[1] - 16u;
    u8* frame = ram_rw(sp, 16);
    if (!frame || (sp & 3u)) return false;
    s64 dc = c->downcount;
    u32 cr = c->cr, xer = c->xer;
    wr32be(frame, c->gpr[1]);                                    /* stwu r1, -16(r1) */
    c->fpr[0] = c->fpr[1];                                       /* fmr f0, f1 */
    wr32be(frame + 8, bits);                                     /* stfs f0, 8(r1) */
    u32 r10 = bits, r11 = bits;                                  /* lwz r10; mr r11 */
    u32 r9 = r11 & 0x7F800000u, r0 = 0x7F800000u;
    set_crf(&cr, 0, cmp_bits((s32)r9, (s32)r0));                 /* cmpw r9, r0: not equal */
    dc -= 2; set_crf(&cr, 7, cmp_bits((s32)r11, 0));             /* 2298: cmpwi cr7, r11, 0 (positive) */
    dc -= 2;                                                     /* 22B8: srawi. r9, r10, 23 (r10 > 0: CA = 0) */
    r9 = (u32)((s32)r10 >> 23);
    xer &= ~0x20000000u;
    set_crf(&cr, 0, cmp_bits((s32)r9, 0));
    dc -= 5;                                                     /* 22E0 */
    r0 = r11 & 0x007FFFFFu;
    r9 -= 127u;
    r11 = r0 | 0x00800000u;
    r0 = r9 & 1u;
    set_crf(&cr, 0, cmp_bits((s32)r0, 0));                       /* andi. r0, r9, 1 */
    if (r0) { dc -= 1; r11 += r11; }                             /* 22F4 */
    dc -= 5;                                                     /* 22F8: srawi r9, r9, 1 */
    bool ca = (r9 & 0x80000000u) && (r9 & 1u);
    r9 = (u32)((s32)r9 >> 1);
    xer = (xer & ~0x20000000u) | (ca ? 0x20000000u : 0u);
    r11 += r11;
    u32 r7 = 0, r8 = 0;
    r10 = 0x01000000u;
    for (;;) {                                                   /* 230C */
        dc -= 3;
        r0 = r7 + r10;
        set_crf(&cr, 0, cmp_bits((s32)r0, (s32)r11));
        if (!((s32)r0 > (s32)r11)) {                             /* 2318 */
            dc -= 3;
            r11 = r11 - r0;
            r7 = r0 + r10;
            r8 = r8 + r10;
        }
        dc -= 3;                                                 /* 2324 */
        r11 += r11;
        r10 = r10 >> 1;                                          /* rlwinm. r10, r10, 31, 1, 31 */
        set_crf(&cr, 0, cmp_bits((s32)r10, 0));
        if (!r10) break;
        if (dc <= -BUDGET) {                                     /* back-edge: budget spent, as the guest */
            c->gpr[0] = r0; c->gpr[7] = r7; c->gpr[8] = r8; c->gpr[9] = r9; c->gpr[10] = r10; c->gpr[11] = r11;
            c->gpr[1] = sp; c->cr = cr; c->xer = xer; c->downcount = dc;
            c->pc = 0x800A230Cu;
            g_snc_hook_goto = 0;
            return true;
        }
    }
    dc -= 2;                                                     /* 2330: cmpwi r11, 0 */
    set_crf(&cr, 0, cmp_bits((s32)r11, 0));
    if (r11) { dc -= 2; r0 = r8 & 1u; r8 += r0; }                /* 2338 */
    dc -= 7;                                                     /* 2340: srawi r11, r8, 1 */
    ca = (r8 & 0x80000000u) && (r8 & 1u);
    r11 = (u32)((s32)r8 >> 1);
    xer = (xer & ~0x20000000u) | (ca ? 0x20000000u : 0u);
    r9 = (r9 << 23) & 0xFF800000u;                               /* rlwinm r9, r9, 23, 0, 8 */
    r11 += 0x3F000000u;                                          /* addis r11, r11, 0x3F00 */
    r0 = r11 + r9;
    wr32be(frame + 8, r0);                                       /* stw r0, 8(r1) */
    f64 v = dolrecomp_f32_from_bits(r0);                         /* lfs f0, 8(r1); fmr f1, f0 */
    c->fpr[0] = v; c->ps1[0] = v; c->fpr[1] = v;
    dc -= 2;                                                     /* 235C: addi r1, r1, 16; blr */
    c->gpr[0] = r0; c->gpr[7] = r7; c->gpr[8] = r8; c->gpr[9] = r9; c->gpr[10] = r10; c->gpr[11] = r11;
    c->gpr[1] = sp + 16u; c->cr = cr; c->xer = xer; c->downcount = dc;
    c->pc = c->lr & ~3u;
    g_snc_hook_goto = dc > -BUDGET;                              /* blr: the return dispatch continues unless the
                                                                    budget is spent */
    return true;
}


/* ---- RenderWare skinning loops (paired singles) in SSE ----
   Everything in these loops is single precision: loaded values are floats and every paired-single result is
   rounded to single. For such operands the generated code's ps_muls (double product, rounded to single) is a
   single-precision multiply, and its ps_madds (force_25_bit on a float multiplier = itself; fma in double with the
   tie correction, rounded to single) is a fused single-precision multiply-add -- both lanes of a paired-single
   register map to two lanes of an SSE register. Exceptions: results in or below the denormal range when inexact
   (the tie correction is for normal singles), overflow and invalid operations (NaN: the generated code goes out of
   line). So each vertex runs with the MXCSR flags cleared and is handed back to the generated code if underflow,
   overflow or invalid was raised; also when the FPSCR rounding mode is not round-to-nearest (the tie correction
   is skipped then), and wherever a load / store would leave snc_cpu.h's fast path. */
#include <immintrin.h>

typedef __m128 V;                                    /* lanes 0, 1 = ps0, ps1 */
static inline V bc0(V m) { return _mm_shuffle_ps(m, m, 0x00); }
static inline V bc1(V m) { return _mm_shuffle_ps(m, m, 0x55); }
static inline V muls0(V a, V m) { return _mm_mul_ps(a, bc0(m)); }
static inline V madds0(V a, V m, V b) { return _mm_fmadd_ps(a, bc0(m), b); }
static inline V madds1(V a, V m, V b) { return _mm_fmadd_ps(a, bc1(m), b); }
static inline f32 lane0(V v) { return _mm_cvtss_f32(v); }
static inline f32 lane1(V v) { return _mm_cvtss_f32(_mm_shuffle_ps(v, v, 0x55)); }
static inline bool is_f32(f64 x) { return (f64)(f32)x == x; }

/* psq load (snc_psq_load's fast path) into a vector; w: ps1 = 1.0 */
static inline bool vld(CPUState* c, u32 ea, bool w, u32 gi, bool indexed, V* out) {
    u32 gqr = c->gqr[gi & 7u], type = (gqr >> 16) & 7u;
    if (!((c->hid2 & PPC_HID2_PSE) && (indexed || (c->hid2 & PPC_HID2_LSQE)))) return false;
    f32 a, b = 1.0f;
    if (type == 0) {
        if (ea & 3u) return false;
        u8* p = snc_ram_ptr(c, ea, w ? 4 : 8);
        if (!p) return false;
        u32 b0 = rd32be(p), b1 = w ? 0 : rd32be(p + 4);
        if (!snc_f32_plain(b0) || !snc_f32_plain(b1)) return false;
        memcpy(&a, &b0, 4);
        if (!w) memcpy(&b, &b1, 4);
    } else if (type >= 4) {
        u32 size = (type & 1) ? 2 : 1;
        u8* p = snc_ram_ptr(c, ea, w ? size : 2 * size);
        if (!p) return false;
        f64 mul = snc_pow2(-snc_gqr_scale(gqr >> 24));
        a = (f32)snc_dequant(p, type, mul);
        if (!w) b = (f32)snc_dequant(p + size, type, mul);
    } else {
        return false;
    }
    *out = _mm_setr_ps(a, b, 0.0f, 0.0f);
    return true;
}
/* psq store (snc_psq_store's fast path), checked first, done later */
typedef struct { u8* p; u32 type; f64 mul; bool w; } PsqSt;
static inline bool vst_prep(CPUState* c, u32 ea, bool w, u32 gi, bool indexed, PsqSt* s) {
    u32 gqr = c->gqr[gi & 7u], type = gqr & 7u;
    if (!((c->hid2 & PPC_HID2_PSE) && (indexed || (c->hid2 & PPC_HID2_LSQE)))) return false;
    s->type = type; s->w = w;
    if (type == 0) {
        if (ea & 3u) return false;
        s->p = snc_ram_wptr(c, ea, w ? 4 : 8);
        return s->p != NULL;
    }
    if (type >= 4) {
        u32 size = (type & 1) ? 2 : 1;
        s->p = snc_ram_wptr(c, ea, w ? size : 2 * size);
        s->mul = snc_pow2(snc_gqr_scale(gqr >> 8));
        return s->p != NULL;
    }
    return false;
}
static inline void vst_do(const PsqSt* s, V v) {
    f64 v0 = (f64)lane0(v), v1 = (f64)lane1(v);
    if (s->type == 0) {
        wr32be(s->p, snc_f32_store_bits(v0));
        if (!s->w) wr32be(s->p + 4, snc_f32_store_bits(v1));
    } else {
        u32 size = (s->type & 1) ? 2 : 1;
        snc_quant(s->p, s->type, v0, s->mul);
        if (!s->w) snc_quant(s->p + size, s->type, v1, s->mul);
    }
}
/* fcmp (snc_fcmp): CR field and FPSCR FPCC */
static inline bool vcmp(u32* cr, u32* fpscr, int crfd, f32 a, f32 b) {
    if (a != a || b != b) return false;
    u32 cmp = a < b ? 8u : a > b ? 4u : 2u;
    *fpscr = (*fpscr & ~(0xFu << 12)) | (cmp << 12);
    set_crf(cr, crfd, cmp);
    return true;
}
#define MX_BAD 0x19u                                 /* MXCSR flags: invalid, overflow, underflow */
#define T(x) do { if (!(x)) return false; } while (0)

/* one bone: position (f8, f9) and normal (f10, f11) times the 3x4 matrix at m (f0..f7 loaded as the guest does);
   pos / nrm accumulators as in the guest: first bone into f24/f25 (position) and f26/f27 (normal) */
typedef struct { V f[32]; u32 g[32]; u32 cr, fpscr; s64 dc; } SkinRegs;
static inline bool bone(CPUState* c, SkinRegs* r, u32 m, V* p0, V* p1, V* n0, V* n1) {
    V* f = r->f;
    T(vld(c, m + 0, false, 0, false, &f[0]));
    T(vld(c, m + 8, true, 0, false, &f[1]));
    T(vld(c, m + 48, false, 0, false, &f[6]));
    T(vld(c, m + 56, true, 0, false, &f[7]));
    *n0 = muls0(f[0], f[10]);
    *n1 = muls0(f[1], f[10]);
    T(vld(c, m + 16, false, 0, false, &f[2]));
    T(vld(c, m + 24, true, 0, false, &f[3]));
    *p0 = madds0(f[0], f[8], f[6]);
    *p1 = madds0(f[1], f[8], f[7]);
    T(vld(c, m + 32, false, 0, false, &f[4]));
    T(vld(c, m + 40, true, 0, false, &f[5]));
    *n0 = madds1(f[2], f[10], *n0);
    *n1 = madds1(f[3], f[10], *n1);
    *p0 = madds1(f[2], f[8], *p0);
    *p1 = madds1(f[3], f[8], *p1);
    *n0 = madds0(f[4], f[11], *n0);
    *n1 = madds0(f[5], f[11], *n1);
    *p0 = madds0(f[4], f[9], *p0);
    *p1 = madds0(f[5], f[9], *p1);
    return true;
}
static inline bool load_vertex(CPUState* c, SkinRegs* r, u32 rp, u32 rq) {   /* psq_lux f8 / f9 (GQR6) */
    u32* g = r->g;
    u32 ea = g[8] + g[10];
    T(vld(c, ea, false, 6, true, &r->f[8])); g[8] = ea;
    ea = g[8] + g[rp];
    T(vld(c, ea, true, 6, true, &r->f[9])); g[8] = ea;
    (void)rq;
    return true;
}
static inline bool load_normal(CPUState* c, SkinRegs* r, u32 rq) {         /* psq_lux f10 / f11 (GQR7) */
    u32* g = r->g;
    u32 ea = g[9] + g[11];
    T(vld(c, ea, false, 7, true, &r->f[10])); g[9] = ea;
    ea = g[9] + g[rq];
    T(vld(c, ea, true, 7, true, &r->f[11])); g[9] = ea;
    g[9] += g[12];
    return true;
}
static inline bool store_vertex(CPUState* c, SkinRegs* r, u32 rp, u32 rq) {
    u32* g = r->g;
    PsqSt s0, s1, s2, s3;
    u32 a7 = g[7] + g[11], a7b = a7 + g[rq];             /* psq_stux f26, r7, r11 / f27, r7, rq (GQR7) */
    u32 a6 = g[6] + g[10], a6b = a6 + g[rp];             /* psq_stux f24, r6, r10 / f25, r6, rp (GQR6) */
    T(vst_prep(c, a7, false, 7, true, &s0));
    T(vst_prep(c, a7b, true, 7, true, &s1));
    T(vst_prep(c, a6, false, 6, true, &s2));
    T(vst_prep(c, a6b, true, 6, true, &s3));
    vst_do(&s0, r->f[26]);
    vst_do(&s1, r->f[27]);
    vst_do(&s2, r->f[24]);
    vst_do(&s3, r->f[25]);
    g[7] = a7b + g[12];
    g[6] = a6b;
    return true;
}
static inline u8* byte_ptr(u32 ea, u32 n) {                 /* lbzu / lhzu: RAM, then the locked cache */
    u8* p = ram_rw(ea, n);
    u32 lo;
    if (!p && snc_lc_ok(ea, n, &lo)) p = g_snc_lc + lo;
    return p;
}

/* -- two weights (fn 0x8028B9DC, loop 0x8028BA70 .. 0x8028BB78; blocks 32 / +26 second bone / 9) -- */
static bool skin2_iter(CPUState* c, SkinRegs* r) {
    V* f = r->f;
    u32* g = r->g;
    u32 m = (rotl32(g[0], 30) & 0x3FC0u) + g[3];
    g[29] = m;
    T(load_normal(c, r, 31));
    V p0, p1, n0, n1, q0, q1, o0, o1;
    T(bone(c, r, m, &p0, &p1, &n0, &n1));
    u32 ea = g[4] + 2u;                                      /* psq_lu f12, 2(r4), 0, 5 */
    T(vld(c, ea, false, 5, false, &f[12])); g[4] = ea;
    T(vcmp(&r->cr, &r->fpscr, 7, lane1(f[12]), lane1(f[13])));   /* ps_cmpo1 cr7, f12, f13 */
    n0 = muls0(n0, f[12]); n1 = muls0(n1, f[12]);
    p0 = muls0(p0, f[12]); p1 = muls0(p1, f[12]);
    if (r->cr & 0x4u) {                                      /* cr7 gt: second bone */
        r->dc -= 26;
        m = (rotl32(g[0], 6) & 0x3FC0u) + g[3];
        g[29] = m;
        T(bone(c, r, m, &q0, &q1, &o0, &o1));
        f[28] = q0; f[29] = q1; f[30] = o0; f[31] = o1;
        n0 = madds1(o0, f[12], n0); n1 = madds1(o1, f[12], n1);
        p0 = madds1(q0, f[12], p0); p1 = madds1(q1, f[12], p1);
    }
    f[24] = p0; f[25] = p1; f[26] = n0; f[27] = n1;
    r->dc -= 9;
    ea = g[5] + 2u;                                          /* lhzu r0, 2(r5) */
    u8* ip = byte_ptr(ea, 2);
    T(ip);
    g[0] = (u32)((ip[0] << 8) | ip[1]); g[5] = ea;
    T(load_vertex(c, r, 30, 31));
    return true;
}

/* -- three weights (fn 0x8028BD20, loop 0x8028BDA8 .. 0x8028BF38; blocks 46 / +25 / +24 / 6) -- */
static bool skin3_iter(CPUState* c, SkinRegs* r) {
    V* f = r->f;
    u32* g = r->g;
    f[0] = _mm_sub_ps(f[0], f[0]);                           /* ps_sub f0, f0, f0 (finite: +0) */
    u32 ea = g[4] + 1u;                                      /* psq_lu f12 / f13 / f13, 1(r4), 1, 5 */
    T(vld(c, ea, true, 5, false, &f[12])); g[4] = ea;
    ea = g[4] + 1u;
    T(vld(c, ea, true, 5, false, &f[13])); g[4] = ea;
    f[12] = _mm_setr_ps(lane0(f[12]), lane0(f[13]), 0.0f, 0.0f);   /* ps_merge00 f12, f12, f13 */
    ea = g[4] + 1u;
    T(vld(c, ea, true, 5, false, &f[13])); g[4] = ea;
    T(load_vertex(c, r, 27, 28));
    T(vcmp(&r->cr, &r->fpscr, 5, lane1(f[12]), lane1(f[0])));   /* ps_cmpo1 cr5, f12, f0 */
    T(vcmp(&r->cr, &r->fpscr, 6, lane0(f[13]), lane0(f[0])));   /* ps_cmpo0 cr6, f13, f0 */
    T(load_normal(c, r, 28));
    u32 mm[3];
    for (int i = 0; i < 3; i++) {                            /* lbzu r29..r31, 1(r5); rlwinm 6, 18, 25; add r3 */
        ea = g[5] + 1u;
        u8* ip = byte_ptr(ea, 1);
        T(ip);
        g[5] = ea;
        mm[i] = (((u32)ip[0] << 6) & 0x3FC0u) + g[3];
        g[29 + i] = mm[i];
    }
    V p0, p1, n0, n1, q0, q1, o0, o1;
    T(bone(c, r, mm[0], &p0, &p1, &n0, &n1));
    n0 = muls0(n0, f[12]); n1 = muls0(n1, f[12]);
    p0 = muls0(p0, f[12]); p1 = muls0(p1, f[12]);
    if (r->cr & 0x400u) {                                    /* cr5 gt: second bone, weight f12.ps1 */
        r->dc -= 25;
        T(bone(c, r, mm[1], &q0, &q1, &o0, &o1));
        f[28] = q0; f[29] = q1; f[30] = o0; f[31] = o1;
        n0 = madds1(o0, f[12], n0); n1 = madds1(o1, f[12], n1);
        p0 = madds1(q0, f[12], p0); p1 = madds1(q1, f[12], p1);
        if (r->cr & 0x40u) {                                 /* cr6 gt: third bone, weight f13.ps0 */
            r->dc -= 24;
            T(bone(c, r, mm[2], &q0, &q1, &o0, &o1));
            f[28] = q0; f[29] = q1; f[30] = o0; f[31] = o1;
            n0 = madds0(o0, f[13], n0); n1 = madds0(o1, f[13], n1);
            p0 = madds0(q0, f[13], p0); p1 = madds0(q1, f[13], p1);
        }
    }
    f[24] = p0; f[25] = p1; f[26] = n0; f[27] = n1;
    r->dc -= 6;
    return true;
}

/* the loop driver shared by both: per vertex a transaction (registers copied, MXCSR flags checked, stores done
   last); the back-edge exactly as the generated bdnz (ctr, then the cycle budget) */
typedef bool (*SkinIter)(CPUState* c, SkinRegs* r);
static u64 st_skin_calls, st_skin_vtx, st_skin_back;
static bool skin_loop(CPUState* c, SkinIter iter, bool store_first, u32 rp, u32 rq, u32 head, u32 head_cycles,
                      u32 exit_pc, const u8* in_f, int n_in) {
    if (!(c->msr & 0x2000u) || (c->fpscr & 3u)) return false;
    SkinRegs r;
    /* registers read before they are written: must already be single precision */
    for (int i = 0; i < n_in; i++) {
        int k = in_f[i];
        if (!is_f32(c->fpr[k]) || !is_f32(c->ps1[k])) return false;
    }
    /* (ps_sub f0, f0, f0 of a non-finite f0 raises invalid: that vertex goes back to the generated code) */
    for (int i = 0; i < 32; i++) r.f[i] = _mm_setr_ps((f32)c->fpr[i], (f32)c->ps1[i], 0.0f, 0.0f);
    memcpy(r.g, c->gpr, sizeof r.g);
    r.cr = c->cr; r.fpscr = c->fpscr; r.dc = c->downcount;
    u32 ctr = c->ctr, written = 0, wbit = 0;
    bool first = true;
    u32 pc;
    int go;
    u32 mx = _mm_getcsr();
    for (;;) {
        SkinRegs n = r;
        _mm_setcsr(mx & ~0x3Fu);
        bool ok = iter(c, &n);
        if (ok && store_first) ok = store_vertex(c, &n, rp, rq);       /* checked, then written */
        u32 flags = _mm_getcsr() & MX_BAD;
        if (!ok || flags) {
            /* stores happen only when everything else succeeded and are the last thing: a failed iteration has
               written nothing; for skin2 the stores precede the next vertex's loads (see below) */
            _mm_setcsr(mx);
            if (first) { st_skin_back++; return false; }
            r.dc += head_cycles;                             /* re-entering the head charges it again */
            pc = head; go = 1;
            break;
        }
        r = n;
        written |= 1;
        wbit = (r.cr & (iter == skin2_iter ? 0x4u : 0x400u)) ? 2u : 0u;
        written |= wbit;
        first = false;
        st_skin_vtx++;
        if (--ctr == 0) { pc = exit_pc; go = 1; break; }
        if (r.dc <= -BUDGET) { pc = head; go = 0; break; }
        r.dc -= head_cycles;
    }
    _mm_setcsr(mx);
    st_skin_calls++;
    /* write back: GPRs, CR, FPSCR, CTR; the FPRs every iteration writes; f28..f31 only once a further bone ran */
    memcpy(c->gpr, r.g, sizeof r.g);
    c->cr = r.cr; c->fpscr = r.fpscr; c->ctr = ctr; c->downcount = r.dc;
    static const u8 always[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 24, 25, 26, 27};
    for (u32 i = 0; i < sizeof always; i++) {
        int k = always[i];
        c->fpr[k] = (f64)lane0(r.f[k]); c->ps1[k] = (f64)lane1(r.f[k]);
    }
    if (written & 2u) for (int k = 28; k < 32; k++) { c->fpr[k] = (f64)lane0(r.f[k]); c->ps1[k] = (f64)lane1(r.f[k]); }
    c->pc = pc;
    g_snc_hook_goto = (u8)go;
    return true;
}

bool hle_skin2(CPUState* c) {
    static const u8 in[] = {8, 9, 13};                      /* preloaded vertex, the zero for the compare */
    return skin_loop(c, skin2_iter, true, 30, 31, 0x8028BA70u, 32, 0x8028BB7Cu, in, 3);
}
bool hle_skin3(CPUState* c) {
    return skin_loop(c, skin3_iter, true, 27, 28, 0x8028BDA8u, 46, 0x8028BF3Cu, NULL, 0);
}

void hle_report(void) {
    extern unsigned dolrecomp_call_fallbacks;
    printf("chunk call depth fallbacks: %u\n", dolrecomp_call_fallbacks);
    printf("native routines: sqrtf %llu (declined %llu); skinning %llu loops, %llu vertices, %llu handed back\n",
           (unsigned long long)st_sqrtf, (unsigned long long)st_sqrtf_no, (unsigned long long)st_skin_calls,
           (unsigned long long)st_skin_vtx, (unsigned long long)st_skin_back);
}
