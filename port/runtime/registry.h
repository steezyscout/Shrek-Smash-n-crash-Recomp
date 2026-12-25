/* Runtime registries (PC_PORT_PLAN.md 6.3): the counts and table addresses the game's code used to have compiled
   in for its 12 characters. The recompiled code reads them through DOLRECOMP_PATCHES (trial/dolrecomp_patches.txt):
   each listed instruction's immediate becomes an expression on g_reg, or a statement maps a character type to the
   type whose fixed-size data it shares. With the stock values below the code computes exactly what it did before;
   content packs (phase 4) raise the counts and point the tables at bigger copies.

   Included by the generated code (snc_cpu.h), so plain C and fixed-width types only. */
#ifndef SNC_REGISTRY_H
#define SNC_REGISTRY_H

#include <stdint.h>

typedef struct SncRegistry {
    /* characters */
    uint32_t chars;              /* character types 0 .. chars-1 (stock 12) */
    uint32_t taken_flags;        /* guest address: one word per type, 'taken by a player' (stock 0x803B2CB4) */
    uint32_t char_texnames;      /* guest address: per type, pointer to 'CharacterShrek'.. (stock 0x803281C8) */
    uint32_t char_sounds;        /* guest address: per type, loaded sound descriptor (stock 0x80361A00) */
    uint32_t hud_max_picture;    /* race HUD position list: highest racer picture drawn (stock 35 = 12 x 3 - 1) */
    uint8_t base[256];           /* type whose fixed 12-entry data a type uses (records, podium music; stock: itself) */
    /* tracks: the level list holds the races, then the battle arenas */
    uint32_t races;              /* race levels (stock 24: 12 tracks + their 12 mirror-mode items) */
    uint32_t mirror_first;       /* race / cup selector items mirror_first .. mirror_end-1 are mirror mode */
    uint32_t mirror_end;         /*   (stock 12 .. 24; items past them, e.g. pack tracks, are not) */
    uint32_t sel_a, sel_b;       /* race / cup selector (EntityStructureRaceOrCupSelector): its two per-item widget
                                    arrays A (text) and B (picture), offsets in the object (stock 0x148 / 0x1A8,
                                    24 entries each) */
    uint32_t scratch;            /* a value a patch keeps for the next one (single guest thread) */
    /* registry RAM (0x83000000..0x83FFFFFF, above the game's RAM): bump allocator, tables built flag */
    uint32_t ram_next;
    uint32_t built;
    /* select-screen models: 16-byte records {mount model, character model, mount instance, character instance}, 12
       inside the object of 0x8005E640 (+0x19C); extra types' records in registry RAM (sel_records, 0 = none: they
       use their base's record), loader / cleanup loops run to sel_last (stock 11) */
    uint32_t sel_records;
    uint32_t sel_last;
    uint32_t sel_saved;          /* the cleanup loop's object pointer while it walks the extra records */
    uint32_t sel_matrix;         /* scaled placement matrix (64 bytes) for extra types with a select scale */
    float sel_scale[16];         /* per type (0 = 1.0) */
} SncRegistry;

extern SncRegistry g_reg;

/* RenderWare's resource arena (RwEngineInit at 0x801433EC, 'lis r5,8'): instanced / posed vertex data lives there,
   and a skinned model's posed positions + normals (2 x vertices x 12 bytes) must fit in one piece, else the
   allocation fails and the model is never drawn (the full-quality custom character, 26,953 vertices = 647 KB, in the stock
   512 KB). Stock 0x80000; 4 MB with the 48 MB game RAM (packs); SNC_RES_ARENA_KB overrides. Read once at boot,
   so not part of the savestate registry tail. */
extern uint32_t g_snc_res_arena;
/* the game's Physics and Level heaps (boot 0x80073D14: Physics 'lis r4,31 / ori r4,r4,0x4000' at 0x80073D70 /
   0x80073D7C, Level the same at 0x80073EC0 / 0x80073EC8; stock 0x1F4000 each, the Graphics heap gets the rest).
   Custom tracks need room: a 1.5 MB collision file failed on load in the stock 2 MB Physics heap (level editor plan
   RE-E4). Stock sizes with the console's 24 MB game RAM; 4 MB each with the 48 MB of packs (taken from the Graphics
   heap); SNC_PHYS_HEAP_KB / SNC_LEVEL_HEAP_KB override (1024..16384). Read once at boot. */
