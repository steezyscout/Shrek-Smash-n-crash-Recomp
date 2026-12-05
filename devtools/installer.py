"""Base patch + content packs -> a modded disc (docs/CONTENT_PACKS_PLAN.md, phase 2: tracks are packs).

  python devtools/installer.py make-base <out.snbase>
        the base patch from G4IP52_mod: everything except the tracks (Mongo, icons, fixes) + the DOL that reads its
        track count at run time, as deltas against the original disc (no game data)
  python devtools/installer.py build <original.iso> <base.snbase> [<pack folder> ...] [--out <iso>]
        a modded copy of the disc with those packs: characters (at most 1 for now: Mongo) and tracks, in that order
        (menu order)
  python devtools/installer.py compare <modded.iso> <mod folder>
        every Packfile.dat file and the DOL against a mod folder (e.g. G4IP52_mod)

Base patch file: b'SNCBASE1' + u32 manifest length + manifest (JSON) + LZMA(blobs).
The disc is written like modpatch.apply: the new DOL and Packfile.dat go into the empty gap after the FST, the
header (+0x420) and the FST entry point at them, the old Packfile.dat area is zeroed.
"""
import json
import lzma
import os
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import contentpack as C        # noqa: E402
import gcdisc                  # noqa: E402
import modpatch                # noqa: E402
import pak                     # noqa: E402

MAGIC = b'SNCBASE1'
BASE_VERSION = 8                              # 8: single XFB (+660 KB) + Level heap 1.83 MB; 7: Level only
STRUCTURE = 'gcn/textures/structure/structure.tex'
DESC_LIST = 'common/globals/template_staticleveldescriptorlist.txt'
TEXT = 'common/globals/localisedtext/%s.dat'
FIRST_AFTER = 'R21M_DragonsLair'              # the last stock race in the descriptor list (the arenas follow)
MAX_TRACKS = 3                                # menu picture slots (trackmenu.SLOTS); the selector holds 8


def level_paths(lid):
    return {'ent': 'common/levels/%s/%s.ent' % (lid, lid), 'path': 'common/levels/%s/%s.path' % (lid, lid),
            'wcol': 'common/levels/%s/%s.wcol' % (lid, lid), 'uvanim': 'common/levels/%s/%s.uvanim' % (lid, lid),
            'trm': 'gcn/levels/%s/%s.trm' % (lid, lid), 'tex': 'gcn/textures/%s/%s.tex' % (lid, lid)}


# ---------------- the base patch ----------------

def mongo_files(p):
    """Files Mongo's pack changes (phase 3 legacy layout): his model / mount / descriptor over spare files, his
    samples in Gingy's banks, his texture in Gingy's dictionary and structure.tex, his name, the icon pages."""
    import giantgingy_assets as GA
    import mongoicon
    out = {GA.SELECT_MODEL, GA.HIDDEN_MOUNT, GA.SOUND_DESCRIPTOR, GA.GINGY_TEX, STRUCTURE, mongoicon.SEAP}
    out |= {GA.GINGER_BANK % l for l in C.LANGS} | {TEXT % l for l in C.LANGS}
    out |= {f for f in p.files if f.startswith('gcn/textures/') and f.endswith('.tex')}
    return out


def base_files(game, mod):
    """{path: (content, compressed)} of every file the base patch itself changes: G4IP52_mod's changes minus the
    tracks' (their files, the descriptor list, names, menu pictures and seap files) and minus Mongo's (now a pack).
    Since phase 3 this is empty: the base is the DOL only."""
    import trackmenu as TM
    import trackslot
    track_files = set()
    for tr in trackslot.TRACKS:
        track_files |= set(level_paths(tr['name'].lower()).values())
    menu_seaps = {s[0] for s in TM.SETS.values()}
    mongo = mongo_files(mod)
    out = {}
    for p in mod.files:
        if p in track_files or p == DESC_LIST or p in menu_seaps or p in mongo:
            continue
        if not game.has(p):
            raise ValueError('new file %s is not a track file: the base patch can only change files' % p)
        data = mod.get(p)
        if data != game.get(p):
            out[p] = (data, mod.stored(p)[:4] == b'!CMP')
    return out


