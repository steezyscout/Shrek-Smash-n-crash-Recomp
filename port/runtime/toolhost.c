/* The player build's side of the drop-in SnC tool (toolapi.h): the tool functions the rest of the runtime calls,
   forwarding to snc_tool.dll when one was loaded from mods/ (else what the player build always did: nothing).

   At start (harness.c, after mods_prepare): every folder in mods/ (SNC_MODS=<dir> another folder, "none" = none) is
   searched for a .dll exporting snc_tool_init; the first that takes this program's API version is the tool. The
   online player build loads none. */
#include "machine.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "gfx.h"
#include "tool.h"
#include "toolapi.h"

ToolSettings g_tool = {.tint = TINT_OFF, .game_ui = true, .boost_fov = true, .bump_shake = true};
bool g_tool_wholemap_on;

static SncToolPlugin g_pl;
static bool g_have;

const ToolGeom* tool_geom(void) { return g_have ? (const ToolGeom*)g_pl.geom() : NULL; }
const ToolOver* tool_over(void) { return g_have ? (const ToolOver*)g_pl.over() : NULL; }
void tool_tick(void) { if (g_have) g_pl.tick(); }
void tool_cam_end(CPUState* c) { if (g_have) g_pl.cam_end(c); }
bool tool_hook(CPUState* c, u32 a) { return g_have && g_pl.hook(c, a); }
void tool_forward(u32 data) { if (g_have) g_pl.forward(data); }
void tool_photo_pad(u16* b, u8* sx, u8* sy, u8* cx, u8* cy, u8* tl, u8* tr) { if (g_have) g_pl.photo_pad(b, sx, sy, cx, cy, tl, tr); }
void ovl_event(const SDL_Event* e) { if (g_have) g_pl.ovl_event(e); }
bool ovl_frame(SDL_Window* win, int dw, int dh) { return g_have && g_pl.ovl_frame(win, dw, dh); }
bool ovl_open(void) { return g_have && g_pl.ovl_open(); }
bool ovl_wants_mouse(void) { return g_have && g_pl.ovl_wants_mouse(); }
/* SNC_KEYTEST=field:scancode:fields,... (tests, with SNC_HOSTINPUT=1): keys held as if pressed, from that field */
static const bool* keytest(const bool* k) {
    static int on = -1; static char spec[1024];
    if (on < 0) { const char* e = getenv("SNC_KEYTEST"); on = e != NULL; if (e) snprintf(spec, sizeof spec, "%s", e); }
    if (!on || !k) return k;
    static bool cp[SDL_SCANCODE_COUNT];
    memcpy(cp, k, sizeof cp);
    unsigned long long f = (unsigned long long)vi_fields();
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", spec);
    for (char* it = strtok(tmp, ","); it; it = strtok(NULL, ",")) {
        unsigned long long at; int sc, n;
        if (sscanf(it, "%llu:%d:%d", &at, &sc, &n) == 3 && f >= at && f < at + (unsigned long long)n && sc > 0 && sc < SDL_SCANCODE_COUNT) cp[sc] = true;
    }
    return cp;
}
const bool* snc_keys(void) { return keytest(g_have ? g_pl.keys() : SDL_GetKeyboardState(NULL)); }

#if defined(_WIN32) && !defined(SNC_ONLINE)
extern u32 g_game_frame;
void gfx_picture_rect(int dw, int dh, float r[5]);
void gfxq_tool(const void* cam, u32 bytes);
void glViewport_wrap(int w, int h);
bool net_in_session(void);
void snc_gx_gather32(CPUState* c, u32 v);
void snc_gx_gather8(CPUState* c, u32 v);
static void call_guest(void* c, uint32_t f) { m_call_guest((CPUState*)c, f); }
static void gather32(void* c, uint32_t v) { snc_gx_gather32((CPUState*)c, v); }
static void gather8(void* c, uint32_t v) { snc_gx_gather8((CPUState*)c, v); }
static void picture_rect(int dw, int dh, float r[5]) { gfx_picture_rect(dw, dh, r); }
static void q_tool(const void* cam, uint32_t bytes) { gfxq_tool(cam, bytes); }

static bool try_dll(const char* path) {
    HMODULE h = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) return false;
    SncToolInit init = (SncToolInit)(void*)GetProcAddress(h, "snc_tool_init");
    if (!init) { FreeLibrary(h); return false; }
    static const SncToolHost host = {
        .api = SNC_TOOL_API, .size = sizeof(SncToolHost), .m = &g_m, .game_frame = &g_game_frame, .game_ram = &g_game_ram,
        .gfx_on = &g_gfx_on, .tool = &g_tool, .wholemap_on = &g_tool_wholemap_on, .tool_size = sizeof(ToolSettings),
        .gfx_picture_rect = picture_rect, .gfxq_tool = q_tool, .glViewport_wrap = glViewport_wrap,
        .m_call_guest = call_guest, .net_in_session = net_in_session, .gx_gather32 = gather32, .gx_gather8 = gather8};
    SncToolPlugin p;
    memset(&p, 0, sizeof p);
    int v = init(&host, &p);
    if (v != SNC_TOOL_API || p.api != SNC_TOOL_API || p.size != sizeof p) {
        fprintf(stderr, "tool: %s is for another version of the port (its API %d, this one %d): not loaded\n", path, v, SNC_TOOL_API);
        FreeLibrary(h);
        return false;
    }
    g_pl = p;
    g_have = true;
    fprintf(stderr, "tool: %s loaded from %s (F1)\n", p.name ? p.name : "SnC tool", path);
    return true;
}
#endif

void toolhost_load(void) {
#if defined(_WIN32) && !defined(SNC_ONLINE)
    const char* root = getenv("SNC_MODS");
    if (!root) root = "mods";
    if (!strcmp(root, "none")) return;
    DIR* d = opendir(root);
    if (!d) return;
    char* names[64];
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < 64)
        if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    closedir(d);
    for (int i = 1; i < n; i++)                                   /* (in name order: the same tool every start) */
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) { char* t = names[j]; names[j] = names[j - 1]; names[j - 1] = t; }
    for (int i = 0; i < n && !g_have; i++) {
        char dir[1024];
        snprintf(dir, sizeof dir, "%s/%s", root, names[i]);
        DIR* s = opendir(dir);
        if (!s) continue;
        while ((e = readdir(s)) && !g_have) {
            size_t l = strlen(e->d_name);
            if (l < 5 || _stricmp(e->d_name + l - 4, ".dll")) continue;
            char p[1280], full[MAX_PATH];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            if (!GetFullPathNameA(p, sizeof full, full, NULL)) continue;
            try_dll(full);
        }
        closedir(s);
    }
    for (int i = 0; i < n; i++) free(names[i]);
#endif
}
