/* The SnC tool as a drop-in mod (user 2026-11-23: "make the SnC tool be easily installed by dropping it into the mods
   folder"): the player build (SNC_PLAYER, what the ISO patcher makes) has no tool of its own; at start it looks in
   mods/<any folder>/ for a DLL that exports snc_tool_init (toolhost.c) - the tool built as snc_tool.dll (CMake target
   snc_tool: tool*.c, overlay.cpp, Dear ImGui and tool_dll.c). The dev build keeps the tool built in.

   The two sides meet only here: the game program hands the DLL what of it the tool uses (SncToolHost: the machine,
   a few counters, the settings struct the renderer reads, six functions) and gets back the tool's entry points
   (SncToolPlugin), which the program's own tool functions (toolhost.c) forward to. Settings stay in the program
   (g_tool: gfx_gl.c draws from them), so without the DLL everything is as before. Not in the online player build
   (online.c's lockstep: the tool writes game RAM). */
#ifndef SNC_TOOLAPI_H
#define SNC_TOOLAPI_H
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#define SNC_TOOL_API 2                 /* bump on any change below or in ToolSettings / ToolGeom / ToolOver / ToolCam
                                          or the marker kinds (tool.h TK_*). 2: TK_MARK_ON / OFF + the hooks
                                          0x80146438 and the list draws forwarded to the tool (2026-11-24) */

struct CPUState;
struct Machine;
typedef struct {
    uint32_t api, size;                /* SNC_TOOL_API, sizeof(SncToolHost) */
    void* m;                           /* Machine* (machine.h g_m) */
    uint32_t* game_frame;              /* net.c g_game_frame */
    uint32_t* game_ram;                /* machine.h g_game_ram */
    bool* gfx_on;                      /* gfx.h g_gfx_on */
    void* tool;                        /* ToolSettings* (tool.h g_tool), the program's */
    bool* wholemap_on;                 /* nvis.c's switch (tool_game.c Whole map) */
    uint32_t tool_size;                /* sizeof(ToolSettings) */
    void (*gfx_picture_rect)(int dw, int dh, float r[5]);
    void (*gfxq_tool)(const void* cam, uint32_t bytes);
    void (*glViewport_wrap)(int w, int h);
    void (*m_call_guest)(void* c, uint32_t func);
    bool (*net_in_session)(void);
    void (*gx_gather32)(void* c, uint32_t v);
    void (*gx_gather8)(void* c, uint32_t v);
} SncToolHost;

typedef struct {
    uint32_t api, size;                /* SNC_TOOL_API, sizeof(SncToolPlugin) */
    const char* name;                  /* for the log */
    const void* (*geom)(void);         /* tool.h tool_geom / tool_over */
    const void* (*over)(void);
    void (*tick)(void);
    void (*cam_end)(void* c);
    bool (*hook)(void* c, uint32_t a);
    void (*forward)(uint32_t data);
    void (*photo_pad)(uint16_t* b, uint8_t* sx, uint8_t* sy, uint8_t* cx, uint8_t* cy, uint8_t* tl, uint8_t* tr);
    void (*ovl_event)(const SDL_Event* e);
    bool (*ovl_frame)(SDL_Window* win, int dw, int dh);
    bool (*ovl_open)(void);
    bool (*ovl_wants_mouse)(void);
    const bool* (*keys)(void);
} SncToolPlugin;

/* exported by the DLL: fills *out, returns SNC_TOOL_API (0: refused) */
typedef int (*SncToolInit)(const SncToolHost* host, SncToolPlugin* out);
#endif
