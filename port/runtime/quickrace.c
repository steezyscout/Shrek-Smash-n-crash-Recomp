/* QUICK RACE BOOT (level editor's Test button, LEVEL_EDITOR_PLAN.md RE-E1): from power-on straight into a race.

     SNC_QUICKRACE=<level>[,race|tt][,char=<type>]
       <level>   a level index (0.. as GetLevel counts: 0-11 tracks, 12-23 mirror mode, 24.. pack tracks, then the
                 battle arenas) or a level name as in the descriptor list (R01_Swamp, R25_Custom; any case)
       race / tt Quick Race (default) or Time Trial
       char=n    player 1's character type (default 0 = Shrek; 12.. = pack characters)
     SNC_QRLOG=1 (tests): the game controller's request / state changes with the game database at each request, the
       level list once, and the racers' positions when a race starts.

   How the game starts a race (main.dol, found 2026-11-29 with SNC_QRLOG on a menu-driven Quick Race): the game
   controller (class 0x802ACD90, one instance) runs a server state machine at +100 and a client one at +116 (12-byte
   records {enter, update, exit}; changed by 0x800AFBF0 / 0x800AFC14 (machine, record, owner)). Its server MENUS state
   (record 0x802F3910, update 0x8001B634) watches the request word +84 (9 while the menus run): 10 switches to the
   server RACE state 0x802F3928, whose enter 0x8001B880 sends the controller event 9 (0x8015DC90; the event method
   0x8001AC30, class +32, moves the client machine: 8 = menus 0x802F391C, 9 = race 0x802F3934) and loads level
   [game database +0x14] (GetLevel 0x80174480: [[0x803EE048] + 4 i], count [0x803EE04C]): if that descriptor's +0x60
   is set (battle arena) the game type becomes 4; then it creates the level entity (0x801639E4, class 0x802AE500)
   with the controller's +124 and copies +124 into +0x14 - so +124 is the level that really loads, and both are set.
   What the menus wrote into the game database (0x803B2C80) between the menus' request 9 and the race request 10,
   Quick Race on Swamp as Shrek: +0x04 1 -> 0, +0x10 game type 0 -> 2 (Time Trial 3), +0x14 the level, byte +0x26
   player 1's character FF -> 0, the character's "taken" word (registry: g_reg.taken_flags, stock 0x803B2CB4 + 4 t)
   0 -> 1. The rest stayed. This file makes the same writes in the menus state and sets the request to 10; the
   game's own update does the rest in its flow. Nothing is called from here.
   Boot screens on the way (Health and Safety, the legal screen) are skipped as ui.c's boot_skip does, and the logo
   movies (server state 0x802F38C8) with an A press every 12 fields. Once the race
   is over the game goes back to its menus as usual (the quick race is started once per run). */
#include "machine.h"
#include "registry.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GC_CLASS 0x802ACD90u
#define GAMEDB 0x803B2C80u
#define GC_SERVER_MENUS 0x802F3910u
#define LEVEL_LIST 0x803EE048u
#define LEVEL_COUNT 0x803EE04Cu
#define LEVEL_CLASS 0x802AE500u

static u32 rd32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void wr32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void wr8(u32 a, u8 v) { g_m.cpu->ram[a - 0x80000000u] = v; }
static float rdf(u32 a) { u32 v = rd32(a); float f; memcpy(&f, &v, 4); return f; }
static u32 kart_of(u32 racer);
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
static u32 first_of_class(u32 cls) { u32 head = cls + 112, n = rd32(head); return n != head && n >= 0x80000000u + 44u && n < SNC_GRAM_END ? n - 44u : 0; }
static u64 fld(void) { return vi_fields(); }
static int g_log = -1;

/* a level descriptor's name: the first guest pointer in its first 0x100 bytes to a printable string of the R..._ /
   A..._ form (the descriptor's m_szName; checked against the stock list by SNC_QRLOG) */
