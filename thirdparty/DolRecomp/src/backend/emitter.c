// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 ExpansionPak

#include "emitter.h"
#include "backend/c_cfg.h"

#include <stdlib.h>
#include <string.h>

/* SnC port: per-function analysis results (F1 float typing, lfd_pair), set by emit_function */
static _Thread_local const PPCInst* g_ft_base;
static _Thread_local u32 g_ft_count;
static _Thread_local const u32* g_ft_s0;       /* bit r: ps0 of FPR r is a single, before the instruction */
static _Thread_local const u32* g_ft_s1;       /* the same for ps1 */
static _Thread_local const u8* g_ft_blk;       /* 1: a block starts here (label, hook, patch) */

static u32 cr_field_shift(u8 crf) {
    return 4u * (7u - (u32)crf);
}

static u32 ppc_mask32(u8 mb, u8 me) {
    u32 mask = 0;
    u8 bit = mb;

    for (;;) {
        mask |= 0x80000000u >> bit;
        if (bit == me)
            break;
        bit = (u8)((bit + 1) & 31);
    }

    return mask;
}

static void emit_set_cr0_from_gpr(FILE* out, u8 reg) {
    fprintf(out, "        u32 cr_bits = 0;\n");
    fprintf(out, "        s32 cr_value = (s32)ctx->gpr[%u];\n", reg);
    fprintf(out, "        if (cr_value < 0)  cr_bits |= 0x8u;\n");
    fprintf(out, "        if (cr_value > 0)  cr_bits |= 0x4u;\n");
    fprintf(out, "        if (cr_value == 0) cr_bits |= 0x2u;\n");
    fprintf(out, "        cr_bits |= SNC_XER_SO(ctx);\n");   /* SnC port: XER[SO], see snc_cpu.h */
    fprintf(out, "        ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (cr_bits << 28);\n");
}

static void emit_set_cr1_from_fpscr(FILE* out) {
    fprintf(out, "        ctx->cr = (ctx->cr & 0xF0FFFFFFu) | ((ctx->fpscr >> 4) & 0x0F000000u);\n");
}

static void emit_compare_s32(FILE* out, u8 crf, const char* lhs, const char* rhs) {
    u32 shift = cr_field_shift(crf);

    fprintf(out, "    {\n");
    fprintf(out, "        s32 val_a = (s32)(%s);\n", lhs);
    fprintf(out, "        s32 val_b = (s32)(%s);\n", rhs);
    fprintf(out, "        u32 cr_bits = 0;\n");
    fprintf(out, "        if (val_a < val_b)  cr_bits |= 0x8u;\n");
    fprintf(out, "        if (val_a > val_b)  cr_bits |= 0x4u;\n");
    fprintf(out, "        if (val_a == val_b) cr_bits |= 0x2u;\n");
    fprintf(out, "        cr_bits |= SNC_XER_SO(ctx);\n");   /* SnC port: XER[SO], see snc_cpu.h */
    fprintf(out, "        ctx->cr = (ctx->cr & ~(0xFu << %u)) | (cr_bits << %u);\n",
            shift, shift);
    fprintf(out, "    }\n");
}

static void emit_compare_u32(FILE* out, u8 crf, const char* lhs, const char* rhs) {
    u32 shift = cr_field_shift(crf);

    fprintf(out, "    {\n");
    fprintf(out, "        u32 val_a = (u32)(%s);\n", lhs);
    fprintf(out, "        u32 val_b = (u32)(%s);\n", rhs);
    fprintf(out, "        u32 cr_bits = 0;\n");
    fprintf(out, "        if (val_a < val_b)  cr_bits |= 0x8u;\n");
    fprintf(out, "        if (val_a > val_b)  cr_bits |= 0x4u;\n");
    fprintf(out, "        if (val_a == val_b) cr_bits |= 0x2u;\n");
    fprintf(out, "        cr_bits |= SNC_XER_SO(ctx);\n");   /* SnC port: XER[SO], see snc_cpu.h */
    fprintf(out, "        ctx->cr = (ctx->cr & ~(0xFu << %u)) | (cr_bits << %u);\n",
            shift, shift);
    fprintf(out, "    }\n");
}

static void emit_ps_merge(FILE* out, const PPCInst* inst,
                          bool use_a_ps1, bool use_b_ps1) {
    const char* a_bank = use_a_ps1 ? "ps1" : "fpr";
    const char* b_bank = use_b_ps1 ? "ps1" : "fpr";

    fprintf(out, "    {\n");
    fprintf(out, "        f64 ps0 = ctx->%s[%u];\n",
            a_bank, inst->rA);
    fprintf(out, "        f64 ps1 = ctx->%s[%u];\n",
            b_bank, inst->rB);
    fprintf(out, "        ctx->fpr[%u] = ps0;\n", inst->rD);
    fprintf(out, "        ctx->ps1[%u] = ps1;\n", inst->rD);
    fprintf(out, "    }\n");
}

static void emit_fcompare(FILE* out, const PPCInst* inst) {
    fprintf(out, "    ppc_fcmp(ctx, %u, ctx->fpr[%u], ctx->fpr[%u], %s);\n",
            inst->crfD, inst->rA, inst->rB,
            inst->op == PPC_OP_FCMPO ? "true" : "false");
}

static _Thread_local const char* g_imm_expr;
static _Thread_local bool g_imm_used;
static void emit_dform_ea(FILE* out, u8 ra, s16 simm, bool update) {
    if (g_imm_expr) {                                        /* SnC port: displacement from DOLRECOMP_PATCHES */
        g_imm_used = true;
        if (ra == 0 && !update) fprintf(out, "(u32)(s32)(%s)", g_imm_expr);
        else fprintf(out, "ctx->gpr[%u] + (u32)(s32)(%s)", ra, g_imm_expr);
        return;
    }
    if (ra == 0 && !update) {
        fprintf(out, "(u32)(s32)(%d)", (int)simm);
    } else {
        fprintf(out, "ctx->gpr[%u] + (u32)(s32)(%d)", ra, (int)simm);
    }
}

static void emit_xform_ea(FILE* out, u8 ra, u8 rb, bool update) {
    if (ra == 0 && !update) {
        fprintf(out, "ctx->gpr[%u]", rb);
    } else {
        fprintf(out, "ctx->gpr[%u] + ctx->gpr[%u]", ra, rb);
    }
}

