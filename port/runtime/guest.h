/* SnC PC port runtime, phase 1: guest machine set-up around DolRecomp's CPU core. */
#ifndef SNC_GUEST_H
#define SNC_GUEST_H

#include "generated.h"

#define SNC_RETURN_MAGIC 0xDEAD0000u   /* LR sentinel: a guest call has returned when pc reaches it (outside
                                          RAM and its physical alias, so no code is found there) */
#define SNC_R2  0x804058A0u            /* small-data bases set by __start (snc-game-internals) */
#define SNC_R13 0x803F58A0u
#define SNC_LC_BASE 0xE0000000u        /* locked cache (RenderWare skinning uses it) */
#define SNC_LC_SIZE 0x4000u
#define SNC_RAM_HOST 0x40000000ull      /* fixed host address of guest RAM (snc_cpu.h addresses it as a constant) */
#ifndef SNC_RAM_SIZE
#define SNC_RAM_SIZE 0x04000000u        /* host guest RAM, 64 MB (same as snc_cpu.h): game RAM + registry RAM */
#endif

typedef struct {
    u32 reads, writes;                 /* hardware accesses (MMIO, unmapped) */
    u32 first_addr[64];
    u32 first_pc[64];
    u8  first_write[64];
    u32 nfirst;
} SncIoLog;

extern SncIoLog g_io;

typedef struct {
    u32 count;                         /* guest stores into the code range (excluding the allowed template) */
    u32 n, addr[32], pc[32];
} SncCodeWrites;
extern SncCodeWrites g_code_writes;

/* RAM of ram_mb MB (24 = real console), DOL loaded, bss cleared, CPU set up as after the IPL. */
bool snc_guest_init(CPUState* cpu, const char* dol_path, u32 ram_mb);
/* Calls the guest function at addr with up to 8 integer arguments; returns r3. ok=false if it did not return. */
u32 snc_call(CPUState* cpu, u32 addr, const u32* args, int nargs, u32 max_blocks, bool* ok);
void snc_io_report(void);
void snc_code_write_report(void);
/* Handles an exception the runtime emulates in place of the guest's own vector code; false = stop. */
bool snc_handle_exception(CPUState* cpu);

#endif
