/* Runtime registries (see registry.h): stock values, and extra character types in registry RAM.

   Extra types come from content packs (SNC_PACKS=<dir>: registry.txt written by tools/packbuild.py, with the
   Packfile.dat overlay di.c serves) and, for tests, SNC_REG_EXTRA=b[,b...] (a type that is a plain copy of stock
   type b). Every extra type gets its own entries everywhere the game indexes per-type tables:
   - after the DOL is loaded: 'taken' flags, loaded sound slots and character texture names (copies with room for
     every type) in registry RAM, g_reg pointing at them;
   - at the first character lookup (0x80072780, the select screen; the game's lists exist by then): copies of
     EntityStaticCharacterList (global 0x802B3830; per-type pointers from +0x50, m_uDebugPlayerCount after them),
     EntityCarDefaults (mount per type, class record 0x802AB170 +0x60) and EntityStaticAiDefaults (0x802B21F0 +0x60),
     and the melee weapon list {array, count} of EntityStaticMeleeProjectileDefaults (global 0x802B4C80, +0x50).
   A pack type's character and mount entries point at its own copies of the base type's EntityStaticCharacter
   (0x340), EntityStaticCar (0xF0) and the car's EntityStaticCarCameraSettings (+0x60, 0xC0), ...Animations (+0x64,
   0x200) and ...Physics (+0x68, 0x1B0), with the pack's field writes applied (strings in registry RAM). A test type
   uses its base's objects. g_reg.base maps every extra type to its base for the data that stays 12 entries long
   (select-screen model records, podium music, interactions). At most 16 types: the select carousel's who-picked-what
   array is 12 bytes on the stack with room for 16. */
#include "registry.h"
#include "machine.h"
#include "snap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void behaviours_clear(void);                       /* behaviours.c */
void behaviours_parse(u32 t, const char* s);
void behaviours_snap(Snap* s);

SncRegistry g_reg;
uint32_t g_snc_res_arena = 0x80000u;
uint32_t g_snc_phys_heap = 0x1F4000u, g_snc_level_heap = 0x1F4000u;
float g_snc_wide = 1.0f;

float snc_wide_from_env(void) {
    const char* e = getenv("SNC_WIDE");
    if (!e || !*e || !strcmp(e, "0")) return 1.0f;
    double aspect = 16.0 / 9.0;
    const char* c = strchr(e, ':');
    if (c) { double a = atof(e), b = atof(c + 1); if (a > 0 && b > 0) aspect = a / b; }
    else if (strcmp(e, "1") != 0 && atof(e) > 1.0) aspect = atof(e);
    if (aspect < 4.0 / 3.0) aspect = 4.0 / 3.0;
    if (aspect > 4.0) aspect = 4.0;
    return (float)(aspect * 3.0 / 4.0);
}

#define REG_RAM_BASE SNC_REG_RAM_BASE
#define REG_RAM_END 0x84000000u
#define REG_MAX_CHARS 16u

enum { O_CHARACTER, O_CAR, O_ANIMATIONS, O_CAMERA, O_PHYSICS, O_COUNT };
static const char* const OBJ_NAMES[O_COUNT] = {"character", "car", "animations", "camera", "physics"};
static const u32 OBJ_SIZES[O_COUNT] = {0x340, 0xF0, 0x200, 0xC0, 0x1B0};

typedef struct { u8 extra, obj, kind; u32 off, val; char* str; } PackWrite;   /* kind 0 u32, 1 f32 bits, 2 str */

static u32 g_extra[REG_MAX_CHARS];           /* base type of extra type 12 + k */
static u32 g_nextra;
static u8 g_is_pack[REG_MAX_CHARS];
static char g_pack_id[REG_MAX_CHARS][32];
static PackWrite* g_pw;
static u32 g_npw;

