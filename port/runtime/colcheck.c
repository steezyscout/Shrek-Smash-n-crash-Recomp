/* Collision checks shared by the SnC tool and the level editor: see colcheck.h. */
#include "colcheck.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- colours (RGBA, as the tool's) ---- */
static const struct { float thr; uint32_t c; } CC_SLOPES[] = {{0.70f, 0x30FF3040}, {0.30f, 0xFF900060}, {-0.30f, 0x2080FF40}, {-2.0f, 0xFF202060}};
static const struct { uint32_t mat, c; } CC_PALETTE[] = {{0x00, 0xFFFFFF40}, {0x07, 0x30FF3040}, {0x08, 0xFFFF0040}, {0x0D, 0x00A0FF40},
    {0x0F, 0xFF800040}, {0x11, 0x00FFFF40}, {0x12, 0x8040FF40}, {0x13, 0xFF000050}, {0x1A, 0xA0602040}, {0x23, 0xFF80C040}};

void cc_project(const float* n, const float* c0, const float* v, float eps, float* o) {
    float d = eps - ((v[0] - c0[0]) * n[0] + (v[1] - c0[1]) * n[1] + (v[2] - c0[2]) * n[2]);
    o[0] = v[0] + d * n[0]; o[1] = v[1] + d * n[1]; o[2] = v[2] + d * n[2];
}
void cc_clip(const CcPg* in, const float* d, float c, CcPg* out) {       /* keep cc_dot(d, p) >= c */
    out->n = 0;
    for (int i = 0; i < in->n; i++) {
        const float *p = in->p[i], *q = in->p[(i + 1) % in->n];
        float sp = cc_dot(d, p) - c, sq = cc_dot(d, q) - c;
        if (sp >= 0 && out->n < CC_MAXP) { memcpy(out->p[out->n++], p, 12); }
        if ((sp >= 0) != (sq >= 0) && out->n < CC_MAXP) {
            float t = sp / (sp - sq);
            for (int k = 0; k < 3; k++) out->p[out->n][k] = p[k] + (q[k] - p[k]) * t;
            out->n++;
        }
    }
    if (out->n < 3) out->n = 0;
}
float cc_area(const CcPg* g, const float* n) {
    float s[3] = {0, 0, 0}, c[3];
    for (int i = 0; i < g->n; i++) { cc_cross(g->p[i], g->p[(i + 1) % g->n], c); for (int k = 0; k < 3; k++) s[k] += c[k]; }
    return cc_dot(s, n) / 2;
}
/* ear clipping -> triangles (as dlbuild._triangulate) */
int cc_triangulate(const CcPg* g, const float* n, CcPg* tris, int max) {
    int idx[CC_MAXP], m = g->n, nt = 0;
    for (int i = 0; i < m; i++) idx[i] = i;
    if (cc_area(g, n) < 0) for (int i = 0; i < m / 2; i++) { int t = idx[i]; idx[i] = idx[m - 1 - i]; idx[m - 1 - i] = t; }
    for (int guard = 0; m > 3 && guard < 1000; guard++) {
        bool cut = false;
        for (int k = 0; k < m; k++) {
            const float *a = g->p[idx[(k + m - 1) % m]], *b = g->p[idx[k]], *c = g->p[idx[(k + 1) % m]];
            float ab[3], bc[3], cr[3];
            cc_sub(b, a, ab); cc_sub(c, b, bc); cc_cross(ab, bc, cr);
            if (cc_dot(cr, n) <= 0) continue;
            bool inside = false;
            for (int j = 0; j < m && !inside; j++) {
                const float* p = g->p[idx[j]];
                if (p == a || p == b || p == c) continue;
                const float* e[3][2] = {{a, b}, {b, c}, {c, a}};
                bool all = true;
                for (int s = 0; s < 3 && all; s++) {
                    float d1[3], d2[3], x[3];
                    cc_sub(e[s][1], e[s][0], d1); cc_sub(p, e[s][0], d2); cc_cross(d1, d2, x);
                    if (!(cc_dot(x, n) > 0)) all = false;
                }
                inside = all;
            }
            if (inside) continue;
            if (nt < max) { tris[nt].n = 3; memcpy(tris[nt].p[0], a, 12); memcpy(tris[nt].p[1], b, 12); memcpy(tris[nt].p[2], c, 12); nt++; }
            for (int j = k; j < m - 1; j++) idx[j] = idx[j + 1];
            m--;
            cut = true;
            break;
        }
        if (!cut) break;
    }
    if (m == 3 && nt < max) { tris[nt].n = 3; for (int j = 0; j < 3; j++) memcpy(tris[nt].p[j], g->p[idx[j]], 12); nt++; }
    return nt;
}

