/* COLLISION CHECKS shared by the SnC tool (tool.c: the loaded track's mesh, read from the game's RAM) and the level
   editor (its own collision before export; LEVEL_EDITOR_PLAN.md 4.8): the rules and colours of dlbuild.py.
   - broken: a polygon edge shorter than 0.005 (no collision at all);
   - concave: the game collides only with the convex core (inside every edge line) - the rest is a hole;
   - thin walls: faces back to back closer than 0.25, overlapping 3+ units both ways (the racer is pulled in);
   - tint colours by slope, material (matattr.txt id) or speed (friction / resistance -> top speed).
   Plain C, no game memory: polygons in, coloured triangles / lines (CcVtx = the tool's ToolVtx) out. Split out of
   tool.c 2026-11-29 without changing what it draws (its build counts on Swamp / Suburbs are the same). */
#ifndef SNC_COLCHECK_H
#define SNC_COLCHECK_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef float CcV3[3];
typedef struct { float n[3]; uint32_t mat; int k; float c[16][3]; uint32_t ptr[16]; } CcPoly;   /* ptr: the tool's use */
typedef struct { float p[3]; uint8_t c[4]; } CcVtx;                                            /* = ToolVtx */
typedef struct { CcVtx* v; uint32_t n, cap; } CcBuf;
#define CC_MAXP 40
typedef struct { int n; CcV3 p[CC_MAXP]; } CcPg;

#define CC_PAL_DEFAULT 0x80808040u
#define CC_WALL_FILL 0xFF00FF60u
#define CC_WALL_LINE 0xFF00FFE0u
#define CC_OUTLINE 0x000000B0u
#define CC_WARN 0xFFE000C0u
#define CC_WARN_B 0x403800A0u
#define CC_HOLE_A 0x00E0FFD0u
#define CC_HOLE_B 0x003040A0u
#define CC_HOLE_LINE 0x00FFFFFFu
#define CC_THIN_A 0xFF5010D0u
#define CC_THIN_B 0x401808A0u
#define CC_THIN_LINE 0xFF7020FFu
#define CC_LINE_EPS 0.03f
#define CC_HOLE_EPS 0.015f
#define CC_STRIPE 0.6f
#define CC_THIN_STRIPE 1.5f
#define CC_CHUNK 120.0f
#define CC_WALL_MAT 1u                            /* INVISIBLEWALL */

static inline float cc_dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void cc_cross(const float* a, const float* b, float* o) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x; o[1] = y; o[2] = z;
}
static inline void cc_sub(const float* a, const float* b, float* o) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }

void cc_project(const float* n, const float* c0, const float* v, float eps, float* o);
void cc_clip(const CcPg* in, const float* d, float c, CcPg* out);
float cc_area(const CcPg* g, const float* n);
int cc_triangulate(const CcPg* g, const float* n, CcPg* tris, int max);
uint32_t cc_slope_color(float ny);
uint32_t cc_mat_color(uint32_t mat);
uint32_t cc_speed_color(uint32_t mat, const float* fric, const float* res, int nmat);
void cc_push(CcBuf* b, const float* p, uint32_t rgba);
void cc_fan(CcBuf* b, const CcPg* g, uint32_t col);
void cc_line(CcBuf* b, const float* a, const float* c, uint32_t col);
void cc_lift(CcPg* g, const float* n, float e);
void cc_stripes(CcBuf* b, const CcPg* piece, const float* n, uint32_t ca, uint32_t cb, float width);
bool cc_concave(CcBuf* b, CcBuf* l, const CcPoly* p);
bool cc_is_broken(const CcPoly* p);
void cc_extent(const float* n, CcPg* pcs, int np, float* w, float* h);
int cc_overlap(const float* n, const CcPg* pa, const CcPoly* qb, CcPg* out, int max);
void cc_thin_walls(const CcPoly* polys, int n, CcBuf* b, CcBuf* l, uint32_t* pairs, uint32_t* pieces);
/* the Respawn tint (the tool and the editor): the racing line as link segments a -> b, each with the node one is past
   there (a link: its start node, the nodes' 'next' chain, then its target section) */
typedef struct { float a[3], b[3]; int node; } CcRSeg;
/* the node one would be past at p: the nearest segment (idx: the segments to try, or NULL for all n of them); outside a
   corner (the segment ending there and the one starting there tie) the later one. -1: none */
int cc_resp_node(const CcRSeg* segs, const int* idx, int n, const float* p);
uint32_t cc_resp_color(bool no_respawn, float ny);       /* floors (ny >= 0.5) green / red, the rest darker */

#ifdef __cplusplus
}
#endif
#endif
