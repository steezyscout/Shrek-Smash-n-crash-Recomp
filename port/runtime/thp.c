/* Native THP video frame decoder, replacing the game's THPVideoDecode (0x8015565C) through a recompiler hook.

   A THP video frame is a baseline JPEG: DQT, SOF0 (8-bit, Y 2x2 + Cb 1x1 + Cr 1x1, i.e. 4:2:0), DHT, SOS, entropy
   data WITHOUT byte stuffing (an FF in the data is just data), EOI. The game's decoder writes three planes as GX I8
   textures (8x4-texel tiles of 32 bytes, row-major), which the movie player draws with a YUV shader.

   Reconstruction is the game's own: its quant-table scaling and its paired-single IDCT transcribed op for op
   (idct_block below), so the planes are bit-identical to the game's decoder (checked against Dolphin's interpreter
   with tools/thpdolphin.py, and in place with SNC_THPCHECK=1).

   Returns 0 on success; anything it does not handle (other sampling, restart markers, progressive, bad data)
   returns nonzero and the game's own decoder runs instead. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_fma.h"

static const u8 ZZ[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                          41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                          30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
/* the game's AAN factors: single-rounded values stored as doubles (0x802E48C0) */
static const double AAN[8] = {0x1p+0, 0x1.63150cp+0, 0x1.4e7aeap+0, 0x1.2d062ep+0, 0x1p+0, 0x1.92469cp-1,
                              0x1.1517a8p-1, 0x1.1a855ep-2};

typedef struct {                 /* canonical Huffman table with a 9-bit fast lookup */
    u16 fast[512];               /* (length << 8) | symbol, 0 = not in the fast table */
    s32 maxcode[18];
    s32 valptr[17];
    u16 mincode[17];
    u8 vals[256];
} Huff;

typedef struct {
    const u8* p;
    const u8* end;
    u32 acc;                     /* bits, MSB first */
    int n;                       /* valid bits in acc */
} Bits;

static inline void fill(Bits* b) {
    while (b->n <= 24) {
        u32 byte = b->p < b->end ? *b->p++ : 0;
        b->acc |= byte << (24 - b->n);
        b->n += 8;
    }
}
static inline u32 getbits(Bits* b, int k) {
    if (!k) return 0;
    fill(b);
    u32 v = b->acc >> (32 - k);
    b->acc <<= k;
    b->n -= k;
    return v;
}
static inline int decode_huff(Bits* b, const Huff* h) {
    fill(b);
    u16 e = h->fast[b->acc >> 23];
    if (e) { int len = e >> 8; b->acc <<= len; b->n -= len; return e & 0xFF; }
    u32 code = b->acc >> 23;                                  /* longer codes: canonical search */
    int len = 9;
    while (len <= 16) {
        code = b->acc >> (32 - len);
        if ((s32)code <= h->maxcode[len]) break;
        len++;
    }
    if (len > 16) return -1;
    b->acc <<= len;
    b->n -= len;
    return h->vals[h->valptr[len] + (s32)code - h->mincode[len]];
}
static inline int extend(u32 v, int t) { return t && v < (1u << (t - 1)) ? (int)v - (1 << t) + 1 : (int)v; }

static bool build_huff(Huff* h, const u8* counts, const u8* vals, int nvals) {
    memset(h, 0, sizeof *h);
    if (nvals > 256) return false;
    memcpy(h->vals, vals, (size_t)nvals);
    int k = 0;
    u32 code = 0;
    for (int len = 1; len <= 16; len++) {
        h->valptr[len] = k;
        h->mincode[len] = (u16)code;
        for (int i = 0; i < counts[len - 1]; i++, k++, code++) {
            if (len <= 9) {
                u32 first = code << (9 - len), n = 1u << (9 - len);
                for (u32 j = 0; j < n; j++) h->fast[first + j] = (u16)((len << 8) | vals[k]);
            }
        }
        h->maxcode[len] = counts[len - 1] ? (s32)code - 1 : -1;
        code <<= 1;
    }
    return k == nvals;
}

