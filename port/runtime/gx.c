/* Graphics plumbing (phase 2): write-gather pipe -> PI FIFO in RAM -> command processor (CP) -> command decoder,
   pixel engine (PE) tokens / draw done. No drawing yet: the decoder keeps BP / CP / XF state and counts draws and
   EFB copies, so the game's GPU synchronisation runs and a renderer can be added on top.
   Semantics as Dolphin (VideoCommon CommandProcessor / OpcodeDecoding / PixelEngine, HW/GPFifo):
   - CPU writes to 0xCC008000 gather into 32-byte bursts, written at the PI FIFO write pointer (PI +0x14; base +0x0C,
     end +0x10; wraps to base when the pointer reaches end, setting bit 26).
   - CP (0xCC000000, 16-bit): control +02 (0 GP read enable, 1 breakpoint enable, 2/3 over/underflow int, 4 GP link,
     5 breakpoint int), status +00 (0 overflow, 1 underflow, 2 read idle, 3 command idle, 4 breakpoint), FIFO base
     +20, end +24, watermarks +28/+2C, distance +30, write pointer +34, read pointer +38, breakpoint +3C (lo/hi).
     Linked (GP link): every burst advances the CP write pointer; with GP read enable the CP consumes up to it,
     32 bytes at a time, stopping at the breakpoint.
   - PE (0xCC001000): control +0A (0 token int enable, 1 finish int enable, 2/3 write 1 to acknowledge), token +0E.
   - BP 0x45: draw done (finish interrupt), 0x47: token, 0x48: token + interrupt, 0x52: EFB copy. */
#include "machine.h"
#include "gfx.h"

extern float g_snc_wide;                         /* registry.c: widescreen factor, 1 = off */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- state ---- */
static u32 pi_base, pi_end, pi_wp;               /* PI CPU FIFO */
/* the gather buffer is shared with the generated code, which appends to it inline (snc_cpu.h) and calls out only
   for the write that completes a 32-byte block */
u8 g_snc_gather[64];
u32 g_snc_ngather;
#define gather g_snc_gather
#define ngather g_snc_ngather
static u16 cp_ctrl, cp_status;
static u32 cp_base, cp_end, cp_hi, cp_lo, cp_dist, cp_wp, cp_rp, cp_bp;
static bool cp_bp_hit;
static u16 pe_ctrl, pe_token;
static bool pe_token_int, pe_finish_int;
static u8 stage[1 << 20];                         /* CP bytes not yet decoded (commands may span chunks) */
static u32 nstage;

u32 gx_bp[256], gx_cp[256];
u32 gx_xf[0x1100];
static u64 st_draws, st_vertices, st_copies, st_xfb_copies, st_tokens, st_finish, st_bytes;
static bool g_desync;
static struct { u8 op; u32 len; u8 head[12]; u32 vcd, vat; } g_trail[48];
static u64 g_ntrail;

static u8* ram(u32 a) { return ram_at(a); }

/* ---- PE ---- */
static void pe_update(void) {
    if (pe_token_int && (pe_ctrl & 1)) pi_raise(INT_PE_TOKEN); else pi_clear(INT_PE_TOKEN);
    if (pe_finish_int && (pe_ctrl & 2)) pi_raise(INT_PE_FINISH); else pi_clear(INT_PE_FINISH);
}

/* DRAWN AT ONCE (2026-12-29, user: "Check that controller inputs get to the game as fast as possible"). The game writes a picture's
   commands behind a breakpoint that opens at the next retrace: on the console the GPU draws one picture while the processor makes the
   next. Here the commands were passed to the render threads only when the breakpoint opened, so every picture was shown a field later
   than needed. Now the blocks behind the breakpoint are decoded as they are written (cp_ahead); the CP registers, the tokens and the
   draw-done interrupts come when they always did (g_evq: they wait for the block they are in), so the game sees the same
   machine to the cycle. SNC_GXEARLY=0: as before. */
#define AHEAD_EV 4096
static u32 g_ahead, g_apos, g_nev, g_evr;           /* blocks decoded before the CP is there; where the next one is */
static u64 g_done, g_parsed;                         /* blocks the CP has used / decoded so far */
static struct { u64 blk; u32 reg, data; } g_evq[AHEAD_EV];
static bool g_ahead_now;
/* SHOWN WHEN IT IS DRAWN (2026-12-29, user: "Can you change the original game's input reading to make it read them faster to reduce input
   lag?"). A pass of the game's main loop: read the pads, move everything, wait for the retrace, copy the LAST picture out (BP 0x52), draw
   the new one. So a finished picture waited for the whole next pass and its wait. At the loop's top (gx_show_now, from vi.c
   vi_loop_top) the picture is complete: it goes out there, with the registers of the last display copy; the game's own copy then
   only clears (DUP), unless something was drawn in between. SNC_SHOWNOW=0: as before. */
