/* Bots on track packs, STEP 3: the looseness band (2026-12-12; docs/LEVEL_EDITOR_PLAN.md "Bots: step 3 = the
   looseness band"). User 2026-12-09: "Make AI more dynamic on how loosely they follow the path ... have a setting on
   the racing line which is like the "Width" option"; 2026-12-12: "can we re add the looseness band now?".
   The rule of the new approach holds: the game's AI drives. An AI racer steers at a point a little ahead on its route
   (its steering 0x8016CD50 asks 0x8016C234 for the point speed x time x share along the route, into r1 + 8, and then
   stores the direction to it). Right after that point is found (hook 0x8016D024: r31 the steering object - its place
   at +0, the racer's AI controller + 0x90 at +0x64 -, the point x, y, z at r1 + 8) the port moves it ACROSS the racing
   line by the racer's own drift: width there (loose.txt) x a smooth wave over the ground, -1 .. 1, whose phases come
   from the level, the racer's slot and the races begun (the same on every machine). Nothing else is touched: no node
   of the line is moved in memory (the first version, aigate.c 2026-12-09, moved them for the call and put them back),
   the controls stay the game's.
   How far: (the band - 2) x 0.85 x the wave: the game's AI wanders 2 - 3 each side of its point by itself, and the
   racer is to stay inside the band; the band is the narrower of the one at the point and the one at the kart; never
   further than half the point's distance from the kart.
   Left alone: a slow racer (under 8: stuck, just respawned - it finds the line first; all of its drift from 20), and
   the ground round a loop (botloop.c botloop_calm: racers must reach the way in straight).
   loose.txt of a track pack (tools/trackbuild.py loose_file): "level <name>", "node <index> <width>" (the width each
   side; negative: the line is upside down there, its "left" turned round).
   Tests: SNC_BOTLOOSE=0 off; SNC_BOTLOOSEGAIN=f (0.85), SNC_BOTLOOSEMARGIN=f (2), SNC_BOTLOOSETURN=f (0.5); SNC_BOTLOOSELOG=1 logs every 30th field
   per racer "botloose: field slot char node across given width speed moved": where the kart is across the line (+ to
   the right of the line's way), the drift asked there (width x wave), and how far its point was moved. */
#include "machine.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_PTR 0x8032819Cu
#define NEW_RACE_GAP 600u
#define MAX_NODES 4096
#define SLOW 8.0f            /* a racer slower than this is not moved off the line */
#define FULL 20.0f           /* ... all of its drift from this speed (cruising is 35 - 70) */
#define MAX_MOVE 40.0f

typedef struct { char level[40]; int node; float w; } Loose;
static Loose* g_loose;
static int g_ln, g_lcap, g_on = -1, g_log;
static float g_gain = 0.85f, g_margin = 2.0f, g_turn = 0.5f;
static u32 g_rk[16], g_races;                        /* the AI racers (their controllers) in the order first seen: their slot */
static u64 g_reset;
static struct { u32 base, n; char level[40]; bool any; float w[MAX_NODES]; } g_w;   /* the line loaded: each node's width */

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 8 | p[1]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rs16(u32 a) { return (float)(int16_t)r16(a); }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
static u32 mix32(u32 h, u32 v) { h ^= v + 0x9E3779B9u + (h << 6) + (h >> 2); h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16; return h; }

const char* ailoop_race_level(void);
float botloop_calm(const char* lv, float x, float y, float z);

/* a pack folder's loose.txt (mods.c, for every pack) */
void botloose_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/loose.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Loose L;
        memset(&L, 0, sizeof L);
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (!level[0] || sscanf(line, "node %d %f", &L.node, &L.w) != 2 || L.node < 0 || L.node >= MAX_NODES || !(fabsf(L.w) > 0)) continue;
        if (L.w > 40.0f) L.w = 40.0f; else if (L.w < -40.0f) L.w = -40.0f;
        memcpy(L.level, level, sizeof L.level);
        if (g_ln == g_lcap) { g_lcap = g_lcap ? g_lcap * 2 : 64; g_loose = (Loose*)realloc(g_loose, sizeof *g_loose * (size_t)g_lcap); }
        g_loose[g_ln++] = L;
        n++;
    }
    fclose(f);
    g_w.base = 0;
    if (n) fprintf(stderr, "botloose: %s: %d loose racing-line node(s) on %s%c", packdir, n, level, 10);
}

/* the line in RAM (PATH_PTR: +4 nodes, +12 the nodes of 16 bytes {x, y, z, next, way x, way y, way z}) and its nodes'
   widths on the level raced; 0: no line, or none of its nodes is loose */
