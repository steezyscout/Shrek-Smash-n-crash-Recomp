/* EXI (0xCC006800): three channels, 0x14 bytes each: +0 CSR, +4 DMA address, +8 DMA length, +C control, +10
   immediate data. Behaviour as Dolphin's HW/EXI. Devices: channel 0 device 1 = the IPL chip (RTC, SRAM, ROM);
   channel 0 device 0 = memory card slot A (a raw card image file, see below); slot B and the rest are absent.
   CSR bits: 0 EXI int mask, 1 EXI int, 2 TC int mask, 3 TC int, 4-6 clock, 7-9 chip select (one-hot),
   10 EXT int mask, 11 EXT int, 12 EXT (device present), 13 ROM descramble disable (channel 0).
   Control: 0 TSTART, 1 DMA, 2-3 read / write / both, 4-5 immediate length - 1. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct Device {
    bool present;
    void (*select)(void);              /* chip select asserted */
    u8 (*xfer)(u8 out);                /* one byte each way */
    void (*deselect)(void);            /* chip select released (optional) */
    void (*dma)(int rw, u8* ram, u32 len); /* DMA straight to / from the device (optional; else byte by byte) */
    bool delayed_tc;                   /* the device sends transfer complete itself (no TC on immediate) */
} Device;

/* ---- IPL chip: 4-byte command (bit 31 = write; address << 6), then data bytes ---- */
static u8 g_sram[64] = {
    0xFF, 0x6B, 0x00, 0x91, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x40,
    0x00, 0x00, 0x00, 0x2C, 0x44, 0x4F, 0x4C, 0x50, 0x48, 0x49, 0x4E, 0x53, 0x4C, 0x4F, 0x54, 0x41,
    0x44, 0x4F, 0x4C, 0x50, 0x48, 0x49, 0x4E, 0x53, 0x4C, 0x4F, 0x54, 0x42, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static struct { u32 cmd; int ncmd; u32 cursor; u8 rtc[4]; } ipl;

/* host clock in seconds since 2000-01-01; SNC_RTC=unix time pins it (the game's behaviour depends on the date /
   time, so exact comparisons between runs or builds need a fixed clock) */
static u32 rtc_secs(void) {
    static long long fixed = -2;
    if (fixed == -2) {
        long long net_rtc(void);                  /* tick mode (net.c): a fixed session clock */
        const char* e = getenv("SNC_RTC");
        fixed = e ? atoll(e) : net_rtc();
    }
    return (u32)((fixed >= 0 ? fixed : (long long)time(NULL)) - 946684800);
}

static void ipl_select(void) { ipl.ncmd = 0; ipl.cmd = 0; ipl.cursor = 0; }

static u8 ipl_xfer(u8 out) {
    if (ipl.ncmd < 4) {
        ipl.cmd = (ipl.cmd << 8) | out;
        if (++ipl.ncmd == 4) {
            u32 secs = rtc_secs();
            ipl.rtc[0] = (u8)(secs >> 24); ipl.rtc[1] = (u8)(secs >> 16);
            ipl.rtc[2] = (u8)(secs >> 8); ipl.rtc[3] = (u8)secs;
            ipl.cursor = 0;
        }
        return 0xFF;
    }
    bool write = (ipl.cmd >> 31) != 0;
    u32 addr = ipl.cmd & 0x7FFFFFFFu;
    u8 in = 0;
    if ((addr & 0x7FFFFF00u) == 0x20000000u) {                /* RTC */
        if (ipl.cursor < 4) { if (write) ipl.rtc[ipl.cursor] = out; else in = ipl.rtc[ipl.cursor]; }
    } else if ((addr & 0x7FFFFF00u) == 0x20000100u) {         /* SRAM (offset in address bits 6..) */
        u32 o = (((addr & 0xFF) >> 6) + ipl.cursor) & 63;
        if (write) g_sram[o] = out; else in = g_sram[o];
    } else if ((addr & 0x7FFF0000u) == 0x20010000u) {         /* UART (OSReport on dev hardware) */
        if (write && out) fputc(out, stderr);
    } else {
        in = 0;                                               /* IPL ROM (fonts): not shipped; zeros */
    }
    ipl.cursor++;
    return in;
}

/* ---- Memory card in slot A, as Dolphin's EXI_DeviceMemoryCard + GCMemcardRaw (GPL-2+) ----
   Backed by a raw card image: SNC_MEMCARD=path (default memcard_a.raw in the working directory; "none" = no
   card). A missing file is created as a freshly formatted 251-block (16 Mbit) card the way the SDK formats one;
   an existing image of any standard size (e.g. Dolphin's "Card A.raw") is used as is. Every change the game
   makes is written through to the file at once. Command completion and DMA take the time Dolphin gives them. */
#define MC_BUSY 0x80
#define MC_UNLOCKED 0x40
#define MC_ERASEERROR 0x10
#define MC_PROGRAMERROR 0x08
#define MC_READY 0x01
#define MC_BLOCK 0x2000u
#define MC_SIZE_TO_MBIT (1024u * 8u * 16u)
#define MC_READ_CYCLES_PER_BYTE (486000000u / (512u * 1024u))      /* Dolphin: TicksPerSecond / rate */
#define MC_WRITE_CYCLES_PER_BYTE (486000000u / 98432u)             /* 96.125 KB/s */

static struct {
    int int_switch;
    bool int_set;
    u8 cmd, status;
    u32 pos, address;
    u8 prog[128];
} mc;
static u8* g_card;                     /* card contents (not in savestates: the card is the user's file) */
static u32 g_card_size;
static FILE* g_card_file;

static void mc_flush(u32 off, u32 len) {
    if (!g_card_file || !len) return;
    fseek(g_card_file, (long)off, SEEK_SET);
    fwrite(g_card + off, 1, len, g_card_file);
    fflush(g_card_file);
}
static bool mc_in(u32 a, u32 n) { return a < g_card_size && n <= g_card_size - a; }

static void update_int(void);
static void mc_cmd_done(u64 now, u32 arg) {
    (void)now; (void)arg;
    mc.status = (u8)((mc.status | MC_READY) & ~MC_BUSY);
    mc.int_set = true;
    update_int();
}
static void mc_cmd_done_later(u64 cycles) { m_unschedule(mc_cmd_done); m_schedule(cycles, mc_cmd_done, 0); }

static struct { u32 csr, dma_addr, dma_len, ctrl, imm; int sel; } ch[3];

static void mc_tc(u64 now, u32 arg) { (void)now; (void)arg; ch[0].csr |= 8; update_int(); }

static void mc_select(void) { mc.pos = 0; }

static void mc_deselect(void) {
    switch (mc.cmd) {
    case 0xF1:                                                /* sector erase */
        if (mc.pos > 2) {
            u32 a = mc.address & (g_card_size - 1);
            if (!(a & (MC_BLOCK - 1)) && mc_in(a, MC_BLOCK)) { memset(g_card + a, 0xFF, MC_BLOCK); mc_flush(a, MC_BLOCK); }
            mc.status = (u8)((mc.status | MC_BUSY) & ~MC_READY);
            mc_cmd_done_later(5000);
        }
        break;
    case 0xF4:                                                /* chip erase */
        if (mc.pos > 2) {
            memset(g_card, 0xFF, g_card_size); mc_flush(0, g_card_size);
            mc.status &= (u8)~MC_BUSY;
        }
        break;
    case 0xF2:                                                /* page program from the 128-byte buffer */
        if (mc.pos >= 5) {
            u32 count = mc.pos - 5, i = 0;
            mc.status &= (u8)~MC_BUSY;
            while (count--) {
                if (mc_in(mc.address, 1)) { g_card[mc.address] = mc.prog[i]; mc_flush(mc.address, 1); }
                i = (i + 1) & 127;
                mc.address = (mc.address & ~0x1FFu) | ((mc.address + 1) & 0x1FFu);
            }
            mc_cmd_done_later(5000);
        }
        break;
    default: break;
    }
}

static u8 mc_xfer(u8 b) {
    if (mc.pos == 0) {
        mc.cmd = b;
        b = 0xFF;
        if (mc.cmd == 0x89) {                                 /* clear status */
            mc.status = (u8)((mc.status & ~(MC_PROGRAMERROR | MC_ERASEERROR)) | MC_READY);
            mc.int_set = false;
            mc.pos = 0;
        }
    } else {
        u32 card_id = g_card_size / MC_SIZE_TO_MBIT;
        switch (mc.cmd) {
        case 0x00:                                            /* Nintendo ID: 80 then the size in Mbit, BE */
            b = mc.pos == 1 ? 0x80 : (u8)(card_id >> (24 - (((mc.pos - 2) & 3) * 8)));
            break;
        case 0x52:                                            /* read array */
            switch (mc.pos) {
            case 1: mc.address = (u32)b << 17; b = 0xFF; break;
            case 2: mc.address |= (u32)b << 9; break;
            case 3: mc.address |= (u32)(b & 3) << 7; break;
            case 4: mc.address |= b & 0x7F; break;
            }
            if (mc.pos > 1) {
                u32 a = mc.address & (g_card_size - 1);
                b = g_card[a];
                if (mc.pos >= 9) mc.address = (mc.address & ~0x1FFu) | ((mc.address + 1) & 0x1FFu);
            }
            break;
        case 0x83: b = mc.status; break;                      /* read status */
        case 0x85: b = (u8)(mc.pos == 1 ? 0xC2 : (mc.pos & 1) ? 0x21 : 0xC2); break;  /* read ID: 0xC221 */
        case 0xF1:                                            /* sector erase */
            if (mc.pos == 1) mc.address = (u32)b << 17;
            else if (mc.pos == 2) mc.address |= (u32)b << 9;
            b = 0xFF;
            break;
        case 0x81: if (mc.pos == 1) mc.int_switch = b; b = 0xFF; break;   /* interrupt enable */
        case 0xF4: b = 0xFF; break;
        case 0xF2:                                            /* page program */
            switch (mc.pos) {
            case 1: mc.address = (u32)b << 17; break;
            case 2: mc.address |= (u32)b << 9; break;
            case 3: mc.address |= (u32)(b & 3) << 7; break;
            case 4: mc.address |= b & 0x7F; break;
            }
            if (mc.pos >= 5) mc.prog[(mc.pos - 5) & 0x7F] = b;
            b = 0xFF;
            break;
        default: b = 0xFF; break;
        }
    }
    mc.pos++;
    return b;
}

static void mc_dma(int rw, u8* ram, u32 len) {
    if (rw == 0) {                                            /* card -> RAM */
        if (mc_in(mc.address, len)) memcpy(ram, g_card + mc.address, len);
        m_schedule((u64)len * MC_READ_CYCLES_PER_BYTE, mc_tc, 0);
    } else {                                                  /* RAM -> card */
        if (mc_in(mc.address, len)) { memcpy(g_card + mc.address, ram, len); mc_flush(mc.address, len); }
        m_schedule((u64)len * MC_WRITE_CYCLES_PER_BYTE, mc_tc, 0);
    }
}

static void mc_csum(const u8* d, u32 n, u8* out) {           /* additive and inverted sums of BE halfwords */
    u16 s = 0, inv = 0;
    for (u32 i = 0; i < n; i += 2) { u16 w = (u16)(d[i] << 8 | d[i + 1]); s += w; inv += (u16)(w ^ 0xFFFF); }
    if (s == 0xFFFF) s = 0;
    if (inv == 0xFFFF) inv = 0;
    out[0] = (u8)(s >> 8); out[1] = (u8)s; out[2] = (u8)(inv >> 8); out[3] = (u8)inv;
}

/* SDK card format (GCMemcard::Format): header, two directories, two block allocation maps */
static void mc_format(u8* c, u16 mbit) {
    memset(c, 0xFF, (u32)mbit * MC_SIZE_TO_MBIT);
    u8* h = c;
    u64 t = rtc_secs(), rnd = t;
    for (int i = 0; i < 12; i++) {                            /* serial = flash ID + format-time random stream */
        rnd = (rnd * 0x41C64E6Dull + 0x3039ull) >> 16;
        h[i] = (u8)(g_sram[0x14 + i] + (u32)rnd);
        rnd = (rnd * 0x41C64E6Dull + 0x3039ull) >> 16;
        rnd &= 0x7FFF;
    }
    for (int i = 0; i < 8; i++) h[12 + i] = (u8)(t >> (56 - 8 * i));      /* format time */
    memcpy(h + 20, g_sram + 0x0C, 4);                         /* SRAM rtc bias */
    h[24] = h[25] = h[26] = 0; h[27] = g_sram[0x12];          /* language */
    memset(h + 28, 0, 6);                                     /* dtv status, device id */
    h[34] = (u8)(mbit >> 8); h[35] = (u8)mbit;                /* size */
    h[36] = h[37] = 0;                                        /* encoding: ANSI */
    mc_csum(h, 0x1FC, h + 0x1FC);
    for (int d = 1; d <= 2; d++) {                            /* directory: no entries, update counter 0 */
        u8* dir = c + d * MC_BLOCK;
        dir[0x1FFA] = dir[0x1FFB] = 0;
        mc_csum(dir, 0x1FFC, dir + 0x1FFC);
    }
    for (int b = 3; b <= 4; b++) {                            /* allocation map: all free */
        u8* bat = c + b * MC_BLOCK;
        memset(bat, 0, MC_BLOCK);
        u16 free_blocks = (u16)(mbit * 16 - 5);
        bat[6] = (u8)(free_blocks >> 8); bat[7] = (u8)free_blocks;
        bat[9] = 4;                                           /* last allocated block */
        mc_csum(bat + 4, MC_BLOCK - 4, bat);
    }
}

/* SRAM flash ID of slot A from the card's serial (Dolphin's SetCardFlashID), so the SDK accepts the card */
static void mc_set_flash_id(void) {
    const u8* h = g_card;
    u64 rnd = 0;
    for (int i = 0; i < 8; i++) rnd = rnd << 8 | h[12 + i];
    u8 sum = 0;
    for (int i = 0; i < 12; i++) {
        rnd = (rnd * 0x41C64E6Dull + 0x3039ull) >> 16;
        sum += g_sram[0x14 + i] = (u8)(h[i] - (u8)rnd);
        rnd = (rnd * 0x41C64E6Dull + 0x3039ull) >> 16;
        rnd &= 0x7FFF;
    }
    g_sram[0x3A] = sum ^ 0xFF;
}

static bool mc_open(void) {
    const char* path = getenv("SNC_MEMCARD");
    if (!path) path = "memcard_a.raw";
    if (!strcmp(path, "none")) return false;
    FILE* f = fopen(path, "r+b");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        if (n < (long)(4 * MC_SIZE_TO_MBIT) || n % (long)MC_SIZE_TO_MBIT) {
            fprintf(stderr, "memcard: %s is not a raw card image (%ld bytes); no card in slot A\n", path, n);
            fclose(f);
            return false;
        }
        g_card_size = (u32)n;
        g_card = malloc(g_card_size);
        fseek(f, 0, SEEK_SET);
        if (fread(g_card, 1, g_card_size, f) != g_card_size) { fclose(f); free(g_card); g_card = NULL; return false; }
    } else {
        f = fopen(path, "w+b");
        if (!f) { fprintf(stderr, "memcard: cannot create %s; no card in slot A\n", path); return false; }
        g_card_size = 16 * MC_SIZE_TO_MBIT;
        g_card = malloc(g_card_size);
        mc_format(g_card, 16);
        fwrite(g_card, 1, g_card_size, f);
        fflush(f);
        fprintf(stderr, "memcard: created a formatted card %s\n", path);
    }
    g_card_file = f;
    return true;
}

