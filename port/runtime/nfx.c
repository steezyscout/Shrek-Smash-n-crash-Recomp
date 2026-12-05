/* NATIVE RENDERER stage 4: the game's own render code (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md).

   0x80074188(r3 = {raster, ?, ...}, r4 = rect {+2 x, +6 y, +8 w, +12 h - 1 ...}) - a full-screen effect: the EFB
   is copied to a texture (RGB565) in 32-pixel strips, each strip drawn back over itself through RenderWare's 2D
   path (texture x vertex colour 0xA0A0A0, blend src x srcalpha + dst: the picture gets brighter), with the
   renderer's blend preset / z modes set around it. Every frame of a race: 5.3% of the game thread at 240 Hz.

   CAPTURE / REPLAY of its GX stream (game thread here, decode thread gfx_queue.c "NFX"):
   - the first calls for a key (the inputs: r3 / r4 structs, the raster's extension, the renderer's camera) run the guest function between stream markers (BP 0x74: begin, end at 0x800742F8); the
     decode thread snapshots the full GX register state at the begin and records every command in between;
   - later calls skip the guest function (the raster's "last used" stamp is written as its texture code would) and
     send a replay marker: the decode thread sets the captured register state, runs the recorded commands (the EFB
     copies and draws happen at that point of the stream, as the guest's would), then puts every register back. The
     guest's state caches (RenderWare's render states, the GX library's shadow) never saw the replay, so they stay
     in agreement with the GX state.
   SNC_NFX=0: off (the guest function always). SNC_NFX=verify: capture every call, the decode thread compares it
   with the stored one. SNC_NFXSKIP=1 (study): the function returns at once (no effect at all). */
#include "machine.h"
#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);

#define R13 0x803F58A0u
enum { NFX_OFF, NFX_ON, NFX_VERIFY };
static int g_mode = -1, g_skip;
static u32 g_open;                                              /* capture in progress: its id */
static struct { u64 key; u32 caps; } g_keys[16];
static u32 g_nkeys;
static u64 st_calls, st_cap, st_play;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 L32(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline u32 L16(u32 a) { return (u32)(P(a)[0] << 8 | P(a)[1]); }
static inline void S16(u32 a, u32 v) { P(a)[0] = (u8)(v >> 8); P(a)[1] = (u8)v; }
static void marker(CPUState* c, u32 data) {
    snc_gx_gather8(c, 0x61u);
    snc_gx_gather32(c, (0x74u << 24) | (data & 0xFFFFFFu));
}
static u64 hmem(u64 h, u32 a, u32 n) {
    if (!okp(a, n)) return h * 0x100000001B3ull ^ a;
    const u8* p = P(a);
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001B3ull; }
    return h;
}

bool nfx_strips_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NFX");
        g_mode = !e ? NFX_ON : !strcmp(e, "verify") ? NFX_VERIFY : atoi(e) ? NFX_ON : NFX_OFF;
        g_skip = getenv("SNC_NFXSKIP") && !strcmp(getenv("SNC_NFXSKIP"), "1");
    }
    if (g_skip) { c->pc = (u32)c->lr; return true; }
    if (!g_mode || g_open || !g_gfx_on) return false;
    u32 a = (u32)c->gpr[3], rect = (u32)c->gpr[4];
    if (!okp(a, 16) || !okp(rect, 16)) return false;
    u32 ras = L32(a);
    if (!ras || !okp(ras, 64)) return false;                    /* (no raster: the guest does nothing) */
    u32 ext = ras + L32(R13 - 27160u), scis = L32(R13 - 27172u), rend = L32(0x80303F0Cu);
    if (!okp(ext, 64) || !okp(scis, 64) || !okp(rend, 128)) return false;
    st_calls++;
    u64 k = 0xCBF29CE484222325ull;
    /* (not the raster extension's +48: its last-used frame stamp) */
    k = hmem(k, a, 16); k = hmem(k, rect, 16); k = hmem(k, ras, 64); k = hmem(k, ext, 48);
    /* the scissor save (+25 flag, +26 / +50 the rectangles the end restores) and the renderer's camera (+64) only:
       other fields of both change every frame */
    k = hmem(k, rend + 64, 4);              /* (the scissor save changes per frame without changing the stream) */
    {   static int dbg = -1; if (dbg < 0) dbg = getenv("SNC_NFXDBG") != NULL;
        if (dbg) fprintf(stderr, "[nfx] key parts a %016llX rect %016llX ras %016llX ext %016llX scis %016llX rend %016llX\n",
            (unsigned long long)hmem(1, a, 16), (unsigned long long)hmem(1, rect, 16), (unsigned long long)hmem(1, ras, 64),
            (unsigned long long)hmem(1, ext, 48), (unsigned long long)hmem(1, scis + 25, 41), (unsigned long long)L32(rend + 64)); }
    u32 i = 0;
    while (i < g_nkeys && g_keys[i].key != k) i++;
    if (i == g_nkeys) {
        if (g_nkeys == 16) return false;                         /* (more variants than expected: the guest) */
        g_keys[g_nkeys].key = k; g_keys[g_nkeys].caps = 0; g_nkeys++;
    }
    u32 id = i + 1;
    if (g_mode == NFX_ON && g_keys[i].caps >= 2) {
        S16(ext + 48, L16(R13 - 31312u));                       /* the raster's last-used stamp (0x800F9288) */
        marker(c, 3u << 22 | id);
        st_play++;
        c->pc = (u32)c->lr;
        return true;
    }
    g_keys[i].caps++;
    marker(c, 1u << 22 | id);
    g_open = id;
    st_cap++;
    return false;
}
/* hook 0x800742F8: the function's epilogue (both of its paths) */
bool nfx_strips_end_hook(CPUState* c) {
    if (g_open) { marker(c, 2u << 22 | g_open); g_open = 0; }
    return false;
}

void nfx_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native effects: screen strips %llu calls, %llu captured, %llu replayed, %u keys\n",
            (unsigned long long)st_calls, (unsigned long long)st_cap, (unsigned long long)st_play, g_nkeys);
}
