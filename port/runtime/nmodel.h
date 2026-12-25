/* Native model packs (nmodel.c). */
#ifndef SNC_NMODEL_H
#define SNC_NMODEL_H

#include "gfx.h"

typedef struct { float pos[3], nrm[3], uv[2]; u8 joints[4], weights[4], col[4]; float tan[4]; } NModelVertex;   /* 60 bytes, as in .snm 3 */
typedef struct { u32 first, count, slot; char texture[64], normal[64]; u32 gltex, gltexn; u32 alpha; } NModelMat;   /* slot: see nmodel.c; alpha: SNM4 */
typedef struct {                         /* a physics bone (SNM4 'PHY1'): palette entry pal, driven by nmodel.c */
    u8 pal, parent, flags, mask;         /* flags: 1 root (pinned to its pose), 2 a dummy tip at tip[], 4 SHIFT;
                                            mask: the capsule groups (bits) it also bumps into (group 0: all).
                                            8 BEND helper (not simulated): game bone `parent`'s matrix (the pelvis)
                                            turned by gain x the turn of game bone `mask` (the thigh) relative to it
                                            about the bind-space axis gravity[] (the leg's forward bend, not its
                                            turning out), pivoting at jpos (the hip joint) */
    float jpos[3], tip[3];               /* bind position; dummy tip offset (bind space) */
    float damping, stiffness, wdl, wdr, limit, radius, gravity[3], gain;   /* gain: SHIFT's scale */
    float down;                          /* PHY2: SHIFT's downward cap (radius = the upward one); 0 none */
    float rate;                          /* PHY3: SHIFT's speed limit (bind units a frame); 0 none */
} NModelPhys;
typedef struct { u8 bone, group, pad[2]; float a[3], b[3], r; } NModelCap;   /* a capsule on game bone `bone` (bind
   space); group 0 pushes every physics bone, group bits only the bones whose mask has them (her hair: body).
   PHY3 capsules: pad[0] a SHIFT bone's palette entry (0 none) - the capsule moves with its bounce (her buttocks) */
