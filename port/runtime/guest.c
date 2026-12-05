#include "guest.h"
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

SncIoLog g_io;
u8 g_snc_lc[SNC_LC_SIZE];                       /* the locked cache; the generated code reaches it inline (snc_cpu.h) */
#define g_locked_cache g_snc_lc

static u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

static void io_note(CPUState* cpu, u32 ea, int write) {
    if (write) g_io.writes++; else g_io.reads++;
    for (u32 i = 0; i < g_io.nfirst; i++)
        if (g_io.first_addr[i] == ea && g_io.first_write[i] == write) return;
    if (g_io.nfirst < 64) {
        g_io.first_addr[g_io.nfirst] = ea;
        g_io.first_pc[g_io.nfirst] = cpu->pc;
        g_io.first_write[g_io.nfirst] = (u8)write;
        g_io.nfirst++;
    }
}

static u8* lc_ptr(u32 ea, u8 size) {
    /* (64-bit end: an address near 0xFFFFFFFF wrapped past the test and read far outside the buffer - the host's
       game closed after races, user 2026-11-27) */
    if (ea >= SNC_LC_BASE && (u64)ea + size <= (u64)SNC_LC_BASE + SNC_LC_SIZE) return g_locked_cache + (ea - SNC_LC_BASE);
    return NULL;
}

/* accesses past host guest RAM (64 MB: 0x84000000.. / 0xC4000000.., or DMA past it): none expected. (Measured with
   24 MB of game RAM: the stock game never touched 0x81800000.. either, where registry RAM was then.) */
static u64 g_oob_n;
static u32 g_oob_first, g_oob_first_pc;
void snc_oob(u32 addr, u32 pc) {
    if (!g_oob_n++) { g_oob_first = addr; g_oob_first_pc = pc; }
}
void snc_oob_report(void) {
    printf("guest accesses past guest RAM: %llu", (unsigned long long)g_oob_n);
    if (g_oob_n) printf(" (first %08X, pc %08X)", g_oob_first, g_oob_first_pc);
    printf("\n");
}
u32 g_game_ram = 0x01800000u;         /* RAM size the game is told (machine.h); 24 MB unless packs are loaded */
u32 phys_slow(u32 addr) {
    u32 o = addr & 0x03FFFFFFu;
    snc_oob(addr, 0);
    return o < g_m.cpu->ram_size ? o : o % g_m.cpu->ram_size;
}
static bool past_24mb(u32 ea) {                    /* past host guest RAM, below the hardware / locked cache */
    return (ea >= 0x84000000u && ea < 0x90000000u) || (ea >= 0xC4000000u && ea < 0xCC000000u);
}

static u64 ext_read(CPUState* cpu, u32 ea, u8 size) {
    u8* p = lc_ptr(ea, size);
    if (p) {
        u64 v = 0;
        for (u8 i = 0; i < size; i++) v = (v << 8) | p[i];
        return v;
    }
    if (past_24mb(ea)) snc_oob(ea, cpu->pc);
    if (ea >= SNC_LC_BASE) {                                     /* (no memory there: a bad pointer - logged) */
        static int n;
        if (n < 20) { n++; fprintf(stderr, "guest: read of %08X (no memory there) at pc %08X lr %08X (r3 %08X r28 %08X r29 %08X r30 %08X r31 %08X)%c",
                                    ea, cpu->pc, cpu->lr, cpu->gpr[3], cpu->gpr[28], cpu->gpr[29], cpu->gpr[30], cpu->gpr[31], 10); }

    }
    if (g_m.trace_io) io_note(cpu, ea, 0);
    if (ea >= 0xCC000000u && ea < 0xCC010000u) {
        if (size == 8) return ((u64)hw_read(ea, 4) << 32) | hw_read(ea + 4, 4);
        return hw_read(ea, size);
    }
    return 0;
}

