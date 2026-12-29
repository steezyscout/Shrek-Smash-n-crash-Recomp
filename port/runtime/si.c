/* Serial interface (0xCC006400): controller ports. Behaviour as Dolphin's HW/SI (SI.cpp, SI_DeviceGCController,
   SI_DeviceNull): per channel +00 output (command / motor / mode), +04 / +08 input high / low (reading clears
   RDST); +30 SIPOLL, +34 SICOMCSR (buffer transfers: TSTART, lengths, TC / RDST interrupts), +38 SISR (errors,
   RDST per channel, WR: send the output words), +80..+FF transfer buffer. Port 0 has a standard controller (state
   from input.c); the others are empty. Polling: vi.c calls si_poll at the SIPOLL rate. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u16 buttons; u8 sx, sy, cx, cy, tl, tr; bool connected; } PadState;
void input_pad(int port, PadState* p);

static struct { u32 out, in_hi, in_lo; u8 mode; } ch[4];
static u32 poll_reg, csr, sr, exilk;
static u8 buf[128];

static u32 rdst_bit(int c) { return 1u << (29 - 8 * c); }
static u32 norep_bit(int c) { return 1u << (27 - 8 * c); }

static void update_int(void) {
    if (sr & (rdst_bit(0) | rdst_bit(1) | rdst_bit(2) | rdst_bit(3))) csr |= 1u << 28; else csr &= ~(1u << 28);
    bool on = ((csr >> 28) & (csr >> 27) & 1) || ((csr >> 31) & (csr >> 30) & 1);
    if (on) pi_raise(INT_SI); else pi_clear(INT_SI);
}

/* poll data for a standard controller (analog mode as Dolphin's GetData) */
static bool pad_data(int c, u32* hi, u32* lo) {
    PadState p;
    input_pad(c, &p);
    if (!p.connected) return false;
    *hi = p.sy | ((u32)p.sx << 8) | ((u32)(p.buttons | 0x0080) << 16);
    u32 m = ch[c].mode, a = 0, b = 0;     /* analog A / B buttons: not used */
    switch (m) {
    case 1: *lo = (b >> 4) | ((a >> 4) << 4) | ((u32)p.tr << 8) | ((u32)p.tl << 16) | ((u32)(p.cy >> 4) << 24) | ((u32)(p.cx >> 4) << 28); break;
    case 2: *lo = b | (a << 8) | ((u32)(p.tr >> 4) << 16) | ((u32)(p.tl >> 4) << 20) | ((u32)(p.cy >> 4) << 24) | ((u32)(p.cx >> 4) << 28); break;
    case 3: *lo = p.tr | ((u32)p.tl << 8) | ((u32)p.cy << 16) | ((u32)p.cx << 24); break;
    case 4: *lo = b | (a << 8) | ((u32)p.cy << 16) | ((u32)p.cx << 24); break;
    default: *lo = (b >> 4) | ((a >> 4) << 4) | ((u32)(p.tr >> 4) << 8) | ((u32)(p.tl >> 4) << 12) | ((u32)p.cy << 16) | ((u32)p.cx << 24); break;
    }
    return true;
}

/* buffer transfer to a device: response length, -1 = no response */
static int run_buffer(int c) {
    PadState p;
    input_pad(c, &p);
    if (!p.connected) return -1;
    switch (buf[0]) {
    case 0x00: case 0xFF: buf[0] = 0x09; buf[1] = 0x00; buf[2] = 0x00; return 3;     /* ID: standard controller */
    case 0x40: {
        u32 hi, lo;
        pad_data(c, &hi, &lo);
        for (int i = 0; i < 4; i++) { buf[i] = (u8)(hi >> (24 - 8 * i)); buf[4 + i] = (u8)(lo >> (24 - 8 * i)); }
        return 8;
    }
    case 0x41: case 0x42:                                    /* origin: centred (as Dolphin) */
        memset(buf, 0, 10);
        buf[2] = buf[3] = buf[4] = buf[5] = 0x80;
        return 10;
    default: return 0;
    }
}

void si_poll(void) {
    void gfx_poll(void);
    extern int g_tl_on; void tl_ev(const char*, u32);
    if (g_tl_on) tl_ev("poll", 0);
    gfx_poll();                              /* pace, then fresh host input (window mode) */
    if (g_tl_on) tl_ev("polled", 0);
    for (int c = 0; c < 4; c++) {
        u32 hi, lo;
        u32 errlatch = ch[c].in_hi & 0x40000000u;
        if (pad_data(c, &hi, &lo)) { ch[c].in_hi = hi; ch[c].in_lo = lo; sr |= rdst_bit(c); }
        else { sr |= norep_bit(c); errlatch = 0x40000000u; ch[c].in_hi |= 0x80000000u; }
        ch[c].in_hi = (ch[c].in_hi & ~0x40000000u) | errlatch;
    }
    update_int();
}

