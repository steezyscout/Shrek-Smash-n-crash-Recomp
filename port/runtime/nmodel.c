/* Native model packs (native renderer, pack formats 2): a game model can be replaced by a native mesh of any size
   (32-bit indices, any number of vertices and materials), drawn from GPU buffers with the game's own state (lights,
   fog, blending, matrices, the texture-colour TEV setup of its first mesh), so the game's animation, movement and
   culling stay as they are. Two kinds:
   - skinned (characters, mounts; skin.c): skinned on the GPU with the game's bone palette. KEY: a hash of the bind-
     pose positions (vertex count included).
   - rigid (karts, props, anything RenderWare's default atomic pipeline draws; natom.c): drawn with the atomic's own
     matrix. KEY: a hash of its instanced position array and display lists (natom.c rigid_key).
   Keys are the same in every run.

   SNC_MODELDUMP=1 rebuilds every model the game draws from its draw calls - positions (bind pose / object space),
   normals, texture coordinates, vertex colours (rigid), bone indices and weights (skinned), triangles grouped by
   texture - and writes modeldump/model_<key>.glb plus its textures as PNG (modeldump/model_<key>_t<n>.png). Joint
   n of a skinned model's glTF skin is the game's bone palette entry n (joint nodes bone<n>: keep those names when
   editing; weights of up to 4 joints). Triangles keep the GameCube's winding.
   tools/gltf2snm.py converts an edited .glb into model_<key>.snm (+ its PNG textures); a pack's
   mods/<pack>/models/(any subfolders)/model_<key>.snm then replaces that model (SNC_MODS=none: off).

   .snm (little endian): "SNM3", u32 vertex count, u32 index count, u32 material count, then per vertex
   {float pos[3], nrm[3], uv[2]; u8 joints[4], weights[4] (sum 128), col[4] (RGBA); float tan[4] (tangent xyz,
   bitangent sign w, as glTF)} (60 bytes), u32 indices, then per material {u32 first index, u32 index count, u32
   slot, char texture[64], char normal[64] (PNG file names next to the .snm, or empty)} (140 bytes).
   Older: "SNM2" 44-byte vertices (no tangent), 76-byte materials (no normal map); "SNM1" 40-byte vertices (no
   colour: white), 72-byte materials (no slot: 0).
   NORMAL MAPS (a material's normal[]: tangent-space, OpenGL / glTF convention, +Y up): the material is drawn with
   per-pixel lighting - the game's own lights and channel settings (gfx_gl.c gen_fragment nmap) - with the normal
   from the map; without one the game's per-vertex lighting stays.
   SLOT: a rigid model's material k is drawn at the first draw of the k-th texture the game's own model uses (in
   the order its meshes draw), with the state the game set for that mesh (alpha test, blending, colours); the dump
   names a material t<k> after it, the converter keeps k for materials named t<k> and gives others slot 0. A
   skinned model is drawn whole at its first draw (all of a character's draws share one state). */
#include "machine.h"
#include "gfx.h"
#include "texpack.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "nmodel.h"
static float half_f(u16 h);
static float g_face_nrm = 1.0f;                          /* (R18 tests: SNC_FACENRM=0 drops the normal changes) */

extern u32 gr_bp[256], gr_cp[256];
void gfxq_tlut_src(u32 off, u32* bp64, u32* bp65);

/* ---- keys ---- */
u64 nmodel_key(const u8* pos_in, u32 count) {
    return texpack_hash(pos_in, count * 12, NULL, 0, 0x5E, count, 0x5ED);
}

/* ---- registry of replacements ---- */
static NModel* g_models;
static u32 g_nmodels;

static bool parse_key(const char* name, u64* key) {
    const char* dot = strrchr(name, '.');
    if (!dot || SDL_strcasecmp(dot, ".snm") || dot - name < 17 || strncmp(name, "model_", 6)) return false;
    u64 v = 0;
    for (const char* p = dot - 16; p < dot; p++) {
        int d = (*p >= '0' && *p <= '9') ? *p - '0' : (*p >= 'a' && *p <= 'f') ? *p - 'a' + 10 : (*p >= 'A' && *p <= 'F') ? *p - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | (u64)d;
    }
    *key = v;
    return true;
}

/* the pack being scanned: its settings.lighting (nmodel_init), copied into each model it loads */
static float g_pack_look[16];
/* settings.lighting from a pack's character.json (a flat object of numbers; missing keys keep their defaults):
   "lighting": {"ambient_tint": 0.2, "shadow_floor": 0.6, "rim": 0.4, "edge": 0.3, "edge_softness": 0.05, "gain": 1.0}
   ambient_tint: how much of the scene's ambient colour is kept (1 = the game's, 0 = grey of the same brightness);
   shadow_floor: the darkest the unlit side may get (0..1); rim: an edge light in the sun's colour; edge / edge_softness:
   where and how sharply lit turns to shadow (softness 0 = the game's smooth falloff); gain: overall brightness.
   2026-11-26 (the dev build's model look tab): shading_contrast (the light curve: > 1 deeper shadows), sun / ambient
   (strength of the sun and the ambient light), rim_power (how thin the rim light is), contact_shadows (the baked
   ones, 0..1), and on the final textured colour: exposure, contrast, saturation, midtones (> 1 darker mid-tones).
   Defaults keep the look exactly as before. */
const char* const NMODEL_LOOK_KEYS[NMODEL_LOOK_N] = {"ambient_tint", "shadow_floor", "rim", "edge", "edge_softness", "gain",
    "shading_contrast", "sun", "ambient", "rim_power", "contact_shadows", "exposure", "contrast", "saturation", "midtones"};
const float NMODEL_LOOK_DEF[NMODEL_LOOK_N] = {1, 0, 0, 0.5f, 0, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1};
static void read_pack_look(const char* json_path, float* out) {
    memset(out, 0, 16 * sizeof(float));
    size_t n = 0;
    char* t = (char*)SDL_LoadFile(json_path, &n);
    if (!t) return;
    const char* L = strstr(t, "\"lighting\"");
    const char* o = L ? strchr(L, '{') : NULL;
    const char* c = o ? strchr(o, '}') : NULL;
    if (o && c) {
        float v[NMODEL_LOOK_N];
        memcpy(v, NMODEL_LOOK_DEF, sizeof v);
        for (int k = 0; k < NMODEL_LOOK_N; k++) {
            char q[40];
            snprintf(q, sizeof q, "\"%s\"", NMODEL_LOOK_KEYS[k]);
            const char* at = strstr(o, q);
            if (at && at < c && (at = strchr(at + strlen(q), ':')) && at < c) v[k] = strtof(at + 1, NULL);
        }
        out[0] = 1;
        for (int k = 0; k < NMODEL_LOOK_N; k++) out[1 + k] = v[k];
        fprintf(stderr, "model packs: %s: lighting tint %.2f floor %.2f rim %.2f edge %.2f/%.2f gain %.2f\n", json_path,
                v[0], v[1], v[2], v[3], v[4], v[5]);
    }
    SDL_free(t);
}
static float* phys_field(NModelPhys* b, int f);
/* an outfit's own tuning ('OTF1'): its factors on the physics records / extras of each category - at load and again
   after a physics profile is loaded (the profile sets her skirt etc. by category for every outfit: the second outfit's
   own looseness on top) */
static void otf_apply(NModel* m) {
    for (u32 e = 0; e < m->notf; e++) {
        int cat = m->otf[e].cat;
        for (u32 i = 0; i < m->nphys; i++) {
            if (!m->phx || !m->phx_of || m->phx_of[i] < 0 || (int)(m->phx[m->phx_of[i]].p[30] + 0.5f) != cat) continue;
            if (m->otf[e].kind == 0) { float* v = phys_field(&m->phys[i], m->otf[e].idx); if (v) *v *= m->otf[e].factor; }
            else if (m->otf[e].kind == 2) { float* v = phys_field(&m->phys[i], m->otf[e].idx); if (v) *v = m->otf[e].factor; }
            /* (kind 2: SET that record field - 2026-11-30 the DIVA skirt's swing limit, which the profile leaves 0) */
            else if (m->otf[e].kind == 3) m->phys[i].wdl = 1.0f - (1.0f - m->phys[i].wdl) * m->otf[e].factor;   /* (air share) */
            else if (m->otf[e].kind == 1 && m->otf[e].idx < 30) m->phx[m->phx_of[i]].p[m->otf[e].idx] *= m->otf[e].factor;
        }
    }
}
static void load_snm(const char* path, u64 key) {
    size_t n = 0;
    u8* f = (u8*)SDL_LoadFile(path, &n);
    int ver = f && n >= 16 && !memcmp(f, "SNM4", 4) ? 4 : f && n >= 16 && !memcmp(f, "SNM3", 4) ? 3 : f && n >= 16 && !memcmp(f, "SNM2", 4) ? 2 :
              f && n >= 16 && !memcmp(f, "SNM1", 4) ? 1 : 0;
    if (!ver) { SDL_free(f); fprintf(stderr, "model packs: %s: not an .snm file\n", path); return; }
    u32 nv, ni, nm;
    memcpy(&nv, f + 4, 4); memcpy(&ni, f + 8, 4); memcpy(&nm, f + 12, 4);
    size_t vs = ver >= 3 ? 60 : ver == 2 ? 44 : 40;
    size_t ms = ver == 4 ? 144 : ver == 3 ? 140 : ver == 2 ? 76 : 72;
    size_t need = 16 + (size_t)nv * vs + (size_t)ni * 4 + (size_t)nm * ms;
    if (need > n || nm > 64 || !nv || !ni) { SDL_free(f); fprintf(stderr, "model packs: %s: truncated\n", path); return; }
    g_models = (NModel*)realloc(g_models, (g_nmodels + 1) * sizeof *g_models);
    NModel* m = &g_models[g_nmodels++];
    memset(m, 0, sizeof *m);
    memcpy(m->look, g_pack_look, sizeof m->look);
    m->key = key; m->nv = nv; m->ni = ni; m->nm = nm;
    m->v = (NModelVertex*)malloc((size_t)nv * sizeof(NModelVertex));
    for (u32 i = 0; i < nv; i++) {
        memset(&m->v[i], 0, sizeof m->v[i]);
        memcpy(&m->v[i], f + 16 + vs * i, vs);
        if (ver == 1) memset(m->v[i].col, 255, 4);
        if (ver < 3) m->v[i].tan[3] = 1.0f;
        (void)0;
    }
    m->idx = (u32*)malloc((size_t)ni * 4);
    memcpy(m->idx, f + 16 + (size_t)nv * vs, (size_t)ni * 4);
    const u8* mp = f + 16 + (size_t)nv * vs + (size_t)ni * 4;
    snprintf(m->dir, sizeof m->dir, "%s", path);
    char* slash = strrchr(m->dir, '/');
    if (slash) *slash = 0; else m->dir[0] = 0;
    {   const char* mo = strstr(path, "/models/");                  /* (2026-11-30) its pack, its outfit */
        snprintf(m->pack, sizeof m->pack, "%.*s", mo ? (int)(mo - path) : 0, path);
        const char* of = mo ? strstr(mo, "/models/outfits/") : NULL;
        if (of == mo && of) {
            const char* nm_ = of + 16, *end = strchr(nm_, '/');
            if (end) snprintf(m->outfit, sizeof m->outfit, "%.*s", (int)(end - nm_), nm_);
        }
        if (m->outfit[0]) fprintf(stderr, "model packs: %s: outfit \"%s\"%c", path, m->outfit, 10);
    }
    for (u32 i = 0; i < nm; i++) {
        const u8* r = mp + ms * i;
        memcpy(&m->mat[i].first, r, 4);
        memcpy(&m->mat[i].count, r + 4, 4);
        if (ver >= 2) memcpy(&m->mat[i].slot, r + 8, 4);
        memcpy(m->mat[i].texture, r + (ver >= 3 ? 12 : ms - 64), 64);
        m->mat[i].texture[63] = 0;
        if (ver >= 3) memcpy(m->mat[i].normal, r + 76, 64);
        if (ver == 4) memcpy(&m->mat[i].alpha, r + 140, 4);
        m->mat[i].normal[63] = 0;
        if (m->mat[i].first > ni || m->mat[i].count > ni - m->mat[i].first) m->mat[i].count = 0;
    }
    for (u32 i = 0; i < ni; i++) if (m->idx[i] >= nv) m->idx[i] = 0;
    size_t at = need;                                       /* SNM4: an optional physics block */
    int pv = ver == 4 && at + 12 <= n ? (!memcmp(f + at, "PHY3", 4) ? 3 : !memcmp(f + at, "PHY2", 4) ? 2 :
                                         !memcmp(f + at, "PHY1", 4) ? 1 : 0) : 0;
    if (pv) {                                               /* PHY1: 68-byte records; PHY2: 72 (+ down); PHY3: 76 (+ rate) */
        u32 nb, nc;
        memcpy(&nb, f + at + 4, 4); memcpy(&nc, f + at + 8, 4);
        size_t rs = pv == 3 ? 76 : pv == 2 ? 72 : 68;
        if (nb <= 220 && nc <= 64 && at + 12 + (size_t)nb * rs + (size_t)nc * sizeof(NModelCap) <= n) {
            m->phys = (NModelPhys*)calloc((size_t)nb + 1, sizeof(NModelPhys));
            for (u32 i = 0; i < nb; i++) memcpy(&m->phys[i], f + at + 12 + rs * i, rs);
            m->caps = (NModelCap*)malloc((size_t)nc * sizeof(NModelCap) + 1);
            memcpy(m->caps, f + at + 12 + (size_t)nb * rs, (size_t)nc * sizeof(NModelCap));
            m->nphys = nb; m->ncaps = nc;
            fprintf(stderr, "model packs: %s: %u physics bones, %u capsules\n", path, nb, nc);
            at += 12 + (size_t)nb * rs + (size_t)nc * sizeof(NModelCap);
        }
    }
    /* SNM4: an optional draw scale after it ('XFM1', f32 scale, f32 pivot[3]; the custom character 2026-11-23: her rider model and
       her board twice their size, about the board's underside at rest - the hover gap stays as it is) */
    if (ver == 4 && at + 20 <= n && (!memcmp(f + at, "XFM1", 4) || !memcmp(f + at, "XFM2", 4))) {
        memcpy(&m->scale, f + at + 4, 4); memcpy(m->pivot, f + at + 8, 12);
        if (!memcmp(f + at, "XFM2", 4) && at + 24 <= n) memcpy(&m->min_clear, f + at + 20, 4);
        fprintf(stderr, "model packs: %s: drawn x%.2f about (%.3f %.3f %.3f), ground clearance %.2f\n", path,
                m->scale, m->pivot[0], m->pivot[1], m->pivot[2], m->min_clear);
        at += !memcmp(f + at, "XFM2", 4) ? 24 : 20;
    }
    /* SNM4: optional pose-driven fold layers ('FLD1', u32 channels, u32 entries; per channel NModelFoldCh (68
       bytes); per entry {u32 vertex; u8 channel, pad[3]; f32 move[3], normal change[3]} (32 bytes); the custom character
       2026-11-24: her leotard folds only as she turns) */
    if (ver == 4 && at + 12 <= n && !memcmp(f + at, "FLD1", 4)) {
        u32 nch, ne;
        memcpy(&nch, f + at + 4, 4); memcpy(&ne, f + at + 8, 4);
        if (nch <= 64 && sizeof(NModelFoldCh) == 68 && at + 12 + (size_t)nch * 68 + (size_t)ne * 32 <= n) {
            m->fch = (NModelFoldCh*)malloc((size_t)nch * 68 + 1);
            memcpy(m->fch, f + at + 12, (size_t)nch * 68);
            m->nfch = nch;
            m->fold = (float*)calloc((size_t)nv * 8, sizeof(float));
            const u8* e = f + at + 12 + (size_t)nch * 68;
            u32 used = 0;
            for (u32 i = 0; i < ne; i++, e += 32) {
                u32 vi; memcpy(&vi, e, 4);
                if (vi >= nv || e[4] >= nch) continue;
                float* o = m->fold + 8 * (size_t)vi;
                memcpy(o, e + 8, 12); o[3] = (float)e[4] + 2.0f; memcpy(o + 4, e + 20, 12);
                used++;
            }
            fprintf(stderr, "model packs: %s: %u fold layers, %u vertices\n", path, nch, used);
            at += 12 + (size_t)nch * 68 + (size_t)ne * 32;
        }
    }
    /* SNM4: optional arm push ('PSH1', u32 capsules (<= 2), u32 entries; NModelCap each (bone = the upper arm, bind
       space, radius); per entry {u32 vertex; f32 softness 0..1, depth below the outer layer} (12 bytes). the custom character
       2026-11-24: her upper arm passed through the side of her chest in her idle; now it pushes it aside) */
    if (ver == 4 && at + 12 <= n && !memcmp(f + at, "PSH1", 4)) {
        u32 nc, ne;
        memcpy(&nc, f + at + 4, 4); memcpy(&ne, f + at + 8, 4);
        if (nc <= 2 && at + 12 + (size_t)nc * sizeof(NModelCap) + (size_t)ne * 12 <= n) {
            memcpy(m->push, f + at + 12, (size_t)nc * sizeof(NModelCap));
            m->npush = nc;
            if (!m->fold) m->fold = (float*)calloc((size_t)nv * 8, sizeof(float));
            const u8* e = f + at + 12 + (size_t)nc * sizeof(NModelCap);
            u32 used = 0;
            for (u32 i = 0; i < ne; i++, e += 12) {
                u32 vi; float so, dep;
                memcpy(&vi, e, 4); memcpy(&so, e + 4, 4); memcpy(&dep, e + 8, 4);
                if (vi >= nv || so <= 0.0f) continue;
                so = so > 1.0f ? 1.0f : so;
                dep = dep < 0.0f ? 0.0f : dep > 0.05f ? 0.05f : dep;
                m->fold[8 * (size_t)vi + 7] = floorf(dep * 10000.0f + 0.5f) + 0.999f * so;
                used++;
            }
            fprintf(stderr, "model packs: %s: arm push, %u capsules, %u vertices\n", path, nc, used);
            at += 12 + (size_t)nc * sizeof(NModelCap) + (size_t)ne * 12;
            if (at + 8 <= n && memcmp(f + at, "PHX1", 4) && memcmp(f + at, "PHX2", 4)) { memcpy(&m->push_in, f + at, 4); memcpy(&m->push_fwd, f + at + 4, 4); at += 8; }
        }
    }
    /* SNM4: optional physics extras ('PHX1', u32 steps a frame, u32 entries; NModelPhx each (64 bytes). the custom character
       2026-11-26, "make the physics more realistic": her bounces take the board's bumps and landings, ripple, tilt
       and squash; her hair and skirt fall with gravity and flutter at speed; smaller steps). 'PHX2': u32 steps |
       flags << 8, u32 entries, f32 deck[2][3], then 128-byte entries (the whole NModelPhx) */
    if (ver == 4 && at + 12 <= n && (!memcmp(f + at, "PHX1", 4) || !memcmp(f + at, "PHX2", 4)) && m->nphys) {
        int v2 = !memcmp(f + at, "PHX2", 4);
        u32 ns, ne;
        memcpy(&ns, f + at + 4, 4); memcpy(&ne, f + at + 8, 4);
        size_t es = v2 ? 128 : 64, hd = v2 ? 12 + 24 : 12;
        if (sizeof(NModelPhx) == 128 && ne <= 220 && at + hd + (size_t)ne * es <= n) {
            m->phx = (NModelPhx*)calloc((size_t)ne + 1, sizeof(NModelPhx));
            for (u32 i = 0; i < ne; i++) memcpy(&m->phx[i], f + at + hd + es * i, es);
            if (v2) memcpy(m->deck, f + at + 12, 24);
            m->nphx = ne; m->phx_flags = v2 ? (ns >> 8) : 0; ns &= 0xFF;
            m->substeps = ns < 1 ? 1 : ns > 8 ? 8 : ns;
            m->phx_of = (signed char*)malloc(m->nphys);
            memset(m->phx_of, -1, m->nphys);
            for (u32 i = 0; i < ne; i++)
                for (u32 b = 0; b < m->nphys; b++) if (m->phys[b].pal == m->phx[i].pal && i < 127) m->phx_of[b] = (signed char)i;
            fprintf(stderr, "model packs: %s: physics extras, %u bones, %u steps a frame, flags %X%c", path, ne, m->substeps, m->phx_flags, 10);
            at += hd + (size_t)ne * es;
        }
    }
    /* SNM4: optional body layer ('BDY1', u32 floats, the floats; nmodel.c body_layer) */
    if (ver == 4 && at + 8 <= n && !memcmp(f + at, "BDY1", 4)) {
        u32 nf; memcpy(&nf, f + at + 4, 4);
        if (nf <= 80 && at + 8 + (size_t)nf * 4 <= n) {
            memcpy(m->body, f + at + 8, (size_t)nf * 4);
            m->has_body = 1;
            fprintf(stderr, "model packs: %s: body layer%c", path, 10);
            at += 8 + (size_t)nf * 4;
        }
    }
    if (ver == 4 && at + 8 <= n && !memcmp(f + at, "HAR1", 4)) {   /* (R7: her hair bones' rest on her head) */
        u32 nb; memcpy(&nb, f + at + 4, 4);
        if (nb == 4 && at + 8 + 4 * 64 <= n) {
            memcpy(m->hair_rel, f + at + 8, 4 * 64);
            m->has_hair_rel = 1;
            at += 8 + 4 * 64;
        }
    }
    if (ver == 4 && at + 12 <= n && !memcmp(f + at, "EXP1", 4) && m->fold) {   /* (R18: her face poses) */
        u32 np, nvf; memcpy(&np, f + at + 4, 4); memcpy(&nvf, f + at + 8, 4);
        size_t p = at + 12 + (size_t)nvf * 4, tot = 0;
        bool ok = np < 4096 && nvf < 65536 && p <= n;
        for (u32 e = 0; ok && e < np; e++) {                       /* (sizes first) */
            u32 c; if (p + 4 > n) { ok = false; break; }
            memcpy(&c, f + p, 4); p += 4 + (size_t)c * 16; tot += c;
            if (p > n) ok = false;
        }
        int cb = -1;
        for (u32 c = 0; c < m->nfch && c < 64; c++) if (m->fch[c].stretch == 246) cb = (int)c;
        if (ok && cb >= 0) {
            m->exp_n = np; m->exp_nv = nvf; m->exp_ch = cb;
            m->exp_vert = (u32*)malloc(nvf * 4); memcpy(m->exp_vert, f + at + 12, nvf * 4);
            m->exp_off = (u32*)calloc(np + 1, 4);
            m->exp_ent = (struct NModelExpEnt*)malloc((tot + 1) * sizeof *m->exp_ent);
            m->exp_base = (float*)calloc((size_t)nvf * 6, 4);
            m->exp_w = (float*)calloc(np, 4); m->exp_tgt = (float*)calloc(np, 4); m->exp_prev = (float*)calloc(np, 4);
            p = at + 12 + (size_t)nvf * 4; size_t k = 0;
            for (u32 e = 0; e < np; e++) {
                u32 c; memcpy(&c, f + p, 4); p += 4; m->exp_off[e] = (u32)k;
                for (u32 j = 0; j < c; j++, k++, p += 16) {
                    u16 h[8]; memcpy(h, f + p, 16);
                    m->exp_ent[k].loc = h[0];
                    for (int q = 0; q < 3; q++) { m->exp_ent[k].d[q] = half_f(h[1 + q]); m->exp_ent[k].n[q] = half_f(h[4 + q]); }
                }
            }
            m->exp_off[np] = (u32)k;
            for (u32 i = 0; i < nvf; i++) {                        /* the blink layer's own move / normal; every face
                                                                      point onto the blink's channel (weight 1 from now,
                                                                      the blink composited on the CPU) */
                u32 v = m->exp_vert[i]; if (v >= m->nv) continue;
                float* o = m->fold + 8 * (size_t)v;
                if ((int)(o[3] + 0.5f) - 2 == cb) { memcpy(m->exp_base + 6 * i, o, 12); memcpy(m->exp_base + 6 * i + 3, o + 4, 12); }
                if (o[3] < 1.5f || (int)(o[3] + 0.5f) - 2 == cb) { o[0] = o[1] = o[2] = 0.0f; o[4] = o[5] = o[6] = 0.0f; o[3] = (float)cb + 2.0f; }
            }
            for (int q = 0; q < 8; q++) m->exp_applied[q] = -1.0f;
            fprintf(stderr, "model packs: %s: %u face poses on %u points%c", path, np, nvf, 10);
        }
        at = p;
    }
    if (ver == 4 && at + 8 <= n && !memcmp(f + at, "OTF1", 4) && m->phx) {   /* (2026-11-30: an outfit's own tuning) */
        u32 ne; memcpy(&ne, f + at + 4, 4);
        if (ne <= 16 && at + 8 + (size_t)ne * 8 <= n) {
            for (u32 e = 0; e < ne; e++) {
                const u8* r = f + at + 8 + 8 * (size_t)e;
                m->otf[e].cat = r[0]; m->otf[e].kind = r[1]; m->otf[e].idx = r[2]; memcpy(&m->otf[e].factor, r + 4, 4);
            }
            m->notf = ne;
            otf_apply(m);
            fprintf(stderr, "model packs: %s: outfit tuning, %u factors%c", path, ne, 10);
            at += 8 + (size_t)ne * 8;
        }
    }
    SDL_free(f);
}

static void scan(const char* dir, int depth) {
    DIR* d = opendir(dir);
    if (!d || depth > 8) { if (d) closedir(d); return; }
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) { scan(path, depth + 1); continue; }
        u64 k;
        if (parse_key(e->d_name, &k)) load_snm(path, k);
    }
    closedir(d);
}

static bool g_dump;
static void init_packs(void);
/* (2026-12-14) the character packs (a character.json), sorted by name: character numbers 12, 13, ... (nmodel_skins) */
static char g_cpack[32][512];
static int g_ncpack;
static u32 g_nm_cap;
#define NM_RUNTIME 160
void nmodel_init(void) {
    init_packs();
    /* room for the models made at run time (hats.c), kept now: the list must not move while it is drawn */
    g_models = (NModel*)realloc(g_models, (g_nmodels + NM_RUNTIME) * sizeof *g_models);
    g_nm_cap = g_nmodels + NM_RUNTIME;
}
static void init_packs(void) {
    g_dump = getenv("SNC_MODELDUMP") && atoi(getenv("SNC_MODELDUMP"));
    if (g_dump) SDL_CreateDirectory("modeldump");
    const char* root = getenv("SNC_MODS");
    if (!root) root = "mods";
    if (!strcmp(root, "none")) return;
    DIR* d = opendir(root);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char mdir[1024];
        snprintf(mdir, sizeof mdir, "%s/%s/character.json", root, e->d_name);
        {   FILE* cj = fopen(mdir, "rb");
            if (cj) { fclose(cj); if (g_ncpack < 32) snprintf(g_cpack[g_ncpack++], sizeof g_cpack[0], "%s/%s", root, e->d_name); } }
        read_pack_look(mdir, g_pack_look);
        snprintf(mdir, sizeof mdir, "%s/%s/models", root, e->d_name);
        scan(mdir, 0);
        memset(g_pack_look, 0, sizeof g_pack_look);
    }
    closedir(d);
    for (int i = 1; i < g_ncpack; i++)                       /* (name order, as mods.c numbers them) */
        for (int j = i; j > 0 && strcmp(g_cpack[j - 1], g_cpack[j]) > 0; j--) {
            char t[512]; memcpy(t, g_cpack[j], 512); memcpy(g_cpack[j], g_cpack[j - 1], 512); memcpy(g_cpack[j - 1], t, 512);
        }
    if (g_nmodels) fprintf(stderr, "model packs: %u replacement models\n", g_nmodels);
}

