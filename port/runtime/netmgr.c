/* The game's own NETWORK MANAGER, filled in by the port (online rework, 2026-11-24; PC_PORT_PLAN 7.12).

   The GameCube main.dol still holds the PSP version's networked game: game database 0x803B2C80 +12 = multi mode
   (5 = SERVER / host, 6 = CLIENT), byte +34 = number of networked players; EntityNetworkServer / EntityNetworkClient /
   NetworkCharacterProfileSync; in mode 5 / 6 a race has ONE full-screen view (0x800283E0 returns 1) given to the
   racer whose number is "my player number" (0x80027D6C), the single-player HUD, and the other humans as karts with
   no view. Only the low-level manager (PSP 0x7E000-0x81000, sceNetAdhoc) is stubbed on the GameCube: functions
   0x8006C2E4..0x8006D16C return 0 or nothing. The functions that only read the manager's tables / flags are real.

   Manager state in guest RAM (r13 = 0x803F58A0): my player number 0x803ED964 (-1 offline), connected players mask
   0x803ED94C, START flag 0x803ED93C (cleared by 0x8006D158, read by 0x8006D164); checkpoint tables
   READY 0x8034E010[i] (host: bit k = player k reached checkpoint i; 0x8006D0A0 = all connected bits set),
   GO 0x8034E02C[i] (client: the host said go for checkpoint i; read by 0x8006D100) and SENT 0x8034E038[i] (client:
   ready sent); i = 0..2 (0x8006C2E4, the manager's start, clears all three).

   Stubs taken over here (hooks, trial/dolrecomp_hooks*.txt), with their PSP originals (psp_re/BOOT.BIN):
     0x8006C3A4 ()            online?                 1 in a host / client session (PSP 0x7E68C)
     0x8006CCE8 ()            client?                 1 on a client
     0x8006D098 (i)  host     GO(i)                   READY[i] = my bit, "go i" to the clients (PSP 0x80300, msg 7)
     0x8006D09C (i)  host     STOP(i)                 READY[i] = 0, "stop i" to the clients (PSP 0x803BC, msg 8)
     0x8006D14C (i)  client   READY(i)                once until the next stop: "ready i" to the host (PSP 0x80504, msg 9)
     0x8006D150 ()   host     session settings        game type / track / count / mask to the clients (PSP 0x805BC, msg 1)
     0x8006D154 ()   host     START                   the clients' START flag (PSP 0x8076C, msg 6)
     0x8006D08C (char)        character cycled        (PSP msg 10) applied by 0x8006CE98(player, char) on every PC
     0x8006D090 (char)        character selected      (PSP msg 11) applied by 0x8006CF04(player, char)
     0x8006D094 (player, char) character deselected   (PSP msg 12) applied by 0x8006CF70(player, char)
                              (NetworkCharacterProfileSync 0x8003B79C / B800 / B8BC; one shared select screen with
                              every player's panel, each PC drives its own: 0x8003B578 gives pad 0 to my panel only;
                              a player's pick goes to the host, the host applies it and relays it to everyone)
   Received (net.c port message 0xE0 in the game's replication stream; netmgr_receive): go / stop set GO[i], ready
   sets READY[i] bit k, settings write the game database, start sets the START flag, a character pick runs
   its handler in the game's flow.

   THE RACE START (the level's states, level +272, 12-byte records {enter, update, exit}): S0b 0x8002C358 / 0x8002C3D8
   (checkpoint 0 + settings + START), S1 0x8002C7C0 / 0x8002CBA8 (checkpoint 1), S2 0x8002CD08 / 0x8002D678 (fires
   "start race", event 27: server only, the host sets the race up), S4 0x8002D738 (host: the level's input 5 to the
   clients, "go 2") / 0x8002D78C, S5 0x8002D810 / 0x8002D83C (client: "ready 2"). The host waits for every player's
   "ready 2" before the countdown, so the slowest PC holds the start for everyone (user, 2026-11-24).

   Nothing here acts unless the game is in mode 5 or 6 inside a host / client session (net.c SNC_NETMGR=1).
   Test switches: SNC_NETMGR_LOG=1 prints every taken-over call and every message; SNC_NETMGR_DROPLOG=1 the
   server-only events a client drops. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL3/SDL.h>

#define GAMEDB 0x803B2C80u
#define MY_NUMBER 0x803ED964u
#define CONN_MASK 0x803ED94Cu
#define START_FLAG 0x803ED93Cu
#define T_READY 0x8034E010u
#define T_GO 0x8034E02Cu
#define T_SENT 0x8034E038u
#define NCHK 3
#define SCRATCH 0x83FD0000u                      /* registry RAM (net.c ENT_BUF is 0x83FE0000) */
#define CALL_RET 0x80000114u                     /* a chain of guest calls (machine.c -> netmgr_call_ret) */

enum { M_SETTINGS = 1, M_START = 6, M_GO = 7, M_STOP = 8, M_READY = 9, M_CTL = 0x20 };

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u8 r8(u32 a) { return g_m.cpu->ram[a - 0x80000000u]; }
static void w8(u32 a, u8 v) { g_m.cpu->ram[a - 0x80000000u] = v; }
static int g_log = -1;
static int mode(void) { return (int)r32(GAMEDB + 12); }
static u32 first_of(u32 cls);
/* the game is out of a race: no race level loaded (level(): the entity of class 0x802AE500 with a valid state). (The
   game controller's +84 is only run on the host, and its client state machine +116 also reads "race" on a host in
   its lobby: the LAN / Online box lost its text and its Yes - user's test of N, 2026-11-25.) */
static u32 level(void);
static bool in_menus(void) { return level() == 0; }
static void back_allowed(bool on);
static void pickup_tick(void);
static void boost_tick(void);
static void spin_tick(void);
static void break_tick(void);
static void enemy_send_tick(void); static void item_tick(void); static void throw_tick(void); static void mine_tick(void); static void enemy_smooth_tick(void); static void rate_tick(void); int net_rate(void); static bool kart_pos(u32 racer, float* p); static float kart_speed(u32 racer);
static u32 racer_of_player(int q);
static bool g_cs_on;                             /* a player: its character select is open (its sync started) */
static bool g_my_picked, g_cs_back;              /* (a player: its own character picked; its own Back - back in) */
static int my_number(void) { return (int)r32(MY_NUMBER); }

int net_mgr_me(void);                           /* net.c: this PC's player in a host / client session, else -1 */
void net_mgr_send(const u8* b, int n);          /* net.c: a manager message to the host / to every client */
static bool active(void) { int m = mode(); return (m == 5 || m == 6) && net_mgr_me() >= 0; }
/* (tests) SNC_SNDPLAY=1: the sounds played - number, the entity it comes from (a racer: its player id), the bank */
void snc_sndplay_log(CPUState* c) {
    static int on = -1; if (on < 0) on = getenv("SNC_SNDPLAY") != NULL;
    if (!on) return;
    u32 e = (u32)c->gpr[4];
    int id = e >= 0x80000000u && e < SNC_GRAM_END && r32(e) == 0x802B05D0u ? (int)r32(e + 0xA90) : -9;
    fprintf(stderr, "sndplay: field %llu sound %d from %08X (class %08X, racer id %d) bank %08X lr %08X%c", (unsigned long long)vi_time60(),
            (int)c->gpr[3], e, e >= 0x80000000u && e < SNC_GRAM_END ? r32(e) : 0, id, (u32)c->gpr[5], (u32)c->lr, 10);
    if (getenv("SNC_SNDCHAIN")) {                    /* (tests) + the callers: the stack's return addresses */
        u32 sp = (u32)c->gpr[1]; fprintf(stderr, "sndplay:   chain");
        for (int d = 0; d < 8 && sp >= 0x80000000u && sp < SNC_GRAM_END - 8; d++) { u32 nx = r32(sp); if (nx <= sp || nx >= SNC_GRAM_END - 8) break; fprintf(stderr, " %08X", r32(nx + 4)); sp = nx; }
        fprintf(stderr, "%c", 10);
    }
}
void snc_sndscript_log(CPUState* c, int k) {
    static int on = -1; if (on < 0) on = getenv("SNC_SNDPLAY") != NULL;
    if (!on) return;
    u32 inst = (u32)c->gpr[4], own = inst >= 0x80000000u && inst < SNC_GRAM_END ? r32(inst + 4) : 0;
    fprintf(stderr, "sndscript: field %llu: kind %d profile %08X instance %08X (owner id %08X) index %u lr %08X%c", (unsigned long long)vi_time60(), k,
            (u32)c->gpr[3], inst, own, (u32)c->gpr[5], (u32)c->lr, 10);
}
void snc_sndprof_log(CPUState* c, int k) {
    static int on = -1; if (on < 0) on = getenv("SNC_SNDPLAY") != NULL;
    if (!on) return;
    u32 obj = (u32)c->gpr[30] - 408u, own = r32(obj + 24);
    own = own >= 0x80000000u + 12u && own < SNC_GRAM_END ? own - 12u : 0;
    int id = own && r32(own) == 0x802B05D0u ? (int)r32(own + 0xA90) : -9;
    fprintf(stderr, "sndprof: field %llu: object %08X (class %08X, key %u) owner %08X (racer id %d): %s %08X%c", (unsigned long long)vi_time60(),
            obj, r32(obj), r32(obj + 432), own, id, k ? "instance" : "profile", (u32)c->gpr[3], 10);
}
/* registry_patches.py 0x80028C54: the slot put on grid spot p (0..n-1, in order): each slot once */
static bool lg(void);
u32 snc_grid_slot(u32 slot, u32 p, u32 n) {
    static u32 used;
    if (p == 0) used = 0;
    if (n > 32) return slot;
    if (slot < n && !(used & (1u << slot))) { used |= 1u << slot; return slot; }
    for (u32 s = 0; s < n; s++) if (!(used & (1u << s))) {
        if (lg()) fprintf(stderr, "netmgr: grid spot %u: slot %u came again - slot %u put there%c", p, slot, s, 10);
        used |= 1u << s; return s;
    }
    return slot;
}
/* registry_patches.py 0x80028BC4 / 0x80028CE8: slot `slot`'s grid position (racer r): each position once (the loop goes
   by slot from 0; a slot without a racer is skipped before this) */
u32 snc_grid_pos(u32 pos, u32 slot, u32 n, u32 r) {
    static u32 used, last_slot = 99;
    if (slot <= last_slot) used = 0;
    last_slot = slot;
    u32 out = pos;
    if (n <= 32 && (pos >= n || (used & (1u << pos))))
        for (u32 s = 0; s < n; s++) if (!(used & (1u << s))) { out = s; break; }
    if (out < 32) used |= 1u << out;
    if (lg() || getenv("SNC_GRIDLOG"))
        fprintf(stderr, "netmgr: grid: slot %u racer %08X (id %d) position %u%s%c", slot, r, r >= 0x80000000u && r < SNC_GRAM_END ? (int)r32(r + 0xA90) : -9,
                out, out != pos ? " (came again: was that)" : "", 10);
    return out;
}
/* registry_patches.py 0x80093D18 (object r3, type r4): the type's loaded sound set (g_reg.char_sounds[type]) is one
   per type; its kind (0x800484D4 online: the racer is this PC's own) picks the set loaded. Online the slot holds the
   set of the kind asked for - the other kind's kept aside and swapped in when asked (none yet: the game loads it) */
#include "registry.h"
void snc_char_sound_kind(CPUState* c) {
    static u32 alt[64][2]; static int cur[64]; static bool init;
    if (!init) { init = true; for (int i = 0; i < 64; i++) cur[i] = -1; }
    u32 k = (u32)c->gpr[4];
    if (k >= 64 || !active()) return;
    u32 slot = g_reg.char_sounds + 4u * k, have = r32(slot);
    if (!have) { alt[k][0] = alt[k][1] = 0; cur[k] = -1; }        /* (nothing loaded: a new level - the kept ones are gone too) */
    u32 obj = (u32)c->gpr[3], own = obj >= 0x80000000u && obj < SNC_GRAM_END ? r32(obj + 24) : 0;
    own = own >= 0x80000000u + 12u && own < SNC_GRAM_END ? own - 12u : 0;
    if (!own || r32(own) != 0x802B05D0u) return;                    /* (not a racer's: as the game does) */
    int v = r32(own + 2728) ? 1 : 0;                                /* (as 0x800484D4 with its patch: a human racer) */
    if (!have) { cur[k] = v; return; }                              /* (loaded now, of this kind) */
    if (cur[k] < 0) { cur[k] = v; return; }
    if (cur[k] == v) return;
    alt[k][cur[k]] = have;
    w32(slot, alt[k][v]);
    if (lg()) fprintf(stderr, "netmgr: character %u's sound set for %s racers %s%c", k, v ? "own" : "other", alt[k][v] ? "swapped in" : "to be loaded", 10);
    cur[k] = v;
}
/* ui.c: the race HUD's racer icons (the position list, level +528 -> +160 +368: count +380, icon k's button +236 + 4k,
   its centre at +128 / +132 in menu units; icon k is the k-th racer of the level's list +616) - where each is and
   the hat its racer wears (hats.c), its depth (+0x88: the lower one in front - the better place); the count, 0 out
   of a race */
static float rfl(u32 a);
/* THE ICONS AFTER THE FINISH (2026-12-29, user: "Hat icon doesn't follow in result screen. it often also gets left somewhere on
   the screen when it is meant to be unloaded"): the race icons were taken as shown for as long as the level was there (now:
   Button2D +0x128, on screen), and the later screens' icons had no hats. Those are: a racer's "1st 02:10.21" line (its HUD
   at racer +0xA54, class 0x802B9A40, the icon +0x244) and the result rows (level +492, class 0x802AD240: rows of 0x14 from
   +0x80, the icon second; +0x100 the finishing order: count +1, entries of 16 at +0x10, one per racer in the level's order,
   byte 3 its place). Each slides with its own animation (+0x19C, as the race's icons). -> how many, xy the middles */
static bool icon_at(u32 w, float* xy) {
    if (w < 0x80000000u || w >= SNC_GRAM_END || r32(w) != 0x802BA3A0u || r32(w + 0x128) != 1) return false;
    xy[0] = rfl(w + 128); xy[1] = rfl(w + 132);
    const u32 an = r32(w + 412);
    if (an >= 0x80000000u && an < SNC_GRAM_END) { xy[0] += rfl(an + 0x38); xy[1] += rfl(an + 0x3C); }
    return true;
}
static u32 results_screen(void) {
    const u32 lv = level(), s = lv ? r32(lv + 492) : 0;
    return s >= 0x80000000u && s < SNC_GRAM_END && r32(s) == 0x802AD240u ? s : 0;
}
bool netmgr_results_up(void) {                          /* (gx.c: the first row is on screen) */
    const u32 s = results_screen(); float p[2];
    return s && icon_at(r32(s + 0x84), p);
}
int netmgr_result_icons(float* xy, int* hat, int max) {
    const u32 lv = level();
    int n = 0;
    int hats_for_racer(int id, bool human);
    if (!lv) return 0;
    for (u32 j = 0; j < 8 && n < max; j++) {
        const u32 r = r32(lv + 616 + 4 * j);
        if (r < 0x80000000u || r >= SNC_GRAM_END || r32(r) != 0x802B05D0u || r32(r + 0xAA8) != 1) continue;
        if (net_mgr_me() >= 0 && (int)r32(r + 0xA90) != my_number()) continue;       /* (online: this PC's player's) */
        const u32 h = r32(r + 0xA54);
        if (h < 0x80000000u || h >= SNC_GRAM_END || r32(h) != 0x802B9A40u) continue;
        const int ht = hats_for_racer((int)r32(r + 0xA90), true);
        if (ht > 0 && icon_at(r32(h + 0x244), xy + 2 * n)) hat[n++] = ht;
    }
    const u32 s = results_screen(), o = s ? r32(s + 0x100) : 0;
    const u32 t = o >= 0x80000000u && o < SNC_GRAM_END ? r32(o + 0x10) : 0;
    if (t < 0x80000000u || t >= SNC_GRAM_END) return n;
    const u32 cnt = (r32(o) >> 16) & 0xFF;
    for (u32 k = 0; k < 6 && n < max; k++) {
        float p[2];
        if (!icon_at(r32(s + 0x84 + 0x14 * k), p)) continue;
        for (u32 j = 0; j < cnt && j < 8; j++) {
            if ((r32(t + 16 * j) & 0xFF) != k) continue;
            const u32 r = r32(lv + 616 + 4 * j);
            if (r >= 0x80000000u && r < SNC_GRAM_END && r32(r) == 0x802B05D0u) {
                const int ht = hats_for_racer((int)r32(r + 0xA90), r32(r + 0xAA8) == 1);
                if (ht > 0) { xy[2 * n] = p[0]; xy[2 * n + 1] = p[1]; hat[n++] = ht; }
            }
            break;
        }
    }
    return n;
}
int netmgr_hud_icons(float* xy, int* hat, float* depth, int max) {
    u32 lv = level();
    if (!lv) return 0;
    u32 L = r32(lv + 528);
    if (L < 0x80000000u || L >= SNC_GRAM_END || r32(L) != 0x802B9BD0u) return 0;
    u32 cnt = r32(L + 380);
    int n = 0, k = 0;
    float place[8], row[8]; bool slid[8] = {false};
    int hats_for_racer(int id, bool human);
    for (u32 j = 0; j < 8 && n < max && (u32)k < cnt; j++) {
        u32 r = r32(lv + 616 + 4 * j);
        if (r < 0x80000000u || r >= SNC_GRAM_END) continue;
        u32 w = r32(L + 236 + 4u * (u32)k);
        k++;
        if (w < 0x80000000u || w >= SNC_GRAM_END || r32(w) != 0x802BA3A0u) continue;
        if (r32(w + 0x128) != 1) continue;                          /* (not on screen: after the finish) */
        if (net_mgr_me() < 0 && r32(r + 0xAA0) == 0) continue;      /* (before the go the icons are not on screen: the flyover, the countdown) */
        xy[2 * n] = rfl(w + 128); xy[2 * n + 1] = row[n] = rfl(w + 132); place[n] = rfl(w + 0x88);
        {   u32 an = r32(w + 412);                                  /* (its slide: the offset from its row, as drawn) */
            if (an >= 0x80000000u && an < SNC_GRAM_END) { xy[2 * n] += rfl(an + 0x38); xy[2 * n + 1] += rfl(an + 0x3C); slid[n] = true; } }
        hat[n] = r32(r) == 0x802B05D0u ? hats_for_racer((int)r32(r + 0xA90), r32(r + 0xAA8) == 1) : 0;
        {   static int on = -1; if (on < 0) on = getenv("SNC_ICONPROBE") != NULL;
            static u64 nlog; if (on && (vi_time60() % 120) == 0 && nlog++ < 400) {
                float f88; u32 v88 = r32(w + 0x88); memcpy(&f88, &v88, 4);
                fprintf(stderr, "iconlog: field %llu icon %d racer %08X id %u char-pic %u: widget %08X at %.1f %.1f +88 %.1f hat %d%c", (unsigned long long)vi_time60(),
                        k - 1, r, r32(r + 0xA90), r32(L + 284 + 4u * (u32)(k - 1)), w, xy[2 * n], xy[2 * n + 1], f88, hat[n], 10); } }
        n++;
    }
    /* (the icons' rows are fixed - +132 by slot - and each one slides to the row of its place, +0x88 the lowest value
       the first row, by its animation object (Button2D +412): its matrix's position +0x38 / +0x3C, the offset from the
       row - read as it is drawn, so a hat follows the slide; the place's row only for an icon that has not moved yet) */
    if (n > 1) {
        float top = 1e9f, step = 0, vmin = 1e9f;
        for (int i = 0; i < n; i++) if (row[i] < top) top = row[i];
        float y2 = 1e9f; for (int i = 0; i < n; i++) if (row[i] > top + 1.0f && row[i] < y2) y2 = row[i];
        step = y2 < 1e8f ? y2 - top : 0;
        for (int i = 0; i < n; i++) if (place[i] < vmin) vmin = place[i];
        if (step > 0) for (int i = 0; i < n; i++) if (!slid[i]) xy[2 * i + 1] = top + (place[i] - vmin) * step;
    }
    {   /* (tests) SNC_SLIDESHOT: a frame saved halfway through a slide (at most 12) */
        static int on = -1, shots; static u64 last; if (on < 0) on = getenv("SNC_SLIDESHOT") != NULL;
        extern volatile int g_gfx_dump_force;
        if (on && shots < 12 && n > 1 && vi_time60() > last + 30) for (int i = 0; i < n; i++) {
            float d = xy[2 * i + 1] - row[i], step = 38.25f, fr = d / step - floorf(d / step);
            if (slid[i] && fr > 0.4f && fr < 0.6f) { g_gfx_dump_force = 1; shots++; last = vi_time60();
                fprintf(stderr, "slideshot: field %llu icon %d at %.1f (row %.1f)%c", (unsigned long long)vi_time60(), i, xy[2 * i + 1], row[i], 10); break; }
        }
    }
    if (depth) for (int i = 0; i < n; i++) depth[i] = place[i];
    return n;
}
/* (tests) SNC_ICONPROBE=n (every n fields): the race HUD's position list (level +528): its icon widgets (0..0x200) and
   each one's animation object (+412, 0..0x200) - the words that changed since the last look (a full look first) */
void netmgr_icon_probe(void) {
    static int on = -1, per; if (on < 0) { const char* e = getenv("SNC_ICONPROBE"); on = e != NULL; per = e ? atoi(e) : 0; if (per <= 0) per = 1; }
    static u64 n, lines; static u32 prev_w[8][128], prev_a[8][128], prev_wp[8], prev_ap[8];
    if (!on || ++n % (u64)per || !level() || lines > 20000) return;
    u32 lv = level(), L = r32(lv + 528);
    if (L < 0x80000000u || L >= SNC_GRAM_END || r32(L) != 0x802B9BD0u) return;
    u32 cnt = r32(L + 380);
    for (u32 k = 0; k < cnt && k < 8; k++) {
        u32 w = r32(L + 236 + 4 * k);
        if (w < 0x80000000u || w >= SNC_GRAM_END) continue;
        u32 an = r32(w + 412);
        bool full = prev_wp[k] != w || prev_ap[k] != an, head = false;
        for (int part = 0; part < 2; part++) {
            u32 base = part ? an : w;
            if (base < 0x80000000u || base >= SNC_GRAM_END - 0x200u) continue;
            u32* pv = part ? prev_a[k] : prev_w[k];
            for (u32 o = 0; o < 0x200; o += 4) {
                u32 v = r32(base + o);
                if (!full && v == pv[o / 4]) continue;
                if (!head) { fprintf(stderr, "iconprobe: field %llu slot %u widget %08X anim %08X%s:", (unsigned long long)vi_time60(), k, w, an, full ? " (all)" : ""); head = true; }
                float f; memcpy(&f, &v, 4);
                if (!full || v) { if ((v & 0x7F800000u) && f > -1e5f && f < 1e5f) fprintf(stderr, " %c%X=%.3f", part ? 'a' : 'w', o, f); else fprintf(stderr, " %c%X=%08X", part ? 'a' : 'w', o, v); }
                pv[o / 4] = v;
            }
        }
        prev_wp[k] = w; prev_ap[k] = an;
        if (head) { fprintf(stderr, "%c", 10); lines++; }
    }
}
/* registry_patches.py 0x8004DA98: the host's grid placing a racer (from the grid code only): a remote player's racer's
   spot - its matrix: right, up, at, position (RwMatrix, 64 bytes) - goes to that player (M_SPOT 0x2D: player, x, y,
   z, the 9 axis values); the player's PC holds its kart there (start_lock_tick) */
static bool g_spot_have; static float g_spot[12];
static void send(u8 kind, u8 i, const u32* w, int nw);
void snc_grid_spot(CPUState* c) {
    u32 lr = (u32)c->lr;
    if (lr != 0x80028BDCu && lr != 0x80028C8Cu && lr != 0x80028D00u) return;
    if (!active() || mode() != 5) return;
    u32 r = (u32)c->gpr[3], m = (u32)c->gpr[4];
    if (r < 0x80000000u || r >= SNC_GRAM_END || r32(r) != 0x802B05D0u || m < 0x80000000u || m >= SNC_GRAM_END) return;
    int id = (int)r32(r + 0xA90);
    if (r32(r + 0xAA8) != 1 || id == my_number() || id < 0 || id > 7) return;
    u32 w[13]; w[0] = (u32)id;
    w[1] = r32(m + 48); w[2] = r32(m + 52); w[3] = r32(m + 56);
    for (int row = 0; row < 3; row++) for (int k = 0; k < 3; k++) w[4 + 3 * row + k] = r32(m + 16u * (u32)row + 4u * (u32)k);
    send(0x2D, 0, w, 13);
    if (lg()) { float x, z; memcpy(&x, &w[1], 4); memcpy(&z, &w[3], 4); fprintf(stderr, "netmgr: host: player %d's start spot %.1f %.1f sent%c", id + 1, x, z, 10); }
}
static void spot_from(const u32* w) {
    for (int i = 0; i < 12; i++) memcpy(&g_spot[i], &w[1 + i], 4);
    g_spot_have = true;
    if (lg()) fprintf(stderr, "netmgr: client: my start spot %.1f %.1f from the host%c", g_spot[0], g_spot[2], 10);
}
/* registry_patches.py 0x8003BA9C: a host / client session - a picked character is not taken for the others */
int snc_online_dupes(void) { return active() ? 1 : 0; }
static bool lg(void) { if (g_log < 0) { const char* e = getenv("SNC_NETMGR_LOG"); g_log = e && *e == '1'; } return g_log; }

static void send(u8 kind, u8 i, const u32* w, int nw) {
    u8 b[64];
    b[0] = kind; b[1] = i;
    for (int k = 0; k < nw; k++) memcpy(b + 2 + 4 * k, &w[k], 4);
    net_mgr_send(b, 2 + 4 * nw);
}
/* ui.c: this PC's player's hat, to the others (M_HAT) */
void netmgr_send_hat(int hat) { if (!active()) return; u32 w[2] = {(u32)my_number(), (u32)hat}; send(0x2C, 0, w, 2); }
/* the stub's work handed to a guest function in the game's own flow: a tail call (same return address) */
static bool tail(CPUState* c, u32 fn, u32 r3, u32 r4) {
    c->gpr[3] = r3; c->gpr[4] = r4;
    c->pc = fn;
    return true;
}
static bool ret(CPUState* c, u32 v) { c->gpr[3] = v; c->pc = (u32)c->lr; return true; }

/* THE RACERS' TEXTURES ON A CLIENT. The server's race setup (level event 27 -> 0x80029344 -> 0x80029128 ->
   0x80028D24 per racer) loads each racer's character texture dictionary - 0x80072B00(dictionaries [0x80303F1C],
   "textures|Characters/<name>.tex"), names from the table 0x803281C8 - and makes the racer entity (0x801639E4). A
   client drops event 27 (server only), so its racers had no textures and were drawn white. A client's racer models
   are built early (they are on screen in the intro) and keep the textures they found then, so a client loads EVERY
   character's dictionary (0-11) at its first "ready" (checkpoint 0) - before the race is built, whatever the host
   picks for the computer karts - one call after another in the game's flow (pc = CALL_RET, machine.c calls
   netmgr_call_ret), then returns to the stub's caller.
   Tried and dropped (2026-11-24): loading the dictionaries when the host's racer list came (state S4, just before
   input 5) = still white (models already built); calling the whole of 0x80029128 at the client's event 27 =
   textures, but two extra karts and the client's own kart lost (it makes racer entities too); holding the client
   in S2 for the host's list = crashes. TODO: pack characters (>= 12, names in the registry). */
