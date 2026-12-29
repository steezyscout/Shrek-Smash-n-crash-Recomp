/* Video interface (0xCC002000, 16-bit registers): beam timing and the display interrupts VIWaitForRetrace waits
   on. Behaviour as Dolphin's HW/VideoInterface.cpp: one event per half-line (36 * HLW CPU cycles at the 27 MHz
   video clock), field = 3 EQU + PRB + 2 ACV + PSB half-lines; display interrupt i (+0x30 + 4i: HCT bits 0-10,
   VCT 16-26, enable 28, status 31) fires when 1 + halfline / 2 == VCT on the half-line HCT selects.
   Frame output (the XFB at +0x1C) comes with the graphics work; fields are counted here. */
#include "machine.h"
#include "gfx.h"

void gfx_poll(void); void si_latch(void);

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static u16 r[0x80];                     /* registers by offset / 2 */
static u32 g_half_line;
static u64 g_line_start;
static u64 g_fields;
static u32 g_next_si_poll = 15;
int g_top;                                          /* the game's loop top was reached since the last field's first poll (vi_loop_top) */
static int g_polled;                                /* this field's first poll is over */

#define HI(o) r[(o) >> 1]
#define LO(o) r[((o) >> 1) + 1]

static u32 hlw(void) { u32 h = ((u32)LO(0x04)) & 0x3FF; return h ? h : 429; }
static u32 equ(void) { return r[0] & 0xF; }
static u32 acv(void) { return (r[0] >> 4) & 0x3FF; }
static u32 prb(u32 o) { return LO(o) & 0x3FF; }
static u32 psb(u32 o) { return HI(o) & 0x3FF; }
static u32 half_lines_odd(void) { return 3 * equ() + prb(0x0C) + 2 * acv() + psb(0x0C); }
static u32 half_lines_even(void) { return 3 * equ() + prb(0x10) + 2 * acv() + psb(0x10); }
/* SNC_VI_HZ=n (experiment): the video beam runs n/60 times as fast (fields at n Hz for an NTSC mode) */
static u32 g_vi_hz = 60;
static double g_t60;                     /* game time in 60ths of a second (vi_time60) */
extern u32 g_oc_want;                    /* machine.c: the counted processor time - a picture has at least as much of it as at 60 */
static void set_hz(u32 hz) { g_vi_hz = hz; g_oc_want = (hz + 59u) / 60u; }
u64 g_spk_disc_ns, g_spk_disc_bytes; u32 g_spk_disc_n;   /* (SNC_SPIKELOG: disc reads since the last field, di.c) */
static u64 ticks_per_half_line(void) {
    u32 clock = (r[0x6C >> 1] & 1) ? 54 : 27;        /* VI_CLOCK: 27 or 54 MHz */
    u64 t = (u64)(2 * 486 / clock) * hlw();
    return g_vi_hz == 60 ? t : t * 60 / g_vi_hz;
}

static u32 di_reg(int i) { return ((u32)r[(0x30 + 4 * i) >> 1] << 16) | r[((0x30 + 4 * i) >> 1) + 1]; }

static void update_int(void) {
    bool on = false;
    for (int i = 0; i < 4; i++) {
        u32 v = di_reg(i);
        if ((v >> 31) & (v >> 28) & 1) on = true;
    }
    if (on) pi_raise(INT_VI); else pi_clear(INT_VI);
}

/* Half-line events only where something happens. A step for half-line h (at its end) does: field boundary
   (h == 0 or the first even-field half-line), SI poll (h == next poll line), then moves to h + 1 and checks the
   display interrupts for it. Steps where none of that applies only advance the counter, so the event for the
   next interesting step is scheduled directly, with the number of plain steps to skip first in its argument
   (0 = the old one-event-per-half-line behaviour, also what older savestates hold). VCOUNT / HCOUNT are computed
   from the cycle count when read. g_line_start holds the time the current half-line g_half_line began. */