#define COPY_EARLY (1u << 22)                       /* our bits in BP 0x52's data on its way to the renderer */
#define COPY_DUP (1u << 23)
static u32 g_dc[3]; static bool g_dc_ok, g_shown_now; static u64 g_shown_draws, g_top_drawn; static bool g_top_seen; static u32 g_clean, st_again; static u64 g_drawn;   /* g_drawn: draws, display lists, native payloads */
/* the draw syncs (BP 0x45, 0x47, 0x48): the game may reuse what was drawn so far, so the render thread finishes it first */
static void draw_sync(u32 reg, u32 data) {
    gfxq_sync_frame();
    if (reg == 0x45) { pe_finish_int = true; st_finish++; pe_update(); }
    else { pe_token = (u16)data; st_tokens++; if (reg == 0x48) { pe_token_int = true; pe_update(); } }
}

/* ---- vertex sizes (Dolphin VertexLoader rules) ---- */
static const u32 comp_size[8] = {1, 1, 2, 2, 4, 0, 0, 0};       /* u8, s8, u16, s16, f32 */
static const u32 color_size[8] = {2, 3, 4, 2, 3, 4, 0, 0};      /* 565, 888, 888x, 4444, 6666, 8888 */

static u32 attr_bytes(u32 mode, u32 direct) {           /* mode 0 none, 1 direct, 2 index8, 3 index16 */
    return mode == 0 ? 0 : mode == 1 ? direct : mode == 2 ? 1 : 2;
}

static u32 vertex_size(u32 vat) {
    u32 lo = gx_cp[0x50], hi = gx_cp[0x60];
    u32 a = gx_cp[0x70 + vat], b = gx_cp[0x80 + vat], c = gx_cp[0x90 + vat];
    u32 n = 0;
    n += (lo & 1);                                       /* position matrix index */
    for (int i = 0; i < 8; i++) n += (lo >> (1 + i)) & 1; /* texture matrix indices */
    /* position */
    n += attr_bytes((lo >> 9) & 3, comp_size[(a >> 1) & 7] * ((a & 1) ? 3 : 2));
    /* normal: NBT = 9 values; with index3, an indexed NBT takes 3 indices */
    {
        u32 mode = (lo >> 11) & 3, nbt = (a >> 9) & 1, idx3 = (a >> 31) & 1;
        u32 direct = comp_size[(a >> 10) & 7] * (nbt ? 9 : 3);
        u32 bytes = attr_bytes(mode, direct);
        if (mode >= 2 && nbt && idx3) bytes *= 3;
        n += bytes;
    }
    n += attr_bytes((lo >> 13) & 3, color_size[(a >> 14) & 7]);
    n += attr_bytes((lo >> 15) & 3, color_size[(a >> 18) & 7]);
    /* texture coordinates: elements (s / st) and format per coordinate, spread over VAT A/B/C */
    const u32 tel[8] = {(a >> 21) & 1, b & 1, (b >> 9) & 1, (b >> 18) & 1, (b >> 27) & 1, (c >> 5) & 1, (c >> 14) & 1,
                        (c >> 23) & 1};
    const u32 tfm[8] = {(a >> 22) & 7, (b >> 1) & 7, (b >> 10) & 7, (b >> 19) & 7, (b >> 28) & 7, (c >> 6) & 7,
                        (c >> 15) & 7, (c >> 24) & 7};
    for (int i = 0; i < 8; i++) n += attr_bytes((hi >> (2 * i)) & 3, comp_size[tfm[i]] * (tel[i] ? 2 : 1));
    return n;
}

/* ---- command scan on the game thread ----
   Only what the game can observe is handled here: command lengths (vertex sizes from the CP registers), the BP
   mask, PE tokens / draw done (and the render-thread sync they need), EFB copy counts; display lists are followed.
   The register copies gx_cp / gx_xf / gx_bp are kept current too (savestates hand them to the renderer). Everything
   goes to the render thread as raw command bytes (gfxq_raw), in order, in spans of whole commands; it decodes them
   fully (gfx_queue.c). Interrupt and token timing is decided here, so it stays deterministic. */
static u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

static u32 g_vsize[8];
static u8 g_vsize_ok[8];                     /* vertex size per VAT, cached until a VCD / VAT register changes */
static inline u32 vsize(u32 vat) {
    if (!g_vsize_ok[vat]) { g_vsize[vat] = vertex_size(vat); g_vsize_ok[vat] = 1; }
    return g_vsize[vat];
}

static u32 run_cmds(const u8* p, u32 n, int depth);
static u64 g_pause_seen;
static u32 g_pause_last_tick;      /* the pause guess below: the update counter last seen, and since when */
static u64 g_pause_since;
/* netplay (net.c): this decides BP 0x7E (gx_bp, in the savestate) and so the markers the frame function writes
   into the GX stream in guest RAM - port state, not in the savestate file (its format stays) */
