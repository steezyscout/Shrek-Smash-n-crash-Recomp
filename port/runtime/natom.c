/* Native renderer stage 2: RenderWare's default atomic pipeline (render callback 0x80138750) by capture and replay.

   The callback's first part stays guest code (frame stamp, the atomic's LTM or a world sector's camera-relative
   matrix in r27). At 0x801388B4 - before the vertex format (0x80138A9C), matrices (0x800F3B88), material colour /
   lighting (0x801393D0) and per-mesh texture / alpha compare / colour / display-list calls - the hook takes over:
   - the first time a key is seen (instance data, flags, materials, textures, the globals the material code reads),
     the guest code runs, bracketed by stream markers written through the gather pipe (BP 0x7B = key id at the
     start, BP 0x7A at the end, so they sit in the GX stream exactly around the guest's own commands); the decode
     thread (gfx_queue.c) records the effective GX state at each display-list call (gx.c forwards the calls);
   - later, the guest code is skipped (it continues at the callback's epilogue 0x80138A08): a payload with the key
     id and this frame's matrices goes into the stream (BP 0x7C = payload slot, forwarded in order by gx.c), and the
     decode thread replays the recorded state with them, calls the display lists, and restores every register it
     changed. The game's GX shadow state and RenderWare's state caches never saw the replay, so they stay consistent
     with the hardware state. The one memory effect of the skipped code that is not a cache - the raster's
     "last used frame" stamp written by the texture code 0x800F9288 - is written here.
   The matrices are computed exactly as the guest does: RwMatrixMultiply 0x800E2024 (paired singles) through the
   port's own instruction helpers on a scratch CPU state, then 0x800F3B88's GX layout (rows 0 and 2 negated).

   SNC_NATOM: learn (capture every call, report the registers written), verify (capture every call, compare with
   the first capture of the same key and with the native matrices), check (the guest code runs - same timing -
   but replays draw instead of it: frames must match), 0 (off), default: replay. */
#include "machine.h"
#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_cpu.h"
#include "generated.h"
#undef mem_read32
#undef mem_write32

void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);
extern u8 g_snc_hook_goto;
void gfxq_natom(const void* payload, u32 bytes);

static int g_mode = -1;                   /* 0 off, 1 learn, 2 replay, 3 verify */
static bool g_capturing;
static u64 st_begin, st_capture, st_replay, st_resets, st_colkey, st_colkey_new, st_nocol_new;

#define R13 0x803F58A0u
static inline u8* gp(u32 ea) { u32 o = ea - 0x80000000u; return o < SNC_RAM_SIZE ? SNC_RAM + o : NULL; }
static inline u32 r32(u32 ea) { u8* p = gp(ea); if (!p) return 0; u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline u16 r16(u32 ea) { u8* p = gp(ea); if (!p) return 0; return (u16)(p[0] << 8 | p[1]); }
static inline void w16(u32 ea, u16 v) { u8* p = gp(ea); if (p) { p[0] = (u8)(v >> 8); p[1] = (u8)v; } }
static inline void w32(u32 ea, u32 v) { u8* p = gp(ea); if (p) { v = __builtin_bswap32(v); memcpy(p, &v, 4); } }
static inline float rf(u32 ea) { u32 v = r32(ea); float f; memcpy(&f, &v, 4); return f; }

static void marker(CPUState* c, u32 reg, u32 data) {
    snc_gx_gather8(c, 0x61u);
    snc_gx_gather32(c, (reg << 24) | (data & 0xFFFFFFu));
}

/* ---- key ---- */
/* 8 bytes a step (the byte-wise FNV it replaced was 8% of the game thread in a race): multiply-xor-rotate on
   64-bit words, the tail byte by byte, the length mixed in */
static u64 h64(u64 h, const void* p, size_t n) {
    const u8* b = (const u8*)p;
    h ^= n * 0x9E3779B97F4A7C15ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        u64 v;
        memcpy(&v, b + i, 8);
        h = (h ^ (v * 0xC2B2AE3D27D4EB4Full)) * 0x9E3779B97F4A7C15ull;
        h = (h << 31) | (h >> 33);
    }
    for (; i < n; i++) { h ^= b[i]; h *= 0x100000001B3ull; }
    return h ^ (h >> 29);
}
static u64 hmem(u64 h, u32 ea, u32 n) {
    u8* p = gp(ea);
    if (!p || ea - 0x80000000u + n > SNC_RAM_SIZE) return h64(h, &ea, 4);
    return h64(h, p, n);
}
/* everything the skipped code reads: r26 (vertex format descriptor), the render context r29 (+0 instance header,
   +4 mesh header, +8 flags, +12 / +28 / +32), the instance header (array table, display-list table), the meshes'
   materials and their textures / rasters, and the two colour globals 0x801393D0 reads */
