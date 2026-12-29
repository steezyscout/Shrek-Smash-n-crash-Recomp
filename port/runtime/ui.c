/* The port's menu layer (with settings.c and tools/portui.py):

   - MOUSE IN THE GAME'S MENUS. Every menu button (EntityStructureButton2D) is recorded when it sets up its text
     (settings.c, hook 0x801686A8: r31 is the button). Once per field, from the buttons' own per-frame method (hook
     0x801788A8 - a safe point in the game's code), the visible rows are known: class record 0x802BA3A0 at +0, a live
     text object (+0x1A0 / +0x1A4; freed when the screen is left), a frame (+0x98, titles have none) and events on
     (+0x12C); a row's centre on screen is +128 / +132 (the game's 640 x 480 2D coordinates). The mouse focuses the
     row under it (the focused row - flag 0x40000000 at +0x194 - gets input 1 LostFocus 0x80178D28, the new one
     input 0 SetFocus 0x80178A70, as up / down connections do), a click is A, or
     left / right on a row with arrows (+0x134) when it is on either side; the right button is B (a click skips a film:
     input.c). The row under the cursor is the nearest one; it only takes the focus when a row of its menu has it now,
     and the old focus comes back if it did not take it (a menu must never be left without a focused row). The
     BACK / SELECT prompts are not clickable. The cursor hides while racing.
   - THE BUTTON PROMPTS of the game's menus show the keys / buttons of the device used last (draw_prompts).
   - THE REMAP SCREEN. Options > Controls > Keyboard / Controller open one game screen with only its title
     (KEYBOARD / CONTROLLER); on it the port draws its own table (ui_draw.c, GDI) over the game's menu area: the
     GameCube button, what it does in a race, the key / button it is on, then "Reset to Defaults". Up / down (or
     the mouse) choose a row, A / Enter / a click waits for the new key or button (input.c captures it; Esc
     cancels). The bindings apply only in a race (input.c race mode). */
#include "machine.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input.h"

int uid_begin(int w, int h);
void uid_rect(int x, int y, int w, int h, int radius, unsigned rgb, unsigned border_rgb, int border_w);
void uid_ellipse(int x, int y, int w, int h, unsigned rgb, unsigned border_rgb, int border_w);
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol);
int uid_text_width(const char* s, int px, int bold, int symbol);
void uid_alpha_rect(int x, int y, int w, int h, int a);
const unsigned char* uid_end(void);
void gfx_ui_overlay(const u8* bgra, int w, int h, bool on);
void gfx_ui_prompts(const u8* bgra, int w, int h);
bool gfx_window_to_game(float wx, float wy, float* gx, float* gy);
void settings_save(void);
void m_call_guest(CPUState* c, u32 func);
bool thp_playing(void);

#define BTN_CLASS 0x802BA3A0u
#define T_REMAP_TITLE 169

static u8* ram(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static u32 rd32(u32 a) { const u8* p = ram(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static float rdf(u32 a) { u32 v = rd32(a); float f; memcpy(&f, &v, 4); return f; }
static void wr32(u32 a, u32 v) { u8* p = ram(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
/* THE SOUND OPTIONS SCREEN's port parts (below in ui_button_update): the output device row above Music Volume, and
   the volume sliders taking the mouse. The row is chosen with Up from Music Volume (or the mouse); while it is, the
   game's rows have no focus and the directions / A are the row's (input.c asks ui_menu_filter) */
static int g_snd_on;                       /* the screen is up (Music Volume and Sound FX Volume live) */
static char g_snd_text[256];               /* the row's text, and a key that changes when its look does */
static int g_snd_key;
bool page_sound_at(float x, float y); int page_sound_item_at(float x, float y, int n);
void page_sound_draw(const char* t, bool sel, int hot, bool open, const char* const* names, int n, int cur, int cursor);
static int g_dd, g_dd_cur;                 /* the device list is open; its highlighted one */
static char g_dd_names[10][160];
static int g_dd_n;
static bool page_sound_at_ui(float x, float y) { return page_sound_at(x, y); }
static u32 g_snd_mu, g_snd_fx;             /* their buttons (the sliders: value 0..1 at +0x154) */
static int g_sd;                           /* the device row is chosen */
static unsigned g_sd_ev;                   /* presses for it from input.c (GC_ bits; 0x10000: Up from Music Volume) */
static u16 g_sd_swallow;                   /* a direction it took, kept from the game until let go */
/* HATS ON THE CHARACTER SELECT (hats.c; user 2026-11-29: "hat models that can be applied to any character by pressing
   up or down on character select before picking the character"): this PC's player's hat; since 2026-12-14 chosen in
   its own step after the character (and its skin: below); its name under the panel (picker_draw); online it goes
   to the other players (netmgr.c, M_HAT) */
/* SKIN AND HAT STEPS (user 2026-12-14: "after you select the character, you choose the skin, then after next A press
   you select the hat, then the profile"): A on a character opens its skin step (a character pack with outfits:
   nmodel_skins) or else the hat step; A on the skin step opens the hat step; A on the hat step is given to the game
   (the character picked: SELECT PROFILE next). B goes one step back. Left / Right (or Up / Down) choose. This PC's
   player only (the pad's and keys' port 1, the mouse's clicks); the game sees none of it but the last A. The skin is
   nmodel.c's outfit (live on the screen's model, kept in outfit.cfg) */
/* (local multiplayer, user 2026-12-25: "Changing the hat on player 1 seems to change it for other players too": each
   player has a hat step and a hat of its own, by its own device; the skin step is player 1's - an outfit is the
   character model's, shared by everybody) */
int input_local_players(void);
static int g_hats[4];                      /* the hats: this PC's player [0], local multiplayer's players 2-4 */
static volatile bool g_csp_open[4];        /* its character select is up and its character not picked yet */
static volatile int g_csp_step[4];         /* 0 choosing the character (the game's), 1 the skin, 2 the hat */
#define g_my_hat g_hats[0]
#define g_cs_open g_csp_open[0]
#define g_cs_step g_csp_step[0]
static volatile int g_cs_type = -1;        /* the character under its cursor (the selector's +0xD4) */
const char* nmodel_outfit_now(void);
bool ui_cs_step_on(int p) { return g_csp_open[p & 3] && g_csp_step[p & 3]; }   /* (input.c: the stick kept from the game) */
static int cs_skins(const char** out) {
    int nmodel_skins(int type, const char** out, int max);
    return g_cs_type >= 0 ? nmodel_skins(g_cs_type, out, 12) : 0;
}
static int cs_skin_now(const char* const* names, int n) {   /* (the chosen outfit's place in the list; 0 the own) */
    const char* nmodel_outfit_now(void);
    const char* o = nmodel_outfit_now();
    for (int i = 1; i < n; i++) if (!strcmp(names[i], o)) return i;
    return 0;
}
static void my_skin_step(int d) {
    const char* names[12];
    int n = cs_skins(names);
    if (n < 2) return;
    int k = ((cs_skin_now(names, n) + d) % n + n) % n;
    void nmodel_set_outfit(const char* name);
    nmodel_set_outfit(names[k]);
}
static void my_hat_set(int h) {
    int hats_count(void); void hats_set_player(int p, int h); int net_mgr_me(void);
    int n = hats_count();
    g_my_hat = (h % n + n) % n;
    int me = net_mgr_me();
    hats_set_player(me >= 0 ? me : 0, g_my_hat);
    if (me >= 0) { void netmgr_send_hat(int hat); netmgr_send_hat(g_my_hat); }
}
/* CHARACTER AND PROFILE WITHOUT UP AND DOWN (2026-12-29, user: "Remove the ability to press up when picking the profile, this way
   you don't accidentally press up to go back to character select", then "in character select screen, make it so pressing down or
   up doesn't go down to select the profile. Also Down currently wraps around"): the game's character and its SELECT PROFILE are two
   rows of one menu (the selector's +0xA8 / +0xAC), Up and Down went from one to the other, round both ends. Only Select goes on
   and only Back goes back. input.c takes Up / Down (the buttons and the stick) out while this says yes: while one of the two
   rows has the focus (+0x194), so a prompt over them keeps its own */
static u32 cs_selector(int player);
static bool g_cs_up;
bool ui_cs_rows_on(int p) {
    if (!g_cs_up) return false;
    const u32 e = cs_selector(p & 3);
    bool on = false;
    for (int k = 0; e && k < 2; k++) { const u32 b = rd32(e + 0xA8 + 4 * k); if (b >= 0x80000000u && b < SNC_GRAM_END && (rd32(b + 0x194) & 0x40000000u)) on = true; }
    static int lg = -1; if (lg < 0) lg = getenv("SNC_PICKLOG") != NULL;          /* (tests) */
    if (lg && e) {
        static u32 was[4][5]; const u32 v[5] = {rd32(e + 0xCC), rd32(e + 0xD4), rd32(e + 0xC4), rd32(e + 0xD8), (rd32(e + 0x1E4) >> 30) | (u32)on << 4};
        if (memcmp(was[p & 3], v, sizeof v)) { memcpy(was[p & 3], v, sizeof v);
            fprintf(stderr, "picklog: field %llu P%d %s, character %d, profile %d %d, ready %u, rows %d%c", (unsigned long long)vi_fields(), (p & 3) + 1,
                    v[0] == 0x8032BE70u ? "PROFILE" : v[0] == 0x8032BE64u ? "CHARACTER" : "?", (int)v[1], (int)v[2], (int)v[3], v[4] & 3, on, 10); }
    }
    return on;
}
/* players 2-4 of a local game: A on a character opens the hat step, Left / Right choose, A gives the character to the
   game, B back to the characters */
u16 ui_cs_filter(int p, u16 b) {
    static u16 prevs[4], swallow[4];
    if (p < 1 || p > 3) return b;
    const u16 e = b & (u16)~prevs[p];
    prevs[p] = b;
    swallow[p] &= b;
    if (g_csp_open[p]) {
        const u16 M = GC_UP | GC_DOWN | GC_LEFT | GC_RIGHT | GC_A | GC_B | GC_START;
        if (!g_csp_step[p]) {
            if (e & GC_A) { g_csp_step[p] = 2; swallow[p] |= b & (GC_A | GC_START); }
        } else {
            const int d = (e & (GC_LEFT | GC_UP)) ? -1 : (e & (GC_RIGHT | GC_DOWN)) ? 1 : 0;
            int hats_count(void); void hats_set_player(int p, int h);
            if (d) { const int n = hats_count(); g_hats[p] = ((g_hats[p] + d) % n + n) % n; hats_set_player(p, g_hats[p]); }
            const bool give = !(e & GC_B) && (e & GC_A);
            if (e & (GC_A | GC_B)) g_csp_step[p] = 0;
            swallow[p] |= b & (give ? (u16)(M & ~GC_A) : M);
        }
    }
    return b & (u16)~swallow[p];
}
u16 ui_menu_filter(u16 b) {
    static u16 prev;
    const u16 e = b & (u16)~prev;
    prev = b;
    g_sd_swallow &= b;
    u16 out = b & (u16)~g_sd_swallow;
    if (g_cs_open) {                                           /* (the skin and hat steps, above) */
        const u16 M = GC_UP | GC_DOWN | GC_LEFT | GC_RIGHT | GC_A | GC_B;
        const char* names[12];
        const bool skins = cs_skins(names) > 1;
        if (g_cs_step == 0) {
            if (e & GC_A) { g_cs_step = skins ? 1 : 2; g_sd_swallow |= GC_A; out &= (u16)~GC_A; }
        } else {
            const int d = (e & (GC_LEFT | GC_UP)) ? -1 : (e & (GC_RIGHT | GC_DOWN)) ? 1 : 0;
            if (d && g_cs_step == 1) my_skin_step(d);
            else if (d) my_hat_set(g_my_hat + d);
            bool give_a = false;
            if (e & GC_B) g_cs_step = g_cs_step == 2 && skins ? 1 : 0;
            else if (e & GC_A) { if (g_cs_step == 1) g_cs_step = 2; else { g_cs_step = 0; give_a = true; } }
            g_sd_swallow |= b & (give_a ? (u16)(M & ~GC_A) : M);
            out &= give_a ? (u16)~(M & ~GC_A) : (u16)~M;
        }
    }
    if (!g_snd_on) return out;
    const u16 M = GC_UP | GC_DOWN | GC_LEFT | GC_RIGHT | GC_A;
    if (g_dd) { const u16 M2 = M | GC_B; g_sd_ev |= e & M2; g_sd_swallow |= b & M2; return out & (u16)~M2; }   /* (the list: B closes it) */
    const bool vol_focus = (g_snd_mu && (rd32(g_snd_mu + 0x194) & 0x40000000u)) || (g_snd_fx && (rd32(g_snd_fx + 0x194) & 0x40000000u));
    if (g_sd) { g_sd_ev |= e & M; g_sd_swallow |= b & M; return out & (u16)~M; }
    /* A on Music Volume / Sound FX Volume left the screen (user 2026-11-28: "Remove the feature of backing out of the
       menu when pressing the rows ... a bad design choice by the developers"): their A is kept from the game */
    if ((b & GC_A) && vol_focus) {
        g_sd_swallow |= GC_A; out &= (u16)~GC_A;
    }
    if ((e & GC_UP) && g_snd_mu && (rd32(g_snd_mu + 0x194) & 0x40000000u)) {
        g_sd_ev |= 0x10000u; g_sd_swallow |= GC_UP; return out & (u16)~GC_UP;
    }
    return out;
}
static bool okp(u32 a) { return a >= 0x80000000u && a < 0x80000000u + SNC_GAME_RAM - 0x200; }

/* ---- the buttons ---- */
static u32 g_btns[1024];
static int g_nbtns;
/* a live button object: the class at +0 AND its second vtable at +0x1D4 (a freed button keeps the class word in
   the heap for a while: such leftovers overlapped the pause menu's rows and took the mouse's focus) */
static bool btn_ok(u32 b) { return okp(b) && rd32(b) == BTN_CLASS && rd32(b + 0x1D4) == 0x8032AB5Cu; }
static bool btn_live(u32 b) { return btn_ok(b) && (rd32(b + 0x1A0) || rd32(b + 0x1A4)); }
bool ui_button_ok(u32 b) { return btn_ok(b); }                 /* (settings.c: its cached rows) */
void ui_register_button(u32 b) {
    for (int i = 0; i < g_nbtns; i++) if (g_btns[i] == b) return;
    if (g_nbtns == 1024) {                                     /* full: keep the ones that are still buttons */
        int n = 0;
        for (int i = 0; i < g_nbtns; i++) if (btn_ok(g_btns[i])) g_btns[n++] = g_btns[i];
        g_nbtns = n;
        if (n == 1024) return;
    }
    g_btns[g_nbtns++] = b;
}
/* a menu row: framed, with events on, and not in the button-prompt bar at the bottom (y 414: BACK / SELECT are
   buttons too) */
/* (Options > Video's rows have no frame of their own - one banner behind them, settings.c / tools/portui.py: they
   count by their text ids; the banner's pieces never) */
bool settings_compact_row(u32 id);
/* the dialogs' buttons - No 4, Yes 5, OK 6 (the memory card notices at boot, the quit box) - have no frame of their
   own: rows too (user 2026-11-28: "On boot when the game shows the autosave screen, OK can't be pressed with mouse") */
static bool dialog_btn(u32 b) { u32 id = rd32(b + 0x104); return id >= 4 && id <= 6; }
static bool btn_row(u32 b) {
    if (!btn_live(b) || !rd32(b + 0x12C) || rdf(b + 132) >= 400.0f || rd32(b + 0x104) == 209) return false;
    return rd32(b + 0x98) || settings_compact_row(rd32(b + 0x104)) || dialog_btn(b);
}
/* input.c: menu rows on screen (keyboard Enter = A there, else START: the title, "press start" screens) */
bool ui_rows_visible(void) {
    for (int i = 0; i < g_nbtns; i++) if (btn_row(g_btns[i])) return true;
    return false;
}
/* what "confirm" (keyboard Enter, a left click off the rows) sends: A where the game has a focused button (menus,
   dialogs such as the memory card notice), else A + START (the track / character selectors, "press start"
   screens: some take A, some START). The focused button is the game's global (FOCUS_PTR below). */
#define FOCUS_PTR 0x803EE058u                                  /* [r13 - 30792]: the focused button */
/* a button's text (+0x100: UTF-16 big endian), as ASCII, for logs and for finding a row by its words */
static const char* btn_str(u32 b) {
    static char out[4][40]; static int k; char* o = out[k++ & 3];
    u32 a = rd32(b + 0x100); int n = 0;
    if (a >= 0x80000000u && a < 0x84000000u - 80)
        for (; n < 38; n++) { u32 c = (u32)(rd32(a + 2u * (u32)n) >> 16); if (!c) break; o[n] = c < 128 ? (char)c : '?'; }
    o[n] = 0;
    return o;
}
/* a menu is open (a button is on screen - the focus alone was empty for a frame at each move): gx.c's widescreen
   pause gate */
bool ui_menu_open(void) {
    if (btn_live(rd32(FOCUS_PTR))) return true;
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i])) return true;
    return false;
}
/* a menu or a prompt online (input.c race_mode): any live button (the results' "continue" prompt has no focus) but the
   battle's own two labels, which are buttons too: "FIGHT!" and "Score" (text ids 0x138 / 0x139). With them every online
   battle was "a menu" - Start opened the game's quit box, not the pause pages, and the menu's controls were on (user
   2026-12-27: "online the battle mode is not using our own custom pause menu") */
static bool btn_label(u32 b) { const u32 t = rd32(b + 0x104); return t == 0x138 || t == 0x139; }
bool ui_menu_prompt(void) {
    const u32 f = rd32(FOCUS_PTR);
    if (btn_live(f) && !btn_label(f)) return true;
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i]) && !btn_label(g_btns[i])) return true;
    return false;
}
/* (tests, SNC_WHYMENU) the button that makes an online race a menu */
void ui_why_menu(void) {
    static u32 last; u32 e = btn_live(rd32(FOCUS_PTR)) ? rd32(FOCUS_PTR) : 0; int n = 0;
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i])) { n++; if (!e) e = g_btns[i]; }
    if (e == last) return;
    last = e;
    fprintf(stderr, "whymenu: field %llu: button %08X class %08X (focus %08X, %d live):", (unsigned long long)vi_fields(), e, rd32(e), rd32(FOCUS_PTR), n);
    for (u32 o = 0; o < 0x220; o += 4) fprintf(stderr, " %X:%08X", o, rd32(e + o));
    fputc(10, stderr);
}
/* input.c: the character select is on screen */
static bool g_cs_up;
bool ui_char_select_on(void) { return g_cs_up; }
static void call_guest(CPUState* c, u32 func, u32 a0, u32 a1);
/* the character select's selector (class 0x802BA530) of player 0-3 on the screen shown: +0xC0 the player, +0xDC on
   screen; +0x1E4 bit 30 in the game (else "Press START to join"), bit 31 its character and profile chosen; +0xCC the
   state, 0x8032BE64 the character, 0x8032BE70 the profile */
static u32 cs_selector(int player) {
    const u32 head = 0x802BA530u + 112;
    int g = 0;
    for (u32 x = rd32(head); x != head && x >= 0x80000000u && x < SNC_GRAM_END && g < 32; x = rd32(x), g++)
        if (rd32(x - 44) == 0x802BA530u && rd32(x - 44 + 0xC0) == (u32)player && rd32(x - 44 + 0xDC) == 1) return x - 44;
    return 0;
}
/* input.c, local multiplayer: the player is choosing its character (its Back then leaves the slot): 1; 0 not (its Back
   is the game's: to the character); -1 no panel */
