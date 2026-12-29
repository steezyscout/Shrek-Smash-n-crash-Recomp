/* The port's settings (settings.txt) and the in-game Options > Video screen.

   settings.txt (next to the game, in the working directory; SNC_SETTINGS=<path> another file, SNC_SETTINGS=none
   none): lines "key = value" - refresh_rate (the framerate limit, 0: unlimited), aspect (4:3, 16:10, 16:9, 21:9, 32:9), resolution (scale 1-8),
   filtering (anisotropic 0 = the game's own, 2-16). It is read only by player runs (SNC_GFX=window) or when
   SNC_SETTINGS names a file, so test runs stay as they are; an environment variable that is already set (SNC_VI_HZ,
   SNC_WIDE, SNC_RES, SNC_ANISO, e.g. from run_window.cmd's arguments) wins over the file.

   The Video screen (tools/portui.py adds it to the game's front end): its title, the "Video" entry in OPTIONS and
   its rows use text ids of the PSP-only network screens. Hook 0x801686A8 (text id -> string; the game's language
   table lookup) returns the port's own text for them, written as UTF-16BE into PORT_TEXT (registry RAM, above the
   game's RAM). Hook 0x8015D4BC (an entity fires an output) sees a row's LeftPressed / RightPressed (previous /
   next value, stopping at the ends) / Activated (A: next value, going round):
   the row is recognised by its string pointer (button +0x100) lying in PORT_TEXT, the value changes, settings.txt
   is written and the row's text is set again through the game's EntityStructureButton2D text setter 0x80179898
   (button, text, justification +0x11C). Everything applies at once: the refresh rate in vi.c, the aspect in the
   game's camera (g_snc_wide, registry patch 0x801056A0) and the window's shape here, the resolution, the aspect of
   the picture and the filtering in the renderer at its next frame (gfx_gl.c gfx_request_video). */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input.h"

void gfx_request_video(int res, float wide, int aniso);
void gfx_window_aspect(float wide);
void m_call_guest(CPUState* c, u32 func);

#define PORT_TEXT 0x83FF0000u                /* top 64 KB of registry RAM: 256 bytes per text id (ids < 256) */
#define PORT_TEXT2 0x83FA0000u               /* ids 256..703 (the online screens' rows: netmgr.c) */
#define MAX_ID 704
static u32 text_addr(int id) { return id < 256 ? PORT_TEXT + 256u * (u32)id : PORT_TEXT2 + 256u * (u32)(id - 256); }
static int text_id_at(u32 a) {
    if (a >= PORT_TEXT && a < PORT_TEXT + 256u * 256u) return (int)((a - PORT_TEXT) / 256u);
    if (a >= PORT_TEXT2 && a < PORT_TEXT2 + 256u * (MAX_ID - 256)) return 256 + (int)((a - PORT_TEXT2) / 256u);
    return -1;
}
bool netmgr_lobby_text(int id, char* s, size_t n);           /* netmgr.c: the online screens' rows (s NULL: is it one?) */
bool netmgr_lobby_activate(CPUState* c, int id, u32 out);    /* netmgr.c: an online row's button: true = swallowed */

/* text ids (rows of the language file; tools/portui.py uses their names) */
enum { T_TITLE = 51, T_ENTRY = 52, T_REFRESH = 53, T_ASPECT = 54, T_RES = 55, T_FILTER = 56, T_HELP = 59,
       T_CTL_TITLE = 48,                                  /* CONTROLLER OPTIONS -> CONTROLS */
       T_KEYBOARD = 142, T_CONTROLLER = 160, T_RESET = 163, T_REMAP_TITLE = 169, T_REMAP_HELP = 172,
       /* MULTIPLAYER: Local / Host / Join (tools/portui.py MP_ROWS; the online screens' rows: netmgr.c) */
       T_MP_TITLE = 136, T_MP_LOCAL = 16, T_MP_HOST = 15, T_MP_JOIN = 148,
       T_TICK = 145,
       T_VBG = 209,                                       /* the Video banner (tools/portui.py VIDEO_BG): no text */
       T_FULLSCREEN = 212, T_FPS = 215, T_PING = 218,
       T_VSYNC = 690, T_FASTLOAD = 691 };                                   /* (port-drawn Video page only: no game row) */    /* Video: Fullscreen, FPS Counter, Ping (portui.py ROWS) */
/* THE REMAP SCREEN's rows (tools/portui.py REMAP_ROWS, the same order): the actions (ui.c ROWS), then Reset to
   Defaults; the text "Gas: Space" / "Gas: A" (the device the screen is for), "Gas: press a key (Esc)" while waiting */
static const int RID[12] = {175, 197, 200, 230, 221, 222, 227, 233, 236, 503, 525, 528};
static int remap_row(int id) { for (int k = 0; k < 12; k++) if (RID[k] == id) return k; return -1; }
int ui_remap_nrows(void); int ui_remap_act(int k); const char* ui_remap_what(int k); int ui_remap_capturing(void);
void ui_remap_capture_begin(int k);
static bool g_remap_dirty;
static char g_remap_note[48];
void settings_remap_dirty(void) { g_remap_dirty = true; }                                    /* Video's last row: Online Tick Rate (SAVELOAD_GAME_NOGAMEDATA_PSP) */
/* ONLINE TICK RATE (user 2026-11-26: "an option for the host to change the tickrate"): how many times a second the
   host sends the karts' and the enemies' places (and a player its own kart) - 20 / 30 / 60, default 60. The game's
   own events and object updates go out every tick whatever it is. The host's choice goes to the players (netmgr.c). */
