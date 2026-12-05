"""Giant Gingy assets in G4IP52_mod/files/Packfile.dat.

The pack's file table is full (it runs to the first file's data at 0xF000), so no new file can be added. Mongo's
texture ('Mongo', 256x256, from the Suburbs level dictionary) is appended to Gingy's character dictionary
`textures/characters/charactergingerbreadman.tex`. That dictionary loads only when Gingy or character 13 races
(character 13 uses Gingy's texture name), and Gingy's own textures are unchanged.

pak.put writes new data at the end of the pack and only changes the table, so the original file table is saved
once as Packfile.table.orig; --restore puts it back (the pack then reads exactly as before).

  python devtools/giantgingy_assets.py            add the texture (does nothing if it is already there)
  python devtools/giantgingy_assets.py --restore  original file table back
"""
import os
import struct
import zlib
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pak import Pak
import mongoskin
import rwtex
import trmclips

PACK = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                    'G4IP52_mod', 'files', 'Packfile.dat')
TABLE_BACKUP = PACK.replace('Packfile.dat', 'Packfile.table.orig')
GINGY_TEX = 'gcn/textures/characters/charactergingerbreadman.tex'
SUBURBS_TEX = 'gcn/textures/r04_suburbs/r04_suburbs.tex'
# Hidden mount: Gingy's cupcake horse with zero-area triangles (see hidden()), stored over the unused debug model
# models|debug/dbgcube.trm (no code or text names it); it keeps its own clips (its jump clip lets the racer jump).
# Tries that failed: no mesh at all (AnimMongoPath.trm) left rider and mount unposed (the racer is only posed while
# the mount counts as visible); the atomics' render flag cleared or material alpha 0 still drew; a flattened Mongo
# copy playing 'walk' for everything could not jump.
HIDDEN_MOUNT = 'gcn/models/debug/dbgcube.trm'
# Mongo's model with more clips (devtools/trmclips.py), stored over the unused debug model
# models|debug/dbgsphere.trm and used both as character 13's rider model and as its select-screen model (which plays
# 'idle'). AnimMongo.trm itself stays as shipped (Suburbs' giant uses it). Clips: his own 'walk'; 'idle' (full
# body: lab technician's upper body + Mongo's walk stance); the rest from Gingy's rider model, upper body (spine, arms, head), so
# his legs keep their own motion: jumps, victory, spin, boost, freeze and the interaction clips Gingy's interaction
# entries ask for. Copied channels take the source rotations with Mongo's own bone offsets (from his walk). The menu textures
# (incl. every select model's) are in textures/structure/structure.tex, which gets 'Mongo' too.
SELECT_MODEL = 'gcn/models/debug/dbgsphere.trm'
GINGY_RIDER = 'gcn/models/charactergingerbreadman.trm'
GINGY_SELECT = 'gcn/models/structurecharactergingerbreadman.trm'
LABTECH = 'gcn/models/creaturelabtech.trm'
STANCE_T = 3.65                     # seconds into Mongo's walk: both thighs nearly vertical
# retarget direction chain (bone -> the child it should aim at); arms by hash: 8 -> 9 -> 10, 11 -> 12 -> 13
MONGO_CHAIN = {0x93303905: 0xBC28163A, 0xBC28163A: 0xBB2814A7, 0xBB2814A7: 0x9D2E551A,
               0x64AB9689: 0x4CDEED50, 0x4CDEED50: 0x169CAF0C, 0x2BE4B883: 0xCAB75D8E, 0xCAB75D8E: 0x0764575E,
               0x054B084B: 0xD11E369A, 0x9E0AAA9D: 0xE66732A0}
JUMP_CLIPS = ('jumpfromidle', 'jumpfromrun', 'freefall', 'landfromjump')   # legs from Gingy too (knees lift)
MONGO_WHOLE = {0x9D2E551A}            # head: whole rotation carried over (facing), see trmclips.retarget
WALK_LEG_CLIPS = ('boost',)   # played by a rider SLOT (not an interaction): need legs; see _boost_loop_keys
MAIN_SLOT_CLIPS = ('jumpfromidle', 'jumpfromrun', 'freefall', 'landfromjump', 'victory', 'spin', 'freeze')
MONGO_UPPER = ('x_spine1', 'x_spine2', 'x_head')   # by name; the arm bones are added by hash below
MONGO_ARMS = (0x64AB9689, 0x4CDEED50, 0x169CAF0C, 0x2BE4B883, 0xCAB75D8E, 0x0764575E)   # bones 8-10, 11-13
UPPER_CLIPS = ('jumpfromidle', 'jumpfromrun', 'freefall', 'landfromjump', 'victory', 'spin', 'boost', 'freeze',
               'shakefist', 'lookbackleft', 'lookbackright', 'meleeswing', 'meleethrow', 'softknockleft',
               'softknockright', 'neutral')
# Thelonius donor (2026-11-15): Mongo's clip name (the slot names CHAR13 points at) <- Thelonius's clip
THELONIUS = 'gcn/models/characterthelonius.trm'
THELONIUS_DONOR = True
THELONIUS_CLIPS = (('idle', 'idle'), ('jumpfromidle', 'jumpfromidlestart'), ('jumpfromrun', 'jumprunstart'),
                   ('freefall', 'runfreefall'), ('landfromjump', 'jumprunland'), ('victory', 'victory'),
                   ('spin', 'spin'), ('boost', 'boost'), ('freeze', 'freeze'), ('shakefist', 'shakefist'),
                   ('lookbackleft', 'lookbackleft'), ('lookbackright', 'lookbackright'),
                   ('meleeswing', 'meleeswing'), ('meleethrow', 'meleethrow'), ('softknockleft', 'softknockleft'),
                   ('softknockright', 'softknockright'), ('neutral', 'idle'))   # Thelonius has no 'neutral'
WHOLE_BODY_CLIPS = ('idle', 'jumpfromidle', 'jumpfromrun', 'freefall', 'landfromjump')
BONE_GAIN_ARMS, BONE_GAIN_TORSO = 0.75, 0.6   # share of Thelonius's motion Mongo takes (a giant moves less)
CLIP_GAIN = {'spin': 0.3, 'meleeswing': 0.8, 'meleethrow': 0.8, 'softknockleft': 0.8, 'softknockright': 0.8}
CLIP_SMOOTH = {'spin': 3, 'meleeswing': 2, 'meleethrow': 2}
# (fade in, fade out) seconds to / from Mongo's walk stance; loops and holds none; default 0.2 / 0.2
CLIP_FADE = {'idle': (0, 0), 'neutral': (0, 0), 'freefall': (0, 0), 'freeze': (0, 0),
             'jumpfromidle': (0.1, 0), 'jumpfromrun': (0.1, 0), 'landfromjump': (0, 0.25),
             'victory': (0.2, 0.2), 'spin': (0.2, 0.3)}
CLIP_STRETCH = {'victory': 1.3}               # slower, heavier (after the fades)
# time warps (old -> new seconds, trmclips.retime): the look-backs turned in 0.23 s (user, 2026-11-17: "the turn to
# look back is too fast"): turn-in 0.45 s, hold kept (0.24 s), turn back a little calmer (0.26 s); 0.7 -> 0.95 s
CLIP_RETIME = {n: [(0.0, 0.0), (0.233, 0.45), (0.467, 0.69), (0.7, 0.95)] for n in ('lookbackleft', 'lookbackright')}
MONGO_REWEIGHT = True   # symmetric limb skin weights (devtools/mongoskin.reweight_limbs; user approved 2026-11-17
#                         after the rig audit: his right arm bent from mid upper arm, his left leg was 50/50 below
#                         the knee). AnimMongo.trm itself stays as shipped (Suburbs' giant); only the mod's copy.


MONGO_MIRROR = True     # his right half rebuilt as a mirror of his left (devtools/mongomesh.py; user, 2026-11-17:
#                         "smooth out mongo's right arm the same way the left arm currently is")
SHOULDER_SMOOTH = 12    # smoothing passes (12 at 0.3 kept per pass: compared with 6 in close-ups) on the shoulder weights (mongoskin.smooth_shoulders; user 2026-11-17:
#                         "armpits and arms ... break when he lifts his hands"); 0 = off


# HIS right armpit (code *_L; user, 2026-11-17: "Right arm still needs fixing. There's a hole"): even after the
# smoothing, triangles there folded inside out when the arm went up (his two armpits are built from differently
# shaped triangles, so mirroring his left side's weights did not help). devtools/unfold_armpit.py searched these
# vertices' weights (shoulder: spine2 / upper arm; inner elbow: upper arm / forearm) so nothing folds in the
# stance, roar, highest arms, coil and chest pound (8 small flips left over 5 poses). {} = off.
ARMPIT_R_WEIGHTS = {   # {vertex: (bone, bone, weight of the second)}
    99: (7, 11, 0.07), 101: (7, 11, 0.125), 103: (7, 11, 0.375), 104: (7, 11, 0.258), 105: (7, 11, 0.508), 106: (7, 11, 0.477),
    107: (7, 11, 0.664), 109: (7, 11, 0.844), 110: (7, 11, 0.875), 111: (11, 12, 0.125), 112: (11, 12, 0.125), 113: (11, 12, 0.375),
    114: (11, 12, 0.562), 115: (11, 12, 0.875), 116: (11, 12, 0.938), 117: (11, 12, 1.0), 118: (11, 12, 1.0), 119: (11, 12, 1.0),
    120: (11, 12, 1.0), 121: (11, 12, 1.0), 122: (11, 12, 1.0), 123: (11, 12, 1.0), 124: (11, 12, 1.0), 125: (11, 12, 1.0),
    126: (11, 12, 1.0), 127: (11, 12, 1.0), 134: (11, 12, 0.406), 135: (11, 12, 0.07), 136: (11, 12, 0), 137: (7, 11, 0.688),
    138: (7, 11, 0.688), 139: (7, 11, 0.562), 140: (7, 11, 0.562), 141: (7, 11, 0.562), 142: (7, 11, 0.375), 143: (7, 11, 0.375),
    144: (7, 11, 0.125), 275: (7, 11, 0.234), 278: (7, 11, 0.875), 279: (11, 12, 0.375), 280: (11, 12, 0.562), 281: (11, 12, 0.992),
    282: (11, 12, 1.0), 283: (11, 12, 1.0), 284: (11, 12, 1.0), 285: (11, 12, 1.0), 286: (11, 12, 1.0), 288: (11, 12, 1.0),
    289: (11, 12, 1.0), 290: (11, 12, 0.5), 291: (11, 12, 0), 292: (7, 11, 0.75), 293: (7, 11, 0.469), 294: (7, 11, 0.219),
    323: (7, 11, 0.375), 324: (7, 11, 0.656), 325: (7, 11, 0.688), 326: (11, 12, 0.375), 327: (11, 12, 0.75), 328: (11, 12, 0.992),
    329: (11, 12, 1.0), 330: (11, 12, 1.0), 404: (7, 11, 0.125), 405: (7, 11, 0.438), 406: (7, 11, 0.375), 407: (7, 11, 0.562),
    408: (11, 12, 0.133), 413: (11, 12, 1.0), 414: (11, 12, 1.0), 415: (11, 12, 1.0), 416: (11, 12, 1.0), 417: (11, 12, 1.0),
    418: (11, 12, 0.938), 419: (11, 12, 0.562), 420: (11, 12, 0.25), 421: (7, 11, 0.898), 422: (7, 11, 0.75), 423: (7, 11, 0.617),
    424: (7, 11, 0.438), 425: (7, 11, 0.227), 426: (7, 11, 0.102), 530: (7, 11, 0.047), 531: (7, 11, 0.172), 532: (7, 11, 0.375),
    534: (7, 11, 0.727), 535: (7, 11, 0.875), 536: (11, 12, 0.188), 537: (11, 12, 0.438), 538: (11, 12, 1.0), 539: (11, 12, 1.0),
    542: (11, 12, 1.0), 544: (11, 12, 1.0), 545: (11, 12, 1.0), 549: (11, 12, 0.156), 550: (7, 11, 0.5), 551: (7, 11, 0.625),
    552: (7, 11, 0.562), 553: (7, 11, 0.109), 650: (7, 11, 0.25), 651: (7, 11, 0.562), 652: (7, 11, 0.664), 653: (7, 11, 1.0),
    654: (11, 12, 0.312), 655: (11, 12, 0.438), 656: (11, 12, 0.75), 657: (11, 12, 1.0), 658: (11, 12, 1.0), 659: (11, 12, 1.0),
    660: (11, 12, 1.0), 664: (11, 12, 1.0), 665: (11, 12, 1.0), 666: (11, 12, 1.0), 670: (11, 12, 0.172), 671: (7, 11, 0.5),
    672: (7, 11, 0.562), 673: (7, 11, 0.312), 713: (7, 11, 0.812), 714: (7, 11, 0.75), 716: (11, 12, 0.164), 717: (7, 11, 0.625),
    834: (11, 12, 0.586), 835: (11, 12, 0.961), 836: (11, 12, 1.0), 837: (11, 12, 1.0), 838: (11, 12, 1.0), 839: (11, 12, 1.0),
    840: (11, 12, 1.0), 841: (11, 12, 0.938), 842: (11, 12, 0.812), 843: (11, 12, 1.0), 844: (11, 12, 1.0),
}