static Device g_dev[3][3] = {
    {{false}, {true, ipl_select, ipl_xfer}, {false}},
    {{false}, {false}, {false}},
    {{false}, {false}, {false}},
};

static Device* cur(int c) {
    return ch[c].sel >= 0 ? &g_dev[c][ch[c].sel] : NULL;
}

static void update_int(void) {
    bool any = false;
    /* the memory card raises the EXI interrupt whether or not it is selected (Dolphin IsCausingInterrupt) */
    if (g_dev[0][0].present && mc.int_switch && mc.int_set) ch[0].csr |= 2;
    for (int c = 0; c < 3; c++) {
        u32 s = ch[c].csr;
        if (((s >> 1) & s & 1) || ((s >> 3) & (s >> 2) & 1) || ((s >> 11) & (s >> 10) & 1)) any = true;
    }
    if (any) pi_raise(INT_EXI); else pi_clear(INT_EXI);
}

static void transfer(int c) {
    Device* dv = cur(c);
    if (dv && !dv->present) dv = NULL;
    u32 ctl = ch[c].ctrl;
    int rw = (ctl >> 2) & 3;
    if (!(ctl & 2)) {                                       /* immediate: up to 4 bytes, MSB first */
        int n = ((ctl >> 4) & 3) + 1;
        u32 out = ch[c].imm, in = 0;
        for (int i = 0; i < n; i++) {
            u8 o = (u8)(out >> (24 - 8 * i));
            u8 b = (dv && dv->xfer) ? dv->xfer(rw == 0 ? 0 : o) : 0;
            in |= (u32)b << (24 - 8 * i);
        }
        if (rw != 1) ch[c].imm = in;
    } else if (dv && dv->dma) {                             /* DMA handled by the device */
        u32 a = phys(ch[c].dma_addr), n = ch[c].dma_len;
        if (a + n <= g_m.cpu->ram_size) dv->dma(rw, g_m.cpu->ram + a, n);
    } else {                                                /* DMA, byte by byte */
        CPUState* cpu = g_m.cpu;
        for (u32 i = 0; i < ch[c].dma_len; i++) {
            u32 a = phys(ch[c].dma_addr + i);
            u8 b = (dv && dv->xfer) ? dv->xfer(rw == 1 ? cpu->ram[a] : 0) : 0;
            if (rw == 0) cpu->ram[a] = b;
        }
    }
    ch[c].ctrl &= ~1u;                                      /* TSTART clear: done */
    if (!(dv && dv->delayed_tc)) ch[c].csr |= 8;            /* TC interrupt */
    update_int();
}

