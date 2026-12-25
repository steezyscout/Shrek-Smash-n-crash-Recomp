/* CPU header for the generated code (DOLRECOMP_CPU_HEADER): DolRecomp's cpu.h plus inline fast paths for guest
   RAM loads / stores. Cached (0x80000000) and uncached (0xC0000000) RAM go straight to host memory, big-endian;
   everything else (hardware registers, locked cache, unmapped) and stores into the game's code range (so the
   runtime's code-write guard still sees them) take DolRecomp's out-of-line functions. The game uses no
   lwarx / stwcx., so stores need no reservation bookkeeping. */
#ifndef SNC_CPU_H
#define SNC_CPU_H

#include "cpu/cpu.h"
#include "registry.h"                /* runtime registries read by DOLRECOMP_PATCHES expressions */
#include <math.h>
#include <string.h>
#include <immintrin.h>
#include "snc_fma.h"                 /* snc_fma64: fma(), or the exact software version on a CPU without FMA */
/* finite test as one andpd + ucomisd (clang lowers __builtin_isfinite to integer exponent tests) */
#define snc_isfinite(x) (__builtin_fabs(x) <= 0x1.fffffffffffffp+1023)

/* ---- calls out of the generated code ----
   The generated functions take `CPUState* __restrict ctx`. If ctx itself is handed to a call, the compiler must
   assume every later call may change any guest register, and keeps reloading and re-storing them around every
   call -- including the rare slow paths of memory accesses and float ops, whose results merge back into the hot
   code. So each such call is wrapped: SNC_SYNC (an empty asm that reads and writes *ctx) before and after it
   forces exactly the needed stores and reloads, on that (cold) path only, and the callee gets the pointer through
   snc_opaque, so ctx does not escape and the hot paths keep guest state in host registers. A call that is not
   wrapped still gets the raw ctx: then the compiler is simply conservative again (correct, slower). */
#define SNC_SYNC(c) __asm__ volatile("" : "+m"(*(c)))
static inline __attribute__((always_inline)) CPUState* snc_opaque(CPUState* c) { __asm__("" : "+r"(c)); return c; }
#define SNC_OOL(F, c, ...) ({ SNC_SYNC(c); __auto_type snc_r_ = (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC(c); snc_r_; })
#define SNC_OOLV(F, c, ...) do { SNC_SYNC(c); (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC(c); } while (0)
#define SNC_OOLV0(F, c) do { SNC_SYNC(c); (F)(snc_opaque(c)); SNC_SYNC(c); } while (0)
/* the same, storing the guest instruction address in ctx->pc first: the generated code does not store pc per
   instruction (DolRecomp emitter: it keeps it in a local, snc_cia); only calls out of line need it there */
#define SNC_OOLP(cia, F, c, ...) ({ (c)->pc = (cia); SNC_OOL(F, c, __VA_ARGS__); })
#define SNC_OOLVP(cia, F, c, ...) do { (c)->pc = (cia); SNC_OOLV(F, c, __VA_ARGS__); } while (0)
#define SNC_OOLV0P(cia, F, c) do { (c)->pc = (cia); SNC_OOLV0(F, c); } while (0)
/* Narrow barriers for the frequent slow paths. A full SNC_SYNC tells the compiler that ALL of ctx may change,
   so after any memory or float slow path rejoins the hot code, every guest register is reloaded from ctx and
   values pass between instructions through memory. Most slow paths only touch part of the state:
   - memory / gather-pipe accesses (DolRecomp mem_*, the runtime's devices): pc and the "system" part: MSR to
     DSISR (exception entry) and everything from `exception` to the end of CPUState (exception cause, external
     access, reservation, locked cache tags, downcount ...) -- never GPRs, FPRs, LR, CTR, CR, XER, FPSCR, nor
     EAR / HID2 / the time base / SRs / GQRs (only mtspr, mtsr and the dispatcher change those; mfspr / mtspr
     keep the full barrier; checked: device code touches none of them);
   - float ops: in addition FPSCR, CR and the destination FPR (both halves); they read their source FPRs.
   So the guest registers not involved stay in host registers across the slow path's merge point. */
typedef struct { unsigned char b[__builtin_offsetof(CPUState, ear) - __builtin_offsetof(CPUState, msr)]; } SncExcState;
typedef struct { unsigned char b[sizeof(CPUState) - __builtin_offsetof(CPUState, exception)]; } SncSysState;
#define SNC_SYS(c) (*(SncSysState*)&(c)->exception)
#define SNC_EXC(c) (*(SncExcState*)&(c)->msr)
#define SNC_SYNC_SYS(c) __asm__ volatile("" : "+m"((c)->pc), "+m"(SNC_EXC(c)), "+m"(SNC_SYS(c)))
#define SNC_MEMCALL(cia, F, c, ...) ({ (c)->pc = (cia); SNC_SYNC_SYS(c); \
    __auto_type snc_r_ = (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_SYS(c); snc_r_; })
#define SNC_MEMCALLV(cia, F, c, ...) do { (c)->pc = (cia); SNC_SYNC_SYS(c); \
    (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_SYS(c); } while (0)
#define SNC_SYNC_FPSCR(c) __asm__ volatile("" : "+m"((c)->pc), "+m"(SNC_EXC(c)), "+m"(SNC_SYS(c)), "+m"((c)->fpscr), \
    "+m"((c)->cr))
#define SNC_FPSCRCALL(cia, F, c, ...) ({ (c)->pc = (cia); SNC_SYNC_FPSCR(c); \
    __auto_type snc_r_ = (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_FPSCR(c); snc_r_; })
#define SNC_FPSCRCALLV(cia, F, c, ...) do { (c)->pc = (cia); SNC_SYNC_FPSCR(c); \
    (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_FPSCR(c); } while (0)
/* lazy FPU switch (snc_fp_unavailable runs the OS handler nested): it loads the thread's FP context and returns
   with rfi, so every FPR, FPSCR, MSR and the system part may change -- but, as with any exception, the handler
   gives the interrupted code its GPRs, LR, CTR, CR and XER back unchanged */
typedef struct { unsigned char b[__builtin_offsetof(CPUState, pc) - __builtin_offsetof(CPUState, fpr)]; } SncFprState;
typedef struct { unsigned char b[sizeof(CPUState) - __builtin_offsetof(CPUState, fpscr)]; } SncFpscrOnState;
#define SNC_SYNC_FPU(c) __asm__ volatile("" : "+m"(*(SncFprState*)&(c)->fpr), "+m"((c)->pc), \
    "+m"(*(SncFpscrOnState*)&(c)->fpscr))
#define SNC_FPUCALL(cia, F, c, ...) ({ (c)->pc = (cia); SNC_SYNC_FPU(c); \
    __auto_type snc_r_ = (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_FPU(c); snc_r_; })