/* The game's IDCT (fn 0x80159CAC), transcribed operation for operation from its paired-single code so the output is
   bit-identical. Rows first: each coefficient row takes one of four paths (DC only / coefficients 0-1 / 0-3 / all),
   each with its own formula; then columns two at a time with the level shift folded in as +1024 on the DC term,
   stored with psq_st u8 scale -3 (value / 8, truncated, clamped). Gekko semantics on plain floats: ps_add / ps_sub /
   ps_mul round once to single (same as float arithmetic), ps_madd / ps_msub / ps_nmsub are fused (fmaf). */
typedef struct { float a, b; } P;
static inline P padd(P x, P y) { return (P){x.a + y.a, x.b + y.b}; }
static inline P psub(P x, P y) { return (P){x.a - y.a, x.b - y.b}; }
static inline P pmul(P x, P y) { return (P){x.a * y.a, x.b * y.b}; }
static inline P pmadd(P x, P c, P y) { return (P){snc_fma32(x.a, c.a, y.a), snc_fma32(x.b, c.b, y.b)}; }   /* x*c + y */
static inline P pmsub(P x, P c, P y) { return (P){snc_fma32(x.a, c.a, -y.a), snc_fma32(x.b, c.b, -y.b)}; } /* x*c - y */
static inline P pnmsub(P x, P c, P y) { return (P){-snc_fma32(x.a, c.a, -y.a), -snc_fma32(x.b, c.b, -y.b)}; }
static inline P m00(P x, P y) { return (P){x.a, y.a}; }
static inline P m01(P x, P y) { return (P){x.a, y.b}; }
static inline P m10(P x) { return (P){x.b, x.a}; }
static inline P m11(P x, P y) { return (P){x.b, y.b}; }
#define K27 ((P){0x1.6a09e6p+0f, 0x1.6a09e6p+0f})       /* sqrt 2           (lbl_803F0AA8) */
#define K28 ((P){0x1.d906bcp+0f, 0x1.d906bcp+0f})       /* 1.847759         */
#define K29 ((P){0x1.1517a8p+0f, 0x1.1517a8p+0f})       /* 1.0823922        */
#define K30 ((P){-0x1.4e7aeap+1f, -0x1.4e7aeap+1f})     /* -2.613126        */
#define K31 ((P){1024.0f, 1024.0f})                     /* 128 << 3         */

static void idct_rows(const s16* c, const float* q, float* o) {
    P f7 = {(float)c[0] * q[0], (float)c[1] * q[1]};
    P r0, r1, r2, r3;
    if (c[4] | c[5] | c[6] | c[7]) {
        P f2 = pmul((P){c[2], c[3]}, (P){q[2], q[3]});
        P f13 = {c[4], c[5]}, f9 = {q[4], q[5]}, f12 = {c[6], c[7]}, f8 = {q[6], q[7]};
        P f4 = m01(f7, f2), f1 = m01(f2, f7);
        P f11 = pmadd(f13, f9, f4), f10 = pnmsub(f13, f9, f4);
        f9 = pmadd(f12, f8, f1);
        f8 = pnmsub(f12, f8, f1);
        f4 = padd(f11, f9);
        f12 = psub(f11, f9);
        f13 = pmsub(f8, K27, f9);
        P f3 = psub(f8, f10);
        f1 = padd(f10, f13);
        f13 = psub(f10, f13);
        f3 = pmul(f3, K28);
        f1 = m00(f4, f1);
        f9 = pnmsub(f10, K30, f3);
        f11 = pmsub(f8, K29, f3);
        f9 = psub(f9, f4);
        f13 = m00(f13, f12);
        f10 = pmadd(f12, K27, f9);
        f8 = m11(f4, f9);
        f11 = psub(f11, f10);
        f12 = padd(f1, f8);
        f11 = m11(f10, f11);
        f4 = psub(f1, f8);
        f10 = padd(f13, f11);
        f9 = psub(f13, f11);
        r0 = f12; r1 = f9; r2 = m10(f10); r3 = m10(f4);
    } else if (c[2] | c[3]) {
        P f1 = pmul((P){c[2], c[3]}, (P){q[2], q[3]});
        P f12 = psub(f7, f1), f13 = padd(f7, f1);
        P f11 = pmadd(f1, K27, f12), f10 = pnmsub(f1, K27, f13);
        P f3 = pmul(f12, K28);
        f11 = m00(f13, f11);
        P f9 = pnmsub(f1, K30, f3);
        f10 = m00(f10, f12);
        f9 = psub(f9, f13);
        P f8 = pnmsub(f7, K29, f3);
        f13 = m11(f13, f9);
        f3 = pmsub(f12, K27, f9);
        P f2 = padd(f11, f13);
        f8 = psub(f8, f3);
        f12 = m11(f3, f8);
        f11 = psub(f11, f13);
        r0 = f2; r1 = padd(f10, f12); r2 = m10(psub(f10, f12)); r3 = m10(f11);
    } else if (c[1]) {
        P f13 = pmsub(f7, K28, f7);
        P f2 = m00(f7, f7);
        P f1 = psub(K28, K29);
        P f12 = pmsub(f7, K27, f13);
        P f10 = m11(f7, f13);
        P f11 = pnmsub(f7, f1, f12);
        P f9 = m11(f12, f11);
        r0 = padd(f2, f10); r1 = padd(f2, f9); r2 = m10(psub(f2, f9)); r3 = m10(psub(f2, f10));
    } else {
        r0 = r1 = r2 = r3 = m00(f7, f7);
    }
    o[0] = r0.a; o[1] = r0.b; o[2] = r1.a; o[3] = r1.b; o[4] = r2.a; o[5] = r2.b; o[6] = r3.a; o[7] = r3.b;
}

