/* Vertex stage on the CPU: decode GX vertices (VCD CP 0x50/0x60, VAT CP 0x70/0x80/0x90 + n, arrays CP 0xA0 base /
   0xB0 stride), then XF: position / normal matrices, projection, depth, two colour channels with lighting, and
   up to 8 texture-coordinate generators with the dual-texture post transform. Formulas follow Dolphin's
   VertexLoader*, VertexShaderGen and LightingShaderGen. */
#define GFX_RENDER_SIDE
#include "gfx.h"

#include <math.h>
#include <string.h>

static float xf_f(u32 a) { float f; u32 v = gx_xf[a]; memcpy(&f, &v, 4); return f; }

static u32 rd16(const u8* p) { return ((u32)p[0] << 8) | p[1]; }
static u32 rd32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

static const u32 comp_size[8] = {1, 1, 2, 2, 4, 0, 0, 0};
static const u32 color_size[8] = {2, 3, 4, 2, 3, 4, 0, 0};

/* x / 255.0f for every byte (the same values, without a division per component) */
static float g_u8f[256];
static void u8f_init(void) { if (g_u8f[255] == 0.0f) for (int i = 0; i < 256; i++) g_u8f[i] = i / 255.0f; }

static float read_comp(const u8* p, u32 fmt, float scale) {
    switch (fmt) {
    case 0: return p[0] * scale;
    case 1: return (s8)p[0] * scale;
    case 2: return rd16(p) * scale;
    case 3: return (s16)rd16(p) * scale;
    default: { u32 v = rd32(p); float f; memcpy(&f, &v, 4); return f; }
    }
}

static float normal_scale(u32 fmt) {
    switch (fmt) {
    case 0: return 1.0f / 128; case 1: return 1.0f / 64; case 2: return 1.0f / 32768; case 3: return 1.0f / 16384;
    default: return 1.0f;
    }
}

static void read_color(const u8* p, u32 fmt, float* c) {
    u32 r, g, b, a = 255;
    switch (fmt) {
    case 0: { u32 v = rd16(p); r = (v >> 11) << 3 | (v >> 13); g = ((v >> 5) & 63) << 2 | ((v >> 9) & 3);
              b = (v & 31) << 3 | ((v >> 2) & 7); break; }
    case 1: case 2: r = p[0]; g = p[1]; b = p[2]; break;
    case 3: { u32 v = rd16(p); r = (v >> 12) * 17; g = ((v >> 8) & 15) * 17; b = ((v >> 4) & 15) * 17;
              a = (v & 15) * 17; break; }
    case 4: { u32 v = ((u32)p[0] << 16) | (p[1] << 8) | p[2];
              r = (v >> 18) & 63; g = (v >> 12) & 63; b = (v >> 6) & 63; a = v & 63;
              r = r << 2 | r >> 4; g = g << 2 | g >> 4; b = b << 2 | b >> 4; a = a << 2 | a >> 4; break; }
    default: r = p[0]; g = p[1]; b = p[2]; a = p[3]; break;
    }
    c[0] = g_u8f[r]; c[1] = g_u8f[g]; c[2] = g_u8f[b]; c[3] = g_u8f[a];
}

/* attribute modes from VCD */
typedef struct {
    u32 pnmtx, texmtx[8], pos, nrm, col[2], tex[8];
    u32 a, b, c;
    u32 tel[8], tfm[8], tfrac[8];
} Fmt;