def _unpaint_slots(st, stock, n):
    """structure.tex with the CMPR blocks under the first n track-picture slots of each set copied from stock."""
    import trackmenu as TM
    d = bytearray(st)
    for key, (seap, tex, page, pw, size, xy, stock_tex, sxy, box, pxy) in TM.SETS.items():
        dd, w, h = TM._tex(d, tex)
        sd, sw, sh = TM._tex(stock, tex)
        assert (w, h) == (sw, sh)
        for k in range(n):
            x0, y0 = TM.SLOTS[key][k]
            x1, y1 = x0 + size[0], y0 + size[1]
            for by in range(y0 // 4 * 4, min(h, (y1 + 3) // 4 * 4), 4):
                for bx in range(x0 // 4 * 4, min(w, (x1 + 3) // 4 * 4), 4):
                    tile = (by // 8) * (w // 8) + bx // 8
                    sub = ((by % 8) // 4) * 2 + (bx % 8) // 4
                    o = (tile * 4 + sub) * 8
                    d[dd + o:dd + o + 8] = stock[sd + o:sd + o + 8]
    return bytes(d)


def make_base(out, iso=C.ORIG_ISO):
    import packbuild
    import tempfile
    game = C.Game(iso)
    mod = pak.Pak(packbuild.MOD)
    files = base_files(game, mod)
    import subprocess                     # (own process: thirteen.py drops devtools from sys.path, dis.py)
    dols = {}
    for key, extra in (('character', []), ('no_character', ['--no-character'])):
        tmp = os.path.join(tempfile.gettempdir(), 'snc_base_main_%s.dol' % key)
        subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'thirteen.py'),
                        '--out', tmp] + extra, check=True, stdout=subprocess.DEVNULL)
        dols[key] = open(tmp, 'rb').read()
    # the one character slot (type 12): its tables in the DOL section are written by the installer from the
    # pack (phase 4 step A); thirteen.py --layout says where
    lay = json.loads(subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     'thirteen.py'), '--layout'], check=True, capture_output=True, text=True).stdout)
    slot = dict(layout=lay, name_id=548)
    disc = game.disc
    orig_dol = disc.read(disc.dol_off, disc.dol_len)
    _, poff, psize = disc.file('Packfile.dat')
    blobs = bytearray()

    def blob(b):
        s = len(blobs)
        blobs.extend(b)
        return [s, len(b)]
    recs = []
    for p in sorted(files):
        data, cmp = files[p]
        ops = modpatch.delta(game.get(p), data)
        r = dict(path=p, cmp=cmp, sha1=C.sha1(data))
        if len(ops) < 0.9 * len(data):
            r.update(recipe='delta', blob=blob(ops))
        else:
            r.update(recipe='raw', blob=blob(data))
        recs.append(r)
        print('  %-58s %-5s %9d -> %8d' % (p, r['recipe'], len(data), r['blob'][1]))
    man = dict(version=BASE_VERSION, game='G4IP52', disc_size=os.path.getsize(iso),
               orig=dict(pack_size=psize, pack_sha1=modpatch._sha1_region(disc.f, poff, psize),
                         dol_sha1=C.sha1(orig_dol)),
               dols={k: dict(size=len(d), sha1=C.sha1(d), delta=blob(modpatch.delta(orig_dol, d)))
                     for k, d in dols.items()},
               files=recs, max_tracks=MAX_TRACKS, max_characters=1, character_slot=slot)
    mj = json.dumps(man).encode()
    with open(out, 'wb') as f:
        f.write(MAGIC + struct.pack('<I', len(mj)) + mj + lzma.compress(bytes(blobs), preset=9 | lzma.PRESET_EXTREME))
    print('base patch %s: %d bytes, %d files' % (out, os.path.getsize(out), len(recs)))


def read_base(path):
    d = open(path, 'rb').read()
    if d[:8] != MAGIC:
        raise SystemExit('Not a SnC base patch: %s' % path)
    n = struct.unpack_from('<I', d, 8)[0]
    return json.loads(d[12:12 + n]), lzma.decompress(d[12 + n:])


def settings_sha1(settings):
    import hashlib
    return hashlib.sha1(json.dumps(settings, sort_keys=True).encode()).hexdigest()


# ---------------- characters ----------------

# the race loads textures|Characters/<name>.tex per character type (DOL table 0x803281C8); a character pack's
# texture goes into its base character's dictionary
CHARACTER_TEX = ('CharacterShrek', 'CharacterDonkey', 'CharacterFiona', 'CharacterGingerbreadMan',
                 'CharacterPussInBoots', 'CharacterPrinceCharming', 'CharacterHumpty', 'CharacterRedRidingHood',
                 'CharacterPinocchio', 'CharacterThreeLittlePigs', 'CharacterGoldilocks', 'CharacterThelonius')


