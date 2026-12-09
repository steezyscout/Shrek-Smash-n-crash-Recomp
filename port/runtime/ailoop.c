/* The AI racers through loop-the-loops of track packs (level editor plan, Phase 4: "Fix the AI", 2026-12-03).
   The game's AI steers by the plan view: once a kart on a loop is past vertical, its next racing-line node looks
   behind it and it cuts the throttle and brakes (logged throttle 0, brake 1.00 from about 60 degrees up), so it
   slows down and falls off. A loop's road holds a kart that keeps its speed (its spring rays are cast in its body
   frame, RE-E11), so here every AI racer inside a loop of the level being raced keeps the throttle full and the
   brake off: on the run-in it is steered at the way in's middle, on the loop itself it drives straight on (steer 0:
   the rails keep it on), on the way out the AI steers again.
   Hook 0x80092500 (a racer's controls: object r3, kart [r3+276] unless [r3+448] != 0; steer f1, throttle f2,
   brake f3, f4, buttons r4: every AI behaviour calls it, then the physics reads kart +0x5BC.. +0x5CC). Only the
   values are changed; the game's own setter stores them.
   loops.txt of a track pack (written by tools/trackbuild.py):
     level <name>                          the pack's level (R_...): its loops apply only while it is raced
     loop <x> <y> <z> <fx> <fz> <R> <W> <D>   (game space) the way in at (x, y, z) on the road, forward (fx, fz),
                                           radius R, road width W, the way out D to the right of the way in
   A loop's way out may also lie to the left of its way in (D < 0: mirrored).
   Any tipped kart (2026-12-09; user: "Is there a way to design an automatic fix ... with other game objects ... custom
   models ... could be used as a loop as well"): on any track pack's level, an AI racer whose kart is tipped more than
   TILT_HOLD from upright (its up vector's y, kart +0x74) - on a loop, a wall, any object or model shaped like one, no
   loops.txt needed - keeps the throttle full and the brake off (the plan view's next node looks behind it there);
   tipped past TILT_STRAIGHT (a loop's wall, upside down) it also drives straight on; stalled while still climbing it
   backs down. Pack levels: each pack's r_<name>.path.
   Facing the wrong way low on a loop (2026-12-09, user: "characters with slow turning stat often respawn even when
   they managed to clear the loop ... when they landed they were facing partly the wrong way"): low on a loop (under
   half its height) a kart riding it is fast and faces forward (+s: climbing the way in, coming down the way out; its
   forward row +0x80); one that is slow or faces back or across is not riding it but landed or fell back: the AI
   steers it (turns round), and stalled on the ground there it makes a three-point turn: TURN_BACK fields in reverse
   with the AI's steer turned over (so the kart turns the way the AI wants), then the AI again. The stalled-climb
   back-off is only for a kart facing forward. SNC_AILAND=0 turns this off (tests: the rules before it).
   SNC_AILOOP=0 turns it off (tests); SNC_AILOOPLOG=1 logs each racer's first frames in a loop; SNC_AIWATCH=x,z,r logs
   every AI racer's controls, place, facing and speed within r of (x, z) every 4th field (tests). */
