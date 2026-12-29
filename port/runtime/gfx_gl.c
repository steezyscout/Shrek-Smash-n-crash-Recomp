/* OpenGL 3.3 backend through SDL3: EFB framebuffer (640x528, top row first), TEV fragment shaders generated from
   BP state (integer TEV maths as Dolphin's PixelShaderGen), draw state, texture cache, EFB copies (display copies
   present the frame; texture copies are kept as GL textures by RAM address, like Dolphin's "EFB copies to texture
   only"), PNG dumps of displayed frames. */
#define GFX_GL_SIDE
#include "version.h"
#include "gfx.h"
#include "texpack.h"
#include "nmodel.h"
#include <SDL3/SDL.h>

#include <SDL3/SDL.h>
#include <stdio.h>
__declspec(dllimport) unsigned int __stdcall timeBeginPeriod(unsigned int ms);   /* winmm (no windows.h here) */
/* kernel32: a high-resolution waitable timer (Windows 10 1803+) for the real-time pacing: it does not depend on the
   system timer resolution, which Windows 11 may ignore (timeBeginPeriod) for a window that is in the background;
   the pacing's sleeps then woke 10-30 ms late, the game thread stalled and the audio queue nearly ran dry */
__declspec(dllimport) void* __stdcall CreateWaitableTimerExW(void* sa, const unsigned short* name, unsigned long flags,
                                                             unsigned long access);
__declspec(dllimport) int __stdcall SetWaitableTimer(void* t, const long long* due, long period, void* apc, void* arg,
                                                     int resume);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void* h, unsigned long ms);
static void pace_sleep_ns(u64 ns) {
    static int spin = -1; if (spin < 0) { const char* e = getenv("SNC_PACESPIN"); spin = e ? atoi(e) : 0; }   /* (tests) */
    if (spin == 1) return;
    if (spin == 2 && ns > 2000000) ns = 2000000;
    static void* t;
    static int tried;
    if (!tried) { tried = 1; t = CreateWaitableTimerExW(NULL, NULL, 0x2 /* HIGH_RESOLUTION */, 0x1F0003 /* ALL_ACCESS */); }
    if (t) {
        long long due = -(long long)(ns / 100);                     /* relative, 100 ns units */
        if (due < 0 && SetWaitableTimer(t, &due, 0, NULL, NULL, 0)) { WaitForSingleObject(t, 0xFFFFFFFFu); return; }
    }
    SDL_DelayNS(ns);
}
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---- minimal GL loader ---- */
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef struct __GLsync* GLsync;
typedef unsigned long long GLuint64;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean;
typedef float GLfloat;
typedef double GLdouble;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr, GLintptr;
#define APIENTRY __stdcall
#define GLFUNCS(X) \
    X(void, glGenFramebuffers, GLsizei, GLuint*) X(void, glBindFramebuffer, GLenum, GLuint) \
    X(void, glFramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint) \
    X(void, glFramebufferRenderbuffer, GLenum, GLenum, GLenum, GLuint) X(void, glGenRenderbuffers, GLsizei, GLuint*) \
    X(void, glUniform4f, GLint, GLfloat, GLfloat, GLfloat, GLfloat) \
    X(void, glDeleteRenderbuffers, GLsizei, const GLuint*) \
    X(void, glBindRenderbuffer, GLenum, GLuint) X(void, glRenderbufferStorage, GLenum, GLenum, GLsizei, GLsizei) \
    X(GLenum, glCheckFramebufferStatus, GLenum) \
    X(void, glBlitFramebuffer, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum) \
    X(void, glGenTextures, GLsizei, GLuint*) X(void, glBindTexture, GLenum, GLuint) \
    X(void, glTexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) \
    X(void, glTexSubImage2D, GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) \
    X(void, glTexParameteri, GLenum, GLenum, GLint) X(void, glTexParameterf, GLenum, GLenum, GLfloat) \
    X(void, glActiveTexture, GLenum) X(void, glDeleteTextures, GLsizei, const GLuint*) \
    X(void, glCopyTexSubImage2D, GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei) \
    X(void, glGenVertexArrays, GLsizei, GLuint*) X(void, glBindVertexArray, GLuint) \
    X(void, glGenBuffers, GLsizei, GLuint*) X(void, glBindBuffer, GLenum, GLuint) \
    X(void, glBufferData, GLenum, GLsizeiptr, const void*, GLenum) \
    X(void, glBufferSubData, GLenum, GLintptr, GLsizeiptr, const void*) \
    X(void, glVertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) \
    X(void, glEnableVertexAttribArray, GLuint) X(GLuint, glCreateShader, GLenum) \
    X(void, glShaderSource, GLuint, GLsizei, const GLchar* const*, const GLint*) X(void, glCompileShader, GLuint) \
    X(void, glGetShaderiv, GLuint, GLenum, GLint*) X(void, glGetShaderInfoLog, GLuint, GLsizei, GLsizei*, GLchar*) \
    X(GLuint, glCreateProgram, void) X(void, glAttachShader, GLuint, GLuint) X(void, glLinkProgram, GLuint) X(void, glDeleteProgram, GLuint) \
    X(void, glGetProgramiv, GLuint, GLenum, GLint*) X(void, glGetProgramInfoLog, GLuint, GLsizei, GLsizei*, GLchar*) \
    X(void, glUseProgram, GLuint) X(GLint, glGetUniformLocation, GLuint, const GLchar*) \
    X(void, glUniform1i, GLint, GLint) X(void, glUniform1iv, GLint, GLsizei, const GLint*) \
    X(void, glUniform4iv, GLint, GLsizei, const GLint*) X(void, glUniform4fv, GLint, GLsizei, const GLfloat*) X(void, glBindAttribLocation, GLuint, GLuint, const GLchar*) \
    X(const unsigned char*, glGetString, GLenum) X(void, glDrawArrays, GLenum, GLint, GLsizei) X(void, glViewport, GLint, GLint, GLsizei, GLsizei) \
    X(void, glDrawElementsBaseVertex, GLenum, GLsizei, GLenum, const void*, GLint) \
    X(void*, glMapBufferRange, GLenum, GLintptr, GLsizeiptr, GLbitfield) X(GLboolean, glUnmapBuffer, GLenum) \
    X(void, glScissor, GLint, GLint, GLsizei, GLsizei) X(void, glEnable, GLenum) X(void, glDisable, GLenum) \
    X(void, glBlendFuncSeparate, GLenum, GLenum, GLenum, GLenum) X(void, glBlendEquation, GLenum) \
    X(void, glDepthFunc, GLenum) X(void, glDepthMask, GLboolean) \
    X(void, glColorMask, GLboolean, GLboolean, GLboolean, GLboolean) X(void, glCullFace, GLenum) \
    X(void, glFrontFace, GLenum) X(void, glClearColor, GLfloat, GLfloat, GLfloat, GLfloat) \
    X(void, glClearDepth, GLdouble) X(void, glClear, GLbitfield) \
    X(void, glReadPixels, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) X(void, glPixelStorei, GLenum, GLint) \
    X(void, glGetFloatv, GLenum, GLfloat*) X(void, glGetIntegerv, GLenum, GLint*) \
    X(void, glCompressedTexImage2D, GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*) X(void, glGenerateMipmap, GLenum) \
    X(void, glVertexAttrib4f, GLuint, GLfloat, GLfloat, GLfloat, GLfloat) X(void, glVertexAttribI4ui, GLuint, GLuint, GLuint, GLuint, GLuint) \
    X(void, glVertexAttribIPointer, GLuint, GLint, GLenum, GLsizei, const void*) \
    X(GLuint, glGetUniformBlockIndex, GLuint, const GLchar*) X(void, glUniformBlockBinding, GLuint, GLuint, GLuint) \
    X(void, glBindBufferBase, GLenum, GLuint, GLuint) X(void, glBindBufferRange, GLenum, GLuint, GLuint, GLintptr, GLsizeiptr) \
    X(GLsync, glFenceSync, GLenum, GLbitfield) X(GLenum, glClientWaitSync, GLsync, GLbitfield, GLuint64) X(void, glDeleteSync, GLsync) \
    X(void, glUniformMatrix4fv, GLint, GLsizei, GLboolean, const GLfloat*) X(void, glUniform2f, GLint, GLfloat, GLfloat) \
    X(void, glPolygonOffset, GLfloat, GLfloat) X(void, glDisableVertexAttribArray, GLuint) \
    X(void, glLogicOp, GLenum) X(GLenum, glGetError, void) X(void, glLineWidth, GLfloat) X(void, glPointSize, GLfloat)     X(void, glFinish, void) \
    X(void, glStencilFunc, GLenum, GLint, GLuint) X(void, glStencilOp, GLenum, GLenum, GLenum) X(void, glStencilMask, GLuint) \
    X(void, glClearStencil, GLint) X(void, glDrawBuffer, GLenum) X(void, glReadBuffer, GLenum)
#define DECL(ret, name, ...) static ret (APIENTRY *name)(__VA_ARGS__);
GLFUNCS(DECL)
/* the vertex setup (VAO) bound now: bound again only when another one is needed. After a batch the last one stays; whoever
   needs one binds it (2026-12-29, issue 2: ~600 needless switches a picture) */
static GLuint g_vao_cur = ~0u;
static void vao_use(GLuint v) { if (v != g_vao_cur) { glBindVertexArray(v); g_vao_cur = v; } }
#define glBindVertexArray(v) vao_use(v)

enum {
    GL_FRAMEBUFFER = 0x8D40, GL_READ_FRAMEBUFFER = 0x8CA8, GL_DRAW_FRAMEBUFFER = 0x8CA9,
    GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_DEPTH_ATTACHMENT = 0x8D00, GL_RENDERBUFFER = 0x8D41,
    GL_DEPTH_COMPONENT24 = 0x81A6, GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_TEXTURE_2D = 0x0DE1, GL_RGBA = 0x1908,
    GL_RGBA8 = 0x8058, GL_UNSIGNED_BYTE = 0x1401, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800,
    GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803, GL_NEAREST = 0x2600, GL_LINEAR = 0x2601,
    GL_NEAREST_MIPMAP_NEAREST = 0x2700, GL_LINEAR_MIPMAP_NEAREST = 0x2701, GL_NEAREST_MIPMAP_LINEAR = 0x2702,
    GL_LINEAR_MIPMAP_LINEAR = 0x2703, GL_NO_ERROR = 0, GL_TEXTURE_MAX_ANISOTROPY = 0x84FE, GL_MAX_TEXTURE_MAX_ANISOTROPY = 0x84FF, GL_CLAMP_TO_EDGE = 0x812F, GL_REPEAT = 0x2901, GL_MIRRORED_REPEAT = 0x8370,
    GL_TEXTURE_MAX_LEVEL = 0x813D, GL_TEXTURE_MIN_LOD = 0x813A, GL_TEXTURE_MAX_LOD = 0x813B, GL_TEXTURE_LOD_BIAS = 0x8501, GL_TEXTURE0 = 0x84C0, GL_ARRAY_BUFFER = 0x8892,
    GL_STREAM_DRAW = 0x88E0, GL_FLOAT = 0x1406, GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30,
    GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82, GL_TRIANGLES = 4, GL_TRIANGLE_STRIP = 5,
    GL_TRIANGLE_FAN = 6, GL_LINES = 1, GL_LINE_STRIP = 3, GL_POINTS = 0, GL_DEPTH_TEST = 0x0B71, GL_BLEND = 0x0BE2,
    GL_CULL_FACE = 0x0B44, GL_SCISSOR_TEST = 0x0C11, GL_COLOR_LOGIC_OP = 0x0BF2, GL_BACK = 0x0405, GL_CW = 0x0900,
    GL_CCW = 0x0901, GL_FUNC_ADD = 0x8006, GL_FUNC_REVERSE_SUBTRACT = 0x800B, GL_ZERO = 0, GL_ONE = 1,
    GL_SRC_COLOR = 0x0300, GL_ONE_MINUS_SRC_COLOR = 0x0301, GL_SRC_ALPHA = 0x0302, GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    GL_DST_ALPHA = 0x0304, GL_ONE_MINUS_DST_ALPHA = 0x0305, GL_DST_COLOR = 0x0306, GL_ONE_MINUS_DST_COLOR = 0x0307,
    GL_NEVER = 0x0200, GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x0100, GL_PACK_ALIGNMENT = 0x0D05,
    GL_UNPACK_ALIGNMENT = 0x0CF5, GL_UNPACK_ROW_LENGTH = 0x0CF2, GL_UNIFORM_BUFFER = 0x8A11, GL_STATIC_DRAW = 0x88E4, GL_MAP_PERSISTENT_BIT = 0x0040, GL_MAP_COHERENT_BIT = 0x0080, GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117, GL_SYNC_FLUSH_COMMANDS_BIT = 1, GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT = 0x8A34, GL_DYNAMIC_DRAW = 0x88E8, GL_CLEAR_OP = 0x1500, GL_ELEMENT_ARRAY_BUFFER = 0x8893, GL_UNSIGNED_INT = 0x1405,
    GL_MAP_WRITE_BIT = 0x0002, GL_MAP_INVALIDATE_RANGE_BIT = 0x0004, GL_MAP_UNSYNCHRONIZED_BIT = 0x0020,
    /* the EFB's depth has a stencil part: the SnC tool keeps the game's marked objects clear of its x-ray tint */
    GL_DEPTH24_STENCIL8 = 0x88F0, GL_DEPTH_STENCIL_ATTACHMENT = 0x821A, GL_STENCIL_TEST = 0x0B90,
    GL_STENCIL_BUFFER_BIT = 0x0400, GL_ALWAYS = 0x0207, GL_NOTEQUAL = 0x0205, GL_KEEP = 0x1E00, GL_REPLACE = 0x1E01,
    /* (R21) her shadow map */
    GL_DEPTH_COMPONENT = 0x1902, GL_TEXTURE_COMPARE_MODE = 0x884C, GL_TEXTURE_COMPARE_FUNC = 0x884D,
    GL_COMPARE_REF_TO_TEXTURE = 0x884E, GL_LEQUAL = 0x0203, GL_LESS = 0x0201, GL_FRAMEBUFFER_BINDING = 0x8CA6,
    GL_CLAMP_TO_BORDER = 0x812D, GL_TEXTURE_BORDER_COLOR = 0x1004, GL_UNSIGNED_INT_T = 0x1405,
};

#define EFB_W 640
#define EFB_H 528

bool g_gfx_on;
int g_gfx_dump_every;
volatile int g_gfx_dump_force;                                  /* (tests) the next frame saved too (netmgr.c SNC_SLIDESHOT) */
u64 g_gfx_frames;
static SDL_Window* g_win;
static GLuint g_efb, g_efb_color, g_efb_depth, g_vao, g_vbo, g_ibo, g_vs;
bool g_gfx_dirty = true;            /* render state changed since the open batch was set up (gfx_queue.c) */
static void batch_flush(void);
static int g_win_w = 640, g_win_h = 480;
static GLint g_pr[4];                         /* the picture's place in the window (present_rect) */
static bool g_tool_hide2d, g_tool_void_done;   /* the SnC tool: 2D pass hidden; void fill done this frame */
/* internal resolution scale (SNC_RES=k, 1..8, default 1 = the GameCube's 640x528 EFB): the EFB, viewports,
   scissors, EFB copies (kept as k-times larger GL textures; draws sample them by normalized coordinates) and the
   display copy are k times the GX size. Frame dumps (SNC_DUMP) are then k times larger too. */
int g_gfx_res = 1;
/* widescreen (registry.h, SNC_WIDE): the 3D view is widened by g_wide in the game's camera, the EFB stays 640 wide
   (anamorphic) and the window shows it at 4/3 x g_wide. 2D (orthographic) draws are squeezed by 1 / g_wide around
   their viewport's centre so the HUD, text and pictures keep their shape (in the middle 4:3); kept full width:
   draws that sample an EFB copy (the race glow's strips put the screen back where it was) and untextured draws
   spanning the whole viewport (fades, flashes). */
float snc_wide_from_env(void);
static float g_wide = 1.0f;
static bool g_tex_copy, g_state_copy;          /* texture_for: the last texture was an EFB copy; setup_state: any */
#define g_res g_gfx_res

/* ---- TEV registers / konst colours (BP 0xE0..0xE7: RA / BG pairs; bit 23 selects konst) ---- */
static int g_reg[4][4], g_konst[4][4];

static int s11(u32 v) { v &= 0x7FF; return (v & 0x400) ? (int)v - 0x800 : (int)v; }

/* ---- shaders ---- */
static u64 st_progs_late, st_progs_late_ns;           /* programs built while the game ran (not at its start) */
static void prog_late(u64 t0) {
    const u64 dt = SDL_GetTicksNS() - t0;
    st_progs_late++; st_progs_late_ns += dt;
    if (dt > 300000000ull) fprintf(stderr, "graphics: a program built during the game took %.1f s%c", dt / 1e9, 10);
}
/* SNC_SHADERNONCE=<n> (tests): a line of its own in every shader, so that the driver has no stored copy of it */
static void shader_text(GLuint s, const char* src) {
    static int on = -1; static char line[64];
    if (on < 0) { const char* e = getenv("SNC_SHADERNONCE"); on = e && *e; if (on) snprintf(line, sizeof line, "const float nonce_ = %d.5;\n", atoi(e)); }
    const char* nl = on ? strchr(src, 10) : NULL;
    if (!nl) { glShaderSource(s, 1, &src, NULL); return; }
    const char* v[3] = {src, line, nl + 1};
    const GLint l[3] = {(GLint)(nl + 1 - src), (GLint)strlen(line), (GLint)strlen(nl + 1)};
    glShaderSource(s, 3, v, l);
}
static GLuint shader_start(GLenum type, const char* src) {    /* compiled when the driver gets to it: errors in link_check */
    GLuint s = glCreateShader(type);
    shader_text(s, src);
    glCompileShader(s);
    return s;
}
static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    shader_text(s, src);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "[gfx] shader error: %s\n%s\n", log, src);
    }
    return s;
}

static const char* VS_SRC =
    "#version 330 core\n"
    "layout(location=0) in vec4 a_pos; layout(location=1) in vec4 a_col0; layout(location=2) in vec4 a_col1;\n"
    "layout(location=3) in vec3 a_tex0; layout(location=4) in vec3 a_tex1; layout(location=5) in vec3 a_tex2;\n"
    "layout(location=6) in vec3 a_tex3; layout(location=7) in vec3 a_tex4; layout(location=8) in vec3 a_tex5;\n"
    "layout(location=9) in vec3 a_tex6; layout(location=10) in vec3 a_tex7;\n"
    "out vec4 v_col0; out vec4 v_col1; out vec3 v_tex0; out vec3 v_tex1; out vec3 v_tex2; out vec3 v_tex3;\n"
    "out vec3 v_tex4; out vec3 v_tex5; out vec3 v_tex6; out vec3 v_tex7;\n"
    "void main() {\n"
    "  gl_Position = vec4(a_pos.x, -a_pos.y, a_pos.z, a_pos.w);\n"   /* Dolphin: y flipped, EFB top row first */
    "  v_col0 = a_col0; v_col1 = a_col1;\n"
    "  v_tex0=a_tex0; v_tex1=a_tex1; v_tex2=a_tex2; v_tex3=a_tex3;\n"
    "  v_tex4=a_tex4; v_tex5=a_tex5; v_tex6=a_tex6; v_tex7=a_tex7;\n"
    "}\n";

/* GPU vertex stage (SNC_GPUVTX=1, gfx.h): the CPU stage of gfx_vtx.c as a vertex shader. XF words come from two
   uniform blocks (2026-11-23; was one 0x6E0-word block with the unused 0x100-0x3FF / 0x460-0x4FF in it, copied whole
   into the ring at every XF change - 19% of the GL thread at 240 Hz): XFH ("hot", what changes between draws:
   matrices, normal matrices, the registers - material colours, channel controls, texgen count) = 0x000-0x0FF at 0,
   0x400-0x45F at 0x100, registers 0x1000-0x105F at 0x160; XFC ("cold": in a race the lights change ~1% as often, the
   dual-texture matrices never) = 0x500-0x5FF at 0, lights 0x600-0x67F at 0x100. W(i) keeps the old numbering
   (i = 0x000-0x67F, 0x680 + j for register 0x1000 + j). Same formulas and order as gfx_decode_vertices /
   light_factor / lighting (Dolphin's VertexShaderGen / LightingShaderGen). */
#define XFH_WORDS 0x1C0
#define XFC_WORDS 0x180
#define XFH_AL 0x700u                                 /* XFH bytes rounded up to 256 (the cold block follows) */
#define XFU_CHUNK (XFH_AL + XFC_WORDS * 4u)           /* both blocks in the ring: 3328 bytes, a multiple of 128 */
static const char* VS_GPU_SRC =
    "#version 330 core\n"
    "layout(location=0) in vec3 a_pos; layout(location=1) in vec3 a_nrm;\n"
    "layout(location=2) in vec4 a_t01; layout(location=3) in vec4 a_t23; layout(location=4) in vec4 a_t45;\n"
    "layout(location=5) in vec4 a_t67; layout(location=6) in vec4 a_col0; layout(location=7) in vec4 a_col1;\n"
    "layout(location=8) in uvec4 a_m0; layout(location=9) in uvec4 a_m1; layout(location=10) in uvec4 a_m2;\n"
    "layout(location=11) in uvec4 a_bones; layout(location=12) in uvec4 a_wts; layout(location=13) in vec4 a_tan;\n"
    "layout(location=14) in vec4 a_fold; layout(location=15) in vec4 a_foldn;\n"
    "layout(std140) uniform SKIN { vec4 sk[1024]; };\n"
    "float FW(uint c) { return sk[c < 16u ? 1020u + (c >> 2u) : c < 32u ? 1008u + ((c - 16u) >> 2u) : c < 48u ? 1004u + ((c - 32u) >> 2u) : 1000u + ((c - 48u) >> 2u)][c & 3u]; }\n"
    "out vec3 v_vp; out vec3 v_vn; out vec4 v_tan; out vec4 v_vc0; out vec4 v_vc1; out vec3 v_bpos;\n"
    "layout(std140) uniform XFH { uvec4 xh[112]; };\nlayout(std140) uniform XFC { uvec4 xc[96]; };\n"
    "out vec4 v_col0; out vec4 v_col1; out vec3 v_tex0; out vec3 v_tex1; out vec3 v_tex2; out vec3 v_tex3;\n"
    "out vec3 v_tex4; out vec3 v_tex5; out vec3 v_tex6; out vec3 v_tex7;\n"
    "uint W(uint i) { return i < 0x500u ? xh[(i < 0x100u ? i : i - 0x300u) >> 2u][i & 3u] : i < 0x680u ? xc[(i - 0x500u) >> 2u][i & 3u] : xh[(i - 0x520u) >> 2u][i & 3u]; }\n"
    "uint WH(uint i) { return xh[i >> 2u][i & 3u]; }\n"
    "uint WC(uint i) { return xc[i >> 2u][i & 3u]; }\n"
    "float FH(uint i) { return uintBitsToFloat(WH(i)); }\n"
    "float FC(uint i) { return uintBitsToFloat(WC(i)); }\n"
    "float F(uint i) { return uintBitsToFloat(W(i)); }\n"
    "uint R(uint a) { return WH(a - 0x1000u + 0x160u); }\n"
    "float RF(uint a) { return uintBitsToFloat(R(a)); }\n"
    "vec4 C8(uint v) { return vec4(float((v >> 24u) & 255u), float((v >> 16u) & 255u), float((v >> 8u) & 255u), float(v & 255u)) / 255.0; }\n"
    "float MR(uint row, uint r, vec4 v) { uint a = ((row + r) * 4u) & 0xFFu; return FH(a) * v.x + FH(a + 1u) * v.y + FH(a + 2u) * v.z + FH(a + 3u) * v.w; }\n"
    "float lightf(uint i, uint dif, uint att, vec3 pos, vec3 nrm) {\n"
    "  uint L = 0x100u + 16u * i;\n"
    "  vec3 lpos = vec3(FC(L + 10u), FC(L + 11u), FC(L + 12u)), ldir = vec3(FC(L + 13u), FC(L + 14u), FC(L + 15u));\n"
    "  vec3 ca = vec3(FC(L + 4u), FC(L + 5u), FC(L + 6u)), da = vec3(FC(L + 7u), FC(L + 8u), FC(L + 9u));\n"
    "  vec3 d = lpos - pos; float attn = 1.0;\n"
    "  if (att == 3u) {\n"
    "    float dist2 = dot(d, d), dist = sqrt(dist2); if (dist > 0.0) d /= dist;\n"
    "    float c = max(dot(d, ldir), 0.0);\n"
    "    float num = ca.x + ca.y * c + ca.z * c * c, den = da.x + da.y * dist + da.z * dist2;\n"
    "    attn = max(num, 0.0) / (den != 0.0 ? den : 1e-30);\n"
    "  } else if (att == 1u) {\n"
    "    float len = length(d); if (len > 0.0) d /= len;\n"
    "    float nd = dot(nrm, d), h = dot(nrm, ldir), a = nd >= 0.0 ? max(h, 0.0) : 0.0;\n"
    "    float num = ca.x + ca.y * a + ca.z * a * a, den = da.x + da.y * a + da.z * a * a;\n"
    "    attn = max(num, 0.0) / (den != 0.0 ? den : 1e-30);\n"
    "  } else { float len = length(d); if (len > 0.0) d /= len; }\n"
    "  float dt = dot(nrm, d);\n"
    "  return dif == 0u ? attn : dif == 1u ? dt * attn : max(dt, 0.0) * attn;\n"
    "}\n"
    "vec4 chan(uint ch, vec3 pos, vec3 nrm, vec4 vcol) {\n"
    "  vec4 res;\n"
    "  for (uint part = 0u; part < 2u; part++) {\n"
    "    uint ctl = R((part == 1u ? 0x1010u : 0x100Eu) + ch);\n"
    "    vec4 mat = (ctl & 1u) != 0u ? vcol : C8(R(0x100Cu + ch));\n"
    "    vec4 amb = (ctl & 0x40u) != 0u ? vcol : C8(R(0x100Au + ch));\n"
    "    vec4 acc;\n"
    "    if ((ctl & 2u) != 0u) {\n"
    "      acc = amb;\n"
    "      uint mask = ((ctl >> 2u) & 15u) | (((ctl >> 11u) & 15u) << 4u), dif = (ctl >> 7u) & 3u, att = (ctl >> 9u) & 3u;\n"
    "      for (uint i = 0u; i < 8u; i++) if ((mask & (1u << i)) != 0u) acc += lightf(i, dif, att, pos, nrm) * C8(WC(0x100u + 16u * i + 3u));\n"
    "      acc = mat * clamp(acc, 0.0, 1.0);\n"
    "    } else acc = mat;\n"
    "    if (part == 0u) res.rgb = acc.rgb; else res.a = acc.a;\n"
    "  }\n"
    "  return res;\n"
    "}\n"
    "void main() {\n"
    "  uint pn = a_m0.x; bool hasn = (a_m2.y & 1u) != 0u;\n"
    "  vec3 P = a_pos, N = a_nrm, T = a_tan.xyz; v_bpos = a_pos;\n"
    "  if ((a_m2.y & 2u) != 0u) {\n"
    "    vec3 bp = a_pos, bn = a_nrm;\n"
    /* a native model's fold layer (nmodel.c 'FLD1'): its move / normal change x its channel's strength (palette entry
       255); without the layer buffer the attribute is (0, 0, 0, 1): no channel */
    /* (R11: 64 channels - palette entries 255, 252, 251, 250) */
    "    if (a_fold.w > 1.5) { uint fc = uint(a_fold.w + 0.5) - 2u; float fw = FW(fc);\n"
    "      bp += fw * a_fold.xyz; bn += fw * a_foldn.xyz; }\n"
    /* (R11 / R12) a native model's ripple (nmodel.c fold driver 249, palette entry 249: per slot (bone, strength x
       direction, phase, k), (cheek's middle, reach)): a short wave front running down the cheek (strength > 0) or up
       it (< 0) from its edge - s = the way along it, the front at phase / k, about a wavelength either side - on every
       point weighted to that bone (x its weight) within the reach, along its normal: the buttocks' aftershock. Only on
       models with a fold buffer (a_fold.w is then never 1) */
    "    if (abs(a_fold.w - 1.0) > 0.25) for (uint q = 0u; q < 4u; q++) { uint qb = q < 2u ? 996u + 2u * q : 992u + 2u * (q - 2u); vec4 R0 = sk[qb], R1 = sk[qb + 1u];\n"
    "      if (R0.y == 0.0) continue;\n"
    "      float wq = 0.0; for (int k2 = 0; k2 < 4; k2++) if (float(a_bones[k2]) == R0.x) wq += float(a_wts[k2]) / 128.0;\n"
    "      vec3 d = a_pos - R1.xyz; float r = length(d); if (wq <= 0.0 || r >= R1.w) continue;\n"
    "      float sg = sign(R0.y), s = sg * (R1.y - a_pos.y) + R1.w, ph = R0.w * s - R0.z, sf = ph * 0.15915;\n"
    "      float u = 1.0 - r / R1.w, f = u * u * (3.0 - 2.0 * u) * exp(-sf * sf) * min(wq, 1.0) * abs(R0.y);\n"
    "      vec3 g = vec3(0.0, -sg, 0.0), t = g - dot(g, a_nrm) * a_nrm; float tl = length(t); t = tl > 1e-6 ? t / tl : vec3(0.0);\n"
    "      bp += f * sin(ph) * a_nrm; bn -= f * R0.w * cos(ph) * t; }\n"
    /* (R15) the crotch's squeeze / stretch (nmodel.c fold driver 247, palette entry 247): within the reach of the
       centre (soft falloff), her legs closing squeeze it in from the sides (x towards the middle by the squeeze share)
       with small folds running front to back (sin(k |x|) along the normal), opening widens it (widen share) */
    "    if (abs(a_fold.w - 1.0) > 0.25) { vec4 Q0 = sk[988u], Q1 = sk[989u], Q2 = sk[990u], Q3 = sk[991u];\n"
    "      if (Q3.w > 0.5 && Q0.x + Q0.y > 0.0) { vec3 dq = (a_pos - vec3(Q0.z, Q0.w, Q1.x)) / Q2.xyz; float q2 = dot(dq, dq);\n"
    "        if (q2 < 1.0) { float g = (1.0 - q2) * (1.0 - q2), x = a_pos.x - Q0.z, ph = Q1.z * abs(x);\n"
    "          bp.x -= x * (Q1.w * Q0.x - Q2.w * Q0.y) * g;\n"
    "          bp += Q1.y * Q0.x * g * sin(ph) * a_nrm; bn.x -= Q1.y * Q0.x * g * Q1.z * cos(ph) * sign(x); } } }\n"
    /* (2026-11-30) a rising breast's top fullness (nmodel.c nmodel_folds, palette entry 246: per breast (bone, rise,
       gain), (band bottom y, -, middle x, half width)): the skin above it that its rise squeezes into a straight ramp
       (its weight w on that breast's bone fades from 1 to 0 there) bunches up and bulges out FORWARDS (bind +z: every
       layer the same - along each one's own normal the straps tore) by gain x rise x 4 w (1 - w), above the band's
       bottom, fading out sideways: towards her middle from 0.25 to 0.7 of its half width, towards her side (the suit's
       edge trim there has no breast weight: it split off) from 0 to 0.4. (By position instead of weight: the strap's
       marker and the edge trim moved apart.) */
    "    if (abs(a_fold.w - 1.0) > 0.25) for (uint q = 0u; q < 2u; q++) { vec4 L0 = sk[984u + 2u * q], L1 = sk[985u + 2u * q];\n"
    "      if (L0.y <= 0.0) continue;\n"
    "      float wl = 0.0; for (int k2 = 0; k2 < 4; k2++) if (float(a_bones[k2]) == L0.x) wl += float(a_wts[k2]) / 128.0;\n"
    "      if (wl <= 0.0 || wl >= 1.0) continue;\n"
    "      float dx = (a_pos.x - L1.z) * sign(L1.z), sf = dx > 0.0 ? 1.0 - smoothstep(0.0, 0.4 * L1.w, dx) : 1.0 - smoothstep(0.25 * L1.w, 0.7 * L1.w, -dx);\n"
    "      bp += L0.z * L0.y * 4.0 * wl * (1.0 - wl) * smoothstep(L1.x - 0.02, L1.x + 0.02, a_pos.y) * sf * vec3(0.0, 0.0, 1.0); }\n"
    "    vec3 sp = vec3(0.0), sn = vec3(0.0), st = vec3(0.0);\n"
    "    vec3 lp = vec3(0.0), ln = vec3(0.0), rp = vec3(0.0), rn = vec3(0.0); float lw = 0.0, rw = 0.0;\n"
    "    bool hb = abs(a_fold.w - 1.0) > 0.25 && (sk[980u].w > 0.0 || sk[982u].w > 0.0);\n"
    "    for (int k = 0; k < 4; k++) {\n"
    "      float w = float(a_wts[k]) / 128.0; if (w <= 0.0) continue;\n"
    "      uint b = a_bones[k] * 4u;\n"
    "      vec3 r = sk[b].xyz, u = sk[b + 1u].xyz, at = sk[b + 2u].xyz, t = sk[b + 3u].xyz;\n"
    "      vec3 pk = w * (r * bp.x + u * bp.y + at * bp.z + t), nk = w * (r * bn.x + u * bn.y + at * bn.z);\n"
    "      sp += pk; sn += nk;\n"
    "      st += w * (r * T.x + u * T.y + at * T.z);\n"
    "      if (hb) { float tg = sk[b + 2u].w; if (abs(tg - 1.0) < 0.1) { lp += pk; ln += nk; lw += w; } else if (abs(tg - 2.0) < 0.1) { rp += pk; rn += nk; rw += w; } }\n"
    "    }\n"
    /* (2026-11-30, the user: "Her buttocks should stay round and good looking even in big bends") ROUND IN DEEP BENDS:
       in the band where her pelvis-side bones hand over to a thigh (weight w on that leg's bones, tagged 1 / 2 in each
       palette entry's at.w by nmodel.c), the point is TURNED about the hip's rotation axis by w x the thigh's turn
       (keeping its distance from the joint) instead of linearly blended (which averages two positions and caves the
       buttocks in) - plus w x the thigh side's own offset from that rigid turn (its bounce). Palette entry 245 per leg:
       (a point on the axis, fade-in 0..1), (axis, angle in rad); the fade-in comes with the angle (F1: from / full at) */
    "    if (hb) for (uint q = 0u; q < 2u; q++) { vec4 H0 = sk[980u + 2u * q], H1 = sk[981u + 2u * q];\n"
    "      float wq = q == 0u ? lw : rw; if (H0.w <= 0.0 || wq <= 0.001 || wq >= 0.999) continue;\n"
    "      vec3 qp = q == 0u ? lp : rp, qn = q == 0u ? ln : rn;\n"
    "      vec3 pp = (sp - qp) / (1.0 - wq), pt = qp / wq, ax = H1.xyz, c = H0.xyz;\n"
    "      vec3 v = pp - c; float a1 = wq * H1.w, a2 = H1.w;\n"
    "      vec3 v1 = v * cos(a1) + cross(ax, v) * sin(a1) + ax * dot(ax, v) * (1.0 - cos(a1));\n"
    "      vec3 v2 = v * cos(a2) + cross(ax, v) * sin(a2) + ax * dot(ax, v) * (1.0 - cos(a2));\n"
    "      vec3 sph = c + v1 + wq * (pt - (c + v2));\n"
    "      vec3 nb = sn - qn, nb1 = nb * cos(a1) + cross(ax, nb) * sin(a1) + ax * dot(ax, nb) * (1.0 - cos(a1));\n"
    "      sp = mix(sp, sph, H0.w); sn = mix(sn, nb1 + qn, H0.w); }\n"
    "    P = sp; N = sn; T = st;\n"
    /* a native model's arm push (nmodel.c 'PSH1'): the side of her chest moved out of her upper arms' capsules
       (palette entry 254: (A, radius), (B, scale) each), every layer by the outer layer's amount (its depth below it
       added to the radius), spreading softly round the contact (entry 253); a_foldn.w = depth in 0.1 mm steps +
       softness x 0.999 */
    "    float pw = a_foldn.w, so = pw > 0.0 ? fract(pw) / 0.999 : 0.0;\n"
    "    if (so > 0.0) { float dep = floor(pw) * 0.0001;\n"
    "      for (uint c = 0u; c < 2u; c++) { vec4 A = sk[1016u + 2u * c], B = sk[1017u + 2u * c]; if (A.w <= 0.0) continue;\n"
    "        vec3 ab = B.xyz - A.xyz; float t0 = dot(P - A.xyz, ab) / max(dot(ab, ab), 1e-12), t = clamp(t0, 0.0, 1.0);\n"
    "        if (sk[1015u][c] > 0.5 && t0 < 0.0) continue;   /* (a thigh cone: open at its start - not round the hip) */\n"
    "        float tp = sk[1012u][2u + c]; tp = tp > 0.0 ? tp : 1.0;   /* (a cone: the radius at b x tp) */\n"
    "        float rs = sk[1013u][2u + c]; rs = rs > 0.0 ? rs : 1.0;   /* (its radius x: grows as the hip bends) */\n"
    "        vec3 d = P - (A.xyz + t * ab); float l = length(d), R = A.w * mix(1.0, tp, t) * rs + dep * B.w, F = sk[1012u][c], m = 0.0;\n"
    "        float Ri = R - 0.5 * F;   /* soft (entry 253: spread F): inside Ri out to R, then (Ri + F - l)^2 / 2F */\n"
    "        if (F <= 0.0) m = max(R - l, 0.0); else if (l < Ri) m = Ri - l + 0.5 * F; else if (l < Ri + F) m = (Ri + F - l) * (Ri + F - l) / (2.0 * F);\n"
    "        m *= sk[1013u][c];   /* (its strength: a thigh cone only as that hip bends - nmodel_folds) */\n"
    "        if (m > 0.0 && l > 1e-6) P += so * m * d / l; } }\n"
    "  }\n"
    "  vec4 p4 = vec4(P, 1.0);\n"
    "  vec3 vp = vec3(MR(pn, 0u, p4), MR(pn, 1u, p4), MR(pn, 2u, p4));\n"
    "  vec3 vn = vec3(0.0, 0.0, 1.0), vt = vec3(0.0);\n"
    "  if (hasn) {\n"
    "    uint nb = 0x100u + 3u * (pn & 31u);\n"
    "    for (uint r = 0u; r < 3u; r++) vn[r] = FH(nb + 3u * r) * N.x + FH(nb + 3u * r + 1u) * N.y + FH(nb + 3u * r + 2u) * N.z;\n"
    "    for (uint r = 0u; r < 3u; r++) vt[r] = FH(nb + 3u * r) * T.x + FH(nb + 3u * r + 1u) * T.y + FH(nb + 3u * r + 2u) * T.z;\n"
    "    float l = length(vn); if (l > 0.0) vn /= l;\n"
    "  }\n"
    "  v_vp = vp; v_vn = vn; v_tan = vec4(vt, a_tan.w); v_vc0 = a_col0; v_vc1 = a_col1;\n"
    "  float cx, cy, cz, cw;\n"
    "  if (R(0x1026u) == 0u) { cx = RF(0x1020u) * vp.x + RF(0x1021u) * vp.z; cy = RF(0x1022u) * vp.y + RF(0x1023u) * vp.z;\n"
    "                         cz = RF(0x1024u) * vp.z + RF(0x1025u); cw = -vp.z; }\n"
    "  else { cx = RF(0x1020u) * vp.x + RF(0x1021u); cy = RF(0x1022u) * vp.y + RF(0x1023u); cz = RF(0x1024u) * vp.z + RF(0x1025u); cw = 1.0; }\n"
    "  float zgl = 2.0 * (RF(0x101Fu) * cw + RF(0x101Cu) * cz) / 16777215.0 - cw;\n"
    "  gl_Position = vec4(cx, -cy, zgl, cw);\n"
    "  uint numchan = R(0x1009u) & 3u, numtex = R(0x103Fu) & 15u;\n"
    "  vec4 col[2];\n"
    "  col[0] = numchan > 0u ? chan(0u, vp, vn, a_col0) : vec4(0.0);\n"
    "  col[1] = numchan > 1u ? chan(1u, vp, vn, a_col1) : vec4(0.0);\n"
    "  v_col0 = col[0]; v_col1 = col[1];\n"
    "  vec2 tc[8] = vec2[8](a_t01.xy, a_t01.zw, a_t23.xy, a_t23.zw, a_t45.xy, a_t45.zw, a_t67.xy, a_t67.zw);\n"
    "  uint tm[8] = uint[8](a_m0.y, a_m0.z, a_m0.w, a_m1.x, a_m1.y, a_m1.z, a_m1.w, a_m2.x);\n"
    "  bool dual = (R(0x1012u) & 1u) != 0u;\n"
    "  vec3 o[8];\n"
    "  for (uint t = 0u; t < 8u; t++) {\n"
    "    o[t] = vec3(0.0, 0.0, 1.0);\n"
    "    if (t >= numtex) continue;\n"
    "    uint info = R(0x1040u + t);\n"
    "    uint type = (info >> 4u) & 7u, src = (info >> 7u) & 31u, stq = (info >> 1u) & 1u, abc1 = (info >> 2u) & 1u;\n"
    "    if (type == 2u || type == 3u) { o[t] = vec3(col[type - 2u].xy, 1.0); continue; }\n"
    "    vec4 inp = vec4(0.0, 0.0, 1.0, 1.0);\n"
    "    if (src == 0u) inp.xyz = P; else if (src == 1u) inp.xyz = N;\n"
    "    else if (src == 2u) inp.xyz = a_col0.rgb; else if (src >= 5u && src <= 12u) inp.xy = tc[src - 5u];\n"
    "    if (abc1 == 0u) inp.z = 1.0;\n"
    "    if (type == 1u) { o[t] = o[(info >> 12u) & 7u]; continue; }\n"
    "    vec3 res = vec3(MR(tm[t], 0u, inp), MR(tm[t], 1u, inp), stq != 0u ? MR(tm[t], 2u, inp) : 1.0);\n"
    "    if (dual) {\n"
    "      uint pi = R(0x1050u + t);\n"
    "      vec4 q = vec4(res, 1.0);\n"
    "      if ((pi & 0x100u) != 0u) { float l = length(q.xyz); if (l > 0.0) q.xyz /= l; }\n"
    "      uint base = (pi & 63u) * 4u;\n"
    "      for (uint k = 0u; k < 3u; k++) res[k] = FC(base + 4u * k) * q.x + FC(base + 4u * k + 1u) * q.y + FC(base + 4u * k + 2u) * q.z + FC(base + 4u * k + 3u) * q.w;\n"
    "    }\n"
    "    o[t] = res;\n"
    "  }\n"
    "  v_tex0 = o[0]; v_tex1 = o[1]; v_tex2 = o[2]; v_tex3 = o[3]; v_tex4 = o[4]; v_tex5 = o[5]; v_tex6 = o[6]; v_tex7 = o[7];\n"
    "}\n";

typedef struct { u64 hash, key; GLuint prog; GLint u_reg, u_konst, u_aref, u_samp; int last[34]; bool have;
                 GLuint fs;
                 GLuint nprog; GLint nu_reg, nu_konst, nu_aref, nu_nflip, nu_look0, nu_look1, nu_look2, nu_look3, nu_look4, nu_look5, nu_look6, nu_look7, nu_look8, nu_look9, nu_lmat, nu_shm; int nlast[34]; bool nhave; } Prog;   /* n: normal maps */
static Prog g_progs[1024];
static int g_nprogs;

static u64 fnv64(const void* p, size_t n, u64 h) {
    const u8* b = (const u8*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001B3ull; }
    return h;
}

typedef struct { char* s; size_t n, cap; } Str;
static void sadd(Str* s, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (s->n + (size_t)k + 1 > s->cap) { s->cap = (s->cap + k + 1) * 2; s->s = (char*)realloc(s->s, s->cap); }
    memcpy(s->s + s->n, buf, (size_t)k + 1);
    s->n += (size_t)k;
}

static const char* CIN[16] = {"prev.rgb", "prev.aaa", "c0.rgb", "c0.aaa", "c1.rgb", "c1.aaa", "c2.rgb", "c2.aaa",
                              "textemp.rgb", "textemp.aaa", "rastemp.rgb", "rastemp.aaa", "ivec3(255,255,255)",
                              "ivec3(128,128,128)", "konsttemp.rgb", "ivec3(0,0,0)"};
static const char* AIN[8] = {"prev.a", "c0.a", "c1.a", "c2.a", "textemp.a", "rastemp.a", "konsttemp.a", "0"};
static const char* COUT[4] = {"prev.rgb", "c0.rgb", "c1.rgb", "c2.rgb"};
static const char* AOUT[4] = {"prev.a", "c0.a", "c1.a", "c2.a"};
static const char* KC[32] = {"255,255,255", "223,223,223", "191,191,191", "159,159,159", "128,128,128", "96,96,96",
                             "64,64,64", "32,32,32", "0,0,0", "0,0,0", "0,0,0", "0,0,0", "u_konst[0].rgb",
                             "u_konst[1].rgb", "u_konst[2].rgb", "u_konst[3].rgb", "u_konst[0].rrr", "u_konst[1].rrr",
                             "u_konst[2].rrr", "u_konst[3].rrr", "u_konst[0].ggg", "u_konst[1].ggg", "u_konst[2].ggg",
                             "u_konst[3].ggg", "u_konst[0].bbb", "u_konst[1].bbb", "u_konst[2].bbb", "u_konst[3].bbb",
                             "u_konst[0].aaa", "u_konst[1].aaa", "u_konst[2].aaa", "u_konst[3].aaa"};
static const char* KA[32] = {"255", "223", "191", "159", "128", "96", "64", "32", "0", "0", "0", "0", "0", "0", "0",
                             "0", "u_konst[0].r", "u_konst[1].r", "u_konst[2].r", "u_konst[3].r", "u_konst[0].g",
                             "u_konst[1].g", "u_konst[2].g", "u_konst[3].g", "u_konst[0].b", "u_konst[1].b",
                             "u_konst[2].b", "u_konst[3].b", "u_konst[0].a", "u_konst[1].a", "u_konst[2].a",
                             "u_konst[3].a"};
static const char RGBA[4] = {'r', 'g', 'b', 'a'};

static void tev_regular(Str* s, const char* comp, u32 bias, u32 sub, u32 scale) {
    static const char* bias_t[4] = {"", " + 128", " - 128", ""};
    static const char* left[4] = {"", " << 1", " << 2", ""};
    static const char* right[4] = {"", "", "", " >> 1"};
    sadd(s, "(((tevin_d.%s%s)%s) %c (((((tevin_a.%s<<8) + (tevin_b.%s-tevin_a.%s)*(tevin_c.%s+(tevin_c.%s>>7)))%s)%s)>>8))%s",
         comp, bias_t[bias], left[scale], sub ? '-' : '+', comp, comp, comp, comp, comp, left[scale],
         scale != 3 ? (sub ? " + 127" : " + 128") : "", right[scale]);
}

/* nmap: the normal-map variant (native models, gfx_draw_nmodel): the colour channels are lit per pixel - the
   vertex shader's own light functions (XF lights, channel controls) with the normal from the normal map on unit 8,
   in the tangent frame of the model, sampled at TEV stage 0's texture coordinate */
static void sadd_raw(Str* s, const char* t, size_t n) {
    if (s->n + n + 1 > s->cap) { s->cap = (s->cap + n + 1) * 2; s->s = (char*)realloc(s->s, s->cap); }
    memcpy(s->s + s->n, t, n); s->n += n; s->s[s->n] = 0;
}
static bool g_fs_flat;                          /* the texture coordinates need no division (prog_key) */
static u32 fs_coords(void);
/* the same numbers in floats (2026-12-29): every value is a whole number below 2^18, so a float holds it exactly, and an old
   graphics chip (HD 4000) multiplies floats several times faster than integers. Only what does something is written.
   false: a compare stage - the integer text below. SNC_FSGEN=0: always that one (tests) */
static bool gen_fragment_float(Str* s) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_FSGEN"); on = !(e && *e == '0'); }
    const u32 gm = gx_bp[0x00], nstages = ((gm >> 10) & 15) + 1, ntexgen = gm & 15;
    if (!on) return false;
    for (u32 n = 0; n < nstages; n++) for (u32 i = 0; i < 2; i++) if (((gx_bp[0xC0 + 2 * n + i] >> 16) & 3) == 3) return false;
    static const char* RN[4] = {"prev", "c0", "c1", "c2"};
    u32 use = fs_coords(), ch = 0;
    for (u32 n = 0; n < nstages; n++) { const u32 c = gx_bp[0x28 + n / 2] >> ((n & 1) ? 19 : 7) & 7; if (c < 2) ch |= 1u << c; }
    sadd(s, "#version 330 core\n");
    for (u32 t = 0; t < 8; t++) if (use & (1u << t)) sadd(s, "in vec3 v_tex%u;\n", t);
    for (u32 c = 0; c < 2; c++) if (ch & (1u << c)) sadd(s, "in vec4 v_col%u;\n", c);
    sadd(s, "uniform sampler2D samp[8]; uniform ivec4 u_reg[4]; uniform ivec4 u_konst[4]; uniform ivec4 u_aref;\n"
            "out vec4 ocol;\n"
            "float M(float v) { return v - 256.0 * floor(v * 0.00390625); }\n"        /* v & 255 */
            "vec3 M(vec3 v) { return v - 256.0 * floor(v * 0.00390625); }\n"
            "void main() {\n"
            "  vec4 prev = vec4(u_reg[0]), c0 = vec4(u_reg[1]), c1 = vec4(u_reg[2]), c2 = vec4(u_reg[3]), tex = vec4(0.0);\n");
    for (u32 c = 0; c < 2; c++) if (ch & (1u << c)) sadd(s, "  vec4 col%u = round(clamp(v_col%u, 0.0, 1.0) * 255.0);\n", c, c);
    bool in[2][4] = {{0}};                                    /* the register's colour / alpha is 0 .. 255 for sure */
    for (u32 n = 0; n < nstages; n++) {
        const u32 order = gx_bp[0x28 + n / 2] >> ((n & 1) ? 12 : 0), texmap = order & 7, tc = (order >> 3) & 7, chan = (order >> 7) & 7;
        const u32 ksel = gx_bp[0xF6 + n / 2], kcs = (ksel >> ((n & 1) ? 14 : 4)) & 31, kas = (ksel >> ((n & 1) ? 19 : 9)) & 31;
        const u32 ac = gx_bp[0xC1 + 2 * n];
        char sw[2][5];
        for (int i = 0; i < 2; i++) {                         /* rasterised colour, texture */
            const u32 w = i ? (ac >> 2) & 3 : ac & 3, rg = gx_bp[0xF6 + 2 * w], ba = gx_bp[0xF7 + 2 * w];
            sw[i][0] = RGBA[rg & 3]; sw[i][1] = RGBA[(rg >> 2) & 3]; sw[i][2] = RGBA[ba & 3]; sw[i][3] = RGBA[(ba >> 2) & 3]; sw[i][4] = 0;
        }
        if ((order >> 6 & 1) && ntexgen > 0) {
            if (g_fs_flat) sadd(s, "  tex = round(texture(samp[%u], v_tex%u.xy) * 255.0).%s;\n", texmap, tc, sw[1]);
            else sadd(s, "  tex = round(texture(samp[%u], v_tex%u.xy / (v_tex%u.z == 0.0 ? 1.0 : v_tex%u.z)) * 255.0).%s;\n", texmap, tc, tc, tc, sw[1]);
        } else sadd(s, ntexgen ? "  tex = vec4(255.0);\n" : "  tex = vec4(0.0);\n");
        for (u32 part = 0; part < 2; part++) {
            const u32 e = gx_bp[0xC0 + 2 * n + part], bias = (e >> 16) & 3, sub = (e >> 18) & 1, clampb = (e >> 19) & 1,
                      scale = (e >> 20) & 3, dest = (e >> 22) & 3;
            const char* T = part ? "float" : "vec3";
            char x[4][64]; bool zero[4], ok[4]; u32 id[4];   /* a, b, c, d */
            for (u32 i = 0; i < 4; i++) {
                const u32 v = part ? (i == 3 ? e >> 4 : e >> (13 - 3 * i)) & 7 : (e >> (12 - 4 * i)) & 15;
                id[i] = v; zero[i] = v == (part ? 7u : 15u); ok[i] = true;
                char* o = x[i]; const size_t z = sizeof x[i];
                if (zero[i]) snprintf(o, z, "%s(0.0)", T);
                else if (part ? v < 4 : v < 8) {              /* a register */
                    const u32 r = part ? v : v >> 1, al = part || (v & 1);
                    snprintf(o, z, "%s.%s", RN[r], part ? "a" : al ? "aaa" : "rgb"); ok[i] = in[al][r];
                } else if (part ? v == 4 : v < 10) snprintf(o, z, "tex.%s", part ? "a" : v & 1 ? "aaa" : "rgb");
                else if (part ? v == 5 : v < 12) {
                    char w[5]; memcpy(w, sw[0], 5);
                    if (part || (v & 1)) { w[0] = w[1] = w[2] = sw[0][3]; }
                    w[part ? 1 : 3] = 0;
                    if (chan < 2) snprintf(o, z, "col%u.%s", chan, w); else { snprintf(o, z, "%s(0.0)", T); zero[i] = true; }
                } else if (!part && v < 14) snprintf(o, z, v == 12 ? "vec3(255.0)" : "vec3(128.0)");
                else { snprintf(o, z, "%s(%s)", T, part ? KA[kas] : KC[kcs]); ok[i] = strstr(o, "u_") == NULL; }
                if (i < 3 && !ok[i]) { char t[64]; snprintf(t, sizeof t, "M(%s)", o); memcpy(o, t, sizeof t); }
            }
            static const char* MUL[4] = {"", " * 2.0", " * 4.0", ""};
            sadd(s, "  %s.%s = ", RN[dest], part ? "a" : "rgb");
            char mix[320]; bool some = true, bound = true;    /* mix: the blended part, already shifted down */
            if (zero[2] || (id[0] == id[1])) {                /* c 0, or a = b: a */
                if (zero[0]) some = false;
                snprintf(mix, sizeof mix, "%s%s", x[0], MUL[scale]);
            } else {
                char f[96], num[240];
                snprintf(f, sizeof f, "(%s + floor(%s * 0.0078125))", x[2], x[2]);
                if (zero[0]) snprintf(num, sizeof num, "%s * %s", x[1], f);
                else if (zero[1]) snprintf(num, sizeof num, "%s * (256.0 - %s)", x[0], f);
                else snprintf(num, sizeof num, "%s * 256.0 + (%s - %s) * %s", x[0], x[1], x[0], f);
                if (scale == 0 || scale == 3) snprintf(mix, sizeof mix, "floor((%s%s) * 0.00390625)", num, scale == 3 ? "" : sub ? " + 127.0" : " + 128.0");
                else snprintf(mix, sizeof mix, "floor(((%s)%s + %s) * 0.00390625)", num, MUL[scale], sub ? "127.0" : "128.0");
                if (zero[0] && zero[1]) some = false;
            }
            char sum[480], base[128] = "";
            static const char* BIAS[3] = {"", " + 128.0", " - 128.0"};
            if (!zero[3] || bias) snprintf(base, sizeof base, "(%s%s)%s", x[3], BIAS[bias], MUL[scale]);
            if (!some && !*base) snprintf(sum, sizeof sum, "%s(0.0)", T);
            else if (!some) snprintf(sum, sizeof sum, "%s", base);
            else if (!*base) snprintf(sum, sizeof sum, "%s%s", sub ? "-" : "", mix);
            else snprintf(sum, sizeof sum, "%s %c %s", base, sub ? '-' : '+', mix);
            /* 0 .. 255 without a clamp: one term, not scaled up or turned round */
            bound = !bias && (scale == 0 || scale == 3) && ((some && !*base && !sub) || (!some && (!*base || ok[3])));
            if (scale == 3 && (some || *base)) { char t[480]; snprintf(t, sizeof t, "floor((%.460s) * 0.5)", sum); memcpy(sum, t, sizeof t); }
            if (bound) sadd(s, "%s;\n", sum);
            else sadd(s, clampb ? "clamp(%s, 0.0, 255.0);\n" : "clamp(%s, -1024.0, 1023.0);\n", sum);
            in[part][dest] = bound || clampb;
        }
    }
    if (!in[0][0]) sadd(s, "  prev.rgb = M(prev.rgb);\n");
    if (!in[1][0]) sadd(s, "  prev.a = M(prev.a);\n");
    const u32 at = gx_bp[0xF3], f0 = (at >> 16) & 7, f1 = (at >> 19) & 7, op = (at >> 22) & 3;
    static const char* OP[8] = {"false", "(prev.a < %s)", "(prev.a == %s)", "(prev.a <= %s)", "(prev.a > %s)",
                                "(prev.a != %s)", "(prev.a >= %s)", "true"};
    static const char* LO[4] = {" && ", " || ", " != ", " == "};
    char t0[48], t1[48];
    snprintf(t0, sizeof t0, OP[f0], "float(u_aref.x)");
    snprintf(t1, sizeof t1, OP[f1], "float(u_aref.y)");
    if (f0 == 7 && f1 == 7 && (op == 0 || op == 1 || op == 3)) {}                  /* always */
    else if (op == 0 && f1 == 7) sadd(s, "  if (!%s) discard;\n", t0);
    else sadd(s, "  if (!((%s)%s(%s))) discard;\n", t0, LO[op], t1);
    sadd(s, "  if (prev.a == 1.0) prev.a = 0.0;\n  ocol = prev / 255.0;\n}\n");
    return true;
}
static void gen_fragment(Str* s, bool nmap) {
    if (!nmap && gen_fragment_float(s)) return;
    u32 gm = gx_bp[0x00];
    u32 nstages = ((gm >> 10) & 15) + 1, ntexgen = gm & 15;
    if (nmap) {
        sadd(s, "#version 330 core\nin vec4 v_col0; in vec4 v_col1; in vec3 v_tex0; in vec3 v_tex1; in vec3 v_tex2; in vec3 v_tex3;\n"
                "in vec3 v_tex4; in vec3 v_tex5; in vec3 v_tex6; in vec3 v_tex7;\nin vec3 v_vp; in vec3 v_vn; in vec4 v_tan; in vec4 v_vc0; in vec4 v_vc1; in vec3 v_bpos;\n"
                "layout(std140) uniform XFH { uvec4 xh[112]; };\nlayout(std140) uniform XFC { uvec4 xc[96]; };\nuniform sampler2D u_nrm;\n"
                "uniform vec4 u_look0, u_look1, u_look2, u_look3, u_look4, u_look5, u_look6, u_look7, u_look8, u_look9, u_lmat; uniform vec4 u_nflip;\n"
                "uniform mat4 u_shm; uniform sampler2DShadow u_shmap;\n");
        const char* a = strstr(VS_GPU_SRC, "uint W(uint i)");             /* W .. chan(): the light functions */
        const char* b = strstr(VS_GPU_SRC, "void main()");
        if (a && b && b > a) sadd_raw(s, a, (size_t)(b - a));
        u32 tc = (gx_bp[0x28] >> 3) & 7;
        /* the native model's own look (2026-11-23, the custom character: the game's dark purple ambient and per-vertex light made her
           pale textures flat and purple): colour channel 0 per pixel with u_look0 = (on, ambient tint kept 0..1,
           brightness floor, rim strength), u_look1 = (light / shadow edge, edge softness - 0: the game's smooth
           falloff, overall gain). Off (x = 0): the game's chan() as before.
           2026-11-26 (the dev build's model look tab): u_look1.w the light curve (shading contrast; 0 / 1 off), u_look2 = (sun,
           ambient strength, rim power, contact shadows), u_look3 = (exposure, contrast, saturation, mid-tones) on
           the final textured colour (grade). At their defaults the result is exactly the old one. */
        /* (R21) g_sh: her own cast shadow (shadow map) on the light u_lmat.y, 1 = lit; u_lmat = (material kind: 1 hair,
           2 eye; shadow light; shadow strength; shadow texel in view units) */
        static const char* nm_look =
                "float g_sh = 1.0;\n"
                "vec3 look(vec3 pos, vec3 nrm, vec4 vcol) {\n"
                "  uint ctl = R(0x100Eu);\n"
                "  vec4 mat = (ctl & 1u) != 0u ? vcol : C8(R(0x100Cu));\n"
                "  vec4 amb = (ctl & 0x40u) != 0u ? vcol : C8(R(0x100Au));\n"
                "  if ((ctl & 1u) == 0u) mat.rgb *= u_look2.w == 1.0 ? vcol.rgb : mix(vec3(1.0), vcol.rgb, u_look2.w);\n"   /* (her baked contact shadows in the vertex colour,
                                                                     white elsewhere; 2026-11-26) */
                "  if ((ctl & 2u) == 0u) return mat.rgb;\n"
                "  float ly = dot(amb.rgb, vec3(0.299, 0.587, 0.114));\n"
                "  vec3 acc = max(mix(vec3(ly), amb.rgb, u_look0.y) * u_look2.y, vec3(u_look0.z));\n"
                "  uint mask = ((ctl >> 2u) & 15u) | (((ctl >> 11u) & 15u) << 4u), att = (ctl >> 9u) & 3u;\n"
                "  float rx = 1.0 - max(dot(nrm, normalize(-pos)), 0.0);\n"
                "  float rim = u_look0.w * (u_look2.z == 3.0 ? pow(rx, 3.0) : pow(rx, u_look2.z));\n"
                "  for (uint i = 0u; i < 8u; i++) if ((mask & (1u << i)) != 0u) {\n"
                "    float d = lightf(i, 2u, att, pos, nrm);\n"
                /* (R21) key light from above: her main light turned towards an anime key light (view space: up, towards
                   the camera, u_look9.w to the side) by u_look9.z - the game's sun sits below her in view space */
                "    if (float(i) == u_lmat.y && u_look9.z > 0.0) { uint Lk = 0x100u + 16u * i;\n"
                "      vec3 kd = normalize(mix(normalize(vec3(FC(Lk + 10u), FC(Lk + 11u), FC(Lk + 12u)) - pos), normalize(vec3(0.6 * u_look9.w, 0.8, 0.55)), u_look9.z));\n"
                "      d = max(dot(nrm, kd), 0.0); }\n"
                /* (the key light also turns the game's yellow sun (CCC47F) towards a neutral, slightly pink white) */
                "    vec3 lcol = C8(W(0x600u + 16u * i + 3u)).rgb;\n"
                "    if (float(i) == u_lmat.y && u_look9.z > 0.0) lcol = mix(lcol, vec3(dot(lcol, vec3(0.299, 0.587, 0.114))) * vec3(1.05, 0.93, 0.95), u_look9.z);\n"
                "    if (u_look1.y > 0.0) d = smoothstep(u_look1.x - u_look1.y, u_look1.x + u_look1.y, d);\n"
                "    if (float(i) == u_lmat.y) { d *= g_sh; rim *= mix(1.0, g_sh, 0.7); }\n"
                "    acc += (d * u_look2.x + rim) * lcol;\n"
                "  }\n"
                "  vec3 lit = clamp(acc * u_look1.z, 0.0, 1.0);\n"
                "  if (u_lmat.x == 1.0 && u_look9.y < 1.0) lit = min(lit, vec3(max(u_look9.y, 0.2)));\n"   /* (R21) hair: light limit */
                "  if (u_look1.w > 0.0 && u_look1.w != 1.0) lit = pow(lit, vec3(u_look1.w));\n"
                /* (R20, Project DIVA's look) shadow colour: the less lit, the more of u_look4.rgb (x strength .a) -
                   DIVA's skin shadows are pink-violet where ours went yellow-brown */
                "  if (u_look4.a > 0.0) { float sl = clamp(dot(lit, vec3(0.299, 0.587, 0.114)) / max(u_look5.y, 0.05), 0.0, 1.0);\n"
                "    lit *= mix(mix(vec3(1.0), u_look4.rgb, u_look4.a), vec3(1.0), sl * sl * (3.0 - 2.0 * sl)); }\n"
                "  return mat.rgb * lit;\n"
                "}\n"
                "vec3 grade(vec3 c) {\n"
                "  c *= u_look3.x;\n"
                /* (R21) bright-light limit: colours past the knee roll off by their brightest channel, so the hue stays
                   (her hair in the sun went from teal to near white where the channels clipped one by one) */
                "  if (u_look7.w > 0.0) { float k = 1.0 - 0.6 * u_look7.w, mx = max(c.r, max(c.g, c.b));\n"
                "    if (mx > k) c *= (k + (1.0 - k) * (1.0 - exp(-(mx - k) / (1.0 - k)))) / mx; }\n"
                "  c = (c - 0.5) * u_look3.y + 0.5;\n"
                "  float y = dot(c, vec3(0.299, 0.587, 0.114));\n"
                "  c = mix(vec3(y), c, u_look3.z);\n"
                "  return pow(clamp(c, 0.0, 1.0), vec3(u_look3.w));\n"
                "}\n";
        sadd_raw(s, nm_look, strlen(nm_look));
        static const char* nm_main =
                "uniform sampler2D samp[8]; uniform ivec4 u_reg[4]; uniform ivec4 u_konst[4]; uniform ivec4 u_aref;\n"
                "out vec4 ocol;\n"
                "int idot(ivec3 a, ivec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }\n"
                "void main() {\n"
                "  ivec4 prev = u_reg[0], c0 = u_reg[1], c1 = u_reg[2], c2 = u_reg[3];\n"
                "  ivec4 rastemp = ivec4(0), textemp = ivec4(0), konsttemp = ivec4(0);\n"
                "  ivec4 tevin_a, tevin_b, tevin_c, tevin_d;\n"
                "  ivec3 comp16 = ivec3(1, 256, 0), comp24 = ivec3(1, 256, 65536);\n";
        sadd_raw(s, nm_main, strlen(nm_main));
        sadd(s, "  vec2 nuv = v_tex%u.xy / (v_tex%u.z == 0.0 ? 1.0 : v_tex%u.z);\n", tc, tc, tc);
        static const char* nm_light =
                "  vec3 nn = normalize(v_vn);\n"
                /* (2026-11-30, her second outfit: the backs of two-sided hair cards lit as if facing away - UE flips
                   a two-sided material's normal on its back faces; the material's .snm flag 0x200 asks for it) */
                "  if (u_nflip.x > 0.5 && !gl_FrontFacing) nn = -nn;\n"
                "  vec3 tt = v_tan.xyz - nn * dot(nn, v_tan.xyz), pn = nn;\n"
                "  if (dot(tt, tt) > 1e-12) {\n"
                "    tt = normalize(tt); vec3 bb = cross(nn, tt) * (v_tan.w < 0.0 ? -1.0 : 1.0);\n"
                "    vec3 m = texture(u_nrm, nuv).xyz * 2.0 - 1.0;\n"
                "    pn = normalize(tt * m.x + bb * m.y + nn * m.z);\n"
                "  }\n"
                "  uint numchan = R(0x1009u) & 3u;\n"
                /* (R21) her cast shadow: the shadow map from her brightest light, 4 taps (each a 2x2 compare), offset
                   along the normal by u_look7.y texels against acne */
                "  if (u_look0.x > 0.5 && u_lmat.z > 0.0) { vec4 sq = u_shm * vec4(v_vp + nn * u_lmat.w * u_look7.y, 1.0);\n"
                "    vec3 sc = sq.xyz * 0.5 + 0.5;\n"
                "    if (all(greaterThan(sc, vec3(0.002))) && all(lessThan(sc, vec3(0.998)))) {\n"
                "      float tx = max(u_look7.z, 0.0) / 2048.0, zz = sc.z - 0.0004 * u_look7.y;\n"
                "      float a = texture(u_shmap, vec3(sc.xy + vec2(-tx, -0.4 * tx), zz)) + texture(u_shmap, vec3(sc.xy + vec2(tx, 0.4 * tx), zz))\n"
                "              + texture(u_shmap, vec3(sc.xy + vec2(-0.4 * tx, tx), zz)) + texture(u_shmap, vec3(sc.xy + vec2(0.4 * tx, -tx), zz));\n"
                "      g_sh = mix(1.0, a * 0.25, clamp(u_lmat.z, 0.0, 1.0)); } }\n"
                "  vec4 lc0 = numchan > 0u ? chan(0u, v_vp, pn, v_vc0) : vec4(0.0);\n"
                "  if (u_look0.x > 0.5 && numchan > 0u) lc0.rgb = look(v_vp, pn, v_vc0);\n"
                "  vec4 lc1 = numchan > 1u ? chan(1u, v_vp, pn, v_vc1) : vec4(0.0);\n"
                "  ivec4 col0 = ivec4(round(clamp(lc0, 0.0, 1.0) * 255.0));\n"
                "  ivec4 col1 = ivec4(round(clamp(lc1, 0.0, 1.0) * 255.0));\n";
        sadd_raw(s, nm_light, strlen(nm_light));                /* sadd formats at most 1 KB */
    } else {
    u32 use = 0;                                              /* bits 0 - 7: texture coordinates, 8 / 9: colours (only what is read is passed on) */
    for (u32 n = 0; n < nstages; n++) {
        const u32 order = gx_bp[0x28 + n / 2] >> ((n & 1) ? 12 : 0), chan = (order >> 7) & 7;
        if (((order >> 6) & 1) && ntexgen > 0) use |= 1u << ((order >> 3) & 7);
        if (chan < 2) use |= 0x100u << chan;
    }
    sadd(s, "#version 330 core\n");
    for (u32 t = 0; t < 8; t++) if (use & (1u << t)) sadd(s, "in vec3 v_tex%u;\n", t);
    for (u32 c = 0; c < 2; c++) if (use & (0x100u << c)) sadd(s, "in vec4 v_col%u;\n", c);
    sadd(s, "uniform sampler2D samp[8]; uniform ivec4 u_reg[4]; uniform ivec4 u_konst[4]; uniform ivec4 u_aref;\n"
            "out vec4 ocol;\n"
            "int idot(ivec3 a, ivec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }\n"
            "void main() {\n"
            "  ivec4 prev = u_reg[0], c0 = u_reg[1], c1 = u_reg[2], c2 = u_reg[3];\n"
            "  ivec4 rastemp = ivec4(0), textemp = ivec4(0), konsttemp = ivec4(0);\n"
            "  ivec4 tevin_a, tevin_b, tevin_c, tevin_d;\n"
            "  ivec3 comp16 = ivec3(1, 256, 0), comp24 = ivec3(1, 256, 65536);\n");
    for (u32 c = 0; c < 2; c++) if (use & (0x100u << c)) sadd(s, "  ivec4 col%u = ivec4(round(clamp(v_col%u, 0.0, 1.0) * 255.0));\n", c, c);
    }
    for (u32 n = 0; n < nstages; n++) {
        u32 cc = gx_bp[0xC0 + 2 * n], ac = gx_bp[0xC1 + 2 * n];
        u32 order = gx_bp[0x28 + n / 2] >> ((n & 1) ? 12 : 0);
        u32 texmap = order & 7, texcoord = (order >> 3) & 7, tex_en = (order >> 6) & 1, chan = (order >> 7) & 7;
        u32 ksel = gx_bp[0xF6 + n / 2];
        u32 kcs = (ksel >> ((n & 1) ? 14 : 4)) & 31, kas = (ksel >> ((n & 1) ? 19 : 9)) & 31;
        u32 rswap = ac & 3, tswap = (ac >> 2) & 3;
        char rsw[5], tsw[5];
        for (int i = 0; i < 2; i++) {
            u32 sw = i ? tswap : rswap;
            u32 rg = gx_bp[0xF6 + 2 * sw], ba = gx_bp[0xF7 + 2 * sw];
            char* d = i ? tsw : rsw;
            d[0] = RGBA[rg & 3]; d[1] = RGBA[(rg >> 2) & 3]; d[2] = RGBA[ba & 3]; d[3] = RGBA[(ba >> 2) & 3]; d[4] = 0;
        }
        sadd(s, "  // stage %u\n", n);
        if (chan == 0) sadd(s, "  rastemp = col0.%s;\n", rsw);
        else if (chan == 1) sadd(s, "  rastemp = col1.%s;\n", rsw);
        else sadd(s, "  rastemp = ivec4(0);\n");
        if (tex_en && ntexgen > 0)
            if (g_fs_flat && !nmap) sadd(s, "  textemp = ivec4(round(texture(samp[%u], v_tex%u.xy) * 255.0)).%s;\n", texmap, texcoord, tsw);
            else sadd(s, "  textemp = ivec4(round(texture(samp[%u], v_tex%u.xy / (v_tex%u.z == 0.0 ? 1.0 : v_tex%u.z)) * 255.0)).%s;\n",
                 texmap, texcoord, texcoord, texcoord, tsw);
        else if (ntexgen == 0) sadd(s, "  textemp = ivec4(0);\n");
        else sadd(s, "  textemp = ivec4(255);\n");
        sadd(s, "  konsttemp = ivec4(ivec3(%s), %s);\n", KC[kcs], KA[kas]);
        u32 cd = cc & 15, cc_ = (cc >> 4) & 15, cb = (cc >> 8) & 15, ca = (cc >> 12) & 15;
        u32 ad = (ac >> 4) & 7, ac_ = (ac >> 7) & 7, ab = (ac >> 10) & 7, aa = (ac >> 13) & 7;
        sadd(s, "  tevin_a = ivec4(%s, %s) & 255;\n  tevin_b = ivec4(%s, %s) & 255;\n  tevin_c = ivec4(%s, %s) & 255;\n"
                "  tevin_d = ivec4(%s, %s);\n", CIN[ca], AIN[aa], CIN[cb], AIN[ab], CIN[cc_], AIN[ac_], CIN[cd], AIN[ad]);
        for (int part = 0; part < 2; part++) {
            u32 e = part ? ac : cc;
            u32 bias = (e >> 16) & 3, sub = (e >> 18) & 1, clampb = (e >> 19) & 1, scale = (e >> 20) & 3,
                dest = (e >> 22) & 3;
            const char* comp = part ? "a" : "rgb";
            sadd(s, "  %s = clamp(", part ? AOUT[dest] : COUT[dest]);
            if (bias != 3) tev_regular(s, comp, bias, sub, scale);
            else {
                u32 mode = scale;                         /* compare: op = gt/eq, scale = mode */
                const char* cmp = sub ? "==" : ">";
                if (!part) {
                    if (mode == 0) sadd(s, "tevin_d.rgb + ((tevin_a.r %s tevin_b.r) ? tevin_c.rgb : ivec3(0))", cmp);
                    else if (mode == 1) sadd(s, "tevin_d.rgb + ((idot(tevin_a.rgb, comp16) %s idot(tevin_b.rgb, comp16)) ? tevin_c.rgb : ivec3(0))", cmp);
                    else if (mode == 2) sadd(s, "tevin_d.rgb + ((idot(tevin_a.rgb, comp24) %s idot(tevin_b.rgb, comp24)) ? tevin_c.rgb : ivec3(0))", cmp);
                    else if (!sub) sadd(s, "tevin_d.rgb + (max(sign(tevin_a.rgb - tevin_b.rgb), ivec3(0)) * tevin_c.rgb)");
                    else sadd(s, "tevin_d.rgb + ((ivec3(1) - sign(abs(tevin_a.rgb - tevin_b.rgb))) * tevin_c.rgb)");
                } else {
                    if (mode == 0) sadd(s, "tevin_d.a + ((tevin_a.r %s tevin_b.r) ? tevin_c.a : 0)", cmp);
                    else if (mode == 1) sadd(s, "tevin_d.a + ((idot(tevin_a.rgb, comp16) %s idot(tevin_b.rgb, comp16)) ? tevin_c.a : 0)", cmp);
                    else if (mode == 2) sadd(s, "tevin_d.a + ((idot(tevin_a.rgb, comp24) %s idot(tevin_b.rgb, comp24)) ? tevin_c.a : 0)", cmp);
                    else sadd(s, "tevin_d.a + ((tevin_a.a %s tevin_b.a) ? tevin_c.a : 0)", cmp);
                }
            }
            if (part) sadd(s, clampb ? ", 0, 255);\n" : ", -1024, 1023);\n");
            else sadd(s, clampb ? ", ivec3(0), ivec3(255));\n" : ", ivec3(-1024), ivec3(1023));\n");
        }
    }
    /* alpha test (BP 0xF3) */
    u32 at = gx_bp[0xF3];
    static const char* F[8] = {"false", "(prev.a < %s)", "(prev.a == %s)", "(prev.a <= %s)", "(prev.a > %s)",
                               "(prev.a != %s)", "(prev.a >= %s)", "true"};
    static const char* L[4] = {" && ", " || ", " != ", " == "};
    char t0[48], t1[48];
    snprintf(t0, sizeof t0, F[(at >> 16) & 7], "u_aref.x");
    snprintf(t1, sizeof t1, F[(at >> 19) & 7], "u_aref.y");
    sadd(s, "  prev = prev & 255;\n  if (!((%s)%s(%s))) discard;\n  if (prev.a == 1) prev.a = 0;\n"
            "  ocol = vec4(prev) / 255.0;\n", t0, L[(at >> 22) & 3], t1);
    /* (R20, Project DIVA's look) hair sheen: on hair materials (u_look6.w = 1) a glossy band where the strands turn
       across the view (Kajiya-style: the strand direction = the tangent, or the bitangent with u_look6.z < 0),
       shifted along the normal (u_look5.w), strength u_look5.x, sharpness u_look5.z, tinted by u_look6.rgb and the
       hair's own colour, added after the texture. (R21) hair = u_lmat.x 1, u_look6.w = the hair blue-teal shift
       (g_look_x[11]); the sheen dims in her cast shadow */
    if (nmap) sadd(s, "  if (u_look0.x > 0.5 && u_lmat.x == 1.0 && u_look6.w > 0.0) { float hb = u_look6.w;\n"
                      "    ocol.rgb *= vec3(1.0 - 0.18 * hb, 1.0 - 0.06 * hb, 1.0 + 0.16 * hb); }\n");
    if (nmap) sadd(s, "  if (u_look0.x > 0.5 && u_lmat.x == 1.0 && u_look5.x > 0.0 && dot(tt, tt) > 0.5) {\n"
                      "    vec3 sd = u_look6.z < 0.0 ? cross(nn, tt) : tt; vec3 vv = normalize(-v_vp);\n"
                      "    vec3 sdn = normalize(sd + nn * u_look5.w); float ct = dot(sdn, vv), st_ = sqrt(max(1.0 - ct * ct, 0.0));\n"
                      "    float sh = pow(st_, max(u_look5.z, 1.0)) * smoothstep(0.0, 0.3, dot(nn, vv)) * mix(0.3, 1.0, g_sh);\n"
                      "    ocol.rgb += u_look5.x * sh * mix(vec3(1.0), ocol.rgb * 2.0, 0.35) * abs(u_look6.rgb); }\n");
    /* (R21) DIVA-style eye highlights on her eye material (u_lmat.x 2), in its texture's iris units (iris centre
       (0.498, 0.494), radius 0.203 in mik_eye_Bc.png): a big soft-edged oval up-left and a small dot down-right
       (u_look8 = strength, size, x / y shift), and the iris's lower part glowing (u_look9.x). (2026-11-30) u_lmat.x 3:
       her second outfit's eye (T_the custom character_Eye_L_Bc: iris centre (0.498, 0.4985), radius 0.205, its v runs UP the eye) */
    if (nmap) sadd(s, "  if (u_look0.x > 0.5 && (u_lmat.x == 2.0 || u_lmat.x == 3.0) && (u_look8.x > 0.0 || u_look9.x > 0.0)) {\n"
                      "    vec2 q = u_lmat.x == 3.0 ? (nuv - vec2(0.498, 0.4985)) / vec2(0.205, -0.205) : (nuv - vec2(0.498, 0.494)) / 0.203;\n"
                      "    float r = length(q), sz = max(u_look8.y, 0.05);\n"
                      "    ocol.rgb += u_look9.x * smoothstep(-0.2, 0.75, q.y) * (1.0 - smoothstep(0.62, 0.95, r)) * ocol.rgb * 1.6;\n"
                      "    vec2 h1 = (q - vec2(-0.30, -0.36) - u_look8.zw) / (vec2(0.30, 0.23) * sz);\n"
                      "    vec2 h2 = (q - vec2(0.34, 0.38) - 0.5 * u_look8.zw) / (vec2(0.10, 0.10) * sz);\n"
                      "    float hl = max(1.0 - smoothstep(0.8, 1.0, length(h1)), 0.85 * (1.0 - smoothstep(0.7, 1.0, length(h2))));\n"
                      "    ocol.rgb = mix(ocol.rgb, vec3(1.0), clamp(hl * u_look8.x, 0.0, 1.0)); }\n");
    /* (2026-11-30) her blush: u_nflip.y = its strength on her face's skin (a test clip's extra 3: nmodel g_face_blush),
       a soft oval on each cheek (bind space: centres (+-0.077, 2.118), 3.6 x 2.0 cm) with faint anime hatch lines */
    if (nmap) sadd(s, "  if (u_nflip.y > 1.5) { ocol.rgb = vec3(fract(v_bpos.y * 10.0), fract(v_bpos.x * 10.0 + 0.5), 0.0); }\n");   /* (SNC_BLUSH=2: debug, bind position) */
    if (nmap) sadd(s, "  if (u_nflip.y > 0.0) { vec2 bd = vec2((abs(v_bpos.x) - 0.081) / 0.036, (v_bpos.y - 2.127) / 0.019);\n"
                      "    float be = (1.0 - smoothstep(0.45, 1.0, length(bd))) * smoothstep(-0.01, 0.035, v_bpos.z);\n"
                      "    float bh = smoothstep(0.86, 0.97, 0.5 + 0.5 * sin((abs(v_bpos.x) * 0.9 + v_bpos.y) * 520.0)) * (1.0 - smoothstep(0.2, 0.8, length(bd))) * step(0.0, v_bpos.z);\n"
                      "    ocol.rgb = mix(ocol.rgb, ocol.rgb * vec3(1.0, 0.64, 0.64) + vec3(0.05, 0.0, 0.01), clamp(u_nflip.y * (0.7 * be + 0.45 * bh), 0.0, 1.0)); }\n");
    if (nmap) sadd(s, "  if (u_look0.x > 0.5 && (u_look3 != vec4(1.0) || u_look7.w > 0.0)) ocol.rgb = grade(ocol.rgb);\n");   /* (the dev build's model look tab) */
    sadd(s, "}\n");
}

/* fast 64-bit hash, 8 bytes at a time (texture contents, shader keys) */
static u64 hash64(const void* p, size_t n, u64 h) {
    const u8* b = (const u8*)p;
    size_t i = 0;
    if (n >= 64) {                                    /* four independent lanes: no serial multiply chain */
        u64 a0 = h, a1 = h ^ 0x243F6A8885A308D3ull, a2 = h ^ 0x13198A2E03707344ull, a3 = h ^ 0xA4093822299F31D0ull;
        for (; i + 32 <= n; i += 32) {
            u64 w0, w1, w2, w3;
            memcpy(&w0, b + i, 8); memcpy(&w1, b + i + 8, 8); memcpy(&w2, b + i + 16, 8); memcpy(&w3, b + i + 24, 8);
            a0 = (a0 ^ w0) * 0x9E3779B97F4A7C15ull; a0 ^= a0 >> 29;
            a1 = (a1 ^ w1) * 0x9E3779B97F4A7C15ull; a1 ^= a1 >> 29;
            a2 = (a2 ^ w2) * 0x9E3779B97F4A7C15ull; a2 ^= a2 >> 29;
            a3 = (a3 ^ w3) * 0x9E3779B97F4A7C15ull; a3 ^= a3 >> 29;
        }
        h = a0 ^ ((a1 << 17) | (a1 >> 47)) ^ ((a2 << 31) | (a2 >> 33)) ^ ((a3 << 47) | (a3 >> 17));
        h = (h ^ (h >> 31)) * 0x9E3779B97F4A7C15ull;
    }
    for (; i + 8 <= n; i += 8) {
        u64 w;
        memcpy(&w, b + i, 8);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

/* THE PROGRAMS BUILT AT START-UP (2026-12-29, gfx_prebuild below; the user: "a loading bar ... people that have slower
   PC's can understand what is going on"): building one takes the driver about 0.1 s with the GPU vertex stage on a fast
   PC and seconds on an old one, and the first menu / race scene needed all of its at once. A key row is all a program
   depends on (the words of program()'s key), so gfx_proglist.h holds the rows the stock game uses.
   SNC_PROGLIST=<file> (tools/proglist.py, collecting them): each program made is appended, "P <hash> <words>", and
   "G <hash>" when it is linked with the GPU vertex stage too. */
static FILE* prog_log(void) {
    static FILE* f; static bool init;
    if (!init) { init = true; const char* e = getenv("SNC_PROGLIST"); if (e && *e) f = fopen(e, "a"); }
    return f;
}
/* program()'s key row for the TEV state in gx_bp: every BP register the generated shader depends on (gen mode, TEV
   stages and orders, konst / swap selects, alpha-test functions); returns its length */
#define PROG_KEY_MAX 64
#define PROGK_FLAT 0x10000u                     /* in the first word: only for the GPU vertex stage, its texture coordinates need no division */
static u32 fs_coords(void) {                    /* the texture coordinates the state in gx_bp reads (bits) */
    const u32 nst = ((gx_bp[0x00] >> 10) & 15) + 1;
    u32 use = 0;
    if (gx_bp[0x00] & 15) for (u32 n = 0; n < nst; n++) {
        const u32 order = gx_bp[0x28 + n / 2] >> ((n & 1) ? 12 : 0);
        if ((order >> 6) & 1) use |= 1u << ((order >> 3) & 7);
    }
    return use;
}
static bool post_one(u32 pi) {                  /* a texgen's second matrix (0x1050 + t) is 1: it does nothing */
    static const float one[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    return !(pi & 0x100) && (pi & 63) <= 61 && !memcmp(&gx_xf[0x500 + 4 * (pi & 63)], one, sizeof one);
}
static bool coords_flat(u32 use) {              /* their third component is 1 (gen_vertex) */
    const u32 nt = gx_xf[0x103F] & 15, dual = gx_xf[0x1012] & 1;
    for (u32 t = 0; t < nt && t < 8; t++) if (use & (1u << t)) {
        const u32 v = gx_xf[0x1040 + t], type = v >> 4 & 7;
        if (type == 2 || type == 3) continue;
        if (type == 1 || (v >> 1 & 1) || (dual && !post_one(gx_xf[0x1050 + t]))) return false;
    }
    return true;
}
static int prog_key(u32* key, bool gpu) {
    int nk = 0;
    const u32 nst = ((gx_bp[0x00] >> 10) & 15) + 1;
    const u32 use = gpu ? fs_coords() : 0;
    g_fs_flat = use && coords_flat(use);
    key[nk++] = (gx_bp[0x00] & 0x3C0F) | (g_fs_flat ? PROGK_FLAT : 0);   /* stages, texgens */
    for (u32 n = 0; n < nst; n++) { key[nk++] = gx_bp[0xC0 + 2 * n]; key[nk++] = gx_bp[0xC1 + 2 * n]; }
    for (u32 n = 0; n < (nst + 1) / 2; n++) key[nk++] = gx_bp[0x28 + n];
    for (u32 n = 0; n < 8; n++) key[nk++] = gx_bp[0xF6 + n];
    key[nk++] = gx_bp[0xF3] & 0xFF0000;
    return nk;
}
/* ... and back: the row's registers into gx_bp (false: not a row) */
static bool prog_key_set(const u32* key, int nk) {
    const u32 nst = ((key[0] >> 10) & 15) + 1;
    if (nk != (int)(1 + 2 * nst + (nst + 1) / 2 + 8 + 1)) return false;
    const u32* k = key;
    g_fs_flat = (*k & PROGK_FLAT) != 0;
    gx_bp[0x00] = *k++ & 0x3C0F;
    for (u32 n = 0; n < nst; n++) { gx_bp[0xC0 + 2 * n] = *k++; gx_bp[0xC1 + 2 * n] = *k++; }
    for (u32 n = 0; n < (nst + 1) / 2; n++) gx_bp[0x28 + n] = *k++;
    for (u32 n = 0; n < 8; n++) gx_bp[0xF6 + n] = *k++;
    gx_bp[0xF3] = *k;
    return true;
}
/* the program for the state in gx_bp, being built by the driver (prog_ready takes it into use); *made false: the
   same shader text was there already (its entry) */
static Prog* prog_start(const u32* key, int nk, u64 kh, bool* made) {
    Str s = {0};
    *made = false;
    gen_fragment(&s, false);
    u64 h = fnv64(s.s, s.n, 0xCBF29CE484222325ull);
    for (int i = 0; i < g_nprogs; i++)
        if (g_progs[i].hash == h) {                    /* same program under another key: add the key */
            free(s.s);
            if (g_nprogs < 1024) { g_progs[g_nprogs] = g_progs[i]; g_progs[g_nprogs].key = kh; return &g_progs[g_nprogs++]; }
            return &g_progs[i];
        }
    if (prog_log()) {
        fprintf(prog_log(), "P %016llX", (unsigned long long)h);
        for (int i = 0; i < nk; i++) fprintf(prog_log(), " %06X", key[i]);
        fputc(10, prog_log()); fflush(prog_log());
    }
    if (getenv("SNC_VSSHOW")) fprintf(stderr, "[fs] %016llX%c%s%c", (unsigned long long)h, 10, s.s, 10);
    GLuint fs = shader_start(GL_FRAGMENT_SHADER, s.s);
    GLuint p = 0;
    if (!(key[0] & PROGK_FLAT)) {                      /* (else only with the GPU vertex stage: gpu_program) */
        p = glCreateProgram();
        glAttachShader(p, g_vs);
        glAttachShader(p, fs);
        glLinkProgram(p);
    }
    free(s.s);
    if (g_nprogs >= 1024) g_nprogs = 0;
    Prog* r = &g_progs[g_nprogs++];
    r->hash = h; r->key = kh; r->prog = p; r->have = false; r->fs = fs;
    r->nprog = 0; r->nhave = false;
    *made = true;
    return r;
}
static void link_check(GLuint p, GLuint fs, const char* what) {
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok) return;
    char log[2048];
    glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) { glGetShaderInfoLog(fs, sizeof log, NULL, log); fprintf(stderr, "[gfx] shader error: %s%c", log, 10); }
    glGetProgramInfoLog(p, sizeof log, NULL, log);
    fprintf(stderr, "[gfx] link%s: %s%c", what, log, 10);
}
static void prog_ready(Prog* r) {
    const GLuint p = r->prog;
    if (!p) return;                                    /* (PROGK_FLAT) */
    link_check(p, r->fs, "");
    r->u_reg = glGetUniformLocation(p, "u_reg");
    r->u_konst = glGetUniformLocation(p, "u_konst");
    r->u_aref = glGetUniformLocation(p, "u_aref");
    r->u_samp = glGetUniformLocation(p, "samp");
    glUseProgram(p);
    GLint units[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    glUniform1iv(r->u_samp, 8, units);
}
static Prog* program(bool gpu) {
    u32 key[PROG_KEY_MAX];                             /* the GLSL text is only built when the key is new */
    const int nk = prog_key(key, gpu);
    u64 kh = hash64(key, (size_t)nk * 4, 0x12345678ull);
    static u64 last_kh;
    static Prog* last_p;
    if (last_p && kh == last_kh) return last_p;
    for (int i = 0; i < g_nprogs; i++)
        if (g_progs[i].key == kh) { last_kh = kh; last_p = &g_progs[i]; return last_p; }
    bool made;
    const u64 t0 = SDL_GetTicksNS();
    Prog* r = prog_start(key, nk, kh, &made);
    if (made) { prog_ready(r); prog_late(t0); }
    return r;
}

/* ---- GL state cache: only changes reach the driver. Invalidated after EFB copies / presentation, which set GL
   state directly. ---- */
static struct {
    bool valid;
    GLint vp[4], sc[4];
    int en[5];
    GLenum dfunc, beq, bs, bd, lop, ff;
    int dmask, cmask;
    GLuint prog;
    GLenum unit;
    GLuint tex[8];
} S;
enum { E_SCISSOR, E_DEPTH, E_CULL, E_BLEND, E_LOGIC };
static const GLenum EN_CAP[5] = {GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_CULL_FACE, GL_BLEND, GL_COLOR_LOGIC_OP};
static u32 g_tex_params[65536];            /* per GL texture id: mode0 + 1 last applied */
/* texture filtering options (default off = the game's own sampler settings, stock identical):
   SNC_ANISO=n (2-16): anisotropic filtering up to n for textures with a linear minification filter, and
   trilinear blending between mip levels (the game mostly asks for 'linear, nearest mip', which shows the mip
   steps as bands on the road). Tried and dropped: mip levels made for the linear textures the game ships without
   any (glGenerateMipmap) - mean change 0.04 / 255 in a race, those are mostly HUD and sky. */
static float g_aniso, g_aniso_max;
static bool g_trilinear, g_aniso_live;     /* g_aniso_live: filtering was changed live (Options > Video) */

static void st_invalidate(void) { S.valid = false; }
static void st_begin(void) {
    if (S.valid) return;
    memset(&S, 0, sizeof S);
    for (int i = 0; i < 5; i++) S.en[i] = -1;
    S.dmask = S.cmask = -1;
    S.unit = (GLenum)-1;
    S.vp[2] = S.sc[2] = -1;
    S.valid = true;
}
static void c_en(int i, int on) { if (S.en[i] != on) { if (on) glEnable(EN_CAP[i]); else glDisable(EN_CAP[i]); S.en[i] = on; } }
static void c_viewport(GLint x, GLint y, GLint w, GLint h) {
    if (S.vp[0] != x || S.vp[1] != y || S.vp[2] != w || S.vp[3] != h) { glViewport(x, y, w, h); S.vp[0] = x; S.vp[1] = y; S.vp[2] = w; S.vp[3] = h; }
}
static void c_scissor(GLint x, GLint y, GLint w, GLint h) {
    if (S.sc[0] != x || S.sc[1] != y || S.sc[2] != w || S.sc[3] != h) { glScissor(x, y, w, h); S.sc[0] = x; S.sc[1] = y; S.sc[2] = w; S.sc[3] = h; }
}
static void c_depthfunc(GLenum f) { if (S.dfunc != f) { glDepthFunc(f); S.dfunc = f; } }
static void c_depthmask(int m) { if (S.dmask != m) { glDepthMask((GLboolean)m); S.dmask = m; } }
static void c_colormask(int rgb, int a) {
    int m = rgb | (a << 1);
    if (S.cmask != m) { glColorMask((GLboolean)rgb, (GLboolean)rgb, (GLboolean)rgb, (GLboolean)a); S.cmask = m; }
}
static void c_blend(GLenum eq, GLenum sf, GLenum df) {
    if (S.beq != eq) { glBlendEquation(eq); S.beq = eq; }
    if (S.bs != sf || S.bd != df) { glBlendFuncSeparate(sf, df, sf, df); S.bs = sf; S.bd = df; }
}
static void c_logic(GLenum op) { if (S.lop != op) { glLogicOp(op); S.lop = op; } }
static void c_frontface(GLenum f) { if (S.ff != f) { glCullFace(GL_BACK); glFrontFace(f); S.ff = f; } }
static void c_program(GLuint p) { if (S.prog != p) { glUseProgram(p); S.prog = p; } }
static void c_unit(GLenum u) { if (S.unit != u) { glActiveTexture(GL_TEXTURE0 + u); S.unit = u; } }
static void st_forget_tex(GLuint t) { for (int i = 0; i < 8; i++) if (S.tex[i] == t) S.tex[i] = 0; g_tex_params[t & 0xFFFF] = 0; }
static void c_bind(GLuint t) { if (S.tex[S.unit & 7] != t) { glBindTexture(GL_TEXTURE_2D, t); S.tex[S.unit & 7] = t; } }

/* ---- textures: decoded GX textures by (address, format, size, palette, contents); EFB copies by address ---- */
typedef struct { u64 key; GLuint tex; u64 last; } TexEntry;
/* the textures' bytes come from the decode stage (gfx_queue.c dec_tex): this stage never reads guest RAM, so the
   game thread's draw syncs wait for the decode stage only */
static GfxTexBlob* g_map_blob[8];
static u64 st_tex_noblob;
void gfx_tex_set(int map, GfxTexBlob* b) {
    map &= 7;
    if (g_map_blob[map] == b) return;
    if (!g_map_blob[map] || !b || g_map_blob[map]->key != b->key) g_gfx_dirty = true;   /* (new content: rebind) */
    g_map_blob[map] = b;
}
void gfx_tex_free(GfxTexBlob* b) {
    for (int m = 0; m < 8; m++) if (g_map_blob[m] == b) g_map_blob[m] = NULL;
    free(b);
}
static TexEntry g_tex[2048];
/* gen counts the copies into the entry; ptex is the copy placed in the top-left corner of a larger texture, for
   draws that declare a bigger texture at the copy's address (4-player split screen copies 32x240 strips and
   samples them from a 32x480 texture) - remade when the copy or the declared size changes */
typedef struct { u32 addr, w, h; GLuint tex; u64 gen; GLuint ptex; u32 pw, ph; u64 pgen; GLuint fb; bool fb_ok, lazy; } EfbCopy;
static EfbCopy g_copies[64];
/* The race's glow (2026-12-29, issue 2): the game copies the screen in 20 strips of 32 x 480 into ONE small texture and draws
   each strip back (added, x 0.63) before it copies the next - 20 times "finish drawing, copy, go on" a picture, dear on
   small graphics chips. The strips do not overlap, so the first one copies the whole 640 x 480 into g_strip.tex and the
   others copy nothing: their draws take their part of it (texture coordinates moved in gfx_draw_vtx). Only when the picture
   before had the whole row of strips and nothing but the strips is drawn between them; a draw that wants the small texture
   itself gets it then (strip_real). */
static struct { GLuint tex, fb; int k; u32 dst, h; int n, was; u64 d0; bool on, state; u32 x; int off; } g_strip;
static u64 st_strips;
static void strip_real(EfbCopy* e) {                       /* the strip into the small texture after all */
    e->lazy = false;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_strip.fb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->fb);
    glDisable(GL_SCISSOR_TEST);
    const GLint k = g_strip.k, x = (GLint)g_strip.x * k, w = (GLint)e->w * k, h = (GLint)e->h * k;
    glBlitFramebuffer(x, 0, x + w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
    S.en[E_SCISSOR] = 0;
    g_strip.off = 600;                                     /* (not what was expected: as before for a while) */
}
static u8* g_rgba;

static GLuint efb_copy_for(u32 addr, u32 w, u32 h, bool strip) {   /* strip: the draw can take a strip out of g_strip.tex */
    for (int i = 0; i < 64; i++)
        if (g_copies[i].tex && g_copies[i].addr == addr && g_copies[i].w == w && g_copies[i].h == h) {
            if (g_copies[i].lazy) {
                if (g_strip.on && strip) { g_strip.state = true; return g_strip.tex; }
                strip_real(&g_copies[i]);
            }
            return g_copies[i].tex;
        }
    for (int i = 0; i < 64; i++) {
        EfbCopy* e = &g_copies[i];
        if (!e->tex || e->addr != addr || e->w > w || e->h > h) continue;
        if (e->lazy) strip_real(e);
        if (!e->ptex || e->pw != w || e->ph != h) {
            if (!e->ptex) glGenTextures(1, &e->ptex);
            c_bind(e->ptex);
            g_tex_params[e->ptex & 0xFFFF] = 0;
            u8* zero = (u8*)calloc((size_t)w * h * g_res * g_res, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)(w * g_res), (GLsizei)(h * g_res), 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, zero);
            free(zero);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            e->pw = w; e->ph = h; e->pgen = ~0ull;
        }
        if (e->pgen != e->gen) {
            static GLuint rfb, dfb;
            if (!rfb) { glGenFramebuffers(1, &rfb); glGenFramebuffers(1, &dfb); }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, rfb);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->tex, 0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dfb);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->ptex, 0);
            glDisable(GL_SCISSOR_TEST);
            GLint cw = (GLint)(e->w * g_res), ch = (GLint)(e->h * g_res);
            glBlitFramebuffer(0, 0, cw, ch, 0, 0, cw, ch, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
            S.en[E_SCISSOR] = 0;                              /* the only cached state changed here */
            e->pgen = e->gen;
        }
        return e->ptex;
    }
    return 0;
}

u64 gfx_hash64(const void* p, size_t n, u64 h) { return hash64(p, n, h); }   /* (the decode stage's texture keys) */
static void tex_sampler(GLuint t, u32 mode0);
/* the game's button prompts (ui.c draw_prompts): the menu bar's icon texture (64 x 128 C8, content hash
   PROMPT_HASH) gets the port's sheet for the device used last; re-sent when it changes */
#define PROMPT_HASH 0xbf495a2daa5c8c20ull
static SDL_Mutex* g_pr_mx;
static u8* g_pr_px;
static int g_pr_w, g_pr_h;
static volatile u32 g_pr_gen;
static u32 g_pr_seen;
static GLuint g_prompt_tex;
void gfx_ui_prompts(const u8* bgra, int w, int h) {
    if (!g_pr_mx) g_pr_mx = SDL_CreateMutex();
    SDL_LockMutex(g_pr_mx);
    if (w * h != g_pr_w * g_pr_h) { free(g_pr_px); g_pr_px = (u8*)malloc((size_t)w * h * 4); }
    for (int i = 0; i < w * h; i++) {                       /* BGRA -> RGBA */
        g_pr_px[4 * i] = bgra[4 * i + 2]; g_pr_px[4 * i + 1] = bgra[4 * i + 1];
        g_pr_px[4 * i + 2] = bgra[4 * i]; g_pr_px[4 * i + 3] = bgra[4 * i + 3];
    }
    g_pr_w = w; g_pr_h = h;
    g_pr_gen++;
    SDL_UnlockMutex(g_pr_mx);
}
static bool prompt_upload(GLuint t) {                     /* the sheet into t (bound on the current unit) */
    if (!g_pr_mx || !g_pr_px) return false;
    SDL_LockMutex(g_pr_mx);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_pr_w, g_pr_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_pr_px);
    g_pr_seen = g_pr_gen;
    SDL_UnlockMutex(g_pr_mx);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    (void)t;
    return true;
}
static bool g_setup_gpu;                                  /* setup_state: for a draw of the GPU vertex stage */
static GLuint texture_for(int map) {
    u32 img0 = gfx_texreg(map, 2), img3 = gfx_texreg(map, 5), tlut = gfx_texreg(map, 6);
    u32 mode0 = gfx_texreg(map, 0), mode1 = gfx_texreg(map, 1);
    u32 w = (img0 & 0x3FF) + 1, h = ((img0 >> 10) & 0x3FF) + 1, fmt = (img0 >> 20) & 15;
    u32 addr = (img3 & 0xFFFFFF) << 5;
    GLuint t = efb_copy_for(addr, w, h, !g_setup_gpu && ((gx_bp[0x00] >> 10) & 15) == 0 && !(gx_bp[0x00] & 0x70000));   /* (one stage, 2D) */
    g_tex_copy = t != 0;
    if (!t) {
        /* the content key and bytes the decode stage took from RAM for this map (gfx_queue.c dec_tex) */
        GfxTexBlob* b = g_map_blob[map & 7];
        if (!b) { st_tex_noblob++; goto have_tex; }
        u32 levels = 1 + ((mode1 >> 8) & 0xFF) / 16;
        if (!(mode0 & 0xE0) || (mode0 & 0xE0) == 0x80) levels = 1;             /* no mip filter */
        u32 lw = w, lh = h;
        const u8* src = b->data;
        const u8* pal = b->data + b->bytes;
        u32 tlut_off = (tlut & 0x3FF) << 9, tlut_fmt = (tlut >> 10) & 3;
        u32 ncol = fmt == 8 ? 16 : fmt == 9 ? 256 : fmt == 10 ? 16384 : 0;
        u64 key = b->key;
        u32 slot = (u32)(key % 2048);
        for (u32 k = 0; k < 8; k++) {
            TexEntry* e = &g_tex[(slot + k) % 2048];
            if (e->tex && e->key == key) { e->last = g_gfx_frames; t = e->tex; break; }
        }
        if (!t) {
            TexEntry* e = &g_tex[slot];
            for (u32 k = 0; k < 8; k++) {                                       /* free slot or the oldest */
                TexEntry* x = &g_tex[(slot + k) % 2048];
                if (!x->tex) { e = x; break; }
                if (x->last < e->last) e = x;
            }
            if (e->tex) { if (e->tex == g_prompt_tex) g_prompt_tex = 0; st_forget_tex(e->tex); glDeleteTextures(1, &e->tex); }
            glGenTextures(1, &e->tex);
            c_bind(e->tex);
            g_tex_params[e->tex & 0xFFFF] = 0;
            bool prompt = false;                               /* the menu prompts' icons: the port's sheet */
            if (w == 64 && h == 128 && fmt == 9 && g_pr_px) {
                u32 tl = ncol * 2 > 0x100000 - (tlut_off & 0xFFFFF) ? 0 : ncol * 2;
                if (texpack_hash(src, gfx_tex_bytes(fmt, w, h), pal, tl, fmt, w, h) == PROMPT_HASH)
                    prompt = prompt_upload(e->tex);
            }
            if (prompt) { g_prompt_tex = e->tex; e->key = key; e->last = g_gfx_frames; t = e->tex; goto have_tex; }
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            /* texture packs (texpack.c): a replacement found by the content hash is uploaded instead */
            u64 ch = 0;
            const TexImage* rep = NULL;
            if (texpack_active()) {
                u32 tl = ncol * 2 > 0x100000 - (tlut_off & 0xFFFFF) ? 0 : ncol * 2;
                ch = texpack_hash(src, gfx_tex_bytes(fmt, w, h), pal, tl, fmt, w, h);
                rep = texpack_find(ch);
            }
            if (rep) {
                for (u32 l = 0; l < rep->levels; l++) {
                    u32 rw = rep->w >> l ? rep->w >> l : 1, rh = rep->h >> l ? rep->h >> l : 1;
                    if (rep->gl_format)
                        glCompressedTexImage2D(GL_TEXTURE_2D, (GLint)l, rep->gl_format, (GLsizei)rw, (GLsizei)rh, 0,
                                               (GLsizei)rep->size[l], rep->data[l]);
                    else glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA8, (GLsizei)rw, (GLsizei)rh, 0, GL_RGBA, GL_UNSIGNED_BYTE, rep->data[l]);
                }
                u32 top = rep->levels - 1;
                if (levels > 1 && rep->levels == 1) {                 /* the original had mip levels: make them */
                    top = 0;
                    while ((rep->w >> (top + 1)) || (rep->h >> (top + 1))) top++;
                    glGenerateMipmap(GL_TEXTURE_2D);
                }
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)top);
            } else {
            lw = w; lh = h;
            const u8* p = src;
            for (u32 l = 0; l < levels; l++) {
                gfx_tex_decode(p, fmt, lw, lh, pal, tlut_fmt, g_rgba);
                if (l == 0 && ch) texpack_dump(ch, addr, g_rgba, w, h, fmt);
                glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA8, (GLsizei)lw, (GLsizei)lh, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_rgba);
                p += gfx_tex_bytes(fmt, lw, lh);
                if (lw > 1) lw >>= 1;
                if (lh > 1) lh >>= 1;
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)levels - 1);
            }
            e->key = key; e->last = g_gfx_frames;
            t = e->tex;
        }
    }
have_tex:
    c_bind(t);
    tex_sampler(t, mode0);
    return t;
}

/* the bound texture t: the sampler settings of TX_SETMODE0 */
static void tex_sampler(GLuint t, u32 mode0) {
    if (g_tex_params[t & 0xFFFF] == mode0 + 1) return;            /* sampler settings unchanged */
    g_tex_params[t & 0xFFFF] = mode0 + 1;
    static const GLint wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap[mode0 & 3]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap[(mode0 >> 2) & 3]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (mode0 & 0x10) ? GL_LINEAR : GL_NEAREST);
    static const GLint minf[8] = {GL_NEAREST, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST,
                                  GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR};
    GLint mf = minf[(mode0 >> 5) & 7];
    if (g_trilinear) { if (mf == GL_LINEAR_MIPMAP_NEAREST) mf = GL_LINEAR_MIPMAP_LINEAR;
                       else if (mf == GL_NEAREST_MIPMAP_NEAREST) mf = GL_NEAREST_MIPMAP_LINEAR; }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mf);
    if (g_aniso > 1.0f || g_aniso_live)          /* after a live change also 1 (off) on textures that had more */
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY,
                        g_aniso > 1.0f && (mf == GL_LINEAR || mf >= GL_LINEAR_MIPMAP_NEAREST) ? g_aniso : 1.0f);
    float bias = (float)(s8)((mode0 >> 9) & 0xFF) / 32.0f;
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, bias);
}

/* ---- draw state ---- */
static void set_state(bool tri) {
    u32 gm = gx_bp[0x00], zm = gx_bp[0x40], bm = gx_bp[0x41], pf = gx_bp[0x43] & 7;
    float wd, ht, xo, yo;
    memcpy(&wd, &gx_xf[0x101A], 4); memcpy(&ht, &gx_xf[0x101B], 4);
    memcpy(&xo, &gx_xf[0x101D], 4); memcpy(&yo, &gx_xf[0x101E], 4);
    int xoff = (int)(gx_bp[0x59] & 0x3FF) * 2, yoff = (int)((gx_bp[0x59] >> 10) & 0x3FF) * 2;
    float vx = xo - wd - xoff, vy = yo - (ht < 0 ? -ht : ht) - yoff;
    if (g_res == 1) c_viewport((GLint)vx, (GLint)vy, (GLsizei)(2 * (wd < 0 ? -wd : wd)), (GLsizei)(2 * (ht < 0 ? -ht : ht)));
    else c_viewport((GLint)(vx * g_res), (GLint)(vy * g_res), (GLsizei)(2 * (wd < 0 ? -wd : wd) * g_res),
                    (GLsizei)(2 * (ht < 0 ? -ht : ht) * g_res));
    /* scissor (BP 0x20 / 0x21, inclusive, minus the scissor offset) */
    int sx0 = (int)((gx_bp[0x20] >> 12) & 0x7FF) - xoff, sy0 = (int)(gx_bp[0x20] & 0x7FF) - yoff;
    int sx1 = (int)((gx_bp[0x21] >> 12) & 0x7FF) - xoff + 1, sy1 = (int)(gx_bp[0x21] & 0x7FF) - yoff + 1;
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    c_en(E_SCISSOR, 1);
    if (g_tool_hide2d) c_scissor(0, 0, 0, 0);                  /* the SnC tool's Game UI off: this 2D pass hidden */
    else c_scissor(sx0 * g_res, sy0 * g_res, (sx1 > sx0 ? sx1 - sx0 : 0) * g_res, (sy1 > sy0 ? sy1 - sy0 : 0) * g_res);
    /* depth */
    if (zm & 1) { c_en(E_DEPTH, 1); c_depthfunc(GL_NEVER + ((zm >> 1) & 7)); c_depthmask((zm >> 4) & 1); }
    else { c_en(E_DEPTH, 0); c_depthmask(0); }
    /* cull: Dolphin's GL mapping (front face CCW for mode 2 'front', else CW) is for an unflipped y; our vertex
       shader flips y for the top-row-first EFB, which reverses the winding, so the faces swap */
    u32 cull = (gm >> 14) & 3;
    if (tri && cull) { c_en(E_CULL, 1); c_frontface(cull == 2 ? GL_CW : GL_CCW); }
    else c_en(E_CULL, 0);
    /* blend / logic op; formats without alpha: destination alpha reads as 1 */
    bool has_alpha = pf == 1;
    static const GLenum src_f[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA,
                                    GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};
    static const GLenum dst_f[8] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA,
                                    GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};
    c_en(E_LOGIC, 0);
    if (bm & 1) {
        c_en(E_BLEND, 1);
        if (bm & (1u << 11)) c_blend(GL_FUNC_REVERSE_SUBTRACT, GL_ONE, GL_ONE);
        else {
            GLenum s = src_f[(bm >> 8) & 7], d = dst_f[(bm >> 5) & 7];
            if (!has_alpha) {
                if (s == GL_DST_ALPHA) s = GL_ONE; else if (s == GL_ONE_MINUS_DST_ALPHA) s = GL_ZERO;
                if (d == GL_DST_ALPHA) d = GL_ONE; else if (d == GL_ONE_MINUS_DST_ALPHA) d = GL_ZERO;
            }
            c_blend(GL_FUNC_ADD, s, d);
        }
    } else {
        c_en(E_BLEND, 0);
        if (bm & 2) { c_en(E_LOGIC, 1); c_logic(GL_CLEAR_OP + ((bm >> 12) & 15)); }
    }
    c_colormask((bm >> 3) & 1, ((bm >> 4) & 1) && has_alpha);
}

static u64 st_draws, st_tris, st_copies;
static void write_png(const char* path, const u8* rgba, u32 w, u32 h);

/* ---- draws, batched ----
   Consecutive draws with the same render state go to the GPU as one indexed draw: the vertex stage runs on the
   CPU, so matrix / light / vertex format writes do not change GL state; the batch is drawn when a BP register or
   an XF register in the 0x1000 range actually changes value (g_gfx_dirty, gfx_queue.c), the primitive class
   changes, before EFB copies, or when it gets large. Quads, strips and fans become triangle indices (strip winding
   as GL's), line strips line pairs. */
static GfxVertex* b_vtx;
static u32 b_nv, b_vcap;
static u32* b_idx;
static u32 b_ni, b_icap;
static int b_class = -1;                       /* 0 triangles, 1 lines, 2 points; + 3: GPU vertex stage */
static GfxRawVertex* b_rvtx;                   /* the vertices of a GPU-stage batch */
static u32 b_rcap;
/* GPU vertex stage: the GL side's XF words in the uniform block layout, uploaded (the changed range) when a GPU
   batch is drawn; the open GPU batch is drawn before an XF word changes (gfx_xf_changing) */
bool g_gfx_gpuvtx;
static GLuint g_vs_gpu, g_vao2, g_vbo2, g_ibo2, g_ubo, g_ubo_c, g_skin_ubo;
/* the two XF blocks (see VS_GPU_SRC): words, the changed range [lo, hi) of each (copied from gx_xf when a GPU draw
   needs them), and the ring segment count when each was last written to the ring (~0: write it again) */
static u32 g_xh[XFH_WORDS], g_xc[XFC_WORDS];
static u32 g_xh_lo = 0, g_xh_hi = XFH_WORDS, g_xc_lo = 0, g_xc_hi = XFC_WORDS;
static inline u32 xh_src(u32 i) { return gx_xf[i < 0x100 ? i : i < 0x160 ? i + 0x300 : 0x1000 + i - 0x160]; }
static inline u32 xc_src(u32 i) { return gx_xf[i + 0x500]; }
/* GPU stage data ring: one persistently mapped buffer (glBufferStorage, GL 4.4 / ARB_buffer_storage) for the
   vertices, indices and XF snapshots of GPU batches, written with memcpy - per-batch glBufferSubData calls cost
   about 3 us each (1.4 million batches in the race segment: 5.6 s). 8 segments of 16 MB, each fenced when left
   and waited for before it is reused; a batch (XF snapshot + at most 32768 vertices, or one GX draw of up to
   65535) always fits in one segment - with 8 MB segments a full batch spilled into the next one and drew garbage. Without glBufferStorage: glBufferSubData as before. */
typedef void (APIENTRY *PFN_BufferStorage)(GLenum, GLsizeiptr, const void*, GLbitfield);
static PFN_BufferStorage p_glBufferStorage;
#define RING_SIZE (128u << 20)
#define RING_SEGS 8u
static GLuint g_ring;
static u8* g_ring_ptr;
static u32 g_ring_off, g_ring_seg;
static u64 g_ring_segcount;
static GLsync g_ring_fence[RING_SEGS];
static GLint g_ubo_align = 256;
static u64 g_xh_seg = ~0ull, g_xc_seg = ~0ull;
static u64 st_ring_waits, st_ring_wait_ns, st_ring_long;
static u64 st_xf_hot, st_xf_cold;
/* the changed XF words into the block copies; a block that changed is written to the ring again */
static void xfu_refresh(void) {
    if (g_xh_lo < g_xh_hi) {                                  /* its three source ranges, one copy each */
        static const u32 seg[3][2] = {{0x000, 0x000}, {0x100, 0x400}, {0x160, 0x1000}};   /* block start, gx_xf start */
        static const u32 end[3] = {0x100, 0x160, XFH_WORDS};
        for (int k = 0; k < 3; k++) {
            u32 a = g_xh_lo > seg[k][0] ? g_xh_lo : seg[k][0], b = g_xh_hi < end[k] ? g_xh_hi : end[k];
            if (a < b) memcpy(g_xh + a, gx_xf + seg[k][1] + (a - seg[k][0]), (b - a) * 4);
        }
        g_xh_lo = XFH_WORDS; g_xh_hi = 0; g_xh_seg = ~0ull;
    }
    if (g_xc_lo < g_xc_hi) {
        memcpy(g_xc + g_xc_lo, gx_xf + 0x500 + g_xc_lo, (g_xc_hi - g_xc_lo) * 4);
        g_xc_lo = XFC_WORDS; g_xc_hi = 0; g_xc_seg = ~0ull;
    }
}
/* ring: the blocks at off (XFU_CHUNK bytes reserved; written and bound only when changed or their segment was left) */
static void xfu_ring(u32 off) {
    if (g_xh_seg != g_ring_segcount) {
        memcpy(g_ring_ptr + off, g_xh, XFH_WORDS * 4);
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ring, (GLintptr)off, (GLsizeiptr)(XFH_WORDS * 4));
        g_xh_seg = g_ring_segcount; st_xf_hot++;
    }
    if (g_xc_seg != g_ring_segcount) {
        memcpy(g_ring_ptr + off + XFH_AL, g_xc, XFC_WORDS * 4);
        glBindBufferRange(GL_UNIFORM_BUFFER, 2, g_ring, (GLintptr)(off + XFH_AL), (GLsizeiptr)(XFC_WORDS * 4));
        g_xc_seg = g_ring_segcount; st_xf_cold++;
    }
}
/* without the ring: a buffer per block, orphaned when it changed */
static void xfu_ubo(void) {
    if (g_xh_seg != 0) {
        glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
        glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)(XFH_WORDS * 4), g_xh, GL_DYNAMIC_DRAW);
        g_xh_seg = 0;
    }
    if (g_xc_seg != 0) {
        glBindBuffer(GL_UNIFORM_BUFFER, g_ubo_c);
        glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)(XFC_WORDS * 4), g_xc, GL_DYNAMIC_DRAW);
        g_xc_seg = 0;
    }
}
static u32 ring_alloc(u32 bytes, u32 align) {
    const u32 seg = RING_SIZE / RING_SEGS;
    u32 off = (g_ring_off + align - 1) / align * align;
    if (off + bytes > (g_ring_seg + 1) * seg) {                     /* next segment */
        g_ring_fence[g_ring_seg] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        g_ring_seg = (g_ring_seg + 1) % RING_SEGS;
        g_ring_segcount++;
        if (g_ring_fence[g_ring_seg]) {
            static u64 st_timeouts;
            u64 t0 = SDL_GetTicksNS();
            { void wd_stage(int, const char*); wd_stage(2, "waiting for the GPU (ring fence)"); }
            while (glClientWaitSync(g_ring_fence[g_ring_seg], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull) == 0x911B)
                if (++st_timeouts < 4) fprintf(stderr, "[gfx] ring: GPU more than 1 s behind%c", 10);   /* TIMEOUT_EXPIRED */
            glDeleteSync(g_ring_fence[g_ring_seg]);
            g_ring_fence[g_ring_seg] = 0;
            u64 dt = SDL_GetTicksNS() - t0;
            st_ring_waits++; st_ring_wait_ns += dt;
            if (dt > 2000000ull) st_ring_long++;
        }
        off = (g_ring_seg * seg + align - 1) / align * align;     /* segments are not multiples of every alignment */
    }
    g_ring_off = off + bytes;
    return off;
}
static GLuint g_vao3;                          /* the CPU stage's vertices in the ring */
/* without the ring: into a part of the buffer no draw uses yet (it is renewed when full), so nothing has to wait */
static void buf_append(GLenum target, size_t off, size_t n, const void* p) {
    void* d = glMapBufferRange(target, (GLintptr)off, (GLsizeiptr)n, 0x2 | 0x4 | 0x20);   /* write, invalidate range, unsynchronized */
    if (d) { memcpy(d, p, n); if (glUnmapBuffer(target)) return; }
    glBufferSubData(target, (GLintptr)off, (GLsizeiptr)n, p);
}
static u32 g_bound;                            /* texture maps bound by the last setup_state (debug log) */
static u64 st_batches;

static void batch_flush(void) {
    if (b_ni && b_class >= 3) {
        static const GLenum mode[3] = {GL_TRIANGLES, GL_LINES, GL_POINTS};
        static size_t vbo_used, ibo_used;
        const size_t VBO_SIZE = 32u << 20, IBO_SIZE = 8u << 20;
        if (g_ring) {
            size_t vb = (size_t)b_nv * sizeof(GfxRawVertex), ib = (size_t)b_ni * 4;
            xfu_refresh();
            /* one allocation per batch (a segment fence never falls between its parts): space for both XF blocks
               (256-aligned), vertices (offset a multiple of the vertex size, for the base vertex), indices */
            const u32 vs = (u32)sizeof(GfxRawVertex);               /* 128: a multiple of the UBO alignment's divisors */
            const u32 usz = (XFU_CHUNK + vs - 1) / vs * vs;
            u32 base = ring_alloc(usz + (u32)vb + (u32)ib, vs > 256 ? vs : 256), uoff = base, voff = base + usz, ioff = voff + (u32)vb;
            xfu_ring(uoff);                                          /* the blocks that changed, or whose segment was left */
            memcpy(g_ring_ptr + voff, b_rvtx, vb);
            memcpy(g_ring_ptr + ioff, b_idx, ib);
            glBindVertexArray(g_vao2);
            glDrawElementsBaseVertex(mode[b_class - 3], (GLsizei)b_ni, GL_UNSIGNED_INT, (const void*)(uintptr_t)ioff,
                                     (GLint)(voff / sizeof(GfxRawVertex)));
            st_batches++;
            if (b_class == 3) st_tris += b_ni / 3;
            b_nv = b_ni = 0;
            return;
        }
        xfu_refresh();
        xfu_ubo();                                                   /* the blocks that changed (orphaned: no sync) */
        size_t vb = (size_t)b_nv * sizeof(GfxRawVertex), ib = (size_t)b_ni * 4;
        glBindVertexArray(g_vao2);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo2);
        if (vbo_used + vb > VBO_SIZE) { glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)VBO_SIZE, NULL, GL_STREAM_DRAW); vbo_used = 0; }
        if (ibo_used + ib > IBO_SIZE) { glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)IBO_SIZE, NULL, GL_STREAM_DRAW); ibo_used = 0; }
        buf_append(GL_ARRAY_BUFFER, vbo_used, vb, b_rvtx);
        buf_append(GL_ELEMENT_ARRAY_BUFFER, ibo_used, ib, b_idx);
        glDrawElementsBaseVertex(mode[b_class - 3], (GLsizei)b_ni, GL_UNSIGNED_INT, (const void*)ibo_used,
                                 (GLint)(vbo_used / sizeof(GfxRawVertex)));
        vbo_used += vb;
        ibo_used += ib;
        glBindVertexArray(g_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        st_batches++;
        if (b_class == 3) st_tris += b_ni / 3;
    } else if (b_ni) {
        static const GLenum mode[3] = {GL_TRIANGLES, GL_LINES, GL_POINTS};
        static size_t vbo_used, ibo_used;
        const size_t VBO_SIZE = 16u << 20, IBO_SIZE = 8u << 20;
        size_t vb = (size_t)b_nv * sizeof(GfxVertex), ib = (size_t)b_ni * 4;
        if (g_ring) {                                                /* (2026-12-29: glBufferSubData can wait for the card) */
            const u32 voff = ring_alloc((u32)(vb + ib), (u32)sizeof(GfxVertex)), ioff = voff + (u32)vb;
            memcpy(g_ring_ptr + voff, b_vtx, vb);
            memcpy(g_ring_ptr + ioff, b_idx, ib);
            glBindVertexArray(g_vao3);
            glDrawElementsBaseVertex(mode[b_class], (GLsizei)b_ni, GL_UNSIGNED_INT, (const void*)(uintptr_t)ioff, (GLint)(voff / sizeof(GfxVertex)));
            st_batches++;
            if (b_class == 0) st_tris += b_ni / 3;
            b_nv = b_ni = 0;
            return;
        }
        glBindVertexArray(g_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        if (vbo_used + vb > VBO_SIZE) { glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)VBO_SIZE, NULL, GL_STREAM_DRAW); vbo_used = 0; }
        if (ibo_used + ib > IBO_SIZE) { glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)IBO_SIZE, NULL, GL_STREAM_DRAW); ibo_used = 0; }
        buf_append(GL_ARRAY_BUFFER, vbo_used, vb, b_vtx);
        buf_append(GL_ELEMENT_ARRAY_BUFFER, ibo_used, ib, b_idx);
        static int nodraw = -1;
        if (nodraw < 0) nodraw = getenv("SNC_NODRAW") != NULL;      /* experiment: CPU side only */
        if (!nodraw)
        glDrawElementsBaseVertex(mode[b_class], (GLsizei)b_ni, GL_UNSIGNED_INT, (const void*)ibo_used,
                                 (GLint)(vbo_used / sizeof(GfxVertex)));
        vbo_used += vb;
        ibo_used += ib;
        st_batches++;
        if (b_class == 0) st_tris += b_ni / 3;
    }
    b_nv = b_ni = 0;
}

/* GL state for the draws that follow: program, uniforms, textures, fixed-function state */
/* ---- the GPU vertex stage, one small program per case (2026-12-29) ----
   VS_GPU_SRC does everything any 3D draw (and a native model) can need and asks the XF registers what to do at every vertex: on
   an old graphics chip (Intel HD 4000, issue 2) that was most of a picture's time, and it took minutes to build. gen_vertex writes the
   same formulas, in the same order, for one setting of those registers (vs_key: channels, light masks, texgens, skinned or
   not), as Dolphin does. VS_GPU_SRC stays for the native models (nmodel.c) and for normal maps. SNC_VSGEN=0: only it. */
#define VSK_MAX 24
static u32 g_vs_skin;                          /* the coming draw: 0 not skinned, 1 the game's skinning, 2 a native model */
static bool g_vs_stale;                        /* a register the choice of the program depends on changed (gfx_xf_changing) */
static u32 g_vs_ix = ~0u;                      /* ... its matrix rows, when all its vertices have the same: position | first four texgens << 6, 12, 18, 24; else ~0 */
#define VSK_ID 0x40000000u                     /* a texgen's second matrix is 1: nothing to do */
static int vs_key(u32* k) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_VSGEN"); on = !(e && *e == '0'); }
    if (!on || g_vs_skin == 2 || gx_xf[0x1026] != 0) return 0;
    u32 nc = gx_xf[0x1009] & 3, nt = gx_xf[0x103F] & 15, dual = gx_xf[0x1012] & 1;
    if (nc > 2) nc = 2;
    if (nt > 8) nt = 8;
    int n = 0;
    const bool fix = g_vs_ix != ~0u && nt <= 4;
    k[n++] = nc | nt << 2 | dual << 6 | g_vs_skin << 7 | (u32)fix << 8;
    if (fix) k[n++] = g_vs_ix & ((1u << (6 + 6 * nt)) - 1);
    for (u32 c = 0; c < nc; c++) for (u32 a = 0; a < 2; a++) {             /* colour, alpha */
        u32 v = gx_xf[0x100E + c + 2 * a] & 0x7FFF;
        if (!(v & 2)) v &= 1; else if (!(v & 0x783C)) v &= 0x43;            /* (bits that say nothing then) */
        k[n++] = v;
    }
    for (u32 t = 0; t < nt; t++) {
        const u32 v = gx_xf[0x1040 + t], type = v >> 4 & 7;
        k[n++] = type == 2 || type == 3 ? v & 0x70 : type == 1 ? v & 0x7070 : v & 0xFF6;
        if (dual && type != 1 && type != 2 && type != 3) {
            const u32 pi = gx_xf[0x1050 + t] & 0x13F;
            k[n++] = post_one(pi) ? VSK_ID : pi;
        }
    }
    return n;
}
static void gen_vertex(Str* s, const u32* k) {
    const u32 nc = k[0] & 3, nt = k[0] >> 2 & 15, dual = k[0] >> 6 & 1, skin = k[0] >> 7 & 1;
    const bool fix = k[0] >> 8 & 1;
    const u32 ix = fix ? k[1] : 0;
    const u32* q = k + (fix ? 2 : 1);
    sadd(s, "#version 330 core\n"
            "layout(location=0) in vec3 a_pos; layout(location=1) in vec3 a_nrm;\n"
            "layout(location=2) in vec4 a_t01; layout(location=3) in vec4 a_t23; layout(location=4) in vec4 a_t45;\n"
            "layout(location=5) in vec4 a_t67; layout(location=6) in vec4 a_col0; layout(location=7) in vec4 a_col1;\n"
            "layout(location=8) in uvec4 a_m0; layout(location=9) in uvec4 a_m1; layout(location=10) in uvec4 a_m2;\n");
    if (skin) sadd(s, "layout(location=11) in uvec4 a_bones; layout(location=12) in uvec4 a_wts;\nlayout(std140) uniform SKIN { vec4 sk[1024]; };\n");
    sadd(s, "layout(std140) uniform XFH { uvec4 xh[112]; };\nlayout(std140) uniform XFC { uvec4 xc[96]; };\n"
            "out vec4 v_col0; out vec4 v_col1; out vec3 v_tex0; out vec3 v_tex1; out vec3 v_tex2; out vec3 v_tex3;\n"
            "out vec3 v_tex4; out vec3 v_tex5; out vec3 v_tex6; out vec3 v_tex7;\n"
            "vec4 H(uint i) { return uintBitsToFloat(xh[i]); }\n"
            "vec4 C(uint i) { return uintBitsToFloat(xc[i]); }\n"
            "vec4 C8(uint v) { return vec4(float((v >> 24u) & 255u), float((v >> 16u) & 255u), float((v >> 8u) & 255u), float(v & 255u)) / 255.0; }\n"
            "float M4(vec4 m, vec4 v) { return m.x * v.x + m.y * v.y + m.z * v.z + m.w * v.w; }\n");
    sadd(s, "void main() {\n  vec3 P = a_pos, N = a_nrm;\n");
    if (!fix) sadd(s, "  uint pn = a_m0.x;\n");
    if (skin) sadd(s, "  if ((a_m2.y & 2u) != 0u) {\n    vec3 sp = vec3(0.0), sn = vec3(0.0);\n"
                      "    for (int k = 0; k < 4; k++) {\n"
                      "      float w = float(a_wts[k]) / 128.0; if (w <= 0.0) continue;\n"
                      "      uint b = a_bones[k] * 4u;\n"
                      "      vec3 r = sk[b].xyz, u = sk[b + 1u].xyz, at = sk[b + 2u].xyz, t = sk[b + 3u].xyz;\n"
                      "      sp += w * (r * P.x + u * P.y + at * P.z + t); sn += w * (r * N.x + u * N.y + at * N.z);\n"
                      "    }\n    P = sp; N = sn;\n  }\n");
    sadd(s, "  vec4 p4 = vec4(P, 1.0);\n"
            "  vec3 vp = ");
    if (fix) sadd(s, "vec3(M4(H(%uu), p4), M4(H(%uu), p4), M4(H(%uu), p4));\n", ix & 63, (ix + 1) & 63, (ix + 2) & 63);
    else sadd(s, "vec3(M4(H(pn & 63u), p4), M4(H((pn + 1u) & 63u), p4), M4(H((pn + 2u) & 63u), p4));\n");
    bool lit = false;
    for (u32 i = 0; i < 2 * nc; i++) lit |= (q[i] & 2) && (q[i] & 0x783C);
    if (lit && fix) {
        sadd(s, "  vec3 vn = vec3(0.0, 0.0, 1.0);\n  if ((a_m2.y & 1u) != 0u) {\n");
        for (u32 r = 0; r < 3; r++) {
            const u32 j = 0x100 + 3 * (ix & 31) + 3 * r;
            sadd(s, "    { vec3 m = vec3(");
            for (u32 c = 0; c < 3; c++) sadd(s, "uintBitsToFloat(xh[%u].%c)%s", (j + c) >> 2, "xyzw"[(j + c) & 3], c < 2 ? ", " : ");");
            sadd(s, " vn.%c = m.x * N.x + m.y * N.y + m.z * N.z; }\n", "xyz"[r]);
        }
        sadd(s, "    float l = length(vn); if (l > 0.0) vn /= l;\n  }\n");
    } else if (lit)                             /* 0x400 + 3 x row: not four words apart, so it lies across them */
        sadd(s, "  vec3 vn = vec3(0.0, 0.0, 1.0);\n"
                "  if ((a_m2.y & 1u) != 0u) {\n"
                "    uint nb = 3u * (pn & 31u);\n"
                "    for (uint r = 0u; r < 3u; r++) { uint j = nb + 3u * r; vec3 m = vec3(H(64u + (j >> 2u))[j & 3u], H(64u + ((j + 1u) >> 2u))[(j + 1u) & 3u], H(64u + ((j + 2u) >> 2u))[(j + 2u) & 3u]);\n"
                "      vn[r] = m.x * N.x + m.y * N.y + m.z * N.z; }\n"
                "    float l = length(vn); if (l > 0.0) vn /= l;\n  }\n");
    /* the projection (0x1020 on: word 0x160 + 0x20 = vector 96) and the viewport's depth (0x101C, 0x101F: vector 95) */
    sadd(s, "  vec4 p0 = H(96u), p1 = H(97u), vz = H(95u);\n"
            "  float cx = p0.x * vp.x + p0.y * vp.z, cy = p0.z * vp.y + p0.w * vp.z, cz = p1.x * vp.z + p1.y, cw = -vp.z;\n"
            "  float zgl = 2.0 * (vz.w * cw + vz.x * cz) / 16777215.0 - cw;\n"
            "  gl_Position = vec4(cx, -cy, zgl, cw);\n"
            "  vec4 col0 = vec4(0.0), col1 = vec4(0.0);\n");
    for (u32 c = 0; c < nc; c++) {
        const bool one = q[0] == q[1];
        for (u32 a = 0; a < (one ? 1u : 2u); a++) {
            const u32 v = q[a], mask = (v >> 2 & 15) | (v >> 11 & 15) << 4, dif = v >> 7 & 3, att = v >> 9 & 3;
            char mat[40], amb[40];                /* 0x100A + c: ambient, 0x100C + c: material (vectors 90, 91) */
            snprintf(mat, sizeof mat, v & 1 ? "a_col%u" : "C8(xh[%u].%c)", v & 1 ? c : 91u, "xy"[c]);
            snprintf(amb, sizeof amb, v & 0x40 ? "a_col%u" : "C8(xh[%u].%c)", v & 0x40 ? c : 90u, "zw"[c]);
            sadd(s, "  { vec4 mat = %s, acc = mat;\n", mat);
            if (v & 2) {
                sadd(s, "    acc = %s;\n", amb);
                for (u32 i = 0; i < 8; i++) if (mask & (1u << i)) {
                    const u32 L = 64 + 4 * i;                                    /* the light's four vectors: colour .w; 4 - 6 angle, 7 - 9 distance, 10 - 12 place, 13 - 15 direction */
                    sadd(s, "    { vec4 l1 = C(%uu), l2 = C(%uu), l3 = C(%uu); vec3 lp = vec3(l2.zw, l3.x), ld = l3.yzw, ca = l1.xyz, da = vec3(l1.w, l2.xy);\n"
                            "      vec3 d = lp - vp; float attn = 1.0;\n", L + 1, L + 2, L + 3);
                    if (att == 3) sadd(s, "      float dist2 = dot(d, d), dist = sqrt(dist2); if (dist > 0.0) d /= dist;\n"
                                          "      float c = max(dot(d, ld), 0.0);\n"
                                          "      float num = ca.x + ca.y * c + ca.z * c * c, den = da.x + da.y * dist + da.z * dist2;\n"
                                          "      attn = max(num, 0.0) / (den != 0.0 ? den : 1e-30);\n");
                    else if (att == 1) sadd(s, "      float len = length(d); if (len > 0.0) d /= len;\n"
                                               "      float nd = dot(vn, d), h = dot(vn, ld), a = nd >= 0.0 ? max(h, 0.0) : 0.0;\n"
                                               "      float num = ca.x + ca.y * a + ca.z * a * a, den = da.x + da.y * a + da.z * a * a;\n"
                                               "      attn = max(num, 0.0) / (den != 0.0 ? den : 1e-30);\n");
                    else sadd(s, "      float len = length(d); if (len > 0.0) d /= len;\n");
                    sadd(s, "      float dt = dot(vn, d);\n      acc += (%s) * C8(xc[%u].w); }\n",
                         dif == 0 ? "attn" : dif == 1 ? "dt * attn" : "max(dt, 0.0) * attn", L);
                }
                sadd(s, "    acc = mat * clamp(acc, 0.0, 1.0);\n");
            }
            sadd(s, one ? "    col%u = acc; }\n" : a ? "    col%u.a = acc.a; }\n" : "    col%u.rgb = acc.rgb; }\n", c);
        }
        q += 2;
    }
    sadd(s, "  v_col0 = col0; v_col1 = col1;\n");
    static const char* TM[8] = {"a_m0.y", "a_m0.z", "a_m0.w", "a_m1.x", "a_m1.y", "a_m1.z", "a_m1.w", "a_m2.x"};
    static const char* TC[8] = {"a_t01.xy", "a_t01.zw", "a_t23.xy", "a_t23.zw", "a_t45.xy", "a_t45.zw", "a_t67.xy", "a_t67.zw"};
    for (u32 t = 0; t < 8; t++) {
        if (t >= nt) { sadd(s, "  v_tex%u = vec3(0.0, 0.0, 1.0);\n", t); continue; }
        const u32 info = *q++, type = info >> 4 & 7, src = info >> 7 & 31, stq = info >> 1 & 1, abc1 = info >> 2 & 1;
        if (type == 2 || type == 3) { sadd(s, "  v_tex%u = vec3(col%u.xy, 1.0);\n", t, type - 2); continue; }
        if (type == 1) {
            const u32 o = info >> 12 & 7;
            if (o < t) sadd(s, "  v_tex%u = v_tex%u;\n", t, o); else sadd(s, "  v_tex%u = vec3(0.0, 0.0, 1.0);\n", t);
            continue;
        }
        char in[48];
        if (src == 0) snprintf(in, sizeof in, "P"); else if (src == 1) snprintf(in, sizeof in, "N");
        else if (src == 2) snprintf(in, sizeof in, "a_col0.rgb");
        else if (src >= 5 && src <= 12) snprintf(in, sizeof in, "vec3(%s, 1.0)", TC[src - 5]);
        else snprintf(in, sizeof in, "vec3(0.0, 0.0, 1.0)");
        sadd(s, "  { vec4 i4 = vec4(%s, 1.0);%s", in, abc1 ? "" : " i4.z = 1.0;");
        if (fix) {
            const u32 m = ix >> (6 + 6 * t) & 63;
            sadd(s, "\n    vec3 o = vec3(M4(H(%uu), i4), M4(H(%uu), i4), ", m, (m + 1) & 63);
            if (stq) sadd(s, "M4(H(%uu), i4));\n", (m + 2) & 63); else sadd(s, "1.0);\n");
        } else {
            sadd(s, " uint m = %s;\n    vec3 o = vec3(M4(H(m & 63u), i4), M4(H((m + 1u) & 63u), i4), ", TM[t]);
            sadd(s, stq ? "M4(H((m + 2u) & 63u), i4));\n" : "1.0);\n");
        }
        if (dual) {
            const u32 pi = *q++, b = pi & 63;
            if (pi != VSK_ID) {
                sadd(s, "    vec4 d4 = vec4(o, 1.0);\n");
                if (pi & 0x100) sadd(s, "    { float l = length(d4.xyz); if (l > 0.0) d4.xyz /= l; }\n");
                sadd(s, "    o = vec3(M4(C(%uu), d4), M4(C(%uu), d4), M4(C(%uu), d4));\n", b, b + 1, b + 2);
            }
        }
        sadd(s, "    v_tex%u = o; }\n", t);
    }
    sadd(s, "}\n");
}
/* the vertex shaders made (shared by the programs) and the programs of the GPU stage: fragment shader x vertex case */
typedef struct { u64 key; GLuint vs; } VShader;
static VShader g_vsh[512];
static int g_nvsh;
typedef struct { u64 key; GLuint prog; GLint reg, konst, aref; int last[34]; bool have; } GProg;
#define GPROG_N 4096u                          /* open hash; never full: it starts over at 3/4 */
static GProg g_gp[GPROG_N];
static u32 g_ngp;
static GLuint vs_for(const u32* k, int nk) {
    if (!nk) { if (!g_vs_gpu) g_vs_gpu = shader_start(GL_VERTEX_SHADER, VS_GPU_SRC); return g_vs_gpu; }
    const u64 h = hash64(k, (size_t)nk * 4, 0x5653ull);
    for (int i = 0; i < g_nvsh; i++) if (g_vsh[i].key == h) return g_vsh[i].vs;
    Str s = {0};
    gen_vertex(&s, k);
    const GLuint vs = shader_start(GL_VERTEX_SHADER, s.s);
    static int show = -1; if (show < 0) show = getenv("SNC_VSSHOW") != NULL;
    if (show) fprintf(stderr, "[vs] case %d%c%s%c", g_nvsh, 10, s.s, 10);
    free(s.s);
    if (g_nvsh < 512) { g_vsh[g_nvsh].key = h; g_vsh[g_nvsh++].vs = vs; }
    return vs;
}
static GProg* gp_slot(u64 key) {
    u32 i = (u32)(key >> 20) & (GPROG_N - 1);
    while (g_gp[i].prog && g_gp[i].key != key) i = (i + 1) & (GPROG_N - 1);
    return &g_gp[i];
}
static u64 gp_key(const Prog* p, const u32* k, int nk) { return hash64(k, (size_t)nk * 4, p->hash ^ 0x4750ull); }
static GLuint gprog_start(Prog* p, const u32* k, int nk) {
    if (prog_log()) {
        fprintf(prog_log(), "G %016llX", (unsigned long long)p->hash);
        for (int i = 0; i < nk; i++) fprintf(prog_log(), " %04X", k[i]);
        fputc(10, prog_log()); fflush(prog_log());
    }
    GLuint g = glCreateProgram();
    glAttachShader(g, vs_for(k, nk));
    glAttachShader(g, p->fs);
    glLinkProgram(g);
    return g;
}
static GProg* gprog_ready(Prog* p, GLuint g, u64 key) {
    link_check(g, p->fs, " (gpu)");
    if (g_ngp >= GPROG_N * 3 / 4) {
        for (u32 i = 0; i < GPROG_N; i++) if (g_gp[i].prog) glDeleteProgram(g_gp[i].prog);
        memset(g_gp, 0, sizeof g_gp); g_ngp = 0;
    }
    GProg* e = gp_slot(key);
    if (!e->prog) g_ngp++;
    e->key = key; e->prog = g; e->have = false;
    e->reg = glGetUniformLocation(g, "u_reg");
    e->konst = glGetUniformLocation(g, "u_konst");
    e->aref = glGetUniformLocation(g, "u_aref");
    glUseProgram(g);
    GLint units[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    glUniform1iv(glGetUniformLocation(g, "samp"), 8, units);
    GLuint bi = glGetUniformBlockIndex(g, "XFH");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 0);
    bi = glGetUniformBlockIndex(g, "XFC");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 2);
    bi = glGetUniformBlockIndex(g, "SKIN");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 1);
    S.prog = g;
    return e;
}
static GProg* gpu_program(Prog* p) {                     /* the same fragment shader with the GPU vertex stage */
    static u32 lk[VSK_MAX]; static int ln = -1; static u64 lh; static GProg* lg; static u32 lgen;
    u32 k[VSK_MAX];
    const int nk = vs_key(k);
    if (lg && lh == p->hash && ln == nk && lgen == g_ngp && !memcmp(lk, k, (size_t)nk * 4)) return lg;
    const u64 key = gp_key(p, k, nk);
    GProg* e = gp_slot(key);
    if (!e->prog) {
        const u64 t0 = SDL_GetTicksNS();
        e = gprog_ready(p, gprog_start(p, k, nk), key);
        prog_late(t0);
    }
    memcpy(lk, k, (size_t)nk * 4); ln = nk; lh = p->hash; lg = e; lgen = g_ngp;
    return e;
}

/* the normal-map variant of p's fragment shader with the GPU vertex stage (built from the current TEV state) */
static GLuint nmap_program(Prog* p) {
    if (p->nprog) return p->nprog;
    Str s = {0};
    gen_fragment(&s, true);
    GLuint fs = compile(GL_FRAGMENT_SHADER, s.s);
    free(s.s);
    GLuint g = glCreateProgram();
    glAttachShader(g, vs_for(NULL, 0));
    glAttachShader(g, fs);
    glLinkProgram(g);
    GLint ok = 0;
    glGetProgramiv(g, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(g, sizeof log, NULL, log); fprintf(stderr, "[gfx] link (normal map): %s", log); }
    p->nu_reg = glGetUniformLocation(g, "u_reg");
    p->nu_konst = glGetUniformLocation(g, "u_konst");
    p->nu_aref = glGetUniformLocation(g, "u_aref");
    p->nu_look0 = glGetUniformLocation(g, "u_look0");
    p->nu_look1 = glGetUniformLocation(g, "u_look1");
    p->nu_look2 = glGetUniformLocation(g, "u_look2");
    p->nu_look3 = glGetUniformLocation(g, "u_look3");
    p->nu_look4 = glGetUniformLocation(g, "u_look4"); p->nu_look5 = glGetUniformLocation(g, "u_look5");
    p->nu_look6 = glGetUniformLocation(g, "u_look6");
    p->nu_look7 = glGetUniformLocation(g, "u_look7"); p->nu_look8 = glGetUniformLocation(g, "u_look8");
    p->nu_look9 = glGetUniformLocation(g, "u_look9"); p->nu_lmat = glGetUniformLocation(g, "u_lmat");
    p->nu_shm = glGetUniformLocation(g, "u_shm"); p->nu_nflip = glGetUniformLocation(g, "u_nflip");
    glUseProgram(g);
    GLint units[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    glUniform1iv(glGetUniformLocation(g, "samp"), 8, units);
    glUniform1i(glGetUniformLocation(g, "u_nrm"), 8);
    glUniform1i(glGetUniformLocation(g, "u_shmap"), 9);                /* (R21) her shadow map */
    GLuint bi = glGetUniformBlockIndex(g, "XFH");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 0);
    bi = glGetUniformBlockIndex(g, "XFC");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 2);
    bi = glGetUniformBlockIndex(g, "SKIN");
    if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 1);
    S.prog = g;
    p->nprog = g; p->nhave = false;
    return g;
}
static float g_nflip[4];                                 /* u_nflip of the native model's current material */
static float blush_now(void) {                            /* her blush (SNC_BLUSH=<0..1>: tests, held) */
    static int init = 0; static float force = -1.0f;
    if (!init) { init = 1; const char* e = getenv("SNC_BLUSH"); if (e) force = (float)atof(e); }
    return force >= 0.0f ? force : g_face_blush;
}
static bool g_nmap_state;                                /* gfx_draw_nmodel: the next setup_state is for a normal map */
/* (R20, Project DIVA's look, the dev build's model look tab): [0..2] shadow colour, [3] its strength, [4] hair sheen strength,
   [5] the shadow colour's reach (lit level where it ends), [6] sheen sharpness, [7] sheen shift, [8..10] sheen colour
   (blue < 0: use the bitangent as the strand); all off by default. g_look_hair: this material is hair (per draw) */
float g_look_x[NMODEL_LOOKX_N] = {1.0f, 0.85f, 1.0f, 0.0f, 0.0f, 0.6f, 60.0f, 0.0f, 0.85f, 1.0f, 1.0f, 0.0f,
                                  0.0f, 1.5f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
/* (R21) [12] cast shadow strength (0 off), [13] its bias (texels), [14] its softness (texels), [15] bright-light
   limit (0 off), [16] eye highlight strength, [17] size, [18 / 19] x / y shift (iris radii), [20] iris glow,
   [21] hair light limit (1 off), [22] key light from above (0 = the game's light), [23] its side. g_look_mat: this material's kind (1 hair, 2 eye; per draw);
   g_shm / g_sh_info: the shadow map's matrix (view space -> its clip space) and (on, light, strength, texel) */
static float g_look_mat, g_shm[16], g_sh_info[4];
static GLuint g_sh_fb, g_sh_tex, g_sh_prog;
static GLint g_sh_um;
static float g_pal_last[1024 * 4];                       /* the skinning palette of the coming draws (gfx_palette) */
static float g_look[16] = {0, 1, 0, 0, 0.5f, 0, 1, 0, 1, 1, 3, 1, 1, 1, 1, 1};   /* gfx_draw_nmodel: the native model's
                                                                                  look (u_look0..3) */
bool g_look_bypass;                                       /* the dev build's model look tab: draw her with the game's lighting */

static void set_uniforms(GLint lreg, GLint lkonst, GLint laref, int* last, bool* have) {
    int u[34];
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) { u[i * 4 + k] = g_reg[i][k]; u[16 + i * 4 + k] = g_konst[i][k]; }
    u[32] = (int)(gx_bp[0xF3] & 0xFF); u[33] = (int)((gx_bp[0xF3] >> 8) & 0xFF);
    if (!*have || memcmp(last, u, sizeof u)) {                       /* uniforms only when changed */
        if (!*have || memcmp(last, u, 64)) glUniform4iv(lreg, 4, u);
        if (!*have || memcmp(last + 16, u + 16, 64)) glUniform4iv(lkonst, 4, u + 16);
        if (!*have || memcmp(last + 32, u + 32, 8)) { int aref[4] = {u[32], u[33], 0, 0}; glUniform4iv(laref, 1, aref); }
        memcpy(last, u, sizeof u);
        *have = true;
    }
}
/* the other settings are as they were: only the GPU stage's program for the registers now (a change of the lights' or the
   texture coordinates' set-up comes with nearly every material, and setup_state costs far more) */
static void vs_refresh(void) {
    GProg* gp = gpu_program(program(true));
    g_vs_stale = false;
    c_program(gp->prog);
    set_uniforms(gp->reg, gp->konst, gp->aref, gp->last, &gp->have);
}
static void setup_state(bool tri, bool gpu) {
    st_begin();
    Prog* p = program(gpu);
    if (gpu) g_vs_stale = false;
    bool nm = gpu && g_nmap_state;
    GProg* gp = gpu && !nm ? gpu_program(p) : NULL;
    GLuint prog = nm ? nmap_program(p) : gp ? gp->prog : p->prog;
    GLint lreg = nm ? p->nu_reg : gp ? gp->reg : p->u_reg, lkonst = nm ? p->nu_konst : gp ? gp->konst : p->u_konst,
          laref = nm ? p->nu_aref : gp ? gp->aref : p->u_aref;
    int* last = nm ? p->nlast : gp ? gp->last : p->last;
    bool* have = nm ? &p->nhave : gp ? &gp->have : &p->have;
    c_program(prog);
    if (nm) { glUniform4fv(p->nu_look0, 1, g_look); glUniform4fv(p->nu_look1, 1, g_look + 4);
              glUniform4fv(p->nu_look2, 1, g_look + 8); glUniform4fv(p->nu_look3, 1, g_look + 12);
              glUniform4fv(p->nu_look4, 1, g_look_x); glUniform4fv(p->nu_look5, 1, g_look_x + 4);
              float l6[4] = {g_look_x[8], g_look_x[9], g_look_x[10], g_look_x[11]};
              glUniform4fv(p->nu_look6, 1, l6);
              glUniform4fv(p->nu_look7, 1, g_look_x + 12); glUniform4fv(p->nu_look8, 1, g_look_x + 16);
              glUniform4fv(p->nu_look9, 1, g_look_x + 20);
              float lm[4] = {g_look_mat, g_sh_info[1], g_sh_info[0] > 0.5f ? g_sh_info[2] : 0.0f, g_sh_info[3]};
              glUniform4fv(p->nu_lmat, 1, lm); glUniformMatrix4fv(p->nu_shm, 1, 0, g_shm);
              glUniform4fv(p->nu_nflip, 1, g_nflip); }   /* (per material too: a material's own alpha state picks
                                                            another program - its blush / flip were lost) */
    set_uniforms(lreg, lkonst, laref, last, have);
    u32 nstages = ((gx_bp[0x00] >> 10) & 15) + 1, bound = 0;          /* textures of the stages that sample */
    g_state_copy = false;
    g_strip.state = false; g_setup_gpu = gpu;
    for (u32 s = 0; s < nstages; s++) {
        u32 order = gx_bp[0x28 + s / 2] >> ((s & 1) ? 12 : 0);
        u32 map = order & 7;
        if (((order >> 6) & 1) && !(bound & (1u << map))) {
            c_unit(map);
            texture_for((int)map);
            g_state_copy |= g_tex_copy;
            bound |= 1u << map;
        }
    }
    g_bound = bound;
    set_state(tri);
}

/* widescreen, one 2D draw (clip x relative to its viewport): squeezed by 1 / g_wide. In a race (g_hud_frame: the
   frame has made an EFB texture copy - the race glow does, the menus do not) the HUD moves out to the screen edges:
   the draw is split into elements (a triangle list in glyph quads of 6 vertices, quads of 4; consecutive pieces on
   the same line with small gaps form one run, i.e. one string), and a run wholly in the left third of the 4:3
   picture keeps its distance to the left edge, one in the right third to the right edge; the rest stays centred.
   Text batches hold several strings (timer, lap, ...), so the decision is per run, not per draw. Off while paused
   (gx.c BP 0x7E) and for the rest of a frame once a big 2D panel is drawn (a piece over 40% of the screen high and
   10% wide: the banners of dialogs and result screens, whose centred text the font splits across draws). */
static bool g_hud_frame, g_hud_paused, g_hud_panel;
/* SPLIT SCREEN (user 2026-12-25: the race UI was laid out as one full screen in local multiplayer): the players' views
   are two columns (2 players: halves; 3 / 4: quarters), and a run belongs to the column it lies in - near that
   COLUMN's left or right edge (under a fifth of it: place, time, lap) it keeps its distance to it, and so does a
   group right beside such a one (the item picture beside the place); the rest stays on the column's middle (the
   wrong-way sign, a finished player's results table: by the whole screen's thirds the sign went to the screen's edge). A run across the middle line (the portrait column, the level's name) stays in the middle of the screen.
   The number of views comes with BP 0x7E (gx.c snc_frame_pause); 0 online and in single player: the rules below */
static u32 g_hud_views;
/* Placement by LINE GROUPS. The font draws some glyphs in draws of their own (the results screen's time gaps:
   "+00", then ":14.17" in another draw), so a string can reach wide_2d as several runs that do not know each
   other. The runs of each frame are kept; at the next frame they are merged into groups (text pieces under 0.1 high on
   the same line, less than 0.12 apart) and each group gets one placement: wholly in the left / right third -> that edge; narrower than 0.25 ->
   by its centre (an icon growing in its pop animation crossed the third and jumped to the middle); else centred.
   A run then takes the placement of last frame's group that holds its centre (the nearest within 0.3 in height:
   result rows slide in), or the same rule on its own. SNC_HUDRUNS=0: the old per-run rule only. */
static int g_hudlog = -1;                                      /* SNC_HUDLOG=n: the runs of n frames (stderr) */
typedef struct { float lo, hi, ylo, yhi, side; bool text; } HudRun;      /* side: -1 .. 1, x edge */
static HudRun g_runs[512], g_groups[512];
static int g_nruns, g_ngroups;
static int hud_col(float lo, float hi) { return hi <= 0.01f ? -1 : lo >= -0.01f ? 1 : 0; }   /* split screen: its column, 0 across both */
static float hud_side(float lo, float hi, bool centre_rule) {
    if (g_hud_views > 1) {
        const int col = hud_col(lo, hi);
        if (!col) return 0;
        const float x0 = col < 0 ? -1.0f : 0.0f, l = lo - x0, r = x0 + 1.0f - hi;     /* (its margins in the column) */
        return x0 + (l < 0.2f && l < 0.5f * r ? 0.0f : r < 0.2f && r < 0.5f * l ? 1.0f : 0.5f);
    }
    if (hi <= -1.0f / 3) return -1;
    if (lo >= 1.0f / 3) return 1;
    float mid = 0.5f * (lo + hi);
    if (centre_rule && hi - lo < 0.25f) return mid < -1.0f / 3 ? -1 : mid > 1.0f / 3 ? 1 : 0;
    return 0;
}
static void hud_frame_start(void) {
    if (g_hudlog > 0 && g_nruns) { g_hudlog--; fprintf(stderr, "HUDFRAME end%c", 10); }
    int n = 0;
    for (int i = 0; i < g_nruns; i++) { g_groups[n] = g_runs[i]; g_groups[n].text = g_runs[i].yhi - g_runs[i].ylo < 0.1f; n++; }
    for (bool merged = true; merged;) {                        /* merge until nothing touches */
        merged = false;
        for (int a = 0; a < n; a++)
            for (int b = a + 1; b < n; b++) {
                HudRun *p = &g_groups[a], *q = &g_groups[b];
                /* text only (every run in both under 0.1 high): a table's icon column must not join the text
                   beside it (one results row whose portrait came within 0.12 of its time was centred). Per run, not
                   the merged height: a raised glyph (the apostrophe in DRAGON'S LAIR, user 2026-12-12) made the
                   title's group 0.103 high, its "D" then stayed a run of its own in the left third and went to the
                   screen's left edge */
                if (g_hud_views > 1 && hud_col(p->lo, p->hi) * hud_col(q->lo, q->hi) < 0 &&
                    (q->lo > p->hi ? q->lo - p->hi : p->lo - q->hi) > 0.05f) continue;       /* (two players' texts) */
                if (p->text && q->text &&
                    q->ylo < p->yhi && q->yhi > p->ylo && q->lo < p->hi + 0.12f && q->hi > p->lo - 0.12f) {
                    if (q->lo < p->lo) p->lo = q->lo;
                    if (q->hi > p->hi) p->hi = q->hi;
                    if (q->ylo < p->ylo) p->ylo = q->ylo;
                    if (q->yhi > p->yhi) p->yhi = q->yhi;
                    g_groups[b] = g_groups[--n];
                    merged = true;
                    b--;
                }
            }
    }
    for (int i = 0; i < n; i++) g_groups[i].side = hud_side(g_groups[i].lo, g_groups[i].hi, true);
    if (g_hud_views > 1)                                       /* split screen: right beside a group at its column's edge */
        for (int a = 0; a < n; a++) {
            HudRun* p = &g_groups[a];
            const int col = hud_col(p->lo, p->hi);
            if (!col || fabsf(p->side) != 0.5f || p->hi - p->lo > 0.25f) continue;
            for (int b = 0; b < n; b++) {
                const HudRun* q = &g_groups[b];
                if (hud_col(q->lo, q->hi) != col || fabsf(q->side) == 0.5f || q->ylo >= p->yhi || q->yhi <= p->ylo) continue;
                const float gap = p->lo > q->lo ? p->lo - q->hi : q->lo - p->hi;
                if (gap < 0.06f) { p->side = q->side; break; }
            }
        }
    g_ngroups = n;
    g_nruns = 0;
}
static float hud_run_shift(float lo, float hi, float ylo, float yhi, float edge) {
    if (g_hudlog < 0) { const char* e = getenv("SNC_HUDLOG"); g_hudlog = e ? atoi(e) : 0; }
    if (g_hudlog > 0) fprintf(stderr, "HUDRUN %.3f..%.3f y %.3f..%.3f%c", lo, hi, ylo, yhi, 10);
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_HUDRUNS"); on = !(e && e[0] == '0'); }
    if (!on && g_hud_views < 2) return hi <= -1.0f / 3 ? -edge : lo >= 1.0f / 3 ? edge : 0;
    if (g_nruns < 512) g_runs[g_nruns++] = (HudRun){lo, hi, ylo, yhi, 0};
    /* last frame's group holding the run's centre, the nearest in height within 0.3 (rows that slide in move) */
    float mid = 0.5f * (lo + hi), ymid = 0.5f * (ylo + yhi), bestd = 0.3f;
    float side = hud_side(lo, hi, true);
    for (int i = 0; i < g_ngroups; i++) {
        const HudRun* g = &g_groups[i];
        float d = ymid < g->ylo ? g->ylo - ymid : ymid > g->yhi ? ymid - g->yhi : 0;
        if (mid >= g->lo - 0.01f && mid <= g->hi + 0.01f && d < bestd) { bestd = d; side = g->side; }
    }
    if (g_hudlog > 0) fprintf(stderr, "HUDSIDE %.1f%c", side, 10);
    return edge * side;
}
/* LOADING SCREENS IN WIDESCREEN (user 2026-11-29: "client loading screen wrong in widescreen. No black bars on the
   left and right side but instead shows old 3d geometry"): a frame of only 2D whose picture covers the whole screen
   (the loading screens) is squeezed into the middle 4:3 and nothing drew the sides - the last 3D frame stayed there.
   Such a frame gets its sides cleared black as it is shown (copy_display) */
static bool g_frame_pic, g_frame_3d;
/* FAST LOADING UNPACED (user 2026-12-08: "Fast loading doesn't take advantage of unlocked framerate"): the level's
   loading screen ran paced to real time (and vsync) like any frame, so it took as long whatever the refresh rate.
   Now while a race level loads (quickrace_loading: the level is there, the player's racer is not yet), the last
   frame shown drew no 3D (a loading screen), Fast Loading is on (Options > Video) and no online session: no waits
   for real time and no vsync - the game runs as fast as the PC can until the racers are in (as the editor's Test
   loading, quickrace_fast: ~330% of full speed there) */
static volatile bool g_load_frame;                     /* (the last frame shown drew no 3D) */
static bool loading_fast(void) {
    bool settings_fast_loading(void), net_in_session(void); int quickrace_loading(void);
    return g_load_frame && settings_fast_loading() && !net_in_session() && quickrace_loading();
}
static void wide_2d(GfxVertex* v, u32 count, u32 prim) {
    {   float xl = v[0].pos[0], xh = xl, yl = v[0].pos[1], yh = yl;
        for (u32 i = 1; i < count; i++) { if (v[i].pos[0] < xl) xl = v[i].pos[0]; if (v[i].pos[0] > xh) xh = v[i].pos[0];
                                          if (v[i].pos[1] < yl) yl = v[i].pos[1]; if (v[i].pos[1] > yh) yh = v[i].pos[1]; }
        if (xl <= -0.97f && xh >= 0.97f && yh - yl >= 1.9f) g_frame_pic = true; }
    if (g_hudlog > 0 && g_hud_frame) {
        float a0 = v[0].pos[0], b0 = a0, c0 = v[0].pos[1], d0 = c0;
        for (u32 i = 1; i < count; i++) { if (v[i].pos[0] < a0) a0 = v[i].pos[0]; if (v[i].pos[0] > b0) b0 = v[i].pos[0];
                                          if (v[i].pos[1] < c0) c0 = v[i].pos[1]; if (v[i].pos[1] > d0) d0 = v[i].pos[1]; }
        fprintf(stderr, "HUDDRAW prim %u count %u x %.3f..%.3f y %.3f..%.3f%c", prim, count, a0, b0, c0, d0, 10);
    }
    float lo = v[0].pos[0], hi = lo;
    for (u32 i = 1; i < count; i++) { if (v[i].pos[0] < lo) lo = v[i].pos[0]; if (v[i].pos[0] > hi) hi = v[i].pos[0]; }
    if (hi <= -1.0f || lo >= 1.0f) return;                    /* parked off-screen: stays hidden */
    const float sq = 1.0f / g_wide, edge = 1.0f - sq;        /* left / right runs: x * sq -/+ edge */
    u32 piece = prim == 2 ? 6 : prim <= 1 ? 4 : count;
    if (g_hud_frame && !g_hud_panel) {
        u32 step = piece < count && count % piece == 0 ? piece : count;
        for (u32 p = 0; p < count && !g_hud_panel; p += step) {
            float a = v[p].pos[0], b = a, c = v[p].pos[1], d = c;
            for (u32 i = p + 1; i < p + step; i++) {
                if (v[i].pos[0] < a) a = v[i].pos[0]; if (v[i].pos[0] > b) b = v[i].pos[0];
                if (v[i].pos[1] < c) c = v[i].pos[1]; if (v[i].pos[1] > d) d = v[i].pos[1];
            }
            if (b - a >= 0.2f && d - c >= 0.8f) g_hud_panel = true;
        }
    }
    const bool hud = g_hud_frame && !g_hud_paused && !g_hud_panel;
    if (!hud || piece >= count || count % piece) {
        float shift = 0;
        if (hud) {
            float ylo = v[0].pos[1], yhi = ylo;
            for (u32 i = 1; i < count; i++) { if (v[i].pos[1] < ylo) ylo = v[i].pos[1]; if (v[i].pos[1] > yhi) yhi = v[i].pos[1]; }
            shift = hud_run_shift(lo, hi, ylo, yhi, edge);
        }
        for (u32 i = 0; i < count; i++) v[i].pos[0] = v[i].pos[0] * sq + shift;
        return;
    }
    u32 start = 0;
    float rlo = 0, rhi = 0, rylo = 0, ryhi = 0;
    for (u32 p = 0; p <= count; p += piece) {
        float plo = 0, phi = 0, pylo = 0, pyhi = 0;
        bool join = false;
        if (p < count) {
            plo = phi = v[p].pos[0]; pylo = pyhi = v[p].pos[1];
            for (u32 i = p + 1; i < p + piece; i++) {
                float x = v[i].pos[0], y = v[i].pos[1];
                if (x < plo) plo = x; if (x > phi) phi = x; if (y < pylo) pylo = y; if (y > pyhi) pyhi = y;
            }
            float h = pyhi - pylo;
            /* same line, close by: 1.5 x the piece's height, at most 0.12 (text keeps its strings; a tall icon - the
               item flying from the middle into its slot - no longer joins the slot's circle across 0.2) */
            float gap = 1.5f * h < 0.12f ? 1.5f * h : 0.12f;
            join = p > start && pylo < ryhi && pyhi > rylo && plo < rhi + gap + 0.02f && phi > rlo - gap - 0.02f;
            if (join && g_hud_views > 1 && hud_col(rlo, rhi) * hud_col(plo, phi) < 0 && (plo > rhi ? plo - rhi : rlo - phi) > 0.05f) join = false;
        }
        if (p > start && !join) {                             /* close the run [start, p) */
            float shift = hud_run_shift(rlo, rhi, rylo, ryhi, edge);
            for (u32 i = start; i < p; i++) v[i].pos[0] = v[i].pos[0] * sq + shift;
            start = p;
        }
        if (p == count) break;
        if (p == start) { rlo = plo; rhi = phi; rylo = pylo; ryhi = pyhi; }
        else { if (plo < rlo) rlo = plo; if (phi > rhi) rhi = phi; if (pylo < rylo) rylo = pylo; if (pyhi > ryhi) ryhi = pyhi; }
    }
}


/* ---- own full screen (views.c; PC_PORT_PLAN 7.7 (a)): the 2D pass's HUD of a split-screen game, for the player
   this PC shows. BP 0x7F markers say which view the stream draws (0 = outside the view loop: the 2D pass) and how
   many views there are. In the 2D pass every draw is cut into pieces (glyph / icon quads) and runs (pieces on one
   line close together, as wide_2d does); a run inside THIS player's split rectangle is moved to the whole screen
   (its position scaled, its size kept; a run as wide or high as the rectangle, e.g. a fade, is stretched along that
   axis), a run inside ANOTHER player's rectangle is dropped (parked off-screen), a run across rectangles (the
   portrait column, pause / result screens) stays. Clip coordinates, y up. SNC_VIEWHUD=0: the split HUD as it is. */
static u32 g_gl_view, g_gl_nviews;
extern volatile int g_view_local;
static u64 st_hud_moved, st_hud_dropped, st_hud_kept;
static void view_rect(u32 v, u32 n, float r[4]) {          /* x0, x1, y0, y1 */
    if (n == 2) { r[0] = v == 1 ? -1.0f : 0.0f; r[1] = r[0] + 1.0f; r[2] = -1.0f; r[3] = 1.0f; return; }
    u32 col = (v - 1) & 1, row = (v - 1) >> 1;
    r[0] = -1.0f + (float)col; r[1] = r[0] + 1.0f;
    r[3] = 1.0f - (float)row; r[2] = r[3] - 1.0f;
}
/* a run belongs to a rectangle that holds more than 55% of it (the top row's "Lap 1/3" sits ON the line between the
   rows: wholly-inside left it to every screen, and its separately drawn digit went elsewhere) */
static bool inside(const float b[4], const float r[4]) {
    float bw = b[1] - b[0], bh = b[3] - b[2];
    float ox = (b[1] < r[1] ? b[1] : r[1]) - (b[0] > r[0] ? b[0] : r[0]);
    float oy = (b[3] < r[3] ? b[3] : r[3]) - (b[2] > r[2] ? b[2] : r[2]);
    if (ox < 0 || oy < 0) return false;
    float fx = bw > 0.001f ? ox / bw : 1.0f, fy = bh > 0.001f ? oy / bh : 1.0f;
    return fx * fy >= 0.55f;           /* the top row's lap label lies ~60% in its rectangle; the shared portrait
                                          column exactly 50 / 50 across the middle (stays on every screen) */
}
static void run_place(GfxVertex* v, u32 from, u32 to, const float b[4]) {
    u32 n = g_gl_nviews;
    float lr[4];
    view_rect((u32)g_view_local, n, lr);
    if (inside(b, lr)) {
        /* anchored: a run in the left (right) half of the rectangle keeps its distance to the rectangle's left
           (right) edge, which becomes the screen's; one across the middle stays centred on it; the same up / down.
           So every piece of a widget moves by the same amount (the font draws some glyphs alone: scaled positions
           pulled "Score" apart) */
        float w = lr[1] - lr[0], h = lr[3] - lr[2];
        bool fx = b[1] - b[0] >= 0.9f * w, fy = b[3] - b[2] >= 0.9f * h;
        float mx = 0.5f * (lr[0] + lr[1]), my = 0.5f * (lr[2] + lr[3]);
        float dx = b[1] <= mx ? -1.0f - lr[0] : b[0] >= mx ? 1.0f - lr[1] : -mx;
        /* a constant inset for every run anchored up / down: the top row's lap label hangs ~0.03 over its
           rectangle's lower edge (at the screen's edge half of it was cut off), and a per-run push moved its
           separately drawn digit by another amount than the rest of the line */
        const float in = 0.04f;
        float dy = b[3] <= my ? -1.0f - lr[2] + in : b[2] >= my ? 1.0f - lr[3] - in : -my;
        /* and kept on the screen */
        const float m = 0.01f;
        if (b[0] + dx < -1.0f + m) dx = -1.0f + m - b[0];
        if (b[1] + dx > 1.0f - m) dx = 1.0f - m - b[1];
        if (b[2] + dy < -1.0f + m) dy = -1.0f + m - b[2];
        if (b[3] + dy > 1.0f - m) dy = 1.0f - m - b[3];
        for (u32 i = from; i < to; i++) {
            v[i].pos[0] = fx ? (v[i].pos[0] - lr[0]) / w * 2.0f - 1.0f : v[i].pos[0] + dx;
            v[i].pos[1] = fy ? (v[i].pos[1] - lr[2]) / h * 2.0f - 1.0f : v[i].pos[1] + dy;
        }
        st_hud_moved++;
        return;
    }
    for (u32 o = 1; o <= n; o++) {
        if ((int)o == g_view_local) continue;
        float r[4];
        view_rect(o, n, r);
        if (inside(b, r)) {
            for (u32 i = from; i < to; i++) v[i].pos[0] += 100.0f;    /* parked off-screen */
            st_hud_dropped++;
            return;
        }
    }
    {   /* the racers' portrait column: split screen draws it ON the middle line (x 320 of 640, portraits ~36 px);
           one player's screen has it at the left edge (single player: centre x 45, ~20 px lower) - each piece of
           it (ring, face) moves by the same amount, so a portrait stays whole */
        float cx = 0.5f * (b[0] + b[1]), w = b[1] - b[0], h = b[3] - b[2];
        if (cx > -0.03f && cx < 0.03f && w < 0.16f && h < 0.2f && b[2] > -0.65f && b[3] < 0.6f) {
            const float dx = 45.0f / 320.0f - 1.0f, dy = -20.0f / 240.0f;
            for (u32 i = from; i < to; i++) { v[i].pos[0] += dx; v[i].pos[1] += dy; }
            st_hud_moved++;
            return;
        }
    }
    st_hud_kept++;
}
static void view_2d(GfxVertex* v, u32 count, u32 prim) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_VIEWHUD"); on = !(e && e[0] == '0'); }
    if (!on || g_gl_nviews < 2 || g_gl_nviews > 4 || g_view_local < 1 || (u32)g_view_local > g_gl_nviews) return;
    /* paused (gx.c BP 0x7E: the race's frame function says so): the pause menu is drawn as the game draws it - its
       rows' pieces and letters lie in the split rectangles and were pulled apart */
    if (g_hud_paused) return;
    u32 piece = prim == 2 ? 6 : prim <= 1 ? 4 : count;
    if (piece >= count || count % piece) piece = count;
    u32 start = 0;
    float rb[4] = {0, 0, 0, 0};
    for (u32 p = 0; p <= count; p += piece) {
        float pb[4] = {0, 0, 0, 0};
        bool join = false;
        if (p < count) {
            pb[0] = pb[1] = v[p].pos[0]; pb[2] = pb[3] = v[p].pos[1];
            for (u32 i = p + 1; i < p + piece; i++) {
                float x = v[i].pos[0], y = v[i].pos[1];
                if (x < pb[0]) pb[0] = x; if (x > pb[1]) pb[1] = x; if (y < pb[2]) pb[2] = y; if (y > pb[3]) pb[3] = y;
            }
            float h = pb[3] - pb[2], gap = 1.5f * h < 0.12f ? 1.5f * h : 0.12f;
            join = p > start && pb[2] < rb[3] && pb[3] > rb[2] && pb[0] < rb[1] + gap + 0.02f && pb[1] > rb[0] - gap - 0.02f;
        }
        if (p > start && !join) { run_place(v, start, p, rb); start = p; }
        if (p == count) break;
        if (p == start) memcpy(rb, pb, sizeof rb);
        else { if (pb[0] < rb[0]) rb[0] = pb[0]; if (pb[1] > rb[1]) rb[1] = pb[1]; if (pb[2] < rb[2]) rb[2] = pb[2]; if (pb[3] > rb[3]) rb[3] = pb[3]; }
    }
}

/* GL triangle (line) indices for a GX primitive: quads, strips and fans become triangle lists */
static u32* gen_idx(u32* ix, u32 prim, u32 first, u32 count) {
    switch (prim) {
    case 0: case 1:
        for (u32 q = 0; q + 4 <= count; q += 4) {
            u32 v = first + q;
            *ix++ = v; *ix++ = v + 1; *ix++ = v + 2; *ix++ = v; *ix++ = v + 2; *ix++ = v + 3;
        }
        break;
    case 3:                                         /* strip: odd triangles swap their first two vertices (GL rule) */
        for (u32 i = 0; i + 2 < count; i++) {
            u32 v = first + i;
            if (i & 1) { *ix++ = v + 1; *ix++ = v; } else { *ix++ = v; *ix++ = v + 1; }
            *ix++ = v + 2;
        }
        break;
    case 4:
        for (u32 i = 0; i + 2 < count; i++) { *ix++ = first; *ix++ = first + i + 1; *ix++ = first + i + 2; }
        break;
    case 6:
        for (u32 i = 0; i + 1 < count; i++) { *ix++ = first + i; *ix++ = first + i + 1; }
        break;
    default:                                        /* triangles, lines, points */
        for (u32 i = 0; i < count; i++) *ix++ = first + i;
        break;
    }
    return ix;
}
static u32 idx_count(u32 prim, u32 count) {
    return prim <= 1 ? count / 4 * 6 : prim == 2 ? count : prim <= 4 ? (count >= 3 ? (count - 2) * 3 : 0)
         : prim == 5 ? count : prim == 6 ? (count >= 2 ? (count - 1) * 2 : 0) : count;
}

/* GPU skinning (skin.c): the next character's bone palette, 256 x RwMatrix floats, as uniform block 1 - in the
   ring (persistent mapping) or, without it, in a uniform buffer of its own */
void gfx_palette(const float* pal) {
    if (b_class >= 3 && b_ni) batch_flush();                   /* the batch drawn so far used the previous one */
    const u32 bytes = 256 * 16 * 4;
    if (g_ring) {
        u32 off = ring_alloc(bytes, 256);
        memcpy(g_ring_ptr + off, pal, bytes);
        memcpy(g_pal_last, pal, bytes);
        glBindBufferRange(GL_UNIFORM_BUFFER, 1, g_ring, (GLintptr)off, (GLsizeiptr)bytes);
    } else {
        if (!g_skin_ubo) glGenBuffers(1, &g_skin_ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, g_skin_ubo);
        glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)bytes, pal, GL_DYNAMIC_DRAW);
        memcpy(g_pal_last, pal, bytes);
        glBindBufferBase(GL_UNIFORM_BUFFER, 1, g_skin_ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
    }
}

/* ---- native models (nmodel.c): drawn with the current GX state (TEV program, blend, z, cull, lights, fog), the
   current skinning palette (uniform block 1) and the XF snapshot; per material the pack's texture replaces texture
   map 0; vertex colours white, matrix indices from CP 0x30 / 0x40 as constant attributes ---- */
static void xfu_bind_current(void) {
    xfu_refresh();
    if (g_ring) {
        if (g_xh_seg != g_ring_segcount || g_xc_seg != g_ring_segcount) {
            u32 off = ring_alloc(XFU_CHUNK, 256);                    /* (room for both: a new segment needs both) */
            xfu_ring(off);
        }
    } else xfu_ubo();
}
static u32 png_texture(const char* path) {
    SDL_Surface* sf = SDL_LoadPNG(path);
    if (!sf) { fprintf(stderr, "model packs: %s: %s%c", path, SDL_GetError(), 10); return 0; }
    SDL_Surface* r = SDL_ConvertSurface(sf, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(sf);
    if (!r) return 0;
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    u8* px = (u8*)malloc((size_t)r->w * r->h * 4);
    for (int y = 0; y < r->h; y++) memcpy(px + (size_t)y * r->w * 4, (u8*)r->pixels + (size_t)y * r->pitch, (size_t)r->w * 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, r->w, r->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    free(px);
    int w0 = r->w, h0 = r->h;
    SDL_DestroySurface(r);
    /* mip levels: <name>.mip1.png, .mip2.png ... next to it (the game's own, from the model dump), else generated;
       used only when the game's sampler asks for mip levels */
    size_t pl = strlen(path);
    int lv = 0;
    while (pl > 4 && lv < 12) {
        char mp[700];
        snprintf(mp, sizeof mp, "%.*s.mip%d.png", (int)(pl - 4), path, lv + 1);
        SDL_Surface* ms = SDL_LoadPNG(mp);
        if (!ms) break;
        SDL_Surface* mr = SDL_ConvertSurface(ms, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(ms);
        int ew = w0 >> (lv + 1) ? w0 >> (lv + 1) : 1, eh = h0 >> (lv + 1) ? h0 >> (lv + 1) : 1;
        if (!mr || mr->w != ew || mr->h != eh) { if (mr) SDL_DestroySurface(mr); break; }
        u8* mpx = (u8*)malloc((size_t)ew * eh * 4);
        for (int y = 0; y < eh; y++) memcpy(mpx + (size_t)y * ew * 4, (u8*)mr->pixels + (size_t)y * mr->pitch, (size_t)ew * 4);
        glTexImage2D(GL_TEXTURE_2D, lv + 1, GL_RGBA8, ew, eh, 0, GL_RGBA, GL_UNSIGNED_BYTE, mpx);
        free(mpx);
        SDL_DestroySurface(mr);
        lv++;
    }
    if (lv) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, lv);
    else glGenerateMipmap(GL_TEXTURE_2D);
    g_tex_params[t & 0xFFFF] = 0;                     /* the sampler settings follow the game's (gfx_draw_nmodel) */
    return t;
}
/* id: model | 1 << 31 rigid (else skinned with the palette) | 1 << 30 the game's draw has normals */
/* (R21, Project DIVA's look: "cast sharp-edged shadows" - her fringe on her face) her own shadow map: the skinned model
   drawn from her brightest light (colour channel 0's lights) into a 2048 x 2048 depth texture (orthographic, round the
   box of her bones in view space), sampled by her materials (gen_fragment nmap, g_sh) for that light. The shadow
   program is the GPU vertex stage (skinning, folds, ripple ...) with gl_Position from u_shm. Sets g_sh_info. */
#define SH_RES 2048
static void nm_shadow_pass(NModel* m, u32 pn) {
    g_sh_info[0] = 0.0f; g_sh_info[1] = -1.0f;
    if (!m->nv) return;
    u32 ctl = gx_xf[0x100E], mask = ((ctl >> 2) & 15) | (((ctl >> 11) & 15) << 4);
    if (!(ctl & 2)) return;
    int best = -1; float bl = 0.0f;
    for (int i = 0; i < 8; i++) if (mask & (1u << i)) {
        u32 c = gx_xf[0x600 + 16 * i + 3];
        float l = 0.299f * (float)(c >> 24) + 0.587f * (float)((c >> 16) & 255) + 0.114f * (float)((c >> 8) & 255);
        if (l > bl) { bl = l; best = i; }
    }
    if (best < 0) return;
    g_sh_info[1] = (float)best;                                /* (the key light needs it with the shadows off too) */
    if (g_look_x[12] <= 0.0f) return;
    /* the bones her vertices use (once per model) */
    static const NModel* cm[8]; static u8 used[8][32]; static int ncm, nused[8];
    int ci = -1;
    for (int i = 0; i < ncm; i++) if (cm[i] == m) ci = i;
    if (ci < 0) {
        ci = ncm < 8 ? ncm++ : 7; cm[ci] = m; memset(used[ci], 0, 32);
        for (u32 v = 0; v < m->nv; v++) for (int k = 0; k < 4; k++)
            if (m->v[v].weights[k]) used[ci][m->v[v].joints[k] >> 3] |= (u8)(1u << (m->v[v].joints[k] & 7));
        nused[ci] = 0;
        for (int b = 0; b < 256; b++) if (used[ci][b >> 3] & (1u << (b & 7))) nused[ci]++;
    }
    if (nused[ci] < 4) return;                                 /* (her board: one bone - no shadows of its own) */
    float M[3][4], lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (int r = 0; r < 3; r++) memcpy(M[r], &gx_xf[((pn + (u32)r) * 4) & 0xFF], 16);
    for (int b = 0; b < 246; b++) if (used[ci][b >> 3] & (1u << (b & 7))) {
        const float* t = &g_pal_last[(b * 4 + 3) * 4];
        for (int r = 0; r < 3; r++) {
            float v = M[r][0] * t[0] + M[r][1] * t[1] + M[r][2] * t[2] + M[r][3];
            if (v < lo[r]) lo[r] = v;
            if (v > hi[r]) hi[r] = v;
        }
    }
    if (lo[0] > hi[0]) return;
    float c[3], rad = 0.0f;
    for (int r = 0; r < 3; r++) { c[r] = 0.5f * (lo[r] + hi[r]); rad += (hi[r] - lo[r]) * (hi[r] - lo[r]); }
    rad = 0.5f * sqrtf(rad) * 1.3f + 0.05f;                  /* (hair and skin reach past the bones) */
    float lp[3], Z[3], X[3], Y[3], up[3] = {0.0f, 1.0f, 0.0f};
    memcpy(lp, &gx_xf[0x600 + 16 * best + 10], 12);
    for (int r = 0; r < 3; r++) Z[r] = lp[r] - c[r];
    float zl = sqrtf(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);
    if (zl < 1e-6f) return;
    for (int r = 0; r < 3; r++) Z[r] /= zl;
    if (g_look_x[22] > 0.0f) {                                 /* (key light from above: as the shader's kd) */
        float K[3] = {0.6f * g_look_x[23], 0.8f, 0.55f}, kl = sqrtf(K[0] * K[0] + K[1] * K[1] + K[2] * K[2]), t = g_look_x[22] > 1.0f ? 1.0f : g_look_x[22];
        for (int r = 0; r < 3; r++) Z[r] = Z[r] * (1.0f - t) + K[r] / kl * t;
        zl = sqrtf(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);
        for (int r = 0; r < 3; r++) Z[r] /= zl;
    }
    if (fabsf(Z[1]) > 0.95f) { up[0] = 1.0f; up[1] = 0.0f; }
    X[0] = up[1] * Z[2] - up[2] * Z[1]; X[1] = up[2] * Z[0] - up[0] * Z[2]; X[2] = up[0] * Z[1] - up[1] * Z[0];
    float xl = sqrtf(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
    for (int r = 0; r < 3; r++) X[r] /= xl;
    Y[0] = Z[1] * X[2] - Z[2] * X[1]; Y[1] = Z[2] * X[0] - Z[0] * X[2]; Y[2] = Z[0] * X[1] - Z[1] * X[0];
    float ir = 1.0f / rad;                                     /* column-major: clip = (X, Y, -Z) . (p - c) / rad */
    for (int k = 0; k < 3; k++) { g_shm[k * 4 + 0] = X[k] * ir; g_shm[k * 4 + 1] = Y[k] * ir; g_shm[k * 4 + 2] = -Z[k] * ir; g_shm[k * 4 + 3] = 0.0f; }
    g_shm[12] = -(X[0] * c[0] + X[1] * c[1] + X[2] * c[2]) * ir;
    g_shm[13] = -(Y[0] * c[0] + Y[1] * c[1] + Y[2] * c[2]) * ir;
    g_shm[14] = (Z[0] * c[0] + Z[1] * c[1] + Z[2] * c[2]) * ir;
    g_shm[15] = 1.0f;
    {   static int log = -1; static u64 n;                     /* SNC_SHLOG=1 (tests) */
        if (log < 0) log = getenv("SNC_SHLOG") != NULL;
        if (log && (n++ % 240) < 2)
        {   int nu = 0, fb = -1; for (int bb = 0; bb < 246; bb++) if (used[ci][bb >> 3] & (1u << (bb & 7))) { nu++; if (fb < 0) fb = bb; }
            const float* t0 = &g_pal_last[(fb * 4 + 3) * 4];
            fprintf(stderr, "shadow: light %d (%.0f) dir %.2f %.2f %.2f, centre %.2f %.2f %.2f radius %.3f; %d bones, first %d at %.3f %.3f %.3f; pn %u%c", best, bl, Z[0], Z[1], Z[2],
                    c[0], c[1], c[2], rad, nu, fb, t0[0], t0[1], t0[2], pn, 10); }
    }
    if (!g_sh_prog) {                                          /* the vertex stage with the shadow map's position */
        const char* a = strstr(VS_GPU_SRC, "  gl_Position = vec4(cx, -cy, zgl, cw);\n");
        const char* v0 = strstr(VS_GPU_SRC, "\n") + 1;
        if (!a) return;
        size_t n = strlen(VS_GPU_SRC) + 256;
        char* src = (char*)malloc(n);
        snprintf(src, n, "#version 330 core\nuniform mat4 u_shm;\n%.*sgl_Position = u_shm * vec4(vp, 1.0);\n%s",
                 (int)(a - v0), v0, a + strlen("  gl_Position = vec4(cx, -cy, zgl, cw);\n"));
        GLuint vs = compile(GL_VERTEX_SHADER, src), fs = compile(GL_FRAGMENT_SHADER, "#version 330 core\nvoid main() { }\n");
        free(src);
        GLuint g = glCreateProgram();
        glAttachShader(g, vs); glAttachShader(g, fs); glLinkProgram(g);
        GLint ok = 0; glGetProgramiv(g, GL_LINK_STATUS, &ok);
        if (!ok) { char lg[2048]; glGetProgramInfoLog(g, sizeof lg, NULL, lg); fprintf(stderr, "[gfx] link (shadow): %s", lg); g_look_x[12] = 0.0f; return; }
        GLuint bi = glGetUniformBlockIndex(g, "XFH"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 0);
        bi = glGetUniformBlockIndex(g, "XFC"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 2);
        bi = glGetUniformBlockIndex(g, "SKIN"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(g, bi, 1);
        g_sh_um = glGetUniformLocation(g, "u_shm");
        g_sh_prog = g;
        glGenTextures(1, &g_sh_tex);
        glActiveTexture(GL_TEXTURE0 + 9);
        glBindTexture(GL_TEXTURE_2D, g_sh_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SH_RES, SH_RES, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT_T, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        g_tex_params[g_sh_tex & 0xFFFF] = 0xFFFFFFFFu;
        GLint prev = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
        glGenFramebuffers(1, &g_sh_fb);
        glBindFramebuffer(GL_FRAMEBUFFER, g_sh_fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_sh_tex, 0);
        glDrawBuffer(0); glReadBuffer(0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[gfx] shadow map: framebuffer incomplete\n"); g_look_x[12] = 0.0f; }
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
        st_invalidate();
        if (g_look_x[12] <= 0.0f) return;
    }
    GLint prev = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer(GL_FRAMEBUFFER, g_sh_fb);
    glViewport(0, 0, SH_RES, SH_RES);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_COLOR_LOGIC_OP);   /* (stencil: the map has none) */
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(1); glColorMask(0, 0, 0, 0);
    glClearDepth(1.0); glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(0x8037 /* GL_POLYGON_OFFSET_FILL */); glPolygonOffset(1.5f, 2.0f);
    glUseProgram(g_sh_prog);
    glUniformMatrix4fv(g_sh_um, 1, 0, g_shm);
    glBindVertexArray(m->vao);
    for (u32 i = 0; i < m->nm; i++) {
        const NModelMat* mt = &m->mat[i];
        if (!mt->count || (mt->alpha & 3) == 3) continue;      /* (blended materials cast none) */
        if (strstr(mt->texture, "_eye_") || strstr(mt->texture, "_Eye_")) continue;   /* (the eyes sit inside her head) */
        glDrawElementsBaseVertex(GL_TRIANGLES, (GLsizei)mt->count, GL_UNSIGNED_INT, (const void*)(uintptr_t)((size_t)mt->first * 4), 0);
    }
    glDisable(0x8037);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    glColorMask(1, 1, 1, 1);
    st_invalidate();
    glActiveTexture(GL_TEXTURE0 + 9);
    glBindTexture(GL_TEXTURE_2D, g_sh_tex);
    g_sh_info[0] = 1.0f; g_sh_info[1] = (float)best; g_sh_info[2] = g_look_x[12]; g_sh_info[3] = 2.0f * rad / (float)SH_RES;
}

void gfx_draw_nmodel(u32 id, u32 ma, u32 mb, u32 slot) {
    u32 rigid = id >> 31, nrm = (id >> 30) & 1;
    id &= 0x3FFFFFFFu;
    NModel* m = nmodel_get((int)id);
    if (!m || !g_gfx_gpuvtx) return;
    batch_flush();
    g_vs_ix = (ma & 0x3FFFFFFFu); g_vs_skin = rigid ? 0 : 2;                                 /* (a skinned one needs the general program, VS_GPU_SRC) */
    if (!m->vao) {
        glGenVertexArrays(1, &m->vao);
        glBindVertexArray(m->vao);
        glGenBuffers(1, &m->vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)m->nv * sizeof(NModelVertex)), m->v, GL_STATIC_DRAW);
        glGenBuffers(1, &m->ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)m->ni * 4), m->idx, GL_STATIC_DRAW);
        GLsizei st = sizeof(NModelVertex);
        glVertexAttribPointer(0, 3, GL_FLOAT, 0, st, (void*)offsetof(NModelVertex, pos));
        glVertexAttribPointer(1, 3, GL_FLOAT, 0, st, (void*)offsetof(NModelVertex, nrm));
        glVertexAttribPointer(2, 2, GL_FLOAT, 0, st, (void*)offsetof(NModelVertex, uv));
        glVertexAttribIPointer(11, 4, GL_UNSIGNED_BYTE, st, (void*)offsetof(NModelVertex, joints));
        glVertexAttribIPointer(12, 4, GL_UNSIGNED_BYTE, st, (void*)offsetof(NModelVertex, weights));
        glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, 1, st, (void*)offsetof(NModelVertex, col));
        glVertexAttribPointer(13, 4, GL_FLOAT, 0, st, (void*)offsetof(NModelVertex, tan));
        glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
        glEnableVertexAttribArray(6); glEnableVertexAttribArray(11); glEnableVertexAttribArray(12);
        glEnableVertexAttribArray(13);
        if (m->fold) {                                           /* 'FLD1' fold layers: attributes 14 / 15 */
            glGenBuffers(1, &m->fvbo);
            glBindBuffer(GL_ARRAY_BUFFER, m->fvbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)m->nv * 32), m->fold, GL_STATIC_DRAW);
            glVertexAttribPointer(14, 4, GL_FLOAT, 0, 32, (void*)0);
            glVertexAttribPointer(15, 4, GL_FLOAT, 0, 32, (void*)16);
            glEnableVertexAttribArray(14); glEnableVertexAttribArray(15);
        }
        for (u32 i = 0; i < m->nm; i++) {
            char path[640];
            if (!strcmp(m->mat[i].texture, "@hatpal")) {          /* (hats.c: its palette, made here) */
                static GLuint pal;
                if (!pal) {
                    u8 px[16 * 16 * 4]; void hats_palette_rgba(u8*); hats_palette_rgba(px);
                    glGenTextures(1, &pal);
                    glBindTexture(GL_TEXTURE_2D, pal);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                    g_tex_params[pal & 0xFFFF] = 0xFFFFFFFFu;
                }
                m->mat[i].gltex = pal;
                continue;
            }
            if (m->mat[i].texture[0]) {
                snprintf(path, sizeof path, "%s/%s", m->dir, m->mat[i].texture);
                m->mat[i].gltex = png_texture(path);
            }
            if (m->mat[i].normal[0]) {                         /* a normal map: trilinear, repeating */
                snprintf(path, sizeof path, "%s/%s", m->dir, m->mat[i].normal);
                m->mat[i].gltexn = png_texture(path);
                if (m->mat[i].gltexn) {
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
                    if (g_aniso > 1.0f) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, g_aniso);
                    g_tex_params[m->mat[i].gltexn & 0xFFFF] = 0xFFFFFFFFu;     /* its own sampler settings */
                }
            }
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        st_invalidate();
        glBindVertexArray(g_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        st_invalidate();
    }
    {   /* SNC_NMLOG=1 (tests): the lighting state the native model is drawn with, now and then */
        static int log = -1; static u64 n;
        if (log < 0) log = getenv("SNC_NMLOG") != NULL;
        if (log && (n++ % 240) == 0) {
            fprintf(stderr, "nmlog: chans %u ctrl0 %06X/%06X ctrl1 %06X/%06X amb %08X/%08X mat %08X/%08X%c", gx_xf[0x1009] & 3,
                    gx_xf[0x100E], gx_xf[0x1010], gx_xf[0x100F], gx_xf[0x1011], gx_xf[0x100A], gx_xf[0x100B], gx_xf[0x100C],
                    gx_xf[0x100D], 10);
            for (u32 i = 0; i < 8; i++) {
                u32 L = 0x600 + 16 * i; float f[16]; memcpy(f, &gx_xf[L], 64);
                fprintf(stderr, "nmlog:   light %u col %08X pos %.2f %.2f %.2f dir %.2f %.2f %.2f att %.3g %.3g %.3g / %.3g %.3g %.3g%c", i,
                        gx_xf[L + 3], f[10], f[11], f[12], f[13], f[14], f[15], f[4], f[5], f[6], f[7], f[8], f[9], 10);
            }
            fprintf(stderr, "nmlog:   TEV stages %u, tev0 c %06X a %06X, konst %06X%c", ((gx_bp[0x00] >> 10) & 15) + 1, gx_bp[0xC0],
                    gx_bp[0xC1], gx_bp[0xF6], 10);
        }
    }
    setup_state(true, true);
    xfu_bind_current();
    glBindVertexArray(m->vao);
    if (m->vdirty && m->vbo) {                                 /* (hats.c: tuned live - its vertices again) */
        GLint prev = 0; glGetIntegerv(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &prev);
        glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)m->nv * sizeof(NModelVertex)), m->v);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev);
        m->vdirty = 0;
    }
    if (m->fvbo && m->fold && m->fold_hi > m->fold_lo) {    /* (R18: her face changed - upload that range again) */
        GLint prev = 0; glGetIntegerv(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &prev);   /* (the batch renderer streams into the
                                                                    buffer left bound: restore it) */
        glBindBuffer(GL_ARRAY_BUFFER, m->fvbo);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)m->fold_lo * 32), (GLsizeiptr)((size_t)(m->fold_hi - m->fold_lo) * 32),
                        m->fold + 8 * (size_t)m->fold_lo);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev);
        m->fold_lo = m->fold_hi = 0;
    }
    glVertexAttrib4f(3, 0, 0, 0, 1); glVertexAttrib4f(4, 0, 0, 0, 1); glVertexAttrib4f(5, 0, 0, 0, 1);
    glVertexAttrib4f(7, 1, 1, 1, 1);                           /* colour 0 from the model, colour 1 white */
    glVertexAttribI4ui(8, ma & 63, (ma >> 6) & 63, (ma >> 12) & 63, (ma >> 18) & 63);
    glVertexAttribI4ui(9, (ma >> 24) & 63, mb & 63, (mb >> 6) & 63, (mb >> 12) & 63);
    glVertexAttribI4ui(10, (mb >> 18) & 63, nrm | (rigid ? 0u : 2u), 0, 0);   /* bit 0 normals, bit 1 skinned */
    g_sh_info[0] = 0.0f; g_sh_info[1] = -1.0f;
    if (!rigid && m->look[0] > 0.5f && !g_look_bypass) {    /* (R21) her cast shadows: the shadow map first */
        nm_shadow_pass(m, ma & 63);
        if (g_sh_info[0] > 0.5f) { setup_state(true, true); xfu_bind_current(); glBindVertexArray(m->vao); }
    }
    u32 map0 = gx_bp[0x28] & 7;                                /* the texture map TEV stage 0 samples */
    bool nm_on = false;
    {   /* the model's look (u_look0 / 1, see nm_look): its pack's settings.lighting (nmodel.c), else off;
           SNC_NMLOOK=keep,floor,rim,edge,soft,gain overrides it for every model (tests) */
        static int init;
        static float env[16];
        if (!init) {
            init = 1;
            const char* e = getenv("SNC_NMLOOK");
            float v[NMODEL_LOOK_N];
            memcpy(v, NMODEL_LOOK_DEF, sizeof v);
            if (e && *e) {                                     /* (up to all 15, in NMODEL_LOOK_KEYS order) */
                for (int k = 0; k < NMODEL_LOOK_N && *e; k++) {
                    char* end;
                    float f = strtof(e, &end);
                    if (end == e) break;
                    v[k] = f;
                    e = *end == ',' ? end + 1 : end;
                }
                env[0] = 1;
                for (int k = 0; k < NMODEL_LOOK_N; k++) env[1 + k] = v[k];
            }
        }
        const float* src = env[0] > 0.5f ? env : m->look;
        if (src[0] > 0.5f && !g_look_bypass) memcpy(g_look, src, sizeof g_look);
        else g_look[0] = 0;
    }
    static GLuint flat_n;                                      /* a flat normal map: per-pixel lighting without one */
    if (g_look[0] > 0.5f && !flat_n) {
        static const u8 px[4] = {128, 128, 255, 255};
        glGenTextures(1, &flat_n);
        glBindTexture(GL_TEXTURE_2D, flat_n);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        g_tex_params[flat_n & 0xFFFF] = 0xFFFFFFFFu;
        glBindTexture(GL_TEXTURE_2D, 0);
        st_invalidate();
    }
    for (u32 i = 0; i < m->nm; i++) {
        const NModelMat* mt = &m->mat[i];
        if (!mt->count || (slot != 0xFFFFFFFFu && mt->slot != slot)) continue;
        bool want = mt->gltexn != 0 || g_look[0] > 0.5f;
        if (want != nm_on) {                                   /* per-pixel lighting program for a normal map */
            g_nmap_state = want;
            setup_state(true, true);
            g_nmap_state = false;
            nm_on = want;
            glBindVertexArray(m->vao);
        }
        if (want) {
            glActiveTexture(GL_TEXTURE0 + 8);
            glBindTexture(GL_TEXTURE_2D, mt->gltexn ? mt->gltexn : flat_n);
            S.unit = (GLenum)-1;
            /* (R20) the hair sheen only on hair materials: u_look6.w per material */
            g_look_mat = (strstr(mt->texture, "hair") || strstr(mt->texture, "Hair")) ? 1.0f : strstr(mt->texture, "_eye_") ? 2.0f
                       : strstr(mt->texture, "_Eye_") ? 3.0f : 0.0f;   /* (3: her second outfit's eye, its v up the eye) */
            Prog* pp = program(true);
            if (pp && pp->nu_lmat >= 0) { float lm[4] = {g_look_mat, g_sh_info[1], g_sh_info[0] > 0.5f ? g_sh_info[2] : 0.0f, g_sh_info[3]};
                                          glUniform4fv(pp->nu_lmat, 1, lm); }
            g_nflip[0] = (mt->alpha & 0x200) ? 1.0f : 0.0f;                                  /* (.y: her blush on face skin) */
            g_nflip[1] = (strstr(mt->texture, "mik_skin_bc") || strstr(mt->texture, "Head_L_Bc")) ? blush_now() : 0.0f;
            if (pp && pp->nu_nflip >= 0) glUniform4fv(pp->nu_nflip, 1, g_nflip);
        }
        if (mt->alpha & 3) {                                   /* SNM4: the material's own alpha / cull state */
            static u32 save[4]; static bool saved;
            if (!saved) { save[0] = gx_bp[0x41]; save[1] = gx_bp[0xF3]; save[2] = gx_bp[0x40]; save[3] = gx_bp[0x00]; saved = true; }
            u32 md = mt->alpha & 3, ref = (mt->alpha >> 16) & 0xFF;
            gx_bp[0x41] = md == 3 ? (save[0] & ~0x7E1u) | 0x1u | (4u << 8) | (5u << 5) | 0x8u : (save[0] & ~0x1u) | 0x8u;
            gx_bp[0xF3] = md == 2 ? ref | (6u << 16) | (7u << 19) : (7u << 16) | (7u << 19);   /* >= ref, or always */
            gx_bp[0x40] = md == 3 ? (save[2] & ~0x10u) : (save[2] | 0x10u);                    /* blend: no z writes */
            gx_bp[0x00] = (mt->alpha & 0x100) ? (save[3] & ~(3u << 14)) : save[3];             /* two-sided */
            g_nmap_state = nm_on;                                /* (keep the per-pixel program: without this a material
                                                                    with its own alpha state lost its normal map / look) */
            setup_state(true, true);
            g_nmap_state = false;
            gx_bp[0x41] = save[0]; gx_bp[0xF3] = save[1]; gx_bp[0x40] = save[2]; gx_bp[0x00] = save[3];
            saved = false;
            glBindVertexArray(m->vao);
        }
        if (mt->gltex) {
            c_unit(map0); c_bind(mt->gltex); tex_sampler(mt->gltex, gfx_texreg((int)map0, 0));
            u32 mode1 = gfx_texreg((int)map0, 1);                /* the game's LOD range (a texture with max LOD 0 */
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, (float)(mode1 & 0xFF) / 16.0f);   /* uses level 0 only) */
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, (float)((mode1 >> 8) & 0xFF) / 16.0f);
        }
        glDrawElementsBaseVertex(GL_TRIANGLES, (GLsizei)mt->count, GL_UNSIGNED_INT, (const void*)(uintptr_t)((size_t)mt->first * 4), 0);
        st_tris += mt->count / 3;
    }
    memset(g_nflip, 0, sizeof g_nflip);                        /* (no blush / flip left for the next model) */
    glBindVertexArray(g_vao);
    st_batches++;
    g_gfx_dirty = true;                                        /* textures / program state for the next draws */
}

/* GPU vertex stage: an XF word is about to change; a GPU batch drawn so far still needs the old value */
void gfx_xf_changing(u32 addr) {
    if (!g_gfx_gpuvtx) return;
    if (addr == 0xFFFFFFFFu) {                                /* all of them (after a savestate load) */
        if (b_class >= 3 && b_ni) batch_flush();
        g_xh_lo = 0; g_xh_hi = XFH_WORDS; g_xc_lo = 0; g_xc_hi = XFC_WORDS; g_vs_stale = true;
        return;
    }
    u32 w = addr < 0x680 ? addr : addr >= 0x1000 && addr < 0x1060 ? addr - 0x1000 + 0x680 : 0xFFFFFFFFu;
    if (w == 0xFFFFFFFFu) return;
    u32 hi = w < 0x100 ? w : w >= 0x400 && w < 0x460 ? w - 0x300 : w >= 0x680 ? w - 0x680 + 0x160 : 0xFFFFFFFFu;   /* hot */
    u32 ci = w >= 0x500 && w < 0x680 ? w - 0x500 : 0xFFFFFFFFu;                                                  /* cold */
    if (hi == 0xFFFFFFFFu && ci == 0xFFFFFFFFu) return;      /* 0x100-0x3FF, 0x460-0x4FF: not read by the shader */
    if (b_class >= 3 && b_ni) batch_flush();
    if (addr >= 0x500 && addr < 0x600 ? true : addr >= 0x1009 && addr < 0x1058 && (addr < 0x1013 || addr >= 0x103F || addr == 0x1026))
        g_vs_stale = true;                                    /* what vs_key and coords_flat read: another program, maybe */
    if (hi != 0xFFFFFFFFu) { if (hi < g_xh_lo) g_xh_lo = hi; if (hi + 1 > g_xh_hi) g_xh_hi = hi + 1; }
    else { if (ci < g_xc_lo) g_xc_lo = ci; if (ci + 1 > g_xc_hi) g_xc_hi = ci + 1; }
}

/* ---- mesh cache, GL side: static meshes (gfx_queue.c defines them from replayed display lists). One vertex
   buffer and one index buffer (persistently mapped where glBufferStorage exists, as the ring), filled in order;
   the decode side resets everything before they overflow. A mesh is drawn at once with the state of the moment
   (program, textures, the XF snapshot) - draws before it in the stream are flushed first, so the order is the
   stream's. ---- */
typedef struct { u32 vbase, ifirst, icount, skin, ix; } GLMesh;
static GLMesh* g_glmesh;
static u32 g_glmesh_cap;
static GLuint g_mesh_vao, g_mesh_vbo, g_mesh_ibo;
static u8* g_mesh_vptr;
static u8* g_mesh_iptr;
static u32 g_mesh_vn, g_mesh_in;
static u32 raw_skin(const GfxRawVertex* v, u32 n) {        /* does any of them use bones (gfx_vtx.c) */
    for (u32 i = 0; i < n; i++) if (v[i].midx[9] & 2) return 1;
    return 0;
}
static u32 raw_ix(const GfxRawVertex* v, u32 n) {          /* g_vs_ix of these vertices */
    for (u32 i = 1; i < n; i++) if (memcmp(v[i].midx, v[0].midx, 5)) return ~0u;
    return v[0].midx[0] | (u32)v[0].midx[1] << 6 | (u32)v[0].midx[2] << 12 | (u32)v[0].midx[3] << 18 | (u32)v[0].midx[4] << 24;
}
u32 gfx_idx_count(u32 prim, u32 count) { return idx_count(prim, count); }
void gfx_mesh_reset(void) {
    if (g_mesh_vao) glFinish();                               /* draws of the old meshes are done before reuse */
    g_mesh_vn = g_mesh_in = 0;
    if (g_glmesh) memset(g_glmesh, 0, g_glmesh_cap * sizeof *g_glmesh);
}
void gfx_mesh_define(u32 id, const u32* draws, u32 ndraws, const GfxRawVertex* vtx, u32 nv) {
    if (!g_gfx_on || !g_gfx_gpuvtx) return;
    if (!g_mesh_vao) {
        const GLsizeiptr vb = (GLsizeiptr)GFX_MESH_VERTS * (GLsizeiptr)sizeof(GfxRawVertex), ib = (GLsizeiptr)GFX_MESH_IDX * 4;
        glGenVertexArrays(1, &g_mesh_vao);
        glBindVertexArray(g_mesh_vao);
        glGenBuffers(1, &g_mesh_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, g_mesh_vbo);
        glGenBuffers(1, &g_mesh_ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_mesh_ibo);
        if (p_glBufferStorage) {
            const GLbitfield fl = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
            p_glBufferStorage(GL_ARRAY_BUFFER, vb, NULL, fl);
            g_mesh_vptr = (u8*)glMapBufferRange(GL_ARRAY_BUFFER, 0, vb, fl);
            p_glBufferStorage(GL_ELEMENT_ARRAY_BUFFER, ib, NULL, fl);
            g_mesh_iptr = (u8*)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, ib, fl);
        }
        if (!g_mesh_vptr || !g_mesh_iptr) {                    /* no persistent mapping: plain uploads */
            g_mesh_vptr = g_mesh_iptr = NULL;
            glBufferData(GL_ARRAY_BUFFER, vb, NULL, GL_STATIC_DRAW);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, ib, NULL, GL_STATIC_DRAW);
        }
        GLsizei rs = sizeof(GfxRawVertex);
        glVertexAttribPointer(0, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, pos));
        glVertexAttribPointer(1, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, nrm));
        for (int i = 0; i < 4; i++)
            glVertexAttribPointer((GLuint)(2 + i), 4, GL_FLOAT, 0, rs, (void*)(offsetof(GfxRawVertex, tex) + (size_t)i * 16));
        glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, 1, rs, (void*)offsetof(GfxRawVertex, col[0]));
        glVertexAttribPointer(7, 4, GL_UNSIGNED_BYTE, 1, rs, (void*)offsetof(GfxRawVertex, col[1]));
        for (int i = 0; i < 3; i++)
            glVertexAttribIPointer((GLuint)(8 + i), 4, GL_UNSIGNED_BYTE, rs, (void*)(offsetof(GfxRawVertex, midx) + (size_t)i * 4));
        glVertexAttribIPointer(11, 4, GL_UNSIGNED_BYTE, rs, (void*)offsetof(GfxRawVertex, bones));
        glVertexAttribIPointer(12, 4, GL_UNSIGNED_BYTE, rs, (void*)offsetof(GfxRawVertex, weights));
        for (int i = 0; i < 13; i++) glEnableVertexAttribArray((GLuint)i);
        glBindVertexArray(g_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    }
    u32 ni = 0;
    for (u32 d = 0; d < ndraws; d++) ni += idx_count((draws[2 * d] >> 3) & 7, draws[2 * d + 1]);
    if (!nv || !ni || g_mesh_vn + nv > GFX_MESH_VERTS || g_mesh_in + ni > GFX_MESH_IDX) return;   /* (the decode side resets first) */
    static u32* tmp;
    static u32 tmp_cap;
    if (ni > tmp_cap) { tmp_cap = ni * 2; tmp = (u32*)realloc(tmp, tmp_cap * sizeof(u32)); }
    u32* ix = tmp;
    u32 first = 0;
    for (u32 d = 0; d < ndraws; d++) {                         /* indices relative to the mesh's first vertex */
        ix = gen_idx(ix, (draws[2 * d] >> 3) & 7, first, draws[2 * d + 1]);
        first += draws[2 * d + 1];
    }
    ni = (u32)(ix - tmp);
    if (g_mesh_vptr) {
        memcpy(g_mesh_vptr + (size_t)g_mesh_vn * sizeof(GfxRawVertex), vtx, (size_t)nv * sizeof(GfxRawVertex));
        memcpy(g_mesh_iptr + (size_t)g_mesh_in * 4, tmp, (size_t)ni * 4);
    } else {
        glBindVertexArray(g_mesh_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_mesh_vbo);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)g_mesh_vn * sizeof(GfxRawVertex)), (GLsizeiptr)((size_t)nv * sizeof(GfxRawVertex)), vtx);
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr)((size_t)g_mesh_in * 4), (GLsizeiptr)((size_t)ni * 4), tmp);
        glBindVertexArray(g_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    }
    if (id >= g_glmesh_cap) {
        u32 n = g_glmesh_cap ? g_glmesh_cap : 4096;
        while (n <= id) n *= 2;
        g_glmesh = (GLMesh*)realloc(g_glmesh, n * sizeof *g_glmesh);
        memset(g_glmesh + g_glmesh_cap, 0, (n - g_glmesh_cap) * sizeof *g_glmesh);
        g_glmesh_cap = n;
    }
    g_glmesh[id].vbase = g_mesh_vn; g_glmesh[id].ifirst = g_mesh_in; g_glmesh[id].icount = ni;
    g_glmesh[id].skin = raw_skin(vtx, nv); g_glmesh[id].ix = raw_ix(vtx, nv);
    g_mesh_vn += nv; g_mesh_in += ni;
}
void gfx_mesh_draw(u32 id) {
    if (!g_gfx_on || id >= g_glmesh_cap || !g_glmesh[id].icount) return;
    if (((gx_bp[0x00] >> 14) & 3) == 3) return;                /* cull all (as gfx_draw_raw) */
    st_draws++;
    batch_flush();                                             /* what came before it in the stream */
    const bool other = g_vs_stale || g_vs_skin != g_glmesh[id].skin || g_vs_ix != g_glmesh[id].ix;
    g_vs_skin = g_glmesh[id].skin; g_vs_ix = g_glmesh[id].ix;
    if (!g_gfx_dirty && b_class == 3 && other) vs_refresh();
    if (g_gfx_dirty || b_class != 3) {
        setup_state(true, true);
        g_gfx_dirty = false;
        b_class = 3;
    }
    xfu_bind_current();
    glBindVertexArray(g_mesh_vao);
    glDrawElementsBaseVertex(GL_TRIANGLES, (GLsizei)g_glmesh[id].icount, GL_UNSIGNED_INT,
                             (const void*)(uintptr_t)((size_t)g_glmesh[id].ifirst * 4), (GLint)g_glmesh[id].vbase);
    st_batches++;
    st_tris += g_glmesh[id].icount / 3;
}

/* a 3D draw for the GPU vertex stage: raw attributes (gfx_vtx.c gfx_fetch_vertices), batched like gfx_draw_vtx */
void gfx_draw_raw(u8 op, const GfxRawVertex* vtx, u32 count) {
    if (!g_gfx_on || !count) return;
    u32 prim = (op >> 3) & 7;
    bool tri = prim <= 4;
    if (tri && ((gx_bp[0x00] >> 14) & 3) == 3) return;
    st_draws++;
    int cls = 3 + (tri ? 0 : prim <= 6 ? 1 : 2);
    const u32 sk = raw_skin(vtx, count), mi = raw_ix(vtx, count);
    if (g_gfx_dirty || cls != b_class || g_vs_stale || sk > g_vs_skin || (mi != g_vs_ix && g_vs_ix != ~0u)) {
        batch_flush();
        g_vs_skin = sk; g_vs_ix = mi;
        setup_state(tri, true);
        g_gfx_dirty = false;
        b_class = cls;
    }
    if (b_nv + count > 32768) batch_flush();
    if (b_nv + count > b_rcap) { b_rcap = (b_nv + count) * 2; b_rvtx = (GfxRawVertex*)realloc(b_rvtx, b_rcap * sizeof(GfxRawVertex)); }
    u32 nidx = idx_count(prim, count);
    if (b_ni + nidx > b_icap) { b_icap = (b_ni + nidx) * 2; b_idx = (u32*)realloc(b_idx, b_icap * sizeof(u32)); }
    u32 first = b_nv;
    memcpy(b_rvtx + first, vtx, (size_t)count * sizeof(GfxRawVertex));
    u32* ix = gen_idx(b_idx + b_ni, prim, first, count);
    b_ni = (u32)(ix - b_idx);
    b_nv += count;
}

/* a draw whose vertices the vertex stage has already decoded (gfx_vtx.c, on the decode thread): batching, GL */
void gfx_draw_vtx(u8 op, const GfxVertex* vtx, u32 count) {
    if (!g_gfx_on || !count) return;
    u32 prim = (op >> 3) & 7;                       /* 0 quads, 1 quads2, 2 tris, 3 strip, 4 fan, 5 lines, 6 lstrip, 7 points */
    bool tri = prim <= 4;
    if (tri && ((gx_bp[0x00] >> 14) & 3) == 3) return;   /* cull all */
    st_draws++;
    int cls = tri ? 0 : prim <= 6 ? 1 : 2;
    if (g_gfx_dirty || cls != b_class) {
        batch_flush();
        setup_state(tri, false);
        g_gfx_dirty = false;
        b_class = cls;
    }
    if (b_nv + count > 65536) batch_flush();        /* bounded batches; the state stays */
    if (b_nv + count > b_vcap) { b_vcap = (b_nv + count) * 2; b_vtx = (GfxVertex*)realloc(b_vtx, b_vcap * sizeof(GfxVertex)); }
    u32 nidx = idx_count(prim, count);
    if (b_ni + nidx > b_icap) { b_icap = (b_ni + nidx) * 2; b_idx = (u32*)realloc(b_idx, b_icap * sizeof(u32)); }
    u32 first = b_nv;
    memcpy(b_vtx + first, vtx, (size_t)count * sizeof(GfxVertex));
    /* widescreen: 2D keeps its shape. Kept as they are: draws sampling an EFB copy, untextured draws (fades, and the
       split screen's per-view clears: squeezed, they left uncleared depth bands at the view edges) and draws wholly
       outside the 4:3 picture (HUD parts parked off-screen, which a squeeze would bring into view). */
    if (g_gl_nviews > 1 && g_gl_view == 0 && gx_xf[0x1026] != 0 && !g_state_copy)
        view_2d(b_vtx + first, count, prim);
    if (g_wide != 1.0f && gx_xf[0x1026] != 0 && !g_state_copy && g_bound != 0)
        wide_2d(b_vtx + first, count, prim);
    if (g_strip.state)                                         /* a strip of the glow: its part of the whole copy */
        for (u32 i = 0; i < count; i++)
            for (int t = 0; t < GFX_MAX_TEXGEN; t++) {
                float* q = b_vtx[first + i].tex[t];
                q[0] = (q[0] * 32.0f + (float)g_strip.x * q[2]) / 640.0f;
            }
    if (gx_xf[0x1026] == 0) g_frame_3d = true;                 /* (a 3D draw this frame: not a loading screen) */
    u32* ix = gen_idx(b_idx + b_ni, prim, first, count);
    b_ni = (u32)(ix - b_idx);
    b_nv += count;
    static int log_frame = -1;
    if (log_frame < 0) { const char* e = getenv("SNC_GFXLOG"); log_frame = e ? atoi(e) : 0; }
    if (log_frame && g_gfx_frames + 1 == (u64)log_frame) {          /* describe the draws of one frame */
        u32 bound = g_bound;
        float wd, ht, xo, yo;
        memcpy(&wd, &gx_xf[0x101A], 4); memcpy(&ht, &gx_xf[0x101B], 4);
        memcpy(&xo, &gx_xf[0x101D], 4); memcpy(&yo, &gx_xf[0x101E], 4);
        fprintf(stderr, "[draw] op %02X n %u stages %u texgens %u chans %u | vp %.0f %.0f %.0f %.0f | blend %06X z %06X "
                        "alpha %06X genmode %06X\n", op, count, ((gx_bp[0] >> 10) & 15) + 1, gx_bp[0] & 15,
                gx_xf[0x1009] & 3, wd, ht, xo, yo, gx_bp[0x41], gx_bp[0x40], gx_bp[0xF3], gx_bp[0]);
        for (u32 s = 0; s < ((gx_bp[0] >> 10) & 15) + 1; s++)
            fprintf(stderr, "   stage %u: color %06X alpha %06X order %06X\n", s, gx_bp[0xC0 + 2 * s], gx_bp[0xC1 + 2 * s],
                    gx_bp[0x28 + s / 2]);
        for (u32 m = 0; m < 8; m++)
            if (bound & (1u << m))
                fprintf(stderr, "   texmap %u: img0 %06X img3 %06X mode0 %06X tlut %06X\n", m, gfx_texreg((int)m, 2),
                        gfx_texreg((int)m, 5), gfx_texreg((int)m, 0), gfx_texreg((int)m, 6));
        for (u32 i = 0; i < count && i < 4; i++)
            fprintf(stderr, "   v%u: pos %.3f %.3f %.3f %.3f col0 %.2f %.2f %.2f %.2f tex0 %.3f %.3f %.3f\n", i,
                    b_vtx[first + i].pos[0], b_vtx[first + i].pos[1], b_vtx[first + i].pos[2], b_vtx[first + i].pos[3], b_vtx[first + i].col[0][0], b_vtx[first + i].col[0][1],
                    b_vtx[first + i].col[0][2], b_vtx[first + i].col[0][3], b_vtx[first + i].tex[0][0], b_vtx[first + i].tex[0][1], b_vtx[first + i].tex[0][2]);
        fprintf(stderr, "   regs prev %d %d %d %d konst0 %d %d %d %d | scissor %06X %06X offset %06X pixfmt %06X\n",
                g_reg[0][0], g_reg[0][1], g_reg[0][2], g_reg[0][3], g_konst[0][0], g_konst[0][1], g_konst[0][2],
                g_konst[0][3], gx_bp[0x20], gx_bp[0x21], gx_bp[0x59], gx_bp[0x43]);
        if (bound & 1) {                                              /* the decoded texture of map 0 */
            u32 img0 = gfx_texreg(0, 2), img3 = gfx_texreg(0, 5), tl = gfx_texreg(0, 6);
            u32 w = (img0 & 0x3FF) + 1, h = ((img0 >> 10) & 0x3FF) + 1, fmt = (img0 >> 20) & 15;
            gfx_tex_decode(ram_at((img3 & 0xFFFFFF) << 5), fmt, w, h,
                           gx_tmem + (((tl & 0x3FF) << 9) & 0xFFFFF), (tl >> 10) & 3, g_rgba);
            char path[96];
            snprintf(path, sizeof path, "trial/frames/tex_%08X_%u.png", (img3 & 0xFFFFFF) << 5, fmt);
            write_png(path, g_rgba, w, h);
            fprintf(stderr, "   wrote %s (%ux%u fmt %u); first texel %02X %02X %02X %02X\n", path, w, h, fmt,
                    g_rgba[0], g_rgba[1], g_rgba[2], g_rgba[3]);
            const u8* src = ram_at((img3 & 0xFFFFFF) << 5);
            u32 nz = 0, nb = gfx_tex_bytes(fmt, w, h), tz = 0;
            for (u32 i = 0; i < nb; i++) nz += src[i] != 0;
            for (u32 i = 0; i < 512; i++) tz += gx_tmem[(((tl & 0x3FF) << 9) + i) & 0xFFFFF] != 0;
            fprintf(stderr, "   texture data: %u of %u bytes nonzero; TLUT (first 512 bytes): %u nonzero; "
                            "BP 0x64 %06X 0x65 %06X\n", nz, nb, tz, gx_bp[0x64], gx_bp[0x65]);
        }
    }
}

/* ---- PNG writer (stored deflate blocks) ---- */
static u32 crc_table[256];
static u32 crc32b(const u8* p, size_t n, u32 c) {
    if (!crc_table[1]) for (u32 i = 0; i < 256; i++) { u32 x = i; for (int k = 0; k < 8; k++) x = (x & 1) ? 0xEDB88320u ^ (x >> 1) : x >> 1; crc_table[i] = x; }
    c = ~c;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
static void be32w(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void chunk(FILE* f, const char* type, const u8* data, u32 n) {
    u8 h[8]; be32w(h, n); memcpy(h + 4, type, 4); fwrite(h, 1, 8, f);
    if (n) fwrite(data, 1, n, f);
    u32 c = crc32b((const u8*)type, 4, 0); c = crc32b(data, n, c);
    u8 t[4]; be32w(t, c); fwrite(t, 1, 4, f);
}
static void write_png(const char* path, const u8* rgba, u32 w, u32 h) {
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    u8 ihdr[13]; be32w(ihdr, w); be32w(ihdr + 4, h); ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    size_t raw_n = (size_t)h * (w * 4 + 1);
    u8* raw = (u8*)malloc(raw_n);
    for (u32 y = 0; y < h; y++) { raw[y * (w * 4 + 1)] = 0; memcpy(raw + y * (w * 4 + 1) + 1, rgba + (size_t)y * w * 4, w * 4); }
    size_t nblk = (raw_n + 65534) / 65535;
    u8* z = (u8*)malloc(raw_n + nblk * 5 + 6);
    size_t o = 0;
    z[o++] = 0x78; z[o++] = 0x01;
    u32 a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    for (size_t at = 0; at < raw_n; at += 65535) {
        u32 len = (u32)(raw_n - at > 65535 ? 65535 : raw_n - at);
        z[o++] = at + len >= raw_n ? 1 : 0;
        z[o++] = (u8)len; z[o++] = (u8)(len >> 8); z[o++] = (u8)~len; z[o++] = (u8)(~len >> 8);
        memcpy(z + o, raw + at, len); o += len;
    }
    be32w(z + o, (b << 16) | a); o += 4;
    chunk(f, "IDAT", z, (u32)o);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw); free(z);
}

/* window presentation: the display copy (w x h GX pixels) shown at 4:3 (or the widescreen aspect), as large as fits the window's drawable,
   centred with black bars (the window can be resized); g_pr is defined with the UI overlay above */
static u32 g_last_copy[4];                        /* the last display copy's rectangle (gfx_present_again) */
static void present_rect(u32 w, u32 h) {
    (void)w; (void)h;
    int dw = g_win_w, dh = g_win_h;
    SDL_GetWindowSizeInPixels(g_win, &dw, &dh);
    if (dw < 1 || dh < 1) { dw = g_win_w; dh = g_win_h; }
    const double aspect = 4.0 / 3.0 * g_wide;
    int pw = dw, ph = (int)(dw / aspect + 0.5);
    if (ph > dh) { ph = dh; pw = (int)(dh * aspect + 0.5); }
    g_pr[0] = (dw - pw) / 2; g_pr[1] = (dh - ph) / 2; g_pr[2] = pw; g_pr[3] = ph;
}

/* ---- live video changes (settings.c, Options > Video): requested by the game thread, applied by the GL thread at
   the next display copy (a frame boundary): the EFB and every kept EFB copy are made again at the new resolution with
   their contents scaled over (the picture does not go black), the presentation aspect follows, and the samplers
   are set again for the new filtering ---- */
static volatile int g_req_res = 0, g_req_aniso = -1;
static volatile float g_req_wide = 0.0f;
static volatile u32 g_req_gen, g_req_seen;
void gfx_request_video(int res, float wide, int aniso) {
    g_req_res = res; g_req_wide = wide; g_req_aniso = aniso;
    __atomic_add_fetch(&g_req_gen, 1, __ATOMIC_RELEASE);
}

static GLuint scaled_copy(GLuint src, int sw, int sh, int dw, int dh, GLenum ifmt) {
    static GLuint rfb, dfb;
    if (!rfb) { glGenFramebuffers(1, &rfb); glGenFramebuffers(1, &dfb); }
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    if (src) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, rfb);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dfb);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, sw, sh, 0, 0, dw, dh, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    return t;
}

static void apply_video_requests(void) {
    u32 gen = __atomic_load_n(&g_req_gen, __ATOMIC_ACQUIRE);
    if (gen == g_req_seen) return;
    g_req_seen = gen;
    int k = g_req_res >= 1 && g_req_res <= 8 ? g_req_res : g_res;
    if (k != g_res) {
        const int ok = g_res;
        /* the EFB: colour scaled over, depth cleared (the frame is about to start anew) */
        GLuint col = scaled_copy(g_efb_color, EFB_W * ok, EFB_H * ok, EFB_W * k, EFB_H * k, GL_RGBA8);
        glBindTexture(GL_TEXTURE_2D, col);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        GLuint dep;
        glGenRenderbuffers(1, &dep);
        glBindRenderbuffer(GL_RENDERBUFFER, dep);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, EFB_W * k, EFB_H * k);
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, dep);
        glDeleteTextures(1, &g_efb_color);
        glDeleteRenderbuffers(1, &g_efb_depth);
        g_efb_color = col; g_efb_depth = dep;
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(1);
        glClearDepth(1.0);
        glClear(GL_DEPTH_BUFFER_BIT);
        /* the kept EFB copies (textures the game samples: shadows, menu backdrops ...) */
        for (int i = 0; i < 64; i++) {
            EfbCopy* e = &g_copies[i];
            if (e->tex) {
                GLuint t = scaled_copy(e->tex, (int)(e->w * ok), (int)(e->h * ok), (int)(e->w * k), (int)(e->h * k), GL_RGBA8);
                st_forget_tex(e->tex);
                glDeleteTextures(1, &e->tex);
                e->tex = t; e->fb_ok = e->lazy = false;
                g_tex_params[t & 0xFFFF] = 0;
                e->gen++;
            }
            if (e->ptex) { st_forget_tex(e->ptex); glDeleteTextures(1, &e->ptex); e->ptex = 0; e->pw = e->ph = 0; }
        }
        g_res = k;
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
        fprintf(stderr, "video: internal resolution %dx%d (x%d)\n", EFB_W * k, 480 * k, k);
    }
    if (g_req_wide >= 1.0f && g_req_wide != g_wide) {
        g_wide = g_req_wide;
        fprintf(stderr, "video: aspect %.3f\n", g_wide * 4.0 / 3.0);
    }
    if (g_req_aniso >= 0) {
        float a = g_req_aniso >= 2 && g_aniso_max >= 2.0f ? ((float)g_req_aniso < g_aniso_max ? (float)g_req_aniso : g_aniso_max) : 0.0f;
        if (a != g_aniso) {
            g_aniso = a;
            g_trilinear = a > 1.0f;
            g_aniso_live = g_aniso_max >= 2.0f;
            for (u32 i = 0; i < 65536; i++) if (g_tex_params[i] != 0xFFFFFFFFu) g_tex_params[i] = 0;   /* samplers again */
            fprintf(stderr, "video: texture filtering %s\n", a > 1.0f ? "anisotropic" : "the game's own");
        }
    }
    st_invalidate();
    g_gfx_dirty = true;
}

/* the game thread (settings.c): the window keeps its height and takes the new aspect, unless it is maximised or
   full screen (SDL window calls belong on the thread that made the window) */
void gfx_window_aspect(float wide) {
    if (!g_win || (SDL_GetWindowFlags(g_win) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN))) return;
    int w = 0, h = 0;
    SDL_GetWindowSize(g_win, &w, &h);
    if (h > 0) SDL_SetWindowSize(g_win, (int)(h * 4.0 / 3.0 * wide + 0.5), h);
}

/* ---- the port's UI overlay (ui.c): a BGRA picture over the game's 4:3 menu area, 0..640 x 0..480 in the game's
   2D coordinates (widescreen: the centred 4:3 part, where the game draws its menus). ui.c hands a new picture
   over when it changes; the GL thread draws it after the frame, at presentation (and blends it into frame dumps,
   so tests see it). ---- */
static SDL_Mutex* g_ui_mx;
static u8* g_ui_px;                         /* the latest picture (BGRA, premultiplied: no) */
static int g_ui_w, g_ui_h;
static volatile u32 g_ui_gen;               /* bumped per new picture */
static volatile int g_ui_on;                /* drawn while set */
static volatile int g_ui_full;              /* the picture covers the whole game picture (widescreen too), not its 4:3 */
static int g_ui_next_full;                  /* (for the picture being given: set together with its pixels - set after them, a hat on
                                               the race's icons was drawn at the 4:3 width for a picture now and then) */
static int g_ui_dx0, g_ui_dy0, g_ui_dx1, g_ui_dy1;  /* the part changed since the last upload (by gfx_ui_overlay_rect) */
static bool g_ui_whole = true;                      /* ... or all of it */
static bool g_ui_dset;                              /* (the part holds something not uploaded yet) */
static int g_ui_tw, g_ui_th, g_ui_tfull;            /* the texture's size (and its g_ui_full) */
static volatile float g_ui_alpha = 1.0f, g_ui_scale = 1.0f;
static volatile bool g_ui_hold;                     /* (ui.c's open / close fades: new pictures keep the fade's opacity) */
void gfx_ui_anim_hold(bool h) { g_ui_hold = h; }
static const u8* g_ui_src;                          /* whose pixels the picture shown came from (gfx_ui_shows) */
/* the picture shown is the last one given from these pixels (ui_page.c: then a changed part of it is enough) */
bool gfx_ui_shows(const u8* bgra, int w, int h) { return bgra && g_ui_on && g_ui_src == bgra && g_ui_w == w && g_ui_h == h && !g_ui_hold && g_ui_alpha == 1.0f && g_ui_scale == 1.0f; }
void gfx_ui_overlay(const u8* bgra, int w, int h, bool on) {
    if (!g_ui_mx) g_ui_mx = SDL_CreateMutex();
    if (g_ui_alpha < 1.0f || g_ui_scale < 1.0f) {     /* (the online pause fading out: what changes the overlay meanwhile) */
        static int lg = -1; if (lg < 0) lg = getenv("SNC_PICKLOG") || (getenv("SNC_NETMGR_LOG") && atoi(getenv("SNC_NETMGR_LOG")) > 0);
        if (lg) fprintf(stderr, "closelog: overlay %s %dx%d during the fade (alpha %.2f), from %p%c", bgra ? "new picture" : on ? "on" : "off",
                        w, h, g_ui_alpha, __builtin_return_address(0), 10);
    }
    if (bgra || !on) g_ui_src = bgra;
    if (bgra) {
        SDL_LockMutex(g_ui_mx);
        /* a new picture is shown as drawn: the faded-out one's opacity (gfx_ui_anim) is not set back before - set back
           when the fade ended, a frame drawn between that and the overlay going off showed the whole menu again for a
           frame (the render thread: user 2026-11-29, "it flashes very fast") */
        if (!g_ui_hold) { g_ui_alpha = 1.0f; g_ui_scale = 1.0f; }
        g_ui_whole = true;
        if (w * h != g_ui_w * g_ui_h) { free(g_ui_px); g_ui_px = (u8*)malloc((size_t)w * h * 4); }
        memcpy(g_ui_px, bgra, (size_t)w * h * 4);
        g_ui_w = w; g_ui_h = h; g_ui_full = g_ui_next_full;
        g_ui_gen++;
        SDL_UnlockMutex(g_ui_mx);
    }
    g_ui_on = on;
}

/* a part (x, y, w, h in its pixels) of the picture shown changed: only that is copied and uploaded (the online Sound
   page's bars while a slider moves - user 2026-11-29: "the framerate also drops to 70 from 144", the sound broke up:
   the whole page was drawn and uploaded every field) */
void gfx_ui_overlay_rect(const u8* bgra, int w, int h, int x, int y, int rw, int rh) {
    if (!g_ui_mx || !bgra || w != g_ui_w || h != g_ui_h || !g_ui_px) { gfx_ui_overlay(bgra, w, h, true); return; }
    if (x < 0) { rw += x; x = 0; } if (y < 0) { rh += y; y = 0; }
    if (x + rw > w) rw = w - x; if (y + rh > h) rh = h - y;
    if (rw <= 0 || rh <= 0) return;
    SDL_LockMutex(g_ui_mx);
    for (int j = y; j < y + rh; j++) memcpy(g_ui_px + ((size_t)j * w + x) * 4, bgra + ((size_t)j * w + x) * 4, (size_t)rw * 4);
    if (!g_ui_whole) {
        if (!g_ui_dset) { g_ui_dx0 = x; g_ui_dy0 = y; g_ui_dx1 = x + rw; g_ui_dy1 = y + rh; g_ui_dset = true; }
        else {
            if (x < g_ui_dx0) g_ui_dx0 = x; if (y < g_ui_dy0) g_ui_dy0 = y;
            if (x + rw > g_ui_dx1) g_ui_dx1 = x + rw; if (y + rh > g_ui_dy1) g_ui_dy1 = y + rh;
        }
    }
    g_ui_gen++;
    SDL_UnlockMutex(g_ui_mx);
    g_ui_on = true;
}
/* the same over the whole game picture: 640 * gfx_ui_wide() x 480 units, x 0 = the picture's left edge (the main
   menu's Quit To Desktop at the screen's corner in widescreen) */
void gfx_ui_overlay_full(const u8* bgra, int w, int h, bool on) {
    g_ui_next_full = 1; gfx_ui_overlay(bgra, w, h, on); g_ui_next_full = 0;
}
float gfx_ui_wide(void) { return g_wide; }
/* window (SDL points) -> the game's 2D coordinates (640 x 480; widescreen: the menus' centred 4:3) */
bool gfx_window_to_game(float wx, float wy, float* gx, float* gy) {
    if (!g_win || g_pr[2] <= 0 || g_pr[3] <= 0) return false;
    int pw = 0, ph = 0, sw = 0, sh = 0;
    SDL_GetWindowSizeInPixels(g_win, &pw, &ph);
    SDL_GetWindowSize(g_win, &sw, &sh);
    float sx = sw > 0 ? (float)pw / sw : 1.0f, sy = sh > 0 ? (float)ph / sh : 1.0f;
    float nx = (wx * sx - g_pr[0]) / g_pr[2], ny = (wy * sy - g_pr[1]) / g_pr[3];
    *gx = 320.0f + (nx - 0.5f) * 640.0f * g_wide;
    *gy = ny * 480.0f;
    return true;
}

/* ---- the corner HUD (settings.c: FPS counter / ping): a small BGRA picture at a place in the game's 640 x 480 2D
   coordinates (the centred 4:3 part), drawn after the menus' overlay; also blended into frame dumps ---- */
static u8* g_hud_px;
static int g_hud_w, g_hud_h;
static float g_hud_r[4];                     /* x, y, w, h in the game's 2D coordinates */
static volatile u32 g_hud_gen;
static volatile int g_hud_on;
void gfx_hud_corner(const u8* bgra, int w, int h, float gx, float gy, float gw, float gh, bool on) {
    if (!g_ui_mx) g_ui_mx = SDL_CreateMutex();
    if (bgra) {
        SDL_LockMutex(g_ui_mx);
        if (w * h != g_hud_w * g_hud_h) { free(g_hud_px); g_hud_px = (u8*)malloc((size_t)w * h * 4); }
        memcpy(g_hud_px, bgra, (size_t)w * h * 4);
        g_hud_w = w; g_hud_h = h; g_hud_r[0] = gx; g_hud_r[1] = gy; g_hud_r[2] = gw; g_hud_r[3] = gh;
        g_hud_gen++;
        SDL_UnlockMutex(g_ui_mx);
    }
    g_hud_on = on;
}
/* presented frames so far (settings.c: the FPS counter) */
static volatile u32 g_presents;
u32 gfx_present_count(void) { return g_presents; }
/* FULLSCREEN (borderless: the desktop's mode; settings.c Options > Video). Window calls from the thread that made
   the window, as gfx_window_aspect; at the window's start the setting is applied there too. */
static int g_want_fs = -1;
void gfx_set_fullscreen(bool on) {
    g_want_fs = on;
    if (!g_win) return;
    SDL_SetWindowFullscreenMode(g_win, NULL);
    SDL_SetWindowFullscreen(g_win, on);
}
/* VSync (settings.c, Options > Video): set on the thread that swaps, before a swap, when it changed */
/* (settings.c: 0 Off, 1 On, 2 Adaptive - swap interval -1, late frames shown at once; drivers without it: On -,
   3 Low Latency - On, and vsync_after waits for the frame to be finished after each swap: the driver queues none) */
static int g_vsync_mode;
static void vsync_apply(void) {
    static int set = -1;
    int settings_vsync(void); int quickrace_fast(void);
    int want = quickrace_fast() || loading_fast() ? 0 : settings_vsync();   /* (the editor's Test loading, Fast Loading: no vsync) */
    g_vsync_mode = want;
    if (want != set) {
        set = want;
        if (want == 2) { if (!SDL_GL_SetSwapInterval(-1)) { fprintf(stderr, "gfx: adaptive vsync not supported here: vsync on%c", 10); SDL_GL_SetSwapInterval(1); } }
        else SDL_GL_SetSwapInterval(want ? 1 : 0);
    }
}
static void vsync_after(void) { if (g_vsync_mode == 3) glFinish(); }
static GLuint g_ui_tex, g_ui_prog, g_ui_vao;
/* the overlay picture as shown: its opacity and size (1, 1: as drawn) - ui.c's closing online pause */
void gfx_ui_anim(float alpha, float scale) { g_ui_alpha = alpha; g_ui_scale = scale; }
static u32 g_ui_seen;
static void ui_prog_make(void) {
    if (!g_ui_prog) {
        GLuint vs = compile(GL_VERTEX_SHADER,
            "#version 330 core\nuniform vec4 r; out vec2 uv;\n"
            "void main() { vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1); uv = c;\n"
            "  gl_Position = vec4(r.x + c.x * r.z, r.y - c.y * r.w, 0.0, 1.0); }\n");
        GLuint fs = compile(GL_FRAGMENT_SHADER,
            "#version 330 core\nin vec2 uv; uniform sampler2D t; uniform vec4 k; out vec4 o;\n"
            "void main() { o = texture(t, uv).bgra * vec4(1.0, 1.0, 1.0, k.x); }\n");
        g_ui_prog = glCreateProgram();
        glAttachShader(g_ui_prog, vs); glAttachShader(g_ui_prog, fs);
        glLinkProgram(g_ui_prog);
        glGenVertexArrays(1, &g_ui_vao);
        glGenTextures(1, &g_ui_tex);
    }
}
static void ui_draw(void) {
    if (!g_ui_on || !g_ui_mx) return;
    ui_prog_make();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_ui_tex);
    if (g_ui_seen != g_ui_gen) {
        SDL_LockMutex(g_ui_mx);
        g_ui_seen = g_ui_gen; g_ui_tfull = g_ui_full;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (!g_ui_whole && g_ui_tw == g_ui_w && g_ui_th == g_ui_h && g_ui_dx1 > g_ui_dx0 && g_ui_dy1 > g_ui_dy0) {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, g_ui_w);
            glTexSubImage2D(GL_TEXTURE_2D, 0, g_ui_dx0, g_ui_dy0, g_ui_dx1 - g_ui_dx0, g_ui_dy1 - g_ui_dy0, GL_RGBA, GL_UNSIGNED_BYTE,
                            g_ui_px + ((size_t)g_ui_dy0 * g_ui_w + g_ui_dx0) * 4);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_ui_w, g_ui_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_ui_px);
            g_ui_tw = g_ui_w; g_ui_th = g_ui_h;
        }
        g_ui_whole = false; g_ui_dset = false;
        SDL_UnlockMutex(g_ui_mx);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    int dw = 0, dh = 0;
    SDL_GetWindowSizeInPixels(g_win, &dw, &dh);
    float w43 = g_ui_tfull ? (float)g_pr[2] : g_pr[2] / g_wide;   /* the centred 4:3 part of the picture (or all of it) */
    float x0 = g_pr[0] + (g_pr[2] - w43) * 0.5f;
    glViewport(0, 0, dw, dh);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(1, 1, 1, 1);
    glUseProgram(g_ui_prog);
    glUniform1i(glGetUniformLocation(g_ui_prog, "t"), 0);
    {   /* (gfx_ui_anim: the picture faded and shrunk about its centre - the online pause closing) */
        const float s = g_ui_scale, cx = x0 + w43 * 0.5f, cy = (float)g_pr[1] + (float)g_pr[3] * 0.5f;
        const float w = w43 * s, h = (float)g_pr[3] * s;
        glUniform4f(glGetUniformLocation(g_ui_prog, "r"), (cx - w * 0.5f) / dw * 2.0f - 1.0f, 1.0f - (cy - h * 0.5f) / dh * 2.0f,
                    w / dw * 2.0f, h / dh * 2.0f);
        glUniform4f(glGetUniformLocation(g_ui_prog, "k"), g_ui_alpha, 0, 0, 0);
    }
    glBindVertexArray(g_ui_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(g_vao);
    glDisable(GL_BLEND);
}
static GLuint g_hud_tex;
static u32 g_hud_seen;
static void corner_hud_draw(void) {
    g_presents++;
    if (!g_hud_on || !g_ui_mx || !g_hud_px) return;
    ui_prog_make();
    if (!g_hud_tex) glGenTextures(1, &g_hud_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_hud_tex);
    float r[4];
    SDL_LockMutex(g_ui_mx);
    if (g_hud_seen != g_hud_gen) {
        g_hud_seen = g_hud_gen;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_hud_w, g_hud_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_hud_px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    memcpy(r, g_hud_r, sizeof r);
    SDL_UnlockMutex(g_ui_mx);
    int dw = 0, dh = 0;
    SDL_GetWindowSizeInPixels(g_win, &dw, &dh);
    float w43 = g_pr[2] / g_wide, x0 = g_pr[0] + (g_pr[2] - w43) * 0.5f;
    float px = x0 + r[0] / 640.0f * w43, py = g_pr[1] + r[1] / 480.0f * g_pr[3];
    float pw = r[2] / 640.0f * w43, ph = r[3] / 480.0f * g_pr[3];
    glViewport(0, 0, dw, dh);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(1, 1, 1, 1);
    glUseProgram(g_ui_prog);
    glUniform1i(glGetUniformLocation(g_ui_prog, "t"), 0);
    glUniform4f(glGetUniformLocation(g_ui_prog, "r"), px / dw * 2.0f - 1.0f, 1.0f - py / dh * 2.0f, pw / dw * 2.0f, ph / dh * 2.0f);
    glUniform4f(glGetUniformLocation(g_ui_prog, "k"), 1.0f, 0, 0, 0);
    glBindVertexArray(g_ui_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(g_vao);
    glDisable(GL_BLEND);
}


#ifndef GL_FALSE
#define GL_FALSE 0
#endif
#ifndef GL_LEQUAL
#define GL_LEQUAL 0x0203
#endif
#ifndef GL_EQUAL
#define GL_EQUAL 0x0202
#endif
#ifndef GL_POLYGON_OFFSET_FILL
#define GL_POLYGON_OFFSET_FILL 0x8037
#endif
/* ---- the built-in SnC tool (tool.c): its 3D overlay at the end of the race camera's pass, and its panel ---- */
#include "tool.h"
#include "overlay.h"
void gfx_picture_rect(int dw, int dh, float r[5]) {             /* overlay.h */
    if (g_win && g_pr[2] > 0 && g_pr[3] > 0) { r[0] = (float)g_pr[0]; r[1] = (float)(dh - g_pr[1] - g_pr[3]); r[2] = (float)g_pr[2]; r[3] = (float)g_pr[3]; }
    else { r[0] = 0; r[1] = 0; r[2] = (float)dw; r[3] = (float)dh; }
    r[4] = r[2] / g_wide;
}
static GLuint g_ovl_fb;                                          /* the panel's target: 0 = the window (tests: an FBO) */
void glViewport_wrap(int w, int h) { glBindFramebuffer(GL_FRAMEBUFFER, g_ovl_fb); glViewport(0, 0, w, h); }
static SDL_Window* g_hidden_win;                                 /* tests: the hidden window that holds the GL context */
/* SNC_OVLTEST=1 (tests, no window): the panel opened with a synthetic F1 and drawn over every dumped frame */
static void ovl_test_dump(u8* px, u32 w, u32 h) {
    static int on = -1; if (on < 0) on = getenv("SNC_OVLTEST") != NULL;
    if (!on || g_win || !g_hidden_win) return;
    static GLuint fb, tex; static int tw, th;
    int dw = 0, dh = 0; SDL_GetWindowSizeInPixels(g_hidden_win, &dw, &dh);
    if (dw <= 0 || dh <= 0) return;
    if (!fb || tw != dw || th != dh) {
        if (!fb) { glGenFramebuffers(1, &fb); glGenTextures(1, &tex); }
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dw, dh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        tw = dw; th = dh;
        SDL_Event e; memset(&e, 0, sizeof e);
        e.type = SDL_EVENT_KEY_DOWN; e.key.scancode = SDL_SCANCODE_F1; e.key.down = true;
        if (strcmp(getenv("SNC_OVLTEST"), "hud")) ovl_event(&e);   /* F1: open (SNC_OVLTEST=hud: the HUD only) */
    }
    { const char* ev = getenv("SNC_OVLWHEEL");                   /* x,y,ticks: the mouse wheel there on the 3rd dump
                                                                    (negative ticks scroll down) */
      static int n; if (ev && ++n == 3) { float x = 0, y = 0, t = 0; sscanf(ev, "%f,%f,%f", &x, &y, &t);
        SDL_Event e; memset(&e, 0, sizeof e);
        e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = SDL_GetWindowID(g_hidden_win); e.motion.x = x; e.motion.y = y; ovl_event(&e);
        memset(&e, 0, sizeof e);
        e.type = SDL_EVENT_MOUSE_WHEEL; e.wheel.windowID = SDL_GetWindowID(g_hidden_win); e.wheel.y = t; e.wheel.mouse_x = x; e.wheel.mouse_y = y; ovl_event(&e); } }
    { const char* ev = getenv("SNC_OVLCLICK");                   /* x,y: a click there (window pixels) on the 3rd dump */
      static int n; if (ev && ++n == 3) { float x = 0, y = 0; sscanf(ev, "%f,%f", &x, &y);
        SDL_Event e; memset(&e, 0, sizeof e);
        e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = SDL_GetWindowID(g_hidden_win); e.motion.x = x; e.motion.y = y; ovl_event(&e);
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN; e.button.windowID = SDL_GetWindowID(g_hidden_win); e.button.button = SDL_BUTTON_LEFT; e.button.down = true; e.button.x = x; e.button.y = y; ovl_event(&e);
      } else if (ev && n == 4) { SDL_Event e; memset(&e, 0, sizeof e); float x = 0, y = 0; sscanf(ev, "%f,%f", &x, &y);
        e.type = SDL_EVENT_MOUSE_BUTTON_UP; e.button.windowID = SDL_GetWindowID(g_hidden_win); e.button.button = SDL_BUTTON_LEFT; e.button.down = false; e.button.x = x; e.button.y = y; ovl_event(&e); } }
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
    g_ovl_fb = fb;
    bool drawn = ovl_frame(g_hidden_win, dw, dh);
    g_ovl_fb = 0;
    if (drawn) {
        u8* o = (u8*)malloc((size_t)dw * dh * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, o);
        for (u32 y = 0; y < h; y++)
            for (u32 x = 0; x < w; x++) {
                const u8* q = o + ((size_t)(dh - 1 - (int)((u64)y * dh / h)) * dw + (size_t)((u64)x * dw / w)) * 4;
                u8* p = px + ((size_t)y * w + x) * 4;
                for (int c = 0; c < 3; c++) { int v = q[c] + p[c] * (255 - q[3]) / 255; p[c] = (u8)(v > 255 ? 255 : v); }
            }
        free(o);
    }
    glBindVertexArray(g_vao); glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
    st_invalidate();
}
static GLuint g_tool_prog, g_tool_vao, g_tool_vbo[5];
static bool g_tool_marked;                                     /* stencil 1 written since the last tint */
static u32 g_tool_gen;
static GLint g_tu_view, g_tu_p0, g_tu_p1, g_tu_z;
/* the camera's view matrix -> the GX view space: SNC_TOOLFLIP=x,y,z multiplies the camera's axes (tests) */
static float g_tool_flip[3] = {1, 1, -1};
static float xff(u32 a) { float f; memcpy(&f, &gx_xf[a], 4); return f; }
static void tool_bind(GLuint vbo) {
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(ToolVtx), (void*)0);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, 1, sizeof(ToolVtx), (void*)12);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
}
static void tool_stream(GLuint vbo, const ToolVtx* v, u32 n, GLenum prim) {
    if (!n) return;
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n * (GLsizeiptr)sizeof(ToolVtx), v, GL_STREAM_DRAW);
    tool_bind(vbo);
    glDrawArrays(prim, 0, (GLsizei)n);
}
static void tool_linewidth(float px) {
    static float lw = -1;
    if (lw < 0) { float r[2] = {1, 1}; glGetFloatv(0x846E /* GL_ALIASED_LINE_WIDTH_RANGE */, r); lw = r[1]; glGetError(); }
    float w = px * (float)g_res; if (w > lw) w = lw;
    glLineWidth(w > 1 ? w : 1);
}
/* the marks (stencil 1) are used by this view's tint: cleared for the next view / frame */
static void tool_unmark(void) {
    if (!g_tool_marked) return;
    g_tool_marked = false;
    batch_flush();
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);
    glScissor(S.vp[0], S.vp[1], S.vp[2], S.vp[3]);
    glStencilMask(0xFF);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    st_invalidate();
}
/* GL thread: a marker of the SnC tool (tool.c): TK_MARK_ON / OFF (the game's draws between them write stencil 1:
   the x-ray tint leaves those pixels alone - racers and objects "drawn over the tint"), TK_TINT (the tint, warnings and depth-tested overlays, at the end of
   the race camera's 3D pass), TK_TOP (overlays over everything, after the objects redrawn over the tint), TK_BEGIN3D
   (void fill; the 2D pass shown again), TK_BEGIN2D (Game UI off: the 2D pass hidden) */
void gfx_tool_draw(const ToolCam* cam) {
    tool_tick();                                               /* (also without a window: tests) */
    if (cam->kind == TK_MARK_ON || cam->kind == TK_MARK_OFF) {  /* objects kept clear of the x-ray tint (tool.c) */
        batch_flush();                                         /* (the draws so far are not marked) */
        if (cam->kind == TK_MARK_ON) {                         /* where the game's draws pass depth: stencil 1 */
            glEnable(GL_STENCIL_TEST);
            glStencilMask(0xFF);
            glStencilFunc(GL_ALWAYS, 1, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            g_tool_marked = true;
        } else glDisable(GL_STENCIL_TEST);
        return;
    }
    if (cam->kind == TK_BEGIN2D || cam->kind == TK_BEGIN3D) {
        batch_flush();
        g_tool_hide2d = cam->kind == TK_BEGIN2D;
        if (cam->kind == TK_BEGIN3D && g_tool.void_fill && !g_tool_void_done) {
            g_tool_void_done = true;                           /* the whole picture, once a frame: dark swamp green */
            glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
            glClearColor(28 / 255.0f, 40 / 255.0f, 20 / 255.0f, 1); glClear(GL_COLOR_BUFFER_BIT);
        }
        st_invalidate();
        return;
    }
    if (cam->kind == TK_TINT) g_tool_void_done = false;           /* (the next race-camera begin may fill again) */
    const ToolGeom* g = tool_geom();
    const ToolOver* ov = tool_over();
    const bool geo = g && (g_tool.tint != TINT_OFF || g->nwarn);
    const bool top = cam->kind == TK_TOP;
    const bool any = top ? cam->ndyn || (ov && (ov->ntopfill || ov->ntopline)) : geo || (ov && (ov->nfill || ov->nline));
    if (!g_gfx_gpuvtx || !any) { if (!top) tool_unmark(); return; }
    if (!g_tool_prog) {
        const char* e = getenv("SNC_TOOLFLIP");
        if (e) sscanf(e, "%f,%f,%f", &g_tool_flip[0], &g_tool_flip[1], &g_tool_flip[2]);
        GLuint vs = compile(GL_VERTEX_SHADER,
            "#version 330 core\nlayout(location = 0) in vec3 a_p; layout(location = 1) in vec4 a_c;\n"
            "uniform mat4 u_view; uniform vec4 u_p0, u_p1; uniform vec2 u_z; out vec4 v_c;\n"
            "void main() {\n"
            "  vec3 vp = (u_view * vec4(a_p, 1.0)).xyz; float cx, cy, cz, cw;\n"
            "  if (u_p1.z == 0.0) { cx = u_p0.x * vp.x + u_p0.y * vp.z; cy = u_p0.z * vp.y + u_p0.w * vp.z; cz = u_p1.x * vp.z + u_p1.y; cw = -vp.z; }\n"
            "  else { cx = u_p0.x * vp.x + u_p0.y; cy = u_p0.z * vp.y + u_p0.w; cz = u_p1.x * vp.z + u_p1.y; cw = 1.0; }\n"
            "  float zgl = 2.0 * (u_z.y * cw + u_z.x * cz) / 16777215.0 - cw;\n"
            "  gl_Position = vec4(cx, -cy, zgl, cw); v_c = a_c; }\n");
        GLuint fs = compile(GL_FRAGMENT_SHADER,
            "#version 330 core\nin vec4 v_c; out vec4 o;\nvoid main() { o = v_c; }\n");
        g_tool_prog = glCreateProgram();
        glAttachShader(g_tool_prog, vs); glAttachShader(g_tool_prog, fs);
        glLinkProgram(g_tool_prog);
        g_tu_view = glGetUniformLocation(g_tool_prog, "u_view"); g_tu_p0 = glGetUniformLocation(g_tool_prog, "u_p0");
        g_tu_p1 = glGetUniformLocation(g_tool_prog, "u_p1"); g_tu_z = glGetUniformLocation(g_tool_prog, "u_z");
        glGenVertexArrays(1, &g_tool_vao);
        glGenBuffers(5, g_tool_vbo);
    }
    batch_flush();
    if (g && g_tool_gen != g->gen) {                           /* new geometry: upload */
        g_tool_gen = g->gen;
        const ToolVtx* src[4] = {g->fill, g->lines, g->warn, g->wline};
        u32 n[4] = {g->nfill, g->nlines, g->nwarn, g->nwline};
        for (int i = 0; i < 4; i++) {
            glBindBuffer(GL_ARRAY_BUFFER, g_tool_vbo[i]);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(n[i] ? n[i] : 1) * (GLsizeiptr)sizeof(ToolVtx), src[i], GL_STATIC_DRAW);
        }
    }
    /* the view matrix: RwMatrix rows (right, up, at, pos) map world -> camera; columns of the GL matrix */
    const float* v = cam->view;
    float m[16] = {v[0] * g_tool_flip[0], v[1] * g_tool_flip[1], v[2] * g_tool_flip[2], 0,
                   v[4] * g_tool_flip[0], v[5] * g_tool_flip[1], v[6] * g_tool_flip[2], 0,
                   v[8] * g_tool_flip[0], v[9] * g_tool_flip[1], v[10] * g_tool_flip[2], 0,
                   v[12] * g_tool_flip[0], v[13] * g_tool_flip[1], v[14] * g_tool_flip[2], 1};
    float cp[3];                                               /* the camera's position (radius): -(R^T pos) */
    for (int k = 0; k < 3; k++) cp[k] = -(v[4 * k] * v[12] + v[4 * k + 1] * v[13] + v[4 * k + 2] * v[14]);
    glUseProgram(g_tool_prog);
    glUniformMatrix4fv(g_tu_view, 1, GL_FALSE, m);
    glUniform4f(g_tu_p0, xff(0x1020), xff(0x1021), xff(0x1022), xff(0x1023));
    glUniform4f(g_tu_p1, xff(0x1024), xff(0x1025), (float)gx_xf[0x1026], 0);
    glUniform2f(g_tu_z, xff(0x101C), xff(0x101F));
    glBindVertexArray(g_tool_vao);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND); glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glColorMask(1, 1, 1, 0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(S.vp[0], S.vp[1], S.vp[2], S.vp[3]);
    if (!top) {
        const bool xray = geo && g_tool.tint != TINT_OFF && g_tool.xray;
        glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
        if (xray) { glDepthMask(1); glClear(GL_DEPTH_BUFFER_BIT); } /* own depth: this view's depth cleared first */
        const bool keep = xray && g_tool_marked;                /* the marked objects stay clear of the tint */
        if (keep) {
            glEnable(GL_STENCIL_TEST); glStencilMask(0);
            glStencilFunc(GL_NOTEQUAL, 1, 0xFF); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        }
        float rad = g_tool.radius >= 2000 ? 1e30f : (float)g_tool.radius;
        for (int pass = 0; pass < 4 && geo; pass++) {
            if (pass == 0 && g_tool.tint == TINT_OFF) continue;
            if (pass == 1 && (!g_tool.outlines || g_tool.tint == TINT_OFF)) continue;
            tool_bind(g_tool_vbo[pass]);
            bool tris = pass == 0 || pass == 2;
            GLenum prim = tris ? GL_TRIANGLES : GL_LINES;
            if (tris && !xray) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-1, -2); }
            for (int rep = pass == 0 && !g_tool.stacking ? 0 : 1; rep < 2; rep++) {
                /* no overlapping tint: a depth-only pass first, then colour where the depth is that polygon's */
                if (rep == 0) { glColorMask(0, 0, 0, 0); glDepthMask(1); glDepthFunc(GL_LEQUAL); }
                else if (pass == 0 && !g_tool.stacking) { glColorMask(1, 1, 1, 0); glDepthMask(0); glDepthFunc(GL_EQUAL); }
                else glDepthMask(tris && xray ? 1 : 0);
                for (u32 i = 0; i < g->nchunks; i++) {
                    const ToolChunk* ch = &g->chunks[i];
                    float dx = ch->c[0] - cp[0], dy = ch->c[1] - cp[1], dz = ch->c[2] - cp[2];
                    float lim = rad + ch->r;
                    if (dx * dx + dy * dy + dz * dz > lim * lim) continue;
                    u32 f = pass == 0 ? ch->f0 : pass == 1 ? ch->l0 : pass == 2 ? ch->w0 : ch->wl0;
                    u32 c = pass == 0 ? ch->fn : pass == 1 ? ch->ln : pass == 2 ? ch->wn : ch->wln;
                    if (c) glDrawArrays(prim, (GLint)f, (GLsizei)c);
                }
                glDepthFunc(GL_LEQUAL); glColorMask(1, 1, 1, 0);
            }
            if (pass == 2 && g->thinn) glDrawArrays(GL_TRIANGLES, (GLint)g->thin0, (GLsizei)g->thinn);
            if (pass == 3 && g->thinln) glDrawArrays(GL_LINES, (GLint)g->thinl0, (GLsizei)g->thinln);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        if (keep) glDisable(GL_STENCIL_TEST);
        if (ov) {                                              /* trigger boxes, checkpoints...: depth-tested, no writes */
            glDepthMask(0);
            tool_stream(g_tool_vbo[4], ov->fill, ov->nfill, GL_TRIANGLES);
            tool_linewidth(1.5f);
            tool_stream(g_tool_vbo[4], ov->line, ov->nline, GL_LINES);
            glLineWidth(1);
        }
        tool_unmark();
    } else {
        glDisable(GL_DEPTH_TEST); glDepthMask(0);
        if (ov) {
            tool_stream(g_tool_vbo[4], ov->topfill, ov->ntopfill, GL_TRIANGLES);
            tool_linewidth(1.5f);
            tool_stream(g_tool_vbo[4], ov->topline, ov->ntopline, GL_LINES);
        }
        tool_linewidth(2.0f);
        tool_stream(g_tool_vbo[4], cam->dyn, cam->ndyn, GL_LINES);   /* spring rays, racer collision */
        glLineWidth(1);
    }
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(1);
    {   static int lg = -1, cnt; if (lg < 0) lg = getenv("SNC_TOOLLOG") != NULL;
        if (lg && cnt++ % 240 == 0)
            fprintf(stderr, "tool: draw kind %u gl error %04X geo %d over %u/%u top %u/%u dyn %u\n", cam->kind, glGetError(), geo,
                    ov ? ov->nfill : 0, ov ? ov->nline : 0, ov ? ov->ntopfill : 0, ov ? ov->ntopline : 0, cam->ndyn);
    }
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    st_invalidate();
}
/* the panel (overlay.cpp) over the picture about to be shown */
static void tool_present(int dw, int dh) {
    if (ovl_frame(g_win, dw, dh)) { g_vao_cur = ~0u; glBindVertexArray(g_vao); glBindBuffer(GL_ARRAY_BUFFER, g_vbo); st_invalidate(); }
}

/* frame dumps (tests): the overlay blended into the dumped picture (w x h, k = resolution scale) */
static void hud_blend_dump(u8* px, u32 w, u32 h) {
    if (!g_hud_on || !g_ui_mx || !g_hud_px) return;
    SDL_LockMutex(g_ui_mx);
    u32 x0 = (u32)(g_hud_r[0] / 640.0f * w), y0 = (u32)(g_hud_r[1] / 480.0f * h);
    u32 ww = (u32)(g_hud_r[2] / 640.0f * w), hh = (u32)(g_hud_r[3] / 480.0f * h);
    for (u32 y = 0; y < hh && y0 + y < h; y++)
        for (u32 x = 0; x < ww && x0 + x < w; x++) {
            const u8* q = g_hud_px + ((size_t)((u64)y * g_hud_h / hh) * g_hud_w + (size_t)((u64)x * g_hud_w / ww)) * 4;
            u32 a = q[3];
            if (!a) continue;
            u8* d = px + ((size_t)(y0 + y) * w + x0 + x) * 4;
            d[0] = (u8)((q[2] * a + d[0] * (255 - a)) / 255);
            d[1] = (u8)((q[1] * a + d[1] * (255 - a)) / 255);
            d[2] = (u8)((q[0] * a + d[2] * (255 - a)) / 255);
        }
    SDL_UnlockMutex(g_ui_mx);
}
static void ui_blend_dump(u8* px, u32 w, u32 h) {
    hud_blend_dump(px, w, h);
    if (!g_ui_on || !g_ui_mx) return;
    SDL_LockMutex(g_ui_mx);
    const float sc = g_ui_scale > 0.01f ? g_ui_scale : 0.01f, al = g_ui_alpha;   /* (as shown: gfx_ui_anim) */
    if (g_ui_px)
        for (u32 y = 0; y < h; y++) {
            const float v = 0.5f + (((float)y + 0.5f) / (float)h - 0.5f) / sc;
            if (v < 0.0f || v >= 1.0f) continue;
            const u8* row = g_ui_px + (size_t)(v * (float)g_ui_h) * g_ui_w * 4;
            for (u32 x = 0; x < w; x++) {
                const float u = 0.5f + (((float)x + 0.5f) / (float)w - 0.5f) * (g_ui_full ? 1.0f : g_wide) / sc;   /* (the 4:3 middle, as ui_draw) */
                if (u < 0.0f || u >= 1.0f) continue;
                const u8* q = row + (size_t)(u * (float)g_ui_w) * 4;
                u32 a = (u32)((float)q[3] * al + 0.5f);
                if (!a) continue;
                u8* d = px + ((size_t)y * w + x) * 4;
                d[0] = (u8)((q[2] * a + d[0] * (255 - a)) / 255);
                d[1] = (u8)((q[1] * a + d[1] * (255 - a)) / 255);
                d[2] = (u8)((q[0] * a + d[2] * (255 - a)) / 255);
            }
        }
    SDL_UnlockMutex(g_ui_mx);
}

/* ---- EFB copy (BP 0x52) ---- */
/* SNC_SPEEDLOG=<seconds>: a line every so often in port_log.txt saying what a picture costs - each thread's processor time,
   the whole program's, the graphics card's (GL timer queries) - to see from a player's log what limits their PC */
/* It goes to port_log.txt and to speed_log.txt, which is never overwritten (issue 2: a player's log was lost) */
u64 g_swap_ns;                                 /* time spent in showing the picture */
static bool g_spq;                                    /* a timer query runs */
static void speed_log_end(void) {                     /* before the picture is shown: the wait for the screen is not drawing */
    if (g_spq) { ((void (APIENTRY *)(GLenum))SDL_GL_GetProcAddress("glEndQuery"))(0x88BF); g_spq = false; }
}
u32 vi_get_hz(void);
static void speed_log(void) {
    static double every = -1;
    if (every < 0) { const char* e = getenv("SNC_SPEEDLOG"); every = e ? atof(e) : 0; }
    if (every <= 0) return;
    void thread_note(int); double thread_cpu_ms(int); u64 gfxq_wait_ns(void);
    typedef void (APIENTRY *PFN_Gen)(GLsizei, GLuint*);
    typedef void (APIENTRY *PFN_Begin)(GLenum, GLuint);
    typedef void (APIENTRY *PFN_End)(GLenum);
    typedef void (APIENTRY *PFN_Get)(GLuint, GLenum, u64*);
    typedef void (APIENTRY *PFN_GetI)(GLuint, GLenum, GLint*);
    static PFN_Gen gen; static PFN_Begin beg; static PFN_End end; static PFN_Get get; static PFN_GetI geti;
    static GLuint q[8];
    static u32 qn;                                        /* the query running: q[qn % 8] */
    static u64 qdone, t0, tl, worst, gpu_ns, gpu_n, n, d0, w0;
    static double c0[4];
    static u64 b0, r0, s0;
    static FILE* sf;
    const u64 now = SDL_GetTicksNS();
    if (!t0) {
        gen = (PFN_Gen)SDL_GL_GetProcAddress("glGenQueries"); beg = (PFN_Begin)SDL_GL_GetProcAddress("glBeginQuery");
        end = (PFN_End)SDL_GL_GetProcAddress("glEndQuery"); get = (PFN_Get)SDL_GL_GetProcAddress("glGetQueryObjectui64v");
        geti = (PFN_GetI)SDL_GL_GetProcAddress("glGetQueryObjectiv");
        if (!gen || !beg || !end || !get || !geti) gen = NULL;
        if (gen) { gen(8, q); beg(0x88BF /* GL_TIME_ELAPSED */, q[0]); g_spq = true; }
        t0 = tl = now; d0 = st_draws; w0 = gfxq_wait_ns(); b0 = st_batches; r0 = st_tris; s0 = g_swap_ns;
        if ((sf = fopen("speed_log.txt", "a"))) {
            const char *card = (const char*)glGetString(0x1F01 /* GL_RENDERER */), *drv = (const char*)glGetString(0x1F02 /* GL_VERSION */);
            fprintf(sf, "%cversion %s, %s method, %s, OpenGL %s, resolution %dx, aspect %.2f, vsync %d, %u Hz, %d processors%c", 10, SNC_VERSION,
                    g_gfx_gpuvtx ? "normal" : "simple", card ? card : "?", drv ? drv : "?", g_res, g_wide * 4 / 3, g_vsync_mode, vi_get_hz(),
                    SDL_GetNumLogicalCPUCores(), 10);
            fflush(sf);
        }
        for (int i = 0; i < 4; i++) c0[i] = thread_cpu_ms(i);
        return;
    }
    n++;
    if (now - tl > worst) worst = now - tl;
    tl = now;
    if (gen) {
        if (g_spq) end(0x88BF);
        qn++;
        while (qdone < qn) {                              /* (only what is ready; the oldest one when all 8 are out) */
            GLint ok = 0;
            geti(q[qdone % 8], 0x8867 /* GL_QUERY_RESULT_AVAILABLE */, &ok);
            if (!ok && qn - qdone < 8) break;
            u64 v = 0;
            get(q[qdone % 8], 0x8866 /* GL_QUERY_RESULT */, &v);
            gpu_ns += v; gpu_n++; qdone++;
        }
        beg(0x88BF, q[qn % 8]);
        g_spq = true;
    }
    const double secs = (now - t0) / 1e9;
    if (secs < every) return;
    double c[4];
    for (int i = 0; i < 4; i++) { const double v = thread_cpu_ms(i); c[i] = (v - c0[i]) / n; c0[i] = v; }
    const u64 w = gfxq_wait_ns();
    char ln[400];
    snprintf(ln, sizeof ln, "speed: %.1f fps, slowest picture %.0f ms, %.0f draws in %.0f, %.0f triangles | ms per picture: game %.1f (%.1f waiting), "
            "decode %.1f, drawing %.1f, all threads %.1f, graphics card %.3f, showing it %.1f | %s method", n / secs, worst / 1e6,
            (double)(st_draws - d0) / n, (double)(st_batches - b0) / n, (double)(st_tris - r0) / n, c[0], (w - w0) / 1e6 / n, c[1], c[2], c[3],
            gpu_n ? gpu_ns / 1e6 / gpu_n : 0.0, (g_swap_ns - s0) / 1e6 / n, g_gfx_gpuvtx ? "normal" : "simple");
    fprintf(stderr, "%s%c", ln, 10);
    if (sf) { fprintf(sf, "%s%c", ln, 10); fflush(sf); }
    b0 = st_batches; r0 = st_tris; s0 = g_swap_ns;
    t0 = now; d0 = st_draws; w0 = w; worst = n = gpu_ns = gpu_n = 0;
}

static bool strip_next(u32 v) {                            /* a further strip of the glow: nothing to copy */
    const u32 sx = gx_bp[0x49] & 0x3FF, sy = (gx_bp[0x49] >> 10) & 0x3FF, w = (gx_bp[0x4A] & 0x3FF) + 1,
              h = ((gx_bp[0x4A] >> 10) & 0x3FF) + 1, dst = (gx_bp[0x4B] & 0xFFFFFF) << 5;
    const bool strip = !(v & ((1u << 14) | (1u << 11) | (1u << 9))) && sy == 0 && w == 32 && h == 480;
    if (!strip || dst != g_strip.dst || sx != 32u * (u32)g_strip.n || !g_strip.n) {
        if (v & (1u << 14)) { g_strip.was = g_strip.n; g_strip.n = 0; if (g_strip.off > 0) g_strip.off--; }   /* (the picture's end) */
        else g_strip.n = strip && sx == 0;
        g_strip.on = false; g_strip.dst = dst;
        return false;
    }
    const bool only = st_draws - g_strip.d0 == (u64)g_strip.n;    /* (one draw per strip so far, nothing else) */
    g_strip.n++;
    if (!g_strip.on) return false;
    if (!only || !g_strip.state) { g_strip.on = false; g_strip.off = 600; return false; }
    g_strip.x = sx;
    st_copies++; st_strips++;
    return true;
}
static void efb_copy(u32 v) {
    /* gx.c gx_show_now: a picture shown at the end of its drawing, and the game's own copy of it later (dup: only its clear is left) */
    const bool early = v >> 22 & 1, dup = v >> 23 & 1;
    static bool was_early, e3d, epic;
    v &= 0x3FFFFF;
    if (!dup && strip_next(v)) return;
    batch_flush();                                           /* draws so far land in the EFB first */
    if ((v & (1u << 14)) && !dup) {                                    /* display copy: a frame boundary */
        apply_video_requests();
        if (g_prompt_tex && g_pr_mx && g_pr_seen != g_pr_gen) {   /* the prompts' device changed */
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, g_prompt_tex);
            prompt_upload(g_prompt_tex);
            st_invalidate();
            S.tex[0] = 0;
        }
    }
    u32 sx = gx_bp[0x49] & 0x3FF, sy = (gx_bp[0x49] >> 10) & 0x3FF;
    u32 w = (gx_bp[0x4A] & 0x3FF) + 1, h = ((gx_bp[0x4A] >> 10) & 0x3FF) + 1;
    const u32 k = (u32)g_res;
    st_copies++;
    if (dup) was_early = false;
    else if (v & (1u << 14)) {                              /* display copy: present */
        if (early) { e3d = g_frame_3d; epic = g_frame_pic; was_early = true; }
        else if (was_early) { g_frame_3d |= e3d; g_frame_pic |= epic; was_early = false; }   /* (something was drawn after it was shown) */
        g_last_copy[0] = sx; g_last_copy[1] = sy; g_last_copy[2] = w; g_last_copy[3] = h;
        g_gfx_frames++;
        g_tool_hide2d = g_tool_void_done = false;
        g_hud_frame = g_hud_panel = false;                   /* widescreen HUD gate: per frame */
        hud_frame_start();
        if (g_wide != 1.0f && g_frame_pic && !g_frame_3d) {   /* a loading screen: black sides (above) */
            const u32 side = (u32)((float)w * (1.0f - 1.0f / g_wide) * 0.5f);
            if (side > 0) {
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_efb);
                glEnable(GL_SCISSOR_TEST);
                glColorMask(1, 1, 1, 1);
                glClearColor(0, 0, 0, 1);
                glScissor((GLint)(sx * k), (GLint)(sy * k), (GLsizei)(side * k), (GLsizei)(h * k)); glClear(GL_COLOR_BUFFER_BIT);
                glScissor((GLint)((sx + w - side) * k), (GLint)(sy * k), (GLsizei)(side * k), (GLsizei)(h * k)); glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                st_invalidate();
            }
        }
        g_load_frame = !g_frame_3d;
        {   static int lg = -1, was = -1;                /* (tests) SNC_FASTLOADLOG=1: when Fast Loading's no-pacing starts / ends
                                                            (headless runs are never paced: the switch itself, not the time) */
            if (lg < 0) lg = getenv("SNC_FASTLOADLOG") != NULL;
            if (lg) { int quickrace_loading(void); u64 vi_fields(void); const int on = loading_fast(), why = (g_load_frame ? 1 : 0) | (quickrace_loading() ? 2 : 0);
                      if (on != was || (lg > 1 && why != lg - 2)) { was = on; lg = 2 + why; fprintf(stderr, "gfx: frame %llu field %llu: fast loading %s (no 3D %d, level loading %d)%c", (unsigned long long)g_gfx_frames, (unsigned long long)vi_fields(), on ? "on (no pacing, no vsync)" : "off (paced)", why & 1, why >> 1, 10); } } }
        g_frame_pic = g_frame_3d = false;
        static long long dump_from = -1;                /* (tests) SNC_DUMPFROM=<frame>: no dumps before it */
        if (dump_from < 0) { const char* e = getenv("SNC_DUMPFROM"); dump_from = e ? atoll(e) : 0; }
        if (g_gfx_dump_every && (long long)g_gfx_frames >= dump_from && (g_gfx_frames % (u64)g_gfx_dump_every == 0 || g_gfx_dump_force)) {
            g_gfx_dump_force = 0;
            u8* px = (u8*)malloc((size_t)w * h * k * k * 4);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels((GLint)(sx * k), (GLint)(sy * k), (GLsizei)(w * k), (GLsizei)(h * k), GL_RGBA, GL_UNSIGNED_BYTE, px);
            for (size_t i = 0; i < (size_t)w * h * k * k; i++) px[i * 4 + 3] = 255;
            ui_blend_dump(px, w * k, h * k);
            ovl_test_dump(px, w * k, h * k);
            char path[256];
            snprintf(path, sizeof path, "%s/frame_%05llu.png", getenv("SNC_DUMPDIR") ? getenv("SNC_DUMPDIR") : "trial/frames", (unsigned long long)g_gfx_frames);
            write_png(path, px, w * k, h * k);
            free(px);
        }
        if (g_win) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glDisable(GL_SCISSOR_TEST);
            present_rect(w, h);
            glColorMask(1, 1, 1, 1);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);                     /* the bars */
            glBlitFramebuffer((GLint)(sx * k), (GLint)(sy * k), (GLint)((sx + w) * k), (GLint)((sy + h) * k),
                              g_pr[0], g_pr[1] + g_pr[3], g_pr[0] + g_pr[2], g_pr[1], GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            ui_draw();                                         /* the port's menus over the picture */
            corner_hud_draw();                                 /* the FPS counter / ping (settings.c) */
            { int dw = 0, dh = 0; SDL_GetWindowSizeInPixels(g_win, &dw, &dh); tool_present(dw, dh); }
            speed_log_end();
            { vsync_apply(); void wd_stage(int, const char*); wd_stage(2, "presenting a frame (SwapWindow)"); const u64 sw0 = SDL_GetTicksNS(); SDL_GL_SwapWindow(g_win); vsync_after(); g_swap_ns += SDL_GetTicksNS() - sw0; wd_stage(2, "working"); }
            glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
        }
        speed_log();
    } else {                                               /* texture copy: keep it as a GL texture */
        g_hud_frame = true;
        u32 dst = (gx_bp[0x4B] & 0xFFFFFF) << 5;
        bool half = (v >> 9) & 1;
        static int copylog = -1;
        if (copylog < 0) { const char* e = getenv("SNC_GFXLOG"); copylog = e ? atoi(e) : 0; }
        if (copylog && g_gfx_frames + 1 == (u64)copylog)
            fprintf(stderr, "[copy] src %u %u size %u %u -> %08X half %d fmt %u (ctl %06X) stride %06X\n", sx, sy, w, h,
                    dst, half, ((v >> 4) & 7) | ((v >> 3) & 1) << 3, v, gx_bp[0x4D]);
        u32 tw = half ? (w + 1) / 2 : w, th = half ? (h + 1) / 2 : h;
        int slot = -1;
        for (int i = 0; i < 64; i++) if (g_copies[i].addr == dst || !g_copies[i].tex) { slot = i; break; }
        if (slot < 0) slot = (int)(st_copies % 64);
        EfbCopy* e = &g_copies[slot];
        e->lazy = false;
        if (!e->tex || e->w != tw || e->h != th) {
            e->fb_ok = false;
            if (e->tex) { st_forget_tex(e->tex); glDeleteTextures(1, &e->tex); }
            glGenTextures(1, &e->tex);
            glBindTexture(GL_TEXTURE_2D, e->tex);
            g_tex_params[e->tex & 0xFFFF] = 0;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)(tw * k), (GLsizei)(th * k), 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        }
        e->addr = dst; e->w = tw; e->h = th; e->gen++;
        /* blit the region (scaled) into the texture through a temporary framebuffer */
        if (!e->fb) glGenFramebuffers(1, &e->fb);            /* (its own: set up once, not at every copy) */
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->fb);
        if (!e->fb_ok) { glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->tex, 0); e->fb_ok = true; }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb);
        glDisable(GL_SCISSOR_TEST);
        static int strips = -1; if (strips < 0) { const char* se = getenv("SNC_STRIPS"); strips = !(se && *se == '0'); }
        if (strips && g_strip.n == 1 && g_strip.was == 20 && !g_strip.off) {   /* the glow's first strip: the whole screen */
            if (!g_strip.tex || g_strip.k != (int)k) {
                if (g_strip.tex) { st_forget_tex(g_strip.tex); glDeleteTextures(1, &g_strip.tex); } else glGenFramebuffers(1, &g_strip.fb);
                glGenTextures(1, &g_strip.tex);
                glBindTexture(GL_TEXTURE_2D, g_strip.tex);
                g_tex_params[g_strip.tex & 0xFFFF] = 0;
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)(640 * k), (GLsizei)(480 * k), 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_strip.fb);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_strip.tex, 0);
                g_strip.k = (int)k;
            } else glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_strip.fb);
            glBlitFramebuffer(0, 0, (GLint)(640 * k), (GLint)(480 * k), 0, 0, (GLint)(640 * k), (GLint)(480 * k), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            g_strip.on = true; g_strip.x = 0; g_strip.d0 = st_draws; e->lazy = true;
        } else {
        g_strip.d0 = st_draws;
        glBlitFramebuffer((GLint)(sx * k), (GLint)(sy * k), (GLint)((sx + w) * k), (GLint)((sy + h) * k), 0, 0,
                          (GLint)(tw * k), (GLint)(th * k), GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
    }
    if (v & (1u << 11)) {                                   /* clear the source rectangle */
        u32 bm = gx_bp[0x41], zm = gx_bp[0x40];
        glEnable(GL_SCISSOR_TEST);
        glScissor((GLint)(sx * k), (GLint)(sy * k), (GLsizei)(w * k), (GLsizei)(h * k));
        glColorMask((bm >> 3) & 1, (bm >> 3) & 1, (bm >> 3) & 1, (bm >> 4) & 1);
        glDepthMask((zm >> 4) & 1);
        u32 ar = gx_bp[0x4F], gb = gx_bp[0x50];
        glClearColor((ar & 255) / 255.0f, ((gb >> 8) & 255) / 255.0f, (gb & 255) / 255.0f, ((ar >> 8) & 255) / 255.0f);
        glClearDepth((gx_bp[0x51] & 0xFFFFFF) / 16777215.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    st_invalidate();                                       /* GL state was set directly above */
    g_gfx_dirty = true;
}

/* debug (SNC_GXCFG=1, with a debug build that writes BP 0x7D markers before display-list calls): the distinct GX
   configurations (TEV, channels, texgens, blend / z / alpha) seen at the markers, counted per marker id; printed at
   exit. Used to learn what RenderWare's pipelines set before their display lists (native renderer stage 2). */
typedef struct { u64 key; u32 id, n; u32 bp[11], cc[9], tg[9], tev[32]; } GxCfg;
static GxCfg g_cfg[512];
static int g_ncfg;
static void cfg_report(void) {
    for (int i = 0; i < g_ncfg; i++) {
        GxCfg* c = &g_cfg[i];
        u32 nst = ((c->bp[0] >> 10) & 15) + 1;
        fprintf(stderr, "CFG id %u n %u | gen %06X stages %u texgens %u | blend %06X z %06X alpha %06X fog %06X | chans %u", c->id, c->n,
                c->bp[0], nst, c->bp[0] & 15, c->bp[1], c->bp[2], c->bp[3], c->bp[4], c->cc[0] & 3);
        for (int k = 1; k < 9; k++) fprintf(stderr, " %X", c->cc[k]);
        fprintf(stderr, " | tg %u:", c->tg[0] & 15);
        for (u32 k = 1; k <= (c->tg[0] & 15) && k < 9; k++) fprintf(stderr, " %X", c->tg[k]);
        fprintf(stderr, " | order %06X %06X", c->bp[5], c->bp[6]);
        for (u32 k = 0; k < nst && k < 16; k++) fprintf(stderr, " [%06X %06X]", c->tev[2 * k], c->tev[2 * k + 1]);
        fprintf(stderr, " ksel %06X %06X%c", c->bp[7], c->bp[8], 10);
    }
}
static void cfg_note(u32 id) {
    static int on = -1;
    if (on < 0) { on = getenv("SNC_GXCFG") != NULL; if (on) atexit(cfg_report); }
    if (!on) return;
    GxCfg c = {0};
    c.id = id;
    c.bp[0] = gx_bp[0x00]; c.bp[1] = gx_bp[0x41]; c.bp[2] = gx_bp[0x40]; c.bp[3] = gx_bp[0xF3]; c.bp[4] = gx_bp[0xF2];
    c.bp[5] = gx_bp[0x28]; c.bp[6] = gx_bp[0x29]; c.bp[7] = gx_bp[0xF6]; c.bp[8] = gx_bp[0xF7];
    for (int k = 0; k < 9; k++) c.cc[k] = gx_xf[0x1009 + k];
    c.tg[0] = gx_xf[0x103F];
    for (int k = 0; k < 8; k++) c.tg[1 + k] = gx_xf[0x1040 + k];
    u32 nst = ((c.bp[0] >> 10) & 15) + 1;
    for (u32 k = 0; k < nst && k < 16; k++) { c.tev[2 * k] = gx_bp[0xC0 + 2 * k]; c.tev[2 * k + 1] = gx_bp[0xC1 + 2 * k]; }
    c.key = fnv64(&c.id, sizeof c - sizeof c.key - sizeof c.n, 0xCBF29CE484222325ull);
    for (int i = 0; i < g_ncfg; i++) if (g_cfg[i].key == c.key) { g_cfg[i].n++; return; }
    if (g_ncfg < 512) { c.n = 1; g_cfg[g_ncfg++] = c; }
}

void gfx_bp(u32 reg, u32 data) {
    if (!g_gfx_on) return;
    if (reg >= 0xE0 && reg <= 0xE7) {
        int i = (int)(reg - 0xE0) / 2;
        int (*dst)[4] = (data >> 23) & 1 ? g_konst : g_reg;
        if (!(reg & 1)) { dst[i][0] = s11(data); dst[i][3] = s11(data >> 12); }
        else { dst[i][2] = s11(data); dst[i][1] = s11(data >> 12); }
    } else if (reg == 0x52) efb_copy(data);
    else if (reg == 0x7E) {
        g_hud_paused = (data & 1) != 0;
        g_hud_views = data >> 8 & 15;                         /* (local split screen: its views) */
        static int lg = -1; if (lg < 0) lg = getenv("SNC_PAUSELOG") != NULL;   /* (tests) */
        if (lg) fprintf(stderr, "pauselog: BP 7E = %u at guest %.3f s%c", data, (double)g_m.cycles / CPU_HZ, 10);
    }
    else if (reg == 0x7F) { g_gl_view = data & 0xFF; g_gl_nviews = (data >> 8) & 0xFF; }   /* views.c marker */
    else if (reg == 0x7D) cfg_note(data);              /* gx.c: game paused (widescreen HUD gate) */
    /* (BP 0x65 TLUT loads: on the decode stage now, gfx_queue.c bp_apply - the palettes come with the textures) */
}

/* Called right before every controller poll (si.c), twice per field: first real-time pacing in window mode
   (wait while guest time is ahead of host time; Tab: fast forward), then the window / keyboard / gamepad events,
   so the game reads input sampled just before it needs it (as Dolphin throttles before its SI poll). */
static u64 g_poll_end, g_poll_wait, g_poll_late;     /* (SNC_AUDIOLOG stall breakdown) */
float g_slowmo = 1.0f;                               /* slow motion (the F1 tool's the custom character physics tab, 2026-11-26): the
                                                        game's time runs 1 / g_slowmo of real time - the same steps,
                                                        only further apart (its sound runs short meanwhile) */
static u64 g_poll_events;   /* (SNC_SPIKELOG) the last poll's time in SDL_PollEvent and the overlay's event handling */
int g_poll_later;                                    /* 1: not the field's first poll (vi.c); 2: no poll, only the window's events;
                                                        3: the game's loop top: the picture goes out, then the wait; 4: a poll after a 3: no wait */
bool gx_show_now(void);
/* WHEN THE FINISHED PICTURE GOES OUT (2026-12-29, user: "Check that controller inputs get to the game as fast as possible"): the game's
   time was kept at both polls of a field, so at 60 pictures a second the picture, made in a millisecond or two after the first
   poll, was held for ~14 ms at the second. Now it is held only as long as nearly every picture takes to make on this PC
   (the third longest of the last 128, and 0.3 ms): on a steady PC it goes out at once; where the work is uneven
   (another program, a small processor) the pictures stay as even as before. Never later than the old time. */
static u64 g_pic_t0; static u32 g_pic_ns[128], g_pic_n;
static u64 pic_hold(u64 now) {                       /* now: the picture is made; until when it is held */
    if (!g_pic_t0) return 0;
    const u64 w = now - g_pic_t0;
    g_pic_ns[g_pic_n++ % 128] = w > 1000000000ull ? 1000000000u : (u32)w;
    u32 a = 0, b = 0, c = 0;
    for (u32 i = 0; i < 128 && i < g_pic_n; i++) { const u32 v = g_pic_ns[i]; if (v > a) { c = b; b = a; a = v; } else if (v > b) { c = b; b = v; } else if (v > c) c = v; }
    { extern int g_tl_on; void tl_ev(const char*, u32); if (g_tl_on > 0) { tl_ev("holdw", (u32)(w / 1000)); tl_ev("holdc", c / 1000); } }   /* (tests) */
    return g_pic_t0 + c + 300000;
}
bool gfx_has_window(void) { return g_win != NULL; }
void gfx_poll(void) {
    if (!g_win) { if (g_poll_later == 3) gx_show_now(); return; }
    if (g_poll_later == 4) return;
    const bool top = g_poll_later == 3;
    static u64 host0, guest0;
    static float slow_was = 1.0f;
    u64 now = SDL_GetTicksNS();
    {   /* SNC_AUDIOLOG=1 (tests): host gaps over 30 ms between two polls (half a field apart at 60 Hz) */
        static int log = -1; static u64 last, lastw;
        if (log < 0) log = getenv("SNC_AUDIOLOG") != NULL;
        double slim; FILE* spikelog_file(double*); FILE* sf = spikelog_file(&slim);   /* (SNC_SPIKELOG: the same, into its file) */
        u64 gfxq_wait_ns(void); u64 w = log || sf ? gfxq_wait_ns() : 0;
        if (sf && last && now - last > (u64)(slim * 1e6)) {
            fprintf(sf, "    poll gap %.1f ms: previous poll %.1f ms (pacing wait %.1f, woke late %.1f, window events %.1f), then game work %.1f ms (%.1f of it waiting for the render threads)%c",
                    (now - last) / 1e6, (g_poll_end - last) / 1e6, g_poll_wait / 1e6, g_poll_late / 1e6, g_poll_events / 1e6, (now - g_poll_end) / 1e6, (w - lastw) / 1e6, 10);
            fflush(sf);
        }
        if (log && last && now - last > 30000000ull)
            fprintf(stderr, "audiolog: STALL %.1f ms before guest %.3f s: the previous poll %.1f ms (its pacing wait %.1f ms, "
                            "late by %.1f ms), then game work %.1f ms (%.1f ms of it waiting for the render threads)%c",
                    (now - last) / 1e6, (double)g_m.cycles / CPU_HZ, (g_poll_end - last) / 1e6, g_poll_wait / 1e6,
                    g_poll_late / 1e6, (now - g_poll_end) / 1e6, (w - lastw) / 1e6, 10);
        last = now; lastw = w; g_poll_wait = g_poll_late = 0;
    }
    u64 guest = (u64)((double)(top ? m_now() : g_m.cycles) / CPU_HZ * 1e9);
    if (!host0) { host0 = now; guest0 = guest; }
    u64 hold = 0;
    if (g_poll_later == 2) goto events;                /* (harness.c: between two slices of blocks) */
    if (g_poll_later) { hold = pic_hold(now); g_pic_t0 = 0; }
    bool show = top;                                   /* (the picture still has to go out) */
    const bool* snc_keys(void); const bool* k = snc_keys();
    bool net_rerunning(void);
    static double pace_from = -1.0;                  /* SNC_PACEFROM=<guest seconds> (tests): unpaced until then */
    if (pace_from < 0) { const char* e = getenv("SNC_PACEFROM"); pace_from = e ? atof(e) : 0.0; }
    int net_session_me(void);                        /* (online: always real time) */
    {   static int once; if (!once) { once = 1; const char* e = getenv("SNC_SLOWMO"); if (e) g_slowmo = (float)atof(e); } }   /* (tests) */
    float slow = net_session_me() >= 0 ? 1.0f : (g_slowmo < 1.0f ? 1.0f : g_slowmo > 16.0f ? 16.0f : g_slowmo);
    {   /* (2026-11-27, the user: "slow motion without having the fps drop") the game's refresh rate goes up by the slow
           factor while slow motion is on (at most 480 Hz, vi.c): its time runs slower but it draws as many frames a real
           second as before. Put back when it ends - unless something else (Options > Video, an online session) set
           the rate meanwhile; a rate set by them during slow motion becomes the new base */
        u32 vi_get_hz(void); void vi_set_hz(u32 hz);
        static u32 base_hz, set_hz;
        u32 cur = vi_get_hz();
        if (set_hz && cur != set_hz) { base_hz = cur; set_hz = 0; }      /* (changed by someone else) */
        if (slow > 1.0f) {
            if (!base_hz) base_hz = cur;
            float want = (float)base_hz * slow;
            u32 hz = want > 480.0f ? 480u : (u32)(want + 0.5f);
            if (hz != cur) vi_set_hz(hz);
            set_hz = vi_get_hz();
        } else if (base_hz) {
            if (set_hz && cur == set_hz) vi_set_hz(base_hz);
            base_hz = set_hz = 0;
        }
    }
    if (slow != slow_was) { host0 = now; guest0 = guest; slow_was = slow; }   /* (a new start at the new speed) */
    int quickrace_fast(void);                        /* (the editor's Test: no waits until the race, quickrace.c) */
    {   /* the framerate limit: the rate follows what this PC can do (ratelimit.c; not during slow motion, which sets it above) */
        void rate_tick(u64 host, u64 guest, bool off, int display_hz);
        static int dhz; static u64 at;
        if (!at || now - at > 1000000000ull) {        /* (the window may have moved to another display) */
            at = now; const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_win)); dhz = dm ? (int)(dm->refresh_rate + 0.5f) : 0;
        }
        static double rslow = -1, rfrom; if (rslow < 0) { const char* e = getenv("SNC_RATESLOW"); rslow = e ? atof(e) : 0; if (e && strchr(e, ',')) rfrom = atof(strchr(e, ',') + 1); }
        if (rslow > 0 && (double)guest / 1e9 >= rfrom) { u64 vi_fields(void); static u64 lf; if (lf != vi_fields()) { lf = vi_fields(); const u64 t1 = SDL_GetTicksNS() + (u64)(rslow * 1e6); while (SDL_GetTicksNS() < t1) __builtin_ia32_pause(); now = SDL_GetTicksNS(); } }
        if (slow <= 1.0f && g_poll_later != 1) rate_tick(now, guest, k[SDL_SCANCODE_TAB] || net_rerunning() || (double)guest / 1e9 < pace_from || quickrace_fast() || loading_fast(), dhz);
    }
    if (k[SDL_SCANCODE_TAB] || net_rerunning() || (double)guest / 1e9 < pace_from || quickrace_fast() || loading_fast()) { host0 = now; guest0 = guest; }   /* netplay re-runs: no waits */
    else {
        u64 g = (u64)((double)(guest - guest0) * slow), h = now - host0;
        if (g > h + 1000000000ull) { host0 = now; guest0 = guest; }   /* the game's clock JUMPED (another PC's game
            loaded: an online session's start): a new start, not a wait - the joining PC waited out the difference of
            the two PCs' running times (214 s in the user's test, 2026-11-22) */
        else if (g > h + 250000) {                                      /* ahead: wait until it is time */
            /* sleep to ~1 ms before the target (timer resolution 1 ms, gfx_init), then spin: a plain sleep can
               overshoot by a whole timer tick, which at two waits per field slowed the game to a crawl */
            const u64 due = host0 + g;
            u64 target = due, from = now;
            if (hold && hold < target) target = hold;
            again:
            if (target > now) for (;;) {
                u64 t = SDL_GetTicksNS();
                if (t >= target) { g_poll_wait = t - now; g_poll_late = t - target; { void rate_slept(u64); rate_slept(t - from); } break; }
                if (target - t > 1500000) { void wd_stage(int, const char*); wd_stage(0, "pacing sleep (waiting for real time)"); pace_sleep_ns(target - t - 1000000); }
                else __builtin_ia32_pause();
            }
            if (show) { show = false; from = SDL_GetTicksNS(); gx_show_now(); target = due; goto again; }   /* the picture out, then the rest of the wait */
        }
        else if (h > g + 200000000) { host0 = now; guest0 = guest; }    /* fell behind: do not try to catch up */
    }
    if (show) gx_show_now();
    if (g_poll_later != 1) g_pic_t0 = SDL_GetTicksNS();
events:
    { void rawkeys_start(void); if (g_win) rawkeys_start(); }     /* (rawkeys.c: before the first messages) */
    SDL_Event ev;
    const u64 ev0 = SDL_GetTicksNS();
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_EVENT_QUIT) exit(0);
        if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && (ev.key.mod & SDL_KMOD_ALT) &&
            (ev.key.scancode == SDL_SCANCODE_RETURN || ev.key.scancode == SDL_SCANCODE_KP_ENTER)) {
            void settings_toggle_fullscreen(void); settings_toggle_fullscreen();   /* Alt + Enter (input.c hides that Enter) */
        }
        void ovl_event(const SDL_Event* e); ovl_event(&ev);          /* the SnC tool panel (overlay.cpp) */
    }
    g_poll_end = SDL_GetTicksNS();
    g_poll_events = g_poll_end - ev0;
    { void wd_stage(int, const char*); wd_stage(0, "running the game"); }
}

void gfx_report(void) {
    if (g_gfx_on) gfxq_report();
    if (g_gfx_on) texpack_report();
    if (g_gfx_on)
        printf("renderer: %llu draws in %llu batches, %llu triangles, %llu EFB copies, %llu frames shown, %d shaders (%llu built during the game, %.0f ms)\n",
               (unsigned long long)st_draws, (unsigned long long)st_batches, (unsigned long long)st_tris,
               (unsigned long long)st_copies,
               (unsigned long long)g_gfx_frames, g_nprogs, (unsigned long long)st_progs_late, st_progs_late_ns / 1e6);
    if (g_gfx_on && g_gfx_gpuvtx)
        printf("renderer: ring: %llu segment changes, %.2f s waiting for the GPU (%llu over 2 ms)%c",
               (unsigned long long)st_ring_waits, st_ring_wait_ns / 1e9, (unsigned long long)st_ring_long, 10);
    if (g_gfx_on && g_gfx_gpuvtx)
        printf("renderer: XF blocks written %llu hot (%u bytes) / %llu cold (%u bytes); %llu draws without texture bytes\n",
               (unsigned long long)st_xf_hot, XFH_WORDS * 4, (unsigned long long)st_xf_cold, XFC_WORDS * 4,
               (unsigned long long)st_tex_noblob);
}

/* ---- the stock game's programs, built at start-up (see prog_log above) ----
   Before the first picture, with a bar ("Preparing graphics for the first start"): the driver keeps finished programs
   and hands them back in milliseconds at the next start, so the bar is shown when this PC's graphics card, driver or
   this version of the game has not built them yet (graphics_ready.txt in the game folder says what was built), or
   when it takes longer than a third of a second after all. Drivers that build several at once
   (KHR_parallel_shader_compile) get them all together and the bar runs smoothly; with others it moves once per
   program. Programs the list does not have (a mod's materials) are built when they are first drawn, as before.
   SNC_PREBUILD=0: off, 1: also without a window, 2: and one by one (tests; SNC_PREBAR=<folder>: the bar's pictures as PNGs). */
#include "gfx_proglist.h"                             /* PROGLIST[]: rows of (words | vertex cases << 16), words, and per case its words (vs_key) with their number before them; 0 */
#define PRE_MAX 1024
/* a program for skinned draws: packs with skinned models of their own need it with the general vertex program as well */
static bool pre_skinned(const u32* k) {
    u32 c = *k >> 16;
    for (k += 1 + (*k & 0xFFFF); c--; k += 1 + *k) if (k[1] & 0x80) return true;
    return false;
}
/* the row after this one */
static const u32* pre_next(const u32* k) {
    u32 c = *k >> 16;
    k += 1 + (*k & 0xFFFF);
    while (c--) k += 1 + *k;
    return k;
}
static const char* ready_file(void) { const char* e = getenv("SNC_READYFILE"); return e && *e ? e : "graphics_ready.txt"; }   /* (tests: another one) */
int uid_begin(int w, int h);
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol);
const unsigned char* uid_end(void);
/* the window's size and framebuffer; SNC_PREBAR=<folder> without a window (tests): the EFB, each picture as a PNG */
static const char* g_prebar;
static void pre_target(int* dw, int* dh) {
    if (g_win) { SDL_GetWindowSizeInPixels(g_win, dw, dh); glBindFramebuffer(GL_FRAMEBUFFER, 0); }
    else { *dw = 640 * g_res; *dh = 480 * g_res; glBindFramebuffer(GL_FRAMEBUFFER, g_efb); }
}
static void pre_rect(int x, int y, int w, int h, float r, float g, float b) {    /* window pixels, y down */
    int dw = 0, dh = 0;
    pre_target(&dw, &dh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, dh - y - h, w, h);
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}
static bool g_preagain;                               /* prepared before (graphics_ready.txt is there), and needed again */
static void pre_bar(int done, int all) {
    static GLuint tex;
    static int tw, th, tdone = -1;
    int dw = 0, dh = 0;
    pre_target(&dw, &dh);
    if (dw < 64 || dh < 48) return;
    int bw = dh * 8 / 10; if (bw > dw * 9 / 10) bw = dw * 9 / 10;
    const int bh = bw / 24, bx = (dw - bw) / 2, by = dh / 2, px = bw / 20, ew = bw / 240 + 1;
    glColorMask(1, 1, 1, 1);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ui_prog_make();
    glActiveTexture(GL_TEXTURE0);
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (tw != bw || tdone != done) {                      /* the text: above and below the bar's place */
        tw = bw; th = px * 9; tdone = done;
        if (uid_begin(tw, th)) {
            uid_text(0, 0, tw, px * 2, g_preagain ? "Preparing graphics" : "Preparing graphics for the first start", px * 6 / 5, 1, 0xFFFFFF, 1, 0);
            char count[48];
            snprintf(count, sizeof count, "%d of %d", done, all);
            uid_text(0, px * 7 / 2, tw, px * 3 / 2, count, px * 4 / 5, 0, 0xFFFFFF, 1, 0);
            uid_text(0, px * 11 / 2, tw, px * 3 / 2, g_preagain ? "The graphics driver needs this once more." : "This is only needed once.", px * 4 / 5, 0, 0xB0B0B0, 1, 0);
            uid_text(0, px * 27 / 4, tw, px * 3 / 2, "It can take a few minutes on an older PC.", px * 4 / 5, 0, 0xB0B0B0, 1, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, uid_end());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        }
    }
    const int ty = by - px * 9 / 4;
    glViewport(0, 0, dw, dh);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_ui_prog);
    glUniform1i(glGetUniformLocation(g_ui_prog, "t"), 0);
    glUniform4f(glGetUniformLocation(g_ui_prog, "r"), (float)bx / dw * 2 - 1, 1 - (float)ty / dh * 2, (float)tw / dw * 2, (float)th / dh * 2);
    glUniform4f(glGetUniformLocation(g_ui_prog, "k"), 1, 0, 0, 0);
    glBindVertexArray(g_ui_vao);
    glDrawArrays(0x0005 /* GL_TRIANGLE_STRIP */, 0, 4);
    glBindVertexArray(g_vao);
    glDisable(GL_BLEND);
    pre_rect(bx, by, bw, bh, 0.75f, 0.75f, 0.75f);
    pre_rect(bx + ew, by + ew, bw - 2 * ew, bh - 2 * ew, 0.08f, 0.08f, 0.08f);
    const int in = bw - 4 * ew, fill = all > 0 ? (int)((long long)in * done / all) : 0;
    if (fill > 0) pre_rect(bx + 2 * ew, by + 2 * ew, fill, bh - 4 * ew, 0.36f, 0.70f, 0.20f);
    if (g_win) { SDL_GL_SwapWindow(g_win); return; }
    static int shot;
    u8* pic = (u8*)malloc((size_t)dw * dh * 4);
    u8* up = (u8*)malloc((size_t)dw * dh * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    for (int y = 0; y < dh; y++) memcpy(up + (size_t)y * dw * 4, pic + (size_t)(dh - 1 - y) * dw * 4, (size_t)dw * 4);
    for (size_t i = 0; i < (size_t)dw * dh; i++) up[i * 4 + 3] = 255;
    char path[300];
    snprintf(path, sizeof path, "%s/bar_%03d_%d_of_%d.png", g_prebar, shot++, done, all);
    write_png(path, up, (u32)dw, (u32)dh);
    free(pic); free(up);
}
/* what was built last time: true when it is exactly this */
static bool ready_read(u64 id) {
    FILE* f = fopen(ready_file(), "r");
    unsigned long long v = 0;
    const bool ok = f && fscanf(f, "%16llX", &v) == 1 && v == id;
    if (f) fclose(f);
    return ok;
}
static bool g_buildonly;                              /* SNC_BUILDONLY: the patcher's run - progress lines, no picture */
static void gfx_prebuild(void) {
    const char* e = getenv("SNC_PREBUILD");
    if (g_buildonly) e = "1";
    if (e && *e ? atoi(e) <= 0 : !g_win) return;
    g_prebar = g_win ? NULL : getenv("SNC_PREBAR");
    const char* card = (const char*)glGetString(0x1F01 /* GL_RENDERER */);
    const char* drv = (const char*)glGetString(0x1F02 /* GL_VERSION */);
    if (!card) card = "?";
    if (!drv) drv = "?";
    const u64 t0 = SDL_GetTicksNS();
    static Prog* pr[PRE_MAX];                             /* the programs being built: entry; with the GPU stage: program, key */
    static GLuint gp[PRE_MAX];
    static u64 gk[PRE_MAX];
    static u8 st[PRE_MAX];                                /* still being built */
    int n = 0, all = 0, done = 0;
    u32 keep[256];
    memcpy(keep, gx_bp, sizeof keep);
    u64 id = fnv64(VS_SRC, strlen(VS_SRC), 0xCBF29CE484222325ull);
    if (g_gfx_gpuvtx) id = fnv64("gpu", 3, id);
    id = fnv64("programs 3", 10, id);                     /* (gen_vertex, gen_fragment: count up when they change) */
    bool nmodel_any(void); const bool own = g_gfx_gpuvtx && nmodel_any();
    if (own) id = fnv64(VS_GPU_SRC, strlen(VS_GPU_SRC), id);
    id = fnv64(card, strlen(card), id); id = fnv64(drv, strlen(drv), id);
    id = fnv64(PROGLIST, sizeof PROGLIST, id);
    for (const u32* k = PROGLIST; *k; k = pre_next(k)) all += 1 + (g_gfx_gpuvtx ? (int)(*k >> 16) + (own && pre_skinned(k)) : 0);
    const bool known = ready_read(id);
    { FILE* f = fopen(ready_file(), "r"); g_preagain = f != NULL; if (f) fclose(f); }
    bool shown = false, stopped = false;
    u64 last = 0;
    typedef void (APIENTRY *PFN_Threads)(GLuint);
    const bool par = !(e && atoi(e) == 2) && (SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile") || SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile"));
    if (par) {
        PFN_Threads th = (PFN_Threads)SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR");
        if (!th) th = (PFN_Threads)SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB");
        if (th) th(0xFFFFFFFFu);
    }
    int told = -1;
#define PRE_STEP(force) do { \
        const u64 now = SDL_GetTicksNS(); \
        if (g_buildonly && told != done) { told = done; fprintf(stderr, "graphics: step %d of %d%c", done, all, 10); fflush(stderr); } \
        if ((g_win || g_prebar) && (shown || !known || now - t0 > 350000000ull) && ((force) || now - last > 30000000ull)) { shown = true; pre_bar(done, all); last = SDL_GetTicksNS(); } \
        if (g_win) { SDL_PumpEvents(); if (SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED)) stopped = true; } } while (0)
    PRE_STEP(true);
    for (const u32* k = PROGLIST; *k && !stopped; k = pre_next(k)) {
        const int nk = (int)(*k & 0xFFFF), nv = g_gfx_gpuvtx ? (int)(*k >> 16) : 0;
        bool made = false;
        Prog* r = NULL;
        u32 kk[PROG_KEY_MAX];
        if (nk <= PROG_KEY_MAX) { memcpy(kk, k + 1, (size_t)nk * 4); if (!g_gfx_gpuvtx) kk[0] &= ~PROGK_FLAT; }   /* (the simple method always divides) */
        if (nk <= PROG_KEY_MAX && n + 1 + nv < PRE_MAX && prog_key_set(kk, nk)) r = prog_start(kk, nk, hash64(kk, (size_t)nk * 4, 0x12345678ull), &made);
        if (!r) { done += 1 + nv + (own && pre_skinned(k)); continue; }
        if (!made || !r->prog) done++;
        else if (par) { pr[n] = r; gp[n] = 0; st[n++] = 1; PRE_STEP(false); }
        else { prog_ready(r); done++; PRE_STEP(true); }   /* one by one: shown before each, it can take seconds */
        const u32* v = k + 1 + nk;
        const int ng = own && pre_skinned(k);
        for (int i = 0; i < nv + ng && !stopped; i++) {
            const u32* w = v + 1; const int nw = i < nv ? (int)*v : 0;    /* (the last one: the general program) */
            if (i < nv) v += 1 + *v;
            const u64 key = gp_key(r, w, nw);
            if (gp_slot(key)->prog) { done++; continue; }
            const GLuint g = gprog_start(r, w, nw);
            if (par) { pr[n] = r; gp[n] = g; gk[n] = key; st[n++] = 1; PRE_STEP(false); }
            else { gprog_ready(r, g, key); done++; PRE_STEP(true); }
        }
    }
    for (int left = n; left && !stopped;) {
        left = 0;
        for (int i = 0; i < n; i++) {
            GLint ok = 0;
            if (!st[i]) continue;
            glGetProgramiv(gp[i] ? gp[i] : pr[i]->prog, 0x91B1 /* GL_COMPLETION_STATUS */, &ok);
            if (!ok) { left++; continue; }
            if (gp[i]) gprog_ready(pr[i], gp[i], gk[i]); else prog_ready(pr[i]);
            st[i] = 0; done++;
        }
        PRE_STEP(!left);
        if (left && !stopped) SDL_Delay(1);
    }
    for (int i = 0; i < n; i++) {                         /* (closed meanwhile: every entry must be whole) */
        if (st[i]) { if (gp[i]) gprog_ready(pr[i], gp[i], gk[i]); else prog_ready(pr[i]); }
        st[i] = 0;
    }
#undef PRE_STEP
    memcpy(gx_bp, keep, sizeof keep);
    st_invalidate();
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
    const double secs = (SDL_GetTicksNS() - t0) / 1e9;
    fprintf(stderr, "graphics: %s, %s%c", card, drv, 10);
    fprintf(stderr, "graphics: %d of %d programs ready in %.2f s (%s%s)%c", done, all, secs, known ? "built before" : g_preagain ? "needed again" : "first start", par ? "" : ", one by one", 10);
    if (!known && !stopped && (g_win || (e && *e))) {
        FILE* f = fopen(ready_file(), "w");
        if (f) { fprintf(f, "%016llX%c%s%c%s%c(The graphics programs built for this graphics card: without this file the next start shows its bar again.)%c",
                         (unsigned long long)id, 10, card, 10, drv, 10, 10); fclose(f); }
    }
}

bool gfx_init(bool window) {
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return false; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    { const char* e = getenv("SNC_RES"); int k = e ? atoi(e) : 1; g_res = k >= 1 && k <= 8 ? k : 1; }
    g_wide = snc_wide_from_env();
    texpack_init();
    nmodel_init();
    /* window: 640x480 times the resolution scale, made smaller (whole steps of 640x480 then) to fit the display */
    {
        int k = g_res, bw = (int)(640 * g_wide + 0.5f);
        SDL_Rect ub;
        SDL_DisplayID d = SDL_GetPrimaryDisplay();
        if (d && SDL_GetDisplayUsableBounds(d, &ub))
            while ((bw * k > ub.w - 32 || 480 * k > ub.h - 64) && k > 1) k--;
        g_win_w = bw * k; g_win_h = 480 * k;
        if (g_res != 1) fprintf(stderr, "internal resolution %dx%d (x%d), window %dx%d\n", 640 * g_res, 528 * g_res,
                                g_res, g_win_w, g_win_h);
    }
#if defined(SNC_PLAYER)                                   /* (1.1.0: the one game build, online or not) */
    const char* title = "Shrek Smash n' Crash Racing (PC port " SNC_VERSION ")";
#else
    const char* title = "Shrek Smash n' Crash - PC port (" SNC_VERSION " dev)";
#endif
    /* SNC_WINDOW_TITLE (Play_two.cmd: two copies on one PC for online tests): added to the title */
    char title2[200];
    if (getenv("SNC_WINDOW_TITLE") && *getenv("SNC_WINDOW_TITLE")) { snprintf(title2, sizeof title2, "%s - %s", title, getenv("SNC_WINDOW_TITLE")); title = title2; }
    SDL_Window* w = SDL_CreateWindow(title, g_win_w, g_win_h,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | (window ? 0 : SDL_WINDOW_HIDDEN));
    if (!w) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return false; }
    SDL_GLContext ctx = SDL_GL_CreateContext(w);
    if (!ctx) { fprintf(stderr, "GL context: %s\n", SDL_GetError()); return false; }
    SDL_GL_SetSwapInterval(0);
    if (!window) g_hidden_win = w;
    if (window) {
        g_win = w;
        timeBeginPeriod(1);                          /* 1 ms sleep granularity for the real-time pacing */
        bool settings_fullscreen(void);
        /* SNC_WINDOWED=1: never fullscreen (two copies on one PC); SNC_WINDOW_POS=left / right: half the screen each */
        const bool windowed = getenv("SNC_WINDOWED") && atoi(getenv("SNC_WINDOWED")) > 0;
        if (settings_fullscreen() && !windowed) gfx_set_fullscreen(true);
        const char* pos = getenv("SNC_WINDOW_POS");
        if (pos && (!strcmp(pos, "left") || !strcmp(pos, "right"))) {
            SDL_Rect r;
            if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &r)) {
                const float aspect = 4.0f / 3.0f * g_wide;
                int ww = r.w / 2 - 24, hh = (int)(ww / aspect);
                if (hh > r.h - 60) { hh = r.h - 60; ww = (int)(hh * aspect); }
                SDL_SetWindowSize(w, ww, hh);
                SDL_SetWindowPosition(w, r.x + (pos[0] == 'l' ? 8 : r.w / 2 + 8), r.y + 32);
            }
        }
    }
#define LOAD(ret, name, ...) name = (ret (APIENTRY *)(__VA_ARGS__))SDL_GL_GetProcAddress(#name); \
    if (!name) { fprintf(stderr, "GL function missing: %s\n", #name); return false; }
    GLFUNCS(LOAD)
    {
        const char* e = getenv("SNC_ANISO");
        int n = e ? atoi(e) : 0;
        {                                                   /* the maximum (also for live changes, Options > Video) */
            GLfloat mx = 0;
            while (glGetError() != GL_NO_ERROR) {}
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &mx);
            g_aniso_max = glGetError() == GL_NO_ERROR ? mx : 0.0f;
        }
        if (n >= 2) {
            GLfloat mx = g_aniso_max;
            if (mx < 2.0f) fprintf(stderr, "anisotropic filtering not supported\n");
            else { g_aniso = (float)n < mx ? (float)n : mx; g_trilinear = true; }
            if (g_aniso > 1.0f) fprintf(stderr, "texture filtering: %gx anisotropic, trilinear\n", g_aniso);
        }
    }
    glGenTextures(1, &g_efb_color);
    glBindTexture(GL_TEXTURE_2D, g_efb_color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, EFB_W * g_res, EFB_H * g_res, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenRenderbuffers(1, &g_efb_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, g_efb_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, EFB_W * g_res, EFB_H * g_res);
    glGenFramebuffers(1, &g_efb);
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_efb_color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_efb_depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "EFB incomplete\n"); return false; }
    glClearColor(0, 0, 0, 1); glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    g_vs = compile(GL_VERTEX_SHADER, VS_SRC);
    glGenVertexArrays(1, &g_vao);
    glBindVertexArray(g_vao);
    glGenBuffers(1, &g_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(16u << 20), NULL, GL_STREAM_DRAW);
    glGenBuffers(1, &g_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);                  /* part of the VAO */
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(8u << 20), NULL, GL_STREAM_DRAW);
    GLsizei stride = sizeof(GfxVertex);
    glVertexAttribPointer(0, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, pos));
    glVertexAttribPointer(1, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, col[0]));
    glVertexAttribPointer(2, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, col[1]));
    for (int i = 0; i < 8; i++) glVertexAttribPointer(3 + i, 3, GL_FLOAT, 0, stride, (void*)(offsetof(GfxVertex, tex) + i * 12));
    for (int i = 0; i < 11; i++) glEnableVertexAttribArray((GLuint)i);
    g_rgba = (u8*)malloc(1024 * 1024 * 4);
    /* the ring (above): both vertex stages write their vertices there */
    p_glBufferStorage = (PFN_BufferStorage)SDL_GL_GetProcAddress("glBufferStorage");
    if (p_glBufferStorage && !getenv("SNC_NORING")) {
        glGenBuffers(1, &g_ring);
        glBindBuffer(GL_ARRAY_BUFFER, g_ring);
        const GLbitfield fl = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        p_glBufferStorage(GL_ARRAY_BUFFER, (GLsizeiptr)RING_SIZE, NULL, fl);
        g_ring_ptr = (u8*)glMapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)RING_SIZE, fl);
        if (!g_ring_ptr) { fprintf(stderr, "[gfx] persistent ring: map failed%c", 10); g_ring = 0; }
        else {
            glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &g_ubo_align);
            if (g_ubo_align < 16) g_ubo_align = 256;
            glGenVertexArrays(1, &g_vao3);
            glBindVertexArray(g_vao3);
            glBindBuffer(GL_ARRAY_BUFFER, g_ring);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ring);
            glVertexAttribPointer(0, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, pos));
            glVertexAttribPointer(1, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, col[0]));
            glVertexAttribPointer(2, 4, GL_FLOAT, 0, stride, (void*)offsetof(GfxVertex, col[1]));
            for (int i = 0; i < 8; i++) glVertexAttribPointer(3 + i, 3, GL_FLOAT, 0, stride, (void*)(offsetof(GfxVertex, tex) + i * 12));
            for (int i = 0; i < 11; i++) glEnableVertexAttribArray((GLuint)i);
            glBindVertexArray(g_vao);
        }
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    }
    {   /* GPU vertex stage (native renderer stage 1) */
        /* default on where persistently mapped buffers exist (the upload fallback is slower than the CPU stage);
           SNC_GPUVTX=0 keeps the CPU stage, SNC_GPUVTX=1 forces the GPU stage */
        const char* e = getenv("SNC_GPUVTX");
        g_gfx_gpuvtx = e ? atoi(e) != 0 : SDL_GL_GetProcAddress("glBufferStorage") != NULL;
        if (g_gfx_gpuvtx) {
            glGenVertexArrays(1, &g_vao2);
            glBindVertexArray(g_vao2);
            glGenBuffers(1, &g_vbo2);
            glBindBuffer(GL_ARRAY_BUFFER, g_vbo2);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(32u << 20), NULL, GL_STREAM_DRAW);
            glGenBuffers(1, &g_ibo2);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo2);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(8u << 20), NULL, GL_STREAM_DRAW);
            GLsizei rs = sizeof(GfxRawVertex);
            glVertexAttribPointer(0, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, pos));
            glVertexAttribPointer(1, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, nrm));
            for (int i = 0; i < 4; i++)
                glVertexAttribPointer((GLuint)(2 + i), 4, GL_FLOAT, 0, rs, (void*)(offsetof(GfxRawVertex, tex) + (size_t)i * 16));
            glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, 1, rs, (void*)offsetof(GfxRawVertex, col[0]));
            glVertexAttribPointer(7, 4, GL_UNSIGNED_BYTE, 1, rs, (void*)offsetof(GfxRawVertex, col[1]));
            for (int i = 0; i < 3; i++)
                glVertexAttribIPointer((GLuint)(8 + i), 4, GL_UNSIGNED_BYTE, rs, (void*)(offsetof(GfxRawVertex, midx) + (size_t)i * 4));
            glVertexAttribIPointer(11, 4, GL_UNSIGNED_BYTE, rs, (void*)offsetof(GfxRawVertex, bones));
            glVertexAttribIPointer(12, 4, GL_UNSIGNED_BYTE, rs, (void*)offsetof(GfxRawVertex, weights));
            for (int i = 0; i < 13; i++) glEnableVertexAttribArray((GLuint)i);
            if (g_ring) {
                {
                    /* the GPU VAO reads vertices and indices from the ring */
                    glBindBuffer(GL_ARRAY_BUFFER, g_ring);
                    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ring);
                    for (int i = 0; i < 11; i++) {
                        GLsizei rs = sizeof(GfxRawVertex);
                        if (i == 0) glVertexAttribPointer(0, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, pos));
                        else if (i == 1) glVertexAttribPointer(1, 3, GL_FLOAT, 0, rs, (void*)offsetof(GfxRawVertex, nrm));
                        else if (i < 6) glVertexAttribPointer((GLuint)i, 4, GL_FLOAT, 0, rs, (void*)(offsetof(GfxRawVertex, tex) + (size_t)(i - 2) * 16));
                        else if (i < 8) glVertexAttribPointer((GLuint)i, 4, GL_UNSIGNED_BYTE, 1, rs, (void*)(offsetof(GfxRawVertex, col) + (size_t)(i - 6) * 4));
                        else glVertexAttribIPointer((GLuint)i, 4, GL_UNSIGNED_BYTE, rs, (void*)(offsetof(GfxRawVertex, midx) + (size_t)(i - 8) * 4));
                    }
                    glVertexAttribIPointer(11, 4, GL_UNSIGNED_BYTE, (GLsizei)sizeof(GfxRawVertex), (void*)offsetof(GfxRawVertex, bones));
                    glVertexAttribIPointer(12, 4, GL_UNSIGNED_BYTE, (GLsizei)sizeof(GfxRawVertex), (void*)offsetof(GfxRawVertex, weights));
                }
            }
            glGenBuffers(1, &g_ubo);
            glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
            glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)(XFH_WORDS * 4), NULL, GL_DYNAMIC_DRAW);
            glBindBufferBase(GL_UNIFORM_BUFFER, 0, g_ubo);
            glGenBuffers(1, &g_ubo_c);
            glBindBuffer(GL_UNIFORM_BUFFER, g_ubo_c);
            glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)(XFC_WORDS * 4), NULL, GL_DYNAMIC_DRAW);
            glBindBufferBase(GL_UNIFORM_BUFFER, 2, g_ubo_c);
            glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
            {   /* binding 1 (skinning palette) holds a zeroed buffer until the first character's palette */
                static u8 zero[256 * 16 * 4];
                glGenBuffers(1, &g_skin_ubo);
                glBindBuffer(GL_UNIFORM_BUFFER, g_skin_ubo);
                glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)sizeof zero, zero, GL_DYNAMIC_DRAW);
                glBindBufferBase(GL_UNIFORM_BUFFER, 1, g_skin_ubo);
                glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
            }
            glBindVertexArray(g_vao);
            glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
            fprintf(stderr, "GPU vertex stage on (3D draws: transform, lighting and texgen in the vertex shader)%c", 10);
        }
    }
    gfx_prebuild();                                         /* the programs, with a bar the first time */
    if (g_buildonly) return true;
    g_gfx_on = true;
    void gfxq_start(SDL_Window* w, SDL_GLContext ctx);
    gfxq_start(w, ctx);                                     /* render thread takes the GL context */
    return true;
}

/* harness.c SNC_BUILDONLY */
bool gfx_build_only(void) {
    g_buildonly = true;
    const bool ok = gfx_init(false);
    g_gfx_on = false;
    if (ok) glFinish();
    SDL_Quit();                                          /* (the context closed in order: drivers write their store then) */
    return ok;
}

#include "snap.h"
void gfx_snap(Snap* s) { SNAP(s, g_reg); SNAP(s, g_konst); SNAP(s, g_gfx_frames); }

/* gfx_queue.c R_PRESENT (GL thread): the EFB's last picture (dimmed by the overlay's panel) + the port's overlay,
   presented again while the game thread waits */
void gfx_present_again(void) {
    if (!g_last_copy[2]) return;
    const u32 k = (u32)g_res, sx = g_last_copy[0], sy = g_last_copy[1], w = g_last_copy[2], h = g_last_copy[3];
    if (g_gfx_dump_every) {                               /* tests (SNC_DUMP): these frames too, with the overlay */
        static u32 n;
        u8* px = (u8*)malloc((size_t)w * h * k * k * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels((GLint)(sx * k), (GLint)(sy * k), (GLsizei)(w * k), (GLsizei)(h * k), GL_RGBA, GL_UNSIGNED_BYTE, px);
        for (size_t i = 0; i < (size_t)w * h * k * k; i++) px[i * 4 + 3] = 255;
        ui_blend_dump(px, w * k, h * k);
        char path[256];
        snprintf(path, sizeof path, "%s/present_%04u.png", getenv("SNC_DUMPDIR") ? getenv("SNC_DUMPDIR") : "trial/frames", n++);
        write_png(path, px, w * k, h * k);
        free(px);
    }
    if (!g_win) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    present_rect(w, h);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer((GLint)(sx * k), (GLint)(sy * k), (GLint)((sx + w) * k), (GLint)((sy + h) * k),
                      g_pr[0], g_pr[1] + g_pr[3], g_pr[0] + g_pr[2], g_pr[1], GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ui_draw();
    corner_hud_draw();
    { int dw = 0, dh = 0; SDL_GetWindowSizeInPixels(g_win, &dw, &dh); tool_present(dw, dh); }
    { vsync_apply(); void wd_stage(int, const char*); wd_stage(2, "presenting a frame (SwapWindow)"); SDL_GL_SwapWindow(g_win); vsync_after(); wd_stage(2, "working"); }
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb);
}
