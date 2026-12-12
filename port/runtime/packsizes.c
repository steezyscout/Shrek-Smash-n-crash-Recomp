/* Track packs' creatures and sizes (level editor, 2026-12-04).
   - Trolls walk: the game's own patroller defaults (common/globals/template.txt, EntityStaticPatrollerDefaults' first
     child: FallenHero) give the troll m_szAnimWalk = "idle" (its model has no walk clip; its "run" clip is its
     stride), so on patrol it slides along its path. On a pack's level that asks for it ("trollwalk"), that record's
     walk anim (+0x54, a pointer to the name) points to its run anim's name (+0x5C) while the level is chosen and
     loaded; back to "idle" on any other level. The record: the EntityStaticPatroller (fields +0x50 graphics model,
     +0x54 walk, +0x58 charge, +0x5C run) whose +0x50 points to "models|CreatureTroll.trm"; the patroller's setup
     0x800400A0 copies the names (r3 the patroller, +0x104 its defaults) when the level's creatures are made.
     Checked from the main loop's top (net.c's hook 0x800B4F40) every frame.
   - Sizes: the game draws item barrels, potions and creatures at their stock size whatever their entity Transform
     says (measured 2026-12-04: a 3x item barrel looked 1x). A pack's "size x y z s" lines (the game's space: the
     project's, the .ent's X negated back) name a model's spot at the level's start; the first model root synced there (natframe.c's native
     LTM walk, 0x800EC98C: the root's LTM = its modelling matrix) is that object's, and from then on its LTM's
     axes are scaled by s whenever it is synced (its children, the model's parts, follow). Creatures walk off their
     spot: the root found at the start is kept. Skinned models (creatures, 2026-12-04: "Entities like the trolls are
     not scaled bigger in game"): the game makes their bone palette relative to the frame's LTM, so a scaled LTM
     scaled the palette by 1 / s and the body stayed stock size; skin.c calls packsizes_skin, which scales the bones
     back by s for an atomic standing on a sized root (its LTM there, rows s long). Since 2026-12-10 (the giant
     frog's eyes and tongue box stayed stock size) their bones are scaled where the game makes them (packsizes_bones,
     hook 0x80149AA4): its palette then needs no scaling, and what hangs on a bone (eyes, a troll's weapon, the
     frog's tongue spin-out box, whose axes then carry s) follows; SNC_PACKBONES=0 = the old way below.
     Their parts on roots of their own (2026-12-05: "Scaled up troll's eyeballs and weapon doesn't scale with the
     model"): the game sets the troll's eyes and weapon each frame as roots of their own from its stock-size bones
     (measured: 6 roots beside the troll's at the start, 0xAC apart just below it). Such a root, within 16 frames' room
     of the sized root in memory and beside it (8 across, -2 .. 12 up) in its first 240 syncs, is the object's part:
     its LTM's axes times s and its spot moved out from the object's root by s (as the skinned body grows about it).
     (Only when its bones are not scaled: the troll's parts land on the same spots both ways, measured 2026-12-10.)
   sizes.txt of a track pack (tools/trackbuild.py sizes_file):
     level <name>
     trollwalk
     size <x> <y> <z> <s>
   SNC_PACKSIZES=0 off; SNC_PACKSIZELOG=1 logs. */
#include "machine.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXPARTS 12
#define FRAME_BYTES 0xACu           /* an RwFrame */
typedef struct { char level[40]; float x, y, z, s; u32 root; float lx, ly, lz; u32 part[MAXPARTS]; int nparts, age; float row; u32 hier; int hs; float wlen; } Size;   /* hier: its bone hierarchy; hs: its bones scaled here (packsizes_hier) */   /* row: its root's axis length once scaled */
typedef struct { char level[40]; } Walk;
static Size* g_size;
static int g_ns, g_cs;
static Walk g_walk[64];
static int g_nw;
static int g_on = -1, g_log;
static u32 g_troll;                 /* the troll's defaults record (0: not found yet) */
static u32 g_idle, g_run;           /* its own walk / run name pointers */
static u64 g_next_scan;