/* debug (SNC_NATOM_KEYDBG=1): which part of an atomic's key changes between its calls (per instance header) */
static struct { u32 hdr; u64 comp[8]; u32 word[48]; } g_kd[4096];
static u64 g_kd_changes[8], g_kd_word[48];
static void keydbg(CPUState* c) {
    static int on = -1;
    if (on < 0) on = getenv("SNC_NATOM_KEYDBG") != NULL;
    if (!on) return;
    u32 desc = c->gpr[26] ? c->gpr[26] : 0x8036F410u, ctx = c->gpr[29];
    u32 hdr = r32(ctx), mh = r32(ctx + 4), flags = r32(ctx + 8);
    u32 narr = r32(hdr + 32), nmesh = r16(mh + 4);
    if (narr > 16 || nmesh > 64) return;
    u64 comp[8] = {0};
    comp[0] = hmem(1, desc, 32);
    comp[1] = hmem(1, ctx, 40);
    comp[2] = hmem(hmem(1, hdr, 24), hdr + 28, 8 + 8 * narr + 8 * nmesh + 16);
    comp[3] = hmem(1, mh, 16 + 12 * nmesh);
    for (u32 i = 0; i < nmesh; i++) {
        u32 mat = r32(mh + 16 + 12 * i + 8);
        comp[4] = hmem(comp[4] ? comp[4] : 1, mat, 24);
        u32 tex = r32(mat);
        if (tex && (flags & 0x84)) {
            comp[5] = hmem(comp[5] ? comp[5] : 1, tex, 0x58);
            u32 ras = r32(tex);
            if (ras) comp[6] = hmem(hmem(comp[6] ? comp[6] : 1, ras, 0x40), r32(ras) + r32(R13 - 27160), 48);
        }
    }
    comp[7] = hmem(hmem(1, R13 - 20368, 8), R13 - 27148, 8);
    u32 words[48];                                     /* ctx 10 words, material 0 6 words, texture 0 22 words, raster 10 */
    for (int i = 0; i < 48; i++) words[i] = 0;
    for (int i = 0; i < 10; i++) words[i] = r32(ctx + 4 * i);
    u32 mat0 = nmesh ? r32(mh + 16 + 8) : 0;
    for (int i = 0; i < 6; i++) words[10 + i] = mat0 ? r32(mat0 + 4 * i) : 0;
    u32 tex0 = mat0 ? r32(mat0) : 0;
    for (int i = 0; i < 22; i++) words[16 + i] = tex0 ? r32(tex0 + 4 * i) : 0;
    u32 ras0 = tex0 ? r32(tex0) : 0;
    for (int i = 0; i < 10; i++) words[38 + i] = ras0 ? r32(ras0 + 4 * i) : 0;
    u32 slot = (hdr >> 3) & 4095;
    if (g_kd[slot].hdr == hdr) {
        for (int k = 0; k < 8; k++) if (g_kd[slot].comp[k] != comp[k]) g_kd_changes[k]++;
        for (int i = 0; i < 48; i++) if (g_kd[slot].word[i] != words[i]) g_kd_word[i]++;
    }
    g_kd[slot].hdr = hdr;
    memcpy(g_kd[slot].comp, comp, sizeof comp);
    memcpy(g_kd[slot].word, words, sizeof words);
}
void natom_keydbg_report(void) {
    static const char* nm[8] = {"desc", "ctx", "header", "meshes", "materials", "textures", "rasters", "globals"};
    for (int k = 0; k < 8; k++) if (g_kd_changes[k]) fprintf(stderr, "key part %s changed %llu times%c", nm[k], (unsigned long long)g_kd_changes[k], 10);
    for (int i = 0; i < 48; i++) if (g_kd_word[i]) fprintf(stderr, "  word %s+%d changed %llu times%c", i < 10 ? "ctx" : i < 16 ? "mat" : i < 38 ? "tex" : "ras",
                                                         4 * (i < 10 ? i : i < 16 ? i - 10 : i < 38 ? i - 16 : i - 38), (unsigned long long)g_kd_word[i], 10);
}
/* withcol = false: the materials' colours (+4) are left out - they animate (fades, flashes) and become a payload
   parameter, unless the key's colour callback is 0x80139088 (colour x light into TEV colour registers) */