#include "machine.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GAMEDB 0x803B2C80u
#define LEVEL_LIST 0x803EE048u
#define LEVEL_COUNT 0x803EE04Cu
#define KART_TYPE 0x80344510u
#define BACKUP 30.0f           /* a kart stalled on the climb backs down to this far before the way in, then goes again */
#define RUNUP 75.0f            /* the zone starts this far before the loop: the AI must not brake for it, and is lined up
                                  with its way in before the speed pad (30-60 before it: one hit at an angle at 70 could
                                  not turn in time and was thrown off the way in's side, 2026-12-03) */

#define TURN_BACK 45u          /* fields a kart stalled low on a loop reverses (a three-point turn) */
#define TILT_HOLD 0.7f       /* up.y under this (45 degrees): full throttle, no brake */
#define TILT_STRAIGHT 0.3f   /* up.y under this (73 degrees: a loop's wall, upside down): straight on too */

typedef struct { char level[40]; float x, y, z, fx, fz, R, W, D; } Loop;
static Loop* g_loop;
static int g_n, g_cap, g_on = -1, g_log, g_land = -1;
static struct { u32 k; u64 until; } g_turn[16];   /* karts in a three-point turn's reverse */
static char g_packlv[64][40];  /* the packs' levels (R_<name>): the tipped-kart rule applies on them */
static int g_npack;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

/* a pack folder's loops.txt (mods.c, for every pack) */
void ailoop_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    {   DIR* d = opendir(packdir);                       /* (its level: r_<name>.path -> R_<name>) */
        struct dirent* de;
        while (d && (de = readdir(d))) {
            const size_t L = strlen(de->d_name);
            if (L > 7 && L < 40 && (de->d_name[0] == 'r' || de->d_name[0] == 'R') && de->d_name[1] == '_' && !strcasecmp(de->d_name + L - 5, ".path") && g_npack < 64) {
                snprintf(g_packlv[g_npack], sizeof g_packlv[0], "R_%.*s", (int)(L - 7), de->d_name + 2);
                g_npack++;
                break;
            }
        }
        if (d) closedir(d);
    }
    snprintf(path, sizeof path, "%s/loops.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        Loop L;
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (sscanf(line, "loop %f %f %f %f %f %f %f %f", &L.x, &L.y, &L.z, &L.fx, &L.fz, &L.R, &L.W, &L.D) == 8 && level[0]) {
            memcpy(L.level, level, sizeof L.level);
            if (g_n == g_cap) { g_cap = g_cap ? g_cap * 2 : 8; g_loop = (Loop*)realloc(g_loop, sizeof *g_loop * (size_t)g_cap); }
            g_loop[g_n++] = L;
            n++;
        }
    }
    fclose(f);
    fprintf(stderr, "ailoop: %s: %d loop(s) on %s%c", packdir, n, level, 10);
}

/* the level being raced: the name of the level list's entry the game database selects (as quickrace.c reads
   them: the descriptor's first pointer to an R..._ / A..._ string) */
static const char* race_level(void) {
    static u32 seen_d;
    static char name[40];
    const u32 list = r32(LEVEL_LIST), cnt = r32(LEVEL_COUNT), idx = r32(GAMEDB + 0x14);
    if (!okp(list) || cnt > 256 || idx >= cnt) return "";
    const u32 d = r32(list + 4 * idx);
    if (d == seen_d) return name;
    seen_d = d; name[0] = 0;
    if (!okp(d)) return name;
    for (u32 o = 0; o < 0x100; o += 4) {
        u32 s = r32(d + o);
        if (!okp(s + 16)) continue;
        const char* p = (const char*)g_m.cpu->ram + (s - 0x80000000u);
        size_t k = 0;
        while (k < sizeof name - 1 && isprint((unsigned char)p[k])) k++;
        if (k >= 4 && k < sizeof name - 1 && p[k] == 0 && (p[0] == 'R' || p[0] == 'r') && memchr(p, '_', k)) {
            memcpy(name, p, k); name[k] = 0; break;
        }
    }
    return name;
}

const char* ailoop_race_level(void) { return race_level(); }   /* (aigate.c) */

bool ailoop_pack_level(void) {      /* (aigate.c) the level being raced is a track pack's (a custom track) */
    if (!g_npack) return false;
    const char* lv = race_level();
    for (int i = 0; i < g_npack; i++) if (!strcasecmp(lv, g_packlv[i])) return true;
    return false;
}