#define SNC_SYNC_FP(c, d, s1, s2, s3) __asm__ volatile("" \
    : "+m"((c)->pc), "+m"(SNC_EXC(c)), "+m"(SNC_SYS(c)), "+m"((c)->fpscr), "+m"((c)->cr), "+m"((c)->fpr[d]), \
      "+m"((c)->ps1[d]) \
    : "m"((c)->fpr[s1]), "m"((c)->ps1[s1]), "m"((c)->fpr[s2]), "m"((c)->ps1[s2]), "m"((c)->fpr[s3]), \
      "m"((c)->ps1[s3]))
#define SNC_FPCALL(cia, F, c, d, s1, s2, s3, ...) ({ (c)->pc = (cia); SNC_SYNC_FP(c, d, s1, s2, s3); \
    __auto_type snc_r_ = (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_FP(c, d, s1, s2, s3); snc_r_; })
#define SNC_FPCALLV(cia, F, c, d, s1, s2, s3, ...) do { (c)->pc = (cia); SNC_SYNC_FP(c, d, s1, s2, s3); \
    (F)(snc_opaque(c), __VA_ARGS__); SNC_SYNC_FP(c, d, s1, s2, s3); } while (0)
/* XER[SO] copied into every compare's CR field. Only overflow-enabled arithmetic (addo., subfo. ...) can set it,
   and main.dol has none (checked: 0 OE-form instructions; mtxer only restores saved contexts, mcrxr clears it),
   so it is always 0 here and compares skip the load. */
#define SNC_XER_SO(c) 0u
/* used by the DolRecomp emitter for direct chunk calls, indirect calls and hooks */
#define SNC_CALL_CHUNK(f) SNC_OOLV0(f, ctx)
#define SNC_CALL_HOOK(addr) SNC_OOLP((addr), snc_hook, ctx, addr)
extern u8 g_snc_hook_goto;           /* set by a hook: continue at ctx->pc in place (DolRecomp emitter) */

#define SNC_CODE_LO 0x00003100u        /* text sections (physical offsets) */
#define SNC_CODE_HI 0x002AA2A0u
#ifndef SNC_RAM_SIZE
#define SNC_RAM_SIZE 0x04000000u       /* guest RAM in host memory, 64 MB: game RAM (24 / 48 MB, machine.h) + registry RAM at 0x83000000 */
#endif
/* guest RAM lives at this fixed host address (guest.c maps it there): the fast paths address it as a constant
   plus offset, with no base pointer to load from ctx (and reload after every out-of-line call) and no null test */
#ifndef SNC_RAM_HOST
#define SNC_RAM_HOST 0x40000000ull
#endif
#define SNC_RAM ((u8*)SNC_RAM_HOST)

/* Memory fast paths. Cached RAM (0x80000000) first: one unsigned compare against a constant size. Then the locked
   cache (0xE0000000, 16 KB: RenderWare skinning and the THP movie decoder work in it). The uncached mirror
   (0xC0000000), hardware and everything else take DolRecomp's out-of-line functions (which handle the mirror).
   With SNC_CODE_GUARD=1, stores into the game's code range also go out of line, where guest.c's code-write guard
   logs them (a diagnostic: the bytes stored are the same either way). Off by default: one range check per store. */
#ifndef SNC_CODE_GUARD
#define SNC_CODE_GUARD 0
#endif
#ifndef SNC_LC_BASE
#define SNC_LC_BASE 0xE0000000u
#define SNC_LC_SIZE 0x4000u
#endif
extern u8 g_snc_lc[];                          /* guest.c */
static inline __attribute__((always_inline)) bool snc_ram_ok(u32 a, u32 n, u32* o) {
    *o = a - 0x80000000u;
    return *o <= SNC_RAM_SIZE - n;
}
static inline __attribute__((always_inline)) bool snc_ram_wok(u32 a, u32 n, u32* o) {
    *o = a - 0x80000000u;
    return *o <= SNC_RAM_SIZE - n &&
           (!SNC_CODE_GUARD || *o + n - 1u - SNC_CODE_LO >= SNC_CODE_HI - SNC_CODE_LO + n - 1u);
}
static inline __attribute__((always_inline)) bool snc_lc_ok(u32 a, u32 n, u32* o) {
    *o = a - SNC_LC_BASE;
    return *o <= SNC_LC_SIZE - n;
}
/* host pointer for an n-byte access (RAM or locked cache), NULL otherwise */
static inline __attribute__((always_inline)) u8* snc_ram_ptr(CPUState* c, u32 a, u32 n) {
    u32 o;
    if (snc_ram_ok(a, n, &o)) return SNC_RAM + o;
    if (snc_lc_ok(a, n, &o)) return g_snc_lc + o;
    return NULL;
}
static inline __attribute__((always_inline)) u8* snc_ram_wptr(CPUState* c, u32 a, u32 n) {
    u32 o;
    if (snc_ram_wok(a, n, &o)) return SNC_RAM + o;
    if (snc_lc_ok(a, n, &o)) return g_snc_lc + o;
    return NULL;
}

static inline __attribute__((always_inline)) u32 snc_read32(CPUState* c, u32 a, u32 cia) {
    u32 o, v;
    if (snc_ram_ok(a, 4, &o)) { memcpy(&v, SNC_RAM + o, 4); return __builtin_bswap32(v); }
    if (snc_lc_ok(a, 4, &o)) { memcpy(&v, g_snc_lc + o, 4); return __builtin_bswap32(v); }
    return SNC_MEMCALL(cia, mem_read32, c, a);
}
static inline __attribute__((always_inline)) u16 snc_read16(CPUState* c, u32 a, u32 cia) {
    u32 o;
    u16 v;
    if (snc_ram_ok(a, 2, &o)) { memcpy(&v, SNC_RAM + o, 2); return __builtin_bswap16(v); }
    if (snc_lc_ok(a, 2, &o)) { memcpy(&v, g_snc_lc + o, 2); return __builtin_bswap16(v); }
    return SNC_MEMCALL(cia, mem_read16, c, a);
}
static inline __attribute__((always_inline)) u8 snc_read8(CPUState* c, u32 a, u32 cia) {
    u32 o;
    if (snc_ram_ok(a, 1, &o)) return SNC_RAM[o];
    if (snc_lc_ok(a, 1, &o)) return g_snc_lc[o];
    return SNC_MEMCALL(cia, mem_read8, c, a);
}
static inline __attribute__((always_inline)) u64 snc_read64(CPUState* c, u32 a, u32 cia) {
    u32 o;
    u64 v;
    if (snc_ram_ok(a, 8, &o)) { memcpy(&v, SNC_RAM + o, 8); return __builtin_bswap64(v); }
    if (snc_lc_ok(a, 8, &o)) { memcpy(&v, g_snc_lc + o, 8); return __builtin_bswap64(v); }
    return SNC_MEMCALL(cia, mem_read64, c, a);
}
/* takes the CPU state so the compiler knows it may change it (a GX interrupt ends the block early): the generated
   functions declare ctx __restrict, so calls that do not receive ctx are assumed to leave it alone */
