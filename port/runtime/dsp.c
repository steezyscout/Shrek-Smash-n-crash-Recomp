/* DSP interface (0xCC005000): mailboxes, control/status, ARAM and its DMA, AI DMA. Behaviour as Dolphin's
   HW/DSP.cpp. The DSP itself (microcode) is not emulated here yet: the CPU->DSP mailbox goes to dsp_hle_mail. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* control / status (CSR, +0x0A) */
enum {
    CSR_RESET = 0x0001, CSR_ASSERT_INT = 0x0002, CSR_HALT = 0x0004, CSR_AID = 0x0008, CSR_AID_MASK = 0x0010,
    CSR_ARAM = 0x0020, CSR_ARAM_MASK = 0x0040, CSR_DSP = 0x0080, CSR_DSP_MASK = 0x0100, CSR_DMA_STATE = 0x0200,
    CSR_INIT_CODE = 0x0400, CSR_INIT = 0x0800,
};

#define ARAM_SIZE (16u << 20)

static struct {
    u16 csr;
    u16 ar_size, ar_mode, ar_refresh;
    u32 dma_mm, dma_ar, dma_cnt;       /* ARAM DMA: main memory address, ARAM address, count (bit 31: ARAM->RAM) */
    u32 ai_start;
    u16 ai_ctrl, ai_left;
    u32 cpu_mail;                      /* CPU -> DSP, high word written first */
    u32 dsp_mail;                      /* DSP -> CPU, bit 31 = mail waiting */
    u32 queue[32];                     /* DSP -> CPU mails not yet in the mailbox */
    int nq;
    int ucode;                         /* HLE program: 0 none, 1 ROM (after reset), 2 init (audio system) */
    u8* aram;
    u16 raw[0x100];                    /* other registers: storage */
} d;

static void update_int(void) {
    if (((d.csr >> 1) & d.csr & (CSR_DSP | CSR_ARAM | CSR_AID)) != 0) pi_raise(INT_DSP);
    else pi_clear(INT_DSP);
}

static void raise(u16 bit) { d.csr |= bit; update_int(); }

static u32 g_ai_cur, g_ai_left;                    /* audio DMA: current address, blocks left */
static void audio_tick(u64 now, u32 arg);
static void aid_irq(u64 now, u32 arg) { (void)now; (void)arg; raise(CSR_AID); }

static void aram_done(u64 now, u32 arg) {
    (void)now; (void)arg;
    d.csr &= ~CSR_DMA_STATE;
    raise(CSR_ARAM);
}

static void aram_dma(void) {
    u32 count = d.dma_cnt & 0x7FFFFFFFu;
    bool to_ram = (d.dma_cnt >> 31) != 0;
    CPUState* c = g_m.cpu;
    d.csr |= CSR_DMA_STATE;
    for (u32 i = 0; i < count; i++) {
        u32 mm = phys(d.dma_mm + i);
        u32 ar = (d.dma_ar + i) & (ARAM_SIZE - 1);
        if (to_ram) c->ram[mm] = d.aram[ar];
        else d.aram[ar] = c->ram[mm];
    }
    d.dma_mm += count;
    d.dma_ar += count;
    d.dma_cnt &= 0x80000000u;
    m_schedule((u64)(count / 32) * 246 + 1, aram_done, 0);   /* measured rate, per Dolphin */
}

/* ---- DSP -> CPU mail, as Dolphin's DSPHLE MailHandler: a queue; the mailbox shows the front mail (bit 31 set
   until the CPU reads the low word). A mail pushed "with interrupt" raises the DSP interrupt (CSR_DSP) now if
   nothing is queued, else when the mail ahead of it has been read. ---- */
static struct { u32 mail; bool irq; } g_q[64];
static int g_nq;

static void dsp_irq(u64 now, u32 arg) { (void)now; (void)arg; raise(CSR_DSP); }

static void show_front(void) { d.dsp_mail = g_nq ? (g_q[0].mail | 0x80000000u) : (d.dsp_mail & 0x7FFFFFFFu); }

