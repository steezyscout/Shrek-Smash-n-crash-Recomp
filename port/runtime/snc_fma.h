/* Fused multiply-add that gives the same bits on every PC (docs/AVX_PLAN.md, point 3).

     snc_fma64(a, c, b)     a * c + b, doubles, rounded once
     snc_fma32(a, c, b)     the same for floats
     snc_fmadd_ps(a, c, b)  the same for the 4 lanes of a __m128

   With FMA3 (__FMA__, the v3 build) they are plain macros for fma / fmaf / _mm_fmadd_ps: one instruction, the same
   code as before this header. Without it (the AVX level) they are the software versions below. Never libm's fma /
   fmaf there. Tested against the instruction with tools/fmatest.c.

   MXCSR: ppc_fpscr_control_updated (cpu.c) sets the guest thread's rounding mode from FPSCR[RN] (always nearest in
   this game) and FTZ + DAZ from FPSCR[NI] (set); the other threads run with the default. So every helper follows the
   thread's MXCSR as the instruction does: denormal inputs count as zero with DAZ, results that are tiny after
   rounding become a zero of their sign with FTZ, and the directed rounding modes work too.

   NaN results. One NaN input: that NaN, made quiet, as the instruction (also for inf * 0 + NaN). No NaN input but an
   invalid operation: the default NaN 0xFFF8... / 0xFFC0.... Two or more NaN inputs: the instruction returns the first
   of its SOURCE OPERANDS, and which value that is depends on the 132 / 213 / 231 form the compiler picks, so it is
   not defined in the C code either; here it is a NaN, any of the inputs' payloads.

   MXCSR exception flags: snc_fmadd_ps, see there. snc_fma64 / snc_fma32: not reproduced (nothing reads them). */
#ifndef SNC_FMA_H
#define SNC_FMA_H

#include <math.h>
#include <immintrin.h>

#ifdef __FMA__

#define snc_fma64 fma
#define snc_fma32 fmaf
#define snc_fmadd_ps _mm_fmadd_ps

#else /* ---- no FMA instruction ---- */

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif
/* The rare cases, one copy in the program: defined in cpu.c (SNC_FMA_IMPL), which everything links against.
   const (the scalar ones): they touch no memory, so a call does not make the generated code reload guest state.
   Not on snc_fmadd_ps_slow: its exception flags are wanted, it has to stay where it is. */
double snc_fma64_slow(double a, double c, double b) __attribute__((cold, noinline, const, nothrow));
float snc_fma32_slow(float a, float c, float b) __attribute__((cold, noinline, const, nothrow));
__m128 snc_fmadd_ps_slow(__m128 a, __m128 c, __m128 b) __attribute__((cold, noinline, nothrow));
#ifdef __cplusplus
}
#endif

/* a double in an xmm register, upper half undefined (no instruction) */
static inline __attribute__((always_inline, unused)) __m128i snc_fma_xmm(double v) {
    __m128d x = _mm_set_sd(v);
    return _mm_castpd_si128(__builtin_shufflevector(x, x, 0, -1));
}

/* a and c with their low 29 mantissa bits clear (every single held as a double): the product has at most 48 bits, so
   p = a * c is exact unless it over- or underflows, and p + b rounds once = the fused result, signed zeros, infinite
   or NaN b included. p is known not to have left the range when 2^-960 <= |p| < 2^1000 (then p + b is not denormal
   either: it is a multiple of 2^-1013; an overflow gives the largest double instead of infinity in the directed
   rounding modes, hence not "is finite"), or when a factor is zero. A NaN or infinite p fails the test. */