char g_outfit[48];
static int g_outfit_init;
static void outfit_init(void) {
    if (g_outfit_init) return;
    g_outfit_init = 1;
    const char* e = getenv("SNC_OUTFIT");
    if (e) { snprintf(g_outfit, sizeof g_outfit, "%s", e); return; }
    FILE* f = fopen("outfit.cfg", "r");
    if (f) {
        char b[64] = {0};
        if (fgets(b, sizeof b, f)) {
            size_t l = strlen(b);
            while (l && (b[l - 1] == '\n' || b[l - 1] == '\r' || b[l - 1] == ' ')) b[--l] = 0;
            snprintf(g_outfit, sizeof g_outfit, "%s", b);
        }
        fclose(f);
    }
}
int nmodel_find(u64 key) {                               /* (the chosen outfit's model first, else the pack's own) */
    outfit_init();
    int own = -1;
    for (u32 i = 0; i < g_nmodels; i++) {
        if (g_models[i].key != key) continue;
        if (g_outfit[0] && !strcmp(g_models[i].outfit, g_outfit)) return (int)i;
        if (!g_models[i].outfit[0] && own < 0) own = (int)i;
    }
    return own;
}
const char* nmodel_outfit_name(int i) {
    int k = 0;
    for (u32 a = 0; a < g_nmodels; a++) {
        if (!g_models[a].outfit[0]) continue;
        bool seen = false;
        for (u32 b = 0; b < a; b++) if (!strcmp(g_models[b].outfit, g_models[a].outfit)) seen = true;
        if (!seen && k++ == i) return g_models[a].outfit;
    }
    return NULL;
}
void nmodel_set_outfit(const char* name) {
    outfit_init();
    snprintf(g_outfit, sizeof g_outfit, "%s", name ? name : "");
    if (getenv("SNC_OUTFIT")) return;                     /* (tests: not saved) */
    FILE* f = fopen("outfit.cfg", "w");
    if (f) { fprintf(f, "%s\n", g_outfit); fclose(f); }
}
const char* nmodel_outfit_now(void) { outfit_init(); return g_outfit; }
/* (2026-12-14) the character select's skins (nmodel.h) */
static const char* type_pack(int type) { int k = type - 12; return k >= 0 && k < g_ncpack ? g_cpack[k] : NULL; }
int nmodel_skins(int type, const char** out, int max) {
    const char* p = type_pack(type);
    if (!p || max < 2) return 0;
    int n = 1;
    out[0] = "";
    for (u32 a = 0; a < g_nmodels && n < max; a++) {
        if (!g_models[a].outfit[0] || strcmp(g_models[a].pack, p)) continue;
        bool seen = false;
        for (int k = 1; k < n; k++) if (!strcmp(out[k], g_models[a].outfit)) seen = true;
        if (!seen) out[n++] = g_models[a].outfit;
    }
    for (int i = 2; i < n; i++)                               /* (in name order, after the pack's own) */
        for (int j = i; j > 1 && strcmp(out[j - 1], out[j]) > 0; j--) { const char* t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n > 1 ? n : 0;
}
const char* nmodel_skin_label(int type, const char* outfit) {
    if (!outfit || !outfit[0]) return "Original";
    static struct { int type; char outfit[48]; char label[48]; } seen[16];
    static int ns;
    for (int i = 0; i < ns; i++) if (seen[i].type == type && !strcmp(seen[i].outfit, outfit)) return seen[i].label;
    char lab[48];
    snprintf(lab, sizeof lab, "%s", outfit);
    const char* p = type_pack(type);
    if (p) {
        char path[700];
        snprintf(path, sizeof path, "%s/models/outfits/%s/name.txt", p, outfit);
        FILE* f = fopen(path, "r");
        if (f) {
            char b[64] = {0};
            if (fgets(b, sizeof b, f)) {
                size_t l = strlen(b);
                while (l && (b[l - 1] == '\n' || b[l - 1] == '\r' || b[l - 1] == ' ')) b[--l] = 0;
                const char* s = b;
                if ((u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF) s += 3;   /* (a UTF-8 mark: Notepad) */
                if (*s) snprintf(lab, sizeof lab, "%s", s);
            }
            fclose(f);
        }
    }
    if (ns == 16) return outfit;
    seen[ns].type = type;
    snprintf(seen[ns].outfit, sizeof seen[ns].outfit, "%s", outfit);
    snprintf(seen[ns].label, sizeof seen[ns].label, "%s", lab);
    return seen[ns++].label;
}
NModel* nmodel_get(int id) { return id >= 0 && (u32)id < g_nmodels ? &g_models[id] : NULL; }
/* a model made at run time (hats.c, decode thread): copied into the list - which has room kept for them (made at the
   first one, before any is drawn: the GL thread reads the list while the decode thread adds), -1 when full */
int nmodel_add_runtime(NModel* m) {
    if (g_nmodels >= g_nm_cap) return -1;
    g_models[g_nmodels] = *m;
    return (int)g_nmodels++;
}
bool nmodel_dumping(void) { return g_dump; }
bool nmodel_any(void) { return g_nmodels != 0; }

/* ---- physics bones (SNM4 'PHY1', decode thread) ----
   KawaiiPhysics' algorithm (AnimNode_KawaiiPhysics: SimulateModifyBones / ApplySimulateResult), in the model's
   object space, once per game frame per character on screen (several views of one frame: one step). Each record is
   a bone with its own palette entry after the game's; parents come first. A root (flag 1) stays at its pose and
   only turns towards its child; every other bone is a point that keeps its velocity (x (1 - Damping)), takes a
   share of the character's own movement (1 - WorldDampingLocation / Rotation: from its world matrix, frame to
   frame), falls with Gravity, is pulled back to where its pose puts it relative to its parent (1 - (1 -
   Stiffness)^(60 dt)), is kept out of the capsules (with its Radius) and within LimitAngle of its pose direction,
   and keeps its bone length. A bone with exactly one child (or a dummy tip, flag 2) turns from its pose direction to
   the simulated one; a leaf keeps its pose rotation. The pose of a physics bone = its chain's game bone's palette
   matrix (the bones never animate). The palette entry = [Q L | loc - Q L jpos] (L = that game bone's matrix). */
#include <math.h>
#define PHYS_SLOTS 64
#define PHYS_MAX 220
#define R3_FALL_G 37.0f      /* round 3 #26: the kart's free-fall acceleration in her model space (units / s^2,
                                measured on the Physics Test track's big drop): weightless 1 = no gravity in free fall */
#define R3_HIT_G 400.0f      /* round 3 #45: a change of speed (units / s^2) taken as a hard hit (about the top 5% of a
                                race's frames) */
typedef struct {
    u32 atomic, used;
    int model;
    bool init;
    u32 frame;
    float dt_old;
    float ltm[16];
    float loc[PHYS_MAX][3], prev[PHYS_MAX][3];          /* bones */
    float tloc[PHYS_MAX][3], tprev[PHYS_MAX][3];        /* dummy tips */
    float shift_prev[PHYS_MAX][3], shift_cur[PHYS_MAX][3];   /* SHIFT: last frame's / this frame's offset */
    float push_off[PHYS_MAX][3];                             /* a breast's offset from her arm's push ('PSH1') */
    float lift_up[PHYS_MAX];                                 /* (2026-11-30) a breast's rise (bind units, 0 going down):
                                                                the top fullness (palette entry 246, nmodel_folds) */
    u32 shift_frame;
    /* 'PHX1' */
    float pose_prev[PHYS_MAX][3], tpose_prev[PHYS_MAX][3];   /* last frame's poses (the smaller steps blend them) */
    float move_prev[3];                                      /* last frame's movement (its change: the inertia) */
    float rip[PHYS_MAX][3], ripv[PHYS_MAX][3];               /* a SHIFT bounce's ripple: a second, lagging spring */
    float acc_hist[2][3];                                    /* 'PHX2': the last two frames' change of speed */
    float capprev[64][3];                                    /* the capsules' middles last frame */
    float time;                                              /* seconds since the reset (gusts, flutter) */
    float frame_dt;                                          /* this frame's time (the palette's per-second scaling) */
    float bd[8];                                             /* 'BDY1': crouch, side lean, forward lean, head turn -
                                                                each its value and speed */
    float breath, exert;                                     /* her breath's phase (rad), exertion 0..1 (fold 253) */
    float blink_t, blink_s, blink_w; u32 blink_rng;
    float squint;                                            /* (R16) her eyes narrowed against the wind (0..1) */
    int face_ev; float face_t, air_t, spd_avg, face_cd;               /* (R18) the auto reaction (-1 none: 0 hit, 1 air,
                                                                2 landing, 3 boost), its time left, airtime, speed */          /* (R15) her blink: time to the next, time into this one
                                                                (< 0 none), its closing 0..1 (fold 246), the dice */
    int test_id; float test_t, test_x, test_z;               /* the F1 tool's test motion: which, its time, travel */
    float aft[PHYS_MAX][3], aftv[PHYS_MAX][3];               /* round 3 #50: a SHIFT bounce's aftershock spring */
    float rip_env[PHYS_MAX], rip_ph[PHYS_MAX];               /* (R11) its ripple: strength (peak-held), wave phase */
    float rip_dir[PHYS_MAX];                                 /* (R12) +1: the wave runs down the cheek, -1: up */
    float buzz_t, buzz_a[4];                                 /* #27: the ground buzz's time, its eased amplitude and
                                                                frequencies (now) */
    int buzz_mat;                                            /* the surface under her board (-1 air / none) */
    float twist;                                             /* #41: her turn rate (rad/s), eased 0.3 s (strand twist) */
    float iso_ltm[16];                                       /* the board's frame when the test motion began (freeze) */
    float wbase[PHYS_MAX][3];                                /* (R6 weight: the tilt's slow mean - her riding stance) */
    float flare;                                             /* #38: how far her skirt swings out (deg, mean; fold 251) */
    int ta_live, ta_clip, ta_prev; float ta_t, ta_pt, ta_blend;       /* (test animations) the clip playing, the one fading out,
                                                                their times, the fade 0..1 */
    float ta_ltm[16];                                        /* the kart's frame when the test animation began */
    int model_id;                                            /* (2026-11-30) the model it last ran (+ 1): an outfit
                                                                switch starts its physics afresh */
} PhysState;
static PhysState g_phys[PHYS_SLOTS];

/* TEST ANIMATIONS (2026-11-28, the user: "the custom character keeps wobbling on the board and the idle animation always plays so it's
   hard to see difference in settings. Can you make stationary animations ... small jump, medium jump, and then a big
   jump ... difference on how crouched or bent over she is"): the test animation file (a dev tool:
   6 postures x 5 moves, per frame the skinning matrix of each game bone) played instead of her game animation (her
   game bones' palette entries replaced before her physics), the kart's frame held where it was when it began (her
   physics feels only the clip) and her board drawn at rest (nmodel_scale_palette). the dev build's model physics tab > Test bench;
   SNC_TESTANIM=<posture>,<move> (tests). Catmull-Rom between the 60 a second frames, 0.4 s fades between clips. */
typedef struct { char name[32]; u32 posture, move, nf, kind; float per, a0, a1; const float* f; u32 board, extra; } TaClip;
/* MTA3 flags: 1 board - each frame ends with her board's matrix (12 floats); 2 extra - then 4 floats: her face's eye /
   mouth pose (DIVA pose index + 1, 0 none), 2 spare */
static TaClip g_ta[256];
static u32 g_ta_n, g_ta_nb;
static float g_ta_fps = 60.0f;
static float g_ta_board[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};   /* (MTA3) her board this frame (bind -> model) */
float g_face_blush;                                           /* (MTA3 extra 3) her blush 0..1 (gfx_gl.c) */
static int g_ta_face[2] = {-1, -1};                          /* (MTA3 extra) the clip's expression: eye, mouth (-1 none) */
static int g_ta_state;                                       /* 0 not tried, 1 loaded, -1 missing */
int g_tanim, g_tanim_posture, g_tanim_move;                  /* (F1) on, posture, move */
float g_tanim_speed = 1.0f;
float g_tanim_period;                                        /* (F1) "Repeat every" s: a looping move's cycle, a one-off
                                                                move's repeat; 0 = the clip's own */
int g_tanim_restart;
static const char* g_ta_dir;                                 /* her pack folder (her board shares it) */
static bool ta_load(void) {
    if (g_ta_state) return g_ta_state > 0;
    g_ta_state = -1;
    const char* path = getenv("SNC_TESTANIMS");
    FILE* f = fopen(path && *path ? path : "miku_test_anims.bin", "rb");
    if (!f) { fprintf(stderr, "test animations: %s not found%c", path ? path : "miku_test_anims.bin", 10); return false; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8* d = (u8*)malloc((size_t)n);
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n || n < 16 || (memcmp(d, "MTA1", 4) && memcmp(d, "MTA2", 4) && memcmp(d, "MTA3", 4))) { fclose(f); free(d); return false; }
    bool v3 = !memcmp(d, "MTA3", 4), v2 = v3 || !memcmp(d, "MTA2", 4);   /* (MTA3: + a flags word per clip) */
    fclose(f);
    u32 nc, nb; memcpy(&nc, d + 4, 4); memcpy(&nb, d + 8, 4); memcpy(&g_ta_fps, d + 12, 4);
    long o = 16;
    for (u32 i = 0; i < nc && i < 256; i++) {
        long hd = v3 ? 64 : v2 ? 60 : 44;
        if (o + hd > n) break;
        TaClip* c = &g_ta[g_ta_n];
        memcpy(c->name, d + o, 32); c->name[31] = 0;
        memcpy(&c->posture, d + o + 32, 4); memcpy(&c->move, d + o + 36, 4); memcpy(&c->nf, d + o + 40, 4);
        c->kind = 0; c->per = (float)c->nf / g_ta_fps; c->a0 = 0.0f; c->a1 = c->per;
        if (v2) { memcpy(&c->kind, d + o + 44, 4); memcpy(&c->per, d + o + 48, 4); memcpy(&c->a0, d + o + 52, 4); memcpy(&c->a1, d + o + 56, 4); }
        c->board = c->extra = 0;
        if (v3) { u32 fl; memcpy(&fl, d + o + 60, 4); c->board = fl & 1u; c->extra = (fl >> 1) & 1u; }
        o += hd;
        long sz = (long)c->nf * ((nb + c->board) * 12 + c->extra * 4) * 4;
        if (o + sz > n || !c->nf) break;
        c->f = (const float*)(d + o);
        o += sz;
        g_ta_n++;
    }
    g_ta_nb = nb;
    g_ta_state = g_ta_n ? 1 : -1;
    fprintf(stderr, "test animations: %u clips, %u bones%c", g_ta_n, nb, 10);
    return g_ta_state > 0;
}
static int ta_find(int posture, int move) {
    for (u32 i = 0; i < g_ta_n; i++) if ((int)g_ta[i].posture == posture && (int)g_ta[i].move == move) return (int)i;
    return -1;
}
float nmodel_tanim_length(void) {                             /* (F1) the playing clip's length, s */
    if (g_ta_state <= 0) return 0.0f;
    int c = ta_find(g_tanim_posture, g_tanim_move);
    return c >= 0 ? (float)g_ta[c].nf / g_ta_fps : 0.0f;
}
/* (F1) the selected clip's timing: kind (0 one-off, 1 looping), its own repeat / cycle (s), the shortest repeat */
int nmodel_tanim_timing(float* natural, float* shortest) {
    *natural = *shortest = 0.0f;
    if (!ta_load()) return -1;
    int c = ta_find(g_tanim_posture, g_tanim_move);
    if (c < 0) return -1;
    *natural = g_ta[c].per;
    *shortest = g_ta[c].kind ? 0.08f : g_ta[c].a1 - g_ta[c].a0;
    return (int)g_ta[c].kind;
}
/* (F1) the names: posture / move i (from the clip names "posture, move"); NULL past the last */
const char* nmodel_tanim_name(int what, int i) {
    if (!ta_load()) return NULL;
    static char buf[2][64][32];
    for (u32 k = 0; k < g_ta_n; k++) {
        if ((int)(what ? g_ta[k].move : g_ta[k].posture) != i) continue;
        const char* cm = strstr(g_ta[k].name, ", ");
        char* o = buf[what][i & 63];
        if (what) snprintf(o, 32, "%s", cm ? cm + 2 : g_ta[k].name);
        else snprintf(o, 32, "%.*s", cm ? (int)(cm - g_ta[k].name) : 31, g_ta[k].name);
        if (o[0] >= 'a' && o[0] <= 'z') o[0] = (char)(o[0] - 32);
        return o;
    }
    return NULL;
}
/* the clip's sample time for its clock s: looping moves - s is the phase (0..1) of a cycle; one-off moves - s is
   the time into the repeat: the move (its active span), then still */
static float ta_when(const TaClip* c, float s) {
    if (c->kind == 1) return s * ((float)c->nf / g_ta_fps);
    float span = c->a1 - c->a0;
    return s < span ? c->a0 + s : c->a1;
}
/* the clock advanced by fdt (wrapping): looping - by fdt / cycle; one-off - by fdt x speed, repeating every period */
static float ta_tick(const TaClip* c, float s, float fdt) {
    float P = g_tanim_period > 0.0f ? g_tanim_period : c->per;
    if (c->kind == 1) {
        if (P < 0.08f) P = 0.08f;
        s += fdt / P;
        return s - floorf(s);
    }
    float span = c->a1 - c->a0;
    if (P < span) P = span;
    float sp = g_tanim_speed > 0.05f ? g_tanim_speed : 0.05f;
    s += fdt * sp;
    return s >= P ? fmodf(s, P) : s;
}
static void ta_sample(const TaClip* c, float t, float* out) {   /* (nb + board) x 12 floats at time t (looping), then
                                                                   the extras (nearest frame) */
    u32 nb = g_ta_nb + c->board, nf = c->nf, sd = nb * 12 + c->extra * 4;
    if (nf < 2) { memcpy(out, c->f, (size_t)sd * 4); return; }
    float x = fmodf(t * g_ta_fps, (float)nf);
    if (x < 0.0f) x += (float)nf;
    u32 i1 = (u32)x; float u = x - (float)i1;
    if (i1 >= nf) i1 = nf - 1;
    const float* p0 = c->f + (size_t)((i1 + nf - 1) % nf) * sd;
    const float* p1 = c->f + (size_t)i1 * sd;
    const float* p2 = c->f + (size_t)((i1 + 1) % nf) * sd;
    const float* p3 = c->f + (size_t)((i1 + 2) % nf) * sd;
    if (c->extra) memcpy(out + nb * 12, (u < 0.5f ? p1 : p2) + nb * 12, 16);
    float u2 = u * u, u3 = u2 * u;
    for (u32 k = 0; k < nb * 12; k++)
        out[k] = 0.5f * (2.0f * p1[k] + (p2[k] - p0[k]) * u + (2.0f * p0[k] - 5.0f * p1[k] + 4.0f * p2[k] - p3[k]) * u2
                         + (3.0f * p1[k] - p0[k] - 3.0f * p2[k] + p3[k]) * u3);
}
static void ta_ortho(float* s) {                                /* the rotation rows made orthonormal again */
    float* a = s; float* b = s + 3; float* c = s + 6;
    float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); if (l < 1e-8f) return;
    for (int k = 0; k < 3; k++) a[k] /= l;
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    for (int k = 0; k < 3; k++) b[k] -= d * a[k];
    l = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]); if (l < 1e-8f) return;
    for (int k = 0; k < 3; k++) b[k] /= l;
    float x[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    float sg = x[0] * c[0] + x[1] * c[1] + x[2] * c[2] < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 3; k++) c[k] = sg * x[k];
}
/* HER SPIN-OUT IN RACES (2026-11-30, the user: "Work on the spin-out animation", "eye candy for the viewer"): when the
   game plays her rider's 'spin' clip (one of her animation handles player +0x2C0[i] on the clip whose name hash is
   FNV-1a 'spin', its time running), the test animation file's spin-out (posture 5, move g_race_spin: 27 = the
   kick-slam) plays over it on the game's clock (its 1.767 s = the clip's active span) - her bones, her board (its
   own motion in the clip), her face and blush - faded in over 0.12 s and out over the last 0.2 s. Unlike the test
   bench the kart's frame stays live (she rides the spinning kart; her physics feel both). The game's own spin clip
   still runs underneath (timing, events). the dev build's model physics tab > Test bench "Spin-out in races"; SNC_RACESPIN=<move>
   (0: the game's own clip); SNC_SPINLOG (tests): its start / end. */
int g_race_spin = 27;
int g_race_show = 1;                                           /* (F1) her show-offs in races (below) */
float g_rs_w;                                                  /* the race clip's weight this frame (0 = none) */
float g_rs_t = -1.0f;                                          /* the SPIN-OUT's time (s; -1 not playing): the spin-out
                                                                  camera (tool_photo.c spin_cam) */
static inline u32 g_r32(u32 a);
static inline float g_rf(u32 a);
#define SPIN_LEN 1.767f                                        /* (her 'spin' clip in model.trm, s) */
#define HASH_SPIN 0x0914D819u                                  /* FNV-1a 'spin' */
#define HASH_VICTORY 0x38ED5BD5u                               /* FNV-1a 'victory' (RaceWon, RaceWonLoop) */
/* HER SHOW-OFFS IN RACES (2026-11-30, a dev tool; the user OK'd them): the test animation file's
   'riding stance' moves 30.. on her own clock -
     victory (30)  when the game plays her 'victory' clip (she won); its held pose (from VICTORY_LOOP s) loops while
                   the game's does, faded out when it stops
     stretch (31)  standing still for 2 s (the start line's countdown, a stop): once, then not for 12 s; it stops
                   (fades out) as soon as she moves off
     taunt (32)    she overtakes someone: a racer seen close ahead of her (within 14 units, 60 deg of her board's
                   nose) is close behind her (within 10, past 110 deg) less than 2.5 s later; then not for 6 s
   faded in over 0.25 s, out over their last 0.3 s; the spin-out (above) comes first. the dev build's model physics tab > Test bench
   "Show-offs in races"; SNC_RACESHOW=0 off; SNC_SHOWTEST=<move>,<frame> (tests: starts that clip at that frame). */
#define SHOW_VICTORY 30
#define SHOW_STRETCH 31
#define SHOW_TAUNT 32
#define VICTORY_LOOP 3.3f
static u32 race_kart_near(const float* w) {                   /* the kart nearest world point w (within 5 units) */
    u32 base = g_r32(0x802B8980u), k0 = base ? g_r32(base + 0xE8) : 0, best = 0;
    float bd = 25.0f;
    for (u32 i = 0; i < 8 && k0; i++) {
        u32 k = k0 + 0x980u * i;
        if (g_r32(k + 4) != 0x80344510u) break;
        float d = 0.0f;
        for (int j = 0; j < 3; j++) { float x = g_rf(k + 0x1F0 + 4u * (u32)j) - w[j]; d += x * x; }
        if (d < bd) { bd = d; best = k; }
    }
    return best;
}
/* the time of the clip with this name hash on her rider's animation handles (player +0x2C0[i]) while it runs, -1
   when it does not; slot k: its own memory (a frame without a game tick: the time stands - held a few frames, else
   she blinked to the game's pose) */