void snc_gx_gather32(CPUState* c, u32 v);
void snc_gx_gather16(CPUState* c, u32 v);
void snc_gx_gather8(CPUState* c, u32 v);
/* GX write-gather pipe (0xCC008000): bytes collect in a 32-byte buffer (gx.c). A write that leaves the block
   incomplete is appended inline; the one that completes it calls out (the burst feeds the command processor and
   may raise an interrupt). */
extern u8 g_snc_gather[64];
extern u32 g_snc_ngather;
extern int g_snc_qfast;                 /* machine.c: quantized FIFO stores inline (SNC_QFAST=0: out of line, tests) */
#define SNC_IS_WGPIPE(a) (((a) & 0xFFFFF000u) == 0xCC008000u)
static inline __attribute__((always_inline)) bool snc_gp_append(const void* be, u32 n) {
    u32 k = g_snc_ngather;
    if (k + n >= 32u) return false;
    memcpy(g_snc_gather + k, be, n);
    g_snc_ngather = k + n;
    return true;
}
static inline __attribute__((always_inline)) void snc_write32(CPUState* c, u32 a, u32 v, u32 cia) {
    u32 o;
    if (snc_ram_wok(a, 4, &o)) { v = __builtin_bswap32(v); memcpy(SNC_RAM + o, &v, 4); return; }
    if (snc_lc_ok(a, 4, &o)) { v = __builtin_bswap32(v); memcpy(g_snc_lc + o, &v, 4); return; }
    if (SNC_IS_WGPIPE(a)) {
        u32 be = __builtin_bswap32(v);
        if (!snc_gp_append(&be, 4)) SNC_MEMCALLV(cia, snc_gx_gather32, c, v);
        return;
    }
    SNC_MEMCALLV(cia, mem_write32, c, a, v);
}
static inline __attribute__((always_inline)) void snc_write16(CPUState* c, u32 a, u16 v, u32 cia) {
    u32 o;
    if (snc_ram_wok(a, 2, &o)) { v = __builtin_bswap16(v); memcpy(SNC_RAM + o, &v, 2); return; }
    if (snc_lc_ok(a, 2, &o)) { v = __builtin_bswap16(v); memcpy(g_snc_lc + o, &v, 2); return; }
    if (SNC_IS_WGPIPE(a)) {
        u16 be = __builtin_bswap16(v);
        if (!snc_gp_append(&be, 2)) SNC_MEMCALLV(cia, snc_gx_gather16, c, v);
        return;
    }
    SNC_MEMCALLV(cia, mem_write16, c, a, v);
}
static inline __attribute__((always_inline)) void snc_write8(CPUState* c, u32 a, u8 v, u32 cia) {
    u32 o;
    if (snc_ram_wok(a, 1, &o)) { SNC_RAM[o] = v; return; }
    if (snc_lc_ok(a, 1, &o)) { g_snc_lc[o] = v; return; }
    if (SNC_IS_WGPIPE(a)) {
        if (!snc_gp_append(&v, 1)) SNC_MEMCALLV(cia, snc_gx_gather8, c, v);
        return;
    }
    SNC_MEMCALLV(cia, mem_write8, c, a, v);
}
static inline __attribute__((always_inline)) void snc_write64(CPUState* c, u32 a, u64 v, u32 cia) {
    u32 o;
    if (snc_ram_wok(a, 8, &o)) { v = __builtin_bswap64(v); memcpy(SNC_RAM + o, &v, 8); return; }
    if (snc_lc_ok(a, 8, &o)) { v = __builtin_bswap64(v); memcpy(g_snc_lc + o, &v, 8); return; }
    SNC_MEMCALLV(cia, mem_write64, c, a, v);
}

/* ---- paired-single loads / stores (psq_l / psq_st), inline for RAM and the locked cache ----
   Same values as DolRecomp: type 0 (float): normal numbers and zero widen exactly (others out of line); types
   4..7 (u8, u16, s8, s16) load as (f32)(int * 2^-scale) and store trunc(value * 2^scale) clamped -- multiplying
   by an exact power of two gives exactly DolRecomp's ldexp. Misaligned float access, other addresses and disabled
   paired singles go out of line. */
/* FAST FLOAT (CMake SNC_FASTFLOAT, user 2026-11-23: "it's fine if the ram isn't identical to dolphin version. The
   physics should act the same"): the checks that keep PowerPC results exact in rare cases are left out -- NaN
   results follow x86 rules, denormals flush (the game runs with FPSCR[NI]: host FTZ / DAZ), no force-25-bit
   rounding of double multipliers, no single-fma double-rounding fix, single stores round instead of truncating
   doubles, single loads widen without the denormal / NaN path. Deterministic between PCs; compares keep their
   NaN test (a compare's result must be right). Checked with trial/tools_local/physcheck.sh (per-tick kart state). */
