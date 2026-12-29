/* Netplay core, phase 7 step 1 (PC_PORT_PLAN.md 7.4 / 7.5 / 7.9): ticks, inputs per tick, state hashes, input
   recording / replay and the sync test. No network yet: these are the determinism checks that come first.

   A TICK is one pass of the game's main loop: a hook at its top (0x800B4F40) ends the dispatch there and m_run
   returns "tick"; the harness calls net_tick() between dispatches, where the machine can be saved and restored
   (snap.c). In tick mode:
   - the pass's measured frame time (stored at 0x800B4F50, the patch calls net_frame_dt) is exactly 1/60 s, so the
     logic does not follow how long anything took on this PC;
   - the four controllers are sampled ONCE per tick, at its start, and every SI poll inside the tick returns that
     value (input.c input_pad -> net_pad); an SI poll is forced at the tick start so the game sees it at once;
     scripted input (SNC_PRESS) is read by tick: script field = the first tick's video field + tick number;
   - the clock (RTC) is fixed (exi.c: SNC_RTC, else NET_RTC below).

   Test switches (all need SNC_TICKS=1):
     SNC_TICKHASH=path    one line per tick: tick, video field, guest cycles, state hash, the 16 part hashes
     SNC_INREC=path       the tick inputs (4 pads x 9 bytes per tick) to a file
     SNC_INPLAY=path      the tick inputs from such a file instead of the live / scripted ones
     SNC_SYNCTEST=N[:K]   every K ticks (default N) go back N ticks, re-run them with the same inputs and compare
                          each tick's state hash with the first run's; a difference stops the run and writes both
                          states (trial/net_desync_first.snap, trial/net_desync_rerun.snap: SNC_LOAD can load them)
     SNC_TICKSTOP=n       stop at the start of tick n
     SNC_TICKDT=0         keep the measured frame time (experiments) */
#include "machine.h"
#include "snap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct { u16 buttons; u8 sx, sy, cx, cy, tl, tr; bool connected; } PadState;   /* as input.c / si.c */
void input_sample(int port, PadState* p);      /* input.c: the live / scripted state of a port now */
void si_poll(void);

#define NET_RTC 1704067200ll                   /* 2024-01-01 00:00:00 UTC: the session clock when SNC_RTC is unset */
#define LOOP_TOP 0x800B4F40u
#define MAXN 64

static int g_on = -1;
static bool g_fixed_dt = true, g_skip;
static bool g_mgr;                             /* the game's own host / client modes (netmgr.c; SNC_NETMGR=1) */
static u64 g_tick, g_script_base, g_stop_at = ~0ull;
static PadState g_cur[4];
static FILE *g_hashlog, *g_rec, *g_play;
static int g_sync_n, g_sync_k;
static SnapBuf g_st[MAXN + 1];                 /* restore points: the state at the start of tick t in [t % R] */
static PadState g_in[MAXN + 1][4];             /* the inputs of tick t in [t % R] */
static u64 g_h[MAXN + 1][SNAP_PARTS + 1];      /* their hashes ([0] the whole state) */
static bool g_rerun, g_full_mode, g_check, g_rerun_draw;
void gfxq_nodraw(bool on);
/* audio.c / gfx_gl.c: a re-run tick is running (its sound is not output, no real-time pacing) */
bool net_rerunning(void) { return g_rerun; }
static u64 g_target, g_rollbacks, g_rerun_ticks;
static SnapBuf g_tmp;
static bool g_sess;                            /* a network session (below) */
static bool sess_open(const char* e);
static void sess_report(void);
static FILE* g_fasthash;                       /* SNC_FASTHASH: fast-state hash per tick (offline replays) */

/* PORT STATE: runtime state outside the savestate that changes what the guest executes or writes (natom.c key
   table: capture or replay = different cycles; natom / skin payload numbers written into the GX stream in RAM;
   ax.c's compressor position; gx.c's widescreen pause guess).
   Each module lists its variables (natom_port, skin_port); a copy goes with every restore point. A session must
   also start every PC with the same port state (net_port_reset: what a fresh process has). */
typedef struct { void* p; size_t n; } PortVar;
static PortVar g_pv[16];
static int g_npv;
static size_t g_port_bytes;
static u8* g_port[MAXN + 1];
static void port_add(void* p, size_t n) { if (g_npv < 16) { g_pv[g_npv].p = p; g_pv[g_npv].n = n; g_npv++; g_port_bytes += n; } }
static void port_init(void) {
    if (g_npv) return;
    void natom_port(void (*)(void*, size_t)); void skin_port(void (*)(void*, size_t)); void ax_port(void (*)(void*, size_t));
    natom_port(port_add);
    skin_port(port_add);
    ax_port(port_add);
    void gx_port(void (*)(void*, size_t));
    gx_port(port_add);
}
static void port_save(int i) {
    port_init();
    if (!g_port[i]) g_port[i] = (u8*)malloc(g_port_bytes);
    size_t at = 0;
    for (int k = 0; k < g_npv; k++) { memcpy(g_port[i] + at, g_pv[k].p, g_pv[k].n); at += g_pv[k].n; }
}
static void port_load(int i) {
    size_t at = 0;
    for (int k = 0; k < g_npv; k++) { memcpy(g_pv[k].p, g_port[i] + at, g_pv[k].n); at += g_pv[k].n; }
}

static u64 hash_bytes(const u8* p, size_t n);

/* ---- FAST STATE (7.5; step 2) ----
   A restore point is: the pages of the WATCHED REGIONS (guest RAM incl. registry RAM, ARAM, natom's key table)
   that changed, as undo records, + the small machine blob (snap.c fast state: everything else of the savestate,
   ~122 KB) + the port variables. The regions are allocated with MEM_WRITE_WATCH; at each tick start GetWriteWatch
   lists the pages written since the last one, their old contents come from a shadow copy (the region as it was at
   the last tick start), which is then brought up to date. Undo record [t % R] = the old contents of the pages
   written during tick t. Going back from the start of tick t to the start of tick s applies the records t-1 .. s,
   newest first, then loads blob [s % R]. Hashes per page (updated for written pages only) + the blob's hash give
   a state hash per tick for the cost of the changed pages. The renderer is not rolled back (gfx / tmem); the
   restore syncs the render threads first because they read guest RAM lazily. */
#define PAGE 4096u
typedef struct { u8* base; size_t size, npages; u8* shadow; u64* ph; } Region;
static Region g_rg[4];
static int g_nrg;
static void** g_ww;
static size_t g_ww_cap;
typedef struct { u8* p; size_t len, cap; } Undo;       /* records: u32 region, u32 page, u64 old page hash, page */
#define UREC (16u + PAGE)
static Undo g_undo[MAXN + 1];
static SnapBuf g_blob[MAXN + 1];
static u64 g_fh[MAXN + 1];                             /* fast state hash at the start of tick t, in [t % R] */
static u64 g_ld[MAXN + 1];                             /* own view only: the logic digest (views.c) */
bool snc_views_own(void);
u64 snc_logic_digest(void);
static u64 st_pages, st_saves;
/* the pages' part of the state hash: XOR of a position-keyed mix of every page hash, kept up to date page by page
   (a tick costs its changed pages, not a pass over all ~21,000) */
static u64 g_ptotal;
static inline u64 pmix(int ri, size_t i, u64 h) {
    u64 x = h ^ ((u64)ri << 56) ^ ((u64)i * 0x9E3779B97F4A7C15ull);
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; x ^= x >> 31;
    return x;
}
static double st_save_ms, st_restore_ms;
extern __declspec(dllimport) unsigned __stdcall GetWriteWatch(unsigned long, void*, size_t, void**, uintptr_t*, unsigned long*);
extern __declspec(dllimport) unsigned __stdcall ResetWriteWatch(void*, size_t);
extern __declspec(dllimport) void* __stdcall VirtualAlloc(void*, size_t, unsigned long, unsigned long);
extern __declspec(dllimport) int __stdcall QueryPerformanceCounter(long long*);
extern __declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long*);
static double now_ms(void) {
    static long long f;
    long long c;
    if (!f) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c * 1000.0 / (double)f;
}

/* memory the fast state can watch: zeroed, page aligned (dsp.c ARAM, natom.c key table) */
void* net_alloc_watched(size_t n) {
    void* p = VirtualAlloc(NULL, n, 0x203000 /* commit | reserve | write watch */, 0x04);
    if (!p) { fprintf(stderr, "net: write-watched allocation of %zu bytes failed\n", n); p = calloc(1, n); }
    return p;
}

static void reg_add(void* p, size_t n) {
    if (g_nrg >= 4) return;
    Region* r = &g_rg[g_nrg++];
    r->base = (u8*)p; r->size = n & ~(size_t)(PAGE - 1); r->npages = r->size / PAGE;
    r->shadow = (u8*)malloc(r->size);
    r->ph = (u64*)malloc(r->npages * sizeof(u64));
    if (r->npages > g_ww_cap) { g_ww_cap = r->npages; g_ww = (void**)realloc(g_ww, g_ww_cap * sizeof(void*)); }
    ResetWriteWatch(r->base, r->size);
    memcpy(r->shadow, r->base, r->size);
    for (size_t i = 0; i < r->npages; i++) { r->ph[i] = hash_bytes(r->shadow + i * PAGE, PAGE); g_ptotal ^= pmix(g_nrg - 1, i, r->ph[i]); }
}
static void fast_init(void) {
    if (g_nrg) return;
    void dsp_watch(void (*)(void*, size_t)); void natom_watch(void (*)(void*, size_t));
    reg_add(g_m.cpu->ram, g_m.cpu->ram_size);
    dsp_watch(reg_add);
    natom_watch(reg_add);
    size_t total = 0;
    for (int i = 0; i < g_nrg; i++) total += g_rg[i].size;
    fprintf(stderr, "net: fast state: %d watched regions, %zu MB\n", g_nrg, total >> 20);
}
/* the pages written since the last call: their old contents into u (NULL: none kept), shadow + hashes updated */
static void fast_capture(Undo* u) {
    for (int ri = 0; ri < g_nrg; ri++) {
        Region* r = &g_rg[ri];
        uintptr_t n = r->npages;
        unsigned long gran = PAGE;
        if (GetWriteWatch(1 /* reset */, r->base, r->size, g_ww, &n, &gran) != 0) { fprintf(stderr, "net: GetWriteWatch failed\n"); continue; }
        for (uintptr_t k = 0; k < n; k++) {
            u32 page = (u32)(((u8*)g_ww[k] - r->base) / PAGE);
            u8* sh = r->shadow + (size_t)page * PAGE;
            if (u) {
                if (u->len + UREC > u->cap) {
                    u->cap = u->cap ? u->cap * 2 : (4u << 20);
                    while (u->len + UREC > u->cap) u->cap *= 2;
                    u->p = (u8*)realloc(u->p, u->cap);
                }
                u8* q = u->p + u->len;
                u32 hd[2] = {(u32)ri, page};
                memcpy(q, hd, 8); memcpy(q + 8, &r->ph[page], 8); memcpy(q + 16, sh, PAGE);
                u->len += UREC;
            }
            memcpy(sh, r->base + (size_t)page * PAGE, PAGE);
            u64 nh = hash_bytes(sh, PAGE);
            g_ptotal ^= pmix(ri, page, r->ph[page]) ^ pmix(ri, page, nh);
            r->ph[page] = nh;
            st_pages++;
        }
    }
}
static u64 fast_hash(const SnapBuf* blob) { return hash_bytes(blob->p, blob->len) ^ g_ptotal; }
/* restore point for the start of tick t (prev: the record of tick t-1 is kept) */
static bool fast_save(u64 t, bool prev, int R) {
    double t0 = now_ms();
    Undo* u = prev ? &g_undo[(t - 1) % R] : NULL;
    if (u) u->len = 0;
    fast_capture(u);
    g_snap_hashing = true;
    bool ok = snap_mem_save_fast(&g_blob[t % R]);
    g_snap_hashing = false;
    port_save((int)(t % R));
    g_fh[t % R] = fast_hash(&g_blob[t % R]);
    g_ld[t % R] = snc_views_own() ? snc_logic_digest() : g_fh[t % R];   /* what the PCs compare */
    st_saves++;
    st_save_ms += now_ms() - t0;
    return ok;
}
/* from the start of tick t (just saved) back to the start of tick s */
static bool fast_restore(u64 s, u64 t, int R) {
    double t0 = now_ms();
    void gfxq_sync(void);
    gfxq_sync();                                       /* the render threads read guest RAM lazily */
    for (u64 k = t; k-- > s;) {
        Undo* u = &g_undo[k % R];
        for (size_t at = 0; at < u->len; at += UREC) {
            u32 hd[2];
            memcpy(hd, u->p + at, 8);
            Region* r = &g_rg[hd[0]];
            size_t off = (size_t)hd[1] * PAGE;
            memcpy(r->base + off, u->p + at + 16, PAGE);
            memcpy(r->shadow + off, u->p + at + 16, PAGE);
            u64 oh;
            memcpy(&oh, u->p + at + 8, 8);
            g_ptotal ^= pmix((int)hd[0], hd[1], r->ph[hd[1]]) ^ pmix((int)hd[0], hd[1], oh);
            r->ph[hd[1]] = oh;
        }
    }
    for (int ri = 0; ri < g_nrg; ri++) ResetWriteWatch(g_rg[ri].base, g_rg[ri].size);   /* our own writes */
    bool ok = snap_mem_load_fast(&g_blob[s % R]);
    port_load((int)(s % R));
    st_restore_ms += now_ms() - t0;
    return ok;
}

static void init(void) {
    if (g_on >= 0) return;
    const char* e = getenv("SNC_TICKS");
    g_on = e && *e && strcmp(e, "0");
    const char* ns = getenv("SNC_NETPLAY");
    if (ns && *ns) g_on = 1;
    if (!g_on) return;
    if ((e = getenv("SNC_TICKDT")) && !strcmp(e, "0")) g_fixed_dt = false;
    if ((e = getenv("SNC_TICKHASH")) && *e) g_hashlog = fopen(e, "w");
    if ((e = getenv("SNC_INREC")) && *e) g_rec = fopen(e, "wb");
    if ((e = getenv("SNC_INPLAY")) && *e && !(g_play = fopen(e, "rb"))) fprintf(stderr, "net: cannot read %s\n", e);
    if ((e = getenv("SNC_TICKSTOP")) && *e) g_stop_at = strtoull(e, NULL, 10);
    if ((e = getenv("SNC_FASTHASH")) && *e) g_fasthash = fopen(e, "w");
    if ((e = getenv("SNC_SYNCTEST")) && *e) {
        g_sync_n = atoi(e);
        const char* c = strchr(e, ':');
        g_sync_k = c ? atoi(c + 1) : g_sync_n;
        if (g_sync_n < 1) g_sync_n = 0;
        if (g_sync_n > MAXN) g_sync_n = MAXN;
        if (g_sync_k < 1) g_sync_k = 1;
    }
    /* SNC_SYNCFULL=1: the sync test with whole savestates (step 1's way); SNC_SYNCCHECK=1: the fast state, and
       whole-state hashes compared as well (the oracle: slow) */
    g_full_mode = (e = getenv("SNC_SYNCFULL")) && *e && strcmp(e, "0");
    g_check = (e = getenv("SNC_SYNCCHECK")) && *e && strcmp(e, "0");
    /* SNC_SYNCDRAW=1: re-run ticks are drawn and shown like the others (step 2's way); default: NO-DRAW (7.6) */
    g_rerun_draw = (e = getenv("SNC_SYNCDRAW")) && *e && strcmp(e, "0");
    if (ns && *ns) {
        g_sess = sess_open(ns);
        if (!g_sess) { fprintf(stderr, "net: no session\n"); exit(3); }
    }
    fprintf(stderr, "net: tick mode (frame time %s%s%s)\n", g_fixed_dt ? "1/60 s" : "measured",
            g_play ? ", inputs from file" : "", g_sync_n ? ", sync test" : "");
}

bool net_ticks_on(void) { init(); return g_on > 0; }
long long net_rtc(void) { return net_ticks_on() ? NET_RTC : -1; }

/* hook at the main loop's top: end the dispatch here once per pass (the re-entry at the same address goes on) */
bool net_loop_top(CPUState* c) {
    if (!net_ticks_on()) return false;
    if (g_skip) { g_skip = false; return false; }
    g_skip = true;
    c->pc = LOOP_TOP;
    m_request_stop("tick");
    return true;
}

/* patch 0x800B4F50 (post): the frame time the main loop just stored -> the one to use */
u32 g_game_frame;                              /* main-loop passes (nmodel.c physics: one step per game frame) */
float g_game_dt = 1.0f / 60;                   /* the frame time the game uses */
u32 net_frame_dt(u32 bits) {
#ifdef SNC_NETX_STUDY
    { u32 snc_netx_dt(u32); bits = snc_netx_dt(bits); }
#endif
    if (net_ticks_on() && g_fixed_dt) bits = 0x3C888889u;      /* (float)(1 / 60.0) */
    g_game_frame++;
    { float f; memcpy(&f, &bits, 4); g_game_dt = f > 0 && f < 0.25f ? f : 1.0f / 60; }
    return bits;
}

