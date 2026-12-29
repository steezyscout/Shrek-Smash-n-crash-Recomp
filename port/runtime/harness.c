/* Phase 1 harness: runs recompiled game functions against known answers, and a boot smoke test.
 *
 *   snc_harness <main.dol> test
 *   snc_harness <main.dol> boot [max blocks] [RAM MB]
 */
#include "guest.h"
#include "machine.h"
#include "version.h"
#include "gfx.h"
#include "snap.h"
#include "registry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <io.h>
#include <SDL3/SDL.h>

#define SCRATCH 0x81600000u

static int fails, passes;

static void check(const char* what, u32 got, u32 want, bool ok) {
    if (ok && got == want) { passes++; return; }
    fails++;
    printf("FAIL %s: got %08X want %08X%s\n", what, got, want, ok ? "" : " (did not return)");
}

static void put_bytes(CPUState* cpu, u32 a, const u8* p, u32 n) {
    for (u32 i = 0; i < n; i++) mem_write8(cpu, a + i, p[i]);
}

/* FNV-1a 32 as the game does it: bytes sign-extended before the xor (extsb in 0x800AA06C). */
static u32 fnv1a_signed(const u8* p, u32 n, u32 h) {
    for (u32 i = 0; i < n; i++) { h ^= (u32)(s32)(s8)p[i]; h *= 0x01000193u; }
    return h;
}
static u32 fnv1a(const u8* p, u32 n, u32 h) {
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 0x01000193u; }
    return h;
}