static inline u8 st_u8(float v) {                       /* psq_st u8, scale -3 */
    double x = trunc((double)v * 0.125);
    return (u8)(x <= 0.0 ? 0 : x >= 255.0 ? 255 : (int)x);
}

/* one 8x8 block (natural-order coefficients, scaled quant table) into a GX I8 tiled plane of width w at (bx, by) */
static void idct_block(const s16* coef, const float* q, u8* plane, u32 w, u32 bx, u32 by) {
    float ws[64];
    for (int i = 0; i < 8; i++) idct_rows(coef + 8 * i, q + 8 * i, ws + 8 * i);
    u8* t0 = plane + ((by * 2) * (w >> 3) + bx) * 32;    /* output rows 0-3 */
    u8* t1 = t0 + (w >> 3) * 32;                          /* rows 4-7 */
    for (int k = 0; k < 8; k += 2) {
#define R(r) ((P){ws[(r) * 8 + k], ws[(r) * 8 + k + 1]})
        P f9 = padd(R(0), R(4)), f3 = psub(R(0), R(4));
        f9 = padd(f9, K31);
        P f8 = padd(R(2), R(6)), f2 = psub(R(2), R(6));
        P f4 = padd(f9, f8);
        f3 = padd(f3, K31);
        f2 = pmsub(f2, K27, f8);
        P f12 = psub(f9, f8), f1 = padd(f3, f2), f13 = psub(f3, f2);
        P o3 = padd(R(5), R(3)), o9 = psub(R(5), R(3)), o2 = padd(R(1), R(7)), o11 = psub(R(1), R(7));
#undef R
        P o8 = padd(o2, o3), o10 = psub(o2, o3);
        o3 = padd(o9, o11);
        P y0 = padd(f4, o8);
        o3 = pmul(o3, K28);
        P y7 = psub(f4, o8);
        o9 = pmadd(o9, K30, o3);
        o9 = psub(o9, o8);
        o11 = pmsub(o11, K29, o3);
        P y1 = padd(f1, o9);
        o10 = pmsub(o10, K27, o9);
        P y6 = psub(f1, o9);
        P y2 = padd(f13, o10);
        o11 = padd(o11, o10);
        P y3 = psub(f12, o11), y4 = padd(f12, o11), y5 = psub(f13, o10);
        P ys[8] = {y0, y1, y2, y3, y4, y5, y6, y7};
        for (int y = 0; y < 8; y++) {
            u8* d = (y < 4 ? t0 : t1) + (y & 3) * 8 + k;
            d[0] = st_u8(ys[y].a);
            d[1] = st_u8(ys[y].b);
        }
    }
}