#ifdef SNC_FASTFLOAT
#define SNC_FF 1
#else
#define SNC_FF 0
#endif
static inline __attribute__((always_inline)) bool snc_f32_plain(u32 b) {
    if (SNC_FF) return true;
    u32 e = (b >> 23) & 0xFF;
    return (e != 0 && e != 255) || (b & 0x7FFFFFFFu) == 0;
}
/* both low lanes normal or zero (no denormal, infinity or NaN), as snc_f32_plain on each */
static inline __attribute__((always_inline)) bool snc_f32x2_plain(__m128i x) {
    if (SNC_FF) return true;
    const __m128i z = _mm_setzero_si128(), em = _mm_set1_epi32(0x7F800000);
    __m128i e = _mm_and_si128(x, em);
    __m128i nonzero = _mm_xor_si128(_mm_cmpeq_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7FFFFFFF)), z),
                                    _mm_set1_epi32(-1));
    __m128i bad = _mm_or_si128(_mm_cmpeq_epi32(e, em), _mm_and_si128(_mm_cmpeq_epi32(e, z), nonzero));
    return (_mm_movemask_ps(_mm_castsi128_ps(bad)) & 3) == 0;
}
static inline __attribute__((always_inline)) f64 snc_pow2(s32 k) {      /* exact 2^k, |k| <= 64 */
    u64 b = (u64)(1023 + k) << 52;
    f64 v;
    memcpy(&v, &b, 8);
    return v;
}
static inline __attribute__((always_inline)) s32 snc_gqr_scale(u32 v) { return (s32)((v & 0x3Fu) << 26) >> 26; }
static inline __attribute__((always_inline)) f64 snc_dequant(const u8* p, u32 type, f64 mul) {
    s32 i;
    switch (type) {
    case 4: i = p[0]; break;
    case 5: i = (p[0] << 8) | p[1]; break;
    case 6: i = (s8)p[0]; break;
    default: i = (s16)((p[0] << 8) | p[1]); break;
    }
    return (f64)(f32)((f64)i * mul);
}
static inline __attribute__((always_inline)) void snc_quant(u8* p, u32 type, f64 v, f64 mul) {
    static const s32 lo[8] = {0, 0, 0, 0, 0, 0, -128, -32768}, hi[8] = {0, 0, 0, 0, 255, 65535, 127, 32767};
    s32 q;
    if (__builtin_isnan(v)) q = hi[type];
    else if ((__builtin_fabs(v) == __builtin_inf())) q = v < 0.0 ? lo[type] : hi[type];
    else {
        f64 x = trunc(v * mul);
        q = x <= (f64)lo[type] ? lo[type] : x >= (f64)hi[type] ? hi[type] : (s32)x;
    }
    if (type == 4 || type == 6) p[0] = (u8)q;
    else { p[0] = (u8)(q >> 8); p[1] = (u8)q; }
}
static inline __attribute__((always_inline)) bool snc_psq_load(CPUState* c, u8 frD, u32 ea, bool w, u8 gi, bool indexed, u32 cia) {
    u32 gqr = c->gqr[gi & 7u], type = (gqr >> 16) & 7u;
    if ((c->hid2 & PPC_HID2_PSE) && (indexed || (c->hid2 & PPC_HID2_LSQE))) {
        if (type == 0 && !(ea & 3u)) {
            u8* p = snc_ram_ptr(c, ea, w ? 4 : 8);
            if (p && !w) {                              /* pair: both halves checked at once */
                __m128i x = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)p),
                                             _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 8, 9, 10, 11, 12, 13, 14, 15));
                if (snc_f32x2_plain(x)) {
                    __m128d d = _mm_cvtps_pd(_mm_castsi128_ps(x));
                    c->fpr[frD] = _mm_cvtsd_f64(d);
                    c->ps1[frD] = _mm_cvtsd_f64(_mm_unpackhi_pd(d, d));
                    return true;
                }
            } else if (p) {
                u32 b0;
                memcpy(&b0, p, 4); b0 = __builtin_bswap32(b0);
                if (snc_f32_plain(b0)) {
                    f32 f;
                    memcpy(&f, &b0, 4); c->fpr[frD] = (f64)f;
                    c->ps1[frD] = 1.0;
                    return true;
                }
            }
        } else if (type >= 4) {
            u32 size = (type & 1) ? 2 : 1;
            u8* p = snc_ram_ptr(c, ea, w ? size : 2 * size);
            if (p) {
                f64 mul = snc_pow2(-snc_gqr_scale(gqr >> 24));
                f64 v0 = snc_dequant(p, type, mul);
                c->ps1[frD] = w ? 1.0 : snc_dequant(p + size, type, mul);
                c->fpr[frD] = v0;
                return true;
            }
        }
    }
    return SNC_FPCALL(cia, ppc_psq_load, c, frD, frD, frD, frD, frD, ea, w, gi, indexed, cia);
}
static inline __attribute__((always_inline)) u32 snc_f32_store_bits(f64 v) {
    f32 f = (f32)v;
    u32 b;
    memcpy(&b, &f, 4);
    return ((b & 0x7F800000u) == 0 && (b & 0x007FFFFFu) != 0) ? 0u : b;      /* denormal -> 0 (as DolRecomp) */
}
static inline __attribute__((always_inline)) bool snc_psq_store(CPUState* c, u8 frS, u32 ea, bool w, u8 gi, bool indexed, u32 cia) {
    u32 gqr = c->gqr[gi & 7u], type = gqr & 7u;
    if ((c->hid2 & PPC_HID2_PSE) && (indexed || (c->hid2 & PPC_HID2_LSQE))) {
        if (type == 0 && !(ea & 3u)) {
            u8* p = snc_ram_wptr(c, ea, w ? 4 : 8);
            if (p) {
                u32 b0 = __builtin_bswap32(snc_f32_store_bits(c->fpr[frS]));
                memcpy(p, &b0, 4);
                if (!w) { u32 b1 = __builtin_bswap32(snc_f32_store_bits(c->ps1[frS])); memcpy(p + 4, &b1, 4); }
                return true;
            }
            if (SNC_IS_WGPIPE(ea) && g_snc_ngather + (w ? 4u : 8u) < 32u) {   /* vertex data into the GX FIFO */
                u32 b[2] = {__builtin_bswap32(snc_f32_store_bits(c->fpr[frS])),
                            __builtin_bswap32(snc_f32_store_bits(c->ps1[frS]))};
                snc_gp_append(b, w ? 4u : 8u);
                return true;
            }
        } else if (type >= 4) {
            u32 size = (type & 1) ? 2 : 1;
            u8* p = snc_ram_wptr(c, ea, w ? size : 2 * size);
            if (p) {
                f64 mul = snc_pow2(snc_gqr_scale(gqr >> 8));
                snc_quant(p, type, c->fpr[frS], mul);
                if (!w) snc_quant(p + size, type, c->ps1[frS], mul);
                return true;
            }
            /* quantized vertex data into the GX FIFO (RenderWare's PTank particle quads write positions / UVs this
               way, 2026-11-23): the same bytes the out-of-line path writes, appended inline */
            if (g_snc_qfast && SNC_IS_WGPIPE(ea) && g_snc_ngather + (w ? size : 2 * size) < 32u) {
                u8 q[4];
                f64 mul = snc_pow2(snc_gqr_scale(gqr >> 8));
                snc_quant(q, type, c->fpr[frS], mul);
                if (!w) snc_quant(q + size, type, c->ps1[frS], mul);
                snc_gp_append(q, w ? size : 2 * size);
                return true;
            }
        }
    }
    return SNC_FPCALL(cia, ppc_psq_store, c, frS, frS, frS, frS, frS, ea, w, gi, indexed, cia);
}
#define ppc_psq_load_inline(c, d, ea, w, g, ix, cia) snc_psq_load((c), (d), (ea), (w), (g), (ix), (cia))
#define ppc_psq_store_inline(c, s, ea, w, g, ix, cia) snc_psq_store((c), (s), (ea), (w), (g), (ix), (cia))

/* ---- floating point fast paths ----
   DolRecomp's helpers compute each result and then keep FPSCR's status bits (XX / FI / FR sticky inexact bits,
   FPRF result class) up to date. The game never reads those: FPSCR is only read by the OS context switch (saved
   and restored as a whole) and by the FP exception handler, and FP exceptions are disabled. So for the ordinary
   case (no NaN / infinity involved, no denormal multiplier, non-IEEE mode off) these compute the same VALUES
   inline, with the same operations in the same order, and skip the status bits; everything else falls back to
   DolRecomp. The game is built with hardware FMA (-mfma, -ffp-contract=off), so fma() is one instruction with
   the same correctly rounded result as the library's. Checked with tools/floattest.py against Dolphin. */
#include <math.h>
#define SNC_NI 0x00000004u
/* (only when generated.h includes this header: its own conversions come after it; a runtime file that included
   generated.h first already has them) */
