/* Track packs' Custom surfaces (level editor, 2026-12-08, user: "add a "Custom" as a surface option where you can change
   the speed from 0% to 200%? Friction also from 0% to 100%").
   How the game does it (RE 2026-12-08, asm auto_01): the material table (common/globals/matattr.txt) is at 0x803B24F0,
   0x30 bytes an entry: name[32], friction +0x20, restitution +0x24, resistance +0x28. fn_8009A570 hands materials
   0-37 to the physics engine once (fn_801C4FC4 makes a physics material: friction +0, restitution +4, the index +0x10).
   fn_80085F08 (r3 the kart, r4 the physics material under it, r5 nonzero when it has one, f1 the time step) is the
   kart's drag every frame: f9 = its top speed (+0x5AC when set, else its handling's +0x90 times a constant); over it a
   strong drag (handling +0xBC), else a small one or none; then the material's resistance (read live from the table,
   0x80086000) if larger; the velocity (+0x210) loses that times the step. So resistance can only slow a kart.
   A track pack's surfaces.txt (tools/trackbuild.py surfaces_file) gives material slots no stock race level uses their
   own values on that level:
     level <name>
     custom <material> <friction> <resistance> <speed scale>
   The engine fn_800855A4 (r31 the kart) takes its top speed (f30: the handling's, or +0x5AC) and acceleration (f28)
   times the kart's multiplier +0x5B4 (0x800856E4 / E8), so a higher drag limit alone does not make karts faster
   (measured: 150 % ran as 100 %).
   Hook 0x80085F78 (in fn_80085F08, f9 set, before the top speed test): on the pack's level, a kart on one of its
   slots: the table's friction and resistance of that slot set (read live below), the physics material's friction set,
   and f9 (the top speed) times the speed scale (over 100 %: no drag until that speed); the kart's scale is kept.
   Hook 0x800856E4 (the engine, f0 = +0x5B4 loaded): f0 times the kept scale of that kart (its top speed and its
   acceleration).
   SNC_SURFACES=0 off (tests); SNC_SURFLOG=1 logs a kart on a custom surface now and then. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MATTAB 0x803B24F0u
#define NSLOT 16

typedef struct { int mat; float fric, res, scale; } Slot;
typedef struct { char level[40]; Slot s[NSLOT]; int n; } Pack;
static Pack* g_pk;
static int g_npk, g_on = -1, g_log;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

/* a pack folder's surfaces.txt (mods.c, for every pack) */
void surfaces_load(const char* packdir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/surfaces.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    Pack P; memset(&P, 0, sizeof P);
    char line[512];
    while (fgets(line, sizeof line, f)) {
        Slot s;
        if (sscanf(line, "level %39s", P.level) == 1) continue;
        if (sscanf(line, "custom %d %f %f %f", &s.mat, &s.fric, &s.res, &s.scale) == 4 && s.mat > 0 && s.mat < 38 && P.n < NSLOT) {
            if (!(s.fric >= 0 && s.fric < 10)) s.fric = 1.5f;
            if (!(s.res >= 0 && s.res < 100)) s.res = 0;
            if (!(s.scale >= 1 && s.scale <= 2.5f)) s.scale = 1;
            P.s[P.n++] = s;
        }
    }
    fclose(f);
    if (!P.level[0] || !P.n) return;
    g_pk = (Pack*)realloc(g_pk, sizeof *g_pk * (size_t)(g_npk + 1));
    g_pk[g_npk++] = P;
    fprintf(stderr, "surfaces: %s: %d custom surface(s) on %s%c", packdir, P.n, P.level, 10);
}

static const Pack* level_pack(void) {
    if (!g_npk) return NULL;
    if (g_on < 0) { const char* e = getenv("SNC_SURFACES"); g_on = !(e && !strcmp(e, "0")); g_log = getenv("SNC_SURFLOG") != NULL; }
    if (!g_on) return NULL;
    const char* ailoop_race_level(void);
    const char* lv = ailoop_race_level();
    for (int i = 0; i < g_npk; i++) if (!strcasecmp(lv, g_pk[i].level)) return &g_pk[i];
    return NULL;
}

static struct { u32 kart; float scale; } g_ks[16];     /* each kart's speed scale (its last ground contact) */
static void kart_scale(u32 k, float s) {
    int f = -1;
    for (int i = 0; i < 16; i++) { if (g_ks[i].kart == k) { g_ks[i].scale = s; return; } if (f < 0 && !g_ks[i].kart) f = i; }
    if (s == 1.0f) return;
    if (f < 0) { memset(g_ks, 0, sizeof g_ks); f = 0; }   /* (full: karts of an older race) */
    g_ks[f].kart = k; g_ks[f].scale = s;
}

bool surfaces_engine_hook(CPUState* c) {
    if (!g_npk) return false;
    const u32 k = (u32)c->gpr[31];
    for (int i = 0; i < 16; i++)
        if (g_ks[i].kart == k) { if (g_ks[i].scale != 1.0f && level_pack()) c->fpr[0] = c->fpr[0] * g_ks[i].scale; break; }
    return false;
}

bool surfaces_drag_hook(CPUState* c) {
    if (!g_npk || (u32)c->gpr[5] == 0) return false;
    const u32 k = (u32)c->gpr[3], m = (u32)c->gpr[4];
    if (!okp(m + 0x10) || !okp(k + 0x218)) return false;
    const int id = (int)r32(m + 0x10);
    const Pack* P = level_pack();
    if (!P) return false;
    float sc = 1.0f;
    for (int i = 0; i < P->n; i++) {
        const Slot* s = &P->s[i];
        if (s->mat != id) continue;
        const u32 e = MATTAB + 0x30u * (u32)id;
        if (rfl(e + 0x28) != s->res) wfl(e + 0x28, s->res);
        if (rfl(e + 0x20) != s->fric) wfl(e + 0x20, s->fric);
        if (rfl(m) != s->fric) wfl(m, s->fric);
        const double top = c->fpr[9];
        if (s->scale > 1) c->fpr[9] = top * s->scale;
        sc = s->scale;
        if (g_log) {
            static u32 n;
            if (n++ % 120 == 0) {
                const float vx = rfl(k + 0x210), vy = rfl(k + 0x214), vz = rfl(k + 0x218);
                fprintf(stderr, "surfaces: kart %08X on material %d: speed %.2f, top %.2f -> %.2f, resistance %.3f, friction %.2f%c",
                        k, id, sqrtf(vx * vx + vy * vy + vz * vz), top, c->fpr[9], s->res, s->fric, 10);
            }
        }
        break;
    }
    kart_scale(k, sc);
    return false;
}