static u32 line_nodes(const char* lv, u32* nn) {
    const u32 base = okp(PATH_PTR) ? r32(PATH_PTR) : 0;
    if (!okp(base + 0x10)) return 0;
    const u32 n = r32(base + 4), nd = r32(base + 0xC);
    if (!n || n > MAX_NODES || !okp(nd) || !okp(nd + 16u * n - 4u)) return 0;
    if (g_w.base != base || g_w.n != n || strcasecmp(g_w.level, lv)) {
        g_w.base = base; g_w.n = n; g_w.any = false; snprintf(g_w.level, sizeof g_w.level, "%s", lv);
        memset(g_w.w, 0, sizeof g_w.w);
        for (int i = 0; i < g_ln; i++)
            if ((u32)g_loose[i].node < n && !strcasecmp(lv, g_loose[i].level)) { g_w.w[g_loose[i].node] = g_loose[i].w; g_w.any = true; }
    }
    *nn = n;
    return g_w.any ? nd : 0;
}

/* the racing line at a point moving the way (hx, hz): the nearest piece of it (a node to its next node) within 60
   (15 up or down) that goes that way: the width there, the line's way (unit, level), how far the point is across it
   (+ to the right of that way) and the piece's first node. false: none */
static bool line_at(u32 nd, u32 nn, float x, float y, float z, float hx, float hz, float* w, float* wx, float* wz, float* across, int* node) {
    float bd = 60.0f * 60.0f; bool got = false;
    for (u32 i = 0; i < nn; i++) {
        const u32 a = nd + 16u * i;
        const float ax = rs16(a), ay = rs16(a + 2), az = rs16(a + 4);
        if (fabsf(ay - y) > 40.0f || fabsf(ax - x) > 120.0f || fabsf(az - z) > 120.0f) continue;
        float dx = rs16(a + 8), dz = rs16(a + 12); const float dl = sqrtf(dx * dx + dz * dz);
        if (dl < 100.0f || dx * hx + dz * hz <= 0.0f) continue;
        dx /= dl; dz /= dl;
        float t = 0, qx = ax, qy = ay, qz = az, ww = g_w.w[i], ux = dx, uz = dz;
        const u32 j = r16(a + 6);
        if (!(j & 0x8000u) && j < nn) {
            const u32 b = nd + 16u * j;
            const float sx = rs16(b) - ax, sy = rs16(b + 2) - ay, sz = rs16(b + 4) - az, sl = sx * sx + sz * sz;
            if (sl > 1.0f) {
                t = ((x - ax) * sx + (z - az) * sz) / sl; t = t < 0 ? 0 : t > 1 ? 1 : t;
                qx = ax + sx * t; qy = ay + sy * t; qz = az + sz * t;
                ww = g_w.w[i] + (g_w.w[j] - g_w.w[i]) * t;
                float ex = rs16(b + 8), ez = rs16(b + 12); const float el = sqrtf(ex * ex + ez * ez);
                if (el >= 100.0f) {
                    ux = dx + (ex / el - dx) * t; uz = dz + (ez / el - dz) * t;
                    const float ul = sqrtf(ux * ux + uz * uz);
                    if (ul > 0.2f) { ux /= ul; uz /= ul; } else { ux = dx; uz = dz; }
                }
            }
        }
        if (fabsf(qy - y) > 15.0f) continue;
        const float d = (x - qx) * (x - qx) + (z - qz) * (z - qz);
        if (d >= bd) continue;
        bd = d; got = true;
        *w = ww; *wx = ux; *wz = uz; *across = (x - qx) * uz - (z - qz) * ux; *node = (int)i;
    }
    return got;
}

/* a racer's slot (by its AI controller, in the order first seen this race) */
static int slot(u32 ctl) {
    int k = 0;
    while (k < 16 && g_rk[k] && g_rk[k] != ctl) k++;
    if (k == 16) { memset(g_rk, 0, sizeof g_rk); k = 0; }
    g_rk[k] = ctl;
    return k;
}

/* racer k's drift at (x, z): a smooth wave over the ground (about 300 units from one side to the other), -1 .. 1 */
static float drift(const char* lv, int k, float x, float z) {
    u32 hl = 2166136261u;
    for (const char* p = lv; *p; p++) hl = (hl ^ (u32)tolower((unsigned char)*p)) * 16777619u;
    const u32 h = mix32(mix32(mix32(hl, 0x10053u), (u32)k), g_races);
    const float p1 = (float)(h & 1023u) * 0.00614f, p2 = (float)(h >> 10 & 1023u) * 0.00614f, p3 = (float)(h >> 20 & 1023u) * 0.00614f;
    const float v = (sinf(x * 0.019f + p1) + sinf(z * 0.023f + p2) + sinf((x + z) * 0.011f + p3)) * 0.6f;
    return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
}

static void setup(void) {
    if (g_on < 0) {
        const char* e = getenv("SNC_BOTLOOSE"); g_on = !(e && !strcmp(e, "0"));
        g_log = getenv("SNC_BOTLOOSELOG") ? atoi(getenv("SNC_BOTLOOSELOG")) : 0;
        e = getenv("SNC_BOTLOOSEGAIN"); if (e && atof(e) >= 0) g_gain = (float)atof(e);
        e = getenv("SNC_BOTLOOSEMARGIN"); if (e && atof(e) >= 0) g_margin = (float)atof(e);
        e = getenv("SNC_BOTLOOSETURN"); if (e && atof(e) > 0) g_turn = (float)atof(e);
    }
}