/* The key's bytes are gathered into one buffer and hashed once with 4 independent multiply lanes (h64 is a
   single serial multiply chain, ~1.2% of a race on its own). Atomic keys live only for the run (no file holds
   them), so this hash need not match h64; rigid_key (model packs: keys on disk) keeps h64. */
static u8 g_kb[20480];
static u32 g_kn;
static inline void kadd(u32 ea, u32 n) {
    u8* p = gp(ea);
    if (g_kn + n + 4 > sizeof g_kb) n = 0;                   /* cannot happen (64 meshes max): hash the address */
    if (!n || !p || ea - 0x80000000u + n > SNC_RAM_SIZE) { memcpy(g_kb + g_kn, &ea, 4); g_kn += 4; return; }
    memcpy(g_kb + g_kn, p, n);
    g_kn += n;
}
static inline u64 rotl64(u64 x, int r) { return (x << r) | (x >> (64 - r)); }
static u64 hash4(const u8* p, u32 n) {
    const u64 K1 = 0x9E3779B97F4A7C15ull, K2 = 0xC2B2AE3D27D4EB4Full;
    u64 a = K1 ^ n, b = K2, c = 0x165667B19E3779F9ull, d = 0x27D4EB2F165667C5ull;
    u32 i = 0;
    u64 v[4];
    for (; i + 32 <= n; i += 32) {
        memcpy(v, p + i, 32);
        a = rotl64(a ^ v[0] * K2, 31) * K1; b = rotl64(b ^ v[1] * K2, 31) * K1;
        c = rotl64(c ^ v[2] * K2, 31) * K1; d = rotl64(d ^ v[3] * K2, 31) * K1;
    }
    memset(v, 0, sizeof v);
    memcpy(v, p + i, n - i);
    a = rotl64(a ^ v[0] * K2, 31) * K1; b = rotl64(b ^ v[1] * K2, 31) * K1;
    c = rotl64(c ^ v[2] * K2, 31) * K1; d = rotl64(d ^ v[3] * K2, 31) * K1;
    u64 h = a ^ rotl64(b, 17) ^ rotl64(c, 29) ^ rotl64(d, 43);
    h = (h ^ (h >> 33)) * K2;
    return h ^ (h >> 29);
}
static u64 atom_key(CPUState* c, bool withcol) {
    u32 desc = c->gpr[26] ? c->gpr[26] : 0x8036F410u, ctx = c->gpr[29];
    g_kn = 0;
    kadd(desc, 22);                 /* the bytes 0x80138A9C reads: component types / fractions 0..21 (more change per frame) */
    kadd(ctx, 40);
    u32 hdr = r32(ctx), mh = r32(ctx + 4), flags = r32(ctx + 8);
    u32 narr = r32(hdr + 32), nmesh = r16(mh + 4);
    if (narr > 16 || nmesh > 64) return 0;
    kadd(hdr, 24);                                           /* +24: the callback's frame stamp (not hashed) */
    kadd(hdr + 28, 8 + 8 * narr + 8 * nmesh + 16);
    kadd(mh, 16 + 12 * nmesh);
    for (u32 i = 0; i < nmesh; i++) {
        u32 mat = r32(mh + 16 + 12 * i + 8);
        if (withcol) kadd(mat, 24);
        else { kadd(mat, 4); kadd(mat + 8, 16); }
        u32 tex = r32(mat);
        if (tex && (flags & 0x84)) {
            kadd(tex, 0x58);
            u32 ras = r32(tex);
            if (ras) { kadd(ras, 0x40); kadd(r32(ras) + r32(R13 - 27160), 48); }
        }
    }
    kadd(R13 - 20368, 8);
    kadd(R13 - 27148, 8);
    kadd(0x8036EF78u + 64, 16);                              /* alpha-compare parameters of 0x800F67E4 (fading) */
    u64 h = hash4(g_kb, g_kn);
    return h ? h : 1;
}