#if SNC_FF && !defined(DOLRECOMP_C_LOOP_CYCLE_BUDGET)
#define SNC_F32_CONV 1
static inline __attribute__((always_inline, unused)) f64 dolrecomp_f32_from_bits(u32 bits) { f32 f; memcpy(&f, &bits, 4); return (f64)f; }
static inline __attribute__((always_inline, unused)) u32 dolrecomp_f32_to_bits(f64 v) { f32 f = (f32)v; u32 b; memcpy(&b, &f, 4); return b; }
#endif
static inline __attribute__((always_inline)) u64 snc_bits(f64 v) { u64 b; memcpy(&b, &v, 8); return b; }
static inline __attribute__((always_inline)) f64 snc_val(u64 b) { f64 v; memcpy(&v, &b, 8); return v; }
/* NaN / infinity tests use the compiler builtins (one ucomisd; MinGW's isnan macro is integer bit tests).
   force_25_bit for a value whose exponent is not 0 (normal / inf / NaN) or zero; returns false for denormals */
static inline __attribute__((always_inline)) bool snc_f25(f64 v, f64* out) {
    if (SNC_FF) { *out = v; return true; }
    if (__builtin_expect(__builtin_fabs(v) < 0x1p-1022, 0) && v != 0.0) return false;     /* denormal */
    /* (b & ~(2^27 - 1)) + (b & 2^27), done in an SSE register (no round trip through a general register) */
    __m128i x = _mm_castpd_si128(_mm_set_sd(v));
    __m128i r = _mm_add_epi64(_mm_and_si128(x, _mm_set1_epi64x((long long)0xFFFFFFFFF8000000ull)),
                              _mm_and_si128(x, _mm_set1_epi64x(0x08000000ll)));
    *out = _mm_cvtsd_f64(_mm_castsi128_pd(r));
    return true;
}
static inline __attribute__((always_inline)) f64 snc_fma_tie(f64 a, f64 c, f64 addend, f64 result) {
    u64 bits = snc_bits(result);
    if ((bits & 0x000000001FFFFFFFull) != 0x0000000010000000ull) return result;
    f64 a_prime = addend - result;
    f64 b_prime = result + a_prime;
    f64 error = snc_fma64(a, c, a_prime) + (addend - b_prime);
    if (error == 0.0) return result;
    return snc_val((error > 0.0) == (result > 0.0) ? bits + 1 : bits - 1);
}
/* single_fma_value with the multiplier already rounded to 25 bits */
static inline __attribute__((always_inline)) f64 snc_sfma(const CPUState* c, f64 a, f64 rc, f64 addend) {
    f64 r = snc_fma64(a, rc, addend);
    if (!SNC_FF && (c->fpscr & 3u) == 0) r = snc_fma_tie(a, rc, addend, r);
    return r;
}

/* DolRecomp's force_single for a finite value, as a double: in non-IEEE mode (FPSCR NI) magnitudes below 2^-126
   become a zero of the same sign; otherwise round to single */
static inline __attribute__((always_inline)) f64 snc_force_single(const CPUState* c, f64 r) {
    /* |r| < 2^-126 is the same test as DolRecomp's (bits & ~sign) < 0x3810000000000000 for every non-NaN r */
    if (!SNC_FF && (c->fpscr & SNC_NI) && __builtin_fabs(r) < 0x1p-126)
        return __builtin_copysign(0.0, r);
    return (f64)(f32)r;
}

/* fadds / fsubs / fmuls / fdivs: binary_single. SNC_BIN_OK: which results the inline path keeps. fadds / fsubs /
   fmuls keep infinities too (cpu.c binary_single writes force_single(inf) = inf for them, only status bits differ;
   NaN results take the slow path for the PowerPC NaN rules); fdivs sends infinities out of line (a division by
   zero honours FPSCR[ZE] there). */
#define SNC_BIN_OK(r) (SNC_FF || !__builtin_isnan(r))
#define SNC_BIN_SINGLE(name, expr, slow)                                                    \
    static inline __attribute__((always_inline)) void name(CPUState* c, u8 d, u8 a, u8 b, u32 cia) {  \
        f64 x = c->fpr[a], y = c->fpr[b];                                                    \
        f64 yy;                                                                              \
        if (SNC_BIN_PREP(y, yy)) {                                                           \
            f64 r = (expr);                                                                  \
            if (SNC_BIN_OK(r)) {                                                             \
                f64 s = snc_force_single(c, r);                                              \
                c->fpr[d] = s; c->ps1[d] = s;                                                \
                return;                                                                      \
            }                                                                                \
        }                                                                                    \
        SNC_FPCALLV(cia, slow, c, d, a, b, b, d, a, b);                                                                \
    }
#define SNC_BIN_PREP(y, yy) ((yy) = (y), true)
SNC_BIN_SINGLE(snc_fadds, x + yy, ppc_fadds)
SNC_BIN_SINGLE(snc_fsubs, x - yy, ppc_fsubs)
#undef SNC_BIN_OK
#define SNC_BIN_OK(r) (SNC_FF || snc_isfinite(r))
SNC_BIN_SINGLE(snc_fdivs, x / yy, ppc_fdivs)
#undef SNC_BIN_OK
#define SNC_BIN_OK(r) (SNC_FF || !__builtin_isnan(r))
#undef SNC_BIN_PREP
#define SNC_BIN_PREP(y, yy) snc_f25((y), &(yy))
SNC_BIN_SINGLE(snc_fmuls, x * yy, ppc_fmuls)
#undef SNC_BIN_PREP
/* F1 float typing (DolRecomp emitter ft_*): the multiplier is known to be a single, so force-25-bit rounding is the
   identity for it (its low 29 mantissa bits are clear; also for infinities and NaNs): skipped. Same values. */
#define SNC_BIN_PREP(y, yy) ((yy) = (y), true)
SNC_BIN_SINGLE(snc_fmuls_t, x * yy, ppc_fmuls)
#undef SNC_BIN_PREP

/* fadd / fsub / fmul / fdiv: binary_double (writes only ps0) */
#define SNC_BIN_DOUBLE(name, op, slow)                                                       \
    static inline __attribute__((always_inline)) void name(CPUState* c, u8 d, u8 a, u8 b, u32 cia) {  \
        f64 r = c->fpr[a] op c->fpr[b];                                                      \
        /* non-IEEE mode only changes double denormals (to zero): those take the slow path */  \
        if (SNC_FF || (snc_isfinite(r) && (!(c->fpscr & SNC_NI) || (snc_bits(r) & 0x7FF0000000000000ull) || r == 0))) { \
            c->fpr[d] = r;                                                                   \
            return;                                                                          \
        }                                                                                    \
        SNC_FPCALLV(cia, slow, c, d, a, b, b, d, a, b);                                                                \
    }
SNC_BIN_DOUBLE(snc_fadd, +, ppc_fadd)
SNC_BIN_DOUBLE(snc_fsub, -, ppc_fsub)
SNC_BIN_DOUBLE(snc_fmul, *, ppc_fmul)
SNC_BIN_DOUBLE(snc_fdiv, /, ppc_fdiv)

