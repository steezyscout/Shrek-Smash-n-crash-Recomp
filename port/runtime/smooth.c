/* SMOOTH THROWN ITEMS (user 2026-12-10: "Birds, frogs and possibly gnomes are not moving on the same fps/refresh rate
   as the game" - the Chicken Bomb, Frog Balloon and Dwarf Tossa looked choppy / steppy above 60 Hz, online and offline).

   The game steps its physics at a fixed 60 a second (0x8009ADFC: the time left over in [0x80303F6C], the last step's
   length in [0x80303F68]) and draws every display field. A physics object's drawn matrix comes from 0x8008B7E8(object
   r3, out r4): its rigid body [object + 276] keeps the matrix before the last step at +224 and the one after it at
   +96 (the step 0x801C0C48 copies +96 to +224, then the new one in), and the function draws cur + (cur - prev) x
   left over / last step - the karts move every field that way. The thrown creatures' code sets their body's matrix
   after each step with 0x801B9A90 (a body's "set transform": +96, +160 and +224 all the same matrix), so prev = cur,
   the blend gives cur, and they moved only on the 60 steps a second (measured at 240 Hz, SNC_TICKPROBE: 97% of a
   frog balloon's motion on the step fields, 3 units at a time, still in between).

   Hook 0x8008B7E8: when a body's previous matrix is exactly its current one (set, not stepped) and time is left over,
   the drawn matrix is its current one moved on by its velocity (+528, units a second) x the time left over - the same
   thing the function itself does when there was no last step (its own branch at 0x8008B884). A body left alone by the
   item code keeps the game's own blend, one at rest has no velocity. Above 60 Hz only: at 60 there is a step every
   field and the time left over is rounding (it still reached gameplay: the matrix is also what the object answers
   when logic asks where it is - message handler 0x8008A440 - so 60 Hz stays stock to the bit). The physics is not
   touched; as with the karts' own blend, where an item is between steps can depend on the refresh rate.
   SNC_ITEMSMOOTH=0 (tests): the game's own way. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u8* ram(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static bool okp(u32 a) { return a >= 0x80000000u && a < SNC_GRAM_END - 0x400u; }
static u32 r32(u32 a) { const u8* p = ram(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void w32(u32 a, u32 v) { u8* p = ram(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static float rfl(u32 a) { u32 v = r32(a); float f; memcpy(&f, &v, 4); return f; }
static void wfl(u32 a, float f) { u32 v; memcpy(&v, &f, 4); w32(a, v); }

extern u8 g_snc_hook_goto;

bool smooth_visual_hook(CPUState* c) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_ITEMSMOOTH"); on = !(e && !strcmp(e, "0")); }
    u32 vi_get_hz(void);
    if (!on || vi_get_hz() <= 60) return false;                    /* (60 Hz: a step a field, stock to the bit) */
    const u32 obj = (u32)c->gpr[3], out = (u32)c->gpr[4];
    if (!okp(obj) || !okp(out)) return false;
    const u32 body = r32(obj + 276);
    if (!okp(body)) return false;
    const float left = rfl(0x80303F6Cu), last = rfl(0x80303F68u);
    if (!(left > 0.0f && last > 0.0f)) return false;              /* (the game's own branches) */
    if (memcmp(ram(body + 96), ram(body + 224), 64)) return false; /* stepped: the game's own blend */
    const float v[3] = {rfl(body + 528), rfl(body + 532), rfl(body + 536)};
    if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f) return false;
    memmove(ram(out), ram(body + 96), 64);                        /* 0x800B37F4(out, cur) */
    for (int k = 0; k < 3; k++) {                                  /* + velocity x left over (fmuls, fadds) */
        const float d = v[k] * left;
        wfl(out + 48 + 4 * k, rfl(out + 48 + 4 * k) + d);
    }
    wfl(out + 44, 0.0f); wfl(out + 60, 1.0f); wfl(out + 12, 0.0f); wfl(out + 28, 0.0f);   /* (its tail, 0x8008B8F0) */
    c->pc = c->lr;                                                 /* blr: back to the caller */
    g_snc_hook_goto = 1;
    return true;
}

