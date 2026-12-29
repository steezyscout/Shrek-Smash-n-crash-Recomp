/* Sampling profiler (SNC_PROF=1): a thread samples the emulation thread every ~1 ms (host instruction pointer and
   the guest PC) and writes trial/prof_host.txt (host addresses, symbolised with build/snc_harness.map by
   tools/profmap.py) and trial/prof_guest.txt (guest PCs). Windows only. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <psapi.h>

#define MAXS 2000000
static u64* g_host;
static u32* g_guest;
static volatile LONG g_n;
static volatile bool g_stop;
static HANDLE g_target;
static volatile int g_in_scope;          /* inside snc_scope(0) .. snc_scope(1) (debug builds: the camera update) */
static u8* g_scope;
/* the guest call chain of a sample: LR, then the saved return addresses up the stack's back chain (r1 -> [r1] ->
   ..., LR save word at +4 of each caller frame). r1 / LR are read from the CPU state in memory while the chunk
   code may hold newer values in host registers (one prologue / call stale at most): good enough statistically.
   trial/prof_chain.txt, one line per sample (tools/profguestlines.py: inclusive times, call tree). */
#define CHAIN_D 24
#define CHAIN_S 400000
static u32* g_chain;
static u32 rd_be32(const u8* ram, u32 size, u32 ea, bool* ok) {
    u32 o = ea - 0x80000000u;
    if (o > size - 4) { *ok = false; return 0; }
    return (u32)ram[o] << 24 | (u32)ram[o + 1] << 16 | (u32)ram[o + 2] << 8 | ram[o + 3];
}
static void take_chain(u32* out) {
    const CPUState* c = g_m.cpu;
    int n = 0;
    out[n++] = c->lr;
    u32 sp = c->gpr[1];
    while (n < CHAIN_D) {
        bool ok = true;
        u32 next = rd_be32(c->ram, c->ram_size, sp, &ok);
        if (!ok || next <= sp) break;                         /* the stack grows down: callers are above */
        u32 ret = rd_be32(c->ram, c->ram_size, next + 4, &ok);
        if (!ok) break;
        out[n++] = ret;
        sp = next;
    }
    while (n < CHAIN_D) out[n++] = 0;
}

static DWORD WINAPI sampler(LPVOID arg) {
    (void)arg;
    timeBeginPeriod(1);
    while (!g_stop && g_n < MAXS) {
        Sleep(1);
        if (SuspendThread(g_target) == (DWORD)-1) continue;
        CONTEXT ctx;
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(g_target, &ctx)) {
            g_host[g_n] = ctx.Rip;
            g_guest[g_n] = g_m.cpu ? g_m.cpu->pc : 0;
            if (g_scope) g_scope[g_n] = (u8)g_in_scope;
            if (g_chain && g_n < CHAIN_S && g_m.cpu && g_m.cpu->ram) take_chain(g_chain + (size_t)g_n * CHAIN_D);
            g_n++;
        }
        ResumeThread(g_target);
    }
    return 0;
}

static HANDLE g_thread;
/* SNC_PROFDIR=<folder>: the files go there instead of trial/ (several runs at once) */
static FILE* pf(const char* n) { char q[600]; const char* d = getenv("SNC_PROFDIR"); snprintf(q, sizeof q, "%s/%s", d && *d ? d : "trial", n); return fopen(q, "w"); }

void prof_start(void) {
    g_host = (u64*)malloc(MAXS * sizeof(u64));
    g_guest = (u32*)malloc(MAXS * sizeof(u32));
    g_scope = (u8*)calloc(MAXS, 1);
    g_chain = (u32*)calloc((size_t)CHAIN_S * CHAIN_D, sizeof(u32));
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_target, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
    g_thread = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
}