static u32 g_load[12], g_nload, g_iload, g_chain_ret;
static bool chars_start(CPUState* c) {
    g_nload = g_iload = 0;
    for (u32 k = 0; k < 12; k++) {
        u32 name = r32(0x803281C8u + 4 * k), s = SCRATCH + 128u * g_nload;
        if (name < 0x80000000u || name >= SNC_GRAM_END) continue;
        char buf[128];
        int m = snprintf(buf, sizeof buf, "textures|Characters/");
        for (u32 i = 0; i < 80 && r8(name + i); i++) buf[m++] = (char)r8(name + i);
        m += snprintf(buf + m, sizeof buf - (size_t)m, ".tex");
        memcpy(g_m.cpu->ram + (s - 0x80000000u), buf, (size_t)m + 1);
        g_load[g_nload++] = s;
    }
    if (lg()) fprintf(stderr, "netmgr: client: loading %u character texture sets\n", g_nload);
    if (!g_nload) return false;
    g_chain_ret = (u32)c->lr;
    c->gpr[3] = 0;
    c->pc = CALL_RET;
    return true;
}
/* machine.c: pc reached CALL_RET - the next dictionary, or back to the caller */
void netmgr_call_ret(CPUState* c) {
    if (g_iload < g_nload) {
        c->gpr[3] = r32(0x80303F1Cu); c->gpr[4] = g_load[g_iload++];
        c->lr = CALL_RET;
        c->pc = 0x80072B00u;
        return;
    }
    c->pc = g_chain_ret;
    c->lr = g_chain_ret;
}

bool netmgr_entity_hook(CPUState* c, u32 a);
bool netmgr_hook(CPUState* c, u32 a) {
    if (a == 0x8006C2E4) return netmgr_entity_hook(c, a);   /* the manager's start (the lobby) */
    if (!active()) return false;
    u32 r3 = (u32)c->gpr[3], r4 = (u32)c->gpr[4];
    bool host = mode() == 5;
    if (lg() && a != 0x8006C3A4 && a != 0x8006CCE8) fprintf(stderr, "netmgr: %s %08X(%d, %d)\n", host ? "host" : "client", a, (int)r3, (int)r4);
    switch (a) {
    case 0x8006C3A4: return ret(c, 1);
    case 0x8006CCE8: return ret(c, host ? 0 : 1);
    case 0x8006D098:                                  /* GO(i) */
        if (host && r3 < NCHK) { w32(T_READY + 4 * r3, 1u << my_number()); send(M_GO, (u8)r3, NULL, 0); }
        return ret(c, 0);
    case 0x8006D09C:                                  /* STOP(i) */
        if (host && r3 < NCHK) { w32(T_READY + 4 * r3, 0); send(M_STOP, (u8)r3, NULL, 0); }
        return ret(c, 0);
    case 0x8006D14C:                                  /* READY(i) */
        if (!host && r3 < NCHK && !r32(T_SENT + 4 * r3)) {
            w32(T_SENT + 4 * r3, 1); send(M_READY, (u8)r3, NULL, 0);
            /* (every race: the menus between races drop them) */
            if (r3 == 0 && chars_start(c)) return true;
        }
        return ret(c, 0);
    case 0x8006D150:                                  /* the session settings */
        if (host) {
            u32 w[4] = {r32(GAMEDB + 16), r32(GAMEDB + 20), r8(GAMEDB + 34), r32(CONN_MASK)};
            send(M_SETTINGS, 0, w, 4);
        }
        return ret(c, 0);
    case 0x8006D154:                                  /* START */
        if (host) { send(M_START, 0, NULL, 0); extern bool g_netmgr_race_go; g_netmgr_race_go = true; }
        return ret(c, 0);
    case 0x8006D08C: case 0x8006D090: case 0x8006D094: {   /* this PC's character pick: everyone's select shows it */
        u8 k = a == 0x8006D08C ? 0 : a == 0x8006D090 ? 1 : 2;
        u32 w[2] = {k == 2 ? r3 : (u32)my_number(), k == 2 ? r4 : r3};
        if (host) { extern void netmgr_picked(u8 k, u32 p); netmgr_picked(k, w[0]); }
        else if ((int)w[0] == my_number() && k) { extern void netmgr_my_pick(bool on); netmgr_my_pick(k == 1); }
        send(M_CTL, k, w, 2);                         /* (host: to every player; a player: to the host, who relays it) */
        if (host) return tail(c, k == 0 ? 0x8006CE98u : k == 1 ? 0x8006CF04u : 0x8006CF70u, w[0], w[1]);
        return ret(c, 0);
    }
    }
    return false;
}

/* net.c: a manager message from player q (in the game's flow, at the main loop's top). true = call *fn(r3, r4, r5)
   in the game's flow now */
bool netmgr_receive(int q, const u8* b, int n, u32* fn, u32* r3, u32* r4, u32* r5) {
    (void)r5;
    if (n < 2) return false;
    u8 kind = b[0], i = b[1];
    u32 w[4] = {0, 0, 0, 0};
    for (int k = 0; k < 4 && 2 + 4 * k + 4 <= n; k++) memcpy(&w[k], b + 2 + 4 * k, 4);
    bool host = mode() == 5;
    if (lg() && kind != 0x28) fprintf(stderr, "netmgr: %s got %d(%d) from player %d\n", host ? "host" : "client", kind, i, q + 1);
    switch (kind) {
    case M_GO: if (!host && i < NCHK) w32(T_GO + 4u * i, 1); break;
    case M_STOP: if (!host && i < NCHK) { w32(T_GO + 4u * i, 0); w32(T_SENT + 4u * i, 0); } break;
    case M_READY: if (host && i < NCHK && q < 32) w32(T_READY + 4u * i, r32(T_READY + 4u * i) | 1u << q); break;
    case M_SETTINGS:
        if (!host) { w32(GAMEDB + 16, w[0]); w32(GAMEDB + 20, w[1]); w8(GAMEDB + 34, (u8)w[2]); w8(GAMEDB + 35, (u8)w[2]); w32(CONN_MASK, w[3]); }
        break;
    case M_START: if (!host) w32(START_FLAG, 1); break;
    case 0x23:       /* M_CHARSEL: the host is at its character select - this client follows (its AllClientsConnected) */
        { extern u32 netmgr_client_entity(void); u32 e = netmgr_client_entity();
          if (!host && e) { *fn = 0x8015D4BCu; *r3 = e; *r4 = 7; return true; } }
        break;
    case 0x24:       /* M_LOBBY: the host went back from its character select - this client back to its lobby (its
                        DisconnectedFromServerWaitingForPlayers: tools/portui.py links it to the character select's Back) */
        { extern u32 netmgr_client_entity(void); u32 e = netmgr_client_entity();
          if (!host && e && g_cs_on) { back_allowed(true); *fn = 0x8015D4BCu; *r3 = e; *r4 = 6; return true; } }   /* (only from its character select) */
        break;
    case 0x25:       /* M_QUIT: player q quit the race (its pause box's Yes): the host finishes its racer, so the race
                        can still end (it waits for every human) */
        if (host) { extern void netmgr_racer_quit(int q); netmgr_racer_quit(q); }
        break;
    case 0x26:       /* M_PICKUP: player q took an item box on its own PC (box, item) */
        if (host) { extern void netmgr_pickup_from(int q, u32 box, u32 item); netmgr_pickup_from(q, w[0], w[1]); }
        break;
    case 0x2B:       /* M_FIRE: player q's item press / release on its own PC, with its item as it was there */
        if (host) { extern void netmgr_fire_from(int q, u32 w0, u32 w1, u32 n, u32 dly); netmgr_fire_from(q, w[0], w[1], w[2], w[3]); }
        break;
    case 0x2F:       /* M_THROW: the host's object of a player's numbered throw (player, number, its id or 0, throw time) */
        if (!host) { extern void netmgr_throw_answer(u32 q, u32 n, u32 id, u32 learnt); netmgr_throw_answer(w[0], w[1], w[2], w[3]); }
        break;
    case 0x27:       /* M_BREAK: player q broke a breakable on its own PC (entity id) */
        if (host) { extern void netmgr_break_from(int q, u32 id); netmgr_break_from(q, w[0]); }
        break;
    case 0x2A:       /* M_RATE: the host's online tick rate (updates a second) */
        if (!host) { extern int g_net_rate; if (w[0] >= 10 && w[0] <= 60 && (int)w[0] != g_net_rate) { g_net_rate = (int)w[0];
                     if (lg()) fprintf(stderr, "netmgr: client: the host's tick rate %d a second%c", g_net_rate, 10); } }
        break;
    case 0x2D:       /* M_SPOT: player w[0]'s start spot (the host's grid) - this PC's own: its kart held there */
        if (!host && (int)w[0] == my_number() && n >= 2 + 52) { u32 ww[13]; memcpy(ww, b + 2, 52); spot_from(ww); }
        break;
    case 0x2C:       /* M_HAT: player w[0] wears hat w[1] (hats.c; the character select) - the host passes it on */
        if (host) net_mgr_send(b, n);
        if (w[0] < 8 && (int)w[0] != my_number()) { void hats_set_player(int p, int h); hats_set_player((int)w[0], (int)w[1]);
                                                    if (lg()) fprintf(stderr, "netmgr: player %u wears hat %u%c", w[0] + 1, w[1], 10); }
        break;
    case 0x29:       /* M_MINE: player q's kart ran into a pumpkin bomb on its own PC (entity id) */
        if (host) { extern void netmgr_mine_from(int q, u32 id); netmgr_mine_from(q, w[0]); }
        break;
    case 0x28:       /* M_ENEMY: a patroller (knight) as the host has it */
        if (!host) { extern void netmgr_enemy_from(const u8* b, int n); netmgr_enemy_from(b, n); }
        break;
    case 0x2E:       /* M_SPIN: a spin patch is on (w[1] 1) / off (0) on the host (entity id w[0]) - the same here */
        if (!host) { extern u32 netmgr_spin_of(u32 id); u32 e = netmgr_spin_of(w[0]);
                     if (e && (r32(e + 8) >> 16 & 1) != w[1]) {
                         if (lg()) fprintf(stderr, "netmgr: client: spin patch %08X %s (the host's)%c", e, w[1] ? "on" : "off", 10);
                         *fn = w[1] ? 0x8005B94Cu : 0x8005B9B4u; *r3 = e; *r4 = 0; return true; } }
        break;
    case M_CTL:                                       /* a player's character pick (cycled / selected / deselected) */
        if (host && w[0] < 4) { net_mgr_send(b, n); extern void netmgr_picked(u8 k, u32 p); netmgr_picked(i, w[0]); }   /* (relayed to every player; its sender skips its own) */
        if (w[0] < 4 && (int)w[0] != my_number()) {
            *fn = i == 0 ? 0x8006CE98u : i == 1 ? 0x8006CF04u : 0x8006CF70u;
            *r3 = w[0]; *r4 = w[1];
            return true;
        }
        break;
    }
    return false;
}

/* hook 0x8015DDCC (a server-only entity event): dropped on a client, as the game does. SNC_NETMGR_DROPLOG=1 (tests)
   lists them - each (class, event) once (a race start: level 26 / 27, game controller 13, world animation 2,
   car 33 / 34). */
#define LEVEL_CLASS 0x802AE500u
bool netmgr_server_event(CPUState* c) {
    /* the level's event 37 (the end of the post-race fade, state 48 0x800316D4: leave the level for the front end)
       is server only: a client never left the finished race (its game ran on in an empty world). Run it here too. */
    if (mode() == 6 && active() && c->gpr[4] == 37 && c->gpr[3] >= 0x80000000u && c->gpr[3] < SNC_GRAM_END &&
        r32((u32)c->gpr[3]) == LEVEL_CLASS) {
        if (lg()) fprintf(stderr, "netmgr: client: level event 37 (leave the race) run here%c", 10);
        c->pc = 0x8015DD2Cu;                          /* (the server's handler, same arguments and return) */
        return true;
    }
    /* A PLAYER'S OWN RACER AND CAR (user 2026-11-25: "the client's racer is still turning on its own ... when the Host
       takes damage"; "purple boost don't work at all"): their server-only events (car 33 / 34 from its collisions,
       racer 3 / 4 / 6 / 11 / 12 from its update: wall hits, boost start / stop ...) were dropped here and came from
       the host's copy of the kart a round trip late, from where that copy was. They run here now (the server's
       handler, no server context: nothing replicated); the host leaves those hits to the player's PC
       (netmgr_hit_hook). */
    if (mode() == 6 && active() && c->gpr[3] >= 0x80000000u && c->gpr[3] < SNC_GRAM_END) {
        u32 me = racer_of_player(my_number()), e = (u32)c->gpr[3];
        if (me && e == me) {                            /* (not its car's: 33's handler reached host-only data - a null call) */
            static u32 seen; if (lg() && seen < 40) { seen++; fprintf(stderr, "netmgr: client: own %s event %u run here%c", e == me ? "racer" : "car", (u32)c->gpr[4], 10); }
            c->pc = 0x8015DD2Cu;
            return true;
        }
    }
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_NETMGR_DROPLOG"); on = e && *e == '1'; }
    if (!on || r32(0x803EE004u) != 0) return false;           /* (only while this PC is not the server) */
    u32 e = (u32)c->gpr[3], ev = (u32)c->gpr[4];
    if (e < 0x80000000u || e >= SNC_GRAM_END) return false;
    if ((r32(e + 4) >> 29) & 7) return false;                 /* a local entity: handled here */
    u32 cls = r32(e);
    static u32 seen[256]; static int ns;
    for (int k = 0; k < ns; k++) if (seen[k] == (cls ^ (ev << 24))) return false;
    if (ns < 256) seen[ns++] = cls ^ (ev << 24);
    fprintf(stderr, "netmgr: client drops event %u of %08X (class %08X), from %08X\n", ev, e, cls, (u32)c->lr);
    return false;
}

/* net.c (a client's replication message going out): true = not sent. None for now. */
bool netmgr_client_drop(const u8* p, u32 n) { (void)p; (void)n; return false; }

/* ==== THE ONLINE SCREENS, LOBBY FIRST (user, 2026-11-25; tools/portui.py MP_ROWS / ONLINE_SCREENS) ====
   MULTIPLAYER: Local / Host / Join. Host = the game's host mode + EntityNetworkServer Start -> here the manager's
   start (stub 0x8006C2E4, r31 = the server entity) opens online.c's lobby (no drawing: online_lobby_*) and answers
   "started", so the server's InitialisationSuccess opens the HOST LOBBY (the PSP's players-joining screen): the
   players, a LAN / Online switch (LAN: only this network may join), Start Game (2+ players: online.c starts the
   session in this process, the game goes on to its mode select); B / Back closes it (6 rows at most on a screen). Join = the game's client mode +
   EntityNetworkClient Start -> the lobby's LAN search, the JOIN screen (games found, Enter Address, Back); joined ->
   the client's output 3 ConnectedToServer (fired here) -> the CLIENT LOBBY (players, status, Leave); the host at its
   character select (hook 0x8003B578, the character-select sync's Start) -> message -> the client's output 7
   AllClientsConnected -> its character select. Stop of the server / client (hooks 0x8003C0FC / 0x8003BEB0) closes
   the lobby (not a running session). */
enum { M_CHARSEL = 0x23, M_LOBBY = 0x24, M_QUIT = 0x25, CONFIRM_YES = 1 };   /* (EntityStructureErrorMessage outputs: OK 0, YES 1, NO 2, TIMEOUT 3, BACK 4) */
enum { T_OLH_TITLE = 306, T_OLC_TITLE = 307, T_OLJ_TITLE = 308, T_OLH_TYPE = 191, T_OLH_START = 499, T_OLH_CLOSE = 536,
       T_OLC_STATUS = 139, T_OLC_LEAVE = 151, T_OLJ_ADDR = 181, T_OLJ_BACK = 184, T_OL_HELP = 187,
       T_OLT_MSG = 194, T_OLT_YES = 203, T_OLT_NO = 206 };   /* the LAN / Online confirm box (portui.py CONFIRM) */
static const int T_OLH_P[4] = {309, 310, 311, 452}, T_OLC_P[4] = {543, 544, 546, 538}, T_OLJ_G[4] = {154, 157, 166, 178};
static u32 g_srv, g_cli;                         /* the game's EntityNetworkServer / EntityNetworkClient */
static bool g_cli_told;                          /* the client's ConnectedToServer fired */
static char g_rows[4][64];                       /* the last players list (kept when the lobby closes for the session) */
static int g_nrows;
bool online_lobby_open(int host); void online_lobby_close(void); bool online_lobby_on(void);
int online_lobby_players(char rows[4][64]); int online_lobby_found(char rows[4][64]); bool online_lobby_join_found(int k);
bool online_lobby_connected(void); const char* online_lobby_status(void); int online_lobby_count(void);
bool online_lobby_start(void); int online_lobby_page(void); void online_lobby_my_address(char* s, size_t n);
void online_lobby_address(void); void online_lobby_set_online(bool on); bool online_lobby_is_online(void);
void settings_refresh_text(CPUState* c, int id); void settings_refresh_help(CPUState* c, int help, int btn);
void net_mgr_leave(void); bool net_mgr_present(int q); int net_mgr_players(void);
/* LEAVING BETWEEN RACES (user, 2026-11-25): while a session runs the lobbies show its players (net.c); a player's
   Leave leaves it (the host plays on without that player; the last one gone: the host's lobby opens again for new
   players); the host's Back out of its lobby (the mode select's Back leads there) closes it for everyone - the
   players' lobby then says why and its Leave goes back. The LAN / Online switch is locked while a session runs. */
static bool g_self_left;                         /* this PC left the session itself (no message) */
static char g_over[96];                          /* why the session ended (the lobby's status line; "" none) */
static bool g_skip;                              /* the output being fired: its links do not run (machine.c) */
static bool g_host_alone;                        /* the host's session ended (every player left): back to its lobby */
bool netmgr_take_skip(void) { bool k = g_skip; g_skip = false; return k; }
static void leave_session(void) { g_self_left = true; net_mgr_leave(); if (lg()) fprintf(stderr, "netmgr: leaving the session%c", 10); }

static int idx_of(const int* a, int id) { for (int k = 0; k < 4; k++) if (a[k] == id) return k; return -1; }
static bool lobby_id(int id) {
    return id == T_OLH_TITLE || id == T_OLC_TITLE || id == T_OLJ_TITLE || id == T_OLH_TYPE || id == T_OLH_START ||
           id == T_OLH_CLOSE || id == T_OLC_STATUS || id == T_OLC_LEAVE || id == T_OLJ_ADDR || id == T_OLJ_BACK ||
           id == T_OL_HELP || id == T_OLT_MSG || id == T_OLT_YES || id == T_OLT_NO || idx_of(T_OLH_P, id) >= 0 || idx_of(T_OLC_P, id) >= 0 || idx_of(T_OLJ_G, id) >= 0;
}
static void players(void) {
    char r[4][64];
    int n = online_lobby_players(r), me = net_mgr_me();
    if (me >= 0) {                               /* (a session: who is still in) */
        n = 0; memset(r, 0, sizeof r);
        for (int q = 0; q < 8 && n < 4; q++) if (net_mgr_present(q))
            snprintf(r[n++], 64, "Player %d%s%s", q + 1, q == 0 ? "   (host)" : "", q == me ? "   (you)" : "");
    } else if (g_over[0] && !online_lobby_on()) n = 0;   /* (ended: nobody) */
    if (n > 0 || online_lobby_on() || me >= 0 || g_over[0]) { memcpy(g_rows, r, sizeof r); g_nrows = n; }
}
/* settings.c: the text of an online screen's row (s NULL: is id one of them?) */
bool netmgr_lobby_text(int id, char* s, size_t n) {
    if (!lobby_id(id)) return false;
    if (!in_menus()) return false;   /* (the menus only: a race's own
                                                     boxes use some of these ids - its quit box asks with T_OLC_P[3]) */
    if (!s) return true;
    int k;
    players();
    s[0] = ' '; s[1] = 0;                        /* (an empty row: one space) */
    if (id == T_OLH_TITLE || id == T_OLC_TITLE) snprintf(s, n, "ONLINE GAME");
    else if (id == T_OLJ_TITLE) snprintf(s, n, "JOIN GAME");
    else if (id == T_OLH_TYPE) snprintf(s, n, "Game: %s", online_lobby_is_online() ? "Online" : "LAN");
    else if (id == T_OLH_START) snprintf(s, n, (net_mgr_me() == 0 ? net_mgr_players() : online_lobby_count()) >= 2 ? "Start Game" : "Start Game (waiting for players)");
    else if (id == T_OLH_CLOSE) snprintf(s, n, "Close");
    else if (id == T_OLT_MSG) snprintf(s, n, online_lobby_is_online() ? "Switch to a LAN game?%cOnly players on this network%ccan join." :
                                                                         "Switch to an Online game?%cPlayers over the internet%ccan join.", 10, 10);
    else if (id == T_OLT_YES) snprintf(s, n, "Yes");
    else if (id == T_OLT_NO) snprintf(s, n, "No");
    else if (id == T_OLC_LEAVE) snprintf(s, n, "Leave");
    else if (id == T_OLJ_ADDR) snprintf(s, n, "Enter Address");
    else if (id == T_OLJ_BACK) snprintf(s, n, "Back");
    else if (id == T_OLC_STATUS) snprintf(s, n, "%s", net_mgr_me() < 0 && g_over[0] ? g_over :
                                             online_lobby_connected() || net_mgr_me() >= 0 ? "Waiting for the host to start ..." : "Connecting ...");
    else if ((k = idx_of(T_OLH_P, id)) >= 0 || (k = idx_of(T_OLC_P, id)) >= 0) { if (k < g_nrows) snprintf(s, n, "%s", g_rows[k]); }
    else if ((k = idx_of(T_OLJ_G, id)) >= 0) {
        char r[4][64];
        int m = online_lobby_found(r);
        if (k < m) snprintf(s, n, "%s", r[k]);
        else if (k == 0 && !m) snprintf(s, n, "Searching your network ...");
    } else if (id == T_OL_HELP) {
        int pg = online_lobby_page();
        const char* st = online_lobby_status();
        if (net_mgr_me() == 0) snprintf(s, n, "B: close the game for everyone.");   /* (the host's lobby between races) */
        else if (pg == 0 && net_mgr_me() < 0 && g_over[0]) snprintf(s, n, "Leave: back to the Multiplayer menu.");
        else if (pg == 1) {
            char a[96];
            online_lobby_my_address(a, sizeof a);
            if (g_over[0] && online_lobby_count() < 2) snprintf(s, n, "%s", g_over);
            else if (online_lobby_is_online()) snprintf(s, n, "Online: forward UDP port 7100 on your router");
            else snprintf(s, n, "LAN: players on this network join %s", a);
        } else if (pg == 0 && net_mgr_me() > 0) snprintf(s, n, "The host is choosing the next race.");   /* (between races) */
        else if (st && *st) snprintf(s, n, "%s", st);
    }
    return true;
}
/* settings.c: an online row's left (13) / right (14) / A (4); true = swallowed (its links do not run) */
bool netmgr_lobby_activate(CPUState* c, int id, u32 out) {
    int k;
    if (id == T_OLH_TYPE) {                      /* (its links open the confirm box: netmgr_confirm_output) */
        if (net_mgr_me() >= 0) g_skip = true;    /* (locked while a session runs) */
        return false;
    }
    if (out != 4) return false;
    if (id == T_OLC_LEAVE) {                     /* (its links: the client's Stop, Back) */
        if (net_mgr_me() > 0) leave_session();
        g_over[0] = 0;
        return false;
    }
    if (id == T_OLH_START) {
        if (net_mgr_me() == 0 && net_mgr_players() >= 2) return false;   /* (between races: on to the mode select) */
        if (online_lobby_start()) return false;  /* on to the mode select */
        c->gpr[4] = 13;                          /* fewer than 2 players: no screen change (LeftPressed has no links) */
        return true;
    }
    if ((k = idx_of(T_OLJ_G, id)) >= 0) { online_lobby_join_found(k); return true; }
    if (id == T_OLJ_ADDR) { online_lobby_address(); return true; }
    return false;
}
/* settings.c (the output hook, every output): the confirm box's Yes (the box: the entity that fetched its message,
   settings.c) switches LAN / Online; its links go back to the host lobby */
static u32 g_confirm;
void netmgr_confirm_entity(u32 e) { g_confirm = e; }
void netmgr_confirm_output(CPUState* c, u32 e, u32 out) {
    if (!e || e != g_confirm) return;
    if (lg()) fprintf(stderr, "netmgr: confirm box output %u%c", out, 10);
    if (out != CONFIRM_YES) return;
    online_lobby_set_online(!online_lobby_is_online());
    settings_refresh_text(c, T_OLH_TYPE);
    settings_refresh_help(c, T_OL_HELP, T_OLH_START);
}
/* a guest function called from the port at a safe point (registers kept): the game firing an entity's output */
void m_call_guest(CPUState* c, u32 func);
static void nested_call(CPUState* c, u32 fn, u32 a3, u32 a4) {
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = a3; c->gpr[4] = a4;
    m_call_guest(c, fn);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}
/* ui.c, once a field from the menu buttons' per-frame method: the rows' texts, and a client that just joined */
void netmgr_lobby_frame(CPUState* c) {
    if (g_cs_back) {                               /* (a player's own Back from its character select: back in) */
        g_cs_back = false;
        u32 e = netmgr_client_entity();
        if (e && mode() == 6 && active() && in_menus()) nested_call(c, 0x8015D4BCu, e, 7);
    }
    if (g_host_alone && net_mgr_me() < 0) {        /* (the menus: the main menu, Multiplayer, the host lobby - the server's
                                                      ClientDisconnected: its PopToRoot and tools/portui.py's two pushes) */
        g_host_alone = false;
        u32 srv = first_of(0x802AF4A0u);
        char why[sizeof g_over]; memcpy(why, g_over, sizeof why);
        if (srv) nested_call(c, 0x8015D4BCu, srv, 4);
        memcpy(g_over, why, sizeof why);           /* (the lobby's Popped on the way cleared it) */
        w32(GAMEDB + 12, 5);                       /* (host mode again: the main menu's focus set single player) */
        bool ok = online_lobby_open(1);
        if (lg()) fprintf(stderr, "netmgr: host: every player left - its lobby open again (%s)%c", ok ? "ok" : "FAILED", 10);
    }
    if (!online_lobby_on() && net_mgr_me() < 0 && !g_over[0]) return;
    static const int all[] = {T_OLH_TYPE, T_OLH_START, T_OLC_STATUS};
    for (int i = 0; i < 3; i++) settings_refresh_text(c, all[i]);
    { int pg = online_lobby_page();                /* the status line under the rows: the screen's help line */
      settings_refresh_help(c, T_OL_HELP, pg == 1 ? T_OLH_START : pg == 2 ? T_OLJ_BACK : T_OLC_LEAVE); }
    for (int k = 0; k < 4; k++) { settings_refresh_text(c, T_OLH_P[k]); settings_refresh_text(c, T_OLC_P[k]); settings_refresh_text(c, T_OLJ_G[k]); }
    if (g_cli && !g_cli_told && online_lobby_connected()) {
        g_cli_told = true;
        if (lg()) fprintf(stderr, "netmgr: client: joined - ConnectedToServer\n");
        nested_call(c, 0x8015D4BCu, g_cli, 3);
    }
}
/* the manager's start (stub 0x8006C2E4) and the server / client entities' Stop / the character select's Start */
/* A PLAYER'S CHARACTER SELECT: the host leads it (its Back sends the players to their lobby, M_LOBBY). A player's own
   Back (B with no character picked; with one picked B deselects) would leave it alone in its lobby while the host
   waits: it is put back at once (its AllClientsConnected again, netmgr_lobby_frame). (The menus' controller +0xF0,
   the game's DisableBack, does not stop a character select's B.) */