static u32 r32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }
static bool okp(u32 a) { return a >= 0x80000000u && a + 4 <= SNC_GRAM_END; }
static bool str_at(u32 a, const char* s) {
    const size_t n = strlen(s) + 1;
    return okp(a) && a + n <= SNC_GRAM_END && !memcmp(g_m.cpu->ram + (a - 0x80000000u), s, n);
}
const char* ailoop_race_level(void);   /* ailoop.c: the level being raced (chosen) */

static bool on(void) {
    if (g_on < 0) { const char* e = getenv("SNC_PACKSIZES"); g_on = !(e && !strcmp(e, "0")); { const char* l = getenv("SNC_PACKSIZELOG"); g_log = l ? atoi(l) : 0; } }
    return g_on;
}

/* a pack folder's sizes.txt (mods.c, for every pack) */
void packsizes_load(const char* packdir) {
    char path[1100], line[256], level[40] = "";
    snprintf(path, sizeof path, "%s/sizes.txt", packdir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    int n = 0, w = 0;
    while (fgets(line, sizeof line, f)) {
        Size S = {0};
        if (sscanf(line, "level %39s", level) == 1) continue;
        if (!strncmp(line, "trollwalk", 9) && level[0] && g_nw < 64) { memcpy(g_walk[g_nw++].level, level, 40); w++; continue; }
        if (sscanf(line, "size %f %f %f %f", &S.x, &S.y, &S.z, &S.s) == 4 && level[0] && S.s > 0.05f) {
            memcpy(S.level, level, sizeof S.level);
            if (g_ns == g_cs) { g_cs = g_cs ? g_cs * 2 : 16; g_size = (Size*)realloc(g_size, sizeof *g_size * (size_t)g_cs); }
            g_size[g_ns++] = S;
            n++;
        }
    }
    fclose(f);
    fprintf(stderr, "packsizes: %s: %d size(s)%s on %s%c", packdir, n, w ? ", trolls walk" : "", level, 10);
}

/* the troll's defaults record: an EntityStaticPatroller whose +0x50 points to "models|CreatureTroll.trm" and whose
   walk / run names are "idle" / "run" (or already swapped by us) */
static u32 find_troll(void) {
    const u8* ram = g_m.cpu->ram;
    const u32 n = SNC_GRAM_END - 0x80000000u;
    static const char want[] = "models|CreatureTroll.trm";
    u32 strs[16]; int ns = 0;
    for (const u8* p = ram; ns < 16 && (p = (const u8*)memchr(p, 'm', (size_t)(ram + n - p))) != NULL; p++)
        if ((size_t)(ram + n - p) > sizeof want && !memcmp(p, want, sizeof want)) strs[ns++] = 0x80000000u + (u32)(p - ram);
    if (!ns) return 0;
    for (u32 o = 0x50; o + 0x10 < n; o += 4) {
        const u32 v = (u32)ram[o] << 24 | (u32)ram[o + 1] << 16 | (u32)ram[o + 2] << 8 | ram[o + 3];
        if (v < 0x80000000u) continue;
        for (int k = 0; k < ns; k++)
            if (v == strs[k]) {
                const u32 rec = 0x80000000u + o - 0x50, wk = r32(rec + 0x54), rn = r32(rec + 0x5C);
                if (str_at(rn, "run") && (str_at(wk, "idle") || wk == rn)) return rec;
            }
    }
    return 0;
}

/* every frame (net.c's main-loop hook): the troll's walk for the chosen level */
void packsizes_tick(void) {
    if ((!g_nw && !g_ns) || !on()) return;
    const char* lv = ailoop_race_level();
    static char last[40];
    if (strncmp(last, lv ? lv : "", sizeof last - 1)) {  /* (another level chosen: its models are made again) */
        snprintf(last, sizeof last, "%s", lv ? lv : "");
        for (int i = 0; i < g_ns; i++) { g_size[i].root = 0; g_size[i].nparts = 0; g_size[i].age = 0; g_size[i].hier = 0; g_size[i].hs = 0; }
    }
    if (g_log >= 4) {                                   /* (diagnostic: eyes and the frogs' tongue boxes) */
        static u32 tk; tk++;
        for (int i = 0; i < g_ns; i++) {
            Size* S = &g_size[i];
            if (!S->root || !okp(S->hier)) continue;
            const u32 nn = r32(S->hier + 4), M = r32(S->hier + 8);
            if (!okp(M) || nn > 256) continue;
            const float a = rfl(M), b = rfl(M + 4), c = rfl(M + 8), len = sqrtf(a * a + b * b + c * c);
            if (g_log >= 4 && !(tk % 120)) {
                fprintf(stderr, "packsizes: tick x%g bone0 axes %.3f at %.2f %.2f %.2f; root at %.2f %.2f %.2f", S->s, len, rfl(M + 48), rfl(M + 52), rfl(M + 56), S->lx, S->ly, S->lz);
                for (int e = 1; e <= (S->s > 3 ? 6 : 2); e++) { const u32 r = S->root - 0xAC * e; fprintf(stderr, "; eye? %+.2f %+.2f %+.2f", rfl(r + 128) - S->lx, rfl(r + 132) - S->ly, rfl(r + 136) - S->lz); }
                fprintf(stderr, "%c", 10);
            }
        }
        if (!(tk % 120))                                /* the spin-out triggers on x_tongue3 (FNV-1a BA7F2E0D) */
            for (u32 o = 0x80400000u; o < SNC_GRAM_END - 0x100; o += 4) {
                if (r32(o) != 0x802B1BB0u || r32(o + 0xB8) != 0xBA7F2E0Du) continue;
                const u32 A = r32(o + 0xC4);
                if (!okp(A + 0xC0)) continue;
                const float px = rfl(A + 0xB0), py = rfl(A + 0xB4), pz = rfl(A + 0xB8);
                float best = 1e30f; int bi = -1;
                for (int i = 0; i < g_ns; i++) { const float d = fabsf(px - g_size[i].lx) + fabsf(pz - g_size[i].lz); if (g_size[i].root && d < best) { best = d; bi = i; } }
                fprintf(stderr, "packsizes: tongue %08X flags %X box %.2f %.2f %.2f at %.2f %.2f %.2f", o, r32(o + 8), rfl(A + 0x70), rfl(A + 0x74), rfl(A + 0x78), px, py, pz);
                if (bi >= 0) fprintf(stderr, " (x%g frog %+.2f %+.2f %+.2f)", g_size[bi].s, px - g_size[bi].lx, py - g_size[bi].ly, pz - g_size[bi].lz);
                for (int r = 0; r < 3; r++) { const u32 q = A + 0x80 + 16 * r; fprintf(stderr, " row%d %.3f", r, sqrtf(rfl(q) * rfl(q) + rfl(q + 4) * rfl(q + 4) + rfl(q + 8) * rfl(q + 8))); }
                fprintf(stderr, "%c", 10);
            }
    }
    if (!g_nw) return;
    bool want = false;
    for (int i = 0; i < g_nw && lv && lv[0]; i++) want |= !strcasecmp(lv, g_walk[i].level);
    if (g_troll && !(str_at(r32(g_troll + 0x50), "models|CreatureTroll.trm") && str_at(r32(g_troll + 0x5C), "run"))) g_troll = 0;
    if (!g_troll) {
        if (!want) return;                              /* (looked for only when a level of ours is chosen) */
        const u64 now = vi_fields();
        if (now < g_next_scan) return;
        g_next_scan = now + 60;
        g_troll = find_troll();
        if (!g_troll) { if (g_log) fprintf(stderr, "packsizes: no troll defaults yet%c", 10); return; }
        g_run = r32(g_troll + 0x5C);
        g_idle = str_at(r32(g_troll + 0x54), "idle") ? r32(g_troll + 0x54) : 0;
        if (g_log) fprintf(stderr, "packsizes: troll defaults at %08X (walk %08X, run %08X)%c", g_troll, g_idle, g_run, 10);
    }
    const u32 cur = r32(g_troll + 0x54), to = want ? g_run : g_idle;
    if (to && cur != to) {
        w32(g_troll + 0x54, to);
        if (g_log) fprintf(stderr, "packsizes: trolls walk with %s on %s%c", want ? "run" : "idle", lv, 10);
    }
}

static inline float bef(const u8* p) { u32 v; memcpy(&v, p, 4); v = __builtin_bswap32(v); float f; memcpy(&f, &v, 4); return f; }
static inline void sbef(u8* p, float f) { u32 v; memcpy(&v, &f, 4); v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* skin.c (game thread, a skinned atomic about to be posed; ltm: its frame's world matrix, palette: its 256 bones, BE
   RwMatrix each). The game makes the palette relative to the atomic's frame (bone world x the frame's LTM inverse),
   so a frame scaled here (packsizes_root) gets a palette scaled by 1 / s and the body is drawn at its stock size -
   measured 2026-12-04 with a troll at 3: its LTM rows 3.0, bone 1 at 0.03 -0.15 -0.10 against 0.08 -0.46 -0.29 at 1
   (user: "Entities like the trolls are not scaled bigger in game"). An atomic on a sized object's root (its LTM where
   the root is, rows s long): every bone's matrix (rows and position) times s, so it is drawn s times as large about
   its frame. SNC_PACKSIZELOG=3 logs it now and then. */