static void push_mail(u32 mail, bool irq, u64 delay) {
    if (irq) {
        if (!g_nq) m_schedule(delay, dsp_irq, 0);
        else g_q[0].irq = true;
    }
    if (g_nq < 64) g_q[g_nq++] = (typeof(g_q[0])){mail, false};
    show_front();
}

static void mail_taken(void) {
    if (!g_nq) return;
    bool irq = g_q[0].irq;
    memmove(g_q, g_q + 1, (size_t)(--g_nq) * sizeof g_q[0]);
    d.dsp_mail &= 0x7FFFFFFFu;
    if (g_nq) show_front();
    if (irq) raise(CSR_DSP);
}

/* ---- HLE DSP programs (Dolphin DSPHLE): 1 boot ROM (after reset; mails 0x8071FEED, then loads a microcode
   from 0x80F3xxxx parameter mails), 2 audio-system init (mails 0x80544348), 3 AX (the game's audio microcode;
   SDK banner 'AX'). ---- */
enum { UC_NONE, UC_ROM, UC_INIT, UC_AX };
static struct { u32 next, ram, len, imem, start; } rom;
static struct { int state; u16 cmdlist_size; } ax;     /* 0 wait size, 1 wait address, 2 wait next task */
static u64 g_cmdlists;

static void set_ucode(int u) {
    d.ucode = u;
    g_nq = 0;
    d.dsp_mail = 0;
    memset(&rom, 0, sizeof rom);
    memset(&ax, 0, sizeof ax);
    if (u == UC_ROM) push_mail(0x8071FEEDu, false, 0);
    if (u == UC_INIT) push_mail(0x80544348u, false, 0);
    if (u == UC_AX) push_mail(0xDCD10000u, true, 0);           /* DSP_INIT */
    if (g_m.trace_io)
        fprintf(stderr, "[dsp] HLE program %s (pc %08X)\n",
                u == UC_ROM ? "ROM" : u == UC_INIT ? "init" : u == UC_AX ? "AX" : "none", g_m.cpu->pc);
}

void ax_command_list(u32 addr, u16 size);     /* ax.c */

static void rom_mail(u32 mail) {
    if (!rom.next) {
        if ((mail & 0xFFFF0000u) != 0x80F30000u) push_mail(0xFEEE0000u | (mail & 0xFFFF), false, 0);
        else rom.next = mail;
        return;
    }
    switch (rom.next) {
    case 0x80F3A001: rom.ram = mail; break;
    case 0x80F3A002: rom.len = mail & 0xFFFF; break;
    case 0x80F3C002: rom.imem = mail & 0xFFFF; break;
    case 0x80F3D001:
        rom.start = mail & 0xFFFF;
        if (g_m.trace_io)
            fprintf(stderr, "[dsp] ROM boots microcode from %08X, %X bytes, start %04X\n", rom.ram, rom.len, rom.start);
        set_ucode(UC_AX);                                      /* the game ships AX */
        return;
    default: break;
    }
    rom.next = 0;
}

static void ax_mail(u32 mail) {
    switch (ax.state) {
    case 0:
        if ((mail & 0xFFFF0000u) == 0xBABE0000u) { ax.cmdlist_size = (u16)mail; ax.state = 1; }
        break;
    case 1:
        ax_command_list(mail, ax.cmdlist_size);
        g_cmdlists++;
        push_mail(0xDCD10002u, true, 2500);                    /* DSP_YIELD: work done */
        ax.state = 2;
        break;
    default:
        mail = 0xCDD10000u | (mail & 0xFFFF);
        if (mail == 0xCDD10000u) { push_mail(0xDCD10001u, true, 0); ax.state = 0; }   /* resume -> DSP_RESUME */
        else if (mail == 0xCDD10002u) set_ucode(UC_ROM);                                /* reset */
        else ax.state = 0;                                     /* continue / new microcode */
        break;
    }
}

/* AX command list: phase 2 first step only walks it; voice mixing (Dolphin AX.cpp / AXVoice.h) is next. */
u8* dsp_aram(void) { return d.aram; }

