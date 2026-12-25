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
   update now and then; 2 also the wheels' hit points now and then.

   A free spot (2026-12-08, the user's test race froze: Humpty fell into a pit and was respawned onto the player's kart
   at a hairpin, the player's kart went NaN, and the game hung). fn_800465C4 tries candidate 0 at side offsets 0, -6,
   +6 (table 0x802C4C24) against the racers' boxes, and when all three are taken it still puts the racer there, 5 above
   (the other candidates are never used). So on a pack's level the builder now picks the spot itself: the record's
   point, then 6 to either side, then the points before it, the first with no other racer's kart within FREE_R
   sideways (and FREE_H up or down); none free -> the one farthest from the karts. A node with no "map" line takes
   the point nearest to it (it used to fall back to the game's own builder).
   NaN guard (all levels): the racing-line lookup fn_8018B440 (a racer's +0xC4 record from its position, every frame
   from fn_8004A494) loops for ever on a position that is not a number (fn_8018A960 finds no section, -1, and
   0x8018B4E4 then searches for node -1 past the links). The hook at its entry returns at once for such a position,
   and for the racer's own update (lr 0x8004A4F0) stills its kart (finite place, no speed or spin) and calls the
   game's respawn fn_800465C4 for it. (Writing a kart's position below the fall height does not make the game respawn
   it: the body keeps its place elsewhere too.) SNC_NANGUARD=0 off (tests).
   Tests: SNC_RESPAWNTEST=nan,<frame> makes the player's kart NaN at that race frame; onto,<frame> puts the player's
   kart on the respawn spot of the next racer and respawns that racer, so it comes back there (SNC_RESPAWNFREE=0: the
   old placement, to compare). */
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

#define FREE_R 8.0f                   /* another racer's kart this close sideways takes a respawn spot ... */
#define FREE_H 12.0f                  /* ... when it is also this close up or down */
static bool fin3(u32 a) { return isfinite(rfl(a)) && isfinite(rfl(a + 4)) && isfinite(rfl(a + 8)); }

/* the racers' karts (as behaviours.c): [0x802B8980] +0xE8, 0x980 each, type word 0x80344510; kart +0x2EC car,
   car +0x2E0 entity */
static int racers(u32* kart, u32* ent, int max) {
    const u32 base = okp(0x802B8980u) ? r32(0x802B8980u) : 0, k0 = okp(base + 0xE8) ? r32(base + 0xE8) : 0;
    int n = 0;
    for (u32 i = 0; okp(k0) && i < 8 && n < max; i++) {
        const u32 k = k0 + 0x980 * i;
        if (!okp(k + 0x2EC) || r32(k + 4) != 0x80344510u) break;
        const u32 car = r32(k + 0x2EC), e = okp(car + 0x2E0) ? r32(car + 0x2E0) : 0;
        if (!okp(e + 0xAA8)) continue;
        kart[n] = k; ent[n] = e; n++;
    }
    return n;
}

/* how far sideways the nearest other kart is from a spot (only karts within FREE_H up or down count) */
static float spot_room(float x, float y, float z, u32 self) {
    u32 k[8], e[8];
    const int n = racers(k, e, 8);
    float best = 1e9f;
    for (int i = 0; i < n; i++) {
        if (e[i] == self || !fin3(k[i] + 0x1F0)) continue;
        const float dx = rfl(k[i] + 0x1F0) - x, dy = rfl(k[i] + 0x1F4) - y, dz = rfl(k[i] + 0x1F8) - z;
        if (fabsf(dy) > FREE_H) continue;
        const float d = sqrtf(dx * dx + dz * dz);
        if (d < best) best = d;
    }
    return best;
}

/* the point nearest to a racing-line node (a node with no "map" line); -1 when the path cannot be read */
static int nearest_point(const Pack* P, int node) {
    const u32 path = okp(0x8032819Cu) ? r32(0x8032819Cu) : 0;
    if (!okp(path + 0xC) || node >= (int)r32(path + 4)) return -1;
    const u32 nd = r32(path + 0xC) + 16u * (u32)node;
    if (!okp(nd + 4)) return -1;
    const u32 xy = r32(nd), zn = r32(nd + 4);
    const float x = (float)(short)(xy >> 16), y = (float)(short)(xy & 0xFFFF), z = (float)(short)(zn >> 16);
    int bi = -1; float bd = 1e30f;
    for (int i = 0; i < P->npt; i++) {
        const float dx = P->pt[i].x - x, dy = P->pt[i].y - y, dz = P->pt[i].z - z, d = dx * dx + dy * dy + dz * dz;
        if (d < bd) { bd = d; bi = i; }
    }
    return bi;
}

static int g_test = -2, g_test_frame;  /* (tests: SNC_RESPAWNTEST) 0 nan, 1 onto */
static int g_free = -1;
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
    if (g_log > 1) {                                                    /* (logs) who asked: LR + the stack's return addresses */
        char ch[200]; int o = snprintf(ch, sizeof ch, "respawn:   called from %08X", c->lr);
        u32 sp = (u32)c->gpr[1];
        for (int d = 0; d < 8 && okp(sp) && o < (int)sizeof ch - 12; d++) { const u32 nx = r32(sp); if (!okp(nx + 4) || nx <= sp) break; o += snprintf(ch + o, sizeof ch - (size_t)o, " < %08X", r32(nx + 4)); sp = nx; }
        fprintf(stderr, "%s%c", ch, 10);
        const u32 in = (u32)c->gpr[30];                                  /* (8000CF08's caller still has its input object in r30) */
        if (c->lr == 0x800465F8u && okp(in + 0x40)) {
            fprintf(stderr, "respawn:   input %08X (racer +B28 %08X):", in, okp(rec - 0xC0 + 0xB28) ? r32(rec - 0xC0 + 0xB28) : 0);
            for (u32 o = 0; o < 0x40; o += 4) fprintf(stderr, " %08X", r32(in + o));
            fprintf(stderr, "%c", 10);
        }
    }
    if (!P || !P->npt || r32(GAMEMODE) == 4) return false;
    if (!okp(rec) || !okp(out) || max == 0 || max > 16) return false;
    const int node = (int)(r32(rec) >> 8 & 0xFF);                     /* byte 2: the current node */
    const bool mapped = node < P->nmap && P->map[node] >= 0 && P->map[node] < P->npt;
    const int i0 = mapped ? P->map[node] : nearest_point(P, node);
    if (i0 < 0) return false;
    const int n = (int)max < P->npt ? (int)max : P->npt;
    /* the spot: the point, 6 to either side (as the game tries), then the points before it - the first clear of the
       other karts, else the roomiest */
    if (g_free < 0) { const char* e = getenv("SNC_RESPAWNFREE"); g_free = !(e && !strcmp(e, "0")); }
    const u32 self = rec - 0xC0;
    int ic = i0; float side = 0, room = 1e9f;
    if (g_free) {
        static const float SIDES[3] = {0.f, -6.f, 6.f};
        float best = -1;
        for (int k = 0; k < n; k++) {
            const int i = ((i0 - k) % P->npt + P->npt) % P->npt;
            const Pt* q = &P->pt[i];
            bool done = false;
            for (int s = 0; s < 3; s++) {
                const float x = q->x - q->dz * SIDES[s], z = q->z + q->dx * SIDES[s];
                const float r = spot_room(x, q->y + 5.f, z, self);
                if (r > best) { best = r; ic = i; side = SIDES[s]; room = r; }
                if (r >= FREE_R) { done = true; break; }
            }
            if (done) break;
        }
    }
    for (int k = 0; k < n; k++) {
        const Pt* q = &P->pt[((ic - k) % P->npt + P->npt) % P->npt];
        const u32 o = out + 32u * (u32)k;
        if (!okp(o + 28)) return false;
        const float sd = k ? 0.f : side;
        wfl(o, q->x - q->dz * sd); wfl(o + 4, q->y); wfl(o + 8, q->z + q->dx * sd); wfl(o + 12, 1.0f);
        wfl(o + 16, q->dx); wfl(o + 20, q->dy); wfl(o + 24, q->dz); wfl(o + 28, 0.0f);
    }
    if (g_log) fprintf(stderr, "respawn: racer %08X node %d%s -> point %d, used point %d side %+.0f (%.1f, %.1f, %.1f; nearest kart %.1f away), %d candidate(s) (%s)%c",
                       rec - 0xC0, node, mapped ? "" : " (no map line: the nearest point)", i0, ic, side, P->pt[ic].x - P->pt[ic].dz * side, P->pt[ic].y,
                       P->pt[ic].z + P->pt[ic].dx * side, room > 1e8f ? -1.f : room, n, where, 10);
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

/* 0x8018B440 (r3 the path, r4 the position, r5 the record out, r6 skip flagged links): the NaN guard (see the top) */
static void still_kart(u32 ent) {
    const u32 car = okp(ent + 0xABC) ? r32(ent + 0xABC) : 0, k = okp(car + 0x114) ? r32(car + 0x114) : 0;
    if (!okp(k + 0x230)) return;
    static const float ROWS[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    bool rows_ok = true;
    for (int i = 0; i < 12; i++) rows_ok = rows_ok && isfinite(rfl(k + 0x60 + 4u * (u32)i));
    if (!rows_ok) for (int i = 0; i < 12; i++) wfl(k + 0x60 + 4u * (u32)i, ROWS[i]);
    wfl(k + 0x90, 0); wfl(k + 0x94, -1000.f); wfl(k + 0x98, 0); wfl(k + 0x9C, 1.f);
    wfl(k + 0x1F0, 0); wfl(k + 0x1F4, -1000.f); wfl(k + 0x1F8, 0);
    for (u32 o = 0x210; o < 0x230; o += 4) wfl(k + o, 0);             /* velocity, angular momentum */
}

static void call_respawn(CPUState* c, u32 ent) {                     /* fn_800465C4(entity), the registers kept */
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = ent;
    m_call_guest(c, 0x800465C4u);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}

bool respawn_locate_hook(CPUState* c) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_NANGUARD"); on = !(e && !strcmp(e, "0")); }
    const u32 pos = (u32)c->gpr[4];
    const bool own = c->lr == 0x8004A4F0u && okp((u32)c->gpr[5]);
    const u32 ent = own ? (u32)c->gpr[5] - 0xC4 : 0;
    if (g_test == -2) {
        const char* e = getenv("SNC_RESPAWNTEST");
        g_test = -1;
        if (e && sscanf(e + (e[0] == 'n' ? 4 : 5), "%d", &g_test_frame) == 1) g_test = e[0] == 'n' ? 0 : 1;
    }
    if (g_test >= 0 && own && okp(ent + 0xAA8) && r32(ent + 0xAA8) == 1 && --g_test_frame == 0) {
        const u32 car = r32(ent + 0xABC), k = okp(car + 0x114) ? r32(car + 0x114) : 0;
        if (g_test == 0 && okp(k + 0x21C)) {                           /* nan: the player's kart's velocity */
            const u32 qnan = 0x7FC00000u;
            for (u32 o = 0x210; o < 0x21C; o += 4) w32(k + o, qnan);
            fprintf(stderr, "respawn test: the player's kart %08X made NaN%c", k, 10);
        }
        if (g_test == 1 && okp(k + 0x21C)) {                           /* onto: the next racer respawns on the player */
            u32 ks[8], es[8];
            const int n = racers(ks, es, 8);
            const Pack* P = level_pack();
            for (int i = 0; i < n && P && P->npt; i++) {
                if (es[i] == ent) continue;
                const int node = (int)(r32(es[i] + 0xC0) >> 8 & 0xFF);
                const int pi = node < P->nmap && P->map[node] >= 0 ? P->map[node] : nearest_point(P, node);
                if (pi < 0) continue;
                const Pt* q = &P->pt[pi];
                wfl(k + 0x90, q->x); wfl(k + 0x94, q->y + 0.6f); wfl(k + 0x98, q->z);
                wfl(k + 0x1F0, q->x); wfl(k + 0x1F4, q->y + 2.8f); wfl(k + 0x1F8, q->z);
                for (u32 o = 0x210; o < 0x230; o += 4) wfl(k + o, 0);
                fprintf(stderr, "respawn test: the player's kart put on point %d (%.1f, %.1f, %.1f); racer %08X (node %d) respawned%c", pi, q->x, q->y, q->z, es[i], node, 10);
                call_respawn(c, es[i]);
                fprintf(stderr, "respawn test: racer %08X now at (%.1f, %.1f, %.1f)%c", es[i], rfl(ks[i] + 0x1F0), rfl(ks[i] + 0x1F4), rfl(ks[i] + 0x1F8), 10);
                break;
            }
        }
    }
    if (!on || !okp(pos + 8) || fin3(pos)) return false;
    static u32 said;
    if (said++ < 20) fprintf(stderr, "respawn: a racer's position is not a number (racer %08X, caller %08X): %s%c", ent, c->lr,
                             own ? "its kart is stilled and respawned" : "the racing-line lookup skipped", 10);
    if (own) {
        still_kart(ent);
        call_respawn(c, ent);
        const u32 car = r32(ent + 0xABC), k = okp(car + 0x114) ? r32(car + 0x114) : 0;
        if (okp(k + 0x21C) && said <= 20)
            fprintf(stderr, "respawn: racer %08X back at (%.1f, %.1f, %.1f), speed (%.1f, %.1f, %.1f)%c", ent, rfl(k + 0x1F0), rfl(k + 0x1F4), rfl(k + 0x1F8), rfl(k + 0x210), rfl(k + 0x214), rfl(k + 0x218), 10);
    }
    c->pc = c->lr;
    return true;
}
