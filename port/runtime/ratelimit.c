/* FRAMERATE LIMIT (2026-12-29, user: "Should it be changed to a Framerate limit instead?"): Options > Video's number is the most
   pictures a second. The game makes a picture per video field, so the field rate (vi.c vi_set_hz) IS the framerate, and its
   steps stay 60 a second at any rate. Before, the rate was fixed: a PC that could not make that many pictures ran the game in
   slow motion. Now the rate follows what the PC can do, up to the limit (0 = Unlimited: up to RATE_MAX), and the game
   keeps its speed.

   (2026-12-29, second version. User: "Framerate fluctuations cause sudden slow motion. Very noticeable if the framerate is set to
   unlimited": the first one looked at 0.2 s windows and needed two late ones, so every rise of the load was 0.4 s of slow motion.)
   Now each picture's work is measured on all three threads (game, decode, GL: time minus sleeping / waiting; rate_picture).
   The slowest one's typical (median) time over the last 3 to 5 pictures is compared with a picture's length:
     - it does not fit: the rate is cut at once to what fits, with some room (ROOM). The median, not one picture: a hitch (a file
       read, a shader) changes nothing, the game catches up after it;
     - every 100 ms: room left over even for the slower pictures (4 of 5 fit) -> up a step, half a second after the last cut
       at the earliest.
   While the PC keeps up with a fixed limit the rate is simply that number, as before.
   VSync on: no more pictures than the display shows (they would only wait in line). Online: at most RATE_ONLINE (tested).
   SNC_RATELOG=1 (tests): every change. SNC_RATESLOW=ms[,from] (tests): that much work added to every picture (a slow PC),
   from that game second on. */
#include "machine.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u32 vi_get_hz(void);
void vi_set_hz(u32 hz);
u64 gfxq_wait_ns(void);
int settings_rate_limit(void);           /* 0: unlimited */
int settings_vsync(void);
int net_mgr_me(void);
int net_session_me(void);

#define RATE_MIN 30.0
#define RATE_MAX 1000.0
#define RATE_ONLINE 240.0
#define ROOM 0.86                       /* a picture's work after a change: this much of its length */
#define WINDOW_NS 100000000ull

/* the last pictures' work, a ring per thread: 0 the game thread, 1 GL, 2 decode (written by its own thread, read here) */
#define NR 128
static struct { _Atomic u32 ns[NR]; _Atomic u32 n; u64 last, idle; } g_wk[3];
static void work_add(int t, u64 ns) {
    const u32 n = atomic_load_explicit(&g_wk[t].n, memory_order_relaxed);
    atomic_store_explicit(&g_wk[t].ns[n % NR], ns > 4000000000ull ? 4000000000u : (u32)ns, memory_order_relaxed);
    atomic_store_explicit(&g_wk[t].n, n + 1, memory_order_release);
}
/* a render thread has finished a picture (gfx_queue.c); idle: all its time without work so far */
void rate_picture(int t, u64 now, u64 idle) {
    if (g_wk[t].last) { const u64 d = now - g_wk[t].last, i = idle - g_wk[t].idle; work_add(t, d > i ? d - i : 0); }
    g_wk[t].last = now; g_wk[t].idle = idle;
}
static int cmp_u32(const void* a, const void* b) { const u32 x = *(const u32*)a, y = *(const u32*)b; return x < y ? -1 : x > y; }
/* the work q (0..1) of the last k pictures have at most, ns; the slowest thread's (who) */
static double work_of(u32 k, double q, int* who) {
    double m = 0;
    for (int t = 0; t < 3; t++) {
        u32 v[NR];
        const u32 n = atomic_load_explicit(&g_wk[t].n, memory_order_acquire), c = n < k ? n : k;
        if (!c) continue;
        for (u32 i = 0; i < c; i++) v[i] = atomic_load_explicit(&g_wk[t].ns[(n - 1 - i) % NR], memory_order_relaxed);
        qsort(v, c, sizeof v[0], cmp_u32);
        const double w = v[(u32)((double)(c - 1) * q + 0.5)];
        if (w > m) { m = w; if (who) *who = t; }
    }
    return m;
}

