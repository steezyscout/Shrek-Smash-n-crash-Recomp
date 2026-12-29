/* Bots on track packs, STEP 2: the loop driver (2026-12-12; docs/LEVEL_EDITOR_PLAN.md "Bots: step 2 = loops").
   The game's AI steers by the plan view. On a loop-the-loop its next point soon looks behind it: it brakes on the
   climb (logged brake 1 from a fifth of the way up), and coming down it steers across the road, wedges against a
   rail or drops off (12 races, 50 tries: 25 through, 12 respawned after the top, 6 stuck, the rest stalled).
   So inside a loop - and only there - the port drives the kart; everywhere else the game's AI does:
     entry gate   the run-in: the last RUNIN before the way in, in its lane, moving forward, level, and the racer's
                  place on the racing line is on a link that leads onto the loop (so a racer passing beside the way
                  in on another road is left alone); or already on the loop's road and moving along it
     on the loop  full throttle, no brake; steered along the loop's own road: the road's middle is at
                  lat = D x angle / 360 degrees across (the loop moves over by D as it goes round); the kart's right
                  stays the loop's right all the way round (it only pitches), so a steer to the right moves it to the
                  loop's right upside down too
     exit gate    round (the angle past 360 degrees) and EXIT past the way out's start: the game's AI again
     given up     off the road's surface, across a rail, or stopped: the game's AI again (and its respawn, or
                  botroute.c's wedged check)
   Hook 0x80092500 (a racer's controls: object r3, kart [r3+276] unless [r3+448] != 0; steer f1 (+ right), throttle
   f2, brake f3): only those three values are changed; the game's own setter stores them.
   loops.txt of a track pack (tools/trackbuild.py loops_file):
     level <name>
     loop <x> <y> <z> <fx> <fz> <R> <W> <D>   (game space) the way in at (x, y, z) on the road, forward (fx, fz),
                                              radius R, road width W, the way out D to the right of the way in
                                              (D < 0: to the left)
   The road (tools/trackroads.py loop_quads): along s = R sin a, up h = R (1 - cos a), across D a / 360.
   SNC_BOTLOOP=0: off (the game's AI on loops); =gas: full throttle only, the game's AI steers (tests). SNC_BOTLOOPLOG=1: each take-over, hand-back and give-up. */
#include "machine.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_PTR 0x8032819Cu
#define KART_TYPE 0x80344510u
#define RUNIN 30.0f          /* the run-in: this far before the way in */
#define EXIT 12.0f           /* handed back this far past the way out's start */
#define LANE_IN 1.5f         /* the run-in's lane: this much inside the road's edges */
#define OFF_ROAD 9.0f        /* this far from the road's surface (towards or away from the loop's middle): off it */
#define ON_ROAD_IN 7.0f       /* taken over on the loop's road: a kart this far inside the road's circle at most ... */
#define ON_ROAD_OUT 2.0f      /* ... and this far outside it (a kart rides 2 - 3 inside; one on the ground under the climb
                                 is 5 - 8 outside: 50 karts of the road under the loop were taken over for a moment) */
#define OFF_RAIL 5.0f        /* this far past a rail across: off it */
#define STALL_SPEED 3.0f
#define STALL_T 45.0f        /* slower than STALL_SPEED for this long (60ths of a second of the game's time): stopped */
#define ON_CLIMB 6.0f         /* a kart this far over the way in's height is on the climb */
#define IN_RAILS 2.5f         /* this far inside a rail: on the loop's road, not on a road beside it */
#define MIN_ALONG 5.0f       /* taken over on the loop's road only when moving along it at least this fast */
#define LAT_GAIN 1.5f        /* the speed across wanted, per unit off the road's middle */
#define LAT_CAP 0.25f        /* ... at most this share of the speed along */
#define STEER_GAIN 2.5f      /* steer per radian between the heading wanted and the heading moved at */

