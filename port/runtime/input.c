/* Controller state for the SI ports, through SDL3.
   Port 0: keyboard + the first gamepad (the one that pressed Start on the title screen, if one did). Ports 1-3:
   further gamepads. LOCAL MULTIPLAYER (its character select and races): each port is the device its player has
   ("the players' devices" below: they join on the character select).
   Bindings (Options > Controls remaps them, settings.txt keeps them; see "bindings" below), defaults:
   Keyboard (the user's layout, 2026-11-26): W = A (gas) + stick up, S = B (brake) + stick down, A / D = stick
   left / right, N = Y (attack), M = L (item), Space = R (jump), Left Shift = Z (look back), C = X, Enter = Start,
   I/J/K/L = C-stick, T/F/G/H = D-pad up/left/down/right.
   Gamepad: south = A, west = B, east = X, north = Y, right shoulder = Z, triggers = L / R (analog), sticks,
   d-pad, start.
   Scripted presses for tests: SNC_PRESS="field:BUTTONS[:fields],..." (VI fields; buttons joined with +, e.g.
   600:A, 900:START:20, 1200:A+UP; SU/SD/SL/SR = main stick). P2..P4 in the button list sends a press to that
   port instead of port 1 (900:P2+START); SNC_PADS=n connects ports 1..n for scripts (multiplayer tests). */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u16 buttons; u8 sx, sy, cx, cy, tl, tr; bool connected; } PadState;

enum { B_LEFT = 0x0001, B_RIGHT = 0x0002, B_DOWN = 0x0004, B_UP = 0x0008, B_Z = 0x0010, B_R = 0x0020,
       B_L = 0x0040, B_A = 0x0100, B_B = 0x0200, B_X = 0x0400, B_Y = 0x0800, B_START = 0x1000 };

static bool g_sdl;
#define MAX_PADS 8
static SDL_Gamepad* g_pads[MAX_PADS];
static int g_npads;
static bool g_opened;

typedef struct { u64 field; u32 fields; u16 buttons; int sx, sy, port; } Press;
static Press g_script[512];
static int g_nscript = -1;
static int g_script_pads = 1;

static void parse_script(void) {
    g_nscript = 0;
    const char* np = getenv("SNC_PADS");
    if (np) { g_script_pads = atoi(np); if (g_script_pads < 1) g_script_pads = 1; if (g_script_pads > 4) g_script_pads = 4; }
    const char* e = getenv("SNC_PRESS");
    if (!e) return;
    char tmp[16384];
    strncpy(tmp, e, sizeof tmp - 1);
    tmp[sizeof tmp - 1] = 0;
    /* no strtok: the button list below is split too, and strtok keeps one global position */
    for (char* item = tmp; item && *item && g_nscript < 512;) {
        char* next = strchr(item, ',');
        if (next) *next++ = 0;
        Press p = {0};
        char* c1 = strchr(item, ':');
        if (!c1) { item = next; continue; }
        *c1 = 0;
        p.field = strtoull(item, NULL, 10);
        char* c2 = strchr(c1 + 1, ':');
        p.fields = 10;
        if (c2) { *c2 = 0; p.fields = (u32)atoi(c2 + 1); }
        for (char* b = c1 + 1; b && *b;) {
            char* nb = strchr(b, '+');
            if (nb) *nb++ = 0;
            if (!strcmp(b, "A")) p.buttons |= B_A; else if (!strcmp(b, "B")) p.buttons |= B_B;
            else if (!strcmp(b, "X")) p.buttons |= B_X; else if (!strcmp(b, "Y")) p.buttons |= B_Y;
            else if (!strcmp(b, "Z")) p.buttons |= B_Z; else if (!strcmp(b, "L")) p.buttons |= B_L;
            else if (!strcmp(b, "R")) p.buttons |= B_R; else if (!strcmp(b, "START")) p.buttons |= B_START;
            else if (!strcmp(b, "UP")) p.buttons |= B_UP; else if (!strcmp(b, "DOWN")) p.buttons |= B_DOWN;
            else if (!strcmp(b, "LEFT")) p.buttons |= B_LEFT; else if (!strcmp(b, "RIGHT")) p.buttons |= B_RIGHT;
            else if (!strcmp(b, "SU")) p.sy = 1; else if (!strcmp(b, "SD")) p.sy = -1;
            else if (!strcmp(b, "SL")) p.sx = -1; else if (!strcmp(b, "SR")) p.sx = 1;
            else if (b[0] == 'P' && b[1] >= '1' && b[1] <= '4' && !b[2]) p.port = b[1] - '1';
            b = nb;
        }
        g_script[g_nscript++] = p;
        item = next;
    }
}

/* net.c (tests): a new press script, its times counted from `base` (a session's start) */
void input_script_set(const char* s, unsigned long long base) {
    static char buf[16400];
    snprintf(buf, sizeof buf, "SNC_PRESS=%s", s);
    putenv(buf);
    g_nscript = -1;
    parse_script();
    for (int i = 0; i < g_nscript; i++) g_script[i].field += base;
}

/* SNC_VPADS="Name|Name" (tests, with SNC_HOSTINPUT=1): virtual gamepads in place of the PC's own;
   SNC_VPADPRESS="field:pad:button[:fields],...": SDL gamepad button numbers held on them; button "out" / "in":
   the pad unplugged / plugged in */
static int g_vpads = -1;
static SDL_JoystickID g_vid[MAX_PADS];
static char g_vname[MAX_PADS][64];
static void vpad_in(int k) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD; d.naxes = SDL_GAMEPAD_AXIS_COUNT; d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT; d.name = g_vname[k];
    d.vendor_id = 0x1234; d.product_id = (Uint16)(1 + k);
    g_vid[k] = SDL_AttachVirtualJoystick(&d);
}
static void vpads_tick(void) {
    static u64 last = ~0ull; const u64 f = vi_fields();
    if (g_vpads <= 0 || f == last) return;
    last = f;
    const char* e = getenv("SNC_VPADPRESS");
    if (!e) return;
    static u32 down[MAX_PADS]; u32 now[MAX_PADS] = {0};
    for (const char* p = e; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : NULL) {
        unsigned long long at; int k; char w[8] = {0};
        if (sscanf(p, "%llu:%d:%7[a-z0-9]", &at, &k, w) != 3 || k < 0 || k >= g_vpads) continue;
        if (w[0] == 'o') { if (f == at && g_vid[k]) { SDL_DetachVirtualJoystick(g_vid[k]); g_vid[k] = 0; } continue; }
        if (w[0] == 'i') { if (f == at && !g_vid[k]) vpad_in(k); continue; }
        if ((w[0] == 'l' || w[0] == 'r') && w[1] == 't') {   /* "lt" / "rt": the trigger pulled in 6 fields, held, let go over 40 with a wobble (a worn spring) */
            int n = 60; sscanf(p, "%*llu:%*d:%*[a-z]:%d", &n);
            const s64 t = (s64)(f - at); SDL_Joystick* j = g_vid[k] ? SDL_GetJoystickFromID(g_vid[k]) : NULL;
            if (j && f >= at && t <= n + 48) {
                int v = t < 6 ? (int)t * 5461 : t < 6 + n ? 32767 : t < 46 + n ? 32767 - (int)(t - 6 - n) * 819 + ((t & 1) ? 2200 : -2200) : 0;
                v = v < 0 ? 0 : v > 32767 ? 32767 : v;
                SDL_SetJoystickVirtualAxis(j, w[0] == 'l' ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, (Sint16)(v * 2 - 32767));
            }
            continue;
        }
        if (!strcmp(w, "rec")) {      /* "rec:<ms>": both pads' left trigger from a recording (SNC_VPADREC: "seconds (lt, rt) (lt, rt)" lines), from that time */
            static struct { int ms, v[2]; } rc[4096]; static int nr = -1;
            if (nr < 0) {
                FILE* h = fopen(getenv("SNC_VPADREC") ? getenv("SNC_VPADREC") : "", "r"); char ln[128]; double s; int a, b, c, d;
                for (nr = 0; h && nr < 4096 && fgets(ln, sizeof ln, h);) if (sscanf(ln, "%lf (%d, %d) (%d, %d)", &s, &a, &b, &c, &d) == 5) { rc[nr].ms = (int)(s * 1000); rc[nr].v[0] = a; rc[nr++].v[1] = c; }
                if (h) fclose(h);
            }
            int from = 0; sscanf(p, "%*llu:%*d:%*[a-z]:%d", &from);
            u32 vi_get_hz(void);
            SDL_Joystick* j = g_vid[k] ? SDL_GetJoystickFromID(g_vid[k]) : NULL;
            if (j && f >= at && k < 2) {
                const int ms = from + (int)((double)(f - at) * 1000.0 / vi_get_hz()); int v = 0;
                for (int i = 0; i < nr && rc[i].ms <= ms; i++) v = rc[i].v[k];
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, (Sint16)(v * 257 - 32768));
            }
            continue;
        }
        if ((w[0] == 'l' || w[0] == 'z') && w[1] >= '0' && w[1] <= '9') {      /* "l85:<n>": the left trigger full for n fields, eased to 85 % (with a wobble) for n, let go */
            int n = 60; sscanf(p, "%*llu:%*d:%*[a-z0-9]:%d", &n);
            const s64 t = (s64)(f - at); SDL_Joystick* j = g_vid[k] ? SDL_GetJoystickFromID(g_vid[k]) : NULL;
            if (j && f >= at && t <= 2 * n + 12) {
                const int to = atoi(w + 1) * 327;
                int v = t < 6 ? (int)t * 5461 : t < n ? 32767 : t < 2 * n ? to + ((t & 1) ? 300 : -300) : t < 2 * n + 10 ? to * (int)(2 * n + 10 - t) / 10 : 0;
                v = v < 0 ? 0 : v > 32767 ? 32767 : v;
                if (w[0] == 'z' && v < 32000) v = v * 8 & 32767;       /* ("z85": a bad copy, that starts over 8 times on the way) */
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, (Sint16)(v * 2 - 32767));
            }
            continue;
        }
        int n = 8; sscanf(p, "%*llu:%*d:%*[0-9]:%d", &n);
        if (f >= at && f < at + (u64)n) now[k] |= 1u << (atoi(w) & 31);
    }
    for (int k = 0; k < g_vpads; k++) {
        SDL_Joystick* j = g_vid[k] ? SDL_GetJoystickFromID(g_vid[k]) : NULL;
        if (!j) continue;
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) if ((now[k] ^ down[k]) >> b & 1) SDL_SetJoystickVirtualButton(j, b, (now[k] >> b & 1) != 0);
        down[k] = now[k];
    }
    SDL_UpdateGamepads();
}
/* SNC_KEYTEST=field:scancode:fields,... (tests, with SNC_HOSTINPUT=1): keys held as if pressed, from that field; a
   fourth ":1" - as if a program had sent it (rawkeys.c) */