void prof_stop(void) {
    if (!g_thread) return;
    g_stop = true;
    WaitForSingleObject(g_thread, INFINITE);
    HMODULE base = GetModuleHandleA(NULL);
    FILE* f = pf("prof_host.txt");
    if (f) {
        fprintf(f, "base %llx\n", (unsigned long long)(u64)base);
        for (LONG i = 0; i < g_n; i++) fprintf(f, "%llx\n", (unsigned long long)g_host[i]);
        fclose(f);
    }
    f = pf("prof_guest.txt");
    if (f) { for (LONG i = 0; i < g_n; i++) fprintf(f, "%08x\n", g_guest[i]); fclose(f); }
    f = pf("prof_scope.txt");             /* per sample: 1 = inside the debug scope */
    if (f) { for (LONG i = 0; i < g_n; i++) fputc('0' + g_scope[i], f); fclose(f); }
    f = pf("prof_chain.txt");             /* per sample: the guest call chain (hex, innermost first) */
    if (f && g_chain) {
        for (LONG i = 0; i < g_n && i < CHAIN_S; i++) {
            for (int d = 0; d < CHAIN_D && g_chain[(size_t)i * CHAIN_D + d]; d++) fprintf(f, "%08x ", g_chain[(size_t)i * CHAIN_D + d]);
            fputc(10, f);
        }
    }
    if (f) fclose(f);
    f = pf("prof_modules.txt");            /* loaded modules: base size path (profmap.py) */
    if (f) {
        HMODULE mods[512];
        DWORD need = 0;
        if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
            for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 512; i++) {
                MODULEINFO mi;
                char name[MAX_PATH];
                if (GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof mi) &&
                    GetModuleFileNameA(mods[i], name, sizeof name))
                    fprintf(f, "%llx %lx %s\n", (unsigned long long)(u64)mi.lpBaseOfDll, (unsigned long)mi.SizeOfImage,
                            name);
            }
        }
        fclose(f);
    }
    fprintf(stderr, "[prof] %ld samples\n", (long)g_n);
}

/* debug scope timer for patches (trial debug builds): snc_scope(0) opens, snc_scope(1) closes; at exit the time
   inside the scope and the wall time since the first open are printed */
static LARGE_INTEGER g_sc_t0, g_sc_first;
static double g_sc_in;
static unsigned long long g_sc_n;
static void sc_report(void) {
    LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    double wall = (double)(t.QuadPart - g_sc_first.QuadPart) / f.QuadPart;
    fprintf(stderr, "scope: %llu times, %.2f s inside of %.2f s wall (%.1f%%)\n", g_sc_n, g_sc_in, wall, 100 * g_sc_in / wall);
}
void snc_scope(int end) {
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    g_in_scope = !end;
    if (!end) { if (!g_sc_first.QuadPart) { g_sc_first = t; atexit(sc_report); } g_sc_t0 = t; return; }
    if (!g_sc_t0.QuadPart) return;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    g_sc_in += (double)(t.QuadPart - g_sc_t0.QuadPart) / f.QuadPart; g_sc_n++; g_sc_t0.QuadPart = 0;
}

/* per-id debug timers (snc_tscope(id, 0/1)), ids 0..15; printed at exit */
static double g_ts_in[16];
static unsigned long long g_ts_n[16];
static LARGE_INTEGER g_ts_t0[16];
static int g_ts_reg;
static void ts_report(void) {
    for (int i = 0; i < 16; i++)
        if (g_ts_n[i]) fprintf(stderr, "tscope %d: %llu calls, %.3f s\n", i, g_ts_n[i], g_ts_in[i]);
}
void snc_tscope(int id, int end) {
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    if (!g_ts_reg) { g_ts_reg = 1; atexit(ts_report); }
    if (!end) { g_ts_t0[id] = t; return; }
    if (!g_ts_t0[id].QuadPart) return;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    g_ts_in[id] += (double)(t.QuadPart - g_ts_t0[id].QuadPart) / f.QuadPart; g_ts_n[id]++; g_ts_t0[id].QuadPart = 0;
}