void packsizes_skin(u32 atomic, u8* ltm, u8* palette) {
    if (!g_ns || !on()) return;
    const float x = bef(ltm + 48), y = bef(ltm + 52), z = bef(ltm + 56);
    for (int i = 0; i < g_ns; i++) {
        Size* S = &g_size[i];
        if (!S->root || S->s == 1.0f || fabsf(x - S->lx) + fabsf(y - S->ly) + fabsf(z - S->lz) > 1.0f) continue;
        const float r0 = sqrtf(bef(ltm) * bef(ltm) + bef(ltm + 4) * bef(ltm + 4) + bef(ltm + 8) * bef(ltm + 8));
        const float want = S->row > 0 ? S->row : S->s;   /* (its root's own scale times s: the giant frog's frame is 20 long -
                                                            user 2026-12-10, "The giant frog is not scaled up in game") */
        if (fabsf(r0 - want) > 0.02f * want) continue;   /* (not scaled by us: not this object's) */
        {   const u32 off = r32(0x803444A4u); S->hier = okp(atomic + off) ? r32(atomic + off) : 0; }   /* (its bones: packsizes_hier) */
        if (S->hs && okp(S->hier) && okp(r32(S->hier + 8))) {   /* (its bones scaled: its palette is already) */
            const u32 M = r32(S->hier + 8); const float a = rfl(M), b = rfl(M + 4), d = rfl(M + 8);
            if (fabsf(sqrtf(a * a + b * b + d * d) - S->s) < 0.02f * S->s) return;
        }
        for (int b = 0; b < 256; b++)
            for (int k = 0; k < 16; k++)
                if ((k & 3) != 3) sbef(palette + 64 * b + 4 * k, bef(palette + 64 * b + 4 * k) * S->s);
        if (g_log >= 3) {
            static int n;
            if (!(n++ % 30))
                fprintf(stderr, "packsizes: skin %08X ltm at %.2f %.2f %.2f row %.3f; bone1 now at %.2f %.2f %.2f%c", atomic, x, y, z, r0,
                        bef(palette + 64 + 48), bef(palette + 64 + 52), bef(palette + 64 + 56), 10);
        }
        return;
    }
}