def character_tex_path(base_type):
    return 'gcn/textures/characters/%s.tex' % CHARACTER_TEX[base_type].lower()


def install_character(P, game, folder, slot, log=print):
    """A character pack into the open pack P (the DOL's one character slot). Returns ({section offset: bytes},
    DOL changes for apply_character_dol). Optional parts (2026-11-17, a custom character on Goldilocks): 'mount' (else the base
    character's mount), own sound banks (else the descriptor keeps the base's banks), 'behaviours' (Mongo's leg
    hitbox / landing sync, melee immunity, podium camera: else their hooks are switched off)."""
    import giantgingy_assets as GA
    import mongoicon
    import rwtex
    from PIL import Image
    m = C.load(folder)
    if m['kind'] != 'character':
        raise SystemExit('%s is not a character pack' % folder)
    lay = slot['layout']
    fixed = lay['fixed_behaviours']
    b = m['settings'].get('behaviours') or {}
    if b and (b.get('leg_hitbox', {}).get('cooldown_updates') != fixed['cooldown_updates'] or
              [b.get('running_landing_sync', {}).get(k) for k in ('seconds', 'rate')] != fixed['running_landing'] or
              bool(b.get('melee_immune')) != fixed['melee_immune']):
        raise SystemExit('Character %s asks for behaviours this version has built in differently (leg cooldown, '
                         'landing sync, melee immunity).' % m['id'])
    base_type = C.STOCK_CHARACTERS.index(m['base_character'])
    if base_type != lay.get('base', {}).get('type', 3) and 'base' not in lay:
        raise SystemExit('This base patch can only build characters on Gingy (rebuild it: installer.py make-base).')
    off = [k for k in ('legs', 'immune', 'podcam') if not b]
    dol = dict(base_type=base_type, hooks_off=off, walk_fill='walk' in m['settings'].get('animation_slots', {})
               .values())
    log('character: %s (%s), on %s' % (m['name']['english'], m['id'], m['base_character']))

    def put(path, data, compress=True):
        P.put(path, data, compress=compress)
        P.sync_copies(path)
    # its own files (phase 4 B1 / RE-2; was: over the spare debug models, mus_ui_win_01.fsb and into Gingy's banks)
    cid = m['id']
    paths = character_paths(cid)

    def add(path, data, compress=True):
        if path in P.files:
            raise SystemExit('Character %s: %s already exists (two packs with the same id?)' % (cid, path))
        P.add_file(path, data, compress=compress)
    add(paths['model_file'], C.resolve(folder, m['model'], game))
    if m.get('mount'):
        add(paths['mount_file'], C.resolve(folder, m['mount'], game))
    else:
        paths = dict(paths, mount=None)                    # the base character's mount stays
    desc = C.resolve(folder, m['sound_descriptor'], game).decode('latin1')
    banks = m.get('sounds', {}).get('banks', {})
    if banks:
        desc = own_bank_descriptor(desc, paths['bank'])
    add(paths['descriptor_file'], desc.encode('latin1'))
    for lang in (C.LANGS if banks else ()):                # its own bank, stored raw (banks are read raw)
        add(paths['bank_file'] % lang, C.resolve(folder, banks[cid], game, lang), compress=False)
    tex = C.resolve(folder, m['texture'], game)
    # an optional 'texture_select' (same names, small) goes into structure.tex, which stays loaded in the menus
    # (the custom character's full-quality textures are about 2 MB; 2026-11-17)
    sel = C.resolve(folder, m['texture_select'], game) if m.get('texture_select') else tex
    for path, d in ((character_tex_path(base_type), tex), (STRUCTURE, sel)):
        for name in m['texture']['names']:
            put(path, rwtex.add(P.get(path), d, name))
    for lang in C.LANGS:
        dat, nid = GA.add_string(P.get(TEXT % lang), m['name'][lang])
        if nid != slot['name_id']:
            raise SystemExit('Internal error: the character name got text id %d, not %d' % (nid, slot['name_id']))
        put(TEXT % lang, dat)
    icons = [Image.open(os.path.join(folder, m['pictures']['icon_%d' % k])).convert('RGBA') for k in range(3)]
    st, seap = mongoicon.hud(P.get(STRUCTURE), game.get(mongoicon.SEAP), icons)
    put(STRUCTURE, st)
    put(mongoicon.SEAP, seap)
    n = 0
    for f in mongoicon.icon_dicts(P):                      # every level's textures get the icon page
        if f != STRUCTURE:
            put(f, mongoicon.with_page(P.get(f), st))
            n += 1
    log('  model, %s, sounds (%s), texture, name, icons (+ %d level texture files)' % (
        'mount' if m.get('mount') else "the base's mount", 'own bank' if banks else "the base's banks", n))
    if off:
        log("  Mongo's behaviours off: %s" % ', '.join(off))
    return character_tables(m, lay, slot['name_id'], paths), dol