void gx_port(void (*add)(void*, size_t)) {
    add(&g_pause_seen, sizeof g_pause_seen); add(&g_pause_last_tick, sizeof g_pause_last_tick);
    add(&g_pause_since, sizeof g_pause_since);
}

/* native atomics (natom.c): inside a capture bracket (BP 0x7B .. 0x7A) the decode thread gets each display-list
   call as a reference before its expanded commands */
static bool g_gx_cap;
void gfxq_dlref(u32 addr, u32 size);
void gfxq_dlmark(u32 addr, u32 size);
void natom_forward(u32 reg, u32 slot);
static void call_dl(u32 addr, u32 size, int depth) {
    if (depth > 4 || size > 0x400000) return;
    if (g_gx_cap) gfxq_dlref(addr, size);
    else gfxq_dlmark(addr, size);
    run_cmds(ram(addr & 0x03FFFFFFu), size, depth + 1);
}

/* returns the bytes of whole commands consumed */
static u32 run_cmds(const u8* p, u32 n, int depth) {
    u32 at = 0, span = 0;
    while (at < n) {
        const u8* c = p + at;
        u32 left = n - at, len;
        u8 op = c[0];
        switch (op) {
        case 0x00: case 0x48: case 0x44: len = 1; break;           /* NOP, invalidate vertex cache, unknown 44 */
        case 0x08: {                                               /* CP register */
            if (left < 6) goto done;
            len = 6;
            gx_cp[c[1]] = be32(c + 2);
            if (c[1] >= 0x50 && c[1] < 0xA0) memset(g_vsize_ok, 0, sizeof g_vsize_ok);
            break;
        }
        case 0x10: {                                               /* XF registers */
            if (left < 5) goto done;
            u32 h = be32(c + 1), cnt = ((h >> 16) & 0xF) + 1, addr = h & 0xFFFF;
            len = 5 + 4 * cnt;
            if (left < len) goto done;
            for (u32 i = 0; i < cnt; i++)
                if (addr + i < 0x1100) gx_xf[addr + i] = be32(c + 5 + 4 * i);
            break;
        }
        case 0x20: case 0x28: case 0x30: case 0x38:                /* indexed XF loads */
            if (left < 5) goto done;
            len = 5;
            break;
        case 0x40:                                                 /* call display list: its commands in order */
            if (left < 9) goto done;
            if (at > span) gfxq_raw(p + span, at - span);
            call_dl(be32(c + 1), be32(c + 5), depth); g_drawn++;
            at += 9;
            span = at;
            continue;
        case 0x61: {                                               /* BP register */
            if (left < 5) goto done;
            len = 5;
            u32 v = be32(c + 1), reg = v >> 24, data = v & 0xFFFFFF;
            if (reg != 0xFE && gx_bp[0xFE] != 0xFFFFFF) {          /* BP mask (0xFE) applies to the next write */
                data = (gx_bp[reg] & ~gx_bp[0xFE]) | (data & gx_bp[0xFE]);
                gx_bp[0xFE] = 0xFFFFFF;
            }
            gx_bp[reg] = data;
            if (reg == 0x45 || reg == 0x47 || reg == 0x48) {
                /* draw sync: the game may reuse what was drawn so far, so the render thread finishes it first */
                gfxq_raw(p + span, at + 5 - span);
                span = at + 5;
                if (g_ahead_now) { if (g_nev < AHEAD_EV) { g_evq[g_nev].blk = g_parsed; g_evq[g_nev].reg = reg; g_evq[g_nev++].data = data; } }   /* (later: cp_run) */
                else draw_sync(reg, data);
            } else if (reg == 0x7B || reg == 0x7A) {
                g_gx_cap = reg == 0x7B;
            } else if (reg == 0x77) {                               /* native skinning payload (skin.c) */
                void skin_forward(u32 slot);
                gfxq_raw(p + span, at + 5 - span);
                span = at + 5;
                skin_forward(data); g_drawn++;
            } else if (reg == 0x75) {                               /* the SnC tool's camera end (tool.c) */
                void tool_forward(u32 seq);
                gfxq_raw(p + span, at + 5 - span);
                span = at + 5;
                tool_forward(data); g_drawn++;
            } else if (reg == 0x76) {                               /* rigid model pack bracket (natom.c) */
                void rigid_forward(u32 data);
                gfxq_raw(p + span, at + 5 - span);
                span = at + 5;
                rigid_forward(data); g_drawn++;
            } else if (reg == 0x79 || reg == 0x7C) {                /* native atomic payload, in stream order */
                gfxq_raw(p + span, at + 5 - span);
                span = at + 5;
                natom_forward(reg, data); g_drawn++;
            } else if (reg == 0x52) {
                st_copies++;
                if (data & (1u << 14)) {
                    st_xfb_copies++;
                    g_dc[0] = gx_bp[0x49]; g_dc[1] = gx_bp[0x4A]; g_dc[2] = data; g_dc_ok = true;
                    if (g_shown_now && g_shown_draws == g_drawn) {                    /* (shown already) */
                        gfxq_raw(p + span, at - span);
                        span = at + 5;
                        gfxq_bp(0x52, data | COPY_DUP);
                    }
                    if (g_top_seen) { if (g_top_drawn == g_drawn) g_clean++; else { g_clean = 0; if (g_shown_now) st_again++; } g_top_seen = false; } else g_clean = 0;
                    const bool was_shown = g_shown_now && g_shown_draws == g_drawn;
                    g_shown_now = false;
                    { extern int g_tl_on; void tl_ev(const char*, u32); void tl_ev_at(u64, const char*, u32); extern u64 g_tl_draw0, g_tl_draw1; if (g_tl_on > 0 && !was_shown) { tl_ev_at(g_tl_draw0, "draw0", 0); tl_ev_at(g_tl_draw1, "draw1", 0); g_tl_draw0 = 0; tl_ev("copy", 0); } }   /* (tests: lagtest.c) */
                    int snc_view_full(void);
                    if (g_snc_wide != 1.0f || snc_view_full()) {
                        /* widescreen HUD gate and the own-screen HUD (gfx_gl.c): BP 0x7E (unused by GX) tells the renderer, in stream order,
                           whether the game is paused - the update counter [0x803EE16C] stood still for 0.1 s of
                           guest time - so the in-race pause menu stays centred */
                        u32 tick = be32(ram_at(0x803EE16Cu));
                        if (tick != g_pause_last_tick) { g_pause_last_tick = tick; g_pause_since = g_m.cycles; }
                        u32 paused = g_m.cycles - g_pause_since > (u64)(CPU_HZ / 10);
                        /* in a race the frame function says it itself, at the frame's start (snc_frame_pause below);
                           this guess (one frame late, 0.1 s late when pausing) only where that has not run lately */
                        if (g_m.cycles - g_pause_seen < (u64)(CPU_HZ / 2)) paused = gx_bp[0x7E];        /* (with its views) */
                        if (paused != gx_bp[0x7E]) {
                            gx_bp[0x7E] = paused;
                            gfxq_raw(p + span, at + 5 - span);
                            span = at + 5;
                            gfxq_bp(0x7E, paused);
                        }
                    }
                }
            }
            break;
        }
        default:
            if (op & 0x80) {                                       /* draw */
                if (left < 3) goto done;
                u32 count = ((u32)c[1] << 8) | c[2];
                len = 3 + count * vsize(op & 7);
                if (left < len) goto done;
                st_draws++; g_drawn++;
                { extern int g_tl_on; void tl_draw(void); if (g_tl_on > 0) tl_draw(); }
                st_vertices += count;
                break;
            }
            if (!g_desync) {
                g_desync = true;
                fprintf(stderr, "[gx] unknown command %02X (depth %d, pc %08X): decoder lost sync\n", op, depth,
                        g_m.cpu->pc);
            }
            len = 1;
            break;
        }
        at += len;
    }
done:
    if (at > span) gfxq_raw(p + span, at - span);
    return at;
}

