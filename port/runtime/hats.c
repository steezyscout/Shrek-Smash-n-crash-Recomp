/* HATS (user 2026-11-29: "If any of the players pick the same character, there should be a small visual difference
   so it's easier to see in a race who is who ... a couple of hat models that can be applied to any character by
   pressing up or down on character select"; hats: crown, cowboy hat, top hat, sunglasses, pirate hat, party hat).

   A hat is a small native model (nmodel.c, drawn by gfx_gl.c gfx_draw_nmodel) built here for each character model
   (its skin key) and hat: low-poly shapes made in code in a canonical space (y up, z to the front, the head's width
   = 1; a hat's base at the top of the head, the sunglasses' centre on the face at the eyes), placed in the
   character's bind space on its head and weighted wholly to its head bone - so it follows the head with the racer's
   own bones. The head is found from the model's skin data (skin.c): of the bones with at least 4 % of the vertices,
   the one whose vertices sit highest; its top and width from its vertices, the face's side from where the head
   sits against the body. Colours come from a 4 x 4 palette texture ("@hatpal", gfx_gl.c).

   Which racer wears which hat: skin.c asks hats_for_racer when a character is skinned (its rider object's model
   holds the skinned atomic). A player's hat: hats_set_player (the character select, netmgr.c). SNC_HATTEST=n
   (tests): every racer wears hat n (0 = each a different one). */
#include "machine.h"
#include "gfx.h"
#include "nmodel.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <SDL3/SDL.h>

enum { H_NONE, H_CROWN, H_COWBOY, H_TOPHAT, H_SUNGLASSES, H_PIRATE, H_PARTY, H_COUNT };
static const char* const NAMES[H_COUNT] = {"No Hat", "Crown", "Cowboy Hat", "Top Hat", "Sunglasses", "Pirate Hat", "Party Hat"};
int hats_count(void) { return H_COUNT; }
const char* hats_name(int h) { return h >= 0 && h < H_COUNT ? NAMES[h] : NAMES[0]; }

/* ---- the palette: 4 x 4 cells of 4 x 4 pixels (RGBA) ---- */
static const u8 PAL[16][3] = {
    {240, 190, 40}, {170, 120, 20}, {205, 30, 40}, {28, 26, 30}, {70, 68, 78}, {242, 240, 235}, {240, 90, 170}, {252, 222, 60},
    {60, 200, 230}, {140, 88, 44}, {92, 56, 26}, {205, 165, 105}, {40, 95, 225}, {60, 180, 70}, {22, 24, 40}, {195, 198, 210}};
enum { C_GOLD, C_DGOLD, C_RED, C_BLACK, C_GREY, C_WHITE, C_PINK, C_YELLOW, C_CYAN, C_BROWN, C_DBROWN, C_TAN, C_BLUE, C_GREEN, C_LENS, C_SILVER };
void hats_palette_rgba(u8* px) {                 /* 16 x 16 */
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        const u8* c = PAL[(y / 4) * 4 + x / 4];
        u8* p = px + 4 * (y * 16 + x); p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; p[3] = 255;
    }
}