typedef struct {                         /* SNM4 'PHX1' (64 bytes) / 'PHX2' (128): a physics bone's extras (nmodel.c) */
    u8 pal, kind, pad[2];                /* kind 1: a SHIFT bounce, 2: a chain point */
    float p[31];                         /* kind 1: stiffness x across / up / forwards (the parent bone's axes; 0 =
                                            1), inertia (share of the body's change of speed), its cap a frame,
                                            ripple stiffness, ripple damping, tilt (rad per unit of ripple lag), tilt
                                            max, squash (per unit of upward bounce), squash max, its centre along the
                                            tip (0 jpos .. 1 the tip); kind 2: [0] world gravity (units / s^2), [1]
                                            flutter (units a frame at full speed), [2] its frequency (Hz), [3] the
                                            speed of full flutter (units a frame), [4] phase, [5] segment collision
                                            (the share a step), [6] chain group (chains of different groups collide,
                                            0 none), [7] their radius, [8] friction on contact, [9] gustiness, [10]
                                            lift behind her at speed, [11] inertia, [12] the board's air lift, [13]
                                            the share of a capsule's movement passed on at contact, [14..16] rest
                                            offset (the pose bone's axes, x the bone's length). PHX1: [0..14] only */
} NModelPhx;
typedef struct {                         /* a fold layer's driver (SNM4 'FLD1', 68 bytes; nmodel.c nmodel_folds) */
    u8 a, b, stretch, nterms;            /* game bones: hips, chest; a SHIFT bone's palette entry (0 none) */
    float rest[3];                       /* the chest's twist, forward bend, side lean against the hips at rest (deg) */
    struct { u32 abs; float k[3], lo, hi; } term[2];   /* smoothstep(k . delta (abs: its size), lo, hi) */
    float stretch_full;                  /* the SHIFT bone's offset that pulls the layer flat (bind units) */
} NModelFoldCh;
typedef struct {
    u64 key;
    u32 nv, ni, nm;
    NModelVertex* v;
    u32* idx;
    NModelMat mat[64];
    char dir[512];                       /* the folder of the .snm (its textures) */
    char pack[512];                      /* (2026-11-30) its pack's folder (mods/<pack>); outfit: the folder under
                                            models/outfits/ it came from ("" = the pack's own model) */
    char outfit[48];
    u32 vao, vbo, ibo;                   /* GL objects, made on first use (GL thread) */
    NModelPhys* phys; u32 nphys;         /* physics bones (palette entries after the game's) */
    NModelCap* caps; u32 ncaps;
    NModelPhx* phx; u32 nphx, substeps;  /* 'PHX1/2': per-bone extras (phx_of[] by physics index), steps a frame */
    u32 phx_flags;                       /* 'PHX2': 1 per-second (the settings are per 1/240 s and scaled to the
                                            frame time: the same feel at any frame rate) */
    float deck[2][3];                    /* 'PHX2': her ankles' bind positions (game bones 5 / 9; the board's deck
                                            below them: the air lift) */
    float ripple_gain;                 /* (R11) the buttock ripple's strength (F1; 0 = as built) */
    float hair_rel[4][16]; u32 has_hair_rel;   /* (R7 'HAR1') hair bones 20-23 on the head: M = REL x head (rows) */
    float body[80]; u32 has_body;        /* 'BDY1' (nmodel.c body_layer): joints, gains, springs, the game bones'
                                            parents - her body absorbs landings, leans, turns her head */
    signed char* phx_of;                 /* nphys: index into phx, -1 none */
    struct { u8 cat, kind, idx, pad; float factor; } otf[16];   /* (2026-11-30) 'OTF1': an outfit's own tuning on top of
                                            the physics profile - per category (PHX2 p[30]) a record field (kind 0:
                                            nmodel.c phys_field) or a PHX2 value (kind 1: p[idx]) x factor */
    u32 notf;
    float scale, pivot[3];              /* SNM4 'XFM1': drawn `scale` times about `pivot` (model space); 0 = 1 */
    float min_clear;                     /* 'XFM2': the model's origin kept at least this far above the ground under
                                            its kart (lifted when the kart's springs sink, e.g. on landing); 0 off */
    NModelFoldCh* fch; u32 nfch;         /* 'FLD1': pose-driven fold layers (<= 16 channels) */
    float crease_gain;                   /* (round 3 #54) the buttock crease layers' strength x this (0 = 1; F1 slider) */
    float flute_gain;                    /* (round 3 #38) the skirt flutes' strength x this (0 = 1; F1 slider) */
    float push_in, push_fwd;             /* 'PSH1' trailing floats: a breast's push offset towards the middle of her
                                            chest at most push_in (bind units), the rest x push_fwd forwards (0: none) */
    NModelCap push[2]; u32 npush;        /* 'PSH1': capsules on her upper arms that push her chest's side out of the
                                            way (the vertices in m->fold[8 v + 7]: depth below the outer layer in
                                            0.1 mm steps + softness x 0.999; nmodel_folds, gfx_gl.c) */
    float* fold;                         /* nv x 8: move xyz, channel + 2 (0 none), normal change xyz, push (bind space) */
    u32 fvbo;                            /* its GL buffer (vertex attributes 14 / 15) */
    u32 vdirty;                          /* (hats.c) its vertices changed: uploaded again (gfx_gl.c) */
    u32 fold_lo, fold_hi;                /* (R18) the fold buffer's range to upload again (lo < hi: dirty) */
    /* (R18) 'EXP1': her face poses (Project DIVA's face library): exp_nv face points (exp_vert), per pose a range of
       exp_ent {local point, move[3], normal change[3]}; the blink layer's own move / normal per face point (exp_base,
       6 floats) - the port composites blink + poses into the fold buffer (channel exp_ch, weight 1) */
    u32 exp_n, exp_nv, *exp_vert, *exp_off; int exp_ch;
    struct NModelExpEnt { u32 loc; float d[3], n[3]; } *exp_ent;
    float *exp_base, *exp_w, *exp_tgt, *exp_prev, exp_applied[8]; u32 exp_frame;
    float look[16];                      /* its pack's character.json settings.lighting (gfx_gl.c nm_look): [0] 1 = set,
                                            ambient tint kept, shadow floor, rim, edge, edge softness, gain, [7] shading
                                            contrast, [8] sun, ambient, rim power, contact shadows, [12] exposure,
                                            contrast, saturation, midtones (NMODEL_LOOK_KEYS; defaults = the old look) */
} NModel;