typedef struct { char level[40]; float x, y, z, fx, fz, R, W, D; int nl; uint16_t link[24]; u32 base; } Loop;
static Loop* g_loop;
static int g_n, g_cap, g_on = -1, g_log, g_gas;
/* each kart in a loop: phase 1 the run-in, 2 on the loop, 3 round (the way out) */
static struct { u32 k; int loop, phase; float ang, last_th, slow; double slow_at; u64 at; } g_in[16];

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 r16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 8 | p[1]; }
static float rs16(u32 a) { return (float)(int16_t)r16(a); }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

const char* ailoop_race_level(void);

/* a pack folder's loops.txt (mods.c, for every pack) */
void botloop_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/loops.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Loop L;
        memset(&L, 0, sizeof L);
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (sscanf(line, "loop %f %f %f %f %f %f %f %f", &L.x, &L.y, &L.z, &L.fx, &L.fz, &L.R, &L.W, &L.D) == 8 && level[0] && L.R > 1.0f) {
            memcpy(L.level, level, sizeof L.level);
            if (g_n == g_cap) { g_cap = g_cap ? g_cap * 2 : 8; g_loop = (Loop*)realloc(g_loop, sizeof *g_loop * (size_t)g_cap); }
            g_loop[g_n++] = L;
            n++;
        }
    }
    fclose(f);
    if (n) fprintf(stderr, "botloop: %s: %d loop(s) on %s%c", packdir, n, level, 10);
}

/* does the level raced have a loop (botroute.c: its wedged check runs there too) */
bool botloop_level(const char* lv) {
    for (int i = 0; i < g_n; i++) if (!strcasecmp(lv, g_loop[i].level)) return true;
    return false;
}

/* botloose.c: how much of a racer's drift across the racing line is left at a point: none round a loop (from 60 before
   its circle to 40 past it, its lanes and 8 beside them: a racer must reach the way in straight, and leaves the way
   out on the line), all of it 40 further out */
float botloop_calm(const char* lv, float x, float y, float z) {
    float f = 1.0f;
    for (int i = 0; i < g_n; i++) {
        const Loop* L = &g_loop[i];
        if (strcasecmp(lv, L->level)) continue;
        const float dx = x - L->x, dz = z - L->z, mir = L->D < 0 ? -1.0f : 1.0f, D = fabsf(L->D);
        const float s = dx * L->fx + dz * L->fz, lat = (dx * L->fz - dz * L->fx) * mir, h = y - L->y;
        if (h < -15.0f || h > 2.0f * L->R + 15.0f) continue;
        float out = 0, v;
        v = -L->R - 60.0f - s; if (v > out) out = v;
        v = s - L->R - 40.0f; if (v > out) out = v;
        v = -L->W / 2 - 8.0f - lat; if (v > out) out = v;
        v = lat - D - L->W / 2 - 8.0f; if (v > out) out = v;
        v = out >= 40.0f ? 1.0f : out / 40.0f;
        if (v < f) f = v;
    }
    return f;
}

/* a point in a loop's frame: along the way in's forward, across (to the way out's side), up from the way in */
static void frame(const Loop* L, float x, float y, float z, float* s, float* lat, float* h) {
    const float dx = x - L->x, dz = z - L->z, mir = L->D < 0 ? -1.0f : 1.0f;
    *s = dx * L->fx + dz * L->fz; *lat = (dx * L->fz - dz * L->fx) * mir; *h = y - L->y;
}
/* is a point on the loop's road, above the foot: within OFF_ROAD of its circle, between its rails, a fifth of R up */
static bool on_road(const Loop* L, float s, float lat, float h) {
    const float D = fabsf(L->D), rc = sqrtf(s * s + (h - L->R) * (h - L->R));
    float th = atan2f(s, L->R - h); if (th < 0) th += 6.2831853f;
    return fabsf(rc - L->R) < OFF_ROAD && fabsf(lat - D * th / 6.2831853f) < L->W / 2 + 3.0f && h > 0.2f * L->R;
}

/* the racing line's links that lead onto a loop: those with a point on its road, and the links into their sections
   (once per loop and line: the line in RAM, PATH_PTR: +0 sections, +4 nodes, +8 offsets, +12 nodes of 16 bytes
   {x, y, z, next}; a section: x, y, z, then links of 12 bytes {cost, first node << 8 | target, ...}, ended 0xFFFF) */
