/* Drawing for the port's UI overlay (ui.c): Windows GDI into a 32-bit picture - shapes and antialiased text in
   Segoe UI (Segoe UI Symbol for arrows). GDI writes no alpha, so the picture starts filled with a key colour that
   ends up transparent; every other pixel gets the alpha of the region it belongs to (uid_alpha_rect). Kept apart
   from ui.c so that windows.h meets none of the port's own names. */
#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define KEY 0x00010203u                       /* "nothing drawn" (BGR 03 02 01) */

static HDC g_dc;
static HBITMAP g_bm, g_old;
static unsigned* g_px;
static int g_w, g_h;
static unsigned char* g_alpha;                 /* per pixel alpha for drawn pixels */
static unsigned g_gen;                         /* bumped by each uid_begin */
/* the picture kept before it was finished (uid_keep): a part of it is put back and drawn again over (uid_restore_rect,
   uid_end_rect) - a page whose only change is a moving part is not drawn whole again */
static unsigned* g_keep_px;
static unsigned char* g_keep_a;
static int g_keep_w, g_keep_h;
static unsigned g_keep_gen;
/* SEVERAL PICTURES (2026-12-29, user: "Repeated Mouse hover on custom menu options causes stutter"): each page kind keeps its
   own (uid_ctx), so that the FPS counter's drawing does not undo a page's; and a part of one can be drawn again alone: everything is drawn, but only
   inside the clip (uid_clip) - the same pixels as the whole drawn again, at the part's cost. */
static int g_c0x, g_c0y, g_c1x = 1 << 30, g_c1y = 1 << 30;           /* the clip */
#define NCTX 5
typedef struct { HDC dc; HBITMAP bm, old; unsigned* px; int w, h; unsigned char* alpha; unsigned gen; unsigned* keep_px; unsigned char* keep_a; int keep_w, keep_h; unsigned keep_gen; } Ctx;
static Ctx g_ctx[NCTX];
static int g_cur;
static void ctx_swap(Ctx* c) {
    #define SW(a, b) { __typeof__(a) t = a; a = b; b = t; }
    SW(g_dc, c->dc) SW(g_bm, c->bm) SW(g_old, c->old) SW(g_px, c->px) SW(g_w, c->w) SW(g_h, c->h) SW(g_alpha, c->alpha) SW(g_gen, c->gen)
    SW(g_keep_px, c->keep_px) SW(g_keep_a, c->keep_a) SW(g_keep_w, c->keep_w) SW(g_keep_h, c->keep_h) SW(g_keep_gen, c->keep_gen)
    #undef SW
}
void uid_ctx(int k) {                                               /* (0: everyone's; whoever takes another gives it back) */
    if (k == g_cur || k < 0 || k >= NCTX) return;
    ctx_swap(&g_ctx[g_cur]); ctx_swap(&g_ctx[k]); g_cur = k;
}
const unsigned char* uid_pixels(void) { return (const unsigned char*)g_px; }
void uid_clip_off(void) { g_c0x = g_c0y = 0; g_c1x = g_c1y = 1 << 30; if (g_dc) SelectClipRgn(g_dc, NULL); }
/* a part emptied, and drawing kept inside it until uid_clip_off */
void uid_part(int x, int y, int w, int h) {
    if (!g_dc) return;
    uid_clip_off();
    if (x < 0) { w += x; x = 0; } if (y < 0) { h += y; y = 0; }
    if (x + w > g_w) w = g_w - x; if (y + h > g_h) h = g_h - y;
    if (w <= 0 || h <= 0) { g_c1x = g_c1y = 0; return; }
    GdiFlush();
    for (int j = y; j < y + h; j++) {
        unsigned* q = g_px + (size_t)j * g_w + x;
        for (int i = 0; i < w; i++) q[i] = KEY;
        memset(g_alpha + (size_t)j * g_w + x, 255, (size_t)w);
    }
    g_c0x = x; g_c0y = y; g_c1x = x + w; g_c1y = y + h;
    IntersectClipRect(g_dc, x, y, x + w, y + h);
}
/* a layer under the rest, kept as drawn so far (uid_base_keep), and put back inside the clip (uid_base_back: 0 = there is none) */
static unsigned* g_base_px; static unsigned char* g_base_a; static int g_base_n, g_base_ctx = -1; static unsigned g_base_gen;
void uid_base_keep(void) {
    const int n = g_w * g_h;
    GdiFlush();
    if (n != g_base_n) { free(g_base_px); free(g_base_a); g_base_px = (unsigned*)malloc((size_t)n * 4); g_base_a = (unsigned char*)malloc((size_t)n); g_base_n = g_base_px && g_base_a ? n : 0; }
    g_base_ctx = -1; if (!g_base_n) return;
    memcpy(g_base_px, g_px, (size_t)n * 4); memcpy(g_base_a, g_alpha, (size_t)n); g_base_ctx = g_cur; g_base_gen = g_gen;
}
int uid_base_back(void) {
    if (g_base_ctx != g_cur || g_base_gen != g_gen || g_base_n != g_w * g_h) return 0;
    GdiFlush();
    const int n = (g_c1x < g_w ? g_c1x : g_w) - g_c0x;
    for (int j = g_c0y; n > 0 && j < g_c1y && j < g_h; j++) { const size_t o = (size_t)j * g_w + g_c0x; memcpy(g_px + o, g_base_px + o, (size_t)n * 4); memcpy(g_alpha + o, g_base_a + o, (size_t)n); }
    return 1;
}
/* the part as drawn now goes into the kept picture too (uid_keep) */
void uid_keep_part(void) {
    if (!g_keep_px || g_keep_gen != g_gen || g_keep_w != g_w || g_keep_h != g_h) return;
    GdiFlush();
    for (int j = g_c0y; j < g_c1y && j < g_h; j++) {
        const size_t o = (size_t)j * g_w + g_c0x; const int n = (g_c1x < g_w ? g_c1x : g_w) - g_c0x;
        if (n > 0) { memcpy(g_keep_px + o, g_px + o, (size_t)n * 4); memcpy(g_keep_a + o, g_alpha + o, (size_t)n); }
    }
}