static bool g_kt_on, g_kt_sent[SDL_SCANCODE_COUNT];
const bool* input_keytest(const bool* k) {
    static int on = -1; static char spec[1024];
    if (on < 0) { const char* e = getenv("SNC_KEYTEST"); on = e != NULL; if (e) snprintf(spec, sizeof spec, "%s", e); }
    if (!on || !k) return k;
    static bool cp[SDL_SCANCODE_COUNT];
    memcpy(cp, k, sizeof cp); g_kt_on = true; memset(g_kt_sent, 0, sizeof g_kt_sent);
    unsigned long long f = (unsigned long long)vi_fields();
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", spec);
    for (char* it = strtok(tmp, ","); it; it = strtok(NULL, ",")) {
        unsigned long long at; int sc, n, sent = 0;
        if (sscanf(it, "%llu:%d:%d:%d", &at, &sc, &n, &sent) >= 3 && f >= at && f < at + (unsigned long long)n && sc > 0 && sc < SDL_SCANCODE_COUNT) { cp[sc] = true; g_kt_sent[sc] = sent != 0; }
    }
    return cp;
}
/* the keys of the keyboard as a player's device: with a gamepad connected only those pressed on a real keyboard
   (rawkeys.c: Steam's desktop layout sends arrows and Enter for a controller - player 1's moved player 2) */
static const bool* real_keys(const bool* k) {
    const bool* rawkeys_filter(const bool* k);
    if (!k || !g_npads) return k;
    if (!g_kt_on) return rawkeys_filter(k);
    static bool cp[SDL_SCANCODE_COUNT];                        /* (tests) */
    for (int i = 0; i < SDL_SCANCODE_COUNT; i++) cp[i] = k[i] && !g_kt_sent[i];
    return cp;
}
static bool pad_wanted(SDL_JoystickID id) { return g_vpads <= 0 || SDL_IsJoystickVirtual(id); }

static void open_pads(void) {
    g_opened = true;
    g_sdl = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    /* SNC_HOSTINPUT=0: no keyboard and no host gamepads (scripted presses only). For exact comparisons between
       runs: a connected controller's stick / trigger values and its very presence (ports 1-3) reach the game. */
    const char* hi = getenv("SNC_HOSTINPUT");
    if (hi && !strcmp(hi, "0")) g_sdl = false;
    if (getenv("SNC_VPADS")) { g_sdl = true; SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); }                     /* (tests: no window needed) */
    if (!g_sdl) return;
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    g_vpads = 0;
    {   const char* e = getenv("SNC_VPADS");
        for (const char* p = e; p && *p && g_vpads < MAX_PADS; ) {
            size_t l = strcspn(p, "|");
            snprintf(g_vname[g_vpads], sizeof g_vname[0], "%.*s", (int)l, p);
            vpad_in(g_vpads++);
            p += l; if (*p) p++;
        }
        if (g_vpads) { int n2 = 0; SDL_JoystickID* q = SDL_GetGamepads(&n2); SDL_free(q); fprintf(stderr, "input: %d virtual gamepad(s), %d gamepads in all%c", g_vpads, n2, 10); }
    }
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n && g_npads < MAX_PADS; i++) {
        SDL_Gamepad* g = pad_wanted(ids[i]) ? SDL_OpenGamepad(ids[i]) : NULL;
        if (g) g_pads[g_npads++] = g;
    }
    SDL_free(ids);
}

/* gamepads plugged in or out while the game runs: every 30 fields the list is brought up to date (the ones still
   connected keep their order and port, new ones are added after them) */
static void pads_refresh(void) {
    if (!g_sdl) return;
    static u64 last;
    u64 f = vi_time60();
    if (f - last < 30 && last) return;
    last = f;
    int n = 0, k = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    SDL_Gamepad* keep[MAX_PADS];
    for (int i = 0; i < g_npads; i++) {
        if (g_pads[i] && SDL_GamepadConnected(g_pads[i])) keep[k++] = g_pads[i];
        else if (g_pads[i]) SDL_CloseGamepad(g_pads[i]);
    }
    for (int i = 0; i < n && k < MAX_PADS; i++) {
        bool have = !pad_wanted(ids[i]);
        for (int j = 0; j < k; j++) if (SDL_GetGamepadID(keep[j]) == ids[i]) have = true;
        if (!have) { SDL_Gamepad* g = SDL_OpenGamepad(ids[i]); if (g) keep[k++] = g; }
    }
    SDL_free(ids);
    for (int i = 0; i < MAX_PADS; i++) g_pads[i] = i < k ? keep[i] : NULL;
    g_npads = k;
}

/* ---- THE PLAYERS' DEVICES (user 2026-12-25: local multiplayer's devices are chosen on the character select itself:
   "have the input devices to need to press "Start" or "A" to join. Then if they press B or back button, they can leave
   the player slot. Only player 1 should be able to press back fully to leave the character select screen"; "a better way
   to select player one is to select the input device that is used when the "Select players" options are selected") ----
   A device: 0 none, DEV_KEYS the keyboard, else a gamepad's SDL id. Player 1 has the one that chose 2 / 3 / 4 Player;
   the others' slots are empty when the character select comes up (the game shows "Press START to join" on the
   panel of a port without a controller) and a device without a slot that presses Start / A gets the first empty one.
   A racing player whose gamepad goes out gets it back, or the next one plugged in. */
#define DEV_KEYS (-1)
static int g_dev[4];                             /* players 1-4 */
static bool g_dev_lost[4];                       /* its gamepad went out during a race */
static int g_twin[4];                            /* the other gamepad that is the same controller (slots_tick) */
static int g_lost_max[4];                        /* ... the newest gamepad there was then: a later one takes its place */
static bool g_own;                               /* the slots count: each port is its player's device alone, from the
                                                    character select until the player count is asked for again */
static int g_menu_pad;                           /* the gamepad last pressed in the menus: port 1's (0: none yet) */
static int g_go_dev;                             /* the device of the last Start / A (Enter / Space, a click) */
static int g_first_dev;                          /* ... when the number of players was chosen: player 1's */
static SDL_Gamepad* dev_pad(int d) {
    if (d > 0) for (int i = 0; i < g_npads; i++) if (g_pads[i] && (int)SDL_GetGamepadID(g_pads[i]) == d) return g_pads[i];
    return NULL;
}
static bool dev_live(int d) { return d == DEV_KEYS ? g_sdl : dev_pad(d) != NULL; }
static int dev_slot(int d) { for (int p = 0; p < 4; p++) if (d && g_dev[p] == d) return p; return -1; }
static int dev_first(void) { return dev_live(g_first_dev) ? g_first_dev : DEV_KEYS; }
static const char* dev_name(int d) { SDL_Gamepad* g = dev_pad(d); const char* n = g ? SDL_GetGamepadName(g) : NULL; return n ? n : d == DEV_KEYS ? "Keyboard" : d ? "Controller" : "None"; }
int input_player_dev(int p) { return g_dev[p & 3]; }

/* the gamepad of port k outside local multiplayer: the one last used in the menus first, then the others in order */
static SDL_Gamepad* plain_pad(int k) {
    SDL_Gamepad* t = dev_pad(g_menu_pad);
    if (!t) return k < g_npads ? g_pads[k] : NULL;
    if (k == 0) return t;
    for (int i = 0; i < g_npads; i++) if (g_pads[i] != t && --k == 0) return g_pads[i];
    return NULL;
}
SDL_Gamepad* input_menu_pad(void) { return plain_pad(0); }      /* (ui.c: the port's own pages; in a local game's pause any player's) */
/* local multiplayer: the game's mode word (0x803B2C8C) is 1 once Multiplayer > Local is chosen, 2-4 = that many players */
static u32 g_rd32(u32 a);
static int local_mode(void) {
    int net_mgr_me(void); bool net_ticks_on(void);
    if (!g_sdl || net_mgr_me() >= 0 || net_ticks_on()) return 0;
    const u32 m = g_rd32(0x803B2C8Cu);
    return m >= 1 && m <= 4 ? (int)m : 0;
}
/* the views of a local split screen game (2-4), 0 none (single player, online): gx.c, ui.c - where the UI goes */
int input_local_players(void) {
    int net_mgr_me(void); bool net_ticks_on(void);
    if (net_mgr_me() >= 0 || net_ticks_on()) return 0;
    const u32 m = g_rd32(0x803B2C8Cu);
    return m >= 2 && m <= 4 ? (int)m : 0;
}
bool input_in_play(void);
/* the slots, once a field (port 1's turn). cs: the character select is up; players: how many the game plays (2-4; 1 or
   0: no local game yet, the menus are player 1's) */
/* ONE CONTROLLER SHOWN TWICE (user 2026-12-25: player 1's A "adds a player 2 even when player 1 already is using the
   same input device"): Windows' "Xbox HID Controller" driver offers an XInput pad of its own for a controller that
   already is one (Steam and pad mappers can too), and XInput does not say which belong together. Their presses do: a
   gamepad's Start / A joins 0.1 s later, and not when a gamepad that has a player pressed the same button within that
   time (two people in the same tenth of a second: the second presses again). */