uint32_t cc_slope_color(float ny) {
    for (int i = 0; i < 4; i++) if (ny >= CC_SLOPES[i].thr) return CC_SLOPES[i].c;
    return CC_SLOPES[3].c;
}
uint32_t cc_mat_color(uint32_t mat) {
    if (mat == CC_WALL_MAT) return CC_WALL_FILL;
    for (size_t i = 0; i < sizeof CC_PALETTE / sizeof CC_PALETTE[0]; i++) if (CC_PALETTE[i].mat == mat) return CC_PALETTE[i].c;
    return CC_PAL_DEFAULT;
}
uint32_t cc_speed_color(uint32_t mat, const float* fric, const float* res, int nmat) {
    if (mat == CC_WALL_MAT) return 0;
    float f = mat < (uint32_t)nmat ? fric[mat] : 1.5f, r = mat < (uint32_t)nmat ? res[mat] : 0.0f;
    float frac = 1.0f / (1.0f + 2.1f * (r > 0 ? r : 0));
    if (f < 1.5f) frac -= 0.2f * (1.5f - f) / 0.5f;
    float t = (frac - 0.5f) / 0.5f; t = t < 0 ? 0 : t > 1 ? 1 : t;
    float h = 120.0f * t, x = 1 - fabsf(fmodf(h / 60.0f, 2) - 1);
    float rr = h < 60 ? 1.0f : x, gg = h < 60 ? x : 1.0f;
    return ((uint32_t)(rr * 255) << 24) | ((uint32_t)(gg * 255) << 16) | 0x50u;
}

void cc_push(CcBuf* b, const float* p, uint32_t rgba) {
    if (b->n == b->cap) { b->cap = b->cap ? b->cap * 2 : 4096; b->v = (CcVtx*)realloc(b->v, sizeof(CcVtx) * b->cap); }
    CcVtx* v = &b->v[b->n++];
    v->p[0] = p[0]; v->p[1] = p[1]; v->p[2] = p[2];
    v->c[0] = (uint8_t)(rgba >> 24); v->c[1] = (uint8_t)(rgba >> 16); v->c[2] = (uint8_t)(rgba >> 8); v->c[3] = (uint8_t)rgba;
}
void cc_fan(CcBuf* b, const CcPg* g, uint32_t col) {
    if (!(col & 0xFF)) return;
    for (int j = 1; j + 1 < g->n; j++) { cc_push(b, g->p[0], col); cc_push(b, g->p[j], col); cc_push(b, g->p[j + 1], col); }
}
void cc_line(CcBuf* b, const float* a, const float* c, uint32_t col) { cc_push(b, a, col); cc_push(b, c, col); }
void cc_lift(CcPg* g, const float* n, float e) { for (int i = 0; i < g->n; i++) for (int k = 0; k < 3; k++) g->p[i][k] += e * n[k]; }

/* a convex piece cut into alternating diagonal stripes (dlbuild.stripes) */
void cc_stripes(CcBuf* b, const CcPg* piece, const float* n, uint32_t ca, uint32_t cb, float width) {
    float t[3], u[3], d[3], up[3] = {0, 1, 0}, x1[3] = {1, 0, 0};
    if (fabsf(n[1]) < 0.9f) cc_cross(n, up, t); else memcpy(t, x1, 12);
    cc_cross(n, t, u);
    for (int k = 0; k < 3; k++) d[k] = t[k] + u[k];
    float ln = sqrtf(cc_dot(d, d)); if (ln < 1e-9f) ln = 1;
    for (int k = 0; k < 3; k++) d[k] /= ln;
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < piece->n; i++) { float s = cc_dot(d, piece->p[i]); lo = s < lo ? s : lo; hi = s > hi ? s : hi; }
    int bands = 0;
    for (float kk = floorf(lo / width); kk * width < hi && bands < 400; kk += 1, bands++) {
        CcPg a, c; float nd[3] = {-d[0], -d[1], -d[2]};
        cc_clip(piece, d, kk * width, &a);
        if (!a.n) continue;
        cc_clip(&a, nd, -(kk + 1) * width, &c);
        if (c.n) cc_fan(b, &c, ((long)kk % 2 == 0) ? ca : cb);
    }
}