def slim_loading_pictures(P, log=print):
    """Every track's loading picture (structure/ps2load_NN.tex 'PS2Load_NN', 512 x 512 CI8, 257 KB) re-encoded as
    CMPR (128 KB, the format of the fonts beside it): it stays in the Graphics heap for the whole race (memory census
    2026-11-17), so every race gets 128 KB back. The fonts and the ladybug in the same files are left as they are."""
    import rwtex
    import trm2gltf as X
    n = 0
    for path in sorted(f for f in P.files if f.startswith('gcn/textures/structure/ps2load_') and f.endswith('.tex')):
        d = P.get(path)
        for name, at, ln in rwtex.textures(d):
            if name.lower().startswith('ps2load') and d[at + 24 + 98] != 14:
                w, h, rgba = X.decode_texture(d, name)
                d = rwtex.replace(d, name, rwtex.encode_cmpr(name, w, h, rgba))
                P.put(path, d, compress=True)
                P.sync_copies(path)
                n += 1
    log('loading pictures: %d re-encoded as CMPR (-128 KB of race memory)' % n)


def _dol_off(d, a):
    hdr = struct.unpack('>54I', d[:0xD8])
    for i in range(18):
        if hdr[36 + i] and hdr[18 + i] <= a < hdr[18 + i] + hdr[36 + i]:
            return hdr[i] + a - hdr[18 + i]
    raise ValueError(hex(a))


def apply_character_dol(dol, lay, ch):
    """The slot re-pointed at the pack's base character and Mongo's hooks switched off (install_character's DOL
    changes; sites from thirteen.layout()['base'], each checked before it is changed)."""
    d = bytearray(dol)

    def word(a):
        return struct.unpack_from('>I', d, _dol_off(d, a))[0]

    def put(a, w):
        struct.pack_into('>I', d, _dol_off(d, a), w)
    bs = lay.get('base')
    t = ch['base_type']
    if bs and t != bs['type']:
        for sites, old, new in ((bs['list_loads'], 0x50 + 4 * bs['type'], 0x50 + 4 * t),
                                (bs['word_loads'], 4 * bs['type'], 4 * t),
                                (bs['immediates'], bs['type'], t)):
            for a in sites:
                w = word(a)
                if w & 0xFFFF != old:
                    raise SystemExit('Internal error: unexpected code at %08X (%08X)' % (a, w))
                put(a, (w & 0xFFFF0000) | new)
        tex = word(bs['texname_table'] + 4 * t)
        struct.pack_into('>I', d, _dol_off(d, lay['section'] + bs['texname_entry']), tex)
    for k in ch['hooks_off']:
        a, orig = lay['behaviour_hooks'][k]
        if word(a) >> 26 != 18:
            raise SystemExit('Internal error: no hook at %08X' % a)
        put(a, orig)
    if bs and not ch['walk_fill']:                         # keep the base's rider clip names
        a0, a1 = bs['anim_fill']
        put(a0, 0x48000000 | ((a1 - a0) & 0x03FFFFFC))
    return bytes(d)


def character_paths(cid):
    """A character's own files: game paths (as the character data names them) and Packfile.dat paths."""
    return dict(model='models|custom/%s.trm' % cid, model_file='gcn/models/custom/%s.trm' % cid,
                mount='models|custom/%s_mount.trm' % cid, mount_file='gcn/models/custom/%s_mount.trm' % cid,
                mount_select='models|custom/%s_mount_select.trm' % cid,          # the select screen's mount
                mount_select_file='gcn/models/custom/%s_mount_select.trm' % cid,  # (optional; else the race one)
                sound_descriptor='audio|%s.sounddescriptor' % cid,
                descriptor_file='common/audio/%s.sounddescriptor' % cid,
                bank='playerSFX%s.fsb' % cid, bank_file='gcn/audio/%%s/playersfx%s.fsb' % cid)