void exi_init(void) {
    memset(ch, 0, sizeof ch);
    for (int c = 0; c < 3; c++) ch[c].sel = -1;
    /* Dolphin starts the memory card channels with the EXT interrupt pending */
    ch[0].csr = ch[1].csr = 0x800;
    memset(&mc, 0, sizeof mc);
    mc.cmd = 0x00;
    mc.status = MC_BUSY | MC_UNLOCKED | MC_READY;
    m_register_event(mc_cmd_done, "mc_cmd_done");
    m_register_event(mc_tc, "mc_tc");
    static int opened = -1;
    if (opened < 0) opened = mc_open();
    if (opened) {
        g_dev[0][0] = (Device){true, mc_select, mc_xfer, mc_deselect, mc_dma, true};
        mc_set_flash_id();
    }
}

u32 exi_read(u32 off) {
    int c = (int)(off / 0x14);
    if (c > 2) return 0;
    switch (off % 0x14) {
    case 0x00: {
        u32 s = ch[c].csr & ~0x1000u;
        /* EXT: a device is attached to chip select 0 of this channel (memory card slots) */
        if (c < 2 && g_dev[c][0].present) s |= 0x1000;
        return s;
    }
    case 0x04: return ch[c].dma_addr;
    case 0x08: return ch[c].dma_len;
    case 0x0C: return ch[c].ctrl;
    default: return ch[c].imm;
    }
}

