/* Track packs' respawn: own respawn points, and which surfaces update a racer's respawn (level editor, 2026-12-08:
   "Setting to generate respawn points and then be able to manually adjust them", "Setting to decide if the ground,
   road or object updates respawn").
   How the game does it (RE 2026-12-08, asm auto_01): a racer entity keeps two racing-line records of 4 bytes
   {section, start node, current node, next section}: +0xC4 the current one (updated as it drives) and +0xC0 the
   respawn one. fn_8004DFB4, every frame: below y -50 or stuck (air timer > 5 and nearly still) -> respawn
   (fn_800465C4); else when every wheel the car has is on the ground (car fn_80092C50 / fn_80092C64) and the current
   node is not flagged no-respawn (node +0xE bit 15) it copies +0xC4 into +0xC0 (0x8004E124: memcpy 0x800AFD48,
   r3 = entity+0xC0, r4 = entity+0xC4, 4 bytes). The respawn fn_800465C4 asks the builder fn_800462B0 (r3 out, r4
   max 8, r5 the respawn record; returns the count) for candidates of 32 bytes: position x y z 1.0, direction
   x y z 0 (the node's s16 direction / 4096); candidate 0 is the newest (the record's node), then older ones. It
   tries each with lateral offsets 0, -6, +6 against the other racers, and puts the racer 5 above it. Battle mode
   (0x803B2C90 == 4) uses spawn points instead.
   Hooks:
     0x800462B0 (the builder's entry): on a pack's level with respawn points, the record's current node maps to one
       of them (the exporter's "map" lines); the candidates are that point, then the points before it.
     0x8004E12C (the copy's li r5, 4; r3 / r4 set): while a wheel that touches the ground is on a floor the pack
       lists ("floor": a surface kind the project says does not update respawn), r4 = r3, so the game copies the
       respawn record onto itself and it keeps the last one.
   respawn.txt of a track pack (tools/trackbuild.py respawn_file), game space:
     level <name>
     point <x> <y> <z> <dx> <dy> <dz>      a respawn point (on the surface; the racer appears 5 above it), in race order
     map <node> <point>                    the racing line's node -> the point a racer who last passed it respawns at
     floor <k> <x y z> * k                 a floor polygon that does not update respawn
   SNC_RESPAWN=0 off (tests); SNC_RESPAWNLOG=1 logs each respawn (and the game's own, to compare) and each blocked
   update now and then; 2 also the wheels' hit points now and then. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GAMEMODE 0x803B2C90u
#define CELL 8.0f
#define ON_FLOOR 0.6f                 /* a wheel's hit this close to a floor's plane is on it */

typedef struct { float x, y, z, dx, dy, dz; } Pt;
typedef struct { int k; float c[16][3]; float n[3]; int ax; } Floor;
typedef struct { int key, i; } CellRef;
typedef struct {
    char level[40];
    Pt* pt; int npt;
    short* map; int nmap;
    Floor* fl; int nfl;
    CellRef* cells; int ncells;       /* sorted by key */
} Pack;
static Pack* g_pk;
static int g_npk, g_on = -1, g_log;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }

static int cell_key(int cx, int cz) { return (cx & 0xFFFF) << 16 | (cz & 0xFFFF); }
static int cmp_ref(const void* a, const void* b) { const CellRef *p = a, *q = b; return p->key < q->key ? -1 : p->key > q->key ? 1 : p->i - q->i; }

static void floor_prep(Floor* f) {
    double nx = 0, ny = 0, nz = 0;
    for (int j = 0; j < f->k; j++) {
        const float *a = f->c[j], *b = f->c[(j + 1) % f->k];
        nx += ((double)a[1] - b[1]) * ((double)a[2] + b[2]); ny += ((double)a[2] - b[2]) * ((double)a[0] + b[0]); nz += ((double)a[0] - b[0]) * ((double)a[1] + b[1]);
    }
    const double l = sqrt(nx * nx + ny * ny + nz * nz);
    f->n[0] = l > 0 ? (float)(nx / l) : 0; f->n[1] = l > 0 ? (float)(ny / l) : 1; f->n[2] = l > 0 ? (float)(nz / l) : 0;
    const float ax = fabsf(f->n[0]), ay = fabsf(f->n[1]), az = fabsf(f->n[2]);
    f->ax = ay >= ax && ay >= az ? 1 : ax >= az ? 0 : 2;          /* drop this axis for the inside test */
}