int ui_cs_browsing(int player) {
    const u32 e = cs_selector(player);
    if (player > 0 && ui_cs_step_on(player)) return 0;           /* (its Back: from the hat step to the character) */
    return !e ? -1 : rd32(e + 0xCC) == 0x8032BE64u && !(rd32(e + 0x1E4) & 0x80000000u);
}
/* local multiplayer: the panels follow the slots (input.c "THE PLAYERS' DEVICES") with the game's own join 0x8017A2E0
   and its opposite 0x8017A250, which it runs for the ports without a controller when the screen opens */
static void cs_slots(CPUState* c) {
    if (!input_own_devices()) return;
    if (getenv("SNC_INPUTLOG")) for (int p = 0; p < 4; p++) {      /* (tests: each panel's character, joined / chosen bits, state) */
        static u32 l[4][3]; const u32 e = cs_selector(p), v[3] = {e ? rd32(e + 0xD4) : ~0u, e ? rd32(e + 0x1E4) >> 28 : 0, e ? rd32(e + 0xCC) : 0};
        if (memcmp(v, l[p], sizeof v)) { memcpy(l[p], v, sizeof v); fprintf(stderr, "cs: field %llu P%d character %d bits %X state %08X%c", (unsigned long long)vi_fields(), p + 1, (int)v[0], v[1], v[2], 10); }
    }
    for (int p = 1; p < 4; p++) {
        const u32 e = cs_selector(p);
        const bool want = input_player_dev(p) != 0;
        if (!e || want == ((rd32(e + 0x1E4) & 0x40000000u) != 0)) continue;
        const u32 mask = rd32(0x803C2670u);                     /* who is in, a bit per player */
        wr32(0x803C2670u, want ? mask | 1u << p : mask & ~(1u << p));
        call_guest(c, want ? 0x8017A2E0u : 0x8017A250u, e, 0);
        if (!want) {                                           /* the screen's +0xF8: the players it does not wait for */
            wr32(e + 0x1E4, rd32(e + 0x1E4) & 0x3FFFFFFFu);
            u32 scr = e;
            for (int k = 0; k < 8 && scr >= 0x80000000u && scr < SNC_GRAM_END && rd32(scr) != 0x802BA6C0u; k++) { scr = rd32(scr + 0x18); if (scr) scr -= 12; }
            if (scr >= 0x80000000u && scr < SNC_GRAM_END && rd32(scr) == 0x802BA6C0u) wr32(scr + 0xF8, rd32(scr + 0xF8) | 1u << p);
        }
        if (getenv("SNC_INPUTLOG")) fprintf(stderr, "cs: field %llu P%d %s, selector %08X%c", (unsigned long long)vi_fields(), p + 1, want ? "in" : "out", e, 10);
    }
}
static u32 remap_title(void); static u32 video_title(void);
/* (the port's own pages, Video and Remap: their game screen has only a title, nothing with the focus - Enter on a row was A + START
   there, and START closed the race's pause menu: user 2026-12-29 "Pressing "Return" key on controller remap screen when remapping
   the keyboard, unpauses and closes the menu") */
unsigned ui_confirm_buttons(void) { return btn_live(rd32(FOCUS_PTR)) || remap_title() || video_title() ? GC_A : (GC_A | GC_START); }
static u32 remap_title(void) {
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i]) && rd32(g_btns[i] + 0x104) == T_REMAP_TITLE) return g_btns[i];
    return 0;
}
#define T_VIDEO_TITLE 51
static u32 video_title(void) {
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i]) && rd32(g_btns[i] + 0x104) == T_VIDEO_TITLE) return g_btns[i];
    return 0;
}

/* ---- the remap overlay ---- */
static int g_mode = 1;                                         /* 1 keyboard, 2 controller */
int ui_remap_mode(void) { return g_mode; }
void ui_set_remap_mode(int kind) { g_mode = kind; }

static const struct { int act; const char* what; } ROWS[] = {
    {ACT_STICK_LEFT, "Steer Left"}, {ACT_STICK_RIGHT, "Steer Right"}, {ACT_STICK_UP, "Stick Up"},
    {ACT_STICK_DOWN, "Stick Down"}, {ACT_A, "Gas"}, {ACT_B, "Brake / Reverse"}, {ACT_Y, "Attack"},
    {ACT_L, "Use Item"}, {ACT_R, "Jump"}, {ACT_Z, "Look Back"}, {ACT_START, "Pause"}};
#define NROWS (int)(sizeof ROWS / sizeof ROWS[0])              /* + 1: Reset to Defaults */
static int g_sel, g_capture = -1;                              /* selected row; the row waiting for a key */
/* (since 2026-11-26 the remap screen is the game's own rows on a banner, as Options > Video - settings.c REMAP; the
   table below is no longer drawn: these hand the rows and the capture to settings.c) */
/* the port-drawn page's rows before the actions: Player (local multiplayer's 1-4: input.h g_bind_player; not online, where
   this PC's player uses player 1's) and Device */
static int remap_top(void) { int net_mgr_me(void); return net_mgr_me() >= 0 ? 1 : 2; }
/* the controller's page has two rows more after the actions (user 2026-12-27: "I think a trigger threshold setting would
   be useful. threshold for activating and one for deactivating. With a visual bar that reads the trigger press") */
static int remap_trig(void) { return g_mode == 2 ? 2 : 0; }
static int remap_n(void) { return remap_top() + NROWS + remap_trig() + 1; }
static float remap_step(void) { return g_mode == 2 ? 17.3f : 20.0f; }   /* (all of them over the prompts' line) */
extern int g_trig_press, g_trig_release;
void input_trigger_points(int press, int release);
float input_trigger_pull(void);
u32 vi_get_hz(void);
int ui_remap_nrows(void) { return NROWS; }
int ui_remap_act(int k) { return k >= 0 && k < NROWS ? ROWS[k].act : -1; }
const char* ui_remap_what(int k) { return k >= 0 && k < NROWS ? ROWS[k].what : ""; }
int ui_remap_capturing(void) { return g_capture; }
void ui_remap_capture_begin(int k) {
    if (k < 0 || k >= NROWS) return;
    g_capture = k;
    input_capture_begin(g_mode, ROWS[k].act);
}
static bool g_visible, g_dirty = true;
static char g_note[64];                                        /* "Controls reset" etc. */

/* layout, in the game's 2D coordinates (x 2 in the picture) */
#define S 2
#define PX0 64
#define PX1 576
#define TOP 108
#define ROWH 22
#define ROW0 (TOP + 22)
static int row_y(int r) { return ROW0 + r * ROWH; }

/* the GameCube button / stick, drawn in the controller's own colours */
static void gc_icon(int act, int cx, int cy) {
    cx *= S; cy *= S;
    char t[8];
    switch (act) {
    case ACT_A: uid_ellipse(cx - 17, cy - 17, 34, 34, 0x14A88A, 0x0B6B58, 2); uid_text(cx - 17, cy - 17, 34, 34, "A", 22, 1, 0x0B3B30, 1, 0); return;
    case ACT_B: uid_ellipse(cx - 13, cy - 13, 26, 26, 0xD5322C, 0x8A1C18, 2); uid_text(cx - 13, cy - 13, 26, 26, "B", 18, 1, 0x4A0C0A, 1, 0); return;
    case ACT_Y: uid_rect(cx - 20, cy - 12, 40, 24, 12, 0xC9CBE3, 0x8A8DAE, 2); uid_text(cx - 20, cy - 12, 40, 24, "Y", 18, 1, 0x4E5175, 1, 0); return;
    case ACT_X: uid_rect(cx - 12, cy - 18, 24, 36, 12, 0xC9CBE3, 0x8A8DAE, 2); uid_text(cx - 12, cy - 18, 24, 36, "X", 18, 1, 0x4E5175, 1, 0); return;
    case ACT_Z: uid_rect(cx - 22, cy - 11, 44, 22, 11, 0x7656C8, 0x4A3486, 2); uid_text(cx - 22, cy - 11, 44, 22, "Z", 17, 1, 0xEDE8FF, 1, 0); return;
    case ACT_L: case ACT_R:
        uid_rect(cx - 24, cy - 13, 48, 26, 7, 0xA7A9B8, 0x6E7084, 2);
        uid_text(cx - 24, cy - 13, 48, 26, act == ACT_L ? "L" : "R", 18, 1, 0x34364A, 1, 0); return;
    case ACT_START: uid_rect(cx - 30, cy - 10, 60, 20, 10, 0xA7A9B8, 0x6E7084, 2); uid_text(cx - 30, cy - 10, 60, 20, "START", 12, 1, 0x34364A, 1, 0); return;
    default:                                                   /* the control stick: a grey disc with the direction */
        uid_ellipse(cx - 17, cy - 17, 34, 34, 0x9C9EAE, 0x5F6175, 2);
        snprintf(t, sizeof t, "%s", act == ACT_STICK_UP ? "\xE2\x96\xB2" : act == ACT_STICK_DOWN ? "\xE2\x96\xBC" :
                                     act == ACT_STICK_LEFT ? "\xE2\x97\x80" : "\xE2\x96\xB6");
        uid_text(cx - 17, cy - 17, 34, 34, t, 16, 0, 0x2E3042, 1, 1);
    }
}

/* a key cap: the key's name in a dark rounded box, centred at cx */
static void keycap(const char* name, int cx, int cy, unsigned fg) {
    cx *= S; cy *= S;
    int w = uid_text_width(name, 21, 1, 0) + 26;
    if (w < 44) w = 44;
    uid_rect(cx - w / 2, cy - 17, w, 34, 6, 0x2B2F38, 0x8D93A0, 2);
    uid_text(cx - w / 2, cy - 17, w, 34, name, 21, 1, fg, 1, 0);
}

/* a gamepad input: face buttons as coloured discs (Xbox colours / PlayStation symbols), the rest as caps */
static void pad_icon(int in, int cx, int cy, int act) {
    (void)act;
    if (in < 0) { keycap("--", cx, cy, 0x9097A5); return; }
    const char* n = input_pad_name(in, true);
    if (in <= SDL_GAMEPAD_BUTTON_NORTH && strlen(n) > 1 && strcmp(n, "Cross") && strcmp(n, "Circle") && strcmp(n, "Square") &&
        strcmp(n, "Triangle"))                                 /* no pad to ask: the Xbox letters by position */
        n = in == SDL_GAMEPAD_BUTTON_SOUTH ? "A" : in == SDL_GAMEPAD_BUTTON_EAST ? "B" : in == SDL_GAMEPAD_BUTTON_WEST ? "X" : "Y";
    static const struct { const char* label; unsigned col; const char* glyph; int sym; } FACE[] = {
        {"A", 0x3DAF45, "A", 0}, {"B", 0xD9403C, "B", 0}, {"X", 0x2F7BD9, "X", 0}, {"Y", 0xE3BE2B, "Y", 0},
        {"Cross", 0x6E9BE0, "\xE2\x9C\x95", 1}, {"Circle", 0xE06A6A, "\xE2\x97\x8B", 1},
        {"Square", 0xD488C8, "\xE2\x96\xA1", 1}, {"Triangle", 0x3FC0A4, "\xE2\x96\xB3", 1}};
    for (unsigned i = 0; i < sizeof FACE / sizeof FACE[0]; i++)
        if (!strcmp(n, FACE[i].label)) {
            int x = cx * S, y = cy * S;
            uid_ellipse(x - 16, y - 16, 32, 32, 0x1E2128, 0x5A606C, 2);
            uid_text(x - 16, y - 16, 32, 32, FACE[i].glyph, 19, 1, FACE[i].col, 1, FACE[i].sym);
            return;
        }
    static const struct { int in; const char* cap; } CAPS[] = {
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "LB"}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "RB"}, {PAD_LT, "LT"}, {PAD_RT, "RT"},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, "LS"}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "RS"},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, "D-Pad \xE2\x96\xB2"}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, "D-Pad \xE2\x96\xBC"},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, "D-Pad \xE2\x97\x80"}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "D-Pad \xE2\x96\xB6"}};
    for (unsigned i = 0; i < sizeof CAPS / sizeof CAPS[0]; i++)
        if (CAPS[i].in == in) { keycap(CAPS[i].cap, cx, cy, 0xF2F4F8); return; }
    keycap(n, cx, cy, 0xF2F4F8);
}

static void draw(void) {
    const int W = 640 * S, H = 480 * S;
    if (!uid_begin(W, H)) return;
    int bottom = row_y(NROWS) + ROWH + 6;
    uid_rect(PX0 * S, TOP * S, (PX1 - PX0) * S, (bottom - TOP) * S, 10, 0x15181F, 0x3C4250, 2);
    uid_text((PX0 + 18) * S, (TOP + 2) * S, 120 * S, 18 * S, "BUTTON", 16, 1, 0x8A93A6, 0, 0);
    uid_text((PX0 + 150) * S, (TOP + 2) * S, 200 * S, 18 * S, "ACTION", 16, 1, 0x8A93A6, 0, 0);
    uid_text((PX1 - 190) * S, (TOP + 2) * S, 170 * S, 18 * S, g_mode == 1 ? "KEY" : "CONTROLLER", 16, 1, 0x8A93A6, 1, 0);
    for (int r = 0; r <= NROWS; r++) {
        int y = row_y(r);
        bool sel = r == g_sel;
        unsigned bg = sel ? 0x3A3220 : (r & 1) ? 0x1E222A : 0x23272F;
        uid_rect((PX0 + 6) * S, y * S, (PX1 - PX0 - 12) * S, (ROWH - 2) * S, 4, bg, sel ? 0xE8A33A : 0xFF000000u, 3);
        int cy = y + (ROWH - 2) / 2;
        if (r == NROWS) {
            uid_text((PX0 + 6) * S, y * S, (PX1 - PX0 - 12) * S, (ROWH - 2) * S, g_note[0] ? g_note : "Reset to Defaults",
                     22, 1, sel ? 0xFFD38A : 0xD7DCE5, 1, 0);
            continue;
        }
        int act = ROWS[r].act;
        gc_icon(act, PX0 + 50, cy);
        uid_text((PX0 + 150) * S, y * S, 200 * S, (ROWH - 2) * S, ROWS[r].what, 24, 1, sel ? 0xFFFFFF : 0xE3E7EE, 0, 0);
        int rx = PX1 - 105;
        if (g_capture == r) {
            uid_text((rx - 80) * S, y * S, 160 * S, (ROWH - 2) * S, g_mode == 1 ? "Press a key  (Esc: cancel)" : "Press a button  (Esc: cancel)",
                     19, 1, 0xFFB548, 1, 0);
        } else if (g_mode == 1) {
            keycap(g_key_bind[act] > 0 ? input_key_name(g_key_bind[act]) : "--", rx, cy, 0xF2F4F8);
        } else pad_icon(g_pad_bind[act], rx, cy, act);
    }
    uid_alpha_rect(0, 0, W, H, 236);
    gfx_ui_overlay(uid_end(), W, H, true);
}

/* ---- the game's button prompts (the bottom bar: BACK / BROWSE MENU / SELECT; texture 64 x 128, content hash
   bf495a2daa5c8c20, sprites from gcn/seap/controlsgcn.bin): drawn again here for the device used last and swapped
   in by the renderer (gfx_gl.c texture_for) - keyboard keys, or the gamepad's own face buttons ---- */
#define PS 4                                                   /* the sheet is drawn 4 x larger */
static void sheet_key(int x, int y, int w, int h, const char* t, bool hi) {
    uid_rect(x * PS + 2, y * PS + 2, w * PS - 4, h * PS - 4, 10, hi ? 0xF2C14E : 0x2B2F38, hi ? 0x8A6410 : 0xC9CED8, 4);
    int px = h * PS * 5 / 10;
    while (px > 12 && uid_text_width(t, px, 1, 0) > w * PS - 14) px--;
    uid_text(x * PS, y * PS, w * PS, h * PS, t, px, 1, hi ? 0x2B2000 : 0xF4F6FA, 1, 0);
}
static void sheet_face(int x, int y, int w, int h, int btn) {
    const char* n = input_pad_name(btn, true);
    static const struct { const char* label; unsigned col; const char* glyph; int sym; } FACE[] = {
        {"A", 0x3DAF45, "A", 0}, {"B", 0xD9403C, "B", 0}, {"X", 0x2F7BD9, "X", 0}, {"Y", 0xE3BE2B, "Y", 0},
        {"Cross", 0x6E9BE0, "\xE2\x9C\x95", 1}, {"Circle", 0xE06A6A, "\xE2\x97\x8B", 1},
        {"Square", 0xD488C8, "\xE2\x96\xA1", 1}, {"Triangle", 0x3FC0A4, "\xE2\x96\xB3", 1}};
    unsigned col = 0xE8EAF0; const char* g = n; int sym = 0;
    for (unsigned i = 0; i < sizeof FACE / sizeof FACE[0]; i++)
        if (!strcmp(n, FACE[i].label)) { col = FACE[i].col; g = FACE[i].glyph; sym = FACE[i].sym; }
    if (g == n) {                                              /* no pad (or no label): Xbox letters and colours */
        g = btn == SDL_GAMEPAD_BUTTON_SOUTH ? "A" : btn == SDL_GAMEPAD_BUTTON_EAST ? "B" : btn == SDL_GAMEPAD_BUTTON_NORTH ? "Y" : "X";
        col = btn == SDL_GAMEPAD_BUTTON_SOUTH ? 0x3DAF45 : btn == SDL_GAMEPAD_BUTTON_EAST ? 0xD9403C : btn == SDL_GAMEPAD_BUTTON_NORTH ? 0xE3BE2B : 0x2F7BD9;
    }
    int d = (w < h ? w : h) * PS - 4;
    int ex = x * PS + (w * PS - d) / 2, ey = y * PS + (h * PS - d) / 2;
    uid_ellipse(ex, ey, d, d, 0x1E2128, 0xC9CED8, 4);
    uid_text(ex, ey, d, d, g, d * 6 / 10, 1, col, 1, sym);
}
static void sheet_arrow(int x, int y, int w, int h, int dir, bool hi) {    /* dir 0 up 1 down 2 left 3 right */
    static const char* const G[4] = {"\xE2\x96\xB2", "\xE2\x96\xBC", "\xE2\x97\x80", "\xE2\x96\xB6"};
    uid_text(x * PS, y * PS, w * PS, h * PS, G[dir], h * PS * 8 / 10, 0, hi ? 0xE6E6FA : 0x75778F, 1, 1);
}
static void draw_prompts(int dev) {
    if (!uid_begin(64 * PS, 128 * PS)) return;
    /* sprites: A (0,0 25x27), B (0,28 19x21), Y (26,0 27x21); arrows light / dark: up (42,50) / (21,50), down
       (39,28) / (0,50) 20x18, left (20,28) / (0,69), right (19,69) / (38,69) 18x20 */
    static const struct { int x, y, w, h, dir; bool hi; } AR[] = {
        {42, 50, 20, 18, 0, true}, {21, 50, 20, 18, 0, false}, {39, 28, 20, 18, 1, true}, {0, 50, 20, 18, 1, false},
        {20, 28, 18, 20, 2, true}, {0, 69, 18, 20, 2, false}, {19, 69, 18, 20, 3, true}, {38, 69, 18, 20, 3, false}};
    if (dev == 1) {
        sheet_key(0, 0, 25, 27, "Enter", false);
        sheet_key(0, 28, 19, 21, "Esc", false);
        sheet_key(26, 0, 27, 21, "Tab", false);
        static const char* const K[4] = {"W", "S", "A", "D"};
        for (unsigned i = 0; i < sizeof AR / sizeof AR[0]; i++) sheet_key(AR[i].x, AR[i].y, AR[i].w, AR[i].h, K[AR[i].dir], AR[i].hi);
    } else {
        sheet_face(0, 0, 25, 27, SDL_GAMEPAD_BUTTON_SOUTH);
        sheet_face(0, 28, 19, 21, SDL_GAMEPAD_BUTTON_EAST);
        sheet_face(26, 0, 27, 21, SDL_GAMEPAD_BUTTON_NORTH);
        for (unsigned i = 0; i < sizeof AR / sizeof AR[0]; i++) sheet_arrow(AR[i].x, AR[i].y, AR[i].w, AR[i].h, AR[i].dir, AR[i].hi);
    }
    gfx_ui_prompts(uid_end(), 64 * PS, 128 * PS);
}

