/* Audio output: the samples the DSP's audio DMA plays (AX mix, 16-bit stereo, stored right then left, big-endian)
   go to an SDL3 audio stream (window mode or SNC_AUDIO=1) and/or a WAV file (SNC_WAV=path). The stream is kept
   short (about 50 ms queued, at most 110 ms, audio_flush) so it does not build up latency. */
#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_AudioStream* g_stream;
static FILE* g_wav;
static u32 g_wav_frames, g_rate;
static s16 g_buf[2 * 1024];
static u32 g_n;
static bool g_init;

static void wav_header(u32 frames) {
    u8 h[44];
    u32 data = frames * 4;
    memcpy(h, "RIFF", 4);
    u32 v = 36 + data; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    u16 s = 1; memcpy(h + 20, &s, 2);
    s = 2; memcpy(h + 22, &s, 2);
    memcpy(h + 24, &g_rate, 4);
    v = g_rate * 4; memcpy(h + 28, &v, 4);
    s = 4; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
    fseek(g_wav, 0, SEEK_SET);
    fwrite(h, 1, 44, g_wav);
    fseek(g_wav, 0, SEEK_END);
}

static void wav_close(void) { if (g_wav) { wav_header(g_wav_frames); fclose(g_wav); g_wav = NULL; } }

/* THE OUTPUT DEVICE (user 2026-11-28: "Sound device should be selectable in the same screen as Game sound and music
   volume"; ui.c draws the row on the game's Sound Options): settings.c keeps its name (empty: the system's default) */
const char* settings_audio_device(void);
void settings_set_audio_device(const char* name);
static SDL_AudioDeviceID device_by_name(const char* name) {
    if (!name || !*name) return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int n = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n);
    SDL_AudioDeviceID r = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    for (int i = 0; ids && i < n; i++) { const char* nm = SDL_GetAudioDeviceName(ids[i]); if (nm && !strcmp(nm, name)) r = ids[i]; }
    SDL_free(ids);
    return r;
}
static void open_device(void) {
    if (g_stream) { SDL_DestroyAudioStream(g_stream); g_stream = NULL; }
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, (int)g_rate};
    SDL_AudioDeviceID id = device_by_name(settings_audio_device());
    g_stream = SDL_OpenAudioDeviceStream(id, &spec, NULL, NULL);
    if (!g_stream && id != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        fprintf(stderr, "SDL audio: %s: %s - the default device\n", settings_audio_device(), SDL_GetError());
        g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    }
    if (!g_stream) { fprintf(stderr, "SDL audio stream: %s\n", SDL_GetError()); return; }
    SDL_ResumeAudioStreamDevice(g_stream);
}
/* the choices: 0 "Default", then the playback devices (count with Default); a name into s */
int audio_device_count(void) {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) return 1;
    int n = 0; SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n); SDL_free(ids);
    return n + 1;
}
void audio_device_name(int k, char* s, size_t sz) {
    s[0] = 0;
    if (k <= 0) { snprintf(s, sz, "Default"); return; }
    int n = 0; SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n);
    if (ids && k - 1 < n) { const char* nm = SDL_GetAudioDeviceName(ids[k - 1]); if (nm) snprintf(s, sz, "%s", nm); }
    SDL_free(ids);
}
/* the chosen one's index (0: Default, or a saved device that is not there now) */
int audio_device_current(void) {
    const char* cur = settings_audio_device();
    if (!cur || !*cur) return 0;
    int n = audio_device_count();
    char nm[256];
    for (int k = 1; k < n; k++) { audio_device_name(k, nm, sizeof nm); if (!strcmp(nm, cur)) return k; }
    return 0;
}
/* choose one: saved, and the sound moves there now (the game's thread, as audio_flush) */
void audio_device_choose(int k) {
    char nm[256];
    if (k <= 0) nm[0] = 0; else audio_device_name(k, nm, sizeof nm);
    settings_set_audio_device(nm);
    fprintf(stderr, "audio: output %s\n", nm[0] ? nm : "(default)");
    if (g_init && SDL_WasInit(SDL_INIT_AUDIO)) open_device();
}
static void init(u32 rate) {
    g_init = true;
    g_rate = rate;
    const char* wav = getenv("SNC_WAV");
    if (wav && (g_wav = fopen(wav, "wb"))) { wav_header(0); atexit(wav_close); }
    bool want = getenv("SNC_AUDIO") || (getenv("SNC_GFX") && !strcmp(getenv("SNC_GFX"), "window"));
    if (!want) return;
    void wd_beat(int t); void wd_stage(int t, const char* s);
    wd_stage(0, "opening the audio device (SDL audio init)");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { fprintf(stderr, "SDL audio: %s\n", SDL_GetError()); return; }
    open_device();
    wd_stage(0, "running the game");
}