/* ---- CP interrupt: breakpoint / FIFO high watermark (overflow) / low watermark (underflow), each with its
   enable bit in CP control (5 / 2 / 3), level-triggered, only while GP reads are enabled. The GX library suspends
   the writing thread on overflow until underflow, so the CPU cannot lap the GPU's read pointer. ---- */
static void cp_update_int(void) {
    bool ovf = cp_dist > cp_hi, unf = cp_dist < cp_lo;
    bool on = ((cp_bp_hit && (cp_ctrl & 0x20)) || (ovf && (cp_ctrl & 4)) || (unf && (cp_ctrl & 8))) && (cp_ctrl & 1);
    if (on) pi_raise(INT_CP); else pi_clear(INT_CP);
}

/* ---- CP: consume the FIFO ---- */
static void cp_block(const u8* blk) {                           /* decode one block */
    if (nstage == 0) {                                          /* common case: in place */
        u32 k = run_cmds(blk, 32, 0);
        if (k < 32) { memcpy(stage, blk + k, 32 - k); nstage = 32 - k; }
    } else {                                                    /* a command continues from earlier blocks */
        if (nstage + 32 > sizeof stage) { nstage = 0; g_desync = true; }
        memcpy(stage + nstage, blk, 32);
        nstage += 32;
        u32 k = run_cmds(stage, nstage, 0);
        if (k) { memmove(stage, stage + k, nstage - k); nstage -= k; }
    }
}
/* the blocks waiting behind the breakpoint, drawn now ("DRAWN AT ONCE", above) */
static void cp_ahead(void) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_GXEARLY"); on = !(e && !strcmp(e, "0")); }
    if (!on || !cp_bp_hit || (cp_ctrl & 0x11) != 0x11 || g_nev >= AHEAD_EV - 32) return;
    if (!g_ahead) { g_apos = cp_rp; g_parsed = g_done; }
    while (cp_dist >= 32 * (g_ahead + 1) && g_nev < AHEAD_EV - 32) {
        const u8* blk = ram(g_apos);
        if (g_apos == cp_end) g_apos = cp_base; else g_apos += 32;
        g_ahead++; g_parsed++;
        g_ahead_now = true; cp_block(blk); g_ahead_now = false;
    }
}
/* the picture made so far, shown now (above). false: not possible here (nothing new, or commands still on their way) */
static u32 st_shownow, st_shownot;
static bool only_state(void) {                                  /* what is still on its way (less than a block) draws nothing */
    if (nstage > 256) return false;
    u8 b[256 + sizeof g_snc_gather];
    memcpy(b, stage, nstage); memcpy(b + nstage, gather, ngather);
    const u32 n = nstage + ngather;
    for (u32 i = 0; i < n;) {
        const u8 op = b[i];
        if (op == 0x00 || op == 0x48 || op == 0x44) i++;
        else if (op == 0x08) i += 6;
        else if (op == 0x61 || op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38) i += 5;
        else if (op == 0x10) { if (i + 3 > n) return true; i += 5 + 4 * ((((u32)b[i + 1] << 8 | b[i + 2]) & 15) + 1); }
        else return false;
    }
    return true;
}
bool gx_show_now(void) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SNC_SHOWNOW"); on = !(e && !strcmp(e, "0")); }
    static u64 last;                                            /* a picture without a single draw since: the game makes none now */
    if (!on || !g_dc_ok || g_shown_now) return false;
    g_top_drawn = g_drawn; g_top_seen = true;
    /* only where the pictures are made inside the loop: the last eight had nothing drawn between here and the game's copy
       (loading screens do: half a picture would show) */
    if (g_drawn == last || g_clean < 8) return false;
    if (g_desync || cp_dist != 32 * g_ahead || !only_state()) { st_shownot++; return false; }
    last = g_shown_draws = g_drawn; g_shown_now = true; st_shownow++;
    { extern int g_tl_on; void tl_ev(const char*, u32); void tl_ev_at(u64, const char*, u32); extern u64 g_tl_draw0, g_tl_draw1; if (g_tl_on > 0) { tl_ev_at(g_tl_draw0, "draw0", 0); tl_ev_at(g_tl_draw1, "draw1", 0); g_tl_draw0 = 0; tl_ev("copy", 1); } }
    const bool other = g_dc[0] != gx_bp[0x49] || g_dc[1] != gx_bp[0x4A];
    if (other) { gfxq_bp(0x49, g_dc[0]); gfxq_bp(0x4A, g_dc[1]); }
    gfxq_bp(0x52, (g_dc[2] & ~(1u << 11)) | COPY_EARLY);
    if (other) { gfxq_bp(0x49, gx_bp[0x49]); gfxq_bp(0x4A, gx_bp[0x4A]); }
    return true;
}
static void cp_run(void) {
    if (!(cp_ctrl & 1)) return;                                 /* GP read disabled */
    while (cp_dist >= 32 && !cp_bp_hit) {
        if ((cp_ctrl & 2) && cp_rp == cp_bp) {                  /* breakpoint */
            cp_bp_hit = true;
            break;
        }
        const u8* blk = ram(cp_rp);
        st_bytes += 32;
        if (cp_rp == cp_end) cp_rp = cp_base;                  /* as Dolphin Fifo.cpp: end block used, then wrap */
        else cp_rp += 32;
        cp_dist -= 32;
        g_done++;
        if (g_ahead) {                                          /* drawn already: only what the game sees of it */
            g_ahead--;
            while (g_evr < g_nev && g_evq[g_evr].blk <= g_done) { const u32 r = g_evq[g_evr].reg, d = g_evq[g_evr].data; g_evr++; draw_sync(r, d); }
            if (g_evr == g_nev) g_evr = g_nev = 0;
        } else cp_block(blk);
    }
    cp_ahead();
    cp_update_int();
}

