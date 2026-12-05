/* The player build (CMake -DSNC_PLAYER=ON, what the ISO patcher makes): no online lobby (online.c) and no SnC tool
   (tool*.c, overlay.cpp, Dear ImGui) built in. The lobby's entry points the rest of the runtime calls are stubbed
   here; the tool's are in toolhost.c, which forwards them to the SnC tool when it is dropped into mods/ as a DLL. */
#include "machine.h"

#include <SDL3/SDL.h>

#include "snap.h"

/* ---- online.c (the online player build, SNC_ONLINE, has the real one) ---- */
#ifndef SNC_ONLINE
void online_open(int page) { (void)page; }
bool online_blocking(void) { return false; }
void online_update(void) {}
bool online_prepare(int me, SnapBuf* pre) { (void)me; (void)pre; return false; }
void online_session_over(const char* why) { (void)why; }
int online_session_tick(u16* buttons, bool play, bool paused, int me) { (void)buttons; (void)play; (void)paused; (void)me; return 0; }
void online_notice(const char* text) { (void)text; }
void online_logf(const char* fmt, ...) { (void)fmt; }
void online_heartbeat(void) {}
bool online_lobby_open(int host) { (void)host; return false; }
void online_lobby_close(void) {}
bool online_lobby_on(void) { return false; }
int online_lobby_players(char rows[4][64]) { (void)rows; return 0; }
int online_lobby_found(char rows[4][64]) { (void)rows; return 0; }
bool online_lobby_join_found(int k) { (void)k; return false; }
bool online_lobby_connected(void) { return false; }
const char* online_lobby_status(void) { return ""; }
int online_lobby_count(void) { return 0; }
bool online_lobby_start(void) { return false; }
int online_lobby_page(void) { return 0; }
void online_lobby_my_address(char* s, size_t n) { if (n) s[0] = 0; }
void online_lobby_address(void) {}
void online_lobby_set_online(bool on) { (void)on; }
bool online_lobby_is_online(void) { return false; }
void online_lobby_started(void) {}
#endif

/* ---- the SnC tool: toolhost.c (the drop-in snc_tool.dll from mods/) ---- */