def mongo_source(data):
    """Mongo's model as the mod uses it (rider and select model, pose editor, preview tools): the shipped
    AnimMongo.trm with the skin fixes switched on here."""
    if MONGO_REWEIGHT:
        data = mongoskin.reweight_limbs(data)[0]
    if SHOULDER_SMOOTH:
        data = mongoskin.smooth_shoulders(data, SHOULDER_SMOOTH)[0]
    if ARMPIT_R_WEIGHTS and not MONGO_MIRROR:            # (the mirror below replaces his right side anyway)
        # bones by index in AnimMongo.trm: 7 x_spine2, 11 upperarm_L, 12 forearm_L (his right arm)
        data = mongoskin.set_weights(data, {i: ([a, b], [128 - int(round(128 * f)), int(round(128 * f))])
                                            for i, (a, b, f) in ARMPIT_R_WEIGHTS.items()})
    if MONGO_WRISTS:
        data = mongoskin.reskin(data)[0]
    if MONGO_MIRROR:                                       # his right half = mirror of his left (mongomesh)
        import mongomesh
        m = trmclips.Trm(data)
        walk = m.clip('walk')
        st = mongo_stance(m, walk, trmclips.bone_offsets(walk))
        W = trmclips._pose(m, trmclips._rig(m), {bh: (typ, ks) for bh, typ, ks in st['channels']}, 0.0)
        data = mongomesh.mirror_left(data, W)[0]
    return data


MONGO_WRISTS = False    # True: his hand vertices follow the hand bones (devtools/mongoskin.py). Tried 2026-11-16;
#                         the user went back to the stock skin (hands = forearm tips, posed with `reach`)


def mongo_model(mongo, gingy_rider, labtech, thelonius=None):
    """Mongo + clips. Poses are retargeted by world bone directions (trmclips.retarget): the rigs share bone names
    but not rest poses (Gingy rests in a T-pose, Mongo mid-stride), and copying rotations (with or without the rest
    difference) broke him. Gingy's clips are seated (rider), so only their upper body is used; the legs and pelvis of
    every main-slot clip hold Mongo's own walk stance (STANCE_T, both thighs nearly vertical)."""
    mongo = mongo_source(mongo)
    m = trmclips.Trm(mongo)
    upper = {trmclips.fnv1a(n) for n in MONGO_UPPER} | set(MONGO_ARMS)
    legs = set(m.bones) - upper
    assert upper <= set(m.bones) and len(legs) == 5, 'bone hashes'
    own = trmclips.bone_offsets(m.clip('walk'))          # Mongo's bone offsets (every named bone has one)
    assert set(own) == set(m.bones), 'offsets'
    walk = m.clip('walk')
    rider, lab = trmclips.Trm(gingy_rider), trmclips.Trm(labtech)
    # held rotations: the head at the average of its walk keys (facing ahead; the lab technician's idle turned it
    # too far left), and for jumps the torso of the walk stance (Gingy's rider leans forward: Mongo belly-flopped)
    HEAD, PELVIS, SPINE1, SPINE2 = 0x9D2E551A, 0x93303905, 0xBC28163A, 0xBB2814A7
    wk = {bh: (typ, keys) for bh, typ, keys in walk['channels']}
    hq = [trmclips.key_quat(k) for _, k in wk[HEAD][1]]
    hq = [q if sum(a * b for a, b in zip(q, hq[0])) >= 0 else tuple(-x for x in q) for q in hq]
    avg = [sum(q[i] for q in hq) for i in range(4)]
    nrm = sum(x * x for x in avg) ** 0.5
    head = tuple(x / nrm for x in avg)
    torso = {HEAD: head, SPINE2: trmclips.bind_rotations(m)[SPINE2]}
    for bh in (PELVIS, SPINE1):
        torso[bh] = trmclips._sample(wk[bh][1], STANCE_T, wk[bh][0])[0]
    if THELONIUS_DONOR:
        return mongo_model_thelonius(m, walk, own, upper, legs, thelonius, rider)
    li = trmclips.retarget(lab, lab.clip('idle'), m, upper, own, chain=MONGO_CHAIN, hold={HEAD: head})
    clips = [walk, trmclips.compose('idle', li['seconds'], [], li['channels'],
                                    trmclips.still(walk, STANCE_T, legs, li['seconds']))]
    for n in UPPER_CLIPS:
        lifted = n in JUMP_CLIPS and n != 'landfromjump'      # the landing ends on the standing legs
        out = set(m.bones) if lifted else upper
        r = trmclips.retarget(rider, rider.clip(n), m, out, own, name=n, chain=MONGO_CHAIN, whole=MONGO_WHOLE,
                              hold=torso if n in JUMP_CLIPS else None)
        if n in MAIN_SLOT_CLIPS and not lifted:
            r = trmclips.compose(n, r['seconds'], r['events'], r['channels'],
                                 trmclips.still(walk, STANCE_T, legs, r['seconds']))
        clips.append(r)
    return trmclips.build(m, clips), [len(c['channels']) for c in clips]


# Look-backs with more body (user, 2026-11-17: "more body movement when mongo looks backwards. hips should rotate
# slightly"): the Thelonius look-back turned only the upper body (head 88, chest 49, lower spine 20, hips 0 degrees
# at the peak). Extra world turn about the vertical, following the clip's own chest turn (0 .. 1): degrees added
# per bone at the peak (arms go with the chest). The clip gains a pelvis channel (held at the stance height).
BODY_TWIST = {name: {0x93303905: 12.0, 0xBC28163A: 10.0, 0xBB2814A7: 11.0, 0x9D2E551A: 7.0}   # pelvis, spine1,
              for name in ('lookbackleft', 'lookbackright')}                                 # spine2, head


