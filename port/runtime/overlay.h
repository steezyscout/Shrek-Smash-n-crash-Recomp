/* The SnC tool overlay (overlay.cpp: Dear ImGui panel; tool.c: the features). */
#ifndef SNC_OVERLAY_H
#define SNC_OVERLAY_H
#include <SDL3/SDL.h>
#include <stdbool.h>

void ovl_event(const SDL_Event* e);                 /* game thread (gfx_poll): an SDL event for the panel */
bool ovl_frame(SDL_Window* win, int dw, int dh);    /* GL thread, before the picture is shown: true = drawn */
bool ovl_open(void);                                /* the panel is open */
bool ovl_wants_mouse(void);                         /* the panel takes the mouse (the game's menus must not) */
const bool* snc_keys(void);                         /* the keyboard for the game: all released while the panel types */
void glViewport_wrap(int w, int h);                 /* gfx_gl.c: viewport + default framebuffer for the panel */

/* tool.c */
void tool_tick(void);                               /* GL thread, every shown frame (panel open or not) */
void tool_panel(void);                              /* GL thread, inside an ImGui frame */
void tool_photo_toggle(void);                       /* F2: photo mode on / off (tool_photo.c) */
const bool* tool_photo_game_keys(const bool* k);    /* the keys the game sees: photo mode's flying keys taken out */
bool ovl_wants_keys(void);                          /* the open panel is typing: no keys for anything else */
bool hud_wanted(void);                              /* tool_hud.c: the tool's HUD is on (ImGui frames without the panel) */
void hud_draw(float px, float py, float pw, float ph, float w43);
void gfx_picture_rect(int dw, int dh, float r[5]);  /* gfx_gl.c: the game picture in the window (x, y from the top, w, h, 4:3 width) */

/* the panel's widgets (overlay.cpp) */
bool ui_begin(const char* title, float x, float y, float w, float h);
void ui_end(void);
bool ui_header(const char* label, bool open);
bool ui_tabs_begin(const char* id);                 /* a row of tabs; ui_tabs_end only when it returned true */
void ui_tabs_end(void);
bool ui_tab(const char* label);                     /* true: this tab is shown (then ui_tab_end) */
void ui_tab_end(void);
void ui_disabled_begin(bool disabled);              /* greyed out, not clickable, until ui_disabled_end */
void ui_disabled_end(void);
void ui_indent(void);
void ui_unindent(void);
bool ui_check(const char* label, bool* v);
bool ui_radio(const char* label, int* v, int value);
bool ui_slider_f(const char* label, float* v, float lo, float hi, const char* fmt);
bool ui_slider_i(const char* label, int* v, int lo, int hi);
bool ui_button(const char* label);
bool ui_input_text(const char* label, char* buf, int size);
void ui_same_line(void);
void ui_separator(void);
void ui_text(const char* s);
void ui_text_dim(const char* s);
void ui_tooltip(const char* s);
void ui_colored(unsigned rgb, const char* s);
#endif