/* the remap page's pictures (ui_page.c page_draw calls it per row): the GameCube button the action is on the left of
   the banner, the key / pad button it is bound to on the right (as the old table drew them) */
static void remap_row_pics(int k, float cy, bool sel) {
    (void)sel;
    k -= remap_top();
    if (remap_trig() && (k == NROWS || k == NROWS + 1)) { pad_icon(PAD_LT, 170, (int)(cy + 0.5f), 0); pad_icon(PAD_RT, 192, (int)(cy + 0.5f), 0); return; }
    if (k < 0 || k >= NROWS) return;                           /* (Player, Device, Reset: text only) */
    int act = ROWS[k].act, y = (int)(cy + 0.5f);
    gc_icon(act, 180, y);
    if (g_capture != k) {
        if (g_mode == 1) keycap(g_key_bind[act] > 0 ? input_key_name(g_key_bind[act]) : "--", 460, y, 0xF2F4F8);
        else pad_icon(g_pad_bind[act], 460, y, act);
    }
}

/* GAS AND STICK UP ON ONE KEY (user 2026-12-29: "it should have an animated exclamation point and when you hover over it, it says ..."):
   a mark that beats beside the two rows' keys, and what it means beside the banner while the mouse is on a mark or one of the
   two rows was chosen with the keys. Drawn as the page's moving part (ui_page.c page_moving). */
#define WM_X 492.0f
static bool g_warn_tip, g_warn_keys;                          /* the text is shown; the row was chosen without the mouse */
static bool remap_clash(void) { return g_mode == 1 && g_key_bind[ACT_A] > 0 && g_key_bind[ACT_A] == g_key_bind[ACT_STICK_UP]; }
static int row_of(int act) { for (int i = 0; i < NROWS; i++) if (ROWS[i].act == act) return remap_top() + i; return -1; }
static void clash_mark(int k, float cy, bool sel) {
    (void)sel;
    const int a = row_of(ACT_STICK_UP), b = row_of(ACT_A);
    if (k == a || k == b) {
        const float t = (float)((double)(vi_time60() % 60) / 60.0), beat = t < 0.5f ? sinf(t * 2.0f * 3.14159265f) : 0.0f;
        const float r = 7.5f + 1.6f * beat; const int x = (int)((WM_X - r) * S), y = (int)((cy - r) * S), w = (int)(2 * r * S);
        uid_ellipse(x, y, w, w, beat > 0.5f ? 0xFFD040u : 0xFFB020u, 0x5A2A00u, 2);
        uid_text(x, y - 1, w, w, "!", (int)(r * 2.9f), 1, 0x5A1400u, 1, 0);
    }
    if (k == b && g_warn_tip) {
        static const char* const T[6] = {"Having Gas and Stick Up", "bound to the same key", "makes turning worse:", "Stick Up will counter", "steer."};
        const int x = 508, y = (int)(cy - 58.0f);
        uid_rect(x * S, y * S, 128 * S, 76 * S, 5 * S, 0x1E2128u, 0xFFB020u, 2);
        for (int i = 0; i < 5; i++) uid_text((x + 2) * S, (y + 5 + 13 * i) * S, 124 * S, 13 * S, T[i], 20, 1, 0xF4F0E0u, 1, 0);
    }
}

/* the two trigger rows' bars: the pull right now (green while it counts as pressed) and the row's own point on it */
#define TB_X 411.0f
#define TB_W 60.0f
static float g_tb_pull; static bool g_tb_down;
static bool trig_bar_moved(void) {                             /* read again: is it another picture? */
    const float v = input_trigger_pull(); const bool d = v * 100.0f > (float)(g_tb_down ? g_trig_release : g_trig_press);
    if (d == g_tb_down && (int)(v * TB_W * S) == (int)(g_tb_pull * TB_W * S)) return false;
    g_tb_pull = v; g_tb_down = d;
    return true;
}
static void trig_bar(int k, float cy, bool sel) {
    const int y = (int)(cy + 0.5f), at = k - remap_top() == NROWS ? g_trig_press : g_trig_release;
    const int w = (int)(TB_W * S), f = (int)(g_tb_pull * TB_W * S);
    uid_rect((int)(TB_X * S), (y - 5) * S, w, 10 * S, 2 * S, 0x2A2E44u, sel ? 0xE8F2FFu : 0x9A9AA2u, 1 * S);
    if (f > 4) uid_rect((int)(TB_X * S) + 2, (y - 5) * S + 2, f - 4, 10 * S - 4, 1 * S, g_tb_down ? 0x3CC85Au : 0x3C8CF0u, 0, 0);
    uid_rect((int)(TB_X * S + (float)at * 0.01f * TB_W * S) - 2, (y - 7) * S, 4, 14 * S, 1, sel ? 0xFFE04Au : 0xD8B070u, 0x202020u, 1);
}

/* input.c: the capture ended */
void settings_remap_dirty(void);
void ui_binding_done(bool changed) {
    g_capture = -1;
    g_note[0] = 0;
    if (changed) settings_save();
    g_dirty = true;
    settings_remap_dirty();                                    /* (the rows' texts again) */
}

/* ---- per field ---- */
static bool g_kprev[SDL_SCANCODE_COUNT];
static bool key_edge(SDL_Scancode k, const bool* ks) { return ks && ks[k] && !g_kprev[k]; }
static u32 g_padprev;
/* THE ONLINE PAUSE (user 2026-11-28: "Make the Pause menu the same in online as in single player. Resume / options /
   leave race"): in an online race Start opens these port-drawn pages over the race (it goes on: the game's own pause
   is the PSP's "quit this multiplayer game?" box). 1 Pause (Resume / Options / Leave Race), 2 Options (Video /
   Controls / Back), 3 Video, 4 Remap Controls; Esc / B / Start / the right button go back a level. Leave Race opens
   the game's quit box and answers Yes (its Yes: text id 5), so leaving works as the box always did. Ticked every
   field from vi.c (the menu buttons' hook does not run in a race). */
static int g_op, g_op_skip, g_leave;
static u64 g_leave_t, g_leave_lr;
static bool g_from_vi;
bool ui_op_open(void) { return g_op != 0 || g_leave != 0; }
void ui_op_start(void) { if (!g_op && !g_leave) { g_op = 1; g_op_skip = 2; } }
/* a held direction on the port's pages: true at the press, then after 0.4 s ten times a second (guest time) */
static bool rep_edge(int d, bool held) {
    static u64 next[4]; static bool was[4];
    if (!held) { was[d] = false; return false; }
    if (!was[d]) { was[d] = true; next[d] = g_m.cycles + (u64)CPU_HZ * 2 / 5; return true; }
    if (g_m.cycles >= next[d]) { next[d] = g_m.cycles + CPU_HZ / 10; return true; }
    return false;
}

static void call_guest(CPUState* c, u32 func, u32 a0, u32 a1) {
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = a0; c->gpr[4] = a1;
    m_call_guest(c, func);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}

static void overlay_select(int r) {
    if (r == NROWS) {
        input_bind_defaults(g_mode);
        if (g_mode == 2) input_trigger_points(34, 17);
        settings_save();
        snprintf(g_note, sizeof g_note, g_mode == 1 ? "Keyboard reset to defaults" : "Controller reset to defaults");
    } else {
        g_capture = r;
        g_note[0] = 0;
        input_capture_begin(g_mode, ROWS[r].act);
    }
    g_dirty = true;
}

void ui_page_dirty(void) { g_dirty = true; }                 /* (a setting changed elsewhere: Alt + Enter) */

/* TRACK SELECT ARROWS (user 2026-11-28: "Arrows for mouse to rotate the tracks to right or left on track select
   screen"): the race / cup selector (class 0x802BAD00) is on screen when a live button belongs to its screen (+0x18);
   then a gold arrow each side of the flag, and a click on one - or on a track left / right of the chosen one in the
   strip - is Left / Right */
/* which picker is on screen: 1 tracks (Quick Race 40 / Time Trial 21), 2 cups (Cup Challenge 41) - their screens'
   titles - or 3 characters (a live button owned by a character selector, class 0x802BA530, at its +0xC) */
static int picker_on(void) {
    for (int i = 0; i < g_nbtns; i++) {
        u32 b = g_btns[i];
        if (!btn_live(b)) continue;
        u32 id = rd32(b + 0x104), ow = rd32(b + 0x18);
        if (id == 40 || id == 21) return 1;
        if (id == 41) return 2;
        static int skip = -1; if (skip < 0) skip = getenv("SNC_PICKSCAN") != NULL;   /* (tests: the selector scan below only) */
        if (!skip && ow >= 0x8000000Cu && ow < SNC_GRAM_END && rd32(ow - 0xC) == 0x802BA530u) return 3;
    }
    /* (with profiles on the card the profile row shows a name, no text id: not registered - user 2026-11-28: "Arrows
       don't show up on character select screen". A character selector whose own buttons - its pane, character,
       profile: Button2D pointers among its first words - are on screen) */
    u32 head = 0x802BA530u + 112, n = rd32(head);
    for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 16; g++, n = rd32(n)) {
        u32 sel = n - 44;
        if (rd32(sel) != 0x802BA530u) continue;
        for (u32 o = 0x20; o < 0x300; o += 4) { u32 b = rd32(sel + o); if (b >= 0x80000000u && b < SNC_GRAM_END && btn_live(b)) return 3; }
    }
    return 0;
}
/* where the arrows are (y 300; the cup screen's at its edges: its track list is left of the flag) */
/* the character select's panel: single player the whole screen (centre 320, arrows 215 out); online each player has
   a panel of its own (two: centres about 180 / 462) - the arrows go beside this PC's own, its centre the focused
   button's (its own selector's), 105 out (user 2026-11-28: "the arrows for mouse are not on the right location. They
   should be closer to each other in online mode to not block the other player's character select area") */
static float g_cs_cx = 320.0f, g_cs_w = 215.0f;
static float g_cs_ay = 300.0f, g_cs_hy = 404.0f;   /* the arrows' height, the hat's name's */
static void cs_panel(void) {
    int net_mgr_me(void);
    g_cs_cx = 320.0f; g_cs_w = 215.0f; g_cs_ay = 300.0f; g_cs_hy = 404.0f;
    /* local multiplayer: player 1's panel (the mouse and the hat are player 1's) - the first; four players: two rows,
       its panel in the upper one (y 120..285) */
    const int lp = input_local_players();
    if (lp == 2) { g_cs_cx = 180.0f; g_cs_w = 105.0f; return; }
    if (lp > 2) { g_cs_cx = 133.0f; g_cs_w = 70.0f; if (lp == 4) { g_cs_ay = 210.0f; g_cs_hy = 294.0f; } return; }
    if (net_mgr_me() < 0) return;
    {   /* two players: the host's panel left (centre 180), the other's right (462) - by this PC's number (the focus at
           first was the host's panel's: user 2026-11-29 "on the client the arrows are on the host's character select
           area until the arrows are pressed") */
        int n = 0; u32 head = 0x802BA530u + 112, x = rd32(head);
        for (int g = 0; x != head && x >= 0x80000000u && x < SNC_GRAM_END && g < 16; g++, x = rd32(x)) n++;
        int net_mgr_players(void);
        if (net_mgr_players() == 2 || n == 2) { g_cs_cx = net_mgr_me() == 0 ? 180.0f : 462.0f; g_cs_w = 105.0f; return; }
    }
    u32 f = rd32(FOCUS_PTR);
    float x = btn_live(f) ? rdf(f + 128) : -1.0f;
    if (x > 60.0f && x < 580.0f) { g_cs_cx = x; g_cs_w = 105.0f; }
}
static int arrow_x(int pk, int k) {
    if (pk == 3) return (int)(g_cs_cx + (float)k * g_cs_w);
    return pk == 2 ? (k < 0 ? 38 : 602) : (k < 0 ? 105 : 535);
}
#define TA_Y(pk) ((pk) == 3 ? (int)g_cs_ay : 300)
#define HAT_Y g_cs_hy                                /* the hat's name under the character select panel */
/* a click there: -1 left, 1 right (the arrows; the tracks / cups / racers beside the chosen one), 2 the chosen one (A),
   0 nothing */
static int picker_at(int pk, float x, float y) {
    for (int k = -1; k <= 1; k += 2) { int cx = arrow_x(pk, k); if (x >= cx - 36 && x < cx + 36 && y >= TA_Y(pk) - 40 && y < TA_Y(pk) + 40) return k; }
    if (pk == 1 || pk == 2) {                          /* the strip: the chosen picture, the others; the flag */
        if (y >= 125 && y < 215) return x < 250 ? -1 : x >= 390 ? 1 : 2;
        if (x >= 150 && x < 490 && y >= 215 && y < 405) return 2;
    } else if (pk == 3) {                              /* the racers: the chosen one in the middle, the others beside it */
        const float mid = g_cs_w > 200.0f ? 130.0f : 62.0f;
        if (g_cs_w < 200.0f && (x < g_cs_cx - g_cs_w - 40 || x >= g_cs_cx + g_cs_w + 40)) return 0;   /* (online: another player's panel) */
        if (y >= 120 && y < 400 && x >= g_cs_cx - mid && x < g_cs_cx + mid) return 2;
        /* (a racer on a side: as that side's arrow - user 2026-11-28: "Clicking on the right side goes one character
           to the left instead of right") */
        if (y >= 120 && y < 340) return x < g_cs_cx ? -1 : 1;
    }
    return 0;
}
/* the arrows (user 2026-11-28: "a bit colorless when not highlighted, then get color and grow in size a little bit when
   highlighted. Press should make a small animation" - the yellow is the highlighted one): hot = the arrow under the
   cursor; ak / at = the arrow being pressed and how far its press is (0..1: it squashes and nudges its way, back) */
static int g_other_hat = -1; static float g_other_cx;            /* (online: the other player's hat, under its panel) */
#define SKIN_Y (HAT_Y - 24.0f)                               /* the skin's name above the hat's (a character with skins) */
static float cs_label_sc(void) { return g_cs_w < 150.0f ? 0.5f : 0.6f; }
static float cs_label_half(const char* t) {         /* (from the label's middle to its Left / Right marks) */
    float page_text_width(const char* t, float sc);
    return page_text_width(t, cs_label_sc()) * 0.5f + 14.0f;
}
/* a skin / hat line under the panel: yellow with Left / Right marks beside it while it is the step being chosen */
static struct { bool on, open; float x, y; int hat; } g_lab[4];   /* local multiplayer: the hats of players 2-4 under their panels */
static void cs_label_draw(const char* t, float cx, float cy, bool open) {
    void page_text_at(const char* t, float cx, float cy, float sc, unsigned tint);
    page_text_at(t, cx, cy, cs_label_sc(), open ? 0xFFE04A : 0xC8C8C8);   /* (solid: see-through grey was hard to read on the banner) */
    if (!open) return;
    const float half = cs_label_half(t);
    for (int k = -1; k <= 1; k += 2) {
        const char* g = k < 0 ? "\xE2\x97\x80" : "\xE2\x96\xB6";
        const int x = (int)(cx + (float)k * half);
        for (int ox = -1; ox <= 1; ox++) for (int oy = -1; oy <= 1; oy++)
            uid_text((x - 12 + ox) * S, ((int)cy - 10 + oy) * S, 24 * S, 20 * S, g, 15 * S, 0, 0x3A2008, 1, 1);
        uid_text((x - 12) * S, ((int)cy - 10) * S, 24 * S, 20 * S, g, 15 * S, 0, 0xFFC030, 1, 1);
    }
}
static void picker_draw(int pk, int hot, int ak, float at, int hat, int step, const char* skin) {
    const int W = 640 * S, H = 480 * S;
    if (!uid_begin(W, H)) return;
    if (g_other_hat > 0) {
        const char* hats_name(int h); void page_text_at(const char* t, float cx, float cy, float sc, unsigned tint);
        page_text_at(hats_name(g_other_hat), g_other_cx, HAT_Y, 0.5f, 0x78B4B4B4);
    }
    if (skin) cs_label_draw(skin, g_cs_cx, SKIN_Y, step == 1);    /* (the skin and hat steps: above) */
    if (hat >= 0) { const char* hats_name(int h); cs_label_draw(hats_name(hat), g_cs_cx, HAT_Y, step == 2); }
    for (int p = 1; p < 4; p++) if (g_lab[p].on) { const char* hats_name(int h); cs_label_draw(hats_name(g_lab[p].hat), g_lab[p].x, g_lab[p].y, g_lab[p].open); }
    for (int k = -1; k <= 1 && pk; k += 2) {
        const bool lit = hot == k || ak == k;
        float px = lit ? 53.0f : 46.0f, dx = 0;          /* (the glyph's size: a seventh bigger when lit) */
        if (ak == k && at > 0 && at < 1) { float b = sinf(3.14159265f * at); px *= 1.0f - 0.2f * b; dx = k * 7.0f * b; }
        const int cx = (int)(arrow_x(pk, k) + dx), o = (int)(px / 23.0f + 0.5f);   /* (the outline: 2 at 46) */
        const char* g = k < 0 ? "\xE2\x97\x80" : "\xE2\x96\xB6";
        for (int ox = -o; ox <= o; ox += o) for (int oy = -o; oy <= o; oy += o)       /* (a dark outline) */
            uid_text((cx - 40 + ox) * S, (TA_Y(pk) - 40 + oy) * S, 80 * S, 80 * S, g, (int)(px * S), 0, lit ? 0x3A2008 : 0x34302C, 1, 1);
        uid_text((cx - 40) * S, (TA_Y(pk) - 40) * S, 80 * S, 80 * S, g, (int)(px * S), 0, lit ? 0xFFC030 : 0xA8A49C, 1, 1);
    }
    gfx_ui_overlay(uid_end(), W, H, true);
}
/* THE ONLINE PAUSE'S SOUND PAGE (user 2026-11-28: "Audio settings don't show online"): Options > Sound (g_op 6) - Music
   Volume and Sound FX Volume (the game's own volumes: music r13-32488 = 0x803ED9B8, effects r13-32492 = 0x803ED9B4,
   as its SetMusicVolume / SetSfxVolume 0x8006EBCC / 0x8006EBA8 set them, then applied by 0x8006D4AC; the memory card
   saves store them), Sound Output (audio.c), Back */