static void ext_write(CPUState* cpu, u32 ea, u64 value, u8 size) {
    u8* p = lc_ptr(ea, size);
    if (p) {
        for (int i = size - 1; i >= 0; i--) { p[i] = (u8)value; value >>= 8; }
        return;
    }
    if (past_24mb(ea)) snc_oob(ea, cpu->pc);
    if (g_m.trace_io) io_note(cpu, ea, 1);
    if (ea >= 0xCC000000u && ea < 0xCC010000u) {
        if (size == 8) { hw_write(ea, (u32)(value >> 32), 4); hw_write(ea + 4, (u32)value, 4); }
        else hw_write(ea, (u32)value, size);
    }
}

/* Special registers the core leaves to the host: HID0/1, BATs, L2CR, WPAR, DMA, performance counters ... */
static u32 g_spr[1024];

static u32 spr_read(CPUState* cpu, u16 spr, u32 cia) {
    (void)cpu; (void)cia;
    if (spr == 287) return PPC_GEKKO_PVR;
    return g_spr[spr & 1023];
}

/* Locked-cache DMA (DMA_U 922 = memory address | length high, DMA_L 923 = cache address | LD | length low | T | F):
   triggered by writing DMA_L with T set; length in 32-byte lines, 0 = 128. Runs at once. */
static void lc_dma(CPUState* cpu) {
    u32 u = g_spr[922], l = g_spr[923];
    u32 lines = ((u & 0x1F) << 2) | ((l >> 2) & 3);
    if (!lines) lines = 128;
    u32 mem = u & ~0x1Fu, lc = l & ~0x1Fu;            /* mem is a PHYSICAL address (not through the CPU's map) */
    (void)cpu;
    for (u32 i = 0; i < lines * 32; i++) {
        u8* c = lc_ptr(lc + i, 1);
        if (!c) break;
        if (l & 0x10) *c = *ram_at(mem + i);          /* LD: memory -> locked cache */
        else *ram_at(mem + i) = *c;                   /* store: locked cache -> memory */
    }
    g_spr[923] = l & ~0x2u;                           /* T clear: done */
}

static void spr_write(CPUState* cpu, u16 spr, u32 value, u32 cia) {
    (void)cia;
    g_spr[spr & 1023] = value;
    if (spr == 923 && (value & 0x2)) lc_dma(cpu);
}

/* Instructions DolRecomp's C backend hands to the host (all in SDK / OS code, see docs): mfspr / mtspr of the
   supervisor registers, and cache maintenance (no-ops: the host has one coherent memory). Execution resumes at
   the next instruction. */
static void fallback(CPUState* cpu, u32 raw, u32 cia) {
    u32 op = raw >> 26, xo = (raw >> 1) & 0x3FF, rd = (raw >> 21) & 31;
    u32 spr = ((raw >> 16) & 31) | (((raw >> 11) & 31) << 5);
    if (op == 31 && xo == 339) {                       /* mfspr */
        cpu->gpr[rd] = spr == 22 ? m_dec_read() : spr_read(cpu, (u16)spr, cia);
    } else if (op == 31 && xo == 467) {                /* mtspr */
        if (spr == 284 || spr == 285) {                  /* mttbl / mttbu: the machine keeps an offset */
            u64 tb = m_tb();
            tb = spr == 284 ? (tb & 0xFFFFFFFF00000000ull) | cpu->gpr[rd]
                            : (tb & 0xFFFFFFFFull) | ((u64)cpu->gpr[rd] << 32);
            g_m.tb_offset = tb - m_now() / TB_DIV;
            cpu->timebase = tb;
        } else if (spr == 22) m_dec_write(cpu->gpr[rd]);
        else spr_write(cpu, (u16)spr, cpu->gpr[rd], cia);
    } else if (op == 31 && (xo == 54 || xo == 86 || xo == 470 || xo == 982)) {
        /* dcbst, dcbf, dcbi, icbi */
    } else {
        fprintf(stderr, "unhandled fallback instruction %08X at %08X\n", raw, cia);
        ppc_program_exception(cpu, PPC_PROGRAM_ILLEGAL, cia);
        return;
    }
    cpu->pc = cia + 4;
}