/* concave polygon -> pieces without collision (into b) and the core's outline (into l); dlbuild.concave_hole */
bool cc_concave(CcBuf* b, CcBuf* l, const CcPoly* p) {
    if (p->k < 4) return false;
    CcPg pts; pts.n = p->k;
    for (int i = 0; i < p->k; i++) cc_project(p->n, p->c[0], p->c[i], 0, pts.p[i]);
    float sgn = cc_area(&pts, p->n) >= 0 ? 1.0f : -1.0f;
    float hd[16][3], hc[16];
    for (int i = 0; i < p->k; i++) {
        float e[3]; cc_sub(pts.p[(i + 1) % p->k], pts.p[i], e);
        cc_cross(p->n, e, hd[i]); for (int k = 0; k < 3; k++) hd[i][k] *= sgn;
        hc[i] = cc_dot(hd[i], pts.p[i]) - 1e-4f;
    }
    CcPg core = pts, tmp;
    for (int i = 0; i < p->k && core.n; i++) { cc_clip(&core, hd[i], hc[i], &tmp); core = tmp; }
    float full = fabsf(cc_area(&pts, p->n)), miss = full - (core.n ? fabsf(cc_area(&core, p->n)) : 0);
    if (full <= 0 || miss / full <= 0.01f) return false;
    CcPg tris[CC_MAXP];
    int nt = cc_triangulate(&pts, p->n, tris, CC_MAXP);
    float sum = 0; for (int i = 0; i < nt; i++) sum += fabsf(cc_area(&tris[i], p->n));
    if (fabsf(sum - full) > 0.01f * full) {                      /* self-crossing: stripe all of it */
        nt = 0;
        for (int j = 1; j + 1 < pts.n && nt < CC_MAXP; j++) {
            tris[nt].n = 3; memcpy(tris[nt].p[0], pts.p[0], 12); memcpy(tris[nt].p[1], pts.p[j], 12); memcpy(tris[nt].p[2], pts.p[j + 1], 12); nt++;
        }
    }
    for (int t = 0; t < nt; t++)
        for (int k = 0; k < p->k; k++) {                          /* outside edge k, inside edges 0..k-1 */
            float nd[3] = {-hd[k][0], -hd[k][1], -hd[k][2]};
            CcPg piece; cc_clip(&tris[t], nd, -hc[k], &piece);
            for (int k2 = 0; k2 < k && piece.n; k2++) { cc_clip(&piece, hd[k2], hc[k2], &tmp); piece = tmp; }
            if (piece.n && fabsf(cc_area(&piece, p->n)) > 1e-6f) { cc_lift(&piece, p->n, CC_HOLE_EPS); cc_stripes(b, &piece, p->n, CC_HOLE_A, CC_HOLE_B, CC_STRIPE); }
        }
    if (core.n) {
        cc_lift(&core, p->n, CC_LINE_EPS);
        for (int i = 0; i < core.n; i++) cc_line(l, core.p[i], core.p[(i + 1) % core.n], CC_HOLE_LINE);
    }
    return true;
}

bool cc_is_broken(const CcPoly* p) {
    for (int j = 0; j < p->k; j++) {
        float d[3]; cc_sub(p->c[j], p->c[(j + 1) % p->k], d);
        if (cc_dot(d, d) < 0.005f * 0.005f) return true;
    }
    return false;
}