#define VOL_MUSIC 0x803ED9B8u
#define VOL_SFX 0x803ED9B4u
/* (the game's volumes applied at most 30 times a second, the newest - every field, up to 240 a second, filled the call
   queue and the sound broke up: user 2026-11-29 "audio gets really bad when moving the sliders") */
static bool g_vol_pending;
static u64 g_vol_applied;
static bool g_bars_dirty;                     /* a volume changed: only the bars are drawn again (ui_page.c page_moving) */
static void op_volume(u32 a, int d) {
    float v = rdf(a) + 0.05f * (float)d;
    v = (float)(int)(v * 20.0f + 0.5f) / 20.0f;
    if (v < 0.0f) v = 0.0f; if (v > 1.0f) v = 1.0f;
    if (v == rdf(a)) return;
    u32 u; memcpy(&u, &v, 4); wr32(a, u);
    g_vol_pending = true; g_bars_dirty = true;
}
static void op_volume_apply_tick(void) {
    if (!g_vol_pending || g_m.cycles - g_vol_applied < (u64)CPU_HZ / 30) return;
    /* (this PC's own sound: a call here only - not in the server's context, nothing to replicate) */
    bool net_mgr_local_call_here(u32 fn, u32 a3, u32 a4, u32 a5);
    if (net_mgr_local_call_here(0x8006D4ACu, 0, 0, 0)) { g_vol_pending = false; g_vol_applied = g_m.cycles; }
}
static void op_volume_raw(u32 a, float v) {
    if (v < 0.0f) v = 0.0f; if (v > 1.0f) v = 1.0f;
    if (v == rdf(a)) return;
    u32 u; memcpy(&u, &v, 4); wr32(a, u);
    g_vol_pending = true; g_bars_dirty = true;
}
static int op_hold_dir(const bool* ks, u32 pad) {
    int d = 0;
    if ((ks && (ks[SDL_SCANCODE_LEFT] || ks[SDL_SCANCODE_A])) || (pad & 8)) d -= 1;
    if ((ks && (ks[SDL_SCANCODE_RIGHT] || ks[SDL_SCANCODE_D])) || (pad & 16)) d += 1;
    return d;
}
static void op_volume_set(u32 a, float v) {
    v = (float)(int)(v * 20.0f + 0.5f) / 20.0f;
    if (v < 0.0f) v = 0.0f; if (v > 1.0f) v = 1.0f;
    if (v == rdf(a)) return;
    u32 u; memcpy(&u, &v, 4); wr32(a, u);
    g_vol_pending = true; g_bars_dirty = true;
}
/* the Sound page's sliders (user 2026-11-29: "the sound settings volume sliders are not visible and there's an option
   that only shows the % of the setting"): under each volume row a bar as the game's - ten blue pieces up to the
   volume and a red beetle at it; the chosen row's in colour, the other's dimmed. A click or a hold on it sets it. */
#define OPB_X 245.0f
#define OPB_W 157.0f
static void op_bar(int k, float cy, bool sel) {
    if (g_op != 6 || k > 1) return;
    const float v = rdf(k == 0 ? VOL_MUSIC : VOL_SFX);
    const int y = (int)(cy + 21.0f), filled = (int)(v * 10.0f + 0.5f);
    for (int i = 0; i < 10; i++) {
        int x = (int)(OPB_X + 16.0f * (float)i);
        unsigned fill = i < filled ? (sel ? 0x3C8CF0u : 0x7C8AA4u) : (sel ? 0x2A2E44u : 0x34343Cu);
        unsigned edge = i < filled ? (sel ? 0xE8F2FFu : 0xB4B4BCu) : 0x6E7080u;
        uid_rect(x * S, (y - 6) * S, 13 * S, 12 * S, 3 * S, fill, edge, 1 * S);
    }
    const int bx = (int)(OPB_X + OPB_W * v);
    uid_ellipse((bx - 9) * S, (y - 8) * S, 18 * S, 16 * S, sel ? 0xD03A2Au : 0x9A7A78u, 0x2A1010u, 2 * S);
    uid_ellipse((bx - 3) * S, (y - 5) * S, 5 * S, 5 * S, 0x2A1010u, 0x2A1010u, 0);
    uid_ellipse((bx + 2) * S, (y + 0) * S, 5 * S, 5 * S, 0x2A1010u, 0x2A1010u, 0);
}
static void op_device(int d) {
    int audio_device_count(void), audio_device_current(void); void audio_device_choose(int k);
    int n = audio_device_count(), k = audio_device_current();
    if (n > 1) audio_device_choose((k + d + n) % n);
}
/* THE MENU SOUNDS (user 2026-11-29: "Add the same confirm sound effect that the game uses when pressing A on menu items.
   Add the closing sound effect when backing out of screens"): the game's own, from its menu sound bank (the handle at
   r13-30660, 0x801883AC): a button's press plays the sound named at its +292 - "ui_menu_activate_01.wav" - by
   0x80179714(?, button) (looked up by name 0x8006EE74, played by 0x8006EFCC(index, 0, bank)); leaving a screen plays
   the bank's sound 2 (the menu manager, 0x8017D91C). Run as this PC's own calls in the game's flow (net.c, 0xE9): the
   button here is a stand-in in registry RAM with only that name. */
#define SND_BTN 0x83FD8000u                       /* (netmgr.c's SCRATCH + 0x8000: free) */
static void op_sound(bool back) {
    bool net_mgr_local_call_here(u32 fn, u32 a3, u32 a4, u32 a5);
    if (back) { net_mgr_local_call_here(0x8006EFCCu, 2, 0, rd32((u32)g_m.cpu->gpr[13] - 30660u)); return; }
    static const char nm[] = "ui_menu_activate_01.wav";
    memset(ram(SND_BTN), 0, 0x240);
    memcpy(ram(SND_BTN + 0x200), nm, sizeof nm);
    wr32(SND_BTN + 292, SND_BTN + 0x200);
    net_mgr_local_call_here(0x80179714u, SND_BTN, SND_BTN, 0);
}
/* (Leave Race / Quit To Desktop ask first: g_op 7 / 8, Yes / No - user 2026-11-29: "add a confirm box to both the
   leave race button and the quit to desktop button") */
static void op_back(void) {
    if (g_op == 7 || g_op == 8) { g_sel = g_op == 7 ? 2 : 3; g_op = 1; }
    else if (g_op == 6) { g_sel = 2; g_op = 2; }
    else if (g_op == 3 || g_op == 4) { g_sel = g_op == 3 ? 0 : 1; g_op = 2; }
    else if (g_op == 2) { g_op = 1; g_sel = 1; }
    else g_op = 0;
    g_capture = -1; g_dirty = true;
}
static void op_act(int sel) {
    if (g_op == 1) {
        if (sel == 0) g_op = 0;
        else if (sel == 1) { g_op = 2; g_sel = 0; }
        else if (sel == 2) { g_op = 7; g_sel = 1; }             /* Leave Race? (No first) */
        else { g_op = 8; g_sel = 1; }                           /* Quit To Desktop? */
    } else if (g_op == 7 || g_op == 8) {
        if (sel == 1) { g_sel = g_op == 7 ? 2 : 3; g_op = 1; }
        else if (g_op == 7) { g_op = 0; g_leave = 1; }          /* Leave Race: ui_op_tick */
        else {                                                  /* Quit To Desktop (as the window's close) */
            fprintf(stderr, "ui: online pause: Quit To Desktop%c", 10);
            SDL_Event qe; SDL_zero(qe); qe.type = SDL_EVENT_QUIT; SDL_PushEvent(&qe);
        }
    } else if (g_op == 2) {
        if (sel == 0) { g_op = 3; g_sel = 0; }
        else if (sel == 1) { g_op = 4; g_sel = 0; }   /* (its device: input_page_player as the page opens) */
        else if (sel == 2) { g_op = 6; g_sel = 0; }
        else { g_op = 1; g_sel = 1; }
    } else if (g_op == 6) {
        if (sel == 2) op_device(1);
        else if (sel == 3) { g_op = 2; g_sel = 2; }
    }
    g_note[0] = 0; g_capture = -1; g_dirty = true;
}
/* the online pause closing (ui_op_tick): its last picture fades out - the per-field page code must not take it away
   meanwhile (user 2026-11-29: "Close animation is not showing by pressing ESC, resume or B" - the race's own page check
   hid it the field the pause closed) */