/* PUMPKIN BOMB SOUND ABOVE 60 Hz (2026-12-11, user: the bump sound "playing at odd times"; pumpkins are dropped very
   often). A set-off pumpkin (EntityMine 0x802AECD0, its second state's update 0x80034C88, called every drawn field
   with that field's dt) starts its sound (bank 00040003 sound 0, the karts' bump sound) on every update: 16 times
   in its quarter second at 60 Hz, 61 at 240 Hz. Above 60 Hz it is started once per 60th of a second of its game time
   instead (its own updates' dt added up), as at 60 Hz; at 60 Hz the game's code runs. SNC_MINESOUND=0 turns it off
   (tests). Hooks: 0x80034C88 (r4 = the pumpkin, f1 = dt: adds the time) and 0x80034CB4 (the sound part: skipped
   until a 60th has gone by). */
static struct { u32 mine; float acc; u32 seen; bool play; } g_ms[32];
static u32 g_ms_clock;
static bool mine_sound_on(void) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_MINESOUND"); on = !(e && !strcmp(e, "0")); }
    u32 vi_get_hz(void);
    return on && vi_get_hz() > 60;
}
bool smooth_mine_update(CPUState* c) {
    if (!mine_sound_on()) return false;
    const u32 mine = (u32)c->gpr[4];
    const float dt = (float)c->fpr[1];
    g_ms_clock++;
    int k = -1, old = 0;
    for (int i = 0; i < 32; i++) {
        if (g_ms[i].mine == mine) { k = i; break; }
        if (g_ms[i].seen < g_ms[old].seen) old = i;
    }
    if (k < 0 || g_ms_clock - g_ms[k].seen > 600) {               /* new (or not updated for a while): plays at once */
        if (k < 0) k = old;
        g_ms[k].mine = mine; g_ms[k].acc = 1.0f / 60.0f;
    } else if (dt > 0.0f && dt < 0.1f) g_ms[k].acc += dt;
    g_ms[k].seen = g_ms_clock;
    g_ms[k].play = g_ms[k].acc >= 1.0f / 60.0f - 1e-4f;
    if (g_ms[k].play) g_ms[k].acc -= 1.0f / 60.0f;
    if (g_ms[k].acc > 1.0f / 60.0f) g_ms[k].acc = 0.0f;           /* (a long field: no catching up) */
    return false;                                                  /* the update runs on */
}
bool smooth_mine_sound(CPUState* c) {
    if (!mine_sound_on()) return false;
    const u32 mine = (u32)c->gpr[31];                              /* (the update keeps the pumpkin in r31) */
    for (int i = 0; i < 32; i++)
        if (g_ms[i].mine == mine) {
            if (g_ms[i].play) return false;                        /* its 60th: the sound starts */
            c->pc = 0x80034CD4u; g_snc_hook_goto = 1;              /* not yet: past the sound's start */
            return true;
        }
    return false;
}

/* WATER ABOVE (AND BELOW) 60 Hz (2026-12-29, user: "Slow down of water applies more than it should on high framerates"):
   the physics update 0x8009ADFC runs once a picture: up to two steps of a 60th (r30 counts down from 2), then the water
   0x80097880 for each body in some. Its lift and the drag on the turning are multiplied by the last step's length
   [0x80303F64], which is 0 in a picture without a step - but the drag v -= v |v| x 0.025 / 100 x f24 is not: it slowed
   the kart in every picture, 4 times too much at 240 Hz (and half as much as it should at 30, two steps a picture).
   Hooks: 0x8009AF18 (before the bodies): two steps ran - the length is both; 0x80098194 (f24 = the drag's scale, about to
   be compared with 0): no step, no drag; two, twice. At 60 Hz the game's code runs untouched. */