/* tests (native routines' verify modes): every 32-byte block sent, collected while a capture runs; the end adds
   the bytes still pending, the caller drops the ones that were pending at the start */
static u8* g_cap_buf; static u32 g_cap_n, g_cap_max;
void gx_capture_begin(u8* buf, u32 max) { g_cap_buf = buf; g_cap_n = 0; g_cap_max = max; }
u32 gx_capture_end(void) {
    if (g_cap_buf && g_cap_n + ngather <= g_cap_max) { memcpy(g_cap_buf + g_cap_n, gather, ngather); g_cap_n += ngather; }
    g_cap_buf = NULL;
    return g_cap_n;
}
u32 gx_gather_pending(void) { return ngather; }
static void burst(const u8* b) {
    if (g_cap_buf && g_cap_n + 32 <= g_cap_max) { memcpy(g_cap_buf + g_cap_n, b, 32); g_cap_n += 32; }
    memcpy(ram(pi_wp & 0x03FFFFE0u), b, 32);
    /* as Dolphin GPFifo: the block at the end address is used, then the pointer wraps to base */
    if ((pi_wp & 0x03FFFFE0u) == pi_end) pi_wp = pi_base;
    else pi_wp = (pi_wp & 0x03FFFFE0u) + 32;
    if (cp_ctrl & 0x10) {                                       /* linked: the GP sees it at once */
        cp_wp = pi_wp & 0x03FFFFFFu;
        cp_dist += 32;
        cp_run();
    }
    cp_update_int();
}

