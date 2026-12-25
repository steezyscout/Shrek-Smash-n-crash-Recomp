/* Track packs' movers that launch the karts they hit (level editor, 2026-12-14: a fast moving object "is clipping
   past me without pushing me" ... "I'd like to launch the racer to the direction the racer is getting pushed towards").
   Why: the game moves a world animation's collision once a physics step (1/60 s). A hull that moves farther in one
   step than the kart's sphere reaches past it, and the game's push only resolves overlaps, so a fast object goes
   through the karts (tests 2026-12-14, E:/snc_budget/mo: a barrier swinging 20 back and forth in 0.1 s; karts sat
   inside its sweep).
   How the game keeps a mover's collision (RE 2026-12-14, probe in E:/snc_budget/mo/movehit_probe.c):
     EntityWorldAnimation (class 0x802B8DC0): +0x80/+0x84/+0x88 its position (the editor's x, y, z), +0xD8 the clip's time,
       +0x184 -> part list {?, count, -> records}: records of 0x10 {?, -> bone name, ?, -> shape}, the shape's local box:
       middle +0x18, half sizes +0x28 (the hull's, about 0.01 more);
       +0x188 -> its parts' bodies in the same order: type 0x80344570, rows +0x60/+0x70/+0x80 and position +0x90 (this
       step), the same at +0xE0/+0xF0/+0x100 and +0x110 (the step before); world = position + local x row0 + y row1 + z row2.
     A kart (type 0x80344510): +0x1F0 its sphere's middle (radius 1.55), +0x210 velocity (units a second).
   What it does, once a physics step for each kart and each listed mover part that moved: the kart's middle in the
   part's frame before (a) and now (b); when a was outside the part's box grown by the kart's size and the way from a
   to b meets it, the part swept into the kart (karts touching it or riding on it are left to the game's own contact): the kart is put on the face that hit it, and launched along that face's movement
   (the speed of the hull there x 1.5, at most 60, times the mover's strength) with a little hop. Slow parts (under
   6 a second) are left to the game.
   movehit.txt of a track pack (tools/trackbuild.py movehit_file):
     level <name>
     mover <x> <y> <z> <strength>     the mover's position (as entity +0x80) and its launch strength (0.1 - 3)
   SNC_MOVEHIT=0: off. SNC_MOVEHIT_LOG=1: each launch. */
#include "machine.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WA_CLASS 0x802B8DC0u
#define PART_TYPE 0x80344570u
#define KART_TYPE 0x80344510u
#define KART_R 1.8f          /* the kart's reach from its sphere's middle (sphere 1.55, the wheels' rays a bit more) */
#define MIN_SPEED 6.0f       /* parts slower than this: the game's own push */
#define LAUNCH_X 1.5f        /* the kart's launch speed: the hull's speed there times this ... */
#define LAUNCH_MAX 60.0f     /* ... at most this (220 km/h is 61), times the mover's strength */
#define HOP 0.2f             /* and this share of it upwards */
#define MARGIN 0.15f
#define STEP 60.0f           /* physics steps a second */

typedef struct { char level[40]; float x, y, z, k; } Mover;
static Mover* g_mv;
static int g_n, g_cap, g_on = -1, g_log;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static bool okp(u32 a) { return a >= 0x80000000u && a <= SNC_GRAM_END - 4u; }

const char* ailoop_race_level(void);

void movehit_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/movehit.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        Mover m;
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (sscanf(line, "mover %f %f %f %f", &m.x, &m.y, &m.z, &m.k) != 4 || !level[0]) continue;
        snprintf(m.level, sizeof m.level, "%s", level);
        if (g_n == g_cap) { g_cap = g_cap ? 2 * g_cap : 8; g_mv = realloc(g_mv, (size_t)g_cap * sizeof *g_mv); }
        g_mv[g_n++] = m;
    }
    fclose(f);
    fprintf(stderr, "movehit: %s: %d launching mover(s) so far%c", packdir, g_n, 10);
}

/* the race's movers: found once a level (a scan of the game's RAM for world animations at the listed spots) */
#define MAXP 32
static struct { u32 ent, body; float c[3], h[3], k; float last[3]; } g_p[MAXP];
static int g_np;
static u32 g_karts_at;            /* the karts' array the scan was made for (a new race: a new scan) */
static char g_lv[40];
static u64 g_scan_at;
/* each kart and part: the step last looked at (its position then) and when it was last launched */
static struct { u32 k; float seen[MAXP][3]; u64 hit[MAXP]; } g_k[8];

