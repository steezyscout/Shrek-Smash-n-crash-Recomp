// SnC Track Editor (snc_pc/docs/LEVEL_EDITOR_PLAN.md), Phase 1: a first drivable track, several roads.
//   - the fixed, simple layout of plan 4.15: tool bar, tool options (left), checks + library (right), status bar;
//   - the usual editor camera: right mouse = look + WASD / Q E (Shift faster), middle mouse = pan, wheel = in / out,
//     F = focus, Tab = top-down map view;
//   - File: new / open / save / save as / export; undo / redo (Ctrl+Z / Ctrl+Y), Ctrl+S;
//   - Road tool: any number of roads (one closed road is the race route); click the ground to add points, click the
//     first point to close a loop, drag points, click the road of a closed loop to add a point there, Delete removes
//     the selected point; a point placed on another road joins the two; per-road width, height per point, laps,
//     scenery; the roads drawn as the exporter will build them (track.h build_net = tools/trackroads.py), the start
//     line and direction;
//   - checks in plain words (problems, warnings, notes; only problems stop Test and Export);
//   - Export: the track pack into a folder (e.g. the PC port's mods); Test (F5): a quick export into the editor's
//     test_mods and the PC port started straight into a race on it (SNC_QUICKRACE), in its own window, with a pad;
//   - "Get game assets" (Phase 0): the library of the player's own game.
// Portable: editor.ini, cache/, test_mods/ and projects/ sit next to the program.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "track.h"
#include "ground.h"
#include "colcheck.h"                                   // (the F1 tool's collision checks: the collision view)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <functional>
#include <set>
#include <mutex>
#include <string>
#include <vector>

// ---------------------------------------------------------------- GL 3.3 functions (SDL_GL_GetProcAddress)
#define GLF(X)                                                                                                      \
    X(PFNGLGENBUFFERSPROC, GenBuffers) X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBUFFERDATAPROC, BufferData)            \
    X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays)                               \
    X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays)                     \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)   \
    X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLCOMPILESHADERPROC, CompileShader) \
    X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, CreateProgram) \
    X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) X(PFNGLUSEPROGRAMPROC, UseProgram)      \
    X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) X(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv)                   \
    X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation)                                 \
    X(PFNGLUNIFORM4FPROC, Uniform4f) X(PFNGLUNIFORM3FPROC, Uniform3f) X(PFNGLUNIFORM2FPROC, Uniform2f)                                                    \
    X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) X(PFNGLACTIVETEXTUREPROC, ActiveTexture)                                 \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer)                           \
    X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer)                       \
    X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer)
static struct {
#define X(T, n) T n;
    GLF(X)
#undef X
} G;
static bool gl_load() {
#define X(T, n) G.n = (T)SDL_GL_GetProcAddress("gl" #n); if (!G.n) { SDL_Log("missing gl%s", #n); return false; }
    GLF(X)
#undef X
    return true;
}

// ---------------------------------------------------------------- small math (column-major 4x4, as GL)
struct M4 { float m[16]; };
static M4 mul(const M4& a, const M4& b) {
    M4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
// (x negated: the race shows game space mirrored - the level model is stored with x = -x and drawn by a right-handed
// camera - so the editor shows it the same way; screen right is -basis().s; 2026-11-30, it was mirrored before)
static M4 perspective(float fovy, float aspect, float n, float f) {
    M4 r{}; float t = 1.0f / tanf(fovy / 2);
    r.m[0] = -t / aspect; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1; r.m[14] = 2 * f * n / (n - f);
    return r;
}
static void basis(const float* fwd, float* s, float* u) {     // right and up of a view direction (world up +Y)
    float up[3] = {0, 1, 0};
    s[0] = fwd[1] * up[2] - fwd[2] * up[1]; s[1] = fwd[2] * up[0] - fwd[0] * up[2]; s[2] = fwd[0] * up[1] - fwd[1] * up[0];
    float l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    if (l < 1e-6f) { s[0] = 1; s[1] = 0; s[2] = 0; l = 1; }
    for (int k = 0; k < 3; k++) s[k] /= l;
    u[0] = s[1] * fwd[2] - s[2] * fwd[1]; u[1] = s[2] * fwd[0] - s[0] * fwd[2]; u[2] = s[0] * fwd[1] - s[1] * fwd[0];
}
static M4 look_at(const float* eye, const float* fwd) {
    float s[3], u[3]; basis(fwd, s, u);
    M4 r{};
    r.m[0] = s[0]; r.m[4] = s[1]; r.m[8] = s[2];
    r.m[1] = u[0]; r.m[5] = u[1]; r.m[9] = u[2];
    r.m[2] = -fwd[0]; r.m[6] = -fwd[1]; r.m[10] = -fwd[2];
    r.m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    r.m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    r.m[14] = fwd[0] * eye[0] + fwd[1] * eye[1] + fwd[2] * eye[2];
    r.m[15] = 1;
    return r;
}

// ---------------------------------------------------------------- shaders
static GLuint shader(const char* vs, const char* fs) {
    auto one = [](GLenum k, const char* src) {
        GLuint s = G.CreateShader(k);
        G.ShaderSource(s, 1, &src, nullptr);
        G.CompileShader(s);
        GLint ok = 0; G.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char log[1024]; G.GetShaderInfoLog(s, sizeof log, nullptr, log); SDL_Log("shader: %s", log); }
        return s;
    };
    GLuint p = G.CreateProgram();
    G.AttachShader(p, one(GL_VERTEX_SHADER, vs));
    G.AttachShader(p, one(GL_FRAGMENT_SHADER, fs));
    G.BindAttribLocation(p, 0, "a_pos"); G.BindAttribLocation(p, 1, "a_uv"); G.BindAttribLocation(p, 2, "a_col");
    G.LinkProgram(p);
    return p;
}
static const char* VS_LINE = "#version 330\nin vec3 a_pos; in vec4 a_col; uniform mat4 u_mvp; out vec4 v_col;\n"
                             "void main(){ gl_Position = u_mvp * vec4(a_pos, 1.0); v_col = a_col; }\n";
static const char* FS_LINE = "#version 330\nin vec4 v_col; out vec4 o; void main(){ o = v_col; }\n";
static const char* VS_MESH = "#version 330\nin vec3 a_pos; in vec2 a_uv; in vec4 a_col; uniform mat4 u_mvp; uniform vec4 u_clip; uniform mat4 u_model; out vec2 v_uv; out vec4 v_col; out float v_d; out vec3 v_wp;\n"
                             "void main(){ gl_Position = u_mvp * vec4(a_pos, 1.0); v_uv = a_uv; v_col = a_col; v_d = gl_Position.w; v_wp = (u_model * vec4(a_pos, 1.0)).xyz;\n"
                             "  gl_ClipDistance[0] = dot(vec4(a_pos, 1.0), u_clip); }\n";
// u_fog: the fog's colour and (a) on/off; u_fogr: where it starts and is full (the track's sky, light and fog)
static const char* FS_MESH = "#version 330\nin vec2 v_uv; in vec4 v_col; in float v_d; uniform sampler2D u_tex; uniform int u_has_tex; uniform int u_va;\n"
                             "uniform vec4 u_fog; uniform vec2 u_fogr; uniform vec4 u_over; uniform vec4 u_over2; out vec4 o;\n"
                             "in vec3 v_wp; uniform vec3 u_eye; uniform vec3 u_ctr; uniform int u_over_auto;\n"
                             "void main(){ vec4 t = u_has_tex != 0 ? texture(u_tex, v_uv) : vec4(0.8, 0.8, 0.8, 1.0);\n"
                             "  if (t.a < 0.4) discard; o = vec4(t.rgb * min(v_col.rgb * 1.25, vec3(1.0)), u_va != 0 ? v_col.a : 1.0);\n"
                             "  float f = clamp((v_d - u_fogr.x) / max(1.0, u_fogr.y - u_fogr.x), 0.0, 1.0) * u_fog.a; o.rgb = mix(o.rgb, u_fog.rgb, f);\n"
                             "  if (u_over.a > 0.0) { bool fs = gl_FrontFacing;\n"
                             "    if (u_over_auto != 0) { vec3 n = cross(dFdx(v_wp), dFdy(v_wp)); fs = dot(n, u_eye - v_wp) * dot(n, v_wp - u_ctr) > 0.0; }\n"
                             "    o.rgb = mix(o.rgb, fs ? u_over.rgb : u_over2.rgb, u_over.a); } }\n";

// ---------------------------------------------------------------- lines and flat triangles
struct LVtx { float p[3]; uint8_t c[4]; };
struct MVtx { float p[3]; float uv[2]; uint8_t c[4]; };          // = the .sncm vertex (24 bytes)
struct Lines {
    GLuint vao = 0, vbo = 0; int n = 0;
    void upload(const std::vector<LVtx>& v) {
        if (!vao) { G.GenVertexArrays(1, &vao); G.GenBuffers(1, &vbo); }
        G.BindVertexArray(vao); G.BindBuffer(GL_ARRAY_BUFFER, vbo);
        G.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(LVtx)), v.data(), GL_DYNAMIC_DRAW);
        G.EnableVertexAttribArray(0); G.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LVtx), (void*)0);
        G.EnableVertexAttribArray(2); G.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(LVtx), (void*)12);
        n = (int)v.size();
    }
    void upload(const CcBuf& b) {                        // (the collision view: colcheck.c's buffers, CcVtx = LVtx)
        if (!vao) { G.GenVertexArrays(1, &vao); G.GenBuffers(1, &vbo); }
        G.BindVertexArray(vao); G.BindBuffer(GL_ARRAY_BUFFER, vbo);
        G.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(b.n * sizeof(LVtx)), b.v, GL_DYNAMIC_DRAW);
        G.EnableVertexAttribArray(0); G.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LVtx), (void*)0);
        G.EnableVertexAttribArray(2); G.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(LVtx), (void*)12);
        n = (int)b.n;
    }
};
static_assert(sizeof(CcVtx) == sizeof(LVtx), "CcVtx = LVtx");
struct Tris {
    GLuint vao = 0, vbo = 0; int n = 0;
    void upload(const std::vector<MVtx>& v) {
        if (!vao) { G.GenVertexArrays(1, &vao); G.GenBuffers(1, &vbo); }
        G.BindVertexArray(vao); G.BindBuffer(GL_ARRAY_BUFFER, vbo);
        G.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(MVtx)), v.data(), GL_DYNAMIC_DRAW);
        G.EnableVertexAttribArray(0); G.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
        G.EnableVertexAttribArray(1); G.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, (void*)12);
        G.EnableVertexAttribArray(2); G.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, 24, (void*)20);
        n = (int)v.size();
    }
};
static void line(std::vector<LVtx>& v, float x0, float y0, float z0, float x1, float y1, float z1, uint32_t rgba) {
    LVtx a{{x0, y0, z0}, {uint8_t(rgba >> 24), uint8_t(rgba >> 16), uint8_t(rgba >> 8), uint8_t(rgba)}}, b = a;
    b.p[0] = x1; b.p[1] = y1; b.p[2] = z1;
    v.push_back(a); v.push_back(b);
}
static void box(std::vector<LVtx>& v, const float* lo, const float* hi, uint32_t c) {
    float x[2] = {lo[0], hi[0]}, y[2] = {lo[1], hi[1]}, z[2] = {lo[2], hi[2]};
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) {
        line(v, x[0], y[i], z[j], x[1], y[i], z[j], c);
        line(v, x[i], y[0], z[j], x[i], y[1], z[j], c);
        line(v, x[i], y[j], z[0], x[i], y[j], z[1], c);
    }
}
static void quad(std::vector<MVtx>& v, const V3& a, const V3& b, const V3& c, const V3& d, uint32_t rgba) {
    MVtx q[4];
    const V3* p[4] = {&a, &b, &c, &d};
    for (int i = 0; i < 4; i++) { q[i] = MVtx{{p[i]->x, p[i]->y, p[i]->z}, {0, 0}, {uint8_t(rgba >> 24), uint8_t(rgba >> 16), uint8_t(rgba >> 8), 255}}; }
    v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]);
}
static void quad_a(std::vector<MVtx>& v, const V3& a, const V3& b, const V3& c, const V3& d, uint32_t rgba) {   // keeps its alpha
    quad(v, a, b, c, d, rgba);
    for (size_t i = v.size() - 6; i < v.size(); i++) v[i].c[3] = uint8_t(rgba);
}
static std::vector<MVtx> g_ztris;                    // see-through zone faces (water, respawn boxes): drawn last, no depth writes
static std::map<std::string, std::vector<MVtx>> g_plain_tex;   // plain pieces with a game texture ("retex" top / side): png -> faces
static const float PIECE_RETEX_TILE = 8;             // ... its size, units a repeat (trackbuild PIECE_RETEX_TILE)
// a face lit as the houses are (trackbake's sun on its normal, either side), uv / PIECE_RETEX_TILE
static void lit_quad(std::vector<MVtx>& v, const V3& a, const V3& b, const V3& c, const V3& d, const float uv[4][2], float sw = 1, float sl = 1) {
    static const float sun[3] = {0, 0.5f / 1.00349f, 0.87f / 1.00349f};
    const float u[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, w[3] = {d.x - a.x, d.y - a.y, d.z - a.z};
    const float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    const float ln = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-6f, ndl = fabsf((n[0] * sun[0] + n[1] * sun[1] + n[2] * sun[2]) / ln);
    const uint8_t cr = (uint8_t)std::min(255.0f, 50 + 352 * ndl * 0.5f), cg = (uint8_t)std::min(255.0f, 57 + 272 * ndl * 0.5f), cb = (uint8_t)std::min(255.0f, 85 + 204 * ndl * 0.5f);
    const V3* p[4] = {&a, &b, &c, &d}; MVtx q[4];
    for (int i = 0; i < 4; i++) q[i] = MVtx{{p[i]->x, p[i]->y, p[i]->z}, {uv[i][0] / (PIECE_RETEX_TILE * sw), uv[i][1] / (PIECE_RETEX_TILE * sl)}, {cr, cg, cb, 255}};
    v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]);
}

// ---------------------------------------------------------------- textures (PNG through SDL)
static GLuint load_png(const std::string& path) {
    SDL_Surface* s = SDL_LoadPNG(path.c_str());
    if (!s) return 0;
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    if (!c) return 0;
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, c->w, c->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, c->pixels);
    G.GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    SDL_DestroySurface(c);
    return t;
}

// ---------------------------------------------------------------- files
static bool read_text(const std::string& path, std::string& out) {
    FILE* f = fopen(path.c_str(), "rb"); if (!f) return false;
    char buf[65536]; size_t n; out.clear();
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f); return true;
}
static bool write_text(const std::string& path, const std::string& s) {
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(tmp.c_str()); return false; }
    return SDL_RenamePath(tmp.c_str(), path.c_str());
}
static bool file_exists(const std::string& p) { SDL_PathInfo i; return SDL_GetPathInfo(p.c_str(), &i) && i.type == SDL_PATHTYPE_FILE; }
static bool dir_exists(const std::string& p) { SDL_PathInfo i; return SDL_GetPathInfo(p.c_str(), &i) && i.type == SDL_PATHTYPE_DIRECTORY; }
static std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> o; size_t a = 0;
    for (;;) { size_t b = s.find(d, a); o.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a)); if (b == std::string::npos) break; a = b + 1; }
    return o;
}
// a folder and everything in it (only used inside the editor's own test_mods)
static void remove_tree(const std::string& dir) {
    std::vector<std::string> names;
    SDL_EnumerateDirectory(dir.c_str(), [](void* u, const char* d, const char* f) -> SDL_EnumerationResult {
        ((std::vector<std::string>*)u)->push_back(std::string(d) + f); return SDL_ENUM_CONTINUE; }, &names);
    for (auto& n : names) { if (dir_exists(n)) remove_tree(n); else SDL_RemovePath(n.c_str()); }
    SDL_RemovePath(dir.c_str());
}

// ---------------------------------------------------------------- the asset cache (tools/assetcache.py)
struct Asset { std::string id, kind, cat, name, mesh, thumb, source; int tris = 0; float lo[3]{}, hi[3]{}; };
struct Mesh {                                            // .sncm: see assetcache.py write_sncm
    GLuint vao = 0, vbo = 0, ibo = 0;
    struct Part { uint32_t first, count; GLuint tex; std::string key; };   // key: its texture's name (an object's "retex")
    std::vector<Part> parts;
    float lo[3]{1e30f, 1e30f, 1e30f}, hi[3]{-1e30f, -1e30f, -1e30f};
    std::vector<float> cp; std::vector<uint32_t> ci; std::vector<std::string> ptex;   // (the eye dropper: corners, triangles, each part's "tex/<level>/<name>.png")
    void free_gl() { if (vao) { G.DeleteVertexArrays(1, &vao); G.DeleteBuffers(1, &vbo); G.DeleteBuffers(1, &ibo); } vao = 0; parts.clear(); cp.clear(); ci.clear(); ptex.clear(); }
};
static std::string g_exe_dir, g_cache, g_port, g_status = "Welcome.";
static std::vector<Asset> g_assets;
static std::vector<std::string> g_cats;
static std::map<std::string, GLuint> g_thumbs, g_texcache;
static std::map<std::string, std::string> g_alias;      // aliases.txt
static void load_moods();                                // (sky, light and fog: below)
static void load_materials();                            // (the collision view's: below)
static void load_assets() {
    g_assets.clear(); g_cats.clear();
    std::string t;
    if (!read_text(g_cache + "/assets.txt", t)) return;
    for (const std::string& ln : split(t, '\n')) {
        if (ln.empty() || ln[0] == '#') continue;
        auto f = split(ln, '\t');
        if (f.size() < 9) continue;
        Asset a{f[0], f[1], f[2], f[3], f[4], f[5], f[6], atoi(f[7].c_str())};
        sscanf(f[8].c_str(), "%f %f %f %f %f %f", &a.lo[0], &a.lo[1], &a.lo[2], &a.hi[0], &a.hi[1], &a.hi[2]);
        if (std::find(g_cats.begin(), g_cats.end(), a.cat) == g_cats.end()) g_cats.push_back(a.cat);
        g_assets.push_back(a);
    }
    load_moods();
    load_materials();
    g_alias.clear();                                     // (pieces left out as duplicates: the listed one with their mesh)
    if (read_text(g_cache + "/aliases.txt", t))
        for (const std::string& ln : split(t, '\n')) { auto f = split(ln, '\t'); if (f.size() >= 2 && !ln.empty() && ln[0] != '#') g_alias[f[0]] = f[1]; }
    std::sort(g_cats.begin(), g_cats.end(), [](const std::string& a, const std::string& b) {
        bool sa = a.rfind("Scenery", 0) == 0, sb = b.rfind("Scenery", 0) == 0;
        return sa != sb ? !sa : a < b;
    });
}
static bool load_mesh(const Asset& a, Mesh& m, const std::string& base = g_cache) {
    m.free_gl();
    std::string d;
    if (!read_text(base + "/" + a.mesh, d) || d.size() < 20 || memcmp(d.data(), "SNCM", 4)) return false;
    uint32_t hdr[4]; memcpy(hdr, d.data() + 4, 16);
    uint32_t nv = hdr[1], ni = hdr[2], nm = hdr[3];
    size_t need = 20 + (size_t)nv * 24 + (size_t)ni * 4 + (size_t)nm * 104;
    if (hdr[0] != 1 || d.size() < need) return false;
    const char* vp = d.data() + 20; const char* ip = vp + (size_t)nv * 24; const char* mp = ip + (size_t)ni * 4;
    for (int k = 0; k < 3; k++) { m.lo[k] = 1e30f; m.hi[k] = -1e30f; }
    m.cp.resize((size_t)nv * 3); m.ci.resize(ni); if (ni) memcpy(m.ci.data(), ip, (size_t)ni * 4);
    for (uint32_t i = 0; i < nv; i++) {
        float p[3]; memcpy(p, vp + 24 * i, 12);
        for (int k = 0; k < 3; k++) { m.lo[k] = std::min(m.lo[k], p[k]); m.hi[k] = std::max(m.hi[k], p[k]); m.cp[(size_t)i * 3 + k] = p[k]; }
    }
    G.GenVertexArrays(1, &m.vao); G.GenBuffers(1, &m.vbo); G.GenBuffers(1, &m.ibo);
    G.BindVertexArray(m.vao);
    G.BindBuffer(GL_ARRAY_BUFFER, m.vbo); G.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nv * 24, vp, GL_STATIC_DRAW);
    G.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo); G.BufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ni * 4, ip, GL_STATIC_DRAW);
    G.EnableVertexAttribArray(0); G.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
    G.EnableVertexAttribArray(1); G.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, (void*)12);
    G.EnableVertexAttribArray(2); G.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, 24, (void*)20);
    for (uint32_t k = 0; k < nm; k++) {
        uint32_t fc[2]; memcpy(fc, mp + 104 * k, 8);
        char tex[97] = {0}; memcpy(tex, mp + 104 * k + 8, 96);
        GLuint t = 0;
        std::string key;
        if (tex[0]) {
            const std::string tp = base + "/" + tex;
            auto it = g_texcache.find(tp);
            if (it == g_texcache.end()) it = g_texcache.emplace(tp, load_png(tp)).first;
            t = it->second;
            key = tex; key = key.substr(key.rfind('/') + 1); if (key.size() > 4 && key.compare(key.size() - 4, 4, ".png") == 0) key.resize(key.size() - 4);
        }
        m.parts.push_back({fc[0], fc[1], t, key}); m.ptex.push_back(tex);
    }
    return true;
}

// (placed ground's leftovers, ground.h GROUND_TIDY) before Place / Remove: whether the ground is placed by hand, and the
// terrain shapes' own cells (worked out again only when the shapes or the grid change)
static void ground_tidy_prep(const Track& t) {
    GROUND_TIDY = !t.ground_auto;
    static std::string last = "-";
    std::string key = std::to_string(t.ground_cell) + (t.ground_auto ? "a" : "p");
    char b[200];
    for (auto& s : t.terrain) {
        snprintf(b, sizeof b, "|%d,%g,%g,%g,%g,%g,%g,%g,%d,%d", s.kind, s.x, s.z, s.yaw, s.width, s.length, s.height, s.top, s.steps, (int)s.ground);
        key += b;
    }
    if (key == last) return;
    last = key;
    GROUND_OWN = terrain_own_cells(t);
}

// ---------------------------------------------------------------- settings (editor.ini beside the program)
static std::string g_last_project;
static bool g_real;                                      // "Real models": placed objects drawn with the game's meshes and textures
// ---------------------------------------------------------------- sky, light and fog (trackbuild.mood; the asset cache's atmosphere.txt)
struct Mood { std::string sky; bool has[8] = {}; float v[8][4] = {}; };
static std::map<std::string, Mood> g_moods;              // stock race level -> its values (read from the player's game)
static std::map<std::string, Mesh> g_sky_mesh;           // stock race level -> its sky (cache skies/<level>.sncm)
struct MoodLevel { const char* key; const char* name; const char* music; };
static const MoodLevel MOOD_LEVELS[12] = {
    {"r01_swamp", "Swamp", "stream01_swamp.fsb"}, {"r02_forest", "Green Forest", "stream02_forest.fsb"},
    {"r03_hauntedwoods", "Haunted Woods", "stream03_haunted.fsb"}, {"r04_suburbs", "Suburbs", "stream04_suburbs.fsb"},
    {"r05_downtown", "Downtown", "stream05_downtown.fsb"}, {"r06_fionascastle", "Far Far Away Castle", "stream06_fionascastle.fsb"},
    {"r07_mountainpass", "Mountain Pass", "stream07_mountainpass.fsb"}, {"r08_dragonscastle", "Dragon's Castle", "stream08_dragonscastle.fsb"},
    {"r09_dragonslair", "Dragon's Lair", "stream09_dragonslair.fsb"}, {"r10_farmland", "Farmland", "stream10_farmlands.fsb"},
    {"r11_fgmsfactoryexterior", "Factory Exterior", "stream11_factoryext.fsb"}, {"r12_fgmsfactoryinterior", "Factory Interior", "stream12_factoryint.fsb"}};
static const char* ARENA_MUSIC[4][2] = {{"stream_swamparena.fsb", "Swamp arena"}, {"stream_ffaarena.fsb", "Far Far Away arena"},
                                        {"stream_factory.fsb", "Factory arena"}, {"stream_dragonscastlearena.fsb", "Dragon's Castle arena"}};
static const char* mood_name(const std::string& key, const char* none) { for (auto& l : MOOD_LEVELS) if (key == l.key) return l.name; return none; }
static const char* music_name(const std::string& f) {
    for (auto& l : MOOD_LEVELS) if (f == l.music) return l.name;
    for (auto& a : ARENA_MUSIC) if (f == a[0]) return a[1];
    return "Suburbs";
}
static void load_moods() {
    g_moods.clear();
    for (auto& kv : g_sky_mesh) kv.second.free_gl();
    g_sky_mesh.clear();
    std::string t;
    if (!read_text(g_cache + "/atmosphere.txt", t)) return;
    for (const std::string& ln : split(t, '\n')) {
        auto f = split(ln, ' ');
        if (f.size() < 2 || f[0].empty()) continue;
        Mood m;
        for (size_t i = 1; i < f.size(); i++) {
            const size_t e = f[i].find('=');
            if (e == std::string::npos) continue;
            const std::string k = f[i].substr(0, e), v = f[i].substr(e + 1);
            if (k == "sky") { m.sky = v; continue; }
            for (int q = 0; q < 8; q++)
                if (k == MOOD_KEYS[q]) { auto c = split(v, ','); for (int n = 0; n < MOOD_N[q] && n < (int)c.size(); n++) m.v[q][n] = (float)atof(c[n].c_str()); m.has[q] = true; }
        }
        g_moods[f[0]] = m;
    }
}
// the values the track gets (trackbuild.mood): the preset ("like") or the default (Suburbs' with testtrack's longer view:
// LEVEL_FIELDS), then the track's own
static void mood_now(const Track& t, float v[8][4]) {
    static const float FALLBACK[8][4] = {{0.5f, 0.3f, 0.25f, 0.23f}, {600}, {1400}, {1500}, {0, 0.28f, 0.2f, 0.35f}, {0, 0.8f, 0.75f, 0.5f}, {0, 0.5f, 0.87f}, {0.5f}};
    memcpy(v, FALLBACK, sizeof FALLBACK);
    auto it = g_moods.find(t.atmos.like.empty() ? std::string("r04_suburbs") : t.atmos.like);
    if (it != g_moods.end()) for (int k = 0; k < 8; k++) if (it->second.has[k]) memcpy(v[k], it->second.v[k], sizeof v[k]);
    if (t.atmos.like.empty()) { v[1][0] = 600; v[2][0] = 1400; v[3][0] = 1500; }
    for (int k = 0; k < 8; k++) if (t.atmos.has[k]) memcpy(v[k], t.atmos.v[k], sizeof v[k]);
}
// the stock race level whose sky the track shows (as trackbuild.mood: "sky", else the preset's, else Suburbs')
static std::string sky_level(const Track& t) {
    if (!t.sky.empty()) return t.sky;
    auto it = g_moods.find(t.atmos.like);
    return it != g_moods.end() && !it->second.sky.empty() ? t.atmos.like : std::string("r04_suburbs");
}
static bool g_snap_grid = true, g_snap_pieces = true, g_snap_ground = false;
static float g_turn_step = 15;                            // the Rotation slider's and Q / E's step, degrees (0: any angle; user 2026-12-04)   // snapping (plan 4.3: see piece_snap)
static int g_grid_i = 1;                                 // (GRID_SIZES)
static float g_right_w = 360;                            // the right panel's width (drag its left edge)
static float g_left_w = 320;                             // the left panel's width (drag its right edge)
static float g_icon = 66;                                // Game models: the pictures' size
static int g_gm_filter = 0;                              // Game models: 0 all, 1 ramps and shapes, 2 items, 3 boosts, 4 creatures, 5+ the library's
static bool g_settings_ro;                               // (tests: --shot) never write editor.ini
static void settings_load() {
    std::string t;
    if (!read_text(g_exe_dir + "editor.ini", t)) return;
    for (const std::string& ln : split(t, '\n')) {
        size_t e = ln.find('=');
        if (e == std::string::npos) continue;
        std::string k = ln.substr(0, e), v = ln.substr(e + 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
        if (k == "port_folder") g_port = v;
        if (k == "last_project") g_last_project = v;
        if (k == "right_panel") g_right_w = std::max(300.0f, (float)atof(v.c_str()));
        if (k == "left_panel") g_left_w = std::max(240.0f, (float)atof(v.c_str()));
        if (k == "real_models") g_real = v == "1";
        if (k == "snap_grid2") g_snap_grid = v == "1";   // (snap_grid: the old key, when it was off by default)
        if (k == "grid_size") g_grid_i = std::clamp(atoi(v.c_str()), 0, 4);
        if (k == "snap_angle" && v == "0") g_turn_step = 0;   // (the old on / off switch)
        if (k == "turn_step") g_turn_step = std::clamp((float)atof(v.c_str()), 0.0f, 90.0f);
        if (k == "snap_pieces") g_snap_pieces = v == "1";
        if (k == "snap_ground") g_snap_ground = v == "1";
        if (k == "icon_size") g_icon = std::clamp((float)atof(v.c_str()), 40.0f, 160.0f);
    }
}
static void settings_save() {
    if (g_settings_ro) return;
    char w[32]; snprintf(w, sizeof w, "%.0f", g_right_w);
    write_text(g_exe_dir + "editor.ini", "# SnC Track Editor settings\nport_folder=" + g_port + "\nlast_project=" + g_last_project +
               "\nright_panel=" + w + "\nreal_models=" + (g_real ? "1" : "0") + "\nsnap_grid2=" + (g_snap_grid ? "1" : "0") +
               "\ngrid_size=" + std::to_string(g_grid_i) + "\nturn_step=" + std::to_string((int)g_turn_step) + "\nsnap_pieces=" + (g_snap_pieces ? "1" : "0") + "\nsnap_ground=" + (g_snap_ground ? "1" : "0") +
               "\nicon_size=" + std::to_string((int)g_icon) + "\nleft_panel=" + std::to_string((int)g_left_w) + "\n");
}
static std::string absolute_path(const std::string& p) {    // (editor.ini keeps full paths: the editor may start elsewhere)
    if (p.size() > 1 && (p[1] == ':' || p[0] == '/' || p[0] == '\\')) return p;
    char* cwd = SDL_GetCurrentDirectory();
    std::string out = cwd ? std::string(cwd) + p : p;
    SDL_free(cwd);
    for (char& ch : out) if (ch == '/') ch = '\\';
    return out;
}

// ---------------------------------------------------------------- the PC port folder check (plan 3.3)
static std::string port_problem(const std::string& port, std::string* version) {
    std::string g = port + "/game", t;
    if (!read_text(g + "/game.txt", t)) return "There is no game/game.txt in this folder. Pick the folder the ISO patcher made (it has ShrekSnC.exe and a game folder).";
    if (t.find("disc G4IP52") == std::string::npos) return "This is not the PAL game (G4IP52).";
    if (!file_exists(g + "/files/Packfile.dat") || !file_exists(g + "/sys/main.dol")) return "The game folder is incomplete (Packfile.dat or main.dol is missing). Run the ISO patcher again.";
    std::string id;
    if (version) *version = read_text(port + "/port_id.txt", id) ? split(id, '\n')[0] : "PC port (no port_id.txt)";
    return "";
}
// the program that runs the game: a patcher-made folder's ShrekSnC.exe, or a development build
static bool port_exe(std::string* exe, std::string* dol) {
    if (file_exists(g_port + "/ShrekSnC.exe")) { *exe = g_port + "/ShrekSnC.exe"; *dol = "game/sys/main.dol"; return true; }
    if (file_exists(g_port + "/build/snc_harness.exe")) { *exe = g_port + "/build/snc_harness.exe"; *dol = "orig/main.dol"; return true; }
    return false;
}

// ---------------------------------------------------------------- background jobs (the asset reader, the exporter, the test game)
// Their output goes to a log file. On Windows they start with no console window (CREATE_NO_WINDOW: python and the
// port are console programs, and a console window popping up takes the focus and knocks full-screen programs out;
// the user, 2026-12-03); the test game's own window still opens.
#ifdef _WIN32
static std::wstring wide(const std::string& u) {
    if (u.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, u.c_str(), (int)u.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, u.c_str(), (int)u.size(), &w[0], n); return w;
}
static void win_quote(std::wstring& cl, const std::wstring& a) {   // (CommandLineToArgvW's rules)
    if (!cl.empty()) cl += L' ';
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) { cl += a; return; }
    cl += L'"';
    for (size_t i = 0;; i++) {
        size_t bs = 0; while (i < a.size() && a[i] == L'\\') { i++; bs++; }
        if (i == a.size()) { cl.append(bs * 2, L'\\'); break; }
        if (a[i] == L'"') { cl.append(bs * 2 + 1, L'\\'); cl += L'"'; } else { cl.append(bs, L'\\'); cl += a[i]; }
    }
    cl += L'"';
}
#endif
struct Job {
    std::string log_path, what;
#ifdef _WIN32
    HANDLE proc = nullptr;
    bool running() const { return proc != nullptr; }
    bool start(const std::vector<std::string>& args, const std::string& logp, const std::string& cwd = "", SDL_Environment* env = nullptr) {
        if (proc || args.empty()) return false;
        std::wstring cl; for (auto& a : args) win_quote(cl, wide(a));
        std::wstring eb;                                 // (the environment block: NAME=value\0 ... \0)
        if (env) { char** v = SDL_GetEnvironmentVariables(env); for (int i = 0; v && v[i]; i++) { eb += wide(v[i]); eb += L'\0'; } SDL_free(v); eb += L'\0'; }
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        log_path = logp;
        HANDLE out = logp.empty() ? INVALID_HANDLE_VALUE : CreateFileW(wide(logp).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul; si.hStdOutput = out; si.hStdError = out;
        PROCESS_INFORMATION pi{};
        const std::wstring wd = wide(cwd);
        BOOL ok = CreateProcessW(nullptr, &cl[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                 env ? (void*)eb.data() : nullptr, cwd.empty() ? nullptr : wd.c_str(), &si, &pi);
        if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        if (!ok) return false;
        CloseHandle(pi.hThread); proc = pi.hProcess;
        return true;
    }
    bool done(int* code) {                               // true once, when it has exited
        if (!proc || WaitForSingleObject(proc, 0) != WAIT_OBJECT_0) return false;
        DWORD c = 0; GetExitCodeProcess(proc, &c); if (code) *code = (int)c;
        CloseHandle(proc); proc = nullptr;
        return true;
    }
    void kill() { if (proc) { TerminateProcess(proc, 1); WaitForSingleObject(proc, 5000); CloseHandle(proc); proc = nullptr; } }
#else
    SDL_Process* proc = nullptr; SDL_IOStream* log = nullptr;
    bool running() const { return proc != nullptr; }
    bool start(const std::vector<std::string>& args, const std::string& logp, const std::string& cwd = "", SDL_Environment* env = nullptr) {
        std::vector<const char*> av; for (auto& s : args) av.push_back(s.c_str()); av.push_back(nullptr);
        SDL_PropertiesID pr = SDL_CreateProperties();
        SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, av.data());
        if (env) SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
        if (!cwd.empty()) SDL_SetStringProperty(pr, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, cwd.c_str());
        log_path = logp;
        if (!logp.empty() && (log = SDL_IOFromFile(logp.c_str(), "w"))) {
            SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
            SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, log);
            SDL_SetBooleanProperty(pr, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        }
        proc = SDL_CreateProcessWithProperties(pr);
        SDL_DestroyProperties(pr);
        if (!proc && log) { SDL_CloseIO(log); log = nullptr; }
        return proc != nullptr;
    }
    bool done(int* code) {                               // true once, when it has exited
        if (!proc) return false;
        if (!SDL_WaitProcess(proc, false, code)) return false;
        SDL_DestroyProcess(proc); proc = nullptr;
        if (log) { SDL_CloseIO(log); log = nullptr; }
        return true;
    }
    void kill() { if (proc) { SDL_KillProcess(proc, false); int c; SDL_WaitProcess(proc, true, &c); SDL_DestroyProcess(proc); proc = nullptr; } if (log) { SDL_CloseIO(log); log = nullptr; } }
#endif
    std::string last_lines(int n) const {
        std::string t; if (!read_text(log_path, t)) return "";
        auto ls = split(t, '\n'); std::string o; int k = 0;
        for (int i = (int)ls.size() - 1; i >= 0 && k < n; i--) { std::string l = ls[i]; while (!l.empty() && l.back() == '\r') l.pop_back(); if (l.empty()) continue; o = l + (o.empty() ? "" : "\n") + o; k++; }
        return o;
    }
};
static Job g_cache_job, g_build_job, g_game_job;
static std::string g_progress;
static std::mutex g_pick_mx;
static std::string g_picked_port, g_picked_open, g_picked_save, g_picked_export;
static void SDLCALL on_port(void*, const char* const* l, int) { std::lock_guard<std::mutex> k(g_pick_mx); if (l && l[0]) g_picked_port = l[0]; }
static void SDLCALL on_open(void*, const char* const* l, int) { std::lock_guard<std::mutex> k(g_pick_mx); if (l && l[0]) g_picked_open = l[0]; }
static void SDLCALL on_save(void*, const char* const* l, int) { std::lock_guard<std::mutex> k(g_pick_mx); if (l && l[0]) g_picked_save = l[0]; }
static std::string g_picked_model_cb; static int g_pick_sign = -1;   // (a picture for this sign)
static int g_pick_mover = -1;                    // the model being picked is for this gate (its own model), not a new object
static void SDLCALL on_model_pick(void*, const char* const* l, int) { std::lock_guard<std::mutex> k(g_pick_mx); if (l && l[0]) g_picked_model_cb = l[0]; }
static void SDLCALL on_export(void*, const char* const* l, int) { std::lock_guard<std::mutex> k(g_pick_mx); if (l && l[0]) g_picked_export = l[0]; }
static const SDL_DialogFileFilter PROJECT_FILTER[] = {{"SnC track project", "json"}};

// a whole piece's parts (the asset cache's groups.txt, assetcache.py: scenegroups' members) - its source -> [atomic,
// offset in the whole piece's mesh space]; read once (again after the asset reader runs)
struct GroupPart { int atomic; float off[3]; };
static std::map<std::string, std::vector<GroupPart>> g_groups; static bool g_groups_read = false;
static const std::vector<GroupPart>* group_parts(const Obj& o) {
    if (o.type != "scenery" || o.atomic < 10000) return nullptr;
    if (!g_groups_read) {
        g_groups_read = true; g_groups.clear(); std::string t;
        if (read_text(g_cache + "/groups.txt", t))
            for (auto& ln : split(t, '\n')) {
                if (ln.empty() || ln[0] == '#') continue;
                auto f = split(ln, '\t'); if (f.size() < 2) continue;
                auto& v = g_groups[f[0]];
                for (size_t i = 1; i < f.size(); i++) { GroupPart p; if (sscanf(f[i].c_str(), "%d,%f,%f,%f", &p.atomic, &p.off[0], &p.off[1], &p.off[2]) == 4) v.push_back(p); }
            }
    }
    auto it = g_groups.find("level:" + o.level + ";atomic:" + std::to_string(o.atomic));
    return it == g_groups.end() || it->second.empty() ? nullptr : &it->second;
}
static bool part_hidden(const Obj& o, int i) { return std::find(o.hide.begin(), o.hide.end(), i) != o.hide.end(); }
static std::vector<int> g_pick_list;
static float g_last_click[2] = {-1e9f, -1e9f}; static bool g_dot_cycle = false;   // (the last object click; a still click on the picked one's middle dot there: the next one under it)      // pick_obj: every object under the last click, front first (a click again on the
                                          // same spot picks the next: user 2026-12-04, an object inside a bigger one)
static bool g_part_pick = false; static int g_part_obj = -1, g_part_hi = -1;   // the Parts list: clicking parts takes them off; for
                                                                              // this object; the part to light up this frame
static std::vector<std::string> python_tool(const char* script, const char* frozen) {
    std::string exe = g_exe_dir + "tools/" + frozen;
    if (file_exists(exe)) return {exe};
    // the download (tools/make_editor_zip.py): its own Python in python/, the scripts in scripts/ as the repository
    // lays them out (scripts/editor/tools, scripts/tools, scripts/devtools)
    if (file_exists(g_exe_dir + "python/python.exe") && file_exists(g_exe_dir + "scripts/editor/tools/assetcache.py"))
        return {g_exe_dir + "python/python.exe", "-I", g_exe_dir + "scripts/editor/" + script};
    return {"python", "-I", std::string(SNC_EDITOR_SRC) + "/" + script};
}
static void start_cache_build() {
    std::string ver, prob = port_problem(g_port, &ver);
    if (!prob.empty()) { g_status = prob; return; }
    SDL_CreateDirectory(g_cache.c_str());
    auto args = python_tool("tools/assetcache.py", "snc_assetcache.exe");
    args.push_back(g_port); args.push_back(g_cache);
    remove((g_cache + "/progress.txt").c_str());
    g_status = g_cache_job.start(args, g_exe_dir + "assetcache_log.txt") ? "Reading the game's assets from " + g_port + " ..." : "Could not start the asset reader (" + args[0] + ").";
}
static void start_groups_build() {                       // (an older cache: only its groups.txt, quick)
    std::string ver, prob = port_problem(g_port, &ver);
    if (!prob.empty()) { g_status = prob; return; }
    auto args = python_tool("tools/assetcache.py", "snc_assetcache.exe");
    args.push_back(g_port); args.push_back(g_cache); args.push_back("--groups");
    remove((g_cache + "/progress.txt").c_str());
    g_status = g_cache_job.start(args, g_exe_dir + "assetcache_log.txt") ? "Reading the whole pieces' parts ..." : "Could not start the asset reader (" + args[0] + ").";
}
static void poll_cache_build() {
    if (!g_cache_job.running()) return;
    std::string t;
    if (read_text(g_cache + "/progress.txt", t)) g_progress = split(t, '\n')[0];
    int code = 0;
    if (g_cache_job.done(&code)) {
        for (auto& kv : g_thumbs) glDeleteTextures(1, &kv.second);
        g_thumbs.clear();
        load_assets();
        g_groups_read = false;                               // (groups.txt read again)
        auto f = split(g_progress, '\t');
        g_status = code == 0 ? "Game assets ready: " + std::to_string(g_assets.size()) + " objects." :
                   "The asset reader stopped: " + (f.size() > 1 && f[0] == "error" ? f[1] : g_cache_job.last_lines(1));
        g_progress.clear();
    }
}

// odds presets: 0 the game's own (the asset cache's odds.txt, read from the player's game; false when missing),
// 2 no attack items (speed, strength, fairy dust, shield, beanstalk), 3 even (every item but the monkey);
// k = -1 only asks whether the game's odds are there
static bool odds_preset(OddsTable& T, int k) {
    if (k == 0 || k == -1) {
        std::string txt; if (!read_text(g_cache + "/odds.txt", txt)) return false;
        float v[7][16] = {}; int got = 0;
        for (const std::string& line : split(txt, '\n')) {
            int s2; char* p; if (sscanf(line.c_str(), "set %d", &s2) != 1 || s2 < 0 || s2 > 6) continue;
            p = (char*)strchr(line.c_str() + 4, ' '); if (!p) continue;
            for (int i = 0; i < 16; i++) v[s2][i] = strtof(p, &p);
            got++;
        }
        if (got < 6) return false;
        if (k == 0) { for (int c = 0; c < 6; c++) { for (int i = 0; i < 16; i++) T.p[c][i] = v[c][i]; T.p[c][16] = 0; } T.by_place = true; }
        return true;
    }
    for (int c = 0; c < 6; c++) for (int i = 0; i < 17; i++) T.p[c][i] = 0;
    if (k == 2) { const int ok[5] = {1, 2, 6, 7, 16}; for (int c = 0; c < 6; c++) for (int q : ok) T.p[c][q - 1] = 20; }
    if (k == 3) for (int c = 0; c < 6; c++) for (int i = 1; i <= 16; i++) if (i != 14) T.p[c][i - 1] = 100.0f / 15;
    T.by_place = k != 2 && k != 3 ? T.by_place : false;
    return true;
}

// ---------------------------------------------------------------- camera
struct Cam {
    float pos[3] = {-120, 260, 420}, yaw = 0.0f, pitch = -0.6f;
    bool top = false; float top_h = 900;
    void fwd(float* f) const { f[0] = cosf(pitch) * sinf(yaw); f[1] = sinf(pitch); f[2] = -cosf(pitch) * cosf(yaw); }
    void view(float* eye, float* f) const {
        if (top) { eye[0] = pos[0]; eye[1] = top_h; eye[2] = pos[2]; f[0] = 0; f[1] = -1; f[2] = -0.0001f; }
        else { eye[0] = pos[0]; eye[1] = pos[1]; eye[2] = pos[2]; fwd(f); }
    }
};
static Cam* g_camp = nullptr;                            // the view's camera: kept in the track when saved (Track.cam)
static void cam_to_track(Track& t) {
    if (!g_camp) return;
    const Cam& c = *g_camp; t.cam_on = true;
    t.cam[0] = c.pos[0]; t.cam[1] = c.pos[1]; t.cam[2] = c.pos[2]; t.cam[3] = c.yaw; t.cam[4] = c.pitch; t.cam[5] = c.top ? 1.0f : 0.0f; t.cam[6] = c.top_h;
}
static void cam_from_track(const Track& t) {
    if (!g_camp || !t.cam_on) return;
    Cam& c = *g_camp; for (int k = 0; k < 3; k++) c.pos[k] = t.cam[k];
    c.yaw = t.cam[3]; c.pitch = std::clamp(t.cam[4], -1.5f, 1.5f); c.top = t.cam[5] != 0; if (t.cam[6] > 10) c.top_h = t.cam[6];
}

// ---------------------------------------------------------------- the editor
static std::vector<int> g_multi; static size_t g_multi_n;   // objects picked together (plan 4.4); the object count then
static unsigned long long terrain_hash(const std::vector<TerrainShape>& v) {   // (the terrain shapes changed?)
    unsigned long long h = 1469598103934665603ull + v.size();
    auto mix = [&](float f) { uint32_t u; memcpy(&u, &f, 4); h = (h ^ u) * 1099511628211ull; };
    for (const TerrainShape& t : v) { mix((float)t.kind); mix(t.x); mix(t.z); mix(t.yaw); mix(t.width); mix(t.length); mix(t.height); mix(t.top); mix((float)t.steps); mix(t.ground ? 1.0f : 0.0f); }
    return h;
}
struct Editor {
    Track trk; std::string path; bool dirty = false;
    std::vector<std::string> undo, redo;
    int road = 0;                                        // the road being edited (index into trk.roads)
    int room = -1; bool room_drag = false, placing_room = false;   // the room picked (index into trk.rooms)
    int haz = -1, placing_haz = -1; bool haz_drag = false;        // the hazard picked; placing: the kind (0 pit, 1 spin)
    int zone = -1, placing_zone = -1; bool zone_drag = false;     // the zone picked; placing: the kind (0 respawn, 1 lava, 2 water)
    int odds_edit = 0;                                   // the item odds table being edited
    int obj = -1; std::string placing_obj; bool obj_drag = false, target_drag = false, preview_alone = false;   // placed objects
    bool adding_path = false; int path_drag = -1;        // a knight's path: clicks add points; a point being dragged
    int sel = -1; bool dragging = false; std::string drag_before;
    Net net; float lap = 0; std::vector<Issue> issues;
    Road& R() { if (trk.roads.empty()) trk.roads.push_back(Road{}); road = std::clamp(road, 0, (int)trk.roads.size() - 1); return trk.roads[road]; }
    bool geo_dirty = true;
    float mv_preview = -1;               // the selected mover drawn this far open (0..1; -1: as it starts) - its card's slider
    int net_rev = 0, ground_rev = 0;                     // the net rebuilt / the ground's edits changed (the ground is redrawn)
    int rev = 0;                                         // every edit (the collision view: checked before the last one?)
    std::vector<Uint64> undo_t, redo_t;                  // when each undo / redo step was made (ms; the History list)
    void push_undo(const std::string& s) { undo.push_back(s); undo_t.push_back(SDL_GetTicks()); if (undo.size() > 200) { undo.erase(undo.begin()); undo_t.erase(undo_t.begin()); } }
    void sync_times() { while (undo_t.size() < undo.size()) undo_t.push_back(SDL_GetTicks()); undo_t.resize(undo.size()); while (redo_t.size() < redo.size()) redo_t.push_back(SDL_GetTicks()); redo_t.resize(redo.size()); }
    void changed() { dirty = true; geo_dirty = true; redo.clear(); redo_t.clear(); rev++; }
    void snapshot() { push_undo(track_to_json(trk)); }
    void restore(const std::string& s) { std::string e; Track t; if (track_from_json(s, t, &e)) { trk = t; geo_dirty = true; dirty = true; rev++; ground_rev++; sel = -1; room = -1; haz = -1; zone = -1; obj = -1; g_multi.clear(); R(); } }
    void do_undo() { if (undo.empty()) return; sync_times(); redo.push_back(track_to_json(trk)); redo_t.push_back(undo_t.back()); undo_t.pop_back(); std::string s = undo.back(); undo.pop_back(); restore(s); }
    void do_redo() { if (redo.empty()) return; sync_times(); undo.push_back(track_to_json(trk)); undo_t.push_back(redo_t.back()); redo_t.pop_back(); std::string s = redo.back(); redo.pop_back(); restore(s); }
    void new_track() {
        trk = Track(); path.clear(); dirty = false; undo.clear(); redo.clear(); sel = -1; road = 0; room = -1; haz = -1; obj = -1; geo_dirty = true; rev++; g_multi.clear();
        char id[32]; snprintf(id, sizeof id, "track%04x", (unsigned)(SDL_GetTicks() * 2654435761u >> 16) & 0xFFFF);
        trk.id = id;
    }
    size_t checked_cells = 0; int checked_ground = -1;  // (the checks also follow the placed ground: no ground under the racing line)
    unsigned long long checked_shapes = 0;              // (and the terrain shapes: they bring ground)
    void update() {
        const int gs = (trk.ground_auto ? 1 : 0) + (int)trk.ground_cell * 2;
        const unsigned long long ts = terrain_hash(trk.terrain);
        if (!geo_dirty && (ground_cells_sig(trk) != checked_cells || gs != checked_ground || ts != checked_shapes)) { issues = check_track(trk, net); checked_cells = ground_cells_sig(trk); checked_ground = gs; checked_shapes = ts; }
        if (!geo_dirty) return;
        checked_cells = ground_cells_sig(trk); checked_ground = gs; checked_shapes = ts;
        Track nt = trk;                                  // (the net: the roads, rooms and the finish line / checkpoints;
        bool marks = false;                              // with none of those, every object's place: auto_route)
        for (const Obj& o : trk.objects) marks |= o.type == "finish" || o.type == "checkpoint";
        if (marks) nt.objects.erase(std::remove_if(nt.objects.begin(), nt.objects.end(), [](const Obj& o) { return o.type != "finish" && o.type != "checkpoint"; }), nt.objects.end());
        if (route_free(trk)) for (Obj& o : nt.objects) if (o.type == "finish" || o.type == "checkpoint") o.y = 0;   // (the race line follows the ground: their heights do not shape it)
        nt.ground_edits = GroundEdits{};
        std::string nk = track_to_json(nt, false);
        if (nk != net_key) {
            const Uint64 t0 = SDL_GetTicksNS();
            net = build_net(trk); net_key = nk;
            lap = !net.R.empty() && net.R[0].race ? net.R[0].length : 0;
            net_rev++;
            if (getenv("SNC_EDPROF")) fprintf(stderr, "prof build_net %.1f ms\n", (SDL_GetTicksNS() - t0) / 1e6);
        }
        issues = check_track(trk, net);
        geo_dirty = false;
    }
    std::string net_key;
    bool has_errors() const { for (auto& i : issues) if (i.error()) return true; return false; }
};
static Editor E;

// ---------------------------------------------------------------- the ground (ground.h) and the Ground tool's brush
static Ground g_ground;
static int g_gb = GB_RAISE; static float g_gb_r = 40, g_gb_speed = 25, g_gb_target = 10; static bool g_gb_fixed = false, g_gb_down = false;
static std::string g_gb_tex;                             // the texture painted with ("<level>:<name>")
static float g_frame_dt = 1 / 60.0f;
static std::vector<std::array<float, 5>> g_gbrush_arg;  // (tests) --gbrush kind,x,z,radius,steps;...
static std::string g_gtex_arg;                           // (tests) --gtex <level>:<name>
static std::string g_gdump_arg;                          // (tests) --gdump <file>: every shown vertex "x z y"
static std::string g_bgrid_arg;                          // (tests) --bgrid <file>: the Place brush's spot over a grid of the view
static std::string g_tdump_arg;                          // (tests) --tdump <file>: every shown cell's texture, the soft edges' quads, the water levels' quads
static std::string g_grule_arg;                          // (tests) --grule <level>:<name>,<steeper|higher|lower>,<value>;...
static bool g_gsoft_arg = false;                         // (tests) --gsoft: soft edges on
static bool g_gsmooth_arg = false;                       // (tests) --gsmooth: smooth lighting on the ground
static bool g_ground_tool_open = false;                  // the Ground tool is open
// the Scenery brush's cells (backdrop: seen, no collision) are drawn dark in the editor (never in the game) unless the
// Ground tool's "Disable Scenery view" is on (2026-12-08, user: "The polygons itself shouldn't become dark in the race.
// Just dark in editor"); the Surface brush and area show the ground coloured by how fast karts drive on it
static bool g_scenery_view = true, g_surf_view = false;
static int g_gb_surf = 13;                               // the surface painted with (a material id, or surf_custom())
static int g_gsize = 20;                                 // the Grid size (5, 10, 20): Place lays squares this big, the Grid size
                                                         // brush / area makes placed ground this size
static bool g_grid_view = false;                         // the ground coloured by its grid size (while Grid size is picked)
static int g_gsize_arg = -1;                             // (tests) --gsize 5 / 10 / 20
static int g_surf_cspeed = 100, g_surf_cfric = 100;      // the Custom surface's top speed and grip, %
static int g_gsurf_arg = -1;                             // (tests) --gsurf code: the surface painted with
static std::vector<float> g_ggrid_arg;                   // (tests) --ggrid 20,5: the Ground grid switched to each in turn
// the Ground tool's brush, Photoshop's way: [ / ] size, Shift+[ / ] and 1..0 strength, Alt+right drag size (sideways;
// not the strength since UX 13), Alt held: the opposite brush (raise / lower, place / remove), Alt+click: pick the texture there
// (Paint) or the height there (Flatten)
static bool g_gb_resize = false; static float g_gb_r0, g_gb_s0, g_gb_mx0, g_gb_my0;   // (an Alt+right drag: where it began)
static bool g_galt_arg = false;   // (tests) --galt: Alt held
static int gb_opposite(int k) { return k == GB_RAISE ? GB_LOWER : k == GB_LOWER ? GB_RAISE : k == GB_PLACE ? GB_REMOVE : k == GB_REMOVE ? GB_PLACE :
                                       k == GB_STITCH ? GB_UNSTITCH : k == GB_UNSTITCH ? GB_STITCH : k; }
static int g_gb_keep = GB_PLACE;           // (the Brush mode's brush while the Stitch mode has g_gb)
static bool alt_held() { return g_galt_arg || (SDL_GetModState() & SDL_KMOD_ALT) != 0; }
static float g_gstroke[4]; static int g_gstroke_n = -1;   // (tests) --gstroke x0,y0,x1,y1 (in the 3D view): a mouse stroke
static int g_gtool_arg = -1;                             // (tests) --gtool k: the brush picked
// the Ground tool's three modes (the terrain tool, 2026-12-05): 0 Brush (the brushes above and Roughen / Path / Ramp),
// 1 Area (ground placed / removed / levelled / painted over a rectangle, circle or outline at once), 2 Shapes (hills,
// plateaus, ridges, valleys, craters and terraces placed like objects: E.trk.terrain)
static int g_gmode = 0;
// 4 Paths (2026-12-05, user: "Could there be an alternative way to paint road paths on the ground? ... leave the current
// way of creating geometry how it is now and have a different tool to paint on the ground geometry"): E.trk.ground_paths
static int g_pth_sel = -1, g_pth_pt = -1;                // the picked path; its point being dragged
static bool g_pth_draw = false, g_pth_moved = false;     // a path being painted (the button down); moved past a click
static float g_pth_xy[2] = {0, 0};                       // where the button went down (screen)
static std::vector<std::array<float, 2>> g_pth_stroke;   // the path being painted: its points so far
static std::array<float, 2> g_pth_last = {0, 0};         // and where the mouse is now
static GroundPath g_pth_new;                             // the settings new paths take
static float path_q(float v) { return std::nearbyint(v * 8) / 8 + 0.0f; }   // (points on steps of 1/8: the file holds them exactly)
// a stroke's points thinned (Douglas-Peucker): no point further than tol from the line kept
static void path_simplify(const std::vector<std::array<float, 2>>& in, float tol, std::vector<std::array<float, 2>>& out) {
    out.clear();
    if (in.size() < 3) { out = in; return; }
    std::vector<char> keep(in.size(), 0); keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> st{{0, in.size() - 1}};
    while (!st.empty()) {
        const auto [a, b] = st.back(); st.pop_back();
        const double ex = (double)in[b][0] - in[a][0], ez = (double)in[b][1] - in[a][1], l = std::hypot(ex, ez);
        double best = -1; size_t bi = a;
        for (size_t k = a + 1; k < b; k++) {
            const double dx = (double)in[k][0] - in[a][0], dz = (double)in[k][1] - in[a][1];
            const double d = l > 1e-9 ? std::fabs(dx * ez - dz * ex) / l : std::hypot(dx, dz);
            if (d > best) { best = d; bi = k; }
        }
        if (best > tol) { keep[bi] = 1; st.push_back({a, bi}); st.push_back({bi, b}); }
    }
    for (size_t k = 0; k < in.size(); k++) if (keep[k]) out.push_back(in[k]);
}
static float g_gb_hard = 0, g_gb_bump = 30;              // the brush's edge (0 soft .. 1 hard); Roughen: the bumps' size
static bool g_path_lay = true, g_path_paint = false;     // Path / Ramp: lay ground where there is none; paint the strip
static PathStroke g_path;                                // the Path brush's stroke
static bool g_ramp_on = false; static V3 g_ramp_a, g_ramp_b;   // the Ramp being dragged: from, to
static GroundArea g_area; static int g_area_act = GA_PLACE; static bool g_area_drag = false; static float g_area_y = 0;   // the area being drawn
static float g_area_h = 10; static bool g_area_fixed = false;  // Area, Flatten: to a set height (else the height where the area starts)
static int g_ts_sel = -1, g_ts_place = -1, g_ts_drag = 0;      // Shapes: the one picked; the kind being placed; the handle dragged
static float g_ts_grab[6];                               // (a drag: as it began)
static bool g_ts_has_clip = false; static TerrainShape g_ts_clip;   // Ctrl+C / Ctrl+V
static int g_route_rev = 0;                              // the race line was moved onto the ground (seat_route): it is redrawn
static std::vector<TerrainShape> g_gshape_arg;           // (tests) --gshape kind,x,z,yaw,width,length,height,top,steps,ground;...
static std::vector<std::vector<float>> g_garea_arg;      // (tests) --garea shape,action,height,x0,z0,x1,z1[,x2,z2 ...];...
static std::vector<std::vector<float>> g_gpath_arg;      // (tests) --gpath radius,x0,z0,x1,z1[, ...];...: a Path stroke through the points
static std::vector<std::array<float, 5>> g_gramp_arg;    // (tests) --gramp radius,x0,z0,x1,z1;...
static int g_gfollow_arg = -1;                           // (tests) --gfollow 0 / 1: the race line follows the ground (the ground kept)
static int g_gsides_arg[2] = {-1, -1};                    // (tests) --gsides r,w: road r's walls on (1) or off (0), the ground kept
static int g_glevel_arg = -1;                            // (tests) --glevel 0 / 1: new ground at the roads' height (the ground kept)
static float g_ghard_arg = -1;                           // (tests) --ghard f: the brush's edge
static bool g_gt_dirty = false;                          // (tests) one of those ran: --save when they are done
static std::string g_rdump_arg;                          // (tests) --rdump <file>: the hidden race route's centre line "x y z"
static std::vector<std::array<float, 7>> g_gmouse_arg;   // (tests) --gmouse mode,a,b,x0,z0,x1,z1;...: mouse drags in world units, through the tool's own handlers
static int g_gmouse_n = -1;                              // (the step of the one running)
static int g_gundo_arg = 0;                              // (tests) --gundo n: n undos after those
// the racing line drawn by hand (AI tool; Track.racing_line): the point picked, being dragged; where it was grabbed
static int g_rl_sel = -1; static bool g_rl_drag = false; static float g_rl_grab[3];
// racing-line and split points picked together (Ctrl+click a point, Ctrl+drag a box; user 2026-12-09: "Group select
// with racing line points, change multiple racing line point settings at once" / "Split points should be group
// selectable as well"): dragged, moved by the arrows, raised, given a looseness and removed together (a split's ends
// stay on the line they join). Dropped when a line's point count changes. The picked point (g_rl_sel, or g_sp_sel /
// g_sp_pt) stays one of them.
static int g_sp_sel = -1, g_sp_pt = -1; static bool g_sp_drag = false, g_sp_new = false; static std::vector<V3> g_sp_newp;
struct GPt { int s, k; bool operator==(const GPt& o) const { return s == o.s && k == o.k; } bool operator<(const GPt& o) const { return s != o.s ? s < o.s : k < o.k; } };
static std::vector<GPt> g_grp; static std::vector<size_t> g_grp_sig; static bool g_rl_ctrl_test;   // (tests: Ctrl held)
static std::vector<size_t> grp_sig() { std::vector<size_t> v{E.trk.racing_line.size()}; for (const auto& s : E.trk.racing_splits) v.push_back(s.pts.size()); return v; }
static bool rl_grouped() { if (!g_grp.empty() && g_grp_sig != grp_sig()) g_grp.clear(); return g_grp.size() >= 2; }
static bool grp_has(int s, int k) { return rl_grouped() && std::find(g_grp.begin(), g_grp.end(), GPt{s, k}) != g_grp.end(); }
static bool rl_in_multi(int k) { return grp_has(-1, k); }
static V3* grp_pt(GPt g) {
    if (g.s < 0) return g.k >= 0 && g.k < (int)E.trk.racing_line.size() ? &E.trk.racing_line[g.k] : nullptr;
    if (g.s >= (int)E.trk.racing_splits.size()) return nullptr;
    std::vector<V3>& P = E.trk.racing_splits[g.s].pts;
    return g.k >= 0 && g.k < (int)P.size() ? &P[g.k] : nullptr;
}
static float* grp_loose(GPt g) {
    if (!grp_pt(g)) return nullptr;
    std::vector<float>& L = g.s < 0 ? E.trk.racing_loose : E.trk.racing_splits[g.s].loose;
    L.resize(g.s < 0 ? E.trk.racing_line.size() : E.trk.racing_splits[g.s].pts.size(), 0.0f);
    return &L[g.k];
}
static bool grp_end(GPt g) { return g.s >= 0 && g.s < (int)E.trk.racing_splits.size() && (g.k == 0 || g.k + 1 == (int)E.trk.racing_splits[g.s].pts.size()); }
static void grp_set(std::vector<GPt> v) {
    v.erase(std::remove_if(v.begin(), v.end(), [](GPt g) { return !grp_pt(g); }), v.end());
    std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end());
    g_grp = v.size() >= 2 ? v : std::vector<GPt>(); g_grp_sig = grp_sig();
}
static GPt grp_cur() { return g_rl_sel >= 0 ? GPt{-1, g_rl_sel} : g_sp_sel >= 0 && g_sp_pt >= 0 ? GPt{g_sp_sel, g_sp_pt} : GPt{-1, -1}; }
static void grp_pick(GPt g) { if (g.s < 0) { g_rl_sel = g.k; g_sp_sel = -1; g_sp_pt = -1; } else { g_rl_sel = -1; g_sp_sel = g.s; g_sp_pt = g.k; } }
static std::string grp_status() {
    int nl = 0, ns = 0; for (const GPt& g : g_grp) (g.s < 0 ? nl : ns)++;
    std::string s = std::to_string(g_grp.size()) + " points picked";
    if (nl && ns) s += " (" + std::to_string(nl) + " racing line, " + std::to_string(ns) + " split)";
    return s + ". Drag one to move them all; their settings change together.";
}
// (2026-12-08, user: "The way of creating a racing line should be reworked. Maybe like the pen tool from photoshop +
// ability to use the same controls for moving the points up and down as objects have" / "Remove racing lines from
// snapping to roads when moving them freely"): the picked point's arrows (as a road point's: 2 Y, 3 x, 4 z), the Pen
// (a click off the line adds a point after the picked one) and Draw a new racing line (clicks in driving order)
static int g_rlgiz = 0; static float g_rlgiz_p0[3], g_rlgiz_m0[2], g_rlgiz_dir[2] = {1, 0}, g_rlgiz_ppu = 1;
static bool g_rl_new = false; static std::vector<V3> g_rl_newp;
// the racing line's splits (AI tool; Track.racing_splits, UX 13): the split picked, its point dragged; a split being drawn
static std::vector<std::array<float, 2>> g_spdraw_arg; static bool g_spdraw_on = false, g_spdraw_click = false;   // (tests) --spdraw "x,z;...": a split drawn
// own respawn points (AI tool; Track.respawn_points; user 2026-12-08: "Setting to generate respawn points and then be
// able to manually adjust them"): the picked one, dragged, its arrows (2 Y, 3 x, 4 z); Add points; the spacing to generate
static int g_rp_sel = -1; static bool g_rp_drag = false, g_rp_add = false; static float g_rp_grab[3];
static int g_rpgiz = 0; static float g_rpgiz_p0[3], g_rpgiz_m0[2], g_rpgiz_dir[2] = {1, 0}, g_rpgiz_ppu = 1;
static float g_rp_gap = 40;
static int g_ai_tab = 0, g_ai_tab_want = -1;             // the AI tool's tab: 0 AI, 1 Respawn (user 2026-12-08: "AI | Respawn"); the one to open
static bool g_assets_open = false;                       // the Game assets window (File > Game assets)
#ifndef CSIDE_GLFRONT
#define CSIDE_GLFRONT 0                                  // the GL back faces are the side "Front faces" hits (measured on dca_flatconcrete 161)
#endif
static int g_cside_arg = -1;                             // (tests) --cside k
static int g_cside_hi = -1;                              // Collision sides: the entry hovered (the picked model green / red), -1 none
static std::string g_col_src;                            // per collision polygon (the export's <colcheck>.src): r road, g ground, o object, w wall / other
static std::vector<std::string> g_rline_arg;             // (tests) --rline "hand;add,x,z;move,k,x,z;del,k;rev;auto;undo": the racing line's actions, one a frame
static std::vector<std::array<float, 4>> g_rlmouse_arg;  // (tests) --rlmouse x0,z0,x1,z1;...: mouse drags in world units, through the racing line's own handlers
static int g_rlmouse_n = -1;                             // (the step of the one running)
static bool gq_items_empty() { return g_gshape_arg.empty() && g_garea_arg.empty() && g_gpath_arg.empty() && g_gramp_arg.empty() && g_gfollow_arg < 0 && g_glevel_arg < 0 && g_gsides_arg[0] < 0 && g_rline_arg.empty(); }
static bool gq_empty() { return gq_items_empty() && g_gmouse_arg.empty() && g_gmouse_n < 0 && g_gundo_arg <= 0 && g_rlmouse_arg.empty() && g_rlmouse_n < 0; }
static std::vector<std::array<V3, 2>> g_edge_segs, g_edge_out;   // the play area's edge (off-road), drawn on the ground; outward
// a placed object's height: on a road / room its surface, on the ground the ground, else the nearest road's height
static float obj_height(float x, float z) {
    const Net& N = E.net;
    std::vector<Hit> hits; N.surface(x, z, 0, hits);
    if (!hits.empty()) return object_height(N, x, z);
    float y; if (g_ground.at(x, z, &y)) return y;
    return object_height(N, x, z);
}

// ---------------------------------------------------------------- snapping (plan 4.3)
// Grid (adjustable), turns in 15 degree steps (the Facing slider, R / Shift+R), pieces' ends locking together
// (the dragged piece takes the other's facing and width; drawn green) and pieces lining up with the road under
// them. Holding Shift places freely. Kept in editor.ini.
static const float GRID_SIZES[] = {1, 2, 5, 10, 20};
static const char* GRID_NAMES = "1\0" "2\0" "5\0" "10\0" "20\0";
static const float SNAP_R = 8;                            // a piece's end locks onto another's within this
static int g_snap_lock = -1; static V3 g_snap_at;         // the piece the dragged one locked onto, and where
static bool g_snap_free_arg;                              // (tests) --objmove ...,free: as if Shift were held
static bool snap_free() { return g_snap_free_arg || (SDL_GetModState() & SDL_KMOD_SHIFT) != 0; }
static float grid_snap(float v) { if (!g_snap_grid || snap_free()) return v; const float g = GRID_SIZES[g_grid_i]; return roundf(v / g) * g; }
static float angle_snap(float yaw) {
    if (g_turn_step <= 0 || snap_free()) return yaw;
    float a = roundf(yaw / g_turn_step) * g_turn_step;
    while (a > 180) a -= 360;
    while (a <= -180) a += 360;
    return a;
}
// a piece's two ends at (x, z) facing yaw, width w: [0] where karts come in (its back; a loop's way in), [1] where
// they leave (its front; a loop's way out, LOOP_GAP + w right of the way in)
static void piece_ends(int kind, float w, float l, float yaw, float x, float z, V3 out[2]) {
    const float yr = yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr), rx = fz, rz = -fx;
    if (kind == PIECE_LOOP) { const float D = w + LOOP_GAP; out[0] = V3{x, 0, z}; out[1] = V3{x + rx * D, 0, z + rz * D}; }
    else { out[0] = V3{x - fx * l / 2, 0, z - fz * l / 2}; out[1] = V3{x + fx * l / 2, 0, z + fz * l / 2}; }
}
// a piece dragged to (x, z): its back onto another piece's front, or its front onto another's back, the nearest
// within SNAP_R; then it takes that piece's facing and width (in its own limits). false: nothing near.
static bool piece_snap(int self, float& x, float& z, float& yaw, float& w) {
    g_snap_lock = -1;
    if (!g_snap_pieces || snap_free()) return false;
    const Obj& P = E.trk.objects[self];
    const int pk = piece_kind_of(P.kind);
    if (piece_building(pk)) return false;               // (buildings have no ends to join)
    float best = SNAP_R, bx = x, bz = z, byaw = yaw, bw = w;
    for (int k = 0; k < (int)E.trk.objects.size(); k++) {
        const Obj& Q = E.trk.objects[k];
        if (k == self || Q.type != "piece" || piece_building(piece_kind_of(Q.kind))) continue;
        V3 qe[2]; piece_ends(piece_kind_of(Q.kind), Q.pw, Q.pl, Q.yaw, Q.x, Q.z, qe);
        const float nw = std::clamp(Q.pw, piece_limit(pk, 0)[0], piece_limit(pk, 0)[1]);
        const float nl = pk == PIECE_LOOP ? P.ph : P.pl;
        for (int side = 0; side < 2; side++) {
            V3 pe[2]; piece_ends(pk, nw, nl, Q.yaw, x, z, pe);
            const V3 &a = pe[side], &b = qe[1 - side];
            const float d = hypotf(a.x - b.x, a.z - b.z);
            if (d < best) { best = d; bx = x + b.x - a.x; bz = z + b.z - a.z; byaw = Q.yaw; bw = nw; g_snap_lock = k; g_snap_at = b; }
        }
    }
    if (g_snap_lock < 0) return false;
    x = bx; z = bz; yaw = byaw; w = bw;
    return true;
}
// an object dragged to (gx, gz) (the mouse, and tests' --objmove): snapped as set above, then moved (a launch pad's
// target and a creature's path move with it)
// the finish line and checkpoints sit on the road / ground: the race route runs through them at their height (no road
// joined into a loop: the ground follows it), and in the game their trigger boxes stand on the route
static bool obj_grounded(const Obj& o) { return o.type == "finish" || o.type == "checkpoint"; }
// "route_on_ground" (a race route that is no road, on ground placed by hand): the route's heights are the surface's
// under it (trackbuild.route_heights: a road or room, else the ground's mesh; across a gap in the ground straight
// between the two sides), and the finish line and checkpoints sit on it. Called when the net or the ground changed;
// true when anything moved.
// a racing line drawn by hand: at (x, z) the surface it lies on (a road, a room, the ground's mesh) - the highest one
// not more than ROUTE_ABOVE over the line's own height y (a road passing over it is not taken: 2026-12-08, the line used
// to take the highest surface of all and jumped onto it); none (or all of them higher): false, it runs at its own
// height there, as drawn (over a pit). trackbuild.route_heights the same
static const float ROUTE_ABOVE = 4.0f;
// objects driven on (user 2026-12-09: racing line points onto the loop): the floors of the objects karts collide with, as
// drawn (floor_index_from_pick, after road_geometry), on a FLOOR_CELL grid; route_surface takes them as surfaces too
// (trackbuild.route_on_objects the same). g_floor_rev: changed when they did (the line is seated again)
static const float FLOOR_CELL = 20.0f;
static std::vector<V3> g_floor_tris;
static std::map<std::pair<int, int>, std::vector<int>> g_floor_grid;
static int g_floor_rev = 0;
static bool floor_at(float x, float z, float y, float* out) {   // the highest object floor at (x, z) not over y
    auto it = g_floor_grid.find({(int)floorf(x / FLOOR_CELL), (int)floorf(z / FLOOR_CELL)});
    if (it == g_floor_grid.end()) return false;
    bool any = false; float hi = -1e30f;
    for (int t : it->second) {
        const V3 &a = g_floor_tris[t], &b = g_floor_tris[t + 1], &c = g_floor_tris[t + 2];
        const float d = (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x);
        if (fabsf(d) < 1e-9f) continue;
        const float u = ((b.x - x) * (c.z - z) - (b.z - z) * (c.x - x)) / d, v = ((c.x - x) * (a.z - z) - (c.z - z) * (a.x - x)) / d, w = 1 - u - v;
        if (u < -1e-4f || v < -1e-4f || w < -1e-4f) continue;
        const float h = u * a.y + v * b.y + w * c.y;
        if (h <= y && h > hi) { hi = h; any = true; }
    }
    if (any) *out = hi;
    return any;
}
static bool route_surface(float x, float z, float y, float* out) {
    std::vector<Hit> hits; E.net.surface(x, z, 0, hits);
    float hi = -1e30f; bool under = false;
    auto take = [&](float h) { if (h <= y + ROUTE_ABOVE) { under = true; hi = std::max(hi, h); } };
    for (const Hit& h : hits) take(h.h);
    float g; if (g_ground.mesh_at(x, z, &g)) take(g);
    if (floor_at(x, z, y + ROUTE_ABOVE, &g)) take(g);   // (an object's floor: a piece, a shape, a model...)
    if (under) *out = hi;
    return under;
}
static bool seat_route() {
    if (!route_free(E.trk)) return false;
    bool moved = false;
    std::vector<Hit> hits;
    static std::vector<float> y0; static int y0_rev = -1;   // (a hand line: its heights as built from its points)
    for (RoadN& A : E.net.R) {
        if (!A.hidden || A.n < 1) continue;
        if (hand_line_used(E.trk)) {
            if (y0_rev != E.net_rev || (int)y0.size() != A.n) { y0.assign(A.n, 0.0f); for (int i = 0; i < A.n; i++) y0[i] = A.c[i].y; y0_rev = E.net_rev; }
            std::vector<float> hs(A.n, 0.0f);
            for (int i = 0; i < A.n; i++) { float y; hs[i] = route_surface(A.c[i].x, A.c[i].z, y0[i], &y) ? y : y0[i]; if (std::fabs(hs[i] - A.c[i].y) > 1e-4f) moved = true; }
            A.set_heights(hs);
            continue;
        }
        std::vector<float> hs(A.n, 0.0f); std::vector<int> kn;
        for (int i = 0; i < A.n; i++) {
            E.net.surface(A.c[i].x, A.c[i].z, 0, hits);
            float y = -1e30f; for (auto& h : hits) y = std::max(y, h.h);
            if (!hits.empty() || g_ground.mesh_at(A.c[i].x, A.c[i].z, &y)) { hs[i] = y; kn.push_back(i); }
        }
        if (kn.empty()) continue;                           // (no surface anywhere under it: the heights it had)
        for (size_t k = 0; k < kn.size(); k++) {            // (trackbuild.fill_gaps)
            const int i = kn[k], j = kn[(k + 1) % kn.size()];
            int span = ((j - i) % A.n + A.n) % A.n; if (!span) span = A.n;
            for (int q = 1; q < span; q++) hs[(i + q) % A.n] = hs[i] + (hs[j] - hs[i]) * q / span;
        }
        for (int i = 0; i < A.n; i++) if (std::fabs(hs[i] - A.c[i].y) > 1e-4f) moved = true;
        A.set_heights(hs);
    }
    for (Obj& o : E.trk.objects)
        if (obj_grounded(o)) { const float y = obj_height(o.x, o.z); if (std::fabs(y - o.y) > 0.004f) { o.y = y; moved = true; } }
    return moved;
}
// the Ground tool's "The racing line follows the ground": turned on or off with the ground kept as it is (its heights
// become edits on the ground as made the other way: ground_keep_shape)
static void set_route_follow(bool on) {
    if (E.trk.route_on_ground == on) return;
    const Ground Ga = g_ground;
    E.trk.route_on_ground = on;
    if (!E.trk.ground_auto && Ga.on && !Ga.B.empty()) {
        const Net nn = build_net(E.trk);
        Ground Gb; Gb.build(E.trk, nn);
        ground_keep_shape(Ga, Gb, E.trk.ground_edits);
    }
    E.changed(); E.ground_rev++;
}
// the Ground tool's "New ground at the roads' height" ("ground_road_level"): turned on or off with the ground there kept
// as it is (ground_keep_shape); the ground placed after it is made the new way
static void set_road_level(bool on) {
    if (E.trk.ground_road_level == on) return;
    const Ground Ga = g_ground;
    E.trk.ground_road_level = on;
    if (!E.trk.ground_auto && Ga.on && !Ga.B.empty()) {
        const Net nn = build_net(E.trk);
        Ground Gb; Gb.build(E.trk, nn);
        ground_keep_shape(Ga, Gb, E.trk.ground_edits);
    }
    E.changed(); E.ground_rev++;
}
// a road's change (its walls on or off) with the ground kept as it is (ground_keep_shape; user 2026-12-08: "Enabling or
// disabling road walls bend ground geometry"); the caller takes the undo step
template <class F> static void ground_kept(F change) {
    const Ground Ga = g_ground;
    change();
    if (!E.trk.ground_auto && Ga.on && !Ga.B.empty()) {
        const Net nn = build_net(E.trk);
        Ground Gb; Gb.build(E.trk, nn);
        ground_keep_shape(Ga, Gb, E.trk.ground_edits);
    }
    E.changed(); E.ground_rev++;
}
// the Ground tool's "Join to the road's edge" switch (Place: brush and Area; ground.h ground_join_cells)
// a switch (on / off), drawn as a pill with a knob; true when clicked (*v turned over)
static bool toggle_switch(const char* id, bool* v) {
    const float h = ImGui::GetFrameHeight(), w = h * 1.8f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (hit) *v = !*v;
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bg = *v ? (hov ? IM_COL32(90, 165, 100, 255) : IM_COL32(70, 140, 80, 255)) : (hov ? IM_COL32(110, 110, 122, 255) : IM_COL32(85, 85, 96, 255));
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, h / 2);
    const float r = h / 2 - 3;
    dl->AddCircleFilled(ImVec2(*v ? p.x + w - r - 3 : p.x + r + 3, p.y + h / 2), r, IM_COL32(240, 240, 240, 255));
    return hit;
}
// a chain button (two links: joined when on, apart when off); true when clicked
static bool chain_button(const char* id, bool on) {
    const float s = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, ImVec2(s, s));
    const bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (on || hov) dl->AddRectFilled(p, ImVec2(p.x + s, p.y + s), on ? IM_COL32(50, 90, 150, 255) : IM_COL32(70, 70, 80, 255), 4);
    const ImU32 c = on ? IM_COL32(235, 240, 255, 255) : IM_COL32(170, 170, 180, 255);
    const float cx = p.x + s / 2, cy = p.y + s / 2, lw = s * 0.22f, lh = s * 0.30f, gap = on ? -s * 0.06f : s * 0.08f, t = 1.8f;
    // (two upright links, one above the other: overlapping when on)
    dl->AddRect(ImVec2(cx - lw / 2, cy - gap / 2 - lh), ImVec2(cx + lw / 2, cy - gap / 2 + (on ? s * 0.04f : 0)), c, lw / 2, 0, t);
    dl->AddRect(ImVec2(cx - lw / 2, cy + gap / 2 - (on ? s * 0.04f : 0)), ImVec2(cx + lw / 2, cy + gap / 2 + lh), c, lw / 2, 0, t);
    if (!on) dl->AddLine(ImVec2(cx - s * 0.22f, cy + s * 0.06f), ImVec2(cx + s * 0.22f, cy - s * 0.06f), c, 1.5f);
    return hit;
}
static void join_ui(const char* id) {
    ImGui::Checkbox((std::string("Join to the road's edge##") + id).c_str(), &GROUND_JOIN);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ground you place next to a road is joined to the road's edge: the squares between are filled in\nand the corners that lie on the road are moved onto its edge, so no gap or slit is left between\nthe ground and the road. Only inside the brush (or the area); ground placed with this off stays\nas it is.");
}
// their trigger boxes in the game: the finish line the stock one moved there and sized (trackbuild.finish_size: its width
// and height, 8 deep, its bottom 3.26 under the line's foot; one made before it had a size: the game's 90.2 x 42.9), a
// checkpoint trackbuild.user_checkpoints' (its width and height - CHECKPOINT_HIGH 30 -, 5 deep, its bottom 2 under);
// half sizes, lift
static void gate_box(const Obj& o, float* hx, float* hy, float* hz, float* up) {
    const float h = gate_high(o) / 2;
    if (o.type == "finish") { *hx = std::max(4.0f, o.cw) / 2; *hy = h; *hz = 4.0f; *up = h - 3.26f; }
    else { *hx = std::max(4.0f, o.cw) / 2; *hy = h; *hz = 2.5f; *up = h - 2.0f; }
}
static void obj_drag_to(int k, float gx, float gz) {
    Obj& o = E.trk.objects[k];
    float nx = grid_snap(gx), nz = grid_snap(gz), yaw = o.yaw, w = o.pw;
    if (o.type == "piece") {
        float px = gx, pz = gz;
        if (piece_snap(k, px, pz, yaw, w)) { nx = px; nz = pz; }   // (onto another piece's end; no turning along the road:
    }                                                             //  user 2026-12-05)
    o.autop = false;
    const float dx = nx - o.x, dz = nz - o.z;
    o.x = nx; o.z = nz; o.yaw = yaw;
    if (g_snap_ground || obj_grounded(o)) o.y = obj_height(nx, nz);   // (else it keeps its height: Snapping, Snap to ground)
    if (o.type == "piece") o.pw = w;
    if (o.type == "launch") { o.tx += dx; o.tz += dz; o.ty = obj_height(o.tx, o.tz); for (auto& L : o.lands) { L[0] += dx; L[2] += dz; L[1] = obj_height(L[0], L[2]); } }
    for (auto& pt : o.path) { pt.first += dx; pt.second += dz; }
    E.geo_dirty = true; E.dirty = true;
}

// ---------------------------------------------------------------- several objects at once, and prefabs (plan 4.4)
// Ctrl+click picks or drops an object, Ctrl+drag a box picks the ones in it; the group moves together (drag one of
// them), turns about its middle (R / Shift+R), is copied, deleted, or saved as a prefab: a file in prefabs/ beside
// the editor, placed from the Prefabs list (turned to the road where it goes as it was to the road where it was saved).
static bool obj_tool(int t) { return (t >= 3 && t <= 5) || t == 7; }   // the tools that place objects (7: Triggers; 2: Hazards, 2026-12-04)
// the View menu (what the 3D view shows; not saved with the project)
struct ViewShow { bool roads = true, ground = true, grid = true, sky = true, lines = true, scenery = true, pieces = true, items = true,
                  gameplay = true, triggers = true, zones = true, handles = true, arrows = false, racing = false, markers = false; };
static bool g_road_draw = false;                           // Road tool: clicks add points (Draw; on for a new road, Esc stops)
static bool g_ai_view = false, g_ai_curv = true, g_ai_odds = true;   // the AI tool is open; its view: corner sharpness, branch odds
static ViewShow g_view;
static int obj_group(const Obj& o) {                       // 0 scenery & models, 1 pieces, 2 items, 3 gameplay, 4 triggers
    if (o.type == "piece" || o.type == "shape") return 1;
    if (o.type == "item" || o.type == "potion" || o.type == "row") return 2;
    if (o.type == "boost" || o.type == "launch" || o.type == "knight" || o.type == "creature") return 3;
    if (o.type == "mover" || o.type == "lever" || o.type == "timer" || o.type == "counter" || o.type == "sound" || o.type == "finish" || o.type == "checkpoint") return 4;
    if (o.type == "unused") return 4;                        // (their buttons: the Triggers tool)
    return 0;
}
static bool g_ctx_req = false, g_ctx_open = false, g_ctx_hit = false;   // the 3D view's right-click menu
static float g_rc_xy[2], g_rc_move = 0; static Uint64 g_rc_t = 0; static int g_ctx_obj = -1; static V3 g_ctx_pt{0, 0, 0};
static float g_ctx_scr[2];
static int g_ptab_want = -1;              // the Picked window's tab to open (0 Settings, 1 Place)
static bool g_along_open = false;         // ... with Copies along the road open
static bool g_panels_hidden = false;      // F11 / View: the side panels slid away (the 3D view the whole width)
static float g_picked_h = 300, g_picked_used_h = 0;   // the Picked window: its content's height (last frame), the height used
static bool g_picked_shown = false;       //   ... drawn this frame (the right panel starts below it)
static char g_list_search[64] = "";       // the object list's search
static const Layer* layer_of(const Obj& o) {
    if (o.layer.empty()) return nullptr;
    for (const Layer& L : E.trk.layers) if (L.name == o.layer) return &L;
    return nullptr;
}
static bool layer_hidden(const Obj& o) { const Layer* L = layer_of(o); return L && L->hidden; }
static bool obj_locked(const Obj& o) { const Layer* L = layer_of(o); return L && L->locked; }
static bool view_shows(const Obj& o) {
    if (const Layer* L = layer_of(o); L && L->hidden) return false;   // (its layer hidden)
    const int g = obj_group(o);
    return g == 0 ? g_view.scenery : g == 1 ? g_view.pieces : g == 2 ? g_view.items : g == 3 ? g_view.gameplay : g_view.triggers;
}
static int cp_number(int k) {                             // a checkpoint's place in the race (1 = the first after the finish line)
    int n = 0; for (int q = 0; q <= k && q < (int)E.trk.objects.size(); q++) n += E.trk.objects[q].type == "checkpoint"; return n;
}
static bool obj_pickable(const Obj& o, int) { return !obj_locked(o); }   // (a click picks any object, whichever tool is open; not a locked layer's)
static int obj_tool(const Obj& o) {                         // the tool an object is set in: Game models, or Triggers
    return obj_group(o) == 4 ? 7 : 3;
}
static bool g_box = false; static float g_box0[2], g_box1[2];   // a box being dragged (Ctrl+drag; screen)
static bool g_group_drag = false; static int g_group_k = -1;    // the group being dragged by object k
static int g_group_ctrl_k = -1; static float g_group_ctrl_xy[2];   // Ctrl pressed on a group member: a drag moves the group,
                                                                   //  a click (no move) takes it out (user 2026-12-04)
static bool in_multi(int k) { return std::find(g_multi.begin(), g_multi.end(), k) != g_multi.end(); }
static void multi_set(std::vector<int> v) {
    std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end());
    g_multi = v; g_multi_n = E.trk.objects.size();
}
static void multi_check() {                                 // every frame: objects added or deleted elsewhere drop the group
    if (g_multi_n != E.trk.objects.size()) { g_multi.clear(); g_multi_n = E.trk.objects.size(); g_group_drag = false; }
}
static void multi_toggle(int k, int tool) {                 // Ctrl+click: in or out (the object picked before joins first)
    std::vector<int> v = g_multi;
    if (v.empty() && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && E.obj != k && obj_pickable(E.trk.objects[E.obj], tool)) v.push_back(E.obj);
    auto it = std::find(v.begin(), v.end(), k);
    if (it != v.end()) v.erase(it); else v.push_back(k);
    multi_set(v);
    E.obj = in_multi(k) ? k : (g_multi.empty() ? -1 : g_multi.back());
}
static V3 multi_centre(const std::vector<Obj>& objs, const std::vector<int>& ks) {
    V3 c{0, 0, 0}; if (ks.empty()) return c;
    for (int k : ks) { c.x += objs[k].x; c.y += objs[k].y; c.z += objs[k].z; }
    c.x /= ks.size(); c.y /= ks.size(); c.z /= ks.size();
    return c;
}
static float wrap180(float a) { while (a > 180) a -= 360; while (a <= -180) a += 360; return a; }
// the picked object's gizmo (object tools, one object picked): a ring on the ground round it with a handle where it
// faces (drag: turn it, in 15 degree steps unless Shift); two arrows on the ground, red along x and blue along z
// (drag: move it along that line only); a green arrow straight up from it (drag it: raise or lower it, to whole units
// unless Shift; not in the map view). As Blender's: grabbed anywhere on the shaft or head, lit when the mouse is over it.
// Dragging the object itself moves it about.
static int g_giz = 0;                                      // 0 none, 1 turning, 2 raising, 3 along x, 4 along z, 6 / 7 / 8 the rotate
                                                           // rings about x / up / z, 9 the view ring, 10 the free turn (a drag)
struct Rot3 { float m[3][3]; };                            // (a turn: rows; world x, y up, z)
static Rot3 g_rot0, g_rot_cur;                             // (the rings: the object's turn at the start; the free turn: as it is)
static float g_rot0e[3];                                   // (the same start as Rotation values: turn, tip forward, turn over)
static float g_rot_axis[3] = {0, 1, 0}, g_rot_c[2] = {0, 0}, g_rot_prev = 0, g_rot_acc = 0, g_rot_sgn = 1, g_rot_last[2] = {0, 0};
                                                           // (a ring: its axis, its middle on screen, the mouse's last angle round
                                                           //  it, the angle so far, which way round on screen; the free turn: the
                                                           //  mouse's last place)
static float g_giz_y0 = 0, g_giz_my0 = 0, g_giz_ppu = 1;   // (raising: the height and mouse y at the start, pixels per unit)
static float g_giz_x0 = 0, g_giz_z0 = 0, g_giz_mx0 = 0, g_giz_dir[2] = {1, 0};   // (along x / z: where it was, the mouse x,
static bool g_giz_moved = false;                                               //  the arrow's way on screen; the arrow
                                                                                //  clicked: +1 up / -1 down; moved yet)
static float g_grab_off[2];                                // (an object dragged by any spot on it: that spot's offset on the
                                                           //  ground plane from the object's middle, kept while dragging)
static const float GIZ_MID = 11.0f;                        // the gizmo's middle dot: grabbed this near (pixels) - the free drag
static const float GIZ_GRAB = 11.0f;                       // how near (pixels) an arrow's shaft or head the mouse grabs it
static float giz_arm(float r) { return std::max(7.0f, r * 0.6f); }   // the side arrows' length (inside the ring)
// a road point's arrows (user 2026-12-08: "make the road piece draggable upwards ... the same visual controls as
// objects"): the picked point of the Road tool gets the objects' x (red), Y (green, up) and z (blue) arrows, a fixed
// size on screen (PGIZ_PX); dragging the point itself still moves it along the ground
static int g_pgiz = 0;                                     // 0 none, 2 Y, 3 along x, 4 along z (a drag)
static float g_pgiz_p0[3], g_pgiz_m0[2], g_pgiz_dir[2] = {1, 0}, g_pgiz_ppu = 1;   // (where it was, the mouse, the arrow on screen)
static const float PGIZ_PX = 70.0f;
// an arrow (Blender's): a thick shaft from p0 and a cone head at p1
static void draw_arrow(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 c, bool hot) {
    const float vx = p1.x - p0.x, vy = p1.y - p0.y, l = hypotf(vx, vy);
    if (l < 1) return;
    const float ux = vx / l, uy = vy / l, w = hot ? 4.2f : 3.0f, hl = hot ? 15.0f : 12.5f, hw = hot ? 6.8f : 5.5f;
    const ImVec2 b(p1.x - ux * hl, p1.y - uy * hl);
    dl->AddLine(ImVec2(p0.x + ux * 0.15f * l, p0.y + uy * 0.15f * l), b, IM_COL32(15, 20, 25, 160), w + 2.5f);   // (an outline)
    dl->AddLine(ImVec2(p0.x + ux * 0.15f * l, p0.y + uy * 0.15f * l), b, c, w);
    const ImVec2 q0(b.x - uy * hw, b.y + ux * hw), q1(b.x + uy * hw, b.y - ux * hw), tip(p1.x + ux * 2, p1.y + uy * 2);
    dl->AddTriangleFilled(tip, q0, q1, c);
    dl->AddTriangle(tip, q0, q1, IM_COL32(15, 20, 25, 200), 1.5f);
}
static const float RING_PX = 52.0f;                        // the rotate rings' radius on screen (pixels; the white one 1.25 times)
static float giz_radius(const Obj& o) {
    if (o.type == "piece" || o.type == "shape") return std::max(o.pw, o.pl) * 0.5f + 6.0f;
    if (o.type == "finish" || o.type == "checkpoint") return o.cw * 0.5f + 4.0f;
    if (o.type == "mover") return 22.0f * std::max(1.0f, o.mv_size);
    return 14.0f;
}
// which way an object's Rotation turns it: stock scenery and plants are drawn as the game's render instances (a
// level's own: their model turned the other way, testtrack.level_header), so their Rotation turns them clockwise seen
// from above where every other object turns anticlockwise; the gizmo, Q / E, the slider and group turns go by the
// way the object really faces (obj_face: forward (sin, cos)), so all turn alike (user 2026-12-05: "Many objects
// rotate to the opposite way when dragging the blue arc rotation line")
static float obj_sense(const Obj& o) { return o.type == "scenery" || o.type == "plant" ? -1.0f : 1.0f; }
static float obj_face(const Obj& o) { return wrap180(obj_sense(o) * o.yaw); }
// an object's whole turn (obj_flippable: facing, tipped, turned over; roll_model / trackbuild.roll_place) as a rotation:
// Ry(face) Rx(pitch) Rz(roll) - its front (local z) along (sin face, 0, cos face) turned; each right-handed (Rz: x to
// up, Rx: up to front). obj_set_rot takes it back to the three angles (any turn: the rings and the free turn compose)
static Rot3 rot_mul(const Rot3& a, const Rot3& b) {
    Rot3 r{}; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}
static Rot3 rot_axis(const float* k0, float deg) {         // (Rodrigues: right-handed about the unit axis k)
    float k[3] = {k0[0], k0[1], k0[2]}; const float l = sqrtf(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
    Rot3 r{}; r.m[0][0] = r.m[1][1] = r.m[2][2] = 1;
    if (l < 1e-9f) return r;
    for (float& v : k) v /= l;
    const float t = deg * 0.01745329f, c = cosf(t), s = sinf(t), C = 1 - c;
    r.m[0][0] = c + k[0] * k[0] * C;        r.m[0][1] = k[0] * k[1] * C - k[2] * s; r.m[0][2] = k[0] * k[2] * C + k[1] * s;
    r.m[1][0] = k[1] * k[0] * C + k[2] * s; r.m[1][1] = c + k[1] * k[1] * C;        r.m[1][2] = k[1] * k[2] * C - k[0] * s;
    r.m[2][0] = k[2] * k[0] * C - k[1] * s; r.m[2][1] = k[2] * k[1] * C + k[0] * s; r.m[2][2] = c + k[2] * k[2] * C;
    return r;
}
static Rot3 obj_rot(const Obj& o) {
    static const float X[3] = {1, 0, 0}, Y[3] = {0, 1, 0}, Z[3] = {0, 0, 1};
    return rot_mul(rot_axis(Y, obj_face(o)), rot_mul(rot_axis(X, o.pitch), rot_axis(Z, o.roll)));
}
static void obj_set_rot(Obj& o, const Rot3& R) {
    auto r2 = [](float a) { a = roundf(a * 100) / 100; return a == 0 ? 0.0f : wrap180(a); };   // (0.01 degree: no float dust)
    const float sp = std::clamp(-R.m[1][2], -1.0f, 1.0f), p = asinf(sp) * 57.29578f;
    float face, roll;
    if (fabsf(sp) > 0.99999f) { roll = 0; face = atan2f(-R.m[2][0], R.m[0][0]) * 57.29578f; }   // (straight up / down: the roll in the facing)
    else { roll = atan2f(R.m[1][0], R.m[1][1]) * 57.29578f; face = atan2f(R.m[0][2], R.m[2][2]) * 57.29578f; }
    o.yaw = r2(obj_sense(o) * r2(face)); o.pitch = r2(p); o.roll = r2(roll); o.autop = false;
}
// snapping a turn (rings, free turn, Rotation fields): the Rotation values that changed from e0 land on whole turn steps
// (15: 0, 15, 30 ... - not 15 steps from where it was; user 2026-12-08 "Snap rotation setting doesn't seem to apply
// correctly"). Shift or a turn step of "any": as it is. face_only: just the turn (the ring about up)
static void rot_snap_changed(Obj& o, const float e0[3], bool face_only) {
    if (g_turn_step <= 0 || snap_free()) return;
    auto sn = [](float a) { a = wrap180(roundf(a / g_turn_step) * g_turn_step); return a == 0 ? 0.0f : a; };
    const float f = obj_face(o);
    if (face_only || fabsf(wrap180(f - e0[0])) > 0.05f) o.yaw = wrap180(obj_sense(o) * sn(f));
    if (face_only) return;
    if (fabsf(wrap180(o.pitch - e0[1])) > 0.05f) o.pitch = sn(o.pitch);
    if (fabsf(wrap180(o.roll - e0[2])) > 0.05f) o.roll = sn(o.roll);
}
// a Rotation field: dragged with the mouse it goes in whole turn steps (the drag itself runs on in raw); typed: as typed
static bool rot_field(const char* id, float* v, int n, float* raw, bool* dragging) {
    float w[3];
    for (int q = 0; q < n; q++) w[q] = *dragging ? raw[q] : v[q];
    float pre[3] = {w[0], n > 1 ? w[1] : 0, n > 2 ? w[2] : 0};
    const bool ch = n == 3 ? ImGui::DragFloat3(id, w, 0.5f, 0, 0, "%.1f deg") : ImGui::DragFloat(id, w, 0.5f, 0, 0, "%.1f deg");
    const bool drag = ImGui::IsItemActive() && !ImGui::GetIO().WantTextInput;
    *dragging = drag;
    if (!ch) return false;
    const bool snap = drag && g_turn_step > 0 && !snap_free();
    for (int q = 0; q < n; q++) {
        raw[q] = w[q];
        v[q] = snap && fabsf(w[q] - pre[q]) > 1e-4f ? wrap180(roundf(w[q] / g_turn_step) * g_turn_step) : w[q];
    }
    return true;
}
// an object turned a degrees about (cx, cz) (as its facing turns: forward (sin, cos)), then moved by (dx, dz); its
// launch target / sound area and its path with it (heights: obj_ground)
static void obj_xform(Obj& o, float cx, float cz, float a, float dx, float dz) {
    const float r = a * 0.01745329f, c = cosf(r), sn = sinf(r);
    auto rot = [&](float& x, float& z) { const float ux = x - cx, uz = z - cz; x = cx + ux * c + uz * sn + dx; z = cz - ux * sn + uz * c + dz; };
    rot(o.x, o.z);
    const bool tgt = o.type == "launch" || (o.type == "sound" && o.area);
    if (tgt) rot(o.tx, o.tz);
    for (auto& L : o.lands) rot(L[0], L[2]);
    for (auto& pt : o.path) rot(pt.first, pt.second);
    if (a != 0) { o.yaw = wrap180(o.yaw + obj_sense(o) * a); if (o.type == "sound" && o.area) o.ayaw = wrap180(o.ayaw + a); }
    o.autop = false;
}
static void obj_ground(Obj& o) {
    if (!g_snap_ground && !obj_grounded(o)) return;          // (Snapping, Snap to ground; else they keep their heights)
    o.y = obj_height(o.x, o.z);
    if (o.type == "launch" || (o.type == "sound" && o.area)) o.ty = obj_height(o.tx, o.tz);
    for (auto& L : o.lands) L[1] = obj_height(L[0], L[2]);
}
static void multi_move(float dx, float dz) {
    for (int k : g_multi) { Obj& o = E.trk.objects[k]; obj_xform(o, 0, 0, 0, dx, dz); obj_ground(o); }
    E.geo_dirty = true; E.dirty = true;
}
static void multi_turn(float a) {
    const V3 c = multi_centre(E.trk.objects, g_multi);
    for (int k : g_multi) { Obj& o = E.trk.objects[k]; obj_xform(o, c.x, c.z, a, 0, 0); obj_ground(o); }
    E.geo_dirty = true; E.dirty = true;
}
static void multi_delete() {
    std::vector<int> v = g_multi; std::sort(v.rbegin(), v.rend());
    for (int k : v) E.trk.objects.erase(E.trk.objects.begin() + k);
    E.obj = -1; multi_set({});
}
static int next_mover_id() { int m = 0; for (const Obj& o : E.trk.objects) m = std::max(m, o.mid); for (const Hazard& h : E.trk.hazards) m = std::max(m, h.mid); return m + 1; }
// who works the gate / pad / spin patch with this id: "a racer pulls lever 2", "a racer smashes breakable 5", "timer 3
// says so" (joined by " or "; empty: nothing)
static std::string worked_by(int mid) {
    std::string by;
    if (mid < 0) return by;
    for (int q = 0; q < (int)E.trk.objects.size(); q++) {
        const Obj& l = E.trk.objects[q];
        if (l.type != "lever" && l.type != "breakable" && l.type != "timer") continue;
        for (int id : l.opens) if (id == mid) {
            by += (by.empty() ? "" : " or ") + (l.type == "lever" ? "a racer pulls lever " + std::to_string(q + 1) : l.type == "breakable" ? "a racer smashes breakable " + std::to_string(q + 1)
                                                                                                         : "timer " + std::to_string(q + 1) + " says so");
            break;
        }
    }
    for (const Link& L : E.trk.links)
        if ((L.to == "o" + std::to_string(mid) || L.to == "h" + std::to_string(mid)) && (L.in == "on" || L.in == "open" || L.in == "flip")) {
            by += (by.empty() ? "" : " or ") + std::string("a link says so (Logic nodes)"); break;
        }
    return by;
}
// ---- Logic nodes (the Advanced view, LEVEL_EDITOR_PLAN 4.13): the game's real outputs and inputs, in plain words; a
// link joins an output to an input (trackbuild LINK_OUT / LINK_IN: one CONNECTIONS line each). Refs: "race", "o<id>",
// "h<id>"; things without an id yet show as "k<index>" / "j<index>" and get one when first linked or moved.
struct NodePin { const char* key; const char* label; };
struct NodeKind { const char* type; std::vector<NodePin> outs, ins; };
static const std::vector<NodeKind>& node_kinds() {
    static const std::vector<NodeKind> K = {
        {"race", {{"starts", "race starts (green light)"}, {"loaded", "track loaded"}}, {}},
        {"lever", {{"pulled", "pulled"}, {"back", "goes back (its time)"}}, {{"arm", "can be pulled"}, {"disarm", "can't be pulled"}}},
        {"breakable", {{"smashed", "smashed"}, {"broken", "wreck settled"}}, {{"smash", "smash it"}}},
        {"timer", {{"fires", "fires"}, {"ends", "its time ends"}}, {{"start", "start"}, {"stop", "stop"}}},
        {"counter", {{"reached", "reaches its count"}}, {{"add", "count up"}, {"take", "count down"}}},
        {"mover", {{"done", "stopped moving"}}, {{"open", "open"}, {"close", "close"}, {"flip", "turn round"}}},
        {"launch", {{"used", "a racer used it"}}, {{"on", "turn on"}, {"off", "turn off"}}},
        {"boost", {{"used", "a racer used it"}}, {{"on", "turn on"}, {"off", "turn off"}}},
        {"item", {{"picked", "picked up"}}, {{"respawn", "bring back"}}},
        {"potion", {{"picked", "picked up"}}, {{"respawn", "bring back"}}},
        {"sound", {}, {{"play", "play"}, {"stop", "stop"}}},
        {"spin", {{"hit", "spun a racer out"}}, {{"on", "turn on"}, {"off", "turn off"}}},
        {"pit", {{"fell", "a racer fell in"}}, {}},
    };
    return K;
}
static const NodeKind* node_kind(const std::string& t) { for (auto& k : node_kinds()) if (t == k.type) return &k; return nullptr; }
static std::string pin_label(const std::string& type, const std::string& key, bool out) {
    if (const NodeKind* k = node_kind(type)) for (const NodePin& p : out ? k->outs : k->ins) if (key == p.key) return p.label;
    return key;
}
struct LNode { std::string ref, title, type; int obj = -1, haz = -1; float x = 0, y = 0, w = 200, h = 40; };
static std::string obj_ref(int k) { const Obj& o = E.trk.objects[k]; return o.mid >= 0 ? "o" + std::to_string(o.mid) : "k" + std::to_string(k); }
static std::string haz_ref(int k) { const Hazard& h = E.trk.hazards[k]; return h.mid >= 0 ? "h" + std::to_string(h.mid) : "j" + std::to_string(k); }
static std::string node_title_obj(int k) {
    const Obj& o = E.trk.objects[k]; const std::string n = std::to_string(k + 1);
    if (o.type == "mover") return std::string(MOVER_KINDS[mover_kind_of(o.kind)].name) + " " + std::to_string(o.mid);
    if (o.type == "lever") return "Lever " + n;
    if (o.type == "timer") return "Timer " + n;
    if (o.type == "counter") return "Counter " + n + " (" + std::to_string(o.ccount) + ")";
    if (o.type == "breakable") return "Breakable " + n + " (" + o.model + ")";
    if (o.type == "launch") return "Launch pad " + n;
    if (o.type == "boost") return "Speed pad " + n;
    if (o.type == "item") return "Item box " + n;
    if (o.type == "potion") return "Potion " + n;
    if (o.type == "sound") return "Sound " + n + " (" + o.kind + ")";
    return o.type + " " + n;
}
// the thing a ref names, for the lists: "Lever 3", "Spin patch 1", "Race"; "(gone)" when deleted
static std::string ref_title(const std::string& r) {
    if (r == "race") return "Race";
    if (r.size() > 1 && r[0] == 'k') { const int k = atoi(r.c_str() + 1); if (k >= 0 && k < (int)E.trk.objects.size()) return node_title_obj(k); }
    if (r.size() > 1 && r[0] == 'j') { const int k = atoi(r.c_str() + 1); if (k >= 0 && k < (int)E.trk.hazards.size()) return std::string(E.trk.hazards[k].kind ? "Spin patch " : "Pit ") + std::to_string(k + 1); }
    if (r.size() > 1 && r[0] == 'o') { const int id = atoi(r.c_str() + 1); for (int k = 0; k < (int)E.trk.objects.size(); k++) if (E.trk.objects[k].mid == id) return node_title_obj(k); }
    if (r.size() > 1 && r[0] == 'h') { const int id = atoi(r.c_str() + 1); for (int k = 0; k < (int)E.trk.hazards.size(); k++) if (E.trk.hazards[k].mid == id) return std::string(E.trk.hazards[k].kind ? "Spin patch " : "Pit ") + std::to_string(k + 1); }
    return "(gone)";
}
static std::string ref_type(const std::string& r) {
    if (r == "race") return "race";
    if (r.size() > 1 && r[0] == 'k') { const int k = atoi(r.c_str() + 1); if (k >= 0 && k < (int)E.trk.objects.size()) return E.trk.objects[k].type; }
    if (r.size() > 1 && r[0] == 'j') { const int k = atoi(r.c_str() + 1); if (k >= 0 && k < (int)E.trk.hazards.size()) return E.trk.hazards[k].kind ? "spin" : "pit"; }
    if (r.size() > 1 && r[0] == 'o') { const int id = atoi(r.c_str() + 1); for (const Obj& o : E.trk.objects) if (o.mid == id) return o.type; }
    if (r.size() > 1 && r[0] == 'h') { const int id = atoi(r.c_str() + 1); for (const Hazard& h : E.trk.hazards) if (h.mid == id) return h.kind ? "spin" : "pit"; }
    return "";
}
static bool g_nodes_open = false, g_nodes_all = false;
static float g_nodes_pan[2] = {0, 0};
static int g_link_node = -1; static std::string g_link_pin;      // a link being dragged from this node's output
static void node_ensure_ref(LNode& n) {                     // a thing without an id gets one (it is linked or moved)
    if (n.obj >= 0 && E.trk.objects[n.obj].mid < 0) E.trk.objects[n.obj].mid = next_mover_id();
    if (n.haz >= 0 && E.trk.hazards[n.haz].mid < 0) E.trk.hazards[n.haz].mid = next_mover_id();
    n.ref = n.obj >= 0 ? obj_ref(n.obj) : n.haz >= 0 ? haz_ref(n.haz) : n.ref;
}
static void nodes_window(float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h));
    if (!ImGui::Begin("Logic nodes (advanced)", &g_nodes_open, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse)) { ImGui::End(); return; }
    ImGuiIO& io = ImGui::GetIO();
    ImGui::TextWrapped("Drag from an output (right) to an input (left) to link them. Right drag: pan.");
    ImGui::Checkbox("Show item boxes, sounds and breakables", &g_nodes_all);
    ImGui::SameLine();
    if (ImGui::Button("Tidy up")) { E.snapshot(); E.trk.node_pos.clear(); g_nodes_pan[0] = g_nodes_pan[1] = 0; E.dirty = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every box back to its first place, in three columns.");
    // the boxes: the race, logic things, gates, pads, hazards (+ item boxes, sounds, breakables when linked or asked for)
    std::set<std::string> linked;
    for (const Link& L : E.trk.links) { linked.insert(L.from); linked.insert(L.to); }
    std::vector<LNode> nodes;
    { LNode n; n.ref = "race"; n.title = "Race"; n.type = "race"; nodes.push_back(n); }
    for (int k = 0; k < (int)E.trk.objects.size(); k++) {
        const Obj& o = E.trk.objects[k];
        if (!node_kind(o.type)) continue;
        const bool basic = o.type == "lever" || o.type == "timer" || o.type == "counter" || o.type == "mover" || o.type == "launch" || o.type == "boost" ||
                           (o.type == "breakable" && !o.opens.empty());
        if (!basic && !g_nodes_all && !linked.count(obj_ref(k))) continue;
        LNode n; n.ref = obj_ref(k); n.title = node_title_obj(k); n.type = o.type; n.obj = k; nodes.push_back(n);
    }
    for (int k = 0; k < (int)E.trk.hazards.size(); k++) {
        LNode n; n.ref = haz_ref(k); n.type = E.trk.hazards[k].kind ? "spin" : "pit";
        n.title = std::string(E.trk.hazards[k].kind ? "Spin patch " : "Pit ") + std::to_string(k + 1); n.haz = k; nodes.push_back(n);
    }
    const float side = 270;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    // each box as wide as its words; three columns (things racers do, timers and counters, what they work), 50 apart
    auto col_of = [](const std::string& t) { return (t == "timer" || t == "counter") ? 1 : (t == "mover" || t == "launch" || t == "boost" || t == "spin" || t == "sound") ? 2 : 0; };
    float colW[3] = {0, 0, 0}, colY[3] = {10, 10, 10};
    for (LNode& n : nodes) {
        const NodeKind* nk = node_kind(n.type);
        float tw = ImGui::CalcTextSize(n.title.c_str()).x + 14;
        for (auto& p : nk->ins) tw = std::max(tw, ImGui::CalcTextSize(p.label).x + 30);
        for (auto& p : nk->outs) tw = std::max(tw, ImGui::CalcTextSize(p.label).x + 30);
        n.w = std::max(150.0f, tw);
        n.h = 26 + 18.0f * (nk->outs.size() + nk->ins.size()) + 6;
        colW[col_of(n.type)] = std::max(colW[col_of(n.type)], n.w);
    }
    const float colX[3] = {10, 10 + colW[0] + 50, 10 + colW[0] + 50 + colW[1] + 50};
    for (LNode& n : nodes) {
        const int col = col_of(n.type);
        auto it = E.trk.node_pos.find(n.ref);
        if (it != E.trk.node_pos.end()) { n.x = it->second.first; n.y = it->second.second; }
        else { n.x = colX[col]; n.y = colY[col]; }
        colY[col] += n.h + 12;
    }
    ImGui::BeginChild("canvas", ImVec2(std::max(100.0f, avail.x - side - 8), avail.y), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c0 = ImGui::GetCursorScreenPos(), cs = ImGui::GetContentRegionAvail();
    const ImVec2 org(c0.x + g_nodes_pan[0], c0.y + g_nodes_pan[1]);
    for (float gx = std::fmod(g_nodes_pan[0], 40.0f); gx < cs.x; gx += 40) dl->AddLine(ImVec2(c0.x + gx, c0.y), ImVec2(c0.x + gx, c0.y + cs.y), IM_COL32(40, 44, 54, 255));
    for (float gy = std::fmod(g_nodes_pan[1], 40.0f); gy < cs.y; gy += 40) dl->AddLine(ImVec2(c0.x, c0.y + gy), ImVec2(c0.x + cs.x, c0.y + gy), IM_COL32(40, 44, 54, 255));
    std::map<std::string, ImVec2> pin_at;                 // "<ref>|o|<key>" / "<ref>|i|<key>" -> screen point
    for (LNode& n : nodes) {
        const NodeKind* nk = node_kind(n.type); float yy = org.y + n.y + 26;
        for (auto& p : nk->ins) { pin_at[n.ref + "|i|" + p.key] = ImVec2(org.x + n.x, yy + 9); yy += 18; }
        for (auto& p : nk->outs) { pin_at[n.ref + "|o|" + p.key] = ImVec2(org.x + n.x + n.w, yy + 9); yy += 18; }
    }
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(0);
    auto curve = [&](ImVec2 a, ImVec2 b, ImU32 col, float th) {
        const float d = std::max(40.0f, std::fabs(b.x - a.x) * 0.5f);
        dl->AddBezierCubic(a, ImVec2(a.x + d, a.y), ImVec2(b.x - d, b.y), b, col, th);
    };
    // the rule cards' links (grey): lever pulled / breakable wreck / timer fires -> on, open (close); back / ends -> off
    std::vector<std::array<std::string, 4>> card;
    for (int k = 0; k < (int)E.trk.objects.size(); k++) {
        const Obj& o = E.trk.objects[k];
        if ((o.type != "lever" && o.type != "breakable" && o.type != "timer") || o.opens.empty() || !g_view.triggers) continue;
        const std::string from = obj_ref(k), on = o.type == "lever" ? "pulled" : o.type == "breakable" ? "broken" : "fires";
        const std::string back = o.type == "lever" && o.otime > 0 ? "back" : o.type == "timer" ? "ends" : "";
        for (int id : o.opens) {
            for (int q = 0; q < (int)E.trk.objects.size(); q++) {
                const Obj& m = E.trk.objects[q];
                if (m.mid != id || !lever_works(m)) continue;
                const std::string a = m.type == "mover" ? (m.start_open ? "close" : "open") : "on", b = m.type == "mover" ? (m.start_open ? "open" : "close") : "off";
                card.push_back({from, on, obj_ref(q), a});
                if (!back.empty()) card.push_back({from, back, obj_ref(q), b});
            }
            for (int q = 0; q < (int)E.trk.hazards.size(); q++)
                if (E.trk.hazards[q].mid == id && E.trk.hazards[q].kind) { card.push_back({from, on, haz_ref(q), "on"}); if (!back.empty()) card.push_back({from, back, haz_ref(q), "off"}); }
        }
    }
    for (auto& c : card) {
        auto a = pin_at.find(c[0] + "|o|" + c[1]), b = pin_at.find(c[2] + "|i|" + c[3]);
        if (a != pin_at.end() && b != pin_at.end()) curve(a->second, b->second, IM_COL32(150, 150, 160, 200), 1.5f);
    }
    for (const Link& L : E.trk.links) {
        auto a = pin_at.find(L.from + "|o|" + L.out), b = pin_at.find(L.to + "|i|" + L.in);
        if (a != pin_at.end() && b != pin_at.end()) curve(a->second, b->second, IM_COL32(255, 140, 60, 255), 2.5f);
    }
    dl->ChannelsSetCurrent(1);
    int hov_node = -1; std::string hov_pin;
    for (int ni = 0; ni < (int)nodes.size(); ni++) {
        LNode& n = nodes[ni];
        const NodeKind* nk = node_kind(n.type);
        const ImVec2 p0(org.x + n.x, org.y + n.y), p1(p0.x + n.w, p0.y + n.h);
        const ImU32 head = n.type == "race" ? IM_COL32(60, 120, 70, 255) : (n.type == "timer" || n.type == "counter") ? IM_COL32(130, 115, 40, 255)
                         : (n.type == "lever" || n.type == "breakable" || n.type == "item" || n.type == "potion" || n.type == "pit") ? IM_COL32(150, 80, 40, 255)
                         : IM_COL32(60, 85, 140, 255);
        dl->AddRectFilled(p0, p1, IM_COL32(32, 35, 44, 240), 5);
        dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 22), head, 5, ImDrawFlags_RoundCornersTop);
        dl->AddRect(p0, p1, IM_COL32(90, 95, 110, 255), 5);
        dl->AddText(ImVec2(p0.x + 7, p0.y + 4), IM_COL32(240, 240, 245, 255), n.title.c_str());
        ImGui::SetCursorScreenPos(p0);
        ImGui::InvisibleButton(("##nh" + std::to_string(ni)).c_str(), ImVec2(n.w, 22));
        if (ImGui::IsItemActivated()) E.snapshot();
        if (ImGui::IsItemActive() && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) {
            node_ensure_ref(n);
            E.trk.node_pos[n.ref] = {n.x + io.MouseDelta.x, n.y + io.MouseDelta.y}; E.dirty = true;
        }
        float yy = p0.y + 26;
        for (auto& p : nk->ins) {
            const ImVec2 c(p0.x, yy + 9);
            ImGui::SetCursorScreenPos(ImVec2(c.x - 8, c.y - 8));
            ImGui::InvisibleButton(("##ni" + std::to_string(ni) + p.key).c_str(), ImVec2(16 + 120, 16));
            const bool hv = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (hv && g_link_node >= 0) { hov_node = ni; hov_pin = p.key; }
            dl->AddCircleFilled(c, hv && g_link_node >= 0 ? 7.0f : 5.0f, IM_COL32(120, 200, 255, 255));
            dl->AddText(ImVec2(c.x + 10, yy + 1), IM_COL32(210, 215, 225, 255), p.label);
            yy += 18;
        }
        for (auto& p : nk->outs) {
            const ImVec2 c(p1.x, yy + 9);
            const ImVec2 ts = ImGui::CalcTextSize(p.label);
            dl->AddText(ImVec2(c.x - 10 - ts.x, yy + 1), IM_COL32(210, 215, 225, 255), p.label);
            ImGui::SetCursorScreenPos(ImVec2(c.x - 8, c.y - 8));
            ImGui::InvisibleButton(("##no" + std::to_string(ni) + p.key).c_str(), ImVec2(16, 16));
            if (ImGui::IsItemActivated()) { g_link_node = ni; g_link_pin = p.key; }
            dl->AddCircleFilled(c, ImGui::IsItemHovered() ? 7.0f : 5.0f, IM_COL32(255, 160, 70, 255));
            yy += 18;
        }
    }
    dl->ChannelsSetCurrent(0);
    if (g_link_node >= 0 && g_link_node < (int)nodes.size()) {
        auto a = pin_at.find(nodes[g_link_node].ref + "|o|" + g_link_pin);
        if (a != pin_at.end()) curve(a->second, io.MousePos, IM_COL32(255, 200, 120, 255), 2.0f);
        if (!io.MouseDown[0]) {                            // let go: over an input, a new link
            if (hov_node >= 0 && hov_node != g_link_node) {
                E.snapshot();
                node_ensure_ref(nodes[g_link_node]); node_ensure_ref(nodes[hov_node]);
                Link L{nodes[g_link_node].ref, g_link_pin, nodes[hov_node].ref, hov_pin};
                bool dup = false; for (const Link& M : E.trk.links) dup |= M.from == L.from && M.out == L.out && M.to == L.to && M.in == L.in;
                if (!dup) { E.trk.links.push_back(L); E.changed(); }
                g_status = "Linked: " + nodes[g_link_node].title + " " + pin_label(nodes[g_link_node].type, L.out, true) + " -> " + nodes[hov_node].title + " " + pin_label(nodes[hov_node].type, L.in, false) + ".";
            }
            g_link_node = -1;
        }
    } else g_link_node = -1;
    dl->ChannelsMerge();
    if (ImGui::IsWindowHovered() && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) {
        g_nodes_pan[0] += io.MouseDelta.x; g_nodes_pan[1] += io.MouseDelta.y;
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("links", ImVec2(side, avail.y), ImGuiChildFlags_Borders);
    ImGui::SeparatorText("Your links");
    int del = -1;
    for (int k = 0; k < (int)E.trk.links.size(); k++) {
        const Link& L = E.trk.links[k];
        if (ImGui::SmallButton(("x##lk" + std::to_string(k)).c_str())) del = k;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this link");
        ImGui::SameLine();
        const std::string ft = ref_type(L.from), tt = ref_type(L.to);
        ImGui::TextWrapped("%s: %s -> %s: %s", ref_title(L.from).c_str(), pin_label(ft, L.out, true).c_str(), ref_title(L.to).c_str(), pin_label(tt, L.in, false).c_str());
    }
    if (del >= 0) { E.snapshot(); E.trk.links.erase(E.trk.links.begin() + del); E.changed(); }
    if (E.trk.links.empty()) ImGui::TextDisabled("None yet.");
    ImGui::SeparatorText("From rule cards");
    for (auto& c : card)
        ImGui::TextDisabled("%s: %s -> %s: %s", ref_title(c[0]).c_str(), pin_label(ref_type(c[0]), c[1], true).c_str(),
                            ref_title(c[2]).c_str(), pin_label(ref_type(c[2]), c[3], false).c_str());
    if (card.empty()) ImGui::TextDisabled("None (levers, breakables and timers make them).");
    ImGui::EndChild();
    ImGui::End();
}
// a rule card's targets (levers, breakables, timers; user 2026-12-04: "an option for it to trigger something and then a
// drop down list of current activateable things around the track"): a tick "Action" (was "Sets something off"), then a drop-down for
// each thing it works (the spin patches, gates, trapdoors and pads on the track, nearest first) and one to add another.
// Returns how many things there are to work.
// (a hovered entry lights up in the 3D view: user 2026-12-04 "When hovering over the items in the drop-down list, it
// should highlight them in the editor view")
static int g_rt_hi_obj = -1, g_rt_hi_haz = -1, g_rt_hi_from = -1;   // this frame: the object / hazard to light up, from this object
// The item odds tables (the track's and named ones for boxes). In the picked object's Settings tab when an item barrel /
// row / potion is picked (user 2026-12-04: it opened in the left panel), else in the left panel with the Items filter.
static void item_odds_ui() {
    ImGui::TextUnformatted("Item odds");
    int mode_odds = E.trk.odds_track >= 0 ? 1 : 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Default", mode_odds == 0)) { E.snapshot(); E.trk.odds_track = -1; E.changed(); }
    ImGui::SameLine();
    if (ImGui::RadioButton("Custom", mode_odds == 1)) {
        E.snapshot();
        if (E.trk.odds.empty()) { OddsTable T; if (!odds_preset(T, 0)) odds_preset(T, 3); E.trk.odds.push_back(T); }
        E.trk.odds_track = 0; E.odds_edit = 0; E.changed();
    }
    if (!E.trk.odds.empty()) {
        std::vector<const char*> names; for (auto& T : E.trk.odds) names.push_back(T.name.c_str());
        E.odds_edit = std::clamp(E.odds_edit, 0, (int)E.trk.odds.size() - 1);
        ImGui::SetNextItemWidth(-70); ImGui::Combo("##ot", &E.odds_edit, names.data(), (int)names.size());
        ImGui::SameLine(); if (ImGui::Button("New", ImVec2(-1, 0))) { E.snapshot(); OddsTable T = E.trk.odds[E.odds_edit]; T.name = "Odds " + std::to_string(E.trk.odds.size() + 1); E.trk.odds.push_back(T); E.odds_edit = (int)E.trk.odds.size() - 1; E.changed(); }
        OddsTable& T = E.trk.odds[E.odds_edit];
        char nm[48]; snprintf(nm, sizeof nm, "%s", T.name.c_str()); ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##otn", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) { if (T.name != nm) { E.snapshot(); T.name = nm; E.changed(); } }
        bool bp = T.by_place;
        if (ImGui::Checkbox("Depends on the racer's place", &bp)) { E.snapshot(); T.by_place = bp; E.changed(); }
        static int place = 0;
        if (T.by_place) { ImGui::SetNextItemWidth(-1); ImGui::Combo("##pl", &place, "1st place\0" "2nd place\0" "3rd place\0" "4th place\0" "5th place\0" "6th place and lower\0"); }
        const int col = T.by_place ? place : 0;
        float tot = 0; for (int i = 0; i < 17; i++) tot += T.p[col][i];
        for (int i = 1; i <= ITEM_LAST; i++) {
            if (i == 14) continue;
            ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - 140));
            char id[16]; snprintf(id, sizeof id, "##od%d", i);
            if (ImGui::SliderFloat(id, &T.p[col][i - 1], 0, 100, "%.1f %%")) { if (!T.by_place) for (int c = 1; c < 6; c++) T.p[c][i - 1] = T.p[0][i - 1]; E.changed(); }
            if (ImGui::IsItemActivated()) E.snapshot();
            ImGui::SameLine(); ImGui::TextUnformatted(ITEM_NAMES[i]);
            if (i == ITEM_ONE_THROW && ImGui::IsItemHovered()) ImGui::SetTooltip("Clobberin' Time with one use: the first press throws it.\nThe other one has 3 uses: swing, swing, throw.");
        }
        ImGui::TextColored(std::fabs(tot - 100) < 0.05f ? ImVec4(0.5f, 0.9f, 0.5f, 1) : ImVec4(1, 0.75f, 0.3f, 1), "Total %.1f %%", tot);
        if (ImGui::Button("Make it 100 %", ImVec2(-1, 0)) && tot > 0) { E.snapshot(); for (int c = 0; c < 6; c++) { float s2 = 0; for (int i = 0; i < 17; i++) s2 += T.p[c][i]; if (s2 > 0) for (int i = 0; i < 17; i++) T.p[c][i] *= 100 / s2; } E.changed(); }
        ImGui::TextUnformatted("Presets");
        const char* pn[4] = {"Game default", "Same for every place", "No attack items", "Even"};
        for (int k = 0; k < 4; k++) {
            if (k) ImGui::SameLine();
            if (k == 2) ImGui::NewLine();
            ImGui::BeginDisabled(k == 0 && !odds_preset(T, -1));
            if (ImGui::SmallButton(pn[k])) { E.snapshot(); if (k == 1) { for (int c = 1; c < 6; c++) for (int i = 0; i < 17; i++) T.p[c][i] = T.p[col][i]; for (int i = 0; i < 17; i++) T.p[0][i] = T.p[col][i]; T.by_place = false; } else odds_preset(T, k); E.changed(); }
            ImGui::EndDisabled();
            if (k == 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("The game's own odds, read from your game by Get game assets.");
        }
        if (E.trk.odds.size() > 1 && E.odds_edit > 0 && ImGui::Button("Delete this table", ImVec2(-1, 0))) {
            E.snapshot(); E.trk.odds.erase(E.trk.odds.begin() + E.odds_edit);
            for (auto& o : E.trk.objects) { if (o.odds == E.odds_edit) o.odds = -1; else if (o.odds > E.odds_edit) o.odds--; }
            E.odds_edit = 0; E.changed();
        }
    }
}
// The Game models list's own entries (user 2026-12-04: "Icons for Kicker, Ramp, table-top, Bump, Loop, item box, item box
// row, potion, speed pad, launch pad, entities, text sign"): drawn into the box a..b. Items, potions and creatures show
// the game model's picture from the asset cache (thumb, 0 when the cache has none: a drawn stand-in); the pieces their
// side view (piece_profile), the loop its circle, the pads their colour and arrows, the sign a board on a post.
static void builtin_icon(ImDrawList* dl, ImVec2 a, ImVec2 b, const std::string& place, GLuint thumb) {
    const float w = b.x - a.x, h = b.y - a.y, s = std::min(w, h), cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2;
    const ImU32 ink = IM_COL32(25, 20, 15, 230);
    auto image = [&](float x0, float y0, float x1, float y1) {           // (square, centred)
        const float e = std::min(x1 - x0, y1 - y0), mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
        dl->AddImage((ImTextureID)(intptr_t)thumb, ImVec2(mx - e / 2, my - e / 2), ImVec2(mx + e / 2, my + e / 2));
    };
    auto barrel = [&](float mx, float my, float r, ImU32 c) {            // (the item box stand-in: a barrel)
        dl->AddRectFilled(ImVec2(mx - r * 0.8f, my - r), ImVec2(mx + r * 0.8f, my + r), c, r * 0.3f);
        dl->AddLine(ImVec2(mx - r * 0.8f, my - r * 0.4f), ImVec2(mx + r * 0.8f, my - r * 0.4f), ink, 1.5f);
        dl->AddLine(ImVec2(mx - r * 0.8f, my + r * 0.4f), ImVec2(mx + r * 0.8f, my + r * 0.4f), ink, 1.5f);
        dl->AddRect(ImVec2(mx - r * 0.8f, my - r), ImVec2(mx + r * 0.8f, my + r), ink, r * 0.3f, 0, 1.5f);
    };
    if (place.rfind("piece:", 0) == 0) {
        const int kd = piece_kind_of(place.substr(6));
        const float gy = a.y + h * 0.82f, x0 = a.x + w * 0.08f, x1 = b.x - w * 0.08f;
        dl->AddLine(ImVec2(a.x + 2, gy), ImVec2(b.x - 2, gy), IM_COL32(90, 140, 70, 255), std::max(2.0f, s * 0.04f));   // (the ground)
        const ImU32 wood = IM_COL32(196, 140, 80, 255), top = IM_COL32(235, 190, 120, 255);
        if (kd == PIECE_LOOP) {
            const float r = std::min(w * 0.36f, (gy - a.y) * 0.46f), ox = cx, oy = gy - r - s * 0.03f;
            dl->AddCircle(ImVec2(ox, oy), r, wood, 40, std::max(3.0f, s * 0.09f));
            dl->AddCircle(ImVec2(ox, oy), r - std::max(3.0f, s * 0.09f) / 2, top, 40, 1.5f);
            dl->AddLine(ImVec2(x0, gy - s * 0.03f), ImVec2(x1, gy - s * 0.03f), wood, std::max(3.0f, s * 0.07f));
            const float ax = ox + r * 0.75f, ay = oy - r * 0.66f;            // (which way round: an arrow head on the circle)
            dl->AddTriangleFilled(ImVec2(ax - s * 0.06f, ay - s * 0.06f), ImVec2(ax + s * 0.07f, ay - s * 0.02f), ImVec2(ax - s * 0.01f, ay + s * 0.08f), IM_COL32(255, 230, 90, 255));
            return;
        }
        if (piece_building(kd)) {                   // (a shack / a house: walls, a roof, a door)
            const bool big = kd == PIECE_HOUSE;
            const float bw = (x1 - x0) * (big ? 0.62f : 0.5f), bh = (gy - a.y) * (big ? 0.42f : 0.28f), bx = cx - bw / 2;
            dl->AddRectFilled(ImVec2(bx, gy - bh), ImVec2(bx + bw, gy), IM_COL32(214, 196, 160, 255));
            dl->AddTriangleFilled(ImVec2(bx - bw * 0.1f, gy - bh), ImVec2(bx + bw * 1.1f, gy - bh), ImVec2(cx, gy - bh - bw * 0.42f), IM_COL32(176, 72, 52, 255));
            dl->AddRectFilled(ImVec2(cx - bw * 0.1f, gy - std::min(bh * 0.7f, bw * 0.4f)), ImVec2(cx + bw * 0.1f, gy), IM_COL32(110, 70, 40, 255));
            if (big) for (int k = -1; k <= 1; k += 2) dl->AddRectFilled(ImVec2(cx + k * bw * 0.3f - bw * 0.07f, gy - bh * 0.85f), ImVec2(cx + k * bw * 0.3f + bw * 0.07f, gy - bh * 0.62f), IM_COL32(90, 120, 160, 255));
            return;
        }
        const PieceKind& K = PIECE_KINDS[kd];
        const float H = std::clamp(K.h / K.l * 2.6f, 0.22f, 0.62f) * (gy - a.y);   // (taller than it is, to read at a glance)
        const int n = 24; ImVec2 pts[n + 1];
        for (int i = 0; i <= n; i++) { const float t = (float)i / n; pts[i] = ImVec2(x0 + (x1 - x0) * t, gy - piece_profile(kd, t, 1.0f) * H); }
        for (int i = 0; i < n; i++) dl->AddQuadFilled(ImVec2(pts[i].x, gy), pts[i], pts[i + 1], ImVec2(pts[i + 1].x, gy), wood);
        dl->AddPolyline(pts, n + 1, top, 0, std::max(2.0f, s * 0.05f));
        for (int k = 1; k < 4; k++) { const float x = x0 + (x1 - x0) * k / 4; dl->AddLine(ImVec2(x, gy), ImVec2(x, gy - piece_profile(kd, k / 4.0f, 1.0f) * H), IM_COL32(150, 100, 55, 255), 1.0f); }
        if (kd == 0 || kd == 1) dl->AddLine(pts[n], ImVec2(pts[n].x, gy), IM_COL32(150, 100, 55, 255), 2.0f);   // (the jump's lip)
        return;
    }
    if (place == "boost" || place == "launch") {
        const bool sp = place == "boost";
        const ImU32 c = sp ? IM_COL32(48, 128, 240, 255) : IM_COL32(176, 64, 224, 255);
        const ImVec2 q[4] = {ImVec2(a.x + w * 0.24f, a.y + h * 0.2f), ImVec2(b.x - w * 0.24f, a.y + h * 0.2f), ImVec2(b.x - w * 0.1f, b.y - h * 0.14f), ImVec2(a.x + w * 0.1f, b.y - h * 0.14f)};
        dl->AddQuadFilled(q[0], q[1], q[2], q[3], c);
        dl->AddQuad(q[0], q[1], q[2], q[3], ink, 1.5f);
        if (sp) {
            for (int k = 0; k < 2; k++) {                                     // (two chevrons: forward)
                const float y = a.y + h * (0.36f + 0.22f * k), d = s * 0.16f;
                dl->AddLine(ImVec2(cx - d * 1.4f, y + d), ImVec2(cx, y), IM_COL32(240, 248, 255, 255), std::max(2.0f, s * 0.07f));
                dl->AddLine(ImVec2(cx, y), ImVec2(cx + d * 1.4f, y + d), IM_COL32(240, 248, 255, 255), std::max(2.0f, s * 0.07f));
            }
        } else {                                                            // (an arc up and over: it throws)
            ImVec2 arc[13];
            for (int i = 0; i <= 12; i++) { const float t = i / 12.0f; arc[i] = ImVec2(a.x + w * (0.25f + 0.55f * t), a.y + h * (0.62f - 0.5f * 4 * t * (1 - t))); }
            dl->AddPolyline(arc, 13, IM_COL32(255, 235, 120, 255), 0, std::max(2.0f, s * 0.06f));
            const ImVec2 e = arc[12], f = arc[11]; const float vx = e.x - f.x, vy = e.y - f.y, l = std::max(0.01f, hypotf(vx, vy)), ux = vx / l, uy = vy / l, hs = s * 0.09f;
            dl->AddTriangleFilled(ImVec2(e.x + ux * hs, e.y + uy * hs), ImVec2(e.x - uy * hs * 0.7f, e.y + ux * hs * 0.7f), ImVec2(e.x + uy * hs * 0.7f, e.y - ux * hs * 0.7f), IM_COL32(255, 235, 120, 255));
        }
        return;
    }
    if (place.rfind("shape:", 0) == 0) {                                   // (a basic shape, stone grey: user 2026-12-05)
        const std::string k = place.substr(6);
        const ImU32 fc = IM_COL32(180, 174, 162, 255), sc = IM_COL32(128, 122, 112, 255), tc = IM_COL32(218, 212, 200, 255), ln = IM_COL32(60, 55, 50, 255);
        const float r = s * 0.32f, d = s * 0.12f, lw = std::max(1.5f, s * 0.03f);
        auto ell = [&](float ex, float ey, float rx, float ry, ImU32 col, bool fill) {
            ImVec2 q[24]; for (int i = 0; i < 24; i++) q[i] = ImVec2(ex + rx * cosf(6.2831853f * i / 24), ey + ry * sinf(6.2831853f * i / 24));
            if (fill) dl->AddConvexPolyFilled(q, 24, col); else dl->AddPolyline(q, 24, col, ImDrawFlags_Closed, lw);
        };
        auto poly = [&](std::initializer_list<ImVec2> pts, ImU32 col) {
            std::vector<ImVec2> q(pts); dl->AddConvexPolyFilled(q.data(), (int)q.size(), col); dl->AddPolyline(q.data(), (int)q.size(), ln, ImDrawFlags_Closed, lw);
        };
        if (k == "box") {
            poly({ImVec2(cx - r, cy - r + d), ImVec2(cx - r + d, cy - r), ImVec2(cx + r, cy - r), ImVec2(cx + r - d, cy - r + d)}, tc);
            poly({ImVec2(cx + r - d, cy - r + d), ImVec2(cx + r, cy - r), ImVec2(cx + r, cy + r - d), ImVec2(cx + r - d, cy + r)}, sc);
            poly({ImVec2(cx - r, cy - r + d), ImVec2(cx + r - d, cy - r + d), ImVec2(cx + r - d, cy + r), ImVec2(cx - r, cy + r)}, fc);
        } else if (k == "wedge") {
            poly({ImVec2(cx - r, cy + r), ImVec2(cx + r - d, cy - r + d), ImVec2(cx + r, cy - r), ImVec2(cx - r + d, cy + r - d)}, tc);
            poly({ImVec2(cx - r, cy + r), ImVec2(cx + r - d, cy + r), ImVec2(cx + r - d, cy - r + d)}, fc);
        } else if (k == "cylinder") {
            dl->AddRectFilled(ImVec2(cx - r * 0.75f, cy - r * 0.7f), ImVec2(cx + r * 0.75f, cy + r * 0.8f), fc);
            ell(cx, cy + r * 0.8f, r * 0.75f, r * 0.25f, fc, true);
            dl->AddLine(ImVec2(cx - r * 0.75f, cy - r * 0.7f), ImVec2(cx - r * 0.75f, cy + r * 0.8f), ln, lw);
            dl->AddLine(ImVec2(cx + r * 0.75f, cy - r * 0.7f), ImVec2(cx + r * 0.75f, cy + r * 0.8f), ln, lw);
            ell(cx, cy - r * 0.7f, r * 0.75f, r * 0.25f, tc, true); ell(cx, cy - r * 0.7f, r * 0.75f, r * 0.25f, ln, false);
        } else if (k == "sphere") {
            dl->AddCircleFilled(ImVec2(cx, cy), r, fc, 32); dl->AddCircle(ImVec2(cx, cy), r, ln, 32, lw);
            dl->AddCircleFilled(ImVec2(cx - r * 0.35f, cy - r * 0.35f), r * 0.28f, tc, 20);
        } else if (k == "cone") {
            ell(cx, cy + r * 0.7f, r * 0.8f, r * 0.25f, fc, true);
            poly({ImVec2(cx, cy - r), ImVec2(cx + r * 0.8f, cy + r * 0.7f), ImVec2(cx - r * 0.8f, cy + r * 0.7f)}, fc);
        } else {
            poly({ImVec2(cx, cy - r), ImVec2(cx + r * 0.15f, cy + r), ImVec2(cx - r, cy + r * 0.55f)}, fc);
            poly({ImVec2(cx, cy - r), ImVec2(cx + r, cy + r * 0.5f), ImVec2(cx + r * 0.15f, cy + r)}, sc);
        }
        return;
    }
    if (place == "picture") {                                               // (a framed landscape: hills and a sun)
        const ImVec2 p0(a.x + w * 0.1f, a.y + h * 0.16f), p1(b.x - w * 0.1f, b.y - h * 0.16f);
        dl->AddRectFilled(p0, p1, IM_COL32(120, 180, 235, 255));
        dl->AddCircleFilled(ImVec2(p1.x - (p1.x - p0.x) * 0.25f, p0.y + (p1.y - p0.y) * 0.3f), s * 0.08f, IM_COL32(255, 220, 80, 255));
        dl->AddTriangleFilled(ImVec2(p0.x, p1.y), ImVec2(p0.x + (p1.x - p0.x) * 0.38f, p0.y + (p1.y - p0.y) * 0.35f), ImVec2(p0.x + (p1.x - p0.x) * 0.75f, p1.y), IM_COL32(70, 140, 70, 255));
        dl->AddTriangleFilled(ImVec2(p0.x + (p1.x - p0.x) * 0.45f, p1.y), ImVec2(p0.x + (p1.x - p0.x) * 0.72f, p0.y + (p1.y - p0.y) * 0.55f), ImVec2(p1.x, p1.y), IM_COL32(50, 115, 55, 255));
        dl->AddRect(p0, p1, IM_COL32(240, 240, 240, 255), 0, 0, std::max(2.0f, s * 0.05f));
        return;
    }
    if (place == "sign") {
        const float pw = s * 0.06f;
        dl->AddRectFilled(ImVec2(cx - pw, cy), ImVec2(cx + pw, b.y - h * 0.06f), IM_COL32(120, 85, 50, 255));
        const ImVec2 p0(a.x + w * 0.12f, a.y + h * 0.12f), p1(b.x - w * 0.12f, a.y + h * 0.6f);
        dl->AddRectFilled(p0, p1, IM_COL32(236, 222, 190, 255), s * 0.04f);
        dl->AddRect(p0, p1, IM_COL32(120, 85, 50, 255), s * 0.04f, 0, std::max(1.5f, s * 0.04f));
        for (int k = 0; k < 3; k++) {                                         // (lines of text)
            const float y = p0.y + (p1.y - p0.y) * (0.28f + 0.22f * k), xr = p1.x - (p1.x - p0.x) * (k == 2 ? 0.45f : 0.15f);
            dl->AddLine(ImVec2(p0.x + (p1.x - p0.x) * 0.15f, y), ImVec2(xr, y), IM_COL32(60, 50, 40, 255), std::max(1.5f, s * 0.045f));
        }
        return;
    }
    if (place == "row") {                                                   // (three item boxes side by side)
        const float e = w / 3.2f;
        for (int k = 0; k < 3; k++) {
            const float mx = a.x + w * (0.18f + 0.32f * k), my = cy + (k == 1 ? -h * 0.06f : h * 0.04f);
            if (thumb) dl->AddImage((ImTextureID)(intptr_t)thumb, ImVec2(mx - e / 2, my - e / 2), ImVec2(mx + e / 2, my + e / 2));
            else barrel(mx, my, e * 0.4f, IM_COL32(208, 176, 64, 255));
        }
        return;
    }
    if (thumb) { image(a.x, a.y, b.x, b.y); return; }                    // items, potions, creatures: the game's model
    if (place == "item") { barrel(cx, cy, s * 0.3f, IM_COL32(208, 176, 64, 255)); return; }
    if (place == "potion") {
        dl->AddCircleFilled(ImVec2(cx, cy + s * 0.08f), s * 0.24f, IM_COL32(48, 112, 224, 255));
        dl->AddRectFilled(ImVec2(cx - s * 0.07f, cy - s * 0.3f), ImVec2(cx + s * 0.07f, cy - s * 0.1f), IM_COL32(48, 112, 224, 255));
        dl->AddRectFilled(ImVec2(cx - s * 0.09f, cy - s * 0.36f), ImVec2(cx + s * 0.09f, cy - s * 0.29f), IM_COL32(150, 100, 60, 255));
        return;
    }
    const bool big = place == "creature:frog" || place == "creature:troll";   // (creatures: a figure)
    const ImU32 c = place == "creature:frog" ? IM_COL32(80, 160, 64, 255) : IM_COL32(128, 144, 160, 255);
    const float k = big ? 1.25f : 1.0f;
    dl->AddCircleFilled(ImVec2(cx, cy - s * 0.2f * k), s * 0.11f * k, c);
    dl->AddRectFilled(ImVec2(cx - s * 0.14f * k, cy - s * 0.07f * k), ImVec2(cx + s * 0.14f * k, cy + s * 0.22f * k), c, s * 0.05f);
}
// a picture file's size in pixels (PNG, JPEG, BMP headers), false when it cannot tell
static std::string model_full(const std::string& f, const std::string& proj);
static bool picture_size(const std::string& path, int* w, int* h) {
    FILE* f = fopen(path.c_str(), "rb"); if (!f) return false;
    unsigned char b[64 * 1024]; const size_t n = fread(b, 1, sizeof b, f); fclose(f);
    if (n >= 24 && !memcmp(b, "\x89PNG", 4)) { *w = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19]; *h = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23]; return true; }
    if (n >= 26 && b[0] == 'B' && b[1] == 'M') { *w = b[18] | (b[19] << 8) | (b[20] << 16) | (b[21] << 24); int hh = b[22] | (b[23] << 8) | (b[24] << 16) | (b[25] << 24); *h = hh < 0 ? -hh : hh; return true; }
    if (n >= 4 && b[0] == 0xFF && b[1] == 0xD8) {
        for (size_t i = 2; i + 9 < n;) {
            if (b[i] != 0xFF) { i++; continue; }
            const int m = b[i + 1], len = (b[i + 2] << 8) | b[i + 3];
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) { *h = (b[i + 5] << 8) | b[i + 6]; *w = (b[i + 7] << 8) | b[i + 8]; return true; }
            i += 2 + len;
        }
    }
    return false;
}
// a sign's / picture's size: one slider for its size (the shape kept), its width x height, the picture's own shape, and
// the texture's resolution (user 2026-12-04: "Can't scale images to be bigger, no option for resolution")
static void sign_size_ui(Obj& o, bool& ch, bool& act) {
    float big = std::max(o.sgw, o.sgh);
    ImGui::TextUnformatted("Size"); ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##sgsz", &big, 1.0f, 400.0f, "%.1f", ImGuiSliderFlags_Logarithmic)) {
        const float k = big / std::max(0.01f, std::max(o.sgw, o.sgh));
        o.sgw = std::clamp(o.sgw * k, 0.5f, 400.0f); o.sgh = std::clamp(o.sgh * k, 0.5f, 400.0f); ch = true;
    }
    act |= ImGui::IsItemActivated();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its longer side; the shape stays. Ctrl+click to type a size.");
    float wh[2] = {o.sgw, o.sgh};
    ImGui::TextUnformatted("Width x height"); ImGui::SetNextItemWidth(-1);
    if (ImGui::DragFloat2("##sgwh", wh, 0.25f, 0.5f, 400.0f, "%.1f")) { o.sgw = std::clamp(wh[0], 0.5f, 400.0f); o.sgh = std::clamp(wh[1], 0.5f, 400.0f); ch = true; }
    act |= ImGui::IsItemActivated();
    int pw = 0, ph = 0;
    if (!o.picture.empty() && picture_size(model_full(o.picture, E.path), &pw, &ph) && pw > 0 && ph > 0) {
        ImGui::TextDisabled("Picture %d x %d", pw, ph);
        ImGui::SameLine();
        if (ImGui::SmallButton("Its shape")) { E.snapshot(); o.sgh = std::clamp(o.sgw * ph / pw, 0.5f, 400.0f); ch = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The height from the width, so the picture fills it.");
    }
    static const int RES[4] = {128, 256, 512, 1024};
    int ri = o.sgres <= 128 ? 0 : o.sgres <= 256 ? 1 : o.sgres <= 512 ? 2 : 3;
    ImGui::TextUnformatted("Resolution"); ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##sgres", &ri, "128 (small)\0" "256 (default)\0" "512 (sharp)\0" "1024 (sharpest)\0")) { E.snapshot(); o.sgres = RES[ri]; ch = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The picture's long side in pixels in the game. Sharper pictures take more\nof the track's texture memory (1024: 2 MB; see the budget at the bottom).");
}
static int rule_targets(Obj& o, const char* tag) {
    struct Tg { int* mid; std::string what; float d; int obj, haz; };
    std::vector<Tg> T;
    for (int q = 0; q < (int)E.trk.hazards.size(); q++) {
        Hazard& h = E.trk.hazards[q];
        if (h.kind) T.push_back({&h.mid, "turn on spin patch " + std::to_string(q + 1), std::hypot(h.x - o.x, h.z - o.z), -1, q});
    }
    for (int q = 0; q < (int)E.trk.objects.size(); q++) {
        Obj& m = E.trk.objects[q];
        if (!lever_works(m)) continue;
        T.push_back({&m.mid, m.type == "mover" ? std::string(m.start_open ? "close " : "open ") + MOVER_KINDS[mover_kind_of(m.kind)].name + " " + std::to_string(m.mid)
                                               : std::string("turn on ") + (m.type == "launch" ? "launch pad" : "speed pad") + " " + std::to_string(q + 1),
                     std::hypot(m.x - o.x, m.z - o.z), q, -1});
    }
    const int self = (int)(&o - &E.trk.objects[0]);
    auto light = [&](int i) { if (i >= 0 && i < (int)T.size()) { g_rt_hi_obj = T[i].obj; g_rt_hi_haz = T[i].haz; g_rt_hi_from = self; } };
    std::stable_sort(T.begin(), T.end(), [](const Tg& a, const Tg& b) { return a.d < b.d; });
    if (T.empty()) return 0;
    auto label = [&](int i) { return T[i].what + " (" + std::to_string((int)T[i].d) + " away)##" + std::to_string(i); };
    auto works = [&](int i) { return *T[i].mid >= 0 && std::find(o.opens.begin(), o.opens.end(), *T[i].mid) != o.opens.end(); };
    auto id_of = [&](int i) { if (*T[i].mid < 0) *T[i].mid = next_mover_id(); return *T[i].mid; };   // (a pad or a spin patch gets its id when something first works it)
    bool on = !o.opens.empty();
    if (ImGui::Checkbox((std::string("Action##rton") + tag).c_str(), &on)) {
        E.snapshot();
        if (!on) o.opens.clear(); else o.opens.push_back(id_of(0));   // (the nearest to start with)
        E.changed();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick what it works below (nearest first); add more with the last list.");
    if (o.opens.empty()) return (int)T.size();
    int drop = -1;
    for (int k = 0; k < (int)o.opens.size(); k++) {
        int cur = -1;
        for (int i = 0; i < (int)T.size(); i++) if (*T[i].mid == o.opens[k]) cur = i;
        const std::string prev = cur >= 0 ? T[cur].what + " (" + std::to_string((int)T[cur].d) + " away)" : std::string("(something no longer there)");
        ImGui::SetNextItemWidth(-30);
        if (ImGui::BeginCombo((std::string("##rt") + tag + std::to_string(k)).c_str(), prev.c_str())) {
            for (int i = 0; i < (int)T.size(); i++) {
                if (i != cur && works(i)) continue;          // (each thing once)
                if (ImGui::Selectable(label(i).c_str(), i == cur) && i != cur) { E.snapshot(); o.opens[k] = id_of(i); E.changed(); }
                if (ImGui::IsItemHovered()) light(i);
            }
            ImGui::EndCombo();
        } else if (ImGui::IsItemHovered()) light(cur);
        ImGui::SameLine();
        if (ImGui::Button((std::string("X##rtx") + tag + std::to_string(k)).c_str(), ImVec2(-1, 0))) drop = k;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Not this one");
    }
    if (drop >= 0) { E.snapshot(); o.opens.erase(o.opens.begin() + drop); E.changed(); }
    bool left = false;
    for (int i = 0; i < (int)T.size(); i++) left |= !works(i);
    if (left) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo((std::string("##rtadd") + tag).c_str(), "Add")) {
            for (int i = 0; i < (int)T.size(); i++) {
                if (works(i)) continue;
                if (ImGui::Selectable(label(i).c_str())) { E.snapshot(); o.opens.push_back(id_of(i)); E.changed(); }
                if (ImGui::IsItemHovered()) light(i);
            }
            ImGui::EndCombo();
        }
    }
    return (int)T.size();
}
// a branch's AI odds ("" = sometimes 40, often 75, rarely 12, never 0, a number = that percent; -1: by its length)
static int ai_pct(const std::string& k) {
    if (k.empty() || k == "sometimes") return 40;
    if (k == "often") return 75; if (k == "rarely") return 12; if (k == "never") return 0; if (k == "length") return -1;
    return std::clamp(atoi(k.c_str()), 0, 100);
}
static std::string ai_key(int p) { return p < 0 ? "length" : p == 40 ? "" : p == 75 ? "often" : p == 12 ? "rarely" : p == 0 ? "never" : std::to_string(p); }
static bool ai_odds_ui(std::string& key) {               // the slider and "By its length"; true: changed (snapshot taken)
    int p = ai_pct(key); bool len = p < 0, ch = false;
    ImGui::BeginDisabled(len); ImGui::SetNextItemWidth(-1);
    int v = len ? 40 : p;
    if (ImGui::SliderInt("##aipct", &v, 0, 100, "%d %%")) { if (!ch) E.snapshot(); key = ai_key(v); ch = true; }
    ImGui::EndDisabled();
    if (ImGui::Checkbox("By its length", &len)) { E.snapshot(); key = len ? "length" : ""; ch = true; }
    return ch;
}
static std::vector<Obj> g_clip;                           // Ctrl+C: the copied objects
static int g_hclip_kind = 0; static Hazard g_hclip; static Zone g_zclip;   // Ctrl+C in the Hazards tool: a pit / spin patch (1), a zone (2)
static bool g_hprop_has = false, g_zprop_has = false; static Hazard g_hprop; static Zone g_zprop;   // the Picked window's Copy (settings)
// the Hazards tool's handles (UX 13: "Make pit resizeable"): the picked pit's / spin patch's / zone's sides (0 +across, 1 -across,
// 2 +along, 3 -along) or a custom pit's corners; dragged: g_hz_handle, of a zone when g_hz_handle_z
static int g_hz_handle = -1; static bool g_hz_handle_z = false; static std::string g_hz_handle_before;
static bool g_pit_draw = false; static std::vector<std::array<float, 2>> g_pit_pts;   // a custom pit's outline being drawn (world x, z)
static void frame_of(float yaw, float* ux, float* uz, float* vx, float* vz) { const float a = yaw * 0.01745329f; *ux = cosf(a); *uz = -sinf(a); *vx = sinf(a); *vz = cosf(a); }
static std::vector<V3> hz_handles(bool zone, int k) {
    std::vector<V3> out; float ux, uz, vx, vz;
    if (zone) {
        const Zone& z = E.trk.zones[k]; frame_of(z.yaw, &ux, &uz, &vx, &vz);
        for (auto [u, v] : {std::pair<float, float>{z.w, 0}, {-z.w, 0}, {0, z.d}, {0, -z.d}}) out.push_back(V3{z.x + u * ux + v * vx, z.y + 0.3f, z.z + u * uz + v * vz});
        return out;
    }
    const Hazard& h = E.trk.hazards[k];
    if (h.kind) { out.push_back(V3{h.x + h.radius, h.y + 0.3f, h.z}); return out; }
    frame_of(h.yaw, &ux, &uz, &vx, &vz);
    if (h.shape == 2 && h.outline.size() >= 3) { for (auto& p : h.outline) out.push_back(V3{h.x + p[0] * ux + p[1] * vx, h.y + 0.3f, h.z + p[0] * uz + p[1] * vz}); return out; }
    for (auto [u, v] : {std::pair<float, float>{h.w, 0}, {-h.w, 0}, {0, h.d}, {0, -h.d}}) out.push_back(V3{h.x + u * ux + v * vx, h.y + 0.3f, h.z + u * uz + v * vz});
    return out;
}
// a custom pit's outline from the corners drawn (world) or its present shape (as corners across / along its middle)
static void pit_outline_from(Hazard& h, const std::vector<std::array<float, 2>>& world) {
    float ux, uz, vx, vz; frame_of(h.yaw, &ux, &uz, &vx, &vz);
    h.outline.clear();
    for (auto& p : world) { const float dx = p[0] - h.x, dz = p[1] - h.z; h.outline.push_back({dx * ux + dz * uz, dx * vx + dz * vz}); }
}
static Obj g_prop_clip; static bool g_prop_has = false;    // Copy settings: one object's settings
static void paste_props(Obj& o) {                           // its settings onto o (same type; o keeps where it is, what it is)
    if (!g_prop_has || g_prop_clip.type != o.type) return;
    Obj n = g_prop_clip;
    n.x = o.x; n.y = o.y; n.z = o.z; n.yaw = o.yaw; n.tx = o.tx; n.ty = o.ty; n.tz = o.tz; n.ayaw = o.ayaw; n.path = o.path;
    n.lands = o.lands; n.lchance = o.lchance; n.roll = o.roll; n.pitch = o.pitch;
    n.mid = o.mid; n.opens = o.opens; n.kind = o.kind; n.model = o.model; n.level = o.level; n.atomic = o.atomic; n.file = o.file;
    n.autop = false;
    o = n;
}
static void fresh_mover_ids(const std::vector<int>& added) {   // objects just added (copies, a prefab): movers get new ids
    std::map<int, int> nid;
    for (int k : added) { Obj& o = E.trk.objects[k]; if (!lever_works(o) || o.mid < 0) continue; const int n = next_mover_id(); nid[o.mid] = n; o.mid = n; }
    for (int k : added) { Obj& o = E.trk.objects[k]; if (o.type == "lever" || o.type == "breakable" || o.type == "timer") for (int& id : o.opens) if (nid.count(id)) id = nid[id]; }
}
static void multi_copy(float dx, float dz) {                // the copies become the group
    std::vector<int> nv;
    for (int k : g_multi) { Obj o = E.trk.objects[k]; obj_xform(o, 0, 0, 0, dx, dz); obj_ground(o); E.trk.objects.push_back(o); nv.push_back((int)E.trk.objects.size() - 1); }
    fresh_mover_ids(nv);
    multi_set(nv); E.obj = nv.empty() ? -1 : nv.back();
}
struct Prefab { std::string name, file; std::vector<Obj> objs; };
static std::vector<Prefab> g_prefabs; static bool g_prefabs_read = false;
static int g_placing_prefab = -1;                           // the prefab being placed (a click places it)
static std::string g_prefab_dir_arg;                        // (tests) --prefabdir <folder>
static std::string prefab_dir() { return g_prefab_dir_arg.empty() ? g_exe_dir + "prefabs/" : g_prefab_dir_arg + "/"; }
static void prefabs_read() {
    g_prefabs.clear(); g_prefabs_read = true;
    std::vector<std::string> names;
    SDL_EnumerateDirectory(prefab_dir().c_str(), [](void* u, const char*, const char* f) -> SDL_EnumerationResult {
        std::string n = f; if (n.size() > 5 && SDL_strcasecmp(n.c_str() + n.size() - 5, ".json") == 0) ((std::vector<std::string>*)u)->push_back(n);
        return SDL_ENUM_CONTINUE; }, &names);
    std::sort(names.begin(), names.end());
    for (auto& n : names) {
        std::string t, e; Track T;
        if (!read_text(prefab_dir() + n, t) || !track_from_json(t, T, &e) || T.objects.empty()) continue;
        g_prefabs.push_back({T.name.empty() ? n.substr(0, n.size() - 5) : T.name, n, T.objects});
    }
}
// the group saved as a prefab: about its middle, turned back by the road's facing there; models' files in full
static std::string model_full(const std::string& f, const std::string& proj);
static std::string model_rel(const std::string& full, const std::string& proj);
static bool prefab_save(const std::string& name) {
    if (g_multi.empty() || name.empty()) return false;
    std::string fn; for (char ch : name) fn += (isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == ' ') ? ch : '_';
    const V3 c = multi_centre(E.trk.objects, g_multi);
    const float ref = road_yaw(E.net, c.x, c.z);
    Track T; T.name = name; T.id = "prefab";
    for (int k : g_multi) {
        Obj o = E.trk.objects[k];
        obj_xform(o, c.x, c.z, -ref, -c.x, -c.z);
        o.y -= c.y; o.ty -= c.y;
        if (o.type == "model" || (o.type == "mover" && !o.file.empty())) o.file = model_full(o.file, E.path);
        T.objects.push_back(o);
    }
    SDL_CreateDirectory(prefab_dir().c_str());
    if (!write_text(prefab_dir() + fn + ".json", track_to_json(T, false))) return false;
    prefabs_read();
    return true;
}
// a prefab placed at (x, z): turned to the road there, on what is under each object; it becomes the group
static void prefab_place(const Prefab& P, float x, float z) {
    const float ref = road_yaw(E.net, x, z);
    std::vector<int> nv;
    for (Obj o : P.objs) {
        obj_xform(o, 0, 0, ref, x, z); obj_ground(o);
        if (o.type == "model" || (o.type == "mover" && !o.file.empty())) o.file = model_rel(o.file, E.path);
        E.trk.objects.push_back(o); nv.push_back((int)E.trk.objects.size() - 1);
    }
    fresh_mover_ids(nv);
    multi_set(nv); E.obj = nv.empty() ? -1 : nv.back();
}

// ---------------------------------------------------------------- custom models (type "model", plan 15.6)
// The file is kept relative to the project's folder when it is inside it (a project folder can be moved), else full.
// Each one is previewed by tools/modelimport.py into <cache>/models/<hash of its path>/ (mesh.sncm in model space,
// centred, bottom at 0) and drawn as the exporter places it (trackbuild.place_models: model X negated).
static const char* MODEL_FILTER_EXT = "obj;gltf;glb;fbx;dae;3ds;blend;stl;ply";
static bool is_abs_path(const std::string& p) { return p.size() > 1 && (p[1] == ':' || p[0] == '/' || p[0] == '\\'); }
static std::string dir_of(const std::string& p) { size_t k = p.find_last_of("/\\"); return k == std::string::npos ? "" : p.substr(0, k + 1); }
static std::string norm_path(std::string p) { for (char& c : p) if (c == '/') c = '\\'; return p; }
static std::string model_full(const std::string& f, const std::string& proj) {
    if (f.empty() || is_abs_path(f)) return norm_path(f);
    return norm_path(absolute_path(dir_of(proj) + f));
}
static std::string model_rel(const std::string& full, const std::string& proj) {
    if (proj.empty()) return full;
    std::string d = norm_path(absolute_path(dir_of(proj))), f = norm_path(full);
    if (f.size() > d.size() && SDL_strncasecmp(f.c_str(), d.c_str(), d.size()) == 0) { std::string r = f.substr(d.size()); for (char& c : r) if (c == '\\') c = '/'; return r; }
    return f;
}
static Sint64 file_time(const std::string& p) { SDL_PathInfo i; return SDL_GetPathInfo(p.c_str(), &i) ? (Sint64)i.modify_time : -1; }
struct ModelView { Mesh mesh; bool loaded = false, failed = false; std::string err; Sint64 time = -1; int tris = 0; };
static std::map<std::string, ModelView> g_models;        // by full path
static Job g_model_job; static std::string g_model_job_file;
static std::string model_dir(const std::string& full) {
    uint64_t h = 1469598103934665603ull;
    for (char c : full) { h ^= (uint8_t)tolower((unsigned char)c); h *= 1099511628211ull; }
    char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
    return g_cache + "/models/" + b;
}
// a text sign's preview: g_models["sign:<hash of its settings>"], made by modelimport.py sign into the cache's signs/<hash>
static std::string sign_key(const Obj& o) {
    uint64_t h = 1469598103934665603ull;
    std::string k = "v2" + sign_fields(o);
    if (!o.picture.empty()) { const std::string f = model_full(o.picture, E.path); k += f + std::to_string((long long)file_time(f)); }   // (its picture changed: made again)
    for (char c : k) { h ^= (uint8_t)c; h *= 1099511628211ull; }   // (v: tracksign's look; bumped when it changes)
    char b[32]; snprintf(b, sizeof b, "sign:%016llx", (unsigned long long)h); return b;
}
static std::string view_dir(const std::string& key) { return key.rfind("sign:", 0) == 0 ? g_cache + "/signs/" + key.substr(5) : model_dir(key); }
static void load_model_view(const std::string& full, ModelView& v) {
    Asset a; a.mesh = "mesh.sncm";
    v.loaded = load_mesh(a, v.mesh, view_dir(full));
    std::string t; if (read_text(view_dir(full) + "/info.txt", t)) v.tris = atoi(t.c_str());
    if (!v.loaded) { v.failed = true; v.err = "Could not read its preview."; }
}
// a custom model's or a sign's preview (a sign: the one for its settings, else the last one read, while that is made)
static const ModelView* obj_view(const Obj& o) {
    if (o.type != "sign") { auto it = g_models.find(model_full(o.file, E.path)); return it == g_models.end() ? nullptr : &it->second; }
    const std::string key = sign_key(o);
    auto it = g_models.find(key);
    if (it != g_models.end() && it->second.loaded) { o.sign_shown = key; return &it->second; }
    if (!o.sign_shown.empty()) { auto i2 = g_models.find(o.sign_shown); if (i2 != g_models.end() && i2->second.loaded) return &i2->second; }
    return it == g_models.end() ? nullptr : &it->second;
}
static void poll_models() {                               // every frame: previews for the project's models
    int code = 0;
    if (g_model_job.done(&code)) {
        ModelView& v = g_models[g_model_job_file];
        if (code == 0 && g_model_job_file.rfind("sign:", 0) == 0) { load_model_view(g_model_job_file, v); E.geo_dirty = true; }
        else if (code == 0) { load_model_view(g_model_job_file, v); E.geo_dirty = true; if (v.loaded) g_status = "Model read: " + g_model_job_file.substr(g_model_job_file.find_last_of("/\\") + 1) + " (" + std::to_string(v.tris) + " triangles)."; }
        else { v.failed = true; v.err = g_model_job.last_lines(1); if (v.err.rfind("error: ", 0) == 0) v.err = v.err.substr(7); }
        if (v.failed) g_status = "Model " + g_model_job_file + ": " + v.err;
    }
    if (g_model_job.running()) return;
    for (const Obj& o : E.trk.objects) {                 // signs: their previews
        if (o.type != "sign") continue;
        const std::string key = sign_key(o);
        ModelView& v = g_models[key];
        if (v.loaded || v.failed) continue;
        const std::string dir = view_dir(key);
        if (file_exists(dir + "/mesh.sncm")) { load_model_view(key, v); E.geo_dirty = true; continue; }
        SDL_CreateDirectory((g_cache + "/signs").c_str()); SDL_CreateDirectory(dir.c_str());
        auto args = python_tool("../tools/modelimport.py", "snc_modelimport.exe");
        Obj full = o; if (!full.picture.empty()) full.picture = model_full(o.picture, E.path);   // (the maker gets its picture's full path)
        args.push_back("sign"); args.push_back("{" + sign_fields(full) + "}"); args.push_back(dir);
        g_model_job_file = key;
        if (!g_model_job.start(args, g_exe_dir + "model_log.txt")) { v.failed = true; v.err = "Could not start the sign maker (" + args[0] + ")."; }
        return;
    }
    for (const Obj& o : E.trk.objects) {
        if ((o.type != "model" && o.type != "mover") || o.file.empty()) continue;      // (a gate's own model too)
        const std::string full = model_full(o.file, E.path);
        ModelView& v = g_models[full];
        const Sint64 t = file_time(full);
        if (t != v.time) { v.mesh.free_gl(); v.loaded = v.failed = false; v.err.clear(); v.time = t; }
        if (v.loaded || v.failed) continue;
        if (t < 0) { v.failed = true; v.err = "The file is missing."; continue; }
        const std::string dir = model_dir(full);
        if (file_time(dir + "/mesh.sncm") >= t) { load_model_view(full, v); E.geo_dirty = true; continue; }
        SDL_CreateDirectory((g_cache + "/models").c_str()); SDL_CreateDirectory(dir.c_str());
        auto args = python_tool("../tools/modelimport.py", "snc_modelimport.exe");
        args.push_back("preview"); args.push_back(full); args.push_back(dir);
        g_model_job_file = full;
        if (!g_model_job.start(args, g_exe_dir + "model_log.txt")) { v.failed = true; v.err = "Could not start the model reader (" + args[0] + ")."; }
        else g_status = "Reading the model " + full + " ...";
        return;
    }
}
static const char* CHARS[] = {"Shrek", "Donkey", "Fiona", "Gingerbread Man", "Puss in Boots", "Prince Charming", "Humpty Dumpty",
                              "Red Riding Hood", "Pinocchio", "Three Little Pigs", "Goldilocks", "Thelonious"};

// plants (Suburbs' kept props): their meshes from the asset cache when it has them ("level:r04_suburbs;atomic:N")
static std::map<std::string, Mesh> g_plant_mesh; static std::set<std::string> g_plant_tried;
static const Mesh* plant_mesh(const std::string& level, int a) {
    char sid[96]; snprintf(sid, sizeof sid, "level:%s;atomic:%d", level.empty() ? "r04_suburbs" : level.c_str(), a);
    auto it = g_plant_mesh.find(sid);
    if (it != g_plant_mesh.end()) return it->second.vao ? &it->second : nullptr;
    if (g_plant_tried.count(sid)) return nullptr;
    g_plant_tried.insert(sid);
    std::string src = sid; if (auto al = g_alias.find(src); al != g_alias.end()) src = al->second;
    for (auto& as : g_assets) if (as.source == src) { Mesh& m = g_plant_mesh[sid]; if (load_mesh(as, m)) return &m; break; }
    return nullptr;
}

// library meshes for "Real models": a breakable by name, a scenery piece by "level:<l>;atomic:<n>"
static std::map<std::string, Mesh> g_obj_mesh; static std::set<std::string> g_obj_tried;
static const Mesh* asset_mesh(bool by_source, const std::string& key) {
    const std::string k = (by_source ? "s:" : "n:") + key;
    auto it = g_obj_mesh.find(k);
    if (it != g_obj_mesh.end()) return it->second.vao ? &it->second : nullptr;
    if (g_obj_tried.count(k)) return nullptr;
    g_obj_tried.insert(k);
    std::string src = key; if (auto al = g_alias.find(src); by_source && al != g_alias.end()) src = al->second;
    for (auto& as : g_assets)
        if (by_source ? as.source == src : (as.name == key && as.kind == "entity_model")) { Mesh& m = g_obj_mesh[k]; if (load_mesh(as, m)) return &m; break; }
    return nullptr;
}
// the game model an object stands for in Real models (the stock entity's, or its class's template's: the asset cache's
// TEMPLATE_MODELS); "" none. real_mesh: that mesh when Real models is on and the cache has it (else its box is drawn)
static std::string real_model_of(const Obj& o) {
    if (o.type == "breakable") return o.model;
    if (fixed_creature(o)) return o.kind == "frog" ? "AnimGiantFrog" : "AnimKnightStatue";
    if (o.type == "item" || o.type == "row") return "PickupItem";
    if (o.type == "potion") return "PotionBlue";
    if (o.type == "knight") return "CreatureKnight";
    if (o.type == "unused" && o.kind == "mine") return "PickupPumpkinBomb";
    if (o.type == "creature") return o.kind == "troll" ? "CreatureTroll" : o.kind == "peasant" ? "CreaturePeasant" : "CreatureKnight";
    return "";
}
static std::string look_png(const std::string& v);
static GLuint tex_of(const std::string& png);
// a model's part's texture for object o: its "retex" one when it has one (and the cache has the picture)
static GLuint obj_tex(const Obj& o, const Mesh::Part& pt) {
    if (o.retex.empty() || pt.key.empty()) return pt.tex;
    auto it = o.retex.find(pt.key);
    if (it == o.retex.end()) return pt.tex;
    const GLuint t = tex_of(look_png(it->second));
    return t ? t : pt.tex;
}
// a png's texture name ("<cache>/tex/<level>/<name>.png" -> name); "" none
static std::string png_key(const std::string& png) {
    if (png.empty()) return "";
    std::string k = png.substr(png.find_last_of("/\\") + 1);
    if (k.size() > 4 && k.compare(k.size() - 4, 4, ".png") == 0) k.resize(k.size() - 4);
    return k;
}
// a png swapped as object o's "retex" says (its picture in the cache), else as it is
static std::string obj_png(const Obj& o, const std::string& png) {
    if (o.retex.empty()) return png;
    auto it = o.retex.find(png_key(png));
    if (it == o.retex.end()) return png;
    const std::string p = look_png(it->second);
    return p.empty() ? png : p;
}
static const Mesh* real_mesh(const Obj& o) {
    if (!g_real) return nullptr;
    const std::string n = real_model_of(o);
    return n.empty() ? nullptr : asset_mesh(false, n);
}
// the game model an object is (the Picked window: user 2026-12-08, "Tell objects model name on settings panel"); "" none
static std::string obj_model_name(const Obj& o) {
    if (o.type == "scenery" || o.type == "plant") {
        const std::string lv = o.level.empty() && o.type == "plant" ? std::string("r04_suburbs") : o.level;
        const std::string sid = "level:" + lv + ";atomic:" + std::to_string(o.atomic);
        std::string src = sid; if (auto al = g_alias.find(src); al != g_alias.end()) src = al->second;
        for (auto& as : g_assets) if (as.source == src || as.source == sid) return as.name + " (" + lv + ")";
        return lv + " model " + std::to_string(o.atomic);
    }
    if (o.type == "model") return o.file.substr(o.file.find_last_of("/\\") + 1);
    return real_model_of(o);
}
// a whole piece's frame as the 3D pass draws it (trackbuild.place_scenery: re-centred, bottom on y), a part's frame in
// it and the part's box
static bool group_model(const Obj& o, M4& model) {
    const Mesh* m = asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(o.atomic));
    if (!m) return false;
    const float yr = o.yaw * 0.01745329f, k = o.scale, c = cosf(yr) * k, sn = sinf(yr) * k;
    model = M4{}; model.m[0] = c; model.m[2] = sn; model.m[5] = k; model.m[8] = -sn; model.m[10] = c;
    model.m[12] = o.x; model.m[13] = o.y; model.m[14] = o.z; model.m[15] = 1;
    const float mx = (m->lo[0] + m->hi[0]) / 2, mz = (m->lo[2] + m->hi[2]) / 2;
    model.m[12] -= model.m[0] * mx + model.m[8] * mz; model.m[14] -= model.m[2] * mx + model.m[10] * mz; model.m[13] -= m->lo[1] * k;
    return true;
}
static M4 part_model(const M4& g, const GroupPart& p) {
    M4 r = g;
    for (int a = 0; a < 3; a++) r.m[12 + a] += g.m[a] * p.off[0] + g.m[4 + a] * p.off[1] + g.m[8 + a] * p.off[2];
    return r;
}
static const Mesh* part_mesh(const Obj& o, const GroupPart& p) { return asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(p.atomic)); }
static bool part_box(const Obj& o, int i, V3 c[8]) {
    const auto* gp = group_parts(o); if (!gp || i < 0 || i >= (int)gp->size()) return false;
    M4 g; if (!group_model(o, g)) return false;
    const Mesh* me = part_mesh(o, (*gp)[i]); if (!me) return false;
    const M4 m = part_model(g, (*gp)[i]);
    for (int k = 0; k < 8; k++) {
        const float p[3] = {(k & 1) ? me->hi[0] : me->lo[0], (k & 2) ? me->hi[1] : me->lo[1], (k & 4) ? me->hi[2] : me->lo[2]};
        c[k] = V3{m.m[0] * p[0] + m.m[4] * p[1] + m.m[8] * p[2] + m.m[12], m.m[1] * p[0] + m.m[5] * p[1] + m.m[9] * p[2] + m.m[13],
                  m.m[2] * p[0] + m.m[6] * p[1] + m.m[10] * p[2] + m.m[14]};
    }
    return true;
}
// the houses as the exporter builds them (devtools/trackdeco.py house_shape via house_at): textured triangles per
// texture, lit as trackbake lights them (ambient + sun by the face normal, no shadows)
static GLuint tex_of(const std::string& png);          // (below: a png from the cache, or a generated tt_* texture)
struct TexBatch {
    GLuint vao = 0, vbo = 0; struct Part { GLuint tex; int first, count; }; std::vector<Part> parts;
    std::vector<std::string> keys; std::vector<float> cpu;   // (the eye dropper: each part's png, the corners)
    template <class ByTex> void upload(const ByTex& by_tex) {   // (a map, or a list in drawing order: texture -> vertices)
        std::vector<MVtx> all; parts.clear(); keys.clear(); cpu.clear();
        for (auto& kv : by_tex) {
            const GLuint t = tex_of(kv.first);              // (a png, or "gen:tt_*" made here)
            parts.push_back({t, (int)all.size(), (int)kv.second.size()}); keys.push_back(kv.first);
            all.insert(all.end(), kv.second.begin(), kv.second.end());
            for (const MVtx& q : kv.second) cpu.insert(cpu.end(), q.p, q.p + 3);
        }
        if (!vao) { G.GenVertexArrays(1, &vao); G.GenBuffers(1, &vbo); }
        G.BindVertexArray(vao); G.BindBuffer(GL_ARRAY_BUFFER, vbo);
        G.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(all.size() * sizeof(MVtx)), all.data(), GL_DYNAMIC_DRAW);
        G.EnableVertexAttribArray(0); G.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
        G.EnableVertexAttribArray(1); G.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, (void*)12);
        G.EnableVertexAttribArray(2); G.VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, 24, (void*)20);
    }
};
static void roll_model(M4& M, float deg, float pdeg, const float* lo, const float* hi);
// a house's box in its own axes (x: its side, y: up from its foot, z: its front; trackbuild place_deco the same)
static void house_bounds(const Obj& o, float lo[3], float hi[3]) {
    const float W = std::max(6.0f, o.hw), D = std::max(6.0f, o.hd), H = std::clamp(o.floors, 1, 6) * 7.0f + 1.0f + o.roof;
    lo[0] = -W / 2 - 1; lo[1] = 0; lo[2] = -D / 2 - 1; hi[0] = W / 2 + 1; hi[1] = H; hi[2] = D / 2 + 1;
}
// a house tipped / turned over (Rotation; roll_model about its box, as obj_box): an upright house's point to where it is
// drawn (trackbuild place_deco: roll_place the same)
struct HouseTurn { bool on = false; M4 m{}; float lx = 1, lz = 0, fx = 0, fz = 1; };
static HouseTurn house_turn(const Obj& o) {
    HouseTurn t; if (o.roll == 0 && o.pitch == 0) return t;
    const float yr = o.yaw * 0.01745329f; t.fx = sinf(yr); t.fz = cosf(yr); t.lx = t.fz; t.lz = -t.fx;
    float lo[3], hi[3]; house_bounds(o, lo, hi);
    t.m.m[0] = t.lx; t.m.m[2] = t.lz; t.m.m[5] = 1; t.m.m[8] = t.fx; t.m.m[10] = t.fz; t.m.m[12] = o.x; t.m.m[13] = o.y; t.m.m[14] = o.z; t.m.m[15] = 1;
    roll_model(t.m, o.roll, o.pitch, lo, hi); t.on = true; return t;
}
static V3 house_pt(const Obj& o, const HouseTurn& t, const V3& w) {
    if (!t.on) return w;
    const float dx = w.x - o.x, dy = w.y - o.y, dz = w.z - o.z, p0 = dx * t.lx + dz * t.lz, p2 = dx * t.fx + dz * t.fz;
    const float* m = t.m.m;
    return V3{m[0] * p0 + m[4] * dy + m[8] * p2 + m[12], m[1] * p0 + m[5] * dy + m[9] * p2 + m[13], m[2] * p0 + m[6] * dy + m[10] * p2 + m[14]};
}
static const char* HOUSE_WALL[3] = {"sub_building4_01", "sub_building2_02", "sub_building2_05"}, *HOUSE_ROOF[2] = {"sub_roof_01", "sub_roof_02"},
                  *HOUSE_WIN[3] = {"sub_window03", "sub_window06", "sub_window01"}, *HOUSE_DOOR = "sub_door02";   // (trackdeco)
static void house_faces(const Obj& o, std::map<std::string, std::vector<MVtx>>& out) {
    const char* const* WALL = HOUSE_WALL; const char* const* ROOF = HOUSE_ROOF; const char* const* WIN = HOUSE_WIN;
    const float TILE = 8, FLOOR = 7, e = 1.2f;
    auto tex = [&o](const char* n) { return obj_png(o, g_cache + "/tex/r04_suburbs/" + n + ".png"); };   // (its "retex")
    const float yr = o.yaw * 0.01745329f, tx = sinf(yr), tz = cosf(yr), W = std::max(6.0f, o.hw), D = std::max(6.0f, o.hd), rh = o.roof;
    const int floors = std::clamp(o.floors, 1, 6);
    const float gy = o.y, y0 = gy - 1, y1 = gy + floors * FLOOR + 1;
    const V3 c{o.x + tx * D / 2, gy, o.z + tz * D / 2};
    const float fx = -tz, fz = tx, ox = -tx, oz = -tz;          // along (house_shape's f), away from the front (out_)
    auto P = [&](float along, float off, float y) { return V3{c.x + fx * along + ox * off, y, c.z + fz * along + oz * off}; };
    const float sun[3] = {0, 0.5f / 1.00349f, 0.87f / 1.00349f};
    const HouseTurn ht = house_turn(o);
    auto face = [&](const std::string& t, V3 a, V3 b, V3 cc, V3 d, const float uv[4][2], bool tri) {
        a = house_pt(o, ht, a); b = house_pt(o, ht, b); cc = house_pt(o, ht, cc); d = house_pt(o, ht, d);
        float u[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, v[3] = {cc.x - a.x, cc.y - a.y, cc.z - a.z};
        float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        float ln = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-6f;
        float ndl = fabsf((n[0] * sun[0] + n[1] * sun[1] + n[2] * sun[2]) / ln);   // (either side: the editor draws both)
        uint8_t col[4] = {(uint8_t)std::min(255.0f, 50 + 352 * ndl * 0.5f), (uint8_t)std::min(255.0f, 57 + 272 * ndl * 0.5f), (uint8_t)std::min(255.0f, 85 + 204 * ndl * 0.5f), 255};
        V3 q[4] = {a, b, cc, d};
        auto& vv = out[t];
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        for (int k = 0; k < (tri ? 3 : 6); k++) {
            MVtx m{}; const V3& p = q[idx[k]]; m.p[0] = p.x; m.p[1] = p.y; m.p[2] = p.z; m.uv[0] = uv[idx[k]][0]; m.uv[1] = uv[idx[k]][1];
            memcpy(m.c, col, 4); vv.push_back(m);
        }
    };
    const std::string wt = tex(WALL[((o.wall_tex % 3) + 3) % 3]), rt = tex(ROOF[((o.roof_tex % 2) + 2) % 2]), wn = tex(WIN[((o.window_tex % 3) + 3) % 3]);
    const V3 fl = P(-W / 2, 0, 0), fr = P(W / 2, 0, 0), bl = P(-W / 2, D, 0), br = P(W / 2, D, 0);
    const V3 walls[4][2] = {{fl, fr}, {br, bl}, {bl, fl}, {fr, br}};
    const float lens[4] = {W, W, D, D};
    for (int k = 0; k < 4; k++) {
        V3 a = walls[k][0], b = walls[k][1];
        const float uv[4][2] = {{0, (y1 - y0) / TILE}, {lens[k] / TILE, (y1 - y0) / TILE}, {lens[k] / TILE, 0}, {0, 0}};
        face(wt, V3{a.x, y0, a.z}, V3{b.x, y0, b.z}, V3{b.x, y1, b.z}, V3{a.x, y1, a.z}, uv, false);
    }
    const V3 ra0 = P(-W / 2, D / 2, y1 + rh), rb0 = P(W / 2, D / 2, y1 + rh);
    const V3 ra{ra0.x - fx * e, ra0.y, ra0.z - fz * e}, rb{rb0.x + fx * e, rb0.y, rb0.z + fz * e};
    const V3 flo = P(-W / 2 - e, -e, y1 - 0.6f), fro = P(W / 2 + e, -e, y1 - 0.6f), blo = P(-W / 2 - e, D + e, y1 - 0.6f), bro = P(W / 2 + e, D + e, y1 - 0.6f);
    const float slope = std::hypot(D / 2 + e, rh + 0.6f);
    const float ruv[4][2] = {{0, slope / TILE}, {(W + 2 * e) / TILE, slope / TILE}, {(W + 2 * e) / TILE, 0}, {0, 0}};
    face(rt, flo, fro, rb, ra, ruv, false);
    face(rt, bro, blo, ra, rb, ruv, false);
    const float guv[4][2] = {{0, rh / TILE}, {D / TILE, rh / TILE}, {D / 2 / TILE, 0}, {D / 2 / TILE, 0}};
    face(wt, P(-W / 2, 0, y1), P(-W / 2, D, y1), ra0, ra0, guv, true);
    face(wt, P(W / 2, D, y1), P(W / 2, 0, y1), rb0, rb0, guv, true);
    const int cols = std::max(2, (int)(W / 7));
    const float puv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    for (int r = 0; r < floors; r++)
        for (int k = 0; k < cols; k++) {
            const float along = -W / 2 + (k + 0.5f) * W / cols;
            const bool door = r == 0 && k == cols / 2;
            const float w = door ? 4.0f : 3.0f, h = door ? 5.5f : 4.2f, yb = door ? gy : gy + r * FLOOR + 1.6f;
            face(door ? tex(HOUSE_DOOR) : wn, P(along - w / 2, -0.08f, yb), P(along + w / 2, -0.08f, yb), P(along + w / 2, -0.08f, yb + h), P(along - w / 2, -0.08f, yb + h), puv, false);
        }
}
static TexBatch g_houses, g_roads_batch, g_ground_batch, g_fringe_batch, g_paths_batch;
struct DropDraw { const Mesh* m; M4 model; int obj; };         // (the eye dropper: each game model drawn last frame, its frame, its object or -1)
static std::vector<DropDraw> g_drop_draws;
static ImGuiID g_drop_id = 0, g_drop_for = 0;                  // (the eye dropper: the texture picker waiting for a click; the one the result is for)
static std::string g_drop_val; static int g_drop_frame = -100;
static std::string g_dropat_arg;                               // (tests) --dropat x,y: the eye dropper's pick there printed
static bool g_ground_wire = false;                             // the Ground tool's "Show the ground's polygons" (drawn through the roads)

// ---------------------------------------------------------------- themed pieces (plan 4.3: tools/piecekit.py STYLES)
// Each style / kind / size is made once by the exporter (trackbuild.py piecemesh) into <cache>/pieces/<key>/mesh.sncm
// (the piece's own space: x across, y up, z forward from its start) and placed here as trackbuild.place_pieces
// (piecekit.placed) places it: turned by its yaw, every vertex on the ground under it. Until then it is drawn plain.
static const char* PIECE_MODEL_VER = "v2";                // (bump when piecekit's models change: the cached meshes are remade)
struct PieceTpl { bool loaded = false, failed = false; std::vector<std::pair<std::string, std::vector<MVtx>>> parts; };
static std::map<std::string, PieceTpl> g_piece_tpl;      // by piece_tpl_key
static Job g_piece_job; static std::string g_piece_job_key;
static TexBatch g_pieces;
static std::string piece_hide_arg(const Obj& o) {        // its parts left off as trackbuild piecemesh takes them: "rail+props", "-"
    std::string h = o.phide.empty() ? "-" : o.phide;
    for (char& ch : h) if (ch == ' ') ch = '+';
    return h;
}
static std::string piece_tpl_key(const Obj& o) {
    char b[200]; snprintf(b, sizeof b, "%s_%s_%s_%.2f_%.2f_%.2f_", PIECE_MODEL_VER, o.pstyle.c_str(), o.kind.c_str(), o.pw, o.pl, o.ph);
    return b + piece_hide_arg(o);
}
static const PieceTpl* piece_tpl(const Obj& o) {          // its model when made and read, else null (drawn plain)
    if (o.type != "piece" || o.pstyle.empty()) return nullptr;
    auto it = g_piece_tpl.find(piece_tpl_key(o));
    return it != g_piece_tpl.end() && it->second.loaded ? &it->second : nullptr;
}
static bool piece_tpl_load(const std::string& file, PieceTpl& T) {
    std::string d;
    if (!read_text(file, d) || d.size() < 20 || memcmp(d.data(), "SNCM", 4)) return false;
    uint32_t hdr[4]; memcpy(hdr, d.data() + 4, 16);
    const uint32_t nv = hdr[1], ni = hdr[2], nm = hdr[3];
    if (hdr[0] != 1 || d.size() < 20 + (size_t)nv * 24 + (size_t)ni * 4 + (size_t)nm * 104) return false;
    const char* vp = d.data() + 20; const char* ip = vp + (size_t)nv * 24; const char* mp = ip + (size_t)ni * 4;
    T.parts.clear();
    for (uint32_t k = 0; k < nm; k++) {
        uint32_t fc[2]; memcpy(fc, mp + 104 * k, 8);
        char tex[97] = {0}; memcpy(tex, mp + 104 * k + 8, 96);
        std::vector<MVtx> v;
        for (uint32_t i = fc[0]; i < fc[0] + fc[1] && i < ni; i++) {
            uint32_t j; memcpy(&j, ip + 4 * (size_t)i, 4);
            if (j >= nv) return false;
            MVtx m; memcpy(&m, vp + 24 * (size_t)j, 24); v.push_back(m);
        }
        T.parts.push_back({tex[0] ? g_cache + "/" + tex : std::string(), std::move(v)});
    }
    return true;
}
static void poll_pieces() {                               // every frame: the models of the project's themed pieces
    int code = 0;
    if (g_piece_job.done(&code)) {
        PieceTpl& T = g_piece_tpl[g_piece_job_key];
        T.loaded = code == 0 && piece_tpl_load(g_cache + "/pieces/" + g_piece_job_key + "/mesh.sncm", T);
        T.failed = !T.loaded;
        if (T.failed) g_status = "Could not make the piece's model: " + g_piece_job.last_lines(1);
    }
    if (g_piece_job.running() || g_cache.empty()) return;
    for (const Obj& o : E.trk.objects) {
        if (o.type != "piece" || o.pstyle.empty() || !piece_style_has(piece_style_of(o.pstyle), o.kind)) continue;
        const std::string key = piece_tpl_key(o);
        PieceTpl& T = g_piece_tpl[key];
        if (T.loaded || T.failed) continue;
        const std::string dir = g_cache + "/pieces/" + key, file = dir + "/mesh.sncm";
        if (file_exists(file) && piece_tpl_load(file, T)) { T.loaded = true; continue; }
        SDL_CreateDirectory((g_cache + "/pieces").c_str()); SDL_CreateDirectory(dir.c_str());
        auto args = python_tool("../tools/trackbuild.py", "snc_trackbuild.exe");
        args.push_back("piecemesh"); args.push_back(o.pstyle); args.push_back(o.kind);
        for (float v : {o.pw, o.pl, o.ph}) { char b[24]; snprintf(b, sizeof b, "%.2f", v); args.push_back(b); }
        args.push_back(file); args.push_back(piece_hide_arg(o));
        g_piece_job_key = key;
        if (!g_piece_job.start(args, g_exe_dir + "piece_log.txt")) { T.failed = true; g_status = "Could not start the exporter (" + args[0] + ") for the piece's model."; }
        return;
    }
}
static void piece_faces(const Obj& o, const PieceTpl& T, std::map<std::string, std::vector<MVtx>>& out) {
    const float yr = o.yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr), rx = fz, rz = -fx, L = o.pl;
    std::map<std::pair<long, long>, float> gc;            // (the ground under each spot, once)
    for (auto& [tex, vs] : T.parts) {
        auto& dst = out[obj_png(o, tex)];                // (its "retex")
        for (MVtx v : vs) {
            const float wx = o.x + rx * v.p[0] + fx * (v.p[2] - L / 2), wz = o.z + rz * v.p[0] + fz * (v.p[2] - L / 2);
            const std::pair<long, long> k{lroundf(wx * 1000), lroundf(wz * 1000)};
            auto it = gc.find(k); if (it == gc.end()) it = gc.emplace(k, o.rigid ? o.y : obj_height(wx, wz)).first;
            v.p[0] = wx; v.p[1] += it->second + 0.03f; v.p[2] = wz;
            dst.push_back(v);
        }
    }
}

// an object's textures that can be swapped ("retex"; user 2026-12-05): {key (its texture's name; a plain piece's "top" /
// "side"), label, its picture (png; "" none)} - its game model's (scenery, a whole piece's parts too, a breakable), a
// themed piece's model's (once made), a plain piece's two, a house's four. Empty: none (or its model not read yet).
struct TexSlot { std::string key, label, png; };
static std::vector<TexSlot> obj_tex_slots(const Obj& o) {
    std::vector<TexSlot> out; std::set<std::string> seen;
    auto add = [&](const std::string& key, const std::string& label, const std::string& png) { if (!key.empty() && seen.insert(key).second) out.push_back({key, label, png}); };
    auto add_png = [&](const std::string& png) { add(png_key(png), png_key(png), png); };
    auto add_mesh = [&](const Mesh* m, const std::string& lv) {
        if (!m) return;
        for (auto& pt : m->parts) if (!pt.key.empty()) {
            std::string png;                             // (its picture: the cache's, in the model's level or any)
            for (const std::string& l : {lv, std::string("r04_suburbs")}) if (png.empty() && !l.empty() && file_exists(g_cache + "/tex/" + l + "/" + pt.key + ".png")) png = g_cache + "/tex/" + l + "/" + pt.key + ".png";
            add(pt.key, pt.key, png);
        }
    };
    if (o.type == "scenery") {
        add_mesh(asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(o.atomic)), o.level);
        if (const auto* gp = group_parts(o)) for (int i = 0; i < (int)gp->size(); i++) if (!part_hidden(o, i)) add_mesh(part_mesh(o, (*gp)[i]), o.level);
    } else if (o.type == "breakable") add_mesh(asset_mesh(false, o.model), "");
    else if (o.type == "piece") {
        if (const PieceTpl* T = piece_tpl(o)) { for (auto& pt : T->parts) add_png(pt.first); }
        else if (o.pstyle.empty()) {
            const bool loop = piece_kind_of(o.kind) == PIECE_LOOP;
            add("top", loop ? "Road" : "Top", ""); add("side", loop ? "Rails" : "Sides", "");
        }
    } else if (o.type == "house") {
        for (const char* n : {HOUSE_WALL[((o.wall_tex % 3) + 3) % 3], HOUSE_ROOF[((o.roof_tex % 2) + 2) % 2], HOUSE_WIN[((o.window_tex % 3) + 3) % 3], HOUSE_DOOR})
            add_png(g_cache + "/tex/r04_suburbs/" + n + ".png");
    }
    return out;
}

// ---------------------------------------------------------------- Auto Populate (tools/trackpopulate.py)
static Job g_pop_job; static bool g_populate_arg;
static std::string g_save_arg_pop;                        // (tests: --populate with --save)
static void start_populate() {
    if (g_pop_job.running()) return;
    const std::string proj = g_exe_dir + "populate_project.json", st = g_exe_dir + "populate_settings.json", out = g_exe_dir + "populate_out.json";
    if (!write_text(proj, track_to_json(E.trk))) { g_status = "Could not write " + proj; return; }
    char b[256];
    snprintf(b, sizeof b, "{\"theme\": %s, \"houses\": %.2f, \"plants\": %.2f, \"roadside\": %.2f, \"item_rows\": %d, \"pads\": %d, \"seed\": %d}\n",
             json_quote(E.trk.pop_theme).c_str(), E.trk.pop_houses, E.trk.pop_plants, E.trk.pop_roadside, E.trk.pop_rows, E.trk.pop_pads, E.trk.pop_seed);
    write_text(st, b);
    remove(out.c_str());
    auto args = python_tool("../tools/trackpopulate.py", "snc_trackpopulate.exe");
    args.push_back(proj); args.push_back(st); args.push_back(out);
    g_status = g_pop_job.start(args, g_exe_dir + "populate_log.txt") ? "Populating ..." : "Could not start Auto Populate (" + args[0] + ").";
}
static bool save_project(const std::string& p);
static void poll_populate() {
    int code = 0;
    if (!g_pop_job.done(&code)) return;
    std::string t, err; Track got;
    if (code != 0 || !read_text(g_exe_dir + "populate_out.json", t) || t.find('{') == std::string::npos) {
        std::string l = g_pop_job.last_lines(1); if (l.rfind("error: ", 0) == 0) l = l.substr(7);
        g_status = "Auto Populate stopped: " + l; return;
    }
    if (!track_from_json("{\"format\": 1, " + t.substr(t.find('{') + 1), got, &err)) { g_status = "Auto Populate: " + err; return; }
    E.snapshot();
    int kept = 0;
    std::vector<Obj> keep;
    for (auto& o : E.trk.objects) if (!o.autop) keep.push_back(o); else kept++;
    for (Obj o : got.objects) { o.autop = true; o.y = obj_height(o.x, o.z); keep.push_back(o); }
    const int added = (int)(keep.size() - (E.trk.objects.size() - kept));
    E.trk.objects = keep; E.obj = -1;
    E.trk.scenery = false; E.trk.ground = 1; E.trk.auto_items = false;
    E.changed();
    Json j; std::string summary;
    if (json_parse(t, j, &err)) if (const Json* lg = j.get("log"); lg && lg->kind == Json::Arr)
        for (auto& l : lg->a) if (l.kind == Json::Str) summary += (summary.empty() ? "" : ", ") + l.s;
    g_status = "Populated (" + std::to_string(added) + " objects): " + summary + ".";
    if (!g_save_arg_pop.empty()) save_project(g_save_arg_pop);
}

static bool save_project(const std::string& p) {
    for (Obj& o : E.trk.objects) if (o.type == "model" || (o.type == "mover" && !o.file.empty())) o.file = model_rel(model_full(o.file, E.path), p);
    cam_to_track(E.trk);                                  // (where the camera is: back there when it is opened again)
    if (!write_text(p, track_to_json(E.trk))) { g_status = "Could not save " + p; return false; }
    E.path = p; E.dirty = false; g_last_project = absolute_path(p); settings_save();
    g_status = "Saved " + p;
    return true;
}
static bool open_project(const std::string& p) {
    std::string t, err; Track trk;
    if (!read_text(p, t) || !track_from_json(t, trk, &err)) { g_status = "Could not open " + p + (err.empty() ? "" : ": " + err); return false; }
    E.trk = trk; E.path = p; E.dirty = false; E.undo.clear(); E.redo.clear(); E.sel = -1; E.road = std::max(0, race_index(trk)); E.geo_dirty = true; E.rev++;
    if (E.trk.id.empty()) E.trk.id = "track";
    cam_from_track(trk);                                  // (the camera where it was when saved)
    g_last_project = absolute_path(p); settings_save();
    g_status = "Opened " + p;
    return true;
}
static std::string pack_folder_name() { std::string n; for (char c : E.trk.id) n += isalnum((unsigned char)c) ? (char)tolower(c) : '_'; return n.empty() ? "track" : n; }

// ---------------------------------------------------------------- the collision view (LEVEL_EDITOR_PLAN 4.8, Phase 3)
// The track's collision as exported (trackbuild --colcheck: the .wcol as built) through the F1 tool's checks
// (port/runtime/colcheck.c, the same code): a tint by slope / material / speed, the outlines, and the problems -
// polygons the game skips (yellow stripes), holes in concave polygons (cyan), thin walls (orange) - also in Checks.
struct ColView {
    std::vector<CcPoly> polys;
    Lines fill, lines, warn, wline, sides, posts;          // (posts: the Respawn tint's respawn points)
    bool loaded = false, show = false, problems = true, walls = true, arrows = false;   // (shown: by Check collision)
    int tint = 4;                                        // 0 slope, 1 material, 2 speed, 3 respawn, 4 collision (the default: user 2026-12-08)
    uint32_t broken = 0, concave = 0, thin_pairs = 0, thin_pieces = 0, big = 0;
    std::vector<Issue> issues;
    std::vector<V3> floor_bad, thin_at;                  // (the checks list: floors with no collision or a hole; thin walls)
    int rev = -1, ground_rev = -1; std::string path;     // the editor's state the export was made from
    bool dirty = false;                                  // (a view setting changed: built again)
    bool checking = false;                               // the Check collision export is running
    std::string file = "colcheck.wcol";
};
static ColView g_col;
static float g_mat_fric[64], g_mat_res[64]; static int g_nmat = 0;   // the asset cache's materials.txt (matattr.txt)
static std::vector<std::string> g_mat_name;
static void load_materials() {
    g_nmat = 0; g_mat_name.clear();
    std::string t; if (!read_text(g_cache + "/materials.txt", t)) return;
    for (const std::string& ln : split(t, '\n')) {
        int id; char nm[64]; float f, r, res;
        if (sscanf(ln.c_str(), "%d %63s %f %f %f", &id, nm, &f, &r, &res) != 5 || id < 0 || id >= 64) continue;
        while ((int)g_mat_name.size() <= id) g_mat_name.push_back("");
        g_mat_fric[id] = f; g_mat_res[id] = res; g_mat_name[id] = nm;
        g_nmat = std::max(g_nmat, id + 1);
    }
}
static bool col_current() { return g_col.loaded && g_col.rev == E.rev && g_col.ground_rev == E.ground_rev && g_col.path == E.path; }
// .wcol (TSEC v5, shrek_collision_tools/devtools/wcol.py): the polygons as the game's list has them; the game's normal
// is the negated Newell normal (checked against the F1 tool's RAM dump)
static bool read_wcol(const std::string& file, std::vector<CcPoly>& out, uint32_t* big, std::string* err) {
    std::string d; out.clear(); *big = 0;
    if (!read_text(file, d)) { *err = "no file " + file; return false; }
    auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= d.size()) memcpy(&v, d.data() + o, 4); return v; };
    if (d.size() < 0x40 || d.compare(0, 4, "TSEC") != 0 || u32(4) != 5) { *err = "not a TSEC v5 .wcol"; return false; }
    const uint32_t nv = u32(8), np = u32(12);
    size_t o = 0x40 + 16 * (size_t)nv;
    if (o > d.size()) { *err = "the file is cut short"; return false; }
    const float* V = (const float*)(d.data() + 0x40);
    out.reserve(np);
    for (uint32_t i = 0; i < np; i++) {
        if (o + 8 > d.size()) { *err = "the file is cut short"; return false; }
        uint32_t mat = u32(o), n = u32(o + 4);
        if (o + 8 + 4 * (size_t)n > d.size()) { *err = "the file is cut short"; return false; }
        CcPoly p{}; p.mat = mat; p.k = (int)std::min<uint32_t>(n, 16);
        if (n > 16) (*big)++;
        for (int j = 0; j < p.k; j++) { uint32_t ix = u32(o + 8 + 4 * j); if (ix >= nv) { *err = "a vertex index past the end"; return false; } memcpy(p.c[j], V + 4 * ix, 12); }
        double nx = 0, ny = 0, nz = 0;
        for (int j = 0; j < p.k; j++) {
            const float *a = p.c[j], *b = p.c[(j + 1) % p.k];
            nx += ((double)a[1] - b[1]) * ((double)a[2] + b[2]); ny += ((double)a[2] - b[2]) * ((double)a[0] + b[0]); nz += ((double)a[0] - b[0]) * ((double)a[1] + b[1]);
        }
        double l = sqrt(nx * nx + ny * ny + nz * nz);
        if (l > 0) { p.n[0] = (float)(-nx / l); p.n[1] = (float)(-ny / l); p.n[2] = (float)(-nz / l); }
        out.push_back(p);
        o += 8 + 4 * (size_t)n;
    }
    return true;
}
// the Respawn tint's racing line (trackbuild.level_verify: resp_nodes, resp_segs; the export's budget.json): the node
// one is past on each polygon (colcheck.c cc_resp_node, as the F1 tool) -> green, or red where that node says no respawn
static std::vector<CcRSeg> g_resp_segs;
static std::vector<std::array<float, 4>> g_resp_nodes;      // x, y, z, no respawn (0 / 1)
// the places of a kind of problem: one per 40-unit cell (the middle of what is in it)
struct ColPlaces { std::map<std::pair<int, int>, std::array<double, 4>> m;
    void add(const float* p) { auto& c = m[{(int)floorf(p[0] / 40), (int)floorf(p[2] / 40)}]; c[0] += p[0]; c[1] += p[1]; c[2] += p[2]; c[3] += 1; }
    void issues(std::vector<Issue>& out, const std::string& kind, const std::string& text) const {
        for (auto& kv : m) {
            V3 at{(float)(kv.second[0] / kv.second[3]), (float)(kv.second[1] / kv.second[3]), (float)(kv.second[2] / kv.second[3])};
            char pl[48]; snprintf(pl, sizeof pl, "%d, %d", (int)lroundf(at.x), (int)lroundf(at.z));
            out.push_back(Issue{kind, text, pl, at, 1});
        }
    }
};
static void col_missing(CcBuf* fill, int* n_red, int* n_obj);   // (the Collision tint's red: below, after the drawn geometry)
static void col_build() {
    CcBuf fill{}, lines{}, warn{}, wline{}, sides{}, posts{};
    ColView& C = g_col;
    C.broken = C.concave = 0; C.issues.clear(); C.floor_bad.clear(); C.thin_at.clear();
    ColPlaces pb, pc, pt;
    int resp_red = 0, resp_green = 0, resp_posts = 0, resp_off = 0;
    for (const CcPoly& P : C.polys) {
        const CcPoly* p = &P;
        const size_t pi = (size_t)(p - C.polys.data());
        CcPg f, ln; f.n = ln.n = p->k;
        float mid[3] = {0, 0, 0};
        for (int j = 0; j < p->k; j++) {
            cc_project(p->n, p->c[0], p->c[j], 0, f.p[j]);
            cc_project(p->n, p->c[0], p->c[j], CC_LINE_EPS, ln.p[j]);
            for (int k = 0; k < 3; k++) mid[k] += p->c[j][k] / (float)p->k;
        }
        const bool wall = p->mat == CC_WALL_MAT;      // (INVISIBLEWALL)
        uint32_t col = C.tint == 0 ? (wall ? CC_WALL_FILL : cc_slope_color(p->n[1])) : C.tint == 1 ? cc_mat_color(p->mat)
                     : C.tint == 2 ? cc_speed_color(p->mat, g_mat_fric, g_mat_res, g_nmat)
                     : C.tint == 4 ? (fabsf(p->n[1]) >= 0.5f ? 0x30D05048u : 0x20A04048u) : 0;   // (Collision: green; walls darker)
        if (C.tint == 3) {                               // Respawn (as the tool: invisible walls hidden, no racing line: grey)
            const char kd = pi < g_col_src.size() ? g_col_src[pi] : 'w';   // (a surface the project says does not update it: red)
            const bool off = (kd == 'r' && !E.trk.resp_road) || (kd == 'g' && !E.trk.resp_ground) || (kd == 'o' && !E.trk.resp_obj);
            const int nd = g_resp_segs.empty() ? -1 : cc_resp_node(g_resp_segs.data(), nullptr, (int)g_resp_segs.size(), mid);
            col = wall ? 0 : off ? cc_resp_color(true, p->n[1]) : nd >= 0 && nd < (int)g_resp_nodes.size() ? cc_resp_color(g_resp_nodes[nd][3] != 0, p->n[1]) : CC_PAL_DEFAULT;
            if (!wall && off) resp_off++;
            else if (!wall && nd >= 0 && nd < (int)g_resp_nodes.size()) (g_resp_nodes[nd][3] ? resp_red : resp_green)++;
        }
        if (wall && !C.walls) col = 0;
        if (col & 0xFF) col = (col & ~0xFFu) | std::min(255u, (col & 0xFF) * 5 / 2);   // (stronger than the tool's: no game picture under it)
        cc_fan(&fill, &f, col);
        if (!(wall && (C.tint == 2 || C.tint == 3 || !C.walls)))
            for (int j = 0; j < p->k; j++) cc_line(&lines, ln.p[j], ln.p[(j + 1) % p->k], wall ? CC_WALL_LINE : CC_OUTLINE);
        const bool floor = p->n[1] >= 0.5f && !wall;
        if (cc_is_broken(p)) {
            C.broken++; pb.add(mid); if (floor) C.floor_bad.push_back(V3{mid[0], mid[1], mid[2]});
            CcPg up = f; cc_lift(&up, p->n, CC_HOLE_EPS);
            CcPg tris[CC_MAXP];
            int nt = up.n > 3 ? cc_triangulate(&up, p->n, tris, CC_MAXP) : (tris[0] = up, 1);
            for (int t = 0; t < nt; t++) cc_stripes(&warn, &tris[t], p->n, CC_WARN, CC_WARN_B, CC_STRIPE);
            for (int j = 0; j < p->k; j++) cc_line(&wline, ln.p[j], ln.p[(j + 1) % p->k], CC_WARN);
        } else if (cc_concave(&warn, &wline, p)) { C.concave++; pc.add(mid); if (floor) C.floor_bad.push_back(V3{mid[0], mid[1], mid[2]}); }
        if (fabsf(p->n[1]) < 0.5f && !(wall && !C.walls)) {   // a wall's side: an arrow out of its middle, the way it faces
            float e[3], b1[3], b2[3], s[3] = {-p->n[2], 0, p->n[0]};
            float sl = sqrtf(s[0] * s[0] + s[2] * s[2]); if (sl > 0) { s[0] /= sl; s[2] /= sl; }
            for (int k = 0; k < 3; k++) { e[k] = mid[k] + p->n[k] * 2.5f; b1[k] = mid[k] + p->n[k] * 1.6f + s[k] * 0.6f; b2[k] = mid[k] + p->n[k] * 1.6f - s[k] * 0.6f; }
            const uint32_t ac = wall ? CC_WALL_LINE : 0xFFFFFFE0u;
            cc_line(&sides, mid, e, ac); cc_line(&sides, e, b1, ac); cc_line(&sides, e, b2, ac);
        }
    }
    if (C.tint == 4) {                                   // Collision: what is drawn with no collision on it, red
        int nr = 0, no = 0; col_missing(&fill, &nr, &no);
        SDL_Log("colview collision: %d red pieces of road / ground, %d objects with no collision", nr, no);
    }
    const uint32_t tl0 = wline.n, tw0 = warn.n;
    cc_thin_walls(C.polys.data(), (int)C.polys.size(), &warn, &wline, &C.thin_pairs, &C.thin_pieces);
    for (uint32_t i = tl0; i < wline.n; i++) pt.add(wline.v[i].p);
    for (auto& kv : pt.m) C.thin_at.push_back(V3{(float)(kv.second[0] / kv.second[3]), (float)(kv.second[1] / kv.second[3]), (float)(kv.second[2] / kv.second[3])});
    pb.issues(C.issues, "Collision: no collision", "Polygons with an edge shorter than 0.005: the game skips them, so karts fall or drive "
              "through there (yellow stripes in the collision view).");
    pc.issues(C.issues, "Collision: holes", "Concave polygons: the game collides only with the part inside every edge line, the rest "
              "is a hole (cyan in the collision view).");
    pt.issues(C.issues, "Collision: thin walls", "Faces back to back closer than 0.25: a racer who touches one is pulled into the wall "
              "(orange in the collision view).");
    if (C.tint == 3 && !E.trk.respawn_points.empty())    // the project's own respawn points: a white post 5 up and an arrow the way it faces
        for (const RespPt& q : E.trk.respawn_points) {
            const float a = q.yaw * 3.14159265f / 180, fx = sinf(a), fz = cosf(a);
            const float p0[3] = {q.x, q.y + 0.3f, q.z}, up[3] = {q.x, q.y + 5.3f, q.z}, f[3] = {q.x + fx * 3, q.y + 0.3f, q.z + fz * 3};
            const float b1[3] = {f[0] - fx + fz * 0.8f, f[1], f[2] - fz - fx * 0.8f}, b2[3] = {f[0] - fx - fz * 0.8f, f[1], f[2] - fz + fx * 0.8f};
            cc_line(&posts, p0, up, 0xFFFFFFC0u); cc_line(&posts, p0, f, 0xFFFFFFC0u); cc_line(&posts, f, b1, 0xFFFFFFC0u); cc_line(&posts, f, b2, 0xFFFFFFC0u);
            resp_posts++;
        }
    else if (C.tint == 3)                                // every respawn point: a white post 5 up (where the racer appears) and a cross
        for (size_t i = 0; i < g_resp_nodes.size(); i++) {
            const auto& q = g_resp_nodes[i];
            if (q[3]) continue;
            bool dup = false;
            for (size_t j = 0; j < i && !dup; j++) dup = !g_resp_nodes[j][3] && g_resp_nodes[j][0] == q[0] && g_resp_nodes[j][1] == q[1] && g_resp_nodes[j][2] == q[2];
            if (dup) continue;
            const float p0[3] = {q[0], q[1] + 0.3f, q[2]}, up[3] = {q[0], q[1] + 5.3f, q[2]};
            const float a[3] = {q[0] - 2, p0[1], q[2]}, b[3] = {q[0] + 2, p0[1], q[2]}, c[3] = {q[0], p0[1], q[2] - 2}, d[3] = {q[0], p0[1], q[2] + 2};
            cc_line(&posts, a, b, 0xFFFFFFC0u); cc_line(&posts, c, d, 0xFFFFFFC0u); cc_line(&posts, p0, up, 0xFFFFFFC0u); resp_posts++;
        }
    if (C.tint == 3) SDL_Log("colview respawn: %d polygons green, %d red (no respawn), %d red (a surface that does not update it), %d respawn points%s, %d racing-line segments, %d polygon kinds",
                             resp_green, resp_red, resp_off, resp_posts, E.trk.respawn_points.empty() ? "" : " (own)", (int)g_resp_segs.size(), (int)g_col_src.size());
    C.fill.upload(fill); C.lines.upload(lines); C.warn.upload(warn); C.wline.upload(wline); C.sides.upload(sides); C.posts.upload(posts);
    SDL_Log("colview: %d polygons, %u broken, %u concave, thin pairs %u (%u pieces), fill %u tris, warn %u tris (thin %u), %u over 16 corners",
            (int)C.polys.size(), C.broken, C.concave, C.thin_pairs, C.thin_pieces, fill.n / 3, warn.n / 3, (warn.n - tw0) / 3, C.big);
    free(fill.v); free(lines.v); free(warn.v); free(wline.v); free(sides.v); free(posts.v);
    C.dirty = false;
}
// load the .wcol an export wrote (rev / ground_rev / path: the editor's state when that export started)
static bool read_tooldump(const std::string& file, std::vector<CcPoly>& out) {   // (tests) the F1 tool's SNC_TOOLDUMP
    std::string t; out.clear();
    if (!read_text(file, t)) return false;
    for (const std::string& ln : split(t, 10)) {
        CcPoly p{}; const char* c = ln.c_str(); int used = 0;
        if (sscanf(c, "%f %f %f %u %d%n", &p.n[0], &p.n[1], &p.n[2], &p.mat, &p.k, &used) != 5 || p.k < 1 || p.k > 16) continue;
        c += used;
        for (int j = 0; j < p.k; j++) for (int k = 0; k < 3; k++) { p.c[j][k] = strtof(c, (char**)&c); }
        out.push_back(p);
    }
    return !out.empty();
}
static bool col_load(const std::string& file, int rev, int ground_rev, const std::string& path) {
    std::string err;
    const bool dump = file.size() > 4 && file.compare(file.size() - 4, 4, ".txt") == 0;   // (tests: a tool dump)
    if (dump ? !read_tooldump(file, g_col.polys) : !read_wcol(file, g_col.polys, &g_col.big, &err)) { g_status = "Collision view: " + (dump ? "no dump " + file : err); g_col.loaded = false; return false; }
    g_col.loaded = true; g_col.rev = rev; g_col.ground_rev = ground_rev; g_col.path = path;
    {   std::string s; g_col_src.clear();                // (the Respawn tint: which surfaces update respawn)
        if (!dump && read_text(file + ".src", s) && s.size() == g_col.polys.size()) g_col_src = s; }
    col_build();
    return true;
}
static int g_col_rev0 = -1, g_col_grev0 = -1; static std::string g_col_path0;   // (the export running: the editor's state at its start)

// ---------------------------------------------------------------- the checks list's data (LEVEL_EDITOR_PLAN 4.15)
// The race's pieces as the exporter built them (trackbuild.level_verify, in budget.json; game space): the starting
// grid, the checkpoints in the race's order with their trigger boxes, the racing line's lap, the respawn boxes. And
// the test game's lap report (SNC_TESTREPORT: port/runtime/quickrace.c), for the state the test was built from.
struct VBox { V3 c, ax, ay, az; float ex = 0, ey = 0, ez = 0; };
struct VCp { std::string name; bool finish = false, has_box = false; VBox box; V3 at; };
struct Verify {
    bool loaded = false, has_grid = false, chain_closed = false;
    std::vector<V3> slots; V3 grid_at, grid_fwd;
    std::vector<VCp> cps; int in_chain = 0;
    std::vector<V3> lap; std::vector<std::pair<std::string, V3>> path_problems;
    std::vector<VBox> catches;
    int gen = 0;                                         // (a new report or test lap: the checks again)
};
static Verify g_verify;
static V3 jv3(const Json* a) { return a && a->kind == Json::Arr && a->a.size() >= 3 ? V3{(float)a->a[0].n, (float)a->a[1].n, (float)a->a[2].n} : V3{}; }
static VBox jbox(const Json& b) {
    VBox x; x.c = jv3(b.get("c")); x.ax = jv3(b.get("ax")); x.ay = jv3(b.get("ay")); x.az = jv3(b.get("az"));
    const V3 e = jv3(b.get("ext")); x.ex = e.x; x.ey = e.y; x.ez = e.z; return x;
}
static void verify_load(const Json* v) {
    Verify& V = g_verify; const int gen = V.gen + 1; V = Verify(); V.gen = gen;
    if (!v || v->kind != Json::Obj) { g_resp_nodes.clear(); g_resp_segs.clear(); if (g_col.loaded && g_col.tint == 3) g_col.dirty = true; return; }
    V.loaded = true;
    if (const Json* g = v->get("grid")) {
        V.has_grid = true; V.grid_at = jv3(g->get("at")); V.grid_fwd = jv3(g->get("forward"));
        if (const Json* sl = g->get("slots")) for (auto& p : sl->a) V.slots.push_back(jv3(&p));
    }
    if (const Json* c = v->get("checkpoints")) for (auto& p : c->a) {
        VCp k; k.name = p.str("name", ""); k.finish = p.boolean("finish", false); k.at = jv3(p.get("at"));
        const Json* b = p.get("box"); if (b && b->kind == Json::Obj) { k.has_box = true; k.box = jbox(*b); }
        V.cps.push_back(k);
    }
    V.in_chain = (int)v->num("in_chain", 0); V.chain_closed = v->boolean("chain_closed", false);
    if (const Json* l = v->get("lap")) for (auto& p : l->a) V.lap.push_back(jv3(&p));
    if (const Json* pp = v->get("path_problems")) for (auto& p : pp->a) V.path_problems.push_back({p.str("text", ""), jv3(p.get("at"))});
    if (const Json* c = v->get("catch")) for (auto& p : c->a) V.catches.push_back(jbox(p));
    g_resp_nodes.clear(); g_resp_segs.clear();
    if (const Json* rn = v->get("resp_nodes")) for (auto& p : rn->a) if (p.a.size() >= 4) g_resp_nodes.push_back({(float)p.a[0].n, (float)p.a[1].n, (float)p.a[2].n, (float)p.a[3].n});
    if (const Json* rs = v->get("resp_segs")) for (auto& p : rs->a) if (p.a.size() >= 7) {
        CcRSeg r; for (int k = 0; k < 3; k++) { r.a[k] = (float)p.a[k].n; r.b[k] = (float)p.a[3 + k].n; } r.node = (int)p.a[6].n;
        g_resp_segs.push_back(r);
    }
    if (g_col.loaded && g_col.tint == 3) g_col.dirty = true;   // (the tint again with this racing line)
}
struct TestLap { bool have = false; int rev = -1, ground_rev = -1; std::string path; int laps = 0; bool finished = false; double best = 0; };
static TestLap g_testlap;
static int g_test_rev0 = -1, g_test_grev0 = -1; static std::string g_test_path0;   // (the test game: the state it was built from)
static bool testlap_current() { return g_testlap.have && g_testlap.rev == E.rev && g_testlap.ground_rev == E.ground_rev && g_testlap.path == E.path; }
static bool testlap_read(const std::string& file, int rev, int ground_rev, const std::string& path) {
    std::string t; Json j;
    if (!read_text(file, t) || !json_parse(t, j, nullptr) || j.kind != Json::Obj) return false;
    const int laps = (int)j.num("laps", 0);
    if (laps < 1) return false;
    TestLap& L = g_testlap;
    if (L.have && L.rev == rev && L.ground_rev == ground_rev && L.path == path && L.laps == laps) return true;
    L.have = true; L.rev = rev; L.ground_rev = ground_rev; L.path = path; L.laps = laps;
    L.finished = j.num("finished", 0) != 0; L.best = j.num("best_lap", 0);
    g_verify.gen++;
    return true;
}

// ---------------------------------------------------------------- the budget meter (LEVEL_EDITOR_PLAN 4.15)
// trackbuild --budget: the level's files as the game loads them and the memory they take (a model measured in the
// port, trackbuild.level_budget), against the game's limits. Yellow at 80 %, red at 100 %.
struct Budget {
    bool loaded = false; int rev = -1, ground_rev = -1; std::string path;
    struct Item { const char* name; double use, lim; std::string tip; };
    std::vector<Item> items;
};
static Budget g_budget;
static bool budget_current() { return g_budget.loaded && g_budget.rev == E.rev && g_budget.ground_rev == E.ground_rev && g_budget.path == E.path; }
static bool budget_load(const std::string& file, int rev, int ground_rev, const std::string& path) {
    std::string t; Json j, empty;
    if (!read_text(file, t) || !json_parse(t, j, nullptr) || j.kind != Json::Obj) { g_budget.loaded = false; verify_load(nullptr); return false; }
    const Json* L = j.get("limits"); if (!L) L = &empty;
    auto mb = [](double b) { char x[32]; snprintf(x, sizeof x, "%.2f MB", b / 1048576.0); return std::string(x); };
    Budget& B = g_budget; B.items.clear();
    const double pu = j.num("physics_use", 0), pl = L->num("physics", 4194304), lu = j.num("level_use", 0), ll = L->num("level", 4194304);
    const double gu = j.num("graphics_use", 0), gl = L->num("graphics", 35365888), vi = j.num("vis_index", 0), vl = L->num("vis_index", 65536);
    const double pn = j.num("path_nodes", 0), ps = j.num("path_sections", 0), pt = L->num("path", 256);
    B.items.push_back({"Collision", pu, pl, "The game's Physics memory: about " + mb(pu) + " of " + mb(pl) + ".\n"
        "Mostly the collision (" + mb(j.num("wcol_bytes", 0)) + ", " + std::to_string((int)j.num("polygons", 0)) + " polygons): "
        "roads, walls, ground and solid objects.\nOver the limit the track never finishes loading."});
    B.items.push_back({"Objects", lu, ll, "The game's Level memory: about " + mb(lu) + " of " + mb(ll) + ".\n"
        "The track's objects and triggers (" + std::to_string((int)j.num("entities", 0)) + " entities)."});
    B.items.push_back({"Model", gu, gl, "The game's Graphics memory: about " + mb(gu) + " of " + mb(gl) + ".\n"
        "The track's model (" + mb(j.num("trm_bytes", 0)) + ") and textures (" + mb(j.num("tex_bytes", 0)) + "), with the karts' and the game's own.\n"
        "(Check and Test build a lighter model than Export: Export's is a little bigger.)"});
    B.items.push_back({"Visibility", vi, vl, "The visibility grid: " + std::to_string((int)vi) + " of " + std::to_string((int)vl) + " entries.\n"
        "Each part of the track lists the pieces seen from there: many pieces seen from far away fill it."});
    B.items.push_back({"Racing line", std::max(pn, ps), pt, "The racing line: " + std::to_string((int)pn) + " points and " + std::to_string((int)ps) +
        " sections of " + std::to_string((int)pt) + " each.\nLonger roads and more roads take more."});
    B.loaded = true; B.rev = rev; B.ground_rev = ground_rev; B.path = path;
    verify_load(j.get("verify"));                        // (the checks list: the race's pieces as built)
    return true;
}
static ImVec4 budget_color(double f) { return f >= 1.0 ? ImVec4(1, 0.35f, 0.3f, 1) : f >= 0.8 ? ImVec4(1, 0.8f, 0.25f, 1) : ImVec4(0.35f, 0.8f, 0.4f, 1); }

// ---------------------------------------------------------------- the checks list (LEVEL_EDITOR_PLAN 4.15)
// Every check on the track as exported (Check collision and budget, Test or Export): its pieces (g_verify), its
// collision (g_col) and the roads; the test lap from the test game. All pass: Export marks the pack "verified".
struct VCheck { const char* name; int state = 0; std::string text; std::vector<std::pair<std::string, V3>> places; };   // state 0 not checked, 1 passes, 2 fails
struct LapAt { float s = 0, d = 1e30f; V3 p, t{1, 0, 0}; };
static LapAt lap_at(const std::vector<V3>& L, const std::vector<float>& S, const V3& q) {   // the nearest point on the lap
    LapAt r; const int n = (int)L.size();
    for (int i = 0; i < n; i++) {
        const V3 &a = L[i], &b = L[(i + 1) % n];
        const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z, l2 = dx * dx + dy * dy + dz * dz;
        const float u = l2 > 0 ? std::clamp(((q.x - a.x) * dx + (q.y - a.y) * dy + (q.z - a.z) * dz) / l2, 0.0f, 1.0f) : 0;
        const V3 p{a.x + dx * u, a.y + dy * u, a.z + dz * u};
        const float d = std::sqrt((q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y) + (q.z - p.z) * (q.z - p.z));
        if (d < r.d) {
            const float l = std::hypot(dx, dz);
            r.d = d; r.p = p; r.s = S[i] + std::sqrt(l2) * u; r.t = l > 0 ? V3{dx / l, 0, dz / l} : V3{1, 0, 0};
        }
    }
    return r;
}
// the highest floor (facing up, not an invisible wall) of the collision under (x, z), between y - below and y + above
static bool floor_under(const V3& q, float below, float above, float* h) {
    bool hit = false;
    for (const CcPoly& p : g_col.polys) {
        if (p.n[1] < 0.6f || p.mat == CC_WALL_MAT) continue;
        bool in = false;
        for (int i = 0, j = p.k - 1; i < p.k; j = i++) {
            const float *a = p.c[i], *b = p.c[j];
            if ((a[2] > q.z) != (b[2] > q.z) && q.x < (b[0] - a[0]) * (q.z - a[2]) / (b[2] - a[2]) + a[0]) in = !in;
        }
        if (!in) continue;
        const float y = p.c[0][1] - (p.n[0] * (q.x - p.c[0][0]) + p.n[2] * (q.z - p.c[0][2])) / p.n[1];
        if (y >= q.y - below && y <= q.y + above && (!hit || y > *h)) { *h = y; hit = true; }
    }
    return hit;
}
static bool road_under(const V3& q, float tol) {         // a road, its verge or a room at about that height
    std::vector<Hit> hits; E.net.surface(q.x, q.z, 0, hits);
    for (auto& h : hits) if (std::fabs(h.h - q.y) < tol) return true;
    return false;
}
// a track whose race route is no road (the racing line through the finish line and checkpoints): racers drive on the
// ground, and the checks measure against it
static bool race_on_ground() { for (const RoadN& r : E.net.R) if (r.hidden) return true; return false; }
static bool ground_under(const V3& q, float tol) { float y; return g_ground.at(q.x, q.z, &y) && !g_ground.back_at(q.x, q.z) && std::fabs(y - q.y) < tol; }   // (backdrop: not driven on)
// how far the ground can be driven from (x, z) along (dx, dz): to where it ends or turns steeper than 1.5 (in steps
// of 2.5), 600 at most
static float ground_reach(float x, float z, float dx, float dz) {
    float y0; if (!g_ground.at(x, z, &y0) || g_ground.back_at(x, z)) return 0;
    const float STEP = 2.5f;
    for (float d = STEP; d <= 600.0f; d += STEP) {
        float y; if (!g_ground.at(x + dx * d, z + dz * d, &y) || g_ground.back_at(x + dx * d, z + dz * d) || std::fabs(y - y0) > STEP * 1.5f) return d - STEP;
        y0 = y;
    }
    return 600.0f;
}
// a ray (o + d t, 0.05 < t < *t) through a collision polygon: *t the nearer hit
static bool poly_hit(const CcPoly& p, const float* o, const float* d, float* t) {
    const float den = cc_dot(p.n, d);
    if (std::fabs(den) < 1e-4f) return false;
    float w[3]; cc_sub(p.c[0], o, w);
    const float tt = cc_dot(p.n, w) / den;
    if (tt <= 0.05f || tt >= *t) return false;
    const float h[3] = {o[0] + d[0] * tt, o[1] + d[1] * tt, o[2] + d[2] * tt};
    const float ax = std::fabs(p.n[0]), ay = std::fabs(p.n[1]), az = std::fabs(p.n[2]);
    const int drop = ax > ay ? (ax > az ? 0 : 2) : (ay > az ? 1 : 2), u = drop == 0 ? 1 : 0, v = drop == 2 ? 1 : 2;
    bool in = false;
    for (int i = 0, j = p.k - 1; i < p.k; j = i++) {
        const float *a = p.c[i], *b = p.c[j];
        if ((a[v] > h[v]) != (b[v] > h[v]) && h[u] < (b[u] - a[u]) * (h[v] - a[v]) / (b[v] - a[v]) + a[u]) in = !in;
    }
    if (in) *t = tt;
    return in;
}
static std::string place_xz(const V3& p) { char t[48]; snprintf(t, sizeof t, "%d, %d", (int)lroundf(p.x), (int)lroundf(p.z)); return t; }
static void add_place(VCheck& c, const V3& p) {          // (one per 40-unit cell, at most 12)
    for (auto& q : c.places) if ((int)floorf(q.second.x / 40) == (int)floorf(p.x / 40) && (int)floorf(q.second.z / 40) == (int)floorf(p.z / 40)) return;
    if (c.places.size() < 12) c.places.push_back({place_xz(p), p});
}
static std::vector<VCheck> verify_compute() {
    const Verify& V = g_verify;
    const bool have = budget_current() && V.loaded, col = have && col_current();
    std::vector<VCheck> out(8);
    out[0].name = "Start grid on the road, facing the race";
    out[1].name = "Checkpoints in the race's order";
    out[2].name = "Checkpoints across the whole road";
    out[3].name = "Racing line closed";
    out[4].name = "No collision problems where racers drive";
    out[5].name = "Walls face the road";
    out[6].name = "Catch plane under the track";
    out[7].name = "A test lap driven";
    if (race_on_ground()) {                               // (no road joined into a loop: the race runs over the ground)
        out[0].name = "Start grid on the track, facing the race";
        out[2].name = "Checkpoints across where racers can drive";
    }
    const char* NOT = "Not checked yet: Check collision and budget (Collision button, top), Test or Export checks it.";
    for (int k = 0; k < 7; k++) out[k].text = !budget_current() && g_budget.loaded ? "You changed the track since the last check: check again." : NOT;
    // the test lap: from the test game (a lap counts only past every checkpoint in order, the game's own rule)
    if (testlap_current()) {
        char t[200]; snprintf(t, sizeof t, "Driven in the test: %d lap%s%s", g_testlap.laps, g_testlap.laps == 1 ? "" : "s", g_testlap.finished ? " (the race finished)" : "");
        out[7].state = 1; out[7].text = t;
        if (g_testlap.best > 0 && g_testlap.best < 3600) { char b[48]; snprintf(b, sizeof b, ", best lap %.2f s.", g_testlap.best); out[7].text += b; } else out[7].text += ".";
    } else out[7].text = g_testlap.have ? "You changed the track since the test lap: Test (F5) and drive a lap again (past every checkpoint, over the finish line)."
                                        : "Test (F5) and drive one lap: past every checkpoint and over the finish line.";
    if (!have) return out;
    std::vector<float> S(V.lap.size() + 1, 0.0f);
    for (size_t i = 0; i < V.lap.size(); i++) {
        const V3 &a = V.lap[i], &b = V.lap[(i + 1) % V.lap.size()];
        S[i + 1] = S[i] + std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
    }
    const float LEN = S.back();
    const bool lap = V.lap.size() >= 3 && LEN > 0;
    // 3: the racing line: one loop from the start round back to it; every part on it
    {
        VCheck& c = out[3];
        if (!lap) { c.state = 2; c.text = "The racing line has no lap from the start back round to it: the AI and respawn need one."; }
        else if (!V.path_problems.empty()) { c.state = 2; c.text = V.path_problems[0].first; }
        else { c.state = 1; char t[120]; snprintf(t, sizeof t, "One loop, %d units round (the AI's line, and where racers who fall off come back).", (int)LEN); c.text = t; }
        for (auto& p : V.path_problems) add_place(c, p.second);
    }
    // 0: the starting grid: every slot over a floor of the collision and a road; facing the way the racing line goes
    {
        VCheck& c = out[0];
        if (!V.has_grid || V.slots.empty()) { c.state = 2; c.text = "No starting grid."; }
        else {
            int off = 0, nofloor = 0;
            const bool og = race_on_ground();              // (no road: the grid stands on the ground)
            for (auto& sl : V.slots) {
                float h; const bool fl = col_current() ? floor_under(sl, 8, 4, &h) : true;
                const bool on = road_under(sl, 8) || (og && ground_under(sl, 8));
                if (!fl) nofloor++;
                if (!on) off++;
                if (!fl || !on) add_place(c, sl);
            }
            float face = 1;
            if (lap) {
                const LapAt la = lap_at(V.lap, S, V.grid_at);
                const float fl = std::hypot(V.grid_fwd.x, V.grid_fwd.z);
                face = fl > 0 ? (V.grid_fwd.x * la.t.x + V.grid_fwd.z * la.t.z) / fl : 0;
            }
            char t[240];
            if (nofloor) { c.state = 2; snprintf(t, sizeof t, "%d of %d start places have no floor under them: racers would fall at the start.", nofloor, (int)V.slots.size()); }
            else if (off) { c.state = 2; snprintf(t, sizeof t, "%d of %d start places are off the %s.", off, (int)V.slots.size(), og ? "road and the ground" : "road"); }
            else if (face < 0.7f) { c.state = 2; add_place(c, V.grid_at); snprintf(t, sizeof t, "The grid faces %s the racing line: racers would start the wrong way.", face < -0.5f ? "against" : "across"); }
            else { c.state = 1; snprintf(t, sizeof t, "%d start places on the %s, facing the race.", (int)V.slots.size(), og ? "road or ground" : "road"); }
            c.text = t;
        }
    }
    // 1: the checkpoints: one chain from the first round to it again, one finish line (last), each with its trigger,
    // and along the racing line in that order
    {
        VCheck& c = out[1];
        int fin = 0, nobox = 0;
        for (auto& k : V.cps) { fin += k.finish; nobox += !k.has_box; }
        const int n = V.in_chain;
        char t[260];
        if (V.cps.empty()) { c.state = 2; snprintf(t, sizeof t, "No checkpoints: the race cannot count laps."); }
        else if (!V.chain_closed || n < (int)V.cps.size()) { c.state = 2; snprintf(t, sizeof t, "The checkpoints do not make one loop (%d of %d in the race's chain).", n, (int)V.cps.size()); }
        else if (fin != 1 || !V.cps[n - 1].finish) { c.state = 2; snprintf(t, sizeof t, fin == 1 ? "The finish line is not the last checkpoint of the lap." : "%d finish lines (there must be one).", fin); }
        else if (nobox) { c.state = 2; snprintf(t, sizeof t, "%d checkpoint%s no trigger: racers can never pass %s.", nobox, nobox == 1 ? " has" : "s have", nobox == 1 ? "it" : "them"); }
        else if (!lap) { c.state = 2; snprintf(t, sizeof t, "No racing line to check their order on."); }
        else {
            // their distance along the lap from the finish line: increasing, every one on the line
            const float s0 = lap_at(V.lap, S, V.cps[n - 1].box.c).s;
            float last = -1; int bad = 0, offl = 0;
            for (int i = 0; i < n - 1; i++) {
                const LapAt la = lap_at(V.lap, S, V.cps[i].box.c);
                const float d = std::fmod(la.s - s0 + 2 * LEN, LEN);
                if (la.d > std::max(V.cps[i].box.ex, 20.0f)) { offl++; add_place(c, V.cps[i].box.c); }
                if (d <= last) { bad++; add_place(c, V.cps[i].box.c); }
                last = d;
            }
            if (offl) { c.state = 2; snprintf(t, sizeof t, "%d checkpoint%s off the racing line: racers may never pass %s.", offl, offl == 1 ? " is" : "s are", offl == 1 ? "it" : "them"); }
            else if (bad) { c.state = 2; snprintf(t, sizeof t, "The checkpoints are out of order along the lap: racers who drive it would miss %d.", bad); }
            else { c.state = 1; snprintf(t, sizeof t, "%d checkpoints round the lap in order, the finish line last.", n); }
        }
        c.text = t;
    }
    // 2: each trigger box across the road and its verges (as wide as the road there), at the road's height, turned across it
    {
        VCheck& c = out[2];
        int narrow = 0, narrow_g = 0, narrow_fin = 0, high = 0, along = 0, nb = 0, on_g = 0;
        // (a track without a road: how wide the way is at a checkpoint, on the collision: its floors and walls by cell)
        const float RC = 16;
        std::unordered_map<long long, std::vector<int>> RW, RF;
        auto rkey = [](int x, int z) { return ((long long)x << 32) ^ (unsigned)z; };
        if (col && race_on_ground())
            for (int i = 0; i < (int)g_col.polys.size(); i++) {
                const CcPoly& p = g_col.polys[i];
                float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
                for (int j = 0; j < p.k; j++) { x0 = std::min(x0, p.c[j][0]); x1 = std::max(x1, p.c[j][0]); z0 = std::min(z0, p.c[j][2]); z1 = std::max(z1, p.c[j][2]); }
                auto& M = p.n[1] >= 0.6f && p.mat != CC_WALL_MAT ? RF : RW;
                for (int gx = (int)floorf(x0 / RC); gx <= (int)floorf(x1 / RC); gx++)
                    for (int gz = (int)floorf(z0 / RC); gz <= (int)floorf(z1 / RC); gz++) M[rkey(gx, gz)].push_back(i);
            }
        auto floor_at = [&](float x, float z, float ylo, float yhi, float* h) {   // the highest floor at (x, z) between ylo and yhi
            auto it = RF.find(rkey((int)floorf(x / RC), (int)floorf(z / RC)));
            if (it == RF.end()) return false;
            bool hit = false;
            for (int pi : it->second) {
                const CcPoly& p = g_col.polys[pi];
                bool in = false;
                for (int i = 0, j = p.k - 1; i < p.k; j = i++) {
                    const float *a = p.c[i], *b = p.c[j];
                    if ((a[2] > z) != (b[2] > z) && x < (b[0] - a[0]) * (z - a[2]) / (b[2] - a[2]) + a[0]) in = !in;
                }
                if (!in) continue;
                const float y = p.c[0][1] - (p.n[0] * (x - p.c[0][0]) + p.n[2] * (z - p.c[0][2])) / p.n[1];
                if (y >= ylo && y <= yhi && (!hit || y > *h)) { *h = y; hit = true; }
            }
            return hit;
        };
        // how far racers can drive from c0 along (dx, dz): to where the floor ends, steps more than 3.75 up or down in
        // 2.5, or a wall stands in the way (600 at most)
        auto way_reach = [&](const V3& c0, float dx, float dz) {
            float y0; if (!floor_at(c0.x, c0.z, c0.y - 30, c0.y + 8, &y0)) return 0.0f;
            const float STEP = 2.5f;
            for (float d = STEP; d <= 600.0f; d += STEP) {
                const float px = c0.x + dx * (d - STEP), pz = c0.z + dz * (d - STEP), x = c0.x + dx * d, z = c0.z + dz * d;
                float y; if (!floor_at(x, z, y0 - STEP * 1.5f, y0 + STEP * 1.5f, &y)) return d - STEP;
                const float o[3] = {px, y0 + 2.0f, pz}, dir[3] = {dx, 0, dz};
                const long long ka = rkey((int)floorf(px / RC), (int)floorf(pz / RC)), kb = rkey((int)floorf(x / RC), (int)floorf(z / RC));
                for (int q = 0; q < (ka == kb ? 1 : 2); q++) {
                    auto it = RW.find(q ? kb : ka); if (it == RW.end()) continue;
                    float t = STEP;
                    for (int pi : it->second) if (poly_hit(g_col.polys[pi], o, dir, &t)) return d - STEP;
                }
                y0 = y;
            }
            return 600.0f;
        };
        for (auto& k : V.cps) {
            if (!k.has_box || !lap) continue;
            nb++;
            const VBox& b = k.box; const LapAt la = lap_at(V.lap, S, b.c);
            const float al = std::hypot(b.ax.x, b.ax.z); if (al <= 0) continue;
            const V3 ax{b.ax.x / al, 0, b.ax.z / al};
            // the road's cross-section there (its verges' outer edges, where the walls stand), on the trigger's long axis
            float best = 1e30f, lo = 0, hi = 0; bool hid = false;
            for (const RoadN& r : E.net.R)
                for (int i = 0; i < r.n && i < (int)r.outer.size(); i++) {
                    const float d = std::hypot(std::hypot(r.c[i].x - la.p.x, r.c[i].z - la.p.z), r.c[i].y - la.p.y);
                    if (d >= best) continue;
                    best = d; hid = r.hidden;
                    const float a = (r.outer[i][0].x - b.c.x) * ax.x + (r.outer[i][0].z - b.c.z) * ax.z, e = (r.outer[i][1].x - b.c.x) * ax.x + (r.outer[i][1].z - b.c.z) * ax.z;
                    lo = std::min(a, e); hi = std::max(a, e);
                }
            if (hid) {                                     // no road there: the way's own width, along the trigger
                on_g++;
                if (col) { lo = -way_reach(b.c, -ax.x, -ax.z); hi = way_reach(b.c, ax.x, ax.z); }
                else { lo = -ground_reach(b.c.x, b.c.z, -ax.x, -ax.z); hi = ground_reach(b.c.x, b.c.z, ax.x, ax.z); }
            }
            const float o = 0;
            const float dy = (la.p.x - b.c.x) * b.ay.x + (la.p.y - b.c.y) * b.ay.y + (la.p.z - b.c.z) * b.ay.z;
            const float cross = std::fabs(b.az.x * la.t.x + b.az.z * la.t.z) / std::max(1e-6f, std::hypot(b.az.x, b.az.z));
            if (cross < 0.5f) { along++; add_place(c, b.c); }
            else if (o + lo < -b.ex - (hid ? 6 : 1) || o + hi > b.ex + (hid ? 6 : 1)) { narrow++; narrow_g += hid; narrow_fin += hid && k.finish; add_place(c, b.c); SDL_Log("verify: %s trigger %.1f..%.1f, %s %.1f..%.1f (at %.0f %.0f %.0f)", k.name.c_str(), -b.ex, b.ex, hid ? "way" : "road", o + lo, o + hi, la.p.x, la.p.y, la.p.z); }
            else if (std::fabs(dy) > b.ey) { high++; add_place(c, b.c); }
            else if (hid) SDL_Log("verify: %s trigger %.1f..%.1f, way %.1f..%.1f: wide enough", k.name.c_str(), -b.ex, b.ex, o + lo, o + hi);
        }
        char t[420];
        if (!nb) { c.state = 2; snprintf(t, sizeof t, "No checkpoint triggers to check."); }
        else if (along) { c.state = 2; snprintf(t, sizeof t, "%d checkpoint trigger%s along the %s, not across it.%s", along, along == 1 ? " lies" : "s lie", race_on_ground() ? "racing line" : "road",
                                                !race_on_ground() ? "" : along == 1 ? " Turn it (Rotation), or lead the racing line across it: draw the racing line by hand (AI tool), or place more checkpoints."
                                                                                    : " Turn them (Rotation), or lead the racing line across them: draw the racing line by hand (AI tool), or place more checkpoints."); }
        else if (narrow) { c.state = 2; snprintf(t, sizeof t, "%d checkpoint trigger%s narrower than the %s there: racers can drive round %s and the lap does not count.%s%s", narrow, narrow == 1 ? " is" : "s are",
                                                 narrow_g == narrow ? "way" : narrow_g ? "road or way" : "road", narrow == 1 ? "it" : "them",
                                                 !narrow_g ? "" : narrow == 1 ? " Make it wider (its Width), or the way there narrower." : " Make them wider (Width), or the way there narrower.",
                                                 narrow_fin ? " The finish line is 90 wide and cannot be made wider: keep the way there within 100." : ""); }
        else if (high) { c.state = 2; snprintf(t, sizeof t, "%d checkpoint trigger%s above or below the %s: racers pass under or over %s.", high, high == 1 ? " is" : "s are", race_on_ground() ? "racing line" : "road", high == 1 ? "it" : "them"); }
        else { c.state = 1; snprintf(t, sizeof t, on_g == nb ? "Every checkpoint's trigger reaches across the way there." : "Every checkpoint's trigger reaches across the road and its verges."); }
        c.text = t;
    }
    // 4: the collision's problems on floors (no collision, holes) and thin walls
    if (col) {
        VCheck& c = out[4];
        for (auto& p : g_col.floor_bad) add_place(c, p);
        for (auto& p : g_col.thin_at) add_place(c, p);
        char t[240];
        if (!g_col.floor_bad.empty() || g_col.thin_pairs) {
            c.state = 2;
            snprintf(t, sizeof t, "%d floor polygon%s with no collision or a hole, %u thin wall%s (Collision button, top: the stripes).",
                     (int)g_col.floor_bad.size(), g_col.floor_bad.size() == 1 ? "" : "s", g_col.thin_pairs, g_col.thin_pairs == 1 ? "" : "s");
        } else snprintf(t, sizeof t, "Every floor is solid and no walls are back to back."), c.state = 1;
        c.text = t;
    } else if (have) out[4].text = "Not checked yet: Check collision and budget (Collision button, top).";
    // 5: from the racing line, every 6 units, to each side: the first wall met faces back at the racer
    if (col && lap) {
        VCheck& c = out[5];
        const float CELL = 16;
        std::unordered_map<long long, std::vector<int>> G;
        auto key = [](int x, int z) { return ((long long)x << 32) ^ (unsigned)z; };
        for (int i = 0; i < (int)g_col.polys.size(); i++) {
            const CcPoly& p = g_col.polys[i];
            if (std::fabs(p.n[1]) >= 0.5f) continue;
            float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
            for (int j = 0; j < p.k; j++) { x0 = std::min(x0, p.c[j][0]); x1 = std::max(x1, p.c[j][0]); z0 = std::min(z0, p.c[j][2]); z1 = std::max(z1, p.c[j][2]); }
            for (int gx = (int)floorf(x0 / CELL); gx <= (int)floorf(x1 / CELL); gx++)
                for (int gz = (int)floorf(z0 / CELL); gz <= (int)floorf(z1 / CELL); gz++) G[key(gx, gz)].push_back(i);
        }
        // (each look starts on the floor racers ride there: the racing line keeps to the road, but over a piece on it
        //  (a bump, a ramp, a bridge along it) they ride its deck. Followed along the lap: the highest floor at most
        //  4 over where the last step's rise leads, never under the line; a deck high over the road (a bridge across
        //  it: 8 or more) stays over them. Until 2026-12-05 the looks started under such decks and met the backs of
        //  their outer walls.)
        std::unordered_map<long long, std::vector<int>> F;
        for (int i = 0; i < (int)g_col.polys.size(); i++) {
            const CcPoly& p = g_col.polys[i];
            if (p.n[1] < 0.5f) continue;
            float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
            for (int j = 0; j < p.k; j++) { x0 = std::min(x0, p.c[j][0]); x1 = std::max(x1, p.c[j][0]); z0 = std::min(z0, p.c[j][2]); z1 = std::max(z1, p.c[j][2]); }
            for (int gx = (int)floorf(x0 / CELL); gx <= (int)floorf(x1 / CELL); gx++)
                for (int gz = (int)floorf(z0 / CELL); gz <= (int)floorf(z1 / CELL); gz++) F[key(gx, gz)].push_back(i);
        }
        float surf = 0, rise = 0; bool first = true;
        std::vector<int> stamp(g_col.polys.size(), -1); int ray = 0, rays = 0, back = 0;
        for (float s = 0; s < LEN; s += 6) {
            int i = (int)(std::upper_bound(S.begin(), S.end(), s) - S.begin()) - 1; i = std::clamp(i, 0, (int)V.lap.size() - 1);
            const V3 &a = V.lap[i], &b = V.lap[(i + 1) % V.lap.size()];
            const float seg = S[i + 1] - S[i], u = seg > 0 ? (s - S[i]) / seg : 0, tl = std::hypot(b.x - a.x, b.z - a.z);
            if (tl <= 0) continue;
            const float lx = a.x + (b.x - a.x) * u, ly = a.y + (b.y - a.y) * u, lz = a.z + (b.z - a.z) * u;
            float fy = ly;
            {
                const float top = (first ? ly : surf + rise) + 4, down[3] = {0, -1, 0}, from[3] = {lx, top, lz};
                float t = 80; int hit = -1;
                auto it = F.find(key((int)floorf(lx / CELL), (int)floorf(lz / CELL)));
                if (it != F.end()) for (int pi : it->second) if (poly_hit(g_col.polys[pi], from, down, &t)) hit = pi;
                if (hit >= 0) fy = std::max(ly, top - t);
            }
            rise = first ? 0 : std::clamp(fy - surf, -6.0f, 6.0f); surf = fy; first = false;
            const float o[3] = {lx, fy + 1.5f, lz};
            for (int side = -1; side <= 1; side += 2) {
                const float d[3] = {-(b.z - a.z) / tl * side, 0, (b.x - a.x) / tl * side};
                float t = 70; int hit = -1; ray++; rays++;
                for (float m = 0; m <= 70; m += 4) {
                    const long long kk = key((int)floorf((o[0] + d[0] * m) / CELL), (int)floorf((o[2] + d[2] * m) / CELL));
                    auto it = G.find(kk); if (it == G.end()) continue;
                    for (int pi : it->second) { if (stamp[pi] == ray) continue; stamp[pi] = ray; if (poly_hit(g_col.polys[pi], o, d, &t)) hit = pi; }
                }
                if (hit >= 0 && cc_dot(g_col.polys[hit].n, d) > 0) {
                    back++; add_place(c, V3{o[0] + d[0] * t, o[1] - 1.5f, o[2] + d[2] * t});
                    SDL_Log("verify: the back of wall %d (normal %.2f %.2f %.2f) at %.1f %.1f %.1f, seen from the racing line at %.1f %.1f %.1f", hit,
                            g_col.polys[hit].n[0], g_col.polys[hit].n[1], g_col.polys[hit].n[2], o[0] + d[0] * t, o[1], o[2] + d[2] * t, o[0], o[1] - 1.5f, o[2]);
                }
            }
        }
        char t[240];
        if (back) { c.state = 2; snprintf(t, sizeof t, "%d look%s from the racing line meet the back of a wall: racers hitting it go through or get stuck (Collision button, top: the arrows).", back, back == 1 ? "" : "s"); }
        else { c.state = 1; snprintf(t, sizeof t, "Every wall seen from the racing line faces it (%d looks).", rays); }
        c.text = t;
    } else if (have) out[5].text = lap ? "Not checked yet: Check collision and budget (Collision button, top)." : "No racing line to look from.";
    // 6: a respawn box (the catch plane's trigger) under the whole lap, below its lowest point
    if (lap) {
        VCheck& c = out[6];
        float y0 = 1e30f, x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
        for (auto& p : V.lap) { y0 = std::min(y0, p.y); x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); z0 = std::min(z0, p.z); z1 = std::max(z1, p.z); }
        bool ok = false;
        for (auto& b : V.catches) {
            const float top = b.c.y + b.ey * std::fabs(b.ay.y);
            if (top > y0 - 1) continue;
            bool all = true;
            for (float x : {x0 - 40, x1 + 40}) for (float z : {z0 - 40, z1 + 40}) {
                const float lx = (x - b.c.x) * b.ax.x + (z - b.c.z) * b.ax.z, lz = (x - b.c.x) * b.az.x + (z - b.c.z) * b.az.z;
                if (std::fabs(lx) > b.ex || std::fabs(lz) > b.ez) all = false;
            }
            if (all) { ok = true; break; }
        }
        c.state = ok ? 1 : 2;
        c.text = ok ? "A respawn box lies under the whole track: racers who fall off come back."
                    : "No respawn box under the whole track: racers who fall off may fall for ever.";
    }
    return out;
}
static std::vector<VCheck> g_vchecks; static long long g_vkey = -1;
static const std::vector<VCheck>& verify_checks() {      // (again when a report, the collision, a test lap or the track changed)
    const long long k = ((long long)g_verify.gen << 40) ^ ((long long)E.rev << 20) ^ ((long long)E.ground_rev << 8) ^ (long long)E.net_rev
                      ^ ((long long)(col_current() ? 1 : 0) << 62) ^ ((long long)g_col.polys.size() << 30) ^ ((long long)std::hash<std::string>()(E.path) & 0xFF);
    if (k != g_vkey || g_vchecks.empty()) {
        g_vkey = k; g_vchecks = verify_compute();
        for (auto& c : g_vchecks) SDL_Log("verify: %s %s: %s (%d places)", c.state == 1 ? "pass" : c.state == 2 ? "FAIL" : "----", c.name, c.text.c_str(), (int)c.places.size());
    }
    return g_vchecks;
}
// Export: a pack whose every check passes says so in its track.json ("verified": true)
static bool mark_verified(const std::string& pack) {
    std::string t; const std::string f = pack + "/track.json";
    if (!read_text(f, t) || t.empty() || t[0] != '{' || t.find("\"verified\"") != std::string::npos) return false;
    t.insert(1, "\n \"verified\": true,");
    FILE* o = fopen(f.c_str(), "wb"); if (!o) return false;
    fwrite(t.data(), 1, t.size(), o); fclose(o);
    return true;
}

// export (full) into <folder>/<id>, or the Test's quick export into test_mods/<id>
static std::string g_build_out; static bool g_build_is_test = false;
static std::string g_test_key, g_test_key_pending;      // (the last Test's project as built: the same again -> straight into the game)
static bool g_placing_spawn = false;                     // (the next click in the 3D view puts the Test's start flag there)
static int g_placing_target = -1;                        // (the next click in the 3D view puts this launch pad's landing spot there)
static int g_placing_land = 0;                           //   ... which: 0 its own, -1 a new one, i + 1 lands[i]
static int g_land_drag = 0;                              // the landing spot being dragged: 0 its own, i + 1 lands[i]
static void start_game();
static void start_export(const std::string& folder, bool test) {
    if (g_build_job.running()) return;
    std::string ver, prob = port_problem(g_port, &ver);
    if (!prob.empty()) { g_status = "Get game assets first: the exporter builds from your PC port's game files. " + prob; return; }
    if (E.has_errors()) { g_status = "The track has problems to fix first (hover the Test button to see them)."; return; }
    std::string proj = g_exe_dir + "test_project.json";
    Track full = E.trk;                                  // (model files: full paths, the project is written elsewhere)
    for (Obj& o : full.objects) if (o.type == "model" || (o.type == "mover" && !o.file.empty())) o.file = model_full(o.file, E.path);
    for (Obj& o : full.objects) if (o.type == "sign" && !o.picture.empty()) o.picture = model_full(o.picture, E.path);
    if (!full.menu_image.empty()) full.menu_image = model_full(full.menu_image, E.path);
    full.spawn_test = test;
    const std::string pj = track_to_json(full);
    if (test && !g_col.checking && pj + g_port == g_test_key && dir_exists(folder + "/" + pack_folder_name())) { start_game(); return; }   // (nothing changed)
    g_test_key_pending = test && !g_col.checking ? pj + g_port : "";
    if (!test) g_test_key.clear();
    if (!write_text(proj, pj)) { g_status = "Could not write " + proj; return; }
    g_build_out = folder + "/" + pack_folder_name();
    if (test) {                                          // only this track in the test folder
        SDL_CreateDirectory(folder.c_str());
        std::vector<std::string> names;
        SDL_EnumerateDirectory(folder.c_str(), [](void* u, const char*, const char* f) -> SDL_EnumerationResult {
            ((std::vector<std::string>*)u)->push_back(f); return SDL_ENUM_CONTINUE; }, &names);
        for (auto& n : names) if (n != ".cache" && n != pack_folder_name() && dir_exists(folder + "/" + n)) remove_tree(folder + "/" + n);
    }
    auto args = python_tool("../tools/trackbuild.py", "snc_trackbuild.exe");
    args.push_back(proj); args.push_back(g_port + "/game"); args.push_back(g_build_out);
    if (test) args.push_back("--fast");
    remove((g_exe_dir + g_col.file).c_str());            // (the collision view: the .wcol as built, read when it is done)
    args.push_back("--colcheck"); args.push_back(g_exe_dir + g_col.file);
    remove((g_exe_dir + "budget.json").c_str());          // (the budget meter: read when it is done)
    args.push_back("--budget"); args.push_back(g_exe_dir + "budget.json");
    g_col_rev0 = E.rev; g_col_grev0 = E.ground_rev; g_col_path0 = E.path;
    g_build_is_test = test;
    g_status = g_build_job.start(args, g_exe_dir + "export_log.txt") ? (g_col.checking ? "Building the track's collision ..." : test ? "Building the track for the test ..." : "Exporting to " + g_build_out + " ...")
                                                                      : "Could not start the exporter (" + args[0] + ").";
    if (!g_build_job.running()) g_col.checking = false;
}
// Check collision: the quick export into check_mods/ (not the Test's folder), no game; the collision view reads it
static void start_check() {
    if (g_build_job.running()) return;
    g_col.checking = true;
    start_export(g_exe_dir + "check_mods", true);
    if (!g_build_job.running()) g_col.checking = false;
}
static bool g_test_warned = false;                       // (the test game's log read: it could not load the track)
static void start_game() {
    std::string exe, dol;
    if (!port_exe(&exe, &dol)) { g_status = "No ShrekSnC.exe in " + g_port; return; }
    if (g_game_job.running()) g_game_job.kill();         // (only ever the test this editor started)
    SDL_Environment* env = SDL_CreateEnvironment(true);
    std::string mods = g_exe_dir + "test_mods", qr = level_name(E.trk) + (E.trk.test_mode ? ",tt" : ",race") + ",char=" + std::to_string(E.trk.test_char);
    SDL_SetEnvironmentVariable(env, "SNC_GFX", "window", true);
    extern bool g_test_headless;
    if (g_test_headless) {                               // (tests: --test with --shot) no window; frames into test_frames/
        SDL_SetEnvironmentVariable(env, "SNC_GFX", "1", true);
        SDL_SetEnvironmentVariable(env, "SNC_STOPAFTER", "2400", false);   // (a test may ask for longer: its own SNC_STOPAFTER)
        SDL_SetEnvironmentVariable(env, "SNC_DUMP", "600", true);
        SDL_SetEnvironmentVariable(env, "SNC_HOSTINPUT", "0", true);
        SDL_SetEnvironmentVariable(env, "SNC_QRLOG", "1", true);
        SDL_SetEnvironmentVariable(env, "SNC_KEEP_STDERR", "1", true);
        SDL_CreateDirectory((g_exe_dir + "test_frames").c_str());
        SDL_SetEnvironmentVariable(env, "SNC_DUMPDIR", (g_exe_dir + "test_frames").c_str(), true);
    }
    SDL_SetEnvironmentVariable(env, "SNC_MODS", mods.c_str(), true);
    SDL_SetEnvironmentVariable(env, "SNC_QUICKRACE", qr.c_str(), true);
    SDL_SetEnvironmentVariable(env, "SNC_FASTSTART", "1", true);   // (no waits while it loads, the intro skipped: quickrace.c)
    SDL_SetEnvironmentVariable(env, "SNC_MEMCARD", "none", true);
    SDL_SetEnvironmentVariable(env, "SNC_WINDOW_TITLE", ("SnC Test - " + E.trk.name).c_str(), true);
    remove((g_exe_dir + "test_report.json").c_str());   // (the checks list's test lap: the game writes it at each lap)
    g_test_warned = false;
    SDL_SetEnvironmentVariable(env, "SNC_TESTREPORT", (g_exe_dir + "test_report.json").c_str(), true);
    g_test_rev0 = g_col_rev0; g_test_grev0 = g_col_grev0; g_test_path0 = g_col_path0;
    bool ok = g_game_job.start({exe, dol, "boot", "100000000000000"}, g_exe_dir + "test_game_log.txt", g_port, env);
    SDL_DestroyEnvironment(env);
    g_status = ok ? "Test started: the game opens in its own window, straight into the race (the pad works there)." : "Could not start " + exe;
}
static void poll_build() {
    int code = 0;
    if (g_build_job.done(&code)) {
        const bool check = g_col.checking; g_col.checking = false;
        if (code != 0) { g_status = "Export failed: " + g_build_job.last_lines(1); g_test_key.clear(); return; }
        if (!g_test_key_pending.empty()) { g_test_key = g_test_key_pending; g_test_key_pending.clear(); }
        bool col = col_load(g_exe_dir + g_col.file, g_col_rev0, g_col_grev0, g_col_path0);
        budget_load(g_exe_dir + "budget.json", g_col_rev0, g_col_grev0, g_col_path0);
        if (check) {
            if (!col) return;
            char t[200]; snprintf(t, sizeof t, "Collision checked: %d polygons, %u with no collision, %u with holes, %u thin wall%s.", (int)g_col.polys.size(),
                                  g_col.broken, g_col.concave, g_col.thin_pairs, g_col.thin_pairs == 1 ? "" : "s");
            g_status = t; g_col.show = true;
        }
        else if (g_build_is_test) start_game();
        else {
            const std::vector<VCheck>& vc = verify_checks();
            int npass = 0; for (auto& c : vc) npass += c.state == 1;
            const bool ver = npass == (int)vc.size() && mark_verified(g_build_out);
            g_status = "Exported to " + g_build_out + (ver ? " (verified: every check passes)" : " (not verified: " + std::to_string((int)vc.size() - npass) +
                       " of " + std::to_string((int)vc.size()) + " checks not passed yet)") + " - put that folder into your PC port's mods folder.";
        }
    }
    static int lap_poll = 0;                             // (the test game's lap report: twice a second while it runs)
    if (g_game_job.running() && ++lap_poll % 30 == 0) {
        testlap_read(g_exe_dir + "test_report.json", g_test_rev0, g_test_grev0, g_test_path0);
        std::string lg;                                  // the game started without the track: say why (its log)
        if (!g_test_warned && read_text(g_exe_dir + "test_game_log.txt", lg) && (lg.find("the pack builder failed") != std::string::npos || lg.find("qr: no level") != std::string::npos)) {
            g_test_warned = true;
            std::string why;
            const size_t h = lg.find("has problems:");
            if (h != std::string::npos) { size_t a = lg.find('\n', h); if (a != std::string::npos) { size_t b = lg.find('\n', a + 1); why = lg.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1); } }
            while (!why.empty() && (why[0] == ' ' || why[0] == '\t')) why.erase(0, 1);
            while (!why.empty() && (why.back() == '\r' || why.back() == ' ')) why.pop_back();
            g_status = "The game could not load the track: the PC port in " + g_port + " is older than this editor" + (why.empty() ? "" : " (" + why + ")") +
                       ". Make the player build again with the ISO patcher, or pick the development folder as the game folder (Game assets).";
        }
    }
    if (g_game_job.done(&code)) { g_status = "The test game was closed."; testlap_read(g_exe_dir + "test_report.json", g_test_rev0, g_test_grev0, g_test_path0); }
}

// ---------------------------------------------------------------- road geometry for the view (as the exporter builds it)
// Real models: the roads' looks (themes.json) textured as trackbuild.apply_looks makes them, from the asset cache
static std::map<std::string, std::vector<MVtx>> g_road_tex;
static std::vector<V3> g_road_plain;                     // the roads' plain (untextured, solid) triangles as drawn (the Collision tint)
static const Theme* theme_of(const std::string& key) { for (auto& t : g_themes) if (t.key == key) return &t; return nullptr; }
static std::string look_png(const std::string& v) {      // "<level>:<name>" -> the cached png; the generated tt_* -> "gen:<name>"
    size_t c = v.find(':');
    if (c == std::string::npos) return v.rfind("tt_", 0) == 0 ? "gen:" + v : "";
    std::string pth = g_cache + "/tex/" + v.substr(0, c) + "/" + v.substr(c + 1) + ".png";
    return file_exists(pth) ? pth : "";
}
static void quad_uv(std::vector<MVtx>& v, const V3& a, const V3& b, const V3& c, const V3& d, const float uv[4][2], float su, float sv) {
    const V3* p[4] = {&a, &b, &c, &d}; MVtx q[4];
    for (int i = 0; i < 4; i++) q[i] = MVtx{{p[i]->x, p[i]->y, p[i]->z}, {uv[i][0] * su, uv[i][1] * sv}, {200, 200, 200, 255}};
    v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]);
}
// the generated circuit textures (devtools/testtrack.textures, the default Suburbs look: tt_road grey with white edges
// and a dashed middle line, tt_grass green, tt_wall red and white with grey bands), made here as the exporter makes
// them (the same pattern; the noise its own)
static GLuint gen_texture(const std::string& name) {
    const int W = 128, H = 128;
    std::vector<uint8_t> px(W * H * 4);
    uint32_t rs = 7;
    auto rnd = [&](int lo, int hi) { rs = rs * 1664525u + 1013904223u; return lo + (int)((rs >> 8) % (uint32_t)(hi - lo + 1)); };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int r, g, b;
            if (name == "tt_road") {
                const int n = 70 + rnd(-10, 10); r = g = n; b = n + 4;
                if ((std::abs(x - 64) < 2 && (y / 16) % 2 == 0) || x < 4 || x > 123) { r = g = 235; b = 230; }
            } else if (name == "tt_grass") {
                const int n = rnd(-18, 18); r = 60 + n / 2; g = 140 + n; b = 50 + n / 2;
            } else if (name == "tt_wall") {
                const bool red = (x / 32) % 2 == 0;
                r = red ? 200 : 235; g = b = red ? 40 : 235;
                if (y < 6 || y > 121) r = g = b = 90;
            } else return 0;
            uint8_t* p = &px[(y * W + x) * 4]; p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = 255;
        }
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    G.GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return t;
}
struct CacheTex { std::string level, name; };           // (the texture picker's list)
static const std::vector<CacheTex>& cache_textures() {
    static std::vector<CacheTex> out; static std::string for_cache = "\x01";
    if (for_cache == g_cache) return out;
    for_cache = g_cache; out.clear();
    std::error_code ec;
    for (auto& d : std::filesystem::directory_iterator(std::filesystem::u8path(g_cache + "/tex"), ec)) {
        if (!d.is_directory()) continue;
        for (auto& f : std::filesystem::directory_iterator(d.path(), ec))
            if (f.path().extension() == ".png") out.push_back({d.path().filename().u8string(), f.path().stem().u8string()});
    }
    std::sort(out.begin(), out.end(), [](const CacheTex& a, const CacheTex& b) { return a.level != b.level ? a.level < b.level : a.name < b.name; });
    return out;
}
static GLuint tex_of(const std::string& png);
// a button that shows texture `val` ("<level>:<name>"; empty: `dflt`, the look's) and opens a picker of every game
// texture (a level, a search, pictures); returns true when it changed
static bool texture_picker(const char* id, std::string& val, const char* dflt) {
    static char search[64] = ""; static std::string level;
    bool changed = false;
    ImGui::PushID(id);
    const ImGuiID me = ImGui::GetID("drop");            // (the eye dropper: a clicked surface's texture comes back here)
    if (g_drop_for == me) {
        g_drop_for = 0;
        if (ImGui::GetFrameCount() - g_drop_frame < 5 && !g_drop_val.empty() && g_drop_val != val) { val = g_drop_val; changed = true; }
    }
    const std::string png = val.empty() ? "" : look_png(val);
    const GLuint t0 = png.empty() ? 0 : tex_of(png);
    if (t0) { ImGui::Image((ImTextureID)(intptr_t)t0, ImVec2(26, 26)); ImGui::SameLine(); }
    const std::string lab = val.empty() ? std::string(dflt) : val.substr(val.find(':') + 1);
    if (ImGui::Button((lab + "##b").c_str(), ImVec2(val.empty() ? -1 : -34, 26))) ImGui::OpenPopup("pick");
    if (!val.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(-1, 26))) { val.clear(); changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to its look's texture");
    }
    if (g_drop_id == me) ImGui::TextColored(ImVec4(1, 0.85f, 0.3f, 1), "Eye dropper: click in the view (Esc: stop)");
    if (ImGui::BeginPopup("pick")) {
        const auto& all = cache_textures();
        std::vector<std::string> levels;
        for (auto& c : all) if (levels.empty() || levels.back() != c.level) levels.push_back(c.level);
        if (level.empty() || std::find(levels.begin(), levels.end(), level) == levels.end()) level = val.empty() ? (levels.empty() ? "" : levels[0]) : val.substr(0, val.find(':'));
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("##lv", level.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (auto& l : levels) if (ImGui::Selectable(l.c_str(), l == level)) level = l;
            ImGui::EndCombo();
        }
        ImGui::SameLine(); ImGui::SetNextItemWidth(200); ImGui::InputTextWithHint("##s", "Search (all tracks)...", search, sizeof search);
        ImGui::SameLine();                              // the eye dropper (user 2026-12-08): the texture of what is clicked next in the view
        if (ImGui::Button("Eye dropper", ImVec2(-1, 0))) {
            g_drop_id = me; g_drop_for = 0; ImGui::CloseCurrentPopup();
            g_status = "Eye dropper: click a road, the ground or a model in the view to copy its texture (Esc: stop).";
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy the texture of what you click next in the view\n(a road, the ground, a path, a model ...). Esc: stop.");
        std::string q = search; std::transform(q.begin(), q.end(), q.begin(), ::tolower);
        ImGui::BeginChild("g", ImVec2(560, 420), ImGuiChildFlags_Borders);
        const float TS = 80; int k = 0;
        for (auto& c : all) {
            if (q.empty() ? c.level != level : [&] { std::string n = c.name; std::transform(n.begin(), n.end(), n.begin(), ::tolower); return n.find(q) == std::string::npos; }()) continue;
            if (k % 6) ImGui::SameLine();
            k++;
            const std::string key = c.level + ":" + c.name;
            ImGui::PushID(key.c_str());
            const GLuint t = ImGui::IsRectVisible(ImVec2(TS, TS)) ? tex_of(g_cache + "/tex/" + c.level + "/" + c.name + ".png") : 0;
            if (key == val) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.75f, 1));
            if (ImGui::ImageButton("t", (ImTextureID)(intptr_t)t, ImVec2(TS, TS))) { val = key; changed = true; ImGui::CloseCurrentPopup(); }
            if (key == val) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", c.name.c_str(), c.level.c_str());
            ImGui::PopID();
        }
        if (!k) ImGui::TextDisabled(all.empty() ? "No game textures yet: File > Game assets." : "Nothing found.");
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}
// a texture's size: width and length (times the texture's own), chained into one value or not (UX 13: "Add texture length and
// width to everything that has the option to change the texture. Chain option should be included as well"); true: changed
static bool tex_size_edit(const char* label, float* sz, bool* link, float lo = 0.05f, float hi = 20.0f, bool units = false) {
    bool ch = false;
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    const float cb = ImGui::GetFrameHeight(), sp = ImGui::GetStyle().ItemSpacing.x;
    const float fw = std::max(40.0f, (ImGui::GetContentRegionAvail().x - cb - 2 * sp) / 2);
    ImGui::SetNextItemWidth(fw);
    const float sp2 = units ? 0.1f : 0.01f;
    const bool cw = ImGui::DragFloat("##tw", &sz[0], sp2, lo, hi, units ? "Width %.1f" : "Width %.2f x");
    if (ImGui::IsItemActivated()) E.snapshot();
    ImGui::SameLine();
    if (chain_button("##chain", *link)) { E.snapshot(); *link = !*link; if (*link) sz[1] = sz[0]; ch = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(*link ? "Chained: width and length are one value. Click to set them apart." : "Chain width and length into one value.");
    ImGui::SameLine(); ImGui::SetNextItemWidth(fw);
    const bool cl = ImGui::DragFloat("##tl", &sz[1], sp2, lo, hi, units ? "Length %.1f" : "Length %.2f x");
    if (ImGui::IsItemActivated()) E.snapshot();
    if (cw || cl) {
        sz[0] = std::clamp(sz[0], lo, hi); sz[1] = std::clamp(sz[1], lo, hi);
        if (*link) { const float v = cw ? sz[0] : sz[1]; sz[0] = sz[1] = v; }
        ch = true;
    }
    ImGui::PopID();
    if (ch) { E.geo_dirty = true; E.dirty = true; E.changed(); }
    return ch;
}
// a zone's name in the lists: what it does, its look
static std::string zone_label(int k) {
    const Zone& z = E.trk.zones[k];
    std::string s = (z.act ? "Water " : z.show == 2 ? "Lava " : "Respawn zone ") + std::to_string(k + 1);
    if (z.act && z.show == 2) s += " (lava look)";
    if (!z.act && z.show == 1) s += " (water look)";
    if (z.show == 3) s += " (texture)";
    if (z.act && z.show == 0) s += " (not seen)";
    if (z.kind == 2 && z.fill) s += "  (level)"; else if (z.kind == 2 && z.deep) s += "  (deep)";
    return s;
}
// a custom pit's outline drawn: its corners (3 or more) become its shape
static void pit_draw_done() {
    g_pit_draw = false;
    if (E.haz < 0 || E.haz >= (int)E.trk.hazards.size() || g_pit_pts.size() < 3) { g_pit_pts.clear(); g_status = "A shape needs 3 corners or more: the pit keeps its own."; return; }
    E.snapshot(); Hazard& h = E.trk.hazards[E.haz];
    float cx = 0, cz = 0; for (auto& p : g_pit_pts) { cx += p[0]; cz += p[1]; } cx /= g_pit_pts.size(); cz /= g_pit_pts.size();
    h.x = cx; h.z = cz; h.shape = 2; pit_outline_from(h, g_pit_pts); pit_sync(h);
    g_pit_pts.clear(); E.changed();
    g_status = "The pit has its new shape (" + std::to_string(h.outline.size()) + " corners). Drag its corners to change it.";
}
static GLuint tex_of(const std::string& png) {
    if (png.empty()) return 0;
    auto it = g_texcache.find(png);
    if (it == g_texcache.end())
        it = g_texcache.emplace(png, png.rfind("gen:", 0) == 0 ? gen_texture(png.substr(4)) : file_exists(png) ? load_png(png) : 0).first;
    return it->second;
}
// the Ground tool's paint textures: every theme's road, verge and ground (and the trail dirt), once each
struct PaintTex { std::string tex, label; bool road; };
static const std::vector<PaintTex>& paint_textures() {
    static std::vector<PaintTex> out; static size_t themes_n = (size_t)-1;
    if (themes_n == g_themes.size()) return out;
    themes_n = g_themes.size(); out.clear();
    std::set<std::string> roads, seen;
    for (auto& t : g_themes) if (t.look[0].find(':') != std::string::npos) roads.insert(t.look[0]);
    roads.insert(TRAIL_TEX);
    auto add = [&](const std::string& tex, const std::string& label) {
        if (tex.find(':') == std::string::npos || !seen.insert(tex).second) return;
        out.push_back({tex, label, roads.count(tex) > 0});
    };
    for (auto& t : g_themes) { add(t.look[3], t.name + " ground"); add(t.look[1], t.name + " verge"); add(t.look[0], t.name + " road"); }
    add(TRAIL_TEX, "Trail dirt");
    return out;
}
static uint32_t ground_tint(const std::string& tex) {      // (Real models off) a painted texture's colour
    std::string t = tex; for (char& c : t) c = (char)tolower((unsigned char)c);
    auto has = [&](const char* w) { return t.find(w) != std::string::npos; };
    if (has("snow")) return 0xE4E8EEFFu;
    if (has("lava")) return 0xD05A20FFu;
    if (has("rock") || has("pav") || has("wall") || has("stone") || has("road")) return 0x8C8A86FFu;
    if (has("mud") || has("grnd") || has("dirt")) return 0x8E7454FFu;
    if (has("moss")) return 0x55763AFFu;
    return 0x7AA648FFu;
}
// a texture by rule for the cell (a, b) of the ground as shown, or null (trackbuild.ground_edits rule: the same
// sums; project "ground_rules"): its slope from the mean rise across it in x and z, its height the corners' mean
static const GroundRule* ground_rule(const Ground& G, int a, int b) {
    if (E.trk.ground_rules.empty()) return nullptr;
    const double C = GROUND_CELL, h00 = G.H[G.vi(a, b)], h10 = G.H[G.vi(a + 1, b)], h01 = G.H[G.vi(a, b + 1)], h11 = G.H[G.vi(a + 1, b + 1)];
    const double gx = ((h10 + h11) - (h00 + h01)) / (2 * C), gz = ((h01 + h11) - (h00 + h10)) / (2 * C);
    const double slope = std::atan(std::hypot(gx, gz)) * 57.29577951308232, mean = (h00 + h10 + h01 + h11) / 4;
    for (const GroundRule& r : E.trk.ground_rules)
        if (r.when == 0 ? slope > r.value : r.when == 1 ? mean > r.value : mean < r.value) return &r;
    return nullptr;
}
typedef std::vector<std::pair<std::string, std::vector<MVtx>>> TexList;   // (png, vertices) in drawing order
// a ground texture's units a repeat across x / z (12, times its "ground_tex_size": trackworld.TEX_UV)
static std::array<float, 2> ground_uv_size(const std::string& name) {
    auto it = E.trk.ground_tex_size.find(name);
    if (it == E.trk.ground_tex_size.end()) return {12.0f, 12.0f};
    return {12.0f * it->second[0], 12.0f * it->second[1]};
}
// the ground's faces: plain (no picture: flat colours) and per texture png; fringe: the soft edges (project
// "ground_soft", trackbuild.ground_edits fringe: the same rule) - over a cell, a see-through copy of it for each
// texture of a higher rank found in the eight cells round it, alpha 1 at the corners that touch a cell of that
// texture and 0 at the others; the rank: the ground's own texture lowest, the others by name; drawn in that order.
// dump (tests): "C i j name" per shown cell ("-": the ground's own), "F i j name a00 a10 a11 a01" per soft-edge quad
// ---- surfaces: how fast karts drive on them (the Surface brush's colours)
// a material's top speed, a share of a normal road's (port/runtime/colcheck.c cc_speed_color: resistance holds karts
// back; less grip than a road's also costs a little)
static float mat_speed(int mat) {
    const float f = mat >= 0 && mat < g_nmat ? g_mat_fric[mat] : 1.5f, r = mat >= 0 && mat < g_nmat ? g_mat_res[mat] : 0.0f;
    float s = 1.0f / (1.0f + 2.1f * std::max(0.0f, r));
    if (f < 1.5f) s -= 0.2f * (1.5f - f) / 0.5f;
    return s;
}
static float surf_code_speed(int c) {
    if (!surf_is_custom(c)) return mat_speed(c);
    const float f = 1.5f * surf_fric(c) / 100.0f;       // (grip 100 % = a road's friction 1.5)
    float s = surf_speed(c) / 100.0f;
    if (f < 1.5f) s -= 0.2f * (1.5f - f) / 0.5f;
    return std::max(0.0f, s);
}
static float slowest_surface() { float m = 1; for (auto& q : SURFACES) m = std::min(m, mat_speed(q.mat)); return std::min(m, 0.95f); }
// green 100 %, deep red the slowest of the game's surfaces (darker still below it), blue up to 200 %
static void speed_color(float s, float* rgb) {
    const float lo = slowest_surface();
    if (s <= lo) { const float d = std::clamp(s / lo, 0.0f, 1.0f); rgb[0] = 0.35f + 0.35f * d; rgb[1] = 0.03f; rgb[2] = 0.03f; return; }
    if (s <= 1.0f) {
        const float t = (s - lo) / (1.0f - lo);
        if (t < 0.5f) { const float u = t / 0.5f; rgb[0] = 0.7f + 0.3f * u; rgb[1] = 0.03f + 0.8f * u; rgb[2] = 0.03f; }
        else { const float u = (t - 0.5f) / 0.5f; rgb[0] = 1.0f - 0.85f * u; rgb[1] = 0.83f + 0.05f * u; rgb[2] = 0.03f + 0.12f * u; }
        return;
    }
    const float u = std::clamp(s - 1.0f, 0.0f, 1.0f);
    rgb[0] = 0.15f - 0.05f * u; rgb[1] = 0.88f - 0.3f * u; rgb[2] = 0.15f + 0.85f * u;
}
static uint32_t speed_rgba(float s) { float c[3]; speed_color(s, c); return (uint32_t)(c[0] * 255) << 24 | (uint32_t)(c[1] * 255) << 16 | (uint32_t)(c[2] * 255) << 8 | 255u; }
static ImU32 surf_col32(int code) { float c[3]; speed_color(surf_code_speed(code), c); return IM_COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), 230); }
// the ground's own surface where nothing is painted (trackbuild.ground_mat: "ground_surface", else the theme's)
static int ground_default_mat() {
    for (auto& q : SURFACES) if (E.trk.ground_surface == q.key) return q.mat;
    const Theme* gt = theme_of(!E.trk.ground_look.empty() ? E.trk.ground_look : !E.trk.look.empty() ? E.trk.look : "suburbs");
    return gt ? gt->ground_mat : 8;
}
// a ground cell's speed as the exporter makes it: its painted surface, else a road texture's (a road's speed), else the
// ground's own surface (t: its texture, "" the ground's own)
static float cell_speed(const GroundEdits& ge, int i, int j, const std::string& t) {
    if (auto it = ge.surf.find({i, j}); it != ge.surf.end()) return surf_code_speed(it->second);
    if (!t.empty()) for (const PaintTex& p : paint_textures()) if (p.tex == t && p.road) return 1.0f;
    return mat_speed(ground_default_mat());
}
// the Grid size (2026-12-09): the track's base grid ("ground_cell") is no longer picked by hand - it is the finest size
// in use. Place / Grid size at a smaller size first make it finer (everything placed keeps its size: ground_base_finer);
// after Place / Remove / Grid size it is made as coarse as the sizes allow (ground_base_fit)
static int ground_size_k() { return std::max(1, (int)std::lround(g_gsize / ground_cell_of(E.trk.ground_cell))); }
static void ground_size_prep() {
    if (E.trk.ground_auto) return;
    const float base = ground_cell_of(E.trk.ground_cell);
    if ((float)g_gsize < base - 0.01f) {
        ground_base_finer(E.trk.ground_edits, base, (float)g_gsize);
        E.trk.ground_cell = (float)g_gsize; GROUND_CELL = (float)g_gsize; E.ground_rev++; E.dirty = true;
        fprintf(stderr, "ground base: %g -> %d%c", base, g_gsize, 10);
    }
}
static void ground_size_fit() {
    if (E.trk.ground_auto) return;
    const float base = ground_cell_of(E.trk.ground_cell);
    const float nb = ground_base_fit(E.trk.ground_edits, ground_cells_all(E.trk), base);
    if (nb != base) {
        E.trk.ground_cell = nb; GROUND_CELL = nb; E.ground_rev++; E.dirty = true;
        fprintf(stderr, "ground base: %g -> %g%c", base, nb, 10);
    }
}
// the Grid size view's colours: 5 green, 10 yellow, 20 orange; a group's cells not drawn as one quad (next to the roads,
// a stitched square) paler
static uint32_t grid_rgba(float size, bool merged) {
    const uint32_t c = size >= 19.9f ? 0xE07838FFu : size >= 9.9f ? 0xE0C048FFu : 0x6E9E58FFu;
    if (merged) return c;
    auto mix = [](uint32_t v) { return (v * 3 + 0xE8) / 4; };
    return (mix((c >> 24) & 255) << 24) | (mix((c >> 16) & 255) << 16) | (mix((c >> 8) & 255) << 8) | 255u;
}
static void ground_geometry(std::vector<MVtx>& plain, std::map<std::string, std::vector<MVtx>>& tex, TexList& fringe, std::string* dump = nullptr) {
    plain.clear(); tex.clear(); fringe.clear();
    const Ground& G = g_ground;
    if (!G.on || G.H.empty()) return;
    const std::string gk = !E.trk.ground_look.empty() ? E.trk.ground_look : !E.trk.look.empty() ? E.trk.look : "suburbs";
    const Theme* gt = theme_of(gk);
    const std::string gpng = g_real && gt ? look_png(gt->look[3]) : "";
    const GroundEdits& ge = E.trk.ground_edits;
    const float lx = 0.36f, ly = 0.86f, lz = 0.36f;
    auto name_of = [](const std::string& t) { const size_t c = t.rfind(':'); return c == std::string::npos ? t : t.substr(c + 1); };
    const std::string own = gt ? name_of(gt->look[3]) : "sub_grass1";
    const bool soft = E.trk.ground_soft && (g_real || dump);
    std::vector<std::string> ct((size_t)G.nx * G.nz);     // per cell: its texture "<level>:<name>" ("" the ground's own)
    std::vector<char> shown((size_t)G.nx * G.nz, 0);
    std::vector<float> shade((size_t)G.nx * G.nz * 4, 1);   // per cell, its 4 corners' shades (flat: all the same)
    static const int CO4[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};   // (the corners' order: corners() below)
    auto ci = [&](int a, int b) { return (size_t)a * G.nz + b; };
    auto corners = [&](int a, int b, V3* p) {                // (joined: the corners on a road moved onto its edge, Ground.vpos)
        G.cell_quad(a, b, p);                                 // (smooth border: a cut corner on the diagonal)
    };
    // each cell's normal (the cross of its diagonals, up: weighted by its size); smooth lighting ("ground_smooth",
    // trackworld.smooth_normals): a corner's normal is the sum of the shown cells' round it
    const bool smooth = E.trk.ground_smooth;
    std::vector<V3> cn((size_t)G.nx * G.nz, V3{0, 1, 0});
    for (int a = 0; a < G.nx; a++)
        for (int b = 0; b < G.nz; b++) {
            if (!G.cell_shown(a, b)) continue;
            shown[ci(a, b)] = 1;
            V3 p[4]; corners(a, b, p);
            const float ux = p[2].x - p[0].x, uy = p[2].y - p[0].y, uz = p[2].z - p[0].z, vx = p[3].x - p[1].x, vy = p[3].y - p[1].y, vz = p[3].z - p[1].z;
            float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            if (ny < 0) { nx = -nx; ny = -ny; nz = -nz; }
            cn[ci(a, b)] = V3{nx, ny, nz};
        }
    auto lit = [&](const V3& n) { const float nl = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z) + 1e-6f; return 0.5f + 0.5f * std::max(0.0f, (n.x * lx + n.y * ly + n.z * lz) / nl); };
    // the ground groups' blocks drawn as one quad (Ground.mb): its cells lit as the quad, one texture and surface - the
    // most cells' (the first cell's on a tie, trackbuild's merge_ok)
    auto own_tex = [&](int a, int b) -> std::string {
        if (auto it = ge.paint.find({G.i0 + a, G.j0 + b}); it != ge.paint.end() && it->second >= 0 && it->second < (int)ge.tex.size()) return ge.tex[it->second];
        if (const GroundRule* r = ground_rule(G, a, b)) return r->tex;
        return "";
    };
    std::vector<std::pair<int, int>> blocks;                  // (first cell, k)
    std::map<size_t, std::string> btex;                        // per block cell: the block's texture
    std::map<size_t, std::pair<int, int>> bsurf;               // per block first cell: the cell whose surface it takes
    if (!G.mb.empty())
        for (int a = 0; a < G.nx; a++)
            for (int b = 0; b < G.nz; b++) {
                const int k = G.cell_mb(a, b);
                if (k < 2) continue;
                blocks.push_back({(int)ci(a, b), k});
                V3 q[4]; G.block_quad(a, b, k, q);
                const float ux = q[2].x - q[0].x, uy = q[2].y - q[0].y, uz = q[2].z - q[0].z, vx = q[3].x - q[1].x, vy = q[3].y - q[1].y, vz = q[3].z - q[1].z;
                V3 n{uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
                if (n.y < 0) { n.x = -n.x; n.y = -n.y; n.z = -n.z; }
                std::vector<std::string> ts; std::vector<int> ss;
                for (int p = 0; p < k; p++) for (int r = 0; r < k; r++) {
                    cn[ci(a + p, b + r)] = n;
                    ts.push_back(own_tex(a + p, b + r));
                    auto it = ge.surf.find({G.i0 + a + p, G.j0 + b + r}); ss.push_back(it == ge.surf.end() ? -1 : it->second);
                }
                auto most = [](const auto& v) { size_t best = 0; int bn = 0; for (size_t x = 0; x < v.size(); x++) { int c = 0; for (auto& y : v) c += y == v[x]; if (c > bn) { bn = c; best = x; } } return best; };
                const std::string t = ts[most(ts)];
                const size_t sm = most(ss);
                bsurf[ci(a, b)] = {a + (int)sm / k, b + (int)sm % k};
                for (int p = 0; p < k; p++) for (int r = 0; r < k; r++) btex[ci(a + p, b + r)] = t;
            }
    for (int a = 0; a < G.nx; a++)
        for (int b = 0; b < G.nz; b++) {
            if (!shown[ci(a, b)]) continue;
            V3 p[4]; corners(a, b, p);
            const float bk = g_scenery_view && G.cell_back(a, b) ? 0.42f : 1.0f;   // (scenery: seen, not driven on - dark in the editor only)
            float shk[4];
            for (int k = 0; k < 4; k++) {
                if (!smooth) { shk[k] = lit(cn[ci(a, b)]) * bk; continue; }
                V3 s{0, 0, 0};
                const int va = a + CO4[k][0], vb = b + CO4[k][1];
                for (int da = -1; da <= 0; da++) for (int db = -1; db <= 0; db++) {
                    const int ca = va + da, cb = vb + db;
                    if (ca < 0 || cb < 0 || ca >= G.nx || cb >= G.nz || !shown[ci(ca, cb)]) continue;
                    const V3& c = cn[ci(ca, cb)]; s.x += c.x; s.y += c.y; s.z += c.z;
                }
                shk[k] = lit(s) * bk;
            }
            for (int k = 0; k < 4; k++) shade[ci(a, b) * 4 + k] = shk[k];
            if (dump) { char ln[120]; snprintf(ln, sizeof ln, "S %d %d %.4f %.4f %.4f %.4f\n", G.i0 + a, G.j0 + b, shk[0], shk[1], shk[2], shk[3]); *dump += ln; }
            std::string t;
            if (auto bt = btex.find(ci(a, b)); bt != btex.end()) t = bt->second;
            else t = own_tex(a, b);
            ct[ci(a, b)] = t;
            if (dump) { char ln[160]; snprintf(ln, sizeof ln, "C %d %d %s\n", G.i0 + a, G.j0 + b, t.empty() || name_of(t) == own ? "-" : name_of(t).c_str()); *dump += ln; }
            if (G.cell_mb(a, b)) continue;                    // (a block: drawn below, as one quad)
            const std::string png = g_real && !g_surf_view && !g_grid_view ? (t.empty() ? gpng : look_png(t)) : "";
            const std::array<float, 2> gsz = ground_uv_size(t.empty() ? own : name_of(t));
            const uint32_t base = g_grid_view ? grid_rgba(GROUND_CELL * std::max(1, G.cell_gk(a, b)), G.cell_gk(a, b) < 2) : g_surf_view ? speed_rgba(cell_speed(ge, G.i0 + a, G.j0 + b, t)) : png.empty() ? (t.empty() ? 0x5E8C3CFFu : ground_tint(t)) : 0xD0D0D0FFu;
            MVtx q[4];
            for (int k = 0; k < 4; k++)
                q[k] = MVtx{{p[k].x, p[k].y, p[k].z}, {p[k].x / gsz[0], p[k].z / gsz[1]},
                            {(uint8_t)(((base >> 24) & 255) * shk[k]), (uint8_t)(((base >> 16) & 255) * shk[k]), (uint8_t)(((base >> 8) & 255) * shk[k]), 255}};
            std::vector<MVtx>& v = png.empty() ? plain : tex[png];
            if (!G.jm.empty() && quad_split13(p)) { v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[3]); v.push_back(q[1]); v.push_back(q[3]); v.push_back(q[0]); }   // (joined, bent in)
            else { v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]); }
        }
    for (auto& bl : blocks) {                                   // the ground groups' blocks: one quad each
        const int a = bl.first / G.nz, b = bl.first % G.nz, k = bl.second;
        if (!shown[ci(a, b)]) continue;
        V3 p[4]; G.block_quad(a, b, k, p);
        const std::string& t = ct[ci(a, b)];
        const std::pair<int, int> sc = bsurf[ci(a, b)];
        const std::string png = g_real && !g_surf_view && !g_grid_view ? (t.empty() ? gpng : look_png(t)) : "";
        const std::array<float, 2> gsz = ground_uv_size(t.empty() ? own : name_of(t));
        const uint32_t base = g_grid_view ? grid_rgba(GROUND_CELL * k, true) : g_surf_view ? speed_rgba(cell_speed(ge, G.i0 + sc.first, G.j0 + sc.second, t)) : png.empty() ? (t.empty() ? 0x5E8C3CFFu : ground_tint(t)) : 0xD0D0D0FFu;
        const int cc[4][2] = {{a, b}, {a + k - 1, b}, {a + k - 1, b + k - 1}, {a, b + k - 1}};   // (each corner's cell: its shade there)
        MVtx q[4];
        for (int m = 0; m < 4; m++) {
            const float sh = shade[ci(cc[m][0], cc[m][1]) * 4 + m];
            q[m] = MVtx{{p[m].x, p[m].y, p[m].z}, {p[m].x / gsz[0], p[m].z / gsz[1]},
                        {(uint8_t)(((base >> 24) & 255) * sh), (uint8_t)(((base >> 16) & 255) * sh), (uint8_t)(((base >> 8) & 255) * sh), 255}};
        }
        std::vector<MVtx>& v = png.empty() ? plain : tex[png];
        v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]);
        if (dump) { char ln[120]; snprintf(ln, sizeof ln, "B %d %d %d\n", G.i0 + a, G.j0 + b, k); *dump += ln; }
    }
    if (!soft || g_surf_view || g_grid_view) return;
    // the rank names: "" for the ground's own texture
    std::vector<std::string> nm((size_t)G.nx * G.nz);
    for (size_t k = 0; k < ct.size(); k++) if (shown[k] && !ct[k].empty()) { nm[k] = name_of(ct[k]); if (nm[k] == own) nm[k].clear(); }
    auto name_at = [&](int a, int b) -> const std::string* { return a >= 0 && b >= 0 && a < G.nx && b < G.nz && shown[ci(a, b)] ? &nm[ci(a, b)] : nullptr; };
    std::map<std::string, std::pair<std::string, std::vector<MVtx>>> layers;   // by name (the rank): png, vertices
    for (int a = 0; a < G.nx; a++)
        for (int b = 0; b < G.nz; b++) {
            if (!shown[ci(a, b)]) continue;
            const std::string& mine = nm[ci(a, b)];
            std::map<std::string, std::string> over;       // name -> its "<level>:<name>"
            for (int da = -1; da <= 1; da++) for (int db = -1; db <= 1; db++) {
                if (!da && !db) continue;
                const std::string* n = name_at(a + da, b + db);
                if (n && *n > mine) over[*n] = ct[ci(a + da, b + db)];
            }
            if (over.empty()) continue;
            V3 p[4]; corners(a, b, p);
            static const int CO[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            const float* sh = &shade[ci(a, b) * 4];
            for (auto& ov : over) {
                float al[4]; bool any = false;
                for (int k = 0; k < 4; k++) {
                    al[k] = 0;
                    for (int da = 0; da < 2 && !al[k]; da++) for (int db = 0; db < 2; db++) {
                        const std::string* n = name_at(a + CO[k][0] - da, b + CO[k][1] - db);
                        if (n && *n == ov.first) { al[k] = 1; break; }
                    }
                    any |= al[k] > 0;
                }
                if (!any) continue;
                if (dump) { char ln[200]; snprintf(ln, sizeof ln, "F %d %d %s %d %d %d %d\n", G.i0 + a, G.j0 + b, ov.first.c_str(), (int)al[0], (int)al[1], (int)al[2], (int)al[3]); *dump += ln; }
                const std::string png = g_real ? look_png(ov.second) : "";
                if (png.empty()) continue;
                auto& L = layers[ov.first]; L.first = png;
                const std::array<float, 2> osz = ground_uv_size(ov.first);
                MVtx q[4];
                for (int k = 0; k < 4; k++)
                    q[k] = MVtx{{p[k].x, p[k].y + 0.03f, p[k].z}, {p[k].x / osz[0], p[k].z / osz[1]}, {(uint8_t)(0xD0 * sh[k]), (uint8_t)(0xD0 * sh[k]), (uint8_t)(0xD0 * sh[k]), (uint8_t)(255 * al[k])}};
                std::vector<MVtx>& v = L.second;
                if (!G.jm.empty() && quad_split13(p)) { v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[3]); v.push_back(q[1]); v.push_back(q[3]); v.push_back(q[0]); }
                else { v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[0]); v.push_back(q[2]); v.push_back(q[3]); }
            }
        }
    for (auto& L : layers) fringe.push_back({L.second.first, std::move(L.second.second)});
}
// the painted paths (project "ground_paths") laid on the ground as drawn here (each shown cell's two triangles, ground.h
// path_lay) and on the roads' verges, 0.06 over them (trackworld.PATH_LIFT), see-through at their soft edges; drawn after
// the roads (g_paths_batch). Without real models: in the texture's plain colour. dump (tests): "PA k triangles area mean-height"
// (testtrack._path_geometry prints the same of the game's ground: its squares are cut finer for the light, so the
// heights differ a little where a square is bent)
static void path_geometry(TexList& out, std::string* dump = nullptr) {
    const Ground& G = g_ground;
    if (E.trk.ground_paths.empty()) return;
    const Net& N = E.net;
    const float C = GROUND_CELL, lx = 0.36f, ly = 0.86f, lz = 0.36f;
    std::vector<std::array<PathV, 3>> rb; std::map<std::pair<int, int>, std::vector<int>> grid; std::vector<int> cand;
    for (size_t k = 0; k < E.trk.ground_paths.size(); k++) {
        const GroundPath& P = E.trk.ground_paths[k];
        path_ribbon(P, rb);
        if (rb.empty()) continue;
        path_grid(rb, grid);
        double x0 = 1e30, x1 = -1e30, z0 = 1e30, z1 = -1e30;
        for (auto& t : rb) for (auto& v : t) { x0 = std::min(x0, v.x); x1 = std::max(x1, v.x); z0 = std::min(z0, v.z); z1 = std::max(z1, v.z); }
        const std::string png = g_real ? look_png(P.tex) : "";
        const uint32_t base = png.empty() ? ground_tint(P.tex) : 0xD0D0D0FFu;
        std::vector<MVtx> vv; double area = 0, ysum = 0; int nt = 0;
        // a quad (as drawn: split 0-2, or 1-3) under the path; shade: lit by its slope (the ground), or < 0: -shade (a verge)
        auto lay_quad = [&](const V3* p, bool s13, float shade) {
            float sh = -shade;
            if (shade >= 0) {
                const float ux = p[2].x - p[0].x, uy = p[2].y - p[0].y, uz = p[2].z - p[0].z, vx = p[3].x - p[1].x, vy = p[3].y - p[1].y, vz = p[3].z - p[1].z;
                float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                if (ny < 0) { nx = -nx; ny = -ny; nz = -nz; }
                const float nl = std::sqrt(nx * nx + ny * ny + nz * nz) + 1e-6f;
                sh = 0.5f + 0.5f * std::max(0.0f, (nx * lx + ny * ly + nz * lz) / nl);
            }
            {
                const uint8_t cr = (uint8_t)(((base >> 24) & 255) * sh), cg = (uint8_t)(((base >> 16) & 255) * sh), cb = (uint8_t)(((base >> 8) & 255) * sh);
                static const int S02[2][3] = {{0, 1, 2}, {0, 2, 3}}, S13[2][3] = {{1, 2, 3}, {1, 3, 0}};
                const auto& sp = s13 ? S13 : S02;
                for (int t = 0; t < 2; t++) {
                    const V3 g[3] = {p[sp[t][0]], p[sp[t][1]], p[sp[t][2]]};
                    cand.clear();
                    const float gx0 = std::min(g[0].x, std::min(g[1].x, g[2].x)), gx1 = std::max(g[0].x, std::max(g[1].x, g[2].x));
                    const float gz0 = std::min(g[0].z, std::min(g[1].z, g[2].z)), gz1 = std::max(g[0].z, std::max(g[1].z, g[2].z));
                    for (int i = (int)std::floor(gx0 / PATH_GRID); i <= (int)std::floor(gx1 / PATH_GRID); i++)
                        for (int j = (int)std::floor(gz0 / PATH_GRID); j <= (int)std::floor(gz1 / PATH_GRID); j++)
                            if (auto it = grid.find({i, j}); it != grid.end()) cand.insert(cand.end(), it->second.begin(), it->second.end());
                    if (cand.empty()) continue;
                    std::sort(cand.begin(), cand.end()); cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
                    path_lay(rb, cand, g, [&](const V3* q, const float (*uv)[2], const float* al, const double* const*) {
                        const double ar = std::fabs(((double)q[1].x - q[0].x) * ((double)q[2].z - q[0].z) - ((double)q[1].z - q[0].z) * ((double)q[2].x - q[0].x)) / 2;
                        area += ar; ysum += ar * ((double)q[0].y + q[1].y + q[2].y) / 3; nt++;
                        for (int m = 0; m < 3; m++)
                            vv.push_back(MVtx{{q[m].x, q[m].y + 0.06f, q[m].z}, {uv[m][0], uv[m][1]}, {cr, cg, cb, (uint8_t)std::clamp((int)std::lround(255 * al[m]), 0, 255)}});
                    });
                }
            }
        };
        if (G.on && !G.H.empty()) {                         // the ground's shown cells
            const int a0 = std::max(0, (int)std::floor((x0 - G.x0) / C) - 1), a1 = std::min(G.nx - 1, (int)std::floor((x1 - G.x0) / C) + 1);
            const int b0 = std::max(0, (int)std::floor((z0 - G.z0) / C) - 1), b1 = std::min(G.nz - 1, (int)std::floor((z1 - G.z0) / C) + 1);
            for (int a = a0; a <= a1; a++)
                for (int b = b0; b <= b1; b++) {
                    if (!G.cell_shown(a, b)) continue;
                    V3 p[4]; G.cell_quad(a, b, p);
                    lay_quad(p, !G.jm.empty() && quad_split13(p), 1.0f);
                }
        }
        // the roads' verges (road_geometry's: the edge of the road to the verge's outer edge; not the roads themselves -
        // a path ends cleanly at the road; testtrack._path_geometry the same)
        for (int ra = 0; ra < (int)N.R.size(); ra++) {
            const RoadN& A = N.R[ra];
            if (A.hidden) continue;
            auto edge = [&](int k, int s) { return N.snap(ra, k, A.at(k, s, A.rd[k][s]), false, true); };
            auto outer = [&](int k, int s) { return N.snap(ra, k, A.at(k, s, A.vg[k][s], A.rise[k][s] * VERGE_RISE), true, true); };
            for (int i = 0; i < A.segs; i++) {
                if (A.gap[i]) continue;
                const int j = A.seg_end(i);
                const V3 ci = A.c[i];
                if (ci.x < x0 - 80 || ci.x > x1 + 80 || ci.z < z0 - 80 || ci.z > z1 + 80) continue;
                const V3 Li = edge(i, 0), Lj = edge(j, 0), Ri = edge(i, 1), Rj = edge(j, 1), lvi = outer(i, 0), lvj = outer(j, 0), rvi = outer(i, 1), rvj = outer(j, 1);
                const V3 ql[4] = {Li, Lj, lvj, lvi}, qr[4] = {rvi, rvj, Rj, Ri};
                for (const V3* q : {ql, qr}) {
                    float qx0 = 1e30f, qx1 = -1e30f, qz0 = 1e30f, qz1 = -1e30f;
                    for (int m = 0; m < 4; m++) { qx0 = std::min(qx0, q[m].x); qx1 = std::max(qx1, q[m].x); qz0 = std::min(qz0, q[m].z); qz1 = std::max(qz1, q[m].z); }
                    if (qx1 < x0 - 1 || qx0 > x1 + 1 || qz1 < z0 - 1 || qz0 > z1 + 1) continue;
                    lay_quad(q, false, -0.96f);             // (the roads are drawn unlit)
                }
            }
        }
        if (dump) { char ln[120]; snprintf(ln, sizeof ln, "PA %d %d %.2f %.3f\n", (int)k + 1, nt, area, area > 0 ? ysum / area : 0.0); *dump += ln; }
        if (!vv.empty()) out.push_back({png, std::move(vv)});
    }
}
// the water levels' surfaces (water zones with "fill"; trackbuild.fill_surface: the same cells): a flat see-through
// quad at the zone's surface over every cell of the ground's grid (several cells wide over a large zone) that has
// ground, its middle inside the zone and a corner lower than the surface; the ground hides it where it is higher.
// dump (tests): "W zone quads deepest"
static void fill_geometry(std::vector<MVtx>& out, std::string* dump = nullptr) {
    out.clear();
    const Ground& G = g_ground;
    if (!G.on || G.H.empty()) return;
    const float C = GROUND_CELL;
    for (int zk = 0; zk < (int)E.trk.zones.size(); zk++) {
        const Zone& z = E.trk.zones[zk];
        if (z.kind != 2 || !z.fill) continue;
        const ZoneG g = zone_frame(z);
        uint32_t col = 0x5A78E0A0u;
        for (auto& th : g_themes) if (th.key == z.look && th.liquid_rgba[0]) col = th.liquid_rgba[0];
        col = (col & 0xFFFFFF00u) | std::min<uint32_t>(0xB0u, std::max<uint32_t>(0x70u, col & 0xFFu));
        const float r = std::hypot(g.w, g.d);
        const int i0 = (int)std::floor((z.x - r) / C), i1 = (int)std::floor((z.x + r) / C), j0 = (int)std::floor((z.z - r) / C), j1 = (int)std::floor((z.z + r) / C);
        int k = 1;
        while (((i1 - i0) / k + 1) * (long long)((j1 - j0) / k + 1) > 12000) k++;
        auto fl = [&](int v) { return (int)std::floor((double)v / k) * k; };
        const float y = z.y + 0.05f;
        int nq = 0; float deepest = z.y;
        for (int i = fl(i0); i <= i1; i += k)
            for (int j = fl(j0); j <= j1; j += k) {
                if (!zone_inside(g, (i + k / 2.0f) * C, (j + k / 2.0f) * C)) continue;
                bool any = false; float low = 1e9f;
                for (int a = 0; a < k; a++) for (int b = 0; b < k; b++) {
                    const int ca = i + a - G.i0, cb = j + b - G.j0;
                    if (ca < 0 || cb < 0 || ca >= G.nx || cb >= G.nz || !G.cell_placed(ca, cb)) continue;
                    any = true;
                    low = std::min(low, std::min(std::min(G.H[G.vi(ca, cb)], G.H[G.vi(ca + 1, cb)]), std::min(G.H[G.vi(ca, cb + 1)], G.H[G.vi(ca + 1, cb + 1)])));
                }
                if (!any || low >= z.y) continue;
                deepest = std::min(deepest, low); nq++;
                quad_a(out, V3{i * C, y, j * C}, V3{(i + k) * C, y, j * C}, V3{(i + k) * C, y, (j + k) * C}, V3{i * C, y, (j + k) * C}, col);
            }
        if (dump) { char ln[96]; snprintf(ln, sizeof ln, "W %d %d %.2f\n", zk + 1, nq, z.y - deepest); *dump += ln; }
    }
}
// a fence, rail or barrier in place of a wall piece p0 -> p1 (trackroads.fence_piece: the same boxes; plain colours);
// inward (x, z) towards the road, d0 along this side so far (posts every POST_EVERY)
static void fence_piece(std::vector<MVtx>& tris, int style, V3 p0, V3 p1, float nx, float nz, float d0) {
    const float ln = std::hypot(p1.x - p0.x, p1.z - p0.z);
    if (ln < 1e-4f) return;
    auto P = [&](const V3& p, float w, float y) { return V3{p.x - nx * w, p.y + y, p.z - nz * w}; };
    auto box = [&](const V3& a, const V3& b, float w0, float w1, float y0, float y1, uint32_t c, bool ends) {
        const uint32_t dark = ((((c >> 24) & 255) * 3 / 4) << 24) | ((((c >> 16) & 255) * 3 / 4) << 16) | ((((c >> 8) & 255) * 3 / 4) << 8) | 255;
        quad(tris, P(a, w0, y0), P(b, w0, y0), P(b, w0, y1), P(a, w0, y1), c);
        quad(tris, P(b, w1, y0), P(a, w1, y0), P(a, w1, y1), P(b, w1, y1), dark);
        quad(tris, P(a, w0, y1), P(b, w0, y1), P(b, w1, y1), P(a, w1, y1), c);
        if (ends) { quad(tris, P(a, w1, y0), P(a, w0, y0), P(a, w0, y1), P(a, w1, y1), dark); quad(tris, P(b, w0, y0), P(b, w1, y0), P(b, w1, y1), P(b, w0, y1), dark); }
    };
    auto posts = [&](float half, float top, uint32_t c, float back) {
        const float ux = (p1.x - p0.x) / ln, uz = (p1.z - p0.z) / ln;
        for (int k = (int)std::floor(d0 / POST_EVERY) + 1; k * POST_EVERY <= d0 + ln + 1e-6f; k++) {
            const V3 m = lerp3(p0, p1, (k * POST_EVERY - d0) / ln);
            box(V3{m.x - ux * half, m.y, m.z - uz * half}, V3{m.x + ux * half, m.y, m.z + uz * half}, back, back + 2 * half, -0.5f, top, c, true);
        }
    };
    if (style == 1) { posts(0.3f, 3.4f, 0x6E4A2CFFu, 0.05f); box(p0, p1, 0, 0.2f, 1.0f, 1.7f, 0x8A6038FFu, false); box(p0, p1, 0, 0.2f, 2.3f, 3.0f, 0x8A6038FFu, false); }
    else if (style == 2) { posts(0.15f, 2.0f, 0x8C9096FFu, 0.35f); box(p0, p1, 0, 0.3f, 1.0f, 2.0f, 0xC8CCD4FFu, false); }
    else if (style == 3) box(p0, p1, 0, 1.0f, -0.5f, 2.6f, 0xB4B4AEFFu, false);
}
// an object turned over (Obj::roll, degrees; user 2026-12-04: a slider, 180 upside down): the model matrix M turned about
// the level line through its origin along the mesh's +z (its front-back line), then moved so the turned bounds lo..hi
// keep the middle across that line and the bottom they had (trackbuild.roll_place: the same in the export)
// Tipped too (pitch, degrees; 2026-12-05): then turned about the level line across it (right-handed: its top to its
// front); kept centred along its front-back line as well
static void roll_model(M4& M, float deg, float pdeg, const float* lo, const float* hi) {
    float ax = M.m[8], az = M.m[10]; const float al = std::sqrt(ax * ax + az * az);
    if (al < 1e-6f || (deg == 0 && pdeg == 0)) return;
    ax /= al; az /= al;
    const float sx = az, sz = -ax;                       // (across: level, square to the line)
    // turned about its box's middle, which stays where it was (as Blender turns about the object; user 2026-12-05:
    // "make it so the objects don't jump around when you rotate them" - it was kept sitting on its old bottom and
    // re-centred across, so its middle moved with every degree; trackbuild.roll_place the same)
    const float cl[3] = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2};
    auto at = [&](float* w) { for (int q = 0; q < 3; q++) w[q] = M.m[q] * cl[0] + M.m[4 + q] * cl[1] + M.m[8 + q] * cl[2] + M.m[12 + q]; };
    float w0[3]; at(w0);
    auto turn = [&](float kx, float kz, float dg) {      // (Rodrigues about (kx, 0, kz))
        if (dg == 0) return;
        float c = cosf(dg * 0.01745329f), sn = sinf(dg * 0.01745329f);
        if (std::fmod(std::fabs(dg), 90.0f) == 0) { c = roundf(c); sn = roundf(sn); }
        for (int col = 0; col < 3; col++) {
            const float vx = M.m[col * 4], vy = M.m[col * 4 + 1], vz = M.m[col * 4 + 2];
            const float qx = -kz * vy, qy = kz * vx - kx * vz, qz = kx * vy, d = kx * vx + kz * vz;
            M.m[col * 4] = vx * c + qx * sn + kx * d * (1 - c); M.m[col * 4 + 1] = vy * c + qy * sn; M.m[col * 4 + 2] = vz * c + qz * sn + kz * d * (1 - c);
        }
    };
    turn(ax, az, deg);                                   // (turned over about the front-back line)
    turn(sx, sz, pdeg);                                  // (tipped about the line across)
    float w1[3]; at(w1);
    for (int q = 0; q < 3; q++) M.m[12 + q] += w0[q] - w1[q];
}
// picking: a click picks the object under the mouse anywhere on it (the nearest to the eye): its triangles as drawn
// (road_geometry keeps them, per object) or, drawn with a mesh in the 3D pass, a box round the mesh (obj_box)
static std::vector<V3> g_pick_tris;
static std::vector<std::pair<int, int>> g_pick_rng;        // per object: its triangles' range in g_pick_tris
static bool obj_floor_ok(const Obj& o) {                    // karts collide with it (its triangles are driven on / hit)
    if (obj_group(o) > 1 || o.type == "plant" || o.type == "breakable") return false;
    if (o.type == "scenery") return o.collide;
    if (o.type == "model" || o.type == "sign") return o.cmode != "none";
    if (o.type == "shape") return o.solid;
    return true;                                            // (pieces, houses)
}
static void floor_index_set(std::vector<V3>&& t) {         // g_floor_tris / g_floor_grid (g_floor_rev: when they changed)
    if (t.size() == g_floor_tris.size() && (t.empty() || !memcmp(t.data(), g_floor_tris.data(), t.size() * sizeof(V3)))) return;
    g_floor_tris.swap(t); g_floor_grid.clear(); g_floor_rev++;
    for (int i = 0; i + 2 < (int)g_floor_tris.size(); i += 3) {
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (int q = 0; q < 3; q++) { const V3& p = g_floor_tris[i + q]; lo[0] = std::min(lo[0], p.x); hi[0] = std::max(hi[0], p.x); lo[1] = std::min(lo[1], p.z); hi[1] = std::max(hi[1], p.z); }
        for (int a = (int)floorf(lo[0] / FLOOR_CELL); a <= (int)floorf(hi[0] / FLOOR_CELL); a++)
            for (int b = (int)floorf(lo[1] / FLOOR_CELL); b <= (int)floorf(hi[1] / FLOOR_CELL); b++) g_floor_grid[{a, b}].push_back(i);
    }
}
// the box round an object drawn with a mesh (its 8 corners, as the 3D pass places the mesh); false: not one
// ---------------------------------------------------------------- basic shapes (user 2026-12-05: "Ability to Add basic shapes like
// spheres, squares, triangles etc. Useful for manually creating walls. Should have selection for material, surface as well").
// The faces as tools/trackshape.py builds them (its own space: x across, y up from its bottom, z forward; counter-clockwise
// from outside), placed as it places them: turned over by roll about its front-back line through its middle (lifted so its
// box's bottom stays at y), then turned by yaw (right (cos, -sin), forward (sin, cos)) at x, y, z.
static const char* SHAPE_KINDS[6][2] = {{"box", "Box"}, {"wedge", "Wedge"}, {"cylinder", "Cylinder"}, {"sphere", "Sphere"}, {"cone", "Cone"}, {"pyramid", "Pyramid"}};
static const char* SHAPE_TEX = "r04_suburbs:sub_fencepillar";   // (trackshape.DEFAULT_TEX: stone blocks)
static const char* shape_name(const std::string& k) { for (auto& s : SHAPE_KINDS) if (k == s[0]) return s[1]; return "Box"; }
static V3 newell3(const std::vector<V3>& p) {
    V3 n{0, 0, 0};
    for (size_t i = 0; i < p.size(); i++) {
        const V3& a = p[i]; const V3& b = p[(i + 1) % p.size()];
        n.x += (a.y - b.y) * (a.z + b.z); n.y += (a.z - b.z) * (a.x + b.x); n.z += (a.x - b.x) * (a.y + b.y);
    }
    const float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
    return l > 0 ? V3{n.x / l, n.y / l, n.z / l} : n;
}
static std::vector<std::vector<V3>> shape_polys(const Obj& o) {
    const float W = o.pw, H = o.ph, L = o.pl, x0 = -W / 2, x1 = W / 2, z0 = -L / 2, z1 = L / 2;
    const std::string& k = o.kind;
    std::vector<std::vector<V3>> out;
    if (k == "cylinder" || k == "cone" || k == "pyramid") {
        const bool pyr = k == "pyramid"; const int n = pyr ? 4 : 16; const float e = pyr ? sqrtf(2.0f) : 1.0f;
        std::vector<std::pair<float, float>> ring;
        for (int i = 0; i < n; i++) { const float a = 6.2831853f * (i + (pyr ? 0.5f : 0.0f)) / n; ring.push_back({W / 2 * cosf(a) * e, L / 2 * sinf(a) * e}); }
        std::vector<V3> bot; for (auto& r : ring) bot.push_back(V3{r.first, 0, r.second});
        out.push_back(bot);
        if (k == "cylinder") {
            std::vector<V3> top; for (int i = n - 1; i >= 0; i--) top.push_back(V3{ring[i].first, H, ring[i].second});
            out.push_back(top);
            for (int i = 0; i < n; i++) { auto a = ring[i], b = ring[(i + 1) % n];
                out.push_back({V3{b.first, 0, b.second}, V3{a.first, 0, a.second}, V3{a.first, H, a.second}, V3{b.first, H, b.second}}); }
        } else
            for (int i = 0; i < n; i++) { auto a = ring[i], b = ring[(i + 1) % n]; out.push_back({V3{b.first, 0, b.second}, V3{a.first, 0, a.second}, V3{0, H, 0}}); }
    } else if (k == "sphere") {
        auto P = [&](int r, int i) { const float th = 3.14159265f * r / 8 - 1.5707963f, ph = 6.2831853f * i / 16;
                                     return V3{W / 2 * cosf(th) * cosf(ph), H / 2 + H / 2 * sinf(th), L / 2 * cosf(th) * sinf(ph)}; };
        for (int r = 0; r < 8; r++)
            for (int i = 0; i < 16; i++) {
                const V3 a = P(r, i), b = P(r, i + 1), c = P(r + 1, i + 1), d = P(r + 1, i);
                std::vector<V3> p = r == 0 ? std::vector<V3>{a, c, d} : r == 7 ? std::vector<V3>{a, b, d} : std::vector<V3>{a, b, c, d};
                std::reverse(p.begin(), p.end());
                out.push_back(p);
            }
    } else {                                              // box, wedge (rises from its front to its back)
        const bool wedge = k == "wedge"; const float yb = wedge ? 0.0f : H;
        const V3 P000{x0, 0, z0}, P100{x1, 0, z0}, P001{x0, 0, z1}, P101{x1, 0, z1}, P010{x0, yb, z0}, P110{x1, yb, z0}, P011{x0, H, z1}, P111{x1, H, z1};
        out.push_back({P000, P100, P101, P001});
        out.push_back({P001, P101, P111, P011});
        if (!wedge) { out.push_back({P100, P000, P010, P110}); out.push_back({P010, P011, P111, P110}); out.push_back({P000, P001, P011, P010}); out.push_back({P101, P100, P110, P111}); }
        else { out.push_back({P000, P011, P111, P100}); out.push_back({P000, P001, P011}); out.push_back({P101, P100, P111}); }
    }
    return out;
}
static void shape_uv(const std::vector<V3>& p, float T, float TV, std::vector<std::array<float, 2>>& uv) {   // (trackshape.polys: side / flat)
    uv.clear();
    const V3 n = newell3(p);
    if (fabsf(n.y) > 0.7f) { for (auto& q : p) uv.push_back({q.x / T, -q.z / TV}); return; }
    float top = -1e30f; for (auto& q : p) top = std::max(top, q.y);
    const V3 a = p[0]; V3 b = p[1];
    for (size_t i = 1; i < p.size(); i++) if (hypotf(p[i].x - a.x, p[i].z - a.z) > 1e-6f) { b = p[i]; break; }
    const float dx = b.x - a.x, dz = b.z - a.z; float ln = hypotf(dx, dz); if (ln == 0) ln = 1;
    for (auto& q : p) uv.push_back({((q.x - a.x) * dx + (q.z - a.z) * dz) / ln / T, (top - q.y) / TV});
}
static V3 shape_turn(const Obj& o, const V3& p) {        // (in its own axes: turned over, then tipped, about its middle; trackshape)
    const float r = o.roll * 0.01745329f, cr = cosf(r), sr = sinf(r), y = p.y - o.ph / 2;
    const float qx = p.x * cr - y * sr, qy = p.x * sr + y * cr, qz = p.z;
    const float t = o.pitch * 0.01745329f, ct = cosf(t), st = sinf(t);
    return V3{qx, o.ph / 2 + qy * ct - qz * st, qy * st + qz * ct};
}
static float shape_lift(const Obj& o) {                   // (turned about its middle, which stays: no lift; roll_model)
    if (o.roll != 0 || o.pitch != 0) return 0;
    if (o.pitch == 0) { const float r = o.roll * 0.01745329f; return fabsf(sinf(r)) * o.pw / 2 + fabsf(cosf(r)) * o.ph / 2 - o.ph / 2; }
    float lo = 1e30f;
    for (int k = 0; k < 8; k++) lo = std::min(lo, shape_turn(o, V3{(k & 1) ? o.pw / 2 : -o.pw / 2, (k & 2) ? o.ph : 0.0f, (k & 4) ? o.pl / 2 : -o.pl / 2}).y);
    return -lo;
}
static V3 shape_world(const Obj& o, const V3& p) {
    const V3 q = shape_turn(o, p);
    const float a = o.yaw * 0.01745329f, fx = sinf(a), fz = cosf(a), rx = fz, rz = -fx;
    return V3{o.x + rx * q.x + fx * q.z, o.y + shape_lift(o) + q.y, o.z + rz * q.x + fz * q.z};
}
static void shape_faces(const Obj& o, std::map<std::string, std::vector<MVtx>>& out) {   // (the 3D view: its texture, lit by a sun)
    auto& dst = out[look_png(o.stex.empty() ? std::string(SHAPE_TEX) : o.stex)];   // (not in the asset cache: "" - its colour only)
    const float sl = sqrtf(0.35f * 0.35f + 0.85f * 0.85f + 0.4f * 0.4f), sun[3] = {0.35f / sl, 0.85f / sl, 0.4f / sl};
    std::vector<std::array<float, 2>> uv;
    for (const auto& P : shape_polys(o)) {
        shape_uv(P, std::max(0.5f, o.stile), std::max(0.5f, o.stile_ln ? o.stile : o.stile_v), uv);
        std::vector<V3> w; for (auto& q : P) w.push_back(shape_world(o, q));
        const V3 n = newell3(w);
        const float k = 0.5f + 0.5f * std::max(0.0f, n.x * sun[0] + n.y * sun[1] + n.z * sun[2]);
        const uint8_t c[3] = {(uint8_t)(o.scol[0] * k), (uint8_t)(o.scol[1] * k), (uint8_t)(o.scol[2] * k)};
        for (size_t i = 1; i + 1 < w.size(); i++)
            for (size_t j : {(size_t)0, i, i + 1}) dst.push_back(MVtx{{w[j].x, w[j].y, w[j].z}, {uv[j][0], uv[j][1]}, {c[0], c[1], c[2], 255}});
    }
}
static TexBatch g_shapes;
// the triangles, as drawn, of the objects karts collide with (obj_floor_ok): the simple ones' (g_pick_tris), pieces',
// houses' and shapes' batches, and the game models drawn last frame (g_drop_draws: scenery such as a whole stock loop,
// custom models; user 2026-12-09: "I still can't click on the loop ... It goes through it"). Made again when the geometry
// was (g_obj_tris_dirty) or the models drawn moved; their floors (facing up or down more than 60 degrees) the grid's.
static std::vector<V3> g_obj_tris;
static bool g_obj_tris_dirty = true;
static void obj_tris_update() {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) { const unsigned char* b = (const unsigned char*)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; } };
    auto ok_obj = [](int k) { return k >= 0 && k < (int)E.trk.objects.size() && obj_floor_ok(E.trk.objects[k]); };
    for (const DropDraw& D : g_drop_draws) { const bool ok = ok_obj(D.obj); mix(&D.m, sizeof D.m); mix(D.model.m, sizeof D.model.m); mix(&ok, 1); }
    static uint64_t was = 0;
    if (!g_obj_tris_dirty && h == was) return;
    was = h; g_obj_tris_dirty = false;
    std::vector<V3> t;
    for (int k = 0; k < (int)g_pick_rng.size() && k < (int)E.trk.objects.size(); k++)
        if (obj_floor_ok(E.trk.objects[k]))
            for (int i = g_pick_rng[k].first; i + 2 < g_pick_rng[k].second; i += 3) { t.push_back(g_pick_tris[i]); t.push_back(g_pick_tris[i + 1]); t.push_back(g_pick_tris[i + 2]); }
    for (const TexBatch* B : {&g_pieces, &g_houses, &g_shapes})
        for (size_t i = 0; i + 8 < B->cpu.size(); i += 9)
            for (int q = 0; q < 3; q++) t.push_back(V3{B->cpu[i + q * 3], B->cpu[i + q * 3 + 1], B->cpu[i + q * 3 + 2]});
    for (const DropDraw& D : g_drop_draws) {
        if (!ok_obj(D.obj) || !D.m) continue;
        const Mesh& m = *D.m; const float* X = D.model.m;
        for (size_t i = 0; i + 2 < m.ci.size(); i += 3) {
            V3 w[3]; bool good = true;
            for (int q = 0; q < 3 && good; q++) {
                const size_t vi = m.ci[i + q]; if (vi * 3 + 2 >= m.cp.size()) { good = false; break; }
                const float* p = &m.cp[vi * 3];
                w[q] = V3{X[0] * p[0] + X[4] * p[1] + X[8] * p[2] + X[12], X[1] * p[0] + X[5] * p[1] + X[9] * p[2] + X[13], X[2] * p[0] + X[6] * p[1] + X[10] * p[2] + X[14]};
            }
            if (good) for (int q = 0; q < 3; q++) t.push_back(w[q]);
        }
    }
    g_obj_tris.swap(t);
    std::vector<V3> f;
    for (size_t i = 0; i + 2 < g_obj_tris.size(); i += 3) {
        const V3 &a = g_obj_tris[i], &b = g_obj_tris[i + 1], &c = g_obj_tris[i + 2];
        const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, nl = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nl > 1e-9f && fabsf(ny) / nl > 0.5f) { f.push_back(a); f.push_back(b); f.push_back(c); }   // (steeper than 60 degrees: a wall)
    }
    floor_index_set(std::move(f));
}

static bool obj_box(const Obj& o, V3 c[8]) {
    const float yr = o.yaw * 0.01745329f, cs = cosf(yr), sn = sinf(yr), fx = sn, fz = cs, lx = fz, lz = -fx;
    M4 m{}; m.m[15] = 1; m.m[12] = o.x; m.m[13] = o.y; m.m[14] = o.z;
    float lo[3], hi[3];
    auto from = [&](const Mesh* me) { for (int k = 0; k < 3; k++) { lo[k] = me->lo[k]; hi[k] = me->hi[k]; } };
    auto axes = [&]() { m.m[0] = lx; m.m[2] = lz; m.m[5] = 1; m.m[8] = fx; m.m[10] = fz; };   // (x: its side, z: its front)
    if (o.type == "plant") {
        const Mesh* me = plant_mesh(o.level, o.atomic); if (!me) return false;
        from(me); m.m[0] = cs * o.scale; m.m[2] = sn * o.scale; m.m[5] = o.scale; m.m[8] = -sn * o.scale; m.m[10] = cs * o.scale;
    } else if (g_real && (o.type == "scenery" || o.type == "breakable")) {
        const bool scen = o.type == "scenery";
        const Mesh* me = scen ? asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(o.atomic)) : asset_mesh(false, o.model);
        if (!me) return false;
        from(me);
        const float k = o.scale, c = cs * k, s2 = sn * k;
        m.m[0] = c; m.m[2] = scen ? s2 : -s2; m.m[5] = k; m.m[8] = scen ? -s2 : s2; m.m[10] = c;
        if (scen) {
            const float mx = (lo[0] + hi[0]) / 2, mz = (lo[2] + hi[2]) / 2;
            m.m[12] -= m.m[0] * mx + m.m[8] * mz; m.m[14] -= m.m[2] * mx + m.m[10] * mz; m.m[13] -= lo[1] * k;
        }
    } else if (o.type == "model" || o.type == "sign" || (o.type == "mover" && !o.file.empty())) {
        const ModelView* mv = obj_view(o);
        if (!mv || !mv->loaded) return false;
        from(&mv->mesh);
        m.m[0] = -cs * o.scale; m.m[2] = sn * o.scale; m.m[5] = o.scale; m.m[8] = sn * o.scale; m.m[10] = cs * o.scale;
        if (o.type == "mover") m.m[13] -= lo[1] * o.scale;
    } else if (o.type == "house" && g_real) {
        house_bounds(o, lo, hi); axes();
    } else if (o.type == "boost" || o.type == "launch") {      // (a pad: its plate, turned about its middle; the rings)
        const float h = std::max(3.0f, o.size);
        lo[0] = -h; lo[1] = -0.5f; lo[2] = -4; hi[0] = h; hi[1] = 0.74f; hi[2] = 4; axes();
    } else if (o.type == "piece" && piece_tpl(o)) {
        lo[0] = -o.pw / 2; lo[1] = 0; lo[2] = -o.pl / 2; hi[0] = o.pw / 2; hi[1] = std::max(1.0f, o.ph); hi[2] = o.pl / 2; axes();
    } else if (o.type == "shape") {                       // (its box, turned over / tipped: the box round it, as trackshape lifts it)
        for (int k = 0; k < 3; k++) { lo[k] = 1e30f; hi[k] = -1e30f; }
        const float lf = shape_lift(o);
        for (int k = 0; k < 8; k++) {
            const V3 q = shape_turn(o, V3{(k & 1) ? o.pw / 2 : -o.pw / 2, (k & 2) ? o.ph : 0.0f, (k & 4) ? o.pl / 2 : -o.pl / 2});
            const float v[3] = {q.x, q.y + lf, q.z};
            for (int c = 0; c < 3; c++) { lo[c] = std::min(lo[c], v[c]); hi[c] = std::max(hi[c], v[c]); }
        }
        axes();
    } else if (const Mesh* me = real_mesh(o)) {           // (Full Models: the game model as the 3D pass draws it - the item barrel
        from(me);                                         //  3 up, a row across; user 2026-12-04: it was picked by an unseen box under it)
        const bool fc = fixed_creature(o), pick = o.type == "item" || o.type == "potion" || o.type == "row";
        const float k = fc ? (o.kind == "frog" ? 20.0f : 1.0f) : o.scale;
        m.m[0] = cs * k; m.m[2] = -sn * k; m.m[5] = k; m.m[8] = sn * k; m.m[10] = cs * k;
        m.m[13] += (pick ? 3 * o.scale : 0.0f) - (fc && o.kind == "frog" ? 5.0f : 0.0f);
        if (o.type == "row") { const float w = (std::clamp(o.count, 2, 6) - 1) / 2.0f * o.spacing / std::max(0.01f, k); lo[0] -= w; hi[0] += w; }
    } else return false;
    if (obj_flippable(o) && o.type != "shape" && (o.roll != 0 || o.pitch != 0)) roll_model(m, o.roll, o.pitch, lo, hi);   // (as drawn)
    for (int k = 0; k < 8; k++) {
        const float p[3] = {(k & 1) ? hi[0] : lo[0], (k & 2) ? hi[1] : lo[1], (k & 4) ? hi[2] : lo[2]};
        c[k] = V3{m.m[0] * p[0] + m.m[4] * p[1] + m.m[8] * p[2] + m.m[12], m.m[1] * p[0] + m.m[5] * p[1] + m.m[9] * p[2] + m.m[13],
                  m.m[2] * p[0] + m.m[6] * p[1] + m.m[10] * p[2] + m.m[14]};
    }
    return true;
}
static const int BOX_FACES[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
// a racing-line split as the game drives it: its points through the exporter's curve (trackroads catmull_open +
// resample_open, every 6 units; user 2026-12-08: "the branch point lines are very angular, does this affect the AI pathing?")
static std::vector<V3> split_curve(const std::vector<V3>& P) { return P.size() < 2 ? P : resample_open(catmull(P, false), 6.0f); }
// the looseness kept beside a line's points (Track.racing_loose, RaceSplit.loose): n the points before a new one at `at`
// (it takes the mean of its neighbours'), or before point `at` goes
static void loose_add(std::vector<float>& L, size_t n, int at, bool closed) {
    L.resize(n, 0.0f);
    if (at < 0 || at > (int)n) return;
    const float a = at > 0 ? L[at - 1] : closed && n ? L[n - 1] : -1.0f, b = at < (int)n ? L[at] : closed && n ? L[0] : -1.0f;
    L.insert(L.begin() + at, a < 0 ? std::max(0.0f, b) : b < 0 ? a : (a + b) / 2);
}
static void loose_del(std::vector<float>& L, size_t n, int at) { L.resize(n, 0.0f); if (at >= 0 && at < (int)n) L.erase(L.begin() + at); }
// a line's looseness band (the AI tool): along the curve C drawn through the points P (closed: round), each sample's
// looseness between the two points it lies between (in plan: the nearest stretch of the points' line)
static std::vector<float> loose_along(const std::vector<V3>& C, const std::vector<V3>& P, const std::vector<float>& L, bool closed) {
    std::vector<float> out(C.size(), 0.0f);
    const int n = (int)P.size();
    if (n < 2) return out;
    for (size_t j = 0; j < C.size(); j++) {
        float bd = 1e30f, v = 0;
        for (int i = 0; i < (closed ? n : n - 1); i++) {
            const V3 &a = P[i], &b = P[(i + 1) % n];
            const float vx = b.x - a.x, vz = b.z - a.z, l2 = vx * vx + vz * vz;
            const float t = l2 > 1e-9f ? std::clamp(((C[j].x - a.x) * vx + (C[j].z - a.z) * vz) / l2, 0.0f, 1.0f) : 0.0f;
            const float d = hypotf(a.x + vx * t - C[j].x, a.z + vz * t - C[j].z) + 0.3f * fabsf(a.y + (b.y - a.y) * t - C[j].y);
            if (d < bd) {
                bd = d;
                const float la = i < (int)L.size() ? L[i] : 0.0f, lb = (i + 1) % n < (int)L.size() ? L[(i + 1) % n] : 0.0f;
                v = la + (lb - la) * t;
            }
        }
        out[j] = v;
    }
    return out;
}
static uint32_t line_corner_col(const std::vector<V3>& c, int i) {   // ai_corner_col's colours along an open line
    const int n = (int)c.size(); if (n < 3) return 0x50E070FFu;
    const int a0 = std::max(0, i - 3), a1 = std::min(n - 1, i + 3);
    if (a0 == i || a1 == i) return 0x50E070FFu;
    const float h0 = atan2f(c[i].x - c[a0].x, c[i].z - c[a0].z), h1 = atan2f(c[a1].x - c[i].x, c[a1].z - c[i].z);
    float dh = fabsf(h1 - h0); if (dh > 3.14159265f) dh = 6.2831853f - dh;
    const float len = hypotf(c[a1].x - c[a0].x, c[a1].z - c[a0].z), r = dh > 1e-4f ? 0.5f * len / dh : 1e9f;
    return r < 30 ? 0xF04040FFu : r < 60 ? 0xF09030FFu : r < 120 ? 0xF0E040FFu : 0x50E070FFu;
}
static uint32_t ai_corner_col(const RoadN& A, int i) {   // the AI tool: green straight, yellow bend, orange tight, red sharp
    const int n = A.n; if (n < 3) return 0x50E070FFu;
    const int a0 = A.closed ? (i - 3 + n) % n : std::max(0, i - 3), a1 = A.closed ? (i + 3) % n : std::min(n - 1, i + 3);
    const float h0 = atan2f(A.c[i].x - A.c[a0].x, A.c[i].z - A.c[a0].z), h1 = atan2f(A.c[a1].x - A.c[i].x, A.c[a1].z - A.c[i].z);
    float dh = fabsf(h1 - h0); if (dh > 3.14159265f) dh = 6.2831853f - dh;
    const float len = hypotf(A.c[a1].x - A.c[a0].x, A.c[a1].z - A.c[a0].z), r = dh > 1e-4f ? 0.5f * len / dh : 1e9f;   // (the two chords' middles are half the span apart)
    return r < 30 ? 0xF04040FFu : r < 60 ? 0xF09030FFu : r < 120 ? 0xF0E040FFu : 0x50E070FFu;
}
// pits cut the roads in the view as in the game (pitshape.cut_cell): flat triangles under a pit's outline clipped
// along it (Sutherland-Hodgman against its convex parts; what is inside is left out)
static void clip_half(const std::vector<MVtx>& in, const std::array<float, 2>& a, const std::array<float, 2>& b, bool left, std::vector<MVtx>& out) {
    out.clear();
    auto side = [&](const MVtx& p) { const float s = (b[0] - a[0]) * (p.p[2] - a[1]) - (b[1] - a[1]) * (p.p[0] - a[0]); return left ? s : -s; };
    for (size_t i = 0; i < in.size(); i++) {
        const MVtx& P = in[i]; const MVtx& Q = in[(i + 1) % in.size()];
        const float sp = side(P), sq = side(Q);
        if (sp >= 0) out.push_back(P);
        if ((sp >= 0) != (sq >= 0)) {
            const float t = sp / (sp - sq); MVtx m;
            for (int k = 0; k < 3; k++) m.p[k] = P.p[k] + (Q.p[k] - P.p[k]) * t;
            for (int k = 0; k < 2; k++) m.uv[k] = P.uv[k] + (Q.uv[k] - P.uv[k]) * t;
            for (int k = 0; k < 4; k++) m.c[k] = uint8_t(P.c[k] + (Q.c[k] - P.c[k]) * t + 0.5f);
            out.push_back(m);
        }
    }
}
static void pit_cut_view(std::vector<MVtx>& v, const std::vector<Hazard>& hz) {
    struct PC { float x0, z0, x1, z1, y; std::vector<std::vector<std::array<float, 2>>> parts; };
    std::vector<PC> pits;
    for (const Hazard& h : hz) {
        if (h.kind) continue;
        const auto P = pit_outline(h); PC c{1e30f, 1e30f, -1e30f, -1e30f, h.y, pit_parts(P)};
        for (auto& p : P) { c.x0 = std::min(c.x0, p[0]); c.z0 = std::min(c.z0, p[1]); c.x1 = std::max(c.x1, p[0]); c.z1 = std::max(c.z1, p[1]); }
        pits.push_back(std::move(c));
    }
    if (pits.empty() || v.size() < 3) return;
    std::vector<MVtx> out; out.reserve(v.size());
    std::vector<std::vector<MVtx>> pieces, next; std::vector<MVtx> a, b;
    for (size_t i = 0; i + 2 < v.size(); i += 3) {
        const MVtx* T = &v[i];
        float x0 = std::min({T[0].p[0], T[1].p[0], T[2].p[0]}), x1 = std::max({T[0].p[0], T[1].p[0], T[2].p[0]});
        float z0 = std::min({T[0].p[2], T[1].p[2], T[2].p[2]}), z1 = std::max({T[0].p[2], T[1].p[2], T[2].p[2]});
        const float ym = (T[0].p[1] + T[1].p[1] + T[2].p[1]) / 3;
        const float ex = T[1].p[0] - T[0].p[0], ey = T[1].p[1] - T[0].p[1], ez = T[1].p[2] - T[0].p[2];
        const float fx = T[2].p[0] - T[0].p[0], fy = T[2].p[1] - T[0].p[1], fz = T[2].p[2] - T[0].p[2];
        const float nx = ey * fz - ez * fy, ny = ez * fx - ex * fz, nz = ex * fy - ey * fx;
        const bool flat = std::fabs(ny) > 0.5f * std::sqrt(nx * nx + ny * ny + nz * nz) + 1e-12f;
        bool hit = false;
        if (flat) for (auto& p : pits) hit |= x1 > p.x0 && x0 < p.x1 && z1 > p.z0 && z0 < p.z1 && std::fabs(ym - p.y) < 8;
        if (!hit) { out.insert(out.end(), T, T + 3); continue; }
        pieces.assign(1, std::vector<MVtx>(T, T + 3));
        for (auto& p : pits) {
            if (!(x1 > p.x0 && x0 < p.x1 && z1 > p.z0 && z0 < p.z1 && std::fabs(ym - p.y) < 8)) continue;
            for (auto& part : p.parts) {
                next.clear();
                for (auto& pc : pieces) {
                    std::vector<MVtx> cur = pc;
                    for (size_t e = 0; e < part.size() && cur.size() >= 3; e++) {
                        clip_half(cur, part[e], part[(e + 1) % part.size()], false, a);
                        if (a.size() >= 3) next.push_back(a);
                        clip_half(cur, part[e], part[(e + 1) % part.size()], true, b);
                        cur.swap(b);
                    }
                }
                pieces.swap(next);
            }
        }
        for (auto& pc : pieces) for (size_t k = 1; k + 1 < pc.size(); k++) { out.push_back(pc[0]); out.push_back(pc[k]); out.push_back(pc[k + 1]); }
    }
    v.swap(out);
}
static void road_geometry(std::vector<MVtx>& tris, std::vector<LVtx>& lines) {
    const Net& N = E.net;
    g_road_tex.clear(); g_ztris.clear(); g_plain_tex.clear();
    if (g_ai_view && !N.R.empty() && (N.R[0].race || N.R[0].hidden)) {   // the AI tool: the racing line, its branches
        auto draw = [&](const RoadN& A, bool race) {
            for (int i = 0; i < A.segs; i++) {
                const int j = A.seg_end(i);
                const uint32_t c = race && g_ai_curv ? ai_corner_col(A, i) : race ? 0x9FE8FFFFu : 0x40D0FFFFu;
                for (float off : {-0.7f, 0.0f, 0.7f}) {
                    const V3 p = A.at(i, 0, off, 0.6f), q = A.at(j, 0, off, 0.6f);
                    line(lines, p.x, p.y, p.z, q.x, q.y, q.z, c);
                }
                if (i % 16 == 8 && i + 3 < A.n + (A.closed ? 3 : 0)) {   // its direction
                    V3 f = A.at((i + 3) % A.n, 0, 0, 0.6f), s1 = A.at(i, 0, 4, 0.6f), s2 = A.at(i, 0, -4, 0.6f);
                    line(lines, s1.x, s1.y, s1.z, f.x, f.y, f.z, 0xFFFFFFFFu); line(lines, s2.x, s2.y, s2.z, f.x, f.y, f.z, 0xFFFFFFFFu);
                }
            }
        };
        draw(N.R[0], true);
        for (const Branch& br : N.branches()) if (br.r >= 0 && br.r < (int)N.R.size()) draw(N.R[br.r], false);
    }
    for (int a = 0; a < (int)N.R.size(); a++) {
        const RoadN& A = N.R[a];
        if (A.hidden) {                                  // the race route that is no road: only the racing line, dashed
            for (int i = 0; i < A.segs; i++) {
                const int j = A.seg_end(i);
                if ((i / 3) % 2 == 0 && g_view.racing) line(lines, A.c[i].x, A.c[i].y + 0.3f, A.c[i].z, A.c[j].x, A.c[j].y + 0.3f, A.c[j].z, 0x9FE8FFFFu);
                if (i % 16 == 8 && g_view.arrows) {      // its direction
                    V3 f = A.at((i + 3) % A.n, 0, 0, 0.3f), s1 = A.at(i, 0, 4, 0.3f), s2 = A.at(i, 0, -4, 0.3f);
                    line(lines, s1.x, s1.y, s1.z, f.x, f.y, f.z, 0xFFE060FFu); line(lines, s2.x, s2.y, s2.z, f.x, f.y, f.z, 0xFFE060FFu);
                }
            }
            continue;
        }
        // this road's look (Real models: textured when the cache has its textures)
        const std::string lk = A.index >= 0 && A.index < (int)E.trk.roads.size() && !E.trk.roads[A.index].look.empty() ? E.trk.roads[A.index].look : E.trk.look;
        const Theme* lt = g_real ? theme_of(lk.empty() ? "suburbs" : lk) : nullptr;
        std::string tp[3]; for (int q = 0; q < 3; q++) tp[q] = lt ? look_png(lt->look[q]) : "";
        const bool trail = A.index >= 0 && A.index < (int)E.trk.roads.size() && E.trk.roads[A.index].trail;
        float tuv[2][2] = {{lt ? lt->uv[0][0] : 1, lt ? lt->uv[0][1] : 1}, {lt ? lt->uv[1][0] : 1, lt ? lt->uv[1][1] : 1}};
        if (lt && trail) {                                // a trail (trackbuild.apply_looks): the dirt road, the ground on its verge
            const bool gen = lt->look[0].rfind("tt_", 0) == 0;
            tp[0] = look_png(gen ? std::string(TRAIL_TEX) : lt->look[0]);
            if (gen) { tuv[0][0] = 1.5f; tuv[0][1] = 2.25f; }
            const std::string gk = !E.trk.ground_look.empty() ? E.trk.ground_look : !E.trk.look.empty() ? E.trk.look : "suburbs";
            const Theme* gt = theme_of(gk);
            tp[1] = gt ? look_png(gt->look[3]) : "";
            tuv[1][0] = tuv[1][1] = 0.75f;
        }
        float wuv[2] = {lt ? lt->uv[2][0] : 1, lt ? lt->uv[2][1] : 1};
        if (lt && A.index >= 0 && A.index < (int)E.trk.roads.size()) {   // its own textures (trackbuild LOOK_UV scales)
            static const float LUV[3][2] = {{1.5f, 2.25f}, {0.75f, 0.75f}, {2.0f, 1.0f}};
            const Road& src = E.trk.roads[A.index];
            for (int q = 0; q < 3; q++) if (!src.tex[q].empty()) {
                tp[q] = look_png(src.tex[q]);
                if (q < 2) { tuv[q][0] = LUV[q][0]; tuv[q][1] = LUV[q][1]; } else { wuv[0] = LUV[2][0]; wuv[1] = LUV[2][1]; }
            }
        }
        const bool tsq = !(A.index >= 0 && A.index < (int)E.trk.roads.size() && E.trk.roads[A.index].tex_stretch);
        if (tsq && lt) for (int q = 0; q < 2; q++) tuv[q][0] = tuv[q][1];   // (square: u scaled as v, trackbuild.apply_looks)
        if (A.index >= 0 && A.index < (int)E.trk.roads.size()) {   // its textures' sizes (trackbuild tex_size)
            const Road& src = E.trk.roads[A.index];
            for (int q = 0; q < 2; q++) { tuv[q][0] /= src.tsize[q][0]; tuv[q][1] /= src.tsize[q][1]; }
            wuv[0] /= src.tsize[2][0]; wuv[1] /= src.tsize[2][1];
        }
        auto edge = [&](int k, int s) { return N.snap(a, k, A.at(k, s, A.rd[k][s]), false, true); };
        auto outer = [&](int k, int s) { return N.snap(a, k, A.at(k, s, A.vg[k][s], A.rise[k][s] * VERGE_RISE), true, true); };
        auto wfoot = [&](int k, int s) {                 // the walls' foot: moved in (Road.wall_in) onto the edge's or the road's surface
            const float d = std::max(0.0f, A.vg[k][s] - A.win), rd = A.rd[k][s];
            const float f = A.vg[k][s] > rd + 1e-3f ? std::clamp((d - rd) / (A.vg[k][s] - rd), 0.0f, 1.0f) : 0.0f;
            return N.snap(a, k, A.at(k, s, d, A.rise[k][s] * VERGE_RISE * f), d > rd, true);
        };
        const bool active = A.index == E.road && N.R.size() > 1;
        float run[2] = {0, 0};                           // (fences: along each side so far)
        for (int i = 0; i < A.segs; i++) {
            if (A.gap[i]) continue;                      // a jump: no road
            const int j = A.seg_end(i);
            const V3 Li = edge(i, 0), Lj = edge(j, 0), Ri = edge(i, 1), Rj = edge(j, 1);
            const V3 lvi = outer(i, 0), lvj = outer(j, 0), rvi = outer(i, 1), rvj = outer(j, 1);
            const float va = A.arc[i] / 36.0f, vb = (j ? A.arc[j] : A.arc[i] + std::hypot(A.c[j].x - A.c[i].x, A.c[j].z - A.c[i].z)) / 36.0f;
            {   // (across: square - in the units along, centred on the road; "tex_stretch": once across: trackroads quads)
                const float ur0 = tsq ? 0.5f - A.rd[i][1] / 36.0f : 0, ur1 = tsq ? 0.5f - A.rd[j][1] / 36.0f : 0;
                const float ul0 = tsq ? 0.5f + A.rd[i][0] / 36.0f : 1, ul1 = tsq ? 0.5f + A.rd[j][0] / 36.0f : 1;
                const float wl0 = tsq ? std::max(0.0f, A.vg[i][0] - A.rd[i][0]) / 12.0f : 1, wl1 = tsq ? std::max(0.0f, A.vg[j][0] - A.rd[j][0]) / 12.0f : 1;
                const float wr0 = tsq ? std::max(0.0f, A.vg[i][1] - A.rd[i][1]) / 12.0f : 1, wr1 = tsq ? std::max(0.0f, A.vg[j][1] - A.rd[j][1]) / 12.0f : 1;
                const float ru[4][2] = {{ur0, va}, {ur1, vb}, {ul1, vb}, {ul0, va}}, gl[4][2] = {{0, va * 3}, {0, vb * 3}, {wl1, vb * 3}, {wl0, va * 3}}, gr[4][2] = {{wr0, va * 3}, {wr1, vb * 3}, {0, vb * 3}, {0, va * 3}};
                if (!tp[0].empty()) quad_uv(g_road_tex[tp[0]], Ri, Rj, Lj, Li, ru, tuv[0][0], tuv[0][1]); else quad(tris, Ri, Rj, Lj, Li, trail ? 0x8E7454FFu : 0x6A6A72FFu);
                if (!tp[1].empty()) { quad_uv(g_road_tex[tp[1]], Li, Lj, lvj, lvi, gl, tuv[1][0], tuv[1][1]); quad_uv(g_road_tex[tp[1]], rvi, rvj, Rj, Ri, gr, tuv[1][0], tuv[1][1]); }
                else { quad(tris, Li, Lj, lvj, lvi, 0x5C8C40FFu); quad(tris, rvi, rvj, Rj, Ri, 0x5C8C40FFu); }
            }
            // walls (cut where another road joins); a side shared with another part close by is stone grey
            for (int s = 0; s < 2; s++) {
                const V3 P = A.win > 0 ? wfoot(i, s) : (s ? rvi : lvi), Q = A.win > 0 ? wfoot(j, s) : (s ? rvj : lvj);
                const uint32_t wc = (A.vg[i][s] < A.verge - 0.01f || A.vg[j][s] < A.verge - 0.01f) ? 0x8A8A94FFu : 0xA05A40FFu;
                for (auto& [t0, t1] : A.walls[s][i]) {
                    V3 p0 = lerp3(P, Q, t0), p1 = lerp3(P, Q, t1), u0 = p0, u1 = p1; u0.y += WALL_H; u1.y += WALL_H;
                    if (!A.tunnel[i] && i < (int)A.wstyle.size() && A.wstyle[i]) {   // a fence / rail / barrier in its place
                        const float ln = std::hypot(p1.x - p0.x, p1.z - p0.z);
                        if (ln < 1e-4f) continue;
                        float nx = -(p1.z - p0.z) / ln, nz = (p1.x - p0.x) / ln;
                        if ((A.c[i].x - p0.x) * nx + (A.c[i].z - p0.z) * nz < 0) { nx = -nx; nz = -nz; }
                        fence_piece(tris, A.wstyle[i], p0, p1, nx, nz, run[s]);
                        run[s] += ln;
                        continue;
                    }
                    if (A.tunnel[i]) { u0.y = lerp3(A.c[i], A.c[j], t0).y + TUNNEL_H; u1.y = lerp3(A.c[i], A.c[j], t1).y + TUNNEL_H; }
                    if (!tp[2].empty() && !A.tunnel[i]) {
                        const float w0 = (va + (vb - va) * t0) * 3.6f, w1 = (va + (vb - va) * t1) * 3.6f;
                        const float wu[4][2] = {{w0, 1}, {w1, 1}, {w1, 0}, {w0, 0}};
                        quad_uv(g_road_tex[tp[2]], p0, p1, u1, u0, wu, wuv[0], wuv[1]);
                    } else quad(tris, p0, p1, u1, u0, A.tunnel[i] ? 0x8A8A94FFu : wc);
                }
            }
            if (A.tunnel[i]) {                           // the roof, see-through (the road below shows)
                quad(tris, A.at(i, 0, A.vg[i][0], TUNNEL_H), A.at(j, 0, A.vg[j][0], TUNNEL_H), A.at(j, 1, A.vg[j][1], TUNNEL_H), A.at(i, 1, A.vg[i][1], TUNNEL_H), 0x9A9AA460u);
                V3 l0 = A.at(i, 0, A.vg[i][0], TUNNEL_H), l1 = A.at(j, 0, A.vg[j][0], TUNNEL_H), r0 = A.at(i, 1, A.vg[i][1], TUNNEL_H), r1 = A.at(j, 1, A.vg[j][1], TUNNEL_H);
                line(lines, l0.x, l0.y, l0.z, l1.x, l1.y, l1.z, 0xC8C8D0FFu); line(lines, r0.x, r0.y, r0.z, r1.x, r1.y, r1.z, 0xC8C8D0FFu);
            }
            if (A.raised[i]) {                           // a raised part's deck (trackroads decks): bottom and sides
                const bool op = !A.open.empty() && A.open[i];   // (no walls: the sides only up to the road, user 2026-12-04
                const float d = -DECK, o = 0.3f, top = op ? 0.0f : VERGE_RISE + WALL_H;   //  "No walls" roads got grey walls)
                quad(tris, A.at(i, 1, A.vg[i][1] + o, d), A.at(j, 1, A.vg[j][1] + o, d), A.at(j, 0, A.vg[j][0] + o, d), A.at(i, 0, A.vg[i][0] + o, d), 0x6E6E76FFu);
                for (int s = 0; s < 2; s++)
                    quad(tris, A.at(i, s, A.vg[i][s] + o, top), A.at(j, s, A.vg[j][s] + o, top), A.at(j, s, A.vg[j][s] + o, d), A.at(i, s, A.vg[i][s] + o, d), 0x7A7A82FFu);
            }
            V3 a0 = Li, b0 = Lj, d0 = Ri, e0 = Rj; a0.y += 0.05f; b0.y += 0.05f; d0.y += 0.05f; e0.y += 0.05f;
            line(lines, a0.x, a0.y, a0.z, b0.x, b0.y, b0.z, 0xF0F0F0FFu); line(lines, d0.x, d0.y, d0.z, e0.x, e0.y, e0.z, 0xF0F0F0FFu);
            if (active && g_view.racing) { V3 c0 = A.c[i], c1 = A.c[j]; line(lines, c0.x, c0.y + 0.15f, c0.z, c1.x, c1.y + 0.15f, c1.z, 0x60D0FFFFu); }
            if (g_view.arrows && i % 16 == 8 && i + 3 < A.n + (A.closed ? 3 : 0)) {   // direction arrows
                V3 f = A.at((i + 3) % A.n, 0, 0, 0.1f), s1 = A.at(i, 0, 4, 0.1f), s2 = A.at(i, 0, -4, 0.1f);
                line(lines, s1.x, s1.y, s1.z, f.x, f.y, f.z, 0xFFE060FFu); line(lines, s2.x, s2.y, s2.z, f.x, f.y, f.z, 0xFFE060FFu);
            }
        }
        for (auto& J : A.jumps) {                        // jumps: the flight (dashed), a launch pad (purple), its aim point
            Flight F = jump_flight(A, J);
            const uint32_t fc = F.reaches ? 0xFFE060FFu : 0xFF6040FFu;
            for (size_t q = 0; q + 1 < F.path.size(); q += 2) line(lines, F.path[q].x, F.path[q].y + 1, F.path[q].z, F.path[q + 1].x, F.path[q + 1].y + 1, F.path[q + 1].z, fc);
            if (F.pad >= 0) {
                const int k = F.pad, k2 = A.nxt(k);
                quad(tris, A.at(k, 1, A.rd[k][1] * 0.8f, 0.1f), A.at(k2, 1, A.rd[k2][1] * 0.8f, 0.1f), A.at(k2, 0, A.rd[k2][0] * 0.8f, 0.1f), A.at(k, 0, A.rd[k][0] * 0.8f, 0.1f),
                     F.speed_pad ? 0x3080F0FFu : 0xB040E0FFu);
            }
            if (F.pad >= 0 && !F.speed_pad) {
                const V3& m = F.aim;
                line(lines, m.x - 3, m.y, m.z, m.x + 3, m.y, m.z, 0xD060FFFFu); line(lines, m.x, m.y - 3, m.z, m.x, m.y + 3, m.z, 0xD060FFFFu);
                line(lines, m.x, m.y, m.z - 3, m.x, m.y, m.z + 3, 0xD060FFFFu);
            }
        }
        for (int e : A.caps) {                           // an open end that joins nothing: a wall across it
            V3 pr[4] = {outer(e, 0), edge(e, 0), edge(e, 1), outer(e, 1)};
            for (int k = 0; k < 3; k++) { V3 u0 = pr[k], u1 = pr[k + 1]; u0.y += WALL_H; u1.y += WALL_H; quad(tris, pr[k], pr[k + 1], u1, u0, 0xA05A40FFu); }
        }
    }
    for (auto& rm : N.rooms) {                           // rooms: the floor (a fan) and the walls round it, open where roads come in
        auto P = [&](int q) { auto& p = rm.poly[q % rm.sides]; return V3{p.first, rm.y, p.second}; };
        const V3 C{rm.x, rm.y, rm.z};
        for (int q = 0; q < rm.sides; q++) quad(tris, C, P(q), P(q + 1), P(q + 1), 0x6A6A72FFu);
        for (int q = 0; q < rm.sides; q++) {
            V3 A = P(q), B = P(q + 1);
            for (auto& [t0, t1] : rm.walls[q]) {
                V3 p0 = lerp3(A, B, t0), p1 = lerp3(A, B, t1), u0 = p0, u1 = p1; u0.y += WALL_H; u1.y += WALL_H;
                quad(tris, p0, p1, u1, u0, 0xA05A40FFu);
            }
            V3 a0 = A, b0 = B; a0.y += 0.05f; b0.y += 0.05f; line(lines, a0.x, a0.y, a0.z, b0.x, b0.y, b0.z, 0xF0F0F0FFu);
        }
    }
    pit_cut_view(tris, E.trk.hazards);                    // (the roads so far: cut where pits are)
    for (auto& kv : g_road_tex) pit_cut_view(kv.second, E.trk.hazards);
    for (auto& h : E.trk.hazards) {                       // hazards: a pit's shaft (walls, bottom, fog: trackbuild.pit_models), a spin patch
        const float r = std::clamp(h.radius, HAZ_MIN, HAZ_MAX);
        if (h.kind == 0) {
            const auto P = pit_outline(h); const int n = (int)P.size();
            const float dep = std::max(h.depth, h.bottom ? h.bottom_depth : 0.0f);
            auto fog_at = [&](float d) { return h.fog ? 1.0f - h.fog_dark * std::clamp((d - h.fog_from) / std::max(0.5f, dep - h.fog_from), 0.0f, 1.0f) : 1.0f; };
            const std::string wp = g_real && (h.fog || !h.wall_tex.empty()) ? look_png(h.wall_tex.empty() ? std::string(SHAPE_TEX) : h.wall_tex) : "";
            const int bands = h.fog ? std::max(1, (int)std::ceil(dep / 4)) : 1;
            float run = 0;
            for (int k = 0; k < n; k++) {
                const auto& a = P[k]; const auto& b = P[(k + 1) % n]; const float L = std::hypot(b[0] - a[0], b[1] - a[1]);
                for (int q = 0; q < bands; q++) {
                    const float d0 = dep * q / bands, d1 = dep * (q + 1) / bands;
                    const V3 c[4] = {{a[0], h.y + 0.02f - d0, a[1]}, {b[0], h.y + 0.02f - d0, b[1]}, {b[0], h.y + 0.02f - d1, b[1]}, {a[0], h.y + 0.02f - d1, a[1]}};
                    const float fd[4] = {fog_at(d0), fog_at(d0), fog_at(d1), fog_at(d1)};
                    if (!wp.empty()) {
                        auto& dst = g_road_tex[wp];
                        const float uv[4][2] = {{run, d0}, {run + L, d0}, {run + L, d1}, {run, d1}};
                        MVtx m[4];
                        for (int i = 0; i < 4; i++) { const uint8_t g = uint8_t(200 * fd[i]); m[i] = MVtx{{c[i].x, c[i].y, c[i].z}, {uv[i][0] / (10 * h.wall_sz[0]), uv[i][1] / (10 * h.wall_sz[1])}, {g, g, g, 255}}; }
                        for (int i : {0, 1, 2, 0, 2, 3}) dst.push_back(m[i]);
                    } else {
                        const float f = fog_at((d0 + d1) / 2);
                        const uint32_t g = uint32_t(0x8A * f), gb = uint32_t(0x94 * f);
                        quad(tris, c[0], c[1], c[2], c[3], (g << 24) | (g << 16) | (gb << 8) | 0xFFu);
                    }
                }
                run += L;
            }
            const auto T = poly_tris(P);
            {   // its bottom (its own: textured; else the shaft's end, black)
                const float by = h.y - (h.bottom ? h.bottom_depth : h.depth);
                const std::string bp = g_real && h.bottom ? look_png(h.bottom_tex.empty() ? std::string("r02_forest:for_riverbed") : h.bottom_tex) : "";
                const uint8_t g = uint8_t(200 * fog_at(h.bottom ? h.bottom_depth : h.depth));
                for (auto& t : T) {
                    if (!bp.empty()) {
                        auto& dst = g_road_tex[bp];
                        for (int i : {0, 2, 1}) dst.push_back(MVtx{{P[t[i]][0], by, P[t[i]][1]}, {P[t[i]][0] / (10 * h.bottom_sz[0]), P[t[i]][1] / (10 * h.bottom_sz[1])}, {g, g, g, 255}});
                    } else {
                        const V3 A{P[t[0]][0], by, P[t[0]][1]}, B{P[t[1]][0], by, P[t[1]][1]}, C{P[t[2]][0], by, P[t[2]][1]};
                        const uint32_t bc = h.bottom ? ((uint32_t(0x50 * g / 200) << 24) | (uint32_t(0x48 * g / 200) << 16) | (uint32_t(0x40 * g / 200) << 8) | 0xFF) : 0x101014FFu;
                        quad(tris, A, C, B, B, bc);
                    }
                }
            }
            if (h.fog && h.fog_dark > 0.01f) {             // the dark fog: see-through black layers down the shaft
                const float al = 1.0f - std::pow(1.0f - std::min(0.99f, h.fog_dark), 1.0f / 8), top = std::min(h.fog_from, dep - 0.5f);
                for (int L = 0; L < 8; L++) {
                    const float y = h.y - (top + (dep - 0.3f - top) * (L + 1) / 8);
                    for (auto& t : T) quad_a(g_ztris, V3{P[t[0]][0], y, P[t[0]][1]}, V3{P[t[2]][0], y, P[t[2]][1]}, V3{P[t[1]][0], y, P[t[1]][1]}, V3{P[t[1]][0], y, P[t[1]][1]}, uint32_t(255 * al));
                }
            }
        } else if (g_real && !h.tex.empty() && !look_png(h.tex).empty()) {   // a spin patch with a texture of its own
            auto& dst = g_road_tex[look_png(h.tex)]; const float y = h.y + 0.1f;
            const float c[4][2] = {{h.x - r, h.z - r}, {h.x + r, h.z - r}, {h.x + r, h.z + r}, {h.x - r, h.z + r}};
            for (int i : {0, 2, 1, 0, 3, 2}) dst.push_back(MVtx{{c[i][0], y, c[i][1]}, {c[i][0] / (8 * h.tex_sz[0]), c[i][1] / (8 * h.tex_sz[1])}, {200, 200, 200, 255}});
        } else if (!worked_by(h.mid).empty()) {          // off until a lever / breakable turns it on: no stripes in the game
            const float y = h.y + 0.15f;
            for (int q = 0; q < 4; q++) {
                const float a0[2] = {q == 0 || q == 3 ? -r : r, q < 2 ? -r : r}, a1[2] = {q == 0 || q == 1 ? r : -r, q == 0 || q == 3 ? -r : r};
                for (int s2 = 0; s2 < 8; s2 += 2)
                    line(lines, h.x + a0[0] + (a1[0] - a0[0]) * s2 / 8, y, h.z + a0[1] + (a1[1] - a0[1]) * s2 / 8,
                         h.x + a0[0] + (a1[0] - a0[0]) * (s2 + 1) / 8, y, h.z + a0[1] + (a1[1] - a0[1]) * (s2 + 1) / 8, 0xC83228FFu);
            }
        } else
            for (int q = 0; q < 4; q++) {
                float x0 = h.x - r + 2 * r * q / 4, x1 = h.x - r + 2 * r * (q + 1) / 4;
                quad(tris, V3{x0, h.y + 0.1f, h.z - r}, V3{x1, h.y + 0.1f, h.z - r}, V3{x1, h.y + 0.1f, h.z + r}, V3{x0, h.y + 0.1f, h.z + r}, (q & 1) ? 0xF0F0F0FFu : 0xC83228FFu);
            }
    }
    g_road_plain.clear();                                 // (the roads so far: the Collision tint tests them)
    for (size_t i = 0; i + 2 < tris.size(); i += 3)
        if (tris[i].c[3] == 255 && tris[i + 1].c[3] == 255 && tris[i + 2].c[3] == 255)
            for (int k = 0; k < 3; k++) g_road_plain.push_back(V3{tris[i + k].p[0], tris[i + k].p[1], tris[i + k].p[2]});
    if (E.trk.spawn_on) {                                 // the Test's start flag: a pole, a green flag, an arrow the way it faces
        const float* s = E.trk.spawn; const float a = s[3] * 0.01745329f, fx = sinf(a), fz = cosf(a);
        line(lines, s[0], s[1], s[2], s[0], s[1] + 9, s[2], 0xF0F0F0FFu);
        quad(tris, V3{s[0], s[1] + 9, s[2]}, V3{s[0] + fx * 5, s[1] + 7.5f, s[2] + fz * 5}, V3{s[0] + fx * 5, s[1] + 7.5f, s[2] + fz * 5}, V3{s[0], s[1] + 6, s[2]}, 0x30D050FFu);
        quad(tris, V3{s[0], s[1] + 6, s[2]}, V3{s[0] + fx * 5, s[1] + 7.5f, s[2] + fz * 5}, V3{s[0] + fx * 5, s[1] + 7.5f, s[2] + fz * 5}, V3{s[0], s[1] + 9, s[2]}, 0x30D050FFu);
        line(lines, s[0], s[1] + 0.4f, s[2], s[0] + fx * 12, s[1] + 0.4f, s[2] + fz * 12, 0x30D050FFu);
        line(lines, s[0] + fx * 12, s[1] + 0.4f, s[2] + fz * 12, s[0] + fx * 9 + fz * 2, s[1] + 0.4f, s[2] + fz * 9 - fx * 2, 0x30D050FFu);
        line(lines, s[0] + fx * 12, s[1] + 0.4f, s[2] + fz * 12, s[0] + fx * 9 - fz * 2, s[1] + 0.4f, s[2] + fz * 9 + fx * 2, 0x30D050FFu);
    }
    g_pick_tris.clear(); g_pick_rng.assign(E.trk.objects.size(), {0, 0});
    for (const Obj& o : E.trk.objects) {                   // placed objects (as the exporter places them)
        if (!view_shows(o)) continue;                      // (View menu)
        struct PickKeep {                                  // (its triangles kept for picking, whichever way it ends)
            const std::vector<MVtx>& t; size_t b; int k;
            ~PickKeep() { const int s0 = (int)g_pick_tris.size();
                          for (size_t i = b; i < t.size(); i++) g_pick_tris.push_back(V3{t[i].p[0], t[i].p[1], t[i].p[2]});
                          g_pick_rng[k] = {s0, (int)g_pick_tris.size()}; }
        } pick_keep{tris, tris.size(), (int)(&o - &E.trk.objects[0])};
        auto cube = [&](V3 c, float hx, float hy, float hz2, uint32_t col) {
            V3 p[8]; for (int k = 0; k < 8; k++) p[k] = V3{c.x + ((k & 1) ? hx : -hx), c.y + ((k & 2) ? hy : -hy), c.z + ((k & 4) ? hz2 : -hz2)};
            const int f[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
            for (auto& q : f) quad(tris, p[q[0]], p[q[1]], p[q[2]], p[q[3]], col);
        };
        const float yr = o.yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr), lx = fz, lz = -fx;
        if (o.type == "finish" || o.type == "checkpoint") {   // two posts and a banner across, a line on the ground
            const bool fin = o.type == "finish"; float bx, by, bz, bup; gate_box(o, &bx, &by, &bz, &bup);
            const float hw = bx, H = 10, cwid = 2 * hw;
            {   // its trigger box (racers count through it), as lines
                V3 c[8];
                for (int q = 0; q < 8; q++) {
                    const float a = (q & 1) ? hw : -hw, b = (q & 4) ? bz : -bz, yy = o.y + bup + ((q & 2) ? by : -by);
                    c[q] = V3{o.x + lx * a + fx * b, yy, o.z + lz * a + fz * b};
                }
                const int ed[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                for (auto& e2 : ed) line(lines, c[e2[0]].x, c[e2[0]].y, c[e2[0]].z, c[e2[1]].x, c[e2[1]].y, c[e2[1]].z, fin ? 0xFFE060FFu : 0x60A0FFFFu);
            }
            const uint32_t pc = fin ? 0xE8E8E8FFu : 0x3070E0FFu;
            cube(V3{o.x + lx * hw, o.y + H / 2, o.z + lz * hw}, 0.5f, H / 2, 0.5f, pc);
            cube(V3{o.x - lx * hw, o.y + H / 2, o.z - lz * hw}, 0.5f, H / 2, 0.5f, pc);
            const int nseg = std::max(2, (int)(cwid / 4));
            for (int q = 0; q < nseg; q++) {
                const float a = -hw + cwid * q / nseg, b = -hw + cwid * (q + 1) / nseg;
                const uint32_t c = fin ? ((q & 1) ? 0x101010FFu : 0xF0F0F0FFu) : ((q & 1) ? 0x2050B0FFu : 0x60A0FFFFu);
                const V3 p0{o.x + lx * a, o.y + H - 2, o.z + lz * a}, p1{o.x + lx * b, o.y + H - 2, o.z + lz * b};
                const V3 p2{p1.x, o.y + H, p1.z}, p3{p0.x, o.y + H, p0.z};
                quad(tris, p0, p1, p2, p3, c); quad(tris, p3, p2, p1, p0, c);
                const V3 g0{o.x + lx * a - fx * 0.6f, o.y + 0.15f, o.z + lz * a - fz * 0.6f}, g1{o.x + lx * b - fx * 0.6f, o.y + 0.15f, o.z + lz * b - fz * 0.6f};
                const V3 g2{g1.x + fx * 1.2f, g1.y, g1.z + fz * 1.2f}, g3{g0.x + fx * 1.2f, g0.y, g0.z + fz * 1.2f};
                quad(tris, g0, g1, g2, g3, c); quad(tris, g3, g2, g1, g0, c);
            }
        }
        if (o.type == "piece") {                         // a ramp / jump (trackroads.piece_quads): each vertex on what is under it
            const int kd = piece_kind_of(o.kind);
            const float W = o.pw, L = o.pl, H = o.ph;
            // its "retex" top / side (a game texture; trackbuild place_pieces: uvs as trackroads', a repeat PIECE_RETEX_TILE)
            auto rpng = [&](const char* k) { auto it = o.retex.find(k); return it == o.retex.end() ? std::string() : look_png(it->second); };
            const std::string ptop = rpng("top"), pside = rpng("side");
            auto pq = [&](const std::string& png, const V3& a, const V3& b, const V3& c, const V3& d, const float uv[4][2], uint32_t col) {
                if (png.empty()) quad(tris, a, b, c, d, col); else lit_quad(g_plain_tex[png], a, b, c, d, uv, o.rt_sz[0], o.rt_sz[1]);
            };
            if (kd == PIECE_LOOP) {                      // a loop (trackroads.loop_quads): the road round, its rails, the divider
                const float R = H / 2, D = W + LOOP_GAP, y0 = obj_height(o.x, o.z) + 0.03f;
                auto P = [&](float th, float w, float up) {
                    const float s = (R - up) * sinf(th), y = R * (1 - cosf(th)) + cosf(th) * up, lat = D * th / 6.2831853f + w;
                    return V3{o.x + fx * s + lx * lat, y0 + y, o.z + fz * s + lz * lat};
                };
                const float arc = 6.2831853f * R / LOOP_SEGS;
                for (int k = 0; k < LOOP_SEGS; k++) {
                    const float a = 6.2831853f * k / LOOP_SEGS, b = 6.2831853f * (k + 1) / LOOP_SEGS;
                    const float ruv[4][2] = {{-W / 2, k * arc}, {-W / 2, (k + 1) * arc}, {W / 2, (k + 1) * arc}, {W / 2, k * arc}};
                    pq(ptop, P(a, -W / 2, 0), P(b, -W / 2, 0), P(b, W / 2, 0), P(a, W / 2, 0), ruv, (k & 1) ? 0xA27A4CFFu : 0x96703FFFu);
                    const float luv[4][2] = {{k * arc, LOOP_RAIL}, {(k + 1) * arc, LOOP_RAIL}, {(k + 1) * arc, 0}, {k * arc, 0}};
                    for (int sg = -1; sg <= 1; sg += 2)
                        pq(pside, P(a, sg * W / 2, 0), P(b, sg * W / 2, 0), P(b, sg * W / 2, LOOP_RAIL), P(a, sg * W / 2, LOOP_RAIL), luv, 0x6A4A2EFFu);
                }
                {                                        // the divider between the two ways (trackroads LOOP_DIVIDER)
                    const float s0 = -R - LOOP_DIV[1], s1 = R + LOOP_DIV[2];
                    const V3 a0{o.x + fx * s0 + lx * D / 2, y0 - 0.5f, o.z + fz * s0 + lz * D / 2}, a1{o.x + fx * s1 + lx * D / 2, y0 - 0.5f, o.z + fz * s1 + lz * D / 2};
                    V3 b0 = a0, b1 = a1; b0.y = b1.y = y0 + LOOP_DIV[0];
                    const float duv[4][2] = {{s0, 0}, {s1, 0}, {s1, LOOP_DIV[0] + 0.5f}, {s0, LOOP_DIV[0] + 0.5f}}, duv2[4][2] = {{s1, 0}, {s0, 0}, {s0, LOOP_DIV[0] + 0.5f}, {s1, LOOP_DIV[0] + 0.5f}};
                    pq(pside, a0, a1, b1, b0, duv, 0x6A4A2EFFu); pq(pside, a1, a0, b0, b1, duv2, 0x6A4A2EFFu);
                }
                line(lines, o.x - fx * 8, y0 + 0.3f, o.z - fz * 8, o.x + fx * 2, y0 + 0.5f, o.z + fz * 2, 0xFFE070FFu);   // the way in
                line(lines, o.x + lx * D, y0 + 0.3f, o.z + lz * D, o.x + lx * D + fx * 10, y0 + 0.5f, o.z + lz * D + fz * 10, 0xFFE070FFu);
                continue;
            }
            const int ns = std::max(4, (int)ceilf(L / 1.5f)), nw = std::max(1, (int)ceilf(W / 6.0f));
            std::vector<V3> bs((ns + 1) * (nw + 1)), ts(bs.size());
            for (int i = 0; i <= ns; i++) {
                const float sv = L * i / ns - L / 2, h = piece_profile(kd, (float)i / ns, H) + 0.03f;
                for (int j = 0; j <= nw; j++) {
                    const float w = -W / 2 + W * j / nw, px = o.x + fx * sv + lx * w, pz = o.z + fz * sv + lz * w, g = obj_height(px, pz);
                    if (o.rigid) { bs[i * (nw + 1) + j] = V3{px, std::min(g, o.y), pz}; ts[i * (nw + 1) + j] = V3{px, o.y + h, pz}; }   // (its own shape)
                    else { bs[i * (nw + 1) + j] = V3{px, g, pz}; ts[i * (nw + 1) + j] = V3{px, g + h, pz}; }
                }
            }
            auto T = [&](int i, int j) { return ts[i * (nw + 1) + j]; };
            auto Bd = [&](int i, int j) { V3 p = bs[i * (nw + 1) + j]; p.y -= 0.5f; return p; };
            const bool modelled = piece_tpl(o) != nullptr;   // (its model drawn instead: g_pieces)
            auto Sv = [&](int i) { return L * i / ns; };                 // (trackroads.piece_quads' uvs: along, across, down)
            auto Wv = [&](int j) { return -W / 2 + W * j / nw; };
            auto Hv = [&](int i, int j) { return T(i, j).y - Bd(i, j).y; };
            for (int i = 0; i < ns && !modelled; i++) {
                for (int j = 0; j < nw; j++) {
                    const float tuv[4][2] = {{Wv(j), Sv(i)}, {Wv(j + 1), Sv(i)}, {Wv(j + 1), Sv(i + 1)}, {Wv(j), Sv(i + 1)}};
                    pq(ptop, T(i, j), T(i, j + 1), T(i + 1, j + 1), T(i + 1, j), tuv, (i & 1) ? 0xA27A4CFFu : 0x96703FFFu);
                }
                const float suv0[4][2] = {{Sv(i + 1), Hv(i + 1, 0)}, {Sv(i), Hv(i, 0)}, {Sv(i), 0}, {Sv(i + 1), 0}};
                const float suv1[4][2] = {{Sv(i), Hv(i, nw)}, {Sv(i + 1), Hv(i + 1, nw)}, {Sv(i + 1), 0}, {Sv(i), 0}};
                pq(pside, Bd(i + 1, 0), Bd(i, 0), T(i, 0), T(i + 1, 0), suv0, 0x6A4A2EFFu);
                pq(pside, Bd(i, nw), Bd(i + 1, nw), T(i + 1, nw), T(i, nw), suv1, 0x6A4A2EFFu);
            }
            if (kd <= 1 && !modelled) for (int j = 0; j < nw; j++) {   // the drop
                const float duv[4][2] = {{Wv(j + 1), H + 0.5f}, {Wv(j), H + 0.5f}, {Wv(j), 0}, {Wv(j + 1), 0}};
                pq(pside, Bd(ns, j + 1), Bd(ns, j), T(ns, j), T(ns, j + 1), duv, 0x5A3E26FFu);
            }
            line(lines, o.x - fx * L / 2, obj_height(o.x - fx * L / 2, o.z - fz * L / 2) + 0.3f, o.z - fz * L / 2,
                 o.x + fx * (L / 2 + 4), obj_height(o.x + fx * (L / 2 + 4), o.z + fz * (L / 2 + 4)) + H + 0.5f, o.z + fz * (L / 2 + 4), 0xFFE070FFu);   // the way up
        } else if (o.type == "item" || o.type == "potion") { const float k = o.scale * 1.3f;
            if (!real_mesh(o)) cube(V3{o.x, o.y + 3 * o.scale, o.z}, k, k, k, o.type == "potion" ? 0x3070E0FFu : o.force ? 0xE08020FFu : 0xD0B040FFu); }
        else if (o.type == "row") {
            const int n = std::clamp(o.count, 2, 6);
            for (int q = 0; q < n && !real_mesh(o); q++) { float off = (q - (n - 1) / 2.0f) * o.spacing, k = 1.3f * o.scale; cube(V3{o.x + lx * off, o.y + 3 * o.scale, o.z + lz * off}, k, k, k, o.force ? 0xE08020FFu : 0xD0B040FFu); }
        } else if (o.type == "boost" || o.type == "launch") {
            const float h = std::max(3.0f, o.size), y = o.y + 0.12f;
            const Rot3 PR = obj_rot(o);                  // (tipped / turned over as its Rotation says, about its middle)
            auto pc = [&](float a, float c) { return V3{o.x + PR.m[0][0] * a + PR.m[0][2] * c, y + PR.m[1][0] * a + PR.m[1][2] * c,
                                                        o.z + PR.m[2][0] * a + PR.m[2][2] * c}; };
            quad(tris, pc(-h, -4), pc(h, -4), pc(h, 4), pc(-h, 4),
                 o.pad_hidden ? (o.type == "boost" ? 0x30405888u : 0x50385888u) : o.type == "boost" ? 0x3080F0FFu : 0xB040E0FFu);
            {   // the way it sends racers: an arrow on it (user 2026-12-09: "Speed pads don't show their direction anymore.
                // Maybe add a small arrow in the the blue box"), a little above it along its own up
                auto pa = [&](float a, float c) { const V3 q = pc(a, c); return V3{q.x + PR.m[0][1] * 0.08f, q.y + PR.m[1][1] * 0.08f, q.z + PR.m[2][1] * 0.08f}; };
                const float sw = std::min(h * 0.22f, 0.9f), hw = std::min(h * 0.7f, 2.6f);
                const uint32_t ac = o.pad_hidden ? 0xB0B8C8A0u : 0xF4F8FFFFu;
                quad(tris, pa(-sw, -3.2f), pa(sw, -3.2f), pa(sw, 0.4f), pa(-sw, 0.4f), ac);       // the shaft
                quad(tris, pa(-hw, 0.4f), pa(hw, 0.4f), pa(0.02f, 3.4f), pa(-0.02f, 3.4f), ac);   // the head
            }
            if (o.type == "launch")                         // the arc to each landing spot (as trackbuild: the frame at the top)
                for (int s = 0; s <= (int)o.lands.size(); s++) {
                    const float tx = s ? o.lands[s - 1][0] : o.tx, ty = s ? o.lands[s - 1][1] : o.ty, tz = s ? o.lands[s - 1][2] : o.tz;
                    if (s && o.lands[s - 1][3] <= 0) continue;
                    float D = std::max(1.0f, std::hypot(tx - o.x, tz - o.z)), top = std::max(o.y, ty) + std::max(6.0f, LAUNCH_RISE * D);
                    float t1 = sqrtf(2 * (top - o.y) / KART_G), t2 = sqrtf(2 * (top - ty) / KART_G), T = t1 + t2;
                    V3 prev{o.x, o.y, o.z};
                    for (int q = 1; q <= 24; q++) {
                        float t = T * q / 24; V3 p{o.x + (tx - o.x) * t / T, o.y + KART_G * t1 * t - KART_G * t * t / 2, o.z + (tz - o.z) * t / T};
                        if (q & 1) line(lines, prev.x, prev.y + 1, prev.z, p.x, p.y + 1, p.z, s ? 0xF0A0FFFFu : 0xD060FFFFu);
                        prev = p;
                    }
                }
        } else if (o.type == "mover") {                  // a gate / trapdoor: its collision hull's box, shut (or open at the start),
            const MoverKind& mk = MOVER_KINDS[mover_kind_of(o.kind)];   // or as far open as its card's preview; selected: its open pose's
            const bool sel = E.obj == (int)(&o - &E.trk.objects[0]);     // outline, and its own collision box (yellow)
            const float fnow = sel && E.mv_preview >= 0 ? E.mv_preview : (o.start_open ? 1.0f : 0.0f);
            const bool trap = o.kind != "floodgate", bridge = o.kind == "bridge";   // (two leaves: the trapdoor, the drawbridge)
            const Mesh* own = nullptr;                   // a model of its own (drawn in the mesh pass): the gate's bounds stand for the box
            if (!o.file.empty()) { auto it = g_models.find(model_full(o.file, E.path)); if (it != g_models.end() && it->second.loaded) own = &it->second.mesh; }
            const float hw = own && !trap ? (own->hi[0] - own->lo[0]) * o.scale / 2 : mk.w / 2, hd = own && !trap ? (own->hi[2] - own->lo[2]) * o.scale / 2 : mk.d / 2;
            auto at = [&](int part, float f, float px, float py, float pz) {   // a point of the mover's frame -> world
                const float in[3] = {px, py, pz}; float r[3]; mover_point(o, part, f, in, r);
                return V3{o.x + lx * r[0] + fx * r[2], o.y + r[1], o.z + lz * r[0] + fz * r[2]};
            };
            const int f6[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
            const int e12[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (int part = 0; part < (trap ? 2 : 1); part++) {
                const float z0 = trap ? (part ? 0.0f : -hd) : -hd, z1 = trap ? (part ? hd : 0.0f) : hd, yb = bridge ? -mk.h : 0.0f,
                            yt = own && !trap ? (own->hi[1] - own->lo[1]) * o.scale : bridge ? 0.0f : mk.h;
                auto corner = [&](int q, float f) { return at(part, f, (q & 1) ? hw : -hw, (q & 2) ? yt : yb, (q & 4) ? z1 : z0); };
                V3 p[8];
                for (int q = 0; q < 8; q++) p[q] = corner(q, fnow);
                const uint32_t col = bridge ? 0x7A5A3AFFu : trap ? 0x6E5434FFu : 0x8A6A40FFu;
                if (!own) for (auto& q : f6) { quad(tris, p[q[0]], p[q[1]], p[q[2]], p[q[3]], col); quad(tris, p[q[3]], p[q[2]], p[q[1]], p[q[0]], col); }
                if (!trap && !own) for (int q = 1; q < 5; q++) {    // its planks
                    const V3 a = at(0, fnow, -hw, mk.h * q / 5, -hd - 0.05f), b = at(0, fnow, hw, mk.h * q / 5, -hd - 0.05f);
                    line(lines, a.x, a.y, a.z, b.x, b.y, b.z, 0x4A3420FFu);
                }
                if (sel && fnow < 0.999f) for (auto& e : e12) {   // where it ends up when open
                    const V3 a = corner(e[0], 1), b = corner(e[1], 1);
                    line(lines, a.x, a.y, a.z, b.x, b.y, b.z, 0x60E0FFFFu);
                }
            }
            if (sel && !trap && !o.own_hull && own) for (auto& e : e12) {   // a model of its own: what racers hit (its bounds, or its shape inside them)
                auto cb = [&](int q) { return at(0, fnow, (q & 1) ? hw : -hw, (q & 2) ? (own->hi[1] - own->lo[1]) * o.scale : 0.0f, (q & 4) ? hd : -hd); };
                const V3 a = cb(e[0]), b = cb(e[1]);
                line(lines, a.x, a.y, a.z, b.x, b.y, b.z, o.hull_shape ? 0xFFE04090u : 0xFFE040FFu);
            }
            if (sel && !trap && o.own_hull) {               // its own collision box, moving with it
                V3 p[8];
                for (int q = 0; q < 8; q++) p[q] = at(0, fnow, o.hull_at[0] + ((q & 1) ? o.hull_w : -o.hull_w) / 2, o.hull_at[1] + ((q & 2) ? o.hull_h : 0.0f),
                                                      o.hull_at[2] + ((q & 4) ? o.hull_d : -o.hull_d) / 2);
                for (auto& e : e12) line(lines, p[e[0]].x, p[e[0]].y, p[e[0]].z, p[e[1]].x, p[e[1]].y, p[e[1]].z, 0xFFE040FFu);
            }
        } else if (o.type == "lever") {                  // a lever: its post, its zone, lines to what it opens
            cube(V3{o.x, o.y + 2, o.z}, 0.35f, 2, 0.35f, 0x9A7448FFu);
            cube(V3{o.x, o.y + 4.3f, o.z}, 0.7f, 0.7f, 0.7f, 0xD04030FFu);
            V3 c[4];
            for (int q = 0; q < 4; q++) { const float su = (q == 1 || q == 2) ? 1.0f : -1.0f, sv = q >= 2 ? 1.0f : -1.0f;
                                          c[q] = V3{o.x + lx * o.aw * su + fx * o.ad * sv, o.y + 0.5f, o.z + lz * o.aw * su + fz * o.ad * sv}; }
            for (int q = 0; q < 4; q++) { const V3 &a = c[q], &b = c[(q + 1) & 3];
                                          line(lines, a.x, a.y, a.z, b.x, b.y, b.z, 0xF0A030FFu); line(lines, a.x, a.y + 8, a.z, b.x, b.y + 8, b.z, 0xF0A03080u); }
        } else if (o.type == "unused") {                 // the game's unused entities: a purple marker, its area's outline
            const bool mine = o.kind == "mine";
            if (!(mine && real_mesh(o))) cube(V3{o.x, o.y + (mine ? 0.8f : 1.5f), o.z}, mine ? 0.8f : 1.0f, mine ? 0.8f : 1.5f, mine ? 0.8f : 1.0f, 0xA050E0FFu);
            if (UNUSED_KINDS[unused_kind_of(o.kind)].area) {
                const float s = o.size;
                const V3 c[4] = {{o.x - s, o.y + 0.3f, o.z - s}, {o.x + s, o.y + 0.3f, o.z - s}, {o.x + s, o.y + 0.3f, o.z + s}, {o.x - s, o.y + 0.3f, o.z + s}};
                for (int q = 0; q < 4; q++) { const V3 &a = c[q], &b = c[(q + 1) & 3];
                                              line(lines, a.x, a.y, a.z, b.x, b.y, b.z, 0xA050E0FFu); line(lines, a.x, a.y + 8, a.z, b.x, b.y + 8, b.z, 0xA050E080u); }
            }
            if (o.kind == "vulture")                     // (its loop: trackbuild, 12 round the spot)
                for (int q = 0; q < 24; q++) {
                    const float a0 = 6.2831853f * q / 24, a1 = 6.2831853f * (q + 1) / 24;
                    line(lines, o.x + 12 * cosf(a0), o.y + 6, o.z + 12 * sinf(a0), o.x + 12 * cosf(a1), o.y + 6, o.z + 12 * sinf(a1), 0xA050E0A0u);
                }
        } else if (o.type == "counter") {                // a counter: a post with a box (logic only)
            cube(V3{o.x, o.y + 2, o.z}, 0.3f, 2, 0.3f, 0x707888FFu);
            cube(V3{o.x, o.y + 5.3f, o.z}, 1.2f, 0.9f, 0.3f, 0xC0A040FFu);
        } else if (o.type == "timer") {                  // a timer: a post with a clock face (not in the game: logic only)
            cube(V3{o.x, o.y + 2, o.z}, 0.3f, 2, 0.3f, 0x707888FFu);
            for (int q = 0; q < 24; q++) {
                const float a0 = 6.2831853f * q / 24, a1 = 6.2831853f * (q + 1) / 24;
                line(lines, o.x + 1.6f * cosf(a0), o.y + 5.5f + 1.6f * sinf(a0), o.z, o.x + 1.6f * cosf(a1), o.y + 5.5f + 1.6f * sinf(a1), o.z, 0xF0E070FFu);
            }
            line(lines, o.x, o.y + 5.5f, o.z, o.x, o.y + 6.7f, o.z, 0xF0E070FFu);
            line(lines, o.x, o.y + 5.5f, o.z, o.x + 0.8f, o.y + 5.5f, o.z, 0xF0E070FFu);
        } else if (fixed_creature(o)) {                 // the giant frog / hammer knight: a box of its size, its reach (picked)
            const bool frog = o.kind == "frog";
            const float hw = frog ? 49 : 5, hh = frog ? 55 : 10.2f;
            if (!real_mesh(o)) cube(V3{o.x, o.y + hh / 2 - (frog ? 5 : 0), o.z}, hw, hh / 2, frog ? 50.0f : 3.0f, frog ? 0x50A040FFu : 0x8090A0FFu);
            for (int q = 0; q < 32 && (&o - &E.trk.objects[0]) == E.obj; q++) {
                const float r = frog ? 40.0f : 8.0f, a0 = 6.2831853f * q / 32, a1 = 6.2831853f * (q + 1) / 32;
                if (q & 1) line(lines, o.x + r * cosf(a0), o.y + 0.3f, o.z + r * sinf(a0), o.x + r * cosf(a1), o.y + 0.3f, o.z + r * sinf(a1), 0xE06040FFu);
            }
        } else if ((o.type == "knight" || o.type == "creature")) {                 // a knight: its body, its patrol loop, its chase range (40)
            if (!real_mesh(o)) cube(V3{o.x, o.y + 2.5f * o.scale, o.z}, 1.2f * o.scale, 2.5f * o.scale, 1.2f * o.scale, 0x7080A0FFu);
            for (size_t q = 0; q < o.path.size(); q++) {
                auto a = o.path[q], b = o.path[(q + 1) % o.path.size()];
                line(lines, a.first, o.y + 0.3f, a.second, b.first, o.y + 0.3f, b.second, 0x90B0FFFFu);
            }
            for (int q = 0; q < 32 && (&o - &E.trk.objects[0]) == E.obj; q++) {   // (picked: its chase range)
                float a0 = 6.2831853f * q / 32, a1 = 6.2831853f * (q + 1) / 32;
                if (q & 1) line(lines, o.x + 40 * cosf(a0), o.y + 0.3f, o.z + 40 * sinf(a0), o.x + 40 * cosf(a1), o.y + 0.3f, o.z + 40 * sinf(a1), 0xC08040FFu);
            }
        } else if (o.type == "sound") {                 // an ambient sound: full volume inside the ring, a third at the dashed one
            cube(V3{o.x, o.y + 4, o.z}, 0.9f, 0.9f, 0.9f, 0x40C0C0FFu);
            const AmbientSound* a = ambient_of(o.kind); const float r = a ? a->full : 40;
            for (int q = 0; q < 48 && (&o - &E.trk.objects[0]) == E.obj; q++) {   // (picked: how far it is heard)
                float a0 = 6.2831853f * q / 48, a1 = 6.2831853f * (q + 1) / 48;
                line(lines, o.x + r * cosf(a0), o.y + 0.4f, o.z + r * sinf(a0), o.x + r * cosf(a1), o.y + 0.4f, o.z + r * sinf(a1), 0x50D8D8FFu);
                if (q & 1) line(lines, o.x + 3 * r * cosf(a0), o.y + 0.4f, o.z + 3 * r * sinf(a0), o.x + 3 * r * cosf(a1), o.y + 0.4f, o.z + 3 * r * sinf(a1), 0x3A9090FFu);
            }
            if (o.area) {                                // its trigger area (trackbuild: an EntityAreaTrigger box)
                const float ya = o.ayaw * 0.01745329f, ux = cosf(ya), uz = -sinf(ya), vx = sinf(ya), vz = cosf(ya), y = o.ty + 0.5f;
                V3 c[4];
                for (int q = 0; q < 4; q++) { float su = (q == 1 || q == 2) ? 1.0f : -1.0f, sv = q >= 2 ? 1.0f : -1.0f;
                                              c[q] = V3{o.tx + ux * o.aw * su + vx * o.ad * sv, y, o.tz + uz * o.aw * su + vz * o.ad * sv}; }
                for (int q = 0; q < 4; q++) { const V3 &p = c[q], &n = c[(q + 1) & 3];
                                              line(lines, p.x, p.y, p.z, n.x, n.y, n.z, 0xF0A030FFu); line(lines, p.x, p.y + 6, p.z, n.x, n.y + 6, n.z, 0xF0A03080u); }
                for (int q = 0; q < 16; q += 2) {
                    float t0 = q / 16.0f, t1 = (q + 1) / 16.0f;
                    line(lines, o.x + (o.tx - o.x) * t0, o.y + 4 + (o.ty - o.y - 3) * t0, o.z + (o.tz - o.z) * t0,
                         o.x + (o.tx - o.x) * t1, o.y + 4 + (o.ty - o.y - 3) * t1, o.z + (o.tz - o.z) * t1, 0xF0A030C0u);
                }
            }
        } else if (g_real && (o.type == "house" || (o.type == "breakable" && asset_mesh(false, o.model)) ||
                              (o.type == "scenery" && asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(o.atomic))))) {
            // (Real models: drawn with the game's meshes / textures in the 3D pass)
        } else if (o.type == "house") {                 // a house (trackdeco.house_at): walls, a gable roof, the front marked
            static const uint32_t WALLC[3] = {0xB89A80FFu, 0xC8B494FFu, 0xA8907CFFu}, ROOFC[2] = {0x8C4434FFu, 0x5A6068FFu};
            const float H = o.floors * 7.0f + 1.0f, hw = o.hw / 2, hd = o.hd / 2;
            const HouseTurn ht = house_turn(o);
            auto P = [&](float a, float b, float y) { return house_pt(o, ht, V3{o.x + lx * a + fx * b, o.y + y, o.z + lz * a + fz * b}); };
            const uint32_t wc = WALLC[((o.wall_tex % 3) + 3) % 3], rc = ROOFC[((o.roof_tex % 2) + 2) % 2];
            const float c4[4][2] = {{-hw, hd}, {hw, hd}, {hw, -hd}, {-hw, -hd}};
            for (int q = 0; q < 4; q++) quad(tris, P(c4[q][0], c4[q][1], 0), P(c4[(q + 1) % 4][0], c4[(q + 1) % 4][1], 0),
                                             P(c4[(q + 1) % 4][0], c4[(q + 1) % 4][1], H), P(c4[q][0], c4[q][1], H), q == 0 ? 0xD8C4A4FFu : wc);
            quad(tris, P(-hw - 1, hd + 1, H - 0.5f), P(hw + 1, hd + 1, H - 0.5f), P(hw + 1, 0, H + o.roof), P(-hw - 1, 0, H + o.roof), rc);
            quad(tris, P(hw + 1, -hd - 1, H - 0.5f), P(-hw - 1, -hd - 1, H - 0.5f), P(-hw - 1, 0, H + o.roof), P(hw + 1, 0, H + o.roof), rc);
            quad(tris, P(-hw, hd, H), P(-hw, -hd, H), P(-hw, 0, H + o.roof), P(-hw, 0, H + o.roof), wc);
            quad(tris, P(hw, -hd, H), P(hw, hd, H), P(hw, 0, H + o.roof), P(hw, 0, H + o.roof), wc);
            quad(tris, P(-2, hd + 0.1f, 0), P(2, hd + 0.1f, 0), P(2, hd + 0.1f, 5.5f), P(-2, hd + 0.1f, 5.5f), 0x5A3C28FFu);   // the door
        } else if (o.type == "plant") {                 // one of Suburbs' props: its mesh (3D pass), else a simple shape
            if (!plant_mesh(o.level, o.atomic)) {
                const PlantInfo* pi = plant_info(o.level, o.atomic);
                const float r = (pi ? pi->r : 3) * o.scale, h = (pi ? pi->h : 3) * o.scale;
                const std::string kd = pi ? pi->kind : "";
                if (kd == "pine" || kd == "oak" || kd == "palm") {
                    cube(V3{o.x, o.y + h * 0.25f, o.z}, 0.08f * r + 0.5f, h * 0.25f, 0.08f * r + 0.5f, 0x6A4A30FFu);
                    cube(V3{o.x, o.y + h * 0.65f, o.z}, r * 0.7f, h * 0.35f, r * 0.7f, kd == "pine" ? 0x2E6A3AFFu : 0x4A8A3AFFu);
                } else if (kd == "grass" || kd == "flower") cube(V3{o.x, o.y + 0.3f, o.z}, r * 0.5f, 0.3f, r * 0.5f, kd == "flower" ? 0xC070C0FFu : 0x5C9A40FFu);
                else if (kd == "shrub" || kd == "hedge") cube(V3{o.x, o.y + h / 2, o.z}, r * 0.8f, h / 2, r * 0.8f, 0x3E7A34FFu);
                else cube(V3{o.x, o.y + h / 2, o.z}, r * 0.5f, h / 2, r * 0.5f, 0x909090FFu);
            }
        } else if (o.type == "model" || o.type == "sign") {   // a custom model / sign: its footprint (the mesh: the 3D pass), a box until it is read
            const ModelView* mv = obj_view(o);
            if (mv && mv->loaded) {
                const Mesh& m = mv->mesh; const float k = o.scale;
                V3 c4[4]; const float d4[4][2] = {{m.lo[0], m.lo[2]}, {m.hi[0], m.lo[2]}, {m.hi[0], m.hi[2]}, {m.lo[0], m.hi[2]}};
                for (int q = 0; q < 4; q++) c4[q] = V3{o.x - d4[q][0] * k * lx + d4[q][1] * k * fx, o.y + 0.15f, o.z - d4[q][0] * k * lz + d4[q][1] * k * fz};
                for (int q = 0; q < 4; q++) line(lines, c4[q].x, c4[q].y, c4[q].z, c4[(q + 1) % 4].x, c4[(q + 1) % 4].y, c4[(q + 1) % 4].z, o.cmode == "none" ? 0x80C0FFFFu : 0xFFC060FFu);
                line(lines, o.x, o.y + 0.15f, o.z, o.x + fx * (m.hi[2] * k + 2), o.y + 0.15f, o.z + fz * (m.hi[2] * k + 2), 0xFFC060FFu);   // its front
            } else cube(V3{o.x, o.y + 2, o.z}, 2, 2, 2, mv && mv->failed ? 0xD04040FFu : 0x808080FFu);
        } else if (o.type == "scenery") {               // a stock level's piece: its bounds (asset cache), scaled and turned
            float lo[3] = {-2, 0, -2}, hi[3] = {2, 4, 2};
            char sid[64]; snprintf(sid, sizeof sid, "level:%s;atomic:%d", o.level.c_str(), o.atomic);
            for (auto& a : g_assets) if (a.source == sid) { for (int k = 0; k < 3; k++) { lo[k] = a.lo[k]; hi[k] = a.hi[k]; } break; }
            const float sx = (hi[0] - lo[0]) / 2 * o.scale, sy = (hi[1] - lo[1]) * o.scale, sz = (hi[2] - lo[2]) / 2 * o.scale;
            V3 c4[4]; const float d4[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
            for (int q = 0; q < 4; q++) c4[q] = V3{o.x + (d4[q][0] * sx) * lx + (d4[q][1] * sz) * fx, o.y, o.z + (d4[q][0] * sx) * lz + (d4[q][1] * sz) * fz};
            for (int q = 0; q < 4; q++) { V3 a = c4[q], b = c4[(q + 1) % 4], a2 = a, b2 = b; a2.y += sy; b2.y += sy; quad(tris, a, b, b2, a2, o.collide ? 0x8C7A60FFu : 0x6C8A60FFu); }
            V3 t4[4]; for (int q = 0; q < 4; q++) { t4[q] = c4[q]; t4[q].y += sy; }
            quad(tris, t4[0], t4[1], t4[2], t4[3], 0x9C8A70FFu);
        } else if (o.type == "breakable") {
            float lo[3] = {-1, 0, -1}, hi[3] = {1, 3, 1};
            for (auto& a : g_assets) if (a.name == o.model) { for (int k = 0; k < 3; k++) { lo[k] = a.lo[k]; hi[k] = a.hi[k]; } break; }
            cube(V3{o.x, o.y + (hi[1] - lo[1]) / 2, o.z}, std::max(0.5f, (hi[0] - lo[0]) / 2), std::max(0.5f, (hi[1] - lo[1]) / 2), std::max(0.5f, (hi[2] - lo[2]) / 2), 0x9A6A40FFu);
        }
    }
    for (const Obj& o : E.trk.objects) {                 // rule cards: dashed orange lines from a lever / breakable to what it works
        if ((o.type != "lever" && o.type != "breakable" && o.type != "timer") || o.opens.empty() || !g_view.triggers) continue;
        auto dash = [&](float x1, float y1, float z1) {
            for (int q = 0; q < 16; q += 2) {
                const float a = q / 16.0f, b = (q + 1) / 16.0f;
                line(lines, o.x + (x1 - o.x) * a, o.y + 5 + (y1 - o.y - 5) * a, o.z + (z1 - o.z) * a,
                     o.x + (x1 - o.x) * b, o.y + 5 + (y1 - o.y - 5) * b, o.z + (z1 - o.z) * b, 0xFF8040FFu);
            }
        };
        for (const Obj& m : E.trk.objects)
            if (lever_works(m) && m.mid >= 0 && std::find(o.opens.begin(), o.opens.end(), m.mid) != o.opens.end())
                dash(m.x, m.y + (m.type == "mover" ? MOVER_KINDS[mover_kind_of(m.kind)].h : 1.0f), m.z);
        for (const Hazard& h : E.trk.hazards)
            if (h.kind && h.mid >= 0 && std::find(o.opens.begin(), o.opens.end(), h.mid) != o.opens.end()) dash(h.x, h.y + 0.5f, h.z);
    }
    for (int k = 0; k < (int)E.trk.zones.size(); k++) {   // zones (after everything else: water is see-through)
        const Zone& z = E.trk.zones[k]; const ZoneG g = zone_frame(z);
        const bool sel = k == E.zone;
        const int n = 48;
        std::vector<V3> edge;                             // (its outline, as trackroads.Zone.outline)
        if (g.round) for (int q = 0; q < n; q++) edge.push_back(zone_world(g, g.w * cosf(6.2831853f * q / n), g.d * sinf(6.2831853f * q / n), z.y));
        else { const float c4[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}; for (auto& c : c4) edge.push_back(zone_world(g, c[0] * g.w, c[1] * g.d, z.y)); }
        if (z.kind == 0) {                                // respawn: a see-through red box from its top down `depth`
            const float lo = z.y - std::max(0.5f, z.depth);
            for (size_t q = 0; q < edge.size(); q++) {
                V3 a = edge[q], b = edge[(q + 1) % edge.size()], a2 = a, b2 = b; a2.y = b2.y = lo;
                quad_a(g_ztris, a, b, b2, a2, sel ? 0xFF606070u : 0xE0303050u);
                line(lines, a.x, a.y, a.z, b.x, b.y, b.z, sel ? 0x80C0FFFFu : 0xFF5040FFu);
                line(lines, a2.x, a2.y, a2.z, b2.x, b2.y, b2.z, 0xFF504080u);
            }
            if (!g.round) quad_a(g_ztris, edge[0], edge[1], edge[2], edge[3], sel ? 0xFF606050u : 0xE0303038u);
            continue;
        }
        if (z.show == 0) {                                // water shown as nothing: its outline only
            for (size_t q = 0; q < edge.size(); q++) {
                const V3 a = edge[q], b = edge[(q + 1) % edge.size()];
                line(lines, a.x, z.y + 0.1f, a.z, b.x, z.y + 0.1f, b.z, sel ? 0x80C0FFFFu : 0xC0E0FFFFu);
            }
            continue;
        }
        const bool lav = z.show == 2, see = z.show == 1 || (z.show == 3 && z.kind == 2);
        uint32_t col = lav ? 0xF07018FFu : 0x5A78E0A0u;   // lava; water (else its theme's colour, see-through)
        for (auto& th : g_themes) if (th.key == z.look && th.liquid_rgba[lav]) col = th.liquid_rgba[lav];
        if (see) col = (col & 0xFFFFFF00u) | std::min<uint32_t>(0xB0u, std::max<uint32_t>(0x70u, col & 0xFFu));
        else col |= 0xFFu;
        if (z.kind == 2 && z.fill) {                      // a water level: its outline at the surface (its water lies on the ground: fill_geometry)
            for (size_t q = 0; q < edge.size(); q++) {
                const V3 a = edge[q], b = edge[(q + 1) % edge.size()];
                line(lines, a.x, z.y + 0.1f, a.z, b.x, z.y + 0.1f, b.z, sel ? 0x80C0FFFFu : 0xC0E0FFFFu);
            }
            continue;
        }
        const float y = z.y + 0.05f, low = z.y - (z.kind == 2 && !z.deep ? std::max(0.5f, z.depth) : 8.0f);
        V3 c{z.x, y, z.z};
        std::vector<MVtx>& top = see ? g_ztris : tris;   // (water's surface is see-through)
        const std::string zp = z.show == 3 && g_real ? look_png(z.tex) : "";
        if (!zp.empty()) {                                // its own texture (world x, z / 40 or 30, its size: trackbuild.zone_models)
            auto& dst = g_road_tex[zp]; const float bu = (z.kind == 2 ? 40.0f : 30.0f) * z.tex_sz[0], bv = (z.kind == 2 ? 40.0f : 30.0f) * z.tex_sz[1];
            for (size_t q = 1; q + 1 < edge.size(); q++)
                for (const V3* p : {&edge[0], &edge[q + 1], &edge[q]}) dst.push_back(MVtx{{p->x, y, p->z}, {p->x / bu, p->z / bv}, {200, 200, 200, 255}});
        } else if (g.round) for (int q = 0; q < n; q++) quad_a(top, c, V3{edge[q].x, y, edge[q].z}, V3{edge[(q + 1) % n].x, y, edge[(q + 1) % n].z}, V3{edge[(q + 1) % n].x, y, edge[(q + 1) % n].z}, col);
        else quad_a(top, V3{edge[0].x, y, edge[0].z}, V3{edge[1].x, y, edge[1].z}, V3{edge[2].x, y, edge[2].z}, V3{edge[3].x, y, edge[3].z}, col);
        const uint32_t side = lav ? 0xA04010FFu : 0x7A7064FFu;
        for (size_t q = 0; q < edge.size(); q++) {
            V3 a = edge[q], b = edge[(q + 1) % edge.size()], a2 = a, b2 = b; a2.y = b2.y = low;
            quad(tris, a, b, b2, a2, side);
            line(lines, a.x, y + 0.05f, a.z, b.x, y + 0.05f, b.z, sel ? 0x80C0FFFFu : z.kind == 1 ? 0xFFC060FFu : 0xC0E0FFFFu);
        }
        if (z.kind == 2 && !z.deep) {                     // a shallow pool's floor
            if (g.round) for (int q = 0; q < n; q++) quad(tris, V3{z.x, low, z.z}, V3{edge[q].x, low, edge[q].z}, V3{edge[(q + 1) % n].x, low, edge[(q + 1) % n].z}, V3{edge[(q + 1) % n].x, low, edge[(q + 1) % n].z}, 0x6A6458FFu);
            else quad(tris, V3{edge[0].x, low, edge[0].z}, V3{edge[1].x, low, edge[1].z}, V3{edge[2].x, low, edge[2].z}, V3{edge[3].x, low, edge[3].z}, 0x6A6458FFu);
        }
    }
    if (!N.R.empty() && N.R[0].race) {                  // the start line (trackbuild.gate_fractions: start)
        const RoadN& A = N.R[0];
        int k = (int)std::lround(gate_fractions(N)[0] * A.n) % A.n;
        for (int s = -4; s < 4; s++) {
            V3 p = A.at(k, 0, A.road * s / 4.0f, 0.12f), q = A.at(k, 0, A.road * (s + 1) / 4.0f, 0.12f);
            V3 p2 = A.at((k + 1) % A.n, 0, A.road * s / 4.0f, 0.12f), q2 = A.at((k + 1) % A.n, 0, A.road * (s + 1) / 4.0f, 0.12f);
            quad(tris, p, p2, q2, q, (s & 1) ? 0x101010FFu : 0xF0F0F0FFu);
        }
    }
}

// (tests) --shot <png> [--frames n] [--cache dir] [--port dir] [--select asset] [--cat n] [--build] [--project file]
//   [--tool n]: a hidden window, rendered offscreen, the editor's own picture saved (no desktop capture)
static int g_road0;
// an object's name (the object list, the Picked window)
static std::string obj_name(int k) {
    const Obj& o = E.trk.objects[k];
    return o.type == "unused" ? std::string("Unused: ") + UNUSED_KINDS[unused_kind_of(o.kind)].name : o.type == "finish" ? std::string("Finish line") : o.type == "checkpoint" ? "Checkpoint " + std::to_string(cp_number(k)) : o.type == "shape" ? std::string(shape_name(o.kind)) : o.type == "piece" ? std::string(PIECE_KINDS[piece_kind_of(o.kind)].name) + (o.pstyle.empty() ? "" : std::string(" (") + PIECE_STYLES[piece_style_of(o.pstyle)].name + ")") : o.type == "breakable" ? o.model : o.type == "row" ? "Row of " + std::to_string(o.count) : o.type == "item" ? "Item box" : o.type == "potion" ? "Potion" : o.type == "boost" ? "Speed pad" : o.type == "creature" ? (o.kind == "troll" ? "Troll" : o.kind == "frog" ? "Giant frog" : o.kind == "hammer" ? "Hammer knight" : "Peasant") : o.type == "knight" ? "Knight" : o.type == "scenery" ? o.level.substr(0, 3) + (o.atomic >= 10000 ? " whole piece " : " piece ") + std::to_string(o.atomic) : o.type == "model" ? o.file.substr(o.file.find_last_of("/\\") + 1) : o.type == "sign" ? (o.kind == "picture" ? "Picture: " : "Sign: ") + (o.text.empty() && !o.picture.empty() ? o.picture.substr(o.picture.find_last_of("/\\") + 1) : o.kind == "picture" ? std::string("(none)") : o.text.substr(0, std::min(o.text.find('\n'), (size_t)24))) : o.type == "house" ? std::string("House") : o.type == "plant" ? "Plant (" + (o.kind.empty() ? std::string("?") : o.kind) + ")" : o.type == "sound" ? std::string("Sound: ") + (ambient_of(o.kind) ? ambient_of(o.kind)->name : o.kind.c_str()) : o.type == "mover" ? std::string(MOVER_KINDS[mover_kind_of(o.kind)].name) + " " + std::to_string(o.mid) : o.type == "lever" ? std::string("Lever") : o.type == "timer" ? std::string("Timer") : o.type == "counter" ? std::string("Counter") : "Launch pad";
}
static ImVec4 obj_mark(const Obj& o) {                     // its colour mark in the list (as the Game models tiles)
    static const ImVec4 GC[5] = {{0.55f, 0.55f, 0.55f, 1}, {0.75f, 0.5f, 0.22f, 1}, {0.78f, 0.68f, 0.2f, 1}, {0.25f, 0.5f, 0.85f, 1}, {0.3f, 0.7f, 0.35f, 1}};
    return GC[std::clamp(obj_group(o), 0, 4)];
}
static void obj_turn90(Obj& o) { obj_xform(o, o.x, o.z, 90, 0, 0); obj_ground(o); }   // (its target / spots / path with it)
static void obj_drop(Obj& o) {                               // onto the ground (its target and landing spots too)
    o.y = obj_height(o.x, o.z);
    if (o.type == "launch" || (o.type == "sound" && o.area)) o.ty = obj_height(o.tx, o.tz);
    for (auto& L : o.lands) L[1] = obj_height(L[0], L[2]);
}
// copies along the road: from the road point nearest the object, every `step` for `len`, at its distance from the
// middle (its side, the other side or both), turned with the road, at its height above the ground
static int g_along_side = 0; static float g_along_step = 30, g_along_len = 240;
static int along_copies(int k, bool place) {
    const Obj src = E.trk.objects[k];
    int br = -1, bi = 0; float bd = 1e30f;
    for (int r = 0; r < (int)E.net.R.size(); r++) {
        const RoadN& A = E.net.R[r]; if (A.n < 2 || A.hidden) continue;
        for (int i = 0; i < A.n; i++) { const float d = std::hypot(A.c[i].x - src.x, A.c[i].z - src.z); if (d < bd) { bd = d; br = r; bi = i; } }
    }
    if (br < 0 || g_along_step < 2) return 0;
    const RoadN& A = E.net.R[br];
    auto dir = [&](int i) { int a = i, b = A.nxt(i); if (b == i) { a = A.prv(i); b = i; }
                            return atan2f(A.c[b].x - A.c[a].x, A.c[b].z - A.c[a].z) * 57.29578f; };
    const float off = (src.x - A.c[bi].x) * A.L[bi].x + (src.z - A.c[bi].z) * A.L[bi].z;   // + left of the middle
    const float rel = wrap180(obj_face(src) - dir(bi)), above = src.y - obj_height(src.x, src.z);
    std::vector<int> added; int n = 0;
    float next = 0; int i = bi; float walked = 0;
    for (int guard = 0; guard < A.n * 2 && walked <= g_along_len + 0.01f; guard++) {
        const int j = A.nxt(i); if (j == i) break;
        const float sl = std::hypot(A.c[j].x - A.c[i].x, A.c[j].z - A.c[i].z);
        while (next <= walked + sl && next <= g_along_len + 0.01f) {
            const float t = sl > 0 ? (next - walked) / sl : 0;
            const V3 c{A.c[i].x + (A.c[j].x - A.c[i].x) * t, 0, A.c[i].z + (A.c[j].z - A.c[i].z) * t};
            const float lx = A.L[i].x, lz = A.L[i].z, ry = atan2f(A.c[j].x - A.c[i].x, A.c[j].z - A.c[i].z) * 57.29578f;
            for (int side = 0; side < 2; side++) {
                if (next == 0 && side == 0) continue;                // (the first: the object itself)
                if (side == 1 && g_along_side == 0) continue;        // its side only
                const float sg = side == 0 ? 1.0f : -1.0f;          // (1: mirrored over the middle)
                const float px = c.x + lx * off * sg, pz = c.z + lz * off * sg;
                const float yaw = wrap180(ry + (sg > 0 ? rel : -rel));
                n++;
                if (!place) continue;
                Obj o = src; obj_xform(o, src.x, src.z, wrap180(yaw - obj_face(src)), px - src.x, pz - src.z);
                o.y = obj_height(o.x, o.z) + above;
                if (o.type == "launch" || (o.type == "sound" && o.area)) o.ty = obj_height(o.tx, o.tz);
                for (auto& L : o.lands) L[1] = obj_height(L[0], L[2]);
                o.autop = false;
                E.trk.objects.push_back(o); added.push_back((int)E.trk.objects.size() - 1);
            }
            next += g_along_step;
        }
        walked += sl; i = j;
        if (A.closed && i == bi) break;
    }
    if (place) fresh_mover_ids(added);
    return n;
}
// the Collision tint's red (user 2026-12-08: "a mode that shows green or red depending on if there's collision on the road,
// geometry, objects or not"): what is drawn with no collision polygon on it. The roads' and the ground's triangles in
// pieces of at most 8 units, each tested at its middle (a polygon within 1.2 of its plane, over it or within 0.3 of its
// edge); objects that may have no collision (scenery, models, signs, pictures, shapes, plants) with no object polygon
// (<colcheck>.src 'o') in their box: their triangles, or their box, red.
static bool col_on_poly(const CcPoly& P, const float* p, float tol) {
    if (P.k < 3) return false;
    float d[3]; cc_sub(p, P.c[0], d);
    if (fabsf(cc_dot(d, P.n)) > tol) return false;
    const float a0 = fabsf(P.n[0]), a1 = fabsf(P.n[1]), a2 = fabsf(P.n[2]);
    const int ax = a0 > a1 ? (a0 > a2 ? 0 : 2) : (a1 > a2 ? 1 : 2), u = (ax + 1) % 3, v = (ax + 2) % 3;
    bool in = false; float best = 1e30f;
    for (int i = 0, j = P.k - 1; i < P.k; j = i++) {
        const float *a = P.c[i], *b = P.c[j];
        if ((a[v] > p[v]) != (b[v] > p[v]) && p[u] < (b[u] - a[u]) * (p[v] - a[v]) / (b[v] - a[v]) + a[u]) in = !in;
        const float eu = b[u] - a[u], ev = b[v] - a[v], L = eu * eu + ev * ev;
        const float t = L > 0 ? std::clamp(((p[u] - a[u]) * eu + (p[v] - a[v]) * ev) / L, 0.0f, 1.0f) : 0.0f;
        const float du = a[u] + eu * t - p[u], dv = a[v] + ev * t - p[v];
        best = std::min(best, du * du + dv * dv);
    }
    return in || best < 0.09f;
}
static void col_missing(CcBuf* fill, int* n_red, int* n_obj) {
    const std::vector<CcPoly>& PL = g_col.polys;
    const float S = 8;
    std::map<std::pair<int, int>, std::vector<int>> grid; std::vector<int> big;
    std::vector<std::array<float, 3>> mid(PL.size());
    for (int i = 0; i < (int)PL.size(); i++) {
        const CcPoly& P = PL[i]; float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f}; mid[i] = {0, 0, 0};
        for (int j = 0; j < P.k; j++) {
            lo[0] = std::min(lo[0], P.c[j][0]); hi[0] = std::max(hi[0], P.c[j][0]); lo[1] = std::min(lo[1], P.c[j][2]); hi[1] = std::max(hi[1], P.c[j][2]);
            for (int q = 0; q < 3; q++) mid[i][q] += P.c[j][q] / (float)std::max(1, P.k);
        }
        if (hi[0] - lo[0] > 400 || hi[1] - lo[1] > 400) { big.push_back(i); continue; }   // (the catch plane: tested always)
        for (int a = (int)floorf((lo[0] - 1) / S); a <= (int)floorf((hi[0] + 1) / S); a++)
            for (int b = (int)floorf((lo[1] - 1) / S); b <= (int)floorf((hi[1] + 1) / S); b++) grid[{a, b}].push_back(i);
    }
    auto covered = [&](const float* p) {
        auto it = grid.find({(int)floorf(p[0] / S), (int)floorf(p[2] / S)});
        if (it != grid.end()) for (int i : it->second) if (col_on_poly(PL[i], p, 2.5f)) return true;
        for (int i : big) if (col_on_poly(PL[i], p, 2.5f)) return true;
        return false;
    };
    auto under = [&](const float* p) {                    // the underside of something: a floor polygon up to 4.5 over it
        auto it = grid.find({(int)floorf(p[0] / S), (int)floorf(p[2] / S)});
        if (it != grid.end())
            for (int i : it->second) {
                const CcPoly& P = PL[i];
                if (P.n[1] < 0.5f) continue;
                float dd[3]; cc_sub(P.c[0], p, dd);
                const float h = cc_dot(dd, P.n) / P.n[1];   // (the floor's height over p)
                if (h > 0.05f && h < 4.5f) { const float q[3] = {p[0], p[1] + h, p[2]}; if (col_on_poly(P, q, 0.5f)) return true; }
            }
        return false;
    };
    const uint32_t RED = 0xF03030B4u;
    struct T3 { float p[3][3]; int depth; };
    std::vector<T3> st;
    auto emit = [&](const float (*p)[3]) { CcPg g; g.n = 3; for (int k = 0; k < 3; k++) for (int q = 0; q < 3; q++) g.p[k][q] = p[k][q]; cc_fan(fill, &g, RED); };
    auto tri = [&](const V3& A, const V3& B, const V3& C, bool test) {
        T3 t0{{{A.x, A.y, A.z}, {B.x, B.y, B.z}, {C.x, C.y, C.z}}, 0};
        float u[3], v[3], n[3]; cc_sub(t0.p[1], t0.p[0], u); cc_sub(t0.p[2], t0.p[0], v); cc_cross(u, v, n);
        if (cc_dot(n, n) < 1e-8f) return;
        if (!test) { emit(t0.p); return; }
        const bool flat = n[1] * n[1] > 0.81f * cc_dot(n, n);   // (level: a deck's or a slab's bottom has the floor over it)
        st.clear(); st.push_back(t0);
        while (!st.empty()) {
            const T3 t = st.back(); st.pop_back();
            float e = 0; for (int k = 0; k < 3; k++) { float dd[3]; cc_sub(t.p[(k + 1) % 3], t.p[k], dd); e = std::max(e, cc_dot(dd, dd)); }
            if (e > 64 && t.depth < 6) {                 // (in 4: the corners and the edges' middles)
                float m[3][3]; for (int k = 0; k < 3; k++) for (int q = 0; q < 3; q++) m[k][q] = (t.p[k][q] + t.p[(k + 1) % 3][q]) / 2;
                const float* c4[4][3] = {{t.p[0], m[0], m[2]}, {m[0], t.p[1], m[1]}, {m[2], m[1], t.p[2]}, {m[0], m[1], m[2]}};
                for (auto& c : c4) { T3 s; s.depth = t.depth + 1; for (int k = 0; k < 3; k++) for (int q = 0; q < 3; q++) s.p[k][q] = c[k][q]; st.push_back(s); }
                continue;
            }
            float c[3]; for (int q = 0; q < 3; q++) c[q] = (t.p[0][q] + t.p[1][q] + t.p[2][q]) / 3;
            if (!covered(c) && !(flat && under(c))) {
                emit(t.p); (*n_red)++;
                static const bool dbg = getenv("SNC_EDCOLDBG") != nullptr;
                if (dbg && *n_red % 2000 == 1) {           // (tests) a red piece: the nearest polygons' plane distances
                    auto it = grid.find({(int)floorf(c[0] / S), (int)floorf(c[2] / S)});
                    float bd = 1e9f; int bi = -1;
                    if (it != grid.end()) for (int i : it->second) { float dd[3]; cc_sub(c, PL[i].c[0], dd); const float pd = fabsf(cc_dot(dd, PL[i].n)); if (pd < bd) { bd = pd; bi = i; } }
                    fprintf(stderr, "colred: at %.1f %.1f %.1f (piece %.1f long): %d polygons in its cell, nearest plane %.2f (polygon %d, on it %d)\n", c[0], c[1], c[2], sqrtf(e),
                            it == grid.end() ? 0 : (int)it->second.size(), bd, bi, bi >= 0 ? (int)col_on_poly(PL[bi], c, 5.0f) : -1);
                }
            }
        }
    };
    for (size_t i = 0; i + 2 < g_road_plain.size(); i += 3) tri(g_road_plain[i], g_road_plain[i + 1], g_road_plain[i + 2], true);   // the roads
    for (auto& [png, vs] : g_road_tex)
        for (size_t i = 0; i + 2 < vs.size(); i += 3)
            tri(V3{vs[i].p[0], vs[i].p[1], vs[i].p[2]}, V3{vs[i + 1].p[0], vs[i + 1].p[1], vs[i + 1].p[2]}, V3{vs[i + 2].p[0], vs[i + 2].p[1], vs[i + 2].p[2]}, true);
    const int red_roads = *n_red;
    const Ground& GR = g_ground;                          // the ground as drawn (its cells' two triangles, as Ground::ray_hit)
    if (GR.on && !GR.H.empty())
        for (int a = 0; a < GR.nx; a++) for (int b = 0; b < GR.nz; b++) {
            if (!GR.cell_shown(a, b)) continue;
            V3 q[4]; GR.cell_quad(a, b, q);
            if (!GR.jm.empty() && quad_split13(q)) { tri(q[1], q[2], q[3], true); tri(q[1], q[3], q[0], true); }
            else { tri(q[0], q[1], q[2], true); tri(q[0], q[2], q[3], true); }
        }
    SDL_Log("colview collision: red pieces: roads %d, ground %d", red_roads, *n_red - red_roads);
    for (int k = 0; k < (int)E.trk.objects.size(); k++) {   // objects: one of their own polygons in their box, or all red
        const Obj& o = E.trk.objects[k]; const std::string& ty = o.type;
        if (!(ty == "scenery" || ty == "model" || ty == "sign" || ty == "picture" || ty == "shape" || ty == "plant") || layer_hidden(o)) continue;
        V3 c8[8]; const bool hb = obj_box(o, c8);
        const bool tr = k < (int)g_pick_rng.size() && g_pick_rng[k].second > g_pick_rng[k].first;
        if (!hb && !tr) continue;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        auto grow = [&](const V3& p) { const float v[3] = {p.x, p.y, p.z}; for (int q = 0; q < 3; q++) { lo[q] = std::min(lo[q], v[q]); hi[q] = std::max(hi[q], v[q]); } };
        if (hb) for (auto& p : c8) grow(p);
        if (tr) for (int i = g_pick_rng[k].first; i < g_pick_rng[k].second; i++) grow(g_pick_tris[i]);
        for (int q = 0; q < 3; q++) { lo[q] -= 0.5f; hi[q] += 0.5f; }
        bool hit = false;
        for (int i = 0; i < (int)PL.size() && !hit; i++) {
            const char kd = i < (int)g_col_src.size() ? g_col_src[i] : 0;
            if (g_col_src.empty() ? mid[i][1] < lo[1] + 1.0f : kd != 'o') continue;   // (no .src: not the floor under it)
            hit = mid[i][0] >= lo[0] && mid[i][0] <= hi[0] && mid[i][1] >= lo[1] && mid[i][1] <= hi[1] && mid[i][2] >= lo[2] && mid[i][2] <= hi[2];
        }
        if (hit) continue;
        (*n_obj)++;
        if (tr) for (int i = g_pick_rng[k].first; i + 2 < g_pick_rng[k].second; i += 3) tri(g_pick_tris[i], g_pick_tris[i + 1], g_pick_tris[i + 2], false);
        else for (auto& f : BOX_FACES) { tri(c8[f[0]], c8[f[1]], c8[f[2]], false); tri(c8[f[0]], c8[f[2]], c8[f[3]], false); }
    }
}
// layers: the picked object(s) into one ("": none); a new one ("Layer N")
static std::string new_layer_name() {
    for (int n = (int)E.trk.layers.size() + 1;; n++) { const std::string nm = "Layer " + std::to_string(n); bool used = false; for (auto& L : E.trk.layers) used |= L.name == nm; if (!used) return nm; }
}
static void set_layer(const std::string& name) {
    E.snapshot();
    if (!g_multi.empty()) for (int k : g_multi) E.trk.objects[k].layer = name;
    else if (E.obj >= 0 && E.obj < (int)E.trk.objects.size()) E.trk.objects[E.obj].layer = name;
    E.changed();
    g_status = name.empty() ? "Out of its layer." : "In layer " + name + " (View: hide or lock it).";
}
static void layer_menu(const std::string& cur) {          // (the right-click menu's Layer submenu)
    if (ImGui::MenuItem("None", nullptr, cur.empty())) set_layer("");
    for (auto& L : E.trk.layers) if (ImGui::MenuItem(L.name.c_str(), nullptr, cur == L.name)) set_layer(L.name);
    ImGui::Separator();
    if (ImGui::MenuItem("A new layer")) { E.trk.layers.push_back(Layer{new_layer_name()}); set_layer(E.trk.layers.back().name); }
}
static void layers_panel() {                               // (View menu) every layer: shown, locked, its name, how many
    int del = -1;
    for (int i = 0; i < (int)E.trk.layers.size(); i++) {
        Layer& L = E.trk.layers[i]; ImGui::PushID(i);
        bool shown = !L.hidden;
        if (ImGui::Checkbox("##sh", &shown)) { L.hidden = !shown; E.geo_dirty = true; E.dirty = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shown in the editor (the race has it either way)");
        ImGui::SameLine(); ImGui::Checkbox("##lk", &L.locked); if (ImGui::IsItemEdited()) E.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Locked: not picked or moved in the 3D view");
        ImGui::SameLine(); char nb[64]; snprintf(nb, sizeof nb, "%s", L.name.c_str()); ImGui::SetNextItemWidth(150);
        if (ImGui::InputText("##nm", nb, sizeof nb, ImGuiInputTextFlags_EnterReturnsTrue) && nb[0]) {
            bool used = false; for (auto& Q : E.trk.layers) used |= &Q != &L && Q.name == nb;
            if (!used) { E.snapshot(); for (auto& o : E.trk.objects) if (o.layer == L.name) o.layer = nb; L.name = nb; E.dirty = true; }
        }
        int n = 0; for (auto& o : E.trk.objects) n += o.layer == L.name;
        ImGui::SameLine(); ImGui::TextDisabled("%d", n);
        ImGui::SameLine(); if (ImGui::SmallButton("X")) del = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove the layer (its objects stay, in no layer)");
        ImGui::PopID();
    }
    if (del >= 0) { E.snapshot(); for (auto& o : E.trk.objects) if (o.layer == E.trk.layers[del].name) o.layer.clear(); E.trk.layers.erase(E.trk.layers.begin() + del); E.changed(); }
    if (ImGui::Button("New layer")) { E.snapshot(); E.trk.layers.push_back(Layer{new_layer_name()}); E.dirty = true; }
    if (E.trk.layers.empty()) { ImGui::SameLine(); ImGui::TextDisabled("Put objects in one: right-click them, Layer."); }
    else { ImGui::SameLine(); ImGui::TextDisabled("Tick: shown / locked"); }
}
static void place_extras(Obj& o) {
    {                                                    // its layer
        ImGui::TextDisabled("Layer"); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##olayer", o.layer.empty() ? "None" : o.layer.c_str())) { layer_menu(o.layer); ImGui::EndCombo(); }
        if (obj_locked(o)) ImGui::TextColored(ImVec4(1, 0.8f, 0.4f, 1), "Its layer is locked: it is not moved in the 3D view.");
    }
    if (o.type == "finish" || o.type == "checkpoint") return;
    if (g_along_open) { ImGui::SetNextItemOpen(true); g_along_open = false; }
    if (!ImGui::CollapsingHeader("Copies along the road")) return;
    ImGui::PushItemWidth(-1);
    ImGui::TextDisabled("Every"); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
    ImGui::DragFloat("##alstep", &g_along_step, 0.5f, 4, 400, "%.0f");
    ImGui::TextDisabled("For"); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
    ImGui::DragFloat("##allen", &g_along_len, 2, 10, 20000, "%.0f");
    const char* sides[] = {"Its side", "Both sides"};
    ImGui::TextDisabled("Sides"); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##alside", &g_along_side, sides, 2);
    ImGui::PopItemWidth();
    const int k = E.obj, n = along_copies(k, false);
    ImGui::BeginDisabled(n == 0);
    if (ImGui::Button(n ? ("Place " + std::to_string(n) + " copies").c_str() : "No road near it", ImVec2(-1, 26))) {
        E.snapshot(); along_copies(k, true); E.obj = k; E.changed();
        g_status = "Placed " + std::to_string(n) + " copies along the road (Ctrl+Z takes them away).";
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("From the road point nearest it, along the road's way: at its distance from the middle, turned with the road.");
}
// ---- the measure tool (M): two clicks; the distance, the flat distance and the height between them
static bool g_meas_on = false; static int g_meas_n = 0; static V3 g_meas[2];
// ---- the drive preview (P): a marker along the race route (E.net.R[0]) at a set speed, through road jumps and launch
// pads as flown (a pad's landing spot at random, by its chances), a speed pad speeds it up; the camera can follow it
static bool g_drive_on = false, g_drive_cam = true, g_drive_pause = false;
static float g_drive_s = 0, g_drive_speed = 55, g_drive_boost = 0, g_drive_cool = 0;
static V3 g_drive_p{0, 0, 0}; static float g_drive_d[2] = {0, 1}; static int g_drive_pad = -1;
static struct { bool on = false; V3 a, b; float t = 0, T = 1, t1 = 0; } g_fly;
static float route_s_near(const RoadN& A, float x, float z) {     // the race route's distance at the sample nearest x, z
    int bi = 0; float bd = 1e30f;
    for (int i = 0; i < A.n; i++) { const float d = std::hypot(A.c[i].x - x, A.c[i].z - z); if (d < bd) { bd = d; bi = i; } }
    return A.arc[bi];
}
static void drive_at(const RoadN& A, float s, V3* p, float* dx, float* dz) {
    int i = (int)(std::upper_bound(A.arc.begin(), A.arc.begin() + A.n, s) - A.arc.begin()) - 1;
    i = std::clamp(i, 0, A.n - 1);
    int j = A.nxt(i); if (j == i) { i = A.prv(i); j = A.nxt(i); }
    const float s1 = (j == 0 && A.closed) ? A.length : A.arc[j], t = std::clamp((s - A.arc[i]) / std::max(1e-4f, s1 - A.arc[i]), 0.0f, 1.0f);
    *p = lerp3(A.c[i], A.c[j], t);
    float ex = A.c[j].x - A.c[i].x, ez = A.c[j].z - A.c[i].z, l = std::hypot(ex, ez); if (l < 1e-6f) l = 1;
    *dx = ex / l; *dz = ez / l;
    for (const auto& J : A.jumps) {                          // in the air over a road jump: its flight
        float a0 = A.arc[J.i0], a1 = A.arc[J.i1], ss = s;
        if (a1 < a0) { a1 += A.length; if (ss < a0) ss += A.length; }
        if (ss < a0 || ss > a1 || a1 - a0 < 1e-3f) continue;
        const Flight F = jump_flight(A, J); if (F.path.size() < 2) break;
        const float u = (ss - a0) / (a1 - a0) * (F.path.size() - 1);
        const int q = std::min((int)u, (int)F.path.size() - 2);
        *p = lerp3(F.path[q], F.path[q + 1], u - q);
        break;
    }
}
static void drive_step(Cam& cam, float dt) {
    if (!g_drive_on) return;
    if (E.net.R.empty() || E.net.R[0].n < 2 || E.net.R[0].arc.size() < (size_t)E.net.R[0].n) { g_drive_on = false; g_status = "Drive preview: draw a race route first."; return; }
    const RoadN& A = E.net.R[0];
    if (g_drive_pause) dt = 0;
    dt = std::min(dt, 0.1f);
    if (g_fly.on) {                                         // flying from a launch pad
        g_fly.t += dt; const float t = std::min(g_fly.t, g_fly.T);
        g_drive_p = lerp3(g_fly.a, g_fly.b, t / g_fly.T); g_drive_p.y = g_fly.a.y + KART_G * g_fly.t1 * t - KART_G * t * t / 2;
        if (g_fly.t >= g_fly.T) { g_fly.on = false; g_drive_s = route_s_near(A, g_fly.b.x, g_fly.b.z); }
    } else {
        g_drive_boost = std::max(0.0f, g_drive_boost - dt); g_drive_cool = std::max(0.0f, g_drive_cool - dt);
        g_drive_s += dt * g_drive_speed * (g_drive_boost > 0 ? 1.5f : 1.0f);
        if (g_drive_s >= A.length) g_drive_s = A.closed ? fmodf(g_drive_s, A.length) : 0;
        drive_at(A, g_drive_s, &g_drive_p, &g_drive_d[0], &g_drive_d[1]);
        for (int k = 0; k < (int)E.trk.objects.size(); k++) {   // a speed / launch pad under it
            const Obj& o = E.trk.objects[k];
            if (o.type != "launch" && o.type != "boost") continue;
            if (k == g_drive_pad && g_drive_cool > 0) continue;
            const float r = o.yaw * 0.01745329f, fx = sinf(r), fz = cosf(r), ux = g_drive_p.x - o.x, uz = g_drive_p.z - o.z;
            if (std::fabs(ux * fx + uz * fz) > 5 || std::fabs(ux * fz - uz * fx) > std::max(3.0f, o.size) + 1 || std::fabs(g_drive_p.y - o.y) > 6) continue;
            if (!o.pad_anydir && g_drive_d[0] * fx + g_drive_d[1] * fz < 0.3f) continue;
            g_drive_pad = k; g_drive_cool = 1.0f;
            if (o.type == "boost") { g_drive_boost = 1.5f; continue; }
            float tot = o.lchance; for (auto& L : o.lands) tot += std::max(0.0f, L[3]);
            float pick = tot * (float)rand() / RAND_MAX; int sp = 0;
            if (pick >= o.lchance) { pick -= o.lchance; for (int q = 0; q < (int)o.lands.size(); q++) { if (pick < o.lands[q][3]) { sp = q + 1; break; } pick -= std::max(0.0f, o.lands[q][3]); sp = q + 1; } }
            const V3 b = sp ? V3{o.lands[sp - 1][0], o.lands[sp - 1][1], o.lands[sp - 1][2]} : V3{o.tx, o.ty, o.tz};
            const float D = std::max(1.0f, std::hypot(b.x - o.x, b.z - o.z)), top = std::max(o.y, b.y) + std::max(6.0f, LAUNCH_RISE * D);
            g_fly.on = true; g_fly.a = V3{o.x, o.y, o.z}; g_fly.b = b; g_fly.t = 0;
            g_fly.t1 = sqrtf(2 * (top - o.y) / KART_G); g_fly.T = g_fly.t1 + sqrtf(2 * (top - b.y) / KART_G);
            g_drive_d[0] = (b.x - o.x) / D; g_drive_d[1] = (b.z - o.z) / D;
            if (!o.lands.empty()) g_status = "Drive preview: the launch pad sent it to landing spot " + std::to_string(sp + 1) + ".";
            break;
        }
    }
    if (g_drive_cam) {                                       // the camera behind it
        if (cam.top) { cam.pos[0] = g_drive_p.x; cam.pos[2] = g_drive_p.z; }
        else {
            const float want = atan2f(g_drive_d[0], -g_drive_d[1]), k = std::min(1.0f, dt * 5);
            float d = want - cam.yaw; while (d > 3.14159f) d -= 6.28318f; while (d < -3.14159f) d += 6.28318f;
            cam.yaw += d * k; cam.pitch += (-0.28f - cam.pitch) * k;
            float f[3]; cam.fwd(f);
            const float tgt[3] = {g_drive_p.x - f[0] * 26, g_drive_p.y + 3 - f[1] * 26, g_drive_p.z - f[2] * 26};
            for (int q = 0; q < 3; q++) cam.pos[q] += (tgt[q] - cam.pos[q]) * (dt > 0 ? std::min(1.0f, dt * 8) : 1.0f);
        }
    }
}
static void drive_start(float s) {
    if (E.net.R.empty() || E.net.R[0].n < 2) { g_status = "Drive preview: draw a race route first."; return; }
    g_drive_on = true; g_drive_pause = false; g_fly.on = false; g_drive_s = s; g_drive_boost = 0; g_drive_pad = -1;
    g_status = "Drive preview (P to stop).";
}
// the right-click menu's own lines (where it was clicked: g_ctx_pt)
static void view_menu_extra(int) {
    ImGui::Separator();
    if (ImGui::MenuItem("Measure from here", "M", false, g_ctx_hit)) { g_meas_on = true; g_meas[0] = g_ctx_pt; g_meas_n = 1; }
    const bool route = !E.net.R.empty() && E.net.R[0].n >= 2;
    if (g_drive_on) { if (ImGui::MenuItem("Stop the drive preview", "P")) g_drive_on = false; }
    else if (ImGui::MenuItem("Drive preview from here", "P", false, route)) drive_start(g_ctx_hit ? route_s_near(E.net.R[0], g_ctx_pt.x, g_ctx_pt.z) : 0.0f);
}
static float g_drive_arg = -1; static bool g_ctx_arg = false;   // (tests: --drive, --ctx)
static int g_ux_open = 0, g_ux_test = 0;   // (tests: --viewmenu 1 / --hist 2 open them; --hist: a few edits first; --thumb; --layer)
// ---- the History list: each undo step's time and what it changed (the project JSON's lines compared)
static std::string type_name(const std::string& t) {
    static const std::map<std::string, std::string> N = {{"item", "Item box"}, {"row", "Row of item boxes"}, {"potion", "Potion"}, {"boost", "Speed pad"},
        {"launch", "Launch pad"}, {"creature", "Creature"}, {"knight", "Knight"}, {"scenery", "Game model"}, {"model", "Model"}, {"sign", "Sign"},
        {"house", "House"}, {"plant", "Plant"}, {"piece", "Piece"}, {"shape", "Shape"}, {"sound", "Sound"}, {"mover", "Mover"}, {"lever", "Lever"}, {"timer", "Timer"},
        {"counter", "Counter"}, {"breakable", "Breakable"}, {"finish", "Finish line"}, {"checkpoint", "Checkpoint"}};
    auto it = N.find(t); return it == N.end() ? t : it->second;
}
static std::string hist_desc(const std::string& a, const std::string& b) {
    auto lines = [](const std::string& s) { std::vector<std::string> v; size_t p = 0; while (p <= s.size()) { size_t q = s.find('\n', p); if (q == std::string::npos) q = s.size(); v.push_back(s.substr(p, q - p)); p = q + 1; } return v; };
    auto is_obj = [](const std::string& l) { return l.rfind("  {\"type\": \"", 0) == 0; };
    auto type_of = [](const std::string& l) { size_t p = l.find('"', 12); return p == std::string::npos ? std::string() : l.substr(12, p - 12); };
    auto rest_of = [](const std::string& l) { size_t p = l.find("\"yaw\": "); if (p == std::string::npos) return l; p = l.find_first_of(",}", p); return p == std::string::npos ? std::string() : l.substr(p); };
    const auto A = lines(a), B = lines(b);
    std::vector<std::string> oa, ob, ra, rb;
    for (auto& l : A) (is_obj(l) ? oa : ra).push_back(l);
    for (auto& l : B) (is_obj(l) ? ob : rb).push_back(l);
    auto one = [&](const std::map<std::string, int>& m) { std::string s; for (auto& [t, n] : m) s += (s.empty() ? "" : ", ") + (n > 1 ? std::to_string(n) + " x " : "") + type_name(t); return s; };
    if (oa.size() != ob.size()) {                            // objects added / taken away (by type)
        std::map<std::string, int> ca, cb, diff; for (auto& l : oa) ca[type_of(l)]++; for (auto& l : ob) cb[type_of(l)]++;
        const bool add = ob.size() > oa.size();
        for (auto& [t, n] : add ? cb : ca) { const int d = n - (add ? ca[t] : cb[t]); if (d > 0) diff[t] = d; }
        return std::string(add ? "Added: " : "Removed: ") + one(diff);
    }
    std::map<std::string, int> moved, changed;
    for (size_t k = 0; k < oa.size(); k++) if (oa[k] != ob[k]) (rest_of(oa[k]) == rest_of(ob[k]) && type_of(oa[k]) == type_of(ob[k]) ? moved : changed)[type_of(ob[k])]++;
    std::string s;
    if (!moved.empty()) s = "Moved: " + one(moved);
    if (!changed.empty()) s += (s.empty() ? "" : "; ") + std::string("Changed: ") + one(changed);
    if (ra.size() != rb.size() || ra != rb) {                // the rest: the first key that differs
        std::string key;
        for (size_t k = 0; k < std::max(ra.size(), rb.size()); k++) {
            const std::string& l = k < ra.size() ? ra[k] : rb[k], &m = k < rb.size() ? rb[k] : ra[k];
            if (l == m) continue;
            if (l.find("\"width\"") != std::string::npos && l.find("\"x\"") != std::string::npos) { key = "Road"; break; }
            size_t p = l.find('"'); size_t q = p == std::string::npos ? p : l.find('"', p + 1);
            key = p != std::string::npos && q != std::string::npos ? l.substr(p + 1, q - p - 1) : "track"; break;
        }
        static const std::map<std::string, std::string> K = {{"roads", "Road"}, {"ground_edits", "Ground"}, {"cells", "Ground"}, {"atmosphere", "Light and fog"},
            {"links", "Logic links"}, {"nodes", "Logic nodes"}, {"layers", "Layers"}, {"zones", "Zones"}, {"hazards", "Hazards"}, {"rooms", "Rooms"}, {"item_odds", "Item odds"}};
        auto it = K.find(key);
        if (!key.empty()) s += (s.empty() ? "" : "; ") + (it != K.end() ? it->second : key == "Road" ? std::string("Road") : "Settings (" + key + ")");
    }
    return s.empty() ? "No change" : s;
}
static void history_list() {
    E.sync_times();
    static std::vector<std::string> du, dr; static int seen_rev = -1;   // (made when the list opens / the track changes)
    const int nu = (int)E.undo.size(), nr = (int)E.redo.size(), SHOW = 30;
    if (ImGui::IsWindowAppearing() || seen_rev != E.rev) {
        seen_rev = E.rev; du.assign(nu, ""); dr.assign(nr, "");
        const std::string cur = track_to_json(E.trk);
        for (int i = std::max(0, nu - SHOW); i < nu; i++) du[i] = hist_desc(E.undo[i], i + 1 < nu ? E.undo[i + 1] : cur);
        for (int i = std::max(0, nr - SHOW); i < nr; i++) dr[i] = hist_desc(i + 1 < nr ? E.redo[i + 1] : cur, E.redo[i]);
    }
    const Uint64 now = SDL_GetTicks();
    auto ago = [&](Uint64 t) { const Uint64 s = (now - t) / 1000; char b[32]; if (s < 60) snprintf(b, sizeof b, "%llus ago", (unsigned long long)s); else if (s < 3600) snprintf(b, sizeof b, "%llum ago", (unsigned long long)(s / 60)); else snprintf(b, sizeof b, "%lluh ago", (unsigned long long)(s / 3600)); return std::string(b); };
    ImGui::TextDisabled("History (newest first): click a step to go back to before it");
    int go_undo = 0, go_redo = 0;
    if (nr) {
        for (int i = std::max(0, nr - SHOW); i < nr; i++) {   // undone steps (redo) on top, greyed: the nearest at the bottom
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(("(undone) " + dr[i] + "##r" + std::to_string(i)).c_str())) go_redo = nr - i;
            ImGui::PopStyleColor();
        }
        ImGui::Separator();
    }
    ImGui::TextUnformatted("Now");
    for (int i = nu - 1; i >= std::max(0, nu - SHOW); i--) {
        const std::string lab = du[i] + "##u" + std::to_string(i);
        if (ImGui::Selectable(lab.c_str())) go_undo = nu - i;
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 70); ImGui::TextDisabled("%s", i < (int)E.undo_t.size() ? ago(E.undo_t[i]).c_str() : "");
    }
    if (nu > SHOW) ImGui::TextDisabled("... %d older steps", nu - SHOW);
    if (go_undo) { for (int k = 0; k < go_undo; k++) E.do_undo(); g_status = "Went back " + std::to_string(go_undo) + (go_undo == 1 ? " step." : " steps."); ImGui::CloseCurrentPopup(); }
    if (go_redo) { for (int k = 0; k < go_redo; k++) E.do_redo(); g_status = "Went forward " + std::to_string(go_redo) + (go_redo == 1 ? " step." : " steps."); ImGui::CloseCurrentPopup(); }
}
// ---- the track's menu picture from the editor's camera: the 3D view (nothing picked) cut to the menu's shape (112 x 96),
// saved 4 x large beside the project (<name>_picture.png); "menu_image" (trackbuild.menu_pictures: on, and greyed off)
static int g_thumb_req = 0;
static void menu_picture_request() {
    if (E.path.empty()) { g_status = "Save the project first: the picture is kept beside it."; return; }
    E.obj = -1; g_multi.clear(); g_thumb_req = 3;              // (a couple of frames: drawn with nothing picked)
}
static void menu_picture_take(int vx, int vy, int vw, int vh) {
    const int W0 = 448, H0 = 384;
    int cw = vw, ch = vw * H0 / W0; if (ch > vh) { ch = vh; cw = vh * W0 / H0; }
    const int cx = vx + (vw - cw) / 2, cy = vy + (vh - ch) / 2;
    std::vector<uint8_t> px((size_t)cw * ch * 4), fl(px.size());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(cx, cy, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (int y = 0; y < ch; y++) memcpy(&fl[(size_t)y * cw * 4], &px[(size_t)(ch - 1 - y) * cw * 4], (size_t)cw * 4);
    for (size_t i = 3; i < fl.size(); i += 4) fl[i] = 255;
    SDL_Surface* s = SDL_CreateSurfaceFrom(cw, ch, SDL_PIXELFORMAT_RGBA32, fl.data(), cw * 4);
    SDL_Surface* sm = s ? SDL_ScaleSurface(s, W0, H0, SDL_SCALEMODE_LINEAR) : nullptr;
    std::string base = E.path; { size_t d = base.find_last_of("/\\"), e = base.rfind('.'); if (e != std::string::npos && (d == std::string::npos || e > d)) base = base.substr(0, e); }
    const std::string file = base + "_picture.png";
    const bool ok = sm && SDL_SavePNG(sm, file.c_str());
    if (sm) SDL_DestroySurface(sm);
    if (s) SDL_DestroySurface(s);
    if (ok) { E.snapshot(); E.trk.menu_image = model_rel(norm_path(file), E.path); E.dirty = true; g_status = "The track's picture: " + E.trk.menu_image + " (save the project to keep it)."; }
    else g_status = std::string("Could not save the picture: ") + SDL_GetError();
}
static void menu_picture_ui() {
    if (ImGui::Button("Use this view as the track's picture")) menu_picture_request();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The track menu's picture: the 3D view as it is now (cut to the menu's shape). Else the exporter draws the roads from above.");
    if (!E.trk.menu_image.empty()) {
        ImGui::TextDisabled("%s", E.trk.menu_image.c_str()); ImGui::SameLine();
        if (ImGui::SmallButton("Drawn map instead")) { E.snapshot(); E.trk.menu_image.clear(); E.dirty = true; }
    } else ImGui::TextDisabled("Now: the roads drawn from above.");
}
static int g_haz0 = -1, g_zone0 = -1;
static std::vector<std::pair<float, float>> g_vclicks; static int g_vclick_step = 0, g_vclick_frame = 0; static bool g_pitdraw_arg = false;   // (tests: SDL clicks in the 3D view; a pit's outline drawn)
static int g_hzdrag_q = -1;                                // (tests: --hzdrag q,dx,dy: the picked hazard's / zone's handle q dragged)
static std::string g_shot, g_select, g_open_arg; static int g_shot_frames = 20, g_cat0 = 0, g_tool0 = 1, g_obj0 = -1; static bool g_build, g_test_at_start;
bool g_test_headless;                                    // (--test with --shot: the test game runs headless)
// (tests) --new: start from a blank track; --clicks "x,y;x,y;...": left clicks of the Road tool, in points from the
// 3D view's top left, one per frame; --save <file>: save the project after the last click
static std::vector<std::pair<float, float>> g_clicks; static std::string g_save_arg; static bool g_new_arg, g_top_arg; static float g_cam_arg[5]; static bool g_cam_on; static int frame_clicks;
// (tests) --drag "x0,y0,x1,y1": a left-button drag in window points through ImGui's input (e.g. the right panel's edge)
static float g_drag[4]; static bool g_drag_on; static int g_drag_frame = -1;
// (tests) --wclicks "x,y,z;...": Road tool clicks at world points (projected through the view); --newroad: a new road
// first, as the New road button
static std::vector<V3> g_wclicks; static bool g_newroad_arg;
static float g_scroll_arg = -1;                          // (tests) --scroll y: the tool panel scrolled to y (shots)
// (tests) --wcol <file>: that .wcol in the collision view (as if an export made it); --wcoldump <file>: its polygons
// written as the F1 tool's SNC_TOOLDUMP; --coltint n, --colarrows: view settings; --check: Check collision at start
static bool g_ground_ready = false;                      // (--export waits for it: the ground built and an old project's racing line turned over first)
static std::string g_wcol_arg, g_wcoldump_arg, g_budget_arg, g_testreport_arg, g_export_arg; static bool g_check_arg;   // --budget <json>: that report in the meter; --testreport <json>: a test lap of the track opened; --export <folder>: Export at start
static float g_objmove[2]; static int g_objmove_on; static bool g_objmove_shown;    // (tests) --objmove x,z[,free]: drag the picked object there
static float g_toph_arg;                                 // (tests) --toph h
static int g_selobj_arg = -1;                           // (tests) --selobj k: placed object k selected (shots of its settings)
static float g_mvprev_arg = -1;                          // (tests) --mvpreview f: the selected mover drawn f open
// (tests) --multisel i,j,..: those objects picked together; --boxsel x0,z0,x1,z1: the tool's objects in that box (world);
// --multimove dx,dz; --multiturn a; --multicopy dx,dz; --multidel; --saveprefab name; --placeprefab name,x,z: in that order,
// then --save; --prefabdir folder: prefabs there
static std::vector<int> g_multisel_arg; static float g_boxsel_arg[4], g_mmove_arg[2], g_mturn_arg, g_mcopy_arg[2], g_pplace_arg[2];
static float g_objclick_arg[2]; static bool g_objclick_on;
static float g_clicks_arg[2]; static int g_clicks_n = 0, g_clicks_step = 0;   // (tests) --pickcycle x,y,n: n clicks on one 3D view spot
static int g_gizdrag_from = 0;                            // (tests) --gizdragturn / --gizdragroll k,dx,dy: from object k's turn / turn-over handle
static int g_gdpt[3];                                     // (--gizdragpt: road, point, arrow)
static float g_gizdrag_arg[4]; static int g_gizdrag_phase; static int g_gizdrag_obj = -1;   // (--gizdragobj k,dx,dy: from object k's middle on screen)   // (tests) --gizdrag x0,y0,x1,y1 (3D view points): a left drag
static bool g_fake_mouse; static float g_fake_xy[2];         //  from x0,y0 to x1,y1 (a fake mouse: the real one is not moved)   // (tests) --objclick x,y (3D view points): an object tool's click there
static std::vector<std::pair<float, float>> g_ctrlclick_arg; static float g_ctrlbox_arg[4]; static bool g_ctrlbox_on;   // --ctrlclicks "x,y;..", --ctrlbox x0,y0,x1,y1 (3D view points): as Ctrl+click / Ctrl+drag
static bool g_boxsel_on, g_mmove_on, g_mturn_on, g_mcopy_on, g_mdel_arg, g_mtest_on; static std::string g_saveprefab_arg, g_pplace_name;

int main(int argc, char** argv) {
    if (!SDL_Init(SDL_INIT_VIDEO)) { SDL_Log("SDL_Init: %s", SDL_GetError()); return 1; }
    g_exe_dir = SDL_GetBasePath() ? SDL_GetBasePath() : "";
    g_cache = g_exe_dir + "cache";
    settings_load();
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        bool v = i + 1 < argc;
        if (a == "--build") g_build = true;
        else if (a == "--test") g_test_at_start = true;     // (tests) Test (F5) at start
        else if (a == "--new") g_new_arg = true;
        else if (a == "--top") g_top_arg = true;            // (tests) start in the map view
        else if (a == "--toph" && v) g_toph_arg = (float)atof(argv[++i]);   // (tests) the map view's height
        else if (a == "--populate") g_populate_arg = true;
        else if (a == "--real") g_real = true;              // (tests) Real models on  // (tests) Auto Populate once the project is open (--save: then saved)
        else if (a == "--cam" && v) g_cam_on = sscanf(argv[++i], "%f,%f,%f,%f,%f", &g_cam_arg[0], &g_cam_arg[1], &g_cam_arg[2], &g_cam_arg[3], &g_cam_arg[4]) == 5;   // (tests) x,y,z,yaw,pitch
        else if (a == "--newroad") g_newroad_arg = true;
        else if ((a == "--wclicks" || a == "--wpicks") && v) {
            g_road_draw = a == "--wclicks";              // (tests: clicks draw; --wpicks: Draw off, a click on a road's line adds a point)
            for (const std::string& c : split(argv[++i], ';')) { V3 p; if (sscanf(c.c_str(), "%f,%f,%f", &p.x, &p.y, &p.z) == 3) g_wclicks.push_back(p); }
        }
        else if (a == "--save" && v) g_save_arg = argv[++i];
        else if ((a == "--spdraw" || a == "--spclick") && v) {   // (tests) a racing-line split drawn: world x,z per click (the AI tool open);
            g_spdraw_click = a == "--spclick";                     //  --spclick: plain clicks (a split's point picked, its line: a point added)
            for (const std::string& c : split(argv[++i], ';')) { float x, z; if (sscanf(c.c_str(), "%f,%f", &x, &z) == 2) g_spdraw_arg.push_back({x, z}); }
            g_spdraw_on = !g_spdraw_arg.empty();
        }
        else if (a == "--scroll" && v) g_scroll_arg = (float)atof(argv[++i]);
        else if (a == "--selobj" && v) g_selobj_arg = atoi(argv[++i]);
        else if (a == "--mvpreview" && v) g_mvprev_arg = (float)atof(argv[++i]);
        else if (a == "--nodes") { g_nodes_open = true; g_nodes_all = true; }
        else if (a == "--multisel" && v) { for (const std::string& c : split(argv[++i], ',')) g_multisel_arg.push_back(atoi(c.c_str())); g_mtest_on = true; }
        else if (a == "--boxsel" && v) g_mtest_on = g_boxsel_on = sscanf(argv[++i], "%f,%f,%f,%f", &g_boxsel_arg[0], &g_boxsel_arg[1], &g_boxsel_arg[2], &g_boxsel_arg[3]) == 4;
        else if (a == "--multimove" && v) g_mtest_on = g_mmove_on = sscanf(argv[++i], "%f,%f", &g_mmove_arg[0], &g_mmove_arg[1]) == 2;
        else if (a == "--multiturn" && v) { g_mturn_arg = (float)atof(argv[++i]); g_mtest_on = g_mturn_on = true; }
        else if (a == "--multicopy" && v) g_mtest_on = g_mcopy_on = sscanf(argv[++i], "%f,%f", &g_mcopy_arg[0], &g_mcopy_arg[1]) == 2;
        else if (a == "--multidel") g_mtest_on = g_mdel_arg = true;
        else if (a == "--partpick") { g_part_pick = true; g_part_obj = g_obj0; }   // (tests: the Parts list's click mode on, with --obj before it)
        else if (a == "--pickcycle" && v) { if (sscanf(argv[++i], "%f,%f,%d", &g_clicks_arg[0], &g_clicks_arg[1], &g_clicks_n) != 3) g_clicks_n = 0; }
        else if (a == "--gizdragturn" && v) { g_gizdrag_from = 1; g_gizdrag_phase = sscanf(argv[++i], "%d,%f,%f", &g_gizdrag_obj, &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 3 ? 1 : 0; }
        else if (a == "--gizdragring" && v) { g_gizdrag_phase = sscanf(argv[++i], "%d,%d,%f,%f", &g_gizdrag_obj, &g_gizdrag_from, &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 4 ? 1 : 0; }   // (k,ring 6-9,dx,dy)
        else if (a == "--gizdragobj" && v) { g_gizdrag_phase = sscanf(argv[++i], "%d,%f,%f", &g_gizdrag_obj, &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 3 ? 1 : 0; }
        else if (a == "--gizdragpt" && v) { g_gizdrag_obj = -3; g_gizdrag_phase = sscanf(argv[++i], "%d,%d,%d,%f,%f", &g_gdpt[0], &g_gdpt[1], &g_gdpt[2], &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 5 ? 1 : 0; }   // (road r's point i, its arrow ax 2-4, dx, dy)
        else if (a == "--gizdrag" && v) g_gizdrag_phase = sscanf(argv[++i], "%f,%f,%f,%f", &g_gizdrag_arg[0], &g_gizdrag_arg[1], &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 4 ? 1 : 0;
        else if (a == "--objclick" && v) { g_objclick_on = sscanf(argv[++i], "%f,%f", &g_objclick_arg[0], &g_objclick_arg[1]) == 2; g_mtest_on = true; }
        else if (a == "--ctrlclicks" && v) { for (const std::string& c : split(argv[++i], ';')) { float x, y; if (sscanf(c.c_str(), "%f,%f", &x, &y) == 2) g_ctrlclick_arg.push_back({x, y}); } g_mtest_on = true; }
        else if (a == "--ctrlbox" && v) g_mtest_on = g_ctrlbox_on = sscanf(argv[++i], "%f,%f,%f,%f", &g_ctrlbox_arg[0], &g_ctrlbox_arg[1], &g_ctrlbox_arg[2], &g_ctrlbox_arg[3]) == 4;
        else if (a == "--saveprefab" && v) { g_saveprefab_arg = argv[++i]; g_mtest_on = true; }
        else if (a == "--placeprefab" && v) { std::vector<std::string> q = split(argv[++i], ','); if (q.size() == 3) { g_pplace_name = q[0]; g_pplace_arg[0] = (float)atof(q[1].c_str()); g_pplace_arg[1] = (float)atof(q[2].c_str()); g_mtest_on = true; } }
        else if (a == "--prefabdir" && v) g_prefab_dir_arg = argv[++i];
        else if (a == "--objmove" && v) { const char* q = argv[++i]; g_objmove_on = sscanf(q, "%f,%f", &g_objmove[0], &g_objmove[1]) == 2; g_snap_free_arg = strstr(q, "free") != nullptr; }
        else if (a == "--wcol" && v) { g_wcol_arg = argv[++i]; g_col.show = true; }
        else if (a == "--wcoldump" && v) g_wcoldump_arg = argv[++i];
        else if (a == "--coltint" && v) g_col.tint = atoi(argv[++i]);
        else if (a == "--colarrows") g_col.arrows = true;
        else if (a == "--check") g_check_arg = true;
        else if (a == "--export" && v) g_export_arg = argv[++i];
        else if (a == "--budget" && v) g_budget_arg = argv[++i];
        else if (a == "--testreport" && v) g_testreport_arg = argv[++i];
        else if (a == "--clicks" && v) {
            g_road_draw = true;                          // (tests: clicks draw)
            for (const std::string& c : split(argv[++i], ';')) { float x, y; if (sscanf(c.c_str(), "%f,%f", &x, &y) == 2) g_clicks.push_back({x, y}); }
        }
        else if (a == "--shot" && v) { g_shot = argv[++i]; g_settings_ro = true; }
        else if (a == "--frames" && v) g_shot_frames = atoi(argv[++i]);
        else if (a == "--cache" && v) g_cache = argv[++i];
        else if (a == "--port" && v) g_port = argv[++i];
        else if (a == "--select" && v) g_select = argv[++i];
        else if (a == "--cat" && v) g_cat0 = atoi(argv[++i]);
        else if (a == "--project" && v) g_open_arg = argv[++i];
        else if (a == "--tool" && v) g_tool0 = atoi(argv[++i]);
        else if (a == "--cside" && v) g_cside_arg = atoi(argv[++i]);
        else if (a == "--obj" && v) g_obj0 = atoi(argv[++i]);   // (tests: object k picked at the start)
        else if (a == "--haz" && v) g_haz0 = atoi(argv[++i]);   // (tests: hazard / zone k picked at the start)
        else if (a == "--zone" && v) g_zone0 = atoi(argv[++i]);
        else if (a == "--pitdraw") g_pitdraw_arg = true;
        else if (a == "--vclicks" && v) { for (const std::string& c : split(argv[++i], ';')) { float x, y; if (sscanf(c.c_str(), "%f,%f", &x, &y) == 2) g_vclicks.push_back({x, y}); } }
        else if (a == "--hzdrag" && v) { g_gizdrag_obj = -4; g_gizdrag_phase = sscanf(argv[++i], "%d,%f,%f", &g_hzdrag_q, &g_gizdrag_arg[2], &g_gizdrag_arg[3]) == 3 ? 1 : 0; }
        else if (a == "--ptab" && v) g_ptab_want = atoi(argv[++i]);   // (tests: the Picked window's tab, 0 Settings, 1 Place)
        else if (a == "--measure" && v) { float q[6] = {}; sscanf(argv[++i], "%f,%f,%f,%f,%f,%f", q, q + 1, q + 2, q + 3, q + 4, q + 5);   // (tests)
                                         g_meas_on = true; g_meas_n = 2; g_meas[0] = V3{q[0], q[1], q[2]}; g_meas[1] = V3{q[3], q[4], q[5]}; }
        else if (a == "--drive" && v) g_drive_arg = (float)atof(argv[++i]);   // (tests: the drive preview from this far along)
        else if (a == "--ctx" && v) { sscanf(argv[++i], "%f,%f", &g_rc_xy[0], &g_rc_xy[1]); g_ctx_arg = true; }   // (tests: the right-click menu there)
        else if (a == "--hidepanels") g_panels_hidden = true;
        else if (a == "--viewmenu") g_ux_test |= 1;
        else if (a == "--hist") g_ux_test |= 2;
        else if (a == "--thumb") g_ux_test |= 4;
        else if (a == "--layer") g_ux_test |= 8;
        else if (a == "--along" && v) { g_ux_test |= 16; sscanf(argv[++i], "%f,%f,%d", &g_along_step, &g_along_len, &g_along_side); }   // (tests: copies of --obj along the road)
        else if (a == "--road" && v) g_road0 = atoi(argv[++i]);          // (tests) the road picked (1 = the first)
        else if (a == "--gbrush" && v) { for (const std::string& c : split(argv[++i], ';')) { std::array<float, 5> s{}; if (sscanf(c.c_str(), "%f,%f,%f,%f,%f", &s[0], &s[1], &s[2], &s[3], &s[4]) == 5) g_gbrush_arg.push_back(s); } }
        else if (a == "--gtex" && v) g_gtex_arg = argv[++i];
        else if (a == "--galt") g_galt_arg = true;
        else if (a == "--gdump" && v) g_gdump_arg = argv[++i];
        else if (a == "--bgrid" && v) g_bgrid_arg = argv[++i];
        else if (a == "--tdump" && v) g_tdump_arg = argv[++i];
        else if (a == "--grule" && v) g_grule_arg = argv[++i];
        else if (a == "--gsoft") g_gsoft_arg = true;
        else if (a == "--gsmooth") g_gsmooth_arg = true;
        else if (a == "--gback") GROUND_PLACE_BACK = true;              // (tests) Place puts down backdrop
        else if (a == "--gsize" && v) g_gsize_arg = atoi(argv[++i]);      // (tests) the Grid size (Place, Grid size): 5, 10, 20
        else if (a == "--gsurf" && v) g_gsurf_arg = atoi(argv[++i]);    // (tests) the Surface brush's surface: a material id or 100000 + speed * 1000 + grip
        else if (a == "--nosceneryview") g_scenery_view = false;       // (tests) Disable Scenery view
        else if (a == "--ggrid" && v) { for (const std::string& s : split(argv[++i], ',')) g_ggrid_arg.push_back((float)atof(s.c_str())); }
        else if (a == "--gstroke" && v) g_gstroke_n = sscanf(argv[++i], "%f,%f,%f,%f", &g_gstroke[0], &g_gstroke[1], &g_gstroke[2], &g_gstroke[3]) == 4 ? 0 : -1;
        else if (a == "--gtool" && v) g_gtool_arg = atoi(argv[++i]);
        else if (a == "--gmode" && v) g_gmode = std::clamp(atoi(argv[++i]), 0, 4);
        else if (a == "--rdump" && v) g_rdump_arg = argv[++i];
        else if (a == "--rline" && v) { for (const std::string& c : split(argv[++i], ';')) if (!c.empty()) g_rline_arg.push_back(c); }
        else if (a == "--rlmouse" && v) {
            for (const std::string& c : split(argv[++i], ';')) { std::array<float, 4> m{}; if (sscanf(c.c_str(), "%f,%f,%f,%f", &m[0], &m[1], &m[2], &m[3]) == 4) g_rlmouse_arg.push_back(m); }
        }
        else if (a == "--gpaint") g_path_paint = true;                  // (tests) Path / Ramp: "Paint it" on (with --gtex)
        else if (a == "--gundo" && v) g_gundo_arg = atoi(argv[++i]);
        else if (a == "--gmouse" && v) { for (const std::string& c : split(argv[++i], ';')) { std::array<float, 7> q{}; if (sscanf(c.c_str(), "%f,%f,%f,%f,%f,%f,%f", &q[0], &q[1], &q[2], &q[3], &q[4], &q[5], &q[6]) == 7) g_gmouse_arg.push_back(q); } }
        else if (a == "--gsel" && v) g_ts_sel = atoi(argv[++i]);
        else if (a == "--ghard" && v) g_ghard_arg = strtof(argv[++i], nullptr);
        else if (a == "--gfollow" && v) g_gfollow_arg = atoi(argv[++i]) ? 1 : 0;
        else if (a == "--glevel" && v) g_glevel_arg = atoi(argv[++i]) ? 1 : 0;
        else if (a == "--gsides" && v) { if (sscanf(argv[++i], "%d,%d", &g_gsides_arg[0], &g_gsides_arg[1]) != 2) g_gsides_arg[0] = -1; }
        else if (a == "--dropat" && v) g_dropat_arg = argv[++i];
        else if (a == "--gwire") g_ground_wire = true;
        else if (a == "--gjoin" && v) GROUND_JOIN = atoi(argv[++i]) != 0;   // (tests: Place with "Join to the road's edge")
        else if (a == "--gshape" && v) {
            for (const std::string& c : split(argv[++i], ';')) {
                char kd[32] = ""; float f[7] = {0, 0, 0, 0, 0, 0, 0}; int st = 4, gr = 1;
                const int n = sscanf(c.c_str(), "%31[a-z],%f,%f,%f,%f,%f,%f,%f,%d,%d", kd, &f[0], &f[1], &f[2], &f[3], &f[4], &f[5], &f[6], &st, &gr);
                int kind = -1; for (int k = 0; k < TS_KINDS; k++) if (!strcmp(kd, TERRAIN_KEYS[k])) kind = k;
                if (n < 3 || kind < 0) continue;
                TerrainShape t = terrain_new(kind, f[0], f[1]);
                if (n >= 4) t.yaw = f[2];
                if (n >= 5) t.width = f[3];
                if (n >= 6) t.length = f[4];
                if (n >= 7) t.height = f[5];
                if (n >= 8) t.top = f[6];
                if (n >= 9) t.steps = st;
                if (n >= 10) t.ground = gr != 0;
                terrain_snap(t); g_gshape_arg.push_back(t);
            }
        }
        else if ((a == "--garea" || a == "--gpath") && v) {
            for (const std::string& c : split(argv[++i], ';')) {
                std::vector<float> f; for (const std::string& q : split(c, ',')) f.push_back(strtof(q.c_str(), nullptr));
                if (a == "--garea" && f.size() >= 7) g_garea_arg.push_back(f);
                if (a == "--gpath" && f.size() >= 5) g_gpath_arg.push_back(f);
            }
        }
        else if (a == "--gramp" && v) { for (const std::string& c : split(argv[++i], ';')) { std::array<float, 5> q{}; if (sscanf(c.c_str(), "%f,%f,%f,%f,%f", &q[0], &q[1], &q[2], &q[3], &q[4]) == 5) g_gramp_arg.push_back(q); } }
        else if (a == "--drag" && v) g_drag_on = sscanf(argv[++i], "%f,%f,%f,%f", &g_drag[0], &g_drag[1], &g_drag[2], &g_drag[3]) == 4;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24); SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1); SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 4);
    SDL_Window* win = SDL_CreateWindow("SnC Track Editor", 1600, 900, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                       (g_shot.empty() ? 0 : SDL_WINDOW_HIDDEN));
    if (!win) { SDL_Log("window: %s", SDL_GetError()); return 1; }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx || !gl_load()) { SDL_Log("OpenGL 3.3: %s", SDL_GetError()); return 1; }
    SDL_GL_MakeCurrent(win, ctx); SDL_GL_SetSwapInterval(1);
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    {   // the look: Windows' Segoe UI (else ImGui's own font), neutral greys, one blue for what is picked or on
        const char* FONTS[] = {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf"};
        for (const char* f : FONTS) if (file_exists(f) && io.Fonts->AddFontFromFileTTF(f, 17.0f)) break;
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowRounding = 0; st.ChildRounding = 4; st.FrameRounding = 4; st.PopupRounding = 4; st.GrabRounding = 4; st.TabRounding = 4;
        st.WindowPadding = ImVec2(12, 10); st.FramePadding = ImVec2(8, 5); st.ItemSpacing = ImVec2(8, 7); st.ItemInnerSpacing = ImVec2(6, 5);
        st.ScrollbarSize = 14; st.GrabMinSize = 12; st.WindowBorderSize = 0; st.FrameBorderSize = 0; st.SeparatorTextBorderSize = 2;
        st.SeparatorTextPadding = ImVec2(0, 4);
        ImVec4* c = st.Colors;
        auto rgb = [](int r, int g, int b, float a = 1) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
        c[ImGuiCol_Text] = rgb(232, 232, 236);            c[ImGuiCol_TextDisabled] = rgb(150, 152, 160);
        c[ImGuiCol_WindowBg] = rgb(34, 35, 39);           c[ImGuiCol_ChildBg] = rgb(28, 29, 33);
        c[ImGuiCol_PopupBg] = rgb(40, 41, 46, 0.98f);     c[ImGuiCol_Border] = rgb(60, 62, 70);
        c[ImGuiCol_FrameBg] = rgb(50, 52, 58);            c[ImGuiCol_FrameBgHovered] = rgb(62, 65, 74);    c[ImGuiCol_FrameBgActive] = rgb(70, 74, 86);
        c[ImGuiCol_TitleBg] = rgb(30, 31, 35);            c[ImGuiCol_TitleBgActive] = rgb(36, 38, 44);
        c[ImGuiCol_MenuBarBg] = rgb(30, 31, 35);          c[ImGuiCol_ScrollbarBg] = rgb(28, 29, 33);
        c[ImGuiCol_ScrollbarGrab] = rgb(70, 72, 80);      c[ImGuiCol_ScrollbarGrabHovered] = rgb(90, 93, 104); c[ImGuiCol_ScrollbarGrabActive] = rgb(105, 110, 124);
        c[ImGuiCol_CheckMark] = rgb(110, 170, 255);       c[ImGuiCol_SliderGrab] = rgb(90, 140, 220);      c[ImGuiCol_SliderGrabActive] = rgb(120, 170, 250);
        c[ImGuiCol_Button] = rgb(56, 59, 67);             c[ImGuiCol_ButtonHovered] = rgb(72, 77, 90);     c[ImGuiCol_ButtonActive] = rgb(64, 110, 190);
        c[ImGuiCol_Header] = rgb(52, 56, 66);             c[ImGuiCol_HeaderHovered] = rgb(66, 72, 86);     c[ImGuiCol_HeaderActive] = rgb(64, 110, 190);
        c[ImGuiCol_Separator] = rgb(62, 64, 72);          c[ImGuiCol_SeparatorHovered] = rgb(90, 140, 220); c[ImGuiCol_SeparatorActive] = rgb(110, 160, 240);
        c[ImGuiCol_ResizeGrip] = rgb(0, 0, 0, 0);         c[ImGuiCol_ResizeGripHovered] = rgb(90, 140, 220, 0.6f); c[ImGuiCol_ResizeGripActive] = rgb(110, 160, 240);
        c[ImGuiCol_Tab] = rgb(44, 46, 52);                c[ImGuiCol_TabHovered] = rgb(72, 77, 90);
        c[ImGuiCol_TextSelectedBg] = rgb(64, 110, 190, 0.5f);
    }
    ImGui_ImplSDL3_InitForOpenGL(win, ctx); ImGui_ImplOpenGL3_Init("#version 330");

    GLuint p_line = shader(VS_LINE, FS_LINE), p_mesh = shader(VS_MESH, FS_MESH);
    Lines grid, marks, road_lines, edge_lines, ground_wire; Tris road_tris, zone_tris, ground_tris, fill_tris;
    {   std::vector<LVtx> v;                                  // grid: 4000 x 4000, every 20 (major 100), axes
        for (int i = -100; i <= 100; i++) {
            if (i == 0) continue;
            float x = i * 20.0f; uint32_t c = (i % 5 == 0 ? 0x8A8A9A90u : 0x5A5A6640u);
            line(v, x, 0, -2000, x, 0, 2000, c); line(v, -2000, 0, x, 2000, 0, x, c);
        }
        line(v, -2000, 0, 0, 2000, 0, 0, 0xE04040FFu); line(v, 0, 0, -2000, 0, 0, 2000, 0x4080E0FFu);
        line(v, 0, 0, 0, 0, 20, 0, 0x40D040FFu);
        grid.upload(v);
    }
    if (!g_port.empty()) load_assets();
    {   std::string tj;
        if (read_text(g_exe_dir + "tools/themes.json", tj) || read_text(g_exe_dir + "scripts/tools/themes.json", tj) || read_text(std::string(SNC_EDITOR_SRC) + "/../tools/themes.json", tj)) load_themes(tj);
    }
    E.new_track();
    if (!g_open_arg.empty()) open_project(g_open_arg);
    if (g_road0 > 0 && g_road0 <= (int)E.trk.roads.size()) E.road = g_road0 - 1;
    if (g_selobj_arg >= 0 && g_selobj_arg < (int)E.trk.objects.size()) E.obj = g_selobj_arg;
    if (g_mvprev_arg >= 0) E.mv_preview = std::min(1.0f, g_mvprev_arg);
    else if (!g_last_project.empty() && file_exists(g_last_project) && g_shot.empty() && !g_new_arg) open_project(g_last_project);
    if (g_port.empty()) g_status = "Start with \"Get game assets\": pick the folder of your PC port (the one the ISO patcher made).";
    GLuint shot_fbo = 0;
    if (!g_shot.empty()) {                                    // (tests) offscreen 1600 x 900
        GLuint rb[2]; G.GenFramebuffers(1, &shot_fbo); G.BindFramebuffer(GL_FRAMEBUFFER, shot_fbo); G.GenRenderbuffers(2, rb);
        G.BindRenderbuffer(GL_RENDERBUFFER, rb[0]); G.RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1600, 900);
        G.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
        G.BindRenderbuffer(GL_RENDERBUFFER, rb[1]); G.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1600, 900);
        G.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    }

    Cam cam; Mesh mesh; int asel = -1, cat = g_cat0;
    // the game models that can be placed (the Objects tool's Game models list): breakables and the tracks' scenery;
    // place_of(i) = what E.placing_obj becomes for library asset i ("" = it cannot be placed yet)
    auto placeable = [&](const Asset& a) { return a.cat == "Breakables" || (a.kind == "scenery" && a.source.rfind("level:", 0) == 0); };
    auto place_of = [&](int i) -> std::string {
        if (i < 0 || i >= (int)g_assets.size() || !placeable(g_assets[i])) return "";
        const Asset& a = g_assets[i];
        if (a.kind == "scenery") {
            const std::string& src = a.source; size_t a1 = src.find(';');
            const std::string lv = src.substr(6, a1 - 6); const int at = atoi(src.c_str() + src.find("atomic:") + 7);
            return (plant_info(lv, at) ? "plant:" : "scenery:") + lv + ":" + std::to_string(at);   // (a theme's plant: a shared slot)
        }
        return "breakable:" + a.name;
    };
    auto thumb_of = [&](const Asset& a) {
        auto it = g_thumbs.find(a.id);
        if (it == g_thumbs.end()) it = g_thumbs.emplace(a.id, load_png(g_cache + "/" + a.thumb)).first;
        return it->second;
    };
    char psearch[64] = "";                               // (the Game models search)
    g_camp = &cam; cam_from_track(E.trk);                // (the track opened at the start: its saved camera)
    if (g_top_arg) cam.top = true;
    if (g_toph_arg > 0) cam.top_h = g_toph_arg;
    if (g_cam_on) { for (int k = 0; k < 3; k++) cam.pos[k] = g_cam_arg[k]; cam.yaw = g_cam_arg[3]; cam.pitch = g_cam_arg[4]; }
    int tool = g_tool0;
    if (g_obj0 >= 0 && g_obj0 < (int)E.trk.objects.size()) E.obj = g_obj0;
    if (g_haz0 >= 0 && g_haz0 < (int)E.trk.hazards.size()) E.haz = g_haz0;
    if (g_zone0 >= 0 && g_zone0 < (int)E.trk.zones.size()) E.zone = g_zone0;
    if (g_pitdraw_arg) g_pit_draw = true;
    if (tool == 4 || tool == 5) tool = 3;   // (the old Items / Gameplay tools: Game models; 2 is Hazards now)
    bool look = false, run = true, show_welcome = g_port.empty() && g_shot.empty(), confirm_new = false;
    for (int i = 0; i < (int)g_assets.size() && !g_select.empty(); i++)
        if (g_assets[i].id == g_select && load_mesh(g_assets[i], mesh)) {
            asel = i; tool = 3;
            for (int c = 0; c < (int)g_cats.size(); c++) if (g_cats[c] == g_assets[i].cat) cat = c;
        }
    int frame = 0;
    if (g_build) start_cache_build();
    else if (!g_assets.empty() && !g_port.empty() && g_shot.empty()) {   // (an older cache without the item barrel / creatures'
        bool has = false; for (auto& a : g_assets) has |= a.name == "PickupPumpkinBomb";   //  models: read again once, in the background)
        if (!has) start_cache_build();
    }
    g_test_headless = g_test_at_start && !g_shot.empty();
    bool test_pending = g_test_at_start;
    Uint64 last = SDL_GetTicksNS(); float fps = 60;
    const float TOP = 58, BOT = 52; float LEFT = g_left_w;   // (LEFT follows the left panel's width)
    float RIGHT = g_right_w;                             // (follows the right panel's width)
    float vp_x = LEFT, vp_y = TOP, vp_w = 800, vp_h = 600;   // the 3D view, in window points
    M4 vpm{};
    float eye[3], fwd[3];

    // a ray from the mouse into the world, and where it meets the plane y = h
    auto ray_plane = [&](float mx, float my, float h, V3* hit) {
        float s[3], u[3]; basis(fwd, s, u);
        float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, t = tanf(1.05f / 2);
        float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - s[k] * nx * t * vp_w / vp_h + u[k] * ny * t;
        if (fabsf(d[1]) < 1e-5f) return false;
        float k = (h - eye[1]) / d[1];
        if (k <= 0) return false;
        *hit = V3{eye[0] + d[0] * k, h, eye[2] + d[2] * k};
        return true;
    };
    // (the eye dropper) the texture of what the mouse points at: the nearest of the ground, roads, paths, houses, pieces and
    // shapes (their batches' triangles) and the game models drawn last frame (g_drop_draws), as "<level>:<name>" (or a
    // generated "tt_*"); "" none (*what: what was hit, "" nothing)
    auto drop_pick = [&](float mx, float my, std::string* what) -> std::string {
        float s[3], u[3]; basis(fwd, s, u);
        float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, t = tanf(1.05f / 2);
        float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - s[k] * nx * t * vp_w / vp_h + u[k] * ny * t;
        const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int k = 0; k < 3; k++) d[k] /= dl;
        auto hit = [&](const float* a, const float* b, const float* c) -> float {   // (a triangle, either side; the distance or -1)
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
            const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
            if (fabsf(det) < 1e-12f) return -1;
            const float inv = 1 / det, tv[3] = {eye[0] - a[0], eye[1] - a[1], eye[2] - a[2]};
            const float uu = (tv[0] * p[0] + tv[1] * p[1] + tv[2] * p[2]) * inv; if (uu < 0 || uu > 1) return -1;
            const float q[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
            const float vv = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv; if (vv < 0 || uu + vv > 1) return -1;
            return (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
        };
        auto val_of = [](const std::string& png) -> std::string {   // (a png path -> "<level>:<name>"; "gen:tt_x" -> "tt_x")
            if (png.rfind("gen:", 0) == 0) return png.compare(4, 3, "tt_") == 0 ? png.substr(4) : std::string();
            const size_t k = png.rfind("tex/"); if (k == std::string::npos || (k > 0 && png[k - 1] != '/' && png[k - 1] != '\\')) return "";
            std::string r = png.substr(k + 4); const size_t sl = r.find('/'); if (sl == std::string::npos) return "";
            if (r.size() > 4 && r.compare(r.size() - 4, 4, ".png") == 0) r.resize(r.size() - 4);
            return r.substr(0, sl) + ":" + r.substr(sl + 1);
        };
        float best = 1e30f; std::string got, from;
        struct Src { const TexBatch* b; const char* nm; float pri; };   // (pri: drawn over what lies just under it)
        const Src SR[] = {{&g_ground_batch, "the ground", 0}, {&g_fringe_batch, "the ground", 0}, {&g_roads_batch, "a road", 0.05f}, {&g_paths_batch, "a path", 0.1f},
                          {&g_houses, "a house", 0}, {&g_pieces, "a piece", 0}, {&g_shapes, "a shape", 0}};
        for (const Src& S : SR) {
            const TexBatch& B = *S.b;
            for (size_t pi = 0; pi < B.parts.size() && pi < B.keys.size(); pi++) {
                const int f0 = B.parts[pi].first, f1 = f0 + B.parts[pi].count;
                for (int i = f0; i + 2 < f1 && (size_t)(i + 2) * 3 + 2 < B.cpu.size(); i += 3) {
                    const float h = hit(&B.cpu[(size_t)i * 3], &B.cpu[(size_t)(i + 1) * 3], &B.cpu[(size_t)(i + 2) * 3]);
                    if (h > 0 && h < best + S.pri) { best = std::min(best, h); got = val_of(B.keys[pi]); from = S.nm; }
                }
            }
        }
        for (const DropDraw& D : g_drop_draws) {
            const Mesh& m = *D.m; const float* X = D.model.m;
            if (m.ci.empty() || m.cp.empty()) continue;
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};   // (its box first)
            for (int c = 0; c < 8; c++) {
                const float p[3] = {(c & 1) ? m.hi[0] : m.lo[0], (c & 2) ? m.hi[1] : m.lo[1], (c & 4) ? m.hi[2] : m.lo[2]};
                for (int a = 0; a < 3; a++) { const float w = X[a] * p[0] + X[4 + a] * p[1] + X[8 + a] * p[2] + X[12 + a]; lo[a] = std::min(lo[a], w); hi[a] = std::max(hi[a], w); }
            }
            float t0 = 0, t1 = best;
            for (int a = 0; a < 3 && t0 <= t1; a++) {
                if (fabsf(d[a]) < 1e-9f) { if (eye[a] < lo[a] - 0.01f || eye[a] > hi[a] + 0.01f) t0 = 2e30f; continue; }
                float ta = (lo[a] - 0.01f - eye[a]) / d[a], tb = (hi[a] + 0.01f - eye[a]) / d[a]; if (ta > tb) std::swap(ta, tb);
                t0 = std::max(t0, ta); t1 = std::min(t1, tb);
            }
            if (t0 > t1) continue;
            const Obj* o = D.obj >= 0 && D.obj < (int)E.trk.objects.size() ? &E.trk.objects[D.obj] : nullptr;
            for (size_t pi = 0; pi < m.parts.size(); pi++) {
                const Mesh::Part& pt = m.parts[pi];
                for (uint32_t i = pt.first; i + 2 < pt.first + pt.count && i + 2 < m.ci.size(); i += 3) {
                    float w[3][3]; bool ok = true;
                    for (int q = 0; q < 3 && ok; q++) {
                        const size_t vi = m.ci[i + q]; if (vi * 3 + 2 >= m.cp.size()) { ok = false; break; }
                        const float* p = &m.cp[vi * 3];
                        for (int a = 0; a < 3; a++) w[q][a] = X[a] * p[0] + X[4 + a] * p[1] + X[8 + a] * p[2] + X[12 + a];
                    }
                    if (!ok) continue;
                    const float h = hit(w[0], w[1], w[2]);
                    if (h > 0 && h < best) {
                        best = h; from = "a model";
                        got = pi < m.ptex.size() ? val_of(m.ptex[pi]) : std::string();
                        if (o && !pt.key.empty()) { auto rt = o->retex.find(pt.key); if (rt != o->retex.end()) got = rt->second; }   // (its own texture)
                    }
                }
            }
        }
        if (what) *what = best < 1e29f ? from : std::string();
        return got;
    };
    // a ray from the mouse onto the ground (marched, then halved down to the crossing)
    auto ground_hit = [&](float mx, float my, V3* hit) {
        if (!g_ground.on || g_ground.H.empty()) return false;
        float s[3], u[3]; basis(fwd, s, u);
        float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, t = tanf(1.05f / 2);
        float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - s[k] * nx * t * vp_w / vp_h + u[k] * ny * t;
        const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int k = 0; k < 3; k++) d[k] /= dl;
        // (the ground as drawn, its triangles: Ground::ray_hit; was its heights on the grid, marched)
        return g_ground.ray_hit(eye, d, 8000.0f, hit);
    };
    // what the mouse points at: the first road, room or ground surface along the ray (marched, then halved down to it)
    auto surface_hit = [&](float mx, float my, V3* hit) {
        float s[3], u[3]; basis(fwd, s, u);
        float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, t = tanf(1.05f / 2);
        float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - s[k] * nx * t * vp_w / vp_h + u[k] * ny * t;
        const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int k = 0; k < 3; k++) d[k] /= dl;
        std::vector<Hit> hs;
        auto below = [&](float tt, float slab, float* top) {   // under a surface there (a road / room: within slab of its top)
            const float x = eye[0] + d[0] * tt, y = eye[1] + d[1] * tt, z = eye[2] + d[2] * tt;
            E.net.surface(x, z, 0, hs);
            for (auto& h : hs) if (y <= h.h && y >= h.h - slab) { *top = h.h; return true; }
            float gy; if (g_ground.on && !g_ground.H.empty() && g_ground.at(x, z, &gy) && y <= gy) { *top = gy; return true; }
            return false;
        };
        float prev = 0, top;
        for (float tt = 0.5f; tt < 8000.0f; tt += std::max(0.5f, tt * 0.01f)) {
            const float slab = std::max(3.0f, fabsf(d[1]) * std::max(0.5f, tt * 0.01f) + 1);
            if (below(tt, slab, &top)) {
                float lo = prev, hi = tt;
                for (int it = 0; it < 20; it++) { float mm = (lo + hi) / 2; if (below(mm, slab, &top)) hi = mm; else lo = mm; }
                below(hi, slab, &top);
                *hit = V3{eye[0] + d[0] * hi, top, eye[2] + d[2] * hi};
                return true;
            }
            prev = tt;
        }
        return false;
    };
    auto place_hit = [&](float mx, float my, float y0, V3* hit) { return surface_hit(mx, my, hit) || ray_plane(mx, my, y0, hit); };
    // (user 2026-12-09: racing line points onto objects - the loop) the nearest triangle, as drawn, of an object karts
    // collide with (obj_floor_ok) along the mouse's ray: where, and how far from the eye
    auto obj_ray_hit = [&](float mx, float my, V3* hit, float* dist) {
        float s[3], u[3]; basis(fwd, s, u);
        float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, t = tanf(1.05f / 2);
        float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - s[k] * nx * t * vp_w / vp_h + u[k] * ny * t;
        const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int k = 0; k < 3; k++) d[k] /= dl;
        float bt = 1e30f;
        {
            for (size_t i = 0; i + 2 < g_obj_tris.size(); i += 3) {   // (Moller-Trumbore, both sides; obj_tris_update)
                const V3 &a = g_obj_tris[i], &b = g_obj_tris[i + 1], &c = g_obj_tris[i + 2];
                const float e1[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, e2[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
                const float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
                const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                if (fabsf(det) < 1e-9f) continue;
                const float inv = 1 / det, o[3] = {eye[0] - a.x, eye[1] - a.y, eye[2] - a.z};
                const float uu = (o[0] * p[0] + o[1] * p[1] + o[2] * p[2]) * inv;
                if (uu < 0 || uu > 1) continue;
                const float q[3] = {o[1] * e1[2] - o[2] * e1[1], o[2] * e1[0] - o[0] * e1[2], o[0] * e1[1] - o[1] * e1[0]};
                const float vv = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
                if (vv < 0 || uu + vv > 1) continue;
                const float tt = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
                if (tt > 0.1f && tt < bt) bt = tt;
            }
        }
        if (bt > 1e29f) return false;
        *hit = V3{eye[0] + d[0] * bt, eye[1] + d[1] * bt, eye[2] + d[2] * bt};
        if (dist) *dist = bt;
        return true;
    };
    auto line_hit = [&](float mx, float my, float y0, V3* hit) {   // racing line points: an object, a road / room / the ground (the nearer), else the level y0
        V3 o, s; float to = 0;
        const bool ob = obj_ray_hit(mx, my, &o, &to);
        if (surface_hit(mx, my, &s)) {
            const float ts = sqrtf((s.x - eye[0]) * (s.x - eye[0]) + (s.y - eye[1]) * (s.y - eye[1]) + (s.z - eye[2]) * (s.z - eye[2]));
            if (!ob || ts < to) { *hit = s; return true; }
        }
        if (ob) { *hit = o; return true; }
        return ray_plane(mx, my, y0, hit);
    };
    // where the mouse points when there is no ground there: on a level plane at the height of the nearest road (the
    // ground is made round the roads' heights), or of the ground as made where the race line follows the ground
    auto plane_hit = [&](float mx, float my, V3* hit) {
        V3 g; float y = 0;
        const std::vector<TerrainEval> sh = terrain_evals(E.trk.terrain);
        for (int it = 0; it < 2; it++) {
            if (!ray_plane(mx, my, y, &g)) return false;
            if (g_ground.S.empty()) { if (E.trk.ground_auto || it) break; y = ground_fresh(g_ground, sh, g.x, g.z); continue; }   // (no road or race line yet: the ground as it would be made there)
            float d, h, hw; int last; g_ground.nearest(g.x, g.z, &d, &h, &hw, &last);
            const int rd = last >= 0 ? g_ground.S[last].road : -1;
            const bool fr = route_free(E.trk) && rd >= 0 && rd < (int)E.net.R.size() && E.net.R[rd].hidden;
            y = fr ? ground_fresh(g_ground, sh, g.x, g.z) : h - 2.5f;
        }
        *hit = g; return true;
    };
    // the brushes that lay ground: where there is none they work on that plane
    auto lays = [&]() { return g_gb == GB_PLACE || g_gb == GB_REMOVE || ((g_gb == GB_PATH || g_gb == GB_RAMP) && g_path_lay && !E.trk.ground_auto); };
    auto brush_hit = [&](float mx, float my, V3* hit) {
        const bool g = ground_hit(mx, my, hit);
        if (!lays()) return g;
        // laying ground: the nearer of the ground and the plane by the roads (where no ground is under it) - the ray
        // past a hole in the ground no longer lands on ground far behind it (2026-12-05)
        V3 p; float gy;
        if (!plane_hit(mx, my, &p)) return g;
        if (g && (g_ground.at(p.x, p.z, &gy) || std::hypot(hit->x - eye[0], hit->y - eye[1], hit->z - eye[2]) <= std::hypot(p.x - eye[0], p.y - eye[1], p.z - eye[2]))) return true;
        *hit = p; return true;
    };
    auto stroke_begin = [&](float mx, float my) {
        V3 h;
        if (!g_ground.on && !lays())
            g_status = E.trk.ground_auto ? "Turn on \"Hills and grass around\" first: there is no ground to shape." : "There is no ground yet: place some first (Place).";
        else if ((g_gb == GB_PLACE || g_gb == GB_REMOVE) && E.trk.ground_auto) g_status = "The ground is all round the track (automatic): turn that off to place ground by hand.";
        else if (g_gb == GB_SCENERY && E.trk.ground_edits.cells.empty()) g_status = "Scenery works on ground placed by hand: place some first (Place).";
        else if (alt_held() && (g_gb == GB_PAINT || g_gb == GB_FLATTEN)) {   // Alt+click: pick what is there
            if (!ground_hit(mx, my, &h)) return;
            if (g_gb == GB_FLATTEN) { g_gb_fixed = true; g_gb_target = h.y; char b[64]; snprintf(b, sizeof b, "Flatten to height %.1f (picked)", h.y); g_status = b; return; }
            const float C = GROUND_CELL; const auto& ge = E.trk.ground_edits;
            auto it = ge.paint.find({(int)std::floor(h.x / C), (int)std::floor(h.z / C)});
            if (it != ge.paint.end() && it->second >= 0 && it->second < (int)ge.tex.size()) { g_gb_tex = ge.tex[it->second]; g_status = "Paint with " + g_gb_tex + " (picked)"; }
            else g_status = "Not painted there: it has the ground's own texture.";
        }
        else if (g_gb == GB_PAINT && g_gb_tex.empty()) g_status = "Pick a texture to paint with (on the left).";
        else if ((g_gb == GB_PATH || g_gb == GB_RAMP) && g_path_paint && g_gb_tex.empty()) g_status = "Pick a texture to paint it with (on the left), or turn \"Paint it\" off.";
        else if (brush_hit(mx, my, &h)) {
            g_gb_down = true; E.drag_before = track_to_json(E.trk);
            if ((g_gb == GB_PLACE || g_gb == GB_GRID) && !alt_held()) ground_size_prep();   // (a finer base grid first, if it needs one)
            if (g_gb == GB_FLATTEN && !g_gb_fixed) g_gb_target = h.y;
            if (g_gb == GB_PATH) g_path.begin(E.trk.ground_edits);
            if (g_gb == GB_RAMP) { g_ramp_on = true; g_ramp_a = g_ramp_b = h; }
        }
    };
    auto stroke_step = [&](float bx, float by) {
        V3 h;
        if (tool != 0) { g_gb_down = false; g_ramp_on = false; }
        else if (brush_hit(bx, by, &h)) {
            if (g_gb == GB_RAMP) { g_ramp_b = h; return; }
            if (g_gb == GB_PATH) {
                const int pk = g_path_paint && !g_gb_tex.empty() ? E.trk.ground_edits.tex_index(g_gb_tex) : -1;
                if (ground_path(g_ground, E.trk.ground_edits, g_path, terrain_evals(E.trk.terrain), h.x, h.z, g_gb_r, g_gb_hard, g_path_lay && !E.trk.ground_auto, pk)) { E.ground_rev++; E.dirty = true; }
                return;
            }
            if (g_gb == GB_STITCH || g_gb == GB_UNSTITCH) {    // (the Stitch mode: Alt the other one)
                if (E.trk.ground_auto) return;
                const bool st = (g_gb == GB_STITCH) != alt_held();
                if (st) ground_tidy_prep(E.trk);
                if (ground_stitch_brush(E.net, E.trk.ground_edits, h.x, h.z, g_gb_r, st) > 0) { E.ground_rev++; E.dirty = true; }
                return;
            }
            const int pk = g_gb == GB_PAINT ? E.trk.ground_edits.tex_index(g_gb_tex) : g_gb == GB_SURFACE ? (alt_held() ? -1 : g_gb_surf)   // (Alt: taken off)
                         : g_gb == GB_GRID ? ground_size_k() : g_gb == GB_PLACE ? ground_size_k()
                         : g_gb == GB_SCENERY ? (alt_held() ? 0 : 1) : -1;                                                                // (Alt: driven on again)
            const int kind = alt_held() ? gb_opposite(g_gb) : g_gb;
            if (kind == GB_PLACE && E.trk.ground_auto) return;
            if (kind == GB_PLACE || kind == GB_REMOVE) ground_tidy_prep(E.trk);
            bool ch = ground_brush(g_ground, E.trk.ground_edits, kind, h.x, h.z, g_gb_r, g_gb_speed, g_frame_dt, g_gb_target, pk, g_gb_hard, g_gb_bump);
            if (kind == GB_PLACE && GROUND_JOIN) ch |= ground_join_brush(E.net, E.trk.ground_edits, h.x, h.z, g_gb_r) > 0;
            if (ch) { E.ground_rev++; E.dirty = true; }
        }
    };
    auto stroke_end = [&]() {
        g_gb_down = false;
        if (g_ramp_on) {                                    // the Ramp: made as the button comes up
            g_ramp_on = false;
            if (hypotf(g_ramp_b.x - g_ramp_a.x, g_ramp_b.z - g_ramp_a.z) >= 2.0f) {
                const int pk = g_path_paint && !g_gb_tex.empty() ? E.trk.ground_edits.tex_index(g_gb_tex) : -1;
                if (ground_ramp(g_ground, E.trk.ground_edits, terrain_evals(E.trk.terrain), g_ramp_a.x, g_ramp_a.z, g_ramp_b.x, g_ramp_b.z, g_gb_r, g_gb_hard, g_path_lay && !E.trk.ground_auto, pk)) { E.ground_rev++; E.dirty = true; }
            }
        }
        if (g_gb == GB_PLACE || g_gb == GB_REMOVE || g_gb == GB_GRID) ground_size_fit();   // (the base grid as coarse as the sizes allow)
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    auto to_screen = [&](const V3& p, ImVec2* out) {
        float x = vpm.m[0] * p.x + vpm.m[4] * p.y + vpm.m[8] * p.z + vpm.m[12];
        float y = vpm.m[1] * p.x + vpm.m[5] * p.y + vpm.m[9] * p.z + vpm.m[13];
        float w = vpm.m[3] * p.x + vpm.m[7] * p.y + vpm.m[11] * p.z + vpm.m[15];
        if (w <= 0.01f) return false;
        *out = ImVec2(vp_x + (x / w * 0.5f + 0.5f) * vp_w, vp_y + (0.5f - y / w * 0.5f) * vp_h);
        return true;
    };
    // ---- the Ground tool's areas (g_gmode 1) and terrain shapes (g_gmode 2)
    auto ground_point = [&](float mx, float my, V3* h) { return ground_hit(mx, my, h) || plane_hit(mx, my, h); };
    auto area_apply = [&]() {
        const GroundArea A = g_area; g_area.p.clear(); g_area_drag = false;
        if (!area_ready(A)) return;
        const bool place = g_area_act == GA_PLACE || g_area_act == GA_REMOVE || g_area_act == GA_SCENERY;
        if (place && E.trk.ground_auto) { g_status = "The ground is all round the track (automatic): turn that off to place ground by hand."; return; }
        if (!place && !g_ground.on) { g_status = "There is no ground yet: place some first."; return; }
        if (g_area_act == GA_PAINT && g_gb_tex.empty()) { g_status = "Pick a texture to paint with (on the left)."; return; }
        const std::string before = track_to_json(E.trk);
        if (g_area_act == GA_PLACE || g_area_act == GA_GRID) ground_size_prep();
        const int pk = g_area_act == GA_PAINT ? E.trk.ground_edits.tex_index(g_gb_tex) : g_area_act == GA_SURFACE ? (alt_held() ? -1 : g_gb_surf)
                     : g_area_act == GA_GRID || g_area_act == GA_PLACE ? ground_size_k()
                     : g_area_act == GA_SCENERY ? (alt_held() ? 0 : 1) : -1;
        float target = g_area_h;
        if (g_area_act == GA_FLATTEN && !g_area_fixed) { float y; if (g_ground.at(A.p[0].first, A.p[0].second, &y)) target = y; }
        ground_tidy_prep(E.trk);
        int n = ground_area(g_ground, E.trk.ground_edits, A, g_area_act, target, pk);
        if (g_area_act == GA_PLACE && GROUND_JOIN) n += ground_join_area(E.net, E.trk.ground_edits, A);
        if (g_area_act == GA_PLACE || g_area_act == GA_REMOVE || g_area_act == GA_GRID) ground_size_fit();
        if (n) { E.push_undo(before); E.redo.clear(); E.ground_rev++; E.dirty = true; E.rev++; }
        char b[96];
        if (g_area_act == GA_FLATTEN) snprintf(b, sizeof b, "Brought to height %.1f: %d points.", target, n);
        else snprintf(b, sizeof b, "%d", n);
        g_status = g_area_act == GA_PLACE ? std::string("Ground placed: ") + b + " cells." : g_area_act == GA_REMOVE ? std::string("Ground removed: ") + b + " cells."
                 : g_area_act == GA_PAINT ? std::string("Painted: ") + b + " cells." : g_area_act == GA_ERASE ? std::string("Edits taken away: ") + b + "."
                 : g_area_act == GA_SCENERY ? std::string(pk ? "Made scenery: " : "Driven on again: ") + b + " cells."
                 : g_area_act == GA_SURFACE ? std::string(pk < 0 ? "Surface taken off: " : "Surface painted: ") + b + " cells."
                 : g_area_act == GA_GRID ? std::string("Grid size ") + std::to_string(g_gsize) + ": " + b + " cells." : std::string(b);
    };
    auto area_down = [&](float mx, float my, bool dbl) {
        V3 h; if (!ground_point(mx, my, &h)) return;
        if (g_area.shape == GA_OUTLINE) {                   // a click: a point; a double click, or a click on the first point, closes it
            if (g_area.p.size() >= 3) {
                ImVec2 sp; float y = g_area_y; g_ground.at(g_area.p[0].first, g_area.p[0].second, &y);
                if (dbl || (to_screen(V3{g_area.p[0].first, y, g_area.p[0].second}, &sp) && hypotf(sp.x - mx, sp.y - my) < 10)) { area_apply(); return; }
            }
            g_area.p.push_back({h.x, h.z}); g_area_y = h.y;
            return;
        }
        g_area.p = {{h.x, h.z}, {h.x, h.z}}; g_area_drag = true; g_area_y = h.y;
    };
    auto area_move = [&](float mx, float my) {
        V3 h; if (g_area.p.size() >= 2 && (ground_hit(mx, my, &h) || ray_plane(mx, my, g_area_y, &h))) g_area.p[1] = {h.x, h.z};
    };
    auto area_up = [&]() {
        g_area_drag = false;
        if (g_area.p.size() >= 2 && hypotf(g_area.p[1].first - g_area.p[0].first, g_area.p[1].second - g_area.p[0].second) >= 1.0f) area_apply();
        else g_area.p.clear();
    };
    auto shape_y = [&](float x, float z) { float y; return g_ground.at(x, z, &y) ? y : ground_fresh(g_ground, terrain_evals(E.trk.terrain), x, z); };
    // ---- the Ground tool's Paths (g_gmode 4): drag over the ground to paint one; a click picks one; the picked one's
    // points dragged (Alt+click: one taken out)
    auto path_pick = [&](float x, float z) {             // the path at (x, z) (the last painted first), or -1
        std::vector<std::array<double, 2>> c;
        for (int k = (int)E.trk.ground_paths.size() - 1; k >= 0; k--) {
            path_line(E.trk.ground_paths[k], c);
            if (path_dist(c, x, z) <= E.trk.ground_paths[k].width / 2 + 1.0) return k;
        }
        return -1;
    };
    auto path_down = [&](float mx, float my) {
        V3 h;
        if (!surface_hit(mx, my, &h) && !ground_hit(mx, my, &h)) { g_status = "Paths are painted on the ground: there is no ground there."; return; }
        if (g_pth_sel >= 0 && g_pth_sel < (int)E.trk.ground_paths.size()) {   // (on a point of the picked path)
            GroundPath& P = E.trk.ground_paths[g_pth_sel];
            for (int k = 0; k < (int)P.pts.size(); k++) {
                float y = h.y; g_ground.at(P.pts[k][0], P.pts[k][1], &y);
                ImVec2 sp;
                if (!to_screen(V3{P.pts[k][0], y, P.pts[k][1]}, &sp) || hypotf(sp.x - mx, sp.y - my) >= 9) continue;
                if (alt_held()) {
                    if (P.pts.size() <= 2) { g_status = "A path keeps two points at least (Delete takes the whole path away)."; return; }
                    E.snapshot(); E.redo.clear(); P.pts.erase(P.pts.begin() + k); E.ground_rev++; E.dirty = true; g_status = "Point taken out.";
                    return;
                }
                g_pth_pt = k; E.drag_before = track_to_json(E.trk);
                return;
            }
        }
        if (g_pth_new.tex.empty()) g_pth_new.tex = TRAIL_TEX;
        g_pth_draw = true; g_pth_moved = false; g_pth_xy[0] = mx; g_pth_xy[1] = my;
        g_pth_stroke.assign(1, {h.x, h.z}); g_pth_last = {h.x, h.z};
    };
    auto path_move = [&](float mx, float my) {
        V3 h;
        if (!g_pth_draw && g_pth_pt < 0) return;
        if (hypotf(mx - g_pth_xy[0], my - g_pth_xy[1]) > 4) g_pth_moved = true;
        if (!surface_hit(mx, my, &h) && !ground_hit(mx, my, &h)) return;   // (the road or the ground: a path may start on a road)
        if (g_pth_pt >= 0) {
            if (g_pth_sel < 0 || g_pth_sel >= (int)E.trk.ground_paths.size() || g_pth_pt >= (int)E.trk.ground_paths[g_pth_sel].pts.size()) { g_pth_pt = -1; return; }
            auto& p = E.trk.ground_paths[g_pth_sel].pts[g_pth_pt];
            const float x = path_q(h.x), z = path_q(h.z);
            if (x != p[0] || z != p[1]) { p = {x, z}; E.ground_rev++; E.dirty = true; }
            return;
        }
        g_pth_last = {h.x, h.z};
        const auto& l = g_pth_stroke.back();
        if (std::hypot(h.x - l[0], h.z - l[1]) >= std::max(1.0f, g_pth_new.width * 0.4f)) g_pth_stroke.push_back({h.x, h.z});
    };
    auto path_up = [&]() {
        if (g_pth_pt >= 0) { g_pth_pt = -1; if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); } return; }
        if (!g_pth_draw) return;
        g_pth_draw = false;
        if (!g_pth_moved) {                                  // a click: the path there picked (or none)
            g_pth_sel = path_pick(g_pth_stroke[0][0], g_pth_stroke[0][1]);
            g_status = g_pth_sel >= 0 ? "Path picked: drag its points, change it on the left; Delete takes it away." : "";
            return;
        }
        if (std::hypot(g_pth_last[0] - g_pth_stroke.back()[0], g_pth_last[1] - g_pth_stroke.back()[1]) > 0.5f) g_pth_stroke.push_back(g_pth_last);
        float len = 0;
        for (size_t k = 1; k < g_pth_stroke.size(); k++) len += std::hypot(g_pth_stroke[k][0] - g_pth_stroke[k - 1][0], g_pth_stroke[k][1] - g_pth_stroke[k - 1][1]);
        if (len < 2) { g_status = "Too short for a path: drag further."; return; }
        GroundPath P = g_pth_new;
        path_simplify(g_pth_stroke, std::max(0.25f, P.width * 0.06f), P.pts);
        for (auto& a : P.pts) a = {path_q(a[0]), path_q(a[1])};
        path_tidy(P);
        if (P.pts.size() < 2) return;
        E.snapshot(); E.redo.clear();
        E.trk.ground_paths.push_back(P); g_pth_sel = (int)E.trk.ground_paths.size() - 1;
        E.ground_rev++; E.dirty = true;
        char b[120]; snprintf(b, sizeof b, "Path painted (%d points, %.0f long). Drag its points to change its line.", (int)P.pts.size(), len); g_status = b;
    };
    // a picked shape's handles: 0 its middle (move), 1 its length's end, 2 its width's side, 3 the turn handle (past the
    // length's end), 4 its height (over the middle)
    auto shape_handles = [&](const TerrainShape& t, V3 hp[5]) {
        const TerrainEval e = terrain_eval(t);
        float x, z;
        hp[0] = V3{t.x, shape_y(t.x, t.z) + 0.5f, t.z};
        terrain_world(e, 0, e.b, &x, &z); hp[1] = V3{x, shape_y(x, z) + 0.5f, z};
        terrain_world(e, e.a, 0, &x, &z); hp[2] = V3{x, shape_y(x, z) + 0.5f, z};
        double gap = std::max(10.0, e.b * 0.2);             // (the turn handle: past the length's end, about 26 pixels clear of it)
        {   ImVec2 s0, s1;
            if (to_screen(hp[0], &s0) && to_screen(hp[1], &s1)) { const float px = hypotf(s1.x - s0.x, s1.y - s0.y); if (px > 1) gap = std::min(std::max(gap, 26.0 * e.b / px), std::max(gap, e.b * 2.0)); } }
        terrain_world(e, 0, e.b + gap, &x, &z); hp[3] = V3{x, shape_y(x, z) + 0.5f, z};
        hp[4] = V3{t.x, hp[0].y + std::max(12.0f, 0.25f * (float)std::max(e.a, e.b)), t.z};
    };
    auto shape_pick = [&](float mx, float my) -> int {      // the shape under the mouse (the smallest there)
        V3 h; if (!ground_point(mx, my, &h)) return -1;
        int best = -1; double ba = 1e30;
        for (int k = 0; k < (int)E.trk.terrain.size(); k++) {
            const TerrainEval e = terrain_eval(E.trk.terrain[k]);
            if (terrain_r_at(e, h.x, h.z) < 1.0 && e.a * e.b < ba) { ba = e.a * e.b; best = k; }
        }
        return best;
    };
    auto shape_same = [](const TerrainShape& a, const TerrainShape& b) {
        return a.kind == b.kind && a.x == b.x && a.z == b.z && a.yaw == b.yaw && a.width == b.width && a.length == b.length && a.height == b.height &&
               a.top == b.top && a.steps == b.steps && a.ground == b.ground;
    };
    auto shape_down = [&](float mx, float my) {
        V3 h;
        g_ts_drag = 0;
        if (g_ts_place >= 0) {                              // placing one: its middle here; dragging on sizes it
            if (!ground_point(mx, my, &h)) return;
            E.drag_before = track_to_json(E.trk);
            E.trk.terrain.push_back(terrain_new(g_ts_place, grid_snap(h.x), grid_snap(h.z)));
            g_ts_sel = (int)E.trk.terrain.size() - 1; g_ts_place = -1; g_ts_drag = 5;
            g_ts_grab[0] = E.trk.terrain.back().x; g_ts_grab[1] = E.trk.terrain.back().z; g_ts_grab[2] = h.y;
            E.changed();
            return;
        }
        if (g_ts_sel >= 0 && g_ts_sel < (int)E.trk.terrain.size()) {   // a handle of the picked one
            const TerrainShape& t = E.trk.terrain[g_ts_sel];
            V3 hp[5]; shape_handles(t, hp);
            int hq = -1; float hd = 11.0f; ImVec2 hs(0, 0);     // the nearest handle under the mouse (within 11 pixels)
            for (int q = 4; q >= 0; q--) {
                ImVec2 sp;
                if ((q == 4 && cam.top) || !to_screen(hp[q], &sp)) continue;
                const float d = hypotf(sp.x - mx, sp.y - my);
                if (d <= hd && (hq < 0 || d < hd - 0.5f)) { hq = q; hd = d; hs = sp; }
            }
            if (hq >= 0) {
                const int q = hq; const ImVec2 sp = hs;
                E.drag_before = track_to_json(E.trk);
                g_ts_drag = q == 0 ? 1 : q == 1 ? 2 : q == 2 ? 3 : q == 3 ? 4 : 6;
                g_ts_grab[0] = 0; g_ts_grab[1] = 0; g_ts_grab[2] = hp[0].y - 0.5f; g_ts_grab[3] = t.height; g_ts_grab[4] = my;
                ImVec2 s2; g_ts_grab[5] = to_screen(V3{hp[4].x, hp[4].y + 10, hp[4].z}, &s2) && fabsf(s2.y - sp.y) > 1 ? 10.0f / fabsf(s2.y - sp.y) : 0.2f;   // (units a pixel there)
                return;
            }
        }
        g_ts_sel = shape_pick(mx, my);
        if (g_ts_sel >= 0 && ground_point(mx, my, &h)) {    // picked: dragging on moves it
            const TerrainShape& t = E.trk.terrain[g_ts_sel];
            E.drag_before = track_to_json(E.trk);
            g_ts_drag = 1; g_ts_grab[0] = h.x - t.x; g_ts_grab[1] = h.z - t.z; g_ts_grab[2] = h.y;
        }
    };
    auto shape_move = [&](float mx, float my) {
        if (g_ts_sel < 0 || g_ts_sel >= (int)E.trk.terrain.size()) { g_ts_drag = 0; return; }
        TerrainShape& t = E.trk.terrain[g_ts_sel];
        const TerrainShape was = t;
        V3 h;
        if (g_ts_drag == 6) t.height = g_ts_grab[3] + (g_ts_grab[4] - my) * g_ts_grab[5];
        else if (ray_plane(mx, my, g_ts_grab[2], &h)) {     // (on a level plane: the ground under the mouse moves with the shape)
            const float dx = h.x - t.x, dz = h.z - t.z, yr = t.yaw * 0.01745329f, sn = sinf(yr), cs = cosf(yr);
            if (g_ts_drag == 1) { t.x = grid_snap(h.x - g_ts_grab[0]); t.z = grid_snap(h.z - g_ts_grab[1]); }
            else if (g_ts_drag == 2) t.length = std::max(TERRAIN_SIZE_MIN, roundf(2 * fabsf(dx * sn + dz * cs)));
            else if (g_ts_drag == 3) t.width = std::max(TERRAIN_SIZE_MIN, roundf(2 * fabsf(dx * cs - dz * sn)));
            else if (g_ts_drag == 4) { if (hypotf(dx, dz) > 1) t.yaw = angle_snap(atan2f(dx, dz) * 57.29578f); }
            else if (g_ts_drag == 5) {                      // placing: dragged out from its middle
                const float ox = h.x - g_ts_grab[0], oz = h.z - g_ts_grab[1], d = hypotf(ox, oz);
                if (d > 6) {
                    if (t.kind == TS_RIDGE || t.kind == TS_VALLEY) { t.yaw = angle_snap(atan2f(ox, oz) * 57.29578f); t.length = std::max(t.width, roundf(2 * d)); }
                    else t.width = t.length = roundf(2 * d);
                }
            }
        }
        terrain_snap(t);
        if (!shape_same(was, t)) E.changed();
    };
    auto shape_up = [&]() {
        g_ts_drag = 0;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    // the racing line drawn by hand (AI tool; a track without a road loop: Track.racing_line): its points are handles on
    // the line as built (the hidden race route); a click on the line puts a new point there
    auto rl_route = [&]() -> const RoadN* { for (const RoadN& A : E.net.R) if (A.hidden && A.n >= 2) return &A; return nullptr; };
    auto rl_near = [&](float x, float z, float* dist = nullptr) {    // the line's section nearest to (x, z)
        const RoadN* A = rl_route(); int bi = -1; float bd = 1e30f;
        if (A) for (int i = 0; i < A->n; i++) { const float d = hypotf(A->c[i].x - x, A->c[i].z - z); if (d < bd) { bd = d; bi = i; } }
        if (dist) *dist = bd;
        return bi;
    };
    auto rl_show = [&](int k) { return E.trk.racing_line[k]; };   // point k where it is (its own height: 2026-12-08)
    auto rl_pick = [&](float mx, float my) {                // the point under the mouse (-1: none)
        int best = -1; float bd = 13;
        for (int k = 0; k < (int)E.trk.racing_line.size(); k++) {
            const V3 p = rl_show(k); ImVec2 sp;
            if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) continue;
            const float d = hypotf(sp.x - mx, sp.y - my);
            if (d < bd) { bd = d; best = k; }
        }
        return best;
    };
    auto rl_line_at = [&](float mx, float my, V3* at) {     // the line under the mouse: the place on it
        const RoadN* A = rl_route(); bool hit = false; float bd = 9;
        if (!A) return false;
        for (int i = 0; i < A->segs; i++) {
            const V3 &p = A->c[i], &q = A->c[A->seg_end(i)]; ImVec2 a, b;
            if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &a) || !to_screen(V3{q.x, q.y + 0.6f, q.z}, &b)) continue;
            const float vx = b.x - a.x, vy = b.y - a.y, l2 = vx * vx + vy * vy;
            const float u = l2 > 1e-6f ? std::clamp(((mx - a.x) * vx + (my - a.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
            const float d = hypotf(a.x + vx * u - mx, a.y + vy * u - my);
            if (d < bd) { bd = d; hit = true; if (at) *at = V3{p.x + (q.x - p.x) * u, p.y + (q.y - p.y) * u, p.z + (q.z - p.z) * u}; }
        }
        return hit;
    };
    auto rl_insert = [&](const V3& w) {                     // a new point at w, between the two points the line passes it between
        const RoadN* A = rl_route(); std::vector<V3>& Pn = E.trk.racing_line;
        const int i = rl_near(w.x, w.z);
        if (!A || i < 0 || Pn.size() < 3) return -1;
        int bk = 0, bd = 1 << 30;                          // (the point the line passed last before the place)
        for (int k = 0; k < (int)Pn.size(); k++) { const int d = ((i - rl_near(Pn[k].x, Pn[k].z)) % A->n + A->n) % A->n; if (d < bd) { bd = d; bk = k; } }
        loose_add(E.trk.racing_loose, Pn.size(), bk + 1, true);
        Pn.insert(Pn.begin() + bk + 1, V3{w.x, A->c[i].y, w.z});
        return bk + 1;
    };
    auto rl_start = [&]() {                                 // by hand, from the line as it is: through the finish line and the checkpoints
        E.snapshot();
        E.trk.racing_line.clear(); E.trk.racing_loose.clear();
        const Road r = auto_route(E.trk);
        for (const Pt& p : r.pts) E.trk.racing_line.push_back(V3{p.x, p.y, p.z});
        g_rl_sel = -1; g_rl_drag = false; E.changed();
        g_status = "The racing line is drawn by hand now: drag its points, click the line to add one.";
    };
    auto rl_auto = [&]() {
        E.snapshot(); E.trk.racing_line.clear(); E.trk.racing_loose.clear(); g_rl_sel = -1; g_rl_drag = false; E.changed();
        g_status = "The racing line goes through the finish line and the checkpoints again.";
    };
    auto rl_reverse = [&]() {
        std::vector<V3>& Pn = E.trk.racing_line;
        E.snapshot(); std::reverse(Pn.begin(), Pn.end());
        E.trk.racing_loose.resize(Pn.size(), 0.0f); std::reverse(E.trk.racing_loose.begin(), E.trk.racing_loose.end());
        if (g_rl_sel >= 0) g_rl_sel = (int)Pn.size() - 1 - g_rl_sel;
        if (rl_grouped()) { std::vector<GPt> v = g_grp; for (GPt& g : v) if (g.s < 0) g.k = (int)Pn.size() - 1 - g.k; grp_set(v); }
        E.changed(); g_status = "The racing line goes round the other way now.";
    };
    auto rl_delete = [&]() {
        std::vector<V3>& Pn = E.trk.racing_line;
        if (rl_grouped()) {                                 // (the points picked together; a split's ends stay)
            std::vector<GPt> v = g_grp;
            v.erase(std::remove_if(v.begin(), v.end(), [](GPt g) { return grp_end(g); }), v.end());
            int nl = 0; for (const GPt& g : v) if (g.s < 0) nl++;
            if ((int)Pn.size() - nl < 3) { g_status = "The racing line needs at least 3 points."; return; }
            if (v.empty()) { g_status = "A split's ends stay (Delete with one picked removes the split)."; return; }
            E.snapshot(); std::sort(v.rbegin(), v.rend());   // (from the last: the indices before stay right)
            for (const GPt& g : v) {
                std::vector<V3>& P = g.s < 0 ? Pn : E.trk.racing_splits[g.s].pts;
                loose_del(g.s < 0 ? E.trk.racing_loose : E.trk.racing_splits[g.s].loose, P.size(), g.k); P.erase(P.begin() + g.k);
            }
            g_grp.clear(); g_rl_sel = -1; g_sp_sel = -1; g_sp_pt = -1; g_rl_drag = false; E.changed();
            g_status = std::to_string(v.size()) + " points removed.";
            return;
        }
        if (g_rl_sel < 0 || g_rl_sel >= (int)Pn.size()) return;
        if (Pn.size() <= 3) { g_status = "The racing line needs at least 3 points."; return; }
        E.snapshot(); loose_del(E.trk.racing_loose, Pn.size(), g_rl_sel); Pn.erase(Pn.begin() + g_rl_sel); g_rl_sel = -1; g_rl_drag = false; E.changed();
        g_status = "Point removed from the racing line.";
    };
    auto rl_hit = [&](float mx, float my, V3* h) {          // the mouse on the point's level (free: no ground, no road)
        return ray_plane(mx, my, g_rl_grab[2], h);
    };
    auto rl_new_close = [&]() {                             // Draw a new racing line: done (3 points or more)
        if (g_rl_newp.size() < 3) { g_status = "A racing line needs at least 3 points."; return; }
        E.snapshot(); E.trk.racing_line = g_rl_newp; E.trk.racing_loose.clear(); g_rl_newp.clear(); g_rl_new = false; g_rl_sel = -1; E.changed();
        g_status = "New racing line drawn. Drag its points, use their arrows to raise them, click the line to add more.";
    };
    auto rl_toggle = [&](GPt g) {                           // a point in or out of the group (Ctrl+click)
        std::vector<GPt> v = rl_grouped() ? g_grp : std::vector<GPt>();
        const GPt cur = grp_cur();
        if (v.empty() && grp_pt(cur) && !(cur == g)) v.push_back(cur);
        const auto it = std::find(v.begin(), v.end(), g);
        if (it != v.end()) v.erase(it); else v.push_back(g);
        grp_set(v);
        if (rl_grouped()) grp_pick(grp_has(g.s, g.k) ? g : g_grp.back());
        else if (v.size() == 1) grp_pick(v[0]);
        else grp_pick(GPt{-1, -1});
        g_status = rl_grouped() ? grp_status() : std::string("Ctrl+click more points (or Ctrl+drag a box) to pick several.");
    };
    auto rl_group_move = [&](GPt src, float dx, float dy, float dz, bool follow) {   // the group's other points moved as src was
        if (!grp_has(src.s, src.k) || (dx == 0 && dy == 0 && dz == 0)) return;
        for (const GPt& g : g_grp) {
            if (g == src || grp_end(g)) continue;           // (a split's ends stay on the line they join)
            V3& P = *grp_pt(g); const float x = P.x + dx, z = P.z + dz;
            float s0, s1;                                   // (dragged: each keeps its height over the surface under it)
            if (follow && route_surface(P.x, P.z, P.y, &s0) && route_surface(x, z, s0, &s1)) P.y += s1 - s0;
            else P.y += dy;
            P.x = x; P.z = z;
        }
        E.changed();
    };
    auto rl_group_y = [&](float y) {                        // the picked point's Y; the group's raised as much
        const GPt cur = grp_cur(); V3* p = grp_pt(cur);
        if (!p) return;
        const float dy = y - p->y;
        p->y = y;
        if (rl_grouped()) for (const GPt& g : g_grp) if (!(g == cur) && !grp_end(g)) grp_pt(g)->y += dy;
        E.changed();
    };
    auto rl_group_loose = [&](float v) {                    // the picked point's looseness (the group's: all of them)
        v = std::clamp(v, 0.0f, 40.0f);
        if (rl_grouped()) { for (const GPt& g : g_grp) if (float* l = grp_loose(g)) *l = v; }
        else if (float* l = grp_loose(grp_cur())) *l = v;
        E.dirty = true;
    };
    auto rl_group_mixed = [&]() {                           // the group's looseness differs
        const float* c = grp_loose(grp_cur());
        if (!c || !rl_grouped()) return false;
        for (const GPt& g : g_grp) if (const float* l = grp_loose(g); l && *l != *c) return true;
        return false;
    };
    auto rl_down = [&](float mx, float my) {
        g_rl_drag = false;
        if (g_rl_new) {                                     // Draw a new racing line: each click a point, in driving order
            if (g_rl_newp.size() >= 3) {
                ImVec2 s0; const V3& f = g_rl_newp[0];
                if (to_screen(V3{f.x, f.y + 0.6f, f.z}, &s0) && hypotf(s0.x - mx, s0.y - my) < 13) { rl_new_close(); return false; }
            }
            V3 at; const float y0 = g_rl_newp.empty() ? 0.0f : g_rl_newp.back().y;
            if (!line_hit(mx, my, y0, &at)) return false;
            g_rl_newp.push_back(at);
            char b[128]; snprintf(b, sizeof b, "Point %d placed. %s", (int)g_rl_newp.size(), g_rl_newp.size() >= 3 ? "Click the first point (or Enter) to close the line." : "Click where racers drive next.");
            g_status = b;
            return false;
        }
        if (!hand_line_used(E.trk) || E.geo_dirty) return false;
        if ((SDL_GetModState() & SDL_KMOD_CTRL) || g_rl_ctrl_test) {   // Ctrl: a point in or out of the group; on nothing, a box
            const int k = rl_pick(mx, my);
            if (k < 0) { g_box = true; g_box0[0] = g_box1[0] = mx; g_box0[1] = g_box1[1] = my; return true; }
            rl_toggle(GPt{-1, k});
            return true;
        }
        const std::string before = track_to_json(E.trk);
        int k = rl_pick(mx, my);
        if (!(k >= 0 && rl_in_multi(k))) g_grp.clear();     // (one of the group: they are dragged together)
        if (k < 0) {                                        // on the line: a new point there, dragged on
            V3 at;
            if (rl_line_at(mx, my, &at)) {
                k = rl_insert(at);
                if (k < 0) return false;
                E.changed(); g_status = "Point added to the racing line.";
            } else { g_rl_sel = -1; return false; }
        }
        E.drag_before = before;
        g_rl_sel = k; g_rl_drag = true;
        const V3 p = rl_show(k); V3 h;
        g_rl_grab[2] = p.y;
        const bool ok = rl_hit(mx, my, &h);
        g_rl_grab[0] = ok ? p.x - h.x : 0; g_rl_grab[1] = ok ? p.z - h.z : 0;
        return true;
    };
    auto rl_move1 = [&](float mx, float my) {
        std::vector<V3>& Pn = E.trk.racing_line;
        if (g_rl_sel < 0 || g_rl_sel >= (int)Pn.size()) { g_rl_drag = false; return; }
        {   V3 o, s; float to = 0;                         // on an object (a loop's ramp, a shape...): the point goes there
            if (obj_ray_hit(mx, my, &o, &to)) {
                bool front = true;                         // (unless a road / the ground is nearer)
                if (surface_hit(mx, my, &s)) front = sqrtf((s.x - eye[0]) * (s.x - eye[0]) + (s.y - eye[1]) * (s.y - eye[1]) + (s.z - eye[2]) * (s.z - eye[2])) >= to;
                if (front) {
                    V3& P = Pn[g_rl_sel];
                    if (o.x != P.x || o.y != P.y || o.z != P.z) { P = o; g_rl_grab[0] = g_rl_grab[1] = 0; E.changed(); }
                    return;
                }
            }
        }
        V3 h; if (!rl_hit(mx, my, &h)) return;
        const float x = h.x + g_rl_grab[0], z = h.z + g_rl_grab[1];
        V3& P = Pn[g_rl_sel];
        if (x == P.x && z == P.z) return;
        float s0, s1;                                       // (its height over the surface under it kept: no snapping
        if (route_surface(P.x, P.z, P.y, &s0) && route_surface(x, z, s0, &s1)) P.y += s1 - s0;   //  onto a road above)
        P.x = x; P.z = z; E.changed();
    };
    auto rl_move = [&](float mx, float my) {                // the picked point dragged (the group with it)
        const int s = g_rl_sel;
        const bool ok = s >= 0 && s < (int)E.trk.racing_line.size();
        const V3 was = ok ? E.trk.racing_line[s] : V3{};
        rl_move1(mx, my);
        if (ok && s < (int)E.trk.racing_line.size()) { const V3& p = E.trk.racing_line[s]; rl_group_move(GPt{-1, s}, p.x - was.x, 0.0f, p.z - was.z, true); }
    };
    auto rl_up = [&]() {
        g_rl_drag = false;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    // the racing line's splits (UX 13): a split leaves the racing line at its first point (the fork) and joins it again at its
    // last (trackbuild.split_specs); both ends sit on the line (snapped), the points between where racers drive
    auto sp_route = [&]() -> const RoadN* { for (const RoadN& A : E.net.R) if ((A.race || A.hidden) && A.n >= 2) return &A; return nullptr; };
    // (a split may leave or join another split too: user 2026-12-08, "You should be able to make forks on forks too")
    auto sp_lines = [&](int skip, auto&& seg) {             // the racing line's pieces, then each split's but `skip`'s: seg(p, q, split, i)
        if (const RoadN* A = sp_route()) for (int i = 0; i < A->segs; i++) seg(A->c[i], A->c[A->seg_end(i)], -1, i);
        for (int k = 0; k < (int)E.trk.racing_splits.size(); k++) {   // (a split: its curve, as drawn and driven)
            if (k == skip) continue;
            const std::vector<V3> C = split_curve(E.trk.racing_splits[k].pts);
            for (int i = 0; i + 1 < (int)C.size(); i++) seg(C[i], C[i + 1], k, i);
        }
    };
    auto sp_seg_hit = [&](float mx, float my, int skip, V3* at, int* split, int* seg_i) {   // the line under the mouse (12 pixels)
        bool hit = false; float bd = 12;
        sp_lines(skip, [&](const V3& p, const V3& q, int k, int i) {
            ImVec2 a, b;
            if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &a) || !to_screen(V3{q.x, q.y + 0.6f, q.z}, &b)) return;
            const float vx = b.x - a.x, vy = b.y - a.y, l2 = vx * vx + vy * vy;
            const float u = l2 > 1e-6f ? std::clamp(((mx - a.x) * vx + (my - a.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
            const float d = hypotf(a.x + vx * u - mx, a.y + vy * u - my);
            if (d < bd) { bd = d; hit = true; if (at) *at = V3{p.x + (q.x - p.x) * u, p.y + (q.y - p.y) * u, p.z + (q.z - p.z) * u}; if (split) *split = k; if (seg_i) *seg_i = i; }
        });
        return hit;
    };
    auto sp_line_at = [&](float mx, float my, V3* at, int skip = -1) {   // the racing line or another split under the mouse: the place on it
        return sp_seg_hit(mx, my, skip, at, nullptr, nullptr);
    };
    auto sp_snap = [&](V3& p, int skip = -1) {              // onto the racing line or another split: its nearest place
        float bd = 1e30f; V3 best = p;
        sp_lines(skip, [&](const V3& a, const V3& b, int, int) {
            const float vx = b.x - a.x, vz = b.z - a.z, l2 = vx * vx + vz * vz;
            const float u = l2 > 1e-6f ? std::clamp(((p.x - a.x) * vx + (p.z - a.z) * vz) / l2, 0.0f, 1.0f) : 0.0f;
            const V3 q{a.x + vx * u, a.y + (b.y - a.y) * u, a.z + vz * u};
            const float d = hypotf(q.x - p.x, q.z - p.z);
            if (d < bd) { bd = d; best = q; }
        });
        p = best;
    };
    auto sp_pick = [&](float mx, float my, int* pt) {       // a split's point under the mouse (13 pixels): the split (-1: none)
        int best = -1; float bd = 13;
        for (int k = 0; k < (int)E.trk.racing_splits.size(); k++)
            for (int i = 0; i < (int)E.trk.racing_splits[k].pts.size(); i++) {
                const V3& p = E.trk.racing_splits[k].pts[i]; ImVec2 sp;
                if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) continue;
                const float d = hypotf(sp.x - mx, sp.y - my);
                if (d < bd) { bd = d; best = k; if (pt) *pt = i; }
            }
        return best;
    };
    auto sp_new_done = [&]() {                              // Draw a split: done (Enter: its last point onto the line first)
        if (g_sp_newp.size() >= 2) { V3 m = g_sp_newp.back(); sp_snap(m); if (hypotf(m.x - g_sp_newp.back().x, m.z - g_sp_newp.back().z) > 0.01f) g_sp_newp.push_back(m); else g_sp_newp.back() = m; }
        if (g_sp_newp.size() < 2 || hypotf(g_sp_newp.back().x - g_sp_newp[0].x, g_sp_newp.back().z - g_sp_newp[0].z) < 4.0f) {
            g_status = "A split needs its split point and the place where it joins the racing line again."; return;
        }
        E.snapshot(); Track::RaceSplit s; s.pts = g_sp_newp; E.trk.racing_splits.push_back(s);
        g_sp_sel = (int)E.trk.racing_splits.size() - 1; g_sp_pt = 0; g_rl_sel = -1; g_sp_new = false; g_sp_newp.clear(); E.changed();
        g_status = "Split added: the computer racers take it 40 % of the time (its settings are on the left while its point is picked).";
    };
    auto sp_down = [&](float mx, float my) {
        if (g_sp_new) {                                     // Draw a split: the fork on the line, points, then the line again
            V3 at; bool on = sp_line_at(mx, my, &at);
            if (on && !g_sp_newp.empty()) {                 // (an object in front of the line there - a loop over the road: a point
                V3 o; float to = 0;                         //  on the object, not the join; user 2026-12-09)
                const float ta = sqrtf((at.x - eye[0]) * (at.x - eye[0]) + (at.y - eye[1]) * (at.y - eye[1]) + (at.z - eye[2]) * (at.z - eye[2]));
                if (obj_ray_hit(mx, my, &o, &to) && to + 3.0f < ta) on = false;
            }
            if (g_sp_newp.empty()) {
                if (!on) { g_status = "Click on the racing line (or a split) where the new split leaves it."; return true; }
                g_sp_newp.push_back(at); g_status = "Split point placed. Click where racers drive, then on the racing line where the split joins it again.";
                return true;
            }
            if (on && hypotf(at.x - g_sp_newp[0].x, at.z - g_sp_newp[0].z) >= 4.0f) { g_sp_newp.push_back(at); sp_new_done(); return true; }
            if (!line_hit(mx, my, g_sp_newp.back().y, &at)) return true;
            g_sp_newp.push_back(at);
            char b[160]; snprintf(b, sizeof b, "Point %d placed. Click on the racing line where the split joins it again (Enter: the nearest place).", (int)g_sp_newp.size());
            g_status = b;
            return true;
        }
        int pt = -1; int k = sp_pick(mx, my, &pt);
        if ((SDL_GetModState() & SDL_KMOD_CTRL) || g_rl_ctrl_test) {   // Ctrl: a split's point in or out of the group
            if (k < 0) return false;                        // (else the racing line's point, or a box: rl_down)
            rl_toggle(GPt{k, pt});
            return true;
        }
        if (!(k >= 0 && grp_has(k, pt))) g_grp.clear();
        const std::string before = track_to_json(E.trk);
        if (k < 0) {                                        // on a split's line (not the racing line's): a new point there, dragged on
            V3 at; int sk = -1, si = -1;
            const bool rl_first = rl_pick(mx, my) >= 0;    // (the racing line's own points come first)
            if (rl_first || !sp_seg_hit(mx, my, -1, &at, &sk, &si) || sk < 0) { g_sp_sel = -1; g_sp_pt = -1; return false; }
            std::vector<V3>& P = E.trk.racing_splits[sk].pts;
            int bi = 0; float bc = 1e30f;                   // (between the two points it lengthens the least)
            for (int i = 0; i + 1 < (int)P.size(); i++) {
                const float c = dist_xz(P[i], at) + dist_xz(at, P[i + 1]) - dist_xz(P[i], P[i + 1]);
                if (c < bc) { bc = c; bi = i; }
            }
            loose_add(E.trk.racing_splits[sk].loose, P.size(), bi + 1, false);
            P.insert(P.begin() + bi + 1, at); k = sk; pt = bi + 1;
            E.changed(); g_status = "Point added to the split.";
        }
        E.drag_before = before; g_sp_sel = k; g_sp_pt = pt; g_sp_drag = true; g_rl_sel = -1;
        return true;
    };
    auto sp_move = [&](float mx, float my) {
        if (g_sp_sel < 0 || g_sp_sel >= (int)E.trk.racing_splits.size()) { g_sp_drag = false; return; }
        std::vector<V3>& P = E.trk.racing_splits[g_sp_sel].pts;
        if (g_sp_pt < 0 || g_sp_pt >= (int)P.size()) { g_sp_drag = false; return; }
        V3& p = P[g_sp_pt]; V3 at;
        if (g_sp_pt == 0 || g_sp_pt + 1 == (int)P.size()) {   // (an end: stays on the racing line, or on another split)
            if (!sp_line_at(mx, my, &at, g_sp_sel)) { if (!place_hit(mx, my, p.y, &at)) return; sp_snap(at, g_sp_sel); }
        } else if (!line_hit(mx, my, p.y, &at)) return;
        if (at.x == p.x && at.z == p.z) return;
        const V3 was = p;
        p = at; E.changed();
        rl_group_move(GPt{g_sp_sel, g_sp_pt}, at.x - was.x, 0.0f, at.z - was.z, true);
    };
    auto sp_up = [&]() {
        g_sp_drag = false;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    auto sp_delete = [&]() {                                // Delete: the picked point (a middle one), else the split
        if (g_sp_sel < 0 || g_sp_sel >= (int)E.trk.racing_splits.size()) return;
        std::vector<V3>& P = E.trk.racing_splits[g_sp_sel].pts;
        E.snapshot();
        if (g_sp_pt > 0 && g_sp_pt + 1 < (int)P.size()) { loose_del(E.trk.racing_splits[g_sp_sel].loose, P.size(), g_sp_pt); P.erase(P.begin() + g_sp_pt); g_status = "Point removed from the split."; }
        else { E.trk.racing_splits.erase(E.trk.racing_splits.begin() + g_sp_sel); g_sp_sel = -1; g_status = "Split deleted."; }
        g_sp_pt = -1; g_sp_drag = false; E.changed();
    };
    // the gizmo's handles on screen, as Blender's: each arrow from the object's foot (height: up, x, z: along the ground),
    // grabbed anywhere on its shaft or head (GIZ_GRAB pixels round it), the middle left for dragging the object itself
    auto pt_axis = [&](const V3& p, int ax, ImVec2& f, ImVec2& t, float* units) {   // a road point's arrow: ax 2 Y, 3 x, 4 z
        if (ax == 2 && cam.top) return false;
        const float fl = hypotf(fwd[0], fwd[2]), ux = fl > 1e-4f ? -fwd[2] / fl : 1.0f, uz = fl > 1e-4f ? fwd[0] / fl : 0.0f;
        ImVec2 sa, sb;
        if (!to_screen(p, &sa) || !to_screen(V3{p.x + ux, p.y, p.z + uz}, &sb)) return false;
        const float ppu = hypotf(sb.x - sa.x, sb.y - sa.y), L = ppu > 1e-4f ? PGIZ_PX / ppu : 10.0f;
        if (units) *units = L;
        f = sa;
        return to_screen(V3{p.x + (ax == 3 ? L : 0), p.y + (ax == 2 ? L : 0), p.z + (ax == 4 ? L : 0)}, &t) && hypotf(t.x - f.x, t.y - f.y) >= 6;
    };
    auto pt_giz_under = [&](const V3& p, float px, float py) -> int {   // 2 / 3 / 4 the arrow under the mouse, 0 none
        int best = 0; float bd = GIZ_GRAB;
        for (int ax = 2; ax <= 4; ax++) {
            ImVec2 f, t; if (!pt_axis(p, ax, f, t, nullptr)) continue;
            const float vx = t.x - f.x, vy = t.y - f.y, l2 = vx * vx + vy * vy;
            const float u = ((px - f.x) * vx + (py - f.y) * vy) / l2, uc = std::clamp(u, 0.0f, 1.0f);
            const float d = std::min(hypotf(f.x + vx * uc - px, f.y + vy * uc - py), hypotf(t.x - px, t.y - py) - 4.0f);
            if (u >= 0.22f && u <= 1.0f + 14.0f / sqrtf(l2) && d < bd) { bd = d; best = ax; }
        }
        return best;
    };
    // the point whose arrows show (AI tool): a split's picked middle point (user 2026-12-09: "split racing line points should
    // have the same visual xyz position adjustments"; its ends stay on the line they leave / join: none), else the racing
    // line's picked point
    auto giz_pt = [&]() -> V3* {
        if (g_rl_new || g_sp_new) return nullptr;
        if (g_sp_sel >= 0 && g_sp_sel < (int)E.trk.racing_splits.size()) {
            std::vector<V3>& P = E.trk.racing_splits[g_sp_sel].pts;
            return g_sp_pt > 0 && g_sp_pt + 1 < (int)P.size() ? &P[g_sp_pt] : nullptr;
        }
        if (hand_line_used(E.trk) && g_rl_sel >= 0 && g_rl_sel < (int)E.trk.racing_line.size()) return &E.trk.racing_line[g_rl_sel];
        return nullptr;
    };
    auto rl_giz_down = [&](float mx, float my) {          // the picked point's arrows (giz_pt): a drag on one
        V3* gp = giz_pt(); if (!gp) return false;
        const V3 p = *gp;
        const int ax = pt_giz_under(p, mx, my);
        if (!ax) return false;
        ImVec2 f, t; float L = 1; pt_axis(p, ax, f, t, &L);
        const float vx = t.x - f.x, vy = t.y - f.y, len = std::max(1.0f, hypotf(vx, vy));
        g_rlgiz = ax; g_rlgiz_p0[0] = p.x; g_rlgiz_p0[1] = p.y; g_rlgiz_p0[2] = p.z; g_rlgiz_m0[0] = mx; g_rlgiz_m0[1] = my;
        g_rlgiz_dir[0] = vx / len; g_rlgiz_dir[1] = vy / len; g_rlgiz_ppu = std::max(0.05f, len / L);
        E.drag_before = track_to_json(E.trk);
        return true;
    };
    auto rl_giz_move = [&](float mx, float my) {
        V3* gp = giz_pt();
        if (!g_rlgiz || !gp) { g_rlgiz = 0; return; }
        V3& p = *gp; const V3 was = p;
        const float t = ((mx - g_rlgiz_m0[0]) * g_rlgiz_dir[0] + (my - g_rlgiz_m0[1]) * g_rlgiz_dir[1]) / g_rlgiz_ppu;
        if (g_rlgiz == 2) { float y = g_rlgiz_p0[1] + t; if (!snap_free()) y = roundf(y * 2) / 2; p.y = y; }
        else if (g_rlgiz == 3) { p.x = grid_snap(g_rlgiz_p0[0] + t); p.z = g_rlgiz_p0[2]; }
        else { p.z = grid_snap(g_rlgiz_p0[2] + t); p.x = g_rlgiz_p0[0]; }
        E.changed();
        if (grp_pt(grp_cur()) == gp) rl_group_move(grp_cur(), p.x - was.x, p.y - was.y, p.z - was.z, false);   // (the group: as much)
        char b[96];
        if (g_rlgiz == 2) snprintf(b, sizeof b, "Y %.1f%s", p.y, snap_free() ? "" : " (hold Shift: free)");
        else snprintf(b, sizeof b, "%s %.1f%s", g_rlgiz == 3 ? "X" : "Z", g_rlgiz == 3 ? p.x : p.z, snap_free() ? "" : " (hold Shift: off the grid)");
        g_status = b;
    };
    auto rl_giz_up = [&]() {
        g_rlgiz = 0;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    // own respawn points (AI tool): generated along the race route, then moved, turned, added and removed by hand
    auto rp_route = [&]() -> const RoadN* {             // the race route (the road raced on, or the hidden line)
        for (const RoadN& A : E.net.R) if (A.race && A.n >= 2) return &A;
        return rl_route();
    };
    auto rp_yaw_at = [&](float x, float z) {            // the way the race route goes nearest to (x, z), degrees
        const RoadN* A = rp_route(); int bi = -1; float bd = 1e30f;
        if (!A) return 0.0f;
        for (int i = 0; i < A->segs; i++) { const float d = hypotf(A->c[i].x - x, A->c[i].z - z); if (d < bd) { bd = d; bi = i; } }
        if (bi < 0) return 0.0f;
        const V3 &p = A->c[bi], &q = A->c[A->seg_end(bi)];
        return atan2f(q.x - p.x, q.z - p.z) * 180 / 3.14159265f;
    };
    auto rp_generate = [&]() {                           // one every g_rp_gap along the race route, on the surface there
        const RoadN* A = rp_route();
        if (!A || A->segs < 1) { g_status = "No race route yet: join a road into a loop, or place the finish line."; return; }
        std::vector<RespPt> out;
        const float gap = std::max(10.0f, g_rp_gap);
        float next = 0, s0 = 0; int skipped = 0, deadly = 0;
        auto unsafe = [&](float x, float y, float z) {   // (in or beside lava, a respawn zone, deep water, a pit: racers put
            for (const Zone& zn : E.trk.zones) {         //  there would respawn again at once)
                if (zn.kind == 2 && !zn.deep) continue;
                if (y <= zn.y + 8.0f && zone_inside(zone_frame(zn), x, z, 14.0f)) return true;
            }
            for (const Hazard& hz : E.trk.hazards) if (hz.kind == 0 && fabsf(y - hz.y) < 10.0f && pit_near(hz, x, z, 10.0f)) return true;
            return false;
        };
        for (int i = 0; i < A->segs; i++) {
            const V3 &p = A->c[i], &q = A->c[A->seg_end(i)];
            const float L = hypotf(q.x - p.x, q.z - p.z);
            if (L < 1e-4f) continue;
            while (next <= s0 + L) {
                const float u = (next - s0) / L;
                const float x = p.x + (q.x - p.x) * u, z = p.z + (q.z - p.z) * u, y = p.y + (q.y - p.y) * u;
                float h;                                 // (on the surface the route runs on: none there - a gap - no point)
                if (!route_surface(x, z, y + 1.0f, &h) || fabsf(h - y) >= 6.0f) skipped++;
                else if (unsafe(x, h, z)) deadly++;
                else out.push_back(RespPt{x, h, z, atan2f(q.x - p.x, q.z - p.z) * 180 / 3.14159265f});
                next += gap;
            }
            s0 += L;
        }
        E.snapshot(); E.trk.respawn_points = out; g_rp_sel = -1; E.changed(); g_col.dirty = true;
        char b[240]; snprintf(b, sizeof b, "%d respawn points made, one every %.0f along the race route%s%s. Drag them to move them.", (int)out.size(), gap,
                              skipped ? " (none over gaps)" : "", deadly ? " (none by lava, deep water, respawn zones or pits)" : "");
        g_status = b;
    };
    auto rp_pick = [&](float mx, float my) {
        int best = -1; float bd = 13;
        for (int k = 0; k < (int)E.trk.respawn_points.size(); k++) {
            const RespPt& q = E.trk.respawn_points[k]; ImVec2 sp;
            if (!to_screen(V3{q.x, q.y + 0.6f, q.z}, &sp)) continue;
            const float d = hypotf(sp.x - mx, sp.y - my);
            if (d < bd) { bd = d; best = k; }
        }
        return best;
    };
    auto rp_delete = [&]() {
        std::vector<RespPt>& R = E.trk.respawn_points;
        if (g_rp_sel < 0 || g_rp_sel >= (int)R.size()) return;
        E.snapshot(); R.erase(R.begin() + g_rp_sel); g_rp_sel = -1; g_rp_drag = false; E.changed(); g_col.dirty = true;
        g_status = R.empty() ? "Last respawn point removed: racers respawn at the racing line's own points again." : "Respawn point removed.";
    };
    auto rp_down = [&](float mx, float my) {             // true: a respawn point was picked or placed (the racing line's handlers skipped)
        g_rp_drag = false;
        std::vector<RespPt>& R = E.trk.respawn_points;
        int k = rp_pick(mx, my);
        if (k < 0 && g_rp_add) {                         // Add points: one where clicked, on the surface, facing the race's way
            V3 at; const RoadN* A = rp_route();
            if (!place_hit(mx, my, A && A->n ? A->c[0].y : 0.0f, &at)) return false;
            E.snapshot(); R.push_back(RespPt{at.x, at.y, at.z, rp_yaw_at(at.x, at.z)}); g_rp_sel = (int)R.size() - 1; E.changed(); g_col.dirty = true;
            g_status = "Respawn point added (facing the race's way: Q / E turn it).";
            return true;
        }
        if (k < 0) { g_rp_sel = -1; return false; }
        E.drag_before = track_to_json(E.trk);
        g_rp_sel = k; g_rp_drag = true;
        const RespPt& q = R[k]; V3 h;
        g_rp_grab[2] = q.y;
        const bool ok = ray_plane(mx, my, q.y, &h);
        g_rp_grab[0] = ok ? q.x - h.x : 0; g_rp_grab[1] = ok ? q.z - h.z : 0;
        return true;
    };
    auto rp_move = [&](float mx, float my) {
        std::vector<RespPt>& R = E.trk.respawn_points;
        if (g_rp_sel < 0 || g_rp_sel >= (int)R.size()) { g_rp_drag = false; return; }
        V3 h; if (!ray_plane(mx, my, g_rp_grab[2], &h)) return;
        const float x = h.x + g_rp_grab[0], z = h.z + g_rp_grab[1];
        RespPt& P = R[g_rp_sel];
        if (x == P.x && z == P.z) return;
        float s0, s1;                                    // (on the surface under it: its height over it kept, no road above)
        if (route_surface(P.x, P.z, P.y, &s0) && route_surface(x, z, s0, &s1)) P.y += s1 - s0;
        P.x = x; P.z = z; E.changed();
    };
    auto rp_up = [&]() {
        g_rp_drag = false; g_col.dirty = true;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    auto rp_giz_down = [&](float mx, float my) {         // the picked respawn point's arrows
        if (g_rp_sel < 0 || g_rp_sel >= (int)E.trk.respawn_points.size()) return false;
        const RespPt& q = E.trk.respawn_points[g_rp_sel]; const V3 p{q.x, q.y, q.z};
        const int ax = pt_giz_under(p, mx, my);
        if (!ax) return false;
        ImVec2 f, t; float L = 1; pt_axis(p, ax, f, t, &L);
        const float vx = t.x - f.x, vy = t.y - f.y, len = std::max(1.0f, hypotf(vx, vy));
        g_rpgiz = ax; g_rpgiz_p0[0] = p.x; g_rpgiz_p0[1] = p.y; g_rpgiz_p0[2] = p.z; g_rpgiz_m0[0] = mx; g_rpgiz_m0[1] = my;
        g_rpgiz_dir[0] = vx / len; g_rpgiz_dir[1] = vy / len; g_rpgiz_ppu = std::max(0.05f, len / L);
        E.drag_before = track_to_json(E.trk);
        return true;
    };
    auto rp_giz_move = [&](float mx, float my) {
        if (!g_rpgiz || g_rp_sel < 0 || g_rp_sel >= (int)E.trk.respawn_points.size()) { g_rpgiz = 0; return; }
        RespPt& p = E.trk.respawn_points[g_rp_sel];
        const float t = ((mx - g_rpgiz_m0[0]) * g_rpgiz_dir[0] + (my - g_rpgiz_m0[1]) * g_rpgiz_dir[1]) / g_rpgiz_ppu;
        if (g_rpgiz == 2) { float y = g_rpgiz_p0[1] + t; if (!snap_free()) y = roundf(y * 2) / 2; p.y = y; }
        else if (g_rpgiz == 3) { p.x = grid_snap(g_rpgiz_p0[0] + t); p.z = g_rpgiz_p0[2]; }
        else { p.z = grid_snap(g_rpgiz_p0[2] + t); p.x = g_rpgiz_p0[0]; }
        E.changed();
        char b[96];
        if (g_rpgiz == 2) snprintf(b, sizeof b, "Y %.1f%s", p.y, snap_free() ? "" : " (hold Shift: free)");
        else snprintf(b, sizeof b, "%s %.1f%s", g_rpgiz == 3 ? "X" : "Z", g_rpgiz == 3 ? p.x : p.z, snap_free() ? "" : " (hold Shift: off the grid)");
        g_status = b;
    };
    auto rp_giz_up = [&]() {
        g_rpgiz = 0; g_col.dirty = true;
        if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
    };
    auto giz_axis = [&](const Obj& o, int ax, ImVec2& f, ImVec2& t, float* units) {   // ax 2 height, 3 x, 4 z
        if (ax == 2 && (cam.top || obj_grounded(o))) return false;
        const float L = giz_arm(giz_radius(o)) * (ax == 2 ? 1.1f : 1.0f);
        if (units) *units = L;
        return to_screen(V3{o.x, o.y + 0.5f, o.z}, &f) &&
               to_screen(V3{o.x + (ax == 3 ? L : 0), o.y + 0.5f + (ax == 2 ? L : 0), o.z + (ax == 4 ? L : 0)}, &t) && hypotf(t.x - f.x, t.y - f.y) >= 6;
    };
    // the turn-over ring (user 2026-12-05: "Add an visual arc line that can be used to rotate objects upside down like in
    // blender"; obj_flippable, not in the map view): Blender's rotate ring about the front-back line, round the middle of
    // the object's box, square to the way it faces; its handle where the model's top has turned to (roll_model, shapes)
    auto giz_roll = [&](const Obj& o, V3* c, float* R) {
        if (cam.top || !obj_flippable(o)) return false;
        V3 b[8]; float y0 = o.y, y1 = o.y + giz_radius(o); *c = V3{o.x, 0, o.z};
        if (obj_box(o, b)) { y0 = 1e30f; y1 = -1e30f; c->x = c->z = 0; for (auto& q : b) { y0 = std::min(y0, q.y); y1 = std::max(y1, q.y); c->x += q.x / 8; c->z += q.z / 8; } }
        c->y = (y0 + y1) / 2;
        *R = std::max(giz_radius(o) * 0.75f, (y1 - y0) / 2 + 3.0f);
        // (a fixed size on screen, as Blender's: RING_PX pixels across the coloured rings' radius, whatever the object's
        // size or how near - user 2026-12-05: "Significantly scale down the rotate rings")
        const float fl = hypotf(fwd[0], fwd[2]); ImVec2 sa, sb;
        const float ux = fl > 1e-4f ? -fwd[2] / fl : 1.0f, uz = fl > 1e-4f ? fwd[0] / fl : 0.0f;
        if (to_screen(*c, &sa) && to_screen(V3{c->x + ux, c->y, c->z + uz}, &sb)) {
            const float ppu = hypotf(sb.x - sa.x, sb.y - sa.y);
            if (ppu > 1e-4f) *R = RING_PX / ppu;
        }
        return true;
    };
    // the rotate rings (user 2026-12-05: "Draggable Arc using a mouse in editor camera to rotate objects in any direction
    // like in blender"): about world x (red, as the x arrow), up (green, as the height arrow), z (blue, as the z arrow)
    // round the middle of its box, and the view ring (white, a bit bigger: about the way the camera looks); inside them
    // the free turn (Blender's trackball). Each ring: its axis k and two ways u, v across it (u x v = k: round from u to v
    // is a right-handed turn about k)
    auto ring_basis = [&](int h, float* k, float* u, float* v) {
        for (int q = 0; q < 3; q++) k[q] = u[q] = v[q] = 0;
        if (h == 6) { k[0] = 1; u[1] = 1; v[2] = 1; }
        else if (h == 7) { k[1] = 1; u[2] = 1; v[0] = 1; }
        else if (h == 8) { k[2] = 1; u[0] = 1; v[1] = 1; }
        else {
            const float fl = sqrtf(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]) + 1e-9f;
            for (int q = 0; q < 3; q++) k[q] = fwd[q] / fl;
            u[0] = -k[2]; u[2] = k[0];                       // (k x up)
            float ul = sqrtf(u[0] * u[0] + u[2] * u[2]); if (ul < 1e-4f) { u[0] = 1; u[2] = 0; ul = 1; }
            u[0] /= ul; u[2] /= ul;
            v[0] = k[1] * u[2] - k[2] * u[1]; v[1] = k[2] * u[0] - k[0] * u[2]; v[2] = k[0] * u[1] - k[1] * u[0];   // (k x u)
        }
    };
    auto ring_pt = [&](const V3& c, float R, int h, float t) {
        float k[3], u[3], v[3]; ring_basis(h, k, u, v);
        const float r = h == 9 ? R * 1.25f : R, ct = cosf(t), st = sinf(t);
        return V3{c.x + r * (u[0] * ct + v[0] * st), c.y + r * (u[1] * ct + v[1] * st), c.z + r * (u[2] * ct + v[2] * st)};
    };
    auto giz_under = [&](const Obj& o, float px, float py) -> int {   // 2 height, 3 / 4 along x / z, 1 the turn handle, 5 the middle dot (free drag), 6 the turn-over ring, 0 none
        { ImVec2 c0; if (to_screen(V3{o.x, o.y + 0.5f, o.z}, &c0) && hypotf(c0.x - px, c0.y - py) < GIZ_MID) return 5; }
        int best = 0; float bd = GIZ_GRAB;
        for (int ax = 2; ax <= 4; ax++) {
            ImVec2 f, t; if (!giz_axis(o, ax, f, t, nullptr)) continue;
            const float vx = t.x - f.x, vy = t.y - f.y, l2 = vx * vx + vy * vy;
            const float u = ((px - f.x) * vx + (py - f.y) * vy) / l2, uc = std::clamp(u, 0.0f, 1.0f);
            const float d = std::min(hypotf(f.x + vx * uc - px, f.y + vy * uc - py), hypotf(t.x - px, t.y - py) - 4.0f);   // (the head: a bit bigger)
            if (u >= 0.22f && u <= 1.0f + 14.0f / sqrtf(l2) && d < bd) { bd = d; best = ax; }
        }
        if (best) return best;
        const float a = obj_face(o) * 0.01745329f, r = giz_radius(o); ImVec2 sp;
        { V3 c; float R; if (!giz_roll(o, &c, &R)) {         // (no rings: the turn handle and its arc; with them: the green ring)
        if (to_screen(V3{o.x + sinf(a) * r, o.y + 0.5f, o.z + cosf(a) * r}, &sp) && hypotf(sp.x - px, sp.y - py) < 12) return 1;
        auto near_line = [&](const ImVec2* q, int n, float lim) {      // (within lim pixels of the line through q[0..n))
            for (int k = 0; k + 1 < n; k++) {
                const float vx = q[k + 1].x - q[k].x, vy = q[k + 1].y - q[k].y, l2 = vx * vx + vy * vy;
                const float u = l2 > 1e-6f ? std::clamp(((px - q[k].x) * vx + (py - q[k].y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
                if (hypotf(q[k].x + vx * u - px, q[k].y + vy * u - py) < lim) return true;
            }
            return false;
        };
        ImVec2 ap[49]; bool all = true;                     // (the turning arc itself, as drawn)
        for (int q = 0; q <= 12; q++) { const float t = a - 0.4f + 0.8f * q / 12; all = to_screen(V3{o.x + sinf(t) * r, o.y + 0.5f, o.z + cosf(t) * r}, &ap[q]) && all; }
        if (all && near_line(ap, 13, 7)) return 1;
        } }
        V3 c; float R;
        if (giz_roll(o, &c, &R)) {                           // (the rotate rings: the nearest within 6 pixels; inside: the free turn)
            int bh = 0; float bdist = 6;
            for (int h = 6; h <= 9; h++) {
                ImVec2 pv; bool hp = false;
                for (int q = 0; q <= 48; q++) {
                    ImVec2 ps; const bool hq = to_screen(ring_pt(c, R, h, q * 0.1308997f), &ps);
                    if (hq && hp) {
                        const float vx = ps.x - pv.x, vy = ps.y - pv.y, l2 = vx * vx + vy * vy;
                        const float u = l2 > 1e-6f ? std::clamp(((px - pv.x) * vx + (py - pv.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
                        const float d = hypotf(pv.x + vx * u - px, pv.y + vy * u - py);
                        if (d < bdist) { bdist = d; bh = h; }
                    }
                    pv = ps; hp = hq;
                }
            }
            if (bh) return bh;
            ImVec2 cs, es;
            if (to_screen(c, &cs) && to_screen(ring_pt(c, R, 9, 0), &es) && hypotf(px - cs.x, py - cs.y) < hypotf(es.x - cs.x, es.y - cs.y)) return 10;
        }
        return 0;
    };
    // the Road tool's left click at (mx, my) in window points: close the loop on the first point, pick (and start
    // dragging) a point, add a point at the end of an open road, or into the nearest stretch of a closed one
    // a point placed near another road's centre line lands on it (the two roads join there): the nearest centre
    // sample of another road within its half width; returns that road's index or -1
    auto snap_to_road = [&](V3& g, int self) {
        int hit = -1; float best = 1e9f;
        for (auto& A : E.net.R) {
            if (A.index == self || A.hidden) continue;
            for (int i = 0; i < A.n; i++) { float d = dist_xz(A.c[i], g); if (d < A.road && d < best) { best = d; hit = A.index; g.x = A.c[i].x; g.z = A.c[i].z; g.y = A.c[i].y; } }
        }
        return hit;
    };
    // a road's centre line under the mouse (the Road tool: a click there adds a point between the two points round it;
    // user 2026-12-09 "Make Road tool to accept new points in between points. Maybe add a visual line in road mode
    // where to add new points. Kinda like how AI racing lines work"): the road (the edited one first), the point the
    // new one goes after, and the place on the line. Each control point's section: the nearest one from the last
    // point's on (3D: a road passing over itself)
    auto road_line_at = [&](float mx, float my, int* road, int* after, V3* at) {
        float bd = 9; int br = -1, bi = -1; V3 bat{};
        for (int pass = 0; pass < 2; pass++)
            for (const RoadN& A : E.net.R) {
                if (A.hidden || A.index < 0 || A.index >= (int)E.trk.roads.size() || (pass == 0) != (A.index == E.road) || A.n < 2) continue;
                if (pass == 1 && br >= 0) break;
                for (int i = 0; i < A.segs; i++) {
                    if (!A.gap.empty() && A.gap[i]) continue;          // (a jump: no road there)
                    const V3 &p = A.c[i], &q = A.c[A.seg_end(i)]; ImVec2 a, b;
                    if (!to_screen(p, &a) || !to_screen(q, &b)) continue;
                    const float vx = b.x - a.x, vy = b.y - a.y, l2 = vx * vx + vy * vy;
                    const float u = l2 > 1e-6f ? std::clamp(((mx - a.x) * vx + (my - a.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
                    const float d = hypotf(a.x + vx * u - mx, a.y + vy * u - my);
                    if (d < bd) { bd = d; br = A.index; bi = i; bat = V3{p.x + (q.x - p.x) * u, p.y + (q.y - p.y) * u, p.z + (q.z - p.z) * u}; }
                }
            }
        if (br < 0) return false;
        const RoadN* A = nullptr; for (const RoadN& R : E.net.R) if (R.index == br) A = &R;
        const auto& P = E.trk.roads[br].pts; const int m = (int)P.size();
        if (!A || m < 2) return false;
        int aft = A->closed ? m - 1 : 0, from = 0;
        for (int k = 0; k < m; k++) {
            int sk = from; float sd = 1e30f;
            for (int i = from; i < A->n; i++) { const float d = std::hypot(A->c[i].x - P[k].x, A->c[i].y - P[k].y, A->c[i].z - P[k].z); if (d < sd) { sd = d; sk = i; } }
            from = sk;
            if (sk <= bi) aft = k;
        }
        if (!A->closed) aft = std::min(aft, m - 2);
        *road = br; *after = aft; *at = bat;
        return true;
    };
    // a new point on road r's line at w, after point k (its look to the next point as that point's; its bank between)
    auto road_insert = [&](int r, int k, const V3& w) {
        auto& P = E.trk.roads[r].pts; const int m = (int)P.size();
        Pt n = P[k]; n.x = w.x; n.y = w.y; n.z = w.z; n.bank = (P[k].bank + P[(k + 1) % m].bank) / 2;
        P.insert(P.begin() + k + 1, n);
        return k + 1;
    };
    // the Road tool's left click at (mx, my) in window points: close the loop on the first point, pick (and start
    // dragging) a point of any road, add a point at the end of an open road (on another road: joined to it), or into
    // the nearest stretch of a closed one; on a road's centre line (between its points): a point added there
    auto road_click = [&](float mx, float my, bool drag) {
        // (while an open road is being drawn, only its own points are picked: a click on another road adds a point
        // joined to it; pick another road in the list, or click its points while the edited road is a closed loop)
        int hr = -1, hit = -1; float best = 14;
        const bool drawing = !E.R().closed && (g_road_draw || E.R().pts.empty());
        for (int pass = 0; pass < 2; pass++)              // the road being edited first
            for (int r = 0; r < (int)E.trk.roads.size(); r++) {
                if ((pass == 0) != (r == E.road) || (drawing && r != E.road)) continue;
                const auto& P = E.trk.roads[r].pts;
                for (int i = 0; i < (int)P.size(); i++) { ImVec2 s; if (to_screen(P[i], &s)) { float d = hypotf(s.x - mx, s.y - my); if (d < best) { best = d; hit = i; hr = r; } } }
            }
        Road& A = E.R();
        V3 g;
        if (!E.placing_room && g_view.handles && E.sel >= 0 && E.sel < (int)A.pts.size()) {   // the picked point's arrows
            const V3 p = A.pts[E.sel];
            const int ax = pt_giz_under(p, mx, my);
            if (ax) {
                ImVec2 f, t; float L = 1; pt_axis(p, ax, f, t, &L);
                const float vx = t.x - f.x, vy = t.y - f.y, len = std::max(1.0f, hypotf(vx, vy));
                g_pgiz = drag ? ax : 0; g_pgiz_p0[0] = p.x; g_pgiz_p0[1] = p.y; g_pgiz_p0[2] = p.z; g_pgiz_m0[0] = mx; g_pgiz_m0[1] = my;
                g_pgiz_dir[0] = vx / len; g_pgiz_dir[1] = vy / len; g_pgiz_ppu = std::max(0.05f, len / L);
                if (drag) E.drag_before = track_to_json(E.trk);
                return;
            }
        }
        if (E.placing_room) {                             // New room: this click places it
            if (place_hit(mx, my, 4.0f, &g)) {
                E.snapshot(); Room m; m.x = g.x; m.z = g.z; m.y = 4;
                E.trk.rooms.push_back(m); E.room = (int)E.trk.rooms.size() - 1; E.sel = -1; E.placing_room = false; E.changed();
                g_status = "Room placed. Drag its square to move it; set its size, height and shape on the left.";
            }
            return;
        }
        if (hit < 0) {                                    // a room's square (its middle): pick it, drag to move
            for (int k = 0; k < (int)E.trk.rooms.size(); k++) {
                const Room& m = E.trk.rooms[k]; ImVec2 sp;
                if (to_screen(V3{m.x, m.y, m.z}, &sp) && hypotf(sp.x - mx, sp.y - my) < 14) {
                    E.room = k; E.sel = -1;
                    if (drag) { E.room_drag = true; E.drag_before = track_to_json(E.trk); }
                    return;
                }
            }
        }
        if (hr == E.road && hit == 0 && !A.closed && A.pts.size() >= 2) { E.snapshot(); A.closed = true; E.sel = 0; E.changed(); g_status = "The loop is closed."; }
        else if (hit >= 0) { E.road = hr; E.sel = hit; E.room = -1; if (drag) { E.dragging = true; E.drag_before = track_to_json(E.trk); } }
        else if (int lr, la; !E.geo_dirty && (!g_road_draw || A.closed || A.pts.size() < 2) && road_line_at(mx, my, &lr, &la, &g)) {   // on a road's line: a point there
            E.snapshot();
            E.road = lr; E.room = -1; E.sel = road_insert(lr, la, g); E.changed();
            if (drag) { E.dragging = true; E.drag_before = track_to_json(E.trk); }
            g_status = "Point added to road " + std::to_string(lr + 1) + " (between points " + std::to_string(la + 1) + " and " + std::to_string((la + 1) % (int)E.trk.roads[lr].pts.size() + 1) + "). Drag it to shape the road.";
        }
        else if (!g_road_draw && !A.pts.empty()) {        // not drawing: nothing to add (an object there was picked first)
            E.sel = -1;
            g_status = "Draw (Road tool) adds points to the road.";
        }
        else if (place_hit(mx, my, A.pts.empty() ? 4.0f : A.pts.back().y, &g)) {
            E.snapshot();
            if (!A.closed) {
                g.y = A.pts.empty() ? 4.0f : A.pts.back().y; g.x = grid_snap(g.x); g.z = grid_snap(g.z);
                int j = snap_to_road(g, E.road);
                A.pts.push_back(g); E.sel = (int)A.pts.size() - 1;
                if (j >= 0) g_status = "Joined to road " + std::to_string(j + 1) + (A.pts.size() == 1 ? ": the new road starts on it." : ".");
            } else {
                int bi = 0; float bd = 1e30f; const int m = (int)A.pts.size();
                for (int i = 0; i < m; i++) {
                    const V3 &a = A.pts[i], &b = A.pts[(i + 1) % m];
                    float abx = b.x - a.x, abz = b.z - a.z, t = ((g.x - a.x) * abx + (g.z - a.z) * abz) / std::max(1e-6f, abx * abx + abz * abz);
                    t = std::clamp(t, 0.0f, 1.0f);
                    float d = hypotf(a.x + abx * t - g.x, a.z + abz * t - g.z);
                    if (d < bd) { bd = d; bi = i; }
                }
                g.y = (A.pts[bi].y + A.pts[(bi + 1) % m].y) / 2; g.x = grid_snap(g.x); g.z = grid_snap(g.z);
                A.pts.insert(A.pts.begin() + bi + 1, g); E.sel = bi + 1;
            }
            E.changed();
        }
    };
    // the Hazards tool's click: places a new pit / spin patch / zone, else picks (and drags) a zone's circle or a
    // hazard's diamond; false: nothing there
    auto hz_click = [&](float mx, float my, bool drag) -> bool {
        Road& A = E.R();
        V3 g;
        if (E.placing_haz >= 0) {                         // New pit / spin patch: this click places it, on a road
            if (place_hit(mx, my, A.pts.empty() ? 4.0f : A.pts.back().y, &g)) {
                std::vector<Hit> hits; E.net.surface(g.x, g.z, 0, hits);
                float best = -1e9f; for (auto& x : hits) if (x.road) best = std::max(best, x.h);
                if (best < -1e8f) { g_status = "Put it on a road: click a road."; return true; }
                E.snapshot(); Hazard h; h.kind = E.placing_haz; h.x = g.x; h.z = g.z; h.y = best;
                E.trk.hazards.push_back(h); E.haz = (int)E.trk.hazards.size() - 1; E.room = -1; E.sel = -1; E.placing_haz = -1; E.changed();
                pit_sync(E.trk.hazards.back());
                g_status = "Placed. Drag its diamond to move it, its handles to size it; its settings are on the right.";
            }
            return true;
        }
        if (E.placing_zone >= 0) {                        // New respawn zone / lava / water: this click places it
            if (place_hit(mx, my, A.pts.empty() ? 4.0f : A.pts.back().y, &g)) {
                std::vector<Hit> hits; E.net.surface(g.x, g.z, 0, hits);
                float best = -1e9f; for (auto& x : hits) if (x.road) best = std::max(best, x.h);
                const bool on = best > -1e8f;
                E.snapshot(); Zone z; z.kind = E.placing_zone; z.x = g.x; z.z = g.z;
                z.act = z.kind == 2; z.show = z.kind == 0 ? 0 : z.kind == 1 ? 2 : 1;
                if (z.kind == 0) { z.y = (on ? best : g.y) + 4; z.depth = 10; z.w = z.d = on ? 10 : 30; }
                else if (z.kind == 1) { z.round = true; if (on) { z.y = best + 0.2f; z.w = z.d = 8; } else { z.y = g.y - 6; z.w = z.d = 40; } }
                else if (on) { z.y = best + 2.5f; z.depth = 3.5f; z.yaw = road_yaw(E.net, g.x, g.z); z.w = 34; z.d = 12; }   // a ford across the road
                else { z.y = g.y; z.depth = 3; z.round = true; z.w = z.d = 30; }
                E.trk.zones.push_back(z); E.zone = (int)E.trk.zones.size() - 1; E.haz = -1; E.room = -1; E.sel = -1; E.placing_zone = -1; E.changed();
                g_status = "Placed. Drag it to move it; set its size, height and shape on the left.";
            }
            return true;
        }
        if (g_pit_draw && E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) {   // a custom pit's outline: a corner per click
            const Hazard& h = E.trk.hazards[E.haz];
            if (!g_pit_pts.empty() && g_pit_pts.size() >= 3) {   // (on the first corner: done)
                ImVec2 s0; if (to_screen(V3{g_pit_pts[0][0], h.y, g_pit_pts[0][1]}, &s0) && hypotf(s0.x - mx, s0.y - my) < 10) { pit_draw_done(); return true; }
            }
            if (place_hit(mx, my, h.y, &g)) { g_pit_pts.push_back({grid_snap(g.x), grid_snap(g.z)}); g_status = "Corner " + std::to_string(g_pit_pts.size()) + ". Enter or a click on the first corner: done. Backspace: take the last one away. Esc: stop."; }
            return true;
        }
        if (drag) {                                       // the picked one's handles: drag to size it (a custom pit's corners: move them)
            const bool zp = E.zone >= 0 && E.zone < (int)E.trk.zones.size(), hp = E.haz >= 0 && E.haz < (int)E.trk.hazards.size();
            if (hp || zp) {
                const auto hs = hz_handles(!hp, hp ? E.haz : E.zone);
                for (int q = 0; q < (int)hs.size(); q++) { ImVec2 sp;
                    if (to_screen(hs[q], &sp) && hypotf(sp.x - mx, sp.y - my) < 9) { g_hz_handle = q; g_hz_handle_z = !hp; g_hz_handle_before = track_to_json(E.trk); return true; } }
            }
        }
        {                                                 // a zone's circle: pick it, drag to move
            for (int k = 0; k < (int)E.trk.zones.size(); k++) {
                const Zone& z = E.trk.zones[k]; ImVec2 sp;
                if (to_screen(V3{z.x, z.y, z.z}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) {
                    E.zone = k; E.haz = -1; E.room = -1; E.sel = -1;
                    if (drag) { E.zone_drag = true; E.drag_before = track_to_json(E.trk); }
                    return true;
                }
            }
        }
        {                                                 // a hazard's diamond: pick it, drag to move
            for (int k = 0; k < (int)E.trk.hazards.size(); k++) {
                const Hazard& h = E.trk.hazards[k]; ImVec2 sp;
                if (to_screen(V3{h.x, h.y, h.z}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) {
                    E.haz = k; E.room = -1; E.sel = -1;
                    if (drag) { E.haz_drag = true; E.drag_before = track_to_json(E.trk); }
                    return true;
                }
            }
        }
        return false;
    };
    // Objects / Items / Gameplay tools: a click places what is being placed (on the road there, facing along it),
    // else picks an object's circle (or a launch pad's purple target) to drag
    // the object under the mouse that `ok` allows (shown in the View menu): the nearest to the eye whose triangles (as
    // drawn) or mesh box the mouse is over; none: the nearest object's spot within 10 points (tiny ones, sounds)
    auto pick_obj = [&](float mx, float my, const std::function<bool(const Obj&)>& ok) {
        int best = -1; float bz = 1e30f;
        std::vector<float> hitz(E.trk.objects.size(), 1e30f);   // (each object's nearest exact hit)
        auto proj = [&](const V3& p, ImVec2* o2, float* w) {
            *w = vpm.m[3] * p.x + vpm.m[7] * p.y + vpm.m[11] * p.z + vpm.m[15];
            return to_screen(p, o2);
        };
        auto tri = [&](const V3& a, const V3& b, const V3& c, int k) {
            ImVec2 A, B, C; float wa, wb, wc;
            if (!proj(a, &A, &wa) || !proj(b, &B, &wb) || !proj(c, &C, &wc)) return;
            const float d = (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x);
            if (fabsf(d) < 1e-6f) return;
            const float u = ((B.x - mx) * (C.y - my) - (B.y - my) * (C.x - mx)) / d, v = ((C.x - mx) * (A.y - my) - (C.y - my) * (A.x - mx)) / d, w = 1 - u - v;
            if (u < 0 || v < 0 || w < 0) return;
            const float z = u * wa + v * wb + w * wc;
            if (z < bz) { bz = z; best = k; }
            if (z < hitz[k]) hitz[k] = z;
        };
        for (int k = 0; k < (int)E.trk.objects.size(); k++) {
            const Obj& o = E.trk.objects[k];
            if (!view_shows(o) || !ok(o)) continue;
            if (k < (int)g_pick_rng.size()) for (int i = g_pick_rng[k].first; i + 2 < g_pick_rng[k].second; i += 3) tri(g_pick_tris[i], g_pick_tris[i + 1], g_pick_tris[i + 2], k);
            V3 c8[8];
            if (obj_box(o, c8)) for (auto& f : BOX_FACES) { tri(c8[f[0]], c8[f[1]], c8[f[2]], k); tri(c8[f[0]], c8[f[2]], c8[f[3]], k); }
        }
        {   // game objects first (items, pads, knights, creatures, levers, timers, sounds, movers, unused...; user 2026-12-04
            // "Selecting placed entities by clicking on them seems inconsistent": their shapes are small, so a click just
            // beside one went to the road piece or the big scenery box behind it). On its shape, or within 13 pixels of
            // its middle (the middle of what is drawn for it); the nearest wins, then the one in front.
            int eb = -1; float ed = 13, ez = 1e30f;
            for (int k = 0; k < (int)E.trk.objects.size(); k++) {
                const Obj& o = E.trk.objects[k];
                if (obj_group(o) < 2 || !view_shows(o) || !ok(o)) continue;
                float d = 1e30f;
                if (hitz[k] < 1e29f) d = 0;
                else {
                    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                    auto grow = [&](const V3& p) { const float q[3] = {p.x, p.y, p.z}; for (int a = 0; a < 3; a++) { lo[a] = std::min(lo[a], q[a]); hi[a] = std::max(hi[a], q[a]); } };
                    if (k < (int)g_pick_rng.size()) for (int i = g_pick_rng[k].first; i < g_pick_rng[k].second; i++) grow(g_pick_tris[i]);
                    V3 c8[8]; if (obj_box(o, c8)) for (auto& q : c8) grow(q);
                    if (lo[0] > hi[0]) grow(V3{o.x, o.y + 3 * o.scale, o.z});
                    ImVec2 sp;
                    if (to_screen(V3{(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2}, &sp)) d = hypotf(sp.x - mx, sp.y - my);
                }
                const float z = hitz[k] < 1e29f ? hitz[k] : 1e29f;
                if (d < ed || (d == ed && z < ez)) { ed = d; ez = z; eb = k; }
            }
            std::vector<std::pair<float, int>> zs;          // (the click-through order: g_pick_list)
            for (int k = 0; k < (int)hitz.size(); k++) if (hitz[k] < 1e29f) zs.push_back({hitz[k], k});
            std::sort(zs.begin(), zs.end());
            g_pick_list.clear();
            if (eb >= 0) g_pick_list.push_back(eb);
            for (auto& z : zs) if (z.second != eb) g_pick_list.push_back(z.second);
            if (eb >= 0) return eb;
        }
        if (best >= 0) return best;
        float bd = 10;
        for (int k = 0; k < (int)E.trk.objects.size(); k++) {
            const Obj& o = E.trk.objects[k]; ImVec2 sp;
            if (!view_shows(o) || !ok(o)) continue;
            if (to_screen(V3{o.x, o.y + 3, o.z}, &sp)) { const float d = hypotf(sp.x - mx, sp.y - my); if (d < bd) { bd = d; best = k; } }
        }
        return best;
    };
    auto part_under = [&](const Obj& o, float mx, float my) {   // a whole piece's shown part under the mouse (its box), -1 none
        const auto* gp = group_parts(o); int best = -1; float bz = 1e30f;
        for (int i = 0; gp && i < (int)gp->size(); i++) {
            V3 c8[8]; if (part_hidden(o, i) || !part_box(o, i, c8)) continue;
            for (auto& f : BOX_FACES)
                for (int t = 0; t < 2; t++) {
                    const V3 &a = c8[f[0]], &b = c8[f[t + 1]], &c = c8[f[t + 2]];
                    ImVec2 A, B, C;
                    if (!to_screen(a, &A) || !to_screen(b, &B) || !to_screen(c, &C)) continue;
                    const float d = (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x);
                    if (fabsf(d) < 1e-6f) continue;
                    const float u = ((B.x - mx) * (C.y - my) - (B.y - my) * (C.x - mx)) / d, v = ((C.x - mx) * (A.y - my) - (C.y - my) * (A.x - mx)) / d, w = 1 - u - v;
                    if (u < 0 || v < 0 || w < 0) continue;
                    auto W = [&](const V3& p) { return vpm.m[3] * p.x + vpm.m[7] * p.y + vpm.m[11] * p.z + vpm.m[15]; };
                    const float z = u * W(a) + v * W(b) + w * W(c);
                    if (z < bz) { bz = z; best = i; }
                }
        }
        return best;
    };
    auto obj_click = [&](float mx, float my, bool drag) {
        V3 g;
        if (E.placing_obj.empty() && g_placing_prefab >= 0 && g_placing_prefab < (int)g_prefabs.size()) {
            if (!place_hit(mx, my, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) return;
            E.snapshot();
            const Prefab& P = g_prefabs[g_placing_prefab];
            prefab_place(P, grid_snap(g.x), grid_snap(g.z)); E.changed();
            if (!P.objs.empty()) tool = obj_tool(P.objs[0]);
            g_placing_prefab = -1;
            g_status = "Placed " + P.name + ". Drag one of its objects to move it all; Q / E turns it.";
            return;
        }
        if (!E.placing_obj.empty()) {
            if (!place_hit(mx, my, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) return;
            E.snapshot();
            g.x = grid_snap(g.x); g.z = grid_snap(g.z);
            Obj o; o.type = E.placing_obj; o.x = g.x; o.z = g.z; o.y = g_snap_ground ? obj_height(g.x, g.z) : g.y; o.yaw = road_yaw(E.net, g.x, g.z);
            if (o.type.rfind("breakable:", 0) == 0) { o.model = o.type.substr(10); o.type = "breakable"; o.otime = 0; }
            if (o.type.rfind("creature:", 0) == 0) { o.kind = o.type.substr(9); o.type = "creature"; }
            if (o.type.rfind("sound:", 0) == 0) { o.kind = o.type.substr(6); o.type = "sound"; o.yaw = 0;
                if (const AmbientSound* a = ambient_of(o.kind); a && a->once) { o.area = true; o.tx = o.x; o.tz = o.z + 30; o.ty = obj_height(o.tx, o.tz); } }
            if (o.type.rfind("plant:", 0) == 0) {           // "plant:<level>:<atomic>"
                std::string r = o.type.substr(6); size_t c2 = r.rfind(':');
                o.level = r.substr(0, c2); o.atomic = atoi(r.c_str() + c2 + 1); o.type = "plant"; o.scale = 1; o.yaw = 0;
                if (o.level == "r04_suburbs") o.level.clear();
                if (auto* pi = plant_info(o.level, o.atomic)) o.kind = pi->kind;
            }
            if (o.type == "house") {                         // its front towards the nearest road
                float bd2 = 1e30f, cx = o.x, cz = o.z + 1;
                for (auto& A : E.net.R) for (auto& c : A.c) { float d = std::hypot(c.x - o.x, c.z - o.z); if (d < bd2) { bd2 = d; cx = c.x; cz = c.z; } }
                o.yaw = atan2f(cx - o.x, cz - o.z) * 57.29578f;
            }
            if (o.type.rfind("model:", 0) == 0) { o.file = model_rel(o.type.substr(6), E.path); o.type = "model"; o.yaw = 0; o.scale = 1; }
            if (o.type == "picture") { o.type = "sign"; o.kind = "picture"; o.text.clear(); o.bcol[3] = 0; o.post = false; o.lift = 2; o.sgw = 16; o.sgh = 12; o.outline = false; }
            if (o.type == "sign") { o.cmode = "none"; o.yaw = fmodf(o.yaw + 180, 360); o.scale = 1; }   // (facing the racers coming)
            if (o.type.rfind("scenery:", 0) == 0) {
                std::string r = o.type.substr(8); size_t c2 = r.rfind(':');
                o.level = r.substr(0, c2); o.atomic = atoi(r.c_str() + c2 + 1); o.type = "scenery"; o.yaw = 0;
            }
            if (o.type.rfind("mover:", 0) == 0) { o.kind = MOVER_KINDS[mover_kind_of(o.type.substr(6))].key; o.type = "mover"; o.mid = next_mover_id(); }
            if (o.type.rfind("unused:", 0) == 0) { o.kind = UNUSED_KINDS[unused_kind_of(o.type.substr(7))].key; o.type = "unused"; o.size = 6; }
            if (o.type == "finish" || o.type == "checkpoint") {   // across the road there (its verges too), else 60 wide
                std::vector<Hit> hits; E.net.surface(o.x, o.z, 0, hits);
                for (auto& h : hits) if (h.road && h.r >= 0 && h.r < (int)E.net.R.size()) o.cw = std::max(o.cw, E.net.R[h.r].verge * 2 + 4);
                if (o.type == "finish")
                    for (int q = 0; q < (int)E.trk.objects.size(); q++) if (E.trk.objects[q].type == "finish") {   // (one: it moves there)
                        Obj& f = E.trk.objects[q]; f.x = o.x; f.y = o.y; f.z = o.z; f.yaw = o.yaw; f.cw = o.cw;
                        E.obj = q; E.placing_obj.clear(); E.changed(); g_status = "The finish line moved there."; return;
                    }
            }
            if (o.type == "lever" || o.type == "timer") {    // it works the nearest gate, trapdoor or pad (change that in its settings)
                if (o.type == "timer") { o.otime = 3; o.yaw = 0; }
                if (o.type == "counter") o.yaw = 0;
                else { o.aw = LEVER_AW; o.ad = LEVER_AD; o.otime = 5; }
                float bd2 = 400;
                int best = -1;
                for (int q = 0; q < (int)E.trk.objects.size(); q++) { const Obj& m = E.trk.objects[q]; if (lever_works(m)) { const float d = std::hypot(m.x - o.x, m.z - o.z); if (d < bd2) { bd2 = d; best = q; } } }
                if (best >= 0) { Obj& m = E.trk.objects[best]; if (m.mid < 0) m.mid = next_mover_id(); o.opens.push_back(m.mid); }
            }
            if (o.type == "launch") { float yr = o.yaw * 0.01745329f; o.tx = o.x + sinf(yr) * 80; o.tz = o.z + cosf(yr) * 80; o.ty = obj_height(o.tx, o.tz); }
            if (o.type == "row") o.spacing = 10;
            if (o.type.rfind("shape:", 0) == 0) {            // "shape:<kind>": a size for it (a box: a wall along the road)
                o.kind = o.type.substr(6); o.type = "shape";
                static const std::map<std::string, std::array<float, 3>> SZ = {{"box", {2, 8, 16}}, {"wedge", {12, 4, 12}}, {"cylinder", {6, 10, 6}},
                                                                               {"sphere", {10, 10, 10}}, {"cone", {8, 10, 8}}, {"pyramid", {12, 8, 12}}};
                auto it = SZ.find(o.kind); if (it == SZ.end()) { o.kind = "box"; it = SZ.find("box"); }
                o.pw = it->second[0]; o.ph = it->second[1]; o.pl = it->second[2];
            }
            if (o.type.rfind("piece:", 0) == 0) {            // "piece:<kind>": its default size, the way up along the road
                const PieceKind& pk = PIECE_KINDS[piece_kind_of(o.type.substr(6))];
                o.type = "piece"; o.kind = pk.key; o.pw = pk.w; o.pl = pk.l; o.ph = pk.h; o.rigid = true;   // (new ones keep their shape)
                o.yaw = 0;                                   // (not turned to the road: user 2026-12-05; Q / E or Rotation turn it)
                {                                            // (the track's look's themed piece, when it has one of this kind)
                    const int st = piece_style_of(E.trk.look);
                    if (st && piece_style_has(st, o.kind)) o.pstyle = PIECE_STYLES[st].key;
                    else if (piece_building(piece_kind_of(o.kind))) o.pstyle = "suburbs";   // (a building is always themed)
                }
                if (piece_kind_of(o.kind) == PIECE_LOOP) {   // (a loop: its way in and way out either side of the click)
                    const float yr = o.yaw * 0.01745329f, d = (o.pw + LOOP_GAP) / 2;
                    o.x -= cosf(yr) * d; o.z += sinf(yr) * d; o.y = obj_height(o.x, o.z);
                }
            }
            if ((o.type == "knight" || o.type == "creature") && !fixed_creature(o)) for (int q = 0; q < 4; q++) o.path.push_back({o.x + 12 * cosf(1.5707963f * q), o.z + 12 * sinf(1.5707963f * q)});
            E.trk.objects.push_back(o); E.obj = (int)E.trk.objects.size() - 1; E.placing_obj.clear(); E.changed();
            g_status = "Placed. Drag it to move it" + std::string(o.type == "launch" ? ", and its purple target to aim it." : ".");
            return;
        }
        if (E.adding_path && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && (E.trk.objects[E.obj].type == "knight" || E.trk.objects[E.obj].type == "creature")) {
            Obj& o = E.trk.objects[E.obj];
            if (ray_plane(mx, my, o.y, &g)) { E.snapshot(); o.path.push_back({g.x, g.z}); E.changed(); }
            return;
        }
        if (E.obj >= 0 && E.obj < (int)E.trk.objects.size() && (E.trk.objects[E.obj].type == "knight" || E.trk.objects[E.obj].type == "creature")) {
            const Obj& o = E.trk.objects[E.obj];
            for (int q = 0; q < (int)o.path.size(); q++) {
                ImVec2 sp; if (to_screen(V3{o.path[q].first, o.y, o.path[q].second}, &sp) && hypotf(sp.x - mx, sp.y - my) < 10) {
                    E.path_drag = q; if (drag) E.drag_before = track_to_json(E.trk); return;
                }
            }
        }
        if (g_part_pick && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && group_parts(E.trk.objects[E.obj])) {   // taking parts off
            Obj& o = E.trk.objects[E.obj]; const int pi = part_under(o, mx, my);
            if (pi >= 0) {
                E.snapshot(); o.hide.push_back(pi); std::sort(o.hide.begin(), o.hide.end()); E.changed();
                g_status = "Part " + std::to_string(pi + 1) + " taken off. Ctrl+Z, or tick it in the Parts list, puts it back.";
                return;
            }
        }
        if (g_multi.size() >= 2 && g_view.handles && obj_tool(tool)) {   // the group's middle dot: drags them all (user 2026-12-04
            const V3 c = multi_centre(E.trk.objects, g_multi); ImVec2 cs;   //  "Can't move objects in group select")
            if (to_screen(V3{c.x, c.y + 0.5f, c.z}, &cs) && hypotf(cs.x - mx, cs.y - my) < GIZ_MID) {
                const int k0 = in_multi(E.obj) ? E.obj : g_multi[0]; const Obj& o = E.trk.objects[k0]; V3 g0;
                g_grab_off[0] = g_grab_off[1] = 0;
                if (ray_plane(mx, my, o.y, &g0) && hypotf(o.x - g0.x, o.z - g0.z) < 2000) { g_grab_off[0] = o.x - g0.x; g_grab_off[1] = o.z - g0.z; }
                if (drag) { g_group_drag = true; g_group_k = k0; E.drag_before = track_to_json(E.trk); }
                return;
            }
        }
        if (E.obj >= 0 && E.obj < (int)E.trk.objects.size() && g_multi.size() < 2 && g_view.handles && obj_tool(tool) && view_shows(E.trk.objects[E.obj]) && !obj_locked(E.trk.objects[E.obj])) {
            const Obj& o = E.trk.objects[E.obj];
            const int h = giz_under(o, mx, my);              // an arrow (height, x, z: a drag along it) or the turn handle
            if (g_gizdrag_phase) fprintf(stderr, "gizclick: handle %d, picks %d%c", h, pick_obj(mx, my, [&](const Obj& q) { return obj_pickable(q, tool); }), 10);   // (tests)
            if (h >= 2 && h <= 4) {
                ImVec2 f, t; float L = 1; giz_axis(o, h, f, t, &L);
                const float vx = t.x - f.x, vy = t.y - f.y, len = std::max(1.0f, hypotf(vx, vy));
                g_giz = drag ? h : 0; g_giz_x0 = o.x; g_giz_y0 = o.y; g_giz_z0 = o.z; g_giz_mx0 = mx; g_giz_my0 = my; g_giz_moved = false;
                g_giz_dir[0] = vx / len; g_giz_dir[1] = vy / len; g_giz_ppu = std::max(0.05f, len / L);
                if (drag) E.drag_before = track_to_json(E.trk);
                return;
            }
            if (h == 1) { g_giz = drag ? 1 : 0; if (drag) E.drag_before = track_to_json(E.trk); return; }
            if (h >= 6 && h <= 9) {                          // a rotate ring: the mouse's way round its middle on screen
                V3 c; float R; ImVec2 cs, p0, p1; float k[3], u[3], v[3]; ring_basis(h, k, u, v);
                if (giz_roll(o, &c, &R) && to_screen(c, &cs) && to_screen(ring_pt(c, R, h, 0), &p0) && to_screen(ring_pt(c, R, h, 1.5707963f), &p1)) {
                    g_rot_c[0] = cs.x; g_rot_c[1] = cs.y; g_rot_prev = atan2f(my - cs.y, mx - cs.x); g_rot_acc = 0;
                    // (round from u to v is the turn's way: on screen clockwise or not - the ring seen from its front or back)
                    g_rot_sgn = (p0.x - cs.x) * (p1.y - cs.y) - (p0.y - cs.y) * (p1.x - cs.x) >= 0 ? 1.0f : -1.0f;
                    for (int q = 0; q < 3; q++) g_rot_axis[q] = k[q];
                    g_rot0 = obj_rot(o); g_rot0e[0] = obj_face(o); g_rot0e[1] = o.pitch; g_rot0e[2] = o.roll;
                    g_giz = drag ? h : 0; if (drag) E.drag_before = track_to_json(E.trk);
                }
                return;
            }
            ImVec2 tcs, tes; V3 tc; float tR;               // (the free turn: between the coloured rings and the white one, or inside
                                                            //  them off any object - on one: that object is picked / dragged)
            const bool band = h == 10 && giz_roll(o, &tc, &tR) && to_screen(tc, &tcs) && to_screen(ring_pt(tc, tR, 9, 0), &tes) &&
                              hypotf(mx - tcs.x, my - tcs.y) > hypotf(tes.x - tcs.x, tes.y - tcs.y) / 1.25f;
            if (h == 10 && (band || pick_obj(mx, my, [&](const Obj& q) { return obj_pickable(q, tool); }) < 0)) {   // the free turn
                g_rot_cur = obj_rot(o); g_rot_last[0] = mx; g_rot_last[1] = my; g_rot0e[0] = obj_face(o); g_rot0e[1] = o.pitch; g_rot0e[2] = o.roll;
                g_giz = drag ? 10 : 0; if (drag) E.drag_before = track_to_json(E.trk);
                return;
            }
            if (h == 5) {                                    // the middle dot: dragged freely along the ground (user 2026-12-04)
                V3 g0; g_grab_off[0] = g_grab_off[1] = 0;
                if (ray_plane(mx, my, o.y, &g0) && hypotf(o.x - g0.x, o.z - g0.z) < 400) { g_grab_off[0] = o.x - g0.x; g_grab_off[1] = o.z - g0.z; }
                if (drag) { E.obj_drag = true; E.drag_before = track_to_json(E.trk); }
                g_dot_cycle = drag && hypotf(mx - g_last_click[0], my - g_last_click[1]) < 5;   // (let go without moving it: the next one under it)
                g_last_click[0] = mx; g_last_click[1] = my;
                return;
            }
        }
        for (int k = 0; k < (int)E.trk.objects.size(); k++) {
            const Obj& o = E.trk.objects[k]; ImVec2 sp;
            if ((o.type == "launch" || (o.type == "sound" && o.area)) && to_screen(V3{o.tx, o.ty, o.tz}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) {
                E.obj = k; g_land_drag = 0; if (drag) { E.target_drag = true; E.drag_before = track_to_json(E.trk); } return;
            }
            for (int s = 0; o.type == "launch" && s < (int)o.lands.size(); s++)
                if (to_screen(V3{o.lands[s][0], o.lands[s][1], o.lands[s][2]}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) {
                    E.obj = k; g_land_drag = s + 1; if (drag) { E.target_drag = true; E.drag_before = track_to_json(E.trk); } return;
                }
        }
        // the object under the mouse, anywhere on it (plants: in the Objects tool only; pieces: in Pieces only, and only they)
        int best = pick_obj(mx, my, [&](const Obj&) { return true; });   // (any object: its own tool opens)
        {   // a click again on the same spot: the next object under it (the one inside, behind; then round again)
            float &lx = g_last_click[0], &ly = g_last_click[1];
            if (best >= 0 && g_multi.size() < 2 && E.obj >= 0 && hypotf(mx - lx, my - ly) < 5 && g_pick_list.size() > 1) {
                auto it = std::find(g_pick_list.begin(), g_pick_list.end(), E.obj);
                if (it != g_pick_list.end()) {
                    ++it; best = it == g_pick_list.end() ? g_pick_list.front() : *it;
                    g_status = "Picked the next one under the mouse (" + std::to_string(g_pick_list.size()) + " there; click again for the next).";
                }
            }
            lx = mx; ly = my;
        }
        if (best >= 0) tool = obj_tool(E.trk.objects[best]);
        if (best >= 0) {                                    // (where on the ground plane it was grabbed, from its middle)
            const Obj& o = E.trk.objects[best]; V3 g0;
            g_grab_off[0] = g_grab_off[1] = 0;
            if (ray_plane(mx, my, o.y, &g0) && hypotf(o.x - g0.x, o.z - g0.z) < 400) { g_grab_off[0] = o.x - g0.x; g_grab_off[1] = o.z - g0.z; }
        }
        if (best >= 0 && g_multi.size() >= 2 && in_multi(best)) {   // one of the group: the group is dragged
            E.obj = best; if (drag) { g_group_drag = true; g_group_k = best; E.drag_before = track_to_json(E.trk); } return;
        }
        g_multi.clear();                                    // (a click elsewhere drops the group)
        if (best >= 0) {                                    // picked; dragged from its middle dot when the gizmo shows (user
            const Obj& o = E.trk.objects[best];             //  2026-12-04: "Selecting objects shouldn't immediately start dragging them")
            const bool giz = g_view.handles && view_shows(o) && !obj_locked(o);
            if (giz && E.obj != best) g_status = "Picked. Drag the dot in its middle to move it, an arrow to move it one way.";
            E.obj = best;
            if (drag && !giz) { E.obj_drag = true; E.drag_before = track_to_json(E.trk); }   // (no gizmo shown: as before)
            return;
        }
        E.obj = -1;                                         // (a click on nothing: nothing picked)
    };
    // Ctrl+click: an object in or out of the group; on nothing, a box starts (its objects join on release)
    auto multi_click = [&](float mx, float my) {
        const int best = pick_obj(mx, my, [&](const Obj& o) { return obj_pickable(o, tool); });
        if (best >= 0 && g_multi.size() >= 2 && in_multi(best)) {   // (decided on release or the first move)
            const Obj& o = E.trk.objects[best]; V3 g0;
            g_group_ctrl_k = best; g_group_ctrl_xy[0] = mx; g_group_ctrl_xy[1] = my; g_grab_off[0] = g_grab_off[1] = 0;
            if (ray_plane(mx, my, o.y, &g0) && hypotf(o.x - g0.x, o.z - g0.z) < 400) { g_grab_off[0] = o.x - g0.x; g_grab_off[1] = o.z - g0.z; }
            E.drag_before = track_to_json(E.trk);
            return;
        }
        if (best >= 0) { multi_toggle(best, tool); return; }
        g_box = true; g_box0[0] = g_box1[0] = mx; g_box0[1] = g_box1[1] = my;
    };
    auto box_end = [&]() {
        g_box = false;
        const float x0 = std::min(g_box0[0], g_box1[0]), x1 = std::max(g_box0[0], g_box1[0]), y0 = std::min(g_box0[1], g_box1[1]), y1 = std::max(g_box0[1], g_box1[1]);
        if (x1 - x0 < 3 && y1 - y0 < 3) return;
        if (tool == 8 && g_ai_tab == 0) {                   // the AI tool: the racing line's points in it join the group
            std::vector<GPt> v = rl_grouped() ? g_grp : std::vector<GPt>();
            if (v.empty() && grp_pt(grp_cur())) v.push_back(grp_cur());
            auto inside = [&](const V3& p) { ImVec2 sp; return to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp) && sp.x >= x0 && sp.x <= x1 && sp.y >= y0 && sp.y <= y1; };
            if (hand_line_used(E.trk)) for (int k = 0; k < (int)E.trk.racing_line.size(); k++) if (inside(rl_show(k))) v.push_back(GPt{-1, k});
            for (int s = 0; s < (int)E.trk.racing_splits.size(); s++)
                for (int k = 0; k < (int)E.trk.racing_splits[s].pts.size(); k++) if (inside(E.trk.racing_splits[s].pts[k])) v.push_back(GPt{s, k});
            grp_set(v);
            if (rl_grouped()) { const GPt c = grp_cur(); if (!grp_has(c.s, c.k)) grp_pick(g_grp.back()); }
            else if (v.size() == 1) grp_pick(v[0]);
            g_status = rl_grouped() ? grp_status() : std::string("No racing-line or split points in the box.");
            return;
        }
        std::vector<int> v = g_multi;
        if (v.empty() && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && obj_pickable(E.trk.objects[E.obj], tool)) v.push_back(E.obj);
        for (int k = 0; k < (int)E.trk.objects.size(); k++) {
            const Obj& o = E.trk.objects[k]; ImVec2 sp;
            if (!obj_pickable(o, tool)) continue;
            if (o.type == "plant" && !cam.top && std::hypot(o.x - cam.pos[0], o.z - cam.pos[2]) > 220.0f) continue;   // (as drawn)
            if (to_screen(V3{o.x, o.y + 3, o.z}, &sp) && sp.x >= x0 && sp.x <= x1 && sp.y >= y0 && sp.y <= y1) v.push_back(k);
        }
        multi_set(v);
        if (!g_multi.empty() && !in_multi(E.obj)) E.obj = g_multi.back();
        g_status = "Group: " + std::to_string(g_multi.size()) + ". Drag the dot in its middle (or one of them) to move them.";
    };
    auto focus_on = [&](const V3& c, float r) {
        float f[3]; cam.fwd(f);
        for (int k = 0; k < 3; k++) cam.pos[k] = (&c.x)[k] - f[k] * (r * 1.4f + 30);
        cam.top_h = std::max(120.0f, r * 2.2f); if (cam.top) { cam.pos[0] = c.x; cam.pos[2] = c.z; }
    };

    static int frame_no = 0;
    while (run) {
        multi_check();
        if (!E.placing_obj.empty()) g_placing_prefab = -1;
        if (g_clicks_n > 0 && ++frame_no > 10 && !E.geo_dirty) {   // (tests) --pickcycle: down on one frame, up on the next, the pick printed
            float x = vp_x + g_clicks_arg[0], y = vp_y + g_clicks_arg[1];
            if (g_clicks_arg[0] < 0 && -(int)g_clicks_arg[0] - 1 < (int)E.trk.objects.size()) {   // (x -k-1: on object k's foot + y up)
                const Obj& o = E.trk.objects[-(int)g_clicks_arg[0] - 1]; ImVec2 sp;
                if (to_screen(V3{o.x, o.y + g_clicks_arg[1], o.z}, &sp)) { x = sp.x; y = sp.y; }
            }
            SDL_Event ev{}; ev.motion.windowID = SDL_GetWindowID(win); g_fake_mouse = true; g_fake_xy[0] = x; g_fake_xy[1] = y;
            if (g_clicks_step == 0) { ev.type = SDL_EVENT_MOUSE_MOTION; ev.motion.x = x; ev.motion.y = y; SDL_PushEvent(&ev);
                                      SDL_Event d{}; d.type = SDL_EVENT_MOUSE_BUTTON_DOWN; d.button.windowID = ev.motion.windowID; d.button.button = SDL_BUTTON_LEFT; d.button.down = true; d.button.x = x; d.button.y = y; SDL_PushEvent(&d); }
            else if (g_clicks_step == 1) { SDL_Event u{}; u.type = SDL_EVENT_MOUSE_BUTTON_UP; u.button.windowID = ev.motion.windowID; u.button.button = SDL_BUTTON_LEFT; u.button.x = x; u.button.y = y; SDL_PushEvent(&u); }
            else { { std::string l; for (int q : g_pick_list) l += " " + std::to_string(q);
              fprintf(stderr, "pickcycle: picked %d (%s) at %.0f %.0f; under it:%s%c", E.obj, E.obj >= 0 && E.obj < (int)E.trk.objects.size() ? E.trk.objects[E.obj].type.c_str() : "-", x, y, l.c_str(), 10); } g_clicks_n--; }
            g_clicks_step = (g_clicks_step + 1) % 3;
        }
        if (!g_dropat_arg.empty() && ++frame_no > 12 && !E.geo_dirty) {   // (tests) --dropat x,y: the eye dropper's pick there
            float x = vp_w / 2, y = vp_h / 2; sscanf(g_dropat_arg.c_str(), "%f,%f", &x, &y);   // ("c": the middle)
            std::string what; const std::string v = drop_pick(vp_x + x, vp_y + y, &what);
            fprintf(stderr, "dropat: %.0f %.0f: '%s' from '%s' (%d models drawn)%c", x, y, v.c_str(), what.c_str(), (int)g_drop_draws.size(), 10);
            g_dropat_arg.clear();
        }
        if (!g_vclicks.empty() && ++g_vclick_frame > 10 && !E.geo_dirty) {   // (tests) --vclicks: SDL clicks in the 3D view, one every other frame
            SDL_Event ev{}; const float x = vp_x + g_vclicks.front().first, y = vp_y + g_vclicks.front().second;
            if (g_vclick_step == 0) {
                ev.type = SDL_EVENT_MOUSE_MOTION; ev.motion.windowID = SDL_GetWindowID(win); ev.motion.x = x; ev.motion.y = y; SDL_PushEvent(&ev);
                SDL_Event d{}; d.type = SDL_EVENT_MOUSE_BUTTON_DOWN; d.button.windowID = ev.motion.windowID; d.button.button = SDL_BUTTON_LEFT; d.button.down = true; d.button.x = x; d.button.y = y; SDL_PushEvent(&d);
                g_fake_mouse = true; g_fake_xy[0] = x; g_fake_xy[1] = y;
            } else {
                SDL_Event u{}; u.type = SDL_EVENT_MOUSE_BUTTON_UP; u.button.windowID = SDL_GetWindowID(win); u.button.button = SDL_BUTTON_LEFT; u.button.x = x; u.button.y = y; SDL_PushEvent(&u);
                g_vclicks.erase(g_vclicks.begin());
                if (g_vclicks.empty() && E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) {
                    const Hazard& h = E.trk.hazards[E.haz];
                    fprintf(stderr, "vclicks: hazard %d at %.2f, %.2f shape %d radius %.2f corners %d (drawing %d, %d corners drawn):", E.haz, h.x, h.z, h.shape, h.radius, (int)h.outline.size(), (int)g_pit_draw, (int)g_pit_pts.size());
                    for (auto& p : h.outline) fprintf(stderr, " (%.1f %.1f)", p[0], p[1]);
                    fprintf(stderr, "%c", 10);
                }
            }
            g_vclick_step ^= 1;
        }
        if (g_gizdrag_phase && ++frame_no > 8 && !E.geo_dirty) {   // (tests) --gizdrag: down, move, up on three frames, then the result
            auto push = [&](Uint32 type, float x, float y) {
                SDL_Event ev{}; ev.type = type; ev.motion.windowID = SDL_GetWindowID(win);
                if (type == SDL_EVENT_MOUSE_MOTION) { ev.motion.x = x; ev.motion.y = y; }
                else { ev.button.button = SDL_BUTTON_LEFT; ev.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN; ev.button.x = x; ev.button.y = y; ev.button.windowID = ev.motion.windowID; }
                SDL_PushEvent(&ev);
            };
            if (g_gizdrag_phase == 1 && g_gizdrag_obj == -3 && g_gdpt[0] >= 0 && g_gdpt[0] < (int)E.trk.roads.size() && g_gdpt[1] >= 0 && g_gdpt[1] < (int)E.trk.roads[g_gdpt[0]].pts.size()) {
                E.road = g_gdpt[0]; E.sel = g_gdpt[1];       // (a road point's arrow, 60% along it)
                ImVec2 f, t;
                if (pt_axis(E.R().pts[E.sel], g_gdpt[2], f, t, nullptr)) {
                    const float sx = f.x + 0.6f * (t.x - f.x), sy = f.y + 0.6f * (t.y - f.y);
                    g_gizdrag_arg[2] += sx - vp_x; g_gizdrag_arg[3] += sy - vp_y; g_gizdrag_arg[0] = sx - vp_x; g_gizdrag_arg[1] = sy - vp_y;
                }
                fprintf(stderr, "gizdragpt: road %d point %d arrow %d on screen %.0f, %.0f%c", E.road, E.sel, g_gdpt[2], g_gizdrag_arg[0], g_gizdrag_arg[1], 10);
            }
            if (g_gizdrag_phase == 4 && g_gizdrag_obj == -3 && E.sel >= 0 && E.sel < (int)E.R().pts.size()) {
                const V3& p = E.R().pts[E.sel];
                fprintf(stderr, "gizdrag: road %d point %d at %.2f, %.2f, %.2f; undo %d%c", E.road, E.sel, p.x, p.y, p.z, (int)E.undo.size(), 10);
            }
            if (g_gizdrag_phase == 1 && g_gizdrag_obj == -4) {   // (-4: the picked hazard's / zone's handle; -5 then: print it)
                const bool zp = !(E.haz >= 0 && E.haz < (int)E.trk.hazards.size());
                const auto hs = (zp && (E.zone < 0 || E.zone >= (int)E.trk.zones.size())) ? std::vector<V3>{} : hz_handles(zp, zp ? E.zone : E.haz); ImVec2 sp;
                if (g_hzdrag_q >= 0 && g_hzdrag_q < (int)hs.size() && to_screen(hs[g_hzdrag_q], &sp)) { g_gizdrag_arg[2] += sp.x - vp_x; g_gizdrag_arg[3] += sp.y - vp_y; g_gizdrag_arg[0] = sp.x - vp_x; g_gizdrag_arg[1] = sp.y - vp_y; }
                fprintf(stderr, "hzdrag: handle %d of %d on screen %.0f, %.0f%c", g_hzdrag_q, (int)hs.size(), g_gizdrag_arg[0], g_gizdrag_arg[1], 10);
                g_gizdrag_obj = -5;
            }
            if (g_gizdrag_phase == 4 && g_gizdrag_obj == -5) {
                if (E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) { const Hazard& h = E.trk.hazards[E.haz];
                    fprintf(stderr, "hzdrag: hazard %d at %.2f, %.2f; w %.2f d %.2f radius %.2f shape %d corners %d; undo %d%c", E.haz, h.x, h.z, h.w, h.d, h.radius, h.shape, (int)h.outline.size(), (int)E.undo.size(), 10); }
                else if (E.zone >= 0 && E.zone < (int)E.trk.zones.size()) { const Zone& z = E.trk.zones[E.zone];
                    fprintf(stderr, "hzdrag: zone %d at %.2f, %.2f; w %.2f d %.2f; undo %d%c", E.zone, z.x, z.z, z.w, z.d, (int)E.undo.size(), 10); }
                g_gizdrag_obj = -1;
            }
            if (g_gizdrag_phase == 1 && g_gizdrag_obj == -2 && g_multi.size() >= 2) {   // (-2: from the group's middle dot)
                const V3 c = multi_centre(E.trk.objects, g_multi); ImVec2 sp;
                if (to_screen(V3{c.x, c.y + 0.5f, c.z}, &sp)) { g_gizdrag_arg[2] += sp.x - vp_x; g_gizdrag_arg[3] += sp.y - vp_y; g_gizdrag_arg[0] = sp.x - vp_x; g_gizdrag_arg[1] = sp.y - vp_y; }
                fprintf(stderr, "gizdragobj: the group's dot on screen %.0f, %.0f%c", g_gizdrag_arg[0], g_gizdrag_arg[1], 10);
                g_gizdrag_obj = -1;
            }
            if (g_gizdrag_phase == 1 && g_gizdrag_obj >= 0 && g_gizdrag_obj < (int)E.trk.objects.size()) {   // (from the object's middle as drawn)
                const Obj& o = E.trk.objects[g_gizdrag_obj]; V3 c8[8], m{o.x, o.y + 3 * o.scale, o.z}; ImVec2 sp;
                if (obj_box(o, c8)) { m = V3{0, 0, 0}; for (auto& q : c8) { m.x += q.x / 8; m.y += q.y / 8; m.z += q.z / 8; } }
                if (g_gizdrag_from == 1) { const float a = obj_face(o) * 0.01745329f, r = giz_radius(o); m = V3{o.x + sinf(a) * r, o.y + 0.5f, o.z + cosf(a) * r}; }
                if (g_gizdrag_from >= 6 && g_gizdrag_from <= 9) { V3 c; float R; if (giz_roll(o, &c, &R)) m = ring_pt(c, R, g_gizdrag_from, 0.7853982f); }   // (--gizdragring: 45 degrees round)
                if (to_screen(m, &sp)) { g_gizdrag_arg[2] += sp.x - vp_x; g_gizdrag_arg[3] += sp.y - vp_y; g_gizdrag_arg[0] = sp.x - vp_x; g_gizdrag_arg[1] = sp.y - vp_y; }
                fprintf(stderr, "gizdragobj: object %d (%s) on screen %.0f, %.0f%c", g_gizdrag_obj, o.type.c_str(), g_gizdrag_arg[0], g_gizdrag_arg[1], 10);
                g_gizdrag_obj = -1;
            }
            const float x0 = vp_x + g_gizdrag_arg[0], y0 = vp_y + g_gizdrag_arg[1], x1 = vp_x + g_gizdrag_arg[2], y1 = vp_y + g_gizdrag_arg[3];
            g_fake_mouse = true;
            if (g_gizdrag_phase == 1) { g_fake_xy[0] = x0; g_fake_xy[1] = y0; push(SDL_EVENT_MOUSE_MOTION, x0, y0); push(SDL_EVENT_MOUSE_BUTTON_DOWN, x0, y0); }
            else if (g_gizdrag_phase == 2) { g_fake_xy[0] = x1; g_fake_xy[1] = y1; push(SDL_EVENT_MOUSE_MOTION, x1, y1); }
            else if (g_gizdrag_phase == 3) push(SDL_EVENT_MOUSE_BUTTON_UP, x1, y1);
            else if (E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                const Obj& o = E.trk.objects[E.obj];
                fprintf(stderr, "gizdrag: object %d at %.2f, %.2f, %.2f facing %.1f (gizmo %d)%c", E.obj, o.x, o.y, o.z, o.yaw, g_giz, 10);
                fprintf(stderr, "gizdrag: faces %.2f, tipped %.2f, turned over %.2f%c", obj_face(o), o.pitch, o.roll, 10); { V3 b8[8]; if (obj_box(o, b8)) { fprintf(stderr, "gizdrag: box"); for (auto& q : b8) fprintf(stderr, " %.3f %.3f %.3f", q.x, q.y, q.z); fprintf(stderr, "%c", 10); } }
                {   V3 c; float R; ImVec2 cs, hs, ts; const float a = obj_face(o) * 0.01745329f, r = giz_radius(o);
                    if (giz_roll(o, &c, &R) && to_screen(c, &cs))
                        for (int h = 6; h <= 9; h++) if (to_screen(ring_pt(c, R, h, 0.7853982f), &hs))
                            fprintf(stderr, "gizdrag: ring %d at %.0f, %.0f round %.0f, %.0f%c", h, hs.x - vp_x, hs.y - vp_y, cs.x - vp_x, cs.y - vp_y, 10);
                    if (to_screen(V3{o.x + sinf(a) * r, o.y + 0.5f, o.z + cosf(a) * r}, &ts) && to_screen(V3{o.x, o.y + 0.5f, o.z}, &cs))
                        fprintf(stderr, "gizdrag: turn handle %.0f, %.0f round %.0f, %.0f%c", ts.x - vp_x, ts.y - vp_y, cs.x - vp_x, cs.y - vp_y, 10);
                }
                for (int k : g_multi) fprintf(stderr, "gizdrag: group member %d at %.2f, %.2f%c", k, E.trk.objects[k].x, E.trk.objects[k].z, 10);
                if (!o.hide.empty()) { fprintf(stderr, "gizdrag: parts taken off:"); for (int i : o.hide) fprintf(stderr, " %d", i); fprintf(stderr, "%c", 10); }
            }
            g_gizdrag_phase = g_gizdrag_phase >= 4 ? 0 : g_gizdrag_phase + 1;
        }
        obj_tris_update();                                  // (objects' triangles for the racing line: as drawn last frame)
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) run = false;
            bool ui_mouse = io.WantCaptureMouse && !look;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_RIGHT && !ui_mouse && tool == 0 && alt_held()) {
                g_gb_resize = true; g_gb_r0 = g_gb_r; g_gb_s0 = g_gb_speed; g_gb_mx0 = e.button.x; g_gb_my0 = e.button.y;
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_RIGHT && !ui_mouse) {
                look = true; SDL_SetWindowRelativeMouseMode(win, true);
                g_rc_xy[0] = e.button.x; g_rc_xy[1] = e.button.y; g_rc_move = 0; g_rc_t = SDL_GetTicks();   // (a click, not a look: the menu)
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_RIGHT) g_gb_resize = false;
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_gb_resize) {   // sideways: the size only (user 2026-12-08: "Only the brush size should be changing")
                g_gb_r = std::clamp(g_gb_r0 + (e.motion.x - g_gb_mx0) * 0.5f, 2.0f, 400.0f);
                char b[80]; snprintf(b, sizeof b, "Brush size %.0f", g_gb_r); g_status = b;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_RIGHT && look) {
                look = false; SDL_SetWindowRelativeMouseMode(win, false);
                if (g_rc_move < 6 && SDL_GetTicks() - g_rc_t < 450) g_ctx_req = true;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && look) g_rc_move += std::fabs(e.motion.xrel) + std::fabs(e.motion.yrel);
            if (e.type == SDL_EVENT_MOUSE_MOTION) {
                SDL_MouseButtonFlags b = SDL_GetMouseState(nullptr, nullptr);
                if (look && !cam.top) { cam.yaw -= e.motion.xrel * 0.004f; cam.pitch = std::clamp(cam.pitch - e.motion.yrel * 0.004f, -1.5f, 1.5f); }
                else if ((b & SDL_BUTTON_MMASK) && !ui_mouse) {          // pan
                    float f[3]; cam.fwd(f); float r[3] = {-f[2], 0, f[0]}; float rl = sqrtf(r[0] * r[0] + r[2] * r[2]) + 1e-6f;
                    float s = cam.top ? cam.top_h * 0.0016f : 0.05f + fabsf(cam.pos[1]) * 0.002f;
                    if (cam.top) { cam.pos[0] += e.motion.xrel * s; cam.pos[2] -= e.motion.yrel * s; }
                    else { for (int k = 0; k < 3; k += 2) cam.pos[k] += r[k] / rl * e.motion.xrel * s; cam.pos[1] += e.motion.yrel * s; }
                }
            }
            if (e.type == SDL_EVENT_MOUSE_WHEEL && !ui_mouse) {
                float f[3]; cam.fwd(f); float s = (6.0f + fabsf(cam.pos[1]) * 0.1f) * ((SDL_GetModState() & SDL_KMOD_CTRL) ? 0.25f : 1.0f);   // (Ctrl: slower)
                if (cam.top) cam.top_h = std::clamp(cam.top_h - e.wheel.y * cam.top_h * 0.1f, 60.0f, 4000.0f);
                else for (int k = 0; k < 3; k++) cam.pos[k] += f[k] * e.wheel.y * s;
            }
            if (e.type == SDL_EVENT_KEY_DOWN && tool == 0 && !io.WantTextInput && !(e.key.mod & SDL_KMOD_CTRL)) {   // the brush, Photoshop's keys
                const bool shift = (e.key.mod & SDL_KMOD_SHIFT) != 0;
                char b[80] = "";
                if (e.key.key == SDLK_LEFTBRACKET || e.key.key == SDLK_RIGHTBRACKET) {
                    const bool up = e.key.key == SDLK_RIGHTBRACKET;
                    if (shift) { g_gb_speed = std::clamp(g_gb_speed + (up ? 5.0f : -5.0f), 5.0f, 100.0f); snprintf(b, sizeof b, "Strength %.0f", g_gb_speed); }
                    else { g_gb_r = std::clamp(up ? std::max(g_gb_r + 1, g_gb_r * 1.2f) : std::min(g_gb_r - 1, g_gb_r / 1.2f), 2.0f, 400.0f); snprintf(b, sizeof b, "Brush size %.0f", g_gb_r); }
                } else if (!e.key.repeat && !shift && e.key.key >= SDLK_0 && e.key.key <= SDLK_9) {
                    const int d = (int)(e.key.key - SDLK_0);
                    g_gb_speed = d == 0 ? 100.0f : std::max(5.0f, d * 10.0f); snprintf(b, sizeof b, "Strength %.0f", g_gb_speed);
                }
                if (b[0]) g_status = b;
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && !io.WantTextInput) {
                bool ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
                if (e.key.key == SDLK_TAB) cam.top = !cam.top;
                if (e.key.key == SDLK_F11) g_panels_hidden = !g_panels_hidden;
                if (e.key.key == SDLK_M && !ctrl && !look) { g_meas_on = !g_meas_on; g_meas_n = 0; g_status = g_meas_on ? "Measure: click two points (M or Esc: done)." : ""; }
                if (e.key.key == SDLK_P && !ctrl && !look) { if (g_drive_on) g_drive_on = false; else drive_start(0); }
                if (ctrl && e.key.key == SDLK_Z) E.do_undo();
                if (ctrl && e.key.key == SDLK_D && obj_tool(tool) && !g_multi.empty()) {   // a copy of the group, a step aside
                    E.snapshot(); const float d = std::max(10.0f, g_snap_grid ? GRID_SIZES[g_grid_i] : 0.0f); multi_copy(d, d); E.changed();
                }
                if (ctrl && e.key.key == SDLK_Y) E.do_redo();
                const bool shift_k = (e.key.mod & SDL_KMOD_SHIFT) != 0;
                // the Ground tool's terrain shapes: Ctrl+C / Ctrl+V / Ctrl+D, Q / E turn, Delete; Esc and Enter for the areas
                const bool ts_mode = tool == 0 && g_gmode == 2, ts_ok = ts_mode && g_ts_sel >= 0 && g_ts_sel < (int)E.trk.terrain.size();
                if (ts_ok && ctrl && !shift_k && e.key.key == SDLK_C) {
                    g_ts_clip = E.trk.terrain[g_ts_sel]; g_ts_has_clip = true; g_clip.clear();
                    g_status = std::string("Copied the ") + TERRAIN_NAMES[g_ts_clip.kind] + ".";
                }
                if (ts_mode && ctrl && !shift_k && (e.key.key == SDLK_V || e.key.key == SDLK_D) && (e.key.key == SDLK_V ? g_ts_has_clip : ts_ok)) {
                    TerrainShape t = e.key.key == SDLK_V ? g_ts_clip : E.trk.terrain[g_ts_sel]; V3 g;
                    const bool inv = io.MousePos.x > vp_x && io.MousePos.x < vp_x + vp_w && io.MousePos.y > vp_y && io.MousePos.y < vp_y + vp_h;
                    if (e.key.key == SDLK_V && inv && ground_point(io.MousePos.x, io.MousePos.y, &g)) { t.x = grid_snap(g.x); t.z = grid_snap(g.z); }
                    else { t.x += 20; t.z += 20; }
                    terrain_snap(t); E.snapshot(); E.trk.terrain.push_back(t); g_ts_sel = (int)E.trk.terrain.size() - 1; E.changed();
                    g_status = std::string(e.key.key == SDLK_V ? "Pasted the " : "Copied the ") + TERRAIN_NAMES[t.kind] + ".";
                }
                if (ts_ok && !ctrl && !look && (e.key.key == SDLK_Q || e.key.key == SDLK_E)) {
                    const float st = g_turn_step > 0 ? g_turn_step : 15.0f; TerrainShape& t = E.trk.terrain[g_ts_sel];
                    E.snapshot(); t.yaw = roundf((t.yaw + (e.key.key == SDLK_Q ? -st : st)) / st) * st; terrain_snap(t); E.changed();
                }
                if (tool == 0 && g_gmode == 4 && g_pth_sel >= 0 && g_pth_sel < (int)E.trk.ground_paths.size() && !g_pth_draw && (e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE)) {
                    E.snapshot(); E.redo.clear(); E.trk.ground_paths.erase(E.trk.ground_paths.begin() + g_pth_sel); g_pth_sel = -1; g_pth_pt = -1;
                    E.ground_rev++; E.dirty = true; g_status = "Path taken away.";
                }
                if (tool == 0 && g_gmode == 4 && e.key.key == SDLK_ESCAPE) { if (g_pth_draw) g_pth_draw = false; else if (g_pth_pt < 0) g_pth_sel = -1; }
                if (ts_ok && (e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE)) { E.snapshot(); E.trk.terrain.erase(E.trk.terrain.begin() + g_ts_sel); g_ts_sel = -1; g_ts_drag = 0; E.changed(); }
                if (tool == 8 && g_ai_tab == 0 && g_sp_new) {   // (Draw a split: Enter ends it on the line, Backspace takes the last point, Esc stops)
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) sp_new_done();
                    else if ((e.key.key == SDLK_BACKSPACE || e.key.key == SDLK_DELETE) && !g_sp_newp.empty()) g_sp_newp.pop_back();
                    else if (e.key.key == SDLK_ESCAPE) { g_sp_new = false; g_sp_newp.clear(); g_status = "No new split."; }
                }
                else if (tool == 8 && g_ai_tab == 0 && g_sp_sel >= 0 && !rl_grouped() && (e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE)) sp_delete();   // (the picked split)
                else if (tool == 8 && g_ai_tab == 0 && g_rl_new) {   // (Draw a new racing line: Enter closes it, Backspace takes the last point, Esc stops)
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) rl_new_close();
                    else if ((e.key.key == SDLK_BACKSPACE || e.key.key == SDLK_DELETE) && !g_rl_newp.empty()) g_rl_newp.pop_back();
                    else if (e.key.key == SDLK_ESCAPE) { g_rl_new = false; g_rl_newp.clear(); g_status = "No new racing line: the one there stays."; }
                }
                else if (tool == 8 && g_ai_tab == 1 && g_rp_sel >= 0 && (e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE)) rp_delete();   // (the picked respawn point)
                else if (tool == 8 && g_ai_tab == 0 && hand_line_used(E.trk) && (g_rl_sel >= 0 || rl_grouped()) && (e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE)) rl_delete();   // (the racing line's picked point)
                if (tool == 8 && g_rp_add && e.key.key == SDLK_ESCAPE) g_rp_add = false;
                if (tool == 8 && g_ai_tab == 1 && g_rp_sel >= 0 && g_rp_sel < (int)E.trk.respawn_points.size() && !ctrl && (e.key.key == SDLK_Q || e.key.key == SDLK_E)) {
                    const float st = g_turn_step > 0 ? g_turn_step : 15.0f; RespPt& q = E.trk.respawn_points[g_rp_sel];   // (Q / E: turn the picked respawn point)
                    E.snapshot(); q.yaw = wrap180(roundf((q.yaw + (e.key.key == SDLK_Q ? -st : st)) / st) * st); E.changed(); g_col.dirty = true;
                }
                if (tool == 0 && e.key.key == SDLK_ESCAPE) { g_area.p.clear(); g_area_drag = false; g_ramp_on = false; if (g_ts_place >= 0) g_ts_place = -1; else if (!g_ts_drag) g_ts_sel = -1; }
                if (tool == 0 && g_gmode == 1 && g_area.shape == GA_OUTLINE && (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER)) area_apply();
                if (g_pit_draw) {                          // a custom pit's outline being drawn
                    if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) pit_draw_done();
                    else if ((e.key.key == SDLK_BACKSPACE || e.key.key == SDLK_DELETE) && !g_pit_pts.empty()) g_pit_pts.pop_back();
                    else if (e.key.key == SDLK_ESCAPE) { g_pit_draw = false; g_pit_pts.clear(); g_status = "No new shape: the pit keeps its own."; }
                    continue;
                }
                bool hz_key = false;                       // the Hazards tool: Ctrl+C / Ctrl+V a pit, spin patch or zone (UX 13: "copy paste doesn't work on hazards")
                if (tool == 2 && ctrl && !shift_k && e.key.key == SDLK_C) {
                    if (E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) { g_hclip = E.trk.hazards[E.haz]; g_hclip_kind = 1; hz_key = true; g_status = g_hclip.kind ? "Copied the spin patch." : "Copied the pit."; }
                    else if (E.zone >= 0 && E.zone < (int)E.trk.zones.size()) { g_zclip = E.trk.zones[E.zone]; g_hclip_kind = 2; hz_key = true; g_status = "Copied the zone."; }
                    if (hz_key) g_clip.clear();
                }
                if (tool == 2 && ctrl && !shift_k && (e.key.key == SDLK_V || e.key.key == SDLK_D) && (e.key.key == SDLK_D ? (E.haz >= 0 || E.zone >= 0) : g_hclip_kind != 0)) {
                    int kind = g_hclip_kind; Hazard h = g_hclip; Zone z = g_zclip;   // (Ctrl+D: the picked one, a step aside)
                    if (e.key.key == SDLK_D) {
                        if (E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) { kind = 1; h = E.trk.hazards[E.haz]; }
                        else if (E.zone >= 0 && E.zone < (int)E.trk.zones.size()) { kind = 2; z = E.trk.zones[E.zone]; }
                        else kind = 0;
                    }
                    V3 g; float x = (kind == 1 ? h.x : z.x) + 20, zz = (kind == 1 ? h.z : z.z) + 20;
                    const bool inv = io.MousePos.x > vp_x && io.MousePos.x < vp_x + vp_w && io.MousePos.y > vp_y && io.MousePos.y < vp_y + vp_h;
                    if (e.key.key == SDLK_V && inv && place_hit(io.MousePos.x, io.MousePos.y, kind == 1 ? h.y : z.y, &g)) { x = grid_snap(g.x); zz = grid_snap(g.z); }
                    std::vector<Hit> hits; E.net.surface(x, zz, 0, hits);
                    float best = -1e9f; for (auto& q : hits) if (q.road) best = std::max(best, q.h);
                    if (kind == 1) {
                        E.snapshot(); h.x = x; h.z = zz; if (best > -1e8f) h.y = best; h.mid = -1;
                        E.trk.hazards.push_back(h); E.haz = (int)E.trk.hazards.size() - 1; E.zone = -1; E.changed(); hz_key = true;
                        g_status = best > -1e8f ? (h.kind ? "Pasted the spin patch." : "Pasted the pit.") : "Pasted (put it on a road: hazards off the roads are left out).";
                    } else if (kind == 2) {
                        E.snapshot(); z.x = x; z.z = zz;
                        E.trk.zones.push_back(z); E.zone = (int)E.trk.zones.size() - 1; E.haz = -1; E.changed(); hz_key = true;
                        g_status = "Pasted the zone.";
                    }
                }
                if (ctrl && e.key.key == SDLK_C && !shift_k && !ts_ok && !hz_key) {         // copy the picked object(s)
                    g_ts_has_clip = false;
                    g_clip.clear();
                    if (!g_multi.empty()) for (int k : g_multi) g_clip.push_back(E.trk.objects[k]);
                    else if (E.obj >= 0 && E.obj < (int)E.trk.objects.size()) g_clip.push_back(E.trk.objects[E.obj]);
                    if (!g_clip.empty()) g_status = "Copied " + std::to_string(g_clip.size()) + (g_clip.size() == 1 ? " object." : " objects.");
                }
                if (ctrl && e.key.key == SDLK_V && !shift_k && !g_clip.empty() && !(ts_mode && g_ts_has_clip) && !hz_key) {   // paste them under the mouse (else a step aside)
                    V3 c{0, 0, 0}; for (auto& o : g_clip) { c.x += o.x; c.z += o.z; } c.x /= g_clip.size(); c.z /= g_clip.size();
                    V3 g; float dx = 10, dz = 10;
                    const bool inv = io.MousePos.x > vp_x && io.MousePos.x < vp_x + vp_w && io.MousePos.y > vp_y && io.MousePos.y < vp_y + vp_h;
                    if (inv && place_hit(io.MousePos.x, io.MousePos.y, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) { dx = grid_snap(g.x) - c.x; dz = grid_snap(g.z) - c.z; }
                    E.snapshot();
                    std::vector<int> nv;
                    for (Obj o : g_clip) { obj_xform(o, 0, 0, 0, dx, dz); obj_ground(o); E.trk.objects.push_back(o); nv.push_back((int)E.trk.objects.size() - 1); }
                    fresh_mover_ids(nv);
                    if (nv.size() > 1) multi_set(nv); else g_multi.clear();
                    E.obj = nv.back(); tool = obj_tool(E.trk.objects[E.obj]); E.changed();
                    g_status = "Pasted " + std::to_string(nv.size()) + (nv.size() == 1 ? " object." : " objects.");
                }
                if (ctrl && shift_k && e.key.key == SDLK_C && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                    g_prop_clip = E.trk.objects[E.obj]; g_prop_has = true; g_status = "Settings copied.";
                }
                if (ctrl && shift_k && e.key.key == SDLK_V && g_prop_has) {
                    E.snapshot(); int n = 0;
                    std::vector<int> ks = g_multi; if (ks.empty() && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) ks.push_back(E.obj);
                    for (int k : ks) if (E.trk.objects[k].type == g_prop_clip.type) { paste_props(E.trk.objects[k]); n++; }
                    E.changed(); g_status = "Settings pasted onto " + std::to_string(n) + (n == 1 ? " object." : " objects.");
                }
                if (ctrl && e.key.key == SDLK_S) { if (E.path.empty()) SDL_ShowSaveFileDialog(on_save, nullptr, win, PROJECT_FILTER, 1, (g_exe_dir + "projects").c_str()); else save_project(E.path); }
                if (e.key.key == SDLK_F5 && !g_build_job.running()) start_export(g_exe_dir + "test_mods", true);
                if (e.key.key == SDLK_ESCAPE && g_drop_id) { g_drop_id = 0; g_status = "Eye dropper stopped."; }
                if (e.key.key == SDLK_ESCAPE) { g_meas_on = false; g_part_pick = false; E.sel = -1; g_multi.clear(); g_grp.clear(); g_box = false; g_placing_prefab = -1; g_road_draw = false; g_placing_spawn = false; g_placing_target = -1; }
                const bool turn_q = e.key.key == SDLK_Q, turn_e = e.key.key == SDLK_E;   // Q / E: turn by the turn step (user 2026-12-04; was R)
                const float tstep = g_turn_step > 0 ? g_turn_step : 15.0f;
                if ((turn_q || turn_e) && !ctrl && !look && obj_tool(tool) && g_multi.size() >= 2) {   // the group about its middle
                    E.snapshot(); multi_turn(turn_q ? -tstep : tstep); E.changed();
                }
                else if ((turn_q || turn_e) && !ctrl && !look && obj_tool(tool) && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                    Obj& o = E.trk.objects[E.obj];             // turn the picked object a step (Q: one way, E: the other)
                    E.snapshot();
                    float a = roundf((obj_face(o) + (turn_q ? -tstep : tstep)) / tstep) * tstep;   // (the way it faces)
                    while (a > 180) a -= 360;
                    while (a <= -180) a += 360;
                    o.yaw = wrap180(obj_sense(o) * a); o.autop = false; E.changed();
                }
                const bool del = e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE;   // (Delete or Backspace)
                if (del && obj_tool(tool) && !g_multi.empty()) { E.snapshot(); multi_delete(); E.changed(); }
                else if (del && obj_tool(tool) && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                    E.snapshot(); E.trk.objects.erase(E.trk.objects.begin() + E.obj); E.obj = -1; E.changed();
                }
                if (del && tool == 1 && E.sel >= 0 && E.sel < (int)E.R().pts.size()) {
                    E.snapshot(); E.R().pts.erase(E.R().pts.begin() + E.sel); if (E.R().pts.size() < 2) E.R().closed = false; E.sel = -1; E.changed();
                }
                else if (del && tool == 2 && E.zone >= 0 && E.zone < (int)E.trk.zones.size()) { E.snapshot(); E.trk.zones.erase(E.trk.zones.begin() + E.zone); E.zone = -1; E.changed(); }
                else if (del && tool == 2 && E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) { E.snapshot(); E.trk.hazards.erase(E.trk.hazards.begin() + E.haz); E.haz = -1; E.changed(); }
                else if (del && tool == 1 && E.room >= 0 && E.room < (int)E.trk.rooms.size()) { E.snapshot(); E.trk.rooms.erase(E.trk.rooms.begin() + E.room); E.room = -1; E.changed(); }
                bool any_pts = false; for (auto& r : E.trk.roads) any_pts |= !r.pts.empty();
                if (e.key.key == SDLK_F) {
                    if (tool == 1 && E.sel >= 0 && E.sel < (int)E.R().pts.size()) focus_on(E.R().pts[E.sel], 60);
                    else if (tool == 1 && any_pts) {
                        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
                        for (auto& r : E.trk.roads) for (auto& p : r.pts) { lo.x = std::min(lo.x, p.x); lo.z = std::min(lo.z, p.z); hi.x = std::max(hi.x, p.x); hi.z = std::max(hi.z, p.z); }
                        focus_on(V3{(lo.x + hi.x) / 2, 0, (lo.z + hi.z) / 2}, std::max(hi.x - lo.x, hi.z - lo.z) * 0.6f);
                    } else if (mesh.vao) {
                        float r = 0; for (int k = 0; k < 3; k++) r = std::max(r, mesh.hi[k] - mesh.lo[k]);
                        focus_on(V3{(mesh.lo[0] + mesh.hi[0]) / 2, (mesh.hi[1] - mesh.lo[1]) / 2, (mesh.lo[2] + mesh.hi[2]) / 2}, r);
                    }
                }
            }
            // ---- road tool: clicks in the 3D view
            float mx, my; SDL_GetMouseState(&mx, &my);
            float wx, wy; { int ww, wh; SDL_GetWindowSize(win, &ww, &wh); wx = io.DisplaySize.x / std::max(1, ww); wy = io.DisplaySize.y / std::max(1, wh); }
            mx *= wx; my *= wy;
            if (g_fake_mouse) { mx = g_fake_xy[0]; my = g_fake_xy[1]; }
            bool in_view = mx >= vp_x && mx < vp_x + vp_w && my >= vp_y && my < vp_y + vp_h;
            if (g_drop_id && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {   // the eye dropper
                std::string what; const std::string v = drop_pick(mx, my, &what);
                if (!v.empty()) { g_drop_for = g_drop_id; g_drop_id = 0; g_drop_val = v; g_drop_frame = ImGui::GetFrameCount(); g_status = "Texture copied from " + what + ": " + v.substr(v.find(':') + 1) + "."; }
                else g_status = what.empty() ? "Eye dropper: nothing there - click a road, the ground or a model (Esc: stop)."
                                             : "Eye dropper: " + what + " there has no game texture (Esc: stop).";
                continue;
            }
            if (g_meas_on && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {   // the measure tool's points
                V3 g;
                if (place_hit(mx, my, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) { if (g_meas_n == 1) { g_meas[1] = g; g_meas_n = 2; } else { g_meas[0] = g; g_meas_n = 1; } }
                continue;
            }
            if (g_placing_spawn && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {   // the Test's start flag
                V3 g;
                if (place_hit(mx, my, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) {
                    E.trk.spawn_on = true; E.trk.spawn[0] = g.x; E.trk.spawn[1] = g.y; E.trk.spawn[2] = g.z; E.trk.spawn[3] = road_yaw(E.net, g.x, g.z);
                    E.dirty = true; E.geo_dirty = true; g_status = "Test starts at the flag.";
                }
                g_placing_spawn = false;
                continue;
            }
            if (g_placing_target >= 0 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {   // a launch pad's landing spot
                V3 g;
                if (g_placing_target < (int)E.trk.objects.size() && E.trk.objects[g_placing_target].type == "launch" && place_hit(mx, my, E.trk.objects[g_placing_target].ty, &g)) {
                    E.snapshot(); Obj& o = E.trk.objects[g_placing_target];
                    const float gx = grid_snap(g.x), gz = grid_snap(g.z);
                    if (g_placing_land == 0) { o.tx = gx; o.tz = gz; o.ty = g.y; }
                    else if (g_placing_land > 0 && g_placing_land <= (int)o.lands.size()) { auto& L = o.lands[g_placing_land - 1]; L[0] = gx; L[1] = g.y; L[2] = gz; }
                    else {                                   // a new spot: an equal share, the others' shares scaled down
                        const float n = (float)o.lands.size() + 2, share = 100.0f / n;
                        o.lchance *= (n - 1) / n; for (auto& L : o.lands) L[3] *= (n - 1) / n;
                        o.lands.push_back({gx, g.y, gz, share});
                    }
                    E.obj = g_placing_target;
                    E.changed(); g_status = g_placing_land < 0 ? "Landing spot added: set the chances in the pad's settings." : "Landing spot set (drag its marker to move it).";
                }
                g_placing_target = -1;
                continue;
            }
            if ((tool == 1 || tool == 2 || tool == 6 || tool == 8) && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse &&
                !g_road_draw && !E.placing_room && E.placing_haz < 0 && E.placing_zone < 0) {   // an object under the mouse: picked, its tool opens
                bool near_pt = false;                       // (a road point there comes first)
                if (tool == 1) for (const V3& p : E.R().pts) { ImVec2 sp; if (to_screen(p, &sp) && hypotf(sp.x - mx, sp.y - my) < 14) near_pt = true; }
                if (tool == 2) {                            // (Hazards: a zone's circle or a hazard's diamond there comes first)
                    for (const Zone& z : E.trk.zones) { ImVec2 sp; if (to_screen(V3{z.x, z.y, z.z}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) near_pt = true; }
                    for (const Hazard& h : E.trk.hazards) { ImVec2 sp; if (to_screen(V3{h.x, h.y, h.z}, &sp) && hypotf(sp.x - mx, sp.y - my) < 12) near_pt = true; }
                    if (g_pit_draw) near_pt = true;         // (a custom pit's outline being drawn; the picked one's handles)
                    const bool hp = E.haz >= 0 && E.haz < (int)E.trk.hazards.size(), zp = !hp && E.zone >= 0 && E.zone < (int)E.trk.zones.size();
                    if (hp || zp) for (const V3& q : hz_handles(zp, hp ? E.haz : E.zone)) { ImVec2 sp; if (to_screen(q, &sp) && hypotf(sp.x - mx, sp.y - my) < 9) near_pt = true; }
                }
                if (tool == 8 && g_ai_tab == 0 && (g_rl_new || (hand_line_used(E.trk) && (rl_pick(mx, my) >= 0 || rl_line_at(mx, my, nullptr))))) near_pt = true;   // (AI: the racing line's points and the line come first)
                if (tool == 8 && g_ai_tab == 1 && (g_rp_add || rp_pick(mx, my) >= 0)) near_pt = true;   // (Respawn: its points; Add points)
                // (the AI tool picks no objects: user 2026-12-08, "you can't accidentally select objects, entities when adjusting
                //  the racing line")
                // (nor the Road tool: user 2026-12-08, "In road mode, make it so you can't accidentally select objects, triggers
                //  and entities")
                const int k = near_pt || tool == 8 || tool == 1 ? -1 : pick_obj(mx, my, [](const Obj&) { return true; });
                if (k >= 0) { tool = obj_tool(E.trk.objects[k]); obj_click(mx, my, true); continue; }
                E.obj = -1; g_multi.clear();                // (on nothing: nothing picked)
                if (tool != 1 && !(tool == 2 && near_pt)) { E.sel = -1; E.zone = -1; E.haz = -1; E.room = -1; }   // (Hazards: a handle / diamond / circle hit keeps it)
            }
            if (tool == 1 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) road_click(mx, my, true);
            if (tool == 2 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) hz_click(mx, my, true);
            if (tool == 8 && g_ai_tab == 1 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse &&
                (rp_giz_down(mx, my) || rp_down(mx, my))) {}   // (Respawn tab: own respawn points)
            else if (tool == 8 && g_ai_tab == 0 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse && !rl_giz_down(mx, my) && !sp_down(mx, my)) rl_down(mx, my);
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_rpgiz) rp_giz_move(mx, my);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_rpgiz) rp_giz_up();
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_rp_drag) rp_move(mx, my);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_rp_drag) rp_up();
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_rlgiz) rl_giz_move(mx, my);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_rlgiz) rl_giz_up();
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_rl_drag && g_rlmouse_n < 0) rl_move(mx, my);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_rl_drag && g_rlmouse_n < 0) rl_up();
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_sp_drag) sp_move(mx, my);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_sp_drag) sp_up();
            if (tool == 0 && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {
                if (g_gmode == 1) area_down(mx, my, e.button.clicks >= 2);
                else if (g_gmode == 2) shape_down(mx, my);
                else if (g_gmode == 4) path_down(mx, my);
                else stroke_begin(mx, my);
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_gb_down && g_gstroke_n < 0) stroke_end();
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) { if (g_area_drag) area_up(); if (g_ts_drag) shape_up(); }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && (g_pth_draw || g_pth_pt >= 0) && g_gmouse_n < 0) { path_move(mx, my); path_up(); }
            if (obj_tool(tool) && e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && in_view && !ui_mouse) {
                if ((SDL_GetModState() & SDL_KMOD_CTRL) && E.placing_obj.empty() && g_placing_prefab < 0 && !E.adding_path) multi_click(mx, my);
                else obj_click(mx, my, true);
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_box) { g_box1[0] = mx; g_box1[1] = my; }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_box) { g_box1[0] = mx; g_box1[1] = my; box_end(); }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_group_ctrl_k >= 0 && hypotf(mx - g_group_ctrl_xy[0], my - g_group_ctrl_xy[1]) > 4) {
                if (g_group_ctrl_k < (int)E.trk.objects.size() && in_multi(g_group_ctrl_k)) { g_group_drag = true; g_group_k = g_group_ctrl_k; E.obj = g_group_ctrl_k; }
                g_group_ctrl_k = -1;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_group_ctrl_k >= 0) {
                if (g_group_ctrl_k < (int)E.trk.objects.size()) multi_toggle(g_group_ctrl_k, tool);
                g_group_ctrl_k = -1;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_group_drag && g_group_k >= 0 && g_group_k < (int)E.trk.objects.size()) {
                const Obj& o = E.trk.objects[g_group_k];
                V3 g; if (ray_plane(mx, my, o.y, &g)) { const float dx = grid_snap(g.x + g_grab_off[0]) - o.x, dz = grid_snap(g.z + g_grab_off[1]) - o.z; if (dx != 0 || dz != 0) multi_move(dx, dz); }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_group_drag) {
                g_group_drag = false;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && E.path_drag >= 0 && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                Obj& o = E.trk.objects[E.obj];
                V3 g; if (E.path_drag < (int)o.path.size() && ray_plane(mx, my, o.y, &g)) { o.path[E.path_drag] = {grid_snap(g.x), grid_snap(g.z)}; E.geo_dirty = true; E.dirty = true; }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && E.path_drag >= 0) {
                E.path_drag = -1;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && (E.obj_drag || E.target_drag) && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                Obj& o = E.trk.objects[E.obj];
                V3 g; if (ray_plane(mx, my, E.target_drag ? o.ty : o.y, &g)) {
                    if (E.target_drag && o.type == "launch" && g_land_drag > 0 && g_land_drag <= (int)o.lands.size()) {
                        auto& L = o.lands[g_land_drag - 1]; L[0] = grid_snap(g.x); L[2] = grid_snap(g.z); L[1] = obj_height(L[0], L[2]); }
                    else if (E.target_drag) { o.tx = grid_snap(g.x); o.tz = grid_snap(g.z); o.ty = obj_height(o.tx, o.tz); }
                    else obj_drag_to(E.obj, g.x + g_grab_off[0], g.z + g_grab_off[1]);
                    E.geo_dirty = true; E.dirty = true;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_giz && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {
                Obj& o = E.trk.objects[E.obj];
                if (g_giz == 1) {                            // turn: to where the mouse is on the ground round it
                    V3 g; if (ray_plane(mx, my, o.y, &g) && hypotf(g.x - o.x, g.z - o.z) > 0.5f) {
                        const float want = angle_snap(atan2f(g.x - o.x, g.z - o.z) * 57.29578f);
                        const float d = wrap180(want - obj_face(o));
                        if (fabsf(d) > 0.01f) {
                            const float keep[3] = {o.tx, o.ty, o.tz}; const auto keep_l = o.lands;
                            obj_xform(o, o.x, o.z, d, 0, 0);
                            if (o.type == "launch") { o.tx = keep[0]; o.ty = keep[1]; o.tz = keep[2]; o.lands = keep_l; }   // (its landing spots stay put)
                            if (o.type == "sound" && o.area) o.ty = obj_height(o.tx, o.tz);
                            E.geo_dirty = true; E.dirty = true;
                        }
                        g_status = "Rotation " + std::to_string((int)roundf(obj_face(o))) + " degrees" + (snap_free() || g_turn_step <= 0 ? "" : " (hold Shift: any angle)");
                    }
                } else if (g_giz >= 6 && g_giz <= 9) {      // a rotate ring: as the mouse goes round its middle (any number of times)
                    const float an = atan2f(my - g_rot_c[1], mx - g_rot_c[0]);
                    g_rot_acc += wrap180((an - g_rot_prev) * 57.29578f); g_rot_prev = an;
                    float d = g_rot_sgn * g_rot_acc;
                    const float before[3] = {o.yaw, o.pitch, o.roll};
                    obj_set_rot(o, rot_mul(rot_axis(g_rot_axis, d), g_rot0));
                    rot_snap_changed(o, g_rot0e, g_giz == 7);   // (the turn step, on whole steps; Shift: any angle)
                    if (before[0] != o.yaw || before[1] != o.pitch || before[2] != o.roll) { E.geo_dirty = true; E.dirty = true; }
                    char b[160]; snprintf(b, sizeof b, "Turned %.0f degrees about %s; Rotation %.0f, %.0f, %.0f%s", d, g_giz == 6 ? "x" : g_giz == 7 ? "up" : g_giz == 8 ? "z" : "the view",
                                          obj_face(o), o.pitch, o.roll, snap_free() || g_turn_step <= 0 ? "" : " (hold Shift: any angle)");
                    g_status = b;
                } else if (g_giz == 10) {                    // the free turn: the near side follows the mouse (Blender's trackball)
                    const float dx = mx - g_rot_last[0], dy = my - g_rot_last[1], dl = hypotf(dx, dy);
                    if (dl > 0.5f) {
                        float s[3], u[3]; basis(fwd, s, u);
                        const float w[3] = {-s[0] * dx - u[0] * dy, -s[1] * dx - u[1] * dy, -s[2] * dx - u[2] * dy};   // (the mouse's way in the world)
                        const float n[3] = {w[1] * fwd[2] - w[2] * fwd[1], w[2] * fwd[0] - w[0] * fwd[2], w[0] * fwd[1] - w[1] * fwd[0]};   // (w x fwd)
                        g_rot_cur = rot_mul(rot_axis(n, dl * 0.5f), g_rot_cur);
                        obj_set_rot(o, g_rot_cur); rot_snap_changed(o, g_rot0e, false);   // (g_rot_cur runs on unsnapped)
                        g_rot_last[0] = mx; g_rot_last[1] = my; E.geo_dirty = true; E.dirty = true;
                    }
                    char b[160]; snprintf(b, sizeof b, "Free turn: Rotation %.0f, %.0f, %.0f%s", obj_face(o), o.pitch, o.roll, snap_free() || g_turn_step <= 0 ? "" : " (hold Shift: any angle)");
                    g_status = b;
                } else if (g_giz >= 3) {                     // along x / z: the mouse's way along the arrow
                    const float t = ((mx - g_giz_mx0) * g_giz_dir[0] + (my - g_giz_my0) * g_giz_dir[1]) / std::max(0.01f, g_giz_ppu);
                    obj_drag_to(E.obj, g_giz == 3 ? g_giz_x0 + t : g_giz_x0, g_giz == 4 ? g_giz_z0 + t : g_giz_z0);
                    if (g_giz == 3) o.z = g_giz_z0; else o.x = g_giz_x0;   // (the other way stays: no grid snap there)
                    char b[96]; snprintf(b, sizeof b, "%s %.1f%s", g_giz == 3 ? "x" : "z", g_giz == 3 ? o.x : o.z, snap_free() ? "" : " (hold Shift: off the grid)");
                    g_status = b;
                } else {                                     // raise / lower with the mouse
                    if (hypotf(mx - g_giz_mx0, my - g_giz_my0) > 3) g_giz_moved = true;
                    float y = g_giz_y0 + ((mx - g_giz_mx0) * g_giz_dir[0] + (my - g_giz_my0) * g_giz_dir[1]) / g_giz_ppu;   // (along the arrow on screen)
                    if (!snap_free()) y = roundf(y);
                    if (g_giz_moved && fabsf(y - o.y) > 1e-4f) { o.y = y; o.autop = false; E.geo_dirty = true; E.dirty = true; }
                    const float lift = o.y - obj_height(o.x, o.z);
                    char b[96]; snprintf(b, sizeof b, "Y %.1f (%+.1f above the ground)%s", o.y, lift, snap_free() ? "" : "; hold Shift: free");
                    g_status = b;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_giz) {
                g_giz = 0;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && (E.obj_drag || E.target_drag)) {
                E.obj_drag = E.target_drag = false; g_snap_lock = -1;
                const bool still = track_to_json(E.trk) == E.drag_before;
                if (!still) { E.push_undo(E.drag_before); E.redo.clear(); }
                if (g_dot_cycle && still && E.obj >= 0 && pick_obj(mx, my, [](const Obj&) { return true; }) >= 0 && g_pick_list.size() > 1) {
                    auto it = std::find(g_pick_list.begin(), g_pick_list.end(), E.obj);   // (clicked again on the picked one's middle dot: the
                    if (it != g_pick_list.end()) {                                         //  next one under the mouse, as a click beside it)
                        ++it; E.obj = it == g_pick_list.end() ? g_pick_list.front() : *it; tool = obj_tool(E.trk.objects[E.obj]);
                        g_status = "Picked the next one under the mouse (" + std::to_string(g_pick_list.size()) + " there; click again for the next).";
                    }
                }
                g_dot_cycle = false;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && E.haz_drag && E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) {
                Hazard& h = E.trk.hazards[E.haz];
                V3 g; if (ray_plane(mx, my, h.y, &g)) {
                    std::vector<Hit> hits; E.net.surface(g.x, g.z, 0, hits);
                    float best = -1e9f; for (auto& x : hits) if (x.road && std::fabs(x.h - h.y) < 20) best = std::max(best, x.h);
                    h.x = grid_snap(g.x); h.z = grid_snap(g.z); if (best > -1e8f) h.y = best; E.geo_dirty = true; E.dirty = true;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_hz_handle >= 0) {   // a handle dragged: the side follows (the other stays: its middle moves half)
                const bool zh = g_hz_handle_z; const int k = zh ? E.zone : E.haz;
                if (k >= 0 && k < (zh ? (int)E.trk.zones.size() : (int)E.trk.hazards.size())) {
                    float* px = zh ? &E.trk.zones[k].x : &E.trk.hazards[k].x; float* pz = zh ? &E.trk.zones[k].z : &E.trk.hazards[k].z;
                    const float y = zh ? E.trk.zones[k].y : E.trk.hazards[k].y, yaw = zh ? E.trk.zones[k].yaw : E.trk.hazards[k].yaw;
                    V3 g; if (ray_plane(mx, my, y, &g)) {
                        float ux, uz, vx, vz; frame_of(yaw, &ux, &uz, &vx, &vz);
                        const float gx = grid_snap(g.x), gz = grid_snap(g.z);
                        const float u = (gx - *px) * ux + (gz - *pz) * uz, v = (gx - *px) * vx + (gz - *pz) * vz;
                        if (!zh && E.trk.hazards[k].kind) { Hazard& h = E.trk.hazards[k]; h.radius = std::clamp(std::max(fabsf(gx - h.x), fabsf(gz - h.z)), HAZ_MIN, HAZ_MAX); }
                        else if (!zh && E.trk.hazards[k].shape == 2 && g_hz_handle < (int)E.trk.hazards[k].outline.size()) { E.trk.hazards[k].outline[g_hz_handle] = {u, v}; pit_sync(E.trk.hazards[k]); }
                        else {
                            float* half = g_hz_handle < 2 ? (zh ? &E.trk.zones[k].w : &E.trk.hazards[k].w) : (zh ? &E.trk.zones[k].d : &E.trk.hazards[k].d);
                            const float lo = zh ? ZONE_MIN : PIT_SIZE_MIN, hi = zh ? ZONE_MAX : PIT_SIZE_MAX;
                            const float sgn = (g_hz_handle % 2) ? -1.0f : 1.0f, reach = (g_hz_handle < 2 ? u : v) * sgn;   // (where the side goes)
                            const float other = -*half, nh = std::clamp((reach - other) / 2, lo, hi), mid = other + nh;     // (the far side stays)
                            *half = nh;
                            const float dm = mid * sgn;
                            if (g_hz_handle < 2) { *px += dm * ux; *pz += dm * uz; } else { *px += dm * vx; *pz += dm * vz; }
                            if (!zh) pit_sync(E.trk.hazards[k]);
                        }
                        E.geo_dirty = true; E.dirty = true;
                    }
                }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_hz_handle >= 0) {
                g_hz_handle = -1;
                if (track_to_json(E.trk) != g_hz_handle_before) { E.push_undo(g_hz_handle_before); E.redo.clear(); E.changed(); }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && E.haz_drag) {
                E.haz_drag = false;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && E.zone_drag && E.zone >= 0 && E.zone < (int)E.trk.zones.size()) {
                Zone& z = E.trk.zones[E.zone];             // (moved on its own height: set that on the left)
                V3 g; if (ray_plane(mx, my, z.y, &g)) { z.x = grid_snap(g.x); z.z = grid_snap(g.z); E.geo_dirty = true; E.dirty = true; }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && E.zone_drag) {
                E.zone_drag = false;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && E.room_drag && E.room >= 0 && E.room < (int)E.trk.rooms.size()) {
                Room& m = E.trk.rooms[E.room];
                V3 g; if (ray_plane(mx, my, m.y, &g)) { m.x = grid_snap(g.x); m.z = grid_snap(g.z); E.geo_dirty = true; E.dirty = true; }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && E.room_drag) {
                E.room_drag = false;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_pgiz && E.sel >= 0 && E.sel < (int)E.R().pts.size()) {   // a point's arrow
                V3& p = E.R().pts[E.sel];
                const float t = ((mx - g_pgiz_m0[0]) * g_pgiz_dir[0] + (my - g_pgiz_m0[1]) * g_pgiz_dir[1]) / g_pgiz_ppu;
                if (g_pgiz == 2) { float y = g_pgiz_p0[1] + t; if (!snap_free()) y = roundf(y); p.y = y; }
                else if (g_pgiz == 3) { p.x = grid_snap(g_pgiz_p0[0] + t); p.z = g_pgiz_p0[2]; }
                else { p.z = grid_snap(g_pgiz_p0[2] + t); p.x = g_pgiz_p0[0]; }
                E.geo_dirty = true; E.dirty = true;
                char b[96];
                if (g_pgiz == 2) snprintf(b, sizeof b, "Y %.1f%s", p.y, snap_free() ? "" : " (hold Shift: free)");
                else snprintf(b, sizeof b, "%s %.1f%s", g_pgiz == 3 ? "X" : "Z", g_pgiz == 3 ? p.x : p.z, snap_free() ? "" : " (hold Shift: off the grid)");
                g_status = b;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && g_pgiz) {
                g_pgiz = 0;
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && E.dragging && E.sel >= 0 && E.sel < (int)E.R().pts.size()) {
                V3& p = E.R().pts[E.sel];
                V3 g; if (ray_plane(mx, my, p.y, &g)) { p.x = grid_snap(g.x); p.z = grid_snap(g.z); E.geo_dirty = true; E.dirty = true; }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && E.dragging) {
                E.dragging = false;
                Road& A = E.R();                         // an open road's end dropped on another road joins it there
                if (!A.closed && E.sel >= 0 && (E.sel == 0 || E.sel == (int)A.pts.size() - 1)) {
                    V3 g = A.pts[E.sel]; int j = snap_to_road(g, E.road);
                    if (j >= 0) { A.pts[E.sel] = g; E.geo_dirty = true; g_status = "Joined to road " + std::to_string(j + 1) + "."; }
                }
                if (track_to_json(E.trk) != E.drag_before) { E.push_undo(E.drag_before); E.redo.clear(); }
            }
        }
        {   // fly while looking
            Uint64 now = SDL_GetTicksNS(); float dt = (now - last) / 1e9f; last = now; fps = fps * 0.95f + (dt > 0 ? 1 / dt : 60) * 0.05f;
            g_frame_dt = std::min(dt, 0.1f);
            const bool* ks = SDL_GetKeyboardState(nullptr);
            if (look && !io.WantTextInput) {
                float f[3]; cam.fwd(f); float r[3] = {-f[2], 0, f[0]}; float rl = sqrtf(r[0] * r[0] + r[2] * r[2]) + 1e-6f;
                float sp = (ks[SDL_SCANCODE_LSHIFT] ? 300.0f : (ks[SDL_SCANCODE_LCTRL] || ks[SDL_SCANCODE_RCTRL]) ? 20.0f : 80.0f) * dt;   // (Ctrl: slower)
                for (int k = 0; k < 3; k++) {
                    cam.pos[k] += f[k] * sp * ((ks[SDL_SCANCODE_W] ? 1 : 0) - (ks[SDL_SCANCODE_S] ? 1 : 0));
                    cam.pos[k] += r[k] / rl * sp * ((ks[SDL_SCANCODE_A] ? 1 : 0) - (ks[SDL_SCANCODE_D] ? 1 : 0));   // (r: screen left)
                }
                cam.pos[1] += sp * ((ks[SDL_SCANCODE_E] ? 1 : 0) - (ks[SDL_SCANCODE_Q] ? 1 : 0));
            }
        }
        {   std::string pp, po, ps, pe;
            { std::lock_guard<std::mutex> lk(g_pick_mx); pp.swap(g_picked_port); po.swap(g_picked_open); ps.swap(g_picked_save); pe.swap(g_picked_export); }
            if (!pp.empty()) { std::string ver, prob = port_problem(pp, &ver); if (prob.empty()) { g_port = pp; settings_save(); start_cache_build(); } else g_status = prob; }
            if (!po.empty()) open_project(po);
            if (!ps.empty()) { if (ps.size() < 5 || ps.substr(ps.size() - 5) != ".json") ps += ".json"; save_project(ps); }
            if (!pe.empty()) start_export(pe, false);
            std::string pm; { std::lock_guard<std::mutex> lk(g_pick_mx); pm.swap(g_picked_model_cb); }
            if (!pm.empty() && g_pick_sign >= 0 && g_pick_sign < (int)E.trk.objects.size() && E.trk.objects[g_pick_sign].type == "sign") {
                E.snapshot(); Obj& o = E.trk.objects[g_pick_sign]; o.picture = model_rel(norm_path(pm), E.path); E.changed();
                if (o.text == "Sign") o.text.clear();       // (the default text: the picture alone)
                int pw = 0, ph = 0;
                if (o.kind == "picture" && picture_size(pm, &pw, &ph) && pw > 0 && ph > 0) o.sgh = std::clamp(o.sgw * ph / pw, 0.5f, 400.0f);   // (its shape)
                g_status = "The sign's picture: " + o.picture;
            } else if (!pm.empty() && g_pick_mover >= 0 && g_pick_mover < (int)E.trk.objects.size() && E.trk.objects[g_pick_mover].type == "mover") {
                E.snapshot(); Obj& o = E.trk.objects[g_pick_mover]; o.file = model_rel(norm_path(pm), E.path); o.scale = 1; E.changed();
                g_status = "The gate's own model: " + o.file;
            } else if (!pm.empty()) { E.placing_obj = "model:" + norm_path(pm); tool = 3; g_status = "Click the ground where the model goes."; }
            if (!pm.empty()) { g_pick_mover = -1; g_pick_sign = -1; }
        }
        if (g_gtool_arg >= 0) { g_gb = std::clamp(g_gtool_arg, 0, (int)GB_GRID); g_gtool_arg = -1; if (!g_gtex_arg.empty()) g_gb_tex = g_gtex_arg; }
        if (g_gsurf_arg >= 0) { g_gb_surf = g_gsurf_arg; g_gsurf_arg = -1; }
        if (g_gsize_arg > 0) { g_gsize = g_gsize_arg <= 7 ? 5 : g_gsize_arg <= 14 ? 10 : 20; g_gsize_arg = -1; }
        if (g_objmove_on && !E.geo_dirty && E.obj >= 0 && E.obj < (int)E.trk.objects.size()) {   // (tests) --objmove
            E.snapshot(); obj_drag_to(E.obj, g_objmove[0], g_objmove[1]); E.changed(); g_objmove_on = 0; g_objmove_shown = true;
            const Obj& o = E.trk.objects[E.obj];
            fprintf(stderr, "objmove: object %d at %.2f, %.2f facing %.1f width %.1f, locked onto %d%c", E.obj, o.x, o.z, o.yaw, o.pw, g_snap_lock, 10);
            if (!g_save_arg.empty()) save_project(g_save_arg);
        }
        static int mtest_frames = 0;                            // (a few frames in: the view laid out, for --ctrlbox / --ctrlclicks)
        if (g_mtest_on && !E.geo_dirty && ++mtest_frames > 3) {   // (tests) --multisel / --boxsel ... --placeprefab
            g_mtest_on = false;
            std::vector<int> v;
            for (int k : g_multisel_arg) if (k >= 0 && k < (int)E.trk.objects.size()) v.push_back(k);
            if (g_boxsel_on) for (int k = 0; k < (int)E.trk.objects.size(); k++) {
                const Obj& o = E.trk.objects[k];
                if (obj_pickable(o, tool) && o.x >= std::min(g_boxsel_arg[0], g_boxsel_arg[2]) && o.x <= std::max(g_boxsel_arg[0], g_boxsel_arg[2]) &&
                    o.z >= std::min(g_boxsel_arg[1], g_boxsel_arg[3]) && o.z <= std::max(g_boxsel_arg[1], g_boxsel_arg[3])) v.push_back(k);
            }
            multi_set(v); if (!v.empty()) E.obj = g_multi.back();
            if (g_ctrlbox_on) { multi_click(vp_x + g_ctrlbox_arg[0], vp_y + g_ctrlbox_arg[1]); g_box1[0] = vp_x + g_ctrlbox_arg[2]; g_box1[1] = vp_y + g_ctrlbox_arg[3]; if (g_box) box_end(); }
            for (auto& c : g_ctrlclick_arg) multi_click(vp_x + c.first, vp_y + c.second);
            if (g_objclick_on) { E.obj = -1; obj_click(vp_x + g_objclick_arg[0], vp_y + g_objclick_arg[1], false);
                                 fprintf(stderr, "objclick: picked %d %s%c", E.obj, E.obj >= 0 ? E.trk.objects[E.obj].type.c_str() : "-", 10); }
            if (g_mmove_on) { E.snapshot(); multi_move(g_mmove_arg[0], g_mmove_arg[1]); E.changed(); }
            if (g_mturn_on) { E.snapshot(); multi_turn(g_mturn_arg); E.changed(); }
            if (g_mcopy_on) { E.snapshot(); multi_copy(g_mcopy_arg[0], g_mcopy_arg[1]); E.changed(); }
            if (!g_saveprefab_arg.empty()) fprintf(stderr, "multi: prefab %s saved: %d%c", g_saveprefab_arg.c_str(), (int)prefab_save(g_saveprefab_arg), 10);
            if (g_mdel_arg) { E.snapshot(); multi_delete(); E.changed(); }
            if (!g_pplace_name.empty()) {
                if (!g_prefabs_read) prefabs_read();
                int q = -1; for (int p = 0; p < (int)g_prefabs.size(); p++) if (g_prefabs[p].name == g_pplace_name || g_prefabs[p].file == g_pplace_name) q = p;
                if (q >= 0) { E.snapshot(); prefab_place(g_prefabs[q], g_pplace_arg[0], g_pplace_arg[1]); E.changed(); }
                fprintf(stderr, "multi: prefab %s placed: %d%c", g_pplace_name.c_str(), q >= 0, 10);
            }
            fprintf(stderr, "multi: %d objects, group", (int)E.trk.objects.size());
            for (int k : g_multi) { const Obj& o = E.trk.objects[k]; fprintf(stderr, " [%d %s %.2f,%.2f,%.2f yaw %.1f]", k, o.type.c_str(), o.x, o.y, o.z, o.yaw); }
            fprintf(stderr, "%c", 10);
            if (!g_save_arg.empty()) { E.update(); save_project(g_save_arg); }
        }
        if (tool != 8 || g_ai_tab != 0 || !hand_line_used(E.trk)) { if (g_rl_drag) rl_up(); g_rl_sel = -1; g_grp.clear(); }   // (the racing line's handles: the AI tool's)
        if (g_rlgiz && (tool != 8 || g_ai_tab != 0 || !giz_pt())) rl_giz_up();   // (the arrows: the racing line's or a split's point)
        if (tool != 8 || g_ai_tab != 1) { if (g_rp_drag) rp_up(); if (g_rpgiz) rp_giz_up(); g_rp_sel = -1; g_rp_add = false; }   // (the respawn points': the AI tool's too)
        else if (g_rp_sel >= (int)E.trk.respawn_points.size()) g_rp_sel = -1;
        if (tool != 8 || g_ai_tab != 0 || race_index(E.trk) >= 0) { g_rl_new = false; g_rl_newp.clear(); }
        if (tool != 8 || g_ai_tab != 0) { g_sp_new = false; g_sp_newp.clear(); if (g_sp_drag) sp_up(); g_sp_sel = -1; }   // (the splits: the AI tool's)
        else if (g_sp_sel >= (int)E.trk.racing_splits.size()) g_sp_sel = -1;
        if (g_spdraw_on && tool == 8 && !E.geo_dirty && gq_items_empty()) {   // (tests) --spdraw: a split drawn through sp_down, then Enter
            g_spdraw_on = false; g_sp_new = !g_spdraw_click; g_sp_newp.clear();
            for (auto& q : g_spdraw_arg) {
                V3 w{q[0], 0, q[1]}; float s0;
                if (route_surface(q[0], q[1], 1000.0f, &s0)) w.y = s0;
                ImVec2 sp; const bool vis = to_screen(w, &sp);
                const bool hit = vis && sp_down(sp.x, sp.y);
                if (g_sp_drag) sp_up();
                fprintf(stderr, "spdraw: %.1f,%.1f %s%s (picked split %d point %d)%c", q[0], q[1], vis ? "" : "off screen ", hit ? g_status.c_str() : "missed", g_sp_sel, g_sp_pt, 10);
            }
            if (g_sp_new) sp_new_done();
            fprintf(stderr, "spdraw: %d splits; %s%c", (int)E.trk.racing_splits.size(), g_status.c_str(), 10);
            for (auto& s : E.trk.racing_splits) { fprintf(stderr, "split %d%%:", s.odds); for (auto& p : s.pts) fprintf(stderr, " (%.1f, %.1f, %.1f)", p.x, p.y, p.z); fprintf(stderr, "%c", 10); }
            if (!g_save_arg.empty()) save_project(g_save_arg);
        }
        else if (g_rl_sel >= (int)E.trk.racing_line.size()) g_rl_sel = -1;
        {   // (tests) --rlmouse: mouse drags given in world units, through the racing line's own handlers (the AI tool)
            static int idle = 0; static float y0 = 0;
            if (!gq_items_empty() || E.geo_dirty || tool != 8) idle = 0; else idle++;   // (the line settled since the last change)
            if (idle >= 3 && !g_rlmouse_arg.empty()) {
                const int STEPS = 6;
                if (g_rlmouse_n < 0) g_rlmouse_n = 0;
                const std::array<float, 4> m = g_rlmouse_arg.front();
                const int n = g_rlmouse_n++;
                if (n == 0) {
                    const int i = rl_near(m[0], m[1]); y0 = i >= 0 ? rl_route()->c[i].y : 0;
                    for (const V3& q : E.trk.racing_line) if (hypotf(q.x - m[0], q.z - m[1]) < 2.0f) y0 = q.y;   // (on a point: its own height)
                }
                const float f = (float)std::min(n, STEPS) / STEPS;
                ImVec2 sp(0, 0);
                const bool vis = to_screen(V3{m[0] + (m[2] - m[0]) * f, y0 + 0.6f, m[1] + (m[3] - m[1]) * f}, &sp);
                bool end = n > STEPS;
                if (n == 0) {
                    const int was = (int)E.trk.racing_line.size();
                    const bool hit = vis && rl_down(sp.x, sp.y);
                    fprintf(stderr, "rlmouse: down at %.1f,%.1f: %s, point %d of %d (%d before)%c", m[0], m[1], hit ? "hit" : "missed", g_rl_sel + 1, (int)E.trk.racing_line.size(), was, 10);
                    end = !hit;
                } else if (n <= STEPS) { if (vis && g_rl_drag) rl_move(sp.x, sp.y); }
                if (end) {
                    if (g_rl_drag) rl_up();
                    if (g_rl_sel >= 0 && g_rl_sel < (int)E.trk.racing_line.size())
                        fprintf(stderr, "rlmouse: up: point %d at %.2f,%.2f; %d undo steps%c", g_rl_sel + 1, E.trk.racing_line[g_rl_sel].x, E.trk.racing_line[g_rl_sel].z, (int)E.undo.size(), 10);
                    g_rlmouse_arg.erase(g_rlmouse_arg.begin()); g_rlmouse_n = -1; idle = 0;
                    if (g_rlmouse_arg.empty()) g_gt_dirty = true;
                }
            }
        }
        {   // (tests) --gmouse: mouse drags given in world units, through the Ground tool's own handlers; then --gundo
            static int idle = 0; static float wx0, wz0, sx0, sy0;
            if (!gq_items_empty() || E.geo_dirty || tool != 0) idle = 0; else idle++;   // (the ground settled since the last change)
            if (idle >= 3 && !g_gmouse_arg.empty()) {
                const int STEPS = 12;
                if (g_gmouse_n < 0) g_gmouse_n = 0;
                const std::array<float, 7> m = g_gmouse_arg.front();
                const int mode = (int)m[0], a = (int)m[1], b = (int)m[2];
                const int n = g_gmouse_n++;
                ImVec2 sp(0, 0);
                auto done = [&]() {
                    if (g_area_drag) area_up();
                    if (g_ts_drag) shape_up();
                    if (g_gb_down) stroke_end();
                    if (g_pth_draw || g_pth_pt >= 0) path_up();
                    if (mode == 6) {
                        fprintf(stderr, "gpath: %d paths, picked %d:", (int)E.trk.ground_paths.size(), g_pth_sel);
                        if (g_pth_sel >= 0 && g_pth_sel < (int)E.trk.ground_paths.size()) for (auto& p : E.trk.ground_paths[g_pth_sel].pts) fprintf(stderr, " %.3f,%.3f", p[0], p[1]);
                        fprintf(stderr, "; %s%c", g_status.c_str(), 10);
                    }
                    fprintf(stderr, "gmouse: %d,%d,%d: %d cells, %d raise, %d level, %d undo steps, shapes:", mode, a, b, (int)E.trk.ground_edits.cells.size(),
                            (int)E.trk.ground_edits.raise.size(), (int)E.trk.ground_edits.level.size(), (int)E.undo.size());
                    for (const TerrainShape& t : E.trk.terrain) fprintf(stderr, " [%s %.3f,%.3f yaw %.1f, %.3f x %.3f, h %.3f]", TERRAIN_KEYS[t.kind], t.x, t.z, t.yaw, t.width, t.length, t.height);
                    fprintf(stderr, " picked %d; %s%c", g_ts_sel, g_status.c_str(), 10);
                    g_gmouse_arg.erase(g_gmouse_arg.begin()); g_gmouse_n = -1; idle = 0;
                    if (g_gmouse_arg.empty() && g_gundo_arg <= 0) g_gt_dirty = true;
                };
                if (n == 0) {
                    wx0 = m[3]; wz0 = m[4];
                    if (mode == 1 || mode == 3) { g_gmode = 1; g_area.shape = mode == 3 ? (int)GA_OUTLINE : std::clamp(a, 0, 1); g_area_act = std::clamp(b, 0, (int)GA_GRID); if (mode == 1) g_area.p.clear(); }
                    else if (mode == 5) { g_gb = std::clamp(a, 0, (int)GB_GRID); g_gmode = g_gb == GB_STITCH || g_gb == GB_UNSTITCH ? 3 : 0; g_frame_dt = 1 / 30.0f; }
                    else if (mode == 6) { g_gmode = 4; if (a == 0) g_pth_sel = -1; else g_pth_sel = a - 1; }   // (Paths: 0 paint one; k drag a point of path k)
                    else g_gmode = 2;
                    if (mode == 2) g_ts_place = a;
                    V3 w{wx0, shape_y(wx0, wz0), wz0};
                    if (mode == 4 && g_ts_sel >= 0 && g_ts_sel < (int)E.trk.terrain.size()) { V3 hp[5]; shape_handles(E.trk.terrain[g_ts_sel], hp); w = hp[std::clamp(a, 0, 4)]; wx0 = w.x; wz0 = w.z; }
                    if (!to_screen(w, &sp)) { fprintf(stderr, "gmouse: off the screen%c", 10); done(); }
                    else {
                        sx0 = sp.x; sy0 = sp.y; io.AddMousePosEvent(sp.x, sp.y);
                        if (mode == 1) area_down(sp.x, sp.y, false);
                        else if (mode == 3) { area_down(sp.x, sp.y, a != 0); done(); }
                        else if (mode == 5) stroke_begin(sp.x, sp.y);
                        else if (mode == 6) path_down(sp.x, sp.y);
                        else shape_down(sp.x, sp.y);
                    }
                } else if (n <= STEPS) {
                    const float t = n / (float)STEPS;
                    bool on = true;
                    if (mode == 4 && a == 4) sp = ImVec2(sx0, sy0 - m[5] * t);     // (the height handle: straight up the screen)
                    else {
                        const float x = wx0 + (m[5] - wx0) * t, z = wz0 + (m[6] - wz0) * t;
                        float y = mode == 1 ? g_area_y : mode == 5 || mode == 6 ? shape_y(x, z) : g_ts_grab[2];
                        if (mode == 1) g_ground.at(x, z, &y);
                        on = to_screen(V3{x, y, z}, &sp);
                    }
                    if (on) {
                        io.AddMousePosEvent(sp.x, sp.y);
                        if (g_area_drag) area_move(sp.x, sp.y);
                        if (g_ts_drag) shape_move(sp.x, sp.y);
                        if (mode == 5 && g_gb_down) { g_frame_dt = 1 / 30.0f; stroke_step(sp.x, sp.y); }
                        if (mode == 6) path_move(sp.x, sp.y);
                    }
                } else done();
            } else if (idle >= 3 && g_gmouse_n < 0 && g_gundo_arg > 0) {
                E.do_undo(); idle = 0;
                fprintf(stderr, "gundo: %d cells, %d raise, %d level, %d shapes, %d undo steps left%c", (int)E.trk.ground_edits.cells.size(), (int)E.trk.ground_edits.raise.size(),
                        (int)E.trk.ground_edits.level.size(), (int)E.trk.terrain.size(), (int)E.undo.size(), 10);
                if (--g_gundo_arg <= 0) g_gt_dirty = true;
            }
        }
        if (g_gstroke_n >= 0 && ((g_ground.on && !g_ground.H.empty()) || g_gb == GB_PLACE || g_gb == GB_REMOVE) && !E.geo_dirty) {   // (tests) the stroke, a step a frame
            const int n = g_gstroke_n++, STEPS = 24;
            const float t = std::min(1.0f, std::max(0, n - 1) / (float)STEPS);
            const float bx = vp_x + g_gstroke[0] + (g_gstroke[2] - g_gstroke[0]) * t, by = vp_y + g_gstroke[1] + (g_gstroke[3] - g_gstroke[1]) * t;
            io.AddMousePosEvent(bx, by);
            g_frame_dt = 1 / 30.0f;
            if (n == 0) stroke_begin(bx, by);
            else if (n <= STEPS + 1 && g_gb_down) stroke_step(bx, by);
            else { if (g_gb_down) stroke_end(); g_gstroke_n = -1; if (!g_save_arg.empty()) save_project(g_save_arg); }
        } else if (g_gb_down && g_gmouse_n < 0) {
            float bx, by; SDL_GetMouseState(&bx, &by);
            {   int ww, wh; SDL_GetWindowSize(win, &ww, &wh); bx *= io.DisplaySize.x / std::max(1, ww); by *= io.DisplaySize.y / std::max(1, wh); }
            stroke_step(bx, by);
        }
        if ((g_area_drag || g_ts_drag) && g_gmouse_n < 0) {   // an area or a terrain shape being dragged
            float bx, by; SDL_GetMouseState(&bx, &by);
            {   int ww, wh; SDL_GetWindowSize(win, &ww, &wh); bx *= io.DisplaySize.x / std::max(1, ww); by *= io.DisplaySize.y / std::max(1, wh); }
            if (tool != 0) { g_area_drag = false; g_area.p.clear(); if (g_ts_drag) shape_up(); }
            else { if (g_area_drag) area_move(bx, by); if (g_ts_drag) shape_move(bx, by); }
        }
        if ((g_pth_draw || g_pth_pt >= 0) && g_gmouse_n < 0) {   // a path being painted, or its point dragged
            float bx, by; SDL_GetMouseState(&bx, &by);
            {   int ww, wh; SDL_GetWindowSize(win, &ww, &wh); bx *= io.DisplaySize.x / std::max(1, ww); by *= io.DisplaySize.y / std::max(1, wh); }
            if (tool != 0 || g_gmode != 4) { g_pth_draw = false; if (g_pth_pt >= 0) path_up(); }
            else path_move(bx, by);
        }
        poll_cache_build(); poll_build(); poll_models(); poll_pieces(); poll_populate();
        if (g_populate_arg && !E.geo_dirty) { g_populate_arg = false; g_save_arg_pop = g_save_arg; start_populate(); }
        E.update();
        if (!g_clicks.empty() && frame_clicks++ >= 3) {        // (tests) one scripted click per frame, in the 3D view
            float cx = g_clicks.front().first, cy = g_clicks.front().second; g_clicks.erase(g_clicks.begin());
            road_click(vp_x + cx, vp_y + cy, false);
            if (g_clicks.empty() && !g_save_arg.empty()) { E.update(); save_project(g_save_arg); }
        }
        if (!g_wclicks.empty() && frame_clicks++ >= 3) {       // (tests) world clicks, one per frame
            if (g_newroad_arg) { g_newroad_arg = false; Road n; n.width = 12; E.trk.roads.push_back(n); E.road = (int)E.trk.roads.size() - 1; E.sel = -1; E.changed(); E.update(); }
            V3 w = g_wclicks.front(); g_wclicks.erase(g_wclicks.begin());
            ImVec2 sp; if (to_screen(w, &sp)) road_click(sp.x, sp.y, false);
            E.update();
            if (g_wclicks.empty() && !g_save_arg.empty()) save_project(g_save_arg);
        }
        if (test_pending && !E.geo_dirty && g_clicks.empty()) { test_pending = false; start_export(g_exe_dir + "test_mods", true); }
        if (g_check_arg && !E.geo_dirty && g_clicks.empty()) { g_check_arg = false; start_check(); }
        static int export_wait = 0;                      // (at most 600 frames for the ground)
        if (!g_export_arg.empty() && !E.geo_dirty && g_clicks.empty() && g_testreport_arg.empty() && !g_build_job.running() && (g_ground_ready || ++export_wait > 600)) { start_export(g_export_arg, false); g_export_arg.clear(); }
        if (!g_wcol_arg.empty() && !E.geo_dirty) {      // (tests)
            if (col_load(g_wcol_arg, E.rev, E.ground_rev, E.path) && !g_wcoldump_arg.empty())
                if (FILE* df = fopen(g_wcoldump_arg.c_str(), "w")) {
                    for (const CcPoly& p : g_col.polys) {
                        fprintf(df, "%.9g %.9g %.9g %u %d", p.n[0], p.n[1], p.n[2], p.mat, p.k);
                        for (int j = 0; j < p.k; j++) fprintf(df, " %.9g %.9g %.9g", p.c[j][0], p.c[j][1], p.c[j][2]);
                        fputc(10, df);
                    }
                    fclose(df);
                }
            g_wcol_arg.clear();
        }
        if (!g_budget_arg.empty() && !E.geo_dirty) { budget_load(g_budget_arg, E.rev, E.ground_rev, E.path); g_budget_arg.clear(); }   // (tests)
        if (!g_testreport_arg.empty() && !E.geo_dirty) { testlap_read(g_testreport_arg, E.rev, E.ground_rev, E.path); g_testreport_arg.clear(); }
        {   // the ground: rebuilt with the net, redrawn when its edits change
            static int built_net = -1, applied = -1; static bool real_was = false; static std::string look_was;
            static unsigned long long built_cells = 0, shaped = ~0ull, own_for = ~0ull, own_hash = 0;
            // (the terrain shapes: their heights are a layer of their own, laid again when one changes; the cells they
            // bring are part of the placed ground)
            const unsigned long long ts = terrain_hash(E.trk.terrain) * 31 + (E.trk.ground_auto ? 1 : 0) + (unsigned long long)(ground_cell_of(E.trk.ground_cell) * 8);
            if (ts != own_for) {
                own_for = ts; own_hash = 0;
                for (auto& c : terrain_own_cells(E.trk)) own_hash = own_hash * 1099511628211ull ^ ((unsigned long long)(unsigned)c.first << 32 | (unsigned)c.second);
            }
            unsigned long long cs = E.trk.ground_edits.cells.size() * 1000003ull + (E.trk.ground_auto ? 7 : 0) + (unsigned long long)(ground_cell_of(E.trk.ground_cell) * 1000);
            for (auto& c : E.trk.ground_edits.cells) cs = cs * 1099511628211ull ^ ((unsigned long long)(unsigned)c.first << 32 | (unsigned)c.second);
            for (auto& c : E.trk.ground_edits.back) cs = cs * 1099511628211ull ^ (0xB5ull + ((unsigned long long)(unsigned)c.first << 32 | (unsigned)c.second));   // (backdrop cells)
            for (auto& c : E.trk.ground_edits.join) cs = cs * 1099511628211ull ^ (0x10Bull + ((unsigned long long)(unsigned)c.first << 32 | (unsigned)c.second));   // (joined cells)
            for (auto& c : E.trk.ground_edits.free) cs = cs * 1099511628211ull ^ (0xF4EEull + ((unsigned long long)(unsigned)c.first << 32 | (unsigned)c.second));   // (unstitched cells)
            cs = (cs * 1099511628211ull ^ own_hash) + (route_free(E.trk) ? 0x9E3779B97F4A7C15ull : 0ull) + (E.trk.ground_road_level ? 0x51ull : 0ull) + (E.trk.ground_sided ? 0x5100ull : 0ull) + (E.trk.ground_border ? 0x5B0000ull : 0ull);
            if (!E.geo_dirty && built_net == E.net_rev && built_cells == cs && shaped != ts) { g_ground.shape(E.trk); shaped = ts; applied = -1; }
            if (!E.geo_dirty && (built_net != E.net_rev || built_cells != cs)) {
                g_ground.build(E.trk, E.net); built_net = E.net_rev; built_cells = cs; shaped = ts; applied = -1;
                g_edge_out.clear();
                g_edge_segs = !E.trk.ground_auto ? placed_edge(E.trk, E.net, &g_edge_out, E.trk.edge_style == 3, &g_ground) : E.trk.edge_style == 3 ? std::vector<std::array<V3, 2>>{} : play_edge(E.net, E.trk.play_margin, &g_edge_out);
            }
            if (g_ghard_arg >= 0) { g_gb_hard = std::clamp(g_ghard_arg, 0.0f, 1.0f); g_ghard_arg = -1; }
            if (!g_gbrush_arg.empty() && built_net == E.net_rev && built_cells == cs && shaped == ts && gq_empty() && !g_gt_dirty) {     // (tests) brush strokes in world units, then --save
                if (!g_gtex_arg.empty()) g_gb_tex = g_gtex_arg;
                ground_tidy_prep(E.trk);
                for (auto& s : g_gbrush_arg) {
                    float y = 0; g_ground.at(s[1], s[2], &y);
                    const int pk = (int)s[0] == GB_PAINT ? E.trk.ground_edits.tex_index(g_gb_tex) : (int)s[0] == GB_SURFACE ? (g_galt_arg ? -1 : g_gb_surf)
                                 : (int)s[0] == GB_GRID || (int)s[0] == GB_PLACE ? (ground_size_prep(), ground_size_k())
                                 : (int)s[0] == GB_SCENERY ? (g_galt_arg ? 0 : 1) : -1;
                    for (int k = 0; k < (int)s[4]; k++) {
                        if ((int)s[0] == GB_STITCH || (int)s[0] == GB_UNSTITCH) { ground_stitch_brush(E.net, E.trk.ground_edits, s[1], s[2], s[3], (int)s[0] == GB_STITCH); continue; }
                        ground_brush(g_ground, E.trk.ground_edits, (int)s[0], s[1], s[2], s[3], g_gb_speed, 1 / 30.0f, y, pk, g_gb_hard, g_gb_bump);
                        if ((int)s[0] == GB_PLACE && GROUND_JOIN) ground_join_brush(E.net, E.trk.ground_edits, s[1], s[2], s[3]);
                        g_ground.apply(E.trk.ground_edits);
                    }
                }
                g_gbrush_arg.clear(); E.ground_rev++; E.dirty = true;
                if (!g_save_arg.empty()) save_project(g_save_arg);
            }
            const std::string lk = E.trk.ground_look + "|" + E.trk.look;
            if (!g_grule_arg.empty() && !E.geo_dirty) {      // (tests) --grule
                for (const std::string& c : split(g_grule_arg, ';')) {
                    const std::vector<std::string> f = split(c, ',');
                    if (f.size() < 3) continue;
                    GroundRule r; r.tex = f[0]; r.when = f[1] == "higher" ? 1 : f[1] == "lower" ? 2 : 0; r.value = (float)atof(f[2].c_str());
                    E.trk.ground_rules.push_back(r);
                }
                g_grule_arg.clear(); E.ground_rev++; E.dirty = true;
            }
            if (g_gsoft_arg) { g_gsoft_arg = false; E.trk.ground_soft = true; E.ground_rev++; E.dirty = true; }
            if (!g_ggrid_arg.empty()) {
                for (float to : g_ggrid_arg) {
                    const float cur = ground_cell_of(E.trk.ground_cell);
                    ground_regrid_keep(E.trk.ground_edits, cur, to); E.trk.ground_cell = to;
                    fprintf(stderr, "ggrid: %g -> %g: %d cells, %d raised, %d levelled, %d painted%c", cur, to, (int)E.trk.ground_edits.cells.size(),
                            (int)E.trk.ground_edits.raise.size(), (int)E.trk.ground_edits.level.size(), (int)E.trk.ground_edits.paint.size(), 10);
                }
                g_ggrid_arg.clear(); E.changed(); E.ground_rev++; E.dirty = true;
                if (!g_save_arg.empty()) save_project(g_save_arg);
            }
            if (g_gsmooth_arg) { g_gsmooth_arg = false; E.trk.ground_smooth = true; E.ground_rev++; E.dirty = true; }
            static int gtool_was = 0; static int g_ground_built = 0;
            g_ground_tool_open = tool == 0;
            g_surf_view = tool == 0 && ((g_gmode == 0 && g_gb == GB_SURFACE) || (g_gmode == 1 && g_area_act == GA_SURFACE));
            g_grid_view = tool == 0 && ((g_gmode == 0 && g_gb == GB_GRID) || (g_gmode == 1 && g_area_act == GA_GRID));
            {   static int surf_key = 0; const int k = (g_surf_view ? 1 : 0) + (g_scenery_view ? 2 : 0) + (g_grid_view ? 4 : 0);   // (the views: built again when they change)
                const int sk = (int)(ground_default_mat() * 7 + E.trk.ground_edits.surf.size());
                if (k != (gtool_was & 7) || (g_surf_view && sk != surf_key)) { surf_key = sk; applied = -1; }
                gtool_was = k; }
            {   static int floor_seen = 0;                  // (objects' floors changed: the racing line drawn by hand seated again)
                if (floor_seen != g_floor_rev && built_net == E.net_rev && applied == E.ground_rev) {
                    floor_seen = g_floor_rev;
                    if (seat_route()) { g_route_rev++; E.issues = check_track(E.trk, E.net); }
                }
            }
            if (built_net == E.net_rev && (applied != E.ground_rev || real_was != g_real || look_was != lk)) {
                g_ground.apply(E.trk.ground_edits); applied = E.ground_rev; real_was = g_real; look_was = lk;
                if (seat_route()) { g_route_rev++; E.issues = check_track(E.trk, E.net); }   // (the race line follows the ground)
                const bool tdump = !g_tdump_arg.empty() && g_gbrush_arg.empty() && gq_empty();
                std::string tdump_text;
                std::vector<MVtx> pl; std::map<std::string, std::vector<MVtx>> tx; TexList fr; ground_geometry(pl, tx, fr, tdump ? &tdump_text : nullptr);
                {   TexList pa; path_geometry(pa, tdump ? &tdump_text : nullptr); g_paths_batch.upload(pa); }   // (the painted paths)
                if (E.trk.edge_style == 1 || E.trk.edge_style == 2) {   // the visible edge: the look's wall, or rocks
                    const Theme* lt = theme_of(E.trk.look.empty() ? "suburbs" : E.trk.look);
                    const std::string et = E.trk.edge_style == 1 ? (lt ? lt->look[2] : "") : (lt && !lt->rock.empty() ? lt->rock : std::string(EDGE_ROCK_TEX));
                    const float su = E.trk.edge_style == 1 && lt ? lt->uv[2][0] : 1, sv = E.trk.edge_style == 1 && lt ? lt->uv[2][1] : 1;
                    const std::string png = g_real ? look_png(et) : "";
                    const uint32_t base = !png.empty() ? 0xD0D0D0FFu : E.trk.edge_style == 1 ? 0xA8503CFFu : 0x8A8580FFu;
                    for (const EdgeQuad& q : edge_geometry(E.trk.edge_style, g_edge_segs, g_edge_out, g_ground)) {
                        const float ux = q.p[1].x - q.p[0].x, uy = q.p[1].y - q.p[0].y, uz = q.p[1].z - q.p[0].z, vx = q.p[3].x - q.p[0].x, vy = q.p[3].y - q.p[0].y, vz = q.p[3].z - q.p[0].z;
                        const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, nl = std::sqrt(nx * nx + ny * ny + nz * nz) + 1e-6f;
                        const float sh = 0.5f + 0.5f * std::fabs((nx * 0.36f + ny * 0.86f + nz * 0.36f) / nl);
                        MVtx m[4];
                        for (int k = 0; k < 4; k++)
                            m[k] = MVtx{{q.p[k].x, q.p[k].y, q.p[k].z}, {q.uv[k][0] * su, q.uv[k][1] * sv},
                                        {(uint8_t)(((base >> 24) & 255) * sh), (uint8_t)(((base >> 16) & 255) * sh), (uint8_t)(((base >> 8) & 255) * sh), 255}};
                        std::vector<MVtx>& v = png.empty() ? pl : tx[png];
                        v.push_back(m[0]); v.push_back(m[1]); v.push_back(m[2]); v.push_back(m[0]); v.push_back(m[2]); v.push_back(m[3]);
                    }
                }
                ground_tris.upload(pl); g_ground_batch.upload(tx); g_fringe_batch.upload(fr);
                if (g_col.tint == 4) g_col.dirty = true;     // (the Collision tint tests the ground as drawn)
                {   std::vector<MVtx> fw; fill_geometry(fw, tdump ? &tdump_text : nullptr); fill_tris.upload(fw); }
                if (tdump) {
                    for (const Issue& is : E.issues) tdump_text += "I " + std::to_string(is.level) + " " + is.kind + " | " + is.place + "\n";
                    if (g_ground.placed && !g_ground.has.empty())   // (placed ground's corners: "G i j under joined made cap shown")
                        for (int a = 0; a <= g_ground.nx; a++) for (int b = 0; b <= g_ground.nz; b++) {
                            const int v = g_ground.vi(a, b);
                            if (!g_ground.has[v]) continue;
                            V3 jq; const int js = ground_join_at(E.net, (g_ground.i0 + a) * GROUND_CELL, (g_ground.j0 + b) * GROUND_CELL, &jq);
                            char ln[160]; snprintf(ln, sizeof ln, "G %d %d %d %d %.3f %.3f %.3f\n", g_ground.i0 + a, g_ground.j0 + b, (int)g_ground.under[v] + 10 * js,
                                                   !g_ground.jm.empty() && g_ground.jm[v] ? 1 : 0, g_ground.B[v], std::min(g_ground.cap[v], 9999.0f), g_ground.H[v]);
                            tdump_text += ln;
                        }
                    if (!g_ground.jm.empty())                    // (joined corners: "J i j x y z" as drawn)
                        for (int a = 0; a <= g_ground.nx; a++) for (int b = 0; b <= g_ground.nz; b++)
                            if (g_ground.jm[g_ground.vi(a, b)]) { const V3 p = g_ground.vpos(a, b); char ln[120]; snprintf(ln, sizeof ln, "J %d %d %.3f %.3f %.3f\n", g_ground.i0 + a, g_ground.j0 + b, p.x, p.y, p.z); tdump_text += ln; }
                    write_text(g_tdump_arg, tdump_text); g_tdump_arg.clear();
                }
                if (!g_gdump_arg.empty() && g_gbrush_arg.empty() && gq_empty()) {
                    std::string o;
                    for (int a = 0; a <= g_ground.nx; a++) for (int b = 0; b <= g_ground.nz; b++) {
                        const int v = g_ground.vi(a, b); char ln[160];     // (x z shown; then edited, cap, under, joined, free)
                        snprintf(ln, sizeof ln, "%.1f %.1f %.3f %.3f %.3f %d %d %d\n", g_ground.x0 + a * GROUND_CELL, g_ground.z0 + b * GROUND_CELL, g_ground.H[v],
                                 g_ground.edited(a, b, E.trk.ground_edits), std::min(9999.0f, g_ground.cap[v]), (int)g_ground.under[v],
                                 g_ground.jm.empty() ? 0 : (int)g_ground.jm[v], g_ground.jfree.empty() ? 0 : (int)g_ground.jfree[v]); o += ln; }
                    write_text(g_gdump_arg, o); g_gdump_arg.clear();
                }
                if (!g_rdump_arg.empty() && g_gbrush_arg.empty() && gq_empty()) {
                    std::string o;
                    for (const RoadN& A : E.net.R) if (A.hidden) for (int i = 0; i < A.n; i++) { char ln[96]; snprintf(ln, sizeof ln, "%.4f %.4f %.4f\n", A.c[i].x, A.c[i].y, A.c[i].z); o += ln; }
                    write_text(g_rdump_arg, o); g_rdump_arg.clear();
                }
                std::vector<LVtx> l;
                if (E.trk.edge_style == 0 || E.trk.edge_style == 3) for (auto& sg : g_edge_segs) {   // the edge (an invisible wall; with no edge: where backdrop lies beyond): dashed, on the ground
                    V3 a = sg[0], b = sg[1]; float y;
                    if (g_ground.at(a.x, a.z, &y)) a.y = y; if (g_ground.at(b.x, b.z, &y)) b.y = y;
                    line(l, a.x, a.y + 0.6f, a.z, (a.x + b.x) / 2, (a.y + b.y) / 2 + 0.6f, (a.z + b.z) / 2, 0xF0C040FFu);
                    line(l, a.x, a.y + 3.0f, a.z, a.x, a.y + 0.6f, a.z, 0xF0C04080u);
                }
                edge_lines.upload(l);
                g_ground_built++;
            }
            {   // the ground's polygons as lines (the Ground tool's "Show the ground's polygons"), made again with the ground
                static int wire_at = -1;
                if (!g_ground_wire) { wire_at = -1; ground_wire.n = 0; }
                else if (wire_at != g_ground_built) {
                    wire_at = g_ground_built; std::vector<LVtx> l; const Ground& GR = g_ground;
                    if (GR.on && !GR.H.empty())
                        for (int a = 0; a < GR.nx; a++) for (int b = 0; b < GR.nz; b++) {
                            if (!GR.cell_shown(a, b) || GR.cell_mb(a, b) < 0) continue;
                            V3 q[4];
                            if (const int k = GR.cell_mb(a, b); k > 0) GR.block_quad(a, b, k, q);   // (a ground group's block: one quad)
                            else GR.cell_quad(a, b, q);
                            const bool d13 = !GR.jm.empty() && !GR.cell_mb(a, b) && quad_split13(q);
                            for (auto& p : q) p.y += 0.05f;
                            const uint32_t c = 0xE8F4FFC0u;
                            for (int k = 0; k < 4; k++) { const V3& p0 = q[k]; const V3& p1 = q[(k + 1) & 3]; line(l, p0.x, p0.y, p0.z, p1.x, p1.y, p1.z, c); }
                            if (d13) line(l, q[1].x, q[1].y, q[1].z, q[3].x, q[3].y, q[3].z, 0xE8F4FF80u);
                            else line(l, q[0].x, q[0].y, q[0].z, q[2].x, q[2].y, q[2].z, 0xE8F4FF80u);
                        }
                    ground_wire.upload(l);
                    if (!g_shot.empty()) fprintf(stderr, "ground wire: %d lines%c", (int)l.size() / 2, 10);
                }
            }
            {   // (tests) --gshape / --gfollow / --garea / --gpath / --gramp: one a frame, each on the ground as the one before left it; then --save
                const bool ok = !E.geo_dirty && built_net == E.net_rev && built_cells == cs && shaped == ts && applied == E.ground_rev;
                const std::vector<TerrainEval> she = terrain_evals(E.trk.terrain);
                if (!g_gtex_arg.empty() && !gq_empty()) g_gb_tex = g_gtex_arg;
                const int ppk = g_path_paint && !g_gb_tex.empty() ? 1 : 0;
                if (ok && !g_gshape_arg.empty()) { for (auto& t : g_gshape_arg) E.trk.terrain.push_back(t); g_gshape_arg.clear(); E.changed(); g_gt_dirty = true; }
                else if (ok && g_gfollow_arg >= 0) { set_route_follow(g_gfollow_arg != 0); g_gfollow_arg = -1; g_gt_dirty = true; }
                else if (ok && !E.trk.route_on_ground && !E.trk.ground_auto && race_on_ground() && g_ground.on && !g_ground.B.empty()) {
                    // (route_follow_now: a project from before 2026-12-08 whose racing line still shaped the ground - the
                    //  user: "Racing line can bend geometry around it. Remove that." - turned over once, the ground kept
                    //  as it was (ground_keep_shape); from now on the line follows the ground and shapes nothing)
                    set_route_follow(true); g_gt_dirty = true;
                    g_status = "The racing line no longer shapes the ground (the ground is kept as it was).";
                }
                else if (ok && g_glevel_arg >= 0) { set_road_level(g_glevel_arg != 0); g_glevel_arg = -1; g_gt_dirty = true; }
                else if (ok && g_gsides_arg[0] >= 0) {
                    if (g_gsides_arg[0] < (int)E.trk.roads.size()) { Road& R = E.trk.roads[g_gsides_arg[0]]; const bool w = g_gsides_arg[1] != 0; E.snapshot(); ground_kept([&] { R.open = !w; R.trail = false; }); }
                    fprintf(stderr, "gsides: road %d walls %d%c", g_gsides_arg[0], g_gsides_arg[1], 10);
                    g_gsides_arg[0] = -1; g_gt_dirty = true;
                }
                else if (ok && !g_garea_arg.empty()) {
                    const std::vector<float> f = g_garea_arg.front(); g_garea_arg.erase(g_garea_arg.begin());
                    GroundArea A; A.shape = std::clamp((int)f[0], 0, 2);
                    for (size_t q = 3; q + 1 < f.size(); q += 2) A.p.push_back({f[q], f[q + 1]});
                    const int act = std::clamp((int)f[1], 0, (int)GA_GRID);
                    const int pk = act == GA_PAINT && !g_gb_tex.empty() ? E.trk.ground_edits.tex_index(g_gb_tex) : act == GA_SURFACE ? (g_galt_arg ? -1 : g_gb_surf)
                                 : act == GA_GRID || act == GA_PLACE ? (ground_size_prep(), ground_size_k())
                                 : act == GA_SCENERY ? (g_galt_arg ? 0 : 1) : -1;
                    ground_tidy_prep(E.trk);
                    int n = ground_area(g_ground, E.trk.ground_edits, A, act, f[2], pk);
                    if (act == GA_PLACE && GROUND_JOIN) n += ground_join_area(E.net, E.trk.ground_edits, A);
                    if (act == GA_PLACE || act == GA_REMOVE || act == GA_GRID) ground_size_fit();
                    fprintf(stderr, "garea: shape %d action %d: %d changed%c", A.shape, act, n, 10);
                    E.changed(); E.ground_rev++; g_gt_dirty = true;
                }
                else if (ok && !g_gpath_arg.empty()) {
                    const std::vector<float> f = g_gpath_arg.front(); g_gpath_arg.erase(g_gpath_arg.begin());
                    const int pk = ppk ? E.trk.ground_edits.tex_index(g_gb_tex) : -1;
                    PathStroke S; S.begin(E.trk.ground_edits); int n = 0;
                    for (size_t q = 1; q + 3 < f.size(); q += 2) {
                        const float len = hypotf(f[q + 2] - f[q], f[q + 3] - f[q + 1]); const int st = std::max(1, (int)(len / 3.0f));
                        for (int k = (q == 1 ? 0 : 1); k <= st; k++)
                            n += ground_path(g_ground, E.trk.ground_edits, S, she, f[q] + (f[q + 2] - f[q]) * k / st, f[q + 1] + (f[q + 3] - f[q + 1]) * k / st, f[0], g_gb_hard, g_path_lay && !E.trk.ground_auto, pk);
                    }
                    fprintf(stderr, "gpath: radius %.0f: %d steps changed the ground%c", f[0], n, 10);
                    E.changed(); E.ground_rev++; g_gt_dirty = true;
                }
                else if (ok && !g_gramp_arg.empty()) {
                    const std::array<float, 5> f = g_gramp_arg.front(); g_gramp_arg.erase(g_gramp_arg.begin());
                    const int pk = ppk ? E.trk.ground_edits.tex_index(g_gb_tex) : -1;
                    const bool ch = ground_ramp(g_ground, E.trk.ground_edits, she, f[1], f[2], f[3], f[4], f[0], g_gb_hard, g_path_lay && !E.trk.ground_auto, pk);
                    fprintf(stderr, "gramp: radius %.0f: changed %d%c", f[0], (int)ch, 10);
                    E.changed(); E.ground_rev++; g_gt_dirty = true;
                }
                else if (ok && !g_rline_arg.empty()) {       // (tests) --rline: the racing line drawn by hand, the AI tool's actions
                    const std::string c = g_rline_arg.front(); g_rline_arg.erase(g_rline_arg.begin());
                    std::vector<V3>& Pn = E.trk.racing_line; float a = 0, b = 0; int k = -1;
                    std::vector<RespPt>& RP = E.trk.respawn_points; char kd = 0; int on = 0;
                    g_ai_tab = g_ai_tab_want = c.compare(0, 2, "rp") == 0 ? 1 : 0;   // (its tab: Respawn / AI)
                    if (c.compare(0, 2, "rp") == 0) {        // (own respawn points: rpgen,gap; rpadd,x,z; rpy,k,v; rpturn,k,deg; rpdel,k; rpclear; rpon,r|g|o,0|1)
                        if (sscanf(c.c_str(), "rpgen,%f", &a) == 1) { g_rp_gap = a; rp_generate(); }
                        else if (sscanf(c.c_str(), "rpadd,%f,%f", &a, &b) == 2) { float y = 0; route_surface(a, b, 1000, &y); E.snapshot(); RP.push_back(RespPt{a, y, b, rp_yaw_at(a, b)}); k = g_rp_sel = (int)RP.size() - 1; E.changed(); }
                        else if (sscanf(c.c_str(), "rpy,%d,%f", &k, &a) == 2 && k >= 0 && k < (int)RP.size()) { E.snapshot(); RP[k].y = a; E.changed(); }
                        else if (sscanf(c.c_str(), "rpturn,%d,%f", &k, &a) == 2 && k >= 0 && k < (int)RP.size()) { E.snapshot(); RP[k].yaw = wrap180(a); E.changed(); }
                        else if (sscanf(c.c_str(), "rpdel,%d", &k) == 1) { g_rp_sel = k; rp_delete(); }
                        else if (c == "rpclear") { E.snapshot(); RP.clear(); E.changed(); }
                        else if (sscanf(c.c_str(), "rpon,%c,%d", &kd, &on) == 2) { E.snapshot(); (kd == 'r' ? E.trk.resp_road : kd == 'g' ? E.trk.resp_ground : E.trk.resp_obj) = on != 0; E.changed(); g_col.dirty = true; }
                        fprintf(stderr, "rpoint: %s: %d points%s, road %d ground %d objects %d; %s%c", c.c_str(), (int)RP.size(),
                                RP.empty() ? "" : (" (first " + std::to_string((int)lroundf(RP[0].x)) + "," + std::to_string((int)lroundf(RP[0].y)) + "," + std::to_string((int)lroundf(RP[0].z)) + " yaw " + std::to_string((int)lroundf(RP[0].yaw)) + ")").c_str(),
                                (int)E.trk.resp_road, (int)E.trk.resp_ground, (int)E.trk.resp_obj, g_status.c_str(), 10);
                    }
                    else if (c == "hand") rl_start();
                    else if (c == "auto") rl_auto();
                    else if (c == "rev") rl_reverse();
                    else if (c == "undo") E.do_undo();
                    else if (sscanf(c.c_str(), "add,%f,%f", &a, &b) == 2) { E.snapshot(); k = rl_insert(V3{a, 0, b}); E.changed(); }
                    else if (sscanf(c.c_str(), "move,%d,%f,%f", &k, &a, &b) == 3 && k >= 0 && k < (int)Pn.size()) { E.snapshot(); Pn[k].x = a; Pn[k].z = b; E.changed(); }
                    else if (sscanf(c.c_str(), "del,%d", &k) == 1) { g_rl_sel = k; rl_delete(); }
                    else if (sscanf(c.c_str(), "pick,%d", &k) == 1) { g_rl_sel = k; g_grp.clear(); }
                    else if (int ss, sk; sscanf(c.c_str(), "sctrl,%d,%d", &ss, &sk) == 2 && ss >= 0 && ss < (int)E.trk.racing_splits.size() && sk >= 0 && sk < (int)E.trk.racing_splits[ss].pts.size()) {
                        const V3 p = E.trk.racing_splits[ss].pts[sk]; ImVec2 sp;   // (a Ctrl+click on split ss's point sk, through sp_down)
                        if (to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) { g_rl_ctrl_test = true; if (!sp_down(sp.x, sp.y)) rl_down(sp.x, sp.y); g_rl_ctrl_test = false; }
                        fprintf(stderr, "rline: sctrl %d %d: group", ss, sk); for (const GPt& q : g_grp) fprintf(stderr, " %d:%d", q.s, q.k); fprintf(stderr, "%c", 10);
                    }
                    else if (sscanf(c.c_str(), "ctrl,%d", &k) == 1 && k >= 0 && k < (int)Pn.size()) {   // (through rl_down with Ctrl, at the point)
                        const V3 p = rl_show(k); ImVec2 sp;
                        if (to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) { g_rl_ctrl_test = true; rl_down(sp.x, sp.y); g_rl_ctrl_test = false; }
                        fprintf(stderr, "rline: ctrl %d: picked %d, group", k, g_rl_sel); for (const GPt& q : g_grp) fprintf(stderr, " %d:%d", q.s, q.k); fprintf(stderr, "%c", 10);
                    }
                    else if (sscanf(c.c_str(), "gy,%f", &a) == 1) { E.snapshot(); rl_group_y(a); }
                    else if (sscanf(c.c_str(), "gloose,%f", &a) == 1) { E.snapshot(); rl_group_loose(a); }
                    else if (float bx0, bz0, bx1, bz1; sscanf(c.c_str(), "box,%f,%f,%f,%f", &bx0, &bz0, &bx1, &bz1) == 4) {
                        ImVec2 s0, s1; float y0 = Pn.empty() ? 0.0f : Pn[0].y;
                        if (to_screen(V3{bx0, y0, bz0}, &s0) && to_screen(V3{bx1, y0, bz1}, &s1)) { g_box0[0] = s0.x; g_box0[1] = s0.y; g_box1[0] = s1.x; g_box1[1] = s1.y; box_end(); }
                        fprintf(stderr, "rline: box: picked %d, group", g_rl_sel); for (const GPt& q : g_grp) fprintf(stderr, " %d:%d", q.s, q.k); fprintf(stderr, "%c", 10);
                    }
                    else if (sscanf(c.c_str(), "y,%d,%f", &k, &a) == 2 && k >= 0 && k < (int)Pn.size()) { E.snapshot(); Pn[k].y = a; E.changed(); }
                    else if (sscanf(c.c_str(), "pen,%f,%f", &a, &b) == 2 && !Pn.empty()) {   // (the Pen: after the picked point, on the surface there)
                        const int after = g_rl_sel >= 0 && g_rl_sel < (int)Pn.size() ? g_rl_sel : (int)Pn.size() - 1;
                        float y = Pn[after].y; route_surface(a, b, y, &y);
                        E.snapshot(); Pn.insert(Pn.begin() + after + 1, V3{a, y, b}); k = g_rl_sel = after + 1; E.changed();
                    }
                    else if (sscanf(c.c_str(), "new,%f,%f", &a, &b) == 2) {   // (Draw a new racing line: a point on the surface there)
                        g_rl_new = true; float y = g_rl_newp.empty() ? 0.0f : g_rl_newp.back().y; float t;
                        if (route_surface(a, b, y, &t)) y = t; else if (g_ground.mesh_at(a, b, &t)) y = t;
                        g_rl_newp.push_back(V3{a, y, b}); k = (int)g_rl_newp.size();
                    }
                    else if (c == "close") rl_new_close();
                    else if (int lk; sscanf(c.c_str(), "loose,%d,%f", &lk, &a) == 2) {   // (a point's looseness; -1: every point)
                        E.trk.racing_loose.resize(Pn.size(), 0.0f);
                        for (int q = 0; q < (int)Pn.size(); q++) if (lk < 0 || q == lk) E.trk.racing_loose[q] = std::clamp(a, 0.0f, 40.0f);
                        k = lk; E.changed();
                    }
                    fprintf(stderr, "rline: %s: %d points, at %d; %s%c", c.c_str(), (int)Pn.size(), k, g_status.c_str(), 10);
                    g_gt_dirty = true;
                }
                else if (ok && g_gt_dirty && gq_empty()) { g_gt_dirty = false; if (!g_save_arg.empty() && g_gbrush_arg.empty()) save_project(g_save_arg); }   // (--gbrush comes next, and saves)
                if (ok && !g_gt_dirty) g_ground_ready = true;   // (the ground built and the one-time racing-line turn-over looked at: --export may start)
            }
        }
        if (E.geo_dirty == false) {
            static std::string last_geo;
            std::string key = track_to_json(E.trk, false);
            for (auto& kv : g_models) key += kv.second.loaded ? "L" : kv.second.failed ? "F" : "-";   // (a model read: its footprint)
            for (auto& kv : g_piece_tpl) key += kv.second.loaded ? "P" : "-";                         // (a piece's model made)
            key += g_real ? "R" : "-";
            key += "pv" + std::to_string(E.mv_preview) + "/" + std::to_string(E.obj);   // (a mover's preview)
            g_ai_view = tool == 8;
            key += g_ai_view ? (g_ai_curv ? "A1" : "A0") : "-";
            key += "rt" + std::to_string(g_route_rev);       // (the race line moved onto the ground)
            if (key != last_geo) {
                if (g_col.tint == 4) g_col.dirty = true;     // (the Collision tint tests the roads and objects as drawn)
                last_geo = key; std::vector<MVtx> t; std::vector<LVtx> l; const Uint64 t2 = SDL_GetTicksNS(); road_geometry(t, l); g_obj_tris_dirty = true; if (getenv("SNC_EDPROF")) fprintf(stderr, "prof geometry %.1f ms\n", (SDL_GetTicksNS() - t2) / 1e6); road_tris.upload(t); road_lines.upload(l); zone_tris.upload(g_ztris);
                std::map<std::string, std::vector<MVtx>> hb;
                if (g_real && g_view.scenery) for (auto& o : E.trk.objects) if (o.type == "house" && !layer_hidden(o)) house_faces(o, hb);
                g_houses.upload(hb);
                std::map<std::string, std::vector<MVtx>> pb;
                if (g_view.pieces) for (auto& o : E.trk.objects) if (const PieceTpl* T = piece_tpl(o); T && !layer_hidden(o)) piece_faces(o, *T, pb);
                for (auto& [png, vs] : g_plain_tex) { auto& d = pb[png]; d.insert(d.end(), vs.begin(), vs.end()); }   // (plain ones, retextured)
                g_pieces.upload(pb);
                std::map<std::string, std::vector<MVtx>> sb;
                if (g_view.pieces) for (auto& o : E.trk.objects) if (o.type == "shape" && !layer_hidden(o)) shape_faces(o, sb);
                g_shapes.upload(sb);
                g_roads_batch.upload(g_road_tex);
            }
        }
        {   char title[256]; snprintf(title, sizeof title, "SnC Track Editor - %s%s", E.trk.name.c_str(), E.dirty ? " *" : "");
            static std::string lt; if (lt != title) { lt = title; SDL_SetWindowTitle(win, title); } }

        // ---- UI
        ImGui_ImplOpenGL3_NewFrame(); ImGui_ImplSDL3_NewFrame();
        if (g_drag_on) {                                 // (tests) --drag: move, press, 8 moves, release; one step a frame
            int f = ++g_drag_frame - 5;
            if (f == 0) io.AddMousePosEvent(g_drag[0], g_drag[1]);
            if (f == 2) io.AddMouseButtonEvent(0, true);
            if (f >= 3 && f <= 10) { float t = (f - 2) / 8.0f; io.AddMousePosEvent(g_drag[0] + (g_drag[2] - g_drag[0]) * t, g_drag[1] + (g_drag[3] - g_drag[1]) * t); }
            if (f == 12) { io.AddMouseButtonEvent(0, false); g_drag_on = false; }
        }
        ImGui::NewFrame();
        const ImVec2 W = io.DisplaySize;
        LEFT = std::clamp(g_left_w, 240.0f, std::max(240.0f, W.x * 0.45f));
        const float right_max = std::max(300.0f, W.x - LEFT - 240);
        RIGHT = std::min(std::max(g_right_w, 300.0f), right_max);
        vp_x = LEFT; vp_y = TOP; vp_w = std::max(1.0f, W.x - LEFT - RIGHT); vp_h = std::max(1.0f, W.y - TOP - BOT);
        if (g_panels_hidden) { vp_x = 0; vp_w = W.x; }      // (F11: the panels are drawn off the screen)
        auto right_edge = [&](float y0) {                   // (in a right-column window: its left edge drags the width, kept in editor.ini)
            const float w = ImGui::GetWindowWidth();
            if (std::fabs(w - RIGHT) > 0.5f) g_right_w = w;
            static float saved_w = g_right_w;
            if (!ImGui::IsMouseDown(0) && std::fabs(saved_w - g_right_w) > 0.5f) { saved_w = g_right_w; settings_save(); }
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const ImVec2 wp = ImGui::GetWindowPos(); const float y1 = y0 + ImGui::GetWindowHeight();
            const bool near_edge = std::fabs(io.MousePos.x - wp.x) < 5 && io.MousePos.y > y0 && io.MousePos.y < y1;
            fg->AddRectFilled(ImVec2(wp.x, y0 + 4), ImVec2(wp.x + 2, y1 - 4), near_edge ? IM_COL32(110, 160, 230, 255) : IM_COL32(70, 80, 100, 255));
        };
        g_picked_shown = false;
        if (g_part_obj != E.obj) { g_part_pick = false; g_part_obj = E.obj; }   // (the Parts list's click mode: for the picked piece)
        g_part_hi = -1; g_cside_hi = g_cside_arg;            // (tests: --cside k shows Collision sides entry k)
        g_rt_hi_obj = g_rt_hi_haz = g_rt_hi_from = -1;       // (set again by a hovered trigger drop-down entry)
        const ImGuiWindowFlags FIX = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar;
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(W.x, TOP));
        ImGui::Begin("toolbar", nullptr, FIX);
        if (ImGui::Button("File", ImVec2(70, 40))) ImGui::OpenPopup("file");
        if (ImGui::BeginPopup("file")) {
            if (ImGui::MenuItem("New track")) { if (E.dirty) confirm_new = true; else E.new_track(); }
            if (ImGui::MenuItem("Open...")) SDL_ShowOpenFileDialog(on_open, nullptr, win, PROJECT_FILTER, 1, (g_exe_dir + "projects").c_str(), false);
            if (ImGui::MenuItem("Save", "Ctrl+S")) { if (E.path.empty()) SDL_ShowSaveFileDialog(on_save, nullptr, win, PROJECT_FILTER, 1, (g_exe_dir + "projects").c_str()); else save_project(E.path); }
            if (ImGui::MenuItem("Save as...")) SDL_ShowSaveFileDialog(on_save, nullptr, win, PROJECT_FILTER, 1, (g_exe_dir + "projects").c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Export track...", nullptr, false, !E.has_errors() && !g_build_job.running()))
                SDL_ShowOpenFolderDialog(on_export, nullptr, win, dir_exists(g_port + "/mods") ? (g_port + "/mods").c_str() : nullptr, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Game assets...", nullptr, g_assets_open)) g_assets_open = !g_assets_open;   // (off the right panel: user 2026-12-08)
            ImGui::EndPopup();
        }
        ImGui::SameLine(); ImGui::BeginDisabled(E.undo.empty()); if (ImGui::Button("Undo", ImVec2(60, 40))) E.do_undo(); ImGui::EndDisabled();
        ImGui::SameLine(); ImGui::BeginDisabled(E.redo.empty()); if (ImGui::Button("Redo", ImVec2(60, 40))) E.do_redo(); ImGui::EndDisabled();
        ImGui::SameLine(0, 2); ImGui::BeginDisabled(E.undo.empty() && E.redo.empty());
        if (ImGui::Button("v##hist", ImVec2(22, 40)) || g_ux_open == 2) { ImGui::OpenPopup("##history"); g_ux_open = 0; }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("History: what each step changed; click one to go back (or forward) to it");
        if (ImGui::BeginPopup("##history")) { history_list(); ImGui::EndPopup(); }
        ImGui::SameLine(0, 24);
        static const char* TOOLS[] = {"Ground", "Road", "Hazards", "Game models", "", "", "Look", "Triggers", "AI"};
        static const int TOOL_ORDER[] = {0, 1, 2, 3, 7, 8, 6};  // (4, 5: the old Items / Gameplay, now in Game models; 2: Hazards - pits,
        for (int ti = 0; ti < 7; ti++) {                         //  spin patches, respawn zones, lava, water, laps: out of Road, user 2026-12-04)
            const int i = TOOL_ORDER[ti];
            ImGui::SameLine();
            bool on = tool == i, avail = true;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.75f, 1));
            ImGui::BeginDisabled(!avail);
            if (ImGui::Button(TOOLS[i], ImVec2(std::max(80.0f, ImGui::CalcTextSize(TOOLS[i]).x + 24), 40))) tool = i;
            ImGui::EndDisabled();
            if (on) ImGui::PopStyleColor();
        }
        ImGui::SameLine(0, 16);
        if (ImGui::Button("View", ImVec2(70, 40)) || g_ux_open == 1) { ImGui::OpenPopup("##view"); g_ux_open = 0; }
        if (ImGui::BeginPopup("##view")) {
            bool ch = false;
            ImGui::SeparatorText("The world");
            ch |= ImGui::Checkbox("Roads, walls and verges", &g_view.roads);
            ch |= ImGui::Checkbox("Road outlines", &g_view.lines);
            ch |= ImGui::Checkbox("Track direction arrows", &g_view.arrows);
            ch |= ImGui::Checkbox("Racing line", &g_view.racing);
            ImGui::Checkbox("Problem markers", &g_view.markers);
            ch |= ImGui::Checkbox("Ground", &g_view.ground);
            ImGui::Checkbox("Grid", &g_view.grid);
            ImGui::Checkbox("Sky and fog", &g_view.sky);
            if (ImGui::Checkbox("Full Models", &g_real)) { settings_save(); ch = true; }   // (was "Real models" in the left panel)
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's models and textures. Off: simple shapes.");
            ImGui::SeparatorText("Things on the track");
            ch |= ImGui::Checkbox("Scenery and models", &g_view.scenery);
            ch |= ImGui::Checkbox("Ramps and shapes", &g_view.pieces);
            ch |= ImGui::Checkbox("Item boxes", &g_view.items);
            ch |= ImGui::Checkbox("Boosts and creatures", &g_view.gameplay);
            ch |= ImGui::Checkbox("Triggers", &g_view.triggers);
            ch |= ImGui::Checkbox("Zones, pits and spin patches", &g_view.zones);
            ImGui::Checkbox("Picked object's box and gizmo", &g_view.handles);
            ImGui::SeparatorText("Panels");
            ImGui::Checkbox("Hide the side panels (F11)", &g_panels_hidden);
            ImGui::SeparatorText("Layers");
            layers_panel();
            ImGui::SeparatorText("Tools");
            if (ImGui::Checkbox("Measure (M)", &g_meas_on)) g_meas_n = 0;
            bool dr = g_drive_on; if (ImGui::Checkbox("Drive preview (P)", &dr)) { if (dr) drive_start(0); else g_drive_on = false; }
            ImGui::SeparatorText("Track picture");
            menu_picture_ui();
            if (ImGui::Button("Show all", ImVec2(-1, 0))) { g_view = ViewShow{}; ch = true; }
            if (ch) E.geo_dirty = true;
            ImGui::EndPopup();
        }
        ImGui::SameLine();                                 // snapping (user 2026-12-04: from the left panel to the top bar)
        {   char sl[48]; snprintf(sl, sizeof sl, "Snap: %s##snap", g_snap_grid ? std::to_string((int)GRID_SIZES[g_grid_i]).c_str() : "off");
            if (ImGui::Button(sl, ImVec2(90, 40))) ImGui::OpenPopup("##snapping"); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Snapping (hold Shift: place freely)");
        if (ImGui::BeginPopup("##snapping")) {
            ImGui::TextDisabled("Hold Shift: place freely");
            if (ImGui::Checkbox("Grid", &g_snap_grid)) settings_save();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Points, objects, pieces, rooms and zones land on a grid this fine.");
            ImGui::SameLine(); ImGui::SetNextItemWidth(70);
            if (ImGui::Combo("##grid", &g_grid_i, GRID_NAMES)) settings_save();
            ImGui::TextUnformatted("Turn step"); ImGui::SameLine(); ImGui::SetNextItemWidth(150);
            if (ImGui::SliderFloat("##tstep", &g_turn_step, 0, 90, g_turn_step < 0.5f ? "any angle" : "%.0f deg")) g_turn_step = roundf(g_turn_step);
            if (ImGui::IsItemDeactivatedAfterEdit()) settings_save();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The Rotation slider turns in steps this big; Q / E turn the picked object one step.\n0: any angle (Q / E: 15).");
            if (ImGui::Checkbox("Piece ends lock together", &g_snap_pieces)) settings_save();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Dragged piece ends lock onto other pieces' ends.");
            if (ImGui::Checkbox("Snap to ground", &g_snap_ground)) settings_save();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moved objects drop onto the road or ground under them.");
            ImGui::EndPopup();
        }
        ImGui::SameLine(); ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + 8, W.x - 560));   // the camera's keys (user 2026-12-08: from the left panel)
        if (ImGui::Button("?##camhelp", ImVec2(28, 40))) ImGui::OpenPopup("##camhelp");
        {   auto cam_help = [] {
                ImGui::TextDisabled("Camera");
                ImGui::BulletText("Right mouse: look, WASD fly");
                ImGui::BulletText("Q / E: down / up, Shift: faster, Ctrl: slower");
                ImGui::BulletText("Q / E (not looking): turn the picked object");
                ImGui::BulletText("Middle mouse: pan, wheel: zoom");
                ImGui::BulletText("F: focus, Tab: map view");
            };
            if (ImGui::IsItemHovered() && !ImGui::IsPopupOpen("##camhelp")) { ImGui::BeginTooltip(); cam_help(); ImGui::EndTooltip(); }
            if (ImGui::BeginPopup("##camhelp")) { cam_help(); ImGui::EndPopup(); }
        }
        ImGui::SameLine();   // the collision view (user 2026-12-08: from the right panel to the top bar)
        if (g_col.show) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.75f, 1));
        if (ImGui::Button(g_col.checking ? "Checking..." : "Collision", ImVec2(90, 40))) ImGui::OpenPopup("##collision");
        if (g_col.show) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Check and show the track's collision.");
        ImGui::SetNextWindowSize(ImVec2(360, 0));
        if (ImGui::BeginPopup("##collision")) {
            // the collision view: what the exporter built, through the F1 tool's checks (Check collision, Test or Export)
            ImGui::PushTextWrapPos(0);
            bool can_check = !E.has_errors() && !g_build_job.running() && port_problem(g_port, nullptr).empty();
            ImGui::BeginDisabled(!can_check);
            if (ImGui::Button(g_col.checking ? "Building the track..." : "Check collision and budget", ImVec2(-1, 30))) start_check();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Builds the track to check its collision and budget.");
            if (!g_col.loaded) ImGui::TextDisabled("Not checked yet.");
            else {
                if (!col_current()) ImGui::TextColored(ImVec4(1, 0.75f, 0.35f, 1), "You changed the track since: check again.");
                const ImVec4 ok(0.5f, 0.9f, 0.5f, 1), bad(1, 0.85f, 0.4f, 1);
                ImGui::Text("%d polygons:", (int)g_col.polys.size());
                ImGui::TextColored(g_col.broken ? bad : ok, "  %u with no collision (yellow)", g_col.broken);
                ImGui::TextColored(g_col.concave ? bad : ok, "  %u with holes (cyan)", g_col.concave);
                ImGui::TextColored(g_col.thin_pairs ? bad : ok, "  %u thin wall%s (orange)", g_col.thin_pairs, g_col.thin_pairs == 1 ? "" : "s");
                ImGui::Checkbox("Show the collision", &g_col.show);
                ImGui::BeginDisabled(!g_col.show);
                static const char* TNAME[] = {"Slope", "Material", "Speed", "Respawn", "Collision"};
                static const int TORD[] = {4, 0, 1, 2, 3};        // (Collision first: the default)
                ImGui::TextUnformatted("Tint"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##coltint", TNAME[std::clamp(g_col.tint, 0, 4)])) {
                    for (int t : TORD) if (ImGui::Selectable(TNAME[t], t == g_col.tint)) { g_col.tint = t; g_col.dirty = true; }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(g_col.tint == 4 ? "Collision: green where karts hit something;\nred where the road, the ground or an object is drawn but has no collision (karts fall or drive through)." :
                                      g_col.tint == 0 ? "Slope: green floors, orange steep slopes, blue walls, red faces turned down (ceilings);\nmagenta: invisible walls." :
                                      g_col.tint == 1 ? "Material: stone blue, grass yellow, wood green, dirt cyan, gravel purple, mud pink, others grey;\nmagenta: invisible walls." :
                                      g_col.tint == 2 ? "Speed: a kart's top speed on each surface, green full speed to red slow (from the game's materials)." :
                                      "Respawn: green where driving updates the respawn point, red where it does not;\nwhite posts: the respawn points. Invisible walls hidden.");
                if (g_col.tint == 2 && !g_nmat) ImGui::TextColored(ImVec4(1, 0.75f, 0.35f, 1), "Read the game assets again for the speeds (File > Game assets).");
                if (g_col.tint == 3 && g_resp_segs.empty()) ImGui::TextColored(ImVec4(1, 0.75f, 0.35f, 1), "No racing line read: Check collision and budget again.");
                ImGui::Checkbox("Problems (stripes)", &g_col.problems);
                if (ImGui::Checkbox("Invisible walls", &g_col.walls)) g_col.dirty = true;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The walls karts hit but nobody sees (magenta).");
                ImGui::Checkbox("The side walls face (arrows)", &g_col.arrows);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("An arrow out of each wall: the side it faces.");
                ImGui::EndDisabled();
            }
            ImGui::PopTextWrapPos();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(g_placing_spawn ? "Click the view" : E.trk.spawn_on ? "Start: flag" : "Start: grid", ImVec2(92, 40))) ImGui::OpenPopup("##spawn");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where you start when testing.");
        if (ImGui::BeginPopup("##spawn")) {
            if (ImGui::MenuItem("Start grid", nullptr, !E.trk.spawn_on)) { E.trk.spawn_on = false; E.dirty = true; E.geo_dirty = true; }
            if (ImGui::MenuItem("Place the start flag...")) { g_placing_spawn = true; g_status = "Click where the Test starts (it faces along the road there)."; }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(106);                     // (kept in the track file: user 2026-12-08)
        if (ImGui::Combo("##mode", &E.trk.test_mode, "Quick Race\0Time Trial\0")) E.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Test as a Quick Race or a Time Trial (saved with the track).");
        ImGui::SameLine(); ImGui::SetNextItemWidth(70);
        if (ImGui::BeginCombo("##char", CHARS[std::clamp(E.trk.test_char, 0, 11)], ImGuiComboFlags_NoArrowButton)) {
            for (int i = 0; i < 12; i++) if (ImGui::Selectable(CHARS[i], i == E.trk.test_char)) { E.trk.test_char = i; E.dirty = true; }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        bool can_test = !E.has_errors() && !g_build_job.running() && port_problem(g_port, nullptr).empty();
        ImGui::BeginDisabled(!can_test);
        if (ImGui::Button(g_build_job.running() ? "Building..." : "Test (F5)", ImVec2(110, 40))) start_export(g_exe_dir + "test_mods", true);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {   if (E.has_errors()) {                          // (the problems that stop Test: Checks is gone, user 2026-12-08)
                std::string t = "Fix these first:"; int n = 0;
                for (auto& is : E.issues) if (is.error() && n++ < 6) t += "\n- " + is.kind + (is.place.empty() ? "" : " (" + is.place + ")");
                ImGui::SetTooltip("%s", t.c_str());
            } else ImGui::SetTooltip(port_problem(g_port, nullptr).empty() ? "Drive the track in the PC port, in its own window. The pad works there." : "Get the game assets first (File > Game assets).");
        }
        ImGui::End();
        {   static bool first = true; if (first) { first = false; if (g_port.empty()) g_assets_open = true; } }   // (none yet: it opens)
        if (g_assets_open) {                               // the game assets (user 2026-12-08: off the right panel; File > Game assets)
            ImGui::SetNextWindowPos(ImVec2(W.x / 2, W.y / 3), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(440, 0), ImGuiCond_Appearing);
            if (ImGui::Begin("Game assets", &g_assets_open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
                std::string ver, prob = g_port.empty() ? "No PC port folder chosen yet." : port_problem(g_port, &ver);
                ImGui::TextWrapped("PC port: %s", g_port.empty() ? "(none)" : g_port.c_str());
                if (prob.empty()) ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "OK - %s", ver.c_str());
                else ImGui::TextColored(ImVec4(1, 0.6f, 0.4f, 1), "%s", prob.c_str());
                if (g_cache_job.running()) ImGui::TextWrapped("Working: %s", g_progress.c_str());
                ImGui::BeginDisabled(g_cache_job.running());
                if (ImGui::Button(g_port.empty() ? "Get game assets..." : "Choose another PC port...", ImVec2(-1, 34)))
                    SDL_ShowOpenFolderDialog(on_port, nullptr, win, g_port.empty() ? nullptr : g_port.c_str(), false);
                if (!g_port.empty() && ImGui::Button("Read the assets again", ImVec2(-1, 30))) start_cache_build();
                ImGui::EndDisabled();
                ImGui::TextDisabled("The editor has no game files of its own: it reads them from your PC port.");
            }
            ImGui::End();
        }

        // ---- the 3D view's right-click menu
        if (g_ctx_open) { ImGui::OpenPopup("##viewmenu"); g_ctx_open = false; ImGui::SetNextWindowPos(ImVec2(g_ctx_scr[0], g_ctx_scr[1])); }
        if (ImGui::BeginPopup("##viewmenu")) {
            const bool grp = g_multi.size() >= 2 && g_ctx_obj >= 0 && in_multi(g_ctx_obj);
            const bool one = !grp && g_ctx_obj >= 0 && E.obj == g_ctx_obj && E.obj < (int)E.trk.objects.size();
            const float step = std::max(10.0f, g_snap_grid ? GRID_SIZES[g_grid_i] : 0.0f);
            if (grp) {
                ImGui::TextDisabled("%d objects", (int)g_multi.size()); ImGui::Separator();
                if (ImGui::MenuItem("Duplicate", "Ctrl+D")) { E.snapshot(); multi_copy(step, step); E.changed(); }
                if (ImGui::MenuItem("Turn 90")) { E.snapshot(); multi_turn(90); E.changed(); }
                if (ImGui::MenuItem("Copy", "Ctrl+C")) { g_clip.clear(); for (int k : g_multi) g_clip.push_back(E.trk.objects[k]); g_status = "Copied " + std::to_string(g_clip.size()) + " objects."; }
                if (ImGui::BeginMenu("Layer")) { layer_menu(E.trk.objects[g_ctx_obj].layer); ImGui::EndMenu(); }
                ImGui::Separator();
                if (ImGui::MenuItem("Delete", "Delete")) { E.snapshot(); multi_delete(); E.changed(); }
            } else if (one) {
                Obj& o = E.trk.objects[E.obj];
                ImGui::TextDisabled("%s", obj_name(E.obj).c_str()); ImGui::Separator();
                if (ImGui::MenuItem("Duplicate")) {
                    E.snapshot(); Obj c = o; obj_xform(c, 0, 0, 0, step, step); obj_ground(c); c.autop = false;
                    E.trk.objects.push_back(c); const int n = (int)E.trk.objects.size() - 1; fresh_mover_ids({n});
                    g_multi.clear(); E.obj = n; E.changed(); g_status = "Duplicated.";
                }
                if (ImGui::MenuItem("Turn 90", "Q / E: a step")) { E.snapshot(); obj_turn90(o); E.changed(); }
                if (ImGui::MenuItem("Snap to ground")) { E.snapshot(); obj_drop(o); E.changed(); }
                if (ImGui::MenuItem("Copy", "Ctrl+C")) { g_clip.assign(1, o); g_status = "Copied 1 object."; }
                ImGui::Separator();
                if (ImGui::MenuItem("Copy settings", "Ctrl+Shift+C")) { g_prop_clip = o; g_prop_has = true; g_status = "Settings copied."; }
                if (ImGui::MenuItem("Paste settings", "Ctrl+Shift+V", false, g_prop_has && g_prop_clip.type == o.type)) { E.snapshot(); paste_props(o); E.changed(); g_status = "Settings pasted."; }
                ImGui::Separator();
                if (ImGui::MenuItem("Its settings")) { g_panels_hidden = false; g_ptab_want = 0; }
                if (o.type != "finish" && o.type != "checkpoint" && ImGui::MenuItem("Copies along the road...")) { g_panels_hidden = false; g_ptab_want = 1; g_along_open = true; }
                if (ImGui::MenuItem("Look at it")) focus_on(V3{o.x, o.y + 3, o.z}, 25);
                if (ImGui::BeginMenu("Layer")) { const std::string cur = o.layer; layer_menu(cur); ImGui::EndMenu(); }
                ImGui::Separator();
                if (ImGui::MenuItem("Delete", "Delete")) { E.snapshot(); E.trk.objects.erase(E.trk.objects.begin() + E.obj); E.obj = -1; E.changed(); }
            } else {
                if (ImGui::MenuItem("Paste here", "Ctrl+V", false, !g_clip.empty() && g_ctx_hit)) {
                    V3 c{0, 0, 0}; for (auto& q : g_clip) { c.x += q.x; c.z += q.z; } c.x /= g_clip.size(); c.z /= g_clip.size();
                    const float dx = grid_snap(g_ctx_pt.x) - c.x, dz = grid_snap(g_ctx_pt.z) - c.z;
                    E.snapshot(); std::vector<int> nv;
                    for (Obj q : g_clip) { obj_xform(q, 0, 0, 0, dx, dz); obj_ground(q); E.trk.objects.push_back(q); nv.push_back((int)E.trk.objects.size() - 1); }
                    fresh_mover_ids(nv);
                    if (nv.size() > 1) multi_set(nv); else g_multi.clear();
                    E.obj = nv.back(); tool = obj_tool(E.trk.objects[E.obj]); E.changed();
                    g_status = "Pasted " + std::to_string(nv.size()) + (nv.size() == 1 ? " object." : " objects.");
                }
                if (ImGui::MenuItem(cam.top ? "3D view" : "Map view", "Tab")) cam.top = !cam.top;
                if (ImGui::MenuItem("Use this view as the track's picture")) menu_picture_request();
            }
            view_menu_extra(tool);                           // (measure, drive preview)
            if (ImGui::MenuItem(g_panels_hidden ? "Show the side panels" : "Hide the side panels", "F11")) g_panels_hidden = !g_panels_hidden;
            ImGui::EndPopup();
        }
        if (g_drive_on || g_meas_on) {                     // the drive preview's bar / the measure tool's hint, over the 3D view
            ImGui::SetNextWindowPos(ImVec2(vp_x + vp_w / 2, vp_y + vp_h - 10), 0, ImVec2(0.5f, 1)); ImGui::SetNextWindowBgAlpha(0.88f);
            ImGui::Begin("##viewbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
            if (g_drive_on && !E.net.R.empty()) {
                ImGui::TextUnformatted("Drive preview"); ImGui::SameLine();
                if (ImGui::Button(g_drive_pause ? "Go" : "Pause", ImVec2(60, 0))) g_drive_pause = !g_drive_pause;
                ImGui::SameLine(); ImGui::SetNextItemWidth(170); ImGui::SliderFloat("##dspeed", &g_drive_speed, 10, 150, "speed %.0f");
                ImGui::SameLine(); ImGui::Checkbox("Follow it", &g_drive_cam);
                ImGui::SameLine(); if (ImGui::Button("Stop (P)")) g_drive_on = false;
                ImGui::TextDisabled("%.0f of %.0f along the route; a lap at this speed: about %.0f s. Speed pads: x1.5; launch pads fly.", g_drive_s, E.net.R[0].length, E.net.R[0].length / std::max(1.0f, g_drive_speed));
            }
            if (g_meas_on) {
                ImGui::TextUnformatted(g_meas_n == 0 ? "Measure: click a point." : g_meas_n == 1 ? "Measure: click the second point." : "Measure: click again to start over.");
                ImGui::SameLine(); if (ImGui::Button("Done (M)")) g_meas_on = false;
            }
            ImGui::End();
        }
        ImGui::SetNextWindowPos(ImVec2(g_panels_hidden ? -LEFT - 50 : 0, TOP)); ImGui::SetNextWindowSize(ImVec2(LEFT, W.y - TOP - BOT));
        ImGui::SetNextWindowSizeConstraints(ImVec2(240, W.y - TOP - BOT), ImVec2(std::max(240.0f, W.x * 0.45f), W.y - TOP - BOT));
        if (g_scroll_arg >= 0) ImGui::SetNextWindowScroll(ImVec2(0, g_scroll_arg));   // (tests) --scroll
        ImGui::Begin("tool options", nullptr, FIX & ~ImGuiWindowFlags_NoResize);
        {   // its right edge drags (the width is kept in editor.ini)
            const float w = ImGui::GetWindowWidth();
            if (std::fabs(w - LEFT) > 0.5f) g_left_w = w;
            static float saved_lw = g_left_w;
            if (!ImGui::IsMouseDown(0) && std::fabs(saved_lw - g_left_w) > 0.5f) { saved_lw = g_left_w; settings_save(); }
            const float ex = ImGui::GetWindowPos().x + w;
            const bool near_edge = std::fabs(io.MousePos.x - ex) < 5 && io.MousePos.y > TOP && io.MousePos.y < W.y - BOT;
            ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(ex - 2, TOP + 4), ImVec2(ex, W.y - BOT - 4), near_edge ? IM_COL32(110, 160, 230, 255) : IM_COL32(70, 80, 100, 255));
        }
        const float LW = ImGui::GetContentRegionAvail().x + 12;   // (button rows: (LW - 24) / 2 is half the inner width)
        ImGui::TextUnformatted(TOOLS[tool]);
        ImGui::Separator();
        if (tool == 1) {
            char nm[64]; snprintf(nm, sizeof nm, "%s", E.trk.name.c_str());
            ImGui::TextUnformatted("Track name"); ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##name", nm, sizeof nm, ImGuiInputTextFlags_EnterReturnsTrue) || (ImGui::IsItemDeactivatedAfterEdit())) { if (E.trk.name != nm) { E.snapshot(); E.trk.name = nm; E.changed(); } }
            // the roads: pick one to edit; one closed road is the race route
            const int race = race_index(E.trk);
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextUnformatted("Roads");
            if (ImGui::BeginListBox("##roads", ImVec2(-1, std::min(6, (int)E.trk.roads.size()) * ImGui::GetTextLineHeightWithSpacing() + 6))) {
                for (int r = 0; r < (int)E.trk.roads.size(); r++) {
                    const Road& rr = E.trk.roads[r];
                    char lab[96]; snprintf(lab, sizeof lab, "Road %d%s%s##rd%d", r + 1, r == race ? "  - race route" : rr.closed ? "  (loop)" : "",
                                           rr.pts.empty() ? "  (empty)" : "", r);
                    if (ImGui::Selectable(lab, r == E.road)) { E.road = r; E.sel = -1; }
                }
                ImGui::EndListBox();
            }
            if (ImGui::Button("New road", ImVec2((LW - 24) / 2, 28))) {
                E.snapshot(); Road n; n.width = E.R().width; n.open = E.R().open; n.trail = E.R().trail; E.trk.roads.push_back(n); E.road = (int)E.trk.roads.size() - 1; E.sel = -1; E.changed();
                g_road_draw = true;
                g_status = "New road: click the ground to place its points. Start or end it on another road to join them.";
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(E.trk.roads.size() < 2);
            if (ImGui::Button("Delete road", ImVec2(-1, 28))) { E.snapshot(); E.trk.roads.erase(E.trk.roads.begin() + E.road); E.road = std::max(0, E.road - 1); E.sel = -1; E.changed(); }
            ImGui::EndDisabled();
            {   // Draw: clicks add points to this road (off: clicks pick, nothing is added by accident)
                const bool on = g_road_draw;
                if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.55f, 0.30f, 1));
                if (ImGui::Button(on ? "Drawing (Esc stops)" : "Draw", ImVec2(-1, 28))) g_road_draw = !g_road_draw;
                if (on) ImGui::PopStyleColor();
            }
            Road& A = E.R();
            ImGui::Separator();
            ImGui::Text("Road %d", E.road + 1);
            if (A.pts.empty()) ImGui::TextWrapped("Click the ground to add points. Click the first point to close a loop.");
            else if (!A.closed) ImGui::TextWrapped("%d points. Click the first point (yellow) to close the loop.", (int)A.pts.size());
            else ImGui::TextWrapped("Drag points to shape it. Click the road to add one.");
            ImGui::Dummy(ImVec2(0, 4));
            {   // its sides: walls or none, a switch (user 2026-12-08; "Dirt trail" gone: the textures do it - an old trail road
                // stays one until switched)
                bool walls = !A.open;
                ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Sides"); ImGui::SameLine(80);
                if (toggle_switch("##sides", &walls)) { E.snapshot(); ground_kept([&] { A.open = !walls; A.trail = false; }); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Walls keep racers on the road. No walls: racers can drive off onto the ground.");
                ImGui::SameLine(); ImGui::TextUnformatted(walls ? "Walls" : A.trail ? "No walls (dirt trail)" : "No walls");
                ImGui::Dummy(ImVec2(0, 2));
            }
            float w = A.width * 2;
            ImGui::TextUnformatted("Road width"); ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderFloat("##w", &w, 2 * MIN_WIDTH, 2 * MAX_WIDTH, "%.0f")) { A.width = w / 2; E.changed(); }
            if (ImGui::IsItemActivated()) E.snapshot();
            {   float ev = A.verge_w;
                ImGui::TextUnformatted("Edge width"); ImGui::SetNextItemWidth(-1);
                const bool ch = ImGui::SliderFloat("##vw", &ev, 0, 30, ev < 0.5f ? "none" : "%.1f");
                if (ImGui::IsItemActivated()) E.snapshot();
                if (ch) { A.verge_w = ev < 0.5f ? 0 : ev; E.changed(); }
            }
            if (A.closed) {
                bool is_race = E.road == race;
                ImGui::BeginDisabled(is_race);
                if (ImGui::Checkbox("Race route (laps, start, checkpoints)", &is_race)) { E.snapshot(); for (auto& r : E.trk.roads) r.race = false; A.race = true; E.changed(); }
                ImGui::EndDisabled();
            }
            // ("AI racers take this way" is in the AI tool only: user 2026-12-08)
            if (!A.open) {   // the walls: their look, and how far out they stand (user 2026-12-08: "move the walls of the road closer")
                int wk = A.wstyle;
                ImGui::TextUnformatted("Walls"); ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##wstyle", &wk, "Walls (the theme's)\0Wooden fence\0Guard rail\0Concrete barrier\0")) { E.snapshot(); A.wstyle = wk; E.changed(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only the look: the wall's collision stays.");
                const float outer = std::clamp(A.width, MIN_WIDTH, MAX_WIDTH) + std::clamp(A.verge_w, 0.5f, 40.0f);   // (RoadN.verge)
                float wd = std::clamp(outer - A.wall_in, std::min(WALL_IN_KEEP, outer), outer);
                ImGui::TextUnformatted("Wall distance"); ImGui::SetNextItemWidth(-1);
                const bool ch = ImGui::SliderFloat("##wdist", &wd, std::min(WALL_IN_KEEP, outer), outer, wd >= outer - 0.05f ? "%.1f (edge's end)" : "%.1f");
                if (ImGui::IsItemActivated()) E.snapshot();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("From the road's middle to its walls. Less: the walls stand in on the edge or on the road\n"
                                                              "(the road looks as wide; racers drive a narrower way between the walls).");
                if (ch) { A.wall_in = outer - wd < 0.05f ? 0.0f : outer - wd; E.changed(); }
            }
            {
                // this road's surface: its collision material (trackbuild.road_mats: its look's, a trail on a
                // generated road dirt; or the one picked here)
                Road& R = A;
                const Theme* lt = theme_of(R.look.empty() ? E.trk.look : R.look);
                if (!lt) lt = theme_of("suburbs");
                const bool generated = !lt || lt->look[0].rfind("tt_", 0) == 0;
                const Surface* def = surface_of(R.trail && generated ? 17 : lt ? lt->mat[0] : 13);
                const Surface* cur = nullptr;
                for (auto& q : SURFACES) if (R.surface == q.key) cur = &q;
                char dl[64]; snprintf(dl, sizeof dl, "Current (%s)", def ? def->name : "?");
                ImGui::TextUnformatted("Main Surface"); ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##surf", cur ? cur->name : dl)) {
                    if (ImGui::Selectable(dl, !cur)) { E.snapshot(); R.surface.clear(); E.changed(); }
                    if (def && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", def->tip);
                    for (auto& q : SURFACES) {
                        if (ImGui::Selectable(q.name, cur == &q)) { E.snapshot(); R.surface = q.key; E.changed(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.tip);
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How karts drive on this road (the game's material for it).\n"
                                                              "%s", (cur ? cur : def) ? (cur ? cur : def)->tip : "");
                // its edges' (trackbuild.road_mats: its look's verge material, a trail's the open ground's; or the one
                // picked here)
                const Theme* gt = theme_of(!E.trk.ground_look.empty() ? E.trk.ground_look : !E.trk.look.empty() ? E.trk.look : "suburbs");
                const Surface* gs = nullptr;
                for (auto& q : SURFACES) if (E.trk.ground_surface == q.key) gs = &q;
                const Surface* vdef = R.trail ? (gs ? gs : surface_of(gt ? gt->ground_mat : 8)) : surface_of(lt ? lt->mat[1] : 8);
                const Surface* vcur = nullptr;
                for (auto& q : SURFACES) if (R.verge_surface == q.key) vcur = &q;
                char vl[64]; snprintf(vl, sizeof vl, R.trail ? "As the ground (%s)" : "Current (%s)", vdef ? vdef->name : "?");
                ImGui::TextUnformatted("Edge Surface"); ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##vsurf", vcur ? vcur->name : vl)) {
                    if (ImGui::Selectable(vl, !vcur)) { E.snapshot(); R.verge_surface.clear(); E.changed(); }
                    if (vdef && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", vdef->tip);
                    for (auto& q : SURFACES) {
                        if (ImGui::Selectable(q.name, vcur == &q)) { E.snapshot(); R.verge_surface = q.key; E.changed(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.tip);
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How karts drive on the strips beside this road (its theme's: grass on the green tracks,\n"
                                                              "snow on Mountain Pass, stone on the Dragon tracks). Grass is the slower one.\n"
                                                              "%s", (vcur ? vcur : vdef) ? (vcur ? vcur : vdef)->tip : "");
                {   // its theme (themes.json): the look of the parts with no texture of their own (user 2026-12-08: "Look of the
                    // roads" gone; a road without a theme takes the track's, as before)
                    const Theme* tt = theme_of(E.trk.look);
                    const std::string none = std::string("Default (") + (tt ? tt->name : std::string("Race circuit")) + ")";
                    const Theme* t = theme_of(R.look);
                    ImGui::TextUnformatted("Road Theme (When no texture selected)"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##rlk", t ? t->name.c_str() : none.c_str())) {
                        if (ImGui::Selectable(none.c_str(), R.look.empty())) { E.snapshot(); R.look.clear(); E.changed(); }
                        for (auto& th : g_themes) if (!th.look[0].empty() && ImGui::Selectable(th.name.c_str(), t == &th)) { E.snapshot(); R.look = th.key; E.changed(); }
                        ImGui::EndCombo();
                    }
                }
                // its own textures (any game texture; copied from your game when the track is installed)
                ImGui::TextUnformatted("Texture");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only the picture changes, not the surface.");
                static const char* TL[3] = {"Road: Default", "Edge: Default", "Walls: Default"};
                for (int q = 0; q < 3; q++) {
                    std::string v = R.tex[q];
                    if (texture_picker(ROAD_TEX_KEYS[q], v, TL[q])) { E.snapshot(); R.tex[q] = v; E.changed(); }
                }
                // their sizes: width and length, chained or not (user 2026-12-08: in place of "Stretch textures across the road";
                // each side's values are kept: unchained, the sizes from before; chained again, the chained one)
                static const char* TSN[3] = {"Road texture size", "Edge texture size", "Wall texture size"};
                for (int q = 0; q < 3; q++) {
                    ImGui::PushID(q);
                    ImGui::TextUnformatted(TSN[q]);
                    const float cb = ImGui::GetFrameHeight(), sp = ImGui::GetStyle().ItemSpacing.x;
                    const float fw = std::max(40.0f, (ImGui::GetContentRegionAvail().x - cb - 2 * sp) / 2);
                    float* sz = R.tsize[q];
                    ImGui::SetNextItemWidth(fw);
                    const bool cw_ = ImGui::DragFloat("##tw", &sz[0], 0.01f, 0.05f, 20.0f, "Width %.2f x");
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::SameLine();
                    if (chain_button("##chain", R.tlink[q])) {
                        E.snapshot();
                        if (!R.tlink[q]) { R.tfree[q][0] = sz[0]; R.tfree[q][1] = sz[1]; const float v = R.tshare[q] > 0 ? R.tshare[q] : sz[0]; sz[0] = sz[1] = v; R.tlink[q] = true; }
                        else { R.tshare[q] = sz[0]; sz[0] = R.tfree[q][0]; sz[1] = R.tfree[q][1]; R.tlink[q] = false; }
                        E.changed();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(R.tlink[q] ? "Chained: width and length are one value. Click to set them apart again." :
                                                                               "Chain width and length into one value.");
                    ImGui::SameLine(); ImGui::SetNextItemWidth(fw);
                    const bool cl_ = ImGui::DragFloat("##tl", &sz[1], 0.01f, 0.05f, 20.0f, "Length %.2f x");
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (cw_ || cl_) {
                        sz[0] = std::max(0.05f, sz[0]); sz[1] = std::max(0.05f, sz[1]);
                        if (R.tlink[q]) { const float v = cw_ ? sz[0] : sz[1]; sz[0] = sz[1] = v; }
                        E.changed();
                    }
                    ImGui::PopID();
                }
            }
            if (E.sel >= 0 && E.sel < (int)A.pts.size()) {
                ImGui::Separator();
                ImGui::Text("Point %d", E.sel + 1);
                float pp[3] = {A.pts[E.sel].x, A.pts[E.sel].y, A.pts[E.sel].z};
                ImGui::TextUnformatted("Position (X, Y, Z)"); ImGui::SetNextItemWidth(-1);
                if (ImGui::DragFloat3("##ppos", pp, 0.5f, 0, 0, "%.1f")) { A.pts[E.sel].x = pp[0]; A.pts[E.sel].y = pp[1]; A.pts[E.sel].z = pp[2]; E.geo_dirty = true; E.dirty = true; }
                if (ImGui::IsItemActivated()) E.snapshot();
                float bk = A.pts[E.sel].bank;
                ImGui::TextUnformatted("Bank"); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##bank", &bk, -BANK_MAX, BANK_MAX, bk == 0 ? "flat" : "%.0f degrees")) { A.pts[E.sel].bank = std::round(bk); E.geo_dirty = true; E.dirty = true; }
                if (ImGui::IsItemActivated()) E.snapshot();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tilts the road into the turn. Below 0: the other way.");
                if (A.closed || E.sel + 1 < (int)A.pts.size()) {
                    Pt& pt = A.pts[E.sel];
                    int k = pt.jump ? pt.jump + 1 : pt.tunnel ? 1 : 0;
                    ImGui::TextUnformatted("To the next point"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##jump", &k, "Road\0Tunnel\0Jump (ramp)\0Jump (launch pad)\0")) { E.snapshot(); pt.tunnel = k == 1; pt.jump = k >= 2 ? k - 1 : 0; E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tunnel: a roof to the next point. Jump: no road to the next point.");
                    int ek = pt.edge;
                    ImGui::TextUnformatted("Edges to the next point"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##ptedge", &ek, A.open ? "As the road (open)\0Open\0Walls\0" : "As the road (walls)\0Open\0Walls\0")) { E.snapshot(); ground_kept([&] { pt.edge = ek; }); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("No walls to the next point.");
                    int wk = pt.wstyle;
                    static const char* WN[4] = {"walls", "wooden fence", "guard rail", "concrete barrier"};
                    char wl[160]; snprintf(wl, sizeof wl, "As the road (%s)%cWalls%cWooden fence%cGuard rail%cConcrete barrier%c", WN[A.wstyle & 3], 0, 0, 0, 0, 0);
                    ImGui::TextUnformatted("Walls to the next point look like"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##ptwstyle", &wk, wl)) { E.snapshot(); pt.wstyle = wk; E.changed(); }
                }
                if (ImGui::Button("Delete point", ImVec2(-1, 30))) { E.snapshot(); A.pts.erase(A.pts.begin() + E.sel); if (A.pts.size() < 2) A.closed = false; E.sel = -1; E.changed(); }
            }
            ImGui::Separator();
            ImGui::BeginDisabled(A.closed || A.pts.size() < 2);
            if (ImGui::Button("Close the loop", ImVec2(-1, 30))) { E.snapshot(); A.closed = true; E.changed(); }
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!A.closed);
            if (ImGui::Button("Open the loop", ImVec2(-1, 30))) { E.snapshot(); A.closed = false; E.changed(); }
            ImGui::EndDisabled();
            if (ImGui::Button("Clear this road", ImVec2(-1, 30))) { E.snapshot(); A.pts.clear(); A.closed = false; E.sel = -1; E.changed(); }
            // rooms
            ImGui::Separator();
            ImGui::TextUnformatted("Rooms");
            for (int k = 0; k < (int)E.trk.rooms.size(); k++) {
                char lab[64]; snprintf(lab, sizeof lab, "Room %d%s##rm%d", k + 1, E.trk.rooms[k].sides <= 8 ? "  (octagon)" : "", k);
                if (ImGui::Selectable(lab, k == E.room)) { E.room = k; E.sel = -1; }
            }
            if (ImGui::Button(E.placing_room ? "Click the ground..." : "New room", ImVec2(-1, 28))) { E.placing_room = !E.placing_room; if (E.placing_room) g_status = "Click the ground to place the room."; }
            if (E.room >= 0 && E.room < (int)E.trk.rooms.size()) {
                Room& m = E.trk.rooms[E.room];
                float d = m.radius * 2;
                ImGui::TextUnformatted("Room size"); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##rr", &d, 2 * ROOM_MIN, 2 * ROOM_MAX, "%.0f")) { m.radius = d / 2; E.changed(); }
                if (ImGui::IsItemActivated()) E.snapshot();
                ImGui::TextUnformatted("Room height"); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##rh", &m.y, -20, 120, "%.0f")) { E.changed(); }
                if (ImGui::IsItemActivated()) E.snapshot();
                int shape = m.sides <= 8 ? 1 : 0;
                ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##rs", &shape, "Round\0Octagon\0")) { E.snapshot(); m.sides = shape ? 8 : 24; E.changed(); }
                if (ImGui::Button("Delete room", ImVec2(-1, 28))) { E.snapshot(); E.trk.rooms.erase(E.trk.rooms.begin() + E.room); E.room = -1; E.changed(); }
            }
            ImGui::Dummy(ImVec2(0, 6));
            if (E.lap > 0) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Lap: %.0f units (about %.0f s at full speed)", E.lap, E.lap / 61.0f); ImGui::PopStyleColor(); }
        } else if (tool == 2) {
            // Hazards (user 2026-12-04: not in the Road tool): pits, spin patches, respawn zones, lava, water, laps
            // hazards
            ImGui::SeparatorText("Pits and spin patches");
            for (int k = 0; k < (int)E.trk.hazards.size(); k++) {
                char lab[64]; snprintf(lab, sizeof lab, "%s %d##hz%d", E.trk.hazards[k].kind ? "Spin patch" : "Pit", k + 1, k);
                if (ImGui::Selectable(lab, k == E.haz)) { E.haz = k; E.room = -1; E.sel = -1; }
            }
            if (ImGui::Button(E.placing_haz == 0 ? "Click a road..." : "New pit", ImVec2((LW - 24) / 2, 28))) { E.placing_haz = E.placing_haz == 0 ? -1 : 0; if (E.placing_haz == 0) g_status = "Click a road to put a pit there."; }
            ImGui::SameLine();
            if (ImGui::Button(E.placing_haz == 1 ? "Click a road..." : "New spin patch", ImVec2(-1, 28))) { E.placing_haz = E.placing_haz == 1 ? -1 : 1; if (E.placing_haz == 1) g_status = "Click a road to put a spin patch there."; }
            // zones (UX 13: "one sizeable trigger that you can decide if it respawns you or if it acts as water"): the list, New zone;
            // the picked one's settings in the right window (hazard_window)
            ImGui::SeparatorText("Zones");
            for (int k = 0; k < (int)E.trk.zones.size(); k++) {
                const std::string lab = zone_label(k) + "##zn" + std::to_string(k);
                if (ImGui::Selectable(lab.c_str(), k == E.zone)) { E.zone = k; E.haz = -1; E.room = -1; E.sel = -1; g_pit_draw = false; }
            }
            if (ImGui::Button(E.placing_zone >= 0 ? "Click where it goes..." : "New zone", ImVec2(-1, 28))) {
                E.placing_zone = E.placing_zone >= 0 ? -1 : 0; E.placing_haz = -1; E.placing_room = false;
                if (E.placing_zone == 0) g_status = "Click where the zone goes (on a road: a box over it). Then pick what it does and its look on the right.";
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("An area of any size: it respawns racers or is water,\nshown as nothing, water, lava or a texture of your choice.");
            if (E.haz >= 0 || E.zone >= 0) ImGui::TextDisabled("The picked one's settings: on the right.");
            ImGui::SeparatorText("Laps");
            int laps = E.trk.laps;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderInt("##laps", &laps, 1, 9)) { E.trk.laps = laps; E.dirty = true; }
            if (ImGui::IsItemActivated()) E.snapshot();
            if (E.lap > 0) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Lap: %.0f units (about %.0f s at full speed)", E.lap, E.lap / 61.0f); ImGui::PopStyleColor(); }
        } else if (tool == 0) {
            // the ground: all round the track (automatic) or placed by hand; its grid; open roads' play area and the edge
            // (trackbuild.ground_grid, drive_ground, placed_ground)
            int nopen = 0; for (auto& A : E.net.R) for (char o : A.open) nopen += o;
            ImGui::SeparatorText("The ground");
            bool au = E.trk.ground_auto;
            if (ImGui::Checkbox("Ground all round the track", &au)) { E.snapshot(); E.trk.ground_auto = au; if (au && E.trk.ground == 0) E.trk.ground = 1; E.changed(); E.ground_rev++; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ground all round the roads. Off: only where you place it.");
            {   bool sc = E.trk.scenery;                       // (from the Road tool: user 2026-12-08)
                if (ImGui::Checkbox("Automatic houses and trees", &sc)) { E.snapshot(); E.trk.scenery = sc; if (sc && E.trk.ground < 0) E.trk.ground = 1; E.changed(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Made at export. Auto Populate (Game models) makes editable ones.");
            }
            {   // the ground's theme and surface (from the Road tool: user 2026-12-08)
                const Theme* t = theme_of(E.trk.ground_look);
                ImGui::TextUnformatted("Ground Theme"); ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##glk", t ? t->name.c_str() : "As the roads")) {
                    if (ImGui::Selectable("As the roads", E.trk.ground_look.empty())) { E.snapshot(); E.trk.ground_look.clear(); E.changed(); }
                    for (auto& th : g_themes) if (!th.look[0].empty() && ImGui::Selectable(th.name.c_str(), t == &th)) { E.snapshot(); E.trk.ground_look = th.key; E.changed(); }
                    ImGui::EndCombo();
                }
                // the open ground's surface (trackbuild.ground_mat): where racers drive off open roads
                const Theme* gt = theme_of(!E.trk.ground_look.empty() ? E.trk.ground_look : !E.trk.look.empty() ? E.trk.look : "suburbs");
                const Surface* def = surface_of(gt ? gt->ground_mat : 8);
                const Surface* cur = nullptr;
                for (auto& q : SURFACES) if (E.trk.ground_surface == q.key) cur = &q;
                char dl[64]; snprintf(dl, sizeof dl, "Current (%s)", def ? def->name : "?");
                ImGui::TextUnformatted("Ground Surface"); ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##gsurf", cur ? cur->name : dl)) {
                    if (ImGui::Selectable(dl, !cur)) { E.snapshot(); E.trk.ground_surface.clear(); E.changed(); }
                    if (def && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", def->tip);
                    for (auto& q : SURFACES) {
                        if (ImGui::Selectable(q.name, cur == &q)) { E.snapshot(); E.trk.ground_surface = q.key; E.changed(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.tip);
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How karts drive on the ground beside open roads. Cells painted with a road's or a theme's\n"
                                                              "ground texture drive as that instead.\n%s", (cur ? cur : def) ? (cur ? cur : def)->tip : "");
            }
            if (!au) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Ground only where you place it: %d cells placed. Pick Place below and paint it on.", (int)E.trk.ground_edits.cells.size());
                ImGui::PopStyleColor(); }
            if (au) {                                     // (the automatic ground's grid; placed ground: the Grid size when placing)
                const float cur = ground_cell_of(E.trk.ground_cell);
                static const int SZ[3] = {5, 10, 20};
                int gi = cur == 5.0f ? 0 : cur == 10.0f ? 1 : 2;
                ImGui::TextUnformatted("Grid size"); ImGui::SetNextItemWidth(-1);
                char f[16]; snprintf(f, sizeof f, "%d", SZ[gi]);
                if (ImGui::SliderInt("##ggrid", &gi, 0, 2, f)) {
                    const float to = (float)SZ[std::clamp(gi, 0, 2)];
                    if (to != cur) { E.snapshot(); ground_regrid_keep(E.trk.ground_edits, cur, to); E.trk.ground_cell = to; E.changed(); E.ground_rev++; }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The ground's squares: smaller gives finer shaping and paint, and more polygons.");
            }
            if (!E.trk.ground_auto) {                     // the smooth border (UX 13: "change the borders of ground to make the edges look smoother")
                bool sb = E.trk.ground_border;
                if (ImGui::Checkbox("Smooth border (cut corners)", &sb)) { E.snapshot(); E.trk.ground_border = sb; E.ground_rev++; E.dirty = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The placed ground's outside corners are cut along the diagonal:\nstep-like edges become straight slanted lines. Not next to the roads.\nFences and rocks on the edge follow the cut.");
            }
            if (!E.trk.ground_auto) {
                bool dv = !g_scenery_view;
                if (ImGui::Checkbox("Disable Scenery view", &dv)) g_scenery_view = !dv;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: ground made Scenery (the Scenery brush: seen, no collision) is drawn dark here.\nOn: it is drawn as it looks in the game. (It is never dark in the game.)");
            }
            {   bool sm = E.trk.ground_smooth;
                if (ImGui::Checkbox("Smooth lighting on the ground", &sm)) { E.snapshot(); E.trk.ground_smooth = sm; E.ground_rev++; E.dirty = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: each corner of the ground is lit by the slope round it, so hills shade smoothly.\nOff: each square is lit by its own slope (the squares show as facets).\nIn the game and in this view; no cost in memory.");
            }
            if (!E.trk.ground_auto) {
                bool rl = E.trk.ground_road_level;
                if (ImGui::Checkbox("New ground at the roads' height", &rl)) { E.snapshot(); set_road_level(rl); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: ground you place is made level with the nearest road; shape it with the brushes.\nOff: away from the roads it rises or falls to the land's own height (about 2), as older tracks had it.\nThe ground already there keeps its shape when you change this.");
            }
            {   static const int ST[4] = {3, 0, 1, 2};       // (the list's order: none first)
                int es = 0; for (int k = 0; k < 4; k++) if (ST[k] == std::clamp(E.trk.edge_style, 0, 3)) es = k;
                ImGui::TextUnformatted("Edge of the ground"); ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##edge", &es, "None\0Invisible wall\0Fence (the roads' wall)\0Rocks\0")) { E.snapshot(); E.trk.edge_style = ST[es]; E.changed(); E.ground_rev++; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("What stops racers at the ground's edge.");
            }
            // ("The racing line follows the ground" is gone, always on: 2026-12-08, user: "Racing line can bend geometry
            //  around it. Remove that." - older projects are turned over once, the ground kept as it was: route_follow_now)
            if (au) {
                ImGui::SeparatorText("Open roads");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped(nopen ? "Racers can drive off open roads onto the ground." : "No open roads (Road tool: Sides: No walls).");
                ImGui::PopStyleColor();
                float pm = std::clamp(E.trk.play_margin, PLAY_MARGIN_MIN, PLAY_MARGIN_MAX);
                ImGui::TextUnformatted("Play area past the open roads"); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##pm", &pm, PLAY_MARGIN_MIN, PLAY_MARGIN_MAX, "%.0f")) { E.trk.play_margin = pm; E.changed(); }
                if (ImGui::IsItemActivated()) E.snapshot();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far past an open road's verge the ground can be driven on.");
                bool gr = E.trk.ground < 0 ? E.trk.scenery : E.trk.ground == 1;
                ImGui::BeginDisabled(nopen > 0 && gr);
                if (ImGui::Checkbox("Hills and grass around", &gr)) { E.snapshot(); E.trk.ground = gr ? 1 : 0; E.changed(); }
                ImGui::EndDisabled();
                if (nopen && !gr) ImGui::TextWrapped("(On anyway: the open roads' ground is driven on.)");
            }
            ImGui::Dummy(ImVec2(0, 6)); ImGui::SeparatorText(au ? "Shape and paint the ground" : "Place, shape and paint the ground");
            {   // the tool's three modes
                static const char* MODES[5] = {"Brush", "Area", "Shapes", "Stitch", "Paths"};
                static const char* MTIPS[5] = {"A round brush: place, raise, smooth, roughen, lay a path, paint ...",
                                               "The same over a whole rectangle, circle or outline at once.",
                                               "Hills, plateaus, ridges, valleys, craters and terraces placed like objects:\nmove, turn and size them any time.",
                                               "Join placed ground to the roads' edges (no gap or slit), or unstitch it: ground of its own\nthat can lie over a road (a path crossing it, a bump over it).",
                                               "Paint paths on the ground: drag across it and a strip with a texture lies on the ground along\nyour line, its sides fading out. The ground's shape stays as it is. Racers drive on it as on its texture."};
                const float mw = (ImGui::GetContentRegionAvail().x - 4 * ImGui::GetStyle().ItemSpacing.x) / 5;
                for (int k = 0; k < 5; k++) {
                    if (k) ImGui::SameLine();
                    const bool on = g_gmode == k;
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(MODES[k], ImVec2(mw, 0))) {
                        g_gmode = k; g_area.p.clear(); g_area_drag = false; g_ts_place = -1; g_pth_draw = false; g_pth_pt = -1;
                        if (k == 3 && g_gb != GB_STITCH && g_gb != GB_UNSTITCH) { g_gb_keep = g_gb; g_gb = GB_STITCH; }
                        if (k != 3 && (g_gb == GB_STITCH || g_gb == GB_UNSTITCH)) g_gb = g_gb_keep;
                    }
                    if (on) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", MTIPS[k]);
                }
                ImGui::Dummy(ImVec2(0, 2));
            }
            auto paint_list = [&](const char* id, float hgt) {   // the textures to paint with
                ImGui::TextUnformatted("Texture");
                ImGui::BeginChild(id, ImVec2(0, hgt), ImGuiChildFlags_Borders);
                for (const PaintTex& p : paint_textures()) {
                    const GLuint t = tex_of(look_png(p.tex));
                    ImGui::PushID(p.tex.c_str());
                    if (t) { ImGui::Image((ImTextureID)(intptr_t)t, ImVec2(24, 24)); ImGui::SameLine(); }
                    if (ImGui::Selectable(p.label.c_str(), g_gb_tex == p.tex, 0, ImVec2(0, 24))) g_gb_tex = p.tex;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", p.tex.c_str(), p.road ? "Racers drive on it as on that road (faster than grass)." : "Racers drive on it as on grass.");
                    ImGui::PopID();
                }
                ImGui::EndChild();
                {   // any game texture (user 2026-12-08: "Add the ability to pick any texture when painting ground")
                    bool listed = false; for (const PaintTex& p : paint_textures()) listed |= p.tex == g_gb_tex;
                    std::string v = listed ? "" : g_gb_tex;
                    if (texture_picker((std::string(id) + "any").c_str(), v, "Any game texture...") && !v.empty()) g_gb_tex = v;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paint with any texture of the game's tracks (or the Eye dropper).");
                }
                if (!g_gb_tex.empty()) {   // its size on all the ground (UX 13; "ground_tex_size", trackworld.TEX_UV)
                    const size_t c = g_gb_tex.rfind(':'); const std::string nm = c == std::string::npos ? g_gb_tex : g_gb_tex.substr(c + 1);
                    auto it = E.trk.ground_tex_size.find(nm);
                    std::array<float, 3> v = it == E.trk.ground_tex_size.end() ? std::array<float, 3>{1, 1, 1} : it->second;
                    bool ln = v[2] != 0;
                    if (tex_size_edit("Its texture size (all the ground)", v.data(), &ln)) {
                        v[2] = ln ? 1.0f : 0.0f;
                        if (v[0] == 1 && v[1] == 1 && ln) E.trk.ground_tex_size.erase(nm); else E.trk.ground_tex_size[nm] = v;
                        E.ground_rev++;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How big this texture is wherever it lies on the ground (painted or by rule), times the usual size.");
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); ImGui::TextWrapped("Road textures drive like the road, the others like grass."); ImGui::PopStyleColor();
                if (!g_real) ImGui::TextDisabled("Real models (below) shows the textures.");
            };
            auto size_slider = [&](const char* id) {    // the Grid size: 5, 10, 20 (Place and Grid size, brush and area)
                static const int SZ[3] = {5, 10, 20};
                int gi = g_gsize <= 5 ? 0 : g_gsize <= 10 ? 1 : 2;
                ImGui::TextUnformatted("Grid size"); ImGui::SetNextItemWidth(-1);
                char f[16]; snprintf(f, sizeof f, "%d", SZ[gi]);
                if (ImGui::SliderInt(id, &gi, 0, 2, f)) g_gsize = SZ[std::clamp(gi, 0, 2)];
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The ground's squares: 5 for fine shaping and paint, 20 where it needs no detail\n(fewer polygons, less Collision memory).");
            };
            auto grid_list = [&]() {                    // the Grid size brush and area (2026-12-09, ground groups)
                size_slider("##gsz2");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Paint over placed ground to give it this size. Squares of different sizes join without gaps. "
                                   "Green 5, yellow 10, orange 20. Pale: next to a road or a stitched square it keeps a finer grid there.");
                ImGui::PopStyleColor();
            };
            auto surface_list = [&](const char* id) {   // the surfaces to paint with (the Surface brush and area)
                ImGui::TextUnformatted("Surface");
                const float rh = ImGui::GetTextLineHeightWithSpacing() + 4;
                ImGui::BeginChild(id, ImVec2(0, rh * 10 + 8), ImGuiChildFlags_Borders);
                auto row = [&](const char* name, int code, bool on, const char* tip) {
                    ImDrawList* d = ImGui::GetWindowDrawList();
                    const ImVec2 p = ImGui::GetCursorScreenPos(); const float s = ImGui::GetTextLineHeight();
                    d->AddRectFilled(ImVec2(p.x, p.y + 1), ImVec2(p.x + s * 1.6f, p.y + s + 1), surf_col32(code) | IM_COL32(0, 0, 0, 255), 3.0f);
                    ImGui::Dummy(ImVec2(s * 1.6f, s)); ImGui::SameLine();
                    char lb[96]; snprintf(lb, sizeof lb, "%-8s %3.0f %%##%d", name, surf_code_speed(code) * 100, code);
                    const bool hit = ImGui::Selectable(lb, on);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
                    return hit;
                };
                for (auto& q : SURFACES) if (row(q.name, q.mat, g_gb_surf == q.mat, q.tip)) g_gb_surf = q.mat;
                const bool cu = surf_is_custom(g_gb_surf);
                if (row("Custom", surf_custom(g_surf_cspeed, g_surf_cfric), cu, "Your own surface: pick its top speed (0 - 200 %) and grip (0 - 100 %) below."))
                    g_gb_surf = surf_custom(g_surf_cspeed, g_surf_cfric);
                ImGui::EndChild();
                if (surf_is_custom(g_gb_surf)) {
                    ImGui::TextUnformatted("Top speed"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##csp", &g_surf_cspeed, 0, 200, "%d %%")) g_gb_surf = surf_custom(g_surf_cspeed, g_surf_cfric);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How fast karts can go on it: 100 %% a normal road, 66 %% grass, 200 %% twice a road's top speed.");
                    ImGui::TextUnformatted("Grip (friction)"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##cfr", &g_surf_cfric, 0, 100, "%d %%")) g_gb_surf = surf_custom(g_surf_cspeed, g_surf_cfric);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("100 %% grips like a normal road, 67 %% like ice, 0 %% none at all.\nLess grip: karts slide in the bends, and it costs a little speed too.");
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("Up to 8 different Custom surfaces per track.");
                    ImGui::PopStyleColor();
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("The ground shows how fast karts drive on it: green full speed (100 %%), deep red the slowest, blue faster than a road. Alt: takes the painted surface off.");
                ImGui::PopStyleColor();
            };
            const float bw3 = (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
            if (g_gmode == 2) {
                // ---- Shapes: terrain placed like objects
                static const char* STIP[TS_KINDS] = {"A round hill. With a height under 0: a hollow.", "A raised flat area with rounded corners.",
                                                     "A long hill: its Length runs along it, its Width across it.", "A long dip with a flat bed: a way cut into the ground.",
                                                     "A bowl with a raised rim.", "A hill in level steps."};
                for (int k = 0; k < TS_KINDS; k++) {
                    if (k % 3) ImGui::SameLine();
                    const bool on = g_ts_place == k;
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(TERRAIN_NAMES[k], ImVec2(bw3, 0))) g_ts_place = on ? -1 : k;
                    if (on) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", STIP[k]);
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                if (g_ts_place >= 0) ImGui::TextWrapped("Click in the view to put the %s there. Keep the button down and drag to size it. Esc: not now.", TERRAIN_NAMES[g_ts_place]);
                else ImGui::TextWrapped("Pick one, then click in the view. Click a placed one to change it.");
                ImGui::PopStyleColor();
                const int nts = (int)E.trk.terrain.size();
                if (nts) {
                    ImGui::BeginChild("##tslist", ImVec2(0, std::min(nts, 5) * ImGui::GetTextLineHeightWithSpacing() + 10), ImGuiChildFlags_Borders);
                    for (int k = 0; k < nts; k++) {
                        const TerrainShape& t = E.trk.terrain[k];
                        char lb[96]; snprintf(lb, sizeof lb, "%s %d  (%.0f x %.0f, %s%.0f)##ts%d", TERRAIN_NAMES[t.kind], k + 1, t.width, t.length, t.height >= 0 ? "up " : "down ", fabsf(t.height), k);
                        if (ImGui::Selectable(lb, g_ts_sel == k, ImGuiSelectableFlags_AllowDoubleClick)) {
                            g_ts_sel = k; g_ts_place = -1;
                            if (ImGui::IsMouseDoubleClicked(0)) { float y = 0; g_ground.at(t.x, t.z, &y); focus_on(V3{t.x, y, t.z}, std::max(t.width, t.length) * 0.9f + 40); }
                        }
                    }
                    ImGui::EndChild();
                }
                if (g_ts_sel >= nts) g_ts_sel = -1;
                if (g_ts_sel >= 0) {
                    TerrainShape& t = E.trk.terrain[g_ts_sel];
                    TerrainShape ed = t; bool act = false, del = false, dup = false;
                    ImGui::SeparatorText(TERRAIN_NAMES[t.kind]);
                    ImGui::PushItemWidth(-ImGui::CalcTextSize("Flat floor  ").x);
                    ImGui::Combo("Kind", &ed.kind, "Hill\0Plateau\0Ridge\0Valley\0Crater\0Terraces\0"); act |= ed.kind != t.kind;
                    ImGui::DragFloat("Width", &ed.width, 1.0f, TERRAIN_SIZE_MIN, TERRAIN_SIZE_MAX, "%.0f"); act |= ImGui::IsItemActivated();
                    ImGui::DragFloat("Length", &ed.length, 1.0f, TERRAIN_SIZE_MIN, TERRAIN_SIZE_MAX, "%.0f"); act |= ImGui::IsItemActivated();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its size along its own direction (Rotation turns it).");
                    ImGui::DragFloat("Height", &ed.height, 0.25f, -TERRAIN_HEIGHT_MAX, TERRAIN_HEIGHT_MAX, "%.1f"); act |= ImGui::IsItemActivated();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Over 0: it rises. Under 0: it cuts into the ground.");
                    if (ed.kind == TS_TERRACES) { ImGui::SliderInt("Steps", &ed.steps, TERRAIN_STEPS_MIN, TERRAIN_STEPS_MAX); act |= ImGui::IsItemActivated(); }
                    else {
                        ImGui::SliderFloat(ed.kind == TS_CRATER ? "Flat floor" : ed.kind == TS_VALLEY ? "Flat bed" : "Flat top", &ed.top, 0.0f, 57.0f / 64, "%.2f"); act |= ImGui::IsItemActivated();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of it is level: 0 a rounded top, more a wide flat one with steeper sides.");
                    }
                    ImGui::SliderFloat("Rotation", &ed.yaw, -180.0f, 180.0f, "%.0f deg"); act |= ImGui::IsItemActivated();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Turns it (in the view: the orange ring, or Q / E).");
                    ImGui::PopItemWidth();
                    if (!au) {
                        const bool g0 = ed.ground; ImGui::Checkbox("Has its own ground", &ed.ground); act |= g0 != ed.ground;
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: ground is put down under the whole shape.\nOff: it only shapes ground you placed otherwise.");
                    }
                    if (ImGui::Button("Copy it", ImVec2(bw3 * 1.5f, 0))) dup = true;
                    ImGui::SameLine();
                    if (ImGui::Button("Delete", ImVec2(-1, 0))) del = true;
                    if (act || dup || del) E.snapshot();
                    terrain_snap(ed);
                    if (!shape_same(ed, t)) { t = ed; E.changed(); }
                    if (dup) { TerrainShape n2 = E.trk.terrain[g_ts_sel]; n2.x += 20; n2.z += 20; terrain_snap(n2); E.trk.terrain.push_back(n2); g_ts_sel = (int)E.trk.terrain.size() - 1; E.changed(); }
                    else if (del) { E.trk.terrain.erase(E.trk.terrain.begin() + g_ts_sel); g_ts_sel = -1; g_ts_drag = 0; E.changed(); }
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("In the view: drag the middle to move it, the white dots to size it, the orange ring to turn it, the blue dot for its height. Q / E turn, Delete removes, Ctrl+C / Ctrl+V copy.");
                    ImGui::PopStyleColor();
                }
                if (au && nts) ImGui::TextDisabled("They shape the ground all round the track.");
            }
            else if (!g_ground.on && au) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Turn on \"Hills and grass around\" to shape and paint the ground."); ImGui::PopStyleColor(); }
            else if (g_gmode == 1) {
                // ---- Area: over a rectangle, circle or outline at once
                static const char* SH[3] = {"Rectangle", "Circle", "Outline"};
                for (int k = 0; k < 3; k++) {
                    if (k) ImGui::SameLine();
                    const bool on = g_area.shape == k;
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(SH[k], ImVec2(bw3, 0))) { g_area.shape = k; g_area.p.clear(); g_area_drag = false; }
                    if (on) ImGui::PopStyleColor();
                }
                ImGui::Dummy(ImVec2(0, 2));
                static const int ACTS[8] = {GA_PLACE, GA_REMOVE, GA_SCENERY, GA_GRID, GA_FLATTEN, GA_PAINT, GA_SURFACE, GA_ERASE};
                static const char* AN[8] = {"Place", "Remove", "Scenery", "Grid size", "Flatten", "Texture", "Surface", "Erase edits"};
                static const char* AT[8] = {"Puts ground down over the whole area.", "Takes the ground away over the whole area.",
                                            "Makes the placed ground in the area scenery: seen, but no collision (saves Collision memory).\nDrawn dark here, never in the game. Alt: driven on again.",
                                            "Changes the size of the placed ground's squares (5, 10 or 20) in the area.",
                                            "Brings the whole area to one height.", "Paints the whole area with a texture.",
                                            "Paints how karts drive on the area: one of the game's surfaces or your own (Custom).",
                                            "Puts the ground in the area back as it was made (heights, textures and surfaces)."};
                const int k0 = au ? 4 : 0;
                if (au && (g_area_act == GA_PLACE || g_area_act == GA_REMOVE || g_area_act == GA_SCENERY || g_area_act == GA_GRID)) g_area_act = GA_FLATTEN;
                for (int k = k0; k < 8; k++) {
                    if ((k - k0) % 3) ImGui::SameLine();
                    const bool on = g_area_act == ACTS[k];
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(AN[k], ImVec2(bw3, 0))) g_area_act = ACTS[k];
                    if (on) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", AT[k]);
                }
                {
                    ImGui::Checkbox("Show border##ar", &g_ground_wire);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "The ground's triangles as lines, drawn through the roads and everything else\n(where the ground lies under a road, and how its corners join the road's edge).");
                }
                if (g_area_act == GA_FLATTEN) {
                    ImGui::Checkbox("To a set height", &g_area_fixed);
                    if (g_area_fixed) { ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gah", &g_area_h, -60, 200, "height %.0f"); }
                    else ImGui::TextDisabled("To the height where the area starts.");
                }
                if (g_area_act == GA_PAINT) paint_list("##ptex3", 200);
                if (g_area_act == GA_SURFACE) surface_list("##gsurf3");
                if (g_area_act == GA_GRID) grid_list();
                if (g_area_act == GA_PLACE) size_slider("##gsz3");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped(g_area.shape == GA_OUTLINE ? "Click the outline's points in the view. A double click, Enter or a click on the first point closes it. Esc: start over."
                                   : g_area.shape == GA_CIRCLE ? "Drag in the view: from the circle's middle out to its edge." : "Drag in the view: from one corner to the opposite one.");
                ImGui::PopStyleColor();
                if (g_area.shape == GA_OUTLINE && !g_area.p.empty()) {
                    ImGui::Text("%d points", (int)g_area.p.size());
                    if (g_area.p.size() >= 3) { ImGui::SameLine(); if (ImGui::SmallButton("Close it")) area_apply(); }
                    ImGui::SameLine(); if (ImGui::SmallButton("Start over")) g_area.p.clear();
                }
            }
            else if (g_gmode == 4) {
                // ---- Paths: painted on the ground
                const bool has = g_pth_sel >= 0 && g_pth_sel < (int)E.trk.ground_paths.size();
                if (!has) g_pth_sel = -1;
                if (!g_ground.on) ImGui::TextWrapped("There is no ground to paint on yet.");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Drag over the ground to paint a path along your line. Click a path to pick it: drag its points (Alt+click takes one out); Delete takes it away.");
                ImGui::PopStyleColor();
                if (g_pth_new.tex.empty()) g_pth_new.tex = TRAIL_TEX;
                GroundPath& P = has ? E.trk.ground_paths[g_pth_sel] : g_pth_new;
                const GroundPath old = P;
                bool ch = false, act = false;
                ImGui::SeparatorText(has ? "The picked path" : "New paths");
                ImGui::TextUnformatted("Texture");
                std::string tx = P.tex;
                if (texture_picker("##pthtex", tx, TRAIL_TEX)) { P.tex = tx.empty() ? std::string(TRAIL_TEX) : tx; ch = act = true; }
                ImGui::TextUnformatted("Width"); ImGui::SetNextItemWidth(-1);
                ch |= ImGui::SliderFloat("##pthw", &P.width, PATH_W_MIN, 40, "%.1f"); act |= ImGui::IsItemActivated();
                ImGui::TextUnformatted("Soft edges"); ImGui::SetNextItemWidth(-1);
                ch |= ImGui::SliderFloat("##pths", &P.soft, 0, 1, "%.2f"); act |= ImGui::IsItemActivated();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of each side fades into the ground (0: a hard edge; 1: it fades from the middle).\nThe ends fade the same way.");
                {   float sz[2] = {P.tile_ln ? P.tile : P.tile_w, P.tile};   // (UX 13: across / along, chained)
                    if (tex_size_edit("Texture size (units a repeat)", sz, &P.tile_ln, PATH_T_MIN, 60, true)) { P.tile_w = sz[0]; P.tile = sz[1]; if (has) ch = true; } }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How long one copy of the texture is across (Width) and along (Length) the path.");
                if (ImGui::Checkbox("Racers drive on it as on its texture", &P.surface)) ch = act = true;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: the ground's squares whose middle the path covers drive like its texture:\na road or trail texture like that road (faster than grass), the others like grass.\nOff: only its look.");
                if (has && act) { const GroundPath now = P; P = old; E.snapshot(); E.redo.clear(); E.trk.ground_paths[g_pth_sel] = now; }
                if (has && ch) { path_tidy(E.trk.ground_paths[g_pth_sel]); E.ground_rev++; E.dirty = true; }
                if (has) {
                    if (ImGui::Button("Delete path")) {
                        E.snapshot(); E.redo.clear(); E.trk.ground_paths.erase(E.trk.ground_paths.begin() + g_pth_sel); g_pth_sel = -1; g_pth_pt = -1;
                        E.ground_rev++; E.dirty = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Paint a new one")) g_pth_sel = -1;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Nothing picked: the settings above are for the next path you paint.");
                }
                if (!E.trk.ground_paths.empty()) {
                    ImGui::SeparatorText("Paths");
                    std::vector<std::array<double, 2>> c;
                    for (int k = 0; k < (int)E.trk.ground_paths.size(); k++) {
                        const GroundPath& q = E.trk.ground_paths[k];
                        path_line(q, c);
                        double len = 0; for (size_t i = 1; i < c.size(); i++) len += std::hypot(c[i][0] - c[i - 1][0], c[i][1] - c[i - 1][1]);
                        const size_t cp = q.tex.rfind(':');
                        char b[200]; snprintf(b, sizeof b, "%d  %s, %.1f wide, %.0f long##pth%d", k + 1, (cp == std::string::npos ? q.tex : q.tex.substr(cp + 1)).c_str(), q.width, len, k);
                        if (ImGui::Selectable(b, k == g_pth_sel)) g_pth_sel = k;
                    }
                }
            }
            else if (g_gmode == 3) {
                // ---- Stitch: join placed ground to the roads' edges, or unstitch it
                if (au) ImGui::TextWrapped("Stitching is for ground placed by hand: turn the automatic ground off (above) and place ground first.");
                else {
                    if (g_gb != GB_STITCH && g_gb != GB_UNSTITCH) g_gb = GB_STITCH;
                    static const char* SN[2] = {"Stitch##stb", "Unstitch##stb"};   // (## : the mode button above is "Stitch" too)
                    static const char* ST[2] = {"Joins the ground under the brush to the road's edge: the squares between are filled in and\nthe corners on the road are moved onto its edge, so no gap or slit is left.",
                                                "The ground under the brush stops being joined and is no longer kept under the road: it\nlies at the road's edge height over the road, and the brushes (Raise, Flatten, Path ...)\nshape it there - a path crossing the road, a bump or a deck over it. Racers drive on it."};
                    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
                    for (int k = 0; k < 2; k++) {
                        if (k) ImGui::SameLine();
                        const int kd = k ? GB_UNSTITCH : GB_STITCH;
                        const bool on = g_gb == kd;
                        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                        if (ImGui::Button(SN[k], ImVec2(bw, 0))) g_gb = kd;
                        if (on) ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", ST[k]);
                    }
                    ImGui::TextUnformatted("Brush size  [ ]"); ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gsr", &g_gb_r, 2, 400, "%.0f", ImGuiSliderFlags_Logarithmic);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("Drag over the ground. Alt: the other one. Stitched squares are outlined green, unstitched ones orange.");
                    ImGui::PopStyleColor();
                    ImGui::Text("%d stitched, %d unstitched", (int)E.trk.ground_edits.join.size(), (int)E.trk.ground_edits.free.size());
                }
            }
            else {
                // ---- Brush
                static const int KINDS[14] = {GB_PLACE, GB_REMOVE, GB_SCENERY, GB_GRID, GB_RAISE, GB_LOWER, GB_FLATTEN, GB_SMOOTH, GB_ROUGHEN, GB_PATH, GB_RAMP, GB_PAINT, GB_SURFACE, GB_ERASE};
                static const char* NAMES[14] = {"Place", "Remove", "Scenery", "Grid size", "Raise", "Lower", "Flatten", "Smooth", "Roughen", "Path", "Ramp", "Texture", "Surface", "Erase edits"};
                static const char* TIPS[14] = {"Puts ground down under the brush (where there is none yet).", "Takes the ground away under the brush.",
                                               "Makes placed ground scenery: seen, but no collision (saves Collision memory).\nDrawn dark here, never in the game. Alt: driven on again.",
                                               "Changes the size of placed ground's squares (5, 10 or 20) where you paint.",
                                               "Lifts the ground under the brush (hold the button longer for more).", "Lowers the ground under the brush.",
                                               "Brings the ground to one height: where the stroke starts, or a set height.", "Evens out bumps and steps.",
                                               "Natural bumps: the longer you hold, the rougher.",
                                               "Drag along the way racers should take: the ground becomes level from side to side\nand keeps its slope along the way.",
                                               "Drag from one spot to another: an even slope between the two heights.",
                                               "Paints the ground with a texture. Racers drive on a road texture as on that road, on the others as on grass.",
                                               "Paints how karts drive on the ground: one of the game's surfaces or your own (Custom).\nThe ground shows the speed: green full speed, deep red the slowest.",
                                               "Puts the ground back as it was made (heights, textures and surfaces) under the brush."};
                const int k0 = au ? 4 : 0;
                if (au && (g_gb == GB_PLACE || g_gb == GB_REMOVE || g_gb == GB_SCENERY || g_gb == GB_GRID)) g_gb = GB_RAISE;
                for (int k = k0; k < 14; k++) {
                    if ((k - k0) % 3) ImGui::SameLine();
                    const bool on = g_gb == KINDS[k];
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(NAMES[k], ImVec2(bw3, 0))) g_gb = KINDS[k];
                    if (on) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TIPS[k]);
                }
                {   // (every brush: it stays on while the tool is open)
                    ImGui::Checkbox("Show border##br", &g_ground_wire);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "The ground's triangles as lines, drawn through the roads and everything else\n(where the ground lies under a road, and how its corners join the road's edge).");
                }
                const bool strip = g_gb == GB_PATH || g_gb == GB_RAMP, strength = g_gb <= GB_SMOOTH || g_gb == GB_ROUGHEN;
                ImGui::TextUnformatted(strip ? "Width to each side  [ ]" : "Brush size  [ ]"); ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gbr", &g_gb_r, 2, 400, "%.0f", ImGuiSliderFlags_Logarithmic);
                if (strength) { ImGui::TextUnformatted("Strength  Shift+[ ], 1..0"); ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gbs", &g_gb_speed, 5, 100, "%.0f"); }
                if (strength || strip) {
                    ImGui::TextUnformatted("Edge"); ImGui::SetNextItemWidth(-1);
                    ImGui::SliderFloat("##gbh", &g_gb_hard, 0.0f, 1.0f, g_gb_hard < 0.2f ? "soft" : g_gb_hard > 0.8f ? "hard" : "%.1f");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Soft: the brush fades out from its middle.\nHard: full strength nearly to its edge (steps, banks, sharp-sided paths).");
                }
                if (g_gb == GB_ROUGHEN) { ImGui::TextUnformatted("Bump size"); ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gbb", &g_gb_bump, 8, 200, "%.0f", ImGuiSliderFlags_Logarithmic); }
                if (strip) {
                    if (!au) { ImGui::Checkbox("Also lay ground where there is none", &g_path_lay); }
                    ImGui::Checkbox("Paint it", &g_path_paint);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paints the level part with the texture picked below (a dirt track, a stone road ...).");
                    if (g_path_paint) paint_list("##ptex2", 170);
                    ImGui::TextDisabled(g_gb == GB_PATH ? "Drag along the way racers should take." : "Drag from where it starts to where it ends.");
                }
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("[ ] size, Shift+[ ] or 1-0 strength, Alt+right drag: size. Hold Alt: the opposite. Alt+click: pick.");
                ImGui::PopStyleColor();
                if (g_gb == GB_FLATTEN) {
                    ImGui::Checkbox("To a set height", &g_gb_fixed);
                    if (g_gb_fixed) { ImGui::SetNextItemWidth(-1); ImGui::SliderFloat("##gbt", &g_gb_target, -60, 200, "height %.0f"); }
                    else ImGui::TextDisabled("To the height where the stroke starts.");
                }
                if (g_gb == GB_PAINT) paint_list("##ptex", 230);
                if (g_gb == GB_SURFACE) surface_list("##gsurf2");
                if (g_gb == GB_GRID) grid_list();
                if (g_gb == GB_PLACE) size_slider("##gsz1");
            }
            if (g_ground.on || !au) {
                ImGui::Dummy(ImVec2(0, 4));
                if (ImGui::CollapsingHeader("Textures by rule")) {
                    Track& TR = E.trk;
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("The ground takes a texture by itself where a rule holds, and follows the ground as you reshape it. The first rule in the list that holds wins; what you paint by hand wins over every rule.");
                    ImGui::PopStyleColor();
                    static const char* WHEN[3] = {"Steeper than", "Higher than", "Lower than"};
                    int del = -1, up = -1;
                    for (int k = 0; k < (int)TR.ground_rules.size(); k++) {
                        GroundRule& r = TR.ground_rules[k];
                        ImGui::PushID(k);
                        const GLuint t = tex_of(look_png(r.tex));
                        if (t) { ImGui::Image((ImTextureID)(intptr_t)t, ImVec2(24, 24)); ImGui::SameLine(); }
                        std::string lab = r.tex; for (const PaintTex& p : paint_textures()) if (p.tex == r.tex) lab = p.label;
                        ImGui::AlignTextToFramePadding(); ImGui::Text("%d. %s", k + 1, lab.c_str());
                        ImGui::SetNextItemWidth(bw3 * 1.35f);
                        if (ImGui::BeginCombo("##when", WHEN[std::clamp(r.when, 0, 2)])) {
                            for (int q = 0; q < 3; q++)
                                if (ImGui::Selectable(WHEN[q], q == r.when) && q != r.when) { E.snapshot(); r.when = q; r.value = q == 0 ? 20.0f : q == 1 ? 30.0f : 0.0f; E.ground_rev++; E.dirty = true; }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                        float v = r.value;
                        if (r.when == 0) ImGui::SliderFloat("##val", &v, 1, 80, "%.0f degrees"); else ImGui::SliderFloat("##val", &v, -60, 250, "height %.0f");
                        if (ImGui::IsItemActivated()) E.snapshot();
                        if (v != r.value) { r.value = v; E.ground_rev++; E.dirty = true; }
                        if (k > 0) { if (ImGui::SmallButton("Move up")) up = k; ImGui::SameLine(); }
                        if (ImGui::SmallButton("Remove this rule")) del = k;
                        ImGui::PopID();
                        ImGui::Separator();
                    }
                    if (up > 0) { E.snapshot(); std::swap(TR.ground_rules[up], TR.ground_rules[up - 1]); E.ground_rev++; E.dirty = true; }
                    if (del >= 0) { E.snapshot(); TR.ground_rules.erase(TR.ground_rules.begin() + del); E.ground_rev++; E.dirty = true; }
                    if (ImGui::Button("Add a rule for the texture picked below", ImVec2(-1, 0)) && !g_gb_tex.empty()) {
                        E.snapshot(); GroundRule r; r.tex = g_gb_tex; r.when = 0; r.value = 20; TR.ground_rules.push_back(r); E.ground_rev++; E.dirty = true;
                    }
                    paint_list("##ptexr", 150);
                    bool so = TR.ground_soft;
                    if (ImGui::Checkbox("Soft edges between textures", &so)) { E.snapshot(); TR.ground_soft = so; E.ground_rev++; E.dirty = true; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A texture fades into the ground beside it over one cell of the ground's grid, in place of square steps\n(painted textures and textures by rule alike). On a finer Ground grid the fade is shorter.\nReal models (below) shows it here.");
                }
                ImGui::TextWrapped("Ctrl+Z undoes a stroke.");
                const GroundEdits& ge = E.trk.ground_edits;
                if (!ge.back.empty()) ImGui::TextDisabled("%d of %d placed cells are backdrop", (int)ge.back.size(), (int)ge.cells.size());
                if (!ge.empty()) {
                    ImGui::TextDisabled("%d heights changed, %d cells painted", (int)(ge.raise.size() + ge.level.size()), (int)ge.paint.size());
                    if (ImGui::Button("Reset the ground")) { E.snapshot(); E.trk.ground_edits = GroundEdits(); E.ground_rev++; E.dirty = true; E.redo.clear(); }
                }
            }
        } else if (tool == 6) {
            // the sky, light, fog and music (trackbuild.mood; the descriptor's music)
            Track& T = E.trk;
            float mv[8][4]; mood_now(T, mv);
            ImGui::SeparatorText("Sky, light and fog");
            ImGui::TextUnformatted("Like a track of the game"); ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##like", mood_name(T.atmos.like, "Default (Suburbs, a longer view)"))) {
                if (ImGui::Selectable("Default (Suburbs, a longer view)", T.atmos.like.empty())) { E.snapshot(); T.atmos = Atmos{}; T.sky.clear(); T.music.clear(); E.dirty = true; }
                for (auto& l : MOOD_LEVELS)
                    if (ImGui::Selectable(l.name, T.atmos.like == l.key)) {
                        E.snapshot(); T.atmos = Atmos{}; T.atmos.like = l.key; T.music = l.music;
                        auto it = g_moods.find(l.key); T.sky = it != g_moods.end() && !it->second.sky.empty() ? l.key : "";
                        E.dirty = true;
                    }
                ImGui::EndCombo();
            }
            if (g_moods.empty()) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Get the game assets again (File > Game assets) to see the game's values here and the skies in the 3D view."); ImGui::PopStyleColor(); }
            const std::string sl = sky_level(T);
            ImGui::TextUnformatted("Sky"); ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##sky", mood_name(sl, "Suburbs"))) {
                for (auto& l : MOOD_LEVELS) {
                    auto it = g_moods.find(l.key);
                    if (!g_moods.empty() && (it == g_moods.end() || it->second.sky.empty())) continue;   // (Factory Interior has none)
                    if (std::string(l.key) == "r12_fgmsfactoryinterior") continue;
                    if (ImGui::Selectable(l.name, sl == l.key)) { E.snapshot(); T.sky = l.key; E.dirty = true; }
                }
                ImGui::EndCombo();
            }
            ImGui::TextUnformatted("Music"); ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##music", music_name(T.music))) {
                for (auto& l : MOOD_LEVELS) if (ImGui::Selectable(l.name, T.music == l.music)) { E.snapshot(); T.music = l.music; E.dirty = true; }
                ImGui::Separator();
                for (auto& a : ARENA_MUSIC) if (ImGui::Selectable(a[1], T.music == a[0])) { E.snapshot(); T.music = a[0]; E.dirty = true; }
                ImGui::EndCombo();
            }
            auto set = [&](int k) { E.dirty = true; T.atmos.has[k] = true; memcpy(T.atmos.v[k], mv[k], sizeof mv[k]); };
            auto colour = [&](const char* label, const char* id, int k) {
                ImGui::TextUnformatted(label); ImGui::SetNextItemWidth(-1);
                if (ImGui::ColorEdit3(id, &mv[k][1], ImGuiColorEditFlags_Float)) set(k);
                if (ImGui::IsItemActivated()) E.snapshot();
            };
            auto num = [&](const char* label, const char* id, int k, float lo, float hi, const char* fmt) {
                ImGui::TextUnformatted(label); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat(id, &mv[k][0], lo, hi, fmt)) set(k);
                if (ImGui::IsItemActivated()) E.snapshot();
            };
            ImGui::Dummy(ImVec2(0, 4));
            colour("Fog colour", "##fogc", 0);
            num("The fog starts at", "##fogs", 1, 0, 3000, "%.0f");
            num("Full fog at", "##foge", 2, 50, 5000, "%.0f");
            num("View distance", "##far", 3, 100, 5000, "%.0f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game draws nothing farther away than this.");
            colour("Light in the shade", "##amb", 4);
            colour("Sunlight", "##sun", 5);
            num("Glow", "##glow", 7, 0, 1, "%.2f");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's bloom: how much bright parts glow.");
            bool own = false; for (bool h : T.atmos.has) own |= h;
            ImGui::BeginDisabled(!own);
            if (ImGui::Button(T.atmos.like.empty() ? "Back to the default values" : "Back to that track's values", ImVec2(-1, 28))) { E.snapshot(); for (bool& h : T.atmos.has) h = false; E.dirty = true; }
            ImGui::EndDisabled();
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Real models shows the sky and fog.");
            ImGui::PopStyleColor();
        } else if (tool == 8) {
            // AI: how the computer racers drive the track; Respawn: where racers come back (user 2026-12-08: "Split up AI Tab
            // to have more tabs on the top ... AI | Respawn", "Reduce the amount of text", "Remove Warnings section in AI tab")
            int at = g_ai_tab;
            if (ImGui::BeginTabBar("##aitabs")) {
                if (ImGui::BeginTabItem("AI", nullptr, g_ai_tab_want == 0 ? ImGuiTabItemFlags_SetSelected : 0)) { at = 0; ImGui::EndTabItem(); }
                if (ImGui::BeginTabItem("Respawn", nullptr, g_ai_tab_want == 1 ? ImGuiTabItemFlags_SetSelected : 0)) { at = 1; ImGui::EndTabItem(); }
                g_ai_tab_want = -1;
                ImGui::EndTabBar();
            }
            g_ai_tab = at;
            auto dim = [](const char* s) { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); ImGui::TextWrapped("%s", s); ImGui::PopStyleColor(); };
            auto yfield = [&](const char* lab, const char* id, float* v, float speed, float lo, float hi, const char* fmt) {
                ImGui::TextUnformatted(lab); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
                const bool ch = ImGui::DragFloat(id, v, speed, lo, hi, fmt);
                if (ImGui::IsItemActivated()) E.snapshot();
                return ch;
            };
            if (g_ai_tab == 0) {
                ImGui::SeparatorText("Show");
                ImGui::Checkbox("Corner sharpness", &g_ai_curv);
                ImGui::Checkbox("Branch odds", &g_ai_odds);
                if (ImGui::Checkbox("Racing line in all tools", &g_view.racing)) E.geo_dirty = true;
                ImGui::SeparatorText("Catch-up");
                auto slid = [&](const char* lab, const char* id, float* v) {
                    ImGui::TextUnformatted(lab); ImGui::SameLine(80); ImGui::SetNextItemWidth(-1);
                    float x = *v; const bool ch = ImGui::SliderFloat(id, &x, 0, 3, "%.2f x");
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ch) { *v = x; E.dirty = true; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("1 = the game's usual. Swamp: 0.25.");
                };
                slid("Behind", "##aicu", &E.trk.ai_catchup);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much racers speed up when behind. 1 = the game's usual.");
                slid("Ahead", "##aircu", &E.trk.ai_reverse);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much racers slow down when ahead. 1 = the game's usual.");
                ImGui::BeginDisabled(E.trk.ai_catchup == 1 && E.trk.ai_reverse == 1);
                if (ImGui::Button("Game default", ImVec2(-1, 26))) { E.snapshot(); E.trk.ai_catchup = E.trk.ai_reverse = 1; E.dirty = true; }
                ImGui::EndDisabled();
                ImGui::SeparatorText("Branches");
                {
                    const auto brs = E.net.branches(); int nb = 0;
                    for (const Branch& br : brs) {
                        if (br.r < 0 || br.r >= (int)E.net.R.size()) continue;
                        const int ri = E.net.R[br.r].index; if (ri < 0 || ri >= (int)E.trk.roads.size()) continue;
                        Road& A = E.trk.roads[ri]; nb++;
                        ImGui::PushID(ri);
                        ImGui::Text("Road %d (%.0f long)", ri + 1, E.net.R[br.r].length);
                        if (ai_odds_ui(A.ai)) E.changed();
                        ImGui::PopID();
                    }
                    if (!nb) dim("None.");
                }
                ImGui::SeparatorText("Splits");             // (UX 13: "split the racing line ... set the chances on which way the Bot goes";
                {                                           //  user 2026-12-08: its settings when its point is picked in the view)
                    const RoadN* RA = nullptr; for (const RoadN& A : E.net.R) if ((A.race || A.hidden) && A.n >= 2) { RA = &A; break; }
                    auto near_k = [&](const V3& p, float* dist) { int bi = 0; float bd = 1e30f; for (int i = 0; i < RA->n; i++) { const float d = hypotf(RA->c[i].x - p.x, RA->c[i].z - p.z); if (d < bd) { bd = d; bi = i; } } if (dist) *dist = bd; return bi; };
                    const int k = g_sp_sel;
                    if (k >= 0 && k < (int)E.trk.racing_splits.size() && !g_sp_new) {
                        Track::RaceSplit& sp = E.trk.racing_splits[k];
                        ImGui::PushID(7000 + k);
                        char hd[96];
                        if (g_sp_pt == 0) snprintf(hd, sizeof hd, "Split %d: its split point", k + 1);
                        else if (g_sp_pt + 1 == (int)sp.pts.size()) snprintf(hd, sizeof hd, "Split %d: where it joins", k + 1);
                        else if (g_sp_pt > 0) snprintf(hd, sizeof hd, "Split %d: point %d", k + 1, g_sp_pt + 1);
                        else snprintf(hd, sizeof hd, "Split %d", k + 1);
                        ImGui::TextColored(ImVec4(0.85f, 0.55f, 1.0f, 1), "%s", hd);
                        if (rl_grouped()) { ImGui::SeparatorText((std::to_string(g_grp.size()) + " points").c_str()); dim("Ctrl+click a point to add or drop it. Y and Looseness go to all of them."); }
                        ImGui::TextUnformatted("Computer racers take it"); ImGui::SetNextItemWidth(-1);
                        bool len = sp.odds < 0; int v = len ? 40 : sp.odds;
                        ImGui::BeginDisabled(len);
                        if (ImGui::SliderInt("##spodds", &v, 0, 100, "%d %%")) { sp.odds = v; E.dirty = true; }
                        if (ImGui::IsItemActivated()) E.snapshot();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("How often a computer racer takes this split instead of the way it leaves.");
                        ImGui::EndDisabled();
                        if (ImGui::Checkbox("By its length", &len)) { E.snapshot(); sp.odds = len ? -1 : 40; E.dirty = true; }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's own choice: the shorter way is taken more often.");
                        if (g_sp_pt >= 0 && g_sp_pt < (int)sp.pts.size()) {   // (the picked point's looseness, as the racing line's)
                            sp.loose.resize(sp.pts.size(), 0.0f);
                            ImGui::TextUnformatted("Looseness"); ImGui::SetNextItemWidth(-1);
                            float lv = sp.loose[g_sp_pt]; const bool mixed = rl_group_mixed();
                            if (ImGui::SliderFloat("##sploose", &lv, 0.0f, 30.0f, mixed ? "mixed (%.0f)" : lv > 0 ? "%.0f each side" : "on the line")) rl_group_loose(lv);
                            if (ImGui::IsItemActivated()) E.snapshot();
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far each side of the split the computer racers may drive at this point.");
                            if (ImGui::Button("Same for the whole split", ImVec2(-1, 24))) { E.snapshot(); const float v = sp.loose[g_sp_pt]; for (float& q : sp.loose) q = v; E.dirty = true; }
                        }
                        float d0 = 1e9f, d1 = 1e9f;
                        if (RA && sp.pts.size() >= 2) { near_k(sp.pts.front(), &d0); near_k(sp.pts.back(), &d1); }
                        if (RA && sp.pts.size() >= 2 && d0 < 6.0f && d1 < 6.0f) {   // (both ends on the racing line: the checks below;
                            const int i0 = near_k(sp.pts.front(), nullptr), i1 = near_k(sp.pts.back(), nullptr), span = ((i1 - i0) % RA->n + RA->n) % RA->n;   //  a checkpoint on the part it goes round: missed by whoever takes it)
                            if (span > RA->n / 2) ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.2f, 1), "It goes round more than half the lap: draw it from its split point in the racing direction.");
                            int cpn = 0;
                            for (const Obj& o : E.trk.objects) {
                                if (o.type != "checkpoint" && o.type != "finish") continue;
                                if (o.type == "checkpoint") cpn++;
                                const int icb = near_k(V3{o.x, o.y, o.z}, nullptr);
                                const int ic = ((icb - i0) % RA->n + RA->n) % RA->n;
                                const std::string nm = o.type == "finish" ? "The finish line" : "Checkpoint " + std::to_string(cpn);
                                if (ic > 0 && ic < span && span <= RA->n / 2)
                                    ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1), "%s is on the part it goes round: racers who take it miss it.", nm.c_str());
                                const float lead = RA->length > 0 && (int)RA->arc.size() == RA->n ? fmodf(RA->arc[i0] - RA->arc[icb] + RA->length, RA->length) : 1e9f;   // (the AI plans its way at each checkpoint: trackbuild AI_PLAN_LEAD)
                                const float past = RA->length > 0 && (int)RA->arc.size() == RA->n ? fmodf(RA->arc[icb] - RA->arc[i1] + RA->length, RA->length) : 1e9f;
                                if (span <= RA->n / 2 && past < 60.0f)   // (the plan to it ends before the merge: trackbuild AI_MERGE_PAST)
                                    ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1), "%s is only %.0f past where it joins: the computer racers never take it (keep it 60 or more past).", nm.c_str(), past);
                                if (span <= RA->n / 2 && lead < 250.0f)
                                    ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.2f, 1), "%s is only %.0f before the split point: the computer racers may not take it (keep the split point 250 past it).", nm.c_str(), lead);
                            }
                        } else if (sp.pts.size() >= 2) dim("It leaves or joins another split.");
                        if (rl_grouped()) { if (ImGui::Button("Remove points", ImVec2(-1, 26))) rl_delete(); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Removes the picked points (a split's ends stay)."); }
                        else if (g_sp_pt > 0 && g_sp_pt + 1 < (int)sp.pts.size() && ImGui::Button("Remove point", ImVec2(-1, 26))) sp_delete();
                        else if (ImGui::Button("Delete split", ImVec2(-1, 26))) { E.snapshot(); E.trk.racing_splits.erase(E.trk.racing_splits.begin() + k); g_sp_sel = -1; g_sp_pt = -1; E.changed(); }
                        ImGui::PopID();
                        ImGui::Separator();
                    }
                    if (g_sp_new) {
                        dim(g_sp_newp.empty() ? "Click on the racing line (or a split) where the new split leaves it." : "Click where racers drive (or not at all), then on the racing line where it joins again. Enter: the nearest place. Esc: stop.");
                        if (ImGui::Button("Stop drawing", ImVec2(-1, 26))) { g_sp_new = false; g_sp_newp.clear(); }
                    } else {
                        ImGui::BeginDisabled(!RA);
                        if (ImGui::Button("Draw a split", ImVec2(-1, 28))) { g_sp_new = true; g_sp_newp.clear(); g_rl_new = false; g_sp_sel = -1; g_status = "Click on the racing line (or a split) where the new split leaves it."; }
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("A second way for the computer racers: it leaves the racing line (or another split) at its split point\nand joins it again. Two points are enough; click its line to add more. Drag its points; Delete takes the picked one away.");
                        if (E.trk.racing_splits.empty()) dim("None.");
                        else if (k < 0) dim("Click a split's purple point in the view for its settings.");
                    }
                }
                ImGui::SeparatorText("Racing line");
                if (!E.net.R.empty() && (E.net.R[0].race || E.net.R[0].hidden)) {
                    const RoadN& A = E.net.R[0]; int sharp = 0, tight = 0;
                    for (int i = 0; i < A.n; i++) { const uint32_t c = ai_corner_col(A, i); sharp += c == 0xF04040FFu; tight += c == 0xF09030FFu; }
                    ImGui::Text("Lap %.0f", A.length); ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1), "Sharp %.0f", sharp * 6.0f); ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.2f, 1), "Tight %.0f", tight * 6.0f);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Units of the lap through sharp (red) and tight (orange) corners.");
                } else dim("No race route yet.");
                if (race_index(E.trk) >= 0) dim(E.trk.racing_line.empty() ? "Follows the road loop." : "Follows the road loop (the line drawn by hand is not used).");
                else if (g_rl_new) {                         // Draw a new racing line (the Pen, from nothing)
                    dim("Click points in driving order. Enter or the first point: close. Backspace: undo. Esc: stop.");
                    ImGui::Text("%d point%s", (int)g_rl_newp.size(), g_rl_newp.size() == 1 ? "" : "s");
                    ImGui::BeginDisabled(g_rl_newp.size() < 3);
                    if (ImGui::Button("Close the line", ImVec2(-1, 26))) rl_new_close();
                    ImGui::EndDisabled();
                    if (ImGui::Button("Stop", ImVec2(-1, 26))) { g_rl_new = false; g_rl_newp.clear(); }
                } else {
                    if (!hand_line(E.trk)) {
                        dim("Automatic: through the finish and the checkpoints.");
                        if (ImGui::Button("Edit by hand", ImVec2(-1, 26))) rl_start();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Starts from the line as it is now. Lead it through the finish and the checkpoints, in order.");
                    } else {
                        std::vector<V3>& Pn = E.trk.racing_line;
                        char t[96]; snprintf(t, sizeof t, "By hand: %d points.", (int)Pn.size()); dim(t);
                        if (g_rl_sel >= 0 && g_rl_sel < (int)Pn.size()) {
                            const bool grp = rl_grouped();
                            int ng = 1; if (grp) { ng = 0; for (const GPt& g : g_grp) if (g.s < 0) ng++; }   // (the racing line's points in it)
                            ImGui::SeparatorText(grp ? (std::to_string(g_grp.size()) + " points").c_str() : ("Point " + std::to_string(g_rl_sel + 1)).c_str());
                            if (grp) dim("Ctrl+click a point to add or drop it. Changes go to all of them.");
                            float y = Pn[g_rl_sel].y;
                            if (yfield("Y", "##rly", &y, 0.25f, -200.0f, 400.0f, "%.1f")) rl_group_y(y);
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip(grp ? "Point %d's height; the other picked points go up or down as much." : "The line lies on the highest surface up to 4 above this height\n(a bridge's height: over it; the ground's: under it).", g_rl_sel + 1);
                            {   // its looseness (user 2026-12-09: "a setting on the racing line which is like the "Width" option")
                                std::vector<float>& L = E.trk.racing_loose; L.resize(Pn.size(), 0.0f);
                                ImGui::TextUnformatted("Looseness"); ImGui::SetNextItemWidth(-1);
                                const bool mixed = rl_group_mixed();
                                float lv = L[g_rl_sel];
                                if (ImGui::SliderFloat("##rlloose", &lv, 0.0f, 30.0f, mixed ? "mixed (%.0f)" : lv > 0 ? "%.0f each side" : "on the line")) rl_group_loose(lv);
                                if (ImGui::IsItemActivated()) E.snapshot();
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How far each side of the line the computer racers may drive here\n(each one drifts its own way within it; between points it changes evenly).\nThe band round the line shows it. 0: on the line, as in the game.");
                                if (ImGui::Button("Same for every point", ImVec2(-1, 24))) { E.snapshot(); const float v = L[g_rl_sel]; for (float& q : L) q = v; E.dirty = true; }
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Gives every point of the racing line this looseness (the splits keep their own).");
                            }
                            ImGui::BeginDisabled((int)Pn.size() - ng < 3);
                            if (ImGui::Button(grp ? "Remove points" : "Remove point", ImVec2(-1, 26))) rl_delete();
                            ImGui::EndDisabled();
                            if ((int)Pn.size() - ng < 3 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("The line needs at least 3 points.");
                            ImGui::Separator();
                        }
                        if (ImGui::Button("Reverse direction", ImVec2(-1, 26))) rl_reverse();
                        if (ImGui::Button("Back to automatic", ImVec2(-1, 26))) rl_auto();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Removes the points drawn by hand (Ctrl+Z brings them back).");
                    }
                    if (ImGui::Button("New line (Pen)", ImVec2(-1, 26))) { g_rl_new = true; g_rl_newp.clear(); g_rl_sel = -1; g_status = "Click where racers drive, point after point. Click the first point (or Enter) to close the line."; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click points in driving order. The line in use stays until the new one is closed.");
                    if (hand_line(E.trk)) dim("Drag a point to move it, its arrows for Y / x / z. Click the line to add a point, Delete removes one.");
                }
            } else {
                // Respawn (user 2026-12-08: "Respawn points are annoying to deal with" - own points generated and moved by hand;
                // which surfaces update a racer's respawn, shown red and green in the collision view)
                dim("Racers who fall off come back at the last respawn point they passed.");
                ImGui::SeparatorText("Updates on");
                bool ch = false;
                ch |= ImGui::Checkbox("Road", &E.trk.resp_road); ImGui::SameLine();
                ch |= ImGui::Checkbox("Ground", &E.trk.resp_ground); ImGui::SameLine();
                ch |= ImGui::Checkbox("Objects", &E.trk.resp_obj);
                if (ch) { E.snapshot(); E.changed(); g_col.dirty = true; }
                ImGui::SetItemTooltip("The respawn point moves on only while the wheels are on a ticked surface.\nRoad: roads, verges, road pieces. Objects: models, scenery, shapes, houses.");
                const bool shown = g_col.show && g_col.tint == 3;
                if (ImGui::Button(shown ? "Hide red / green" : "Show red / green", ImVec2(-1, 26))) {
                    if (shown) g_col.show = false;
                    else { g_col.tint = 3; g_col.dirty = true; g_col.show = true; if (!col_current() && !g_build_job.running() && !E.has_errors()) start_check(); }
                }
                ImGui::SetItemTooltip("Green: driving there updates the respawn point. Red: it does not\n(an unticked surface, or jumps, gaps and water on the racing line).");
                std::vector<RespPt>& R = E.trk.respawn_points;
                ImGui::SeparatorText("Points");
                if (R.empty()) dim("The game's own (on the racing line).");
                else { char t[64]; snprintf(t, sizeof t, "%d own points.", (int)R.size()); dim(t); }
                ImGui::SetNextItemWidth(-1);
                ImGui::SliderFloat("##rpgap", &g_rp_gap, 15, 150, "Every %.0f units");
                if (ImGui::Button(R.empty() ? "Generate" : "Generate again", ImVec2(-1, 26))) rp_generate();
                ImGui::SetItemTooltip("Along the race route, facing the race's way. Skips gaps, lava, deep water,\nrespawn zones and pits. Ctrl+Z undoes it.");
                ImGui::Checkbox("Click to add points", &g_rp_add);
                ImGui::SetItemTooltip("A click places a point, facing the race's way. Esc: off.");
                if (g_rp_sel >= 0 && g_rp_sel < (int)R.size()) {
                    RespPt& q = R[g_rp_sel];
                    ImGui::SeparatorText(("Point " + std::to_string(g_rp_sel + 1)).c_str());
                    float y = q.y, yaw = q.yaw;
                    const bool c1 = yfield("Y", "##rpy", &y, 0.25f, -200.0f, 400.0f, "%.1f");
                    const bool c2 = yfield("Rotation", "##rpyaw", &yaw, 1.0f, -180.0f, 180.0f, "%.0f deg");
                    if (c1 || c2) { q.y = y; q.yaw = wrap180(yaw); E.changed(); g_col.dirty = true; }
                    if (ImGui::Button("Remove point", ImVec2(-1, 26))) rp_delete();
                    ImGui::Separator();
                }
                if (!R.empty()) {
                    if (ImGui::Button("Remove all", ImVec2(-1, 26))) { E.snapshot(); R.clear(); g_rp_sel = -1; E.changed(); g_col.dirty = true; }
                    ImGui::SetItemTooltip("Back to the game's own respawn points.");
                    dim("Drag a point to move it, its arrows for Y / x / z. Q / E turn it, Delete removes it.");
                }
            }
        } else if (obj_tool(tool)) {
            // objects of this tool: the list, New buttons, the picked one's settings
            auto mine = [&](const Obj& o) { return tool == 7 ? obj_group(o) == 4 : obj_group(o) != 4; };
            auto listed = [&](const Obj& o) {                // (Game models: the list follows the filter)
                if (!mine(o) || tool != 3 || g_gm_filter == 0) return mine(o);
                const int g = obj_group(o);
                return g_gm_filter == 1 ? g == 1 : g_gm_filter == 2 ? g == 2 : g_gm_filter == 3 ? (o.type == "boost" || o.type == "launch")
                     : g_gm_filter == 4 ? (o.type == "knight" || o.type == "creature") : g == 0;
            };
            if (tool == 3) {
                // Game models: ramps and shapes, items, boosts, creatures and the game's own models; a filter, a search, the pictures
                struct Builtin { std::string name, place; int grp; };   // (grp: the filter it is in)
                static std::vector<Builtin> BI;
                if (BI.empty()) {
                    for (int q = 0; q < PIECE_N; q++) BI.push_back({PIECE_KINDS[q].name, std::string("piece:") + PIECE_KINDS[q].key, 1});
                    for (auto& k : SHAPE_KINDS) BI.push_back({k[1], std::string("shape:") + k[0], 1});   // (basic shapes: user 2026-12-05)
                    BI.push_back({"Item box", "item", 2}); BI.push_back({"Item box row", "row", 2}); BI.push_back({"Potion", "potion", 2});
                    BI.push_back({"Speed pad", "boost", 3}); BI.push_back({"Launch pad", "launch", 3});
                    BI.push_back({"Knight", "knight", 4}); BI.push_back({"Troll", "creature:troll", 4}); BI.push_back({"Peasant", "creature:peasant", 4});
                    BI.push_back({"Giant frog", "creature:frog", 4}); BI.push_back({"Hammer knight", "creature:hammer", 4});
                    BI.push_back({"Text sign", "sign", 0}); BI.push_back({"Picture", "picture", 0});   // (user 2026-12-04: a picture its own entry)
                }
                std::vector<std::string> pc;                     // (the library's categories that can be placed)
                for (auto& c : g_cats) for (auto& a : g_assets) if (a.cat == c) { if (placeable(a)) pc.push_back(c); break; }
                static const char* FIXF[] = {"All", "Ramps and shapes", "Items", "Boosts", "Creatures"};
                const int NF = 5 + (int)pc.size();
                if (g_gm_filter < 0 || g_gm_filter >= NF) g_gm_filter = 0;
                auto fname = [&](int f) { return f < 5 ? std::string(FIXF[f]) : pc[f - 5]; };
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##gmf", fname(g_gm_filter).c_str(), ImGuiComboFlags_HeightLarge)) {
                    for (int f = 0; f < NF; f++) { if (f == 5) ImGui::Separator(); if (ImGui::Selectable(fname(f).c_str(), f == g_gm_filter)) g_gm_filter = f; }
                    ImGui::EndCombo();
                }
                ImGui::SetNextItemWidth(-96); ImGui::InputTextWithHint("##psearch", "Search", psearch, sizeof psearch);
                ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                if (ImGui::SliderFloat("##gmicon", &g_icon, 40, 160, "Size %.0f")) {}
                if (ImGui::IsItemDeactivatedAfterEdit()) settings_save();
                std::string q = psearch; std::transform(q.begin(), q.end(), q.begin(), ::tolower);
                auto found = [&](const std::string& nm) { if (q.empty()) return true; std::string n = nm; std::transform(n.begin(), n.end(), n.begin(), ::tolower); return n.find(q) != std::string::npos; };
                std::vector<int> ents;                           // (< 0: built-in -(k + 1); else a library asset)
                for (int k = 0; k < (int)BI.size(); k++) if ((g_gm_filter == 0 || g_gm_filter == BI[k].grp || !q.empty()) && found(BI[k].name)) ents.push_back(-(k + 1));
                for (int i = 0; i < (int)g_assets.size(); i++) {
                    const Asset& a = g_assets[i];
                    if (placeable(a) && (g_gm_filter == 0 || (g_gm_filter >= 5 && a.cat == pc[g_gm_filter - 5]) || !q.empty()) && found(a.name)) ents.push_back(i);
                }
                ImGui::BeginChild("pgrid", ImVec2(0, 300), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);   // (drag its bottom edge)
                {
                    const ImGuiStyle& st = ImGui::GetStyle();
                    const float TS = g_icon, bw = TS + 2 * st.FramePadding.x, bh = TS + 2 * st.FramePadding.y;
                    const int per = std::max(1, (int)((ImGui::GetContentRegionAvail().x + st.ItemSpacing.x) / (bw + st.ItemSpacing.x)));
                    const int rows = ((int)ents.size() + per - 1) / per;
                    static const ImVec4 GC[5] = {{0.3f, 0.3f, 0.3f, 1}, {0.55f, 0.36f, 0.16f, 1}, {0.52f, 0.45f, 0.12f, 1}, {0.16f, 0.35f, 0.58f, 1}, {0.22f, 0.46f, 0.24f, 1}};
                    ImGuiListClipper clip; clip.Begin(rows, bh + st.ItemSpacing.y);
                    while (clip.Step())
                        for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++)
                            for (int c = 0; c < per; c++) {
                                const int e = r * per + c; if (e >= (int)ents.size()) break;
                                if (c) ImGui::SameLine();
                                const int id = ents[e];
                                ImGui::PushID(id);
                                if (id < 0) {                    // ramps, items, boosts, creatures, the sign: a coloured tile, its icon, the name
                                    const Builtin& b = BI[-id - 1];
                                    const bool on = E.placing_obj == b.place;
                                    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.25f, 0.45f, 0.75f, 1) : GC[b.grp]);
                                    if (ImGui::Button("##b", ImVec2(bw, bh))) {
                                        E.placing_obj = on ? "" : b.place; asel = -1;
                                        if (!on) g_status = "Click where the " + b.name + " goes.";
                                    }
                                    ImGui::PopStyleColor();
                                    const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
                                    if (ImGui::IsRectVisible(r0, r1)) {
                                        static std::map<std::string, std::pair<size_t, int>> tix;   // (the game model's asset for its picture, -1 none; looked up again when the cache changes)
                                        const char* gm = b.place == "item" || b.place == "row" ? "PickupItem" : b.place == "potion" ? "PotionBlue" : b.place == "knight" ? "CreatureKnight"
                                                       : b.place == "creature:troll" ? "CreatureTroll" : b.place == "creature:peasant" ? "CreaturePeasant"
                                                       : b.place == "creature:frog" ? "AnimGiantFrog" : b.place == "creature:hammer" ? "AnimKnightStatue" : nullptr;
                                        GLuint th = 0;
                                        if (gm) {
                                            auto it = tix.find(gm);
                                            if (it == tix.end() || it->second.first != g_assets.size()) {
                                                int f = -1;
                                                for (int i = 0; i < (int)g_assets.size(); i++) if (g_assets[i].name == gm && g_assets[i].kind == "entity_model" && !g_assets[i].thumb.empty()) { f = i; break; }
                                                it = tix.insert_or_assign(gm, std::make_pair(g_assets.size(), f)).first;
                                            }
                                            if (it->second.second >= 0) th = thumb_of(g_assets[it->second.second]);
                                        }
                                        ImDrawList* bdl = ImGui::GetWindowDrawList();
                                        const float fh = ImGui::GetFontSize(); const bool showname = TS >= 56;   // (small tiles: the picture only, the name in the tooltip)
                                        builtin_icon(bdl, ImVec2(r0.x + 4, r0.y + 4), ImVec2(r1.x - 4, r1.y - 4 - (showname ? fh + 1 : 0)), b.place, th);
                                        if (showname) {
                                            bdl->PushClipRect(r0, r1, true);
                                            const ImVec2 ts = ImGui::CalcTextSize(b.name.c_str());
                                            bdl->AddText(ImVec2(std::max(r0.x + 3, (r0.x + r1.x - ts.x) / 2), r1.y - fh - 4), IM_COL32(240, 240, 240, 255), b.name.c_str());
                                            bdl->PopClipRect();
                                        }
                                    }
                                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", b.name.c_str());
                                } else {
                                    const Asset& a = g_assets[id];
                                    GLuint t = ImGui::IsRectVisible(ImVec2(bw, bh)) ? thumb_of(a) : 0;
                                    const bool on = asel == id;
                                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.45f, 0.75f, 1));
                                    if (ImGui::ImageButton("t", (ImTextureID)(intptr_t)t, ImVec2(TS, TS))) {
                                        asel = id; load_mesh(a, mesh); E.placing_obj = place_of(id);
                                        for (int cc = 0; cc < (int)g_cats.size(); cc++) if (g_cats[cc] == a.cat) cat = cc;
                                        g_status = "Click where " + a.name + " goes.";
                                    }
                                    if (on) ImGui::PopStyleColor();
                                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%.0f x %.0f x %.0f", a.name.c_str(), a.hi[0] - a.lo[0], a.hi[1] - a.lo[1], a.hi[2] - a.lo[2]);
                                }
                                ImGui::PopID();
                            }
                    if (ents.empty()) ImGui::TextDisabled("Nothing found.");
                }
                ImGui::EndChild();
                if (g_assets.empty()) ImGui::TextDisabled("The game's models: File > Game assets.");
                if (g_gm_filter == 2) {
                    bool ai = E.trk.auto_items;
                    if (ImGui::Checkbox("Automatic item rows", &ai)) { E.snapshot(); E.trk.auto_items = ai; E.changed(); }
                }
                std::string nm = asel >= 0 && asel < (int)g_assets.size() ? g_assets[asel].name : "";
                const std::string pl = place_of(asel);
                ImGui::BeginDisabled(pl.empty());
                if (ImGui::Button(!E.placing_obj.empty() ? "Click the ground... (stop)" : nm.empty() ? "Place" : ("Place " + nm).c_str(), ImVec2(-1, 28))) {
                    if (!E.placing_obj.empty()) E.placing_obj.clear();
                    else E.placing_obj = pl;
                }
                ImGui::EndDisabled();
                if (!nm.empty() && pl.empty()) ImGui::TextDisabled("This kind of object cannot be placed yet.");
                ImGui::Dummy(ImVec2(0, 4));
                if (ImGui::Button(E.placing_obj.rfind("model:", 0) == 0 ? "Click the ground..." : "Import a model...", ImVec2(-1, 28))) {
                    if (E.placing_obj.rfind("model:", 0) == 0) E.placing_obj.clear();
                    else {
                        static const SDL_DialogFileFilter MF[] = {{"3D models (.obj .gltf .glb .fbx .dae .blend ...)", MODEL_FILTER_EXT}};
                        SDL_ShowOpenFileDialog(on_model_pick, nullptr, win, MF, 1, E.path.empty() ? nullptr : dir_of(absolute_path(E.path)).c_str(), false);
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(".obj, .gltf, .glb (others through Blender). Up +Y, front +Z.");
            }
            if (tool == 3) {
                ImGui::Dummy(ImVec2(0, 4));
                if (ImGui::CollapsingHeader("Auto Populate")) {
                    int npop = 0; for (auto& o : E.trk.objects) npop += o.autop;
                    ImGui::TextWrapped("Adds houses, plants, roadside objects, item boxes and speed pads as normal objects.");
                    auto slider = [&](const char* lab, const char* id, float* v) {
                        ImGui::TextUnformatted(lab); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat(id, v, 0, 2, *v <= 0 ? "none" : "%.1f x")) E.dirty = true;
                    };
                    const Theme* th = nullptr; for (auto& t : g_themes) if (t.key == E.trk.pop_theme) th = &t;
                    ImGui::TextUnformatted("Theme"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##pth", th ? th->name.c_str() : E.trk.pop_theme.c_str())) {
                        for (auto& t : g_themes) if (ImGui::Selectable(t.name.c_str(), &t == th)) { E.trk.pop_theme = t.key; E.dirty = true; }
                        ImGui::EndCombo();
                    }
                    if (th && !th->note.empty()) ImGui::TextDisabled("%s", th->note.c_str());
                    ImGui::BeginDisabled(th && !th->houses);
                    slider("Houses", "##ph", &E.trk.pop_houses);
                    ImGui::EndDisabled();
                    if (th && !th->houses && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("This theme has no houses.");
                    slider("Trees and plants", "##pp", &E.trk.pop_plants);
                    slider("Roadside objects (street lights, planters, post boxes)", "##pr", &E.trk.pop_roadside);
                    ImGui::TextUnformatted("Item box rows"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##pi", &E.trk.pop_rows, 0, 12)) E.dirty = true;
                    ImGui::TextUnformatted("Speed pads"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##pd", &E.trk.pop_pads, "None\0On long straights\0On shorter straights too\0")) E.dirty = true;
                    ImGui::TextUnformatted("Variation"); ImGui::SetNextItemWidth((LW - 24) / 2);
                    if (ImGui::InputInt("##ps", &E.trk.pop_seed)) E.dirty = true;
                    ImGui::SameLine(); if (ImGui::Button("Another", ImVec2(-1, 0))) { E.trk.pop_seed = (E.trk.pop_seed + 1) * 7 % 9973; E.dirty = true; }
                    ImGui::BeginDisabled(g_pop_job.running() || E.has_errors());
                    if (ImGui::Button(g_pop_job.running() ? "Populating..." : npop ? "Populate again" : "Populate", ImVec2(-1, 30))) start_populate();
                    ImGui::EndDisabled();
                    if (E.has_errors()) ImGui::TextDisabled("Fix the track's problems first (hover the Test button).");
                    if (npop) {
                        ImGui::TextDisabled("%d populated objects not changed since.", npop);
                        if (ImGui::Button("Remove them", ImVec2(-1, 26))) {
                            E.snapshot(); std::vector<Obj> k2; for (auto& o : E.trk.objects) if (!o.autop) k2.push_back(o);
                            E.trk.objects = k2; E.obj = -1; E.changed();
                        }
                    }
                }
            }
            if (tool == 7) {
                ImGui::SeparatorText("Finish line and checkpoints");
                {
                    bool has_fin = false; int ncp = 0; for (auto& q : E.trk.objects) { has_fin |= q.type == "finish"; ncp += q.type == "checkpoint"; }
                    if (ImGui::Button(E.placing_obj == "finish" ? "Click...##fin" : has_fin ? "Move the finish line" : "Finish line", ImVec2((LW - 24) / 2, 28)))
                        E.placing_obj = E.placing_obj == "finish" ? "" : "finish";
                    ImGui::SameLine();
                    if (ImGui::Button(E.placing_obj == "checkpoint" ? "Click...##cp" : "Checkpoint", ImVec2(-1, 28))) E.placing_obj = E.placing_obj == "checkpoint" ? "" : "checkpoint";
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Racers pass them in order before the lap counts.");
                    ImGui::TextDisabled(ncp ? "%s; %d checkpoint%s placed." : "%s; checkpoints: the track's own two.", has_fin ? "Finish line placed" : "Finish line: the track's own", ncp, ncp == 1 ? "" : "s");
                }
                ImGui::SeparatorText("Sounds");
                {   // an ambient sound (trackbuild AMBIENT_SOUNDS): the last one picked is placed
                    static int amb = 1;
                    const bool on = E.placing_obj.rfind("sound:", 0) == 0;
                    if (ImGui::Button(on ? "Click the ground..." : "Ambient sound", ImVec2((LW - 24) / 2, 28)))
                        E.placing_obj = on ? "" : std::string("sound:") + AMBIENT[amb].key;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A looping sound: full volume inside its ring.");
                    ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##ambk", AMBIENT[amb].name)) {
                        for (int q = 0; q < N_AMBIENT; q++) {
                            if (q == 0 || AMBIENT[q].once != AMBIENT[q - 1].once) ImGui::SeparatorText(AMBIENT[q].once ? "Once" : "Loops");
                            if (ImGui::Selectable(AMBIENT[q].name, q == amb)) { amb = q; if (on) E.placing_obj = std::string("sound:") + AMBIENT[q].key; }
                        }
                        ImGui::EndCombo();
                    }
                }
                ImGui::SeparatorText("Moving parts and levers");
                for (int q = 0; q < MOVER_N; q++) {
                    const std::string key = std::string("mover:") + MOVER_KINDS[q].key;
                    if (q) ImGui::SameLine();
                    if (ImGui::Button((E.placing_obj == key ? std::string("Click...##mv") + MOVER_KINDS[q].key : std::string(MOVER_KINDS[q].name) + "##mv").c_str(), ImVec2((LW - 28) / 3, 28)))
                        E.placing_obj = E.placing_obj == key ? "" : key;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", MOVER_KINDS[q].tip);
                }
                if (ImGui::Button(E.placing_obj == "lever" ? "Click a road..." : "Lever", ImVec2((LW - 28) / 3, 28))) E.placing_obj = E.placing_obj == "lever" ? "" : "lever";
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Racers who drive into its zone open its gates for a while.");
                ImGui::SameLine();
                if (ImGui::Button(E.placing_obj == "timer" ? "Click...##tm" : "Timer", ImVec2((LW - 28) / 3, 28))) E.placing_obj = E.placing_obj == "timer" ? "" : "timer";
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opens gates or turns on pads every few seconds.");
                ImGui::SameLine();
                if (ImGui::Button(E.placing_obj == "counter" ? "Click...##ct" : "Counter", ImVec2(-1, 28))) E.placing_obj = E.placing_obj == "counter" ? "" : "counter";
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fires when what is linked to it reaches its number.");
                if (ImGui::Button(g_nodes_open ? "Close the logic nodes" : "Logic nodes (advanced)", ImVec2(-1, 28))) g_nodes_open = !g_nodes_open;
                ImGui::SeparatorText("Unused game things (for testing)");
                for (int q = 0; q < UNUSED_N; q++) {           // (the game's code and settings, never placed on a stock track)
                    const std::string key = std::string("unused:") + UNUSED_KINDS[q].key;
                    if (q & 1) ImGui::SameLine();
                    if (ImGui::Button((E.placing_obj == key ? std::string("Click...##un") + UNUSED_KINDS[q].key : std::string(UNUSED_KINDS[q].name) + "##un").c_str(), ImVec2(q & 1 ? -1 : (LW - 20) / 2, 26)))
                        E.placing_obj = E.placing_obj == key ? "" : key;
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", UNUSED_KINDS[q].tip);
                }
            }
            if (tool == 3 && g_gm_filter == 2 && !(E.obj >= 0 && E.obj < (int)E.trk.objects.size() && obj_group(E.trk.objects[E.obj]) == 2)) {   // item odds (with an item picked: its Settings tab)
                ImGui::Separator();
                item_odds_ui();
            }

            ImGui::Separator();
            if (g_multi.size() >= 2) {                        // the group (plan 4.4)
                ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1), "Group: %d", (int)g_multi.size());   // (user 2026-12-04; was "n objects picked together")
                const float bw = (LW - 28) / 3, gst = g_turn_step > 0 ? g_turn_step : 15.0f;
                char gtl[32]; snprintf(gtl, sizeof gtl, "Turn -%.0f (Q)##gt2", gst);
                if (ImGui::Button(gtl, ImVec2(bw, 26))) { E.snapshot(); multi_turn(-gst); E.changed(); }
                snprintf(gtl, sizeof gtl, "Turn +%.0f (E)##gt", gst);
                ImGui::SameLine(); if (ImGui::Button(gtl, ImVec2(bw, 26))) { E.snapshot(); multi_turn(gst); E.changed(); }
                ImGui::SameLine(); if (ImGui::Button("Copy##gc", ImVec2(-1, 26))) { E.snapshot(); const float d = std::max(10.0f, g_snap_grid ? GRID_SIZES[g_grid_i] : 0.0f); multi_copy(d, d); E.changed(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+D");
                if (ImGui::Button("Delete them##gd", ImVec2((LW - 24) / 2, 26))) { E.snapshot(); multi_delete(); E.changed(); }
                ImGui::SameLine(); if (ImGui::Button("Drop the group##gx", ImVec2(-1, 26))) g_multi.clear();
                static char pfn[48] = "";
                ImGui::SetNextItemWidth((LW - 24) / 2); ImGui::InputTextWithHint("##pfn", "prefab name", pfn, sizeof pfn);
                ImGui::SameLine(); ImGui::BeginDisabled(!pfn[0]);
                if (ImGui::Button("Save as prefab", ImVec2(-1, 0))) { if (prefab_save(pfn)) { g_status = std::string("Saved the prefab ") + pfn + ": it is in the Prefabs list."; pfn[0] = 0; } else g_status = "Could not save the prefab in " + prefab_dir(); }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Saves them as a prefab for any track.");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Drag the orange dot in their middle, or any one of them, to move them all (Ctrl+drag works too; Ctrl+click takes one out). Q / E turn, Delete deletes, Esc drops.");
                ImGui::PopStyleColor();
            } else { ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); ImGui::TextWrapped("Ctrl+click objects, or Ctrl+drag a box, to pick several."); ImGui::PopStyleColor(); }
            if (!g_prefabs_read) prefabs_read();
            {   int np = 0; for (auto& P : g_prefabs) for (auto& o : P.objs) if (obj_tool(o) == tool) { np++; break; }
                if (np && ImGui::CollapsingHeader("Prefabs", ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (int q = 0; q < (int)g_prefabs.size(); q++) {
                        const Prefab& P = g_prefabs[q]; bool here = false;
                        for (auto& o : P.objs) here |= obj_tool(o) == tool;
                        if (!here) continue;
                        const bool on = g_placing_prefab == q;
                        const std::string lab = (on ? std::string("Click where it goes...") : P.name + " (" + std::to_string(P.objs.size()) + ")") + "##pf" + std::to_string(q);
                        if (ImGui::Button(lab.c_str(), ImVec2(-1, 26))) { g_placing_prefab = on ? -1 : q; E.placing_obj.clear(); }
                    }
                }
            }
            ImGui::Separator();
            int nlist = 0, nplant = 0;
            for (auto& o : E.trk.objects) if (listed(o)) { if (o.type == "plant") nplant++; else nlist++; }
            if (nplant) ImGui::TextDisabled("Trees and plants: %d (click one in the view to pick it)", nplant);
            if (nlist > 6) { ImGui::SetNextItemWidth(-1); ImGui::InputTextWithHint("##lsearch", "Find in the list", g_list_search, sizeof g_list_search); }
            std::string lq = nlist > 6 ? g_list_search : ""; std::transform(lq.begin(), lq.end(), lq.begin(), ::tolower);
            const bool scroll = nlist > 14;
            if (scroll) ImGui::BeginChild("##objlist", ImVec2(0, 260), true);
            for (int k = 0; k < (int)E.trk.objects.size(); k++) {
                const Obj& o = E.trk.objects[k]; if (!listed(o) || (o.type == "plant" && k != E.obj && !in_multi(k))) continue;
                std::string lab = obj_name(k) + (o.autop ? " *" : "") + "##ob" + std::to_string(k);
                if (!lq.empty()) { std::string l2 = lab.substr(0, lab.find("##")); std::transform(l2.begin(), l2.end(), l2.begin(), ::tolower);
                                   if (l2.find(lq) == std::string::npos && k != E.obj) continue; }
                ImGui::ColorButton(("##mk" + std::to_string(k)).c_str(), obj_mark(o), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoBorder, ImVec2(10, ImGui::GetTextLineHeight()));
                ImGui::SameLine(0, 6);
                if (ImGui::Selectable(lab.c_str(), k == E.obj || in_multi(k))) { if (io.KeyCtrl && obj_pickable(o, tool)) multi_toggle(k, tool); else { g_multi.clear(); E.obj = k; } }
            }
            if (scroll) ImGui::EndChild();
            if (E.obj >= 0 && E.obj < (int)E.trk.objects.size() && mine(E.trk.objects[E.obj])) {
                Obj& o = E.trk.objects[E.obj];
                auto sig = [](const Obj& q) { char b[300]; snprintf(b, sizeof b, "%s %.3f %.3f %.3f %.3f %.3f %.3f %d %.3f %d %d %d %d %d %.3f %.3f %d %s %d", q.type.c_str(), q.x, q.z, q.yaw, q.scale, q.hw, q.hd, q.floors, q.roof,
                                                                q.wall_tex, q.roof_tex, q.window_tex, q.count, q.force, q.spacing, q.size, q.respawn, q.model.c_str(), (int)q.collide); return std::string(b); };
                const std::string before = sig(o);
                // the Picked window: the right column's top, as tall as its settings (the whole column: user 2026-12-08, the right
                // panel's sections gone "to give more room for settings"); its left edge drags the column's width
                const float ph = std::clamp(g_picked_h, 120.0f, W.y - TOP - BOT);
                g_picked_used_h = ph; g_picked_shown = true;
                ImGui::SetNextWindowPos(ImVec2(g_panels_hidden ? W.x + 50 : W.x - RIGHT, TOP)); ImGui::SetNextWindowSize(ImVec2(RIGHT, ph));
                ImGui::SetNextWindowSizeConstraints(ImVec2(300, ph), ImVec2(right_max, ph));
                ImGui::Begin("picked", nullptr, (FIX & ~ImGuiWindowFlags_NoResize) | ImGuiWindowFlags_NoFocusOnAppearing);   // (a right-click menu stays open)
                right_edge(TOP);
                const float LW = ImGui::GetContentRegionAvail().x + 12;
                bool deleted = false;
                {   // its name; Copy / Paste its settings (Ctrl+Shift+C / V), Delete, deselect
                    const float bw = 52, sp = ImGui::GetStyle().ItemSpacing.x;
                    std::string nm = obj_name(E.obj); const float room = ImGui::GetContentRegionAvail().x - (bw * 3 + 24 + sp * 4);
                    while (nm.size() > 3 && ImGui::CalcTextSize(nm.c_str()).x > room) nm = nm.substr(0, nm.size() - 4) + "...";   // (short of the buttons)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.85f, 1, 1)); ImGui::TextUnformatted(nm.c_str()); ImGui::PopStyleColor();
                    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - (bw * 3 + 24 + sp * 3)));
                    if (ImGui::SmallButton("Copy")) { g_prop_clip = o; g_prop_has = true; g_status = "Settings copied."; }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy its settings (Ctrl+Shift+C)");
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!g_prop_has || g_prop_clip.type != o.type);
                    if (ImGui::SmallButton("Paste")) {
                        E.snapshot();
                        std::vector<int> ks = g_multi; if (ks.empty()) ks.push_back(E.obj);
                        for (int k : ks) if (E.trk.objects[k].type == g_prop_clip.type) paste_props(E.trk.objects[k]);
                        E.changed();
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Paste copied settings (Ctrl+Shift+V; onto the picked ones of the same kind)");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Delete")) deleted = true;
                    ImGui::SameLine();
                    if (ImGui::SmallButton("X")) { E.obj = -1; g_multi.clear(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Done (Esc)");
                }
                {   const std::string mn = obj_model_name(o);   // its game model (user 2026-12-08)
                    if (!mn.empty() && mn != obj_name(E.obj)) { ImGui::TextDisabled("Model: %s", mn.c_str()); if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game model it is"); }
                }
                if (o.autop) ImGui::TextDisabled("Placed by Auto Populate (*): yours once you change it.");
                bool ptab_on = false;                        // (one tab, "Settings": Place and Settings together, user 2026-12-08)
                if (ImGui::BeginTabBar("##ptabs")) {
                    if (ImGui::BeginTabItem("Settings")) { ptab_on = true; ImGui::EndTabItem(); }
                    g_ptab_want = -1;
                    ImGui::EndTabBar();
                }
                if (ptab_on) {
                {   // its position, typed or dragged (no limits; its height stays above the ground when it is moved)
                    float pp[3] = {o.x, o.y, o.z};
                    ImGui::TextUnformatted("Position (X, Y, Z)"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat3("##opos", pp, 0.25f, 0, 0, "%.1f")) {
                        const float dx = pp[0] - o.x, dz = pp[2] - o.z;
                        o.x = pp[0]; o.y = obj_grounded(o) ? obj_height(pp[0], pp[2]) : pp[1]; o.z = pp[2]; o.autop = false;
                        if (o.type == "launch") { o.tx += dx; o.tz += dz; for (auto& L : o.lands) { L[0] += dx; L[2] += dz; } }
                        if (o.type == "sound") { o.tx += dx; o.tz += dz; }
                        for (auto& pt : o.path) { pt.first += dx; pt.second += dz; }
                        E.geo_dirty = true; E.dirty = true;
                    }
                    if (ImGui::IsItemActivated()) E.snapshot();
                }
                // its rotation, typed or dragged as Position is (no limits: past 180 it goes on round; user 2026-12-05: "Object
                // rotation slider and upside-down slider should be combined ... like how Position slider is designed")
                if (obj_flippable(o)) {
                    ImGui::TextUnformatted("Rotation (turn, tip forward, turn over)"); ImGui::SetNextItemWidth(-1);
                    float rr[3] = {obj_face(o), o.pitch, o.roll};
                    static float s_rraw[3]; static bool s_rdrag = false;
                    if (rot_field("##orot", rr, 3, s_rraw, &s_rdrag)) {
                        o.yaw = wrap180(obj_sense(o) * wrap180(rr[0])); o.pitch = wrap180(rr[1]); o.roll = wrap180(rr[2]); o.autop = false; E.changed();
                    }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Turn: the way it faces, seen from above (Q / E turn it by the turn step).\n"
                                                                  "Tip forward: about the line across it (its top towards its front).\n"
                                                                  "Turn over: about its front-back line (180: upside down).\n"
                                                                  "Drag a value (in turn steps; Shift: any angle) or double-click to type any angle. Or drag the rings round it in the view\n"
                                                                  "(red: about x, green: about up, blue: about z, white: about the way you look; inside them:\n"
                                                                  "turn it freely). It turns about its middle, which stays where it is; its collision box grows to fit it.");
                } else {
                    ImGui::TextUnformatted("Rotation"); ImGui::SetNextItemWidth(-1);
                    float face = obj_face(o);                    // (the way it faces: every kind turns alike, obj_sense)
                    static float s_fraw[1]; static bool s_fdrag = false;
                    if (rot_field("##yaw", &face, 1, s_fraw, &s_fdrag)) { o.yaw = wrap180(obj_sense(o) * wrap180(face)); o.autop = false; E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag: in turn steps (Snapping, top bar; hold Shift: any angle). Double-click to type any angle.\nQ / E: turn by the turn step.");
                    if (ImGui::IsItemActivated()) E.snapshot();
                }
                if (ImGui::Button("Turn 90", ImVec2((LW - 24) / 2, 0))) { E.snapshot(); obj_turn90(o); E.changed(); }
                ImGui::SameLine();
                if (ImGui::Button("Snap to ground", ImVec2(-1, 0))) { E.snapshot(); obj_drop(o); E.changed(); }
                {   // its size (user 2026-12-04: "Scale setting should be on the same tab as Place settings")
                    const char* lab = nullptr; float lo = 0, hi = 0; bool lg = false, geo = false;
                    if (obj_sizable(o)) { lab = "##osz"; lo = o.type == "breakable" ? 0.1f : (o.type == "knight" || o.type == "creature") ? 0.25f : 0.2f;
                                          hi = (o.type == "knight" || o.type == "creature") ? 4.0f : 5.0f; lg = true; }
                    else if (o.type == "scenery") { lab = "##scl"; lo = 0.1f; hi = 4.0f; }
                    else if (o.type == "plant") { lab = "##pls"; lo = 0.3f; hi = 3.0f; }
                    else if (o.type == "model") { lab = "##mscl"; lo = 0.05f; hi = 20.0f; lg = true; }
                    else if (o.type == "mover" && !o.file.empty()) { lab = "##mvsc"; lo = 0.05f; hi = 20.0f; lg = true; geo = true; }
                    if (lab) {
                        ImGui::TextUnformatted(o.type == "mover" ? "Size (its own model)" : "Size"); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat(lab, &o.scale, lo, hi, "%.2f x", lg ? ImGuiSliderFlags_Logarithmic : 0)) { if (geo) { E.geo_dirty = true; E.dirty = true; } else E.changed(); }
                        if (ImGui::IsItemActivated()) E.snapshot();
                    }
                    if (o.type == "mover" && o.kind == "bridge") {
                        ImGui::TextUnformatted("Bridge size"); ImGui::SetNextItemWidth(-1);
                        ImGui::DragFloat("##mvbs", &o.mv_size, 0.01f, 0.4f, 2.5f, "%.2fx");
                        if (ImGui::IsItemActivated()) E.snapshot();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("1 = the game's size. Big and raised high: AI racers may stall on it.");
                        if (ImGui::IsItemEdited()) { o.mv_size = std::clamp(o.mv_size, 0.4f, 2.5f); E.geo_dirty = true; E.dirty = true; }
                    }
                    if (o.type == "piece") {
                        const int pk = piece_kind_of(o.kind);
                        const char* PN[3] = {"Width", "Length", "Height"}; float* pv[3] = {&o.pw, &o.pl, &o.ph};
                        for (int q = 0; q < 3; q++) {
                            if (pk == PIECE_LOOP && q == 1) continue;            // (a loop: as long as it is high)
                            ImGui::TextUnformatted(pk == PIECE_LOOP && q == 2 ? "Height (its size)" : PN[q]); ImGui::SetNextItemWidth(-1);
                            char id[12]; snprintf(id, sizeof id, "##psz%d", q);
                            if (ImGui::SliderFloat(id, pv[q], piece_limit(pk, q)[0], piece_limit(pk, q)[1], q == 2 && pk != PIECE_LOOP ? "%.1f" : "%.0f")) {
                                if (pk == PIECE_LOOP) o.pl = o.ph;
                                E.changed();
                            }
                            if (ImGui::IsItemActivated()) E.snapshot();
                        }
                        if (ImGui::Button("Default", ImVec2(-1, 0))) { E.snapshot(); o.pw = PIECE_KINDS[pk].w; o.pl = PIECE_KINDS[pk].l; o.ph = PIECE_KINDS[pk].h; E.changed(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its kind's size: %.0f wide, %.0f long, %.1f high.", PIECE_KINDS[pk].w, PIECE_KINDS[pk].l, PIECE_KINDS[pk].h);
                    }
                    if (o.type == "shape") {                     // (a basic shape: width across, height, length along its front)
                        const char* SN[3] = {"Width", "Height", "Length"}; float* sv[3] = {&o.pw, &o.ph, &o.pl};
                        for (int q = 0; q < 3; q++) {
                            ImGui::TextUnformatted(SN[q]); ImGui::SetNextItemWidth(-1);
                            char id[12]; snprintf(id, sizeof id, "##shs%d", q);
                            if (ImGui::DragFloat(id, sv[q], 0.1f, 0.5f, 400.0f, "%.1f")) { *sv[q] = std::clamp(*sv[q], 0.5f, 400.0f); E.changed(); }
                            if (ImGui::IsItemActivated()) E.snapshot();
                        }
                    }
                }
                place_extras(o);                             // (copies along the road, its layer)
                }
                if (ptab_on) {
                if (o.type == "knight" || o.type == "finish") ImGui::TextDisabled(o.type == "finish" ? "The start grid is behind it." : "Its patrol path: drag the points.");
                if (o.type == "checkpoint" || o.type == "finish") {   // its trigger's size (user 2026-12-08: height, and the finish line's too)
                    ImGui::TextUnformatted("Width"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat("##cpw", &o.cw, 0.5f, 4, 1000, "%.0f")) { o.cw = std::clamp(o.cw, 4.0f, 1000.0f); E.geo_dirty = true; E.dirty = true; }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cover the whole road, or racers go round it.");
                    float hh = gate_high(o);
                    ImGui::TextUnformatted("Height"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat("##cph", &hh, 0.5f, 4, 400, "%.0f")) { o.ch = std::clamp(hh, 4.0f, 400.0f); E.geo_dirty = true; E.dirty = true; }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How high its trigger reaches over the road: racers jumping higher miss it.");
                    if (o.type == "checkpoint") {
                        int ncp = 0, prev = -1, next = -1;
                        for (int q = 0; q < (int)E.trk.objects.size(); q++) if (E.trk.objects[q].type == "checkpoint") { ncp++; if (q < E.obj) prev = q; else if (q > E.obj && next < 0) next = q; }
                        ImGui::Text("Checkpoint %d of %d", cp_number(E.obj), ncp);
                        ImGui::BeginDisabled(prev < 0);
                        if (ImGui::Button("Previous", ImVec2((LW - 24) / 2, 0))) { E.snapshot(); std::swap(E.trk.objects[prev], E.trk.objects[E.obj]); E.obj = prev; E.changed(); }
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Racers pass it one place earlier in the lap.");
                        ImGui::EndDisabled(); ImGui::SameLine(); ImGui::BeginDisabled(next < 0);
                        if (ImGui::Button("Next", ImVec2(-1, 0))) { E.snapshot(); std::swap(E.trk.objects[next], E.trk.objects[E.obj]); E.obj = next; E.changed(); }
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Racers pass it one place later in the lap.");
                        ImGui::EndDisabled();
                    }
                }
                if (o.type == "shape") {                         // a basic shape (user 2026-12-05): its kind, its look, its surface
                    int sk = 0; for (int q = 0; q < 6; q++) if (o.kind == SHAPE_KINDS[q][0]) sk = q;
                    ImGui::TextUnformatted("Shape"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##shk", &sk, "Box\0Wedge\0Cylinder\0Sphere\0Cone\0Pyramid\0")) { E.snapshot(); o.kind = SHAPE_KINDS[sk][0]; E.changed(); }
                    ImGui::TextUnformatted("Texture (any game texture)");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copied from your game when the track is installed. Only the picture: the surface is below.");
                    { std::string v = o.stex; if (texture_picker("shtex", v, "Stone blocks (default)")) { E.snapshot(); o.stex = v; E.changed(); } }
                    {   float sz[2] = {o.stile, o.stile_ln ? o.stile : o.stile_v};   // (UX 13: width / length, chained)
                        if (tex_size_edit("Texture size (units a repeat)", sz, &o.stile_ln, 0.5f, 200.0f, true)) { o.stile = sz[0]; o.stile_v = sz[1]; } }
                    ImGui::TextUnformatted("Colour (times the texture)"); ImGui::SetNextItemWidth(-1);
                    {   float c3[3] = {o.scol[0] / 255.0f, o.scol[1] / 255.0f, o.scol[2] / 255.0f};
                        if (ImGui::ColorEdit3("##shcol", c3)) { for (int q = 0; q < 3; q++) o.scol[q] = std::clamp((int)lroundf(c3[q] * 255), 0, 255); E.changed(); }
                        if (ImGui::IsItemActivated()) E.snapshot(); }
                    ImGui::TextUnformatted("Surface (driving on it)"); ImGui::SetNextItemWidth(-1);
                    const Surface* cur = nullptr; for (auto& q : SURFACES) if (o.ssurf == q.key) cur = &q;
                    if (ImGui::BeginCombo("##shsurf", cur ? cur->name : "Stone (as a road)")) {
                        if (ImGui::Selectable("Stone (as a road)", !cur)) { E.snapshot(); o.ssurf.clear(); E.changed(); }
                        for (auto& q : SURFACES) {
                            if (ImGui::Selectable(q.name, cur == &q)) { E.snapshot(); o.ssurf = q.key; E.changed(); }
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.tip);
                        }
                        ImGui::EndCombo();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How karts drive on its floors (the faces turned up). Its sides are walls.");
                    bool sd = o.solid;
                    if (ImGui::Checkbox("Collision##sd", &sd)) { E.snapshot(); o.solid = sd; E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("On: racers hit it. Off: only seen, racers go through it.");
                }
                if (o.type == "item" || o.type == "potion" || o.type == "row") {
                    int f = o.force; ImGui::TextUnformatted("Always gives"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##force", ITEM_NAMES[std::clamp(f, 0, ITEM_LAST)])) {
                        for (int q = 0; q <= ITEM_LAST; q++) {
                            if (q == ITEM_ONE_THROW && o.type == "potion") continue;   // (an item, not a power-up)
                            if (ImGui::Selectable(ITEM_NAMES[q], q == f)) { E.snapshot(); o.force = q; E.changed(); }
                            if (q == 15 && ImGui::IsItemHovered()) ImGui::SetTooltip("3 uses: swing, swing, then the throw (the game's own).");
                            if (q == ITEM_ONE_THROW && ImGui::IsItemHovered()) ImGui::SetTooltip("One use: the first press throws it and the item is gone.");
                        }
                        ImGui::EndCombo();
                    }
                    int rs = o.respawn < 0 ? 1 : o.respawn > 0 ? 2 : 0;
                    ImGui::TextUnformatted("Comes back"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##rsp", &rs, "As usual\0Never\0A number of times\0")) { E.snapshot(); o.respawn = rs == 1 ? -1 : rs == 2 ? std::max(1, o.respawn) : 0; E.changed(); }
                    if (o.respawn > 0) { ImGui::SetNextItemWidth(-1); if (ImGui::SliderInt("##rsn", &o.respawn, 1, 20, "%d times")) E.changed(); if (ImGui::IsItemActivated()) E.snapshot(); }
                }
                if ((o.type == "item" || o.type == "row") && o.force == 0 && !E.trk.odds.empty()) {
                    std::vector<std::string> nm{"The track's odds"}; for (auto& T : E.trk.odds) nm.push_back(T.name);
                    int k = o.odds + 1; if (k < 0 || k >= (int)nm.size()) k = 0;
                    ImGui::TextUnformatted("Odds"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##boxodds", nm[k].c_str())) {
                        for (int q = 0; q < (int)nm.size(); q++) if (ImGui::Selectable(nm[q].c_str(), q == k)) { E.snapshot(); o.odds = q - 1; E.changed(); }
                        ImGui::EndCombo();
                    }
                }
                if (obj_group(o) == 2) {                     // the odds tables themselves (were in the left panel)
                    ImGui::Separator();
                    ImGui::PushID("pickodds"); item_odds_ui(); ImGui::PopID();
                }
                if (o.type == "piece") {
                    int pk = piece_kind_of(o.kind);
                    ImGui::TextUnformatted("Kind"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##pkind", PIECE_KINDS[pk].name)) {
                        for (int q = 0; q < PIECE_N; q++) if (ImGui::Selectable(PIECE_KINDS[q].name, q == pk) && q != pk) {
                            E.snapshot(); o.kind = PIECE_KINDS[q].key;
                            if (q == PIECE_LOOP || pk == PIECE_LOOP || q >= PIECE_BRIDGE || pk >= PIECE_BRIDGE) { o.pw = PIECE_KINDS[q].w; o.pl = PIECE_KINDS[q].l; o.ph = PIECE_KINDS[q].h; }
                            if (piece_building(q)) {     // (always themed, its own shape: the track's look's style, else Suburbs)
                                o.rigid = true;
                                if (!piece_style_has(piece_style_of(o.pstyle), o.kind)) {
                                    const int st = piece_style_of(E.trk.look);
                                    o.pstyle = st && piece_style_has(st, o.kind) ? PIECE_STYLES[st].key : "suburbs";
                                }
                            }
                            E.changed();
                        }
                        ImGui::EndCombo();
                    }
                    const int ps = piece_style_of(o.pstyle);
                    ImGui::TextUnformatted("Style"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##pstyle", PIECE_STYLES[ps].name)) {
                        for (int q = 0; q < PIECE_STYLE_N; q++) {
                            const bool has = piece_style_has(q, o.kind);
                            ImGui::BeginDisabled(!has);
                            if (ImGui::Selectable(PIECE_STYLES[q].name, q == ps) && q != ps) { E.snapshot(); o.pstyle = PIECE_STYLES[q].key; E.changed(); }
                            ImGui::EndDisabled();
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip("%s%s", PIECE_STYLES[q].tip, has ? "" : piece_building(pk) ? "\n(A building is always in a track's style.)" : "\n(Not for loops: a loop is always plain.)");
                        }
                        ImGui::EndCombo();
                    }
                    if (ps && !piece_style_has(ps, o.kind)) ImGui::TextDisabled("No %s %s yet: it is made plain.", PIECE_STYLES[ps].name, PIECE_KINDS[pk].name);
                    else if (ps) {
                        auto it = g_piece_tpl.find(piece_tpl_key(o));
                        if (g_cache.empty()) ImGui::TextDisabled("Drawn plain here until the game's textures are read.");
                        else if (!file_exists(g_cache + "/assets.txt")) ImGui::TextDisabled("Drawn without its textures until the game's assets are read (Game assets, right).");
                        else if (it == g_piece_tpl.end() || (!it->second.loaded && !it->second.failed)) ImGui::TextDisabled("Making its model...");
                        else if (it->second.failed) ImGui::TextDisabled("Its model could not be made here (see piece_log.txt); the export still makes it.");
                    }
                    if (ps && piece_style_has(ps, o.kind)) {     // the parts it can leave off (user 2026-12-05)
                        ImGui::PushID("pparts");
                        bool any = false;
                        for (int q = 0; q < PIECE_PART_N; q++) {
                            if (!piece_has_part(pk, q)) continue;
                            if (!any) { ImGui::TextUnformatted("Parts"); any = true; }
                            bool on = !piece_part_hidden(o.phide, PIECE_PARTS[q].key);
                            if (ImGui::Checkbox(PIECE_PARTS[q].name, &on)) {
                                E.snapshot();
                                std::string h;
                                for (int r = 0; r < PIECE_PART_N; r++)
                                    if (r == q ? !on : piece_part_hidden(o.phide, PIECE_PARTS[r].key)) h += (h.empty() ? "" : " ") + std::string(PIECE_PARTS[r].key);
                                o.phide = h; E.changed();
                            }
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nOff: left out (where this style has them).", PIECE_PARTS[q].tip);
                        }
                        ImGui::PopID();
                    }
                    if (pk != PIECE_LOOP && !piece_building(pk)) {
                        bool bend = !o.rigid;
                        if (ImGui::Checkbox("Bend to the ground", &bend)) { E.snapshot(); o.rigid = !bend; E.changed(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: it keeps its shape. On: it follows the road or ground under it.");
                    }
                    if (pk == PIECE_LOOP) ImGui::TextDisabled("Karts need speed for it: a speed pad 30-40 before it.");
                    ImGui::TextDisabled("Its size: Width, Length and Height above.");
                }
                if (o.type == "row") {
                    ImGui::TextUnformatted("Boxes"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##cnt", &o.count, 2, 6)) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::TextUnformatted("Spacing"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##spc", &o.spacing, 4, 20, "%.0f")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                }
                if (o.type == "boost" || o.type == "launch") {
                    float w = o.size * 2; ImGui::TextUnformatted("Width"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##bw", &w, 6, 60, "%.0f")) { o.size = w / 2; E.changed(); }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (o.type == "launch") {
                        const bool picking0 = g_placing_target == E.obj && g_placing_land == 0;
                        if (ImGui::Button(picking0 ? "Click the view..." : (o.lands.empty() ? "Set landing spot..." : "Set landing spot 1..."), ImVec2(-1, 0))) {
                            g_placing_target = picking0 ? -1 : E.obj; g_placing_land = 0;
                            if (g_placing_target >= 0) g_status = "Click where it lands (Esc: cancel).";
                        }
                        if (o.lands.empty()) ImGui::TextDisabled("Landing %.0f away. Drag its marker to move it.", std::hypot(o.tx - o.x, o.tz - o.z));
                        else {                                       // the chances: one slider per spot (they add up to 100 %)
                            ImGui::SeparatorText("Landing spots, at random");
                            const int n = (int)o.lands.size() + 1;
                            auto ch = [&](int s) -> float& { return s ? o.lands[s - 1][3] : o.lchance; };
                            float tot = 0; for (int s = 0; s < n; s++) tot += ch(s);
                            int remove_at = -1;
                            for (int s = 0; s < n; s++) {
                                ImGui::PushID(s);
                                const float tx = s ? o.lands[s - 1][0] : o.tx, tz = s ? o.lands[s - 1][2] : o.tz;
                                ImGui::Text("%d", s + 1); ImGui::SameLine(22);
                                ImGui::SetNextItemWidth(s ? -96 : -1);
                                float v = tot > 0 ? ch(s) * 100 / tot : 0;
                                if (ImGui::SliderFloat("##lc", &v, 0, 100, "%.0f %%")) {
                                    v = std::clamp(v, 0.0f, 100.0f); float rest = 0; for (int q = 0; q < n; q++) if (q != s) rest += ch(q);
                                    for (int q = 0; q < n; q++) if (q != s) ch(q) = rest > 1e-4f ? ch(q) * (100 - v) / rest : (100 - v) / (n - 1);
                                    ch(s) = v; E.changed();
                                }
                                if (ImGui::IsItemActivated()) E.snapshot();
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Landing spot %d, %.0f away: the share of racers that land there.", s + 1, std::hypot(tx - o.x, tz - o.z));
                                if (s) {
                                    ImGui::SameLine(); const bool pk = g_placing_target == E.obj && g_placing_land == s;
                                    if (ImGui::Button(pk ? "Click..." : "Set...", ImVec2(50, 0))) { g_placing_target = pk ? -1 : E.obj; g_placing_land = s; if (!pk) g_status = "Click where it lands (Esc: cancel)."; }
                                    ImGui::SameLine(); if (ImGui::Button("X", ImVec2(-1, 0))) remove_at = s;
                                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this landing spot.");
                                }
                                ImGui::PopID();
                            }
                            if (remove_at > 0) {
                                E.snapshot(); o.lands.erase(o.lands.begin() + (remove_at - 1));
                                float t2 = o.lchance; for (auto& L : o.lands) t2 += L[3];
                                if (t2 > 1e-4f) { o.lchance *= 100 / t2; for (auto& L : o.lands) L[3] *= 100 / t2; } else o.lchance = 100;
                                if (o.lands.empty()) o.lchance = 100;
                                E.changed();
                            }
                            ImGui::TextDisabled("Each racer that uses it lands at one of them, as the chances say.");
                        }
                        const bool adding = g_placing_target == E.obj && g_placing_land < 0;
                        if (ImGui::Button(adding ? "Click the view...##add" : "Add a landing spot...", ImVec2(-1, 0))) {
                            g_placing_target = adding ? -1 : E.obj; g_placing_land = -1;
                            if (!adding) g_status = "Click where it can also land (Esc: cancel).";
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("More places it can throw racers to: each racer goes to one of them at random.");
                    }
                    bool hid = o.pad_hidden, any = o.pad_anydir;
                    if (ImGui::Checkbox("Hide its look (no glow)", &hid)) { E.snapshot(); o.pad_hidden = hid; E.changed(); }
                    if (ImGui::Checkbox("Works from any direction", &any)) { E.snapshot(); o.pad_anydir = any; E.changed(); }
                }
                if (o.type == "sound") {
                    const AmbientSound* a = ambient_of(o.kind);
                    ImGui::TextUnformatted("Sound"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##snd", a ? a->name : o.kind.c_str())) {
                        for (int q = 0; q < N_AMBIENT; q++) {
                            if (q == 0 || AMBIENT[q].once != AMBIENT[q - 1].once) ImGui::SeparatorText(AMBIENT[q].once ? "Once" : "Loops");
                            if (ImGui::Selectable(AMBIENT[q].name, a == &AMBIENT[q])) {
                                E.snapshot(); o.kind = AMBIENT[q].key; E.changed();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (a) ImGui::TextDisabled("Full volume within %.0f (the ring), fading past it.", a->full);
                    if (a) ImGui::TextDisabled(a->once ? "Plays once each time it starts." : "Loops once it starts.");
                    if (int nr = oneshot_recordings(o.kind); a && a->once && nr > 1) {
                        ImGui::BeginDisabled(!o.area);
                        const char* vo[3] = {"The first one only", "Take turns", "One at random"};
                        int vcur = !o.variants ? 0 : o.variant_random ? 2 : 1;
                        ImGui::Text("Its %d recordings", nr); ImGui::SetNextItemWidth(-1);
                        if (ImGui::BeginCombo("##svar", vo[vcur])) {
                            for (int q = 0; q < 3; q++) {
                                if (ImGui::Selectable(vo[q], vcur == q) && vcur != q) {
                                    E.snapshot(); o.variants = q != 0; o.variant_random = q == 2; E.changed();
                                }
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q == 0 ? "The first one." : q == 1 ? "The next one for each racer." : "A random one.");
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("%d recordings (the race start plays the first).", nr);
                    }
                    const char* st[2] = {"When the race starts", "When a racer drives into its area"};
                    ImGui::TextUnformatted("Starts"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##sst", st[o.area])) {
                        for (int q = 0; q < 2; q++) if (ImGui::Selectable(st[q], (int)o.area == q) && (int)o.area != q) {
                            E.snapshot(); o.area = q == 1;
                            if (o.area && o.tx == o.x && o.tz == o.z) { o.tz = o.z + 30; o.ty = obj_height(o.tx, o.tz); }
                            if (o.area) g_status = "Drag the orange handle to move its area onto the road.";
                            E.changed();
                        }
                        ImGui::EndCombo();
                    }
                    if (o.area) {
                        float w = 2 * o.aw, d = 2 * o.ad;
                        ImGui::TextUnformatted("Area width"); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat("##saw", &w, 4, 200, "%.0f")) { o.aw = w / 2; E.changed(); }
                        if (ImGui::IsItemActivated()) E.snapshot();
                        ImGui::TextUnformatted("Area length"); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat("##sad", &d, 4, 200, "%.0f")) { o.ad = d / 2; E.changed(); }
                        if (ImGui::IsItemActivated()) E.snapshot();
                        ImGui::TextUnformatted("Area turn"); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat("##say", &o.ayaw, -180, 180, "%.0f")) E.changed();
                        if (ImGui::IsItemActivated()) E.snapshot();
                        ImGui::TextDisabled("Any racer starts it (orange box).");
                    }
                }
                if (o.type == "scenery") {
                    if (ImGui::Checkbox("Collision", &o.collide)) { E.snapshot(); E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Karts hit it as it is drawn: its own triangles - tops are driven on, the rest are walls\n"
                                                                  "(a model of more than 2000 triangles: its box). Off: karts drive through it.");
                    if (o.collide) {                         // which faces collide (user 2026-12-08: "a toggle to decide between front facing
                        static const char* SIDES[] = {"Auto (faces out)", "Front faces", "Back faces", "Both sides"};   // collision, back
                        static const char* KEYS[] = {"", "front", "back", "both"};                                         // facing ... or both")
                        int cur = 0; for (int k = 1; k < 4; k++) if (o.colside == KEYS[k]) cur = k;
                        ImGui::TextUnformatted("Collision sides"); ImGui::SetNextItemWidth(-1);
                        const bool csopen = ImGui::BeginCombo("##colside", SIDES[cur]);   // (an entry hovered: the model green where karts
                        const bool cshov = ImGui::IsItemHovered();                       //  hit it, red where they go through; user 2026-12-08)
                        if (csopen) {
                            for (int k = 0; k < 4; k++) {
                                if (ImGui::Selectable(SIDES[k], k == cur)) { E.snapshot(); o.colside = KEYS[k]; E.changed(); }
                                if (ImGui::IsItemHovered()) g_cside_hi = k;
                            }
                            ImGui::EndCombo();
                        }
                        if (cshov && g_cside_hi < 0) g_cside_hi = cur;
                        if (cshov && !csopen) ImGui::SetTooltip("Which side of its faces karts hit (the model shows green where they hit it, red where they go through).\n"
                                                                      "Auto: each part's faces turned out of it (most models).\n"
                                                                      "Front faces: as the model is drawn. Back faces: turned round.\n"
                                                                      "Both sides: either way (if a model pushes you into it or lets you through, try this).");
                    }
                }
                if (o.type == "scenery" && o.atomic >= 10000) {     // a whole piece: take parts off (user 2026-12-04: "the loop comes
                    const auto* gp = group_parts(o);                //  with some extra floating wooden planks that are not needed")
                    ImGui::SeparatorText("Parts");
                    if (!gp) {
                        ImGui::TextWrapped("Its parts are not listed in your game assets yet.");
                        ImGui::BeginDisabled(g_cache_job.running());
                        if (ImGui::Button("Read the parts", ImVec2(-1, 0))) start_groups_build();
                        ImGui::EndDisabled();
                    } else {
                        const int n = (int)gp->size(), off = (int)std::count_if(o.hide.begin(), o.hide.end(), [&](int i) { return i >= 0 && i < n; });
                        ImGui::Text("%d of %d parts shown", n - off, n);
                        ImGui::Checkbox("Click parts to take them off", &g_part_pick);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click a part of this piece in the view: it is taken off (the part under the mouse is outlined).\nEsc stops. Tick a part in the list to put it back.");
                        if (!g_real) ImGui::TextDisabled("Turn on Full Models (View) to see the parts.");
                        if (off && ImGui::Button("Put all parts back", ImVec2(-1, 0))) { E.snapshot(); o.hide.clear(); E.changed(); }
                        if (ImGui::BeginChild("##parts", ImVec2(0, std::min(220.0f, n * ImGui::GetFrameHeightWithSpacing() + 8)), ImGuiChildFlags_Borders)) {
                            for (int i = 0; i < n; i++) {
                                bool shown = !part_hidden(o, i);
                                char lb[48]; snprintf(lb, sizeof lb, "Part %d##pt%d", i + 1, i);
                                if (ImGui::Checkbox(lb, &shown)) {
                                    E.snapshot();
                                    if (shown) o.hide.erase(std::remove(o.hide.begin(), o.hide.end(), i), o.hide.end());
                                    else { o.hide.push_back(i); std::sort(o.hide.begin(), o.hide.end()); }
                                    E.changed();
                                }
                                if (ImGui::IsItemHovered()) g_part_hi = i;
                                if (!part_mesh(o, (*gp)[i])) { ImGui::SameLine(); ImGui::TextDisabled("(no model)"); }
                            }
                        }
                        ImGui::EndChild();
                    }
                }
                if (o.type == "house") {
                    ImGui::TextUnformatted("Width"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##hw", &o.hw, 8, 60, "%.0f")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::TextUnformatted("Depth"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##hd", &o.hd, 8, 40, "%.0f")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::TextUnformatted("Floors"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##hf", &o.floors, 1, 6)) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::TextUnformatted("Roof height"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##hr", &o.roof, 2, 14, "%.0f")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::TextUnformatted("Walls / roof / windows"); ImGui::SetNextItemWidth((LW - 28) / 3);
                    if (ImGui::Combo("##hwt", &o.wall_tex, "Brick\0Plaster\0Stone\0")) { E.snapshot(); E.changed(); }
                    ImGui::SameLine(); ImGui::SetNextItemWidth((LW - 28) / 3);
                    if (ImGui::Combo("##hrt", &o.roof_tex, "Tiles\0Slate\0")) { E.snapshot(); E.changed(); }
                    ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##hwn", &o.window_tex, "Style 1\0Style 2\0Style 3\0")) { E.snapshot(); E.changed(); }
                }
                if (o.type == "scenery" || o.type == "breakable" || o.type == "piece" || o.type == "house") {   // its textures, swapped
                    const auto slots = obj_tex_slots(o);   // (user 2026-12-05: "select texture for kickers, ramps, ... and all the game models")
                    ImGui::SeparatorText("Textures");
                    if (slots.empty()) ImGui::TextDisabled(o.type == "piece" ? "Its model is being made..." : "Its model is not in your game assets yet.");
                    else {
                        int swapped = 0; for (auto& s : slots) swapped += o.retex.count(s.key) ? 1 : 0;
                        ImGui::TextDisabled("%d texture%s%s", (int)slots.size(), slots.size() == 1 ? "" : "s", swapped ? (", " + std::to_string(swapped) + " swapped").c_str() : "");
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click a texture to pick a game texture in its place (x: back to its own).\nThe game gets the same: the picked texture is copied in from its track.");
                        if (swapped && ImGui::Button("All its own textures back", ImVec2(-1, 0))) { E.snapshot(); o.retex.clear(); E.changed(); }
                        const float rowh = 26 + 26 + ImGui::GetStyle().ItemSpacing.y * 2 + 4;
                        if (ImGui::BeginChild("##retex", ImVec2(0, std::min(300.0f, slots.size() * rowh + 8)), ImGuiChildFlags_Borders)) {
                            for (int q = 0; q < (int)slots.size(); q++) {
                                const TexSlot& s = slots[q];
                                ImGui::PushID(q);
                                const GLuint t0 = s.png.empty() ? 0 : tex_of(s.png);
                                if (t0) { ImGui::Image((ImTextureID)(intptr_t)t0, ImVec2(22, 22)); ImGui::SameLine(); }
                                ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(s.label.c_str());
                                auto it = o.retex.find(s.key);
                                std::string v = it == o.retex.end() ? std::string() : it->second;
                                if (texture_picker("rt", v, "Its own")) {
                                    E.snapshot();
                                    if (v.empty() || v.substr(v.find(':') + 1) == s.key) o.retex.erase(s.key); else o.retex[s.key] = v;
                                    E.changed();
                                }
                                ImGui::PopID();
                            }
                        }
                        ImGui::EndChild();
                        if (o.type == "piece" && (o.retex.count("top") || o.retex.count("side")))   // (UX 13: its size, times the usual)
                            tex_size_edit("Its textures' size", o.rt_sz, &o.rt_ln);
                    }
                }
                if (o.type == "plant") {
                    ImGui::TextDisabled("Not solid: racers pass through it.");
                }
                if (o.type == "sign" && o.kind == "picture") {    // a picture (the Game models' Picture: user 2026-12-04)
                    bool ch = false, act = false;
                    static const SDL_DialogFileFilter PF[] = {{"Pictures (.png .jpg)", "png;jpg;jpeg;bmp;tga;webp"}};
                    if (o.picture.empty()) ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "No picture chosen yet.");
                    else {
                        ImGui::TextDisabled("Picture"); ImGui::SameLine(); ImGui::TextUnformatted(o.picture.substr(o.picture.find_last_of("/\\") + 1).c_str());
                        if (!file_exists(model_full(o.picture, E.path))) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "(missing)"); }
                    }
                    if (ImGui::Button(o.picture.empty() ? "Choose the picture..." : "Change the picture...", ImVec2(-1, 26))) {
                        g_pick_sign = E.obj;
                        SDL_ShowOpenFileDialog(on_model_pick, nullptr, win, PF, 1, o.picture.empty() ? (E.path.empty() ? nullptr : dir_of(absolute_path(E.path)).c_str()) : dir_of(model_full(o.picture, E.path)).c_str(), false);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A PNG or JPG; its see-through parts stay see-through.");
                    sign_size_ui(o, ch, act);
                    ImGui::TextUnformatted("Height above the ground"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##pcl", &o.lift, 0.0f, 60.0f, "%.1f")) ch = true;
                    act |= ImGui::IsItemActivated();
                    bool board = o.bcol[3] != 0;
                    if (ImGui::Checkbox("A board behind it", &board)) { E.snapshot(); o.bcol[3] = board ? 255 : 0; if (!board) o.post = false; ch = true; }
                    if (board) {
                        float f[3] = {o.bcol[0] / 255.0f, o.bcol[1] / 255.0f, o.bcol[2] / 255.0f};
                        ImGui::TextUnformatted("Board colour"); ImGui::SameLine(110);
                        if (ImGui::ColorEdit3("##pcbc", f, ImGuiColorEditFlags_NoInputs)) { for (int q = 0; q < 3; q++) o.bcol[q] = (int)lroundf(f[q] * 255); ch = true; }
                        act |= ImGui::IsItemActivated();
                        if (ImGui::Checkbox("A post under it##pcp", &o.post)) { E.snapshot(); ch = true; }
                        if (ImGui::Checkbox("Readable from behind too##pcb", &o.two_sided)) { E.snapshot(); ch = true; }
                    } else ImGui::TextDisabled("Without a board it reads mirrored from behind.");
                    bool solid = o.cmode != "none";
                    if (ImGui::Checkbox("Collision##pcs", &solid)) { E.snapshot(); o.cmode = solid ? "box" : "none"; ch = true; }
                    if (act) E.snapshot();
                    if (ch) E.changed();
                    const ModelView* mv = obj_view(o);
                    if (mv && mv->failed) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.45f, 0.4f, 1)); ImGui::TextWrapped("%s", mv->err.c_str()); ImGui::PopStyleColor(); }
                    else ImGui::TextDisabled("Its front faces the arrow; Q / E turn it.");
                } else if (o.type == "sign") {
                    bool ch = false, act = false;
                    if (!o.picture.empty()) {                // (an older sign with a picture on it: it can be taken off; new
                        ImGui::TextDisabled("Picture"); ImGui::SameLine(); ImGui::TextUnformatted(o.picture.substr(o.picture.find_last_of("/\\") + 1).c_str());
                        ImGui::SameLine();                   //  pictures: the Game models' Picture)
                        if (ImGui::SmallButton("No picture")) { E.snapshot(); o.picture.clear(); E.changed(); }
                    }
                    ImGui::TextUnformatted(o.picture.empty() ? "Text (Enter: a new line)" : "Text under it (empty: the picture alone)");
                    char buf[512]; snprintf(buf, sizeof buf, "%s", o.text.c_str());
                    if (ImGui::InputTextMultiline("##sgt", buf, sizeof buf, ImVec2(-1, ImGui::GetTextLineHeight() * 3.6f))) { o.text = buf; ch = true; }
                    act |= ImGui::IsItemActivated();
                    static const char* FONT_KEY[] = {"bold", "regular", "impact", "comic", "serif"};
                    int fi = 0; for (int q = 0; q < 5; q++) if (o.font == FONT_KEY[q]) fi = q;
                    ImGui::TextUnformatted("Font"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##sgf", &fi, "Bold\0Regular\0Impact\0Comic\0Serif\0")) { E.snapshot(); o.font = FONT_KEY[fi]; ch = true; }
                    sign_size_ui(o, ch, act);
                    ImGui::TextUnformatted("Height above the ground"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##sgl", &o.lift, 0.0f, 60.0f, "%.1f")) ch = true;
                    act |= ImGui::IsItemActivated();
                    auto colour = [&](const char* lab, const char* id, int* v, bool alpha) {
                        float f[4] = {v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f, v[3] / 255.0f};
                        ImGui::TextUnformatted(lab); ImGui::SameLine(110);
                        if (ImGui::ColorEdit3(id, f, ImGuiColorEditFlags_NoInputs)) { for (int q = 0; q < 3; q++) v[q] = (int)lroundf(f[q] * 255); ch = true; }
                        act |= ImGui::IsItemActivated(); (void)alpha;
                    };
                    colour("Text colour", "##sgtc", o.tcol, false);
                    bool floating = o.bcol[3] == 0;
                    if (!floating) { colour("Board colour", "##sgbc", o.bcol, false); }
                    if (ImGui::Checkbox("No board (floating text)", &floating)) { E.snapshot(); o.bcol[3] = floating ? 0 : 255; if (floating) o.post = false; ch = true; }
                    if (ImGui::Checkbox("Outline round the letters", &o.outline)) { E.snapshot(); ch = true; }
                    if (ImGui::Checkbox("A post under it", &o.post)) { E.snapshot(); ch = true; }
                    if (floating) ImGui::TextDisabled("Floating text reads mirrored from behind.");
                    else if (ImGui::Checkbox("Readable from behind too", &o.two_sided)) { E.snapshot(); ch = true; }
                    bool solid = o.cmode != "none";
                    if (ImGui::Checkbox("Collision##sgn", &solid)) { E.snapshot(); o.cmode = solid ? "box" : "none"; ch = true; }
                    if (act) E.snapshot();
                    if (ch) E.changed();
                    const ModelView* mv = obj_view(o);
                    if (mv && mv->failed) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.45f, 0.4f, 1)); ImGui::TextWrapped("%s", mv->err.c_str()); ImGui::PopStyleColor(); }
                    else ImGui::TextDisabled("Its front faces the arrow; R turns it.");
                }
                if (o.type == "model") {
                    const std::string full = model_full(o.file, E.path);
                    auto it = g_models.find(full);
                    ImGui::TextWrapped("%s", o.file.c_str());
                    if (it != g_models.end() && it->second.failed) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.45f, 0.4f, 1)); ImGui::TextWrapped("%s", it->second.err.c_str()); ImGui::PopStyleColor(); }
                    else if (it != g_models.end() && it->second.loaded) {
                        const Mesh& m = it->second.mesh;
                        ImGui::TextDisabled("%d triangles, %.1f x %.1f x %.1f", it->second.tris, (m.hi[0] - m.lo[0]) * o.scale, (m.hi[1] - m.lo[1]) * o.scale, (m.hi[2] - m.lo[2]) * o.scale);
                    } else ImGui::TextDisabled("Reading it...");
                    int cm = o.cmode == "mesh" ? 1 : o.cmode == "none" ? 2 : 0;
                    ImGui::TextUnformatted("Collision"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##mcol", &cm, "A box round it\0Its own shape\0None\0")) { E.snapshot(); o.cmode = cm == 1 ? "mesh" : cm == 2 ? "none" : "box"; E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Up to 6000 triangles (more: a box).");
                    if (ImGui::Button("Read the file again", ImVec2(-1, 24)) && it != g_models.end()) { remove((model_dir(full) + "/mesh.sncm").c_str()); it->second.time = -2; }
                }
                if (fixed_creature(o)) ImGui::TextWrapped(o.kind == "frog" ? "Swamp's giant frog: every 2 seconds its tongue lashes out and spins racers it hits."
                                                                             : "Dragon's Lair's knight statue: every 1.2 seconds its hammer swings down and knocks racers away.");
                else if ((o.type == "knight" || o.type == "creature")) {
                    ImGui::TextWrapped("Path: %d points. Drag the small squares to move them.", (int)o.path.size());
                    if (ImGui::Button(E.adding_path ? "Done adding points" : "Add path points", ImVec2(-1, 28))) E.adding_path = !E.adding_path;
                    if (E.adding_path) ImGui::TextWrapped("Click the road to add points to the end of the loop.");
                    if (ImGui::Button("Clear the path", ImVec2(-1, 28))) { E.snapshot(); o.path.clear(); E.changed(); }
                }
                if (o.type == "mover") {
                    const MoverKind& mk = MOVER_KINDS[mover_kind_of(o.kind)];
                    { float w = mk.w; if (o.kind == "floodgate" && !o.file.empty()) { auto it = g_models.find(model_full(o.file, E.path));   // (its own model: its width)
                      if (it != g_models.end() && it->second.loaded) w = (it->second.mesh.hi[0] - it->second.mesh.lo[0]) * o.scale; }
                      if (o.kind == "bridge") ImGui::TextWrapped("%s %d: %.1f wide, %.1f from hinge to hinge.", mk.name, o.mid, w * o.mv_size, mk.d * o.mv_size);
                      else ImGui::TextWrapped("%s %d: %.1f wide.", mk.name, o.mid, w); }
                    bool so = o.start_open;
                    if (ImGui::Checkbox("Open at the start", &so)) { E.snapshot(); o.start_open = so; E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open when the race starts: its levers close it for their time.");
                    {   // its movement (trackbuild mover "clip"): the game's own, or ours
                        const bool trap = o.kind == "trapdoor", bridge = o.kind == "bridge";
                        // how it moves: always shown; the game's own movement until a value is changed (then its own)
                        ImGui::SeparatorText(o.own_move ? "How it moves (its own)" : "How it moves (the game's)");
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip(trap ? "The game's: 90 degrees in 0.5 s." : bridge ? "The game's: 30 degrees, 6 s." : "The game's: up 15 in 2 s. Racers in its way are pushed, on it carried.");
                        Obj stock = o;                       // (the game's values, shown until one is changed)
                        if (!o.own_move) { stock.mv_secs = mk.secs; stock.mv_swing = stock.mv_swing2 = mk.swing; stock.mv_move[0] = stock.mv_move[2] = 0;
                                           stock.mv_move[1] = trap || bridge ? 0 : mk.rise; stock.mv_turn[0] = stock.mv_turn[1] = stock.mv_turn[2] = 0; }
                        Obj& m = o.own_move ? o : stock;
                        bool mv_changed = false;
                        {
                            Obj& o = m;                      // (the fields below edit m)
                            auto drag = [&](const char* lab, float* v, int n, float sp, float lo, float hi, const char* fmt, const char* tip) {
                                bool ch = n == 1 ? ImGui::DragFloat(lab, v, sp, lo, hi, fmt) : ImGui::DragFloat3(lab, v, sp, lo, hi, fmt);
                                if (ImGui::IsItemActivated()) E.snapshot();
                                if (ImGui::IsItemHovered() && tip) ImGui::SetTooltip("%s", tip);
                                if (ch) { for (int i = 0; i < n; i++) v[i] = std::clamp(v[i], lo, hi); E.geo_dirty = true; E.dirty = true; mv_changed = true; }
                            };
                            drag("Seconds", &o.mv_secs, 1, 0.05f, 0.1f, 60, "%.2f s", "How long it takes to open (and to shut).");
                            if (trap) {
                                drag("Back leaf", &o.mv_swing, 1, 1, -180, 180, "%.0f deg", "How far the back leaf swings down (90: hanging straight down; minus: up).");
                                drag("Front leaf", &o.mv_swing2, 1, 1, -180, 180, "%.0f deg", "How far the front leaf swings down (90: hanging straight down; minus: up).");
                            } else if (bridge) drag("Raised", &o.mv_swing, 1, 1, 0, 80, "%.0f deg", "How far its leaves are raised when shut (the game's: 30; 0: flat). The beams and chains follow.");
                            else {
                                drag("Move", o.mv_move, 3, 0.1f, -100, 100, "%.1f", "Where it goes when open: sideways, up, forward (forward = the way it faces).");
                                drag("Turn", o.mv_turn, 3, 1, -360, 360, "%.0f", "How it turns when open, degrees: tip forward, turn round (seen from above),\n"
                                                                                  "lean sideways. 90 tip lays it flat on its face: a bridge racers drive over.");
                            }
                            bool ez = o.mv_ease;
                            if (ImGui::Checkbox("Smooth start and stop", &ez)) { E.snapshot(); o.mv_ease = ez; mv_changed = true; E.changed(); }
                        }
                        if (mv_changed && !o.own_move) { o = stock; o.own_move = true; E.changed(); }
                        if (o.own_move && ImGui::Button("The game's own movement again", ImVec2(-1, 24))) { E.snapshot(); o.own_move = false; E.changed(); }
                        float pv = E.mv_preview < 0 ? (o.start_open ? 1.0f : 0.0f) : E.mv_preview;
                        if (ImGui::SliderFloat("Preview", &pv, 0, 1, pv <= 0.001f ? "shut" : pv >= 0.999f ? "open" : "%.2f")) E.mv_preview = pv;
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shows it this far open (the blue outline: where it ends up). Not saved.");
                        {                                // its own model (trackbuild.mover_models): in place of the stock one
                            if (o.file.empty()) {
                                if (ImGui::Button("Use your own model...", ImVec2(-1, 26))) {
                                    g_pick_mover = E.obj;
                                    static const SDL_DialogFileFilter MF[] = {{"3D models (.obj .gltf .glb .fbx .dae .blend ...)", MODEL_FILTER_EXT}};
                                    SDL_ShowOpenFileDialog(on_model_pick, nullptr, win, MF, 1, E.path.empty() ? nullptr : dir_of(absolute_path(E.path)).c_str(), false);
                                }
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip(o.kind == "floodgate" ? "Your own model for the gate (up to 15000 triangles)." : "Your own model, cut in two for the leaves (up to 15000 triangles).");
                            } else {
                                const std::string full = model_full(o.file, E.path);
                                auto it = g_models.find(full);
                                ImGui::TextWrapped("Model: %s", o.file.c_str());
                                if (it != g_models.end() && it->second.failed) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.45f, 0.4f, 1)); ImGui::TextWrapped("%s", it->second.err.c_str()); ImGui::PopStyleColor(); }
                                else if (it != g_models.end() && it->second.loaded) {
                                    const Mesh& m = it->second.mesh;
                                    ImGui::TextDisabled("%d triangles, %.1f x %.1f x %.1f%s", it->second.tris, (m.hi[0] - m.lo[0]) * o.scale, (m.hi[1] - m.lo[1]) * o.scale,
                                                        (m.hi[2] - m.lo[2]) * o.scale, it->second.tris > 15000 ? " - too many: the stock one instead" : "");
                                } else ImGui::TextDisabled("Reading it...");
                                if (!o.own_hull) {
                                    int hs = o.hull_shape ? 1 : 0;
                                    ImGui::SetNextItemWidth(-60);
                                    if (ImGui::Combo("Collision##mvhs", &hs, "A box round it\0Its own shape\0")) { E.snapshot(); o.hull_shape = hs == 1; E.changed(); }
                                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("What racers hit (yellow).");
                                }
                                if (ImGui::Button(o.kind == "floodgate" ? "The wooden gate again" : "Its stock look again", ImVec2(-1, 24))) { E.snapshot(); o.file.clear(); o.scale = 1; o.hull_shape = false; E.changed(); }
                            }
                            if (o.kind == "floodgate") {     // (the gate's own collision box)
                            bool oh = o.own_hull;
                            if (ImGui::Checkbox("Its own collision box", &oh)) {
                                E.snapshot(); o.own_hull = oh;
                                if (oh) { o.hull_w = mk.w; o.hull_h = mk.h; o.hull_d = mk.d; o.hull_at[0] = o.hull_at[1] = o.hull_at[2] = 0; }
                                E.changed();
                            }
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("What racers hit (yellow), moving with the gate. Wider than the road closes the open ground.");
                            if (o.own_hull) {
                                float sz[3] = {o.hull_w, o.hull_h, o.hull_d};
                                if (ImGui::DragFloat3("Size", sz, 0.1f, 0.2f, 60, "%.1f")) { o.hull_w = std::clamp(sz[0], 0.2f, 60.0f); o.hull_h = std::clamp(sz[1], 0.2f, 60.0f);
                                                                                          o.hull_d = std::clamp(sz[2], 0.2f, 60.0f); E.geo_dirty = true; E.dirty = true; }
                                if (ImGui::IsItemActivated()) E.snapshot();
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Across, up, along.");
                                if (ImGui::DragFloat3("At", o.hull_at, 0.1f, -60, 60, "%.1f")) { E.geo_dirty = true; E.dirty = true; }
                                if (ImGui::IsItemActivated()) E.snapshot();
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its bottom middle from the gate's: sideways, up, forward.");
                            }
                            }
                        }
                    }
                    const std::string by = worked_by(o.mid);
                    ImGui::TextDisabled("%s", by.empty() ? (o.start_open ? "No lever closes it: it stays open." : "No lever opens it: it stays shut.") : ("Works when " + by + ".").c_str());
                    if (o.kind == "bridge") ImGui::TextWrapped("AI racers drive over it raised or lowered (raised: they jump the gap).");
                    else {   // route change (trackbuild gates.txt, port aigate.c): the AI racers' way while it is shut
                        std::vector<Hit> hits; E.net.surface(o.x, o.z, 0, hits);
                        int on = -1;
                        for (auto& h : hits) if (h.road && h.r >= 0) { on = h.r; break; }
                        if (on >= 0)
                            ImGui::TextWrapped("%s", E.net.R[on].race ? "Shut: AI racers take another way, or wait." : "Shut: AI racers take the other way.");
                    }
                }
                if ((o.type == "launch" || o.type == "boost") && o.mid >= 0) {   // a pad a lever works: off until pulled
                    std::string by;
                    for (int q = 0; q < (int)E.trk.objects.size(); q++) { const Obj& l = E.trk.objects[q]; if (l.type == "lever") for (int id : l.opens) if (id == o.mid) by += (by.empty() ? "" : ", ") + std::string("lever ") + std::to_string(q + 1); }
                    by = worked_by(o.mid);
                    if (!by.empty()) ImGui::TextWrapped("Off until %s; then on for its time.", by.c_str());
                }
                if (o.type == "unused") {                    // the game's unused entities: what is known, the area's size
                    const UnusedKind& uk = UNUSED_KINDS[unused_kind_of(o.kind)];
                    ImGui::SeparatorText(uk.name);
                    ImGui::TextWrapped("%s", uk.tip);
                    ImGui::TextDisabled("Never used in the game's own tracks: it may not work, or may crash the race.");
                    if (uk.area) {
                        ImGui::TextUnformatted("Area half width"); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat("##unsz", &o.size, 1, 40, "%.0f")) E.changed();
                        if (ImGui::IsItemActivated()) E.snapshot();
                    }
                }
                if (o.type == "counter") {                   // a counter (Suburbs' COUNTER_COUNTER): links count, it fires at its number
                    ImGui::SeparatorText("Counts up to");
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderInt("##ccount", &o.ccount, 1, 50, "%d")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    bool ag = o.again;
                    if (ImGui::Checkbox("Then counts again from 0", &ag)) { E.snapshot(); o.again = ag; E.changed(); }
                    ImGui::TextWrapped("Link it in Logic nodes.");
                    if (ImGui::Button("Open the logic nodes", ImVec2(-1, 28))) g_nodes_open = true;
                }
                if (o.type == "timer") {                     // the rule card: every N s -> these for M s (Fiona's Castle's flames)
                    ImGui::SeparatorText("Every few seconds");
                    ImGui::TextUnformatted("every"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##tevery", &o.every, 2, 120, "%.1f seconds")) { o.otime = std::min(o.otime, o.every - 0.5f); E.changed(); }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (rule_targets(o, "tm") == 0) ImGui::TextDisabled("Place a gate, a trapdoor, a pad or a spin patch first.");
                    ImGui::TextUnformatted("for"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##ttime", &o.otime, 0.5f, std::max(1.0f, o.every - 0.5f), "%.1f seconds")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then they go back (gates as they were, pads and spin patches off) until the next time.");
                    ImGui::TextUnformatted("wait first"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##tdelay", &o.delay, 0, 60, o.delay <= 0 ? "no more" : "%.1f s more")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Several timers with the same time but different waits take turns.");
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)); ImGui::TextWrapped("First %.1f s after the green light, then every %.1f s.", o.delay + o.every, o.every); ImGui::PopStyleColor();
                }
                if (o.type == "breakable") {                 // the rule card: when a racer smashes it -> these (Swamp's outhouse)
                    ImGui::SeparatorText("When Broken");
                    if (rule_targets(o, "bk") == 0) ImGui::TextDisabled("Nothing to set off yet: place a gate, a trapdoor or a pad, or:");
                    if (ImGui::Button("New spin patch where it falls", ImVec2(-1, 28))) {   // (as Swamp's outhouse: its wreck spins racers out)
                        std::vector<Hit> hits; E.net.surface(o.x, o.z, 0, hits);
                        float best = -1e9f; for (auto& x : hits) if (x.road) best = std::max(best, x.h);
                        E.snapshot();
                        Hazard h; h.kind = 1; h.x = o.x; h.z = o.z; h.y = best > -1e8f ? best : o.y; h.radius = 6; h.mid = next_mover_id();
                        E.trk.hazards.push_back(h); o.opens.push_back(h.mid); E.changed();
                        g_status = best > -1e8f ? "Spin patch added under it: off until a racer smashes it (size: Road tool, Hazards)." : "Spin patch added, but not on a road: it is left out until you drag it onto one (Road tool).";
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("As Swamp's outhouse: once it is smashed, its wreck spins out the racers who drive over it.");
                    if (!o.opens.empty()) {
                        ImGui::TextUnformatted("for"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                        if (ImGui::SliderFloat("##btime", &o.otime, 0, 60, o.otime <= 0 ? "good (it stays)" : "%.0f seconds")) E.changed();
                        if (ImGui::IsItemActivated()) E.snapshot();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then they go back (spin patches and pads off again, gates as they were). 0: they stay so.");
                    }
                }
                if (o.type == "lever") {                     // the rule card: when a racer drives into it -> open these for N s
                    ImGui::SeparatorText("When a racer pulls it");
                    const int nm = rule_targets(o, "lv");
                    if (!nm) ImGui::TextDisabled("Place a gate, a trapdoor or a pad first (buttons above).");
                    ImGui::TextUnformatted("for"); ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##ltime", &o.otime, 0, 60, o.otime <= 0 ? "good (it stays)" : "%.0f seconds")) E.changed();
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then they go back (pads off again), and the lever can be pulled again. 0: they stay so.");
                    ImGui::TextUnformatted("Zone across / along"); ImGui::SetNextItemWidth((LW - 24) / 2);
                    float zw = o.aw * 2, zd = o.ad * 2;
                    if (ImGui::SliderFloat("##lzw", &zw, 4, 120, "%.0f")) { o.aw = zw / 2; E.changed(); }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    ImGui::SameLine(); ImGui::SetNextItemWidth(-1);
                    if (ImGui::SliderFloat("##lzd", &zd, 4, 120, "%.0f")) { o.ad = zd / 2; E.changed(); }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Racers who drive into the orange box pull it.");
                }
                }
                if (sig(o) != before) o.autop = false;
                g_picked_h = ImGui::GetCursorPosY() + ImGui::GetScrollY() + 10;
                ImGui::End();
                if (deleted) { E.snapshot(); E.trk.objects.erase(E.trk.objects.begin() + E.obj); E.obj = -1; E.changed(); }
            }
        }
        if (tool == 2 && ((E.haz >= 0 && E.haz < (int)E.trk.hazards.size()) || (E.zone >= 0 && E.zone < (int)E.trk.zones.size()))) {
            // the picked pit / spin patch / zone: its settings in the Picked window, as objects' (UX 13: "Hazards are not using the
            // right side panel for settings. Make it the same as object options")
            const bool isz = !(E.haz >= 0 && E.haz < (int)E.trk.hazards.size());
            const float ph = std::clamp(g_picked_h, 120.0f, W.y - TOP - BOT);
            g_picked_used_h = ph; g_picked_shown = true;
            ImGui::SetNextWindowPos(ImVec2(g_panels_hidden ? W.x + 50 : W.x - RIGHT, TOP)); ImGui::SetNextWindowSize(ImVec2(RIGHT, ph));
            ImGui::SetNextWindowSizeConstraints(ImVec2(300, ph), ImVec2(right_max, ph));
            ImGui::Begin("picked", nullptr, (FIX & ~ImGuiWindowFlags_NoResize) | ImGuiWindowFlags_NoFocusOnAppearing);
            right_edge(TOP);
            bool deleted = false;
            {   // its name; Copy / Paste its settings, Delete, deselect
                const float bw = 52, sp = ImGui::GetStyle().ItemSpacing.x;
                const std::string nm = isz ? zone_label(E.zone) : (E.trk.hazards[E.haz].kind ? "Spin patch " : "Pit ") + std::to_string(E.haz + 1);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.75f, 0.85f, 1, 1)); ImGui::TextUnformatted(nm.c_str()); ImGui::PopStyleColor();
                ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - (bw * 3 + 24 + sp * 3)));
                if (ImGui::SmallButton("Copy")) { if (isz) { g_zprop = E.trk.zones[E.zone]; g_zprop_has = true; } else { g_hprop = E.trk.hazards[E.haz]; g_hprop_has = true; } g_status = "Settings copied."; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy its settings (Ctrl+C copies it whole: Ctrl+V pastes it under the mouse)");
                ImGui::SameLine();
                const bool can = isz ? g_zprop_has : g_hprop_has && g_hprop.kind == E.trk.hazards[E.haz].kind;
                ImGui::BeginDisabled(!can);
                if (ImGui::SmallButton("Paste")) {
                    E.snapshot();
                    if (isz) { Zone& z = E.trk.zones[E.zone]; const float x = z.x, y = z.y, zz = z.z; z = g_zprop; z.x = x; z.y = y; z.z = zz; }
                    else { Hazard& h = E.trk.hazards[E.haz]; const float x = h.x, y = h.y, zz = h.z; const int mid = h.mid; h = g_hprop; h.x = x; h.y = y; h.z = zz; h.mid = mid; pit_sync(h); }
                    E.changed();
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Paste copied settings onto it (it stays where it is)");
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) deleted = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("X")) { E.haz = -1; E.zone = -1; g_pit_draw = false; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Done");
            }
            auto slider = [&](const char* label, const char* id, float* v, float lo, float hi, const char* fmt = "%.0f") {
                ImGui::TextUnformatted(label); ImGui::SetNextItemWidth(-1);
                const bool ch = ImGui::SliderFloat(id, v, lo, hi, fmt);
                if (ch) { E.geo_dirty = true; E.dirty = true; }
                if (ImGui::IsItemActivated()) E.snapshot();
                if (ImGui::IsItemDeactivatedAfterEdit()) E.changed();
                return ch;
            };
            if (!isz && !deleted) {
                Hazard& h = E.trk.hazards[E.haz];
                {   float pp[3] = {h.x, h.y, h.z};
                    ImGui::TextUnformatted("Position (X, Y, Z)"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat3("##hpos", pp, 0.25f, 0, 0, "%.1f")) { h.x = pp[0]; h.y = pp[1]; h.z = pp[2]; pit_sync(h); E.geo_dirty = true; E.dirty = true; }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemDeactivatedAfterEdit()) E.changed();
                }
                if (h.kind == 0) {
                    int sh = std::clamp(h.shape, 0, 2);
                    ImGui::TextUnformatted("Shape"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##pshape", &sh, "Round\0Square\0Custom\0")) {
                        E.snapshot();
                        if (sh == 2 && h.outline.size() < 3) {   // (custom: its present shape's corners to start from; 12 for a round one)
                            std::vector<std::array<float, 2>> loc;
                            if (h.shape == 1) loc = {{-h.w, -h.d}, {h.w, -h.d}, {h.w, h.d}, {-h.w, h.d}};
                            else for (int q = 0; q < 12; q++) loc.push_back({h.w * cosf(6.2831853f * q / 12), h.d * sinf(6.2831853f * q / 12)});
                            h.outline = loc;
                        }
                        h.shape = sh; pit_sync(h); E.changed();
                    }
                    if (h.shape != 2) {
                        float w2 = h.w * 2, d2 = h.d * 2;
                        if (slider("Width", "##pw", &w2, 2 * PIT_SIZE_MIN, 2 * PIT_SIZE_MAX)) { h.w = w2 / 2; pit_sync(h); }
                        if (slider("Length", "##pd", &d2, 2 * PIT_SIZE_MIN, 2 * PIT_SIZE_MAX)) { h.d = d2 / 2; pit_sync(h); }
                    } else {
                        ImGui::PushTextWrapPos(0);
                        ImGui::TextDisabled("Drag its corners in the view, or draw a new shape: it cuts the road and the ground the same way.");
                        ImGui::PopTextWrapPos();
                        if (ImGui::Button(g_pit_draw ? "Drawing: click corners, Enter: done" : "Draw the shape", ImVec2(-1, 26))) {
                            g_pit_draw = !g_pit_draw; g_pit_pts.clear();
                            if (g_pit_draw) g_status = "Click the pit's corners round it in the view. Enter or a click on the first corner: done. Esc: stop.";
                        }
                    }
                    if (slider("Rotation", "##pyaw", &h.yaw, -180, 180, "%.0f deg")) pit_sync(h);
                    slider("Depth of its walls", "##pdep", &h.depth, PIT_DEPTH_MIN, PIT_DEPTH_MAX);
                    ImGui::SeparatorText("Walls");
                    {   std::string v = h.wall_tex;
                        if (texture_picker("pwall", v, h.fog ? "Stone (default)" : "Grey stone (default)")) { E.snapshot(); h.wall_tex = v; E.changed(); } }
                    tex_size_edit("Wall texture size", h.wall_sz, &h.wall_ln);
                    ImGui::SeparatorText("Bottom");
                    if (ImGui::Checkbox("A bottom of its own", &h.bottom)) { E.snapshot(); E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A floor racers see down the pit. They respawn as they reach it.\nOff: the shaft goes down into the dark.");
                    if (h.bottom) {
                        slider("Bottom under the road", "##pbd", &h.bottom_depth, 1, PIT_DEPTH_MAX);
                        std::string v = h.bottom_tex;
                        if (texture_picker("pbot", v, "Riverbed (default)")) { E.snapshot(); h.bottom_tex = v; E.changed(); }
                        tex_size_edit("Bottom texture size", h.bottom_sz, &h.bottom_ln);
                    }
                    ImGui::SeparatorText("Dark fog");
                    if (ImGui::Checkbox("Dark fog down the pit", &h.fog)) { E.snapshot(); E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Darker and darker the deeper it goes: the pit looks deeper than it is.");
                    if (h.fog) {
                        float pc = h.fog_dark * 100;
                        if (slider("Darkness at the bottom", "##pfd", &pc, 0, 100, "%.0f %%")) h.fog_dark = pc / 100;
                        slider("Starts under the road", "##pff", &h.fog_from, 0, 60, "%.1f");
                    }
                } else {
                    float d = h.radius * 2;
                    if (slider("Size", "##hs", &d, 2 * HAZ_MIN, 2 * HAZ_MAX)) h.radius = d / 2;
                    ImGui::TextUnformatted("Texture");
                    {   std::string v = h.tex;
                        if (texture_picker("spint", v, "Red and white stripes (default)")) { E.snapshot(); h.tex = v; E.changed(); } }
                    if (!h.tex.empty()) tex_size_edit("Texture size", h.tex_sz, &h.tex_ln);
                    const std::string by = worked_by(h.mid);
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextDisabled("%s", by.empty() ? "On from the start. A lever, a breakable or a timer can turn it on instead (their settings)."
                                                         : ("Off until " + by + ". It is not drawn: racers do not see it coming.").c_str());
                    ImGui::PopTextWrapPos();
                }
            } else if (!deleted) {
                Zone& z = E.trk.zones[E.zone];
                {   float pp[3] = {z.x, z.y, z.z};
                    ImGui::TextUnformatted("Position (X, Y, Z)"); ImGui::SetNextItemWidth(-1);
                    if (ImGui::DragFloat3("##zpos", pp, 0.25f, 0, 0, "%.1f")) { z.x = pp[0]; z.y = pp[1]; z.z = pp[2]; E.geo_dirty = true; E.dirty = true; }
                    if (ImGui::IsItemActivated()) E.snapshot();
                    if (ImGui::IsItemDeactivatedAfterEdit()) E.changed();
                }
                int act = z.act;
                ImGui::TextUnformatted("What it does"); ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##zact", &act, "Respawns racers\0Water (slows racers)\0")) {
                    E.snapshot(); z.act = act;
                    if (z.act == 1 && z.show == 2) z.show = 1;
                    if (z.act == 1 && z.show == 0) z.show = 1;
                    zone_sync(z); E.changed();
                }
                int show = z.show;
                ImGui::TextUnformatted("Look"); ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##zshow", &show, "None (not seen)\0Water\0Lava\0Texture\0")) { E.snapshot(); z.show = show; if (show == 3 && z.tex.empty()) z.tex = "r04_suburbs:sub_water"; zone_sync(z); E.changed(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(z.act ? "Water shown as nothing still slows racers." : "Shown as nothing: an invisible box from its top down.\nShown: racers who touch its surface respawn.");
                if (z.show == 1 || z.show == 2) {               // its look: the themes with water / lava of their own
                    const bool lav = z.show == 2;
                    const Theme* cur = nullptr; for (auto& th : g_themes) if (th.key == z.look) cur = &th;
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##zlook", cur && !cur->liquid[lav].empty() ? cur->name.c_str() : (lav ? "Dragon's Lair" : "Suburbs"))) {
                        for (auto& th : g_themes)
                            if (!th.liquid[lav].empty() && ImGui::Selectable(th.name.c_str(), cur == &th)) { E.snapshot(); z.look = th.key; E.changed(); }
                        ImGui::EndCombo();
                    }
                }
                if (z.show == 3) { std::string v = z.tex; if (texture_picker("ztex", v, "Pick a texture...") && !v.empty()) { E.snapshot(); z.tex = v; E.changed(); } }
                if (z.show != 0) {
                    tex_size_edit("Texture size", z.tex_sz, &z.tex_ln);
                    slider("Animation speed", "##zspd", &z.speed, 0, 5, z.speed <= 0 ? "still" : "%.2f x");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How fast its texture flows (1: as in the game; 0: still).\nZones with the same texture flow alike.");
                }
                ImGui::SeparatorText("Size");
                int shape = z.round ? 1 : 0;
                ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##zshape", &shape, "Box\0Round\0")) { E.snapshot(); z.round = shape == 1; E.changed(); }
                float w2 = z.w * 2, d2 = z.d * 2;
                if (slider("Width", "##zw", &w2, 2 * ZONE_MIN, 2 * ZONE_MAX)) z.w = w2 / 2;
                if (slider("Length", "##zd", &d2, 2 * ZONE_MIN, 2 * ZONE_MAX)) z.d = d2 / 2;
                slider("Rotation", "##zyaw", &z.yaw, -180, 180, "%.0f deg");
                slider(z.kind == 0 ? "Top" : "Surface height", "##zy", &z.y, -60, 140, "%.1f");
                if (z.kind == 0) slider("Height of the box", "##zdep", &z.depth, 1, 60);
                if (z.kind == 2) {
                    if (ImGui::Checkbox("Water level: water only where the ground is lower", &z.fill)) { E.snapshot(); E.changed(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("No pool is dug. Shape the ground yourself (Ground tool): the water lies wherever the ground\ninside this zone is lower than the Surface height, and racers drive through it on the ground.\nMake the zone large enough to cover the whole hollow.");
                    if (z.fill) {
                        if (ImGui::Checkbox("Racers respawn in deep water", &z.deep)) { E.snapshot(); E.changed(); }
                        if (z.deep) slider("They respawn where the water is deeper than", "##zdep", &z.depth, 0.5f, 20, "%.1f");
                    } else {
                        if (ImGui::Checkbox("Deep (no floor: racers who fall in respawn)", &z.deep)) { E.snapshot(); E.changed(); }
                        if (!z.deep) slider("Depth (its floor under the surface)", "##zdep", &z.depth, 0.5f, 20, "%.1f");
                    }
                }
            }
            g_picked_h = ImGui::GetCursorPosY() + ImGui::GetScrollY() + 10;
            ImGui::End();
            if (deleted) {
                E.snapshot();
                if (isz) { E.trk.zones.erase(E.trk.zones.begin() + E.zone); E.zone = -1; }
                else { E.trk.hazards.erase(E.trk.hazards.begin() + E.haz); E.haz = -1; }
                g_pit_draw = false; E.changed();
            }
        }
        ImGui::End();

        // the right panel under the Picked window (user 2026-12-08: Collision to the top bar, Game assets to the File menu;
        // Library, Checks and Problems gone - "This will also give more room for settings"): its left edge drags the width
        const float rpy = g_picked_shown ? g_picked_used_h : 0;   // (below the Picked window)
        if (W.y - TOP - BOT - rpy > 40) {
            ImGui::SetNextWindowPos(ImVec2(g_panels_hidden ? W.x + 50 : W.x - RIGHT, TOP + rpy)); ImGui::SetNextWindowSize(ImVec2(RIGHT, W.y - TOP - BOT - rpy));
            ImGui::SetNextWindowSizeConstraints(ImVec2(300, W.y - TOP - BOT - rpy), ImVec2(right_max, W.y - TOP - BOT - rpy));
            ImGui::Begin("library", nullptr, FIX & ~ImGuiWindowFlags_NoResize);
            right_edge(TOP + rpy);
            if (!g_picked_shown) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Click an object to see its settings here."); ImGui::PopTextWrapPos(); }
            ImGui::End();
        }
        std::vector<Issue> all_issues = E.issues;           // (the 3D view's problem markers; and the collision view's, while it is of these edits)
        if (col_current()) all_issues.insert(all_issues.end(), g_col.issues.begin(), g_col.issues.end());

        ImGui::SetNextWindowPos(ImVec2(0, W.y - BOT)); ImGui::SetNextWindowSize(ImVec2(W.x, BOT));
        ImGui::Begin("status", nullptr, FIX | ImGuiWindowFlags_NoScrollbar);
        {   // the budget meter: one bar per limit (Check collision and budget, Test or Export measure it)
            const bool cur = budget_current();
            ImGui::TextDisabled("Budget"); ImGui::SameLine();
            if (!g_budget.loaded) ImGui::TextDisabled("- from Check collision, Test or Export.");
            else {
                for (auto& it : g_budget.items) {
                    const double f = it.lim > 0 ? it.use / it.lim : 0;
                    ImGui::SameLine(0, 14); ImGui::TextUnformatted(it.name); ImGui::SameLine(0, 6);
                    const ImVec4 c = cur ? budget_color(f) : ImVec4(0.5f, 0.5f, 0.55f, 1);
                    const ImVec2 p = ImGui::GetCursorScreenPos(); const float h = ImGui::GetTextLineHeight(), bw = 70;
                    ImGui::Dummy(ImVec2(bw, h));                  // (a bar of its own: the labels keep the text's baseline)
                    bool hov = ImGui::IsItemHovered();
                    ImDrawList* bl = ImGui::GetWindowDrawList();
                    bl->AddRectFilled(p, ImVec2(p.x + bw, p.y + h), IM_COL32(45, 50, 62, 255), 3);
                    bl->AddRectFilled(p, ImVec2(p.x + bw * (float)std::min(1.0, f), p.y + h), ImGui::GetColorU32(c), 3);
                    ImGui::SameLine(0, 5); ImGui::TextColored(c, "%.0f%%", f * 100);
                    hov |= ImGui::IsItemHovered();
                    if (hov) ImGui::SetTooltip("%s\nYellow from 80 %%, red at 100 %%.", it.tip.c_str());
                }
                if (!cur) { ImGui::SameLine(0, 14); ImGui::TextColored(ImVec4(1, 0.75f, 0.35f, 1), "(before your last edits)"); }
            }
        }
        ImGui::TextUnformatted(g_status.c_str());
        ImGui::SameLine(W.x - 330);
        ImGui::TextDisabled("%s  camera %.0f %.0f %.0f  %.0f fps", cam.top ? "map view" : "", cam.pos[0], cam.pos[1], cam.pos[2], fps);
        ImGui::End();

        if (g_nodes_open) nodes_window(vp_x, vp_y, vp_w, vp_h);   // (over the 3D view)
        if (show_welcome) { ImGui::OpenPopup("Welcome"); show_welcome = false; }
        ImGui::SetNextWindowPos(ImVec2(W.x / 2, W.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Welcome", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("SnC Track Editor");
            ImGui::Separator();
            ImGui::TextWrapped("The editor uses the buildings, objects and textures of your own copy of the game.");
            ImGui::TextWrapped("Pick the folder of your PC port: the one the ISO patcher made from your disc.");
            ImGui::Dummy(ImVec2(420, 6));
            if (ImGui::Button("Get game assets...", ImVec2(200, 36))) { SDL_ShowOpenFolderDialog(on_port, nullptr, win, nullptr, false); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Later", ImVec2(120, 36))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (confirm_new) { ImGui::OpenPopup("New track?"); confirm_new = false; }
        ImGui::SetNextWindowPos(ImVec2(W.x / 2, W.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("New track?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("This track has changes that are not saved.");
            if (ImGui::Button("Start a new track anyway", ImVec2(220, 32))) { E.new_track(); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100, 32))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        static int ux_frames = 0; ux_frames++;
        if (ux_frames == 10 && g_drive_arg >= 0) { drive_start(g_drive_arg); g_drive_arg = -1; }
        if (ux_frames == 12 && g_ctx_arg) { g_ctx_arg = false; g_ctx_req = true; }
        if ((g_ux_test & 2) && ux_frames >= 4 && ux_frames <= 6 && E.trk.objects.size() >= 3) {   // (tests) --hist: a move, a change, a delete
            E.snapshot();
            if (ux_frames == 4) { E.trk.objects[0].x += 10; } else if (ux_frames == 5) { E.trk.objects[1].yaw += 30; E.trk.objects[1].lift += 1; } else { E.trk.objects.erase(E.trk.objects.begin() + 2); }
            E.changed();
        }
        if ((g_ux_test & 8) && ux_frames == 4 && !E.trk.objects.empty()) {   // (tests) --layer: object 0 in a hidden layer, 1 in a locked one
            E.trk.layers = {Layer{"Signs"}, Layer{"Start area"}}; E.trk.layers[0].hidden = true; E.trk.layers[1].locked = true;
            E.trk.objects[0].layer = "Signs"; if (E.trk.objects.size() > 1) E.trk.objects[1].layer = "Start area"; E.changed();
        }
        if ((g_ux_test & 4) && ux_frames == 8) menu_picture_request();
        if ((g_ux_test & 16) && ux_frames == 8 && E.obj >= 0) { E.snapshot(); const int n = along_copies(E.obj, true); E.changed(); fprintf(stderr, "along: %d copies%c", n, 10); }
        if ((g_ux_test & 2) && ux_frames == 12) g_ux_open = 2;
        if ((g_ux_test & 1) && ux_frames == 12) g_ux_open = 1;
        if (g_ctx_req) {                                    // the right-click menu (opens next frame): on the object under the mouse (it is picked)
            g_ctx_req = false;
            int ww, wh; SDL_GetWindowSize(win, &ww, &wh);
            const float cx = g_rc_xy[0] * io.DisplaySize.x / std::max(1, ww), cy = g_rc_xy[1] * io.DisplaySize.y / std::max(1, wh);
            cam.view(eye, fwd); vpm = mul(perspective(1.05f, vp_w / vp_h, 0.5f, 12000.0f), look_at(eye, fwd));
            g_ctx_hit = place_hit(cx, cy, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g_ctx_pt);
            g_ctx_obj = tool == 8 || tool == 1 ? -1 : pick_obj(cx, cy, [&](const Obj& o) { return obj_pickable(o, tool); });   // (the AI and Road tools pick no objects)
            if (g_ctx_obj >= 0 && !in_multi(g_ctx_obj)) { g_multi.clear(); E.obj = g_ctx_obj; tool = obj_tool(E.trk.objects[g_ctx_obj]); }
            g_ctx_open = true; g_ctx_scr[0] = cx; g_ctx_scr[1] = cy;
        }
        drive_step(cam, io.DeltaTime);
        // handles, labels and check marks over the 3D view (behind the panels)
        {   cam.view(eye, fwd);
            int pw0, ph0; SDL_GetWindowSizeInPixels(win, &pw0, &ph0);
            M4 proj = perspective(1.05f, vp_w / vp_h, 0.5f, 12000.0f);
            vpm = mul(proj, look_at(eye, fwd));
            ImDrawList* dl = ImGui::GetBackgroundDrawList();
            dl->PushClipRect(ImVec2(vp_x, vp_y), ImVec2(vp_x + vp_w, vp_y + vp_h), false);
            if (obj_tool(tool) && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && g_multi.size() < 2 && g_view.handles && view_shows(E.trk.objects[E.obj]) && !obj_locked(E.trk.objects[E.obj])) {
                const Obj& o = E.trk.objects[E.obj];       // the gizmo: turning ring + facing handle, height arrow
                const float r = giz_radius(o), a = obj_face(o) * 0.01745329f;
                const ImU32 rc = g_giz == 1 ? IM_COL32(255, 230, 90, 255) : IM_COL32(90, 200, 255, 200);
                ImVec2 prev, sp; bool hp = false;
                V3 rgc; float rgR; const bool rings = giz_roll(o, &rgc, &rgR);   // (the rotate rings: no turn handle)
                for (int q = 0; q <= 12 && !rings; q++) {    // (no ring: a short arc through the turn handle)
                    const float t = a - 0.4f + 0.8f * q / 12;
                    const bool h = to_screen(V3{o.x + sinf(t) * r, o.y + 0.5f, o.z + cosf(t) * r}, &sp);
                    if (h && hp) dl->AddLine(prev, sp, rc, 2.0f);
                    prev = sp; hp = h;
                }
                const ImVec2 ms = ImGui::GetMousePos();      // (the handle under the mouse lights up, as in Blender)
                const int hov = g_giz ? g_giz : E.obj_drag ? 5 : (!ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h ? giz_under(o, ms.x, ms.y) : 0);
                if (hov == 5) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                ImVec2 c0, hf;
                if (!rings && to_screen(V3{o.x, o.y + 0.5f, o.z}, &c0) && to_screen(V3{o.x + sinf(a) * r, o.y + 0.5f, o.z + cosf(a) * r}, &hf)) {
                    const float hr = hov == 1 ? 9.0f : 7.0f;
                    dl->AddCircleFilled(hf, hr, hov == 1 ? IM_COL32(255, 230, 90, 255) : rc);
                    dl->AddCircle(hf, hr, IM_COL32(20, 30, 40, 255), 0, 1.5f);
                }
                if (rings) {                                 // the rotate rings (Blender's): the half facing the camera bright,
                    const V3 c = rgc; const float R = rgR;  //  the far half faint; the one under the mouse / dragged thicker
                    static const ImU32 RC[4] = {IM_COL32(235, 75, 85, 255), IM_COL32(120, 205, 70, 255), IM_COL32(70, 135, 245, 255), IM_COL32(235, 235, 235, 255)};
                    if (hov == 10) { ImVec2 cs, es; if (to_screen(c, &cs) && to_screen(ring_pt(c, R, 9, 0), &es)) dl->AddCircleFilled(cs, hypotf(es.x - cs.x, es.y - cs.y), IM_COL32(255, 255, 255, 22), 64); }
                    for (int h = 9; h >= 6; h--) {
                        const bool hot = hov == h;
                        ImVec2 pv, ps; bool hp2 = false; bool fv = true;
                        for (int q = 0; q <= 64; q++) {
                            const V3 p = ring_pt(c, R, h, q * 0.0981748f);
                            const bool front = h == 9 || (p.x - c.x) * fwd[0] + (p.y - c.y) * fwd[1] + (p.z - c.z) * fwd[2] <= 0.0f;
                            const bool hq = to_screen(p, &ps);
                            if (hq && hp2) {
                                const ImU32 col = (fv && front) || hot ? RC[h - 6] : (RC[h - 6] & 0x00FFFFFFu) | 0x50000000u;
                                dl->AddLine(pv, ps, col, hot ? 3.5f : (fv && front) ? 2.2f : 1.2f);
                            }
                            pv = ps; hp2 = hq; fv = front;
                        }
                    }
                }
                auto arrow = [&](ImVec2 p0, ImVec2 p1, ImU32 c, bool hot) { draw_arrow(dl, p0, p1, c, hot); };
                for (int ax = 3; ax <= 4; ax++) {              // the side arrows: x red, z blue
                    ImVec2 f, t;
                    if (giz_axis(o, ax, f, t, nullptr))
                        arrow(f, t, hov == ax ? IM_COL32(255, 230, 90, 255) : ax == 4 ? IM_COL32(80, 150, 255, 240) : IM_COL32(235, 80, 70, 240), hov == ax);
                }
                ImVec2 b0, b1;                               // the height arrow: green, straight up from the object
                if (giz_axis(o, 2, b0, b1, nullptr)) arrow(b0, b1, hov == 2 ? IM_COL32(255, 230, 90, 255) : IM_COL32(110, 225, 100, 240), hov == 2);
                ImVec2 cm;                                   // the middle dot (drag it: the object moves freely along the ground)
                if (to_screen(V3{o.x, o.y + 0.5f, o.z}, &cm)) {
                    const bool hot = hov == 5; const float cr = hot ? 8.0f : 6.0f;
                    dl->AddCircleFilled(cm, cr + 1.5f, IM_COL32(15, 20, 25, 200));
                    dl->AddCircleFilled(cm, cr, hot ? IM_COL32(255, 230, 90, 255) : IM_COL32(235, 240, 245, 235));
                    const float k = cr * 0.55f; const ImU32 kc = IM_COL32(30, 40, 50, 230);   // (a little cross: it moves any way)
                    dl->AddLine(ImVec2(cm.x - k, cm.y), ImVec2(cm.x + k, cm.y), kc, 1.5f);
                    dl->AddLine(ImVec2(cm.x, cm.y - k), ImVec2(cm.x, cm.y + k), kc, 1.5f);
                }
            }
            if (obj_tool(tool) && g_multi.size() >= 2 && g_view.handles) {   // the group: a dot in its middle to drag it by
                const V3 c = multi_centre(E.trk.objects, g_multi); ImVec2 cm;
                if (to_screen(V3{c.x, c.y + 0.5f, c.z}, &cm)) {
                    const ImVec2 ms = ImGui::GetMousePos();
                    const bool hot = g_group_drag || (!ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h && hypotf(ms.x - cm.x, ms.y - cm.y) < GIZ_MID);
                    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    for (int k : g_multi) { const Obj& m = E.trk.objects[k]; ImVec2 sp; if (to_screen(V3{m.x, m.y + 0.5f, m.z}, &sp)) dl->AddLine(cm, sp, IM_COL32(255, 165, 50, 110), 1.5f); }
                    const float cr = hot ? 9.0f : 7.0f;
                    dl->AddCircleFilled(cm, cr + 1.5f, IM_COL32(15, 20, 25, 200));
                    dl->AddCircleFilled(cm, cr, hot ? IM_COL32(255, 230, 90, 255) : IM_COL32(255, 165, 50, 240));
                    const float k = cr * 0.55f; const ImU32 kc = IM_COL32(30, 40, 50, 230);
                    dl->AddLine(ImVec2(cm.x - k, cm.y), ImVec2(cm.x + k, cm.y), kc, 1.5f);
                    dl->AddLine(ImVec2(cm.x, cm.y - k), ImVec2(cm.x, cm.y + k), kc, 1.5f);
                }
            }
            if (E.obj >= 0 && E.obj < (int)E.trk.objects.size() && (g_part_pick || g_part_hi >= 0) && group_parts(E.trk.objects[E.obj])) {
                const Obj& o = E.trk.objects[E.obj];       // a whole piece's part: the one hovered in the list, or under the mouse
                const ImVec2 ms = ImGui::GetMousePos();
                int hp = g_part_hi;
                if (hp < 0 && !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h) hp = part_under(o, ms.x, ms.y);
                V3 c8[8];
                if (hp >= 0 && part_box(o, hp, c8)) {
                    static const int ED[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                    const ImU32 pc = part_hidden(o, hp) ? IM_COL32(170, 170, 180, 200) : g_part_pick && g_part_hi < 0 ? IM_COL32(255, 90, 60, 255) : IM_COL32(255, 235, 80, 255);
                    for (auto& e2 : ED) { ImVec2 a2, b2; if (to_screen(c8[e2[0]], &a2) && to_screen(c8[e2[1]], &b2)) dl->AddLine(a2, b2, pc, 2.5f); }
                    if (g_part_pick && g_part_hi < 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
            }
            if (g_drop_id && !ImGui::GetIO().WantCaptureMouse) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);   // (the eye dropper waits for a click)
            if (g_rt_hi_obj >= 0 || g_rt_hi_haz >= 0) {    // a trigger drop-down's hovered entry (rule_targets)
                const ImU32 hc = IM_COL32(255, 235, 80, 255);
                const float pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 8.0f);
                V3 at{};
                if (g_rt_hi_obj >= 0 && g_rt_hi_obj < (int)E.trk.objects.size()) {
                    const Obj& t = E.trk.objects[g_rt_hi_obj]; at = V3{t.x, t.y + 2, t.z};
                    V3 c8[8];
                    if (obj_box(t, c8)) {
                        static const int ED[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                        for (auto& e2 : ED) { ImVec2 a2, b2; if (to_screen(c8[e2[0]], &a2) && to_screen(c8[e2[1]], &b2)) dl->AddLine(a2, b2, hc, 3.0f); }
                    } else {
                        const float r = t.type == "boost" || t.type == "launch" ? std::max(3.0f, t.size) : 4.0f; ImVec2 pr; bool hp = false;
                        for (int q = 0; q <= 32; q++) { const float a2 = q * 6.2831853f / 32; ImVec2 sp; const bool h = to_screen(V3{t.x + cosf(a2) * r, t.y + 0.3f, t.z + sinf(a2) * r}, &sp); if (h && hp) dl->AddLine(pr, sp, hc, 3.0f); pr = sp; hp = h; }
                    }
                } else if (g_rt_hi_haz >= 0 && g_rt_hi_haz < (int)E.trk.hazards.size()) {
                    const Hazard& h = E.trk.hazards[g_rt_hi_haz]; at = V3{h.x, h.y + 0.5f, h.z};
                    ImVec2 pr; bool hp = false;
                    for (int q = 0; q <= 32; q++) { const float a2 = q * 6.2831853f / 32; ImVec2 sp; const bool hh = to_screen(V3{h.x + cosf(a2) * h.radius, h.y + 0.3f, h.z + sinf(a2) * h.radius}, &sp); if (hh && hp) dl->AddLine(pr, sp, hc, 3.0f); pr = sp; hp = hh; }
                }
                ImVec2 sc;
                if ((g_rt_hi_obj >= 0 || g_rt_hi_haz >= 0) && to_screen(at, &sc)) {
                    dl->AddCircle(sc, 14 + 8 * pulse, hc, 0, 3.0f);
                    if (g_rt_hi_from >= 0 && g_rt_hi_from < (int)E.trk.objects.size()) {
                        const Obj& f = E.trk.objects[g_rt_hi_from]; ImVec2 fs;
                        if (to_screen(V3{f.x, f.y + 2, f.z}, &fs)) dl->AddLine(fs, sc, IM_COL32(255, 235, 80, 170), 2.0f);
                    }
                }
            }
            if (tool == 8 && g_ai_tab == 0 && hand_line_used(E.trk)) {   // AI: the points of the racing line drawn by hand
                const ImVec2 ms = ImGui::GetMousePos();
                const bool inv = !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h;
                const int hov = g_rl_drag ? g_rl_sel : inv ? rl_pick(ms.x, ms.y) : -1;
                if (hov >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                else if (inv && rl_line_at(ms.x, ms.y, nullptr)) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                // the looseness band: how far each side of the line the computer racers may drive (a point's Looseness,
                // as a road's Width shows; the racing line's and each split's)
                auto band = [&](const std::vector<V3>& C, const std::vector<float>& W, bool closed, ImU32 fill, ImU32 edge) {
                    const int n = (int)C.size();
                    if (n < 2) return;
                    std::vector<V3> sl(n), sr(n); std::vector<char> on(n, 0);
                    // across the line: carried along it (each step the last "left" made square to the new way, so it never
                    // flips where the line climbs, goes over the top of a loop or down again: user 2026-12-09, "does 180
                    // turns when the racing line points go up or down. For example the loop"; "I want the band to show on
                    // racing lines that go around up or down": drawn there too, the game loosens them as drawn)
                    V3 lf{0, 0, 0}; bool lf_ok = false;
                    for (int i = 0; i < n; i++) {
                        const V3 &a = C[i > 0 ? i - 1 : closed ? n - 1 : 0], &b = C[i + 1 < n ? i + 1 : closed ? 0 : n - 1];
                        float tx = b.x - a.x, ty = b.y - a.y, tz = b.z - a.z; const float tl = std::sqrt(tx * tx + ty * ty + tz * tz);
                        if (tl < 1e-4f) continue;
                        tx /= tl; ty /= tl; tz /= tl;
                        if (!lf_ok) {                               // (the start: level, to the left of the way)
                            const float hl = std::hypot(tx, tz);
                            if (hl < 0.2f) continue;
                            lf = V3{-tz / hl, 0, tx / hl}; lf_ok = true;
                        } else {
                            const float d = lf.x * tx + lf.y * ty + lf.z * tz;
                            V3 q{lf.x - tx * d, lf.y - ty * d, lf.z - tz * d}; const float ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
                            if (ql > 1e-4f) lf = V3{q.x / ql, q.y / ql, q.z / ql};
                        }
                        if (W[i] < 0.3f) continue;
                        on[i] = 1;
                        sl[i] = V3{C[i].x + lf.x * W[i], C[i].y + lf.y * W[i] + 0.5f, C[i].z + lf.z * W[i]};
                        sr[i] = V3{C[i].x - lf.x * W[i], C[i].y - lf.y * W[i] + 0.5f, C[i].z - lf.z * W[i]};
                    }
                    for (int i = 0; i < (closed ? n : n - 1); i++) {
                        const int j = (i + 1) % n;
                        if (!on[i] || !on[j]) continue;
                        ImVec2 a0, a1, b0, b1;
                        if (!to_screen(sl[i], &a0) || !to_screen(sl[j], &a1) || !to_screen(sr[i], &b0) || !to_screen(sr[j], &b1)) continue;
                        dl->AddQuadFilled(a0, a1, b1, b0, fill);
                        dl->AddLine(a0, a1, edge, 1.5f); dl->AddLine(b0, b1, edge, 1.5f);
                    }
                };
                if (const RoadN* RA = rl_route(); RA && RA->n >= 2 && hand_line(E.trk)) {
                    std::vector<V3> C(RA->c.begin(), RA->c.begin() + RA->n);
                    band(C, loose_along(C, E.trk.racing_line, E.trk.racing_loose, true), true, IM_COL32(120, 220, 255, 40), IM_COL32(150, 230, 255, 150));
                }
                for (const auto& sp : E.trk.racing_splits) {
                    const std::vector<V3> C = split_curve(sp.pts);
                    band(C, loose_along(C, sp.pts, sp.loose, false), false, IM_COL32(200, 130, 255, 40), IM_COL32(215, 160, 255, 150));
                }
                for (int k = 0; k < (int)E.trk.racing_line.size(); k++) {
                    const V3 p = rl_show(k); ImVec2 sp;
                    if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) continue;
                    const bool sel = k == g_rl_sel || rl_in_multi(k), hot = k == hov;
                    dl->AddCircleFilled(sp, sel || hot ? 8.0f : 6.0f, sel ? IM_COL32(255, 230, 90, 255) : hot ? IM_COL32(255, 255, 255, 255) : IM_COL32(159, 232, 255, 255));
                    dl->AddCircle(sp, sel || hot ? 9.0f : 7.0f, IM_COL32(15, 20, 25, 220), 0, 1.5f);
                    char lb[12]; snprintf(lb, sizeof lb, "%d", k + 1);
                    dl->AddText(ImVec2(sp.x + 11, sp.y - 8), IM_COL32(15, 20, 25, 255), lb);
                    dl->AddText(ImVec2(sp.x + 10, sp.y - 9), IM_COL32(235, 245, 255, 255), lb);
                }
            }
            if (tool == 8 && g_ai_tab == 1 && !E.trk.respawn_points.empty()) {   // Respawn: the own respawn points - a post 5 up (where the racer appears), an arrow the way it faces
                const ImVec2 ms = ImGui::GetMousePos();
                const bool inv = !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h;
                const int hov = g_rp_drag ? g_rp_sel : inv && !g_rpgiz ? rp_pick(ms.x, ms.y) : -1;
                if (hov >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                for (int k = 0; k < (int)E.trk.respawn_points.size(); k++) {
                    const RespPt& q = E.trk.respawn_points[k]; ImVec2 sp, top, fw;
                    if (!to_screen(V3{q.x, q.y + 0.6f, q.z}, &sp)) continue;
                    const bool sel = k == g_rp_sel, hot = k == hov;
                    const ImU32 c = sel ? IM_COL32(255, 230, 90, 255) : hot ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 255, 150, 255);
                    const float a = q.yaw * 3.14159265f / 180;
                    if (to_screen(V3{q.x, q.y + 5.0f, q.z}, &top)) dl->AddLine(sp, top, c, 2.0f);
                    if (to_screen(V3{q.x + sinf(a) * 4.0f, q.y + 0.6f, q.z + cosf(a) * 4.0f}, &fw)) draw_arrow(dl, sp, fw, c, sel || hot);
                    dl->AddRectFilled(ImVec2(sp.x - 5, sp.y - 5), ImVec2(sp.x + 5, sp.y + 5), c);
                    dl->AddRect(ImVec2(sp.x - 6, sp.y - 6), ImVec2(sp.x + 6, sp.y + 6), IM_COL32(15, 20, 25, 220), 0, 0, 1.5f);
                    char lb[16]; snprintf(lb, sizeof lb, "R%d", k + 1);
                    dl->AddText(ImVec2(sp.x + 9, sp.y + 2), IM_COL32(15, 20, 25, 255), lb);
                    dl->AddText(ImVec2(sp.x + 8, sp.y + 1), IM_COL32(210, 255, 220, 255), lb);
                }
                if (g_view.handles && g_rp_sel >= 0 && g_rp_sel < (int)E.trk.respawn_points.size()) {   // the picked one's arrows
                    const RespPt& q = E.trk.respawn_points[g_rp_sel]; const V3 p{q.x, q.y, q.z};
                    const int ha = g_rpgiz ? g_rpgiz : inv && !g_rp_drag ? pt_giz_under(p, ms.x, ms.y) : 0;
                    for (int ax : {3, 4, 2}) {
                        ImVec2 f, t;
                        if (pt_axis(p, ax, f, t, nullptr))
                            draw_arrow(dl, f, t, ha == ax ? IM_COL32(255, 230, 90, 255) : ax == 2 ? IM_COL32(110, 225, 100, 240) : ax == 4 ? IM_COL32(80, 150, 255, 240) : IM_COL32(235, 80, 70, 240), ha == ax);
                    }
                    if (ha) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
            }
            if (tool == 8 && g_ai_tab == 1 && g_rp_add) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (tool == 8 && g_ai_tab == 0 && g_rl_new) {                    // AI: Draw a new racing line - its points so far, and on to the mouse
                const ImVec2 ms = ImGui::GetMousePos();
                ImVec2 prev; bool hp = false;
                for (int k = 0; k < (int)g_rl_newp.size(); k++) {
                    const V3& p = g_rl_newp[k]; ImVec2 sp;
                    if (!to_screen(V3{p.x, p.y + 0.6f, p.z}, &sp)) { hp = false; continue; }
                    if (hp) dl->AddLine(prev, sp, IM_COL32(255, 210, 80, 230), 2.5f);
                    const bool first = k == 0 && g_rl_newp.size() >= 3 && hypotf(sp.x - ms.x, sp.y - ms.y) < 13;
                    dl->AddCircleFilled(sp, first ? 9.0f : 6.0f, first ? IM_COL32(120, 255, 140, 255) : IM_COL32(255, 210, 80, 255));
                    dl->AddCircle(sp, first ? 10.0f : 7.0f, IM_COL32(15, 20, 25, 220), 0, 1.5f);
                    char lb[12]; snprintf(lb, sizeof lb, "%d", k + 1);
                    dl->AddText(ImVec2(sp.x + 10, sp.y - 9), IM_COL32(255, 240, 200, 255), lb);
                    prev = sp; hp = true;
                }
                if (hp && !ImGui::GetIO().WantCaptureMouse) dl->AddLine(prev, ms, IM_COL32(255, 210, 80, 140), 1.5f);
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
            if (tool == 8 && g_ai_tab == 0) {               // AI: the racing line's splits (UX 13) - lines, points, odds, forks; one being drawn
                const ImVec2 ms = ImGui::GetMousePos();
                // the splits as driven: their curves (split_curve), with the racing line's corner colours (Show: "Corner
                // sharpness") over a purple band; the colours run on into the line each one leaves and joins (a sharp
                // turn off or back on shows red there)
                const RoadN* RA = nullptr; for (const RoadN& A : E.net.R) if ((A.race || A.hidden) && A.n >= 2) { RA = &A; break; }
                std::vector<std::vector<V3>> curves;
                for (const auto& sp : E.trk.racing_splits) curves.push_back(split_curve(sp.pts));
                auto attach = [&](const V3& p, int self, bool before, std::vector<V3>& out) {   // the line it leaves / joins: 6 samples before / after
                    float bd = 30; int bj = -2, bi = 0;     // (as the exporter: trackroads.attach_split, the race route 3 nearer)
                    if (RA) for (int i = 0; i < RA->n; i++) { const float d = dist_xz(RA->c[i], p) - 3.0f; if (d < bd) { bd = d; bj = -1; bi = i; } }
                    for (int j = 0; j < (int)curves.size(); j++) if (j != self)
                        for (int i = 0; i < (int)curves[j].size(); i++) { const float d = dist_xz(curves[j][i], p); if (d < bd) { bd = d; bj = j; bi = i; } }
                    if (bj == -2) return;
                    for (int m = before ? -6 : 1; before ? m < 0 : m <= 6; m++) {
                        if (bj == -1) out.push_back(RA->c[RA->closed ? ((bi + m) % RA->n + RA->n) % RA->n : std::clamp(bi + m, 0, RA->n - 1)]);
                        else { const int q = bi + m; if (q >= 0 && q < (int)curves[bj].size()) out.push_back(curves[bj][q]); }
                    }
                };
                auto draw_split = [&](const std::vector<V3>& P, bool picked, const char* label, bool drawing, int self = -1) {
                    ImVec2 prev; bool hp = false;
                    const ImU32 lc = drawing ? IM_COL32(255, 210, 80, 230) : picked ? IM_COL32(230, 170, 255, 255) : IM_COL32(190, 110, 255, 220);   // (purple: not the racing line's blue)
                    if (drawing) {
                        for (int i = 0; i < (int)P.size(); i++) {
                            ImVec2 s; if (!to_screen(V3{P[i].x, P[i].y + 0.6f, P[i].z}, &s)) { hp = false; continue; }
                            if (hp) dl->AddLine(prev, s, lc, 3.5f);
                            prev = s; hp = true;
                        }
                        if (hp && !ImGui::GetIO().WantCaptureMouse) dl->AddLine(prev, ms, IM_COL32(255, 210, 80, 140), 1.5f);
                    } else {
                        const std::vector<V3>& C = curves[self];
                        std::vector<V3> ext; if (!C.empty()) attach(C.front(), self, true, ext);
                        const int off = (int)ext.size(); ext.insert(ext.end(), C.begin(), C.end());
                        if (!C.empty()) attach(C.back(), self, false, ext);
                        for (int i = 0; i < (int)C.size(); i++) {
                            ImVec2 s; if (!to_screen(V3{C[i].x, C[i].y + 0.6f, C[i].z}, &s)) { hp = false; continue; }
                            if (hp) {
                                dl->AddLine(prev, s, lc, picked ? 7.0f : 6.0f);
                                if (g_ai_curv) {
                                    const uint32_t c = line_corner_col(ext, off + i - 1);
                                    dl->AddLine(prev, s, IM_COL32(c >> 24, (c >> 16) & 255, (c >> 8) & 255, 255), 2.5f);
                                }
                            }
                            prev = s; hp = true;
                        }
                    }
                    for (int i = 0; i < (int)P.size(); i++) {
                        ImVec2 s; if (!to_screen(V3{P[i].x, P[i].y + 0.6f, P[i].z}, &s)) continue;
                        const bool end = i == 0 || (!drawing && i + 1 == (int)P.size()), hot = (picked && g_sp_pt == i) || (!drawing && self >= 0 && grp_has(self, i));
                        const float r = i == 0 ? 8.0f : end ? 7.0f : 5.0f;
                        dl->AddCircleFilled(s, r, hot ? IM_COL32(255, 230, 90, 255) : end ? IM_COL32(200, 120, 255, 255) : IM_COL32(240, 220, 255, 255));
                        dl->AddCircle(s, r + 1, IM_COL32(10, 20, 30, 220), 0, 1.5f);
                    }
                    {   // the way it goes: an arrow on it a bit past its split point (user 2026-12-09: "Add a small arrow
                        // on the start of split path in editor to show the path direction")
                        const std::vector<V3>& Q = !drawing && self >= 0 && self < (int)curves.size() && curves[self].size() >= 2 ? curves[self] : P;
                        float run = 0; int i = 0;
                        while (i + 2 < (int)Q.size() && run < 14.0f) { run += std::hypot(Q[i + 1].x - Q[i].x, Q[i + 1].y - Q[i].y, Q[i + 1].z - Q[i].z); i++; }
                        ImVec2 a, b;
                        if (Q.size() >= 2 && to_screen(V3{Q[i].x, Q[i].y + 0.6f, Q[i].z}, &a) && to_screen(V3{Q[i + 1].x, Q[i + 1].y + 0.6f, Q[i + 1].z}, &b)) {
                            float dx = b.x - a.x, dy = b.y - a.y; const float l = std::hypot(dx, dy);
                            if (l > 0.5f) {
                                dx /= l; dy /= l;
                                const ImVec2 tip(a.x + dx * 11, a.y + dy * 11), l0(a.x - dx * 6 - dy * 8, a.y - dy * 6 + dx * 8), r0(a.x - dx * 6 + dy * 8, a.y - dy * 6 - dx * 8);
                                dl->AddTriangleFilled(tip, l0, r0, drawing ? IM_COL32(255, 210, 80, 255) : IM_COL32(255, 235, 120, 255));
                                dl->AddTriangle(tip, l0, r0, IM_COL32(10, 20, 30, 230), 1.5f);
                            }
                        }
                    }
                    ImVec2 s;                               // (its split point: "Split k: N %")
                    if (!P.empty() && to_screen(V3{P[0].x, P[0].y + 0.6f, P[0].z}, &s)) {
                        const char* t = label ? label : "Split";
                        const ImVec2 ts = ImGui::CalcTextSize(t);
                        dl->AddRectFilled(ImVec2(s.x + 10, s.y - 26), ImVec2(s.x + 20 + ts.x, s.y - 8), IM_COL32(40, 15, 60, 220), 4);
                        dl->AddText(ImVec2(s.x + 15, s.y - 24), IM_COL32(220, 170, 255, 255), t);
                    }
                };
                for (int k = 0; k < (int)E.trk.racing_splits.size(); k++) {
                    char lb[48]; if (E.trk.racing_splits[k].odds < 0) snprintf(lb, sizeof lb, "Split %d: by length", k + 1); else snprintf(lb, sizeof lb, "Split %d: %d %%", k + 1, E.trk.racing_splits[k].odds);
                    draw_split(E.trk.racing_splits[k].pts, g_sp_sel == k, lb, false, k);
                }
                if (g_sp_new) { draw_split(g_sp_newp, false, nullptr, true); ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); }
            }
            if (tool == 8 && g_ai_tab == 0 && g_view.handles) {   // AI: the picked point's arrows (the racing line's, or a split's middle point)
                if (V3* gp = giz_pt()) {
                    const V3 p = *gp; const ImVec2 ms = ImGui::GetMousePos();
                    const bool inv = !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h;
                    const int ha = g_rlgiz ? g_rlgiz : inv && !g_rl_drag && !g_sp_drag ? pt_giz_under(p, ms.x, ms.y) : 0;
                    for (int ax : {3, 4, 2}) {
                        ImVec2 f, t;
                        if (pt_axis(p, ax, f, t, nullptr))
                            draw_arrow(dl, f, t, ha == ax ? IM_COL32(255, 230, 90, 255) : ax == 2 ? IM_COL32(110, 225, 100, 240) : ax == 4 ? IM_COL32(80, 150, 255, 240) : IM_COL32(235, 80, 70, 240), ha == ax);
                    }
                    if (ha) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
            }
            if (tool == 8) {                                // AI: the branches' odds at their middles, the forks, the colours' key
                if (g_ai_odds)
                    for (const Branch& br : E.net.branches()) {
                        if (br.r < 0 || br.r >= (int)E.net.R.size() || E.net.R[br.r].n < 2) continue;
                        const RoadN& A = E.net.R[br.r]; const int ri = A.index;
                        const std::string ai = ri >= 0 && ri < (int)E.trk.roads.size() ? E.trk.roads[ri].ai : "";
                        const int pc = ai_pct(ai);
                        ImVec2 s;
                        if (to_screen(A.c[A.n / 2], &s)) {
                            char lb[64]; if (pc < 0) snprintf(lb, sizeof lb, "Road %d: by length", ri + 1); else snprintf(lb, sizeof lb, "Road %d: %d %%", ri + 1, pc);
                            const ImVec2 ts = ImGui::CalcTextSize(lb);
                            dl->AddRectFilled(ImVec2(s.x - ts.x / 2 - 5, s.y - 24), ImVec2(s.x + ts.x / 2 + 5, s.y - 6), IM_COL32(10, 40, 60, 220), 4);
                            dl->AddText(ImVec2(s.x - ts.x / 2, s.y - 22), IM_COL32(120, 220, 255, 255), lb);
                        }
                        if (br.s_road >= 0 && br.s_road < (int)E.net.R.size() && br.s_k < E.net.R[br.s_road].n && to_screen(E.net.R[br.s_road].c[br.s_k], &s)) {
                            dl->AddCircleFilled(s, 6, IM_COL32(120, 220, 255, 255)); dl->AddCircle(s, 7, IM_COL32(0, 0, 0, 200), 0, 2);
                            dl->AddText(ImVec2(s.x + 10, s.y - 8), IM_COL32(120, 220, 255, 255), "Fork");
                        }
                    }
                if (g_ai_curv) {
                    const ImU32 KC[4] = {IM_COL32(80, 224, 112, 255), IM_COL32(240, 224, 64, 255), IM_COL32(240, 144, 48, 255), IM_COL32(240, 64, 64, 255)};
                    const char* KN[4] = {"Straight", "Bend", "Tight", "Sharp"};
                    float x = vp_x + 12; const float y = vp_y + vp_h - 30;
                    dl->AddRectFilled(ImVec2(x - 6, y - 6), ImVec2(x + 300, y + 22), IM_COL32(0, 0, 0, 150), 4);
                    for (int k = 0; k < 4; k++) { dl->AddRectFilled(ImVec2(x, y + 3), ImVec2(x + 14, y + 13), KC[k]); dl->AddText(ImVec2(x + 18, y), IM_COL32(230, 230, 230, 255), KN[k]); x += 26 + ImGui::CalcTextSize(KN[k]).x + 14; }
                }
            }
            if (tool == 1) {
                {   // the roads' centre lines (a click on one adds a point there); under the mouse: the new point, faint
                    for (const RoadN& A : E.net.R) {
                        if (A.hidden || A.index < 0 || A.n < 2) continue;
                        const ImU32 lc = A.index == E.road ? IM_COL32(255, 255, 255, 110) : IM_COL32(200, 200, 200, 60);
                        for (int i = 0; i < A.segs; i++) {
                            if (!A.gap.empty() && A.gap[i]) continue;      // (a jump: no road)
                            ImVec2 a, b;
                            if (to_screen(A.c[i], &a) && to_screen(A.c[A.seg_end(i)], &b)) dl->AddLine(a, b, lc, 1.5f);
                        }
                    }
                    const ImVec2 ms = ImGui::GetMousePos();
                    bool on_pt = false;
                    for (const Road& rr : E.trk.roads) for (const Pt& p : rr.pts) { ImVec2 s; if (to_screen(p, &s) && hypotf(s.x - ms.x, s.y - ms.y) < 14) on_pt = true; }
                    int lr, la; V3 at;
                    const bool in = !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h;
                    const bool giz = g_view.handles && E.sel >= 0 && E.sel < (int)E.R().pts.size() && pt_giz_under(E.R().pts[E.sel], ms.x, ms.y);
                    if (in && !on_pt && !giz && !E.dragging && !g_pgiz && !(g_road_draw && !E.R().closed && E.R().pts.size() >= 2) && road_line_at(ms.x, ms.y, &lr, &la, &at)) {
                        ImVec2 s;
                        if (to_screen(at, &s)) {
                            dl->AddCircleFilled(s, 6, IM_COL32(255, 255, 255, 120)); dl->AddCircle(s, 7, IM_COL32(0, 0, 0, 200), 0, 2);
                            dl->AddLine(ImVec2(s.x - 3.5f, s.y), ImVec2(s.x + 3.5f, s.y), IM_COL32(0, 0, 0, 230), 2); dl->AddLine(ImVec2(s.x, s.y - 3.5f), ImVec2(s.x, s.y + 3.5f), IM_COL32(0, 0, 0, 230), 2);
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        }
                    }
                }
                for (int r = 0; r < (int)E.trk.roads.size(); r++) {
                    const Road& rr = E.trk.roads[r]; const bool act = r == E.road;
                    for (int i = 0; i < (int)rr.pts.size(); i++) {
                        ImVec2 s; if (!to_screen(rr.pts[i], &s)) continue;
                        if (!act) { dl->AddCircleFilled(s, 4, IM_COL32(170, 170, 170, 220)); dl->AddCircle(s, 5, IM_COL32(0, 0, 0, 160), 0, 1.5f); continue; }
                        ImU32 c = i == E.sel ? IM_COL32(80, 170, 255, 255) : (i == 0 ? IM_COL32(255, 220, 60, 255) : IM_COL32(240, 240, 240, 255));
                        dl->AddCircleFilled(s, i == E.sel ? 8 : 6, c); dl->AddCircle(s, i == E.sel ? 9 : 7, IM_COL32(0, 0, 0, 200), 0, 2);
                        if (i == 0 && !rr.closed) dl->AddText(ImVec2(s.x + 10, s.y - 8), IM_COL32(255, 220, 60, 255), "first point");
                    }
                }
                if (g_view.handles && E.sel >= 0 && E.sel < (int)E.R().pts.size()) {   // the picked point's arrows: x, z, Y (green, up)
                    const V3 p = E.R().pts[E.sel]; const ImVec2 ms = ImGui::GetMousePos();
                    const bool in = !ImGui::GetIO().WantCaptureMouse && ms.x >= vp_x && ms.x < vp_x + vp_w && ms.y >= vp_y && ms.y < vp_y + vp_h;
                    const int hov = g_pgiz ? g_pgiz : in ? pt_giz_under(p, ms.x, ms.y) : 0;
                    for (int ax : {3, 4, 2}) {
                        ImVec2 f, t;
                        if (pt_axis(p, ax, f, t, nullptr))
                            draw_arrow(dl, f, t, hov == ax ? IM_COL32(255, 230, 90, 255) : ax == 2 ? IM_COL32(110, 225, 100, 240) : ax == 4 ? IM_COL32(80, 150, 255, 240) : IM_COL32(235, 80, 70, 240), hov == ax);
                    }
                    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
            }
            if (tool == 0) {
                // the terrain shapes' outlines (Shapes: the picked one bright, with its handles)
                std::vector<std::pair<double, double>> uv;
                for (int k = 0; k < (int)E.trk.terrain.size(); k++) {
                    const TerrainShape& t = E.trk.terrain[k]; const TerrainEval e = terrain_eval(t);
                    const bool sel = g_gmode == 2 && k == g_ts_sel;
                    terrain_outline(e, 48, uv);
                    ImVec2 pts[48]; int n = 0; bool all = true;
                    for (auto& q : uv) { float x, z; terrain_world(e, q.first, q.second, &x, &z); if (to_screen(V3{x, shape_y(x, z) + 0.5f, z}, &pts[n])) n++; else all = false; }
                    const ImU32 c = sel ? IM_COL32(255, 220, 70, 255) : g_gmode == 2 ? IM_COL32(255, 255, 255, 170) : IM_COL32(255, 255, 255, 70);
                    if (n > 2) dl->AddPolyline(pts, n, c, all ? ImDrawFlags_Closed : 0, sel ? 2.5f : 1.5f);
                    if (!sel) continue;
                    V3 hp[5]; shape_handles(t, hp); ImVec2 sp[5]; bool ok[5];
                    for (int q = 0; q < 5; q++) ok[q] = to_screen(hp[q], &sp[q]);
                    if (ok[0] && ok[3]) dl->AddLine(sp[0], sp[3], IM_COL32(255, 220, 70, 130), 1.5f);           // (the way it faces)
                    if (ok[0] && ok[4] && !cam.top) dl->AddLine(sp[0], sp[4], IM_COL32(120, 200, 255, 170), 1.5f);
                    for (int q = 1; q <= 2; q++) if (ok[q]) { dl->AddCircleFilled(sp[q], 6, IM_COL32(255, 255, 255, 255)); dl->AddCircle(sp[q], 7, IM_COL32(0, 0, 0, 200), 0, 2); }
                    if (ok[3]) { dl->AddCircle(sp[3], 7, IM_COL32(0, 0, 0, 200), 0, 5); dl->AddCircle(sp[3], 7, IM_COL32(255, 160, 60, 255), 0, 3); }
                    if (ok[4] && !cam.top) { dl->AddCircleFilled(sp[4], 6, IM_COL32(120, 200, 255, 255)); dl->AddCircle(sp[4], 7, IM_COL32(0, 0, 0, 200), 0, 2); }
                    if (ok[0]) { dl->AddCircleFilled(sp[0], 7, IM_COL32(255, 220, 70, 255)); dl->AddCircle(sp[0], 8, IM_COL32(0, 0, 0, 200), 0, 2); }
                    if (g_ts_drag && ok[0]) {
                        char b[96]; snprintf(b, sizeof b, "%.0f x %.0f, height %.1f, facing %.0f", t.width, t.length, t.height, t.yaw);
                        dl->AddText(ImVec2(sp[0].x + 13, sp[0].y - 22), IM_COL32(255, 255, 255, 255), b);
                    }
                }
                // the area being drawn
                if (g_gmode == 1 && !g_area.p.empty()) {
                    const ImU32 c = g_area_act == GA_PLACE ? IM_COL32(110, 230, 110, 240) : g_area_act == GA_REMOVE || g_area_act == GA_ERASE ? IM_COL32(255, 110, 90, 240)
                                  : g_area_act == GA_PAINT ? IM_COL32(255, 200, 90, 240) : IM_COL32(255, 255, 255, 240);
                    auto ay = [&](float x, float z) { float y = g_area_y; g_ground.at(x, z, &y); return y + 0.5f; };
                    std::vector<std::pair<float, float>> ring;
                    auto edge = [&](std::pair<float, float> a, std::pair<float, float> b, int n) { for (int q = 0; q < n; q++) ring.push_back({a.first + (b.first - a.first) * q / n, a.second + (b.second - a.second) * q / n}); };
                    bool closed = true;
                    if (g_area.shape == GA_RECT && g_area.p.size() >= 2) {
                        const float x0 = g_area.p[0].first, z0 = g_area.p[0].second, x1 = g_area.p[1].first, z1 = g_area.p[1].second;
                        edge({x0, z0}, {x1, z0}, 12); edge({x1, z0}, {x1, z1}, 12); edge({x1, z1}, {x0, z1}, 12); edge({x0, z1}, {x0, z0}, 12);
                    } else if (g_area.shape == GA_CIRCLE && g_area.p.size() >= 2) {
                        const float R = hypotf(g_area.p[1].first - g_area.p[0].first, g_area.p[1].second - g_area.p[0].second);
                        for (int q = 0; q < 64; q++) ring.push_back({g_area.p[0].first + cosf(q * 6.2831853f / 64) * R, g_area.p[0].second + sinf(q * 6.2831853f / 64) * R});
                    } else if (g_area.shape == GA_OUTLINE) {
                        for (size_t q = 0; q + 1 < g_area.p.size(); q++) edge(g_area.p[q], g_area.p[q + 1], 8);
                        ring.push_back(g_area.p.back());
                        V3 h; const ImVec2 mp = io.MousePos;
                        if (mp.x >= vp_x && mp.x < vp_x + vp_w && mp.y >= vp_y && mp.y < vp_y + vp_h && !io.WantCaptureMouse && ground_point(mp.x, mp.y, &h)) { edge(g_area.p.back(), {h.x, h.z}, 8); ring.push_back({h.x, h.z}); }
                        closed = false;
                    }
                    std::vector<ImVec2> pts;
                    for (auto& q : ring) { ImVec2 sp; if (to_screen(V3{q.first, ay(q.first, q.second), q.second}, &sp)) pts.push_back(sp); }
                    if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, closed && pts.size() == ring.size() ? ImDrawFlags_Closed : 0, 2.0f);
                    if (g_area.shape == GA_OUTLINE)
                        for (size_t q = 0; q < g_area.p.size(); q++) {
                            ImVec2 sp; if (!to_screen(V3{g_area.p[q].first, ay(g_area.p[q].first, g_area.p[q].second), g_area.p[q].second}, &sp)) continue;
                            dl->AddCircleFilled(sp, 4, c);
                            if (q == 0 && g_area.p.size() >= 3) dl->AddCircle(sp, 9, c, 0, 2);   // (a click here closes it)
                        }
                    if (g_area.shape != GA_OUTLINE && g_area.p.size() >= 2) {
                        ImVec2 sp; char b[64];
                        const float w = fabsf(g_area.p[1].first - g_area.p[0].first), d = fabsf(g_area.p[1].second - g_area.p[0].second);
                        if (g_area.shape == GA_RECT) snprintf(b, sizeof b, "%.0f x %.0f", w, d); else snprintf(b, sizeof b, "radius %.0f", hypotf(w, d));
                        if (to_screen(V3{g_area.p[1].first, ay(g_area.p[1].first, g_area.p[1].second), g_area.p[1].second}, &sp)) dl->AddText(ImVec2(sp.x + 12, sp.y - 8), IM_COL32(255, 255, 255, 255), b);
                    }
                }
            }
            if (!g_bgrid_arg.empty() && g_ground.on && !g_ground.H.empty() && !E.geo_dirty) {   // (tests) --bgrid
                static int wait = 0;
                if (++wait > 8) {
                    const int gb0 = g_gb; g_gb = GB_PLACE;
                    std::string o;
                    for (int r = 0; r < 36; r++)
                        for (int c = 0; c < 64; c++) {
                            V3 h; char ln[96];
                            const float mx = vp_x + (c + 0.5f) * vp_w / 64, my = vp_y + (r + 0.5f) * vp_h / 36;
                            if (brush_hit(mx, my, &h)) snprintf(ln, sizeof ln, "B %d %d %.2f %.2f %.2f\n", c, r, h.x, h.y, h.z);
                            else snprintf(ln, sizeof ln, "B %d %d -\n", c, r);
                            o += ln;
                            {   V3 q; const bool og = ground_hit(mx, my, &q) || plane_hit(mx, my, &q);   // (as it was: the ground first)
                                if (og) snprintf(ln, sizeof ln, "O %d %d %.2f %.2f %.2f\n", c, r, q.x, q.y, q.z); else snprintf(ln, sizeof ln, "O %d %d -\n", c, r);
                                o += ln; }
                        }
                    {   // (shaping brushes: "R" where ground_hit lands, its cell shown, its corners an edit moves; "V" the ground as
                        // drawn (its triangles, joined corners where they are drawn) first along the ray, its cell)
                        const Ground& G = g_ground;
                        auto cell_of = [&](float x, float z, int* a, int* b) { *a = (int)std::floor((x - G.x0) / GROUND_CELL); *b = (int)std::floor((z - G.z0) / GROUND_CELL); return *a >= 0 && *b >= 0 && *a < G.nx && *b < G.nz; };
                        auto edits = [&](int a, int b) { int n = 0; for (int q = 0; q < 4; q++) { const int v = G.vi(a + (q & 1), b + (q >> 1)); n += G.has.empty() || (G.has[v] && !G.under[v]); } return n; };
                        auto tri = [&](const float* e, const float* d, V3 p0, V3 p1, V3 p2, float* tbest) {
                            const float e1[3] = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}, e2[3] = {p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
                            const float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
                            const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2]; if (fabsf(det) < 1e-9f) return false;
                            const float tv[3] = {e[0] - p0.x, e[1] - p0.y, e[2] - p0.z}, u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) / det; if (u < 0 || u > 1) return false;
                            const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
                            const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) / det; if (v < 0 || u + v > 1) return false;
                            const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) / det; if (t <= 0.01f || t >= *tbest) return false;
                            *tbest = t; return true;
                        };
                        float sb[3], ub[3]; basis(fwd, sb, ub);
                        for (int r = 0; r < 36; r++)
                            for (int c = 0; c < 64; c++) {
                                const float mx = vp_x + (c + 0.5f) * vp_w / 64, my = vp_y + (r + 0.5f) * vp_h / 36;
                                char ln[128]; V3 h; int a, b;
                                if (ground_hit(mx, my, &h)) { const bool in = cell_of(h.x, h.z, &a, &b);
                                    snprintf(ln, sizeof ln, "R %d %d %.2f %.2f %.2f %d %d\n", c, r, h.x, h.y, h.z, in && G.cell_shown(a, b) ? 1 : 0, in ? edits(a, b) : -1); }
                                else snprintf(ln, sizeof ln, "R %d %d -\n", c, r);
                                o += ln;
                                const float nx = (mx - vp_x) / vp_w * 2 - 1, ny = 1 - (my - vp_y) / vp_h * 2, tt = tanf(1.05f / 2);
                                float d[3]; for (int k = 0; k < 3; k++) d[k] = fwd[k] - sb[k] * nx * tt * vp_w / vp_h + ub[k] * ny * tt;
                                const float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int k = 0; k < 3; k++) d[k] /= dl;
                                float best = 1e30f; int ba = -1, bb = -1;
                                for (int aa = 0; aa < G.nx; aa++) for (int bb2 = 0; bb2 < G.nz; bb2++) {
                                    if (!G.cell_shown(aa, bb2)) continue;
                                    const V3 q[4] = {G.vpos(aa, bb2), G.vpos(aa + 1, bb2), G.vpos(aa + 1, bb2 + 1), G.vpos(aa, bb2 + 1)};
                                    bool hit = false;
                                    if (!G.jm.empty() && quad_split13(q)) { hit |= tri(eye, d, q[1], q[2], q[3], &best); hit |= tri(eye, d, q[1], q[3], q[0], &best); }
                                    else { hit |= tri(eye, d, q[0], q[1], q[2], &best); hit |= tri(eye, d, q[0], q[2], q[3], &best); }
                                    if (hit) { ba = aa; bb = bb2; }
                                }
                                if (ba >= 0) snprintf(ln, sizeof ln, "V %d %d %.2f %.2f %.2f %d %d %d\n", c, r, eye[0] + d[0] * best, eye[1] + d[1] * best, eye[2] + d[2] * best, G.i0 + ba, G.j0 + bb, edits(ba, bb));
                                else snprintf(ln, sizeof ln, "V %d %d -\n", c, r);
                                o += ln;
                            }
                    }
                    g_gb = gb0; write_text(g_bgrid_arg, o); g_bgrid_arg.clear();
                }
            }
            if (tool == 0 && g_gmode == 4 && g_ground.on && !g_ground.H.empty()) {   // (Paths: their middle lines; the picked one's sides and points; the one being painted)
                std::vector<std::array<double, 2>> c;
                auto sp_at = [&](double x, double z, ImVec2* s) { float y = 0; return g_ground.at((float)x, (float)z, &y) && to_screen(V3{(float)x, y + 0.3f, (float)z}, s); };
                auto line = [&](const std::vector<std::array<double, 2>>& c2, ImU32 col, float w) {
                    for (size_t i = 1; i < c2.size(); i++) { ImVec2 a2, b2; if (sp_at(c2[i - 1][0], c2[i - 1][1], &a2) && sp_at(c2[i][0], c2[i][1], &b2)) dl->AddLine(a2, b2, col, w); }
                };
                for (int k = 0; k < (int)E.trk.ground_paths.size(); k++) {
                    const GroundPath& P = E.trk.ground_paths[k];
                    path_line(P, c);
                    const bool sel = k == g_pth_sel;
                    line(c, sel ? IM_COL32(255, 220, 70, 255) : IM_COL32(255, 255, 255, 110), sel ? 2.0f : 1.5f);
                    if (!sel) continue;
                    for (int side = -1; side <= 1; side += 2) {   // (its sides)
                        std::vector<std::array<double, 2>> e(c.size());
                        for (size_t i = 0; i < c.size(); i++) {
                            const auto& a = c[i ? i - 1 : 0]; const auto& b = c[std::min(c.size() - 1, i + 1)];
                            double tx = b[0] - a[0], tz = b[1] - a[1], ln = std::hypot(tx, tz); if (ln == 0) ln = 1;
                            e[i] = {c[i][0] - tz / ln * side * P.width / 2, c[i][1] + tx / ln * side * P.width / 2};
                        }
                        line(e, IM_COL32(255, 220, 70, 150), 1.0f);
                    }
                    for (auto& p : P.pts) { ImVec2 s; if (sp_at(p[0], p[1], &s)) { dl->AddCircleFilled(s, 5, IM_COL32(255, 220, 70, 255)); dl->AddCircle(s, 5, IM_COL32(40, 30, 0, 255), 0, 1.5f); } }
                }
                if (g_pth_draw && g_pth_moved) {                    // (being painted)
                    std::vector<std::array<double, 2>> s2;
                    for (auto& p : g_pth_stroke) s2.push_back({p[0], p[1]});
                    s2.push_back({g_pth_last[0], g_pth_last[1]});
                    line(s2, IM_COL32(255, 160, 60, 255), 2.5f);
                }
                V3 h; ImVec2 mp = io.MousePos;                      // (the width at the mouse)
                if (!g_pth_draw && g_pth_pt < 0 && mp.x >= vp_x && mp.x < vp_x + vp_w && mp.y >= vp_y && mp.y < vp_y + vp_h && !ImGui::GetIO().WantCaptureMouse && ground_hit(mp.x, mp.y, &h)) {
                    const float r = (g_pth_sel >= 0 && g_pth_sel < (int)E.trk.ground_paths.size() ? E.trk.ground_paths[g_pth_sel].width : g_pth_new.width) / 2;
                    ImVec2 pts[32]; int n = 0;
                    for (int k = 0; k < 32; k++) { const float a = k * 6.2831853f / 32; if (sp_at(h.x + cosf(a) * r, h.z + sinf(a) * r, &pts[n])) n++; }
                    if (n > 2) dl->AddPolyline(pts, n, IM_COL32(255, 255, 255, 160), ImDrawFlags_Closed, 1.0f);
                }
            }
            if (tool == 0 && g_gmode == 3 && g_ground.on && g_ground.placed && !g_ground.H.empty()) {   // (Stitch: the stitched and unstitched squares)
                const auto& ge = E.trk.ground_edits;
                int drawn = 0;
                for (int pass = 0; pass < 2; pass++)
                    for (auto& c : pass ? ge.free : ge.join) {
                        const int a = c.first - g_ground.i0, b = c.second - g_ground.j0;
                        if (a < 0 || b < 0 || a >= g_ground.nx || b >= g_ground.nz || !ge.cells.count(c) || ++drawn > 6000) continue;
                        const V3 q[4] = {g_ground.vpos(a, b), g_ground.vpos(a + 1, b), g_ground.vpos(a + 1, b + 1), g_ground.vpos(a, b + 1)};
                        const float mx = (q[0].x + q[1].x + q[2].x + q[3].x) / 4, my = (q[0].y + q[1].y + q[2].y + q[3].y) / 4, mz = (q[0].z + q[1].z + q[2].z + q[3].z) / 4;
                        ImVec2 s[4]; bool ok = true;
                        for (int k = 0; k < 4 && ok; k++) ok = to_screen(V3{mx + (q[k].x - mx) * 0.85f, my + (q[k].y - my) * 0.85f + 0.3f, mz + (q[k].z - mz) * 0.85f}, &s[k]);
                        if (ok) dl->AddPolyline(s, 4, pass ? IM_COL32(255, 160, 60, 220) : IM_COL32(110, 230, 110, 200), ImDrawFlags_Closed, 1.5f);
                    }
            }
            if (tool == 0 && (g_gmode == 0 || g_gmode == 3) && (g_ground.on || lays())) {
                V3 h; ImVec2 mp = io.MousePos;
                if (g_gb_resize) mp = ImVec2(g_gb_mx0, g_gb_my0);   // (resizing: where it began)
                const bool strip = g_gb == GB_PATH || g_gb == GB_RAMP;
                if (g_ramp_on) {                                    // the Ramp being dragged: its middle line and its two sides
                    const float dx = g_ramp_b.x - g_ramp_a.x, dz = g_ramp_b.z - g_ramp_a.z, ln = hypotf(dx, dz);
                    if (ln > 1) {
                        const float nx = -dz / ln * g_gb_r, nz = dx / ln * g_gb_r;
                        for (int side = -1; side <= 1; side++) {
                            ImVec2 a2, b2;
                            if (to_screen(V3{g_ramp_a.x + nx * side, g_ramp_a.y + 0.5f, g_ramp_a.z + nz * side}, &a2) && to_screen(V3{g_ramp_b.x + nx * side, g_ramp_b.y + 0.5f, g_ramp_b.z + nz * side}, &b2))
                                dl->AddLine(a2, b2, side ? IM_COL32(255, 230, 120, 210) : IM_COL32(255, 255, 255, 240), side ? 1.5f : 2.5f);
                        }
                        ImVec2 sp; char b[96]; snprintf(b, sizeof b, "%s%.1f over %.0f (%.0f %%)", g_ramp_b.y >= g_ramp_a.y ? "up " : "down ", fabsf(g_ramp_b.y - g_ramp_a.y), ln, fabsf(g_ramp_b.y - g_ramp_a.y) / ln * 100);
                        if (to_screen(g_ramp_b, &sp)) dl->AddText(ImVec2(sp.x + 14, sp.y - 20), IM_COL32(255, 255, 255, 255), b);
                    }
                }
                if (mp.x >= vp_x && mp.x < vp_x + vp_w && mp.y >= vp_y && mp.y < vp_y + vp_h && brush_hit(mp.x, mp.y, &h)) {
                    ImVec2 pts[48]; int n = 0;
                    for (int k = 0; k < 48; k++) {
                        const float a = k * 6.2831853f / 48, x = h.x + cosf(a) * g_gb_r, z = h.z + sinf(a) * g_gb_r; float y = h.y;
                        g_ground.at(x, z, &y);
                        if (to_screen(V3{x, y + 0.5f, z}, &pts[n])) n++;
                    }
                    const int kd = alt_held() && g_gb != GB_PAINT && g_gb != GB_FLATTEN ? gb_opposite(g_gb) : g_gb;
                    const ImU32 c = (g_gb == GB_SURFACE || g_gb == GB_SCENERY) && alt_held() ? IM_COL32(255, 110, 90, 230)
                                  : kd == GB_SURFACE ? surf_col32(g_gb_surf) : kd == GB_SCENERY ? IM_COL32(150, 150, 170, 230)
                                  : kd == GB_GRID ? (g_gsize >= 20 ? IM_COL32(224, 120, 56, 230) : g_gsize >= 10 ? IM_COL32(224, 192, 72, 230) : IM_COL32(110, 158, 88, 230))
                                  : kd == GB_STITCH ? IM_COL32(110, 230, 110, 230) : kd == GB_UNSTITCH ? IM_COL32(255, 160, 60, 230)
                                  : kd == GB_LOWER ? IM_COL32(120, 180, 255, 230) : kd == GB_PAINT ? IM_COL32(255, 200, 90, 230) : kd == GB_ERASE || kd == GB_REMOVE ? IM_COL32(255, 110, 90, 230)
                                  : kd == GB_PLACE ? IM_COL32(110, 230, 110, 230) : strip ? IM_COL32(255, 230, 120, 230) : IM_COL32(255, 255, 255, 230);
                    if (n > 2) dl->AddPolyline(pts, n, c, ImDrawFlags_Closed, 2.0f);
                    if (g_gb <= GB_SMOOTH || g_gb == GB_ROUGHEN || strip) {   // (the strength, or a strip's level part: an inner ring)
                        ImVec2 ip[48]; int m = 0; const float ri = strip ? strip_core(g_gb_r, g_gb_hard) : g_gb_r * g_gb_speed / 100.0f;
                        for (int k = 0; k < 48; k++) {
                            const float a = k * 6.2831853f / 48, x = h.x + cosf(a) * ri, z = h.z + sinf(a) * ri; float y = h.y;
                            g_ground.at(x, z, &y);
                            if (to_screen(V3{x, y + 0.5f, z}, &ip[m])) m++;
                        }
                        if (m > 2) dl->AddPolyline(ip, m, (c & 0x00FFFFFFu) | 0x80000000u, ImDrawFlags_Closed, 1.5f);
                    }
                    if (alt_held() && (g_gb == GB_PAINT || g_gb == GB_FLATTEN)) {   // (Alt: the eyedropper)
                        ImVec2 sp2; if (to_screen(h, &sp2)) { dl->AddLine(ImVec2(sp2.x + 4, sp2.y - 4), ImVec2(sp2.x + 14, sp2.y - 14), c, 3); dl->AddCircle(ImVec2(sp2.x + 16, sp2.y - 16), 4, c, 0, 2); }
                    }
                    ImVec2 sp; if (to_screen(h, &sp)) dl->AddCircleFilled(sp, 3, c);
                }
            }
            if (tool == 3 && g_snap_pieces && (E.obj_drag || g_objmove_shown) && E.obj >= 0 && E.obj < (int)E.trk.objects.size() && E.trk.objects[E.obj].type == "piece")
                for (int k = 0; k < (int)E.trk.objects.size(); k++) {   // the pieces' ends (where the dragged one can lock on)
                    const Obj& o = E.trk.objects[k];
                    if (o.type != "piece") continue;
                    V3 pe[2]; piece_ends(piece_kind_of(o.kind), o.pw, o.pl, o.yaw, o.x, o.z, pe);
                    for (int q = 0; q < 2; q++) {
                        ImVec2 sp; if (!to_screen(V3{pe[q].x, obj_height(pe[q].x, pe[q].z) + 0.5f, pe[q].z}, &sp)) continue;
                        const bool lock = g_snap_lock >= 0 && hypotf(pe[q].x - g_snap_at.x, pe[q].z - g_snap_at.z) < 0.05f;
                        const ImU32 c = lock ? IM_COL32(60, 230, 90, 255) : IM_COL32(255, 220, 80, 230);
                        dl->AddQuadFilled(ImVec2(sp.x, sp.y - 6), ImVec2(sp.x + 6, sp.y), ImVec2(sp.x, sp.y + 6), ImVec2(sp.x - 6, sp.y), c);
                        if (lock) dl->AddCircle(sp, 14, c, 0, 3);
                    }
                }
            if (obj_tool(tool) && g_view.handles)
                for (int k = 0; k < (int)E.trk.objects.size(); k++) {
                    const Obj& o = E.trk.objects[k]; ImVec2 sp;
                    if (!view_shows(o)) continue;
                    const bool trig = (o.type == "finish" || o.type == "checkpoint") && g_multi.size() < 2;   // (a trigger's own box shows it: user 2026-12-08)
                    if ((k == E.obj || in_multi(k)) && !trig) {   // the picked object (and the group): a box round it
                        V3 c8[8];
                        if (!obj_box(o, c8)) {               // (else round its triangles as drawn)
                            float lo[3] = {o.x - 1.5f, o.y, o.z - 1.5f}, hi[3] = {o.x + 1.5f, o.y + 4, o.z + 1.5f};
                            if (k < (int)g_pick_rng.size() && g_pick_rng[k].second > g_pick_rng[k].first) {
                                for (int q = 0; q < 3; q++) { lo[q] = 1e30f; hi[q] = -1e30f; }
                                for (int i = g_pick_rng[k].first; i < g_pick_rng[k].second; i++)
                                    for (int q = 0; q < 3; q++) { lo[q] = std::min(lo[q], (&g_pick_tris[i].x)[q]); hi[q] = std::max(hi[q], (&g_pick_tris[i].x)[q]); }
                            }
                            for (int q = 0; q < 8; q++) c8[q] = V3{(q & 1) ? hi[0] : lo[0], (q & 2) ? hi[1] : lo[1], (q & 4) ? hi[2] : lo[2]};
                        }
                        const ImU32 bc = k == E.obj && g_multi.size() < 2 ? IM_COL32(80, 170, 255, 255) : IM_COL32(255, 150, 40, 255);
                        static const int ED[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                        for (auto& e : ED) { ImVec2 a2, b2; if (to_screen(c8[e[0]], &a2) && to_screen(c8[e[1]], &b2)) dl->AddLine(a2, b2, bc, 2); }
                    }
                    if ((o.type == "knight" || o.type == "creature") && k == E.obj)
                        for (auto& pt : o.path) { ImVec2 q2; if (to_screen(V3{pt.first, o.y, pt.second}, &q2)) { dl->AddRectFilled(ImVec2(q2.x - 4, q2.y - 4), ImVec2(q2.x + 4, q2.y + 4), IM_COL32(150, 180, 255, 255)); dl->AddRect(ImVec2(q2.x - 5, q2.y - 5), ImVec2(q2.x + 5, q2.y + 5), IM_COL32(0, 0, 0, 200)); } }
                    if ((o.type == "finish" || o.type == "checkpoint") && to_screen(V3{o.x, o.y + 13, o.z}, &sp)) {
                        const std::string t = o.type == "finish" ? std::string("Finish") : std::to_string(cp_number(k));
                        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
                        dl->AddRectFilled(ImVec2(sp.x - ts.x / 2 - 4, sp.y - ts.y / 2 - 2), ImVec2(sp.x + ts.x / 2 + 4, sp.y + ts.y / 2 + 2), o.type == "finish" ? IM_COL32(20, 20, 20, 220) : IM_COL32(40, 90, 200, 230), 4);
                        dl->AddText(ImVec2(sp.x - ts.x / 2, sp.y - ts.y / 2), IM_COL32(255, 255, 255, 255), t.c_str());
                    }
                    if (o.type == "launch") {
                        float tot = o.lchance; for (auto& L : o.lands) tot += L[3];
                        for (int s = 0; s <= (int)o.lands.size(); s++) {
                            const V3 at = s ? V3{o.lands[s - 1][0], o.lands[s - 1][1], o.lands[s - 1][2]} : V3{o.tx, o.ty, o.tz};
                            if (!to_screen(at, &sp)) continue;
                            dl->AddCircleFilled(sp, 6, s ? IM_COL32(240, 160, 255, 255) : IM_COL32(200, 90, 255, 255)); dl->AddCircle(sp, 7, IM_COL32(0, 0, 0, 200), 0, 2);
                            if (!o.lands.empty()) {
                                char b[24]; snprintf(b, sizeof b, "%d: %.0f%%", s + 1, tot > 0 ? (s ? o.lands[s - 1][3] : o.lchance) * 100 / tot : 0.0f);
                                dl->AddText(ImVec2(sp.x + 9, sp.y - 7), IM_COL32(0, 0, 0, 220), b); dl->AddText(ImVec2(sp.x + 8, sp.y - 8), IM_COL32(255, 230, 255, 255), b);
                            }
                        }
                    }
                    if (o.type == "sound" && o.area && to_screen(V3{o.tx, o.ty, o.tz}, &sp)) { dl->AddCircleFilled(sp, 6, IM_COL32(240, 160, 48, 255)); dl->AddCircle(sp, 7, IM_COL32(0, 0, 0, 200), 0, 2); }
                }
            if (g_box) {
                const ImVec2 a(std::min(g_box0[0], g_box1[0]), std::min(g_box0[1], g_box1[1])), b(std::max(g_box0[0], g_box1[0]), std::max(g_box0[1], g_box1[1]));
                dl->AddRectFilled(a, b, IM_COL32(255, 150, 40, 40)); dl->AddRect(a, b, IM_COL32(255, 150, 40, 230), 0, 0, 2);
            }
            if (g_placing_prefab >= 0 && g_placing_prefab < (int)g_prefabs.size() && obj_tool(tool)) {   // where its objects would go
                const ImVec2 mp = io.MousePos; V3 g;
                if (mp.x >= vp_x && mp.x < vp_x + vp_w && mp.y >= vp_y && mp.y < vp_y + vp_h && ray_plane(mp.x, mp.y, E.R().pts.empty() ? 4.0f : E.R().pts.back().y, &g)) {
                    const float px = grid_snap(g.x), pz = grid_snap(g.z), ref = road_yaw(E.net, px, pz);
                    for (Obj o : g_prefabs[g_placing_prefab].objs) {
                        obj_xform(o, 0, 0, ref, px, pz); ImVec2 sp;
                        if (to_screen(V3{o.x, obj_height(o.x, o.z) + 3, o.z}, &sp)) { dl->AddCircle(sp, 7, IM_COL32(255, 150, 40, 230), 0, 2); }
                    }
                }
            }
            if (tool == 2)
                for (int k = 0; k < (int)E.trk.hazards.size(); k++) {
                    const Hazard& h = E.trk.hazards[k]; ImVec2 sp;
                    if (!to_screen(V3{h.x, h.y, h.z}, &sp)) continue;
                    ImU32 c = k == E.haz ? IM_COL32(80, 170, 255, 255) : IM_COL32(255, 150, 40, 255);
                    ImVec2 d[4] = {ImVec2(sp.x, sp.y - 8), ImVec2(sp.x + 8, sp.y), ImVec2(sp.x, sp.y + 8), ImVec2(sp.x - 8, sp.y)};
                    dl->AddConvexPolyFilled(d, 4, c); dl->AddPolyline(d, 4, IM_COL32(0, 0, 0, 200), ImDrawFlags_Closed, 2);
                }
            if (tool == 2) {                                   // the picked one's handles (drag: its size; a custom pit's corners)
                const bool hp = E.haz >= 0 && E.haz < (int)E.trk.hazards.size(), zp = !hp && E.zone >= 0 && E.zone < (int)E.trk.zones.size();
                if ((hp || zp) && !g_pit_draw) {
                    const auto hs = hz_handles(zp, hp ? E.haz : E.zone);
                    for (int q = 0; q < (int)hs.size(); q++) { ImVec2 sp; if (!to_screen(hs[q], &sp)) continue;
                        const bool on = q == g_hz_handle || hypotf(io.MousePos.x - sp.x, io.MousePos.y - sp.y) < 9;
                        dl->AddRectFilled(ImVec2(sp.x - 5, sp.y - 5), ImVec2(sp.x + 5, sp.y + 5), on ? IM_COL32(255, 230, 90, 255) : IM_COL32(255, 255, 255, 235));
                        dl->AddRect(ImVec2(sp.x - 6, sp.y - 6), ImVec2(sp.x + 6, sp.y + 6), IM_COL32(0, 0, 0, 220), 0, 0, 2); }
                }
                if (g_pit_draw && hp) {
                    const float y = E.trk.hazards[E.haz].y + 0.3f; ImVec2 pr; bool hv = false;
                    std::vector<std::array<float, 2>> pts = g_pit_pts; V3 m;
                    if (place_hit(io.MousePos.x, io.MousePos.y, y, &m)) pts.push_back({grid_snap(m.x), grid_snap(m.z)});
                    for (size_t q = 0; q <= pts.size() && pts.size() >= 2; q++) { ImVec2 sp; const auto& p = pts[q % pts.size()];
                        const bool v2 = to_screen(V3{p[0], y, p[1]}, &sp);
                        if (v2 && hv) dl->AddLine(pr, sp, q == pts.size() ? IM_COL32(255, 230, 90, 120) : IM_COL32(255, 230, 90, 255), 2.5f);
                        pr = sp; hv = v2; }
                    for (size_t q = 0; q < g_pit_pts.size(); q++) { ImVec2 sp; if (to_screen(V3{g_pit_pts[q][0], y, g_pit_pts[q][1]}, &sp)) dl->AddCircleFilled(sp, q ? 4.0f : 6.0f, IM_COL32(255, 230, 90, 255)); }
                }
            }
            if (tool == 2)
                for (int k = 0; k < (int)E.trk.zones.size(); k++) {   // zones: a circle at the middle of the top
                    const Zone& z = E.trk.zones[k]; ImVec2 sp;
                    if (!to_screen(V3{z.x, z.y, z.z}, &sp)) continue;
                    ImU32 c = k == E.zone ? IM_COL32(80, 170, 255, 255) : z.kind == 0 ? IM_COL32(255, 90, 70, 255) : z.kind == 1 ? IM_COL32(255, 150, 40, 255) : IM_COL32(110, 170, 255, 255);
                    dl->AddCircleFilled(sp, 7, c); dl->AddCircle(sp, 8, IM_COL32(0, 0, 0, 200), 0, 2);
                }
            if (tool == 1)
                for (int k = 0; k < (int)E.trk.rooms.size(); k++) {
                    const Room& m = E.trk.rooms[k]; ImVec2 sp;
                    if (!to_screen(V3{m.x, m.y, m.z}, &sp)) continue;
                    ImU32 c = k == E.room ? IM_COL32(80, 170, 255, 255) : IM_COL32(240, 240, 240, 255);
                    dl->AddRectFilled(ImVec2(sp.x - 7, sp.y - 7), ImVec2(sp.x + 7, sp.y + 7), c); dl->AddRect(ImVec2(sp.x - 8, sp.y - 8), ImVec2(sp.x + 8, sp.y + 8), IM_COL32(0, 0, 0, 200), 0, 0, 2);
                }
            if (g_view.markers) for (auto& is : all_issues) { ImVec2 s; if (to_screen(is.at, &s) && (is.at.x != 0 || is.at.z != 0))
                dl->AddCircle(s, 18, is.level >= 2 ? IM_COL32(255, 80, 60, 230) : is.level == 1 ? IM_COL32(255, 200, 60, 230) : IM_COL32(120, 180, 255, 200), 0, is.level ? 3.0f : 2.0f); }
            if (g_meas_on && g_meas_n >= 1) {                  // the measure: the line, its flat part and its height part, the numbers
                V3 b = g_meas[1];
                if (g_meas_n == 1 && !place_hit(io.MousePos.x, io.MousePos.y, g_meas[0].y, &b)) b = g_meas[0];
                const V3 a = g_meas[0], c{b.x, a.y, b.z};
                ImVec2 sa, sb, sc;
                const bool ha = to_screen(a, &sa), hb = to_screen(b, &sb), hc = to_screen(c, &sc);
                if (ha && hb) dl->AddLine(sa, sb, IM_COL32(255, 230, 80, 255), 3);
                if (ha && hc) dl->AddLine(sa, sc, IM_COL32(120, 200, 255, 200), 1.5f);
                if (hb && hc) dl->AddLine(sc, sb, IM_COL32(120, 255, 160, 200), 1.5f);
                if (ha) dl->AddCircleFilled(sa, 5, IM_COL32(255, 230, 80, 255));
                if (hb) dl->AddCircleFilled(sb, 5, IM_COL32(255, 230, 80, 255));
                if (ha && hb) {
                    const float fl = std::hypot(b.x - a.x, b.z - a.z), dh = b.y - a.y, d3 = std::sqrt(fl * fl + dh * dh);
                    char t[120]; snprintf(t, sizeof t, "%.1f long\nflat %.1f, height %+.1f (%.0f %%)", d3, fl, dh, fl > 0.01f ? dh / fl * 100 : 0.0f);
                    const ImVec2 ts = ImGui::CalcTextSize(t);
                    const ImVec2 m(std::clamp((sa.x + sb.x) / 2 + 10, vp_x + 8, vp_x + vp_w - ts.x - 10), std::clamp((sa.y + sb.y) / 2 - 10, vp_y + 8, vp_y + vp_h - ts.y - 60));
                    dl->AddRectFilled(ImVec2(m.x - 4, m.y - 3), ImVec2(m.x + ts.x + 4, m.y + ts.y + 3), IM_COL32(20, 22, 28, 220), 4);
                    dl->AddText(m, IM_COL32(255, 240, 170, 255), t);
                }
            }
            if (g_drive_on) {                                  // the drive preview's kart: a box facing the way it goes
                const float fx = g_drive_d[0], fz = g_drive_d[1], lx = fz, lz = -fx, hw = 1.7f, hl = 2.8f, hh = 2.2f;
                V3 q[8]; ImVec2 sq[8]; bool ok = true;
                for (int k = 0; k < 8; k++) {
                    const float a = (k & 1) ? hl : -hl, b = (k & 2) ? hw : -hw, y = (k & 4) ? hh : 0.2f;
                    q[k] = V3{g_drive_p.x + fx * a + lx * b, g_drive_p.y + y, g_drive_p.z + fz * a + lz * b};
                    ok &= to_screen(q[k], &sq[k]);
                }
                if (ok) {
                    static const int ed[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                    ImVec2 top[4] = {sq[4], sq[5], sq[7], sq[6]};
                    dl->AddConvexPolyFilled(top, 4, IM_COL32(255, 200, 40, 150));
                    for (auto& e2 : ed) dl->AddLine(sq[e2[0]], sq[e2[1]], IM_COL32(255, 210, 60, 255), 2);
                    dl->AddLine(sq[5], sq[7], IM_COL32(255, 80, 60, 255), 3);   // (its front)
                }
            }
            dl->PopClipRect();
        }
        ImGui::Render();

        // ---- 3D view (between the panels)
        int pw, ph; SDL_GetWindowSizeInPixels(win, &pw, &ph);
        if (shot_fbo) { pw = 1600; ph = 900; }
        float sx = pw / std::max(1.0f, W.x), sy = ph / std::max(1.0f, W.y);
        int vx = (int)(vp_x * sx), vy = (int)(BOT * sy), vw = std::max(1, (int)(vp_w * sx)), vh = std::max(1, (int)(vp_h * sy));
        glViewport(0, 0, pw, ph);
        glClearColor(0.16f, 0.17f, 0.2f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glViewport(vx, vy, vw, vh);
        glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_CULL_FACE);
        G.UseProgram(p_mesh); G.Uniform1i(G.GetUniformLocation(p_mesh, "u_tex"), 0); G.ActiveTexture(GL_TEXTURE0);
        {   // the sky and the fog (Real models): the sky round the camera, behind everything (as the game draws it)
            const bool on = g_real && !(tool == 3 && E.preview_alone) && g_view.sky;
            float mv[8][4]; mood_now(E.trk, mv);
            G.Uniform4f(G.GetUniformLocation(p_mesh, "u_fog"), mv[0][1], mv[0][2], mv[0][3], on ? 1.0f : 0.0f);
            G.Uniform2f(G.GetUniformLocation(p_mesh, "u_fogr"), mv[1][0], mv[2][0]);
            if (on) {
                glEnable(GL_SCISSOR_TEST); glScissor(vx, vy, vw, vh);
                glClearColor(mv[0][1], mv[0][2], mv[0][3], 1); glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
                const std::string sl = sky_level(E.trk);
                auto it = g_sky_mesh.find(sl);
                if (it == g_sky_mesh.end()) { Asset a; a.mesh = "skies/" + sl + ".sncm"; it = g_sky_mesh.emplace(sl, Mesh{}).first; load_mesh(a, it->second); }
                if (it->second.vao) {
                    M4 model{}; model.m[0] = model.m[5] = model.m[10] = model.m[15] = 1;
                    model.m[12] = eye[0]; model.m[13] = eye[1]; model.m[14] = eye[2];
                    M4 mvp = mul(vpm, model);
                    G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                    G.Uniform4f(G.GetUniformLocation(p_mesh, "u_fog"), 0, 0, 0, 0);
                    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE);
                    G.BindVertexArray(it->second.vao);
                    for (auto& pt : it->second.parts) {
                        G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                        glBindTexture(GL_TEXTURE_2D, pt.tex);
                        glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                    }
                    glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
                    G.Uniform4f(G.GetUniformLocation(p_mesh, "u_fog"), mv[0][1], mv[0][2], mv[0][3], 1.0f);
                }
            }
        }
        if ((ground_tris.n || !g_ground_batch.parts.empty()) && (tool != 3 || !E.preview_alone) && g_view.ground) {
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.5f, 4.0f);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), 0);
            if (ground_tris.n) { G.BindVertexArray(ground_tris.vao); glDrawArrays(GL_TRIANGLES, 0, ground_tris.n); }
            if (!g_ground_batch.parts.empty()) {
                G.BindVertexArray(g_ground_batch.vao);
                for (auto& pt : g_ground_batch.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
                }
            }
            if (!g_fringe_batch.parts.empty()) {            // soft texture edges: see-through, just over the ground
                glPolygonOffset(0.5f, 2.0f); glDepthMask(GL_FALSE);
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 1);
                G.BindVertexArray(g_fringe_batch.vao);
                for (auto& pt : g_fringe_batch.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
                }
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 0); glDepthMask(GL_TRUE);
            }
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        if (road_tris.n && (tool != 3 || !E.preview_alone) && g_view.roads) {
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), 0);
            G.BindVertexArray(road_tris.vao); glDrawArrays(GL_TRIANGLES, 0, road_tris.n);
            if (g_real && !g_roads_batch.parts.empty()) {                       // the roads' looks, textured
                G.BindVertexArray(g_roads_batch.vao);
                for (auto& pt : g_roads_batch.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
                }
            }
        }
        if (!g_paths_batch.parts.empty() && (tool != 3 || !E.preview_alone) && g_view.ground) {   // the painted paths: over the ground and verges
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-0.5f, -2.0f); glDepthMask(GL_FALSE);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 1);
            G.BindVertexArray(g_paths_batch.vao);
            for (auto& pt : g_paths_batch.parts) {
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                glBindTexture(GL_TEXTURE_2D, pt.tex);
                glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
            }
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 0); glDepthMask(GL_TRUE); glDisable(GL_POLYGON_OFFSET_FILL);
        }
        g_drop_draws.clear();                                                      // (the eye dropper: the models drawn this frame)
        if (tool != 3 || !E.preview_alone)
            for (const Obj& o : E.trk.objects) {                                    // plants: Suburbs' meshes, turned and scaled
                if (o.type != "plant" || !g_view.scenery || layer_hidden(o)) continue;
                const Mesh* m = plant_mesh(o.level, o.atomic);
                if (!m) continue;
                const float yr = o.yaw * 0.01745329f, c = cosf(yr) * o.scale, sn = sinf(yr) * o.scale;
                M4 model{};                                                         // (a render instance: testtrack.level_header)
                model.m[0] = c; model.m[2] = sn; model.m[5] = o.scale; model.m[8] = -sn; model.m[10] = c;
                model.m[12] = o.x; model.m[13] = o.y; model.m[14] = o.z; model.m[15] = 1;
                M4 mvp = mul(vpm, model); g_drop_draws.push_back({m, model, (int)(&o - &E.trk.objects[0])});
                G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                G.BindVertexArray(m->vao);
                for (auto& pt : m->parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                }
            }
        if (g_real && (tool != 3 || !E.preview_alone)) {                         // Real models
            bool cs_set = false;                                                 // (Collision sides: the picked model's faces coloured)
            const GLint u_over = G.GetUniformLocation(p_mesh, "u_over"), u_over2 = G.GetUniformLocation(p_mesh, "u_over2");
            for (const Obj& o : E.trk.objects) {
                const bool scen = o.type == "scenery", fc = fixed_creature(o);
                if (layer_hidden(o) || ((scen || o.type == "breakable") && !g_view.scenery)) continue;
                const Mesh* m = scen ? asset_mesh(true, "level:" + o.level + ";atomic:" + std::to_string(o.atomic)) : real_mesh(o);
                if (!m) continue;
                const bool chi = scen && o.collide && g_cside_hi >= 0 && (int)(&o - &E.trk.objects[0]) == E.obj;
                if (chi) {                                  // (green: the side karts hit; red: the side they go through)
                    const float gr[3] = {0.15f, 0.95f, 0.3f}, rd[3] = {1.0f, 0.15f, 0.15f};
                    const bool both = g_cside_hi == 3, hit_front = g_cside_hi != 2;      // (front: as drawn)
                    const bool glf = CSIDE_GLFRONT ? hit_front : !hit_front;            // (the GL front faces' side is hit)
                    const float* cf = both || glf ? gr : rd; const float* cb = both || !glf ? gr : rd;
                    if (g_cside_hi == 0) { cf = gr; cb = rd; }      // (Auto: each part's faces out - green outside, red inside)
                    G.Uniform4f(u_over, cf[0], cf[1], cf[2], 0.7f); G.Uniform4f(u_over2, cb[0], cb[1], cb[2], 0.7f); cs_set = true;
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_over_auto"), g_cside_hi == 0 ? 1 : 0);
                    G.Uniform3f(G.GetUniformLocation(p_mesh, "u_eye"), eye[0], eye[1], eye[2]);
                    V3 c8[8]; float ctr[3] = {o.x, o.y, o.z};
                    if (obj_box(o, c8)) { ctr[0] = ctr[1] = ctr[2] = 0; for (auto& p : c8) { ctr[0] += p.x / 8; ctr[1] += p.y / 8; ctr[2] += p.z / 8; } }
                    G.Uniform3f(G.GetUniformLocation(p_mesh, "u_ctr"), ctr[0], ctr[1], ctr[2]);
                } else if (cs_set) { G.Uniform4f(u_over, 0, 0, 0, 0); cs_set = false; }
                if (scen && !o.hide.empty())                                         // (parts taken off: the others one by one)
                    if (const auto* gp = group_parts(o)) {
                        M4 g; int drawn = 0;
                        if (group_model(o, g))
                            for (int i = 0; i < (int)gp->size(); i++) {
                                const Mesh* pm = part_hidden(o, i) ? nullptr : part_mesh(o, (*gp)[i]);
                                if (!pm) continue;
                                M4 mvp = mul(vpm, part_model(g, (*gp)[i])); g_drop_draws.push_back({pm, part_model(g, (*gp)[i]), (int)(&o - &E.trk.objects[0])});
                                G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                                if (chi) { const M4 pmd = part_model(g, (*gp)[i]); G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_model"), 1, GL_FALSE, pmd.m); }
                                G.BindVertexArray(pm->vao);
                                for (auto& pt : pm->parts) {
                                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                                    glBindTexture(GL_TEXTURE_2D, obj_tex(o, pt));
                                    glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                                }
                                drawn++;
                            }
                        static int said = -1;                                       // (tests: --shot prints it once)
                        if (!g_shot.empty() && said != drawn) { said = drawn; fprintf(stderr, "parts: object %d draws %d of %d parts (%d taken off)%c", (int)(&o - &E.trk.objects[0]), drawn, (int)gp->size(), (int)o.hide.size(), 10); }
                        continue;
                    }
                const bool pick = o.type == "item" || o.type == "potion" || o.type == "row";   // (the item barrel: trackbuild.pickup)
                const float yr = o.yaw * 0.01745329f, k = fc ? (o.kind == "frog" ? 20.0f : 1.0f) : o.scale, c = cosf(yr) * k, sn = sinf(yr) * k;
                const int n = o.type == "row" ? std::clamp(o.count, 2, 6) : 1;
                const float lx = cosf(yr), lz = -sinf(yr);                        // (a row: across, as the boxes)
                for (int q = 0; q < n; q++) {
                    const float off = n > 1 ? (q - (n - 1) / 2.0f) * o.spacing : 0.0f;
                    M4 model{};         // scenery: a render instance (level_header); others: their entity Transform (object_entities)
                    model.m[0] = c; model.m[2] = scen ? sn : -sn; model.m[5] = k; model.m[8] = scen ? -sn : sn; model.m[10] = c;
                    model.m[12] = o.x + lx * off; model.m[13] = o.y - (fc && o.kind == "frog" ? 5.0f : 0.0f) + (pick ? 3 * o.scale : 0.0f);
                    model.m[14] = o.z + lz * off; model.m[15] = 1;
                    if (scen) {                                                     // (trackbuild.place_scenery: re-centred)
                        const float mx = (m->lo[0] + m->hi[0]) / 2, mz = (m->lo[2] + m->hi[2]) / 2;
                        model.m[12] -= model.m[0] * mx + model.m[8] * mz; model.m[14] -= model.m[2] * mx + model.m[10] * mz;
                        model.m[13] -= m->lo[1] * k;
                    }
                    if ((o.roll != 0 || o.pitch != 0) && obj_flippable(o)) roll_model(model, o.roll, o.pitch, m->lo, m->hi);   // (scenery, breakables)
                    M4 mvp = mul(vpm, model); g_drop_draws.push_back({m, model, (int)(&o - &E.trk.objects[0])});
                    G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                    if (chi) G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_model"), 1, GL_FALSE, model.m);
                    G.BindVertexArray(m->vao);
                    for (auto& pt : m->parts) {
                        G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                        glBindTexture(GL_TEXTURE_2D, obj_tex(o, pt));
                        glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                    }
                }
            }
            if (cs_set) { G.Uniform4f(u_over, 0, 0, 0, 0); G.Uniform1i(G.GetUniformLocation(p_mesh, "u_over_auto"), 0); }
            if (!g_houses.parts.empty()) {
                G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
                G.BindVertexArray(g_houses.vao);
                for (auto& pt : g_houses.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
                }
            }
        }
        if (!g_shapes.parts.empty() && (tool != 3 || !E.preview_alone) && g_view.pieces) {       // basic shapes
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            G.BindVertexArray(g_shapes.vao);
            for (auto& pt : g_shapes.parts) {
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                glBindTexture(GL_TEXTURE_2D, pt.tex);
                glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
            }
        }
        if (!g_pieces.parts.empty() && (tool != 3 || !E.preview_alone) && g_view.pieces) {       // themed pieces (their models, placed)
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            G.BindVertexArray(g_pieces.vao);
            for (auto& pt : g_pieces.parts) {
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                glBindTexture(GL_TEXTURE_2D, pt.tex);
                glDrawArrays(GL_TRIANGLES, pt.first, pt.count);
            }
        }
        if (tool != 3 || !E.preview_alone)
            for (const Obj& o : E.trk.objects) {                                    // custom models, as trackbuild.place_models places them
                if ((o.type != "model" && o.type != "sign") || !g_view.scenery || layer_hidden(o)) continue;
                const ModelView* mv = obj_view(o);
                if (!mv || !mv->loaded) continue;
                const Mesh& m = mv->mesh;
                const float yr = o.yaw * 0.01745329f, c = cosf(yr) * o.scale, sn = sinf(yr) * o.scale;
                M4 model{};                                                         // model X negated (see place_models)
                model.m[0] = -c; model.m[2] = sn; model.m[5] = o.scale; model.m[8] = sn; model.m[10] = c;
                model.m[12] = o.x; model.m[13] = o.y; model.m[14] = o.z; model.m[15] = 1;
                if (o.roll != 0 || o.pitch != 0) roll_model(model, o.roll, o.pitch, m.lo, m.hi);
                M4 mvp = mul(vpm, model);
                G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                G.BindVertexArray(m.vao);
                for (auto& pt : m.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                }
            }
        if (tool != 3 || !E.preview_alone)
            for (const Obj& o : E.trk.objects) {                                    // gates with a model of their own (trackbuild.mover_models)
                if (o.type != "mover" || o.file.empty() || !g_view.triggers || layer_hidden(o)) continue;
                auto it = g_models.find(model_full(o.file, E.path));
                if (it == g_models.end() || !it->second.loaded) continue;
                const Mesh& m = it->second.mesh;
                const bool sel = E.obj == (int)(&o - &E.trk.objects[0]), two = o.kind != "floodgate";   // (two leaves: its top is the road)
                const float f = sel && E.mv_preview >= 0 ? E.mv_preview : (o.start_open ? 1.0f : 0.0f);
                const float yr = o.yaw * 0.01745329f, fx = sinf(yr), fz = cosf(yr), lx = fz, lz = -fx, y0 = -(two ? m.hi[1] : m.lo[1]) * o.scale;
                if (two) glEnable(GL_CLIP_DISTANCE0);
                for (int part = 0; part < (two ? 2 : 1); part++) {
                float r[4][3];                                                      // the pose: origin and the model's axes (its +x: the gate's left)
                const float in[4][3] = {{0, y0, 0}, {-o.scale, y0, 0}, {0, y0 + o.scale, 0}, {0, y0, o.scale}};
                for (int q = 0; q < 4; q++) mover_point(o, part, f, in[q], r[q]);
                G.Uniform4f(G.GetUniformLocation(p_mesh, "u_clip"), 0, 0, two ? (part ? 1.0f : -1.0f) : 0.0f, two ? 0.0f : 1.0f);
                auto W = [&](const float* v, float w) { return V3{lx * v[0] + fx * v[2] + o.x * w, v[1] + o.y * w, lz * v[0] + fz * v[2] + o.z * w}; };
                M4 model{};
                for (int q = 1; q < 4; q++) { const float d[3] = {r[q][0] - r[0][0], r[q][1] - r[0][1], r[q][2] - r[0][2]}; const V3 a = W(d, 0);
                                              model.m[(q - 1) * 4] = a.x; model.m[(q - 1) * 4 + 1] = a.y; model.m[(q - 1) * 4 + 2] = a.z; }
                const V3 c = W(r[0], 1); model.m[12] = c.x; model.m[13] = c.y; model.m[14] = c.z; model.m[15] = 1;
                M4 mvp = mul(vpm, model);
                G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
                G.BindVertexArray(m.vao);
                for (auto& pt : m.parts) {
                    G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), pt.tex ? 1 : 0);
                    glBindTexture(GL_TEXTURE_2D, pt.tex);
                    glDrawElements(GL_TRIANGLES, (GLsizei)pt.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(pt.first * 4));
                }
                }
                if (two) glDisable(GL_CLIP_DISTANCE0);
                G.Uniform4f(G.GetUniformLocation(p_mesh, "u_clip"), 0, 0, 0, 1);
            }
        if (mesh.vao && tool == 3 && E.preview_alone) {                            // the object from the library, on the ground at the origin
            M4 model{}; model.m[0] = model.m[5] = model.m[10] = model.m[15] = 1; model.m[13] = -mesh.lo[1];
            M4 mvp = mul(vpm, model);
            G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, mvp.m);
            G.BindVertexArray(mesh.vao);
            for (auto& p : mesh.parts) {
                G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), p.tex ? 1 : 0);
                glBindTexture(GL_TEXTURE_2D, p.tex);
                glDrawElements(GL_TRIANGLES, (GLsizei)p.count, GL_UNSIGNED_INT, (void*)(uintptr_t)(p.first * 4));
            }
            std::vector<LVtx> v;                                // a kart-sized box for scale
            float lo[3] = {mesh.hi[0] + 3, 0, -2}, hi[3] = {mesh.hi[0] + 5.4f, 2.5f, 2};
            box(v, lo, hi, 0xFFD040FFu);
            marks.upload(v);
        } else marks.n = 0;
        G.UseProgram(p_line); G.UniformMatrix4fv(G.GetUniformLocation(p_line, "u_mvp"), 1, GL_FALSE, vpm.m);
        if ((!g_ground.on || !g_view.ground || tool == 3 && E.preview_alone) && g_view.grid) { G.BindVertexArray(grid.vao); glDrawArrays(GL_LINES, 0, grid.n); }   // (the ground hides it)
        if (road_lines.n && (tool != 3 || !E.preview_alone) && g_view.lines) { G.BindVertexArray(road_lines.vao); glDrawArrays(GL_LINES, 0, road_lines.n); }
        if (marks.n) { G.BindVertexArray(marks.vao); glDrawArrays(GL_LINES, 0, marks.n); }
        if (edge_lines.n && (tool != 3 || !E.preview_alone) && g_view.lines) { G.BindVertexArray(edge_lines.vao); glDrawArrays(GL_LINES, 0, edge_lines.n); }
        if (ground_wire.n && tool == 0) {                  // the ground's polygons, through the roads (and all else)
            glDisable(GL_DEPTH_TEST); G.BindVertexArray(ground_wire.vao); glDrawArrays(GL_LINES, 0, ground_wire.n); glEnable(GL_DEPTH_TEST);
        }
        if (g_col.loaded && g_col.show && (tool != 3 || !E.preview_alone)) {   // the collision view (over the track's own surfaces)
            if (g_col.dirty) col_build();
            glDepthMask(GL_FALSE);
            glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-1.0f, -4.0f);
            if (g_col.fill.n) { G.BindVertexArray(g_col.fill.vao); glDrawArrays(GL_TRIANGLES, 0, g_col.fill.n); }
            if (g_col.problems && g_col.warn.n) { glPolygonOffset(-2.0f, -8.0f); G.BindVertexArray(g_col.warn.vao); glDrawArrays(GL_TRIANGLES, 0, g_col.warn.n); }
            glDisable(GL_POLYGON_OFFSET_FILL);
            if (g_col.lines.n) { G.BindVertexArray(g_col.lines.vao); glDrawArrays(GL_LINES, 0, g_col.lines.n); }
            if (g_col.problems && g_col.wline.n) { G.BindVertexArray(g_col.wline.vao); glDrawArrays(GL_LINES, 0, g_col.wline.n); }
            if (g_col.arrows && g_col.sides.n) { G.BindVertexArray(g_col.sides.vao); glDrawArrays(GL_LINES, 0, g_col.sides.n); }
            if (g_col.tint == 3 && g_col.posts.n) { G.BindVertexArray(g_col.posts.vao); glDrawArrays(GL_LINES, 0, g_col.posts.n); }
            glDepthMask(GL_TRUE);
        }
        if (fill_tris.n && (tool != 3 || !E.preview_alone) && g_view.zones && g_view.ground) {   // the water levels: on the ground, see-through
            G.UseProgram(p_mesh); G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), 0); G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 1);
            glDepthMask(GL_FALSE); G.BindVertexArray(fill_tris.vao); glDrawArrays(GL_TRIANGLES, 0, fill_tris.n); glDepthMask(GL_TRUE);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 0);
        }
        if (zone_tris.n && (tool != 3 || !E.preview_alone) && g_view.zones) {                   // see-through zones, over everything
            G.UseProgram(p_mesh); G.UniformMatrix4fv(G.GetUniformLocation(p_mesh, "u_mvp"), 1, GL_FALSE, vpm.m);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_has_tex"), 0); G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 1);
            glDepthMask(GL_FALSE); G.BindVertexArray(zone_tris.vao); glDrawArrays(GL_TRIANGLES, 0, zone_tris.n); glDepthMask(GL_TRUE);
            G.Uniform1i(G.GetUniformLocation(p_mesh, "u_va"), 0);
        }
        glViewport(0, 0, pw, ph);
        if (g_thumb_req > 0 && --g_thumb_req == 0) menu_picture_take(vx, vy, vw, vh);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (shot_fbo && !g_cache_job.running() && !g_build_job.running() && !g_model_job.running() && !g_pop_job.running() && !g_populate_arg && g_clicks.empty() && g_wclicks.empty() && !test_pending && !g_check_arg && g_export_arg.empty() && g_wcol_arg.empty() && g_gstroke_n < 0 && !g_objmove_on && !g_mtest_on && gq_empty() && !g_gt_dirty && ++frame >= g_shot_frames) {   // (tests)
            std::vector<uint8_t> px((size_t)pw * ph * 4), fl(px.size());
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            for (int y = 0; y < ph; y++) memcpy(&fl[(size_t)y * pw * 4], &px[(size_t)(ph - 1 - y) * pw * 4], (size_t)pw * 4);
            SDL_Surface* s = SDL_CreateSurfaceFrom(pw, ph, SDL_PIXELFORMAT_RGBA32, fl.data(), pw * 4);
            bool ok = s && SDL_SavePNG(s, g_shot.c_str());
            if (s) SDL_DestroySurface(s);
            SDL_Log("shot %s: %s (status: %s)", g_shot.c_str(), ok ? "saved" : SDL_GetError(), g_status.c_str());
            if (g_ground.smooth_border) {                  // (tests: the smooth border's cut cells)
                int n = 0; for (int a = 0; a < g_ground.nx; a++) for (int b = 0; b < g_ground.nz; b++) if (g_ground.cell_shown(a, b) && g_ground.cut_corner(a, b) >= 0) n++;
                fprintf(stderr, "ground: smooth border, %d corner cells cut%c", n, 10);
            }
            if (g_haz0 >= 0 || g_zone0 >= 0) {             // (tests: the picked hazard / zone as it is now)
                for (const Hazard& h : E.trk.hazards) {
                    fprintf(stderr, "hzstate: %s at %.2f, %.2f, %.2f; w %.2f d %.2f yaw %.1f radius %.2f shape %d corners %d:", h.kind ? "spin" : "pit", h.x, h.y, h.z, h.w, h.d, h.yaw, h.radius, h.shape, (int)h.outline.size());
                    for (auto& p : h.outline) fprintf(stderr, " (%.1f %.1f)", p[0], p[1]);
                    fprintf(stderr, "%c", 10);
                }
                for (const Zone& z : E.trk.zones) fprintf(stderr, "zstate: kind %d act %d show %d at %.2f, %.2f; w %.2f d %.2f tex %s speed %.2f%c", z.kind, z.act, z.show, z.x, z.z, z.w, z.d, z.tex.c_str(), z.speed, 10);
                fprintf(stderr, "hzstate: picked haz %d zone %d, undo %d, tool %d%c", E.haz, E.zone, (int)E.undo.size(), tool, 10);
            }
            run = false;
        }
        SDL_GL_SwapWindow(win);
    }
    g_cache_job.kill(); g_build_job.kill();                     // (the test game keeps running: it is the player's now)
    ImGui_ImplOpenGL3_Shutdown(); ImGui_ImplSDL3_Shutdown(); ImGui::DestroyContext();
    SDL_GL_DestroyContext(ctx); SDL_DestroyWindow(win); SDL_Quit();
    return 0;
}
