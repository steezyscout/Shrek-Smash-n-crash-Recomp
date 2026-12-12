/* Native per-object draw glue (speed plan G2; PC_PORT_PLAN.md).

   The world's visible objects are drawn one by one through 0x80146438(renderer, entity): frame stamps, the material
   colour, the cull mode (0x801453D8), maybe the light colours (0x801455E8), then the atomic's render callback
   0x80112B34 -> RxPipelineExecute 0x800FBDB0 -> the default atomic pipeline node 0x801283D0, which keeps the
   instanced geometry in the resource arena (LRU list) and calls four callbacks: instance 0x80128320, re-instance
   check 0x801281B4, lighting 0x80127D9C, render 0x80138750 (where the native atomics replay, natom.c). Measured
   (2026-11-21, tools/profguestlines.py call tree): the glue between those callbacks was ~6% of the game thread at
   240 Hz; ~95% of the calls take this one pipeline (debug probe SNC_G2PROBE: the rest are the skin and MatFX
   pipelines).

   Hook 0x80146438: when the object's atomic uses the default pipeline with exactly those callbacks, the glue runs
   here in C and every other piece of code (the callbacks, the engine's render-state function, the light colours,
   the resource free, the pipeline's post step) runs as guest code through m_call_guest, with the registers and
   the stack frames the guest's own functions would have given it: each frame's back chain, saved LR (in the
   caller's frame, as the PowerPC ABI does) and saved registers are written, the callback arguments live where
   0x801283D0 keeps them, so the RAM after a call is the same as the guest's (verify mode below checks it). All
   tests come before the first write; anything else runs the guest function. Not reproduced: volatile registers
   and CR at the return, and the glue's own cycles (not charged, as for the native atomics / visibility: the game's
   timing phase shifts).

   SNC_NATDRAW=0: off. SNC_NATDRAW=verify: per call (every SNC_NATDRAW_EVERY-th, default 16) snapshot, native, keep
   the result, restore, run the guest function (this hook declines inside it), compare the whole game RAM; calls
   with an interrupt in either pass are not compared. The callbacks then run twice: the GX stream gets the object
   twice (verify mode only). */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void m_call_guest(CPUState* c, u32 func);
extern u64 g_snc_irqs;
extern u8 g_snc_hook_goto;
u32 gx_pi_read(u32 off);
void gfxq_sync(void);

enum { ND_OFF, ND_ON, ND_VERIFY };
static int g_mode = -1;
static u32 g_every = 16;
static bool g_inside;
static u64 st_calls, st_native, st_declined, st_vcmp, st_vbad, st_vskip, st_inst, st_free, st_post;

static u8* g_ram;
static inline bool okp(u32 a) { return a - 0x80000000u <= SNC_GAME_RAM - 64u; }
static inline u32 ld32(u32 a) { u32 v; memcpy(&v, g_ram + (a - 0x80000000u), 4); return __builtin_bswap32(v); }
static inline u32 ld16(u32 a) { u16 v; memcpy(&v, g_ram + (a - 0x80000000u), 2); return __builtin_bswap16(v); }
static inline u32 ld8(u32 a) { return g_ram[a - 0x80000000u]; }
static inline void st32(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(g_ram + (a - 0x80000000u), &v, 4); }

#define CB_INST 0x80128320u
#define CB_REINST 0x801281B4u
#define CB_LIGHT 0x80127D9Cu
#define CB_RENDER 0x80138750u
#define GUEST_RET 0x80000104u                       /* m_call_guest's LR sentinel (machine.c) */
#define EXEC_CTX 0x8036F0B0u                        /* 0x800FBDB0's global execution context */
#define GXD_LO (0x8036C018u - 0x80000000u)            /* the GX library's state block (verify mode) */
#define GXD_HI (0x8036C5E0u - 0x80000000u)

/* a guest call from a native frame: r1 = sp, LR as the guest's branch would set it; the callee may save LR into
   [sp + 4] (non-leaf) - it then holds the sentinel, which is replaced by the real return address */
static void gcall(CPUState* c, u32 func, u32 sp, u32 ret) {
    c->gpr[1] = sp;
    m_call_guest(c, func);
    if (ld32(sp + 4) == GUEST_RET) st32(sp + 4, ret);
    c->lr = ret;
}

static u32 g_r28, g_r29, g_r30, g_r31;