/* 32-bit gather-pipe writes (nearly all of them): one big-endian store, burst when the 32-byte block is full */
void snc_gx_gather32(CPUState* c, u32 v) {
    (void)c;
    if (ngather <= 28) {
        u32 be = __builtin_bswap32(v);
        memcpy(gather + ngather, &be, 4);
        ngather += 4;
        if (ngather == 32) { burst(gather); ngather = 0; }
        return;
    }
    gx_gather(v, 4);
}

void gx_gather(u32 v, int size) {
    for (int i = size - 1; i >= 0; i--) gather[ngather++] = (u8)(v >> (8 * i));
    while (ngather >= 32) {
        burst(gather);
        memmove(gather, gather + 32, ngather - 32);
        ngather -= 32;
    }
}
/* 8 / 16-bit gather-pipe writes (command bytes, indices, colours) straight from the generated code */
void snc_gx_gather8(CPUState* c, u32 v) {
    (void)c;
    gather[ngather++] = (u8)v;
    if (ngather == 32) { burst(gather); ngather = 0; }
}
void snc_gx_gather16(CPUState* c, u32 v) {
    (void)c;
    if (ngather <= 30) {
        gather[ngather] = (u8)(v >> 8);
        gather[ngather + 1] = (u8)v;
        ngather += 2;
        if (ngather == 32) { burst(gather); ngather = 0; }
        return;
    }
    gx_gather(v, 2);
}

/* ---- PI FIFO registers (called from hw.c for PI +0x0C/+0x10/+0x14) ---- */
u32 gx_pi_read(u32 off) { return off == 0x0C ? pi_base : off == 0x10 ? pi_end : pi_wp; }
void gx_pi_write(u32 off, u32 v) {
    if (off == 0x0C) pi_base = v & 0x03FFFFE0u;
    else if (off == 0x10) pi_end = v & 0x03FFFFE0u;
    else pi_wp = v & 0x03FFFFE0u;                                /* as Dolphin: no wrap flag */
}

/* ---- CP registers ---- */
#define LO16(x) ((u16)(x))
#define HI16(x) ((u16)((x) >> 16))
#define SETLO(x, v) ((x) = ((x) & 0xFFFF0000u) | (v))
#define SETHI(x, v) ((x) = ((x) & 0x0000FFFFu) | ((u32)(v) << 16))

u32 gx_cp_read16(u32 off) {
    switch (off) {
    case 0x00: {
        u16 s = 0;
        if (cp_dist == 0 || !(cp_ctrl & 1) || cp_bp_hit) s |= 4 | 8;       /* read idle, command idle */
        if (cp_bp_hit) s |= 0x10;
        if (cp_dist > cp_hi && cp_hi) s |= 1;
        if (cp_dist < cp_lo) s |= 2;
        return s;
    }
    case 0x02: return cp_ctrl;
    case 0x20: return LO16(cp_base); case 0x22: return HI16(cp_base);
    case 0x24: return LO16(cp_end); case 0x26: return HI16(cp_end);
    case 0x28: return LO16(cp_hi); case 0x2A: return HI16(cp_hi);
    case 0x2C: return LO16(cp_lo); case 0x2E: return HI16(cp_lo);
    case 0x30: return LO16(cp_dist); case 0x32: return HI16(cp_dist);
    case 0x34: return LO16(cp_wp); case 0x36: return HI16(cp_wp);
    case 0x38: return LO16(cp_rp); case 0x3A: return HI16(cp_rp);
    case 0x3C: return LO16(cp_bp); case 0x3E: return HI16(cp_bp);
    default: return 0;
    }
}