static void get_fmt_raw(u32 vat, Fmt* f) {
    u32 lo = gx_cp[0x50], hi = gx_cp[0x60];
    f->a = gx_cp[0x70 + vat]; f->b = gx_cp[0x80 + vat]; f->c = gx_cp[0x90 + vat];
    f->pnmtx = lo & 1;
    for (int i = 0; i < 8; i++) f->texmtx[i] = (lo >> (1 + i)) & 1;
    f->pos = (lo >> 9) & 3; f->nrm = (lo >> 11) & 3; f->col[0] = (lo >> 13) & 3; f->col[1] = (lo >> 15) & 3;
    for (int i = 0; i < 8; i++) f->tex[i] = (hi >> (2 * i)) & 3;
    u32 a = f->a, b = f->b, c = f->c;
    const u32 tel[8] = {(a >> 21) & 1, b & 1, (b >> 9) & 1, (b >> 18) & 1, (b >> 27) & 1, (c >> 5) & 1,
                        (c >> 14) & 1, (c >> 23) & 1};
    const u32 tfm[8] = {(a >> 22) & 7, (b >> 1) & 7, (b >> 10) & 7, (b >> 19) & 7, (b >> 28) & 7, (c >> 6) & 7,
                        (c >> 15) & 7, (c >> 24) & 7};
    const u32 tfr[8] = {(a >> 25) & 31, (b >> 4) & 31, (b >> 13) & 31, (b >> 22) & 31, c & 31, (c >> 9) & 31,
                        (c >> 18) & 31, (c >> 27) & 31};
    memcpy(f->tel, tel, sizeof tel); memcpy(f->tfm, tfm, sizeof tfm); memcpy(f->tfrac, tfr, sizeof tfr);
}

/* the format only changes with the VCD / VAT registers: one cached entry per VAT */
static struct { u32 key[5]; bool ok; u32 gen; Fmt f; u32 size; } g_fmt_cache[8];
static u32 vertex_size_raw(const Fmt* f);
static const Fmt* get_fmt(u32 vat, u32* size) {
    vat &= 7;
    if (g_fmt_cache[vat].ok && g_fmt_cache[vat].gen == g_gr_cp_gen) {      /* no CP register changed since */
        if (size) *size = g_fmt_cache[vat].size;
        return &g_fmt_cache[vat].f;
    }
    g_fmt_cache[vat].gen = g_gr_cp_gen;
    u32 key[5] = {gx_cp[0x50], gx_cp[0x60], gx_cp[0x70 + vat], gx_cp[0x80 + vat], gx_cp[0x90 + vat]};
    if (!g_fmt_cache[vat].ok || memcmp(g_fmt_cache[vat].key, key, sizeof key)) {
        get_fmt_raw(vat, &g_fmt_cache[vat].f);
        g_fmt_cache[vat].size = vertex_size_raw(&g_fmt_cache[vat].f);
        memcpy(g_fmt_cache[vat].key, key, sizeof key);
        g_fmt_cache[vat].ok = true;
    }
    if (size) *size = g_fmt_cache[vat].size;
    return &g_fmt_cache[vat].f;
}

static u32 attr_size(u32 mode, u32 direct) { return mode == 0 ? 0 : mode == 1 ? direct : mode == 2 ? 1 : 2; }

u32 gfx_vertex_size(u32 vat) {
    u32 n;
    get_fmt(vat, &n);
    return n;
}

static u32 vertex_size_raw(const Fmt* fp) {
    Fmt f = *fp;
    u32 n = f.pnmtx;
    for (int i = 0; i < 8; i++) n += f.texmtx[i];
    n += attr_size(f.pos, comp_size[(f.a >> 1) & 7] * ((f.a & 1) ? 3 : 2));
    {
        u32 nbt = (f.a >> 9) & 1, idx3 = (f.a >> 31) & 1;
        u32 bytes = attr_size(f.nrm, comp_size[(f.a >> 10) & 7] * (nbt ? 9 : 3));
        if (f.nrm >= 2 && nbt && idx3) bytes *= 3;
        n += bytes;
    }
    n += attr_size(f.col[0], color_size[(f.a >> 14) & 7]);
    n += attr_size(f.col[1], color_size[(f.a >> 18) & 7]);
    for (int i = 0; i < 8; i++) n += attr_size(f.tex[i], comp_size[f.tfm[i]] * (f.tel[i] ? 2 : 1));
    return n;
}

/* pointer to the data of an attribute: inline, or array[array] + index * stride */
static const u8* attr_ptr(const u8** p, u32 mode, u32 array, u32 direct_size) {
    if (mode == 1) { const u8* q = *p; *p += direct_size; return q; }
    u32 idx = mode == 2 ? (*p)[0] : rd16(*p);
    *p += mode == 2 ? 1 : 2;
    u32 a = gx_cp[0xA0 + array] + idx * gx_cp[0xB0 + array], o = a & 0x03FFFFFFu;
    if (o < SNC_RAM_SIZE) return (const u8*)(uintptr_t)SNC_RAM_HOST + o;   /* guest RAM at its fixed host address */
    return ram_at(a);
}