/* 0x801453D8(renderer, mode): RwRenderStateSet(cull mode = 20, ...) through the engine, mode kept at +32 */
static void cullmode(CPUState* c, u32 R, u32 m, u32 sp1, u32 A, u32 ret) {
    const u32 sp = sp1 - 16;
    st32(sp, sp1); st32(sp1 + 4, ret);
    st32(sp + 8, A); st32(sp + 12, R);                       /* stmw r30, r31 (80146438's r30 = A, r31 = R) */
    u32 eng = ld32((u32)c->gpr[13] - 27324u), fn = ld32(eng + 32);
    c->gpr[30] = R; c->gpr[31] = m;
    c->gpr[3] = 20; c->gpr[4] = m == 1 ? 3 : m == 0 ? 1 : 2;
    c->gpr[9] = eng; c->gpr[0] = fn;
    gcall(c, fn, sp, m == 1 ? 0x8014544Cu : 0x80145430u);
    st32(R + 32, m);
}

/* a callback of the pipeline node 0x801283D0 (frame sp4): r3 = atomic, r4 = its argument block at sp4 + 8 */
static u32 node_cb(CPUState* c, u32 cb, u32 A, u32 sp4, u32 cbs, u32 pipe, u32 ret) {
    c->gpr[3] = A; c->gpr[4] = sp4 + 8; c->gpr[12] = cb; c->ctr = cb;
    c->gpr[28] = pipe; c->gpr[29] = A; c->gpr[30] = cbs; c->gpr[31] = A;
    gcall(c, cb, sp4, ret);
    return (u32)c->gpr[3];
}

/* NATIVE RENDERER stage 1 (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md): the render callback 0x80138750
   for an atomic in C up to the native atomics' replay (natom.c): frame stamp ([r13-31312] -> instance header
   +24), the frame's LTM (r27; only when the frame hierarchy needs no sync), the GCN geometry extension (r26),
   the header pointers r30 / r31, then natom_replay_direct. False (nothing written but the stamp, which the guest
   writes the same) when the object is a world sector, the frame is dirty, or the key still has to be captured:
   the guest callback runs. The callee-saved registers it would have restored are kept. */
bool natom_replay_direct(CPUState* c);
bool natlight_direct(CPUState* c, u32 atom, u32 acc);
static u64 st_light_native, st_render_native;
static int g_direct = -1;                                     /* SNC_NRDIRECT=0: the callbacks as guest code */
static bool render_direct(CPUState* c, u32 A, u32 ctx) {
    if (g_direct < 0) g_direct = !(getenv("SNC_NRDIRECT") && !strcmp(getenv("SNC_NRDIRECT"), "0"));
    if (!g_direct) return false;
    if (ld8(A) != 1) return false;
    u32 frame = ld32(A + 4), hdr = ld32(ctx), G = ld32(A + 24);
    if (!okp(frame) || !okp(ld32(frame + 160)) || (ld8(ld32(frame + 160) + 3) & 1u) || !okp(hdr) || !okp(G))
        return false;
    const u32 r13 = (u32)c->gpr[13];
    u32 save[6];
    for (int i = 0; i < 6; i++) save[i] = (u32)c->gpr[26 + i];
    u8* h = g_ram + (hdr + 24 - 0x80000000u);
    u32 st = ld16(r13 - 31312u);
    h[0] = (u8)(st >> 8); h[1] = (u8)st;
    c->gpr[26] = ld32(G + ld32(r13 - 26872u));
    c->gpr[27] = frame + 80u;
    c->gpr[28] = A; c->gpr[29] = ctx;
    c->gpr[31] = hdr + 24u;
    c->gpr[30] = hdr + 24u + ld32(hdr + 32) * 8u + 12u;
    bool ok = natom_replay_direct(c);
    for (int i = 0; i < 6; i++) c->gpr[26 + i] = save[i];
    return ok;
}

