/* AX audio microcode HLE (the game's DSP program, hash 0x3DAF59B9: GC AX with low-pass filter), ported from
   Dolphin's DSPHLE (UCodes/AX.cpp, AXVoice.h, AXStructs.h, DSP/DSPAccelerator.cpp; GPL-2+).
   A command list mixes all running voices (parameter blocks in RAM, sample data in ARAM) into 9 buses of
   5 ms x 32 samples, and writes the main left / right mix to RAM, where the audio DMA plays it.
   Resampling as Dolphin: 4-tap polyphase for source type 0 when the DSP coefficient table is loaded
   (SNC_DSP_COEF=path, default sys/dsp_coef.bin: Dolphin's free replacement Sys/GC/dsp_coef.bin, 0x800 BE s16),
   else linear; type 2 = nearest. */
#include "machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static s16 g_coef[0x800];
static int g_have_coef = -1;

static void load_coef(void) {
    g_have_coef = 0;
    const char* path = getenv("SNC_DSP_COEF");
    if (!path) path = "sys/dsp_coef.bin";
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "ax: no %s, linear resampling\n", path); return; }
    u8 raw[0x1000];
    if (fread(raw, 1, sizeof raw, f) == sizeof raw && fgetc(f) == EOF) {
        for (int i = 0; i < 0x800; i++) g_coef[i] = (s16)(raw[2 * i] << 8 | raw[2 * i + 1]);
        g_have_coef = 1;
    } else fprintf(stderr, "ax: %s is not a 4096-byte coefficient table, linear resampling\n", path);
    fclose(f);
}

#define SPF 160                      /* samples per 5 ms frame at 32 kHz */

/* parameter block: u16 words (AXStructs.h AXPB, GC, with LPF) */
enum {
    PB_NEXT_HI = 0, PB_NEXT_LO = 1, PB_SRC_TYPE = 4, PB_COEF_SELECT = 5, PB_MIXER_CONTROL = 6, PB_RUNNING = 7,
    PB_IS_STREAM = 8, PB_MIXER = 9,                 /* 9 x {volume, delta}: mL mR aL aR bL bR bS mS aS */
    PB_UPD_NUM = 34, PB_UPD_HI = 39, PB_UPD_LO = 40,
    PB_DPOP = 41,                                   /* mL aL bL mR aR bR mS aS bS */
    PB_VOL = 50, PB_VOL_DELTA = 51,
    PB_LOOPING = 55, PB_FORMAT = 56, PB_LOOP_HI = 57, PB_LOOP_LO = 58, PB_END_HI = 59, PB_END_LO = 60,
    PB_CUR_HI = 61, PB_CUR_LO = 62, PB_COEFS = 63, PB_GAIN = 79, PB_PRED_SCALE = 80, PB_YN1 = 81, PB_YN2 = 82,
    PB_RATIO_HI = 83, PB_RATIO_LO = 84, PB_FRAC = 85, PB_LAST = 86,
    PB_LOOP_PS = 90, PB_LOOP_YN1 = 91, PB_LOOP_YN2 = 92,
    PB_LPF_ON = 93, PB_LPF_YN1 = 94, PB_LPF_A0 = 95, PB_LPF_B0 = 96, PB_LOOP_COUNTER = 97,
    PB_WORDS = 122,
};

static int bus[9][SPF];              /* main L R S, auxA L R S, auxB L R S */
#define MAIN_L bus[0]
#define MAIN_R bus[1]
#define MAIN_S bus[2]
static u16 cmdlist[0x2000];
/* COMPRESSOR (command 0x12): frames left of the release - DSP state carried between command lists. Not in the
   savestate file (its format stays); netplay keeps it as port state (ax_port, net.c). */
static u32 comp_pos;

u8* dsp_aram(void);