def body_twist(m, stance, clip, adds, fps=30.0):
    """`clip` (upper-body channels over `stance`) with extra turn about the vertical: each bone in `adds` and
    everything below it in the chain turns by its cumulative amount (pelvis, then + spine1, ...) times s(t), the
    clip's chest turn relative to its peak; the direction follows the clip's own turn. Returns the clip with
    channels for the pelvis and every upper bone the clip had."""
    import math as _m
    rig = trmclips._rig(m)
    par, rest, names = rig
    idx = {h: i for i, h in names.items()}
    stc = {bh: (typ, ks) for bh, typ, ks in stance['channels']}
    cc = {bh: (typ, ks) for bh, typ, ks in clip['channels']}
    full = dict(stc)
    full.update(cc)
    SW = trmclips._pose(m, rig, stc, 0.0)

    def yaw(R):
        f = R[2]
        return _m.degrees(_m.atan2(f[0], f[2]))

    def dyaw(a, b):
        return (a - b + 180.0) % 360.0 - 180.0
    n = max(1, int(round(clip['seconds'] * fps)))
    frames = [clip['seconds'] * i / n for i in range(n + 1)]
    Ws = [trmclips._pose(m, rig, full, t) for t in frames]
    sp2 = idx[M_SPINE2]
    turn = [dyaw(yaw(W[sp2][0]), yaw(SW[sp2][0])) for W in Ws]
    peak = max(turn, key=abs) or 1.0
    # cumulative extra per bone (degrees at the peak): a bone gets its parent's plus its own
    order = [M_PELVIS, M_SPINE1, M_SPINE2, M_HEAD]
    out_bones = {idx[M_PELVIS]} | {idx[bh] for bh in cc}
    keys = {b: [] for b in out_bones}
    for t, W, tu in zip(frames, Ws, turn):
        s = tu / peak                                         # 0 .. 1 (sign: the clip's own direction)
        extra = {}
        for b in range(len(par)):                             # a listed bone gets its own extra world turn;
            h = names.get(b)                                  # others (arms, legs) go with their parent
            if h in adds:
                extra[b] = adds[h] * (1 if peak > 0 else -1) * abs(s)
            else:
                extra[b] = extra.get(par[b], 0.0) if par[b] >= 0 else 0.0
        NW = {}
        for b in range(len(par)):
            ang = _m.radians(extra[b])
            NW[b] = trmclips._mm(W[b][0], trmclips._rot([0.0, 1.0, 0.0], ang)) if ang else W[b][0]
        for b in out_bones:
            Rp = NW[par[b]] if par[b] >= 0 else [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
            L = trmclips._mm(NW[b], trmclips._tr(Rp))
            q = trmclips._m3q(L)
            h = names[b]
            src = cc.get(h) or stc[h]
            tr = src[1][0][1][8:20]
            keys[b].append((t, q, tr))
    chans = []
    for b, ks in keys.items():
        prev, kk = None, []
        for t, q, tr in ks:
            if prev and trmclips._dot(q, prev) < 0:
                q = tuple(-x for x in q)
            prev = q
            kk.append((t, trmclips.quat_key(q) + tr))
        chans.append((names[b], 6, kk))
    return dict(clip, channels=chans)


def _boost_keys():
    """Boost (user, 2026-11-17: "mongo's hands to go far back and wobble in the wind when he boosts"; then "arms
    should be higher and more spread. Mongo should lean back a bit"): chest leaning back 12, head a little forward
    to keep looking ahead; both arms swept back and wide, about level with the shoulders (upper arms 10 above
    horizontal and 45 behind the side line, forearms in line), fluttering ~6 times a second, the two arms out of
    step and the forearms lagging the upper arms; then back. Arms aimed with devtools/armaim.py (mirrored, no twist)."""
    import math as _m
    import armaim
    UP, BACK, F_UP, F_BACK = 10, -45, 14, -52                                  # upper arm, forearm (degrees)
    lean = dict(spine=-12, head=6, drop=0.0)
    keys = [(0.0, {})]
    keys.append((0.25, dict(lean, bones=armaim.aim(UP, BACK, F_UP, F_BACK))))  # swept back and wide
    hz, t = 6.0, 0.25
    step = 1.0 / (2 * hz) / 2                                                  # 4 keys per wobble cycle
    while t + step < 1.0:
        t += step
        ph = 2 * _m.pi * hz * (t - 0.25)
        up_r, up_l = 7 * _m.sin(ph), 7 * _m.sin(ph + _m.pi * 0.6)
        fo_r, fo_l = 9 * _m.sin(ph - 1.0), 9 * _m.sin(ph + _m.pi * 0.6 - 1.0)
        a_r = armaim.aim(UP + up_r, BACK, F_UP + fo_r, F_BACK)                 # his left arm (code R) from this
        a_l = armaim.aim(UP + up_l, BACK, F_UP + fo_l, F_BACK)                 # his right arm (code L) from this
        bones = {h: v for h, v in a_r.items() if h in ('64AB9689', '4CDEED50', '169CAF0C')}
        bones.update({h: v for h, v in a_l.items() if h in ('2BE4B883', 'CAB75D8E', '0764575E')})
        keys.append((round(t, 4), dict(lean, bones=bones)))
    keys.append((1.0, dict(lean, bones=armaim.aim(UP, BACK, F_UP, F_BACK))))
    keys.append((1.25, {}))
    return 1.25, keys


BOOST_LOOP_SECONDS = 5.0      # = his walk: the boost slot loops this clip with the walk's legs
BOOST_PLAY_RATE = 7.0         # thirteen.py m_fAnimBoostPlaySpeed (anim + 0x1E4): the slot plays it 7x fast
BOOST_LOOP_FLUTTERS = 4       # per loop: 4 / (5 s / 7) = 5.6 a second in game (the approved preview: 6)


def _boost_loop_keys():
    """The game's boost slot (EntityStaticCharacter m_szAnimVehicleBoost +0x1D8) plays a FULL-BODY looping clip at
    BOOST_PLAY_RATE (found 2026-11-17: the slot was set to 'walk', so the boost never showed). Same pose as
    _boost_keys (approved): chest back, arms swept back and wide, fluttering, the arms out of step - held all the
    way (the game blends in and out) with BOOST_LOOP_FLUTTERS flutters per loop; the legs are the walk's
    (mongo_model_thelonius composes them)."""
    import math as _m
    import armaim
    UP, BACK, F_UP, F_BACK = 10, -45, 14, -52
    lean = dict(spine=-12, head=6, drop=0.0)
    keys = []
    n = BOOST_LOOP_FLUTTERS * 4                                               # 4 keys per flutter
    for i in range(n + 1):
        t = BOOST_LOOP_SECONDS * i / n
        ph = 2 * _m.pi * BOOST_LOOP_FLUTTERS * t / BOOST_LOOP_SECONDS
        up_r, up_l = 7 * _m.sin(ph), 7 * _m.sin(ph + _m.pi * 0.6)
        fo_r, fo_l = 9 * _m.sin(ph - 1.0), 9 * _m.sin(ph + _m.pi * 0.6 - 1.0)
        a_r = armaim.aim(UP + up_r, BACK, F_UP + fo_r, F_BACK)
        a_l = armaim.aim(UP + up_l, BACK, F_UP + fo_l, F_BACK)
        bones = {h: v for h, v in a_r.items() if h in ('64AB9689', '4CDEED50', '169CAF0C')}
        bones.update({h: v for h, v in a_l.items() if h in ('2BE4B883', 'CAB75D8E', '0764575E')})
        keys.append((round(t, 4), dict(lean, bones=bones)))
    return BOOST_LOOP_SECONDS, keys


LAUGH_BELLY_POLE = [0.84, -0.26, 0.48]   # his left elbow points out, a bit down and forward. The arm is placed
# with armaim.reach(hinge=True): the elbow stays a pure hinge and this pole rolls the whole arm so the flat side of
# the forearm lies against his belly (user: the palm faced up; a 75 deg forearm twist, even split 75/40 with the
# upper arm, made b09_forearm_r / b10_hand_R collapse). Pole found by search for the liked palm direction.


def _laugh_keys():
    """'shakefist' slot reworked as a laugh (user, 2026-11-17: "Mongo should laugh and cover his mouth. head faces
    downwards a little bit"): his right hand comes up over his mouth, his left hand holds his belly, his head tips
    down and his chest and head bob with the laugh (~5 a second), then back. Hands placed by armaim.reach (two-bone
    reach to a point that moves with the head / the lower spine), so they stay on the mouth and belly while he
    shakes. Mouth point: 1.7 in front of his face at mouth height (stance (0, 35.0, 5.0); 33.5 left the mouth
    showing above the hand); belly (1.2, 22.0, 4.2)."""
    import armaim
    import trmclips as _T
    c = armaim._setup()
    SW = c['SW']

    def local(bone, w):                                       # a stance world point in a bone's own frame
        R, p = SW[bone]
        return _T._vm([a - b for a, b in zip(w, p)], _T._tr(R))

    def at(W, bone, loc):
        R, p = W[bone]
        return [_T._vm(loc, R)[k] + p[k] for k in range(3)]
    mouth, belly = local(15, (0.0, 35.0, 5.0)), local(6, (1.2, 22.0, 4.2))

    def hands(pose):
        W = armaim.world(pose)
        b = armaim.reach('his_right', W, at(W, 15, mouth), [-0.7, -1.0, 0.4])
        b.update(armaim.reach('his_left', W, at(W, 6, belly), LAUGH_BELLY_POLE, hinge=True))
        return dict(pose, bones=b)
    base = dict(spine=10, head=14, drop=0.0)
    keys = [(0.0, {}), (0.3, hands(base))]
    t, k = 0.3, 0
    while t + 0.1 < 1.1:
        t += 0.1
        k += 1
        s = 1 if k % 2 else -1                                # bob: lean a bit further / back with each chuckle
        keys.append((round(t, 2), hands(dict(base, spine=10 + 4 * s, head=14 + 3 * s, twist=2 * s))))
    keys += [(1.1, hands(base)), (1.4, {})]
    return 1.4, keys


def _arm_tools():
    """Shared by the hand-keyed arm clips (meleeswing, meleethrow): pose(body, right point, right stripe dir, left
    point, left stripe dir) -> mongo_pose settings with both hands placed by armaim.reach_palm (hinge elbows,
    wrist stripes aimed), points / directions in the chest (x_spine2) frame; out(side, (out, up, fwd), dist)
    -> a hand point at that direction from the shoulder (12.4 = nearly straight arm)."""
    import armaim
    import trmclips as _T
    c = armaim._setup()
    SW = c['SW']
    CH = 7                                                    # x_spine2

    def local(w):
        R, p = SW[CH]
        return _T._vm([a - b for a, b in zip(w, p)], _T._tr(R))

    def pose(body, right, r_palm, left, l_palm):
        """Hands to the points; r_palm / l_palm: where the wrist stripe ("palm", user) faces, in the chest frame
        (stance directions). v3 (user: both palms pointed up): the arms roll so it faces there (armaim.reach_palm)."""
        W = armaim.world(body)
        R, p = W[CH]
        at = lambda w: [_T._vm(local(w), R)[k] + p[k] for k in range(3)]
        rot = lambda d: _T._vm(_T._vm(d, _T._tr(SW[CH][0])), R)
        b = armaim.reach_palm('his_right', W, at(right), rot(r_palm))
        b.update(armaim.reach_palm('his_left', W, at(left), rot(l_palm)))
        return dict(body, bones=b)
    FWD, DOWN = (0.0, 0.0, 1.0), (0.0, -1.0, 0.0)
    # v2 (user: "his right arm goes too far back. Should be spread more"; both hands clipped the shoulders): his
    # forearm (8.2) is nearly twice the upper arm (4.6), so a hand point near the shoulder folded the elbow and the
    # forearm went through the shoulder. Hands now go in a direction from the shoulder at 12.4 (reach 12.9): long,
    # spread, nearly straight arms. Directions (out, up, forward) with out = away from his side.

    def out(side, d, dist=12.4):
        sx = -1 if side == 'R' else 1                         # his right = -X
        S = SW[11 if side == 'R' else 8][1]
        u = armaim._unit([sx * d[0], d[1], d[2]])
        return tuple(S[k] + dist * u[k] for k in range(3))
    return pose, out, FWD, DOWN


def _swing_keys():
    """'meleeswing' reworked (user, 2026-11-17: "Rework the current one" - the transferred swing barely moved): a big
    sideways swat with his RIGHT arm (code *_L bones). Wind-up: chest turned to his right, leaning back, the hand
    pulled up and behind the shoulder, the left hand forward; on the whoosh (Gingy's second event 16, 61% in) the
    chest whips round to his left and the arm sweeps out to the side, across his front at shoulder height and
    through to his left; then back. 0.8 s so the strike lands about 0.5 s in, inside the 31-tick swipe window.
    Hands by armaim.reach(hinge=True) to points that turn with the chest (stance coordinates in the x_spine2 frame)."""
    pose, out, FWD, DOWN = _arm_tools()
    keys = [(0.0, {}),
            # v4 (user: left palm too far down at wind-up and strike; right arm through the shoulder at 0.47 s and
            # palm too far down at the strike and end): the right stripe faces the way the arm sweeps all through
            # (forward when out to the side, toward his middle when in front) so its roll barely changes, plus a key
            # at 0.46 s so the arm sweeps round in front instead of interpolating through the shoulder.
            (0.3, pose(dict(twist=-35, spine=-6, head=4, look=10),          # wind-up: turned right, arm out wide
                       out('R', (0.9, 0.3, -0.2)), FWD, out('L', (0.5, -0.15, 0.85)), (-0.85, 0.1, 0.5))),
            (0.42, pose(dict(twist=-5, spine=2, head=2),                    # whip: arms out to the sides
                        out('R', (0.95, 0.05, 0.3)), FWD, out('L', (0.95, -0.1, 0.1)), FWD)),
            (0.46, pose(dict(twist=15, spine=4, head=1, look=-4),           # sweeping round in front
                        out('R', (0.6, 0.03, 0.8)), (0.8, -0.2, 0.6), out('L', (0.92, -0.12, -0.2)), FWD)),
            (0.5, pose(dict(twist=35, spine=6, head=0, look=-10),           # strike: straight out in front
                       out('R', (-0.1, 0.0, 1.0)), (0.95, -0.25, 0.1), out('L', (0.85, -0.15, -0.5)), (0.5, 0.05, 0.85))),
            (0.6, pose(dict(twist=48, spine=8, head=2, look=-8),            # follow-through, carried left by the chest
                       out('R', (-0.25, -0.05, 1.0)), (0.95, -0.25, 0.2), out('L', (0.85, -0.2, -0.5)), (0.5, 0.05, 0.85))),
            (0.8, {})]
    return 0.8, keys


def _throw_keys():
    """'meleethrow' reworked (user, 2026-11-17: "use the meleeswing as base and just make it look like he is
    throwing something"; used for the gnome / seagull / flying frog throws): an overhand throw with his RIGHT arm
    on Gingy's timing (0.8 s; his release event 27 at 0.47 s). Wind-up: chest turned right and leaning back, the
    hand cocked back and up behind the shoulder, the left arm pointing forward (aim); the arm comes up over the
    shoulder, releases out in front and a little up as the chest whips left and leans in, then follows through
    across and down; back by 0.8. Stripes ("palms") kept level: each faces sideways across the arm (level())."""
    pose, out, FWD, DOWN = _arm_tools()

    def level(side, d, hint):
        """Horizontal direction across the arm (side, (out, up, fwd)): the stripe neither up nor down."""
        sx = -1 if side == 'R' else 1
        a = [sx * d[0], d[1], d[2]]
        v = [-a[2], 0.0, a[0]]                                # a x up
        if sum(x * y for x, y in zip(v, hint)) < 0:
            v = [-x for x in v]
        return tuple(v)
    IN_R, IN_L = (1.0, 0.0, 0.0), (-1.0, 0.0, 0.0)            # toward his middle for each hand

    def key(body, r, r_hint, l, l_hint):
        return pose(body, out('R', r), level('R', r, r_hint), out('L', l), level('L', l, l_hint))
    keys = [(0.0, {}),
            (0.28, key(dict(twist=-30, spine=-10, head=-2, look=12),        # wind-up: cocked back, left arm aims
                       (0.5, 0.45, -0.74), FWD, (0.35, 0.15, 0.92), IN_L)),
            (0.4, key(dict(twist=-5, spine=0, head=0, look=3),              # arm comes up over the shoulder
                      (0.6, 0.75, 0.3), FWD, (0.7, -0.2, 0.3), FWD)),   # wide of the head
            (0.47, key(dict(twist=22, spine=12, head=4, look=-12),          # release: out in front, a bit up
                       (0.2, 0.3, 0.93), IN_R, (0.85, -0.3, -0.4), FWD)),
            (0.58, key(dict(twist=32, spine=16, head=6, look=-16),          # follow-through across and down
                       (-0.15, -0.3, 0.94), IN_R, (0.8, -0.35, -0.45), FWD)),
            (0.8, {})]
    return 0.8, keys


MONGO_UPPER_KEYS = {'boost': _boost_loop_keys,     # hand-keyed upper-body clips: name -> () -> (seconds, keys)
                    'shakefist': _laugh_keys, 'meleeswing': _swing_keys,
                    'meleethrow': _throw_keys}


def mongo_model_thelonius(m, walk, own, upper, legs, thelonius, rider):
    """Mongo's clips on his own symmetric standing pose (mongo_stance: his walk's frame STANCE_T had the hips
    turned 18 degrees, the shoulders 17 the other way and the torso leaning about 27 degrees: "hips twisted" in game).
    - idle and the reactions: Thelonius (a standing heavy biped on the same bone names), transferred relatively
      (trmclips.retarget ref=): his change from his idle applied to Mongo's stance, scaled down (BONE_GAIN_*,
      CLIP_GAIN), so Mongo keeps his cookie arms and nothing spins about its length. Gingy's seated rider clips made
      him "flop in the wind" (straddling legs, flailing arms).
    - jumps, freefall and landing: keyed by hand (MONGO_JUMPS, trmclips.pose_clip): crouch, push, knees tucked up,
      arms out; Thelonius's were stiff and lacked the knee lift. Gingy's clip events are kept (scaled in time).
    Clip ends fade to / from the stance (CLIP_FADE) so switching to and from the walk does not pop."""
    th = trmclips.Trm(thelonius)
    stance = mongo_stance(m, walk, own)
    srig, drig = trmclips._rig(th), trmclips._rig(m)
    sidx = {h: i for i, h in srig[2].items()}
    didx = {h: i for i, h in drig[2].items()}
    hip = 0x054B084B
    scale = (trmclips._pose(m, drig, {}, 0.0)[didx[hip]][1][1] /
             trmclips._pose(th, srig, {}, 0.0)[sidx[hip]][1][1])
    ref = (trmclips.ref_pose(th, th.clip('idle'), 0.0), trmclips.ref_pose(m, stance, 0.0))
    clips = [walk]
    for n, src in THELONIUS_CLIPS:
        if n in MONGO_JUMPS or (n == 'idle' and MONGO_IDLE):
            seconds, keys = MONGO_JUMPS[n] if n in MONGO_JUMPS else MONGO_IDLE
            g = rider.clip(n)
            ev = [(t * seconds / g['seconds'], e) for t, e in g['events']]
            clips.append(trmclips.pose_clip(m, stance, n, seconds, [pose_key(t, p) for t, p in keys],
                                            pelvis=0x93303905, events=ev))
            continue
        if n in MONGO_UPPER_KEYS:                             # hand-keyed upper-body clips (legs keep the walk)
            seconds, keys = MONGO_UPPER_KEYS[n]()
            g = rider.clip(n)
            ev = [(t * seconds / g['seconds'], e) for t, e in g['events']]
            c = trmclips.pose_clip(m, stance, n, seconds, [pose_key(t, p) for t, p in keys], pelvis=0x93303905,
                                   events=ev)
            up = [ch for ch in c['channels'] if ch[0] in upper]
            if n in WALK_LEG_CLIPS:                           # slot clips: full body, legs = the walk's
                assert abs(seconds - walk['seconds']) < 1e-6, (n, seconds)
                clips.append(trmclips.compose(n, seconds, walk['events'], up,
                                              [ch for ch in walk['channels'] if ch[0] not in upper]))
            else:
                clips.append(dict(c, channels=up))
            continue
        whole_body = n in WHOLE_BODY_CLIPS
        k = CLIP_GAIN.get(n, 1.0)
        gain = {h: k * (BONE_GAIN_ARMS if h in MONGO_ARMS else BONE_GAIN_TORSO if h in upper else 1.0)
                for h in m.bones}
        r = trmclips.retarget(th, th.clip(src), m, set(m.bones) if whole_body else upper, own, name=n,
                              fps=30.0, pelvis=(0x93303905, scale) if whole_body else None,
                              smooth=CLIP_SMOOTH.get(n, 1), ref=ref, gain=gain)
        fi, fo = CLIP_FADE.get(n, (0.2, 0.2))
        if fi or fo:
            r = trmclips.ease_ends(r, stance, 0.0, fi, fo)
        if n in CLIP_STRETCH:
            r = trmclips.stretch(r, CLIP_STRETCH[n])
        if n in MAIN_SLOT_CLIPS and not whole_body:
            r = trmclips.compose(n, r['seconds'], r['events'], r['channels'],
                                 trmclips.still(stance, 0.0, legs, r['seconds']))
        if n in CLIP_RETIME:
            r = trmclips.retime(r, CLIP_RETIME[n])
        if n in BODY_TWIST:
            r = body_twist(m, stance, r, BODY_TWIST[n])
        clips.append(r)
    # running landing (jumps from walk / run and big jumps): his walk stride, sped up, with the impact on top
    t0, t1, secs, keys = MONGO_RUN_LAND
    ev = [((t - t0) * secs / (t1 - t0), e) for t, e in walk['events'] if t0 <= t < t1]
    clips.append(trmclips.overlay(m, walk, t0, t1, 'landfromjumprun', secs,
                                  [(t, d, drop) for t, (d, drop) in keys],
                                  pelvis=M_PELVIS, events=ev))
    if os.path.exists(BLENDER_OVERRIDES):
        import trm2gltf
        clips, done = trm2gltf.apply_overrides(clips, BLENDER_OVERRIDES, m, own)
        print('Blender overrides from %s: %s' % (BLENDER_OVERRIDES, ', '.join(done) or 'none'))
    return trmclips.build(m, clips), [len(c['channels']) for c in clips]


# Animations edited in Blender (see docs/BLENDER_MONGO.md): any action in this file named like one of Mongo's clips
# replaces that built clip (bone set, events and length kept from the built clip).
BLENDER_OVERRIDES = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'blender', 'mongo',
                                 'mongo_edit.glb')

