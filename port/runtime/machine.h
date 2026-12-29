/* SnC PC port runtime, phase 2: the machine - guest time, events, interrupts, hardware registers.
 *
 * The recompiled code returns to the dispatcher after every block (calls, returns and cross-chunk jumps all go
 * through it), so the whole guest state is in CPUState between blocks. The main loop runs one block, advances
 * guest time, fires due device events and delivers exceptions / interrupts the way the OS's exception template
 * (0x800C7C28) does, through the OS handler table at 0x80003000. Device behaviour follows Dolphin (GPL-2+). */
#ifndef SNC_MACHINE_H
#define SNC_MACHINE_H

#include "guest.h"

/* Gekko 486 MHz; time base and decrementer at bus clock / 4 = 40.5 MHz (1 tick = 12 CPU cycles). */
#define CPU_HZ 486000000ull
#define TB_DIV 12ull

/* PI interrupt causes (0xCC003000) */
enum {
    INT_GPERR = 1u << 0, INT_RSW = 1u << 1, INT_DI = 1u << 2, INT_SI = 1u << 3, INT_EXI = 1u << 4,
    INT_AI = 1u << 5, INT_DSP = 1u << 6, INT_MI = 1u << 7, INT_VI = 1u << 8, INT_PE_TOKEN = 1u << 9,
    INT_PE_FINISH = 1u << 10, INT_CP = 1u << 11, INT_DEBUG = 1u << 12, INT_HSP = 1u << 13,
    INT_RSWST = 1u << 16,
};

typedef void (*EventFn)(u64 now, u32 arg);

typedef struct Machine {
    CPUState* cpu;
    u64 cycles;                  /* guest CPU cycles run */
    u64 dec_set_tb;              /* decrementer: value written at time base dec_set_tb */
    u32 dec_value;
    bool dec_pending;
    u32 pi_cause, pi_mask;
    u64 blocks;
    u64 tb_offset;               /* mttbl / mttbu */
    bool trace_io;
    /* exact time inside a dispatch (m_now): cycles already in `cycles` plus what the running block has used */
    bool in_dispatch;
    s64 dc_start;                /* downcount when the current dispatch started */
    s64 dc_bias;                 /* forced-exit amount subtracted from downcount (pi_raise), not cycles */
} Machine;

extern Machine g_m;

/* Guest RAM: host memory holds 64 MB (cpu->ram_size = SNC_RAM_SIZE, guest.h / snc_cpu.h). The game is told it has
   g_game_ram (0x80000028 / 0x800000F0; the disc boot puts the FST at its top): 48 MB (harness.c; the console had 24:
   too little online and for big packs), as a development console. Registry RAM
   (registry.c) is 0x83000000..0x83FFFFFF, above both. */
extern u32 g_game_ram;
#define SNC_GAME_RAM g_game_ram
/* the end of game RAM as a guest address: pointer checks (0x81800000 with 24 MB, 0x83000000 with 48 MB - user's debug
   log 2026-11-28: with the mods the menus' objects were at 0x82B..., past the old fixed 0x81800000 checks) */
#define SNC_GRAM_END (0x80000000u + g_game_ram)
void snc_oob(u32 addr, u32 pc);       /* guest.c: an access past host guest RAM (counted, reported at exit) */
u32 phys_slow(u32 addr);              /* guest.c: past the 64 MB (counted; wraps) */
/* physical RAM offset of a guest / DMA address (26 bits, as the devices' DMA registers) */
static inline u32 phys(u32 addr) {
    u32 o = addr & 0x03FFFFFFu;
    if (__builtin_expect(o < SNC_RAM_SIZE, 1)) return o;
    return phys_slow(addr);
}
static inline u8* ram_at(u32 addr) { return g_m.cpu->ram + phys(addr); }

/* Guest time now, in CPU cycles: also exact in the middle of a dispatch (time base and decrementer reads, device
   registers, events scheduled by a register write), so what the game sees does not depend on where the
   recompiled code happens to return to the dispatcher. */
/* Work per cycle of game time: 1 = the console's processor (at 60 fields a second and below); above, as many times faster as there
   are more pictures to make (vi.c), or the counted time of a picture (over 1 ms) ends at ~350 pictures a second. */
extern u32 g_oc;
static inline u64 m_now(void) {
    if (!g_m.in_dispatch) return g_m.cycles;
    s64 used = g_m.dc_start - g_m.cpu->downcount - g_m.dc_bias;
    return g_m.cycles + (used > 0 ? (u64)used / g_oc : 0);
}
static inline u64 m_tb(void) { return m_now() / TB_DIV + g_m.tb_offset; }
u32 m_dec_read(void);
void m_dec_write(u32 v);

void m_init(CPUState* cpu);
/* Schedule fn(arg) after delay CPU cycles. */
void m_schedule(u64 delay_cycles, EventFn fn, u32 arg);
void pi_raise(u32 cause);
void pi_clear(u32 cause);
/* Runs until max_blocks, or a stop; returns a reason string. */
const char* m_run(u64 max_blocks);
void m_request_stop(const char* why);
/* call guest function `func` from a hook (argument registers set by the caller), back when it returns */
void m_call_guest(CPUState* c, u32 func);

/* hardware register access (hw.c), sizes 1, 2, 4 */
u32 hw_read(u32 addr, int size);
void hw_write(u32 addr, u32 value, int size);
void hw_init(void);

/* devices */
void dsp_init(void);
u32 dsp_read16(u32 off);
void dsp_write16(u32 off, u16 v);
void exi_init(void);
u32 exi_read(u32 off);
void exi_write(u32 off, u32 v);
u32 di_read(u32 off);
void di_write(u32 off, u32 v);
bool di_boot(const char* iso_path);
void vi_init(void);
u32 vi_read16(u32 off);
void vi_write16(u32 off, u16 v);
u64 vi_fields(void);
u64 vi_time60(void);                  /* game time in 60ths of a second (at 60 fields a second: a count of fields) */
double vi_time60f(void);
void ai_init(void);
u32 ai_read(u32 off);
void ai_write(u32 off, u32 v);
void m_unschedule(EventFn fn);
void m_register_event(EventFn fn, const char* name);
void gx_init(void);
void si_init(void);
u32 si_read(u32 off);
void si_write(u32 off, u32 v);
void si_poll(void);
u32 si_poll_lines(void);
void gx_gather(u32 v, int size);
u32 gx_pi_read(u32 off);
void gx_pi_write(u32 off, u32 v);
u32 gx_cp_read16(u32 off);
void gx_cp_write16(u32 off, u16 v);
u32 gx_pe_read16(u32 off);
void gx_pe_write16(u32 off, u16 v);
void gx_report(void);
u64 dsp_cmdlists(void);
u32 ai_dsp_rate(void);
void dsp_start_timers(void);
void audio_block(const u8* p, u32 rate);
void audio_flush(void);

/* The FP registers in the CPU state are the running thread's own (lazy FPU switching, machine.c): before runtime code
   reads, writes or saves them. */
bool snc_fp_unavailable(CPUState* c, uint32_t cia);
void m_own_fpu_swap(CPUState* c);
static inline void m_own_fpu(CPUState* c) { if (!(c->msr & 0x2000u)) m_own_fpu_swap(c); }

#endif