static void back_allowed(bool on) { g_cs_on = !on; if (!on) g_my_picked = false; }
void netmgr_my_pick(bool on) { g_my_picked = on; }
static void cs_tick(void) { if (mode() != 6) g_cs_on = g_cs_back = false; }
bool g_netmgr_race_go;                           /* the host sent START since its character select began */
static u32 g_picked;                             /* the host: the players whose character is picked (selected) */
void netmgr_picked(u8 k, u32 p) { if (p < 32 && k == 1) g_picked |= 1u << p; else if (p < 32 && k == 2) g_picked &= ~(1u << p); }
bool netmgr_pickup_hook(CPUState* c, u32 a);
int net_ent_from(void);
static u32 g_spd_r; static u64 g_spd_f;                 /* (SNC_ITEMLOG tests) speeds after a fire press */
static float kart_speed(u32 racer);
static u32 g_my_item;                              /* this PC's own item (a player's PC: item_tick) */
static u64 g_my_take_f;                            /* ... and when its own take gave it */
bool netmgr_entity_hook(CPUState* c, u32 a) {
    int m = mode();
    if (a == 0x800439C8 || a == 0x800438F8) return netmgr_pickup_hook(c, a);
    if (a == 0x8000FE90 || a == 0x80010028) { extern bool netmgr_boost_hook(CPUState*, u32); return netmgr_boost_hook(c, a); }
    if (a == 0x80059E84) { extern bool netmgr_break_hook(CPUState*, u32); return netmgr_break_hook(c, a); }
    if (a == 0x8004DBB0 || a == 0x8004DEA4) { extern bool netmgr_boostcall_hook(CPUState*, u32); return netmgr_boostcall_hook(c, a); }
    if (a == 0x8015DC90) { extern bool netmgr_netevent_hook(CPUState*); return netmgr_netevent_hook(c); }
    if (a == 0x8015DE28) { extern bool netmgr_sendevent_hook(CPUState*); return netmgr_sendevent_hook(c); }
    if (a == 0x8016377C || a == 0x801638B4) { extern bool netmgr_spawn_hook(CPUState*, u32); return netmgr_spawn_hook(c, a); }
    if (a == 0x80034DB8) { extern bool netmgr_mine_hook(CPUState*); return netmgr_mine_hook(c); }
    if (a == 0x80052E00 || a == 0x80052DC0 || a == 0x80052DE0) {   /* a player's own pumpkin / jack in the box / beanstalk: the host's only */
        /* (user's test of T: "using a pumpkin on client spawns 2 pumpkins and one of them immediately explodes" - the
           local copy ran its own collisions here, its own kart set it off; traps need no local start) */
        if (mode() == 6 && active() && (u32)c->gpr[3] == racer_of_player(my_number())) {
            static u32 n; if (lg() && ++n <= 20) fprintf(stderr, "netmgr: client: own trap %08X not made here (the host's comes)%c", a, 10);
            extern u64 g_my_trap_f; g_my_trap_f = vi_time60();
            return ret(c, 0);
        }
        return false;
    }
    if (a == 0x80034CEC || a == 0x80034E80 || a == 0x800AFBF0) { extern bool netmgr_mine_hook2(CPUState*, u32); return netmgr_mine_hook2(c, a); }
    if (a == 0x8004B64C || a == 0x8004B9D4) { extern bool netmgr_act_hook(CPUState*, u32); return netmgr_act_hook(c, a); }
    if (a == 0x8004B2F0 || a == 0x80052A58 || a == 0x80052B20 || a == 0x80052C50 || a == 0x80052D08) { extern bool netmgr_throw_hook(CPUState*, u32); return netmgr_throw_hook(c, a); }
    if ((a == 0x80053008 || a == 0x80055170) && mode() == 6 && active() && (u32)c->gpr[3] == racer_of_player(my_number())) { extern void netmgr_own_fire(u32 r, bool press); netmgr_own_fire((u32)c->gpr[3], a == 0x80053008); }
    if (a == 0x80053008 || a == 0x80055170) {         /* (SNC_ITEMLOG tests) a racer's fire press / release */
        static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
        u32 r = (u32)c->gpr[3];
        if (on && active() && r == racer_of_player(my_number()))
            fprintf(stderr, "itemlog: %s field %llu: own racer fire %s (r4 %08X, from %08X, call from %d; slot %u used %u, +AF4 %u, +AC4 %u)%c", mode() == 5 ? "host" : "client",
                    (unsigned long long)vi_time60(), a == 0x80053008 ? "press" : "release", (u32)c->gpr[4], (u32)c->lr, net_ent_from(),
                    r32(r + 0x1BC) ? r32(r32(r + 0x1BC) + 0x28) : 99, r32(r + 0x1BC) ? r32(r32(r + 0x1BC) + 0x2C) : 99, r32(r + 0xAF4), r32(r + 0xAC4), 10);
        return false;
    }
    if (a == 0x8016EE40 || a == 0x8016EE54) {        /* the game's SetSinglePlayer (the main menu's focus: after a race the
                                                        menus start there) / RequestMultiPlayer_2Split (a character
                                                        select's Back, for split screen): not while a session runs */
        if (net_mgr_me() < 0) return false;
        if (lg()) fprintf(stderr, "netmgr: %s kept off during the session (from %08X)%c", a == 0x8016EE40 ? "single player" : "split screen", (u32)c->lr, 10);
        return ret(c, 0);
    }
    if (a == 0x8003B6FC) {                           /* the character select's sync Stop (its screen lost the focus): not
                                                        every player picked = the host went back - the players to their lobby */
        if (active() && m == 6) {
            if (g_cs_on && !g_my_picked) { g_cs_back = true; if (lg()) fprintf(stderr, "netmgr: client: its own Back from the character select - back in%c", 10); }
            back_allowed(true);
        }
        u32 all = r32(CONN_MASK);
        if (active() && m == 5 && !g_netmgr_race_go && (g_picked & all) != all) {
            g_netmgr_race_go = true;                 /* (once: its Popped and LostFocus both stop it) */
            send(M_LOBBY, 0, NULL, 0);
            if (lg()) fprintf(stderr, "netmgr: host: back from the character select (picked %X of %X) - the players to their lobby%c", g_picked, all, 10);
        }
        return false;
    }
    if (a == 0x8006C2E4) {   /* (by the caller's class: its links may run before the host / client mode is set) */
        u32 e = (u32)c->gpr[31], cls = e >= 0x80000000u && e < SNC_GRAM_END ? r32(e) : 0;
        if (cls == 0x802AF4A0u) m = 5; else if (cls == 0x802AF310u) m = 6;
        else {                                       /* (another caller: the front end loading again) */
            if (net_mgr_me() < 0) return false;      /* (no session: the stub's own reset) */
            if (lg()) fprintf(stderr, "netmgr: manager start from %08X during the session: kept%c", (u32)c->lr, 10);
            return ret(c, 0);                        /* the session's numbers stay (my number, players) */
        }
        if (m == 5) g_srv = e; else g_cli = e;
        g_cli_told = false; g_over[0] = 0;
        for (int i = 0; i < NCHK; i++) { w32(T_READY + 4 * i, 0); w32(T_GO + 4 * i, 0); w32(T_SENT + 4 * i, 0); }
        w32(MY_NUMBER, 0xFFFFFFFFu); w32(START_FLAG, 0);
        bool ok = online_lobby_open(m == 5);
        if (lg()) fprintf(stderr, "netmgr: %s lobby %s\n", m == 5 ? "host" : "join", ok ? "open" : "FAILED");
        return ret(c, ok ? 1 : 0);
    }
    if (a == 0x8003C0FC || a == 0x8003BEB0) {      /* server / client Stop: the lobby closes (a session stays) */
        if (lg()) fprintf(stderr, "netmgr: %s Stop (from %08X)%s\n", a == 0x8003C0FC ? "server" : "client", (u32)c->lr, net_mgr_me() < 0 ? ": lobby closed" : "");
        if (net_mgr_me() < 0) online_lobby_close();
        else if (a == 0x8003C0FC && net_mgr_me() == 0) leave_session();   /* the host's Back out of its lobby */
        if (a == 0x8003C0FC) g_over[0] = 0;
        return false;
    }
    if (a == 0x8003B578 && active() && m == 6) back_allowed(false);   /* a player's character select: no Back (the host
                                                      leads; a player leaves from its lobby) */
    if (a == 0x8003B578 && active() && m == 5) {   /* the host at its character select: the players too, with its mode / track */
        g_netmgr_race_go = false; g_picked = 0;
        u32 w[4] = {r32(GAMEDB + 16), r32(GAMEDB + 20), r8(GAMEDB + 34), r32(CONN_MASK)};
        send(M_SETTINGS, 0, w, 4);
        send(M_CHARSEL, 0, NULL, 0);
        if (lg()) fprintf(stderr, "netmgr: host: character select - the players follow\n");
    }
    return false;
}
/* net.c: a host / client session opened (this PC is player me of np) */
void netmgr_session_open(int me, int np) {
    w32(MY_NUMBER, (u32)me);
    w32(CONN_MASK, np >= 32 ? 0xFFFFFFFFu : (1u << np) - 1u);
    w32(0x803ED948u, (u32)np);                     /* the player count (0x8006CD8C) */
    w8(GAMEDB + 34, (u8)np); w8(GAMEDB + 35, (u8)np);
    if (lg()) fprintf(stderr, "netmgr: session: player %d of %d\n", me + 1, np);
}
/* an entity of a class: the class's instance list (class +112: a node; the entity is node - 44) - the front end
   makes its entities again at each load, so a pointer kept from the lobby is stale after a race */
static u32 first_of(u32 cls) { u32 n = r32(cls + 112); return n >= 0x80000000u + 44u && n < SNC_GRAM_END ? n - 44u : 0; }
u32 netmgr_client_entity(void) { return first_of(0x802AF310u); }

/* net.c, every tick of a host / client session: SNC_NETMGR_LOG=1 (tests) prints the level's state changes (the level:
   the entity of class 0x802AE500, found by a RAM scan; its state machine +272 points at a 12-byte record of the
   table 0x802F5440) and each human racer's player state (+0xAA0: 3 finished) */
#define LEVEL_STATES 0x802F5440u
static u32 level(void) {
    u32 e = first_of(LEVEL_CLASS);
    if (e && r32(e) == LEVEL_CLASS) { u32 s = r32(e + 272); if (s >= LEVEL_STATES && s < LEVEL_STATES + 12u * 60u) return e; }
    return 0;
}
void netmgr_level_log(void);
u64 vi_fields(void);
static u64 vi_fields_now(void) { return vi_fields(); }
/* SNC_NETMGR_FINISH=s (tests, the host): s seconds into a race, every human still racing is finished by the game's
   own "racer finished" 0x8004EC8C (state 1 -> 3; called in the server's context, so the players get it): the race
   ends for everyone whatever the test drivers did. (A real time limit after the first finisher: for the user.) */
bool net_mgr_local_call(u32 fn, u32 a3, u32 a4, u32 a5);
static void finish_rest(void) {
    static int secs = -2;
    if (secs == -2) { const char* e = getenv("SNC_NETMGR_FINISH"); secs = e && *e ? atoi(e) : -1; }
    if (secs < 0 || mode() != 5) return;
    u32 lv = level();
    static u32 for_lv, ticks;
    if (!lv || r32(lv + 280) != LEVEL_STATES + 12u * 12u) { for_lv = 0; return; }   /* (racing: sub state 12) */
    if (for_lv != lv) { for_lv = lv; ticks = 0; }
    if (++ticks < (u32)secs * 60u) return;
    u32 list = lv + 616;
    for (int k = 0; k < 8; k++) {
        u32 e = r32(list + 4u * (u32)k);
        if (e < 0x80000000u || e >= SNC_GRAM_END || r32(e + 0xAA8) != 1 || r32(e + 0xAA0) != 1) continue;
        {   static int only = -2; if (only == -2) { const char* o = getenv("SNC_NETMGR_FINISHP"); only = o && *o ? atoi(o) : 0; }
            if (only > 0 && (int)r32(e + 0xA90) + 1 != only) continue; }   /* (tests: that player only) */
        if (lg() && ticks % 60 == 0) fprintf(stderr, "netmgr: host: test: player %d finished (%d s into the race)%c", (int)r32(e + 0xA90) + 1, secs, 10);
        net_mgr_local_call(0x8004EC8Cu, e, 0, 0);
        break;                                         /* (one per tick) */
    }
}
/* A CLIENT LEAVING A FINISHED RACE. The game controller (class 0x802ACD90) has a server state machine (+100: only on
   the host; its level complete loads the menus) and a client one (+116): records 0x802F391C = the menus (its enter
   0x8001B6A8 makes the EntityStructure: structure.ent) and 0x802F3934 = a race. A client's race ran in 0x802F3934
   and nothing on a client ever moved it back (the server's state machine does not run there): the client stayed in
   an empty world after the race. At the level's state 10 the client's machine is set to the menus here, in the
   game's flow (0x800AFBF0: exit, enter), once per level. */
#define GC_CLASS 0x802ACD90u
#define GC_MENUS 0x802F391Cu
static void client_leave(void) {
    if (mode() != 6 || !active()) return;
    u32 lv = level(), gc = first_of(GC_CLASS);
    static u32 done_lv;
    if (!lv || !gc || r32(lv + 272) != LEVEL_STATES + 12u * 10u || done_lv == lv) return;
    if (r32(gc + 116) == GC_MENUS) { done_lv = lv; return; }
    if (!net_mgr_local_call(0x800AFBF0u, gc + 116, GC_MENUS, gc)) return;   /* (busy: next tick) */
    done_lv = lv;
    if (lg()) fprintf(stderr, "netmgr: client: race over - back to the menus (game controller %08X)%c", gc, 10);
}
/* net.c, every tick of a host / client session, before it looks at the mode: the game database is cleared when a
   race ends (mode 0, game type, track, players), which ended host / client mode with the race (the menus' main
   menu, the replication off, the players' "back to the menus" event 8 never sent), and the menus' load then sets
   single player (1). While a session runs its values are kept here and put back: when cleared (mode 0), and for
   10 s after that whatever the mode (later a player's own Single Player, which sets 1, is left alone). */
static struct { u32 mode, type, track, mask, count, me; u8 np; bool have; } g_keep;
static u32 g_guard;                                   /* ticks left of the race end's window */
static void keep_restore(int m) {
    w32(GAMEDB + 12, g_keep.mode); w32(GAMEDB + 16, g_keep.type); w32(GAMEDB + 20, g_keep.track);
    w8(GAMEDB + 34, g_keep.np); w8(GAMEDB + 35, g_keep.np);
    w32(CONN_MASK, g_keep.mask); w32(0x803ED948u, g_keep.count); w32(MY_NUMBER, g_keep.me);
    if (lg()) fprintf(stderr, "netmgr: the game database was reset (race over, mode %d): mode %u, game type %u kept%c", m, g_keep.mode, g_keep.type, 10);
}
/* (also settings.c's output hook, before any entity output's links: the menus' card load overwrites the database
   just before its Loaded, whose links pick the starting screen by the mode) */
void netmgr_keep_check(void) {
    if (!g_keep.have || net_mgr_me() < 0) return;
    int m = mode();
    if (m == 0) g_guard = 600;
    if (m != 5 && m != 6 && g_guard) keep_restore(m);
}
void netmgr_keep_mode(void) {
    if (net_mgr_me() < 0) { g_keep.have = false; return; }
    if (g_guard) g_guard--;
    int m = mode();
    if (m == 5 || m == 6) {
        g_keep.mode = (u32)m; g_keep.type = r32(GAMEDB + 16); g_keep.track = r32(GAMEDB + 20); g_keep.np = r8(GAMEDB + 34);
        g_keep.mask = r32(CONN_MASK); g_keep.count = r32(0x803ED948u); g_keep.me = r32(MY_NUMBER); g_keep.have = true;
        return;
    }
    netmgr_keep_check();
}
/* net.c: player q left (the host): out of the players' mask (the next race is without it) */
void netmgr_player_left(int q) {
    if (mode() == 5 || g_keep.have) { w32(CONN_MASK, r32(CONN_MASK) & ~(1u << q)); g_keep.mask &= ~(1u << q); }
    if (lg()) fprintf(stderr, "netmgr: player %d left: players mask %X%c", q + 1, r32(CONN_MASK), 10);
}
/* net.c: the session ended (why); true = the game's screens say it (between races), no message box */
bool netmgr_session_over(const char* why) {
    bool self = g_self_left, menus;
    g_self_left = false;
    int m = g_keep.have ? (int)g_keep.mode : mode();
    menus = first_of(GC_CLASS) && in_menus();
    g_keep.have = false; g_guard = 0;
    if (lg()) fprintf(stderr, "netmgr: session over (%s)%s%s%c", why, self ? ", left by this PC" : "", menus ? ", in the menus" : "", 10);
    if (self) { g_over[0] = 0; return true; }
    snprintf(g_over, sizeof g_over, "%s", why);
    if (m == 5) g_host_alone = true;             /* everybody else left: the host back to its lobby (netmgr_lobby_frame) */
    return menus;
}
/* SNC_RESULTS_PRESS=script (tests): a press script whose times count from the race results (the level's sub
   state 45: on screen, waiting for A) of each race - menus after a race at known times whatever the race took */
static void results_press(void) {
    static const char* p = (const char*)1, *q;
    if (p == (const char*)1) { p = getenv("SNC_RESULTS_PRESS"); q = getenv("SNC_RACEOVER_PRESS"); }
    static u32 last;                                 /* (on each change of the sub state: a cup / tournament keeps its level) */
    u32 lv = level(), s2 = lv ? r32(lv + 280) : 0;
    if (s2 == last) return;
    last = s2;
    void input_script_set(const char* s, unsigned long long base);
    if (q && *q && s2 == LEVEL_STATES + 12u * 18u) {  /* (SNC_RACEOVER_PRESS: from the race's end, sub state 18, waiting for A) */
        input_script_set(q, vi_fields());
        fprintf(stderr, "netmgr: test: race over (field %llu): press script started%c", (unsigned long long)vi_time60(), 10);
    }
    if (p && *p && s2 == LEVEL_STATES + 12u * 45u) {
        input_script_set(p, vi_fields());
        fprintf(stderr, "netmgr: test: results on screen (field %llu): press script started%c", (unsigned long long)vi_time60(), 10);
    }
}
/* QUITTING A RACE (the race's own "Do you wish to quit this multiplayer game?" box, Start in an online race; the
   race goes on behind it). The host's Yes ends the race for everyone (the game's own: all back to the menus). A
   player's Yes takes only that player to its lobby: its level goes before the race's end (sub state 12 racing, 18
   on = over) -> the host is told and finishes that player's racer (0x8004EC8C, as SNC_NETMGR_FINISH). */
void netmgr_racer_quit(int q) {
    u32 lv = level();
    if (!lv || q < 0) return;
    u32 list = lv + 616;
    for (int k = 0; k < 8; k++) {
        u32 e = r32(list + 4u * (u32)k);
        if (e < 0x80000000u || e >= SNC_GRAM_END || r32(e + 0xAA8) != 1 || (int)r32(e + 0xA90) != q) continue;
        if (r32(e + 0xAA0) == 1) net_mgr_local_call(0x8004EC8Cu, e, 0, 0);
        if (lg()) fprintf(stderr, "netmgr: host: player %d quit the race - its racer finished%c", q + 1, 10);
    }
}
static void quit_check(void) {
    static u32 seen; static bool racing, over;
    if (mode() != 6 || !active()) { seen = 0; return; }
    u32 lv = level();
    if (lv) {
        if (lv != seen) { seen = lv; racing = over = false; }
        u32 s2 = r32(lv + 280);
        if (s2 == LEVEL_STATES + 12u * 12u) racing = true;
        else if (racing && s2) over = true;
        return;
    }
    if (seen && racing && !over) {
        send(M_QUIT, 0, NULL, 0);
        if (lg()) fprintf(stderr, "netmgr: client: quit the race - the host is told%c", 10);
    }
    seen = 0; racing = over = false;
}
static void pickup_pending_tick(void);
/* THE START WAITS TOO LONG (user 2026-12-26: "the race will get stuck on the loading screen forever", seen on real
   connections only): after 15 s at one checkpoint, and every 5 s then, its signals go out again (the host's go, a
   player's ready: a second one changes nothing) and the log says who waits for what. */
static void start_watch(void) {
    extern void net_mgr_waiting(int q, u32* out, u32* in); extern double net_mgr_rtt(int q);
    static u64 since, next; static int at = -1; static u32 lv;
    bool host = mode() == 5; int i = -1; u32 l = active() ? level() : 0;
    if (l) for (int k = 0; k < NCHK; k++) {
        const u32 r = r32(T_READY + 4u * k), all = r32(CONN_MASK);
        if (host ? r && (r & all) != all : r32(T_SENT + 4u * k) != 0) i = k;
    }
    u64 now = SDL_GetTicks();
    if (i < 0 || i != at || l != lv) { at = i; lv = l; since = now; next = now + 15000; return; }
    if (now < next) return;
    next = now + 5000;
    send(host ? M_GO : M_READY, (u8)i, NULL, 0);
    for (int q = 0; q < 8; q++) if (q != net_mgr_me() && net_mgr_present(q) && (host || q == 0)) {
        u32 out, in; net_mgr_waiting(q, &out, &in);
        fprintf(stderr, "netmgr: START STILL WAITING after %d s: %s, checkpoint %d, ready %X of %X, go %X, sent %X; player %d: %u messages of ours unanswered, %u of theirs taken, ping %.0f ms%c",
                (int)((now - since) / 1000), host ? "host" : "player", i, r32(T_READY + 4u * i), r32(CONN_MASK), r32(T_GO + 4u * i), r32(T_SENT + 4u * i), q + 1, out, in, net_mgr_rtt(q), 10);
    }
}
/* (tests, SNC_MELEELOG) the players' racers: the action asked for (+0xAC4), the one to play (+0xAC8), what plays (+0x3C4
   its entry, +0x3CC the animation, +0x3D0 its time) when any but the time changes */
static void melee_log(void) {
    static int on = -1; if (on < 0) on = getenv("SNC_MELEELOG") != NULL;
    if (!on || !active() || !level()) return;
    static u32 was[2][4]; static float t0[2];
    for (int q = 1; q <= 2; q++) {
        u32 r = racer_of_player(q); if (!r) continue;
        u32 v[4] = {r32(r + 0xAC4), r32(r + 0xAC8), r32(r + 0x3C4), r32(r + 0x3CC)}; float t = rfl(r + 0x3D0);
        if (memcmp(v, was[q - 1], sizeof v) || t < t0[q - 1])
            fprintf(stderr, "melee: field %llu: player %d action %d play %d entry %08X anim %08X time %.3f%c", (unsigned long long)vi_time60(), q, (int)v[0], (int)v[1], v[2], v[3], t, 10);
        memcpy(was[q - 1], v, sizeof v); t0[q - 1] = t;
    }
}
/* the host's players' spin-outs as this PC shows them, for the late hurt lines (smooth.c smooth_late_sound) */
static void spin_seen_tick(void) {
    extern void smooth_spin_seen(u32, float);
    static double last; const double f = vi_time60f(); const float dt = (float)((f - last) / 60.0);
    last = f;
    if (mode() != 6 || !active() || !level()) return;
    u32 n = r32(0x802B05D0u + 0x70);                      /* every racer (the class's list, linked at +0x2C) */
    for (int k = 0; k < 8 && n >= 0x80000000u + 0x2C && n < SNC_GRAM_END - 0x400u; k++, n = r32(n)) smooth_spin_seen(n - 0x2C, dt);
}
void netmgr_tick(void) {
    melee_log(); spin_seen_tick();
    start_watch();
    results_press(); quit_check(); cs_tick(); pickup_tick(); pickup_pending_tick(); boost_tick(); spin_tick(); break_tick(); enemy_send_tick(); item_tick(); throw_tick(); mine_tick(); enemy_smooth_tick(); rate_tick(); if (lg()) netmgr_level_log(); finish_rest(); if (getenv("SNC_NETMGR_FORCEMENUS")) client_leave(); }