/* a model's world bones about to be made (hook 0x80149AA4 in the game's model update 0x80149A60: r27 the model,
   [+0x44] its world matrices - its own first, then one RwMatrix a bone, each bone = its local matrix x its parent's
   (the first bones' parent: the model's own), from the first changed bone [+0x26] on; [+0x48] its skin's bone
   hierarchy, which gets a copy; found with a store watch on the frog's bones, 2026-12-10): a sized model's own
   matrix's axes scaled by s, so all its bones come out scaled about its spot - user 2026-12-10, "Frog's tongue hitbox
   is not scaled with the frog" / "Frog's eyeballs are not scaled": what hangs on its bones (the frog's tongue spin-out
   box on x_tongue3, its eyes, a troll's eyes and weapon) follows them, and its skin palette (made from the copy) needs
   no scaling of its own. (Scaling the bones after they were made scaled the ones made from an already scaled parent
   twice: the game remakes only the bones from the first changed one on.) */
void packsizes_bones(CPUState* c) {
    {   static u32 tm = 1; if (tm == 1) { const char* e = getenv("SNC_MODELTRACE"); tm = e ? (u32)strtoul(e, NULL, 16) : 0; }   /* (tests) */
        if (tm && c->gpr[27] == tm) { const u32 W = r32(tm + 0x44);
            fprintf(stderr, "modeltrace: field %llu tick %u acc %.5f last %.5f lr %08X r4 %u pos %.3f %.3f %.3f%c", (unsigned long long)vi_fields(), r32(0x803EE16Cu),
                    rfl(0x80303F6Cu), rfl(0x80303F68u), (u32)c->lr, (u32)c->gpr[26], rfl(W + 48), rfl(W + 52), rfl(W + 56), 10); } }
    static int en = -1; if (en < 0) en = !(getenv("SNC_PACKBONES") && !strcmp(getenv("SNC_PACKBONES"), "0"));   /* (tests: 0 = the old way) */
    if (!g_ns || !on() || !en) return;
    const u32 model = c->gpr[27];
    if (!okp(model + 0x4C)) return;
    const u32 H = r32(model + 0x48);
    if (!H) return;
    for (int i = 0; i < g_ns; i++) {
        Size* S = &g_size[i];
        if (!S->root || S->hier != H || S->s == 1.0f) continue;
        const u32 W = r32(model + 0x44);
        if (!okp(W + 64)) return;
        const float a = rfl(W), b = rfl(W + 4), d = rfl(W + 8), len = sqrtf(a * a + b * b + d * d);
        if (S->hs && fabsf(len - S->wlen) <= 0.005f * S->wlen) return;   /* (still the one scaled here: not twice) */
        for (int r = 0; r < 3; r++) for (int q = 0; q < 3; q++) wfl(W + 16 * r + 4 * q, rfl(W + 16 * r + 4 * q) * S->s);
        S->wlen = len * S->s;
        if (!S->hs && g_log) fprintf(stderr, "packsizes: %.1f %.1f %.1f x%g: its bones scaled (model %08X at %.2f %.2f %.2f, axes %.3f)%c", S->x, S->y, S->z, S->s, model,
                                     rfl(W + 48), rfl(W + 52), rfl(W + 56), len, 10);
        S->hs = 1;
        return;
    }
}

