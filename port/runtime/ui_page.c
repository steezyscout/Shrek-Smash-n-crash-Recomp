/* THE PORT-DRAWN MENU PAGES (Options > Video, Controls > Remap, and the same in the race's pause menu; user
   2026-11-26: one banner, the settings as lines on it, "more menu items fit"). The game's front end holds only so
   many menu objects, so these pages are drawn by the port over a game screen that has only its title: the game's
   own horn, flags and font, decoded from the user's game when the menus overlay is built (tools/uiart.py ->
   <SNC_PACKS>/portui_art.bin), composited into the UI overlay (ui_draw.c uid_blit). ui.c decides which page shows
   and feeds it the rows; this file only draws.

   Layout, in the game's 640 x 480 menu coordinates (the overlay is drawn at 2x): the gold horn across the top, a
   banner of the flag pieces (red centre, cream sides; each 30 below the last, the lower covering the zigzag of the
   one above) behind the rows, the rows centred, the chosen one yellow with arrows when it has values. */
#include "machine.h"
#include "version.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int uid_begin(int w, int h);
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol);
void uid_rect(int x, int y, int w, int h, int radius, unsigned rgb, unsigned border_rgb, int border_w);
void uid_blit(int dx, int dy, int dw, int dh, const unsigned char* rgba, int pw, int ph, int sx, int sy, int sw, int sh,
              int flags, unsigned tint);
const unsigned char* uid_end(void);
void gfx_ui_overlay(const u8* bgra, int w, int h, bool on);
void uid_ctx(int k); const unsigned char* uid_pixels(void); void uid_part(int x, int y, int w, int h); void uid_clip_off(void); void uid_keep_part(void);
void uid_base_keep(void); int uid_base_back(void);
bool gfx_ui_shows(const u8* bgra, int w, int h);
enum { CTX_ALL, CTX_PAGE, CTX_QUIT, CTX_SOUND };       /* (ui_draw.c uid_ctx: each its own picture) */

typedef struct { char name[24]; u32 kind, a, b, len; const u8* data; } Art;
static Art g_art[16];
static int g_nart = -1;
static u8* g_blob;

static const Art* art(const char* name) {
    for (int i = 0; i < g_nart; i++) if (!strcmp(g_art[i].name, name)) return &g_art[i];
    return NULL;
}
bool page_art_ok(void) {
    if (g_nart >= 0) return g_nart > 0;
    g_nart = 0;
    const char* dir = getenv("SNC_PACKS");
    char path[600];
    snprintf(path, sizeof path, "%s/portui_art.bin", dir && *dir ? dir : "menus");
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "ui: no menu art (%s): the old menu drawing%c", path, 10); return false; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    g_blob = (u8*)malloc((size_t)n);
    if (!g_blob || fread(g_blob, 1, (size_t)n, f) != (size_t)n || n < 12 || memcmp(g_blob, "SNCA", 4)) { fclose(f); return false; }
    fclose(f);
    u32 cnt; memcpy(&cnt, g_blob + 8, 4);
    long p = 12;
    for (u32 i = 0; i < cnt && g_nart < 16 && p + 40 <= n; i++) {
        Art* a = &g_art[g_nart];
        memcpy(a->name, g_blob + p, 24); a->name[23] = 0;
        memcpy(&a->kind, g_blob + p + 24, 4); memcpy(&a->a, g_blob + p + 28, 4); memcpy(&a->b, g_blob + p + 32, 4);
        memcpy(&a->len, g_blob + p + 36, 4);
        a->data = g_blob + p + 40;
        p += 40 + (long)a->len;
        if (p > n) break;
        g_nart++;
    }
    fprintf(stderr, "ui: menu art: %d pieces from %s%c", g_nart, path, 10);
    return g_nart > 0;
}

