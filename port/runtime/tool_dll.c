/* snc_tool.dll's side of the drop-in SnC tool (toolapi.h): the game program's globals and functions the tool uses,
   reached through what snc_tool_init is handed, and the tool's entry points handed back. */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "overlay.h"
#include "tool.h"
#include "toolapi.h"

Machine* snc_host_m;
u32* snc_host_game_frame;
u32* snc_host_game_ram;
bool* snc_host_gfx_on;
ToolSettings* snc_host_tool;
bool* snc_host_wholemap_on;
static SncToolHost H;

/* the program's functions the tool calls */
void gfx_picture_rect(int dw, int dh, float r[5]) { H.gfx_picture_rect(dw, dh, r); }
void gfxq_tool(const void* cam, u32 bytes) { H.gfxq_tool(cam, bytes); }
void glViewport_wrap(int w, int h) { H.glViewport_wrap(w, h); }
void m_call_guest(CPUState* c, u32 func) { H.m_call_guest(c, func); }
bool net_in_session(void) { return H.net_in_session(); }
void snc_gx_gather32(CPUState* c, u32 v) { H.gx_gather32(c, v); }
void snc_gx_gather8(CPUState* c, u32 v) { H.gx_gather8(c, v); }

/* the tool's entry points (tool*.c, overlay.cpp) */
void tool_cam_end(CPUState* c);
bool tool_hook(CPUState* c, u32 a);
void tool_forward(u32 data);
void tool_photo_pad(u16* b, u8* sx, u8* sy, u8* cx, u8* cy, u8* tl, u8* tr);
void tool_set_defaults(void);
static const void* geom(void) { return tool_geom(); }
static const void* over(void) { return tool_over(); }
static void cam_end(void* c) { tool_cam_end((CPUState*)c); }
static bool hook(void* c, uint32_t a) { return tool_hook((CPUState*)c, a); }

__declspec(dllexport) int snc_tool_init(const SncToolHost* host, SncToolPlugin* out) {
    if (!host || host->api != SNC_TOOL_API || host->size != sizeof(SncToolHost) || host->tool_size != sizeof(ToolSettings))
        return 0;
    H = *host;
    snc_host_m = (Machine*)host->m;
    snc_host_game_frame = host->game_frame;
    snc_host_game_ram = host->game_ram;
    snc_host_gfx_on = host->gfx_on;
    snc_host_tool = (ToolSettings*)host->tool;
    snc_host_wholemap_on = host->wholemap_on;
    tool_set_defaults();
    memset(out, 0, sizeof *out);
    out->api = SNC_TOOL_API;
    out->size = sizeof *out;
    out->name = "SnC tool";
    out->geom = geom;
    out->over = over;
    out->tick = tool_tick;
    out->cam_end = cam_end;
    out->hook = hook;
    out->forward = tool_forward;
    out->photo_pad = tool_photo_pad;
    out->ovl_event = ovl_event;
    out->ovl_frame = ovl_frame;
    out->ovl_open = ovl_open;
    out->ovl_wants_mouse = ovl_wants_mouse;
    out->keys = snc_keys;
    return SNC_TOOL_API;
}
