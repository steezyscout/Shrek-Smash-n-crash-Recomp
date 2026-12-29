/* Render threads (as Dolphin's dual core, but deterministic). The GX command processor stays on the game thread:
   FIFO, CP / PE registers, tokens, draw-done and CP interrupts keep their exact timing, so the game sees the same
   machine. Everything the renderer needs (CP / XF / BP register writes in order, draws with their vertex bytes) is
   copied into a single-producer / single-consumer ring and drawn in two stages, each on its own thread:

     game thread --ring 1--> decode thread --ring 2--> GL thread
                             (gfx_vtx.c: vertex          (gfx_gl.c / gfx_tex.c: batching, draw state,
                              fetch, transform,           textures, TLUTs, EFB copies, GL)
                              lighting, texgen)

   The decode thread owns the registers the vertex stage reads (gr_cp, gr_xf, and gr_bp for the BP mask and
   culling) and passes on, in order, the BP writes, the XF writes 0x1000+ and each draw's decoded vertices; the GL
   thread keeps its own BP / XF copy (gb_bp, gb_xf) and owns the GL context. Both stages compute exactly what the
   single render thread did, so frames are identical; they just overlap.

   Synchronisation: the renderer reads vertex arrays, textures and TLUTs from guest RAM when it draws. On the real
   console the GPU also reads them later than the CPU queued them, and games only reuse such memory after a draw
   sync (PE token / draw done). So the game thread waits for both stages to drain at every PE token and draw-done
   command, at savestates and at the end. SNC_GFX_THREAD=0 runs the renderer on the game thread (same code path,
   for comparisons). */
#include "gfx.h"
#include "nmodel.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u32 gr_bp[256] = {[0xFE] = 0xFFFFFF}, gr_cp[256], gr_xf[0x1100];   /* the decode thread's registers */
u32 gb_bp[256] = {[0xFE] = 0xFFFFFF}, gb_xf[0x1100];               /* the GL thread's registers */
extern u32 gx_bp[256], gx_cp[256], gx_xf[0x1100];

enum { R_DLMARK = 60, R_CP = 1, R_XF, R_BP, R_DRAW, R_WRAP, R_RAW, R_VTX, R_XF1, R_RAWV, R_DLREF, R_NAP, R_SKIN, R_PAL, R_NMODEL, R_RIG,
       R_MESHDEF, R_MESHDRAW, R_MESHRESET, R_MESHINV, R_NODRAW, R_PRESENT, R_TOOL, R_TEX, R_TEXFREE };
#define QSIZE (64u << 20)

/* ---- a single-producer / single-consumer ring of records ---- */
typedef struct { u32 type, len; } Rec;                   /* len: whole record, multiple of 8 */
typedef struct {
    u8* q;
    _Atomic u64 head, tail;                              /* byte counters: published / consumed */
    u64 wpos;                                            /* producer's write position (>= head until published) */
    _Atomic int sleeping;                                /* the consumer waits on wake */
    SDL_Semaphore* wake;
    u64 idle_ns;                                         /* (consumer) time without work */
} Ring;
static Ring g_r1, g_r2;                                  /* game -> decode, decode -> GL */
static _Atomic int g_quit;
static bool g_threaded;
static SDL_Thread* g_thread_dec, *g_thread_gl;
static SDL_Window* g_qwin;
static SDL_GLContext g_qctx;
static u64 st_syncs, st_waits_ns, st_wait_r1_ns, st_glw_n, st_glw_behind, st_glw_ns;

static inline void cpu_relax(void) { __builtin_ia32_pause(); }
__declspec(dllimport) int __stdcall SwitchToThread(void);
/* one step of a wait: a short spin, then the processor is left to the others - on a small PC the thread waited for, the
   driver and the graphics chip share it (its cores, memory and power). far: more than a picture behind, so 1 ms is no loss */
static void wait_step(u32 n, bool far) {
    if (n < 2000) cpu_relax();
    else if (far && n > 8000) SDL_Delay(1);
    else SwitchToThread();
}
void wd_beat(int t); void wd_stage(int t, const char* s);   /* watchdog.c */

/* make everything written so far visible to the consumer (and wake it if it sleeps) */
static void publish(Ring* g) {
    if (atomic_load_explicit(&g->head, memory_order_relaxed) == g->wpos) return;
    atomic_store_explicit(&g->head, g->wpos, memory_order_seq_cst);
    if (atomic_load(&g->sleeping)) SDL_SignalSemaphore(g->wake);
}
/* reserve len bytes (multiple of 8) after the producer's write position; the record becomes visible at the next
   publish (the decode thread publishes ring 2 once per ring-1 record instead of once per record it writes) */
static u8* reserve(Ring* g, u32 len, u64* wait_ns) {
    u64 w = g->wpos;
    u32 pos = (u32)(w % QSIZE);
    u32 need = len;
    if (pos + len > QSIZE) need += QSIZE - pos;          /* wrap marker fills the rest */
    if (w + need - atomic_load_explicit(&g->tail, memory_order_acquire) > QSIZE) {
        publish(g);                                      /* the consumer must see what is pending to make room */
        wd_stage(g == &g_r1 ? 0 : 1, g == &g_r1 ? "waiting for space in the decode queue" : "waiting for space in the GL queue");
        u64 t0 = SDL_GetTicksNS();
        for (u32 n = 0; w + need - atomic_load_explicit(&g->tail, memory_order_acquire) > QSIZE; n++) wait_step(n, true);
        if (wait_ns) *wait_ns += SDL_GetTicksNS() - t0;
    }
    if (pos + len > QSIZE) {
        Rec* r = (Rec*)(g->q + pos);
        r->type = R_WRAP; r->len = QSIZE - pos;
        w += QSIZE - pos;
        pos = 0;
    }
    g->wpos = w + len;
    return g->q + pos;
}
/* consumer loop: apply each record, advance the tail; spin briefly, then sleep on the semaphore (batches: see below) */
static void consume(Ring* g, void (*apply)(const u8* r)) {
    u32 idle = 0; u64 idle_at = 0;
    const int wt = g == &g_r1 ? 1 : 2;   /* (watchdog.c) */
    /* (2026-12-29, GitHub issue 2, a 2-core PC) records are passed on in batches of 64 and the spin before sleeping is
       short: one record at a time kept waking the GL thread for next to nothing, and it spun 60 % of its time - with 2
       cores that is time taken from the game. All threads together -30 % (E:/snc_budget/slow/pair.py) */
    enum { BATCH = 64, SPIN = 300 };
    for (;;) {
        u64 t = atomic_load_explicit(&g->tail, memory_order_relaxed);
        u64 h = atomic_load_explicit(&g->head, memory_order_acquire);
        if (t == h) {
            if (atomic_load(&g_quit)) break;
            if (!idle_at) idle_at = SDL_GetTicksNS();
            if (++idle < SPIN) { cpu_relax(); continue; }
            /* re-check after announcing the sleep so a record published in between is not missed */
            wd_stage(wt, "idle");
            atomic_store(&g->sleeping, 1);
            if (atomic_load_explicit(&g->head, memory_order_acquire) == t && !atomic_load(&g_quit))
                SDL_WaitSemaphoreTimeout(g->wake, 5);
            atomic_store(&g->sleeping, 0);
            idle = 0;
            continue;
        }
        idle = 0;
        if (idle_at) { g->idle_ns += SDL_GetTicksNS() - idle_at; idle_at = 0; }
        wd_stage(wt, "working");
        int k = 0;
        while (t != h) {
            const u8* r = g->q + (t % QSIZE);
            u32 len = ((const Rec*)r)->len;
            apply(r);
            wd_beat(wt);
            t += len;
            if (++k < BATCH && t != h) continue;
            k = 0;
            if (wt == 1) publish(&g_r2);                  /* before these records count as consumed (gfxq_sync) */
            atomic_store_explicit(&g->tail, t, memory_order_release);
        }
    }
}
static void wait_drained(Ring* g) {
    u64 h = atomic_load_explicit(&g->head, memory_order_acquire);
    for (u32 n = 0; atomic_load_explicit(&g->tail, memory_order_acquire) != h; n++) wait_step(n, false);
}

/* ---- GL stage (GL thread; on the game thread when not threaded) ----
   a changed value of a register that affects GL state ends the open draw batch (gfx_gl.c): any BP register, XF
   registers 0x1000+ (viewport, channel / texgen setup) */
extern bool g_gfx_dirty;
static _Atomic u64 g_dec_frames, g_gl_frames;         /* display copies passed on by the decode stage / drawn by GL */
static void gl_bp(u32 r, u32 v) {
    r &= 0xFF;
    if (gb_bp[r] != v) g_gfx_dirty = true;
    gb_bp[r] = v;
    gfx_bp(r, v);
    if (r == 0x52 && (v & (1u << 14)) && !(v >> 23 & 1)) {       /* (bit 23: shown already, gx.c gx_show_now) */
        atomic_fetch_add_explicit(&g_gl_frames, 1, memory_order_release);
        { void rate_picture(int, u64, u64); extern u64 g_swap_ns; int settings_vsync(void); rate_picture(1, SDL_GetTicksNS(), g_r2.idle_ns + (settings_vsync() ? g_swap_ns : 0)); }
        { void lag_wave(int); lag_wave(1); }
        { extern int g_tl_on; void tl_ev(const char*, u32); if (g_tl_on > 0) tl_ev("shown", (u32)g_gl_frames); }   /* (tests: lagtest.c) */
        static int log = -1; static u64 last; static u64 n, h[5];
        if (log < 0) log = getenv("SNC_AUDIOLOG") != NULL;
        if (log) {                                       /* (tests) intervals between presented frames */
            u64 t = SDL_GetTicksNS();
            if (last) {
                u64 d = t - last; n++;
                h[d > 33000000 ? 4 : d > 16000000 ? 3 : d > 8000000 ? 2 : d > 6000000 ? 1 : 0]++;
                if (d > 16000000) fprintf(stderr, "audiolog: FRAME GAP %.1f ms at GL frame %llu%c", d / 1e6, (unsigned long long)g_gl_frames, 10);
                if (n % 2400 == 0) fprintf(stderr, "audiolog: PRESENTS %llu: <=6 ms %llu, 6-8 %llu, 8-16 %llu, 16-33 %llu, >33 %llu%c",
                                           (unsigned long long)n, (unsigned long long)h[0], (unsigned long long)h[1],
                                           (unsigned long long)h[2], (unsigned long long)h[3], (unsigned long long)h[4], 10);
            }
            last = t;
        }
    }
}
static void gl_xf(u32 addr, u32 v) {
    if (gb_xf[addr] != v) {
        gfx_xf_changing(addr);                           /* GPU vertex stage: draws the batch made with the old value */
        /* GL state (setup_state / set_state) reads only the viewport (0x101A-0x101F) of the XF registers: the others
           reach the GPU stage through its uniform blocks (a change ends its batch above) and the CPU stage through
           the vertices. Was any register 0x1000+: the material colour / channel controls change at every atomic, so
           every cached-mesh draw rebuilt the whole GL state (2026-11-23). */
        if (addr >= 0x101A && addr <= 0x101F) g_gfx_dirty = true;
    }
    gb_xf[addr] = v;
}
static void gl_apply(const u8* r) {
    const Rec* h = (const Rec*)r;
    const u32* a = (const u32*)(r + sizeof(Rec));
    switch (h->type) {
    case R_BP: gl_bp(a[0], a[1]); break;
    case R_XF1: gl_xf(a[0], a[1]); break;
    case R_VTX: gfx_draw_vtx((u8)a[0], (const GfxVertex*)(a + 2), a[1]); break;
    case R_RAWV: gfx_draw_raw((u8)a[0], (const GfxRawVertex*)(a + 2), a[1]); break;
    case R_PAL: gfx_palette((const float*)a); break;
    case R_NMODEL: gfx_draw_nmodel(a[0], a[1], a[2], a[3]); break;
    case R_MESHDEF: gfx_mesh_define(a[0], a + 4, a[1], (const GfxRawVertex*)(a + 4 + 2 * a[1]), a[2]); break;
    case R_MESHDRAW: gfx_mesh_draw(a[0]); break;
    case R_MESHRESET: gfx_mesh_reset(); break;
    case R_PRESENT: { void gfx_present_again(void); gfx_present_again(); break; }
    case R_TOOL: { void gfx_tool_draw(const void*); gfx_tool_draw(a); break; }
    case R_TEX: { GfxTexBlob* b; memcpy(&b, a + 2, sizeof b); gfx_tex_set((int)a[0], b); break; }
    case R_TEXFREE: { GfxTexBlob* b; memcpy(&b, a, sizeof b); gfx_tex_free(b); break; }
    default: break;
    }
}