static float handle_time(u32 ent, u32 hash, int k, u32 frame, float tmax) {
    static u32 lf[2] = {0xFFFFFFFFu, 0xFFFFFFFFu}, lh[2]; static float lt[2] = {-1.0f, -1.0f}, out[2] = {-1.0f, -1.0f};
    static int stale[2];
    static int log_ = -1; if (log_ < 0) log_ = getenv("SNC_SPINLOG") != NULL;
    if (frame == lf[k]) return out[k];
    lf[k] = frame;
    float prev = out[k]; out[k] = -1.0f;
    if (ent) for (u32 i = 0; i < 59; i++) {
        u32 h = g_r32(ent + 0x2C0 + 4 * i), clip = h ? g_r32(h + 0x14) : 0;
        if (!clip || g_r32(clip) != hash) continue;
        float t = g_rf(h);
        if (h == lh[k] && t >= 0.0f && t < tmax) {
            if (t != lt[k]) { out[k] = t; stale[k] = 0; }
            else if (prev >= 0.0f && ++stale[k] <= 6) out[k] = t;
        }
        lh[k] = h; lt[k] = t;
        break;
    }
    if (log_ && (out[k] >= 0.0f) != (prev >= 0.0f)) fprintf(stderr, "spinlog: frame %u clip %08X %s (t %.3f)%c", frame, hash, out[k] >= 0.0f ? "start" : "end", out[k] >= 0.0f ? out[k] : lt[k], 10);
    return out[k];
}
/* she has just overtaken someone (see above); me = her kart, ltm her board's frame (rows: left, up, nose) */
static bool overtaken(u32 me, const float* ltm, float dt) {
    static float front_age[8] = {99, 99, 99, 99, 99, 99, 99, 99};
    u32 base = g_r32(0x802B8980u), k0 = base ? g_r32(base + 0xE8) : 0;
    float l0 = ltm[0] * ltm[0] + ltm[1] * ltm[1] + ltm[2] * ltm[2], l2 = ltm[8] * ltm[8] + ltm[9] * ltm[9] + ltm[10] * ltm[10];
    bool hit = false;
    if (l0 < 1e-12f || l2 < 1e-12f) return false;
    for (u32 i = 0; i < 8 && k0; i++) {
        u32 k = k0 + 0x980u * i;
        if (g_r32(k + 4) != 0x80344510u) break;
        if (k == me) continue;
        float d[3];
        for (int j = 0; j < 3; j++) d[j] = g_rf(k + 0x1F0 + 4u * (u32)j) - ltm[12 + j];
        float lx = (d[0] * ltm[0] + d[1] * ltm[1] + d[2] * ltm[2]) / l0, lz = (d[0] * ltm[8] + d[1] * ltm[9] + d[2] * ltm[10]) / l2;
        float dist = sqrtf(lx * lx + lz * lz), b = fabsf(atan2f(lx, lz)) * 57.29578f;
        if (dist < 14.0f && b < 60.0f) front_age[i] = 0.0f;
        else front_age[i] += dt;
        if (dist < 10.0f && b > 110.0f && front_age[i] < 2.5f) { hit = true; front_age[i] = 99.0f; }
        {   static int lg = -1; static u32 n; if (lg < 0) lg = getenv("SNC_SPINLOG") != NULL;
            if (lg && dist < 20.0f && (n++ % 20) == 0) fprintf(stderr, "showlog: racer %u dist %.1f bearing %.0f front_age %.2f%c", i, dist, b, front_age[i], 10); }
    }
    return hit;
}
static void ta_blend12(float* M, const float* s, float w) {    /* a palette entry towards the clip's (12 floats), w */
    float x[12] = {M[0], M[1], M[2], M[4], M[5], M[6], M[8], M[9], M[10], M[12], M[13], M[14]};
    for (int k = 0; k < 12; k++) x[k] += (s[k] - x[k]) * w;
    if (w < 1.0f) {                                            /* (the rotation rows orthonormal again) */
        float* a = x; float* b = x + 3; float* c = x + 6;
        float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (l > 1e-8f) {
            for (int k = 0; k < 3; k++) a[k] /= l;
            float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            for (int k = 0; k < 3; k++) b[k] -= d * a[k];
            l = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
            if (l > 1e-8f) {
                for (int k = 0; k < 3; k++) b[k] /= l;
                float y[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
                float sg = y[0] * c[0] + y[1] * c[1] + y[2] * c[2] < 0.0f ? -1.0f : 1.0f;
                for (int k = 0; k < 3; k++) c[k] = sg * y[k];
            }
        }
    }
    M[0] = x[0]; M[1] = x[1]; M[2] = x[2]; M[4] = x[3]; M[5] = x[4]; M[6] = x[5];
    M[8] = x[6]; M[9] = x[7]; M[10] = x[8]; M[12] = x[9]; M[13] = x[10]; M[14] = x[11];
}
static struct { int on, move, ending; float t, len, loop0, fade, still, cool[3]; u32 frame; } RC;
static void show_start(int move) {
    int c = ta_find(5, move);
    if (c < 0) return;
    const TaClip* cl = &g_ta[c];
    RC.on = 1; RC.move = move; RC.ending = 0; RC.t = 0.0f; RC.fade = 1.0f;
    RC.len = cl->a1 > cl->a0 ? cl->a1 - cl->a0 : (float)cl->nf / g_ta_fps;
    RC.loop0 = move == SHOW_VICTORY ? VICTORY_LOOP : 0.0f;
    if (move == SHOW_STRETCH) { RC.cool[1] = 12.0f; RC.still = 0.0f; }
    if (move == SHOW_TAUNT) RC.cool[2] = 6.0f;
    {   static int lg = -1; if (lg < 0) lg = getenv("SNC_SPINLOG") != NULL;
        if (lg) fprintf(stderr, "showlog: start move %d (%.2f s)%c", move, RC.len, 10); }
}
static bool race_clip(NModel* m, PhysState* st, float* pal, const float* ltm, u32 frame, float dt) {
    static int init, test_move = -1; static u32 test_frame;
    if (!init) {
        init = 1;
        const char* e = getenv("SNC_RACESPIN"); if (e) g_race_spin = atoi(e);
        e = getenv("SNC_RACESHOW"); if (e) g_race_show = atoi(e);
        e = getenv("SNC_SHOWTEST"); if (e) sscanf(e, "%d,%u", &test_move, &test_frame);
    }
    g_rs_w = 0.0f; g_rs_t = -1.0f;
    if (!m->phx || !ta_load()) return false;
    u32 kart = race_kart_near(ltm + 12), car = kart ? g_r32(kart + 0x2EC) : 0, ent = car ? g_r32(car + 0x2E0) : 0;
    if (!ent) { RC.on = 0; return false; }
    float fdt = dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f;
    bool tick = frame != RC.frame;
    RC.frame = frame;
    int move = -1; float w = 0.0f, ts = -1.0f, tc_set = -1.0f;
    /* (2026-12-05, the user: "Visual tail sounds fine" - a spin-out clip LONGER than the game's spin (its span, a1 - a0,
       past SPIN_LEN: the kick-slam with its slap, 2.18 s) plays 1:1 on the game's clock and then runs on by itself for
       the rest of its span while she already rides again - gameplay untouched; faded out over its last 0.2 s. A clip
       of the spin's length is squeezed into it as before) */
    static float tail_t = -1.0f;
    float span_s = 0.0f;
    if (g_race_spin > 0) {
        int c0 = ta_find(5, g_race_spin);
        if (c0 >= 0) span_s = g_ta[c0].a1 > g_ta[c0].a0 ? g_ta[c0].a1 - g_ta[c0].a0 : g_ta[c0].per;
        ts = handle_time(ent, HASH_SPIN, 0, frame, SPIN_LEN + 0.05f);
    }
    bool longer = span_s > SPIN_LEN + 0.05f;
    if (ts >= 0.0f) {                                          /* her spin-out: the game's clock */
        RC.on = 0;
        move = g_race_spin; g_rs_t = ts;
        float u = longer ? ts / 0.12f : fminf(ts / 0.12f, (SPIN_LEN - ts) / 0.2f);
        u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
        w = u * u * (3.0f - 2.0f * u);
        if (longer) { tc_set = ts; tail_t = ts; }
    } else if (longer && tail_t >= SPIN_LEN - 0.1f && tail_t < span_s) {   /* the tail (only after a spin that ran to
                                                                              its end - not one cut short, a respawn) */
        RC.on = 0;
        if (tick) tail_t += fdt;
        if (tail_t >= span_s) tail_t = -1.0f;
        else {
            move = g_race_spin;
            float u = (span_s - tail_t) / 0.2f;
            u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
            w = u * u * (3.0f - 2.0f * u);
            tc_set = tail_t;
        }
    } else if (g_race_show > 0) {
        tail_t = -1.0f;
        float tv = handle_time(ent, HASH_VICTORY, 1, frame, 1e9f);
        float spd = sqrtf(g_rf(kart + 0x210) * g_rf(kart + 0x210) + g_rf(kart + 0x214) * g_rf(kart + 0x214) +
                          g_rf(kart + 0x218) * g_rf(kart + 0x218));
        if (tick) {
            for (int k = 0; k < 3; k++) RC.cool[k] -= fdt;
            RC.still = spd < 0.6f ? RC.still + fdt : 0.0f;
        }
        {   /* (a single race never plays her 'victory' slot - she rides on through the results: tested 2026-11-30,
               Quick Race won) she crossed the line first: her player state (entity +0xAA0: 3 finished, 4 the lap
               times) went to finished while no other racer's had - the victory, looping its held pose until the
               next race */
            static u32 fin_ent; static int fin_done;
            u32 lap = g_r32(ent + 0xAD4), laps = g_r32(ent + 0xAD8), pst = g_r32(ent + 0xAA0);
            bool fin = pst >= 3 && pst < 16;
            if (ent != fin_ent) { fin_ent = ent; fin_done = fin; }
            if (fin && !fin_done) {
                fin_done = 1;
                bool first = true;
                u32 base = g_r32(0x802B8980u), k0 = base ? g_r32(base + 0xE8) : 0;
                for (u32 i = 0; i < 8 && k0; i++) {
                    u32 k = k0 + 0x980u * i;
                    if (g_r32(k + 4) != 0x80344510u) break;
                    u32 c2 = g_r32(k + 0x2EC), e2 = c2 ? g_r32(c2 + 0x2E0) : 0;
                    if (!e2 || e2 == ent) continue;
                    u32 s2 = g_r32(e2 + 0xAA0);
                    if (s2 >= 3 && s2 < 16) first = false;
                }
                {   static int lg = -1; if (lg < 0) lg = getenv("SNC_SPINLOG") != NULL;
                    if (lg) fprintf(stderr, "showlog: frame %u finished (lap %u of %u) %s%c", frame, lap, laps, first ? "first" : "not first", 10); }
                if (first) show_start(SHOW_VICTORY);
            }
        }
        if (tv >= 0.0f && !(RC.on && RC.move == SHOW_VICTORY)) show_start(SHOW_VICTORY);
        if (!RC.on && RC.still > 2.0f && RC.cool[1] <= 0.0f) show_start(SHOW_STRETCH);
        if (RC.on && RC.move == SHOW_STRETCH && spd > 2.0f) RC.ending = 1;
        if (tick && overtaken(kart, ltm, fdt) && (!RC.on || RC.move == SHOW_STRETCH) && RC.cool[2] <= 0.0f) show_start(SHOW_TAUNT);
        if (test_move >= 0 && frame >= test_frame) { show_start(test_move); test_move = -1; }
        if (RC.on && tick) {
            RC.t += fdt;
            if (RC.loop0 > 0.0f && RC.t > RC.len) RC.t = RC.loop0 + fmodf(RC.t - RC.loop0, RC.len - RC.loop0);
            else if (RC.t >= RC.len) RC.on = 0;
            if (RC.ending && (RC.fade -= fdt / 0.3f) <= 0.0f) RC.on = 0;
        }
        if (RC.on) {
            float u = fminf(RC.t / 0.25f, RC.loop0 > 0.0f ? 1.0f : (RC.len - RC.t) / 0.3f);
            u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
            move = RC.move; w = u * u * (3.0f - 2.0f * u) * (RC.fade < 0.0f ? 0.0f : RC.fade);
        }
    }
    if (move < 0 || w <= 0.0f) return false;
    int c = ta_find(5, move);
    if (c < 0) return false;
    const TaClip* cl = &g_ta[c];
    float span = cl->a1 > cl->a0 ? cl->a1 - cl->a0 : cl->per;
    float tc = tc_set >= 0.0f ? cl->a0 + tc_set : ts >= 0.0f ? cl->a0 + ts * (span / SPIN_LEN) : cl->a0 + RC.t;
    static float A[65 * 12 + 4];
    static const float I12[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    u32 nb = g_ta_nb > 64 ? 64 : g_ta_nb;
    if (cl->kind == 0 && cl->nf > 1) {                           /* (one-off clips: never wrap into their start) */
        float tl = (float)(cl->nf - 1) / g_ta_fps;
        tc = tc > tl ? tl : tc;
    }
    ta_sample(cl, tc, A);
    g_ta_dir = m->pack;
    g_ta_face[0] = g_ta_face[1] = -1; g_face_blush = 0.0f;
    if (cl->extra) {
        const float* x = A + (nb + cl->board) * 12;
        g_ta_face[0] = (int)(x[0] + 0.5f) - 1; g_ta_face[1] = (int)(x[1] + 0.5f) - 1;
        g_face_blush = (x[2] < 0.0f ? 0.0f : x[2] > 1.0f ? 1.0f : x[2]) * w;
    }
    if (!cl->board) memcpy(A + nb * 12, I12, sizeof I12);
    ta_ortho(A + nb * 12);
    memcpy(g_ta_board, A + nb * 12, sizeof g_ta_board);
    for (u32 b = 0; b < nb; b++) { ta_ortho(A + 12 * b); ta_blend12(pal + 16 * b, A + 12 * b, w); }
    memcpy(st->ta_ltm, ltm, sizeof st->ta_ltm);                /* (live: the caller's 'held' frame is this one) */
    g_rs_w = w;
    {   static int lg = -1; if (lg < 0) lg = getenv("SNC_SPINLOG") != NULL;
        if (lg && frame % 6 == 0) fprintf(stderr, "spinlog: frame %u move %d t %.3f w %.2f heading %.1f pos %.2f %.2f %.2f%c", frame, move, tc, w,
                                          atan2f(ltm[8], ltm[10]) * 57.29578f, ltm[12], ltm[13], ltm[14], 10); }
    return true;
}

/* her game bones' palette entries from the test animation; returns false when off / no file */
static bool ta_apply(NModel* m, PhysState* st, float* pal, const float* ltm, u32 frame, float dt, bool reset) {
    if (!g_tanim || !ta_load()) {
        st->ta_clip = -1; g_ta_face[0] = g_ta_face[1] = -1; g_face_blush = 0.0f;
        return !g_tanim && race_clip(m, st, pal, ltm, frame, dt);   /* (in races: her spin-out, show-offs) */
    }
    g_rs_w = 0.0f; g_rs_t = -1.0f;
    int c = ta_find(g_tanim_posture, g_tanim_move);
    if (c < 0) return false;
    g_ta_dir = m->pack;                                      /* (her pack: her board is in it, any outfit) */
    float fdt = dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f;
    if (reset || st->ta_clip < 0 || st->ta_clip >= (int)g_ta_n) {          /* (starting: from the clip's start, no fade) */
        st->ta_clip = c; st->ta_prev = -1; st->ta_t = 0.0f; st->ta_blend = 1.0f;
        memcpy(st->ta_ltm, ltm, sizeof st->ta_ltm);
    } else if (c != st->ta_clip) {                                         /* another clip: fade over 0.4 s */
        st->ta_prev = st->ta_clip; st->ta_pt = st->ta_t; st->ta_clip = c; st->ta_t = 0.0f; st->ta_blend = 0.0f;
    } else if (frame != st->frame) {
        st->ta_t = ta_tick(&g_ta[st->ta_clip], st->ta_t, fdt);
        if (st->ta_prev >= 0) st->ta_pt = ta_tick(&g_ta[st->ta_prev], st->ta_pt, fdt);
        if (st->ta_blend < 1.0f) st->ta_blend = fminf(1.0f, st->ta_blend + fdt / 0.4f);
    }
    if (g_tanim_restart) { st->ta_t = 0.0f; g_tanim_restart = 0; }
    static float A[65 * 12 + 4], B[65 * 12 + 4];
    static const float I12[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    u32 nb = g_ta_nb > 64 ? 64 : g_ta_nb;
    ta_sample(&g_ta[st->ta_clip], ta_when(&g_ta[st->ta_clip], st->ta_t), A);
    g_ta_face[0] = g_ta_face[1] = -1; g_face_blush = 0.0f;
    if (g_ta[st->ta_clip].extra) {                                         /* (its expression: pose index + 1) */
        const float* x = A + (nb + g_ta[st->ta_clip].board) * 12;
        g_ta_face[0] = (int)(x[0] + 0.5f) - 1; g_ta_face[1] = (int)(x[1] + 0.5f) - 1;
        g_face_blush = x[2] < 0.0f ? 0.0f : x[2] > 1.0f ? 1.0f : x[2];   /* (her blush) */
    }
    if (!g_ta[st->ta_clip].board) memcpy(A + nb * 12, I12, sizeof I12);      /* (no board in the clip: at rest) */
    if (st->ta_prev >= 0 && st->ta_blend < 1.0f) {
        ta_sample(&g_ta[st->ta_prev], ta_when(&g_ta[st->ta_prev], st->ta_pt), B);
        if (!g_ta[st->ta_prev].board) memcpy(B + nb * 12, I12, sizeof I12);
        float u = st->ta_blend, w = u * u * (3.0f - 2.0f * u);
        for (u32 k = 0; k < (nb + 1) * 12; k++) A[k] = B[k] + (A[k] - B[k]) * w;
    }
    ta_ortho(A + nb * 12);
    memcpy(g_ta_board, A + nb * 12, sizeof g_ta_board);
    for (u32 b = 0; b < nb; b++) {
        float* s = A + 12 * b;
        ta_ortho(s);
        float* M = pal + 16 * b;
        M[0] = s[0]; M[1] = s[1]; M[2] = s[2]; M[4] = s[3]; M[5] = s[4]; M[6] = s[5];
        M[8] = s[6]; M[9] = s[7]; M[10] = s[8]; M[12] = s[9]; M[13] = s[10]; M[14] = s[11];
    }
    return true;
}
static int g_phys_off = -1;                             /* SNC_PHYSICS=0: physics bones stay at their pose */

static inline void m_apply(const float* m, const float* v, float* o) {      /* RwMatrix (rows right up at pos) */
    for (int k = 0; k < 3; k++) o[k] = m[k] * v[0] + m[4 + k] * v[1] + m[8 + k] * v[2] + m[12 + k];
}
static inline void m_lin(const float* m, const float* v, float* o) {
    for (int k = 0; k < 3; k++) o[k] = m[k] * v[0] + m[4 + k] * v[1] + m[8 + k] * v[2];
}
static inline float v_dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline float v_len(const float* a) { return sqrtf(v_dot(a, a)); }
static float half_f(u16 h) {                                 /* (R18) IEEE half -> float */
    u32 s_ = (u32)(h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, mn = h & 0x3FFu, o;
    if (e == 0) { if (!mn) o = s_; else { e = 127 - 15 + 1; while (!(mn & 0x400u)) { mn <<= 1; e--; } mn &= 0x3FFu; o = s_ | (e << 23) | (mn << 13); } }
    else if (e == 31) o = s_ | 0x7F800000u | (mn << 13);
    else o = s_ | ((e - 15 + 127) << 23) | (mn << 13);
    float r; memcpy(&r, &o, 4); return r;
}
/* 3x3 inverse of a matrix's linear part (columns right, up, at): out maps world vectors to object */
static bool m3_inv(const float* m, float out[9]) {
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-12f) return false;
    float r = 1.0f / det;
    out[0] = (e * i - f * h) * r; out[1] = (c * h - b * i) * r; out[2] = (b * f - c * e) * r;
    out[3] = (f * g - d * i) * r; out[4] = (a * i - c * g) * r; out[5] = (c * d - a * f) * r;
    out[6] = (d * h - e * g) * r; out[7] = (b * g - a * h) * r; out[8] = (a * e - b * d) * r;
    return true;
}
static inline void m3_mul_v(const float* m, const float* v, float* o) {     /* row-major 3x3 x column vector */
    for (int k = 0; k < 3; k++) o[k] = m[3 * k] * v[0] + m[3 * k + 1] * v[1] + m[3 * k + 2] * v[2];
}
/* the rotation (row-major 3x3) taking direction a to direction b (FQuat::FindBetweenVectors) */
static void rot_between(const float* a0, const float* b0, float r[9]) {
    float la = v_len(a0), lb = v_len(b0);
    for (int k = 0; k < 9; k++) r[k] = (k % 4 == 0) ? 1.0f : 0.0f;
    if (la < 1e-9f || lb < 1e-9f) return;
    float a[3] = {a0[0] / la, a0[1] / la, a0[2] / la}, b[3] = {b0[0] / lb, b0[1] / lb, b0[2] / lb};
    float v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    float c = v_dot(a, b);
    if (c < -0.9999f) return;                             /* opposite: leave it (does not happen within limits) */
    float k = 1.0f / (1.0f + c);
    float x = v[0], y = v[1], z = v[2];
    r[0] = 1 - k * (y * y + z * z); r[1] = -z + k * x * y;         r[2] = y + k * x * z;
    r[3] = z + k * x * y;           r[4] = 1 - k * (x * x + z * z); r[5] = -x + k * y * z;
    r[6] = -y + k * x * z;          r[7] = x + k * y * z;           r[8] = 1 - k * (x * x + y * y);
}

/* a BEND helper's palette entry (flag 8, not simulated): parent P's matrix (the pelvis) turned by gain x the turn of
   game bone `mask` (T, the thigh) relative to it about the bind-space axis gravity[] - the leg's forward bend without
   its turning out or twist - pivoting at jpos (the hip joint), where it meets T. Her leotard's crotch is skinned to it
   (a dev tool): on the thighs it rode them apart in her straddling riding stance. */
static void bend_helper(const float* P, const float* T, const NModelPhys* b, float* o) {
    float pi[9], rel[9];
    if (!m3_inv(P, pi)) { memcpy(o, T, 16 * sizeof(float)); return; }
    for (int r = 0; r < 3; r++)                          /* rel = P^-1 T (row-major; T's columns right / up / at) */
        for (int c = 0; c < 3; c++)
            rel[3 * r + c] = pi[3 * r] * T[4 * c] + pi[3 * r + 1] * T[4 * c + 1] + pi[3 * r + 2] * T[4 * c + 2];
    float w, x, y, z, tr = rel[0] + rel[4] + rel[8];     /* its quaternion */
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2; w = 0.25f * s; x = (rel[7] - rel[5]) / s; y = (rel[2] - rel[6]) / s; z = (rel[3] - rel[1]) / s;
    } else if (rel[0] > rel[4] && rel[0] > rel[8]) {
        float s = sqrtf(1.0f + rel[0] - rel[4] - rel[8]) * 2; w = (rel[7] - rel[5]) / s; x = 0.25f * s; y = (rel[1] + rel[3]) / s; z = (rel[2] + rel[6]) / s;
    } else if (rel[4] > rel[8]) {
        float s = sqrtf(1.0f + rel[4] - rel[0] - rel[8]) * 2; w = (rel[2] - rel[6]) / s; x = (rel[1] + rel[3]) / s; y = 0.25f * s; z = (rel[5] + rel[7]) / s;
    } else {
        float s = sqrtf(1.0f + rel[8] - rel[0] - rel[4]) * 2; w = (rel[3] - rel[1]) / s; x = (rel[2] + rel[6]) / s; y = (rel[5] + rel[7]) / s; z = 0.25f * s;
    }
    float al = v_len(b->gravity), a[3] = {1, 0, 0};
    if (al > 1e-6f) for (int k = 0; k < 3; k++) a[k] = b->gravity[k] / al;
    if (w < 0) { w = -w; x = -x; y = -y; z = -z; }
    float ang = 2.0f * atan2f(x * a[0] + y * a[1] + z * a[2], w) * b->gain;   /* its twist about a, x gain */
    float c = cosf(ang), s = sinf(ang), t = 1.0f - c;
    float R[9] = {c + t * a[0] * a[0],        t * a[0] * a[1] - s * a[2], t * a[0] * a[2] + s * a[1],
                  t * a[0] * a[1] + s * a[2], c + t * a[1] * a[1],        t * a[1] * a[2] - s * a[0],
                  t * a[0] * a[2] - s * a[1], t * a[1] * a[2] + s * a[0], c + t * a[2] * a[2]};
    for (int col = 0; col < 3; col++)                    /* o = P R: its column col = P x R's column col */
        for (int k = 0; k < 3; k++)
            o[4 * col + k] = P[k] * R[col] + P[4 + k] * R[3 + col] + P[8 + k] * R[6 + col];
    o[3] = P[3]; o[7] = P[7]; o[11] = P[11]; o[15] = P[15];
    float jw[3], hj[3];
    m_apply(T, b->jpos, jw);                             /* the hip joint where the thigh puts it */
    m_lin(o, b->jpos, hj);
    for (int k = 0; k < 3; k++) o[12 + k] = jw[k] - hj[k];
}

/* a share u of the rotation r (row-major 3x3): the same axis, u x its angle */
static void rot_frac(const float* r, float u, float* o) {
    float c = (r[0] + r[4] + r[8] - 1.0f) * 0.5f;
    c = c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
    float ang = acosf(c), s = sinf(ang);
    if (s < 1e-4f) { for (int k = 0; k < 9; k++) o[k] = ((k % 4 == 0) ? 1.0f : 0.0f) + (r[k] - ((k % 4 == 0) ? 1.0f : 0.0f)) * u; return; }
    float a[3] = {(r[7] - r[5]) / (2 * s), (r[2] - r[6]) / (2 * s), (r[3] - r[1]) / (2 * s)};
    float t = ang * u, cc = cosf(t), ss = sinf(t), tt = 1.0f - cc;
    o[0] = cc + tt * a[0] * a[0];        o[1] = tt * a[0] * a[1] - ss * a[2]; o[2] = tt * a[0] * a[2] + ss * a[1];
    o[3] = tt * a[0] * a[1] + ss * a[2]; o[4] = cc + tt * a[1] * a[1];        o[5] = tt * a[1] * a[2] - ss * a[0];
    o[6] = tt * a[0] * a[2] - ss * a[1]; o[7] = tt * a[1] * a[2] + ss * a[0]; o[8] = cc + tt * a[2] * a[2];
}

/* round 3 #48: x (>= 0) at most lim - hard (s 0, as before) or, with softness s (0..1), easing in from lim (1 - s)
   and never quite reaching lim (a spring that stiffens near its end instead of a dead stop) */
static float soft_lim(float x, float lim, float s) {
    if (s <= 0.0f) return x > lim ? lim : x;
    float knee = lim * (1.0f - (s > 1.0f ? 1.0f : s)), r = lim - knee;
    if (x <= knee) return x;
    return r > 1e-9f ? knee + r * tanhf((x - knee) / r) : knee;
}

/* the extras of one simulated point ('PHX1'): the velocity kept a step, per-axis stiffness, a push this step */
typedef struct {
    float keep;                          /* the velocity kept a step: (1 - Damping) ^ (1 / steps a frame) */
    const float* ax;                     /* 3 unit axes (9 floats) and their stiffness multipliers, or NULL */
    float axm[3];
    float kick[3];                       /* added once (the body's change of speed, flutter) */
    const float (*shift)[3];             /* the SHIFT offsets (last frame's) for capsules that follow a bounce */
    u32 pal0, nphys;
    int segment;                         /* the segment from the parent kept out of the capsules too */
    float seg_soft;                      /* the share of its overlap it moves out a step (1 at once) */
    float air;                           /* x the world movement's share (gusts; 1 normally) */
    float fric;                          /* on contact: the share of its speed lost this step */
    float drag;                          /* on contact: the share of the capsule's own movement passed on */
    const float (*capmove)[3];           /* per capsule: its movement this step (at its middle), or NULL */
    float pk_off[3];                     /* added to its pose target (a rest offset) */
    /* round 3 (2026-11-26, the realism list 34-56; 0 = as before) */
    float drag2;                         /* air resistance growing with its speed (#40): velocity / (1 + drag2 v) */
    float lie;                           /* lies closer on her body (#39): its own radius x (1 - lie) at contact */
    float stiff_add;                     /* stiffness x (1 + stiff_add) (#29 stiffer at speed) */
    float spring_w;                      /* (R6) a real spring: its angular frequency (rad/s; 0 = the pull as before) */
    float href;                          /* (R7, 'PHX2' flag 8) the pull's reference step (s; 0 = per step as before):
                                            its stiffness is then the same at any frame rate / steps a frame - as at
                                            240 Hz x 3 steps (1/720 s), what the user plays and tuned at */
} PhysExtra;

/* point l (parent point lp) kept out of the capsules (and with x->segment, the segment lp-l too) */
static void phys_collide(const NModel* m, const NModelPhys* s, const float* pal, float* l, const float* lp,
                         const PhysExtra* x, const float* was, float* p) {
    for (u32 c = 0; c < m->ncaps; c++) {                  /* capsules (on game bones) */
        const NModelCap* cp = &m->caps[c];
        if (cp->group && !(cp->group & s->mask)) continue;   /* another group's capsule (the body: hair only) */
        const float* bm = pal + 16 * cp->bone;
        float A[3], B[3], ab[3], al[3];
        m_apply(bm, cp->a, A); m_apply(bm, cp->b, B);
        if (cp->pad[0] && x->shift && cp->pad[0] >= x->pal0 && (u32)(cp->pad[0] - x->pal0) < x->nphys) {
            const float* o = x->shift[cp->pad[0] - x->pal0];   /* (it moves with that bounce: last frame's) */
            for (int k = 0; k < 3; k++) { A[k] += o[k]; B[k] += o[k]; }
        }
        for (int k = 0; k < 3; k++) { ab[k] = B[k] - A[k]; al[k] = l[k] - A[k]; }
        float t = v_dot(ab, ab) > 1e-12f ? v_dot(al, ab) / v_dot(ab, ab) : 0.0f;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float q[3] = {A[0] + ab[0] * t, A[1] + ab[1] * t, A[2] + ab[2] * t}, dq[3] = {l[0] - q[0], l[1] - q[1], l[2] - q[2]};
        float d = v_len(dq), R = cp->r + s->radius * (1.0f - x->lie);
        if (d < R && d > 1e-9f) {
            for (int k = 0; k < 3; k++) l[k] = q[k] + dq[k] / d * R;
            if (p && x->fric > 0.0f) for (int k = 0; k < 3; k++) p[k] += (l[k] - p[k]) * x->fric;   /* (it slides
                                                                     and settles on her instead of bouncing off) */
            if (x->drag > 0.0f && x->capmove) for (int k = 0; k < 3; k++) l[k] += x->capmove[c][k] * x->drag;   /* (her
                                                                     moving leg takes it along) */
        }
        if (x->segment) {                                 /* 'PHX1': the whole segment from the parent kept out (a
                                                             thin arm slipped between two hair points 35 cm apart):
                                                             the closest points of segment lp-l and the capsule's axis;
                                                             the point moved so the segment clears it there */
            float d1[3] = {l[0] - lp[0], l[1] - lp[1], l[2] - lp[2]}, r0[3] = {lp[0] - A[0], lp[1] - A[1], lp[2] - A[2]};
            float a = v_dot(d1, d1), e = v_dot(ab, ab), f = v_dot(ab, r0), cc = v_dot(d1, r0), bb = v_dot(d1, ab);
            if (a < 1e-12f || e < 1e-12f) continue;
            float den = a * e - bb * bb, sp = den > 1e-12f ? (bb * f - cc * e) / den : 0.0f;
            sp = sp < 0 ? 0 : sp > 1 ? 1 : sp;
            float tq = (bb * sp + f) / e;
            if (tq < 0) { tq = 0; sp = -cc / a; } else if (tq > 1) { tq = 1; sp = (bb - cc) / a; }
            sp = sp < 0 ? 0 : sp > 1 ? 1 : sp;
            float c1[3], c2[3], dd[3];
            for (int k = 0; k < 3; k++) { c1[k] = lp[k] + d1[k] * sp; c2[k] = A[k] + ab[k] * tq; dd[k] = c1[k] - c2[k]; }
            float dl = v_len(dd);
            if (dl < R && sp > 0.05f) {
                /* out on the side the point was on before this step (deep in, the closest-point direction flips
                   from one side of the arm to the other frame to frame: the tail snapped across it), at most
                   SEG_STEP a step */
                float n_[3], wv[3], wl;
                for (int k = 0; k < 3; k++) wv[k] = was[k] - c2[k];
                float ax_ = v_dot(wv, ab) / e;
                for (int k = 0; k < 3; k++) wv[k] -= ab[k] * ax_;
                wl = v_len(wv);
                if (dl > 1e-6f) for (int k = 0; k < 3; k++) n_[k] = dd[k] / dl;
                else if (wl > 1e-6f) for (int k = 0; k < 3; k++) n_[k] = wv[k] / wl;
                else continue;
                if (wl > 1e-6f && v_dot(n_, wv) < 0.0f) {         /* (the other side: go back round the near one) */
                    for (int k = 0; k < 3; k++) n_[k] = wv[k] / wl;
                    dl = -dl;
                }
                const float SEG_STEP = 0.04f;
                float push = (R - dl) / (sp > 0.25f ? sp : 0.25f) * x->seg_soft;   /* (a share a step: it slides
                                                                     off her arm instead of jumping) */
                if (push > SEG_STEP) push = SEG_STEP;
                for (int k = 0; k < 3; k++) l[k] += n_[k] * push;
            }
        }
    }
}

/* one simulated point k (location l, previous p) under parent point at lp, poses pk / pp */
static void phys_point(const NModel* m, const NModelPhys* s, const float* pal, float* l, float* p, const float* lp,
                       const float* pk, const float* pp, const float* move, const float* rd, const float* grav,
                       float dt, float dt_old, const PhysExtra* x) {
    float vel[3], old[3];
    for (int k = 0; k < 3; k++) { vel[k] = (l[k] - p[k]) * (dt / dt_old); old[k] = l[k]; p[k] = l[k]; }
    if (x->drag2 > 0.0f) {                                /* (#40: the air holds a fast swing back more - dv = -c v |v|
                                                             dt: a step keeps 1 / (1 + c |v| dt), |v| dt = this step's
                                                             move; c per model unit, the same at any frame rate) */
        float r = 1.0f / (1.0f + x->drag2 * v_len(vel));
        for (int k = 0; k < 3; k++) vel[k] *= r;
    }
    for (int k = 0; k < 3; k++) l[k] += vel[k] * x->keep;
    for (int k = 0; k < 3; k++) l[k] += move[k] * (1.0f - s->wdl) * x->air + x->kick[k];
    float rp[3];
    m3_mul_v(rd, old, rp);
    for (int k = 0; k < 3; k++) l[k] += (rp[k] - old[k]) * (1.0f - s->wdr);
    for (int k = 0; k < 3; k++) l[k] += 0.5f * grav[k] * dt * dt;
    float stf = s->stiffness * (1.0f + x->stiff_add);
    stf = stf > 0.95f && stf > s->stiffness ? (s->stiffness > 0.95f ? s->stiffness : 0.95f) : stf;
    float pull = 1.0f - powf(1.0f - stf, 60.0f * dt);
    if (x->href > 0.0f) {                                 /* (a spring: its rate lambda per second / the reference
                                                             step, x dt^2 - the pull a step at href, scaled) */
        float lam = -60.0f * logf(1.0f - (stf < 0.999f ? stf : 0.999f));
        pull = lam * dt * dt / x->href;
        pull = pull > 0.9f ? 0.9f : pull;
    }
    float base[3], pko[3];
    for (int k = 0; k < 3; k++) pko[k] = pk[k] + x->pk_off[k];          /* ('PHX2' rest offset: the target only;
                                                                         the bone's turn is still from its pose) */
    pk = pko;
    for (int k = 0; k < 3; k++) base[k] = lp[k] + (pk[k] - pp[k]);
    if (x->ax && x->spring_w > 0.0f) {                    /* (R6 2026-11-27, the user: "I can't get it to look natural
                                                             and look like they have weight" - the pull above is a
                                                             spring whose frequency grows with the steps a second:
                                                             at 240 Hz x 3 steps the bust shook at ~10 Hz. A real one:
                                                             acceleration w^2 x the way to its target, per axis w x
                                                             sqrt(its stiffness multiplier); the same at any rate) */
        float d[3] = {base[0] - l[0], base[1] - l[1], base[2] - l[2]};
        for (int j = 0; j < 3; j++) {
            float wj = x->spring_w * sqrtf(x->axm[j] > 0.0f ? x->axm[j] : 0.0f), a = wj * wj * dt * dt;
            a = a > 0.9f ? 0.9f : a;
            float c = v_dot(d, x->ax + 3 * j) * a;
            for (int k = 0; k < 3; k++) l[k] += x->ax[3 * j + k] * c;
        }
    } else if (x->ax) {                                   /* stiffer / softer along the parent bone's axes */
        float d[3] = {base[0] - l[0], base[1] - l[1], base[2] - l[2]};
        for (int j = 0; j < 3; j++) {
            float kj = stf * x->axm[j];
            kj = kj > 0.95f ? 0.95f : kj < 0.0f ? 0.0f : kj;
            float pj = 1.0f - powf(1.0f - kj, 60.0f * dt), c;
            if (x->href > 0.0f) { pj = -60.0f * logf(1.0f - kj) * dt * dt / x->href; pj = pj > 0.9f ? 0.9f : pj; }
            c = v_dot(d, x->ax + 3 * j) * pj;
            for (int k = 0; k < 3; k++) l[k] += x->ax[3 * j + k] * c;
        }
    } else
        for (int k = 0; k < 3; k++) l[k] += (base[k] - l[k]) * pull;
    phys_collide(m, s, pal, l, lp, x, old, p);
    float pd[3] = {pk[0] - pp[0], pk[1] - pp[1], pk[2] - pp[2]}, sd[3] = {l[0] - lp[0], l[1] - lp[1], l[2] - lp[2]};
    float len = v_len(pd), sl = v_len(sd);
    if (s->limit > 0 && len > 1e-9f && sl > 1e-9f) {      /* LimitAngle: within that cone around the pose direction */
        float c = v_dot(pd, sd) / (len * sl), cl = cosf(s->limit * 3.14159265f / 180.0f);
        if (c < cl) {
            float u[3], w[3];
            for (int k = 0; k < 3; k++) u[k] = pd[k] / len;
            for (int k = 0; k < 3; k++) w[k] = sd[k] / sl - u[k] * c;          /* the part across the pose direction */
            float wl = v_len(w);
            if (wl > 1e-9f) {
                float sn = sinf(s->limit * 3.14159265f / 180.0f);
                for (int k = 0; k < 3; k++) sd[k] = (u[k] * cl + w[k] / wl * sn) * sl;
            }
        }
    }
    if (sl > 1e-9f) { sl = v_len(sd); for (int k = 0; k < 3; k++) l[k] = lp[k] + sd[k] / sl * len; }
    else for (int k = 0; k < 3; k++) l[k] = lp[k] + pd[k];
    if (x->segment) {                                     /* 'PHX1': the capsules again, after the swing limit (her
                                                             clips' own hair pose passed through her right forearm:
                                                             the limit pulled the pushed-out point back in), the bone
                                                             length kept */
        phys_collide(m, s, pal, l, lp, x, old, NULL);
        float dl[3] = {l[0] - lp[0], l[1] - lp[1], l[2] - lp[2]}, ll = v_len(dl);
        if (ll > 1e-9f && len > 1e-9f) for (int k = 0; k < 3; k++) l[k] = lp[k] + dl[k] / ll * len;
    }
}

/* 'XFM1': every palette matrix (RwMatrix rows: right, up, at, pos; 4 floats each) followed by p -> P + s (p - P)
   in the model's own space (the instance's frame: the kart body origin in a race, the select spot's on the select
   screen): rotation rows times s, position P + s (pos - P). Normals are normalized after skinning (gfx_gl.c). */
/* 'FLD1' (decode thread, after nmodel_scale_palette): each fold layer's strength 0..1 into palette entry 255 (16
   floats; the skinning shader adds a vertex's layer x its strength to its bind position / normal). Driver: the chest
   (game bone b) turned against the hips (bone a), R = B A^-1 (RwMatrix rows): twist about up = atan2(-R0.z, R0.x),
   forward bend = atan2(R1.z, R1.y), side lean = atan2(R1.x, R1.y), in degrees, less the rest pose; each term
   smoothstep(k . delta (abs: |k . delta|), lo, hi), the layer = the larger term, x (1 - the SHIFT bone's offset /
   stretch_full) when it has one (the butt physics pulls the buttock folds flat); stretch_full < 0: the layer is
   smoothstep(the SHIFT bone's offset / -stretch_full) alone (the seat seam's suit spanning the gap as she bounces). SNC_FOLDS=0: off; SNC_FOLDLOG=1:
   log the angles and strengths now and then. */
static const float* bust_extent(const NModel* m, const NModelPhys* b);
extern float g_skirt_push[5];
void nmodel_folds(int id, u32 atomic, float* pal) {
    NModel* m = nmodel_get(id);
    if (!m) return;
    if (m->npush) {                                           /* 'PSH1': the arm capsules posed into palette entry
                                                                 254: per capsule (A, radius), (B, scale) - the skinning
                                                                 rows' length is the draw scale (XFM) */
        float* q = pal + 254 * 16; float* qs = pal + 253 * 16;   /* (253: each capsule's spread, x scale) */
        for (int k = 0; k < 16; k++) q[k] = qs[k] = 0.0f;
        for (u32 c = 0; c < m->npush && c < 2; c++) {
            const NModelCap* cp = &m->push[c];
            const float* M = pal + 16 * cp->bone;
            float sc = sqrtf(M[0] * M[0] + M[1] * M[1] + M[2] * M[2]);
            for (int r = 0; r < 3; r++) {
                q[8 * c + r] = M[r] * cp->a[0] + M[4 + r] * cp->a[1] + M[8 + r] * cp->a[2] + M[12 + r];
                q[8 * c + 4 + r] = M[r] * cp->b[0] + M[4 + r] * cp->b[1] + M[8 + r] * cp->b[2] + M[12 + r];
            }
            q[8 * c + 3] = cp->r * sc; q[8 * c + 7] = sc;
            qs[c] = (float)cp->group * 0.001f * sc;           /* (the 'PSH1' capsule's group byte: its spread in mm) */
            qs[2 + c] = !cp->pad[0] && cp->pad[1] ? (float)cp->pad[1] * 0.01f : 1.0f;   /* (2026-11-30, a thigh capsule
                                                                 for the skirt push - pad[0] 0 = not an arm: pad[1] = its
                                                                 radius at b, % of the radius at a: a cone) */
            qs[4 + c] = 1.0f;                                 /* its strength (an arm's: always) */
            qs[6 + c] = 1.0f;                                 /* its radius x (a thigh cone: grows as the hip bends) */
            qs[12 + c] = !cp->pad[0] && cp->pad[1] ? 1.0f : 0.0f;   /* (a cone: open at a - nothing past its start) */
            if (!cp->pad[0] && cp->pad[1]) {                  /* (a thigh cone: only as that hip bends - her riding
                                                                 stance's 30-36 deg untouched; g_skirt_push = on, from,
                                                                 full (deg of the thigh against her pelvis);
                                                                 SNC_SKIRTPUSH=on,from,full) */
                static int ini; if (!ini) { ini = 1; const char* e = getenv("SNC_SKIRTPUSH"); if (e) sscanf(e, "%f,%f,%f,%f,%f", g_skirt_push, g_skirt_push + 1, g_skirt_push + 2, g_skirt_push + 3, g_skirt_push + 4); }
                float w_ = 0.0f, pi[9];
                if (g_skirt_push[0] > 0.5f && m3_inv(pal + 16 * 2, pi)) {
                    const float* T_ = M; float tr = 0.0f;
                    for (int r = 0; r < 3; r++) tr += T_[r] * pi[r] + T_[4 + r] * pi[3 + r] + T_[8 + r] * pi[6 + r];   /* (as the hip blend's Rw) */
                    float cs = (tr - 1.0f) * 0.5f; cs = cs > 1.0f ? 1.0f : cs < -1.0f ? -1.0f : cs;
                    float deg = acosf(cs) * 57.29578f, span = g_skirt_push[2] - g_skirt_push[1];
                    float u = span > 0.0f ? (deg - g_skirt_push[1]) / span : (deg >= g_skirt_push[1] ? 1.0f : 0.0f);
                    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
                    w_ = u * u * (3.0f - 2.0f * u);
                    static int lg = -1; if (lg < 0) lg = getenv("SNC_HIPLOG") != NULL;
                    if (lg && c == 0) { static u32 cnt; if (cnt++ % 30 == 0) fprintf(stderr, "skirt push: left thigh %.1f deg, strength %.2f%c", deg, w_, 10); }
                }
                qs[4 + c] = g_skirt_push[3] + (1.0f - g_skirt_push[3]) * w_;
                qs[6 + c] = 1.0f + (g_skirt_push[4] - 1.0f) * w_;
            }
        }
    }
    if (!m->nfch) return;
    static int off = -1, lg = -1; static u32 cnt;
    if (off < 0) { const char* e = getenv("SNC_FOLDS"); off = e && !atoi(e); lg = getenv("SNC_FOLDLOG") != NULL; }
    float w[64];                                          /* channels 0..15: palette entry 255, 16..31: 252,
                                                             32..47: 251, 48..63: 250 (R11) */
    for (int k = 0; k < 64; k++) w[k] = 0.0f;
    for (int k = 0; k < 16; k++) pal[255 * 16 + k] = pal[252 * 16 + k] = pal[251 * 16 + k] = pal[250 * 16 + k] = pal[249 * 16 + k] = pal[248 * 16 + k] = pal[247 * 16 + k] = pal[246 * 16 + k] = 0.0f;
    u32 nrip = 0;                                         /* (R11: the ripple table's slots used, entry 249) */
    if (off) return;
    const PhysState* st = NULL;
    for (u32 i = 0; i < PHYS_SLOTS; i++) if (g_phys[i].atomic == atomic && g_phys[i].init) st = &g_phys[i];
    if (st && g_bust_lift[0] > 0.5f && g_bust_lift[4] > 0.0f) {   /* (2026-11-30, the user: "It's not keeping the shape
                                                             enough on the top. The weight of the breast should move up
                                                             more") a rising breast squeezes the skin above it (its
                                                             weight fades from 1 to 0 under her collar) into a straight
                                                             ramp: that skin bunches up and bulges out instead. Palette
                                                             entry 246, 2 slots of 2 rows: (bone, rise in bind units,
                                                             gain, -), (the band's lower edge from .. to (bind y), -, -);
                                                             the shader pushes a point of the band out along its normal
                                                             by gain x rise x 4 w (1 - w) (w its weight on that bone) */
        u32 ns = 0;
        for (u32 i = 0; i < m->nphys && i < PHYS_MAX && ns < 2; i++) {
            const NModelPhys* b = &m->phys[i];
            if (b->parent != 12 || (b->flags & 6) != 6 || st->lift_up[i] <= 0.0f) continue;
            const float* ly = bust_extent(m, b);
            if (!ly || ly[0] <= ly[1]) continue;
            float* q = pal + 246 * 16 + 8 * ns++;
            q[0] = (float)b->pal; q[1] = st->lift_up[i]; q[2] = g_bust_lift[4];
            q[4] = ly[0] - 0.25f * (ly[0] - ly[1]); q[5] = ly[0] + 0.7f * (ly[0] - ly[1]);   /* (the band: from just inside its top to under her collar) */
            q[6] = ly[2]; q[7] = ly[3];   /* (its middle x, half width: the
                                                             fullness fades out towards her side - the side piping split) */
        }
    }
    if (m->nphys && m->phys) {                            /* (2026-11-30, the user: "Her buttocks should stay round and
                                                             good looking even in big bends") ROUND IN DEEP BENDS - the
                                                             shader (gfx_gl.c) turns the hip band's points about each
                                                             hip's rotation axis: here each palette entry's at.w (M[11])
                                                             tags her leg bones (1 left: game 3-6 and the physics bones
                                                             under them, 2 right: 7-10), and entry 245 holds per leg (a
                                                             point on the axis, fade-in), (axis, angle) */
        u32 pal0 = m->phys[0].pal;
        for (u32 e = 0; e < 245; e++) {
            u32 r = e;
            for (int g = 0; g < 16 && r >= pal0 && r < 245; g++) {
                u32 i = r - pal0;
                if (i >= m->nphys || m->phys[i].parent == r) { r = 2; break; }
                r = m->phys[i].parent;
            }
            pal[16 * e + 11] = (r >= 3 && r <= 6) ? 1.0f : (r >= 7 && r <= 10) ? 2.0f : 0.0f;
        }
        float* q = pal + 245 * 16;
        for (int k = 0; k < 16; k++) q[k] = 0.0f;
        for (int sd = 0; g_hip_blend[0] > 0.5f && sd < 2; sd++) {
            const float* P = pal + 16 * 2; const float* T = pal + 16 * (sd ? 7 : 3);
            float pi[9];
            if (!m3_inv(P, pi)) continue;
            float Rw[9], d[3];                                /* the thigh against the pelvis in model space: y = Rw x + d */
            for (int r = 0; r < 3; r++)
                for (int c = 0; c < 3; c++)
                    Rw[3 * r + c] = T[r] * pi[c] + T[4 + r] * pi[3 + c] + T[8 + r] * pi[6 + c];
            for (int r = 0; r < 3; r++) d[r] = T[12 + r] - (Rw[3 * r] * P[12] + Rw[3 * r + 1] * P[13] + Rw[3 * r + 2] * P[14]);
            float cs = (Rw[0] + Rw[4] + Rw[8] - 1.0f) * 0.5f;
            cs = cs > 1.0f ? 1.0f : cs < -1.0f ? -1.0f : cs;
            float th = acosf(cs), sn = sinf(th), deg = th * 57.29578f;
            if (th < 1e-3f || sn < 1e-4f) continue;
            float ax[3] = {(Rw[7] - Rw[5]) / (2 * sn), (Rw[2] - Rw[6]) / (2 * sn), (Rw[3] - Rw[1]) / (2 * sn)};
            float al = v_len(ax);
            if (al < 1e-6f) continue;
            for (int k = 0; k < 3; k++) ax[k] /= al;
            float dd = v_dot(d, ax), dp[3] = {d[0] - dd * ax[0], d[1] - dd * ax[1], d[2] - dd * ax[2]};
            float ct = cosf(th * 0.5f) / sinf(th * 0.5f), cx[3] = {ax[1] * dp[2] - ax[2] * dp[1], ax[2] * dp[0] - ax[0] * dp[2], ax[0] * dp[1] - ax[1] * dp[0]};
            float span = g_hip_blend[2] - g_hip_blend[1], u = span > 0.0f ? (deg - g_hip_blend[1]) / span : (deg >= g_hip_blend[1] ? 1.0f : 0.0f);
            u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
            float* o = q + 8 * sd;
            for (int k = 0; k < 3; k++) { o[k] = 0.5f * (dp[k] + ct * cx[k]); o[4 + k] = ax[k]; }
            o[3] = u * u * (3.0f - 2.0f * u); o[7] = th;
            static int lg = -1; if (lg < 0) lg = getenv("SNC_HIPLOG") != NULL;
            if (lg && sd == 0) { static u32 cnt; if (cnt++ % 30 == 0) fprintf(stderr, "hip blend: left turn %.1f deg, fade %.2f%c", deg, o[3], 10); }
        }
    }
    float ang[3] = {0, 0, 0};
    for (u32 c = 0; c < m->nfch && c < 64; c++) {
        const NModelFoldCh* ch = &m->fch[c];
        if (ch->stretch == 251) {                             /* (round 3 #38) the skirt's flare (nmodel_physics,
                                                                 degrees): smoothstep from term 0's lo to hi */
            float span = ch->term[0].hi - ch->term[0].lo, v = st ? st->flare : 0.0f;
            float s_ = span > 0.0f ? (v - ch->term[0].lo) / span : 0.0f;
            s_ = s_ < 0 ? 0 : s_ > 1 ? 1 : s_;
            w[c] = s_ * s_ * (3 - 2 * s_) * (m->flute_gain > 0.0f ? m->flute_gain : 1.0f);
            continue;
        }
        if (ch->stretch == 246) {                             /* (R15) her blink: the physics' timer (0..1) */
            w[c] = st ? (st->blink_w > st->squint ? st->blink_w : st->squint) : 0.0f;   /* (R16: or her squint) */
            continue;
        }
        if (ch->stretch == 247) {                             /* (R15, the user: "Shouldn't her crotch area get squished
                                                                 and folded slightly when her legs open and close?")
                                                                 the crotch's squeeze / stretch - no layer of its own:
                                                                 her legs' opening (both thighs' spread, as driver 250:
                                                                 bone a the pelvis, b the left thigh, b + 4 the right)
                                                                 -> closing (term 0: from lo down to hi deg) and
                                                                 opening (term 1: lo up to hi); its table in palette
                                                                 entry 247 for the shader: (closing, opening, centre
                                                                 x, y), (centre z, fold size, fold k, squeeze share),
                                                                 (reach x, y, z, widen share), (0, 0, 0, 1). Centre =
                                                                 rest, reach = term 0's k, (size, k, squeeze) = term 1's
                                                                 k, widen = stretch_full */
            const float* A = pal + 16 * ch->a;
            float S = 0.0f;
            for (int sd = 0; sd < 2; sd++) {
                const float* B = pal + 16 * (ch->b + 4 * sd);
                float dn[3] = {-B[4], -B[5], -B[6]}, rt[3] = {A[0], A[1], A[2]};
                float ld = v_len(dn), lr = v_len(rt);
                if (ld > 1e-9f && lr > 1e-9f) {
                    float c_ = v_dot(dn, rt) / (ld * lr);
                    c_ = c_ < -1.0f ? -1.0f : c_ > 1.0f ? 1.0f : c_;
                    S += asinf(c_) * 57.29578f * (sd ? -1.0f : 1.0f);
                }
            }
            float sc = ch->term[0].lo - ch->term[0].hi, so = ch->term[1].hi - ch->term[1].lo;
            float a_ = sc > 0.0f ? (ch->term[0].lo - S) / sc : 0.0f, b_ = so > 0.0f ? (S - ch->term[1].lo) / so : 0.0f;
            a_ = a_ < 0 ? 0 : a_ > 1 ? 1 : a_; b_ = b_ < 0 ? 0 : b_ > 1 ? 1 : b_;
            float* q = pal + 247 * 16;
            q[0] = a_ * a_ * (3 - 2 * a_); q[1] = b_ * b_ * (3 - 2 * b_); q[2] = ch->rest[0]; q[3] = ch->rest[1];
            q[4] = ch->rest[2]; q[5] = ch->term[1].k[0]; q[6] = ch->term[1].k[1]; q[7] = ch->term[1].k[2];
            q[8] = ch->term[0].k[0]; q[9] = ch->term[0].k[1]; q[10] = ch->term[0].k[2]; q[11] = ch->stretch_full;
            q[15] = 1.0f;
            w[c] = 0.0f;
            continue;
        }
        if (ch->stretch == 249) {                             /* (R11) a SHIFT bone's ripple (bone a): no layer of
                                                                 its own - its table in palette entry 249 (2 slots of
                                                                 2 rows: bone, strength x term 0's hi x the F1 gain,
                                                                 phase, k = term 0's lo; crest = rest, reach = term 1's
                                                                 lo), the shader makes the wave on every point with
                                                                 weight on that bone */
            u32 i = st && m->nphys && ch->a >= m->phys[0].pal ? (u32)(ch->a - m->phys[0].pal) : PHYS_MAX;
            w[c] = 0.0f;
            if (i < m->nphys && i < PHYS_MAX && nrip < 4) {   /* (R13: 4 slots - entries 249, 248) */
                float* q = nrip < 2 ? pal + 249 * 16 + 8 * nrip : pal + 248 * 16 + 8 * (nrip - 2);
                nrip++;
                q[0] = (float)ch->a;
                q[1] = st->rip_env[i] * ch->term[0].hi * (m->ripple_gain > 0.0f ? m->ripple_gain : 1.0f)
                       * (st->rip_dir[i] < 0.0f ? -1.0f : 1.0f);   /* (R12: the sign = the way it runs) */
                q[2] = st->rip_ph[i]; q[3] = ch->term[0].lo;
                q[4] = ch->rest[0]; q[5] = ch->rest[1]; q[6] = ch->rest[2]; q[7] = ch->term[1].lo;
            }
            continue;
        }
        if (ch->stretch == 250) {                             /* (R10 2026-11-27) a leg's spread: bone b's (the
                                                                 thigh's) down axis against bone a's (the pelvis')
                                                                 right, degrees outwards (x rest[0] = the side: +1
                                                                 her left, -1 her right); smoothstep from term 0's lo
                                                                 to hi. Bending the leg hardly moves it (unlike the
                                                                 'angle' driver's side lean) */
            const float *A = pal + 16 * ch->a, *B = pal + 16 * ch->b;
            float dn[3] = {-B[4], -B[5], -B[6]}, rt[3] = {A[0], A[1], A[2]};
            float ld = v_len(dn), lr = v_len(rt), v = 0.0f;
            if (ld > 1e-9f && lr > 1e-9f) {
                float c_ = v_dot(dn, rt) / (ld * lr);
                c_ = c_ < -1.0f ? -1.0f : c_ > 1.0f ? 1.0f : c_;
                v = asinf(c_) * 57.29578f * ch->rest[0];
            }
            float span = ch->term[0].hi - ch->term[0].lo, s_ = span > 0.0f ? (v - ch->term[0].lo) / span : 0.0f;
            s_ = s_ < 0 ? 0 : s_ > 1 ? 1 : s_;
            w[c] = s_ * s_ * (3 - 2 * s_);
            continue;
        }
        if (ch->stretch == 253) {                             /* breathing (custom character, 2026-11-26): 0..1 with her breath's
                                                                 phase (nmodel_physics: slower at rest, faster after
                                                                 speed; rest[0] / rest[1] = breaths a second) */
            w[c] = st ? (0.5f - 0.5f * cosf(st->breath)) * (0.6f + 0.4f * st->exert) : 0.0f;   /* (R16: deeper as
                                                                 she exerts herself - 0.6 at rest, 1 racing) */
            continue;
        }
        if (ch->stretch == 255) {                             /* the arm driver: how close her upper arm (the 'PSH1'
                                                                 capsule b, posed in entry 254 above) comes to the
                                                                 point rest[] on bone a: smoothstep from term 0's hi
                                                                 (far: 0) to its lo (near: 1), x the draw scale */
            w[c] = 0.0f;
            for (u32 cc = 0; cc < m->npush && cc < 2; cc++) {  /* (b 255: either arm, the point mirrored for the
                                                                 capsule on the other side; the larger) */
                if (ch->b != 255 && ch->b != cc) continue;
                const float* M = pal + 16 * ch->a; const float* q = pal + 254 * 16 + 8 * cc;
                float rp[3] = {ch->rest[0], ch->rest[1], ch->rest[2]};
                if ((m->push[cc].a[0] > 0.0f) != (rp[0] > 0.0f)) rp[0] = -rp[0];
                float r[3], ab[3], d[3], sc = q[7];
                for (int k = 0; k < 3; k++) {
                    r[k] = M[k] * rp[0] + M[4 + k] * rp[1] + M[8 + k] * rp[2] + M[12 + k];
                    ab[k] = q[4 + k] - q[k];
                }
                float t = ((r[0] - q[0]) * ab[0] + (r[1] - q[1]) * ab[1] + (r[2] - q[2]) * ab[2]) / fmaxf(v_dot(ab, ab), 1e-12f);
                t = t < 0 ? 0 : t > 1 ? 1 : t;
                for (int k = 0; k < 3; k++) d[k] = r[k] - (q[k] + t * ab[k]);
                float span = (ch->term[0].hi - ch->term[0].lo) * sc;
                float s = span > 0 ? (ch->term[0].hi * sc - v_len(d)) / span : 0.0f;
                s = s < 0 ? 0 : s > 1 ? 1 : s;
                s = s * s * (3 - 2 * s);
                if (s > w[c]) w[c] = s;
            }
            continue;
        }
        if (ch->stretch == 254) {                             /* the bounce's direction (custom character, 2026-11-26: her top
                                                                 tightens as her bust rises, creases as it drops):
                                                                 SHIFT bones a and b (0 none: a alone), their offsets'
                                                                 part along rest[] (the parent bone's axes; x mirrored
                                                                 for the bone on the -x side), mean; smoothstep from
                                                                 term 0's lo to hi (bind units, may be negative) */
            w[c] = 0.0f;
            if (!st || !m->nphys) continue;
            float sum = 0.0f; int cnt = 0;
            u8 bs[2] = {ch->a, ch->b};
            for (int q = 0; q < 2; q++) {
                u32 i = bs[q] >= m->phys[0].pal ? (u32)(bs[q] - m->phys[0].pal) : PHYS_MAX;
                if (i >= m->nphys || i >= PHYS_MAX) continue;
                const float* L = pal + 16 * m->phys[i].parent;
                float dir[3] = {ch->rest[0] * (m->phys[i].jpos[0] < 0.0f ? -1.0f : 1.0f), ch->rest[1], ch->rest[2]}, v = 0.0f;
                for (int j = 0; j < 3; j++) {
                    float ll = v_len(L + 4 * j);
                    if (ll > 1e-9f) v += dir[j] * v_dot(st->shift_cur[i], L + 4 * j) / ll;
                }
                sum += v; cnt++;
            }
            if (!cnt) continue;
            float span = ch->term[0].hi - ch->term[0].lo, s = span != 0.0f ? (sum / cnt - ch->term[0].lo) / span : 0.0f;
            s = s < 0 ? 0 : s > 1 ? 1 : s;
            w[c] = s * s * (3 - 2 * s);
            continue;
        }
        const float *A = pal + 16 * ch->a, *B = pal + 16 * ch->b;
        float ai[9];                                         /* m3_inv: of the column form (rows right, up, at as
                                                                 columns) = the transpose of A^-1 */
        if (!m3_inv(A, ai)) continue;
        float r[6];                                           /* rows 0, 1 of B A^-1 */
        for (int row = 0; row < 2; row++)
            for (int col = 0; col < 3; col++)
                r[3 * row + col] = B[4 * row] * ai[3 * col] + B[4 * row + 1] * ai[3 * col + 1] + B[4 * row + 2] * ai[3 * col + 2];
        const float deg = 57.29578f;
        ang[0] = atan2f(-r[2], r[0]) * deg; ang[1] = atan2f(r[5], r[4]) * deg; ang[2] = atan2f(r[3], r[4]) * deg;
        float d[3] = {ang[0] - ch->rest[0], ang[1] - ch->rest[1], ang[2] - ch->rest[2]}, best = 0.0f;
        for (u32 t = 0; t < ch->nterms && t < 2; t++) {
            float v = ch->term[t].k[0] * d[0] + ch->term[t].k[1] * d[1] + ch->term[t].k[2] * d[2];
            if (ch->term[t].abs) v = fabsf(v);
            float span = ch->term[t].hi - ch->term[t].lo, s = span > 0 ? (v - ch->term[t].lo) / span : 0.0f;
            s = s < 0 ? 0 : s > 1 ? 1 : s;
            s = s * s * (3 - 2 * s);
            if (s > best) best = s;
        }
        if (ch->stretch && ch->stretch_full > 0 && st && m->nphys) {
            u32 i = ch->stretch - m->phys[0].pal;
            if (i < m->nphys && i < PHYS_MAX) {
                float l = v_len(st->shift_cur[i]) / ch->stretch_full;
                best *= l >= 1.0f ? 0.0f : 1.0f - l;
            }
        }
        if (ch->stretch && ch->stretch_full < 0) {           /* driven by the bounce alone (the seat seam's suit
                                                                 spanning the gap): smoothstep(offset / -stretch_full);
                                                                 bone b a second SHIFT bone (0 none): offset = the
                                                                 two's mean + their difference (uneven pulls more) */
            best = 0.0f;
            u32 i = st && m->nphys ? (u32)(ch->stretch - m->phys[0].pal) : PHYS_MAX;
            if (i < m->nphys && i < PHYS_MAX) {
                float l = v_len(st->shift_cur[i]);
                u32 j = ch->b ? (u32)(ch->b - m->phys[0].pal) : PHYS_MAX;
                if (ch->b >= m->phys[0].pal && j < m->nphys && j < PHYS_MAX) {
                    const float *p = st->shift_cur[i], *q = st->shift_cur[j];
                    float dd[3] = {p[0] - q[0], p[1] - q[1], p[2] - q[2]};
                    l = 0.5f * (l + v_len(st->shift_cur[j])) + v_len(dd);
                }
                l /= -ch->stretch_full;
                l = l > 1.0f ? 1.0f : l;
                best = l * l * (3 - 2 * l);
            }
        }
        w[c] = best;
    }
    {   static int ce = -1; static float cg;                /* SNC_CREASE=<x> (tests): the crease's starting depth */
        if (ce < 0) { const char* e = getenv("SNC_CREASE"); ce = e != NULL; cg = e ? (float)atof(e) : 1.0f; }
        if (ce && m->crease_gain == 0.0f) m->crease_gain = cg > 1e-4f ? cg : 1e-4f;
    }
    if (m->crease_gain > 0.0f && m->crease_gain != 1.0f)   /* (round 3 #54: the crease's depth, F1 slider) */
        for (u32 c = 0; c < m->nfch && c < 64; c++)
            if (m->fch[c].stretch == 0 && m->fch[c].a == 2 && (m->fch[c].b == 3 || m->fch[c].b == 7)) w[c] *= m->crease_gain;
    if (m->exp_n && m->exp_ch >= 0 && m->exp_ch < 64) {   /* (R18) her face: the blink + the active poses composited
                                                             into the fold buffer (only when something changed) */
        float b = w[m->exp_ch];
        w[m->exp_ch] = 1.0f;
        if (!st || st->frame != m->exp_frame) {
            float dt_ = st && st->frame_dt > 0.0f ? st->frame_dt : 1.0f / 60.0f;
            if (st) m->exp_frame = st->frame;
            for (u32 e = 0; e < m->exp_n; e++) m->exp_tgt[e] = 0.0f;
            int pe = g_face_eye, pm = g_face_mouth;
            if (pe < 0 && pm < 0 && (g_tanim || g_rs_w > 0.0f) && (g_ta_face[0] >= 0 || g_ta_face[1] >= 0)) {   /* (a test clip's own
                                                             expression, e.g. her spin-out's: over the auto reactions) */
                pe = g_ta_face[0]; pm = g_ta_face[1];
            } else if (pe < 0 && pm < 0 && g_face_auto && st && st->face_ev >= 0 && st->face_ev < 4) {
                pe = g_face_react[st->face_ev][0]; pm = g_face_react[st->face_ev][1];
            }
            if (pe >= 0 && (u32)pe < m->exp_n) m->exp_tgt[pe] = 1.0f;
            if (pm >= 0 && (u32)pm < m->exp_n) m->exp_tgt[pm] = 1.0f;
            float a = 1.0f - expf(-dt_ / 0.08f);
            for (u32 e = 0; e < m->exp_n; e++) m->exp_w[e] += (m->exp_tgt[e] - m->exp_w[e]) * a;
        }
        float ch = fabsf(b - m->exp_applied[0]) + fabsf(g_face_strength - m->exp_applied[1]);
        for (u32 e = 0; e < m->exp_n; e++) ch += fabsf(m->exp_w[e] - m->exp_prev[e]);
        if (ch > 1e-4f) {
            static float* acc_ = NULL; static u32 accn = 0;
            if (accn < m->exp_nv) { free(acc_); acc_ = (float*)malloc((size_t)m->exp_nv * 6 * 4); accn = m->exp_nv; }
            for (u32 i = 0; i < m->exp_nv * 6; i++) acc_[i] = b * m->exp_base[i];
            for (u32 e = 0; e < m->exp_n; e++) {
                float we = m->exp_w[e] * g_face_strength;
                if (we < 1e-3f) continue;
                for (u32 k = m->exp_off[e]; k < m->exp_off[e + 1]; k++) {
                    const struct NModelExpEnt* x = &m->exp_ent[k]; float* o = acc_ + 6 * x->loc;
                    for (int q = 0; q < 3; q++) { o[q] += we * x->d[q]; o[3 + q] += we * x->n[q] * g_face_nrm; }
                }
            }
            for (u32 i = 0; i < m->exp_nv; i++) {
                u32 v = m->exp_vert[i]; if (v >= m->nv) continue;
                float* o = m->fold + 8 * (size_t)v;
                memcpy(o, acc_ + 6 * i, 12); memcpy(o + 4, acc_ + 6 * i + 3, 12);
                if (m->fold_hi <= m->fold_lo) { m->fold_lo = v; m->fold_hi = v + 1; }
                else { if (v < m->fold_lo) m->fold_lo = v; if (v + 1 > m->fold_hi) m->fold_hi = v + 1; }
            }
            m->exp_applied[0] = b; m->exp_applied[1] = g_face_strength;
            memcpy(m->exp_prev, m->exp_w, m->exp_n * 4);
        }
    }
    for (int k = 0; k < 16; k++) { pal[255 * 16 + k] = w[k]; pal[252 * 16 + k] = w[16 + k]; pal[251 * 16 + k] = w[32 + k]; pal[250 * 16 + k] = w[48 + k]; }
    if (lg && (cnt++ % 120) == 0) {
        fprintf(stderr, "folds: twist %.1f bend %.1f side %.1f |", ang[0], ang[1], ang[2]);
        for (u32 c = 0; c < m->nfch && c < 64; c++) fprintf(stderr, " %.2f", w[c]);
        if (nrip) fprintf(stderr, " | ripple %.5f %.5f", pal[249 * 16 + 1], pal[249 * 16 + 9]);
        if (m->exp_n) { float sw = 0; for (u32 e = 0; e < m->exp_n; e++) sw += m->exp_w[e];
                        fprintf(stderr, " | face eye %d mouth %d weights %.2f event %s", g_face_eye, g_face_mouth, sw, *nmodel_face_event() ? nmodel_face_event() : "-"); }
        fprintf(stderr, "\n");
    }
}

/* the F1 tool's test motion (see test_state below) */
int g_phys_test;                                         /* 0 off, 1..10: the board's test motion (her physics) */
bool g_phys_freeze, g_phys_nowind;
bool g_phys_fixed = true;
int g_face_eye = -1, g_face_mouth = -1, g_face_auto = 1;   /* (R18) her expressions: manual poses (-1 none), auto */
float g_face_strength = 1.0f;
int g_face_react[4][2] = {{33, 133}, {54, 151}, {47, 160}, {70, 144}};   /* hit: squeezed shut, gritted; air: wide eyes,
                                                             brows up, small 'o'; landing: happy closed eyes, open smile;
                                                             boost: determined brows, slight smile (contact sheets
                                                             dev test pictures poses_*.png) */
int g_face_ev_now = -1;
int nmodel_face_poses(void) { for (u32 mi = 0; mi < g_nmodels; mi++) if (g_models[mi].exp_n) return (int)g_models[mi].exp_n; return 0; }
const char* nmodel_face_event(void) { static const char* N[] = {"hit (wince)", "in the air", "landing (happy)", "boost"};
                                       return g_face_ev_now >= 0 && g_face_ev_now < 4 ? N[g_face_ev_now] : ""; }                                /* (R10: the fixed 1/720 s physics step; F1 / tests) */                       /* (F1: the board's own motion / every air effect left out) */
float g_phys_test_gain = 1.0f;                           /* (F1: the test motion's strength) */
static float g_test_R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, g_test_h;   /* its height / tilt: her and her board drawn so */

void nmodel_scale_palette(int id, float* pal, const float* ltm, float clear, u32 atomic) {
    NModel* m = nmodel_get(id);
    if (!m) return;
    float s = m->scale == 0.0f ? 1.0f : m->scale, lift[3] = {0, 0, 0};
    if (g_tanim && g_ta_state > 0 && !m->phx && g_ta_dir && !strcmp(m->pack, g_ta_dir))   /* (test animation: her board held
                                                              at rest - its bone at the deck's pivot, untilted) */
        for (u32 b = 0; b < 48; b++) {                       /* (MTA3 clips move it: g_ta_board, else at rest) */
            float* M = pal + 16 * b; const float* q = g_ta_board;
            M[0] = q[0]; M[1] = q[1]; M[2] = q[2]; M[4] = q[3]; M[5] = q[4]; M[6] = q[5]; M[8] = q[6]; M[9] = q[7]; M[10] = q[8];
            M[12] = q[9]; M[13] = q[10]; M[14] = q[11];
        }
    else if (g_rs_w > 0.0f && !m->phx && g_ta_dir && !strcmp(m->pack, g_ta_dir))   /* (her spin-out in races: her board
                                                              moves as in the clip, faded in / out with it) */
        for (u32 b = 0; b < 48; b++) ta_blend12(pal + 16 * b, g_ta_board, g_rs_w);
    if (g_phys_test > 0 && m->scale != 0.0f)                 /* (the F1 tool's test motion, drawn: her pack's models -
                                                              rider and board - lifted / tilted about the kart's origin) */
        for (u32 b = 0; b < 256; b++) {
            float* M = pal + 16 * b, v[3];
            for (int col = 0; col < 3; col++) { m3_mul_v(g_test_R, M + 4 * col, v); memcpy(M + 4 * col, v, sizeof v); }
            m3_mul_v(g_test_R, M + 12, v);
            M[12] = v[0]; M[13] = v[1] + g_test_h * 1.778f; M[14] = v[2];
        }
    /* each instance's last lift: it follows the clearance up at once, and down at most LIFT_DROP a frame (also when
       the wheels leave the ground: no clearance then) - no frame-to-frame jumps */
    enum { LIFTS = 16 };
    static struct { u32 atomic, used; float lift; } last[LIFTS];
    static u32 clock;
    const float LIFT_DROP = 0.04f;
    /* 'XFM2' (custom character, 2026-11-23: "the hoverboard clips into the ground ... only when jumping"): on landing Donkey's
       soft springs sink the kart body to the ground or below; the model is lifted along the world's up by what
       its origin lacks of min_clear above the ground under its kart (wheels in contact; skin.c), physics untouched.
       World up in the model's space: (right.y, up.y, at.y) over the rows' squared lengths (RwMatrix rows). */
    if (m->min_clear > 0.0f && ltm && atomic) {
        u32 i = LIFTS;
        for (u32 j = 0; j < LIFTS; j++) if (last[j].atomic == atomic) i = j;
        if (i == LIFTS) {
            i = 0;
            for (u32 j = 1; j < LIFTS; j++) if (last[j].used < last[i].used) i = j;
            last[i].atomic = atomic; last[i].lift = 0.0f;
        }
        last[i].used = ++clock;
        float need = clear > -1e29f ? m->min_clear - clear : 0.0f;
        if (need < 0.0f) need = 0.0f;
        if (need > 3.0f) need = 3.0f;
        if (need < last[i].lift - LIFT_DROP) need = last[i].lift - LIFT_DROP;
        last[i].lift = need;
        if (need > 0.0f)
            for (u32 r = 0; r < 3; r++) {
                float l2 = ltm[4 * r] * ltm[4 * r] + ltm[4 * r + 1] * ltm[4 * r + 1] + ltm[4 * r + 2] * ltm[4 * r + 2];
                lift[r] = l2 > 1e-8f ? need * ltm[4 * r + 1] / l2 : 0.0f;
            }
        static int lg = -1;
        if (lg < 0) lg = getenv("SNC_LIFTLOG") != NULL;
        if (lg) fprintf(stderr, "lift: atomic %08X clear %.3f lift %.3f\n", atomic, clear, need);
    }
    if (s == 1.0f && lift[0] == 0.0f && lift[1] == 0.0f && lift[2] == 0.0f) return;
    for (u32 b = 0; b < 256; b++) {
        float* M = pal + 16 * b;
        for (u32 r = 0; r < 3; r++) for (u32 k = 0; k < 3; k++) M[4 * r + k] *= s;
        for (u32 k = 0; k < 3; k++) M[12 + k] = m->pivot[k] + s * (M[12 + k] - m->pivot[k]) + lift[k];
    }
}

/* 'BDY1' (custom character, 2026-11-26, "her body absorbs landings and leans into turns"): before the physics, her game bones'
   palette entries changed by four springs driven by the kart's own movement (model space: y up, x her left, z
   forwards): a CROUCH (the body lowered, the legs bent by two-bone IK - the feet stay where her clip puts them) from
   its upward acceleration (landings), a SIDE LEAN into its sideways acceleration (turns), a FORWARD LEAN from its
   braking, a HEAD TURN into its yaw rate. Floats: [0..23] hip, knee, ankle (left), hip, knee, ankle (right), spine,
   neck bind positions; [24..27] crouch gain (units per unit/s^2), max, Hz, damping ratio; [28..32] side gain, forward
   gain (deg per unit/s^2), max deg, Hz, damping; [33..35] head gain (deg per deg/s), max deg, Hz; [36] crouch dead
   zone, [37] lean dead zone (units/s^2), [38] head dead zone (deg/s); [40..74] the 35 game bones' parents (-1
   none). */
enum { BD_N = 35 };
static bool bd_under(const float* B, int b, int top) {
    for (int g = b, k = 0; g >= 0 && k < 40; g = (int)B[40 + g], k++) if (g == top) return true;
    return false;
}
static void bd_xform(float* M, const float* R, const float* P, const float* t) {   /* M -> R (M - P) + P + t */
    float v[3];
    for (int col = 0; col < 3; col++) { m3_mul_v(R, M + 4 * col, v); memcpy(M + 4 * col, v, sizeof v); }
    float d[3] = {M[12] - P[0], M[13] - P[1], M[14] - P[2]};
    m3_mul_v(R, d, v);
    for (int k = 0; k < 3; k++) M[12 + k] = P[k] + v[k] + t[k];
}
static void bd_spring(float* x, float target, float hz, float zeta, float dt) {
    float w = 6.2831853f * (hz > 0.05f ? hz : 0.05f);
    int n = (int)ceilf(dt * 240.0f); n = n < 1 ? 1 : n > 64 ? 64 : n;
    float h = dt / (float)n;
    for (int k = 0; k < n; k++) { x[1] += (w * w * (target - x[0]) - 2.0f * zeta * w * x[1]) * h; x[0] += x[1] * h; }
}
static void bd_rot(int axis, float deg, float* R) {
    float a = deg * 0.01745329f, c = cosf(a), s = sinf(a);
    for (int k = 0; k < 9; k++) R[k] = (k % 4 == 0) ? 1.0f : 0.0f;
    if (axis == 0) { R[4] = c; R[5] = -s; R[7] = s; R[8] = c; }
    else if (axis == 1) { R[0] = c; R[2] = s; R[6] = -s; R[8] = c; }
    else { R[0] = c; R[1] = -s; R[3] = s; R[4] = c; }
}
static float s_look_deg;                                  /* (round 3 #32: set before body_layer, nmodel_physics) */
static void body_layer(const NModel* m, PhysState* st, float* pal, const float* acc_frame, float yaw_rate, float sdt,
                       bool reset) {
    const float* B = m->body;
    if (reset) memset(st->bd, 0, sizeof st->bd);
    else if (sdt > 0.0f) {
        float fdt = sdt, a[3];
        for (int k = 0; k < 3; k++) a[k] = -acc_frame[k] / (fdt * fdt);    /* the body's acceleration (units/s^2) */
        float au = a[1] - B[36], ax = fabsf(a[0]) > B[37] ? a[0] - copysignf(B[37], a[0]) : 0.0f;   /* (dead zones:
                                                                     the kart's everyday jitter moves nothing) */
        float az = fabsf(a[2]) > B[37] ? a[2] - copysignf(B[37], a[2]) : 0.0f;
        float yr = fabsf(yaw_rate) > B[38] ? yaw_rate - copysignf(B[38], yaw_rate) : 0.0f;
        float ct = B[24] * (au > 0.0f ? au : 0.0f); ct = ct > B[25] ? B[25] : ct;
        float lim = B[30];
        float sd = B[28] * ax; sd = sd > lim ? lim : sd < -lim ? -lim : sd;
        float fw = -B[29] * az; fw = fw > lim ? lim : fw < -lim ? -lim : fw;
        float hd = B[33] * yr + B[39] * s_look_deg;       /* (+ round 3 #32: towards a racer close by) */
        hd = hd > B[34] ? B[34] : hd < -B[34] ? -B[34] : hd;
        bd_spring(st->bd + 0, ct, B[26], B[27], sdt);
        bd_spring(st->bd + 2, sd, B[31], B[32], sdt);
        bd_spring(st->bd + 4, fw, B[31], B[32], sdt);
        bd_spring(st->bd + 6, hd, B[35], 0.9f, sdt);
    }
    float crouch = st->bd[0] < 0.0f ? 0.0f : st->bd[0];
    float dv[3] = {0.0f, -crouch, 0.0f}, I3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, zero[3] = {0, 0, 0};
    if (crouch > 1e-5f) {
        for (int side = 0; side < 2; side++) {                 /* the legs: two-bone IK, the ankle kept */
            int hb = side ? 7 : 3, kb = side ? 8 : 4, ab = side ? 9 : 5;
            float H[3], K[3], A[3], H2[3];
            m_apply(pal + 16 * hb, B + 9 * side, H); m_apply(pal + 16 * kb, B + 9 * side + 3, K); m_apply(pal + 16 * ab, B + 9 * side + 6, A);
            for (int k = 0; k < 3; k++) H2[k] = H[k] + dv[k];
            float hk[3] = {K[0] - H[0], K[1] - H[1], K[2] - H[2]}, ka[3] = {A[0] - K[0], A[1] - K[1], A[2] - K[2]};
            float l1 = v_len(hk), l2 = v_len(ka), ha[3] = {A[0] - H2[0], A[1] - H2[1], A[2] - H2[2]}, D = v_len(ha);
            if (l1 < 1e-6f || l2 < 1e-6f || D < 1e-6f) continue;
            if (D > l1 + l2 - 1e-4f) D = l1 + l2 - 1e-4f;
            float nrm[3] = {hk[1] * ka[2] - hk[2] * ka[1], hk[2] * ka[0] - hk[0] * ka[2], hk[0] * ka[1] - hk[1] * ka[0]}, nl = v_len(nrm);
            if (nl < 1e-6f) { nrm[0] = 1; nrm[1] = nrm[2] = 0; nl = 1; }
            for (int k = 0; k < 3; k++) nrm[k] /= nl;
            float u[3] = {ha[0] / v_len(ha), ha[1] / v_len(ha), ha[2] / v_len(ha)};
            float w[3] = {nrm[1] * u[2] - nrm[2] * u[1], nrm[2] * u[0] - nrm[0] * u[2], nrm[0] * u[1] - nrm[1] * u[0]};
            if (v_dot(w, hk) < 0.0f) for (int k = 0; k < 3; k++) w[k] = -w[k];   /* (the knee's side) */
            float ca = (l1 * l1 + D * D - l2 * l2) / (2.0f * l1 * D); ca = ca > 1 ? 1 : ca < -1 ? -1 : ca;
            float sa = sqrtf(1.0f - ca * ca), K2[3];
            for (int k = 0; k < 3; k++) K2[k] = H2[k] + l1 * (ca * u[k] + sa * w[k]);
            float R1[9], R2[9], hk2[3] = {K2[0] - H2[0], K2[1] - H2[1], K2[2] - H2[2]}, ka2[3] = {A[0] - K2[0], A[1] - K2[1], A[2] - K2[2]};
            rot_between(hk, hk2, R1); rot_between(ka, ka2, R2);
            float t1[3] = {H2[0] - H[0], H2[1] - H[1], H2[2] - H[2]}, t2[3] = {K2[0] - K[0], K2[1] - K[1], K2[2] - K[2]};
            bd_xform(pal + 16 * hb, R1, H, t1);
            bd_xform(pal + 16 * kb, R2, K, t2);
        }
        for (int b = 0; b < BD_N; b++)                        /* the rest of her body lowered (not the legs) */
            if (b != 0 && b != 1 && !(b >= 3 && b <= 10) && !bd_under(B, b, 3) && !bd_under(B, b, 7))
                bd_xform(pal + 16 * b, I3, zero, dv);
    }
    float sdeg = st->bd[2], fdeg = st->bd[4], hdeg = st->bd[6];
    if (fabsf(sdeg) > 1e-3f || fabsf(fdeg) > 1e-3f) {          /* the leans: her spine and all above it */
        float Rz[9], Rx[9], R[9], S[3];
        bd_rot(2, -sdeg, Rz); bd_rot(0, fdeg, Rx);
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
            R[3 * r + c] = Rz[3 * r] * Rx[c] + Rz[3 * r + 1] * Rx[3 + c] + Rz[3 * r + 2] * Rx[6 + c];
        m_apply(pal + 16 * 11, B + 18, S);
        for (int b = 0; b < BD_N; b++) if (bd_under(B, b, 11)) bd_xform(pal + 16 * b, R, S, zero);
    }
    if (fabsf(hdeg) > 1e-3f) {                                 /* the head turn: her neck and all above it */
        float R[9], P[3];
        bd_rot(1, hdeg, R);
        m_apply(pal + 16 * 13, B + 21, P);
        for (int b = 0; b < BD_N; b++) if (bd_under(B, b, 13)) bd_xform(pal + 16 * b, R, P, zero);
    }
}

/* ---- the F1 tool's test motions and body parts (tool_phys.c / tool_photo.c; 2026-11-26, the user: "If it's going to
   be tuned ingame, then we need good tools for camera, test animations for sway, bounces, vibrations etc" ... "lock
   onto body parts so it follows") ---- */
static float test_smooth(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }
/* as a dev tool test_state: (km/h, height m, heading, roll, pitch in degrees) at t; periodic */
static void test_state(int id, float t, float* o) {
    /* (2026-11-27, the user: "Could there be maybe animations for only her without the board doing different movements
       at different strengths to show off the physics so I can remove factors?" - 12..15: plain body moves, no speed:
       up-down 1.5 Hz 6 cm, side to side 1.2 Hz 8 cm, forwards-back 1.2 Hz 8 cm, a twist 1 Hz 20 deg; o[5] / o[6] =
       the side / forwards offset in metres) */
    static const float per[16] = {0, 2, 3, 2, 2, 4, 6, 3, 2, 2, 2, 2, 2.0f / 3.0f, 1.0f / 1.2f, 1.0f / 1.2f, 1.0f};
    float T = per[id < 1 || id > 15 || id == 11 ? 1 : id], u = fmodf(t, T), w = 6.2831853f / T;
    o[0] = o[1] = o[2] = o[3] = o[4] = o[5] = o[6] = 0.0f;
    switch (id) {
    case 12: o[1] = 0.06f * sinf(w * u); break;                                                    /* up-down */
    case 13: o[5] = 0.08f * sinf(w * u); break;                                                    /* side to side */
    case 14: o[6] = 0.08f * sinf(w * u); break;                                                    /* forwards-back */
    case 15: o[2] = 20 * sinf(w * u); break;                                                        /* twist */
    case 1: o[1] = u < 0.3f ? 0.08f * sinf(3.14159265f * u / 0.3f) : 0.0f; break;                 /* bump */
    case 2: { float v0 = sqrtf(2 * 9.81f * 0.40f), tf = 2 * v0 / 9.81f; o[0] = 60;                  /* hop */
              if (u < tf) o[1] = v0 * u - 0.5f * 9.81f * u * u;
              else { float q = u - tf; o[1] = -0.06f * expf(-5 * q) * sinf(6.2831853f * 2.5f * q) * 1.6f; } } break;
    case 3: o[3] = 15 * sinf(w * u); break;                                                        /* lean */
    case 4: o[4] = 10 * sinf(w * u); break;                                                        /* rock */
    case 5: o[0] = 80;                                                                              /* rough */
            o[1] = 0.04f * sinf(3 * w * u) + 0.025f * sinf(7 * w * u + 1.0f) + 0.015f * sinf(11 * w * u + 2.0f);
            o[3] = 6 * sinf(2 * w * u + 0.5f) + 3 * sinf(5 * w * u); o[4] = 4 * sinf(3 * w * u + 1.3f) + 2 * sinf(9 * w * u); break;
    case 6: o[0] = 100 * (u < 1.5f ? test_smooth(u / 1.5f) : u < 3.5f ? 1.0f : u < 4.5f ? 1.0f - test_smooth(u - 3.5f) : 0.0f); break;
    case 7: o[0] = 80; o[2] = 35 * sinf(w * u); o[3] = 8 * sinf(w * u); break;                     /* weave */
    case 8: o[0] = 100; break;                                                                      /* wind */
    case 9: o[1] = 0.03f * sinf(3 * w * u); break;                                                 /* hover bob */
    case 10: o[0] = 80; o[1] = 0.006f * sinf(36 * w * u); o[3] = 0.4f * sinf(26 * w * u); o[4] = 0.3f * sinf(22 * w * u + 1.0f); break;
    }
}
/* round 3 #27 (2026-11-26): the ground's own buzz - the surface under her board (the game's material ids, table
   0x803B24F0 matattr) shakes her physics its own way at speed: gravel a fine shake, sand / dirt a coarser one, grass
   and stone a light one, mud / slime / snow a slow soft swell, grating and metal a quick rattle, ice / glass / water
   nothing. Amplitude (model units at 60 units/s) and three frequencies (Hz); the kart's own bumps come on top. */
float g_buzz_gain = 1.0f;                                   /* (the F1 tool's "Ground buzz"; 0 off) */
/* (2026-11-30) a breast's rise lifts it from below (nmodel_physics, the SHIFT block): [0] on, [1] the share of the rise
   its top takes (the bottom takes all of it), [2] the share of the squeezed volume that goes forwards (the rest
   sideways), [3] the most it gets shorter (share of its height), [4] top fullness (the skin above it bulging out,
   nmodel_folds -> the shader). Defaults (2nd round, the user: "not keeping the shape enough on the top. The weight of
   the breast should move up more"): top 1 (it rises whole, no squash), fullness 0.5. the dev build's model physics tab > Bust; profiles. */
float g_bust_lift[5] = {1.0f, 1.0f, 0.75f, 0.35f, 0.5f};
/* (2026-11-30) round in deep bends (nmodel_folds -> the shader): [0] on, [1] the thigh's turn against her pelvis where
   it starts (deg; her riding clips stay under ~62), [2] where it is full. the dev build's model physics tab > Buttocks; profile "hipblend" */
float g_hip_blend[3] = {1.0f, 70.0f, 105.0f};
float g_skirt_push[5] = {1.0f, 38.0f, 65.0f, 0.0f, 1.4f};   /* (an outfit's skirt push: on, from, full (deg of the
                                                                 hip's bend), its strength at rest, the cone's radius x
                                                                 this when fully bent) */
/* the breast's full-weight part (vertices >= 90% on its SHIFT bone): its top and bottom height in bind space (y up),
   measured once per model and bone */
static const float* bust_extent(const NModel* m, const NModelPhys* b) {   /* {top y, bottom y, middle x, half width} */
    static struct { const NModel* m; u8 pal; float y[4]; } cache[8];
    static int n;
    for (int c = 0; c < n; c++) if (cache[c].m == m && cache[c].pal == b->pal) return cache[c].y;
    if (n >= 8) return NULL;
    float top = -1e9f, bot = 1e9f, x0 = 1e9f, x1 = -1e9f;
    for (u32 v = 0; v < m->nv; v++)
        for (int j = 0; j < 4; j++)
            if (m->v[v].joints[j] == b->pal && m->v[v].weights[j] >= 115) {   /* (weights sum to 128) */
                float y = m->v[v].pos[1], x = m->v[v].pos[0];
                if (y > top) top = y;
                if (y < bot) bot = y;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
            }
    cache[n].m = m; cache[n].pal = b->pal; cache[n].y[0] = top; cache[n].y[1] = bot;
    cache[n].y[2] = 0.5f * (x0 + x1); cache[n].y[3] = 0.5f * (x1 - x0);
    if (getenv("SNC_SHLOG")) fprintf(stderr, "bust lift: entry %u top %.4f bottom %.4f x %.4f..%.4f (jpos y %.4f)%c", b->pal, top, bot, x0, x1, b->jpos[1], 10);
    return cache[n++].y;
}
int g_buzz_mat = -1;                                        /* (the last surface seen, for the tool) */
typedef struct { float a, f[3]; } Buzz;
static Buzz buzz_of(int mat) {
    switch (mat) {
    case 0x12: return (Buzz){0.006f, {23, 31, 47}};          /* gravel */
    case 0x10: case 0x11: return (Buzz){0.004f, {14, 19, 27}};   /* sand, dirt */
    case 0x08: return (Buzz){0.003f, {6, 9, 13}};            /* grass */
    case 0x23: case 0x19: case 0x17: case 0x25: return (Buzz){0.004f, {2.5f, 3.7f, 5.1f}};   /* mud, slime, snow, hairpin */
    case 0x0B: case 0x0C: case 0x0D: return (Buzz){0.002f, {18, 26, 37}};   /* concrete, brick, stone */
    case 0x02: case 0x0E: case 0x0F: case 0x21: return (Buzz){0.003f, {35, 44, 60}};   /* grating, metal */
    case 0x07: return (Buzz){0.002f, {12, 17, 25}};          /* wood (planks) */
    case 0x18: case 0x22: case 0x16: case 0x1A: case 0x09: case 0x24: return (Buzz){0.0f, {0, 0, 0}};   /* ice, glass,
                                                                water, lilypad, boost pads */
    default: return (Buzz){0.0015f, {15, 22, 30}};
    }
}
static inline u32 g_r32(u32 a) {                            /* (game RAM, read only; a race between frames is harmless) */
    if (a < 0x80000000u || a - 0x80000000u + 4u > g_m.cpu->ram_size) return 0;   /* (the port's 64 MB) */
    const u8* q = g_m.cpu->ram + (a - 0x80000000u);
    return (u32)q[0] << 24 | (u32)q[1] << 16 | (u32)q[2] << 8 | q[3];
}
static inline float g_rf(u32 a) { u32 v = g_r32(a); float f; memcpy(&f, &v, 4); return f; }
/* the material under the kart nearest world point w (its 4 spring rays' majority; -1 in the air / none) and its speed */
static int ground_under(const float* w, float* speed) {
    u32 base = g_r32(0x802B8980u);
    *speed = 0.0f;
    if (!base) return -1;
    u32 k0 = g_r32(base + 0xE8), best = 0;
    float bd = 25.0f;                                        /* (within 5 units) */
    for (u32 i = 0; i < 8; i++) {
        u32 k = k0 + 0x980u * i;
        if (!k0 || g_r32(k + 4) != 0x80344510u) break;
        float d = 0.0f;
        for (int j = 0; j < 3; j++) { float x = g_rf(k + 0x1F0 + 4u * (u32)j) - w[j]; d += x * x; }
        if (d < bd) { bd = d; best = k; }
    }
    if (!best) return -1;
    float v[3] = {g_rf(best + 0x210), g_rf(best + 0x214), g_rf(best + 0x218)};
    *speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    int hits[4], nh = 0;
    for (u32 r = 0; r < 4; r++)
        if ((int)g_r32(best + 0x340 + 0x60 * r + 0x48) >= 0) hits[nh++] = (int)g_r32(best + 0x340 + 0x60 * r + 0x5C);
    if (!nh) return -1;
    int m = hits[0], bc = 0;
    for (int i = 0; i < nh; i++) { int c = 0; for (int j = 0; j < nh; j++) c += hits[j] == hits[i]; if (c > bc) { bc = c; m = hits[i]; } }
    return m >= 0 && m < 64 ? m : -1;
}

/* (R18) her kart (the racer nearest her): 1 in the air (no ground ray hits), 0 on the ground, -1 not found; *speed */
static int kart_air(const float* w, float* speed) {
    u32 base = g_r32(0x802B8980u);
    *speed = 0.0f;
    if (!base) return -1;
    u32 k0 = g_r32(base + 0xE8), best = 0;
    float bd = 25.0f;
    for (u32 i = 0; i < 8 && k0; i++) {
        u32 k = k0 + 0x980u * i;
        if (g_r32(k + 4) != 0x80344510u) break;
        float d = 0.0f;
        for (int j = 0; j < 3; j++) { float x = g_rf(k + 0x1F0 + 4u * (u32)j) - w[j]; d += x * x; }
        if (d < bd) { bd = d; best = k; }
    }
    if (!best) return -1;
    float v[3] = {g_rf(best + 0x210), g_rf(best + 0x214), g_rf(best + 0x218)};
    *speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (u32 r = 0; r < 4; r++) if ((int)g_r32(best + 0x340 + 0x60 * r + 0x48) >= 0) return 0;
    return 1;
}

/* round 3 #32: she looks at things - the racer closest to her within 15 units (not her own kart: within 2.5), its
   bearing from her board's forwards (degrees, left positive; ignored beyond 120 deg) x its closeness ((1 - d / 15)^2) */
static float look_target(const float* ltm, const float* inv) {
    u32 base = g_r32(0x802B8980u);
    if (!base) return 0.0f;
    u32 k0 = g_r32(base + 0xE8);
    float best = 0.0f, bw = 0.0f;
    for (u32 i = 0; i < 8 && k0; i++) {
        u32 k = k0 + 0x980u * i;
        if (g_r32(k + 4) != 0x80344510u) break;
        float d[3], l[3];
        for (int j = 0; j < 3; j++) d[j] = g_rf(k + 0x1F0 + 4u * (u32)j) - ltm[12 + j];
        m3_mul_v(inv, d, l);                               /* (in her board's space: +x left, +z forwards) */
        float dist = sqrtf(l[0] * l[0] + l[2] * l[2]);
        if (dist < 2.5f || dist > 15.0f) continue;
        float br = atan2f(l[0], l[2]) * 57.29578f;
        if (br > 120.0f || br < -120.0f) continue;
        float w = (1.0f - dist / 15.0f) * (1.0f - dist / 15.0f);
        if (w > bw) { bw = w; best = br * w; }
    }
    return best;
}

/* round 3 #46: a recorded ride for the F1 tool ("Record a ride", test motion 11 "Recorded ride"): per recorded frame
   the board's move from the frame before in that frame's own axes (turn dR, shift dp in model units) and its time;
   the replay chains them up again (seamless when it loops) and gives her physics that motion from where the kart is */
#define REC_MAX 4800
static struct {
    int n, on;                              /* frames recorded; recording now */
    u32 last_frame; float last[16];         /* the frame before (its world matrix) */
    float dR[REC_MAX][9], dp[REC_MAX][3], dt[REC_MAX];
    float total;                            /* seconds recorded */
    /* the replay */
    float R[9], p[3], time, h1, h2, Rs[9]; int idx; u32 frame;   /* (h1 / h2, Rs: the slow height / tilt, drawn off) */
} g_rec = {.R = {1, 0, 0, 0, 1, 0, 0, 0, 1}, .Rs = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
void nmodel_rec(int start) {
    if (start) { g_rec.n = 0; g_rec.total = 0.0f; g_rec.last_frame = 0; g_rec.on = 1; }
    else g_rec.on = 0;
}
float nmodel_rec_info(int* recording) { if (recording) *recording = g_rec.on; return g_rec.total; }
static void rec_frame(const float* ltm, u32 frame, float dt) {
    if (!g_rec.on || frame == g_rec.last_frame) return;
    float inv[9];
    if (g_rec.last_frame && frame - g_rec.last_frame <= 4u && m3_inv(g_rec.last, inv) && g_rec.n < REC_MAX) {
        int i = g_rec.n++;
        float d[3] = {ltm[12] - g_rec.last[12], ltm[13] - g_rec.last[13], ltm[14] - g_rec.last[14]};
        m3_mul_v(inv, d, g_rec.dp[i]);
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)   /* inv(before) x now (columns right / up / at) */
            g_rec.dR[i][3 * r + c] = inv[3 * r] * ltm[4 * c] + inv[3 * r + 1] * ltm[4 * c + 1] + inv[3 * r + 2] * ltm[4 * c + 2];
        g_rec.dt[i] = dt > 0.0f && dt < 0.1f ? dt * (float)(frame - g_rec.last_frame) : 1.0f / 60.0f;
        g_rec.total += g_rec.dt[i];
        if (g_rec.total >= 15.0f || g_rec.n >= REC_MAX) g_rec.on = 0;   /* (15 s at most) */
    }
    memcpy(g_rec.last, ltm, sizeof g_rec.last);
    g_rec.last_frame = frame;
}
static void test_rot(float hd, float roll, float pitch, float* R);
static void rec_tilt(const float* R, float* Rt) {          /* R without its heading (about up) */
    float Ry[9];
    test_rot(-atan2f(R[2], R[8]) * 57.29578f, 0.0f, 0.0f, Ry);
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) Rt[3 * r + c] = Ry[3 * r] * R[c] + Ry[3 * r + 1] * R[3 + c] + Ry[3 * r + 2] * R[6 + c];
}
/* the replay's next state (once per game frame): its turn R and place p since it started; false: nothing recorded */
static bool rec_replay(u32 frame, float dt) {
    if (g_rec.n < 2) return false;
    if (frame != g_rec.frame) {
        g_rec.frame = frame;
        g_rec.time += dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f;
        for (int guard = 0; guard < 64 && g_rec.time >= g_rec.dt[g_rec.idx]; guard++) {
            int i = g_rec.idx;
            g_rec.time -= g_rec.dt[i];
            float v[3], Rn[9];
            m3_mul_v(g_rec.R, g_rec.dp[i], v);
            for (int k = 0; k < 3; k++) g_rec.p[k] += v[k];
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
                Rn[3 * r + c] = g_rec.R[3 * r] * g_rec.dR[i][c] + g_rec.R[3 * r + 1] * g_rec.dR[i][3 + c] + g_rec.R[3 * r + 2] * g_rec.dR[i][6 + c];
            memcpy(g_rec.R, Rn, sizeof Rn);
            g_rec.idx = (i + 1) % g_rec.n;
        }
        float a = 1.0f - expf(-(dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f) / 0.4f);   /* (drawn: only its quick
                                                                     changes - the slow climb and the slope's tilt taken
                                                                     off, a double follower so a steady climb leaves
                                                                     no offset) */
        g_rec.h1 += (g_rec.p[1] - g_rec.h1) * a;
        g_rec.h2 += (g_rec.h1 - g_rec.h2) * a;
        float rel[9], fr_[9], Rn[9], Rt[9];                /* Rs follows the tilt Rt (R without its heading):
                                                                 Rs (Rs^T Rt)^a */
        rec_tilt(g_rec.R, Rt);
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
            rel[3 * r + c] = g_rec.Rs[r] * Rt[c] + g_rec.Rs[3 + r] * Rt[3 + c] + g_rec.Rs[6 + r] * Rt[6 + c];
        rot_frac(rel, a, fr_);
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
            Rn[3 * r + c] = g_rec.Rs[3 * r] * fr_[c] + g_rec.Rs[3 * r + 1] * fr_[3 + c] + g_rec.Rs[3 * r + 2] * fr_[6 + c];
        memcpy(g_rec.Rs, Rn, sizeof Rn);
    }
    return true;
}

/* rotation (row-major, acting on column vectors): heading about y, nose up about -x, roll about z (as the dev tool) */
static void test_rot(float hd, float roll, float pitch, float* R) {
    float a = hd * 0.01745329f, b = -pitch * 0.01745329f, c = roll * 0.01745329f;
    float Ry[9] = {cosf(a), 0, sinf(a), 0, 1, 0, -sinf(a), 0, cosf(a)};
    float Rx[9] = {1, 0, 0, 0, cosf(b), -sinf(b), 0, sinf(b), cosf(b)};
    float Rz[9] = {cosf(c), -sinf(c), 0, sinf(c), cosf(c), 0, 0, 0, 1};
    float t[9];
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) t[3 * r + k] = Ry[3 * r] * Rx[k] + Ry[3 * r + 1] * Rx[3 + k] + Ry[3 * r + 2] * Rx[6 + k];
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) R[3 * r + k] = t[3 * r] * Rz[k] + t[3 * r + 1] * Rz[3 + k] + t[3 * r + 2] * Rz[6 + k];
}