void exi_write(u32 off, u32 v) {
    int c = (int)(off / 0x14);
    if (c > 2) return;
    switch (off % 0x14) {
    case 0x00: {
        u32 ints = ch[c].csr & 0x80Au & ~(v & 0x80Au);        /* interrupt bits: write 1 to clear */
        u32 keep_rom = ch[c].csr & 0x2000u;                    /* ROM disable: set only */
        ch[c].csr = ints | (v & 0x0475u & ~0x0Au) | (v & 0x380u) | keep_rom | (c == 0 ? (v & 0x2000u) : 0);
        int sel = (v & 0x80) ? 0 : (v & 0x100) ? 1 : (v & 0x200) ? 2 : -1;
        if (sel != ch[c].sel) {
            Device* old = cur(c);
            if (old && old->present && old->deselect) old->deselect();
            ch[c].sel = sel;
            Device* dv = cur(c);
            if (dv && dv->present && dv->select) dv->select();
        }
        update_int();
        break;
    }
    case 0x04: ch[c].dma_addr = v & 0x03FFFFE0u; break;
    case 0x08: ch[c].dma_len = v & 0x03FFFFE0u; break;
    case 0x0C: ch[c].ctrl = v; if (v & 1) transfer(c); break;
    default: ch[c].imm = v; break;
    }
}