/* a pack folder's respawn.txt (mods.c, for every pack) */
void respawn_load(const char* packdir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/respawn.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    Pack P; memset(&P, 0, sizeof P);
    int cpt = 0, cfl = 0;
    static char line[4096];
    while (fgets(line, sizeof line, f)) {
        Pt q; int a, b, k, used = 0;
        if (sscanf(line, "level %39s", P.level) == 1) continue;
        if (sscanf(line, "point %f %f %f %f %f %f", &q.x, &q.y, &q.z, &q.dx, &q.dy, &q.dz) == 6) {
            if (P.npt == cpt) { cpt = cpt ? cpt * 2 : 32; P.pt = (Pt*)realloc(P.pt, sizeof *P.pt * (size_t)cpt); }
            P.pt[P.npt++] = q;
        } else if (sscanf(line, "map %d %d", &a, &b) == 2 && a >= 0 && a < 65536) {
            if (a >= P.nmap) { P.map = (short*)realloc(P.map, sizeof *P.map * (size_t)(a + 1)); for (int i = P.nmap; i <= a; i++) P.map[i] = -1; P.nmap = a + 1; }
            P.map[a] = (short)b;
        } else if (sscanf(line, "floor %d%n", &k, &used) == 1 && k >= 3 && k <= 16) {
            Floor F; F.k = k;
            const char* c = line + used; char* e;
            bool ok = true;
            for (int j = 0; j < k && ok; j++) for (int d = 0; d < 3 && ok; d++) { F.c[j][d] = strtof(c, &e); ok = e != c; c = e; }
            if (!ok) continue;
            floor_prep(&F);
            if (P.nfl == cfl) { cfl = cfl ? cfl * 2 : 256; P.fl = (Floor*)realloc(P.fl, sizeof *P.fl * (size_t)cfl); }
            P.fl[P.nfl++] = F;
        }
    }
    fclose(f);
    if (!P.level[0]) { free(P.pt); free(P.map); free(P.fl); return; }
    int cc = 0;                                                       /* the floors' grid cells */
    for (int i = 0; i < P.nfl; i++) {
        const Floor* F = &P.fl[i];
        float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
        for (int j = 0; j < F->k; j++) { x0 = fminf(x0, F->c[j][0]); x1 = fmaxf(x1, F->c[j][0]); z0 = fminf(z0, F->c[j][2]); z1 = fmaxf(z1, F->c[j][2]); }
        const int cx0 = (int)floorf((x0 - 1) / CELL), cx1 = (int)floorf((x1 + 1) / CELL), cz0 = (int)floorf((z0 - 1) / CELL), cz1 = (int)floorf((z1 + 1) / CELL);
        if ((cx1 - cx0 + 1) * (cz1 - cz0 + 1) > 4096) continue;      /* (a huge one: left out) */
        for (int cx = cx0; cx <= cx1; cx++)
            for (int cz = cz0; cz <= cz1; cz++) {
                if (P.ncells == cc) { cc = cc ? cc * 2 : 1024; P.cells = (CellRef*)realloc(P.cells, sizeof *P.cells * (size_t)cc); }
                P.cells[P.ncells++] = (CellRef){cell_key(cx, cz), i};
            }
    }
    if (P.ncells) qsort(P.cells, (size_t)P.ncells, sizeof *P.cells, cmp_ref);
    g_pk = (Pack*)realloc(g_pk, sizeof *g_pk * (size_t)(g_npk + 1));
    g_pk[g_npk++] = P;
    fprintf(stderr, "respawn: %s: %d point(s), %d node(s) mapped, %d floor(s) that do not update respawn, on %s%c", packdir, P.npt, P.nmap, P.nfl, P.level, 10);
}

static const Pack* level_pack(void) {
    if (g_on < 0) { const char* e = getenv("SNC_RESPAWN"); g_on = !(e && !strcmp(e, "0")); { const char* l = getenv("SNC_RESPAWNLOG"); g_log = l ? (atoi(l) > 1 ? 2 : 1) : 0; } }
    if (!g_npk) return NULL;
    if (!g_on) return NULL;
    const char* ailoop_race_level(void);
    const char* lv = ailoop_race_level();
    for (int i = 0; i < g_npk; i++) if (!strcasecmp(lv, g_pk[i].level)) return &g_pk[i];
    return NULL;
}

static bool on_floor(const Pack* P, float x, float y, float z) {
    const int key = cell_key((int)floorf(x / CELL), (int)floorf(z / CELL));
    int lo = 0, hi = P->ncells;
    while (lo < hi) { const int m = (lo + hi) / 2; if (P->cells[m].key < key) lo = m + 1; else hi = m; }
    for (int r = lo; r < P->ncells && P->cells[r].key == key; r++) {
        const Floor* F = &P->fl[P->cells[r].i];
        const float p[3] = {x, y, z};
        const float d = F->n[0] * (x - F->c[0][0]) + F->n[1] * (y - F->c[0][1]) + F->n[2] * (z - F->c[0][2]);
        if (fabsf(d) > ON_FLOOR) continue;
        const int u = F->ax == 0 ? 1 : 0, v = F->ax == 2 ? 1 : 2;       /* the two axes kept */
        bool in = false;
        for (int j = 0, k = F->k - 1; j < F->k; k = j++) {
            const float *a = F->c[j], *b = F->c[k];
            if ((a[v] > p[v]) != (b[v] > p[v]) && p[u] < (b[u] - a[u]) * (p[v] - a[v]) / (b[v] - a[v]) + a[u]) in = !in;
        }
        if (in) return true;
    }
    return false;
}