# Mongo's bones (FNV-1a of the names; arms and legs by hash, +X = his right side, +Z = forward, +Y = up)
M_PELVIS, M_SPINE1, M_SPINE2, M_HEAD = 0x93303905, 0xBC28163A, 0xBB2814A7, 0x9D2E551A
M_THIGH_R, M_SHIN_R, M_THIGH_L, M_SHIN_L = 0x054B084B, 0xD11E369A, 0x9E0AAA9D, 0xE66732A0
M_ARM_R, M_FORE_R, M_ARM_L, M_FORE_L = 0x64AB9689, 0x4CDEED50, 0x2BE4B883, 0xCAB75D8E
M_HAND_R, M_HAND_L = 0x169CAF0C, 0x0764575E


def mongo_stance(m, walk, own):
    """Mongo standing square: his walk at STANCE_T with the pelvis and spine untwisted and nearly upright (4 and
    6 degrees forward, head 2), thighs straight down (4 degrees out), shins down, the feet put back on the walk's
    ground height (lowest planted foot over the walk). Arms keep the walk's local pose."""
    import math as _m

    def d(fwd, out=0.0, down=False):
        v = [_m.sin(_m.radians(out)), -1.0 if down else 1.0, _m.tan(_m.radians(fwd))]
        return v
    spec = {M_PELVIS: (M_SPINE1, [0.0, 1.0, 0.0], [1.0, 0, 0]),
            M_SPINE1: (M_SPINE2, d(4), [1.0, 0, 0]),
            M_SPINE2: (M_HEAD, d(6), [1.0, 0, 0]),
            M_HEAD: ((0.0, 1.0, 0.0), d(2), [1.0, 0, 0]),
            M_THIGH_R: (M_SHIN_R, d(3, 4, True), [1.0, 0, 0]),
            M_THIGH_L: (M_SHIN_L, d(3, -4, True), [1.0, 0, 0]),
            M_SHIN_R: ((0.0, 1.0, 0.0), d(-2, 1, True), [1.0, 0, 0]),
            M_SHIN_L: ((0.0, 1.0, 0.0), d(-2, -1, True), [1.0, 0, 0])}
    # thighs and shins: the knee hinge (from the walk, where the knees bend clearly) is the lateral axis; their
    # bind / walk frames are twisted arbitrarily (the left thigh's most-lateral axis was 90 degrees off the right's)
    knees = trmclips.hinge_axes(m, walk, ((M_THIGH_R, M_SHIN_R), (M_THIGH_L, M_SHIN_L)), chain=MONGO_CHAIN)
    for h in (M_THIGH_R, M_SHIN_R, M_THIGH_L, M_SHIN_L):
        spec[h] = spec[h] + (tuple(knees[h]),)
    rig = trmclips._rig(m)
    idx = {h: i for i, h in rig[2].items()}
    wc = {bh: (typ, keys) for bh, typ, keys in walk['channels']}
    ground = min(min(trmclips._end_point(W, rig[0], idx[f], None)[1] for f in (M_SHIN_R, M_SHIN_L))
                 for W in (trmclips._pose(m, rig, wc, walk['seconds'] * i / 50) for i in range(51)))
    st = trmclips.stance_pose(m, walk, STANCE_T, spec, own, pelvis=M_PELVIS,
                              ground=((M_SHIN_R, M_SHIN_L), ground))
    return _symmetric_arms(m, st) if STANCE_SYMMETRIC_ARMS else st


# The stance's arms came from a mid-stride walk frame: seen from above one arm reached back with the hand curled
# forward, the other pointed forward (user, 2026-11-17: "the hands look like they are misaligned"). Each upper arm and
# forearm is turned the shortest way (no twist) to the mirrored average of the two sides' directions.
STANCE_SYMMETRIC_ARMS = True