/* (also vi.c, every field, SNC_LEVELLOG=1: outside online sessions) */
void netmgr_level_log(void) {
    if (getenv("SNC_HELDLOG") && level()) {          /* (tests) every racer's held item (+0xAF4) and uses (+0x190) on change */
        static u32 was[8][2]; u32 list = level() + 616;
        for (u32 k = 0; k < 8; k++) { u32 e = r32(list + 4 * k); if (e < 0x80000000u || e >= SNC_GRAM_END) continue;
            u32 it = r32(e + 0xAF4), us = r32(e + 0x190);
            if (it != was[k][0] || us != was[k][1]) { fprintf(stderr, "heldlog: field %llu racer %u (%s) item %u uses %u%c", (unsigned long long)vi_time60(), r32(e + 0xA90), r32(e + 0xAA8) == 1 ? "human" : "ai", it, us, 10); was[k][0] = it; was[k][1] = us; } }
    }
    if (getenv("SNC_STARTLOG") && level()) {          /* (tests) this PC's kart every 10 fields until the race runs */
        u32 lv = level(), me = racer_of_player(my_number()); float kp[3];
        static u32 done_lv; static u64 n;
        bool racing = r32(lv + 280) == LEVEL_STATES + 12u * 12u;
        static float p0[3]; static bool moved; static u32 st0 = 99, lvs;
        if (lvs != lv) { lvs = lv; moved = false; st0 = 99; n = 0; p0[0] = 1e9f; }
        if (done_lv != lv && me && kart_pos(me, kp)) {
            if (p0[0] == 1e9f && n > 30) { p0[0] = kp[0]; p0[1] = kp[1]; p0[2] = kp[2]; }
            u32 st = r32(me + 0xAA0);
            if (st != st0) { fprintf(stderr, "startlog: %s field %llu: racer status %u%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), st, 10); st0 = st; }
            if (!moved && p0[0] != 1e9f && fabsf(kp[0] - p0[0]) + fabsf(kp[2] - p0[2]) > 0.5f) {
                moved = true; fprintf(stderr, "startlog: %s field %llu: kart moved (%.2f %.2f) status %u%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), kp[0] - p0[0], kp[2] - p0[2], st, 10); }
            n++;
        }
        if (racing && done_lv != lv && n > 2000) done_lv = lv;
    }
    {   static u32 l0 = 1, l1 = 1;                    /* the level switch request (0x800721A4: +0 on, +4 time left) */
        u32 o = r32(0x80303F38u);
        if (o >= 0x80000000u && o < SNC_GRAM_END && (r32(o) != l0 || (r32(o + 4) != l1 && r32(o)))) {
            if (r32(o) != l0 || r32(o + 4) == 0 || l1 == 1) fprintf(stderr, "netmgr: switch request %08X: %08X %08X%c", o, r32(o), r32(o + 4), 10);
            l0 = r32(o); l1 = r32(o + 4);
        } }
    {   static u32 lr = 7;                             /* the main loop's "level running" word (0x803C26E4 +2076) */
        u32 v = r32(0x803C2F00u);
        if (v != lr) { lr = v; fprintf(stderr, "netmgr: level running %u (field %llu)%c", v, (unsigned long long)vi_fields_now(), 10); } }
    {   static u32 lg_ = 0xFFFF;                       /* the game controller's state (+84; 12 = level complete) */
        u32 gc = first_of(0x802ACD90u), v = gc ? r32(gc + 84) : 0xFFFE;
        if (v != lg_) { lg_ = v; fprintf(stderr, "netmgr: game controller %08X state %d (field %llu, guest %.2f s, wall %.2f s)%c", gc, (int)v, (unsigned long long)vi_fields_now(), (double)g_m.cycles / CPU_HZ, (double)SDL_GetTicksNS() / 1e9, 10); } }
    u32 lv = level();
    static u32 last_lv; static int last_st = -2; static u32 last_ps[8];
    if (lv != last_lv) { last_lv = lv; last_st = -2; memset(last_ps, 0xFF, sizeof last_ps); if (lv) fprintf(stderr, "netmgr: level %08X%c", lv, 10); }
    if (!lv) return;
    int st = (int)((r32(lv + 272) - LEVEL_STATES) / 12u);
    if (st != last_st) { fprintf(stderr, "netmgr: level state %d (tick %u)%c", st, r32(0x803EE16Cu), 10); last_st = st; }
    {   static u32 last2 = 1;                          /* the second state machine (+280: the race's end, same table) */
        u32 s2 = r32(lv + 280);
        if (s2 != last2) { last2 = s2; fprintf(stderr, "netmgr: level sub state %d (%08X, tick %u)%c",
                                               s2 ? (int)((s2 - LEVEL_STATES) / 12u) : -1, s2, r32(0x803EE16Cu), 10); } }
    u32 list = lv + 616;
    for (int k = 0; k < 8; k++) {
        u32 e = r32(list + 4u * (u32)k);
        if (e < 0x80000000u || e >= SNC_GRAM_END || r32(e + 0xAA8) != 1) continue;
        static int aw = -1;                          /* SNC_AUTOWIN (tests) on the host: every human on its last lap */
        if (aw < 0) aw = getenv("SNC_AUTOWIN") != NULL;
        if (aw && mode() == 5) { u32 laps = r32(e + 0xAD8); if (laps > 1 && laps < 10 && r32(e + 0xAD4) == 0 && r32(e + 0xAA0) == 1) w32(e + 0xAD4, laps - 1); }
        u32 ps = r32(e + 0xAA0);
        if (ps != last_ps[k]) { last_ps[k] = ps; fprintf(stderr, "netmgr: racer %d (player %d) state %u lap %u%c", k, (int)r32(e + 0xA90), ps, r32(e + 0xAD4), 10);
                                if (k == 0) { void net_log_karts(const char* why); net_log_karts(ps ? "go" : "grid"); } }
    }
}

/* ITEM BOXES (EntityPickup, class 0x802B0120; user 2026-11-25: "should not need the host to confirm"). The game takes a
   box only on the host (its collision object's Collision input 0x800449FC fires only there): a player got its item a
   round trip after driving through. Now a PLAYER takes the boxes its own kart drives through itself, at once: its kart
   (kart list +0x90) within BOX_R of an active box (state +0x94 = 0x802F70A0 / 0x802F70C4; position +0x80) -> the
   game's take 0x800439C8(box, its racer) in its own flow (no server context: nothing replicated; the item is rolled
   here by 0x800438F8 and kept in the box +0xE0, the taker's id in +0xE8) -> M_PICKUP (box, item) to the host. The
   HOST runs the same take for that player's racer as the server, the item forced to the player's (0x800438F8 hook:
   straight on to 0x80044050(box, item)), so every PC sees the box go and the host's copy holds the same item; and it
   skips its own takes for a remote player's racer (0x800439C8 hook). (The level's entities are at the same addresses
   on every PC.) */
enum { M_PICKUP = 0x26, M_FIRE = 0x2B, M_THROW = 0x2F };
#define PICKUP_CLASS 0x802B0120u
#define BOX_R 4.5f                              /* (the host's takes: 2.2 - 4.1 units from the kart) */
bool net_mgr_local_call_here(u32 fn, u32 a3, u32 a4, u32 a5);
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static u32 racer_of_player(int q) {                    /* player q's racer in the level's list (+616, 8) */
    u32 lv = level();
    if (!lv) return 0;
    for (int k = 0; k < 8; k++) {
        u32 e = r32(lv + 616 + 4u * (u32)k);
        if (e >= 0x80000000u && e < SNC_GRAM_END && r32(e + 0xAA8) == 1 && (int)r32(e + 0xA90) == q) return e;
    }
    return 0;
}
static bool kart_pos(u32 racer, float* p) {             /* its kart's origin (the kart list, as net.c karts()) */
    u32 base = r32(0x802B8980u);
    if (base < 0x80000000u || base >= SNC_GRAM_END) return false;
    u32 k0 = r32(base + 0xE8);
    if (k0 < 0x80000000u || k0 >= SNC_GRAM_END) return false;
    for (int n = 0; n < 8; n++) {
        u32 a = k0 + 0x980u * (u32)n;
        if (r32(a + 4) != 0x80344510u) break;
        u32 car = r32(a + 0x2EC);
        if (car >= 0x80000000u && car < SNC_GRAM_END && r32(car + 0x2E0) == racer) { p[0] = rfl(a + 0x90); p[1] = rfl(a + 0x94); p[2] = rfl(a + 0x98); return true; }
    }
    return false;
}
/* a box is up: +0xE4 = 1 and +0xEC = 0 (replicated: the same on a player's PC, where its state machine +0x94 does not
   run); its position: (+0xC) +0x74 on every PC (+0x80 only on the host); entity ids (+4) match between PCs, addresses
   do not (each PC loads the level itself) */
static bool box_active(u32 b) { return r32(b + 0xE4) == 1 && r32(b + 0xEC) == 0; }
static bool box_pos(u32 b, float* p) {
    u32 t = r32(b + 0xC);
    if (t < 0x80000000u || t >= SNC_GRAM_END) return false;
    p[0] = rfl(t + 0x74); p[1] = rfl(t + 0x78); p[2] = rfl(t + 0x7C);
    return true;
}
static u32 box_by_id(u32 id) {
    u32 head = PICKUP_CLASS + 112, n = r32(head);
    for (int guard = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && guard < 256; guard++, n = r32(n))
        if (r32(n - 44 + 4) == id) return n - 44;
    return 0;
}
static u32 g_pk_box, g_pk_ticks, g_force_racer, g_force_item = 0xFFFFFFFFu;
static bool g_pk_had;                           /* this racer held an item as its take began: the box gives it none */
static void pickup_tick(void) {
    if (mode() != 6 || !active() || !level()) { g_pk_box = 0; return; }
    u32 me = racer_of_player(my_number());
    if (!me) return;
    if (g_pk_box) {                                     /* (my take ran: the box says who took it and what) */
        u32 b = g_pk_box;
        if (!box_active(b) && r32(b + 0xE8) == r32(me + 4)) {
            /* (holding an item already: the box broke but gave nothing - the host is told item 0: it takes the box for
               everyone and gives its copy of this racer nothing; before, it gave one and this player's next fire
               press threw an item it never had here - user's test of Z: "clients still throw double the amount") */
            u32 w[2] = {r32(b + 4), g_pk_had ? 0u : r32(b + 0xE0)};
            send(M_PICKUP, 0, w, 2);
            if (w[1] >= 1 && w[1] <= 16) { g_my_item = w[1]; g_my_take_f = vi_time60(); }   /* (its own item now: item_tick) */
            if (lg()) fprintf(stderr, "netmgr: client: took box %08X (id %08X) here (item %u) - the host is told%c", b, w[0], w[1], 10);
            g_pk_box = 0;
        } else if (++g_pk_ticks > 600) g_pk_box = 0;
        return;
    }
    float p[3];
    bool kp = kart_pos(me, p);
    if (lg() && getenv("SNC_BOXLOG")) {             /* (tests) the nearest box now and then */
        static u64 last; u64 f = vi_time60();
        if (f - last >= 60) {
            last = f;
            u32 head = PICKUP_CLASS + 112, n = r32(head), best = 0; float bd = 1e9f; int cnt = 0;
            for (int guard = 0; kp && n != head && n >= 0x80000000u && n < SNC_GRAM_END && guard < 256; guard++, n = r32(n)) {
                u32 b = n - 44; cnt++;
                float bp[3]; if (!box_pos(b, bp)) continue;
                float dx = bp[0] - p[0], dy = bp[1] - p[1], dz = bp[2] - p[2], d = dx * dx + dy * dy + dz * dz;
                if (d < bd) { bd = d; best = b; }
            }
            {   u32 car = r32(me + 0xABC), pb = car >= 0x80000000u && car < SNC_GRAM_END ? r32(car + 0x114) : 0;
                if (pb >= 0x80000000u && pb < (SNC_GRAM_END - 0x1000u)) fprintf(stderr, "netmgr: client: car %08X body %08X at (%.1f %.1f %.1f)%c", car, pb, rfl(pb + 0x90), rfl(pb + 0x94), rfl(pb + 0x98), 10);
                u32 base = r32(0x802B8980u), k0 = base >= 0x80000000u && base < SNC_GRAM_END ? r32(base + 0xE8) : 0;
                for (int q = 0; k0 >= 0x80000000u && k0 < SNC_GRAM_END && q < 8; q++) { u32 a = k0 + 0x980u * (u32)q; if (r32(a + 4) != 0x80344510u) break;
                    u32 cr = r32(a + 0x2EC); fprintf(stderr, "  kart %d car %08X racer %08X at (%.1f %.1f %.1f)%c", q, cr, cr >= 0x80000000u && cr < SNC_GRAM_END ? r32(cr + 0x2E0) : 0, rfl(a + 0x90), rfl(a + 0x94), rfl(a + 0x98), 10); } }
            fprintf(stderr, "netmgr: client: racer %08X kart %s (%.1f %.1f %.1f), %d boxes, nearest %08X at %.1f up %d%c", me, kp ? "ok" : "NONE",
                    kp ? p[0] : 0, kp ? p[1] : 0, kp ? p[2] : 0, cnt, best, best ? sqrtf(bd) : -1.0f, best ? box_active(best) : -1, 10);
        }
    }
    if (!kp) return;
    u32 head = PICKUP_CLASS + 112, n = r32(head);
    for (int guard = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && guard < 256; guard++, n = r32(n)) {
        u32 b = n - 44;
        if (r32(b) != PICKUP_CLASS || !box_active(b)) continue;
        float bp[3]; if (!box_pos(b, bp)) continue;
        float dx = bp[0] - p[0], dy = bp[1] - p[1], dz = bp[2] - p[2];
        static float br = -1; if (br < 0) { const char* e = getenv("SNC_BOXR"); br = e && *e ? (float)atof(e) : BOX_R; }   /* (tests: a wider reach) */
        if (dx * dx + dy * dy + dz * dz > br * br) continue;
        if (net_mgr_local_call_here(0x800439C8u, b, me, 0)) {
            u32 cur = r32(me + 0xAF4);
            g_pk_box = b; g_pk_ticks = 0; g_pk_had = cur >= 1 && cur <= 16;
        }
        return;
    }
}
/* the host: M_PICKUP from player q. Queued, not tried once (user's test of Y: "Client can have the bug where his
   client thinks that it has a pixie dust but the client's item slot is empty"): the player's PC shows the item it
   rolled at once, but the host's give (the take 0x800439C8 -> 0x80055120 -> 0x8004C204: a racer that still holds an
   item takes none) refused while that racer still held its last item here - its use, sent another way, could come
   after the pickup - and a busy call dropped it. Now it waits (up to 3 s) until that racer's item slot is free here,
   and a busy call is tried again. */
static struct { int q; u32 id, item; u64 f; } g_pend[8];
void netmgr_pickup_from(int q, u32 id, u32 item) {
    int k = 0; for (int i = 0; i < 8; i++) { if (!g_pend[i].f) { k = i; break; } if (g_pend[i].f < g_pend[k].f) k = i; }
    g_pend[k].q = q; g_pend[k].id = id; g_pend[k].item = item; g_pend[k].f = vi_time60() | 1;
}
static void pickup_pending_tick(void) {
    if (mode() != 5 || !active() || !level()) { memset(g_pend, 0, sizeof g_pend); return; }
    u64 now = vi_time60();
    for (int i = 0; i < 8; i++) {
        if (!g_pend[i].f) continue;
        int q = g_pend[i].q; u32 r = racer_of_player(q), box = box_by_id(g_pend[i].id), item = g_pend[i].item;
        if (!r || !box) { if (lg()) fprintf(stderr, "netmgr: host: player %d's box id %08X / racer not here%c", q + 1, g_pend[i].id, 10); g_pend[i].f = 0; continue; }
        /* (ITEMS ARE THE PLAYER'S OWN, user 2026-11-28: "Client grabs an item box, the client gets the item immediately
           and sends the information to the host. It shouldn't need confirmation from the host": the host's copy of that
           racer gets no item here - the box goes for everyone; its copy gets the item from the player's fire, M_FIRE) */
        item = 0;
        if (!(item >= 1 && item <= 16)) {                         /* (it held an item: the box only goes, nobody gets one) */
            bool ok0 = net_mgr_local_call(0x800439C8u, box, 0, 0);
            if (!ok0 && now - g_pend[i].f <= 180) return;
            if (lg()) fprintf(stderr, "netmgr: host: player %d's box %08X taken - no item (it held one)%c", q + 1, box, 10);
            g_pend[i].f = 0;
            return;
        }
        u32 held = r32(r + 0xAF4);
        bool late = now - g_pend[i].f > 180;
        if (held >= 1 && held <= 16 && !late) continue;           /* (its last item still here: its use is on the way) */
        g_force_racer = r; g_force_item = item;
        bool ok = net_mgr_local_call(0x800439C8u, box, r, 0);
        if (!ok) { g_force_racer = 0; g_force_item = 0xFFFFFFFFu; if (!late) return; }   /* (busy: next tick) */
        if (lg()) fprintf(stderr, "netmgr: host: player %d took box %08X (item %u)%s%s%c", q + 1, box, item, ok ? "" : " - busy, lost",
                          held >= 1 && held <= 16 ? " (its last item still held here)" : "", 10);
        g_pend[i].f = 0;
        return;                                                   /* (one a tick: the forced item is one at a time) */
    }
}
bool netmgr_pickup_hook(CPUState* c, u32 a) {
    if (!active()) return false;
    u32 b = (u32)c->gpr[3], r = (u32)c->gpr[4];
    if (a == 0x800439C8 && mode() == 5) {             /* the host's take: not for a remote player's racer unless it said so */
        bool remote = r >= 0x80000000u && r < SNC_GRAM_END && r32(r + 0xAA8) == 1 && (int)r32(r + 0xA90) != my_number();
        if (remote && r != g_force_racer) {
            if (lg()) fprintf(stderr, "netmgr: host: box %08X by player %d's kart here - its own PC takes it%c", b, (int)r32(r + 0xA90) + 1, 10);
            return ret(c, 0);
        }
        return false;
    }
    if (a == 0x800438F8 && mode() == 5 && lg()) {         /* (tests) how far the taker's kart is from the box */
        float bp[3], kp[3];
        if (box_pos(b, bp) && kart_pos(r, kp))
            fprintf(stderr, "netmgr: host: box %08X taken by player %d at %.1f units%c", b, (int)r32(r + 0xA90) + 1,
                    sqrtf((bp[0] - kp[0]) * (bp[0] - kp[0]) + (bp[1] - kp[1]) * (bp[1] - kp[1]) + (bp[2] - kp[2]) * (bp[2] - kp[2])), 10);
    }
    if (a == 0x800438F8 && mode() == 6 && getenv("SNC_FORCEITEM") && r == racer_of_player(my_number())) {   /* (tests) the player's box item */
        c->gpr[4] = (u32)strtoul(getenv("SNC_FORCEITEM"), NULL, 0);
        c->pc = 0x80044050u;
        return true;
    }
    if (a == 0x800438F8 && mode() == 5 && r == g_force_racer && g_force_item != 0xFFFFFFFFu) {   /* the forced item */
        c->gpr[4] = g_force_item;
        g_force_item = 0xFFFFFFFFu; g_force_racer = 0;
        c->pc = 0x80044050u;                           /* (its last step: the box's item = r4; returns to the take) */
        return true;
    }
    return false;
}

/* PURPLE BOOSTS (EntityBoostTrigger, class 0x802AACC0; same request). A boost pad is an EntityAreaTrigger (class
   0x802B8F50) whose Enter (output 0) / Exit (1) are linked to a boost trigger's StartBoost (input 0, 0x8000FE90) /
   EndBoost (1, 0x80010028); the input takes the racer inside from the area's +0x114. Area triggers run only on the
   host, so a player's boost came a round trip late. Now a PLAYER tests its own kart against those areas (their shape
   is replicated: half sizes +0x70, the box's axes in the world +0x80 / +0x90 / +0xA0, centre +0xB0) and on entering /
   leaving sets +0x114 = its racer and runs StartBoost / EndBoost itself (no server context); the HOST skips those
   inputs when the racer inside is a remote player's. Links: entity +0x38 = per output a list of nodes (target at -8,
   input at -4 (u16), next at +0). */
#define AREA_CLASS 0x802B8F50u
#define BOOST_CLASS 0x802AACC0u
static u32 boost_of(u32 area, int out) {            /* the boost trigger the area's output `out` feeds (input = out), 0 none */
    u32 lst = r32(area + 0x38);
    if (lst < 0x80000000u || lst >= SNC_GRAM_END) return 0;
    u32 node = r32(lst + 8u * (u32)out);
    for (int g = 0; node >= 0x80000000u && node < SNC_GRAM_END && g < 32; g++, node = r32(node)) {
        u32 t = r32(node - 8);
        u16 in = (u16)(r32(node - 4) >> 16);
        if (t >= 0x80000000u && t < SNC_GRAM_END && r32(t) == BOOST_CLASS && in == (u16)out) return t;
    }
    return 0;
}
static bool in_area(u32 a, const float* p, float margin) {
    float d[3] = {p[0] - rfl(a + 0xB0), p[1] - rfl(a + 0xB4), p[2] - rfl(a + 0xB8)};
    for (int i = 0; i < 3; i++) {
        u32 row = a + 0x80 + 16u * (u32)i;
        float l = d[0] * rfl(row) + d[1] * rfl(row + 4) + d[2] * rfl(row + 8);
        if (fabsf(l) > rfl(a + 0x70 + 4u * (u32)i) + margin) return false;
    }
    return true;
}
static float kart_speed(u32 racer) {                 /* (tests) its kart's speed: the kart list's +0x1F0 vector */
    u32 base = r32(0x802B8980u), k0 = base >= 0x80000000u && base < SNC_GRAM_END ? r32(base + 0xE8) : 0;
    for (int n = 0; k0 >= 0x80000000u && k0 < SNC_GRAM_END && n < 8; n++) {
        u32 a = k0 + 0x980u * (u32)n;
        if (r32(a + 4) != 0x80344510u) break;
        u32 car = r32(a + 0x2EC);
        if (car >= 0x80000000u && car < SNC_GRAM_END && r32(car + 0x2E0) == racer)
            return sqrtf(rfl(a + 0x1F0) * rfl(a + 0x1F0) + rfl(a + 0x1F4) * rfl(a + 0x1F4) + rfl(a + 0x1F8) * rfl(a + 0x1F8));
    }
    return -1;
}
static u32 g_probe_r; static u64 g_probe_at; static float g_probe_v;
void netmgr_probe(u32 r) { if (!g_probe_at) { g_probe_r = r; g_probe_at = vi_time60() + 30; g_probe_v = kart_speed(r); } }
static void probe_tick(void) {
    if (!g_probe_at || vi_time60() < g_probe_at) return;
    fprintf(stderr, "netmgr: host: player %d's speed %.1f at the pad, %.1f half a second later; boost flags %X count %u%c", (int)r32(g_probe_r + 0xA90) + 1, g_probe_v,
            kart_speed(g_probe_r), r32(g_probe_r + 0xAB8), r32(g_probe_r + 0x174), 10);
    g_probe_at = 0;
}
static void boost_tick(void) {
    static u32 inside[32]; static int ninside; static u32 for_lv;
    probe_tick();
    if (getenv("SNC_PADLIST") && level() && active()) {       /* (tests) each boost pad: id, centre, half sizes, once 10 s into the level */
        static u64 t0; static u32 lvp; if (lvp != level()) { lvp = level(); t0 = vi_time60(); }
        if (vi_time60() - t0 == 600) {
            u32 hd = AREA_CLASS + 112, nn = r32(hd);
            for (int g = 0; nn != hd && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 512; g++, nn = r32(nn)) {
                u32 a = nn - 44, b = boost_of(a, 0); if (!b) continue;
                fprintf(stderr, "padlist: %s area id %08X centre (%.1f %.1f %.1f) half (%.1f %.1f %.1f) attached %08X%c", mode() == 5 ? "host" : "client", r32(a + 4),
                        rfl(a + 0xB0), rfl(a + 0xB4), rfl(a + 0xB8), rfl(a + 0x70), rfl(a + 0x74), rfl(a + 0x78), r32(a + 0x40), 10);
            }
        }
    }
    static u64 probe_at; static float probe_v;
    if (probe_at && vi_time60() >= probe_at) {
        u32 me0 = racer_of_player(my_number());
        if (lg()) fprintf(stderr, "netmgr: client: speed %.1f at the pad, %.1f half a second later; boost flags %X count %u%c", probe_v, me0 ? kart_speed(me0) : -1,
                          me0 ? r32(me0 + 0xAB8) : 0, me0 ? r32(me0 + 0x174) : 0, 10);
        probe_at = 0;
    }
    u32 lv = level();
    if (mode() != 6 || !active() || !lv) { ninside = 0; return; }
    if (lv != for_lv) { for_lv = lv; ninside = 0; }
    u32 me = racer_of_player(my_number());
    {   static long jt = -2; if (jt == -2) { const char* e = getenv("SNC_JUMPTEST"); jt = e && *e ? atol(e) : -1; }   /* (tests) a jump pad's boost here at field n */
        static u64 jf; u64 f = vi_time60();
        if (jt > 0 && me && f == (u64)jt) {
            u32 hd = AREA_CLASS + 112, nn = r32(hd);
            for (int g = 0; nn != hd && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 512; g++, nn = r32(nn)) {
                u32 a = nn - 44, b = boost_of(a, 0);
                if (!b || !r32(b + 0x68)) continue;
                w32(a + 0x114, me);
                net_mgr_local_call_here(0x8000FE90u, b, a, 0);
                jf = f;
                fprintf(stderr, "jumptest: jump pad %08X (trigger %08X, frame %08X) started here, speed %.1f%c", a, b, r32(b + 0x68), kart_speed(me), 10);
                break;
            }
        }
        if (jf && me && f > jf && f - jf <= 60 && (f - jf) % 10 == 0) { float kp[3]; kart_pos(me, kp);
            fprintf(stderr, "jumptest: +%llu speed %.1f at (%.1f %.1f %.1f)%c", (unsigned long long)(f - jf), kart_speed(me), kp[0], kp[1], kp[2], 10); }
    }
    float p[3];
    if (!me || !kart_pos(me, p)) return;
    u32 head = AREA_CLASS + 112, n = r32(head);
    if (lg() && getenv("SNC_BOXLOG")) {
        static u64 last; u64 f = vi_time60();
        if (f - last >= 60) { last = f; float bd = 1e9f; u32 best = 0; int np = 0;
            for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 512; g++, n = r32(n)) {
                u32 a = n - 44; if (!boost_of(a, 0)) continue; np++;
                float dx = rfl(a + 0xB0) - p[0], dy = rfl(a + 0xB4) - p[1], dz = rfl(a + 0xB8) - p[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
                if (d < bd) { bd = d; best = a; } }
            fprintf(stderr, "netmgr: client: %d boost pads, nearest %08X at %.1f%c", np, best, bd, 10);
            n = r32(head); } }
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 512; g++, n = r32(n)) {
        u32 a = n - 44, b = boost_of(a, 0);
        if (!b) continue;
        int k = -1;
        for (int i = 0; i < ninside; i++) if (inside[i] == a) k = i;
        bool now = in_area(a, p, k >= 0 ? 1.5f : 1.0f);
        if (now == (k >= 0)) continue;
        u32 fn = now ? 0x8000FE90u : 0x80010028u, t = now ? b : boost_of(a, 1);
        if (!t) t = b;
        w32(a + 0x114, me);
        if (!net_mgr_local_call_here(fn, t, a, 0)) return;        /* (busy: next tick) */
        if (now) { if (ninside < 32) inside[ninside++] = a; if (!probe_at) { probe_at = vi_time60() + 30; probe_v = kart_speed(me); } }
        else inside[k] = inside[--ninside];
        if (lg()) fprintf(stderr, "netmgr: client: boost pad %08X (%s) here%c", a, now ? "in" : "out", 10);
        return;
    }
}
bool netmgr_boost_hook(CPUState* c, u32 a) {        /* the host: a remote player's own PC runs its boosts */
    if (!active() || mode() != 5) return false;
    u32 area = (u32)c->gpr[4], r = area >= 0x80000000u && area < SNC_GRAM_END ? r32(area + 0x114) : 0;
    if (lg() && a == 0x8000FE90 && r >= 0x80000000u && r < SNC_GRAM_END && r32(r) == 0x802B05D0u) { extern void netmgr_probe(u32 r); netmgr_probe(r); }
    if (lg() && getenv("SNC_BOXLOG")) fprintf(stderr, "netmgr: host: boost %s trigger %08X area %08X (class %08X, from %08X) racer %08X (player %d)%c", a == 0x8000FE90 ? "start" : "end",
                                             (u32)c->gpr[3], area, area >= 0x80000000u && area < SNC_GRAM_END ? r32(area) : 0, (u32)c->lr, r,
                                             r >= 0x80000000u && r < SNC_GRAM_END ? (int)r32(r + 0xA90) + 1 : 0, 10);
    if (r < 0x80000000u || r >= SNC_GRAM_END || r32(r) != 0x802B05D0u || r32(r + 0xAA8) != 1 || (int)r32(r + 0xA90) == my_number()) return false;
    if (lg()) fprintf(stderr, "netmgr: host: boost %s for player %d's kart here - its own PC does it%c", a == 0x8000FE90 ? "start" : "end", (int)r32(r + 0xA90) + 1, 10);
    return ret(c, 0);
}

/* BREAKABLES (EntitySimpleDestructible, class 0x802B1700): position = its collision object (+0x124) -> +0x244 -> +0
   (the same on every PC); broken = +0x120 != 0 (replicated). Study: the karts' distances at the host's Destroy. */
static bool break_pos(u32 d, float* p) {
    u32 o = r32(d + 0x124), b = o >= 0x80000000u && o < SNC_GRAM_END ? r32(o + 0x244) : 0;
    if (b < 0x80000000u || b >= SNC_GRAM_END) return false;
    p[0] = rfl(b); p[1] = rfl(b + 4); p[2] = rfl(b + 8);
    return true;
}
bool netmgr_break_hook(CPUState* c, u32 a) {
    (void)a;
    if (!lg() || !active()) return false;
    u32 d = (u32)c->gpr[3];
    float bp[3];
    if (d < 0x80000000u || d >= SNC_GRAM_END || r32(d) != 0x802B1700u || !break_pos(d, bp)) return false;
    char buf[256]; int k = 0;
    for (int q = 0; q < 8 && k < 200; q++) {
        u32 r = 0, lv = level();
        for (int j = 0; lv && j < 8; j++) { u32 e = r32(lv + 616 + 4u * (u32)j); if (e >= 0x80000000u && e < SNC_GRAM_END && (int)r32(e + 0xA90) == q) r = e; }
        float p[3];
        if (!r || !kart_pos(r, p)) continue;
        k += snprintf(buf + k, sizeof buf - (size_t)k, " p%d %.1f", q + 1, sqrtf((p[0] - bp[0]) * (p[0] - bp[0]) + (p[1] - bp[1]) * (p[1] - bp[1]) + (p[2] - bp[2]) * (p[2] - bp[2])));
    }
    buf[k] = 0;
    fprintf(stderr, "netmgr: %s: breakable %08X (id %08X, broken %u) destroyed from %08X; karts:%s%c", mode() == 5 ? "host" : "client", d, r32(d + 4), r32(d + 0x120), (u32)c->lr, buf, 10);
    return false;
}

/* BREAKABLES LOCAL (same request): a PLAYER breaks a breakable its own kart reaches (within BREAK_R of its position)
   at once - the game's Destroy 0x80059E84 here (no server context; it acts only while +0x120 is 0, so the host's
   later one does nothing) - and tells the host (M_BREAK, entity id), which destroys it as the server for everyone. */
enum { M_BREAK = 0x27 };
#define BREAK_CLASS 0x802B1700u
#define BREAK_R 3.5f
static u32 g_brk_pending, g_brk_ticks;
static void enemy_watch(void);
static void ctl_watch(void) {
    enemy_watch();                        /* SNC_CTLWATCH (tests): a player's own controller, what changes */
    static int on = -1; if (on < 0) on = getenv("SNC_CTLWATCH") != NULL;
    if (!on || mode() != 6 || !active()) return;
    static u64 last; static u8 prev[0x200]; static u32 pc;
    u64 f = vi_time60(); if (f - last < 30) return; last = f;
    u32 me = racer_of_player(my_number()), ctl = me ? r32(me + 0xB28) : 0;
    if (ctl < 0x80000000u || ctl >= (SNC_GRAM_END - 0x200u)) return;
    const u8* cur = g_m.cpu->ram + (ctl - 0x80000000u);
    if (ctl == pc) {
        char buf[400]; int k = 0;
        for (u32 o = 0; o < 0x200 && k < 360; o += 4)
            if (memcmp(cur + o, prev + o, 4)) k += snprintf(buf + k, sizeof buf - (size_t)k, " +%X=%08X", o, r32(ctl + o));
        if (k) fprintf(stderr, "ctlwatch: field %llu:%s%c", (unsigned long long)f, buf, 10);
    }
    memcpy(prev, cur, sizeof prev); pc = ctl;
}
static void item_watch(void) {                       /* SNC_ITEMLOG (tests): this PC's racer's item slot +0xAF4 changes */
    static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
    if (!on || !active() || !level()) return;
    static u32 last = 0xFFFFFFFFu, lastbar;
    u32 me = racer_of_player(my_number());
    if (!me) return;
    u32 it = r32(me + 0xAF4), bar = r32(me + 0xAF0);
    if (it != last) { fprintf(stderr, "itemlog: %s field %llu: item %u -> %u (bar %08X)%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), last, it, bar, 10); last = it; }
    (void)lastbar;
}
static void break_tick(void) {
    ctl_watch(); item_watch();
    if (mode() != 6 || !active() || !level()) { g_brk_pending = 0; return; }
    if (g_brk_pending) {                                /* (my Destroy queued: wait until it ran) */
        if (r32(g_brk_pending + 0x120) != 0 || ++g_brk_ticks > 600) g_brk_pending = 0;
        return;
    }
    u32 me = racer_of_player(my_number());
    float p[3];
    if (!me || !kart_pos(me, p)) return;
    u32 head = BREAK_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n)) {
        u32 d = n - 44;
        float bp[3];
        if (r32(d) != BREAK_CLASS || r32(d + 0x120) != 0 || !break_pos(d, bp)) continue;
        float dx = bp[0] - p[0], dy = bp[1] - p[1], dz = bp[2] - p[2];
        static float rr = -1;                          /* SNC_BREAK_R=units (tests): a wider reach */
        if (rr < 0) { const char* e = getenv("SNC_BREAK_R"); rr = e && *e ? (float)atof(e) : BREAK_R; }
        if (dx * dx + dy * dy + dz * dz > rr * rr) continue;
        if (!net_mgr_local_call_here(0x80059E84u, d, 0, 0)) return;
        u32 w[1] = {r32(d + 4)};
        send(M_BREAK, 0, w, 1);
        g_brk_pending = d; g_brk_ticks = 0;             /* (not again before the call runs) */
        if (lg()) fprintf(stderr, "netmgr: client: broke %08X (id %08X) here - the host is told%c", d, w[0], 10);
        return;
    }
}
void netmgr_break_from(int q, u32 id) {
    u32 head = BREAK_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n)) {
        u32 d = n - 44;
        if (r32(d + 4) != id) continue;
        bool ok = r32(d + 0x120) == 0 && net_mgr_local_call(0x80059E84u, d, 0, 0);
        if (lg()) fprintf(stderr, "netmgr: host: player %d broke %08X%s%c", q + 1, d, ok ? "" : " (broken already / busy)", 10);
        return;
    }
}

/* the host: a remote player's racer bumped (24 / 25) or hitting the world (23) here is its own PC's business (its kart
   is where that PC has it, not where this copy is); called from behaviours.c's hook of the hit handler 0x800508B8 */
static u32 spin_of_area(u32 a);                       /* (spin patches, below) */
static bool level_patch(u32 e);
bool netmgr_hit_skip(u32 victim, u32 attacker, u32 type) {
    if (active() && mode() == 6 && attacker >= 0x80000000u && attacker < SNC_GRAM_END && (r32(attacker + 4) >> 29)) {
        static u32 n; if (lg() && ++n <= 20) fprintf(stderr, "netmgr: client: hit %u by a local item copy %08X skipped (the host's copy hits)%c", type, attacker, 10);
        return true;                                  /* (a player's local item copy: the host's copy of it does the hits) */
    }
    if (!active() || mode() != 5 || victim < 0x80000000u || victim >= SNC_GRAM_END) return false;
    if (type == 0 && level_patch(spin_of_area(attacker)) && r32(victim + 0xAA8) == 1 && (int)r32(victim + 0xA90) != my_number()) {
        static u32 ns; if (lg() && ++ns <= 20) fprintf(stderr, "netmgr: host: spin patch on player %d's kart here - its own PC does it%c", (int)r32(victim + 0xA90) + 1, 10);
        return true;                                  /* (a spin patch: the player's PC tests its own kart, spin_tick) */
    }
    if (type != 24 && type != 25) return false;       /* (kart bumps; world hits 23 still come from here) */
    if (r32(victim + 0xAA8) != 1 || (int)r32(victim + 0xA90) == my_number()) return false;
    static u32 n; if (lg() && ++n <= 20) fprintf(stderr, "netmgr: host: hit %u on player %d's kart here - its own PC does it%c", type, (int)r32(victim + 0xA90) + 1, 10);
    return true;
}

/* SPIN PATCHES (EntitySpinoutTrigger, class 0x802B1BB0; level editor Phase 5 online check, 2026-12-03). A spin patch
   is an EntityAreaTrigger (its +0xC4, owner [area +0x18] - 12) whose Enter runs the trigger's 0x8005B688 -> the hit
   handler 0x800508B8 (racer, area, 0 = HITBYSPINOUTTRIGGER, 1, 0, 0) on the racer inside; on = flags +8 bit 0 (set by
   its Activate input 0x8005B94C, cleared by Deactivate 0x8005B9B4; both on the area too; a patch on from the start
   is set at load without the input, and on a player's PC it stays off). Area triggers run only on the host, and a
   remote player's PC never spun its kart (trial/editor/pair_p5spin); a patch turned on by the level's logic (a smashed
   postbox, a timer) was on only on the host - the flag is not replicated. Now:
   - the HOST sends each patch's on / off to the players (M_SPIN: entity id, on) when it changes and all of them every
     2 s (a player still loading the level misses one), and they run the same input on their copy;
   - a PLAYER tests its own kart against the areas of the spin patches that are on (as its boost pads) and on entering
     runs the hit on its own racer here (no server context; net.c gives the hit handler its r6 = 1);
   - the HOST skips such a hit on a remote player's kart, should its area see one (its own PC does it).
   Only the track's own patches: those there within 60 fields of the first one seen in the level (an item's spin
   trigger, made in the race, is the host's business as before).
   OFF unless SNC_SPINSYNC=1 (2026-12-03): rechecked, the host's area DOES see a remote player's kart (its copy) and
   its hit reaches that player's PC (trial/editor/pair_p5spin: the joining kart spun on both patches; the "no spin"
   kart was the host's own, driving beside the patch). This only makes it earlier; its client side never fired in a
   test (the joining kart's test driving got stuck before the patches) and the host's skip would take away the working
   path, so it stays off until it is tested. */
#define SPIN_CLASS 0x802B1BB0u
enum { M_SPIN = 0x2E };
static u32 spin_of_area(u32 a) {                      /* the spin patch an area trigger belongs to, 0 none */
    if (a < 0x80000000u || a >= SNC_GRAM_END || r32(a) != AREA_CLASS) return 0;
    u32 o = r32(a + 0x18) - 12;
    return o >= 0x80000000u && o < SNC_GRAM_END && r32(o) == SPIN_CLASS && r32(o + 0xC4) == a ? o : 0;
}
static u32 g_sp_ids[64], g_sp_lv; static int g_sp_n; static u64 g_sp_first;
static void spin_scan(u32 lv) {                       /* the track's own patches (ids), this PC */
    if (lv != g_sp_lv) { g_sp_lv = lv; g_sp_n = 0; g_sp_first = 0; }
    if (g_sp_first && vi_time60() - g_sp_first > 60) return;
    u32 head = SPIN_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n)) {
        u32 e = n - 44, id = r32(e + 4);
        if (spin_of_area(r32(e + 0xC4)) != e) continue;
        if (!g_sp_first) g_sp_first = vi_time60() | 1;
        bool known = false;
        for (int i = 0; i < g_sp_n; i++) known |= g_sp_ids[i] == id;
        if (!known && g_sp_n < 64) g_sp_ids[g_sp_n++] = id;
    }
}
static bool level_patch(u32 e) {
    if (!e || g_sp_lv != level()) return false;
    for (int i = 0; i < g_sp_n; i++) if (g_sp_ids[i] == r32(e + 4)) return true;
    return false;
}
u32 netmgr_spin_of(u32 id) {                          /* the spin patch with this entity id here, 0 none */
    u32 head = SPIN_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n))
        if (r32(n - 44 + 4) == id) return n - 44;
    return 0;
}
static void spin_host_tick(u32 lv) {                  /* the host: the patches' on / off to the players */
    static u32 ids[64], ons[64]; static int nk; static u32 for_lv; static u64 last_all;
    if (lv != for_lv) { for_lv = lv; nk = 0; last_all = vi_time60(); }
    bool all = vi_time60() - last_all >= 120;
    if (all) last_all = vi_time60();
    u32 head = SPIN_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n)) {
        u32 e = n - 44, id = r32(e + 4), on = r32(e + 8) >> 16 & 1;
        if (!level_patch(e)) continue;
        int k = -1;
        for (int i = 0; i < nk; i++) if (ids[i] == id) k = i;
        if (k < 0) { if (nk >= 64) continue; k = nk++; ids[k] = id; ons[k] = 2; }
        if (on == ons[k] && !all) continue;
        u32 w[2] = {id, on};
        send(M_SPIN, 0, w, 2);
        if (lg() && on != ons[k]) fprintf(stderr, "netmgr: host: spin patch %08X (id %08X) %s - the players are told%c", e, id, on ? "on" : "off", 10);
        ons[k] = on;
    }
}
static void spin_tick(void) {
    static u32 inside[16]; static int ninside; static u32 for_lv;
    u32 lv = level();
    {   static int on = -1; if (on < 0) { const char* e = getenv("SNC_SPINSYNC"); on = e && strcmp(e, "0"); }   /* (OFF unless SNC_SPINSYNC=1: see above) */
        if (!on) return; }
    if (active() && lv) spin_scan(lv);
    if (mode() == 5 && active() && lv) { spin_host_tick(lv); return; }
    if (mode() != 6 || !active() || !lv) { ninside = 0; return; }
    if (lv != for_lv) { for_lv = lv; ninside = 0; }
    u32 me = racer_of_player(my_number());
    float p[3];
    if (!me || !kart_pos(me, p)) return;
    u32 head = SPIN_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 256; g++, n = r32(n)) {
        u32 e = n - 44, a = r32(e + 0xC4);
        if (spin_of_area(a) != e || !level_patch(e)) continue;
        if (lg()) { static u32 shown[16]; static int nsh; bool s = false;
            for (int i = 0; i < nsh; i++) s |= shown[i] == e;
            if (!s && nsh < 16) { shown[nsh++] = e;
                fprintf(stderr, "netmgr: client: spin patch %08X area %08X centre (%.1f %.1f %.1f) half (%.1f %.1f %.1f) flags %04X / %04X%c", e, a,
                        rfl(a + 0xB0), rfl(a + 0xB4), rfl(a + 0xB8), rfl(a + 0x70), rfl(a + 0x74), rfl(a + 0x78), r32(e + 8) >> 16, r32(a + 8) >> 16, 10); } }
        int k = -1;
        for (int i = 0; i < ninside; i++) if (inside[i] == a) k = i;
        bool on = (r32(e + 8) >> 16 & 1) && (r32(a + 8) >> 16 & 1);
        bool now = on && in_area(a, p, k >= 0 ? 1.5f : 1.0f);
        if (now == (k >= 0)) continue;
        if (now) {
            if (!net_mgr_local_call_here(0x800508B8u, me, a, 0)) return;   /* (busy: next tick) */
            if (ninside < 16) inside[ninside++] = a;
        } else inside[k] = inside[--ninside];
        if (lg()) fprintf(stderr, "netmgr: client: spin patch %08X (%s) here at (%.1f %.1f %.1f)%c", e, now ? "in: spun" : "out", p[0], p[1], p[2], 10);
        return;
    }
}