/* the node 0x801283D0(node, &{atomic}): 1 = drawn, 0 = a callback refused */
static u32 node(CPUState* c, u32 A, u32 cbs, u32 pipe, u32 sp3) {
    const u32 sp4 = sp3 - 64;
    st32(sp4, sp3); st32(sp3 + 4, 0x800FBE34u);
    st32(sp4 + 60, EXEC_CTX); st32(sp4 + 56, EXEC_CTX + 16); st32(sp4 + 48, cbs);
    u32 G = ld32(A + 24), fl = ld32(G + 8);
    if (fl & 0x01000000u) {                                  /* pre-instanced geometry */
        st32(sp4 + 8, ld32(G + 88)); st32(sp4 + 12, ld32(G + 84)); st32(sp4 + 16, fl);
        u32 cb = ld32(cbs + 4);
        if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x801285D0u) != A) return 0;
    } else {
        if (!ld32(G + 20)) return 1;
        u32 mh = ld32(G + 84);
        if (!ld16(mh + 4)) return 1;
        u32 s0 = ld32(G + 24) == 1 ? ld32(G + 88) : ld32(A + 20);
        st32(sp4 + 8, s0); st32(sp4 + 12, ld32(G + 84)); st32(sp4 + 16, ld32(G + 8));
        if (s0 && ld16(s0 + 26) != ld16(mh + 6)) {          /* stale instance: RwResourcesFreeResEntry */
            st_free++;
            c->gpr[3] = s0; c->gpr[4] = ld16(s0 + 26); c->gpr[0] = ld16(mh + 6); c->gpr[5] = mh;
            c->gpr[28] = pipe; c->gpr[29] = A; c->gpr[30] = cbs; c->gpr[31] = A;
            gcall(c, 0x801008F8u, sp4, 0x80128474u);
            st32(sp4 + 8, 0);
        }
        if (ld32(sp4 + 8)) {
            u32 cb = ld32(cbs + 4);
            if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x801284A4u) != A) return 0;
            u32 res = ld32(sp4 + 8), nxt = okp(res) ? ld32(res) : 0;
            if (nxt && okp(nxt) && okp(ld32(res + 4))) {                                        /* move to the front of the arena's LRU list */
                u32 prev = ld32(res + 4);
                st32(prev, nxt);
                st32(nxt + 4, prev);
                u32 eng = ld32((u32)c->gpr[13] - 27324u), L = ld32(eng + ld32((u32)c->gpr[13] - 27056u) + 36);
                st32(res, ld32(L));
                st32(res + 4, L);
                st32(ld32(L) + 4, res);
                st32(L, res);
            }
        } else {                                              /* not instanced yet */
            st_inst++;
            u32 cb = ld32(cbs);
            if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x80128564u) != A) return 0;
            cb = ld32(cbs + 4);
            if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x80128590u) != A) return 0;
        }
    }
    u32 cb = ld32(cbs + 8);
    if (g_direct < 0) g_direct = !(getenv("SNC_NRDIRECT") && !strcmp(getenv("SNC_NRDIRECT"), "0"));
    if (cb == CB_LIGHT && g_direct && natlight_direct(c, A, sp4 + 8)) st_light_native++;
    else if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x801285FCu) != A) return 0;
    cb = ld32(cbs + 12);
    if (cb == CB_RENDER && render_direct(c, A, sp4 + 8)) st_render_native++;
    else if (cb && node_cb(c, cb, A, sp4, cbs, pipe, 0x80128628u) != A) return 0;
    return 1;
}