/* ---- XF helpers ---- */
static void mtx34(u32 row, const float* v, float* out, int rows) {   /* rows of 4 floats at posMatrices[row*4] */
    for (int r = 0; r < rows; r++) {
        u32 a = ((row + r) * 4) & 0xFF;
        out[r] = xf_f(a) * v[0] + xf_f(a + 1) * v[1] + xf_f(a + 2) * v[2] + xf_f(a + 3) * v[3];
    }
}

/* lighting, set up once per draw: per channel and part (0 colour, 1 alpha) the material / ambient sources and
   light settings; the lights' parameters as floats. Per vertex, a light's factor is computed once when colour and
   alpha use the same light settings (same result as computing it twice). */
typedef struct { float lpos[3], ldir[3], cosatt[3], distatt[3], col[4]; } Light;
typedef struct {
    bool mat_v, amb_v, on;
    float mat[4], amb[4];
    u32 mask, diffuse, att;
} Part;
typedef struct { Part part[2]; bool shared; } Chan;
static Light g_lights[8];

static void light_setup(int ch, Chan* c) {
    for (int part = 0; part < 2; part++) {
        Part* q = &c->part[part];
        u32 ctl = gx_xf[(part ? 0x1010 : 0x100E) + ch];
        u32 mc = gx_xf[0x100C + ch], ac = gx_xf[0x100A + ch];
        q->mat_v = ctl & 1; q->amb_v = (ctl & 0x40) != 0; q->on = (ctl & 2) != 0;
        for (int k = 0; k < 4; k++) {
            q->mat[k] = g_u8f[(mc >> (24 - 8 * k)) & 255];
            q->amb[k] = g_u8f[(ac >> (24 - 8 * k)) & 255];
        }
        q->mask = ((ctl >> 2) & 15) | (((ctl >> 11) & 15) << 4);
        q->diffuse = (ctl >> 7) & 3; q->att = (ctl >> 9) & 3;
    }
    c->shared = c->part[0].on && c->part[1].on && c->part[0].mask == c->part[1].mask &&
                c->part[0].diffuse == c->part[1].diffuse && c->part[0].att == c->part[1].att;
}
static void lights_load(void) {
    for (int i = 0; i < 8; i++) {
        u32 L = 0x600 + 16 * i;
        Light* l = &g_lights[i];
        for (int k = 0; k < 3; k++) {
            l->lpos[k] = xf_f(L + 10 + k); l->ldir[k] = xf_f(L + 13 + k);
            l->cosatt[k] = xf_f(L + 4 + k); l->distatt[k] = xf_f(L + 7 + k);
        }
        u32 lc = gx_xf[L + 3];
        for (int k = 0; k < 4; k++) l->col[k] = g_u8f[(lc >> (24 - 8 * k)) & 255];
    }
}

