/* THE SNC TOOL OVERLAY (user 2026-11-22: "a build of the game that has the SnC tool built in as an overlay that can be
   opened and closed during the race ... like reshade's overlay"): Dear ImGui (thirdparty/imgui, v1.91.8, MIT) in
   the port's own window, F1 opens / closes it; the game runs on. The tool's features (shrek_collision_tools,
   README "Fast tint") are drawn by the port itself - the Dolphin tool injected PowerPC code and display lists,
   which a recompiled game cannot run - so each feature lives in tool_*.c and this file is only the panel.

   Threads: SDL's events are polled on the game thread (gfx_poll) and queued here (ovl_event); the GL thread drains
   them into ImGui and draws the panel over the finished picture just before it is shown (ovl_frame, gfx_gl.c).
   While the panel is open and ImGui wants the keyboard / mouse, the game's keyboard and mouse readers see nothing
   (snc_keys / ovl_wants_mouse): pads still drive. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "backends/imgui_impl_sdl3.h"

extern "C" {
#include "overlay.h"
}

static SDL_Mutex* g_qmx;
static SDL_Event g_q[256];
static int g_qn;
static bool g_ready, g_open;
static volatile bool g_want_kbd, g_want_mouse, g_open_flag;
static bool g_zero_keys[SDL_SCANCODE_COUNT];

extern "C" void ovl_event(const SDL_Event* e) {
    if (!g_qmx) g_qmx = SDL_CreateMutex();
    SDL_LockMutex(g_qmx);
    if (g_qn < 256) g_q[g_qn++] = *e;
    SDL_UnlockMutex(g_qmx);
}

extern "C" bool ovl_open(void) { return g_open_flag; }
extern "C" bool ovl_wants_mouse(void) { return g_open_flag && g_want_mouse; }
extern "C" bool ovl_wants_keys(void) { return g_open_flag && g_want_kbd; }
extern "C" const bool* input_keytest(const bool* k);
extern "C" const bool* snc_keys(void) {
    if (g_open_flag && g_want_kbd) return g_zero_keys;
    return input_keytest(tool_photo_game_keys(SDL_GetKeyboardState(NULL)));     /* (photo mode flies the camera with W A S D ...) */
}

static void init(SDL_Window* win) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = getenv("SNC_OVLTEST") ? NULL : "snc_overlay.ini";   /* (tests leave the player's layout alone) */
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;        /* the port shows / hides the cursor (ui.c) */
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 6; st.FrameRounding = 4; st.GrabRounding = 4;
    st.Colors[ImGuiCol_WindowBg].w = 0.92f;
    ImGui_ImplSDL3_InitForOpenGL(win, SDL_GL_GetCurrentContext());
    ImGui_ImplOpenGL3_Init("#version 330 core");
    g_ready = true;
}

extern "C" bool ovl_frame(SDL_Window* win, int dw, int dh) {
    if (!g_ready) init(win);
    /* the events since the last frame; F1 opens / closes */
    SDL_Event ev[256];
    int n = 0;
    if (g_qmx) {
        SDL_LockMutex(g_qmx);
        n = g_qn; memcpy(ev, g_q, sizeof(SDL_Event) * (size_t)n); g_qn = 0;
        SDL_UnlockMutex(g_qmx);
    }
    for (int i = 0; i < n; i++) {
        if (ev[i].type == SDL_EVENT_KEY_DOWN && ev[i].key.scancode == SDL_SCANCODE_F1 && !ev[i].key.repeat) {
            g_open = !g_open;
            continue;
        }
        if (ev[i].type == SDL_EVENT_KEY_DOWN && ev[i].key.scancode == SDL_SCANCODE_F2 && !ev[i].key.repeat) {
            tool_photo_toggle();                                   /* photo mode on / off (tool_photo.c) */
            continue;
        }
        if (g_open) ImGui_ImplSDL3_ProcessEvent(&ev[i]);
    }
    g_open_flag = g_open;
    tool_tick();                                                  /* the features' per-frame work (tool.c) */
    bool hud = hud_wanted();
    if (!g_open && !hud) { g_want_kbd = g_want_mouse = false; return false; }
    ImGuiIO& io = ImGui::GetIO();
    io.FontGlobalScale = dh >= 1400 ? 1.75f : dh >= 1000 ? 1.4f : dh >= 700 ? 1.15f : 1.0f;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    {   float r[5]; gfx_picture_rect(dw, dh, r);                  /* the tool's HUD over the game picture (tool_hud.c) */
        hud_draw(r[0], r[1], r[2], r[3], r[4]); }
    if (g_open) tool_panel();                                     /* the panel (tool.c, through overlay.h's ImGui calls) */
    ImGui::Render();
    g_want_kbd = g_open && io.WantCaptureKeyboard;
    g_want_mouse = g_open && io.WantCaptureMouse;
    glViewport_wrap(dw, dh);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    return true;
}