/* fmadd(s) family: ppc_fma */
static inline __attribute__((always_inline)) bool snc_fma(CPUState* c, f64 a, f64 cc, f64 b, bool single, bool subtract,
                                                          bool negative, f64* out, u32 cia) {
    /* no finite test of the inputs: cpu.c ppc_fma computes every non-NaN result as below (infinities only change
       FPSCR bits there); NaN results take its PowerPC NaN rules */
    f64 addend = subtract ? -b : b;
    f64 r;
    if (!single) r = snc_fma64(a, cc, addend);
    else {
        f64 rc;
        if (!snc_f25(cc, &rc)) return SNC_FPSCRCALL(cia, ppc_fma, c, a, cc, b, single, subtract, negative, out);
        r = (f64)(f32)snc_sfma(c, a, rc, addend);
    }
    if (SNC_FF || !__builtin_isnan(r)) {
        if (negative) r = -r;
        *out = r;
        return true;
    }
    return SNC_FPSCRCALL(cia, ppc_fma, c, a, cc, b, single, subtract, negative, out);
}

/* fmadds family with a multiplier known to be a single (F1): snc_fma without its force-25-bit step */
static inline __attribute__((always_inline)) bool snc_fma_t(CPUState* c, f64 a, f64 cc, f64 b, bool single, bool subtract,
                                                            bool negative, f64* out, u32 cia) {
    f64 addend = subtract ? -b : b;
    f64 r = single ? (f64)(f32)snc_sfma(c, a, cc, addend) : snc_fma64(a, cc, addend);
    if (SNC_FF || !__builtin_isnan(r)) {
        if (negative) r = -r;
        *out = r;
        return true;
    }
    return SNC_FPSCRCALL(cia, ppc_fma, c, a, cc, b, single, subtract, negative, out);
}

/* fcmpu / fcmpo: same CR field and FPSCR FPCC as DolRecomp for ordered operands */
static inline __attribute__((always_inline)) void snc_fcmp(CPUState* c, u8 crfd, f64 a, f64 b, bool ordered, u32 cia) {
    if (__builtin_isnan(a) || __builtin_isnan(b)) { SNC_FPSCRCALLV(cia, ppc_fcmp, c, crfd, a, b, ordered); return; }
    u32 cmp = a < b ? 8u : a > b ? 4u : 2u;
    c->fpscr = (c->fpscr & ~(0xFu << 12)) | (cmp << 12);
    u32 sh = 4u * (7u - crfd);
    c->cr = (c->cr & ~(0xFu << sh)) | (cmp << sh);
}

/* ps_madds0 / ps_madds1 / ps_muls0 / ps_muls1 */
static inline __attribute__((always_inline)) void snc_ps_madds(CPUState* c, u8 d, u8 a, u8 cc, u8 b, int slot, u32 cia) {
    f64 m = slot ? c->ps1[cc] : c->fpr[cc], rm;
    if (snc_f25(m, &rm)) {
        f64 r0 = snc_sfma(c, c->fpr[a], rm, c->fpr[b]);
        f64 r1 = snc_sfma(c, c->ps1[a], rm, c->ps1[b]);
        if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    }
    if (slot) SNC_FPCALLV(cia, ppc_ps_madds1, c, d, a, cc, b, d, a, cc, b);
    else SNC_FPCALLV(cia, ppc_ps_madds0, c, d, a, cc, b, d, a, cc, b);
}
static inline __attribute__((always_inline)) void snc_ps_muls(CPUState* c, u8 d, u8 a, u8 cc, int slot, u32 cia) {
    f64 m = slot ? c->ps1[cc] : c->fpr[cc], rm;
    if (snc_f25(m, &rm)) {
        f64 r0 = c->fpr[a] * rm, r1 = c->ps1[a] * rm;
        if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    }
    if (slot) SNC_FPCALLV(cia, ppc_ps_muls1, c, d, a, cc, cc, d, a, cc);
    else SNC_FPCALLV(cia, ppc_ps_muls0, c, d, a, cc, cc, d, a, cc);
}

/* paired-single multiplies with the multiplier half known to be a single (F1): no force-25-bit step */
static inline __attribute__((always_inline)) void snc_ps_madds_t(CPUState* c, u8 d, u8 a, u8 cc, u8 b, int slot, u32 cia) {
    f64 rm = slot ? c->ps1[cc] : c->fpr[cc];
    f64 r0 = snc_sfma(c, c->fpr[a], rm, c->fpr[b]);
    f64 r1 = snc_sfma(c, c->ps1[a], rm, c->ps1[b]);
    if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    if (slot) SNC_FPCALLV(cia, ppc_ps_madds1, c, d, a, cc, b, d, a, cc, b);
    else SNC_FPCALLV(cia, ppc_ps_madds0, c, d, a, cc, b, d, a, cc, b);
}
static inline __attribute__((always_inline)) void snc_ps_muls_t(CPUState* c, u8 d, u8 a, u8 cc, int slot, u32 cia) {
    f64 rm = slot ? c->ps1[cc] : c->fpr[cc];
    f64 r0 = c->fpr[a] * rm, r1 = c->ps1[a] * rm;
    if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    if (slot) SNC_FPCALLV(cia, ppc_ps_muls1, c, d, a, cc, cc, d, a, cc);
    else SNC_FPCALLV(cia, ppc_ps_muls0, c, d, a, cc, cc, d, a, cc);
}

#define ppc_fadds(c, d, a, b) snc_fadds((c), (d), (a), (b), snc_cia)
#define ppc_fsubs(c, d, a, b) snc_fsubs((c), (d), (a), (b), snc_cia)
#define ppc_fmuls(c, d, a, b) snc_fmuls((c), (d), (a), (b), snc_cia)
#define ppc_fdivs(c, d, a, b) snc_fdivs((c), (d), (a), (b), snc_cia)
#define ppc_fadd(c, d, a, b) snc_fadd((c), (d), (a), (b), snc_cia)
#define ppc_fsub(c, d, a, b) snc_fsub((c), (d), (a), (b), snc_cia)
#define ppc_fmul(c, d, a, b) snc_fmul((c), (d), (a), (b), snc_cia)
#define ppc_fdiv(c, d, a, b) snc_fdiv((c), (d), (a), (b), snc_cia)
#define ppc_fma(c, a, cc, b, s, sub, neg, out) snc_fma((c), (a), (cc), (b), (s), (sub), (neg), (out), snc_cia)
#define ppc_fcmp(c, f, a, b, o) snc_fcmp((c), (f), (a), (b), (o), snc_cia)
#define ppc_ps_madds0(c, d, a, cc, b) snc_ps_madds((c), (d), (a), (cc), (b), 0, snc_cia)
#define ppc_ps_madds1(c, d, a, cc, b) snc_ps_madds((c), (d), (a), (cc), (b), 1, snc_cia)
#define ppc_ps_muls0(c, d, a, cc) snc_ps_muls((c), (d), (a), (cc), 0, snc_cia)
#define ppc_ps_muls1(c, d, a, cc) snc_ps_muls((c), (d), (a), (cc), 1, snc_cia)
#define ppc_fmuls_t(c, d, a, b) snc_fmuls_t((c), (d), (a), (b), snc_cia)
#define ppc_fma_t(c, a, cc, b, s, sub, neg, out) snc_fma_t((c), (a), (cc), (b), (s), (sub), (neg), (out), snc_cia)
#define ppc_ps_madds0_t(c, d, a, cc, b) snc_ps_madds_t((c), (d), (a), (cc), (b), 0, snc_cia)
#define ppc_ps_madds1_t(c, d, a, cc, b) snc_ps_madds_t((c), (d), (a), (cc), (b), 1, snc_cia)
#define ppc_ps_muls0_t(c, d, a, cc) snc_ps_muls_t((c), (d), (a), (cc), 0, snc_cia)
#define ppc_ps_muls1_t(c, d, a, cc) snc_ps_muls_t((c), (d), (a), (cc), 1, snc_cia)