/* (tests, SNC_NETMGR_LOG) which boost call a pad makes: 0x8004DBB0 (racer, f1 speed) / 0x8004DEA4 (racer, r4) */
bool netmgr_boostcall_hook(CPUState* c, u32 a) {
    if (!lg() || !active()) return false;
    u32 r = (u32)c->gpr[3];
    fprintf(stderr, "netmgr: %s: boost call %08X racer player %d (f1 %.1f r4 %08X)%c", mode() == 5 ? "host" : "client", a,
            r >= 0x80000000u && r < SNC_GRAM_END ? (int)r32(r + 0xA90) + 1 : 0, c->fpr[1], (u32)c->gpr[4], 10);
    return false;
}

/* A PLAYER'S BOOST (event 31 to its racer: 0x8004DEA4 sends it as a networked event, 0x8015DC90). On a player's PC
   that only went to the host (which leaves a remote player's pads to its PC): the boost never happened (user's test
   of Q: "the client's purple boost don't work at all now"). For its own racer it runs here, the server's handler
   0x8015DD2C with the same arguments, and is not sent. */
/* A PLAYER'S OWN ITEM USE (ITEMS LOCAL): on a player's PC the networked event call only SENDS a non-local entity's
   event to the host (0x8015DC90 -> 0x80164FC8); it runs there and comes back a round trip later. The events this PC's
   own local calls (its fire, its box take, its throws: calls to its own inbox) raise for its racer / car (the item's
   effects: 0x3F fairy dust, 0x39 swamp gas, 0x26 / 0x27 / 0x2C used, 0x25 given ...) run here at once (the local
   handler 0x8015DBCC) and are not sent - the host makes its own when it runs that use; that copy, coming back, is not
   run again here (netmgr_echo_skip, within 2.5 s, once). */
typedef struct { u32 id; u8 ev; u64 f; } LocalEv;
static LocalEv g_lev[32];
bool netmgr_echo_skip(u32 id, u8 ev) {
    u64 now = vi_time60();
    for (int i = 0; i < 32; i++) {
        LocalEv* x = &g_lev[i];
        if (!x->f || x->id != id || x->ev != ev) continue;
        if (now - x->f > 150) { x->f = 0; continue; }
        static u32 n; if (lg() && ++n <= 40) fprintf(stderr, "netmgr: client: the host's event %X of %08X not run again (it ran here %llu fields ago)%c", ev, id, (unsigned long long)(now - x->f), 10);
        x->f = 0;
        return true;
    }
    return false;
}
u32 netmgr_own_racer(void) { return mode() == 6 && active() && level() ? racer_of_player(my_number()) : 0; }
bool netmgr_netevent_hook(CPUState* c) {
    if (c->gpr[4] == 38 && mode() == 6 && active() && net_ent_from() == my_number() && (u32)c->gpr[3] == racer_of_player(my_number())) {
        extern void netmgr_own_used(u32 r); netmgr_own_used((u32)c->gpr[3]);   /* (the game took this PC's fire press) */
    }
    if (mode() == 6 && active() && c->gpr[4] != 31 && net_ent_from() == my_number()) {
        u32 me = racer_of_player(my_number()), e = (u32)c->gpr[3];
        if (me && (e == me || e == r32(me + 0xABC))) {
            if (c->gpr[4] != 0x28) {                     /* (not the item update's per-field "in use": the host's are dropped, net.c) */
                int k = 0; for (int i = 1; i < 32; i++) if (g_lev[i].f < g_lev[k].f) k = i;
                g_lev[k].id = r32(e + 4); g_lev[k].ev = (u8)c->gpr[4]; g_lev[k].f = vi_time60() | 1;
            }
            static u32 n; if (c->gpr[4] != 0x28 && ((lg() && ++n <= 40) || getenv("SNC_ITEMLOG"))) fprintf(stderr, "netmgr: client: field %llu: own %s event %X from a local use run here%c", (unsigned long long)vi_time60(), e == me ? "racer" : "car", (u32)c->gpr[4], 10);
            c->pc = 0x8015DBCCu;
            return true;
        }
    }
    if (mode() == 6 && active() && lg() && net_ent_from() == 0) {   /* (debug logs: the host's events to this PC's racer / car -
                                                                      Dragon's Lair lava respawns stacked speed, user's test of Y) */
        u32 me = racer_of_player(my_number()), e = (u32)c->gpr[3];
        static u32 n;
        if (me && (e == me || e == r32(me + 0xABC)) && ++n <= 400)
            fprintf(stderr, "netmgr: client: field %llu: the host's event %X to own %s (speed %.1f)%c", (unsigned long long)vi_time60(), (u32)c->gpr[4],
                    e == me ? "racer" : "car", kart_speed(me), 10);
    }
    if (mode() != 6 || !active() || c->gpr[4] != 31) return false;
    u32 me = racer_of_player(my_number());
    if (!me || (u32)c->gpr[3] != me) return false;
    static u32 n; if (lg() && ++n <= 20) fprintf(stderr, "netmgr: client: own boost (event 31) run here%c", 10);
    /* the CLIENT handler 0x8015DBCC (the racer's event 31: its car launched along the pad's jump frame - Mountain
       Pass's purple pad at the start); the server one (0x8015DD2C, used before) left the kart frozen on the pad
       (user's test of R: "Purple boosts still don't work on the client at all"; SNC_JUMPTEST measured it) */
    static int h = -1; if (h < 0) { const char* e = getenv("SNC_EV31"); h = e && *e == 's' ? 0 : 1; }   /* (tests: s = the server handler) */
    c->pc = h ? 0x8015DBCCu : 0x8015DD2Cu;
    return true;
}

/* SNC_ENEMYWATCH (tests): every half second, each knight / ghost: which words of its first 0x600 bytes changed */
static void enemy_poke(void) {                       /* SNC_ENEMYPOKE=hexoff (tests): the 2nd patroller's body +off = (100 100 100) */
    static long off = -2; if (off == -2) { const char* e = getenv("SNC_ENEMYPOKE"); off = e && *e ? strtol(e, NULL, 16) : -1; }
    if (off < 0 || !active() || !level()) return;
    u32 head = 0x802AFC70u + 112, n = r32(head);
    if (n == head || n < 0x80000000u || n >= SNC_GRAM_END) return;
    n = r32(n);
    if (n == head || n < 0x80000000u || n >= SNC_GRAM_END) return;
    u32 p = n - 44, b = r32(p + 0x110), dyn = r32(p + 0x50), pb = dyn >= 0x80000000u && dyn < SNC_GRAM_END ? r32(dyn + 0x114) : 0;
    if (b < 0x80000000u || b >= (SNC_GRAM_END - 0x1000u)) return;
    float v = 100.0f; u32 u; memcpy(&u, &v, 4);
    u32 tgt = off >= 0x1000 ? pb : b; u32 o2 = (u32)off & 0xFFF;      /* (+0x1000: the physics body, dyn +0x114) */
    if (tgt >= 0x80000000u && tgt < (SNC_GRAM_END - 0x1000u)) { w32(tgt + o2, u); w32(tgt + o2 + 4, u); w32(tgt + o2 + 8, u); }
    static u64 last; u64 f = vi_time60();
    if (f - last >= 60) { last = f; u32 bones = r32(b + 0x44);
        bool okb = bones >= 0x80000000u && bones < (SNC_GRAM_END - 0x1000u);
        fprintf(stderr, "enemypoke: +%lX set; centre (%.1f %.1f %.1f) m118 (%.1f %.1f %.1f) m158 (%.1f %.1f %.1f) root bone (%.1f %.1f %.1f)%c", off, rfl(b), rfl(b + 4), rfl(b + 8),
                rfl(b + 0x118), rfl(b + 0x11C), rfl(b + 0x120), rfl(b + 0x158), rfl(b + 0x15C), rfl(b + 0x160),
                okb ? rfl(bones + 0x30) : -1, okb ? rfl(bones + 0x34) : -1, okb ? rfl(bones + 0x38) : -1, 10); }
}
static void enemy_watch(void) {
    enemy_poke();
    static int on = -1; if (on < 0) on = getenv("SNC_ENEMYWATCH") != NULL;
    if (!on || !active() || !level()) return;
    static u64 last; u64 f = vi_time60(); if (f - last < 30) return; last = f;
    static u32 addr[8]; static u8 prev[8][0x600]; static int n0;
    static const u32 cls[2] = {0x802AFC70u, 0x802ACF20u};
    int k = 0;
    for (int c2 = 0; c2 < 2; c2++) {
        u32 head = cls[c2] + 112, n = r32(head);
        for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 8 && k < 8; g++, n = r32(n)) {
            u32 e = n - 44;
            const u8* cur = g_m.cpu->ram + (e - 0x80000000u);
            if (k < n0 && addr[k] == e) {
                char buf[1200]; int m = 0;
                for (u32 o = 0; o < 0x600 && m < 1100; o += 4)
                    if (memcmp(cur + o, prev[k] + o, 4)) { u32 v = r32(e + o); float fv; memcpy(&fv, &v, 4);
                        if (fv > -1e5f && fv < 1e5f && (v & 0x7F800000u)) m += snprintf(buf + m, sizeof buf - (size_t)m, " +%X=%.2f", o, (double)fv);
                        else m += snprintf(buf + m, sizeof buf - (size_t)m, " +%X=%08X", o, v); }
                if (m) fprintf(stderr, "enemy %s %08X id %08X field %llu:%s%c", c2 ? "ghost" : "patroller", e, r32(e + 4), (unsigned long long)f, buf, 10);
            }
            addr[k] = e; memcpy(prev[k], cur, 0x600); k++;
        }
    }
    n0 = k;
    {   /* (and the objects the first knight points to: a world-range float triple that moved) */
        static u32 tgt[128]; static float tv[128][96]; static int nt; static u32 for_e;
        u32 head = 0x802AFC70u + 112, nn = r32(head); if (nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END) nn = r32(nn);
        if (nn == head || nn < 0x80000000u || nn >= SNC_GRAM_END) return;
        u32 e = nn - 44;
        if (e != for_e) { for_e = e; nt = 0; }
        int t = 0;
        for (u32 o = 0; o < 0x400 && t < 128; o += 4) {
            u32 p = r32(e + o);
            if (p < 0x80400000u || p >= (SNC_GRAM_END - 0x1000u)) continue;
            float cur[96];
            for (int i = 0; i < 96; i++) cur[i] = rfl(p + 4u * (u32)i);
            if (t < nt && tgt[t] == p) {
                for (int i = 0; i + 2 < 96; i++) {
                    float x = cur[i], y = cur[i + 1], z = cur[i + 2];
                    if (fabsf(x) > 20 && fabsf(x) < 3000 && fabsf(z) > 20 && fabsf(z) < 3000 && fabsf(y) < 300 &&
                        (fabsf(x - tv[t][i]) > 0.05f || fabsf(z - tv[t][i + 2]) > 0.05f) && fabsf(x - tv[t][i]) < 30 && fabsf(z - tv[t][i + 2]) < 30)
                        fprintf(stderr, "enemy patroller %08X: +%X -> %08X +%X moved to (%.1f %.1f %.1f)%c", e, o, p, 4 * i, x, y, z, 10);
                }
            }
            tgt[t] = p; memcpy(tv[t], cur, sizeof cur); t++;
        }
        nt = t;
    }
}

/* ENEMIES (user 2026-11-25: "Ghost, knights and trollos are not synced"). A knight (EntityKnight 0x802AE050) is an
   EntityPatroller (0x802AFC70, knight +0x50) whose AI runs on EVERY PC, so each PC walked its own knights. Its place is
   its physics body: patroller +0x50 (EntityDynamicObject) +0x114 -> body, whose matrix +0x60..+0x9C (rows, position
   +0x90) drives the model (forcing it moved the root bone); the patroller's replicated state: directions +0xE0 /
   +0xF0, client state +0x108, sleeping +0x10C (+0x104 is a pointer: not sent). The HOST sends each patroller's body
   matrix and that state 20 times a second (M_ENEMY, by entity id); a PLAYER puts them on its own copy. */
enum { M_ENEMY = 0x28 };
#define PATROL_CLASS 0x802AFC70u
static bool okp(u32 a) { return a >= 0x80000000u && a < (SNC_GRAM_END - 0x1000u); }
/* the enemy classes: their body (an EntityDynamicObject at `dyn`; its physics body at +0x114, matrix +0x60..+0x9C) and
   their replicated state (field tables of the game's classes). Peasants and knights are patrollers. */