int thp_decode_frame(const u8* f, u32 maxlen, u8* outy, u8* outu, u8* outv, u32* pw, u32* ph) {
    if (maxlen < 4 || f[0] != 0xFF || f[1] != 0xD8) return 1;
    float q[4][64];                       /* natural order, scaled as the game does (fn 0x80155B3C) */
    Huff huff[2][4];
    bool have_q[4] = {0}, have_h[2][4] = {{0}};
    u32 w = 0, h = 0;
    u8 comp_q[3] = {0}, comp_samp[3] = {0}, td[3] = {0}, ta[3] = {0};
    u32 i = 2;
    const u8* entropy = NULL;
    while (i + 4 <= maxlen) {
        if (f[i] != 0xFF) return 2;
        u8 m = f[i + 1];
        u32 L = ((u32)f[i + 2] << 8) | f[i + 3];
        const u8* seg = f + i + 4;
        if (i + 2 + L > maxlen) return 3;
        if (m == 0xDB) {
            for (u32 k = 0; k + 65 <= L - 2; k += 65) {
                if (seg[k] >> 4) return 4;                        /* 16-bit tables: not in THP */
                u32 t = seg[k] & 3;
                for (int z = 0; z < 64; z++) {
                    int n = ZZ[z];
                    q[t][n] = (float)(((double)seg[k + 1 + z] * AAN[n >> 3]) * AAN[n & 7]);
                }
                have_q[t] = true;
            }
        } else if (m == 0xC0) {
            h = ((u32)seg[1] << 8) | seg[2];
            w = ((u32)seg[3] << 8) | seg[4];
            if (seg[0] != 8 || seg[5] != 3) return 5;
            for (int c = 0; c < 3; c++) { comp_samp[c] = seg[7 + 3 * c]; comp_q[c] = seg[8 + 3 * c] & 3; }
            if (comp_samp[0] != 0x22 || comp_samp[1] != 0x11 || comp_samp[2] != 0x11) return 6;
        } else if (m == 0xC4) {
            u32 k = 0;
            while (k + 17 <= L - 2) {
                u32 tc = seg[k] >> 4, th = seg[k] & 3, n = 0;
                for (int j = 0; j < 16; j++) n += seg[k + 1 + j];
                if (tc > 1 || !build_huff(&huff[tc][th], seg + k + 1, seg + k + 17, (int)n)) return 7;
                have_h[tc][th] = true;
                k += 17 + n;
            }
        } else if (m == 0xDA) {
            if (seg[0] != 3) return 8;
            for (int c = 0; c < 3; c++) { td[c] = seg[2 + 2 * c] >> 4; ta[c] = seg[2 + 2 * c] & 3; }
            entropy = f + i + 2 + L;
            break;
        } else if (m == 0xDD || (m >= 0xC1 && m <= 0xCF && m != 0xC4)) {
            return 9;                                             /* restart intervals, other frame types */
        }
        i += 2 + L;
    }
    if (!entropy || !w || !h || (w & 15) || (h & 15)) return 10;
    for (int c = 0; c < 3; c++)
        if (!have_q[comp_q[c]] || !have_h[0][td[c]] || !have_h[1][ta[c]]) return 11;
    *pw = w; *ph = h;
    Bits b = {entropy, f + maxlen, 0, 0};
    int pred[3] = {0, 0, 0};
    u32 cw = w / 2;
    for (u32 my = 0; my < h / 16; my++) {
        for (u32 mx = 0; mx < w / 16; mx++) {
            for (int c = 0; c < 3; c++) {
                for (int blk = 0; blk < (c == 0 ? 4 : 1); blk++) {
                    s16 coef[64];
                    memset(coef, 0, sizeof coef);
                    int t = decode_huff(&b, &huff[0][td[c]]);
                    if (t < 0 || t > 11) return 12;
                    pred[c] += extend(getbits(&b, t), t);
                    coef[0] = (s16)pred[c];
                    for (int k = 1; k < 64;) {
                        int rs = decode_huff(&b, &huff[1][ta[c]]);
                        if (rs < 0) return 13;
                        int r = rs >> 4, s = rs & 15;
                        if (!s) {
                            if (r != 15) break;
                            k += 16;
                            continue;
                        }
                        k += r;
                        if (k > 63) return 14;
                        coef[ZZ[k]] = (s16)extend(getbits(&b, s), s);
                        k++;
                    }
                    const float* qt = q[comp_q[c]];
                    if (c == 0) idct_block(coef, qt, outy, w, mx * 2 + (blk & 1), my * 2 + (blk >> 1));
                    else idct_block(coef, qt, c == 1 ? outu : outv, cw, mx, my);
                }
            }
        }
    }
    return 0;
}