int uid_begin(int w, int h) {
    uid_clip_off();
    if (!g_dc || w != g_w || h != g_h) {
        if (g_dc) { SelectObject(g_dc, g_old); DeleteObject(g_bm); DeleteDC(g_dc); free(g_alpha); }
        BITMAPINFO bi;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;            /* top-down */
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        g_dc = CreateCompatibleDC(NULL);
        g_bm = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void**)&g_px, NULL, 0);
        if (!g_bm) return 0;
        g_old = (HBITMAP)SelectObject(g_dc, g_bm);
        g_w = w; g_h = h;
        g_alpha = (unsigned char*)malloc((size_t)w * h);
        SetBkMode(g_dc, TRANSPARENT);
    }
    for (int i = 0; i < w * h; i++) g_px[i] = KEY;
    memset(g_alpha, 255, (size_t)w * h);
    g_gen++;
    return 1;
}
void uid_keep(void) {
    GdiFlush();
    if (g_keep_w != g_w || g_keep_h != g_h || !g_keep_px) {
        free(g_keep_px); free(g_keep_a);
        g_keep_px = (unsigned*)malloc((size_t)g_w * g_h * 4); g_keep_a = (unsigned char*)malloc((size_t)g_w * g_h);
        if (!g_keep_px || !g_keep_a) { free(g_keep_px); free(g_keep_a); g_keep_px = NULL; g_keep_a = NULL; g_keep_w = g_keep_h = 0; return; }
        g_keep_w = g_w; g_keep_h = g_h;
    }
    memcpy(g_keep_px, g_px, (size_t)g_w * g_h * 4); memcpy(g_keep_a, g_alpha, (size_t)g_w * g_h);
    g_keep_gen = g_gen;
}
/* the kept picture is still the one shown (nothing else drawn since) */
int uid_kept(void) { return g_keep_px && g_dc && g_keep_gen == g_gen && g_keep_w == g_w && g_keep_h == g_h; }
static int clip(int* x, int* y, int* w, int* h) {
    if (*x < 0) { *w += *x; *x = 0; } if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > g_w) *w = g_w - *x; if (*y + *h > g_h) *h = g_h - *y;
    return *w > 0 && *h > 0;
}
void uid_restore_rect(int x, int y, int w, int h) {
    if (!uid_kept() || !clip(&x, &y, &w, &h)) return;
    GdiFlush();
    for (int j = y; j < y + h; j++) {
        memcpy(g_px + (size_t)j * g_w + x, g_keep_px + (size_t)j * g_w + x, (size_t)w * 4);
        memcpy(g_alpha + (size_t)j * g_w + x, g_keep_a + (size_t)j * g_w + x, (size_t)w);
    }
}
/* that part finished (as uid_end); the rest of the picture is as it was */
const unsigned char* uid_end_rect(int x, int y, int w, int h) {
    GdiFlush();
    if (clip(&x, &y, &w, &h))
        for (int j = y; j < y + h; j++)
            for (int i = x; i < x + w; i++) {
                size_t k = (size_t)j * g_w + i;
                unsigned v = g_px[k] & 0xFFFFFFu;
                g_px[k] = v == KEY ? 0u : (v | (unsigned)g_alpha[k] << 24);
            }
    return (const unsigned char*)g_px;
}

