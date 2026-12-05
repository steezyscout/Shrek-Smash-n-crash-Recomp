/* Own full screen per player (PC_PORT_PLAN.md 7.7 stage 1; netcode step 5). The game keeps running its split-screen
   multiplayer frame (every player's view is computed: the machine stays the same on every PC), but:
   - at the view loop's head (0x8002E0B8) each player's view gets the FULL-screen rectangle (the display manager's
     view records: + 4 rect; the game takes viewport and camera aspect from there every frame), the split-screen
     quality cuts are undone (far clip factor [game + 240] 0.75 -> 1, detail factor [0x80303F7C] 0.5 -> 1) and the
     3-player game's clear of the unused quarter (0x8002E380) is skipped;
   - a BP 0x7F marker in the GX stream (written through the gather pipe, so in exact stream order, and the same on
     every PC) says which view the following commands draw: (views << 8) | view, view 0 = everything outside the
     loop (the 2D pass with the HUD comes after it);
   - this PC's renderer draws only ITS player's view (gfx_queue.c: the other views' draws, replays and EFB copies are
     dropped, their state changes followed - as no-draw ticks do) and maps the 2D pass's HUD: pieces inside its
     player's split rectangle are moved to the whole screen, pieces inside another player's are dropped (gfx_gl.c).
   On by itself in a network session (net.c: player k shows view k + 1; SNC_VIEWS=split keeps split screen).
   Switches (tests / local split screen): SNC_VIEWS=full; SNC_VIEWLOCAL=<view 1..4> (default 1); F6 in the window
   cycles the view shown. These patches change the game's machine state (rectangles, quality, markers): in a
   session every PC runs them alike (contract). */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);

static int g_full = -1;
volatile int g_view_local = 1;                 /* the view this PC shows (gfx_queue.c / gfx_gl.c read it) */
static u32 g_views;                            /* views in this frame (players with one) */

