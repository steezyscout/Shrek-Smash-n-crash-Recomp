/* SnC PC port renderer (phase 2): draws the GX command stream with OpenGL 3.3 through SDL3.
 *
 *   gfx_vtx.c  vertex decode (VCD / VAT / arrays) + transform, lighting, texgen on the CPU (XF state)
 *   gfx_tex.c  GX texture formats -> RGBA8, TLUT / TMEM, GL texture cache
 *   gfx_gl.c   GL context and EFB framebuffer, TEV fragment-shader generator, draw state (blend, depth, alpha
 *              test, cull, scissor), EFB copies (display: present + optional PNG dump; clears)
 *
 * Conventions follow Dolphin (VideoCommon, GPL-2+) so frames can be compared with its screenshots:
 * the EFB is 640x528, stored top row first; colours in the TEV are integers 0..255 (registers -1024..1023). */
#ifndef SNC_GFX_H
#define SNC_GFX_H

#include "machine.h"

/* the renderer runs as two stages on two threads (gfx_queue.c), each with its own copy of the GX registers:
   the vertex stage (GFX_RENDER_SIDE, gfx_vtx.c: decode thread) reads gr_*, the GL side (GFX_GL_SIDE, gfx_gl.c /
   gfx_tex.c: GL thread) reads gb_* (BP, and XF 0x1000+; it uses no CP or XF matrix / light registers) */
#ifdef GFX_RENDER_SIDE
#define gx_bp gr_bp
#define gx_cp gr_cp
#define gx_xf gr_xf
#endif
#ifdef GFX_GL_SIDE
#define gx_bp gb_bp
#define gx_xf gb_xf
#endif
extern u32 gx_bp[256], gx_cp[256], gx_xf[0x1100];
extern u8 gx_tmem[0x100000];

#define GFX_MAX_TEXGEN 8
extern u32 g_gr_cp_gen, g_gr_light_gen, g_gr_chan_gen;   /* gfx_queue.c: render-side register generations */

typedef struct {
    float pos[4];                      /* clip space (Dolphin's o.pos before the GL y flip) */
    float col[2][4];                   /* colour channels 0..1, 0..1 floats */
    float tex[GFX_MAX_TEXGEN][3];      /* s, t, q */
} GfxVertex;

/* gfx_vtx.c: decode count vertices of VAT vat from data; returns bytes used */
u32 gfx_decode_vertices(u32 vat, const u8* data, u32 count, GfxVertex* out);
u32 gfx_vertex_size(u32 vat);

/* GPU vertex stage (native renderer stage 1, SNC_GPUVTX=1): the decode thread only fetches the attributes of a 3D
   (perspective) draw into raw vertices; transform, lighting and texgen run in the GL vertex shader (gfx_gl.c), with
   the XF memory 0x000-0x67F and registers 0x1000-0x105F in a uniform buffer. midx: [0] position / normal matrix
   row, [1..8] texture matrix rows (per vertex or from CP 0x30 / 0x40), [9] bit 0: the draw has normals. */
typedef struct {
    float pos[3], nrm[3], tex[8][2];
    u8 col[2][4];
    u8 midx[12];
    u8 bones[4], weights[4];             /* GPU skinning (midx[9] bit 1): palette entries and weights / 128 */
    u32 pad[3];                          /* 128 bytes */
} GfxRawVertex;
u32 gfx_fetch_vertices(u32 vat, const u8* data, u32 count, GfxRawVertex* out);
/* MESH CACHE (gfx_queue.c decode side: which display lists, when valid; gfx_gl.c GL side: the GPU buffers). A
   replayed atomic's display list is fetched once; its vertices and triangle indices stay in a static GPU buffer
   and later replays draw them from there with the state of the moment. */
#define GFX_MESH_VERTS (1u << 20)                 /* 128 MB of raw vertices */
#define GFX_MESH_IDX (6u << 20)                   /* 24 MB of indices */
u32 gfx_idx_count(u32 prim, u32 count);           /* triangle-list (line-list) indices a GX primitive becomes */
void gfx_mesh_define(u32 id, const u32* draws, u32 ndraws, const GfxRawVertex* vtx, u32 nv);   /* draws: op, count pairs */
void gfx_mesh_draw(u32 id);
void gfx_mesh_reset(void);
/* gfx_vtx.c: the highest index a draw's vertices use per array (0 position, 1 normal, 2-3 colours, 4-11 texture
   coordinates); maxidx entries start as 0xFFFFFFFF = not indexed */