/* key -> id; seen = a capture of it has been queued */
#define KEYS 65536
typedef struct { u64 key; u32 id, caps, cb; bool colkey; u8 mk; int model; u64 mkey; } KeyEnt;   /* mk: model key made */
static KeyEnt* g_keys;                    /* KEYS entries, write-watched (net.c fast state: a tick changes few pages) */
static void keys_alloc(void) {
    void* net_alloc_watched(size_t);
    if (!g_keys) g_keys = (KeyEnt*)net_alloc_watched(KEYS * sizeof(KeyEnt));
}
static u32 g_nids;
static KeyEnt* g_cur;                     /* the colourless key entry of the capture running now (hook 0x80138908) */
static KeyEnt* key_slot(u64 key) {
    keys_alloc();
    u32 i = (u32)(key ^ (key >> 32)) & (KEYS - 1);
    for (u32 k = 0; k < KEYS; k++, i = (i + 1) & (KEYS - 1)) {
        if (g_keys[i].key == key) return &g_keys[i];
        if (!g_keys[i].key) {
            if (g_nids >= 0xFFFFFF) return NULL;
            g_keys[i].key = key; g_keys[i].id = ++g_nids;
            return &g_keys[i];
        }
    }
    return NULL;
}

/* ---- model packs (nmodel.c): rigid models ----
   A rigid model's KEY is a hash of its geometry as instanced for GX - the position array's bytes and the display
   lists' bytes - and its meshes' texture names (contents only: the same in every run, wherever the heap put them). The instance header (r29 +0):
   +8 size of the instance block, +32 number of arrays, then per array {base, attribute word: attribute << 24 |
   stride << 16 | ...} (attribute 9 = position), then per mesh {display list, size}. An array runs to the next
   array or display list of the block (or its end). */
#include "nmodel.h"
static u64 rigid_key(CPUState* c) {
    u32 ctx = c->gpr[29], hdr = r32(ctx), mh = r32(ctx + 4);
    u32 narr = r32(hdr + 32), nmesh = r16(mh + 4), size = r32(hdr + 8);
    if (!hdr || narr > 16 || nmesh > 64 || !nmesh || size > 0x400000) return 0;
    u32 starts[96], ns = 0, pos = 0, pos_attr = 0;
    for (u32 i = 0; i < narr; i++) {
        u32 b = r32(hdr + 36 + 8 * i), at = r32(hdr + 40 + 8 * i);
        starts[ns++] = b;
        if ((at >> 24) == 9) { pos = b; pos_attr = at; }
    }
    for (u32 i = 0; i < nmesh; i++) starts[ns++] = r32(hdr + 36 + 8 * narr + 8 * i);
    if (!pos) return 0;
    u32 end = hdr + size;
    for (u32 i = 0; i < ns; i++) if (starts[i] > pos && starts[i] < end) end = starts[i];
    if (end <= pos || end - pos > 0x200000) return 0;
    u64 h = h64(0x9E3779B97F4A7C15ull, &pos_attr, 4);
    h = hmem(h, pos, end - pos);
    for (u32 i = 0; i < nmesh; i++) {
        u32 dl = r32(hdr + 36 + 8 * narr + 8 * i), n = r32(hdr + 40 + 8 * narr + 8 * i);
        if (n > 0x100000) return 0;
        h = hmem(h, dl, n);
        /* the texture's name (RwTexture +0x10, 32 bytes): one mesh is drawn with several textures (colour variants) */
        u32 mat = r32(mh + 16 + 12 * i + 8), tex = mat ? r32(mat) : 0;
        if (tex) h = hmem(h, tex + 0x10, 32);
    }
    return h ? h : 1;
}
/* the rigid-model marker (BP 0x76): slot + 1 of {key, model} before the atomic's commands, 0 after; sent only for
   a model the packs replace or while dumping, so nothing changes without them */