/* body parts in the world for the orbit camera: per physics slot, the frame and the parts (nmodel_part_world) */
enum { NPARTS = 14 };
static struct { u32 frame; float pos[3]; float p[NPARTS][3]; bool ok[NPARTS]; } g_parts[PHYS_SLOTS];
static void parts_store(const NModel* m, const PhysState* st, u32 slot, const float* pal, const float* ltm, u32 frame) {
    float acc[NPARTS][3]; int cnt[NPARTS];
    memset(acc, 0, sizeof acc); memset(cnt, 0, sizeof cnt);
#define ADDP(i, v) do { for (int k_ = 0; k_ < 3; k_++) acc[i][k_] += (v)[k_]; cnt[i]++; } while (0)
    u32 n = m->nphys < PHYS_MAX ? m->nphys : PHYS_MAX;
    for (u32 i = 0; i < n; i++) {
        const NModelPhys* b = &m->phys[i];
        int cat = m->phx && m->phx_of[i] >= 0 ? (int)(m->phx[m->phx_of[i]].p[30] + 0.5f) : 0;
        float q[3], c[3] = {b->jpos[0] + 0.5f * b->tip[0], b->jpos[1] + 0.5f * b->tip[1], b->jpos[2] + 0.5f * b->tip[2]};
        if (cat == 1) { m_apply(pal + 16 * b->pal, c, q); ADDP(1, q); if (b->jpos[0] > 0) ADDP(2, q); else ADDP(3, q); }
        else if (cat == 2) { m_apply(pal + 16 * b->pal, c, q); ADDP(4, q); }
        else if (cat == 3) { m_apply(pal + 16 * b->pal, c, q); if (b->jpos[0] > 0) ADDP(7, q); else ADDP(8, q); }
        else if (cat == 4) { m_apply(pal + 16 * b->pal, c, q); ADDP(6, q); }
        else if (cat == 5 && !(b->flags & 1)) { if (b->jpos[0] > 0) ADDP(10, st->loc[i]); else ADDP(11, st->loc[i]); }
        else if (cat == 6 && (b->flags & 1)) ADDP(12, st->loc[i]);
    }
    if (m->has_body) {
        const float* Bd = m->body;
        float a[3], b2[3];
        m_apply(pal + 16 * 3, Bd + 0, a); m_apply(pal + 16 * 7, Bd + 9, b2); ADDP(5, a); ADDP(5, b2);      /* hips */
        m_apply(pal + 16 * 11, Bd + 18, a); m_apply(pal + 16 * 13, Bd + 21, b2); ADDP(0, a); ADDP(0, b2); /* chest */
        m_apply(pal + 16 * 13, Bd + 21, a); a[1] += 0.2f; ADDP(9, a);                                       /* head */
        m_apply(pal + 16 * 5, Bd + 6, a); m_apply(pal + 16 * 9, Bd + 15, b2); ADDP(13, a); ADDP(13, b2);  /* feet */
    }
#undef ADDP
    float s = m->scale == 0.0f ? 1.0f : m->scale;
    for (int p = 0; p < NPARTS; p++) {
        g_parts[slot].ok[p] = cnt[p] > 0;
        if (!cnt[p]) continue;
        float o[3], v[3];
        for (int k = 0; k < 3; k++) o[k] = acc[p][k] / (float)cnt[p];
        if (g_phys_test > 0) { m3_mul_v(g_test_R, o, v); memcpy(o, v, sizeof v); o[1] += g_test_h * 1.778f; }
        for (int k = 0; k < 3; k++) o[k] = m->pivot[k] + s * (o[k] - m->pivot[k]);   /* ('XFM': drawn x scale) */
        m_apply(ltm, o, g_parts[slot].p[p]);
    }
    memcpy(g_parts[slot].pos, ltm + 12, 12);
    g_parts[slot].frame = frame;
}
/* round 3 #47 (the F1 tool's "Show the physics"): per slot, world line segments of her physics this frame - the
   collision capsules (white; the hair's body capsules light grey), the twin-tails (cyan), the skirt (pink), the front
   hair (yellow) and each bounce from its rest to where it is (orange, x 4) - within the tool's live-line budget */
