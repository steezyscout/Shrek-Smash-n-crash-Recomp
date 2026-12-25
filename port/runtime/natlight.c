/* NATIVE RENDERER, stage 1, part 1: RenderWare's per-object lighting callback 0x80127D9C in C
   (shrek_collision_tools/docs/NATIVE_RENDERER_PLAN.md, "Stage 1 findings").

   0x80127D9C(atomic r3, accumulator r4) - the default atomic pipeline's lighting callback (also used by the skin /
   MatFX pipes): clears the accumulator, then, for a lit geometry in a world, applies the world's global lights
   (0x80128CC0: directional -> a GX light object, ambient -> summed into the accumulator), bumps the world's light
   counter, and applies every point light of the world sectors the atomic touches whose radius reaches its world
   bounding sphere (0x80128EDC), each light once (stamp light+60 = counter). Ambient sums are clamped to 1.
   Each applied light is written into the GX light object table (0x8036F1A8 + slot * 64, the same fields the GX
   library's GXInitLight* functions set) and loaded with the XF write GXLoadLightObjImm makes (16 words at
   0x600 + slot * 16 through the write-gather pipe), so the GX stream and the RAM are what the guest code makes.
   The float steps are the guest's (single precision, its order; fmadds as a double fma rounded to single, as the
   port's float helpers do).

   Not handled here (the guest function runs instead, decided before any write): spot lights (types 129 / 130: the
   cone angle function 0x80119DB8 is not ported), lights with the attenuation plugin data set, a dirty frame
   hierarchy (light or atomic), a morphing atomic or a stale world bounding sphere, more than 8 lights.

   SNC_NATLIGHT=0: off. SNC_NATLIGHT=verify: native into RAM (no stream), results kept, RAM restored, the guest
   function runs (this hook declines inside it), then the accumulator, the used light objects, the light stamps and
   the counter are compared. */
#include "machine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snc_fma.h"

void m_call_guest(CPUState* c, u32 func);
void snc_gx_gather8(CPUState* c, u32 v);
void snc_gx_gather32(CPUState* c, u32 v);

#define R13 0x803F58A0u
#define LIGHT_TAB 0x8036F1A8u
#define VIEW_MAT 0x8036EF34u
#define GUEST_RET 0x80000104u

static int g_mode = -1;                                       /* 0 off, 1 on, 2 verify */
static bool g_inside;
static u64 st_calls, st_native, st_declined, st_vcmp, st_vbad, st_lights;