static bool level_name(u32 d, char* out, size_t n) {
    if (!okp(d)) return false;
    for (u32 o = 0; o < 0x100; o += 4) {
        u32 s = rd32(d + o);
        if (!okp(s + 16)) continue;
        const char* p = (const char*)g_m.cpu->ram + (s - 0x80000000u);
        size_t k = 0;
        while (k < n - 1 && k < 40 && isprint((unsigned char)p[k])) k++;
        if (k >= 4 && k < 40 && p[k] == 0 && (p[0] == 'R' || p[0] == 'A' || p[0] == 'r' || p[0] == 'a') && memchr(p, '_', k)) {
            memcpy(out, p, k); out[k] = 0; return true;
        }
    }
    return false;
}

static int level_by_name(const char* want) {
    const u32 list = rd32(LEVEL_LIST), cnt = rd32(LEVEL_COUNT);
    if (!okp(list) || cnt > 256) return -1;
    for (u32 i = 0; i < cnt; i++) {
        char nm[48];
        if (level_name(rd32(list + 4 * i), nm, sizeof nm) && !strcasecmp(nm, want)) return (int)i;
    }
    return -1;
}

static void db_dump(const char* why) {
    fprintf(stderr, "qr: %s: game database", why);
    for (u32 a = GAMEDB; a < GAMEDB + 0xC0; a += 4) {
        if ((a - GAMEDB) % 32 == 0) fprintf(stderr, "%c  +%02X:", 10, a - GAMEDB);
        fprintf(stderr, " %08X", rd32(a));
    }
    fprintf(stderr, "%c", 10);
}

