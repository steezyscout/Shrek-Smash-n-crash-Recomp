/* Character behaviours for content packs (PC_PORT_PLAN.md 6.5): named C modules a pack switches on with parameters
   (registry.txt 'beh' lines from character.json settings.behaviours). Ports of the GameCube build's PowerPC stubs
   (shrek_collision_tools/devtools/thirteen.py: legs_code, immune, podcam_src), run from runtime hooks:
   - melee_immune (0x800508B8, the 'player attacked' handler: r3 victim, r5 attack type): the pack character
     ignores melee hits (types 2, 10, 11, 12, 17: knights, racers' swings, thrown melee weapons); items still hit.
   - podium_camera <back> <up> (0x80055CE8, r3 = EntityPodium): if a racer's chosen character (bytes 0x803B2CA6 +
     0..7) is the pack character, the podium's camera animation ([podium+0xB8], position +0x80) is moved <back>
     along the podium's row 2 (+0x118) and <up> along row 1 (+0x108), once (while it still sits at the podium's
     position +0x128): a tall character no longer has only his feet framed.
   - leg_hitbox <racer distance> <object distance> <cooldown> (0x8004A994 in the player update, r31 = player):
     four segments from the animated leg bones (model instance player+0x27C, +0x44 bone matrices of 0x40, position
     +0x30; hips 3 / 5, knees 4 / 6, root 0 = ground height): hip -> knee and knee -> straight down. A racer within
     the distance of a segment gets the hit handler 0x800508B8(racer, player, 0, 1, 0, 0) (stars, spin-out), at most
     once per <cooldown> updates; a breakable (EntitySimpleDestructible, class 0x802B1700: enabled, not destroying,
     destroy-on-impact; its physics object +0x124 (class 0x802B8780), body +0x114, position +0x1F0) within the
     object distance runs its destroy routine 0x80059318. Breakables are collected per race by a heap scan.
   - running_landing_sync <seconds> <rate> (same hook): while a running landing plays (rider handles at player
     +0x32C / +0x338 / +0x39C, time +0), every rider handle (player +0x2C0, 59 slots) playing 'walk' (clip record
     +0x14 -> +0 = FNV-1a 'walk') gets the landing time x rate, so the stride goes on after the landing.
   - board_floor <height> (the rigid-body step 0x801C0C14, r3 = body; the custom character's hoverboard, 2026-11-23): the kart of a
     racer of the pack type is a hovering board under her; on landings Donkey's soft springs let its body origin
     sink to the ground or below and the board went into it. Before each step, if the body origin (matrix +0x90)
     is less than <height> above the mean ground of its wheels in contact (4 x 0x60 from +0x340: contact point
     +0x18, in contact while +0x48 > -1), the body (origin +0x94, centre of mass +0x1F4) moves up by the
     difference and its downward speed (+0x214) stops: the board's own collision with the ground, in the physics
     (the collision sphere stays the character's).
   Stock (no pack types) every hook returns at once and the game runs unchanged. */
#include "machine.h"
#include "registry.h"
#include "snap.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAXT 16
typedef struct {
    bool immune, podcam, legs, landsync, floor;
    float floor_h;                     /* board_floor */
    float back, up;                    /* podium camera */
    float racer2, object2;             /* squared hit distances */
    u32 cooldown;
    float land_end, land_rate;
} Behaviours;
static Behaviours g_beh[MAXT];
static struct { u32 hits, breaks, immune, syncs, podium, floors; } g_bst;   /* what the behaviours did (report) */

void behaviours_clear(void) { memset(g_beh, 0, sizeof g_beh); }

