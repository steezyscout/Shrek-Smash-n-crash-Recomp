/* Forced into every file of snc_tool.dll (CMake -include, toolapi.h): the game program's globals the tool uses are
   reached through the pointers snc_tool_init gets. Each `extern T name;` in the headers then declares the pointer
   (`extern T (*snc_host_x);`), and every use reads through it. */
#ifndef SNC_TOOL_DLL_H
#define SNC_TOOL_DLL_H
#define g_m (*snc_host_m)
#define g_game_frame (*snc_host_game_frame)
#define g_game_ram (*snc_host_game_ram)
#define g_gfx_on (*snc_host_gfx_on)
#define g_tool (*snc_host_tool)
#define g_tool_wholemap_on (*snc_host_wholemap_on)
#endif