/* a sprite file's frame k: its page's picture and the rectangle on it */
typedef struct { const Art* page; int x, y, w, h; } Frame;
static bool frame_of(const char* sprite, const char* page_prefix, int k, Frame* fr) {
    const Art* s = art(sprite);
    if (!s || s->len < 8) return false;
    u16 nf; memcpy(&nf, s->data, 2);
    if (k < 0 || k >= nf || 8u + 26u * (u32)(k + 1) > s->len) return false;
    const u8* q = s->data + 8 + 26 * k;
    u16 w, h, pg; float u0, v0;
    memcpy(&w, q, 2); memcpy(&h, q + 2, 2); memcpy(&pg, q + 8, 2); memcpy(&u0, q + 10, 4); memcpy(&v0, q + 14, 4);
    char pn[32]; snprintf(pn, sizeof pn, "%s%u", page_prefix, pg);
    const Art* p = art(pn);
    if (!p || p->kind != 1) return false;
    fr->page = p; fr->w = w; fr->h = h;
    fr->x = (int)(u0 * p->a + 0.5f); fr->y = (int)(v0 * p->b + 0.5f);
    return true;
}

#define S 2                                     /* the overlay's pixels per menu unit */
/* flags: 1 flipped, 2 a quarter turn, 4 faded (ui_draw.c uid_blit) */
static void blit(const Frame* f, float x, float y, float w, float h, int flags, unsigned tint) {
    uid_blit((int)(x * S), (int)(y * S), (int)(w * S + 0.5f), (int)(h * S + 0.5f), f->page->data, (int)f->page->a, (int)f->page->b,
             f->x, f->y, f->w, f->h, flags, tint);
}
/* a flag piece drawn at its own size, only its part between y0 and y1; tint's top byte: how see-through */
static void blit_rows(const Frame* f, float x, float y, int flags, float y0, float y1, unsigned tint) {
    int s0 = y0 > y ? (int)(y0 - y) : 0, s1 = y1 < y + f->h ? (int)(y1 - y + 0.999f) : f->h;
    if (s1 <= s0) return;
    Frame g = *f; g.y += s0; g.h = s1 - s0;
    blit(&g, x, y + s0, g.w, g.h, flags, tint);
}
/* the chosen row's band of the banner in full colour, fading out over its top and bottom FADE units (user 2026-11-26:
   "so it doesn't look like a bright rectangle"), one unit at a time from the piece on top there (pieces are drawn top
   down and the lower covers the zigzag of the upper: in the see-through edges two pieces showed that zigzag). top: the
   first piece's top, pieces of them PIECE_STEP apart. */
#define FADE 7
#define TOP_SKIP 2
static void blit_band(const Frame* f, float x, float top, int flags, int pieces, float step, int b0, int b1) {
    for (int yy = b0; yy < b1; yy++) {
        /* (a piece's first TOP_SKIP units are a darker edge, which showed as a line across the bright band: the
           piece above, still solid there, gives them) */
        int k = (int)((yy - top) / step), k2 = (int)((yy - top - TOP_SKIP) / step);
        if (yy < top || k < 0) continue;
        if (k2 >= 0 && k2 < k) k = k2;
        if (k >= pieces) k = pieces - 1;
        float py = top + step * k;
        if (yy >= py + f->h) continue;                             /* (below the last piece) */
        int d = yy - b0 < b1 - 1 - yy ? yy - b0 : b1 - 1 - yy;
        unsigned see = d < FADE ? (unsigned)(255 * (FADE - d) / (FADE + 1)) << 24 : 0;
        blit_rows(f, x, py, flags, (float)yy, (float)yy + 1, see | 0xFFFFFF);
    }
}

/* the game's row font (font4: white with a dark outline; tinted) */
static float glyph(int c, float pen, float cy, float sc, unsigned tint, bool draw) {
    const Art* s = art("font4");
    if (!s) return 0;
    u16 nf; memcpy(&nf, s->data, 2);
    if (c == ' ') return 9.0f * sc;
    if (c < 0 || c > 255) return 0;
    const u8* pic = s->data + 8 + 26 * nf + 12 * c;
    u16 fk; s16 ax, ay; memcpy(&fk, pic + 4, 2); memcpy(&ax, pic + 6, 2); memcpy(&ay, pic + 8, 2);
    Frame fr;
    if (!frame_of("font4", "Font4", fk, &fr)) return 0;
    if (draw) blit(&fr, pen, cy - ay * sc, fr.w * sc, fr.h * sc, 0, tint);
    (void)ax;
    return (fr.w - 3) * sc;                      /* (the outlines overlap a little, as the game sets them) */
}
static float text_w(const char* t, float sc) { float w = 0; for (; *t; t++) w += glyph((u8)*t, 0, 0, sc, 0, false); return w; }
/* the game's font has only single-byte characters: the arrow symbols the port's names use (the stick directions)
   become words, other multi-byte characters are left out */