static void qr_log(u32 gc) {
    static u32 last_gc, last_req = 0xFFFFFFFFu, last_s, last_c;
    if (gc != last_gc) { fprintf(stderr, "qr: field %llu: game controller %08X%c", (unsigned long long)fld(), gc, 10); last_gc = gc; }
    if (!gc || !okp(gc + 120)) return;
    const u32 req = rd32(gc + 84), s = rd32(gc + 100), c = rd32(gc + 116);
    if (req != last_req || s != last_s || c != last_c) {
        fprintf(stderr, "qr: field %llu: request %d, server state %08X, client state %08X%c", (unsigned long long)fld(), (int)req, s, c, 10);
        char why[64]; snprintf(why, sizeof why, "request %d", (int)req);
        if (req != last_req) db_dump(why);
        last_req = req; last_s = s; last_c = c;
    }
    static bool listed;                                  /* the level list, once it exists */
    if (!listed && okp(rd32(LEVEL_LIST)) && rd32(LEVEL_COUNT) && rd32(LEVEL_COUNT) < 256) {
        listed = true;
        const u32 list = rd32(LEVEL_LIST), cnt = rd32(LEVEL_COUNT);
        fprintf(stderr, "qr: level list %08X, %u levels:", list, cnt);
        for (u32 i = 0; i < cnt; i++) { char nm[48]; fprintf(stderr, " %u=%s", i, level_name(rd32(list + 4 * i), nm, sizeof nm) ? nm : "?"); }
        fprintf(stderr, "%c", 10);
    }
    /* the racers' kart positions when a race level appears and again 3 s later (start grid, RE-E12) */
    static u32 lv_seen; static u64 lv_at;
    const u32 lv = first_of_class(LEVEL_CLASS);
    if (lv && lv != lv_seen) { lv_seen = lv; lv_at = fld(); }
    static u64 every;                                    /* SNC_QRLOG_EVERY fields (default 600 = 10 s; editor jump tests: 30) */
    if (!every) { const char* ev = getenv("SNC_QRLOG_EVERY"); every = ev && atoi(ev) > 0 ? (u64)atoi(ev) : 600; }
    if (lv && lv == lv_seen && fld() > lv_at + 180 && (fld() - lv_at) % every == 0) {   /* laps (+0xAD4) and state (+0xAA0: 3 finished) */
        fprintf(stderr, "qr: field %llu laps:", (unsigned long long)fld());
        for (int k = 0; k < 8; k++) {
            const u32 e = rd32(lv + 616 + 4u * (u32)k);
            if (!okp(e + 0xB00) || rd32(e) != 0x802B05D0u) continue;
            fprintf(stderr, " %d:%u%s", k, rd32(e + 0xAD4), rd32(e + 0xAA0) == 3 ? "F" : "");
            const u32 kart = kart_of(e);                 /* where it is (editor tests: who is stuck where) */
            if (kart) fprintf(stderr, "@%.0f,%.0f,%.0f", rdf(kart + 0x1F0), rdf(kart + 0x1F4), rdf(kart + 0x1F8));
            const u32 rec = rd32(e + 0xC4);              /* its racing-line record: section > target section (RE-E7) */
            fprintf(stderr, "/%u>%u", rec >> 24, rec & 0xFFu);
        }
        /* creatures (editor tests): every patroller (class 0x802AFC70: knights, peasants, trolls; tool_world.c) and
           where its body is (+0x50 dynamic object -> +0x114 body -> position +0x90), + = chasing a racer (+0xBC) */
        int np = 0;
        for (u32 o = 0x400000; o + 0x300 < SNC_GAME_RAM && np < 16; o += 4) {
            const u32 a = 0x80000000u + o;
            if (g_m.cpu->ram[o] != 0x80 || rd32(a) != 0x802AFC70u) continue;
            const u32 dyn = rd32(a + 0x50), body = okp(dyn + 0x114) ? rd32(dyn + 0x114) : 0;
            if (!okp(body + 0x98)) continue;
            fprintf(stderr, "%s%.0f,%.0f,%.0f%s", np++ ? " " : " creatures: ", rdf(body + 0x90), rdf(body + 0x94), rdf(body + 0x98), rd32(a + 0xBC) ? "+" : "");
        }
        fprintf(stderr, "%c", 10);
    }
    {   /* (tests, reads only) SNC_LAPLOG=1: a racer's shown lap time (+0xA5C, the HUD's; race time +0xA58) that jumps or
           differs from its own lap time (+0x1A8, race time +0x1A4) */
        static int ll = -1; if (ll < 0) ll = getenv("SNC_LAPLOG") != NULL;
        static float was[8][4]; static u32 who[8]; static int n;
        for (int k = 0; ll && lv && k < 8; k++) {
            const u32 e = rd32(lv + 616 + 4u * (u32)k);
            if (!okp(e + 0xB00) || rd32(e) != 0x802B05D0u) continue;
            const float v[4] = {rdf(e + 0xA58), rdf(e + 0xA5C), rdf(e + 0x1A4), rdf(e + 0x1A8)};
            if (who[k] != e) fprintf(stderr, "lap: field %llu racer %d = %08X hud %08X%c", (unsigned long long)fld(), k, e, rd32(e + 0xA54), 10);
            else for (int j = 0; j < 4; j++)
                if ((v[j] - was[k][j] > 0.5f || !(v[j] >= 0.0f)) && n++ < 60)
                    fprintf(stderr, "lap: field %llu racer %d JUMP value %d: %.4f -> %.4f (shown race %.3f lap %.3f, own race %.3f lap %.3f, lap no %u state %u)%c",
                            (unsigned long long)fld(), k, j, was[k][j], v[j], v[0], v[1], v[2], v[3], rd32(e + 0xAD4), rd32(e + 0xAA0), 10);
            who[k] = e; memcpy(was[k], v, sizeof v);
        }
    }
    {   /* (tests, reads only) SNC_BOTLOG=n: every racer every n fields - "bot: field racer char lap state x y z vx vy vz
           up.y fwd.x fwd.z steer throttle brake grounded section>target" (E:/snc_budget/bots/bench.py reads them) */
        static int bl = -1; if (bl < 0) { const char* e = getenv("SNC_BOTLOG"); bl = e ? (atoi(e) > 0 ? atoi(e) : 4) : 0; }
        if (bl && lv && lv == lv_seen && fld() % (u64)bl == 0)
            for (int k = 0; k < 8; k++) {
                const u32 e = rd32(lv + 616 + 4u * (u32)k);
                if (!okp(e + 0xB00) || rd32(e) != 0x802B05D0u) continue;
                const u32 kart = kart_of(e), rec = rd32(e + 0xC4);
                if (!kart || !okp(kart + 0x5C8)) continue;
                if (fld() % 600 < (u64)bl) fprintf(stderr, "botid: %d %08X%c", k, e, 10);
                fprintf(stderr, "bot: %llu %d %u %u %u %.1f %.1f %.1f %.1f %.1f %.1f %.2f %.2f %.2f %.2f %.2f %.2f %u %u>%u%c", (unsigned long long)fld(), k,
                        rd32(e + 0xA94), rd32(e + 0xAD4), rd32(e + 0xAA0), rdf(kart + 0x1F0), rdf(kart + 0x1F4), rdf(kart + 0x1F8),
                        rdf(kart + 0x210), rdf(kart + 0x214), rdf(kart + 0x218), rdf(kart + 0x74), rdf(kart + 0x80), rdf(kart + 0x88),
                        rdf(kart + 0x5BC), rdf(kart + 0x5C0), rdf(kart + 0x5C4), rd32(kart + 0x570) ? 1u : 0u, rec >> 24, rec & 0xFFu, 10);
            }
    }
    if (lv && lv == lv_seen && fld() == lv_at + 180) {
        for (int k = 0; k < 8; k++) {
            const u32 e = rd32(lv + 616 + 4u * (u32)k);
            if (!okp(e + 0xB00) || rd32(e) != 0x802B05D0u) continue;
            const u32 car = rd32(e + 0xABC), kart = okp(car + 0x118) ? rd32(car + 0x114) : 0;
            if (!okp(kart + 0x200)) continue;
            fprintf(stderr, "qr: racer %d (id %u, character %u, human %u): kart at %.2f %.2f %.2f%c", k, rd32(e + 0xA90), rd32(e + 0xA94),
                    rd32(e + 0xAA8), rdf(kart + 0x1F0), rdf(kart + 0x1F4), rdf(kart + 0x1F8), 10);
        }
    }
}

