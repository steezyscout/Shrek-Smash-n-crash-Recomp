/* Native renderer stage 2: skinned characters off the game thread.

   The skin pipeline's per-frame callback 0x80287E0C builds the bone matrix palette (0x80287714, one shared buffer)
   and then skins every vertex into the posed arrays GX draws from: 0x80287AB8(skin r3, palette r4, positions in r5,
   normals in r6, positions out r7, normals out r8, format r9, count r10) -> 0x8028B9DC (at most 2 weights per
   vertex) / 0x8028BD20 (3) / ... Every character in the races met so far uses 2 or 3 weights with float data
   (format r9 = 0), positions and normals.

   The hook at 0x80287AB8 takes those: the palette is copied (the buffer is reused by the next atomic) into a
   payload, the guest loops are skipped (return to the caller; the DCFlushRange / vertex-cache invalidate after them
   have no effect here), and a BP 0x77 marker puts the payload into the GX stream (gx.c forwards it in order). The
   decode thread skins when it reaches it - before the draws that read the posed arrays, after the previous frame's
   draws - and writes the arrays in guest RAM (only GX reads them). The loops are ported operation by operation:
   paired-single multiplies / fused multiply-adds as SSE single-precision multiplies / fmadd (hle.c: exact for
   normal results; denormal / overflow / invalid results are counted).

   2 weights: bone indices u16 per vertex at skin+40 (high byte bone A, low byte bone B), weights 2 x u8 / 128 at
   skin+36; bone B only when its weight > 0. 3 weights: 3 index bytes, 3 weight bytes; bones 2 and 3 only when
   their weights > 0 (3 only if 2). Per bone (palette entry: RwMatrix, 64 bytes): p' = (m0 m1 | m2) x + (m4 m5 | m6)
   y + (m8 m9 | m10) z + (m12 m13 | m14), n' = the same without the translation, in the guest's order of fused
   operations; the first bone is multiplied by its weight, the next ones added with a fused multiply-add.

   SNC_SKIN: 0 off, verify (the guest runs; the native result is computed into a scratch buffer and compared with
   the guest's arrays after its loops, hook 0x80287C9C), check (the guest runs - same timing - then its arrays are
   cleared and the decode thread skins them again: frames must match), default: native. */
#include "machine.h"
#include "gfx.h"
#include "nmodel.h"

#include <immintrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_cpu.h"
#include "generated.h"
#undef mem_read32
#undef mem_write32

void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);
void gfxq_skin(const void* payload, u32 bytes);

typedef struct {
    u32 type, count, pos_in, nrm_in, pos_out, nrm_out, weights, indices;
    u32 frame; float dt; u32 atomic; u8 ltm[64];   /* the game frame, its frame time, the atomic, its world matrix (BE) */
    float ground;                        /* the kart's body origin above its ground (-1e30: none / airborne) */
    int hat;                             /* the hat its racer wears (hats.c), 0 none */
    int ctype;                           /* a racer's rider: its character type (racer +2708), else -1 */
    u8 palette[256 * 64];
} SkinPayload;

static int g_mode = -1;                   /* 0 off, 1 native, 2 verify */
static void mode_init(void) {
    if (g_mode >= 0) return;
    const char* e = getenv("SNC_SKIN");
    g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : !strcmp(e, "check") ? 3 : atoi(e) ? 1 : 0;
}
static u64 st_native, st_verify, st_bad, st_flagged;