/* lazy FPU switching handled in place (machine.c snc_fp_unavailable): FP instructions need no resume point */
bool snc_fp_unavailable(CPUState* c, u32 cia);
#define ppc_fp_available_inline(c, cia) (((c)->msr & 0x00002000u) ? true : SNC_FPUCALL((cia), snc_fp_unavailable, c, cia))

/* paired-single arithmetic, inline: same values as DolRecomp (write_paired_result rounds both halves to single;
   paired_*_nan only changes NaN results, which go out of line, as do denormal multipliers for force_25_bit) */
#define SNC_PS_BIN(name, op, slow)                                                           \
    static inline __attribute__((always_inline)) void name(CPUState* c, u8 d, u8 a, u8 b, u32 cia) {  \
        f64 r0 = c->fpr[a] op c->fpr[b], r1 = c->ps1[a] op c->ps1[b];                         \
        if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; } \
        SNC_FPCALLV(cia, slow, c, d, a, b, b, d, a, b);                                                          \
    }
SNC_PS_BIN(snc_ps_add, +, ppc_ps_add_op)
SNC_PS_BIN(snc_ps_sub, -, ppc_ps_sub_op)
SNC_PS_BIN(snc_ps_div, /, ppc_ps_div_op)
static inline __attribute__((always_inline)) void snc_ps_mul(CPUState* c, u8 d, u8 a, u8 cc, u32 cia) {
    f64 m0, m1;
    if (snc_f25(c->fpr[cc], &m0) && snc_f25(c->ps1[cc], &m1)) {
        f64 r0 = c->fpr[a] * m0, r1 = c->ps1[a] * m1;
        if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    }
    SNC_FPCALLV(cia, ppc_ps_mul_op, c, d, a, cc, cc, d, a, cc);
}
static inline __attribute__((always_inline)) void snc_ps_madd(CPUState* c, u8 d, u8 a, u8 cc, u8 b, bool sub, bool neg, u32 cia) {
    f64 m0, m1;
    if (snc_f25(c->fpr[cc], &m0) && snc_f25(c->ps1[cc], &m1)) {
        f64 r0 = snc_sfma(c, c->fpr[a], m0, sub ? -c->fpr[b] : c->fpr[b]);
        f64 r1 = snc_sfma(c, c->ps1[a], m1, sub ? -c->ps1[b] : c->ps1[b]);
        if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) {
            r0 = (f64)(f32)r0; r1 = (f64)(f32)r1;
            if (neg) { r0 = -r0; r1 = -r1; }
            c->fpr[d] = r0; c->ps1[d] = r1;
            return;
        }
    }
    SNC_FPCALLV(cia, ppc_ps_madd_op, c, d, a, cc, b, d, a, cc, b, sub, neg);
}
/* the same with both multiplier halves known to be singles (F1): no force-25-bit step */
static inline __attribute__((always_inline)) void snc_ps_mul_t(CPUState* c, u8 d, u8 a, u8 cc, u32 cia) {
    f64 r0 = c->fpr[a] * c->fpr[cc], r1 = c->ps1[a] * c->ps1[cc];
    if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) { c->fpr[d] = (f64)(f32)r0; c->ps1[d] = (f64)(f32)r1; return; }
    SNC_FPCALLV(cia, ppc_ps_mul_op, c, d, a, cc, cc, d, a, cc);
}
static inline __attribute__((always_inline)) void snc_ps_madd_t(CPUState* c, u8 d, u8 a, u8 cc, u8 b, bool sub, bool neg, u32 cia) {
    f64 r0 = snc_sfma(c, c->fpr[a], c->fpr[cc], sub ? -c->fpr[b] : c->fpr[b]);
    f64 r1 = snc_sfma(c, c->ps1[a], c->ps1[cc], sub ? -c->ps1[b] : c->ps1[b]);
    if (SNC_FF || (!__builtin_isnan(r0) && !__builtin_isnan(r1))) {
        r0 = (f64)(f32)r0; r1 = (f64)(f32)r1;
        if (neg) { r0 = -r0; r1 = -r1; }
        c->fpr[d] = r0; c->ps1[d] = r1;
        return;
    }
    SNC_FPCALLV(cia, ppc_ps_madd_op, c, d, a, cc, b, d, a, cc, b, sub, neg);
}
static inline __attribute__((always_inline)) void snc_ps_sum(CPUState* c, u8 d, u8 a, u8 cc, u8 b, int slot, u32 cia) {
    f64 r = c->fpr[a] + c->ps1[b];
    if (!__builtin_isnan(r)) {
        f64 keep = slot ? c->fpr[cc] : c->ps1[cc];
        if (slot) { c->fpr[d] = (f64)(f32)keep; c->ps1[d] = (f64)(f32)r; }
        else { c->fpr[d] = (f64)(f32)r; c->ps1[d] = (f64)(f32)keep; }
        return;
    }
    if (slot) SNC_FPCALLV(cia, ppc_ps_sum1, c, d, a, cc, b, d, a, cc, b);
    else SNC_FPCALLV(cia, ppc_ps_sum0, c, d, a, cc, b, d, a, cc, b);
}
/* frsp: round to single (non-IEEE mode as snc_force_single); NaN out of line */
static inline __attribute__((always_inline)) void snc_frsp(CPUState* c, u8 d, u8 b, u32 cia) {
    f64 v = c->fpr[b];
    if (!__builtin_isnan(v)) { f64 s = snc_force_single(c, v); c->fpr[d] = s; c->ps1[d] = s; return; }
    SNC_FPCALLV(cia, ppc_frsp, c, d, b, b, b, d, b);
}

/* DolRecomp helpers the generated code calls directly (no fast path here): wrapped as above */
bool snc_hook(CPUState* c, u32 address);    /* true: handled, the generated code returns (pc set) */
#define ppc_frsp(c, d, b) snc_frsp((c), (d), (b), snc_cia)
/* fctiw / fctiwz inline for results in range (cpu.c ppc_fctiw: the same value and the same FPSCR bits). Rounding: toward zero, or round-to-nearest-even when FPSCR[RN] = 0 (the host's
   rounding mode follows FPSCR, cpu.c ppc_fpscr_control_updated). NaN, out of range and the other modes: out of
   line. Upper word 0xFFF80000, and bit 32 for a zero result from a negative value, as cpu.c. */