/* the whole of 0x80146438 for the default pipeline; false (nothing written) when the object does not qualify */
static bool run(CPUState* c) {
    g_ram = c->ram;
    const u32 R = (u32)c->gpr[3], E = (u32)c->gpr[4], r13 = (u32)c->gpr[13];
    if (!okp(R) || !okp(E)) return false;
    const u32 A = ld32(E + 40), F = ld32(E + 44);
    if (!okp(A) || !okp(F)) return false;
    const u32 G = ld32(A + 24);
    if (!okp(G) || ld32(A + 72) != 0x80112B34u) return false;
    u32 pipe = ld32(A + 108);
    const u32 eng = ld32(r13 - 27324u);
    if (!okp(eng)) return false;
    if (!pipe) pipe = ld32(eng + ld32(r13 - 27104u) + 60);
    if (!okp(pipe)) return false;
    const u32 nd = ld32(pipe + 8);
    if (!okp(nd)) return false;
    const u32 def = ld32(nd), cbs = ld32(nd + 20);
    if (!okp(def) || ld32(def + 4) != 0x801283D0u || !okp(cbs)) return false;
    if (ld32(cbs) != CB_INST || ld32(cbs + 4) != CB_REINST || ld32(cbs + 8) != CB_LIGHT || ld32(cbs + 12) != CB_RENDER)
        return false;
    const u32 heap = ld32(r13 - 27092u);
    if (!okp(heap) || ld32(heap + 24)) return false;         /* RxHeapReset needed: guest */
    const u32 G8 = ld32(G + 8);
    if (G8 & 0x40) {
        u32 n = ld32(G + 36), arr = ld32(G + 32);
        if (n > 4096 || (n && !okp(arr))) return false;
        for (u32 i = 0; i < n; i++) if (!okp(ld32(arr + 4 * i))) return false;
    }
    {   /* the node's pointers */
        u32 fl = ld32(G + 8);
        if (!(fl & 0x01000000u) && ld32(G + 20)) {
            u32 mh = ld32(G + 84);
            if (!okp(mh)) return false;
            if (ld16(mh + 4)) {
                u32 s0 = ld32(G + 24) == 1 ? ld32(G + 88) : ld32(A + 20);
                if (s0 && !okp(s0)) return false;
                if (s0 && ld32(s0) && (!okp(ld32(s0)) || !okp(ld32(s0 + 4)))) return false;
                u32 L = ld32(eng + ld32(r13 - 27056u) + 36);
                if (!okp(L) || !okp(ld32(L))) return false;
            }
        }
    }

    g_r28 = (u32)c->gpr[28]; g_r29 = (u32)c->gpr[29]; g_r30 = (u32)c->gpr[30]; g_r31 = (u32)c->gpr[31];
    const u32 sp0 = (u32)c->gpr[1], lr0 = c->lr;
    /* 0x80146438 */
    const u32 sp1 = sp0 - 32;
    st32(sp1, sp0); st32(sp0 + 4, lr0);
    st32(sp1 + 20, g_r29); st32(sp1 + 24, g_r30); st32(sp1 + 28, g_r31);
    const u32 stamp = ld32(R + 48);
    st32(F + 44, stamp);
    st32(E + 20, stamp);
    if (G8 & 0x40) {                                         /* geometry modulates: the entity's colour into its materials */
        u32 col = ld32(E + 16), W = col << 8 | col >> 24;
        st32(sp1 + 8, W);
        u32 n = ld32(G + 36);
        for (u32 i = 0; i < n; i++) st32(ld32(ld32(G + 32) + 4 * i) + 4, W);
    }
    c->gpr[29] = F; c->gpr[30] = A; c->gpr[31] = R;
    u32 b = ld8(E + 1);
    if (b & 0x20) cullmode(c, R, 2, sp1, A, 0x801464E8u);
    else if (b & 0x10) cullmode(c, R, 0, sp1, A, 0x80146500u);
    else cullmode(c, R, 1, sp1, A, 0x80146510u);
    c->gpr[29] = F; c->gpr[30] = A; c->gpr[31] = R;
    if (ld16(F + 36) & 1) {                                  /* the light colours */
        c->gpr[3] = R; c->gpr[4] = F + 92;
        gcall(c, 0x801455E8u, sp1, 0x80146528u);
        c->gpr[29] = F; c->gpr[30] = A; c->gpr[31] = R;
    }
    /* [atomic + 72] = 0x80112B34(atomic) */
    const u32 sp2 = sp1 - 16;
    st32(sp2, sp1); st32(sp1 + 4, 0x80146538u); st32(sp2 + 12, R);
    /* 0x800FBDB0(pipe, atomic, 1) */
    const u32 sp3 = sp2 - 32;
    st32(sp3, sp2); st32(sp2 + 4, 0x80112B70u);
    st32(sp3 + 28, A); st32(sp3 + 24, A); st32(sp3 + 20, F); st32(sp3 + 16, g_r28);
    st32(EXEC_CTX + 8, 1); st32(EXEC_CTX, pipe); st32(EXEC_CTX + 16, A); st32(EXEC_CTX + 20, heap);
    st32(pipe + 16, 0);
    u32 ok = node(c, A, cbs, pipe, sp3);
    if (!ok) st32(EXEC_CTX + 8, 0);
    if ((s32)ld32(pipe + 16) > 1) {                          /* the pipeline's post step */
        st_post++;
        st32(pipe + 16, 2);
        c->gpr[3] = ld32(pipe + 20);
        c->gpr[28] = pipe; c->gpr[29] = A; c->gpr[30] = EXEC_CTX + 16; c->gpr[31] = EXEC_CTX;
        gcall(c, 0x801097ECu, sp3, 0x800FBE5Cu);
    }
    u32 r = ld32(EXEC_CTX + 8);
    st32(EXEC_CTX + 16, 0); st32(EXEC_CTX, 0); st32(EXEC_CTX + 20, 0);
    /* returns: 0x800FBDB0 -> pipe or 0, 0x80112B34 -> atomic or 0, 0x80146438 passes it on */
    c->gpr[3] = r ? A : 0;
    c->gpr[1] = sp0;
    c->gpr[28] = g_r28; c->gpr[29] = g_r29; c->gpr[30] = g_r30; c->gpr[31] = g_r31;
    c->lr = lr0;
    c->pc = lr0;
    g_snc_hook_goto = 1;                                     /* the caller continues in place */
    return true;
}