static u64 closing;
static void ui_hide(void) { if (!closing) gfx_ui_overlay(NULL, 0, 0, false); }
/* hook 0x801788A8: a button's per-frame method (the first call in a field does the work) */
void settings_remap_refresh(CPUState* c);
int settings_video_n(void); void settings_video_text(int k, char* s, size_t n); void settings_video_change(int k, int d);
void ui_button_update(CPUState* c) {
    static int dtlog = -1;                                    /* (looked up once: this runs for every button in every frame, and
                                                                 getenv here was 16 % of the game thread) */
    if (dtlog < 0) dtlog = getenv("SNC_DTLOG") != NULL;
    if (dtlog && !g_from_vi) { static u64 lf; if (vi_fields() - lf >= 60) { lf = vi_fields(); fprintf(stderr, "dtlog: field %llu button f1 %.6f%c", (unsigned long long)lf, c->fpr[1], 10); } }   /* (tests) */
    static u64 last;
    u64 f = vi_fields();
    if (f == last) return;
    last = f;
    if (!g_from_vi) settings_remap_refresh(c);                 /* (the remap rows' texts after a change) */
    static int host = -1;
    static const char* mtest;
    if (host < 0) { host = input_host(); mtest = getenv("SNC_MOUSETEST"); }
    if (!host && !mtest) return;                               /* tests without host input: nothing to do */
    {   /* the online lobby (online.c) over the MULTIPLAYER screen: it takes the keys, the pad and the mouse */
        void online_update(void); bool online_blocking(void);
        online_update();
        if (!g_from_vi) { void netmgr_lobby_frame(CPUState*); netmgr_lobby_frame(c); }   /* the game's online screens (netmgr.c) */
        if (online_blocking()) { const bool* k = SDL_GetKeyboardState(NULL); if (k) memcpy(g_kprev, k, sizeof g_kprev); return; }
    }
    /* the old lockstep sessions (tick mode, net.c): the mouse would change the game's focus by calling its code from
       here, which no tick input records - menus are pad / keyboard only there. NOT in a host / client session (every
       PC runs its own game): there it is on (user's test of Y: "Mouse doesn't work in online lobbies when selecting
       the gamemode" - this turned it off for the whole session) */
    { bool net_ticks_on(void); int net_mgr_me(void); if (net_ticks_on() && net_mgr_me() < 0) return; }
    const bool* snc_keys(void); bool ovl_wants_mouse(void); bool ovl_open(void);
    const bool* input_game_keys(void);
    const bool* ks = host ? input_game_keys() : NULL;   /* (Alt + Enter: not a confirm) */
    float mx = 0, my = 0, gx = -1, gy = -1;
    SDL_MouseButtonFlags mb = host ? SDL_GetMouseState(&mx, &my) : 0;
    if (ovl_wants_mouse()) mb = 0;                             /* the SnC tool panel has the mouse */
    static float pmx = -1, pmy = -1;
    static SDL_MouseButtonFlags pmb;
    bool has_mouse = host && gfx_window_to_game(mx, my, &gx, &gy);
    /* SNC_MOUSETEST=n:x:y:b,... (tests): from n fields into the run the mouse is at x, y (game coordinates) with
       button b held (0 none, 1 left, 2 right) */
    if (mtest) {
        static u64 f0;
        if (!f0) { f0 = f; if (getenv("SNC_MOUSELOG")) fprintf(stderr, "pagelog: mouse test from field %llu%c", (unsigned long long)f, 10); }
        char tmp[1024];
        snprintf(tmp, sizeof tmp, "%s", mtest);
        for (char* it = strtok(tmp, ","); it; it = strtok(NULL, ",")) {
            long long n; float x, y; int bb;
            if (sscanf(it, "%lld:%f:%f:%d", &n, &x, &y, &bb) == 4 && f >= f0 + (u64)n) {
                gx = x; gy = y; has_mouse = true; mx = x; my = y;
                mb = bb == 1 ? SDL_BUTTON_LMASK : bb == 2 ? SDL_BUTTON_RMASK : 0;
            }
        }
    }
    if (mtest) {   /* SNC_ALTENTER=n (tests): Alt + Enter's toggle n fields after the mouse test's start */
        static u64 f1; static const char* ae; if (!f1) { f1 = f; ae = getenv("SNC_ALTENTER"); }
        if (ae && f == f1 + (u64)atoll(ae)) {
            void settings_toggle_fullscreen(void); settings_toggle_fullscreen();   /* (what gfx_gl.c's key event calls:
                                                                                       headless tests have no window) */
        }
    }
    bool moved = mx != pmx || my != pmy;
    bool click = (mb & SDL_BUTTON_LMASK) && !(pmb & SDL_BUTTON_LMASK);
    bool rclick = (mb & SDL_BUTTON_RMASK) && !(pmb & SDL_BUTTON_RMASK);
    pmx = mx; pmy = my; pmb = mb;
    static u64 last_move;
    if (moved) last_move = vi_time60();                       /* (60ths of a second, not pictures: the rate varies) */
    /* the mouse moved or clicked: keyboard and mouse are in use (the prompts, the pickers' arrows) - user 2026-11-28:
       "moving the cursor should make the arrows appear and switch to keyboard mode" */
    if (host && has_mouse && (moved || click || rclick) && pmx >= 0) { void input_set_last_device(int); input_set_last_device(1); }
    bool race = input_race_mode() && !g_op;
    /* the prompts follow the device used last (the overlay is drawn after: the drawing code is shared) */
    static int prompt_dev;
    int dev = host ? input_last_device() : 1;
    if (!host && getenv("SNC_PROMPTDEV")) {   /* (tests) SNC_PROMPTDEV=d[,d@n...]: device d (1 keys, 2 pad), from field n */
        char tmp[256]; snprintf(tmp, sizeof tmp, "%s", getenv("SNC_PROMPTDEV"));
        for (char* it = strtok(tmp, ","); it; it = strtok(NULL, ",")) {
            int d = atoi(it); char* at = strchr(it, '@');
            if (!at || f >= (u64)atoll(at + 1)) dev = d;
        }
    }
    if (dev != prompt_dev) { prompt_dev = dev; draw_prompts(dev); g_dirty = true; }
    /* the cursor: shown in menus while the mouse is used */
    static int shown = -1;
    int want = (!race && vi_time60() - last_move < 60 * 4) || ovl_open();   /* (the SnC tool panel needs the cursor) */
    if (host && want != shown) { shown = want; if (want) SDL_ShowCursor(); else SDL_HideCursor(); }

    /* THE PORT-DRAWN PAGES (ui_page.c): Options > Video (its title, id 51) and Remap Controls (the remap title, 169)
       are game screens with only their titles; the rows are drawn here - the game's horn / flags / font - and take
       up / down / left / right / A (keys, the first pad, the mouse); B / Esc is the game's own Back. Remap Controls:
       Device (Keyboard / Controller), the actions (A waits for the new key / button), Reset to Defaults. Without the
       art (portui_art.bin missing) the old table. */
    bool page_art_ok(void);
    int pk = !page_art_ok() ? 0 : remap_title() ? 2 : video_title() ? 1 : 0;
    bool vis = pk == 0 && remap_title() != 0 && !race;           /* (the old table: no art) */
    {   /* a screen's title is live for one field as it opens, then gone for about 16 (the screen change), then for
           good: showing the page at once flashed it (user 2026-11-26) - it shows once its title has been live a few
           fields in a row (it goes at once) */
        static int cand = -1; static u64 since;        /* (60ths of a second: at a high framerate a step of the game is many fields) */
        int raw = pk ? pk : vis ? 3 : 0;
        if (raw != cand) { cand = raw; since = vi_time60(); }
        if (raw && vi_time60() - since < 3) pk = 0, vis = false;
    }
    if (g_op) { pk = g_op == 3 ? 1 : g_op == 4 ? 2 : 5; vis = false; }   /* (the online pause's pages) */
    static int shown_pk;
    if (pk != shown_pk) {
        shown_pk = pk;
        if (getenv("SNC_MOUSELOG")) fprintf(stderr, "pagelog: field %llu page %d mouse %d (%.0f %.0f)%c", (unsigned long long)f, pk, has_mouse, gx, gy, 10);
        /* (the online pause's pages choose their own row - op_back / op_act: Back from Controls is on Controls; this
           page-kind change put it on Video, user 2026-11-29) */
        if (pk == 2) g_bind_player = input_page_player(&g_mode);   /* (a local game's pause: the player who opened it) */
        if (pk) { if (!g_op) g_sel = 0; g_capture = -1; g_note[0] = 0; g_dirty = true; }
        else if (!vis) ui_hide();
        if (!pk) { void page_forget(void); page_forget(); }
    }
    if (vis != g_visible) {
        g_visible = vis;
        if (vis) { g_sel = 0; g_capture = -1; g_note[0] = 0; g_dirty = true; }
        else if (!pk) ui_hide();
    }
    {   /* Play_debug (SNC_NETMGR_LOG=1) or SNC_PICKLOG=1: what the menu code sees, when it changes (user 2026-11-28:
           "Arrows still don't show on character select screen" - not seen here: this shows why on that PC) */
        static int on = -1;
        if (on < 0) on = (getenv("SNC_NETMGR_LOG") && atoi(getenv("SNC_NETMGR_LOG")) > 0) || getenv("SNC_PICKLOG");
        if (on && (host || mtest)) {
            static int lp = -9, ld = -9, lr = -9, lpk = -9, lv = -9, lm = -9;
            int pnow = picker_on();
            if (pnow != lp || dev != ld || (int)race != lr || pk != lpk || (int)vis != lv || (int)has_mouse != lm) {
                lp = pnow; ld = dev; lr = race; lpk = pk; lv = vis; lm = has_mouse;
                fprintf(stderr, "picklog: field %llu picker %d device %d racing %d (race mode %d, pause page %d) page %d table %d mouse %d at (%.0f %.0f) focus %08X%c",
                        (unsigned long long)f, pnow, dev, (int)race, (int)input_race_mode(), g_op, pk, (int)vis, (int)has_mouse, gx, gy, rd32(FOCUS_PTR), 10);
            }
        }
    }
    u32 pad = 0;                                               /* menu directions / A from the first gamepad */
    {
        SDL_Gamepad* input_menu_pad(void);
        SDL_Gamepad* g = host ? input_menu_pad() : NULL;
        if (g) {
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) < -20000) pad |= 1;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) > 20000) pad |= 2;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH)) pad |= 4;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX) < -20000) pad |= 8;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX) > 20000) pad |= 16;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST)) pad |= 32;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START)) pad |= 64;
        }
    }
    u32 pedge = pad & ~g_padprev;
    g_padprev = pad;

    if (race) g_cs_up = false;
    if (pk) {
        const float Y0 = pk == 2 ? 124.0f : 130.0f;
        float step = pk == 1 ? 28.0f : pk == 5 ? (g_op == 6 ? 48.0f : 34.0f) : remap_step(), sc = pk == 1 ? 0.62f : pk == 5 ? 0.8f : g_mode == 2 ? 0.52f : 0.55f;
        int n = pk == 1 ? settings_video_n() : pk == 5 ? (g_op == 7 || g_op == 8 ? 2 : 4) : remap_n();   /* (controls: Player, Device, the actions, Reset; 5: the online pause's lists) */
        { static int tst = -1; if (tst < 0) { const char* e = getenv("SNC_PAGESEL"); tst = e ? atoi(e) : 0; } if (tst && g_dirty) g_sel = tst % n; }   /* (tests) */
        bool sel_only = false;                                         /* (redrawn for another chosen row, nothing else) */
        if (!input_capturing()) {
            int sel = g_sel, d = 0;
            /* (held: again after 0.4 s, 10 a second - as the game's menus, input.c menu_repeat) */
            if (rep_edge(0, (ks && (ks[SDL_SCANCODE_UP] || ks[SDL_SCANCODE_W])) || (pad & 1))) sel = (sel + n - 1) % n;
            if (rep_edge(1, (ks && (ks[SDL_SCANCODE_DOWN] || ks[SDL_SCANCODE_S])) || (pad & 2))) sel = (sel + 1) % n;
            if (key_edge(SDL_SCANCODE_LEFT, ks) || key_edge(SDL_SCANCODE_A, ks) || (pedge & 8)) d = -1;
            if (key_edge(SDL_SCANCODE_RIGHT, ks) || key_edge(SDL_SCANCODE_D, ks) || (pedge & 16)) d = 1;
            int hover = -1;
            if (has_mouse && gx >= 140 && gx < 500)
                for (int r = 0; r < n; r++) if (gy >= Y0 + step * r - step / 2 && gy < Y0 + step * r + step / 2) hover = r;
            /* (the online Sound page: a bar pressed is held by the drag until let go - user 2026-11-29: "Often while
               dragging, the selection changes to the other slider. It should lock onto the slider you clicked") */
            static int op_drag = -1;
            if (!(mb & SDL_BUTTON_LMASK) || !(pk == 5 && g_op == 6)) op_drag = -1;
            if (pk == 5 && g_op == 6 && click && hover >= 0 && hover <= 1 && gx >= OPB_X - 12 && gx < OPB_X + OPB_W + 12) op_drag = hover;
            /* (the trigger rows' bars: the same) */
            static int tb_drag = -1;
            const int tb0 = pk == 2 && remap_trig() ? remap_top() + NROWS : -9;
            if (!(mb & SDL_BUTTON_LMASK) || tb0 < 0) tb_drag = -1;
            if (tb0 >= 0 && click && (hover == tb0 || hover == tb0 + 1) && gx >= TB_X - 4 && gx < TB_X + TB_W + 4) tb_drag = hover;
            if (tb_drag >= 0) sel = tb_drag;
            else if (op_drag >= 0) sel = op_drag;
            else if (moved && hover >= 0) sel = hover;
            if (sel != g_sel) { g_sel = sel; if (!g_dirty) sel_only = true; g_dirty = true; }
            bool act = key_edge(SDL_SCANCODE_RETURN, ks) || key_edge(SDL_SCANCODE_KP_ENTER, ks) || key_edge(SDL_SCANCODE_SPACE, ks) ||
                       (pedge & 4) || (click && hover >= 0);
            /* a click on a value row's black arrow is Left / Right (user 2026-12-29: "Make black arrows to adjust settings in custom
               menus work with mouse"); elsewhere on the row it is A, as before. (the trigger rows and the Sound page's device: below) */
            if (click && hover >= 0 && (pk == 1 || (pk == 2 && hover < remap_top())) && (gx < 176 || gx >= 464)) { act = false; d = gx < 320 ? -1 : 1; }
            if (pk == 2 && remap_clash()) {
                const int wa = row_of(ACT_STICK_UP), wb = row_of(ACT_A);
                if (moved || click) g_warn_keys = false; else if (sel_only) g_warn_keys = true;
                bool on = g_warn_keys && (g_sel == wa || g_sel == wb);
                if (has_mouse && gx >= WM_X - 14 && gx < WM_X + 14)
                    for (int q = 0; q < 2; q++) { const float wy = Y0 + step * (float)(q ? wb : wa); if (gy >= wy - 11 && gy < wy + 11) on = true; }
                g_warn_tip = on;
            } else g_warn_tip = false;
            if (act || d || click || rclick) sel_only = false;
            if (getenv("SNC_MOUSELOG") && (act || d || click))       /* (tests) */
                fprintf(stderr, "pagelog: field %llu pk %d mouse (%.0f %.0f) hover %d sel %d act %d d %d%c", (unsigned long long)f, pk, gx, gy, hover, g_sel, act, d, 10);
            /* (Esc / the pad's Start: the pause key - the whole online pause closes, on any of its pages; Backspace, B,
               a right click: back one page) */
            const bool unpause = g_op && (key_edge(SDL_SCANCODE_ESCAPE, ks) || (pedge & 64));
            bool back = g_op && !unpause && (key_edge(SDL_SCANCODE_BACKSPACE, ks) || (pedge & 32) || rclick);
            bool unp = unpause;
            if (g_op_skip) { g_op_skip--; act = back = unp = false; d = 0; }   /* (the key that opened it is still down) */
            if (g_op && (unp || back)) op_sound(true);
            else if (g_op && act && !(pk == 5 && g_op == 6 && g_sel <= 1)) op_sound(false);   /* (not a click on a slider) */
            if (unp) { g_op = 0; g_capture = -1; g_dirty = true; void input_op_closed_by_pause(void); input_op_closed_by_pause(); }
            else if (back) op_back();
            else if (pk == 5 && g_op == 6 && op_drag >= 0) {
                op_volume_set(op_drag == 0 ? VOL_MUSIC : VOL_SFX, (gx - OPB_X) / OPB_W);
            }
            else if (pk == 5 && g_op == 6 && g_sel <= 1 && op_hold_dir(ks, pad) != 0) {
                /* held Left / Right (keys, d-pad, stick): moving all the while, as the game's sliders (0.02 a 60th:
                   1.2 a second of guest time) - user 2026-11-29: "can't hold left or right ... It should act the same
                   as the one in single player" */
                /* (its first field a 60th: a new press soon after the last took the time between as held - a big
                   jump, user 2026-11-29 "often the slider does a big jump forward or backwards") */
                static u64 last, lastf; const u64 now = g_m.cycles;
                double dt = lastf + 1 == f && now > last ? (double)(now - last) / CPU_HZ : 1.0 / 60.0;
                if (dt > 1.0 / 30.0) dt = 1.0 / 30.0;
                last = now; lastf = f;
                const u32 a = g_sel == 0 ? VOL_MUSIC : VOL_SFX;
                op_volume_raw(a, rdf(a) + (float)(1.2 * dt) * (float)op_hold_dir(ks, pad));
            }
            else if (pk == 5 && g_op == 6 && g_sel == 2 && (d || (click && hover >= 0))) {
                int dd = d ? d : (gx < 320 ? -1 : 1);
                if (g_sel == 0) op_volume(VOL_MUSIC, dd);
                else if (g_sel == 1) op_volume(VOL_SFX, dd);
                else op_device(dd);
                g_dirty = true;
            }
            else if (pk == 5) { if (act) op_act(g_sel); }
            else if (tb0 >= 0 && (g_sel == tb0 || g_sel == tb0 + 1)) {
                /* a point: Left / Right a percent (held: 20 a second), a click left / right of the text, or its bar dragged */
                static bool changed; static u64 held; static float acc;
                int* const p = g_sel == tb0 ? &g_trig_press : &g_trig_release; int v = *p;
                const int hd = op_hold_dir(ks, pad);
                if (tb_drag >= 0) v = (int)((gx - TB_X) / TB_W * 100.0f + 0.5f);
                else if (d) { v += d; held = g_m.cycles; acc = 0; }
                else if (click && hover == g_sel) v += gx < 320 ? -1 : 1;
                else if (hd && g_m.cycles - held > (u64)CPU_HZ * 2 / 5) {
                    acc += 20.0f / (float)vi_get_hz();
                    while (acc >= 1.0f) { v += hd; acc -= 1.0f; }
                }
                if (v != *p) {
                    if (g_sel == tb0) input_trigger_points(v, g_trig_release);
                    else input_trigger_points(g_trig_press, v);
                    if (!g_dirty) sel_only = true;                  /* (its text and bar) */
                    changed = true; g_note[0] = 0; g_dirty = true;
                } else if (changed && !hd && tb_drag < 0) { changed = false; settings_save(); }   /* (let go: kept) */
            }
            else if (act || d) {
                if (pk == 1) { settings_video_change(g_sel, act ? 2 : d); g_dirty = true; }
                else if (g_sel == remap_top() - 2) { g_bind_player = (g_bind_player + (act ? 1 : d + 4)) % 4; g_note[0] = 0; g_dirty = true; }   /* Player */
                else if (g_sel == remap_top() - 1) { g_mode = g_mode == 1 ? 2 : 1; g_note[0] = 0; g_dirty = true; }   /* Device */
                else if (act) overlay_select(g_sel == n - 1 ? NROWS : g_sel - remap_top());           /* an action (or Reset): as the old table's rows */
            }
            else if (rclick && !g_op) input_inject(GC_B, 6);
        }
        /* (the online pause's pages: an action this frame can have changed the page - its rows' count is that page's now:
           the pause has 4 rows, Options 3 - a closed page, or one that becomes Video / Controls, is drawn next frame.
           Drawing the old count read past Options' list and the game closed - user 2026-11-28: "pressing any of the
           options in the pause menu or ... the pause button to close the pause menu, it will close the game") */
        if (pk == 5 && g_dirty) {
            if (g_op == 1 || g_op == 2 || g_op == 6) n = 4;
            else if (g_op == 7 || g_op == 8) n = 2;
            else n = 0;
            step = g_op == 6 ? 48.0f : 34.0f;              /* (the page's own spacing too: the Sound page's is 48) */
        }
        if (pk == 2) {                                              /* (Device changed the rows' number) */
            n = remap_n(); step = remap_step(); sc = g_mode == 2 ? 0.52f : 0.55f;
            if (remap_trig() && trig_bar_moved()) g_bars_dirty = true;
            if (remap_clash()) {                                    /* (the mark's beat: 30 pictures a second at most) */
                static u64 at; static bool tip; const u64 t = vi_time60() / 2;
                void page_moving_width(float x1);
                if (tip != g_warn_tip || t != at) { at = t; g_bars_dirty = true; }
                page_moving_width(tip || g_warn_tip ? 640.0f : WM_X + 12.0f);
                tip = g_warn_tip;
            }
        }
        if (!g_dirty && g_bars_dirty && (pk == 2 || (pk == 5 && g_op == 6))) {     /* (only a volume changed: the bars alone) */
            bool page_redraw_moving(void);
            const u64 t0 = SDL_GetTicksNS();
            if (!page_redraw_moving()) g_dirty = true;
            else if (getenv("SNC_UITIME")) fprintf(stderr, "uitime: bars %.3f ms%c", (SDL_GetTicksNS() - t0) / 1e6, 10);   /* (tests) */
        }
        g_bars_dirty = false;
        if (g_dirty && n > 0) {
            g_dirty = false;
            char buf[16][64]; const char* rows[16]; bool arrows[16];
            for (int r = 0; r < n && r < 16; r++) {
                rows[r] = buf[r]; arrows[r] = pk == 1 || (pk == 2 && (r < remap_top() || (remap_trig() && r >= remap_top() + NROWS && r < n - 1))) || (pk == 5 && g_op == 6 && r == 2);
                if (pk == 5) {
                    static const char* const R1[4] = {"Resume", "Options", "Leave Race", "Quit To Desktop"}, *const R2[4] = {"Video", "Controls", "Sound", "Back"};
                    if (g_op == 6) {
                        if (r == 0) snprintf(buf[r], sizeof buf[r], "Music Volume");
                        else if (r == 1) snprintf(buf[r], sizeof buf[r], "Sound FX Volume");
                        else if (r == 2) { char nm[160]; void audio_device_name(int k, char* s, size_t n); int audio_device_current(void);
                                           audio_device_name(audio_device_current(), nm, sizeof nm); if (strlen(nm) > 28) { nm[25] = '.'; nm[26] = '.'; nm[27] = '.'; nm[28] = 0; }
                                           snprintf(buf[r], sizeof buf[r], "Output: %s", nm[0] ? nm : "Default"); }
                        else snprintf(buf[r], sizeof buf[r], "Back");
                    } else if (g_op == 7 || g_op == 8) snprintf(buf[r], sizeof buf[r], "%s", r == 0 ? "Yes" : "No");
                    else snprintf(buf[r], sizeof buf[r], "%s", (g_op == 1 ? R1 : R2)[r]);
                } else if (pk == 1) settings_video_text(r, buf[r], sizeof buf[r]);
                else if (r == remap_top() - 2) snprintf(buf[r], sizeof buf[r], "Player: %d", g_bind_player + 1);
                else if (r == remap_top() - 1) snprintf(buf[r], sizeof buf[r], "Device: %s", g_mode == 1 ? "Keyboard" : "Controller");
                else if (remap_trig() && r == remap_top() + NROWS) snprintf(buf[r], sizeof buf[r], "Trigger Press: %d%%", g_trig_press);
                else if (remap_trig() && r == remap_top() + NROWS + 1) snprintf(buf[r], sizeof buf[r], "Trigger Release: %d%%", g_trig_release);
                else if (r == n - 1) snprintf(buf[r], sizeof buf[r], "%s", g_note[0] ? g_note : "Reset to Defaults");
                else if (g_capture == r - remap_top())             /* (the pictures: remap_row_pics) */
                    snprintf(buf[r], sizeof buf[r], "%s", g_mode == 1 ? "Press a key (Esc)" : "Press a button (Esc)");
                else snprintf(buf[r], sizeof buf[r], "%s", ROWS[r - remap_top()].what);
            }
            void page_draw(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc,
                           void (*extra)(int k, float cy, bool sel));
            void page_title(const char* t);                    /* (the online pause's pages: no game screen, no title) */
            page_title(g_op == 1 ? "PAUSE" : g_op == 2 ? "OPTIONS" : g_op == 3 ? "VIDEO OPTIONS" : g_op == 4 ? "REMAP CONTROLS" : g_op == 6 ? "SOUND OPTIONS" :
                       g_op == 7 ? "LEAVE RACE?" : g_op == 8 ? "QUIT TO DESKTOP?" : NULL);
            void page_moving(void (*fn)(int k, float cy, bool sel), int rows, float x0, float x1, float dy0, float dy1);
            if (pk == 5 && g_op == 6) page_moving(op_bar, 2, OPB_X - 14.0f, OPB_X + OPB_W + 14.0f, 21.0f - 11.0f, 21.0f + 11.0f);
            void page_moving_from(int first);
            if (pk == 2 && remap_trig()) { page_moving(trig_bar, remap_top() + NROWS + 2, TB_X - 6.0f, TB_X + TB_W + 4.0f, -9.0f, 9.0f); page_moving_from(remap_top() + NROWS); }
            if (pk == 2 && remap_clash()) { page_moving(clash_mark, row_of(ACT_A) + 1, WM_X - 12.0f, 640.0f, -62.0f, 20.0f); page_moving_from(row_of(ACT_STICK_UP)); }
            const u64 t0 = SDL_GetTicksNS();
            void page_same_extra(bool same);
            page_same_extra(sel_only);
            page_draw(rows, arrows, n, g_sel, Y0, step, sc, pk == 2 ? remap_row_pics : NULL);
            if (getenv("SNC_UITIME")) fprintf(stderr, "uitime: page %.3f ms%c", (SDL_GetTicksNS() - t0) / 1e6, 10);   /* (tests) */
        }
    } else if (g_visible) {                                        /* the old table (no art) */
        if (!input_capturing()) {
            int sel = g_sel;
            if (key_edge(SDL_SCANCODE_UP, ks) || key_edge(SDL_SCANCODE_W, ks) || (pedge & 1)) sel = (sel + NROWS) % (NROWS + 1);
            if (key_edge(SDL_SCANCODE_DOWN, ks) || key_edge(SDL_SCANCODE_S, ks) || (pedge & 2)) sel = (sel + 1) % (NROWS + 1);
            if (sel != g_sel) { g_sel = sel; g_note[0] = 0; g_dirty = true; }
            if (key_edge(SDL_SCANCODE_RETURN, ks) || key_edge(SDL_SCANCODE_KP_ENTER, ks) || key_edge(SDL_SCANCODE_SPACE, ks) || (pedge & 4))
                overlay_select(g_sel);
            else if (rclick) input_inject(GC_B, 6);
        }
        if (g_dirty) { g_dirty = false; draw(); }
    } else if (!race) {
        /* the game's own menus */
        static u32 hovered;
        /* the row under the cursor: of the rows whose box (centre +- 180 x +- 22) holds it, the one whose centre is
           nearest vertically (menus whose rows are closer than 44 apart - the pause menu - had overlapping boxes,
           and the first one listed won: "Restart" was hard to hit) */
        u32 hit = 0;
        float best = 1e9f;
        /* the focused button is the game's global [r13 - 30792] (SetFocus 0x80178A70 stores it there); only rows of
           its screen (owner +0x18) are candidates */
        const u32 focus = rd32(FOCUS_PTR);
        const u32 owner = btn_live(focus) ? rd32(focus + 0x18) : 0;
        /* ONE FOCUSED ROW (user 2026-11-28: "the selection animation plays on both the time trial and tournament
           mode", then Back went to Tournament's mirror question): a screen keeps its buttons between visits, so Time
           Trial was still marked focused (+0x194 0x40000000) when the game type screen came back with the cursor on it,
           and the game gave Tournament its default focus beside it - an A then pressed both. Any other live button of
           the focused one's screen that still has the mark loses it as the keys' up / down do (LostFocus 0x80178D28) */
        if (owner && !g_from_vi && (rd32(focus + 0x194) & 0x40000000u))
            for (int i = 0; i < g_nbtns; i++) {
                u32 b = g_btns[i];
                if (b == focus || !btn_live(b) || rd32(b + 0x18) != owner || !(rd32(b + 0x194) & 0x40000000u)) continue;
                if (getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu extra focus %08X id %u off (focus %08X id %u)%c", (unsigned long long)f, b, rd32(b + 0x104), focus, rd32(focus + 0x104), 10);
                call_guest(c, 0x80178D28u, b, focus);
            }
        if (getenv("SNC_CHARDUMP")) {   /* (tests) the character selectors' words that change */
            static u32 snap[16][256], who[16];
            u32 head = 0x802BA530u + 112, nn = rd32(head);
            for (int g = 0; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 16; g++, nn = rd32(nn)) { u32 e = nn - 44;
                bool fresh = who[g] != e; who[g] = e;
                for (int w = 0; w < 256; w++) { u32 v = rd32(e + w * 4);
                    if (!fresh && v != snap[g][w] && w * 4 != 0x1E0 + 0x1000) fprintf(stderr, "chardump: field %llu sel %08X +%X %08X -> %08X%c", (unsigned long long)f, e, w * 4, snap[g][w], v, 10);
                    snap[g][w] = v; } } }
        if (getenv("SNC_SELDUMP")) { static u64 lasts; if (g_m.cycles - lasts > 200000000ull) { lasts = g_m.cycles;   /* (tests) the track / cup selectors */
            u32 head = 0x802BAD00u + 112, nn = rd32(head);
            for (int g = 0; nn != head && nn >= 0x80000000u && nn < SNC_GRAM_END && g < 16; g++, nn = rd32(nn)) { u32 e = nn - 44;
                fprintf(stderr, "seldump: field %llu sel %08X +18 %08X +194 %08X +1A0 %08X +1A4 %08X +230 %u +12C %u%c", (unsigned long long)f, e, rd32(e + 0x18), rd32(e + 0x194), rd32(e + 0x1A0), rd32(e + 0x1A4), rd32(e + 0x230), rd32(e + 0x12C), 10); } } }
        if (getenv("SNC_MOUSELOG")) { static u64 lastm; if (g_m.cycles - lastm > 200000000ull) { lastm = g_m.cycles;   /* (tests) */
            fprintf(stderr, "mouselog: mouse %d at (%.0f %.0f), focus %08X owner %08X%c", has_mouse, gx, gy, focus, owner, 10);
            for (int i = 0; i < g_nbtns; i++) { u32 b = g_btns[i]; if (!btn_live(b) || rd32(b + 0x18) != owner) continue;
                fprintf(stderr, "mouselog:   btn %08X id %u row %d frame %08X events %u at (%.0f %.0f)%c", b, rd32(b + 0x104), btn_row(b), rd32(b + 0x98), rd32(b + 0x12C), rdf(b + 128), rdf(b + 132), 10); } } }
        if (has_mouse && owner)
            for (int i = 0; i < g_nbtns; i++) {
                u32 b = g_btns[i];
                if (!btn_row(b) || rd32(b + 0x18) != owner) continue;
                float cx = rdf(b + 128), cy = rdf(b + 132), dy = gy > cy ? gy - cy : cy - gy;
                const float hw = dialog_btn(b) ? 46.0f : 180.0f;   /* (Yes / No side by side: each its own half) */
                if (gx >= cx - hw && gx < cx + hw && dy < 22 && dy < best) { hit = b; best = dy; }
            }
        /* after a click the focus stays put until the press is done (the game activates the row at the end of
           its press animation - moving it away then lost the selection) */
        /* the lock counts guest time (about 1 s; display fields ran out early above 60 Hz) and ends early once the
           clicked row is gone (the screen changed) */
        static u64 lock_until;
        static u32 lock_btn;
        if (lock_btn && (g_m.cycles >= lock_until || !btn_live(lock_btn))) lock_btn = 0;
        if (lock_btn) moved = false;
        /* the picker on screen: shown once it has been there a few fields in a row (gone at once). As a screen opens
           its title is live for one field, then gone for about a second (user 2026-11-28: "the arrows flicker briefly
           every time the track select screen opens") */
        int pk_now = picker_on();
        {
            static int cand = -1, n;
            if (pk_now != cand) { cand = pk_now; n = 0; }
            else if (n < 1000) n++;
            if (pk_now && n < 4) pk_now = 0;
        }
        g_cs_up = pk_now == 3;
        if (g_cs_up && !g_from_vi) cs_slots(c);
        {   /* THE SOUND OPTIONS SCREEN (above): the output row (a drop-down list - user 2026-11-28: "Drop down would be
               better") and the sliders' mouse */
            static int on_n, gone_n;
            u32 mu = 0, fx = 0;
            for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i])) { u32 id = rd32(g_btns[i] + 0x104); if (id == 32) mu = g_btns[i]; else if (id == 33) fx = g_btns[i]; }
            if (mu && fx) { gone_n = 0; if (on_n < 1000) on_n++; g_snd_mu = mu; g_snd_fx = fx; } else { on_n = 0; if (gone_n < 1000) gone_n++; }
            const int was = g_snd_on;
            if (on_n >= 4) g_snd_on = 1; else if (gone_n >= 8) g_snd_on = 0;
            void audio_device_choose(int k); int audio_device_count(void); int audio_device_current(void);
            void audio_device_name(int k, char* s, size_t n);
            static int dev_n, dev_k;
            if (g_snd_on && !was) { dev_n = audio_device_count(); dev_k = audio_device_current(); g_sd = 0; g_sd_ev = 0; g_dd = 0; }
            if (!g_snd_on) { g_sd = 0; g_sd_ev = 0; g_dd = 0; }
            else if (!g_from_vi) {
                const u32 rows[2] = {g_snd_mu, g_snd_fx};
                bool game_focus = false;
                for (int r = 0; r < 2; r++) if (btn_live(rows[r]) && (rd32(rows[r] + 0x194) & 0x40000000u)) game_focus = true;
                const bool row_hover = has_mouse && page_sound_at(gx, gy);
                const int item_hover = g_dd && has_mouse ? page_sound_item_at(gx, gy, g_dd_n) : -1;
                bool pick = (g_sd_ev & 0x10000u) != 0;
                if (!g_sd && row_hover && moved) pick = true;
                if (pick && !g_sd) {                               /* the row takes the choice: the game's rows none */
                    for (int r = 0; r < 2; r++) if (btn_live(rows[r]) && (rd32(rows[r] + 0x194) & 0x40000000u)) call_guest(c, 0x80178D28u, rows[r], rows[r]);
                    g_sd = 1; hovered = 0; game_focus = false;
                }
                else if (g_sd && game_focus && !g_dd) g_sd = 0;   /* (a game row got it: the mouse on it) */
                int d = 0, choose = -1;
                if (g_dd) {                                        /* the list is open */
                    if (moved && item_hover >= 0) g_dd_cur = item_hover;
                    if (g_sd_ev & GC_UP) g_dd_cur = (g_dd_cur + g_dd_n - 1) % g_dd_n;
                    if (g_sd_ev & GC_DOWN) g_dd_cur = (g_dd_cur + 1) % g_dd_n;
                    if (g_sd_ev & GC_A) choose = g_dd_cur;
                    if (g_sd_ev & GC_B) g_dd = 0;
                    if (click && !input_capturing()) {
                        if (item_hover >= 0) choose = item_hover;
                        else if (!row_hover) g_dd = 0;             /* (a click elsewhere: closed) */
                        else g_dd = 0;                             /* (the row again: closed) */
                        click = false;
                    }
                    if (rclick) { g_dd = 0; rclick = false; }
                    if (choose >= 0) { g_dd = 0; if (choose != dev_k) { dev_k = choose; audio_device_choose(dev_k); } }
                } else if (g_sd) {
                    if (g_sd_ev & GC_LEFT) d = -1;
                    if (g_sd_ev & GC_RIGHT) d = 1;
                    bool open = (g_sd_ev & GC_A) != 0;
                    if (row_hover && click && !input_capturing()) { open = true; click = false; }
                    u32 to = (g_sd_ev & GC_DOWN) ? g_snd_mu : (g_sd_ev & GC_UP) ? g_snd_fx : 0;   /* (Up wraps to the last) */
                    if (to && btn_live(to)) {
                        if (rd32(FOCUS_PTR) == to) wr32(FOCUS_PTR, 0);   /* (SetFocus skips the one it names: it lost the mark here) */
                        call_guest(c, 0x80178A70u, to, to);
                        g_sd = 0;
                    } else if (open) {
                        dev_n = audio_device_count();
                        g_dd_n = dev_n < 10 ? dev_n : 10;
                        for (int k = 0; k < g_dd_n; k++) audio_device_name(k, g_dd_names[k], sizeof g_dd_names[k]);
                        if (dev_k >= g_dd_n) dev_k = 0;
                        g_dd_cur = dev_k; g_dd = 1;
                    }
                }
                g_sd_ev = 0;
                if (d && dev_n > 1) { dev_k = (dev_k + d + dev_n) % dev_n; audio_device_choose(dev_k); }
                /* the sliders under the mouse (user 2026-11-28: "Make Sound and Music sliders be draggable with mouse
                   click" - "It should move with the mouse immediately and teleport to the spot where the mouse is
                   clicked on"): a press on a slider's bar (53 under its row, x 232..408 = 0..1) takes it there and
                   it follows while held; the value is set as the slider's own steps set it (+0x154 and the changed
                   mark 0x00200000 at +0x194: the game applies the volume), the mark taken off when it stops */
                static u32 drag, marked;
                /* the mouse over a slider's bar selects its row (user 2026-11-28: "Hovering the mouse over the sliders
                   should also select the row") */
                if (!g_dd && !drag && moved && has_mouse && !input_capturing())
                    for (int r = 0; r < 2; r++) {
                        u32 sl = rows[r];
                        if (!btn_live(sl) || (rd32(sl + 0x194) & 0x40000000u)) continue;
                        float by = rdf(sl + 132) + 53;
                        if (gy >= by - 18 && gy < by + 18 && gx >= 214 && gx < 426) {
                            u32 fnow = rd32(FOCUS_PTR);
                            if (btn_live(fnow) && (rd32(fnow + 0x194) & 0x40000000u)) call_guest(c, 0x80178D28u, fnow, sl);
                            if (rd32(FOCUS_PTR) == sl) wr32(FOCUS_PTR, 0);
                            call_guest(c, 0x80178A70u, sl, sl);
                            g_sd = 0; hovered = sl;
                        }
                    }
                if (!g_dd && click && !input_capturing() && has_mouse)
                    for (int r = 0; r < 2; r++) {
                        u32 sl = rows[r];
                        if (!btn_live(sl)) continue;
                        float by = rdf(sl + 132) + 53;
                        if (gy >= by - 18 && gy < by + 18 && gx >= 214 && gx < 426) {
                            drag = sl; click = false;
                            if (!(rd32(sl + 0x194) & 0x40000000u)) {
                                u32 fnow = rd32(FOCUS_PTR);
                                if (btn_live(fnow) && (rd32(fnow + 0x194) & 0x40000000u)) call_guest(c, 0x80178D28u, fnow, sl);
                                if (rd32(FOCUS_PTR) == sl) wr32(FOCUS_PTR, 0);
                                call_guest(c, 0x80178A70u, sl, sl);
                            }
                            g_sd = 0;
                        }
                    }
                /* while dragged the slider's own step (+0x158) is 0 and the direction it goes is held for it, as the
                   keys are (until 0.1 s after the cursor last moved it): the beetle turns, walks that way and the
                   slider's sound plays (user 2026-11-28: "it's not turning around and doing the movement animation.
                   Sound effect is also not playing") - while the value is the cursor's, set here */
                static u32 step_of, step_saved; static int hold_dir; static u64 hold_until, gap_until;
                if (drag && (!(mb & SDL_BUTTON_LMASK) || !btn_live(drag) || !has_mouse)) drag = 0;
                if (step_of && step_of != drag) {                  /* (let go: its step back) */
                    if (btn_live(step_of)) wr32(step_of + 0x158, step_saved);
                    step_of = 0; hold_until = 0;
                }
                if (drag && step_of != drag) { step_of = drag; step_saved = rd32(drag + 0x158); wr32(drag + 0x158, 0); }
                bool changed = false;
                if (drag) {
                    float t = (gx - 232.0f) / 176.0f;
                    t = t < 0 ? 0 : t > 1 ? 1 : t;
                    t = (float)(int)(t * 50.0f + 0.5f) / 50.0f;         /* (the slider's own steps: 0.02) */
                    const float v = rdf(drag + 0x154);
                    if (fabsf(v - t) > 0.001f) {
                        const int nd = t > v ? 1 : -1;
                        /* (turning back: the game takes a new direction only once the old one is let go - user
                           2026-11-28: "switching directions seem to break it the most" - so 3 frames of neither first) */
                        if (nd != hold_dir && g_m.cycles < hold_until) { gap_until = g_m.cycles + (u64)CPU_HZ * 3 / 60; input_inject(0, 0); }
                        hold_dir = nd; hold_until = g_m.cycles + CPU_HZ / 10;
                        u32 u; memcpy(&u, &t, 4);
                        wr32(drag + 0x154, u);
                        wr32(drag + 0x194, rd32(drag + 0x194) | 0x00200000u);
                        marked = drag; changed = true;
                    }
                    if (g_m.cycles < hold_until && g_m.cycles >= gap_until) { input_inject(hold_dir > 0 ? GC_RIGHT : GC_LEFT, 1); changed = true; }
                    else if (g_m.cycles < gap_until) changed = true;
                    moved = false;                                 /* (no hover changes while dragging) */
                }
                if (marked && !changed) {                          /* (still: the mark off, as when a key is let go) */
                    if (btn_live(marked)) wr32(marked + 0x194, rd32(marked + 0x194) & ~0x00200000u);
                    marked = 0;
                }
            }
            /* BOTH SLIDERS SHOWN (user 2026-11-28: "Make both Music and Sound FX sliders visible even when not selected
               but the one that is not selected be less colored"): a slider's bar (its +0x1B4 drawing group) is shown
               only with its row's focus: its segments (+0x1B0) and its beetle (+0x1B4) are drawing items (0x60 bytes:
               a show count +0x1A - 0x80188EF8 shows one that is hidden, 0x80188F2C hides - and its colour +0x44,
               ARGB); the other row's are shown here too, a dimmed grey, partly see-through - and hidden again as the
               screen goes */
            {   static u32 shown[4], dimmed[4];
                if (g_snd_on && !g_from_vi) {
                    const u32 rows2[2] = {g_snd_mu, g_snd_fx};
                    for (int r = 0; r < 2; r++) {
                        u32 sl = rows2[r];
                        if (!btn_live(sl)) continue;
                        if (rd32(sl + 0x194) & 0x40000000u) {         /* (its row has the focus: its colour back - the game
                                                                         never sets it, user 2026-11-29: "volume slider
                                                                         stays transparent even when the row is selected") */
                            for (int g = 0; g < 2; g++) if (dimmed[r * 2 + g]) { wr32(dimmed[r * 2 + g] + 0x44, 0xFFFFFFFFu); dimmed[r * 2 + g] = 0; }
                            continue;
                        }
                        for (int g = 0; g < 2; g++) {
                            u32 item = rd32(sl + (g ? 0x1B4u : 0x1B0u));
                            if (item < 0x80000000u || item >= SNC_GRAM_END - 0x100u) continue;
                            if ((s16)(rd32(item + 0x18) & 0xFFFF) <= 0) { call_guest(c, 0x80188EF8u, item, 0); shown[r * 2 + g] = item; }
                            wr32(item + 0x44, 0xB4A0A0ACu); dimmed[r * 2 + g] = item;
                        }
                    }
                } else if (!g_snd_on && !g_from_vi) {
                    for (int r = 0; r < 4; r++) if (dimmed[r]) { u32 it = dimmed[r]; dimmed[r] = 0; if (it >= 0x80000000u && it < SNC_GRAM_END - 0x100u) wr32(it + 0x44, 0xFFFFFFFFu); }
                    for (int r = 0; r < 4; r++) if (shown[r]) {
                        u32 bar = shown[r]; shown[r] = 0;
                        if (bar >= 0x80000000u && bar < SNC_GRAM_END - 0x200u && (s16)(rd32(bar + 0x18) & 0xFFFF) > 0) call_guest(c, 0x80188F2Cu, bar, 0);
                    }
                }
            }
            /* what the picker block below draws: the row's text and state */
            if (g_snd_on) {
                char nm[200];
                audio_device_name(dev_k, nm, sizeof nm);
                snprintf(g_snd_text, sizeof g_snd_text, "Sound Output: %s", nm[0] ? nm : "Default");
                int h = has_mouse && g_sd && page_sound_at(gx, gy) ? 1 : 0;
                g_snd_key = 1 + (g_sd ? 1 : 0) * 2 + h * 4 + g_dd * 8 + g_dd_cur * 16 + dev_k * 256;
            } else g_snd_key = 0;
        }
        if (moved && hit && hit != hovered && (hit != focus || g_sd) && !g_dd && !(rd32(hit + 0x194) & 0x09000000u)) {
            /* as up / down do: the focused button loses the focus (input 1 LostFocus 0x80178D28), then the hovered
               row gets it (input 0 SetFocus 0x80178A70). Rows the game would refuse (flags 0x09000000: disabled /
               hidden; SetFocus then hands the focus back) are left alone, so a menu is never left without its
               focused row (that lost the pad's navigation and could crash the game when the menu closed). */
            call_guest(c, 0x80178D28u, focus, hit);
            if (rd32(FOCUS_PTR) == hit) wr32(FOCUS_PTR, 0);   /* (the sound row had it: SetFocus skips the one it names) */
            call_guest(c, 0x80178A70u, hit, hit);
        }
        if (moved) hovered = hit;
        {   /* SNC_UIDUMP=1 (tests): the rows on screen (centre, focus flag) whenever that set changes */
            static int on = -1;
            static u64 sig;
            if (on < 0) on = getenv("SNC_UIDUMP") != NULL;
            if (on) {
                u64 h = 1469598103934665603ull;
                for (int i = 0; i < g_nbtns; i++)
                    if (btn_live(g_btns[i])) {
                        u32 b = g_btns[i];
                        h = (h ^ b ^ (rd32(b + 0x194) & 0x40000000u) ^ rd32(b + 128)) * 1099511628211ull;
                    }
                if (h != sig) {
                    sig = h;
                    fprintf(stderr, "UIDUMP field %llu:", (unsigned long long)f);
                    for (int i = 0; i < g_nbtns; i++)
                        if (btn_live(g_btns[i]))
                            fprintf(stderr, " [%08X id %u '%s' own %08X %.0f,%.0f%s%s]", g_btns[i], rd32(g_btns[i] + 0x104), btn_str(g_btns[i]), rd32(g_btns[i] + 0x18), rdf(g_btns[i] + 128), rdf(g_btns[i] + 132),
                                    (rd32(g_btns[i] + 0x194) & 0x40000000u) ? " F" : "",
                                    btn_row(g_btns[i]) ? "" : rd32(g_btns[i] + 0x98) ? " noev" : " noframe");
                    fputc(10, stderr);
                }
            }
        }
        {   /* the track / cup / character pickers' arrows and clicks (above) */
            static int ta_shown = -9;
            /* (local multiplayer: the arrows are player 1's - none when player 1 plays on a gamepad) */
            const bool mine = !input_own_devices() || input_player_dev(0) == -1;
            int pk2 = dev == 1 && mine ? pk_now : 0;               /* (keyboard and mouse only: with the controller no arrows) */
            if (pk2 == 3) cs_panel();
            /* the hat (any device): this PC's selector - the focused button's owner - not picked yet (+484 bit 31,
               0x8003B9FC) */
            int hshow = -1; bool hopen = false;
            g_other_hat = -1;
            {   void hats_cs_set(bool on, bool single, int left, int right); int net_mgr_me(void), hats_of_player(int p);
                int me = net_mgr_me();
                if (pk_now != 3) hats_cs_set(false, true, 0, 0);
                else if (me < 0) hats_cs_set(true, true, g_my_hat, 0);
                else hats_cs_set(true, false, me == 0 ? g_my_hat : hats_of_player(0), me == 1 ? g_my_hat : hats_of_player(1));
            }
            if (pk_now == 3) {
                static u32 my_sel;
                u32 fo = rd32(FOCUS_PTR), ow = btn_live(fo) ? rd32(fo + 0x18) : 0;
                if (ow >= 0x8000000Cu && ow < SNC_GRAM_END && rd32(ow - 0xC) == 0x802BA530u) my_sel = ow - 0xC;
                if (my_sel && rd32(my_sel) != 0x802BA530u) my_sel = 0;
                if (input_local_players()) my_sel = cs_selector(0);   /* (the focus can be on another player's panel) */
                {   /* online too: this PC's own panel = the one on pad 0 (the game gives the others -1: 0x8003B578 ->
                       0x8017AADC writes +0xC0), not the focused one. The focus starts on the HOST's panel on every PC, so
                       once the host was ready a client's panel counted as picked: no hat step, its first A went to the
                       game = ready without a hat (user 2026-12-27: "if the host selects the hat first and is ready, then
                       the clients can't select a hat because the A press to select a character on the client makes the
                       host think that the client is ready even when the client hasn't selected a hat yet") */
                    int net_mgr_me(void);
                    const int on = net_mgr_me();
                    const u32 own = on >= 0 ? cs_selector(0) : 0;
                    if (own) {
                        static u32 told;
                        if (own != my_sel && told != own && getenv("SNC_PICKLOG")) {
                            told = own;
                            fprintf(stderr, "picklog: field %llu own panel %08X (player %d), the focus is on %08X's%c", (unsigned long long)f, own, on + 1, my_sel, 10);
                        }
                        my_sel = own;
                    }
                }
                hopen = !(my_sel && (rd32(my_sel + 484) & 0x80000000u));
                /* (its +0xCC: 0x8032BE64 choosing the character, 0x8032BE70 its SELECT PROFILE list - the same selector) */
                if (my_sel && rd32(my_sel + 0xCC) == 0x8032BE70u) hopen = false;
                hshow = g_my_hat;
                {   int t = my_sel ? (int)rd32(my_sel + 0xD4) : -1;   /* (the character under the cursor: its skins) */
                    if (t != g_cs_type && getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu character %d%c", (unsigned long long)f, t, 10);
                    g_cs_type = t; }
                if (!pk2) cs_panel();
                {   int net_mgr_me(void), net_mgr_players(void), hats_of_player(int p);   /* (the other player's: two players) */
                    int me = net_mgr_me();
                    g_other_hat = me >= 0 && net_mgr_players() == 2 ? hats_of_player(1 - me) : -1;
                    g_other_cx = me == 0 ? 462.0f : 180.0f; }
                {   int net_mgr_me(void); static u64 sent;                   /* (online: told again now and then) */
                    if (net_mgr_me() >= 0 && vi_time60() - sent > 180) { sent = vi_time60(); void netmgr_send_hat(int hat); netmgr_send_hat(g_my_hat); } }
            }
            static u64 lab_shown; u64 lab_sig = 0;
            {   /* local multiplayer: the other players' hats (g_hats), and every panel's middle for the hats' models */
                void hats_cs_set_local(int n, const float* x, const int* hat), hats_set_player(int p, int h);
                const int np = pk_now == 3 ? input_local_players() : 0;
                float px[4]; int n = 0;
                for (int p = 0; p < 4; p++) {
                    const u32 e = p < np ? cs_selector(p) : 0, b = e ? rd32(e + 0xAC) : 0;   /* (its profile row: the panel's place) */
                    const bool ok = b && btn_ok(b);
                    if (p < np && n == p && ok) px[n++] = rdf(b + 128);
                    if (np) hats_set_player(p, p < np ? g_hats[p] : 0);
                    if (!p) continue;
                    const u32 fl = e ? rd32(e + 0x1E4) : 0;
                    const bool in = ok && (fl & 0x40000000u);
                    if (np && !input_player_dev(p)) g_hats[p] = 0;              /* (left: the next one starts without a hat) */
                    g_csp_open[p] = in && !(fl & 0x80000000u) && rd32(e + 0xCC) != 0x8032BE70u;
                    if (!g_csp_open[p]) g_csp_step[p] = 0;
                    g_lab[p].on = in; g_lab[p].open = g_csp_step[p] == 2; g_lab[p].hat = g_hats[p];
                    if (in) { g_lab[p].x = px[p < n ? p : 0]; g_lab[p].y = np == 4 ? rdf(b + 132) + 27.0f : 404.0f; }
                    lab_sig = lab_sig * 64 + (in ? 1 + 2 * (u64)g_hats[p] + (g_lab[p].open ? 32 : 0) : 0);
                }
                hats_cs_set_local(n == np ? np : 0, px, g_hats);
            }
            {   const bool was = g_cs_open; const int st = g_cs_step;
                g_cs_open = pk_now == 3 && hopen;
                if (!g_cs_open) g_cs_step = 0;
                static int logged = -1;
                if (getenv("SNC_PICKLOG") && (g_cs_open != was || (g_cs_open ? g_cs_step : -1) != logged)) {
                    logged = g_cs_open ? g_cs_step : -1;
                    fprintf(stderr, "picklog: field %llu character select %s, step %d (skin \"%s\", hat %d)%c", (unsigned long long)f,
                            g_cs_open ? "open" : "closed", g_cs_open ? g_cs_step : st, nmodel_outfit_now(), g_my_hat, 10);
                }
            }
            /* the skin and hat steps: the skin's name (a character with skins) and the hat's; the click on a step's
               Left / Right marks */
            const char* sk_names[12];
            const int sk_n = pk_now == 3 ? cs_skins(sk_names) : 0;
            static char sk_text[80];
            if (sk_n > 1) {
                const char* nmodel_skin_label(int type, const char* outfit);
                snprintf(sk_text, sizeof sk_text, "Skin: %s", nmodel_skin_label(g_cs_type, sk_names[cs_skin_now(sk_names, sk_n)]));
            }
            const char* sk_show = sk_n > 1 && hshow >= 0 ? sk_text : NULL;
            const int step = g_cs_open ? g_cs_step : 0;
            int lab_hit = 0;
            if (step && has_mouse) {
                const char* hats_name(int h);
                const char* lt = step == 1 ? sk_text : hats_name(g_my_hat);
                const float ly = step == 1 ? SKIN_Y : HAT_Y, half = cs_label_half(lt);
                for (int k = -1; k <= 1; k += 2)
                    if (fabsf(gx - (g_cs_cx + (float)k * half)) < 16.0f && fabsf(gy - ly) < 14.0f) lab_hit = k;
            }
            int hot = pk2 && has_mouse ? picker_at(pk2, gx, gy) : 0;
            if (step && (hot == -1 || hot == 1)) hot = 0;              /* (the character's arrows are gone meanwhile) */
            /* the main menu (its Single Player, Multiplayer and Options buttons) or the race's pause menu (Resume,
               Restart Race, Quit): the port's Quit To Desktop button at the bottom left (ui_page.c page_quit_draw). It
               shows once that screen has been up a few fields and goes only when it has been gone a while: a screen's
               buttons drop out for a field when the highlight moves (user 2026-11-28: "Exit button flickers every time
               a new menu item is highlighted") */
            static int mm_n, mm_gone, mm_on, mm_main;
            {
                int have = 0;
                for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i])) {
                    u32 id = rd32(g_btns[i] + 0x104);
                    have |= id == 12 ? 1 : id == 13 ? 2 : id == 14 ? 4 : id == 84 ? 8 : id == 85 ? 16 : id == 87 ? 32 : 0;
                }
                const bool here = (have & 7) == 7 || (have & 56) == 56;
                if (here) { mm_gone = 0; if (mm_n < 1000) mm_n++; } else { mm_n = 0; if (mm_gone < 1000) mm_gone++; }
                const int was_on = mm_on;
                if (here) mm_main = (have & 7) == 7;           /* (the version is shown on the main menu only) */
                if (mm_n >= 4) mm_on = 1;
                else if (mm_gone >= 8) mm_on = 0;
                if (mm_on != was_on && getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu Quit To Desktop %s%c", (unsigned long long)f, mm_on ? "shown" : "hidden", 10);
            }
            bool page_quit_at(float x, float y); void page_quit_draw(bool hot, float at, bool version); float gfx_ui_wide(void);
            static bool quitting; static u64 q0;
            const bool mm = !pk2 && (mm_on || quitting);
            const bool qhot = mm && ((has_mouse && page_quit_at(gx, gy)) || quitting);
            int want = pk2 ? pk2 * 4 + (hot == -1 || hot == 1 ? hot + 1 : 1) + 16 * (int)g_cs_cx : mm ? 100 + qhot + 2 * (int)(gfx_ui_wide() * 100) : g_snd_key ? 100000 + g_snd_key : -9;
            if (hshow >= 0) want = (want == -9 ? 0 : want) + 1000000 * (1 + hshow) + (hopen ? 500000 : 0) + 16 * (int)g_cs_cx + 100000 * (g_other_hat + 1)   /* (the arrow / Quit under the cursor is lit) */
                                + 10000000 * step + 30000000 * (sk_show ? 1 + cs_skin_now(sk_names, sk_n) : 0);   /* (the skin / hat step, the skin) */
            if (mm && qhot && click && !quitting && !input_capturing()) {   /* Quit: its press, then the game closes */
                quitting = true; q0 = g_m.cycles; click = false;
                fprintf(stderr, "ui: Quit To Desktop%c", 10);
            }
            float qat = quitting ? (float)((double)(g_m.cycles - q0) / ((double)CPU_HZ * 0.2)) : 1.0f;
            if (quitting && qat >= 1.0f) { SDL_Event qe; SDL_zero(qe); qe.type = SDL_EVENT_QUIT; SDL_PushEvent(&qe); qat = 1.0f; }
            /* a press of an arrow - a click on it (or beside the chosen one), or Left / Right on the keys - plays its
               press (0.2 s of guest time, redrawn every field meanwhile) */
            static int ak; static u64 a0; static bool anim_was;
            int press = 0;
            if (pk2 && click && !input_capturing()) {
                if (getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu picker %d click at (%.0f %.0f) spot %d%c", (unsigned long long)f, pk2, gx, gy, hot, 10);
                if (lab_hit) input_inject(lab_hit < 0 ? GC_LEFT : GC_RIGHT, 3);   /* (a skin / hat step's marks) */
                else if (hot == -1 || hot == 1) { input_inject(hot < 0 ? GC_LEFT : GC_RIGHT, 3); press = hot; }
                else if (hot == 2) input_inject(GC_A, 3);
                click = false;                                 /* (elsewhere on a picker: nothing) */
            }
            if (pk2 && !step && !input_capturing()) {
                if (key_edge(SDL_SCANCODE_LEFT, ks) || key_edge(SDL_SCANCODE_A, ks)) press = -1;
                if (key_edge(SDL_SCANCODE_RIGHT, ks) || key_edge(SDL_SCANCODE_D, ks)) press = 1;
            }
            if (press) { ak = press; a0 = g_m.cycles; }
            float at = ak ? (float)((double)(g_m.cycles - a0) / ((double)CPU_HZ * 0.2)) : 1.0f;
            if (at >= 1.0f) { ak = 0; at = 1.0f; }
            const bool anim = ak != 0;
            /* (an arrow's press: 120 pictures a second at most - each is drawn whole) */
            static u64 drawn_at; const bool soon = (anim || quitting) && want == ta_shown && lab_sig == lab_shown && g_m.cycles - drawn_at < CPU_HZ / 120;
            if (!soon && (want != ta_shown || lab_sig != lab_shown || anim || anim_was || quitting)) {
                drawn_at = g_m.cycles; const u64 ut0 = SDL_GetTicksNS();
                lab_shown = lab_sig;
                if (want != ta_shown && getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu arrows %s (picker %d)%c", (unsigned long long)f, pk2 ? "shown" : "hidden", pk2, 10);
                ta_shown = want;
                if (pk2 || hshow >= 0) picker_draw(step ? 0 : pk2, hot, ak, at, hshow, step, sk_show);
                else if (mm) page_quit_draw(qhot, qat, mm_main);
                else if (g_snd_key) {
                    const char* nl[10]; for (int k = 0; k < 10; k++) nl[k] = g_dd_names[k];
                    page_sound_draw(g_snd_text, g_sd != 0, (g_snd_key >> 2) & 1, g_dd != 0, nl, g_dd_n, (g_snd_key >> 8), g_dd_cur);
                }
                else ui_hide();
                if (getenv("SNC_UITIME")) fprintf(stderr, "uitime: menu %.3f ms%c", (SDL_GetTicksNS() - ut0) / 1e6, 10);   /* (tests) */
            }
            if (!soon) anim_was = anim;
        }
        if (click && !input_capturing()) {
            if (getenv("SNC_PICKLOG")) fprintf(stderr, "picklog: field %llu click at (%.0f %.0f) row %08X focus %08X%c", (unsigned long long)f, gx, gy, hit, rd32(FOCUS_PTR), 10);
            if (hit) {
                /* the clicked row is the one that acts: it takes the focus first if it has not got it (user's test of
                   Y: "sometimes selects 2 menu items at once" - a row chosen by the keys since the mouse last moved
                   got the A, the row under the cursor its press) */
                u32 fnow = rd32(FOCUS_PTR);
                if (hit != fnow && !(rd32(hit + 0x194) & 0x09000000u) && btn_live(fnow)) {
                    call_guest(c, 0x80178D28u, fnow, hit);
                    call_guest(c, 0x80178A70u, hit, hit);
                }
                float cx = rdf(hit + 128);
                u16 btn = GC_A;
                if (rd32(hit + 0x134) && gx < cx - 70) btn = GC_LEFT;
                else if (rd32(hit + 0x134) && gx > cx + 70) btn = GC_RIGHT;
                input_inject(btn, 3);                 /* (3 60ths: a press, not into the next screen) */
                lock_btn = hit; lock_until = g_m.cycles + CPU_HZ;
            }
            /* (off the rows: nothing, on every screen - user 2026-11-28: "make sure that clicking on empty space
               doesn't press A"; the pickers above take clicks on their items). The BACK / SELECT prompts at the bottom
               are not clickable (clicking them on the character select could crash the game; the right button is B) */
        }
        if (rclick && !input_capturing()) input_inject(GC_B, 6);
    }
    if (ks) memcpy(g_kprev, ks, sizeof g_kprev);
}

