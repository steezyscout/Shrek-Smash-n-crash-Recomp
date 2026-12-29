#include "machine.h"
#include "registry.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

Machine g_m;

/* ---- events (few at a time: a small array kept sorted by due time) ---- */
u32 g_oc = 1, g_oc_want = 1;              /* (machine.h; the new one is taken between two dispatches) */
typedef struct { u64 due; EventFn fn; u32 arg; } Event;
static Event g_ev[4096];
static int g_nev;
static FILE* irqlog(void);

void m_schedule(u64 delay, EventFn fn, u32 arg) {
    if (g_nev >= 4096) { fprintf(stderr, "event queue full\n"); return; }
    u64 now = m_now(), due = now + delay;
    /* due before the running dispatch's budget ends: end it there (as the budget would have, had the event been
       known at the dispatch's start), so the event is handled at the same point whatever the dispatch boundaries */
    if (g_m.in_dispatch) {
        u64 end = g_m.cycles + (u64)(g_m.dc_start + 256) / g_oc;
        if (due < end) { s64 cut = (s64)(end - due) * g_oc; g_m.cpu->downcount -= cut; g_m.dc_start -= cut; }
    }
    int i = g_nev++;
    while (i > 0 && g_ev[i - 1].due > due) { g_ev[i] = g_ev[i - 1]; i--; }
    g_ev[i] = (Event){due, fn, arg};
}

/* SNC_SPEED statistics (per readout window) */
static u64 st_irq[16], st_dec, st_fpu, st_disp, st_ev, st_idle, st_hle;
const char* m_stats(void) {
    static char buf[256];
    static const char* nm[14] = {"gperr", "rsw", "di", "si", "exi", "ai", "dsp", "mi", "vi", "pe_tok", "pe_fin", "cp", "dbg", "hsp"};
    int n = snprintf(buf, sizeof buf, "idle %llu disp %lluk ev %lluk dec %llu fpu %llu irq", (unsigned long long)st_idle, (unsigned long long)st_disp / 1000,
                     (unsigned long long)st_ev / 1000, (unsigned long long)st_dec, (unsigned long long)st_fpu);
    for (int i = 0; i < 14; i++)
        if (st_irq[i] && n < (int)sizeof buf - 24) n += snprintf(buf + n, sizeof buf - n, " %s %llu", nm[i], (unsigned long long)st_irq[i]);
    memset(st_irq, 0, sizeof st_irq); st_dec = st_fpu = st_disp = st_ev = st_idle = 0;
    return buf;
}

void m_unschedule(EventFn fn) {
    int j = 0;
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].fn != fn) g_ev[j++] = g_ev[i];
    g_nev = j;
}

static void run_events(void) {
    while (g_nev && g_ev[0].due <= g_m.cycles) {
        Event e = g_ev[0];
        memmove(g_ev, g_ev + 1, (size_t)(--g_nev) * sizeof(Event));
        st_ev++;
        if (irqlog()) fprintf(irqlog(), "%llu ev %p due %llu\n", (unsigned long long)g_m.cycles, (void*)e.fn,
                              (unsigned long long)e.due);
        e.fn(e.due, e.arg);
    }
}

/* ---- PI interrupt controller ---- */
/* A device raising an interrupt while recompiled code runs (MMIO inside a loop) ends the current block at its
   next loop back-edge, so the interrupt is taken as soon as before. The forced amount is not counted as cycles. */
#define g_dc_bias g_m.dc_bias
#define DC_FORCE ((s64)1 << 40)
void pi_raise(u32 cause) {
    g_m.pi_cause |= cause;
    if (g_m.cpu && g_dc_bias == 0) { g_m.cpu->downcount -= DC_FORCE; g_dc_bias = DC_FORCE; }
}
void pi_clear(u32 cause) { g_m.pi_cause &= ~cause; }

/* ---- decrementer: counts down at the time base rate; exception when it goes from >= 0 to < 0 ---- */
static u32 g_dec_gen;
static void dec_fire(u64 now, u32 gen) { (void)now; if (gen == g_dec_gen) g_m.dec_pending = true; }

u32 m_dec_read(void) { return g_m.dec_value - (u32)(m_tb() - g_m.dec_set_tb); }

void m_dec_write(u32 v) {
    g_m.dec_value = v;
    g_m.dec_set_tb = m_tb();
    g_dec_gen++;
    m_unschedule(dec_fire);                       /* only the latest write counts */
    if (!(v & 0x80000000u)) m_schedule(((u64)v + 1) * TB_DIV, dec_fire, g_dec_gen);
}

/* ---- exceptions: what the OS's exception template does (0x800C7C28, copied to every vector by
   __OSInitExceptions): save r3-r5, CR, LR, CTR, XER, SRR0/1 into the current context, set its state bit 2,
   then rfi to OSExceptionTable[n] (0x80003000) with r3 = n, r4 = context, MSR | IR | DR. With MSR[RI] clear
   it goes to 0x800C7CC4 instead (unrecoverable). Entry state (SRR0/1, MSR) is set by ppc_take_exception. ---- */
static void os_template(u32 n) {
    CPUState* c = g_m.cpu;
    u32 phys = mem_read32(c, 0x800000C0u);
    u32 ctx = phys | 0x80000000u;
    mem_write32(c, ctx + 12, c->gpr[3]);
    mem_write32(c, ctx + 16, c->gpr[4]);
    mem_write32(c, ctx + 20, c->gpr[5]);
    mem_write16(c, ctx + 0x1A2, (u16)(mem_read16(c, ctx + 0x1A2) | 2));
    mem_write32(c, ctx + 0x80, c->cr);
    mem_write32(c, ctx + 0x84, c->lr);
    mem_write32(c, ctx + 0x88, c->ctr);
    mem_write32(c, ctx + 0x8C, c->xer);
    mem_write32(c, ctx + 0x198, c->srr0);
    mem_write32(c, ctx + 0x19C, c->srr1);
    u32 old_srr1 = c->srr1;
    c->srr1 = c->msr | 0x30u;
    c->gpr[3] = n;
    c->gpr[4] = mem_read32(c, 0x800000D4u);
    c->gpr[5] = old_srr1 & 2u;
    c->srr0 = (old_srr1 & 2u) ? mem_read32(c, 0x80003000u + 4 * n) : 0x800C7CC4u;
    c->msr = c->srr1;
    c->pc = c->srr0;
    c->exception = 0;
}

/* SNC_IRQLOG=path: every interrupt taken and every event run, with the guest time (comparing two builds) */
static FILE* irqlog(void) {
    static int init;
    static FILE* f;
    if (!init) { init = 1; const char* e = getenv("SNC_IRQLOG"); if (e) f = fopen(e, "w"); }
    return f;
}
u64 g_snc_irqs;                          /* interrupts and FP-unavailable traps delivered (nvis.c verify: a comparison
                                            window with one in it proves nothing) */
static void take_interrupt(u32 vector, u32 n) {
    g_snc_irqs++;
    CPUState* c = g_m.cpu;
    if (irqlog()) fprintf(irqlog(), "%llu irq %X pc %08X\n", (unsigned long long)g_m.cycles, vector, c->pc);
    ppc_take_exception(c, 0, vector, c->pc, 0);   /* SRR0 = next instruction, SRR1 = MSR, MSR = exception MSR */
    os_template(n);
}