void nmodel_init(void);
u64 nmodel_key(const u8* pos_in, u32 count);
int nmodel_find(u64 key);
/* (2026-11-30) outfits: a pack's models/outfits/<name>/model_<key>.snm replaces its own model_<key>.snm while <name>
   is the chosen outfit (the dev build's model physics tab > Outfit; saved in outfit.cfg; SNC_OUTFIT for tests). Switches live. */
extern char g_outfit[48];
const char* nmodel_outfit_name(int i);      /* the outfits found (i = 0.. ; NULL past the last) */
void nmodel_set_outfit(const char* name);   /* "" = the pack's own; saved */
const char* nmodel_outfit_now(void);        /* the chosen outfit ("" = the packs' own models) */
/* (2026-12-14) SKINS on the character select (ui.c): character number type's (12, 13, ...: the character packs in name
   order, as mods.c / packbuild number them) own look ("") and its pack's outfits into out[]; 0 = it has none.
   nmodel_skin_label: a skin's shown name (the outfit folder's name.txt, else the folder's name; "" = "Original") */
int nmodel_skins(int type, const char** out, int max);
const char* nmodel_skin_label(int type, const char* outfit);
NModel* nmodel_get(int id);
bool nmodel_dumping(void);
bool nmodel_any(void);
void nmodel_skin_frame(const SkinActive* sk, u64 key);
/* decode thread: the physics bones of model id for the character instance `atomic` written into its palette (256 x 16 floats,
   object space), the character's world matrix ltm (RwMatrix 16 floats), game frame and frame time */
void nmodel_physics(int id, u32 atomic, float* pal, const float* ltm, u32 frame, float dt);   /* atomic: the instance */
void nmodel_folds(int id, u32 atomic, float* pal);   /* 'FLD1': the fold layers' strengths into palette entry 255
   (16 floats; the skinning shader reads them), after nmodel_scale_palette */
void nmodel_scale_palette(int id, float* pal, const float* ltm, float clear, u32 atomic);   /* 'XFM1/2': the palette
   scaled about the pivot; ltm = the model's world matrix, clear = its kart's body above the ground (-1e30: none),
   atomic = the instance (its lift is kept between frames) */
void nmodel_collect(u8 op, const GfxRawVertex* v, u32 count);
/* live tuning (tool.c "model physics" tab): 'PHX2' settings by category (p[30]) and key (p[] index; < 0: the air
   push), the body layer's floats, the steps a frame */
bool nmodel_phx_get(int cat, int key, float* out);
void nmodel_phx_set(int cat, int key, float v);
float* nmodel_body_params(void);
/* (2026-11-26) a category's physics-record field (0 stiffness, 1 damping, 2 swing limit, 3 air, 4 turn share, 5 gain,
   6 up cap, 7 down cap, 8 speed limit): get the first record's, scale (> 0) every record; false: none */
bool nmodel_phys_field(int cat, int field, float* get, float scale);
/* her look, live (the dev build's model look tab): the first model with a pack look (16 floats, NModel.look), or NULL;
   nmodel_look_apply copies it to every model with a pack look (her board shares it) */
float* nmodel_look_live(void);
void nmodel_look_apply(void);
/* settings.lighting keys in NModel.look order from [1], and their defaults (missing keys = the look before them) */
#define NMODEL_LOOK_N 15
extern const char* const NMODEL_LOOK_KEYS[NMODEL_LOOK_N];
extern const float NMODEL_LOOK_DEF[NMODEL_LOOK_N];
u32* nmodel_substeps_ptr(void);
/* round 3 (2026-11-26, the F1 tool): a recorded ride (#46: start 1 / stop 0; seconds recorded, recording now) and
   every model's physics settings into / out of a buffer (A / B compare) */
void nmodel_rec(int start);
float nmodel_rec_info(int* recording);
int nmodel_phx_state(float* buf, int cap, int restore);
/* (R19) tuning profiles (the dev build's model physics tab -> Profiles): every physics setting of the loaded model(s) - steps, the
   'PHX2' entries, the records' springs / caps, 'BDY1', the F1 gains and face settings - as a text file; load matches
   records by palette entry (a rebuilt model keeps its profiles). Returns the number of values written / applied */
int nmodel_profile_save(const char* path);
int nmodel_profile_load(const char* path);
int nmodel_look_profile_save(const char* path);   /* (R19) her look (the dev build's model look tab) */
int nmodel_look_profile_load(const char* path);
/* (2026-11-30) the default profiles: <profile folder>/default.cfg names the profile loaded when her physics start
   (look: 0 physics - miku_profiles/ or SNC_PROFILES, 1 look - miku_look_profiles/ or SNC_LOOK_PROFILES) */