/* the human player's racer in the race level, and its kart (racer +0xABC car, car +0x114 kart) */
static u32 player_racer(u32 lv) {
    for (int k = 0; k < 8; k++) {
        const u32 e = rd32(lv + 616 + 4u * (u32)k);
        if (okp(e + 0xB00) && rd32(e) == 0x802B05D0u && rd32(e + 0xAA8) == 1) return e;
    }
    return 0;
}
/* a race level loading (gfx_gl.c's Fast Loading pacing, user 2026-12-08: "Fast loading doesn't take advantage of
   unlocked framerate"): the level entity is there but the player's racer is not in it yet (the quick race measured
   that stretch at ~19 s of the game's time, field 182 -> ~1340) */
int quickrace_loading(void) {
    const u32 lv = first_of_class(LEVEL_CLASS);
    return lv && !player_racer(lv);
}
static u32 kart_of(u32 racer) {
    const u32 car = racer ? rd32(racer + 0xABC) : 0;
    const u32 k = okp(car + 0x118) ? rd32(car + 0x114) : 0;
    return okp(k + 0x220) ? k : 0;
}
/* SNC_TESTSTART=x,y,z (the editor's "Test from here"; tests): when the player's racer gets its go (status +0xAA0 0 ->
   non-zero), its kart is put there - the body matrix origin +0x90 (as netmgr.c's start lock), heading kept, speeds
   (+0x210) zeroed. SNC_QRLOG then also reports every jump of the player's kart (a respawn) with where it went. */