static const char* g_stop;
/* stop m_run at a deterministic guest point (an event handler: the block exits as for an interrupt) */
void m_request_stop(const char* why) { g_stop = why; pi_raise(0); }


/* Synchronous exceptions raised by the recompiled code (ppc_take_exception already done). */
static bool sync_exception(void) {
    CPUState* c = g_m.cpu;
    u32 e = c->exception;
    if (e & PPC_EXC_SYSTEM_CALL) return snc_handle_exception(c);   /* write-buffer sync: no-op */
    if (e & PPC_EXC_FP_UNAVAILABLE) { st_fpu++; os_template(7); return true; } /* lazy FPU switching (OSThread) */
    static char buf[160];
    snprintf(buf, sizeof buf, "exception %08X (program cause %08X) at srr0 %08X, dar %08X", e,
             c->program_exception, c->srr0, c->dar);
    g_stop = buf;
    return false;
}

void m_init(CPUState* cpu) {
    memset(&g_m, 0, sizeof g_m);
    g_m.cpu = cpu;
    g_m.pi_cause = INT_RSWST;          /* reset switch not pressed */
    g_nev = 0;
    m_register_event(dec_fire, "dec");
    hw_init();
}

/* ---- idle-loop skipping (generated code calls snc_hook before the instructions listed in
   trial/dolrecomp_hooks.txt, DOLRECOMP_HOOKS). Where the game can only be waiting for an interrupt, the block's
   cycle budget is marked used up: the loop leaves at its next back-edge and guest time jumps to the next hardware
   event, exactly as if it had spun until then (deterministic; the waiting costs no host time). As Dolphin's idle
   skipping. ---- */