static u32 total_half_lines(void) { u32 t = half_lines_odd() + half_lines_even(); return t < 2 ? 1050 : t; }
static bool di_match(u32 h) {
    for (int i = 0; i < 4; i++) {
        u32 v = di_reg(i);
        u32 hct = v & 0x7FF, vct = (v >> 16) & 0x7FF;
        u32 target = hct > hlw() ? 1 : 0;
        if (1 + h / 2 == vct && (h & 1) == target) return true;
    }
    return false;
}
static bool step_interesting(u32 h, u32 total) {
    return h == 0 || h == half_lines_odd() || h == g_next_si_poll || di_match((h + 1) % total);
}
static void half_line(u64 now, u32 arg);
static void schedule_next(void) {
    u32 total = total_half_lines(), n = 0;
    while (n < total && !step_interesting((g_half_line + n) % total, total)) n++;
    s64 delay = (s64)((u64)(n + 1) * ticks_per_half_line()) - (s64)(m_now() - g_line_start);
    m_schedule(delay > 0 ? (u64)delay : 1, half_line, n);
}

static void half_line(u64 now, u32 arg) {
    u32 total = total_half_lines();
    u64 tph = ticks_per_half_line();
    for (u32 i = 0; i < arg; i++) {                        /* plain steps: only the counter moves */
        if (++g_half_line >= total) g_half_line = 0;
        g_line_start = now - (u64)(arg - i) * tph;
    }
    bool boundary = g_half_line == 0 || g_half_line == half_lines_odd();
    if (boundary) {
        g_fields++;
        { void lag_wave(int); lag_wave(0); }
        { extern int g_tl_on; void tl_ev(const char*, u32); if (g_tl_on) tl_ev("field", g_vi_hz); }   /* (tests: lagtest.c) */
        g_t60 += g_vi_hz == 60 ? 1.0 : 60.0 / (double)g_vi_hz;
        /* SNC_STOPFIELD=n: stop the run when field n starts (a guest-time point that does not depend on how the
           recompiled code is split into dispatches: exact RAM comparisons between builds) */
        static s64 stopf = -2;
        if (stopf == -2) {
            const char* e = getenv("SNC_STOPFIELD");
            stopf = e ? atoll(e) : -1;
            /* SNC_STOPAFTER=n: n fields after the first one this run sees (after a savestate load: from its field) */
            if ((e = getenv("SNC_STOPAFTER"))) stopf = (s64)g_fields + atoll(e);
        }
        if ((s64)g_fields == stopf) m_request_stop("stop field reached");
        { void settings_hud_tick(void); settings_hud_tick(); }   /* the FPS counter / ping (settings.c) */
        { void ui_op_tick(void); ui_op_tick(); }               /* the online pause's pages (ui.c) */
        { void quickrace_tick(void); quickrace_tick(); }       /* SNC_QUICKRACE: straight into a race (quickrace.c) */
        {   /* (tests) SNC_SPIKELOG=ms[,file]: every gap between fields longer than ms, with the wall clock (to match a
               player's "it stuttered just now"), into the file (default stutter_log.txt) as it happens; every 10 s
               a summary (fields, the worst gap, gaps over the limit, the audio queue and its aim, the first racer: changes when a race loads or ends) */
            static u64 last, t10, n10, over10, worst10; static u32 lv0;
            double lim; FILE* spikelog_file(double*); FILE* sf = spikelog_file(&lim); const int sl = sf != NULL;
            if (sl) {
                struct timespec ts; timespec_get(&ts, TIME_UTC);
                u64 now = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
                time_t tt = (time_t)ts.tv_sec; struct tm lt; localtime_s(&lt, &tt);
                char clk[32]; snprintf(clk, sizeof clk, "%02d:%02d:%02d.%03d", lt.tm_hour, lt.tm_min, lt.tm_sec, (int)(ts.tv_nsec / 1000000));
                if (last) {
                    u64 d = now - last; n10++; if (d > worst10) worst10 = d;
                    if (d > (u64)(lim * 1e6)) {
                        over10++; fprintf(sf, "%s GAP %.1f ms at field %llu", clk, d / 1e6, (unsigned long long)g_fields);
                        if (g_spk_disc_n) fprintf(sf, " - disc reads %u, %.1f KB, %.1f ms", g_spk_disc_n, g_spk_disc_bytes / 1024.0, g_spk_disc_ns / 1e6);
                        fprintf(sf, "%c", 10); fflush(sf);
                    }
                }
                g_spk_disc_ns = g_spk_disc_bytes = 0; g_spk_disc_n = 0;
                last = now;
                const u8* r = ram_at(0x802B8980u); u32 b = (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3], lv = 0;
                if (b >= 0x80000000u && b < SNC_GRAM_END - 0x100) { r = ram_at(b + 0xE8); lv = (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3]; }
                if (lv != lv0) { fprintf(sf, "%s racers %08X -> %08X (field %llu: a race loading or ending)%c", clk, lv0, lv, (unsigned long long)g_fields, 10); fflush(sf); lv0 = lv; }
                if (!t10) t10 = now;
                if (now - t10 >= 10000000000ull) {
                    int q, aim; void audio_stat(int*, int*); audio_stat(&q, &aim);
                    fprintf(sf, "%s 10 s: %llu fields (%.1f a second), worst gap %.1f ms, %llu over, audio queue %d ms (aim %d)%c", clk,
                            (unsigned long long)n10, n10 / ((now - t10) / 1e9), worst10 / 1e6, (unsigned long long)over10, q, aim, 10);
                    fflush(sf); t10 = now; n10 = over10 = worst10 = 0;
                }
            }
        }
        {   /* (tests) SNC_FIELDTIME=n: every n fields, the host time a field took (mean, worst) and the guest heap level */
            static int ft = -1; static u64 last, sum, worst; static u32 cnt;
            if (ft < 0) { const char* e = getenv("SNC_FIELDTIME"); ft = e ? atoi(e) : 0; }
            if (ft > 0) {
                struct timespec ts; timespec_get(&ts, TIME_UTC);
                u64 now = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
                if (last) { u64 d = now - last; sum += d; if (d > worst) worst = d; cnt++; }
                last = now;
                if (cnt >= (u32)ft) {
                    const u8* r = ram_at(0x802B8980u); u32 b = (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3], lv = 0;
                    if (b >= 0x80000000u && b < SNC_GRAM_END - 0x100) { r = ram_at(b + 0xE8); lv = (u32)r[0] << 24 | (u32)r[1] << 16 | (u32)r[2] << 8 | r[3]; }
                    fprintf(stderr, "fieldtime: field %llu: %.3f ms a field, worst %.2f ms, level %08X%c", (unsigned long long)g_fields, sum / 1e6 / cnt, worst / 1e6, lv, 10);
                    sum = worst = 0; cnt = 0;
                }
            }
        }
        { void logiclog_watch_tick(void); logiclog_watch_tick(); }   /* SNC_LOGICWATCH: logic objects' state (logiclog.c) */
        {   static int ll = -1; if (ll < 0) ll = getenv("SNC_LEVELLOG") != NULL;   /* (tests: the level's states) */
            if (ll) { void netmgr_level_log(void); netmgr_level_log(); } }
        /* SNC_REALTIME=n (tests): from field n on, no faster than 60 fields per second of wall time (two copies'
           online menus, whose lobby runs on wall-clock time, meet at the same pace) */
        {
            static s64 rt = -2; static double rt0;
            if (rt == -2) { const char* e = getenv("SNC_REALTIME"); rt = e ? atoll(e) : -1; }
            if (rt >= 0 && (s64)g_fields >= rt) {
                struct timespec ts; timespec_get(&ts, TIME_UTC);
                double t = ts.tv_sec + ts.tv_nsec * 1e-9;
                if (!rt0) rt0 = t - (double)((s64)g_fields - rt) / (double)(g_vi_hz ? g_vi_hz : 60);
                double due = rt0 + (double)((s64)g_fields - rt) / (double)(g_vi_hz ? g_vi_hz : 60);
                if (t < due) { extern void __stdcall Sleep(unsigned long); Sleep((unsigned long)((due - t) * 1000.0)); }
                else if (t - due > 0.5) rt0 = t - (double)((s64)g_fields - rt) / (double)(g_vi_hz ? g_vi_hz : 60);   /* (behind: no catching up) */
            }
        }
        /* SNC_VIDEOTEST=n,res,aspect,filter (test): n fields into the run, a live video change as Options > Video makes it */
        {
            static s64 vt = -2; static int vr, vf; static char va[16];
            if (vt == -2) { const char* t = getenv("SNC_VIDEOTEST"); vt = -1;
                if (t) { long long f; if (sscanf(t, "%lld,%d,%15[^,],%d", &f, &vr, va, &vf) == 4) vt = (s64)g_fields + f; } }
            if (vt >= 0 && (s64)g_fields == vt) { void settings_test_video(int, const char*, int); settings_test_video(vr, va, vf); }
        }
        /* SNC_POKE=field:addr:value[,...] (hex addr / value): store a guest u32 when field n starts, for tests
           (runs are deterministic, so an address read from a dump of the same run is valid) */
        static struct { u64 field; u32 addr, val; } pokes[32];
        static int npokes = -1;
        if (npokes < 0) {
            npokes = 0;
            const char* e = getenv("SNC_POKE");
            while (e && *e && npokes < 32) {
                unsigned long long f; unsigned a, v; int n = 0;
                if (sscanf(e, "%llu:%x:%x%n", &f, &a, &v, &n) != 3) break;
                pokes[npokes].field = f; pokes[npokes].addr = a; pokes[npokes].val = v; npokes++;
                e += n;
                if (*e == ',') e++;
            }
        }
        for (int i = 0; i < npokes; i++)
            if (pokes[i].field == g_fields) {
                u8* p = ram_at(pokes[i].addr);
                u32 v = pokes[i].val;
                p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
            }
        { void input_kartlog(u64); input_kartlog(g_fields); }
        /* SNC_WATCH=addr (hex): print the guest u32 there (and the PC) whenever it changed since the last field */
        static int watch_on = -1;
        static u32 watch_addr, watch_last;
        if (watch_on < 0) {
            const char* e = getenv("SNC_WATCH");
            watch_on = e && sscanf(e, "%x", &watch_addr) == 1;
            if (watch_on) { u8* p = ram_at(watch_addr); watch_last = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
        }
        if (watch_on) {
            u8* p = ram_at(watch_addr);
            u32 v = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
            if (v != watch_last) { fprintf(stderr, "watch: field %llu %08X: %08X -> %08X\n", (unsigned long long)g_fields, watch_addr, watch_last, v); watch_last = v; }
        }
        /* SNC_RAMHASH=path[:every]: a hash of guest RAM and the CPU registers at the start of every n-th field
           (default 10), one line per field: two builds' logs show the first field where they differ */
        static FILE* hf;
        static int hevery = -1;
        if (hevery < 0) {
            const char* e = getenv("SNC_RAMHASH");
            hevery = 0;
            if (e) {
                char path[260];
                snprintf(path, sizeof path, "%s", e);
                char* colon = strrchr(path, ':');
                if (colon && colon > path + 2) { *colon = 0; hevery = atoi(colon + 1); }
                if (hevery <= 0) hevery = 10;
                hf = fopen(path, "w");
            }
        }
        if (hf && g_fields % (u64)hevery == 0) {
            CPUState* c = g_m.cpu;
            const u64* w = (const u64*)c->ram;
            u64 h = 0x9E3779B97F4A7C15ull, hr = 0x9E3779B97F4A7C15ull;
            for (u32 i = 0; i < SNC_GAME_RAM / 8; i++) h = (h ^ w[i]) * 0x100000001B3ull;
            const u8* r = (const u8*)c;                        /* gpr .. dsisr: registers, not host pointers */
            for (u32 i = 0; i < (u32)((const u8*)&c->ear - r); i++) hr = (hr ^ r[i]) * 0x100000001B3ull;
            fprintf(hf, "%llu %016llx %016llx %08X\n", (unsigned long long)g_fields, (unsigned long long)h,
                    (unsigned long long)hr, c->pc);
            fflush(hf);
        }
        /* SNC_SPEED=1: every 300 fields (5 s of game time), host time against game time */
        static int speed = -1;
        static double t0;
        if (speed < 0) speed = getenv("SNC_SPEED") != NULL;
        if (speed && g_fields % 300 == 0) {
            struct timespec ts;
            timespec_get(&ts, TIME_UTC);
            double t = ts.tv_sec + ts.tv_nsec * 1e-9;
            static u64 f0;
            const char* m_stats(void);
            const char* st = m_stats();
            if (t0) fprintf(stderr, "[speed] fields %llu: %.0f%% of full speed, game draws %.0f frames/s | %s\n",
                            (unsigned long long)g_fields, 100.0 * 5.0 / (t - t0), (g_gfx_frames - f0) / 5.0, st);
            t0 = t;
            f0 = g_gfx_frames;
        }
    }
    /* SI polls: the first 15 half-lines after a field starts, then every 2 * X lines (SIPOLL) */
    /* (2026-12-29) the wait for real time comes at the field's FIRST poll only: the game reads that one. At the later ones the
       picture is already made: waiting there held it back by most of a field (gfx_gl.c gfx_poll) */
    if (g_half_line == g_next_si_poll) {
        extern int g_poll_later;
        g_poll_later = g_top ? 4 : g_polled;       /* 4: no wait, the loop's top has it (vi_loop_top) */
        if (!g_polled) g_top = 0;
        si_poll(); g_next_si_poll += 2 * si_poll_lines();
        g_poll_later = 0; g_polled = 1;
    }
    if (boundary) { g_next_si_poll = g_half_line + 15; g_polled = 0; }
    if (++g_half_line >= total) g_half_line = 0;
    g_line_start = now;
    for (int i = 0; i < 4; i++) {
        u32 v = di_reg(i);
        u32 hct = v & 0x7FF, vct = (v >> 16) & 0x7FF;
        u32 target = hct > hlw() ? 1 : 0;
        if (1 + g_half_line / 2 == vct && (g_half_line & 1) == target) r[(0x30 + 4 * i) >> 1] |= 0x8000;
    }
    update_int();
    schedule_next();
}

/* THE TOP OF THE GAME'S MAIN LOOP (hook 0x800B4F40, 2026-12-29, user: "make it read them faster to reduce input lag"): the last picture is
   drawn and the game is about to read the pads. So this is where the picture goes out (gx.c gx_show_now) and where the port
   waits for real time; then the pads are read, and what they do is in the very next picture. The field's own polls
   do not wait then (g_top: until the first one of the next field); where the loop does not come round (a level loading, a
   film) they do, as before. Online (every PC runs its own game): the same, from harness.c before the tick (net.c free_tick then
   takes the input and does not wait itself); the old lockstep sessions and the tick tests keep the old places.
   SNC_LOOPWAIT=0: the old places. */
void vi_loop_top(void) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_LOOPWAIT"); on = !(e && !strcmp(e, "0")); }
    bool net_ticks_on(void); int net_mgr_me(void);
    const bool net = net_ticks_on();
    if (!on || (net && net_mgr_me() < 0)) return;
    static u64 last;                             /* (loading: thousands of passes a second) */
    if (last == g_fields) return;
    last = g_fields;
    extern int g_poll_later;
    g_poll_later = 3;
    gfx_poll();                                  /* shows the picture, waits, takes the window's events */
    g_poll_later = 0;
    { extern int g_tl_on; void tl_ev(const char*, u32); if (g_tl_on > 0) tl_ev("top", 0); }   /* (tests: lagtest.c) */
    if (!net) si_latch();                        /* the pads as they are now (online: net.c apply_input) */
    g_top = 1;
}