static void dsp_hle_mail(u32 mail) {
    if (g_m.trace_io && d.ucode != UC_AX)
        fprintf(stderr, "[dsp] mail from CPU %08X (program %d, pc %08X)\n", mail, d.ucode, g_m.cpu->pc);
    if (d.ucode == UC_ROM) rom_mail(mail);
    else if (d.ucode == UC_AX) ax_mail(mail);
}

u64 dsp_cmdlists(void) { return g_cmdlists; }

void dsp_init(void) {
    free(d.aram);
    memset(&d, 0, sizeof d);
    { void* net_alloc_watched(size_t); d.aram = (u8*)net_alloc_watched(ARAM_SIZE); }   /* zeroed; write-watched (net.c) */
    g_nq = 0;
    m_register_event(aram_done, "aram_done");
    m_register_event(dsp_irq, "dsp_irq");
    m_register_event(aid_irq, "aid_irq");
    m_register_event(audio_tick, "audio_tick");
}

u32 dsp_read16(u32 off) {
    switch (off) {
    case 0x00: return (u16)(d.cpu_mail >> 16);
    case 0x02: return (u16)d.cpu_mail;
    case 0x04: return (u16)(d.dsp_mail >> 16);
    case 0x06: {                                                     /* read low: mail taken */
        u16 lo = (u16)d.dsp_mail;
        if (d.dsp_mail & 0x80000000u) { d.dsp_mail &= 0x7FFFFFFFu; mail_taken(); }
        return lo;
    }
    case 0x0A: return d.csr;
    case 0x12: return d.ar_size;
    case 0x16: return d.ar_mode | 1;               /* ARAM controller ready (as Dolphin) */
    case 0x1A: return d.ar_refresh;
    case 0x20: return (u16)(d.dma_mm >> 16);
    case 0x22: return (u16)d.dma_mm;
    case 0x24: return (u16)(d.dma_ar >> 16);
    case 0x26: return (u16)d.dma_ar;
    case 0x28: return (u16)(d.dma_cnt >> 16);
    case 0x2A: return (u16)d.dma_cnt;
    case 0x30: return (u16)(d.ai_start >> 16);
    case 0x32: return (u16)d.ai_start;
    case 0x36: return d.ai_ctrl;
    case 0x3A: return g_ai_left ? g_ai_left - 1 : 0;   /* zero-based, as Dolphin */
    default: return d.raw[(off >> 1) & 0xFF];
    }
}