/* input.c: every pad read in tick mode */
void net_pad(int port, PadState* p) { *p = g_cur[port & 3]; }
/* input.c: the script's time in tick mode */
/* (host / client sessions: a tick is a main-loop pass - thousands a second while loading - so scripts go by field) */
u64 net_script_time(u64 field) { return net_ticks_on() && g_script_base && !g_mgr ? g_script_base + g_tick : field; }
u64 net_tick_now(void) { return g_tick; }

/* ---- hashing: 4 lanes of multiply-xor over 8-byte words (fast; not cryptographic) ---- */
static u64 hash_bytes(const u8* p, size_t n) {
    u64 a = 0x9E3779B97F4A7C15ull, b = 0xC2B2AE3D27D4EB4Full, c = 0x165667B19E3779F9ull, d = 0x27D4EB2F165667C5ull;
    const u64 M = 0xFF51AFD7ED558CCDull;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        u64 w[4];
        memcpy(w, p + i, 32);
        a = (a ^ w[0]) * M; a ^= a >> 31;
        b = (b ^ w[1]) * M; b ^= b >> 31;
        c = (c ^ w[2]) * M; c ^= c >> 31;
        d = (d ^ w[3]) * M; d ^= d >> 31;
    }
    for (; i < n; i++) a = (a ^ p[i]) * M;
    u64 h = a ^ (b * 3) ^ (c * 5) ^ (d * 7) ^ n;
    h ^= h >> 33; h *= M; h ^= h >> 33;
    return h;
}
/* parts that are the renderer's, not the game's: gfx (the GL side's register copy) and tmem (filled by the decode
   thread's texture / TLUT loads, which follow the natom replays and the mesh cache). The guest cannot read either,
   and 7.5 does not roll the renderer back, so they are hashed and logged but left out of the state hash. */
#define RENDER_PARTS ((1u << 12) | (1u << 14))
static void hash_state(const SnapBuf* b, u64* out) {
    size_t at = 0;
    u64 all = 0;
    for (int i = 0; i < SNAP_PARTS; i++) {
        size_t end = i < b->nmark ? b->mark[i] : at;
        out[1 + i] = hash_bytes(b->p + at, end - at);
        if (!(RENDER_PARTS >> i & 1)) all = (all ^ out[1 + i]) * 0x100000001B3ull + (u64)i;
        at = end;
    }
    out[0] = all;
}
static bool save_hashed(SnapBuf* b, u64* h) {
    g_snap_hashing = true;
    bool ok = snap_mem_save(b);
    g_snap_hashing = false;
    if (ok) hash_state(b, h);
    return ok;
}

/* the parts that differ between two states; in RAM also the first differing addresses */
static void report_diff(const SnapBuf* a, const SnapBuf* b) {
    for (int i = 0; i < SNAP_PARTS && i < a->nmark && i < b->nmark; i++) {
        size_t ea = a->mark[i], eb = b->mark[i], sa = i ? a->mark[i - 1] : 0, sb = i ? b->mark[i - 1] : 0;
        if (ea - sa != eb - sb) { fprintf(stderr, "  %-9s size differs (%zu vs %zu)\n", g_snap_part_names[i], ea - sa, eb - sb); continue; }
        if (!memcmp(a->p + sa, b->p + sb, ea - sa)) continue;
        size_t nd = 0, first = 0;
        for (size_t k = 0; k < ea - sa; k++) if (a->p[sa + k] != b->p[sb + k]) { if (!nd) first = k; nd++; }
        fprintf(stderr, "  %-9s %zu bytes differ, first at offset %zu", g_snap_part_names[i], nd, first);
        if (i == 13) {                                             /* RAM: guest addresses */
            int shown = 0;
            fprintf(stderr, ":");
            for (size_t k = 0; k < ea - sa && shown < 12; k += 4)
                if (memcmp(a->p + sa + k, b->p + sb + k, 4)) { fprintf(stderr, " %08X", (u32)(0x80000000u + k)); shown++; k = (k | 31); }
        }
        fprintf(stderr, "\n");
    }
}
static void write_buf(const char* path, const SnapBuf* b) {
    FILE* f = fopen(path, "wb");
    if (f) { fwrite(b->p, 1, b->len, f); fclose(f); }
}

static void apply_input(const PadState in[4]) {
    memcpy(g_cur, in, sizeof g_cur);
    si_poll();                                 /* the game sees the tick's input at once */
}

static void log_hash(const u64* h, const SnapBuf* b) {
    if (!g_hashlog) return;
    static bool sizes;
    if (!sizes && b->nmark == SNAP_PARTS) {            /* once: how big each part is (7.5's machine blob) */
        sizes = true;
        fprintf(stderr, "net: state parts (bytes):");
        for (int i = 0; i < SNAP_PARTS; i++)
            fprintf(stderr, " %s %zu", g_snap_part_names[i], b->mark[i] - (i ? b->mark[i - 1] : 0));
        fprintf(stderr, "; total %zu\n", b->len);
    }
    fprintf(g_hashlog, "%llu %llu %llu %016llX", (unsigned long long)g_tick, (unsigned long long)vi_fields(),
            (unsigned long long)g_m.cycles, (unsigned long long)h[0]);
    for (int i = 0; i < SNAP_PARTS; i++) fprintf(g_hashlog, " %016llX", (unsigned long long)h[1 + i]);
    fputc('\n', g_hashlog);
}

static void report(void) {
    if (g_on > 0)
        fprintf(stderr, "net: %llu ticks%s; sync test: %llu rollbacks, %llu ticks re-run\n", (unsigned long long)g_tick,
                g_play ? " (inputs from file)" : "", (unsigned long long)g_rollbacks, (unsigned long long)g_rerun_ticks);
    if (st_saves)
        fprintf(stderr, "net: fast state: %llu saves, %.3f ms each (%.0f pages a tick), %llu restores, %.3f ms each\n",
                (unsigned long long)st_saves, st_save_ms / (double)st_saves, (double)st_pages / (double)st_saves,
                (unsigned long long)g_rollbacks, g_rollbacks ? st_restore_ms / (double)g_rollbacks : 0.0);
    if (g_hashlog) fclose(g_hashlog);
    if (g_rec) fclose(g_rec);
}


/* ==== SESSIONS (7.6; step 4): inputs over the network, prediction, rollback ====
   SNC_NETPLAY=<me>:<addr 0>,<addr 1>,...  (addresses host:port in player order; me = this PC's player index; it
   binds its own entry). Every player's pad is port <player> of the machine. Each tick start (net_tick):
     1. restore point (fast state); receive packets: confirmed remote inputs, the peers' ticks / acks / hashes;
     2. a confirmed input that differs from the guess a simulated tick used -> ROLLBACK: back to that tick, re-run
        to here with the best inputs known (no-draw, no sound), the re-run ticks get new restore points;
     3. STALL while some player's confirmed inputs are W or more ticks behind (they would need a deeper rollback);
     4. sample this PC's pad for tick + D (input delay), send it (with every input the peer has not acked);
     5. the tick's inputs: confirmed, else PREDICTED (the player's last confirmed input repeated); pace to 60 ticks
        a second (a PC that is ahead of the others waits a little longer per tick until level).
   States whose inputs are all confirmed are FINAL: their fast-state hashes are exchanged; a difference = DESYNC
   (the session stops with a message). Switches: SNC_NETDELAY (D, 2), SNC_NETWINDOW (W, 8), SNC_NETSIM (netsock.c
   shim), SNC_NETBOT=1 (this PC's pad: random but busy test input), SNC_NETHASH=path (final hash per tick),
   SNC_INREC (the final inputs), SNC_TICKSTOP (all PCs stop at the same tick), SNC_NETKEY / SNC_NETTOKEN. */
bool ns_open(const char* self, int npeer, const char* const* peers, u32 seed);
void ns_send(int peer, const void* p, int n);
int ns_recv(void* buf, int cap, int* peer);
void ns_pump(void);
u64 ns_now_us(void);
void ns_report(void);
extern __declspec(dllimport) void __stdcall Sleep(unsigned long);
extern __declspec(dllimport) int __stdcall MessageBoxA(void*, const char*, const char*, unsigned);
#define MB_OK 0x0u
#define MB_ICONINFORMATION 0x40u
bool input_in_play(void);                      /* input.c */

#define NPMAX 4
#define IRING 1024
#define TICK_US 16666.667
static int g_np, g_me, g_D = 2, g_W = 8, g_bot;
/* MENUS (7.8): a larger input delay (SNC_NETMENUDELAY, default 6 ticks = 100 ms) and no guessing - a tick waits
   for every player's input - so a selection never flickers back; races use g_D and rollback. Whether this PC is
   in play: input.c input_in_play (racers exist). The delay is this PC's own choice
   (its inputs carry their ticks); only the first g_Dm ticks (neutral for everyone) must be the same everywhere. */
static int g_Dm = 6;
/* IN PLAY the delay follows the round trip (unless SNC_NETDELAY fixes it): about half of it, 2..5 ticks, so most
   inputs arrive before their tick and little is rolled back (a rollback re-runs ticks: on a slower PC that ran
   over the frame time - slowdowns, audio running dry). Changes by one tick at most once a second. */
static bool g_auto_d = true;
static int g_Dp = 2;
static u64 g_sched;                                       /* my inputs are scheduled up to this tick */
static const char* g_end_why;                             /* why the session ended (the online message) */
static PadState g_ti[NPMAX][IRING], g_tu[NPMAX][IRING];   /* best known / used in the last simulation, per tick */
static u64 g_tit[NPMAX][IRING], g_tut[NPMAX][IRING];      /* the tick each slot holds (+1; 0 = empty) */
static u8 g_tic[NPMAX][IRING];                            /* confirmed */
static u64 g_conf[NPMAX];                                 /* inputs of ticks < g_conf[p] all confirmed */
static u64 g_ptick[NPMAX], g_pack[NPMAX], g_heard_us[NPMAX];
static u32 g_pts[NPMAX], g_pheard[NPMAX];
static double g_rtt[NPMAX];
static u64 g_rb_from = ~0ull, g_final, g_t0_us, g_key, g_token;
static double g_adj_us;
static u64 g_hr_tick[512], g_hr[512];                     /* final hashes by tick */
static u64 g_ph_tick[NPMAX], g_ph[NPMAX];                 /* the peers' latest final hash */
static FILE* g_nethash;
static bool g_desync, g_lost;
/* LEAVING (7.8): a player who leaves says from which tick its input is neutral (its inputs before that it has
   sent); every other PC then gives it neutral input from there on - the same everywhere, so the race goes on
   without it (its kart coasts). The host leaving ends the game for everyone (it relays the others). */
static u64 g_left_at[4];
static bool g_leaving, g_host_left;
static u64 st_srb, st_srun, st_sdepth, st_stalls, st_late;
static double st_stall_ms, st_wait_ms, st_worst_ms;
static u64 st_slow;
static u32 g_bot_rng;
static PadState g_bot_pad;
static int g_bot_left;
static bool g_started;
static bool g_free_on = true;                             /* races with state sync (7.11) */                                    /* tick 0's start check done */
static bool g_need_release;                               /* this PC's buttons ignored until all are let go */

static PadState pad_neutral(bool conn) { PadState z; memset(&z, 0, sizeof z); z.sx = z.sy = z.cx = z.cy = 0x80; z.connected = conn; return z; }
static bool pad_eq(const PadState* a, const PadState* b) {
    return a->buttons == b->buttons && a->sx == b->sx && a->sy == b->sy && a->cx == b->cx && a->cy == b->cy &&
           a->tl == b->tl && a->tr == b->tr && a->connected == b->connected;
}
static void pad_put(u8* q, const PadState* p) {
    q[0] = (u8)(p->buttons >> 8); q[1] = (u8)p->buttons; q[2] = p->sx; q[3] = p->sy; q[4] = p->cx; q[5] = p->cy;
    q[6] = p->tl; q[7] = p->tr; q[8] = p->connected;
}
static void pad_get(const u8* q, PadState* p) {
    p->buttons = (u16)(q[0] << 8 | q[1]); p->sx = q[2]; p->sy = q[3]; p->cx = q[4]; p->cy = q[5];
    p->tl = q[6]; p->tr = q[7]; p->connected = q[8] != 0;
}
static bool is_conf(int p, u64 u) { return g_tit[p][u % IRING] == u + 1 && g_tic[p][u % IRING]; }
static void set_conf(int p, u64 u, const PadState* v) {
    g_ti[p][u % IRING] = *v; g_tit[p][u % IRING] = u + 1; g_tic[p][u % IRING] = 1;
    while (is_conf(p, g_conf[p])) g_conf[p]++;
}
/* the input of player p for tick u: confirmed, else the last confirmed one before it (prediction) */
static PadState best_input(int p, u64 u) {
    if (is_conf(p, u)) return g_ti[p][u % IRING];
    for (u64 k = u; k-- > 0 && u - k < IRING / 2;) if (is_conf(p, k)) return g_ti[p][k % IRING];
    return pad_neutral(true);
}
/* the tick's inputs (and what was used, to check against confirmations later) */
static void tick_inputs(u64 u, PadState out[4]) {
    for (int p = 0; p < 4; p++) {
        if (p < g_np) {
            out[p] = best_input(p, u);
            g_tu[p][u % IRING] = out[p]; g_tut[p][u % IRING] = u + 1;
        } else out[p] = pad_neutral(false);
    }
}

/* SNC_NETBOT: a busy random player (accelerate most of the time, steer, use items now and then; never START) */
static PadState bot_pad(void) {
    if (g_bot == 3 && !input_in_play()) { PadState s; input_sample(0, &s); s.connected = true; return s; }   /* 3: menus by the script */
    if ((g_bot == 2 || g_bot == 3) && input_in_play()) {     /* SNC_NETBOT=2: in play the stick wanders a little every tick, like a hand */
        static int sx = 0;
        g_bot_rng = g_bot_rng * 1664525u + 1013904223u;
        sx += (int)((g_bot_rng >> 16) % 7) - 3;
        if (sx > 90) sx = 90;
        if (sx < -90) sx = -90;
        PadState p = g_bot_left-- > 0 ? g_bot_pad : (g_bot_left = 0, pad_neutral(true));
        if (g_bot_left <= 0) {                 /* the buttons as the busy bot (below) */
            int keep = g_bot; g_bot = 1; p = bot_pad(); g_bot = keep;
        }
        p.sx = (u8)(0x80 + sx);
        return p;
    }
    if (g_bot_left-- <= 0) {
        g_bot_rng = g_bot_rng * 1664525u + 1013904223u;
        u32 r = g_bot_rng >> 8;
        g_bot_pad = pad_neutral(true);
        if (r % 10 < 8) g_bot_pad.buttons |= 0x0100;                     /* A */
        if (r % 13 == 0) g_bot_pad.buttons |= 0x0200;                    /* B */
        if (r % 17 == 0) g_bot_pad.buttons |= 0x0400;                    /* X */
        if (r % 19 == 0) g_bot_pad.buttons |= 0x0040;                    /* L */
        if (r % 23 == 0) g_bot_pad.buttons |= 0x0020;                    /* R */
        if (r % 29 == 0) g_bot_pad.buttons |= 0x0010;                    /* Z */
        g_bot_pad.sx = (u8)(0x80 + (int)((r >> 4) % 201) - 100);
        g_bot_left = 5 + (int)((r >> 12) % 50);
    }
    return g_bot_pad;
}

/* ---- packets ---- */
enum { PK_MAGIC = 0x4E434E53u, PK_HELLO = 1 };
typedef struct {
    u32 magic, token;
    u8 from, np, flags, count;
    u32 tick, ack, ts, echo, heard;
    u32 leave_at;                              /* the sender leaves: its input from this tick on is neutral (0: not) */
    u64 htick, hash;
    u32 first;
} PkHead;
static u64 keyed(const u8* p, size_t n) { return hash_bytes(p, n) ^ (g_key * 0x9E3779B97F4A7C15ull); }
static void send_to(int q, u64 t, u32 flags, u64 htick, u64 hash) {
    u8 b[1400];
    PkHead h;
    memset(&h, 0, sizeof h);
    h.magic = PK_MAGIC; h.token = (u32)g_token; h.from = (u8)g_me; h.np = (u8)g_np; h.flags = (u8)flags;
    h.tick = (u32)t; h.ack = (u32)g_conf[q]; h.ts = (u32)(ns_now_us() / 1000u); h.echo = g_pts[q];
    for (int i = 0; i < g_np; i++) if (i != g_me && g_heard_us[i]) h.heard |= 1u << i;
    h.htick = htick; h.hash = hash;
    h.leave_at = g_leaving ? (u32)(g_sched + 1) : 0u;
    /* my inputs the peer does not have yet: from its ack to the newest scheduled one, at most 64 */
    u64 first = g_pack[q], last = g_conf[g_me];
    if (last > first + 64) last = first + 64;
    h.first = (u32)first;
    h.count = (u8)(last - first);
    memcpy(b, &h, sizeof h);
    size_t n = sizeof h;
    for (u64 u = first; u < last; u++, n += 9) pad_put(b + n, &g_ti[g_me][u % IRING]);
    u64 c = keyed(b, n);
    memcpy(b + n, &c, 8);
    ns_send(q, b, (int)(n + 8));
}
static void send_all(u64 t, u32 flags) {
    u64 ht = g_final ? g_final - 1 : 0, hv = g_final ? g_hr[(g_final - 1) % 512] : 0;
    for (int q = 0; q < g_np; q++) if (q != g_me) send_to(q, t, flags, g_final ? ht : ~0ull, hv);
}
/* send_all from a WAITING loop: at most 30 times a second. The loops spin every millisecond; sending each time
   was ~1000 packets a second each way while a player waited - harmless on a LAN, but over a mobile connection the
   user's joining PC went silent for 215 s right after the start (2026-11-22: the host sent 122,069 packets and
   got 8,120 in one race) */