/* thin walls (dlbuild.thin_walls): faces back to back, overlapping 3+ units both ways */
void cc_extent(const float* n, CcPg* pcs, int np, float* w, float* h) {
    float t[3], v[3], up[3] = {0, 1, 0}, x1[3] = {1, 0, 0};
    if (fabsf(n[1]) < 0.9f) cc_cross(n, up, t); else memcpy(t, x1, 12);
    float ln = sqrtf(cc_dot(t, t)); if (ln < 1e-9f) ln = 1;
    for (int k = 0; k < 3; k++) t[k] /= ln;
    cc_cross(n, t, v);
    float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
    for (int i = 0; i < np; i++) for (int j = 0; j < pcs[i].n; j++) {
        float s = cc_dot(t, pcs[i].p[j]), r = cc_dot(v, pcs[i].p[j]);
        a0 = s < a0 ? s : a0; a1 = s > a1 ? s : a1; b0 = r < b0 ? r : b0; b1 = r > b1 ? r : b1;
    }
    *w = a1 - a0; *h = b1 - b0;
}
int cc_overlap(const float* n, const CcPg* pa, const CcPoly* qb, CcPg* out, int max) {
    CcPg pb; pb.n = qb->k;
    for (int i = 0; i < qb->k; i++) cc_project(n, pa->p[0], qb->c[i], 0, pb.p[i]);
    CcPg ta[CC_MAXP], tb[CC_MAXP];
    int na = pa->n > 3 ? cc_triangulate(pa, n, ta, CC_MAXP) : (ta[0] = *pa, 1);
    int nb = pb.n > 3 ? cc_triangulate(&pb, n, tb, CC_MAXP) : (tb[0] = pb, 1);
    int no = 0;
    for (int j = 0; j < nb; j++) {
        float sg = cc_area(&tb[j], n) >= 0 ? 1.0f : -1.0f, hd[3][3], hc[3];
        for (int e = 0; e < 3; e++) {
            float d[3]; cc_sub(tb[j].p[(e + 1) % 3], tb[j].p[e], d);
            cc_cross(n, d, hd[e]); for (int k = 0; k < 3; k++) hd[e][k] *= sg;
            hc[e] = cc_dot(hd[e], tb[j].p[e]) - 1e-4f;
        }
        for (int i = 0; i < na && no < max; i++) {
            CcPg piece = ta[i], tmp;
            for (int e = 0; e < 3 && piece.n; e++) { cc_clip(&piece, hd[e], hc[e], &tmp); piece = tmp; }
            if (piece.n && fabsf(cc_area(&piece, n)) > 1e-3f) out[no++] = piece;
        }
    }
    return no;
}
void cc_thin_walls(const CcPoly* polys, int n, CcBuf* b, CcBuf* l, uint32_t* pairs, uint32_t* pieces) {
    *pairs = *pieces = 0;
    float (*cn)[3] = malloc(sizeof(float[3]) * (size_t)n), (*lo)[3] = malloc(sizeof(float[3]) * (size_t)n), (*hi)[3] = malloc(sizeof(float[3]) * (size_t)n);
    int* sgn = malloc(sizeof(int) * (size_t)n);
    for (int i = 0; i < n; i++) {
        const CcPoly* p = &polys[i];
        int s = 1;
        for (int k = 0; k < 3; k++) if (fabsf(p->n[k]) > 1e-3f) { s = p->n[k] > 0 ? 1 : -1; break; }
        sgn[i] = s;
        for (int k = 0; k < 3; k++) { cn[i][k] = s * p->n[k]; lo[i][k] = 1e30f; hi[i][k] = -1e30f; }
        for (int j = 0; j < p->k; j++) for (int k = 0; k < 3; k++) {
            lo[i][k] = p->c[j][k] < lo[i][k] ? p->c[j][k] : lo[i][k]; hi[i][k] = p->c[j][k] > hi[i][k] ? p->c[j][k] : hi[i][k];
        }
    }
    /* candidate pairs: sort by x of the box (sweep) */
    int* ord = malloc(sizeof(int) * (size_t)n);
    for (int i = 0; i < n; i++) ord[i] = i;
    for (int i = 1; i < n; i++) { int v = ord[i], j = i - 1; while (j >= 0 && lo[ord[j]][0] > lo[v][0]) { ord[j + 1] = ord[j]; j--; } ord[j + 1] = v; }
    CcPg ov[64];
    for (int a = 0; a < n; a++) {
        int i = ord[a];
        for (int c = a + 1; c < n; c++) {
            int j = ord[c];
            if (lo[j][0] > hi[i][0] + 0.25f) break;
            if (sgn[i] == sgn[j] || cc_dot(cn[i], cn[j]) < 0.95f) continue;
            bool far = false;
            for (int k = 0; k < 3; k++) if (hi[i][k] + 0.25f < lo[j][k] || hi[j][k] + 0.25f < lo[i][k]) far = true;
            if (far) continue;
            const CcPoly *pi = &polys[i], *pj = &polys[j];
            float d[3]; cc_sub(pj->c[0], pi->c[0], d);
            if (!(fabsf(cc_dot(pi->n, d)) < 0.25f)) continue;
            CcPg pa; pa.n = pi->k;
            for (int v = 0; v < pi->k; v++) cc_project(pi->n, pi->c[0], pi->c[v], 0, pa.p[v]);
            int no = cc_overlap(pi->n, &pa, pj, ov, 64);
            if (!no) continue;
            float w, h; cc_extent(pi->n, ov, no, &w, &h);
            if ((w < h ? w : h) < 3.0f) continue;
            (*pairs)++; *pieces += 2u * (uint32_t)no;
            for (int s = 0; s < 2; s++) {                         /* on both faces */
                const CcPoly* p = s ? pj : pi;
                for (int q = 0; q < no; q++) {
                    CcPg pc; pc.n = ov[q].n;
                    for (int v = 0; v < pc.n; v++) cc_project(p->n, p->c[0], ov[q].p[v], CC_HOLE_EPS, pc.p[v]);
                    cc_stripes(b, &pc, p->n, CC_THIN_A, CC_THIN_B, CC_THIN_STRIPE);
                    for (int v = 0; v < pc.n; v++) cc_line(l, pc.p[v], pc.p[(v + 1) % pc.n], CC_THIN_LINE);
                }
            }
        }
    }
    free(cn); free(lo); free(hi); free(sgn); free(ord);
}