static float light_factor(const Light* l, u32 diffuse, u32 att, const float* pos, const float* nrm) {
    float d[3] = {l->lpos[0] - pos[0], l->lpos[1] - pos[1], l->lpos[2] - pos[2]};
    float attn = 1.0f;
    if (att == 3) {                                       /* spot */
        float dist2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], dist = sqrtf(dist2);
        if (dist > 0) { d[0] /= dist; d[1] /= dist; d[2] /= dist; }
        float c = d[0] * l->ldir[0] + d[1] * l->ldir[1] + d[2] * l->ldir[2];
        if (c < 0) c = 0;
        float num = l->cosatt[0] + l->cosatt[1] * c + l->cosatt[2] * c * c;
        float den = l->distatt[0] + l->distatt[1] * dist + l->distatt[2] * dist2;
        attn = (num > 0 ? num : 0) / (den != 0 ? den : 1e-30f);
    } else if (att == 1) {                                /* specular */
        float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len > 0) { d[0] /= len; d[1] /= len; d[2] /= len; }
        float nd = nrm[0] * d[0] + nrm[1] * d[1] + nrm[2] * d[2];
        float h = nrm[0] * l->ldir[0] + nrm[1] * l->ldir[1] + nrm[2] * l->ldir[2];
        float a = nd >= 0 ? (h > 0 ? h : 0) : 0;
        float num = l->cosatt[0] + l->cosatt[1] * a + l->cosatt[2] * a * a;
        float den = l->distatt[0] + l->distatt[1] * a + l->distatt[2] * a * a;
        attn = (num > 0 ? num : 0) / (den != 0 ? den : 1e-30f);
    } else {
        float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len > 0) { d[0] /= len; d[1] /= len; d[2] /= len; }
    }
    float dot = nrm[0] * d[0] + nrm[1] * d[1] + nrm[2] * d[2];
    return diffuse == 0 ? attn : diffuse == 1 ? dot * attn : (dot > 0 ? dot : 0) * attn;
}

static void lighting(const Chan* c, const float* pos, const float* nrm, const float* vcol, float* out) {
    float lacc[2][4], fac[8];
    if (c->shared) {
        u32 m = c->part[0].mask;
        for (int i = 0; i < 8; i++)
            if (m & (1u << i)) fac[i] = light_factor(&g_lights[i], c->part[0].diffuse, c->part[0].att, pos, nrm);
    }
    for (int part = 0; part < 2; part++) {
        const Part* q = &c->part[part];
        float* acc = lacc[part];
        float mat[4], amb[4];
        for (int k = 0; k < 4; k++) { mat[k] = q->mat_v ? vcol[k] : q->mat[k]; amb[k] = q->amb_v ? vcol[k] : q->amb[k]; }
        if (q->on) {
            memcpy(acc, amb, sizeof amb);
            for (int i = 0; i < 8; i++) {
                if (!(q->mask & (1u << i))) continue;
                float f = c->shared ? fac[i] : light_factor(&g_lights[i], q->diffuse, q->att, pos, nrm);
                for (int k = 0; k < 4; k++) acc[k] += f * g_lights[i].col[k];
            }
            for (int k = 0; k < 4; k++) {
                float l = acc[k] < 0 ? 0 : acc[k] > 1 ? 1 : acc[k];
                acc[k] = mat[k] * l;
            }
        } else {
            memcpy(acc, mat, sizeof mat);
        }
    }
    out[0] = lacc[0][0]; out[1] = lacc[0][1]; out[2] = lacc[0][2]; out[3] = lacc[1][3];
}


/* mesh cache (gfx_queue.c): which array elements a draw reads - the walk of gfx_fetch_vertices, indices only */
void gfx_index_extents(u32 vat, const u8* data, u32 count, u32* maxidx) {
    const Fmt f = *get_fmt(vat, NULL);
    const u8* p = data;
    u32 nbt = (f.a >> 9) & 1, idx3 = (f.a >> 31) & 1;
    u32 dpos = comp_size[(f.a >> 1) & 7] * ((f.a & 1) ? 3 : 2);
    u32 dnrm = comp_size[(f.a >> 10) & 7] * (nbt ? 9 : 3);
    u32 dcol[2] = {color_size[(f.a >> 14) & 7], color_size[(f.a >> 18) & 7]};
    u32 lead = f.pnmtx;
    for (int i = 0; i < 8; i++) lead += f.texmtx[i];
#define IDX_(mode, arr) do { u32 ix_ = (mode) == 2 ? p[0] : rd16(p); p += (mode) == 2 ? 1 : 2; \
                             if (maxidx[arr] == 0xFFFFFFFFu || ix_ > maxidx[arr]) maxidx[arr] = ix_; } while (0)
    for (u32 v = 0; v < count; v++) {
        p += lead;
        if (f.pos == 1) p += dpos; else if (f.pos >= 2) IDX_(f.pos, 0);
        if (f.nrm == 1) p += dnrm;
        else if (f.nrm >= 2) { IDX_(f.nrm, 1); if (nbt && idx3) { IDX_(f.nrm, 1); IDX_(f.nrm, 1); } }
        for (int c = 0; c < 2; c++) { if (f.col[c] == 1) p += dcol[c]; else if (f.col[c] >= 2) IDX_(f.col[c], 2 + c); }
        for (int i = 0; i < 8; i++) {
            if (f.tex[i] == 1) p += comp_size[f.tfm[i]] * (f.tel[i] ? 2 : 1);
            else if (f.tex[i] >= 2) IDX_(f.tex[i], 4 + i);
        }
    }