/* ---- the panel's widgets for C (tool.c): thin wrappers over ImGui ---- */
extern "C" {
static ImU32 col32(unsigned rgba) { return IM_COL32(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255); }
/* the tool's HUD (tool_hud.c): behind the panel, window pixels */
void ui_hud_rect(float x0, float y0, float x1, float y1, unsigned rgba) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1), ImVec2(x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0), col32(rgba));
}
void ui_hud_text(float x, float y, float size, unsigned rgba, const char* s) {
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    float o = size >= 20 ? 2.0f : 1.0f;
    d->AddText(nullptr, size, ImVec2(x + o, y + o), IM_COL32(0, 0, 0, (rgba & 255) * 3 / 4), s);
    d->AddText(nullptr, size, ImVec2(x, y), col32(rgba), s);
}
float ui_hud_text_w(float size, const char* s) { return ImGui::GetFont()->CalcTextSizeA(size, 1e9f, 0, s).x; }
bool ui_begin(const char* title, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_FirstUseEver);
    const float s = ImGui::GetIO().FontGlobalScale, dh = ImGui::GetIO().DisplaySize.y;
    w *= s; h *= s;
    if (h > dh - 2 * y) h = dh - 2 * y;                           /* fits the window (it scrolls) */
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(1e9f, 1e9f));   /* never narrower: the tabs fit (an older
                                                                    snc_overlay.ini may keep a narrower size) */
    return ImGui::Begin(title);
}
void ui_end(void) { ImGui::End(); }
bool ui_header(const char* label, bool open) {
    static int all = -1;                                         /* tests: SNC_OVLTEST=all opens every section */
    if (all < 0) { const char* e = getenv("SNC_OVLTEST"); all = e && !strcmp(e, "all"); }
    return ImGui::CollapsingHeader(label, open || all ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}
bool ui_tabs_begin(const char* id) { return ImGui::BeginTabBar(id, ImGuiTabBarFlags_FittingPolicyResizeDown); }
void ui_tabs_end(void) { ImGui::EndTabBar(); }
bool ui_tab(const char* label) {
    static const char* sel = (const char*)-1;                     /* tests: SNC_OVLTAB=<tab label> shows that tab */
    if (sel == (const char*)-1) sel = getenv("SNC_OVLTAB");
    return ImGui::BeginTabItem(label, NULL, sel && !strcmp(sel, label) ? ImGuiTabItemFlags_SetSelected : 0);
}
void ui_tab_end(void) { ImGui::EndTabItem(); }
void ui_disabled_begin(bool disabled) { ImGui::BeginDisabled(disabled); }
void ui_disabled_end(void) { ImGui::EndDisabled(); }
void ui_indent(void) { ImGui::Indent(); }
void ui_unindent(void) { ImGui::Unindent(); }
bool ui_check(const char* label, bool* v) { return ImGui::Checkbox(label, v); }
bool ui_radio(const char* label, int* v, int value) { return ImGui::RadioButton(label, v, value); }
bool ui_slider_f(const char* label, float* v, float lo, float hi, const char* fmt) { return ImGui::SliderFloat(label, v, lo, hi, fmt); }
bool ui_slider_i(const char* label, int* v, int lo, int hi) { return ImGui::SliderInt(label, v, lo, hi); }
bool ui_button(const char* label) { return ImGui::Button(label); }
bool ui_input_text(const char* label, char* buf, int size) { return ImGui::InputText(label, buf, (size_t)size); }
void ui_same_line(void) { ImGui::SameLine(); }
void ui_separator(void) { ImGui::Separator(); }
void ui_text(const char* s) { ImGui::TextUnformatted(s); }
void ui_text_dim(const char* s) { ImGui::TextDisabled("%s", s); }
void ui_tooltip(const char* s) { if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", s); }
void ui_colored(unsigned rgb, const char* s) {
    ImGui::TextColored(ImVec4(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, 1), "%s", s);
}
}