static COLORREF cr(unsigned rgb) { return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }

/* a filled (rounded) rectangle, with an optional border (border_rgb 0xFF000000 = none) */
void uid_rect(int x, int y, int w, int h, int radius, unsigned rgb, unsigned border_rgb, int border_w) {
    HBRUSH b = CreateSolidBrush(cr(rgb));
    HPEN p = border_rgb >> 24 ? (HPEN)GetStockObject(NULL_PEN) : CreatePen(PS_SOLID, border_w, cr(border_rgb));
    HGDIOBJ ob = SelectObject(g_dc, b), op = SelectObject(g_dc, p);
    if (radius > 0) RoundRect(g_dc, x, y, x + w + 1, y + h + 1, radius * 2, radius * 2);
    else Rectangle(g_dc, x, y, x + w + 1, y + h + 1);
    SelectObject(g_dc, ob); SelectObject(g_dc, op);
    DeleteObject(b);
    if (!(border_rgb >> 24)) DeleteObject(p);
}

void uid_ellipse(int x, int y, int w, int h, unsigned rgb, unsigned border_rgb, int border_w) {
    HBRUSH b = CreateSolidBrush(cr(rgb));
    HPEN p = border_rgb >> 24 ? (HPEN)GetStockObject(NULL_PEN) : CreatePen(PS_SOLID, border_w, cr(border_rgb));
    HGDIOBJ ob = SelectObject(g_dc, b), op = SelectObject(g_dc, p);
    Ellipse(g_dc, x, y, x + w + 1, y + h + 1);
    SelectObject(g_dc, ob); SelectObject(g_dc, op);
    DeleteObject(b);
    if (!(border_rgb >> 24)) DeleteObject(p);
}

/* text (UTF-8) in a box; align 0 left, 1 centre, 2 right; symbol: Segoe UI Symbol (arrows, shapes) */
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol) {
    wchar_t ws[256];
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, ws, 255);
    if (n <= 0) return;
    HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, symbol ? L"Segoe UI Symbol" : L"Segoe UI");
    HGDIOBJ of = SelectObject(g_dc, f);
    SetTextColor(g_dc, cr(rgb));
    RECT r = {x, y, x + w, y + h};
    DrawTextW(g_dc, ws, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | (align == 1 ? DT_CENTER : align == 2 ? DT_RIGHT : DT_LEFT));
    SelectObject(g_dc, of);
    DeleteObject(f);
}

/* the width text would take */
int uid_text_width(const char* s, int px, int bold, int symbol) {
    wchar_t ws[256];
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, ws, 255);
    if (n <= 0) return 0;
    HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, symbol ? L"Segoe UI Symbol" : L"Segoe UI");
    HGDIOBJ of = SelectObject(g_dc, f);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(g_dc, ws, n - 1, &sz);
    SelectObject(g_dc, of);
    DeleteObject(f);
    return sz.cx;
}

/* an RGBA8 picture's part (sx, sy, sw, sh of a page sw_full x sh_full, rows top down) drawn into (dx, dy, dw, dh),
   bilinear, blended over what is there (alpha kept per pixel); flags 1 = mirrored left-right, 2 = turned a quarter
   (the source's columns become the rows: a standing horn lies); tint multiplies the colour (0xFFFFFF none) */