static const int TICK[] = {20, 30, 60};
static int g_tick = 60;
int settings_tick_rate(void) { return g_tick; }
/* FULLSCREEN (borderless: the desktop's resolution, gfx_gl.c), FPS COUNTER and PING (the corner HUD: frames shown
   a second, the online round trip - the host's to its players, a player's to the host; settings_hud_tick) */
static bool g_fs, g_fps, g_ping, g_fastload = true;
/* VSync (user 2026-11-28: "More Vsync options ... that have lower latency"): 0 Off, 1 On, 2 Adaptive (synced while
   the frames keep up, a late one shown at once - a tear instead of a stutter), 3 Low Latency (synced, but every frame
   is finished before the next starts: the driver queues none ahead - about a frame less input lag). The settings
   file's 0 / 1 from before stay what they were. */
static int g_vsync;
static const char* const VSYNC_NAME[4] = {"Off", "On", "Adaptive", "Low Latency"};
static char g_audio_dev[200];                     /* the sound output's name (audio.c); empty: the system's default */
const char* settings_audio_device(void) { return g_audio_dev; }
static void save(void);
void settings_set_audio_device(const char* name) { snprintf(g_audio_dev, sizeof g_audio_dev, "%s", name ? name : ""); save(); }
/* FAST LOADING (di.c): the disc's reads without the drive's speed (an online session keeps it) */
bool settings_fast_loading(void) { return g_fastload; }
/* VSYNC (user 2026-11-28: "Vsync options for screen tearing"): the swap waits for the display's refresh (gfx_gl.c,
   on its render thread); off by default (the port paces itself) */
int settings_vsync(void) { return g_vsync; }
bool settings_fullscreen(void) { return g_fs; }
void gfx_set_fullscreen(bool on);
bool settings_compact_row(u32 id) { return id == 53 || id == 54 || id == 55 || id == 56 || id == 145 || id == 212 || id == 215 || id == 218 ||
                                           remap_row((int)id) >= 0; }   /* (the Video and remap rows: ui.c) */
static const char* const ACT_KEY[ACT_N] = {      /* settings.txt: key_<name> / pad_<name> */
    "a", "b", "x", "y", "z", "l", "r", "start", "stick_up", "stick_down", "stick_left", "stick_right", "c_up",
    "c_down", "c_left", "c_right", "d_up", "d_down", "d_left", "d_right"};
int ui_remap_mode(void);                        /* ui.c: 1 keyboard, 2 controller */
void ui_set_remap_mode(int kind);
void ui_register_button(u32 b);

static const int HZ[] = {30, 60, 75, 100, 120, 144, 165, 240, 360, 480, 0};   /* (the framerate limit; 0: unlimited, ratelimit.c) */
static const char* const ASPECT[] = {"4:3", "16:10", "16:9", "21:9", "32:9"};
static const int RES[] = {1, 2, 3, 4, 6, 8};
static const int FILTER[] = {0, 2, 4, 8, 16};
#define N(a) (int)(sizeof a / sizeof a[0])

static char g_path[512];
static bool g_file;                          /* settings.txt in use (player run or SNC_SETTINGS) */
static int g_hz = 60, g_aspect, g_res = 1, g_filter;          /* chosen */
int settings_rate_limit(void) { return g_hz; }                 /* (ratelimit.c; 0: unlimited) */


static int find_int(const int* a, int n, int v) {
    int best = 0;
    for (int i = 0; i < n; i++) if (abs(a[i] - v) < abs(a[best] - v)) best = i;
    return a[best];
}
static int aspect_index(const char* s) {
    for (int i = 0; i < N(ASPECT); i++) if (!strcmp(s, ASPECT[i])) return i;
    return 0;
}
static int index_of(const int* a, int n, int v) { for (int i = 0; i < n; i++) if (a[i] == v) return i; return 0; }
/* aspect -> the widening of the 3D view (registry.c snc_wide_from_env: 1 = 4:3) */
static float aspect_factor(int i) {
    int a = atoi(ASPECT[i]), b = atoi(strchr(ASPECT[i], ':') + 1);
    return (float)((double)a / b * 3.0 / 4.0);
}