const char* nmodel_profile_dir(int look);
bool nmodel_profile_default_get(int look, char* name, int size);   /* false: none */
bool nmodel_profile_default_set(int look, const char* name);       /* NULL / "": no default */
int nmodel_profile_default_load(int look);
#define NMODEL_LOOKX_N 24
extern float g_look_x[NMODEL_LOOKX_N];   /* (R20 / R21, gfx_gl.c) DIVA shading: shadow colour, hair sheen, cast shadows, eyes (the dev build's model look tab) */
extern bool g_phys_show;                  /* (#47) her physics drawn as lines: nmodel_debug_lines for the tool */
int nmodel_debug_lines(const float* near, float* seg, u32* col, int max);
/* (#54) the buttock crease's depth, live: the first model with crease layers (fold channels: angle of the thighs 3 / 7
   against the pelvis 2); get it (the multiplier of its built depth), set it (set >= 0); false: none loaded */
bool nmodel_crease_gain(float* get, float set);
bool nmodel_ripple_gain(float* get, float set);
/* (R18) her expressions: F1 / tests pick poses (eye / brow pose, mouth pose; -1 none), auto reactions on game events */
extern int g_face_eye, g_face_mouth, g_face_auto;
extern float g_face_strength;
extern int g_face_react[4][2];               /* (hit, air, landing, boost): {eye pose, mouth pose} */
int nmodel_face_poses(void);                 /* the loaded model's pose count (0: no expressions) */
const char* nmodel_face_event(void);         /* the current auto reaction's name, or "" */   /* (R11) the buttock ripple's strength (F1 slider) */
bool nmodel_flute_gain(float* get, float set);   /* (#38, as nmodel_crease_gain: the skirt's flutes, fold 251) */
extern float g_hip_blend[3];               /* (2026-11-30) round in deep bends: on, from deg, full at deg (nmodel.c) */
extern float g_bust_lift[5];               /* (2026-11-30) a breast's rise lifts it from below: on, top share,
                                              forward share of the squeezed volume, most shortening, top fullness (nmodel.c) */
extern float g_buzz_gain;                 /* (#27) the ground's buzz x this (F1 "Ground buzz"; 0 off) */
extern int g_buzz_mat;                    /* the surface under her board last seen (game material id, -1 air) */
extern bool g_phys_fixed;                    /* (R10: physics in fixed 1/720 s steps - the same at any frame rate) */
extern bool g_phys_freeze, g_phys_nowind;   /* (F1 isolation: the board's own motion / every air effect left out) */
extern float g_phys_test_gain;            /* (F1: the test motion's strength) */
extern int g_tanim, g_tanim_posture, g_tanim_move, g_tanim_restart;   /* (F1 test animations: on, posture 0..5, move 0..4) */
extern float g_tanim_speed;
extern int g_race_show;                     /* (F1) her show-offs in races: victory, start stretch, overtake taunt */
extern int g_race_spin;                     /* (F1) her spin-out in races: the clip's move in posture 5 (0 = the game's) */
extern int g_spin_cam;                      /* (F1) the spin-out's camera swing (tool_photo.c) */
float nmodel_tanim_length(void);
extern float g_tanim_period;                /* (F1 "Repeat every" s; 0 = the clip's own) */
extern float g_face_blush;                  /* (a test clip's extra 3) her blush 0..1 */
int nmodel_tanim_timing(float* natural, float* shortest);
const char* nmodel_tanim_name(int what, int i);
extern int g_phys_test;                   /* the F1 tool's test motion (0 off, 1..10: bump, hop, lean, rock, rough
                                             ground, speed up and stop, weave, wind, hover bob, vibration) */
/* the world position of body part `part` (0 chest, 1 bust, 2 / 3 bust L / R, 4 buttocks, 5 hips, 6 belly, 7 / 8
   thigh L / R, 9 head, 10 / 11 twin-tail L / R, 12 skirt, 13 feet) on the custom character nearest `near`; false: none */
bool nmodel_part_world(int part, const float* near, float* out);
void nmodel_rigid_begin(u64 key);         /* decode thread: the draws until nmodel_rigid_end are rigid model key's */
void nmodel_rigid_end(void);

#endif