static bool okp(u32 p) { return p >= 0x80000000u && p < 0x80000000u + SNC_GAME_RAM; }
static u8* hp(u32 a) { return g_m.cpu->ram + (a - 0x80000000u); }
static u32 rd32(u32 a) { const u8* p = hp(a); return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void wr32(u32 a, u32 v) { u8* p = hp(a); p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

static u32 reg_alloc(u32 n) {
    u32 a = g_reg.ram_next;
    if (a + n > REG_RAM_END || a < REG_RAM_BASE) { fprintf(stderr, "registry: registry RAM full\n"); exit(3); }
    g_reg.ram_next = (a + n + 31u) & ~31u;
    memset(hp(a), 0, n);
    return a;
}

static void add_extra(u32 base, bool pack, const char* id, u32 icon_seq, float scale) {
    if (12 + g_nextra >= REG_MAX_CHARS || base >= 12) return;
    u32 k = g_nextra++;
    g_reg.sel_scale[12 + k] = scale;
    g_extra[k] = base;
    g_reg.base[12 + k] = (uint8_t)base;
    g_is_pack[k] = pack;
    snprintf(g_pack_id[k], sizeof g_pack_id[k], "%s", id);
    if (pack && 3 * icon_seq + 2 > g_reg.hud_max_picture) g_reg.hud_max_picture = 3 * icon_seq + 2;
}

/* registry.txt: 'char <id> <base type> <icon sequence> [<select scale>]' then 'w <object> <offset> <u32|f32|str> <value>' */
static void load_packs(void) {
    for (u32 i = 0; i < g_npw; i++) free(g_pw[i].str);
    free(g_pw);
    g_pw = NULL;
    g_npw = 0;
    behaviours_clear();
    { void cups_clear(void); cups_clear(); }
    const char* dir = getenv("SNC_PACKS");
    if (!dir || !*dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/registry.txt", dir);
    FILE* f = fopen(path, "r");
    if (!f) { fprintf(stderr, "packs: no %s\n", path); return; }
    char line[1024];
    u32 cap = 0;
    int cur = -1;
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char id[64], obj[32], kind[8];
        unsigned base, icon, off;
        float scale = 1.0f;
        int pos = 0;
        unsigned ntracks;
        if (sscanf(line, "tracks %u", &ntracks) == 1) {
            /* pack tracks are race levels 24.. (before the battle arenas): the race selector lists them, the arenas
               move up; the selector's two per-item widget arrays (24 entries in its 0x250-byte object) move to
               32-entry arrays in a 0x350-byte object (as the GameCube build) */
            if (ntracks > 8) ntracks = 8;
            g_reg.races = 24 + ntracks;
            if (ntracks) { g_reg.sel_a = 0x250; g_reg.sel_b = 0x2D0; }
            continue;
        }
        if (!strncmp(line, "cup ", 4)) { void cups_parse(const char*); cups_parse(line + 4); continue; }   /* custom cups (cups.c) */
        if (sscanf(line, "char %63s %u %u %f", id, &base, &icon, &scale) >= 3) {
            u32 before = g_nextra;
            add_extra(base, true, id, icon, scale);
            cur = g_nextra > before ? (int)before : -1;
            if (cur < 0) fprintf(stderr, "packs: character %s not added (base %u, or 16 types already)\n", id, base);
        } else if (!strncmp(line, "beh ", 4) && cur >= 0) {
            behaviours_parse(12 + (u32)cur, line + 4);
        } else if (sscanf(line, "w %31s %x %7s %n", obj, &off, kind, &pos) == 3 && pos && cur >= 0) {
            int o = -1;
            for (int k = 0; k < O_COUNT; k++) if (!strcmp(obj, OBJ_NAMES[k])) o = k;
            if (o < 0 || off + 4 > OBJ_SIZES[o]) { fprintf(stderr, "packs: bad write: %s\n", line); continue; }
            if (g_npw == cap) { cap = cap ? 2 * cap : 256; g_pw = (PackWrite*)realloc(g_pw, cap * sizeof *g_pw); }
            PackWrite w = {(u8)cur, (u8)o, 0, off, 0, NULL};
            const char* v = line + pos;
            if (!strcmp(kind, "f32")) { float x = strtof(v, NULL); memcpy(&w.val, &x, 4); w.kind = 1; }
            else if (!strcmp(kind, "str")) { w.str = strdup(v); w.kind = 2; }
            else w.val = (u32)strtoul(v, NULL, 0);
            g_pw[g_npw++] = w;
        }
    }
    fclose(f);
}

void registry_init(void) {
    memset(&g_reg, 0, sizeof g_reg);
    g_reg.chars = 12;
    g_reg.taken_flags = 0x803B2CB4u;
    g_reg.char_texnames = 0x803281C8u;
    g_reg.char_sounds = 0x80361A00u;
    g_reg.hud_max_picture = 35;
    for (int t = 0; t < 256; t++) g_reg.base[t] = (uint8_t)t;
    g_reg.races = 24;
    g_reg.mirror_first = 12;
    g_reg.mirror_end = 24;
    g_reg.sel_a = 0x148;
    g_reg.sel_b = 0x1A8;
    g_reg.ram_next = REG_RAM_BASE;
    g_reg.sel_last = 11;
    g_nextra = 0;
    memset(g_is_pack, 0, sizeof g_is_pack);
    load_packs();
    const char* e = getenv("SNC_REG_EXTRA");
    for (const char* p = e; p && *p;) {
        char* q;
        long b = strtol(p, &q, 10);
        if (q == p) break;
        add_extra((u32)b, false, "test", 0, 1.0f);
        p = *q == ',' ? q + 1 : q;
    }
    g_reg.chars = 12 + g_nextra;
    g_snc_res_arena = g_game_ram > (24u << 20) ? (4u << 20) : 0x80000u;
    if ((e = getenv("SNC_RES_ARENA_KB"))) {
        long kb = strtol(e, NULL, 10);
        if (kb >= 512 && kb <= 8192) g_snc_res_arena = (uint32_t)kb << 10 & 0xFFFF0000u;
    }
    g_snc_phys_heap = g_snc_level_heap = g_game_ram > (24u << 20) ? (4u << 20) : 0x1F4000u;
    if ((e = getenv("SNC_PHYS_HEAP_KB"))) { long kb = strtol(e, NULL, 10); if (kb >= 1024 && kb <= 16384) g_snc_phys_heap = (uint32_t)kb << 10; }
    if ((e = getenv("SNC_LEVEL_HEAP_KB"))) { long kb = strtol(e, NULL, 10); if (kb >= 1024 && kb <= 16384) g_snc_level_heap = (uint32_t)kb << 10; }
    if (g_snc_phys_heap != 0x1F4000u || g_snc_level_heap != 0x1F4000u)
        fprintf(stderr, "game heaps: Physics %u KB, Level %u KB\n", g_snc_phys_heap >> 10, g_snc_level_heap >> 10);
    g_snc_wide = snc_wide_from_env();
    if (g_snc_wide != 1.0f) fprintf(stderr, "widescreen: aspect %.3f (3D view x %.4f)\n", g_snc_wide * 4.0 / 3.0, g_snc_wide);
    if (g_snc_res_arena != 0x80000u) fprintf(stderr, "RenderWare resource arena: %u KB\n", g_snc_res_arena >> 10);
}

void registry_guest_ready(void) {
    /* pack tracks: EntityStructureRaceOrCupSelector (class record 0x802BAD00) instances get 0x350 bytes (+0x44 high
       half = instance size) for the moved widget arrays */
    if (g_reg.sel_b != 0x1A8u && rd32(0x802BAD44u) == 0x02500000u) wr32(0x802BAD44u, 0x03500000u);
    if (!g_nextra) return;
    u32 n = g_reg.chars;
    g_reg.taken_flags = reg_alloc(4 * n);           /* the game clears both before use */
    g_reg.char_sounds = reg_alloc(4 * n);
    u32 names = reg_alloc(4 * n);                   /* static data: copy now, extras = their base's name */
    for (u32 t = 0; t < n; t++) wr32(names + 4 * t, rd32(0x803281C8u + 4 * (t < 12 ? t : g_reg.base[t])));
    g_reg.char_texnames = names;
    g_reg.sel_records = reg_alloc(16 * g_nextra);  /* select-screen model records of the extra types */
    g_reg.sel_matrix = reg_alloc(64);
    g_reg.sel_last = n - 1;
}

/* select-screen model loader 0x8005DC2C, at the top of its pass for type 12 (the loop now runs to sel_last): the
   lists must have their extra entries (the loader can run before the first character lookup), and the four record
   field bases (r23 mount model, r25 character model, r24 mount instance, r26 character instance; the loop adds
   r31 = 16 x type) move to the registry records */
void registry_select_pass(uint32_t* gpr) {
    if (!g_reg.sel_records) return;
    registry_lookup_hook();
    u32 r = g_reg.sel_records - 16u * 12u;
    gpr[23] = r; gpr[25] = r + 4; gpr[24] = r + 8; gpr[26] = r + 12;
}

/* cleanup 0x8005E2E0, at the top of its pass for type 12: it reads the fields at r28 + 0x19C.. + r30 (r30 = 16 x
   type) and r29 (the character instance, +16 per pass); r28 (the object) is used after the loop, so it is kept and
   put back at 0x8005E374 */
void registry_select_clean_pass(uint32_t* gpr) {
    if (!g_reg.sel_records) return;
    g_reg.sel_saved = gpr[28];
    gpr[28] = g_reg.sel_records - 16u * 12u - 0x19Cu;
    gpr[29] = g_reg.sel_records + 12u;
}

/* placing a select-screen character instance (0x801494D0(instance, matrix)): an extra type with a select scale
   gets a copy of the matrix with its rotation part (words 0-2, 4-6, 8-10) scaled, translation untouched (as the
   GameCube build's sel_scale stub) */
void registry_select_scale(uint32_t* gpr) {
    u32 t = gpr[25];
    if (t < 12 || t >= g_reg.chars || !g_reg.sel_matrix) return;
    float s = g_reg.sel_scale[t];
    if (s == 0.0f || s == 1.0f || !okp(gpr[4])) return;
    u32 m = g_reg.sel_matrix;
    memcpy(hp(m), hp(gpr[4]), 64);
    for (u32 row = 0; row < 3; row++)
        for (u32 col = 0; col < 3; col++) {
            u32 a = m + 16 * row + 4 * col, w = rd32(a);
            float f;
            memcpy(&f, &w, 4);
            f *= s;
            memcpy(&w, &f, 4);
            wr32(a, w);
        }
    gpr[4] = m;
}

/* copy a static per-type object: header (to +0x50), one word per type (an extra type's own object if over[t] is
   set, else its base's), then `tail` words that followed the 12 */
static u32 grow_object(u32 obj, u32 tail, const u32* over) {
    u32 n = g_reg.chars, cp = reg_alloc(0x50 + 4 * n + 4 * tail);
    memcpy(hp(cp), hp(obj), 0x50);
    for (u32 t = 0; t < n; t++)
        wr32(cp + 0x50 + 4 * t, over && over[t] ? over[t] : rd32(obj + 0x50 + 4 * (t < 12 ? t : g_reg.base[t])));
    for (u32 k = 0; k < tail; k++) wr32(cp + 0x50 + 4 * n + 4 * k, rd32(obj + 0x80 + 4 * k));
    return cp;
}

static u32 copy_obj(u32 src, u32 size) {
    u32 cp = reg_alloc(size);
    memcpy(hp(cp), hp(src), size);
    return cp;
}

/* a pack type's own objects: copies of its base's, with the pack's writes */
static bool build_pack(u32 k, u32 list, u32 cars, u32* ch_out, u32* car_out) {
    u32 b = g_extra[k], ch_b = rd32(list + 0x50 + 4 * b), car_b = rd32(cars + 0x50 + 4 * b);
    if (!okp(ch_b) || !okp(car_b)) return false;
    u32 cam_b = rd32(car_b + 0x60), anim_b = rd32(car_b + 0x64), phys_b = rd32(car_b + 0x68);
    if (!okp(cam_b) || !okp(anim_b) || !okp(phys_b)) return false;
    u32 o[O_COUNT];
    o[O_CHARACTER] = copy_obj(ch_b, OBJ_SIZES[O_CHARACTER]);
    o[O_CAR] = copy_obj(car_b, OBJ_SIZES[O_CAR]);
    o[O_CAMERA] = copy_obj(cam_b, OBJ_SIZES[O_CAMERA]);
    o[O_ANIMATIONS] = copy_obj(anim_b, OBJ_SIZES[O_ANIMATIONS]);
    o[O_PHYSICS] = copy_obj(phys_b, OBJ_SIZES[O_PHYSICS]);
    wr32(o[O_CAR] + 0x60, o[O_CAMERA]);
    wr32(o[O_CAR] + 0x64, o[O_ANIMATIONS]);
    wr32(o[O_CAR] + 0x68, o[O_PHYSICS]);
    u32 nw = 0;
    for (u32 i = 0; i < g_npw; i++) {
        const PackWrite* w = &g_pw[i];
        if (w->extra != k) continue;
        u32 v = w->val;
        if (w->kind == 2) {                                    /* a string of its own in registry RAM */
            u32 len = (u32)strlen(w->str) + 1;
            v = reg_alloc(len);
            memcpy(hp(v), w->str, len);
        }
        wr32(o[w->obj] + w->off, v);
        nw++;
    }
    /* m_eDefaultVehicleType: the mount (and its camera / physics) is looked up by vehicle type, so the pack's own
       car entry needs the pack's own type (the GameCube layout's default_vehicle = 12 did the same) */
    wr32(o[O_CHARACTER] + 0xA4, 12 + k);
    *ch_out = o[O_CHARACTER];
    *car_out = o[O_CAR];
    fprintf(stderr, "registry: type %u = pack %s on type %u (character %08X, car %08X, %u field writes)\n", 12 + k,
            g_pack_id[k], b, o[O_CHARACTER], o[O_CAR], nw);
    return true;
}

void registry_lookup_hook(void) {
    if (!g_nextra || g_reg.built) return;
    g_reg.built = 1;
    u32 list = rd32(0x802B3830u), car = rd32(0x802AB1D0u), ai = rd32(0x802B2250u), melee = rd32(0x802B4C80u);
    if (!okp(list) || !okp(car) || !okp(ai) || !okp(melee)) {
        fprintf(stderr, "registry: character lists not found (%08X %08X %08X %08X); extra types not built\n",
                list, car, ai, melee);
        return;
    }
    u32 ch_over[REG_MAX_CHARS] = {0}, car_over[REG_MAX_CHARS] = {0};
    for (u32 k = 0; k < g_nextra; k++)
        if (g_is_pack[k] && !build_pack(k, list, car, &ch_over[12 + k], &car_over[12 + k]))
            fprintf(stderr, "registry: pack %s: base objects not found; it uses its base's\n", g_pack_id[k]);
    /* + m_uDebugPlayerCount (readers use 0x50 + 4 x chars) and the 12 unreflected bytes up to the 0x90 size */
    wr32(0x802B3830u, grow_object(list, 4, ch_over));
    wr32(0x802AB1D0u, grow_object(car, 0, car_over));
    wr32(0x802B2250u, grow_object(ai, 0, NULL));
    u32 arr = rd32(melee + 0x50), cnt = rd32(melee + 0x54);
    if (okp(arr) && cnt == 12) {
        u32 n = g_reg.chars, na = reg_alloc(4 * n);
        for (u32 t = 0; t < n; t++) wr32(na + 4 * t, rd32(arr + 4 * (t < 12 ? t : g_reg.base[t])));
        wr32(melee + 0x50, na);
        wr32(melee + 0x54, n);
    } else fprintf(stderr, "registry: melee list %08X count %u not as expected; left as is\n", arr, cnt);
    fprintf(stderr, "registry: %u character types (lists copied to registry RAM, %u bytes used)\n", g_reg.chars,
            g_reg.ram_next - REG_RAM_BASE);
}

/* character unlock check 0x80185664(type - 4): bit (type - 4) of the 9-bit unlock field at [0x803B2D3C]; bit 8 is
   not a character. Called with an extra type from the three select-screen sites, it answers 'unlocked' (packs are
   playable from the start, as on the GameCube); every other call runs the game's own code. */
bool registry_unlock_hook(CPUState* c) {
    if (!g_nextra) return false;
    u32 t = c->gpr[3] + 4, from = c->lr;
    if (t < 12 || t >= g_reg.chars) return false;
    if (from != 0x8017A494u && from != 0x8017A3B4u && from != 0x8005EB18u) return false;
    c->gpr[3] = 1;
    c->pc = c->lr;
    return true;
}

/* race / cup selector strip layout (0x801819E0, 'stw r30,568(r31)' in the selector build, r31 = selector): items
   0..r27 go right of the centre, r30..n-1 left of it (n / 2 left). The scroll code compares float positions with a
   1e-4 tolerance, and with more than 25 items the left end passed |x| 4096 where that tolerance fails (the strip
   vanished after a wrap, GameCube 2026-11-17). At most 38 - n items stay on the left: r30 = n - (38 - n),
   r27 = r30 - 1, r0 = r25 = r30, as the GameCube build's strip stub; n = the selector's own item count
   (0x80180F9C(selector): the cup list is short). Stock (24 races) never gets here. */
bool registry_strip_hook(CPUState* c) {
    if (g_reg.races <= 25) return false;
    u32 gpr[32], cr = c->cr, lr = c->lr, ctr = c->ctr, xer = c->xer, pc = c->pc;
    f64 fpr[32], ps1[32];
    memcpy(gpr, c->gpr, sizeof gpr); m_own_fpu(c); memcpy(fpr, c->fpr, sizeof fpr); memcpy(ps1, c->ps1, sizeof ps1);
    c->gpr[3] = gpr[31];
    m_call_guest(c, 0x80180F9Cu);
    u32 n = c->gpr[3];
    memcpy(c->gpr, gpr, sizeof gpr); memcpy(c->fpr, fpr, sizeof fpr); memcpy(c->ps1, ps1, sizeof ps1);
    c->cr = cr; c->lr = lr; c->ctr = ctr; c->xer = xer; c->pc = pc;
    s32 left = (s32)n - (s32)c->gpr[30], room = 38 - (s32)n;
    if (left > room) {
        u32 r30 = n - (u32)room;
        c->gpr[30] = r30; c->gpr[27] = r30 - 1; c->gpr[0] = r30; c->gpr[25] = r30;
    }
    return false;                                       /* the store runs with the adjusted r30 */
}

void registry_snap(Snap* s) {
    SNAP(s, g_reg); SNAP(s, g_nextra); SNAP(s, g_extra); SNAP(s, g_is_pack); SNAP(s, g_pack_id);
    behaviours_snap(s);
}

unsigned long long g_reg_hook_calls[2];

void registry_report(void) {
    { void behaviours_report(void); behaviours_report(); }
    printf("registry hooks: character lookup %llu calls, unlock check %llu calls\n",
           (unsigned long long)g_reg_hook_calls[0], (unsigned long long)g_reg_hook_calls[1]);
    printf("registry: %u characters (taken flags %08X, texture names %08X, sound slots %08X%s)\n", g_reg.chars,
           g_reg.taken_flags, g_reg.char_texnames, g_reg.char_sounds, g_reg.built ? ", lists copied" : "");
    for (u32 k = 0; k < g_nextra && g_reg.char_sounds >= REG_RAM_BASE; k++)
        printf("registry: type %u (%s) loaded sound descriptor %08X\n", 12 + k, g_pack_id[k],
               rd32(g_reg.char_sounds + 4 * (12 + k)));
    printf("registry: %u races (mirror items %u..%u), selector arrays +0x%X / +0x%X\n", g_reg.races,
           g_reg.mirror_first, g_reg.mirror_end - 1, g_reg.sel_a, g_reg.sel_b);
}

/* (tests) SNC_CAMLOG=1: each camera's view window as RwCameraSetViewWindow gets it (registry patch 0x801056A0) - the
   first 6 calls of each camera, then one in 600 */
void snc_cam_log(u32 cam, u32 type, u32 vw, u32 lr) {
    static int on = -1; if (on < 0) on = getenv("SNC_CAMLOG") != NULL;
    if (!on) return;
    static u32 cams[32]; static u32 cnt[32]; int k = -1;
    for (int i = 0; i < 32; i++) if (cams[i] == cam) { k = i; break; }
    if (k < 0) for (int i = 0; i < 32; i++) if (!cams[i]) { cams[i] = cam; k = i; break; }
    if (k < 0) return;
    if (cnt[k]++ < 6 || cnt[k] % 600 == 0) { float f; memcpy(&f, &vw, 4);
        fprintf(stderr, "camlog: camera %08X type %u view window x %.4f (call %u, from %08X)%c", cam, type, f, cnt[k], lr, 10); }
}