def own_bank_descriptor(text, bank):
    """The descriptor with its active 'bank' block listing the game's shared bank and the character's own one
    (the pack's descriptor lists the base character's bank: the samples were installed into it before B1)."""
    nl = '\r\n' if '\r\n' in text else '\n'
    i = text.index(nl + 'bank' + nl + '{')                 # the active block (not 'bankps2', not commented out)
    j = text.index(nl + '}', i) + len(nl)                   # the block's own closing brace, on its line
    names = [ln.strip() for ln in text[i:j].split(nl)[3:] if ln.strip()]
    assert names and names[0] == '{"playerSFXgen.fsb"}', names
    return (text[:i] + nl + 'bank' + nl + '{' + nl + '\t{"playerSFXgen.fsb"}' + nl + '\t{"%s"}' % bank + nl
            + text[j:])


def _class_fields():
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'class_fields.json')
    return json.load(open(p, encoding='utf-8'))['classes']


CLASSES = {'car': 'EntityStaticCar', 'animations': 'EntityStaticCarAnimations', 'character': 'EntityStaticCharacter',
           'camera': 'EntityStaticCarCameraSettings', 'physics': 'EntityStaticCarPhysics'}


def character_writes(m, lay, name_id, paths=None):
    """[(address, value)] for the boot hook from a character pack: its settings.fields (named), its animation
    slots (other than 'walk', which the boot code sets), and the install values (model, mount and sound paths of
    the slot's layout, name text id, icon number, default vehicle)."""
    cls = _class_fields()
    base = lay['section']
    obj = {k: base + v for k, v in lay['objects'].items()}
    named = {o: {n: (int(k, 16), t) for k, (t, n) in cls[c].items()} for o, c in CLASSES.items()}
    out = []
    for o, fields in m['settings']['fields'].items():
        for key, v in fields.items():
            n, comp = (key.split('.') + [None])[:2]
            off, t = named[o][n]
            if comp:
                off += 'xyzw'.index(comp) * 4
            if t == 'text':
                w = 0 if v is None else v
            elif t in ('fp32', 'TSEVec4', 'TSEVec3'):
                w = struct.unpack('>I', struct.pack('>f', v))[0]
            else:
                w = int(v)
            out.append((obj[o] + off, w))
    for n, clip in m['settings'].get('animation_slots', {}).items():
        if clip != 'walk':
            out.append((obj['character'] + named['character'][n][0], clip))
    p, ch, car = paths or lay['paths'], obj['character'], obj['car']
    out += [(ch + 0xA4, lay['default_vehicle']), (ch + 0xA8, p['model']), (ch + 0xAC, p['model']),
            (ch + 0xB0, p['sound_descriptor']), (ch + 0xB4, p['sound_descriptor']), (ch + 0x31C, name_id),
            (ch + 0x320, lay['icon_sequence'])]
    if p.get('mount'):                                     # else the base character's mount model stays
        out += [(car + 0x6C, p['mount']), (car + 0x70, p['mount'])]
    return out


def character_tables(m, lay, name_id, paths=None):
    """{section offset: bytes} to write into the DOL's section for this character."""
    import chartable
    blob, fields = chartable.tables(character_writes(m, lay, name_id, paths), lay['section'] + lay['strs'])
    room_s, room_f = lay['strs_end'] - lay['strs'], lay['fields_end'] - lay['fields']
    if len(blob) > room_s or len(fields) > room_f:
        raise SystemExit('Character %s has too many settings for its slot (%d / %d bytes of strings, %d / %d of '
                         'fields).' % (m['id'], len(blob), room_s, len(fields), room_f))
    b = m['settings'].get('behaviours') or {}
    lh = b.get('leg_hitbox', dict(racer_distance=0.0, object_distance=0.0))
    pc = b.get('podium_camera', dict(back=0.0, up=0.0))
    return {lay['strs']: blob + bytes(room_s - len(blob)), lay['fields']: fields + bytes(room_f - len(fields)),
            lay['scale']: struct.pack('>f', m['settings'].get('select_scale', 1.0)),
            lay['podcam']: struct.pack('>2f', pc['back'], pc['up']),
            lay['legs_radii']: struct.pack('>4f', lh['racer_distance'] ** 2, lh['object_distance'] ** 2, 0.0, 1.0)}