/* ---- canonical meshes ---- */
typedef struct { float p[3], n[3]; int c; } HV;
typedef struct { HV* v; u32 nv, cap; u32* ix; u32 ni, icap; } Mesh;
static void mv(Mesh* m, float x, float y, float z, float nx, float ny, float nz, int c) {
    if (m->nv == m->cap) { m->cap = m->cap ? m->cap * 2 : 256; m->v = (HV*)realloc(m->v, m->cap * sizeof(HV)); }
    float l = sqrtf(nx * nx + ny * ny + nz * nz); if (l < 1e-6f) { nx = 0; ny = 1; nz = 0; l = 1; }
    HV* v = &m->v[m->nv++]; v->p[0] = x; v->p[1] = y; v->p[2] = z; v->n[0] = nx / l; v->n[1] = ny / l; v->n[2] = nz / l; v->c = c;
}
static void tri(Mesh* m, u32 a, u32 b, u32 c) {
    if (m->ni + 3 > m->icap) { m->icap = m->icap ? m->icap * 2 : 768; m->ix = (u32*)realloc(m->ix, m->icap * 4); }
    m->ix[m->ni++] = a; m->ix[m->ni++] = b; m->ix[m->ni++] = c;
}
/* a flat-shaded triangle (counter-clockwise seen from outside) */
static void ftri(Mesh* m, const float* a, const float* b, const float* c, int col) {
    float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    u32 k = m->nv;
    mv(m, a[0], a[1], a[2], n[0], n[1], n[2], col); mv(m, b[0], b[1], b[2], n[0], n[1], n[2], col); mv(m, c[0], c[1], c[2], n[0], n[1], n[2], col);
    tri(m, k, k + 1, k + 2);
}
static void fquad(Mesh* m, const float* a, const float* b, const float* c, const float* d, int col) { ftri(m, a, b, c, col); ftri(m, a, c, d, col); }
#define SEG 16
#define PI 3.14159265f
/* a surface of revolution between rings (r0, y0) and (r1, y1); out: facing away from the axis */
static void band(Mesh* m, float r0, float y0, float r1, float y1, bool out, int col) {
    u32 k = m->nv;
    float dr = r1 - r0, dy = y1 - y0, sg = out ? 1.0f : -1.0f;
    for (int i = 0; i <= SEG; i++) {
        float a = 2 * PI * (float)i / SEG, s = sinf(a), c = cosf(a);
        mv(m, r0 * s, y0, r0 * c, sg * dy * s, -sg * dr, sg * dy * c, col);
        mv(m, r1 * s, y1, r1 * c, sg * dy * s, -sg * dr, sg * dy * c, col);
    }
    for (int i = 0; i < SEG; i++) {
        u32 a = k + 2 * i;
        if (out == (y1 > y0)) { tri(m, a, a + 2, a + 1); tri(m, a + 1, a + 2, a + 3); }
        else { tri(m, a, a + 1, a + 2); tri(m, a + 1, a + 3, a + 2); }
    }
}
/* a flat disc at y */
static void disc(Mesh* m, float r, float y, bool up, int col) {
    u32 k = m->nv;
    mv(m, 0, y, 0, 0, up ? 1.0f : -1.0f, 0, col);
    for (int i = 0; i <= SEG; i++) { float a = 2 * PI * (float)i / SEG; mv(m, r * sinf(a), y, r * cosf(a), 0, up ? 1.0f : -1.0f, 0, col); }
    for (int i = 0; i < SEG; i++) { if (up) tri(m, k, k + 1 + i, k + 2 + i); else tri(m, k, k + 2 + i, k + 1 + i); }
}
/* a brim: the annulus r0..R(a) at the height h(r, a) (a: the angle from the front, z), th thick */
typedef float (*BrimR)(float a);
typedef float (*BrimH)(float r, float a);
static void brim(Mesh* m, float r0, BrimR R, BrimH h, float th, int col, int col_edge) {
    enum { N = 32, M = 4 };
    static float P[N + 1][M + 1][3];
    for (int i = 0; i <= N; i++) {
        float a = 2 * PI * (float)i / N, Ro = R(a);
        for (int j = 0; j <= M; j++) { float r = r0 + (Ro - r0) * (float)j / M; P[i][j][0] = r * sinf(a); P[i][j][2] = r * cosf(a); P[i][j][1] = h(r, a); }
    }
    for (int i = 0; i < N; i++) for (int j = 0; j < M; j++) {
        float a[3], b[3], c[3], d[3];
        memcpy(a, P[i][j], 12); memcpy(b, P[i][j + 1], 12); memcpy(c, P[i + 1][j + 1], 12); memcpy(d, P[i + 1][j], 12);
        fquad(m, a, b, c, d, col);                                    /* top */
        a[1] -= th; b[1] -= th; c[1] -= th; d[1] -= th;
        fquad(m, a, d, c, b, col);                                    /* underside */
    }
    for (int i = 0; i < N; i++) {                                     /* the outer edge */
        float a[3], b[3], c[3], d[3];
        memcpy(a, P[i][M], 12); memcpy(b, P[i + 1][M], 12); memcpy(c, P[i + 1][M], 12); memcpy(d, P[i][M], 12);
        c[1] -= th; d[1] -= th;
        fquad(m, a, d, c, b, col_edge);
    }
}
static void sphere(Mesh* m, float cx, float cy, float cz, float rx, float ry, float rz, int col) {
    enum { U = 10, V = 6 };
    u32 k = m->nv;
    for (int j = 0; j <= V; j++) for (int i = 0; i <= U; i++) {
        float t = PI * (float)j / V, a = 2 * PI * (float)i / U;
        float x = sinf(t) * sinf(a), y = cosf(t), z = sinf(t) * cosf(a);
        mv(m, cx + rx * x, cy + ry * y, cz + rz * z, x / rx, y / ry, z / rz, col);
    }
    for (int j = 0; j < V; j++) for (int i = 0; i < U; i++) {
        u32 a = k + j * (U + 1) + i, b = a + U + 1;
        tri(m, a, a + 1, b); tri(m, a + 1, b + 1, b);
    }
}
static void box(Mesh* m, float cx, float cy, float cz, float hx, float hy, float hz, int col) {
    float v[8][3];
    for (int i = 0; i < 8; i++) { v[i][0] = cx + ((i & 1) ? hx : -hx); v[i][1] = cy + ((i & 2) ? hy : -hy); v[i][2] = cz + ((i & 4) ? hz : -hz); }
    fquad(m, v[0], v[2], v[3], v[1], col); fquad(m, v[4], v[5], v[7], v[6], col);   /* -z, +z */
    fquad(m, v[0], v[1], v[5], v[4], col); fquad(m, v[2], v[6], v[7], v[3], col);   /* -y, +y */
    fquad(m, v[0], v[4], v[6], v[2], col); fquad(m, v[1], v[3], v[7], v[5], col);   /* -x, +x */
}
/* a spike of the crown: a four-sided pyramid on the band */
static void spike(Mesh* m, float a, float r, float y0, float y1, float w, int col) {
    float s = sinf(a), c = cosf(a), tx = c, tz = -s;                  /* along the band */
    float b0[3] = {r * s - tx * w, y0, r * c - tz * w}, b1[3] = {r * s + tx * w, y0, r * c + tz * w};
    float b2[3] = {(r - 0.05f) * s + tx * w, y0, (r - 0.05f) * c + tz * w}, b3[3] = {(r - 0.05f) * s - tx * w, y0, (r - 0.05f) * c - tz * w};
    float t[3] = {(r - 0.02f) * s, y1, (r - 0.02f) * c};
    ftri(m, b0, b1, t, col); ftri(m, b1, b2, t, col); ftri(m, b2, b3, t, col); ftri(m, b3, b0, t, col);
}