bool g_phys_show;
#define DBG_SEG 90
static struct { u32 frame, n; float pos[3]; float s[DBG_SEG][6]; u32 c[DBG_SEG]; } g_dbg[PHYS_SLOTS];
static void dbg_store(const NModel* m, const PhysState* st, u32 slot, const float* pal, const float* ltm, u32 frame,
                      const float (*tpose)[3]) {
    if (!g_phys_show) return;
    float sc = m->scale == 0.0f ? 1.0f : m->scale;
    u32 n = m->nphys < PHYS_MAX ? m->nphys : PHYS_MAX, k = 0;
    u8 pal0 = m->phys[0].pal;
#define W_(v, o) do { float t_[3], u_[3]; memcpy(t_, v, 12); \
        if (g_phys_test > 0) { m3_mul_v(g_test_R, t_, u_); memcpy(t_, u_, 12); t_[1] += g_test_h * 1.778f; } \
        for (int q_ = 0; q_ < 3; q_++) t_[q_] = m->pivot[q_] + sc * (t_[q_] - m->pivot[q_]); m_apply(ltm, t_, o); } while (0)
#define SEG(a, b, col) do { if (k < DBG_SEG) { W_(a, g_dbg[slot].s[k]); W_(b, g_dbg[slot].s[k] + 3); g_dbg[slot].c[k] = col; k++; } } while (0)
    for (u32 c = 0; c < m->ncaps; c++) {                  /* capsules: the axis and a cross at each end */
        const NModelCap* cp = &m->caps[c];
        float A[3], B[3], ab[3], u[3], v[3];
        m_apply(pal + 16 * cp->bone, cp->a, A); m_apply(pal + 16 * cp->bone, cp->b, B);
        for (int q = 0; q < 3; q++) ab[q] = B[q] - A[q];
        float l = v_len(ab);
        if (l < 1e-6f) { ab[0] = 1; ab[1] = ab[2] = 0; l = 1; }
        float h[3] = {fabsf(ab[1]) < 0.9f * l ? 0.0f : 1.0f, fabsf(ab[1]) < 0.9f * l ? 1.0f : 0.0f, 0.0f};
        u[0] = ab[1] * h[2] - ab[2] * h[1]; u[1] = ab[2] * h[0] - ab[0] * h[2]; u[2] = ab[0] * h[1] - ab[1] * h[0];
        float ul = v_len(u); for (int q = 0; q < 3; q++) u[q] *= cp->r / ul;
        v[0] = (ab[1] * u[2] - ab[2] * u[1]) / l; v[1] = (ab[2] * u[0] - ab[0] * u[2]) / l; v[2] = (ab[0] * u[1] - ab[1] * u[0]) / l;
        u32 col = cp->group ? 0xB0B0B0FFu : 0xFFFFFFFFu;
        SEG(A, B, col);
        for (int e = 0; e < 2; e++) {
            const float* P = e ? B : A;
            float p1[3], p2[3], p3[3], p4[3];
            for (int q = 0; q < 3; q++) { p1[q] = P[q] + u[q]; p2[q] = P[q] - u[q]; p3[q] = P[q] + v[q]; p4[q] = P[q] - v[q]; }
            SEG(p1, p2, col); SEG(p3, p4, col);
        }
    }
    static const int ORDER[4] = {5, 6, 7, 1};             /* tails, skirt, front hair, then the bounces */
    static const u32 COL[9] = {0, 0xFF9020FFu, 0xFF9020FFu, 0xFF9020FFu, 0xFF9020FFu, 0x30F0FFFFu, 0xFF70C0FFu, 0xFFFF40FFu, 0};
    for (int o_ = 0; o_ < 4; o_++)
        for (u32 i = 0; i < n; i++) {
            const NModelPhys* b = &m->phys[i];
            int cat = m->phx && m->phx_of[i] >= 0 ? (int)(m->phx[m->phx_of[i]].p[30] + 0.5f) : 0;
            if (ORDER[o_] == 1 ? (cat < 1 || cat > 4) : cat != ORDER[o_]) continue;
            if (cat >= 1 && cat <= 4) {                    /* a bounce: rest -> now, x 4 */
                if ((b->flags & 6) != 6) continue;
                float a[3], e[3];
                for (int q = 0; q < 3; q++) { a[q] = tpose[i][q]; e[q] = a[q] + 4.0f * (st->tloc[i][q] - tpose[i][q]); }
                SEG(a, e, COL[cat]);
                continue;
            }
            int p = b->parent - pal0;
            if ((b->flags & 1) || p < 0 || p >= (int)i) continue;
            SEG(st->loc[p], st->loc[i], COL[cat]);
        }
#undef SEG
#undef W_
    g_dbg[slot].n = k; g_dbg[slot].frame = frame;
    memcpy(g_dbg[slot].pos, ltm + 12, 12);
}
/* the segments (6 floats each) and colours (RGBA) of the custom character nearest `near`; their number */
int nmodel_debug_lines(const float* near, float* seg, u32* col, int max) {
    int best = -1; float bd = 1e30f; u32 latest = 0;
    for (u32 i = 0; i < PHYS_SLOTS; i++) if (g_dbg[i].frame > latest) latest = g_dbg[i].frame;
    for (u32 i = 0; i < PHYS_SLOTS; i++) {
        if (!g_dbg[i].frame || latest - g_dbg[i].frame > 8) continue;
        float d = 0;
        for (int k = 0; k < 3; k++) { float x = g_dbg[i].pos[k] - near[k]; d += x * x; }
        if (d < bd) { bd = d; best = (int)i; }
    }
    if (best < 0) return 0;
    int n = (int)g_dbg[best].n < max ? (int)g_dbg[best].n : max;
    memcpy(seg, g_dbg[best].s, sizeof(float) * 6 * (size_t)n);
    memcpy(col, g_dbg[best].c, sizeof(u32) * (size_t)n);
    return n;
}
/* the part's world position on the custom character nearest `near` (drawn in the last few frames); false: none */
bool nmodel_part_world(int part, const float* near, float* out) {
    int best = -1; float bd = 1e30f; u32 latest = 0;
    for (u32 i = 0; i < PHYS_SLOTS; i++) if (g_parts[i].frame > latest) latest = g_parts[i].frame;
    for (u32 i = 0; i < PHYS_SLOTS; i++) {
        if (!g_parts[i].frame || latest - g_parts[i].frame > 8 || part < 0 || part >= NPARTS || !g_parts[i].ok[part]) continue;
        float d = 0;
        for (int k = 0; k < 3; k++) { float x = g_parts[i].pos[k] - near[k]; d += x * x; }
        if (d < bd) { bd = d; best = (int)i; }
    }
    if (best < 0) return false;
    memcpy(out, g_parts[best].p[part], 12);
    return true;
}