/* the decode stage hands the GL stage its work: through ring 2, or directly when not threaded */
static void to_gl2(u32 type, u32 x, u32 y) {
    if (!g_threaded) { if (type == R_BP) gl_bp(x, y); else gl_xf(x, y); return; }
    u8* r = reserve(&g_r2, 16, NULL);
    ((Rec*)r)->type = type; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = x; a[1] = y;
}

/* the decode stage hands the GL stage a skinning palette (GPU skinning, skin.c) */
void gfxq_dec_palette(const float* pal) {
    if (!g_threaded) { gfx_palette(pal); return; }
    u32 bytes = 256 * 16 * 4, len = 8 + bytes;
    u8* r = reserve(&g_r2, len, NULL);
    ((Rec*)r)->type = R_PAL; ((Rec*)r)->len = len;
    memcpy(r + 8, pal, bytes);
}

/* ---- textures for the GL stage (2026-11-23) ----
   The GL stage used to read texture bytes from guest RAM when it drew (and TLUT loads into TMEM), so the game thread
   waited at every PE token / draw done until BOTH stages had drained. Now the decode stage - which runs in stream
   order and is drained at those syncs - does it: before each draw it passes on, the content key of every texture
   map the draw samples (the GL stage's old key: hash of the texture bytes and palette, once per frame per address /
   format / size / palette / levels), and a texture's bytes + palette the first time a key is seen (GfxTexBlob,
   freed by an in-order record once unused for a while). TLUT loads (BP 0x65) run here, into gx_tmem. */
#define TK_N 16384u
#define TK_BUDGET (256ull << 20)
typedef struct { u64 key; GfxTexBlob* b; } TkEnt;
static TkEnt g_tk[TK_N];
static u32 g_tk_n;
static u64 g_tk_bytes;
static GfxTexBlob* g_tsent[8];                           /* what the GL stage has for each map */
/* the content key once per frame per (address, format, size, palette, levels), as the GL stage did; b: the blob of
   that key - a new frame first compares the RAM with its copy (exact: the same bytes give the same key) and hashes
   only when they differ (480 KB of textures a frame were hashed, 10 GB a 240 Hz race) */
static struct { u64 id, frame, key; GfxTexBlob* b; } g_tmemo[4096];   /* 1024 sets of 4 (direct-mapped: two
                                                                      textures on one slot were hashed every frame) */
static u64 st_tex_new, st_tex_bytes, st_tex_free, st_tex_evict, st_tex_hashed, st_tex_hashes, st_tex_same;
static inline u32 tk_h(u64 key) { return (u32)(key ^ (key >> 29) ^ (key >> 47)) & (TK_N - 1); }
static TkEnt* tk_find(u64 key) {
    for (u32 i = tk_h(key); g_tk[i].key; i = (i + 1) & (TK_N - 1)) if (g_tk[i].key == key) return &g_tk[i];
    return NULL;
}
static void tk_put(GfxTexBlob* b) {
    u32 i = tk_h(b->key);
    while (g_tk[i].key) i = (i + 1) & (TK_N - 1);
    g_tk[i].key = b->key; g_tk[i].b = b;
    g_tk_n++; g_tk_bytes += b->bytes + b->npal;
}
static void tex_free_q(GfxTexBlob* b) {
    st_tex_free++;
    for (u32 i = 0; i < 4096; i++) if (g_tmemo[i].b == b) g_tmemo[i].b = NULL;
    if (!g_threaded) { gfx_tex_free(b); return; }
    u8* r = reserve(&g_r2, 16, NULL);
    ((Rec*)r)->type = R_TEXFREE; ((Rec*)r)->len = 16;
    memcpy(r + 8, &b, sizeof b);
}
/* over budget: free the blobs unused for longest (never one a map holds), down to 3/4 of it */
static void tk_evict(void) {
    static TkEnt keep[TK_N];
    u64 now = atomic_load_explicit(&g_dec_frames, memory_order_relaxed);
    st_tex_evict++;
    for (u64 age = 512;; age /= 2) {
        u32 nk = 0;
        for (u32 i = 0; i < TK_N; i++) {
            if (!g_tk[i].key) continue;
            GfxTexBlob* b = g_tk[i].b;
            bool held = false;
            for (int m = 0; m < 8; m++) held |= g_tsent[m] == b;
            if (!held && now - b->last > age) tex_free_q(b);
            else keep[nk++] = g_tk[i];
        }
        memset(g_tk, 0, sizeof g_tk);
        g_tk_n = 0; g_tk_bytes = 0;
        for (u32 i = 0; i < nk; i++) tk_put(keep[i].b);
        if ((g_tk_bytes <= TK_BUDGET * 3 / 4 && g_tk_n <= TK_N / 2) || age == 0) break;
    }
}
static inline u32 dtexreg(int map, u32 kind) { return gr_bp[(map < 4 ? 0x80 : 0xA0) + 4 * kind + (map & 3)]; }
static void dec_tex_map(int map) {
    u32 img0 = dtexreg(map, 2), img3 = dtexreg(map, 5), tlut = dtexreg(map, 6);
    u32 mode0 = dtexreg(map, 0), mode1 = dtexreg(map, 1);
    u32 w = (img0 & 0x3FF) + 1, h = ((img0 >> 10) & 0x3FF) + 1, fmt = (img0 >> 20) & 15;
    u32 addr = (img3 & 0xFFFFFF) << 5;
    u32 ram_size = g_m.cpu->ram_size;
    u32 levels = 1 + ((mode1 >> 8) & 0xFF) / 16;
    if (!(mode0 & 0xE0) || (mode0 & 0xE0) == 0x80) levels = 1;             /* no mip filter */
    u32 total = 0, lw = w, lh = h;
    for (u32 l = 0; l < levels; l++) { total += gfx_tex_bytes(fmt, lw, lh); if (lw > 1) lw >>= 1; if (lh > 1) lh >>= 1; }
    if (addr + total > ram_size) total = ram_size > addr ? ram_size - addr : 0;
    const u8* src = ram_at(addr);
    u32 tlut_off = (tlut & 0x3FF) << 9, tlut_fmt = (tlut >> 10) & 3;
    u32 ncol = fmt == 8 ? 16 : fmt == 9 ? 256 : fmt == 10 ? 16384 : 0;
    u64 fr = atomic_load_explicit(&g_dec_frames, memory_order_relaxed);
    /* content hash, computed once per frame per (address, format, size, palette, levels) - as the GL stage did */
    u64 id = ((u64)addr << 20) ^ ((u64)fmt << 4) ^ ((u64)w << 34) ^ ((u64)h << 46) ^ ((u64)tlut_off << 8) ^
             ((u64)tlut_fmt << 60) ^ levels;
    u32 mi;
    {   u32 set = (u32)(((id ^ (id >> 29)) * 0x9E3779B97F4A7C15ull) >> 54) * 4u, k = 0;   /* its way, or the oldest */
        while (k < 4 && g_tmemo[set + k].id != id) k++;
        if (k == 4) { k = 0; for (u32 q = 1; q < 4; q++) if (g_tmemo[set + q].frame < g_tmemo[set + k].frame) k = q; }
        mi = set + k;
    }
    u32 nph = ncol ? (ncol * 2 > 0x100000 - tlut_off ? 0 : ncol * 2) : 0;     /* palette bytes in the key */
    u64 key;
    if (g_tmemo[mi].id == id && g_tmemo[mi].frame == fr + 1) key = g_tmemo[mi].key;
    else if (g_tmemo[mi].id == id && g_tmemo[mi].b && g_tmemo[mi].b->bytes == total && !memcmp(src, g_tmemo[mi].b->data, total) &&
             (!nph || !memcmp(gx_tmem + (tlut_off & 0xFFFFF), g_tmemo[mi].b->data + total, nph))) {
        key = g_tmemo[mi].key;                           /* unchanged since that frame */
        g_tmemo[mi].frame = fr + 1;
        st_tex_same++;
    } else {
        st_tex_hashed += total; st_tex_hashes++;
        key = gfx_hash64(src, total, 0xCBF29CE484222325ull);
        if (ncol) key = gfx_hash64(gx_tmem + (tlut_off & 0xFFFFF), nph, key);
        key ^= ((u64)addr << 1) ^ ((u64)fmt << 40) ^ ((u64)w << 44) ^ ((u64)h << 54) ^ ((u64)tlut_fmt << 62) ^ levels;
        g_tmemo[mi].id = id; g_tmemo[mi].frame = fr + 1; g_tmemo[mi].key = key; g_tmemo[mi].b = NULL;
    }
    if (!key) key = 1;                                   /* (0: an empty table slot) */
    GfxTexBlob* b = g_tsent[map];
    if (b && b->key == key) { b->last = fr; if (g_tmemo[mi].id == id) g_tmemo[mi].b = b; return; }
    TkEnt* e = tk_find(key);
    if (e) b = e->b;
    else {
        u32 np = ncol * 2;
        b = (GfxTexBlob*)malloc(sizeof(GfxTexBlob) + total + np);
        if (!b) return;
        b->key = key; b->bytes = total; b->npal = np;
        memcpy(b->data, src, total);
        if (np) {
            u32 off = tlut_off & 0xFFFFF, avail = 0x100000 - off, n = np < avail ? np : avail;
            memcpy(b->data + total, gx_tmem + off, n);
            if (n < np) memset(b->data + total + n, 0, np - n);
        }
        tk_put(b);
        st_tex_new++; st_tex_bytes += total + np;
    }
    b->last = fr;
    g_tsent[map] = b;
    if (g_tmemo[mi].id == id) g_tmemo[mi].b = b;
    if (!g_threaded) gfx_tex_set(map, b);
    else {
        u8* r = reserve(&g_r2, 24, NULL);
        ((Rec*)r)->type = R_TEX; ((Rec*)r)->len = 24;
        u32* a = (u32*)(r + 8);
        a[0] = (u32)map; a[1] = 0;
        memcpy(a + 2, &b, sizeof b);
    }
    if (g_tk_bytes > TK_BUDGET || g_tk_n > TK_N * 3 / 4) tk_evict();
}
/* before a draw is passed on: the texture maps its TEV stages sample (as gfx_gl.c setup_state) */
static void dec_tex(void) {
    if (!g_gfx_on) return;
    u32 nstages = ((gr_bp[0x00] >> 10) & 15) + 1, bound = 0;
    for (u32 s = 0; s < nstages; s++) {
        u32 order = gr_bp[0x28 + s / 2] >> ((s & 1) ? 12 : 0);
        u32 map = order & 7;
        if (((order >> 6) & 1) && !(bound & (1u << map))) { bound |= 1u << map; dec_tex_map((int)map); }
    }
}
/* BP 0x65: a palette from RAM (BP 0x64) into TMEM (was gfx_tex.c gfx_tlut_load on the GL stage) */
static void dec_tlut_load(u32 v65) {
    u32 tmem = (v65 & 0x3FF) << 9, bytes = (v65 & 0x1FFC00) >> 5, addr = (gr_bp[0x64] & 0xFFFFFF) << 5;
    u32 o = addr & 0x03FFFFFFu;
    if ((u64)o + bytes <= SNC_RAM_SIZE && (u64)tmem + bytes <= sizeof gx_tmem) { memcpy(gx_tmem + tmem, g_m.cpu->ram + o, bytes); return; }
    for (u32 i = 0; i < bytes && tmem + i < sizeof gx_tmem; i++) gx_tmem[tmem + i] = g_m.cpu->ram[phys(addr + i)];
}

/* ---- decode stage (decode thread; on the game thread when not threaded) ---- */
/* generations of the decode-side registers the vertex stage caches derived data for (gfx_vtx.c): CP (vertex
   formats), XF lights 0x600-0x67F, XF colour channels 0x1009-0x1011; bumped when a value changes */
u32 g_gr_cp_gen = 1, g_gr_light_gen = 1, g_gr_chan_gen = 1;
/* native atomics (natom.c), learning mode: registers written between the BP 0x7B / 0x7A markers */
static bool g_cap;
static u8 g_cap_bp[256], g_cap_cp[256], g_cap_xf[0x1100];
static u64 g_cap_n, g_cap_draws;
void gfxq_cap_report(void) {
    if (!g_cap_n) return;
    fprintf(stderr, "captures %llu, draws inside %llu%c", (unsigned long long)g_cap_n, (unsigned long long)g_cap_draws, 10);
    fprintf(stderr, "  BP:"); for (int i = 0; i < 256; i++) if (g_cap_bp[i]) fprintf(stderr, " %02X", i);
    fprintf(stderr, "%c  CP:", 10); for (int i = 0; i < 256; i++) if (g_cap_cp[i]) fprintf(stderr, " %02X", i);
    fprintf(stderr, "%c  XF:", 10); for (int i = 0; i < 0x1100; i++) if (g_cap_xf[i]) fprintf(stderr, " %03X", i);
    fprintf(stderr, "%c", 10);
}
/* ---- native atomics (natom.c), decode side: recipes = the effective GX state at each display-list call of a
   captured run of the default atomic pipeline, for the registers that pipeline writes (learning run: BP 00 0F 28
   30 31 43 80 84 88 8C 90 94 98 C0 C1 F3, CP 30 50 60 70 80 90 A0 A1 A2 A4 B0 B1 B2 B4, XF 000-00B 400-408 1008 1009
   100A 100C 100E 100F 1010 1011 1018 103F 1040 1050) plus the TLUT load that filled texture map 0's palette ---- */