static void loop_links(Loop* L) {
    const u32 base = okp(PATH_PTR) ? r32(PATH_PTR) : 0;
    if (L->base == base) return;
    L->base = base; L->nl = 0;
    if (!okp(base + 16)) return;
    const u32 ns = r32(base), nn = r32(base + 4), tab = r32(base + 8), nodes = r32(base + 12);
    if (ns == 0 || ns > 255 || !okp(tab + 2 * ns) || !okp(nodes + 16 * nn)) return;
    unsigned char first[32];                                  /* sections a loop link leaves from */
    memset(first, 0, sizeof first);
    for (int pass = 0; pass < 2; pass++)
        for (u32 sec = 0; sec < ns; sec++) {
            const u32 so = base + r16(tab + 2 * sec);
            for (u32 l = so + 6; okp(l + 12) && r16(l) != 0xFFFFu && L->nl < 24; l += 12) {
                const u32 code = r16(l + 2), to = code & 255u;
                bool hit = false;
                if (pass == 0) {
                    float s, lat, h;
                    u32 j = code >> 8;
                    for (int g = 0; j < nn && g < 64 && !hit; g++) {
                        const u32 a = nodes + 16 * j;
                        frame(L, rs16(a), rs16(a + 2), rs16(a + 4), &s, &lat, &h);
                        hit = on_road(L, s, lat, h);
                        j = r16(a + 6); if (j & 0x8000u) break;
                    }
                    if (!hit && to < ns) {
                        const u32 t = base + r16(tab + 2 * to);
                        frame(L, rs16(t), rs16(t + 2), rs16(t + 4), &s, &lat, &h);
                        hit = on_road(L, s, lat, h);
                    }
                    if (hit) first[sec >> 3] |= (unsigned char)(1u << (sec & 7));
                } else hit = to < ns && (first[to >> 3] >> (to & 7) & 1u) && !(first[sec >> 3] >> (sec & 7) & 1u);
                if (hit) L->link[L->nl++] = (uint16_t)(sec << 8 | to);
            }
        }
    if (g_log) {
        fprintf(stderr, "botloop: the loop at (%.0f, %.0f, %.0f): racing-line links onto it:", L->x, L->y, L->z);
        for (int i = 0; i < L->nl; i++) fprintf(stderr, " %u>%u", L->link[i] >> 8, L->link[i] & 255u);
        fprintf(stderr, "%c", 10);
    }
}

static void say(const char* what, u32 k, const Loop* L, float s, float lat, float h, float ang, float sp) {
    if (!g_log) return;
    fprintf(stderr, "botloop: field %llu kart %08X %s (along %.0f, across %.1f, up %.0f, round %.0f deg, speed %.0f) loop at (%.0f, %.0f)%c",
            (unsigned long long)vi_fields(), k, what, s, lat, h, ang * 57.29578f, sp, L->x, L->z, 10);
}