bool ailoop_hook(CPUState* c) {
    if (!g_n && !g_npack) return false;
    if (g_on < 0) { const char* e = getenv("SNC_AILOOP"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_AILOOPLOG") != NULL; }
    if (!g_on) return false;
    const u32 o = (u32)c->gpr[3];
    if (!okp(o + 448) || r32(o + 448) != 0) return false;
    const u32 k = r32(o + 276);
    if (!okp(k + 0x5CC) || r32(k + 4) != KART_TYPE) return false;
    const u32 car = r32(k + 0x2EC), e = okp(car + 0x2E0) ? r32(car + 0x2E0) : 0;
    if (okp(e + 0xAA8) && r32(e + 0xAA8) == 1) return false;          /* a human racer: as they drive */
    const float px = rfl(k + 0x1F0), py = rfl(k + 0x1F4), pz = rfl(k + 0x1F8);
    {   /* (tests) SNC_AIWATCH=x,z,r: an AI racer's controls within r of (x, z), every 4th field */
        static int w_on = -1; static float wx, wz, wr;
        if (w_on < 0) { const char* e = getenv("SNC_AIWATCH"); w_on = e && sscanf(e, "%f,%f,%f", &wx, &wz, &wr) == 3; }
        if (w_on && (px - wx) * (px - wx) + (pz - wz) * (pz - wz) < wr * wr && !(vi_fields() & 3))
            fprintf(stderr, "aiwatch: field %llu kart %08X at %.1f %.1f %.1f up.y %.2f fwd %.2f %.2f %.2f vel %.1f %.1f %.1f ground %u: steer %.2f thr %.2f brake %.2f%c",
                    (unsigned long long)vi_fields(), k, px, py, pz, rfl(k + 0x74), rfl(k + 0x80), rfl(k + 0x84), rfl(k + 0x88),
                    rfl(k + 0x210), rfl(k + 0x214), rfl(k + 0x218), r32(k + 0x570), c->fpr[1], c->fpr[2], c->fpr[3], 10);
    }
    const char* lv = NULL;
    for (int i = 0; i < g_n; i++) {
        const Loop* L = &g_loop[i];
        const float dx = px - L->x, dz = pz - L->z, h = py - L->y, mir = L->D < 0 ? -1.0f : 1.0f, D = L->D * mir;
        const float s = dx * L->fx + dz * L->fz, lat = (dx * L->fz - dz * L->fx) * mir;   /* along, to the right (mirrored: left) */
        if (s < -L->R - RUNUP || s > L->R + 8.0f || lat < -L->W / 2 - 10.0f || lat > D + L->W / 2 + 3.0f ||
            h < -3.0f || h > 2.0f * L->R + 4.0f)
            continue;
        if (!lv) lv = race_level();
        if (strcasecmp(lv, L->level)) continue;
        const float vx = rfl(k + 0x210), vz = rfl(k + 0x218), upy = rfl(k + 0x74);
        const float vf = vx * L->fx + vz * L->fz, vr = (vx * L->fz - vz * L->fx) * mir;
        const bool way_in = lat < D / 2 || s < -L->R - 6.0f;             /* (left of the divider, or before it starts) */
        const bool on_loop = upy < 0.97f || h > 4.0f || (way_in && s > 0.0f);
        const float fs = rfl(k + 0x80) * L->fx + rfl(k + 0x88) * L->fz;  /* facing along the loop's forward (plan view) */
        if (!on_loop && s < -BACKUP && vf < 0.5f * sqrtf(vx * vx + vz * vz)) continue;   /* not heading for it (another road) */
        const float sp = sqrtf(vx * vx + vz * vz + rfl(k + 0x214) * rfl(k + 0x214));
        const char* what;
        double steer = c->fpr[1], thr = 1.0, brake = 0.0;
        if (g_land < 0) { const char* e = getenv("SNC_AILAND"); g_land = !(e && !strcmp(e, "0")); }
        const bool riding = !g_land || h >= 0.5f * L->R || (sp > 12.0f && fs > 0.3f);   /* (low: fast, facing forward) */
        const u64 now = vi_fields();
        int ti = 0;
        while (ti < 16 && g_turn[ti].k && g_turn[ti].k != k) ti++;
        if (ti == 16) { memset(g_turn, 0, sizeof g_turn); ti = 0; }
        if (g_turn[ti].k == k && now < g_turn[ti].until) {
            steer = -c->fpr[1]; thr = 0.0; brake = 1.0;                  /* a three-point turn: reverse, steer turned over */
            what = "turn back";
        } else if (way_in && ((on_loop && h < L->R && sp < 10.0f && r32(k + 0x570) && fs > 0.3f) || (!on_loop && s > -BACKUP && s <= 0.0f && vf < -1.0f))) {
            steer = 0.0; thr = 0.0; brake = 1.0;                         /* stalled on the climb: back down the run-in */
            what = "back";                                               /* (else it sits there until the game respawns it) */
        } else if (on_loop && !riding && sp < 3.0f && r32(k + 0x570)) {  /* landed low and stalled: reverse a while */
            g_turn[ti].k = k; g_turn[ti].until = now + TURN_BACK;
            steer = -c->fpr[1]; thr = 0.0; brake = 1.0;
            what = "turn back";
        } else if (on_loop && !riding) { steer = c->fpr[1]; thr = c->fpr[2]; brake = c->fpr[3]; what = "land turn"; }   /* the AI turns round */
        else if (on_loop) { steer = 0.0; what = "round"; }               /* the rails keep it on the road */
        else if (way_in && s <= 0.0f && vf > 5.0f) {                     /* the run-in: aim at the way in's middle */
            float want = -lat * 0.08f;                                   /* the heading to take (radians, + right) */
            want = want > 0.5f ? 0.5f : want < -0.5f ? -0.5f : want;
            float st = (want - atan2f(vr, vf)) * 3.0f;
            steer = (st > 1.0f ? 1.0f : st < -1.0f ? -1.0f : st) * mir;
            what = "run-in";
        } else what = "out";                                             /* the way out: the AI steers on */
        if (g_log && (int)(fabsf(s) * 2) % 4 == 0)
            fprintf(stderr, "ailoop: kart %08X %s s %.1f lat %.1f h %.1f up.y %.2f: steer %.2f thr %.2f brake %.2f -> steer %.2f%c",
                    k, what, s, lat, h, upy, c->fpr[1], c->fpr[2], c->fpr[3], steer, 10);
        c->fpr[1] = steer;
        c->fpr[2] = thr;
        c->fpr[3] = brake;
        return false;                                                    /* the game's setter stores them */
    }
    {   /* any tipped kart on a pack's level (no loop of loops.txt round it) */
        const float upy = rfl(k + 0x74);
        if (!(upy < TILT_HOLD) || !g_npack) return false;
        if (!lv) lv = race_level();
        int pk = 0;
        for (int i = 0; i < g_npack && !pk; i++) pk = !strcasecmp(lv, g_packlv[i]);
        if (!pk) return false;
        const float vx = rfl(k + 0x210), vy = rfl(k + 0x214), vz = rfl(k + 0x218), sp = sqrtf(vx * vx + vy * vy + vz * vz);
        double steer = c->fpr[1], thr = 1.0, brake = 0.0;
        const char* what = "tilt";
        if (upy > 0.0f && sp < 6.0f && r32(k + 0x570)) { steer = 0.0; thr = 0.0; brake = 1.0; what = "tilt back"; }   /* stalled climbing */
        else if (upy < TILT_STRAIGHT) { steer = 0.0; what = "tilt round"; }
        if (g_log) {
            static u32 last_k; static int cnt;
            if (k != last_k) { last_k = k; cnt = 0; }
            if (cnt++ % 15 == 0)
                fprintf(stderr, "ailoop: kart %08X %s at %.1f %.1f %.1f up.y %.2f speed %.1f: steer %.2f thr %.2f brake %.2f -> %.2f %.2f %.2f%c",
                        k, what, px, py, pz, upy, sp, c->fpr[1], c->fpr[2], c->fpr[3], steer, thr, brake, 10);
        }
        c->fpr[1] = steer;
        c->fpr[2] = thr;
        c->fpr[3] = brake;
    }
    return false;
}
