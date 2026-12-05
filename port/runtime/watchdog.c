/* Stall watchdog (2026-11-23: the game froze for about a minute at start-up on the user's PC, every thread waiting,
   and not in the test runs). Each thread counts its progress (wd_beat) and names what it is about to do when that
   can block (wd_stage); a checker thread reports a thread that has not moved for 2 s - which step it is in - and
   again when it goes on, with how long it was stuck. A thread that is merely idle (the render threads waiting for
   work) says so and is not reported. Messages go to stderr: run_window.cmd > launch_log.txt 2>&1 keeps them. */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>

static const char* const NAMES[3] = {"game thread", "decode thread", "GL thread"};
static volatile u64 g_beat[3];
static const char* volatile g_stage[3] = {"starting", "starting", "starting"};

void wd_beat(int t) { g_beat[t]++; }
void wd_stage(int t, const char* s) { g_stage[t] = s; g_beat[t]++; }

static int wd_main(void* arg) {
    (void)arg;
    u64 seen[3] = {0, 0, 0}, since[3], stuck[3] = {0, 0, 0};
    const char* where[3] = {0, 0, 0};
    u64 t0 = SDL_GetTicksNS();
    for (int i = 0; i < 3; i++) since[i] = t0;
    for (;;) {
        SDL_Delay(250);
        u64 now = SDL_GetTicksNS();
        for (int i = 0; i < 3; i++) {
            u64 b = g_beat[i];
            const char* st = g_stage[i];
            if (b != seen[i]) {
                if (stuck[i])
                    fprintf(stderr, "[stall] the %s went on after %.1f s (it was: %s)\n", NAMES[i], (now - stuck[i]) / 1e9,
                            where[i] ? where[i] : "?");
                seen[i] = b; since[i] = now; stuck[i] = 0;
                continue;
            }
            if (!stuck[i] && st && strcmp(st, "idle") && now - since[i] > 2000000000ull) {
                stuck[i] = since[i]; where[i] = st;
                fprintf(stderr, "[stall] the %s has not moved for 2 s: %s\n", NAMES[i], st);
                fflush(stderr);
            }
        }
    }
    return 0;
}

void wd_start(void) {
    static bool on;
    if (on) return;
    on = true;
    SDL_CreateThread(wd_main, "snc_watchdog", NULL);
}