/* verify mode: the guest's version of the same call, for comparison */
static u8* g_snap_a;
static u8* g_snap_n;
static CPUState g_cpu_a;

bool natdraw_hook(CPUState* c) {
    if (g_mode < 0) {
        const char* e = getenv("SNC_NATDRAW");
        g_mode = !e ? ND_ON : !strcmp(e, "verify") ? ND_VERIFY : atoi(e) ? ND_ON : ND_OFF;
        if ((e = getenv("SNC_NATDRAW_EVERY")) && atoi(e) > 0) g_every = (u32)atoi(e);
    }
    {   /* (tests) SNC_TICKPROBE: every object drawn (any pipeline): its atomic's world matrix (frame +80) */
        static int tp = -1; if (tp < 0) tp = getenv("SNC_TICKPROBE") != NULL;
        g_ram = c->ram;
        const u32 E = (u32)c->gpr[4];
        if (tp && okp(E)) { u32 A = ld32(E + 40); u32 fr = okp(A) ? ld32(A + 4) : 0;
            if (okp(fr) && okp(fr + 144)) {
                void tickprobe(int kind, u32 key, u64 h, const float* pos);
                u64 h = 1469598103934665603ull; float q[3];
                for (u32 i = 0; i < 64; i += 4) h = (h ^ ld32(fr + 80 + i)) * 1099511628211ull;
                for (int k = 0; k < 3; k++) { u32 v = ld32(fr + 128 + 4 * k); memcpy(&q[k], &v, 4); }
                tickprobe(2 + (ld32(A + 72) != 0x80112B34u), A, h, q); } } }
    if (!g_mode || g_inside) return false;
    st_calls++;
    if (g_mode == ND_VERIFY && st_calls % g_every == 0) {
        if (!g_snap_a) { g_snap_a = (u8*)malloc(SNC_RAM_SIZE); g_snap_n = (u8*)malloc(SNC_RAM_SIZE); }
        gfxq_sync();
        memcpy(g_snap_a, c->ram, SNC_GAME_RAM);
        memcpy(&g_cpu_a, c, sizeof g_cpu_a);
        u64 irq0 = g_snc_irqs;
        if (!run(c)) { st_declined++; return false; }
        st_native++;
        memcpy(g_snap_n, c->ram, SNC_GAME_RAM);
        u32 n_r3 = (u32)c->gpr[3], n_r1 = (u32)c->gpr[1];
        /* the guest's version on the same state: restore, call 0x80146438 itself (this hook declines inside). The
           CPU FIFO keeps what the native pass wrote into it (the command processor has taken it): the guest pass's
           commands follow them, so the GX stream gets the object twice (verify mode only) but stays in step */
        /* likewise the GX library's shadow of the hardware state (gxData 0x8036C018..0x8036C5E0): the hardware has
           the native pass's state now, and the guest pass's library calls must see that (it skips sending what its
           shadow says is set). Both ranges are left out of the comparison: only guest code writes them. */
        const u32 fb = gx_pi_read(0x0C) & 0x03FFFFE0u, fe = (gx_pi_read(0x10) & 0x03FFFFE0u) + 32u;
        gfxq_sync();                                         /* the render threads read RAM lazily: let them finish */
        {   /* restore everything but the two ranges (sorted: gxData lies below the FIFO in this game) */
            u32 cut[4] = {GXD_LO, GXD_HI, fb, fe}, at = 0;
            if (!(fb > GXD_HI && fe <= SNC_GAME_RAM)) { cut[2] = cut[3] = SNC_GAME_RAM; }
            for (int i = 0; i < 4; i += 2) { memcpy(c->ram + at, g_snap_a + at, cut[i] - at); at = cut[i + 1]; }
            if (at < SNC_GAME_RAM) memcpy(c->ram + at, g_snap_a + at, SNC_GAME_RAM - at);
        }
        memcpy(c->gpr, g_cpu_a.gpr, sizeof c->gpr); memcpy(c->fpr, g_cpu_a.fpr, sizeof c->fpr);
        memcpy(c->ps1, g_cpu_a.ps1, sizeof c->ps1);
        c->cr = g_cpu_a.cr; c->ctr = g_cpu_a.ctr; c->xer = g_cpu_a.xer; c->fpscr = g_cpu_a.fpscr;
        const u32 lr0 = g_cpu_a.lr;
        g_inside = true;
        m_call_guest(c, 0x80146438u);
        g_inside = false;
        c->lr = lr0;
        /* m_call_guest's sentinel went into the caller's frame where the guest saved its LR */
        g_ram = c->ram;
        if (ld32((u32)c->gpr[1] + 4) == GUEST_RET) st32((u32)c->gpr[1] + 4, lr0);
        c->pc = lr0;
        if (g_snc_irqs != irq0) { st_vskip++; return true; }
        st_vcmp++;
        /* the CPU FIFO (PI base .. end) holds the GX commands of both passes: not compared */
        u32 nd = 0, first = 0;
        for (u32 a = 0; a < SNC_GAME_RAM; a += 4)
            if (!(a >= fb && a < fe) && !(a >= GXD_LO && a < GXD_HI) && memcmp(c->ram + a, g_snap_n + a, 4)) {
                if (!nd) first = a;
                nd++;
            }
        if (((u32)c->gpr[3] != n_r3 || (u32)c->gpr[1] != n_r1) && st_vbad < 10)
            fprintf(stderr, "NATDRAWV call %llu: r3 guest %08X native %08X, r1 guest %08X native %08X%c",
                    (unsigned long long)st_calls, (u32)c->gpr[3], n_r3, (u32)c->gpr[1], n_r1, 10);
        if (nd && st_vbad++ < 10) {
            u32 g, n;
            memcpy(&g, c->ram + first, 4); memcpy(&n, g_snap_n + first, 4);
            fprintf(stderr, "NATDRAWV call %llu: %u words differ, first at %08X: guest %08X native %08X (sp %08X)%c",
                    (unsigned long long)st_calls, nd, first + 0x80000000u, __builtin_bswap32(g), __builtin_bswap32(n),
                    (u32)c->gpr[1], 10);
            for (u32 a = first, k = 0; a < SNC_GAME_RAM && k < 12; a += 4)
                if (!(a >= fb && a < fe) && !(a >= GXD_LO && a < GXD_HI) && memcmp(c->ram + a, g_snap_n + a, 4)) {
                    memcpy(&g, c->ram + a, 4); memcpy(&n, g_snap_n + a, 4);
                    fprintf(stderr, "    %08X guest %08X native %08X%c", a + 0x80000000u, __builtin_bswap32(g),
                            __builtin_bswap32(n), 10);
                    k++;
                }
        }
        return true;
    }
    if (!run(c)) { st_declined++; return false; }
    st_native++;
    return true;
}

void natdraw_report(void) {
    if (!st_calls) return;
    printf("native draw glue: %llu calls, %llu native (%llu declined: other pipelines), %llu instanced, %llu freed, "
           "%llu post steps%c", (unsigned long long)st_calls, (unsigned long long)st_native,
           (unsigned long long)st_declined, (unsigned long long)st_inst, (unsigned long long)st_free,
           (unsigned long long)st_post, 10);
    printf("native draw glue: lighting native %llu, render callback native %llu%c", (unsigned long long)st_light_native,
           (unsigned long long)st_render_native, 10);
    if (g_mode == ND_VERIFY)
        printf("native draw glue verify: %llu calls compared with the guest's (whole RAM), %llu differ; %llu not compared "
               "(an interrupt in the window)%c", (unsigned long long)st_vcmp, (unsigned long long)st_vbad,
               (unsigned long long)st_vskip, 10);
}