static void set32(u32 off, u32 v) { r[off >> 1] = (u16)(v >> 16); r[(off >> 1) + 1] = (u16)v; }

/* settings.c (Options > Video): a new refresh rate while running - the next half-line event uses it */
u32 vi_get_hz(void) { return g_vi_hz; }
/* a frame's share of a 60 Hz frame: the game's per-frame menu steps (tools/registry_patches.py) are scaled by it */
double snc_menu_step(void) { return 60.0 / (double)g_vi_hz; }
/* a per-frame ease v' = v x k: already multiplied once (v = old x k), made old x k^(60/hz) */
double snc_menu_decay(double v, double k) { return k > 0.0 && k < 1.0 ? v * pow(k, snc_menu_step() - 1.0) : v; }
void vi_set_hz(u32 hz) { if (hz >= 30 && hz <= 1000) set_hz(hz); }

void vi_init(void) {
    memset(r, 0, sizeof r);
    { const char* hz = getenv("SNC_VI_HZ"); set_hz(hz && atoi(hz) >= 30 && atoi(hz) <= 1000 ? (u32)atoi(hz) : 60); }
    /* SNC_VIDEO=pal: the registers as the console's boot code leaves them for a PAL disc (Dolphin's
       VideoInterface::Preset): display on, format PAL. The SDK's VIInit reads that and keeps the boot info's PAL
       (0x800000CC = 1), so the game runs at 50 Hz like a PAL GameCube and Dolphin. Without it the registers start
       at zero, VIInit sees the display off, falls back to NTSC and the game runs at 60 Hz (the port's default so
       far). The game logic runs 60 ticks/s either way; frames per tick (particles, their random numbers) differ. */
    const char* mode = getenv("SNC_VIDEO");
    if (mode && !strcmp(mode, "pal")) {
        r[0x00 >> 1] = 6;                                  /* EQU 6, ACV 0 */
        r[0x02 >> 1] = 0x0101;                             /* ENB, FMT = PAL */
        set32(0x04, 429u | 105u << 16 | 71u << 24);        /* HLW 429, HCE 105, HCS 71 */
        set32(0x08, 64u | 162u << 7 | 373u << 17);         /* HSY 64, HBE640 162, HBS640 373 */
        set32(0x0C, 502u | 5u << 16);                      /* odd field: PRB 502, PSB 5 */
        set32(0x10, 503u | 4u << 16);                      /* even field: PRB 503, PSB 4 */
        set32(0x14, 12u | 520u << 5 | 12u << 16 | 520u << 21);
        set32(0x18, 13u | 519u << 5 | 13u << 16 | 519u << 21);
        set32(0x30, 430u | 263u << 16 | 1u << 28);         /* display interrupt 0: HCT 430, VCT 263, enabled */
        set32(0x34, 1u | 1u << 16 | 1u << 28);             /* display interrupt 1: HCT 1, VCT 1, enabled */
        r[0x48 >> 1] = 40;                                 /* horizontal stepping: source width 40 */
    }
    g_half_line = 0;
    g_fields = 0;
    g_line_start = 0;
    m_register_event(half_line, "vi_half_line");
    m_schedule(ticks_per_half_line(), half_line, 0);
}