void uid_blit(int dx, int dy, int dw, int dh, const unsigned char* rgba, int pw, int ph, int sx, int sy, int sw, int sh,
              int flags, unsigned tint) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    const int cx1 = g_c1x < g_w ? g_c1x : g_w, cy1 = g_c1y < g_h ? g_c1y : g_h;
    const int xa = dx < g_c0x ? g_c0x - dx : 0, xb = dx + dw > cx1 ? cx1 - dx : dw, ya = dy < g_c0y ? g_c0y - dy : 0, yb = dy + dh > cy1 ? cy1 - dy : dh;
    if (xa >= xb || ya >= yb) return;
    GdiFlush();
    float tr = ((tint >> 16) & 255) / 255.0f, tg = ((tint >> 8) & 255) / 255.0f, tb = (tint & 255) / 255.0f;
    float tf = 1.0f - ((tint >> 24) & 255) / 255.0f;                   /* tint's top byte: how see-through (0 = solid) */
    static float A[256]; if (!A[255]) for (int i = 0; i < 256; i++) A[i] = i / 255.0f;
    /* where a column / a row reads: the picture's x from one of them, its y from the other (turned: the other way round) */
    static struct { int i0, i1; float a; } col[4096];
    if (xb > 4096) return;
    const int rot = flags & 2;
    #define AT(t, s0, sn, lim, I0, I1, F) { float f_ = s0 + (t) * sn - 0.5f; I0 = (int)f_; if (f_ < 0) { f_ = 0; I0 = 0; } F = f_ - I0; I1 = I0 + 1 < s0 + sn ? I0 + 1 : I0; if (I0 >= lim) I0 = -1; if (I1 >= lim) I1 = lim - 1; }
    for (int x = xa; x < xb; x++) {
        float u = (x + 0.5f) / dw;                                     /* 0..1 over the destination */
        if (rot) { u = 1.0f - u; AT(u, sy, sh, ph, col[x].i0, col[x].i1, col[x].a) }
        else { if (flags & 1) u = 1.0f - u; AT(u, sx, sw, pw, col[x].i0, col[x].i1, col[x].a) }
    }
    for (int y = ya; y < yb; y++) {
        float v = (y + 0.5f) / dh, ra; int r0, r1;
        if (rot) { if (flags & 1) v = 1.0f - v; AT(v, sx, sw, pw, r0, r1, ra) }
        else AT(v, sy, sh, ph, r0, r1, ra)
        if (r0 < 0) continue;
        for (int x = xa; x < xb; x++) {
            if (col[x].i0 < 0) continue;
            const int x0 = rot ? r0 : col[x].i0, x1 = rot ? r1 : col[x].i1, y0 = rot ? col[x].i0 : r0, y1 = rot ? col[x].i1 : r1;
            const float ax = rot ? ra : col[x].a, ay = rot ? col[x].a : ra;
            const unsigned char *p00 = rgba + ((size_t)y0 * pw + x0) * 4, *p10 = rgba + ((size_t)y0 * pw + x1) * 4,
                                *p01 = rgba + ((size_t)y1 * pw + x0) * 4, *p11 = rgba + ((size_t)y1 * pw + x1) * 4;
            if (!(p00[3] | p10[3] | p01[3] | p11[3])) continue;
            float c[4];
            const float a00 = A[p00[3]], a10 = A[p10[3]], a01 = A[p01[3]], a11 = A[p11[3]];
            for (int k = 0; k < 4; k++) {                          /* premultiplied for the filtering */
                if (k == 3) c[3] = (a00 * (1 - ax) + a10 * ax) * (1 - ay) + (a01 * (1 - ax) + a11 * ax) * ay;
                else c[k] = ((p00[k] * a00) * (1 - ax) + (p10[k] * a10) * ax) * (1 - ay) + ((p01[k] * a01) * (1 - ax) + (p11[k] * a11) * ax) * ay;
            }
            float a = c[3];
            if (a <= 0.004f) continue;
            float r = c[0] / a * tr, g = c[1] / a * tg, b = c[2] / a * tb;
            if (flags & 4) {                                       /* faded: mostly grey */
                float l = 0.30f * r + 0.59f * g + 0.11f * b;
                r = r * 0.35f + l * 0.65f; g = g * 0.35f + l * 0.65f; b = b * 0.35f + l * 0.65f;
            }
            a *= tf;
            size_t i = (size_t)(dy + y) * g_w + dx + x;
            unsigned d = g_px[i];
            float da = d == KEY ? 0.0f : g_alpha[i] / 255.0f;
            float dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
            float oa = a + da * (1 - a);
            float orr = (r * a + dr * da * (1 - a)) / oa, og = (g * a + dg * da * (1 - a)) / oa, ob = (b * a + db * da * (1 - a)) / oa;
            unsigned R = (unsigned)(orr + 0.5f), G = (unsigned)(og + 0.5f), B = (unsigned)(ob + 0.5f);
            if (R > 255) R = 255; if (G > 255) G = 255; if (B > 255) B = 255;
            unsigned v32 = R << 16 | G << 8 | B;
            if (v32 == KEY) v32 ^= 1;
            g_px[i] = v32;
            g_alpha[i] = (unsigned char)(oa * 255.0f + 0.5f);
        }
    }
    #undef AT
}