/* 'beh <name> [params]' for character type t */
void behaviours_parse(u32 t, const char* s) {
    if (t >= MAXT) return;
    Behaviours* b = &g_beh[t];
    float x, y;
    unsigned cd;
    if (!strncmp(s, "melee_immune", 12)) b->immune = true;
    else if (sscanf(s, "podium_camera %f %f", &x, &y) == 2) { b->podcam = true; b->back = x; b->up = y; }
    else if (sscanf(s, "leg_hitbox %f %f %u", &x, &y, &cd) == 3) {
        b->legs = true; b->racer2 = x * x; b->object2 = y * y; b->cooldown = cd;
    } else if (sscanf(s, "running_landing_sync %f %f", &x, &y) == 2) {
        b->landsync = true; b->land_end = x - 0.001f; b->land_rate = y;
    } else if (sscanf(s, "board_floor %f", &x) == 1) { b->floor = true; b->floor_h = x; }
    else fprintf(stderr, "behaviours: unknown '%s' (type %u)\n", s, t);
}

static bool okp(u32 p) { return p >= 0x80000000u && p < 0x80000000u + SNC_GAME_RAM; }
static u32 rd32(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u16 rd16(u32 a) { const u8* p = g_m.cpu->ram + (a - 0x80000000u); return (u16)(p[0] << 8 | p[1]); }
static u8 rd8(u32 a) { return g_m.cpu->ram[a - 0x80000000u]; }
static void wr32(u32 a, u32 v) { u8* p = g_m.cpu->ram + (a - 0x80000000u); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rdf(u32 a) { u32 w = rd32(a); float f; memcpy(&f, &w, 4); return f; }
static void wrf(u32 a, float f) { u32 w; memcpy(&w, &f, 4); wr32(a, w); }

static const Behaviours* of_player(u32 player) {
    if (!okp(player)) return NULL;
    u32 t = rd32(player + 0xA94);
    return t >= 12 && t < MAXT && t < g_reg.chars ? &g_beh[t] : NULL;
}

/* ---- melee immunity: hook at 0x800508B8 (function entry) ---- */
static u32 g_attacks[32];                  /* attacks on pack characters by type (report) */
bool behaviours_attacked(CPUState* c) {
    {   static int hl = -1; if (hl < 0) hl = getenv("SNC_HITLOG") != NULL;     /* (tests) every hit */
        if (hl) { u32 v = c->gpr[3]; fprintf(stderr, "hit: racer %08X (player %d) type %u by %08X (from %08X)%c", v, okp(v) ? (int)rd32(v + 0xA90) + 1 : 0,
                                             (u32)c->gpr[5], (u32)c->gpr[4], (u32)c->lr, 10); } }
    {   bool netmgr_hit_skip(u32 victim, u32 attacker, u32 type);   /* (online: a remote player's own bumps; a player's local item copies) */
        if (netmgr_hit_skip((u32)c->gpr[3], (u32)c->gpr[4], (u32)c->gpr[5])) { c->gpr[3] = 0; c->pc = c->lr; return true; } }
    const Behaviours* b = of_player(c->gpr[3]);
    if (!b) return false;
    if (c->gpr[5] < 32) g_attacks[c->gpr[5]]++;
    if (!b->immune) return false;
    u32 type = c->gpr[5];
    if (!(type == 2 || (type >= 10 && type <= 12) || type == 17)) return false;
    c->gpr[3] = 0;                                    /* not hit */
    g_bst.immune++;
    c->pc = c->lr;
    return true;
}

/* ---- podium camera: hook at 0x80055CE8 ('mr r31,r3', r3 = EntityPodium) ---- */
void behaviours_podium(CPUState* c) {
    if (g_reg.chars <= 12) return;
    const Behaviours* b = NULL;
    for (u32 i = 0; i < 8 && !b; i++) {
        u32 t = rd8(0x803B2CA6u + i);
        if (t >= 12 && t < MAXT && t < g_reg.chars && g_beh[t].podcam) b = &g_beh[t];
    }
    u32 pod = c->gpr[3];
    if (!b || !okp(pod)) return;
    u32 anim = rd32(pod + 0xB8);
    if (!okp(anim)) return;
    for (u32 k = 0; k < 3; k++)                       /* once: only while it is still at the podium's position */
        if (rd32(anim + 0x80 + 4 * k) != rd32(pod + 0x128 + 4 * k)) return;
    g_bst.podium++;
    for (u32 k = 0; k < 3; k++)
        wrf(anim + 0x80 + 4 * k, rdf(anim + 0x80 + 4 * k) + b->back * rdf(pod + 0x118 + 4 * k) +
                                     b->up * rdf(pod + 0x108 + 4 * k));
}

/* ---- leg hitbox + running landing sync: hook at 0x8004A994 in the player update (r31 = player) ---- */
#define MAX_OBJS 512
static struct {
    u32 player, level;                 /* the race the object list belongs to */
    u32 updates;
    u32 cool[8];                       /* per racer slot: update count until which it is not hit again */
    u32 nobj, obj[MAX_OBJS];
    float land_last;
} L;

static void scan_objects(void) {
    L.nobj = 0;
    const u8* ram = g_m.cpu->ram;
    for (u32 a = 0x80400000u; a < 0x80000000u + SNC_GAME_RAM - 0x200u && L.nobj < MAX_OBJS; a += 4) {
        const u8* p = ram + (a - 0x80000000u);
        if (p[0] != 0x80 || p[1] != 0x2B || p[2] != 0x17 || p[3] != 0x00) continue;
        u32 phys = rd32(a + 0x124);
        if (phys < 0x80400000u || phys >= 0x80000000u + SNC_GAME_RAM - 0x200u || rd32(phys) != 0x802B8780u) continue;
        u32 body = rd32(phys + 0x114);
        if (body < 0x80400000u || body >= 0x80000000u + SNC_GAME_RAM - 0x200u || rd32(body + 0x2EC) != phys) continue;  /* live ones */
        L.obj[L.nobj++] = a;
    }
}

typedef struct { float a[3], b[3]; } Seg;
static bool near_segments(const Seg* s, const float p[3], float r2) {
    for (int i = 0; i < 4; i++) {
        float d[3], q[3], dd = 0, qd = 0, t;
        for (int k = 0; k < 3; k++) { d[k] = s[i].b[k] - s[i].a[k]; q[k] = p[k] - s[i].a[k]; dd += d[k] * d[k]; qd += q[k] * d[k]; }
        t = dd > 0.f ? qd / dd : 0.f;
        if (t < 0.f) t = 0.f;
        if (t > 1.f) t = 1.f;
        float e2 = 0;
        for (int k = 0; k < 3; k++) { float e = q[k] - t * d[k]; e2 += e * e; }
        if (e2 < r2) return true;
    }
    return false;
}

static void call_guest_saved(CPUState* c, u32 func, const u32* args, int n) {
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr);
    m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr);
    memcpy(ps1, c->ps1, sizeof ps1);
    for (int i = 0; i < n; i++) c->gpr[3 + i] = args[i];
    m_call_guest(c, func);
    memcpy(c->gpr, gpr, sizeof gpr);
    memcpy(c->fpr, fpr, sizeof fpr);
    memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
}