static bool same3(const float* a, float x, float y, float z) { return a[0] == x && a[1] == y && a[2] == z; }

static void scan(const char* lv) {
    g_np = 0;
    memset(g_k, 0, sizeof g_k);
    for (u32 b = 0x80400000u; okp(b + 0x1F0) && g_np < MAXP; b += 4) {
        if (r32(b) != WA_CLASS) continue;
        const float x = rfl(b + 0x80), y = rfl(b + 0x84), z = rfl(b + 0x88);
        float k = -1;
        for (int i = 0; i < g_n; i++)
            if (!strcmp(g_mv[i].level, lv) && fabsf(g_mv[i].x - x) < 0.05f && fabsf(g_mv[i].y - y) < 0.05f && fabsf(g_mv[i].z - z) < 0.05f) k = g_mv[i].k;
        if (k < 0) continue;
        const u32 L = r32(b + 0x184), A = r32(b + 0x188);
        if (!okp(L + 8) || !okp(A)) continue;
        const u32 n = r32(L + 4), rec = r32(L + 8);
        for (u32 i = 0; i < n && i < 8 && g_np < MAXP; i++) {
            const u32 sh = okp(rec + 0x10 * i + 0xC) ? r32(rec + 0x10 * i + 0xC) : 0, body = okp(A + 4 * i) ? r32(A + 4 * i) : 0;
            if (!okp(sh + 0x34) || !okp(body + 0x120) || r32(body + 4) != PART_TYPE) continue;
            g_p[g_np].ent = b; g_p[g_np].body = body; g_p[g_np].k = k;
            for (int q = 0; q < 3; q++) { g_p[g_np].c[q] = rfl(sh + 0x18 + 4 * q); g_p[g_np].h[q] = rfl(sh + 0x28 + 4 * q); }
            if (g_log)
                fprintf(stderr, "movehit: mover at (%.1f, %.1f, %.1f) part %u: box middle (%.2f %.2f %.2f) half (%.2f %.2f %.2f), strength %.2f%c",
                        x, y, z, i, g_p[g_np].c[0], g_p[g_np].c[1], g_p[g_np].c[2], g_p[g_np].h[0], g_p[g_np].h[1], g_p[g_np].h[2], k, 10);
            g_np++;
        }
    }
    if (g_log) fprintf(stderr, "movehit: level %s: %d moving part(s) of the pack%c", lv, g_np, 10);
}

/* world -> a part's frame (rows at r, position at p) and back */
static void to_local(u32 b, u32 r, u32 p, const float* w, float* l) {
    const float d[3] = {w[0] - rfl(b + p), w[1] - rfl(b + p + 4), w[2] - rfl(b + p + 8)};
    for (int i = 0; i < 3; i++) l[i] = d[0] * rfl(b + r + 0x10 * i) + d[1] * rfl(b + r + 0x10 * i + 4) + d[2] * rfl(b + r + 0x10 * i + 8);
}
static void to_world(u32 b, u32 r, u32 p, const float* l, float* w) {
    for (int c = 0; c < 3; c++) w[c] = rfl(b + p + 4 * c) + l[0] * rfl(b + r + 4 * c) + l[1] * rfl(b + r + 0x10 + 4 * c) + l[2] * rfl(b + r + 0x20 + 4 * c);
}

/* the segment from o along d (t 0..1, or further) against a box: its entry and exit t; false when it misses */
static bool slab(const float* o, const float* d, const float* lo, const float* hi, float* t0, float* t1) {
    float a = -1e30f, z = 1e30f;
    for (int q = 0; q < 3; q++) {
        if (fabsf(d[q]) < 1e-9f) { if (o[q] < lo[q] || o[q] > hi[q]) return false; continue; }
        float u = (lo[q] - o[q]) / d[q], v = (hi[q] - o[q]) / d[q];
        if (u > v) { const float s = u; u = v; v = s; }
        if (u > a) a = u;
        if (v < z) z = v;
        if (a > z) return false;
    }
    *t0 = a; *t1 = z;
    return true;
}