/* a sized object's part on a root of its own (the troll's eyes, its weapon): scaled about the object's root */
static bool part_root(u32 root) {
    const float x = rfl(root + 80 + 48), y = rfl(root + 80 + 52), z = rfl(root + 80 + 56);
    for (int i = 0; i < g_ns; i++) {
        Size* S = &g_size[i];
        if (!S->root || S->root == root || S->s == 1.0f || S->hs) continue;   /* (bones scaled: its parts follow them) */
        const float rx = rfl(S->root + 16 + 48), ry = rfl(S->root + 16 + 52), rz = rfl(S->root + 16 + 56);   /* (its modelling: this frame's) */
        int k = -1;
        for (int q = 0; q < S->nparts; q++) if (S->part[q] == root) k = q;
        if (k < 0) {
            if (S->nparts >= MAXPARTS || S->age > 240) continue;
            if (root + 16 * FRAME_BYTES < S->root || root > S->root + 16 * FRAME_BYTES) continue;
            if (fabsf(x - rx) > 8.0f || fabsf(z - rz) > 8.0f || y < ry - 2.0f || y > ry + 12.0f) continue;
            bool taken = false;
            for (int j = 0; j < g_ns; j++) { taken |= g_size[j].root == root; for (int q = 0; q < g_size[j].nparts; q++) taken |= g_size[j].part[q] == root; }
            if (taken) continue;
            S->part[S->nparts++] = root;
            if (g_log) fprintf(stderr, "packsizes: %.1f %.1f %.1f x%g: part root %08X at %.2f %.2f %.2f%c", S->x, S->y, S->z, S->s, root, x, y, z, 10);
        } else if (fabsf(x - rx) + fabsf(y - ry) + fabsf(z - rz) > 30.0f) {   /* (gone from it: another model's now) */
            S->part[k] = S->part[--S->nparts];
            if (g_log) fprintf(stderr, "packsizes: part root %08X left its object%c", root, 10);
            continue;
        }
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) wfl(root + 80 + 16 * r + 4 * c, rfl(root + 80 + 16 * r + 4 * c) * S->s);
        wfl(root + 80 + 48, rx + (x - rx) * S->s); wfl(root + 80 + 52, ry + (y - ry) * S->s); wfl(root + 80 + 56, rz + (z - rz) * S->s);
        if (g_log >= 3) {
            static int n;
            if (!(n++ % 60)) fprintf(stderr, "packsizes: part %08X from %.2f %.2f %.2f to %.2f %.2f %.2f%c", root, x, y, z, rfl(root + 128), rfl(root + 132), rfl(root + 136), 10);
        }
        return true;
    }
    return false;
}