/* vi.c, every field: the online pause's pages (ui_button_update without its guest calls) and Leave Race's steps:
   Start for the game's quit box, Left to its Yes (No has the focus), A on it */
/* SNC_CLASSLOG=class,class (tests): instances of those classes, and the words of the first that change */
static void classlog(void) {
    static int on = -1; static u32 cls[4]; static int nc;
    if (on < 0) { const char* e = getenv("SNC_CLASSLOG"); on = e != NULL; if (e) { char t[200]; snprintf(t, sizeof t, "%s", e); for (char* it = strtok(t, ","); it && nc < 4; it = strtok(NULL, ",")) cls[nc++] = (u32)strtoul(it, NULL, 16); } }
    if (!on) return;
    static u32 snap[4][128], who[4]; static int cnt[4];
    for (int k = 0; k < nc; k++) {
        u32 head = cls[k] + 112, n = rd32(head), first = 0; int c = 0;
        for (int g = 0; n != head && n >= 0x80000000u && n < SNC_GRAM_END && g < 64; g++, n = rd32(n)) { if (!first) first = n - 44; c++; }
        if (c != cnt[k]) { cnt[k] = c; fprintf(stderr, "classlog: field %llu class %08X: %d (first %08X)%c", (unsigned long long)vi_fields(), cls[k], c, first, 10); }
        if (!first) { who[k] = 0; continue; }
        bool fresh = who[k] != first; who[k] = first;
        {   /* (tests) SNC_CLASSLOG_DEREF=off,...: the objects the instance's pointers at those offsets name, their words too */
            static int nd = -1; static u32 offs[4]; static u32 dsnap[4][4][64], dwho[4][4];
            if (nd < 0) { nd = 0; const char* d = getenv("SNC_CLASSLOG_DEREF"); if (d) { char t[100]; snprintf(t, sizeof t, "%s", d); for (char* it = strtok(t, ","); it && nd < 4; it = strtok(NULL, ",")) offs[nd++] = (u32)strtoul(it, NULL, 16); } }
            for (int q = 0; q < nd; q++) {
                u32 o = rd32(first + offs[q]);
                if (o < 0x80000000u || o >= SNC_GRAM_END - 256) continue;
                bool fr = dwho[k][q] != o; dwho[k][q] = o;
                for (int w = 0; w < 64; w++) { u32 v = rd32(o + 4u * w);
                    if (!fr && v != dsnap[k][q][w]) fprintf(stderr, "classlog: field %llu [+%X] %08X +%X %08X -> %08X%c", (unsigned long long)vi_fields(), offs[q], o, w * 4, dsnap[k][q][w], v, 10);
                    dsnap[k][q][w] = v; }
            }
        }
        for (int w = 1; w < 128; w++) { u32 v = rd32(first + 4u * w);
            if (!fresh && v != snap[k][w]) fprintf(stderr, "classlog: field %llu %08X +%X %08X -> %08X%c", (unsigned long long)vi_fields(), first, w * 4, snap[k][w], v, 10);
            snap[k][w] = v; }
    }
}
/* SNC_CLASSFILE=path (tests): "class name" lines; at fields SNC_CLASSAT=a,b the classes with instances, the second
   time only those new since the first */