static float R_cowboy(float a) { (void)a; return 0.80f; }
static float H_cowboy(float r, float a) { float x = r * sinf(a), t = (r - 0.28f) / 0.52f; return 0.32f * x * x / 0.64f * t + 0.02f; }
static float R_top(float a) { (void)a; return 0.52f; }
static float H_top(float r, float a) { float x = r * sinf(a); return 0.10f * x * x / 0.27f * ((r - 0.30f) / 0.22f) + 0.02f; }
static float R_pirate(float a) { return 0.62f - 0.14f * cosf(3.0f * a); }      /* three corners: front and the back sides */
static float H_pirate(float r, float a) { float t = (r - 0.29f) / (R_pirate(a) - 0.29f); return 0.40f * t * t + 0.02f; }

static void build(Mesh* m, int h) {
    switch (h) {
    case H_CROWN:
        band(m, 0.40f, 0.0f, 0.42f, 0.22f, true, C_GOLD);
        band(m, 0.36f, 0.0f, 0.37f, 0.22f, false, C_DGOLD);
        band(m, 0.37f, 0.22f, 0.42f, 0.22f, true, C_GOLD);            /* the rim on top (flat ring) */
        for (int i = 0; i < 8; i++) spike(m, 2 * PI * (float)i / 8, 0.42f, 0.21f, 0.48f, 0.075f, C_GOLD);
        for (int i = 0; i < 8; i++) { float a = 2 * PI * (float)i / 8; sphere(m, 0.42f * sinf(a), 0.48f, 0.42f * cosf(a), 0.035f, 0.035f, 0.035f, C_GOLD); }
        sphere(m, 0, 0.11f, 0.425f, 0.07f, 0.06f, 0.03f, C_RED);      /* the gems: front red, sides blue / green */
        sphere(m, 0.425f, 0.11f, 0, 0.03f, 0.05f, 0.05f, C_BLUE);
        sphere(m, -0.425f, 0.11f, 0, 0.03f, 0.05f, 0.05f, C_GREEN);
        break;
    case H_COWBOY:
        brim(m, 0.26f, R_cowboy, H_cowboy, 0.03f, C_BROWN, C_DBROWN);
        band(m, 0.30f, 0.0f, 0.27f, 0.44f, true, C_BROWN);
        band(m, 0.305f, 0.03f, 0.30f, 0.11f, true, C_DBROWN);         /* the hat band */
        band(m, 0.27f, 0.44f, 0.12f, 0.38f, true, C_BROWN);           /* the top with its dent */
        disc(m, 0.12f, 0.38f, true, C_BROWN);
        break;
    case H_TOPHAT:
        brim(m, 0.28f, R_top, H_top, 0.04f, C_BLACK, C_BLACK);
        band(m, 0.30f, 0.0f, 0.31f, 0.66f, true, C_BLACK);
        disc(m, 0.31f, 0.66f, true, C_BLACK);
        band(m, 0.305f, 0.04f, 0.315f, 0.15f, true, C_RED);
        break;
    case H_SUNGLASSES:                                                /* (on the face: z out of it, x across) */
        for (int s = -1; s <= 1; s += 2) {
            sphere(m, 0.22f * s, 0.0f, 0.05f, 0.19f, 0.13f, 0.035f, C_LENS);
            sphere(m, 0.22f * s, 0.005f, 0.045f, 0.215f, 0.15f, 0.025f, C_BLACK);   /* the frame behind the lens */
            box(m, 0.47f * s, 0.03f, -0.20f, 0.02f, 0.02f, 0.24f, C_BLACK);         /* the arms */
        }
        box(m, 0, 0.05f, 0.06f, 0.06f, 0.02f, 0.02f, C_BLACK);                     /* the bridge */
        break;
    case H_PIRATE:
        brim(m, 0.29f, R_pirate, H_pirate, 0.035f, C_BLACK, C_GOLD);
        band(m, 0.30f, 0.0f, 0.28f, 0.30f, true, C_BLACK);
        band(m, 0.28f, 0.30f, 0.0f, 0.36f, true, C_BLACK);
        sphere(m, 0, 0.20f, 0.42f, 0.07f, 0.07f, 0.03f, C_WHITE);    /* the skull on the front corner */
        box(m, 0, 0.13f, 0.43f, 0.09f, 0.015f, 0.015f, C_WHITE);       /* its bones */
        break;
    case H_PARTY: {
        const int cols[3] = {C_PINK, C_YELLOW, C_CYAN};
        for (int i = 0; i < 6; i++) {
            float y0 = 0.80f * (float)i / 6, y1 = 0.80f * (float)(i + 1) / 6;
            band(m, 0.32f * (1 - y0 / 0.80f), y0, 0.32f * (1 - y1 / 0.80f), y1, true, cols[i % 3]);
        }
        band(m, 0.335f, 0.0f, 0.33f, 0.04f, true, C_WHITE);
        sphere(m, 0, 0.82f, 0, 0.09f, 0.09f, 0.09f, C_WHITE);
        break;
    }
    default: break;
    }
}