/* 0x8000C880, an AI racer's update (r3 its controller): a race begins (a controller without its brain yet): the slots
   are given out again and every racer gets another wave */
void botloose_ai(CPUState* c) {
    setup();
    if (!g_ln || !(g_on || g_log)) return;
    const u32 ctl = (u32)c->gpr[3];
    if (!okp(ctl + 140) || r32(ctl + 132) != 0) return;
    const u64 now = vi_fields();
    if (now - g_reset > NEW_RACE_GAP || !g_races) {
        g_races++; memset(g_rk, 0, sizeof g_rk);
        if (g_log) fprintf(stderr, "botloose: race %u begins at field %llu%c", g_races, (unsigned long long)now, 10);
    }
    g_reset = now;
}

/* 0x8016D024: an AI racer's steering point is found (r1 + 8); moved across the racing line by the racer's drift */
bool botloose_target(CPUState* c) {
    setup();
    if (!g_ln || !(g_on || g_log)) return false;
    const char* lv = ailoop_race_level();
    if (!lv || !lv[0]) return false;
    const u32 obj = (u32)c->gpr[31], sp = (u32)c->gpr[1];
    if (!okp(obj + 0x68) || !okp(sp + 20)) return false;
    const u32 ctl = r32(obj + 0x64) - 0x90u;
    if (!okp(ctl + 140)) return false;
    u32 nn; const u32 nd = line_nodes(lv, &nn);
    if (!nd) return false;
    const u64 now = vi_fields();
    const int k = slot(ctl);
    const u32 ent = okp(ctl + 28) ? r32(ctl + 24) - 12u : 0, car = okp(ent + 0xABC) ? r32(ent + 0xABC) : 0, kart = okp(car + 0x114) ? r32(car + 0x114) : 0;
    float sp_ = 0, vx = 0, vz = 0;
    if (okp(kart + 0x218)) { vx = rfl(kart + 0x210); vz = rfl(kart + 0x218); sp_ = sqrtf(vx * vx + vz * vz); }
    const float f = sp_ <= SLOW ? 0.0f : sp_ >= FULL ? 1.0f : (sp_ - SLOW) / (FULL - SLOW);
    const float px = rfl(obj), py = rfl(obj + 4), pz = rfl(obj + 8);
    const float tx = rfl(sp + 8), ty = rfl(sp + 12), tz = rfl(sp + 16);
    float moved = 0;
    if (g_on && f > 0.0f) {
        float w, ux, uz, ac; int nd_i;
        if (line_at(nd, nn, tx, ty, tz, tx - px, tz - pz, &w, &ux, &uz, &ac, &nd_i)) {
            float calm = botloop_calm(lv, tx, ty, tz); const float c2 = botloop_calm(lv, px, py, pz);
            if (c2 < calm) calm = c2;
            /* the band: the narrower of the one at the point and the one where the kart is (the point is ahead of the
               kart: at the narrow end of a way that opens out, the kart was steered off its line - measured, a split's
               last 40 units took 25 fields longer). The game's AI wanders 2 - 3 each side of its point by itself:
               that much of the band is left for it, so the racer stays inside (a band narrower than that moves
               nothing). And the point is never moved further than half its distance from the kart (a slow kart's
               point is close: it would turn across the road). */
            float room = fabsf(w), wk, kx_, kz_, ack; int nk;
            if (line_at(nd, nn, px, py, pz, sp_ > 5.0f ? vx : tx - px, sp_ > 5.0f ? vz : tz - pz, &wk, &kx_, &kz_, &ack, &nk) && fabsf(wk) < room) room = fabsf(wk);
            room -= g_margin;
            float o = room > 0.0f ? g_gain * (w < 0 ? -room : room) * drift(lv, k, tx, tz) * f * calm : 0.0f;
            const float far = g_turn * sqrtf((tx - px) * (tx - px) + (tz - pz) * (tz - pz));
            if (o > far) o = far; else if (o < -far) o = -far;
            if (o > MAX_MOVE) o = MAX_MOVE; else if (o < -MAX_MOVE) o = -MAX_MOVE;
            if (fabsf(o) > 0.01f) { wfl(sp + 8, tx + uz * o); wfl(sp + 16, tz - ux * o); moved = o; }
        }
    }
    if (g_log && (g_log > 1 || now % 30u == (u64)k % 30u)) {   /* (tests) where the kart is across the line, and what was asked there */
        float w, ux, uz, ac; int nd_i;
        float hx = vx, hz = vz;
        if (sp_ < 5.0f) { hx = tx - px; hz = tz - pz; }
        if (line_at(nd, nn, px, py, pz, hx, hz, &w, &ux, &uz, &ac, &nd_i))
            fprintf(stderr, "botloose: %llu %d %u %d %.1f %.1f %.1f %.0f %.1f%c", (unsigned long long)now, k, okp(ent + 0xA98) ? r32(ent + 0xA94) : 99u, nd_i, ac,
                    w * drift(lv, k, px, pz) * botloop_calm(lv, px, py, pz), w, sp_, moved, 10);
    }
    return false;
}