/* natframe.c: a root's LTM was just set from its modelling matrix (root +80 = root +16): ours scaled */
void packsizes_root(u32 root) {
    if (!g_ns || !on()) return;
    const char* lv = NULL;
    {   bool own = false;                               /* (a sized object's own root: below; else maybe its part) */
        for (int i = 0; i < g_ns; i++) own |= g_size[i].root == root;
        if (!own && part_root(root)) return;
        if (!own && g_log >= 4)                         /* (diagnostic: roots beside a found sized model) */
            for (int i = 0; i < g_ns; i++) {
                Size* S = &g_size[i];
                if (!S->root) continue;
                const float x = rfl(root + 80 + 48), y = rfl(root + 80 + 52), z = rfl(root + 80 + 56);
                if (fabsf(x - S->lx) + fabsf(z - S->lz) > 120.0f || fabsf(y - S->ly) > 120.0f) continue;
                static u32 seen2[256]; static int ns2; bool had = false;
                for (int k = 0; k < ns2; k++) had |= seen2[k] == root;
                if (had || ns2 >= 256) continue;
                seen2[ns2++] = root;
                const float a = rfl(root + 80), b = rfl(root + 84), c = rfl(root + 88);
                fprintf(stderr, "packsizes: beside x%g (%08X at %.1f %.1f %.1f): root %08X (%+d) at %.2f %.2f %.2f axes %.3f age %d%c", S->s, S->root,
                        S->lx, S->ly, S->lz, root, (int)(root - S->root), x, y, z, sqrtf(a * a + b * b + c * c), S->age, 10);
            }
    }
    for (int i = 0; i < g_ns; i++) {
        Size* S = &g_size[i];
        if (S->root && S->root != root) continue;
        if (!lv) lv = ailoop_race_level();
        if (strcasecmp(lv, S->level)) continue;
        const float x = rfl(root + 80 + 48), y = rfl(root + 80 + 52), z = rfl(root + 80 + 56);
        if (S->root && fabsf(x - S->lx) + fabsf(y - S->ly) + fabsf(z - S->lz) > 30.0f) {   /* (a jump: another model's now) */
            if (g_log) fprintf(stderr, "packsizes: root %08X left its object%c", root, 10);
            S->root = 0; S->nparts = 0; S->age = 0; S->hier = 0; S->hs = 0;
            continue;
        }
        if (!S->root && g_log > 1 && fabsf(x - S->x) + fabsf(z - S->z) < 12.0f) {
            static u32 seen[64]; static int nseen; bool had = false;
            for (int k = 0; k < nseen; k++) had |= seen[k] == root;
            if (!had && nseen < 64) { seen[nseen++] = root; fprintf(stderr, "packsizes: root %08X at %.2f %.2f %.2f near %.1f %.1f %.1f%c", root, x, y, z, S->x, S->y, S->z, 10); }
        }
        if (!S->root) {                                 /* (not found yet: a root standing on its spot) */
            if (fabsf(x - S->x) > 0.35f || fabsf(z - S->z) > 0.35f || fabsf(y - S->y) > 1.5f) continue;
            bool taken = false;
            for (int k = 0; k < g_ns; k++) taken |= g_size[k].root == root;
            if (taken) continue;
            S->root = root;
            if (g_log) fprintf(stderr, "packsizes: %.1f %.1f %.1f x%g: model root %08X%c", S->x, S->y, S->z, S->s, root, 10);
        }
        S->lx = x; S->ly = y; S->lz = z; S->age++;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) wfl(root + 80 + 16 * r + 4 * c, rfl(root + 80 + 16 * r + 4 * c) * S->s);
        {   const float a = rfl(root + 80), b = rfl(root + 84), c = rfl(root + 88), row = sqrtf(a * a + b * b + c * c);
            if (g_log && fabsf(row - S->row) > 0.01f * row) fprintf(stderr, "packsizes: %.1f %.1f %.1f x%g: its root's axes now %.3f long%c", S->x, S->y, S->z, S->s, row, 10);
            S->row = row; }
        return;
    }
}