/* ---- the characters: their names (the game's texture names, "CharacterShrek" -> "Shrek") and rider models ---- */
#include "registry.h"
#define MAXT 32
static u8 rd8g(u32 a) { u32 o = a - 0x80000000u; return o < SNC_RAM_SIZE ? g_m.cpu->ram[o] : 0; }
static u32 rd32g(u32 a) { return (u32)rd8g(a) << 24 | (u32)rd8g(a + 1) << 16 | (u32)rd8g(a + 2) << 8 | rd8g(a + 3); }
static char g_cname[MAXT][32];
static int g_ntypes;
static void names_init(void) {
    if (g_ntypes) return;
    int n = (int)g_reg.chars; if (n > MAXT) n = MAXT; if (n < 12) n = 12;
    for (int k = 0; k < n; k++) {
        u32 a = rd32g(g_reg.char_texnames + 4u * (u32)k);
        char raw[64] = {0};
        for (int i = 0; i < 63 && a >= 0x80000000u && a < 0x80000000u + 0x4000000u; i++) { raw[i] = (char)rd8g(a + (u32)i); if (!raw[i]) break; }
        const char* t = strncmp(raw, "Character", 9) ? raw : raw + 9;
        char* o = g_cname[k]; int m = 0;                                /* "GingerbreadMan" -> "Gingerbread Man" */
        for (int i = 0; t[i] && m < 30; i++) { if (i && t[i] >= 'A' && t[i] <= 'Z' && t[i - 1] >= 'a' && t[i - 1] <= 'z') o[m++] = ' '; o[m++] = t[i]; }
        o[m] = 0;
        if (!m) snprintf(g_cname[k], sizeof g_cname[k], "Character %d", k);
    }
    g_ntypes = n;
}
/* the rider model of each type (its skin key): as found from the races (2026-11-29), and any a race shows since -
   the character select's models are told apart by them (its rider and mount are drawn from shared models). Donkey
   (1, he rides the dragon) and Pinocchio (8) have no rider skinned on the GPU: no hat yet */
static struct { u64 key; int type; } g_riders[64] = {
    {0x16777DDACD118973ull, 0}, {0x8C51F5D4C27B957Full, 2}, {0xC0ABB2537CF0C419ull, 3}, {0xC3F59E15D30794AEull, 4},
    {0x755FCC789C185B9Cull, 5}, {0x69D578E07411352Aull, 6}, {0x190E016C3ACF3FD7ull, 7}, {0x0E892B9E4A1F972Eull, 9},
    {0xFDE635040F04A10Eull, 10}, {0x7409184D3318FD7Full, 11}, {0x78D055C3012AB84Aull, 1},   /* (Donkey: skin type 4) */
    {0x57AEDD8F64DECEADull, 1}, {0x95B82930EDB3BE89ull, 6}};   /* (the character select's own models: Donkey, Humpty) */
static int g_nriders = 13;
void hats_rider(u64 key, int type) {
    for (int i = 0; i < g_nriders; i++) if (g_riders[i].key == key) { g_riders[i].type = type; return; }
    if (g_nriders < 64) { g_riders[g_nriders].key = key; g_riders[g_nriders].type = type; g_nriders++; }
    fprintf(stderr, "hats: rider of character type %d: model %016llX%c", type, (unsigned long long)key, 10);
}
int hats_rider_type(u64 key) { for (int i = 0; i < g_nriders; i++) if (g_riders[i].key == key) return g_riders[i].type; return -1; }
static bool type_has_hats(int t) { for (int i = 0; i < g_nriders; i++) if (g_riders[i].type == t) return true; return false; }

/* ---- live tuning (user 2026-11-29: "simplify the hats_tune.txt ... a list of every character there so I can look at
   one file to tune the hats for every character ... change the hat live"; then "adjusting the hats changes every
   hat worn by that character"): hats_tune.txt in the game's folder, read again when it is saved (checked twice a
   second) - every hat is rebuilt in place. One section per character, "[Shrek]", with a line per hat:
   "Crown: size 1 up 0 forward 0 side 0 tilt 0" - that hat on that character only; a "head_bone: n" line moves a
   character's hats to another bone. Written by the game when missing or of an older kind (an older file's numbers
   carried over: its hat-wide and character-wide lines combined into each pair) */