bool botloop_controls(CPUState* c) {
    if (!g_n) return false;
    if (g_on < 0) { const char* e = getenv("SNC_BOTLOOP"); g_on = !(e && !strcmp(e, "0")); g_gas = e && !strcmp(e, "gas"); g_log = getenv("SNC_BOTLOOPLOG") ? atoi(getenv("SNC_BOTLOOPLOG")) > 1 ? 2 : 1 : 0; }
    if (!g_on) return false;
    const u32 o = (u32)c->gpr[3];
    if (!okp(o + 448) || r32(o + 448) != 0) return false;
    const u32 k = r32(o + 276);
    if (!okp(k + 0x5CC) || r32(k + 4) != KART_TYPE) return false;
    const u32 car = r32(k + 0x2EC), e = okp(car + 0x2E4) ? r32(car + 0x2E0) : 0;
    if (!okp(e + 0xAAC) || r32(e + 0xAA8) == 1) return false;            /* a human racer: as they drive */
    const float px = rfl(k + 0x1F0), py = rfl(k + 0x1F4), pz = rfl(k + 0x1F8);
    const float vx = rfl(k + 0x210), vy = rfl(k + 0x214), vz = rfl(k + 0x218);
    int q = 0, slot = -1;
    for (; q < 16; q++) if (g_in[q].k == k) { slot = q; break; }
    const u64 now = vi_time60();
    if (slot >= 0 && now > g_in[slot].at + 30) { g_in[slot].k = 0; slot = -1; }   /* (not driven for half a second: a new race, a respawn) */
    const char* lv = NULL;
    for (int i = 0; i < g_n; i++) {
        Loop* L = &g_loop[i];
        if (slot >= 0 && g_in[slot].loop != i) continue;
        float s, lat, h;
        frame(L, px, py, pz, &s, &lat, &h);
        const float D = fabsf(L->D), mir = L->D < 0 ? -1.0f : 1.0f, R = L->R;
        if (slot < 0 && (s < -R - RUNIN || s > R + OFF_ROAD || lat < -L->W || lat > D + L->W || h < -6.0f || h > 2.0f * R + 6.0f)) continue;
        if (!lv) lv = ailoop_race_level();
        if (strcasecmp(lv, L->level)) continue;
        const float rc = sqrtf(s * s + (h - R) * (h - R));
        float th = atan2f(s, R - h); if (th < 0) th += 6.2831853f;      /* the angle round from the foot, 0 .. 360 degrees */
        const float sp = sqrtf(vx * vx + vy * vy + vz * vz);
        if (slot < 0) {
            /* the entry gate */
            const float vf = vx * L->fx + vz * L->fz;
            int ph = 0; float ang = 0;
            if (s < 0.0f && s > -RUNIN && fabsf(lat) < L->W / 2 - LANE_IN && fabsf(h) < 4.0f && vf > 10.0f && vf > 0.7f * sp) {
                loop_links(L);
                const u32 rec = r32(e + 0xC4), key = (rec >> 24) << 8 | (rec & 255u);
                for (int j = 0; j < L->nl && !ph; j++) if (L->link[j] == key) ph = 1;
            } else if (rc - R > -ON_ROAD_IN && rc - R < ON_ROAD_OUT && h > 1.0f && h < 2.0f * R + 4.0f) {
                /* on the loop's road: the foot is two lanes (the way in, and the way out D across). On the way
                   in: well between the rails (IN_RAILS) from its start - a kart that crosses the way in at an angle
                   has a rail ahead, and every unit counts (found: racers of the road beside the loop, wide in its
                   bend, crossed the way in, were taken over 6 up and still went over the rail: 4 of 5 give-ups);
                   near a rail only once it climbs (ON_CLIMB up: another road may run level beside the start) */
                ang = th;
                if (th < 0.6f && fabsf(lat - D) < fabsf(lat)) ang = th + 6.2831853f;
                const float want = D * (ang > 6.2831853f ? 6.2831853f : ang) / 6.2831853f;
                const float ca = cosf(ang), sa = sinf(ang), vt = (vx * L->fx + vz * L->fz) * ca + vy * sa;
                if (fabsf(lat - want) < L->W / 2 + 1.0f && vt > MIN_ALONG && (ang > 3.14159f || (s > 0.0f && (h > ON_CLIMB || fabsf(lat - want) < L->W / 2 - IN_RAILS))) &&
                    !(ang >= 6.2831853f - 0.05f && s > EXIT - 3.0f))
                    ph = ang >= 6.2831853f - 0.05f ? 3 : 2;
            }
            if (!ph) continue;
            for (q = 0; q < 16 && g_in[q].k; q++) {}
            if (q == 16) { memset(g_in, 0, sizeof g_in); q = 0; }
            slot = q;
            g_in[slot].k = k; g_in[slot].loop = i; g_in[slot].phase = ph; g_in[slot].ang = ang; g_in[slot].last_th = th; g_in[slot].slow = 0;
            say(ph == 1 ? "taken over on the run-in" : "taken over on the loop", k, L, s, lat, h, ang, sp);
        }
        g_in[slot].at = now;
        /* where it is round the loop */
        if (g_in[slot].phase == 1 && s >= 0.0f) { g_in[slot].phase = 2; g_in[slot].ang = th < 3.14159f ? th : 0.0f; g_in[slot].last_th = th; }
        if (g_in[slot].phase == 2) {
            float d = th - g_in[slot].last_th;
            if (d > 3.14159f) d -= 6.2831853f; else if (d < -3.14159f) d += 6.2831853f;
            g_in[slot].ang += d; g_in[slot].last_th = th;
            if (g_in[slot].ang >= 6.2831853f - 0.05f) g_in[slot].phase = 3;
        }
        const int ph = g_in[slot].phase;
        const float ang = ph == 1 ? 0.0f : ph == 3 ? 6.2831853f : g_in[slot].ang < 0 ? 0.0f : g_in[slot].ang;
        const float want = D * ang / 6.2831853f;
        /* given up, or through */
        const char* out = NULL;
        {   /* (time, not calls: they come once a picture) */
            const double t = vi_time60f(), dt = t - g_in[slot].slow_at;
            g_in[slot].slow_at = t;
            g_in[slot].slow = sp >= STALL_SPEED ? 0.0f : dt > 0.0 && dt <= 6.0 ? g_in[slot].slow + (float)dt : g_in[slot].slow;
        }
        if (ph == 3 && s > EXIT) out = "through: handed back";
        else if (ph == 1 && (s < -RUNIN - 5.0f || fabsf(lat) > L->W / 2 + 1.0f)) out = "left the run-in: handed back";
        else if (ph == 2 && fabsf(rc - R) > OFF_ROAD) out = "off the loop's road: given up";
        else if (ph == 3 && (fabsf(h) > OFF_ROAD || s < -R)) out = "off the way out: given up";
        else if (fabsf(lat - want) > L->W / 2 + OFF_RAIL) out = "across a rail: given up";
        else if (g_in[slot].slow > STALL_T) out = "stopped: given up";
        else if (ph == 2 && g_in[slot].ang < -0.5f) out = "rolled back down: given up";
        if (out) {
            say(out, k, L, s, lat, h, g_in[slot].ang, sp);
            g_in[slot].k = 0;
            return false;
        }
        /* its controls: along the road's tangent, towards the road's middle */
        const float ca = cosf(ang), sa = sinf(ang);
        const float vt = (vx * L->fx + vz * L->fz) * ca + vy * sa;       /* speed along the road */
        const float vr = (vx * L->fz - vz * L->fx) * mir;                 /* speed across, to the way out's side */
        const float vt1 = vt > 8.0f ? vt : 8.0f;
        float across = -(lat - want) * LAT_GAIN;
        if (ph == 2) across += D / 6.2831853f * vt1 / R;                  /* the road itself moves across as it goes round */
        const float cap = LAT_CAP * vt1;
        across = across > cap ? cap : across < -cap ? -cap : across;
        float steer = (atan2f(across, vt1) - atan2f(vr, vt1)) * STEER_GAIN;
        steer = steer > 1.0f ? 1.0f : steer < -1.0f ? -1.0f : steer;
        if (!g_gas) c->fpr[1] = (double)(steer * mir);                    /* (SNC_BOTLOOP=gas, tests: the game's own steering) */
        if (g_log > 1 && !(now % 6u))
            fprintf(stderr, "botloop2: field %llu kart %08X phase %d along %.0f across %.1f (wanted %.1f) up %.0f round %.0f: speed along %.0f across %.1f, steer %.2f (the AI's %.2f, throttle %.1f, brake %.1f)%c",
                    (unsigned long long)now, k, ph, s, lat, want, h, ang * 57.29578f, vt, vr, steer * mir, c->fpr[1], c->fpr[2], c->fpr[3], 10);
        c->fpr[2] = 1.0;
        c->fpr[3] = 0.0;
        return false;                                                     /* the game's setter stores them */
    }
    return false;
}