static u32 rd32(u32 a) { u8* p = ram_at(a & 0x03FFFFFFu); return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void idle_skip(CPUState* c) {
    if (c->downcount > -256) c->downcount = -256;
    st_idle++;
}
/* ---- THP video frames (THPVideoDecode 0x8015565C(file, tileY, tileU, tileV, work), single exit 0x8015589C) ----
   SNC_THPDUMP=n: save the first n frames' compressed input and the guest decoder's three output planes to
   trial/thp/ (reference data for the native decoder, thp.c). */
static struct { bool on; u32 file, ty, tu, tv; int n, max, skip, seen; } g_thpd = {.max = -1};
static void thp_dump_entry(CPUState* c) {
    if (g_thpd.max < 0) {                                     /* SNC_THPDUMP=count or first:count */
        const char* e = getenv("SNC_THPDUMP");
        g_thpd.max = 0;
        if (e) {
            const char* colon = strchr(e, ':');
            if (colon) { g_thpd.skip = atoi(e); g_thpd.max = atoi(colon + 1); }
            else g_thpd.max = atoi(e);
        }
    }
    if (g_thpd.seen++ < g_thpd.skip) return;
    if (g_thpd.n >= g_thpd.max) return;
    g_thpd.on = true;
    g_thpd.file = c->gpr[3]; g_thpd.ty = c->gpr[4]; g_thpd.tu = c->gpr[5]; g_thpd.tv = c->gpr[6];
}
static void thp_dump_exit(CPUState* c) {
    if (!g_thpd.on) return;
    g_thpd.on = false;
    const u8* in = ram_at(g_thpd.file & 0x03FFFFFFu);
    u32 len = 0, w = 0, h = 0;
    for (u32 i = 0; i + 1 < 0x100000; i++) {                  /* frame ends at EOI (FF D9); SOF0 has the size */
        if (in[i] == 0xFF && in[i + 1] == 0xC0) { h = (in[i + 5] << 8) | in[i + 6]; w = (in[i + 7] << 8) | in[i + 8]; }
        if (in[i] == 0xFF && in[i + 1] == 0xD9) { len = i + 2; break; }
    }
    char path[128];
    snprintf(path, sizeof path, "trial/thp/frame_%03d.bin", g_thpd.n);
    FILE* f = fopen(path, "wb");
    if (f) {
        u32 hdr[4] = {w, h, c->gpr[3], len};
        fwrite(hdr, 4, 4, f);
        fwrite(in, 1, len, f);
        fwrite(ram_at(g_thpd.ty & 0x03FFFFFFu), 1, w * h, f);
        fwrite(ram_at(g_thpd.tu & 0x03FFFFFFu), 1, w * h / 4, f);
        fwrite(ram_at(g_thpd.tv & 0x03FFFFFFu), 1, w * h / 4, f);
        fclose(f);
    }
    fprintf(stderr, "[thp] frame %d: %ux%u, %u bytes, result %u -> %s\n", g_thpd.n, w, h, len, c->gpr[3], path);
    g_thpd.n++;
}

/* Native THP decoding (thp.c): default on; SNC_THP=guest keeps the game's decoder; SNC_THPCHECK=1 runs both and
   compares the planes the game's decoder wrote with the native ones, frame by frame. */
int thp_decode_frame(const u8* f, u32 maxlen, u8* outy, u8* outu, u8* outv, u32* pw, u32* ph);
static int g_thp_mode = -1;                  /* 0 guest, 1 native, 2 check */
static u8* g_thpc[3];
static u32 g_thpc_w, g_thpc_h, g_thpc_ty, g_thpc_tu, g_thpc_tv;
static bool g_thpc_pending;
static u64 st_thp, g_thpc_frames, g_thpc_px, g_thpc_same;
static u32 g_thpc_max;
static u8* guest_ptr(u32 a, u32 n) {                   /* guest buffer -> host pointer, NULL if it leaves RAM */
    u32 o = a & 0x03FFFFFFu;
    return o + n <= g_m.cpu->ram_size ? ram_at(o) : NULL;
}
/* a film is playing: a THP frame was decoded in the last half second of guest time (ui.c / input.c: skipping a
   film with the mouse or the keyboard) */
static u64 g_thp_last;
bool thp_playing(void) { return g_thp_last && g_m.cycles - g_thp_last < CPU_HZ / 2; }
static bool thp_entry(CPUState* c) {
    g_thp_last = g_m.cycles ? g_m.cycles : 1;
    if (g_thp_mode < 0) {
        const char* e = getenv("SNC_THP");
        g_thp_mode = getenv("SNC_THPCHECK") ? 2 : (e && !strcmp(e, "guest")) ? 0 : 1;
    }
    thp_dump_entry(c);
    if (g_thp_mode == 0) return false;
    u32 in_off = c->gpr[3] & 0x03FFFFFFu;
    if (in_off >= g_m.cpu->ram_size) return false;
    const u8* in = ram_at(in_off);
    u32 maxlen = g_m.cpu->ram_size - in_off, w, h;
    if (g_thp_mode == 2) {
        if (!g_thpc[0]) for (int i = 0; i < 3; i++) g_thpc[i] = (u8*)malloc(1024 * 1024);
        if (thp_decode_frame(in, maxlen, g_thpc[0], g_thpc[1], g_thpc[2], &w, &h) == 0 && w * h <= 1024 * 1024) {
            g_thpc_pending = true; g_thpc_w = w; g_thpc_h = h;
            g_thpc_ty = c->gpr[4]; g_thpc_tu = c->gpr[5]; g_thpc_tv = c->gpr[6];
        }
        return false;                                          /* the game's decoder runs; compared at its exit */
    }
    /* native: decode straight into the game's planes (sizes from the frame header, checked against RAM) */
    u8* y = guest_ptr(c->gpr[4], 1), *u = guest_ptr(c->gpr[5], 1), *v = guest_ptr(c->gpr[6], 1);
    if (!y || !u || !v) return false;
    static u8* tmp[3];
    if (!tmp[0]) for (int i = 0; i < 3; i++) tmp[i] = (u8*)malloc(1024 * 1024);
    int r = thp_decode_frame(in, maxlen, tmp[0], tmp[1], tmp[2], &w, &h);
    if (r || w * h > 1024 * 1024 || !guest_ptr(c->gpr[4], w * h) || !guest_ptr(c->gpr[5], w * h / 4) ||
        !guest_ptr(c->gpr[6], w * h / 4)) {
        static int warned;
        if (!warned++) fprintf(stderr, "[thp] native decoder declined a frame (code %d): the game's decoder runs\n", r);
        return false;
    }
    memcpy(y, tmp[0], w * h); memcpy(u, tmp[1], w * h / 4); memcpy(v, tmp[2], w * h / 4);
    c->gpr[3] = 0;                                             /* THP_OK */
    c->pc = c->lr;
    st_thp++;
    return true;
}
static void thp_exit(CPUState* c) {
    thp_dump_exit(c);
    if (!g_thpc_pending) return;
    g_thpc_pending = false;
    u32 w = g_thpc_w, h = g_thpc_h, n[3] = {w * h, w * h / 4, w * h / 4}, ad[3] = {g_thpc_ty, g_thpc_tu, g_thpc_tv};
    u32 same = 0, total = 0, mx = 0;
    for (int p = 0; p < 3; p++) {
        const u8* g = guest_ptr(ad[p], n[p]);
        if (!g) return;
        for (u32 i = 0; i < n[p]; i++) {
            u32 d = g[i] > g_thpc[p][i] ? g[i] - g_thpc[p][i] : g_thpc[p][i] - g[i];
            same += d == 0;
            if (d > mx) mx = d;
        }
        total += n[p];
    }
    g_thpc_frames++; g_thpc_px += total; g_thpc_same += same;
    if (mx > g_thpc_max) g_thpc_max = mx;
    if (g_thpc_frames % 60 == 1 || mx > 1)
        fprintf(stderr, "[thpcheck] frame %llu: %.2f%% of pixels identical, max difference %u (all frames: %.3f%%, max %u)\n",
                (unsigned long long)g_thpc_frames, 100.0 * same / total, mx, 100.0 * g_thpc_same / g_thpc_px, g_thpc_max);
    (void)c;
}

/* interrupts enabled (mtmsr) or unmasked (PI mask) with one pending: end the running block at its next check
   point, exactly as a newly raised interrupt does, so it is taken at the same place however the code is split */
void snc_msr_ee(CPUState* c) {
    (void)c;
    if ((g_m.pi_cause & g_m.pi_mask & 0x3FFFu) || g_m.dec_pending) pi_raise(0);
}

/* mftb from the generated code: the time base now (exact within the dispatch) */
u32 snc_mftb(CPUState* c, u16 tbr, u32 cia) {
    u64 tb = m_tb();
    c->timebase = tb;
    return ppc_mftb(c, tbr, cia);
}

/* native versions of hot guest routines (hle.c): same effects as the generated code, see there. SNC_HLE=0 runs
   the generated code instead (for comparisons). */
u8 g_snc_hook_goto;
bool hle_sqrtf(CPUState* c);
bool hle_skin2(CPUState* c);
bool hle_skin3(CPUState* c);
static int g_hle = -1;

static inline bool sqrt_hook(CPUState* c) {
    /* sqrt(double) of the game's C library (fdlibm e_sqrt: a bit-by-bit integer loop, ~4% of race time).
       fdlibm's result is the correctly rounded square root, so for +finite and +-0 the host's sqrt gives the
       same bits; it returns in f1 (and leaves the value in f0). Negative, inf and NaN inputs run the guest
       code (PowerPC NaN encodings). */
    f64 x = c->fpr[1];
    if (x == 0.0 || (x > 0.0 && isfinite(x))) {
        f64 r = x == 0.0 ? x : sqrt(x);
        c->fpr[1] = r;
        c->fpr[0] = r;
        c->pc = c->lr;
        st_hle++;
        return true;
    }
    return false;
}
#ifdef SNC_HOOKCOUNT   /* (tests, never in a real build) how often each hooked address runs: "hookcount: address times" at the end */
static u32 g_hcnt[(0x80400000u - 0x80000000u) / 4];
void hookcount_out(void) { for (u32 i = 0; i < sizeof g_hcnt / 4; i++) if (g_hcnt[i]) fprintf(stderr, "hookcount: %08X %u%c", 0x80000000u + i * 4, g_hcnt[i], 10); }
#define HOOKCOUNT(a) do { if ((a) < 0x80400000u) g_hcnt[((a) - 0x80000000u) / 4]++; } while (0)
#else
#define HOOKCOUNT(a) ((void)0)
#endif
bool snc_hook(CPUState* c, u32 a) {
    HOOKCOUNT(a);
    if (g_hle < 0) { const char* e = getenv("SNC_HLE"); g_hle = !(e && !strcmp(e, "0")); }
    /* hooks read, write and save the FP registers: the running thread's own first (not in the idle waits below) */
    if (!(c->msr & 0x2000u) && a != 0x80287314u && a != 0x800D2EA8u && a != 0x80070B6Cu && a != 0x80070C10u) m_own_fpu(c);
    /* the ones that run most, first (hundreds to a thousand times a picture; the chain below is ~100 comparisons long) */
    switch (a) {
    case 0x800A198C: return sqrt_hook(c);
    case 0x800EC98C: { bool natframe_hook(CPUState*); return natframe_hook(c); }
    case 0x801788A8: { void ui_button_update(CPUState*); ui_button_update(c); return false; }
    case 0x800A226C: return g_hle && hle_sqrtf(c);
    case 0x80127D9C: { bool natlight_hook(CPUState*); return natlight_hook(c); }
    case 0x8008B7E8: { bool smooth_visual_hook(CPUState*); return smooth_visual_hook(c); }
    case 0x800AFA6C: { bool snc_view_rng(CPUState*); return snc_view_rng(c); }
    case 0x8014D53C: case 0x801449D8: case 0x80144858: case 0x8014C5A8: case 0x8014C48C: { bool tool_hook(CPUState*, u32); return tool_hook(c, a); }
    case 0x8007FF70: case 0x80166854: case 0x80166870: case 0x80166878: case 0x8016664C: case 0x801665D8: case 0x801667E8: {
        bool natover_hook(CPUState*, u32); return natover_hook(c, a); }   /* the transparent sort, the overlap pass (natover.c) */
    default: break;
    }
    if (a == 0x80146438) {                                /* one object of a view's world */
        bool snc_view_obj(CPUState*);
        if (snc_view_obj(c)) return true;                 /* own view only: another view's (views.c) */
        { bool tool_hook(CPUState*, u32); tool_hook(c, a); }   /* the SnC tool: objects kept clear of the x-ray tint (never skips) */
        bool natdraw_hook(CPUState*); return natdraw_hook(c);   /* native per-object draw glue */
    }   /* native per-object draw glue */
    if (a == 0x800B4F40) { void packsizes_tick(void); packsizes_tick(); bool net_loop_top(CPUState*); if (net_loop_top(c)) return true; void vi_loop_top(void); vi_loop_top(); return false; }   /* (packs' trolls: packsizes.c) */  /* main loop top: ticks (net.c) */
    if (a == 0x801388B4 || a == 0x8013ED8C || a == 0x80287AB8) {   /* a model / particle quads / a skinned model: the SnC
                                                                  tool's marks (objects clear of its x-ray tint; never skips) */
        bool tool_hook(CPUState*, u32); tool_hook(c, a);
    }
    if (a == 0x801388B4) { bool natom_begin(CPUState*); return natom_begin(c); }   /* default atomic pipeline */
    if (a == 0x80138A08) { void natom_end(CPUState*); natom_end(c); return false; }
    if (a == 0x80138908) { void natom_cb(CPUState*); natom_cb(c); return false; }
    if (a == 0x8012825C || a == 0x801282EC) { void natom_reinstance(CPUState*); natom_reinstance(c); return false; }
    if (a == 0x8014D16C) { bool nvis_loop(CPUState*); return nvis_loop(c); }      /* native visibility pass */
    if (a == 0x8014D438) { bool nvis_exit(CPUState*); return nvis_exit(c); }
    if (a == 0x801051DC) { void tool_cam_end(CPUState*); tool_cam_end(c); return false; }   /* RwCameraEndUpdate: the SnC tool (tool.c) */
    if (a == 0x801C0C14) { void behaviours_body_step(CPUState*); behaviours_body_step(c); }   /* board_floor */
    if (a == 0x8004BC1C) { void smooth_late_reactions(CPUState*); smooth_late_reactions(c); }   /* hit sounds that came too late (smooth.c) */
    if (a == 0x801C0C14 || a == 0x80092D6C || a == 0x80045CC0 || a == 0x8004BC1C || a == 0x80105204 || a == 0x8014CE5C ||
        a == 0x800513D4 || a == 0x80144858 || a == 0x801449D8 || a == 0x8014C48C || a == 0x8014C5A8 || a == 0x801053F0 ||
        a == 0x8014D114 || a == 0x8014D53C || a == 0x800530CC || a == 0x80047768) { bool tool_hook(CPUState*, u32); return tool_hook(c, a); }   /* the SnC tool (tool.c, tool_game.c) */
    if (a == 0x8004F31C || a == 0x8004F990) { void snc_entnet_effect(CPUState*, u32); snc_entnet_effect(c, a); return false; }   /* a racer's effect flags (net.c) */
    if (a >= 0x8006C2E4 && a <= 0x8006D16C) { bool netmgr_hook(CPUState*, u32); return netmgr_hook(c, a); }   /* the game's network manager (netmgr.c) */
    if (a == 0x8003C0FC || a == 0x8003BEB0 || a == 0x8003B578 || a == 0x8003B6FC || a == 0x8016EE40 || a == 0x8016EE54 ||
        a == 0x800439C8 || a == 0x800438F8 || a == 0x8000FE90 || a == 0x80010028 || a == 0x80059E84 || a == 0x8004DBB0 || a == 0x8004DEA4 || a == 0x8015DC90 || a == 0x8015DE28 || a == 0x8016377C || a == 0x801638B4 || a == 0x80053008 || a == 0x80055170 || a == 0x8004B2F0 || a == 0x8004B64C || a == 0x8004B9D4 || a == 0x80052A58 || a == 0x80052B20 || a == 0x80052C50 || a == 0x80052D08 || a == 0x80034DB8 || a == 0x80034CEC || a == 0x80034E80 || a == 0x80052E00 || a == 0x80052DC0 || a == 0x80052DE0) {
        bool netmgr_entity_hook(CPUState*, u32);
        if (a != 0x800438F8) return netmgr_entity_hook(c, a);   /* online screens (netmgr.c) */
        if (netmgr_entity_hook(c, a)) return true;        /* (the item roll: online forcing first, then a pack's odds) */
        bool itemodds_hook(CPUState*); return itemodds_hook(c);   /* track packs' item odds (itemodds.c) */
    }
    if (a == 0x80054D8C || a == 0x80054F84) { bool itemodds_give_hook(CPUState*, u32); return itemodds_give_hook(c, a); }   /* an item given: Clobberin' Time with one throw (itemodds.c) */
    if (a == 0x800462B0) { bool respawn_build_hook(CPUState*); return respawn_build_hook(c); }   /* the respawn candidates: packs' own respawn points (respawn.c) */
    if (a == 0x8004E12C) { bool respawn_copy_hook(CPUState*); return respawn_copy_hook(c); }
    if (a == 0x80085F78) { bool surfaces_drag_hook(CPUState*); return surfaces_drag_hook(c); }   /* a kart's drag: packs' Custom surfaces (surfaces.c) */
    if (a == 0x800856E4) { bool surfaces_engine_hook(CPUState*); return surfaces_engine_hook(c); }   /* a kart's engine: (surfaces.c) */
    if (a == 0x80049C7C) { bool smooth_voice_follow(CPUState*); return smooth_voice_follow(c); }   /* voice lines follow their racer (smooth.c) */
    if (a == 0x8007FDCC) { bool smooth_statelog(CPUState*); return smooth_statelog(c); }   /* (tests) sound state changes (smooth.c) */
    if (a == 0x8007EB78) { bool smooth_picklog(CPUState*); return smooth_picklog(c); }   /* (tests) sound script random picks (smooth.c) */
    if (a == 0x8009AF18) { bool smooth_water_steps(CPUState*); return smooth_water_steps(c); }   /* water: once a physics step (smooth.c) */
    if (a == 0x80098194) { bool smooth_water_drag(CPUState*); return smooth_water_drag(c); }
    if (a == 0x8008FF54) { bool smooth_steer(CPUState*); return smooth_steer(c); }   /* a kart's steering and acceleration, smoothed by time (smooth.c) */
    if (a == 0x8016B160) { bool smooth_bot_decide(CPUState*); return smooth_bot_decide(c); }   /* a bot's decision delay, by time (smooth.c) */
    if (a == 0x8008DE30) { bool smooth_accel_time(CPUState*); return smooth_accel_time(c); }
    if (a == 0x8008DEA0) { bool smooth_accel(CPUState*); return smooth_accel(c); }
    if (a == 0x80034C88) { bool smooth_mine_update(CPUState*); return smooth_mine_update(c); }   /* a set-off pumpkin's update: its time (smooth.c) */
    if (a == 0x80034CB4) { bool smooth_mine_sound(CPUState*); return smooth_mine_sound(c); }     /* ... its sound: once a 60th above 60 Hz */
    if (a == 0x80088F64) { bool movehit_follow(CPUState*); return movehit_follow(c); }   /* a mover's collision steered to its bone: packs' movers exactly (movehit.c) */
    if (a == 0x8008B7E8) { bool smooth_visual_hook(CPUState*); return smooth_visual_hook(c); }   /* a physics object's drawn matrix: thrown items between steps (smooth.c) */
    if (a == 0x80149AA4) { void packsizes_bones(CPUState*); packsizes_bones(c); return false; }   /* a model's world bones about to be made: packs' sizes (packsizes.c) */
    if (a == 0x80092500) { void movehit_controls(CPUState*); movehit_controls(c); bool botloop_controls(CPUState*); return botloop_controls(c); }   /* a racer's controls: AI racers on packs' loops (botloop.c) */
    if (a == 0x8018B440) { bool botroute_locate(CPUState*); bool respawn_locate_hook(CPUState*); if (botroute_locate(c)) return true; return respawn_locate_hook(c); }   /* the racing-line lookup: a NaN position respawns instead of hanging (respawn.c) */   /* the respawn record's update: packs' surfaces that do not update it (respawn.c) */

    if (a == 0x8016D024) { bool botloose_target(CPUState*); return botloose_target(c); }  /* an AI racer's steering point is found: its drift across the line (botloose.c) */
    if (a == 0x8016CC00) { bool botroute_plan(CPUState*); return botroute_plan(c); }      /* an AI racer starts a route plan: its ways at the splits (botroute.c) */
    if (a == 0x8018BDA4) { bool botroute_search(CPUState*); return botroute_search(c); }  /* a route search's step: that racer's ways (botroute.c) */
    if (a == 0x8000C880) { void botloose_ai(CPUState*); bool botroute_ai(CPUState*); botloose_ai(c); return botroute_ai(c); }          /* an AI racer's update: its ways (botroute.c) */
    if (a == 0x8016B418) { bool aigate_progress_mean(CPUState*); return aigate_progress_mean(c); }   /* an AI's progress mean above 60 Hz: per time, not per field (aigate.c) */
    if (a == 0x80099F38 || a == 0x80099F88) { bool logiclog_hook(CPUState*, u32); logiclog_hook(c, a); return false; }   /* a world animation resumes (logged) */
    if (a == 0x8002C09C || a == 0x80099EFC || a == 0x800100D4 || a == 0x800100F4 || a == 0x8005B94C || a == 0x8005B9B4 || a == 0x8005B688 ||
        a == 0x8015E5C8 || a == 0x8015E5E8 || a == 0x80166B10 || a == 0x80166B4C || a == 0x80166B90 || a == 0x801689CC || a == 0x80168A80 || a == 0x8004497C ||
        a == 0x8003E008 || a == 0x8003E0AC) {
        bool logiclog_hook(CPUState*, u32); return logiclog_hook(c, a);   /* level logic inputs: SNC_LOGICLOG (logiclog.c) */
    }
    if (a == 0x8015DDCC) { bool netmgr_server_event(CPUState*); return netmgr_server_event(c); }   /* a server-only entity event (netmgr.c) */
    if (a == 0x80127D9C) { bool natlight_hook(CPUState*); return natlight_hook(c); }   /* lighting callback (natlight.c) */
    if (a == 0x80074188) { bool nfx_strips_hook(CPUState*); return nfx_strips_hook(c); }   /* screen strips effect (nfx.c) */
    if (a == 0x800742F8) { bool nfx_strips_end_hook(CPUState*); return nfx_strips_end_hook(c); }
    if (a == 0x80077444) { bool natpart_hook(CPUState*); return natpart_hook(c); }   /* particle update loop (natpart.c) */
    if (a == 0x8024A774) { bool natsort_hook(CPUState*); return natsort_hook(c); }   /* qsort: the draw-list sort (natsort.c) */
    if (a == 0x8013ED8C) { bool natpq_hook(CPUState*); return natpq_hook(c); }   /* PTank particle quads (natpq.c) */
    if (a == 0x800EC98C) { bool natframe_hook(CPUState*); return natframe_hook(c); }   /* frame LTM sync (natframe.c) */
    if (a == 0x80077BE4) { bool natpart_exit_hook(CPUState*); return natpart_exit_hook(c); }
    if (a == 0x800AFA6C) { bool snc_view_rng(CPUState*); return snc_view_rng(c); }   /* the game's LCG (views.c) */
    if (a == 0x8014D92C || a == 0x8014DA20 || a == 0x8014DC64 || a == 0x801463B4) {   /* one list of a view's world */
        { bool tool_hook(CPUState*, u32); tool_hook(c, a); }   /* the SnC tool: which list is drawn (never skips) */
        bool snc_view_list(CPUState*, u32);
        if (snc_view_list(c, a)) return true;
    }
    if (a == 0x8014DFB0 || a == 0x80079ECC) {             /* a view's list drawing / characters + effects */
        bool snc_view_skip(CPUState*, u32);
        if (snc_view_skip(c, a)) return true;             /* own view only (views.c) */
    }
#ifdef SNC_NETX_STUDY   /* debug study build only (netx.c, trial/dolrecomp_dbg_hooks.txt) */
    if (a == 0x8007319C || a == 0x80079ECC || a == 0x8014DFB0) { bool snc_netx_draw(CPUState*, u32); return snc_netx_draw(c, a); }
#endif
    if (a == 0x80287AB8) { bool skin_begin(CPUState*); return skin_begin(c); }     /* skinning off the game thread */
    if (a == 0x80287C9C) { void skin_after(CPUState*); skin_after(c); return false; }
    if (a == 0x8028BA70) return g_hle && hle_skin2(c);
    if (a == 0x8028BDA8) return g_hle && hle_skin3(c);
    if (a == 0x800A226C) return g_hle && hle_sqrtf(c);
    if (a == 0x80072780) { g_reg_hook_calls[0]++; registry_lookup_hook(); return false; }   /* extra types' lists */
    /* pack character behaviours (behaviours.c): nothing happens without pack types */
    if (a == 0x8004A994) { void behaviours_update(CPUState*); behaviours_update(c); return false; }
    if (a == 0x800508B8) { bool behaviours_attacked(CPUState*); return behaviours_attacked(c); }
    if (a == 0x80055CE8) { void behaviours_podium(CPUState*); behaviours_podium(c); return false; }
    if (a == 0x801819E0) { bool registry_strip_hook(CPUState*); return registry_strip_hook(c); }   /* track strip */
    if (a == 0x80185664) { g_reg_hook_calls[1]++; bool registry_unlock_hook(CPUState*); return registry_unlock_hook(c); }
    if (a == 0x801788A8) { void ui_button_update(CPUState*); ui_button_update(c); return false; }   /* menus: mouse, overlay */
    if (a == 0x801686A8) { bool settings_text_hook(CPUState*); return settings_text_hook(c); }   /* Options > Video */
    if (a == 0x8015D4BC) { void settings_output_hook(CPUState*); settings_output_hook(c);
                           bool netmgr_take_skip(void);                 /* (an online row locked: its links do not run) */
                           if (netmgr_take_skip()) { c->pc = (u32)c->lr; return true; }
                           void snc_entnet_output(CPUState*); snc_entnet_output(c); return false; }
    if (a == 0x8015565C) return thp_entry(c);
    if (a == 0x8015589C) { thp_exit(c); return false; }
    if (!(c->msr & 0x8000u)) return false;                 /* interrupts off: nothing can wake it */
    u32 runq = rd32(0x803EEC78);                           /* OS RunQueueBits: bit 31 - priority per ready queue */
    switch (a) {
    case 0x80287314: {                                     /* skin posed-buffer destructor 0x802872B0: waits for
                                                              the GPU to pass the entry's draw-sync token (0x800FA5E8
                                                              per iteration). The token lies past the CP breakpoint,
                                                              so only an interrupt moves it: skip to the next event
                                                              when the check (computed here: PE token, frame counter
                                                              r13-31312) says not yet */
        u32 gx_pe_read16(u32 off);
        u32 tok = gx_pe_read16(0x0E) & 0xFFFF, cur = rd32(0x803F58A0u - 31312) >> 16, stamp = rd32(c->gpr[31] + 24) >> 16;
        bool passed;
        if (tok >= 0xE000) passed = false;
        else if (cur >= tok) passed = stamp <= tok || stamp > cur;
        else passed = stamp > cur && stamp <= tok;
        if (!passed) idle_skip(c);
        break;
    }
    case 0x800D2EA8:                                       /* OS idle loop in SelectThread: no thread is ready */
        if (runq == 0) idle_skip(c);
        break;
    case 0x80070B6C:                                       /* game's polling thread: OSYieldThread in its wait */
    case 0x80070C10: {                                     /* loops. With no other ready thread at its priority
                                                              the yield returns at once and it spins until an
                                                              interrupt changes something */
        u32 th = rd32(0x800000E4), prio = rd32(th + 0x2D0);
        if (prio < 32 && !(runq & (0x80000000u >> prio))) idle_skip(c);
        break;
    }
    default: break;
    }
    return false;
}

/* Indirect call from generated code (blrl / bctrl, DolRecomp emitter): run the target's chunk directly; the
   caller resumes in place if the callee returns to it, otherwise it returns to the dispatcher with pc as left. */
/* indirect calls (blrl / bctrl: the game's C++ virtual calls) need the C function holding the target. With one C
   function per guest function (2026-11-23) the generated lookup scans runs of ~11,800 small functions: 3.8% of
   the game thread at 240 Hz. A flat table instead, one entry per instruction word of the text sections, filled
   once from that lookup (5.3 MB). Other addresses still take the lookup. */
int g_snc_qfast = 1;                    /* snc_cpu.h psq_st fast path for quantized FIFO data */
__attribute__((constructor)) static void qfast_init(void) { const char* e = getenv("SNC_QFAST"); if (e && *e == '0') g_snc_qfast = 0; }
static DolRecompFunction* g_fn_tab;
#define FN_TAB_LO 0x80003100u
#define FN_TAB_HI 0x802AA2A0u
static void fn_tab_init(void) {
    u32 n = (FN_TAB_HI - FN_TAB_LO) / 4u;
    g_fn_tab = (DolRecompFunction*)malloc(sizeof(DolRecompFunction) * n);
    if (!g_fn_tab) return;
    for (u32 i = 0; i < n; i++) g_fn_tab[i] = dolrecomp_find_original(FN_TAB_LO + 4u * i);
}
void snc_dyncall(CPUState* c) {
    u32 o = c->pc - FN_TAB_LO;
    DolRecompFunction fn;
    if (o < FN_TAB_HI - FN_TAB_LO && !(o & 3u)) {
        if (__builtin_expect(!g_fn_tab, 0)) fn_tab_init();
        fn = g_fn_tab ? g_fn_tab[o >> 2] : dolrecomp_find_original(c->pc);
    } else fn = dolrecomp_find_original(c->pc);
    if (fn) fn(c);
}
/* dolrecomp_call with the flat table: the dispatcher's and m_call_guest's entries took the generated run scan too
   (1.7% of the game thread at 240 Hz, 2026-11-23). Same order (replacement hook, host call, the function); other
   addresses (and a text address without code) keep dolrecomp_call, which also handles physical aliases. */
static inline int snc_rcall(CPUState* c, u32 a) {
    u32 o = a - FN_TAB_LO;
    if (o < FN_TAB_HI - FN_TAB_LO && !(o & 3u)) {
        if (__builtin_expect(!g_fn_tab, 0)) fn_tab_init();
        DolRecompFunction fn = g_fn_tab ? g_fn_tab[o >> 2] : NULL;
        if (fn) {
            c->pc = a;
            if (dolrecomp_dispatch_replacement(c, a)) return 1;
            if (c->host_call && ppc_host_call(c, a)) return 1;
            c->pc = a;
            fn(c);
            return 1;
        }
    }
    return dolrecomp_call(c, a);
}

/* Lazy FPU switching, inline: the first FP instruction of a thread after a switch finds MSR[FP] clear. As the
   hardware, that raises the FP-unavailable exception with SRR0 = the instruction; the OS handler swaps the FPU
   context and rfi's back to it with FP enabled. Here the handler runs nested, right away, and the instruction then
   continues in place, so the generated code needs no resume point at FP instructions. Cycles of the handler are
   counted; the interrupted block's own downcount is kept. Interrupts are not taken inside (the handler runs with
   EE clear); due events still run. */
bool snc_fp_unavailable(CPUState* c, u32 cia) {
    s64 dc = c->downcount, bias = g_dc_bias, start = g_m.dc_start;
    /* the outer block's cycles so far go into `cycles` now; it resumes with a fresh start mark */
    s64 outer_used = start - dc - bias;
    if (outer_used > 0) g_m.cycles += (u64)outer_used / g_oc;
    st_fpu++;
    g_snc_irqs++;
    ppc_take_exception(c, PPC_EXC_FP_UNAVAILABLE, 0x800, cia, 0);
    os_template(7);
    for (int guard = 0; !(c->pc == cia && (c->msr & 0x2000u)); guard++) {
        if (guard > 100000) { fprintf(stderr, "[cpu] FP-unavailable handler did not return to %08X\n", cia); abort(); }
        g_m.in_dispatch = false;
        c->timebase = m_tb();
        c->downcount = 4096;
        g_dc_bias = 0;
        s64 before = c->downcount;
        u32 pc = c->pc;
        g_m.dc_start = before;
        g_m.in_dispatch = true;
        if (!snc_rcall(c, pc) || (c->pc == pc && c->downcount == before && !c->exception)) {
            fprintf(stderr, "[cpu] FP-unavailable handler: no code at %08X\n", pc);
            abort();
        }
        s64 used = g_m.dc_start - c->downcount - g_dc_bias;
        g_m.in_dispatch = false;
        g_m.cycles += used > (s64)g_oc ? (u64)used / g_oc : 1;
        if (c->exception && !sync_exception()) { fprintf(stderr, "[cpu] %s\n", g_stop); abort(); }
        if (g_nev && g_ev[0].due <= g_m.cycles) run_events();
    }
    /* the outer block goes on: its cycles so far are in `cycles`, it counts from here */
    c->downcount = dc;
    g_dc_bias = bias;
    g_m.dc_start = dc + bias;
    g_m.in_dispatch = true;
    return true;
}

/* The same swap for runtime code (m_own_fpu, machine.h). After a thread switch the FP registers still hold the other
   thread's values until the next FP instruction. A hook that ran in between and saved them around a guest call put
   the other thread's values back over the swapped-in ones: the race HUD's lap timer (0x8004AB20, f30 = the frame's
   time) got the sound thread's f30 = 1000000 seconds added (user 2026-12-25: "277:xx:xx.xx"; the voice line hook
   0x80049C7C since 2026-12-11). No instruction address: the handler returns to a sentinel, pc is kept. */
#define OWN_FPU_RET 0x80000104u
void m_own_fpu_swap(CPUState* c) {
    const u32 pc = c->pc;
    snc_fp_unavailable(c, OWN_FPU_RET);
    c->pc = pc;
}

/* Call a guest function from native runtime code that runs inside a dispatch (a hook): run from `func` with LR =
   a sentinel until it returns there, the same nested way as the FP-unavailable handler above (cycles counted,
   events run, no interrupts taken). The caller sets the argument registers and saves / restores whatever guest
   registers it must keep. */
#define GUEST_CALL_RET 0x80000104u          /* never executed: the loop stops when pc reaches it */
void m_call_guest(CPUState* c, u32 func) {
    s64 dc = c->downcount, bias = g_dc_bias, start = g_m.dc_start;
    s64 outer_used = start - dc - bias;
    if (outer_used > 0) g_m.cycles += (u64)outer_used / g_oc;
    c->lr = GUEST_CALL_RET;
    c->pc = func;
    for (int guard = 0; c->pc != GUEST_CALL_RET; guard++) {
        if (guard > 10000000) { fprintf(stderr, "[cpu] guest call %08X did not return (at %08X, lr %08X)\n", func, c->pc, (u32)c->lr); abort(); }
        g_m.in_dispatch = false;
        c->timebase = m_tb();
        c->downcount = 4096;
        g_dc_bias = 0;
        s64 before = c->downcount;
        u32 pc = c->pc;
        g_m.dc_start = before;
        g_m.in_dispatch = true;
        if (!snc_rcall(c, pc) || (c->pc == pc && c->downcount == before && !c->exception)) {
            fprintf(stderr, "[cpu] guest call %08X: no code at %08X\n", func, pc);
            abort();
        }
        s64 used = g_m.dc_start - c->downcount - g_dc_bias;
        g_m.in_dispatch = false;
        g_m.cycles += used > (s64)g_oc ? (u64)used / g_oc : 1;
        if (c->exception && !sync_exception()) { fprintf(stderr, "[cpu] %s\n", g_stop); abort(); }
        if (g_nev && g_ev[0].due <= g_m.cycles) run_events();
    }
    c->downcount = dc;
    g_dc_bias = bias;
    g_m.dc_start = dc + bias;
    g_m.in_dispatch = true;
}

/* SNC_DISPSTAT=1: which guest addresses the dispatcher is entered at (and where those blocks left off) */
static int g_dispstat = -1;
static struct { u32 pc, out; u64 n; } g_ds[1 << 16];
static void dispstat_add(u32 pc, u32 out) {
    u32 h = (pc * 2654435761u ^ out * 40503u) >> 16;
    for (;;) {
        if (g_ds[h].n == 0) { g_ds[h].pc = pc; g_ds[h].out = out; }
        if (g_ds[h].pc == pc && g_ds[h].out == out) { g_ds[h].n++; return; }
        h = (h + 1) & 0xFFFF;
    }
}
static int ds_cmp(const void* a, const void* b) {
    u64 x = ((const typeof(g_ds[0])*)a)->n, y = ((const typeof(g_ds[0])*)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}
void m_dispstat_report(void) {
    if (g_dispstat <= 0) return;
    qsort(g_ds, 1 << 16, sizeof g_ds[0], ds_cmp);
    u64 tot = 0;
    for (int i = 0; i < (1 << 16); i++) tot += g_ds[i].n;
    printf("dispatches: %llu; top entry -> exit pairs:\n", (unsigned long long)tot);
    for (int i = 0; i < 40 && g_ds[i].n; i++)
        printf("  %5.2f%%  %08X -> %08X\n", 100.0 * g_ds[i].n / tot, g_ds[i].pc, g_ds[i].out);
}

const char* m_run(u64 max_blocks) {
    CPUState* c = g_m.cpu;
    g_stop = NULL;
    if (g_dispstat < 0) g_dispstat = getenv("SNC_DISPSTAT") != NULL;
    for (u64 b = 0; b < max_blocks; b++) {
        if (c->pc == 0x80000108u) { void snc_view_draw_ret(CPUState*); snc_view_draw_ret(c); }   /* views.c */
        if (c->pc == 0x8000010Cu) { void snc_entnet_send(CPUState*); snc_entnet_send(c); c->pc = c->lr; }   /* net.c: the game's send callback */
        /* net.c: a received message was handled. Again while it lands here: a message the client skips (one it ran
           itself, its own trigger relayed back) returns straight to this address without running any game code, and
           two such in a row left pc here for the dispatcher ('no recompiled code at 80000110': an online client
           closed at the Swamp's triggers). Capped: a stuck return would otherwise loop for ever. */
        for (int n = 0; (c->pc == 0x80000110u || c->pc == 0x80000114u) && n < 1024; n++) {
            if (c->pc == 0x80000114u) { void netmgr_call_ret(CPUState*); netmgr_call_ret(c); }   /* netmgr.c: a chain of calls */
            else { void snc_entnet_recv_ret(CPUState*); snc_entnet_recv_ret(c); }
        }
        { extern int g_tl_on; void tl_watch(void); if (g_tl_on > 0) tl_watch(); }   /* (tests: lagtest.c) */
        c->timebase = m_tb();
        /* cycle budget: call-free loops in the generated code run until the next event is due (they exit at a
           back-edge once downcount <= -DOLRECOMP_C_LOOP_CYCLE_BUDGET), instead of one iteration per dispatch */
        s64 budget = 1 << 20;
        if (g_nev) {
            u64 due = g_ev[0].due;
            budget = due > g_m.cycles ? (s64)(due - g_m.cycles) : 0;
            if (budget > (1 << 20)) budget = 1 << 20;
        }
        g_oc = g_oc_want;
        c->downcount = budget * g_oc - 256;
        g_dc_bias = 0;
        s64 before = c->downcount;
        u32 pc = c->pc;
        g_m.dc_start = before;
        g_m.in_dispatch = true;
        int ran = snc_rcall(c, pc);
        g_m.in_dispatch = false;
        if (!ran) {
            static char buf[96];
            snprintf(buf, sizeof buf, "no recompiled code at %08X", pc);
            return buf;
        }
        if (c->pc == pc && c->downcount == before && !c->exception) {
            /* the chunk has no switch case for this address (code generated with DOLRECOMP_ENTRIES): add it to
               tools/entries.py's rules and recompile */
            static char buf[128];
            snprintf(buf, sizeof buf, "no entry point at %08X (lr %08X): missing from the recompiler's entry list", pc,
                     c->lr);
            return buf;
        }
        {   /* the first few chunk-call depth fallbacks (a deep nest of direct chunk calls): where */
            extern unsigned dolrecomp_call_fallbacks;
            static unsigned seen;
            if (dolrecomp_call_fallbacks != seen && seen < 5) {
                seen = dolrecomp_call_fallbacks;
                fprintf(stderr, "[cpu] chunk call depth limit hit: pc %08X lr %08X (from %08X)\n", c->pc, c->lr, pc);
            }
        }
        s64 used = g_m.dc_start - c->downcount - g_dc_bias;   /* dc_start: the nested FP handler may move it */
        g_dc_bias = 0;
        {   /* SNC_DISPTRACE=from:to (cycles): every dispatch in that window, to the SNC_IRQLOG file */
            static int init;
            static u64 t0, t1;
            if (!init) { init = 1; const char* e = getenv("SNC_DISPTRACE"); if (e) { t0 = strtoull(e, NULL, 10); const char* c2 = strchr(e, ':'); t1 = c2 ? strtoull(c2 + 1, NULL, 10) : ~0ull; } }
            if (t1 && g_m.cycles >= t0 && g_m.cycles <= t1 && irqlog())
                fprintf(irqlog(), "%llu disp %08X -> %08X used %lld msr %08X pi %X/%X\n", (unsigned long long)g_m.cycles,
                        pc, c->pc, (long long)used, c->msr, g_m.pi_cause, g_m.pi_mask);
        }
        if (used <= 0) { static u64 zero; if (++zero <= 5 || zero % 100000 == 0) fprintf(stderr, "[cpu] dispatch at %08X used %lld cycles (exit %08X) #%llu\n", pc, (long long)used, c->pc, (unsigned long long)zero); }
        if (g_oc == 1) g_m.cycles += used > 0 ? (u64)used : 1;
        else { static u64 rem; rem += used > 0 ? (u64)used : 1; g_m.cycles += rem / g_oc; rem %= g_oc; }
        g_m.blocks++;
        if (g_dispstat) dispstat_add(pc, c->pc);
        st_disp++;
        if (c->exception && !sync_exception()) return g_stop;
        if (g_nev && g_ev[0].due <= g_m.cycles) run_events();
        if (c->msr & 0x8000u) {            /* MSR[EE] */
            if (g_m.dec_pending) { g_m.dec_pending = false; st_dec++; take_interrupt(0x900, 8); }
            else if (g_m.pi_cause & g_m.pi_mask & 0x3FFFu) {
                u32 a = g_m.pi_cause & g_m.pi_mask & 0x3FFFu;
                for (int i = 0; i < 14; i++) if (a & (1u << i)) st_irq[i]++;
                take_interrupt(0x500, 4);
            }
        }
        if (g_stop) return g_stop;
    }
    return "block budget reached";
}

/* ---- savestates ---- */
#include "snap.h"

static struct { EventFn fn; const char* name; } g_evnames[32];
static int g_nevnames;

void m_register_event(EventFn fn, const char* name) {
    for (int i = 0; i < g_nevnames; i++) if (g_evnames[i].fn == fn) return;
    if (g_nevnames < 32) { g_evnames[g_nevnames].fn = fn; g_evnames[g_nevnames].name = name; g_nevnames++; }
}

/* the machine fields a savestate holds, in the original layout (the in-dispatch timing fields are only meaningful
   while a block runs, and savestates are taken between dispatches) */
typedef struct {
    CPUState* cpu;
    u64 cycles, dec_set_tb;
    u32 dec_value;
    bool dec_pending;
    u32 pi_cause, pi_mask;
    u64 blocks, tb_offset;
    bool trace_io;
} MachineSnap;
void machine_snap(Snap* s) {
    CPUState* cpu = g_m.cpu;
    MachineSnap m;
    memset(&m, 0, sizeof m);                           /* padding too: hashed states compare byte for byte */
    m.cpu = cpu; m.cycles = g_m.cycles; m.dec_set_tb = g_m.dec_set_tb; m.dec_value = g_m.dec_value;
    m.dec_pending = g_m.dec_pending; m.pi_cause = g_m.pi_cause; m.pi_mask = g_m.pi_mask; m.blocks = g_m.blocks;
    m.tb_offset = g_m.tb_offset; m.trace_io = g_m.trace_io;
    if (g_snap_hashing && !s->load) { m.cpu = NULL; m.blocks = 0; m.trace_io = false; }   /* host-side, not state */
    SNAP(s, m);
    if (s->load) {
        g_m.cycles = m.cycles; g_m.dec_set_tb = m.dec_set_tb; g_m.dec_value = m.dec_value;
        g_m.dec_pending = m.dec_pending; g_m.pi_cause = m.pi_cause; g_m.pi_mask = m.pi_mask;
        g_m.blocks = m.blocks; g_m.tb_offset = m.tb_offset; g_m.trace_io = m.trace_io;
        g_m.in_dispatch = false; g_m.dc_start = 0; g_m.dc_bias = 0;
    }
    CPUState c;
    memcpy(&c, cpu, sizeof c);
    if (g_snap_hashing && !s->load) {  /* host pointers / callbacks: not guest state */
        c.ram = NULL; c.exram = NULL; c.external_read = NULL; c.external_write = NULL; c.external_read32 = NULL;
        c.external_write32 = NULL; c.instruction_fallback = NULL; c.host_call = NULL; c.external_user_data = NULL;
        c.external_pointer = NULL; c.spr_read = NULL; c.spr_write = NULL; c.cache_control = NULL;
    }
    SNAP(s, c);
    if (s->load) {                     /* keep this process's pointers and callbacks */
        c.ram = cpu->ram; c.ram_size = cpu->ram_size; c.exram = cpu->exram; c.external_read = cpu->external_read;
        c.external_write = cpu->external_write; c.external_read32 = cpu->external_read32;
        c.external_write32 = cpu->external_write32; c.instruction_fallback = cpu->instruction_fallback;
        c.host_call = cpu->host_call; c.external_user_data = cpu->external_user_data;
        c.external_pointer = cpu->external_pointer; c.spr_read = cpu->spr_read; c.spr_write = cpu->spr_write;
        c.cache_control = cpu->cache_control;
        *cpu = c;
    }
    SNAP(s, g_dec_gen);
    int n = g_nev;
    SNAP(s, n);
    for (int i = 0; i < n && i < 4096; i++) {
        u64 due = g_ev[i].due;
        u32 arg = g_ev[i].arg;
        char name[24] = {0};
        if (!s->load)
            for (int k = 0; k < g_nevnames; k++)
                if (g_evnames[k].fn == g_ev[i].fn) { strncpy(name, g_evnames[k].name, sizeof name - 1); break; }
        SNAP(s, due); SNAP(s, arg); snap_io(s, name, sizeof name);
        if (s->load) {
            EventFn fn = NULL;
            for (int k = 0; k < g_nevnames; k++) if (!strcmp(g_evnames[k].name, name)) fn = g_evnames[k].fn;
            if (!fn) { fprintf(stderr, "snapshot: unknown event %s\n", name); s->ok = false; return; }
            g_ev[i].due = due; g_ev[i].arg = arg; g_ev[i].fn = fn;
        }
    }
    if (s->load) g_nev = n;
}