static u32 g_tl64[1024], g_tl65[1024];
static u64 g_dec_copies;
static const u8 NA_BP[] = {0x00, 0x0F, 0x28, 0x30, 0x31, 0x43, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x94, 0x98, 0xC0, 0xC1, 0xF3,
                           0xE2, 0xE3, 0xE4, 0xE5};
/* TEV colour registers: BP 0xE0..0xE7 hold the register or the konst value by bit 23; the pipeline writes the
   register ones (GXSetTevColor), tracked here so a restore puts back exactly those */
static u32 g_tevreg[8];
static const u8 NA_CP[] = {0x30, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xA1, 0xA2, 0xA4, 0xB0, 0xB1, 0xB2, 0xB4};
static const u16 NA_XF[] = {0x000, 0x001, 0x002, 0x003, 0x004, 0x005, 0x006, 0x007, 0x008, 0x009, 0x00A, 0x00B,
                            0x400, 0x401, 0x402, 0x403, 0x404, 0x405, 0x406, 0x407, 0x408,
                            0x1008, 0x1009, 0x100A, 0x100C, 0x100E, 0x100F, 0x1010, 0x1011, 0x1018, 0x103F, 0x1040, 0x1050};
#define NA_NBP (u32)sizeof NA_BP
#define NA_NCP (u32)sizeof NA_CP
#define NA_NXF (u32)(sizeof NA_XF / 2)
#define NA_N (NA_NBP + NA_NCP + NA_NXF)
#define NA_POS (NA_NBP + NA_NCP)          /* index of XF 0x000 */
#define NA_NRM (NA_POS + 12)              /* index of XF 0x400 */
#define NA_MATCOL (NA_POS + 24)           /* index of XF 0x100C (12 position, 9 normal, 0x1008 0x1009 0x100A) */
/* a recipe step = one display-list call: the registers the guest wrote since the capture began (w, cumulative)
   with their values at the call, and the TLUT load it did for this mesh. Only written registers are replayed:
   the rest stays as inherited, as for the guest (array bases of attributes an atomic has not, texture registers
   of an untextured one, ...). RenderWare's alpha-compare cache is invalidated before each capture (natom.c), so a
   capture writes everything a cache miss would. */
typedef struct { u32 v[NA_N]; u8 w[NA_N]; u32 t64, t65, addr, size;
                 u16 wl[NA_N], nw; } NAStep;   /* wl: the indices with w set, ascending (a recipe's steps: na_play) */
static u8 g_na_bpi[256], g_na_cpi[256], g_na_xfi[0x1100];   /* register -> index + 1 */
static u8 g_cap_w[NA_N];
static u32 g_cap_t64, g_cap_t65;
void gfxq_tlut_src(u32 off, u32* bp64, u32* bp65) { *bp64 = g_tl64[off & 0x3FF]; *bp65 = g_tl65[off & 0x3FF]; }
static void na_tables(void) {
    static bool done;
    if (done) return;
    done = true;
    for (u32 i = 0; i < NA_N; i++) {
        if (i < NA_NBP) g_na_bpi[NA_BP[i]] = (u8)(i + 1);
        else if (i < NA_NBP + NA_NCP) g_na_cpi[NA_CP[i - NA_NBP]] = (u8)(i + 1);
        else g_na_xfi[NA_XF[i - NA_NBP - NA_NCP]] = (u8)(i + 1);
    }
}
typedef struct { u32 n; NAStep* s; } NARecipe;
static NARecipe* g_rec;
static u32 g_nrec;
static NAStep g_cst[64];
static u32 g_cn, g_cid;
static bool g_cover;                       /* the capture had more display lists than fit */
static NAtomPayload g_vpay;
bool g_natom_replay;                       /* natom.c: SNC_NATOM=1 */
/* SNC_NATOM=check: the guest code runs (same timing, same RAM as without native atomics), but inside a capture
   bracket whose key already has a recipe its draws are dropped and the replay draws instead, at the bracket's end
   (no draws in between, so the same place in the stream): frames must match the reference */
bool g_natom_check;
static bool g_suppress;
/* NO-DRAW (netplay re-runs, net.c via gfxq_nodraw): the stream is decoded as always - registers, native-atomics
   captures, TLUT loads, skinning payloads stay up to date - but draws, native replays and EFB / display copies
   (BP 0x52: so also the presentation) are dropped */