bool smooth_water_steps(CPUState* c) {
    u32 vi_get_hz(void);
    if (vi_get_hz() >= 60 || (s32)c->gpr[30] != 0) return false;
    const float one = rfl(0x80303F64u);
    if (one > 0.0f) wfl(0x80303F64u, one * 2.0f);                  /* (set to 0 again after the bodies) */
    return false;
}
bool smooth_water_drag(CPUState* c) {
    u32 vi_get_hz(void);
    static int lg = -1; if (lg < 0) { const char* e = getenv("SNC_WATERLOG"); lg = e ? atoi(e) : 0; }   /* (tests) 1 = log, 2 = and as the game does it */
    const double raw = c->fpr[24];
    if (vi_get_hz() != 60 && lg != 2) c->fpr[24] = raw * (double)(int)(rfl(0x80303F64u) * 60.0f + 0.5f);
    if (lg) { const u32 b = (u32)c->gpr[31]; const float x = rfl(b + 0x210), z = rfl(b + 0x218);
        fprintf(stderr, "water: %.4f %08X speed %.3f drag %.3f of %.3f step %.5f n %u left %.5f%c", (double)g_m.cycles / CPU_HZ, b, sqrtf(x * x + z * z), c->fpr[24], raw, rfl(0x80303F64u), r32(0x80303F60u), rfl(0x80303F6Cu), 10); }
    return false;
}

/* THE KART'S STEERING AND ACCELERATION, SMOOTHED PER PICTURE (2026-12-29, user: "can you check if there's more things being
   applied per picture instead of per game step?"). Found by running saved moments on at 60 / 240 / 960 and comparing the
   memory, and by counting how often every "x = x * k + ..." of the game's code runs at 60 and 960. The kart's update
   0x8008FC9C (once a picture, f31 = the picture's time): the smoothed steering car +0x2BC = 0.8 x + 0.2 steering; 0x8008DE08
   (f31 the same): the smoothed acceleration car +0x180 = 0.9 x + 0.1 (velocity - the last picture's) x 0.5 / time.
   Both settled n times faster at n x 60 Hz (and half as fast at 30), and as the velocity only changes in a game step
   (counted at [0x80303F60]) the acceleration jumped between 0 and n times too much. Hooks, none at 60 Hz:
   0x8008FF54 (f0 = 0.8, f12 = 0.2 loaded): 0.8 to the power of the picture's time in 60ths; 0x8008DE30 (about to test the
   time against f0): no step since this kart's last one - as if no time had passed; 0x8008DEA0 (f11 = 0.5 / time, f6 = 0.9,
   f7 = 0.1): the steps' time, and as often as there were steps. */
static struct { u32 car, step; int n; } g_acc[16]; static int g_accn, g_acck;
bool smooth_steer(CPUState* c) {
    u32 vi_get_hz(void);
    if (vi_get_hz() == 60) return false;
    const double k = pow(0.8, c->fpr[31] * 60.0);
    c->fpr[0] = (double)(float)k; c->fpr[12] = (double)(float)(1.0 - k);
    return false;
}
bool smooth_accel_time(CPUState* c) {
    const u32 car = (u32)c->gpr[29], now = r32(0x80303F60u);
    int k = 0;
    while (k < g_accn && g_acc[k].car != car) k++;
    if (k == g_accn) {
        if (g_accn < 16) g_accn++; else k = g_acck = (g_acck + 1) % 16;
        g_acc[k].car = car; g_acc[k].step = now - 1;
    }
    const u32 d = now - g_acc[k].step;
    g_acc[k].step = now; g_acc[k].n = d > 2 ? 2 : (int)d;
    u32 vi_get_hz(void);
    if (vi_get_hz() != 60 && !d) c->fpr[0] = 1e30;
    return false;
}
bool smooth_accel(CPUState* c) {
    u32 vi_get_hz(void);
    if (vi_get_hz() == 60) return false;
    for (int k = 0; k < g_accn; k++)
        if (g_acc[k].car == (u32)c->gpr[29] && g_acc[k].n > 0) {
            const int n = g_acc[k].n;
            c->fpr[11] = c->fpr[11] * c->fpr[31] * 60.0 / n;
            if (n == 2) { c->fpr[6] = c->fpr[6] * c->fpr[6]; c->fpr[7] = 1.0 - c->fpr[6]; }
        }
    return false;
}