extern uint32_t g_snc_phys_heap, g_snc_level_heap;

/* widescreen (SNC_WIDE: 1 or 16:9, 16:10, 21:9, or a ratio such as 2.39; default off = stock): the 3D camera's view
   window is widened by g_snc_wide (= aspect / (4/3); 1.0 = off) in RwCameraSetViewWindow (0x80105678, before it
   takes the reciprocals, so RenderWare's frustum culling follows), the EFB stays 640 wide (anamorphic, as GameCube
   widescreen games did) and the window shows it at the wide aspect; the renderer squeezes 2D draws back
   (gfx_gl.c). Read once at boot. */
extern float g_snc_wide;
float snc_wide_from_env(void);

/* lis / addi halves of a guest address */
#define SNC_HA(a) ((int32_t)(int16_t)(((uint32_t)(a) + 0x8000u) >> 16))
#define SNC_LO(a) ((int32_t)(int16_t)((uint32_t)(a) & 0xFFFFu))
#define SNC_BASE(t) ((uint32_t)(t) < 256u ? (uint32_t)g_reg.base[(uint32_t)(t)] : (uint32_t)(t))

/* character list (EntityStaticCharacterList): the per-type pointers from +0x50, then m_uDebugPlayerCount */
#define SNC_CHARLIST_COUNT_OFF (0x50u + 4u * g_reg.chars)
/* select-screen model reader 0x8005E970: offset from (object + 0x19C) to type t's record; extra types with records of
   their own get theirs in registry RAM, else their base's */
static inline uint32_t snc_selrec_off(uint32_t t, uint32_t obj) {
    if (t >= 12u && t < g_reg.chars && g_reg.sel_records) return g_reg.sel_records + 16u * (t - 12u) - obj - 0x19Cu;
    return SNC_BASE(t) << 4;
}
#define SNC_SELREC_OFF(t, obj) snc_selrec_off((uint32_t)(t), (uint32_t)(obj))
void registry_select_pass(uint32_t* gpr);        /* loader 0x8005DC2C, first extra pass (r22 = 12) */
/* custom cups (cups.c): cup menu items 8 .. 8 + g_snc_cups - 1; the GetLevel index in a cup, their pictures */
extern uint32_t g_snc_cups;
void registry_select_clean_pass(uint32_t* gpr);  /* cleanup 0x8005E2E0, first extra pass (r27 = 12) */
void registry_select_scale(uint32_t* gpr);       /* 0x8005EC24: placing type r25's instance with matrix r4 */
/* best-time records (20 bytes: name[12], character byte at +12, time at +16): the stock game marks its default
   records with character 12 (= one past its last type; the leaderboard then reads no icon), which is the first
   pack character's type. With packs, a record set by pack character k is stored as 0x80 | k (writer 0x80185090)
   and read back as 12 + k (reader 0x801855B0); a stored 12 reads as 0xFF, for which the reader returns "no icon"
   (0x8018564C). Without packs nothing changes. */
#define SNC_REC_ENC(t) ((uint32_t)(t) >= 12u && (uint32_t)(t) < g_reg.chars && g_reg.chars > 12u                         ? 0x80u | ((uint32_t)(t) - 12u) : (uint32_t)(t) & 0xFFu)
static inline uint32_t snc_rec_dec(uint32_t b) {
    if (g_reg.chars <= 12u) return b;
    if (b & 0x80u) return 12u + (b & 0x7Fu) < g_reg.chars ? 12u + (b & 0x7Fu) : 0xFFu;
    return b >= 12u ? 0xFFu : b;
}
#define SNC_REC_DEC(b) snc_rec_dec((uint32_t)(b))
/* selector item i is a mirror-mode item */
#define SNC_MIRROR(i) ((uint32_t)((uint32_t)(i) >= g_reg.mirror_first && (uint32_t)(i) < g_reg.mirror_end))

#define SNC_REG_RAM_BASE 0x83000000u   /* registry RAM: 0x83000000..0x83FFFFFF (registry.c) */
void registry_init(void);         /* stock values (+ SNC_REG_EXTRA types), before any guest code */
void registry_guest_ready(void);  /* after the DOL is loaded: tables of the extra types in registry RAM */
void registry_lookup_hook(void);  /* character lookup 0x80072780: the game's lists exist, build their bigger copies */
void registry_report(void);
extern unsigned long long g_reg_hook_calls[2];   /* lookup / unlock hook calls (registry_report) */

#endif