static inline u8* P(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static inline bool okp(u32 a, u32 n) { return a - 0x80000000u <= SNC_GAME_RAM - n; }
static inline u32 L32(u32 a) { u32 v; memcpy(&v, P(a), 4); return __builtin_bswap32(v); }
static inline u32 L16(u32 a) { return (u32)(P(a)[0] << 8 | P(a)[1]); }
static inline u32 L8(u32 a) { return P(a)[0]; }
static inline void S32(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(P(a), &v, 4); }
static inline void S16(u32 a, u32 v) { P(a)[0] = (u8)(v >> 8); P(a)[1] = (u8)v; }
static inline void S8(u32 a, u32 v) { P(a)[0] = (u8)v; }
static inline float LF(u32 a) { u32 v = L32(a); float f; memcpy(&f, &v, 4); return f; }
static inline void SF(u32 a, float f) { u32 v; memcpy(&v, &f, 4); S32(a, v); }
static inline float K(s32 off) { return LF(R13 + (u32)off); }
static inline float sfma(float a, float c, float b) { return (float)snc_fma64((double)a, (double)c, (double)b); }

/* RwV3dTransformVector / Point (0x800E46B4 / 0x800E4608): paired-single sums in the guest's order */
static void xform(float* o, u32 v, u32 m, bool point) {
    float x = LF(v), y = LF(v + 4), z = LF(v + 8);
    for (int k = 0; k < 3; k++) {
        float r = point ? sfma(LF(m + 4 * k), x, LF(m + 48 + 4 * k)) : LF(m + 4 * k) * x;
        r = sfma(LF(m + 16 + 4 * k), y, r);
        o[k] = sfma(LF(m + 32 + 4 * k), z, r);
    }
}
static inline bool frame_clean(u32 frame) {                  /* RwFrameGetLTM would not have to sync */
    if (!okp(frame, 176)) return false;
    u32 root = L32(frame + 160);
    return okp(root, 8) && !(L8(root + 3) & 3u);
}
static u32 colour_word(u32 light) {                            /* light+24.. x 255, fctiwz, bytes R G B, alpha 0 */
    u32 c = 0;
    for (int k = 0; k < 3; k++) c |= ((u32)(s32)(K(-20724) * LF(light + 24 + 4 * k)) & 0xFFu) << (24 - 8 * k);
    return c;
}
/* GXLoadLightObjImm: the XF write of the object's 16 words (verify mode: not sent) */
static void load_obj(CPUState* c, u32 obj, u32 slot, bool send) {
    if (send) {
        snc_gx_gather8(c, 0x10u);
        snc_gx_gather32(c, 0x000F0000u | (0x600u + ((slot << 4) & 0x70u)));
        snc_gx_gather32(c, 0); snc_gx_gather32(c, 0); snc_gx_gather32(c, 0);
        for (u32 k = 12; k < 64; k += 4) snc_gx_gather32(c, L32(obj + k));
    }
    S16(L32(R13 - 22696u) + 2, 1);
}

/* the decision pass: every light the guest would touch is one we handle, nothing dirty */
static bool supported(u32 atom, u32 world) {
    u32 geo = L32(atom + 24);
    if (!okp(geo, 16) || !okp(atom, 104)) return false;
    if (!(L32(geo + 8) & 0x20u) || !world) return true;      /* unlit: only the clears */
    u32 plug = L32(R13 - 26920u);
    int n = 0;
    for (u32 node = L32(world + 60), guard = 0; node != world + 60; node = L32(node), guard++) {
        if (!okp(node, 4) || guard > 256) return false;
        u32 lt = node - 52u;
        if (!lt || !(L8(lt + 2) & 1u)) continue;
        if (L8(lt + 1) == 1) {
            if (L32(lt + plug) != 0 || !frame_clean(L32(lt + 4)) || ++n > 8) return false;
        }
    }
    if ((L8(atom + 76 + 3) & 2u) || (L8(atom + 3) & 1u) || !frame_clean(L32(atom + 4))) return false;
    for (u32 tie = L32(atom + 100), g1 = 0; tie != atom + 100; tie = L32(tie), g1++) {
        if (!okp(tie, 12) || g1 > 256) return false;
        u32 sec = L32(tie + 8);
        if (!okp(sec, 68)) return false;
        for (u32 ln = L32(sec + 64), g2 = 0; ln != sec + 64; ln = L32(ln), g2++) {
            if (!okp(ln, 12) || g2 > 1024) return false;
            u32 lt = L32(ln + 8);
            if (!lt) continue;
            if (!okp(lt, 64)) return false;
            u32 ty = L8(lt + 1);
            if (ty != 128 || L32(lt + plug) != 0 || !frame_clean(L32(lt + 4))) {
                if (L8(lt + 2) & 1u) return false;            /* (a switched-off one is never applied) */
            }
        }
    }
    return true;
}

/* the whole callback; returns false if it must not run natively */
static void run(CPUState* c, u32 atom, u32 acc, bool send) {
    u32 eng = L32(R13 - 27324u), world = L32(eng + 4);
    S32(acc + 32, 0);
    SF(acc + 12, K(-20792)); SF(acc + 16, K(-20792)); SF(acc + 20, K(-20792)); SF(acc + 24, K(-20788));
    S32(acc + 28, 0); S32(acc + 36, 0);
    u32 geo = L32(atom + 24);
    if ((L32(geo + 8) & 0x20u) && world) {
        /* 0x80128CC0(1, acc): global lights */
        for (u32 node = L32(world + 60); node != world + 60; node = L32(node)) {
            u32 lt = node - 52u;
            if (!lt || !(L8(lt + 2) & 1u)) continue;
            if (L8(lt + 1) == 1) {
                u32 slot = L32(acc + 36), obj = LIGHT_TAB + slot * 64u, ltm = L32(lt + 4) + 80u;
                float at[3];
                xform(at, ltm + 32, VIEW_MAT, false);
                SF(obj + 16, K(-20736)); SF(obj + 20, K(-20732)); SF(obj + 24, K(-20732));    /* GXInitLightAttn */
                SF(obj + 28, K(-20736)); SF(obj + 32, K(-20732)); SF(obj + 36, K(-20732));
                float k = K(-20728);
                SF(obj + 40, k * -at[0]); SF(obj + 44, k * at[1]); SF(obj + 48, k * -at[2]);   /* GXInitLightPos */
                S32(obj + 12, colour_word(lt));                                                 /* GXInitLightColor */
                load_obj(c, obj, slot, send);
                S32(acc + 32, L32(acc + 32) | 1u << slot);
                S32(acc + 36, slot + 1);
                st_lights++;
            } else {
                SF(acc + 12, LF(acc + 12) + LF(lt + 24));
                SF(acc + 16, LF(acc + 16) + LF(lt + 28));
                SF(acc + 20, LF(acc + 20) + LF(lt + 32));
                S32(acc + 28, 1);
            }
        }
        u32 cnt = (L16(eng + 10) + 1u) & 0xFFFFu;
        S16(eng + 10, cnt);
        u32 sph = atom + 44;
        for (u32 tie = L32(atom + 100); tie != atom + 100; tie = L32(tie)) {
            u32 sec = L32(tie + 8);
            for (u32 ln = L32(sec + 64); ln != sec + 64; ln = L32(ln)) {
                u32 lt = L32(ln + 8);
                if (!lt || L16(lt + 60) == cnt || !(L8(lt + 2) & 1u)) continue;
                S16(lt + 60, cnt);
                u32 ltm = L32(lt + 4) + 80u;
                float dy = LF(sph + 4) - LF(ltm + 52), dx = LF(sph) - LF(ltm + 48), dz = LF(sph + 8) - LF(ltm + 56);
                float rr = LF(sph + 12) + LF(lt + 20);
                float d2 = sfma(dz, dz, sfma(dx, dx, dy * dy));
                if (!(d2 < rr * rr)) continue;
                /* 0x80128EDC(light, acc): point light */
                u32 slot = L32(acc + 36);
                if ((s32)slot >= 8) continue;
                u32 obj = LIGHT_TAB + slot * 64u;
                S32(obj + 12, colour_word(lt));
                float p[3];
                xform(p, ltm + 48, VIEW_MAT, true);
                SF(obj + 40, -p[0]); SF(obj + 44, p[1]); SF(obj + 48, -p[2]);
                SF(obj + 16, K(-20736)); SF(obj + 20, K(-20732)); SF(obj + 24, K(-20732));   /* GXInitLightAttnA */
                {   /* GXInitLightDistAttn(0.5 * radius, 0.5, GX_DA_MEDIUM) */
                    float ref = K(-20720) * LF(lt + 20), br = K(-20720);
                    float k0, k1, k2;
                    if (ref < K(-22624) || br <= K(-22624) || br >= K(-22600)) { k0 = K(-22600); k1 = K(-22624); k2 = k1; }
                    else {
                        float f4 = br * ref, f2 = K(-22600) - br, f0 = ref * f4, f1 = K(-22580) * f2;
                        k0 = K(-22600); k1 = f1 / f4; k2 = f1 / f0;
                    }
                    SF(obj + 28, k0); SF(obj + 32, k1); SF(obj + 36, k2);
                }
                load_obj(c, obj, slot, send);
                S32(acc + 32, L32(acc + 32) | 1u << slot);
                S32(acc + 36, slot + 1);
                st_lights++;
            }
        }
    }
    if (L32(acc + 28) != 0) {
        for (int k = 0; k < 3; k++)
            if (LF(acc + 12 + 4 * k) > K(-20788)) SF(acc + 12 + 4 * k, K(-20788));
    }
}

static void init_mode(void) {
    const char* e = getenv("SNC_NATLIGHT");
    g_mode = !e ? 1 : !strcmp(e, "verify") ? 2 : atoi(e) ? 1 : 0;
}
/* natdraw.c (the pipeline node done natively): the callback without a guest call; false = not done */
bool natlight_direct(CPUState* c, u32 atom, u32 acc) {
    if (g_mode < 0) init_mode();
    if (g_mode != 1) return false;                           /* (verify mode goes through the hook) */
    u32 eng = L32(R13 - 27324u);
    if (!okp(atom, 112) || !okp(acc, 40) || !okp(eng, 16)) return false;
    u32 world = L32(eng + 4);
    if ((world && !okp(world, 64)) || !supported(atom, world)) return false;
    st_calls++;
    run(c, atom, acc, true);
    st_native++;
    return true;
}

/* hook 0x80127D9C */
bool natlight_hook(CPUState* c) {
    if (g_mode < 0) init_mode();
    if (!g_mode || g_inside) return false;
    st_calls++;
    u32 atom = (u32)c->gpr[3], acc = (u32)c->gpr[4];
    u32 eng = L32(R13 - 27324u);
    if (!okp(atom, 112) || !okp(acc, 40) || !okp(eng, 16)) { st_declined++; return false; }
    u32 world = L32(eng + 4);
    if (world && !okp(world, 64)) { st_declined++; return false; }
    if (!supported(atom, world)) { st_declined++; return false; }
    if (g_mode == 2) {
        /* the state the callback may write: accumulator, 8 light objects, the counter, every light stamp */
        static u8 save_acc[40], save_tab[512], nat_acc[40], nat_tab[512];
        static u32 stamps[1024], nstamp_addr[1024];
        u32 ns = 0;
        u32 save_cnt = L16(eng + 10);
        memcpy(save_acc, P(acc), 40); memcpy(save_tab, P(LIGHT_TAB), 512);
        if (world && (L32(L32(atom + 24) + 8) & 0x20u))
            for (u32 tie = L32(atom + 100); tie != atom + 100 && ns < 1024; tie = L32(tie))
                for (u32 ln = L32(L32(tie + 8) + 64); ln != L32(tie + 8) + 64 && ns < 1024; ln = L32(ln))
                    if (L32(ln + 8)) { nstamp_addr[ns] = L32(ln + 8) + 60; stamps[ns] = L16(L32(ln + 8) + 60); ns++; }
        u16 save_flag = (u16)L16(L32(R13 - 22696u) + 2);
        run(c, atom, acc, false);
        memcpy(nat_acc, P(acc), 40); memcpy(nat_tab, P(LIGHT_TAB), 512);
        u32 nat_cnt = L16(eng + 10), nat_n = L32(acc + 36);
        static u32 nat_st[1024];
        for (u32 i = 0; i < ns; i++) nat_st[i] = L16(nstamp_addr[i]);
        memcpy(P(acc), save_acc, 40); memcpy(P(LIGHT_TAB), save_tab, 512);
        S16(eng + 10, save_cnt);
        for (u32 i = 0; i < ns; i++) S16(nstamp_addr[i], stamps[i]);
        S16(L32(R13 - 22696u) + 2, save_flag);
        /* the guest function itself */
        u32 lr = (u32)c->lr, sp = (u32)c->gpr[1];
        g_inside = true;
        m_call_guest(c, 0x80127D9Cu);
        g_inside = false;
        if (L32(sp + 4) == GUEST_RET) S32(sp + 4, lr);
        c->lr = lr;
        st_vcmp++;
        bool bad = memcmp(nat_acc, P(acc), 40) != 0 || memcmp(nat_tab, P(LIGHT_TAB), 64 * (nat_n > 8 ? 8 : nat_n)) != 0 ||
                   nat_cnt != L16(eng + 10);
        for (u32 i = 0; i < ns && !bad; i++) bad = nat_st[i] != L16(nstamp_addr[i]);
        if (bad && st_vbad++ < 10) {
            fprintf(stderr, "natlight: verify DIFFERS (atomic %08X, %u lights native, counter %u / %u)\n", atom, nat_n,
                    nat_cnt, L16(eng + 10));
            for (int k = 0; k < 40; k += 4)
                if (memcmp(nat_acc + k, P(acc + k), 4)) fprintf(stderr, "  acc +%d native %08X guest %08X\n", k,
                    __builtin_bswap32(*(u32*)(nat_acc + k)), L32(acc + k));
            for (u32 k = 0; k < 64 * (nat_n > 8 ? 8 : nat_n); k += 4)
                if (memcmp(nat_tab + k, P(LIGHT_TAB + k), 4)) fprintf(stderr, "  light obj %u +%u native %08X guest %08X\n",
                    k / 64, k % 64, __builtin_bswap32(*(u32*)(nat_tab + k)), L32(LIGHT_TAB + k));
        }
        c->pc = lr;
        return true;
    }
    run(c, atom, acc, true);
    st_native++;
    c->pc = (u32)c->lr;
    return true;
}

void natlight_report(void) {
    if (!st_calls) return;
    fprintf(stderr, "native lighting: %llu calls, %llu native, %llu declined, %llu lights applied",
            (unsigned long long)st_calls, (unsigned long long)st_native, (unsigned long long)st_declined,
            (unsigned long long)st_lights);
    if (g_mode == 2) fprintf(stderr, ", %llu verified (%llu differ)", (unsigned long long)st_vcmp, (unsigned long long)st_vbad);
    fprintf(stderr, "\n");
}