#define TWIN_T ((u64)CPU_HZ / 10)
static bool g_hush[4];                           /* the press that took the slot, until it is let go */
static void slots_tick(bool cs, int players) {
    static int was_players;
    if (players >= 2 && was_players < 2) {
        g_first_dev = g_go_dev;
        if (getenv("SNC_INPUTLOG")) fprintf(stderr, "input: field %llu %d players chosen with: %s%c", (unsigned long long)vi_fields(), players, dev_name(dev_first()), 10);
    }
    was_players = players;
    if (players < 2) g_own = false;
    static u64 last = ~0ull; static bool was_cs, prev_go[MAX_PADS + 1], prev_b[MAX_PADS + 1];
    if (last == vi_fields()) return;
    last = vi_fields();
    const bool lg = getenv("SNC_INPUTLOG") != NULL;
    if (cs && !g_own) { g_own = true; memset(g_twin, 0, sizeof g_twin); memset(g_dev, 0, sizeof g_dev); memset(g_hush, 0, sizeof g_hush); memset(g_dev_lost, 0, sizeof g_dev_lost); g_dev[0] = dev_first(); }
    if (!g_own) { cs = false; memset(g_dev, 0, sizeof g_dev); memset(g_dev_lost, 0, sizeof g_dev_lost); }
    for (int p = 0; p < 4; p++) if (g_dev[p] && !dev_live(g_dev[p])) {
        if (lg) fprintf(stderr, "input: field %llu P%d's device went out%c", (unsigned long long)vi_fields(), p + 1, 10);
        g_dev[p] = 0; g_dev_lost[p] = p == 0 || !cs;
        g_lost_max[p] = 0;
        for (int i = 0; i < g_npads; i++) { const int d = (int)SDL_GetGamepadID(g_pads[i]); if (d > g_lost_max[p]) g_lost_max[p] = d; }
    }
    for (int p = 0; p < 4; p++) if (g_dev_lost[p] && !g_dev[p])
        for (int i = 0; i < g_npads && !g_dev[p]; i++) { const int d = (int)SDL_GetGamepadID(g_pads[i]); if (d > g_lost_max[p] && dev_slot(d) < 0) { g_dev[p] = d; g_dev_lost[p] = false; } }
    if (cs && !g_dev[0]) { g_dev[0] = DEV_KEYS; if (dev_slot(DEV_KEYS) == 0) for (int q = 1; q < 4; q++) if (g_dev[q] == DEV_KEYS) g_dev[q] = 0; }
    static struct { int d, btn; u64 at; bool wait; } pr[MAX_PADS];   /* each gamepad's last Start (1) / A (2) */
    for (int i = 0; i < MAX_PADS; i++) {
        SDL_Gamepad* g = i < g_npads ? g_pads[i] : NULL;
        const int d = g ? (int)SDL_GetGamepadID(g) : 0;
        if (pr[i].d != d) { memset(&pr[i], 0, sizeof pr[i]); pr[i].d = d; prev_go[i] = true; }   /* (another one here: a new press only) */
        const int btn = !g ? 0 : (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START) ? 1 : 0) | (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH) ? 2 : 0);
        if (btn && !prev_go[i]) { pr[i].btn = btn; pr[i].at = g_m.cycles; pr[i].wait = cs && was_cs && dev_slot(d) < 0; }
        if (!cs) pr[i].wait = false;
    }
    const bool* snc_keys(void); const bool* k = real_keys(snc_keys());
    for (int i = 0; i <= MAX_PADS; i++) {
        SDL_Gamepad* g = i < MAX_PADS && i < g_npads ? g_pads[i] : NULL;
        const int d = i == MAX_PADS ? DEV_KEYS : g ? (int)SDL_GetGamepadID(g) : 0;
        const bool go = g ? SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START) || SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH)
                          : d == DEV_KEYS && k && (k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER] || k[SDL_SCANCODE_SPACE]);
        const bool b = g ? SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST) || SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK)
                         : d == DEV_KEYS && k && (k[SDL_SCANCODE_ESCAPE] || k[SDL_SCANCODE_BACKSPACE]);
        int p = dev_slot(d);
        if (p >= 0 && !go && !b) g_hush[p] = false;
        bool join = cs && was_cs && d == DEV_KEYS && p < 0 && go && !prev_go[i];
        if (g && pr[i].wait && g_m.cycles - pr[i].at >= TWIN_T) {
            pr[i].wait = false; join = p < 0;
            for (int j = 0; j < g_npads && j < MAX_PADS && join; j++) {
                const u64 a = pr[j].at, z = pr[i].at;
                if (j != i && dev_slot(pr[j].d) >= 0 && pr[j].btn == pr[i].btn && (a > z ? a - z : z - a) <= TWIN_T) {
                    join = false; g_twin[dev_slot(pr[j].d)] = d;
                    if (lg) fprintf(stderr, "input: field %llu gamepad %d pressed with P%d's: the same controller%c", (unsigned long long)vi_fields(), i, dev_slot(pr[j].d) + 1, 10);
                }
            }
        }
        if (join) {
            for (p = 1; p < players && g_dev[p]; p++) ;
            if (p < players) { g_dev[p] = d; g_hush[p] = true; if (lg) fprintf(stderr, "input: field %llu P%d joins: %s%c", (unsigned long long)vi_fields(), p + 1, dev_name(d), 10); }
        } else if (cs && p > 0 && b && !prev_b[i]) {
            int ui_cs_browsing(int player);
            if (ui_cs_browsing(p) == 1) { g_dev[p] = 0; if (lg) fprintf(stderr, "input: field %llu P%d leaves%c", (unsigned long long)vi_fields(), p + 1, 10); }
        }
        prev_go[i] = go; prev_b[i] = b;
    }
    was_cs = cs;
}
bool input_own_devices(void) { return g_own; }

static u8 axis8(Sint16 v, bool invert) {
    int x = v / 256;                      /* -128..127 */
    if (invert) x = -x - 1;
    x += 128;
    return (u8)(x < 0 ? 0 : x > 255 ? 255 : x);
}

/* SNC_AUTODRIVE=field[:sign[:until]] (tests): from that field (to until), port 1 holds A and steers the human racer
   along the game's racing line (races only end when the player finishes), backs out when stuck, and taps A every
   2 s when there is no race to drive (menus, results). sign -1 flips the steering. Racers: [[0x802B8980]+0xE8], stride 0x980, kart
   type word +4 = 0x80344510, entity = [[kart+0x2EC]+0x2E0] with +0xAA8 = 1 (human); kart position +0x1F0. Line:
   path object [0x8032819C] (+4 node count, +8 section offsets, +12 nodes of 16 bytes: s16 x, y, z, next), entity
   +0xC4 = [section, start node, current node, next section]. Heading = direction of travel. */