static void plain(const char* t, char* o, size_t n) {
    static const struct { const char* u; const char* w; } AR[] = {
        {"\xE2\x97\x80", "Left"}, {"\xE2\x96\xB6", "Right"}, {"\xE2\x96\xB2", "Up"}, {"\xE2\x96\xBC", "Down"}};
    size_t k = 0;
    while (*t && k + 1 < n) {
        if ((u8)*t < 0x80) { o[k++] = *t++; continue; }
        const char* w = NULL;
        for (size_t i = 0; i < sizeof AR / sizeof AR[0]; i++) if (!strncmp(t, AR[i].u, 3)) w = AR[i].w;
        for (; w && *w && k + 1 < n; w++) o[k++] = *w;
        t++;
        while ((u8)*t >= 0x80 && (u8)*t < 0xC0) t++;           /* (the rest of the character) */
    }
    o[k] = 0;
}
static void text(const char* t0, float cx, float cy, float sc, unsigned tint) {
    char buf[128]; plain(t0, buf, sizeof buf);
    const char* t = buf;
    float x = cx - text_w(t, sc) / 2;
    for (; *t; t++) x += glyph((u8)*t, x, cy, sc, tint, true);
}

/* the page: rows[n] texts, sel the chosen row, arrows[k] = it has values (left / right); y0 the first row's centre,
   step the rows' spacing; extra (or NULL) draws more on a row (the remap page: the button pictures) after its text.
   Drawn into the overlay at once. */
static const char* g_title;
void page_title(const char* t) { g_title = t; }
static int g_backdrop;                            /* (online.c's address page) the screen behind darkened: its alpha, 0 none */
void page_backdrop(int a) { g_backdrop = a; }
void uid_alpha_rect(int x, int y, int w, int h, int a);              /* (a page with no game screen: its own title, big) */
#define HORN_Y 105.0f
#define BANNER_TOP 112.0f
#define PIECE_STEP 30.0f
/* A PAGE'S MOVING PART (the online Sound page's bars): drawn last, over a kept copy of the rest (ui_draw.c uid_keep),
   so that when only it changes, its part of the picture is put back and it is drawn again there (page_redraw_moving) -
   not the whole page: its art is drawn pixel by pixel here, and a slider held drew all of it every field (user
   2026-11-29: the framerate dropped from 144 to 70 and the sound broke up). The part: rows 0 .. rows - 1, x0 .. x1
   across, cy + dy0 .. cy + dy1 down. Set before each page_draw (it is cleared by it). */
void uid_keep(void); int uid_kept(void); void uid_restore_rect(int x, int y, int w, int h);
const unsigned char* uid_end_rect(int x, int y, int w, int h);
void gfx_ui_overlay_rect(const u8* bgra, int w, int h, int x, int y, int rw, int rh);
static void (*g_mov)(int k, float cy, bool sel);
static int g_mov_rows, g_mov_first;
static float g_mov_x0, g_mov_x1, g_mov_dy0, g_mov_dy1;
static struct { void (*fn)(int, float, bool); int rows, sel, first; float x0, x1, dy0, dy1, y0, step; } g_kept;
void page_moving(void (*fn)(int k, float cy, bool sel), int rows, float x0, float x1, float dy0, float dy1) {
    g_mov = fn; g_mov_first = 0; g_mov_rows = rows; g_mov_x0 = x0; g_mov_x1 = x1; g_mov_dy0 = dy0; g_mov_dy1 = dy1;
}
void page_moving_from(int first) { g_mov_first = first; }         /* (after page_moving: rows first .. rows - 1) */
void page_moving_width(float x1) { if (g_kept.fn) g_kept.x1 = x1; }   /* (how far right it is drawn again) */
static bool redraw_moving(void);
bool page_redraw_moving(void) { uid_ctx(CTX_PAGE); const bool ok = redraw_moving(); uid_ctx(CTX_ALL); return ok; }
static bool redraw_moving(void) {
    if (!g_kept.fn || !uid_kept() || !gfx_ui_shows(uid_pixels(), 640 * S, 480 * S)) return false;
    const int W = 640 * S, H = 480 * S;
    int x = (int)(g_kept.x0 * S), w = (int)((g_kept.x1 - g_kept.x0) * S);
    int y = (int)((g_kept.y0 + g_kept.step * g_kept.first + g_kept.dy0) * S), y1 = (int)((g_kept.y0 + g_kept.step * (g_kept.rows - 1) + g_kept.dy1) * S);
    uid_restore_rect(x, y, w, y1 - y);
    for (int k = g_kept.first; k < g_kept.rows; k++) g_kept.fn(k, g_kept.y0 + g_kept.step * k, k == g_kept.sel);
    gfx_ui_overlay_rect(uid_end_rect(x, y, w, y1 - y), W, H, x, y, w, y1 - y);
    return true;
}
/* ONLY THE ROWS THAT CHANGED (2026-12-29, user: "Repeated Mouse hover on custom menu options causes stutter and slow down"): the
   whole page drawn takes 16 ms or more, on the game's thread, and it was drawn for every row the mouse came to. When the page
   shown is this one with another chosen row (or another text), only those rows' bands are emptied and everything is
   drawn again clipped to them: the same picture. extra's pictures can change without the texts: ui.c says when only the
   choice did (page_same_extra). */