/* ---------------- the Respawn tint ---------------- */
int cc_resp_node(const CcRSeg* segs, const int* idx, int n, const float* p) {
    float best = 1e30f;
    int bi = -1;
    typedef struct { float d, tr; int k; } C;
    static C cand[8192];
    int nc = 0;
    for (int q = 0; q < n; q++) {
        int k = idx ? idx[q] : q;
        const CcRSeg* r = &segs[k];
        float d[3] = {r->b[0] - r->a[0], r->b[1] - r->a[1], r->b[2] - r->a[2]};
        float ll = d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; if (ll <= 0) ll = 1e-9f;
        float tr = ((p[0] - r->a[0]) * d[0] + (p[1] - r->a[1]) * d[1] + (p[2] - r->a[2]) * d[2]) / ll;
        float t = tr < 0 ? 0 : tr > 1 ? 1 : tr;
        float qx = r->a[0] + t * d[0] - p[0], qy = r->a[1] + t * d[1] - p[1], qz = r->a[2] + t * d[2] - p[2];
        float dist = sqrtf(qx * qx + qy * qy + qz * qz);
        if (nc < 8192) cand[nc++] = (C){dist, tr, k};
        if (dist < best) { best = dist; bi = k; }
    }
    if (bi < 0) return -1;
    /* outside a corner: the segment ending there and the one starting there tie - take the later one */
    for (int i = 0; i < nc; i++) {
        if (cand[i].d > best + 1e-3f || cand[i].tr <= 1) continue;
        const float* b = segs[cand[i].k].b;
        for (int j = 0; j < nc; j++) {
            if (cand[j].d > best + 1e-3f || cand[j].tr > 0) continue;
            const float* a2 = segs[cand[j].k].a;
            if (a2[0] == b[0] && a2[1] == b[1] && a2[2] == b[2]) return segs[cand[j].k].node;
        }
    }
    return segs[bi].node;
}
uint32_t cc_resp_color(bool no_respawn, float ny) {
    if (ny >= 0.5f) return no_respawn ? 0xFF202060u : 0x30FF3040u;
    return no_respawn ? 0xB0181860u : 0x20B02840u;
}