static const struct { u32 cls; u16 dyn; u8 n; u16 off[12]; } ENEMIES[] = {
    {0x802AFC70u, 0x50, 10, {0xE0, 0xE4, 0xE8, 0xEC, 0xF0, 0xF4, 0xF8, 0xFC, 0x108, 0x10C}},   /* patroller (knight, peasant) */
    {0x802ACF20u, 0x50, 10, {0xA0, 0xA4, 0xA8, 0xAC, 0xB0, 0xB4, 0xB8, 0xBC, 0xC0, 0xC4}},     /* ghost */
    {0x802AE1E0u, 0x50, 3, {0x108, 0x10C, 0x110}},                                            /* lab technician */
    {0x802AC430u, 0x50, 2, {0xE8, 0xEC}},                                                      /* evil tree */
    {0x802ABDF0u, 0x60, 3, {0xF0, 0xF4, 0xF8}},                                                /* dangling spider */
    {0x802B82D0u, 0x5C, 8, {0xC0, 0xC4, 0xC8, 0xCC, 0xD0, 0xD4, 0xD8, 0xDC}},                 /* vulture */
    {0x802B13E0u, 0x50, 3, {0xD0, 0xD4, 0xD8}},                                                /* sewer rat */
    {0x802ADD30u, 0, 2, {0xF4, 0xF8}},                                                         /* hydra (no body) */
};
#define NENEMY (int)(sizeof ENEMIES / sizeof ENEMIES[0])
static u32 enemy_body(int t, u32 e) {
    if (!ENEMIES[t].dyn) return 0;
    u32 d = r32(e + ENEMIES[t].dyn); if (!okp(d)) return 0;
    u32 b = r32(d + 0x114); return okp(b) ? b : 0;
}
static u32 patrol_body(u32 p) { return enemy_body(0, p); }
static void enemy_send_tick(void) {
    {   static int on = -1; if (on < 0) on = getenv("SNC_ENEMYPOS") != NULL;    /* (tests) the patrollers' places now and then */
        static u64 lastp; u64 f = vi_time60();
        if (on && active() && level() && f - lastp >= 120) { lastp = f;
            char buf[400]; int k = 0;
            for (int t = 0; t < NENEMY; t++) {
                u32 head = ENEMIES[t].cls + 112, n = r32(head);
                for (int g = 0; n != head && okp(n) && g < 8 && k < 360; g++, n = r32(n)) {
                    u32 b = enemy_body(t, n - 44);
                    if (b) k += snprintf(buf + k, sizeof buf - (size_t)k, " %d:%08X (%.1f %.1f %.1f)", t, r32(n - 44 + 4), rfl(b + 0x90), rfl(b + 0x94), rfl(b + 0x98));
                }
            }
            buf[k] = 0;
            if (k) fprintf(stderr, "enemypos: %s field %llu:%s%c", mode() == 5 ? "host" : "client", (unsigned long long)f, buf, 10);
        } }
    if (getenv("SNC_ENEMYTRACE") && active() && level()) {   /* (tests) every patroller's place each field */
        u32 head = PATROL_CLASS + 112, n = r32(head);
        for (int g = 0; n != head && okp(n) && g < 32; g++, n = r32(n)) { u32 b = enemy_body(0, n - 44);
            if (b) fprintf(stderr, "enemytrace: %s field %llu P %08X (%.2f %.2f %.2f)%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), r32(n - 44 + 4), rfl(b + 0x90), rfl(b + 0x94), rfl(b + 0x98), 10); }
    }
    if (mode() != 5 || !active() || !level()) return;
    static u64 last; u64 f = vi_time60();
    if (f - last < (u64)(60 / net_rate())) return;     /* (the host's tick rate: 20 / 30 / 60 a second) */
    last = f;
    for (int t = 0; t < NENEMY; t++) {
        u32 head = ENEMIES[t].cls + 112, n = r32(head);
        for (int g = 0; n != head && okp(n) && g < 32; g++, n = r32(n)) {
            u32 e = n - 44, b = enemy_body(t, e);
            u32 w[1 + 16 + 12 + 1]; int k = 0;
            w[k++] = r32(e + 4);
            for (u32 o = 0x60; o < 0xA0; o += 4) w[k++] = b ? r32(b + o) : 0;
            for (int i = 0; i < ENEMIES[t].n; i++) w[k++] = r32(e + ENEMIES[t].off[i]);
            w[k++] = (u32)f;                               /* (the host's field: the player's smoothing) */
            u8 buf[2 + 4 * (1 + 16 + 12 + 1)];
            buf[0] = M_ENEMY; buf[1] = (u8)t;
            memcpy(buf + 2, w, 4u * (u32)k);
            net_mgr_send(buf, 2 + 4 * k);
        }
    }
}
/* SMOOTH ENEMIES (user's test: "the trolls on mountain pass are in sync but they shake a lot on client's view even on
   60ms ping"). The host's places came 20 a second and were put on at once: the enemy jumped ~0.5 units each third
   field and stood (or drifted back on this PC's own AI) between - a shake, uneven with the network's jitter. Now each
   place carries the host's field and is replayed here at the host's pace, ES_DELAY (4) fields behind the newest
   (a jitter buffer; the host's clock = this PC's field minus the smallest delay seen), each field in between the two
   places around that time; rotation from the nearer one. A jump over 12 units (a respawn) is not slid. */
#define ES_N 8
typedef struct { u32 hf; float p[3]; u32 rows[12]; } ESs;
typedef struct { u32 e, id; int t; int n; ESs s[ES_N]; } ESm;      /* (samples by the host's field, oldest first) */
static ESm g_es[64];
static double g_es_off = -1;                         /* this PC's field minus the host's, the smallest seen (slowly let up) */
#define ES_DELAY 4.0                                 /* fields behind the newest place: a jitter buffer */
static void enemy_sample(int t, u32 e, u32 body, const u32* m, u32 hf) {   /* m: the body matrix +0x60..+0x9C (16 words) */
    u64 now = vi_time60();
    double off = (double)now - (double)hf;
    if (g_es_off < 0 || off < g_es_off) g_es_off = off;
    int k = -1, fr = -1;
    for (int i = 0; i < 64; i++) { if (g_es[i].e == e && g_es[i].id == r32(e + 4)) { k = i; break; } if (fr < 0 && !g_es[i].e) fr = i; }
    if (k < 0) {
        if (fr < 0) { for (u32 o = 0; o < 16; o++) w32(body + 0x60 + 4 * o, m[o]); return; }   /* (no room: as before) */
        k = fr; g_es[k].e = e; g_es[k].id = r32(e + 4); g_es[k].t = t; g_es[k].n = 0;
        w32(body + 0x9C, m[15]);
    }
    ESm* x = &g_es[k];
    if (x->n && hf <= x->s[x->n - 1].hf) return;     /* (old or repeated) */
    if (x->n == ES_N) { memmove(x->s, x->s + 1, sizeof(ESs) * (ES_N - 1)); x->n--; }
    ESs* q = &x->s[x->n++];
    q->hf = hf;
    for (int i = 0; i < 3; i++) { u32 u = m[12 + i]; memcpy(&q->p[i], &u, 4); }
    memcpy(q->rows, m, 48);
}
static void enemy_smooth_tick(void) {
    if (mode() != 6 || !active() || !level()) { memset(g_es, 0, sizeof g_es); g_es_off = -1; return; }
    const double now = vi_time60f(); static double was; const double dt = now > was && now - was < 60.0 ? now - was : 1.0; was = now;
    if (g_es_off >= 0) g_es_off += 0.002 * dt;            /* (let the smallest delay up slowly: a late spell is not kept) */
    double rt = (double)now - g_es_off - ES_DELAY;   /* (the host's field to show) */
    for (int i = 0; i < 64; i++) {
        ESm* x = &g_es[i];
        if (!x->e) continue;
        if (r32(x->e + 4) != x->id || r32(x->e) != ENEMIES[x->t].cls) { x->e = 0; continue; }
        u32 body = enemy_body(x->t, x->e);
        if (!body || !x->n) continue;
        const ESs *a = &x->s[0], *b = a;
        for (int k = 0; k < x->n; k++) { if ((double)x->s[k].hf <= rt) a = &x->s[k]; b = &x->s[k]; if ((double)x->s[k].hf > rt) break; }
        float w = 0;
        if (b != a && b->hf > a->hf) {
            float d2 = 0; for (int c = 0; c < 3; c++) d2 += (b->p[c] - a->p[c]) * (b->p[c] - a->p[c]);
            w = d2 > 12.0f * 12.0f ? 0.0f : (float)((rt - (double)a->hf) / (double)(b->hf - a->hf));   /* (a respawn: no sliding) */
            if (w < 0) w = 0; if (w > 1) w = 1;
        } else if ((double)a->hf > rt) w = 0;          /* (all newer: the oldest) */
        const ESs* r = w < 0.5f ? a : b;
        for (int k = 0; k < 12; k++) w32(body + 0x60 + 4u * (u32)k, r->rows[k]);
        for (int c = 0; c < 3; c++) { float v = a->p[c] + (b->p[c] - a->p[c]) * w; u32 u; memcpy(&u, &v, 4); w32(body + 0x90 + 4u * (u32)c, u); }
    }
}
/* the level is set up here (its states from 6 on: waiting for the others, then the race) */
static bool level_set_up(void) { u32 lv = level(); return lv && (r32(lv + 272) - LEVEL_STATES) / 12u >= 6; }
void netmgr_enemy_from(const u8* b, int n) {
    int t = b[1];
    if (t >= NENEMY || n < 2 + 4 * (1 + 16 + ENEMIES[t].n + 1) || mode() != 6 || !active()) return;
    if (!level_set_up()) return;                     /* (this PC still loads: its enemies are not finished) */
    u32 w[1 + 16 + 12 + 1]; memcpy(w, b + 2, 4u * (u32)(1 + 16 + ENEMIES[t].n + 1));
    u32 hf = w[1 + 16 + ENEMIES[t].n];
    u32 head = ENEMIES[t].cls + 112, nn = r32(head);
    for (int g = 0; nn != head && okp(nn) && g < 32; g++, nn = r32(nn)) {
        u32 e = nn - 44;
        if (r32(e + 4) != w[0]) continue;
        u32 body = enemy_body(t, e);
        int k = 1;
        if (body) enemy_sample(t, e, body, w + 1, hf);    /* (its place: smoothed in enemy_smooth_tick) */
        k += 16;
        for (int i = 0; i < ENEMIES[t].n; i++) w32(e + ENEMIES[t].off[i], w[k++]);
        if (getenv("SNC_ENEMYTRACE") && body) fprintf(stderr, "enemytrace: field %llu U %d:%08X (%.2f %.2f %.2f)%c", (unsigned long long)vi_time60(), t, w[0], rfl(body + 0x90), rfl(body + 0x94), rfl(body + 0x98), 10);
        static u32 cnt; if (lg() && (++cnt <= 3 || cnt % 5000 == 0)) fprintf(stderr, "netmgr: client: enemy %d:%08X put where the host has it (%u)%c", t, w[0], cnt, 10);
        return;
    }
}

/* (tests, SNC_ITEMLOG) the events this PC's racer / car / controller send through 0x8015DE28 */
bool netmgr_sendevent_hook(CPUState* c) {
    static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
    {   static int tr = -1; if (tr < 0) tr = getenv("SNC_INPUTTRACE") != NULL;   /* (tests) every input delivered */
        if (tr) { u32 e = (u32)c->gpr[3]; fprintf(stderr, "inputtrace: field %llu entity %08X class %08X input %u (from %08X)%c", (unsigned long long)vi_time60(), e,
                                  e >= 0x80000000u && e < SNC_GRAM_END ? r32(e) : 0, (u32)c->gpr[4], (u32)c->lr, 10); } }
    if (!active()) return false;
    u32 me = racer_of_player(my_number()), e = (u32)c->gpr[3];
    if (!me) return false;
    const char* who = e == me ? "racer" : e == r32(me + 0xABC) ? "car" : e == r32(me + 0xB28) ? "controller" : NULL;
    if (on && who && c->gpr[4] != 8) fprintf(stderr, "itemlog: %s field %llu: %s event %u (len %u) from %08X%c", mode() == 5 ? "host" : "client",
                                       (unsigned long long)vi_time60(), who, (u32)c->gpr[4], (u32)c->gpr[6], (u32)c->lr, 10);
    if (on && mode() == 6 && e == r32(me + 0xB28) && c->gpr[4] == 2) { u32 it = r32(me + 0xAF4); if (it >= 1 && it <= 16) { g_spd_r = me; g_spd_f = vi_time60(); } }   /* (tests: speeds after using an item) */
    /* THE FIRE IS THE PLAYER'S OWN (user 2026-11-28: "Rework the system on how item slots work"): its press /
       release runs here (the local handler, no server context), not the game's own event to the host. Only what the
       game then takes here is told to the host (M_FIRE, netmgr_own_fire / netmgr_own_used below): with a press sent
       at once, one that was refused on one PC only (a racer spinning, busy in another animation) threw twice */
    if (mode() == 6 && e == r32(me + 0xB28) && (c->gpr[4] == 2 || c->gpr[4] == 4) && c->gpr[6] == 0) {
        bool ok = net_mgr_local_call_here(0x8015DD2Cu, e, (u32)c->gpr[4], 0);
        if (on || !ok) fprintf(stderr, "itemlog: client field %llu: own fire %s with item %u%s%c", (unsigned long long)vi_time60(),
                        c->gpr[4] == 2 ? "press" : "release", r32(me + 0xAF4), ok ? "" : ": the calls are full, not run", 10);
        return ret(c, 0);                                           /* (the game's own send of it: not) */
    }
    /* THE ATTACK IS SEEN AND HEARD HERE TOO (user 2026-11-29: "The client currently can't hear it's own attack"): its
       press (the controller's event 7) runs here as well (its handler, no server context: the swing, its sound and
       voice); the event still goes to the host, whose copy does the hits */
    if (mode() == 6 && e == r32(me + 0xB28) && c->gpr[4] == 7 && c->gpr[6] == 0) {
        net_mgr_local_call_here(0x8015DD2Cu, e, 7, 0);
        if (on) fprintf(stderr, "itemlog: client field %llu: own attack run here too%c", (unsigned long long)vi_time60(), 10);
    }
    return false;
}

/* ==== ITEMS LOCAL (user 2026-11-25: "I would like it to be a local copy. The gnome item which is nearly instant
   should be client sided. Same with the pixie dust, green muscle, gas, tornado. Throwable that don't happen
   immediately like the frogs and seaquls should start off as local ...") ====
   A player's fire (its controller's events 2 / 4, L press / release) runs on its own PC as well as on the host
   (netmgr_sendevent_hook, 0xE9: no server context): the effect items (fairy dust 2, strength 4, swamp gas 5,
   cold snap 6, shield 7, whirlwind 8) act at once, and the throws (goose 9, frog 10, gnome 13, melee 15: a
   character animation whose event spawns the object, fn_80047714) start at once. An object such a use spawns here is
   made a LOCAL entity (hook 0x8016377C, the spawn: the class's +0x50 flag 4 for that one call, restored at
   0x801638B4 = after its id and send check; so is any other spawn this PC makes itself in a race, e.g. the gnome's
   particle emitters - only the level's own spawns, in its first ~4 s, keep the host's ids): an id from the local pool, never sent (before: sent, and the host
   adopted it under this PC's id - next to its own ids, a collision waiting - and kept a second object). When the
   host's copy arrives (a throw: by its number, NUMBERED THROWS below; a shield: the same class on this PC's own car,
   its parent), the local one is destroyed (0x80163DE0) and the host's goes on. Hits by a local copy are skipped (netmgr_hit_skip): the host's copy does them. Items:
   2 fairy dust, 4 / 5 / 6 / 8 the other self effects, 7 shield, 9 goose, 10 frog, 11 pumpkin bomb, 12 jack in the
   box, 13 gnome, 15 melee, 16 beanstalk (fire switch 0x80053008; spawns 0x80052A58..0x80052E00). */
static const u32 ITEM_CLASSES[] = { 0x802AC2A0u /* Dwarf (gnome) */, 0x802ACC00u /* FrogBalloon */, 0x802AB490u /* Chicken (goose) */,
    0x802AEB40u /* MeleeProjectile */, 0x802ADEC0u /* JackInTheBox */, 0x802AECD0u /* Mine (pumpkin) */, 0x802AA9A0u /* BeanStalk */,
    0x802B7B00u /* SwampGas */, 0x802B08F0u /* PlayerEffectShield */ };
static bool item_class(u32 c) { for (unsigned i = 0; i < sizeof ITEM_CLASSES / 4; i++) if (ITEM_CLASSES[i] == c) return true; return false; }
typedef struct { u32 e, cls, id, par; u64 f; } ItemCopy;   /* (par: its parent entity - the car / racer it is on) */
static u32 g_sp_par;                             /* (the parent of the spawn going on) */
static bool throw_made(u32 e);
static bool throw_class(u32 c) { return c == 0x802AC2A0u || c == 0x802ACC00u || c == 0x802AB490u || c == 0x802AEB40u; }
#define NIC 16
static ItemCopy g_loc[NIC], g_hst[NIC];
#define ITEM_BLOCK (SCRATCH + 0xF800u)               /* a player's racer's item block here (the host's is server data) */
#define ITEM_BLOCK_SIZE 0x400u
static u32 g_ls_cls, g_ls_flags;
static u64 g_lvl_f; static u32 g_lvl_v;          /* when this level began (spawns before ~4 s: the level's own, ids as the host's) */
static void ic_add(ItemCopy* t, u32 e, u32 cls) {
    int k = 0; for (int i = 1; i < NIC; i++) if (t[i].f < t[k].f) k = i;   /* (the oldest slot) */
    t[k].e = e; t[k].cls = cls; t[k].id = r32(e + 4); t[k].f = vi_time60() | 1; t[k].par = g_sp_par;
}
static bool kart_pos(u32 racer, float* p);
double net_mgr_rtt(int q);
bool netmgr_spawn_hook(CPUState* c, u32 a) {
    if (!active()) return false;
    if (mode() == 5) {                                /* (the host: a numbered throw's object - its id to the players) */
        u32 e5 = (u32)c->gpr[30];
        if (a == 0x801638B4 && e5 >= 0x80000000u && e5 < SNC_GRAM_END && throw_class(r32(e5))) throw_made(e5);
        return false;
    }
    if (mode() != 6) return false;
    if (a == 0x8016377C) {
        u32 cls = (u32)c->gpr[3];
        g_sp_par = (u32)c->gpr[4];
        if (g_ls_cls) { w32(g_ls_cls + 0x50, g_ls_flags); g_ls_cls = 0; }
        if (!level() || !g_lvl_f || vi_time60() - g_lvl_f < 240 || !racer_of_player(my_number())) return false;   /* (not while the level loads: its ids match the host's) */
        if (cls < 0x802AA360u || cls >= 0x802C0000u || (r32(cls + 0x50) & 4)) return false;
        u32 par = (u32)c->gpr[4];
        if (par >= 0x80000000u && par < SNC_GRAM_END && (r32(par + 4) >> 29)) return false;   /* (a local parent: local anyway) */
        int from = net_ent_from();
        if (from == 0) return false;                  /* (the host's copy, delivered) */
        g_ls_cls = cls; g_ls_flags = r32(cls + 0x50);
        w32(cls + 0x50, g_ls_flags | 4);
        return false;
    }
    u32 e = (u32)c->gpr[30];                          /* 0x801638B4: the new entity */
    if (e < 0x80000000u || e >= SNC_GRAM_END) return false;
    if (g_ls_cls) {
        w32(g_ls_cls + 0x50, g_ls_flags);
        if (r32(e) == g_ls_cls && item_class(g_ls_cls)) {
            if (!(throw_class(g_ls_cls) && throw_made(e))) ic_add(g_loc, e, g_ls_cls);
            if (lg()) fprintf(stderr, "netmgr: client: item object %08X (class %08X) made here as a local copy, id %08X, parent %08X%c", e, g_ls_cls, r32(e + 4), g_sp_par, 10);
        }
        g_ls_cls = 0;
    } else if (item_class(r32(e)) && net_ent_from() == 0 && level()) {
        if (!throw_class(r32(e))) ic_add(g_hst, e, r32(e));
        if (lg()) fprintf(stderr, "netmgr: client: field %llu: the host's item object %08X (class %08X, id %08X, parent %08X) came%c", (unsigned long long)vi_time60(), e, r32(e), r32(e + 4), g_sp_par, 10);
    }
    return false;
}
static bool ic_alive(const ItemCopy* x) { return x->f && r32(x->e) == x->cls && r32(x->e + 4) == x->id; }
void netmgr_pickup_from(int q, u32 id, u32 item);
/* THE START (user's test of R: "Lock racers in place at the start (client's racer on high ping tend to move at the
   very start of the race during the count down)"). A player's own kart is held on its grid spot while its racer's
   status (+0xAA0) is still 0 (before its own "go"): its x / z and heading as at the start, its sideways speed
   nothing (height free: it settles onto the ground). The host's race can be running already (a slower load here):
   its karts bump this one, the inputs held here count there. */
static u32 kart_of(u32 racer) {
    u32 base = r32(0x802B8980u), k0 = base >= 0x80000000u && base < SNC_GRAM_END ? r32(base + 0xE8) : 0;
    for (int q = 0; k0 >= 0x80000000u && k0 < SNC_GRAM_END && q < 8; q++) {
        u32 a = k0 + 0x980u * (u32)q;
        if (r32(a + 4) != 0x80344510u) break;
        u32 car = r32(a + 0x2EC);
        if (car >= 0x80000000u && car < SNC_GRAM_END && r32(car + 0x2E0) == racer) return a;
    }
    return 0;
}
static void start_lock_tick(void) {
    static u32 lk, rows[12]; static float px, pz; static u64 n;
    u32 me = mode() == 6 && active() && level() ? racer_of_player(my_number()) : 0;
    u32 k = me && r32(me + 0xAA0) == 0 ? kart_of(me) : 0;
    if (!k) { if (lk && lg()) fprintf(stderr, "netmgr: client: kart free (go) after %llu held ticks%c", (unsigned long long)n, 10); lk = 0; return; }
    if (g_spot_have && k) {                          /* (the host's grid spot: the kart there, its heading, its height) */
        g_spot_have = false;
        for (int row = 0; row < 3; row++) for (int i = 0; i < 3; i++) { u32 u; memcpy(&u, &g_spot[3 + 3 * row + i], 4); w32(k + 0x60 + 16u * (u32)row + 4u * (u32)i, u); }
        for (int i = 0; i < 3; i++) { u32 u; memcpy(&u, &g_spot[i], 4); w32(k + 0x90 + 4u * (u32)i, u); }
        lk = 0;                                       /* (taken again below, from there) */
        if (lg()) fprintf(stderr, "netmgr: client: kart put on the host's spot %.1f %.1f%c", g_spot[0], g_spot[2], 10);
    }
    if (k != lk) {
        lk = k; n = 0;
        for (int i = 0; i < 12; i++) rows[i] = r32(k + 0x60 + 4u * (u32)i);
        px = rfl(k + 0x90); pz = rfl(k + 0x98);
        if (lg()) fprintf(stderr, "netmgr: client: kart held at %.1f %.1f%c", px, pz, 10);
        return;
    }
    n++;
    {   /* (a jump since the last tick is the game placing it - on its grid spot, after the replicated racer came: that is
           the spot held from now. Held where it was first seen, a kart found before its placement stayed there - on
           another kart's spot: user 2026-11-29, "The client spawned inside a bot") */
        float dx = rfl(k + 0x90) - px, dz = rfl(k + 0x98) - pz;
        if (dx * dx + dz * dz > 9.0f) {
            if (lg()) fprintf(stderr, "netmgr: client: kart placed at %.1f %.1f (held at %.1f %.1f) - held there%c", rfl(k + 0x90), rfl(k + 0x98), px, pz, 10);
            for (int i = 0; i < 12; i++) rows[i] = r32(k + 0x60 + 4u * (u32)i);
            px = rfl(k + 0x90); pz = rfl(k + 0x98);
        }
    }
    for (int i = 0; i < 12; i++) w32(k + 0x60 + 4u * (u32)i, rows[i]);
    float v; u32 u;
    v = px; memcpy(&u, &v, 4); w32(k + 0x90, u);
    v = pz; memcpy(&u, &v, 4); w32(k + 0x98, u);
    w32(k + 0x1F0, 0); w32(k + 0x1F8, 0);           /* (x / z speed; y left to gravity) */
    for (int i = 0; i < 3; i++) w32(k + 0x210 + 4u * (u32)i, 0);
}
#define MINE_CLASS 0x802AECD0u
/* SNC_SLOTLOG (tests): every human racer's item block slots (+0x10.. two of 24 bytes) and +AF4 / +AF0 / +190 on change */
/* SNC_ITEMLOG (tests, debug logs): the human racers' state words +0xAB8 / +0xB00 / +0xAFC on change */
static void state_log(void) {
    static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
    if (!on || !active() || !level()) return;
    static u32 last[8][3];
    for (int q = 0; q < 8; q++) {
        u32 r = racer_of_player(q); if (!r) continue;
        u32 v[3] = {r32(r + 0xAB8), r32(r + 0xB00), r32(r + 0xAFC)};
        if (memcmp(v, last[q], sizeof v)) { memcpy(last[q], v, sizeof v);
            fprintf(stderr, "statelog: %s field %llu player %d: AB8 %08X B00 %08X AFC %08X item %u%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), q + 1, v[0], v[1], v[2], r32(r + 0xAF4), 10); }
    }
}
static void slot_log(void) {
    state_log();
    static int on = -1; if (on < 0) on = getenv("SNC_SLOTLOG") != NULL;
    if (!on || !active() || !level()) return;
    static u32 last[8][16];
    for (int q = 0; q < 8; q++) {
        u32 r = racer_of_player(q); if (!r) continue;
        u32 b = r32(r + 0x1BC), v[16]; int n = 0;
        v[n++] = r32(r + 0xAF4); v[n++] = r32(r + 0xAF0); v[n++] = r32(r + 0x190); v[n++] = r32(r + 0xAC4);
        for (u32 k = 0; k < 12; k++) v[n++] = (b >= 0x80000000u && b < SNC_GRAM_END) || b == ITEM_BLOCK ? r32(b + 0x10 + 4 * k) : 0xEEEEEEEEu;
        if (memcmp(v, last[q], sizeof v)) {
            memcpy(last[q], v, sizeof v);
            fprintf(stderr, "slotlog: %s field %llu player %d: AF4 %u bar %.2f uses %d AC4 %u | s0 %u %u %u %u %.2f %.2f | s1 %u %u %u %u %.2f %.2f%c", mode() == 5 ? "host" : "client",
                    (unsigned long long)vi_time60(), q + 1, v[0], (double)*(float*)&v[1], (int)v[2], v[3], v[4], v[5], v[6], v[7], (double)*(float*)&v[8], (double)*(float*)&v[9],
                    v[10], v[11], v[12], v[13], (double)*(float*)&v[14], (double)*(float*)&v[15], 10);
        }
    }
}
/* an item's time, as the game's give (0x80054D8C) sets it: its info record (0x80045894: table [0x802B04A0] +80,
   type - 1) +104, Pixie Dust (6) +92 when that is longer than [0x802C535C] */
static float item_time(u32 it) {
    u32 g = r32(0x802B04A0u), tab = g >= 0x80000000u && g < SNC_GRAM_END ? r32(g + 80) : 0;
    u32 info = it >= 1 && it <= 16 && tab >= 0x80000000u && tab < SNC_GRAM_END ? r32(tab + 4u * it - 4u) : 0;
    if (info < 0x80000000u || info >= SNC_GRAM_END) return 1000.0f;
    float t = rfl(info + 104);
    if (it == 6) { float t2 = rfl(info + 92); if (t2 > rfl(0x802C535Cu)) t = t2; }
    return t > 0.0f && t < 100000.0f ? t : 1000.0f;
}
/* THE HOST: a player's M_FIRE. Its copy of that racer gets the item the player had (+0xAF4, uses +0x190, its server
   slot 1 = block +0x28: type, flags, time, as the give and the player's own use left it), at once; the press /
   release then runs in the server context (queued: what it spawns is replicated - the player's own copies give way
   to these). A press with no item: nothing. n: the throw's number there (0: not a throw), dly: the fields from the press
   to its object there (NUMBERED THROWS, below). */
static void throw_host_new(int q, u32 r, u32 it, u32 n, u32 dly);
void netmgr_fire_from(int q, u32 w0, u32 w1, u32 n, u32 dly) {
    if (mode() != 5 || !active() || !level()) return;
    u32 r = racer_of_player(q), ev = w0 & 0xFF, it = w0 >> 8 & 0xFF, uses = w0 >> 16 & 0xFF, fl = w0 >> 24;
    u32 ctl = r ? r32(r + 0xB28) : 0;
    if (!r || ctl < 0x80000000u || ctl >= SNC_GRAM_END) return;
    if (ev == 0x10) {                                 /* the player's item ran out on its PC: its copy here ends now as well */
        u32 k = uses & 1, sb = r32(r + 0x1BC);
        if (sb >= 0x80000000u && sb < SNC_GRAM_END && r32(sb + 0x10 + 24u * k) == it && r32(r + 0xAF4) == it) {
            net_mgr_local_call(0x80052E38u, r, k, 0);
            if (lg() || getenv("SNC_ITEMLOG")) fprintf(stderr, "netmgr: host: player %d's item %u ran out on its PC - ended here too%c", q + 1, it, 10);
        }
        return;
    }
    if (ev == 2 && !(it >= 1 && it <= 16)) {
        if (lg()) fprintf(stderr, "netmgr: host: player %d pressed fire with no item - nothing%c", q + 1, 10);
        return;
    }
    if (ev == 2) {
        u32 sb = r32(r + 0x1BC);
        if (sb >= 0x80000000u && sb < SNC_GRAM_END) {
            u32 sl = sb + 0x28; float tm = item_time(it); u32 tb; memcpy(&tb, &tm, 4);
            w32(sl, it); w32(sl + 4, fl & 1); w32(sl + 8, fl >> 1 & 1); w32(sl + 0xC, fl >> 2 & 1);
            w32(sl + 0x10, tb); w32(sl + 0x14, w1);
        }
        w32(r + 0xAF4, it); w32(r + 0x190, uses ? uses : 1);
    }
    if (ev == 2 && n) throw_host_new(q, r, it, n, dly);
    net_mgr_local_call(0x8015DD2Cu, ctl, ev, 0);
    if (lg() || getenv("SNC_ITEMLOG")) fprintf(stderr, "netmgr: host: player %d's fire %s with item %u (uses %u, throw %u) runs here%c", q + 1, ev == 2 ? "press" : "release", it, uses, n, 10);
}
/* A CLIENT'S OWN ITEM (net.c keeps it through every message from the host): its item +0xAF4, bar +0xAF0, uses +0x190
   and item block +0x1BC are this PC's alone - the host's copy follows the player's fire, and its updates of them
   (sent when its copy changes, a moment later) used to come back over what this PC had done since: items given twice,
   thrown twice, or held for ever (its "empty" after a long Pixie Dust came too late to count) */
static void act_save(u32 me); static void act_restore(u32 me);   /* (THE OWN ACTION AT ONCE, below) */
static u32 g_own_r, g_own_v[5];
#define OWN_EFFECTS 0x205u                       /* (the item effects' bits in +0xB00: item 1 -> 1, 3 -> 4, Pixie Dust 6 -> 512, as 0x80052E38 takes them off) */
static bool g_own_ok;
void netmgr_own_save(void) {
    g_own_ok = false;
    if (mode() != 6 || !active() || !level()) return;
    u32 me = racer_of_player(my_number());
    if (!me) return;
    g_own_r = me;
    g_own_v[0] = r32(me + 0xAF4); g_own_v[1] = r32(me + 0xAF0); g_own_v[2] = r32(me + 0x190); g_own_v[3] = r32(me + 0x1BC); g_own_v[4] = r32(me + 0xB00);
    g_own_ok = true;
    act_save(me);
}
void netmgr_own_restore(void) {
    if (!g_own_ok) return;
    g_own_ok = false;
    u32 me = g_own_r;
    if (racer_of_player(my_number()) != me) return;
    act_restore(me);
    const u32 off[4] = {0xAF4, 0xAF0, 0x190, 0x1BC};
    for (int k = 0; k < 4; k++) {
        u32 v = r32(me + off[k]);
        if (v == g_own_v[k]) continue;
        static u32 n; if (lg() && ++n <= 40) fprintf(stderr, "netmgr: client: the host's +%X %08X for this racer not taken (its own: %08X)%c", off[k], v, g_own_v[k], 10);
        w32(me + off[k], g_own_v[k]);
    }
    /* its own items' effects too (+0xB00: OWN_EFFECTS bits): the host's copy, its Pixie Dust still on in its own time,
       sent them back after this PC's had ended - its sound kept playing (user 2026-11-28: "the client used all the
       pixie dust but the pixie dust sound effect is still playing"); the other bits are the host's */
    {   u32 v = r32(me + 0xB00), want = (v & ~OWN_EFFECTS) | (g_own_v[4] & OWN_EFFECTS);
        if (v != want) {
            static u32 n; if ((lg() || getenv("SNC_ITEMLOG")) && ++n <= 40) fprintf(stderr, "netmgr: client: the host's item effects %X for this racer not taken (its own: %X)%c", v & OWN_EFFECTS, g_own_v[4] & OWN_EFFECTS, 10);
            w32(me + 0xB00, want);
        }
    }
}
/* the client's item time: the game counts an item's time left down (0x80185CB8: slot in use +4 and timed +0xC) only
   for the server's item blocks; this PC's own block is not one of them (Pixie Dust never ran out here) - counted here
   the same way, each field by the guest time gone (the racer's own update, 0x80054B08, ends the item at 0) */
static void own_item_countdown(u32 me) {
    static u64 last;
    u64 now = g_m.cycles;
    double dt = last ? (double)(now - last) / CPU_HZ : 0.0;
    last = now;
    if (dt <= 0.0 || dt > 0.25) return;
    u32 sb = r32(me + 0x1BC);
    if (sb != ITEM_BLOCK) return;
    /* the game's per-frame item update of slot 1 (0x80054B08, as the host's racer update runs it), here for this PC's
       own racer every field it holds an item: its "in use" event 40 while used (the Pixie Dust sound), its bar, and
       the item's end when its time is out (the host's own event 40s to this racer are not applied: net.c) */
    if (r32(sb + 0x28)) net_mgr_local_call_here(0x80054B08u, me, 1, 0);
    for (int k = 0; k < 2; k++) {
        u32 sl = sb + 0x10 + 24u * (u32)k;
        if (!r32(sl) || !r32(sl + 4) || !r32(sl + 0xC)) continue;
        float left = rfl(sl + 0x14);
        if (left <= 0.0f) continue;
        left -= (float)dt;
        if (left < 0.0f) left = 0.0f;
        u32 u; memcpy(&u, &left, 4); w32(sl + 0x14, u);
        {   float tot = rfl(sl + 0x10), bar = tot > 0.0f ? left / tot : 0.0f;   /* (its bar, +0xAF0, as the game's item update sets it) */
            memcpy(&u, &bar, 4); if (k == 1) w32(me + 0xAF0, u); }
        /* out: the item ends as on the host - the racer's item update (0x80054B08, slot k: its in-use flag off, then
           0x80052E38: the effect off, "item used" event, +0xAF4 = 0, the slot emptied), which runs only on the host's
           racers; here it is called once (user 2026-11-28: "Client again shows as having no item but pressing Use item
           button shows fake pixie dust effects": at 0 the item stayed, its bar empty) */
        if (left <= 0.0f) {
            {   u32 w[2] = {0x10u | r32(sl) << 8 | (u32)k << 16, 0}; send(M_FIRE, 0, w, 2); }   /* (the host's copy ends it too: M_FIRE "ended") */
            if (lg() || getenv("SNC_ITEMLOG")) fprintf(stderr, "netmgr: client: own item %u ran out - ended here%c", r32(sl), 10);
        }
    }
}
static void item_tick(void) {
    start_lock_tick();
    slot_log();
    if (getenv("SNC_SHIELDLOG") && active() && level() && vi_time60() % 30 == 0) {   /* (tests) the shield objects here */
        u32 head = 0x802B08F0u + 112, nn = r32(head); int k = 0;
        for (int g = 0; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 64; g++, nn = r32(nn)) {
            u32 e = nn - 44; k++;
            u32 dy = r32(e + 0x50), pb = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x114) : 0; float kp[3] = {0, 0, 0}; u32 me = racer_of_player(my_number()); if (me) kart_pos(me, kp);
            fprintf(stderr, "shieldlog: %s field %llu: shield %08X id %08X activated %u dyn %08X body %08X at (%.1f %.1f %.1f) kart (%.1f %.1f %.1f)%c", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60(), e, r32(e + 4), r32(e + 0xD8),
                    dy, pb, pb >= 0x80000000u && pb < (SNC_GRAM_END - 0x1000u) ? rfl(pb + 0x90) : 0, pb >= 0x80000000u && pb < (SNC_GRAM_END - 0x1000u) ? rfl(pb + 0x94) : 0, pb >= 0x80000000u && pb < (SNC_GRAM_END - 0x1000u) ? rfl(pb + 0x98) : 0, kp[0], kp[1], kp[2], 10);
        }
    }
    {   static long gf = -2; static u32 gi; static int gp;   /* (tests) SNC_HOSTGIVE=field:item:player - the host gives that player the item every 5 s */
        if (gf == -2) { const char* e = getenv("SNC_HOSTGIVE"); gf = -1; if (e && *e) { char* q; gf = strtol(e, &q, 10); gi = (u32)strtoul(q + 1, &q, 10); gp = atoi(q + 1); } }
        u64 f = vi_time60();
        if (gf > 0 && mode() == 5 && active() && level() && f >= (u64)gf && (f - (u64)gf) % 300 == 0) {
            u32 r = racer_of_player(gp - 1);
            if (r && !(r32(r + 0xAF4) >= 1 && r32(r + 0xAF4) <= 16)) {      /* (a box taken for it, the item forced: as a player's M_PICKUP) */
                u32 head = PICKUP_CLASS + 112, nn = r32(head);
                for (int g = 0; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 256; g++, nn = r32(nn)) {
                    u32 b = nn - 44; if (r32(b) != PICKUP_CLASS || !box_active(b)) continue;
                    fprintf(stderr, "netmgr: host: test: player %d takes box %08X, item %u%c", gp, b, gi, 10);
                    netmgr_pickup_from(gp - 1, r32(b + 4), gi); break;
                }
            }
        }
        if (gf > 0 && mode() == 5 && active() && level() && f >= (u64)gf && (f - (u64)gf) % 300 == 30) {
            u32 r = racer_of_player(gp - 1), b = r ? r32(r + 0x1BC) : 0;
            if (b >= 0x80000000u && b < SNC_GRAM_END)
                fprintf(stderr, "netmgr: host: test: player %d +AF4 %u +AF0 %08X +190 %d; slot0 %u %u %u %u; slot1 %u %u %u %u%c", gp, r32(r + 0xAF4), r32(r + 0xAF0), (int)r32(r + 0x190),
                        r32(b + 0x10), r32(b + 0x14), r32(b + 0x18), r32(b + 0x1C), r32(b + 0x28), r32(b + 0x2C), r32(b + 0x30), r32(b + 0x34), 10);
        }
    }
    {   static long fl = -2; if (fl == -2) { const char* e = getenv("SNC_FORCELEVEL"); fl = e && *e ? strtol(e, NULL, 0) : -1; }
        static u32 last = 0xFFFFFFFFu;                /* (tests) the level index [0x803B2C94] held in the menus */
        u32 v = r32(0x803B2C94u);
        if (v != last) { fprintf(stderr, "netmgr: level index %u (level %s)%c", v, level() ? "running" : "none", 10); last = v; }
        if (fl >= 0 && !level() && v != (u32)fl) w32(0x803B2C94u, (u32)fl);
    }
    if (g_spd_r && active()) {                       /* (tests) this PC's kart speed every 6 fields for 2 s after a fire press */
        u64 d = vi_time60() - g_spd_f;
        if (d % 6 == 0) fprintf(stderr, "itemlog: %s speed +%llu: %.1f flags %X effect %X%c", mode() == 5 ? "host" : "client", (unsigned long long)d, kart_speed(g_spd_r), r32(g_spd_r + 0xAB8), r32(g_spd_r + 0xAFC), 10);
        if (d >= 120) g_spd_r = 0;
    }
    if (g_ls_cls) { w32(g_ls_cls + 0x50, g_ls_flags); g_ls_cls = 0; }   /* (a spawn that failed) */
    if (mode() != 6 || !active() || !level()) { memset(g_loc, 0, sizeof g_loc); memset(g_hst, 0, sizeof g_hst); g_lvl_f = 0; g_lvl_v = 0; return; }
    if (!g_lvl_f || g_lvl_v != (u32)level()) { g_lvl_f = vi_time60(); g_lvl_v = (u32)level(); }
    /* the player's item slot for its local fire: the fire (0x80053008) reads the racer's server slot (pointer +0x1BC ->
       slot 1 at +0x28: type, in use +4, +8, timed +0xC, time +0x10, time left +0x14; uses left: racer +0x190), which
       only the game's give (0x80054D8C) fills, in a block a player's PC does not have (null): it gets one of its own
       (ITEM_BLOCK, registry RAM, zeroed) - its own box take then gives into it as the host's does. Everything else
       about this PC's item is its own (netmgr_own_save / restore, the countdown) */
    {   static u32 sr;
        u32 me = racer_of_player(my_number());
        if (me && me != sr) { sr = me; g_my_item = 0; }   /* (a new race: no item) */
        if (me && r32(me + 0x1BC) == 0) {             /* (a player's racer has no server item block: one of its own here) */
            for (u32 k = 0; k < ITEM_BLOCK_SIZE; k += 4) w32(ITEM_BLOCK + k, 0);
            w32(me + 0x1BC, ITEM_BLOCK);
            if (lg()) fprintf(stderr, "netmgr: client: racer %08X gets an item block of its own at %08X%c", me, ITEM_BLOCK, 10);
        }
        if (me && r32(me + 0xAA0) != 0) {             /* (tests) SNC_GIVEITEM=<item>[,<item>...]:<uses>: this PC's racer never without one */
            static u8 gv[16]; static int gn = -1, gu = 1, gk;
            if (gn < 0) { const char* e = getenv("SNC_GIVEITEM"); gn = 0; while (e && *e >= '0' && *e <= '9' && gn < 16) { char* q; gv[gn++] = (u8)strtoul(e, &q, 10); e = q; if (*e == ',') e++; else break; } if (e && *e == ':') gu = atoi(e + 1); }
            static int ge = -1; static u64 gf;       /* (SNC_GIVEEVERY=<fields>: at most that often) */
            if (ge < 0) { const char* e = getenv("SNC_GIVEEVERY"); ge = e && *e ? atoi(e) : 0; }
            if (gn && !(r32(me + 0xAF4) >= 1 && r32(me + 0xAF4) <= 16) && vi_time60() - gf >= (u64)ge) {
                gf = vi_time60();
                u32 it = gv[gk++ % gn], sl = ITEM_BLOCK + 0x28; float tm = item_time(it); u32 tb; memcpy(&tb, &tm, 4);
                w32(sl, it); w32(sl + 4, 0); w32(sl + 8, 0); w32(sl + 0xC, 0); w32(sl + 0x10, tb); w32(sl + 0x14, tb);
                w32(me + 0xAF4, it); w32(me + 0x190, (u32)gu);
            }
        }
        if (me) {
            own_item_countdown(me);
            u32 it = r32(me + 0xAF4);
            g_my_item = it >= 1 && it <= 16 ? it : 0;
            static u32 seen = 0xFFFFFFFFu;
            if (it != seen && getenv("SNC_ITEMLOG")) { u32 sl = ITEM_BLOCK + 0x28;
                fprintf(stderr, "itemlog: client own item %u (was %u): slot %u in use %u timed %u time %.2f / %.2f uses %d%c", it, seen, r32(sl), r32(sl + 4), r32(sl + 0xC), rfl(sl + 0x14), rfl(sl + 0x10), (int)r32(me + 0x190), 10); }
            seen = it;
        }
    }
    u64 now = vi_time60();
    for (int i = 0; i < NIC; i++) {
        if (g_loc[i].f && now - g_loc[i].f > 300) g_loc[i].f = 0;      /* (5 s: no host copy came) */
        if (g_hst[i].f && now - g_hst[i].f > 300) g_hst[i].f = 0;
    }
    /* a shield (and any other item object that is not a throw): the host's one on this PC's own car / racer takes over */
    u32 me_r = racer_of_player(my_number()), me_c = me_r ? r32(me_r + 0xABC) : 0;
    for (int i = 0; i < NIC; i++) {
        ItemCopy* l = &g_loc[i];
        if (!l->f) continue;
        if (!ic_alive(l)) { l->f = 0; continue; }
        int best = -1;
        for (int k = 0; k < NIC; k++) {
            ItemCopy* h = &g_hst[k];
            if (!h->f || h->cls != l->cls || !h->par || (h->par != me_r && h->par != me_c)) continue;
            if (!ic_alive(h)) { h->f = 0; continue; }
            if (best < 0 || h->f < g_hst[best].f) best = k;
        }
        if (best < 0) continue;
        if (!net_mgr_local_call_here(0x80163DE0u, l->e, 0, 0)) return;   /* (busy: next tick) */
        if (lg()) fprintf(stderr, "netmgr: client: the host's copy %08X (id %08X) of item object %08X came %llu fields later: local copy removed%c",
                          g_hst[best].e, g_hst[best].id, l->e, (unsigned long long)(g_hst[best].f > l->f ? g_hst[best].f - l->f : 0), 10);
        l->f = 0; g_hst[best].f = 0;
    }
}

/* NUMBERED THROWS (user 2026-12-26: "completely fix doubling of throwables"; before: THROWS ON TIME, the two copies
   paired by class, time and place). A throw (goose 9, frog 10, gnome 13, the last use of a melee weapon 15) is a
   character interaction (0x8004B2F0, r4 0x11 / 0x12 / 0x13 / 0x19) whose animation event makes the object (0x80052B20 /
   0x80052C50 / 0x80052D08 / 0x80052A58) about 33 fields later; no such animation, or the racer in a stronger one: the
   fire makes it at once.
   THE RULE: one press the game takes on the player's own PC = one throw = one object. That PC alone decides:
   - its press runs here first; the game tells when it takes one (its event 38 "item used", 0x80053338). Refused: nothing
     is sent. Taken: the throw gets the next number n, its object is made here in `dly` fields (a local copy, so it is
     on time whatever the ping), and M_FIRE (item, n, dly) goes to the host;
   - THE HOST runs the press on its copy of that racer for the animation only, and makes the object itself `dly` minus the
     way here after it - also if its copy of the racer was busy or got hit. It answers M_THROW (player, n, the object's id;
     0 = it could not be made), in the same ordered stream as the object;
   - the answer takes that player's local copy n away: made already = destroyed, not yet = not made at all.
   Every other spawn of these four for such a racer (its animation's, the fire's own) is not run: a throw's one object is
   the only one there can be. The computer racers' and the host player's own throws are the game's, untouched.
   Characters throw at different times: the host learns them from the human racers' animations and sends each with the
   answer. */
#define THROW_FIELDS 33
#define THROW_RET 0x80000110u                          /* (net.c ENT_RET: the return address of a call of ours) */
enum { TH_NONE, TH_WAIT, TH_CALLED, TH_RUN, TH_MADE };
typedef struct { int st, q; u32 n, r, fn, it, e, id, hid; u64 f, due; bool answered; } NThrow;
#define NTH 32
static NThrow g_nt[NTH];
static int g_nt_run = -1;                             /* the one whose spawn call runs now */
static u32 g_nt_n;                                    /* this PC's last number */
static u32 g_to_e, g_to_id; static u64 g_to_f;       /* (tests) the last one taken over */
static struct { u32 r; int n; u64 f; } g_eat[8];      /* (host) the game's own spawns still to come for a numbered throw */
static struct { bool on; u32 w0, left, it, fn; bool direct; } g_pr;   /* (a player) the fire press running now */
static struct { u32 r, fn; u64 f; } g_tst[16];        /* each racer's last throw start (to learn its character's throw time) */
static u8 g_tlearn[64][4];                            /* per character type: goose / frog / gnome / melee throw time (fields) */
static u32 throw_fn(u32 code) { return code == 0x11 ? 0x80052B20u : code == 0x12 ? 0x80052C50u : code == 0x13 ? 0x80052D08u : code == 0x19 ? 0x80052A58u : 0; }
static u32 item_throw_fn(u32 it) { return it == 9 ? 0x80052B20u : it == 10 ? 0x80052C50u : it == 13 ? 0x80052D08u : it == 15 ? 0x80052A58u : 0; }
static u32 throw_ci(u32 fn) { return fn == 0x80052B20u ? 0 : fn == 0x80052C50u ? 1 : fn == 0x80052D08u ? 2 : 3; }
static int throw_fields(void) { static int v = -1; if (v < 0) { const char* e = getenv("SNC_THROW_FIELDS"); v = e && *e ? atoi(e) : THROW_FIELDS; } return v; }
double net_mgr_rtt(int q);
static bool tlog(void) { static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL || getenv("SNC_THROWLOG") != NULL; return on || lg(); }
#define TLOG(...) do { if (tlog()) { fprintf(stderr, "throw: %s field %llu: ", mode() == 5 ? "host" : "client", (unsigned long long)vi_time60()); fprintf(stderr, __VA_ARGS__); fputc(10, stderr); } } while (0)
static NThrow* throw_new(int q, u32 r, u32 fn, u32 it, u32 n, u64 due) {
    int k = 0;
    for (int i = 0; i < NTH; i++) { if (g_nt[i].st == TH_NONE) { k = i; break; } if (g_nt[i].f < g_nt[k].f) k = i; }
    memset(&g_nt[k], 0, sizeof g_nt[k]);
    g_nt[k].st = TH_WAIT; g_nt[k].q = q; g_nt[k].r = r; g_nt[k].fn = fn; g_nt[k].it = it; g_nt[k].n = n; g_nt[k].f = vi_time60(); g_nt[k].due = due;
    return &g_nt[k];
}
/* (a player) the fire press / release as the game runs it here: the item as it is at the press */
void netmgr_own_fire(u32 r, bool press) {
    if (net_ent_from() != my_number()) return;
    if (!press) { u32 w[4] = {4, 0, 0, 0}; send(M_FIRE, 0, w, 4); return; }
    u32 it = r32(r + 0xAF4), uses = r32(r + 0x190), sb = r32(r + 0x1BC), sl = sb + 0x28, fl = 0;
    memset(&g_pr, 0, sizeof g_pr);
    if (sb) { fl = (r32(sl + 4) ? 1u : 0u) | (r32(sl + 8) ? 2u : 0u) | (r32(sl + 0xC) ? 4u : 0u); g_pr.left = r32(sl + 0x14); }
    if (!(it >= 1 && it <= 16)) it = 0;
    g_pr.on = true; g_pr.it = it;
    g_pr.w0 = 2u | it << 8 | (uses & 0xFF) << 16 | fl << 24;
}
/* (a player) the game took it (event 38): the host is told, a throw gets its number */
void netmgr_own_used(u32 r) {
    if (!g_pr.on) return;
    g_pr.on = false;
    u32 w[4] = {g_pr.w0, g_pr.left, 0, 0};
    if (g_pr.fn) {
        u32 ty = r32(r + 0xA94), ci = throw_ci(g_pr.fn);
        w[2] = ++g_nt_n;
        w[3] = g_pr.direct ? 1u : ty < 64 && g_tlearn[ty][ci] ? g_tlearn[ty][ci] : (u32)throw_fields();
        throw_new(my_number(), r, g_pr.fn, g_pr.it, w[2], vi_time60() + w[3]);
    }
    send(M_FIRE, 0, w, 4);
    TLOG("own item %u used: throw %u, its object in %u fields", g_pr.it, w[2], w[3]);
}
/* (the host) a player's throw n: its object here when that player's own was made */
static void throw_host_new(int q, u32 r, u32 it, u32 n, u32 dly) {
    u32 fn = item_throw_fn(it);
    u64 now = vi_time60();
    if (!fn) { u32 w[4] = {(u32)q, n, 0, 0}; send(M_THROW, 0, w, 4); return; }
    int d = (int)(net_mgr_rtt(q) / 2.0 / 16.683 + 1.5), w = (int)(dly > 120 ? 120 : dly) - d;       /* (its press: one way + a send late) */
    if (w < 1) w = 1;
    throw_new(q, r, fn, it, n, now + (u64)w);
    int k = 0;
    for (int i = 0; i < 8; i++) { if (g_eat[i].r == r) { k = i; break; } if (g_eat[i].f < g_eat[k].f) k = i; }
    if (g_eat[k].r != r || now - g_eat[k].f > 240) g_eat[k].n = 0;
    g_eat[k].r = r; g_eat[k].n++; g_eat[k].f = now;
    TLOG("player %d's throw %u (item %u): its object in %d fields (%u there, %d on the way)", q + 1, n, it, w, dly, d);
}
/* (a player) the host's answer: its object of our throw n is here (id), or there is none (0) */
void netmgr_throw_answer(u32 q, u32 n, u32 id, u32 learnt) {
    u32 ty = learnt >> 8 & 0xFF, ci = learnt >> 16 & 3, t = learnt & 0xFF;
    if (t >= 8 && t <= 60 && ty < 64) g_tlearn[ty][ci] = (u8)t;
    if ((int)q != my_number()) return;
    for (int i = 0; i < NTH; i++) if (g_nt[i].st != TH_NONE && g_nt[i].n == n) {
        g_nt[i].answered = true; g_nt[i].hid = id;
        TLOG("the host's object of throw %u: id %08X (ours %s)", n, id, g_nt[i].st == TH_MADE ? "made" : "not made yet");
        return;
    }
    TLOG("the host's answer to throw %u, which is gone here (id %08X)", n, id);
}
/* an object of these classes was just made (0x801638B4): the running call's */
static bool throw_made(u32 e) {
    if (g_nt_run < 0) return false;
    NThrow* t = &g_nt[g_nt_run];
    if (t->st != TH_RUN) return false;
    t->e = e; t->id = r32(e + 4); t->st = TH_MADE; g_nt_run = -1;
    TLOG("throw %u of player %d made: %08X id %08X", t->n, t->q + 1, e, t->id);
    if (mode() == 5) {
        u32 ty = r32(t->r + 0xA94), ci = throw_ci(t->fn);
        u32 w[4] = {(u32)t->q, t->n, t->id, ty < 64 && g_tlearn[ty][ci] ? (u32)g_tlearn[ty][ci] | ty << 8 | ci << 16 : 0};
        send(M_THROW, 0, w, 4);
        t->st = TH_NONE;
        g_to_e = e; g_to_id = t->id; g_to_f = vi_time60();
    }
    return true;
}
/* (a player) the host's object goes on from where ours is: both were made at the same moment, ours has flown the way of
   the message since while the host's starts at the kart here (a jump back). The body (its dynamic object +0xA8 ->
   +0x114): position +0x90, speed +0x210 */
static u32 item_body(u32 e) { u32 dy = r32(e + 0xA8); if (dy < 0x80000000u || dy >= SNC_GRAM_END - 0x1000u) return 0; u32 b = r32(dy + 0x114); return b >= 0x80000000u && b < SNC_GRAM_END - 0x1000u ? b : 0; }
static struct { u32 e, id; u64 f; float p[3], v[3]; } g_tkeep[8];
static void throw_take_over(const NThrow* t) {
    u32 h = 0;
    for (unsigned k = 0; k < 4 && !h; k++) {
        static const u32 CL[4] = {0x802AC2A0u, 0x802ACC00u, 0x802AB490u, 0x802AEB40u};
        u32 head = CL[k] + 112, nn = r32(head);
        for (int g = 0; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 64; g++, nn = r32(nn)) if (r32(nn - 44 + 4) == t->hid) { h = nn - 44; break; }
    }
    u32 lb = item_body(t->e), hb = h && r32(h) == r32(t->e) ? item_body(h) : 0;
    if (!lb || !hb) { TLOG("throw %u: the host's object %08X has no body here", t->n, h); return; }
    float d = 0; for (u32 k = 0; k < 3; k++) { float x = rfl(lb + 0x90 + 4 * k) - rfl(hb + 0x90 + 4 * k); d += x * x; }
    d = sqrtf(d);
    TLOG("throw %u: ours at %.1f %.1f %.1f speed %.1f %.1f %.1f, the host's at %.1f %.1f %.1f speed %.1f %.1f %.1f (%.1f apart)", t->n, rfl(lb + 0x90), rfl(lb + 0x94), rfl(lb + 0x98), rfl(lb + 0x210), rfl(lb + 0x214), rfl(lb + 0x218),
         rfl(hb + 0x90), rfl(hb + 0x94), rfl(hb + 0x98), rfl(hb + 0x210), rfl(hb + 0x214), rfl(hb + 0x218), d);
    if (d < 200.0f) {
        for (u32 k = 0; k < 3; k++) { w32(hb + 0x90 + 4 * k, r32(lb + 0x90 + 4 * k)); w32(hb + 0x210 + 4 * k, r32(lb + 0x210 + 4 * k)); }
        g_to_e = h; g_to_id = t->hid; g_to_f = vi_time60();
        int k2 = 0; for (int i = 0; i < 8; i++) { if (!g_tkeep[i].f) { k2 = i; break; } if (g_tkeep[i].f < g_tkeep[k2].f) k2 = i; }
        g_tkeep[k2].e = h; g_tkeep[k2].id = t->hid; g_tkeep[k2].f = vi_time60();
        for (u32 k = 0; k < 3; k++) { g_tkeep[k2].p[k] = rfl(lb + 0x90 + 4 * k); g_tkeep[k2].v[k] = rfl(lb + 0x210 + 4 * k); }
    }
}
/* (a fresh object's first update puts it back to where the host made it - the frogs: held on our own's way for its first fields) */
static void throw_keep_tick(void) {
    for (int i = 0; i < 8; i++) {
        if (!g_tkeep[i].f) continue;
        const u64 n = vi_time60() - g_tkeep[i].f;
        u32 b = r32(g_tkeep[i].e + 4) == g_tkeep[i].id ? item_body(g_tkeep[i].e) : 0;
        if (!b || n > 4) { g_tkeep[i].f = 0; continue; }
        if (!n) continue;
        float d = 0, q[3];
        for (u32 k = 0; k < 3; k++) { q[k] = g_tkeep[i].p[k] + g_tkeep[i].v[k] * (float)n / 60.0f; float x = rfl(b + 0x90 + 4 * k) - q[k]; d += x * x; }
        if (d < 16.0f) continue;
        for (u32 k = 0; k < 3; k++) { u32 u; memcpy(&u, &q[k], 4); w32(b + 0x90 + 4 * k, u); memcpy(&u, &g_tkeep[i].v[k], 4); w32(b + 0x210 + 4 * k, u); }
        TLOG("object %08X put back on our own's way (%.1f off)", g_tkeep[i].id, sqrtf(d));
    }
}
static void throw_follow_log(void) {                 /* (tests, SNC_THROWLOG=2) a taken over object's way after it; the host: every numbered one's */
    static int on = -1; if (on < 0) { const char* e = getenv("SNC_THROWLOG"); on = e && atoi(e) > 1; }
    if (!on || !g_to_e || vi_time60() - g_to_f > 40) return;
    if (r32(g_to_e + 4) != g_to_id) { TLOG("follow %08X gone", g_to_id); g_to_e = 0; return; }
    u32 b = item_body(g_to_e); if (b) TLOG("follow %08X +%llu at %.1f %.1f %.1f speed %.1f %.1f %.1f", g_to_id, (unsigned long long)(vi_time60() - g_to_f), rfl(b + 0x90), rfl(b + 0x94), rfl(b + 0x98), rfl(b + 0x210), rfl(b + 0x214), rfl(b + 0x218));
}
/* how many objects of a throw's kind are out here. The game has room for 20 of each (melee 6); a player's local copies
   must leave some for the host's: an object it cannot make takes no id, and every later id would be off by one */
static int throws_out(u32 fn) {
    u32 cls = fn == 0x80052B20u ? 0x802AB490u : fn == 0x80052C50u ? 0x802ACC00u : fn == 0x80052D08u ? 0x802AC2A0u : 0x802AEB40u;
    u32 head = cls + 112, nn = r32(head); int n = 0;
    for (; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && n < 64; nn = r32(nn)) n++;
    return n;
}
static void act_tick(void);
static void throw_tick(void) {
    act_tick();
    if (!active() || !level() || (mode() != 5 && mode() != 6)) { memset(g_nt, 0, sizeof g_nt); memset(g_eat, 0, sizeof g_eat); g_nt_run = -1; g_pr.on = false; return; }
    if (net_ent_from() >= 0) return;                  /* (a call is still running) */
    u64 now = vi_time60();
    bool host = mode() == 5;
    g_nt_run = -1; g_pr.on = false;
    throw_keep_tick();
    throw_follow_log();
    for (int i = 0; i < NTH; i++) {
        NThrow* t = &g_nt[i];
        if (t->st == TH_NONE) continue;
        if (t->st == TH_WAIT && !host && t->answered) { TLOG("throw %u: the host's came first, none made here", t->n); t->st = TH_NONE; continue; }
        if (t->st == TH_WAIT && now >= t->due) {
            if (!host && throws_out(t->fn) >= (t->fn == 0x80052A58u ? 4 : 17)) { if (now - t->due > 900) t->st = TH_NONE; continue; }   /* (nearly full: only the host's) */
            if (host ? net_mgr_local_call(t->fn, t->r, 0, 0) : net_mgr_local_call_here(t->fn, t->r, 0, 0)) { t->st = TH_CALLED; t->due = now; }
            continue;
        }
        if (t->st == TH_RUN || (t->st == TH_CALLED && now - t->due > 120)) {   /* (its call ran and made nothing: no room for one more / never ran) */
            TLOG("throw %u of player %d: no object could be made", t->n, t->q + 1);
            if (host) { u32 w[4] = {(u32)t->q, t->n, 0, 0}; send(M_THROW, 0, w, 4); }
            t->st = TH_NONE;
            continue;
        }
        if (t->st == TH_MADE) {                       /* (a player's local copy) */
            bool alive = r32(t->e + 4) == t->id && throw_class(r32(t->e));
            if (!t->answered && now - t->f < 900) continue;
            if (alive && t->hid) throw_take_over(t);
            if (alive && !net_mgr_local_call_here(0x80163DE0u, t->e, 0, 0)) continue;   /* (busy: next tick) */
            TLOG("throw %u: %s after %llu fields, the local copy %s", t->n, !t->answered ? "no answer from the host" : t->hid ? "the host's object is here" : "the host could not make it",
                 (unsigned long long)(now - t->due), alive ? "removed" : "had ended");
            t->st = TH_NONE;
        }
    }
}
/* THE OWN ACTION AT ONCE (user 2026-12-27: "The client's melee attacks come out late on their screen depending on the
   ping"). A racer's character interaction: the start (0x8004B2F0) only sets the action asked for (+0xAC4) and the entry to
   play (+0xAC8); its animation, voice and swing start in the racer's update of replicated fields (0x80047D7C: play
   0x8004B64C when nothing plays, stop 0x8004B9D4 at -1), which on a player's PC runs only when a message of the host
   comes - its own swing (and throw) was seen one way there and back later. Now an action the player's own press starts
   (attack 26; item throws 17 - 19, 25) is played here at once and is this PC's own till its end:
   - the host's copy of it, a ping later, neither starts it again nor ends it (the fields as the host has them are kept
     apart, h4 / h8, and put back for each message: act_save / act_restore);
   - a stronger action of the host's (a hit), or its end of this one before its time (frozen, spun out): the host's goes;
   - it ends here ACT_HOLD fields after its animation (so the host's copy is done too when the next press gets there);
     the host's late start and end of it are let by ("tail").
   The host still decides what a swing hits. */
#define ACT_HOLD 4
static struct { bool on, tail, ans; u32 me, code, h4, h8, sda; int idx, owed; u64 f, end; } g_act;
static struct { bool on; u32 code, p4, p8, stop; } g_act_try;
static u64 g_act_chk;                                  /* (released at that field: act_tick sees that the host's plays) */
static bool alog(void) { static int on = -1; if (on < 0) on = getenv("SNC_MELEELOG") != NULL; return on; }
#define ALOG(...) do { if (alog()) { fprintf(stderr, "melee: field %llu: ", (unsigned long long)vi_time60()); fprintf(stderr, __VA_ARGS__); fputc(10, stderr); } } while (0)
static bool act_p(u32 a) { return a >= 0x80000000u && a < SNC_GRAM_END - 0x100u; }
static u32 act_entry(int i) {                         /* the action's entry (EntityStaticCharacterInteraction) */
    u32 t = i >= 0 && i < 512 && g_act.sda ? r32(g_act.sda - 0x7F94u) : 0;
    u32 e = act_p(t) ? r32(t + 4u * (u32)i) : 0;
    return act_p(e) ? e : 0;
}
static int act_pri(int i) { u32 e = act_entry(i); return e ? (int)r32(e + 0x64) : -1; }
/* the host's state is this racer's again: its animation follows it */
static void act_release(u32 me, const char* why) {
    u32 e = r32(me + 0x3C4), want = act_entry((int)g_act.h8);
    ALOG("own action %u: %s - the host's %d / %d now", g_act.code, why, (int)g_act.h4, (int)g_act.h8);
    g_act.on = g_act.tail = false; g_act.owed = 0; g_act_chk = vi_time60() | 1;
    w32(me + 0xAC4, g_act.h4); w32(me + 0xAC8, g_act.h8);
    if (e && e != want) net_mgr_local_call_here(0x8004B9D4u, me, 0, 0);
    if (want && e != want) net_mgr_local_call_here(0x8004B64Cu, me, g_act.h8, 0);
}
static void act_save(u32 me) { if ((g_act.on || g_act.tail) && g_act.me == me) { w32(me + 0xAC4, g_act.h4); w32(me + 0xAC8, g_act.h8); } }
static void act_restore(u32 me) {
    if (!(g_act.on || g_act.tail) || g_act.me != me) return;
    u32 n4 = r32(me + 0xAC4); int n8 = (int)r32(me + 0xAC8);
    bool ch = n4 != g_act.h4 || (u32)n8 != g_act.h8;
    g_act.h4 = n4; g_act.h8 = (u32)n8;
    if (g_act.on) { w32(me + 0xAC4, g_act.code); w32(me + 0xAC8, (u32)g_act.idx); }
    else { w32(me + 0xAC4, 0); w32(me + 0xAC8, 0xFFFFFFFFu); }
    if (!ch) return;
    if (n8 >= 0 && n4 == g_act.code) {                /* its copy of the action */
        if (g_act.owed > 0) g_act.owed--;
        g_act.ans = g_act.owed == 0;
        ALOG("own action %u: the host's copy came %llu fields after the press", n4, (unsigned long long)(vi_time60() - g_act.f));
    } else if (n8 >= 0) {
        if (g_act.tail || g_act.owed == 0 || act_pri(n8) > act_pri(g_act.idx)) act_release(me, "another one came");
    } else if (g_act.owed == 0) act_release(me, g_act.on ? "ended by the host" : "done");
}
/* 0x8004B64C (play) / 0x8004B9D4 (stop): not by the host's messages while the action is this PC's own */
bool netmgr_act_hook(CPUState* c, u32 a) {
    if (mode() != 6 || !active() || !(g_act.on || g_act.tail) || (u32)c->gpr[3] != g_act.me || net_ent_from() == my_number()) return false;
    ALOG("own action %u: %s of the host's not run", g_act.code, a == 0x8004B64C ? "the start" : "the end");
    return ret(c, 0);
}
/* 0x8004B2F0, the player's own press */
static void act_try(CPUState* c, u32 r) {
    if (net_ent_from() != my_number()) return;
    g_act.sda = (u32)c->gpr[13];
    g_act_try.on = true; g_act_try.code = (u32)c->gpr[4]; g_act_try.p4 = r32(r + 0xAC4); g_act_try.p8 = r32(r + 0xAC8);
    g_act_try.stop = r32(r + 0xF4);                   /* (the game's stop 0x8004B890 sets it: a random time) */
}
static bool act_anim_done(u32 me) {
    for (int k = 0; k < 2; k++) { u32 h = r32(me + (k ? 0x3E0u : 0x3CCu)); if (act_p(h) && r32(h + 0x10) >> 16) return false; }
    return true;
}
static void act_tick(void) {
    {   /* (tests, the host) SNC_ACTAT=field:code,...: player 2's racer starts that action then (a hit in a swing) */
        static const char* at; static int in; if (!in) { in = 1; at = getenv("SNC_ACTAT"); }
        if (at && *at && mode() == 5 && vi_time60() >= strtoull(at, NULL, 10)) {
            const char* p = strchr(at, ':'); u32 r = racer_of_player(1), code = p ? (u32)atoi(p + 1) : 0;
            if (r && code) { bool k = net_mgr_local_call(0x8004B2F0u, r, code, 0); ALOG("test: action %u for player 1 (%d)", code, k); }
            at = strchr(at, ','); if (at) at++; } }
    u32 me = active() && level() && mode() == 6 ? racer_of_player(my_number()) : 0;
    if (!me || (g_act.me && g_act.me != me)) { u32 s = g_act.sda; memset(&g_act, 0, sizeof g_act); g_act.sda = s; g_act_try.on = false; if (!me) return; }
    if (net_ent_from() >= 0) return;                  /* (a call is still running) */
    u64 now = vi_time60();
    if (g_act_try.on) {
        g_act_try.on = false;
        u32 code = r32(me + 0xAC4); int idx = (int)r32(me + 0xAC8);
        /* taken: another action than before, or the same one again (a swing far enough on can be swung again: the start
           stops it first - the host does the same, its end and its start of it come a ping later) */
        if (code == g_act_try.code && (code != g_act_try.p4 || r32(me + 0xF4) != g_act_try.stop) && act_entry(idx)) {
            if (!g_act.on && !g_act.tail) { g_act.h4 = g_act_try.p4; g_act.h8 = g_act_try.p8; g_act.owed = 0; }
            if (now - g_act.f > 90 + (u64)(net_mgr_rtt(0) * 0.06)) g_act.owed = 0;   /* (an old one the host never made) */
            g_act.me = me; g_act.on = true; g_act.tail = g_act.ans = false; g_act.code = code; g_act.idx = idx; g_act.f = now; g_act.end = 0;
            if (g_act.owed < 4) g_act.owed++;
            if (r32(me + 0x3C4)) net_mgr_local_call_here(0x8004B9D4u, me, 0, 0);
            net_mgr_local_call_here(0x8004B64Cu, me, (u32)idx, 0);
            return;
        }
    }
    if (g_act_chk && !g_act.on) {                     /* (the host's next action can come between a release and its stop call here:
                                                         nothing played it then) */
        static int still; const int i8 = (int)r32(me + 0xAC8);
        if (now - g_act_chk > 40) { g_act_chk = 0; still = 0; }
        else if (i8 >= 0 && !r32(me + 0x3C4) && act_entry(i8)) { if (++still == 3) { ALOG("the host's action %u played", r32(me + 0xAC4)); net_mgr_local_call_here(0x8004B64Cu, me, (u32)i8, 0); } }
        else still = 0;
    }
    if (g_act.on) {
        if (now - g_act.f < 4) return;                /* (its play call is on the way) */
        bool cut = (int)r32(me + 0xAC8) != g_act.idx;     /* (stopped by this PC's own game) */
        if (!cut && !r32(me + 0x3C4)) { act_release(me, "it did not play"); return; }
        if (!cut && !act_anim_done(me)) { g_act.end = 0; return; }
        if (!g_act.end) g_act.end = now;
        if (!cut && now - g_act.end < ACT_HOLD) return;
        if (r32(me + 0x3C4)) net_mgr_local_call_here(0x8004B9D4u, me, 0, 0);
        w32(me + 0xAC4, 0); w32(me + 0xAC8, 0xFFFFFFFFu);
        g_act.on = false; g_act.tail = true; g_act.end = now;
        ALOG("own action %u: over after %llu fields", g_act.code, (unsigned long long)(now - g_act.f));
        if (g_act.owed == 0 && (int)g_act.h8 < 0) act_release(me, "done");
    } else if (g_act.tail && now - g_act.end > 60 + (u64)(net_mgr_rtt(0) * 0.06)) act_release(me, g_act.owed ? "the host made none" : "its end is late");
}
static bool throw_hook(CPUState* c, u32 a) {
    if (!active() || !level() || (mode() != 5 && mode() != 6)) return false;
    u32 r = (u32)c->gpr[3];
    if (r < 0x80000000u || r >= SNC_GRAM_END) return false;
    u64 now = vi_time60();
    bool own = mode() == 6 && r == racer_of_player(my_number());
    if (a == 0x8004B2F0) {
        if (own) act_try(c, r);
        u32 fn = throw_fn((u32)c->gpr[4]);
        if (!fn) return false;
        if (own) { if (g_pr.on) g_pr.fn = fn; return false; }
        int k2 = 0; for (int i = 0; i < 16; i++) { if (g_tst[i].r == r) { k2 = i; break; } if (g_tst[i].f < g_tst[k2].f) k2 = i; }
        g_tst[k2].r = r; g_tst[k2].fn = fn; g_tst[k2].f = now | 1;
        return false;
    }
    if ((u32)c->lr == THROW_RET) {                    /* our own call: the numbered throw's object */
        for (int i = 0; i < NTH; i++) {
            NThrow* t = &g_nt[i];
            if (t->st == TH_CALLED && t->r == r && t->fn == a && (g_nt_run < 0 || t->n < g_nt[g_nt_run].n)) g_nt_run = i;
        }
        if (g_nt_run >= 0) g_nt[g_nt_run].st = TH_RUN;
        return false;
    }
    if (own) {                                        /* its press' own spawn at once: numbered, made by our call; its animation's: never */
        if (g_pr.on && net_ent_from() == my_number()) { g_pr.fn = a; g_pr.direct = true; }
        else TLOG("own racer's animation spawn %08X not run", a);
        return ret(c, 0);
    }
    if (mode() != 5) return false;
    for (int i = 0; i < 16; i++) if (g_tst[i].r == r && g_tst[i].fn == a && g_tst[i].f) {   /* (an animation's spawn: learn that character's throw time) */
        u32 ty = r32(r + 0xA94), d = (u32)(now - g_tst[i].f), ci = throw_ci(a);
        if (r32(r + 0xAA8) == 1 && ty < 64 && d >= 8 && d <= 60 && g_tlearn[ty][ci] != d) {   /* (humans only: the computer's throws are quicker) */
            g_tlearn[ty][ci] = (u8)d;
            TLOG("throw time of character %u, kind %u: %u fields", ty, ci, d);
        }
        g_tst[i].f = 0;
    }
    for (int i = 0; i < 8; i++) if (g_eat[i].r == r && g_eat[i].n > 0 && now - g_eat[i].f <= 240) {
        g_eat[i].n--;
        TLOG("racer %08X's own spawn %08X not run (its numbered throw's is the one)", r, a);
        return ret(c, 0);
    }
    return false;
}
/* (SNC_ITEMLOG tests) a racer's character interaction start 0x8004B2F0 (r4: 0x11 goose, 0x12 frog, 0x13 gnome,
   0x19 / 0x1A melee) and the throw spawns its animation event calls (0x80052B20 goose, 0x80052C50 frog, 0x80052D08
   gnome, 0x80052A58 melee) */
static void throw_log(CPUState* c, u32 a);
bool netmgr_throw_hook(CPUState* c, u32 a) {
    static int on = -1; if (on < 0) on = getenv("SNC_ITEMLOG") != NULL;
    if (on && active() && level()) throw_log(c, a);
    return throw_hook(c, a);
}
static void throw_log(CPUState* c, u32 a) {
    u32 r = (u32)c->gpr[3];
    if (r < 0x80000000u || r >= SNC_GRAM_END) return;
    if (a == 0x8004B2F0 && !(c->gpr[4] >= 0x11 && c->gpr[4] <= 0x13) && c->gpr[4] != 0x19 && c->gpr[4] != 0x1A) return;
    fprintf(stderr, "itemlog: %s field %llu: racer %08X (player %d) %s %X (from %08X, call from %d)%c", mode() == 5 ? "host" : "client",
            (unsigned long long)vi_time60(), r, r32(r + 0xAA8) == 1 ? (int)r32(r + 0xA90) + 1 : 0,
            a == 0x8004B2F0 ? "interaction" : "throw spawn", a == 0x8004B2F0 ? (u32)c->gpr[4] : a, (u32)c->lr, net_ent_from(), 10);
}

/* PUMPKIN BOMBS (EntityMine, class 0x802AECD0; user's test of R: "Pumpkin doesn't sync if it hits on host's screen
   but not on client's screen"). The kart that runs into one decides, on its own PC, as the item boxes: a mine's
   PlayerCollision input (0x80034DB8: the racer from its dynamic object's (+0xD4) collision record +0x154 -> +0x24 /
   +0x28; armed while its state +0x50 = 0x802F5AC8; the dropper (+0xD0 id) is safe while its idle timer +0x5C > 0)
   is skipped on the HOST for a remote human's kart; a PLAYER tests its own kart against the armed mines (body
   (+0xD4) -> +0x114 -> +0x90, MINE_R; armed there = visual state +0xCC 0; its own ones safe for 3 s) and tells the host (M_MINE, id), which sets it off as the server (the
   collision's own steps: the explosion's +0xE0 = the mine's +0xD0, the state "exploding" via 0x80034E80). */
enum { M_MINE = 0x29 };
#define MINE_CLASS 0x802AECD0u
#define MINE_ARMED 0x802F5AC8u
#define MINE_R 3.5f
static u32 g_mine_force;
static bool mine_pos(u32 m, float* p) {
    u32 dy = r32(m + 0xD4), b = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x114) : 0;
    if (b < 0x80000000u || b >= (SNC_GRAM_END - 0x1000u)) return false;
    p[0] = rfl(b + 0x90); p[1] = rfl(b + 0x94); p[2] = rfl(b + 0x98);
    return true;
}
bool netmgr_mine_hook(CPUState* c) {
    if (!active() || mode() != 5) return false;
    u32 m = (u32)c->gpr[3], dy = r32(m + 0xD4), rec = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x154) : 0, r = 0;
    if (rec >= 0x80000000u && rec < SNC_GRAM_END) {
        u32 e1 = r32(rec + 0x24), e2 = r32(rec + 0x28);
        if (e1 >= 0x80000000u && e1 < SNC_GRAM_END && r32(e1) == 0x802B05D0u) r = e1;
        else if (e2 >= 0x80000000u && e2 < SNC_GRAM_END && r32(e2) == 0x802B05D0u) r = e2;
    }
    if (!r) return false;
    static u32 lgm, lgn; if (m != lgm) { lgm = m; lgn = 0; }
    if (lg() && ++lgn <= 3) { float mp[3], kp[3]; if (mine_pos(m, mp) && kart_pos(r, kp))
        fprintf(stderr, "netmgr: host: pumpkin %08X (vis %u, state %08X) touched by racer %08X (player %d) at %.1f units%c", m, r32(m + 0xCC), r32(m + 0x50), r, r32(r + 0xAA8) == 1 ? (int)r32(r + 0xA90) + 1 : 0,
                sqrtf((mp[0] - kp[0]) * (mp[0] - kp[0]) + (mp[1] - kp[1]) * (mp[1] - kp[1]) + (mp[2] - kp[2]) * (mp[2] - kp[2])), 10); }
    if (r32(r + 0xAA8) == 1 && (int)r32(r + 0xA90) != my_number()) {
        if (lg() && lgn <= 3) fprintf(stderr, "netmgr: host: pumpkin %08X by player %d's kart here - its own PC decides%c", m, (int)r32(r + 0xA90) + 1, 10);
        return ret(c, 0);
    }
    return false;
}
void netmgr_mine_from(int q, u32 id) {
    u32 head = MINE_CLASS + 112, n = r32(head), m = 0;
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 64; g++, n = r32(n)) if (r32(n - 44 + 4) == id) { m = n - 44; break; }
    if (!m || r32(m + 0x50) != MINE_ARMED) { if (lg()) fprintf(stderr, "netmgr: host: player %d's pumpkin %08X not here or not armed%c", q + 1, id, 10); return; }
    {   static u32 done[16]; static int nd;           /* (once per pumpkin: it stays armed a moment after Explode) */
        for (int i = 0; i < 16; i++) if (done[i] == id) { if (lg()) fprintf(stderr, "netmgr: host: player %d's pumpkin %08X set off already%c", q + 1, id, 10); return; }
        done[nd++ % 16] = id; }
    u32 ex = r32(m + 0xD8), rq = racer_of_player(q);
    /* (the explosion spares the racer whose id is in its +0xE0 (0x80018EB4: r25); the collision puts the pumpkin's
       +0xD0 there - its owner. A player who ran into its OWN pumpkin is to be hit: nobody spared then (user's test
       of U: "the client doesn't take damage from his own pumpkin after the 3 second safety")) */
    if (ex >= 0x80000000u && ex < SNC_GRAM_END) w32(ex + 0xE0, rq && r32(m + 0xD0) == r32(rq + 4) ? 0u : r32(m + 0xD0));
    {   /* (on that kart as this PC has it - a few units behind the player's own: the blast has a small reach) */
        u32 r = racer_of_player(q), dy = r32(m + 0xD4), b = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x114) : 0; float kp[3];
        if (r && b >= 0x80000000u && b < (SNC_GRAM_END - 0x1000u) && kart_pos(r, kp))
            for (int i = 0; i < 3; i++) { u32 u; memcpy(&u, &kp[i], 4); w32(b + 0x90 + 4u * (u32)i, u); }
    }
    bool ok = net_mgr_local_call(0x80034E80u, m, 0, 0);
    if (lg()) fprintf(stderr, "netmgr: host: player %d ran into pumpkin %08X on its PC: set off here%s (owner %08X, its racer %08X)%c", q + 1, m, ok ? "" : " (busy, lost)", r32(m + 0xD0), rq ? r32(rq + 4) : 0, 10);
}
u64 g_my_trap_f;                                 /* (a player: when its own trap was used here) */
static void mine_tick(void) {
    static u32 sent[16]; static u64 sent_f[16];
    if (mode() != 6 || !active() || !level()) return;
    u32 me = racer_of_player(my_number());
    float p[3];
    if (!me || !kart_pos(me, p)) return;
    u64 now = vi_time60();
    u32 head = MINE_CLASS + 112, n = r32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 64; g++, n = r32(n)) {
        u32 m = n - 44, id = r32(m + 4);
        float mp[3];
        if (getenv("SNC_BOXLOG") && now % 60 == 0) { bool okp = mine_pos(m, mp);
            fprintf(stderr, "netmgr: client: pumpkin %08X id %08X vis %u owner %08X pos %s (%.1f %.1f %.1f) kart (%.1f %.1f %.1f)%c", m, id, r32(m + 0xCC), r32(m + 0xD0),
                    okp ? "ok" : "none", okp ? mp[0] : 0, okp ? mp[1] : 0, okp ? mp[2] : 0, p[0], p[1], p[2], 10); }
        if (r32(m) != MINE_CLASS || r32(m + 0xCC) != 0 || !mine_pos(m, mp)) continue;   /* (armed: visual state 0 - the state +0x50 is the host's only) */
        {   /* (my own: safe for its first 3 s - its idle timer is the host's only; mine = the host's pumpkin that came
               within 2 s of my own drop (its +0xD0 is not the dropper on the host's copy)) */
            static u32 seen_id[16]; static u64 seen_f[16]; static bool seen_own[16];
            int k = -1; for (int i = 0; i < 16; i++) if (seen_id[i] == id) k = i;
            if (k < 0) { k = 0; for (int i = 1; i < 16; i++) if (seen_f[i] < seen_f[k]) k = i; seen_id[k] = id; seen_f[k] = now;
                         seen_own[k] = g_my_trap_f && now - g_my_trap_f < 120;
                         if (seen_own[k]) g_my_trap_f = 0;
                         if (lg()) fprintf(stderr, "netmgr: client: pumpkin %08X (id %08X) here, %s%c", m, id, seen_own[k] ? "this PC's own (safe 3 s)" : "not this PC's", 10); }
            if (seen_own[k] && now - seen_f[k] < 180) continue;
        }
        float dx = mp[0] - p[0], dy = mp[1] - p[1], dz = mp[2] - p[2];
        static float rr = -1; if (rr < 0) { const char* e = getenv("SNC_MINE_R"); rr = e && *e ? (float)atof(e) : MINE_R; }   /* (tests: a wider reach) */
        if (dx * dx + dy * dy + dz * dz > rr * rr) continue;
        bool dup = false; for (int i = 0; i < 16; i++) if (sent[i] == id) dup = true;   /* (once per pumpkin) */
        if (dup) continue;
        int k = 0; for (int i = 1; i < 16; i++) if (sent_f[i] < sent_f[k]) k = i;
        sent[k] = id; sent_f[k] = now;
        u32 w[1] = {id};
        send(M_MINE, 0, w, 1);
        if (lg()) fprintf(stderr, "netmgr: client: ran into pumpkin %08X (id %08X) here - the host is told%c", m, id, 10);
    }
}