void gfx_index_extents(u32 vat, const u8* data, u32 count, u32* maxidx);
/* GPU skinning (skin.c, decode thread): a character whose posed arrays (pos_out / nrm_out, the GX position /
   normal array bases of its draws) are skinned on the GPU from the bind pose; gfx_fetch_vertices takes the bind
   position / normal and the bone indices / weights instead of the (stale) posed values */
typedef struct { u32 pos_out, nrm_out, count, type; const u8 *pos_in, *nrm_in, *weights, *indices;
                 u64 key; int model; bool drawn; int hat_model; } SkinActive;   /* hat_model: hats.c, -1 none */   /* model: a native replacement (nmodel.c), -1 none */
const SkinActive* skin_find(u32 pos_base);
void skin_use(const SkinActive* sk);      /* decode thread: before a draw of sk, its bone palette made current */
void gfxq_dec_palette(const float* pal);  /* decode thread -> GL thread: 256 RwMatrix (16 floats) */
void gfx_palette(const float* pal);       /* GL thread */
void gfx_draw_nmodel(u32 id, u32 ma, u32 mb, u32 slot);   /* GL thread: a native model (nmodel.c) with the current
                                                            state: its materials of slot (0xFFFFFFFF: all) */
void gfx_draw_raw(u8 op, const GfxRawVertex* vtx, u32 count);
void gfx_request_video(int res, float wide, int aniso);   /* settings.c: live video changes (GL thread applies them) */
void gfx_window_aspect(float wide);                         /* settings.c, game thread: the window's shape */
void gfx_xf_changing(u32 addr);         /* GL side: an XF word is about to change (ends a GPU batch first); 0xFFFFFFFF: all */
extern bool g_gfx_gpuvtx;

/* native atomics (natom.c -> gfx_queue.c): one replay or verify payload. nrm bit 0: the normal matrix is loaded;
   bit 1: the materials' colours go to XF 0x100C as they are (colour callbacks 0x80139318 / 0x8013927C: col[k] for
   display list k); bit 8: replay (else the verify payload of a capture) */
typedef struct { u32 id; u32 nrm; float pos[12]; float nm[9]; u32 ncol; u32 col[16]; } NAtomPayload;

/* a texture's bytes for the GL stage (gfx_queue.c, decode thread): made when its content key is first seen, freed by
   an in-order record; data = the texture's bytes (all mip levels), then npal palette bytes from TMEM */
typedef struct { u64 key, last; u32 bytes, npal; u8 data[]; } GfxTexBlob;
void gfx_tex_set(int map, GfxTexBlob* b);          /* GL stage: texture map's content from here on */
void gfx_tex_free(GfxTexBlob* b);
u64 gfx_hash64(const void* p, size_t n, u64 h);

/* gfx_tex.c */
u32 gfx_tex_bytes(u32 fmt, u32 w, u32 h);
void gfx_tex_decode(const u8* src, u32 fmt, u32 w, u32 h, const u8* tlut, u32 tlut_fmt, u8* rgba);
void gfx_tlut_load(void);
u32 gfx_texreg(int map, u32 kind);      /* kind 0 mode0, 1 mode1, 2 image0, 3 image1, 4 image2, 5 image3, 6 tlut */

/* gfx_gl.c: entry points from the command decoder */
bool gfx_init(bool window);
void gfx_draw_vtx(u8 op, const GfxVertex* vtx, u32 count);
void gfx_bp(u32 reg, u32 data);
void gfx_poll(void);
void gfx_report(void);
extern bool g_gfx_on;
extern int g_gfx_res;                   /* internal resolution scale (SNC_RES, 1 = native) */

/* gfx_queue.c: the game thread's side of the render thread */
void gfxq_cp(u32 reg, u32 v);
void gfxq_xf(u32 addr, u32 cnt, const u8* be);
void gfxq_bp(u32 reg, u32 data);
void gfxq_draw(u8 op, const u8* data, u32 count, u32 bytes);
void gfxq_raw(const u8* data, u32 bytes);           /* whole GX commands, decoded on the render side */
void gfxq_sync(void);
void gfxq_sync_frame(void);                         /* PE token / draw done (gx.c): see gfx_queue.c */
void gfxq_after_load(void);
void gfxq_report(void);
extern int g_gfx_dump_every;            /* save every Nth displayed frame as PNG (0 = off) */
extern u64 g_gfx_frames;

#endif