static inline __attribute__((always_inline, unused)) double snc_fma64(double a, double c, double b) {
    double p = a * c;
    if (__builtin_expect(_mm_testz_si128(_mm_or_si128(snc_fma_xmm(a), snc_fma_xmm(c)), _mm_set_epi64x(0, 0x1FFFFFFF)), 1)) {
        uint64_t u;
        memcpy(&u, &p, 8);
        if (__builtin_expect(((uint32_t)(u >> 52) & 0x7FFu) - 63u < 1960u, 1)) return p + b;    /* |p|'s exponent */
        if ((a == 0.0 || c == 0.0) && p == p) return p + b;
    }
    return snc_fma64_slow(a, c, b);
}

/* p = a * c is exact in a double (48 bits), s = p + b is rounded to 53 bits; (float)s is the fused result unless s
   lies exactly half way between two floats (then the part of the sum that s lost decides) or the result is below the
   normal floats (the half way points lie elsewhere): those, and NaNs, go to the exact version */
static inline __attribute__((always_inline, unused)) float snc_fma32(float a, float c, float b) {
    double s = (double)a * (double)c + (double)b;
    uint64_t u;
    memcpy(&u, &s, 8);
    if (__builtin_expect((u & 0x1FFFFFFFu) != 0x10000000u && (__builtin_fabs(s) >= 0x1p-126 || s == 0.0), 1)) return (float)s;
    return snc_fma32_slow(a, c, b);
}

/* The same in 4 lanes. hle.c and skin.c read the MXCSR flags invalid (IE), overflow (OE) and underflow (UE) after
   it: every flag the instruction raises is raised here too.
     IE: a signalling NaN raises it in the conversion to double, inf * 0 in the product, inf - inf in the sum.
     OE, UE: only the last conversion to float can raise them, from s (fast path: s rounds as the exact sum does, and
         is exact or inexact at float precision as it is) or from the exact sum rounded to odd (slow path), which
         keeps both the rounding and the inexactness; tininess is detected after rounding, FTZ included, by the same
         hardware rule.
   (Rounding to nearest only: in the directed modes UE can be missing next to 2^-126. hle.c does not run then, and
   the thread skin.c runs in is always in the default mode.)
   A flag the instruction does not raise can appear: IE for inf * 0 + a quiet NaN (seen in the test), OE / UE if the
   compiler converts s before it knows that a lane needs the slow path (not seen). This only sends a vertex to the
   generated code. PE and DE differ; nobody reads them.
   The empty asms keep the arithmetic between the caller's _mm_setcsr and _mm_getcsr. */
static inline __attribute__((always_inline, unused)) __m128 snc_fmadd_ps(__m128 a, __m128 c, __m128 b) {
    __m128 r;
    __asm__ volatile("" : "+x"(a));
    __m256d s = _mm256_add_pd(_mm256_mul_pd(_mm256_cvtps_pd(a), _mm256_cvtps_pd(c)), _mm256_cvtps_pd(b));
    __m256d m = _mm256_and_pd(s, _mm256_castsi256_pd(_mm256_set1_epi64x(0x7FFFFFFFFFFFFFFFll)));
    /* not (|s| >= 2^-126) and not s == 0: also NaN */
    __m256d tiny = _mm256_and_pd(_mm256_cmp_pd(m, _mm256_set1_pd(0x1p-126), _CMP_NGE_UQ),
                                 _mm256_cmp_pd(s, _mm256_setzero_pd(), _CMP_NEQ_UQ));
    __m128 lo = _mm_shuffle_ps(_mm_castpd_ps(_mm256_castpd256_pd128(s)), _mm_castpd_ps(_mm256_extractf128_pd(s, 1)), 0x88);
    __m128i tie = _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(lo), _mm_set1_epi32(0x1FFFFFFF)), _mm_set1_epi32(0x10000000));
    if (__builtin_expect((_mm256_movemask_pd(tiny) | _mm_movemask_ps(_mm_castsi128_ps(tie))) == 0, 1)) r = _mm256_cvtpd_ps(s);
    else r = snc_fmadd_ps_slow(a, c, b);
    __asm__ volatile("" : "+x"(r));
    return r;
}