static void send_paced(u64 t) {
    static u64 last;
    u64 now = ns_now_us();
    if (now - last < 33000ull) return;
    last = now;
    send_all(t, 0);
}
static void check_hash(int q) {
    u64 ht = g_ph_tick[q];
    if (ht == ~0ull || ht >= g_final || g_final - ht > 500) return;
    if (g_hr_tick[ht % 512] != ht) return;
    if (g_hr[ht % 512] != g_ph[q] && !g_desync) {
        g_desync = true;
        fprintf(stderr, "net: DESYNC with player %d at tick %llu: state hash %016llX here, %016llX there\n", q + 1,
                (unsigned long long)ht, (unsigned long long)g_hr[ht % 512], (unsigned long long)g_ph[q]);
    }
}
/* all waiting packets; returns how many were taken */
static int receive(u64 t, u64* start_hash_seen) {
    u8 b[1500];
    int q, n, got = 0;
    while ((n = ns_recv(b, sizeof b, &q)) > 0) {
        if (q < 0 || q >= g_np || q == g_me || n < (int)sizeof(PkHead) + 8) continue;
        PkHead h;
        memcpy(&h, b, sizeof h);
        if (h.magic != PK_MAGIC || h.token != (u32)g_token || h.from != q || (int)sizeof h + 9 * h.count + 8 != n) continue;
        u64 c;
        memcpy(&c, b + n - 8, 8);
        if (c != keyed(b, (size_t)n - 8)) continue;
        got++;
        g_heard_us[q] = ns_now_us();
        g_pheard[q] = h.heard;
        if (h.tick > g_ptick[q]) g_ptick[q] = h.tick;
        if (h.ack > g_pack[q]) g_pack[q] = h.ack;
        g_pts[q] = h.ts;
        if (h.echo) {
            double r = (double)((u32)(ns_now_us() / 1000u) - h.echo);
            if (r >= 0 && r < 5000) g_rtt[q] = g_rtt[q] ? 0.9 * g_rtt[q] + 0.1 * r : r;
        }
        if ((h.flags & PK_HELLO) && start_hash_seen) start_hash_seen[q] = h.hash;
        if (h.leave_at && !g_left_at[q]) {         /* the player left (pause menu: Leave Online Game) */
            if (q == 0 && g_me != 0) g_host_left = true;   /* (everything goes through the host: the game ends) */
            else { g_left_at[q] = h.leave_at; fprintf(stderr, "net: player %d left (neutral from tick %u)\n", q + 1, h.leave_at); }
        }
        if (h.htick != ~0ull && !(h.flags & PK_HELLO)) { g_ph_tick[q] = h.htick; g_ph[q] = h.hash; check_hash(q); }
        for (u32 i = 0; i < h.count; i++) {
            u64 u = (u64)h.first + i;
            if (is_conf(q, u)) continue;
            PadState v;
            pad_get(b + sizeof h + 9 * i, &v);
            set_conf(q, u, &v);
            /* a tick already simulated with a guess: right guess, or roll back to it */
            /* a tick whose inputs were already chosen with a guess (simulated, or the tick about to run): right
               guess, or roll back to it */
            if (g_tut[q][u % IRING] == u + 1 && !pad_eq(&g_tu[q][u % IRING], &v) && u < g_rb_from) g_rb_from = u;
        }
    }
    return got;
}

/* a session packet of this session (token, length, keyed checksum): netsock.c's host relays only those */
static bool pk_check(const void* p, int n) {
    const u8* b = (const u8*)p;
    if (n >= 16) { u32 m, tk; memcpy(&m, b, 4); memcpy(&tk, b + 4, 4);
        if (m == 0x46434E53u || m == 0x45434E53u) { u64 c; memcpy(&c, b + n - 8, 8); return tk == (u32)g_token && c == keyed(b, (size_t)n - 8); } }
    if (n < (int)sizeof(PkHead) + 8) return false;
    PkHead h;
    memcpy(&h, b, sizeof h);
    if (h.magic != PK_MAGIC || h.token != (u32)g_token || (int)sizeof h + 9 * h.count + 8 != n) return false;
    u64 c;
    memcpy(&c, b + n - 8, 8);
    return c == keyed(b, (size_t)n - 8);
}
static bool sess_open(const char* e) {
    g_me = atoi(e);
    const char* list = strchr(e, ':');
    if (!list) return false;
    list++;
    static char buf[1024];
    snprintf(buf, sizeof buf, "%s", list);
    const char* addr[NPMAX] = {0};
    char* c = buf;
    while (c && *c && g_np < NPMAX) { addr[g_np++] = c; c = strchr(c, ','); if (c) *c++ = 0; }
    if (g_np < 2 || g_me < 0 || g_me >= g_np) { fprintf(stderr, "net: SNC_NETPLAY=<me>:<addr>,<addr>,... (2-4 players)\n"); return false; }
    const char* v;
    if ((v = getenv("SNC_NETDELAY")) && *v) { g_D = atoi(v); g_auto_d = false; }
    g_Dp = g_D;
    if ((v = getenv("SNC_NETMENUDELAY")) && *v) g_Dm = atoi(v);
    if (g_Dm < 1) g_Dm = 1;
    if (g_Dm > 30) g_Dm = 30;
    if ((v = getenv("SNC_NETWINDOW")) && *v) g_W = atoi(v);
    if (g_W < 1) g_W = 1;
    if (g_W > MAXN - 1) g_W = MAXN - 1;
    if (g_D < 0) g_D = 0;
    g_bot = (v = getenv("SNC_NETBOT")) && *v && strcmp(v, "0") ? atoi(v) : 0;   /* 2: a hand on an analog stick */
    g_bot_rng = 0x12345u + 7919u * (u32)g_me;
    if ((v = getenv("SNC_NETFREE")) && *v) g_free_on = strcmp(v, "0") != 0;
    g_mgr = (v = getenv("SNC_NETMGR")) && *v == '1';
    if (g_mgr) g_fixed_dt = false;              /* host / client: every PC's game keeps its own time, as offline */
    g_key = (v = getenv("SNC_NETKEY")) && *v ? hash_bytes((const u8*)v, strlen(v)) : 0x5EC0DEull;
    g_token = (v = getenv("SNC_NETTOKEN")) && *v ? strtoull(v, NULL, 0) : 1;
    if ((v = getenv("SNC_NETHASH")) && *v) g_nethash = fopen(v, "w");
    { void ns_set_check(bool (*)(const void*, int)); ns_set_check(pk_check); }   /* star: what the host relays */
    void online_logf(const char* fmt, ...);
    if (!ns_open(addr[g_me], g_np, addr, (u32)g_me + 1)) { online_logf("session: could not open the game's network port %s", addr[g_me]); return false; }
    online_logf("session: player %d of %d, this PC on %s, the host at %s", g_me + 1, g_np, addr[g_me], g_me ? addr[0] : "(this PC)");
    for (int p = 0; p < NPMAX; p++) { g_ph_tick[p] = ~0ull; }
    fprintf(stderr, "net: session: player %d of %d, input delay %d, window %d%s\n", g_me + 1, g_np, g_D, g_W,
            g_bot ? ", bot input" : "");
    return true;
}

static void sess_report(void) {
    if (!g_sess) return;
    if (g_desync && !g_end_why) g_end_why = "The game went out of sync between the players.";
    {   /* started from the online lobby (online.c): say why it ended */
        const char* o = getenv("SNC_ONLINE"), *hi = getenv("SNC_HOSTINPUT");
        if (g_end_why) fprintf(stderr, "net: session ended: %s\n", g_end_why);
        if (o && *o == '1' && g_end_why && !(hi && !strcmp(hi, "0"))) MessageBoxA(   /* (not in tests: nobody to click) */NULL, g_end_why, "Online game ended", MB_OK | MB_ICONINFORMATION);
    }
    double rtt = 0;
    int k = 0;
    for (int q = 0; q < g_np; q++) if (q != g_me && !g_left_at[q] && g_rtt[q]) { rtt += g_rtt[q]; k++; }
    {   /* pacing: how the session kept time (wall clock against 60 ticks a second) */
        double wall = g_t0_us ? (double)(ns_now_us() - g_t0_us) / 1e6 : 0, want = (double)g_tick / 60.0;
        double busy = wall * 1000.0 - st_wait_ms - st_stall_ms;
        char line[400];
        snprintf(line, sizeof line, "pacing: %.1f s for %llu ticks (%.1f s at 60/s, %+.1f%%), slowed on purpose %.1f s, "
                 "%llu frames over 25 ms (worst %.1f ms); busy %.1f ms per tick (%llu re-run ticks); input delay in play %d",
                 wall, (unsigned long long)g_tick, want, want > 0 ? (wall / want - 1) * 100 : 0, g_adj_us / 1e6,
                 (unsigned long long)st_slow, st_worst_ms, g_tick ? busy / (double)(g_tick + st_srun) : 0,
                 (unsigned long long)st_srun, g_Dp);
        fprintf(stderr, "net: %s\n", line);
        FILE* lf = getenv("SNC_ONLINE") ? fopen("online_log.txt", "a") : NULL;   /* (lobby games: for bug reports) */
        if (lf) {
            double rtt = 0; int k = 0;
            for (int q = 0; q < g_np; q++) if (q != g_me && g_rtt[q]) { rtt += g_rtt[q]; k++; }
            fprintf(lf, "player %d of %d: %llu rollbacks (%llu ticks re-run, deepest %llu), %llu stalls (%.0f ms), round trip %.1f ms%s\n%s\n",
                    g_me + 1, g_np, (unsigned long long)st_srb, (unsigned long long)st_srun, (unsigned long long)st_sdepth,
                    (unsigned long long)st_stalls, st_stall_ms, k ? rtt / k : 0.0, g_desync ? "; DESYNC" : "", line);
            fclose(lf);
        }
    }
    fprintf(stderr, "net: session player %d: %llu ticks, final %llu; %llu rollbacks (%llu ticks re-run, deepest %llu), "
                    "%llu stalls (%.0f ms), %llu late ticks; round trip %.1f ms%s\n",
            g_me + 1, (unsigned long long)g_tick, (unsigned long long)g_final, (unsigned long long)st_srb,
            (unsigned long long)st_srun, (unsigned long long)st_sdepth, (unsigned long long)st_stalls, st_stall_ms,
            (unsigned long long)st_late, k ? rtt / k : 0.0, g_desync ? "; DESYNC" : g_lost ? "; PEER LOST" : "; in sync");
    ns_report();
    if (g_nethash) fclose(g_nethash);
}

/* states whose inputs are all confirmed: hashes kept, logged, the final inputs recorded */
static void finalize(u64 t, int R) {
    u64 f = t;
    for (int p = 0; p < g_np; p++) if (g_conf[p] < f) f = g_conf[p];
    if (g_rb_from < f) f = g_rb_from;
    while (g_final <= f && g_final + (u64)R > t) {
        u64 u = g_final;
        g_hr_tick[u % 512] = u; g_hr[u % 512] = g_ld[u % R];   /* own view only: the logic digest */
        if (g_nethash) fprintf(g_nethash, "%llu %016llX\n", (unsigned long long)u, (unsigned long long)g_hr[u % 512]);
        if (g_rec && u > 0) {
            u8 r[36];
            for (int p = 0; p < 4; p++) { PadState v = p < g_np ? g_ti[p][(u - 1) % IRING] : pad_neutral(false); pad_put(r + 9 * p, &v); }
            fwrite(r, 1, 36, g_rec);
        }
        g_final++;
    }
    for (int q = 0; q < g_np; q++) if (q != g_me) check_hash(q);
}

/* tick 0: every PC has the same start state? (and everyone is there) */
static bool sess_start(int R) {
    u64 h0 = g_ld[0];                          /* own view only: the logic digest (the PCs differ in drawing state) */
    u64 seen[NPMAX];
    for (int q = 0; q < NPMAX; q++) seen[q] = 0;
    for (u64 u = 0; u < (u64)g_Dm; u++)
        for (int p = 0; p < g_np; p++) { PadState z = pad_neutral(true); set_conf(p, u, &z); }
    g_sched = (u64)g_Dm - 1;
    u64 t0 = ns_now_us(), last = 0;
    for (;;) {
        receive(0, seen);
        bool all = true;
        for (int q = 0; q < g_np; q++) {
            if (q == g_me) continue;
            if (!g_heard_us[q] || !(g_pheard[q] >> g_me & 1)) all = false;
            if (seen[q] && seen[q] != h0) {
                fprintf(stderr, "net: player %d has another start state (%016llX, here %016llX): not the same game, "
                                "packs or settings\n", q + 1, (unsigned long long)seen[q], (unsigned long long)h0);
                g_end_why = "A player's game did not start in the same state (another version, game or settings).";
                return false;
            }
        }
        u64 now = ns_now_us();
        if (now - last > 10000) {
            last = now;
            for (int q = 0; q < g_np; q++) if (q != g_me) send_to(q, 0, PK_HELLO, 0, h0);
        }
        {   static u64 shown; void online_notice(const char*);
            if (!g_mgr && now - shown > 250000) { shown = now; online_notice("Starting: waiting for the other players to load ..."); } }   /* (host / client mode: the game's lobby says "Starting ...") */
        if (all) break;
        if (now - t0 > 60000000ull) { fprintf(stderr, "net: nobody answered in 60 s\n"); g_end_why = "The other players did not connect within 60 seconds."; return false; }
        Sleep(1);
    }
    for (int i = 0; i < 20; i++) { for (int q = 0; q < g_np; q++) if (q != g_me) send_to(q, 0, PK_HELLO, 0, h0); Sleep(1); }
    g_t0_us = ns_now_us();
    { void online_notice(const char*); online_notice(NULL); }
    fprintf(stderr, "net: session started (start state %016llX)\n", (unsigned long long)h0);
    (void)R;
    return true;
}


/* ---- RACES: STATE SYNC (PC_PORT_PLAN.md 7.11; user: "I want to try the other approach of state sync") ----
   Menus run in lockstep without guessing, so "racers exist" (input_in_play) turns true at the same tick T on
   every PC. From T each PC runs its own race freely at 60 ticks a second: no restore points, no waiting. This
   PC's input goes to its own port at once; every other player's port gets that player's latest input; every tick
   each PC sends its own kart's state (the host: the computer karts' too) and pulls the other karts towards what it
   received, moved on by the velocity for its age. The session ends when the racers are gone (the race left). */
#define FREE_MAGIC 0x46434E53u                 /* "SNCF" */
#define NST 21                                 /* rows right / up / at (9), origin (3), centre of mass (3), velocity (3), spin (3) */
#define MAXAI 8
typedef struct {
    u32 magic, token;
    u8 from, flags, nai, pad;
    u32 tick, ts, echo;
    u8 in[9], pad2[3];
    float st[NST];
} FreeHead;
enum { FR_LEAVE = 1, FR_HAVE = 2 };
static bool g_free;
static u64 g_free_T, g_free_t0_us;
static double g_free_adj_us;
static int g_skip_before = -1;
static struct { bool have, left; u32 tick; u64 rx_us; PadState in; float st[NST]; } g_rs[NPMAX];
static struct { bool have; u32 tick; int n; float st[MAXAI][NST]; u64 rx_us; } g_ai;
static FILE* g_freelog;
static u64 st_fsnap, st_fblend, st_fpk;