void nmodel_physics(int id, u32 atomic, float* pal, const float* ltm, u32 frame, float dt) {
    NModel* m = nmodel_get(id);
    if (!m || !m->nphys || !atomic) return;
    if (g_phys_off < 0) { const char* e = getenv("SNC_PHYSICS"); g_phys_off = e && !atoi(e); }
    u32 slot = PHYS_SLOTS;                                 /* the instance's state (else the least recently used) */
    for (u32 i = 0; i < PHYS_SLOTS; i++) if (g_phys[i].atomic == atomic) slot = i;
    if (slot == PHYS_SLOTS) {
        slot = 0;
        for (u32 i = 1; i < PHYS_SLOTS; i++) if (g_phys[i].used < g_phys[slot].used) slot = i;
        g_phys[slot].atomic = atomic; g_phys[slot].init = false;
    }
    PhysState* st = &g_phys[slot];
    if (st->model_id != id + 1) { st->init = false; st->model_id = id + 1; }   /* (another outfit: start afresh) */
    st->used = frame;
    const float* ltm_real = ltm;
    float ltm_t[16];
    {   static int init = 0; if (!init) { init = 1; const char* e = getenv("SNC_PHYSTEST"); if (e) g_phys_test = atoi(e); } }
    if (m->phx) {                                          /* SNC_PHYSREC=<start>,<stop>,<play> (tests): record a
                                                              ride between those frames, then replay it */
        static int rinit; static u32 r0, r1, r2;
        if (!rinit) {
            rinit = 1; const char* e = getenv("SNC_PHYSREC"); if (e) sscanf(e, "%u,%u,%u", &r0, &r1, &r2);
            e = getenv("SNC_PHYSSHOW"); if (e && atoi(e)) g_phys_show = true;   /* (tests: Show the physics) */
            e = getenv("SNC_PHYSISO"); if (e && atoi(e)) g_phys_freeze = g_phys_nowind = true;   /* (tests: isolate) */
            e = getenv("SNC_PHYSFREEZE"); if (e && atoi(e)) g_phys_freeze = true;   /* (tests: the board only) */
            e = getenv("SNC_FACE"); if (e) { sscanf(e, "%d,%d", &g_face_eye, &g_face_mouth); }   /* (R18 tests: poses) */
            e = getenv("SNC_FACENRM"); if (e) g_face_nrm = (float)atof(e);
            if (!getenv("SNC_TOOLCFG")) {                 /* (2026-11-30) the default profiles (F1 Profiles "Default"):
                                                             not in tests (they pass their own tool config) */
                if (!getenv("SNC_PROFILE_LOAD")) nmodel_profile_default_load(0);
                if (!getenv("SNC_LOOK_PROFILE_LOAD")) nmodel_profile_default_load(1);
            }
            e = getenv("SNC_PROFILE_LOAD"); if (e) fprintf(stderr, "profile: loaded %d values from %s%c", nmodel_profile_load(e), e, 10);
            e = getenv("SNC_PROFILE_SAVE"); if (e) fprintf(stderr, "profile: saved %d values to %s%c", nmodel_profile_save(e), e, 10);
            e = getenv("SNC_LOOK_PROFILE_LOAD"); if (e) fprintf(stderr, "look profile: loaded %d values from %s%c", nmodel_look_profile_load(e), e, 10);
            e = getenv("SNC_HIPBLEND"); if (e) sscanf(e, "%f,%f,%f", g_hip_blend, g_hip_blend + 1, g_hip_blend + 2);   /* (tests) */
            e = getenv("SNC_BUST_LIFT");                  /* (tests) on,top share,forward share,most shortening,fullness
                                                             (after the profiles: over theirs) */
            if (e) sscanf(e, "%f,%f,%f,%f,%f", g_bust_lift, g_bust_lift + 1, g_bust_lift + 2, g_bust_lift + 3, g_bust_lift + 4);
            e = getenv("SNC_TESTANIM"); if (e && sscanf(e, "%d,%d,%f", &g_tanim_posture, &g_tanim_move, &g_tanim_period) >= 2) g_tanim = 1;   /* (tests: posture,move[,repeat s]) */
        }
        if (r0 && frame >= r0 && !g_rec.on && g_rec.n == 0) nmodel_rec(1);
        if (r1 && frame >= r1 && g_rec.on) { nmodel_rec(0); r1 = 0; }
        if (r2 && frame >= r2) { g_phys_test = 11; r2 = 0; }
    }
    if (m->phx) {                                          /* the test animation: her game bones, the kart's frame held */
        bool on = ta_apply(m, st, pal, ltm, frame, dt, !st->init || !st->ta_live);
        st->ta_live = on;
        if (on) ltm = st->ta_ltm;
    }
    if (m->phx && g_phys_test != 11) rec_frame(ltm, frame, dt);   /* (round 3 #46: recording a ride) */
    if (g_phys_test == 11 && m->phx && st->test_id != 11) {   /* (the replay from its start) */
        float I9[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        memcpy(g_rec.R, I9, sizeof I9); memset(g_rec.p, 0, sizeof g_rec.p);
        g_rec.idx = 0; g_rec.time = 0.0f; g_rec.h1 = g_rec.h2 = 0.0f; g_rec.frame = frame;
        memcpy(g_rec.Rs, I9, sizeof I9);
        memcpy(g_test_R, I9, sizeof I9); g_test_h = 0.0f;
        if (g_rec.n < 2) st->test_id = 11;                   /* (nothing recorded: she stays as she is) */
    }
    if (g_phys_test == 11 && m->phx && rec_replay(frame, dt)) {   /* the recorded ride: its motion from where the kart is */
        st->test_id = 11;
        const float* R = g_rec.R;
        float Rv[9], Rt[9];                                   /* drawn: its quick tilts (Rs^T Rt) and quick ups */
        rec_tilt(R, Rt);
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
            Rv[3 * r + c] = g_rec.Rs[r] * Rt[c] + g_rec.Rs[3 + r] * Rt[3 + c] + g_rec.Rs[6 + r] * Rt[6 + c];
        {   float c = (Rv[0] + Rv[4] + Rv[8] - 1.0f) * 0.5f, an = acosf(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c);
            if (an > 0.2094f) { float t9[9]; rot_frac(Rv, 0.2094f / an, t9); memcpy(Rv, t9, sizeof t9); }   /* (12 deg) */
        }
        memcpy(g_test_R, Rv, sizeof Rv);
        g_test_h = (g_rec.p[1] - (2.0f * g_rec.h1 - g_rec.h2)) / 1.778f;          /* (drawn: at most 25 cm up / down -
                                                                     the physics gets all of it) */
        g_test_h = g_test_h > 0.25f ? 0.25f : g_test_h < -0.25f ? -0.25f : g_test_h;
        for (int r = 0; r < 3; r++) {
            float col[3] = {R[r], R[3 + r], R[6 + r]};
            for (int k = 0; k < 3; k++) ltm_t[4 * r + k] = ltm[k] * col[0] + ltm[4 + k] * col[1] + ltm[8 + k] * col[2];
            ltm_t[4 * r + 3] = ltm[4 * r + 3];
        }
        const float* lp = g_rec.p;
        for (int k = 0; k < 3; k++) ltm_t[12 + k] = ltm[12 + k] + ltm[k] * lp[0] + ltm[4 + k] * lp[1] + ltm[8 + k] * lp[2];
        ltm_t[15] = ltm[15];
        ltm = ltm_t;
    } else if (g_phys_test > 0 && g_phys_test <= 15 && g_phys_test != 11 && m->phx) {   /* the F1 tool's test motion:
                                                              her physics as if the board moved so (forwards, height,
                                                              turn, tilt; 12..15 sideways / forwards too), from where
                                                              the kart is - or, with "Freeze the board", from where it
                                                              was when the test began; drawn: the height and tilt */
        if (st->test_id != g_phys_test) {
            st->test_id = g_phys_test; st->test_t = st->test_x = st->test_z = 0.0f;
            memcpy(st->iso_ltm, ltm, sizeof st->iso_ltm);
        } else if (frame != st->frame) st->test_t += dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f;
        if (g_phys_freeze) ltm = st->iso_ltm;                /* (the board's own motion left out) */
        float o[7], R[9];
        test_state(g_phys_test, st->test_t, o);
        for (int k = 0; k < 7; k++) o[k] *= g_phys_test_gain;   /* (the F1 tool's strength) */
        if (frame != st->frame) {
            float v = o[0] / 3.6f * 1.778f * (dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f);
            st->test_x += v * sinf(o[2] * 0.01745329f); st->test_z += v * cosf(o[2] * 0.01745329f);
        }
        test_rot(o[2], o[3], o[4], R);
        float Rv[9];
        test_rot(0.0f, o[3], o[4], Rv);                      /* (drawn: no heading - she stays on the kart) */
        memcpy(g_test_R, Rv, sizeof Rv); g_test_h = o[1];
        float lp[3] = {st->test_x + o[5] * 1.778f, o[1] * 1.778f, st->test_z + o[6] * 1.778f};
        for (int r = 0; r < 3; r++) {                        /* ltm o M: rows = ltm's linear part x M's columns */
            float col[3] = {R[r], R[3 + r], R[6 + r]};
            for (int k = 0; k < 3; k++) ltm_t[4 * r + k] = ltm[k] * col[0] + ltm[4 + k] * col[1] + ltm[8 + k] * col[2];
            ltm_t[4 * r + 3] = ltm[4 * r + 3];
        }
        for (int k = 0; k < 3; k++) ltm_t[12 + k] = ltm[12 + k] + ltm[k] * lp[0] + ltm[4 + k] * lp[1] + ltm[8 + k] * lp[2];
        ltm_t[15] = ltm[15];
        ltm = ltm_t;
    } else if (st->test_id) st->test_id = 0;
    {   static int bi = -1;                                  /* SNC_BUZZ=<gain> (tests); SNC_BUZZLOG=1: the surfaces */
        if (bi < 0) { const char* e = getenv("SNC_BUZZ"); if (e) g_buzz_gain = (float)atof(e); bi = getenv("SNC_BUZZLOG") != NULL; }
        if (bi && m->phx && frame != st->frame && (frame % 30) == 0)
            fprintf(stderr, "buzz: frame %u surface %d amplitude %.4f look %.1f head %.1f flare %.1f%c", frame, st->buzz_mat, st->buzz_a[0], s_look_deg, st->bd[6], st->flare, 10);
    }
    if (m->phx && g_phys_test == 0 && g_buzz_gain > 0.0f && !g_phys_off && !g_phys_nowind) {   /* (#27: the ground's buzz) */
        if (frame != st->frame) {
            float sp;
            int mat = ground_under(ltm + 12, &sp);
            st->buzz_mat = mat; g_buzz_mat = mat;
            Buzz bz = mat >= 0 ? buzz_of(mat) : (Buzz){0.0f, {0, 0, 0}};
            float fdt = dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f;
            float sf = sp / 60.0f; sf = sf > 1.2f ? 1.2f : sf;
            float target = bz.a * sf * g_buzz_gain, e = 1.0f - expf(-fdt / 0.15f);   /* (eases over 0.15 s) */
            st->buzz_a[0] += (target - st->buzz_a[0]) * e;
            if (bz.a > 0.0f) for (int q = 0; q < 3; q++) st->buzz_a[1 + q] = bz.f[q];
            st->buzz_t += fdt;
        }
        float A = st->buzz_a[0];
        if (A > 1e-6f) {
            float t = st->buzz_t, nyq = 0.4f / (dt > 0.0f && dt < 0.1f ? dt : 1.0f / 60.0f), h = 0.0f, rl = 0.0f, pt = 0.0f;
            static const float W[3] = {0.55f, 0.3f, 0.15f}, PH[3] = {0.0f, 1.7f, 4.1f};
            for (int q = 0; q < 3; q++) {
                float f = st->buzz_a[1 + q];
                if (f <= 0.0f || f > nyq) continue;          /* (only what the frame rate can show) */
                float w_ = 6.2831853f * f;
                h += W[q] * sinf(w_ * t + PH[q]);
                rl += W[q] * sinf(1.13f * w_ * t + PH[q] + 0.9f);
                pt += W[q] * sinf(0.87f * w_ * t + PH[q] + 2.3f);
            }
            float R[9], up = A * h;                          /* (up / down, and a little roll / pitch: A / 0.6 rad) */
            test_rot(0.0f, rl * A / 0.6f * 57.29578f, pt * A / 0.6f * 57.29578f, R);
            float* lt = ltm == ltm_t ? ltm_t : (memcpy(ltm_t, ltm, sizeof ltm_t), ltm_t);
            float src[16];
            memcpy(src, lt, sizeof src);
            for (int r = 0; r < 3; r++) {
                float col[3] = {R[r], R[3 + r], R[6 + r]};
                for (int k = 0; k < 3; k++) lt[4 * r + k] = src[k] * col[0] + src[4 + k] * col[1] + src[8 + k] * col[2];
            }
            for (int k = 0; k < 3; k++) lt[12 + k] = src[12 + k] + src[4 + k] * up;
            ltm = lt;
        }
    }
    u32 n = m->nphys < PHYS_MAX ? m->nphys : PHYS_MAX;
    u8 pal0 = m->phys[0].pal;
    /* the poses: each bone's chain game bone (its first ancestor below the physics entries) */
    static float pose[PHYS_MAX][3], tpose[PHYS_MAX][3];
    static int game[PHYS_MAX], child[PHYS_MAX], nchild[PHYS_MAX], anchor[PHYS_MAX];
    for (u32 i = 0; i < n; i++) {
        const NModelPhys* b = &m->phys[i];
        int g = b->parent;
        while (g >= pal0 && g - pal0 < (int)i) g = m->phys[g - pal0].parent;
        game[i] = g < 256 ? g : 0;
        nchild[i] = (b->flags & 2) ? 1 : 0; child[i] = (b->flags & 2) ? -2 : -1;
        anchor[i] = -1;                                    /* flag 16 (a strand under a twin-tail): the first
                                                              ancestor without it, whose swing it follows */
        if (b->flags & 16) {
            int a = b->parent - pal0;
            while (a >= 0 && a < (int)i && (m->phys[a].flags & 16)) a = m->phys[a].parent - pal0;
            anchor[i] = a >= 0 && a < (int)i ? a : -1;
        }
    }
    for (u32 i = 0; i < n; i++) {
        int p = m->phys[i].parent - pal0;
        if (p >= 0 && p < (int)i && ((m->phys[i].flags & 16) == (m->phys[p].flags & 16)))   /* (a strand is not its
                                                                     anchor's child: that one turns by its tail) */
            { nchild[p]++; child[p] = (int)i; }
    }
    /* round 3: each point's depth in its chain (0 root) and its chain's deepest (#35 hem weight); a buttock's thigh
       on its side (#52); a skirt point's neighbours in the next skirt chains at its depth (#34) - per model */
    static int depth[PHYS_MAX], chroot[PHYS_MAX], cmax[PHYS_MAX], partner[PHYS_MAX], nb[PHYS_MAX][2];
    static const NModel* r3_model; static u32 r3_n;
    if (r3_model != m || r3_n != n) {
        r3_model = m; r3_n = n;
        for (u32 i = 0; i < n; i++) {
            int p = m->phys[i].parent - pal0;
            bool top = (m->phys[i].flags & 1) || p < 0 || p >= (int)i;
            depth[i] = top ? 0 : depth[p] + 1; chroot[i] = top ? (int)i : chroot[p];
            cmax[i] = 0; partner[i] = -1; nb[i][0] = nb[i][1] = -1;
        }
        for (u32 i = 0; i < n; i++) if (depth[i] > cmax[chroot[i]]) cmax[chroot[i]] = depth[i];
        for (u32 i = 0; i < n; i++) {
            const NModelPhx* e = m->phx && m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
            int cat = e ? (int)(e->p[30] + 0.5f) : 0;
            if (cat == 2 && e->kind == 1)                         /* buttock: the thigh bounce on its side */
                for (u32 j = 0; j < n; j++) {
                    const NModelPhx* ej = m->phx_of[j] >= 0 ? &m->phx[m->phx_of[j]] : NULL;
                    if (ej && ej->kind == 1 && (int)(ej->p[30] + 0.5f) == 3 &&
                        (m->phys[j].jpos[0] > 0.0f) == (m->phys[i].jpos[0] > 0.0f)) { partner[i] = (int)j; break; }
                }
            if (cat == 6 && e->kind == 2 && depth[i] > 0) {      /* skirt: nearest other-chain points, both sides */
                float best[2] = {1e30f, 1e30f}, dir0[3] = {0, 0, 0};
                for (int pass = 0; pass < 2; pass++)
                    for (u32 j = 0; j < n; j++) {
                        const NModelPhx* ej = m->phx_of[j] >= 0 ? &m->phx[m->phx_of[j]] : NULL;
                        if (j == i || !ej || ej->kind != 2 || (int)(ej->p[30] + 0.5f) != 6 || depth[j] != depth[i] ||
                            chroot[j] == chroot[i]) continue;
                        float d[3] = {m->phys[j].jpos[0] - m->phys[i].jpos[0], m->phys[j].jpos[1] - m->phys[i].jpos[1],
                                      m->phys[j].jpos[2] - m->phys[i].jpos[2]}, dl = v_len(d);
                        if (pass == 1 && (nb[i][0] < 0 || v_dot(d, dir0) >= 0.0f)) continue;   /* (the other side) */
                        if (dl < best[pass]) { best[pass] = dl; nb[i][pass] = (int)j; if (!pass) memcpy(dir0, d, sizeof d); }
                    }
            }
        }
    }
    /* step once per game frame */
    bool reset = !st->init || st->model != id || frame - st->frame > 4u || g_phys_off;
    float move[3] = {0, 0, 0}, rd[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float inv[9];
    bool have_ltm = m3_inv(ltm, inv);
    if (!reset && frame != st->frame && have_ltm) {
        float dp[3] = {st->ltm[12] - ltm[12], st->ltm[13] - ltm[13], st->ltm[14] - ltm[14]};
        m3_mul_v(inv, dp, move);                                   /* the previous origin, in today's object space */
        float prevlin[9] = {st->ltm[0], st->ltm[4], st->ltm[8], st->ltm[1], st->ltm[5], st->ltm[9], st->ltm[2], st->ltm[6], st->ltm[10]};
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)     /* inv(now) x prev: previous object -> now */
            rd[3 * r + c] = inv[3 * r] * prevlin[c] + inv[3 * r + 1] * prevlin[3 + c] + inv[3 * r + 2] * prevlin[6 + c];
        /* teleport (respawn, a new race): far, or turned more than 30 degrees in a frame */
        if (v_len(move) > 60.0f || (rd[0] + rd[4] + rd[8] - 1.0f) * 0.5f < 0.866f) reset = true;
    }
    {   static int lg = -1, cnt; if (lg < 0) lg = getenv("SNC_PHYSLOG") != NULL;
        if (lg && cnt++ < 40) fprintf(stderr, "phys: slot %u frame %u (last %u) init %d model %d/%d reset %d dt %.4f ltm %.2f %.2f %.2f\n", slot, frame, st->frame, st->init, st->model, id, reset, dt, ltm[12], ltm[13], ltm[14]); }
    static int phx_off = -1, steps_env = -1;               /* SNC_PHX=0: the 'PHX1' extras off; SNC_PHYSSTEPS=<n> */
    if (phx_off < 0) {
        const char* e = getenv("SNC_PHX"); phx_off = e && !atoi(e);
        e = getenv("SNC_PHYSSTEPS"); steps_env = e ? atoi(e) : 0;
        e = getenv("SNC_PHYSFIXED"); if (e) g_phys_fixed = atoi(e) != 0;   /* (R10 tests: 0 = the old steps) */
    }
    const bool phx = m->phx && !phx_off;
    const bool ps = phx && (m->phx_flags & 1);             /* 'PHX2' per-second: settings per 1/240 s, scaled */
    {   /* 'BDY1': her body's springs, on the game bones, before the poses are read */
        static int bd_off = -1;
        if (bd_off < 0) { const char* e = getenv("SNC_BODY"); bd_off = e && !atoi(e); }
        if (m->has_body && !bd_off && !g_phys_off) {
            s_look_deg = (m->body[39] != 0.0f && have_ltm) ? look_target(ltm, inv) : 0.0f;   /* (round 3 #32) */
            u32 steps = frame - st->frame;
            float sdt = reset || frame == st->frame ? 0.0f : dt * (float)(steps ? steps : 1);
            float accf[3], yaw = 0.0f;
            for (int k = 0; k < 3; k++)                       /* (over 3 frames, as the bounces' inertia) */
                accf[k] = (move[k] - st->move_prev[k] + st->acc_hist[0][k] + st->acc_hist[1][k]) / 3.0f;
            if (sdt > 0.0f) yaw = atan2f(-rd[2], rd[0]) * 57.29578f / sdt;   /* (deg/s, left positive) */
            if (sdt > 0.05f) sdt = 0.05f;
            float fdt = steps ? dt : sdt;
            if (fdt > 0.0f && sdt > 0.0f) {
                float a2[3] = {accf[0] * (sdt / fdt) * (sdt / fdt), accf[1] * (sdt / fdt) * (sdt / fdt), accf[2] * (sdt / fdt) * (sdt / fdt)};
                body_layer(m, st, pal, a2, yaw, sdt, reset);
            } else body_layer(m, st, pal, accf, 0.0f, 0.0f, reset);
        }
    }
    if (phx && (m->phx_flags & 4))                        /* ('PHX2' flag 4, 2026-11-26 - the user: "the hair
                                                              shouldn't be tied to clip animations"): her hair bones
                                                              (game bones 20-23, which her clips aim) ride with her
                                                              head instead - the hair's base fixed on it, the twin-
                                                              tails hanging by their physics alone */
        for (int b = 20; b <= 23; b++) {
            const float* H = pal + 16 * 14;
            if (!m->has_hair_rel) { memcpy(pal + 16 * b, H, 16 * sizeof(float)); continue; }
            /* (R7, 2026-11-27: the head's matrix x the hair bone's fixed place on it - 'HAR1', the clips' average
               aim (they hold it within 1 deg, at most 8): the standing pose's (v1) sent the twin-tails through her
               chest / pelvis / right forearm most of the time she rode. Row vectors: M = REL x H) */
            const float* R = m->hair_rel[b - 20];
            float o[16];
            for (int i = 0; i < 4; i++)
                for (int k = 0; k < 3; k++)
                    o[4 * i + k] = R[4 * i] * H[k] + R[4 * i + 1] * H[4 + k] + R[4 * i + 2] * H[8 + k] + R[4 * i + 3] * H[12 + k];
            for (int i = 0; i < 4; i++) o[4 * i + 3] = H[4 * i + 3];
            memcpy(pal + 16 * b, o, sizeof o);
        }
    for (u32 i = 0; i < n; i++) {                          /* the poses (after the body layer) */
        const NModelPhys* b = &m->phys[i];
        m_apply(pal + 16 * game[i], b->jpos, pose[i]);
        float tp[3] = {b->jpos[0] + b->tip[0], b->jpos[1] + b->tip[1], b->jpos[2] + b->tip[2]};
        m_apply(pal + 16 * game[i], tp, tpose[i]);
    }
    float capmid[64][3];                                   /* the capsules' middles now (their movement: leg drag) */
    u32 nc = m->ncaps < 64 ? m->ncaps : 64;
    for (u32 c = 0; c < nc; c++) {
        float A[3], B[3];
        m_apply(pal + 16 * m->caps[c].bone, m->caps[c].a, A); m_apply(pal + 16 * m->caps[c].bone, m->caps[c].b, B);
        for (int k = 0; k < 3; k++) capmid[c][k] = 0.5f * (A[k] + B[k]);
    }
    if (reset) {
        for (u32 i = 0; i < n; i++)
            for (int k = 0; k < 3; k++) { st->loc[i][k] = st->prev[i][k] = pose[i][k]; st->tloc[i][k] = st->tprev[i][k] = tpose[i][k]; }
        st->init = !g_phys_off; st->model = id; st->dt_old = dt > 0 ? dt : 1.0f / 60;
        memset(st->move_prev, 0, sizeof st->move_prev);
        memset(st->rip, 0, sizeof st->rip); memset(st->ripv, 0, sizeof st->ripv);
        memset(st->acc_hist, 0, sizeof st->acc_hist);
        st->time = 0.0f;
        for (u32 i = 0; i < n; i++) {                          /* (R6 weight: the stance's tilt at the reset) */
            const NModelPhys* b_ = &m->phys[i];
            const float* L_ = pal + 16 * game[i];
            float ul_ = v_len(L_ + 4);
            float up_[3] = {0, 1, 0};
            if (have_ltm) for (int r = 0; r < 3; r++) {
                float l2 = ltm[4 * r] * ltm[4 * r] + ltm[4 * r + 1] * ltm[4 * r + 1] + ltm[4 * r + 2] * ltm[4 * r + 2];
                up_[r] = l2 > 1e-12f ? ltm[4 * r + 1] / l2 : 0.0f;
            }
            float uu = v_len(up_);
            for (int k = 0; k < 3; k++) st->wbase[i][k] = ul_ > 1e-9f && uu > 1e-9f ? L_[4 + k] / ul_ - up_[k] / uu : 0.0f;
            (void)b_;
        }
    } else if (frame != st->frame) {
        u32 steps = frame - st->frame;
        float sdt = dt * (float)steps;
        if (sdt > 0.05f) sdt = 0.05f;
        /* 'PHX1': N smaller steps, the poses blended from last frame's, the movement and turn shared out */
        u32 N = phx ? m->substeps : 1;
        if (steps_env <= 0 && ps && (m->phx_flags & 8) && g_phys_fixed) {   /* (R10 2026-11-27: a fixed 1/720 s step
                                                                 - 240 Hz x 3, what she was tuned at - so the same
                                                                 physics at any frame rate: some air / flutter forces
                                                                 still swung the twin-tails 3x more at 60 Hz) */
            u32 nf = (u32)(sdt * 720.0f + 0.5f);
            nf = nf > 16 ? 16 : nf;
            if (nf > N) N = nf;
        }
        if (steps_env > 0) N = steps_env > 8 ? 8 : (u32)steps_env;
        else if (phx && (m->phx_flags & 2) && steps) {       /* (round 3 #45, 'PHX2' flag 2: twice the steps in a
                                                                 hard hit / landing - the body's change of speed over
                                                                 R3_HIT_G - so hair and skirt can't cross her in a step) */
            float fd = sdt / (float)steps, a3[3];
            for (int k = 0; k < 3; k++) a3[k] = (move[k] - st->move_prev[k] + st->acc_hist[0][k] + st->acc_hist[1][k]) / 3.0f;
            if (fd > 1e-5f && v_len(a3) / (fd * fd) > R3_HIT_G) N = N * 2 > 16 ? 16 : N * 2;
        }
        float hdt = sdt / (float)N, rds[9], mvs[3], acc[3], accs[3], upw[3];
        float Ff = 240.0f * sdt / (float)steps;            /* (a frame in 1/240 s) */
        float Fs = 240.0f * hdt;                           /* (a step in 1/240 s) */
        float fsc = ps ? (720.0f * hdt) * (720.0f * hdt) / 3.0f : 1.0f / (float)N;   /* a force's push a step */
        float isc = ps ? 3.0f / (float)N : 1.0f;           /* the change of speed's push (per-second: x 3 / N) */
        if (N > 1) rot_frac(rd, 1.0f / (float)N, rds); else memcpy(rds, rd, sizeof rds);
        for (int k = 0; k < 3; k++) {
            mvs[k] = move[k] / (float)N; acc[k] = move[k] - st->move_prev[k];
            accs[k] = ps ? (acc[k] + st->acc_hist[0][k] + st->acc_hist[1][k]) / 3.0f : acc[k];   /* (per-second:
                                                                 over 3 frames - a one-frame jolt of the kart that
                                                                 comes back the next is not a hit) */
        }
        for (int r = 0; r < 3; r++) {                              /* the world's up in the model's space */
            float l2 = ltm[4 * r] * ltm[4 * r] + ltm[4 * r + 1] * ltm[4 * r + 1] + ltm[4 * r + 2] * ltm[4 * r + 2];
            upw[r] = l2 > 1e-12f ? ltm[4 * r + 1] / l2 : 0.0f;
        }
        float spd = v_len(move) / (float)steps, mdir[3] = {0, 0, 0};
        if (spd > 1e-6f) for (int k = 0; k < 3; k++) mdir[k] = move[k] / (spd * (float)steps);   /* (backwards) */
        float spd_ref = ps ? spd / Ff : spd;
        float capmove[64][3];
        for (u32 c = 0; c < nc; c++)
            for (int k = 0; k < 3; k++) capmove[c][k] = (capmid[c][k] - st->capprev[c][k]) / (float)N;
        float deck_y = -1e30f;                                 /* the board's deck under her (her ankles' soles) */
        if (phx && (m->deck[0][1] != 0.0f || m->deck[1][1] != 0.0f)) {
            float d0[3], d1[3];
            m_apply(pal + 16 * 5, m->deck[0], d0); m_apply(pal + 16 * 9, m->deck[1], d1);
            deck_y = d0[1] < d1[1] ? d0[1] : d1[1];
        }
        const float* P2 = pal + 16 * 2;
        float dto = st->dt_old;
        /* round 3: the world's up (unit) in the model's space; her fall (#26): the body's own downward acceleration
           in units / s^2 (> 0 falling; its change of speed over 3 frames), for the weightless share */
        float upn[3], ul_ = v_len(upw), fall_g = 0.0f, fdt_ = sdt / (float)steps;
        for (int k = 0; k < 3; k++) upn[k] = ul_ > 1e-9f ? upw[k] / ul_ : (k == 1 ? 1.0f : 0.0f);
        if (fdt_ > 1e-5f) fall_g = v_dot(accs, upn) / (fdt_ * fdt_);
        {   /* (round 3 #41: the turn rate, eased, for the strands' twist round their twin-tail) */
            float yr = sdt > 0.0f ? atan2f(-rd[2], rd[0]) / sdt : 0.0f;
            yr = yr > 3.0f ? 3.0f : yr < -3.0f ? -3.0f : yr;
            st->twist += (yr - st->twist) * (1.0f - expf(-sdt / 0.3f));
        }
        float crouch_t = 0.0f;                                 /* (#44: her crouch 0..1, from the body layer) */
        if (m->has_body && m->body[25] > 1e-6f) { crouch_t = st->bd[0] / m->body[25]; crouch_t = crouch_t < 0 ? 0 : crouch_t > 1 ? 1 : crouch_t; }
        for (u32 s = 1; s <= N; s++) {
            float f = (float)s / (float)N;
            for (u32 i = 0; i < n; i++) {
                const NModelPhys* b = &m->phys[i];
                if (b->flags & 8) continue;                        /* BEND helper: no simulation */
                const NModelPhx* e = phx && m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
                float grav[3], pk[3], tk[3];
                m_lin(pal + 16 * game[i], b->gravity, grav);       /* the bone's own frame (bind space gravity) */
                for (int k = 0; k < 3; k++) {
                    pk[k] = N > 1 ? st->pose_prev[i][k] + (pose[i][k] - st->pose_prev[i][k]) * f : pose[i][k];
                    tk[k] = N > 1 ? st->tpose_prev[i][k] + (tpose[i][k] - st->tpose_prev[i][k]) * f : tpose[i][k];
                }
                float aQ[9], aP[3], aL[3];                         /* flag 16: the anchor's swing (its turn from
                                                                     its pose to where it is) carries the pose */
                int an = anchor[i];
                if (an >= 0 && child[an] >= 0) {
                    int c = child[an];
                    float pa[3], pc[3];
                    for (int k = 0; k < 3; k++) {
                        pa[k] = N > 1 ? st->pose_prev[an][k] + (pose[an][k] - st->pose_prev[an][k]) * f : pose[an][k];
                        pc[k] = N > 1 ? st->pose_prev[c][k] + (pose[c][k] - st->pose_prev[c][k]) * f : pose[c][k];
                    }
                    float d0[3] = {pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]};
                    float d1[3] = {st->loc[c][0] - st->loc[an][0], st->loc[c][1] - st->loc[an][1], st->loc[c][2] - st->loc[an][2]};
                    rot_between(d0, d1, aQ);
                    float dl1 = v_len(d1);
                    if (e && e->kind == 2 && e->p[24] != 0.0f && st->twist != 0.0f && dl1 > 1e-9f && cmax[chroot[i]] > 0) {
                        /* (round 3 #41: in a turn the strands swirl round their tail - a turn about its axis, x the
                           turn rate, growing to the tips; max 0.8 rad) */
                        float th = e->p[24] * st->twist * (float)depth[i] / (float)cmax[chroot[i]];
                        th = th > 0.8f ? 0.8f : th < -0.8f ? -0.8f : th;
                        float a_[3] = {d1[0] / dl1, d1[1] / dl1, d1[2] / dl1}, c_ = cosf(th), s_ = sinf(th), t_ = 1.0f - c_;
                        float Rt[9] = {c_ + t_ * a_[0] * a_[0], t_ * a_[0] * a_[1] - s_ * a_[2], t_ * a_[0] * a_[2] + s_ * a_[1],
                                       t_ * a_[0] * a_[1] + s_ * a_[2], c_ + t_ * a_[1] * a_[1], t_ * a_[1] * a_[2] - s_ * a_[0],
                                       t_ * a_[0] * a_[2] - s_ * a_[1], t_ * a_[1] * a_[2] + s_ * a_[0], c_ + t_ * a_[2] * a_[2]};
                        float Q2[9];
                        for (int r_ = 0; r_ < 3; r_++) for (int q_ = 0; q_ < 3; q_++)
                            Q2[3 * r_ + q_] = Rt[3 * r_] * aQ[q_] + Rt[3 * r_ + 1] * aQ[3 + q_] + Rt[3 * r_ + 2] * aQ[6 + q_];
                        memcpy(aQ, Q2, sizeof Q2);
                    }
                    memcpy(aP, pa, sizeof aP); memcpy(aL, st->loc[an], sizeof aL);
                    float v[3], d[3] = {pk[0] - aP[0], pk[1] - aP[1], pk[2] - aP[2]};
                    m3_mul_v(aQ, d, v);
                    for (int k = 0; k < 3; k++) pk[k] = aL[k] + v[k];
                } else an = -1;
                PhysExtra x;
                memset(&x, 0, sizeof x);
                x.air = 1.0f;
                x.keep = ps ? powf(1.0f - b->damping, Fs) : N > 1 ? powf(1.0f - b->damping, 1.0f / (float)N) : 1.0f - b->damping;
                if (ps && (m->phx_flags & 8)) x.href = 1.0f / 720.0f;   /* (R7: the pull the same at any rate) */
                x.shift = (const float (*)[3])st->shift_cur; x.pal0 = pal0; x.nphys = n;
                if (e && e->kind == 2) {                           /* a chain point: world gravity, flutter at speed */
                    float frac = cmax[chroot[i]] > 0 ? (float)depth[i] / (float)cmax[chroot[i]] : 0.0f;
                    float heavy = 1.0f + e->p[18] * frac;          /* (#35: the hem heavier) */
                    float wl_ = 0.0f;                              /* (#26: weightless share while she falls) */
                    if (e->p[21] > 0.0f && fall_g > 0.0f) { wl_ = e->p[21] * fall_g / R3_FALL_G; wl_ = wl_ > 1.0f ? 1.0f : wl_; }
                    if (e->p[18] == 0.0f && wl_ == 0.0f)
                        for (int k = 0; k < 3; k++) grav[k] -= e->p[0] * upw[k];
                    else
                        for (int k = 0; k < 3; k++) grav[k] -= e->p[0] * heavy * (1.0f - wl_) * upw[k];
                    x.segment = e->p[5] > 0.0f;
                    x.seg_soft = e->p[5] > 1.0f ? 1.0f : e->p[5];
                    float sf = e->p[3] > 0.0f ? spd_ref / e->p[3] : 0.0f; sf = sf > 1.0f ? 1.0f : sf; sf *= sf;
                    x.drag2 = e->p[17]; x.lie = e->p[23]; x.stiff_add = e->p[22] * sf;
                    if (e->p[18] > 0.0f) x.keep = powf(x.keep, 1.0f / heavy);   /* (heavier: keeps its swing) */
                    float t = ps ? st->time + f * sdt : ((float)frame - 1.0f + f) / 60.0f;
                    float g = 1.0f;
                    if (g_phys_nowind) sf = 0.0f;                  /* (F1 "No wind": flutter, gusts, lifts, sway off) */
                    if (e->p[9] > 0.0f && !g_phys_nowind) {        /* gusts: the air uneven, now and then stronger */
                        g = 1.0f + e->p[9] * (0.6f * sinf(6.2831853f * 0.31f * t + 0.7f) + 0.4f * sinf(6.2831853f * 0.73f * t + 1.3f + 0.05f * (float)i)
                                              + 0.3f * sinf(6.2831853f * 1.9f * t + 0.11f * (float)i));
                        g = g < 0.0f ? 0.0f : g;
                        x.air = g;
                    }
                    if (e->p[1] > 0.0f && e->p[3] > 0.0f) {
                        float w = 6.2831853f * e->p[2], ph = e->p[4] + 1.618f * (float)i;
                        float nz[3] = {sinf(w * t + ph), sinf(1.37f * w * t + 2.1f * ph + 1.0f), sinf(0.73f * w * t + 2.9f * ph + 2.0f)};
                        float al = v_dot(nz, mdir);
                        for (int k = 0; k < 3; k++) x.kick[k] += (nz[k] - al * mdir[k]) * e->p[1] * sf * g * fsc;
                    }
                    if (e->p[18] > 0.0f) x.air /= heavy;           /* (#35: the air moves the heavy hem less) */
                    if (e->p[19] > 0.0f && e->p[3] > 0.0f) {       /* (#37: a slow sway of the whole piece under
                                                                     the fast flutter - one phase for all its points) */
                        float w = 6.2831853f * 0.3f * (e->p[2] > 0.0f ? e->p[2] : 3.0f);
                        float nz[3] = {sinf(w * t + 0.4f), sinf(0.83f * w * t + 1.9f), sinf(0.61f * w * t + 3.1f)};
                        float al = v_dot(nz, mdir);
                        for (int k = 0; k < 3; k++) x.kick[k] += (nz[k] - al * mdir[k]) * e->p[19] * sf * g * fsc;
                    }
                    if (e->p[10] > 0.0f && spd > 1e-6f) {          /* behind her the air lifts it (the skirt's back) */
                        float rh[3] = {pk[0] - P2[12], pk[1] - P2[13], pk[2] - P2[14]}, u = v_dot(rh, upw), rl;
                        for (int k = 0; k < 3; k++) rh[k] -= u * upw[k];
                        rl = v_len(rh);
                        float behind = rl > 1e-6f ? v_dot(rh, mdir) / rl : 0.0f;
                        if (behind > 0.0f) for (int k = 0; k < 3; k++) x.kick[k] += upw[k] * e->p[10] * sf * g * behind * fsc;
                    }
                    if (e->p[11] > 0.0f && s == 1)                 /* the body's change of speed (hits, landings) */
                        for (int k = 0; k < 3; k++) x.kick[k] += accs[k] * e->p[11] * isc;
                    if (e->p[12] > 0.0f && deck_y > -1e29f && !g_phys_nowind) {   /* the hoverboard's air: up, near the deck */
                        float h = pk[1] - deck_y, w = 1.0f - h / 0.6f;
                        if (w > 0.0f) x.kick[1] += e->p[12] * (w > 1.0f ? 1.0f : w) * fsc;
                    }
                    x.fric = e->p[8] > 0.0f ? (ps ? 1.0f - powf(1.0f - (e->p[8] > 0.99f ? 0.99f : e->p[8]), Fs) : e->p[8]) : 0.0f;
                    x.drag = e->p[13];
                    x.capmove = (const float (*)[3])capmove;
                }
                if (b->flags & 1) {                                /* root: at its pose */
                    for (int k = 0; k < 3; k++) { st->prev[i][k] = st->loc[i][k]; st->loc[i][k] = pk[k]; }
                } else {
                    int p = b->parent - pal0;
                    float pp[3];
                    for (int k = 0; k < 3; k++) pp[k] = N > 1 ? st->pose_prev[p][k] + (pose[p][k] - st->pose_prev[p][k]) * f : pose[p][k];
                    if (an >= 0) {                                 /* (the parent's pose carried the same way) */
                        float v[3], d[3] = {pp[0] - aP[0], pp[1] - aP[1], pp[2] - aP[2]};
                        m3_mul_v(aQ, d, v);
                        for (int k = 0; k < 3; k++) pp[k] = aL[k] + v[k];
                    }
                    float bl = sqrtf((pk[0] - pp[0]) * (pk[0] - pp[0]) + (pk[1] - pp[1]) * (pk[1] - pp[1]) + (pk[2] - pp[2]) * (pk[2] - pp[2]));
                    if (e && e->kind == 2 && (e->p[14] != 0.0f || e->p[15] != 0.0f || e->p[16] != 0.0f)) {
                        m_lin(pal + 16 * game[i], &e->p[14], x.pk_off);   /* (a rest offset: the pose bone's axes) */
                        for (int k = 0; k < 3; k++) x.pk_off[k] *= bl;
                    }
                    if (e && e->kind == 2 && e->p[25] > 0.0f && an < 0 && !(m->phys[p].flags & 1)) {
                        /* (2026-11-26 'bend': the user could not get the twin-tails natural - each segment's rest
                           direction was absolute, so with soft settings the lower segments were pulled back to it as
                           the upper ones swung: a zig-zag. With bend its rest direction turns with its parent
                           segment (that segment's turn from its pose, x bend): the chain keeps its curve and swings
                           as one strand) */
                        int q = m->phys[p].parent - pal0;
                        if (q >= 0 && q < p) {
                            float pq[3], d0[3], d1[3], R[9], R2[9], v[3], dd[3];
                            for (int k = 0; k < 3; k++) {
                                pq[k] = N > 1 ? st->pose_prev[q][k] + (pose[q][k] - st->pose_prev[q][k]) * f : pose[q][k];
                                d0[k] = pp[k] - pq[k]; d1[k] = st->loc[p][k] - st->loc[q][k]; dd[k] = pk[k] - pp[k];
                            }
                            rot_between(d0, d1, R);
                            if (e->p[25] < 1.0f) { rot_frac(R, e->p[25], R2); memcpy(R, R2, sizeof R); }
                            m3_mul_v(R, dd, v);
                            for (int k = 0; k < 3; k++) pk[k] = pp[k] + v[k];
                        }
                    }
                    phys_point(m, b, pal, st->loc[i], st->prev[i], st->loc[p], pk, pp, mvs, rds, grav, hdt, dto, &x);
                    if (e && e->kind == 2 && e->p[6] > 0.0f && e->p[7] > 0.0f) {   /* chains of other groups (her two
                                                                     twin-tails) kept apart: out of their segments */
                        float* l = st->loc[i];
                        for (u32 j = 0; j < n; j++) {
                            const NModelPhx* ej = m->phx_of[j] >= 0 ? &m->phx[m->phx_of[j]] : NULL;
                            if (!ej || ej->kind != 2 || ej->p[6] <= 0.0f || ej->p[6] == e->p[6] || (m->phys[j].flags & 1)) continue;
                            int pj = m->phys[j].parent - pal0;
                            if (pj < 0 || pj >= (int)n) continue;
                            const float *A = st->loc[pj], *B = st->loc[j];
                            float ab[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, al[3] = {l[0] - A[0], l[1] - A[1], l[2] - A[2]};
                            float e2 = v_dot(ab, ab), t = e2 > 1e-12f ? v_dot(al, ab) / e2 : 0.0f;
                            t = t < 0 ? 0 : t > 1 ? 1 : t;
                            float q[3] = {A[0] + ab[0] * t, A[1] + ab[1] * t, A[2] + ab[2] * t}, dq[3] = {l[0] - q[0], l[1] - q[1], l[2] - q[2]};
                            float d = v_len(dq), R = e->p[7] + ej->p[7];
                            if (d < R && d > 1e-9f) for (int k = 0; k < 3; k++) l[k] = q[k] + dq[k] / d * (d + (R - d) * 0.5f);
                        }
                        float dl[3] = {l[0] - st->loc[p][0], l[1] - st->loc[p][1], l[2] - st->loc[p][2]}, ll = v_len(dl);
                        if (ll > 1e-9f && bl > 1e-9f) for (int k = 0; k < 3; k++) l[k] = st->loc[p][k] + dl[k] / ll * bl;
                    }
                }
                if (b->flags & 2) {
                    memset(x.kick, 0, sizeof x.kick);
                    memset(x.pk_off, 0, sizeof x.pk_off);
                    float axes[9];
                    if (e && e->kind == 1) {                       /* a SHIFT bounce: stiffness by axis, inertia */
                        const float* L = pal + 16 * game[i];
                        float side = b->jpos[0] > 0.0f ? 1.0f : -1.0f;
                        float sm = (1.0f + e->p[16] * side) * (1.0f + e->p[17] * crouch_t);   /* (#43 the sides a
                                                                     little different, #44 tense in a crouch) */
                        for (int j = 0; j < 3; j++) {
                            float ll = v_len(L + 4 * j);
                            for (int k = 0; k < 3; k++) axes[3 * j + k] = ll > 1e-9f ? L[4 * j + k] / ll : 0.0f;
                            x.axm[j] = e->p[j] > 0.0f ? e->p[j] : 1.0f;
                            if (sm != 1.0f) x.axm[j] *= sm;
                        }
                        x.ax = axes;
                        if (s == 1 && e->p[3] > 0.0f) {            /* the body's change of speed, capped (one-frame
                                                                     jolts of the kart come back the next frame) */
                            float a[3] = {accs[0], accs[1], accs[2]}, al = v_len(a), cap = e->p[4] * (ps ? Ff * Ff : 1.0f);
                            if (e->p[12] > 0.0f && e->p[4] > 0.0f && al > 1e-12f) {   /* (#48: a soft limit) */
                                float sl_ = soft_lim(al, cap, e->p[12]);
                                for (int k = 0; k < 3; k++) a[k] *= sl_ / al;
                            } else if (e->p[4] > 0.0f && al > cap) for (int k = 0; k < 3; k++) a[k] *= cap / al;
                            for (int k = 0; k < 3; k++) x.kick[k] = a[k] * e->p[3] * isc;
                        }
                        if (e->p[18] > 0.0f) {                     /* (#51: its weight pulls along the world's down,
                                                                     not her body's: she leans, it shifts) */
                            float gl = v_len(grav);
                            for (int k = 0; k < 3; k++) grav[k] += (-upn[k] * gl - grav[k]) * (e->p[18] > 1.0f ? 1.0f : e->p[18]);
                        }
                        if (e->p[23] > 0.0f) {                     /* (R6 'weight', units/s^2: gravity on the
                                                                     tilt only - the mesh's rest shape has her standing
                                                                     sag, so the pull is the world's down less her chest
                                                                     bone's down: leaning, rocking, turning shift it) */
                            float ul2 = v_len(L + 4);              /* (v2: on the CHANGE of tilt only - its
                                                                     mean over ~1.5 s is her riding stance, which
                                                                     the mesh's shape keeps; v1 drooped her bust
                                                                     all the time she rode leaning) */
                            if (ul2 > 1e-9f) {
                                float* wb = st->wbase[i], a_ = s == 1 ? 1.0f - expf(-sdt / 1.5f) : 0.0f;
                                for (int k = 0; k < 3; k++) {
                                    float dv = L[4 + k] / ul2 - upn[k];
                                    wb[k] += (dv - wb[k]) * a_;
                                    grav[k] += e->p[23] * (dv - wb[k]);
                                }
                            }
                        }
                        if (e->p[21] > 0.0f) {                     /* (R6: a real spring - its own frequency
                                                                     (Hz) and damping ratio, any frame rate) */
                            x.spring_w = 6.2831853f * e->p[21];
                            x.keep = expf(-2.0f * (e->p[22] > 0.0f ? e->p[22] : 0.3f) * x.spring_w * hdt);
                        }
                        if (e->p[19] > 0.0f && partner[i] >= 0)    /* (#52: the thigh's bounce carries into it) */
                            for (int k = 0; k < 3; k++) x.pk_off[k] = st->shift_cur[partner[i]][k] * e->p[19];
                    }
                    phys_point(m, b, pal, st->tloc[i], st->tprev[i], st->loc[i], tk, pk, mvs, rds, grav, hdt, dto, &x);
                }
            }
            if (phx) {                                             /* round 3 #34: the skirt as one sheet - each
                                                                     point eased towards its pose distance from its
                                                                     neighbours in the next chains, then its bone
                                                                     lengths kept (root to tip) */
                bool did = false;
                for (u32 i = 0; i < n; i++) {
                    const NModelPhx* e = m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
                    if (!e || e->kind != 2 || e->p[20] <= 0.0f) continue;
                    float w = e->p[20] > 1.0f ? 1.0f : e->p[20];
                    for (int side = 0; side < 2; side++) {
                        int j = nb[i][side];
                        if (j < 0) continue;
                        float d[3], pd[3];
                        for (int k = 0; k < 3; k++) { d[k] = st->loc[j][k] - st->loc[i][k]; pd[k] = pose[j][k] - pose[i][k]; }
                        float dl = v_len(d), rest = v_len(pd);
                        if (dl < 1e-9f) continue;
                        float c = (dl - rest) / dl * 0.25f * w;        /* (a quarter each way: the pair is seen twice) */
                        for (int k = 0; k < 3; k++) { st->loc[i][k] += d[k] * c; st->loc[j][k] -= d[k] * c; }
                        did = true;
                    }
                }
                if (did)
                    for (u32 i = 0; i < n; i++) {
                        const NModelPhx* e = m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
                        if (!e || e->kind != 2 || (int)(e->p[30] + 0.5f) != 6 || (m->phys[i].flags & 1)) continue;
                        int p = m->phys[i].parent - pal0;
                        if (p < 0 || p >= (int)i) continue;
                        float d[3], pd[3];
                        for (int k = 0; k < 3; k++) { d[k] = st->loc[i][k] - st->loc[p][k]; pd[k] = pose[i][k] - pose[p][k]; }
                        float dl = v_len(d), bl = v_len(pd);
                        if (dl > 1e-9f) for (int k = 0; k < 3; k++) st->loc[i][k] = st->loc[p][k] + d[k] / dl * bl;
                    }
            }
            dto = hdt;
        }
        st->dt_old = hdt;
        st->time += sdt;
        if (phx) {                                             /* (round 3 #38: the skirt's flare - each skirt point's
                                                                 swing out from where its pose would hang it below its
                                                                 parent, along the way out from the skirt's middle (its
                                                                 roots' mean, across the world's up), as an angle; the
                                                                 mean of all: the flutes' fold layer, stretch 251) */
            float cen[3] = {0, 0, 0}, sum = 0.0f;
            int nr = 0, np_ = 0;
            for (u32 i = 0; i < n; i++) {
                const NModelPhx* e = m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
                if (e && e->kind == 2 && (int)(e->p[30] + 0.5f) == 6 && (m->phys[i].flags & 1)) {
                    for (int k = 0; k < 3; k++) cen[k] += pose[i][k];
                    nr++;
                }
            }
            if (nr) {
                for (int k = 0; k < 3; k++) cen[k] /= (float)nr;
                for (u32 i = 0; i < n; i++) {
                    const NModelPhx* e = m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
                    if (!e || e->kind != 2 || (int)(e->p[30] + 0.5f) != 6 || (m->phys[i].flags & 1)) continue;
                    int p = m->phys[i].parent - pal0;
                    if (p < 0 || p >= (int)i) continue;
                    float seg[3], rad[3], off[3];
                    for (int k = 0; k < 3; k++) { seg[k] = pose[i][k] - pose[p][k]; rad[k] = pose[i][k] - cen[k]; }
                    float u_ = v_dot(rad, upn);
                    for (int k = 0; k < 3; k++) rad[k] -= u_ * upn[k];
                    float rl = v_len(rad), sl = v_len(seg);
                    if (rl < 1e-6f || sl < 1e-6f) continue;
                    for (int k = 0; k < 3; k++) off[k] = st->loc[i][k] - (st->loc[p][k] + seg[k]);
                    sum += atan2f(v_dot(off, rad) / rl, sl) * 57.29578f;
                    np_++;
                }
            }
            st->flare = np_ ? sum / (float)np_ : 0.0f;
        }
        for (u32 c = 0; c < m->nfch && c < 64; c++)            /* her breath (fold channel 253): exertion follows
                                                                 the speed (3 s), the rate between rest[0] / [1] */
            if (m->fch[c].stretch == 253) {
                float ex = spd_ref / 0.25f; ex = ex > 1.0f ? 1.0f : ex;
                st->exert += (ex - st->exert) * (1.0f - expf(-sdt / 3.0f));
                float hz = m->fch[c].rest[0] + (m->fch[c].rest[1] - m->fch[c].rest[0]) * st->exert;
                st->breath = fmodf(st->breath + 6.2831853f * hz * sdt, 6.2831853f);
                break;
            }
        for (u32 c = 0; c < m->nfch && c < 64; c++)            /* (R15, the user: "We can do the blinking too") her
                                                                 blink (fold channel 246): every 2-6 s (a quick second
                                                                 one 1 time in 5), closing in 0.07 s, shut 0.03 s,
                                                                 opening in 0.12 s; a hard hit (4x R3_HIT_G) makes her
                                                                 blink at once (a flinch) */
            if (m->fch[c].stretch == 246) {
                if (st->blink_rng == 0) { st->blink_rng = 0x9E3779B9u ^ (u32)(uintptr_t)st; st->blink_t = 1.5f; st->blink_s = -1.0f; st->face_ev = -1; }
                float fd_ = steps ? sdt / (float)steps : sdt, a3_[3];
                for (int k = 0; k < 3; k++) a3_[k] = (acc[k] + st->acc_hist[0][k] + st->acc_hist[1][k]) / 3.0f;
                bool hit = fd_ > 1e-5f && v_len(a3_) / (fd_ * fd_) > 4.0f * R3_HIT_G;
                if (st->blink_s < 0.0f) {
                    st->blink_t -= sdt;
                    if (st->blink_t <= 0.0f || (hit && st->blink_t > 0.3f)) st->blink_s = 0.0f;
                }
                if (st->blink_s >= 0.0f) {
                    float b = st->blink_s, w_;
                    if (b < 0.07f) { float u = b / 0.07f; w_ = u * u * (3 - 2 * u); }
                    else if (b < 0.10f) w_ = 1.0f;
                    else if (b < 0.22f) { float u = (b - 0.10f) / 0.12f; w_ = 1.0f - u * u * (3 - 2 * u); }
                    else {
                        w_ = 0.0f; st->blink_s = -1.0f;
                        st->blink_rng = st->blink_rng * 1664525u + 1013904223u;
                        float r1 = (float)(st->blink_rng >> 8) / 16777216.0f;
                        st->blink_rng = st->blink_rng * 1664525u + 1013904223u;
                        float r2 = (float)(st->blink_rng >> 8) / 16777216.0f;
                        st->blink_t = r2 < 0.2f ? 0.12f : 2.0f + 4.0f * r1;
                    }
                    if (st->blink_s >= 0.0f) st->blink_s += sdt;
                    st->blink_w = w_;
                } else st->blink_w = 0.0f;
                {   /* (R16) squinting against the wind: from half her top speed (spd_ref 0.125 units a 1/240 s) to
                       full, the lids come down to 28%, easing in / out over ~0.5 s */
                    float sp = (spd_ref / 0.25f - 0.5f) / 0.5f; sp = sp < 0 ? 0 : sp > 1 ? 1 : sp;
                    st->squint += (0.28f * sp * sp * (3 - 2 * sp) - st->squint) * (1.0f - expf(-sdt / 0.5f));
                }
                if (m->exp_n) {                                      /* (R18) her auto reactions: a hard hit -> wince
                                                                         (0.7 s); in the air over 0.35 s -> air (while
                                                                         up); landing after 0.5 s up -> happy (1 s); a
                                                                         speed jump of 20% over her 2 s mean -> boost
                                                                         (1.5 s). Priority hit > landing > air > boost */
                    float ksp = 0.0f; int air = kart_air(ltm + 12, &ksp);
                    if (st->face_t > 0.0f) { st->face_t -= sdt; if (st->face_t <= 0.0f) st->face_ev = -1; }
                    if (air == 1) st->air_t += sdt;
                    else if (air == 0) {
                        if (st->air_t > 0.5f && (st->face_ev < 0 || st->face_ev >= 1)) { st->face_ev = 2; st->face_t = 1.0f; st->face_cd = 3.0f; }
                        else if (st->face_ev == 1) st->face_ev = -1;
                        st->air_t = 0.0f;
                    }
                    /* (a big hit only - 12x R3_HIT_G, ~ the top 0.5%: riding's bumps made her wince 2/3 of the time -
                       and 3 s calm between reactions; the air face keeps going while she's up) */
                    float fd2 = steps ? sdt / (float)steps : sdt, a3b[3];
                    for (int k = 0; k < 3; k++) a3b[k] = (acc[k] + st->acc_hist[0][k] + st->acc_hist[1][k]) / 3.0f;
                    bool big = fd2 > 1e-5f && v_len(a3b) / (fd2 * fd2) > 12.0f * R3_HIT_G;
                    if (st->face_ev < 0 && st->face_cd > 0.0f) st->face_cd -= sdt;
                    bool calm = st->face_ev < 0 && st->face_cd <= 0.0f;
                    if (big && (calm || st->face_ev == 1 || st->face_ev == 3)) { st->face_ev = 0; st->face_t = 0.7f; st->face_cd = 3.0f; }
                    else if (st->air_t > 0.35f && (calm || st->face_ev == 3)) { st->face_ev = 1; st->face_t = 0.2f; st->face_cd = 3.0f; }
                    else if (st->face_ev == 1 && st->air_t > 0.35f) st->face_t = 0.2f;
                    else if (ksp > 1e-3f && st->spd_avg > 1e-3f && ksp > 1.25f * st->spd_avg && calm) { st->face_ev = 3; st->face_t = 1.5f; st->face_cd = 3.0f; }
                    st->spd_avg += (ksp - st->spd_avg) * (1.0f - expf(-sdt / 2.0f));
                    g_face_ev_now = st->face_ev;
                }
                break;
            }
        memcpy(st->acc_hist[1], st->acc_hist[0], sizeof st->acc_hist[0]);
        memcpy(st->acc_hist[0], acc, sizeof acc);
    }
    if (reset || frame != st->frame) {                             /* (this frame's poses: the next one blends from them) */
        memcpy(st->pose_prev, pose, sizeof(float) * 3 * n); memcpy(st->tpose_prev, tpose, sizeof(float) * 3 * n);
        memcpy(st->move_prev, move, sizeof move);
        memcpy(st->capprev, capmid, sizeof(float) * 3 * nc);
        st->frame_dt = (reset ? dt : dt * (float)(frame - st->frame));
    }
    st->frame = frame;
    memcpy(st->ltm, ltm, sizeof st->ltm);
    /* the palette entries */
    bool new_frame = frame != st->shift_frame;
    const bool ps_pal = phx && (m->phx_flags & 1);
    const float Fp = 240.0f * (st->frame_dt > 0.0f ? st->frame_dt : 1.0f / 240.0f);   /* (this frame in 1/240 s) */
    if (reset) memset(st->push_off, 0, sizeof st->push_off);
    if (frame != st->shift_frame) {                     /* a new frame: this one's SHIFT offsets become the previous */
        memcpy(st->shift_prev, st->shift_cur, sizeof st->shift_prev);
        st->shift_frame = frame;
    }
    for (u32 i = 0; i < n; i++) {
        const NModelPhys* b = &m->phys[i];
        if (b->flags & 8) {                                      /* BEND helper: from the game bones only */
            if (b->parent < 256 && b->mask < 256 && b->pal != b->parent && b->pal != b->mask)
                bend_helper(pal + 16 * b->parent, pal + 16 * b->mask, b, pal + 16 * b->pal);
            continue;
        }
        const float* L = pal + 16 * game[i];
        float q[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        if (nchild[i] == 1) {
            const float *ck = NULL, *cp = NULL;
            if (child[i] == -2) { ck = st->tloc[i]; cp = tpose[i]; }
            else if (child[i] >= 0) { ck = st->loc[child[i]]; cp = pose[child[i]]; }
            if (ck) {
                float pv[3] = {cp[0] - pose[i][0], cp[1] - pose[i][1], cp[2] - pose[i][2]};
                float sv[3] = {ck[0] - st->loc[i][0], ck[1] - st->loc[i][1], ck[2] - st->loc[i][2]};
                rot_between(pv, sv, q);
            }
        }
        float* o = pal + 16 * b->pal;
        if ((b->flags & 6) == 6) {
            /* SHIFT: the bone keeps its game bone's orientation and moves by the dummy tip's offset x gain (a
               bounce, not a turn about a pivot just behind the surface) */
            memcpy(o, L, 16 * sizeof(float));
            float sh[3];
            for (int k = 0; k < 3; k++) sh[k] = (st->tloc[i][k] - tpose[i][k]) * b->gain;
            const NModelPhx* e1 = phx && m->phx_of[i] >= 0 && m->phx[m->phx_of[i]].kind == 1 ? &m->phx[m->phx_of[i]] : NULL;
            float soft = e1 ? e1->p[12] : 0.0f;              /* (round 3 #48: the caps soft) */
            if (e1 && e1->p[13] > 0.0f && e1->p[14] > 0.0f) {   /* (#50: the aftershock - a quicker, smaller spring
                                                                 kicked by the body's change of speed, settling after
                                                                 the main bounce; in pieces of at most 1/240 s) */
                float* a = st->aft[i]; float* av = st->aftv[i];
                if (reset) { memset(a, 0, 3 * sizeof(float)); memset(av, 0, 3 * sizeof(float)); }
                else if (new_frame && st->frame_dt > 1e-5f) {
                    float fdt = st->frame_dt, side = b->jpos[0] > 0.0f ? 1.0f : -1.0f;
                    float w = 6.2831853f * e1->p[14] * (1.0f + 0.5f * e1->p[16] * side), z = e1->p[15];
                    for (int k = 0; k < 3; k++) av[k] += st->acc_hist[0][k] / fdt * e1->p[13];
                    int np = (int)ceilf(fdt * 240.0f - 1e-3f); np = np < 1 ? 1 : np > 16 ? 16 : np;
                    float h = fdt / (float)np;
                    for (int q_ = 0; q_ < np; q_++)
                        for (int k = 0; k < 3; k++) { av[k] += (-w * w * a[k] - 2.0f * z * w * av[k]) * h; a[k] += av[k] * h; }
                    float al = v_len(a), lim = b->radius > 0.0f ? b->radius * 0.5f : 0.01f;
                    if (al > lim) for (int k = 0; k < 3; k++) { a[k] *= lim / al; av[k] *= 0.5f; }
                    if (e1->p[24] > 0.0f) {                  /* (R11 2026-11-27, the user: "the aftershock could look
                                                                 like a small shockwave on buttocks"): a ripple running
                                                                 out over the cheek while the aftershock lasts - its
                                                                 strength the aftershock's size (p26 = the share of its
                                                                 limit for full; held, fading over p25 s), its phase
                                                                 running at p24 Hz (fold driver 249 -> palette entry 249, the shader
                                                                 makes the wave) */
                        float e_ = v_len(a) / (lim * (e1->p[26] > 0.0f ? e1->p[26] : 0.6f));
                        e_ = (e_ - e1->p[27]) / (1.0f - (e1->p[27] < 0.95f ? e1->p[27] : 0.95f));   /* (p27: a floor -
                                                                 riding's own small aftershock makes no wave) */
                        e_ = e_ < 0.0f ? 0.0f : e_ > 1.0f ? 1.0f : e_;
                        float hold = st->rip_env[i] * expf(-fdt / (e1->p[25] > 0.0f ? e1->p[25] : 0.15f));
                        if (e_ > hold + 0.15f || st->rip_dir[i] == 0.0f) {   /* (R12, the user: "shouldn't it come from
                                                                 top to bottom or the other way around when her
                                                                 buttocks slam up or down?") a new hit: the wave runs
                                                                 the way the aftershock threw the cheek - down the
                                                                 cheek when it slammed down, up when it slammed up -
                                                                 starting from that edge */
                            float ul_ = v_len(L + 4), au = ul_ > 1e-9f ? v_dot(a, L + 4) / ul_ : 0.0f;
                            st->rip_dir[i] = au < 0.0f ? 1.0f : -1.0f;
                            if (e_ > hold + 0.15f) st->rip_ph[i] = 0.0f;
                        }
                        st->rip_env[i] = e_ > hold ? e_ : hold;
                        st->rip_ph[i] += 6.2831853f * e1->p[24] * fdt;    /* (R12: the front stops past the far
                                                                 edge - 8 wavelengths - until the next hit) */
                        if (st->rip_ph[i] > 6.2831853f * 8.0f) st->rip_ph[i] = 6.2831853f * 8.0f;
                    }
                }
                if (reset) { st->rip_env[i] = 0.0f; st->rip_ph[i] = 0.0f; st->rip_dir[i] = 0.0f; }
                for (int k = 0; k < 3; k++) sh[k] += a[k];
            }
            float ul = v_len(L + 4);                         /* upwards (the game bone's up axis) at most `radius` */
            if (b->radius > 0 && ul > 1e-9f) {
                float u[3] = {L[4] / ul, L[5] / ul, L[6] / ul}, up = v_dot(sh, u);
                if (soft > 0.0f) { if (up > 0.0f) { float c = soft_lim(up, b->radius, soft); for (int k = 0; k < 3; k++) sh[k] -= u[k] * (up - c); } }
                else if (up > b->radius) for (int k = 0; k < 3; k++) sh[k] -= u[k] * (up - b->radius);
            }
            if (b->down > 0 && ul > 1e-9f) {                  /* downwards at most `down` */
                float u[3] = {L[4] / ul, L[5] / ul, L[6] / ul}, up = v_dot(sh, u);
                if (soft > 0.0f) { if (up < 0.0f) { float c = soft_lim(-up, b->down, soft); for (int k = 0; k < 3; k++) sh[k] -= u[k] * (up + c); } }
                else if (up < -b->down) for (int k = 0; k < 3; k++) sh[k] -= u[k] * (up + b->down);
            }
            if (m->npush && b->parent == 12) {               /* a breast (on the chest bone): her upper arm on its side
                                                                 pushes it aside ('PSH1' capsule; pad[0] = the breast's
                                                                 contact ball in mm, pad[1] = the share of the overlap
                                                                 of the overlap it gives way). Its own offset on top of
                                                                 the bounce, easing (0.4 a frame) to its target: away from
                                                                 the arm by that share of the overlap of the bounce-only
                                                                 position, towards the middle of her chest at most
                                                                 push_in, the rest x push_fwd forwards (the other side is
                                                                 there: the middle folded over); 0 when the arm is off */
                float sc = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]), c[3];
                float* po = st->push_off[i];
                if (new_frame && !reset) {
                    float tg[3] = {0, 0, 0};                  /* the target: away from the arm by share x the overlap of
                                                                 her natural (bounce-only) position, capped inwards */
                    m_apply(L, b->jpos, c);
                    for (int k = 0; k < 3; k++) c[k] += sh[k];
                    for (u32 cc = 0; cc < m->npush && cc < 2; cc++) {
                        const NModelCap* cp = &m->push[cc];
                        if (!cp->pad[0] || (cp->a[0] > 0.0f) != (b->jpos[0] > 0.0f)) continue;
                        float A[3], B[3], ab[3], d[3];
                        m_apply(pal + 16 * cp->bone, cp->a, A); m_apply(pal + 16 * cp->bone, cp->b, B);
                        for (int k = 0; k < 3; k++) ab[k] = B[k] - A[k];
                        float t = ((c[0] - A[0]) * ab[0] + (c[1] - A[1]) * ab[1] + (c[2] - A[2]) * ab[2]) / fmaxf(v_dot(ab, ab), 1e-12f);
                        t = t < 0 ? 0 : t > 1 ? 1 : t;
                        for (int k = 0; k < 3; k++) d[k] = c[k] - (A[k] + t * ab[k]);
                        float l = v_len(d), over = ((float)cp->pad[0] * 0.001f + cp->r) * sc - l;
                        if (over <= 0.0f || l < 1e-6f) continue;
                        float mv = (float)cp->pad[1] * 0.01f * over / l;
                        for (int k = 0; k < 3; k++) tg[k] += mv * d[k];
                    }
                    if (m->push_in > 0.0f && sc > 1e-9f) {
                        float s_ = b->jpos[0] > 0.0f ? -1.0f : 1.0f, in_[3], fw[3];
                        for (int k = 0; k < 3; k++) { in_[k] = s_ * L[k] / sc; fw[k] = L[8 + k] / sc; }
                        float x = v_dot(tg, in_), lim = m->push_in * sc;
                        if (x > lim) {
                            float ex = x - lim;
                            for (int k = 0; k < 3; k++) tg[k] += -ex * in_[k] + ex * m->push_fwd * fw[k];
                        }
                    }
                    float ease = ps_pal ? 1.0f - powf(0.6f, Fp) : 0.4f;
                    for (int k = 0; k < 3; k++) po[k] += (tg[k] - po[k]) * ease;   /* (eases there and back) */
                }
                for (int k = 0; k < 3; k++) sh[k] += po[k];
            }
            if (e1 && (e1->p[28] > 0.0f || e1->p[29] != 0.0f)) {                     /* (R12, the user: "cheeks should spread more on bounces
                                                                 ... redirect the bounce direction of the individual
                                                                 butt cheeks to the side when they reach max bounce"):
                                                                 each cheek also moves outwards (away from her middle,
                                                                 the parent's right axis x the side) by p28 x how far
                                                                 it is up or down - the most at the top and bottom of a
                                                                 bounce, none passing the rest (softened through it) */
                float ul_ = v_len(L + 4), sc_ = v_len(L);
                if (ul_ > 1e-9f && sc_ > 1e-9f) {
                    float up = v_dot(sh, L + 4) / ul_, u0 = (b->radius > 0.0f ? b->radius : 0.02f) * 0.15f;
                    float lat = e1->p[28] * up * up / (fabsf(up) + u0) + e1->p[29] * up;   /* (R13: p29 - out as it
                                                                 rises, in as it falls: a breast's figure-8) */
                    float side = b->jpos[0] > 0.0f ? 1.0f : -1.0f;
                    for (int k = 0; k < 3; k++) sh[k] += side * lat * L[k] / sc_;
                }
            }
            if (b->rate > 0) {                                /* at most `rate` a frame (the riding animation's jolts
                                                                 popped it a few cm in one frame) */
                float dl[3] = {sh[0] - st->shift_prev[i][0], sh[1] - st->shift_prev[i][1], sh[2] - st->shift_prev[i][2]};
                float nl = v_len(dl);
                float rate = b->rate * (ps_pal ? Fp : 1.0f);
                if (nl > rate && !reset) for (int k = 0; k < 3; k++) sh[k] = st->shift_prev[i][k] + dl[k] / nl * rate;
            }
            {   /* SNC_SHIFT_FORCE=<category>,<up>[,<forwards>] (tests, 2026-11-30: the bust's SHAPE at a fixed bounce):
                   a SHIFT bone of that 'PHX2' category (1 bust, 2 butt) moves by exactly this along its game bone's
                   up / at axes (model units), past every limit */
                static int fc = -2; static float fu, ff;
                if (fc == -2) {
                    const char* fe = getenv("SNC_SHIFT_FORCE"); fc = -1;
                    if (fe && *fe) { fc = atoi(fe); const char* c = strchr(fe, ','); fu = c ? strtof(c + 1, NULL) : 0.0f;
                                     c = c ? strchr(c + 1, ',') : NULL; ff = c ? strtof(c + 1, NULL) : 0.0f; }
                }
                if (fc > 0 && e1 && (int)(e1->p[30] + 0.5f) == fc) {
                    float u2 = v_len(L + 4), a2 = v_len(L + 8);
                    for (int k = 0; k < 3; k++) sh[k] = (u2 > 1e-9f ? L[4 + k] / u2 * fu : 0.0f) + (a2 > 1e-9f ? L[8 + k] / a2 * ff : 0.0f);
                }
            }
            memcpy(st->shift_cur[i], sh, sizeof sh);
            {   float ul_ = v_len(L + 4), up_ = ul_ > 1e-9f ? v_dot(sh, L + 4) / (ul_ * ul_) : 0.0f;   /* (bind units) */
                st->lift_up[i] = b->parent == 12 && up_ > 0.0f ? up_ : 0.0f; }
            for (int k = 0; k < 3; k++) o[12 + k] += sh[k];
            const NModelPhx* e = phx && m->phx_of[i] >= 0 ? &m->phx[m->phx_of[i]] : NULL;
            if (e && e->kind == 1) {
                /* 'PHX1' (custom character, 2026-11-26): a ripple - a second spring chasing the bounce, a step a frame - and the
                   breast / buttock tilting towards where the ripple lags (its front follows through, about the bone's
                   base) and squashing along the parent's up as it bounces (up: shorter and wider, down: longer;
                   the volume kept), about a point along the tip */
                float* rp = st->rip[i]; float* rv = st->ripv[i];
                if (reset) { memcpy(rp, sh, sizeof sh); memset(rv, 0, 3 * sizeof(float)); }
                else if (new_frame && e->p[5] > 0.0f) {
                    /* (per-second: in pieces of at most 1/240 s; the spring x piece^2, the damping ^ piece) */
                    int np = ps_pal ? (int)ceilf(Fp - 1e-3f) : 1;
                    np = np < 1 ? 1 : np > 16 ? 16 : np;
                    float fp = ps_pal ? Fp / (float)np : 1.0f, kk = e->p[5] * fp * fp, kd = ps_pal ? powf(1.0f - e->p[6], fp) : 1.0f - e->p[6];
                    for (int q_ = 0; q_ < np; q_++)
                        for (int k = 0; k < 3; k++) { rv[k] = rv[k] * kd + (sh[k] - rp[k]) * kk; rp[k] += rv[k]; }
                }
                float td[3], tl;
                m_lin(L, b->tip, td);
                tl = v_len(td);
                if (e->p[7] > 0.0f && e->p[5] > 0.0f && tl > 1e-9f) {
                    for (int k = 0; k < 3; k++) td[k] /= tl;
                    float lag[3] = {rp[0] - sh[0], rp[1] - sh[1], rp[2] - sh[2]}, al = v_dot(lag, td);
                    for (int k = 0; k < 3; k++) lag[k] -= al * td[k];
                    float ll = v_len(lag), ang = e->p[7] * ll;
                    if (e->p[8] > 0.0f && ang > e->p[8]) ang = e->p[8];
                    if (ang > 1e-5f && ll > 1e-9f) {
                        float a[3] = {td[1] * lag[2] - td[2] * lag[1], td[2] * lag[0] - td[0] * lag[2], td[0] * lag[1] - td[1] * lag[0]};
                        float an = v_len(a);
                        for (int k = 0; k < 3; k++) a[k] /= an;
                        float c = cosf(ang), s_ = sinf(ang), t = 1.0f - c;
                        float R[9] = {c + t * a[0] * a[0],        t * a[0] * a[1] - s_ * a[2], t * a[0] * a[2] + s_ * a[1],
                                      t * a[0] * a[1] + s_ * a[2], c + t * a[1] * a[1],        t * a[1] * a[2] - s_ * a[0],
                                      t * a[0] * a[2] - s_ * a[1], t * a[1] * a[2] + s_ * a[0], c + t * a[2] * a[2]};
                        float P[3], v[3];
                        m_apply(L, b->jpos, P);
                        for (int k = 0; k < 3; k++) P[k] += sh[k];
                        for (int col = 0; col < 3; col++) {
                            m3_mul_v(R, o + 4 * col, v);
                            memcpy(o + 4 * col, v, sizeof v);
                        }
                        float d[3] = {o[12] - P[0], o[13] - P[1], o[14] - P[2]};
                        m3_mul_v(R, d, v);
                        for (int k = 0; k < 3; k++) o[12 + k] = P[k] + v[k];
                    }
                }
                if (e->p[20] > 0.0f && e->p[5] > 0.0f) {         /* (round 3 #49: follow-through - its outer part
                                                                     trails by the ripple's lag, growing from its base
                                                                     to its tip: a shear, A = I + f lag td^T / |tip|) */
                    float tdv[3], tll;
                    m_lin(L, b->tip, tdv);
                    tll = v_len(tdv);
                    if (tll > 1e-9f) {
                        float lag[3] = {rp[0] - sh[0], rp[1] - sh[1], rp[2] - sh[2]}, A[9], P[3], v[3];
                        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
                            A[3 * r + c] = (r == c ? 1.0f : 0.0f) + e->p[20] * lag[r] * tdv[c] / (tll * tll);
                        m_apply(L, b->jpos, P);
                        for (int k = 0; k < 3; k++) P[k] += sh[k];
                        for (int col = 0; col < 3; col++) { m3_mul_v(A, o + 4 * col, v); memcpy(o + 4 * col, v, sizeof v); }
                        float d[3] = {o[12] - P[0], o[13] - P[1], o[14] - P[2]};
                        m3_mul_v(A, d, v);
                        for (int k = 0; k < 3; k++) o[12 + k] = P[k] + v[k];
                    }
                }
                float ul = v_len(L + 4);
                const float* ly = g_bust_lift[0] > 0.5f && b->parent == 12 && ul > 1e-9f ? bust_extent(m, b) : NULL;
                bool lifted = false;
                if (ly && ly[0] > ly[1]) {                       /* (2026-11-30, the user: "the upwards momentum of the
                                                                     bounce isn't good enough" / "I had to limit the upwards
                                                                     limit ... it looks very unnatural": seen at a forced
                                                                     rise, the breast slid up as one block - its top piled
                                                                     into a flat ridge under the collar - and the squash made
                                                                     it shorter AND wider, a box. A breast rising LIFTS FROM
                                                                     BELOW: its underside rises the whole way, its top
                                                                     (held by the chest) only a share g_bust_lift[1], so it
                                                                     gets shorter by the difference - about its bottom - and
                                                                     that volume goes mostly forwards (share [2]) rather
                                                                     than sideways. Replaces the squash on the way up.) */
                    float u[3] = {L[4] / ul, L[5] / ul, L[6] / ul}, up = v_dot(sh, u), h = (ly[0] - ly[1]) * ul;
                    static int lg = -1; if (lg < 0) lg = getenv("SNC_LIFTLOG") != NULL;
                    if (lg && new_frame && b->pal == 83) fprintf(stderr, "lift: frame %u up %.4f h %.4f%c", frame, up, h, 10);
                    if (up > 0.0f) {
                        float fl = v_len(L + 8), sl = v_len(L);
                        float fw[3] = {L[8] / fl, L[9] / fl, L[10] / fl}, sd[3] = {L[0] / sl, L[1] / sl, L[2] / sl};
                        float q = (1.0f - g_bust_lift[1]) * up / h, mx = g_bust_lift[3];
                        q = q > mx ? mx : q;
                        float fv = 1.0f - q, fs = g_bust_lift[2] < 0.0f ? 0.0f : g_bust_lift[2] > 1.0f ? 1.0f : g_bust_lift[2];
                        float ff = powf(fv, -fs), fsd = powf(fv, -(1.0f - fs)), A[9], B[3], v[3];
                        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++)
                            A[3 * r + c] = fv * u[r] * u[c] + ff * fw[r] * fw[c] + fsd * sd[r] * sd[c];
                        float bb[3] = {b->jpos[0], ly[1], b->jpos[2]};     /* (its bottom, at the bone's depth) */
                        m_apply(L, bb, B);
                        for (int k = 0; k < 3; k++) B[k] += sh[k];
                        for (int col = 0; col < 3; col++) { m3_mul_v(A, o + 4 * col, v); memcpy(o + 4 * col, v, sizeof v); }
                        float d[3] = {o[12] - B[0], o[13] - B[1], o[14] - B[2]};
                        m3_mul_v(A, d, v);
                        for (int k = 0; k < 3; k++) o[12 + k] = B[k] + v[k];
                        lifted = true;
                    }
                }
                if (e->p[9] != 0.0f && ul > 1e-9f && !lifted) {
                    float u[3] = {L[4] / ul, L[5] / ul, L[6] / ul}, up = v_dot(sh, u) / ul;   /* (bind units) */
                    float q = e->p[9] * up, mx = e->p[10] > 0.0f ? e->p[10] : 0.15f;
                    q = q > mx ? mx : q < -mx ? -mx : q;
                    float fv = 1.0f - q, fh = 1.0f / sqrtf(fv), C[3], jt[3], v[3];
                    for (int k = 0; k < 3; k++) jt[k] = b->jpos[k] + b->tip[k] * e->p[11];
                    m_apply(L, jt, C);
                    for (int k = 0; k < 3; k++) C[k] += sh[k];
                    float A[9];                                  /* fh I + (fv - fh) u u^T */
                    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) A[3 * r + c] = (r == c ? fh : 0.0f) + (fv - fh) * u[r] * u[c];
                    for (int col = 0; col < 3; col++) { m3_mul_v(A, o + 4 * col, v); memcpy(o + 4 * col, v, sizeof v); }
                    float d[3] = {o[12] - C[0], o[13] - C[1], o[14] - C[2]};
                    m3_mul_v(A, d, v);
                    for (int k = 0; k < 3; k++) o[12 + k] = C[k] + v[k];
                }
            }
            continue;
        }
        for (int col = 0; col < 3; col++) {                      /* columns right / up / at: Q x L's column */
            float lc[3] = {L[4 * col], L[4 * col + 1], L[4 * col + 2]}, r[3];
            m3_mul_v(q, lc, r);
            o[4 * col] = r[0]; o[4 * col + 1] = r[1]; o[4 * col + 2] = r[2]; o[4 * col + 3] = L[4 * col + 3];
        }
        float lj[3];
        m_lin(o, b->jpos, lj);
        o[12] = st->loc[i][0] - lj[0]; o[13] = st->loc[i][1] - lj[1]; o[14] = st->loc[i][2] - lj[2]; o[15] = L[15];
    }
    parts_store(m, st, slot, pal, ltm_real, frame);         /* (the orbit camera's body parts) */
    dbg_store(m, st, slot, pal, ltm_real, frame, (const float (*)[3])tpose);   /* (round 3 #47: Show the physics) */
    {   /* SNC_PHYSDUMP=<file> (tests): per step frame, slot (| 0x10000 a reset, SNC_PHYSDUMP_RESETS=1), entries, the palette,
           the world matrix (host floats; its [3] = the frame time dt) */
        static FILE* dump; static int on = -1;
        if (on < 0) { const char* e = getenv("SNC_PHYSDUMP"); on = e && *e; if (on) dump = fopen(e, "wb"); }
        if (dump && (!reset || getenv("SNC_PHYSDUMP_RESETS"))) { u32 hd[3] = {frame, slot | (reset ? 0x10000u : 0u), pal0 + n}; fwrite(hd, 4, 3, dump); fwrite(pal, 4, 16 * (pal0 + n), dump); float lt[16]; memcpy(lt, ltm, sizeof lt); lt[3] = dt; fwrite(lt, 4, 16, dump);   /* (ltm[3]: this frame's time) */ fflush(dump); }
    }
}