static inline u8* gp(u32 ea) { u32 o = ea - 0x80000000u; return o < SNC_RAM_SIZE ? SNC_RAM + o : NULL; }
static inline u32 r32(u32 ea) { u8* p = gp(ea); if (!p) return 0; u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* ---- the loops ---- */
typedef __m128 V;
static inline V bc0(V m) { return _mm_shuffle_ps(m, m, 0x00); }
static inline V bc1(V m) { return _mm_shuffle_ps(m, m, 0x55); }
static inline float fbe(const u8* p) { u32 v; memcpy(&v, p, 4); v = __builtin_bswap32(v); float f; memcpy(&f, &v, 4); return f; }
static inline V ld2(const u8* p) { return _mm_setr_ps(fbe(p), fbe(p + 4), 0, 0); }       /* psq_l W=0 (float) */
static inline V ld1(const u8* p) { return _mm_setr_ps(fbe(p), 1.0f, 0, 0); }             /* psq_l W=1 */
static inline void wbe(u8* p, float f) { u32 v; memcpy(&v, &f, 4); v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline void st2(u8* p, V v) { wbe(p, _mm_cvtss_f32(v)); wbe(p + 4, _mm_cvtss_f32(_mm_shuffle_ps(v, v, 0x55))); }
static inline void st1(u8* p, V v) { wbe(p, _mm_cvtss_f32(v)); }

/* one bone: pl/ph = position (x y | z), nl/nh = normal, as the guest's f24 f25 / f26 f27 (or f28 .. f31) */
static inline void bone(const u8* m, V p8, V p9, V n10, V n11, V* pl, V* ph, V* nl, V* nh) {
    V f0 = ld2(m), f1 = ld1(m + 8), f6 = ld2(m + 48), f7 = ld1(m + 56);
    V f2 = ld2(m + 16), f3 = ld1(m + 24), f4 = ld2(m + 32), f5 = ld1(m + 40);
    V a = _mm_mul_ps(f0, bc0(n10)), b = _mm_mul_ps(f1, bc0(n10));            /* ps_muls0 n */
    V c = snc_fmadd_ps(f0, bc0(p8), f6), d = snc_fmadd_ps(f1, bc0(p8), f7);  /* ps_madds0 p + translation */
    a = snc_fmadd_ps(f2, bc1(n10), a); b = snc_fmadd_ps(f3, bc1(n10), b);
    c = snc_fmadd_ps(f2, bc1(p8), c); d = snc_fmadd_ps(f3, bc1(p8), d);
    a = snc_fmadd_ps(f4, bc0(n11), a); b = snc_fmadd_ps(f5, bc0(n11), b);
    c = snc_fmadd_ps(f4, bc0(p9), c); d = snc_fmadd_ps(f5, bc0(p9), d);
    *nl = a; *nh = b; *pl = c; *ph = d;
}

/* skin the payload's vertices into pos_out / nrm_out (host pointers: the guest arrays, or a scratch buffer) */
static u64 skin_run(const SkinPayload* s, u8* pos_out, u8* nrm_out) {
    const u8* pin = gp(s->pos_in);
    const u8* nin = gp(s->nrm_in);
    const u8* w = gp(s->weights);
    const u8* ix = gp(s->indices);
    if (!pin || !nin || !w || !ix || !pos_out || !nrm_out) return 0;
    _mm_setcsr((_mm_getcsr() & ~0x3Fu));                             /* exception flags cleared */
    u64 flagged = 0;
    const V zero = _mm_setzero_ps();
    for (u32 i = 0; i < s->count; i++) {
        V p8 = ld2(pin + 12 * i), p9 = ld1(pin + 12 * i + 8), n10 = ld2(nin + 12 * i), n11 = ld1(nin + 12 * i + 8);
        V pl, ph, nl, nh, ql, qh, ml, mh;
        if (s->type == 2) {
            u32 bi = ((u32)ix[2 * i] << 8) | ix[2 * i + 1];
            V wv = _mm_setr_ps(w[2 * i] * (1.0f / 128), w[2 * i + 1] * (1.0f / 128), 0, 0);
            bone(s->palette + 64 * ((bi >> 8) & 0xFF), p8, p9, n10, n11, &pl, &ph, &nl, &nh);
            nl = _mm_mul_ps(nl, bc0(wv)); nh = _mm_mul_ps(nh, bc0(wv));
            pl = _mm_mul_ps(pl, bc0(wv)); ph = _mm_mul_ps(ph, bc0(wv));
            if (_mm_comigt_ss(bc1(wv), zero)) {                          /* ps_cmpo1 cr7: weight B > 0 */
                bone(s->palette + 64 * (bi & 0xFF), p8, p9, n10, n11, &ql, &qh, &ml, &mh);
                nl = snc_fmadd_ps(ml, bc1(wv), nl); nh = snc_fmadd_ps(mh, bc1(wv), nh);
                pl = snc_fmadd_ps(ql, bc1(wv), pl); ph = snc_fmadd_ps(qh, bc1(wv), ph);
            }
        } else if (s->type == 4) {                                       /* 0x8028C124: up to four bones */
            const u8* bi = ix + 4 * i;
            const float wf[4] = {w[4 * i] * (1.0f / 128), w[4 * i + 1] * (1.0f / 128), w[4 * i + 2] * (1.0f / 128), w[4 * i + 3] * (1.0f / 128)};
            V wv = _mm_set1_ps(wf[0]);
            bone(s->palette + 64 * bi[0], p8, p9, n10, n11, &pl, &ph, &nl, &nh);
            nl = _mm_mul_ps(nl, wv); nh = _mm_mul_ps(nh, wv); pl = _mm_mul_ps(pl, wv); ph = _mm_mul_ps(ph, wv);
            for (int k = 1; k < 4 && wf[k] > 0.0f; k++) {
                bone(s->palette + 64 * bi[k], p8, p9, n10, n11, &ql, &qh, &ml, &mh);
                V wk = _mm_set1_ps(wf[k]);
                nl = snc_fmadd_ps(ml, wk, nl); nh = snc_fmadd_ps(mh, wk, nh);
                pl = snc_fmadd_ps(ql, wk, pl); ph = snc_fmadd_ps(qh, wk, ph);
            }
        } else {
            const u8* bi = ix + 3 * i;
            V w01 = _mm_setr_ps(w[3 * i] * (1.0f / 128), w[3 * i + 1] * (1.0f / 128), 0, 0);
            V w2 = _mm_setr_ps(w[3 * i + 2] * (1.0f / 128), 1.0f, 0, 0);
            bone(s->palette + 64 * bi[0], p8, p9, n10, n11, &pl, &ph, &nl, &nh);
            nl = _mm_mul_ps(nl, bc0(w01)); nh = _mm_mul_ps(nh, bc0(w01));
            pl = _mm_mul_ps(pl, bc0(w01)); ph = _mm_mul_ps(ph, bc0(w01));
            if (_mm_comigt_ss(bc1(w01), zero)) {                         /* cr5: weight 1 > 0 */
                bone(s->palette + 64 * bi[1], p8, p9, n10, n11, &ql, &qh, &ml, &mh);
                nl = snc_fmadd_ps(ml, bc1(w01), nl); nh = snc_fmadd_ps(mh, bc1(w01), nh);
                pl = snc_fmadd_ps(ql, bc1(w01), pl); ph = snc_fmadd_ps(qh, bc1(w01), ph);
                if (_mm_comigt_ss(w2, zero)) {                           /* cr6: weight 2 > 0 */
                    bone(s->palette + 64 * bi[2], p8, p9, n10, n11, &ql, &qh, &ml, &mh);
                    nl = snc_fmadd_ps(ml, bc0(w2), nl); nh = snc_fmadd_ps(mh, bc0(w2), nh);
                    pl = snc_fmadd_ps(ql, bc0(w2), pl); ph = snc_fmadd_ps(qh, bc0(w2), ph);
                }
            }
        }
        st2(nrm_out + 12 * i, nl); st1(nrm_out + 12 * i + 8, nh);
        st2(pos_out + 12 * i, pl); st1(pos_out + 12 * i + 8, ph);
        if (_mm_getcsr() & 0x19u) { flagged++; _mm_setcsr(_mm_getcsr() & ~0x3Fu); }   /* invalid, overflow, underflow */
    }
    return flagged;
}

/* ---- GPU skinning (decode thread): the characters of the frame by their posed arrays ----
   Each keeps its own bone palette: the GL side has one current palette, and a character's draws do not always
   follow its skinning call (the translucent ghosts of Haunted Woods are drawn in a later pass, after other
   characters were skinned) - a draw of another character sends its palette again (skin_use). With one shared
   palette such draws used another character's bones: the "vertex explosions". ACT entries: the least recently
   used one is replaced.
   STALE ENTRIES: the game poses into new arrays every tick and reuses the old ones for other objects (an item
   barrel's burst took one 8 frames later: drawn with Donkey's bind pose and bones = the big shards). An entry is
   not tied to a frame (at 240 Hz the game skins once per tick, every 4th drawn frame, and the draws in between use
   the entry), but nothing writes a posed array in GPU mode: a fingerprint of its bytes (start and middle) is kept,
   and an entry whose array changed is dropped. */
#define ACT 64
static SkinActive g_act[ACT];
static u64 g_act_used[ACT];
static u8 g_act_sig[ACT][32];             /* the posed array's bytes when skinned (16 at the start, 16 in the middle) */
static u64 st_stale;
static bool sig_take(const SkinActive* a, u8* sig) {
    const u8* p = gp(a->pos_out | 0x80000000u);
    u32 mid = (a->count * 12 / 2) & ~3u;
    if (!p || !gp((a->pos_out | 0x80000000u) + mid + 16)) return false;
    memcpy(sig, p, 16); memcpy(sig + 16, p + mid, 16);
    return true;
}
static u64 g_act_clock;
static float g_apal[ACT][256 * 16];
static int g_pal_cur = -1;
static int g_gpuskin = -1;
static u64 st_gpu, st_repal, st_overrun;
static bool act_valid(u32 i) {            /* the posed array still unchanged (else reused: the entry is dropped) */
    u8 now[32];
    if (sig_take(&g_act[i], now) && !memcmp(now, g_act_sig[i], 32)) return true;
    g_act[i].pos_out = 0;
    st_stale++;
    return false;
}
static u32 g_act_lo = 0xFFFFFFFFu, g_act_hi;  /* the range of the entries' posed arrays: most draws miss it */
const SkinActive* skin_find(u32 pos_base) {
    static u32 last;
    if (pos_base < g_act_lo || pos_base > g_act_hi) return NULL;
    if (g_act[last].pos_out == pos_base) {
        if (!act_valid(last)) return NULL;
        g_act_used[last] = ++g_act_clock; return &g_act[last];
    }
    for (u32 i = 0; i < ACT; i++) if (g_act[i].pos_out == pos_base) {
        if (!act_valid(i)) return NULL;
        last = i; g_act_used[i] = ++g_act_clock; return &g_act[i];
    }
    return NULL;
}
/* decode thread, before a draw of sk (gfx_queue.c): its palette is the GL side's current one */
void skin_use(const SkinActive* sk) {
    int slot = (int)(sk - g_act);
    if (slot < 0 || slot >= ACT || slot == g_pal_cur) return;
    gfxq_dec_palette(g_apal[slot]);
    g_pal_cur = slot;
    st_repal++;
}

/* decode thread: a payload reached in the stream */
void skin_apply(const void* payload) {
    const SkinPayload* s = (const SkinPayload*)payload;
    mode_init();                          /* a savestate's restored stream can reach here before skin_begin */
    if (g_gpuskin < 0) { const char* e = getenv("SNC_GPUSKIN"); g_gpuskin = !(e && !atoi(e)) && g_mode == 1; }
    if (g_gpuskin && g_gfx_gpuvtx) {
        /* register the character (replacing an entry with the same posed array, else the oldest) and send its
           palette to the GL thread; the posed arrays are not written */
        u32 slot = ACT;
        for (u32 i = 0; i < ACT; i++) if (g_act[i].pos_out == (s->pos_out & 0x03FFFFFFu)) slot = i;
        if (slot == ACT) {                                       /* the least recently used entry */
            slot = 0;
            for (u32 i = 1; i < ACT; i++) if (g_act_used[i] < g_act_used[slot]) slot = i;
        }
        g_act_used[slot] = ++g_act_clock;
        SkinActive* a = &g_act[slot];
        a->pos_out = s->pos_out & 0x03FFFFFFu; a->nrm_out = s->nrm_out & 0x03FFFFFFu;
        a->count = s->count; a->type = s->type;
        if (!sig_take(a, g_act_sig[slot])) a->pos_out = 0;
        g_act_lo = 0xFFFFFFFFu; g_act_hi = 0;
        for (u32 i = 0; i < ACT; i++) if (g_act[i].pos_out) {
            if (g_act[i].pos_out < g_act_lo) g_act_lo = g_act[i].pos_out;
            if (g_act[i].pos_out > g_act_hi) g_act_hi = g_act[i].pos_out;
        }
        a->pos_in = gp(s->pos_in); a->nrm_in = gp(s->nrm_in); a->weights = gp(s->weights); a->indices = gp(s->indices);
        /* model key (hash of the bind positions; kept per bind array) and a native replacement */
        static struct { const u8* p; u32 n; u64 key; } kc[32];
        u64 key = 0;
        for (u32 i = 0; i < 32; i++) if (kc[i].p == a->pos_in && kc[i].n == s->count) key = kc[i].key;
        if (!key && a->pos_in) {
            static u32 kn;
            key = nmodel_key(a->pos_in, s->count);
            kc[kn % 32].p = a->pos_in; kc[kn % 32].n = s->count; kc[kn % 32].key = key; kn++;
        }
        a->key = key;
        a->model = nmodel_find(key);
        a->hat_model = -1;
        a->drawn = false;
        nmodel_skin_frame(a, key);
        if (!a->pos_in || !a->nrm_in || !a->weights || !a->indices) { a->pos_out = 0; st_flagged += skin_run(s, gp(s->pos_out), gp(s->nrm_out)); return; }
        {   int hats_model(const SkinActive* a, int hat, int type); void hats_rider(u64 key, int type);
            if (s->ctype >= 0) hats_rider(key, s->ctype);
            a->hat_model = s->hat > 0 ? hats_model(a, s->hat, s->ctype) : -1; }
        float* pal = g_apal[slot];
        for (u32 i = 0; i < 256 * 16; i++) pal[i] = fbe(s->palette + 4 * i);
        if (a->model >= 0) {                                  /* a native model with physics bones */
            float ltm[16];
            for (u32 i = 0; i < 16; i++) ltm[i] = fbe(s->ltm + 4 * i);
            nmodel_physics(a->model, s->atomic, pal, ltm, s->frame, s->dt);
        }
        if (a->model >= 0) {                                  /* 'XFM1/2' draw scale + ground clearance, after the physics */
            float ltm[16];
            for (u32 i = 0; i < 16; i++) ltm[i] = fbe(s->ltm + 4 * i);
            nmodel_scale_palette(a->model, pal, ltm, s->ground, s->atomic);
            nmodel_folds(a->model, s->atomic, pal);            /* 'FLD1': the fold layers' strengths (entry 255) */
        }
        gfxq_dec_palette(pal);
        g_pal_cur = (int)slot;
        st_gpu++;
        return;
    }
    st_flagged += skin_run(s, gp(s->pos_out), gp(s->nrm_out));
}

/* ---- game thread ---- */
/* payload ring: the marker carries the call's sequence number (24 bits); the decode thread checks that the slot
   still holds that call (else the game thread ran a whole ring ahead: counted, and the call is skipped) */
#define SLOTS 256
static SkinPayload g_pay[SLOTS];
static u32 g_pay_seq[SLOTS];
static u32 g_pay_n;
static SkinPayload g_vpay;                /* verify: the call running now */
static u8* g_vbuf;
static bool g_vpending;
static u32 g_cslot;

/* how far above its ground the racer drawn at world matrix ltm (BE RwMatrix) is: the NEAREST kart's body origin
   (kart +0x90; within 4 units - at refresh rates above 60 the frames between game ticks draw her at in-between
   positions: an exact match failed on every other frame and the lift blinked, user 2026-11-23) minus the mean height
   of its wheels' ground contacts (4 x 0x60 from kart +0x340: contact point +0x18, in contact while +0x48 > -1),
   both the physics' own state, so every frame of a tick gets the same; karts: [[0x802B8980] +0xE8] + 0x980 n, class
   word +4 = 0x80344510. -1e30 when none (airborne, the select screen, not a racer) - nmodel 'XFM2' */
static float rbe(u32 ea) { u32 v = r32(ea); float f; memcpy(&f, &v, 4); return f; }
static float kart_ground(const u8* ltm) {
    float pos[3];
    for (u32 i = 0; i < 3; i++) { u32 v; memcpy(&v, ltm + 48 + 4 * i, 4); v = __builtin_bswap32(v); memcpy(&pos[i], &v, 4); }
    if (pos[0] == 0.0f && pos[1] == 0.0f && pos[2] == 0.0f) return -1e30f;
    u32 base = r32(0x802B8980u);
    if (!gp(base)) return -1e30f;
    u32 k0 = r32(base + 0xE8u);
    if (!gp(k0) || r32(k0 + 4) != 0x80344510u) return -1e30f;
    u32 best = 0; float bd = 16.0f;
    for (u32 n = 0; n < 8; n++) {
        u32 kt = k0 + 0x980u * n;
        if (r32(kt + 4) != 0x80344510u) break;
        float dx = rbe(kt + 0x90) - pos[0], dy = rbe(kt + 0x94) - pos[1], dz = rbe(kt + 0x98) - pos[2];
        float d = dx * dx + dy * dy + dz * dz;
        if (d < bd) { bd = d; best = kt; }
    }
    if (!best) return -1e30f;
    float sum = 0.0f; u32 cnt = 0;
    for (u32 w = 0; w < 4; w++) {
        u32 wa = best + 0x340u + 0x60u * w;
        if (rbe(wa + 0x48) > -0.5f) { sum += rbe(wa + 0x1C); cnt++; }
    }
    return cnt ? rbe(best + 0x94) - sum / (float)cnt : -1e30f;
}

/* the hat of the racer this atomic is the rider of (hats.c): a racer (class 0x802B05D0) holds its rider's model at
   +0x27C (its mount's at +0x5C4), the model its atomics (a few frames' cache) */
/* the atomics skinned lately (a ring) */
static u32 g_recent[64], g_nrecent;
static void note_skinned(u32 a) { for (int i = 0; i < 64; i++) if (g_recent[i] == a) return; g_recent[g_nrecent++ % 64] = a; }
static bool recently_skinned(u32 a) { if (!a) return false; for (int i = 0; i < 64; i++) if (g_recent[i] == a) return true; return false; }
static int hat_of_atomic(u32 A, u32 frame, int* ctype) {
    note_skinned(A);
    static struct { u32 a, frame; int hat, type; } c[16];
    static u32 cn;
    for (int i = 0; i < 16; i++) if (c[i].a == A && frame - c[i].frame < 60) { *ctype = c[i].type; return c[i].hat; }
    int hat = 0, type = -1;
    u32 head = 0x802B05D0u + 112u;
    for (u32 nn = r32(head), g = 0; nn != head && gp(nn) && g < 16; nn = r32(nn), g++) {
        u32 e = nn - 44, P = r32(e + 0x27C), M = r32(e + 0x5C4);
        bool in_p = false, in_m = false, p_skinned = false;
        if (P >= 0x80000000u && gp(P) && gp(P + 0x400))
            for (u32 off = 0; off < 0x400; off += 4) { u32 v = r32(P + off); if (v == A) in_p = true; if (recently_skinned(v)) p_skinned = true; }
        (void)M; (void)p_skinned; (void)in_m;
        /* (Donkey rides the dragon: his own model is not one skinned here - no hat; his block holds none) */
        if (!in_p) continue;
        int hats_for_racer(int id, bool human);
        hat = hats_for_racer((int)r32(e + 0xA90), r32(e + 0xAA8) == 1);
        type = (int)r32(e + 2708);
        break;
    }
    c[cn % 16].a = A; c[cn % 16].frame = frame; c[cn % 16].hat = hat; c[cn % 16].type = type; cn++;
    *ctype = type;
    return hat;
}
static bool eligible(CPUState* c, SkinPayload* p) {
    u32 skin = c->gpr[3];
    u32 type = r32(skin + 16), count = c->gpr[10];
    {   static int on = -1; if (on < 0) on = getenv("SNC_SKINLOG") != NULL;   /* (tests) the skinning calls not taken here */
        static u32 seen[64]; static int ns;
        if (on && ((type < 2 || type > 4) || c->gpr[9] != 0)) {
            bool have = false; for (int i = 0; i < ns; i++) if (seen[i] == c->gpr[30]) have = true;
            if (!have && ns < 64) { seen[ns++] = c->gpr[30]; fprintf(stderr, "skinlog: atomic %08X not native: skin type %u format %u count %u%c", (u32)c->gpr[30], type, (u32)c->gpr[9], count, 10); }
        }
    }
    /* (types 2 / 3 / 4: at most 2 / 3 / 4 weights a vertex - 4 is 0x8028C124: Donkey's, user 2026-11-29 "Add hats to
       donkey and pinocchio") */
    if ((type < 2 || type > 4) || c->gpr[9] != 0 || !count || count > 65536) return false;
    p->type = type; p->count = count;
    p->pos_in = c->gpr[5]; p->nrm_in = c->gpr[6]; p->pos_out = c->gpr[7]; p->nrm_out = c->gpr[8];
    p->weights = r32(skin + 36); p->indices = r32(skin + 40);
    u8* pal = gp(c->gpr[4]);
    if (!pal || !gp(p->pos_in) || !gp(p->pos_out) || !gp(p->weights) || !gp(p->indices) ||
        c->gpr[4] - 0x80000000u + sizeof p->palette > SNC_RAM_SIZE) return false;
    memcpy(p->palette, pal, sizeof p->palette);
    {   /* the atomic (r30 in the caller 0x80287E0C) -> its frame -> the world matrix at frame +80 */
        extern u32 g_game_frame; extern float g_game_dt;
        u32 fr = r32(c->gpr[30] + 4);
        u8* ltm = fr ? gp(fr + 80) : NULL;
        if (ltm && gp(fr + 80 + 63)) memcpy(p->ltm, ltm, 64); else memset(p->ltm, 0, 64);
        p->frame = g_game_frame; p->dt = g_game_dt; p->atomic = c->gpr[30];
    }
    {   void tickprobe(int kind, u32 key, u64 h, const float* pos);   /* (tests) SNC_TICKPROBE */
        static int tp = -1; if (tp < 0) tp = getenv("SNC_TICKPROBE") != NULL;
        if (tp) { u64 h = 1469598103934665603ull; for (u32 i = 0; i < 2048; i += 8) { u64 v; memcpy(&v, p->palette + i, 8); h = (h ^ v) * 1099511628211ull; }
                  for (u32 i = 0; i < 64; i += 8) { u64 v; memcpy(&v, p->ltm + i, 8); h = (h ^ v) * 1099511628211ull; }
                  float q[3]; for (int k = 0; k < 3; k++) q[k] = fbe(p->ltm + 48 + 4 * k); tickprobe(0, p->atomic, h, q);
                  static u32 key = 1; if (key == 1) { const char* e = getenv("SNC_TICKPROBE_KEY"); key = e ? (u32)strtoul(e, NULL, 16) : 0; }
                  if (key == p->atomic) { fprintf(stderr, "tpkey: field %llu tick %u", (unsigned long long)vi_fields(), r32(0x803EE16Cu));
                      for (int b = 0; b < 6; b++) fprintf(stderr, " %.3f %.3f %.3f", fbe(p->palette + 64 * b + 48), fbe(p->palette + 64 * b + 52), fbe(p->palette + 64 * b + 56));
                      fprintf(stderr, "%c", 10); } } }
    p->ground = kart_ground(p->ltm);
    {   void packsizes_skin(u32 atomic, u8* ltm, u8* palette); packsizes_skin(p->atomic, p->ltm, p->palette); }   /* (packs' sizes) */
    p->hat = hat_of_atomic(p->atomic, p->frame, &p->ctype);
    return true;
}

/* hook 0x80287AB8: true = handled (returns to the caller) */
bool skin_begin(CPUState* c) {
    mode_init();
    if (!g_mode || !g_gfx_on) return false;
    if (g_mode == 2) {
        g_vpending = eligible(c, &g_vpay);
        return false;
    }
    if (g_mode == 3) {                       /* check: the guest loops run (same timing); see skin_after */
        g_cslot = g_pay_n % SLOTS;
        g_pay_seq[g_cslot] = g_pay_n++ & 0xFFFFFFu;
        g_vpending = eligible(c, &g_pay[g_cslot]);
        return false;
    }
    u32 seq = g_pay_n & 0xFFFFFFu, slot = g_pay_n % SLOTS;
    if (!eligible(c, &g_pay[slot])) return false;
    g_pay_n++;
    g_pay_seq[slot] = seq;
    snc_gx_gather8(c, 0x61u);
    snc_gx_gather32(c, (0x77u << 24) | seq);
    st_native++;
    c->pc = c->lr;
    return true;
}

/* hook 0x80287C9C (after the guest's loops): verify */
void skin_after(CPUState* c) {
    if (g_mode == 3 && g_vpending) {
        /* check mode: the guest's posed arrays are cleared and the decode thread skins them again from the payload
           (BP 0x77 in the stream right here) - frames must match a run without native skinning, which tests that
           the native result is in place before the character's draws */
        g_vpending = false;
        const SkinPayload* p = &g_pay[g_cslot];
        u8* po = gp(p->pos_out);
        u8* no = gp(p->nrm_out);
        if (po) memset(po, 0, (size_t)p->count * 12);
        if (no) memset(no, 0, (size_t)p->count * 12);
        snc_gx_gather8(c, 0x61u);
        snc_gx_gather32(c, (0x77u << 24) | g_pay_seq[g_cslot]);
        st_native++;
        return;
    }
    if (g_mode != 2 || !g_vpending) return;
    g_vpending = false;
    size_t n = (size_t)g_vpay.count * 12;
    g_vbuf = (u8*)realloc(g_vbuf, 2 * n);
    st_flagged += skin_run(&g_vpay, g_vbuf, g_vbuf + n);
    st_verify++;
    const u8* gpos = gp(g_vpay.pos_out);
    const u8* gnrm = gp(g_vpay.nrm_out);
    bool bad = !gpos || !gnrm || memcmp(gpos, g_vbuf, n) || memcmp(gnrm, g_vbuf + n, n);
    if (bad && st_bad++ < 10) {
        u32 k = 0;
        while (k < n && gpos && gpos[k] == g_vbuf[k]) k++;
        u32 kn = 0;
        while (kn < n && gnrm && gnrm[kn] == g_vbuf[n + kn]) kn++;
        fprintf(stderr, "SKINV type %u count %u: positions differ from byte %u, normals from byte %u (of %u)%c",
                g_vpay.type, g_vpay.count, k, kn, (u32)n, 10);
    }
}

/* gx.c: the BP 0x77 marker was decoded */
void skin_forward(u32 seq) {
    seq &= 0xFFFFFFu;
    u32 slot = seq % SLOTS;
    if (g_pay_seq[slot] != seq) { st_overrun++; return; }        /* overwritten: the game thread ran a ring ahead */
    gfxq_skin(&g_pay[slot], sizeof(SkinPayload));
}

void skin_report(void) {
    if (st_native || st_verify)
        printf("native skinning: %llu calls off-thread (%llu on the GPU, %llu palettes sent again, %llu stale entries dropped, %llu ring overruns), %llu verified (%llu differ), %llu vertices with FP flags\n",
               (unsigned long long)st_native, (unsigned long long)st_gpu, (unsigned long long)st_repal, (unsigned long long)st_stale, (unsigned long long)st_overrun,
               (unsigned long long)st_verify, (unsigned long long)st_bad, (unsigned long long)st_flagged);
}

/* netplay (net.c): the payload sequence number goes into the GX stream (guest RAM) with every native call */
void skin_port(void (*add)(void*, size_t)) { add(&g_pay_n, sizeof g_pay_n); }

/* (tests) SNC_TICKPROBE=<field>: which drawn objects change only on the game's logic ticks (60 a second) and which
   between them too. kind 0 = a skinned atomic's palette, 1 = a rigid atomic's world matrix (natom.c); key = the
   atomic / matrix address, h = a hash of what is drawn. At that field: a table of the objects that changed. */
void tickprobe(int kind, u32 key, u64 h, const float* pos) {
    static int on = -1; static u64 at;
    if (on < 0) { const char* e = getenv("SNC_TICKPROBE"); on = e && *e; at = on ? strtoull(e, NULL, 10) : 0; }
    if (!on) return;
    enum { N = 2048 };
    static struct { u32 key; int kind; u64 h; u32 tick; u32 calls, ct, cn, same, pt, pn, rev; float p[3], d, dt, dn, v[3]; } t[N];
    static int done;
    u32 tick = r32(0x803EE16Cu);
    u32 i = (key * 2654435761u >> 21) % N;
    for (int k = 0; k < N && t[i].key && (t[i].key != key || t[i].kind != kind); k++) i = (i + 1) % N;
    if (!t[i].key) { t[i].key = key; t[i].kind = kind; t[i].h = h; t[i].tick = tick; }
    if (t[i].key == key && t[i].kind == kind) {
        t[i].calls++;
        if (h != t[i].h) { if (tick != t[i].tick) t[i].ct++; else t[i].cn++; }
        else t[i].same++;
        if (pos && t[i].calls > 1 && (pos[0] != t[i].p[0] || pos[1] != t[i].p[1] || pos[2] != t[i].p[2])) {
            if (tick != t[i].tick) t[i].pt++; else t[i].pn++;
            float dx = pos[0] - t[i].p[0], dy = pos[1] - t[i].p[1], dz = pos[2] - t[i].p[2], m = sqrtf(dx * dx + dy * dy + dz * dz); t[i].d += m;
            if (tick != t[i].tick) t[i].dt += m; else t[i].dn += m;
            if (dx * t[i].v[0] + dy * t[i].v[1] + dz * t[i].v[2] < 0) t[i].rev++;      /* went back against the last step */
            t[i].v[0] = dx; t[i].v[1] = dy; t[i].v[2] = dz; }
        {   static u32 tk = 1; if (tk == 1) { const char* e = getenv("SNC_TICKPROBE_TRACE"); tk = e ? (u32)strtoul(e, NULL, 16) : 0; }
            if (tk && key == tk && pos) fprintf(stderr, "tptrace: field %llu tick %u kind %d %.3f %.3f %.3f%c", (unsigned long long)vi_fields(), tick, kind, pos[0], pos[1], pos[2], 10); }
        t[i].h = h; t[i].tick = tick;
        if (pos) memcpy(t[i].p, pos, 12);
    }
    if (!done && vi_fields() >= at) {
        done = 1;
        fprintf(stderr, "tickprobe at field %llu (tick %u): kind key calls changed-on-tick changed-between same pos%c", (unsigned long long)vi_fields(), tick, 10);
        for (u32 k = 0; k < N; k++) if (t[k].key && (t[k].ct || t[k].cn))
            fprintf(stderr, "tickprobe: %d %08X %u %u %u %u  %.1f %.1f %.1f  pos-on-tick %u pos-between %u moved %.1f on-tick %.1f between %.1f back %u%c", t[k].kind, t[k].key, t[k].calls, t[k].ct, t[k].cn, t[k].same, t[k].p[0], t[k].p[1], t[k].p[2], t[k].pt, t[k].pn, t[k].d, t[k].dt, t[k].dn, t[k].rev, 10);
    }
}