typedef struct { float size, up, fwd, side, tilt; } Tune;
static struct { int my_hat, show_all; Tune t[MAXT][H_COUNT]; int bone[MAXT]; } g_tune;
static u32 g_tune_gen;
static const char* TUNE_FILE = "hats_tune.txt";
static void tune_defaults(void) {
    memset(&g_tune, 0, sizeof g_tune);
    g_tune.my_hat = -1;
    for (int c = 0; c < MAXT; c++) { g_tune.bone[c] = -1; for (int h = 0; h < H_COUNT; h++) g_tune.t[c][h].size = 1.0f; }
}
static void squash(const char* in, char* out, int n) {        /* lower case, letters and digits only */
    int m = 0; for (int i = 0; in[i] && m < n - 1; i++) { char c = in[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[m++] = c; }
    out[m] = 0;
}
static int hat_by_name(const char* s) { char a[40], b[40]; squash(s, a, 40); for (int h = 0; h < H_COUNT; h++) { squash(NAMES[h], b, 40); if (!strcmp(a, b)) return h; } return -1; }
static int char_by_name(const char* s) { char a[40], b[40]; squash(s, a, 40); for (int k = 0; k < g_ntypes; k++) { squash(g_cname[k], b, 40); if (!strcmp(a, b)) return k; } return -1; }
static void read_words(const char* p, Tune* tu) {
    char key[32]; float v; int k2 = 0;
    while (sscanf(p, "%31s %f%n", key, &v, &k2) == 2) {
        p += k2;
        if (!strcmp(key, "size")) tu->size = v; else if (!strcmp(key, "up")) tu->up = v; else if (!strcmp(key, "forward")) tu->fwd = v;
        else if (!strcmp(key, "side")) tu->side = v; else if (!strcmp(key, "tilt")) tu->tilt = v;
    }
}
/* the file: the current values (g_tune), every character, every hat */
static void write_tune(void) {
    names_init();
    FILE* f = fopen(TUNE_FILE, "w");
    if (!f) return;
    fprintf(f, "# HATS - save this file and the hats change in the game within a second (no restart needed).\n#\n");
    fprintf(f, "# my_hat: the hat you wear - changes it right away, in a race too. \"as picked\" = the one chosen on the character select.\n");
    fprintf(f, "#   Hats: No Hat, Crown, Cowboy Hat, Top Hat, Sunglasses, Pirate Hat, Party Hat\n");
    fprintf(f, "# show_all_hats: yes = every racer (the computer ones too) wears a different hat, to compare them all.\n#\n");
    fprintf(f, "# Every character has its own section, [Shrek] and so on, with one line per hat: a line changes only that hat\n");
    fprintf(f, "# on that character. The numbers:\n");
    fprintf(f, "#   size     1 = as made, 1.2 = 20%% bigger, 0.8 = smaller\n");
    fprintf(f, "#   up       moves it up (minus: down)           1 = one head width, so use small steps like 0.05\n");
    fprintf(f, "#   forward  moves it to the face (minus: back)  same steps\n");
    fprintf(f, "#   side     moves it to the left (minus: right) same steps\n");
    fprintf(f, "#   tilt     degrees, tips it forward (minus: back)\n\n");
    fprintf(f, "my_hat: %s\nshow_all_hats: %s\n", g_tune.my_hat >= 0 ? NAMES[g_tune.my_hat] : "as picked", g_tune.show_all ? "yes" : "no");
    for (int c = 0; c < g_ntypes; c++) {
        fprintf(f, "\n[%s]\n", g_cname[c]);
        if (!type_has_hats(c) && c < 12) { fprintf(f, "# no hats on this character yet\n"); continue; }
        if (g_tune.bone[c] >= 0) fprintf(f, "head_bone: %d\n", g_tune.bone[c]);
        for (int h = 1; h < H_COUNT; h++) {
            const Tune* t = &g_tune.t[c][h];
            char nm[40]; snprintf(nm, sizeof nm, "%s:", NAMES[h]);
            fprintf(f, "%-13s size %.2f   up %.2f   forward %.2f   side %.2f   tilt %g\n", nm, t->size, t->up, t->fwd, t->side, t->tilt);
        }
    }
    fclose(f);
    fprintf(stderr, "hats: wrote %s%c", TUNE_FILE, 10);
}
/* an older file (no sections): its hat-wide and character-wide lines, combined into each pair */
static void read_old(FILE* f) {
    Tune hat[H_COUNT], ch[MAXT];
    for (int h = 0; h < H_COUNT; h++) { memset(&hat[h], 0, sizeof hat[h]); hat[h].size = 1.0f; }
    for (int c = 0; c < MAXT; c++) { memset(&ch[c], 0, sizeof ch[c]); ch[c].size = 1.0f; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        char* colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char val[64]; squash(colon + 1, val, 64);
        if (hat_by_name(line) == -1 && char_by_name(line) == -1) {
            char nm[64]; squash(line, nm, 64);
            if (!strcmp(nm, "myhat")) g_tune.my_hat = !strcmp(val, "aspicked") || !val[0] ? -1 : hat_by_name(colon + 1);
            else if (!strcmp(nm, "showallhats")) g_tune.show_all = val[0] == 'y' || val[0] == '1';
            continue;
        }
        int h = hat_by_name(line), c = char_by_name(line);
        if (h > 0) read_words(colon + 1, &hat[h]); else if (c >= 0) read_words(colon + 1, &ch[c]);
    }
    for (int c = 0; c < MAXT; c++) for (int h = 1; h < H_COUNT; h++) {
        Tune* t = &g_tune.t[c][h];
        t->size = hat[h].size * ch[c].size; t->up = hat[h].up + ch[c].up; t->fwd = hat[h].fwd + ch[c].fwd;
        t->side = hat[h].side + ch[c].side; t->tilt = hat[h].tilt + ch[c].tilt;
    }
}
static void tune_check(void) {
    static u64 last_ms; static long long mt = -1; static bool init;
    if (!init) { init = true; tune_defaults(); }
    u64 now = SDL_GetTicks();
    if (now - last_ms < 500) return;
    last_ms = now;
    SDL_PathInfo pi;
    long long t = SDL_GetPathInfo(TUNE_FILE, &pi) ? (long long)pi.modify_time : -2;
    if (t == mt) return;
    names_init();
    {   /* (missing, or an older kind: the new one written - an older one's numbers carried over) */
        FILE* f = t >= 0 ? fopen(TUNE_FILE, "r") : NULL; bool sections = false, v2 = false; char line[256];
        while (f && fgets(line, sizeof line, f)) { if (line[0] == '[') sections = true; if (strstr(line, "my_hat:")) v2 = true; }
        if (!sections) {
            tune_defaults();
            if (f && v2) { rewind(f); read_old(f); }
            if (f) { fclose(f); f = NULL; }
            write_tune();
            t = SDL_GetPathInfo(TUNE_FILE, &pi) ? (long long)pi.modify_time : -2;
        }
        if (f) fclose(f);
    }
    mt = t;
    tune_defaults();
    FILE* f = t >= 0 ? fopen(TUNE_FILE, "r") : NULL;
    bool seen_hats[MAXT] = {false};
    if (f) {
        char line[256]; int cur = -1;
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#') continue;
            if (line[0] == '[') { char* e = strchr(line, ']'); if (e) *e = 0; cur = char_by_name(line + 1); continue; }
            char* colon = strchr(line, ':');
            if (!colon) continue;
            *colon = 0;
            char name[64]; squash(line, name, 64);
            char* p = colon + 1;
            char val[64]; squash(p, val, 64);
            if (!strcmp(name, "myhat")) { g_tune.my_hat = !strcmp(val, "aspicked") || !val[0] ? -1 : hat_by_name(p); continue; }
            if (!strcmp(name, "showallhats")) { g_tune.show_all = val[0] == 'y' || val[0] == '1' || !strcmp(val, "on"); continue; }
            if (cur < 0) continue;
            if (!strcmp(name, "headbone")) { g_tune.bone[cur] = atoi(p); continue; }
            int h = hat_by_name(line);
            if (h > 0) { read_words(p, &g_tune.t[cur][h]); if (cur < MAXT) seen_hats[cur] = true; }
        }
        fclose(f);
        /* (a character that can wear hats now but has no hat lines - written while it could not: the file again,
           with every value kept) */
        bool stale = false;
        for (int c = 0; c < g_ntypes; c++) if (type_has_hats(c) && !seen_hats[c]) stale = true;
        if (stale) { write_tune(); SDL_PathInfo p2; mt = SDL_GetPathInfo(TUNE_FILE, &p2) ? (long long)p2.modify_time : -2; }
    }
    g_tune_gen++;
    fprintf(stderr, "hats: %s read (my hat %d, all hats %s)%c", TUNE_FILE, g_tune.my_hat, g_tune.show_all ? "yes" : "no", 10);
}
/* ui.c: the hat the file says this PC's player wears (-1: as picked) */
int hats_tune_my_hat(void) { tune_check(); return g_tune.my_hat; }