def write_section(dol, tables):
    """The DOL with these {section offset: bytes} written into its text section 2 (the mod's section)."""
    d = bytearray(dol)
    off, size = struct.unpack_from('>I', d, 4 * 2)[0], struct.unpack_from('>I', d, 4 * (36 + 2))[0]
    for o, data in tables.items():
        assert 0 <= o and o + len(data) <= size, hex(o)
        d[off + o:off + o + len(data)] = data
    return bytes(d)


# ---------------- tracks ----------------

def track_banks(folder, m, game):
    """A track pack's own world sound bank (files "bank": its samples from the player's stock banks, SnC Track Editor):
    [(gcn/audio/<lang>/<descriptor sound_bank>, bytes)] - stored raw (the sound system reads banks uncompressed)."""
    if 'bank' not in m.get('files', {}):
        return []
    name = m['descriptor']['sound_bank'].lower()
    return [('gcn/audio/%s/%s' % (lang, name), C.resolve(folder, m['files']['bank'], game, lang)) for lang in C.LANGS]


OWN_FILES = {'col_': ('common/levels', '.col'), 'trm_': ('gcn/levels', '.trm')}


def track_own_files(folder, m, game):
    """A track pack's own extra level files (SnC Track Editor movers): files "col_<n>" (a collision hull) go to
    common/levels/<level>/ (the entities load them as "levelscommon|<level>/<name>"), files "trm_<n>" (a model with
    our own clip, usually a trm_clip recipe) to gcn/levels/<level>/ ("levels|<level>/<name>"). The name (the entry's
    "name", else its file's) must start with the level name and end in .col / .trm, so a pack only adds files of
    its own. [(path, bytes)]"""
    lid = m['level_name'].lower()
    out = []
    for k, e in sorted(m.get('files', {}).items()):
        kind = next((p for p in OWN_FILES if k.startswith(p)), None)
        if kind is None:
            continue
        root, ext = OWN_FILES[kind]
        fn = os.path.basename(e.get('name') or e.get('path', '')).lower()
        if not (fn.startswith(lid + '_') and fn.endswith(ext)):
            raise SystemExit('Track %s: file %r must be named %s_<name>%s' % (m['id'], fn, lid, ext))
        out.append(('%s/%s/%s' % (root, lid, fn), C.resolve(folder, e, game)))
    return out


def descriptor(m, text_id):
    d = m['descriptor']
    return ('\t\tEntityStaticLevelDescriptor\r\n\t\t{\r\n'
            '\t\t\ttext\tm_szName\t\t\t\t\t\t= "%s"\r\n'
            '\t\t\tLocalisedText m_nDescription\t\t\t= %d\r\n'
            '\t\t\tLocalisedText m_nDescriptionSingleLine\t= %d\r\n'
            '\t\t\tLocalisedText m_nDescriptionDoubleLine\t= %d\r\n'
            '\t\t\ttext\tm_szLevelMusic\t\t\t\t\t= "%s"\r\n'
            '\t\t\ttext\tm_szLevelBankName\t\t\t\t= "%s"\r\n'
            '\t\t\ttext\tm_szStructureMapName\t\t\t= "%s"\r\n'
            '\t\t\t\r\n'
            '\t\t\tfp32\tm_fpAiCatchupMultiplier\t\t\t= %s\r\n'
            '\t\t\tfp32\tm_fpAiReverseCatchupMultiplier\t= %s\r\n'
            '\t\t}\r\n') % (m['level_name'], text_id, text_id, text_id, d['music'], d['sound_bank'], d['map'],
                            d['ai_catchup'], d['ai_reverse_catchup'])