static u32 g_seen;                    /* (logs: the record updates checked so far, as a clock) */
static void log_racer(u32 ent, char* b, size_t n) {   /* (logs) the racer's kart position */
    const u32 car = okp(ent + 0xABC) ? r32(ent + 0xABC) : 0, k = okp(car + 0x114) ? r32(car + 0x114) : 0;
    if (okp(k + 0x1F8)) snprintf(b, n, "at (%.1f, %.1f, %.1f) t %u", rfl(k + 0x1F0), rfl(k + 0x1F4), rfl(k + 0x1F8), g_seen);
    else snprintf(b, n, "t %u", g_seen);
}

/* 0x800462B0 (out r3, max r4, record r5): the pack's points for the record's node; false = the game's own */
bool respawn_build_hook(CPUState* c) {
    const Pack* P = level_pack();
    const u32 out = (u32)c->gpr[3], max = (u32)c->gpr[4], rec = (u32)c->gpr[5];
    char where[96] = "";
    if (g_log && okp(rec)) log_racer(rec - 0xC0, where, sizeof where);
    if (g_log && okp(rec) && (!P || !P->npt))                           /* (the game's own: logged to compare) */
        fprintf(stderr, "respawn: racer %08X node %d: the game's own (%s)%c", rec - 0xC0, (int)(r32(rec) >> 8 & 0xFF), where, 10);
    if (!P || !P->npt || r32(GAMEMODE) == 4) return false;
    if (!okp(rec) || !okp(out) || max == 0 || max > 16) return false;
    const int node = (int)(r32(rec) >> 8 & 0xFF);                     /* byte 2: the current node */
    if (node >= P->nmap || P->map[node] < 0 || P->map[node] >= P->npt) return false;
    const int i0 = P->map[node];
    const int n = (int)max < P->npt ? (int)max : P->npt;
    for (int k = 0; k < n; k++) {
        const Pt* q = &P->pt[((i0 - k) % P->npt + P->npt) % P->npt];
        const u32 o = out + 32u * (u32)k;
        if (!okp(o + 28)) return false;
        wfl(o, q->x); wfl(o + 4, q->y); wfl(o + 8, q->z); wfl(o + 12, 1.0f);
        wfl(o + 16, q->dx); wfl(o + 20, q->dy); wfl(o + 24, q->dz); wfl(o + 28, 0.0f);
    }
    if (g_log) fprintf(stderr, "respawn: racer %08X node %d -> point %d (%.1f, %.1f, %.1f), %d candidate(s) (%s)%c", rec - 0xC0, node, i0, P->pt[i0].x, P->pt[i0].y, P->pt[i0].z, n, where, 10);
    c->gpr[3] = (u32)n;
    c->pc = c->lr;
    return true;
}

/* 0x8004E12C (r3 entity+0xC0, r4 entity+0xC4, r28 entity+0x70, r30 the car): a wheel on a floor that does not
   update respawn -> the respawn record is copied onto itself */
bool respawn_copy_hook(CPUState* c) {
    const Pack* P = level_pack();
    const u32 seen = ++g_seen;
    if (g_log && seen % 600 == 1) fprintf(stderr, "respawn: record updates seen %u%s%c", seen, P && P->nfl ? "" : " (no floors to check)", 10);
    if (!P || !P->nfl) return false;
    const u32 car = (u32)c->gpr[30];
    if (!okp(car + 0x114)) return false;
    const u32 k = r32(car + 0x114);
    if (!okp(k + 0x340 + 4 * 0x60)) return false;
    for (int w = 0; w < 4; w++) {
        const u32 ray = k + 0x340 + (u32)w * 0x60;
        if (g_log > 1 && seen % 300 == 1)
            fprintf(stderr, "respawn: racer %08X kart %08X at (%.1f, %.1f, %.1f) wheel %d: frac %.2f hit (%.1f, %.1f, %.1f) on a listed floor %d%c", (u32)c->gpr[28] - 0x70, k,
                    rfl(k + 0x1F0), rfl(k + 0x1F4), rfl(k + 0x1F8), w, rfl(ray + 0x48), rfl(ray + 0x18), rfl(ray + 0x1C), rfl(ray + 0x20), (int)on_floor(P, rfl(ray + 0x18), rfl(ray + 0x1C), rfl(ray + 0x20)), 10);
        if (!(rfl(ray + 0x48) >= 0.0f)) continue;                      /* (no hit) */
        const float x = rfl(ray + 0x18), y = rfl(ray + 0x1C), z = rfl(ray + 0x20);
        if (on_floor(P, x, y, z)) {
            static u32 said;
            if (g_log && said++ % 60 == 0) fprintf(stderr, "respawn: racer %08X on a floor that does not update respawn at (%.1f, %.1f, %.1f)%c", (u32)c->gpr[28] - 0x70, x, y, z, 10);
            c->gpr[4] = c->gpr[3];
            return false;
        }
    }
    return false;
}