static void test_start(u32 lv) {
    static int on = -1; static float at[3]; static u32 done_lv;
    if (on < 0) { const char* e = getenv("SNC_TESTSTART"); on = e && sscanf(e, "%f,%f,%f", &at[0], &at[1], &at[2]) == 3; }
    const u32 me = lv ? player_racer(lv) : 0, k = kart_of(me);
    if (g_log && k) {                                    /* (respawns: the kart moved more than 15 units in one field) */
        static u32 lk; static float last[3];
        float p[3] = {rdf(k + 0x90), rdf(k + 0x94), rdf(k + 0x98)};
        if (lk == k) {
            float dx = p[0] - last[0], dy = p[1] - last[1], dz = p[2] - last[2];
            if (dx * dx + dy * dy + dz * dz > 225.0f)
                fprintf(stderr, "qr: field %llu: player kart jumped %.1f %.1f %.1f -> %.1f %.1f %.1f%c", (unsigned long long)fld(),
                        last[0], last[1], last[2], p[0], p[1], p[2], 10);
        }
        lk = k; memcpy(last, p, sizeof p);
        static u32 go_lv;                                /* (when the player can drive: its racer's go) */
        if (go_lv != lv && rd32(me + 0xAA0) != 0) { go_lv = lv; fprintf(stderr, "qr: field %llu: the player's racer has its go (%.1f s after power-on at 60 fields a second)%c", (unsigned long long)fld(), fld() / 60.0, 10); }
    }
    if (on != 1 || !k || done_lv == lv || rd32(me + 0xAA0) == 0) return;
    done_lv = lv;
    for (int i = 0; i < 3; i++) { u32 u; memcpy(&u, &at[i], 4); wr32(k + 0x90 + 4u * (u32)i, u); wr32(k + 0x210 + 4u * (u32)i, 0); }
    fprintf(stderr, "qr: field %llu: test start - the player's kart put at %.1f %.1f %.1f%c", (unsigned long long)fld(), at[0], at[1], at[2], 10);
}

/* SNC_TESTREPORT=<file> (the editor's Test: its checks list's "test lap"): the player's racer's laps as JSON, written
   again when its lap counter (+0xAD4, 0 on the first lap) goes up or it finishes (+0xAA0 3): {"laps": n, "finished":
   0|1, "best_lap": s (+0xADC), "field": f}. A lap counts only when the racer passed every checkpoint in order (the
   game's own rule), so a finished lap proves the start, the checkpoints and the finish line work. */
static void test_report(u32 lv) {
    static int on = -1; static char file[512];
    if (on < 0) { const char* e = getenv("SNC_TESTREPORT"); on = e && *e; if (on) snprintf(file, sizeof file, "%s", e); }
    if (on != 1 || !lv) return;
    const u32 me = player_racer(lv);
    if (!me) return;
    static u32 last_me, last_lap, last_fin;
    const u32 lap = rd32(me + 0xAD4), fin = rd32(me + 0xAA0) >= 3;
    if (me != last_me) { last_me = me; last_lap = lap; last_fin = fin; return; }   /* (a new race: from its lap) */
    if (lap <= last_lap && fin == last_fin) return;
    if (lap > 32) return;                                /* (not a lap count: the racer going away) */
    last_lap = lap; last_fin = fin;
    FILE* f = fopen(file, "w");
    if (!f) return;
    fprintf(f, "{\"laps\": %u, \"finished\": %u, \"best_lap\": %.3f, \"field\": %llu}%c", fin ? rd32(me + 0xAD8) : lap, fin, rdf(me + 0xADC),
            (unsigned long long)fld(), 10);
    fclose(f);
    fprintf(stderr, "qr: field %llu: test report - %u lap%s done%s, best lap %.2f s%c", (unsigned long long)fld(), fin ? rd32(me + 0xAD8) : lap,
            (fin ? rd32(me + 0xAD8) : lap) == 1 ? "" : "s", fin ? " (finished)" : "", rdf(me + 0xADC), 10);
}

/* SNC_FASTSTART=1 (the level editor's Test, 2026-12-04): to the race as fast as the PC can. Measured on a test
   track (harness, 60 fields a second = full speed): the quick race asks for the level at field 182, the racers
   appear at field ~1340 (the level's loading: ~19 s) and get their go at field 2120 (35 s after power-on). While
   fast (from power-on until the player's racer is in the race level) nothing waits for real time: gfx_gl.c's
   pacing and vsync ask quickrace_fast() (the loading ran at ~330% of full speed unpaced, the boot and the logo
   movies faster). Then the race's intro (the flyover before the countdown) gets an A press every 20 fields, as a
   player skips it, until the countdown's racers get their go. SNC_QRSKIP=0: no presses (tests). */