static bool g_nodraw;
/* own full screen (views.c): the view the stream draws now (BP 0x7F marker), and the one this PC shows */
static u32 g_view_cur;
extern volatile int g_view_local;
static u32 g_views_cur;                         /* how many views the frame has (the marker's high byte) */
static inline bool drop_view(void) { return g_view_cur && g_view_local && g_views_cur > 1 && (int)g_view_cur != g_view_local; }
static bool g_have_vpay;
static u64 st_na_rec, st_na_cmp, st_na_bad, st_na_mtx_bad, st_na_play, st_na_miss, st_na_bad_reg[NA_N];
static void cp_set(u32 r, u32 v);
static void xf_apply(u32 addr, u32 v);
static void bp_apply(u32 r, u32 v);
static void raw_apply(const u8* p, u32 n);
static u32 na_get(u32 i) { return i < NA_NBP ? ((NA_BP[i] & 0xF8) == 0xE0 ? g_tevreg[NA_BP[i] & 7] : gr_bp[NA_BP[i]]) : i < NA_POS ? gr_cp[NA_CP[i - NA_NBP]] : gr_xf[NA_XF[i - NA_POS]]; }
static void na_set(u32 i, u32 v) {
    if (na_get(i) == v) return;
    if (i < NA_NBP) bp_apply(NA_BP[i], v);
    else if (i < NA_POS) cp_set(NA_CP[i - NA_NBP], v);
    else xf_apply(NA_XF[i - NA_POS], v);
}
static void na_snap(NAStep* st) {
    for (u32 i = 0; i < NA_N; i++) st->v[i] = na_get(i);
    memcpy(st->w, g_cap_w, sizeof g_cap_w);
    st->t64 = g_cap_t64; st->t65 = g_cap_t65;
    g_cap_t64 = g_cap_t65 = 0;
}
static void na_cap_start(u32 id) {
    na_tables();
    memset(g_cap_w, 0, sizeof g_cap_w);
    g_cap_t64 = g_cap_t65 = 0;
    g_cid = id; g_cn = 0; g_cover = false;
    g_suppress = g_natom_check && id && id < g_nrec && g_rec[id].s;
}
static void na_play(const NAtomPayload* p);
static void na_dlref(u32 addr, u32 size) {
    if (!g_cap || !g_cid) return;
    if (g_cn >= 64) { g_cover = true; return; }
    NAStep* st = &g_cst[g_cn++];
    na_snap(st);
    st->addr = addr; st->size = size;
}
static u32 fbits(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static bool g_vcolok;
static u32 g_vcol_mode, g_vcol_n, g_vcol[16];
static void na_cap_end(void) {
    u32 id = g_cid;
    g_cid = 0;
    g_vcolok = g_have_vpay && g_vpay.id == id;
    if (g_vcolok) { g_vcol_mode = g_vpay.nrm; g_vcol_n = g_vpay.ncol; memcpy(g_vcol, g_vpay.col, sizeof g_vcol); }
    if (g_suppress) {                                            /* check mode: the replay instead of the guest's draws */
        g_suppress = false;
        if (g_have_vpay && g_vpay.id == id) { NAtomPayload p = g_vpay; p.nrm |= 0x100u; na_play(&p); }
        g_have_vpay = false;
        return;
    }
    if (!id || g_cover) { g_have_vpay = false; return; }
    if (g_have_vpay && g_vpay.id == id && g_cn) {                /* verify: the native matrices */
        bool bad = false;
        for (u32 k = 0; k < 12; k++) if (fbits(g_vpay.pos[k]) != g_cst[0].v[NA_POS + k]) bad = true;
        if (g_vpay.nrm & 1) for (u32 k = 0; k < 9; k++) if (fbits(g_vpay.nm[k]) != g_cst[0].v[NA_NRM + k]) bad = true;
        if (bad && st_na_mtx_bad++ < 8) {
            fprintf(stderr, "NAV matrix id %u:", id);
            for (u32 k = 0; k < 12; k++) fprintf(stderr, " %08X/%08X", g_cst[0].v[NA_POS + k], fbits(g_vpay.pos[k]));
            fprintf(stderr, "%c", 10);
        }
    }
    g_have_vpay = false;
    if (id >= g_nrec) {
        u32 n = g_nrec ? g_nrec : 1024;
        while (n <= id) n *= 2;
        g_rec = (NARecipe*)realloc(g_rec, n * sizeof *g_rec);
        memset(g_rec + g_nrec, 0, (n - g_nrec) * sizeof *g_rec);
        g_nrec = n;
    }
    NARecipe* r = &g_rec[id];
    if (r->s && g_natom_replay) {                                /* replay mode: the latest capture is the recipe */
        free(r->s);
        r->s = NULL;
    }
    if (!r->s) {                                                 /* first capture of this key: the recipe */
        r->n = g_cn;
        r->s = (NAStep*)malloc((g_cn ? g_cn : 1) * sizeof(NAStep));
        memcpy(r->s, g_cst, g_cn * sizeof(NAStep));
        for (u32 k = 0; k < g_cn; k++) {                         /* the written registers as a list (na_play) */
            NAStep* q = &r->s[k];
            q->nw = 0;
            for (u32 i = 0; i < NA_N; i++) if (q->w[i]) q->wl[q->nw++] = (u16)i;
        }
        st_na_rec++;
        return;
    }
    st_na_cmp++;                                                 /* verify: the same key again */
    bool bad = r->n != g_cn;
    for (u32 k = 0; k < g_cn && k < r->n; k++) {
        const NAStep* a = &r->s[k];
        const NAStep* b = &g_cst[k];
        if (a->addr != b->addr || a->size != b->size || a->t64 != b->t64 || a->t65 != b->t65) bad = true;
        for (u32 i = 0; i < NA_N; i++) {
            if (a->w[i] != b->w[i]) { bad = true; st_na_bad_reg[i]++; continue; }
            if (!a->w[i]) continue;
            if (i >= NA_POS && i < NA_NRM + 9) continue;          /* matrices: per frame */
            if (i == NA_MATCOL && g_vcolok && (g_vcol_mode & 2) && k < g_vcol_n) {   /* the colour parameter */
                if (b->v[i] != g_vcol[k]) { bad = true; st_na_bad_reg[i]++; }
                continue;
            }
            if (a->v[i] != b->v[i]) { bad = true; st_na_bad_reg[i]++; }
        }
    }
    if (bad && st_na_bad++ < 20) {
        fprintf(stderr, "NAV id %u: %u / %u display lists", id, g_cn, r->n);
        for (u32 k = 0; k < g_cn && k < r->n; k++) {
            const NAStep* a = &r->s[k];
            const NAStep* b = &g_cst[k];
            if (a->addr != b->addr) fprintf(stderr, " | dl%u %08X/%08X", k, b->addr, a->addr);
            if (a->t65 != b->t65 || a->t64 != b->t64) fprintf(stderr, " | dl%u tlut %06X %06X/%06X %06X", k, b->t64, b->t65, a->t64, a->t65);
            for (u32 i = 0; i < NA_N; i++) {
                if (a->w[i] != b->w[i]) { fprintf(stderr, " | dl%u reg#%u written %u/%u", k, i, b->w[i], a->w[i]); continue; }
                if (!a->w[i] || (i >= NA_POS && i < NA_NRM + 9)) continue;
                if (a->v[i] != b->v[i])
                    fprintf(stderr, " | dl%u %s %03X now %08X was %08X", k, i < NA_NBP ? "BP" : i < NA_POS ? "CP" : "XF",
                            i < NA_NBP ? NA_BP[i] : i < NA_POS ? NA_CP[i - NA_NBP] : NA_XF[i - NA_POS], b->v[i], a->v[i]);
            }
        }
        fprintf(stderr, "%c", 10);
    }
}
/* ---- MESH CACHE (decode thread) ------------------------------------------------------------------------------
   A replay used to decode its display lists again every frame: ~55,000 vertices in ~9,400 strip draws per frame
   in a race (89% of all fetched vertices), each fetched from the guest's arrays and copied twice on its way to the
   GPU - the decode thread was ~85% busy at 240 Hz. Now a display list's vertices are fetched ONCE and kept in a
   static GPU buffer (gfx_gl.c gfx_mesh_define); a replay sends one R_MESHDRAW.
   Keyed by the display list's address (several recipes - material states, the menus' one-off keys - share a
   display list). An entry is used only while all of this holds:
   - the CP registers its fetch read are as they were: matrix indices 0x30 / 0x40, vertex descriptor 0x50 / 0x60,
     the vertex formats used, base and stride of the arrays it indexes;
   - a sampled fingerprint of the display list and of the parts of the arrays it reads is unchanged. RenderWare's
     instance data lives in a cache (the resource arena) that evicts and re-creates entries, so the same address
     can hold another mesh later;
   - no in-place re-instance of its instance block since (natom.c hooks RenderWare's two calls: gfxq_mesh_invalidate).
   Only 3D replays through the GPU vertex stage, display lists holding nothing but triangle-class draws, no posed
   (skinned) position array, no model pack bracket, no model dump. SNC_MESHCACHE=0 off; =verify: every cached draw
   is fetched again and compared with what was cached (a difference = a stale entry the checks missed). */
enum { MESH_OFF, MESH_ON, MESH_VERIFY };
static int g_mesh_mode = -1;
#define MESH_SLOTS 16384u
#define MESH_MAXDRAWS 4096u
#define MESH_MAXV 60000u
#define MESH_NSIG 34
typedef struct { u32 addr, len; } MRange;
typedef struct {
    u32 addr, size;                          /* the display list; addr 0 = free slot */
    u8 state;                                /* 1 cached, 2 not cacheable */
    u8 nsig, nrng, fails;
    u16 hits;
    u32 id, gen, nv;
    u8 sreg[MESH_NSIG];
    u32 sval[MESH_NSIG];
    MRange rng[16];                          /* the display list, then the indexed arrays' used parts */
    /* a character's display list (skin_play): its bind pose instead of the posed arrays, and the hash of its whole list */
    const u8* skin_in[4]; u32 skin_n, skin_type; u64 dlh;
    u64 fp;
    GfxRawVertex* copy;                      /* verify mode: the vertices as cached */
} NAMesh;
static NAMesh* g_mt;                         /* MESH_SLOTS entries, open addressing by display-list address */
static u32 g_mt_n, g_mesh_gen = 1, g_mesh_next, g_mesh_vused, g_mesh_iused;
static u64 st_mesh_def, st_mesh_hit, st_mesh_sig, st_mesh_stale, st_mesh_no, st_mesh_reset, st_mesh_vbad, st_mesh_vcmp,
           st_mesh_verts, st_mesh_inval, st_fetch_v;
static bool g_rig_on;

static inline u64 fp_mix(u64 h, u64 v) { h = (h ^ (v * 0xC2B2AE3D27D4EB4Full)) * 0x9E3779B97F4A7C15ull; return (h << 31) | (h >> 33); }
static u64 fp_bytes(u64 h, const u8* p, u32 n) {
    for (; n >= 8; p += 8, n -= 8) { u64 v; memcpy(&v, p, 8); h = fp_mix(h, v); }
    if (n) { u64 v = 0; memcpy(&v, p, n); h = fp_mix(h, v); }
    return h;
}
/* a range up to 96 bytes whole, else four windows of 24 bytes spread over it */
static u64 mesh_fp(const NAMesh* m, bool* ok) {
    u64 h = 0x9E3779B97F4A7C15ull;
    for (u32 i = 0; i < m->nrng; i++) {
        u32 o = m->rng[i].addr & 0x03FFFFFFu, n = m->rng[i].len;
        if ((u64)o + n > SNC_RAM_SIZE || !n) { *ok = false; return 0; }
        const u8* p = ram_at(o);
        if (n <= 96) h = fp_bytes(h, p, n);
        else {
            u32 t = n / 3 & ~3u;
            h = fp_bytes(h, p, 24); h = fp_bytes(h, p + t, 24); h = fp_bytes(h, p + 2 * t, 24); h = fp_bytes(h, p + n - 24, 24);
        }
    }
    return h;
}
static NAMesh* mesh_slot(u32 addr) {
    u32 i = (addr * 2654435761u) >> 18;                      /* 14 bits */
    for (u32 k = 0; k < MESH_SLOTS; k++, i = (i + 1) & (MESH_SLOTS - 1))
        if (g_mt[i].addr == addr || !g_mt[i].addr) return &g_mt[i];
    return NULL;
}
static void mesh_reset_all(void) {
    for (u32 i = 0; i < MESH_SLOTS; i++) free(g_mt[i].copy);
    memset(g_mt, 0, MESH_SLOTS * sizeof *g_mt);
    g_mt_n = 0;
    g_mesh_gen++; g_mesh_next = 0; g_mesh_vused = g_mesh_iused = 0;
    st_mesh_reset++;
    if (!g_threaded) { gfx_mesh_reset(); return; }
    u8* r = reserve(&g_r2, 8, NULL);
    ((Rec*)r)->type = R_MESHRESET; ((Rec*)r)->len = 8;
}
static void dec_tex(void);
static void mesh_draw_q(u32 id) {
    dec_tex();
    if (!g_threaded) { gfx_mesh_draw(id); return; }
    u8* r = reserve(&g_r2, 16, NULL);
    ((Rec*)r)->type = R_MESHDRAW; ((Rec*)r)->len = 16;
    ((u32*)(r + 8))[0] = id;
}
/* an in-place re-instance of the instance block [addr, addr + size): its display lists' entries are rebuilt */
static void mesh_invalidate(u32 addr, u32 size) {
    if (!g_mt) return;
    for (u32 i = 0; i < MESH_SLOTS; i++)
        if (g_mt[i].addr && g_mt[i].state == 1 && g_mt[i].addr - addr < size) { g_mt[i].gen = 0; st_mesh_inval++; }
}
/* the display list's draws: true if it holds nothing but triangle-class draws (and padding) */
static bool mesh_walk(const u8* dl, u32 size, u32* draws, u32* nd_, u32* nv_, u32* ni_, u32* maxidx, u32* fmts_) {
    u32 nd = 0, nv = 0, ni = 0, at = 0, fmts = 0;
    while (at < size) {
        u8 op = dl[at];
        if (op == 0x00) { at++; continue; }
        if (!(op & 0x80) || at + 3 > size) return false;
        u32 count = ((u32)dl[at + 1] << 8) | dl[at + 2], prim = (op >> 3) & 7, vs = gfx_vertex_size(op & 7);
        if (prim > 4 || nd >= MESH_MAXDRAWS || !vs || (u64)at + 3 + (u64)count * vs > size) return false;
        if (count) {
            draws[2 * nd] = op; draws[2 * nd + 1] = count; nd++;
            nv += count; ni += gfx_idx_count(prim, count);
            if (maxidx) gfx_index_extents(op & 7, dl + at + 3, count, maxidx);
            fmts |= 1u << (op & 7);
        }
        at += 3 + count * vs;
    }
    *nd_ = nd; *nv_ = nv; *ni_ = ni; *fmts_ = fmts;
    return nd && nv <= MESH_MAXV;
}
static void mesh_fetch(const u8* dl, u32 size, GfxRawVertex* out) {
    u32 at = 0;
    while (at < size) {
        u8 op = dl[at];
        if (op == 0x00) { at++; continue; }
        u32 count = ((u32)dl[at + 1] << 8) | dl[at + 2], vs = gfx_vertex_size(op & 7);
        if (count) { gfx_fetch_vertices(op & 7, dl + at + 3, count, out); out += count; }
        at += 3 + count * vs;
    }
}
static u32 g_mesh_draws[2 * MESH_MAXDRAWS];
static bool mesh_build(const NAStep* st, const u8* dl, const SkinActive* sk, u64 dlh) {   /* sk: a character's list (skin_play) */
    u32 nd = 0, nv = 0, ni = 0, fmts = 0, maxidx[12];
    memset(maxidx, 0xFF, sizeof maxidx);
    bool ok = mesh_walk(dl, st->size, g_mesh_draws, &nd, &nv, &ni, maxidx, &fmts);
    if (!sk) { if (ok && maxidx[0] != 0xFFFFFFFFu && skin_find(gr_cp[0xA0])) ok = false; }   /* a posed array: GPU skinning */
    else if (ok) {                                        /* nothing may come from the posed arrays themselves */
        if (maxidx[0] == 0xFFFFFFFFu || maxidx[0] >= sk->count) ok = false;
        if (maxidx[1] != 0xFFFFFFFFu && (maxidx[1] >= sk->count || gr_cp[0xA1] != sk->nrm_out)) ok = false;
        for (u32 f = 0; f < 8; f++)                       /* (three normals per vertex: read from the posed array) */
            if ((fmts & (1u << f)) && ((gr_cp[0x70 + f] >> 9) & 1) && ((gr_cp[0x70 + f] >> 31) & 1)) ok = false;
    }
    if (ok && (g_mesh_vused + nv > GFX_MESH_VERTS || g_mesh_iused + ni > GFX_MESH_IDX || g_mt_n > MESH_SLOTS * 3 / 4))
        mesh_reset_all();
    NAMesh* m = mesh_slot(st->addr);
    if (!m) { mesh_reset_all(); m = mesh_slot(st->addr); }
    u8 fails = m->addr ? m->fails : 0;
    if (!m->addr) g_mt_n++;
    free(m->copy);
    memset(m, 0, sizeof *m);
    m->addr = st->addr; m->size = st->size; m->fails = fails;
    u32 ns = 0, nr = 0, nf = 0;
#define SIG_(r) do { m->sreg[ns] = (u8)(r); m->sval[ns] = gr_cp[(r)]; ns++; } while (0)
    if (ok) {
        SIG_(0x30); SIG_(0x40); SIG_(0x50); SIG_(0x60);
        for (u32 f = 0; f < 8 && ok; f++)
            if (fmts & (1u << f)) { if (++nf > 2) ok = false; else { SIG_(0x70 + f); SIG_(0x80 + f); SIG_(0x90 + f); } }
        if (!sk) { m->rng[nr].addr = st->addr; m->rng[nr].len = st->size; nr++; }
        else {
            const u8* in[4] = {sk->pos_in, sk->nrm_in, sk->weights, sk->indices};
            const u32 per = sk->type == 2 ? 2 : sk->type == 4 ? 4 : 3;
            for (u32 i = 0; i < 4; i++) { m->skin_in[i] = in[i]; m->rng[nr].addr = (u32)(in[i] - ram_at(0)); m->rng[nr].len = sk->count * (i < 2 ? 12 : per); nr++; }
            m->skin_n = sk->count; m->skin_type = sk->type; m->dlh = dlh;
        }
        for (u32 a = 0; a < 12 && ok; a++) {
            if (maxidx[a] == 0xFFFFFFFFu) continue;
            if (sk && a < 2) { SIG_(0xB0 + a); continue; }
            SIG_(0xA0 + a); SIG_(0xB0 + a);
            u64 len = ((u64)maxidx[a] + 1) * gr_cp[0xB0 + a];
            if (!len || len > (8u << 20)) { ok = false; break; }
            m->rng[nr].addr = gr_cp[0xA0 + a]; m->rng[nr].len = (u32)len; nr++;
        }
        m->nsig = (u8)ns; m->nrng = (u8)nr;
        if (ok) m->fp = mesh_fp(m, &ok);
    }
#undef SIG_
    if (!ok) { m->state = 2; st_mesh_no++; return false; }
    u32 id = g_mesh_next++;
    GfxRawVertex* out;
    static GfxRawVertex* tmp;
    static u32 tmp_cap;
    if (!g_threaded) {
        if (nv > tmp_cap) { tmp_cap = nv * 2; tmp = (GfxRawVertex*)realloc(tmp, tmp_cap * sizeof(GfxRawVertex)); }
        out = tmp;
        mesh_fetch(dl, st->size, out);
        gfx_mesh_define(id, g_mesh_draws, nd, out, nv);
    } else {
        u64 bytes = 8 + 16 + 8ull * nd + (u64)nv * sizeof(GfxRawVertex);
        u32 len = (u32)((bytes + 7) & ~7ull);
        u8* r = reserve(&g_r2, len, NULL);
        ((Rec*)r)->type = R_MESHDEF; ((Rec*)r)->len = len;
        u32* a = (u32*)(r + 8);
        a[0] = id; a[1] = nd; a[2] = nv; a[3] = 0;
        memcpy(a + 4, g_mesh_draws, 8 * nd);
        out = (GfxRawVertex*)(a + 4 + 2 * nd);
        mesh_fetch(dl, st->size, out);
    }
    if (g_mesh_mode == MESH_VERIFY) {
        m->copy = (GfxRawVertex*)malloc((size_t)nv * sizeof(GfxRawVertex));
        memcpy(m->copy, out, (size_t)nv * sizeof(GfxRawVertex));
    }
    m->state = 1; m->gen = g_mesh_gen; m->id = id; m->nv = nv;
    g_mesh_vused += nv; g_mesh_iused += ni;
    st_mesh_def++;
    if (((gr_bp[0x00] >> 14) & 3) != 3) mesh_draw_q(id);
    return true;
}
/* verify mode: the cached vertices against a fresh fetch */
static bool mesh_verify(const NAMesh* m, const NAStep* st, const u8* dl) {
    static GfxRawVertex* tmp;
    static u32 tmp_cap;
    static u32 draws[2 * MESH_MAXDRAWS];
    u32 nd, nv, ni, fmts;
    st_mesh_vcmp++;
    bool same = mesh_walk(dl, st->size, draws, &nd, &nv, &ni, NULL, &fmts) && nv == m->nv && m->copy;
    if (same) {
        if (nv > tmp_cap) { tmp_cap = nv * 2; tmp = (GfxRawVertex*)realloc(tmp, tmp_cap * sizeof(GfxRawVertex)); }
        mesh_fetch(dl, st->size, tmp);
        same = !memcmp(tmp, m->copy, (size_t)nv * sizeof(GfxRawVertex));
    }
    if (!same && st_mesh_vbad++ < 10)
        fprintf(stderr, "MESHV display list %08X size %u: the cached vertices differ from a fresh fetch (%u vertices)%c",
                st->addr, st->size, m->nv, 10);
    return same;
}
/* a replay's display list: drawn from the cache (building it first if needed); false = decode it as before */
static bool mesh_play(const NAStep* st, const u8* dl) {
    if (g_mesh_mode < 0) {
        const char* e = getenv("SNC_MESHCACHE");
        g_mesh_mode = !e ? MESH_ON : !strcmp(e, "verify") ? MESH_VERIFY : atoi(e) ? MESH_ON : MESH_OFF;
    }
    if (!g_mesh_mode || !g_gfx_gpuvtx || gr_xf[0x1026] != 0 || g_suppress || g_rig_on || nmodel_dumping() || !st->size)
        return false;
    if (!g_mt) g_mt = (NAMesh*)calloc(MESH_SLOTS, sizeof(NAMesh));
    NAMesh* m = mesh_slot(st->addr);
    if (m && m->addr && m->size == st->size) {
        if (m->state == 2) return false;
        if (m->state == 1 && m->gen == g_mesh_gen) {
            bool ok = true;
            for (u32 i = 0; i < m->nsig; i++) if (gr_cp[m->sreg[i]] != m->sval[i]) { ok = false; break; }
            if (!ok) st_mesh_sig++;
            else if (mesh_fp(m, &ok) != m->fp || !ok) { ok = false; st_mesh_stale++; }
            if (ok && g_mesh_mode == MESH_VERIFY && !mesh_verify(m, st, dl)) ok = false;
            if (ok) {
                st_mesh_hit++; st_mesh_verts += m->nv;
                if (m->hits < 0xFFFF && ++m->hits == 64) m->fails = 0;
                if (((gr_bp[0x00] >> 14) & 3) != 3) mesh_draw_q(m->id);
                return true;
            }
            m->hits = 0;
            if (++m->fails > 12) { m->state = 2; free(m->copy); m->copy = NULL; st_mesh_no++; return false; }   /* keeps changing */
        }
    }
    return mesh_build(st, dl, NULL, 0);
}
/* A character's display list (2026-12-29): its bones change every picture, its vertices (bind pose, weights, colours, texture
   coordinates) never do. They were fetched, queued and uploaded again every time: ~10,000 - 17,000 vertices in ~2,000 strips a
   picture, 95 % of all uncached ones. From the cache as above; the key is the list's whole content, the bind pose arrays and the
   registers. The game thread marks a display list (R_DLMARK) before its bytes (R_RAW). SNC_SKINCACHE=0 off */
static u32 g_dlm_addr, g_dlm_size;
static u64 st_skin_hit, st_skin_def;
static bool skin_draw_pre(SkinActive* sk);
static inline bool drop_view(void);
static u32 g_nfx_rec;
static void mesh_mode_init(void) {
    if (g_mesh_mode >= 0) return;
    const char* e = getenv("SNC_MESHCACHE");
    g_mesh_mode = !e ? MESH_ON : !strcmp(e, "verify") ? MESH_VERIFY : atoi(e) ? MESH_ON : MESH_OFF;
}
static bool skin_play(u32 addr, const u8* dl, u32 size) {
    mesh_mode_init();
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_SKINCACHE"); on = !(e && !strcmp(e, "0")); }
    if (!on || !g_mesh_mode || !g_gfx_gpuvtx || gr_xf[0x1026] != 0 || g_suppress || g_cap || g_rig_on || g_nfx_rec || g_nodraw || nmodel_dumping()) return false;
    if (((gr_cp[0x50] >> 9) & 3) < 2 || (gr_bp[0xFE] & 0xFFFFFF) != 0xFFFFFF) return false;
    SkinActive* sk = (SkinActive*)skin_find(gr_cp[0xA0]);
    if (!sk || sk->model >= 0 || drop_view()) return false;
    if (!g_mt) g_mt = (NAMesh*)calloc(MESH_SLOTS, sizeof(NAMesh));
    const u64 h = fp_bytes(0x9E3779B97F4A7C15ull ^ size, dl, size);
    NAStep st; st.addr = addr; st.size = size;
    NAMesh* m = mesh_slot(addr);
    if (m && m->addr && m->size == size) {
        if (m->state == 2) return false;
        if (m->state == 1 && m->gen == g_mesh_gen) {
            bool ok = m->dlh == h && m->skin_n == sk->count && m->skin_type == sk->type && m->skin_in[0] == sk->pos_in &&
                      m->skin_in[1] == sk->nrm_in && m->skin_in[2] == sk->weights && m->skin_in[3] == sk->indices;
            for (u32 i = 0; ok && i < m->nsig; i++) if (gr_cp[m->sreg[i]] != m->sval[i]) ok = false;
            if (!ok) st_mesh_sig++;
            else if (mesh_fp(m, &ok) != m->fp || !ok) { ok = false; st_mesh_stale++; }
            if (ok && g_mesh_mode == MESH_VERIFY && !mesh_verify(m, &st, dl)) ok = false;
            if (ok) {
                skin_draw_pre(sk);
                st_skin_hit++; st_mesh_verts += m->nv;
                if (m->hits < 0xFFFF && ++m->hits == 64) m->fails = 0;
                if (((gr_bp[0x00] >> 14) & 3) != 3) mesh_draw_q(m->id);
                return true;
            }
            m->hits = 0;
            if (++m->fails > 12) { m->state = 2; free(m->copy); m->copy = NULL; st_mesh_no++; return false; }
        }
    }
    skin_draw_pre(sk);
    if (!mesh_build(&st, dl, sk, h)) return false;
    st_skin_def++;
    return true;
}

/* replay: the recipe with this frame's matrices, the display lists, then every register back as it was */
static void na_play(const NAtomPayload* p) {
    if (p->id >= g_nrec || !g_rec[p->id].s) { st_na_miss++; return; }
    const NARecipe* r = &g_rec[p->id];
    /* only the registers the recipe writes (w is cumulative: the last step's list has them all), in index order as
       before; was a pass over all NA_N registers per step and for the originals (2026-11-23) */
    const NAStep* last = r->n ? &r->s[r->n - 1] : NULL;
    u32 orig[NA_N];
    if (last) for (u32 j = 0; j < last->nw; j++) orig[last->wl[j]] = na_get(last->wl[j]);
    u32 tl_off[64], tl64[64], tl65[64], ntl = 0;
    for (u32 k = 0; k < r->n; k++) {
        const NAStep* st = &r->s[k];
        for (u32 j = 0; j < st->nw; j++) {
            u32 i = st->wl[j];
            u32 v = st->v[i];
            if (i >= NA_POS && i < NA_POS + 12) v = fbits(p->pos[i - NA_POS]);
            else if (i == NA_MATCOL && (p->nrm & 2) && k < p->ncol) v = p->col[k];
            else if (i >= NA_NRM && i < NA_NRM + 9 && (p->nrm & 1)) v = fbits(p->nm[i - NA_NRM]);
            na_set(i, v);
        }
        if (st->t65) {
            u32 off = st->t65 & 0x3FF;
            if (g_tl65[off] != st->t65 || g_tl64[off] != st->t64) {
                bool known = false;
                for (u32 j = 0; j < ntl; j++) if (tl_off[j] == off) known = true;
                if (!known && ntl < 64) { tl_off[ntl] = off; tl64[ntl] = g_tl64[off]; tl65[ntl] = g_tl65[off]; ntl++; }
                bp_apply(0x64, st->t64);
                bp_apply(0x65, st->t65);
            }
        }
        const u8* dl = ram_at(st->addr & 0x03FFFFFFu);
        if (dl && !mesh_play(st, dl)) raw_apply(dl, st->size);
    }
    if (last) for (u32 j = 0; j < last->nw; j++) na_set(last->wl[j], orig[last->wl[j]]);   /* w is cumulative */
    for (u32 j = 0; j < ntl; j++)
        if (tl65[j] && (g_tl65[tl_off[j]] != tl65[j] || g_tl64[tl_off[j]] != tl64[j])) { bp_apply(0x64, tl64[j]); bp_apply(0x65, tl65[j]); }
    st_na_play++;
}
static void na_payload(const NAtomPayload* p) {
    if (p->nrm & 0x100u) { if (!g_nodraw && !drop_view()) na_play(p); }       /* (a replay restores what it set: nothing kept) */
    else { g_vpay = *p; g_have_vpay = true; }
}
void gfxq_na_report(void) {
    if (st_mesh_def || st_mesh_no)
        fprintf(stderr, "mesh cache, characters: %llu meshes defined, %llu cached draws%c", (unsigned long long)st_skin_def, (unsigned long long)st_skin_hit, 10);
        fprintf(stderr, "mesh cache: %llu meshes defined, %llu cached draws (%llu vertices not fetched; %llu fetched for other draws), "
                        "%llu register mismatches, %llu stale by fingerprint, %llu invalidated in place, %llu display lists not "
                        "cacheable, %llu resets%c",
                (unsigned long long)st_mesh_def, (unsigned long long)st_mesh_hit, (unsigned long long)st_mesh_verts,
                (unsigned long long)st_fetch_v, (unsigned long long)st_mesh_sig, (unsigned long long)st_mesh_stale,
                (unsigned long long)st_mesh_inval, (unsigned long long)st_mesh_no, (unsigned long long)st_mesh_reset, 10);
    if (g_mesh_mode == MESH_VERIFY)
        fprintf(stderr, "mesh cache verify: %llu cached draws fetched again and compared, %llu differ%c",
                (unsigned long long)st_mesh_vcmp, (unsigned long long)st_mesh_vbad, 10);
    if (!st_na_rec && !st_na_play) return;
    fprintf(stderr, "native atomics (decode): %llu recipes, %llu compared (%llu differ, %llu matrix differ), %llu replayed, %llu missing%c",
            (unsigned long long)st_na_rec, (unsigned long long)st_na_cmp, (unsigned long long)st_na_bad,
            (unsigned long long)st_na_mtx_bad, (unsigned long long)st_na_play, (unsigned long long)st_na_miss, 10);
    for (u32 i = 0; i < NA_N; i++)
        if (st_na_bad_reg[i])
            fprintf(stderr, "  %s %03X differs %llu times%c", i < NA_NBP ? "BP" : i < NA_POS ? "CP" : "XF",
                    i < NA_NBP ? NA_BP[i] : i < NA_POS ? NA_CP[i - NA_NBP] : NA_XF[i - NA_POS], (unsigned long long)st_na_bad_reg[i], 10);
}

static inline void cp_set(u32 r, u32 v) {
    r &= 0xFF;
    if (g_cap) { g_cap_cp[r] = 1; if (g_cid && g_na_cpi[r]) g_cap_w[g_na_cpi[r] - 1] = 1; }
    if (gr_cp[r] != v) { gr_cp[r] = v; g_gr_cp_gen++; }
}
static inline void xf_apply(u32 addr, u32 v) {
    if (addr >= 0x1100) return;
    if (g_cap) { g_cap_xf[addr] = 1; if (g_cid && g_na_xfi[addr]) g_cap_w[g_na_xfi[addr] - 1] = 1; }
    if (gr_xf[addr] != v) {
        if (addr >= 0x600 && addr < 0x680) g_gr_light_gen++;
        else if (addr >= 0x1009 && addr <= 0x1011) g_gr_chan_gen++;
    }
    gr_xf[addr] = v;
    /* the GL side's XF registers; with the GPU vertex stage also the matrices and lights */
    if (addr >= 0x1000 || (g_gfx_gpuvtx && addr < 0x680)) to_gl2(R_XF1, addr, v);
}
/* ---- NFX (nfx.c, BP 0x74): capture / replay of a guest render function's GX stream ----
   begin (op 1): the full register state is snapshotted and every command until end (op 2) is recorded as raw
   command bytes; replay (op 3): the state is set to the snapshot, the commands run, every register goes back. */
typedef struct { u32 bp[256], cp[256], xf[0x1100], tev[8]; u8* b; u32 n, cap; bool ok; } NfxRec;
static NfxRec g_nfx[17], g_nfx_tmp;
static u32 g_nfx_rec;                                        /* recording into g_nfx_tmp for this id */
static bool g_nfx_bad;                                       /* a record kind that cannot be kept as raw bytes */
static u64 st_nfx_cap, st_nfx_play, st_nfx_cmp, st_nfx_diff, st_nfx_miss;
static void nfx_add(const void* q, u32 n) {
    NfxRec* r = &g_nfx_tmp;
    if (r->n + n > r->cap) { r->cap = (r->n + n) * 2 + 4096; r->b = (u8*)realloc(r->b, r->cap); }
    memcpy(r->b + r->n, q, n);
    r->n += n;
}
static void nfx_add_be32(u32 v) { u8 b[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v}; nfx_add(b, 4); }
/* BP registers that trigger something (copies, TLUT loads, tokens, the port's markers): never set as state */
static inline bool nfx_bp_action(u32 r) {
    return r == 0x45 || r == 0x46 || r == 0x47 || r == 0x48 || r == 0x52 || r == 0x65 || r == 0x66 || r == 0x67 ||
           (r >= 0x70 && r <= 0x7F) || r == 0xFE;
}
static inline void bp_apply(u32 r, u32 v);
static void nfx_set_state(const u32* bp, const u32* cp, const u32* xf, const u32* tev) {
    for (u32 r = 0; r < 256; r++) if (cp[r] != gr_cp[r]) cp_set(r, cp[r]);
    for (u32 a = 0; a < 0x1100; a++) if (xf[a] != gr_xf[a]) xf_apply(a, xf[a]);
    for (u32 i = 0; i < 8; i++) if (tev[i] != g_tevreg[i]) bp_apply(0xE0 + i, tev[i]);
    for (u32 r = 0; r < 256; r++) {
        if (nfx_bp_action(r) || bp[r] == gr_bp[r]) continue;
        if ((r & 0xF8) == 0xE0 && !(bp[r] & 0x800000u)) continue;   /* (a register value: put back above) */
        bp_apply(r, bp[r]);
    }
}
static void raw_apply(const u8* p, u32 n);
static void nfx_marker(u32 v) {
    u32 op = (v >> 22) & 3, id = v & 0x3FFFFF;
    if (id == 0 || id > 16) return;
    if (op == 1) {                                           /* begin */
        NfxRec* t = &g_nfx_tmp;
        memcpy(t->bp, gr_bp, sizeof gr_bp); memcpy(t->cp, gr_cp, sizeof gr_cp); memcpy(t->xf, gr_xf, sizeof gr_xf);
        memcpy(t->tev, g_tevreg, sizeof g_tevreg);
        t->n = 0;
        g_nfx_rec = id;
        g_nfx_bad = false;
    } else if (op == 2) {                                    /* end */
        if (g_nfx_rec != id) { g_nfx_rec = 0; return; }
        g_nfx_rec = 0;
        if (g_nfx_bad) return;
        NfxRec* r = &g_nfx[id];
        st_nfx_cap++;
        if (r->ok) {                                         /* (verify mode: the same stream every time?) */
            st_nfx_cmp++;
            if (r->n != g_nfx_tmp.n || memcmp(r->b, g_nfx_tmp.b, r->n)) {   /* (the entry state differs by nature) */
                if (st_nfx_diff++ < 5) {
                    u32 k = 0;
                    while (k < r->n && k < g_nfx_tmp.n && r->b[k] == g_nfx_tmp.b[k]) k++;
                    fprintf(stderr, "[nfx] id %u capture differs: %u / %u bytes, first at %u; state bp %d cp %d xf %d\n",
                            id, r->n, g_nfx_tmp.n, k, memcmp(r->bp, g_nfx_tmp.bp, sizeof r->bp) != 0,
                            memcmp(r->cp, g_nfx_tmp.cp, sizeof r->cp) != 0, memcmp(r->xf, g_nfx_tmp.xf, sizeof r->xf) != 0);
                }
            }
        }
        u8* keep = r->b; u32 kcap = r->cap;
        *r = g_nfx_tmp;                                      /* (the latest capture is the one replayed) */
        r->b = (u8*)malloc(g_nfx_tmp.n ? g_nfx_tmp.n : 1); memcpy(r->b, g_nfx_tmp.b, g_nfx_tmp.n);
        r->cap = g_nfx_tmp.n; r->ok = true;
        free(keep); (void)kcap;
    } else if (op == 3) {                                    /* replay */
        NfxRec* r = &g_nfx[id];
        if (!r->ok) { st_nfx_miss++; return; }
        static u32 sbp[256], scp[256], sxf[0x1100], stev[8];
        memcpy(sbp, gr_bp, sizeof sbp); memcpy(scp, gr_cp, sizeof scp); memcpy(sxf, gr_xf, sizeof sxf);
        memcpy(stev, g_tevreg, sizeof stev);
        nfx_set_state(r->bp, r->cp, r->xf, r->tev);
        gr_bp[0xFE] = 0xFFFFFF;
        raw_apply(r->b, r->n);
        nfx_set_state(sbp, scp, sxf, stev);
        gr_bp[0xFE] = sbp[0xFE];
        st_nfx_play++;
    }
}
void gfxq_nfx_report(void) {
    if (!st_nfx_cap && !st_nfx_play) return;
    fprintf(stderr, "native effects (decode): %llu captures, %llu replays, %llu missing; verify %llu compared, %llu differ\n",
            (unsigned long long)st_nfx_cap, (unsigned long long)st_nfx_play, (unsigned long long)st_nfx_miss,
            (unsigned long long)st_nfx_cmp, (unsigned long long)st_nfx_diff);
}
static inline void bp_apply(u32 r, u32 v) {
    r &= 0xFF;
    if (r == 0x74) { nfx_marker(v); gr_bp[r] = v; return; }   /* NFX (nfx.c) */
    if (r == 0x78)                                           /* native atomics: key table reset */
        for (u32 i = 0; i < g_nrec; i++) { free(g_rec[i].s); g_rec[i].s = NULL; g_rec[i].n = 0; }
    if (r == 0x7B) { g_cap = true; g_cap_n++; na_cap_start(v); }
    else if (r == 0x7A) { g_cap = false; na_cap_end(); }
    else if (g_cap) {
        g_cap_bp[r] = 1;
        if (g_cid && g_na_bpi[r] && ((r & 0xF8) != 0xE0 || !(v & 0x800000u))) g_cap_w[g_na_bpi[r] - 1] = 1;
        if (g_cid && r == 0x65) { g_cap_t64 = gr_bp[0x64]; g_cap_t65 = v; }
    }
    if (r == 0x65) { g_tl64[v & 0x3FF] = gr_bp[0x64]; g_tl65[v & 0x3FF] = v; }   /* last TLUT load per TMEM offset */
    if (r == 0x52) g_dec_copies++;                           /* EFB copies seen (native model passes) */
    if ((r & 0xF8) == 0xE0 && !(v & 0x800000u)) g_tevreg[r & 7] = v;
    gr_bp[r] = v;
    if (r == 0x7F) { g_view_cur = v & 0xFF; g_views_cur = (v >> 8) & 0xFF; }
    /* no-draw: no copy, no frame shown. Another player's view: its EFB texture copies go; the DISPLAY copy stays
       (the game makes it inside the first view of the next frame) */
    if (r == 0x52 && (g_nodraw || (drop_view() && !(v & (1u << 14))))) return;
    if (r == 0x65 && g_gfx_on) dec_tlut_load(v);         /* (in stream order, as the GL stage did it) */
    if (r == 0x52 && (v & (1u << 14)) && !(v >> 23 & 1)) {
        atomic_fetch_add_explicit(&g_dec_frames, 1, memory_order_relaxed);
        void rate_picture(int, u64, u64); rate_picture(2, SDL_GetTicksNS(), g_r1.idle_ns);
    }
    to_gl2(R_BP, r, v);
}
/* a draw: decode its vertices (skipped where the GL side would drop it: cull all) and pass them on */
static GfxVertex* g_tmp_vtx;
static u32 g_tmp_cap;
/* rigid model packs (natom.c, BP 0x76): the draws of the atomic between "on" and "off" are a rigid model's; one the
   packs replace is drawn natively at its first 3D draw and its own draws are dropped (dump: collected) */
static bool g_rig_on;
static int g_rig_model = -1;
static u32 g_rig_tex[64], g_rig_ntex;                  /* the textures its meshes used so far, in order (= slots) */
static void rig_apply(u64 key, int model, bool on) {
    if (on) {
        g_rig_on = true; g_rig_model = model; g_rig_ntex = 0;
        if (model < 0 && nmodel_dumping()) nmodel_rigid_begin(key);
    } else {
        if (g_rig_on && g_rig_model < 0 && nmodel_dumping()) nmodel_rigid_end();
        g_rig_on = false; g_rig_model = -1;
    }
}
static void nmodel_draw_q(u32 id, u32 ma, u32 mb, u32 slot) {
    if ((gr_cp[0x50] >> 11) & 3) id |= 0x40000000u;     /* the game's draw has normals */
    dec_tex();
    if (!g_threaded) { gfx_draw_nmodel(id, ma, mb, slot); return; }
    u8* r = reserve(&g_r2, 24, NULL);
    ((Rec*)r)->type = R_NMODEL; ((Rec*)r)->len = 24;
    u32* a = (u32*)(r + 8);
    a[0] = id; a[1] = ma; a[2] = mb; a[3] = slot;
}

/* before a character's draws (sk; NULL = another draw): its bones, its hat, its replacement model. true = the draw itself is
   dropped (replaced). All draws of a display list share one state: once per list is the same as once per draw */
static bool skin_draw_pre(SkinActive* sk) {
    static const SkinActive* last_replaced;
    static u64 last_copies;
    if (!sk || sk->model < 0 || g_dec_copies != last_copies) last_replaced = NULL;   /* or an EFB copy since */
    last_copies = g_dec_copies;
    if (sk) skin_use(sk);                                    /* its own bones (another may have been skinned since) */
    {   /* its racer's hat (hats.c): drawn once, at the first of its draws (as a replacement model, below); on the
           character select (no racer) the hat of the panel it is drawn in - which side of the screen: its position
           matrix's translation in view space (both panels draw one shared model, once each) */
        static const SkinActive* last_hat; static u64 hat_copies; static int last_side;
        int model = sk ? sk->hat_model : -1, side = 0;
        if (sk && model < 0) {
            u32 mi = gr_cp[0x30] & 63, tb = gr_xf[mi * 4 + 3]; float tx; memcpy(&tx, &tb, 4);
            int hats_cs_hat(u64 key, float view_x, float screen_x, int* panel); float gfx_ui_wide(void);
            float tz, pa, pb; memcpy(&tz, &gr_xf[mi * 4 + 11], 4); memcpy(&pa, &gr_xf[0x1020], 4); memcpy(&pb, &gr_xf[0x1021], 4);
            const float sx = tz < -1e-3f ? 320.0f + 320.0f * gfx_ui_wide() * (pa * tx + pb * tz) / -tz : 320.0f;   /* (menu units) */
            int panel = 0; int h = hats_cs_hat(sk->key, tx, sx, &panel);
            {   static int lg = -1; static u32 k; if (lg < 0) lg = getenv("SNC_CSPOS") != NULL;   /* (tests) */
                if (lg && k++ % 500 == 0) fprintf(stderr, "cshat: model at %.0f: panel %d hat %d%c", sx, panel, h, 10); }
            if (h > 0) { int hats_model(const SkinActive* a, int hat, int type); model = hats_model(sk, h, -1); side = panel; }
        }
        if (!sk || model < 0 || g_dec_copies != hat_copies) last_hat = NULL;
        hat_copies = g_dec_copies;
        if (sk && model >= 0 && (last_hat != sk || last_side != side)) { last_hat = sk; last_side = side; nmodel_draw_q((u32)model, gr_cp[0x30], gr_cp[0x40], 0xFFFFFFFFu); }
    }
    if (sk && sk->model >= 0) {
        if (last_replaced != sk) { last_replaced = sk; nmodel_draw_q((u32)sk->model, gr_cp[0x30], gr_cp[0x40], 0xFFFFFFFFu); }
        return true;
    }
    return false;
}
static void dec_draw(u8 op, const u8* data, u32 count) {
    if (!g_gfx_on || !count) return;
    u32 prim = (op >> 3) & 7;
    if (prim <= 4 && ((gr_bp[0x00] >> 14) & 3) == 3) return;   /* triangles with cull all */
    if (g_cap) g_cap_draws++;
    if (g_suppress || g_nodraw || drop_view()) return;
    if (g_gfx_gpuvtx && gr_xf[0x1026] == 0) {                  /* 3D: attributes only, XF on the GPU */
        static GfxRawVertex* tmp;
        static u32 cap;
        /* a character replaced by a native model (nmodel.c): its draws are dropped and the model is drawn once, at
           the first of them, with the state of that moment (all of a character's draws share one state). A run of
           its draws ends at a draw with another position array or at an EFB copy. Only draws that read positions
           BY INDEX from a posed array count: a draw with direct positions (the blob shadows) can leave the array
           register pointing at one. */
        SkinActive* sk = ((gr_cp[0x50] >> 9) & 3) >= 2 ? (SkinActive*)skin_find(gr_cp[0xA0]) : NULL;
        if (skin_draw_pre(sk)) return;
        if (g_rig_on && g_rig_model >= 0) {                     /* the first draw of a texture: that slot */
            u32 ki = gr_bp[0x94] ^ (gr_bp[0x88] << 1), k = 0;
            while (k < g_rig_ntex && g_rig_tex[k] != ki) k++;
            if (k == g_rig_ntex && k < 64) {
                g_rig_tex[g_rig_ntex++] = ki;
                nmodel_draw_q((u32)g_rig_model | 0x80000000u, gr_cp[0x30], gr_cp[0x40], k);
            }
            return;
        }
        if (!g_threaded) {
            dec_tex();
            if (count > cap) { cap = count * 2; tmp = (GfxRawVertex*)realloc(tmp, cap * sizeof(GfxRawVertex)); }
            gfx_fetch_vertices(op & 7, data, count, tmp);
            if (nmodel_dumping()) nmodel_collect(op, tmp, count);
            gfx_draw_raw(op, tmp, count);
            return;
        }
        st_fetch_v += count;
        u64 bytes = 16 + (u64)count * sizeof(GfxRawVertex);
        if (bytes > QSIZE / 4) return;
        dec_tex();
        u32 len = (u32)((bytes + 7) & ~7ull);
        u8* r = reserve(&g_r2, len, NULL);
        ((Rec*)r)->type = R_RAWV; ((Rec*)r)->len = len;
        u32* a = (u32*)(r + 8);
        a[0] = op; a[1] = count;
        gfx_fetch_vertices(op & 7, data, count, (GfxRawVertex*)(a + 2));
        if (nmodel_dumping()) nmodel_collect(op, (GfxRawVertex*)(a + 2), count);
        return;
    }
    if (!g_threaded) {
        dec_tex();
        if (count > g_tmp_cap) { g_tmp_cap = count * 2; g_tmp_vtx = (GfxVertex*)realloc(g_tmp_vtx, g_tmp_cap * sizeof(GfxVertex)); }
        gfx_decode_vertices(op & 7, data, count, g_tmp_vtx);
        gfx_draw_vtx(op, g_tmp_vtx, count);
        return;
    }
    u64 bytes = 16 + (u64)count * sizeof(GfxVertex);
    if (bytes > QSIZE / 4) return;
    dec_tex();
    u32 len = (u32)((bytes + 7) & ~7ull);
    u8* r = reserve(&g_r2, len, NULL);
    ((Rec*)r)->type = R_VTX; ((Rec*)r)->len = len;
    u32* a = (u32*)(r + 8);
    a[0] = op; a[1] = count;
    gfx_decode_vertices(op & 7, data, count, (GfxVertex*)(a + 2));    /* straight into the ring */
}

/* raw GX commands (whole commands; display lists already expanded by the game thread, gx.c run_cmds): full decode
   with the decode side's register copies and BP mask handling */
static inline u32 rbe32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void raw_apply(const u8* p, u32 n) {
    u32 at = 0;
    while (at < n) {
        const u8* c = p + at;
        u8 op = c[0];
        const u32 at0 = at, rec0 = g_nfx_rec;
        switch (op) {
        case 0x00: case 0x48: case 0x44: at += 1; break;
        case 0x08: cp_set(c[1], rbe32(c + 2)); at += 6; break;
        case 0x10: {
            u32 h = rbe32(c + 1), cnt = ((h >> 16) & 0xF) + 1, addr = h & 0xFFFF;
            for (u32 i = 0; i < cnt; i++) xf_apply(addr + i, rbe32(c + 5 + 4 * i));
            at += 5 + 4 * cnt;
            break;
        }
        case 0x20: case 0x28: case 0x30: case 0x38: at += 5; break;
        case 0x61: {
            u32 v = rbe32(c + 1), reg = v >> 24, data = v & 0xFFFFFF;
            if (reg != 0xFE && gr_bp[0xFE] != 0xFFFFFF) {
                data = (gr_bp[reg] & ~gr_bp[0xFE]) | (data & gr_bp[0xFE]);
                gr_bp[0xFE] = 0xFFFFFF;
            }
            bp_apply(reg, data);
            at += 5;
            break;
        }
        default:
            if (op & 0x80) {
                u32 count = ((u32)c[1] << 8) | c[2];
                dec_draw(op, c + 3, count);
                at += 3 + count * gfx_vertex_size(op & 7);
            } else at += 1;                                   /* unknown: reported by the game thread */
            break;
        }
        if (rec0 && g_nfx_rec == rec0) nfx_add(p + at0, at - at0);   /* NFX capture */
    }
}

static void dec_apply(const u8* r) {
    const Rec* h = (const Rec*)r;
    const u32* a = (const u32*)(r + sizeof(Rec));
    if (g_nfx_rec) {                                     /* NFX capture: these kinds as raw commands */
        switch (h->type) {
        case R_RAW: break;
        case R_CP: { u8 b[2] = {0x08, (u8)a[0]}; nfx_add(b, 2); nfx_add_be32(a[1]); break; }
        case R_XF: { u8 b = 0x10; nfx_add(&b, 1); nfx_add_be32(((a[1] - 1) << 16) | (a[0] & 0xFFFF));
                     for (u32 i = 0; i < a[1]; i++) nfx_add_be32(a[2 + i]); break; }
        case R_BP: { u8 b = 0x61; nfx_add(&b, 1); nfx_add_be32((a[0] << 24) | (a[1] & 0xFFFFFF)); break; }
        case R_DRAW: { u8 b[3] = {(u8)a[0], (u8)(a[1] >> 8), (u8)a[1]}; nfx_add(b, 3);
                       nfx_add(a + 3, a[1] * gfx_vertex_size(a[0] & 7)); break; }
        default: g_nfx_bad = true; break;
        }
    }
    switch (h->type) {
    case R_CP: cp_set(a[0], a[1]); break;
    case R_XF:
        for (u32 i = 0; i < a[1]; i++) xf_apply(a[0] + i, a[2 + i]);
        break;
    case R_BP: bp_apply(a[0], a[1]); break;
    case R_DRAW: dec_draw((u8)a[0], (const u8*)(a + 3), a[1]); break;
    case R_RAW: {
        const bool dl = g_dlm_size && a[0] == g_dlm_size;
        g_dlm_size = 0;
        if (!dl || !skin_play(g_dlm_addr, (const u8*)(a + 1), a[0])) raw_apply((const u8*)(a + 1), a[0]);
        break;
    }
    case R_DLMARK: g_dlm_addr = a[0]; g_dlm_size = a[1]; break;
    case R_DLREF: na_dlref(a[0], a[1]); break;
    case R_NAP: na_payload((const NAtomPayload*)a); break;
    case R_SKIN: { void skin_apply(const void*); skin_apply(a); break; }
    case R_RIG: { u64 k; memcpy(&k, a, 8); rig_apply(k, (int)a[2], a[3] != 0); break; }
    case R_MESHINV: mesh_invalidate(a[0], a[1]); break;
    case R_NODRAW: g_nodraw = a[0] != 0; break;
    case R_PRESENT: { u8* q = reserve(&g_r2, 8, NULL); ((Rec*)q)->type = R_PRESENT; ((Rec*)q)->len = 8; break; }
    case R_TOOL: { u32 len = ((const Rec*)(a) - 1)->len; u8* q = reserve(&g_r2, len, NULL); memcpy(q, (const u8*)a - 8, len); break; }
    default: break;
    }
}

static int decode_main(void* arg) {
    (void)arg;
    { void thread_note(int); thread_note(1); }
    if (getenv("SNC_PROF") && !strcmp(getenv("SNC_PROF"), "render")) { void prof_start(void); prof_start(); }
    consume(&g_r1, dec_apply);
    return 0;
}
/* SNC_GLSTALL=1 (tests): GL records that take over 4 ms, with their type and BP register */
static void gl_apply_timed(const u8* r) {
    u64 t0 = SDL_GetTicksNS();
    gl_apply(r);
    u64 dt = SDL_GetTicksNS() - t0;
    if (dt > 4000000ull) {
        static int n;
        const u32* a = (const u32*)(r + sizeof(Rec));
        if (n++ < 60)
            fprintf(stderr, "glstall: %.1f ms record type %u (a0 %08X a1 %08X) at GL frame %llu%c", dt / 1e6,
                    ((const Rec*)r)->type, a[0], a[1], (unsigned long long)atomic_load(&g_gl_frames), 10);
    }
}
static int gl_main(void* arg) {
    (void)arg;
    { void thread_note(int); thread_note(2); }
    if (!SDL_GL_MakeCurrent(g_qwin, g_qctx)) fprintf(stderr, "[gfx] GL thread: %s\n", SDL_GetError());
    if (getenv("SNC_PROF") && !strcmp(getenv("SNC_PROF"), "gl")) { void prof_start(void); prof_start(); }
    consume(&g_r2, getenv("SNC_GLSTALL") ? gl_apply_timed : gl_apply);
    SDL_GL_MakeCurrent(g_qwin, NULL);
    return 0;
}

/* ---- game thread side ---- */
static void put2(u32 type, u32 x, u32 y) {
    if (!g_gfx_on) return;
    if (!g_threaded) {                                   /* synchronous mode: straight through both stages */
        if (type == R_CP) cp_set(x, y);
        else bp_apply(x, y);
        return;
    }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = type; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = x; a[1] = y;
    publish(&g_r1);
}
void gfxq_cp(u32 reg, u32 v) { put2(R_CP, reg, v); }
void gfxq_bp(u32 reg, u32 data) { put2(R_BP, reg, data); }

void gfxq_xf(u32 addr, u32 cnt, const u8* be) {
    if (!g_gfx_on) return;
    if (!g_threaded) {
        for (u32 i = 0; i < cnt; i++)
            xf_apply(addr + i, ((u32)be[4 * i] << 24) | ((u32)be[4 * i + 1] << 16) | ((u32)be[4 * i + 2] << 8) | be[4 * i + 3]);
        return;
    }
    u32 len = (8 + 8 + 4 * cnt + 7) & ~7u;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_XF; ((Rec*)r)->len = len;
    u32* a = (u32*)(r + 8);
    a[0] = addr; a[1] = cnt;
    for (u32 i = 0; i < cnt; i++)
        a[2 + i] = ((u32)be[4 * i] << 24) | ((u32)be[4 * i + 1] << 16) | ((u32)be[4 * i + 2] << 8) | be[4 * i + 3];
    publish(&g_r1);
}

void gfxq_dlref(u32 addr, u32 size) {
    if (!g_gfx_on) return;
    if (!g_threaded) { na_dlref(addr, size); return; }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = R_DLREF; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = addr; a[1] = size;
    publish(&g_r1);
}
/* natom.c (game thread): RenderWare re-instances the instance block [addr, addr + size) in place - the mesh cache
   drops its display lists. The game waits for a draw-sync token first, so every earlier draw is done by now, and
   the draws that follow come after this record. */
void gfxq_mesh_invalidate(u32 addr, u32 size) {
    if (!g_gfx_on) return;
    if (!g_threaded) { mesh_invalidate(addr, size); return; }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = R_MESHINV; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = addr; a[1] = size;
    publish(&g_r1);
}
/* the SnC tool's 3D overlay (tool.c): the race camera's end, in stream order -> the GL thread draws it there */
void gfxq_tool(const void* cam, u32 bytes) {                   /* a ToolCam (tool.h), TOOLCAM_BYTES long */
    if (!g_gfx_on) return;
    void gfx_tool_draw(const void*);
    if (!g_threaded) { gfx_tool_draw(cam); return; }
    u32 len = (8 + bytes + 7) & ~7u;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_TOOL; ((Rec*)r)->len = len;
    memcpy(r + 8, cam, bytes);
    publish(&g_r1);
}
void gfxq_skin(const void* payload, u32 bytes) {
    if (!g_gfx_on) return;
    if (!g_threaded) { void skin_apply(const void*); skin_apply(payload); return; }
    u32 len = (8 + bytes + 7) & ~7u;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_SKIN; ((Rec*)r)->len = len;
    memcpy(r + 8, payload, bytes);
    publish(&g_r1);
}
void gfxq_rigid(u64 key, int model, bool on) {
    if (!g_gfx_on) return;
    if (!g_threaded) { rig_apply(key, model, on); return; }
    u8* r = reserve(&g_r1, 24, &st_waits_ns);
    ((Rec*)r)->type = R_RIG; ((Rec*)r)->len = 24;
    u32* a = (u32*)(r + 8);
    memcpy(a, &key, 8); a[2] = (u32)model; a[3] = on;
    publish(&g_r1);
}
void gfxq_natom(const void* payload, u32 bytes) {
    if (!g_gfx_on) return;
    if (!g_threaded) { na_payload((const NAtomPayload*)payload); return; }
    u32 len = (8 + bytes + 7) & ~7u;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_NAP; ((Rec*)r)->len = len;
    memcpy(r + 8, payload, bytes);
    publish(&g_r1);
}

/* gx.c: the next raw bytes are this display list (skin_play) */
void gfxq_dlmark(u32 addr, u32 size) {
    if (!g_gfx_on || !g_gfx_gpuvtx) return;
    if (!g_threaded) { g_dlm_addr = addr; g_dlm_size = size; return; }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = R_DLMARK; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = addr; a[1] = size;
    publish(&g_r1);
}
void gfxq_raw(const u8* data, u32 bytes) {
    if (!g_gfx_on || !bytes) return;
    if (!g_threaded) {
        const bool dl = g_dlm_size && bytes == g_dlm_size;
        g_dlm_size = 0;
        if (!dl || !skin_play(g_dlm_addr, data, bytes)) raw_apply(data, bytes);
        return;
    }
    u32 len = (8 + 4 + bytes + 7) & ~7u;
    if (len > QSIZE / 4) return;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_RAW; ((Rec*)r)->len = len;
    u32* a = (u32*)(r + 8);
    a[0] = bytes;
    memcpy(a + 1, data, bytes);
    publish(&g_r1);
}

void gfxq_draw(u8 op, const u8* data, u32 count, u32 bytes) {
    if (!g_gfx_on) return;
    if (!g_threaded) { dec_draw(op, data, count); return; }
    u32 len = (8 + 12 + bytes + 7) & ~7u;
    if (len > QSIZE / 4) return;
    u8* r = reserve(&g_r1, len, &st_waits_ns);
    ((Rec*)r)->type = R_DRAW; ((Rec*)r)->len = len;
    u32* a = (u32*)(r + 8);
    a[0] = op; a[1] = count; a[2] = bytes;
    memcpy(a + 3, data, bytes);
    publish(&g_r1);
}

/* wait until both stages have done everything queued: the decode thread has passed it all on once ring 1 is
   drained, then ring 2 */
void gfxq_sync(void) {
    if (!g_threaded) return;
    st_syncs++;
    if (atomic_load_explicit(&g_r1.tail, memory_order_acquire) == atomic_load_explicit(&g_r1.head, memory_order_relaxed) &&
        atomic_load_explicit(&g_r2.tail, memory_order_acquire) == atomic_load_explicit(&g_r2.head, memory_order_acquire))
        return;
    u64 t0 = SDL_GetTicksNS();
    wait_drained(&g_r1);
    st_wait_r1_ns += SDL_GetTicksNS() - t0;                /* the decode stage's part */
    wait_drained(&g_r2);
    st_waits_ns += SDL_GetTicksNS() - t0;
}

/* PE token / draw done (gx.c): the game may reuse what it queued so far once this returns. Only the decode stage
   reads guest RAM (vertex arrays, display lists, textures, palettes), so it must have drained; the GL stage may stay
   up to ~50 ms of display copies behind (SNC_GFX_LAG=<copies> to set it: 3 at 60 Hz, 12 at 240 Hz). When the GL
   stage keeps up - the normal case - this adds no delay; it lets the game go on through a GL hiccup (a present that
   blocks 10-30 ms in the driver / compositor) instead of stalling with it: with 1 the game thread stalled 30-50 ms,
   caught up afterwards and the audio queue overflowed - a dropped block, an audible pop (2026-11-23).
   SNC_GFX_SYNC=full: wait for both stages (as before 2026-11-23). */
u32 vi_get_hz(void);
void gfxq_sync_frame(void) {
    static int mode = -1;
    static u64 lag_env;
    if (mode < 0) {
        const char* e = getenv("SNC_GFX_SYNC");
        mode = e && !strcmp(e, "full") ? 1 : 0;
        if ((e = getenv("SNC_GFX_LAG")) && *e) lag_env = (u64)atoi(e);
    }
    u64 lag = lag_env ? lag_env : (u64)((vi_get_hz() * 50u + 999u) / 1000u);
    if (lag < 1) lag = 1;
    if (mode == 1) { gfxq_sync(); return; }
    if (!g_threaded) return;
    st_syncs++;
    if (atomic_load_explicit(&g_r1.tail, memory_order_acquire) == atomic_load_explicit(&g_r1.head, memory_order_relaxed) &&
        atomic_load_explicit(&g_gl_frames, memory_order_acquire) + lag >= atomic_load_explicit(&g_dec_frames, memory_order_acquire))
        return;
    u64 t0 = SDL_GetTicksNS();
    extern int g_tl_on; void tl_ev(const char*, u32); if (g_tl_on > 0) tl_ev("syn0", 0);
    wd_stage(0, "waiting for the decode thread (frame sync)");
    wait_drained(&g_r1);
    st_wait_r1_ns += SDL_GetTicksNS() - t0;
    if (g_tl_on > 0) tl_ev("syn1", 0);
    wd_stage(0, "waiting for the GL thread (frame sync)");
    if (atomic_load_explicit(&g_gl_frames, memory_order_acquire) + lag < atomic_load_explicit(&g_dec_frames, memory_order_acquire)) {
        st_glw_n++;
        st_glw_behind += atomic_load(&g_dec_frames) - atomic_load(&g_gl_frames);
        u64 t1 = SDL_GetTicksNS();
        publish(&g_r2);                                  /* (the decode thread publishes per record; to be sure) */
        for (u32 n = 0; atomic_load_explicit(&g_gl_frames, memory_order_acquire) + lag < atomic_load_explicit(&g_dec_frames, memory_order_acquire); n++)
            wait_step(n, true);
        st_glw_ns += SDL_GetTicksNS() - t1;
        if (getenv("SNC_GLWAITLOG")) fprintf(stderr, "glwait: %.1f ms at decode frame %llu%c", (SDL_GetTicksNS() - t1) / 1e6,
                                             (unsigned long long)atomic_load(&g_dec_frames), 10);
    }
    st_waits_ns += SDL_GetTicksNS() - t0;
    wd_stage(0, "running the game");
}

u64 gfxq_wait_ns(void) { return st_waits_ns; }          /* (tests: SNC_AUDIOLOG stall breakdown) */

/* after a savestate load: both stages are idle, their registers follow the loaded ones */
void gfxq_after_load(void) {
    memcpy(gr_bp, gx_bp, sizeof gr_bp);
    memcpy(gr_cp, gx_cp, sizeof gr_cp);
    memcpy(gr_xf, gx_xf, sizeof gr_xf);
    memcpy(gb_bp, gx_bp, sizeof gb_bp);
    memcpy(gb_xf, gx_xf, sizeof gb_xf);
    g_gr_cp_gen++; g_gr_light_gen++; g_gr_chan_gen++;
    gfx_xf_changing(0xFFFFFFFFu);                         /* GPU vertex stage: upload all XF words again */
    if (g_mt) {                                           /* the mesh cache starts over: other RAM now (its GPU meshes
                                                             stay until the buffers fill and everything is reset) */
        for (u32 i = 0; i < MESH_SLOTS; i++) free(g_mt[i].copy);
        memset(g_mt, 0, MESH_SLOTS * sizeof *g_mt);
        g_mt_n = 0;
        g_mesh_gen++;
    }
}

static void shutdown_thread(void) {
    if (!g_thread_dec) return;
    gfxq_sync();
    atomic_store(&g_quit, 1);
    SDL_WaitThread(g_thread_dec, NULL);
    SDL_WaitThread(g_thread_gl, NULL);
    g_thread_dec = g_thread_gl = NULL;
}

/* called by gfx_init with the GL context current on this thread */
void gfxq_start(SDL_Window* w, SDL_GLContext ctx) {
    const char* e = getenv("SNC_GFX_THREAD");
    g_threaded = !(e && e[0] == '0');
    if (!g_threaded) return;
    g_r1.q = (u8*)malloc(QSIZE);
    g_r2.q = (u8*)malloc(QSIZE);
    g_r1.wake = SDL_CreateSemaphore(0);
    g_r2.wake = SDL_CreateSemaphore(0);
    g_qwin = w; g_qctx = ctx;
    SDL_GL_MakeCurrent(w, NULL);
    g_thread_gl = SDL_CreateThread(gl_main, "snc_gl", NULL);
    g_thread_dec = g_thread_gl ? SDL_CreateThread(decode_main, "snc_decode", NULL) : NULL;
    if (!g_thread_gl || !g_thread_dec) {
        fprintf(stderr, "[gfx] no render threads (%s): rendering on the game thread\n", SDL_GetError());
        if (g_thread_gl) { atomic_store(&g_quit, 1); SDL_WaitThread(g_thread_gl, NULL); atomic_store(&g_quit, 0); }
        SDL_GL_MakeCurrent(w, ctx);
        g_threaded = false;
        return;
    }
    atexit(shutdown_thread);
}

void gfxq_report(void) {
    gfxq_sync();
    gfxq_cap_report();
    gfxq_na_report();
    { void skin_report(void); skin_report(); }
    { void natom_report(void); natom_report(); }
    { void nvis_report(void); nvis_report(); }
    { void natdraw_report(void); natdraw_report(); }
    gfxq_nfx_report();
    { void nfx_report(void); nfx_report(); }
    { void natpart_report(void); natpart_report(); }
    { void natsort_report(void); natsort_report(); }
    { void natover_report(void); natover_report(); }
    { void natpq_report(void); natpq_report(); }
    { void natframe_report(void); natframe_report(); }
    { void natlight_report(void); natlight_report(); }
    if (g_threaded) {
        printf("render threads: %llu syncs, game thread waited %.2f s for them (%.2f s of it for the decode stage)\n",
               (unsigned long long)st_syncs, st_waits_ns / 1e9, st_wait_r1_ns / 1e9);
    }
    if (g_threaded)
        printf("render threads: %llu waits for the GL stage (%.2f s), %.2f frames behind on average%c",
               (unsigned long long)st_glw_n, st_glw_ns / 1e9, st_glw_n ? (double)st_glw_behind / st_glw_n : 0.0, 10);
    printf("texture hand-off: %llu textures passed on (%.1f MB), %llu freed, %llu evictions; %llu hashes, %.1f MB hashed, %llu unchanged by compare\n",
               (unsigned long long)st_tex_new, st_tex_bytes / 1048576.0, (unsigned long long)st_tex_free,
               (unsigned long long)st_tex_evict, (unsigned long long)st_tex_hashes, st_tex_hashed / 1048576.0, (unsigned long long)st_tex_same);
}

/* netplay (net.c): from here in the stream on, decode without drawing (re-run ticks) or draw again */
void gfxq_nodraw(bool on) {
    if (!g_gfx_on) return;
    if (!g_threaded) { g_nodraw = on; return; }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = R_NODRAW; ((Rec*)r)->len = 16;
    u32* a = (u32*)(r + 8);
    a[0] = on; a[1] = 0;
    publish(&g_r1);
}

/* online.c: the game thread waits (a start state on its way, a slow player): show the last picture and the port's
   overlay (a notice, a progress line) again, through both stages */
void gfxq_present_again(void) {
    if (!g_gfx_on) return;
    if (!g_threaded) { void gfx_present_again(void); gfx_present_again(); return; }
    u8* r = reserve(&g_r1, 16, &st_waits_ns);
    ((Rec*)r)->type = R_PRESENT; ((Rec*)r)->len = 16;
    publish(&g_r1);
}