#ifdef SNC_FMA_IMPL
/* ---- the exact versions (integers) ---- */
#define SNC_FMA_FTZ 0x8000u
#define SNC_FMA_DAZ 0x0040u
static inline uint64_t snc_fma_u(double v) { uint64_t u; memcpy(&u, &v, 8); return u; }
static inline double snc_fma_d(uint64_t u) { double v; memcpy(&v, &u, 8); return v; }

/* m >> sh rounded in the MXCSR rounding mode rc (0 nearest even, 1 down, 2 up, 3 to zero); bit 0 of m may stand for
   any smaller nonzero part. The callers' results fit in 64 bits. */
static uint64_t snc_fma_round(unsigned __int128 m, int sh, unsigned rc, int neg) {
    unsigned __int128 q, rem, half;
    if (sh <= 0) return (uint64_t)(m << -sh);
    if (sh > 127) { q = 0; rem = m != 0; half = 2; }                     /* m < 2^127: always below half */
    else { q = m >> sh; rem = m - (q << sh); half = (unsigned __int128)1 << (sh - 1); }
    if (rc == 0 ? (rem > half || (rem == half && (q & 1))) : rem && (rc == 1 ? neg : rc == 2 ? !neg : 0)) q++;
    return (uint64_t)q;
}
static inline int snc_fma_top(unsigned __int128 m) {                      /* highest set bit, m != 0 */
    uint64_t h = (uint64_t)(m >> 64);
    return h ? 127 - __builtin_clzll(h) : 63 - __builtin_clzll((uint64_t)m);
}
/* (-1)^neg * m * 2^e as a double, 0 < m < 2^127 */
static double snc_fma_pack(int neg, unsigned __int128 m, int e, unsigned csr) {
    unsigned rc = (csr >> 13) & 3u;
    uint64_t sign = (uint64_t)neg << 63;
    int E = snc_fma_top(m) + e;                                           /* 2^E <= value < 2^(E + 1) */
    uint64_t q = snc_fma_round(m, E - 52 - e, rc, neg);
    int tiny = E + (int)(q >> 53) < -1022;                                /* after rounding, exponent unbounded */
    if (tiny && (csr & SNC_FMA_FTZ)) return snc_fma_d(sign);
    if (E < -1022) return snc_fma_d(sign | snc_fma_round(m, -1074 - e, rc, neg));   /* may round up to 2^-1022 */
    if (q >> 53) { q >>= 1; E++; }
    if (E > 1023) return snc_fma_d(sign | (rc == 0 || rc == (neg ? 1u : 2u) ? 0x7FF0000000000000ull : 0x7FEFFFFFFFFFFFFFull));
    return snc_fma_d(sign | ((uint64_t)(E + 1022) << 52) + q);            /* + q: its top bit is the exponent's 1 */
}