/* the players' hats: as set (the character select, or the file through ui.c) */
static volatile int g_player_hat2[8];
void hats_set_player(int p, int h) { if (p >= 0 && p < 8) g_player_hat2[p] = h >= 0 && h < H_COUNT ? h : 0; }
int hats_of_player(int p) { return p >= 0 && p < 8 ? g_player_hat2[p] : 0; }
int hats_for_racer(int id, bool human) {
    tune_check();
    static int env = -2; if (env == -2) { const char* e = getenv("SNC_HATTEST"); env = e && *e ? atoi(e) : -1; }
    if (g_tune.show_all || env == 0) return 1 + (id & 0x7FFF) % (H_COUNT - 1);
    if (env > 0) return env < H_COUNT ? env : 0;
    return human ? hats_of_player(id) : 0;
}

/* ---- the head of a character model (bind space) ---- */
typedef struct { const u8 *pos, *wts, *idx; u32 n, type; } Src;
typedef struct { u64 key; bool ok; int bone, forced, ctype; Src src; float top[3], w, eye[3], fw, sign; } Fit;
static Fit g_fit[64];
static u32 g_nfit;
static float fbe(const u8* p) { u32 v = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; float f; memcpy(&f, &v, 4); return f; }
static int dom_bone(const Src* s, u32 i) {
    if (s->type == 2) { u32 bi = (u32)s->idx[2 * i] << 8 | s->idx[2 * i + 1]; return s->wts[2 * i + 1] > s->wts[2 * i] ? (int)(bi & 0xFF) : (int)(bi >> 8); }
    const u32 nb = s->type == 4 ? 4 : 3;
    int k = 0; for (u32 j = 1; j < nb; j++) if (s->wts[nb * i + j] > s->wts[nb * i + k]) k = (int)j;
    return s->idx[nb * i + k];
}
#define PX(i, k) fbe(s->pos + 12 * (i) + 4 * (k))
/* the head: of the bones most vertices follow (at least 4 %) that sit near the middle across (not an ear, a plait),
   the highest; `force` >= 0: that bone */
