/* (tests) WHEN THINGS HAPPEN: the controls' way to the picture (2026-12-29, user: "Check that controller inputs get to the game as
   fast as possible and don't rely on game step"), and how evenly the game keeps its time.
   SNC_TIMELINE=file: a line per event, "host us, game us, name, number": field (a field starts), poll / polled (the pad is asked for,
   before / after the pacing wait), pad (the game has a new stick value), step (a physics step), copy (the finished picture's copy
   passed by the game thread), shown (it was presented), rate.
   SNC_LAGTEST=1: player 1's stick jumps left / right at uneven moments of host time ("press" lines, at the moment itself).
   E:/snc_budget/slow/tl.py reads it. */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u64 h, g; const char* n; u32 v; } Ev;
#define NEV (1u << 21)
static Ev* g_ev_; static _Atomic u32 g_evn; static const char* g_file;
int g_tl_on = -1;
static void tl_out(void) {
    FILE* f = fopen(g_file, "w"); if (f) setvbuf(f, NULL, _IOFBF, 64u << 20);
    const u32 n = g_evn < NEV ? g_evn : NEV;
    for (u32 i = 0; f && i < n; i++) if (g_ev_[i].n) fprintf(f, "%.1f %.1f %s %u%c", g_ev_[i].h / 1e3, g_ev_[i].g / 1e3, g_ev_[i].n, g_ev_[i].v, 10);
    if (f) fclose(f);
}
void tl_ev_at(u64 host, const char* n, u32 v) {
    if (g_tl_on < 0) {
        g_file = getenv("SNC_TIMELINE"); g_tl_on = g_file && *g_file;
        if (g_tl_on) { g_ev_ = (Ev*)calloc(NEV, sizeof *g_ev_); atexit(tl_out); }
    }
    if (!g_tl_on) return;
    { static double stop = -1; if (stop < 0) { const char* e = getenv("SNC_STOPAT_S"); stop = e ? atof(e) : 0; }   /* (that many real seconds in) */
      if (stop > 0 && host > (u64)(stop * 1e9) && n[0] == 'p') { void m_request_stop(const char*); m_request_stop("SNC_STOPAT_S"); } }
    const u32 i = g_evn++;
    if (i < NEV) { g_ev_[i].h = host; g_ev_[i].g = (u64)((double)g_m.cycles / CPU_HZ * 1e9); g_ev_[i].v = v; g_ev_[i].n = n; }
}
void tl_ev(const char* n, u32 v) {
    if (!g_tl_on) return;
    const u64 t = SDL_GetTicksNS();
    tl_ev_at(t, n, v);
    if (n[0] == 's' && n[1] == 'h') return;                       /* (the GL thread's) */
    extern volatile u64 g_mark_ns; extern volatile int g_mark_pace; void stall_start(void);
    static int on; if (!on) { on = 1; stall_start(); }
    g_mark_pace = !strcmp(n, "poll"); g_mark_ns = t;
}

u64 g_tl_draw0, g_tl_draw1;
void tl_draw(void) { g_tl_draw1 = SDL_GetTicksNS(); if (!g_tl_draw0) g_tl_draw0 = g_tl_draw1; }
static u32 rd(u32 a) { const u8* p = ram_at(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
/* before every dispatch (machine.c, only with the log on): did the game's own pad copy or its step counter change */
void tl_watch(void) {
    static u32 pad, step;
    const u32 p = rd(0x803EDF28u);
    if (p >= 0x80000000u && p < SNC_GRAM_END - 0x40) { const u32 x = ram_at(p + 0x20)[2]; if (x != pad) { pad = x; tl_ev("pad", x); } }
    const u32 s = rd(0x80303F60u);
    if (s != step) { step = s; tl_ev("step", s); }
}
/* player 1's stick (input.c pad_raw): -1 no test, else its x */
int lagtest_stick(void) {
    static int on = -1; static u64 next; static int side; static u32 seed = 12345;
    if (on < 0) { const char* e = getenv("SNC_LAGTEST"); on = e && atoi(e); }
    if (!on) return -1;
    const u64 t = SDL_GetTicksNS();
    if (!next) next = t + 1000000000ull;
    while (t >= next) {
        side = !side; tl_ev_at(next, "press", side ? 0xB0 : 0x50);
        seed = seed * 1103515245u + 12345u;
        next += 150000000ull + (u64)(seed >> 16 & 0x7FFF) * 6000ull;
    }
    return side ? 0xB0 : 0x50;
}
/* (tests) SNC_LOADWAVE=game ms,GL ms,seconds: that much work more per picture on the game / GL thread, on and off every so many seconds */
void lag_wave(int gl) {
    static double ms[2] = {-1, 0}, per; 
    if (ms[0] < 0) { double a = 0, b = 0, c = 1.5; const char* e = getenv("SNC_LOADWAVE"); if (e) sscanf(e, "%lf,%lf,%lf", &a, &b, &c); per = c; ms[1] = b; ms[0] = a; }
    if (ms[gl] <= 0) return;
    const u64 t = SDL_GetTicksNS();
    if (t < 8000000000ull || (u64)((double)t / 1e9 / per) & 1) return;
    while (SDL_GetTicksNS() < t + (u64)(ms[gl] * 1e6)) __builtin_ia32_pause();
}