static void classdiff(void) {
    static int on = -1; static u32 cls[2000]; static char nm[2000][48]; static int n; static long long at[2]; static bool had[2000];
    if (on < 0) {
        const char* e = getenv("SNC_CLASSFILE"); on = e != NULL;
        if (e) { FILE* f = fopen(e, "r"); char line[200]; while (f && n < 2000 && fgets(line, sizeof line, f)) { unsigned a; char t[48]; if (sscanf(line, "%x %47s", &a, t) == 2) { cls[n] = a; snprintf(nm[n], 48, "%s", t); n++; } } if (f) fclose(f);
                 const char* q = getenv("SNC_CLASSAT"); if (q) sscanf(q, "%lld,%lld", &at[0], &at[1]); }
    }
    if (!on) return;
    long long fnow = (long long)vi_fields();
    for (int s2 = 0; s2 < 2; s2++) if (fnow == at[s2])
        for (int k = 0; k < n; k++) {
            u32 head = cls[k] + 112, x = rd32(head); int c = 0;
            for (int g = 0; x != head && x >= 0x80000000u && x < SNC_GRAM_END && g < 64; g++, x = rd32(x)) c++;
            if (s2 == 0) had[k] = c > 0;
            else if (c > 0 && !had[k]) fprintf(stderr, "classdiff: field %lld new %08X %s x%d first %08X%c", fnow, cls[k], nm[k], c, rd32(head) - 44, 10);
        }
}
/* BOOT SCREENS SKIPPED (user 2026-11-28: "Left mouse should skip the Health And safety screen ... make it so you can
   skip unskippable health and safety screen and the activision screen"): the Health and Safety warning
   (EntityHealthAndSafetyManager, class 0x802ADBA0) and the Activision legal screen (EntityLicenseManager, 0x802AE820)
   are a fade in, a wait (the warning: until a button after a second; the legal screen: 3 s) and a fade out - state
   +0x54 (the warning 802F4550 / 802F455C / 802F4568, the legal screen 802F5720 / 802F572C / 802F5738), time left in
   the state +0x60 (float). A press - a key (not Alt / Ctrl / Shift / Tab: Alt + Enter, fast forward), a pad button or
   a left click - sends the one on screen to the end of its fade out: the next one comes the next frame. One press,
   one screen. SNC_BOOTPRESS=field,... (tests): a press at those fields. */