/* Code-write guard: the recompiled code is fixed, so a guest store into the code range would be silently ignored
   by execution. Every such store is logged (first 32 distinct addresses). Allowed: the SDK's exception-handler
   template (__OSInitExceptions patches 0x800C7C80 / 0x800C7C90 before copying the template to the low vectors;
   that code only runs from the copies, and our runtime handles exceptions natively). See PC_PORT_PLAN phase 1. */
static CPUState* g_cpu;
static u32 g_code_lo, g_code_hi;
SncCodeWrites g_code_writes;

static void code_write_guard(u32 offset, u32 size, void* user) {
    (void)user;
    u32 a = GC_RAM_BASE + offset;
    if (a + size <= g_code_lo || a >= g_code_hi) return;
    if (a >= 0x800C7C28u && a < 0x800C7CB0u) return;      /* exception template __OSEVStart (mtsprg0 r4) .. rfi:
                                                              patched at 0x800C7C80 (debugger slot) and 0x800C7C90 */
    g_code_writes.count++;
    for (u32 i = 0; i < g_code_writes.n; i++) if (g_code_writes.addr[i] == a) return;
    if (g_code_writes.n < 32) {
        g_code_writes.addr[g_code_writes.n] = a;
        g_code_writes.pc[g_code_writes.n] = g_cpu ? g_cpu->pc : 0;
        g_code_writes.n++;
    }
}