/* A BOT'S DECISION DELAY (2026-12-29, the same check): the bots' update 0x8016AD48 (once a picture) adds 0.1 to bot +0x50 while
   a yes / no of its is wanted, takes 0.1 off while it is not, and changes its mind (+0x40) at over 0.65 / under 0.35: 50 - 120 ms
   at 60 pictures a second, 16 times quicker at 960. Hook 0x8016B160 (f13 = the 0.1): the picture's share of a 60th. */
bool smooth_bot_decide(CPUState* c) {
    u32 vi_get_hz(void);
    const u32 hz = vi_get_hz();
    if (hz != 60 && hz) c->fpr[13] = (double)(float)(c->fpr[13] * 60.0 / hz);
    return false;
}

/* NO LATE HIT SOUNDS (user 2026-12-27: "When getting hit by an item that causes a spin-out, a late bump voiceline
   sound is often played after"): a hit (0x800508B8) marks the thrower "my attack hit" and the one hit "I was hit"
   (racer +0x19C bits 1 / 2), and the racer's update (0x8004BC1C, f1 = the time step) starts that action - kind 2 / 1,
   its sound with it - as soon as the kart's animation lets it. In a spin-out (car +0x2A4 = 4) it does not, so the
   hurt line (the same recordings as a hard bump's) came right after the spin: 1.6 - 2.2 s after the hit, every time,
   on top of the line the spin itself starts with (the original game does it too). The action still plays; its sound
   does not when the kart was in a spin-out until a moment ago, or when the mark waited over 0.3 s.
   registry_patches.py 0x8004B704 asks. SNC_LATEVOICE=1: as before. */
static float g_since_spin[8] = {99, 99, 99, 99, 99, 99, 99, 99}, g_mark_age[8][2];
void smooth_late_reactions(CPUState* c) {                         /* 0x8004BC1C, each racer */
    const u32 r = (u32)c->gpr[3];
    if (!okp(r) || r32(r) != 0x802B05D0u) return;
    const u32 id = r32(r + 0xA90), v = r32(r + 0x19C), car = r32(r + 0xABC);
    if (id >= 8) return;
    m_own_fpu(c);
    const float dt = (float)c->fpr[1];
    if (okp(car) && r32(car + 0x2A4) == 4) g_since_spin[id] = 0;
    else if (g_since_spin[id] < 99) g_since_spin[id] += dt;
    for (int b = 0; b < 2; b++) g_mark_age[id][b] = v >> b & 1 ? g_mark_age[id][b] + dt : 0;
}
void smooth_spin_seen(u32 r, float dt) {                          /* netmgr.c, a joining player's PC, each racer: its game does not run 0x8004BC1C */
    if (!okp(r) || r32(r) != 0x802B05D0u) return;
    const u32 id = r32(r + 0xA90), car = r32(r + 0xABC);
    if (id >= 8) return;
    if (okp(car) && r32(car + 0x2A4) == 4) g_since_spin[id] = 0;
    else if (g_since_spin[id] < 99) g_since_spin[id] += dt;
}
int smooth_late_sound(u32 r, u32 kind) {                          /* an action's sound is about to start: 1 = no */
    static int off = -1; if (off < 0) off = getenv("SNC_LATEVOICE") != NULL;
    if (off || (kind != 1 && kind != 2) || !okp(r) || r32(r) != 0x802B05D0u) return 0;
    const u32 id = r32(r + 0xA90);
    if (id >= 8) return 0;
    const int no = g_mark_age[id][kind == 2 ? 0 : 1] > 0.3f || (kind == 1 && g_since_spin[id] < 0.5f);
    static int lg = -1; if (lg < 0) lg = getenv("SNC_SNDPLAY") != NULL;
    if (lg) fprintf(stderr, "latesound: racer %u kind %u: waited %.2f s, %.2f s since a spin-out: %s%c", id, kind, g_mark_age[id][kind == 2 ? 0 : 1], g_since_spin[id], no ? "silent" : "plays", 10);
    return no;
}