/* ---- dump (decode thread) ---- */
typedef struct { u32 pi, ni; float u, v; } DVert;
typedef struct { u32 key_img; u32 img0, img3, tlut, mode0, mode1; u32* tri; u32 ntri, cap; u8* pal; u32 npal; } DMat;   /* pal: copied when first seen */
typedef struct {
    u64 key;
    const SkinActive* sk;
    SkinActive s;                         /* copy at the start of the collection */
    bool active, done;
    DVert* vert; u32 nvert, capv;
    u32* hash; u32 hcap;                  /* vertex index + 1 by hash */
    DMat mat[16]; u32 nmat;
} Dump;
static Dump g_dumps[8];
static u64 g_dumped[4096];
static u32 g_ndumped;

static u32 dvert_id(Dump* d, const DVert* v) {
    if (d->nvert * 2 >= d->hcap) {
        u32 nc = d->hcap ? d->hcap * 2 : 4096;
        u32* nh = (u32*)calloc(nc, 4);
        for (u32 i = 0; i < d->nvert; i++) {
            const DVert* x = &d->vert[i];
            u32 h = (x->pi * 2654435761u) ^ (x->ni * 40503u) ^ *(const u32*)&x->u * 97u ^ *(const u32*)&x->v;
            for (u32 k = h & (nc - 1);; k = (k + 1) & (nc - 1)) if (!nh[k]) { nh[k] = i + 1; break; }
        }
        free(d->hash); d->hash = nh; d->hcap = nc;
    }
    u32 h = (v->pi * 2654435761u) ^ (v->ni * 40503u) ^ *(const u32*)&v->u * 97u ^ *(const u32*)&v->v;
    for (u32 k = h & (d->hcap - 1);; k = (k + 1) & (d->hcap - 1)) {
        u32 e = d->hash[k];
        if (!e) {
            if (d->nvert == d->capv) { d->capv = d->capv ? d->capv * 2 : 4096; d->vert = (DVert*)realloc(d->vert, d->capv * sizeof(DVert)); }
            d->vert[d->nvert] = *v;
            d->hash[k] = ++d->nvert;
            return d->nvert - 1;
        }
        const DVert* x = &d->vert[e - 1];
        if (x->pi == v->pi && x->ni == v->ni && x->u == v->u && x->v == v->v) return e - 1;
    }
}

static void tri_add(DMat* m, u32 a, u32 b, u32 c) {
    if (a == b || b == c || a == c) return;
    if (m->ntri + 3 > m->cap) { m->cap = m->cap ? m->cap * 2 : 3072; m->tri = (u32*)realloc(m->tri, m->cap * 4); }
    m->tri[m->ntri++] = a; m->tri[m->ntri++] = b; m->tri[m->ntri++] = c;
}

static void write_dump(Dump* d);

/* the material of a draw: its texture (map 0 image registers) */
static DMat* dmat_for(DMat* mat, u32* nmat) {
    u32 key_img = gr_bp[0x94] ^ (gr_bp[0x88] << 1);
    for (u32 i = 0; i < *nmat; i++) if (mat[i].key_img == key_img) return &mat[i];
    if (*nmat == 16) return NULL;
    DMat* m = &mat[(*nmat)++];
    m->key_img = key_img; m->img0 = gr_bp[0x88]; m->img3 = gr_bp[0x94]; m->tlut = gr_bp[0x98];
    m->mode0 = gr_bp[0x80]; m->mode1 = gr_bp[0x84];
    u32 fmt = (m->img0 >> 20) & 15;
    if (fmt >= 8 && fmt <= 10) {                       /* the palette from the RAM the last TLUT load read - now: the
                                                          atomic's next mesh may load another one to the same place */
        u32 b64, b65;
        gfxq_tlut_src(m->tlut & 0x3FF, &b64, &b65);
        u32 paddr = (b64 & 0xFFFFFF) << 5, bytes = (b65 & 0x1FFC00) >> 5;
        if (bytes > 0x8000) bytes = 0x8000;
        m->pal = (u8*)malloc(bytes ? bytes : 1); m->npal = bytes;
        for (u32 i = 0; i < bytes; i++) m->pal[i] = *ram_at(paddr + i);
    }
    return m;
}
/* a draw's primitives as triangles (GameCube winding) */
static void add_prims(DMat* m, u8 op, const u32* id, u32 count) {
    u32 prim = (op >> 3) & 7;
    if (prim <= 1) for (u32 q = 0; q + 4 <= count; q += 4) { tri_add(m, id[q], id[q + 1], id[q + 2]); tri_add(m, id[q], id[q + 2], id[q + 3]); }
    else if (prim == 2) for (u32 i = 0; i + 3 <= count; i += 3) tri_add(m, id[i], id[i + 1], id[i + 2]);
    else if (prim == 3) for (u32 i = 0; i + 2 < count; i++) { if (i & 1) tri_add(m, id[i + 1], id[i], id[i + 2]); else tri_add(m, id[i], id[i + 1], id[i + 2]); }
    else if (prim == 4) for (u32 i = 0; i + 2 < count; i++) tri_add(m, id[0], id[i + 1], id[i + 2]);
}

/* skin.c: a character's skin payload (each frame): finish the collection of the previous frame, start one */
void nmodel_skin_frame(const SkinActive* sk, u64 key) {
    if (!g_dump) return;
    for (u32 i = 0; i < g_ndumped; i++) if (g_dumped[i] == key) return;
    Dump* d = NULL;
    for (u32 i = 0; i < 8; i++) if (g_dumps[i].key == key && g_dumps[i].active) d = &g_dumps[i];
    if (d) {                                          /* a frame is complete */
        if (d->nvert) { write_dump(d); if (g_ndumped < 4096) g_dumped[g_ndumped++] = key; }
        free(d->vert); free(d->hash);
        for (u32 m = 0; m < d->nmat; m++) { free(d->mat[m].tri); free(d->mat[m].pal); }
        memset(d, 0, sizeof *d);
        return;
    }
    for (u32 i = 0; i < 8; i++)
        if (!g_dumps[i].active) { d = &g_dumps[i]; break; }
    if (!d) return;
    memset(d, 0, sizeof *d);
    d->key = key; d->sk = sk; d->s = *sk; d->active = true;
}

/* gfx_queue.c dec_draw: the fetched vertices of a draw (GPU stage); pad[0] = position index | 1 << 31 for vertices
   of a registered character, pad[1] = normal index */
static void rigid_collect(u8 op, const GfxRawVertex* v, u32 count);
static bool rigid_active(void);
void nmodel_collect(u8 op, const GfxRawVertex* v, u32 count) {
    if (!g_dump || !count) return;
    if (rigid_active()) { rigid_collect(op, v, count); return; }
    if (!(v[0].pad[0] & 0x80000000u)) return;
    const SkinActive* sk = skin_find(gr_cp[0xA0]);
    if (!sk) return;
    Dump* d = NULL;
    for (u32 i = 0; i < 8; i++) if (g_dumps[i].active && g_dumps[i].sk == sk && g_dumps[i].s.pos_out == sk->pos_out) d = &g_dumps[i];
    if (!d) return;
    DMat* m = dmat_for(d->mat, &d->nmat);
    if (!m) return;
    u32 id[4096];
    if (count > 4096) return;
    for (u32 i = 0; i < count; i++) {
        DVert dv = {v[i].pad[0] & 0x7FFFFFFFu, v[i].pad[1], v[i].tex[0][0], v[i].tex[0][1]};
        id[i] = dvert_id(d, &dv);
    }
    add_prims(m, op, id, count);
}

