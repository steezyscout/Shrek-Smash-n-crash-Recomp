/* The built-in SnC tool (tool.c, tool_world.c, tool_hud.c, tool_game.c) and what the renderer draws of it
   (gfx_gl.c gfx_tool_draw). */
#ifndef SNC_TOOL_H
#define SNC_TOOL_H
#include <stdbool.h>
#include <stdint.h>

enum { TINT_SLOPE, TINT_MATERIAL, TINT_SPEED, TINT_RESPAWN, TINT_OFF };
enum { OBJ_OFF, OBJ_RACERS, OBJ_NEARBY, OBJ_ALL };
typedef struct {
    /* collision */
    int tint;                     /* TINT_* */
    bool outlines, xray, stacking;/* stacking: overlapping tint allowed (one pass); off = depth pre-pass */
    int radius;                   /* units; >= 2000 = everything */
    int objects;                  /* OBJ_*: racers / props redrawn over the tint (x-ray) */
    bool broken, holes, thin;     /* wall warnings */
    /* overlays */
    bool checkpoints, cp_top, resp_x, boosts;
    bool trig_cam, trig_death, trig_damage, trig_other, trig_links, trig_off;
    bool ents, ent_paths, ent_aggro;
    int rate;                     /* live updates per second: 10 / 30 / 60 */
    bool springs, body;           /* the player's spring rays / collision shapes, drawn over everything */
    /* HUD */
    bool hud_coords, hud_speed, hud_boost, hud_splits, game_ui;
    /* camera and game */
    bool boost_fov, bump_shake, wholemap, void_fill;
    int drawdist;                 /* index into TOOL_DIST */
    bool monkey, mswap;
    /* cheats (not saved; off in online play) */
    bool freefly, noclip, fd_endless;
    /* photo mode (tool_photo.c): on / drive the racer / look at it / follow it (not saved); speeds (saved) */
    bool photo, photo_drive, photo_lookat, photo_follow, photo_follow_turn;
    int photo_speed, photo_turn, photo_smooth, photo_follow_smooth;   /* follow smoothing: hundredths of a second */
    bool photo_inv_x, photo_inv_y;    /* invert left / right, up / down (saved) */
    float photo_aim_up, photo_aim_fwd;/* the point on the racer looked at / followed (units; saved) */
    bool photo_far;                   /* photo mode draws the whole level: draw distance unlimited while on (saved) */
} ToolSettings;
extern ToolSettings g_tool;
#define TOOL_NDIST 6
extern const float TOOL_DIST[TOOL_NDIST];                     /* draw distance multipliers (0 = unlimited) */

typedef struct { float p[3]; uint8_t c[4]; } ToolVtx;          /* 16 bytes: position, RGBA */
typedef struct {
    float c[3], r;                                            /* bounding sphere */
    uint32_t f0, fn, l0, ln, w0, wn, wl0, wln;                /* ranges (vertices) in fill / lines / warn / wline */
} ToolChunk;
typedef struct {
    ToolVtx *fill, *lines, *warn, *wline;                      /* triangles, line pairs, triangles, line pairs */
    uint32_t nfill, nlines, nwarn, nwline;
    ToolChunk* chunks;
    uint32_t nchunks;
    uint32_t thin0, thinn, thinl0, thinln;                     /* the thin walls (whole track) in warn / wline */
    uint32_t gen;                                             /* bumped when anything changed */
} ToolGeom;
const ToolGeom* tool_geom(void);                              /* GL thread; NULL: no track */

/* the live overlays (tool_world.c, GL thread): rebuilt `rate` times a second */
typedef struct {
    ToolVtx *fill, *line, *topfill, *topline;                  /* depth-tested tris / lines; over everything */
    uint32_t nfill, nline, ntopfill, ntopline;
    uint32_t gen;
} ToolOver;
const ToolOver* tool_over(void);

/* marker kinds (GX BP 0x75 data: bits 0-19 sequence, 20-23 kind) */
enum { TK_TINT, TK_TOP, TK_BEGIN3D, TK_BEGIN2D, TK_MARK_ON, TK_MARK_OFF };   /* MARK: the game's draws between them
                                                                    are kept clear of the x-ray tint (stencil 1) */
#define TOOL_DYN 192                                          /* live line vertices per camera (springs, body) */
typedef struct {
    uint32_t seq, cam, kind;
    float view[16];                                           /* world -> camera, from the camera frame's LTM */
    uint32_t ndyn;                                            /* line vertex pairs in world space, over everything */
    ToolVtx dyn[TOOL_DYN];
} ToolCam;
#define TOOLCAM_BYTES(t) ((uint32_t)(sizeof(ToolCam) - sizeof((t)->dyn) + (t)->ndyn * sizeof(ToolVtx)))
#endif