/* the pads read once more, right before the game reads them (vi.c vi_loop_top): only what changed since the field's poll, so
   that nothing at all is different for the game when nothing was pressed in between */
void si_latch(void) {
    static int dtm = -1; if (dtm < 0) dtm = getenv("SNC_DTM") != NULL;
    if (dtm) return;                         /* (a recording for Dolphin: a line per read, at the same reads as there) */
    for (int c = 0; c < 4; c++) {
        u32 hi, lo;
        if (!pad_data(c, &hi, &lo)) continue;
        hi |= ch[c].in_hi & 0x40000000u;
        if ((ch[c].in_hi & 0x80000000u) || (hi == ch[c].in_hi && lo == ch[c].in_lo)) continue;
        ch[c].in_hi = hi; ch[c].in_lo = lo; sr |= rdst_bit(c);
    }
    update_int();
}

/* SIPOLL X: lines between polls. As Dolphin: 0 means no further poll in this field (the next one is scheduled at
   the field boundary). */
u32 si_poll_lines(void) { return (poll_reg >> 16) & 0x3FF; }

void si_init(void) {
    memset(ch, 0, sizeof ch);
    for (int c = 0; c < 4; c++) ch[c].mode = 3;
    csr = sr = exilk = 0;
    poll_reg = 492u << 16;                         /* reset value X = 492 (Dolphin SI.cpp) */
}

u32 si_read(u32 off) {
    if (off >= 0x80 && off < 0x100) {
        u32 i = off - 0x80;
        return ((u32)buf[i] << 24) | ((u32)buf[i + 1] << 16) | ((u32)buf[i + 2] << 8) | buf[i + 3];
    }
    if (off < 0x30) {
        int c = (int)(off / 0xC);
        switch (off % 0xC) {
        case 0: return ch[c].out;
        case 4: sr &= ~rdst_bit(c); update_int(); return ch[c].in_hi;
        default: sr &= ~rdst_bit(c); update_int(); return ch[c].in_lo;
        }
    }
    switch (off) {
    case 0x30: return poll_reg;
    case 0x34: return csr;
    case 0x38: return sr;
    case 0x3C: return exilk;
    default: return 0;
    }
}

void si_write(u32 off, u32 v) {
    if (off >= 0x80 && off < 0x100) {
        u32 i = off - 0x80;
        buf[i] = (u8)(v >> 24); buf[i + 1] = (u8)(v >> 16); buf[i + 2] = (u8)(v >> 8); buf[i + 3] = (u8)v;
        return;
    }
    if (off < 0x30) {
        int c = (int)(off / 0xC);
        if (off % 0xC == 0) ch[c].out = v;
        else if (off % 0xC == 4) ch[c].in_hi = v;
        else ch[c].in_lo = v;
        return;
    }
    switch (off) {
    case 0x30: poll_reg = v; break;
    case 0x34: {
        /* keep TSTART / ints; take channel, lengths, masks */
        csr = (csr & 0x90000001u) | (v & 0x487F7F06u);
        if (v & (1u << 28)) csr &= ~(1u << 28);
        if (v & (1u << 31)) csr &= ~(1u << 31);
        if (v & 1) {
            int c = (int)((csr >> 1) & 3);
            int n = run_buffer(c);
            if (n != 0) {
                csr &= ~1u;
                if (n < 0) { csr |= 1u << 29; sr |= norep_bit(c); } else csr &= ~(1u << 29);
                csr |= 1u << 31;                                 /* TC interrupt */
            } else csr &= ~1u;
        }
        update_int();
        break;
    }
    case 0x38: {
        sr &= ~(v & 0x0F0F0F0Fu);                                 /* error bits: write 1 to clear */
        if (v & 0x80000000u) {                                    /* WR: output words to the devices */
            for (int c = 0; c < 4; c++) {
                bool en = (poll_reg >> (7 - c)) & 1;
                if (((ch[c].out >> 16) & 0xFF) == 0x40 && !en) ch[c].mode = (u8)(ch[c].out >> 8);
            }
            sr &= ~(0x80000000u | 0x10101010u);
        }
        update_int();
        break;
    }
    case 0x3C: exilk = v; break;
    default: break;
    }
}

void si_debug(void) {
    printf("SI: poll %08X csr %08X sr %08X ch0 out %08X in %08X %08X mode %u\n", poll_reg, csr, sr, ch[0].out,
           ch[0].in_hi, ch[0].in_lo, ch[0].mode);
}

#include "snap.h"
void si_snap(Snap* s) { SNAP(s, ch); SNAP(s, poll_reg); SNAP(s, csr); SNAP(s, sr); SNAP(s, exilk); SNAP(s, buf); }