static bool fit_compute(Fit* f, int force) {
    const Src* s = &f->src;
    u32 n = s->n;
    static u32 cnt[256]; static double sx[256], sy[256]; static float bxl[256], bxh[256];
    memset(cnt, 0, sizeof cnt); memset(sx, 0, sizeof sx); memset(sy, 0, sizeof sy);
    for (int b = 0; b < 256; b++) { bxl[b] = 1e30f; bxh[b] = -1e30f; }
    double mz = 0; float x0 = 1e30f, x1 = -1e30f;
    for (u32 i = 0; i < n; i++) {
        int b = dom_bone(s, i); float x = PX(i, 0);
        cnt[b]++; sx[b] += x; sy[b] += PX(i, 1); mz += PX(i, 2);
        if (x < x0) x0 = x; if (x > x1) x1 = x;
        if (x < bxl[b]) bxl[b] = x; if (x > bxh[b]) bxh[b] = x;
    }
    mz /= n;
    float mid = 0.5f * (x0 + x1), span = x1 - x0;
    int head = force;
    if (head < 0) {
        double best = -1e30;
        /* (and reaching across the middle: a side part - Fiona's hair, an ear - does not; user 2026-11-29 "Fiona's seem
           to be attached to the wrong bone") */
        for (int b = 0; b < 256; b++) if (cnt[b] >= (n * 4 + 99) / 100 && fabs(sx[b] / cnt[b] - mid) < 0.12 * span &&
                                          bxl[b] < mid && bxh[b] > mid && sy[b] / cnt[b] > best) { best = sy[b] / cnt[b]; head = b; }
    }
    if (head < 0 || head > 255 || !cnt[head]) return false;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}; double hz = 0;
    for (u32 i = 0; i < n; i++) if (dom_bone(s, i) == head) {
        for (int k = 0; k < 3; k++) { float v = PX(i, k); if (v < lo[k]) lo[k] = v; if (v > hi[k]) hi[k] = v; }
        hz += PX(i, 2);
    }
    hz /= cnt[head];
    float hh = hi[1] - lo[1];
    f->sign = hz >= mz ? 1.0f : -1.0f;                                 /* (the face: the side the head sits on) */
    double cx = 0, cz = 0; u32 bn = 0; float bx0 = 1e30f, bx1 = -1e30f;  /* the top band (its top quarter) */
    for (u32 i = 0; i < n; i++) if (dom_bone(s, i) == head) {
        if (PX(i, 1) < hi[1] - 0.25f * hh) continue;
        float x = PX(i, 0);
        cx += x; cz += PX(i, 2); bn++; if (x < bx0) bx0 = x; if (x > bx1) bx1 = x;
    }
    float hw = hi[0] - lo[0], w = bn ? bx1 - bx0 : hw;
    if (w < 0.55f * hw) w = 0.55f * hw;                                 /* (a pointed head: not a tiny hat) */
    f->bone = head; f->w = w;
    f->top[0] = bn ? (float)(cx / bn) : 0.5f * (lo[0] + hi[0]); f->top[2] = bn ? (float)(cz / bn) : (float)hz; f->top[1] = hi[1] - 0.12f * w;
    float ey = lo[1] + 0.60f * hh, fz = -1e30f; double ex = 0; u32 en = 0; float fx0 = 1e30f, fx1 = -1e30f;   /* the eyes */
    for (u32 i = 0; i < n; i++) if (dom_bone(s, i) == head) {
        float y = PX(i, 1);
        if (y < ey - 0.12f * hh || y > ey + 0.12f * hh) continue;
        float x = PX(i, 0), z = f->sign * PX(i, 2);
        if (z > fz) fz = z;
        ex += x; en++; if (x < fx0) fx0 = x; if (x > fx1) fx1 = x;
    }
    f->eye[0] = en ? (float)(ex / en) : f->top[0]; f->eye[1] = ey; f->eye[2] = en ? f->sign * fz : f->top[2];
    f->fw = en ? 0.9f * (fx1 - fx0) : 0.9f * hw;
    f->forced = force;
    fprintf(stderr, "hats: model %016llX (%s): head bone %d%s (%u of %u vertices), top %.2f %.2f %.2f width %.2f, face %s%c",
            (unsigned long long)f->key, f->ctype >= 0 && f->ctype < MAXT ? g_cname[f->ctype] : "?", head, force >= 0 ? " (tuned)" : "", cnt[head], n,
            f->top[0], f->top[1], f->top[2], f->w, f->sign > 0 ? "+z" : "-z", 10);
    return true;
}
static int tuned_bone(int ctype) { return ctype >= 0 && ctype < MAXT ? g_tune.bone[ctype] : -1; }
static Fit* fit_of(const SkinActive* a, int ctype) {
    for (u32 i = 0; i < g_nfit; i++) if (g_fit[i].key == a->key) return &g_fit[i];
    if (g_nfit >= 64 || !a->pos_in || !a->weights || !a->indices || !a->count) return NULL;
    Fit* f = &g_fit[g_nfit++];
    memset(f, 0, sizeof *f); f->key = a->key; f->ctype = ctype;
    f->src.pos = a->pos_in; f->src.wts = a->weights; f->src.idx = a->indices; f->src.n = a->count; f->src.type = a->type;
    f->ok = fit_compute(f, tuned_bone(ctype));
    return f;
}