/* The game's audio clock (guest time) and the sound card's never run at exactly the same speed (the game is paced
   by the display). The queue is held near 50 ms by playing a little faster or slower (at most 0.5%: not audible)
   instead of throwing a block away every time it passed 150 ms (each was an audible pop). Past 110 ms (after a
   stall, faster-than-real-time frames) new blocks are dropped until it is back under: the rate alone would take
   a minute to drain that, and the sound lagged behind the picture meanwhile. */
static int g_q_ms = 50;                         /* the queue's aim (net.c: 110 ms in online sessions) */
static int g_q_base = 50;                       /* ... as set; g_q_ms grows from it after near-underruns */
void audio_set_queue_ms(int ms) { g_q_base = g_q_ms = ms < 30 ? 30 : ms > 250 ? 250 : ms; }
/* The game thread can stop for 20-50 ms now and then (a loading burst, the OS waking the pacing sleep late, the
   driver blocking a present): with 50 ms queued that nearly empties the queue, and a dry queue is a gap - a pop.
   So the aim adapts: when the queue is found under 10 ms, it grows by 10 ms (up to 100 ms, or the set value if
   larger); after a minute without that it goes back down 5 ms at a time to the set value (2026-11-23). */
static void adapt(int q, int bps) {
    static u64 since, low_at;
    u64 now = SDL_GetTicksNS();
    if (!since) since = now;
    if (now - since < 2000000000ull) return;                      /* (the first seconds: the queue fills) */
    int cap = g_q_base > 100 ? g_q_base : 100;
    if (q < bps * 10 / 1000) {
        if (g_q_ms < cap) g_q_ms = g_q_ms + 10 < cap ? g_q_ms + 10 : cap;
        low_at = now;
    } else if (g_q_ms > g_q_base && now - low_at > 60000000000ull) {
        g_q_ms = g_q_ms - 5 > g_q_base ? g_q_ms - 5 : g_q_base;
        low_at = now;
    }
}
/* (tests: vi.c SNC_SPIKELOG) the queue now and its aim, in ms (-1: no device) */
void audio_stat(int* queued_ms, int* aim_ms) {
    *aim_ms = g_q_ms;
    *queued_ms = g_stream && g_rate ? SDL_GetAudioStreamQueued(g_stream) * 1000 / (int)(g_rate * 4) : -1;
}
static void flush_now(void);
void audio_flush(void) {
    extern int g_tl_on; void tl_ev(const char*, u32);                   /* (tests: lagtest.c) */
    if (g_tl_on > 0) tl_ev("aud0", g_n);
    flush_now();
    if (g_tl_on > 0) tl_ev("aud1", g_n);
}
static void flush_now(void) {
    if (!g_n) return;
    if (g_wav) { fwrite(g_buf, 4, g_n, g_wav); g_wav_frames += g_n; }   /* (the generated samples, before any trim) */
    if (g_stream) {
        const int bps = (int)(g_rate * 4), q = SDL_GetAudioStreamQueued(g_stream);
        {   /* SNC_AUDIOLOG=1 (tests): the queue ran dry (an underrun: a gap) or is past the drop limit */
            static int log = -1;
            if (log < 0) log = getenv("SNC_AUDIOLOG") != NULL;
            if (log && (q < bps * 10 / 1000 || q >= bps * (g_q_ms + 60) / 1000))
                fprintf(stderr, "audiolog: %s at guest %.3f s host %.3f s, queue %d bytes, aim %d ms%c",
                        q == 0 ? "UNDERRUN" : q < bps * 10 / 1000 ? "LOW" : q >= bps * (g_q_ms + 160) / 1000 ? "DROP" : "TRIM",
                        (double)g_m.cycles / CPU_HZ, SDL_GetTicksNS() / 1e9, q, g_q_ms, 10);
        }
        adapt(q, bps);
        {   static int log = -1; static u64 t0, fr; static double g0;
            if (log < 0) log = getenv("SNC_AUDIOLOG") != NULL;
            fr += g_n;
            u64 now = SDL_GetTicksNS();
            if (!t0) { t0 = now; g0 = (double)g_m.cycles / CPU_HZ; fr = 0; }
            else if (log && now - t0 >= 1000000000ull) {
                double g = (double)g_m.cycles / CPU_HZ;
                fprintf(stderr, "audiolog: RATE %u Hz: %llu frames made in %.3f host s / %.3f guest s, queue %d ms%c", g_rate,
                        (unsigned long long)fr, (now - t0) / 1e9, g - g0, q * 1000 / bps, 10);
                t0 = now; g0 = g; fr = 0;
            }
        }
        /* too much queued (the game caught up after a stall, or ran faster than real time): the excess is cut out of
           this block with a short crossfade (was: the whole block dropped - an audible pop at each splice) */
        const int lim = bps * (g_q_ms + 60) / 1000;
        u32 n = g_n;
        if (q >= lim) {
            const u32 F = 96;                                      /* crossfade, 3 ms at 32 kHz */
            u32 want = (u32)(q - bps * g_q_ms / 1000) / 4u;      /* frames over the aim */
            u32 D = n > F + 32 ? (want < n - F - 32 ? want : n - F - 32) : 0;
            if (D) {
                static s16 out[2 * 1024];
                u32 m = n - D, s0 = (m - F) / 2;
                for (u32 i = 0; i < m; i++) {
                    for (int c = 0; c < 2; c++) {
                        s32 v;
                        if (i < s0) v = g_buf[2 * i + c];
                        else if (i < s0 + F) {
                            s32 a = g_buf[2 * i + c], b = g_buf[2 * (i + D) + c], t = (s32)(i - s0);
                            v = (a * ((s32)F - t) + b * t) / (s32)F;
                        } else v = g_buf[2 * (i + D) + c];
                        out[2 * i + c] = (s16)v;
                    }
                }
                memcpy(g_buf, out, (size_t)m * 4);
                n = m;
            }
        }
        if (q < lim + bps * 100 / 1000) {                       /* (far past it, after a long stall: as before) */
            SDL_PutAudioStreamData(g_stream, g_buf, (int)(n * 4));
            static float ratio = 1.0f;
            const float aim = (float)bps * (float)g_q_ms / 1000.0f;
            float want = 1.0f + 0.005f * ((float)q - aim) / aim;
            want = want < 0.995f ? 0.995f : want > 1.005f ? 1.005f : want;
            if (want > ratio + 0.0005f || want < ratio - 0.0005f) { ratio = want; SDL_SetAudioStreamFrequencyRatio(g_stream, ratio); }
        }
    }
    g_n = 0;
}

/* one 32-byte DMA block: 8 stereo samples, big-endian, right then left */
void audio_block(const u8* p, u32 rate) {
    { bool net_rerunning(void); if (net_rerunning()) return; }   /* netplay re-run ticks: heard already */
    if (!g_init) init(rate);
    if (rate != g_rate) {
        if (getenv("SNC_AUDIOLOG")) fprintf(stderr, "audiolog: RATE CHANGE %u -> %u Hz at guest %.3f s%c", g_rate, rate,
                                            (double)g_m.cycles / CPU_HZ, 10);
        audio_flush();
        g_rate = rate;
        if (g_stream) { SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, (int)rate}; SDL_SetAudioStreamFormat(g_stream, &spec, NULL); }
    }
    if (!g_stream && !g_wav) return;
    for (int i = 0; i < 8; i++) {
        s16 r = (s16)((p[4 * i] << 8) | p[4 * i + 1]);
        s16 l = (s16)((p[4 * i + 2] << 8) | p[4 * i + 3]);
        g_buf[2 * g_n] = l;
        g_buf[2 * g_n + 1] = r;
        g_n++;
    }
    if (g_n >= 1000) audio_flush();
}
