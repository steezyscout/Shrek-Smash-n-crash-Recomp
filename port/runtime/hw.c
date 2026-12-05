/* Hardware registers 0xCC000000..0xCC00FFFF: routes reads / writes to the device modules. Registers without a
   device model yet are plain storage, and their first access is logged (that list is the to-do list). */
#include "machine.h"

#include <stdio.h>
#include <string.h>

static u8 g_regs[0x10000];          /* plain storage, big-endian */
static u8 g_seen[0x10000 / 2];      /* bit 0 read logged, bit 1 write logged */

static u32 st_read(u32 off, int size) {
    u32 v = 0;
    for (int i = 0; i < size; i++) v = (v << 8) | g_regs[(off + i) & 0xFFFF];
    return v;
}
static void st_write(u32 off, u32 v, int size) {
    for (int i = size - 1; i >= 0; i--) { g_regs[(off + i) & 0xFFFF] = (u8)v; v >>= 8; }
}

static void note(u32 off, int write, u32 v) {
    u8* s = &g_seen[(off & 0xFFFF) >> 1];
    if (*s & (1 << write)) return;
    *s |= (u8)(1 << write);
    if (g_m.trace_io)
        fprintf(stderr, "[hw] first %s %08X = %08X (pc %08X)\n", write ? "write" : "read ", 0xCC000000u | off, v,
                g_m.cpu->pc);
}

/* ---- PI (0xCC003000), 32-bit registers ---- */
static u32 pi_read(u32 off) {
    switch (off) {
    case 0x00: return g_m.pi_cause;
    case 0x04: return g_m.pi_mask;
    case 0x2C: return 0x246500B1u;     /* Flipper revision (retail GameCube, as Dolphin reports) */
    case 0x0C: case 0x10: case 0x14: return gx_pi_read(off);
    default: return st_read(0x3000 + off, 4);
    }
}
static void pi_write(u32 off, u32 v) {
    switch (off) {
    case 0x00: g_m.pi_cause &= ~(v & ~INT_RSWST); break;      /* write 1 to clear */
    case 0x04: g_m.pi_mask = v; if (g_m.pi_cause & g_m.pi_mask & 0x3FFFu) pi_raise(0); break;   /* unmasked: as raised */
    case 0x0C: case 0x10: case 0x14: gx_pi_write(off, v); break;
    default: st_write(0x3000 + off, v, 4); break;
    }
}

void hw_init(void) {
    memset(g_regs, 0, sizeof g_regs);
    memset(g_seen, 0, sizeof g_seen);
    dsp_init();
    exi_init();
    vi_init();
    ai_init();
    si_init();
    gx_init();
    dsp_start_timers();
}

/* 16-bit register blocks: CP 0x0000, PE 0x1000 */
static u32 rd16(u32 off) {
    if (off < 0x80) return gx_cp_read16(off);
    if (off >= 0x1000 && off < 0x1100) return gx_pe_read16(off - 0x1000);
    return 0;
}
static void wr16(u32 off, u16 v) {
    if (off < 0x80) gx_cp_write16(off, v);
    else if (off >= 0x1000 && off < 0x1100) gx_pe_write16(off - 0x1000, v);
}
static bool is16(u32 off) { return off < 0x80 || (off >= 0x1000 && off < 0x1100); }

u32 hw_read(u32 addr, int size) {
    u32 off = addr & 0xFFFF;
    u32 v;
    if (off >= 0x3000 && off < 0x3100 && size == 4) v = pi_read(off - 0x3000);
    else if (off >= 0x6800 && off < 0x6840 && size == 4) v = exi_read(off - 0x6800);
    else if (off >= 0x6000 && off < 0x6040 && size == 4) v = di_read(off - 0x6000);
    else if (off >= 0x6C00 && off < 0x6C20 && size == 4) v = ai_read(off - 0x6C00);
    else if (off >= 0x6400 && off < 0x6500 && size == 4) v = si_read(off - 0x6400);
    else if (is16(off)) {
        if (size == 4) v = (rd16(off) << 16) | rd16(off + 2);
        else if (size == 2) v = rd16(off);
        else v = (rd16(off & ~1u) >> ((off & 1) ? 0 : 8)) & 0xFF;
    } else if (off >= 0x8000 && off < 0x9000) v = 0;
    else if (off >= 0x2000 && off < 0x2100) {
        if (size == 4) v = (vi_read16(off - 0x2000) << 16) | vi_read16(off - 0x2000 + 2);
        else if (size == 2) v = vi_read16(off - 0x2000);
        else v = (vi_read16((off - 0x2000) & ~1u) >> ((off & 1) ? 0 : 8)) & 0xFF;
    }
    else if (off >= 0x5000 && off < 0x5200) {
        if (size == 4) v = (dsp_read16(off - 0x5000) << 16) | dsp_read16(off - 0x5000 + 2);
        else if (size == 2) v = dsp_read16(off - 0x5000);
        else v = (dsp_read16((off - 0x5000) & ~1u) >> ((off & 1) ? 0 : 8)) & 0xFF;
    } else {
        v = st_read(off, size);
        note(off, 0, v);
    }
    return v;
}

void hw_write(u32 addr, u32 v, int size) {
    u32 off = addr & 0xFFFF;
    if (off >= 0x3000 && off < 0x3100 && size == 4) { pi_write(off - 0x3000, v); return; }
    if (off >= 0x6800 && off < 0x6840 && size == 4) { exi_write(off - 0x6800, v); return; }
    if (off >= 0x6000 && off < 0x6040 && size == 4) { di_write(off - 0x6000, v); return; }
    if (off >= 0x6C00 && off < 0x6C20 && size == 4) { ai_write(off - 0x6C00, v); return; }
    if (off >= 0x6400 && off < 0x6500 && size == 4) { si_write(off - 0x6400, v); return; }
    if (off >= 0x8000 && off < 0x9000) { gx_gather(v, size); return; }     /* write-gather pipe */
    if (is16(off) && size >= 2) {
        if (size == 4) { wr16(off, (u16)(v >> 16)); wr16(off + 2, (u16)v); }
        else wr16(off, (u16)v);
        return;
    }
    if (off >= 0x2000 && off < 0x2100 && size >= 2) {
        if (size == 4) { vi_write16(off - 0x2000, (u16)(v >> 16)); vi_write16(off - 0x2000 + 2, (u16)v); }
        else vi_write16(off - 0x2000, (u16)v);
        return;
    }
    if (off >= 0x5000 && off < 0x5200) {
        if (size == 4) { dsp_write16(off - 0x5000, (u16)(v >> 16)); dsp_write16(off - 0x5000 + 2, (u16)v); }
        else if (size == 2) dsp_write16(off - 0x5000, (u16)v);
        else note(off, 1, v);
        return;
    }
    note(off, 1, v);
    st_write(off, v, size);
}

#include "snap.h"
void hw_snap(Snap* s) { SNAP(s, g_regs); }