static float fbe(const u8* p) { u32 x = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; float f; memcpy(&f, &x, 4); return f; }

static u32 crc32_buf(const u8* p, size_t n) {                 /* zlib's CRC-32 */
    u32 c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}

static void write_png_tex(const DMat* m, const char* path) {
    u32 w = (m->img0 & 0x3FF) + 1, h = ((m->img0 >> 10) & 0x3FF) + 1, fmt = (m->img0 >> 20) & 15;
    u32 addr = (m->img3 & 0xFFFFFF) << 5;
    const u8* src = ram_at(addr);
    u8* rgba = (u8*)malloc((size_t)w * h * 4);
    static u8 pal[0x8000];
    u32 tlut_fmt = (m->tlut >> 10) & 3;
    if (m->pal) memcpy(pal, m->pal, m->npal < sizeof pal ? m->npal : sizeof pal);
    gfx_tex_decode(src, fmt, w, h, pal, tlut_fmt, rgba);
    SDL_Surface* s = SDL_CreateSurfaceFrom((int)w, (int)h, SDL_PIXELFORMAT_RGBA32, rgba, (int)w * 4);
    if (s) { SDL_SavePNG(s, path); SDL_DestroySurface(s); }
    /* <name>.mips.txt: the CRC-32 of level 0's RGBA bytes - the converter keeps the mip levels only for that image */
    char cp[300];
    snprintf(cp, sizeof cp, "%.*s.mips.txt", (int)(strlen(path) - 4), path);
    FILE* f = fopen(cp, "w");
    if (f) { fprintf(f, "%ux%u %08x%c", w, h, crc32_buf(rgba, (size_t)w * h * 4), 10); fclose(f); }
    free(rgba);
}

/* the texture's mip levels after the first, as the game samples them: <name>.mip<L>.png (loaded with the model's
   texture instead of generated levels; tools/gltf2snm.py copies them only while the texture is unchanged) */
static void write_png_mips(const DMat* m, const char* path) {
    u32 levels = 1 + ((m->mode1 >> 8) & 0xFF) / 16;
    if (!(m->mode0 & 0xE0) || (m->mode0 & 0xE0) == 0x80) levels = 1;     /* no mip filter */
    u32 w = (m->img0 & 0x3FF) + 1, h = ((m->img0 >> 10) & 0x3FF) + 1, fmt = (m->img0 >> 20) & 15;
    u32 addr = (m->img3 & 0xFFFFFF) << 5;
    static u8 pal[0x8000];
    if (m->pal) memcpy(pal, m->pal, m->npal < sizeof pal ? m->npal : sizeof pal);
    u32 tlut_fmt = (m->tlut >> 10) & 3;
    u8* rgba = (u8*)malloc((size_t)w * h * 4);
    u32 lw = w, lh = h;
    for (u32 l = 1; l < levels; l++) {
        addr += gfx_tex_bytes(fmt, lw, lh);
        if (lw > 1) lw >>= 1;
        if (lh > 1) lh >>= 1;
        gfx_tex_decode(ram_at(addr), fmt, lw, lh, pal, tlut_fmt, rgba);
        char mp[300];
        snprintf(mp, sizeof mp, "%.*s.mip%u.png", (int)(strlen(path) - 4), path, l);
        SDL_Surface* s = SDL_CreateSurfaceFrom((int)lw, (int)lh, SDL_PIXELFORMAT_RGBA32, rgba, (int)lw * 4);
        if (s) { SDL_SavePNG(s, mp); SDL_DestroySurface(s); }
    }
    free(rgba);
}

/* glTF binary: POSITION, NORMAL (if any), TEXCOORD_0, COLOR_0 (u8, if any), JOINTS_0 (u8) / WEIGHTS_0 (float) and
   one joint node per palette entry up to the largest one used (skinned; identity bind: the palette already holds the
   inverse bind), u32 indices per material, textures as PNG next to it */
typedef struct {
    u64 key;
    u32 nv;
    const float *pos, *nrm, *uv;          /* nrm NULL: none */
    const u8* col;                        /* NULL: none */
    const u8* jt; const float* wt; u32 nj;   /* jt NULL: rigid */
    DMat* mat; u32 nmat;
} GlbIn;

static void write_glb(const GlbIn* g) {
    u32 nv = g->nv;
    size_t bin_sz = (size_t)nv * (12 + 8) + (g->nrm ? (size_t)nv * 12 : 0) + (g->col ? (size_t)nv * 4 : 0) +
                    (g->jt ? (size_t)nv * 20 : 0);
    for (u32 m = 0; m < g->nmat; m++) bin_sz += (size_t)g->mat[m].ntri * 4;
    u8* bin = (u8*)calloc(1, bin_sz + 4);
    size_t off = 0;
    struct { size_t off, len; u32 target; } bv[40];
    u32 nbv = 0;
#define PUT(SRC, LEN, TGT) do { size_t n_ = (LEN); memcpy(bin + off, SRC, n_); bv[nbv].off = off; bv[nbv].len = n_; bv[nbv].target = TGT; nbv++; off += n_; } while (0)
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    for (u32 i = 0; i < nv; i++)
        for (int k = 0; k < 3; k++) {
            if (g->pos[3 * i + k] < mn[k]) mn[k] = g->pos[3 * i + k];
            if (g->pos[3 * i + k] > mx[k]) mx[k] = g->pos[3 * i + k];
        }
    u32 a_pos = nbv; PUT(g->pos, (size_t)nv * 12, 34962);
    u32 a_nrm = nbv; if (g->nrm) PUT(g->nrm, (size_t)nv * 12, 34962);
    u32 a_uv = nbv; PUT(g->uv, (size_t)nv * 8, 34962);
    u32 a_col = nbv; if (g->col) PUT(g->col, (size_t)nv * 4, 34962);
    u32 a_jt = nbv; if (g->jt) { PUT(g->jt, (size_t)nv * 4, 34962); PUT(g->wt, (size_t)nv * 16, 34962); }
    u32 a_idx = nbv;
    for (u32 m = 0; m < g->nmat; m++) PUT(g->mat[m].tri, (size_t)g->mat[m].ntri * 4, 34963);
#undef PUT
    char base[128];
    snprintf(base, sizeof base, "model_%016llx", (unsigned long long)g->key);
    size_t cap = 65536 + (size_t)g->nj * 128;
    char* js = (char*)malloc(cap);
    int k = 0;
    k += snprintf(js + k, cap - k, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"SnC PC port model dump\"},\"scene\":0,");
    if (g->jt) {
        k += snprintf(js + k, cap - k, "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{\"name\":\"%s\",\"mesh\":0,\"skin\":0},"
                      "{\"name\":\"bones\",\"children\":[", base);
        for (u32 j = 0; j < g->nj; j++) k += snprintf(js + k, cap - k, "%s%u", j ? "," : "", 2 + j);
        k += snprintf(js + k, cap - k, "]}");
        for (u32 j = 0; j < g->nj; j++) k += snprintf(js + k, cap - k, ",{\"name\":\"bone%u\"}", j);
        k += snprintf(js + k, cap - k, "],\"skins\":[{\"joints\":[");
        for (u32 j = 0; j < g->nj; j++) k += snprintf(js + k, cap - k, "%s%u", j ? "," : "", 2 + j);
        k += snprintf(js + k, cap - k, "]}],");
    } else k += snprintf(js + k, cap - k, "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"name\":\"%s\",\"mesh\":0}],", base);
    /* accessors: same order as the buffer views */
    char attrs[256];
    int ka = snprintf(attrs, sizeof attrs, "\"POSITION\":%u", a_pos);
    if (g->nrm) ka += snprintf(attrs + ka, sizeof attrs - ka, ",\"NORMAL\":%u", a_nrm);
    ka += snprintf(attrs + ka, sizeof attrs - ka, ",\"TEXCOORD_0\":%u", a_uv);
    if (g->col) ka += snprintf(attrs + ka, sizeof attrs - ka, ",\"COLOR_0\":%u", a_col);
    if (g->jt) ka += snprintf(attrs + ka, sizeof attrs - ka, ",\"JOINTS_0\":%u,\"WEIGHTS_0\":%u", a_jt, a_jt + 1);
    k += snprintf(js + k, cap - k, "\"meshes\":[{\"name\":\"%s\",\"primitives\":[", base);
    for (u32 m = 0; m < g->nmat; m++)
        k += snprintf(js + k, cap - k, "%s{\"attributes\":{%s},\"indices\":%u,\"material\":%u}", m ? "," : "", attrs, a_idx + m, m);
    k += snprintf(js + k, cap - k, "]}],\"materials\":[");
    for (u32 m = 0; m < g->nmat; m++)
        k += snprintf(js + k, cap - k, "%s{\"name\":\"t%u\",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":%u},\"metallicFactor\":0}}",
                      m ? "," : "", m, m);
    k += snprintf(js + k, cap - k, "],\"textures\":[");
    for (u32 m = 0; m < g->nmat; m++) k += snprintf(js + k, cap - k, "%s{\"source\":%u}", m ? "," : "", m);
    k += snprintf(js + k, cap - k, "],\"images\":[");
    for (u32 m = 0; m < g->nmat; m++) k += snprintf(js + k, cap - k, "%s{\"uri\":\"%s_t%u.png\"}", m ? "," : "", base, m);
    k += snprintf(js + k, cap - k, "],\"buffers\":[{\"byteLength\":%zu}],\"bufferViews\":[", off);
    for (u32 i = 0; i < nbv; i++)
        k += snprintf(js + k, cap - k, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu,\"target\":%u}", i ? "," : "",
                      bv[i].off, bv[i].len, bv[i].target);
    k += snprintf(js + k, cap - k, "],\"accessors\":[");
    for (u32 i = 0; i < nbv; i++) {
        const char* sep = i ? "," : "";
        if (i == a_pos)
            k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\","
                          "\"min\":[%g,%g,%g],\"max\":[%g,%g,%g]}", sep, i, nv, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
        else if (g->nrm && i == a_nrm) k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\"}", sep, i, nv);
        else if (i == a_uv) k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC2\"}", sep, i, nv);
        else if (g->col && i == a_col)
            k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5121,\"normalized\":true,\"count\":%u,\"type\":\"VEC4\"}", sep, i, nv);
        else if (g->jt && i == a_jt) k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5121,\"count\":%u,\"type\":\"VEC4\"}", sep, i, nv);
        else if (g->jt && i == a_jt + 1) k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC4\"}", sep, i, nv);
        else k += snprintf(js + k, cap - k, "%s{\"bufferView\":%u,\"componentType\":5125,\"count\":%u,\"type\":\"SCALAR\"}", sep, i,
                           g->mat[i - a_idx].ntri);
    }
    k += snprintf(js + k, cap - k, "]}");
    while (k % 4) js[k++] = ' ';
    size_t binlen = (off + 3) & ~(size_t)3;
    char path[256];
    snprintf(path, sizeof path, "modeldump/%s.glb", base);
    FILE* f = fopen(path, "wb");
    if (f) {
        u32 hdr[3] = {0x46546C67u, 2, (u32)(12 + 8 + k + 8 + binlen)};
        fwrite(hdr, 4, 3, f);
        u32 ch[2] = {(u32)k, 0x4E4F534Au};
        fwrite(ch, 4, 2, f); fwrite(js, 1, (size_t)k, f);
        u32 cb[2] = {(u32)binlen, 0x004E4942u};
        fwrite(cb, 4, 2, f); fwrite(bin, 1, binlen, f);
        fclose(f);
    }
    for (u32 m = 0; m < g->nmat; m++) {
        char tp[256];
        snprintf(tp, sizeof tp, "modeldump/%s_t%u.png", base, m);
        write_png_tex(&g->mat[m], tp);
        write_png_mips(&g->mat[m], tp);
    }
    u32 ntri = 0;
    for (u32 m = 0; m < g->nmat; m++) ntri += g->mat[m].ntri / 3;
    fprintf(stderr, "model dump: %s.glb  %s, %u vertices, %u triangles, %u textures%c", base, g->jt ? "skinned" : "rigid",
            nv, ntri, g->nmat, 10);
    free(js); free(bin);
}

/* a skinned model: bind positions / normals from the skin data by the vertices' position / normal indices */
static void write_dump(Dump* d) {
    const SkinActive* s = &d->s;
    u32 nv = d->nvert, maxb = 0;
    float* pos = (float*)calloc(nv, 12);
    float* nrm = (float*)calloc(nv, 12);
    float* uv = (float*)calloc(nv, 8);
    u8* jt = (u8*)calloc(nv, 4);
    float* wt = (float*)calloc(nv, 16);
    for (u32 i = 0; i < nv; i++) {
        const DVert* v = &d->vert[i];
        for (int k = 0; k < 3; k++) {
            pos[3 * i + k] = v->pi < s->count ? fbe(s->pos_in + 12 * v->pi + 4 * k) : 0;
            nrm[3 * i + k] = v->ni < s->count ? fbe(s->nrm_in + 12 * v->ni + 4 * k) : 0;
        }
        uv[2 * i] = v->u; uv[2 * i + 1] = v->v;
        u32 nb = s->type == 2 ? 2 : s->type == 4 ? 4 : 3;
        float sum = 0;
        for (u32 k = 0; k < nb && v->pi < s->count; k++) {
            u8 b = s->indices[nb * v->pi + k], w = s->weights[nb * v->pi + k];
            jt[4 * i + k] = w ? b : 0;
            wt[4 * i + k] = w / 128.0f;
            sum += w / 128.0f;
            if (w && b > maxb) maxb = b;
        }
        if (sum <= 0) wt[4 * i] = 1.0f;
    }
    GlbIn g = {d->key, nv, pos, nrm, uv, NULL, jt, wt, maxb + 1, d->mat, d->nmat};
    write_glb(&g);
    free(pos); free(nrm); free(uv); free(jt); free(wt);
}

/* ---- rigid models (natom.c brackets, gfx_queue.c rig_apply): one call of the atomic, its draws as fetched (object
   space), vertices merged when everything about them is equal ---- */
typedef struct { float pos[3], nrm[3], uv[2]; u8 col[4]; } RVert;
static struct {
    bool active, nrm, col;
    u64 key;
    RVert* v; u32 nv, capv;
    u32* hash; u32 hcap;
    DMat mat[16]; u32 nmat;
} g_rd;

static bool rigid_active(void) { return g_rd.active; }

static u32 rv_hash(const RVert* v) {
    const u8* p = (const u8*)v;
    u32 h = 2166136261u;
    for (size_t i = 0; i < sizeof *v; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
static u32 rvert_id(const RVert* v) {
    if (g_rd.nv * 2 >= g_rd.hcap) {
        u32 nc = g_rd.hcap ? g_rd.hcap * 2 : 4096;
        u32* nh = (u32*)calloc(nc, 4);
        for (u32 i = 0; i < g_rd.nv; i++)
            for (u32 k = rv_hash(&g_rd.v[i]) & (nc - 1);; k = (k + 1) & (nc - 1)) if (!nh[k]) { nh[k] = i + 1; break; }
        free(g_rd.hash); g_rd.hash = nh; g_rd.hcap = nc;
    }
    for (u32 k = rv_hash(v) & (g_rd.hcap - 1);; k = (k + 1) & (g_rd.hcap - 1)) {
        u32 e = g_rd.hash[k];
        if (!e) {
            if (g_rd.nv == g_rd.capv) { g_rd.capv = g_rd.capv ? g_rd.capv * 2 : 4096; g_rd.v = (RVert*)realloc(g_rd.v, g_rd.capv * sizeof(RVert)); }
            g_rd.v[g_rd.nv] = *v;
            g_rd.hash[k] = ++g_rd.nv;
            return g_rd.nv - 1;
        }
        if (!memcmp(&g_rd.v[e - 1], v, sizeof *v)) return e - 1;
    }
}

void nmodel_rigid_begin(u64 key) {
    if (!g_dump || g_rd.active) return;
    for (u32 i = 0; i < g_ndumped; i++) if (g_dumped[i] == key) return;
    if (g_ndumped >= 4096) return;
    memset(&g_rd, 0, sizeof g_rd);
    g_rd.active = true; g_rd.key = key;
}

void nmodel_rigid_end(void) {
    if (!g_rd.active) return;
    if (g_rd.nv) {
        u32 nv = g_rd.nv;
        float* pos = (float*)malloc((size_t)nv * 12);
        float* nrm = (float*)malloc((size_t)nv * 12);
        float* uv = (float*)malloc((size_t)nv * 8);
        u8* col = (u8*)malloc((size_t)nv * 4);
        for (u32 i = 0; i < nv; i++) {
            memcpy(pos + 3 * i, g_rd.v[i].pos, 12); memcpy(nrm + 3 * i, g_rd.v[i].nrm, 12);
            memcpy(uv + 2 * i, g_rd.v[i].uv, 8); memcpy(col + 4 * i, g_rd.v[i].col, 4);
        }
        GlbIn g = {g_rd.key, nv, pos, g_rd.nrm ? nrm : NULL, uv, g_rd.col ? col : NULL, NULL, NULL, 0, g_rd.mat, g_rd.nmat};
        write_glb(&g);
        free(pos); free(nrm); free(uv); free(col);
    }
    if (g_ndumped < 4096) g_dumped[g_ndumped++] = g_rd.key;
    free(g_rd.v); free(g_rd.hash);
    for (u32 m = 0; m < g_rd.nmat; m++) { free(g_rd.mat[m].tri); free(g_rd.mat[m].pal); }
    memset(&g_rd, 0, sizeof g_rd);
}

static void rigid_collect(u8 op, const GfxRawVertex* v, u32 count) {
    DMat* m = dmat_for(g_rd.mat, &g_rd.nmat);
    if (!m || count > 4096) return;
    u32 lo = gr_cp[0x50];
    if ((lo >> 11) & 3) g_rd.nrm = true;
    if ((lo >> 13) & 3) g_rd.col = true;
    u32 id[4096];
    for (u32 i = 0; i < count; i++) {
        RVert r;
        memset(&r, 0, sizeof r);
        memcpy(r.pos, v[i].pos, 12);
        if ((lo >> 11) & 3) memcpy(r.nrm, v[i].nrm, 12);
        r.uv[0] = v[i].tex[0][0]; r.uv[1] = v[i].tex[0][1];
        memcpy(r.col, v[i].col[0], 4);
        id[i] = rvert_id(&r);
    }
    add_prims(m, op, id, count);
}

/* ---- live tuning (the dev build's model physics tab, tool.c; dev build) ---- */
/* the first value of setting `key` of category `cat` ('PHX2' entry p[30]: 1 bust 2 butt 3 thigh 4 belly 5 tail 6
   dress 7 front 8 strand), key < 0: the air push (1 - WorldDampingLocation of its records); false: none loaded */
bool nmodel_phx_get(int cat, int key, float* out) {
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        const NModel* m = &g_models[mi];
        for (u32 e = 0; e < m->nphx; e++) {
            if ((int)(m->phx[e].p[30] + 0.5f) != cat) continue;
            if (key >= 0) { *out = m->phx[e].p[key]; return true; }
            for (u32 b = 0; b < m->nphys; b++) if (m->phys[b].pal == m->phx[e].pal) { *out = 1.0f - m->phys[b].wdl; return true; }
        }
    }
    return false;
}
void nmodel_phx_set(int cat, int key, float v) {
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        for (u32 e = 0; e < m->nphx; e++) {
            if ((int)(m->phx[e].p[30] + 0.5f) != cat) continue;
            if (key >= 0) { m->phx[e].p[key] = v; continue; }
            for (u32 b = 0; b < m->nphys; b++) if (m->phys[b].pal == m->phx[e].pal) m->phys[b].wdl = 1.0f - v;
        }
    }
}
/* round 3 #46 (the F1 tool's A / B): every loaded model's physics settings (steps, 'PHX2' entries, 'BDY1') into buf
   (restore 0) or back from it (restore 1); the number of floats, 0 when they don't fit */
int nmodel_phx_state(float* buf, int cap, int restore) {
    int k = 0;
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        if (!m->phx) continue;
        int need = 1 + (int)m->nphx * 31 + (m->has_body ? 80 : 0);
        if (k + need > cap) return 0;
        if (restore) m->substeps = (u32)buf[k]; else buf[k] = (float)m->substeps;
        k++;
        for (u32 e = 0; e < m->nphx; e++, k += 31)
            if (restore) memcpy(m->phx[e].p, buf + k, 31 * sizeof(float)); else memcpy(buf + k, m->phx[e].p, 31 * sizeof(float));
        if (m->has_body) {
            if (restore) memcpy(m->body, buf + k, sizeof m->body); else memcpy(buf + k, m->body, sizeof m->body);
            k += 80;
        }
    }
    return k;
}
/* (R19) tuning profiles: a text file, one setting group a line (see nmodel.h) */
int nmodel_profile_save(const char* path) {
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    int n = 0;
    fprintf(f, "SNC_MIKU_PROFILE 1\n");
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        if (!m->phx) continue;
        fprintf(f, "model %u\nsteps %u\n", mi, m->substeps); n++;
        for (u32 e = 0; e < m->nphx; e++) {
            fprintf(f, "phx %u", (unsigned)m->phx[e].pal);
            for (int k = 0; k < 31; k++) fprintf(f, " %.9g", m->phx[e].p[k]);
            fprintf(f, "\n"); n += 31;
        }
        for (u32 i = 0; i < m->nphys; i++) {
            const NModelPhys* b = &m->phys[i];
            fprintf(f, "rec %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", (unsigned)b->pal, b->damping, b->stiffness,
                    b->wdl, b->wdr, b->limit, b->radius, b->gain, b->down, b->rate);
            n += 9;
        }
        if (m->has_body) {
            fprintf(f, "body");
            for (int k = 0; k < 80; k++) fprintf(f, " %.9g", m->body[k]);
            fprintf(f, "\n"); n += 80;
        }
        fprintf(f, "gains %.9g %.9g %.9g\n", m->crease_gain, m->flute_gain, m->ripple_gain); n += 3;
    }
    fprintf(f, "world %.9g %d\n", g_buzz_gain, g_phys_fixed ? 1 : 0);
    fprintf(f, "lift %.9g %.9g %.9g %.9g %.9g\n", g_bust_lift[0], g_bust_lift[1], g_bust_lift[2], g_bust_lift[3], g_bust_lift[4]); n += 5;
    fprintf(f, "hipblend %.9g %.9g %.9g\n", g_hip_blend[0], g_hip_blend[1], g_hip_blend[2]); n += 3;
    fprintf(f, "face %.9g %d", g_face_strength, g_face_auto);
    for (int k = 0; k < 4; k++) fprintf(f, " %d %d", g_face_react[k][0], g_face_react[k][1]);
    fprintf(f, "\n"); n += 12;
    fclose(f);
    return n;
}
const char* nmodel_profile_dir(int look) {
    static char d[2][512];
    if (!d[look][0]) {
        const char* e = getenv(look ? "SNC_LOOK_PROFILES" : "SNC_PROFILES");
        snprintf(d[look], sizeof d[look], "%s", e && *e ? e : look ? "miku_look_profiles" : "miku_profiles");
    }
    return d[look];
}
bool nmodel_profile_default_get(int look, char* name, int size) {
    char path[640]; snprintf(path, sizeof path, "%s/default.cfg", nmodel_profile_dir(look));
    FILE* f = fopen(path, "r");
    if (!f) return false;
    if (!fgets(name, size, f)) name[0] = 0;
    fclose(f);
    size_t l = strlen(name);
    while (l && (name[l - 1] == '\n' || name[l - 1] == '\r' || name[l - 1] == ' ')) name[--l] = 0;
    return l > 0;
}
bool nmodel_profile_default_set(int look, const char* name) {
    char path[640]; snprintf(path, sizeof path, "%s/default.cfg", nmodel_profile_dir(look));
    if (!name || !*name) return remove(path) == 0;
    FILE* f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "%s\n", name);
    fclose(f);
    return true;
}
int nmodel_profile_default_load(int look) {
    char name[128], path[640];
    if (!nmodel_profile_default_get(look, name, sizeof name)) return 0;
    snprintf(path, sizeof path, "%s/%s.txt", nmodel_profile_dir(look), name);
    int n = look ? nmodel_look_profile_load(path) : nmodel_profile_load(path);
    fprintf(stderr, "%s: default \"%s\" - %d values%c", look ? "look profile" : "profile", name, n, 10);
    return n;
}
int nmodel_profile_load(const char* path) {
    /* (2026-11-30, her second outfit) the profile's first model block is applied to EVERY model with her physics: to a
       model with the same physics layout (the same palette entries) entry by entry as before; to another (an outfit:
       its bones numbered differently) by category ('PHX2' p[30]: bust, butt, tails, skirt ...) - the k-th bone of a
       category gets the profile's k-th of that category (past the profile's last: its last) */
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    static char line[8192];
    enum { PMAX = 256 };
    static unsigned ppal[PMAX], rpal[PMAX]; static float pv[PMAX][31], rv[PMAX][9], body[80];
    int np = 0, nr = 0, blocks = 0, have_steps = 0, have_gains = 0, have_body = 0; unsigned steps = 0; float gains[3];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        char* p = line; char key[16] = {0}; int used = 0;
        if (sscanf(p, "%15s%n", key, &used) != 1) continue;
        p += used;
        if (!strcmp(key, "model")) { blocks++; continue; }
        if (!strcmp(key, "world")) { int fx; if (sscanf(p, "%f %d", &g_buzz_gain, &fx) == 2) g_phys_fixed = fx != 0; n += 2; continue; }
        if (!strcmp(key, "hipblend")) { if (sscanf(p, "%f %f %f", g_hip_blend, g_hip_blend + 1, g_hip_blend + 2) == 3) n += 3; continue; }
        if (!strcmp(key, "lift")) { int c_ = sscanf(p, "%f %f %f %f %f", g_bust_lift, g_bust_lift + 1, g_bust_lift + 2, g_bust_lift + 3, g_bust_lift + 4); if (c_ >= 4) n += c_; continue; }
        if (!strcmp(key, "face")) {
            int r[8];
            if (sscanf(p, "%f %d %d %d %d %d %d %d %d %d", &g_face_strength, &g_face_auto, r, r + 1, r + 2, r + 3, r + 4, r + 5, r + 6, r + 7) == 10)
                for (int k = 0; k < 4; k++) { g_face_react[k][0] = r[2 * k]; g_face_react[k][1] = r[2 * k + 1]; }
            n += 12; continue;
        }
        if (blocks != 1) continue;                            /* (the first model block only) */
        if (!strcmp(key, "steps")) { if (sscanf(p, "%u", &steps) == 1 && steps >= 1 && steps <= 8) have_steps = 1; continue; }
        if (!strcmp(key, "gains")) { if (sscanf(p, "%f %f %f", gains, gains + 1, gains + 2) == 3) have_gains = 1; continue; }
        float v[80]; int c = 0; unsigned pal = 0;
        if (!strcmp(key, "phx") || !strcmp(key, "rec")) { if (sscanf(p, "%u%n", &pal, &used) != 1) continue; p += used; }
        while (c < 80 && sscanf(p, "%f%n", &v[c], &used) == 1) { p += used; c++; }
        if (!strcmp(key, "phx") && c == 31 && np < PMAX) { ppal[np] = pal; memcpy(pv[np], v, sizeof pv[np]); np++; }
        else if (!strcmp(key, "rec") && c == 9 && nr < PMAX) { rpal[nr] = pal; memcpy(rv[nr], v, sizeof rv[nr]); nr++; }
        else if (!strcmp(key, "body") && c == 80) { memcpy(body, v, sizeof body); have_body = 1; }
    }
    fclose(f);
    int pcat[PMAX];                                           /* the profile's entries: category and index within it */
    for (int i = 0; i < np; i++) pcat[i] = (int)(pv[i][30] + 0.5f);
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        if (!m->phx) continue;
        if (have_steps) { m->substeps = steps; n++; }
        if (have_gains) { m->crease_gain = gains[0]; m->flute_gain = gains[1]; m->ripple_gain = gains[2]; n += 3; }
        if (have_body && m->has_body) { memcpy(m->body, body, sizeof m->body); n += 80; }
        bool same = (int)m->nphx == np;
        for (u32 e = 0; same && e < m->nphx; e++) if (m->phx[e].pal != ppal[e]) same = false;
        for (u32 e = 0; e < m->nphx; e++) {                   /* its 'PHX2' entries */
            int src = -1;
            if (same) src = (int)e;
            else {
                int cat = (int)(m->phx[e].p[30] + 0.5f), k = 0;
                for (u32 q = 0; q < e; q++) if ((int)(m->phx[q].p[30] + 0.5f) == cat) k++;
                for (int i = 0, kk = 0; i < np; i++) if (pcat[i] == cat) { src = i; if (kk++ == k) break; }
            }
            if (src < 0) continue;
            memcpy(m->phx[e].p, pv[src], sizeof(float) * 31); n += 31;
            for (int r = 0; r < nr; r++) if (rpal[r] == ppal[src]) {   /* (its record: the same source bone's) */
                for (u32 i = 0; i < m->nphys; i++) if (m->phys[i].pal == m->phx[e].pal) {
                    NModelPhys* b = &m->phys[i]; const float* x = rv[r];
                    b->damping = x[0]; b->stiffness = x[1]; b->wdl = x[2]; b->wdr = x[3]; b->limit = x[4]; b->radius = x[5];
                    b->gain = x[6]; b->down = x[7]; b->rate = x[8]; n += 9;
                }
            }
        }
        if (same)                                             /* (records with no 'PHX2' entry: by palette entry) */
            for (int r = 0; r < nr; r++) {
                bool done = false;
                for (int i = 0; i < np; i++) if (ppal[i] == rpal[r]) done = true;
                if (done) continue;
                for (u32 i = 0; i < m->nphys; i++) if (m->phys[i].pal == rpal[r]) {
                    NModelPhys* b = &m->phys[i]; const float* x = rv[r];
                    b->damping = x[0]; b->stiffness = x[1]; b->wdl = x[2]; b->wdr = x[3]; b->limit = x[4]; b->radius = x[5];
                    b->gain = x[6]; b->down = x[7]; b->rate = x[8]; n += 9;
                }
            }
        if (m->notf) otf_apply(m);                            /* (an outfit's own tuning on top of the profile) */
    }
    return n;
}

/* (2026-11-26) the physics records' own settings by category ('PHX2' p[30]): field 0 stiffness, 1 damping, 2 swing
   limit (deg), 3 air (1 - wdl), 4 turn share (1 - wdr), 5 gain (SHIFT), 6 up cap (radius), 7 down cap, 8 speed limit
   (rate); get: the first record's value; scale: every record x factor (keeps a chain's root-to-tip grading) */
static float* phys_field(NModelPhys* b, int f) {
    switch (f) {
    case 0: return &b->stiffness; case 1: return &b->damping; case 2: return &b->limit; case 5: return &b->gain;
    case 6: return &b->radius; case 7: return &b->down; case 8: return &b->rate; default: return NULL;
    }
}
bool nmodel_phys_field(int cat, int field, float* get, float scale) {
    bool any = false;
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        if (!m->phx) continue;
        for (u32 i = 0; i < m->nphys; i++) {
            if (m->phx_of[i] < 0 || (int)(m->phx[m->phx_of[i]].p[30] + 0.5f) != cat) continue;
            NModelPhys* b = &m->phys[i];
            if (field == 3 || field == 4) {                  /* (air / turn share: 1 - wdl / wdr) */
                float* w = field == 3 ? &b->wdl : &b->wdr;
                if (get && !any) *get = 1.0f - *w;
                if (scale > 0.0f) { float a = (1.0f - *w) * scale; *w = 1.0f - (a > 1.0f ? 1.0f : a); }
            } else {
                float* v = phys_field(b, field);
                if (!v) return false;
                if (get && !any) *get = *v;
                if (scale > 0.0f) {
                    *v *= scale;
                    if (field == 0 && *v > 0.95f) *v = 0.95f;
                    if (field == 1 && *v > 0.98f) *v = 0.98f;
                }
            }
            any = true;
        }
    }
    return any;
}
float* nmodel_body_params(void) {                         /* the first loaded model's 'BDY1' floats, or NULL */
    for (u32 mi = 0; mi < g_nmodels; mi++) if (g_models[mi].has_body) return g_models[mi].body;
    return NULL;
}
bool nmodel_flute_gain(float* get, float set) {
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        for (u32 c = 0; c < m->nfch && c < 64; c++)
            if (m->fch[c].stretch == 251) {
                if (set >= 0.0f) m->flute_gain = set > 1e-4f ? set : 1e-4f;
                if (get) *get = m->flute_gain > 0.0f ? m->flute_gain : 1.0f;
                return true;
            }
    }
    return false;
}
bool nmodel_crease_gain(float* get, float set) {
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        bool has = false;
        for (u32 c = 0; c < m->nfch && c < 64; c++)
            if (m->fch[c].stretch == 0 && m->fch[c].a == 2 && (m->fch[c].b == 3 || m->fch[c].b == 7)) has = true;
        if (!has) continue;
        if (set >= 0.0f) m->crease_gain = set > 1e-4f ? set : 1e-4f;   /* (0 means "as built": the smallest instead) */
        if (get) *get = m->crease_gain > 0.0f ? m->crease_gain : 1.0f;
        return true;
    }
    return false;
}
bool nmodel_ripple_gain(float* get, float set) {         /* (R11: the buttock ripple's strength, F1) */
    for (u32 mi = 0; mi < g_nmodels; mi++) {
        NModel* m = &g_models[mi];
        bool has = false;
        for (u32 c = 0; c < m->nfch && c < 64; c++) if (m->fch[c].stretch == 249) has = true;
        if (!has) continue;
        if (set >= 0.0f) m->ripple_gain = set > 1e-4f ? set : 1e-4f;
        if (get) *get = m->ripple_gain > 0.0f ? m->ripple_gain : 1.0f;
        return true;
    }
    return false;
}
float* nmodel_look_live(void) {
    for (u32 mi = 0; mi < g_nmodels; mi++) if (g_models[mi].look[0] > 0.5f) return g_models[mi].look;
    return NULL;
}
/* (R19) look profiles: "SNC_MIKU_LOOK 1" then "look <16 floats>" (her shading: the dev build's model look tab) */
int nmodel_look_profile_save(const char* path) {
    const float* L = nmodel_look_live();
    if (!L) return 0;
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "SNC_MIKU_LOOK 1\nlook");
    for (int k = 0; k < 16; k++) fprintf(f, " %.9g", L[k]);
    fprintf(f, "\nlookx");
    for (int k = 0; k < NMODEL_LOOKX_N; k++) fprintf(f, " %.9g", g_look_x[k]);
    fprintf(f, "\n");
    fclose(f);
    return 16 + NMODEL_LOOKX_N;
}
int nmodel_look_profile_load(const char* path) {
    float* L = nmodel_look_live();
    FILE* f = fopen(path, "r");
    if (!L || !f) { if (f) fclose(f); return 0; }
    char line[1024]; int n = 0;
    g_look_x[3] = g_look_x[4] = g_look_x[11] = 0.0f;   /* a profile without a lookx line = anime shading off */
    g_look_x[12] = g_look_x[15] = g_look_x[16] = g_look_x[20] = 0.0f; g_look_x[21] = 1.0f;   /* (R21 too) */
    while (fgets(line, sizeof line, f)) {
        float v[16];
        if (sscanf(line, "look %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7,
                   v + 8, v + 9, v + 10, v + 11, v + 12, v + 13, v + 14, v + 15) == 16) {
            v[0] = 1.0f; memcpy(L, v, sizeof v); nmodel_look_apply(); n += 16;
        }
        if (!strncmp(line, "lookx ", 6)) {              /* 12 values (R20) or up to NMODEL_LOOKX_N (R21) */
            const char* q = line + 6; int k = 0;
            while (k < NMODEL_LOOKX_N) { char* e; float fv = strtof(q, &e); if (e == q) break; g_look_x[k++] = fv; q = e; }
            n += k;
        }
    }
    fclose(f);
    return n;
}
void nmodel_look_apply(void) {
    const float* L = nmodel_look_live();
    if (!L) return;
    float c[16];
    memcpy(c, L, sizeof c);
    for (u32 mi = 0; mi < g_nmodels; mi++) if (g_models[mi].look[0] > 0.5f) memcpy(g_models[mi].look, c, sizeof c);
}
u32* nmodel_substeps_ptr(void) {
    for (u32 mi = 0; mi < g_nmodels; mi++) if (g_models[mi].phx) return &g_models[mi].substeps;
    return NULL;
}