static void kart_hit(int ki, u32 kart, int pi) {
    const u32 B = g_p[pi].body;
    if (g_p[pi].k <= 0) return;
    const float p[3] = {rfl(kart + 0x1F0), rfl(kart + 0x1F4), rfl(kart + 0x1F8)};
    if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2])) return;
    const float cx = rfl(B + 0x90), cy = rfl(B + 0x94), cz = rfl(B + 0x98);
    if (same3(g_k[ki].seen[pi], cx, cy, cz)) return;            /* this step already looked at */
    g_k[ki].seen[pi][0] = cx; g_k[ki].seen[pi][1] = cy; g_k[ki].seen[pi][2] = cz;
    float a[3], b[3], lo[3], hi[3];
    to_local(B, 0xE0, 0x110, p, a);                              /* the kart in the part's frame a step ago ... */
    to_local(B, 0x60, 0x90, p, b);                               /* ... and now */
    for (int q = 0; q < 3; q++) { lo[q] = g_p[pi].c[q] - g_p[pi].h[q] - KART_R; hi[q] = g_p[pi].c[q] + g_p[pi].h[q] + KART_R; }
    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, t0, t1;
    const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1e-4f || !slab(a, d, lo, hi, &t0, &t1) || t0 > 1.0f || t0 < 0.0f) return;   /* (outside its reach a step
                                                       ago and swept into: a kart already touching or riding it is the game's) */
    /* the face the part hit it with: back from b towards a, where that way leaves the box */
    float back[3] = {-d[0] / len, -d[1] / len, -d[2] / len}, s0, s1;
    if (!slab(b, back, lo, hi, &s0, &s1)) return;
    float q[3], qw[3], q0[3], v[3];
    for (int i = 0; i < 3; i++) q[i] = b[i] + back[i] * (s1 + MARGIN);
    to_world(B, 0x60, 0x90, q, qw);
    to_world(B, 0xE0, 0x110, q, q0);
    for (int i = 0; i < 3; i++) v[i] = (qw[i] - q0[i]) * STEP;       /* the hull's speed there */
    const float sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (sp < MIN_SPEED) return;
    const u64 now = vi_fields();
    const bool fresh = now >= g_k[ki].hit[pi] + 15;               /* (once a quarter second: the rest only put out) */
    float kv[3] = {rfl(kart + 0x210), rfl(kart + 0x214), rfl(kart + 0x218)};
    const float u[3] = {v[0] / sp, v[1] / sp, v[2] / sp};
    float L = sp * LAUNCH_X; if (L > LAUNCH_MAX) L = LAUNCH_MAX; L *= g_p[pi].k;
    const float along = kv[0] * u[0] + kv[1] * u[1] + kv[2] * u[2];
    if (along < L) for (int i = 0; i < 3; i++) kv[i] += u[i] * (L - along);
    if (fresh && kv[1] < L * HOP) kv[1] = L * HOP;
    for (int i = 0; i < 3; i++) { wfl(kart + 0x1F0 + 4u * (u32)i, qw[i]); wfl(kart + 0x210 + 4u * (u32)i, kv[i]); }
    if (fresh) g_k[ki].hit[pi] = now;
    if (g_log)
        fprintf(stderr, "movehit: field %llu kart %08X hit by part %d (hull %.0f a second): moved (%.1f %.1f %.1f) -> (%.1f %.1f %.1f), velocity (%.1f %.1f %.1f)%s%c",
                (unsigned long long)now, kart, pi, sp, p[0], p[1], p[2], qw[0], qw[1], qw[2], kv[0], kv[1], kv[2], fresh ? "" : " (again)", 10);
}

