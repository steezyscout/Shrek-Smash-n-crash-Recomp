/* Internals shared by the SnC tool's files (tool.c, tool_world.c, tool_hud.c, tool_game.c). */
#ifndef SNC_TOOL_INT_H
#define SNC_TOOL_INT_H
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "overlay.h"
#include "tool.h"

/* ---- guest RAM: reads from any thread, writes on the game thread only ---- */
static inline bool ok(u32 a, u32 n) { return a >= 0x80000000u && a + n <= 0x80000000u + SNC_GAME_RAM && a + n > a; }
#define TOOL_T60 ((u32)(g_m.cycles / (CPU_HZ / 60)))   /* game time in 60ths of a second (g_game_frame counts pictures: any rate) */
static inline u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static inline u16 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u16)(p[0] << 8 | p[1]); }
static inline float rf(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static inline u32 rok(u32 a) { return ok(a, 4) ? r32(a) : 0; }                 /* 0 when outside RAM */
static inline void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static inline void wf(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static inline const u8* ramp(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }

/* game objects */
#define RACERS_PTR 0x802B8980u                  /* [[ ] + 0xE8] = first racer (kart), back to back */
#define RACER_TYPE 0x80344510u                  /* kart +4 */
#define RACER_STRIDE 0x980u
#define MAX_RACERS 8
#define CLASS_PLAYER 0x802B05D0u                /* player entity: +0xA94 character, +0xAA0 state, +0xAA8 human */
#define WALL_MAT 1u
u32 tool_player_kart(void);                     /* the human player's kart (0: no race) */
u32 tool_player_entity(u32 kart);               /* its player entity (0: none) */
bool tool_net_on(void);                         /* an online session: cheats / game changes off */
u32 tool_call_guest(CPUState* c, u32 func, const u32* args, int n);   /* game thread, inside a hook */
extern u32 g_game_frame;

/* a growing vertex buffer */
typedef struct { ToolVtx* v; u32 n, cap; } VBuf;
static inline void vb_put(VBuf* b, const float* p, u32 rgba) {
    if (b->n == b->cap) { b->cap = b->cap ? b->cap * 2 : 1024; b->v = (ToolVtx*)realloc(b->v, sizeof(ToolVtx) * b->cap); }
    ToolVtx* v = &b->v[b->n++];
    memcpy(v->p, p, 12);
    v->c[0] = (u8)(rgba >> 24); v->c[1] = (u8)(rgba >> 16); v->c[2] = (u8)(rgba >> 8); v->c[3] = (u8)rgba;
}
static inline void vb_line(VBuf* b, const float* a, const float* c, u32 rgba) { vb_put(b, a, rgba); vb_put(b, c, rgba); }
static inline void vb_line2(VBuf* b, const float* a, u32 ca, const float* c, u32 cc) { vb_put(b, a, ca); vb_put(b, c, cc); }

/* tool_world.c */
void world_reset(void);                          /* GL thread: the track is gone */
void world_setup(void);                          /* GL thread: a track has loaded (after the mesh) */
void world_tick(void);                           /* GL thread, every frame: live updates at the rate */
u32 world_resp_color(const float* c, float ny);  /* Respawn tint colour of a polygon (0: no racing line) */
void world_panel(bool* changed);                 /* panel tabs: Markers */
void world_objects_panel(bool* changed);         /* Objects */
void world_status(char* s, int n);
/* tool_hud.c (inside the ImGui frame, also with the panel closed) */

void hud_panel(bool* changed);
bool hud_wanted(void);
void hud_tick(void);
void hud_splits_load(void);
/* tool_photo.c */
bool tool_photo_active(void);
void tool_photo_frame(u32 cam);                  /* game thread: the race camera's begin update */
void photo_panel(bool* changed);
/* tool_game.c */
void game_frame(void);                           /* game thread, once per game frame */
bool game_hook(CPUState* c, u32 a);
void camera_panel(bool* changed);                /* panel tabs: Camera */
void game_panel(bool* changed);                  /* Game */
void game_anim_logic(CPUState* c, u32 player);   /* logic update (hook 0x8004BC1C) */
#endif
