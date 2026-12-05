/* Netplay design experiments (PC_PORT_PLAN.md phase 7, "views"). Only the debug build's patches call these
   (trial/netx_dbg.txt); they answer whether the game's LOGIC depends on what is rendered and on timing, and they
   try out a full-screen view for one player of a split-screen game.

   SNC_NETDT=<seconds | 0xBITS> : the main loop's measured frame time (stored at 0x800B4F50: OSGetTick difference
                                  as seconds) is replaced by this constant
   SNC_DTLOG=path               : one line per frame: frame, VI field, measured dt (float bits, value), guest cycles
   SNC_PRESS_FRAMES=1 | <field> : the SNC_PRESS script is read by frame instead of by video field (below); a
                                  number > 1 is the script field of the first pass (else: the field it falls in,
                                  which moves when the frame that was running at the savestate takes longer)
   SNC_VIEWMASK=<hex>           : the frame function's view loop (0x8002E0B8, one pass per racer slot with a view)
                                  only draws the slots in the mask (bit i = loop index i); 0 = no 3D view at all
   SNC_VIEWFULL=1               : a drawn view gets the full-screen rectangle. Display manager ([0x80303F0C + 24]):
                                  records of 52 bytes at +8 (+0 camera, +4 rect x, y, w, h, 2 more words); view 0 is
                                  the full-screen 2D view, players' views are 1..n ([player + 2512]). The game takes
                                  the viewport (0x800825E0) and the camera's aspect (0x80082454) from the record
                                  every frame, so rewriting the rect is enough. Also skips the black quarter the
                                  game draws in 3-player games (0x8002E380). */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u32 rd32(u32 a) { const u8* p = ram_at(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void wr32(u32 a, u32 v) { u8* p = ram_at(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static bool okp(u32 p) { return p >= 0x80000000u && p < 0x80000000u + SNC_GAME_RAM - 64u; }

static bool g_init, g_dt_on, g_full;
static u32 g_dt_bits;
static long g_mask = -1;
static FILE* g_dtlog;
static u64 g_frames, g_base_field, g_script_time;
static bool g_by_frame;

static void init(void) {
    if (g_init) return;
    g_init = true;
    const char* e = getenv("SNC_NETDT");
    if (e && *e) {
        if (e[0] == '0' && (e[1] == 'x' || e[1] == 'X')) g_dt_bits = (u32)strtoul(e, NULL, 16);
        else { float f = (float)atof(e); memcpy(&g_dt_bits, &f, 4); }
        g_dt_on = true;
    }
    if ((e = getenv("SNC_DTLOG")) && *e) g_dtlog = fopen(e, "w");
    if ((e = getenv("SNC_VIEWMASK")) && *e) g_mask = strtol(e, NULL, 16);
    g_full = (e = getenv("SNC_VIEWFULL")) && *e && strcmp(e, "0");
    g_by_frame = (e = getenv("SNC_PRESS_FRAMES")) && *e && strcmp(e, "0");
    if (g_by_frame && atoll(e) > 1) g_base_field = (u64)atoll(e);   /* the first pass's script field, given */
}

/* 0x800B4F50 (post): the frame time the main loop just stored; returns the one to use */
u32 snc_netx_dt(u32 bits) {
    init();
    if (g_dtlog) {
        float f;
        memcpy(&f, &bits, 4);
        fprintf(g_dtlog, "%llu %llu %08X %.9g %llu\n", (unsigned long long)g_frames, (unsigned long long)vi_fields(),
                bits, (double)f, (unsigned long long)g_m.cycles);
    }
    if (g_by_frame) {
        /* scripted input by FRAME: the pad state of the main loop's n-th pass is the script's value at field
           (first pass's field + n), latched right here - whatever the frame's timing against the video fields */
        if (!g_frames && !g_base_field) g_base_field = vi_fields();
        g_script_time = g_base_field + g_frames;
        void si_poll(void);
        si_poll();
    }
    g_frames++;
    return g_dt_on ? g_dt_bits : bits;
}

/* input.c pad_raw: the time the SNC_PRESS script is read at (SNC_PRESS_FRAMES=1: by frame, see above) */
u64 snc_netx_script_time(u64 field) { init(); return g_by_frame && g_script_time ? g_script_time : field; }

/* 0x8002E0B8 (post): the view loop just loaded the slot's player; returns it, or 0 = the game skips the view */
u32 snc_netx_view(u32 index, u32 player, u32 disp) {
    init();
    if (!player) return 0;
    if (g_mask >= 0 && !(g_mask >> index & 1)) return 0;
    if (g_full && okp(disp) && okp(player)) {
        u32 view = rd32(player + 2512);
        if (view >= 1 && view < 8) {
            u32 src = disp + 8 + 4, dst = disp + 8 + 52 * view + 4;
            for (int i = 0; i < 6; i++) wr32(dst + 4 * i, rd32(src + 4 * i));
        }
    }
    return player;
}

int snc_netx_full(void) { init(); return g_full; }

/* SNC_RNGSWAP=1: the view loop gets its OWN random number states (patches at its entry 0x8002E098 and exit
   0x8002E344): the game's streams (LCG 0x800AFA6C states + the C library's rand) are saved at the entry and put
   back at the exit, the loop runs on a private set kept here. The drawing code consumes random numbers from the
   same streams as the game logic (measured: stream 0x80303F84 every frame, the others now and then), so what is
   drawn would otherwise change the logic's random sequence. */
void snc_netx_loop(int leaving) {
    static const u32 RNG[6] = {0x80303F80u, 0x80303F84u, 0x80303F88u, 0x803EE020u, 0x803EE03Cu, 0x803EE0CCu};
    static u32 logic[8], render[8];
    static bool have, on_init, on;
    if (!on_init) { const char* e = getenv("SNC_RNGSWAP"); on = e && *e && strcmp(e, "0"); on_init = true; }
    if (!on) return;
    u32 a[8], reent = rd32(0x803EDC10u);
    int n = 6;
    for (int i = 0; i < 6; i++) a[i] = RNG[i];
    if (okp(reent)) { a[6] = reent + 88; a[7] = reent + 92; n = 8; }
    for (int i = 0; i < n; i++) {
        if (!leaving) { logic[i] = rd32(a[i]); if (have) wr32(a[i], render[i]); }
        else { render[i] = rd32(a[i]); wr32(a[i], logic[i]); }
    }
    if (leaving) have = true;
}

/* SNC_DRAWMASK=<hex> (debug build with trial/dolrecomp_dbg_hooks.txt: hooks at the entries of the two drawing
   calls of a view, world 0x8007319C(world, view, dt) and characters / effects 0x80079ECC(obj, x, renderer, view)):
   bit (view - 1) clear = that view's drawing calls return at once, while the rest of the view loop's body (camera,
   the player's controls, per-frame updates) still runs. 0 = no view is drawn. */
bool snc_netx_draw(CPUState* c, u32 addr) {
    static long mask = -2, skip = 3;       /* SNC_DRAWSKIP: 1 = only the world call, 2 = only characters / effects */
    if (mask == -2) {
        const char* e = getenv("SNC_DRAWMASK");
        mask = e && *e ? strtol(e, NULL, 16) : -1;
        if ((e = getenv("SNC_DRAWSKIP")) && *e) skip = strtol(e, NULL, 16);
    }
    /* skip bits: 1 = the whole world call 0x8007319C (visibility 0x8014DE88 + list drawing 0x8014DFB0),
       2 = characters / effects 0x80079ECC, 4 = only the world's list drawing 0x8014DFB0(scene, renderer, view) */
    long bit = addr == 0x8007319Cu ? 1 : addr == 0x80079ECCu ? 2 : 4;
    if (mask < 0 || !(skip & bit)) return false;
    u32 view = (u32)c->gpr[addr == 0x8007319Cu ? 4 : addr == 0x80079ECCu ? 6 : 5];
    if (view >= 1 && view <= 8 && (mask >> (view - 1) & 1)) return false;
    c->pc = c->lr;
    return true;
}

/* SNC_STEPDUMP=<step>:<path>[,<step>:<path>...]: the whole game RAM right after that physics step (called from
   input.c snc_steplog with the step's number) - to find WHAT differs between two runs before the karts do */
void snc_netx_step(u64 n) {
    static int on = -1;
    static u64 steps[8];
    static char paths[8][260];
    static int cnt;
    if (on < 0) {
        const char* e = getenv("SNC_STEPDUMP");
        on = e && *e;
        while (on && e && *e && cnt < 8) {
            steps[cnt] = strtoull(e, NULL, 10);
            const char* c = strchr(e, ':');
            if (!c) break;
            const char* end = strchr(c + 1, ',');
            size_t len = end ? (size_t)(end - c - 1) : strlen(c + 1);
            if (len > 259) len = 259;
            memcpy(paths[cnt], c + 1, len);
            paths[cnt][len] = 0;
            cnt++;
            e = end ? end + 1 : NULL;
        }
    }
    if (!on) return;
    for (int i = 0; i < cnt; i++)
        if (steps[i] == n) {
            FILE* f = fopen(paths[i], "wb");
            if (f) { fwrite(ram_at(0x80000000u), 1, SNC_GAME_RAM, f); fclose(f); }
        }
}

/* ---- G2 study (speed plan: native per-atomic draw path): which paths the per-object draw 0x80146438(renderer,
   entity) takes. SNC_G2PROBE=1: tallies per (atomic render callback, pipeline node body, the node's 4 callbacks,
   geometry flags & 0x40, entity flag byte & 0x30, frame flag & 1), printed at exit. ---- */
typedef struct { u32 k[8]; u64 n; } G2Row;
static G2Row g_g2[256];
static int g_g2n, g_g2on = -1;
static u64 g_g2tot;
static void g2_report(void) {
    fprintf(stderr, "G2 probe: %llu calls of 0x80146438, %d paths\n", (unsigned long long)g_g2tot, g_g2n);
    for (int pass = 0; pass < 24; pass++) {
        int b = -1;
        for (int i = 0; i < g_g2n; i++) if (g_g2[i].n && (b < 0 || g_g2[i].n > g_g2[b].n)) b = i;
        if (b < 0) break;
        G2Row* r = &g_g2[b];
        fprintf(stderr, "  %6.2f%%  rcb %08X body %08X inst %08X reinst %08X light %08X render %08X  gflag40 %u ent30 %02X frame1 %u\n",
                100.0 * r->n / g_g2tot, r->k[0], r->k[1], r->k[2], r->k[3], r->k[4], r->k[5], r->k[6] >> 8, r->k[6] & 0xFF, r->k[7]);
        r->n = 0;
    }
}
void snc_g2probe(CPUState* c) {
    if (g_g2on < 0) { const char* e = getenv("SNC_G2PROBE"); g_g2on = e && *e == '1'; if (g_g2on) atexit(g2_report); }
    if (!g_g2on) return;
    u32 ent = (u32)c->gpr[4], k[8] = {0};
    g_g2tot++;
    if (okp(ent)) {
        u32 at = rd32(ent + 40), fr = rd32(ent + 44);
        k[6] = (u32)(rd32(ent) >> 16 & 0x30);                          /* byte +1 */
        if (okp(fr)) k[7] = (rd32(fr + 36) >> 16) & 1;                  /* u16 +36 */
        if (okp(at)) {
            k[0] = rd32(at + 72);
            u32 g = rd32(at + 24);
            if (okp(g)) k[6] |= (rd32(g + 8) & 0x40) << 2;
            u32 pipe = rd32(at + 108);
            if (!pipe) { u32 eng = rd32((u32)c->gpr[13] - 27324u), off = rd32((u32)c->gpr[13] - 27104u); if (okp(eng)) pipe = rd32(eng + off + 60); }
            if (okp(pipe)) {
                u32 node = rd32(pipe + 8);
                if (okp(node)) {
                    u32 def = rd32(node);
                    if (okp(def)) k[1] = rd32(def + 4);
                    u32 cb = rd32(node + 20);
                    if (okp(cb)) for (int i = 0; i < 4; i++) k[2 + i] = rd32(cb + 4 * i);
                }
            }
        } else k[0] = 0xFFFFFFFFu;
    }
    int i;
    for (i = 0; i < g_g2n; i++) if (!memcmp(g_g2[i].k, k, sizeof k)) break;
    if (i == g_g2n) { if (g_g2n == 256) return; memcpy(g_g2[g_g2n++].k, k, sizeof k); }
    g_g2[i].n++;
}

/* SNC_RNGTRACE=path (own-view study, 7.7b): every call of the game's LCG 0x800AFA6C(stream r3) on stream
   0x80303F84: tick, the state before, the return addresses of 3 levels (LR, then the back chain) */
void snc_netx_rng(CPUState* c) {
    static FILE* f;
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_RNGTRACE"); on = e && *e && (f = fopen(e, "w")) != NULL; }
    if (!on || (u32)c->gpr[3] != 0x80303F84u) return;
    u64 net_tick_now(void);
    u32 sp = (u32)c->gpr[1], l1 = 0, l2 = 0;
    if (okp(sp)) { u32 p = rd32(sp); if (okp(p)) { l1 = rd32(p + 4); u32 q = rd32(p); if (okp(q)) l2 = rd32(q + 4); } }
    bool snc_view_in_draw(void);
    fprintf(f, "%llu %08X %08X %08X %08X %d\n", (unsigned long long)net_tick_now(), rd32(0x80303F84u), (u32)c->lr, l1, l2,
            snc_view_in_draw());
}