void settings_save(void);
static void save(void) { settings_save(); }
void settings_save(void) {
    if (!g_file) return;
    FILE* f = fopen(g_path, "w");
    if (!f) { fprintf(stderr, "settings: cannot write %s\n", g_path); return; }
    fprintf(f, "# SnC PC port settings (also in the game: Options > Video, Options > Controls)\n");
    fprintf(f, "refresh_rate = %d\naspect = %s\nresolution = %d\nfiltering = %d\n", g_hz, ASPECT[g_aspect], g_res, g_filter);
    fprintf(f, "# online, when hosting: the karts' and enemies' updates a second (20 / 30 / 60)%conline_tick_rate = %d%c", 10, g_tick, 10);
    fprintf(f, "fullscreen = %d%cvsync = %d%cfast_loading = %d%cfps_counter = %d%cshow_ping = %d%c", g_fs, 10, g_vsync, 10, g_fastload, 10, g_fps, 10, g_ping, 10);
    { extern int g_trig_press, g_trig_release;
      fprintf(f, "# controller triggers: how far they are pulled (percent) to count as pressed, and to be let go again%ctrigger_press = %d%ctrigger_release = %d%c", 10, g_trig_press, 10, g_trig_release, 10); }
    fprintf(f, "# sound output (Options > Sound; empty: the system's default)\naudio_device = %s\n", g_audio_dev);
    fprintf(f, "# keyboard: SDL key names; controller: SDL gamepad button names, lefttrigger / righttrigger,\n"
               "# leftx- / leftx+ / lefty- / lefty+ / rightx- ... (stick directions: x- left, y- up)\nbindings_version = 3\n");
    for (int p = 0; p < 4; p++) {                              /* player 1's plain (also single player, online), then p2_ ... p4_ */
        char pre[8] = "";
        if (p) { snprintf(pre, sizeof pre, "p%d_", p + 1); fprintf(f, "# local multiplayer: player %d\n", p + 1); }
        for (int a = 0; a < ACT_N; a++) fprintf(f, "%skey_%s = %s\n", pre, ACT_KEY[a], input_key_name(g_key_binds[p][a]));
        for (int a = 0; a < ACT_N; a++) fprintf(f, "%spad_%s = %s\n", pre, ACT_KEY[a], input_pad_name(g_pad_binds[p][a], false));
    }
    fclose(f);
}

static void env_default(const char* name, const char* value) {
    if (getenv(name)) return;
    char* e = (char*)malloc(strlen(name) + strlen(value) + 2);
    sprintf(e, "%s=%s", name, value);
    putenv(e);
}