static u32 g_rd32(u32 a) { const u8* p = ram_at(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static s16 g_rd16(u32 a) { const u8* p = ram_at(a); return (s16)(p[0] << 8 | p[1]); }
static float g_rdf(u32 a) { u32 v = g_rd32(a); float f; memcpy(&f, &v, 4); return f; }
static bool g_okp(u32 p) { return p >= 0x80000000u && p < 0x80000000u + SNC_GAME_RAM; }

static s64 g_auto_from = -2, g_auto_until = -1;
bool g_tool_autodrive;                       /* the F1 tool's "Drive by itself" (tool_phys.c) */
static bool g_auto_menu;                     /* no race to drive (menus, results): tap A instead */
static int g_auto_sign = 1;

/* returns true while backing out of a wall (then: B instead of A) */
static bool autodrive(int* steer) {
    static u64 last_field, reverse_until;
    static float lx, lz, hx, hz;
    static int last_steer, still;
    static bool moved;
    u64 f = vi_fields();
    bool rev = f < reverse_until;
    if (f == last_field) { *steer = last_steer; return rev; }
    last_field = f;
    *steer = last_steer = 0;
    g_auto_menu = true;
    u32 base = g_rd32(0x802B8980);
    if (!g_okp(base)) return false;
    u32 k0 = g_rd32(base + 0xE8);
    if (!g_okp(k0) || g_rd32(k0 + 4) != 0x80344510u) return false;
    u32 kart = 0, ent = 0;
    int net_session_me(void);
    int me = net_session_me();                                   /* (online: this PC's player's kart - view me + 1) */
    for (int n = 0; n < 8; n++) {
        u32 k = k0 + 0x980u * n;
        if (g_rd32(k + 4) != 0x80344510u) break;
        u32 car = g_rd32(k + 0x2EC), e = g_okp(car) ? g_rd32(car + 0x2E0) : 0;
        int net_mgr_me(void);
        u32 want = net_mgr_me() >= 0 || me < 0 ? 1u : (u32)(me + 1);         /* (host / client modes: this PC's racer has view 1) */
        if (g_okp(e) && g_rd32(e + 0xAA8) == 1 && ((me < 0 && !input_local_players()) || g_rd32(e + 2512) == want)) { kart = k; ent = e; break; }
    }
    if (!kart) return rev;
    static u32 fin_ent;
    if (g_rd32(ent + 0xAA0) >= 3) {                              /* player state: 3 finished, 4 lap-times screen */
        if (fin_ent != ent) {
            fin_ent = ent;
            fprintf(stderr, "[auto] finished at field %llu, best lap %.2f s\n", (unsigned long long)f, g_rdf(ent + 0xADC));
        }
        return false;
    }
    g_auto_menu = false;
    /* SNC_AUTOWIN=1 (tests that need a win: podium, unlocks): at the start of each race the player is put on the
       last lap (lap counter entity +0xAD4 = laps required +0xAD8 - 1), so one lap wins it */
    static u32 won_ent;
    static int autowin = -1;
    if (autowin < 0) autowin = getenv("SNC_AUTOWIN") != NULL;
    if (autowin && ent != won_ent) {
        u32 laps = g_rd32(ent + 0xAD8);
        if (laps > 1 && laps < 10 && g_rd32(ent + 0xAD4) == 0) {
            u8* p = ram_at(ent + 0xAD4);
            u32 v = laps - 1;
            p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
            won_ent = ent;
            fprintf(stderr, "[auto] SNC_AUTOWIN: player put on lap %u of %u\n", laps, laps);
        }
    }
    float px = g_rdf(kart + 0x1F0), pz = g_rdf(kart + 0x1F8);
    float vx = px - lx, vz = pz - lz;
    lx = px; lz = pz;
    float v2 = vx * vx + vz * vz;
    if (!rev && v2 > 0.0004f && v2 < 100.f) { hx = vx; hz = vz; }
    if (v2 > 0.01f && v2 < 100.f) moved = true;
    /* stuck: hardly moving for 1.5 s after the start -> reverse with the wheels turned the other way for 1.5 s */
    static int tries;
    still = (!rev && moved && v2 < 0.0009f) ? still + 1 : 0;
    if (still > 45) { reverse_until = f + 120; still = 0; rev = true; tries++; }
    u32 path = g_rd32(0x8032819C);
    u32 nn = 0, offs = 0, arr = 0;
    if (g_okp(path)) { nn = g_rd32(path + 4); offs = g_rd32(path + 8); arr = g_rd32(path + 12); }
    const u8* rec = ram_at(ent + 0xC4);
    int i = rec[2];
    float tx = px, tz = pz;
    if (!g_okp(offs) || !g_okp(arr) || nn < 2 || nn > 4000) {
        /* no track path (a client in host / client mode: the host owns the race's progress): follow the trail the
           other human's kart leaves (the host drives by the path) - breadcrumbs every 8 units */
        static float crumb[4096][2];
        static int ncrumb, next;
        static u32 trail_k0;
        if (trail_k0 != k0) { trail_k0 = k0; ncrumb = next = 0; }
        for (int n = 0; n < 8; n++) {
            u32 k = k0 + 0x980u * n;
            if (g_rd32(k + 4) != 0x80344510u) break;
            u32 car = g_rd32(k + 0x2EC), e = g_okp(car) ? g_rd32(car + 0x2E0) : 0;
            if (k == kart || !g_okp(e) || g_rd32(e + 0xAA8) != 1) continue;
            float ox = g_rdf(k + 0x1F0), oz = g_rdf(k + 0x1F8);
            if (ncrumb < 4096 && (ncrumb == 0 || (ox - crumb[ncrumb - 1][0]) * (ox - crumb[ncrumb - 1][0]) +
                                                 (oz - crumb[ncrumb - 1][1]) * (oz - crumb[ncrumb - 1][1]) > 64.f)) {
                crumb[ncrumb][0] = ox; crumb[ncrumb][1] = oz; ncrumb++;
            }
            break;
        }
        /* the next crumb not yet reached (16 units); skip ahead to the nearest of the next 40 when off the trail */
        int bi = next; float bd = 1e30f;
        for (int j = next; j < ncrumb && j < next + 40; j++) {
            float ddx = crumb[j][0] - px, ddz = crumb[j][1] - pz, d2 = ddx * ddx + ddz * ddz;
            if (d2 < bd) { bd = d2; bi = j; }
        }
        next = bi;
        while (next < ncrumb && (crumb[next][0] - px) * (crumb[next][0] - px) + (crumb[next][1] - pz) * (crumb[next][1] - pz) < 16.f * 16.f) next++;
        if (next >= ncrumb) return rev;
        tx = crumb[next][0]; tz = crumb[next][1];
        nn = 0;
    }
    for (int step = 0; step < 32 && nn && i >= 0 && i < (int)nn; step++) {
        tx = g_rd16(arr + 16u * i); tz = g_rd16(arr + 16u * i + 4);
        /* first node ahead along the track (node direction +8, x / z) and not too close */
        float ddx = g_rd16(arr + 16u * i + 8), ddz = g_rd16(arr + 16u * i + 12);
        bool ahead = (tx - px) * ddx + (tz - pz) * ddz > 0.f;
        if (ahead && (tx - px) * (tx - px) + (tz - pz) * (tz - pz) > 16.f * 16.f) break;
        int nx = g_rd16(arr + 16u * i + 6);
        if (nx < 0) {                                         /* chain end: the next section's point */
            u16 o = (u16)g_rd16(offs + 2u * rec[3]);
            tx = g_rd16(path + o); tz = g_rd16(path + o + 4);
            break;
        }
        i = nx;
    }
    float dx = tx - px, dz = tz - pz;
    if (hx * hx + hz * hz == 0.f || dx * dx + dz * dz < 1e-3f) return rev;
    float cross = hx * dz - hz * dx, dot = hx * dx + hz * dz;
    float a = SDL_atan2f(cross, dot);                         /* radians, + = target to one side */
    int s = (int)(a * -90.f) * g_auto_sign;               /* stick right = turn toward -angle */
    if (rev) s = ((s > 0) ^ (tries & 1)) ? -100 : 100;   /* every other attempt backs out the other way */
    *steer = last_steer = s > 100 ? 100 : s < -100 ? -100 : s;
    static FILE* lg;
    static int lgi = -1;
    if (lgi < 0) { const char* e = getenv("SNC_AUTOLOG"); lgi = e && (lg = fopen(e, "w")) != NULL; }
    if (lg && f % 10 == 0)
        fprintf(lg, "%llu pos %.1f %.1f head %.2f %.2f rec %02x %02x %02x %02x node %d tgt %.0f %.0f ang %.2f steer %d lap %u\n",
                (unsigned long long)f, px, pz, hx, hz, rec[0], rec[1], rec[2], rec[3], i, tx, tz, a, *steer, g_rd32(ent + 0xAD4));
    return rev;
}

/* SNC_KARTLOG=path (Dolphin oracle, tools/oracle.py): at the start of every field, one line with the field, the
   logic tick counter [0x803EE16C] and the human racer's kart state as raw words (exact comparison): body matrix
   +0x60..+0x9C, centre of mass +0x1F0, velocity +0x210, angular momentum +0x220 (vec4 each), steer / throttle /
   brake +0x5BC..+0x5C4, the 4 wheel rays +0x340 (0x60 each: hit point, normal, fraction, material), grounded +0x570, air timer +0x590. Reads only. */
static void kartlog_write(u64 field, bool from_step);
void input_kartlog(u64 field) { kartlog_write(field, false); }
/* debug builds (trial/steplog_dbg.txt: a patch at the return of the physics step 0x801C4230): with
   SNC_KARTLOG_STEP=1 the lines are written once per physics step instead of per field, the first column = the
   step's number since the log began - the same point of the game logic in every run, whatever the timing */
void snc_steplog(void) {
    static u64 n;
#ifdef SNC_NETX_STUDY
    { void snc_netx_step(u64); snc_netx_step(n); }
#endif
    kartlog_write(n++, true);
}
static void kartlog_write(u64 field, bool from_step) {
    static FILE* lg;
    static int on = -1, all, steps;           /* SNC_KARTLOG_ALL=1: a line for EVERY racer (netcode studies: is the
                                                 game logic the same under other rendering conditions?
                                                 tools/kartcmp.py compares two logs tick by tick) */
    if (on < 0) {
        const char* e = getenv("SNC_KARTLOG");
        on = e && (lg = fopen(e, "w")) != NULL; all = getenv("SNC_KARTLOG_ALL") != NULL; steps = getenv("SNC_KARTLOG_STEP") != NULL;
    }
    if (!on || from_step != (steps != 0)) return;
    u32 base = g_rd32(0x802B8980);
    if (!g_okp(base)) return;
    u32 k0 = g_rd32(base + 0xE8);
    if (!g_okp(k0) || g_rd32(k0 + 4) != 0x80344510u) return;
    for (int n = 0; n < 8; n++) {
        u32 k = k0 + 0x980u * n;
        if (g_rd32(k + 4) != 0x80344510u) break;
        u32 car = g_rd32(k + 0x2EC), e = g_okp(car) ? g_rd32(car + 0x2E0) : 0;
        if (!all && (!g_okp(e) || g_rd32(e + 0xAA8) != 1)) continue;
        fprintf(lg, "%llu %08X %08X", (unsigned long long)field, g_rd32(0x803EE16Cu), k);
        static const u16 offs[][2] = {{0x60, 16}, {0x1F0, 4}, {0x210, 4}, {0x220, 4}, {0x5BC, 3}, {0x340, 96}, {0x570, 1}, {0x590, 1}};
        for (int i = 0; i < 8; i++)
            for (u32 w = 0; w < offs[i][1]; w++) fprintf(lg, " %08X", g_rd32(k + offs[i][0] + 4 * w));
        /* random number states: the game's LCG 0x800AFA6C streams, libc rand() (reent +88) */
        static const u32 rng[] = {0x80303F80u, 0x80303F84u, 0x80303F88u, 0x803EE020u, 0x803EE03Cu, 0x803EE0CCu};
        for (int i = 0; i < 6; i++) fprintf(lg, " %08X", g_rd32(rng[i]));
        u32 reent = g_rd32(0x803EDC10u);
        fprintf(lg, " %08X", g_okp(reent) ? g_rd32(reent + 88) : 0u);
        fputc('\n', lg);
        if (!all) break;
    }
}

/* ---- bindings (Options > Controls > Keyboard / Controller; settings.c saves them) ----
   One key per GameCube input; one gamepad button, trigger or stick direction per GameCube input (the stick
   directions too: steering is then analog from whatever is bound, a button giving a full push). The gamepad
   defaults are the fixed mapping this file had before (left stick = the stick, right stick = the C stick); the
   keyboard defaults are the user's own layout (2026-11-26): W / S gas and brake (and stick down), A / D steer,
   N attack, M item, Space jump, Left Shift look back, C the X button, Esc pause (2026-11-28: no stick up - "not
   needed on keyboard and causes problems when steering"; Esc pauses so Enter only selects in the pause menu).
   EACH PLAYER HAS ITS OWN (user 2026-12-25: "support for remap controls for other players too ... "Player x" that goes
   from 1 - 4"): a set for the keyboard and one for a gamepad per player; player 1's are also those of single player
   and online. g_key_bind / g_pad_bind (input.h) are the set of g_bind_player, the one the Remap page shows. */
#include "input.h"
const bool* snc_keys(void);
static const SDL_Scancode KEY_DEFAULT[ACT_N] = {
    SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_C, SDL_SCANCODE_N, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_M, SDL_SCANCODE_SPACE,
    SDL_SCANCODE_ESCAPE, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_I,
    SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L, SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_F, SDL_SCANCODE_H};
static const int PAD_DEFAULT[ACT_N] = {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_NORTH,
    SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PAD_LT, PAD_RT, SDL_GAMEPAD_BUTTON_START,
    PAD_AXIS(1, 0), PAD_AXIS(1, 1), PAD_AXIS(0, 0), PAD_AXIS(0, 1), PAD_AXIS(3, 0), PAD_AXIS(3, 1), PAD_AXIS(2, 0), PAD_AXIS(2, 1),
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
static const u16 ACT_BUTTON[ACT_N] = {B_A, B_B, B_X, B_Y, B_Z, B_L, B_R, B_START, 0, 0, 0, 0, 0, 0, 0, 0,
                                      B_UP, B_DOWN, B_LEFT, B_RIGHT};
int g_key_binds[4][ACT_N], g_pad_binds[4][ACT_N], g_bind_player;
/* the player whose controls the Remap page shows first: in a local game the one who used a device last; *dev its kind */
/* the kind of device that pressed the last Start / A (Enter / Space, a click): 1 keyboard / mouse, 2 gamepad */
int input_last_device(void);
int input_go_kind(void) { return g_go_dev > 0 ? 2 : g_go_dev == DEV_KEYS ? 1 : input_last_device() == 2 ? 2 : 1; }
int input_page_player(int* dev) {
    if (!g_own) { *dev = input_go_kind(); return 0; }   /* (user 2026-12-27: "if I open the remap screen using a mouse or keyboard, it will show keyboard controls by default") */
    int input_last_device(void);
    const int d = input_last_device() == 2 ? g_menu_pad : DEV_KEYS, p = dev_slot(d);
    if (p >= 0) *dev = d == DEV_KEYS ? 1 : 2;
    return p >= 0 ? p : 0;
}
static bool g_binds_set;
void input_bind_defaults(int which) {           /* 1 keyboard, 2 gamepad, 3 both */
    for (int i = 0; i < ACT_N; i++) {
        if (which & 1) g_key_bind[i] = KEY_DEFAULT[i];
        if (which & 2) g_pad_bind[i] = PAD_DEFAULT[i];
    }
    g_binds_set = true;
}
/* players 2-4 as player 1 (a settings file from before they had their own) */
void input_binds_copy(int player) { memcpy(g_key_binds[player], g_key_binds[0], sizeof g_key_binds[0]); memcpy(g_pad_binds[player], g_pad_binds[0], sizeof g_pad_binds[0]); }
static void binds_init(void) { if (!g_binds_set) { g_bind_player = 0; input_bind_defaults(3); for (int p = 1; p < 4; p++) input_binds_copy(p); } }

/* a stick direction: how far the stick is pushed that way, 0..32767 */
static int axis_dir(SDL_Gamepad* g, int in) {
    int v = SDL_GetGamepadAxis(g, (SDL_GamepadAxis)((in - 1100) / 2));
    if (!((in - 1100) & 1)) v = -v;
    return v < 0 ? 0 : v > 32767 ? 32767 : v;
}
/* gamepad inputs: buttons, the triggers (PAD_LT / PAD_RT), stick directions (PAD_AXIS: past half way) */
/* A TRIGGER AS ONE PRESS (user 2026-12-27: "when letting go of it the boost sound effect plays again ... detect the
   trigger input twice when letting go of it", "the actuation point of triggers is way too sensitive"): the game takes
   L / R as down from an analog 20 of 255 (0x80141018, its table 0x803279F0) and as up right below it, with nothing in
   between: a finger or a spring that wobbles there on the way out is a second pull. Here a trigger goes down past a
   third of its way and up again only below a sixth. SNC_TRIGRAW=1: as before. */
#define TRIG_MIN 11000                                         /* (what a pressed trigger gives at least: well past the game's own point) */
int g_trig_press = 34, g_trig_release = 17;                    /* percent of the pull (settings.txt; Options > Controls, ui.c) */
#define TRIG_ON (g_trig_press * 32767 / 100)
#define TRIG_OFF (g_trig_release * 32767 / 100)
void input_trigger_points(int press, int release) {            /* (the release point stays under the press point) */
    g_trig_press = press < 3 ? 3 : press > 98 ? 98 : press;
    g_trig_release = release < 1 ? 1 : release > g_trig_press - 2 ? g_trig_press - 2 : release;
}
static bool trig_raw(void) { static int on = -1; if (on < 0) on = getenv("SNC_TRIGRAW") != NULL; return on; }
/* A COPY WITH A BROKEN TRIGGER (user 2026-12-27, recorded): the XInput pad Windows' "Xbox HID Controller" driver adds
   for a controller gives only the lowest 3 bits of the trigger, as 0, 32, 64 ... 224 of 255 - it starts over 32 times
   in one pull. A pad is "good" once its trigger has given anything else (a real one does within a reading or two);
   one that never has is left out as long as a good one is there. */
static bool trig_good(SDL_Gamepad* g) {
    static SDL_JoystickID good[MAX_PADS]; static int n;
    const SDL_JoystickID id = SDL_GetGamepadID(g);
    for (int i = 0; i < MAX_PADS; i++) if (good[i] == id) return true;
    for (int r = 0; r < 2; r++) {
        const int b = (SDL_GetGamepadAxis(g, r ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER) * 255 + 16383) / 32767;
        if (b > 0 && b % 32) { good[n++ % MAX_PADS] = id; return true; }
    }
    return false;
}
/* the farthest of some pads' triggers, the good ones only if there is one */
typedef struct { int all, good; bool any; } TrigMax;
static void trig_max(TrigMax* m, SDL_Gamepad* g, SDL_GamepadAxis ax) {
    const int v = SDL_GetGamepadAxis(g, ax);
    if (v > m->all) m->all = v;
    if (trig_good(g)) { m->any = true; if (v > m->good) m->good = v; }
}
float input_trigger_pull(void) {                               /* the farthest pulled trigger of any controller, 0..1 (the page's bar) */
    TrigMax m = {0};
    for (int i = 0; i < g_npads; i++) if (g_pads[i]) { trig_max(&m, g_pads[i], SDL_GAMEPAD_AXIS_LEFT_TRIGGER); trig_max(&m, g_pads[i], SDL_GAMEPAD_AXIS_RIGHT_TRIGGER); }
    return (float)(m.any ? m.good : m.all) / 32767.0f;
}
/* how far a trigger is pulled: the farthest of the pad and its copies (user 2026-12-27: double presses while the page's
   bar never went under the point - the race read one of the two XInput pads Windows shows for one controller, the bar
   both). With one player here every pad is theirs; in local multiplayer the pad found to be the same controller */
static int trig_axis(SDL_Gamepad* g, bool right) {
    const SDL_GamepadAxis ax = right ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    static int one = -1; if (one < 0) one = getenv("SNC_TRIGONE") != NULL;
    TrigMax m = {0}; trig_max(&m, g, ax);
    if (one) return m.all;                           /* (tests: the one pad, as before) */
    const int p = g_own ? dev_slot((int)SDL_GetGamepadID(g)) : -1;
    SDL_Gamepad* tw = p >= 0 && dev_slot(g_twin[p]) < 0 ? dev_pad(g_twin[p]) : NULL;
    for (int i = 0; i < g_npads; i++) {
        if (!g_pads[i] || g_pads[i] == g || (g_own && g_pads[i] != tw)) continue;
        trig_max(&m, g_pads[i], ax);
    }
    return m.any ? m.good : m.all;
}
static int trig_amount(SDL_Gamepad* g, bool right) {               /* 0: up, else how far (at least TRIG_MIN) */
    static struct { SDL_JoystickID id; bool down[2]; } st[MAX_PADS];
    const int v = trig_axis(g, right);
    if (trig_raw()) return v;
    const SDL_JoystickID id = SDL_GetGamepadID(g);
    int s = -1;
    for (int i = 0; i < MAX_PADS; i++) if (st[i].id == id) s = i;
    if (s < 0) {                                                   /* (a new gamepad: a free place, or one whose pad is gone) */
        for (int i = 0; i < MAX_PADS && s < 0; i++) if (!st[i].id || !SDL_GetGamepadFromID(st[i].id)) s = i;
        if (s < 0) return v > TRIG_ON ? (v > TRIG_MIN ? v : TRIG_MIN) : 0;
        st[s].id = id; st[s].down[0] = st[s].down[1] = false;
    }
    bool* d = &st[s].down[right];
    *d = v > (*d ? TRIG_OFF : TRIG_ON);
    return !*d ? 0 : v > TRIG_MIN ? v : TRIG_MIN;
}
static bool pad_input(SDL_Gamepad* g, int in) {
    if (in == PAD_LT || in == PAD_RT) return trig_amount(g, in == PAD_RT) > (trig_raw() ? 16000 : 0);
    if (PAD_IS_AXIS(in)) return axis_dir(g, in) > 16000;
    return in >= 0 && in < SDL_GAMEPAD_BUTTON_COUNT && SDL_GetGamepadButton(g, (SDL_GamepadButton)in);
}
/* how far an input pushes a stick direction: a stick its own amount, a button / trigger 25600 (the old fixed 100
   of 128) */
static int pad_amount(SDL_Gamepad* g, int in) {
    if (PAD_IS_AXIS(in)) return axis_dir(g, in);
    return pad_input(g, in) ? 25600 : 0;
}
/* the capture's "pressed": a stick direction only when pushed well over (24000), so a drifting or diagonal stick
   does not bind the wrong way */
static bool pad_pressed_hard(SDL_Gamepad* g, int in) { return PAD_IS_AXIS(in) ? axis_dir(g, in) > 24000 : pad_input(g, in); }

/* capture (ui.c, a remap row's A / click): the next key (kind 1) or gamepad button / trigger / stick direction
   (kind 2) that goes down becomes the binding of act; Esc cancels. Meanwhile, and until every key and button is up again, the game
   sees no input. */
static int g_cap_kind, g_cap_act;
/* MENUS on a gamepad: south = A, east = B (the usual confirm / back), west = X, north = Y, triggers = L / R,
   d-pad, left stick, start */
static const int MENU_PAD[ACT_N] = {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, -1, PAD_LT,
    PAD_RT, SDL_GAMEPAD_BUTTON_START,
    PAD_AXIS(1, 0), PAD_AXIS(1, 1), PAD_AXIS(0, 0), PAD_AXIS(0, 1), PAD_AXIS(3, 0), PAD_AXIS(3, 1), PAD_AXIS(2, 0), PAD_AXIS(2, 1),
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
static int g_last_dev = 1;                       /* 1 keyboard, 2 gamepad: the device used last */
int input_last_device(void) { return g_last_dev; }
void input_set_last_device(int d) { g_last_dev = d; }       /* (ui.c: the mouse moved or clicked - keyboard and mouse) */
static bool g_cap_hold;
#define CAP_PAD_N (SDL_GAMEPAD_BUTTON_COUNT + 2 + 8)        /* buttons, the two triggers, 8 stick directions */
static bool g_cap_prev_k[SDL_SCANCODE_COUNT], g_cap_prev_p[MAX_PADS][CAP_PAD_N];
static int cap_pad_input(int b) {
    return b < SDL_GAMEPAD_BUTTON_COUNT ? b : b == SDL_GAMEPAD_BUTTON_COUNT ? PAD_LT : b == SDL_GAMEPAD_BUTTON_COUNT + 1 ? PAD_RT :
           1100 + (b - SDL_GAMEPAD_BUTTON_COUNT - 2);
}
void input_capture_begin(int kind, int act) {
    binds_init();
    g_cap_kind = kind; g_cap_act = act; g_cap_hold = false;
    memset(g_cap_prev_k, 1, sizeof g_cap_prev_k);              /* keys already down do not count */
    memset(g_cap_prev_p, 1, sizeof g_cap_prev_p);
}
bool input_capturing(void) { return g_cap_kind != 0 || g_cap_hold; }
bool input_host(void) { if (!g_opened) open_pads(); return g_sdl; }
int input_key_from_name(const char* n);
int input_pad_from_name(const char* n);

static void bind_swap(int* tab, int act, int v) {           /* a key in use elsewhere moves there (swap) */
    for (int i = 0; i < ACT_N; i++) if (i != act && tab[i] == v) tab[i] = tab[act];
    tab[act] = v;
}
/* the keyboard may put ONE key on a button (Gas, Brake ...) AND a stick direction (user, 2026-11-21: W as Gas
   and Stick Up). Other clashes still swap. */
static bool is_stick(int a) { return a >= ACT_STICK_UP && a <= ACT_STICK_RIGHT; }
static void bind_key(int act, int v) {
    for (int i = 0; i < ACT_N; i++)
        if (i != act && g_key_bind[i] == v && is_stick(i) == is_stick(act)) g_key_bind[i] = g_key_bind[act];
    g_key_bind[act] = v;
}

/* the keys the game and the menus see: Alt + Enter is the window's fullscreen switch (gfx_gl.c), so that Enter is
   hidden until it is let go (also when Alt is let go first) */
static bool g_mode_switch;                     /* race <-> menu controls just switched (pad_raw) */
/* ... and the action keys (Esc, Enter, Space, Backspace) held while the controls switch between race and menus are
   hidden until let go: Esc opens the pause menu, where Esc is Back - still held a moment later it closed the menu
   again (and its Back resuming the race paused it again). Steering / gas keys are not: they stay held into a race. */
const bool* input_game_keys(void) {
    static bool cp[SDL_SCANCODE_COUNT], latch, held_sw[4];
    static const SDL_Scancode SW[4] = {SDL_SCANCODE_ESCAPE, SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE, SDL_SCANCODE_BACKSPACE};
    const bool* k = g_own ? real_keys(snc_keys()) : snc_keys();
    if (!k) return k;
    bool ent = k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER];
    if (!ent) latch = false;
    else if (k[SDL_SCANCODE_LALT] || k[SDL_SCANCODE_RALT]) latch = true;
    if (g_mode_switch) { g_mode_switch = false; for (int i = 0; i < 4; i++) held_sw[i] = k[SW[i]] || (i == 1 && k[SDL_SCANCODE_KP_ENTER]); }
    bool any = latch;
    for (int i = 0; i < 4; i++) { if (held_sw[i] && !k[SW[i]] && !(i == 1 && k[SDL_SCANCODE_KP_ENTER])) held_sw[i] = false; any |= held_sw[i]; }
    if (!any) return k;
    memcpy(cp, k, sizeof cp);
    if (latch) cp[SDL_SCANCODE_RETURN] = cp[SDL_SCANCODE_KP_ENTER] = false;
    for (int i = 0; i < 4; i++) if (held_sw[i]) { cp[SW[i]] = false; if (i == 1) cp[SDL_SCANCODE_KP_ENTER] = false; }
    return cp;
}

/* one poll while capturing: true = the game gets an idle pad */
static bool capture_poll(PadState* p) {
    if (!g_cap_kind && !g_cap_hold) return false;
    const bool* k = g_sdl ? snc_keys() : NULL;
    if (g_cap_hold) {                                          /* until everything is released */
        bool any = false;
        if (k) for (int i = 0; i < SDL_SCANCODE_COUNT; i++) if (k[i]) { any = true; break; }
        for (int j = 0; j < g_npads && !any; j++) {
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) if (SDL_GetGamepadButton(g_pads[j], (SDL_GamepadButton)b)) any = true;
            if (pad_input(g_pads[j], PAD_LT) || pad_input(g_pads[j], PAD_RT)) any = true;
            for (int ax = 0; ax < 4; ax++) if (abs(SDL_GetGamepadAxis(g_pads[j], (SDL_GamepadAxis)ax)) > 8000) any = true;   /* stick back */
        }
        if (!any) g_cap_hold = false;
        return true;
    }
    int done = 0;                                              /* 1 bound, 2 cancelled */
    /* SNC_CAPTEST=n:name (tests without a keyboard): n fields after the capture began, key (or gamepad button /
       trigger, settings.txt names) "name" counts as pressed; "Escape" cancels */
    {
        static u64 t0; static int armed;
        const char* e = getenv("SNC_CAPTEST");
        if (e && strchr(e, ':')) {
            if (!armed) { armed = 1; t0 = vi_fields(); }
            if (vi_fields() >= t0 + (u64)atoll(e)) {
                const char* n = strchr(e, ':') + 1;
                armed = 0;
                if (!strcmp(n, "Escape")) done = 2;
                else if (g_cap_kind == 1 && input_key_from_name(n) > 0) { bind_key(g_cap_act, input_key_from_name(n)); done = 1; }
                else if (g_cap_kind == 2 && input_pad_from_name(n) >= -1) { bind_swap(g_pad_bind, g_cap_act, input_pad_from_name(n)); done = 1; }
                else done = 2;
            }
        }
    }
    if (k) {
        for (int i = 0; i < SDL_SCANCODE_COUNT && !done; i++) {
            bool down = k[i];
            if (down && !g_cap_prev_k[i]) {
                if (i == SDL_SCANCODE_ESCAPE) done = 2;
                else if (g_cap_kind == 1) { bind_key(g_cap_act, i); done = 1; }
            }
            g_cap_prev_k[i] = down;
        }
    }
    for (int j = 0; j < g_npads && !done; j++)
        for (int b = 0; b < CAP_PAD_N && !done; b++) {
            int in = cap_pad_input(b);
            bool down = pad_pressed_hard(g_pads[j], in);
            if (down && !g_cap_prev_p[j][b] && g_cap_kind == 2) { bind_swap(g_pad_bind, g_cap_act, in); done = 1; }
            g_cap_prev_p[j][b] = down;
        }
    if (done) {
        g_cap_kind = 0;
        g_cap_hold = true;                                     /* then nothing until all is released */
        void ui_binding_done(bool changed);
        ui_binding_done(done == 1);
    }
    return true;
}

/* names for the menu and settings.txt */
const char* input_key_name(int sc) { const char* n = SDL_GetScancodeName((SDL_Scancode)sc); return n && *n ? n : "None"; }
int input_key_from_name(const char* n) { SDL_Scancode s = SDL_GetScancodeFromName(n); return s == SDL_SCANCODE_UNKNOWN ? -1 : (int)s; }
const char* input_pad_name(int in, bool friendly) {
    if (PAD_IS_AXIS(in)) {
        static const char* const AX[8] = {"leftx-", "leftx+", "lefty-", "lefty+", "rightx-", "rightx+", "righty-", "righty+"};
        static const char* const AXF[8] = {"Left Stick \xE2\x97\x80", "Left Stick \xE2\x96\xB6", "Left Stick \xE2\x96\xB2",
                                           "Left Stick \xE2\x96\xBC", "Right Stick \xE2\x97\x80", "Right Stick \xE2\x96\xB6",
                                           "Right Stick \xE2\x96\xB2", "Right Stick \xE2\x96\xBC"};
        return friendly ? AXF[in - 1100] : AX[in - 1100];
    }
    if (in == PAD_LT) return friendly ? "Left Trigger" : "lefttrigger";
    if (in == PAD_RT) return friendly ? "Right Trigger" : "righttrigger";
    if (in < 0) return friendly ? "None" : "none";
    if (!friendly) { const char* n = SDL_GetGamepadStringForButton((SDL_GamepadButton)in); return n ? n : "none"; }
    if (g_npads && in <= SDL_GAMEPAD_BUTTON_NORTH) {               /* the face buttons by their label on this pad */
        switch (SDL_GetGamepadButtonLabel(plain_pad(0), (SDL_GamepadButton)in)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default: break;
        }
    }
    static const char* const NAMES[] = {"Bottom Button", "Right Button", "Left Button", "Top Button", "Back", "Guide",
                                        "Start", "Left Stick Press", "Right Stick Press", "Left Shoulder", "Right Shoulder",
                                        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right"};
    return in < (int)(sizeof NAMES / sizeof NAMES[0]) ? NAMES[in] : "Extra Button";
}
int input_pad_from_name(const char* n) {
    if (!strcmp(n, "lefttrigger")) return PAD_LT;
    if (!strcmp(n, "righttrigger")) return PAD_RT;
    if (!strcmp(n, "none")) return -1;
    static const char* const AX[8] = {"leftx-", "leftx+", "lefty-", "lefty+", "rightx-", "rightx+", "righty-", "righty+"};
    for (int i = 0; i < 8; i++) if (!strcmp(n, AX[i])) return 1100 + i;
    SDL_GamepadButton b = SDL_GetGamepadButtonFromString(n);
    return b == SDL_GAMEPAD_BUTTON_INVALID ? -2 : (int)b;
}

/* RACE MODE: the remapped bindings apply only while the player races (the human racer exists and has not finished)
   and the game is not paused (its update counter [0x803EE16C] moved in the last 0.1 s of guest time); menus, the
   pause menu and result screens keep the default controls */
static u32 g_rd32(u32 a);
static bool g_okp(u32 p);
static u32 g_race_ent;                      /* (tests' log) race_mode's racer */
static bool g_race_paused;                  /* a single player race is paused (its counter stands, a human still racing) */
static bool race_mode(int player) {          /* (player: local multiplayer's, each has its own; else 0) */
    g_race_paused = false;
    static u32 last_tick;
    static u64 since;
    u32 tick = g_rd32(0x803EE16Cu);
    if (tick != last_tick) { last_tick = tick; since = g_m.cycles; }
    int net_mgr_me(void); bool ui_menu_prompt(void);
    if (net_mgr_me() >= 0) {                  /* online: the race never pauses - a stall of the counter is no pause; the
                                                 quit box (Start) is a menu on screen: menu keys there */
        if (ui_menu_prompt()) { if (getenv("SNC_WHYMENU")) { void ui_why_menu(void); ui_why_menu(); } return false; }
    }
    const bool stalled = net_mgr_me() < 0 && g_m.cycles - since > (u64)(CPU_HZ / 10);   /* paused (below) */
    u32 base = g_rd32(0x802B8980);
    if (!g_okp(base)) return false;
    u32 k0 = g_rd32(base + 0xE8);
    if (!g_okp(k0) || g_rd32(k0 + 4) != 0x80344510u) return false;
    /* THIS PC's human racer (player index +0xA90: 0, or this PC's number in an online session), still racing; else
       the first human as before. (user's test of Y: "Sometimes during a race, the controls randomly switch to
       default" - online the first human in the list could be another PC's player: when that one finished, or its
       state came in otherwise, this PC's keys went to the menu layout mid-race) */
    int want = net_mgr_me() >= 0 ? net_mgr_me() : player;
    int first = -1;
    for (int n = 0; n < 8; n++) {
        u32 k = k0 + 0x980u * n;
        if (g_rd32(k + 4) != 0x80344510u) break;
        u32 car = g_rd32(k + 0x2EC), e = g_okp(car) ? g_rd32(car + 0x2E0) : 0;
        if (!g_okp(e) || g_rd32(e + 0xAA8) != 1) continue;           /* human only */
        /* still racing; online also after finishing, until the results screen's prompt (a menu button: above) - the
           others race on (user 2026-11-28: "the controls should change after the prompt comes to skip the results") */
        int st = (int)g_rd32(e + 0xAA0) < 3 || net_mgr_me() >= 0;
        if ((int)g_rd32(e + 0xA90) == want) { g_race_ent = e; g_race_paused = stalled && st; return st && !stalled; }
        if (first < 0) first = st;
    }
    g_race_paused = stalled && first > 0;
    return first > 0 && !stalled;
}
static bool g_race;
bool input_race_mode(void) { return g_race; }
/* the online pause closed by the pause key (ui.c): that press, still held, opened it again at once when the pad was
   read after the close (user 2026-11-29: "Closing the pause menu using ESC is unreliable") - it counts as held */
static bool g_op_pst;
void input_op_closed_by_pause(void) { g_op_pst = true; }
/* net.c: the game is in play (racers exist: a race, a battle, their pause and result screens) - rollback there;
   the front end's menus wait for every player's input instead */
bool input_in_play(void) {
    u32 base = g_rd32(0x802B8980);
    if (!g_okp(base)) return false;
    u32 k0 = g_rd32(base + 0xE8);
    return g_okp(k0) && g_rd32(k0 + 4) == 0x80344510u;
}

/* ui.c: buttons given to the game on port 1 for n 60ths of a second of guest time (mouse clicks in menus; polls
   or display fields ran short at higher refresh rates) */
static u16 g_inject;
static u64 g_inject_until;
void input_inject(u16 buttons, int n60) { if (buttons & GC_A) g_go_dev = DEV_KEYS; /* (a click) */ g_inject = buttons; g_inject_until = g_m.cycles + (u64)n60 * (CPU_HZ / 60); }

/* HOLD TO SCROLL (user 2026-11-28: "Hold button to scroll down menu items"): in menus, up / down held (keys, d-pad or
   stick) longer than 0.4 s is let go for half of every 0.1 s, so the game's menus see a new press 10 times a second
   (guest time: the same at any refresh rate) */
static void menu_repeat(PadState* p) {
    static u64 since[2];
    for (int d = 0; d < 2; d++) {
        u16 bit = d ? B_DOWN : B_UP;
        bool stick = d ? p->sy < 0x80 - 0x30 : p->sy > 0x80 + 0x30;
        if (!(p->buttons & bit) && !stick) { since[d] = 0; continue; }
        if (!since[d]) { since[d] = g_m.cycles | 1; continue; }
        u64 t = g_m.cycles - since[d], wait = (u64)CPU_HZ * 2 / 5;
        if (t < wait) continue;
        if ((t - wait) % (CPU_HZ / 10) < CPU_HZ / 20) { p->buttons &= (u16)~bit; if (stick) p->sy = 0x80; }
    }
}
static void pad_raw(int port, PadState* p) {
    if (!g_opened) open_pads();
    if (port == 0) { pads_refresh(); vpads_tick(); }
    if (g_nscript < 0) parse_script();
    memset(p, 0, sizeof *p);
    p->sx = p->sy = p->cx = p->cy = 0x80;
    if (port == 0) { int lagtest_stick(void); const int lt = lagtest_stick(); if (lt >= 0) { p->connected = true; p->sx = (u8)lt; p->buttons = B_A; return; } }   /* (tests) */
    const int local = local_mode();
    if (port == 0) { bool ui_char_select_on(void); if (g_sdl) slots_tick(local >= 2 && ui_char_select_on(), local); }
    p->connected = port == 0 || port < g_script_pads || (g_own ? dev_live(g_dev[port]) : port < g_npads && local < 2);   /* (local, before the slots: every panel starts empty) */
    if (!p->connected) return;
    { bool online_blocking(void); if (online_blocking()) return; }   /* the online lobby is open: no input */
    int sx = 0, sy = 0;
    {
        u64 f = vi_fields();
        { u64 net_script_time(u64); f = net_script_time(f); }   /* tick mode: by tick (net.c) */
#ifdef SNC_NETX_STUDY   /* debug study build: the script by frame instead of by field (netx.c) */
        { u64 snc_netx_script_time(u64); f = snc_netx_script_time(f); }
#endif
        for (int i = 0; i < g_nscript; i++)
            if (g_script[i].port == port && f >= g_script[i].field && f < g_script[i].field + g_script[i].fields) {
                p->buttons |= g_script[i].buttons; sx += g_script[i].sx; sy += g_script[i].sy;
                if (g_script[i].buttons & B_L) p->tl = 255;      /* L / R: the analog value too, as a full press */
                if (g_script[i].buttons & B_R) p->tr = 255;
            }
    }
    if (g_auto_from == -2) {
        const char* e = getenv("SNC_AUTODRIVE");
        g_auto_from = e ? atoll(e) : -1;
        const char* c = e ? strchr(e, ':') : NULL;
        if (c && atoi(c + 1) < 0) g_auto_sign = -1;
        const char* c2 = c ? strchr(c + 1, ':') : NULL;
        if (c2) g_auto_until = atoll(c2 + 1);
    }
    static int auto_online = -1;                                /* (online tests: SNC_ONLINE_AUTO walks the menus -
                                                                   autodrive waits for the session) */
    if (auto_online < 0) auto_online = getenv("SNC_ONLINE_AUTO") != NULL;
    int net_session_me(void);
    if (port == 0 && g_auto_from >= 0 && vi_fields() >= (u64)g_auto_from &&
        (g_auto_until < 0 || vi_fields() < (u64)g_auto_until) && (!auto_online || net_session_me() >= 0)) {
        int steer = 0;
        bool rev = autodrive(&steer);
        if (g_auto_menu) { if (!auto_online && vi_fields() % 120 < 8) p->buttons |= B_A; }   /* (online: drive only) */
        else { p->buttons |= rev ? B_B : B_A; if (steer) p->sx = (u8)(0x80 + steer); }
    } else if (port == 0 && g_tool_autodrive && net_session_me() < 0) {   /* the F1 tool's "Drive by itself" (the custom character
                                                                   physics tab: hands-free laps of the test track) -
                                                                   in a race only, menus keep the player's pad */
        int steer = 0;
        bool rev = autodrive(&steer);
        if (!g_auto_menu) { p->buttons |= rev ? B_B : B_A; if (steer) p->sx = (u8)(0x80 + steer); }
    }
    binds_init();
    static bool race_p[4], paused_p[4];                        /* (local multiplayer: each player's own) */
    if (g_own) {
        const bool rp = race_mode(port);
        paused_p[port] = g_race_paused;
        if (rp != race_p[port] && getenv("SNC_INPUTLOG")) fprintf(stderr, "input: field %llu P%d %s controls, racer entity %08X%c", (unsigned long long)vi_fields(), port + 1, rp ? "race" : "menu", g_race_ent, 10);
        race_p[port] = rp;
    }
    const bool keys = g_sdl && (g_own ? g_dev[port] == DEV_KEYS : port == 0);
    if (keys && g_own) {
        static int last_port; static bool last_race;
        if (last_port == port && last_race != race_p[port]) g_mode_switch = true;
        last_port = port; last_race = race_p[port];
    }
    if (port == 0) {
        bool r = race_mode(0);
        if (g_own) for (int q = 1; q < 4; q++) r |= race_mode(q);
        static int lg = -1;
        if (lg < 0) lg = getenv("SNC_INPUTLOG") != NULL;
        if (lg && r != g_race) fprintf(stderr, "input: field %llu %s controls%c", (unsigned long long)vi_fields(), r ? "race (remapped)" : "menu (default)", 10);
        if (r != g_race && !g_own) g_mode_switch = true;
        g_race = r;
    }
    const bool race = g_own ? race_p[port] : g_race, paused = g_own ? paused_p[port] : g_race_paused;
    if (g_own && g_hush[port]) { p->buttons = 0; p->sx = p->sy = p->cx = p->cy = 0x80; p->tl = p->tr = 0; return; }   /* (the press that joined) */
    if (g_cap_kind || g_cap_hold) {                            /* remapping: the game gets no input */
        p->buttons = 0; p->sx = p->sy = p->cx = p->cy = 0x80; p->tl = p->tr = 0;
        if (port || capture_poll(p)) return;
    }
    if (port == 0 && g_m.cycles < g_inject_until) p->buttons |= g_inject;
    /* the race uses the remapped bindings; menus their own fixed layout (MENU_PAD, and the keys below) */
    const int* kb = g_key_binds[g_own ? port : 0];             /* (the player's own) */
    const int* pb = race ? g_pad_binds[g_own ? port : 0] : MENU_PAD;
    if (port == 0 && g_sdl) {                                  /* the device used last (ui.c: the button prompts) */
        const bool* k = real_keys(snc_keys());
        for (int i = 4; i < SDL_SCANCODE_COUNT; i++) if (k[i]) { g_last_dev = 1; break; }
        static bool kgo; const bool kg = k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER] || k[SDL_SCANCODE_SPACE];
        if (kg && !kgo) g_go_dev = DEV_KEYS;
        kgo = kg;
        /* the pads: only a button newly pressed or a stick / trigger newly pushed counts (one held, drifting or resting
           past the line - some pads' triggers - kept the controller mode while the mouse was used: no arrows on the
           pickers) */
        static uint64_t held[MAX_PADS];
        for (int j = 0; j < g_npads; j++) {
            uint64_t now = 0;
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && b < 40; b++) if (SDL_GetGamepadButton(g_pads[j], (SDL_GamepadButton)b)) now |= 1ull << b;
            for (int ax = 0; ax < SDL_GAMEPAD_AXIS_COUNT && ax < 12; ax++) {
                int v = SDL_GetGamepadAxis(g_pads[j], (SDL_GamepadAxis)ax);
                if (v > 16000) now |= 1ull << (40 + ax * 2); else if (v < -16000) now |= 1ull << (41 + ax * 2);
            }
            if (now & ~held[j]) {
                g_last_dev = 2;
                if (!race) g_menu_pad = (int)SDL_GetGamepadID(g_pads[j]);     /* (the menus follow the gamepad in use) */
                if (now & ~held[j] & (1ull << SDL_GAMEPAD_BUTTON_SOUTH | 1ull << SDL_GAMEPAD_BUTTON_START)) g_go_dev = (int)SDL_GetGamepadID(g_pads[j]);
            }
            held[j] = now;
        }
    }
    if (keys && !race) {
        /* MENUS on the keyboard: W A S D / arrows move, Enter / Space confirm (ui.c ui_confirm_buttons: A where a
           menu button has the focus, else A + START), Esc / Backspace = B, Tab = Y, Q / E = L / R */
        const bool* k = input_game_keys();
        if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) p->buttons |= B_UP;
        if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]) p->buttons |= B_DOWN;
        if (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT]) p->buttons |= B_LEFT;
        if (k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT]) p->buttons |= B_RIGHT;
        bool thp_playing(void);
        /* A where a menu button has the focus, else A + START (films skip on A, title screens want START) - chosen
           when the key goes down and kept while it is held: the A itself takes the focused button away (the pause
           menu's Options leaving), and then the rest of the press was A + START - START closed the pause menu
           (user 2026-11-28: "even when highlighting the options item, then pressing enter, the pause menu closes") */
        static u16 confs[4]; static bool conf_downs[4]; u16 conf = confs[port]; const bool conf_down = conf_downs[port];
        const bool cf = k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER] || k[SDL_SCANCODE_SPACE];
        if (cf && !conf_down) { unsigned ui_confirm_buttons(void); conf = thp_playing() ? (B_A | B_START) : (u16)ui_confirm_buttons(); }
        conf_downs[port] = cf; confs[port] = conf;
        if (cf) p->buttons |= conf;
        if (thp_playing() && (k[SDL_SCANCODE_ESCAPE] || k[SDL_SCANCODE_X])) p->buttons |= B_A | B_START;
        if (thp_playing() && (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK)) p->buttons |= B_A | B_START;   /* a click */
        /* Esc / Backspace = B; Esc in a paused race is the pause key (Start) on every page of the pause menu, as Start
           on the pad - the game closes its pause menu on Start (user 2026-11-28: "ESC should not be sending B ... when
           pause menu is already showing. It should Always send the PAUSE command") */
        if (k[SDL_SCANCODE_BACKSPACE]) p->buttons |= B_B;
        if (k[SDL_SCANCODE_ESCAPE]) p->buttons |= paused && kb[ACT_START] == SDL_SCANCODE_ESCAPE ? B_START : B_B;
        if (k[SDL_SCANCODE_TAB]) p->buttons |= B_Y;
        if (k[SDL_SCANCODE_Q]) { p->buttons |= B_L; p->tl = 255; }
        if (k[SDL_SCANCODE_E]) { p->buttons |= B_R; p->tr = 255; }
    }
    if (keys && race) {
        {
            const bool* k = input_game_keys();
            #define KD(a) (kb[a] > 0 && kb[a] < SDL_SCANCODE_COUNT && k[kb[a]])
            for (int a = 0; a < ACT_N; a++) if (ACT_BUTTON[a] && KD(a)) p->buttons |= ACT_BUTTON[a];
            if (KD(ACT_L)) p->tl = 255;
            if (KD(ACT_R)) p->tr = 255;
            if (KD(ACT_STICK_LEFT)) sx -= 1;
            if (KD(ACT_STICK_RIGHT)) sx += 1;
            /* (every key does all it is bound to: the old rule that a stick-up / down key which is also a button - W =
               Gas and Stick Up - only pressed its button while steering is gone, user 2026-11-26) */
            if (KD(ACT_STICK_UP)) sy += 1;
            if (KD(ACT_STICK_DOWN)) sy -= 1;
            if (KD(ACT_C_LEFT)) p->cx = 0x80 - 100;
            if (KD(ACT_C_RIGHT)) p->cx = 0x80 + 100;
            if (KD(ACT_C_UP)) p->cy = 0x80 + 100;
            if (KD(ACT_C_DOWN)) p->cy = 0x80 - 100;
            #undef KD
        }
    }
    if (sx) p->sx = (u8)(0x80 + (sx > 0 ? 100 : -100));
    if (sy) p->sy = (u8)(0x80 + (sy > 0 ? 100 : -100));
    SDL_Gamepad* g = g_own ? dev_pad(g_dev[port]) : plain_pad(port);
    if (g) {
        for (int a = 0; a < ACT_N; a++)
            if (ACT_BUTTON[a] && a != ACT_L && a != ACT_R && pad_input(g, pb[a])) p->buttons |= ACT_BUTTON[a];
        /* the stick and the C stick: from whatever their four directions are bound to (sticks analog, buttons a full
           push; SDL's y grows downwards), past the old dead zone of 6000 */
        for (int c = 0; c < 2; c++) {
            const int* d = pb + (c ? ACT_C_UP : ACT_STICK_UP);         /* up, down, left, right */
            int vx = pad_amount(g, d[3]) - pad_amount(g, d[2]), vy = pad_amount(g, d[1]) - pad_amount(g, d[0]);
            vx = vx < -32768 ? -32768 : vx > 32767 ? 32767 : vx;
            vy = vy < -32768 ? -32768 : vy > 32767 ? 32767 : vy;
            if (abs(vx) > 6000 || abs(vy) > 6000) {
                *(c ? &p->cx : &p->sx) = axis8((Sint16)vx, false);
                *(c ? &p->cy : &p->sy) = axis8((Sint16)vy, true);
            }
        }
        /* L / R: analog from a trigger (trig_amount), full from a button */
        for (int a = ACT_L; a <= ACT_R; a++) {
            int in = pb[a];
            u8* t = a == ACT_L ? &p->tl : &p->tr;
            if (in == PAD_LT || in == PAD_RT) {
                const int v = trig_amount(g, in == PAD_RT);        /* (the analog value and the button together: one press) */
                if (v > *t * 128) *t = (u8)(v / 128);
                if (v > (trig_raw() ? 28000 : 0)) p->buttons |= ACT_BUTTON[a];
            } else if (pad_input(g, in)) { *t = 255; p->buttons |= ACT_BUTTON[a]; }
        }
    }
    if ((port == 0 || g_own) && !race) {   /* (ui.c's skin / hat steps on the character select: the stick as the directions, kept from the game) */
        bool ui_cs_step_on(int player);
        if (ui_cs_step_on(port)) {
            if (p->sx < 0x80 - 0x30) p->buttons |= B_LEFT; else if (p->sx > 0x80 + 0x30) p->buttons |= B_RIGHT;
            if (p->sy > 0x80 + 0x30) p->buttons |= B_UP; else if (p->sy < 0x80 - 0x30) p->buttons |= B_DOWN;
            p->sx = p->sy = 0x80;
        }
    }
    if (port == 0 && !race) menu_repeat(p);
    if (port == 0 && !race) { u16 ui_menu_filter(u16 b); p->buttons = ui_menu_filter(p->buttons); }   /* (ui.c: the port's rows on game screens) */
    if (port > 0 && g_own && !race) { u16 ui_cs_filter(int player, u16 b); p->buttons = ui_cs_filter(port, p->buttons); }   /* (the other players' hat steps) */
    if (!race) { bool ui_cs_rows_on(int player);                  /* (the character and the profile: no Up / Down, ui.c) */
        if (ui_cs_rows_on(port)) { p->buttons &= (u16)~(B_UP | B_DOWN); p->sy = 0x80; } }
    if (port == 0) {   /* SNC_INPUTLOG: the buttons the game gets, when they change (tests) */
        static int lg = -1; static u16 lb;
        if (lg < 0) lg = getenv("SNC_INPUTLOG") != NULL;
        if (lg && p->buttons != lb) { lb = p->buttons; fprintf(stderr, "input: field %llu buttons %04X%c", (unsigned long long)vi_fields(), p->buttons, 10); }
    } else if (getenv("SNC_INPUTLOG")) {
        static u16 lb[4];
        if (p->buttons != lb[port]) { lb[port] = p->buttons; fprintf(stderr, "input: field %llu P%d buttons %04X%c", (unsigned long long)vi_fields(), port + 1, p->buttons, 10); }
    }
    if (port == 0) {
        /* ONLINE PAUSE (ui.c): in an online race this player's Start opens the port's pause pages (the race goes on),
           not the game's quit box; while they (or Leave Race's steps) are up the game gets only the port's presses */
        bool ui_op_open(void); void ui_op_start(void); int net_mgr_me(void);
        u16 injb = g_m.cycles < g_inject_until ? g_inject : 0;
        bool* pstp = &g_op_pst; bool pst = *pstp;
        if (net_mgr_me() >= 0 && g_race) {
            bool st = (p->buttons & B_START) && !(injb & B_START);
            if (st && !pst && !ui_op_open()) ui_op_start();
            pst = st;
            *pstp = pst;
            if (!(injb & B_START)) p->buttons &= (u16)~B_START;
        } else *pstp = false;
        /* the buttons still down when the pause closed are kept from the game until each is let go (user 2026-11-29:
           "when you close it with B my character immediately looks backwards because my Look back is mapped to B") */
        static u16 held; static bool was_open;
        const bool open = ui_op_open();
        if (was_open && !open) held = (u16)(p->buttons & ~injb);
        was_open = open;
        held &= p->buttons;
        if (open) { p->buttons = injb; p->sx = p->sy = p->cx = p->cy = 0x80; p->tl = p->tr = 0; }
        else p->buttons &= (u16)~held;
    }
}