double snc_fma64_slow(double a, double c, double b) {
    const uint64_t INF = 0x7FF0000000000000ull, QUIET = 0x0008000000000000ull, DEFNAN = 0xFFF8000000000000ull;
    unsigned csr = _mm_getcsr();
    uint64_t u[3] = {snc_fma_u(a), snc_fma_u(c), snc_fma_u(b)}, mag[3], man[3];
    int ex[3];
    for (int i = 0; i < 3; i++) {
        mag[i] = u[i] & 0x7FFFFFFFFFFFFFFFull;
        if (mag[i] > INF) return snc_fma_d(u[i] | QUIET);
    }
    for (int i = 0; i < 3; i++) {                                         /* value = man * 2^ex */
        int e = (int)(mag[i] >> 52);
        man[i] = mag[i] & 0x000FFFFFFFFFFFFFull;
        if (e) man[i] |= 0x0010000000000000ull;
        else if (csr & SNC_FMA_DAZ) mag[i] = man[i] = 0;
        ex[i] = (e ? e : 1) - 1075;
    }
    int ps = (int)((u[0] ^ u[1]) >> 63), bs = (int)(u[2] >> 63);
    if (mag[0] == INF || mag[1] == INF) {
        if (!mag[0] || !mag[1] || (mag[2] == INF && bs != ps)) return snc_fma_d(DEFNAN);
        return snc_fma_d((uint64_t)ps << 63 | INF);
    }
    if (mag[2] == INF) return snc_fma_d(u[2]);
    int zneg = ((csr >> 13) & 3u) == 1u;                                  /* sign of x - x: + except rounding down */
    unsigned __int128 p = (unsigned __int128)man[0] * man[1], q = man[2];
    if (!p) {
        if (!q) return snc_fma_d((uint64_t)(ps == bs ? ps : zneg) << 63);
        return snc_fma_pack(bs, q, ex[2], csr);
    }
    int pe = ex[0] + ex[1], qe = ex[2];
    if (!q) return snc_fma_pack(ps, p, pe, csr);
    /* both with their highest bit at 125: at least 20 clear bits below each */
    int k = 125 - snc_fma_top(p); p <<= k; pe -= k;
    k = 125 - snc_fma_top(q); q <<= k; qe -= k;
    if (qe > pe) {                                                        /* p: the one with the larger exponent */
        unsigned __int128 t = p; p = q; q = t;
        int i = pe; pe = qe; qe = i;
        i = ps; ps = bs; bs = i;
    }
    /* the smaller one shifted down, lost bits kept as a one in bit 0 (only when it is 2^20 times smaller or less:
       the difference then loses at most one leading bit, the lost part stays far below the rounding position) */
    int d = pe - qe;
    if (d > 126) q = 1;
    else if (d) { unsigned __int128 s = q >> d; q = s | ((s << d) != q); }
    if (ps == bs) return snc_fma_pack(ps, p + q, pe, csr);
    if (p == q) return snc_fma_d((uint64_t)zneg << 63);
    return p > q ? snc_fma_pack(ps, p - q, pe, csr) : snc_fma_pack(bs, q - p, pe, csr);
}

/* The sum rounded to odd (inexact: the neighbour with an odd last bit): 53 bits hold enough that the conversion to
   float then rounds as the exact sum would, denormal floats and the exception flags included. The TwoSum error is
   exact: singles and their products are nowhere near the ends of a double's range. */
static inline float snc_fma32_exact(float a, float c, float b) {
    double p = (double)a * (double)c, bd = (double)b, s = p + bd;
    if (s != s) {
        if (a == a && c == c && b != b) {                                 /* also inf * 0 + NaN */
            uint32_t n;                                                   /* ((float)(double)b is folded to b: not quiet) */
            memcpy(&n, &b, 4); n |= 0x00400000u; memcpy(&b, &n, 4);
            return b;
        }
        return (float)s;
    }
    if (__builtin_fabs(s) <= 0x1.fffffffffffffp+1023 && (_mm_getcsr() & 0x6000u) == 0) {   /* (directed: s is right) */
        double t = s - p, err = (p - (s - t)) + (bd - t);
        uint64_t u = snc_fma_u(s);
        if (err != 0.0 && !(u & 1)) s = snc_fma_d((err > 0.0) == (s > 0.0) ? u + 1 : u - 1);
    }
    return (float)s;
}
float snc_fma32_slow(float a, float c, float b) { return snc_fma32_exact(a, c, b); }
__m128 snc_fmadd_ps_slow(__m128 a, __m128 c, __m128 b) {
    float x[4], y[4], z[4];
    _mm_storeu_ps(x, a); _mm_storeu_ps(y, c); _mm_storeu_ps(z, b);
    for (int i = 0; i < 4; i++) {
        volatile float r = snc_fma32_exact(x[i], y[i], z[i]);             /* volatile: converted here, in the open */
        x[i] = r;
    }
    return _mm_loadu_ps(x);
}
#endif /* SNC_FMA_IMPL */
#endif /* __FMA__ */
#endif /* SNC_FMA_H */