void settings_init(void) {
    const char* p = getenv("SNC_SETTINGS");
    const char* gfx = getenv("SNC_GFX");
    if (p && !strcmp(p, "none")) g_file = false;
    else if (p) { g_file = true; snprintf(g_path, sizeof g_path, "%s", p); }
    else if (gfx && !strcmp(gfx, "window")) { g_file = true; snprintf(g_path, sizeof g_path, "settings.txt"); }
    char hz[32] = "", aspect[32] = "", res[32] = "", filter[32] = "";
    FILE* f = g_file ? fopen(g_path, "r") : NULL;
    bool has[4] = {true, false, false, false};                 /* players 2-4: their own lines are there */
    for (g_bind_player = 3; ; g_bind_player--) { input_bind_defaults(3); if (!g_bind_player) break; }
    /* files before bindings_version 2 had the stick directions fixed (saved as "none"): those lines are skipped */
    /* (version 3, 2026-11-28: Start - the pause - moved from Enter to Esc on the keyboard; an older file's Start on
       Enter is moved below - user: "Esc now currently closes the pause menu but doesn't open it") */
    bool v2 = false;
    int ver = 0;
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) if (!strncmp(line, "bindings_version", 16)) { v2 = true; const char* q = strchr(line, '='); ver = q ? atoi(q + 1) : 2; }
        rewind(f);
    }
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            char k[64], v[64];
            if (line[0] == '#' || sscanf(line, " %63[a-z_0-9] = %63s", k, v) != 2) continue;
            int pl = 0;
            if (k[0] == 'p' && k[1] >= '2' && k[1] <= '4' && k[2] == '_') { pl = k[1] - '1'; memmove(k, k + 3, strlen(k + 3) + 1); }
            if (!strncmp(k, "key_", 4) || !strncmp(k, "pad_", 4)) {        /* bindings: the value to the line end */
                char* val = strchr(line, '=') + 1;
                while (*val == ' ' || *val == '\t') val++;
                val[strcspn(val, "\r\n")] = 0;
                for (size_t n = strlen(val); n && (val[n - 1] == ' ' || val[n - 1] == '\t'); n--) val[n - 1] = 0;
                for (int a = 0; a < ACT_N; a++) {
                    if (strcmp(k + 4, ACT_KEY[a])) continue;
                    has[pl] = true;
                    if (k[0] == 'k') { int sc = !strcmp(val, "None") ? 0 : input_key_from_name(val); if (sc >= 0) g_key_binds[pl][a] = sc; }   /* ("None": unbound) */
                    else if (v2 || !(a >= ACT_STICK_UP && a <= ACT_C_RIGHT)) {
                        int in = input_pad_from_name(val); if (in >= -1) g_pad_binds[pl][a] = in; }
                }
                continue;
            }
            if (!strcmp(k, "refresh_rate")) snprintf(hz, sizeof hz, "%s", v);
            else if (!strcmp(k, "aspect")) snprintf(aspect, sizeof aspect, "%s", v);
            else if (!strcmp(k, "resolution")) snprintf(res, sizeof res, "%s", v);
            else if (!strcmp(k, "filtering")) snprintf(filter, sizeof filter, "%s", v);
            else if (!strcmp(k, "online_tick_rate")) g_tick = find_int(TICK, N(TICK), atoi(v));
            else if (!strcmp(k, "fullscreen")) g_fs = atoi(v) != 0;
            else if (!strcmp(k, "vsync")) { g_vsync = atoi(v); if (g_vsync < 0 || g_vsync > 3) g_vsync = 1; }
            else if (!strcmp(k, "fast_loading")) g_fastload = atoi(v) != 0;
            else if (!strcmp(k, "fps_counter")) g_fps = atoi(v) != 0;
            else if (!strcmp(k, "show_ping")) g_ping = atoi(v) != 0;
            else if (!strcmp(k, "trigger_press")) { extern int g_trig_release; void input_trigger_points(int, int); input_trigger_points(atoi(v), g_trig_release); }
            else if (!strcmp(k, "trigger_release")) { extern int g_trig_press; void input_trigger_points(int, int); input_trigger_points(g_trig_press, atoi(v)); }
            else if (!strcmp(k, "audio_device")) {                        /* (the name to the line end: spaces) */
                char* val = strchr(line, '=') + 1;
                while (*val == ' ' || *val == '\t') val++;
                val[strcspn(val, "\r\n")] = 0;
                snprintf(g_audio_dev, sizeof g_audio_dev, "%s", val);
            }
        }
        fclose(f);
        if (ver < 3 && (g_key_bind[ACT_START] == SDL_SCANCODE_RETURN || g_key_bind[ACT_START] == SDL_SCANCODE_KP_ENTER)) {
            bool esc_used = false;
            for (int a = 0; a < ACT_N; a++) if (a != ACT_START && g_key_bind[a] == SDL_SCANCODE_ESCAPE) esc_used = true;
            if (!esc_used) { g_key_bind[ACT_START] = SDL_SCANCODE_ESCAPE; fprintf(stderr, "settings: Start moved from Enter to Esc (older settings)%c", 10); }
        }
        for (int p = 1; p < 4; p++) if (!has[p]) input_binds_copy(p);   /* (an older file: as player 1, whose controls they used) */
        if (*hz) env_default("SNC_VI_HZ", hz);
        if (*aspect && strcmp(aspect, "4:3")) env_default("SNC_WIDE", aspect);
        if (*res) env_default("SNC_RES", res);
        if (*filter) env_default("SNC_ANISO", filter);
    }
    /* what this run uses (the environment, whatever set it) */
    const char* e;
    g_hz = (e = getenv("SNC_VI_HZ")) && atoi(e) > 0 ? atoi(e) : e && *e == '0' ? 0 : 60;
    g_aspect = (e = getenv("SNC_WIDE")) && *e && strcmp(e, "0") ? aspect_index(e) : 0;
    if ((e = getenv("SNC_WIDE")) && *e && strcmp(e, "0") && !strcmp(ASPECT[g_aspect], "4:3") && strcmp(e, "4:3"))
        g_aspect = 2;                                             /* "1" or a number: shown as 16:9 */
    g_res = (e = getenv("SNC_RES")) ? find_int(RES, N(RES), atoi(e)) : 1;
    g_filter = (e = getenv("SNC_ANISO")) ? find_int(FILTER, N(FILTER), atoi(e)) : 0;
    if (g_file) fprintf(stderr, "settings: %s (%d Hz, %s, %dx, filtering %d)\n", g_path, g_hz, ASPECT[g_aspect], g_res, g_filter);
}