/* ---- the hat models: one per (model key, hat), placed by the fit and the tuning ---- */
static void place(NModelVertex* out, const Mesh* m, const Fit* f, int hat) {
    static const Tune none = {1.0f, 0, 0, 0, 0};
    const Tune* t = f->ctype >= 0 && f->ctype < MAXT ? &g_tune.t[f->ctype][hat] : &none;   /* (this hat on this character) */
    bool glasses = hat == H_SUNGLASSES;
    float s = (glasses ? f->fw : f->w) * t->size, sg = f->sign, w = f->w;
    const float* o = glasses ? f->eye : f->top;
    float up = t->up * w, fwd = t->fwd * w, side = t->side * w;
    /* (side: to the character's left = -x seen from the front: x across turns with the face) */
    float ox = o[0] - sg * side, oy = o[1] + up, oz = o[2] + sg * fwd;
    float ta = t->tilt * PI / 180.0f, cta = cosf(ta), sta = sinf(ta);
    for (u32 i = 0; i < m->nv; i++) {
        NModelVertex* v = &out[i];
        const HV* h = &m->v[i];
        float py = h->p[1] * cta - h->p[2] * sta, pz = h->p[1] * sta + h->p[2] * cta;   /* (a forward tilt: about x) */
        float ny = h->n[1] * cta - h->n[2] * sta, nz = h->n[1] * sta + h->n[2] * cta;
        /* canonical -> bind: y up, z front (a face to -z: turned 180 degrees) */
        v->pos[0] = ox + sg * s * h->p[0]; v->pos[1] = oy + s * py; v->pos[2] = oz + sg * s * pz;
        v->nrm[0] = sg * h->n[0]; v->nrm[1] = ny; v->nrm[2] = sg * nz;
        v->uv[0] = ((float)(h->c % 4) + 0.5f) / 4.0f; v->uv[1] = ((float)(h->c / 4) + 0.5f) / 4.0f;
        v->joints[0] = (u8)f->bone; v->joints[1] = v->joints[2] = v->joints[3] = 0;
        v->weights[0] = 128; v->weights[1] = v->weights[2] = v->weights[3] = 0;
        v->col[0] = v->col[1] = v->col[2] = v->col[3] = 255;
        v->tan[0] = 1; v->tan[1] = v->tan[2] = 0; v->tan[3] = 1;
    }
}
int nmodel_add_runtime(NModel* m);
static struct { u64 key; int hat, id; Fit* fit; } g_made[128];
static u32 g_nmade, g_built_gen;
int hats_model(const SkinActive* a, int hat, int ctype) {
    if (hat <= 0 || hat >= H_COUNT || !a) return -1;
    if (ctype < 0) ctype = hats_rider_type(a->key);
    tune_check();
    if (g_built_gen != g_tune_gen) {                                   /* (the tuning changed: refit, rebuild in place) */
        g_built_gen = g_tune_gen;
        for (u32 i = 0; i < g_nfit; i++) {
            int want = tuned_bone(g_fit[i].ctype);
            if (want != g_fit[i].forced) g_fit[i].ok = fit_compute(&g_fit[i], want);
        }
        for (u32 i = 0; i < g_nmade; i++) {
            NModel* nm = nmodel_get(g_made[i].id);
            if (!nm || !g_made[i].fit || !g_made[i].fit->ok) continue;
            Mesh m = {0};
            build(&m, g_made[i].hat);
            if (m.nv == nm->nv) {
                for (u32 k = 0; k < m.nv; k++) m.v[k].c = m.v[k].c;   /* (same mesh: placed again) */
                place(nm->v, &m, g_made[i].fit, g_made[i].hat);
                if (g_made[i].fit->bone >= 0) for (u32 k = 0; k < nm->nv; k++) nm->v[k].joints[0] = (u8)g_made[i].fit->bone;
                nm->vdirty = 1;
            }
            free(m.v); free(m.ix);
        }
    }
    for (u32 i = 0; i < g_nmade; i++) if (g_made[i].key == a->key && g_made[i].hat == hat) return g_made[i].id;
    if (g_nmade >= 128) return -1;
    Fit* f = fit_of(a, ctype);
    if (f && f->ctype < 0 && ctype >= 0) f->ctype = ctype;
    int id = -1;
    if (f && f->ok) {
        Mesh m = {0};
        build(&m, hat);
        NModel* nm = (NModel*)calloc(1, sizeof *nm);
        nm->key = 0x4841545300000000ull ^ a->key ^ (u64)hat;           /* ("HATS": never a character's key) */
        nm->nv = m.nv; nm->ni = m.ni; nm->nm = 1;
        nm->v = (NModelVertex*)calloc(m.nv, sizeof(NModelVertex));
        nm->idx = m.ix;
        place(nm->v, &m, f, hat);
        free(m.v);
        nm->mat[0].first = 0; nm->mat[0].count = m.ni; nm->mat[0].slot = 0;
        snprintf(nm->mat[0].texture, sizeof nm->mat[0].texture, "@hatpal");
        id = nmodel_add_runtime(nm);
        free(nm);
        fprintf(stderr, "hats: %s for model %016llX: %u vertices, model %d%c", NAMES[hat], (unsigned long long)a->key, m.nv, id, 10);
    }
    g_made[g_nmade].key = a->key; g_made[g_nmade].hat = hat; g_made[g_nmade].id = id; g_made[g_nmade].fit = f; g_nmade++;
    return id;
}

/* ---- the character select (ui.c sets it every field; gfx_queue.c asks per drawn model) ----
   Both panels draw the same shared model of a character, so a model gets the hat of the panel it is drawn in: by
   which side of the screen its draw is on (left: player 1's panel online; a single panel: this PC's hat) */
static volatile int g_cs_on, g_cs_single, g_cs_hat[2];
void hats_cs_set(bool on, bool single, int left, int right) { g_cs_single = single; g_cs_hat[0] = left; g_cs_hat[1] = right; g_cs_on = on; }
/* local multiplayer (user 2026-12-25: "Changing the hat on player 1 seems to change it for other players too"): n
   panels, each with its middle (menu units) and its player's hat; the model's place on screen says which is its own */
static volatile int g_cs_np; static volatile float g_cs_px[4]; static volatile int g_cs_ph[4];
void hats_cs_set_local(int n, const float* x, const int* hat) {
    for (int i = 0; i < n && i < 4; i++) { g_cs_px[i] = x[i]; g_cs_ph[i] = hat[i]; }
    g_cs_np = n; if (n) g_cs_on = 1;
}
int hats_cs_hat(u64 key, float view_x, float screen_x, int* panel) {
    *panel = view_x < 0 ? 1 : 2;
    {   static int on = -1; if (on < 0) on = getenv("SNC_CSKEYLOG") != NULL;   /* (tests) the select screen's models */
        static u64 seen[64]; static int n;
        if (on && g_cs_on) { bool have = false; for (int i = 0; i < n; i++) if (seen[i] == key) have = true;
                             if (!have && n < 64) { seen[n++] = key; fprintf(stderr, "cskeylog: model %016llX (rider type %d)%c", (unsigned long long)key, hats_rider_type(key), 10); } }
    }
    if (!g_cs_on || hats_rider_type(key) < 0) return 0;
    if (g_cs_np > 0) {
        int b = 0;
        for (int i = 1; i < g_cs_np && i < 4; i++) if (fabsf(g_cs_px[i] - screen_x) < fabsf(g_cs_px[b] - screen_x)) b = i;
        *panel = 1 + b;
        return g_cs_ph[b];
    }
    if (g_cs_single) return g_cs_hat[0];
    return g_cs_hat[view_x < 0 ? 0 : 1];
}