/* (tests, SNC_NETMGR_LOG) a pumpkin's EntityCollision 0x80034CEC (r4 = the object hit) and Explode 0x80034E80 */
bool netmgr_mine_hook2(CPUState* c, u32 a) {
    if (!active()) return false;
    if (a == 0x80034CEC && mode() == 5 && r32((u32)c->gpr[3]) == MINE_CLASS) {   /* EntityCollision: a remote human's kart's too is its own PC's call */
        /* (the collision record (dynamic object +0x154) +0x24 / +0x28 holds the racer; this input sets the pumpkin off
           without the dropper's safe time - a player's own fresh pumpkin blew up on the host at once, user's test of T) */
        u32 m = (u32)c->gpr[3], dy = r32(m + 0xD4), rec = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x154) : 0;
        for (int k = 0; rec >= 0x80000000u && rec < SNC_GRAM_END && k < 2; k++) {
            u32 e = r32(rec + 0x24 + 4u * (u32)k);
            if (e >= 0x80000000u && e < SNC_GRAM_END && r32(e) == 0x802B05D0u && r32(e + 0xAA8) == 1 && (int)r32(e + 0xA90) != my_number()) {
                static u32 n; if (lg() && ++n <= 20) fprintf(stderr, "netmgr: host: pumpkin %08X hit by player %d's kart (EntityCollision) - its own PC decides%c", m, (int)r32(e + 0xA90) + 1, 10);
                return ret(c, 0);
            }
        }
    }
    if (!lg()) return false;
    if (a == 0x800AFBF0) {                            /* (the state switch: only a mine's "exploding" (0x802F5AD4)) */
        if ((u32)c->gpr[4] != 0x802F5AD4u) return false;
        fprintf(stderr, "netmgr: %s: pumpkin %08X to exploding (from %08X)%c", mode() == 5 ? "host" : "client", (u32)c->gpr[5], (u32)c->lr, 10);
        return false;
    }
    u32 m = (u32)c->gpr[3], o = (u32)c->gpr[4];
    if (r32(m) != MINE_CLASS || (a == 0x80034CEC && !getenv("SNC_BOXLOG"))) return false;
    u32 dy = r32(m + 0xD4), rec = dy >= 0x80000000u && dy < SNC_GRAM_END ? r32(dy + 0x154) : 0;
    u32 e1 = rec >= 0x80000000u && rec < SNC_GRAM_END ? r32(rec + 0x24) : 0, e2 = rec >= 0x80000000u && rec < SNC_GRAM_END ? r32(rec + 0x28) : 0;
    fprintf(stderr, "netmgr: %s: pumpkin %08X %s r4 %08X (class %08X) dyn %08X rec %08X: %08X (%08X) / %08X (%08X)%c", mode() == 5 ? "host" : "client", m,
            a == 0x80034CEC ? "EntityCollision" : "Explode", o, o >= 0x80000000u && o < SNC_GRAM_END ? r32(o) : 0, dy, rec,
            e1, e1 >= 0x80000000u && e1 < SNC_GRAM_END ? r32(e1) : 0, e2, e2 >= 0x80000000u && e2 < SNC_GRAM_END ? r32(e2) : 0, 10);
    return false;
}

/* ONLINE TICK RATE (settings.c, Options > Video): the host's choice, sent to the players every 2 s (M_RATE); kart
   places (net.c free_send) and enemy places (enemy_send_tick) go out that many times a second. */
int g_net_rate = 60;                                     /* a player: the host's (60 until told) */
int settings_tick_rate(void);
int net_rate(void) {
    int r = mode() == 5 && active() ? settings_tick_rate() : mode() == 6 && active() ? g_net_rate : 60;
    return r >= 20 && r <= 60 ? r : 60;
}
static void rate_tick(void) {
    if (mode() != 5 || !active()) { if (mode() != 6) g_net_rate = 60; return; }
    static u64 last; u64 f = vi_time60();
    if (f - last < 120) return;
    last = f;
    u32 w[1] = {(u32)settings_tick_rate()};
    send(0x2A, 0, w, 1);
}