static int run_tests(CPUState* cpu) {
    static const char* strs[] = {"", "a", "models|charactergoldilocks.trm", "x_camera", "WALK_LEFT_FOOTSTEP_01",
                                 "\xC4\xD6 non-ascii \xFF"};
    for (unsigned i = 0; i < sizeof strs / sizeof strs[0]; i++) {
        const u8* s = (const u8*)strs[i];
        u32 n = (u32)strlen(strs[i]);
        put_bytes(cpu, SCRATCH, s, n + 1);
        bool ok;
        u32 args[2] = {SCRATCH, 0x811C9DC5u};
        u32 got = snc_call(cpu, 0x800AA06Cu, args, 2, 100000, &ok);
        char name[96];
        snprintf(name, sizeof name, "hash_string(\"%.40s\")", strs[i]);
        check(name, got, fnv1a_signed(s, n, 0x811C9DC5u), ok);
        u32 args3[3] = {SCRATCH, n, 0x12345678u};
        got = snc_call(cpu, 0x800AA038u, args3, 3, 100000, &ok);
        snprintf(name, sizeof name, "hash_bytes(\"%.40s\", %u)", strs[i], n);
        /* 0x800AA038 returns the seed unchanged for n == 0 (bclr on cr0 eq); lbz -> unsigned bytes */
        check(name, got, fnv1a(s, n, 0x12345678u), ok);
    }
    printf("%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}

/* F7 in the window: the newest .snap in states\ (F5 makes them) replaces the running game. The file is read and
   tried in memory first; if it is not a state of this build (or cut short), the game goes on from where it was.
   Not while a netplay / online session runs (the other PCs would not follow). */
static void load_newest(const char* dir) {
    bool net_ticks_on(void);
    if (net_ticks_on()) { fprintf(stderr, "savestate: not loaded (online session)\n"); return; }
    struct _finddata_t fd;
    char pat[300];
    snprintf(pat, sizeof pat, "%s/*.snap", dir);
    intptr_t h = _findfirst(pat, &fd);
    if (h == -1) { fprintf(stderr, "savestate: no %s to load\n", pat); return; }
    char best[300] = "";
    __time64_t when = 0;
    do {
        if (!(fd.attrib & _A_SUBDIR) && (!best[0] || fd.time_write >= when)) {
            snprintf(best, sizeof best, "%s/%s", dir, fd.name);
            when = fd.time_write;
        }
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
    FILE* f = fopen(best, "rb");
    if (!f) { fprintf(stderr, "savestate: cannot open %s\n", best); return; }
    static SnapBuf file, back;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); fprintf(stderr, "savestate: %s is empty\n", best); return; }
    if ((size_t)n > file.cap) {
        unsigned char* q = (unsigned char*)realloc(file.p, (size_t)n);
        if (!q) { fclose(f); fprintf(stderr, "savestate: no memory for %s\n", best); return; }
        file.p = q; file.cap = (size_t)n;
    }
    file.len = fread(file.p, 1, (size_t)n, f);
    fclose(f);
    if (file.len != (size_t)n) { fprintf(stderr, "savestate: cannot read %s\n", best); return; }
    u64 was = vi_fields();
    if (!snap_mem_save(&back)) { fprintf(stderr, "savestate: cannot keep the running state\n"); return; }
    if (!snap_mem_load(&file)) {
        snap_mem_load(&back);
        fprintf(stderr, "savestate: %s is not a state of this build - game goes on\n", best);
        return;
    }
    void natom_after_load(void);
    natom_after_load();
    fprintf(stderr, "savestate: loaded %s (field %llu, was %llu)\n", best, (unsigned long long)vi_fields(),
            (unsigned long long)was);
}

static int run_boot(CPUState* cpu, u64 max_blocks) {
    g_m.trace_io = getenv("SNC_TRACE") != NULL;
    /* the game: SNC_ISO (a disc image or game folder, development), else the port's imported game folder 'game'
       (tools/import_game.py), else the original disc next to snc_pc */
    const char* iso = getenv("SNC_ISO");
    if (!iso) {
        FILE* g = fopen("game/game.txt", "r");
        if (g) { fclose(g); iso = "game"; }
        else iso = "../DreamWorks Shrek - Smash n' Crash Racing.iso";
    }
    if (!di_boot(iso)) return 2;
    /* SNC_GFX=1: render hidden, SNC_GFX=window: show the window; SNC_DUMP=n: PNG of every nth shown frame */
    const char* gfx = getenv("SNC_GFX");
    if (gfx && !gfx_init(strcmp(gfx, "window") == 0)) return 2;
    if (gfx && !strcmp(gfx, "window")) { void wd_start(void); wd_start(); }   /* stall watchdog (watchdog.c) */
    if (getenv("SNC_DUMP")) g_gfx_dump_every = atoi(getenv("SNC_DUMP"));
    /* SNC_LOAD=path: start from a savestate; SNC_SAVE=field:path: save when the VI field count reaches field */
    if (getenv("SNC_LOAD") && !snap_load(getenv("SNC_LOAD"))) return 2;
    u64 save_field = 0;
    const char* save_path = NULL;
    if (getenv("SNC_SAVE")) {
        save_field = strtoull(getenv("SNC_SAVE"), NULL, 10);
        save_path = strchr(getenv("SNC_SAVE"), ':');
        if (save_path) save_path++;
    }
    void prof_start(void); void prof_stop(void);
    if (getenv("SNC_PROF") && strcmp(getenv("SNC_PROF"), "render") && strcmp(getenv("SNC_PROF"), "gl"))
        prof_start();                                  /* "render" / "gl": the decode / GL thread (gfx_queue.c) */
    const char* why = "block budget reached";
    for (u64 done = 0; done < max_blocks;) {
        /* small slices: savestate fields and the stop are checked between them (input and pacing run at every
           controller poll, si.c) */
        u32 slice = max_blocks - done < 2000u ? (u32)(max_blocks - done) : 2000u;
        why = m_run(slice);
        done += slice;
        { void wd_beat(int t); wd_beat(0); }
        { extern int g_poll_later; g_poll_later = 2; gfx_poll(); g_poll_later = 0; }   /* (the window's events only: a wait for real time
                                                    here came in the middle of a picture, every so many blocks) */
        if (save_path && vi_fields() >= save_field) { snap_save(save_path); save_path = NULL; }
        {   /* F5 in the window: a savestate in states\ (for bug reports: the exact moment to look at) */
            static bool f5_prev;
            int nk = 0;
            const bool* k = (gfx && !strcmp(gfx, "window")) ? SDL_GetKeyboardState(&nk) : NULL;
            bool f5 = k && nk > SDL_SCANCODE_F5 && k[SDL_SCANCODE_F5];
            if (f5 && !f5_prev) {
                char p[64];
                _mkdir("states");
                for (int n = 1; n < 1000; n++) {
                    snprintf(p, sizeof p, "states/f5_%03d.snap", n);
                    FILE* t = fopen(p, "rb");
                    if (!t) break;
                    fclose(t);
                }
                fprintf(stderr, snap_save(p) ? "savestate: %s (field %llu)\n" : "savestate: cannot write %s\n", p,
                        (unsigned long long)vi_fields());
            }
            f5_prev = f5;
            static bool f7_prev;                       /* F7: load the newest savestate in states\ (see load_newest) */
            bool f7 = k && nk > SDL_SCANCODE_F7 && k[SDL_SCANCODE_F7];
            if (f7 && !f7_prev) load_newest("states");
            static const char* load_at;                /* tests: SNC_LOADAT=field[:folder] = F7 at that field */
            if (!load_at && getenv("SNC_LOADAT")) load_at = getenv("SNC_LOADAT");
            if (load_at && *load_at && vi_fields() >= strtoull(load_at, NULL, 10)) {
                const char* d = strchr(load_at, ':');
                load_newest(d ? d + 1 : "states");
                load_at = "";
            }
            f7_prev = f7;
            static bool f6_prev;                       /* F6: own full screen - the next player's view */
            bool f6 = k && nk > SDL_SCANCODE_F6 && k[SDL_SCANCODE_F6];
            if (f6 && !f6_prev) { void snc_view_cycle(void); snc_view_cycle(); }
            f6_prev = f6;
        }
        if (!strcmp(why, "tick")) {                    /* tick mode: the main loop's top (net.c) */
            bool net_tick(void); void vi_loop_top(void);
            vi_loop_top();                             /* the last picture out, the wait, then the tick with fresh input */
            if (net_tick()) { why = "block budget reached"; continue; }
            why = "tick stop";
            break;
        }
        if (strcmp(why, "block budget reached") != 0) break;
    }
    if (getenv("SNC_PROF")) prof_stop();
    if (strcmp(why, "block budget reached") != 0 && strcmp(why, "tick stop") != 0) {
        /* the game's own code stopped (a CPU exception it cannot handle, e.g. a bad pointer): the player / online
           builds have no stdout - say it in port_log.txt and online_log.txt, with the game's call chain (an online
           client closed this way at one spot on Swamp, its logs silent) */
        char bt[256]; int k = 0;
        bt[0] = 0;
        for (u32 sp = cpu->gpr[1], n = 0; sp > 0x80000000u && sp < 0x80000000u + SNC_GAME_RAM && n < 12; n++) {
            u32 back = mem_read32(cpu, sp);
            if (back <= sp || back >= 0x80000000u + SNC_GAME_RAM) break;
            k += snprintf(bt + k, sizeof bt - (size_t)k, " %08X", mem_read32(cpu, back + 4));
            if (k >= (int)sizeof bt - 10) break;
            sp = back;
        }
        fprintf(stderr, "STOPPED: %s; pc %08X lr %08X; calls:%s%c", why, cpu->pc, cpu->lr, bt, 10);
        fprintf(stderr, "registers:"); for (int i = 0; i < 32; i++) fprintf(stderr, " r%d %08X", i, (u32)cpu->gpr[i]); fputc(10, stderr);
        fflush(stderr);
#if !defined(SNC_PLAYER) || defined(SNC_ONLINE)
        { void online_logf(const char* fmt, ...);
          online_logf("STOPPED: the game's code stopped: %s; pc %08X lr %08X; calls:%s", why, cpu->pc, cpu->lr, bt); }
#endif
    }
    printf("stopped: %s\n", why);
    printf("blocks %llu, guest time %.3f s, pc %08X, lr %08X, r1 %08X, msr %08X\n",
           (unsigned long long)g_m.blocks, (double)g_m.cycles / CPU_HZ, cpu->pc, cpu->lr, cpu->gpr[1], cpu->msr);
    printf("PI cause %08X mask %08X\n", g_m.pi_cause, g_m.pi_mask);
    /* OS threads: active list head 0x800000DC, current 0x800000E4; OSThread: context +0 (gpr, lr +0x84,
       srr0 +0x198), state +0x2C8 (1 ready, 2 running, 4 waiting, 8 moribund), priority +0x2D0, next +0x2FC */
    u32 cur = mem_read32(cpu, 0x800000E4u);
    for (u32 t = mem_read32(cpu, 0x800000DCu), n = 0; t && n < 32; t = mem_read32(cpu, t + 0x2FC), n++) {
        printf("  thread %08X%s state %u prio %d pc %08X lr %08X sp %08X\n", t, t == cur ? " (current)" : "",
               mem_read16(cpu, t + 0x2C8), (int)mem_read32(cpu, t + 0x2D0), mem_read32(cpu, t + 0x198),
               mem_read32(cpu, t + 0x84), mem_read32(cpu, t + 4));
        printf("    backtrace:");
        for (u32 sp = mem_read32(cpu, t + 4), k = 0; sp > 0x80000000u && sp < 0x80000000u + SNC_GAME_RAM && k < 12; k++) {
            u32 back = mem_read32(cpu, sp);
            if (back <= sp || back >= 0x80000000u + SNC_GAME_RAM) break;
            printf(" %08X", mem_read32(cpu, back + 4));
            sp = back;
        }
        printf("\n");
    }
    gx_report();
    { void hle_report(void); hle_report(); }
    registry_report();
    { void m_dispstat_report(void); m_dispstat_report(); }
    gfx_report();
    { void si_debug(void); si_debug(); void gx_debug(void); gx_debug(); }
#ifdef SNC_HOOKCOUNT
    { void hookcount_out(void); hookcount_out(); }
#endif
    if (getenv("SNC_DUMPRAM")) {                       /* whole guest RAM at the stop, for offline analysis */
        FILE* f = fopen(getenv("SNC_DUMPRAM"), "wb");
        if (f) { fwrite(cpu->ram, 1, SNC_RAM_SIZE, f); fclose(f); }   /* 64 MB: the game's RAM + registry RAM (0x83000000) */
    }
    printf("VI fields %llu, AX command lists %llu\n", (unsigned long long)vi_fields(),
           (unsigned long long)dsp_cmdlists());
    snc_io_report();
    snc_code_write_report();
    return 0;
}

/* ---- float test against Dolphin (tools/floattest.py): same records, same steps as its driver ---- */
#define FT_RECS 0x80800000u
#define FT_RSIZE 0x1400u
#define FT_NREG 14

static u64 f64bits(f64 v) { u64 b; memcpy(&b, &v, 8); return b; }
static f64 bitsf64(u64 b) { f64 v; memcpy(&v, &b, 8); return v; }
static u32 rd32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static u64 rd64(const u8* p) { return ((u64)rd32(p) << 32) | rd32(p + 4); }

static int run_floattest(CPUState* cpu, const char* dump_path) {
    FILE* f = fopen(dump_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", dump_path); return 2; }
    u32 count = mem_read32(cpu, FT_RECS - 0x10);
    u8* ref = (u8*)malloc((size_t)count * FT_RSIZE);
    if (fread(ref, FT_RSIZE, count, f) != count) { fprintf(stderr, "short dump\n"); return 2; }
    fclose(f);
    int bad_recs = 0, shown = 0, bad_funcs = 0, raw_fpscr_diff = 0;
    u32 last_bad_func = 0;
    int field_bad[6] = {0};          /* r3/r4, fpscr, ps0, ps1, memory, did not return */
    static const char* field_name[6] = {"r3/r4", "FPSCR", "ps0 (f0-f13)", "ps1 (f0-f13)", "memory", "no return"};
    for (u32 i = 0; i < count; i++) {
        u32 rec = FT_RECS + i * FT_RSIZE;
        u8* m = cpu->ram + (rec - GC_RAM_BASE);
        const u8* d = ref + (size_t)i * FT_RSIZE;
        u32 func = rd32(m);
        for (int k = 0; k < 8; k++) cpu->gqr[k] = rd32(m + 8 + 4 * k);
        cpu->fpscr = rd32(m + 0x3C);
        ppc_fpscr_control_updated(cpu);
        for (int n = 0; n < FT_NREG; n++) {
            cpu->fpr[n] = bitsf64(rd64(m + 0x40 + 8 * n));
            cpu->ps1[n] = n ? bitsf64(rd64(m + 0xB0 + 8 * n)) : cpu->fpr[0];
        }
        for (int r = 7; r <= 12; r++) cpu->gpr[r] = 0;
        cpu->cr = 0; cpu->xer = 0;
        cpu->gpr[1] = 0x81700000u; cpu->gpr[2] = SNC_R2; cpu->gpr[13] = SNC_R13;
        u32 args[4] = {rec + 0x600, rec + 0xA00, rec + 0xE00, rec + 0x1200};
        bool ok;
        snc_call(cpu, func, args, 4, 1000000, &ok);
        int bad[6] = {0};
        if (!ok) bad[5] = 1;
        if (cpu->gpr[3] != rd32(d + 0x120) || cpu->gpr[4] != rd32(d + 0x124)) bad[0] = 1;
        /* FX / XX / FR / FI (inexact-result bits): real hardware sets them, Dolphin's interpreter does not model
           them, and the game never reads FPSCR status (only OS context save/restore and PPCMffs read it) */
        const u32 inexact = 0x80000000u | 0x02000000u | 0x00040000u | 0x00020000u;
        if (cpu->fpscr != rd32(d + 0x12C)) raw_fpscr_diff++;
        if ((cpu->fpscr & ~inexact) != (rd32(d + 0x12C) & ~inexact)) bad[1] = 1;
        int reg_bad = -1;
        for (int n = 0; n < FT_NREG; n++) {
            if (f64bits(cpu->fpr[n]) != rd64(d + 0x130 + 8 * n)) { bad[2] = 1; if (reg_bad < 0) reg_bad = n; }
            if (f64bits(cpu->ps1[n]) != rd64(d + 0x1A0 + 8 * n)) { bad[3] = 1; if (reg_bad < 0) reg_bad = 100 + n; }
        }
        int mem_bad = -1;
        for (u32 o = 0x400; o < FT_RSIZE; o++)
            if (m[o] != d[o]) { bad[4] = 1; mem_bad = (int)o; break; }
        int any = 0;
        for (int k = 0; k < 6; k++) { field_bad[k] += bad[k]; any |= bad[k]; }
        if (!any) { passes++; continue; }
        bad_recs++;
        if (func != last_bad_func) { bad_funcs++; last_bad_func = func; }
        if (shown < 40) {
            shown++;
            printf("FAIL rec %u func %08X fpscr-in %X:", i, func, rd32(m + 0x3C));
            for (int k = 0; k < 6; k++) if (bad[k]) printf(" [%s]", field_name[k]);
            if (bad[0]) printf(" r3 %08X/%08X", cpu->gpr[3], rd32(d + 0x120));
            if (bad[1]) printf(" fpscr %08X/%08X", cpu->fpscr, rd32(d + 0x12C));
            if (reg_bad >= 0) {
                int n = reg_bad % 100;
                u64 mine = f64bits(reg_bad >= 100 ? cpu->ps1[n] : cpu->fpr[n]);
                u64 theirs = rd64(d + (reg_bad >= 100 ? 0x1A0 : 0x130) + 8 * n);
                printf(" %s f%d %016llX/%016llX (%g/%g)", reg_bad >= 100 ? "ps1" : "ps0", n,
                       (unsigned long long)mine, (unsigned long long)theirs, bitsf64(mine), bitsf64(theirs));
            }
            if (mem_bad >= 0)
                printf(" mem +%X %08X/%08X", mem_bad & ~3, rd32(m + (mem_bad & ~3)), rd32(d + (mem_bad & ~3)));
            printf("\n");
        }
    }
    printf("%u records: %d match Dolphin bit for bit, %d differ (%d function runs)\n", count, passes, bad_recs,
           bad_funcs);
    for (int k = 0; k < 6; k++) if (field_bad[k]) printf("  %-14s differs in %d records\n", field_name[k], field_bad[k]);
    printf("  (FPSCR incl. inexact bits FX/XX/FR/FI differs in %d records)\n", raw_fpscr_diff);
    free(ref);
    return bad_recs ? 1 : 0;
}

/* the C runtime (UCRT) picks FMA3 versions of sinf / cosf ... by the CPU, and a few results then differ in the last bit
   (cosf steers the bots in loops: botloop.c). Off on every PC, so AVX and AVX2 PCs compute the same (docs/AVX_PLAN.md) */
int __cdecl _set_FMA3_enable(int);
int main(int argc, char** argv) {
    _set_FMA3_enable(0);
    { void thread_note(int); thread_note(0); }
    if (argc < 3) {
        fprintf(stderr, "usage: %s <main.dol> test | boot [max blocks] [RAM MB]\n", argv[0]);
        return 2;
    }
    static CPUState cpu;
#if defined(SNC_PLAYER) && defined(SNC_ONLINE)
    /* the online player build has no console: what the port says goes to port_log.txt (each start anew), unbuffered,
       so the last words before a stop are there (2026-11-22: the joining PC stopped right after an online start
       with nothing in online_log.txt and no Windows crash record - an abort() with its reason on stderr) */
    if (!getenv("SNC_KEEP_STDERR") && freopen("port_log.txt", "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
    { void online_abort_hook(void); online_abort_hook(); }
#endif
    {   /* chunk calls nest on this thread's stack (256 MB reserved, linker --stack): they fall back to the dispatcher
           when less than 8 MB are left (DOLRECOMP_C_STACK_FLOOR; never reached in play) */
        void snc_stack_floor_init(void);                /* prof.c (Windows) */
        snc_stack_floor_init();
    }
    /* (the patcher's last step, tools/patcher/patch.py: the graphics programs built and kept by the driver, no window and
       no game; 3: this PC's graphics could not) */
    if (getenv("SNC_BUILDONLY")) { bool gfx_build_only(void); return gfx_build_only() ? 0 : 3; }
    fprintf(stderr, "Shrek SnC PC port, version " SNC_VERSION "%c", 10);
    { void settings_init(void); settings_init(); }    /* settings.txt (player runs) -> SNC_VI_HZ / SNC_WIDE / ... */
    { void mods_prepare(void); mods_prepare(); }      /* mods/ folder -> SNC_PACKS (builds the overlay if needed) */
    if (getenv("SNC_PACKPREP")) return 0;             /* (the level editor's build-ahead: only the overlay made, no game) */
#ifdef SNC_PLAYER
    { void toolhost_load(void); toolhost_load(); }    /* the SnC tool, when dropped into mods/ (toolhost.c) */
#endif
    /* the game's RAM: 48 MB (a development console's), not the console's 24. Content packs need the room, and so does
       ONLINE PLAY (user 2026-12-26: "when a client selects a hat, the race will get stuck on the loading screen
       forever"): a player's PC loads the textures of all 12 characters (netmgr.c chars_start); without mods, at 24 MB,
       the Graphics heap ran out on the bigger tracks while loading, a model part came back empty and the next picture
       called address 0 (lr 800EC690). It also keeps the entities at the same addresses on PCs with and without mods.
       (a full-quality character did not fit in the stock heaps); SNC_GAME_RAM_MB=24..48 overrides */
    {
        const char* e = getenv("SNC_GAME_RAM_MB");
        u32 mb = e ? (u32)atoi(e) : 48u;
        if (mb < 24 || mb > 48) mb = 24;
        g_game_ram = mb << 20;
        if (mb != 24) fprintf(stderr, "game RAM: %u MB\n", mb);
    }
    registry_init();                                   /* before any guest code: the generated code reads it */
    u32 ram_mb = argc > 4 ? (u32)atoi(argv[4]) : 24;
    if (!snc_guest_init(&cpu, argv[1], ram_mb)) return 2;
    registry_guest_ready();
    if (!strcmp(argv[2], "test")) return run_tests(&cpu);
    if (!strcmp(argv[2], "floattest") && argc > 3) return run_floattest(&cpu, argv[3]);
    if (!strcmp(argv[2], "thptest") && argc > 3) {               /* native THP decoder vs a dumped guest frame */
        int thp_decode_frame(const u8* f, u32 maxlen, u8* outy, u8* outu, u8* outv, u32* pw, u32* ph);
        FILE* f = fopen(argv[3], "rb");
        if (!f) return 1;
        static u8 buf[4 << 20];
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        u32 hdr[4];
        memcpy(hdr, buf, 16);
        const u8* in = buf + 16;
        const u8* ref = in + hdr[3];
        static u8 out[3][1 << 20];
        u32 w, h;
        int r = thp_decode_frame(in, hdr[3], out[0], out[1], out[2], &w, &h);
        printf("decode %d, %ux%u (file %zu bytes)\n", r, w, h, n);
        u32 sz[3] = {w * h, w * h / 4, w * h / 4}, off = 0;
        for (int p = 0; p < 3; p++) {
            u32 same = 0, mx = 0, first = 0xFFFFFFFF;
            for (u32 i = 0; i < sz[p]; i++) {
                int d = abs((int)out[p][i] - (int)ref[off + i]);
                same += d == 0;
                if (d > (int)mx) mx = (u32)d;
                if (d > 1 && first == 0xFFFFFFFF) first = i;
            }
            printf("plane %d: %.2f%% identical, max %u, first byte off by >1: %d (tile %d)\n", p,
                   100.0 * same / sz[p], mx, (int)first, first == 0xFFFFFFFF ? -1 : (int)(first / 32));
            off += sz[p];
        }
        return 0;
    }
    if (!strcmp(argv[2], "boot")) return run_boot(&cpu, argc > 3 ? strtoull(argv[3], 0, 0) : 1000000u);
    return 2;
}