/* SNC_DTM=path: record every read of port 1 as a Dolphin movie (DTM, Dolphin's Movie.h: 256-byte header, then one
   8-byte ControllerState per controller read). The SI here reads the pad at the same points as Dolphin's
   SI_DeviceGCController (each poll; each buffer command, twice for a direct read), so Dolphin playing the file
   sees the same input on the same read. Idle inputs are appended at the end so the movie outlasts the run. */
static FILE* g_dtm;
static FILE* g_dtm_fields;                 /* <path>.fields: the VI field of each read (u32), for tools/dtm.py */
static u64 g_dtm_inputs;

static void dtm_close(void) {
    if (!g_dtm) return;
    const u8 idle[8] = {0, 0x40, 0, 0, 0x80, 0x80, 0x80, 0x80};       /* connected, sticks centred */
    for (int i = 0; i < 200000; i++) fwrite(idle, 1, 8, g_dtm);
    g_dtm_inputs += 200000;
    u8 h[256] = {0};
    memcpy(h, "DTM\x1A", 4);
    memcpy(h + 4, "G4IP52", 6);
    h[11] = 1;                                                       /* controllers: GC port 1 */
    u64 frames = vi_fields();
    memcpy(h + 13, &frames, 8);                                      /* frameCount */
    memcpy(h + 21, &g_dtm_inputs, 8);                                /* inputCount */
    memcpy(h + 49, "SnC PC port", 11);                               /* author */
    u64 ticks = 1ull << 62;
    memcpy(h + 237, &ticks, 8);                                      /* tickCount: Dolphin ends playback past it */
    fseek(g_dtm, 0, SEEK_SET);
    fwrite(h, 1, 256, g_dtm);                                        /* bSaveConfig 0: Dolphin's own settings */
    fclose(g_dtm);
    if (g_dtm_fields) fclose(g_dtm_fields);
    g_dtm = NULL;
}