/* the alpha of a region (drawn pixels in it; the key colour stays transparent) */
void uid_alpha_rect(int x, int y, int w, int h, int a) {
    for (int j = y < g_c0y ? g_c0y : y; j < y + h && j < g_h && j < g_c1y; j++)
        for (int i = x < g_c0x ? g_c0x : x; i < x + w && i < g_w && i < g_c1x; i++) g_alpha[j * g_w + i] = (unsigned char)a;
}

/* nothing drawn inside an ellipse any more (what was drawn there is cleared: the game's picture shows) */
void uid_erase_ellipse(int x, int y, int w, int h) {
    GdiFlush();
    const float cx = x + w * 0.5f, cy = y + h * 0.5f, rx = w * 0.5f, ry = h * 0.5f;
    if (rx <= 0 || ry <= 0) return;
    for (int j = y < g_c0y ? g_c0y : y; j < y + h && j < g_h && j < g_c1y; j++)
        for (int i = x < g_c0x ? g_c0x : x; i < x + w && i < g_w && i < g_c1x; i++) {
            const float dx = (i + 0.5f - cx) / rx, dy = (j + 0.5f - cy) / ry;
            if (dx * dx + dy * dy <= 1.0f) { g_px[j * g_w + i] = KEY; g_alpha[j * g_w + i] = 255; }
        }
}

/* the finished picture as BGRA */
const unsigned char* uid_end(void) {
    GdiFlush();
    for (int i = 0; i < g_w * g_h; i++) {
        unsigned v = g_px[i] & 0xFFFFFFu;
        g_px[i] = v == KEY ? 0u : (v | (unsigned)g_alpha[i] << 24);
    }
    return (const unsigned char*)g_px;
}
#else
int uid_begin(int w, int h) { (void)w; (void)h; return 0; }
void uid_keep(void) {}
int uid_kept(void) { return 0; }
void uid_ctx(int k) { (void)k; }
const unsigned char* uid_pixels(void) { return 0; }
void uid_clip_off(void) {}
void uid_part(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void uid_keep_part(void) {}
void uid_base_keep(void) {}
int uid_base_back(void) { return 0; }
void uid_restore_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
const unsigned char* uid_end_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; return 0; }
void uid_rect(int x, int y, int w, int h, int r, unsigned a, unsigned b, int c) { (void)x; (void)y; (void)w; (void)h; (void)r; (void)a; (void)b; (void)c; }
void uid_ellipse(int x, int y, int w, int h, unsigned a, unsigned b, int c) { (void)x; (void)y; (void)w; (void)h; (void)a; (void)b; (void)c; }
void uid_text(int x, int y, int w, int h, const char* s, int p, int b, unsigned c, int a, int y2) { (void)x; (void)y; (void)w; (void)h; (void)s; (void)p; (void)b; (void)c; (void)a; (void)y2; }
int uid_text_width(const char* s, int p, int b, int y) { (void)s; (void)p; (void)b; (void)y; return 0; }
void uid_alpha_rect(int x, int y, int w, int h, int a) { (void)x; (void)y; (void)w; (void)h; (void)a; }
void uid_erase_ellipse(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void uid_blit(int dx, int dy, int dw, int dh, const unsigned char* rgba, int pw, int ph, int sx, int sy, int sw, int sh, int flags, unsigned tint) {
    (void)dx; (void)dy; (void)dw; (void)dh; (void)rgba; (void)pw; (void)ph; (void)sx; (void)sy; (void)sw; (void)sh; (void)flags; (void)tint; }
const unsigned char* uid_end(void) { return 0; }
#endif