#define RSLOTS 4096
static struct { u64 key; int model; } g_rig[RSLOTS];
static u32 g_rig_n;
static bool rigid_marker(CPUState* c, KeyEnt* e) {
    if (!nmodel_any() && !nmodel_dumping()) return false;  /* no packs: no keys made, nothing sent */
    if (!e->mk) { e->mk = 1; e->mkey = rigid_key(c); e->model = e->mkey ? nmodel_find(e->mkey) : -1; }
    if (!e->mkey || (e->model < 0 && !nmodel_dumping())) return false;
    u32 slot = g_rig_n++ & (RSLOTS - 1);
    g_rig[slot].key = e->mkey; g_rig[slot].model = e->model;
    marker(c, 0x76, slot + 1);
    return true;
}
static bool g_rig_open;
void gfxq_rigid(u64 key, int model, bool on);
void rigid_forward(u32 data) {                          /* gx.c, in stream order */
    if (!data) { gfxq_rigid(0, -1, false); return; }
    u32 slot = (data - 1) & (RSLOTS - 1);
    gfxq_rigid(g_rig[slot].key, g_rig[slot].model, true);
}

/* ---- matrices: RwMatrixMultiply 0x800E2024 instruction by instruction, then the GX layout of 0x800F3B88 ----
   Every multiplier is a single (psl loads singles, the paired-single results are singles), so the helpers without
   the force-25-bit step apply (snc_cpu.h *_t, F1 float typing): same values. */
static void psl(CPUState* s, int r, u32 ea, bool w) { s->fpr[r] = (f64)rf(ea); s->ps1[r] = w ? 1.0 : (f64)rf(ea + 4); }
static void pst(const CPUState* s, int r, float* out, bool w) { out[0] = (float)s->fpr[r]; if (!w) out[1] = (float)s->ps1[r]; }
static void rw_mul(CPUState* s, float* d, u32 a, u32 b) {           /* d[16] = a * b (RwMatrix) */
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
    pst(s, 13, d + 4, 0);
    snc_ps_muls_t(s, 12, 8, 0, 0, 0);
    psl(s, 9, b + 24, 1);
    pst(s, 30, d + 8, 0);
    snc_ps_muls_t(s, 13, 8, 2, 0, 0);
    psl(s, 10, b + 40, 1);
    snc_ps_madds_t(s, 12, 9, 0, 12, 1, 0);
    snc_ps_madds_t(s, 11, 8, 6, 11, 0, 0);
    snc_ps_muls_t(s, 30, 8, 4, 0, 0);
    pst(s, 31, d + 12, 0);
    snc_ps_madds_t(s, 13, 9, 2, 13, 1, 0);
    snc_ps_madds_t(s, 11, 9, 6, 11, 1, 0);
    snc_ps_madds_t(s, 12, 10, 1, 12, 0, 0);
    snc_ps_madds_t(s, 8, 9, 4, 30, 1, 0);
    snc_ps_madds_t(s, 13, 10, 3, 13, 0, 0);
    pst(s, 12, d + 2, 1);
    snc_ps_madds_t(s, 11, 10, 7, 11, 0, 0);
    snc_ps_madds_t(s, 8, 10, 5, 8, 0, 0);
    pst(s, 13, d + 6, 1);
    pst(s, 8, d + 10, 1);
    pst(s, 11, d + 14, 1);
}
/* d[16] as RwMatrix (right xyz, -, up xyz, -, at xyz, -, pos xyz, -) in the float slots the stores used:
   psq_st at 0 / 16 / 32 / 48 write x, y; at 8 / 24 / 40 / 56 write z (the flags word at 12 is not needed) */