static u32 rd32(u32 a) { const u8* p = ram_at(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void wr32(u32 a, u32 v) { u8* p = ram_at(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static bool okp(u32 p) { return p >= 0x80000000u && p < 0x80000000u + SNC_GAME_RAM - 64u; }

/* online.c / net.c: a session started inside a running game (the lobby) - own view only, this player's view; the
   previous mode comes back when it ends */
static int g_full_saved = -2, g_local_saved;
int snc_view_full(void);
void views_session_begin(int me) {
    snc_view_full();
    if (g_full_saved == -2) { g_full_saved = g_full; g_local_saved = g_view_local; }
    g_full = 2;
    g_view_local = me + 1;
    fprintf(stderr, "views: session, own view only, showing view %d%c", g_view_local, 10);
}
void views_session_end(void) {
    if (g_full_saved == -2) return;
    g_full = g_full_saved; g_view_local = g_local_saved; g_full_saved = -2;
}
int snc_view_full(void) {
    if (g_full < 0) {
        const char* e = getenv("SNC_VIEWS");
        g_full = e && !strcmp(e, "full") ? 1 : e && !strcmp(e, "own") ? 2 : 0;
        int net_session_me(void);
        int me = net_session_me();
        if (me >= 0 && !(e && !strcmp(e, "split"))) {   /* sessions: own view only, or full with SNC_VIEWS=full */
            g_full = e && !strcmp(e, "full") ? 1 : 2;
            g_view_local = me + 1;
        }
        if ((e = getenv("SNC_VIEWLOCAL")) && *e) g_view_local = atoi(e);
        if (g_full) fprintf(stderr, "views: own full screen, showing view %d\n", g_view_local);
    }
#ifdef SNC_NETX_STUDY
    { int snc_netx_full(void); if (snc_netx_full()) return 1; }
#endif
    return g_full;
}

/* F6 (harness.c): the next view */
void snc_view_cycle(void) {
    if (!snc_view_full()) return;
    g_view_local = g_view_local % (g_views ? (int)g_views : 4) + 1;
    fprintf(stderr, "views: showing view %d\n", g_view_local);
}

static void marker(CPUState* c, u32 views, u32 view) {
    snc_gx_gather8(c, 0x61u);
    snc_gx_gather32(c, (0x7Fu << 24) | (views & 0xFFu) << 8 | (view & 0xFFu));
}

/* patch 0x8002E0B8 (post: r30 = the slot's player): returns the player (0 = the game skips the slot) */
u32 snc_view_loop(CPUState* c, u32 index, u32 player, u32 disp, u32 game) {
#ifdef SNC_NETX_STUDY
    { u32 snc_netx_view(u32, u32, u32); player = snc_netx_view(index, player, disp); }
#endif
    if (!snc_view_full() || !player || !okp(player) || !okp(disp)) return player;
    if (index == 0 && okp(game)) {
        /* once per frame: how many views, the split-screen quality cuts undone */
        u32 n = rd32(game + 608), v = 0;
        for (u32 i = 0; i < n && i < 8; i++) {
            u32 p = rd32(game + 616 + 4 * i);
            if (okp(p)) { u32 w = rd32(p + 2512); if (w >= 1 && w < 8) v++; }
        }
        g_views = v;
        if (v > 1) {
            wr32(game + 240, 0x3F800000u);                    /* far clip factor 1.0 */
            wr32(0x80303F7Cu, 0x3F800000u);                   /* detail factor 1.0 */
        }
    }
    u32 view = rd32(player + 2512);
    if (view < 1 || view >= 8) return player;
    {   /* debug SNC_CAMLOG=1: the player's camera object and its FOV word (+288), every 60th frame */
        static int on = -1; static u32 k;
        if (on < 0) on = getenv("SNC_CAMLOG") != NULL;
        if (on && (k++ % 240) < 4) {
            u32 cam = rd32(player + 2840);
            union { u32 u; float f; } a, b2;
            a.u = okp(cam) ? rd32(cam + 288) : 0; b2.u = okp(cam) ? rd32(cam + 284) : 0;
            fprintf(stderr, "camlog: view %u/%u player %08X cam %08X class %08X +284 %.3f +288 %.3f\n", view, g_views, player, cam,
                    okp(cam) ? rd32(cam) : 0, b2.f, a.f);
        }
    }
    u32 src = disp + 8 + 4, dst = disp + 8 + 52 * view + 4;   /* view 0's rectangle: the whole screen */
    for (int i = 0; i < 6; i++) wr32(dst + 4 * i, rd32(src + 4 * i));
    marker(c, g_views, view);
    return player;
}

/* patch 0x8002E344 (pre: the loop's exit): the 2D pass and the rest are view 0 */
void snc_view_exit(CPUState* c) {
#ifdef SNC_NETX_STUDY
    { void snc_netx_loop(int); snc_netx_loop(1); }
#endif
    if (snc_view_full()) marker(c, g_views, 0);
}

/* OWN VIEW ONLY (7.7b, SNC_VIEWS=own): the other players' views still get their camera and visibility pass, but
   their list drawing 0x8014DFB0(scene, renderer, view r5) and characters / effects 0x80079ECC(obj, x, renderer,
   view r6) are skipped (hooks, machine.c). The PCs are then no longer one machine bit for bit: only the game
   logic must agree (PC_PORT_PLAN 7.7b). */
static u64 st_skipped, st_swapped;
/* Debug modes on the drawing calls (their return address is pointed at DRAW_RET, machine.c m_run hands that to
   snc_view_draw_ret): SNC_VIEWSWAP=1 swaps a private copy of the LCG stream 0x80303F84 in around this PC's drawing
   (an early idea: the drawing calls themselves roll no random numbers, see snc_view_rng); SNC_KARTWATCH=1 reports
   kart data a drawing call changed; SNC_VIEWUNDO (below) undoes what other views' world drawing wrote. */
#define RNG_DRAW 0x80303F84u
#define DRAW_RET 0x80000108u           /* the drawing call returns here (in the reset vector: never executed) and
                                          machine.c m_run hands it to snc_view_draw_ret */
static u32 g_rng_draw = 0x12345678u, g_rng_logic, g_draw_ret;
static bool g_in_draw;
static int g_skipmask = -1, g_swap;   /* SNC_VIEWSKIP bits: 1 list drawing, 2 characters / effects; SNC_VIEWSWAP=1 */
static void kartwatch(bool after);
static u32 g_kw_addr;
/* LISTS: another view's world drawing runs, but chosen lists inside it are skipped (SNC_VIEWLISTSKIP = bit mask
   of list numbers: the world drawing 0x8014DFB0 draws lists 3, 4 (0x8014D92C), 10 (0x8014DA20), 8, 9, 7, 12, 11
   (0x8014DC64), 6, 5, before them one object 0x801463B4 = bit 13). */
static int g_listmask = -1;
static bool g_other_world;
static u64 st_lists_skipped;
static u32 g_list_cur;                 /* the list the other view's world drawing is in */
static bool obj_stamp_on(void);
static bool lists_begin(CPUState* c) {
    if (g_listmask < 0) { const char* e = getenv("SNC_VIEWLISTSKIP"); g_listmask = e && *e ? (int)strtol(e, NULL, 0) : 0; }
    if ((!g_listmask && !obj_stamp_on()) || g_in_draw) return false;
    g_draw_ret = (u32)c->lr;
    c->lr = DRAW_RET;
    g_in_draw = true;
    g_other_world = true;
    return true;
}
bool snc_view_list(CPUState* c, u32 a) {
    if (!g_other_world) return false;
    u32 list = a == 0x801463B4u ? 13u : (u32)c->gpr[5];
    g_list_cur = list;
    if (list > 13 || !(g_listmask >> list & 1)) return false;
    st_lists_skipped++;
    c->pc = c->lr;
    return true;
}
/* SNC_VIEWUNDO=<lo>-<hi>[,<lo>-<hi>...] (hex guest addresses; "none" = keep nothing): another view's world list
   drawing RUNS, and afterwards every guest RAM page it wrote is put back as it was before - except pages inside the
   given KEEP ranges and the GX FIFO. Bisecting the keep ranges finds the pages whose contents the logic needs
   (the first difference of own-view runs with that drawing skipped). Write watch on guest RAM (guest.c) gives the
   pages; a full copy of the game's RAM is taken before each such call (slow: tests only). */
static int g_undo_on = -1;
static u32 g_keep_lo[16], g_keep_hi[16];
static int g_nkeep;
static u8* g_undo_snap;
static bool g_undo_pending;
static u64 st_undo_pages, st_undo_kept;
extern __declspec(dllimport) unsigned __stdcall GetWriteWatch(unsigned long, void*, size_t, void**, uintptr_t*, unsigned long*);
extern __declspec(dllimport) unsigned __stdcall ResetWriteWatch(void*, size_t);
static bool undo_begin(CPUState* c) {
    if (g_undo_on < 0) {
        const char* e = getenv("SNC_VIEWUNDO");
        g_undo_on = e && *e;
        if (g_undo_on && strcmp(e, "none")) {
            const char* q = e;
            while (*q && g_nkeep < 16) {
                g_keep_lo[g_nkeep] = (u32)strtoul(q, (char**)&q, 16);
                if (*q == '-') q++;
                g_keep_hi[g_nkeep] = (u32)strtoul(q, (char**)&q, 16);
                g_nkeep++;
                if (*q == ',') q++; else break;
            }
        }
        if (g_undo_on) { g_undo_snap = (u8*)malloc(SNC_GAME_RAM); fprintf(stderr, "views: undo test, %d keep ranges\n", g_nkeep); }
    }
    if (!g_undo_on || g_in_draw) return false;
    memcpy(g_undo_snap, ram_at(0x80000000u), SNC_GAME_RAM);
    ResetWriteWatch(ram_at(0x80000000u), SNC_GAME_RAM);
    g_draw_ret = (u32)c->lr;
    c->lr = DRAW_RET;
    g_in_draw = true;
    g_undo_pending = true;
    return true;
}
static void undo_end(void) {
    static void* pg[0x03000000u / 4096];                        /* (up to 48 MB of game RAM) */
    uintptr_t n = SNC_GAME_RAM / 4096;
    unsigned long gran = 4096;
    u8* ram = ram_at(0x80000000u);
    if (GetWriteWatch(0, ram, SNC_GAME_RAM, pg, &n, &gran) != 0) return;
    u32 fifo_lo = 0x80000000u | gx_pi_read(0x0C), fifo_hi = 0x80000000u | gx_pi_read(0x10);   /* PI CPU FIFO */
    for (uintptr_t i = 0; i < n; i++) {
        u32 off = (u32)((u8*)pg[i] - ram), a = 0x80000000u + off;
        if (a + 4096 > fifo_lo && a < fifo_hi) continue;          /* the GX FIFO: the stream, kept */
        bool keep = false;
        for (int k = 0; k < g_nkeep; k++) if (a + 4096 > g_keep_lo[k] && a < g_keep_hi[k]) keep = true;
        if (keep) { st_undo_kept++; continue; }
        memcpy(ram + off, g_undo_snap + off, 4096);
        st_undo_pages++;
    }
}
bool snc_view_skip(CPUState* c, u32 a) {
    if (snc_view_full() != 2 || g_in_draw) return false;
    if (g_skipmask < 0) {
        const char* e = getenv("SNC_VIEWSKIP");
        g_skipmask = e && *e ? atoi(e) : 2;
        g_swap = (e = getenv("SNC_VIEWSWAP")) && *e == '1';
    }
    u32 view = (u32)c->gpr[a == 0x8014DFB0u ? 5 : 6];
    if (view < 1 || view >= 8) return false;
    bool net_rerunning(void);
    /* re-runs used to skip this PC's characters / effects pass too: the effects the game asked for in those ticks
       then all came out in the first drawn frame (a one-frame burst = the "bright flashes" in sessions). SNC_VIEWSKIP
       bit 4 brings the old way back (tests) */
    bool rerun_skip = a == 0x80079ECCu && (g_skipmask & 4) && net_rerunning();
    /* a frame with ONE view (menus, loading screens, the race's intro): that view is every PC's own - the client
       (local view 2) skipped the menus' whole 3D scene ("a void with glitchy textures") */
    const int local = g_views > 1 ? g_view_local : (int)view;
    if ((int)view != local && a == 0x8014DFB0u && undo_begin(c)) return false;
    if ((int)view != local && a == 0x8014DFB0u && lists_begin(c)) return false;   /* (not this PC's view in re-runs: see obj_stamp) */
    if ((int)view != local || rerun_skip) {
        if (!(g_skipmask & (a == 0x8014DFB0u ? 1 : 2))) return false;
        st_skipped++;
        c->pc = c->lr;
        return true;
    }
    if (!g_swap) return false;
    /* this PC's view: it runs in place (it may wait for the GPU, other threads may run meanwhile), with the private
       stream in; its return address goes to DRAW_RET */
    g_draw_ret = (u32)c->lr;
    c->lr = DRAW_RET;
    g_kw_addr = a;
    kartwatch(false);
    g_rng_logic = rd32(RNG_DRAW);
    wr32(RNG_DRAW, g_rng_draw);
    g_in_draw = true;
    st_swapped++;
    return false;
}
/* debug SNC_KARTWATCH=1 (with SNC_VIEWSWAP=1: the drawing calls return through DRAW_RET): did a drawing call
   change the karts' data? (6 racer structs of 0x980 bytes) */
static u8 g_kw[0x980 * 8];
static u32 g_kw_k0, g_kw_addr;
static int g_kw_on = -1;
static void kartwatch(bool after) {
    if (g_kw_on < 0) { const char* e = getenv("SNC_KARTWATCH"); g_kw_on = e && *e == '1'; }
    if (!g_kw_on) return;
    u32 base = rd32(0x802B8980u), k0 = okp(base) ? rd32(base + 0xE8) : 0;
    if (!okp(k0)) return;
    if (!after) { memcpy(g_kw, ram_at(k0), sizeof g_kw); g_kw_k0 = k0; return; }
    if (k0 != g_kw_k0) return;
    static int shown;
    const u8* now = ram_at(k0);
    for (u32 i = 0; i < sizeof g_kw && shown < 40; i += 4)
        if (memcmp(now + i, g_kw + i, 4)) {
            fprintf(stderr, "KARTWATCH draw %08X changed racer %u +0x%03X: %08X -> %08X%c", g_kw_addr, i / 0x980u, i % 0x980u,
                    (u32)g_kw[i] << 24 | (u32)g_kw[i + 1] << 16 | (u32)g_kw[i + 2] << 8 | g_kw[i + 3], rd32(k0 + i), 10);
            shown++;
        }
}
void snc_view_draw_ret(CPUState* c) {
    if (g_other_world) {
        g_other_world = false;
        g_in_draw = false;
        c->pc = g_draw_ret;
        return;
    }
    if (g_undo_pending) {
        undo_end();
        g_undo_pending = false;
        g_in_draw = false;
        c->pc = g_draw_ret;
        return;
    }
    kartwatch(true);
    g_rng_draw = rd32(RNG_DRAW);
    wr32(RNG_DRAW, g_rng_logic);
    g_in_draw = false;
    c->pc = g_draw_ret;
}
/* debug (netx.c random trace): inside this PC's drawing call (the private stream is in) */
bool snc_view_in_draw(void) { return g_in_draw; }

/* RANDOM NUMBERS SPLIT (own view only; the user's idea, 2026-11-21): the game's LCG 0x800AFA6C(stream r3) is one
   function, and its stream 0x80303F84 serves both the logic and the EFFECTS system (particles: 0x80074000 ..
   0x8007A400, updated once a frame by 0x80079D40 and created by the characters / effects pass). Effects roll it
   for every live effect, and which effects live depends on what a PC draws - so a call from the effects code (the
   return address or one of the two callers above it in that range) gets a VISUAL stream of its own, kept per PC
   and never compared; every other call keeps the game's stream, which then only moves for the logic.
   (The trace: trial/net own-view study, 35 call sites on that stream in a race, all of them effects.) */
static u32 g_rng_visual = 0x2545F491u;
static u64 st_rng_visual;
static bool fx_addr(u32 a) { return a >= 0x80074000u && a < 0x8007A400u; }
bool snc_view_rng(CPUState* c) {
    if (snc_view_full() != 2 || (u32)c->gpr[3] != RNG_DRAW) return false;
    u32 sp = (u32)c->gpr[1], l1 = 0, l2 = 0;
    if (okp(sp)) { u32 p = rd32(sp); if (okp(p)) { l1 = rd32(p + 4); u32 q = rd32(p); if (okp(q)) l2 = rd32(q + 4); } }
    if (!fx_addr((u32)c->lr) && !fx_addr(l1) && !fx_addr(l2)) return false;
    /* the LCG itself (0x800AFA6C: x = x * 0x19660D + 0x3C6EF35F, returned in r3; r0 / r9 as it leaves them) */
    g_rng_visual = g_rng_visual * 0x19660Du + 0x3C6EF35Fu;
    c->gpr[0] = 0x19660Du;
    c->gpr[9] = g_rng_visual;
    c->gpr[3] = g_rng_visual;
    st_rng_visual++;
    c->pc = c->lr;
    return true;
}

/* net.c: own view only is on (the PCs agree in their game LOGIC, not bit for bit: a logic digest is compared) */
bool snc_views_own(void) { return snc_view_full() == 2; }
/* the LOGIC DIGEST (own view only): every racer's physics state (the words tools/kartcmp.py compares: matrix +
   position +0x60, +0x1F0, +0x210, +0x220, brake +0x5BC, wheel rays +0x340, grounded +0x570, air timer +0x590),
   the game's random states and its update counter - what all PCs must have alike. */
u64 snc_logic_digest(void) {
    u64 h = 0x9E3779B97F4A7C15ull;
    #define MIX(v) (h = (h ^ (u64)(v)) * 0x100000001B3ull, h ^= h >> 29)
    MIX(rd32(0x803EE16Cu));
    static const u32 rng[] = {0x80303F80u, 0x80303F84u, 0x80303F88u, 0x803EE020u, 0x803EE03Cu, 0x803EE0CCu};
    for (int i = 0; i < 6; i++) MIX(rd32(rng[i]));
    u32 reent = rd32(0x803EDC10u);
    MIX(okp(reent) ? rd32(reent + 88) : 0u);
    u32 base = rd32(0x802B8980u), k0 = okp(base) ? rd32(base + 0xE8) : 0;
    if (okp(k0) && rd32(k0 + 4) == 0x80344510u) {
        static const u16 offs[][2] = {{0x60, 16}, {0x1F0, 4}, {0x210, 4}, {0x220, 4}, {0x5BC, 3}, {0x340, 96}, {0x570, 1}, {0x590, 1}};
        for (u32 n = 0; n < 8; n++) {
            u32 k = k0 + 0x980u * n;
            if (rd32(k + 4) != 0x80344510u) break;
            for (int i = 0; i < 8; i++)
                for (u32 w = 0; w < offs[i][1]; w++) MIX(rd32(k + offs[i][0] + 4 * w));
        }
    }
    #undef MIX
    return h;
}

/* OBJECTS (bisect aid): SNC_VIEWOBJKEEP=<lo>-<hi>[,...] (hex entity addresses; "none"): in another view's world
   list 3 every per-object draw 0x80146438(renderer, entity r4) is skipped except entities in the given ranges.
   Needs SNC_VIEWLISTSKIP set to something without bit 3 (e.g. 0x2000) so the world drawing runs list by list. */
static int g_objkeep_on = -1, g_nobjkeep;
static u32 g_objkeep_lo[16], g_objkeep_hi[16];
static u64 st_obj_skipped;
/* STAMP: the per-object draw 0x80146438(renderer r3, entity r4) stamps the renderer's frame counter [r3+48] into
   the entity (+20) and into its frame ([r4+44] + 44) before drawing; game logic reads that stamp ("seen this
   frame": race3p spawns a physics body from it), so another view's world drawing must keep it. SNC_VIEWOBJ=stamp:
   in another view's world every per-object draw does only the stamp (any list). Default in own-view mode;
   SNC_VIEWOBJ=draw draws them in full again. NOT this PC's own view in re-runs (tried 2026-11-22: every frame
   after a rollback drew the world WHITE - a rollback does not restore the GPU-side state and the renderer's /
   RenderWare's state caches; the re-run's own draws are what bring them back in step). */
static int g_obj_stamp = -1;
static u64 st_obj_stamped;
static bool obj_stamp_on(void) {
    if (g_obj_stamp < 0) { const char* e = getenv("SNC_VIEWOBJ"); g_obj_stamp = !(e && !strcmp(e, "draw")); }
    return g_obj_stamp;
}
static bool obj_stamp(CPUState* c) {
    if (!obj_stamp_on()) return false;
    u32 r = (u32)c->gpr[3], ent = (u32)c->gpr[4];
    if (okp(r) && okp(ent)) {
        u32 n = rd32(r + 48), fr = rd32(ent + 44);
        if (okp(fr)) wr32(fr + 44, n);
        wr32(ent + 20, n);
    }
    st_obj_stamped++;
    c->pc = c->lr;
    return true;
}
bool snc_view_obj(CPUState* c) {
    if (!g_other_world) return false;
    if (obj_stamp(c)) return true;
    if (g_list_cur != 3) return false;
    if (g_objkeep_on < 0) {
        const char* e = getenv("SNC_VIEWOBJKEEP");
        g_objkeep_on = e && *e;
        if (g_objkeep_on && strcmp(e, "none")) {
            const char* q = e;
            while (*q && g_nobjkeep < 16) {
                g_objkeep_lo[g_nobjkeep] = (u32)strtoul(q, (char**)&q, 16);
                if (*q == '-') q++;
                g_objkeep_hi[g_nobjkeep] = (u32)strtoul(q, (char**)&q, 16);
                g_nobjkeep++;
                if (*q == ',') q++; else break;
            }
        }
    }
    u32 ent = (u32)c->gpr[4];
    {   /* SNC_VIEWOBJLOG=<lo>-<hi>: print each distinct entity in the range once, with its atomic and callback */
        static int on = -1; static u32 lo, hi, seen[64]; static int ns;
        if (on < 0) { const char* e = getenv("SNC_VIEWOBJLOG"); on = e && *e;
                      if (on) { char* q; lo = (u32)strtoul(e, &q, 16); hi = (u32)strtoul(q + 1, NULL, 16); } }
        if (on && ent >= lo && ent < hi) {
            int k = 0; while (k < ns && seen[k] != ent) k++;
            if (k == ns && ns < 64) {
                seen[ns++] = ent;
                u32 at = rd32(ent + 40), fr = rd32(ent + 44);
                fprintf(stderr, "objlog: ent %08X flags %08X atomic %08X frame %08X cb %08X geom %08X\n", ent,
                        rd32(ent), at, fr, okp(at) ? rd32(at + 72) : 0, okp(at) ? rd32(at + 24) : 0);
            }
        }
    }
    if (!g_objkeep_on) return false;
    for (int k = 0; k < g_nobjkeep; k++) if (ent >= g_objkeep_lo[k] && ent < g_objkeep_hi[k]) return false;
    st_obj_skipped++;
    c->pc = c->lr;
    return true;
}

/* net.c, races with state sync: what of the other players' views is skipped; returns the previous mask */
int views_set_skip(int mask) {
    if (g_skipmask < 0) { const char* e = getenv("SNC_VIEWSKIP"); g_skipmask = e && *e ? atoi(e) : 2; }
    int old = g_skipmask;
    g_skipmask = mask;
    return old;
}