static float rf(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); u32 v = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; float f; memcpy(&f, &v, 4); return f; }
static void wf(u32 a, float f) { u32 v; memcpy(&v, &f, 4); u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 r32g(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static bool okg(u32 a) { return a >= 0x80000000u && a < 0x80000000u + SNC_GAME_RAM - 0x1000u; }
/* the karts: kart i's struct, and the view (player number + 1, or -1 for a computer kart) of its racer */
static int karts(u32* k, int* view) {
    u32 base = r32g(0x802B8980u);
    if (!okg(base)) return 0;
    u32 k0 = r32g(base + 0xE8);
    if (!okg(k0) || r32g(k0 + 4) != 0x80344510u) return 0;
    int n = 0;
    for (; n < 8; n++) {
        u32 a = k0 + 0x980u * (u32)n;
        if (r32g(a + 4) != 0x80344510u) break;
        u32 car = r32g(a + 0x2EC), e = okg(car) ? r32g(car + 0x2E0) : 0;
        k[n] = a;
        view[n] = okg(e) ? (int)r32g(e + 2512) : -1;
        if (g_mgr && okg(e)) {   /* host / client: one view per PC - the player number is the racer's m_uID (+0xA90, the
                                    same on every PC: racer k of the level's list = player k) */
            u32 id = r32g(e + 0xA90);
            view[n] = r32g(e + 0xAA8) == 1 && id < (u32)g_np ? (int)id + 1 : -1;
        }
    }
    return n;
}
/* (tests) SNC_GRIDLOG=1: every kart - its racer, the racer's player id / human flag, where it is */
void net_log_karts(const char* why) {
    {   static int on = -1; if (on < 0) { const char* e = getenv("SNC_NETMGR_LOG"); on = getenv("SNC_GRIDLOG") || (e && *e == '1'); }   /* (debug logs too) */
        if (!on) return; }
    u32 k[8]; int v[8], n = karts(k, v);
    for (int i = 0; i < n; i++) {
        u32 car = r32g(k[i] + 0x2EC), e = okg(car) ? r32g(car + 0x2E0) : 0;
        fprintf(stderr, "gridlog: %s: kart %d %08X racer %08X id %d human %d view %d at %.2f %.2f %.2f%c", why, i, k[i], e,
                okg(e) ? (int)r32g(e + 0xA90) : -9, okg(e) ? (int)r32g(e + 0xAA8) : -9, v[i], rf(k[i] + 0x90), rf(k[i] + 0x94), rf(k[i] + 0x98), 10);

    }
}
static u32 racer_of(int view) {                /* player `view`'s racer entity (tests) */
    u32 k[8]; int v[8], n = karts(k, v);
    for (int i = 0; i < n; i++) if (v[i] == view) { u32 car = r32g(k[i] + 0x2EC); return okg(car) ? r32g(car + 0x2E0) : 0; }
    return 0;
}
static u32 test_addr(char** q) {              /* hex, or P<n> = player n's racer entity */
    if (**q == 'P' || **q == 'p') { long v = strtol(*q + 1, q, 10); return 0xFFFFFF00u | (u32)v; }
    if (**q == 'C' || **q == 'c') { long v = strtol(*q + 1, q, 10); return 0xFFFFFE00u | (u32)v; }   /* C<n> = its car */
    if (**q == 'B' || **q == 'b') { long v = strtol(*q + 1, q, 10); return 0xFFFFFD00u | (u32)v; }   /* B<n> = its bone matrices */
    return (u32)strtoul(*q, q, 16);
}
static u32 test_resolve(u32 a) {
    if ((a & 0xFFFFFF00u) == 0xFFFFFF00u) return racer_of((int)(a & 0xFF));
    if ((a & 0xFFFFFF00u) == 0xFFFFFE00u) { u32 e = racer_of((int)(a & 0xFF)); return okg(e) ? r32g(e + 0xABC) : 0; }
    if ((a & 0xFFFFFF00u) == 0xFFFFFD00u) { u32 e = racer_of((int)(a & 0xFF)), m = okg(e) ? r32g(e + 0x27C) : 0; return okg(m) ? r32g(m + 0x44) : 0; }
    return a;
}
static void kart_get(u32 k, float* s) {
    for (int r = 0; r < 3; r++) for (int i = 0; i < 3; i++) s[3 * r + i] = rf(k + 0x60 + 16u * (u32)r + 4u * (u32)i);
    for (int i = 0; i < 3; i++) { s[9 + i] = rf(k + 0x90 + 4u * (u32)i); s[12 + i] = rf(k + 0x1F0 + 4u * (u32)i);
                                  s[15 + i] = rf(k + 0x210 + 4u * (u32)i); s[18 + i] = rf(k + 0x220 + 4u * (u32)i); }
}
static void norm3(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-6f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
static void cross3(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
/* pull kart k towards state s, which is `age` seconds old */
static void kart_pull(u32 k, const float* s, float age) {
    if (age < 0) age = 0;
    if (age > 0.25f) age = 0.25f;
    float cur[NST];
    kart_get(k, cur);
    float to[3], tc[3], d2 = 0;
    for (int i = 0; i < 3; i++) { to[i] = s[9 + i] + s[15 + i] * age; tc[i] = s[12 + i] + s[15 + i] * age; d2 += (to[i] - cur[9 + i]) * (to[i] - cur[9 + i]); }
    float out[NST];
    if (d2 > 64.0f) {                                     /* far off (a respawn, a jump through a gap): put it there */
        memcpy(out, s, sizeof out);
        for (int i = 0; i < 3; i++) { out[9 + i] = to[i]; out[12 + i] = tc[i]; }
        st_fsnap++;
    } else {
        const float a = 0.25f, ar = 0.3f, av = 0.5f;
        for (int i = 0; i < 3; i++) {
            out[9 + i] = cur[9 + i] + (to[i] - cur[9 + i]) * a;
            out[12 + i] = cur[12 + i] + (tc[i] - cur[12 + i]) * a;
            out[15 + i] = cur[15 + i] + (s[15 + i] - cur[15 + i]) * av;
            out[18 + i] = s[18 + i];
        }
        float rgt[3], up[3], at[3];
        for (int i = 0; i < 3; i++) { rgt[i] = cur[i] + (s[i] - cur[i]) * ar; up[i] = cur[3 + i] + (s[3 + i] - cur[3 + i]) * ar; at[i] = cur[6 + i] + (s[6 + i] - cur[6 + i]) * ar; }
        (void)rgt;
        norm3(at); norm3(up);
        cross3(up, at, rgt); norm3(rgt);                  /* right = up x at, up = at x right (the game's handedness) */
        cross3(at, rgt, up);
        memcpy(out, rgt, 12); memcpy(out + 3, up, 12); memcpy(out + 6, at, 12);
        st_fblend++;
    }
    for (int r = 0; r < 3; r++) for (int i = 0; i < 3; i++) wf(k + 0x60 + 16u * (u32)r + 4u * (u32)i, out[3 * r + i]);
    for (int i = 0; i < 3; i++) { wf(k + 0x90 + 4u * (u32)i, out[9 + i]); wf(k + 0x1F0 + 4u * (u32)i, out[12 + i]);
                                  wf(k + 0x210 + 4u * (u32)i, out[15 + i]); wf(k + 0x220 + 4u * (u32)i, out[18 + i]); }
}


/* ---- THE GAME'S OWN REPLICATION in races (PC_PORT_PLAN.md 7.11; the PSP's ad hoc mode, psp_re/PSP_NETCODE_NOTES.md):
   Source/EntityManagerNetwork.c is compiled into the GameCube game, unused: a send callback [r13-30860] (0 = not
   networked) and "is server" [r13-30876] (1). Started here for the race: the host as the server, the others as
   clients, with the callback = ENT_SEND, an address the run loop catches (machine.c): the game's sub-messages
   (spawn / shared-data update / destroy / entity event) go reliably and in order - the host's to every player, a
   player's to the host (as the PSP's types 2 / 3) - and each one received is handed to the game's receive
   function fn_80165438(data, len) at the main loop's top. SNC_ENTNET=0: off. */
#define ENT_SEND 0x8000010Cu
#define ENT_CB 0x803EE014u                     /* [r13 - 30860] */
#define ENT_SERVER 0x803EE004u                 /* [r13 - 30876] */
#define ENT_RECV_FN 0x80165438u
#define ENT_BUF 0x83FE0000u                    /* guest scratch for a received message (registry RAM, 64 KB) */
#define ENT_MAGIC 0x45434E53u                  /* "SNCE" */
#define ENT_RING 32768                         /* (a level's spawns come in one burst in host / client mode; a full ring stops the stream for good) */
typedef struct { u32 seq; u16 len; u8* p; } EntMsg;
static int g_ent_on = -1;
static bool g_ent_nodeliver;
static bool g_ent, g_ent_fresh = true;          /* fresh: a new session - the stream starts from message 0 (free_begin) */
static u32 g_ent_most;                         /* (the log) the most messages waiting for an answer */
static EntMsg g_eout[ENT_RING];                /* sent, not yet acked by everyone: seq -> message */
static u32 g_eout_next, g_eout_acked[NPMAX];   /* my next seq; per peer: everything below acked */
static u64 g_esent[NPMAX][ENT_RING];            /* per peer: when each message last went out (0: not yet) */
static u32 g_ein_next[NPMAX];                  /* per sender: the next seq to deliver */
#define EIN 1024                               /* the receive window (a burst past 64 waited a round trip per 64) */
static EntMsg g_ein[NPMAX][EIN];               /* per sender: received out of order */
static u64 st_ent_out, st_ent_in, st_ent_bytes_out, st_ent_bytes_in, st_ent_drop;
static void w32g(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
/* machine.c: the game called the send callback (r3 = data, r4 = length) */
/* A PLAYER'S OWN CONTROLLER (host / client, user 2026-11-25: "randomly the client's racer turns and uses items"): a
   player sends its racer's controller state to the host (entity message 03 <id> .. event 8), the host runs it there -
   and its replication sent that controller's state back (03 <id> .. 00, a shared-data update, ~3 a second) a round
   trip late, over what the player was doing. Its ids (the entities it sends event 8 for) are remembered here and the
   host's updates for them are not applied on this PC. */
static u16 g_own_ids[8]; static int g_nown;
static int karts(u32* k, int* view);
static bool in_race(void) { u32 k[8]; int v[8]; int n = karts(k, v); if (!n) g_nown = 0; return n > 0; }   /* (out of a race: forgotten) */
static bool own_id(u16 id) { if (!in_race()) return false; for (int i = 0; i < g_nown; i++) if (g_own_ids[i] == id) return true; return false; }
void snc_entnet_send(CPUState* c) {
    u32 a = (u32)c->gpr[3], n = (u32)c->gpr[4];
    if (!g_ent || !n || n > 8192 || !okg(a)) return;
    if (g_mgr && g_me != 0 && n >= 6) {
        const u8* p = g_m.cpu->ram + (a - 0x80000000u);
        u16 id = (u16)(p[1] << 8 | p[2]);
        if (p[0] == 0x03 && p[5] == 0x08 && in_race() && !own_id(id) && g_nown < 8) {   /* (in a race only: menu objects send event 8 too) */
            g_own_ids[g_nown++] = id;
            fprintf(stderr, "net: this PC's controller: entity id %04X (the host's updates of it are not applied)%c", id, 10);
        }
    }
    if (g_mgr && g_me != 0) {   /* host / client: a client's own copy of the level is never sent to the host */
        bool netmgr_client_drop(const u8* p, u32 n);
        if (netmgr_client_drop(g_m.cpu->ram + (a - 0x80000000u), n)) return;
    }
    EntMsg* m = &g_eout[g_eout_next % ENT_RING];
    for (int q = 0; q < NPMAX; q++) g_esent[q][g_eout_next % ENT_RING] = 0;
    free(m->p);
    m->p = (u8*)malloc(n);
    memcpy(m->p, g_m.cpu->ram + (a - 0x80000000u), n);
    m->len = (u16)n; m->seq = g_eout_next++;
    st_ent_out++; st_ent_bytes_out += n;
    if (getenv("SNC_ENTNET_LOG")) {             /* (tests) each message sent */
        fprintf(stderr, "entnet: out seq %u len %u:", m->seq, m->len);
        for (u32 i = 0; i < n && i < 16; i++) fprintf(stderr, " %02X", m->p[i]);
        fputc(10, stderr);
    }
}
static void ent_begin(void) {
    if (g_ent_on < 0) { const char* e = getenv("SNC_ENTNET"); g_ent_on = !(e && *e == '0'); }
    if (!g_ent_on) return;
    /* THE SAME SESSION AGAIN (user 2026-12-26: "the race will get stuck on the loading screen forever"): the game's mode
       left 5 / 6 and came back. The stream goes on where it was: started over from message 0 on one side only, the other
       side took the new messages for old ones and nothing more ever arrived. */
    if (g_ent_fresh) {
    g_ent_fresh = false; g_ent_most = 0;
    for (int i = 0; i < ENT_RING; i++) { free(g_eout[i].p); g_eout[i].p = NULL; }
    for (int q = 0; q < NPMAX; q++) for (int i = 0; i < EIN; i++) { free(g_ein[q][i].p); g_ein[q][i].p = NULL; }
    g_eout_next = 0;
    memset(g_eout_acked, 0, sizeof g_eout_acked); memset(g_esent, 0, sizeof g_esent);
    memset(g_ein_next, 0, sizeof g_ein_next);
    } else fprintf(stderr, "net: the replication goes on (from message %u)%c", g_eout_next, 10);
    g_ent = true;
    const char* md = getenv("SNC_ENTNET_MODE");              /* tests: noflag (clients stay servers), nodeliver */
    g_ent_nodeliver = md && !strcmp(md, "nodeliver");
    w32g(ENT_SERVER, g_me == 0 || (md && !strcmp(md, "noflag")) ? 1u : 0u);
    w32g(ENT_CB, ENT_SEND);
    fprintf(stderr, "net: the game's entity replication on (%s)\n", g_me == 0 ? "server" : "client");
}
static u64 st_ent_wire;                         /* bytes of replication packets sent (resends and acks included) */
static void ent_end(void) {
    if (!g_ent) return;
    g_ent = false;
    w32g(ENT_CB, 0); w32g(ENT_SERVER, 1);
    fprintf(stderr, "net: entity replication: at most %u messages waiting\n", g_ent_most);
    fprintf(stderr, "net: entity replication: %llu messages out (%llu bytes; %llu bytes sent in all), %llu in (%llu bytes), %llu dropped\n",
            (unsigned long long)st_ent_out, (unsigned long long)st_ent_bytes_out, (unsigned long long)st_ent_wire, (unsigned long long)st_ent_in,
            (unsigned long long)st_ent_bytes_in, (unsigned long long)st_ent_drop);
}
/* who gets my messages: the host's -> every player; a player's -> the host */
static bool ent_to(int q) { return q != g_me && !g_rs[q].left && (g_me == 0 || q == 0); }
/* every send (8 ms): to each peer the messages not sent yet, and those sent more than about a round trip ago and still
   not acked, in up to 8 packets of ~1300 bytes; + my ack of its stream. (Before: every unacked message in every
   packet, the first ~1300 bytes only: at 150 ms each message went out ~19 times - a home connection's upload filled
   up and the delays grew past the ping - and a burst beyond 1300 bytes waited a round trip per packet.) */
static void ent_send_all(void) {
    if (!g_ent) return;
    u64 now = ns_now_us();
    for (int q = 0; q < g_np; q++) {
        if (q == g_me || g_rs[q].left) continue;
        double rtt = g_rtt[q] > 1 ? g_rtt[q] : 100.0;                     /* (ms) */
        u64 again = (u64)(rtt * 1300.0);                                   /* (us: 1.3 round trips) */
        if (again < 40000) again = 40000;
        u32 s = g_eout_acked[q];
        if (ent_to(q) && g_eout_next - s > g_ent_most) {
            g_ent_most = g_eout_next - s;
            static u32 said; if (g_ent_most < said) said = 0;
            if (g_ent_most >= said + 2000) { said = g_ent_most; fprintf(stderr, "net: %u messages waiting for player %d's answer%c", g_ent_most, q + 1, 10); }
        }
        for (int pk = 0; pk < 8; pk++) {
            u8 b[1400];
            u32 hd[5] = {ENT_MAGIC, (u32)g_token, (u32)g_me, g_ein_next[q], 0};     /* magic, token, from, my ack, count */
            size_t n = sizeof hd;
            if (ent_to(q)) {
                for (; s < g_eout_next && s + ENT_RING > g_eout_next; s++) {
                    EntMsg* m = &g_eout[s % ENT_RING];
                    u64* ts = &g_esent[q][s % ENT_RING];
                    if (*ts && now - *ts < again) continue;                  /* (out recently: its ack is on the way) */
                    if (n + 6 + m->len > 1300) break;
                    memcpy(b + n, &m->seq, 4); memcpy(b + n + 4, &m->len, 2); memcpy(b + n + 6, m->p, m->len);
                    n += 6 + m->len;
                    hd[4]++;
                    *ts = now;
                }
            }
            if (pk > 0 && !hd[4]) break;                                     /* (the first packet carries the ack) */
            memcpy(b, hd, sizeof hd);
            u64 c = keyed(b, n);
            memcpy(b + n, &c, 8);
            ns_send(q, b, (int)(n + 8));
            st_ent_wire += n + 8;
            if (!(s < g_eout_next && s + ENT_RING > g_eout_next)) break;
        }
    }
}
/* a received SNCE packet (free_receive hands it over) */
static void ent_packet(int q, const u8* b, int n) {
    if (!g_ent || n < 28) return;
    u32 hd[5];
    memcpy(hd, b, sizeof hd);
    if (hd[2] != (u32)q) return;
    if (hd[3] > g_eout_acked[q] && hd[3] <= g_eout_next) g_eout_acked[q] = hd[3];
    if (getenv("SNC_ENTNET_PKLOG") && hd[4]) { u32 s0; memcpy(&s0, b + sizeof hd, 4);
        fprintf(stderr, "entnet: packet from %d: ack %u, %u messages from seq %u (next to deliver %u)%c", q + 1, hd[3], hd[4], s0, g_ein_next[q], 10); }
    size_t at = sizeof hd;
    for (u32 i = 0; i < hd[4] && at + 6 <= (size_t)n - 8; i++) {
        u32 seq; u16 len;
        memcpy(&seq, b + at, 4); memcpy(&len, b + at + 4, 2);
        if (at + 6 + len > (size_t)n - 8) break;
        if (seq >= g_ein_next[q] && seq < g_ein_next[q] + EIN) {
            EntMsg* m = &g_ein[q][seq % EIN];
            if (!m->p || m->seq != seq) { free(m->p); m->p = (u8*)malloc(len ? len : 1); memcpy(m->p, b + at + 6, len); m->len = len; m->seq = seq; }
        } else if (seq >= g_ein_next[q] + EIN) st_ent_drop++;
        at += 6 + len;
    }
}
/* at the main loop's top (the end of free_tick): the messages next in order go to the game's receive function -
   IN the game's own flow, not as a nested call (a nested call hung: an entity event may wait for another thread or
   an interrupt): the registers are kept, the call is set up with its return address = ENT_RET (machine.c catches
   it: snc_entnet_recv_ret), which delivers the next one the same way or puts the registers back and lets the tick
   run from the loop's top. */
#define ENT_RET 0x80000110u
static struct { u32 gpr[32], cr, lr, ctr, xer, pc; f64 fpr[32], ps1[32]; } g_ent_regs;
static bool g_ent_in_call;
static u32 g_test_ctx;                         /* a test call pushed a context: its depth word */
static bool g_ent_local_call;                   /* the call being run is this PC's own (a test call), not the host's */
static void ent_queue(const u8* b, int n) {
    EntMsg* m = &g_eout[g_eout_next % ENT_RING];
    for (int q = 0; q < NPMAX; q++) g_esent[q][g_eout_next % ENT_RING] = 0;
    free(m->p);
    m->p = (u8*)malloc((size_t)n); memcpy(m->p, b, (size_t)n);
    m->len = (u16)n; m->seq = g_eout_next++;
    st_ent_out++; st_ent_bytes_out += (u64)n;
}
/* EVERY PLAYER RELAYS A TRIGGER'S OUTPUT INTO A WORLD ANIMATION (PC_PORT_PLAN 7.11): the level's animated objects
   (the swamp's boot and its levers, arrows, trapdoors...) are moved by triggers and timers firing an output linked
   to one of the object's inputs (fn_8015D4BC calls the target class's input table directly). Each PC runs its
   triggers for the karts it sees, and the engine replicates none of it, so a lever opened the boot only on the
   screen of the player who hit it. Hook 0x8015D4BC (machine.c): a link from a non-animation entity to a world
   animation goes to the others too (0xEC: target, input, source, origin player; the host passes a player's on to
   the rest), who run that input on the same entity (the level's entities are at the same addresses on every PC:
   the session starts from the host's state). Firings that follow from it (an animation's own outputs) happen on
   every PC by themselves and are not relayed; the same input on the same entity fired here or run from a relay
   less than half a second ago is not run again (two PCs seeing the same kart hit the same trigger). */
#define CLASS_WORLDANIM 0x802B8DC0u
static struct { u32 e, in; u64 t; } g_fired[16];
static unsigned g_fired_n;
static bool fired_recently(u32 e, u32 in) {
    for (int i = 0; i < 16; i++) if (g_fired[i].e == e && g_fired[i].in == in && g_tick - g_fired[i].t < 30) return true;
    return false;
}
static void fired_note(u32 e, u32 in) { g_fired[g_fired_n % 16].e = e; g_fired[g_fired_n % 16].in = in; g_fired[g_fired_n % 16].t = g_tick; g_fired_n++; }
static bool ent_log(void) { static int lg = -1; if (lg < 0) lg = getenv("SNC_ENTNET_LOG") != NULL; return lg; }
void snc_entnet_output(CPUState* c) {
    u32 e = (u32)c->gpr[3], out = (u32)c->gpr[4];
    if (!g_ent || g_ent_in_call || !okg(e) || r32g(e) == CLASS_WORLDANIM || out > 4096) return;
    u32 lt = r32g(e + 56);
    if (!okg(lt)) return;
    for (u32 p = r32g(lt + out * 8u), n = 0; okg(p) && n < 64; p = r32g(p), n++) {
        u32 t = r32g(p - 8), in = r32g(p - 4) >> 16;
        if (!okg(t) || r32g(t) != CLASS_WORLDANIM) continue;
        fired_note(t, in);
        u8 b[14];
        b[0] = 0xEC;
        u32 v[3] = {t, in, e};
        memcpy(b + 1, v, 12);
        b[13] = (u8)g_me;
        ent_queue(b, 14);
        static int ad = -1; if (ad < 0) { const char* ev = getenv("SNC_NETMGR_LOG"); ad = getenv("SNC_ANIMLOG") != NULL || (ev && *ev == '1'); }   /* (debug logs too) */
        if (ent_log() || ad) fprintf(stderr, "entnet: tick %llu: entity %08X (class %08X) output %u -> input %u of animation %08X (id %08X): relayed\n",
                               (unsigned long long)(g_tick - g_free_T), e, r32g(e), out, in, t, r32g(t + 4));
    }
}
/* A CLIENT'S OWN GAME CHANGED A RACER'S EFFECT FLAGS (PC_PORT_PLAN 7.11): fn_8004F31C (add: freeze 0x100, thaw
   0x8000, boosts...) / fn_8004F990 (remove). The flags, their timers (a frozen racer's thaw time at +0x160) and the
   thaw run on the server only; a client running one itself (its own collision, physics) changes only its local copy
   and sends the racer's event (52 = frozen) to the host, which then freezes the car but never sets the flag, so
   nothing ever thaws it: the kart stayed frozen for good on every screen. The client's call goes to the host too
   (0xEA: function, racer, flags), which runs it for real (flags, timer, thaw event 53 back to everyone); the
   client still runs its own. Hooks 0x8004F31C / 0x8004F990 (machine.c). Calls made while the host's messages are
   delivered (their consequences) are not sent back. */
#define CLASS_RACER 0x802B05D0u
void snc_entnet_effect(CPUState* c, u32 fn) {
    u32 e = (u32)c->gpr[3], fl = (u32)c->gpr[4];
    if (!g_ent || g_me == 0 || (g_ent_in_call && !g_ent_local_call) || !okg(e) || r32g(e) != CLASS_RACER || !fl) return;
    u8 b[13];
    b[0] = 0xEA;
    u32 v[3] = {fn, e, fl};
    memcpy(b + 1, v, 12);
    ent_queue(b, 13);
    if (ent_log()) fprintf(stderr, "entnet: tick %llu: %s racer %08X flags %X: to the host\n",
                           (unsigned long long)(g_tick - g_free_T), fn == 0x8004F31Cu ? "add" : "remove", e, fl);
}
/* netmgr.c: this PC's player in a host / client session (-1: none); a manager message (host -> every client,
   client -> host) in the replication stream, which starts with the first one */
int net_mgr_me(void) { return g_sess && g_mgr ? g_me : -1; }
/* LEAVING BETWEEN RACES (user, 2026-11-25; netmgr.c): this PC leaves the session at its next tick (a player's Leave;
   the host's Back out of its lobby, which ends it for everyone); is player q still in; how many are */
static bool g_mgr_leave;
static u32 g_mgr_gone;                                    /* the players seen leaving (netmgr.c told) */
void net_mgr_leave(void) { if (g_sess && g_mgr) g_mgr_leave = true; }
bool net_mgr_present(int q) { return g_sess && g_mgr && q >= 0 && q < g_np && (q == g_me || !g_rs[q].left); }
double net_mgr_rtt(int q) { return g_sess && q >= 0 && q < NPMAX ? g_rtt[q] : 0; }   /* (ms; netmgr.c) */
void net_mgr_waiting(int q, u32* out, u32* in) { *out = g_eout_next - g_eout_acked[q]; *in = g_ein_next[q]; }   /* (netmgr.c: the start's watch) */
int net_mgr_players(void) { int n = 0; for (int q = 0; q < g_np; q++) n += net_mgr_present(q); return n; }
void net_mgr_send(const u8* b, int n) {
    if (!g_sess || !g_mgr || n <= 0 || n > 200) return;
    if (!g_ent) ent_begin();
    u8 m[201];
    m[0] = 0xE0;
    memcpy(m + 1, b, (size_t)n);
    ent_queue(m, n + 1);
}
static EntMsg* ent_next(int* from) {
    for (int q = 0; q < g_np; q++) {
        EntMsg* m = &g_ein[q][g_ein_next[q] % EIN];
        if (m->p && m->seq == g_ein_next[q]) { *from = q; return m; }
    }
    return NULL;
}
#define ENT_INPUT_FN 0x8015DE28u               /* deliver an input (entity, input, a, b): local or to the server */
bool netmgr_receive(int q, const u8* b, int n, u32* fn, u32* r3, u32* r4, u32* r5);
static int g_ent_from;                           /* the sender of the message being delivered */
int net_ent_from(void) { return g_ent_in_call ? g_ent_from : -1; }
static bool g_own_saved;                         /* (netmgr.c: this PC's own item fields, kept through a host message) */
static u64 g_vol_qf;                             /* (the volume log: the field the oldest waiting volume call was made) */
static u32 vol_bits(u32 a) { return r32g(a); }
static float vol_f(u32 a) { u32 u = vol_bits(a); float f; memcpy(&f, &u, 4); return f; }
static void ent_call(CPUState* c, int q, EntMsg* m) {
    g_ent_from = q;
    if (g_mgr && g_me != 0 && q != g_me) { void netmgr_own_save(void); netmgr_own_save(); g_own_saved = true; }
    if (m->len >= 3 && m->p[0] == 0xE0) {        /* port message: the game's network manager (netmgr.c) */
        u32 fn = 0, a3 = 0, a4 = 0, a5 = 0;
        bool call = netmgr_receive(q, m->p + 1, m->len - 1, &fn, &a3, &a4, &a5);
        free(m->p); m->p = NULL; g_ein_next[q]++;
        if (call && okg(fn)) { c->gpr[3] = a3; c->gpr[4] = a4; c->gpr[5] = a5; c->lr = ENT_RET; c->pc = fn; }
        else c->pc = ENT_RET;
        return;
    }
    if (m->len >= 13 && (m->p[0] == 0xEB || m->p[0] == 0xEA || m->p[0] == 0xE9)) {   /* port message: a call (0xEB tests, 0xEA a client's effect flags) */
        u32 v[3], a5 = 0; memcpy(v, m->p + 1, 12);
        if (m->len >= 17) memcpy(&a5, m->p + 13, 4);                /* (netmgr.c's calls: a third argument) */
        bool eff = m->p[0] == 0xEA;
        u8 m0 = m->p[0];
        free(m->p); m->p = NULL; g_ein_next[q]++;
        if (eff && (g_me != 0 || (v[0] != 0x8004F31Cu && v[0] != 0x8004F990u) || !okg(v[1]) || r32g(v[1]) != CLASS_RACER)) { c->pc = ENT_RET; return; }
        if (eff && ent_log()) fprintf(stderr, "entnet: tick %llu: player %d: %s racer %08X flags %X\n", (unsigned long long)(g_tick - g_free_T),
                                      q + 1, v[0] == 0x8004F31Cu ? "add" : "remove", v[1], v[2]);
        /* (the first argument a game address - except the volumes' apply, which takes none: user 2026-11-29, "the sliders
           don't apply the changes immediately ... random" - every one was dropped here, and the volumes were heard only
           when the game applied them itself) */
        /* (and ui.c's menu sounds: 0x8006EFCC takes a sound's number, 0x80179714 a stand-in button in registry RAM) */
        if (!okg(v[0]) || (!okg(v[1]) && v[0] != 0x8006D4ACu && v[0] != 0x8006EFCCu && v[0] != 0x80179714u)) { c->pc = ENT_RET; return; }
        if (v[0] != 0x800AFBF0u && m0 != 0xE9) {   /* in the game's "server update" context (stack 0x803B2C40, depth at r13-25296):
                                        changes are replicated (not netmgr.c's state machine switch: a client's own menus) */
            u32 d = (u32)c->gpr[13] - 25296u, n = r32g(d) + 1;
            w32g(0x803B2C40u + 4u * n, 1); w32g(d, n); g_test_ctx = d;
        }
        g_ent_local_call = !eff;
        if (v[0] == 0x8006D4ACu) {                  /* (the online Sound page's volumes: when they are applied) */
            static u64 n;
            u64 f = vi_fields(), w = g_vol_qf ? f - g_vol_qf : 0;
            if (w > 3 || n++ % 10 == 0)
                fprintf(stderr, "vollog: field %llu: volumes applied (made %llu fields ago) music %.2f sfx %.2f, tick %llu%c", (unsigned long long)f,
                        (unsigned long long)w, vol_f(0x803ED9B8u), vol_f(0x803ED9B4u), (unsigned long long)g_tick, 10);
            g_vol_qf = 0;
        }
        c->gpr[3] = v[1]; c->gpr[4] = v[2]; c->gpr[5] = a5; c->gpr[6] = 0; c->lr = ENT_RET; c->pc = v[0];
        if (v[0] == 0x800508B8u) { c->gpr[6] = 1; c->gpr[7] = 0; c->gpr[8] = 0; }   /* (the hit handler: netmgr.c's spin patch hit, as the trigger's) */
        return;
    }
    if (m->len >= 14 && m->p[0] == 0xEC) {      /* port message: another player's trigger fired into an animation */
        u32 v[3]; memcpy(v, m->p + 1, 12);
        int origin = m->p[13];
        u32 t = v[0], in = v[1], fn = 0;
        if (g_me == 0 && origin != 0) ent_queue(m->p, 14);       /* the host: on to the other players */
        const char* why = NULL;
        if (origin == g_me) why = "mine";
        else if (!okg(t) || r32g(t) != CLASS_WORLDANIM) why = "not an animation here";
        else if (fired_recently(t, in)) why = "already ran";
        else {
            u32 cls = r32g(t), tb = r32g(cls + 100);
            if (!okg(tb)) tb = r32g(cls + 88);
            fn = okg(tb) && in < 256 ? r32g(tb + in * 8u) : 0;
            if (!okg(fn)) why = "no such input";
        }
        if (ent_log()) fprintf(stderr, "entnet: tick %llu: player %d's output -> input %u of animation %08X: %s\n",
                               (unsigned long long)(g_tick - g_free_T), origin + 1, in, t, why ? why : "run");
        free(m->p); m->p = NULL; g_ein_next[q]++;
        if (why) { c->pc = ENT_RET; return; }
        fired_note(t, in);
        c->gpr[3] = t; c->gpr[4] = okg(v[2]) ? v[2] : t;
        c->lr = ENT_RET; c->pc = fn;
        return;
    }
    if (m->len >= 17 && m->p[0] == 0xEE) {      /* port message (tests): an input for an entity, in the game's flow */
        u32 v[4]; memcpy(v, m->p + 1, 16);
        if (!okg(v[0])) { free(m->p); m->p = NULL; g_ein_next[q]++; c->pc = ENT_RET; return; }
        if (ent_log()) fprintf(stderr, "entnet: test input %u to entity %08X (id %08X)\n", v[1], v[0], r32g(v[0] + 4));
        c->gpr[3] = v[0]; c->gpr[4] = v[1]; c->gpr[5] = 0; c->gpr[6] = v[3];
        c->lr = ENT_RET; c->pc = ENT_INPUT_FN;
        free(m->p); m->p = NULL; g_ein_next[q]++;
        return;
    }
    if (g_mgr && g_me != 0 && m->len >= 6 && m->p[0] == 0x03 && m->p[5] != 0x00 && getenv("SNC_ITEMLOG")) {   /* (tests, debug logs) the host's events to this PC's racer / car */
        u32 netmgr_own_racer(void), r = netmgr_own_racer(), car = r ? r32g(r + 0xABC) : 0, id = (u32)m->p[1] << 24 | (u32)m->p[2] << 16 | (u32)m->p[3] << 8 | m->p[4];
        if (r && (id == r32g(r + 4) || (okg(car) && id == r32g(car + 4))))
            fprintf(stderr, "evlog: field %llu: the host's event %02X (len %u) to own %s%c", (unsigned long long)vi_fields(), m->p[5], m->len, id == r32g(r + 4) ? "racer" : "car", 10);
    }
    if (g_mgr && g_me != 0 && m->len >= 6 && m->p[0] == 0x03 && m->p[5] == 0x28) {
        /* the host's "item in use" (event 40, its item update every frame while its copy's item is used) to this PC's
           own racer: not applied - this PC runs its own item update (netmgr.c own_item_countdown); late ones restarted
           the Pixie Dust sound after this PC's had ended (user 2026-11-28) */
        u32 netmgr_own_racer(void), r = netmgr_own_racer(), id = (u32)m->p[1] << 24 | (u32)m->p[2] << 16 | (u32)m->p[3] << 8 | m->p[4];
        if (r && id == r32g(r + 4)) { free(m->p); m->p = NULL; g_ein_next[q]++; c->pc = ENT_RET; return; }
    }
    if (g_mgr && g_me != 0 && m->len >= 6 && m->p[0] == 0x03 && m->p[5] != 0x00) {   /* an event this PC ran itself (netmgr.c) */
        bool netmgr_echo_skip(u32 id, u8 ev);
        if (netmgr_echo_skip((u32)m->p[1] << 24 | (u32)m->p[2] << 16 | (u32)m->p[3] << 8 | m->p[4], m->p[5])) {
            free(m->p); m->p = NULL; g_ein_next[q]++; c->pc = ENT_RET; return;
        }
    }
    if (g_mgr && g_me != 0 && m->len >= 6 && m->p[0] == 0x03 && m->p[5] == 0x00 && own_id((u16)(m->p[1] << 8 | m->p[2]))) {
        static u64 n; if (++n <= 3 || n % 500 == 0) fprintf(stderr, "net: the host's update of this PC's controller not applied (%llu)%c", (unsigned long long)n, 10);
        free(m->p); m->p = NULL; g_ein_next[q]++; c->pc = ENT_RET; return;
    }
    {   /* SNC_ENTNET_LOG=1: each message before it goes in */
        static int lg = -1;
        if (lg < 0) lg = getenv("SNC_ENTNET_LOG") != NULL;
        static int al = -1; if (al < 0) { const char* e = getenv("SNC_NETMGR_LOG"); al = getenv("SNC_ANIMLOG") != NULL || (e && *e == '1'); }   /* (tests, debug logs) messages for world animations */
        if (al && m->len >= 6 && (m->p[0] == 0x03 || m->p[0] == 0x01 || m->p[0] == 0x02)) {
            u32 id = (u32)m->p[1] << 24 | (u32)m->p[2] << 16 | (u32)m->p[3] << 8 | m->p[4];
            u32 head = 0x802B8DC0u + 112, nn = r32g(head);
            for (int g = 0; nn != head && okg(nn) && g < 512; g++, nn = r32g(nn))
                if (r32g(nn - 44 + 4) == id) { fprintf(stderr, "animlog: tick %llu: message %02X ev %u for world animation %08X (id %08X) len %u%c",
                                                         (unsigned long long)g_tick, m->p[0], m->p[5], nn - 44, id, m->len, 10); break; }
        }
        if (lg) { fprintf(stderr, "entnet: in from %d seq %u len %u:", q + 1, m->seq, m->len);
                  for (int i = 0; i < m->len && i < 24; i++) fprintf(stderr, " %02X", m->p[i]);
                  fputc(10, stderr); fflush(stderr); }
    }
    memcpy(g_m.cpu->ram + (ENT_BUF - 0x80000000u), m->p, m->len);
    if (g_mgr && g_me == 0 && !g_test_ctx) {
        /* host / client mode, the HOST: a player's message is the server's to handle. The receive function hands an
           entity event to the entity's server handler (0x8015DD2C) only in the server context (stack 0x803B2C40,
           depth at r13-25296: 1 or 3), else to the client one (0x8015DBCC); delivered from the main loop's top
           there is none, so a client's controller events (its attacks, item presses) did nothing on the host.
           Context 1 pushed here, popped at ENT_RET (snc_entnet_recv_ret). */
        u32 d = (u32)c->gpr[13] - 25296u, k = r32g(d) + 1;
        w32g(0x803B2C40u + 4u * k, 1); w32g(d, k); g_test_ctx = d;
    }
    c->gpr[3] = ENT_BUF; c->gpr[4] = m->len;
    c->lr = ENT_RET;
    c->pc = ENT_RECV_FN;
    st_ent_in++; st_ent_bytes_in += m->len;
    free(m->p); m->p = NULL;
    g_ein_next[q]++;
}
static void ent_deliver(void) {
    if (getenv("SNC_ENTNET_PKLOG")) { static u64 n; if (n++ % 500 == 0) fprintf(stderr, "entnet: deliver check: ent %d in_call %d next %u have %d tick %llu%c",
        g_ent, g_ent_in_call, g_ein_next[0], g_ein[0][g_ein_next[0] % EIN].p != NULL, (unsigned long long)g_tick, 10); }
    if (!g_ent || g_ent_in_call) return;
    /* only at the main loop's top: the stop for this tick can come after the CPU loop took a pending interrupt (pc =
       its vector, MSR = the handler's: EE, FP and RI clear), and a message run there that used the FPU took the
       FP-unavailable trap with RI clear - the game's OS called it "Non-recoverable Exception 7" and stopped (an online
       host in a cup on Downtown, user's test of M, 2026-11-25). The next tick delivers them. */
    if (g_m.cpu->pc != LOOP_TOP) { static u64 n; if (++n <= 3) fprintf(stderr, "entnet: tick in an interrupt (pc %08X): messages wait%c", g_m.cpu->pc, 10); return; }
    {   static long long tt = -2; static u32 te, ti;
        if (tt == -2) { const char* e = getenv("SNC_TEST_INPUT"); tt = -1;
                        if (e && *e) { char* q; tt = strtoll(e, &q, 10); q++; te = test_addr(&q); ti = (u32)strtoul(q + 1, NULL, 10); } }
        if (tt >= 0 && g_tick - g_free_T == (u64)tt) {
            EntMsg* m = &g_ein[g_me][g_ein_next[g_me] % EIN];
            free(m->p); m->p = (u8*)calloc(1, 17); m->p[0] = 0xEE; u32 v[4] = {test_resolve(te), ti, 0, 0}; memcpy(m->p + 1, v, 16);
            m->len = 17; m->seq = g_ein_next[g_me];
            tt = -1;
        }
    }
    {   static long long ct = -2; static u32 cf, c3, c4;
        if (ct == -2) { const char* e = getenv("SNC_TEST_CALL"); ct = -1;
                        if (e && *e) { char* q; ct = strtoll(e, &q, 10); q++; cf = (u32)strtoul(q, &q, 16); q++; c3 = test_addr(&q); c4 = (u32)strtoul(q + 1, NULL, 16); } }
        if (ct >= 0 && g_tick - g_free_T == (u64)ct) {
            EntMsg* m = &g_ein[g_me][g_ein_next[g_me] % EIN];
            free(m->p); m->p = (u8*)calloc(1, 13); m->p[0] = 0xEB; u32 v[3] = {cf, test_resolve(c3), c4}; memcpy(m->p + 1, v, 12);
            m->len = 13; m->seq = g_ein_next[g_me];
            fprintf(stderr, "entnet: test call %08X(%08X, %08X)\n", v[0], v[1], v[2]);
            ct = -1;
        }
    }
    int q;
    EntMsg* m = ent_next(&q);
    if (!m) return;
    if (g_ent_nodeliver) { do { free(m->p); m->p = NULL; g_ein_next[q]++; } while ((m = ent_next(&q))); return; }
    CPUState* c = g_m.cpu;
    memcpy(g_ent_regs.gpr, c->gpr, sizeof g_ent_regs.gpr); memcpy(g_ent_regs.fpr, c->fpr, sizeof g_ent_regs.fpr);
    memcpy(g_ent_regs.ps1, c->ps1, sizeof g_ent_regs.ps1);
    g_ent_regs.cr = c->cr; g_ent_regs.lr = c->lr; g_ent_regs.ctr = c->ctr; g_ent_regs.xer = c->xer; g_ent_regs.pc = c->pc;
    g_ent_in_call = true;
    ent_call(c, q, m);
}
/* netmgr.c: fn(a3, a4) in the game's flow, in the server's context (a port 0xEB message to this PC's own inbox,
   delivered at the next main-loop top like a test call) */
static bool local_call(u8 type, u32 fn, u32 a3, u32 a4, u32 a5) {
    if (!g_sess || !g_mgr || !g_ent) { if (fn == 0x8006D4ACu) fprintf(stderr, "vollog: field %llu: no call (session %d mgr %d ent %d)%c", (unsigned long long)vi_fields(), g_sess != 0, g_mgr != 0, g_ent != 0, 10); return false; }
    if (fn == 0x8006D4ACu && !g_vol_qf) g_vol_qf = vi_fields();
    /* queued after the ones still waiting (in order: each the next sequence number) - was: only the next one, and a
       call made while one waited failed (the client's own item update every field kept it busy: the online Sound
       page's volumes came at random times, user 2026-11-29; a fire press could be lost the same way) */
    for (u32 d = 0; d < 64; d++) {
        u32 seq = g_ein_next[g_me] + d;
        EntMsg* m = &g_ein[g_me][seq % EIN];
        if (m->p) continue;
        m->p = (u8*)calloc(1, 17); m->p[0] = type; u32 v[4] = {fn, a3, a4, a5}; memcpy(m->p + 1, v, 16);
        m->len = 17; m->seq = seq;
        return true;
    }
    return false;                                                /* (64 waiting: next tick) */
}
/* a call in the game's flow at this PC's next tick: as the server (its changes replicated: 0xEB) / as this PC only (a
   player's own take of an item box: 0xE9, no server context, nothing sent) */
bool net_mgr_local_call(u32 fn, u32 a3, u32 a4, u32 a5) { return local_call(0xEB, fn, a3, a4, a5); }
bool net_mgr_local_call_here(u32 fn, u32 a3, u32 a4, u32 a5) { return local_call(0xE9, fn, a3, a4, a5); }
/* machine.c: the receive function returned to ENT_RET */
void snc_entnet_recv_ret(CPUState* c) {
    if (g_own_saved) { g_own_saved = false; void netmgr_own_restore(void); netmgr_own_restore(); }
    if (getenv("SNC_ENTNET_LOG")) fprintf(stderr, "entnet: returned\n");
    if (g_test_ctx) { w32g(g_test_ctx, r32g(g_test_ctx) - 1); g_test_ctx = 0; }
    g_ent_local_call = false;
    int q;
    EntMsg* m = g_ent ? ent_next(&q) : NULL;
    if (m) { ent_call(c, q, m); return; }
    memcpy(c->gpr, g_ent_regs.gpr, sizeof g_ent_regs.gpr); memcpy(c->fpr, g_ent_regs.fpr, sizeof g_ent_regs.fpr);
    memcpy(c->ps1, g_ent_regs.ps1, sizeof g_ent_regs.ps1);
    c->cr = g_ent_regs.cr; c->lr = g_ent_regs.lr; c->ctr = g_ent_regs.ctr; c->xer = g_ent_regs.xer; c->pc = g_ent_regs.pc;
    g_ent_in_call = false;
}

static void free_send(u64 t, const PadState* mine, bool leaving) {
    u8 b[1400];
    FreeHead h;
    memset(&h, 0, sizeof h);
    h.magic = FREE_MAGIC; h.token = (u32)g_token; h.from = (u8)g_me; h.flags = leaving ? FR_LEAVE : 0;
    h.tick = (u32)(t - g_free_T); h.ts = (u32)(ns_now_us() / 1000u); h.echo = g_pts[0];
    pad_put(h.in, mine);
    u32 k[8]; int view[8], n = karts(k, view);
    for (int i = 0; i < n; i++) if (view[i] == g_me + 1) { kart_get(k[i], h.st); h.flags |= FR_HAVE; }
    size_t len = sizeof h;
    if (g_me == 0)                                        /* the host: the computer karts too */
        for (int i = 0; i < n && h.nai < MAXAI; i++)
            if (view[i] < 1 || view[i] > 8) { float s[NST]; kart_get(k[i], s); memcpy(b + len, s, sizeof s); len += sizeof s; h.nai++; }
    for (int q = 0; q < g_np; q++) {
        if (q == g_me || g_rs[q].left) continue;
        h.echo = g_pts[q];
        memcpy(b, &h, sizeof h);
        u64 c = keyed(b, len);
        memcpy(b + len, &c, 8);
        ns_send(q, b, (int)(len + 8));
    }
}
static void free_receive(void) {
    u8 b[1500];
    int q, n;
    while ((n = ns_recv(b, sizeof b, &q)) > 0) {
        if (q >= 0 && q < g_np && q != g_me && n >= 28) {      /* the game's replication stream (above; 28 = an ack alone) */
            u32 m0, tk; memcpy(&m0, b, 4); memcpy(&tk, b + 4, 4);
            if (m0 == ENT_MAGIC) { u64 c; memcpy(&c, b + n - 8, 8); if (tk == (u32)g_token && c == keyed(b, (size_t)n - 8)) { g_heard_us[q] = ns_now_us(); ent_packet(q, b, n); } continue; }
        }
        if (q < 0 || q >= g_np || q == g_me || n < (int)sizeof(FreeHead) + 8) continue;
        FreeHead h;
        memcpy(&h, b, sizeof h);
        if (h.magic != FREE_MAGIC || h.token != (u32)g_token || h.from != q || (int)(sizeof h + (size_t)h.nai * NST * 4 + 8) != n) continue;
        u64 c;
        memcpy(&c, b + n - 8, 8);
        if (c != keyed(b, (size_t)n - 8)) continue;
        st_fpk++;
        g_heard_us[q] = ns_now_us();
        g_pts[q] = h.ts;
        if (h.echo) { double r = (double)((u32)(ns_now_us() / 1000u) - h.echo); if (r >= 0 && r < 5000) g_rtt[q] = g_rtt[q] ? 0.9 * g_rtt[q] + 0.1 * r : r; }
        if (h.flags & FR_LEAVE) { if (q == 0) g_host_left = true; else g_rs[q].left = true; }
        if (g_rs[q].have && (s32)(h.tick - g_rs[q].tick) <= 0) continue;     /* older than what I have */
        g_rs[q].have = true; g_rs[q].tick = h.tick; g_rs[q].rx_us = ns_now_us();
        pad_get(h.in, &g_rs[q].in);
        g_ptick[q] = h.tick;
        if (h.flags & FR_HAVE) memcpy(g_rs[q].st, h.st, sizeof h.st); else g_rs[q].st[0] = 0;
        if (q == 0 && h.nai) { g_ai.have = true; g_ai.tick = h.tick; g_ai.rx_us = ns_now_us(); g_ai.n = h.nai > MAXAI ? MAXAI : h.nai; memcpy(g_ai.st, b + sizeof h, (size_t)g_ai.n * NST * 4); }
    }
}
static void free_begin(u64 t) {
    g_free = true;
    g_free_T = t;
    g_ent_fresh = true;
    g_free_t0_us = ns_now_us();
    g_free_adj_us = 0;
    memset(g_rs, 0, sizeof g_rs);
    memset(&g_ai, 0, sizeof g_ai);
    for (int q = 0; q < g_np; q++) { g_rs[q].left = g_left_at[q] != 0; g_heard_us[q] = ns_now_us(); }
    int views_set_skip(int mask);
    if (!g_mgr) g_skip_before = views_set_skip(3);        /* the other views: nothing of them (no stamps needed) */
    const char* e = getenv("SNC_FREELOG");
    if (e && *e) g_freelog = fopen(e, "w");
    fprintf(stderr, "net: %s from tick %llu\n", g_mgr ? "host / client session: every PC runs its own game" : "race: state sync", (unsigned long long)t);
    if (!g_mgr) ent_begin();                              /* (host / client: when the game enters mode 5 / 6) */
}
static void free_end(void) {
    if (!g_free) return;
    g_free = false;
    ent_end();
    int views_set_skip(int mask);
    if (g_skip_before >= 0) views_set_skip(g_skip_before);
    if (g_freelog) { fclose(g_freelog); g_freelog = NULL; }
    fprintf(stderr, "net: race state sync: %llu packets in, %llu corrections blended, %llu snapped\n",
            (unsigned long long)st_fpk, (unsigned long long)st_fblend, (unsigned long long)st_fsnap);
}
/* host / client: a received state's age in seconds (the PCs' tick counts are their own main-loop passes) */
static float mgr_age(u64 rx_us, int q) { return (float)((double)(ns_now_us() - rx_us) / 1e6 + g_rtt[q] / 2000.0); }
static bool free_tick(u64 t) {
    if (t >= g_stop_at) return false;              /* (tests: SNC_TICKSTOP) */
    free_receive();
    if (g_host_left) { g_end_why = "The host left the online game."; return false; }
    if (!g_mgr && !input_in_play()) { g_end_why = "The race is over (this test version ends the online game here)."; return false; }
    if (g_mgr) {   /* the game's replication runs while the game is in its host / client mode (5 / 6) */
        if (g_mgr_leave) {                                  /* (neutral input with the leave flag, a few times) */
            g_mgr_leave = false;
            PadState z = pad_neutral(true);
            for (int i = 0; i < 10; i++) { free_send(t, &z, true); Sleep(20); }
            g_end_why = g_me == 0 ? "The host closed the online game." : "You left the online game.";
            return false;
        }
        for (int q = 0; q < g_np; q++)                      /* a player left: the host plays on without it */
            if (q != g_me && g_rs[q].left && !(g_mgr_gone & 1u << q)) {
                g_mgr_gone |= 1u << q;
                fprintf(stderr, "net: player %d left the online game\n", q + 1);
                void netmgr_player_left(int q); netmgr_player_left(q);
            }
        if (g_me == 0 && net_mgr_players() < 2) { g_end_why = "All the other players left."; return false; }
        void netmgr_keep_mode(void); netmgr_keep_mode();        /* (put back when a race end clears it) */
        u32 md = r32g(0x803B2C8Cu);
        if ((md == 5 || md == 6) && !g_ent) ent_begin();
        else if (md != 5 && md != 6 && g_ent) ent_end();
        void netmgr_tick(void); netmgr_tick();
    }
    u64 now = ns_now_us();
    for (int q = 0; q < g_np; q++)                         /* silent for 5 s: gone (its kart coasts) */
        if (q != g_me && !g_rs[q].left && now - g_heard_us[q] > 120000000ull) {
            g_rs[q].left = true;
            fprintf(stderr, "net: player %d lost (nothing for 120 s)\n", q + 1);
            if (q == 0) { g_end_why = "Lost the connection to the host."; return false; }
        }
    /* this PC's input */
    PadState mine;
    if (g_bot) { PadState s; input_sample(0, &s); mine = bot_pad(); mine.buttons |= (u16)(s.buttons & 0x1000); }
    else { input_sample(0, &mine); mine.connected = true; }
    if (g_need_release) { if (mine.buttons) { PadState z = pad_neutral(true); mine = z; } else g_need_release = false; }
    if (!g_mgr) {   /* (host / client: the game's own pause menu - the lobby's pause page is for the old sessions) */
        int online_session_tick(u16* buttons, bool play, bool paused, int me);
        if (online_session_tick(&mine.buttons, true, false, g_me) == 3) {
            for (int i = 0; i < 10; i++) { free_send(t, &mine, true); Sleep(20); }
            g_end_why = "You left the online game.";
            return false;
        }
    }
    /* the other karts, pulled towards what was received - never this PC's own (remembered while its racer reads as
       this player: if it read otherwise for a moment it went with the computer karts' states and steered by itself) */
    u32 k[8]; int view[8], n = karts(k, view);
    static u32 my_kart; static u64 my_miss;
    for (int i = 0; i < n; i++) if (view[i] == g_me + 1) my_kart = k[i];
    for (int i = 0; i < n; i++) if (k[i] == my_kart && view[i] != g_me + 1 && (++my_miss <= 5 || my_miss % 1000 == 0))
        fprintf(stderr, "net: this PC's kart did not read as player %d (view %d): not pulled (%llu)%c", g_me + 1, view[i], (unsigned long long)my_miss, 10);
    for (int i = 0; i < n; i++) {
        int q = view[i] - 1;
        if (k[i] == my_kart) continue;
        if (q >= 0 && q < g_np && q != g_me && g_rs[q].have && g_rs[q].st[0] == g_rs[q].st[0] && (g_rs[q].st[0] != 0 || g_rs[q].st[1] != 0 || g_rs[q].st[2] != 0))
            kart_pull(k[i], g_rs[q].st, g_mgr ? mgr_age(g_rs[q].rx_us, q) : (float)((double)(t - g_free_T) - (double)g_rs[q].tick) / 60.0f);
    }
    if (g_mgr && getenv("SNC_NETMGR_LOG")) {           /* (tests) the sync now and then */
        static u64 last; u64 nw = ns_now_us();
        if (nw - last > 2000000) { last = nw;
            fprintf(stderr, "netmgr: sync: %llu packets in, %llu blended, %llu snapped; karts %d; player 1 %s, computer karts %s (%d)%c",
                    (unsigned long long)st_fpk, (unsigned long long)st_fblend, (unsigned long long)st_fsnap, n,
                    g_rs[0].have ? "have" : "none", g_ai.have ? "have" : "none", g_ai.n, 10); }
    }
    if (g_me != 0 && g_ai.have) {
        int j = 0;
        for (int i = 0; i < n && j < g_ai.n; i++)
            if ((view[i] < 1 || view[i] > 8) && k[i] != my_kart) kart_pull(k[i], g_ai.st[j++], g_mgr ? mgr_age(g_ai.rx_us, 0) : (float)((double)(t - g_free_T) - (double)g_ai.tick) / 60.0f);
    }
    {   /* SNC_NETMGR_AUTOITEM=1 (tests): this PC's racer uses its item a second after picking it up - the racer's input
           7 (FirePressed) through 0x8015DE28 in the game's flow (port message 0xEE, as SNC_TEST_INPUT) */
        static int on = -1; static u32 held; static u64 since;
        if (on < 0) { const char* e = getenv("SNC_NETMGR_AUTOITEM"); on = e && *e == '1'; }
        if (on && g_mgr) {
            u32 me = racer_of(g_me + 1), it = okg(me) ? r32g(me + 0xAF4) : 0;
            u64 nw = ns_now_us();
            if (it != held) { held = it; since = nw; }
            else if (it && nw - since > 1000000) {
                EntMsg* m = &g_ein[g_me][g_ein_next[g_me] % EIN], *m2 = &g_ein[g_me][(g_ein_next[g_me] + 1) % EIN];
                if (!m->p && !m2->p) {     /* FirePressed (7), then FireReleased (9): an item goes on the release */
                    m->p = (u8*)calloc(1, 17); m->p[0] = 0xEE; u32 v[4] = {me, 7, 0, 0}; memcpy(m->p + 1, v, 16);
                    m->len = 17; m->seq = g_ein_next[g_me];
                    m2->p = (u8*)calloc(1, 17); m2->p[0] = 0xEE; v[1] = 9; memcpy(m2->p + 1, v, 16);
                    m2->len = 17; m2->seq = g_ein_next[g_me] + 1;
                    fprintf(stderr, "netmgr: test: player %d uses item %u%c", g_me + 1, it, 10);
                }
                since = nw;
            }
        }
    }
    bool log_now = g_freelog != NULL;
    if (log_now && g_mgr) {   /* host / client: a line every 50 ms, with the wall clock (ms) to compare two PCs' logs */
        static u64 lastlog; u64 nw = ns_now_us();
        if (nw - lastlog < 50000) log_now = false;
        else { lastlog = nw; fprintf(g_freelog, "@%llu ", (unsigned long long)(nw / 1000u)); }
    }
    if (log_now) {                                        /* SNC_FREELOG (tests): the karts' origins here */
        fprintf(g_freelog, "%llu", (unsigned long long)(t - g_free_T));
        for (int i = 0; i < n; i++) fprintf(g_freelog, " %d:%d:%.3f,%.3f,%.3f", i, view[i], rf(k[i] + 0x90), rf(k[i] + 0x94), rf(k[i] + 0x98));
        {   static int on = -1, nw; static u32 wa[8], wo[8], wl[8];      /* addr:off:len[,addr:off:len...] */
            if (on < 0) {
                const char* e = getenv("SNC_WATCHENT");
                on = e && *e;
                for (char* q = (char*)e; on && q && *q && nw < 8; ) {
                    wa[nw] = test_addr(&q); wo[nw] = (u32)strtoul(q + 1, &q, 16); wl[nw] = (u32)strtoul(q + 1, &q, 16);
                    nw++;
                    if (*q == ',') q++; else break;
                }
            }
            if (on) { fprintf(g_freelog, " W"); for (int k = 0; k < nw; k++) { u32 b = test_resolve(wa[k]); for (u32 i = 0; i < wl[k]; i += 4) fprintf(g_freelog, " %08X", okg(b) && okg(b + wo[k] + i) ? r32g(b + wo[k] + i) : 0u); } }
        }
        fputc('\n', g_freelog);
    }
    {   /* host / client: the main loop can pass thousands of times a second (loading): packets at most every 8 ms;
           the kart places (free_send) at the host's online tick rate (netmgr.c net_rate: 20 / 30 / 60 a second) */
        static u64 last_send, last_free;
        u64 ns = ns_now_us();
        if (!g_mgr) { free_send(t, &mine, false); ent_send_all(); }
        else {
            int net_rate(void); int r = net_rate();
            u64 iv = r >= 60 ? 8000u : 1000000u / (u64)r - 2000u;
            if (ns - last_free >= iv) { last_free = ns; free_send(t, &mine, false); }
            if (ns - last_send >= 8000) { last_send = ns; ent_send_all(); }
        }
    }
    /* the tick's inputs */
    PadState in[4];
    for (int p = 0; p < 4; p++) {
        if (g_mgr) { if (p == 0) in[p] = mine; else input_sample(p, &in[p]); }   /* host / client: every pad is this PC's own */
        else if (p == g_me) in[p] = mine;
        else if (p < g_np) in[p] = g_rs[p].have && !g_rs[p].left ? g_rs[p].in : pad_neutral(true);
        else in[p] = pad_neutral(false);
    }
    /* pace: 60 ticks a second from T; ahead of the others (their tick + half the round trip) -> 1 ms later,
       behind -> 1 ms sooner */
    double adv = -1e9, beh = 1e9;
    for (int q = 0; q < g_np; q++) {
        if (q == g_me || g_rs[q].left || !g_rs[q].have) continue;
        double theirs = (double)g_rs[q].tick + g_rtt[q] / 2.0 / (TICK_US / 1000.0) + (double)(now - g_rs[q].rx_us) / TICK_US;
        double a = (double)(t - g_free_T) - theirs;
        if (a > adv) adv = a;
        if (a < beh) beh = a;
    }
    if (adv > 1.0) g_free_adj_us += 1000.0;
    else if (beh < -1.0 && adv < 1.0) g_free_adj_us -= 1000.0;
    u64 due = g_free_t0_us + (u64)((double)(t - g_free_T) * TICK_US + g_free_adj_us);
    if (g_mgr) {   /* host / client: no pacing per main-loop pass (a loading screen passes it thousands of times a second);
                      the game's own clock against the wall clock instead (as gfx_gl.c gfx_poll does in a window) */
        static u64 h0, g0;
        u64 g = (u64)((double)g_m.cycles / (double)CPU_HZ * 1e6);
        if (!h0 || g < g0) { h0 = now; g0 = g; }
        due = h0 + (g - g0);
        if (due > now + 200000) { h0 = now; g0 = g; due = now; }      /* (the clock jumped: start again) */
        else if (now > due + 200000) { h0 = now; g0 = g; due = now; } /* behind: do not try to catch up */
    }
    { extern int g_top; bool gfx_has_window(void); if (g_mgr && g_top && gfx_has_window()) due = 0; }   /* (vi_loop_top waited, before the input was taken) */
    if (due && now > due + 50000) st_late++;
    while ((now = ns_now_us()) < due) { if (due - now > 2000) Sleep(1); free_receive(); }
    {   static u64 last_us; if (last_us) { double ms = (double)(now - last_us) / 1000.0; if (ms > 25) st_slow++; if (ms > st_worst_ms) st_worst_ms = ms; } last_us = now; }
    apply_input(in);
    ent_deliver();                               /* the game's replication: what arrived, in order (in the game's flow) */
    return true;
}

/* the session's tick start (net_tick). false = the session ends */
static bool sess_tick(void) {
    const int R = g_W + 1;
    u64 t = g_tick;
    if (g_free) return free_tick(t);
    if (g_mgr) { free_begin(t); return free_tick(t); }    /* host / client: no lockstep at all */
    if (g_rerun) {
        /* a re-run tick (rollback): new restore point; caught up -> the normal tick below */
        fast_save(t, true, R);
        st_srun++;
        if (t != g_target) { PadState in[4]; tick_inputs(t, in); apply_input(in); return true; }
        g_rerun = false;
        gfxq_nodraw(false);
    } else {
        if (!g_started) {
            fast_init();
            fast_save(t, false, R);
            if (!sess_start(R)) return false;
            g_started = true;
        } else {
            {   /* tests: SNC_TEST_SLOWTICK=<tick>:<ms> - that tick takes that long (a slow PC's first frames) */
                static long long st = -2; static int ms;
                if (st == -2) { const char* e = getenv("SNC_TEST_SLOWTICK"); st = e && *e ? atoll(e) : -1; const char* c = e ? strchr(e, ':') : NULL; ms = c ? atoi(c + 1) : 0; }
                if (st >= 0 && t == (u64)st) { fprintf(stderr, "net: test: tick %llu takes %d ms\n", (unsigned long long)t, ms); Sleep((unsigned long)ms); }
            }
            /* racers exist: the menus' ticks were all confirmed, so every PC is here at this tick - the race runs
               free with state sync from here (SNC_NETFREE=0: lockstep + rollback in races too) */
            if (g_free_on && input_in_play()) { free_begin(t); return free_tick(t); }
            fast_save(t, true, R);
        }
    }
    if (g_desync) return false;
    {   /* SNC_NETFAULT=<tick>:<player> (test): that player changes one byte of guest RAM at that tick - the others
           must report a DESYNC */
        static long long ft = -2;
        static int fp;
        if (ft == -2) { const char* e = getenv("SNC_NETFAULT"); ft = e && *e ? atoll(e) : -1; const char* c = e ? strchr(e, ':') : NULL; fp = c ? atoi(c + 1) - 1 : 0; }
        if (ft >= 0 && t == (u64)ft && fp == g_me && !g_rerun) { g_m.cpu->ram[0x00400000] ^= 1; fprintf(stderr, "net: test fault at tick %llu\n", (unsigned long long)t); ft = -1; }
    }
    if (t >= g_stop_at) {
        /* stay a moment so the others get my last inputs, then end */
        u64 s0 = ns_now_us();
        while (ns_now_us() - s0 < 1500000ull) { receive(t, NULL); finalize(t, R); send_paced(t); Sleep(5); }
        return false;
    }
    double stall_t0 = 0;
    for (;;) {
        receive(t, NULL);
        if (g_rb_from < t) {
            /* a guess was wrong: back to that tick, re-run to here */
            u64 g = g_rb_from;
            g_rb_from = ~0ull;
            if (t - g > (u64)g_W) { fprintf(stderr, "net: rollback of %llu ticks > window\n", (unsigned long long)(t - g)); g_desync = true; g_end_why = "The game went out of sync between the players."; return false; }
            if (!fast_restore(g, t, R)) return false;
            st_srb++;
            if (t - g > st_sdepth) st_sdepth = t - g;
            g_target = t;
            g_tick = g;
            g_skip = true;
            g_rerun = true;
            gfxq_nodraw(true);
            PadState in[4];
            tick_inputs(g, in);
            apply_input(in);
            return true;
        }
        finalize(t, R);
        if (g_desync) return false;
        for (int p = 0; p < g_np; p++)          /* players who left: neutral, confirmed (a wrong guess rolls back) */
            if (p != g_me && g_left_at[p] && g_conf[p] >= g_left_at[p]) {
                PadState z = pad_neutral(true);
                while (g_conf[p] < t + 64) {
                    u64 u = g_conf[p];
                    if (g_tut[p][u % IRING] == u + 1 && !pad_eq(&g_tu[p][u % IRING], &z) && u < g_rb_from) g_rb_from = u;
                    set_conf(p, u, &z);
                }
            }
        if (g_host_left) { g_end_why = "The host left the online game."; return false; }
        /* stall: a player whose confirmed inputs are W or more ticks behind; in menus: any input not confirmed */
        bool stall = false, menu = !input_in_play();
        for (int p = 0; p < g_np; p++) if (p != g_me && (t >= g_conf[p] + (u64)g_W || (menu && t >= g_conf[p]))) stall = true;
        if (!stall) break;
        if (!stall_t0) { stall_t0 = now_ms(); st_stalls++; }
        /* a player is LOST only when nothing at all came from it for a while (15 s; 45 s in a session's first 10 s:
           right after the start state is loaded a slower PC's first frames rebuild textures and shaders and can
           take seconds, and it sends nothing meanwhile - 5 s without inputs ended real sessions at Start Game),
           or this has waited a minute */
        bool gone = false;
        double silent_ms = 0;
        const double limit = t < 600 ? 300000.0 : 120000.0;      /* (user: way bigger; were 45 / 15 s) */
        for (int p = 0; p < g_np; p++) {
            if (p == g_me || !(t >= g_conf[p] + (u64)g_W || (menu && t >= g_conf[p]))) continue;
            double s = (double)(ns_now_us() - g_heard_us[p]) / 1000.0;
            if (s > silent_ms) silent_ms = s;
            if (s > limit) gone = true;
        }
        if (gone || now_ms() - stall_t0 > 600000) {
            for (int p = 0; p < g_np; p++)
                if (p != g_me && t >= g_conf[p] + (u64)g_W) fprintf(stderr, "net: player %d lost (nothing from it for %.0f s)\n", p + 1, silent_ms / 1000.0);
            g_lost = true;
            {   /* which player, how long silent (for the user's report) */
                static char why[200];
                int who = -1;
                for (int p = 0; p < g_np; p++) if (p != g_me && t >= g_conf[p] + (u64)g_W) who = p;
                if (gone) snprintf(why, sizeof why, "Player %d sent nothing for %.0f seconds: the connection was lost (or that PC stopped).", who + 1, silent_ms / 1000.0);
                else snprintf(why, sizeof why, "Waited a minute for player %d's input (it was still connected but did not keep up).", who + 1);
                g_end_why = why;
            }
            return false;
        }
        if (now_ms() - stall_t0 > 1000) {          /* say whom it waits for (the game is not frozen) */
            static double shown;
            if (now_ms() - shown > 250) {
                shown = now_ms();
                int who = 0;
                for (int p = 0; p < g_np; p++) if (p != g_me && (t >= g_conf[p] + (u64)g_W || (menu && t >= g_conf[p]))) who = p;
                char m[120];
                snprintf(m, sizeof m, "Waiting for player %d ... (%.0f s)", who + 1, (now_ms() - stall_t0) / 1000.0);
                {   static double logged_at;                       /* in the log every 5 s of a wait */
                    if (now_ms() - logged_at > 5000) {
                        logged_at = now_ms();
                        void online_logf(const char* fmt, ...);
                        online_logf("session tick %llu: waiting for player %d (%.0f s; last heard from it %.1f s ago)",
                                    (unsigned long long)t, who + 1, (now_ms() - stall_t0) / 1000.0,
                                    (double)(ns_now_us() - g_heard_us[who]) / 1e6);
                    }
                }
                void online_notice(const char*); online_notice(m);
            }
        }
        send_paced(t);
        Sleep(1);
    }
    if (stall_t0 && now_ms() - stall_t0 > 1000) { void online_notice(const char*); online_notice(NULL); }
    if (stall_t0) { st_stall_ms += now_ms() - stall_t0; g_t0_us += (u64)((now_ms() - stall_t0) * 1000.0); }
    /* this PC's input for tick t + D */
    PadState mine;
    if (g_bot) { PadState s; input_sample(0, &s); mine = bot_pad(); mine.buttons |= (u16)(s.buttons & 0x1000); }   /* (tests: a scripted START too) */
    else { input_sample(0, &mine); mine.connected = true; }
    {   /* a hand on an analog stick: changes of 1-2 steps (a real pad's noise) are no new input - every new input
           is a wrong guess on the other PCs (a rollback) */
        static u8 prev[6] = {0x80, 0x80, 0x80, 0x80, 0, 0};
        u8* v[6] = {&mine.sx, &mine.sy, &mine.cx, &mine.cy, &mine.tl, &mine.tr};
        for (int i = 0; i < 6; i++) {
            int d = (int)*v[i] - (int)prev[i];
            if (d >= -2 && d <= 2 && *v[i] != (i < 4 ? 0x80 : 0) && *v[i] != 0 && *v[i] != 0xFF) *v[i] = prev[i];
            prev[i] = *v[i];
        }
    }
    if (g_need_release) {                      /* (the key that pressed Start Game in the lobby) */
        if (mine.buttons) { PadState z = pad_neutral(true); mine = z; } else g_need_release = false;
    }
    {   /* PAUSE in play is this player's own (online.c): START opens the port's pause menu on this PC only, the
           race goes on (the game never gets START, except the host's while the game is paused - after the host's
           Pause for Everyone - to move in the game's pause menu); Leave Online Game ends this PC's session */
        static u32 last_cnt;
        static int still;
        u32 cnt = (u32)g_m.cpu->ram[0x3EE16C] << 24 | (u32)g_m.cpu->ram[0x3EE16D] << 16 | (u32)g_m.cpu->ram[0x3EE16E] << 8 | g_m.cpu->ram[0x3EE16F];
        still = cnt == last_cnt ? still + 1 : 0;
        last_cnt = cnt;
        int online_session_tick(u16* buttons, bool play, bool paused, int me);
        if (online_session_tick(&mine.buttons, input_in_play(), still >= 6, g_me) == 3) {
            g_leaving = true;
            u64 s0 = ns_now_us();
            while (ns_now_us() - s0 < 1000000ull) { receive(t, NULL); send_paced(t); Sleep(10); }
            g_end_why = "You left the online game.";
            return false;
        }
    }
    {   /* scheduled for tick t + delay (menus: g_Dm); a longer delay than before fills the ticks between */
        if (g_auto_d) {
            static u64 last_change;
            double rtt = 0; int k = 0;
            for (int q = 0; q < g_np; q++) if (q != g_me && !g_left_at[q] && g_rtt[q]) { rtt += g_rtt[q]; k++; }
            int want = k ? (int)(rtt / k / 2.0 / (TICK_US / 1000.0) + 0.6) : g_D;
            if (want < g_D) want = g_D;
            if (want > 5) want = 5;
            if (want != g_Dp && t - last_change >= 60) { g_Dp += want > g_Dp ? 1 : -1; last_change = t; }
        }
        u64 target = t + (u64)(input_in_play() ? g_Dp : g_Dm);
        while (g_sched < target) set_conf(g_me, ++g_sched, &mine);
    }
    send_all(t, 0);
    PadState in[4];
    tick_inputs(t, in);
    /* pace: tick t starts at t0 + t * 1/60 s; a PC ahead of the others (by their last tick + half the round trip)
       adds 1 ms per tick until level */
    double adv = -1e9;
    for (int q = 0; q < g_np; q++) {
        if (q == g_me || g_left_at[q]) continue;              /* (a player who left no longer counts) */
        double theirs = (double)g_ptick[q] + g_rtt[q] / 2.0 / (TICK_US / 1000.0);
        double a = (double)t - theirs;
        if (a > adv) adv = a;
    }
    if (adv > 1.0) g_adj_us += 1000.0;
    u64 due = g_t0_us + (u64)((double)t * TICK_US + g_adj_us);
    u64 now = ns_now_us();
    if (now > due + 50000) st_late++;
    {   /* frame-to-frame time on this PC (rollbacks included) */
        static u64 last_us;
        if (last_us && t > 0) { double ms = (double)(now - last_us) / 1000.0; if (ms > 25) st_slow++; if (ms > st_worst_ms) st_worst_ms = ms; }
        last_us = now;
    }
    double w0 = now_ms();
    while ((now = ns_now_us()) < due) {
        if (due - now > 2000) Sleep(1);
        receive(t, NULL);
    }
    st_wait_ms += now_ms() - w0;
    tick_inputs(t, in);                        /* again: inputs confirmed while waiting count */
    if (g_rb_from == t) g_rb_from = ~0ull;     /* (a correction of the guess just replaced) */
    apply_input(in);
    return true;
}

/* ---- ONLINE, INSIDE THE RUNNING GAME (7.8; step 6, user: "Online shouldn't require a game reboot") ----
   The lobby (online.c) asks for a session (net_online_begin): tick mode is on from the next pass of the main
   loop; at its top (here) online_prepare makes every PC's machine the same - the host saves its state and sends
   it (with its memory card) to the players, who load it - then the session opens as a started-from-the-lobby
   one always did. Each PC keeps the state it had before (g_pre): when the session ends (a player leaves, a
   desync, Leave Game) it loads that again, gets its own card, refresh rate and view mode back and goes on as
   before - offline, on the screen it left. */
static bool g_first = true;                    /* the next tick is a run's / session's first */
static int g_req_me = -1;
static char g_req_addr[512];
static bool g_inproc;
static SnapBuf g_pre;
static u32 g_hz_before;
bool online_prepare(int me, SnapBuf* pre);           /* online.c */
void online_session_over(const char* why);          /* online.c */
void views_session_begin(int me); void views_session_end(void);
void exi_session_card_end(void);
void vi_set_hz(u32 hz); u32 vi_get_hz(void);
void ns_close(void);
void net_online_begin(int me, const char* addr_list, u32 token, u64 key) {
    init();
    snprintf(g_req_addr, sizeof g_req_addr, "%s", addr_list);
    char v[64];
    snprintf(v, sizeof v, "SNC_NETKEY=%016llX", (unsigned long long)key); putenv(strdup(v));
    snprintf(v, sizeof v, "SNC_NETTOKEN=%u", token); putenv(strdup(v));
    putenv((char*)"SNC_NETSTAR=1");
    putenv((char*)"SNC_ONLINE=1");
    {   /* tests (the process was not in tick mode at its start, so init() read none of these) */
        const char* e;
        if ((e = getenv("SNC_TICKSTOP")) && *e) g_stop_at = strtoull(e, NULL, 10);
        if (!g_rec && (e = getenv("SNC_INREC")) && *e) g_rec = fopen(e, "wb");
    }
    g_req_me = me;
    g_on = 1;                                    /* the next pass of the main loop stops at its top: net_tick */
}
bool net_in_session(void) { return g_sess; }
static void sess_reset(void) {
    memset(g_ti, 0, sizeof g_ti); memset(g_tu, 0, sizeof g_tu); memset(g_tit, 0, sizeof g_tit); memset(g_tut, 0, sizeof g_tut);
    memset(g_tic, 0, sizeof g_tic); memset(g_conf, 0, sizeof g_conf); memset(g_ptick, 0, sizeof g_ptick);
    memset(g_pack, 0, sizeof g_pack); memset(g_heard_us, 0, sizeof g_heard_us); memset(g_pts, 0, sizeof g_pts);
    memset(g_pheard, 0, sizeof g_pheard); memset(g_rtt, 0, sizeof g_rtt); memset(g_hr_tick, 0, sizeof g_hr_tick);
    memset(g_hr, 0, sizeof g_hr); memset(g_ph, 0, sizeof g_ph);
    for (int p = 0; p < NPMAX; p++) g_ph_tick[p] = ~0ull;
    g_rb_from = ~0ull; g_final = 0; g_t0_us = 0; g_adj_us = 0; g_desync = g_lost = false;
    st_srb = st_srun = st_sdepth = st_stalls = st_late = 0; st_stall_ms = st_wait_ms = 0; st_slow = 0; st_worst_ms = 0;
    g_Dp = g_D;
    g_sched = 0; g_end_why = NULL; g_started = false; g_np = 0; g_tick = 0; g_rerun = false; g_target = 0;
    g_first = true;
    free_end();
    memset(g_left_at, 0, sizeof g_left_at); g_leaving = g_host_left = false; g_mgr_leave = false; g_mgr_gone = 0; g_nown = 0;
}
static void online_session_end(void);
static bool online_session_start(void) {
    int me = g_req_me;
    g_req_me = -1;
    sess_reset();
    g_hz_before = vi_get_hz();
    bool mgr = getenv("SNC_NETMGR") && *getenv("SNC_NETMGR") == '1';
    if (mgr) {   /* host / client mode: every PC runs its own game - no start state, its own card, no split views */
        void online_lobby_started(void); online_lobby_started();
        g_pre.len = 0;
    } else if (!online_prepare(me, &g_pre)) {    /* (online.c said why) */
        g_on = 0;
        exi_session_card_end();
        return false;
    }
    if (!mgr) vi_set_hz(60);
    { void audio_set_queue_ms(int); audio_set_queue_ms(110); }
    if (!mgr) views_session_begin(me);
    g_need_release = true;
    g_sess = sess_open(g_req_addr);
    if (g_sess && g_mgr) { void netmgr_session_open(int me, int np); netmgr_session_open(g_me, g_np); }
    if (!g_sess) {
        g_end_why = "Could not open the network connection for the game.";
        online_session_end();
        return false;
    }
    g_inproc = true;
    {   /* tests: SNC_ONLINE_PRESS = the session's press script, its times counted from the session's start */
        const char* p = getenv("SNC_ONLINE_PRESS");
        void input_script_set(const char* s, unsigned long long base);
        if (p && *p) input_script_set(p, vi_fields());
    }
    return true;
}
static void online_session_end(void) {
    free_end();
    if (g_sess) {
        const char* why = g_end_why;
        g_end_why = NULL;                        /* (sess_report: no box; online.c says it) */
        sess_report();
        g_end_why = why;
    }
    ns_close();
    if (g_rerun) { g_rerun = false; gfxq_nodraw(false); }
    g_sess = false; g_inproc = false; g_on = 0;
    if (g_pre.len) {                             /* back to this PC's own game, as it was */
        void gfxq_sync(void);
        gfxq_sync();
        snap_mem_load(&g_pre);
    }
    exi_session_card_end();
    vi_set_hz(g_hz_before ? g_hz_before : 60);
    { void audio_set_queue_ms(int); audio_set_queue_ms(50); }
    views_session_end();
    fprintf(stderr, "net: online session ended: %s\n", g_end_why ? g_end_why : "left");
    { void online_logf(const char* fmt, ...); online_logf("session ended: %s", g_end_why ? g_end_why : "left"); }
    {   /* host / client: between races the game's own online screens say it (netmgr.c), else the box */
        const char* why = g_end_why ? g_end_why : "You left the online game.";
        bool netmgr_session_over(const char* why);
        if (!(g_mgr && netmgr_session_over(why))) online_session_over(why);
    }
    if (g_rec) { fclose(g_rec); g_rec = NULL; }
    { const char* e = getenv("SNC_ONLINE_EXIT"); if (e && *e == '1') { fflush(stderr); exit(0); } }   /* tests */
}

/* harness.c: m_run returned "tick" (the machine is at the start of tick g_tick). false = stop the run. */
bool net_tick(void) {
    if (g_req_me >= 0 && !online_session_start()) return true;   /* (failed: the game goes on as it was) */
    if (g_sess) {   /* online.c's watchdog: the frames go on; a frame over 2 s in the log */
        void online_heartbeat(void); online_heartbeat();
        static u64 prev_us; static u64 prev_tick;
        u64 now = ns_now_us();
        if (prev_us && now - prev_us > 2000000ull) {
            void online_logf(const char* fmt, ...);
            online_logf("session tick %llu: one frame took %.1f s on this PC", (unsigned long long)prev_tick, (double)(now - prev_us) / 1e6);
        }
        prev_us = now; prev_tick = g_tick;
    }
    /* g_tick: the tick whose start this is (the machine then runs it); a rollback sets it back */
    if (g_first) {
        static bool once;
        g_first = false; g_script_base = vi_fields();
        if (!once) { once = true; atexit(report); if (g_sess && !g_inproc) atexit(sess_report); }
    }
    else g_tick++;
    if (g_sess) {
        bool go = sess_tick();
        if (!go && g_inproc) { online_session_end(); return true; }
        return go;
    }
    const int R = g_sync_n + 1;
    u64 t = g_tick;
    bool fast = g_sync_n && !g_full_mode;
    if (g_rerun) {
        /* a re-run tick: its state must equal the first run's */
        g_rerun_ticks++;
        if (fast) {
            u64 first_h = g_ld[t % R];
            if (t != g_target) { if (!fast_save(t, true, R)) return false; }
            else { u64 keep = g_ld[t % R]; fast_save(t, true, R); first_h = keep; }
            if (g_ld[t % R] != first_h) {
                fprintf(stderr, "net: SYNC TEST FAILED at tick %llu (re-run from tick %llu): the fast state differs\n",
                        (unsigned long long)t, (unsigned long long)(g_target - g_sync_n));
                return false;
            }
            if (!g_check) {
                if (t == g_target) { g_rerun = false; if (!g_rerun_draw) gfxq_nodraw(false); }
                apply_input(g_in[t % R]);
                return true;
            }
        }
        u64 h[SNAP_PARTS + 1];
        save_hashed(&g_tmp, h);
        if (h[0] != g_h[t % R][0]) {
            fprintf(stderr, "net: SYNC TEST FAILED at tick %llu (re-run from tick %llu): the state differs\n",
                    (unsigned long long)t, (unsigned long long)(g_target - g_sync_n));
            report_diff(&g_st[t % R], &g_tmp);
            write_buf("trial/net_desync_first.snap", &g_st[t % R]);
            write_buf("trial/net_desync_rerun.snap", &g_tmp);
            return false;
        }
        if (t == g_target) {                   /* caught up: tick t's input was already chosen by the first run */
            g_rerun = false;
            if (!g_rerun_draw) gfxq_nodraw(false);
        }
        apply_input(g_in[t % R]);
        return true;
    }
    if (t >= g_stop_at) return false;
    /* the tick's input: replayed, or sampled now (live / script) */
    PadState in[4];
    bool have = false;
    if (g_play) {
        u8 r[36];
        if (fread(r, 1, 36, g_play) == 36) {
            for (int p = 0; p < 4; p++) {
                const u8* q = r + 9 * p;
                in[p].buttons = (u16)(q[0] << 8 | q[1]); in[p].sx = q[2]; in[p].sy = q[3]; in[p].cx = q[4];
                in[p].cy = q[5]; in[p].tl = q[6]; in[p].tr = q[7]; in[p].connected = q[8] != 0;
            }
            have = true;
        } else { fprintf(stderr, "net: input file ends at tick %llu\n", (unsigned long long)t); return false; }
    }
    if (!have) for (int p = 0; p < 4; p++) input_sample(p, &in[p]);
    if (g_rec) {
        u8 r[36];
        for (int p = 0; p < 4; p++) {
            u8* q = r + 9 * p;
            q[0] = (u8)(in[p].buttons >> 8); q[1] = (u8)in[p].buttons; q[2] = in[p].sx; q[3] = in[p].sy;
            q[4] = in[p].cx; q[5] = in[p].cy; q[6] = in[p].tl; q[7] = in[p].tr; q[8] = in[p].connected;
        }
        fwrite(r, 1, 36, g_rec);
    }
    /* state at the start of the tick (before its input): hashed, and kept as a restore point for the sync test */
    if (fast) {
        static bool started;
        fast_init();
        if (!fast_save(t, started, R)) return false;
        started = true;
    }
    if (g_hashlog || (g_sync_n && (!fast || g_check))) {
        SnapBuf* b = g_sync_n ? &g_st[t % R] : &g_tmp;
        if (!save_hashed(b, g_h[t % R])) return false;
        if (g_sync_n && !fast) port_save((int)(t % R));
        log_hash(g_h[t % R], b);
    }
    if (g_fasthash && !g_sync_n) {            /* the hash a session logs as final (SNC_NETHASH), offline */
        static bool fi;
        if (!fi) { fast_init(); fi = true; }
        fast_save(t, false, 1);
        fprintf(g_fasthash, "%llu %016llX\n", (unsigned long long)t, (unsigned long long)g_ld[0]);
    }
    memcpy(g_in[t % R], in, sizeof in);
    if (g_sync_n && t >= (u64)g_sync_n && t % (u64)g_sync_k == 0) {
        /* go back N ticks and run them again */
        g_rollbacks++;
        g_target = t;
        g_tick = t - (u64)g_sync_n;
        if (fast) { if (!fast_restore(g_tick, t, R)) return false; }
        else {
            if (!snap_mem_load(&g_st[g_tick % R])) return false;
            port_load((int)(g_tick % R));
        }
        g_skip = true;                         /* restored at the loop top: the re-entry goes on */
        g_rerun = true;
        if (!g_rerun_draw) gfxq_nodraw(true);  /* the re-run ticks are decoded, not drawn (7.6) */
        apply_input(g_in[g_tick % R]);
        return true;
    }
    apply_input(in);
    return true;
}

/* views.c: this PC's player in a session (-1: none) - a session shows every player their own full screen */
int net_session_me(void) { init(); return g_sess ? g_me : -1; }