static void emit_load(FILE* out, const PPCInst* inst, const char* read_expr,
                      bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_dform_ea(out, inst->rA, inst->simm, update);
    fprintf(out, ";\n");
    fprintf(out, "        ctx->gpr[%u] = %s;\n", inst->rD, read_expr);
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_loadx(FILE* out, const PPCInst* inst, const char* read_expr,
                       bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_xform_ea(out, inst->rA, inst->rB, update);
    fprintf(out, ";\n");
    fprintf(out, "        ctx->gpr[%u] = %s;\n", inst->rD, read_expr);
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_store(FILE* out, const PPCInst* inst, const char* write_func,
                       const char* cast_type, bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_dform_ea(out, inst->rA, inst->simm, update);
    fprintf(out, ";\n");
    fprintf(out, "        %s(ctx, ea, (%s)ctx->gpr[%u]);\n",
            write_func, cast_type, inst->rS);
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_storex(FILE* out, const PPCInst* inst, const char* write_func,
                        const char* cast_type, bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_xform_ea(out, inst->rA, inst->rB, update);
    fprintf(out, ";\n");
    fprintf(out, "        %s(ctx, ea, (%s)ctx->gpr[%u]);\n",
            write_func, cast_type, inst->rS);
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

/* SnC port: the int -> float idiom. `stw rH, d(r1); stw rL, d+4(r1); lfd f, d(r1)` (with a few instructions
   between) builds a double from two words on the stack; on x86 the 8-byte load of two in-flight 4-byte stores
   cannot be forwarded and stalls. When the two stores are in the same block, nothing between them and the load
   writes r1, rH or rL or stores anything else, the load's value is (rH << 32) | rL: the emitter takes it from the
   registers (the stores still happen, RAM is the same). The stack is RAM, so the load had no other effect. Only
   these instructions may come between (their written GPR is checked): stw / stb / sth with base r1 to other
   bytes, li / lis / addi / addis, ori / oris / xori / xoris / andi. / andis., rlwinm, extsh / extsb,
   lwz / lhz / lha / lbz (no update), float arithmetic and float loads without update. */
static int gpr_written(const PPCInst* in) {   /* -1: none, -2: not allowed between, else the GPR written */
    switch (in->op) {
    case PPC_OP_ADDI: case PPC_OP_ADDIS: case PPC_OP_LWZ: case PPC_OP_LHZ: case PPC_OP_LHA: case PPC_OP_LBZ:
        return in->rD;
    case PPC_OP_ORI: case PPC_OP_ORIS: case PPC_OP_XORI: case PPC_OP_XORIS: case PPC_OP_ANDI: case PPC_OP_ANDIS:
    case PPC_OP_RLWINM: case PPC_OP_EXTSH: case PPC_OP_EXTSB:
        return in->rA;
    case PPC_OP_LFS: case PPC_OP_LFD: case PPC_OP_LFSX: case PPC_OP_LFDX:
    case PPC_OP_FADDS: case PPC_OP_FSUBS: case PPC_OP_FMULS: case PPC_OP_FDIVS: case PPC_OP_FADD: case PPC_OP_FSUB:
    case PPC_OP_FMUL: case PPC_OP_FDIV: case PPC_OP_FMR: case PPC_OP_FNEG: case PPC_OP_FABS: case PPC_OP_FRSP:
    case PPC_OP_FMADDS: case PPC_OP_FMSUBS: case PPC_OP_FMADD: case PPC_OP_FMSUB:
        return -1;
    default:
        return -2;
    }
}
static bool lfd_pair(const PPCInst* inst, u8* hreg, u8* lreg) {
    if (!g_ft_base || inst < g_ft_base || inst >= g_ft_base + g_ft_count || !g_ft_blk || inst->rA != 1)
        return false;
    {   static int on = -1;
        if (on < 0) { const char* e = getenv("DOLRECOMP_LFDPAIR"); on = !(e && e[0] == '0'); }
        if (!on) return false; }
    const u32 idx = (u32)(inst - g_ft_base);
    const s32 d = inst->simm;
    int hi = -1, lo = -1;                      /* registers stored at d and d + 4, once found */
    u32 written = 0;                           /* GPRs written between that store and the load */
    for (u32 k = 1; k <= 8 && k <= idx; k++) {
        const PPCInst* p = inst - k;
        if (g_ft_blk[idx - k + 1]) break;      /* a block starts between p and the load */
        bool st = p->op == PPC_OP_STW || p->op == PPC_OP_STB || p->op == PPC_OP_STH;
        if (st) {
            if (p->rA != 1) return false;
            s32 o = p->simm, n = p->op == PPC_OP_STW ? 4 : p->op == PPC_OP_STH ? 2 : 1;
            bool overlaps = o < d + 8 && o + n > d;
            if (overlaps) {
                if (p->op != PPC_OP_STW || (o != d && o != d + 4)) return false;
                int* slot = o == d ? &hi : &lo;
                if (*slot >= 0) continue;          /* an older store to the same word: overwritten later */
                if (written & (1u << p->rS)) return false;
                *slot = p->rS;
                if (hi >= 0 && lo >= 0) { *hreg = (u8)hi; *lreg = (u8)lo; return true; }
            }
            continue;
        }
        int w = gpr_written(p);
        if (w == -2) return false;
        if (w >= 0) {
            if (w == 1) return false;
            written |= 1u << w;
        }
    }
    return false;
}

/* The float -> int idiom: `fctiwz f, ...; stfd f, d(r1); lwz r, d+4(r1)` (or d: the high word). The 4-byte load
   right after the 8-byte store takes the word from the FPR's bits (the store still happens). Same conditions as
   lfd_pair: same block, nothing between writes r1 or that FPR or stores over the word. */
static int fpr_written(const PPCInst* in) {   /* -1: none, -2: not allowed between, else the FPR written */
    switch (in->op) {
    case PPC_OP_ADDI: case PPC_OP_ADDIS: case PPC_OP_LWZ: case PPC_OP_LHZ: case PPC_OP_LHA: case PPC_OP_LBZ:
    case PPC_OP_ORI: case PPC_OP_ORIS: case PPC_OP_XORI: case PPC_OP_XORIS: case PPC_OP_ANDI: case PPC_OP_ANDIS:
    case PPC_OP_RLWINM: case PPC_OP_EXTSH: case PPC_OP_EXTSB:
        return -1;
    case PPC_OP_LFS: case PPC_OP_LFD: case PPC_OP_LFSX: case PPC_OP_LFDX:
    case PPC_OP_FADDS: case PPC_OP_FSUBS: case PPC_OP_FMULS: case PPC_OP_FDIVS: case PPC_OP_FADD: case PPC_OP_FSUB:
    case PPC_OP_FMUL: case PPC_OP_FDIV: case PPC_OP_FMR: case PPC_OP_FNEG: case PPC_OP_FABS: case PPC_OP_FRSP:
    case PPC_OP_FMADDS: case PPC_OP_FMSUBS: case PPC_OP_FMADD: case PPC_OP_FMSUB: case PPC_OP_FCTIWZ:
    case PPC_OP_FCTIW:
        return in->rD;
    default:
        return -2;
    }
}
static bool lwz_from_stfd(const PPCInst* inst, u8* freg, bool* high) {
    if (!g_ft_base || inst < g_ft_base || inst >= g_ft_base + g_ft_count || !g_ft_blk || inst->rA != 1 ||
        inst->rD == 1)
        return false;
    {   static int on = -1;
        if (on < 0) { const char* e = getenv("DOLRECOMP_LFDPAIR"); on = !(e && e[0] == '0'); }
        if (!on) return false; }
    const u32 idx = (u32)(inst - g_ft_base);
    const s32 d = inst->simm;
    u32 fwritten = 0;
    for (u32 k = 1; k <= 8 && k <= idx; k++) {
        const PPCInst* p = inst - k;
        if (g_ft_blk[idx - k + 1]) break;
        if (p->op == PPC_OP_STFD) {
            if (p->rA != 1) return false;
            s32 o = p->simm;
            if (o < d + 4 && o + 8 > d) {                 /* covers the word? */
                if (o != d && o != d - 4) return false;
                if (fwritten & (1u << p->rS)) return false;
                *freg = p->rS; *high = o == d;
                return true;
            }
            continue;
        }
        if (p->op == PPC_OP_STW || p->op == PPC_OP_STB || p->op == PPC_OP_STH || p->op == PPC_OP_STFS) {
            if (p->rA != 1) return false;
            s32 o = p->simm, n = p->op == PPC_OP_STB ? 1 : p->op == PPC_OP_STH ? 2 : 4;
            if (o < d + 4 && o + n > d) return false;     /* a later store over the word */
            continue;
        }
        int g = gpr_written(p);
        if (g == -2) return false;
        if (g == 1) return false;
        int f = fpr_written(p);
        if (f == -2) return false;
        if (f >= 0) fwritten |= 1u << f;
    }
    return false;
}

static void emit_fload(FILE* out, const PPCInst* inst, bool single,
                       bool update) {
    u8 hreg, lreg;
    if (!single && !update && lfd_pair(inst, &hreg, &lreg)) {
        fprintf(out, "    /* int -> float idiom: the two words just stored (SnC port, lfd_pair) */\n");
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_f64_from_bits(((u64)ctx->gpr[%u] << 32) | ctx->gpr[%u]);\n",
                inst->rD, hreg, lreg);
        return;
    }
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_dform_ea(out, inst->rA, inst->simm, update);
    fprintf(out, ";\n");
    if (single) {
        fprintf(out, "        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));\n");
        fprintf(out, "        ctx->fpr[%u] = value;\n", inst->rD);
        fprintf(out, "        ctx->ps1[%u] = value;\n", inst->rD);
    } else {
        fprintf(out, "        ctx->fpr[%u] = dolrecomp_f64_from_bits(mem_read64(ctx, ea));\n",
                inst->rD);
    }
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_floadx(FILE* out, const PPCInst* inst, bool single,
                        bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_xform_ea(out, inst->rA, inst->rB, update);
    fprintf(out, ";\n");
    if (single) {
        fprintf(out, "        f64 value = dolrecomp_f32_from_bits(mem_read32(ctx, ea));\n");
        fprintf(out, "        ctx->fpr[%u] = value;\n", inst->rD);
        fprintf(out, "        ctx->ps1[%u] = value;\n", inst->rD);
    } else {
        fprintf(out, "        ctx->fpr[%u] = dolrecomp_f64_from_bits(mem_read64(ctx, ea));\n",
                inst->rD);
    }
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_fstore(FILE* out, const PPCInst* inst, bool single,
                        bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_dform_ea(out, inst->rA, inst->simm, update);
    fprintf(out, ";\n");
    if (single) {
        fprintf(out, "        mem_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[%u]));\n",
                inst->rS);
    } else {
        fprintf(out, "        mem_write64(ctx, ea, dolrecomp_f64_to_bits(ctx->fpr[%u]));\n",
                inst->rS);
    }
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_fstorex(FILE* out, const PPCInst* inst, bool single,
                         bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_xform_ea(out, inst->rA, inst->rB, update);
    fprintf(out, ";\n");
    if (single) {
        fprintf(out, "        mem_write32(ctx, ea, dolrecomp_f32_to_bits(ctx->fpr[%u]));\n",
                inst->rS);
    } else {
        fprintf(out, "        mem_write64(ctx, ea, dolrecomp_f64_to_bits(ctx->fpr[%u]));\n",
                inst->rS);
    }
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_psq_load(FILE* out, const PPCInst* inst, bool indexed,
                          bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    if (indexed) {
        emit_xform_ea(out, inst->rA, inst->rB, update);
    } else {
        emit_dform_ea(out, inst->rA, inst->simm, update);
    }
    fprintf(out, ";\n");
    fprintf(out, "        ppc_psq_load_inline(ctx, %uu, ea, %s, %uu, %s, 0x%08Xu);\n",
            inst->rD, inst->w ? "true" : "false", inst->i,
            indexed ? "true" : "false", inst->address);
    fprintf(out, "        if (ctx->exception) return;\n");
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_psq_store(FILE* out, const PPCInst* inst, bool indexed,
                           bool update) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    if (indexed) {
        emit_xform_ea(out, inst->rA, inst->rB, update);
    } else {
        emit_dform_ea(out, inst->rA, inst->simm, update);
    }
    fprintf(out, ";\n");
    fprintf(out, "        ppc_psq_store_inline(ctx, %uu, ea, %s, %uu, %s, 0x%08Xu);\n",
            inst->rS, inst->w ? "true" : "false", inst->i,
            indexed ? "true" : "false", inst->address);
    fprintf(out, "        if (ctx->exception) return;\n");
    if (update) {
        fprintf(out, "        ctx->gpr[%u] = ea;\n", inst->rA);
    }
    fprintf(out, "    }\n");
}

static void emit_dcbz(FILE* out, const PPCInst* inst) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 ea = ");
    emit_xform_ea(out, inst->rA, inst->rB, false);
    fprintf(out, ";\n");
    fprintf(out, "        ea &= ~31u;\n");
    fprintf(out, "        for (u32 i = 0; i < 32; i += 4) mem_write32(ctx, ea + i, 0);\n");
    fprintf(out, "    }\n");
}

static void emit_branch_condition(FILE* out, u8 bo, u8 bi) {
    bool ctr_ignored = (bo & 0x04) != 0;
    bool cond_ignored = (bo & 0x10) != 0;

    if (!ctr_ignored) {
        fprintf(out, "        ctx->ctr--;\n");
        fprintf(out, "        bool ctr_ok = (((ctx->ctr != 0) ? 1u : 0u) ^ %uu) != 0;\n",
                (bo >> 1) & 1u);
    } else {
        fprintf(out, "        bool ctr_ok = true;\n");
    }

    if (!cond_ignored) {
        u32 mask = 0x80000000u >> bi;
        fprintf(out, "        bool cr_ok = (((ctx->cr & 0x%08Xu) != 0) == %s);\n",
                mask, ((bo >> 3) & 1u) ? "true" : "false");
    } else {
        fprintf(out, "        bool cr_ok = true;\n");
    }
}

static bool branch_target_is_local(u32 func_start, u32 func_end, u32 target) {
    return target >= func_start && target < func_end && ((target - func_start) & 3u) == 0;
}

// Chunk entry addresses, sorted. Written once before the worker pool starts and
// read-only thereafter, so no locking. NULL means "no table": every cross-chunk
// branch takes the safe return-to-chassis path.
static const u32* g_chunk_starts = NULL;
static u32 g_chunk_count = 0;

/* SnC port: addresses where the dispatcher may enter recompiled code (sorted). When set, a chunk's switch only
   gets cases for these, its first instruction and its return targets instead of every instruction: fewer
   control-flow merges, so the C compiler can keep guest state in host registers across instructions. */
static const u32* g_entries = NULL;
static u32 g_entry_count = 0;
static _Thread_local u32 g_cur_func_end;      /* end of the chunk being emitted (chunks are emitted in parallel) */
static _Thread_local bool g_fp_checked;       /* MSR[FP] already checked in the current straight-line block */

/* SnC port, F1 float typing: which FPR halves hold a value that is exactly a single (an f32 widened to f64), per
   instruction, known at recompile time. Block-local: every label (block start, return point, entry), hook and
   patched instruction forgets everything; calls end blocks. Producers: single loads (lfs, psq_l), single-precision
   arithmetic (results are rounded to single, both halves), paired-single arithmetic; moves / merges / sign ops
   carry the fact over. Uses (DOLRECOMP_FTYPE=0 turns them off): a multiplier known single needs no force-25-bit
   rounding (a single has its low 29 mantissa bits clear, so the rounding is the identity for every value,
   infinities and NaNs included) -> the *_t helper variants (CPU header; they default to the plain ones). */
static int g_ft_on = -1;
static bool ft_enabled(void) {
    if (g_ft_on < 0) { const char* e = getenv("DOLRECOMP_FTYPE"); g_ft_on = !(e && e[0] == '0'); }
    return g_ft_on != 0;
}
static bool ft_single0(const PPCInst* inst, u8 r) {
    if (!g_ft_base || inst < g_ft_base || inst >= g_ft_base + g_ft_count || !ft_enabled()) return false;
    return (g_ft_s0[inst - g_ft_base] >> r) & 1u;
}
static bool ft_single1(const PPCInst* inst, u8 r) {
    if (!g_ft_base || inst < g_ft_base || inst >= g_ft_base + g_ft_count || !ft_enabled()) return false;
    return (g_ft_s1[inst - g_ft_base] >> r) & 1u;
}
/* the facts after one instruction */
static void ft_transfer(const PPCInst* in, u32* s0, u32* s1) {
    const u32 d = 1u << (in->rD & 31u);
    const u32 a0 = (*s0 >> in->rA) & 1u, a1 = (*s1 >> in->rA) & 1u;
    const u32 b0 = (*s0 >> in->rB) & 1u, b1 = (*s1 >> in->rB) & 1u;
    const u32 c0 = (*s0 >> in->rC) & 1u, c1 = (*s1 >> in->rC) & 1u;
#define FT_SET(v0, v1) do { *s0 = (*s0 & ~d) | ((v0) ? d : 0u); *s1 = (*s1 & ~d) | ((v1) ? d : 0u); } while (0)
    switch (in->op) {
    /* single results in both halves */
    case PPC_OP_LFS: case PPC_OP_LFSU: case PPC_OP_LFSX: case PPC_OP_LFSUX:
    case PPC_OP_PSQ_L: case PPC_OP_PSQ_LU: case PPC_OP_PSQ_LX: case PPC_OP_PSQ_LUX:
    case PPC_OP_FADDS: case PPC_OP_FSUBS: case PPC_OP_FMULS: case PPC_OP_FDIVS:
    case PPC_OP_FMADDS: case PPC_OP_FMSUBS: case PPC_OP_FNMADDS: case PPC_OP_FNMSUBS: case PPC_OP_FRSP:
    case PPC_OP_PS_ADD: case PPC_OP_PS_SUB: case PPC_OP_PS_MUL: case PPC_OP_PS_DIV:
    case PPC_OP_PS_MADD: case PPC_OP_PS_MSUB: case PPC_OP_PS_NMADD: case PPC_OP_PS_NMSUB:
    case PPC_OP_PS_MULS0: case PPC_OP_PS_MULS1: case PPC_OP_PS_MADDS0: case PPC_OP_PS_MADDS1:
    case PPC_OP_PS_SUM0: case PPC_OP_PS_SUM1: case PPC_OP_PS_NEG: case PPC_OP_PS_ABS: case PPC_OP_PS_NABS:
        FT_SET(1, 1); break;
    /* copies */
    case PPC_OP_PS_MR: FT_SET(b0, b1); break;
    case PPC_OP_PS_MERGE00: FT_SET(a0, b0); break;
    case PPC_OP_PS_MERGE01: FT_SET(a0, b1); break;
    case PPC_OP_PS_MERGE10: FT_SET(a1, b0); break;
    case PPC_OP_PS_MERGE11: FT_SET(a1, b1); break;
    case PPC_OP_PS_SEL: FT_SET(c0 & b0, c1 & b1); break;
    /* ps0 only; ps1 kept */
    case PPC_OP_FMR: case PPC_OP_FNEG: case PPC_OP_FABS: case PPC_OP_FNABS:
        *s0 = (*s0 & ~d) | (b0 ? d : 0u); break;
    case PPC_OP_FSEL: *s0 = (*s0 & ~d) | ((c0 & b0) ? d : 0u); break;
    case PPC_OP_LFD: case PPC_OP_LFDU: case PPC_OP_LFDX: case PPC_OP_LFDUX:
    case PPC_OP_FADD: case PPC_OP_FSUB: case PPC_OP_FMUL: case PPC_OP_FDIV:
    case PPC_OP_FMADD: case PPC_OP_FMSUB: case PPC_OP_FNMADD: case PPC_OP_FNMSUB:
    case PPC_OP_FCTIW: case PPC_OP_FCTIWZ: case PPC_OP_FRSQRTE: case PPC_OP_MFFS:
        *s0 &= ~d; break;
    /* not known: both halves */
    case PPC_OP_FRES: case PPC_OP_PS_RES: case PPC_OP_PS_RSQRTE:
        FT_SET(0, 0); break;
    /* stores, compares, FPSCR moves: no FPR changes */
    case PPC_OP_STFS: case PPC_OP_STFSU: case PPC_OP_STFSX: case PPC_OP_STFSUX: case PPC_OP_STFD:
    case PPC_OP_STFDU: case PPC_OP_STFDX: case PPC_OP_STFDUX: case PPC_OP_STFIWX:
    case PPC_OP_PSQ_ST: case PPC_OP_PSQ_STU: case PPC_OP_PSQ_STX: case PPC_OP_PSQ_STUX:
    case PPC_OP_FCMPU: case PPC_OP_FCMPO: case PPC_OP_PS_CMPU0: case PPC_OP_PS_CMPO0: case PPC_OP_PS_CMPU1:
    case PPC_OP_PS_CMPO1: case PPC_OP_MTFSB0: case PPC_OP_MTFSB1: case PPC_OP_MCRFS: case PPC_OP_MTFSF:
    case PPC_OP_MTFSFI:
        break;
    /* anything that can run other code or an unknown instruction: forget everything */
    case PPC_OP_UNKNOWN: case PPC_OP_SC: case PPC_OP_RFI: case PPC_OP_TW: case PPC_OP_TWI: case PPC_OP_MTMSR:
    case PPC_OP_B: case PPC_OP_BC: case PPC_OP_BCLR: case PPC_OP_BCCTR: case PPC_OP_COUNT:
        *s0 = *s1 = 0; break;
    default:                                   /* integer, branch-free system and cache instructions */
        break;
    }
#undef FT_SET
}
/* SnC port: DOLRECOMP_HOOKS -- before the instruction at each of these addresses the generated code calls
   snc_hook(ctx, address) in the runtime (idle-loop skipping and similar). Sorted. */
static const u32* g_hooks = NULL;
static u32 g_hook_count = 0;
void emit_set_hook_table(const u32* hooks, u32 count) { g_hooks = count ? hooks : NULL; g_hook_count = count; }
static bool is_hook(u32 addr) {
    for (u32 lo = 0, hi = g_hook_count; lo < hi;) {
        u32 mid = lo + (hi - lo) / 2u;
        if (g_hooks[mid] == addr) return true;
        if (g_hooks[mid] < addr) lo = mid + 1u; else hi = mid;
    }
    return false;
}
/* SnC port: DOLRECOMP_PATCHES -- per instruction, checked against the original word: 'imm' makes the instruction's
   immediate / displacement a C expression evaluated at run time (runtime registries: counts and table addresses),
   'pre' / 'post' emit a C statement before / after it. Blocks and cycle charges stay exactly as they were, so with
   the stock registry values the generated code computes the same results. Sorted by address. */
static const EmitPatch* g_patches = NULL;
static u32 g_patch_count = 0;
void emit_set_patch_table(const EmitPatch* patches, u32 count) { g_patches = count ? patches : NULL; g_patch_count = count; }
static bool has_patch(u32 addr) {
    u32 lo = 0, hi = g_patch_count;
    while (lo < hi) { u32 mid = lo + (hi - lo) / 2u; if (g_patches[mid].addr < addr) lo = mid + 1u; else hi = mid; }
    return lo < g_patch_count && g_patches[lo].addr == addr;
}
/* g_imm_expr / g_imm_used (above emit_dform_ea): the immediate replacement for the instruction being emitted */
static const char* simm_text(const PPCInst* inst, char* buf, size_t n) {
    if (g_imm_expr) { g_imm_used = true; snprintf(buf, n, "(s32)(%s)", g_imm_expr); }
    else snprintf(buf, n, "%d", (int)inst->simm);
    return buf;
}
static const char* uimm_text(const PPCInst* inst, char* buf, size_t n) {
    if (g_imm_expr) { g_imm_used = true; snprintf(buf, n, "(u32)(%s)", g_imm_expr); }
    else snprintf(buf, n, "0x%04Xu", inst->uimm);
    return buf;
}

static void emit_hook(FILE* out, u32 addr) {
    if (g_hooks && is_hook(addr))
        fprintf(out, "    if (SNC_CALL_HOOK(0x%08Xu)) return;   /* hook handled it: pc set by the runtime */\n", addr);
}

/* SnC port, in a chunk function: a hook that ran a piece of guest code natively and wants execution to go on at
   pc right away (as the guest code would have, without a dispatcher round trip) sets g_snc_hook_goto; when pc is
   an entry of this chunk the code jumps there. Otherwise (pc elsewhere, or the native code stopped where the
   generated code would have returned, e.g. its cycle budget ran out) it returns as before. */
static void emit_hook_in_chunk(FILE* out, u32 addr, u32 func_addr, u32 count) {
    if (!(g_hooks && is_hook(addr)))
        return;
    if (!g_entries) {
        emit_hook(out, addr);
        return;
    }
    fprintf(out, "    if (SNC_CALL_HOOK(0x%08Xu)) {   /* hook handled it: pc set by the runtime */\n", addr);
    fprintf(out, "        if (g_snc_hook_goto) {\n");
    fprintf(out, "            u32 o_ = ctx->pc - 0x%08Xu;\n", func_addr);
    fprintf(out, "            g_snc_hook_goto = 0;\n");
    fprintf(out, "            if (o_ < %uu && !(o_ & 3u) && snc_entry_idx[o_ >> 2])\n", count * 4u);
    fprintf(out, "                goto *snc_entry_lbl[snc_entry_idx[o_ >> 2]];\n");
    fprintf(out, "        }\n");
    fprintf(out, "        return;\n    }\n");
}

static bool entry_leader(u32 addr);
void emit_set_entry_table(const u32* entries, u32 count) {
    g_entries = count ? entries : NULL;
    g_entry_count = count;
    /* SnC port: with one C function per guest function (DOLRECOMP_FUNCTIONS), every entry starts a block, so the
       blocks -- where cycles are charged -- are the same as with 16 KB chunks (exact comparisons between the two) */
    g_c_cfg_extra_leader = count && getenv("DOLRECOMP_FUNCTIONS") ? entry_leader : NULL;
}

static bool is_entry(u32 addr) {
    u32 lo = 0, hi = g_entry_count;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2u;
        if (g_entries[mid] < addr) lo = mid + 1u;
        else hi = mid;
    }
    return lo < g_entry_count && g_entries[lo] == addr;
}

void emit_set_entry_table(const u32* entries, u32 count);
static bool entry_leader(u32 addr) { return g_entries && is_entry(addr); }

void emit_set_chunk_table(const u32* starts, u32 count) {
    g_chunk_starts = count ? starts : NULL;
    g_chunk_count = count ? count : 0;
}

// The chunk whose func_<start>() covers `addr`, or 0 if none does. Chunks tile
// the text sections but the first one does not start on the common stride, so
// this binary-searches rather than dividing.
static u32 chunk_start_for(u32 addr) {
    if (!g_chunk_starts || !g_chunk_count)
        return 0;
    u32 lo = 0, hi = g_chunk_count;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2u;
        if (g_chunk_starts[mid] <= addr)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return lo ? g_chunk_starts[lo - 1u] : 0;
}


// A cross-chunk `bl` whose target chunk is known: call it directly instead of
// returning to the chassis. The chassis round trip costs two rel-section scans,
// two IsHostCallAddress hash lookups, a ModManager dispatch and a downcount
// flush, none of which a same-module call needs.
//
// Resume inline only if the callee came back to the instruction after the call.
// Any other pc means it stopped early -- budget exhausted, an exception, a
// tail-call elsewhere -- and only the chassis knows what to do next.
//
// The prototype is declared at block scope so this needs no header plumbing;
// the definition lives in another translation unit and the linker resolves it.
static bool emit_cross_chunk_call(FILE* out, const PPCInst* inst,
                                  u32 func_start, u32 func_end) {
    u32 continuation = inst->address + 4u;
    u32 target_chunk = chunk_start_for(inst->branch_target);
    if (!target_chunk)
        return false;
    // Without a local continuation label there is nothing to resume into, so
    // the call would buy nothing over the plain return.
    if (!branch_target_is_local(func_start, func_end, continuation))
        return false;

    fprintf(out, "            ctx->pc = 0x%08Xu;\n", inst->branch_target);
    fprintf(out, "            if (dolrecomp_call_enter()) {\n");
    fprintf(out, "                DOLRECOMP_CHUNK_CC void func_%08X(CPUState* ctx);\n", target_chunk);
    fprintf(out, "                SNC_CALL_CHUNK(func_%08X);\n", target_chunk);
    fprintf(out, "                dolrecomp_call_leave();\n");
    /* SnC port: the budget is checked where a return lands, as the return dispatch does for returns inside
       the chunk, so where events are taken does not depend on chunk boundaries */
    fprintf(out, "                if (ctx->pc == 0x%08Xu) { if (ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET) return; goto label_%08X; }\n",
            continuation, continuation);
    fprintf(out, "            }\n");
    fprintf(out, "            return;\n");
    return true;
}

/* SnC port: a transfer that leaves this chunk without returning (a tail branch, falling through into the next
   chunk) runs the target chunk directly, in tail position, while the cycle budget lasts. The host chain of direct
   calls is kept: when the target returns (blr), pc is the continuation our caller checks for. Without this, every
   such transfer unwound all pending callers through the dispatcher, one dispatch per return. */
static void emit_tail_transfer(FILE* out, u32 target, const char* indent, u32 from) {
    u32 chunk = g_entries ? chunk_start_for(target) : 0;
    fprintf(out, "%sctx->pc = 0x%08Xu;\n", indent, target);
    if (chunk) {
        /* SnC port: only backward transfers (loops) check the budget, forward ones never do, whatever the
           chunk boundaries */
        if (target <= from)
            fprintf(out, "%sif (ctx->downcount > -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET && dolrecomp_call_enter()) {\n",
                    indent);
        else
            fprintf(out, "%sif (dolrecomp_call_enter()) {\n", indent);
        fprintf(out, "%s    DOLRECOMP_CHUNK_CC void func_%08X(CPUState* ctx);\n", indent, chunk);
        fprintf(out, "%s    SNC_CALL_CHUNK(func_%08X);\n", indent, chunk);
        fprintf(out, "%s    dolrecomp_call_leave();\n", indent);
        fprintf(out, "%s}\n", indent);
    }
    fprintf(out, "%sreturn;\n", indent);
}

static void emit_direct_branch(FILE* out, const PPCInst* inst,
                               bool local_target, bool direct_backedge,
                               u32 func_start, u32 func_end) {
    bool local_backward = local_target && inst->branch_target <= inst->address;

    if (inst->lk) {
        fprintf(out, "            ctx->lr = 0x%08Xu;\n", inst->address + 4);
        if (local_target) {
            /* SnC port: calls never check the budget (a cross-chunk call does not either) */
            fprintf(out, "            goto label_%08X;\n", inst->branch_target);
        } else if (!emit_cross_chunk_call(out, inst, func_start, func_end)) {
            fprintf(out, "            ctx->pc = 0x%08Xu;\n", inst->branch_target);
            fprintf(out, "            return;\n");
        }
        return;
    }
    if (local_backward) {
        if (direct_backedge) {
            fprintf(out, "            if (ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET) {\n");
            fprintf(out, "                ctx->pc = 0x%08Xu;\n", inst->branch_target);
            fprintf(out, "                return;\n");
            fprintf(out, "            }\n");
            fprintf(out, "            goto label_%08X;\n", inst->branch_target);
        } else {
            fprintf(out, "            ctx->pc = 0x%08Xu;\n", inst->branch_target);
            fprintf(out, "            return;\n");
        }
    } else if (local_target) {
        fprintf(out, "            goto label_%08X;\n", inst->branch_target);
    } else {
        emit_tail_transfer(out, inst->branch_target, "            ", inst->address);
    }
}

static void emit_dynamic_branch(FILE* out, const PPCInst* inst,
                                const char* target_expr,
                                bool route_local_returns,
                                u32 function_address) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 target = %s;\n", target_expr);
    emit_branch_condition(out, inst->bo, inst->bi);
    fprintf(out, "        if (ctr_ok && cr_ok) {\n");
    if (inst->lk) {
        fprintf(out, "            ctx->lr = 0x%08Xu;\n", inst->address + 4);
    }
    fprintf(out, "            ctx->pc = target;\n");
    /* SnC port (with an entry table): an indirect call (blrl / bctrl) whose return point is in this chunk calls
       the target's chunk directly through the runtime (snc_dyncall) and resumes in place when the callee returns
       to it, instead of a dispatcher round trip for the call and another for the return. */
    if (inst->lk && g_entries && inst->address + 4u >= function_address &&
        inst->address + 4u < g_cur_func_end) {
        u32 cont = inst->address + 4u;
        fprintf(out, "            if (dolrecomp_call_enter()) {\n");
        fprintf(out, "                void snc_dyncall(CPUState* ctx);\n");
        fprintf(out, "                SNC_CALL_CHUNK(snc_dyncall);\n");
        fprintf(out, "                dolrecomp_call_leave();\n");
        fprintf(out, "                if (ctx->pc == 0x%08Xu) { if (ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET) return; goto label_%08X; }\n", cont, cont);
        fprintf(out, "            }\n");
    }
    /* SnC port: an indirect jump (bctr: jump tables, tail calls through pointers) runs its target in tail
       position like emit_tail_transfer; returns (blr) still go back to the caller. */
    if (!inst->lk && g_entries && strstr(target_expr, "ctr")) {
        /* the budget check first (an indirect jump always checks), then a target inside this C function (jump
           tables, loops through one) is reached through the entry table in place, not with a nested call that
           would grow the host stack every time round such a loop */
        fprintf(out, "            if (ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET) return;\n");
        fprintf(out, "            {\n");
        fprintf(out, "                u32 o_ = target - 0x%08Xu;\n", function_address);
        fprintf(out, "                if (o_ < %uu && !(o_ & 3u) && snc_entry_idx[o_ >> 2]) goto *snc_entry_lbl[snc_entry_idx[o_ >> 2]];\n",
                g_cur_func_end - function_address);
        fprintf(out, "            }\n");
        fprintf(out, "            if (dolrecomp_call_enter()) {\n");
        fprintf(out, "                void snc_dyncall(CPUState* ctx);\n");
        fprintf(out, "                SNC_CALL_CHUNK(snc_dyncall);\n");
        fprintf(out, "                dolrecomp_call_leave();\n");
        fprintf(out, "            }\n");
        fprintf(out, "            return;\n");
        fprintf(out, "        }\n");
        fprintf(out, "    }\n");
        return;
    }
    if (route_local_returns)
        fprintf(out, "            goto return_dispatch_%08X;\n", function_address);
    else
        fprintf(out, "            return;\n");
    fprintf(out, "        }\n");
    fprintf(out, "    }\n");
}

static void emit_cr_logical(FILE* out, const PPCInst* inst, const char* expr) {
    fprintf(out, "    {\n");
    fprintf(out, "        u32 a = (ctx->cr >> (31u - %uu)) & 1u;\n", inst->rA);
    fprintf(out, "        u32 b = (ctx->cr >> (31u - %uu)) & 1u;\n", inst->rB);
    fprintf(out, "        u32 mask = 0x80000000u >> %u;\n", inst->rD);
    fprintf(out, "        u32 value = (%s) & 1u;\n", expr);
    fprintf(out, "        ctx->cr = (ctx->cr & ~mask) | (value ? mask : 0u);\n");
    fprintf(out, "    }\n");
}

static void emit_record_if_needed(FILE* out, const PPCInst* inst, u8 reg) {
    if (inst->rc) {
        emit_set_cr0_from_gpr(out, reg);
    }
}

static const char* emit_cpu_macro(DolRecompCPU cpu) {
    switch (cpu) {
    case DOLRECOMP_CPU_BROADWAY:
        return "BROADWAY";
    case DOLRECOMP_CPU_ESPRESSO:
        return "ESPRESSO";
    case DOLRECOMP_CPU_GEKKO:
    default:
        return "GEKKO";
    }
}

static const char* emit_cpu_label(DolRecompCPU cpu) {
    switch (cpu) {
    case DOLRECOMP_CPU_BROADWAY:
        return "broadway";
    case DOLRECOMP_CPU_ESPRESSO:
        return "espresso";
    case DOLRECOMP_CPU_GEKKO:
    default:
        return "gekko";
    }
}

void emit_header_for_cpu(FILE* out, DolRecompCPU cpu) {
    fprintf(out,
        "// DolRecomp output\n"
        "// cpu: %s\n"
        "\n"
        "#ifndef RECOMP_GENERATED_H\n"
        "#define RECOMP_GENERATED_H\n"
        "\n"
        "#define DOLRECOMP_CPU_%s 1\n"
        "#define DOLRECOMP_CPU_NAME \"%s\"\n"
        "\n"
        "#include <string.h>\n"
        "#include <math.h>\n"
        "#ifndef DOLRECOMP_CPU_HEADER\n"
        "#define DOLRECOMP_CPU_HEADER \"cpu/cpu.h\"\n"
        "#endif\n"
        "#include DOLRECOMP_CPU_HEADER\n"
        "\n"
        "#ifndef DOLRECOMP_C_LOOP_CYCLE_BUDGET\n"
        "#define DOLRECOMP_C_LOOP_CYCLE_BUDGET 256\n"
        "#endif\n"
        "/* SnC port: calling convention of the chunk functions (the build passes preserve_none: a chunk call\n"
        "   saves no host registers; every guest register lives in ctx anyway) */\n"
        "#ifndef DOLRECOMP_CHUNK_CC\n"
        "#define DOLRECOMP_CHUNK_CC\n"
        "#endif\n"
        "/* SnC port: after mtmsr (the CPU header can end the block when interrupts become enabled) */\n"
        "#ifndef SNC_MTMSR_HOOK\n"
        "#define SNC_MTMSR_HOOK(c) ((void)0)\n"
        "#endif\n"
        "\n"
        "/* Cross-chunk calls turn guest recursion into host recursion, and a\n"
        "   chunk frame is not small. Without a ceiling a deep guest call chain\n"
        "   overflows the host stack, which is a crash rather than a slow\n"
        "   emulator. Past the limit the call site falls back to returning to\n"
        "   the chassis, which is always correct -- ctx->pc already names the\n"
        "   target, so the chassis simply dispatches it as it did before.\n"
        "   The counter is plain static, not atomic: the chassis runs the module\n"
        "   on one CPU thread. */\n"
        "#ifndef DOLRECOMP_C_MAX_CALL_DEPTH\n"
        "#define DOLRECOMP_C_MAX_CALL_DEPTH 24\n"
        "#endif\n"
        "extern unsigned dolrecomp_call_depth;\n"
        "extern unsigned dolrecomp_call_fallbacks;   /* SnC port: how often the limit was hit */\n"
        "#ifdef DOLRECOMP_C_STACK_FLOOR\n"
        "/* SnC port: the limit is the host stack itself - a call falls back when the stack pointer is below\n"
        "   dolrecomp_stack_floor (set by the runtime from the thread's stack limits; 0 = no limit). One compare\n"
        "   instead of a global counter incremented and decremented around every chunk call. */\n"
        "extern char* dolrecomp_stack_floor;\n"
        "static inline int dolrecomp_call_enter(void) {\n"
        "    char* sp_;\n"
        "    __asm__(\"movq %%%%rsp, %%0\" : \"=r\"(sp_));\n"   /* the text goes through printf */
        "    if (__builtin_expect(sp_ < dolrecomp_stack_floor, 0)) {\n"
        "        dolrecomp_call_fallbacks++;\n"
        "        return 0;\n"
        "    }\n"
        "    return 1;\n"
        "}\n"
        "static inline void dolrecomp_call_leave(void) {}\n"
        "#else\n"
        "static inline int dolrecomp_call_enter(void) {\n"
        "    if (dolrecomp_call_depth >= (unsigned)DOLRECOMP_C_MAX_CALL_DEPTH) {\n"
        "        dolrecomp_call_fallbacks++;\n"
        "        return 0;\n"
        "    }\n"
        "    dolrecomp_call_depth++;\n"
        "    return 1;\n"
        "}\n"
        "static inline void dolrecomp_call_leave(void) {\n"
        "    if (dolrecomp_call_depth)\n"
        "        dolrecomp_call_depth--;\n"
        "}\n"
        "#endif\n"
        "\n"
        "static inline u32 dolrecomp_rotl32(u32 value, u32 sh) {\n"
        "    sh &= 31u;\n"
        "    return sh ? ((value << sh) | (value >> (32u - sh))) : value;\n"
        "}\n"
        "\n"
        // Preserve the PPC bit-level single conversion, including denormals.
        // SnC port: the full conversions are out of line; small always-inline wrappers below take the common
        // cases (normal numbers / zero), bit-identical to the full code there.
        "static __attribute__((noinline, unused)) f64 dolrecomp_f32_from_bits_full(u32 bits) {\n"
        "    u64 x = bits;\n"
        "    u64 exp = (x >> 23) & 0xFFu;\n"
        "    u64 frac = x & 0x007FFFFFu;\n"
        "    u64 result;\n"
        "    if (exp > 0 && exp < 255) {\n"
        "        u64 y = !(exp >> 7);\n"
        "        u64 z = (y << 61) | (y << 60) | (y << 59);\n"
        "        result = ((x & 0xC0000000u) << 32) | z |\n"
        "                 ((x & 0x3FFFFFFFu) << 29);\n"
        "    } else if (exp == 0 && frac != 0) {\n"
        "        exp = 1023 - 126;\n"
        "        do {\n"
        "            frac <<= 1;\n"
        "            exp -= 1;\n"
        "        } while ((frac & 0x00800000u) == 0);\n"
        "        result = ((x & 0x80000000u) << 32) | (exp << 52) |\n"
        "                 ((frac & 0x007FFFFFu) << 29);\n"
        "    } else {\n"
        "        u64 y = exp >> 7;\n"
        "        u64 z = (y << 61) | (y << 60) | (y << 59);\n"
        "        result = ((x & 0xC0000000u) << 32) | z |\n"
        "                 ((x & 0x3FFFFFFFu) << 29);\n"
        "    }\n"
        "    f64 value;\n"
        "    memcpy(&value, &result, sizeof(value));\n"
        "    return value;\n"
        "}\n"
        "\n"
        "static __attribute__((noinline, unused)) u32 dolrecomp_f32_to_bits_full(f64 value) {\n"
        "    u64 bits;\n"
        "    memcpy(&bits, &value, sizeof(bits));\n"
        "    u32 exp = (u32)((bits >> 52) & 0x7FFu);\n"
        "    if (exp > 896 || (bits & 0x7FFFFFFFFFFFFFFFull) == 0) {\n"
        "        return (u32)(((bits >> 32) & 0xC0000000u) |\n"
        "                     ((bits >> 29) & 0x3FFFFFFFu));\n"
        "    }\n"
        "    if (exp >= 874) {\n"
        "        u32 result =\n"
        "            (u32)(0x80000000u | ((bits & 0x000FFFFFFFFFFFFFull) >> 21));\n"
        "        result >>= 905 - exp;\n"
        "        result |= (u32)((bits >> 32) & 0x80000000u);\n"
        "        return result;\n"
        "    }\n"
        "    return (u32)(((bits >> 32) & 0xC0000000u) |\n"
        "                 ((bits >> 29) & 0x3FFFFFFFu));\n"
        "}\n"
        "\n"
        "/* SnC port: the CPU header may bring its own single load / store conversions (fast float mode) */\n"
        "#ifndef SNC_F32_CONV\n"
        "static inline __attribute__((always_inline, unused)) f64 dolrecomp_f32_from_bits(u32 bits) {\n"
        "    u32 m = bits & 0x7FFFFFFFu;   /* SnC port: normal (one unsigned compare) or zero: widening */\n"
        "    if (m - 0x00800000u < 0x7F000000u || m == 0u) {\n"
        "        f32 f;\n"
        "        memcpy(&f, &bits, sizeof(f));\n"
        "        return (f64)f;\n"
        "    }\n"
        "    return dolrecomp_f32_from_bits_full(bits);\n"
        "}\n"
        "\n"
        "static inline __attribute__((always_inline, unused)) u32 dolrecomp_f32_to_bits(f64 value) {\n"
        "    u64 bits;\n"
        "    memcpy(&bits, &value, sizeof(bits));\n"
        "    /* SnC port: exponent > 896 or zero as one unsigned compare ((bits << 1) - 1 wraps for zero) */\n"
        "    if ((bits << 1) - 1u >= (897ull << 53) - 1u)\n"
        "        return (u32)(((bits >> 32) & 0xC0000000u) | ((bits >> 29) & 0x3FFFFFFFu));\n"
        "    return dolrecomp_f32_to_bits_full(value);\n"
        "}\n"
        "#endif\n"
        "\n"
        "/* F1 float typing: helper variants for a multiplier known to be a single (CPU header may define them) */\n"
        "#ifndef ppc_fmuls_t\n#define ppc_fmuls_t ppc_fmuls\n#endif\n"
        "#ifndef ppc_fma_t\n#define ppc_fma_t ppc_fma\n#endif\n"
        "#ifndef ppc_ps_mul_op_t\n#define ppc_ps_mul_op_t ppc_ps_mul_op\n#endif\n"
        "#ifndef ppc_ps_madd_op_t\n#define ppc_ps_madd_op_t ppc_ps_madd_op\n#endif\n"
        "#ifndef ppc_ps_muls0_t\n#define ppc_ps_muls0_t ppc_ps_muls0\n#endif\n"
        "#ifndef ppc_ps_muls1_t\n#define ppc_ps_muls1_t ppc_ps_muls1\n#endif\n"
        "#ifndef ppc_ps_madds0_t\n#define ppc_ps_madds0_t ppc_ps_madds0\n#endif\n"
        "#ifndef ppc_ps_madds1_t\n#define ppc_ps_madds1_t ppc_ps_madds1\n#endif\n"
        "\n"
        "static inline f64 dolrecomp_f64_from_bits(u64 bits) {\n"
        "    f64 value;\n"
        "    memcpy(&value, &bits, sizeof(value));\n"
        "    return value;\n"
        "}\n"
        "\n"
        "static inline u64 dolrecomp_f64_to_bits(f64 value) {\n"
        "    u64 bits;\n"
        "    memcpy(&bits, &value, sizeof(bits));\n"
        "    return bits;\n"
        "}\n"
        "\n"
        "static inline f64 dolrecomp_ps_from_bits(u32 bits) {\n"
        "    return dolrecomp_f32_from_bits(bits);\n"
        "}\n"
        "\n"
        "static inline u32 dolrecomp_ps_to_bits(f64 value) {\n"
        "    return dolrecomp_f32_to_bits(value);\n"
        "}\n"
        "\n"
        ,
        emit_cpu_label(cpu),
        emit_cpu_macro(cpu),
        emit_cpu_label(cpu));
}

void emit_header(FILE* out) {
    emit_header_for_cpu(out, DOLRECOMP_CPU_GEKKO);
}

void emit_footer(FILE* out) {
    fprintf(out, "\n#endif /* RECOMP_GENERATED_H */\n\n// end\n");
}

static void emit_instruction_body(FILE* out, const PPCInst* inst, u32 func_start, u32 func_end,
                                  bool direct_backedge, bool route_local_returns);

static void emit_instruction_with_range(FILE* out, const PPCInst* inst,
                                        u32 func_start, u32 func_end,
                                        bool direct_backedge,
                                        bool route_local_returns) {
    u32 lo = 0, hi = g_patch_count;
    while (lo < hi) {                                        /* first patch at this address */
        u32 mid = lo + (hi - lo) / 2u;
        if (g_patches[mid].addr < inst->address) lo = mid + 1u; else hi = mid;
    }
    u32 first = lo, end = lo;
    while (end < g_patch_count && g_patches[end].addr == inst->address) end++;
    for (u32 k = first; k < end; k++) {
        const EmitPatch* p = &g_patches[k];
        if (p->word != inst->raw) {
            fprintf(stderr, "error: DOLRECOMP_PATCHES %08X: expected %08X, found %08X\n", p->addr, p->word, inst->raw);
            exit(1);
        }
        if (p->kind == 'p') fprintf(out, "    %s   /* patch (pre) */\n", p->text);
        if (p->kind == 'i') { g_imm_expr = p->text; g_imm_used = false; }
    }
    emit_instruction_body(out, inst, func_start, func_end, direct_backedge, route_local_returns);
    for (u32 k = first; k < end; k++) {
        const EmitPatch* p = &g_patches[k];
        if (p->kind == 'a') fprintf(out, "    %s   /* patch (post) */\n", p->text);
        if (p->kind == 'i' && !g_imm_used) {
            fprintf(stderr, "error: DOLRECOMP_PATCHES %08X: the instruction has no immediate this patch can replace\n",
                    p->addr);
            exit(1);
        }
    }
    g_imm_expr = NULL;
}

static void emit_instruction_body(FILE* out, const PPCInst* inst, u32 func_start, u32 func_end,
                                  bool direct_backedge, bool route_local_returns) {
    char disasm[64];
    ppc_disasm(disasm, sizeof(disasm), inst);
    fprintf(out, "    // %08X: %s\n", inst->address, disasm);

    if (inst->embedded_data) {
        fprintf(out, "    // embedded data\n\n");
        return;
    }

    /* SnC port: MSR[FP] is checked once per straight-line block (g_fp_checked, reset by the callers at every label
       that can be reached from elsewhere). Inside a block nothing clears it: mtmsr / rfi / sc end the block,
       interrupts are only taken by the dispatcher, and an exception makes the code return at once. */
    if (ppc_op_uses_fpu(inst->op) && !g_fp_checked) {
        fprintf(out, "    if (!ppc_fp_available_inline(ctx, 0x%08Xu)) return;\n", inst->address);
        g_fp_checked = true;
    }

    switch (inst->op) {
    case PPC_OP_MULLI:
        fprintf(out, "    ctx->gpr[%u] = (u32)((s64)(s32)ctx->gpr[%u] * (s64)(s32)%d);\n",
                inst->rD, inst->rA, (int)inst->simm);
        break;

    case PPC_OP_SUBFIC:
        fprintf(out, "    {\n");
        fprintf(out, "        u64 res = (u64)(u32)(s32)(%d) + (u64)(~ctx->gpr[%u]) + 1u;\n",
                (int)inst->simm, inst->rA);
        fprintf(out, "        ctx->gpr[%u] = (u32)res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(res >> 32) & 1u) << 29);\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADDI: {
        char im[160];
        simm_text(inst, im, sizeof im);
        if (inst->rA == 0) {
            fprintf(out, "    ctx->gpr[%u] = (u32)(s32)(%s);\n",
                    inst->rD, im);
        } else {
            fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] + (u32)(s32)(%s);\n",
                    inst->rD, inst->rA, im);
        }
        break;
    }

    case PPC_OP_ADDIC:
    case PPC_OP_ADDIC_DOT: {
        char im[160];
        simm_text(inst, im, sizeof im);
        fprintf(out, "    {\n");
        fprintf(out, "        u64 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u64 b = (u32)(s32)(%s);\n", im);
        fprintf(out, "        u64 res = a + b;\n");
        fprintf(out, "        ctx->gpr[%u] = (u32)res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(res >> 32) & 1u) << 29);\n");
        if (inst->op == PPC_OP_ADDIC_DOT) {
            emit_set_cr0_from_gpr(out, inst->rD);
        }
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_ADDIS: {
        char im[160];
        simm_text(inst, im, sizeof im);
        if (inst->rA == 0) {
            fprintf(out, "    ctx->gpr[%u] = ((u32)(s32)(%s) << 16);\n",
                    inst->rD, im);
        } else {
            fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] + ((u32)(s32)(%s) << 16);\n",
                    inst->rD, inst->rA, im);
        }
        break;
    }

    case PPC_OP_CMPI:
        {
            char rhs[160];
            simm_text(inst, rhs, sizeof rhs);
            char lhs[32];
            snprintf(lhs, sizeof(lhs), "ctx->gpr[%u]", inst->rA);
            emit_compare_s32(out, inst->crfD, lhs, rhs);
        }
        break;

    case PPC_OP_CMPLI:
        {
            char rhs[160];
            uimm_text(inst, rhs, sizeof rhs);
            char lhs[32];
            snprintf(lhs, sizeof(lhs), "ctx->gpr[%u]", inst->rA);
            emit_compare_u32(out, inst->crfD, lhs, rhs);
        }
        break;

    case PPC_OP_CMP:
        {
            char lhs[32], rhs[32];
            snprintf(lhs, sizeof(lhs), "ctx->gpr[%u]", inst->rA);
            snprintf(rhs, sizeof(rhs), "ctx->gpr[%u]", inst->rB);
            emit_compare_s32(out, inst->crfD, lhs, rhs);
        }
        break;

    case PPC_OP_CMPL:
        {
            char lhs[32], rhs[32];
            snprintf(lhs, sizeof(lhs), "ctx->gpr[%u]", inst->rA);
            snprintf(rhs, sizeof(rhs), "ctx->gpr[%u]", inst->rB);
            emit_compare_u32(out, inst->crfD, lhs, rhs);
        }
        break;

    case PPC_OP_ORI:
        if (inst->rS == 0 && inst->rA == 0 && inst->uimm == 0) {
            fprintf(out, "    // nop\n");
        } else {
            fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] | 0x%04Xu;\n",
                    inst->rA, inst->rS, inst->uimm);
        }
        break;

    case PPC_OP_ORIS:
        fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] | (0x%04Xu << 16);\n",
                inst->rA, inst->rS, inst->uimm);
        break;

    case PPC_OP_XORI:
        fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] ^ 0x%04Xu;\n",
                inst->rA, inst->rS, inst->uimm);
        break;

    case PPC_OP_XORIS:
        fprintf(out, "    ctx->gpr[%u] = ctx->gpr[%u] ^ (0x%04Xu << 16);\n",
                inst->rA, inst->rS, inst->uimm);
        break;

    case PPC_OP_ANDI:
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->gpr[%u] = ctx->gpr[%u] & 0x%04Xu;\n",
                inst->rA, inst->rS, inst->uimm);
        emit_set_cr0_from_gpr(out, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ANDIS:
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->gpr[%u] = ctx->gpr[%u] & (0x%04Xu << 16);\n",
                inst->rA, inst->rS, inst->uimm);
        emit_set_cr0_from_gpr(out, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADD:
    case PPC_OP_ADDO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u32 res = a + b;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADDC:
    case PPC_OP_ADDCO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u64 wide = (u64)a + (u64)b;\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADDE:
    case PPC_OP_ADDEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 carry = (ctx->xer >> 29) & 1u;\n");
        fprintf(out, "        u32 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u64 wide = (u64)a + (u64)b + carry;\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADDME:
    case PPC_OP_ADDMEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 input = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 carry = (ctx->xer >> 29) & 1u;\n");
        fprintf(out, "        u64 res = (u64)input + 0xFFFFFFFFull + carry;\n");
        fprintf(out, "        ctx->gpr[%u] = (u32)res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | ((res >> 32) ? 0x20000000u : 0u);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(input, 0xFFFFFFFFu, (u32)res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ADDZE:
    case PPC_OP_ADDZEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u64 wide = (u64)a + ((ctx->xer >> 29) & 1u);\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, 0u, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SUBF:
    case PPC_OP_SUBFO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ~ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u32 res = a + b + 1u;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SUBFC:
    case PPC_OP_SUBFCO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ~ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u64 wide = (u64)b + (u64)a + 1u;\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SUBFE:
    case PPC_OP_SUBFEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ~ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 b = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        u32 carry = (ctx->xer >> 29) & 1u;\n");
        fprintf(out, "        u64 wide = (u64)a + (u64)b + carry;\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, b, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SUBFME:
    case PPC_OP_SUBFMEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 input = ~ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u32 carry = (ctx->xer >> 29) & 1u;\n");
        fprintf(out, "        u64 res = (u64)input + 0xFFFFFFFFull + carry;\n");
        fprintf(out, "        ctx->gpr[%u] = (u32)res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | ((res >> 32) ? 0x20000000u : 0u);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(input, 0xFFFFFFFFu, (u32)res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SUBFZE:
    case PPC_OP_SUBFZEO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ~ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        u64 wide = (u64)a + ((ctx->xer >> 29) & 1u);\n");
        fprintf(out, "        u32 res = (u32)wide;\n");
        fprintf(out, "        ctx->gpr[%u] = res;\n", inst->rD);
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (((u32)(wide >> 32) & 1u) << 29);\n");
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ppc_add_overflowed(a, 0u, res));\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_NEG:
    case PPC_OP_NEGO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 a = ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        ctx->gpr[%u] = (~a) + 1u;\n", inst->rD);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, a == 0x80000000u);\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_MULLW:
    case PPC_OP_MULLWO:
        fprintf(out, "    {\n");
        fprintf(out, "        s64 product = (s64)(s32)ctx->gpr[%u] * (s64)(s32)ctx->gpr[%u];\n",
                inst->rA, inst->rB);
        fprintf(out, "        ctx->gpr[%u] = (u32)product;\n", inst->rD);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, product < -0x80000000ll || product > 0x7fffffffll);\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_MULHW:
        fprintf(out, "    {\n");
        fprintf(out, "        s64 product = (s64)(s32)ctx->gpr[%u] * (s64)(s32)ctx->gpr[%u];\n",
                inst->rA, inst->rB);
        fprintf(out, "        ctx->gpr[%u] = (u32)(product >> 32);\n", inst->rD);
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_MULHWU:
        fprintf(out, "    {\n");
        fprintf(out, "        u64 product = (u64)ctx->gpr[%u] * (u64)ctx->gpr[%u];\n",
                inst->rA, inst->rB);
        fprintf(out, "        ctx->gpr[%u] = (u32)(product >> 32);\n", inst->rD);
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_DIVW:
    case PPC_OP_DIVWO:
        fprintf(out, "    {\n");
        fprintf(out, "        s32 dividend = (s32)ctx->gpr[%u];\n", inst->rA);
        fprintf(out, "        s32 divisor = (s32)ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        bool ov = divisor == 0 || ((u32)dividend == 0x80000000u && divisor == -1);\n");
        fprintf(out, "        ctx->gpr[%u] = ov ? ((dividend < 0) ? 0xFFFFFFFFu : 0u) : (u32)(dividend / divisor);\n",
                inst->rD);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, ov);\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_DIVWU:
    case PPC_OP_DIVWUO:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 divisor = ctx->gpr[%u];\n", inst->rB);
        fprintf(out, "        ctx->gpr[%u] = divisor == 0 ? 0u : ctx->gpr[%u] / divisor;\n",
                inst->rD, inst->rA);
        if (inst->oe)
            fprintf(out, "        ppc_set_xer_ov(ctx, divisor == 0);\n");
        emit_record_if_needed(out, inst, inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_AND:
    case PPC_OP_ANDC:
    case PPC_OP_OR:
    case PPC_OP_ORC:
    case PPC_OP_XOR:
    case PPC_OP_NAND:
    case PPC_OP_NOR:
    case PPC_OP_EQV: {
        const char* expr = NULL;
        switch (inst->op) {
        case PPC_OP_AND:  expr = "ctx->gpr[%u] & ctx->gpr[%u]"; break;
        case PPC_OP_ANDC: expr = "ctx->gpr[%u] & ~ctx->gpr[%u]"; break;
        case PPC_OP_OR:   expr = "ctx->gpr[%u] | ctx->gpr[%u]"; break;
        case PPC_OP_ORC:  expr = "ctx->gpr[%u] | ~ctx->gpr[%u]"; break;
        case PPC_OP_XOR:  expr = "ctx->gpr[%u] ^ ctx->gpr[%u]"; break;
        case PPC_OP_NAND: expr = "~(ctx->gpr[%u] & ctx->gpr[%u])"; break;
        case PPC_OP_NOR:  expr = "~(ctx->gpr[%u] | ctx->gpr[%u])"; break;
        default:          expr = "~(ctx->gpr[%u] ^ ctx->gpr[%u])"; break;
        }
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->gpr[%u] = ", inst->rA);
        fprintf(out, expr, inst->rS, inst->rB);
        fprintf(out, ";\n");
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_CNTLZW:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 v = ctx->gpr[%u];\n", inst->rS);
        fprintf(out, "        u32 n = 0;\n");
        fprintf(out, "        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;\n");
        fprintf(out, "        ctx->gpr[%u] = n;\n", inst->rA);
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_EXTSB:
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->gpr[%u] = (u32)(s32)(s8)ctx->gpr[%u];\n",
                inst->rA, inst->rS);
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_EXTSH:
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->gpr[%u] = (u32)(s32)(s16)ctx->gpr[%u];\n",
                inst->rA, inst->rS);
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SLW:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 sh = ctx->gpr[%u] & 0x3Fu;\n", inst->rB);
        fprintf(out, "        ctx->gpr[%u] = sh > 31 ? 0u : (ctx->gpr[%u] << sh);\n",
                inst->rA, inst->rS);
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SRW:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 sh = ctx->gpr[%u] & 0x3Fu;\n", inst->rB);
        fprintf(out, "        ctx->gpr[%u] = sh > 31 ? 0u : (ctx->gpr[%u] >> sh);\n",
                inst->rA, inst->rS);
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SRAW:
    case PPC_OP_SRAWI:
        fprintf(out, "    {\n");
        if (inst->op == PPC_OP_SRAWI) {
            fprintf(out, "        u32 sh = %uu;\n", inst->sh);
        } else {
            fprintf(out, "        u32 sh = ctx->gpr[%u] & 0x3Fu;\n", inst->rB);
        }
        fprintf(out, "        u32 value = ctx->gpr[%u];\n", inst->rS);
        fprintf(out, "        bool ca = false;\n");
        fprintf(out, "        if (sh == 0) {\n");
        fprintf(out, "            ctx->gpr[%u] = value;\n", inst->rA);
        fprintf(out, "        } else if (sh > 31) {\n");
        fprintf(out, "            ctx->gpr[%u] = (value & 0x80000000u) ? 0xFFFFFFFFu : 0u;\n", inst->rA);
        fprintf(out, "            ca = (value & 0x80000000u) != 0;\n");
        fprintf(out, "        } else {\n");
        fprintf(out, "            ctx->gpr[%u] = (u32)((s32)value >> sh);\n", inst->rA);
        fprintf(out, "            ca = (value & 0x80000000u) && ((value << (32u - sh)) != 0);\n");
        fprintf(out, "        }\n");
        fprintf(out, "        ctx->xer = (ctx->xer & ~0x20000000u) | (ca ? 0x20000000u : 0u);\n");
        emit_record_if_needed(out, inst, inst->rA);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_RLWINM:
        {
            u32 mask = ppc_mask32(inst->mb, inst->me);
            fprintf(out, "    {\n");
            fprintf(out, "        ctx->gpr[%u] = dolrecomp_rotl32(ctx->gpr[%u], %uu) & 0x%08Xu;\n",
                    inst->rA, inst->rS, inst->sh, mask);
            emit_record_if_needed(out, inst, inst->rA);
            fprintf(out, "    }\n");
        }
        break;

    case PPC_OP_RLWNM:
        {
            u32 mask = ppc_mask32(inst->mb, inst->me);
            fprintf(out, "    {\n");
            fprintf(out, "        ctx->gpr[%u] = dolrecomp_rotl32(ctx->gpr[%u], ctx->gpr[%u]) & 0x%08Xu;\n",
                    inst->rA, inst->rS, inst->rB, mask);
            emit_record_if_needed(out, inst, inst->rA);
            fprintf(out, "    }\n");
        }
        break;

    case PPC_OP_RLWIMI:
        {
            u32 mask = ppc_mask32(inst->mb, inst->me);
            fprintf(out, "    {\n");
            fprintf(out, "        u32 rot = dolrecomp_rotl32(ctx->gpr[%u], %uu);\n",
                    inst->rS, inst->sh);
            fprintf(out, "        ctx->gpr[%u] = (ctx->gpr[%u] & ~0x%08Xu) | (rot & 0x%08Xu);\n",
                    inst->rA, inst->rA, mask, mask);
            emit_record_if_needed(out, inst, inst->rA);
            fprintf(out, "    }\n");
        }
        break;

    case PPC_OP_FADDS:
        fprintf(out, "    ppc_fadds(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FSUBS:
        fprintf(out, "    ppc_fsubs(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FMULS:
        fprintf(out, "    ppc_fmuls%s(ctx, %u, %u, %u);\n", ft_single0(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FDIVS:
        fprintf(out, "    ppc_fdivs(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FRES:
        fprintf(out, "    { f64 result; if (ppc_fres(ctx, ctx->fpr[%u], &result)) ctx->fpr[%u] = ctx->ps1[%u] = result; }\n",
                inst->rB, inst->rD, inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FMADDS:
    case PPC_OP_FMSUBS:
    case PPC_OP_FNMADDS:
    case PPC_OP_FNMSUBS: {
        const bool sub = inst->op == PPC_OP_FMSUBS || inst->op == PPC_OP_FNMSUBS;
        const bool neg = inst->op == PPC_OP_FNMADDS || inst->op == PPC_OP_FNMSUBS;
        fprintf(out, "    {\n");
        fprintf(out, "        f64 result;\n");
        fprintf(out, "        if (ppc_fma%s(ctx, ctx->fpr[%u], ctx->fpr[%u], ctx->fpr[%u], true, %s, %s, &result))\n",
                ft_single0(inst, inst->rC) ? "_t" : "", inst->rA, inst->rC, inst->rB, sub ? "true" : "false",
                neg ? "true" : "false");
        fprintf(out, "            ctx->fpr[%u] = ctx->ps1[%u] = result;\n", inst->rD, inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_FADD:
        fprintf(out, "    ppc_fadd(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FSUB:
        fprintf(out, "    ppc_fsub(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FMUL:
        fprintf(out, "    ppc_fmul(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rC);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FDIV:
        fprintf(out, "    ppc_fdiv(ctx, %u, %u, %u);\n", inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FRSQRTE:
        fprintf(out, "    { f64 result; if (ppc_frsqrte(ctx, ctx->fpr[%u], &result)) ctx->fpr[%u] = result; }\n",
                inst->rB, inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FMADD:
    case PPC_OP_FMSUB:
    case PPC_OP_FNMADD:
    case PPC_OP_FNMSUB: {
        const bool sub = inst->op == PPC_OP_FMSUB || inst->op == PPC_OP_FNMSUB;
        const bool neg = inst->op == PPC_OP_FNMADD || inst->op == PPC_OP_FNMSUB;
        fprintf(out, "    {\n");
        fprintf(out, "        f64 result;\n");
        fprintf(out, "        if (ppc_fma(ctx, ctx->fpr[%u], ctx->fpr[%u], ctx->fpr[%u], false, %s, %s, &result))\n",
                inst->rA, inst->rC, inst->rB, sub ? "true" : "false", neg ? "true" : "false");
        fprintf(out, "            ctx->fpr[%u] = result;\n", inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_FCTIW:
    case PPC_OP_FCTIWZ:
        fprintf(out, "    { u64 result; if (ppc_fctiw(ctx, ctx->fpr[%u], %s, &result)) ctx->fpr[%u] = dolrecomp_f64_from_bits(result); }\n",
                inst->rB, inst->op == PPC_OP_FCTIWZ ? "true" : "false", inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FMR:
        fprintf(out, "    ctx->fpr[%u] = ctx->fpr[%u];\n", inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FNEG:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[%u]) ^ 0x8000000000000000ull);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FABS:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[%u]) & 0x7FFFFFFFFFFFFFFFull);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FNABS:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_f64_from_bits(dolrecomp_f64_to_bits(ctx->fpr[%u]) | 0x8000000000000000ull);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FRSP:
        fprintf(out, "    ppc_frsp(ctx, %u, %u);\n", inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FSEL:
        fprintf(out, "    {\n");
        fprintf(out, "        ctx->fpr[%u] = (ctx->fpr[%u] >= 0.0) ? ctx->fpr[%u] : ctx->fpr[%u];\n",
                inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) {
            emit_set_cr1_from_fpscr(out);
        }
        fprintf(out, "    }\n");
        break;

    case PPC_OP_MTFSB0:
    case PPC_OP_MTFSB1:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 mask = 0x80000000u >> %u;\n", inst->rD);
        if (inst->op == PPC_OP_MTFSB0) {
            fprintf(out, "        if (%u != 1 && %u != 2) ctx->fpscr &= ~mask;\n",
                    inst->rD, inst->rD);
        } else {
            fprintf(out, "        if (%u != 1 && %u != 2) ctx->fpscr |= mask;\n",
                    inst->rD, inst->rD);
        }
        if (inst->rc) {
            emit_set_cr1_from_fpscr(out);
        }
        fprintf(out, "    }\n");
        break;

    case PPC_OP_MFFS:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_f64_from_bits(0xFFF8000000000000ull | ctx->fpscr);\n", inst->rD);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_MCRFS: {
        u32 shift = cr_field_shift(inst->crfS);
        u32 dst_shift = cr_field_shift(inst->crfD);
        fprintf(out, "    {\n");
        fprintf(out, "        u32 field = (ctx->fpscr >> %u) & 0xFu;\n", shift);
        fprintf(out, "        ctx->fpscr &= ~((0xFu << %u) & 0x83F80700u);\n", shift);
        fprintf(out, "        ppc_fpscr_updated(ctx);\n");
        fprintf(out, "        ctx->cr = (ctx->cr & ~(0xFu << %u)) | (field << %u);\n", dst_shift, dst_shift);
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_MTFSFI: {
        u32 shift = cr_field_shift(inst->crfD);
        fprintf(out, "    ctx->fpscr = (ctx->fpscr & ~(0xFu << %u)) | (0x%Xu << %u);\n",
                shift, inst->imm, shift);
        fprintf(out, "    ppc_fpscr_updated(ctx);\n");
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;
    }

    case PPC_OP_MTFSF:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 mask = 0;\n");
        fprintf(out, "        for (u32 i = 0; i < 8; i++) if (0x%02Xu & (1u << i)) mask |= 0xFu << (i * 4);\n", inst->fm);
        fprintf(out, "        u32 source = (u32)dolrecomp_f64_to_bits(ctx->fpr[%u]);\n", inst->rB);
        fprintf(out, "        ctx->fpscr = (ctx->fpscr & ~mask) | (source & mask);\n");
        fprintf(out, "        ppc_fpscr_updated(ctx);\n");
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_PS_ADD:
        fprintf(out, "    ppc_ps_add_op(ctx, %u, %u, %u);\n",
                inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_SUB:
        fprintf(out, "    ppc_ps_sub_op(ctx, %u, %u, %u);\n",
                inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MUL:
        fprintf(out, "    ppc_ps_mul_op%s(ctx, %u, %u, %u);\n",
                ft_single0(inst, inst->rC) && ft_single1(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_DIV:
        fprintf(out, "    ppc_ps_div_op(ctx, %u, %u, %u);\n",
                inst->rD, inst->rA, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_RES:
        fprintf(out, "    ppc_ps_res_op(ctx, %u, %u);\n", inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_RSQRTE:
        fprintf(out, "    ppc_ps_rsqrte_op(ctx, %u, %u);\n", inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MADD:
    case PPC_OP_PS_MSUB:
    case PPC_OP_PS_NMADD:
    case PPC_OP_PS_NMSUB:
        fprintf(out, "    ppc_ps_madd_op%s(ctx, %u, %u, %u, %u, %s, %s);\n",
                ft_single0(inst, inst->rC) && ft_single1(inst, inst->rC) ? "_t" : "",
                inst->rD, inst->rA, inst->rC, inst->rB,
                (inst->op == PPC_OP_PS_MSUB || inst->op == PPC_OP_PS_NMSUB) ?
                    "true" : "false",
                (inst->op == PPC_OP_PS_NMADD || inst->op == PPC_OP_PS_NMSUB) ?
                    "true" : "false");
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_NEG:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->fpr[%u]) ^ 0x80000000u);\n",
                inst->rD, inst->rB);
        fprintf(out, "    ctx->ps1[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->ps1[%u]) ^ 0x80000000u);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_ABS:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->fpr[%u]) & 0x7FFFFFFFu);\n",
                inst->rD, inst->rB);
        fprintf(out, "    ctx->ps1[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->ps1[%u]) & 0x7FFFFFFFu);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_NABS:
        fprintf(out, "    ctx->fpr[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->fpr[%u]) | 0x80000000u);\n",
                inst->rD, inst->rB);
        fprintf(out, "    ctx->ps1[%u] = dolrecomp_ps_from_bits(dolrecomp_ps_to_bits(ctx->ps1[%u]) | 0x80000000u);\n",
                inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MR:
        fprintf(out, "    ctx->fpr[%u] = ctx->fpr[%u];\n", inst->rD, inst->rB);
        fprintf(out, "    ctx->ps1[%u] = ctx->ps1[%u];\n", inst->rD, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_SUM0:
        fprintf(out, "    ppc_ps_sum0(ctx, %u, %u, %u, %u);\n",
                inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_SUM1:
        fprintf(out, "    ppc_ps_sum1(ctx, %u, %u, %u, %u);\n",
                inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MULS0:
        fprintf(out, "    ppc_ps_muls0%s(ctx, %u, %u, %u);\n",
                ft_single0(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MULS1:
        fprintf(out, "    ppc_ps_muls1%s(ctx, %u, %u, %u);\n",
                ft_single1(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MADDS0:
        fprintf(out, "    ppc_ps_madds0%s(ctx, %u, %u, %u, %u);\n",
                ft_single0(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MADDS1:
        fprintf(out, "    ppc_ps_madds1%s(ctx, %u, %u, %u, %u);\n",
                ft_single1(inst, inst->rC) ? "_t" : "", inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MERGE00:
        emit_ps_merge(out, inst, false, false);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MERGE01:
        emit_ps_merge(out, inst, false, true);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MERGE10:
        emit_ps_merge(out, inst, true, false);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_MERGE11:
        emit_ps_merge(out, inst, true, true);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_PS_CMPU0:
    case PPC_OP_PS_CMPO0:
    case PPC_OP_PS_CMPU1:
    case PPC_OP_PS_CMPO1: {
        bool lane1 = inst->op == PPC_OP_PS_CMPU1 || inst->op == PPC_OP_PS_CMPO1;
        bool ordered = inst->op == PPC_OP_PS_CMPO0 || inst->op == PPC_OP_PS_CMPO1;
        const char* bank = lane1 ? "ps1" : "fpr";
        fprintf(out, "    ppc_fcmp(ctx, %u, ctx->%s[%u], ctx->%s[%u], %s);\n",
                inst->crfD, bank, inst->rA, bank, inst->rB,
                ordered ? "true" : "false");
        break;
    }

    case PPC_OP_PS_SEL:
        fprintf(out, "    ctx->fpr[%u] = ((f32)ctx->fpr[%u] >= 0.0f) ? ctx->fpr[%u] : ctx->fpr[%u];\n",
                inst->rD, inst->rA, inst->rC, inst->rB);
        fprintf(out, "    ctx->ps1[%u] = ((f32)ctx->ps1[%u] >= 0.0f) ? ctx->ps1[%u] : ctx->ps1[%u];\n",
                inst->rD, inst->rA, inst->rC, inst->rB);
        if (inst->rc) emit_set_cr1_from_fpscr(out);
        break;

    case PPC_OP_FCMPU:
    case PPC_OP_FCMPO:
        emit_fcompare(out, inst);
        break;

    case PPC_OP_LWZ: {
        u8 fr;
        bool hi;
        if (lwz_from_stfd(inst, &fr, &hi)) {        /* SnC port: float -> int idiom (lwz_from_stfd) */
            fprintf(out, "    /* float -> int idiom: the word of the double just stored (SnC port) */\n");
            fprintf(out, "    ctx->gpr[%u] = (u32)(dolrecomp_f64_to_bits(ctx->fpr[%u]) >> %u);\n", inst->rD, fr,
                    hi ? 32u : 0u);
        } else emit_load(out, inst, "mem_read32(ctx, ea)", false);
        break;
    }
    case PPC_OP_LWZU: emit_load(out, inst, "mem_read32(ctx, ea)", true); break;
    case PPC_OP_LBZ:  emit_load(out, inst, "mem_read8(ctx, ea)", false); break;
    case PPC_OP_LBZU: emit_load(out, inst, "mem_read8(ctx, ea)", true); break;
    case PPC_OP_LHZ:  emit_load(out, inst, "mem_read16(ctx, ea)", false); break;
    case PPC_OP_LHZU: emit_load(out, inst, "mem_read16(ctx, ea)", true); break;
    case PPC_OP_LHA:  emit_load(out, inst, "(u32)(s32)(s16)mem_read16(ctx, ea)", false); break;
    case PPC_OP_LHAU: emit_load(out, inst, "(u32)(s32)(s16)mem_read16(ctx, ea)", true); break;

    case PPC_OP_LWZX:  emit_loadx(out, inst, "mem_read32(ctx, ea)", false); break;
    case PPC_OP_LWZUX: emit_loadx(out, inst, "mem_read32(ctx, ea)", true); break;
    case PPC_OP_LBZX:  emit_loadx(out, inst, "mem_read8(ctx, ea)", false); break;
    case PPC_OP_LBZUX: emit_loadx(out, inst, "mem_read8(ctx, ea)", true); break;
    case PPC_OP_LHZX:  emit_loadx(out, inst, "mem_read16(ctx, ea)", false); break;
    case PPC_OP_LHZUX: emit_loadx(out, inst, "mem_read16(ctx, ea)", true); break;
    case PPC_OP_LHAX:  emit_loadx(out, inst, "(u32)(s32)(s16)mem_read16(ctx, ea)", false); break;
    case PPC_OP_LHAUX: emit_loadx(out, inst, "(u32)(s32)(s16)mem_read16(ctx, ea)", true); break;
    case PPC_OP_LWBRX: emit_loadx(out, inst, "bswap32(mem_read32(ctx, ea))", false); break;
    case PPC_OP_LHBRX: emit_loadx(out, inst, "bswap16(mem_read16(ctx, ea))", false); break;

    case PPC_OP_LFS:   emit_fload(out, inst, true,  false); break;
    case PPC_OP_LFSU:  emit_fload(out, inst, true,  true); break;
    case PPC_OP_LFD:   emit_fload(out, inst, false, false); break;
    case PPC_OP_LFDU:  emit_fload(out, inst, false, true); break;

    case PPC_OP_LFSX:  emit_floadx(out, inst, true,  false); break;
    case PPC_OP_LFSUX: emit_floadx(out, inst, true,  true); break;
    case PPC_OP_LFDX:  emit_floadx(out, inst, false, false); break;
    case PPC_OP_LFDUX: emit_floadx(out, inst, false, true); break;

    case PPC_OP_PSQ_L:   emit_psq_load(out, inst, false, false); break;
    case PPC_OP_PSQ_LU:  emit_psq_load(out, inst, false, true); break;
    case PPC_OP_PSQ_LX:  emit_psq_load(out, inst, true,  false); break;
    case PPC_OP_PSQ_LUX: emit_psq_load(out, inst, true,  true); break;

    case PPC_OP_STW:  emit_store(out, inst, "mem_write32", "u32", false); break;
    case PPC_OP_STWU: emit_store(out, inst, "mem_write32", "u32", true); break;
    case PPC_OP_STB:  emit_store(out, inst, "mem_write8", "u8", false); break;
    case PPC_OP_STBU: emit_store(out, inst, "mem_write8", "u8", true); break;
    case PPC_OP_STH:  emit_store(out, inst, "mem_write16", "u16", false); break;
    case PPC_OP_STHU: emit_store(out, inst, "mem_write16", "u16", true); break;

    case PPC_OP_STWX:  emit_storex(out, inst, "mem_write32", "u32", false); break;
    case PPC_OP_STWUX: emit_storex(out, inst, "mem_write32", "u32", true); break;
    case PPC_OP_STBX:  emit_storex(out, inst, "mem_write8", "u8", false); break;
    case PPC_OP_STBUX: emit_storex(out, inst, "mem_write8", "u8", true); break;
    case PPC_OP_STHX:  emit_storex(out, inst, "mem_write16", "u16", false); break;
    case PPC_OP_STHUX: emit_storex(out, inst, "mem_write16", "u16", true); break;

    case PPC_OP_STFS:   emit_fstore(out, inst, true,  false); break;
    case PPC_OP_STFSU:  emit_fstore(out, inst, true,  true); break;
    case PPC_OP_STFD:   emit_fstore(out, inst, false, false); break;
    case PPC_OP_STFDU:  emit_fstore(out, inst, false, true); break;

    case PPC_OP_STFSX:  emit_fstorex(out, inst, true,  false); break;
    case PPC_OP_STFSUX: emit_fstorex(out, inst, true,  true); break;
    case PPC_OP_STFDX:  emit_fstorex(out, inst, false, false); break;
    case PPC_OP_STFDUX: emit_fstorex(out, inst, false, true); break;

    case PPC_OP_PSQ_ST:   emit_psq_store(out, inst, false, false); break;
    case PPC_OP_PSQ_STU:  emit_psq_store(out, inst, false, true); break;
    case PPC_OP_PSQ_STX:  emit_psq_store(out, inst, true,  false); break;
    case PPC_OP_PSQ_STUX: emit_psq_store(out, inst, true,  true); break;

    case PPC_OP_STWBRX:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n");
        fprintf(out, "        mem_write32(ctx, ea, bswap32(ctx->gpr[%u]));\n", inst->rS);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_STHBRX:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n");
        fprintf(out, "        mem_write16(ctx, ea, bswap16((u16)ctx->gpr[%u]));\n", inst->rS);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_LSWI:
    case PPC_OP_LSWX: {
        u32 count = inst->op == PPC_OP_LSWI ? (inst->nb ? inst->nb : 32u) : 0u;
        fprintf(out, "    {\n");
        if (inst->op == PPC_OP_LSWX) {
            fprintf(out, "        u32 ea = ctx->gpr[%u];\n", inst->rB);
            if (inst->rA)
                fprintf(out, "        ea += ctx->gpr[%u];\n", inst->rA);
            fprintf(out, "        u32 count = ctx->xer & 0x7Fu;\n");
            fprintf(out, "        u32 reg_count = (count + 3u) / 4u;\n");
            fprintf(out, "        for (u32 r = 0; r < reg_count; r++) {\n");
            fprintf(out, "            u32 reg = (%uu + r) & 31u;\n", inst->rD);
            fprintf(out, "            if (reg == %uu || reg == %uu) {\n", inst->rA, inst->rB);
            fprintf(out, "                ppc_program_exception(ctx, PPC_PROGRAM_ILLEGAL, 0x%08Xu);\n",
                    inst->address);
            fprintf(out, "                return;\n");
            fprintf(out, "            }\n");
            fprintf(out, "        }\n");
        } else {
            if (inst->rA) fprintf(out, "        u32 ea = ctx->gpr[%u];\n", inst->rA);
            else fprintf(out, "        u32 ea = 0u;\n");
            fprintf(out, "        u32 count = %uu;\n", count);
        }
        fprintf(out, "        for (u32 n = 0; n < count; n++) {\n");
        fprintf(out, "            u32 reg = (%uu + n / 4u) & 31u;\n", inst->rD);
        fprintf(out, "            if ((n & 3u) == 0) ctx->gpr[reg] = 0;\n");
        fprintf(out, "            ctx->gpr[reg] |= (u32)mem_read8(ctx, ea + n) << (24u - 8u * (n & 3u));\n");
        fprintf(out, "        }\n");
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_STSWI:
    case PPC_OP_STSWX: {
        u32 count = inst->op == PPC_OP_STSWI ? (inst->nb ? inst->nb : 32u) : 0u;
        fprintf(out, "    {\n");
        if (inst->op == PPC_OP_STSWX) {
            fprintf(out, "        u32 ea = ctx->gpr[%u]", inst->rB);
            if (inst->rA) fprintf(out, " + ctx->gpr[%u]", inst->rA);
            fprintf(out, ";\n        u32 count = ctx->xer & 0x7Fu;\n");
        } else {
            if (inst->rA) fprintf(out, "        u32 ea = ctx->gpr[%u];\n", inst->rA);
            else fprintf(out, "        u32 ea = 0u;\n");
            fprintf(out, "        u32 count = %uu;\n", count);
        }
        fprintf(out, "        for (u32 n = 0; n < count; n++) {\n");
        fprintf(out, "            u32 reg = (%uu + n / 4u) & 31u;\n", inst->rS);
        fprintf(out, "            u8 value = (u8)(ctx->gpr[reg] >> (24u - 8u * (n & 3u)));\n");
        fprintf(out, "            mem_write8(ctx, ea + n, value);\n");
        fprintf(out, "        }\n");
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_LWARX:
        fprintf(out, "    {\n        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n        ctx->gpr[%u] = mem_read32(ctx, ea);\n", inst->rD);
        fprintf(out, "        ctx->reserve_addr = ea;\n        ctx->reserve_valid = true;\n    }\n");
        break;

    case PPC_OP_STWCX:
        fprintf(out, "    {\n        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n        bool success = ctx->reserve_valid && ea == ctx->reserve_addr;\n");
        fprintf(out, "        if (success) { mem_write32(ctx, ea, ctx->gpr[%u]); ctx->reserve_valid = false; }\n", inst->rS);
        fprintf(out, "        ctx->cr = (ctx->cr & 0x0FFFFFFFu) | ((success ? 2u : 0u) << 28) | ((ctx->xer >> 3) & 0x10000000u);\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_STFIWX:
        fprintf(out, "    {\n        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n        mem_write32(ctx, ea, (u32)dolrecomp_f64_to_bits(ctx->fpr[%u]));\n    }\n", inst->rS);
        break;

    case PPC_OP_DCBZ:
        emit_dcbz(out, inst);
        break;

    case PPC_OP_DCBZ_L:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n");
        fprintf(out, "        ppc_dcbz_l(ctx, ea, 0x%08Xu);\n", inst->address);
        fprintf(out, "        if (ctx->exception) return;\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_DCBST:
    case PPC_OP_DCBF:
    case PPC_OP_DCBI:
    case PPC_OP_ICBI:
        /* SnC port: guest memory is always coherent and the code is fixed, so cache maintenance does nothing.
           Inline (was: instruction fallback + return to the dispatcher on every instruction, which made every
           DCFlushRange loop iteration a dispatch). */
        fprintf(out, "    /* cache maintenance: no-op */\n");
        break;

    case PPC_OP_DCBTST:
    case PPC_OP_DCBT:
        fprintf(out, "    (void)ctx;\n");
        break;

    case PPC_OP_LMW:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_dform_ea(out, inst->rA, inst->simm, false);
        fprintf(out, ";\n");
        fprintf(out, "        for (u32 r = %u; r < 32; r++, ea += 4) ctx->gpr[r] = mem_read32(ctx, ea);\n",
                inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_STMW:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_dform_ea(out, inst->rA, inst->simm, false);
        fprintf(out, ";\n");
        fprintf(out, "        for (u32 r = %u; r < 32; r++, ea += 4) mem_write32(ctx, ea, ctx->gpr[r]);\n",
                inst->rS);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_B:
        fprintf(out, "    {\n");
        emit_direct_branch(out, inst,
                           branch_target_is_local(func_start, func_end, inst->branch_target),
                           direct_backedge, func_start, func_end);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_BC:
        fprintf(out, "    {\n");
        emit_branch_condition(out, inst->bo, inst->bi);
        fprintf(out, "        if (ctr_ok && cr_ok) {\n");
        emit_direct_branch(out, inst,
                           branch_target_is_local(func_start, func_end, inst->branch_target),
                           direct_backedge, func_start, func_end);
        fprintf(out, "        }\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_BCLR:
        emit_dynamic_branch(out, inst, "ctx->lr & ~3u",
                            route_local_returns, func_start);
        break;

    case PPC_OP_BCCTR:
        emit_dynamic_branch(out, inst, "ctx->ctr & ~3u", false, func_start);
        break;

    case PPC_OP_TWI:
        fprintf(out, "    if (ppc_trap_condition(%uu, ctx->gpr[%u], (u32)(s32)%d)) {\n",
                inst->to, inst->rA, (int)inst->simm);
        fprintf(out, "        ppc_program_exception(ctx, PPC_PROGRAM_TRAP, 0x%08Xu);\n", inst->address);
        fprintf(out, "        return;\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_TW:
        fprintf(out, "    if (ppc_trap_condition(%uu, ctx->gpr[%u], ctx->gpr[%u])) {\n",
                inst->to, inst->rA, inst->rB);
        fprintf(out, "        ppc_program_exception(ctx, PPC_PROGRAM_TRAP, 0x%08Xu);\n", inst->address);
        fprintf(out, "        return;\n");
        fprintf(out, "    }\n");
        break;

    case PPC_OP_SC:
        fprintf(out, "    ppc_system_call_exception(ctx, 0x%08Xu);\n", inst->address);
        fprintf(out, "    return;\n");
        break;

    case PPC_OP_RFI:
        fprintf(out, "    ppc_rfi(ctx, 0x%08Xu);\n", inst->address);
        fprintf(out, "    return;\n");
        break;

    case PPC_OP_CRAND:  emit_cr_logical(out, inst, "a & b"); break;
    case PPC_OP_CRANDC: emit_cr_logical(out, inst, "a & ~b"); break;
    case PPC_OP_CREQV:  emit_cr_logical(out, inst, "~(a ^ b)"); break;
    case PPC_OP_CRNAND: emit_cr_logical(out, inst, "~(a & b)"); break;
    case PPC_OP_CRNOR:  emit_cr_logical(out, inst, "~(a | b)"); break;
    case PPC_OP_CROR:   emit_cr_logical(out, inst, "a | b"); break;
    case PPC_OP_CRORC:  emit_cr_logical(out, inst, "a | ~b"); break;
    case PPC_OP_CRXOR:  emit_cr_logical(out, inst, "a ^ b"); break;

    case PPC_OP_MCRF: {
        u32 dst_shift = cr_field_shift(inst->crfD);
        u32 src_shift = cr_field_shift(inst->crfS);
        fprintf(out, "    {\n");
        fprintf(out, "        u32 bits = (ctx->cr >> %u) & 0xFu;\n", src_shift);
        fprintf(out, "        ctx->cr = (ctx->cr & ~(0xFu << %u)) | (bits << %u);\n",
                dst_shift, dst_shift);
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_MCRXR: {
        u32 dst_shift = cr_field_shift(inst->crfD);
        fprintf(out, "    {\n");
        fprintf(out, "        u32 bits = (ctx->xer >> 28) & 0xFu;\n");
        fprintf(out, "        ctx->cr = (ctx->cr & ~(0xFu << %u)) | (bits << %u);\n",
                dst_shift, dst_shift);
        fprintf(out, "        ctx->xer &= ~0xE0000000u;\n");
        fprintf(out, "    }\n");
        break;
    }

    case PPC_OP_MFCR:
        fprintf(out, "    ctx->gpr[%u] = ctx->cr;\n", inst->rD);
        break;

    case PPC_OP_MTCRF: {
        u32 mask = 0;
        for (u32 crf = 0; crf < 8; crf++) {
            if (inst->crm & (0x80u >> crf))
                mask |= 0xFu << cr_field_shift((u8)crf);
        }
        if (mask) {
            fprintf(out, "    ctx->cr = (ctx->cr & ~0x%08Xu) | (ctx->gpr[%u] & 0x%08Xu);\n",
                    mask, inst->rS, mask);
        } else {
            fprintf(out, "    // mtcrf mask selects no CR fields\n");
        }
        break;
    }

    case PPC_OP_MFMSR:
        fprintf(out, "    ctx->gpr[%u] = ctx->msr;\n", inst->rD);
        break;

    case PPC_OP_MTMSR:
        fprintf(out, "    ctx->msr = ctx->gpr[%u];\n", inst->rS);
        /* SnC port: enabling interrupts with one pending ends the block at its next check point (as raising an
           interrupt does), wherever the dispatcher returns happen to be */
        fprintf(out, "    SNC_MTMSR_HOOK(ctx);\n");
        break;

    case PPC_OP_MFSR:
        fprintf(out, "    ctx->gpr[%u] = ctx->sr[%u];\n", inst->rD, inst->sr);
        break;

    case PPC_OP_MFSRIN:
        fprintf(out, "    ctx->gpr[%u] = ctx->sr[(ctx->gpr[%u] >> 28) & 0xFu];\n",
                inst->rD, inst->rB);
        break;

    case PPC_OP_MTSR:
        fprintf(out, "    ctx->sr[%u] = ctx->gpr[%u];\n", inst->sr, inst->rS);
        break;

    case PPC_OP_MTSRIN:
        fprintf(out, "    ctx->sr[(ctx->gpr[%u] >> 28) & 0xFu] = ctx->gpr[%u];\n",
                inst->rB, inst->rS);
        break;

    case PPC_OP_MFTB:
        fprintf(out, "    ctx->gpr[%u] = ppc_mftb(ctx, %uu, 0x%08Xu);\n",
                inst->rD, inst->spr, inst->address);
        fprintf(out, "    if (ctx->exception) return;\n");
        break;

    case PPC_OP_MFSPR:
        switch (inst->spr) {
        case 1: fprintf(out, "    ctx->gpr[%u] = ctx->xer;\n", inst->rD); break;
        case 8: fprintf(out, "    ctx->gpr[%u] = ctx->lr;\n", inst->rD); break;
        case 9: fprintf(out, "    ctx->gpr[%u] = ctx->ctr;\n", inst->rD); break;
        case 26: fprintf(out, "    ctx->gpr[%u] = ctx->srr0;\n", inst->rD); break;
        case 27: fprintf(out, "    ctx->gpr[%u] = ctx->srr1;\n", inst->rD); break;
        case 268:
        case 269:
            fprintf(out, "    ctx->gpr[%u] = ppc_mftb(ctx, %uu, 0x%08Xu);\n",
                    inst->rD, inst->spr, inst->address);
            fprintf(out, "    if (ctx->exception) return;\n");
            break;
        case 912: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[0];\n", inst->rD); break;
        case 913: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[1];\n", inst->rD); break;
        case 914: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[2];\n", inst->rD); break;
        case 915: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[3];\n", inst->rD); break;
        case 916: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[4];\n", inst->rD); break;
        case 917: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[5];\n", inst->rD); break;
        case 918: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[6];\n", inst->rD); break;
        case 919: fprintf(out, "    ctx->gpr[%u] = ctx->gqr[7];\n", inst->rD); break;
        case 282: fprintf(out, "    ctx->gpr[%u] = ctx->ear;\n", inst->rD); break;
        case 920: fprintf(out, "    ctx->gpr[%u] = ctx->hid2;\n", inst->rD); break;
        default:
            fprintf(out, "    ppc_fallback_instruction(ctx, 0x%08Xu, 0x%08Xu);\n",
                    inst->raw, inst->address);
            fprintf(out, "    return;\n");
            break;
        }
        break;

    case PPC_OP_MTSPR:
        switch (inst->spr) {
        case 1: fprintf(out, "    ctx->xer = ctx->gpr[%u];\n", inst->rS); break;
        case 8: fprintf(out, "    ctx->lr = ctx->gpr[%u];\n", inst->rS); break;
        case 9: fprintf(out, "    ctx->ctr = ctx->gpr[%u];\n", inst->rS); break;
        case 26: fprintf(out, "    ctx->srr0 = ctx->gpr[%u];\n", inst->rS); break;
        case 27: fprintf(out, "    ctx->srr1 = ctx->gpr[%u];\n", inst->rS); break;
        case 282: fprintf(out, "    ctx->ear = ctx->gpr[%u];\n", inst->rS); break;
        case 912: fprintf(out, "    ctx->gqr[0] = ctx->gpr[%u];\n", inst->rS); break;
        case 913: fprintf(out, "    ctx->gqr[1] = ctx->gpr[%u];\n", inst->rS); break;
        case 914: fprintf(out, "    ctx->gqr[2] = ctx->gpr[%u];\n", inst->rS); break;
        case 915: fprintf(out, "    ctx->gqr[3] = ctx->gpr[%u];\n", inst->rS); break;
        case 916: fprintf(out, "    ctx->gqr[4] = ctx->gpr[%u];\n", inst->rS); break;
        case 917: fprintf(out, "    ctx->gqr[5] = ctx->gpr[%u];\n", inst->rS); break;
        case 918: fprintf(out, "    ctx->gqr[6] = ctx->gpr[%u];\n", inst->rS); break;
        case 919: fprintf(out, "    ctx->gqr[7] = ctx->gpr[%u];\n", inst->rS); break;
        case 920: fprintf(out, "    ctx->hid2 = ctx->gpr[%u];\n", inst->rS); break;
        default:
            fprintf(out, "    ppc_fallback_instruction(ctx, 0x%08Xu, 0x%08Xu);\n",
                    inst->raw, inst->address);
            fprintf(out, "    return;\n");
            break;
        }
        break;

    case PPC_OP_TLBIE:
        fprintf(out, "    ppc_tlbie(ctx, ctx->gpr[%u], 0x%08Xu);\n", inst->rB, inst->address);
        fprintf(out, "    if (ctx->exception) return;\n");
        break;

    case PPC_OP_SYNC:
    case PPC_OP_EIEIO:
    case PPC_OP_ISYNC:
    case PPC_OP_TLBSYNC:
        fprintf(out, "    ppc_memory_fence();\n");
        break;

    case PPC_OP_ECIWX:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n");
        fprintf(out, "        u32 value = ppc_eciwx(ctx, ea, 0x%08Xu);\n", inst->address);
        fprintf(out, "        if (ctx->exception) return;\n");
        fprintf(out, "        ctx->gpr[%u] = value;\n", inst->rD);
        fprintf(out, "    }\n");
        break;

    case PPC_OP_ECOWX:
        fprintf(out, "    {\n");
        fprintf(out, "        u32 ea = ");
        emit_xform_ea(out, inst->rA, inst->rB, false);
        fprintf(out, ";\n");
        fprintf(out, "        ppc_ecowx(ctx, ea, ctx->gpr[%u], 0x%08Xu);\n",
                inst->rS, inst->address);
        fprintf(out, "        if (ctx->exception) return;\n");
        fprintf(out, "    }\n");
        break;

    default:
        fprintf(out, "    ppc_fallback_instruction(ctx, 0x%08Xu, 0x%08Xu);\n",
                inst->raw, inst->address);
        fprintf(out, "    return;\n");
        break;
    }

    fprintf(out, "\n");
}

void emit_instruction(FILE* out, const PPCInst* inst) {
    emit_instruction_with_range(out, inst, 0, (u32)-1, false, false);
}

static void emit_counted_loop(FILE* out, const PPCInst* insts,
                              const CFunctionCFG* cfg, u32 function_address,
                              u32 function_end, u32 first, u32 last) {
    u32 loop_address = insts[first].address;
    u32 continuation = insts[last].address + 4u;

    /* SnC port: __restrict -- guest RAM never aliases the CPU state, and every call that may change the state
       receives ctx, so the compiler may keep guest registers in host registers between such calls */
    fprintf(out, "static void loop_%08X(CPUState* __restrict ctx) {\n", loop_address);
    /* SnC port: the current instruction's address lives in a local (snc_cia), not in ctx->pc: the CPU header's
       out-of-line paths store it to ctx->pc themselves, so the hot path does no store per instruction */
    fprintf(out, "    u32 snc_cia = 0x%08Xu; (void)snc_cia;\n", loop_address);
    fprintf(out, "label_%08X:\n", loop_address);
    fprintf(out, "    ctx->downcount -= %u;\n", cfg->block_cycles[first]);
    g_fp_checked = false;                     /* the body is straight-line: one check per iteration */
    for (u32 i = first; i <= last; ++i) {
        if (cfg->materialize_pc[i])
            fprintf(out, "    snc_cia = 0x%08Xu;\n", insts[i].address);
        /* SnC port: an entry inside the body starts its own block (charged here, as the chunk function would) */
        if (i != first && cfg->leaders[i] && cfg->block_cycles[i] != 0)
            fprintf(out, "    ctx->downcount -= %u;\n", cfg->block_cycles[i]);
        emit_hook(out, insts[i].address);
        emit_instruction_with_range(out, &insts[i], function_address,
                                    function_end, i == last, false);
    }
    fprintf(out, "    ctx->pc = 0x%08Xu;\n", continuation);
    fprintf(out, "}\n\n");
}

static bool has_patch(u32 addr);
bool emit_function(FILE* out, const PPCInst* insts, u32 count, u32 func_addr) {
    u32 func_end = func_addr + count * 4u;
    g_cur_func_end = func_end;
    CFunctionCFG cfg;
    if (!c_function_cfg_build(&cfg, insts, count, func_addr)) {
        fprintf(stderr, "error: out of memory while analyzing function %08X\n",
                func_addr);
        return false;
    }
    /* SnC port, F1: single-value facts (see ft_transfer) */
    u32* ft_s0 = calloc(count ? count : 1u, sizeof(u32));
    u32* ft_s1 = calloc(count ? count : 1u, sizeof(u32));
    u8* ft_blk = calloc(count ? count : 1u, 1);
    if (!ft_s0 || !ft_s1 || !ft_blk) { fprintf(stderr, "error: out of memory\n"); return false; }
    {
        u32 f0 = 0, f1 = 0;
        for (u32 i = 0; i < count; i++) {
            u32 a = insts[i].address;
            bool patched = has_patch(a);
            if (i == 0 || cfg.leaders[i] || cfg.return_targets[i] || cfg.loop_ends[i] != UINT32_MAX ||
                (g_entries && is_entry(a)) || is_hook(a) || patched) {
                f0 = f1 = 0;
                ft_blk[i] = 1;
            }
            if (i > 0 && has_patch(insts[i - 1].address)) ft_blk[i] = 1;
            ft_s0[i] = f0; ft_s1[i] = f1;
            ft_transfer(&insts[i], &f0, &f1);
            if (patched) f0 = f1 = 0;
        }
    }
    g_ft_base = insts; g_ft_count = count; g_ft_s0 = ft_s0; g_ft_s1 = ft_s1; g_ft_blk = ft_blk;
    // DOLRECOMP_C_LOCAL_RETURNS=0 sends every blr back through the dispatcher
    // instead of routing it inside the function.
    bool has_local_returns = false;
    for (u32 i = 0; i < count; ++i)
        has_local_returns |= cfg.return_targets[i] != 0;

    for (u32 i = 0; i < count; ++i) {
        if (cfg.loop_ends[i] != UINT32_MAX)
            emit_counted_loop(out, insts, &cfg, func_addr, func_end, i,
                              cfg.loop_ends[i]);
    }

    fprintf(out, "DOLRECOMP_CHUNK_CC void func_%08X(CPUState* __restrict ctx) {\n", func_addr);
    fprintf(out, "    u32 snc_cia = ctx->pc; (void)snc_cia;   /* current instruction (see loop_*) */\n");
    if (g_entries) {
        /* SnC port: entry by table (labels as values): one load + one indirect jump instead of a binary search
           over the sparse entry cases. Index 0 = no entry here. */
        u32 k = 0;
        fprintf(out, "    static const void* const snc_entry_lbl[] = {&&snc_no_entry");
        for (u32 i = 0; i < count; i++) {
            if (i != 0 && !cfg.return_targets[i] && !is_entry(insts[i].address))
                continue;
            fprintf(out, ",\n        &&label_%08X", insts[i].address);
            k++;
        }
        fprintf(out, "};\n");
        fprintf(out, "    static const unsigned short snc_entry_idx[%u] = {", count);
        k = 0;
        for (u32 i = 0; i < count; i++) {
            bool e = i == 0 || cfg.return_targets[i] || is_entry(insts[i].address);
            fprintf(out, "%s%u", i == 0 ? "\n        " : (i % 32) ? "," : ",\n        ", e ? ++k : 0u);
        }
        fprintf(out, "};\n");
        /* a call to the function's own start (the usual case with one C function per guest function): a compare
           the branch predictor learns, instead of the table's indirect jump */
        fprintf(out, "    if (ctx->pc == 0x%08Xu) goto label_%08X;\n", func_addr, func_addr);
        fprintf(out, "    {\n        u32 o_ = ctx->pc - 0x%08Xu;\n", func_addr);
        fprintf(out, "        if (o_ < %uu && !(o_ & 3u)) goto *snc_entry_lbl[snc_entry_idx[o_ >> 2]];\n",
                count * 4u);
        fprintf(out, "    }\n");
        fprintf(out, "snc_no_entry:\n    return;\n");
    } else {
    fprintf(out, "    switch (ctx->pc) {\n");
    for (u32 i = 0; i < count; i++) {
        fprintf(out, "    case 0x%08Xu: goto label_%08X;\n",
                insts[i].address, insts[i].address);
    }
    fprintf(out, "    default: return;\n");
    fprintf(out, "    }\n");
    }

    for (u32 i = 0; i < count; i++) {
        fprintf(out, "label_%08X:\n", insts[i].address);
        /* a label reachable from elsewhere (branch target / block start, return point, dispatcher entry) starts
           a new block for the MSR[FP] check */
        if (i == 0 || cfg.leaders[i] || cfg.return_targets[i] || (g_entries && is_entry(insts[i].address)))
            g_fp_checked = false;
        if (cfg.loop_ends[i] != UINT32_MAX) {
            u32 continuation = insts[cfg.loop_ends[i]].address + 4u;
            fprintf(out, "    loop_%08X(ctx);\n", insts[i].address);
            if (continuation < func_end) {
                fprintf(out, "    if (ctx->pc == 0x%08Xu) goto label_%08X;\n",
                        continuation, continuation);
            }
            fprintf(out, "    return;\n");
            continue;
        }
        if (cfg.materialize_pc[i])
            fprintf(out, "    snc_cia = 0x%08Xu;\n", insts[i].address);
        if (cfg.leaders[i] && cfg.block_cycles[i] != 0)
            fprintf(out, "    ctx->downcount -= %u;\n", cfg.block_cycles[i]);
        emit_hook_in_chunk(out, insts[i].address, func_addr, count);
        emit_instruction_with_range(
            out, &insts[i], func_addr, func_end,
            c_function_cfg_can_loop_directly(&cfg, insts, func_addr, i),
            has_local_returns);
    }

    emit_tail_transfer(out, func_end, "    ", func_end - 4u);   /* falls through into the next chunk */
    if (has_local_returns) {
        fprintf(out, "    return;\n");
        fprintf(out, "return_dispatch_%08X:\n", func_addr);
        fprintf(out, "    if (ctx->downcount <= -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET) return;\n");
        if (g_entries) {
            /* SnC port: returns inside the chunk go through the entry table too (every return point is an
               entry), instead of a binary search over the return-point cases. A bitmask keeps exactly the old
               set of targets (the local return points): a blr anywhere else still unwinds to the callers /
               dispatcher as before, so where pending interrupts are taken does not change. */
            u32 words = (count + 31u) / 32u;
            fprintf(out, "    {\n        static const u32 snc_ret_bits[%u] = {", words);
            for (u32 w = 0; w < words; w++) {
                u32 bits = 0;
                for (u32 b = 0; b < 32u && w * 32u + b < count; b++)
                    if (cfg.return_targets[w * 32u + b]) bits |= 1u << b;
                fprintf(out, "%s0x%08Xu", w == 0 ? "" : (w % 8) ? "," : ",\n            ", bits);
            }
            fprintf(out, "};\n");
            fprintf(out, "        u32 o_ = ctx->pc - 0x%08Xu;\n", func_addr);
            fprintf(out, "        if (o_ < %uu && !(o_ & 3u) && ((snc_ret_bits[o_ >> 7] >> ((o_ >> 2) & 31u)) & 1u))\n",
                    count * 4u);
            fprintf(out, "            goto *snc_entry_lbl[snc_entry_idx[o_ >> 2]];\n");
            fprintf(out, "    }\n    return;\n");
        } else {
        fprintf(out, "    switch (ctx->pc) {\n");
        for (u32 i = 0; i < count; ++i) {
            if (cfg.return_targets[i]) {
                fprintf(out, "    case 0x%08Xu: goto label_%08X;\n",
                        insts[i].address, insts[i].address);
            }
        }
        fprintf(out, "    default: return;\n");
        fprintf(out, "    }\n");
        }
    }
    fprintf(out, "}\n\n");
    c_function_cfg_destroy(&cfg);
    g_ft_base = NULL; g_ft_count = 0; g_ft_s0 = g_ft_s1 = NULL; g_ft_blk = NULL;
    free(ft_s0); free(ft_s1); free(ft_blk);
    return true;
}
// dear lord this thing is huge