static volatile int g_fast;
int quickrace_fast(void) { return g_fast > 0; }
/* SNC_ITEMLOG=1 (tests, after the go): the player's held item when it changes - racer +0x190 uses left, +0xAC4 the
   last action asked for (0x8004B2F0), the item slot ([+0x1BC] + 16 + 24 * 1: type, in use, flag, endless); the
   HUD's item icon object (EntityHUDPickup: +0x5C icon index, +0x94 the shown icon's button) and the thrown melee
   weapons (EntityMeleeProjectile). With SNC_PRESSGO (presses counted from the go) and a pack whose boxes force an
   item: Clobberin' Time's swings / throw and its icon (2026-12-04) */
static void item_log(u32 me) {
    static int on = -1; static u32 last[6];
    if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
    if (!on) return;
    const u32 t = rd32(me + 0x1BC), sl = t ? t + 16 + 24 : 0;
    const u32 v[6] = {rd32(me + 0x190), rd32(me + 0xAC4), sl ? rd32(sl) : 0, sl ? rd32(sl + 4) : 0, sl ? rd32(sl + 8) : 0, sl ? rd32(sl + 12) : 0};
    {   static u32 hl[2], mp;                        /* the HUD's item icon (EntityHUDPickup +0x5C, +0x94), melee weapons out */
        const u32 h = first_of_class(0x802B9D60u);
        if (h) for (int i = 0; i < 2; i++) { const u32 o = i ? 0x94 : 0x5C, w = rd32(h + o); if (w != hl[i]) { fprintf(stderr, "item: field %llu: hud icon %08X +%02X %08X -> %08X%c", (unsigned long long)fld(), h, o, hl[i], w, 10); hl[i] = w; } }
        u32 head = 0x802AEB40u + 112, n = rd32(head), k = 0;
        for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 64; g++, n = rd32(n)) k++;
        if (k != mp) { fprintf(stderr, "item: field %llu: %u melee weapon(s) out%c", (unsigned long long)fld(), k, 10); mp = k; } }
    if (!memcmp(v, last, sizeof v)) return;
    memcpy(last, v, sizeof v);
    fprintf(stderr, "item: field %llu: uses %u action %u | slot type %d in use %u flag %u endless %u%c", (unsigned long long)fld(), v[0], v[1], (int)v[2], v[3], v[4], v[5], 10);
}
static void fast_start(u32 lv) {
    static int on = -1, skip = 1, to_go = 0, in = 0;
    static u32 skip_lv; static u64 next, t0;
    if (on < 0) {
        /* SNC_FASTSTART=2 (the editor's "Skip the countdown", 2026-12-09, user: "speed up the testing and loading the
           custom track from editor"): no waits until the player's GO - the flyover and the countdown (215 fields on
           a test track: 3.6 s at full speed) run unpaced too */
        const char* e = getenv("SNC_FASTSTART"); on = e && *e && strcmp(e, "0") != 0; g_fast = on; to_go = on && !strcmp(e, "2");
        const char* s = getenv("SNC_QRSKIP"); skip = !(s && !strcmp(s, "0"));
        if (on) fprintf(stderr, "qr: fast start: no waits until the %s%c", to_go ? "go" : "race", 10);
    }
    if (on != 1) return;
    const u32 me = lv ? player_racer(lv) : 0;
    if (!me) return;
    if (!in) { in = 1; t0 = fld(); if (!to_go || !skip) g_fast = 0; fprintf(stderr, "qr: field %llu: %s (the racers are in)%c", (unsigned long long)fld(), g_fast ? "still fast until the go" : "fast start over", 10); }
    if (skip_lv == lv) { item_log(me); return; }
    if (!skip) return;
    if (rd32(me + 0xAA0) != 0) {                         /* (its go: no more presses for this level) */
        skip_lv = lv;
        g_fast = 0;
        fprintf(stderr, "qr: field %llu: go %llu fields after the racers came in%c", (unsigned long long)fld(), (unsigned long long)(fld() - t0), 10);
        /* SNC_PRESSGO=script (tests): input.c's press script, its fields counted from the go */
        const char* pg = getenv("SNC_PRESSGO");
        if (pg && *pg) { void input_script_set(const char* s, unsigned long long base); input_script_set(pg, fld()); }
        return;
    }
    if (fld() >= next) { void input_script_set(const char* s, unsigned long long base); input_script_set("2:A:4", fld()); next = fld() + 20; }
}