static inline __attribute__((always_inline)) bool snc_fctiw(CPUState* c, f64 v, bool tz, u64* out, u32 cia) {
    if (tz || (c->fpscr & 3u) == 0) {
        f64 r = tz ? __builtin_trunc(v) : __builtin_rint(v);
        if (r >= -2147483648.0 && r < 2147483648.0) {
            /* FPSCR as cpu.c: FR / FI cleared; inexact: XX (FX when newly set), the summary bits, FI, FR. The
               OS saves FPSCR in thread contexts, so RAM depends on these bits (the game itself never reads them) */
            u32 f = c->fpscr & ~0x6000u;
            if (r != v) {
                if (!(f & 0x02000000u)) f |= 0x80000000u;
                f |= 0x02000000u;
                f = (f & ~0x20000000u) | ((f & 0x01F80700u) ? 0x20000000u : 0u);
                f = (f & ~0x40000000u) | ((((f >> 22) & f & 0xF8u) != 0) ? 0x40000000u : 0u);
                f |= 0x4000u;
                if (__builtin_fabs(r) > __builtin_fabs(v)) f |= 0x2000u;
            }
            c->fpscr = f;
            u32 res = (u32)(s32)r;
            *out = 0xFFF8000000000000ull | res | ((res == 0 && __builtin_signbit(v)) ? 0x100000000ull : 0ull);
            return true;
        }
    }
    return SNC_FPSCRCALL(cia, ppc_fctiw, c, v, tz, out);
}
#define ppc_fctiw(c, v, tz, out) snc_fctiw((c), (v), (tz), (out), snc_cia)
#define ppc_ps_sub_op(c, d, a, b) snc_ps_sub((c), (d), (a), (b), snc_cia)
#define ppc_ps_add_op(c, d, a, b) snc_ps_add((c), (d), (a), (b), snc_cia)
#define ppc_ps_madd_op(c, d, a, cc, b, s, n) snc_ps_madd((c), (d), (a), (cc), (b), (s), (n), snc_cia)
#define ppc_ps_mul_op(c, d, a, cc) snc_ps_mul((c), (d), (a), (cc), snc_cia)
#define ppc_ps_mul_op_t(c, d, a, cc) snc_ps_mul_t((c), (d), (a), (cc), snc_cia)
#define ppc_ps_madd_op_t(c, d, a, cc, b, s, n) snc_ps_madd_t((c), (d), (a), (cc), (b), (s), (n), snc_cia)
#define ppc_ps_div_op(c, d, a, b) snc_ps_div((c), (d), (a), (b), snc_cia)
#define ppc_ps_sum0(c, d, a, cc, b) snc_ps_sum((c), (d), (a), (cc), (b), 0, snc_cia)
#define ppc_ps_sum1(c, d, a, cc, b) snc_ps_sum((c), (d), (a), (cc), (b), 1, snc_cia)
#define ppc_ps_res_op(c, ...) SNC_OOLVP(snc_cia, ppc_ps_res_op, c, __VA_ARGS__)
#define ppc_ps_rsqrte_op(c, ...) SNC_OOLVP(snc_cia, ppc_ps_rsqrte_op, c, __VA_ARGS__)
#define ppc_frsqrte(c, ...) SNC_OOLP(snc_cia, ppc_frsqrte, c, __VA_ARGS__)
#define ppc_fres(c, ...) SNC_OOLP(snc_cia, ppc_fres, c, __VA_ARGS__)
#define ppc_fallback_instruction(c, ...) SNC_OOLVP(snc_cia, ppc_fallback_instruction, c, __VA_ARGS__)
#define ppc_rfi(c, ...) SNC_OOLVP(snc_cia, ppc_rfi, c, __VA_ARGS__)
/* mtmsr enabling external interrupts: if one is pending, the block ends at its next check point (machine.c) */
void snc_msr_ee(CPUState* c);
#define SNC_MTMSR_HOOK(c) do { if ((c)->msr & 0x8000u) SNC_OOLV0(snc_msr_ee, c); } while (0)
/* mftb: the exact time base (machine.c), not the value from the dispatch's start */
u32 snc_mftb(CPUState* c, u16 tbr, u32 cia);
#define ppc_mftb(c, ...) SNC_OOLP(snc_cia, snc_mftb, c, __VA_ARGS__)
#define ppc_fpscr_updated(c) SNC_OOLV0P(snc_cia, ppc_fpscr_updated, c)
#define ppc_dcbz_l(c, ...) SNC_OOLVP(snc_cia, ppc_dcbz_l, c, __VA_ARGS__)
#define ppc_system_call_exception(c, ...) SNC_OOLVP(snc_cia, ppc_system_call_exception, c, __VA_ARGS__)
#define ppc_mfspr(c, ...) SNC_OOLP(snc_cia, ppc_mfspr, c, __VA_ARGS__)
#define ppc_mtspr(c, ...) SNC_OOLVP(snc_cia, ppc_mtspr, c, __VA_ARGS__)

#define mem_read32(c, a) snc_read32((c), (a), snc_cia)
#define mem_read16(c, a) snc_read16((c), (a), snc_cia)
#define mem_read8(c, a) snc_read8((c), (a), snc_cia)
#define mem_read64(c, a) snc_read64((c), (a), snc_cia)
#define mem_write32(c, a, v) snc_write32((c), (a), (v), snc_cia)
#define mem_write16(c, a, v) snc_write16((c), (a), (v), snc_cia)
#define mem_write8(c, a, v) snc_write8((c), (a), (v), snc_cia)
#define mem_write64(c, a, v) snc_write64((c), (a), (v), snc_cia)

/* SNC_REF_FLOAT (debug builds, Dolphin oracle): the generated code calls DolRecomp's own float functions instead
   of the inline fast paths above (to tell a fast-path difference from anything else) */
#ifdef SNC_REF_FLOAT
#undef ppc_fadds
#undef ppc_fsubs
#undef ppc_fmuls
#undef ppc_fdivs
#undef ppc_fadd
#undef ppc_fsub
#undef ppc_fmul
#undef ppc_fdiv
#undef ppc_fma
#undef ppc_fcmp
#undef ppc_ps_madds0
#undef ppc_ps_madds1
#undef ppc_ps_muls0
#undef ppc_ps_muls1
#undef ppc_frsp
#undef ppc_ps_sub_op
#undef ppc_ps_add_op
#undef ppc_ps_madd_op
#undef ppc_ps_mul_op
#undef ppc_ps_div_op
#undef ppc_ps_sum0
#undef ppc_ps_sum1
#undef ppc_fctiw
#undef ppc_fmuls_t
#undef ppc_fma_t
#undef ppc_ps_madds0_t
#undef ppc_ps_madds1_t
#undef ppc_ps_muls0_t
#undef ppc_ps_muls1_t
#undef ppc_ps_mul_op_t
#undef ppc_ps_madd_op_t
#endif

#endif