static u32 first_of_class(u32 cls) { u32 head = cls + 112, n = rd32(head); return n != head && n >= 0x80000000u + 44u && n < SNC_GRAM_END ? n - 44u : 0; }
static void boot_skip(void) {
    static int host = -1; static char test[256];
    if (host < 0) { host = input_host(); const char* e = getenv("SNC_BOOTPRESS"); snprintf(test, sizeof test, "%s", e ? e : ""); }
    if (!host && !test[0]) return;
    const u32 hs = first_of_class(0x802ADBA0u), lic = hs ? 0 : first_of_class(0x802AE820u);
    static bool kprev[SDL_SCANCODE_COUNT]; static u32 bprev; static bool mprev;
    bool press = false;
    if (host) {
        const bool* k = snc_keys();
        if (k) {
            for (int i = 4; i < SDL_SCANCODE_COUNT; i++) {
                if (k[i] && !kprev[i] && i != SDL_SCANCODE_LALT && i != SDL_SCANCODE_RALT && i != SDL_SCANCODE_LCTRL && i != SDL_SCANCODE_RCTRL &&
                    i != SDL_SCANCODE_LSHIFT && i != SDL_SCANCODE_RSHIFT && i != SDL_SCANCODE_TAB && !k[SDL_SCANCODE_LALT] && !k[SDL_SCANCODE_RALT]) press = true;
                kprev[i] = k[i];
            }
        }
        int n = 0; SDL_JoystickID* ids = SDL_GetGamepads(&n);
        u32 b = 0;
        for (int j = 0; j < n && j < 4; j++) { SDL_Gamepad* g = SDL_GetGamepadFromID(ids[j]); if (g) for (int q = 0; q < SDL_GAMEPAD_BUTTON_COUNT && q < 32; q++) if (SDL_GetGamepadButton(g, (SDL_GamepadButton)q)) b |= 1u << q; }
        SDL_free(ids);
        if (b & ~bprev) press = true;
        bprev = b;
        bool ovl_wants_mouse(void);
        const bool m = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK) && !ovl_wants_mouse();
        if (m && !mprev) press = true;
        mprev = m;
    }
    if (test[0]) {
        char t[256]; snprintf(t, sizeof t, "%s", test);
        for (char* it = strtok(t, ","); it; it = strtok(NULL, ",")) if ((u64)atoll(it) == vi_fields()) press = true;
    }
    if (!press || (!hs && !lic)) return;
    const u32 e = hs ? hs : lic, base = hs ? 0x802F4550u : 0x802F5720u, st = rd32(e + 0x54);
    if (st != base && st != base + 0xC && st != base + 0x18) return;          /* (not one of its states: left alone) */
    wr32(e + 0x54, base + 0x18);
    wr32(e + 0x60, 0);
    fprintf(stderr, "ui: boot: %s skipped (field %llu)%c", hs ? "Health and Safety" : "the legal screen", (unsigned long long)vi_fields(), 10);
}
/* THE HATS ON THE RACE HUD'S ICONS (user 2026-11-29: "if a player is wearing a hat, the 2D icon should have the hat
   show as well to not confuse"): a small drawing of each racer's hat on its icon (netmgr.c netmgr_hud_icons), the
   whole picture's overlay (the icons keep their distance to the left edge in widescreen, gfx_gl.c wide_2d); drawn
   again when one moves (at most 60 times a second: the icons slide when the places change, netmgr_hud_icons follows the slide) or a hat changes */
static void hat_badge(int h, float x, float y) {
    const int X = (int)(x * S), Y = (int)(y * S);
    #define R(px, py, w, hh, r, c, b) uid_rect(X + (px) * S, Y + (py) * S, (w) * S, (hh) * S, (r) * S, c, b, 1 * S)
    #define E(px, py, w, hh, c, b) uid_ellipse(X + (px) * S, Y + (py) * S, (w) * S, (hh) * S, c, b, 1 * S)
    switch (h) {
    case 1: R(-9, -16, 18, 6, 0, 0xF0BE28, 0x5A3C08);                                     /* crown */
            for (int i = -1; i <= 1; i++) uid_text(X + (i * 6 - 4) * S, Y - 25 * S, 8 * S, 10 * S, "\xE2\x96\xB2", 9 * S, 0, 0xF0BE28, 1, 1);
            E(-2, -15, 4, 4, 0xCD1E28, 0x5A0A0A); break;
    case 2: E(-13, -14, 26, 7, 0x8C582C, 0x3A2008); R(-7, -22, 14, 9, 3, 0x8C582C, 0x3A2008);   /* cowboy hat */
            R(-7, -16, 14, 2, 0, 0x5C381A, 0x5C381A); break;
    case 3: R(-11, -13, 22, 3, 1, 0x1C1A1E, 0x000000); R(-7, -27, 14, 15, 0, 0x1C1A1E, 0x000000);   /* top hat */
            R(-7, -17, 14, 3, 0, 0xCD1E28, 0xCD1E28); break;
    case 4: E(-11, -5, 10, 7, 0x16182A, 0x000000); E(1, -5, 10, 7, 0x16182A, 0x000000);      /* sunglasses */
            R(-2, -3, 4, 2, 0, 0x000000, 0x000000); break;
    case 5: E(-13, -17, 26, 9, 0x1C1A1E, 0xF0BE28); R(-6, -22, 12, 6, 3, 0x1C1A1E, 0x1C1A1E);   /* pirate hat */
            E(-2, -18, 4, 4, 0xF2F0EB, 0xF2F0EB); break;
    case 6: uid_text(X - 8 * S, Y - 32 * S, 16 * S, 22 * S, "\xE2\x96\xB2", 22 * S, 0, 0xF05AAA, 1, 1);   /* party hat */
            R(-6, -16, 12, 2, 0, 0xFCDE3C, 0xFCDE3C); E(-3, -34, 6, 6, 0xF2F0EB, 0x808080); break;
    default: break;
    }
    #undef R
    #undef E
}
static void hud_hats_tick(bool off) {
    static u64 sig_shown = 0, last_ns;
    static bool shown;
    float xy[40], depth[20]; int hat[20], n = 0, nh;              /* (nh: the race's icons; after them the finish's, smaller) */
    int netmgr_result_icons(float* xy, int* hat, int max);
    int netmgr_hud_icons(float* xy, int* hat, float* depth, int max); void netmgr_icon_probe(void);
    netmgr_icon_probe();
    if (off) { shown = false; sig_shown = 0; return; }              /* (the pause's pages have the overlay) */
    n = netmgr_hud_icons(xy, hat, depth, 8);
    {   /* the race's pause menu: the game does not draw its icons then (the widgets do not say so): the race's update
           counter stands still (online the race goes on, and so do the icons) */
        static u32 tick; static u64 since; const u32 t = rd32(0x803EE16Cu);
        bool net_in_session(void);
        if (t != tick) { tick = t; since = vi_time60(); }
        if (vi_time60() - since > 2 && !net_in_session()) n = 0;
    }
    {   /* split screen: the icons are on the middle line, which stays the picture's middle in widescreen (one player:
           at the left edge, where they keep their distance) */
        int input_local_players(void); float gfx_ui_wide(void);
        if (input_local_players()) for (int i = 0; i < n; i++) xy[2 * i] += 320.0f * (gfx_ui_wide() - 1.0f);
        nh = n; n += netmgr_result_icons(xy + 2 * n, hat + n, 12);
        for (int i = nh; i < n; i++) { depth[i] = -1.0f - i; xy[2 * i] += 320.0f * (gfx_ui_wide() - 1.0f); } }
    u64 sig = 1469598103934665603ull; bool any = false;
    for (int i = 0; i < n; i++) {                                   /* (every icon: one without a hat can cover a hat) */
        if (hat[i] > 0) any = true;
        sig = (sig ^ (u64)hat[i] ^ ((u64)(int)depth[i] << 40) ^ ((u64)(int)(xy[2 * i] * 4) << 8) ^ ((u64)(int)(xy[2 * i + 1] * 4) << 24)) * 1099511628211ull;
    }
    if (!any) { if (shown) { shown = false; sig_shown = 0; gfx_ui_overlay(NULL, 0, 0, false); } return; }
    if (shown && sig == sig_shown) return;
    const u64 now = SDL_GetTicksNS();
    static int probe = -1; if (probe < 0) probe = getenv("SNC_ICONPROBE") != NULL;   /* (tests: runs without real time) */
    if (shown && now - last_ns < 16000000ull && !probe) return;
    last_ns = now;
    static int ut = -1; if (ut < 0) ut = getenv("SNC_UITIME") != NULL;   /* (tests) */
    float gfx_ui_wide(void); void gfx_ui_overlay_full(const u8* bgra, int w, int h, bool on);
    const int W = (int)(640.0f * gfx_ui_wide() + 0.5f) * S, H = 480 * S;
    if (!uid_begin(W, H)) return;
    /* back to front, as the game draws the icons (the higher depth first): an icon that passes over another one mid
       slide (closer than a row) covers that one's hat - its circle cleared before its own hat is drawn; hats of icons
       at rest keep poking out between the rows */
    int ord[20]; for (int i = 0; i < n; i++) ord[i] = i;
    for (int a = 1; a < n; a++) for (int b = a; b > 0 && depth[ord[b]] > depth[ord[b - 1]]; b--) { int t = ord[b]; ord[b] = ord[b - 1]; ord[b - 1] = t; }
    void uid_erase_ellipse(int x, int y, int w, int h);
    for (int a = 0; a < n; a++) {
        const int i = ord[a];
        bool over = false;
        for (int b = 0; b < a && i < nh; b++) { const int j = ord[b];
            if (fabsf(xy[2 * j] - xy[2 * i]) < 10.0f && fabsf(xy[2 * j + 1] - xy[2 * i + 1]) < 36.0f) over = true; }
        if (over) { const float R = 18.5f; uid_erase_ellipse((int)((xy[2 * i] - R) * S), (int)((xy[2 * i + 1] - R) * S), (int)(2 * R * S), (int)(2 * R * S)); }
        if (hat[i] > 0) hat_badge(hat[i], xy[2 * i], xy[2 * i + 1] + (i < nh ? 0.0f : 3.0f));
    }
    gfx_ui_overlay_full(uid_end(), W, H, true);
    shown = true; sig_shown = sig;
    if (ut) fprintf(stderr, "uitime: hud hats field %llu %.3f ms%c", (unsigned long long)vi_fields(), (SDL_GetTicksNS() - now) / 1e6, 10);
}
/* (tests) SNC_VOLAT=field:music:sfx[,field:music:sfx...]: set the game's two volumes at those fields, as the sliders do */
static void vol_test_tick(void) {
    static const char* e;
    static int init;
    if (!init) { init = 1; e = getenv("SNC_VOLAT"); }
    if (!e || !*e) return;
    u64 vi_fields(void);
    unsigned long long f = strtoull(e, NULL, 10);
    if (vi_fields() < f) return;
    float m = 1.0f, s = 1.0f;
    const char* p = strchr(e, ':');
    if (p) { m = (float)atof(p + 1); p = strchr(p + 1, ':'); if (p) s = (float)atof(p + 1); }
    op_volume_raw(VOL_MUSIC, m); op_volume_raw(VOL_SFX, s);
    fprintf(stderr, "voltest: field %llu music %.2f sfx %.2f%c", f, m, s, 10);
    e = strchr(e, ',');
    if (e) e++;
}

void ui_op_tick(void) {
    classlog(); classdiff(); boot_skip(); vol_test_tick(); op_volume_apply_tick();
    {   /* (hats_tune.txt's my_hat: this PC's hat, as soon as the file says another - in a race too) */
        int hats_tune_my_hat(void); static int last = -2; int v = hats_tune_my_hat();
        if (v != last) { last = v; if (v >= 0) my_hat_set(v); } }
    {   static int pg = -2; static long long at; if (pg == -2) { const char* e = getenv("SNC_OPPAGE"); pg = -1; if (e && *e) { pg = atoi(e); const char* c = strchr(e, ':'); at = c ? atoll(c + 1) : 0; } }
        if (pg > 0 && vi_fields() >= (u64)at) { g_op = pg; g_sel = 0; g_dirty = true; pg = -1; } }   /* (tests) SNC_OPPAGE=page:field */
    /* CLOSING (user 2026-11-29: "Add a small menu animation when the pause menu gets closed in online"): the last
       picture fades out and shrinks a little about its centre over 0.16 s (gfx_gl.c draws it so: nothing drawn again)
       - the race has the controls back at once; Leave Race closes at once */
    static bool was;
    void gfx_ui_anim(float alpha, float scale);
    /* (it starts in the same call that closed it: started a tick later, the race's own page check could run between
       and take the picture away - the animation showed only sometimes, user 2026-11-29) */
    static int plog = -1; if (plog < 0) plog = getenv("SNC_PICKLOG") || (getenv("SNC_NETMGR_LOG") && atoi(getenv("SNC_NETMGR_LOG")) > 0);
    /* OPENING (user 2026-11-29: "Add a fade in animation when the pause menu opens"): faded in and grown a little to its
       size over 0.14 s - the pictures drawn meanwhile keep the fade's opacity (gfx_ui_anim_hold) */
    void gfx_ui_anim_hold(bool h);
    static u64 opening;
    if (g_op && !was) {
        closing = 0; opening = SDL_GetTicksNS() | 1;
        gfx_ui_anim_hold(true); gfx_ui_anim(0.0f, 0.95f);
    }
    if (g_op) {
        if (closing) { closing = 0; gfx_ui_anim(1.0f, 1.0f); if (plog) fprintf(stderr, "closelog: field %llu: opened again while closing%c", (unsigned long long)vi_fields(), 10); }
        was = true; g_from_vi = true; ui_button_update(g_m.cpu); g_from_vi = false;
    }
    if (opening && g_op) {
        const double t = (double)(SDL_GetTicksNS() - opening) / 140e6;
        if (t >= 1.0) { opening = 0; gfx_ui_anim(1.0f, 1.0f); gfx_ui_anim_hold(false); }
        else { const float e = (float)(t * (2.0 - t)); gfx_ui_anim(e, 0.95f + 0.05f * e); }
    }
    if (!g_op && was) {
        was = false;
        float a0 = 1.0f;
        if (opening) { const double t = (double)(SDL_GetTicksNS() - opening) / 140e6; a0 = t >= 1.0 ? 1.0f : (float)(t * (2.0 - t)); opening = 0; }
        gfx_ui_anim_hold(true);
        if (g_leave) { gfx_ui_overlay(NULL, 0, 0, false); gfx_ui_anim_hold(false); }
        else { closing = SDL_GetTicksNS() | 1; gfx_ui_anim(a0, 1.0f); }
        if (plog) fprintf(stderr, "closelog: field %llu: pause closed (%s)%c", (unsigned long long)vi_fields(), g_leave ? "leave race" : "fading", 10);
    }
    if (closing && !g_op) {
        const double t = (double)(SDL_GetTicksNS() - closing) / 160e6;
        if (t >= 1.0 || g_leave) {
            closing = 0; gfx_ui_overlay(NULL, 0, 0, false);          /* (its opacity stays 0: the next picture sets it) */
            gfx_ui_anim_hold(false);
            if (plog) fprintf(stderr, "closelog: field %llu: fade done%c", (unsigned long long)vi_fields(), 10);
        }
        else { const float e = (float)(t * (2.0 - t)); gfx_ui_anim(1.0f - e, 1.0f - 0.07f * e); }   /* (ease out) */
    }
    {   static long long la = -2; if (la == -2) { const char* e = getenv("SNC_LEAVE_AT"); la = e && *e ? atoll(e) : -1; }   /* (tests) Leave Race at that field */
        if (la >= 0 && vi_fields() == (u64)la) { g_leave = 1; fprintf(stderr, "ui: test: Leave Race%c", 10); } }
    hud_hats_tick(g_op != 0 || closing != 0 || g_leave != 0);
    if (!g_leave) return;
    /* AT ONCE (user 2026-11-28: "Leaving an online race shows the 'Are you sure' prompt ... It should leave immediately
       and not wait for the in game prompt to become visible"): Start makes the race's quit box - a new
       EntityStructureErrorMessage (class 0x802B69D0, its text id +0xF0 -1) - and its Yes is its output 1 (the race's
       quit, as the Yes button fires it from 0x80060A84): fired as soon as that box exists, before it shows. (The old
       way - wait for Yes, Left to it, A - stays behind it, if no new box is found.) */
    static u32 before[96]; static int nbefore;
    if (g_leave == 1) {
        /* (tried: the box's Yes is linked to the race's EntityStructureController input 5, but without the box that
           input does nothing - the controller acts on the box it has open; so the box is made and its Yes fired at once,
           its slide-out still seen a moment while the race closes) */
        nbefore = 0;
        u32 head = 0x802B69D0u + 112, n = rd32(head);
        for (int g = 0; n != head && n >= 0x80000000u + 44u && n < SNC_GRAM_END && g < 96; g++, n = rd32(n)) before[nbefore++] = n - 44;
        input_inject(GC_START, 3); g_leave = 2; g_leave_t = g_leave_lr = g_m.cycles; return;
    }
    if (g_leave == 2) {
        u32 head = 0x802B69D0u + 112, n = rd32(head);
        for (int g = 0; n != head && n >= 0x80000000u + 44u && n < SNC_GRAM_END && g < 128; g++, n = rd32(n)) {
            u32 e = n - 44; bool old = false;
            for (int k = 0; k < nbefore; k++) if (before[k] == e) { old = true; break; }
            if (old || rd32(e + 0xF0) != 0xFFFFFFFFu) continue;
            bool net_mgr_local_call(u32 fn, u32 a3, u32 a4, u32 a5);
            if (getenv("SNC_INPUTTRACE")) {               /* (tests) where the box's Yes (output 1) is linked */
                u32 tb = rd32(e + 56), nd = tb >= 0x80000000u && tb < SNC_GRAM_END ? rd32(tb + 8) : 0;
                for (int g = 0; nd >= 0x80000000u && nd < SNC_GRAM_END && g < 16; g++, nd = rd32(nd)) {
                    u32 t = rd32(nd - 8);
                    fprintf(stderr, "ui: quit box Yes -> entity %08X class %08X input %u%c", t, t >= 0x80000000u && t < SNC_GRAM_END ? rd32(t) : 0, rd32(nd - 4) >> 16, 10);
                }
            }
            if (net_mgr_local_call(0x8015D4BCu, e, 1, 0)) {
                g_leave = 0;
                fprintf(stderr, "ui: online pause: Leave Race - the quit box's Yes at once (%08X)%c", e, 10);
                return;
            }
        }
    }
    u32 yes = 0;
    for (int i = 0; i < g_nbtns; i++) if (btn_live(g_btns[i]) && rd32(g_btns[i] + 0x104) == 5) yes = g_btns[i];
    if (yes && g_m.cycles - g_leave_t > CPU_HZ / 4) {
        if (rd32(yes + 0x194) & 0x40000000u) { input_inject(GC_A, 3); g_leave = 0; fprintf(stderr, "ui: online pause: Leave Race - the quit box's Yes%c", 10); return; }
        if (g_m.cycles - g_leave_lr > CPU_HZ / 4) { input_inject(GC_LEFT, 3); g_leave_lr = g_m.cycles; }
    }
    if (g_m.cycles - g_leave_t > (u64)CPU_HZ * 5) { g_leave = 0; fprintf(stderr, "ui: online pause: Leave Race - no quit box came%c", 10); }
}