def _symmetric_arms(m, st):
    rig = trmclips._rig(m)
    idx = {h: i for i, h in rig[2].items()}
    SW = trmclips._pose(m, rig, {bh: (typ, ks) for bh, typ, ks in st['channels']}, 0.0)

    def unit(v):
        n = sum(x * x for x in v) ** 0.5
        return [x / n for x in v]

    def mirror(v):
        return [-v[0], v[1], v[2]]

    def dirs(ua, fa, hd):
        return (unit([b - a for a, b in zip(SW[idx[ua]][1], SW[idx[fa]][1])]),
                unit([b - a for a, b in zip(SW[idx[fa]][1], SW[idx[hd]][1])]))
    (uR, fR), (uL, fL) = dirs(M_ARM_R, M_FORE_R, M_HAND_R), dirs(M_ARM_L, M_FORE_L, M_HAND_L)
    tu, tf = unit([a + b for a, b in zip(uR, mirror(uL))]), unit([a + b for a, b in zip(fR, mirror(fL))])
    deltas = {}
    for h, d, t in ((M_ARM_R, uR, tu), (M_FORE_R, fR, tf), (M_ARM_L, uL, mirror(tu)), (M_FORE_L, fL, mirror(tf))):
        deltas[h] = trmclips.euler_of(trmclips._arc(d, t))
    deltas[M_HAND_R], deltas[M_HAND_L] = deltas[M_FORE_R], deltas[M_FORE_L]
    # legs (2026-11-17, user: "Mongo's left leg looks bent weirdly on frame 0"): the stance aimed the shin BONES
    # down, but the lower-leg meshes do not lie along them (his left leaned 7 deg forward and 12 in, his right 6 back
    # and 8 in; the old 50/50 weights on his left shin had hidden it). Each shin is turned so its mesh (knee to the
    # sole) points straight down, 2 deg back and 1 out like the stance spec; then the pelvis keeps the feet down.
    import trm2gltf
    (_, _, mesh, sk, _), = [x for x in trm2gltf.model_meshes(m) if x[3]]
    pos = mesh['arrays'][9]

    def sole_local(sh):                         # the sole: the 15 shin vertices farthest from the knee (bone space)
        M = sk['inv'][sh]
        R = [M[0:3], M[4:7], M[8:11]]
        vs = [i for i in range(len(pos)) if dict(zip(sk['bones'][i], sk['weights'][i])).get(sh, 0) > .99]
        loc = sorted(([a + t for a, t in zip(trmclips._vm(pos[i], R), M[12:15])] for i in vs),
                     key=lambda v: -sum(x * x for x in v))[:15]
        return [sum(v[k] for v in loc) / 15 for k in range(3)]

    def sole_world(W, sh, loc):
        return [trmclips._vm(loc, W[sh][0])[k] + W[sh][1][k] for k in range(3)]
    import math as _m
    soles = {}
    for h, sign in ((M_SHIN_R, 1), (M_SHIN_L, -1)):
        sh = idx[h]
        loc = soles[h] = sole_local(sh)
        cur = unit([b - a for a, b in zip(SW[sh][1], sole_world(SW, sh, loc))])
        tgt = unit([sign * _m.sin(_m.radians(1)), -1.0, -_m.tan(_m.radians(2))])
        deltas[h] = trmclips.euler_of(trmclips._arc(cur, tgt))
    # then (user, 2026-11-17: "both legs ... are still tilted forwards and not straight"): from the side the leg
    # meshes leaned ~3 deg forward with a forward kink at the knee (the thigh mesh does not lie along its bone either).
    # Per leg, a tilt of the thigh (about the hip) and of the shin (about the knee) is searched so that the leg mesh
    # forms a straight vertical column seen from the side: slices every 2 units of height line up in z.
    for th_h, sh_h in ((M_THIGH_R, M_SHIN_R), (M_THIGH_L, M_SHIN_L)):
        th, sh = idx[th_h], idx[sh_h]
        verts = []
        for i, v in enumerate(pos):
            w = dict(zip(sk['bones'][i], sk['weights'][i]))
            if w.get(th, 0) + w.get(sh, 0) > 0.99:
                lv = {}
                for b in (th, sh):
                    if w.get(b, 0):
                        M = sk['inv'][b]
                        lv[b] = (w[b], [a + t for a, t in zip(trmclips._vm(v, [M[0:3], M[4:7], M[8:11]]), M[12:15])])
                verts.append(lv)
        hip, knee0 = SW[th][1], SW[sh][1]
        Xs0 = trmclips._euler_rows(*deltas[sh_h])

        def column(a, b):
            Xt, Xs = trmclips._euler_rows(a, 0, 0), trmclips._mm(Xs0, trmclips._euler_rows(b, 0, 0))
            Rt, Rs = trmclips._mm(SW[th][0], Xt), trmclips._mm(SW[sh][0], Xs)
            knee = [h + d for h, d in zip(hip, trmclips._vm([k - h for k, h in zip(knee0, hip)], Xt))]
            pts = []
            for lv in verts:
                acc = [0.0, 0.0, 0.0]
                for b2, (w, l) in lv.items():
                    R, o = (Rt, hip) if b2 == th else (Rs, knee)
                    q = trmclips._vm(l, R)
                    for k in range(3):
                        acc[k] += w * (q[k] + o[k])
                pts.append(acc)
            bands = {}
            for q in pts:
                bands.setdefault(int(q[1] // 2), []).append(q[2])
            zs = [sum(z) / len(z) for z in bands.values() if len(z) > 3]
            mz = sum(zs) / len(zs)
            return sum((z - mz) ** 2 for z in zs) / len(zs)
        best = (column(0.0, 0.0), 0.0, 0.0)
        for step in (8.0, 4.0, 2.0, 1.0, 0.5):
            improved = True
            while improved:
                improved = False
                for da in (-step, 0.0, step):
                    for db in (-step, 0.0, step):
                        sc = column(best[1] + da, best[2] + db)
                        if sc < best[0] - 1e-6:
                            best, improved = (sc, best[1] + da, best[2] + db), True
        deltas[th_h] = (best[1], 0.0, 0.0)
        deltas[sh_h] = trmclips.euler_of(trmclips._mm(Xs0, trmclips._euler_rows(best[2], 0, 0)))
    low0 = min(sole_world(SW, idx[h], soles[h])[1] for h in soles)
    drop = 0.0
    for _ in range(3):                          # keep the lowest sole where it was
        out = trmclips.pose_clip(m, st, 'stance', st['seconds'],
                                 [(0.0, deltas, drop), (st['seconds'], deltas, drop)], fps=1.0, pelvis=M_PELVIS)
        W2 = trmclips._pose(m, rig, {bh: (typ, ks) for bh, typ, ks in out['channels']}, 0.0)
        drop += min(sole_world(W2, idx[h], soles[h])[1] for h in soles) - low0
    return out


WHOLE_BODY = ('body', 'move')


def pose_key(t, p):
    """A pose_clip key from a key's settings: (time, bone deltas, drop, {'body': whole-body turn (tilt, yaw, roll),
    'move': pelvis move (x, y, z)}). tilt < 0 tips him over backwards; +Z is his front, +Y up."""
    extra = {k: tuple(p[k]) for k in WHOLE_BODY if k in p}
    return (t, mongo_pose(**{k: v for k, v in p.items() if k not in WHOLE_BODY}), p.get('drop', 0.0), extra)


def mongo_pose(thighs=(0, 0), shins=(0, 0), spine=0, head=0, raise_=0, swing=0, elbow=0, splay=0, drop=0.0,
               reach=0, look=0, twist=0, arms=None, wrist=0, bones=None, fore_l=None, fore_r=None, upper_l=None,
               upper_r=None):
    """(see _mongo_pose); `bones` {bone hash as hex text: (tilt, yaw, roll)} replaces single bones' world deltas:
    bones rotated directly in the pose editor (devtools/posetool.py). `fore_l` (tilt, yaw, roll): added to the left
    forearm (and hand) only (2026-11-16): his stance holds the arms differently, so the same settings folded the
    left elbow in over his head in the roar while the right forearm rolled; fitted so the left mirrors the right."""
    out = _mongo_pose(thighs, shins, spine, head, raise_, swing, elbow, splay, drop, reach, look, twist, arms, wrist)
    if fore_l:
        for h in (M_FORE_L, M_HAND_L):
            out[h] = tuple(a + b for a, b in zip(out[h], fore_l))
    if fore_r:                                   # the same for the right forearm (and hand)
        for h in (M_FORE_R, M_HAND_R):
            out[h] = tuple(a + b for a, b in zip(out[h], fore_r))
    if upper_l:                                  # left upper arm only (the forearm keeps its own world turn)
        out[M_ARM_L] = tuple(a + b for a, b in zip(out[M_ARM_L], upper_l))
    if upper_r:
        out[M_ARM_R] = tuple(a + b for a, b in zip(out[M_ARM_R], upper_r))
    # NOTE (user, 2026-11-17): the user names sides from Mongo's own point of view as seen in Blender, where he
    # faces the camera: his RIGHT arm is the code's *_L bones (11-13, screen left), his LEFT arm the *_R bones.
    for h, v in (bones or {}).items():
        out[int(h, 16) if isinstance(h, str) else h] = tuple(v)
    return out


def _mongo_pose(thighs=(0, 0), shins=(0, 0), spine=0, head=0, raise_=0, swing=0, elbow=0, splay=0, drop=0.0,
                reach=0, look=0, twist=0, arms=None, wrist=0):
    """World deltas (trmclips.pose_clip) for a symmetric pose, degrees: thighs / shins (right, left) tilt (negative
    = forward, knee up), spine lean forward, head tilt (negative = look up), arms raised sideways (both), swung back
    (negative = forward), forearms raised a further `elbow` and swung forward a further `reach`, legs splayed out,
    head turned `look` and torso `twist` (yaw, positive = toward his left... sign as _euler_rows), `arms` (right,
    left) extra raise per arm, hands tilted `wrist` further down (0 = follow the forearm). `drop` is used by the
    caller."""
    ar, al = arms or (0, 0)
    return {M_THIGH_R: (thighs[0], 0, splay), M_THIGH_L: (thighs[1], 0, -splay),
            M_SHIN_R: (shins[0], 0, splay), M_SHIN_L: (shins[1], 0, -splay),
            M_SPINE1: (spine * 0.6, twist * 0.4, 0), M_SPINE2: (spine, twist, 0), M_HEAD: (spine + head, twist + look, 0),
            M_ARM_R: (swing, twist, raise_ + ar), M_ARM_L: (swing, twist, -raise_ - al),
            M_FORE_R: (swing - reach, twist, raise_ + ar + elbow), M_FORE_L: (swing - reach, twist, -raise_ - al - elbow),
            M_HAND_R: (swing - reach + wrist, twist, raise_ + ar + elbow),
            M_HAND_L: (swing - reach + wrist, twist, -raise_ - al - elbow)}


_TUCK = dict(thighs=(-70, -62), shins=(-6, 0), spine=8, head=-8, raise_=45, swing=-10, elbow=15, splay=6)
# menacing idle (3 s loop): wide half-crouch, hunched torso with the head up (glare), arms low and forward with the
# forearms reaching (ready to grab), heavy breaths lifting the shoulders, a slow head sweep and torso sway
_MENACE = dict(drop=0.9, thighs=(-14, -14), shins=(10, 10), splay=6, spine=16, head=-14, raise_=-28, swing=-18,
               reach=-12, elbow=-6)     # reach -12: forearm tips (his hands) lower; +28 pointed them up (2026-11-15)


def _menace(**kw):
    p = dict(_MENACE)
    p.update(kw)
    return p


MONGO_IDLE = (3.0, [(0.0, _menace()),
                    (0.75, _menace(spine=19, head=-16, raise_=-22, drop=1.1, look=-14, twist=-4, arms=(4, 0))),
                    (1.5, _menace(spine=15, raise_=-29, look=-4, twist=-2)),
                    (2.25, _menace(spine=19, head=-16, raise_=-22, drop=1.1, look=12, twist=4, arms=(0, 4))),
                    (3.0, _menace())])
# running landing (2026-11-15: the stomp slid along the ground when he landed at speed): walk from 0 (the right foot
# planting) sped up into 0.45 s, with a touchdown dip (pelvis, torso thrown forward, arms slammed
# down) that recovers into the stride. Keys: world deltas on top of the walk (trmclips.overlay); only spine and arms
# keyed, so the legs keep the walk's stepping.
def _run_land(spine=0, head=0, raise_=0, swing=0, drop=0.0):
    """Overlay keys (these stack down the hierarchy: spine1 carries the whole upper body, the head and arms add on
    top): torso lean, head tilt (negative = up), arms raised sideways (both) / swung back."""
    return {M_SPINE1: (spine, 0, 0), M_HEAD: (head, 0, 0), M_ARM_R: (swing, 0, raise_),
            M_ARM_L: (swing, 0, -raise_)}, drop


# 2026-11-15 v2: 1.25 s of walk in 0.45 s (rate 2.8) still looked like sliding; at running speed the game plays the
# walk at about 6-7x, so the landing now covers 2.7 s of walk (rate 6, his planted foot moving 25 units/s).
# v3 (2026-11-15): after the 0.45 s clip ended he froze until the game left its landing state, which lasts longer.
# Now 2 s: the dip in the first 0.45 s, then his stride carries on at rate 6 (walk 0 .. 12 s, wrapping); the DOL's
# animsync keeps the walk handles on the landing's stride, so whenever the game switches back to the run it continues
# from there.
MONGO_RUN_LAND = (0.0, 12.0, 2.0, [
    (0.0, _run_land(spine=4, raise_=25, swing=-8)),
    (0.07, _run_land(drop=2.2, spine=16, head=-12, raise_=-18, swing=-10)),
    (0.2, _run_land(drop=0.6, spine=6, head=-5, raise_=-6, swing=-4)),
    (0.45, _run_land()),
    (2.0, _run_land())])
MONGO_JUMPS = {   # clip name: (seconds, [(time, mongo_pose kwargs incl. drop)]); the first/last keys meet the
                  # stance or the next clip (jump -> freefall -> landing)
    'jumpfromidle': (0.6, [(0.0, {}),
                           (0.18, dict(drop=2.2, thighs=(-35, -35), shins=(30, 30), spine=12, head=-8, raise_=-8,
                                       swing=25)),
                           (0.32, dict(drop=-0.6, thighs=(6, 6), shins=(8, 8), spine=-3, raise_=35, swing=-20,
                                       elbow=10)),
                           (0.6, _TUCK)]),
    'jumpfromrun': (0.5, [(0.0, {}),
                          (0.12, dict(drop=1.2, thighs=(-25, -25), shins=(20, 20), spine=10, head=-6, swing=15)),
                          (0.26, dict(drop=-0.6, thighs=(6, 6), shins=(8, 8), spine=-2, raise_=35, swing=-20,
                                      elbow=10)),
                          (0.5, _TUCK)]),
    'freefall': (1.2, [(0.0, _TUCK),
                       (0.4, dict(thighs=(-58, -74), shins=(4, -10), spine=8, head=-8, raise_=52, swing=-4,
                                  elbow=25, splay=6)),
                       (0.8, dict(thighs=(-74, -56), shins=(-10, 4), spine=8, head=-8, raise_=40, swing=-16,
                                  elbow=8, splay=6)),
                       (1.2, _TUCK)]),
    # heavy stomp (2026-11-15): legs reach down, a deep slam (torso thrown forward, arms slammed down), a shockwave
    # bounce (rebound up, a second smaller dip, a small rebound) and it settles on the idle's hunched pose (_MENACE),
    # so it flows into the idle and the hunched walk instead of straightening up. Pelvis drops match the knee bends
    # (thigh 7 + shin 7 units: drop = 7 (2 - cos a - cos b)) so the feet stay planted.
    'landfromjump': (0.75, [(0.0, dict(thighs=(-30, -30), shins=(-5, -5), spine=6, head=-6, raise_=40, swing=-10,
                                       elbow=15, splay=4)),
                            (0.06, _menace(drop=4.1, thighs=(-48, -48), shins=(42, 42), spine=28, head=-20,
                                           raise_=-38, swing=-26, splay=8)),
                            (0.18, _menace(drop=0.3, thighs=(-12, -12), shins=(10, 10), spine=12, head=-12,
                                           raise_=-14)),
                            (0.30, _menace(drop=1.7, thighs=(-30, -30), shins=(26, 26), spine=21, head=-16,
                                           raise_=-34, splay=7)),
                            (0.45, _menace(drop=0.35, thighs=(-14, -14), shins=(11, 11), spine=14, raise_=-22)),
                            (0.75, _menace())]),
}
# airborne hold (2026-11-15, measured live): the game starts 'freefall' only once he is actually falling, not when
# the take-off clip ends, and in between it showed the run in mid-air (0.3 - 0.7 s) before the landing. The landing
# and freefall cut into a take-off that is still playing, so each take-off carries on with the freefall loop's
# airborne pedal for AIR_HOLD_LOOPS more loops after its take-off motion.
AIR_HOLD_LOOPS = 2
for _n in ('jumpfromidle', 'jumpfromrun'):
    _s, _k = MONGO_JUMPS[_n]
    _fs, _fk = MONGO_JUMPS['freefall']
    for _loop in range(AIR_HOLD_LOOPS):
        _k = _k + [(_s + _loop * _fs + t, p) for t, p in _fk if t > 0]
    MONGO_JUMPS[_n] = (_s + AIR_HOLD_LOOPS * _fs, _k)
# victory roar (2026-11-16, user: "Roar sounds fun"): wind-up (hunch, breath in, arms drawn in low), the roar, two
# heavy chest pounds, settle into the menacing crouch and back to the stance (the clip can loop on the podium).
# Reworked 2026-11-17 (user: "just rework the roar animations", after several one-arm fixes): the arms are AIMED
# (devtools/armaim.py: each arm bone turned the shortest way from its stance direction to a target direction, the same
# targets mirrored for both sides, no spin along the arm), because the stance holds the arms bent and differently per
# side and the slider settings twisted raised arms. Roar: chest out, head thrown back, legs braced wide, both arms
# thrown straight out to the sides at about shoulder height; then a trembling hold. Values printed by armaim.aim
# (recomputed 2026-11-17 for the symmetric stance arms, STANCE_SYMMETRIC_ARMS: rerun when the stance changes):
# More dramatic (user, 2026-11-17: "make the Roar look more dramatic"): a deep coiled crouch held for a beat, then
# an explosive roar with the spine arched back, head thrown far back, knees braced wide and both arms flung up and
# back with the chest wide open; a faster, wilder trembling hold with a knee bounce; 4.0 s (was 3.6).
_ARMS_COIL = {'64AB9689': (-51.4, -41.8, -13.3), '4CDEED50': (-30.2, -33.5, 1.2), '169CAF0C': (-30.2, -33.5, 1.2),
              '2BE4B883': (-51.4, 41.8, 13.3), 'CAB75D8E': (-30.2, 33.7, -1.1),
              '0764575E': (-30.2, 33.7, -1.1)}                # aim(-50, 45, -25, 75): pulled in low in front
_ARMS_RISE = {'64AB9689': (12.7, -59.1, 28.3), '4CDEED50': (-22.0, -9.9, 66.2), '169CAF0C': (-22.0, -9.9, 66.2),
              '2BE4B883': (12.7, 59.1, -28.3), 'CAB75D8E': (-21.8, 9.9, -66.0),
              '0764575E': (-21.8, 9.9, -66.0)}                # aim(10, 25, 25, 20): sweeping out
_ARMS_ROAR = {'64AB9689': (39.9, 5.0, 64.2), '4CDEED50': (-28.2, -3.6, 105.1), '169CAF0C': (-28.2, -3.6, 105.1),
              '2BE4B883': (39.9, -5.0, -64.2), 'CAB75D8E': (-28.1, 3.5, -104.8),
              '0764575E': (-28.1, 3.5, -104.8)}               # aim(50, -15, 60, -10): flung up and back
_ARMS_SHAKE_A = {'64AB9689': (42.3, 9.4, 71.8), '4CDEED50': (-27.5, -14.0, 113.1), '169CAF0C': (-27.5, -14.0, 113.1),
                 '2BE4B883': (42.3, -9.4, -71.8), 'CAB75D8E': (-27.3, 13.7, -112.8),
                 '0764575E': (-27.3, 13.7, -112.8)}           # aim(56, -12, 67, -6)
_ARMS_SHAKE_B = {'64AB9689': (36.7, 2.8, 57.2), '4CDEED50': (-27.8, 7.8, 96.9), '169CAF0C': (-27.8, 7.8, 96.9),
                 '2BE4B883': (36.7, -2.8, -57.2), 'CAB75D8E': (-27.6, -7.9, -96.7),
                 '0764575E': (-27.6, -7.9, -96.7)}            # aim(44, -19, 53, -15)
_ARMS_FADE = {'64AB9689': (27.2, -28.4, 37.6), '4CDEED50': (-21.2, 3.9, 71.8), '169CAF0C': (-21.2, 3.9, 71.8),
              '2BE4B883': (27.2, 28.4, -37.6), 'CAB75D8E': (-21.0, -3.9, -71.6),
              '0764575E': (-21.0, -3.9, -71.6)}               # aim(25, 0, 30, 5): the roar runs out
_ROAR = dict(drop=0.8, thighs=(-14, -14), shins=(12, 12), splay=13, spine=-22, head=-40, bones=_ARMS_ROAR)
_COIL = dict(drop=2.0, thighs=(-30, -30), shins=(24, 24), splay=9, spine=32, head=14, bones=_ARMS_COIL)
_POUND = dict(drop=0.4, thighs=(-8, -8), shins=(8, 8), splay=7, spine=-4, head=-10, raise_=8, swing=-48, elbow=72)


def _roar(**kw):
    p = dict(_ROAR)
    p.update(kw)
    return p


def _pound(**kw):
    p = dict(_POUND)
    p.update(kw)
    return p


MONGO_JUMPS['victory'] = (4.0, [
    (0.0, {}),
    (0.35, _COIL),                                                     # coil: deep crouch, folded forward
    (0.62, dict(_COIL, drop=2.3, spine=36, head=18)),                  # held breath, coiled tighter
    (0.82, _roar(drop=0.4, spine=-6, head=-18, bones=_ARMS_RISE)),     # explosive rise
    (0.97, _roar()),                                                   # ROAR
    (1.1, _roar(head=-44, spine=-25, drop=0.95, bones=_ARMS_SHAKE_A)),  # wild trembling hold, knee bounce
    (1.22, _roar(head=-35, spine=-19, drop=0.6, look=-6, bones=_ARMS_SHAKE_B)),
    (1.34, _roar(head=-44, spine=-25, drop=0.95, look=5, bones=_ARMS_SHAKE_A)),
    (1.46, _roar(head=-35, spine=-19, drop=0.6, look=-5, bones=_ARMS_SHAKE_B)),
    (1.58, _roar(head=-44, spine=-25, drop=0.95, look=6, bones=_ARMS_SHAKE_A)),
    (1.7, _roar(head=-35, spine=-19, drop=0.6, look=-4, bones=_ARMS_SHAKE_B)),
    (1.84, _roar(head=-42, spine=-24, drop=0.9, bones=_ARMS_SHAKE_A)),
    (2.1, _roar(head=-20, spine=-8, drop=0.4, bones=_ARMS_FADE)),      # the roar runs out
    (2.4, _pound()),                                                   # chest pound 1
    (2.6, _pound(raise_=20, swing=-34, elbow=50, drop=0.1)),
    (2.8, _pound(drop=0.6, spine=0)),                                  # chest pound 2
    (3.2, _menace()),                                                  # settle into the menacing crouch
    (4.0, {})])
# spin-out reworked as a fall (2026-11-16, user: "falls down and gets up"; replaces Thelonius's damped spin): the
# hit jolts him, he teeters back with windmilling arms, falls flat on his back (bounce), lies dazed shaking his head,
# sits up, pushes up through a crouch and stands. Whole-body turn and pelvis move: pose_key 'body' / 'move'
# (pelvis 16.6 above the ground in the stance; lying, it sits ~3.8 up; sitting ~3).
_LIE = dict(body=(-88, 0, 0), move=(0, -13.5, -7), raise_=58, swing=0, elbow=10, head=18, thighs=(-8, -14),
            shins=(10, 18), splay=10)


def _lie(**kw):
    p = dict(_LIE)
    p.update(kw)
    return p


MONGO_JUMPS['spin'] = (2.8, [
    (0.0, {}),
    (0.1, dict(drop=0.4, thighs=(-10, -10), shins=(10, 10), spine=-12, head=-16, raise_=40, swing=10, elbow=20)),             # the hit: jolted back
    (0.32, dict(body=(-22, 0, 4), move=(0, -0.5, -1), spine=-8, head=-10, raise_=75, swing=30, elbow=35,
                arms=(10, -6), thighs=(-34, -6), shins=(20, 4), splay=8)),                 # teetering, arms windmill
    (0.55, dict(body=(-60, 0, -3), move=(0, -6, -5), spine=-4, head=6, raise_=88, swing=40, elbow=30,
                arms=(-6, 12), thighs=(-40, -26), shins=(24, 30), splay=10)),              # falling
    (0.72, _lie(raise_=48, head=10, thighs=(-20, -24), shins=(30, 26))),                   # thud
    (0.84, _lie(body=(-80, 0, 0), move=(0, -12.4, -7), raise_=64, head=24, thighs=(-30, -34))),   # bounce
    (1.0, _lie()),                                                                         # flat out
    (1.25, _lie(look=-24, head=22)),                                                       # dazed head shake
    (1.45, _lie(look=22, head=22)),
    (1.62, _lie(look=0, head=26, raise_=40, swing=-6)),
    (1.9, dict(body=(-12, 0, 0), move=(0, -13.2, -6), spine=14, head=6, thighs=(-80, -80), shins=(-74, -74),
               splay=8, raise_=-40, swing=-6, elbow=-10)),                                # sits up, hands down
    (2.05, dict(body=(-4, 0, 0), move=(0, -7.8, -5), spine=26, head=-4, thighs=(-82, -80), shins=(-22, -18),
                splay=8, raise_=-30, swing=-22, elbow=0)),                                  # feet drawn in
    (2.2, dict(move=(0, -5.8, -4), spine=36, head=-12, thighs=(-74, -70), shins=(18, 22), splay=8, raise_=-10,
               swing=-36, elbow=10, reach=-10)),                                           # pushes into a crouch
    (2.5, dict(drop=1.2, move=(0, 0, -1.2), spine=12, head=-6, thighs=(-24, -24), shins=(22, 22), splay=5,
               raise_=-22, swing=-12)),                                                    # stands, shakes it off
    (2.8, {})])
LAND_SLOWER = 1.3        # standstill landing played 1.3x slower (0.75 -> 0.98 s; user: "a bit slower", 2026-11-15)
MONGO_JUMPS['landfromjump'] = (MONGO_JUMPS['landfromjump'][0] * LAND_SLOWER,
                               [(t * LAND_SLOWER, p) for t, p in MONGO_JUMPS['landfromjump'][1]])
# clips posed in the pose editor (devtools/posetool.py, 2026-11-16) replace the keys above: {clip: {seconds, keys:
# [[time, mongo_pose kwargs incl. drop]]}}; read last, so the editor showed exactly what gets built
MONGO_POSES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mongo_poses.json')
if os.path.exists(MONGO_POSES):
    import json as _json
    for _n, _c in _json.load(open(MONGO_POSES)).items():
        _k = [(t, {a: (tuple(v) if isinstance(v, list) else v) for a, v in p.items()}) for t, p in _c['keys']]
        if _n == 'idle':
            MONGO_IDLE = (_c['seconds'], _k)
        else:
            MONGO_JUMPS[_n] = (_c['seconds'], _k)


STRUCTURE_TEX = 'gcn/textures/structure/structure.tex'


def fnv1a(s):
    h = 0x811C9DC5
    for c in s.lower().encode():
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def renamed_clip(model, old, new):
    """A .trm with the clip named `old` renamed `new` (clip records start with the FNV-1a hash of the name, BE)."""
    a, b = struct.pack('>I', fnv1a(old)), struct.pack('>I', fnv1a(new))
    assert model.count(a) == 1 and model.count(b) == 0, (model.count(a), model.count(b))
    return model.replace(a, b)
CUPCAKE = 'gcn/models/mountcupcakehorse.trm'


def hidden(model):
    """Copy of a .trm whose triangles all have zero area: in every GCN native geometry (chunk 0x510) each display
    list vertex's position index is set to 0, so nothing is drawn while the meshes, bones, clips and bounds stay.
    (The game ignored both the atomics' render flag and material alpha 0.)

    Native geometry payload (after the 0x510 header and its struct header): u32 LE 6, u32 LE 0x2C, u32 LE data
    size, ..., +0x14 u32 BE attribute count, then 8 bytes per attribute {u32 BE array offset, attr (9 position,
    10 normal, 13 texcoord), element size, index type (2 u8, 3 u16), 0}, then 8 bytes {0, display list size},
    then the GX display list (0x90/0x98/0xA0 + u16 BE count + count x one index per attribute) and the arrays."""
    d = bytearray(model)
    n = 0
    for i in range(0, len(d) - 40, 2):              # Mongo's chunks are only 2-byte aligned
        t, size, ver = struct.unpack_from('<3I', d, i)
        if t != 0x510 or ver != 0x1803FFFF:
            continue
        pl = i + 24
        na = struct.unpack_from('>I', d, pl + 0x14)[0]
        ents = [struct.unpack_from('>IBBBB', d, pl + 0x18 + 8 * k) for k in range(na)]
        sizes = [1 if e[3] == 2 else 2 for e in ents]
        pos = [k for k, e in enumerate(ents) if e[1] == 9]
        assert pos and all(e[3] in (2, 3) for e in ents), ents
        poff = sum(sizes[:pos[0]])
        base = pl + 0x18 + 8 * na + 8
        end = base + ents[0][0]
        q = base
        while q < end:
            op = d[q]
            if op == 0:
                q += 1
                continue
            assert op & 0xF8 in (0x90, 0x98, 0xA0), hex(op)
            cnt = struct.unpack_from('>H', d, q + 1)[0]
            q += 3
            for _ in range(cnt):
                d[q + poff:q + poff + sizes[pos[0]]] = bytes(sizes[pos[0]])
                q += sum(sizes)
        assert q == end
        n += 1
    assert n, 'no native geometry found'
    return bytes(d), n


def stretch_clip(model, name, seconds):
    """A .trm with clip `name` slowed to `seconds`: its length, every key time of its channels and its event times
    scaled (in place; the cupcake horse's tables don't all parse with trmclips.Trm, one channel of its unnamed clip
    is malformed). Used on the hidden mount's 'spin' (2026-11-16): the spin-out lasts as long as the MOUNT's spin
    clip (cupcake 1.87 s cut Mongo's 2.8 s fall short), so it is stretched to Mongo's clip."""
    d = bytearray(model)
    c = struct.unpack_from('>12H', d, 16)
    na, nb, nn, ncl, nch, nk, nev = c[2], c[5], c[6], c[8], c[9], c[10], c[11]
    block = 0x98 + 8 * na + 8 * nn + 2 * nb + 0x40 * nb
    ch = block + 0x20 * ncl
    ki = ch + 0x10 * nch
    ev = ki + 8 * nk
    h = fnv1a(name)
    for k in range(ncl):
        r = block + 0x20 * k
        hh, n, old = struct.unpack_from('>IIf', d, r)
        if hh != h:
            continue
        flags, fch, fev = struct.unpack_from('>III', d, r + 16)
        f = seconds / old
        struct.pack_into('>f', d, r + 8, seconds)
        for j in range(n):
            _, nkeys, _, fk = struct.unpack_from('>4I', d, ch + 0x10 * (fch + j))
            assert fk + nkeys <= nk
            for q in range(nkeys):
                a = ki + 8 * (fk + q)
                struct.pack_into('>f', d, a, struct.unpack_from('>f', d, a)[0] * f)
        for j in range(flags & 0xFFFF):
            a = ev + 8 * (fev + j)
            struct.pack_into('>f', d, a, struct.unpack_from('>f', d, a)[0] * f)
        return bytes(d), old
    raise KeyError(name)


# Sound descriptor for character 13, stored over the root copy of the unused music bank gcn/audio/mus_ui_win_01.fsb
# (the character copy's m_szSoundDescriptorName = audio|mus_ui_win_01.fsb). The sound system opens descriptors through
# its own file system ([0x80303F10], open 0x800A9780 in 0x8007DE20): a models|debug/dbgsphere.trm path failed to open
# there (descriptor object left empty, never stored), so it has to be an audio| path. Made from Gingy's: his voice lines stay; the cupcake's rolling
# 'engine' and all walk / run / skid footsteps go (the hidden mount fires those); a 2-sample bank is added and
# Mongo's walk events play his Suburbs steps. Mongo's 'walk' clip fires anim events 4 and 5 (the Suburbs
# EntityWorldAnimation plays crt_mongo_step01 / 02 on them), which are ANIMEVENT_WALK_LEFT_FOOTSTEP_01 /
# ANIMEVENT_WALK_RIGHT_FOOTSTEP_01 in the game's event table (0x802F0BE0).
SOUND_DESCRIPTOR = 'gcn/audio/mus_ui_win_01.fsb'
GINGY_SOUNDS = 'common/audio/gingerbreadman.sounddescriptor'
VOICE_FREQ = 11000                  # Gingy's voice lines play at 16000: about 6.5 semitones lower
MONGO_STEPS = '''
//----------------------------------------------------------------------------------------------------------------------------
// Giant Gingy (Mongo): his footsteps from Suburbs of Far Far Away (added to playerSFXgen.fsb)
//----------------------------------------------------------------------------------------------------------------------------

event "ANIMEVENT_WALK_LEFT_FOOTSTEP_01" { start "crt_mongo_step01.wav" {} }

event "ANIMEVENT_WALK_RIGHT_FOOTSTEP_01" { start "crt_mongo_step02.wav" {} }
'''


# Mongo's two Suburbs steps are appended to the shared bank playerSFXgen.fsb (every language folder). Character 13's
# descriptor keeps Gingy's bank list unchanged ({playerSFXgen.fsb} {playerSFXginger.fsb}); other characters load the
# same shared bank but never name the two extra samples. What was tried and seen in game (2026-11-15):
#   - Suburbs world bank listed first: no sound at all for character 13.
#   - a steps-only bank listed third (gcn/audio/english/mus_ui_win_01.fsb): voices fine, no step even on a test
#     event that played its voice.
#   - Gingy's bank merged with the steps under another name, replacing playerSFXginger.fsb: the spin-out voice went
#     too, although its samples were in the merged bank (the bank seems to be needed under its own name).
#   - the steps appended to playerSFXgen.fsb: still silent. Read from RAM: character 13's parsed descriptor resolves
#     only samples in its last bank (playerSFXginger.fsb); every entry whose samples are in playerSFXgen.fsb (the
#     steps, the weapon hits) comes out empty ('05 00 ff': start, 0 samples). Rider anim events do reach it (the
#     rider handle callback near 0x8004C910 and the mount one at 0x80090F58 both call 0x8007FD30(descriptor
#     car+0x374, ..., event): entry = [descriptor+0x24][event]), and events 4 / 5 are in its table.
# So the steps and the low voice copies go into Gingy's own bank (every language), under its own name.
LANGS = ('english', 'french', 'german')
GEN_BANK = 'gcn/audio/%s/playersfxgen.fsb'
GINGER_BANK = 'gcn/audio/%s/playersfxginger.fsb'
VOICE_OLD, VOICE_NEW = 'e_gingy_', 'e_mongo_'
SUBURBS_BANK = 'gcn/audio/%s/worldsuburbssfx.fsb'
MONGO_SAMPLES = ('crt_mongo_step01.wav', 'crt_mongo_step02.wav')


def fsb_names(fsb):
    n, shs = struct.unpack_from('<2I', fsb, 4)
    o, out = 24, []
    for _ in range(n):
        size = struct.unpack_from('<H', fsb, o)[0]
        out.append(fsb[o + 2:o + 32].split(b'\0')[0].decode('latin1'))
        o += size
    return out


def fsb_merge(a, b):
    """One FSB3 bank with a's samples, then b's (headers back to back, then the data back to back)."""
    na, sa, da, ver, mode = struct.unpack_from('<5I', a, 4)
    nb, sb, db, verb, modeb = struct.unpack_from('<5I', b, 4)
    assert (ver, mode) == (verb, modeb), ((ver, mode), (verb, modeb))
    heads = a[24:24 + sa] + b[24:24 + sb]
    data = a[24 + sa:24 + sa + da] + b[24 + sb:24 + sb + db]
    return b'FSB3' + struct.pack('<5I', na + nb, len(heads), len(data), ver, mode) + heads + data


def fsb_subset(fsb, names):
    """FSB3 bank with only the named samples: header {'FSB3', count, headers size, data size, version, mode}, the
    sample headers (u16 size + name[30] + length, compressed size, ...), then the sample data back to back."""
    n, shs, ds, ver, mode = struct.unpack_from('<5I', fsb, 4)
    o, pos, heads, datas = 24, 24 + shs, [], []
    for _ in range(n):
        size = struct.unpack_from('<H', fsb, o)[0]
        name = fsb[o + 2:o + 32].split(b'\0')[0].decode('latin1')
        csize = struct.unpack_from('<I', fsb, o + 36)[0]
        if name in names and name not in [h[0] for h in heads]:
            heads.append((name, fsb[o:o + size]))
            datas.append(fsb[pos:pos + csize])
        pos += csize
        o += size
    assert [h[0] for h in heads] == list(names), heads
    hb, db = b''.join(h for _, h in heads), b''.join(datas)
    return b'FSB3' + struct.pack('<5I', len(heads), len(hb), len(db), ver, mode) + hb + db


def fsb_samples(fsb):
    """[(name, sample header, sample data)] of an FSB3 bank."""
    n, shs = struct.unpack_from('<2I', fsb, 4)
    o, pos, out = 24, 24 + shs, []
    for _ in range(n):
        size = struct.unpack_from('<H', fsb, o)[0]
        name = fsb[o + 2:o + 32].split(b'\0')[0].decode('latin1')
        csize = struct.unpack_from('<I', fsb, o + 36)[0]
        out.append((name, fsb[o:o + size], fsb[pos:pos + csize]))
        pos += csize
        o += size
    return out


def fsb_build(samples, like):
    """FSB3 bank from [(name, header, data)], version and mode taken from the bank `like`."""
    ver, mode = struct.unpack_from('<2I', like, 16)
    hb, db = b''.join(h for _, h, _ in samples), b''.join(d for _, _, d in samples)
    return b'FSB3' + struct.pack('<5I', len(samples), len(hb), len(db), ver, mode) + hb + db


def renamed(head, name, freq):
    """Sample header with another name (30 bytes) and default frequency (+52)."""
    h = bytearray(head)
    assert len(name) < 30
    h[2:32] = name.encode('latin1').ljust(30, b'\0')
    struct.pack_into('<i', h, 52, freq)
    return bytes(h)


def mongo_bank(ginger, suburbs):
    """Gingy's bank (as shipped) + Mongo's two steps + low copies of Gingy's voice samples (e_gingy_* -> e_mongo_*,
    played at VOICE_FREQ instead of 16000). Normal Gingy's descriptor never names the added samples."""
    base = [s for s in fsb_samples(ginger) if not s[0].startswith((VOICE_NEW, 'crt_mongo'))]
    steps = [s for s in fsb_samples(suburbs) if s[0] in MONGO_SAMPLES][:len(MONGO_SAMPLES)]
    assert [s[0] for s in steps] == list(MONGO_SAMPLES)
    low = [(VOICE_NEW + n[len(VOICE_OLD):], renamed(h, VOICE_NEW + n[len(VOICE_OLD):], VOICE_FREQ), d)
           for n, h, d in base if n.startswith(VOICE_OLD)]
    return fsb_build(base + steps + low, ginger), len(low)


def mongo_sounds(gingy):
    t = gingy.decode('latin1')
    nl = '\r\n' if '\r\n' in t else '\n'
    assert t.count('\t{"playerSFXgen.fsb"}' + nl + '\t{"playerSFXginger.fsb"}' + nl + '}') == 1, 'bank list changed'
    # deeper voice: the voice lines name the low copies (e_mongo_*, header rate VOICE_FREQ) and play them at their own
    # rate ('{}'). Changing 'deffreq' was read into the parsed data (11000.0 seen in RAM) but did not change the pitch.
    assert t.count('deffreq BASE_FREQ') > 10
    t = t.replace(VOICE_OLD, VOICE_NEW).replace('{deffreq BASE_FREQ}', '{}')
    cut = t.index('// Virtual Surfaces')
    cut = t.rindex('//---', 0, cut)                 # keep everything before the walk / footstep / engine part
    return (t[:cut] + MONGO_STEPS.replace('\n', nl)).encode('latin1')


# Character 13's name: a new string at the end of each language's localised text (id 548 = 0x224, the character
# copy's m_nName). File layout: u16 0, u32 1, u32 1, u32 count (548), count x u32 offsets (file offset - 6), then
# UTF-16LE strings, each ending in u16 0 and padded to 4 bytes with 0xC5 bytes. Gingy's name is id 0x122.
TEXT = 'common/globals/localisedtext/%s.dat'
NAME_ID = 548
NAMES = {'english': 'Mongo', 'french': 'Mongo', 'german': 'Mongo'}


def add_string(dat, text):
    """dat with one more string at the end (its id = the old count); every old offset moves by 4."""
    d = bytearray(dat)
    c = struct.unpack_from('<I', d, 10)[0]
    offs = list(struct.unpack_from('<%dI' % c, d, 14))
    body = d[14 + 4 * c:]
    pad = (-len(d)) % 4
    s = text.encode('utf-16le') + b'\0\0'
    s += b'\xc5' * ((-len(s)) % 4)
    new_off = len(d) + pad + 4 - 6                   # where the string lands once the table has one more word
    out = bytearray(d[:10]) + struct.pack('<I', c + 1) + struct.pack('<%dI' % (c + 1), *([o + 4 for o in offs] + [new_off]))
    out += body + b'\xc5' * pad + s
    return bytes(out), c


def read_string(dat, k):
    c = struct.unpack_from('<I', dat, 10)[0]
    o = struct.unpack_from('<I', dat, 14 + 4 * k)[0] + 6
    e = o
    while dat[e:e + 2] != b'\0\0':
        e += 2
    return dat[o:e].decode('utf-16le')


def shipped(p, path):
    """A file as shipped (its entry in Packfile.table.orig; put() never overwrites old data)."""
    orig = open(TABLE_BACKUP, 'rb').read()
    e, size, flag, slot = p.files[path]
    osize, ooff = struct.unpack_from('<I', orig, e + 4)[0], struct.unpack_from('<I', orig, slot)[0]
    p.f.seek(ooff)
    d = p.f.read(osize)
    return zlib.decompress(d[8:]) if d[:4] == b'!CMP' else d


def restore_entry(path):
    """Put a file's table entry (size and data offset) back to the shipped one from Packfile.table.orig (its shipped
    data is still in the pack: put() only appends). True if it changed."""
    orig = open(TABLE_BACKUP, 'rb').read()
    p = Pak(PACK)
    e, size, flag, slot = p.files[path]
    n = 4 + 4 * flag                                     # size word + one data offset per stored copy
    want = struct.unpack_from('<I', orig, e + 4) + struct.unpack_from('<%dI' % flag, orig, slot)
    have = (size,) + struct.unpack_from('<%dI' % flag, p.table, slot)
    if have == want:
        return False
    struct.pack_into('<I', p.table, e + 4, want[0])
    struct.pack_into('<%dI' % flag, p.table, slot, *want[1:])
    p.f.seek(0)
    p.f.write(p.table)
    p.f.flush()
    return True


def main():
    if '--restore' in sys.argv:
        t = open(TABLE_BACKUP, 'rb').read()
        with open(PACK, 'r+b') as f:
            f.write(t)
        print('file table restored')
        return
    if not os.path.exists(TABLE_BACKUP):
        with open(PACK, 'rb') as f:
            open(TABLE_BACKUP, 'wb').write(f.read(0xF000))
    p = Pak(PACK)
    g = p.get(GINGY_TEX)
    if any(n == 'Mongo' for n, _, _ in rwtex.textures(g)):
        print('Mongo already in', GINGY_TEX)
    else:
        new = rwtex.add(g, p.get(SUBURBS_TEX), 'Mongo')
        p.put(GINGY_TEX, new)
        back = Pak(PACK).get(GINGY_TEX)
        assert back == new
        print('%s: %d -> %d bytes, textures %s' % (GINGY_TEX, len(g), len(new),
                                                   [n for n, _, _ in rwtex.textures(back)]))
    p = Pak(PACK)
    m, n = hidden(p.get(CUPCAKE))
    m, old = stretch_clip(m, 'spin', MONGO_JUMPS['spin'][0])    # spin-out lasts until Mongo's fall has ended
    print('hidden mount spin: %.2f -> %.2f s' % (old, MONGO_JUMPS['spin'][0]))
    if p.get(HIDDEN_MOUNT) == m:
        print('hidden mount already in', HIDDEN_MOUNT)
    else:
        p.put(HIDDEN_MOUNT, m)
        assert Pak(PACK).get(HIDDEN_MOUNT) == m
        print('%s: cupcake horse, %d meshes flattened (%d bytes)' % (HIDDEN_MOUNT, n, len(m)))
    # Sound banks (.fsb) must be stored raw: the sound system reads them straight from the pack, and every shipped
    # bank is uncompressed. (pak.put compressed by default: every bank stored before 2026-11-15 late was unreadable,
    # which is what all the 'missing sound' tries really showed.) Files tried earlier go back to their shipped entries.
    for f in [GEN_BANK % lang for lang in LANGS] + ['gcn/audio/english/mus_ui_win_01.fsb']:
        if restore_entry(f):
            print(f, 'back to the shipped entry')
    p = Pak(PACK)
    for lang in LANGS:
        f = GINGER_BANK % lang
        bank, nlow = mongo_bank(shipped(p, f), p.get(SUBURBS_BANK % lang))   # always from the shipped bank
        if p.stored(f) != bank:
            p.put(f, bank, compress=False)
            p = Pak(PACK)
        assert p.stored(f) == bank
        print('%s: + Mongo steps + %d low voice copies, %d samples, %d bytes, stored raw' % (
            f, nlow, len(fsb_names(bank)), len(bank)))
    for lang, name in NAMES.items():
        f = TEXT % lang
        cur = p.get(f)
        # keep a text that already names Mongo: trackslot.py adds the custom tracks' names to these files too, and
        # rebuilding from the shipped text dropped them (2026-11-16)
        if read_string(cur, NAME_ID) == name:
            print('%s: string %d already %r (kept)' % (f, NAME_ID, name))
            continue
        orig = shipped(p, f)
        new, nid = add_string(orig, name)
        assert nid == NAME_ID, nid
        for k in (0, 0x122, NAME_ID - 1):                 # old strings unchanged
            assert read_string(new, k) == read_string(orig, k), k
        assert read_string(new, NAME_ID) == name
        if p.get(f) != new:
            p.put(f, new)
            p = Pak(PACK)
        assert p.get(f) == new
        print('%s: string %d = %r' % (f, NAME_ID, name))
    s = mongo_sounds(p.get(GINGY_SOUNDS))
    if p.get(SOUND_DESCRIPTOR) == s:
        print('sound descriptor already in', SOUND_DESCRIPTOR)
    else:
        p.put(SOUND_DESCRIPTOR, s)
        assert Pak(PACK).get(SOUND_DESCRIPTOR) == s
        print('%s: Mongo sound descriptor (%d bytes)' % (SOUND_DESCRIPTOR, len(s)))
    # select screen: Mongo with an 'idle' clip, and his texture in the menu dictionary
    p = Pak(PACK)
    sel, nch = mongo_model(p.get("gcn/models/animmongo.trm"), p.get(GINGY_RIDER), p.get(LABTECH), p.get(THELONIUS))
    if p.get(SELECT_MODEL) != sel:
        p.put(SELECT_MODEL, sel)
        p = Pak(PACK)
    assert p.get(SELECT_MODEL) == sel
    print('%s: Mongo + %d clips (channels %s), %d bytes' % (SELECT_MODEL, len(nch) - 1, nch, len(sel)))
    # (likewise keep a structure.tex that has Mongo: trackmenu.py puts the custom tracks' menu pictures in it)
    st = p.get(STRUCTURE_TEX)
    st_new = st if any(n == 'Mongo' for n, _, _ in rwtex.textures(st)) else \
        rwtex.add(shipped(p, STRUCTURE_TEX), p.get(SUBURBS_TEX), 'Mongo')
    if p.get(STRUCTURE_TEX) != st_new:
        p.put(STRUCTURE_TEX, st_new)
        p = Pak(PACK)
    assert p.get(STRUCTURE_TEX) == st_new
    print('%s: + Mongo, %d textures' % (STRUCTURE_TEX, len(rwtex.textures(st_new))))
    # race HUD icons (devtools/mongoicon.py; user, 2026-11-17: Gingy's mirrored and mad, then the user's own edit):
    # a 6th PlayerIcons page in structure.tex and pictures 39..41 in seap|PlayerIcons.bin (rebuilt from the shipped
    # file each time); thirteen.py sets Mongo's icon sequence to 13
    import mongoicon
    st2, seap = mongoicon.hud(p.get(STRUCTURE_TEX), shipped(p, mongoicon.SEAP), mongoicon.final_icons(p))
    for f, new in ((STRUCTURE_TEX, st2), (mongoicon.SEAP, seap)):
        if p.get(f) != new:
            p.put(f, new)
            p = Pak(PACK)
        assert p.get(f) == new
    print('HUD icons: %s + %s, %s %d bytes' % (STRUCTURE_TEX, mongoicon.PAGE, mongoicon.SEAP, len(seap)))
    # ... and the same page in every level's own textures (the race HUD reads them there; without it every racer's
    # icon vanished, 2026-11-17)
    icon_dicts = [f for f in mongoicon.icon_dicts(p) if f != STRUCTURE_TEX]
    for f in icon_dicts:
        new = mongoicon.with_page(p.get(f), st2)
        if p.get(f) != new:
            p.put(f, new)
            p = Pak(PACK)
        assert p.get(f) == new
    print('HUD icons: %s added to %d level texture files' % (mongoicon.PAGE, len(icon_dicts)))
    # every stored copy of each changed file points at the new data (files put before pak.put did that)
    p = Pak(PACK)
    managed = [GINGY_TEX, HIDDEN_MOUNT, SOUND_DESCRIPTOR, SELECT_MODEL, STRUCTURE_TEX, 'gcn/seap/playericons.bin'] + \
              icon_dicts + \
              [GINGER_BANK % l for l in LANGS] + [TEXT % l for l in NAMES]
    for f in managed:
        if p.sync_copies(f):
            print(f, 'all %d copies now point at the new data' % len(p.copies(f)))
        assert len(set(p.copies(f))) == 1, f


if __name__ == '__main__':
    main()