static struct { int n, sel, backdrop; float y0, step, sc; void (*extra)(int, float, bool); void (*mov)(int, float, bool); char title[64]; char text[16][80]; bool arrow[16]; } g_last;
static bool g_same_extra;
/* SNC_PAGESUM=1 (tests): a sum of each picture as shown; with SNC_PAGEWHOLE=1 (never a part alone) the sums must be the same */
static void page_sum(const char* what, int W, int H) {
    static int on = -1; if (on < 0) on = getenv("SNC_PAGESUM") != NULL;
    if (!on) return;
    const u8* q = uid_pixels(); u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < (size_t)W * H; i++) { u32 v; memcpy(&v, q + i * 4, 4); if (!(v >> 24)) v = 0; h = (h ^ v) * 1099511628211ull; }
    fprintf(stderr, "pagesum: %s %016llX%c", what, (unsigned long long)h, 10);
}
static bool page_whole_only(void) { static int off = -1; if (off < 0) off = getenv("SNC_PAGEWHOLE") != NULL; return off; }
void page_same_extra(bool same) { g_same_extra = same; }
static void page_rows(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc, void (*extra)(int, float, bool), float c0, float c1, bool part) {
    Frame red, white, horn;
    bool ok = frame_of("movingflag_shortred", "MovingFlag_ShortRed", 0, &red) &&
              frame_of("movingflag_shortwhite", "MovingFlag_ShortWhite", 0, &white) &&
              frame_of("mm_btn01_generic", "MM_Btn01_Generic", 1, &horn);
    if (ok) {
        float bottom = y0 + step * (n - 1) + step * 0.5f + 4.0f;          /* the banner reaches past the last row */
        int pieces = (int)((bottom - BANNER_TOP - red.h + PIECE_STEP - 1) / PIECE_STEP) + 1;
        if (pieces < 1) pieces = 1;
        /* faded and darker (user 2026-11-26: as the game's rows without the focus), then the chosen row's band of it
           again in full colour */
        for (int k = part && uid_base_back() ? pieces : 0; k < pieces; k++) {      /* top down: each over the one above */
            float y = BANNER_TOP + PIECE_STEP * k;
            blit(&white, 320 - 120 - white.w / 2.0f, y - 4, white.w, white.h, 4, 0xB4B4B4);
            blit(&white, 320 + 120 - white.w / 2.0f, y - 4, white.w, white.h, 5, 0xB4B4B4);
            blit(&red, 320 - red.w / 2.0f, y, red.w, red.h, 4, 0xB4B4B4);
        }
        if (!part) uid_base_keep();                                        /* (kept: most of the time goes here) */
        if (sel >= 0 && sel < n) {
            int b0 = (int)(y0 + step * sel - step / 2 - FADE / 2), b1 = b0 + (int)step + FADE;   /* (a little taller: the fades) */
            blit_band(&white, 320 - 120 - white.w / 2.0f, BANNER_TOP - 4, 0, pieces, PIECE_STEP, b0, b1);
            blit_band(&white, 320 + 120 - white.w / 2.0f, BANNER_TOP - 4, 1, pieces, PIECE_STEP, b0, b1);
            blit_band(&red, 320 - red.w / 2.0f, BANNER_TOP, 0, pieces, PIECE_STEP, b0, b1);
        }
        float hl = 490.0f, hh = horn.w * hl / horn.h;                      /* the horn lies across the top */
        blit(&horn, 320 - hl / 2, HORN_Y - hh / 2, hl, hh, 2, 0xFFFFFF);
    }
    if (g_title) text(g_title, 320, 70, 1.25f, 0xFFB030);
    for (int k = 0; k < n; k++) {
        float cy = y0 + step * k;
        bool on = k == sel;
        if (cy + 30 < c0 || cy - 30 > c1) continue;                        /* (not in the part being drawn) */
        /* the chosen row bright yellow, the others faded grey (as the game's rows without the focus) */
        text(rows[k], 320, cy, sc, on ? 0xFFE04A : 0x78B4B4B4);
        if (extra) extra(k, cy, on);
        if (on && arrows && arrows[k]) {
            uid_text(140 * S, (int)((cy - 10) * S), 24 * S, 20 * S, "\xE2\x97\x80", 30, 0, 0x202020, 1, 1);
            uid_text(476 * S, (int)((cy - 10) * S), 24 * S, 20 * S, "\xE2\x96\xB6", 30, 0, 0x202020, 1, 1);
        }
    }
}
/* each row's finished band, by where the chosen row is (on it, above, below, elsewhere): the mouse going up and down is only copies */
static u8* g_band[16][4]; static int g_band_at[16][2];
static void bands_forget(void) { for (int k = 0; k < 16; k++) for (int j = 0; j < 4; j++) { free(g_band[k][j]); g_band[k][j] = NULL; } }
void page_forget(void) { bands_forget(); g_last.n = -1; }        /* (ui.c: the page is gone) */
static bool page_part(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc,
                      void (*extra)(int, float, bool), void (*mov)(int, float, bool)) {
    const int W = 640 * S, H = 480 * S;
    if (page_whole_only() || n > 16 || g_last.n != n || g_last.y0 != y0 || g_last.step != step || g_last.sc != sc || g_last.extra != extra || g_last.mov != mov || g_last.backdrop != g_backdrop ||
        (extra && !g_same_extra) || strcmp(g_last.title, g_title ? g_title : "") || (mov && !uid_kept()) || !gfx_ui_shows(uid_pixels(), W, H)) return false;
    int from = H, to = 0;
    for (int k = 0; k < n; k++)
        if ((arrows && arrows[k]) != g_last.arrow[k] || strncmp(g_last.text[k], rows[k], sizeof g_last.text[k] - 1)) { bands_forget(); break; }
    for (int k = 0; k < n; k++) {
        const bool a = arrows && arrows[k];
        if ((k == sel) == (k == g_last.sel) && a == g_last.arrow[k] && !strncmp(g_last.text[k], rows[k], sizeof g_last.text[k] - 1)) continue;
        const float cy = y0 + step * k, c0 = cy - step / 2 - 8, c1 = cy + step / 2 + 8;
        int p0 = (int)(c0 * S), p1 = (int)(c1 * S);
        if (p0 < 0) p0 = 0; if (p1 > H) p1 = H;
        const int rel = sel == k ? 0 : sel == k - 1 ? 1 : sel == k + 1 ? 2 : 3; const size_t at = (size_t)p0 * W * 4, len = (size_t)(p1 - p0) * W * 4;
        if (p0 < from) from = p0; if (p1 > to) to = p1;
        if (!mov && g_band[k][rel] && g_band_at[k][0] == p0 && g_band_at[k][1] == p1) { memcpy((u8*)uid_pixels() + at, g_band[k][rel], len); continue; }
        uid_part(0, p0, W, p1 - p0);
        if (g_backdrop > 0) { uid_rect(0, 0, W, H, 0, 0x080A10, 0, 0); uid_alpha_rect(0, 0, W, H, g_backdrop); }
        page_rows(rows, arrows, n, sel, y0, step, sc, extra, c0, c1, true);
        if (mov) { uid_keep_part(); for (int j = g_kept.first; j < g_kept.rows; j++) mov(j, y0 + step * j, j == sel); }
        uid_clip_off();
        uid_end_rect(0, p0, W, p1 - p0);
        if (!mov) { if (!g_band[k][rel]) g_band[k][rel] = (u8*)malloc(len); if (g_band[k][rel]) memcpy(g_band[k][rel], uid_pixels() + at, len); g_band_at[k][0] = p0; g_band_at[k][1] = p1; }
    }
    g_kept.sel = sel;
    if (to > from) gfx_ui_overlay_rect(uid_pixels(), W, H, 0, from, W, to - from);      /* (both rows at once) */
    return true;
}
static void page_whole(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc,
                       void (*extra)(int, float, bool), void (*mov)(int, float, bool)) {
    const int W = 640 * S, H = 480 * S;
    g_kept.fn = NULL; g_last.n = -1; bands_forget();
    if (!uid_begin(W, H)) return;
    if (g_backdrop > 0) { uid_rect(0, 0, W, H, 0, 0x080A10, 0, 0); uid_alpha_rect(0, 0, W, H, g_backdrop); }
    page_rows(rows, arrows, n, sel, y0, step, sc, extra, 0, 480, false);
    if (mov) {
        uid_keep();
        g_kept.fn = mov; g_kept.first = g_mov_first; g_kept.rows = g_mov_rows < n ? g_mov_rows : n; g_kept.sel = sel;
        g_kept.x0 = g_mov_x0; g_kept.x1 = g_mov_x1; g_kept.dy0 = g_mov_dy0; g_kept.dy1 = g_mov_dy1; g_kept.y0 = y0; g_kept.step = step;
        for (int k = g_kept.first; k < g_kept.rows; k++) mov(k, y0 + step * k, k == sel);
    }
    gfx_ui_overlay(uid_end(), W, H, true);
}
void page_draw(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc,
               void (*extra)(int k, float cy, bool sel)) {
    void (*mov)(int, float, bool) = g_mov; g_mov = NULL;
    if (!page_art_ok()) return;
    uid_ctx(CTX_PAGE);
    if (page_part(rows, arrows, n, sel, y0, step, sc, extra, mov)) { if (mov) redraw_moving(); }   /* (a bar may have moved too) */
    else page_whole(rows, arrows, n, sel, y0, step, sc, extra, mov);
    page_sum("page", 640 * S, 480 * S);
    uid_ctx(CTX_ALL);
    g_same_extra = false;
    if (n > 16) { g_last.n = -1; return; }
    g_last.n = n; g_last.sel = sel; g_last.backdrop = g_backdrop; g_last.y0 = y0; g_last.step = step; g_last.sc = sc; g_last.extra = extra; g_last.mov = mov;
    snprintf(g_last.title, sizeof g_last.title, "%s", g_title ? g_title : "");
    for (int k = 0; k < n; k++) { snprintf(g_last.text[k], sizeof g_last.text[k], "%s", rows[k]); g_last.arrow[k] = arrows && arrows[k]; }
}