static void landing_sync(u32 pl, const Behaviours* b) {
    float t = -1.f;
    for (u32 k = 0; k < 3 && t < 0.f; k++) {
        static const u32 slot[3] = {0x32C, 0x338, 0x39C};
        u32 h = rd32(pl + slot[k]);
        if (!okp(h)) continue;
        float x = rdf(h);
        if (x > 0.f && x < b->land_end) t = x;
    }
    if (t < 0.f || t == L.land_last) return;          /* only while the landing's time advances */
    L.land_last = t;
    g_bst.syncs++;
    float w = t * b->land_rate;
    for (u32 i = 0; i < 59; i++) {
        u32 h = rd32(pl + 0x2C0 + 4 * i);
        if (!okp(h)) continue;
        u32 clip = rd32(h + 0x14);
        if (okp(clip) && rd32(clip) == 0xA0262210u) { wrf(h, w); wrf(h + 0xC, w); }   /* FNV-1a 'walk' */
    }
}

/* ---- board floor: hook at 0x801C0C14 (the rigid-body step, r3 = body) ---- */
void behaviours_body_step(CPUState* c) {
    {   static int bl = -1; static u64 at; if (bl < 0) { const char* e = getenv("SNC_BODYLOG"); bl = e && *e; at = bl ? strtoull(e, NULL, 10) : 0; }   /* (tests) */
        if (bl && vi_fields() >= at && vi_fields() < at + 8) { u32 b = c->gpr[3];
            fprintf(stderr, "bodylog: field %llu body %08X kind %08X cur %.3f %.3f %.3f prev %.3f %.3f %.3f next %.3f %.3f %.3f vel %.2f %.2f %.2f%c", (unsigned long long)vi_fields(), b, rd32(b + 4),
                    rdf(b + 144), rdf(b + 148), rdf(b + 152), rdf(b + 272), rdf(b + 276), rdf(b + 280), rdf(b + 208), rdf(b + 212), rdf(b + 216), rdf(b + 528), rdf(b + 532), rdf(b + 536), 10); } }
    if (g_reg.chars <= 12) return;
    u32 b = c->gpr[3];
    if (!okp(b) || rd32(b + 4) != 0x80344510u) return;              /* a racer's kart */
    u32 car = rd32(b + 0x2EC), e = okp(car) ? rd32(car + 0x2E0) : 0;
    const Behaviours* bh = of_player(e);
    if (!bh || !bh->floor) return;
    /* the ground: the wheels' mean contact point (+0x18) and normal (+0x38) - measured and pushed along the normal,
       and only the velocity INTO the ground stops (zeroing the world-downward speed braked her on every downhill) */
    float P[3] = {0, 0, 0}, N[3] = {0, 0, 0};
    u32 n = 0;
    for (u32 w = 0; w < 4; w++) {
        u32 wa = b + 0x340u + 0x60u * w;
        if (rdf(wa + 0x48) > -0.5f) {
            for (u32 k = 0; k < 3; k++) { P[k] += rdf(wa + 0x18 + 4 * k); N[k] += rdf(wa + 0x38 + 4 * k); }
            n++;
        }
    }
    if (!n) return;                                               /* in the air */
    float nl = sqrtf(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
    if (!(nl > 1e-6f)) return;
    for (u32 k = 0; k < 3; k++) { P[k] /= (float)n; N[k] /= nl; }
    if (N[1] < 0.3f) return;                                      /* a wall, not the ground */
    float cl = 0.0f;
    for (u32 k = 0; k < 3; k++) cl += (rdf(b + 0x90 + 4 * k) - P[k]) * N[k];
    float d = bh->floor_h - cl;
    if (!(d > 0.0f)) return;
    if (d > 3.0f) d = 3.0f;
    float vn = 0.0f;
    for (u32 k = 0; k < 3; k++) {
        wrf(b + 0x90 + 4 * k, rdf(b + 0x90 + 4 * k) + d * N[k]);
        wrf(b + 0x1F0 + 4 * k, rdf(b + 0x1F0 + 4 * k) + d * N[k]);
        vn += rdf(b + 0x210 + 4 * k) * N[k];
    }
    if (vn < 0.0f)
        for (u32 k = 0; k < 3; k++) wrf(b + 0x210 + 4 * k, rdf(b + 0x210 + 4 * k) - vn * N[k]);
    g_bst.floors++;
}

void behaviours_update(CPUState* c) {
    if (g_reg.chars <= 12) return;
    u32 pl = c->gpr[31];
    const Behaviours* b = of_player(pl);
    {   /* SNC_SPINTEST=<update>[,<every>] (tests): a pack character spins out (the spin-out trigger's hit on herself)
           at that player update of hers, then every <every> updates */
        static int on = -1; static u32 n0, every, k;
        if (on < 0) { const char* e = getenv("SNC_SPINTEST"); on = e && sscanf(e, "%u,%u", &n0, &every) >= 1; }
        if (on && b && (++k == n0 || (every && k > n0 && (k - n0) % every == 0))) {
            const u32 args[6] = {pl, pl, 0, 1, 0, 0};
            call_guest_saved(c, 0x800508B8u, args, 6);
            fprintf(stderr, "spintest: update %u hit %08X%c", k, pl, 10);
        }
    }
    if (!b || (!b->legs && !b->landsync)) return;
    L.updates++;
    u32 level = rd32(0x803B2C94u);
    bool fresh = L.player != pl || L.level != level;  /* new race (the next race's player can reuse the address) */
    if (fresh) { L.player = pl; L.level = level; memset(L.cool, 0, sizeof L.cool); L.nobj = 0; if (b->legs) scan_objects(); }
    if (b->landsync) landing_sync(pl, b);
    if (!b->legs) return;
    u32 inst = rd32(pl + 0x27C), bones = okp(inst) ? rd32(inst + 0x44) : 0;
    if (!okp(bones)) return;
    Seg s[4];
    float root_y = rdf(bones + 0x34);
    for (int leg = 0; leg < 2; leg++) {
        u32 hip = bones + 0x40 * (leg ? 5 : 3) + 0x30, knee = bones + 0x40 * (leg ? 6 : 4) + 0x30;
        for (int k = 0; k < 3; k++) {
            s[2 * leg].a[k] = rdf(hip + 4 * k);
            s[2 * leg].b[k] = s[2 * leg + 1].a[k] = s[2 * leg + 1].b[k] = rdf(knee + 4 * k);
        }
        s[2 * leg + 1].b[1] = root_y;                 /* knee straight down to the ground */
    }
    /* racers */
    u32 base = rd32(0x802B8980u), k0 = okp(base) ? rd32(base + 0xE8) : 0;
    for (u32 i = 0; okp(k0) && i < 8; i++) {
        u32 kart = k0 + 0x980 * i;
        if (rd32(kart + 4) != 0x80344510u) break;
        u32 car = rd32(kart + 0x2EC), ent = okp(car) ? rd32(car + 0x2E0) : 0;
        if (!okp(ent) || ent == pl || L.updates < L.cool[i]) continue;
        float p[3] = {rdf(kart + 0x1F0), rdf(kart + 0x1F4), rdf(kart + 0x1F8)};
        if (!near_segments(s, p, b->racer2)) continue;
        L.cool[i] = L.updates + b->cooldown;
        const u32 args[6] = {ent, pl, 0, 1, 0, 0};    /* HITBYSPINOUTTRIGGER: stars + spin-out */
        call_guest_saved(c, 0x800508B8u, args, 6);
        g_bst.hits++;
    }
    /* breakables */
    for (u32 i = 0; i < L.nobj; i++) {
        u32 o = L.obj[i];
        if (rd32(o) != 0x802B1700u) { L.nobj = 0; L.player = 0; return; }   /* stale: rescan next update */
        if ((rd16(o + 8) & 16) || rd32(o + 0x120) || !rd32(o + 0xB4)) continue;
        u32 phys = rd32(o + 0x124);
        if (phys < 0x80400000u || phys >= 0x80000000u + SNC_GAME_RAM || rd32(phys) != 0x802B8780u) continue;
        u32 body = rd32(phys + 0x114);
        if (body < 0x80400000u || body >= 0x80000000u + SNC_GAME_RAM) continue;
        float p[3] = {rdf(body + 0x1F0), rdf(body + 0x1F4), rdf(body + 0x1F8)};
        if (!near_segments(s, p, b->object2)) continue;
        const u32 args[1] = {o};
        call_guest_saved(c, 0x80059318u, args, 1);
        g_bst.breaks++;
    }
}

void behaviours_snap(Snap* s) { SNAP(s, g_beh); SNAP(s, L); }

void behaviours_report(void) {
    if (g_bst.hits | g_bst.breaks | g_bst.immune | g_bst.syncs | g_bst.podium | g_bst.floors)
        printf("behaviours: %u racer hits, %u objects broken, %u melee hits ignored, %u landing syncs, %u podium camera moves, %u board floor stops\n",
               g_bst.hits, g_bst.breaks, g_bst.immune, g_bst.syncs, g_bst.podium, g_bst.floors);
    for (u32 t = 0; t < 32; t++)
        if (g_attacks[t]) printf("behaviours: attacks on pack characters of type %u: %u\n", t, g_attacks[t]);
}