/* the boot screens (as ui.c boot_skip): to the end of their fade out */
static void skip_boot_screens(void) {
    const u32 hs = first_of_class(0x802ADBA0u), lic = hs ? 0 : first_of_class(0x802AE820u);
    if (!hs && !lic) return;
    const u32 e = hs ? hs : lic, base = hs ? 0x802F4550u : 0x802F5720u, st = rd32(e + 0x54);
    if (st != base && st != base + 0xC) return;
    wr32(e + 0x54, base + 0x18);
    wr32(e + 0x60, 0);
    if (g_log) fprintf(stderr, "qr: field %llu: %s skipped%c", (unsigned long long)fld(), hs ? "Health and Safety" : "the legal screen", 10);
}

void quickrace_tick(void) {
    if (g_log < 0) g_log = getenv("SNC_QRLOG") != NULL;
    /* SNC_CUPTEST=<level> (tests: the podium on a pack track, user 2026-12-14 "it needs to be an actual cup to have a
       podium" / "copying the track 3 times and making it a cup"): the first cup's three races (level list entries 0-2:
       Swamp, Forest, Haunted Woods) all point at that level's descriptor - its name in the menus, its files when they
       load. Checked every field (the list is written again if the game rebuilds it). */
    static int cup = -1, cup_k = -1; static char cup_l[64];
    if (cup < 0) { const char* e = getenv("SNC_CUPTEST"); cup = e && *e; if (cup) snprintf(cup_l, sizeof cup_l, "%s", e); }
    if (cup) {
        const u32 list = rd32(LEVEL_LIST), cnt = rd32(LEVEL_COUNT);
        if (cup_k < 0 && okp(list) && cnt > 3 && cnt < 256) {
            cup_k = level_by_name(cup_l);
            if (cup_k < 3) { fprintf(stderr, "qr: SNC_CUPTEST: level %s not found in the list (or one of the first cup's)%c", cup_l, 10); cup = 0; cup_k = -1; }
        }
        if (cup_k >= 3 && okp(list) && (u32)cup_k < cnt) {
            const u32 d = rd32(list + 4u * (u32)cup_k);
            if (okp(d) && (rd32(list) != d || rd32(list + 4) != d || rd32(list + 8) != d)) {
                for (u32 i = 0; i < 3; i++) wr32(list + 4 * i, d);
                fprintf(stderr, "qr: field %llu: SNC_CUPTEST: the first cup's 3 races are %s (level %d)%c", (unsigned long long)fld(), cup_l, cup_k, 10);
            }
        }
    }
    static int state = -1;                               /* -1 unread, 0 off, 1 waiting for the menus, 2 done */
    static char lvl[64]; static int mode = 2, chr = 0; static u64 menus_at;
    if (state < 0) {
        state = 0;
        const char* e = getenv("SNC_QUICKRACE");
        if (e && *e) {
            char buf[160]; snprintf(buf, sizeof buf, "%s", e);
            int n = 0;
            for (char* t = strtok(buf, ","); t; t = strtok(NULL, ","), n++) {
                if (n == 0) snprintf(lvl, sizeof lvl, "%s", t);
                else if (!strcasecmp(t, "tt")) mode = 3;
                else if (!strcasecmp(t, "race")) mode = 2;
                else if (!strncasecmp(t, "char=", 5)) chr = atoi(t + 5);
                else if (!strncasecmp(t, "mode=", 5)) mode = atoi(t + 5);   /* (tests: another game type, game database +0x10) */
            }
            state = 1;
            fprintf(stderr, "qr: quick race to %s (%s, character %d)%c", lvl, mode == 3 ? "time trial" : "quick race", chr, 10);
        }
    }
    static int ts = -1; if (ts < 0) ts = getenv("SNC_TESTSTART") != NULL;
    static int tr = -1; if (tr < 0) tr = getenv("SNC_TESTREPORT") != NULL;
    if (!state && !g_log && !ts && !tr) return;         /* (not asked for: nothing per field) */
    if (state) fast_start(first_of_class(LEVEL_CLASS));
    const u32 gc = first_of_class(GC_CLASS);
    if (g_log) qr_log(gc);
    if (g_log || ts) test_start(first_of_class(LEVEL_CLASS));
    if (tr) test_report(first_of_class(LEVEL_CLASS));
    /* after the request: the track index is held until the race level exists (the front end writes its own
       selection there while it closes, as netmgr.c's SNC_FORCELEVEL found) */
    static int hold_level = -1; static u64 hold_until;
    if (state == 2 && hold_level >= 0) {
        if (first_of_class(LEVEL_CLASS) || vi_time60() > hold_until) {
            if (g_log) fprintf(stderr, "qr: field %llu: level index %u when the race level appeared%c", (unsigned long long)fld(), rd32(GAMEDB + 0x14), 10);
            hold_level = -1;
        } else if (rd32(GAMEDB + 0x14) != (u32)hold_level) {
            if (g_log) fprintf(stderr, "qr: field %llu: level index %u put back to %d%c", (unsigned long long)fld(), rd32(GAMEDB + 0x14), hold_level, 10);
            wr32(GAMEDB + 0x14, (u32)hold_level);
        }
    }
    if (state != 1) return;
    skip_boot_screens();
    if (!gc || !okp(gc + 120)) return;
    /* the logo movies (server state 0x802F38C8 until the menus): an A press every 12 fields skips them, as a player
       does (input.c's script: these presses replace any SNC_PRESS script) */
    if (rd32(gc + 100) == 0x802F38C8u) {
        static u64 next;
        if (fld() >= next) { void input_script_set(const char* s, unsigned long long base); input_script_set("2:A:4", fld()); next = fld() + 12; }
        return;
    }
    if (rd32(gc + 100) != GC_SERVER_MENUS || rd32(gc + 84) != 9) { menus_at = 0; return; }
    if (!menus_at) { menus_at = fld(); return; }
    if (fld() < menus_at + 10) return;                   /* (a moment of menus: the front end has loaded) */
    char* end = NULL;
    long li = strtol(lvl, &end, 0);
    int level = end && !*end ? (int)li : level_by_name(lvl);
    const u32 cnt = rd32(LEVEL_COUNT);
    if (level < 0 || (u32)level >= cnt) {
        fprintf(stderr, "qr: no level '%s' (%u levels): staying in the menus%c", lvl, cnt, 10);
        state = 2; return;
    }
    if (chr < 0 || (u32)chr >= g_reg.chars) chr = 0;
    wr32(GAMEDB + 0x04, 0);
    wr32(GAMEDB + 0x10, (u32)mode);
    wr32(GAMEDB + 0x14, (u32)level);
    wr8(GAMEDB + 0x26, (u8)chr);
    const char* bots = getenv("SNC_QRBOTS");              /* (tests) "12,1,2,3,4": the computer racers' characters (five or more; the rest count as taken) */
    for (u32 t = 0; t < g_reg.chars; t++) {
        bool in = !bots;
        for (const char* p = bots; p && *p && !in; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) in = (u32)atoi(p) == t;
        wr32(g_reg.taken_flags + 4 * t, t == (u32)chr || !in);
    }
    wr32(gc + 124, (u32)level);                          /* the race state's level (see the top) */
    wr32(gc + 84, 10);
    state = 2;
    hold_level = level; hold_until = vi_time60() + 1200;
    fprintf(stderr, "qr: field %llu: starting %s on level %d (%s), character %d%c", (unsigned long long)fld(),
            mode == 3 ? "a time trial" : "a quick race", level, lvl, chr, 10);
}
