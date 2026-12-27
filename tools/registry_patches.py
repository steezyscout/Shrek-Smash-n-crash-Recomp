"""Write trial/dolrecomp_patches.txt: the instructions that hold the game's character counts and table addresses,
redirected to the runtime registry (port/runtime/registry.h). Each line carries the original instruction word,
read from orig/main.dol and checked against the expected word here (the sites come from the GameCube 13th-character
work, shrek_collision_tools/docs/char_count_map.md and devtools/thirteen.py).

usage: python tools/registry_patches.py [out]
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..'))
DOL = os.path.join(ROOT, 'orig', 'main.dol')
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'trial', 'dolrecomp_patches.txt')

CHARS_MINUS_1 = '(int32_t)g_reg.chars - 1'
TAKEN_DELTA = '(int32_t)(g_reg.taken_flags - 0x803B2CB4u)'

# (address, expected word or None = any lwz with displacement 0x80, kind, text, why)
SITES = [
    # select screen (EntityStructureCharacterProfileSelector)
    (0x8017AF14, 0x3BC0000B, 'imm', CHARS_MINUS_1, 'select: left from 0 wraps to the last type (li r30,11)'),
    (0x8017AFB0, 0x2C09000B, 'imm', CHARS_MINUS_1, 'select: right from the last type wraps to 0 (cmpwi r9,11)'),
    (0x8017A444, 0x281E000B, 'imm', CHARS_MINUS_1, 'set-character ignores indexes above the last type'),
    (0x8017A0B4, 0x3B40000B, 'imm', CHARS_MINUS_1, 'selection neighbours: previous'),
    (0x8017A0C8, 0x3B20000B, 'imm', CHARS_MINUS_1, 'selection neighbours: the one before'),
    (0x8017A0D4, 0x2C1D000B, 'imm', CHARS_MINUS_1, 'selection neighbours: next'),
    (0x8017A0E4, 0x2C1C000B, 'imm', CHARS_MINUS_1, 'selection neighbours: the one after'),
    # carousel 0x8017B644 (12 positions kept; who-picked-what is a 12-byte stack array with room for 16)
    (0x8017B684, 0x38A0000C, 'imm', '(int32_t)g_reg.chars', 'carousel: clear the picked array (li r5,12)'),
    (0x8017B778, 0x37FF000C, 'imm', '(int32_t)g_reg.chars', 'carousel: wrap below 0 (addic. r31,r31,12)'),
    (0x8017B91C, 0x2C1C000B, 'imm', CHARS_MINUS_1, 'carousel: wrap above the last type (cmpwi r28,11)'),
    (0x8017B924, 0x3BFCFFF4, 'imm', '-(int32_t)g_reg.chars', 'carousel: wrap above (addi r31,r28,-12)'),
    # 'taken by a player' words (game state 0x803B2CB4)
    (0x8017AF08, 0x3D20803B, 'imm', 'SNC_HA(g_reg.taken_flags)', 'taken flags (select left)'),
    (0x8017AF10, 0x3BA92CB4, 'imm', 'SNC_LO(g_reg.taken_flags)', 'taken flags (select left)'),
    (0x8017AF9C, 0x3D20803B, 'imm', 'SNC_HA(g_reg.taken_flags)', 'taken flags (select right)'),
    (0x8017AFA4, 0x3BA92CB4, 'imm', 'SNC_LO(g_reg.taken_flags)', 'taken flags (select right)'),
    (0x8017ACE0, 0x3D20803B, 'imm', 'SNC_HA(g_reg.taken_flags - 0x34u)', 'taken flags (focus, base - 0x34)'),
    (0x8017ACE4, 0x39292C80, 'imm', 'SNC_LO(g_reg.taken_flags - 0x34u)', 'taken flags (focus, base - 0x34)'),
    (0x8017B134, 0x393D0034, 'imm', '0x34 + ' + TAKEN_DELTA, 'taken flags (selection: game state + 0x34)'),
    (0x8003BA94, 0x390A0034, 'imm', '0x34 + ' + TAKEN_DELTA, 'taken flags (set when a player takes a type)'),
    (0x8003BBB4, 0x39290034, 'imm', '0x34 + ' + TAKEN_DELTA, 'taken flags (cleared)'),
    (0x801845A0, 0x3C60803B, 'imm', 'SNC_HA(g_reg.taken_flags)', 'taken flags (memset)'),
    (0x801845A8, 0x38632CB4, 'imm', 'SNC_LO(g_reg.taken_flags)', 'taken flags (memset)'),
    (0x801845AC, 0x38A00030, 'imm', '4 * (int32_t)g_reg.chars', 'taken flags (memset length, 12 words)'),
    # race setup
    (0x8004D234, 0x281E000B, 'imm', CHARS_MINUS_1, 'set a player\'s character (player kind 1): mount from the car list'),
    (0x8004D324, 0x281F000B, 'imm', CHARS_MINUS_1, 'set a player\'s character (player kind 2)'),
    (0x8005FA5C, 0x281F000B, 'imm', CHARS_MINUS_1, 'store a player\'s chosen character'),
    (0x80029324, 0x2C1E000B, 'imm', CHARS_MINUS_1, 'racer spawn loop: one pass per type'),
    (0x80028E44, 0x3D208033, 'imm', 'SNC_HA(g_reg.char_texnames)', 'texture names textures|Characters/%s.tex'),
    (0x80028E4C, 0x392981C8, 'imm', 'SNC_LO(g_reg.char_texnames)', 'texture names'),
    # loaded sound descriptor per type (12 words at 0x80361A00)
    (0x8008DAC0, 0x3940000C, 'imm', '(int32_t)g_reg.chars', 'sound slots: clear loop at boot'),
    (0x8002A820, 0x281F000B, 'imm', CHARS_MINUS_1, 'sound slots: unload loop between races'),
    (0x8008DAEC, 0x3D608036, 'imm', 'SNC_HA(g_reg.char_sounds)', 'sound slots'),
    (0x8008DAF4, 0x396B1A00, 'imm', 'SNC_LO(g_reg.char_sounds)', 'sound slots'),
    (0x80090F18, 0x3D208036, 'imm', 'SNC_HA(g_reg.char_sounds)', 'sound slots'),
    (0x80090F1C, 0x39291A00, 'imm', 'SNC_LO(g_reg.char_sounds)', 'sound slots'),
    (0x80093D04, 0x3D208036, 'imm', 'SNC_HA(g_reg.char_sounds)', 'sound slots'),
    (0x80093D0C, 0x39291A00, 'imm', 'SNC_LO(g_reg.char_sounds)', 'sound slots'),
    (0x80093D2C, 0x3D208036, 'imm', 'SNC_HA(g_reg.char_sounds)', 'sound slots'),
    (0x80093D34, 0x39291A00, 'imm', 'SNC_LO(g_reg.char_sounds)', 'sound slots'),
    (0x80093E10, 0x3D208036, 'imm', 'SNC_HA(g_reg.char_sounds)', 'sound slots'),
    (0x80093E18, 0x39291A00, 'imm', 'SNC_LO(g_reg.char_sounds)', 'sound slots'),
    # race HUD position list: pictures above 35 clear the racer's slot
    (0x80173220, 0x28050023, 'imm', '(int32_t)g_reg.hud_max_picture', 'HUD: highest racer picture'),
    # types without data of their own use their base type's fixed-size data
    (0x8005E970, 0x57292036, 'post', 'ctx->gpr[9] = SNC_SELREC_OFF(ctx->gpr[25], ctx->gpr[24]);',
     'select-screen model records (12 x 16 bytes in the object of 0x8005E640; extra types: registry RAM)'),
    (0x8005E270, 0x2816000B, 'imm', '(int32_t)g_reg.sel_last', 'select-model loader 0x8005DC2C: last type'),
    (0x8005E1AC, 0x3D40802B, 'pre', 'if (ctx->gpr[22] == 12u) registry_select_pass(ctx->gpr);',
     'select-model loader: extra types\' records in registry RAM'),
    (0x8005E36C, 0x281B000B, 'imm', '(int32_t)g_reg.sel_last', 'select-model cleanup 0x8005E2E0: last type'),
    (0x8005E304, 0x807D0000, 'pre', 'if (ctx->gpr[27] == 12u) registry_select_clean_pass(ctx->gpr);',
     'select-model cleanup: extra types\' records'),
    (0x8005E374, 0x3D208030, 'pre', 'if (g_reg.sel_saved) { ctx->gpr[28] = g_reg.sel_saved; g_reg.sel_saved = 0; }',
     'select-model cleanup: the object pointer back after the loop'),
    (0x8005EC24, 0x48000001 | ((0x801494D0 - 0x8005EC24) & 0x3FFFFFC), 'pre', 'registry_select_scale(ctx->gpr);',
     'select screen: place an instance (an extra type\'s select scale)'),
    (0x8002818C, 0x54841838, 'pre', 'ctx->gpr[4] = SNC_BASE(ctx->gpr[4]);', 'podium music (audio bank)'),
    (0x8005C23C, 0x7C9E2378, 'post', 'ctx->gpr[30] = SNC_BASE(ctx->gpr[4]);',
     'character interactions (12 x 31 count table 0x8034A000)'),
]
# tracks (devtools/thirteen.py track_patches): race count, arenas, mirror-mode items, selector widget arrays
SITES += [
    (0x80180FCC, 0x2C030018, 'imm', '(int32_t)g_reg.races', 'race selector: min(levels, 24) (cmpwi r3,24)'),
    (0x80180FD4, 0x38600018, 'imm', '(int32_t)g_reg.races', 'race selector: min(levels, 24) (li r3,24)'),
    (0x80060E80, 0x381F0018, 'imm', '(int32_t)g_reg.races', 'battle arena n = level n + races (addi r0,r31,24)'),
    (0x8017EF10, 0x39290018, 'imm', '(int32_t)g_reg.races', 'battle arena screen: level = arena + races (addi r9,r9,24)'),
    (0x801433EC, 0x3CA00008, 'imm', '(int32_t)(g_snc_res_arena >> 16)',
     'RwEngineInit resource arena size (lis r5,8): big skinned models need more than 512 KB'),
    # (the recompiler's 'imm' cannot replace an ori's immediate: the whole size is set after the ori instead)
    (0x80073D7C, 0x60844000, 'post', 'ctx->gpr[4] = g_snc_phys_heap;', 'Physics heap size (lis r4,31 / ori r4,r4,0x4000): custom tracks (level editor RE-E4)'),
    (0x80073EC8, 0x60844000, 'post', 'ctx->gpr[4] = g_snc_level_heap;', 'Level heap size (lis r4,31 / ori r4,r4,0x4000)'),
    (0x801056A0, 0xC0030068, 'pre',
     '{ extern void snc_cam_log(u32, u32, u32, u32); snc_cam_log((u32)ctx->gpr[3], mem_read32(ctx, ctx->gpr[3] + 0x14u), mem_read32(ctx, ctx->gpr[3] + 104u), (u32)ctx->lr); } '
     'if (g_snc_wide != 1.0f && ((u32)ctx->lr == 0x801442C8u ? mem_read32(ctx, (u32)ctx->gpr[29] + 24u) != 0u : mem_read32(ctx, ctx->gpr[3] + 0x14u) == 1u)) { union { uint32_t u; float f; } v_; '
     'v_.u = mem_read32(ctx, ctx->gpr[3] + 104u); if (v_.f > 0.0f && v_.f < 16.0f) { v_.f *= g_snc_wide; '
     'mem_write32(ctx, ctx->gpr[3] + 104u, v_.u); } }',
     'RwCameraSetViewWindow (lfs f0,104(r3) before the reciprocal): widescreen widens a perspective view window '
     '(from the camera sync 0x801442C4 the projection it is about to set, [r29 + 24] != 0: the one race camera '
     'switches 2D / 3D every frame and +0x14 still held the 2D pass type - the race was not widened, user 2026-11-28 '
     '"widescreen stretches the screen slightly compared to 4:3")'),
    (0x80181A18, 0x7C0000D0, 'post', 'ctx->gpr[0] = SNC_MIRROR(ctx->gpr[29]);',
     'selector item flag mirror (was item > 11: subfic / subfe / neg)'),
    (0x80181B10, 0x7C0000D0, 'post', 'ctx->gpr[0] = SNC_MIRROR(ctx->gpr[29]);', 'selector item flag mirror (2nd loop)'),
    (0x80182180, 0x2084000B, 'pre', 'g_reg.scratch = ctx->gpr[4];', 'selected item: keep the item (r4 is overwritten)'),
    (0x80182188, 0x7C8400D0, 'post', 'ctx->gpr[4] = SNC_MIRROR(g_reg.scratch);', 'selected item flag mirror'),
    (0x80181A6C, 0x907EFFA0, 'imm', '(int32_t)g_reg.sel_a - (int32_t)g_reg.sel_b', 'selector: A widget = B - (B - A)'),
    (0x80181B64, 0x907EFFA0, 'imm', '(int32_t)g_reg.sel_a - (int32_t)g_reg.sel_b', 'selector: A widget = B - (B - A)'),
]
NEW_TRACK = '%s >= 24u && %s < g_reg.races'      # a pack track's item (never true with the stock 24 races)
SITES += [
    (0x80180F78, 0x7C090040, 'pre', 'if (%s) ctx->gpr[0] = ctx->gpr[9] + 1u;' % (NEW_TRACK % (('ctx->gpr[9]',) * 2)),
     'IsItemUnlocked (race mode: item < 3 x (cups + 1)): pack tracks always unlocked'),
    (0x80182170, 0x7C802050, 'pre', 'g_reg.scratch = ctx->gpr[4];', 'selected picture: keep the item'),
    (0x80182170, 0x7C802050, 'post', 'if (%s) ctx->gpr[4] = g_reg.scratch - 11u;' % (NEW_TRACK % (('g_reg.scratch',) * 2)),
     'selected picture (item % 12): pack track 24 -> picture 13, 25 -> 14 (trackmenu slots)'),
    (0x80182EFC, 0x7C84F050, 'post', 'if (%s) ctx->gpr[4] = ctx->gpr[30] - 7u;' % (NEW_TRACK % (('ctx->gpr[30]',) * 2)),
     'list picture (loop 1): pack track 24 -> 17 (13..16 are the arenas)'),
    (0x80182FCC, 0x7C84F050, 'post', 'if (%s) ctx->gpr[4] = ctx->gpr[30] - 7u;' % (NEW_TRACK % (('ctx->gpr[30]',) * 2)),
     'list picture (loop 2)'),
    (0x80182EE4, 0x7C1E0040, 'pre', 'if (%s) ctx->gpr[0] = ctx->gpr[30] + 1u;' % (NEW_TRACK % (('ctx->gpr[30]',) * 2)),
     'list unlock (loop 1): pack tracks unlocked'),
    (0x80182FB4, 0x7C1E0040, 'pre', 'if (%s) ctx->gpr[0] = ctx->gpr[30] + 1u;' % (NEW_TRACK % (('ctx->gpr[30]',) * 2)),
     'list unlock (loop 2)'),
    (0x80181A6C, 0x907EFFA0, 'post', 'if (g_reg.sel_b != 0x1A8u) mem_write32(ctx, ctx->gpr[30], 0u);',
     'selector item loop: clear B[i] in the moved arrays (the template copy does not reach them)'),
    (0x80181B64, 0x907EFFA0, 'post', 'if (g_reg.sel_b != 0x1A8u) mem_write32(ctx, ctx->gpr[30], 0u);',
     'selector item loop 2: clear B[i]'),
]
for a, w in ((0x80181A04, 0x3BDF01A8), (0x80181AEC, 0x392901A8), (0x801821B4, 0x393F01A8), (0x80182C08, 0x393F01A8),
             (0x801831A4, 0x393F01A8)):
    SITES.append((a, w, 'imm', '(int32_t)g_reg.sel_b', 'selector: widget array B (pictures)'))
for a, w in ((0x80182BF4, 0x393F0148), (0x801831D4, 0x3BDF0148), (0x801822DC, 0x387D0148), (0x80182504, 0x387D0148),
             (0x80182960, 0x81230148), (0x80182D84, 0x38630148), (0x80182E74, 0x3BFD0148), (0x80182F4C, 0x3BFD0148)):
    SITES.append((a, w, 'imm', '(int32_t)g_reg.sel_a', 'selector: widget array A (texts)'))
# CUSTOM CUPS (port/runtime/cups.c, level editor plan RE-E16): cup packs are cups 8.. after the game's 8
SITES += [
    (0x80174488, 0x7C63482E, 'pre', '{ extern u32 cups_map(u32); ctx->gpr[3] = cups_map(ctx->gpr[3] >> 2) << 2; }',
     'GetLevel 0x80174480: lwzx r3, r3, r9 (r3 = index x 4): in a cup, a custom cup\'s levels are its own tracks'),
    (0x80180FB8, 0x2C030008, 'imm', '(int32_t)(8u + g_snc_cups)', 'cup selector: min(cups, 8) (cmpwi r3,8)'),
    (0x80180FC0, 0x38600008, 'imm', '(int32_t)(8u + g_snc_cups)', 'cup selector: min(cups, 8) (li r3,8)'),
    (0x80180F5C, 0x7FDEF114, 'post', 'if (ctx->gpr[0] >= 8u) ctx->gpr[30] = 0;',
     'IsItemUnlocked 0x80180F24, cup mode (locked: item >= won cups + 1, r0 = item): custom cups unlocked'),
    (0x800308C8, 0x5529F87E, 'post', 'if (ctx->gpr[9] > 8u) ctx->gpr[9] = 0;',
     'cup won 0x800308BC: r9 = (level + 1) / 3, bit r9 - 1 set in the save\'s won cups (8 bits; bit 8 is another '
     'unlock): a custom cup (9 ..) sets none'),
]
for a, w, k in ((0x801820A0, 0x7FC4F378, 0), (0x80182100, 0x389E0001, 1), (0x80182130, 0x389E0002, 2)):
    SITES.append((a, w, 'post', '{ extern u32 cups_picture(u32, u32, u32); ctx->gpr[4] = cups_picture(mem_read32(ctx, (u32)ctx->gpr[31] + 560u), %d, (u32)ctx->gpr[4]); }' % k,
                  'cup menu race picture %d (0x80182080: (item & 3) x 3 + k): a custom cup\'s track\'s picture' % k))
for a, k in ((0x801820B8, 0), (0x80182118, 1), (0x80182148, 2)):
    SITES.append((a, 0x7C8400D0, 'post', '{ extern u32 cups_mirror(u32, u32, u32); ctx->gpr[4] = cups_mirror(mem_read32(ctx, (u32)ctx->gpr[31] + 560u), %d, (u32)ctx->gpr[4]); }' % k,
                  'cup menu race picture %d mirror flag (item > 3)' % k))
# widescreen pause gate: the frame function's own paused test, at its start (gx.c snc_frame_pause)
SITES.append((0x8002DFEC, 0x3BB700A0, 'post', '{ extern void snc_frame_pause(CPUState*, u32); snc_frame_pause(ctx, (u32)ctx->gpr[29]); }',
              'frame function 0x8002DFBC: r29 = game + 160; paused = [[r29 + 364] + 160] || [r29 + 400]'))
# netplay ticks (net.c): the main loop's measured frame time (stfs f1, 16(r1)) -> exactly 1/60 s in tick mode
SITES.append((0x800B4F50, 0xD0210010, 'post', '{ extern u32 net_frame_dt(u32); mem_write32(ctx, (u32)ctx->gpr[1] + 16u, net_frame_dt(mem_read32(ctx, (u32)ctx->gpr[1] + 16u))); }',
              'main loop 0x800B4ED8: frame time of the pass (OSGetTick difference as seconds)'))
# MENU STEPS BY TIME (user 2026-11-28: "Character and track select screen has faster rotation with higher refresh
# rate", "sound settings move too fast"; limiting the menus to 60 Hz was a band-aid): the game's menus pass the real
# frame time to their buttons, but these steps are a fixed amount per frame - x 60 / the refresh rate (vi.c
# snc_menu_step), so they keep their speed at any rate and move smoother
# the character carousel's slide (EntityStructureCharacterProfileSelector +0x1E0: the offset a new racer slides in
# from, x 0.9 a frame - user 2026-11-28: "the carousel wheel that spins when changing which racer to select"): x the
# factor to the power 60 / the rate per frame (vi.c snc_menu_decay, after the multiply)
for a, w, fk in ((0x8017BC94, 0xEFFF02F2, 11), (0x8017B73C, 0xEFFF0032, 0)):
    SITES.append((a, w, 'post', '{ extern double snc_menu_decay(double, double); ctx->fpr[31] = (float)snc_menu_decay(ctx->fpr[31], ctx->fpr[%d]); }' % fk,
                  'character selector slide offset +0x1E0: fmuls f31, f31, f%d (the ease a frame)' % fk))
# THE SOUND OPTIONS KEEP WHAT WAS SET (user 2026-11-28: "Make it save when you leave the sound settings screen. Do not
# bind it to controller inputs"): the screen (0x8016F3A4) keeps the volumes it opened with at +84 (music) / +88 (sound
# effects) and its cancel - the way out but A on a volume row - put them back (0x8016F3DC: SetMusicVolume 0x8006EBCC /
# SetSfxVolume 0x8006EBA8 from those). Before the cancel reads them, they are set to the volumes now (the game's own,
# r13-32488 music / r13-32492 effects, as its sliders set them): leaving the screen any way keeps them, and the next
# memory card save stores them (it reads the game's volumes then, 0x80183CB8).
# online: a character picked stays pickable for the other players (user 2026-11-29: "Same character should be able to
# be selected by multiple players") - its taken flag is not set in a host / client session (netmgr.c)
SITES.append((0x8003BA9C, 0x38000001, 'post', '{ extern int snc_online_dupes(void); if (snc_online_dupes()) ctx->gpr[0] = 0; }',
              'character sync select 0x8003B9FC: li r0, 1 (the taken flag stored next)'))
# ... and the race setup keeps it: a player whose character is player 1's got a random other one (0x8002921C: lbz r0,
# 38(r30) / cmpw r3, r0) - online the comparison never matches (user 2026-11-29: "the game still forces a different
# character to other players when the race starts")
SITES.append((0x80029234, 0x881E0026, 'post', '{ extern int snc_online_dupes(void); if (snc_online_dupes()) ctx->gpr[0] = ctx->gpr[3] ^ 0x100u; }',
              'race setup 0x800291F4: lbz r0, 38(r30) (player 1 character, compared with this player)'))
# (tests) SNC_SNDPLAY=1: every sound played (0x8006EFCC: number, source entity, bank) - netmgr.c snc_sndplay_log
SITES.append((0x8006EFCC, 0x9421FFE0, 'pre', '{ extern void snc_sndplay_log(CPUState*); snc_sndplay_log(ctx); }',
              'play a sound 0x8006EFCC: stwu r1, -32(r1)'))
SITES.append((0x80091F4C, 0x907E01DC, 'pre', '{ extern void snc_sndprof_log(CPUState*, int); snc_sndprof_log(ctx, 0); }',
              '(tests) sound profile of a character object 0x80091F20: stw r3, 476(r30)'))
SITES.append((0x80091FD0, 0x907E01E0, 'pre', '{ extern void snc_sndprof_log(CPUState*, int); snc_sndprof_log(ctx, 1); }',
              '(tests) its sound script instance: stw r3, 480(r30)'))
# online: a character's sound profile (its voice lines, its kart's sounds) gets room for 4 users - the game made room
# for 1 (one racer per character), and a second racer on the same character got no sound at all (0x8007F7D4 returned
# 0: user 2026-11-29 "Client's racer had no sounds nor voicelines" with both on Donkey)
SITES.append((0x8007E224, 0x38A00001, 'post', '{ extern int snc_online_dupes(void); if (snc_online_dupes()) ctx->gpr[5] = 4; }',
              'sound profile 0x8007E208: li r5, 1 (its instance pool: one entry)'))
# the grid by the standings (race 2 / 3 of a cup: 0x80028C3C): the slot at standing p (0x8018793C, the HUD's position
# list - its entries go by character) came twice for two racers on one character, and another racer was never put on
# the grid (user 2026-11-29: "Client spawned inside shrek this time") - a slot that came already is replaced by the
# first one not placed yet (netmgr.c)
SITES.append((0x80028C54, 0x7C7D1B78, 'post', '{ extern u32 snc_grid_slot(u32, u32, u32); ctx->gpr[29] = snc_grid_slot((u32)ctx->gpr[29], (u32)ctx->gpr[30], (u32)ctx->gpr[27]); }',
              'race setup grid by standings: or r29, r3, r3 (the slot at standing r30)'))
# ... and the grid by a shuffled order (0x80028BC4 game type 4, 0x80028CE8 races / first race): the slot's grid
# position came out twice with two racers on one character - one racer on another's spot, one spot empty (user
# 2026-11-29: "Spawn positions are not fixed. This time Shrek spawned inside one of the players") - a position that
# came already is replaced by the first one free (netmgr.c snc_grid_pos)
SITES.append((0x80028BC4, 0x7C99F8AE, 'post', '{ extern u32 snc_grid_pos(u32, u32, u32, u32); ctx->gpr[4] = snc_grid_pos((u32)ctx->gpr[4], (u32)ctx->gpr[31], (u32)ctx->gpr[27], (u32)ctx->gpr[30]); }',
              'race setup grid (type 4): lbzx r4, r25, r31 (slot r31 grid position)'))
SITES.append((0x80028CE8, 0x7C99E8AE, 'post', '{ extern u32 snc_grid_pos(u32, u32, u32, u32); ctx->gpr[4] = snc_grid_pos((u32)ctx->gpr[4], (u32)ctx->gpr[29], (u32)ctx->gpr[27], (u32)ctx->gpr[30]); }',
              'race setup grid (shuffled): lbzx r4, r25, r29 (slot r29 grid position)'))
for a, k in ((0x8007FCFC, 0), (0x8007FD30, 1), (0x8007FD64, 2), (0x8007FD98, 3)):
    SITES.append((a, 0x9421FFF8, 'pre', '{ extern void snc_sndscript_log(CPUState*, int); snc_sndscript_log(ctx, %d); }' % k,
                  '(tests) a sound script started on an instance: stwu r1, -8(r1)'))
# an action's sound that comes too late (the hurt line after a spin-out): none (smooth.c smooth_late_sound; the beq
# at 0x8004B70C skips the sound when r4 is 0)
SITES.append((0x8004B704, 0x808B01E0, 'post', '{ extern int smooth_late_sound(u32, u32); if (smooth_late_sound((u32)ctx->gpr[27], (u32)ctx->gpr[30])) ctx->gpr[4] = 0; }',
              'action start 0x8004B64C: lwz r4, 480(r11) (the instance its sound plays on)'))
SITES.append((0x8007E54C, 0x9421FFE8, 'pre', '{ extern void snc_sndscript_log(CPUState*, int); snc_sndscript_log(ctx, 9); }',
              '(tests) a sound script entry stopped: stwu r1, -24(r1)'))
# online: a character's sound set is kept per kind - this PC's own racer's (its attack voice, ...) and the others' -
# the game keeps one per character (0x80093D18: the first racer's kind): with two racers on one character the own
# racer could get the others' set (user 2026-11-29: "the client itself can't hear the attack") - netmgr.c
SITES.append((0x80093D18, 0x9421FFE8, 'pre', '{ extern void snc_char_sound_kind(CPUState*); snc_char_sound_kind(ctx); }',
              'character sound set lookup 0x80093D18(object, type, load): stwu r1, -24(r1)'))
# online: every human racer gets the players' sound set (its attack voice ...), as offline - the game gave it only to
# this PC's own racer, so another player's attack had no voice here (user 2026-11-29: "the host can't hear the client
# doing the voice"); 0x800484D4 is only the sound set's choice (its one caller 0x80093DD8)
SITES.append((0x80048514, 0x7C691914, 'post', '{ extern int snc_online_dupes(void); if (snc_online_dupes()) ctx->gpr[3] = mem_read32(ctx, (u32)ctx->gpr[31] + 2728u) ? 1u : 0u; }',
              'sound set kind 0x800484D4 (online: own racer): adde r3, r9, r3'))
# online: the start spot the host's grid gives a racer (0x8004DA98(racer, matrix, 1) from the grid: 0x80028BD8 / C88 /
# CFC) goes to its player - its PC holds its kart there (user 2026-11-29: "Client still spawns on the wrong spot
# sometimes": the client held its kart wherever it first saw it) - netmgr.c snc_grid_spot
SITES.append((0x8004DA98, 0x9421FFE8, 'pre', '{ extern void snc_grid_spot(CPUState*); snc_grid_spot(ctx); }',
              'a racer placed 0x8004DA98: stwu r1, -24(r1)'))
SITES.append((0x8016F3F0, 0xC03E0054, 'pre',
              'mem_write32(ctx, (u32)ctx->gpr[30] + 84u, mem_read32(ctx, (u32)ctx->gpr[13] - 32488u)); '
              'mem_write32(ctx, (u32)ctx->gpr[30] + 88u, mem_read32(ctx, (u32)ctx->gpr[13] - 32492u));',
              'sound options cancel 0x8016F3DC: lfs f1, 84(r30) - the volumes it restores are the current ones'))
for a, side in ((0x80176E30, 'left'), (0x80176EF0, 'right')):
    SITES.append((a, 0xC01F0158, 'post', '{ extern double snc_menu_step(void); ctx->fpr[0] = (float)(ctx->fpr[0] * snc_menu_step()); }',
                  'slider ' + side + ' step: lfs f0, 344(r31) (its value +340 moves by +344 a repeat)'))
# the physics step's return: per-step kart log for logic comparisons (input.c snc_steplog; only with SNC_KARTLOG)
SITES.append((0x801C48A4, 0x4E800020, 'pre', '{ extern void snc_steplog(void); snc_steplog(); }',
              'physics step 0x801C4230: blr'))
# own full screen per player (views.c; PC_PORT_PLAN 7.7): view loop head / exit, the 3-player quarter clear
SITES.append((0x8002E0B8, 0x83DA0000, 'post', '{ extern u32 snc_view_loop(CPUState*, u32, u32, u32, u32); ctx->gpr[30] = snc_view_loop(ctx, (u32)ctx->gpr[25], (u32)ctx->gpr[30], (u32)ctx->gpr[28], (u32)ctx->gpr[23]); }',
              'frame function 0x8002DFBC: view loop head, r30 = the slot\'s player, r28 = display manager, r23 = game'))
SITES.append((0x8002E344, 0x3D20802C, 'pre', '{ extern void snc_view_exit(CPUState*); snc_view_exit(ctx); }',
              'view loop exit: the 2D pass follows'))
SITES.append((0x8002E380, 0x2C000003, 'pre', '{ extern int snc_view_full(void); if (snc_view_full()) ctx->gpr[0] = 0u; }',
              'cmpwi r0, 3: the 3-player game clears the unused quarter'))
# own full screen: the racer camera's FOV as in single player (74 degrees + the speed widening; split screen 55)
SITES.append((0x8004B040, 0x28030001, 'pre', '{ extern int snc_view_full(void); if (snc_view_full()) ctx->gpr[3] = 1u; }',
              'racer camera FOV 0x8004AFEC: cmplwi r3, 1 after the local player count 0x800283E0 (<= 1: 74, else 55)'))
# best-time records: pack characters stored as 0x80 | k, the stock default marker 12 shows no icon (registry.h)
SITES.append((0x80185090, 0x9B29000C, 'post', 'mem_write8(ctx, (u32)ctx->gpr[9] + 12u, (u8)SNC_REC_ENC(ctx->gpr[25]));',
              'records: character byte written (stb r25,12(r9))'))
SITES.append((0x801855B0, 0x881F000C, 'post', 'ctx->gpr[0] = SNC_REC_DEC(ctx->gpr[0]);',
              'records: character byte read (lbz r0,12(r31))'))
SITES.append((0x8018564C, 0x7F23CB78, 'pre', 'if (g_reg.chars > 12u && mem_read32(ctx, (u32)ctx->gpr[30]) == 0xFFu) ctx->gpr[25] = 0;',
              'records: a default record (no character) gets no icon'))
# HUD item icon (EntityHUDPickup +0x94, the shown icon's button): a use that leaves uses (the player's message 45 ->
# 0x80171718 -> 0x80173D14) pulses the icon and then set +0x94 = 0 without hiding it, so the last use's hide
# (message 44 -> 0x80173CC8) found nothing and the icon stayed on screen. Only Clobberin' Time has more than one use
# (m_nAmount 3; the others' are commented out in template_pickups), so the shipped game never ran it. Now the pulse
# keeps +0x94 (li r0,0 before stw r0,148(r31) loads the icon instead): the icon stays while uses are left and the
# last use hides it (2026-12-04).
SITES.append((0x80173D50, 0x38000000, 'post', 'ctx->gpr[0] = mem_read32(ctx, (u32)ctx->gpr[31] + 148u);',
              'HUD item icon: a use with uses left keeps the icon (Clobberin\' Time)'))
# EntityStaticCharacterList m_uDebugPlayerCount (+0x80 after the 12 pointers): its 8 readers
for a in (0x80027E04, 0x80028488, 0x80029584, 0x80029690, 0x80029FEC, 0x8002E6AC, 0x8002F08C, 0x8002F200):
    SITES.append((a, None, 'imm', '(int32_t)SNC_CHARLIST_COUNT_OFF', 'character list: m_uDebugPlayerCount'))


def main():
    d = open(DOL, 'rb').read()
    hdr = struct.unpack('>64I', d[:0x100])

    def word(a):
        for i in range(18):
            off, addr, size = hdr[i], hdr[18 + i], hdr[36 + i]
            if size and addr <= a < addr + size:
                return struct.unpack_from('>I', d, off + a - addr)[0]
        raise SystemExit('%08X is not in the DOL' % a)
    lines = ['# generated by tools/registry_patches.py: ADDR imm|pre|post WORD text (see port/runtime/registry.h)']
    for a, expect, kind, text, why in sorted(SITES):
        w = word(a)
        if expect is None:
            if w >> 26 != 32 or w & 0xFFFF != 0x80:
                raise SystemExit('%08X: %08X is not lwz rX,0x80(rY)' % (a, w))
        elif w != expect:
            raise SystemExit('%08X: found %08X, expected %08X (%s)' % (a, w, expect, why))
        lines.append('# %s' % why)
        lines.append('%08X %s %08X %s' % (a, kind, w, text))
    text = '\n'.join(lines) + '\n'
    try:
        old = open(OUT, newline='').read()
    except OSError:
        old = None
    if text != old:     # unchanged: keep the time stamp (port/build.sh regenerates when an input is newer)
        open(OUT, 'w', newline='\n').write(text)
    print('%d patches -> %s%s' % (len(SITES), OUT, '' if text != old else ' (unchanged)'))


if __name__ == '__main__':
    main()