/* another FIFO: what was decoded early of the old one is not used again */
static void ahead_drop(void) {
    if (g_ahead) fprintf(stderr, "[gx] a new read pointer with %u blocks drawn early%c", g_ahead, 10);
    g_ahead = g_nev = g_evr = 0;
}
void gx_cp_write16(u32 off, u16 v) {
    switch (off) {
    case 0x02:
        cp_ctrl = v & 0x3F;
        if (!(cp_ctrl & 2)) cp_bp_hit = false;
        cp_run();
        cp_update_int();
        break;
    case 0x04: break;                                           /* clear over/underflow, metrics */
    case 0x20: SETLO(cp_base, v & 0xFFE0); break;   case 0x22: SETHI(cp_base, v & 0x03FF); break;
    case 0x24: SETLO(cp_end, v & 0xFFE0); break;    case 0x26: SETHI(cp_end, v & 0x03FF); break;
    case 0x28: SETLO(cp_hi, v & 0xFFE0); break;     case 0x2A: SETHI(cp_hi, v & 0x03FF); break;
    case 0x2C: SETLO(cp_lo, v & 0xFFE0); break;     case 0x2E: SETHI(cp_lo, v & 0x03FF); break;
    case 0x30: SETLO(cp_dist, v & 0xFFE0); break;   case 0x32: SETHI(cp_dist, v & 0x03FF); break;
    case 0x34: SETLO(cp_wp, v & 0xFFE0); break;     case 0x36: SETHI(cp_wp, v & 0x03FF); break;
    case 0x38: SETLO(cp_rp, v & 0xFFE0); nstage = 0; ahead_drop(); break;
    case 0x3A: SETHI(cp_rp, v & 0x03FF); nstage = 0; ahead_drop(); break;
    case 0x3C: SETLO(cp_bp, v & 0xFFE0); cp_bp_hit = false; cp_run(); break;
    case 0x3E: SETHI(cp_bp, v & 0x03FF); cp_bp_hit = false; cp_run(); break;
    default: break;
    }
}

/* ---- PE registers ---- */
u32 gx_pe_read16(u32 off) {
    if (off == 0x0A) return pe_ctrl;
    if (off == 0x0E) return pe_token;
    return 0;
}

void gx_pe_write16(u32 off, u16 v) {
    if (off != 0x0A) return;
    if (v & 4) pe_token_int = false;
    if (v & 8) pe_finish_int = false;
    pe_ctrl = v & 3;
    pe_update();
}

void gx_init(void) {
    memset(gx_bp, 0, sizeof gx_bp);
    gx_bp[0xFE] = 0xFFFFFF;
    memset(gx_cp, 0, sizeof gx_cp);
    ngather = nstage = 0;
    g_ahead = g_nev = g_evr = 0; g_done = g_parsed = 0;
}

void gx_report(void) {
    printf("GX: %llu bytes decoded, %llu draws (%llu vertices), %llu EFB copies (%llu to XFB), %llu tokens, "
           "%llu draw-done%s\n", (unsigned long long)st_bytes, (unsigned long long)st_draws,
           (unsigned long long)st_vertices, (unsigned long long)st_copies, (unsigned long long)st_xfb_copies,
           (unsigned long long)st_tokens, (unsigned long long)st_finish, g_desync ? " - DECODER LOST SYNC" : "");
}

#include "snap.h"
void gx_snap(Snap* s) {
    SNAP(s, pi_base); SNAP(s, pi_end); SNAP(s, pi_wp); SNAP(s, gather); SNAP(s, ngather);
    SNAP(s, cp_ctrl); SNAP(s, cp_status); SNAP(s, cp_base); SNAP(s, cp_end); SNAP(s, cp_hi); SNAP(s, cp_lo);
    SNAP(s, cp_dist); SNAP(s, cp_wp); SNAP(s, cp_rp); SNAP(s, cp_bp); SNAP(s, cp_bp_hit);
    SNAP(s, pe_ctrl); SNAP(s, pe_token); SNAP(s, pe_token_int); SNAP(s, pe_finish_int);
    SNAP(s, nstage); snap_io(s, stage, nstage);
    SNAP(s, g_ahead); SNAP(s, g_apos); SNAP(s, g_nev); SNAP(s, g_evr); SNAP(s, g_done); SNAP(s, g_parsed); snap_io(s, g_evq, g_nev * (u32)sizeof g_evq[0]);
    SNAP(s, gx_bp); SNAP(s, gx_cp); SNAP(s, gx_xf);
    SNAP(s, st_draws); SNAP(s, st_vertices); SNAP(s, st_copies); SNAP(s, st_xfb_copies); SNAP(s, st_tokens);
    SNAP(s, st_finish); SNAP(s, st_bytes); SNAP(s, g_desync);
    g_shown_now = false;
}