static u64 g_slept, g_q0, g_last, g_up0, g_cut;   /* slept / waited for the render threads since the last picture; when it was; the climb's window; the last cut */
static double g_rate;                    /* the rate now */
static u32 g_since;                      /* pictures at this rate */

void rate_slept(u64 ns) { g_slept += ns; }

void rate_tick(u64 host, u64 guest, bool off, int display_hz) {
    static int lg = -1; static double was_top;
    if (lg < 0) { const char* e = getenv("SNC_RATELOG"); lg = e && atoi(e); }
    /* (the old lockstep sessions set their own fixed rate) */
    if (net_session_me() >= 0 && net_mgr_me() < 0) { g_last = 0; g_rate = 0; return; }
    const int lim = settings_rate_limit();
    double top = lim > 0 ? (double)lim : RATE_MAX;
    const bool vs = settings_vsync() != 0 && display_hz >= 30;
    if (vs && top > display_hz) top = display_hz;
    if (net_mgr_me() >= 0 && top > RATE_ONLINE) top = RATE_ONLINE;
    if (top != was_top || g_rate <= 0 || (u32)(g_rate + 0.5) != vi_get_hz()) {   /* a new limit (or someone else set the rate) */
        g_rate = lim > 0 || top < RATE_MAX ? top : (double)vi_get_hz();
        if (g_rate < RATE_MIN) g_rate = RATE_MIN;
        was_top = top; g_last = 0; g_since = 0;
        vi_set_hz((u32)(g_rate + 0.5));
        if (lg) fprintf(stderr, "rate: at most %.0f: %u%c", top, vi_get_hz(), 10);
    }
    if (lg) {                                                     /* (tests: does the game keep its speed) */
        static u64 h5, g5, f5; u64 vi_fields(void);
        if (!h5 || off || guest < g5) { h5 = host; g5 = guest; f5 = vi_fields(); }
        else if (host - h5 >= 2000000000ull) {
            fprintf(stderr, "rate: 2 s: game speed %.1f %%, %.0f pictures a second%c", 100.0 * (double)(guest - g5) / (double)(host - h5), (double)(vi_fields() - f5) * 1e9 / (double)(host - h5), 10);
            h5 = host; g5 = guest; f5 = vi_fields();
        }
    }
    const u64 q = gfxq_wait_ns();
    if (off || !g_last) { g_last = g_up0 = host; g_q0 = q; g_slept = 0; g_since = 0; return; }
    {   const u64 d = host - g_last, i = g_slept + (q - g_q0); work_add(0, d > i ? d - i : 0); }
    g_last = host; g_q0 = q; g_slept = 0; g_since++;
    const double len = 1e9 / g_rate;
    const u32 k = g_rate > 200 ? 5 : 3;                    /* the last pictures looked at for a cut */
    if (g_since < k) return;
    int who = 0;
    double to = g_rate, w = work_of(k, 0.5, &who);
    if (w > 0.97 * len) {
        to = ROOM * 1e9 / w;
        if (to < RATE_MIN) to = RATE_MIN;
        g_cut = g_up0 = host;
    } else if (host - g_up0 >= WINDOW_NS) {
        g_up0 = host;
        if (g_rate < top && host - g_cut > 500000000ull) {
            const u32 n = (u32)(1e8 / len);
            w = work_of(n < 4 ? 4 : n > NR - 8 ? NR - 8 : n, 0.8, &who);
            const double fit = w > 0 ? ROOM * 1e9 / w : RATE_MAX;
            if (fit > g_rate * 1.02) to = fit < g_rate * 1.12 ? fit : g_rate * 1.12;
        }
    }
    if (to > top) to = top;
    if (to != g_rate) {
        const u32 was = vi_get_hz();
        g_rate = to; g_since = 0;
        vi_set_hz((u32)(to + 0.5));
        if (lg && was != vi_get_hz()) fprintf(stderr, "rate: %u -> %u (a picture's work %.2f ms, %s) at %.3f s%c", was, vi_get_hz(), w / 1e6, who == 0 ? "game" : who == 1 ? "GL" : "decode", (double)host / 1e9, 10);
    }
}