/* a racer's controls (hook 0x80092500, before botloop.c): never takes the call */
void movehit_controls(CPUState* c) {
    if (!g_n) return;
    if (g_on < 0) { const char* e = getenv("SNC_MOVEHIT"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_MOVEHIT_LOG") != NULL; }
    if (!g_on) return;
    const u32 o = (u32)c->gpr[3];
    if (!okp(o + 448)) return;
    const u32 k = r32(o + 276);
    if (!okp(k + 0x5CC) || r32(k + 4) != KART_TYPE) return;
    const char* lv = ailoop_race_level();
    const u32 base = okp(0x802B8980u) ? r32(0x802B8980u) : 0, k0 = okp(base + 0xE8) ? r32(base + 0xE8) : 0;
    if (!lv[0] || !okp(k0)) return;
    bool any = false;
    for (int i = 0; i < g_n && !any; i++) any = !strcmp(g_mv[i].level, lv);
    if (!any) return;
    const u64 now = vi_fields();
    const bool newrace = k0 != g_karts_at || strcmp(lv, g_lv) != 0;
    bool bad = false;
    for (int i = 0; i < g_np && !bad; i++) bad = r32(g_p[i].ent) != WA_CLASS || r32(g_p[i].body + 4) != PART_TYPE;
    static int tries;
    if (newrace) tries = 0;
    if (newrace || ((bad || g_np == 0) && now >= g_scan_at && tries < 3)) {   /* (a few tries a race, 2 s apart) */
        g_karts_at = k0; snprintf(g_lv, sizeof g_lv, "%s", lv); g_scan_at = now + 120; tries++;
        scan(lv);
        bad = false;
    }
    if (bad) { g_np = 0; return; }
    if (k < k0 || (k - k0) % 0x980 || (k - k0) / 0x980 >= 8) return;
    const int ki = (int)((k - k0) / 0x980);
    if (g_k[ki].k != k) { memset(&g_k[ki], 0, sizeof g_k[ki]); g_k[ki].k = k; }
    if (getenv("SNC_MOVEHIT_TRACE") && g_np) {
        static float lz = 1e9f; const u32 B = g_p[0].body;
        if (rfl(B + 0x98) != lz) { lz = rfl(B + 0x98); const u32 V = r32(g_p[0].ent + 0xC0); fprintf(stderr, "movehit trace: field %llu drawn z %.2f t %.3f part now (%.2f %.2f %.2f) before (%.2f %.2f %.2f)%c", (unsigned long long)now, okp(V + 8) ? rfl(V + 8) : 0.f, rfl(g_p[0].ent + 0xD8), rfl(B + 0x90), rfl(B + 0x94), rfl(B + 0x98), rfl(B + 0x110), rfl(B + 0x114), rfl(B + 0x118), 10); }
    }
    if (ki == 0) {                                /* SNC_MOVEHIT_PARTS=1: every part's place, once a second */
        static int on = -1; static unsigned long long at; if (on < 0) on = getenv("SNC_MOVEHIT_PARTS") != NULL;
        if (on && g_np && (unsigned long long)now >= at) {
            at = (unsigned long long)now + 50; fprintf(stderr, "movehit parts: field %llu:", (unsigned long long)now);
            for (int i = 0; i < g_np; i++) fprintf(stderr, " (%.1f %.1f %.1f)", rfl(g_p[i].body + 0x90), rfl(g_p[i].body + 0x94), rfl(g_p[i].body + 0x98));
            fprintf(stderr, "%c", 10);
        }
    }
    for (int i = 0; i < g_np; i++) kart_hit(ki, k, i);
}

/* a mover's collision body steered to its bone (hook 0x80088F64: body r3, the bone's matrix r4 (position +48), the
   step f1). The game's: per axis the speed to the bone (offsets under 0.1 left), clamped to +-25 a second, a quarter
   of it mixed into three quarters of the old speed; so a hull faster than 25 a second fell behind its drawn model
   and caught up only once it stopped (user 2026-12-14: "the collision updates only when the movement stops").
   The pack's movers: the speed that lands it on its bone this step (at most 1000 a second). Rotation is not
   clamped by the game (0x80089150). */
bool movehit_follow(CPUState* c) {
    if (!g_np || !g_on) return false;
    const u32 B = (u32)c->gpr[3], M = (u32)c->gpr[4];
    int i = 0;
    while (i < g_np && g_p[i].body != B) i++;
    if (i == g_np || !okp(M + 60) || !okp(B + 0x220)) return false;
    const float dt = (float)c->fpr[1];
    if (!(dt > 1e-5f && dt < 1.0f)) return false;
    float v[3], sp = 0;
    for (int q = 0; q < 3; q++) { v[q] = (rfl(M + 48 + 4u * (u32)q) - rfl(B + 0x90 + 4u * (u32)q)) / dt; sp += v[q] * v[q]; }
    sp = sqrtf(sp);
    if (!isfinite(sp)) return false;
    if (sp > 1000.0f) for (int q = 0; q < 3; q++) v[q] *= 1000.0f / sp;
    for (int q = 0; q < 3; q++) wfl(B + 0x210 + 4u * (u32)q, v[q]);
    wfl(B + 0x21C, 0.0f);
    extern u8 g_snc_hook_goto;
    c->pc = c->lr;                                                 /* blr: back to the caller */
    g_snc_hook_goto = 1;
    return true;
}