#undef IDX_
}

/* attribute fetch only (GPU vertex stage): the same reads as gfx_decode_vertices, no XF */
u32 gfx_fetch_vertices(u32 vat, const u8* data, u32 count, GfxRawVertex* out) {
    const Fmt f = *get_fmt(vat, NULL);
    const u8* p = data;
    u32 ma = gx_cp[0x30], mb = gx_cp[0x40];
    float pscale = 1.0f / (1u << ((f.a >> 4) & 31));
    u32 pfmt = (f.a >> 1) & 7, pn = (f.a & 1) ? 3 : 2;
    u32 nfmt = (f.a >> 10) & 7, nbt = (f.a >> 9) & 1, idx3 = (f.a >> 31) & 1;
    float nscale = normal_scale(nfmt);
    u8f_init();
    const SkinActive* sk = f.pos >= 2 ? skin_find(gx_cp[0xA0]) : NULL;   /* GPU skinning: a posed array */
    bool sk_nrm = sk && f.nrm >= 2 && !(nbt && idx3) && gx_cp[0xA1] == sk->nrm_out;
    for (u32 v = 0; v < count; v++) {
        GfxRawVertex* o = &out[v];
        o->midx[0] = (u8)(ma & 63);
        o->midx[1] = (u8)((ma >> 6) & 63); o->midx[2] = (u8)((ma >> 12) & 63);
        o->midx[3] = (u8)((ma >> 18) & 63); o->midx[4] = (u8)((ma >> 24) & 63);
        o->midx[5] = (u8)(mb & 63); o->midx[6] = (u8)((mb >> 6) & 63);
        o->midx[7] = (u8)((mb >> 12) & 63); o->midx[8] = (u8)((mb >> 18) & 63);
        o->midx[9] = f.nrm ? 1 : 0; o->midx[10] = o->midx[11] = 0;
        memset(o->bones, 0, sizeof o->bones + sizeof o->weights + sizeof o->pad);
        if (f.pnmtx) o->midx[0] = *p++ & 63;
        for (int i = 0; i < 8; i++) if (f.texmtx[i]) o->midx[1 + i] = *p++ & 63;
        o->pos[0] = o->pos[1] = o->pos[2] = 0;
        u32 sk_i = 0;
        if (sk) sk_i = f.pos == 2 ? p[0] : rd16(p);
        if (f.pos) {
            const u8* q = attr_ptr(&p, f.pos, 0, comp_size[pfmt] * pn);
            for (u32 k = 0; k < pn; k++) o->pos[k] = read_comp(q + k * comp_size[pfmt], pfmt, pscale);
        }
        o->nrm[0] = 0; o->nrm[1] = 0; o->nrm[2] = 1;
        u32 sk_n = 0;
        if (sk_nrm) sk_n = f.nrm == 2 ? p[0] : rd16(p);
        if (f.nrm) {
            const u8* q;
            if (f.nrm >= 2 && nbt && idx3) {
                q = attr_ptr(&p, f.nrm, 1, 0);
                (void)attr_ptr(&p, f.nrm, 1, 0); (void)attr_ptr(&p, f.nrm, 1, 0);
            } else {
                q = attr_ptr(&p, f.nrm, 1, comp_size[nfmt] * 3 * (nbt ? 3 : 1));
            }
            for (int k = 0; k < 3; k++) o->nrm[k] = read_comp(q + k * comp_size[nfmt], nfmt, nscale);
        }
        if (sk && sk_i < sk->count) {                 /* bind pose + bones: the vertex shader skins it */
            for (int k = 0; k < 3; k++) o->pos[k] = read_comp(sk->pos_in + 12 * sk_i + 4 * k, 4, 1.0f);
            if (sk_nrm && sk_n < sk->count)
                for (int k = 0; k < 3; k++) o->nrm[k] = read_comp(sk->nrm_in + 12 * sk_n + 4 * k, 4, 1.0f);
            if (sk->type == 2) {
                o->bones[0] = sk->indices[2 * sk_i]; o->bones[1] = sk->indices[2 * sk_i + 1];
                o->weights[0] = sk->weights[2 * sk_i]; o->weights[1] = sk->weights[2 * sk_i + 1];
            } else if (sk->type == 4) {
                for (int k = 0; k < 4; k++) { o->bones[k] = sk->indices[4 * sk_i + k]; o->weights[k] = sk->weights[4 * sk_i + k]; }
            } else {
                for (int k = 0; k < 3; k++) { o->bones[k] = sk->indices[3 * sk_i + k]; o->weights[k] = sk->weights[3 * sk_i + k]; }
            }
            o->midx[9] |= 2;
            o->pad[0] = sk_i | 0x80000000u; o->pad[1] = sk_n;     /* for the model dump (nmodel.c) */
        }
        for (int c = 0; c < 2; c++) {
            o->col[c][0] = o->col[c][1] = o->col[c][2] = o->col[c][3] = 255;
            if (!f.col[c]) continue;
            u32 fmt = (f.a >> (c ? 18 : 14)) & 7;
            float cf[4];
            read_color(attr_ptr(&p, f.col[c], 2 + c, color_size[fmt]), fmt, cf);
            for (int k = 0; k < 4; k++) o->col[c][k] = (u8)(cf[k] * 255.0f + 0.5f);
        }
        for (int t = 0; t < 8; t++) {
            o->tex[t][0] = o->tex[t][1] = 0;
            if (!f.tex[t]) continue;
            u32 fmt = f.tfm[t], n = f.tel[t] ? 2 : 1;
            float s = 1.0f / (1u << f.tfrac[t]);
            const u8* q = attr_ptr(&p, f.tex[t], 4 + t, comp_size[fmt] * n);
            for (u32 k = 0; k < n; k++) o->tex[t][k] = read_comp(q + k * comp_size[fmt], fmt, s);
        }
    }
    return (u32)(p - data);
}