static u16 rd16(u32 a) { const u8* p = ram_at(a); return (u16)((p[0] << 8) | p[1]); }
static void wr16(u32 a, u16 v) { u8* p = ram_at(a); p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static s32 rd32s(u32 a) { const u8* p = ram_at(a); return (s32)(((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]); }
static void wr32(u32 a, u32 v) { u8* p = ram_at(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static s16 clamp16(s64 v) { return (s16)(v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v); }
static u32 hilo(const u16* pb, int hi) { return ((u32)pb[hi] << 16) | pb[hi + 1]; }

/* ---- accelerator (DSPAccelerator.cpp) ---- */
typedef struct {
    u32 start, end, cur;
    u16 fmt;
    s16 gain, yn1, yn2;
    u16 ps;
    bool stopped;
    u16* pb;
    const u8* aram;                                  /* dsp_aram(), fetched once per voice (was a call per byte) */
} Acc;

#define aram_rd(a_) (a->aram[(a_) & 0xFFFFFF])

static inline u16 acc_current(Acc* a) {
    switch (a->fmt & 3) {
    case 0: { u16 v = aram_rd(a->cur >> 1); return (a->cur & 1) ? (v & 0xF) : (v >> 4); }
    case 1: return aram_rd(a->cur);
    case 2: return (u16)((aram_rd(a->cur * 2) << 8) | aram_rd(a->cur * 2 + 1));
    default: return 0;
    }
}

static void acc_end(Acc* a) {                       /* HLEAccelerator::OnSampleReadEndException */
    u16* pb = a->pb;
    if (pb[PB_LOOPING]) {
        a->ps = pb[PB_LOOP_PS] & 0x7F;
        if (pb[PB_IS_STREAM] != 1) { a->yn1 = (s16)pb[PB_LOOP_YN1]; a->yn2 = (s16)pb[PB_LOOP_YN2]; }
        else pb[PB_LOOP_COUNTER]++;
        a->stopped = false;                          /* SetYn2 clears m_reads_stopped */
    } else {
        pb[PB_RUNNING] = 0;
    }
}

static inline __attribute__((always_inline)) u16 acc_sample(Acc* a, const s16* coefs) {
    if (a->stopped) return 0;
    u16 val = 0;
    u8 step = 0;
    s16 raw = (s16)acc_current(a);
    int ci = (a->ps >> 4) & 7;
    s32 c1 = coefs[ci * 2], c2 = coefs[ci * 2 + 1];
    u32 decode = (a->fmt >> 2) & 3;
    if (decode == 0) {                               /* ADPCM */
        raw &= 0xF;
        int scale = 1 << (a->ps & 0xF);
        if (raw >= 8) raw -= 16;
        s32 v32 = scale * raw + ((0x400 + c1 * a->yn1 + c2 * a->yn2) >> 11);
        val = (u16)clamp16(v32);
        step = 2;
        a->yn2 = a->yn1; a->yn1 = (s16)val;
        a->cur += 1;
        if ((a->end & 0xF) == 0 && a->cur == a->end) a->cur = a->start + 1;
        else if ((a->end & 0xF) == 1 && a->cur == a->end - 1) a->cur = a->start;
        else if ((a->cur & 15) == 0) { a->ps = aram_rd((a->cur & ~15u) >> 1); a->cur += 2; step += 2; }
    } else {                                         /* PCM */
        u32 gs = ((a->fmt >> 4) & 3) == 0 ? 11 : ((a->fmt >> 4) & 3) == 1 ? 0 : 16;
        s32 v32 = (((s32)a->gain * raw) >> gs) + ((c1 * a->yn1) >> gs) + ((c2 * a->yn2) >> gs);
        val = (u16)(s16)v32;
        a->yn2 = a->yn1; a->yn1 = (s16)val;
        step = 2;
        if (decode != 1) a->cur += 1;
    }
    if (a->cur == a->end + step - 1) {
        a->cur = a->start;
        a->stopped = true;
        acc_end(a);
    }
    a->cur &= 0xBFFFFFFFu;
    return val;
}

/* ---- one voice for one millisecond (AXVoice.h ProcessVoice) ---- */
static void mix_add(int* out, const s16* in, u32 n, u16* vol, u16* delta, u16* dpop, bool ramp) {
    u16 v = *vol, d = ramp ? *delta : 0;
    for (u32 i = 0; i < n; i++) {
        s64 s = ((s64)in[i] * v) >> 15;
        s16 s16v = clamp16((s32)s);
        out[i] += s16v;
        v += d;
        *dpop = (u16)s16v;
    }
    *vol = v;
}

static u64 st_ax_pbs, st_ax_voices, st_ax_calls, st_ax_ns;
static u32 g_cur_pb;   /* (SNC_VOICESTART) the guest address of the block being mixed */
static void process_voice(u16* pb, int ms, u32 mctrl) {
    if (pb[PB_RUNNING] != 1) return;
    st_ax_voices++;
    {   /* (tests) SNC_VOICESTART=1: every voice that starts (not running in the last list, or new sample data): its
           sample's start / end in ARAM - which clip played */
        static int on = -1; static u32 seen_pb[256]; static u32 seen_end[256]; static u64 seen_list[256];
        extern u64 g_ax_lists;
        if (on < 0) on = getenv("SNC_VOICESTART") != NULL;
        if (on) {
            const u32 st = hilo(pb, PB_CUR_HI) & 0x3FFFFFFF, en = hilo(pb, PB_END_HI) & 0x3FFFFFFF;
            int k = -1, fr = -1;
            for (int i = 0; i < 256; i++) { if (seen_pb[i] == g_cur_pb) { k = i; break; } if (fr < 0 && !seen_pb[i]) fr = i; }
            const bool fresh = k < 0 || seen_list[k] + 1 < g_ax_lists || seen_end[k] != en;
            if (k < 0) k = fr >= 0 ? fr : 0;
            if (fresh) fprintf(stderr, "voicestart: field %llu pb %08X sample %08X-%08X (%u samples) ratio %08X format %X%c", (unsigned long long)vi_fields(), g_cur_pb, st, en,
                               (en - st) * 14 / 16, hilo(pb, PB_RATIO_HI), pb[PB_FORMAT], 10);
            if (fresh && pb[PB_FORMAT] == 0x0A) {        /* (PCM16: the first bytes in ARAM, to check their order) */
                const u8* ar = dsp_aram(); u32 b0 = (st * 2) & 0xFFFFFF;
                fprintf(stderr, "voicestart:   pcm16 bytes %02X %02X %02X %02X %02X %02X %02X %02X%c", ar[b0], ar[b0+1], ar[b0+2], ar[b0+3], ar[b0+4], ar[b0+5], ar[b0+6], ar[b0+7], 10);
            }
            seen_pb[k] = g_cur_pb; seen_end[k] = en; seen_list[k] = g_ax_lists;
        }
    }
    {   /* (tests) SNC_LOOPLOG=n: every n lists (200 = 1 s), each running LOOPING voice: its loop start (which sound),
           pitch ratio, volume and main mix L/R - to compare engine / skid sounds between refresh rates */
        static int ll = -1; extern u64 g_ax_lists;
        if (ll < 0) { const char* e = getenv("SNC_LOOPLOG"); ll = e ? (atoi(e) > 0 ? atoi(e) : 20) : 0; }
        if (ll && pb[PB_LOOPING] && g_ax_lists % (u64)ll == 0)
            fprintf(stderr, "looplog: list %llu pb %08X loop %08X ratio %08X vol %04X mix %04X %04X%c", (unsigned long long)g_ax_lists, g_cur_pb,
                    hilo(pb, PB_LOOP_HI) & 0x3FFFFFFF, hilo(pb, PB_RATIO_HI), pb[PB_VOL], pb[PB_MIXER], pb[PB_MIXER + 2], 10);
    }
    s16 samples[32];
    Acc a = {0};
    a.pb = pb;
    a.aram = dsp_aram();
    a.start = hilo(pb, PB_LOOP_HI) & 0x3FFFFFFF;
    a.end = hilo(pb, PB_END_HI) & 0x3FFFFFFF;
    a.cur = hilo(pb, PB_CUR_HI) & 0xBFFFFFFF;
    a.fmt = pb[PB_FORMAT];
    a.yn1 = (s16)pb[PB_YN1]; a.yn2 = (s16)pb[PB_YN2];
    a.gain = (s16)pb[PB_GAIN];
    a.ps = pb[PB_PRED_SCALE] & 0x7F;
    const s16* coefs = (const s16*)&pb[PB_COEFS];
    /* resample: polyphase (type 0 with the coefficient table), linear, or nearest (type 2) */
    u32 pos = pb[PB_FRAC], ratio = hilo(pb, PB_RATIO_HI);
    s16* last = (s16*)&pb[PB_LAST];
    if (g_have_coef < 0) load_coef();
    if (pb[PB_SRC_TYPE] == 0 && g_have_coef) {
        const s16* cs = g_coef + (pb[PB_COEF_SELECT] & 3) * 0x200;
        s16 t[4];
        u32 idx = 0;
        for (int k = 0; k < 4; k++) t[idx++ & 3] = last[k];
        for (int i = 0; i < 32; i++) {
            pos += ratio;
            while (pos >= 0x10000) { t[idx++ & 3] = (s16)acc_sample(&a, coefs); pos -= 0x10000; }
            const s16* c = &cs[((pos & 0xFFFF) >> 9) << 2];
            s64 t0 = t[idx++ & 3], t1 = t[idx++ & 3], t2 = t[idx++ & 3], t3 = t[idx++ & 3];
            samples[i] = clamp16((s32)((t0 * c[0] + t1 * c[1] + t2 * c[2] + t3 * c[3]) >> 15));
        }
        last[3] = t[--idx & 3]; last[2] = t[--idx & 3]; last[1] = t[--idx & 3]; last[0] = t[--idx & 3];
    } else if (pb[PB_SRC_TYPE] == 2) {
        for (int i = 0; i < 32; i++) samples[i] = (s16)acc_sample(&a, coefs);
        memcpy(last, samples + 28, 8);
    } else {
        s16 t[4];
        u32 idx = 0;
        for (int k = 0; k < 4; k++) t[idx++ & 3] = last[k];
        for (int i = 0; i < 32; i++) {
            pos += ratio;
            while (pos >= 0x10000) { t[idx++ & 3] = (s16)acc_sample(&a, coefs); pos -= 0x10000; }
            u16 frac = (u16)(pos & 0xFFFF), inv = (u16)(-frac);
            if (frac) {
                s32 s0 = t[idx++ & 3], s1 = t[idx++ & 3];
                samples[i] = (s16)((s0 * inv + s1 * frac) >> 16);
                idx += 2;
            } else {
                samples[i] = t[idx++ & 3];
                idx += 3;
            }
        }
        last[3] = t[--idx & 3]; last[2] = t[--idx & 3]; last[1] = t[--idx & 3]; last[0] = t[--idx & 3];
    }
    pb[PB_FRAC] = (u16)(pos & 0xFFFF);
    pb[PB_CUR_HI] = (u16)(a.cur >> 16); pb[PB_CUR_LO] = (u16)a.cur;
    pb[PB_YN1] = (u16)a.yn1; pb[PB_YN2] = (u16)a.yn2; pb[PB_PRED_SCALE] = a.ps;
    for (int i = 0; i < 32; i++) {
        s32 v = ((s32)samples[i] * (s16)pb[PB_VOL]) >> 15;
        samples[i] = clamp16(v);
        pb[PB_VOL] = (u16)(pb[PB_VOL] + pb[PB_VOL_DELTA]);
    }
    if (pb[PB_LPF_ON]) {
        s16 yn1 = (s16)pb[PB_LPF_YN1];
        for (int i = 0; i < 32; i++) {
            yn1 = samples[i] = clamp16(((s32)pb[PB_LPF_A0] * samples[i] + (s32)(s16)pb[PB_LPF_B0] * yn1) >> 15);
        }
        pb[PB_LPF_YN1] = (u16)yn1;
    }
    /* mixer order in the PB: mL mR aL aR bL bR bS mS aS; dpop: mL aL bL mR aR bR mS aS bS; buses: mL mR mS aL aR aS bL bR bS */
    static const int mix_pb[9] = {0, 1, 7, 2, 3, 8, 4, 5, 6};       /* bus -> PB mixer slot */
    static const int dpop_pb[9] = {0, 3, 6, 1, 4, 7, 2, 5, 8};      /* bus -> PB dpop slot */
    for (int b = 0; b < 9; b++) {
        if (!(mctrl & (1u << (2 * b)))) continue;
        u16* vd = &pb[PB_MIXER + 2 * mix_pb[b]];
        mix_add(bus[b] + ms * 32, samples, 32, &vd[0], &vd[1], &pb[PB_DPOP + dpop_pb[b]], (mctrl >> (2 * b + 1)) & 1);
    }
}

static u32 mixer_control(u16 m) {           /* ConvertMixerControl (non-0x4E8A8B21 ucodes) */
    u32 r = 0;
    if (m & 0x0001) r |= 1u << 0;            /* MAIN_L */
    if (m & 0x0002) r |= 1u << 2;            /* MAIN_R */
    if (m & 0x0004) r |= 1u << 4;            /* MAIN_S */
    if (m & 0x0008) r |= (1u << 1) | (1u << 3) | (1u << 5);
    if (m & 0x0010) r |= 1u << 6;            /* AUXA_L */
    if (m & 0x0020) r |= 1u << 8;            /* AUXA_R */
    if (m & 0x0040) r |= (1u << 7) | (1u << 9);
    if (m & 0x0080) r |= 1u << 10;           /* AUXA_S */
    if (m & 0x0100) r |= 1u << 11;
    if (m & 0x0200) r |= 1u << 12;           /* AUXB_L */
    if (m & 0x0400) r |= 1u << 14;           /* AUXB_R */
    if (m & 0x0800) r |= (1u << 13) | (1u << 15);
    if (m & 0x1000) r |= 1u << 16;           /* AUXB_S */
    if (m & 0x2000) r |= 1u << 17;
    return r;
}

static void process_pb_list(u32 addr) {
    u16 pb[PB_WORDS];
    int guard = 0;
    while (addr && guard++ < 256) {
        /* the block and its updates by direct big-endian copies (a call per word was most of the list's time) */
        const u8* src = ram_at(addr);
        g_cur_pb = addr;
        for (int i = 0; i < PB_WORDS; i++) pb[i] = (u16)(src[2 * i] << 8 | src[2 * i + 1]);
        st_ax_pbs++;
        u32 upd = hilo(pb, PB_UPD_HI);
        u16 updates[64];
        u32 nupd = 0;
        for (int ms = 0; ms < 5; ms++) nupd += pb[PB_UPD_NUM + ms];
        if (nupd) { const u8* us = ram_at(upd); for (int i = 0; i < 64; i++) updates[i] = (u16)(us[2 * i] << 8 | us[2 * i + 1]); }
        u32 mctrl = mixer_control(pb[PB_MIXER_CONTROL]);
        for (int ms = 0; ms < 5; ms++) {
            u32 start = 0;
            for (int i = 0; i < ms; i++) start += pb[PB_UPD_NUM + i];
            u32 cnt = pb[PB_UPD_NUM + ms];
            if (start < 32 && cnt <= 32 - start)
                for (u32 i = start; i < start + cnt; i++) {
                    u16 off = updates[2 * i], val = updates[2 * i + 1];
                    if (off < PB_WORDS) pb[off] = val;
                }
            mctrl = mixer_control(pb[PB_MIXER_CONTROL]);
            process_voice(pb, ms, mctrl);
        }
        u8* dst = ram_at(addr);
        for (int i = 0; i < PB_WORDS; i++) { dst[2 * i] = (u8)(pb[i] >> 8); dst[2 * i + 1] = (u8)pb[i]; }
        addr = hilo(pb, PB_NEXT_HI);
    }
}

static void copy_cmdlist(u32 addr, u32 size) {
    if (size > 0x2000) size = 0x2000;
    for (u32 i = 0; i < size; i++) cmdlist[i] = rd16(addr + 2 * i);
}

#include <SDL3/SDL_timer.h>
void ax_stat_report(void) {
    if (st_ax_calls) fprintf(stderr, "AX: %llu command lists, %.2f s, %llu parameter blocks, %llu voice-ms running%c",
                             (unsigned long long)st_ax_calls, st_ax_ns / 1e9, (unsigned long long)st_ax_pbs, (unsigned long long)st_ax_voices, 10);
}
static void ax_command_list_body(u32 addr, u16 size);
void ax_command_list(u32 addr, u16 size) {
    static int on = -1, vl = -1;
    if (on < 0) { on = getenv("SNC_AXSTAT") != NULL; if (on) atexit(ax_stat_report); }
    if (vl < 0) { const char* e = getenv("SNC_VOICELOG"); vl = e ? (atoi(e) > 1 ? atoi(e) : 200) : 0; }   /* (=n: every n lists) */
    if (vl) {   /* (tests) SNC_VOICELOG: each second of sound (200 lists), the parameter blocks mixed and the voices running */
        static u64 n, pb0, v0, mix;
        u64 t = SDL_GetTicksNS();
        ax_command_list_body(addr, size);
        mix += SDL_GetTicksNS() - t;
        if (++n % (u64)vl == 0) {
            fprintf(stderr, "voicelog: list %llu field %llu: %.1f blocks, %.1f running a list, mixing %.3f ms a list%c", (unsigned long long)n, (unsigned long long)vi_fields(),
                    (st_ax_pbs - pb0) / (double)vl, (st_ax_voices - v0) / (double)vl, mix / 1e6 / vl, 10);
            pb0 = st_ax_pbs; v0 = st_ax_voices; mix = 0;
        }
        return;
    }
    if (!on) { ax_command_list_body(addr, size); return; }
    u64 t0 = SDL_GetTicksNS();
    ax_command_list_body(addr, size);
    st_ax_ns += SDL_GetTicksNS() - t0;
    st_ax_calls++;
}
u64 g_ax_lists;   /* (SNC_VOICESTART) command lists mixed */
static void ax_command_list_body(u32 addr, u16 size) {
    g_ax_lists++;
    copy_cmdlist(addr, size);
    u32 i = 0, pb_addr = 0;
    for (int guard = 0; guard < 4096; guard++) {
        u16 cmd = cmdlist[i++ & 0x1FFF];
        #define NEXT32() (i += 2, ((u32)cmdlist[(i - 2) & 0x1FFF] << 16) | cmdlist[(i - 1) & 0x1FFF])
        switch (cmd) {
        case 0x00: {                                          /* SETUP: initial bus values */
            u32 a = NEXT32();
            for (int b = 0; b < 9; b++) {
                s32 v = (s32)(((u32)rd16(a + 6 * b) << 16) | rd16(a + 6 * b + 2));
                s16 delta = (s16)rd16(a + 6 * b + 4);
                for (int j = 0; j < SPF; j++) bus[b][j] = v ? v + j * delta : 0;
            }
            break;
        }
        case 0x01: {                                          /* DL_AND_VOL_MIX */
            u32 a = NEXT32();
            u16 vols[3] = {cmdlist[i & 0x1FFF], cmdlist[(i + 1) & 0x1FFF], cmdlist[(i + 2) & 0x1FFF]};
            i += 3;
            for (int g = 0; g < 3; g++) {                     /* as Dolphin: each group reads the same block */
                u32 p = a;
                for (int b = 0; b < 3; b++)
                    for (int k = 0; k < SPF; k++) {
                        s64 s = (s64)rd32s(p) * vols[g];
                        bus[g * 3 + b][k] += (s32)(s >> 15);
                        p += 4;
                    }
            }
            break;
        }
        case 0x02: pb_addr = NEXT32(); break;                 /* PB_ADDR */
        case 0x03: process_pb_list(pb_addr); break;           /* PROCESS */
        case 0x04: case 0x05: {                               /* MIX_AUXA / MIX_AUXB */
            u32 w = NEXT32(), r = NEXT32();
            int base = cmd == 0x04 ? 3 : 6;
            for (int b = 0; b < 3; b++)
                for (int k = 0; k < SPF; k++, w += 4) wr32(w, (u32)bus[base + b][k]);
            for (int b = 0; b < 3; b++)
                for (int k = 0; k < SPF; k++, r += 4) bus[b][k] += rd32s(r);
            break;
        }
        case 0x06: {                                          /* UPLOAD_LRS */
            u32 a = NEXT32();
            for (int b = 0; b < 3; b++)
                for (int k = 0; k < SPF; k++, a += 4) wr32(a, (u32)bus[b][k]);
            break;
        }
        case 0x07: {                                          /* SET_LR */
            u32 a = NEXT32();
            for (int k = 0; k < SPF; k++, a += 4) { int s = rd32s(a); MAIN_L[k] = s; MAIN_R[k] = s; MAIN_S[k] = 0; }
            break;
        }
        case 0x08: i += 10; break;
        case 0x09: {                                          /* MIX_AUXB_NOWRITE */
            u32 r = NEXT32();
            for (int b = 0; b < 3; b++)
                for (int k = 0; k < SPF; k++, r += 4) bus[b][k] += rd32s(r);
            break;
        }
        case 0x0A: case 0x0B: case 0x0C: break;
        case 0x0D: {                                          /* MORE */
            u32 a = NEXT32();
            u16 sz = cmdlist[i & 0x1FFF];
            copy_cmdlist(a, sz);
            i = 0;
            break;
        }
        case 0x0E: {                                          /* OUTPUT: surround (ints), then L/R s16 pairs */
            u32 surround = NEXT32(), lr = NEXT32();
            for (int k = 0; k < SPF; k++, surround += 4) wr32(surround, (u32)MAIN_S[k]);
            for (int k = 0; k < SPF; k++) {
                wr16(lr + 4 * k, (u16)clamp16(MAIN_R[k]));
                wr16(lr + 4 * k + 2, (u16)clamp16(MAIN_L[k]));
            }
            break;
        }
        case 0x0F: return;                                    /* END */
        case 0x10: {                                          /* MIX_AUXB_LR */
            u32 ul = NEXT32(), dl = NEXT32();
            for (int k = 0; k < SPF; k++, ul += 4) wr32(ul, (u32)bus[6][k]);
            for (int k = 0; k < SPF; k++, ul += 4) wr32(ul, (u32)bus[7][k]);
            for (int k = 0; k < SPF; k++, dl += 4) { int s = rd32s(dl); bus[6][k] = s; MAIN_L[k] += s; }
            for (int k = 0; k < SPF; k++, dl += 4) { int s = rd32s(dl); bus[7][k] = s; MAIN_R[k] += s; }
            break;
        }
        case 0x11: {                                          /* SET_OPPOSITE_LR */
            u32 a = NEXT32();
            for (int k = 0; k < SPF; k++, a += 4) { int s = rd32s(a); MAIN_L[k] = -s; MAIN_R[k] = s; MAIN_S[k] = 0; }
            break;
        }
        case 0x12: {                                          /* COMPRESSOR */
            u16 threshold = cmdlist[i & 0x1FFF], frames = cmdlist[(i + 1) & 0x1FFF];
            i += 2;
            u32 table = NEXT32();
            bool trig = false;
            for (int k = 0; k < SPF; k++)
                if (abs(MAIN_L[k]) > (int)threshold || abs(MAIN_R[k]) > (int)threshold) { trig = true; break; }
            u32 off;
            if (trig) { off = comp_pos * SPF * 2; comp_pos = frames; }
            else if (comp_pos) { comp_pos--; off = (11 + comp_pos) * SPF * 2; }
            else break;
            for (int k = 0; k < SPF; k++) {
                u16 coef = rd16(table + off + 2 * k);
                MAIN_L[k] = (int)(((s64)MAIN_L[k] * coef) >> 15);
                MAIN_R[k] = (int)(((s64)MAIN_R[k] * coef) >> 15);
            }
            break;
        }
        case 0x13: {                                          /* SEND_AUX_AND_MIX */
            u32 up_a = NEXT32(), up_bs = NEXT32();
            u32 dl[4];
            for (int k = 0; k < 4; k++) dl[k] = NEXT32();
            for (int b = 3; b < 6; b++)
                for (int k = 0; k < SPF; k++, up_a += 4) wr32(up_a, (u32)bus[b][k]);
            for (int k = 0; k < SPF; k++, up_bs += 4) wr32(up_bs, (u32)bus[8][k]);
            static const int dst[4] = {0, 1, 6, 7};
            for (int t = 0; t < 4; t++)
                for (int k = 0; k < SPF; k++, dl[t] += 4) bus[dst[t]][k] += rd32s(dl[t]);
            break;
        }
        default: return;
        }
        #undef NEXT32
    }
}

#include "snap.h"
void ax_snap(Snap* s) { SNAP(s, bus); }

/* netplay (net.c): DSP state outside the savestate */
void ax_port(void (*add)(void*, size_t)) { add(&comp_pos, sizeof comp_pos); }