#include "snap.h"
void exi_snap(Snap* s) { SNAP(s, ipl); SNAP(s, ch); SNAP(s, g_sram); SNAP(s, mc); }

/* ---- online sessions (online.c / net.c): every PC plays with the HOST's card, in memory - the same saves,
   unlocks and options everywhere; nothing an online game writes reaches anyone's card file. The PC's own card
   comes back when the session ends. ---- */
static u8* g_own_card;
static u32 g_own_size;
static FILE* g_own_file;
static Device g_own_dev;
static bool g_session_card;
const u8* exi_card_image(u32* n) { *n = g_card ? g_card_size : 0; return g_card; }
void exi_session_card(const u8* img, u32 n) {
    u8* copy = n ? (u8*)malloc(n) : NULL;
    if (copy) memcpy(copy, img, n);
    if (!g_session_card) {
        g_own_card = g_card; g_own_size = g_card_size; g_own_file = g_card_file; g_own_dev = g_dev[0][0];
        g_session_card = true;
    } else if (g_card && g_card != g_own_card) free(g_card);
    g_card_file = NULL;                                       /* (mc_flush: nothing written) */
    g_card = copy;
    g_card_size = copy ? n : 0;
    if (copy) g_dev[0][0] = (Device){true, mc_select, mc_xfer, mc_deselect, mc_dma, true};
    else memset(&g_dev[0][0], 0, sizeof g_dev[0][0]);
}
void exi_session_card_end(void) {
    if (!g_session_card) return;
    if (g_card && g_card != g_own_card) free(g_card);
    g_card = g_own_card; g_card_size = g_own_size; g_card_file = g_own_file; g_dev[0][0] = g_own_dev;
    g_session_card = false;
}