u32 gfx_decode_vertices(u32 vat, const u8* data, u32 count, GfxVertex* out) {
    const Fmt f = *get_fmt(vat, NULL);
    const u8* p = data;
    u32 ma = gx_cp[0x30], mb = gx_cp[0x40];
    u32 numchan = gx_xf[0x1009] & 3, numtex = gx_xf[0x103F] & 15;
    float proj[6];
    for (int i = 0; i < 6; i++) proj[i] = xf_f(0x1020 + i);
    bool ortho = gx_xf[0x1026] != 0;
    float zrange = xf_f(0x101C), farz = xf_f(0x101F);
    /* vertex rounding (as Dolphin's, only above 1x internal resolution): 2D (orthographic) vertices snapped to the
       native pixel grid, ceil(e - 0.5), so each draw covers exactly the native pixels it covers at 1x. Without it a
       draw's half-pixel offset spills into a neighbouring pixel at k x: the race screen's glow (20 strips of 32
       pixels, each copied and drawn back additively) showed a bright seam every 32 native pixels. */
    const bool vround = ortho && g_gfx_res > 1;
    float vr_w = 0, vr_h = 0, vr_x0 = 0, vr_y0 = 0;
    if (vround) {
        vr_w = fabsf(xf_f(0x101A)); vr_h = fabsf(xf_f(0x101B));
        int xoff = (int)(gx_bp[0x59] & 0x3FF) * 2, yoff = (int)((gx_bp[0x59] >> 10) & 0x3FF) * 2;
        vr_x0 = xf_f(0x101D) - vr_w - (float)xoff;               /* viewport left / top in EFB pixels */
        vr_y0 = xf_f(0x101E) - vr_h - (float)yoff;
    }
    bool dual = gx_xf[0x1012] & 1;
    float pscale = 1.0f / (1u << ((f.a >> 4) & 31));
    /* channel setups and light parameters only change with their XF registers: kept until then */
    u8f_init();
    static Chan chan[2];
    static u32 chan_gen, light_gen;
    if (numchan && chan_gen != g_gr_chan_gen) {
        for (int c = 0; c < 2; c++) light_setup(c, &chan[c]);
        chan_gen = g_gr_chan_gen;
    }
    if (numchan && light_gen != g_gr_light_gen) { lights_load(); light_gen = g_gr_light_gen; }
    for (u32 v = 0; v < count; v++) {
        GfxVertex* o = &out[v];
        u32 pnidx = ma & 63;
        u32 tmidx[8] = {(ma >> 6) & 63, (ma >> 12) & 63, (ma >> 18) & 63, (ma >> 24) & 63,
                        mb & 63, (mb >> 6) & 63, (mb >> 12) & 63, (mb >> 18) & 63};
        if (f.pnmtx) pnidx = *p++ & 63;
        for (int i = 0; i < 8; i++) if (f.texmtx[i]) tmidx[i] = *p++ & 63;
        float pos[4] = {0, 0, 0, 1}, nrm[3] = {0, 0, 1}, col[2][4] = {{1, 1, 1, 1}, {1, 1, 1, 1}}, tc[8][2];
        bool has_nrm = false;
        if (f.pos) {
            u32 fmt = (f.a >> 1) & 7, n = (f.a & 1) ? 3 : 2;
            const u8* q = attr_ptr(&p, f.pos, 0, comp_size[fmt] * n);
            for (u32 k = 0; k < n; k++) pos[k] = read_comp(q + k * comp_size[fmt], fmt, pscale);
        }
        if (f.nrm) {
            u32 fmt = (f.a >> 10) & 7, nbt = (f.a >> 9) & 1, idx3 = (f.a >> 31) & 1;
            u32 vsz = comp_size[fmt] * 3;
            const u8* q;
            if (f.nrm >= 2 && nbt && idx3) {                    /* three indices: N, B, T */
                q = attr_ptr(&p, f.nrm, 1, 0);
                (void)attr_ptr(&p, f.nrm, 1, 0); (void)attr_ptr(&p, f.nrm, 1, 0);
            } else {
                q = attr_ptr(&p, f.nrm, 1, vsz * (nbt ? 3 : 1));
            }
            for (int k = 0; k < 3; k++) nrm[k] = read_comp(q + k * comp_size[fmt], fmt, normal_scale(fmt));
            has_nrm = true;
        }
        for (int c = 0; c < 2; c++) {
            if (!f.col[c]) continue;
            u32 fmt = (f.a >> (c ? 18 : 14)) & 7;
            read_color(attr_ptr(&p, f.col[c], 2 + c, color_size[fmt]), fmt, col[c]);
        }
        for (int t = 0; t < 8; t++) {
            tc[t][0] = tc[t][1] = 0;
            if (!f.tex[t]) continue;
            u32 fmt = f.tfm[t], n = f.tel[t] ? 2 : 1;
            float s = 1.0f / (1u << f.tfrac[t]);
            const u8* q = attr_ptr(&p, f.tex[t], 4 + t, comp_size[fmt] * n);
            for (u32 k = 0; k < n; k++) tc[t][k] = read_comp(q + k * comp_size[fmt], fmt, s);
        }

        /* position: model -> view */
        float vp[3];
        mtx34(pnidx, pos, vp, 3);
        float vn[3] = {0, 0, 1};
        if (has_nrm) {
            u32 nb = 0x400 + 3 * (pnidx & 31);
            for (int r = 0; r < 3; r++)
                vn[r] = xf_f(nb + 3 * r) * nrm[0] + xf_f(nb + 3 * r + 1) * nrm[1] + xf_f(nb + 3 * r + 2) * nrm[2];
            float l = sqrtf(vn[0] * vn[0] + vn[1] * vn[1] + vn[2] * vn[2]);
            if (l > 0) { vn[0] /= l; vn[1] /= l; vn[2] /= l; }
        }
        /* projection */
        float cx, cy, cz, cw;
        if (!ortho) { cx = proj[0] * vp[0] + proj[1] * vp[2]; cy = proj[2] * vp[1] + proj[3] * vp[2];
                      cz = proj[4] * vp[2] + proj[5]; cw = -vp[2]; }
        else { cx = proj[0] * vp[0] + proj[1]; cy = proj[2] * vp[1] + proj[3]; cz = proj[4] * vp[2] + proj[5]; cw = 1; }
        /* depth: GX z = farZ + zRange * z/w, in 24-bit units -> GL clip z */
        float zgl = 2.0f * (farz * cw + zrange * cz) / 16777215.0f - cw;
        o->pos[0] = cx; o->pos[1] = cy; o->pos[2] = zgl; o->pos[3] = cw;
        if (vround && vr_w > 0 && vr_h > 0) {
            float X = vr_x0 + (cx + 1.0f) * vr_w, Y = vr_y0 + (1.0f - cy) * vr_h;   /* EFB x, row */
            X = ceilf(X - 0.502f); Y = ceilf(Y - 0.502f);   /* tolerance: strip edges land at 64.5001 or 64.4999 */
            o->pos[0] = (X - vr_x0) / vr_w - 1.0f;
            o->pos[1] = 1.0f - (Y - vr_y0) / vr_h;
        }

        /* colour channels */
        for (int c = 0; c < 2; c++) {
            if ((u32)c < numchan) lighting(&chan[c], vp, vn, col[c], o->col[c]);
            else { o->col[c][0] = o->col[c][1] = o->col[c][2] = o->col[c][3] = 0; }
        }
        /* texgen */
        for (u32 t = 0; t < GFX_MAX_TEXGEN; t++) {
            float* r = o->tex[t];
            r[0] = r[1] = 0; r[2] = 1;
            if (t >= numtex) continue;
            u32 info = gx_xf[0x1040 + t];
            u32 type = (info >> 4) & 7, src = (info >> 7) & 31, stq = (info >> 1) & 1, abc1 = (info >> 2) & 1;
            if (type == 2 || type == 3) {                           /* from colour channel 0 / 1 */
                r[0] = o->col[type - 2][0]; r[1] = o->col[type - 2][1];
                continue;
            }
            float in[4] = {0, 0, 1, 1};
            switch (src) {
            case 0: in[0] = pos[0]; in[1] = pos[1]; in[2] = pos[2]; break;
            case 1: in[0] = nrm[0]; in[1] = nrm[1]; in[2] = nrm[2]; break;
            case 2: in[0] = col[0][0]; in[1] = col[0][1]; in[2] = col[0][2]; break;
            default:
                if (src >= 5 && src <= 12) { in[0] = tc[src - 5][0]; in[1] = tc[src - 5][1]; }
                break;
            }
            if (!abc1) in[2] = 1.0f;
            if (type == 1) {                                        /* emboss: keep the source coordinate */
                u32 s = (info >> 12) & 7;
                r[0] = out[v].tex[s][0]; r[1] = out[v].tex[s][1]; r[2] = out[v].tex[s][2];
                continue;
            }
            float res[3] = {0, 0, 1};
            mtx34(tmidx[t], in, res, stq ? 3 : 2);
            if (!stq) res[2] = 1.0f;
            if (dual) {
                u32 pi = gx_xf[0x1050 + t];
                float q[4] = {res[0], res[1], res[2], 1};
                if (pi & 0x100) {
                    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                    if (l > 0) { q[0] /= l; q[1] /= l; q[2] /= l; }
                }
                u32 base = 0x500 + (pi & 63) * 4;
                for (int k = 0; k < 3; k++)
                    res[k] = xf_f(base + 4 * k) * q[0] + xf_f(base + 4 * k + 1) * q[1] + xf_f(base + 4 * k + 2) * q[2] +
                             xf_f(base + 4 * k + 3) * q[3];
            }
            r[0] = res[0]; r[1] = res[1]; r[2] = res[2];
        }
    }
    return (u32)(p - data);
}