/* (tests) SNC_PICKLOG=1: the sound scripts' "one of n, not the last" pick (0x8007EB78, after the random draw):
   n, the draw, the list, its last, the random state - logged only */
bool smooth_picklog(CPUState* c) {
    static int on = -1; if (on < 0) on = getenv("SNC_PICKLOG") != NULL;
    if (!on) return false;
    u32 vi_fields32(void);
    const u32 n = (u32)c->gpr[30], lst = (u32)c->gpr[28];
    char b[64] = ""; int o = 0;
    for (u32 i = 0; i <= n && i < 12 && okp(lst + i); i++) o += snprintf(b + o, sizeof b - (size_t)o, "%u ", *ram(lst + i));
    extern u64 g_ax_lists;
    fprintf(stderr, "pick: lists %llu n %u draw %u list [%s] slot %d state %08X lr %08X%c", (unsigned long long)g_ax_lists, n, (u32)c->gpr[3], b, (int)(s32)c->gpr[26],
            r32(0x80303F88u), c->lr, 10);
    return false;
}

/* (tests) SNC_PICKLOG=1: sound state changes (0x8007FDCC: profile r3, old r5, new r6) */
bool smooth_statelog(CPUState* c) {
    static int on = -1; if (on < 0) on = getenv("SNC_PICKLOG") != NULL;
    if (!on) return false;
    extern u64 vi_fields(void);
    fprintf(stderr, "sndstate: field %llu profile %08X %d -> %d lr %08X%c", (unsigned long long)vi_fields(), (u32)c->gpr[3], (int)(s32)c->gpr[5], (int)(s32)c->gpr[6], c->lr, 10);
    return false;
}

/* VOICE LINES FOLLOW THEIR RACER (user 2026-12-11: "shrek's boost voice line can get left behind. Happens most on
   swamp" - also in the original game). A character's voice line (0x8007099C) is put at the kart's position once, when
   it starts (0x8006D7D8 -> 0x801EABF0, velocity zero), and nothing moves it after: the kart's engine / effect sounds
   are moved every frame (0x80049BEC, its 6 channels at kart +0xA38..), the voice is not. Driving fast (a boost: the
   line is 1-2 s long) the kart leaves its own line behind. At the end of 0x80049BEC (0x80049C7C, r31 = the kart)
   the kart's voice channel (the voice table *(r13-32440), slot kart +0xA90) gets the same move (0x8006F114: only
   while that channel still plays). SNC_VOICEFOLLOW=0: the original behaviour. Sound only (no game state). */
bool smooth_voice_follow(CPUState* c) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_VOICEFOLLOW"); on = !(e && e[0] == '0'); if (e && e[0] == '2') on = 2; }
    if (!on) return false;
    const u32 kart = (u32)c->gpr[31], sda = (u32)c->gpr[13];
    if (!okp(kart) || !r32(sda - 32436)) return false;          /* (voices not set up) */
    const u32 table = r32(sda - 32440), slot = r32(kart + 0xA90);
    if (!okp(table) || slot >= 64) return false;
    const u32 h = r32(table + 4 * slot);
    if (h == 0xFFFFFFFFu) return false;
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;   /* (a call with every register kept:
                                                                                       the player build has no tool.c) */
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = h; c->gpr[4] = kart;
    void m_call_guest(CPUState*, u32);
    m_call_guest(c, 0x8006F114u);
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
    if (on == 2) {                                               /* (tests) SNC_VOICEFOLLOW=2: log each move */
        extern u64 vi_fields(void);
        fprintf(stderr, "voicefollow: field %llu kart %08X slot %u channel %08X%c", (unsigned long long)vi_fields(), kart, slot, h, 10);
    }
    return false;
}