/* harness.c: the floor of the game thread's stack for chunk calls (DOLRECOMP_C_STACK_FLOOR): the reserved stack's
   base (VirtualQuery of a local: AllocationBase) + 8 MB */
void snc_stack_floor_init(void) {
    extern char* dolrecomp_stack_floor;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(&mbi, &mbi, sizeof mbi)) dolrecomp_stack_floor = (char*)mbi.AllocationBase + (8u << 20);
}

/* SNC_SPEEDLOG (gfx_gl.c speed_log): the CPU time of the port's threads. which: 0 game, 1 decode, 2 GL, 3 the whole program */
static HANDLE g_thr[3];
void thread_note(int which) { DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_thr[which], 0, FALSE, DUPLICATE_SAME_ACCESS); }
double thread_cpu_ms(int which) {
    FILETIME c, e, k, u;
    if (which < 3 ? !g_thr[which] || !GetThreadTimes(g_thr[which], &c, &e, &k, &u) : !GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
    return (((u64)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((u64)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}

/* (tests) SNC_STALLS=ms: where the game thread is when it has gone that long without a mark (lagtest.c tl_ev) outside the pacing wait */
volatile u64 g_mark_ns; volatile int g_mark_pace;
static HANDLE g_st_t; static double g_st_ms;
static DWORD WINAPI stall_watch(LPVOID a) {
    (void)a; u64 SDL_GetTicksNS(void); static int lines;
    for (u64 told = 0;;) {
        const u64 m = g_mark_ns, now = SDL_GetTicksNS();
        if (!m || g_mark_pace || m == told || now < m + (u64)(g_st_ms * 1e6)) { SwitchToThread(); continue; }
        told = m;
        if (lines++ > 400 || SuspendThread(g_st_t) == (DWORD)-1) continue;
        CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        u64 st[160]; SIZE_T got = 0; const BOOL ok = GetThreadContext(g_st_t, &c);
        if (ok) ReadProcessMemory(GetCurrentProcess(), (void*)c.Rsp, st, sizeof st, &got);
        ResumeThread(g_st_t);
        if (!ok) continue;
        char o[2000]; int n = snprintf(o, sizeof o, "stall:");
        for (int i = -1; i < (int)(got / 8) && n < 1800; i++) {
            const u64 p = i < 0 ? c.Rip : st[i]; HMODULE h; char nm[MAX_PATH];
            if (p < 0x10000 || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &h)) continue;
            GetModuleFileNameA(h, nm, sizeof nm); const char* b = strrchr(nm, '\\');
            n += snprintf(o + n, sizeof o - n, " %.12s+%llX", b ? b + 1 : nm, (unsigned long long)(p - (u64)h));
        }
        fprintf(stderr, "%s%c", o, 10);
        ULONG64 c1 = 0, c2 = 0; QueryThreadCycleTime(g_st_t, &c1); u64 r2 = 0; const u64 n1 = SDL_GetTicksNS(); int moved = 0; u64 r0 = c.Rip;
        while (g_mark_ns == m) { for (int k = 0; k < 2000; k++) YieldProcessor();
            if (SuspendThread(g_st_t) != (DWORD)-1) { CONTEXT d; d.ContextFlags = CONTEXT_CONTROL; GetThreadContext(g_st_t, &d); r2 = d.Rip; ResumeThread(g_st_t); if (r2 != r0) moved++; r0 = r2; } }
        QueryThreadCycleTime(g_st_t, &c2);
        fprintf(stderr, "stallrest: %.2f ms more, %.2f million cycles, place changed %d times, cpu %lu%c", (SDL_GetTicksNS() - n1) / 1e6, (c2 - c1) / 1e6, moved, GetCurrentProcessorNumber(), 10);
    }
}
void stall_start(void) {
    const char* e = getenv("SNC_STALLS"); if (!e) return;
    g_st_ms = atof(e);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_st_t, 0, FALSE, DUPLICATE_SAME_ACCESS);
    CreateThread(NULL, 0, stall_watch, NULL, 0, NULL);
}