/* THE MAIN MENU'S QUIT BUTTON (user 2026-11-28: "Add a Quit button to the main menu ... in full screen mode it's
   annoying to go to windowed to close the game. Try to make it fit the theme of the game ... bottom left"): a small
   main menu row - the gold horn with a red flag hanging under it, "Quit" in the rows' font - faded as the game's rows
   without the focus, in full colour (yellow text, a little bigger) under the cursor; at = its press (0..1: it squashes,
   as the pickers' arrows). ui.c decides when it shows and what a click does. */
/* (bottom left, under the button prompts' line at y 414 - user 2026-11-28: renamed "Quit To Desktop", also in the
   race's pause menu; its flag stretches to the text) */
#define QUIT_L 18.0f
#define QUIT_Y 456.0f
#define QUIT_TEXT "Quit To Desktop"
#define QUIT_TS 0.6f
static float quit_w(void) { return text_w(QUIT_TEXT, QUIT_TS) + 26.0f; }
float gfx_ui_wide(void);
void gfx_ui_overlay_full(const u8* bgra, int w, int h, bool on);
/* (x in the menus' 4:3 coordinates as the mouse comes; the button is placed from the picture's left edge: in
   widescreen that is left of the 4:3 part - user 2026-11-28: "Quit to desktop button should move depending on
   aspect ratio") */