void gx_debug(void) {
    printf("shown when drawn: %u pictures, not possible %u times, shown again %u times\n", st_shownow, st_shownot, st_again);
    printf("CP: ctrl %04X rp %08X wp %08X dist %X bp %08X bp_hit %d base %08X end %08X | PI fifo %08X-%08X wp %08X | "
           "PE ctrl %X token %04X | staged %u\n", cp_ctrl, cp_rp, cp_wp, cp_dist, cp_bp, cp_bp_hit, cp_base, cp_end,
           pi_base, pi_end, pi_wp, pe_ctrl, pe_token, nstage);
    for (u64 i = g_ntrail > 48 ? g_ntrail - 48 : 0; i < g_ntrail; i++) {
        printf("  cmd %02X len %6u vcd %06X vat %08X:", g_trail[i % 48].op, g_trail[i % 48].len, g_trail[i % 48].vcd,
               g_trail[i % 48].vat);
        for (int k = 0; k < 12; k++) printf(" %02X", g_trail[i % 48].head[k]);
        printf("\n");
    }
    if (nstage) {
        printf("staged head:");
        for (u32 i = 0; i < 16 && i < nstage; i++) printf(" %02X", stage[i]);
        u8 op = stage[0];
        if (op & 0x80) {
            u32 vat = op & 7, cnt = ((u32)stage[1] << 8) | stage[2];
            printf(" | draw vat %u count %u vertex size %u -> %u bytes; VCD %08X %08X VAT %08X %08X %08X",
                   vat, cnt, vertex_size(vat), 3 + cnt * vertex_size(vat), gx_cp[0x50], gx_cp[0x60],
                   gx_cp[0x70 + vat], gx_cp[0x80 + vat], gx_cp[0x90 + vat]);
        }
        printf("\n");
    }
}

/* the widescreen pause gate from the race's frame function (patch at 0x8002DFEC, r29 = game + 160): the frame takes
   its paused path when [[r29 + 364] + 160] or [r29 + 400] is set. Sent as BP 0x7E through the write-gather pipe
   (no GX command is half written there at that point), so it reaches the renderer in stream order, before the
   frame's first draw: the HUD no longer has one frame in the wrong layout when the game pauses or resumes. */
void snc_frame_pause(CPUState* c, u32 g) {
    int snc_view_full(void);
    if ((g_snc_wide == 1.0f && !snc_view_full()) || g - 0x80000000u > SNC_GAME_RAM - 0x400u) return;
    u32 a = be32(ram_at(g + 364)), paused = be32(ram_at(g + 400)) != 0;
    if (a - 0x80000000u < SNC_GAME_RAM - 0x200u && be32(ram_at(a + 160))) paused = 1;
    /* or the update counter [0x803EE16C] stood still for 0.1 s of guest time: the split-screen pause sets neither
       of the flags above (own full screen: its pause menu was pulled apart) */
    u32 tick = be32(ram_at(0x803EE16Cu));
    {   static int lg = -1, k; if (lg < 0) lg = getenv("SNC_PAUSELOG") != NULL;   /* (tests) */
        if (lg && ++k % 30 == 0) fprintf(stderr, "pauselog: frame g %08X [g+400] %08X a %08X [a+160] %08X tick %u%c", g,
                                          be32(ram_at(g + 400)), a, a - 0x80000000u < SNC_GAME_RAM - 0x200u ? be32(ram_at(a + 160)) : 0, tick, 10); }
    if (tick != g_pause_last_tick) { g_pause_last_tick = tick; g_pause_since = g_m.cycles; }
    if (snc_view_full() && g_m.cycles - g_pause_since > (u64)(CPU_HZ / 10)) paused = 1;
    /* or a menu is open: a menu button on screen (user 2026-11-26: the one-player pause menu sets neither flag above,
       so its button prompts were laid out as race HUD - moved to the edges, split). Not the stopped clock: online the
       race goes on - and there (an online session) not this either: START opens the game's quit box over the race,
       which goes on with its HUD at the edges (the box is a big panel: wide_2d keeps it whole) */
    bool ui_menu_open(void), net_in_session(void);
    static u64 menu_seen;
    if (ui_menu_open()) menu_seen = g_m.cycles ? g_m.cycles : 1;
    if (!net_in_session() && menu_seen && g_m.cycles - menu_seen < (u64)(CPU_HZ / 4)) paused = 1;   /* (screen changes: gaps of a few frames) */
    /* or the race's results: their rows' places and icons went to the left edge, the times stayed in the middle */
    { bool netmgr_results_up(void); if (netmgr_results_up()) paused = 1; }
    g_pause_seen = g_m.cycles ? g_m.cycles : 1;
    /* local split screen: its number of views with it (gfx_gl.c g_hud_views: the HUD is laid out per view) */
    int input_local_players(void);
    if (!snc_view_full() && !net_in_session()) { const int n = input_local_players(); if (n > 1) paused |= (u32)n << 8; }
    if (paused == gx_bp[0x7E]) return;
    snc_gx_gather8(c, 0x61);
    snc_gx_gather32(c, 0x7E000000u | paused);
}