def install_tracks(P, game, folders, log=print):
    """Add the track packs to the open pack P (base already applied), in menu order."""
    import giantgingy_assets as GA
    import mongoicon
    import trackmenu as TM
    from PIL import Image
    if len(folders) > MAX_TRACKS:
        raise SystemExit('At most %d extra tracks for now (menu picture slots); %d ticked.' % (MAX_TRACKS,
                                                                                               len(folders)))
    import rwtex
    st = P.get(STRUCTURE)
    has_page = any(n == mongoicon.PAGE for n, _, _ in rwtex.textures(st))
    d = bytearray(st)
    gst = game.get(STRUCTURE)
    desc = P.get(DESC_LIST).decode('latin1')
    texts = {lang: P.get(TEXT % lang) for lang in C.LANGS}
    seaps = {key: game.get(s[0]) for key, s in TM.SETS.items()}
    prev = FIRST_AFTER
    names = set()
    for k, folder in enumerate(folders):
        m = C.load(folder)
        if m['kind'] != 'track':
            raise SystemExit('%s is not a track pack' % folder)
        if m['level_name'].lower() in names or game.has(level_paths(m['level_name'].lower())['ent']):
            raise SystemExit('Track %s: its level name %s is already used' % (m['id'], m['level_name']))
        names.add(m['level_name'].lower())
        log('track %d: %s (%s)' % (k + 1, m['title']['english'], m['id']))
        for key, path in level_paths(m['level_name'].lower()).items():
            data = C.resolve(folder, m['files'][key], game)
            if key == 'tex' and has_page:                     # the racer icon pages every level needs
                data = mongoicon.with_page(data, st)
            P.add_file(path, data)
        for path, data in track_banks(folder, m, game):
            P.add_file(path, data, compress=False)
        for path, data in track_own_files(folder, m, game):
            P.add_file(path, data)
        tid = None
        for lang in C.LANGS:
            texts[lang], i = GA.add_string(texts[lang], m['title'][lang])
            assert tid is None or i == tid, (lang, i, tid)
            tid = i
        i = desc.index('"%s"' % prev)
        j = desc.index('\n', desc.index('\t\t}', i)) + 1
        desc = desc[:j] + descriptor(m, tid) + desc[j:]
        prev = m['level_name']
        for key, (seap, tex, page, pw, size, xy, stock, sxy, box, pxy) in TM.SETS.items():
            frame = TM._page(gst, stock).crop((sxy[0], sxy[1], sxy[0] + size[0], sxy[1] + size[1]))
            frame.paste(Image.open(os.path.join(folder, m['pictures']['menu_' + key])).convert('RGBA'), box[:2])
            d = TM.paint(d, tex, frame, *TM.SLOTS[key][k])
            seaps[key], _, _ = TM.seap_add(seaps[key], page, pw, size, TM.SLOTS[key][k], pxy)
    for path, data in [(DESC_LIST, desc.encode('latin1')), (STRUCTURE, bytes(d))] + \
            [(TEXT % lang, texts[lang]) for lang in C.LANGS] + [(s[0], seaps[key]) for key, s in TM.SETS.items()]:
        if P.get(path) != data:
            P.put(path, data)
            P.sync_copies(path)


# ---------------- the disc ----------------

def build(iso, base_path, track_folders=(), out=None, log=print, character_folders=()):
    man, blobs = read_base(base_path)
    B = lambda r: blobs[r[0]:r[0] + r[1]]
    log('checking the disc...')
    if os.path.getsize(iso) != man['disc_size']:
        raise SystemExit('This is not the expected disc image (size %d, expected %d: the PAL GameCube disc '
                         'G4IP52, a full 1.36 GiB .iso).' % (os.path.getsize(iso), man['disc_size']))
    game = C.Game(iso)
    disc = game.disc
    pidx, poff, psize = disc.file('Packfile.dat')
    if psize != man['orig']['pack_size'] or modpatch._sha1_region(disc.f, poff, psize) != man['orig']['pack_sha1']:
        raise SystemExit('Packfile.dat on this disc is not the original one (modified or a different revision).')
    orig_dol = disc.read(disc.dol_off, disc.dol_len)
    if C.sha1(orig_dol) != man['orig']['dol_sha1']:
        raise SystemExit('The game code (main.dol) on this disc is not the original one.')
    if len(character_folders) > man.get('max_characters', 0):
        raise SystemExit('At most %d extra character(s) in this version; %d ticked.'
                         % (man.get('max_characters', 0), len(character_folders)))
    for f in list(character_folders) + list(track_folders):  # every pack checked before anything is written
        probs = C.check(f, game, quiet=True)
        if probs:
            raise SystemExit('Pack %s has problems:\n  %s' % (f, '\n  '.join(probs)))
    out = out or os.path.splitext(iso)[0] + ' (SnC mod).iso'
    tmp = out + '.pack.tmp'
    log('preparing Packfile.dat...')
    with open(tmp, 'wb') as t:
        disc.f.seek(poff)
        left = psize
        while left > 0:
            chunk = disc.f.read(min(1 << 22, left))
            t.write(chunk)
            left -= len(chunk)
    try:
        P = pak.Pak(tmp)
        log('base mod: %d files' % len(man['files']))
        for r in man['files']:
            data = B(r['blob']) if r['recipe'] == 'raw' else modpatch.undelta(game.get(r['path']), B(r['blob']))
            if C.sha1(data) != r['sha1']:
                raise SystemExit('Internal error: rebuilt %s does not match.' % r['path'])
            P.put(r['path'], data, compress=r['cmp'])
            P.sync_copies(r['path'])
        tables, char_dol = {}, []
        for f in character_folders:                          # first: its name must get the slot's text id
            t, ch = install_character(P, game, f, man['character_slot'], log)
            tables.update(t)
            char_dol.append(ch)
        install_tracks(P, game, list(track_folders), log)
        slim_loading_pictures(P, log)
        P.f.close()
        dm = man['dols']['character' if character_folders else 'no_character']
        dol = modpatch.undelta(orig_dol, B(dm['delta']))
        if C.sha1(dol) != dm['sha1']:
            raise SystemExit('Internal error: rebuilt game code does not match.')
        if tables:                                           # the character's own tables in the section
            dol = write_section(dol, tables)
        for ch in char_dol:                                  # its base character, Mongo's hooks off if unused
            dol = apply_character_dol(dol, man['character_slot']['layout'], ch)
        write_disc(iso, disc, dol, tmp, out, log)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)
    log('done: %s' % out)
    return out