/* ---- the Video screen ---- */
static u8* ram(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static u32 rd32(u32 a) { const u8* p = ram(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

static bool is_port_text(int id) {
    if ((id >= T_TITLE && id <= T_FILTER) || id == T_HELP || id == T_CTL_TITLE || id == T_KEYBOARD ||
        id == T_CONTROLLER || id == T_RESET || id == T_REMAP_TITLE || id == T_REMAP_HELP) return true;
    if (id == T_MP_TITLE || id == T_MP_LOCAL || id == T_MP_HOST || id == T_MP_JOIN) return true;
    if (id == T_TICK || id == T_VBG || id == T_FULLSCREEN || id == T_FPS || id == T_PING) return true;
    if (remap_row(id) >= 0) return true;
    return netmgr_lobby_text(id, NULL, 0);
}

static void text_of(int id, char* s, size_t n) {
    switch (id) {
    case T_TITLE: snprintf(s, n, "VIDEO OPTIONS"); return;
    case T_ENTRY: snprintf(s, n, "Video"); return;
    case T_HELP: snprintf(s, n, "Left / right: change the setting"); return;   /* the rows' help line */
    case T_REFRESH: if (g_hz) snprintf(s, n, "Framerate Limit: %d FPS", g_hz); else snprintf(s, n, "Framerate Limit: Unlimited"); return;
    case T_ASPECT: snprintf(s, n, "Aspect Ratio: %s", ASPECT[g_aspect]); return;
    case T_RES: snprintf(s, n, "Resolution: %dx", g_res); return;
    case T_FILTER:
        if (g_filter) snprintf(s, n, "Filtering: %dx", g_filter);
        else snprintf(s, n, "Filtering: Off");
        return;
    case T_TICK: snprintf(s, n, "Online Tick Rate: %d/s", g_tick); return;
    case T_VBG: snprintf(s, n, " "); return;
    case T_FULLSCREEN: snprintf(s, n, "Fullscreen: %s", g_fs ? "On" : "Off"); return;
    case T_VSYNC: snprintf(s, n, "VSync: %s", VSYNC_NAME[g_vsync & 3]); return;
    case T_FASTLOAD: snprintf(s, n, "Fast Loading: %s", g_fastload ? "On" : "Off"); return;
    case T_FPS: snprintf(s, n, "FPS Counter: %s", g_fps ? "On" : "Off"); return;
    case T_PING: snprintf(s, n, "Show Ping: %s", g_ping ? "On" : "Off"); return;
    case T_CTL_TITLE: snprintf(s, n, "CONTROLS"); return;
    case T_KEYBOARD: snprintf(s, n, "Remap Controls"); return;   /* (one page for both devices: ui.c) */
    case T_CONTROLLER: snprintf(s, n, "Controller"); return;
    case T_RESET: snprintf(s, n, "Reset to Defaults"); return;
    case T_MP_TITLE: snprintf(s, n, "MULTIPLAYER"); return;
    case T_MP_LOCAL: snprintf(s, n, "Local"); return;
    case T_MP_HOST: snprintf(s, n, "Host"); return;
    case T_MP_JOIN: snprintf(s, n, "Join"); return;
    case T_REMAP_TITLE:
        /* the title font draws "/" as a button picture */
        snprintf(s, n, "REMAP CONTROLS");                        /* (one page: Device keyboard / controller, ui.c) */
        return;
    }
    int rk = remap_row(id);
    if (rk >= 0) {
        int nr = ui_remap_nrows(), kind = ui_remap_mode();
        if (rk >= nr) { snprintf(s, n, "%s", g_remap_note[0] ? g_remap_note : "Reset to Defaults"); return; }
        int act = ui_remap_act(rk);
        if (ui_remap_capturing() == rk) { snprintf(s, n, "%s: %s", ui_remap_what(rk), kind == 1 ? "press a key (Esc)" : "press a button (Esc)"); return; }
        const char* b = kind == 1 ? (g_key_bind[act] > 0 ? input_key_name(g_key_bind[act]) : "--")
                                  : (g_pad_bind[act] >= 0 ? input_pad_name(g_pad_bind[act], true) : "--");
        snprintf(s, n, "%s: %s", ui_remap_what(rk), b);
        return;
    }
    if (!netmgr_lobby_text(id, s, n)) s[0] = 0;
}

static u32 write_text(int id) {
    char s[120];
    text_of(id, s, sizeof s);
    u32 a = text_addr(id);
    u8* p = ram(a);
    size_t k = 0;
    for (; s[k] && k < 120; k++) { p[2 * k] = 0; p[2 * k + 1] = (u8)s[k]; }
    p[2 * k] = p[2 * k + 1] = 0;
    return a;
}

/* the buttons showing the port's texts, as the game builds them (hook 0x801686A8 runs inside the button's text
   setup 0x80177DF8, whose r31 is the button): for setting a whole remap page again */
static u32 g_btn[MAX_ID];

/* hook 0x801686A8 (r3 = text id -> r3 = its UTF-16 string) */
static int g_menus = -1;                     /* the overlay carries the port's menus (mods on): SNC_PACKS set */
static bool menus_on(void) { if (g_menus < 0) g_menus = getenv("SNC_PACKS") != NULL; return g_menus != 0; }

bool settings_text_hook(CPUState* c) {
    if (!menus_on()) return false;               /* stock data (SNC_MODS=none): the PSP texts as they are */
    u32 id = c->gpr[3];
    { u32 b0 = c->gpr[31];                        /* every menu button, for the mouse (ui.c) */
      /* by its class, not the text id: a row can show another id's text (the GameCube "Rumble" variant) */
      if (b0 >= 0x80000000u && b0 < 0x80000000u + SNC_GAME_RAM - 0x200 && rd32(b0) == 0x802BA3A0u) ui_register_button(b0); }
    if (id >= MAX_ID || !is_port_text((int)id)) return false;
    u32 b = c->gpr[31];
    if (id == 194) { void netmgr_confirm_entity(u32 e); netmgr_confirm_entity(b);   /* the LAN / Online confirm box */
                     if (getenv("SNC_OUTLOG")) fprintf(stderr, "confirm box: %08X class %08X lr %08X%c", b,
                         b >= 0x80000000u && b < SNC_GRAM_END ? rd32(b) : 0, (u32)c->lr, 10); }
    if (b >= 0x80000000u && b < 0x80000000u + SNC_GAME_RAM - 0x200 && rd32(b + 0x104) == id) g_btn[id] = b;
    c->gpr[3] = write_text((int)id);
    c->pc = c->lr;
    return true;
}

/* left / right stop at the ends; A (d = 2) goes round */
static int step(int i, int n, int d) { return d == 2 ? (i + 1) % n : i + d < 0 ? 0 : i + d >= n ? n - 1 : i + d; }

/* a button's text again: EntityStructureButton2D's setter, as a nested guest call (registers kept) */
static void set_text(CPUState* c, u32 btn, int id) {
    /* not built (yet) / reused for something else / freed: a button cached before a race keeps its text id in the
       freed heap, and the game drew it through a garbage text object (the host's game closed after races, user
       2026-11-27) - a live button object only (ui.c: its class and second vtable) */
    bool ui_button_ok(u32 b);
    if (!btn || !ui_button_ok(btn) || rd32(btn + 0x104) != (u32)id) return;
    u32 t = write_text(id);
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = btn; c->gpr[4] = t; c->gpr[5] = rd32(btn + 0x11C);
    m_call_guest(c, 0x80179898u);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}
/* hook 0x8015D4BC (r3 = entity, r4 = output): a port row's left / right / A */
/* a Video setting changed (d: -1 left, 1 right, 2 A: round); false = not a Video setting */
static bool video_change(int id, int d) {
    if (id == T_VSYNC) { g_vsync = step(g_vsync, 4, d); save(); return true; }   /* (Off / On / Adaptive / Low Latency) */
    if (id == T_FULLSCREEN || id == T_FPS || id == T_PING || id == T_FASTLOAD) {   /* on / off: left, right and A all switch */
        bool* v = id == T_FULLSCREEN ? &g_fs : id == T_FPS ? &g_fps : id == T_FASTLOAD ? &g_fastload : &g_ping;
        *v = !*v;
        if (id == T_FULLSCREEN) gfx_set_fullscreen(g_fs);
        save();
        return true;
    }
    if (id == T_TICK) {
        g_tick = TICK[step(index_of(TICK, N(TICK), find_int(TICK, N(TICK), g_tick)), N(TICK), d)];
        save();
        return true;
    }
    if (id < T_REFRESH || id > T_FILTER) return false;
    switch (id) {
    case T_REFRESH: g_hz = HZ[step(index_of(HZ, N(HZ), find_int(HZ, N(HZ), g_hz)), N(HZ), d)]; break;   /* (taken up by ratelimit.c) */
    case T_ASPECT: g_aspect = step(g_aspect, N(ASPECT), d); break;
    case T_RES: g_res = RES[step(index_of(RES, N(RES), g_res), N(RES), d)]; break;
    case T_FILTER: g_filter = FILTER[step(index_of(FILTER, N(FILTER), g_filter), N(FILTER), d)]; break;
    default: return false;
    }
    if (id != T_REFRESH) {                       /* live: the game's camera now, the renderer at its next frame */
        extern float g_snc_wide;
        float wide = aspect_factor(g_aspect);
        if (id == T_ASPECT) { g_snc_wide = wide; gfx_window_aspect(wide); }
        gfx_request_video(g_res, wide, g_filter);
    }
    save();
    return true;
}
/* Alt + Enter (gfx_gl.c): fullscreen on / off, saved as from Options > Video (whose page shows it again) */
void settings_toggle_fullscreen(void) {
    video_change(T_FULLSCREEN, 2);
    void ui_page_dirty(void); ui_page_dirty();
}
/* THE PORT-DRAWN VIDEO PAGE (ui.c / ui_page.c): its rows */
static const int VIDEO_IDS[] = {T_REFRESH, T_ASPECT, T_RES, T_FILTER, T_FULLSCREEN, T_VSYNC, T_FASTLOAD, T_FPS, T_PING, T_TICK};
static void text_of(int id, char* s, size_t n);
int settings_video_n(void) { return N(VIDEO_IDS); }
void settings_video_text(int k, char* s, size_t n) { if (k >= 0 && k < N(VIDEO_IDS)) text_of(VIDEO_IDS[k], s, n); else s[0] = 0; }
void settings_video_change(int k, int d) { if (k >= 0 && k < N(VIDEO_IDS)) video_change(VIDEO_IDS[k], d); }
void settings_output_hook(CPUState* c) {
    u32 out = c->gpr[4];
    { void netmgr_confirm_output(CPUState* c, u32 e, u32 out); netmgr_confirm_output(c, c->gpr[3], out); }
    { void netmgr_keep_check(void); netmgr_keep_check(); }    /* (an online session's mode after a race: netmgr.c) */
    {   static int lg = -1; if (lg < 0) lg = getenv("SNC_OUTLOG") != NULL;   /* (tests) every output fired */
        if (lg) { u32 e = c->gpr[3]; float sv = 0; if (out == 12 && e >= 0x80000000u && e < SNC_GRAM_END) { u32 u = rd32(e + 340); memcpy(&sv, &u, 4); }
                  if (e >= 0x80000000u && e < SNC_GRAM_END && rd32(e) == 0x802B69D0u) fprintf(stderr, "out: error message %08X text id %u%c", e, rd32(e + 0xF0), 10);
                  fprintf(stderr, "out: entity %08X class %08X output %u (from %08X) value %.3f field %llu%c", e,
                  e >= 0x80000000u && e < SNC_GRAM_END ? rd32(e) : 0, out, (u32)c->lr, sv, (unsigned long long)vi_fields(), 10); } }
    {   static int lg = -1; if (lg < 0) lg = getenv("SNC_SNDLOG") != NULL;   /* (tests) outputs that play a sound entity's sound */
        u32 e = c->gpr[3];
        if (lg && out == 4 && e >= 0x80000000u && e < SNC_GRAM_END) {
            u32 nm = rd32(e + 292); char t[40] = {0};
            for (int i = 0; i < 39 && nm >= 0x80000000u && nm < SNC_GRAM_END; i++) { t[i] = (char)*ram(nm + (u32)i); if (!t[i]) break; }
            fprintf(stderr, "sndlog: field %llu: button %08X (class %08X, text id %d) activated: sound name ptr %08X \"%s\", menu bank %08X%c",
                    (unsigned long long)vi_fields(), e, rd32(e), (int)rd32(e + 0x104), nm, t, rd32((u32)c->gpr[13] - 30660u), 10);
        }
        if (lg && e >= 0x80000000u && e < SNC_GRAM_END) {
            u32 lt = rd32(e + 56);
            for (u32 q = lt >= 0x80000000u && lt < SNC_GRAM_END ? rd32(lt + out * 8u) : 0, n = 0; q >= 0x80000008u && q < SNC_GRAM_END && n < 32; q = rd32(q), n++) {
                u32 t = rd32(q - 8), in = rd32(q - 4) >> 16;
                if (t < 0x80000000u || t >= SNC_GRAM_END) continue;
                u32 cls = rd32(t), tb = cls >= 0x80000000u && cls < SNC_GRAM_END ? rd32(cls + 100) : 0;
                if (tb < 0x80000000u || tb >= SNC_GRAM_END) tb = rd32(cls + 88);
                u32 fn = tb >= 0x80000000u && tb < SNC_GRAM_END && in < 256 ? rd32(tb + in * 8u) : 0;
                if (fn == 0x80174618u || fn == 0x80174698u || fn == 0x80174718u)
                    fprintf(stderr, "sndlog: field %llu: entity %08X (class %08X, text id %d) output %u -> sound entity %08X (class %08X) input %u fn %08X banks %08X %08X %08X%c",
                            (unsigned long long)vi_fields(), e, rd32(e), (int)rd32(e + 0x104), out, t, cls, in, fn, rd32(t + 80), rd32(t + 84), rd32(t + 88), 10);
            }
        }
    }
    if (out != 13 && out != 14 && out != 4) return;            /* LeftPressed, RightPressed, Activated */
    if (!menus_on()) return;
    u32 btn = c->gpr[3];
    if (btn < 0x80000000u || btn >= 0x80000000u + SNC_GAME_RAM - 0x200) return;
    u32 str = rd32(btn + 0x100);
    int id = text_id_at(str), d = out == 13 ? -1 : out == 14 ? 1 : 2;
    if (id < 0) return;
    if (netmgr_lobby_text(id, NULL, 0)) { netmgr_lobby_activate(c, id, out); return; }   /* the online screens */
    if ((id == T_KEYBOARD || id == T_CONTROLLER) && out == 4) {   /* opens the remap screen: which device */
        ui_set_remap_mode(id == T_KEYBOARD ? 1 : 2);
        g_remap_note[0] = 0; g_remap_dirty = true;   /* (its rows show this device's bindings) */
        return;
    }
    if (id == T_RESET) {
        if (out != 4) return;
        const int was = g_bind_player;
        for (g_bind_player = 3; ; g_bind_player--) { input_bind_defaults(3); if (!g_bind_player) break; }
        g_bind_player = was;
        save();
        fprintf(stderr, "settings: controls reset to the defaults%c", 10);
        return;
    }
    if (remap_row(id) >= 0) {                                    /* the remap rows: A waits for a key / resets */
        if (out != 4) return;
        int rk = remap_row(id);
        if (rk >= ui_remap_nrows()) {
            input_bind_defaults(ui_remap_mode());
            save();
            snprintf(g_remap_note, sizeof g_remap_note, ui_remap_mode() == 1 ? "Keyboard reset to defaults" : "Controller reset to defaults");
        } else { g_remap_note[0] = 0; ui_remap_capture_begin(rk); }
        g_remap_dirty = true;
        return;
    }
    if (!video_change(id, d)) return;
    set_text(c, btn, id);
}

/* vi.c SNC_VIDEOTEST: the same live change the Video rows make (resolution, aspect "16:9", filtering) */
void settings_test_video(int res, const char* aspect, int filter) {
    g_res = find_int(RES, N(RES), res);
    g_aspect = aspect_index(aspect);
    g_filter = find_int(FILTER, N(FILTER), filter);
    extern float g_snc_wide;
    g_snc_wide = aspect_factor(g_aspect);
    gfx_window_aspect(g_snc_wide);
    gfx_request_video(g_res, g_snc_wide, g_filter);
    fprintf(stderr, "settings: test change to %dx, %s, filtering %d%c", g_res, ASPECT[g_aspect], g_filter, 10);
}

/* netmgr.c (per frame, from a safe point): an online row's text again when it changed */
void settings_refresh_text(CPUState* c, int id) {
    if (id < 0 || id >= MAX_ID) return;
    char s[120];
    text_of(id, s, sizeof s);
    const u8* p = ram(text_addr(id));
    size_t k = 0;
    while (s[k] && p[2 * k] == 0 && p[2 * k + 1] == (u8)s[k]) k++;
    if (!s[k] && !p[2 * k] && !p[2 * k + 1]) return;          /* the same */
    if (g_btn[id]) set_text(c, g_btn[id], id);
    else write_text(id);                                       /* (a screen's help line: its string, in place) */
}
/* netmgr.c: a screen's help line (text id help) again when it changed - as a button's focus sets it: the button's
   screen 0x8017E6A4(button), then 0x8017E88C(screen, string) (its help text entity, screen +148). btn = a text id of
   one of that screen's rows (its button, if built). */
void settings_refresh_help(CPUState* c, int help, int btn) {
    if (help < 0 || help >= MAX_ID || btn < 0 || btn >= MAX_ID) return;
    u32 b = g_btn[btn];
    bool ui_button_ok(u32 b);
    if (!b || !ui_button_ok(b) || rd32(b + 0x104) != (u32)btn) return;   /* (a live button only: see set_text) */
    char s[120];
    text_of(help, s, sizeof s);
    const u8* p = ram(text_addr(help));
    size_t k = 0;
    while (s[k] && p[2 * k] == 0 && p[2 * k + 1] == (u8)s[k]) k++;
    if (!s[k] && !p[2 * k] && !p[2 * k + 1]) return;          /* the same */
    u32 t = write_text(help);
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = b;
    m_call_guest(c, 0x8017E6A4u);
    u32 scr = c->gpr[3];
    if (scr >= 0x80000000u && scr < SNC_GRAM_END) { c->gpr[3] = scr; c->gpr[4] = t; m_call_guest(c, 0x8017E88Cu); }
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}

/* vi.c, every field: the corner HUD (top right of the menus' 4:3 area) - "60 FPS" (frames shown in the last half
   second, gfx_gl.c) and "Ping 23 ms" (an online session: net.c's round trip; the host: its players' average) */
int uid_begin(int w, int h);
void uid_rect(int x, int y, int w, int h, int radius, unsigned rgb, unsigned border_rgb, int border_w);
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol);
void uid_alpha_rect(int x, int y, int w, int h, int a);
const unsigned char* uid_end(void);
void gfx_hud_corner(const u8* bgra, int w, int h, float gx, float gy, float gw, float gh, bool on);
u32 gfx_present_count(void);
int net_mgr_me(void); int net_mgr_players(void); bool net_mgr_present(int q); double net_mgr_rtt(int q);
void settings_hud_tick(void) {
    static u64 t0; static u32 p0; static int fps = -1; static bool shown;
    u64 t = SDL_GetTicksNS();
    if (!t0) { t0 = t; p0 = gfx_present_count(); return; }
    if (t - t0 < 500000000ull) return;                 /* (twice a second) */
    u32 p = gfx_present_count();
    fps = (int)((double)(p - p0) * 1e9 / (double)(t - t0) + 0.5);
    t0 = t; p0 = p;
    char l[2][32]; int nl = 0;
    if (g_fps) snprintf(l[nl++], sizeof l[0], "%d FPS", fps);
    int me = net_mgr_me();
    if (g_ping && me >= 0) {
        double sum = 0; int k = 0;
        for (int q = 0; q < 8; q++) if (q != me && net_mgr_present(q) && net_mgr_rtt(q) > 0 && (me == 0 || q == 0)) { sum += net_mgr_rtt(q); k++; }
        if (k) snprintf(l[nl++], sizeof l[0], "Ping %d ms", (int)(sum / k + 0.5));
        else snprintf(l[nl++], sizeof l[0], "Ping --");
    }
    if (!nl) { if (shown) { gfx_hud_corner(NULL, 0, 0, 0, 0, 0, 0, false); shown = false; } return; }
    const int S2 = 2, GW = 110, LH = 18, GH = LH * nl + 6;
    if (!uid_begin(GW * S2, GH * S2)) return;
    uid_rect(0, 0, GW * S2, GH * S2, 10, 0x15181F, 0x3C4250, 2);
    for (int i = 0; i < nl; i++) uid_text(8, (3 + LH * i) * S2, GW * S2 - 16, LH * S2, l[i], 26, 1, 0xF2F4F8, 2, 0);
    uid_alpha_rect(0, 0, GW * S2, GH * S2, 200);
    gfx_hud_corner(uid_end(), GW * S2, GH * S2, 640.0f - GW - 8, 8.0f, (float)GW, (float)GH, true);
    shown = true;
}

/* ui.c, once a field: the remap rows' texts again after a binding / a reset (the screen's rows, if built) */
void settings_remap_refresh(CPUState* c) {
    if (!g_remap_dirty) return;
    g_remap_dirty = false;
    for (int k = 0; k < 12; k++) if (g_btn[RID[k]]) set_text(c, g_btn[RID[k]], RID[k]);
}