bool snc_guest_init(CPUState* cpu, const char* dol_path, u32 ram_mb) {
    if (!cpu_init(cpu)) return false;
    if (ram_mb != 24) {
        /* the game's RAM is 24 MB (SNC_GAME_RAM); the fast paths use a constant host size (snc_cpu.h SNC_RAM_SIZE) */
        fprintf(stderr, "guest RAM %u MB: the port runs the game with 24 MB\n", ram_mb);
        return false;
    }
    /* guest RAM at the fixed host address the generated code's fast paths use (snc_cpu.h SNC_RAM_HOST): the game's
       24 MB plus the registry RAM above it */
    cpu->ram_size = SNC_RAM_SIZE;
    {
        extern __declspec(dllimport) void* __stdcall VirtualAlloc(void*, size_t, unsigned long, unsigned long);
        u8* ram = (u8*)VirtualAlloc((void*)(uintptr_t)SNC_RAM_HOST, cpu->ram_size,
                                    0x203000 /* commit|reserve|write watch: net.c finds the pages written per tick */,
                                    0x04 /* read/write */);
        if (ram != (u8*)(uintptr_t)SNC_RAM_HOST) {
            fprintf(stderr, "cannot map guest RAM at host address %llX\n", (unsigned long long)SNC_RAM_HOST);
            return false;
        }
        free(cpu->ram);
        cpu->ram = ram;                                   /* zeroed by the system */
    }
    FILE* f = fopen(dol_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", dol_path); return false; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    u8* d = (u8*)malloc((size_t)n);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return false; }
    fclose(f);
    /* bss first: the DOL's bss range spans .sdata / .sdata2 too, which the section copy then fills */
    u32 bss = be32(d + 0xD8), bss_size = be32(d + 0xDC);
    memset(cpu->ram + (bss - GC_RAM_BASE), 0, bss_size);
    g_code_lo = 0xFFFFFFFFu; g_code_hi = 0;
    for (int i = 0; i < 18; i++) {
        u32 off = be32(d + 4 * i), addr = be32(d + 0x48 + 4 * i), size = be32(d + 0x90 + 4 * i);
        if (size) memcpy(cpu->ram + (addr - GC_RAM_BASE), d + off, size);
        if (size && i < 7 && addr >= 0x80003100u) {          /* the game's text sections (not a test driver) */
            if (addr < g_code_lo) g_code_lo = addr;
            if (addr + size > g_code_hi && addr < 0x80400000u) g_code_hi = addr + size;
        }
    }
    g_cpu = cpu;
    ppc_set_mem_write_journal(code_write_guard, NULL);
    cpu->pc = be32(d + 0xE0);
    free(d);

    cpu->msr = 0x00002032u;            /* FP, IR/DR (as the SDK runs), RI */
    cpu->hid2 = PPC_HID2_LSQE | PPC_HID2_PSE;
    cpu->gpr[1] = 0x81700000u;         /* a scratch stack for harness calls (below the IPL's area) */
    cpu->gpr[2] = SNC_R2;
    cpu->gpr[13] = SNC_R13;
    for (int i = 2; i < 8; i++) cpu->gqr[i] = 0;   /* OSInit sets the real ones */
    cpu->external_read = ext_read;
    cpu->external_write = ext_write;
    cpu->spr_read = spr_read;
    cpu->spr_write = spr_write;
    cpu->instruction_fallback = fallback;
    m_init(cpu);
    /* boot info the IPL leaves (0x80000020..): magic, memory size, arena hi as Dolphin's HLE boot does */
    mem_write32(cpu, 0x80000020u, 0x0D15EA5Eu);
    mem_write32(cpu, 0x80000028u, SNC_GAME_RAM);            /* the game sees 24 MB; above it is registry RAM */
    mem_write32(cpu, 0x8000002Cu, 1);
    mem_write32(cpu, 0x800000F0u, SNC_GAME_RAM);
    mem_write32(cpu, 0x800000F8u, 162000000u);
    mem_write32(cpu, 0x800000FCu, 486000000u);
    return true;
}

bool snc_handle_exception(CPUState* cpu) {
    if (cpu->exception == PPC_EXC_SYSTEM_CALL) {
        /* The SDK's only system call (0x800C9864, PPCSync-style) asks the handler OSInit copies to 0xC00 to
           sync the write buffer: nothing to do on the host. Return as its rfi would. */
        cpu->msr = cpu->srr1 & 0x87C0FFFFu;
        cpu->pc = cpu->srr0;
        cpu->exception = 0;
        return true;
    }
    return false;
}

u32 snc_call(CPUState* cpu, u32 addr, const u32* args, int nargs, u32 max_blocks, bool* ok) {
    for (int i = 0; i < nargs && i < 8; i++) cpu->gpr[3 + i] = args[i];
    cpu->lr = SNC_RETURN_MAGIC;
    cpu->pc = addr;
    cpu->exception = 0;
    dolrecomp_run_blocks(cpu, max_blocks);
    if (ok) *ok = cpu->pc == SNC_RETURN_MAGIC && !cpu->exception;
    return cpu->gpr[3];
}

static const char* hw_name(u32 a) {
    static const struct { u32 base; const char* n; } t[] = {
        {0xCC000000u, "CP"}, {0xCC001000u, "PE"}, {0xCC002000u, "VI"}, {0xCC003000u, "PI"}, {0xCC004000u, "MI"},
        {0xCC005000u, "DSP"}, {0xCC006000u, "DI"}, {0xCC006400u, "SI"}, {0xCC006800u, "EXI"}, {0xCC006C00u, "AI"},
        {0xCC008000u, "GX FIFO"}, {0xCC010000u, "?"}};
    const char* n = "unmapped";
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (a >= t[i].base && a < 0xCD000000u) n = t[i].n;
    return n;
}

void snc_code_write_report(void) {
    snc_oob_report();
    printf("stores into code: %u (code range %08X-%08X)\n", g_code_writes.count, g_code_lo, g_code_hi);
    for (u32 i = 0; i < g_code_writes.n; i++)
        printf("  %08X at pc %08X\n", g_code_writes.addr[i], g_code_writes.pc[i]);
}

void snc_io_report(void) {
    printf("hardware accesses: %u reads, %u writes; first distinct ones:\n", g_io.reads, g_io.writes);
    for (u32 i = 0; i < g_io.nfirst; i++)
        printf("  %s %08X (%s) at pc %08X\n", g_io.first_write[i] ? "W" : "R", g_io.first_addr[i],
               hw_name(g_io.first_addr[i]), g_io.first_pc[i]);
}

#include "snap.h"
void guest_snap(Snap* s) {
    SNAP(s, g_locked_cache); SNAP(s, g_spr); SNAP(s, g_io); SNAP(s, g_code_writes);
}