#define SLOTS 65536
static NAtomPayload g_pay[SLOTS];
static u32 g_pay_n;

static void gx_matrices(CPUState* c, NAtomPayload* p) {
    static CPUState s;                                       /* scratch: the guest's FPRs / FPSCR are not touched */
    /* only what the float helpers read (rw_mul loads every FPR it uses first): FPSCR (rounding, NI), and for the
       out-of-line paths MSR / HID2. Was a copy of the whole state (~3.5 KB) per atomic. */
    s.fpscr = c->fpscr; s.msr = c->msr; s.hid2 = c->hid2;
    float m[16];
    const u32 view = 0x8036EF34u;
    u32 ltm = c->gpr[27];
    float v[16];
    if (ltm) {
        float t[16];
        rw_mul(&s, t, ltm, view);
        /* rw_mul stores right.xy at 0..1, up.xy 4..5, at.xy 8..9, pos.xy 12..13 and z at 2, 6, 10, 14 */
        memcpy(v, t, sizeof v);
    } else {
        for (int i = 0; i < 4; i++) { v[4 * i] = rf(view + 16 * i); v[4 * i + 1] = rf(view + 16 * i + 4); v[4 * i + 2] = rf(view + 16 * i + 8); }
    }
    /* 0x800F3B88: row 0 = -(x of right, up, at, pos), row 1 = y, row 2 = -z */
    for (int col = 0; col < 4; col++) {
        m[0 * 4 + col] = -v[4 * col + 0];
        m[1 * 4 + col] = v[4 * col + 1];
        m[2 * 4 + col] = -v[4 * col + 2];
    }
    memcpy(p->pos, m, 12 * 4);
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) p->nm[3 * r + k] = m[4 * r + k];
}

static void init_mode(void) {
    const char* e = getenv("SNC_NATOM");
    g_mode = !e ? 2 : !strcmp(e, "learn") ? 1 : !strcmp(e, "verify") ? 3 : !strcmp(e, "check") ? 4 : atoi(e) ? 2 : 0;
    extern bool g_natom_check;
    g_natom_check = g_mode == 4;
    extern bool g_natom_replay;
    g_natom_replay = g_mode == 2;
}

/* hook 0x801388B4: true = handled (the callback continues at its epilogue 0x80138A08) */
/* this call's payload: key id, normal flag, the matrices, material colours for the colour-into-XF callbacks */
static u32 payload(CPUState* c, KeyEnt* e, KeyEnt* e0) {
    u32 slot = g_pay_n++ & (SLOTS - 1);
    NAtomPayload* p = &g_pay[slot];
    p->id = e->id;
    {   void tickprobe(int kind, u32 key, u64 h, const float* pos);   /* (tests) SNC_TICKPROBE */
        static int tp = -1; if (tp < 0) tp = getenv("SNC_TICKPROBE") != NULL;
        u32 l = c->gpr[27];
        if (tp && l) { float q[3] = {rf(l + 48), rf(l + 52), rf(l + 56)}; tickprobe(1, l, hmem(0, l, 64), q); } }
    p->nrm = (r32(c->gpr[29] + 8) & 0x10) != 0;
    gx_matrices(c, p);
    p->ncol = 0;
    if (e0->cb == 0x80139318u || e0->cb == 0x8013927Cu) {      /* material colour straight into XF 0x100C */
        u32 mh = r32(c->gpr[29] + 4), nmesh = r16(mh + 4);
        if (nmesh <= 16) {
            p->nrm |= 2u;
            p->ncol = nmesh;
            for (u32 i = 0; i < nmesh; i++) p->col[i] = r32(r32(mh + 16 + 12 * i + 8) + 4);
        }
    }
    return slot;
}
static bool rigid_marker(CPUState* c, KeyEnt* e0);
/* replay: the raster stamps of the texture code (0x800F9288: halfword frame counter at +48 of the raster's
   extension), then the payload marker */
