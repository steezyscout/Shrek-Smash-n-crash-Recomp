/* Audio interface (0xCC006C00, 32-bit): +00 AICR (0 play, 1 stream rate 48 kHz, 2 int mask, 3 int, 4 int valid,
   5 sample counter reset, 6 DSP rate 32 kHz), +04 volume, +08 sample counter, +0C interrupt timing.
   Behaviour as Dolphin's HW/AudioInterface.cpp: while playing the counter advances at the stream rate; the AI
   interrupt fires when it passes the interrupt timing. (The DSP's own AI DMA output is in dsp.c.) */
#include "machine.h"

#include <string.h>

static struct { u32 cr, vr, count, it; u64 last; } ai;

static u64 cycles_per_sample(void) { return CPU_HZ / ((ai.cr & 2) ? 48000 : 32000); }
static bool playing(void) { return ai.cr & 1; }

static u32 counter(void) {
    return playing() ? ai.count + (u32)((m_now() - ai.last) / cycles_per_sample()) : ai.count;
}

static void update_int(void) {
    if ((ai.cr & 8) && (ai.cr & 4)) pi_raise(INT_AI); else pi_clear(INT_AI);
}

static void fire(u64 now, u32 arg);

static void reschedule(void) {
    m_unschedule(fire);
    if (!playing()) return;
    u32 left = ai.it - counter();
    if (left == 0 || left > 0x10000000u) left = 0x10000000u;
    m_schedule((u64)left * cycles_per_sample(), fire, 0);
}

static void fire(u64 now, u32 arg) {
    (void)now; (void)arg;
    if (!playing()) return;
    ai.cr |= 8;                        /* AIINT */
    update_int();
    ai.count = counter();
    ai.last = m_now();
    m_schedule(0x10000000ull * cycles_per_sample(), fire, 0);
}

void ai_init(void) { memset(&ai, 0, sizeof ai); m_register_event(fire, "ai_fire"); }

u32 ai_dsp_rate(void) { return (ai.cr & 0x40) ? 32000 : 48000; }    /* AIDFR: DSP output 32 / 48 kHz */

u32 ai_read(u32 off) {
    switch (off) {
    case 0x00: return ai.cr;
    case 0x04: return ai.vr;
    case 0x08: return counter();
    case 0x0C: return ai.it;
    default: return 0;
    }
}

void ai_write(u32 off, u32 v) {
    switch (off) {
    case 0x00: {
        u32 old = ai.cr;
        if (((old ^ v) & 1) || ((old ^ v) & 2)) { ai.count = counter(); ai.last = m_now(); }
        ai.cr = (old & 8) | (v & 0x57u);                 /* PSTAT, AISFR, mask, valid, AIDFR */
        if (v & 8) ai.cr &= ~8u;                         /* write 1: clear the interrupt */
        if (v & 0x20) { ai.count = 0; ai.last = m_now(); }
        update_int();
        reschedule();
        break;
    }
    case 0x04: ai.vr = v; break;
    case 0x08: ai.count = v; ai.last = m_now(); reschedule(); break;
    case 0x0C: ai.it = v; reschedule(); break;
    default: break;
    }
}

#include "snap.h"
void ai_snap(Snap* s) { SNAP(s, ai); }