bool page_quit_at(float x, float y) {
    if (!page_art_ok()) return false;
    x += 320.0f * (gfx_ui_wide() - 1.0f);
    return x >= QUIT_L - 4 && x < QUIT_L + quit_w() + 4 && y >= QUIT_Y - 30 && y < QUIT_Y + 22;
}
void page_quit_draw(bool hot, float at, bool version) {
    if (!page_art_ok()) return;
    const int W = (int)(640.0f * gfx_ui_wide() + 0.5f) * S, H = 480 * S;
    static int last_v = -1;
    uid_ctx(CTX_QUIT);
    const int py = (int)((QUIT_Y - 34) * S), pw = (int)((QUIT_L + quit_w() * 1.08f + 12) * S);
    const bool part = !page_whole_only() && last_v == (int)version && gfx_ui_shows(uid_pixels(), W, H);      /* (only the button changed) */
    if (part) uid_part(0, py, pw, H - py);
    else if (!uid_begin(W, H)) { uid_ctx(CTX_ALL); return; }
    last_v = version;
    Frame red, horn;
    float sc = hot ? 1.08f : 1.0f;
    if (at > 0 && at < 1) sc *= 1.0f - 0.12f * sinf(3.14159265f * at);
    const float w0 = quit_w(), cx = QUIT_L + w0 / 2;
    if (frame_of("movingflag_shortred", "MovingFlag_ShortRed", 0, &red) && frame_of("mm_btn01_generic", "MM_Btn01_Generic", 1, &horn)) {
        float fw = w0 * sc, fh = red.h * 0.62f * sc, top = QUIT_Y - 15 * sc;
        blit(&red, cx - fw / 2, top, fw, fh, hot ? 0 : 4, hot ? 0xFFFFFF : 0xB4B4B4);
        float hl = (w0 + 8) * sc, hh = horn.w * hl / horn.h;               /* (the horn lies across the flag's top) */
        if (hh > 15 * sc) hh = 15 * sc;
        blit(&horn, cx - hl / 2, top - hh / 2, hl, hh, 2, hot ? 0xFFFFFF : 0xD89058);   /* (copper as the game's other horns) */
    }
    text(QUIT_TEXT, cx, QUIT_Y + 3 * sc, QUIT_TS * sc, hot ? 0xFFE04A : 0x30B4B4B4);
    if (part) { uid_clip_off(); gfx_ui_overlay_rect(uid_end_rect(0, py, pw, H - py), W, H, 0, py, pw, H - py); page_sum("quit", W, H); uid_ctx(CTX_ALL); return; }
    if (version) text("Version " SNC_VERSION, 640.0f * gfx_ui_wide() - 62, QUIT_Y + 3, QUIT_TS * 0.8f, 0x30B4B4B4);
    gfx_ui_overlay_full(uid_end(), W, H, true);
    page_sum("quit", W, H);
    uid_ctx(CTX_ALL);
}