u64 vi_fields(void) { return g_fields; }
u64 vi_time60(void) { return (u64)(g_t60 + 1e-6); }
double vi_time60f(void) { return g_t60; }

/* the half-line the beam is on now (plain steps since the last event included) and when it began */
static u32 cur_half_line(u64* start) {
    u64 tph = ticks_per_half_line();
    u64 k = tph ? (m_now() - g_line_start) / tph : 0;
    u32 total = total_half_lines();
    if (start) *start = g_line_start + k * tph;
    return (u32)((g_half_line + k) % total);
}

u32 vi_read16(u32 off) {
    off &= 0xFE;
    if (off == 0x2C) return 1 + cur_half_line(NULL) / 2;
    if (off == 0x2E) {
        u64 t = ticks_per_half_line(), hs;
        u32 h = cur_half_line(&hs);
        u64 line_start = (h & 1) ? hs - t : hs;            /* full line = two half-lines */
        u32 v = (u32)(1 + hlw() * (m_now() - line_start) / (t ? t : 1));
        u32 mx = hlw() * 2;
        return v < 1 ? 1 : v > mx ? mx : v;
    }
    return off < 0x100 ? r[off >> 1] : 0;
}

void vi_write16(u32 off, u16 v) {
    off &= 0xFE;
    if (off == 0x2C || off == 0x2E || off >= 0x100) return;
    if (r[off >> 1] == v) return;
    /* catch up the plain steps up to now, then pick the next event under the new register values */
    u64 hs;
    g_half_line = cur_half_line(&hs);
    g_line_start = hs;
    r[off >> 1] = v;
    if (off >= 0x30 && off < 0x40) update_int();
    m_unschedule(half_line);
    schedule_next();
}

#include "snap.h"
void vi_snap(Snap* s) {
    SNAP(s, r); SNAP(s, g_half_line); SNAP(s, g_line_start); SNAP(s, g_fields); SNAP(s, g_next_si_poll);
}

/* (tests) SNC_SPIKELOG's file (NULL: off) and its limit in ms; gfx_gl.c's gfx_poll writes its gap breakdowns there too */
FILE* spikelog_file(double* lim_ms) {
    static int sl = -1; static double lim; static FILE* sf;
    if (sl < 0) {
        const char* e = getenv("SNC_SPIKELOG"); sl = e && *e;
        if (sl) { lim = atof(e); if (lim <= 0) lim = 12; const char* c = strchr(e, ',');
                  sf = fopen(c ? c + 1 : "stutter_log.txt", "a"); if (!sf) sl = 0;
                  else { fprintf(sf, "---- spike log: gaps over %.1f ms, %u Hz%c", lim, g_vi_hz, 10); fflush(sf); } }
    }
    *lim_ms = lim;
    return sl ? sf : NULL;
}