def write_disc(iso, disc, dol, pack_path, out, log=print):
    pidx, poff, psize = disc.file('Packfile.dat')
    size = os.path.getsize(pack_path)
    first = min(off for _, p, isdir, off, sz in disc.entries if not isdir and p != 'Packfile.dat')
    dol_at = modpatch._al(disc.fst_off + disc.fst_size, modpatch.ALIGN)
    pack_at = modpatch._al(dol_at + len(dol), modpatch.ALIGN)
    if pack_at + size > first:
        raise SystemExit('The modded Packfile.dat (%d MB) does not fit on the disc.' % (size >> 20))
    log('writing %s...' % out)
    shutil.copyfile(iso, out)
    with open(out, 'r+b') as f, open(pack_path, 'rb') as src:
        f.seek(dol_at)
        f.write(dol)
        f.seek(pack_at)
        shutil.copyfileobj(src, f, 1 << 22)
        f.seek(0x420)
        f.write(struct.pack('>I', dol_at))
        f.seek(disc.fst_off + 12 * pidx + 4)
        f.write(struct.pack('>II', pack_at, size))
        f.seek(poff)                                          # the old Packfile.dat area: zero
        z = bytes(1 << 22)
        left = psize
        while left > 0:
            n = min(len(z), left)
            f.write(z[:n])
            left -= n
    d = gcdisc.Disc(out)                                      # read back: DOL and FST
    if d.read(d.dol_off, d.dol_len) != dol[:d.dol_len] or d.file('Packfile.dat')[1:] != (pack_at, size):
        raise SystemExit('Verification failed: the written disc does not read back')
    log('verified: game code and Packfile.dat in place')


def compare(iso, mod_dir):
    d = gcdisc.Disc(iso)
    _, poff, _ = d.file('Packfile.dat')
    Pm = modpatch.RPak(d.f, poff)
    M = modpatch.RPak(open(os.path.join(mod_dir, 'files', 'Packfile.dat'), 'rb'))
    only_iso = sorted(set(Pm.files) - set(M.files))
    only_mod = sorted(set(M.files) - set(Pm.files))
    diff = [p for p in M.files if p in Pm.files and Pm.get(p) != M.get(p)]
    dol = d.read(d.dol_off, d.dol_len)
    mdol = open(os.path.join(mod_dir, 'sys', 'main.dol'), 'rb').read()
    print('%d files; only on the disc %s; only in the mod %s' % (len(Pm.files), only_iso, only_mod))
    print('different content: %s' % diff)
    print('DOL %s' % ('identical' if dol == mdol[:len(dol)] else 'differs'))
    return only_iso, only_mod, diff


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == 'make-base':
        make_base(a[1])
    elif a[0] == 'build':
        out = None
        if '--out' in a:
            i = a.index('--out')
            out = a[i + 1]
            del a[i:i + 2]
        packs = a[3:]
        kinds = {p: C.load(p)['kind'] for p in packs}
        build(a[1], a[2], [p for p in packs if kinds[p] == 'track'], out,
              character_folders=[p for p in packs if kinds[p] == 'character'])
    elif a[0] == 'compare':
        compare(a[1], a[2])
    else:
        print(__doc__)