/* net.c: the live / scripted state of a port, sampled once per tick in tick mode */
void input_sample(int port, PadState* p) { pad_raw(port, p); }

void input_pad(int port, PadState* p) {
    bool net_ticks_on(void); void net_pad(int, PadState*);
    if (net_ticks_on()) net_pad(port, p);          /* tick mode: every read in a tick returns the tick's input */
    else pad_raw(port, p);
    if (port != 0) return;
    {   /* photo mode (tool_photo.c): the pad is the camera's; the racer gets a neutral one unless driving */
        void tool_photo_pad(u16*, u8*, u8*, u8*, u8*, u8*, u8*);
        if (!net_ticks_on()) tool_photo_pad(&p->buttons, &p->sx, &p->sy, &p->cx, &p->cy, &p->tl, &p->tr);
    }
    static int on = -1;
    if (on < 0) {
        const char* path = getenv("SNC_DTM");
        on = path && (g_dtm = fopen(path, "wb")) != NULL;
        if (on) {
            char fp[1024];
            snprintf(fp, sizeof fp, "%s.fields", path);
            g_dtm_fields = fopen(fp, "wb");
        }
        if (on) { u8 z[256] = {0}; fwrite(z, 1, 256, g_dtm); atexit(dtm_close); }
    }
    if (!on || !p->connected) return;
    u16 b = p->buttons;
    u8 s[8];
    s[0] = (u8)(((b & B_START) ? 1 : 0) | ((b & B_A) ? 2 : 0) | ((b & B_B) ? 4 : 0) | ((b & B_X) ? 8 : 0) |
                ((b & B_Y) ? 16 : 0) | ((b & B_Z) ? 32 : 0) | ((b & B_UP) ? 64 : 0) | ((b & B_DOWN) ? 128 : 0));
    s[1] = (u8)(((b & B_LEFT) ? 1 : 0) | ((b & B_RIGHT) ? 2 : 0) | ((b & B_L) ? 4 : 0) | ((b & B_R) ? 8 : 0) | 0x40);
    s[2] = p->tl; s[3] = p->tr; s[4] = p->sx; s[5] = p->sy; s[6] = p->cx; s[7] = p->cy;
    fwrite(s, 1, 8, g_dtm);
    if (g_dtm_fields) { u32 f = (u32)vi_fields(); fwrite(&f, 4, 1, g_dtm_fields); }
    g_dtm_inputs++;
}