/* THE SOUND OUTPUT ROW on the game's Sound Options (user 2026-11-28: "Sound device should be selectable in the same
   screen as Game sound and music volume"): a row as the game's - horn over a flag, the rows' font - between the
   title and Music Volume; chosen: full colour, yellow text, arrows each side; else faded as the game's other rows.
   hot: -1 / 1 the arrow under the cursor. ui.c runs it. */
#define SND_Y 121.0f
#define SND_L 130.0f
#define SND_R 510.0f
bool page_sound_at(float x, float y) { return x >= SND_L && x < SND_R && y >= SND_Y - 26 && y < SND_Y + 16; }
/* the drop-down list under the row (open): n names, cur the one in use, cursor the highlighted one */
#define DD_TOP 142.0f
#define DD_STEP 25.0f
int page_sound_item_at(float x, float y, int n) {
    if (x < SND_L + 20 || x >= SND_R - 20 || y < DD_TOP + 4) return -1;
    int k = (int)((y - DD_TOP - 4) / DD_STEP);
    return k < n ? k : -1;
}
void page_sound_draw(const char* t, bool sel, int hot, bool open, const char* const* names, int n, int cur, int cursor) {
    if (!page_art_ok()) return;
    const int W = 640 * S, H = 480 * S;
    static int last_h;                                                  /* (how far down the picture shown reaches) */
    uid_ctx(CTX_SOUND);
    const int py = (int)((SND_Y - 40) * S), now_h = (int)((open && n > 0 ? DD_TOP + 8 + DD_STEP * n + 8 : SND_Y + 30) * S), ph = (now_h > last_h ? now_h : last_h) - py;
    const bool part = !page_whole_only() && gfx_ui_shows(uid_pixels(), W, H);
    if (part) uid_part(0, py, W, ph);
    else if (!uid_begin(W, H)) { uid_ctx(CTX_ALL); return; }
    last_h = now_h;
    Frame red, horn;
    const float w0 = SND_R - SND_L, cx = (SND_L + SND_R) / 2;
    const bool art_ok = frame_of("movingflag_shortred", "MovingFlag_ShortRed", 0, &red) && frame_of("mm_btn01_generic", "MM_Btn01_Generic", 1, &horn);
    if (art_ok) {
        float fh = red.h * 0.62f, top = SND_Y - 15;
        blit(&red, SND_L, top, w0, fh, sel ? 0 : 4, sel ? 0xFFFFFF : 0xB4B4B4);
        float hl = w0 + 16, hh = 15;
        blit(&horn, cx - hl / 2, top - hh / 2, hl, hh, 2, sel ? 0xFFFFFF : 0xD89058);
    }
    char buf[300];
    snprintf(buf, sizeof buf, "%s", t);
    float sc = 0.55f;
    while (sc > 0.36f && text_w(buf, sc) > w0 - 90) sc -= 0.02f;      /* (a long device name: smaller) */
    text(buf, cx - 8, SND_Y + 2, sc, sel ? 0xFFE04A : 0x30B4B4B4);
    {   /* the drop-down's mark at the row's right end */
        const char* g = open ? "\xE2\x96\xB2" : "\xE2\x96\xBC";
        float ax = SND_R - 22;
        for (int ox = -1; ox <= 1; ox++) for (int oy = -1; oy <= 1; oy++)
            uid_text((int)((ax - 12 + ox) * S), (int)((SND_Y - 13 + oy) * S), 24 * S, 24 * S, g, 16 * S, 0, 0x3A2008, 1, 1);
        uid_text((int)((ax - 12) * S), (int)((SND_Y - 13) * S), 24 * S, 24 * S, g, 16 * S, 0, sel ? (hot ? 0xFFF0A0 : 0xFFC030) : 0xA8A49C, 1, 1);
    }
    if (open && n > 0) {
        /* the list: a dark panel with a gold edge (the game's frames), the highlighted one on a strip of the red flag */
        float l = SND_L + 14, r = SND_R - 14, b = DD_TOP + 8 + DD_STEP * n;
        uid_rect((int)(l * S), (int)(DD_TOP * S), (int)((r - l) * S), (int)((b - DD_TOP) * S), 6 * S, 0x2A1A0C, 0xE0A020, 3 * S);
        for (int k = 0; k < n; k++) {
            float cy = DD_TOP + 4 + DD_STEP * k + DD_STEP / 2;
            if (k == cursor && art_ok) blit(&red, l + 6, cy - DD_STEP / 2 + 1, r - l - 12, DD_STEP - 2, 0, 0xFFFFFF);
            snprintf(buf, sizeof buf, "%s", names[k]);
            float s2 = 0.5f;
            while (s2 > 0.32f && text_w(buf, s2) > r - l - 30) s2 -= 0.02f;
            text(buf, cx, cy + 1, s2, k == cursor ? 0xFFE04A : k == cur ? 0xF0D8A0 : 0x10C8C8C8);
        }
    }
    if (part) { uid_clip_off(); gfx_ui_overlay_rect(uid_end_rect(0, py, W, ph), W, H, 0, py, W, ph); }
    else gfx_ui_overlay(uid_end(), W, H, true);
    page_sum("sound", W, H);
    uid_ctx(CTX_ALL);
}


/* (online.c's address page) the rows' font's width of a text at a scale, in menu units */
float page_text_width(const char* t, float sc) { if (!page_art_ok()) return 0; return text_w(t, sc); }
/* (online.c's address page) a text in the rows' font, centred at cx, cy, tinted */
void page_text_at(const char* t, float cx, float cy, float sc, unsigned tint) { if (page_art_ok()) text(t, cx, cy, sc, tint); }