static void replay(CPUState* c, KeyEnt* e0, u32 slot) {
    u32 ctx = c->gpr[29], flags = r32(ctx + 8);
    if (flags & 0x84) {
        u32 mh = r32(ctx + 4), nmesh = r16(mh + 4);
        u16 frame = r16(R13 - 31312);
        for (u32 i = 0; i < nmesh; i++) {
            u32 tex = r32(r32(mh + 16 + 12 * i + 8));
            if (!tex) tex = r32(R13 - 27148);
            u32 ras = r32(tex);
            if (ras) w16(r32(ras) + r32(R13 - 27160) + 48, frame);
        }
    }
    bool rig = rigid_marker(c, e0);
    marker(c, 0x7C, slot);
    if (rig) marker(c, 0x76, 0);
    st_replay++;
}
/* NATIVE RENDERER stage 1 (natdraw.c): the render callback's start done natively (r26 / r27 / r29 set), replay
   right away if this key's state is already captured; false = nothing done (the guest callback runs, capturing) */
bool natom_replay_direct(CPUState* c) {
    if (g_mode < 0) init_mode();
    if (g_mode != 2 || !g_gfx_on || g_nids >= 60000) return false;
    u64 key0 = atom_key(c, false);
    KeyEnt* e0 = key0 ? key_slot(key0) : NULL;
    if (!e0) return false;
    KeyEnt* e = e0;
    if (e0->colkey) { u64 k1 = atom_key(c, true); e = k1 ? key_slot(k1 ^ 0x5bd1e995ull) : NULL; if (!e) return false; }
    if (e->caps < 2) return false;
    if (e0->colkey) st_colkey++;
    st_begin++;
    e->caps++;
    replay(c, e0, payload(c, e, e0));
    return true;
}

/* F7 (harness.c): a savestate loaded while the game runs; its RAM was made with other keys, so the table starts
   over at the next atomic, as a fresh process would */
static bool g_keys_restart;
void natom_after_load(void) { g_keys_restart = true; }

bool natom_begin(CPUState* c) {
    if (g_mode < 0) init_mode();
    if (!g_mode || !g_gfx_on) return false;
    st_begin++;
    if (g_mode == 1) { marker(c, 0x7B, 0); g_capturing = true; st_capture++; return false; }
    if (g_nids >= 60000 || g_keys_restart) {                 /* full (animated materials make one-off keys), or a
                                                                savestate was loaded while running: start over; the
                                                                decode thread drops its recipes at the marker */
        keys_alloc(); memset(g_keys, 0, KEYS * sizeof(KeyEnt));
        g_nids = 0;
        g_keys_restart = false;
        marker(c, 0x78, 0);
        st_resets++;
    }
    keydbg(c);
    {   /* SNC_MESHINVTEST=n (tests): every nth call invalidates this atomic's instance block in the mesh cache, as
           an in-place re-instance would */
        static int every = -1;
        static u64 calls;
        if (every < 0) { const char* e = getenv("SNC_MESHINVTEST"); every = e ? atoi(e) : 0; }
        if (every > 0 && ++calls % (u64)every == 0) {
            void gfxq_mesh_invalidate(u32 addr, u32 size);
            u32 res = r32(c->gpr[29]), size = r32(res + 8);
            if (size && size <= 0x400000u) gfxq_mesh_invalidate(res, size + 24);
        }
    }
    u64 key0 = atom_key(c, false);
    KeyEnt* e0 = key0 ? key_slot(key0) : NULL;
    if (!e0) return false;
    KeyEnt* e = e0;
    if (e0->colkey) { u64 k1 = atom_key(c, true); e = k1 ? key_slot(k1 ^ 0x5bd1e995ull) : NULL; if (!e) return false; st_colkey++; if (!e->caps) st_colkey_new++; }
    else if (!e0->caps) st_nocol_new++;
    u32 slot = payload(c, e, e0);
    /* capture (verify: always, with the native matrices); replay from the third call of a key on, with the latest
       capture (a key's first capture can differ: one material colour did on its first frame) - a deterministic
       choice, made on the game thread only */
    if (g_mode >= 3 || e->caps++ < 2) {
        if (g_mode >= 3) marker(c, 0x79, slot);
        g_rig_open = rigid_marker(c, e0);
        w32(0x8036EFB4u, 0xFFFFFFFFu);      /* RenderWare's alpha-compare cache (0x800F67E4): a capture writes it */
        marker(c, 0x7B, e->id);
        g_capturing = true;
        g_cur = e0;
        st_capture++;
        return false;
    }
    replay(c, e0, slot);
    c->pc = 0x80138A08u;
    g_snc_hook_goto = 1;
    return true;
}