void dsp_write16(u32 off, u16 v) {
    switch (off) {
    case 0x00: d.cpu_mail = (d.cpu_mail & 0xFFFF) | ((u32)v << 16); break;
    case 0x02:                                    /* low word completes the mail; the HLE DSP takes it at once */
        d.cpu_mail = (d.cpu_mail & 0xFFFF0000u) | v;
        dsp_hle_mail(d.cpu_mail);
        d.cpu_mail &= 0x7FFFFFFFu;
        break;
    case 0x0A: {
        u16 keep = d.csr & (CSR_AID | CSR_ARAM | CSR_DSP | CSR_DMA_STATE);
        keep &= ~(v & (CSR_AID | CSR_ARAM | CSR_DSP));                  /* interrupt bits: write 1 to clear */
        d.csr = keep | (v & (CSR_RESET | CSR_ASSERT_INT | CSR_HALT | CSR_INIT_CODE | CSR_INIT | CSR_AID_MASK |
                             CSR_ARAM_MASK | CSR_DSP_MASK));
        if (d.csr & CSR_RESET) { d.csr &= ~CSR_RESET; set_ucode(1); }   /* reset completes at once: ROM */
        if (!(v & CSR_INIT) && d.ucode != 2) { d.csr &= ~CSR_INIT_CODE; set_ucode(2); }
        update_int();
        break;
    }
    case 0x12: d.ar_size = v; break;
    case 0x16: d.ar_mode = v; break;
    case 0x1A: d.ar_refresh = v; break;
    case 0x20: d.dma_mm = (d.dma_mm & 0xFFFF) | ((u32)(v & 0x03FF) << 16); break;
    case 0x22: d.dma_mm = (d.dma_mm & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x24: d.dma_ar = (d.dma_ar & 0xFFFF) | ((u32)(v & 0x03FF) << 16); break;
    case 0x26: d.dma_ar = (d.dma_ar & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x28: d.dma_cnt = (d.dma_cnt & 0xFFFF) | ((u32)v << 16); break;
    case 0x2A: d.dma_cnt = (d.dma_cnt & 0xFFFF0000u) | (v & 0xFFE0); aram_dma(); break;
    case 0x30: d.ai_start = (d.ai_start & 0xFFFF) | ((u32)(v & 0x03FF) << 16); break;
    case 0x32: d.ai_start = (d.ai_start & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x36: {                                   /* AI DMA: bit 15 enable, bits 0-14 length in 32-byte blocks */
        bool was = d.ai_ctrl & 0x8000;
        d.ai_ctrl = v;
        if (!was && (v & 0x8000)) {                /* start: load address / count, AID interrupt soon after */
            g_ai_cur = d.ai_start;
            g_ai_left = v & 0x7FFF;
            m_schedule(200, aid_irq, 0);
        }
        break;
    }
    default: d.raw[(off >> 1) & 0xFF] = v; break;
    }
}

/* ---- audio DMA tick (Dolphin SystemTimers AudioDMACallback / DSP UpdateAudioDMA): one 32-byte block (8 stereo
   16-bit samples) per period at the DSP output rate; when the blocks run out, reload and raise AID (the AX
   library sends its next command list from that interrupt). Samples go to the output ring for the mixer. ---- */
s16 g_audio_ring[1 << 16];
u32 g_audio_wr;

static void audio_tick(u64 now, u32 arg) {
    (void)now; (void)arg;
    if (d.ai_ctrl & 0x8000) {
        const u8* p = ram_at(g_ai_cur);
        for (int i = 0; i < 16; i++)
            g_audio_ring[(g_audio_wr + i) & 0xFFFF] = (s16)((p[2 * i] << 8) | p[2 * i + 1]);
        g_audio_wr += 16;
        audio_block(p, ai_dsp_rate());
        if (g_ai_left) { g_ai_left--; g_ai_cur += 32; }
        if (!g_ai_left) {
            g_ai_cur = d.ai_start;
            g_ai_left = d.ai_ctrl & 0x7FFF;
            raise(CSR_AID);
        }
    }
    /* the next block one period after this one was DUE, not after it ran: events run a little late (at dispatch
       boundaries), and rescheduling from the run time made the audio clock ~1% slow at 240 Hz (32,000 frames per
       1.010 guest s): the output queue emptied again and again - the pops on character select (2026-11-23).
       As Dolphin's AudioDMACallback (period - cycles_late). */
    u64 period = CPU_HZ * 8 / ai_dsp_rate(), t = m_now(), late = t > now ? t - now : 0;
    m_schedule(late < period ? period - late : 1, audio_tick, 0);
}

void dsp_start_timers(void) { m_schedule(CPU_HZ * 8 / ai_dsp_rate(), audio_tick, 0); }

#include "snap.h"
void dsp_snap(Snap* s) {
    u8* aram = d.aram;
    if (g_snap_hashing && !s->load) d.aram = NULL;     /* a host pointer: not state (net.c hashes) */
    SNAP(s, d);
    d.aram = aram;
    if (!g_snap_fast) snap_io(s, d.aram, ARAM_SIZE);   /* fast state (net.c): ARAM pages kept there */
    SNAP(s, g_ai_cur); SNAP(s, g_ai_left); SNAP(s, g_q); SNAP(s, g_nq);
    SNAP(s, rom); SNAP(s, ax); SNAP(s, g_cmdlists);
}

/* netplay (net.c): ARAM is a write-watched region of the fast state */
void dsp_watch(void (*add)(void*, size_t)) { add(d.aram, ARAM_SIZE); }