/* hook 0x80138908 (in a capture, right after 0x801393D0 chose the material colour callback, r26): remember it;
   0x80139088 puts colour x light into TEV colour registers, so its keys keep the materials' colours */
void natom_cb(CPUState* c) {
    if (!g_capturing || !g_cur) return;
    g_cur->cb = c->gpr[26];
    if (c->gpr[26] == 0x80139088u) g_cur->colkey = true;
}

/* hook 0x80138A08: the callback's epilogue */
void natom_end(CPUState* c) {
    if (g_capturing) { marker(c, 0x7A, 0); g_capturing = false; g_cur = NULL; }
    if (g_rig_open) { marker(c, 0x76, 0); g_rig_open = false; }
}

/* gx.c: a payload marker (BP 0x79 / 0x7C) was decoded: its payload goes to the decode thread in stream order */
void natom_forward(u32 reg, u32 slot) {
    NAtomPayload p = g_pay[slot & (SLOTS - 1)];
    p.nrm |= reg == 0x7C ? 0x100u : 0u;                      /* 0x100: replay (else: verify payload of a capture) */
    gfxq_natom(&p, sizeof p);
}

/* hooks 0x8012825C / 0x801282EC (in the pipeline's second callback 0x801281B4): RenderWare is about to re-instance
   an atomic's instance data IN PLACE - a geometry locked since it was instanced (0x80127F48), or a morph target
   interpolation (0x80129474). r30 = the instance data (RwResEntry + 24; the entry's size at RwResEntry + 8). The
   game has waited for a draw-sync token just before, so nothing drawn earlier still needs the old data; the mesh
   cache (gfx_queue.c) drops the block's display lists. */
static u64 st_reinst;
void gfxq_mesh_invalidate(u32 addr, u32 size);
void natom_reinstance(CPUState* c) {
    u32 res = c->gpr[30] - 24, size = r32(res + 8);
    st_reinst++;
    if (size && size <= 0x400000u) gfxq_mesh_invalidate(res, size + 24);
}
void natom_report(void) {
    if (st_reinst) printf("native atomics: %llu in-place re-instances%c", (unsigned long long)st_reinst, 10);
    if (st_begin) fprintf(stderr, "native atomics keys: colour-keyed calls %llu (new %llu), new colourless %llu%c",
                          (unsigned long long)st_colkey, (unsigned long long)st_colkey_new, (unsigned long long)st_nocol_new, 10);
    natom_keydbg_report();
    if (st_begin) printf("native atomics: %llu calls, %llu captured, %llu replayed, %u keys, %llu resets\n",
                         (unsigned long long)st_begin, (unsigned long long)st_capture, (unsigned long long)st_replay, g_nids,
                         (unsigned long long)st_resets);
}

/* netplay (net.c): state of this module that decides what the guest executes (a key's capture count picks capture
   = guest code or replay = skipped, so different cycles) or what goes into the GX stream in guest RAM (payload /
   rigid-model slot numbers in the markers). Not in savestates (the file format stays); net.c keeps a copy with
   every restore point and puts it back on a rollback. */
void natom_port(void (*add)(void*, size_t)) {
    add(&g_nids, sizeof g_nids); add(&g_pay_n, sizeof g_pay_n);
    add(&g_rig_n, sizeof g_rig_n); add(g_rig, sizeof g_rig);
}
/* the key table (2.6 MB): a write-watched region (net.c), only its changed pages are kept per tick */
void natom_watch(void (*add)(void*, size_t)) { keys_alloc(); add(g_keys, KEYS * sizeof(KeyEnt)); }
