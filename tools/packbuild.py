"""Content packs for the PC port (PC_PORT_PLAN.md 6.2 / 6.3): enabled pack folders -> a Packfile.dat overlay and a
registry manifest the runtime loads at start. The player's disc is only read, never written.

  python tools/packbuild.py [--iso <disc.iso>] [--out <dir>] [<pack folder> ...]
      (no folders: only the port's own menus, tools/portui.py - always in the overlay)
      (default out: build_packs/ next to this tool's parent; the runtime reads it with SNC_PACKS=<dir>)

Output:
  packfile_table.bin  the whole Packfile.dat table area with the packs' files added / replaced (chains sorted, as
                      the game's lookup 0x80005294 needs)
  packfile_ext.bin    the new and moved files' data; inside Packfile.dat it starts at offset EXT, chosen so that
                      Packfile.dat start + EXT lies past the end of the disc image (the port's disc layer serves those
                      reads from this file, and Packfile.dat's FST length is raised to cover them)
  vfs.txt             'packfile <disc offset> <old length> <new length> <table length> <ext offset in the file>'
  registry.txt        per character pack: 'char <id> <base type> <icon sequence> <select scale>', then 'w <object> <offset>
                      <u32|f32|str> <value>' field writes for its copies of the base character's objects
                      (character, car, animations, camera, physics)

Characters reuse the GameCube installer's pieces (shrek_collision_tools/devtools: contentpack, installer, rwtex,
giantgingy_assets, mongoicon): own model / mount / sound descriptor / bank files, texture added to the base
character's dictionary and structure.tex, name added to every language text, HUD icons (sequence 13, one character
for now). Behaviours (settings.behaviours: leg_hitbox, melee_immune, running_landing_sync, podium_camera) become
'beh' lines for port/runtime/behaviours.c.
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..'))
DEVTOOLS = os.path.join(SNC, '..', 'shrek_collision_tools', 'devtools')
if os.path.isdir(os.path.join(SNC, 'devtools')):     # (the public source tree keeps them here)
    DEVTOOLS = os.path.join(SNC, 'devtools')
sys.path.insert(0, DEVTOOLS)
sys.path.insert(0, HERE)
import contentpack as C          # noqa: E402
import installer                 # noqa: E402
import pak                       # noqa: E402
import class_fields              # noqa: E402

GAME_DIR = os.path.join(SNC, 'game')


class GameFolder:
    """The port's imported game (tools/import_game.py) in place of the disc image: the same get() / has() as
    contentpack.Game, plus Packfile.dat's disc offset and size and the disc size (game.txt)."""

    def __init__(self, folder=GAME_DIR):
        import modpatch
        self.folder = folder
        self.files = {}
        for ln in open(os.path.join(folder, 'game.txt')):
            p = ln.split()
            if p and p[0] == 'disc':
                if p[1] != 'G4IP52':
                    raise SystemExit('Not the PAL game (G4IP52): %s' % p[1])
                self.disc_size = int(p[2], 16)
            elif p and p[0] == 'file':
                self.files[' '.join(p[4:])] = (int(p[1], 16), int(p[2], 16))
        self.pak_off, self.pak_size = self.files['Packfile.dat']
        self.f = open(os.path.join(folder, 'files', 'Packfile.dat'), 'rb')
        self.pak = modpatch.RPak(self.f, 0)
        self._cache = {}

    def get(self, path):
        if path not in self._cache:
            if path not in self.pak.files:
                raise KeyError('%s is not a file of the original game' % path)
            self._cache[path] = self.pak.get(path)
        return self._cache[path]

    def has(self, path):
        return path in self.pak.files


OBJECTS = {'character': 'EntityStaticCharacter', 'car': 'EntityStaticCar', 'animations': 'EntityStaticCarAnimations',
           'camera': 'EntityStaticCarCameraSettings', 'physics': 'EntityStaticCarPhysics'}


class VFile:
    """Packfile.dat as a file object: reads the disc (read-only); writes at 0 replace the table area; writes at or
    past EXT go to the extension; the end of the file is EXT + the extension's length."""

    def __init__(self, disc_file, start, length, ext):
        self.d, self.start, self.length, self.ext = disc_file, start, length, ext
        self.table = b''
        self.extbuf = bytearray()
        self.pos = 0

    def seek(self, off, whence=0):
        self.pos = off if whence == 0 else self.pos + off if whence == 1 else self.ext + len(self.extbuf) + off

    def tell(self):
        return self.pos

    def read(self, n):
        out = bytearray()
        while n > 0:
            p = self.pos
            if p < len(self.table):
                k = min(n, len(self.table) - p)
                out += self.table[p:p + k]
            elif p >= self.ext:
                k = n
                chunk = self.extbuf[p - self.ext:p - self.ext + k]
                out += chunk
                k = len(chunk)
                if not k:
                    break
            else:
                k = min(n, self.length - p) if p < self.length else 0
                if k <= 0:
                    break
                self.d.seek(self.start + p)
                out += self.d.read(k)
            self.pos += k
            n -= k
        return bytes(out)

    def write(self, data):
        p = self.pos
        if p == 0:
            self.table = bytes(data)
        elif p >= self.ext:
            o = p - self.ext
            if o > len(self.extbuf):
                self.extbuf += bytes(o - len(self.extbuf))
            self.extbuf[o:o + len(data)] = data
        else:
            raise ValueError('write inside the original Packfile.dat at %X' % p)
        self.pos += len(data)

    def flush(self):
        pass

    def close(self):
        pass


class VPak(pak.Pak):
    """pak.Pak over a VFile (same parsing as pak.Pak.__init__)."""

    def __init__(self, f):
        self.path = None
        self.f = f
        f.seek(0)
        head = f.read(12)
        tsize = struct.unpack_from('<I', head, 4)[0]
        f.seek(0)
        self.table = bytearray(f.read(max(0xF000, (tsize + 0x7FF) & ~0x7FF)))
        if self.table[:4] != b'PAK\0':
            raise ValueError('not a PAK file')
        self.files = {}
        u = lambda o: struct.unpack_from('<I', self.table, o)[0]
        d = u(8)
        seen = set()
        while d and d not in seen:
            seen.add(d)
            nxt, first = u(d), u(d + 4)
            dname = self.table[d + 8:self.table.index(b'\0', d + 8)].decode('latin1')
            e = first
            while e and e not in seen:
                seen.add(e)
                enxt, size, flag, slot = struct.unpack_from('<4I', self.table, e)
                name = self.table[e + 16:self.table.index(b'\0', e + 16)].decode('latin1')
                self.files[dname + '/' + name] = (e, size, flag, slot)
                e = enxt
            d = nxt


def field_offsets(dol=None):
    ram = class_fields.ram_from_dol(dol) if dol else class_fields.ram_from_dol()
    cls = class_fields.classes(ram)
    out = {}
    for obj, name in OBJECTS.items():
        out[obj] = {n: (off, t) for off, t, n in class_fields.fields(ram, cls[name])}
    return out


def character_writes(m, paths, name_id, icon_sequence, offsets):
    """[(object, offset, kind, value)]: the pack's settings fields and animation slots, then the install values."""
    out = []
    for obj, fields in m['settings'].get('fields', {}).items():
        for key, v in fields.items():
            n, comp = (key.split('.') + [None])[:2]
            if n not in offsets[obj]:
                raise SystemExit('%s: no field %s in %s' % (m['id'], n, OBJECTS[obj]))
            off, t = offsets[obj][n]
            if comp:
                off += 'xyzw'.index(comp) * 4
            if t == 'text':
                out.append((obj, off, 'str', v) if v is not None else (obj, off, 'u32', 0))
            elif t in ('fp32', 'TSEVec4', 'TSEVec3'):
                out.append((obj, off, 'f32', float(v)))
            else:
                out.append((obj, off, 'u32', int(v)))
    for n, clip in m['settings'].get('animation_slots', {}).items():
        out.append(('character', offsets['character'][n][0], 'str', clip))
    out += [('character', 0xA8, 'str', paths['model']), ('character', 0xAC, 'str', paths['model']),
            ('character', 0xB0, 'str', paths['sound_descriptor']),
            ('character', 0xB4, 'str', paths['sound_descriptor']),
            ('character', 0x31C, 'u32', name_id), ('character', 0x320, 'u32', icon_sequence)]
    if paths.get('mount'):
        out += [('car', 0x6C, 'str', paths['mount']),
                ('car', 0x70, 'str', paths.get('mount_select') or paths['mount'])]
    return out


def install_character(P, game, folder, offsets, k, log=print):
    """installer.install_character without the GameCube base patch's slot, for pack character k (0, 1, ...):
    returns (registry.txt lines, its three HUD icons). The icons of all characters go in afterwards (install_icons)."""
    import giantgingy_assets as GA
    import hudicons
    import rwtex
    from PIL import Image
    seq = hudicons.FIRST_SEQUENCE + k
    m = C.load(folder)
    if m['kind'] != 'character':
        raise SystemExit('%s is not a character pack' % folder)
    base_type = C.STOCK_CHARACTERS.index(m['base_character'])
    cid = m['id']
    paths = installer.character_paths(cid)
    log('character: %s (%s), on %s' % (m['name']['english'], cid, m['base_character']))
    if m['settings'].get('behaviours'):
        log('  behaviours: %s' % ', '.join(m['settings']['behaviours']))

    def put(path, data, compress=True):
        P.put(path, data, compress=compress)
        P.sync_copies(path)

    def add(path, data, compress=True):
        if path in P.files:
            raise SystemExit('Character %s: %s already exists (two packs with the same id?)' % (cid, path))
        P.add_file(path, data, compress=compress)
    add(paths['model_file'], C.resolve(folder, m['model'], game))
    if m.get('mount'):
        add(paths['mount_file'], C.resolve(folder, m['mount'], game))
        if m.get('mount_select'):              # the select screen's own mount model (car +0x70), as the game's
            add(paths['mount_select_file'], C.resolve(folder, m['mount_select'], game))   # Structure* models
        else:
            paths = dict(paths, mount_select=None)
    else:
        paths = dict(paths, mount=None, mount_select=None)
    desc = C.resolve(folder, m['sound_descriptor'], game).decode('latin1')
    banks = m.get('sounds', {}).get('banks', {})
    if banks:
        desc = installer.own_bank_descriptor(desc, paths['bank'])
    add(paths['descriptor_file'], desc.encode('latin1'))
    for lang in (C.LANGS if banks else ()):
        add(paths['bank_file'] % lang, C.resolve(folder, banks[cid], game, lang), compress=False)
    tex = C.resolve(folder, m['texture'], game)
    sel = C.resolve(folder, m['texture_select'], game) if m.get('texture_select') else tex
    for path, d in ((installer.character_tex_path(base_type), tex), (installer.STRUCTURE, sel)):
        for name in m['texture']['names']:
            put(path, rwtex.add(P.get(path), d, name))
    ids = set()
    for lang in C.LANGS:
        dat, nid = GA.add_string(P.get(installer.TEXT % lang), m['name'][lang])
        ids.add(nid)
        put(installer.TEXT % lang, dat)
    if len(ids) != 1:
        raise SystemExit('The language texts gave the name different ids: %s' % sorted(ids))
    name_id = ids.pop()
    icons = [Image.open(os.path.join(folder, m['pictures']['icon_%d' % j])).convert('RGBA') for j in range(3)]
    log('  model, %s, sounds (%s), texture, name (text %d), icon sequence %d' % (
        'mount' if m.get('mount') else "the base's mount", 'own bank' if banks else "the base's banks", name_id,
        seq))
    lines = ['char %s %d %d %r' % (cid, base_type, seq, float(m['settings'].get('select_scale', 1.0)))]
    beh = m['settings'].get('behaviours') or {}      # named behaviours (port/runtime/behaviours.c)
    if 'leg_hitbox' in beh:
        lh = beh['leg_hitbox']
        lines.append('beh leg_hitbox %r %r %d' % (float(lh['racer_distance']), float(lh['object_distance']),
                                                  int(lh['cooldown_updates'])))
    if beh.get('melee_immune'):
        lines.append('beh melee_immune')
    if 'running_landing_sync' in beh:
        rl = beh['running_landing_sync']
        lines.append('beh running_landing_sync %r %r' % (float(rl['seconds']), float(rl['rate'])))
    if 'board_floor' in beh:                          # (the custom character's hoverboard: the board's own ground collision)
        lines.append('beh board_floor %r' % float(beh['board_floor']['height']))
    if 'podium_camera' in beh:
        pc = beh['podium_camera']
        lines.append('beh podium_camera %r %r' % (float(pc['back']), float(pc['up'])))
    for obj, off, kind, v in character_writes(m, paths, name_id, seq, offsets):
        lines.append('w %s 0x%X %s %s' % (obj, off, kind, repr(v) if kind == 'f32' else v))
    return lines, icons


def install_icons(P, game, icon_sets, log=print):
    """Every pack character's HUD icons: a page each in structure.tex and in every level's own texture file, and
    their frames / pictures in seap|PlayerIcons.bin (tools/hudicons.py)."""
    import hudicons
    import mongoicon
    st, seap, pages = hudicons.hud(P.get(installer.STRUCTURE), game.get(mongoicon.SEAP), icon_sets)
    for path, data in ((installer.STRUCTURE, st), (mongoicon.SEAP, seap)):
        P.put(path, data)
        P.sync_copies(path)
    n = 0
    for f in mongoicon.icon_dicts(P):
        if f != installer.STRUCTURE:
            P.put(f, hudicons.with_pages(P.get(f), st, pages))
            P.sync_copies(f)
            n += 1
    log('HUD icons: %d character(s), pages %s (+ %d level texture files)' % (len(icon_sets), ', '.join(pages), n))
    return st, pages


def install_tracks(P, game, folders, st=None, pages=(), log=print):
    """installer.install_tracks for the port: level files (a new level's texture file also gets every pack
    character's HUD page), its descriptor inserted after the last stock race (before the battle arenas, so it is
    race level 24, 25, ...), its name in every language, its menu pictures (trackmenu slots: at most 3)."""
    import giantgingy_assets as GA
    import hudicons
    import trackmenu as TM
    from PIL import Image
    if len(folders) > installer.MAX_TRACKS:
        raise SystemExit('At most %d track packs (menu picture slots).' % installer.MAX_TRACKS)
    d = bytearray(P.get(installer.STRUCTURE))
    gst = game.get(installer.STRUCTURE)
    desc = P.get(installer.DESC_LIST).decode('latin1')
    texts = {lang: P.get(installer.TEXT % lang) for lang in C.LANGS}
    seaps = {key: game.get(s[0]) for key, s in TM.SETS.items()}
    prev = installer.FIRST_AFTER
    names = set()
    for k, folder in enumerate(folders):
        m = C.load(folder)
        if m['level_name'].lower() in names or game.has(installer.level_paths(m['level_name'].lower())['ent']):
            raise SystemExit('Track %s: its level name %s is already used' % (m['id'], m['level_name']))
        names.add(m['level_name'].lower())
        log('track %d: %s (%s), race level %d' % (k + 1, m['title']['english'], m['id'], 24 + k))
        for key, path in installer.level_paths(m['level_name'].lower()).items():
            data = C.resolve(folder, m['files'][key], game)
            if key == 'tex' and pages:
                data = hudicons.with_pages(data, st, pages)
            P.add_file(path, data)
        for path, data in installer.track_banks(folder, m, game):   # its own world sound bank, if any (raw)
            P.add_file(path, data, compress=False)
        for path, data in installer.track_own_files(folder, m, game):    # its movers' own hulls and clips, if any
            P.add_file(path, data)
        tid = None
        for lang in C.LANGS:
            texts[lang], i = GA.add_string(texts[lang], m['title'][lang])
            assert tid is None or i == tid, (lang, i, tid)
            tid = i
        i = desc.index('"%s"' % prev)
        j = desc.index('\n', desc.index('\t\t}', i)) + 1
        desc = desc[:j] + installer.descriptor(m, tid) + desc[j:]
        prev = m['level_name']
        for key, (seap, tex, page, pw, size, xy, stock, sxy, box, pxy) in TM.SETS.items():
            frame = TM._page(gst, stock).crop((sxy[0], sxy[1], sxy[0] + size[0], sxy[1] + size[1]))
            frame.paste(Image.open(os.path.join(folder, m['pictures']['menu_' + key])).convert('RGBA'), box[:2])
            d = TM.paint(d, tex, frame, *TM.SLOTS[key][k])
            seaps[key], _, _ = TM.seap_add(seaps[key], page, pw, size, TM.SLOTS[key][k], pxy)
    for path, data in [(installer.DESC_LIST, desc.encode('latin1')), (installer.STRUCTURE, bytes(d))] + \
            [(installer.TEXT % lang, texts[lang]) for lang in C.LANGS] + \
            [(s[0], seaps[key]) for key, s in TM.SETS.items()]:
        if P.get(path) != data:
            P.put(path, data)
            P.sync_copies(path)
    return ['tracks %d' % len(folders)]


TEMPLATE = 'common/globals/template.txt'
MAX_CUPS = 8                                         # (port/runtime/cups.c CUPS_MAX)


def install_cups(P, folders, tracks, log=print):
    """Cup packs (cup.json: a name in every language, "tracks": 3 track pack ids) as cups 8, 9, ... after the game's 8
    (level editor plan RE-E16): an EntityStaticCupDescriptor with its name at the end of template.txt's cup list, and
    a registry line 'cup <level> <level> <level>' - its tracks' race levels (pack tracks are 24 + their place among
    the track packs); port/runtime/cups.c plays those. A cup whose tracks are not all installed is left out."""
    import giantgingy_assets as GA
    if len(folders) > MAX_CUPS:
        raise SystemExit('At most %d cup packs.' % MAX_CUPS)
    level = {}
    for k, t in enumerate(tracks):
        level.setdefault(C.load(t)['id'], 24 + k)
    tpl = P.get(TEMPLATE).decode('latin1')
    i = tpl.index('TEMPLATE EntityStaticCupDescriptorList')
    j = tpl.index('\n', tpl.index('\t\t}', tpl.index('"NAME_MMOUNTAINS"', i))) + 1    # (after the 8th cup)
    nl = '\r\n' if tpl[j - 2:j] == '\r\n' else '\n'
    texts = {lang: P.get(installer.TEXT % lang) for lang in C.LANGS}
    reg, add = [], ''
    for f in folders:
        m = C.load(f)
        ids = list(m.get('tracks') or [])
        missing = [t for t in ids if t not in level]
        if len(ids) != 3 or missing:
            log('cup %s left out: %s' % (m['id'], 'its tracks %s are not installed' % ', '.join(missing) if missing
                                         else 'it needs 3 tracks'))
            continue
        tid = None
        for lang in C.LANGS:
            texts[lang], n = GA.add_string(texts[lang], m['title'][lang])
            assert tid is None or n == tid, (lang, n, tid)
            tid = n
        add += ('\t\tEntityStaticCupDescriptor' + nl + '\t\t{' + nl + '\t\t\tLocalisedText m_nName = %d' % tid + nl +
                '\t\t}' + nl)
        lv = [level[t] for t in ids]
        reg.append('cup %d %d %d' % tuple(lv))
        log('cup %d: %s (%s), race levels %s' % (8 + len(reg) - 1, m['title']['english'], m['id'], lv))
    if add:
        for path, data in [(TEMPLATE, (tpl[:j] + add + tpl[j:]).encode('latin1'))] + \
                [(installer.TEXT % lang, texts[lang]) for lang in C.LANGS]:
            if P.get(path) != data:
                P.put(path, data)
                P.sync_copies(path)
    return reg


def main(a):
    iso, gamedir, out, folders, online = None, GAME_DIR, os.path.join(SNC, 'build_packs'), [], True
    i = 0
    while i < len(a):
        if a[i] == '--iso':
            iso = a[i + 1]; i += 2
        elif a[i] == '--game':
            gamedir = a[i + 1]; i += 2
        elif a[i] == '--out':
            out = a[i + 1]; i += 2
        elif a[i] == '--no-online':                  # the player build: the game's own Multiplayer menu
            online = False; i += 1
        else:
            folders.append(a[i]); i += 1
    import diskmemo
    diskmemo.DIR = os.path.join(out, 'memo')         # (the menu pages' decoded pictures: the same from run to run)
    if os.environ.get('SNC_PACKFAST') == '1':        # (the level editor's Test: light compression - 0.9 s of level 9
        import pak as _pak                           #  on a 17 MB test track; the game reads any level)
        _pak.LEVEL = 1
    # no pack folders: the overlay still carries the port's own menus (tools/portui.py)
    chars = [f for f in folders if C.load(f)['kind'] == 'character']
    tracks = [f for f in folders if C.load(f)['kind'] == 'track']
    cups = [f for f in folders if C.load(f)['kind'] == 'cup']
    if len(chars) > 4:
        raise SystemExit('At most 4 character packs (the select screen holds 16 characters).')
    if iso:                                          # development: straight from a disc image
        game = C.Game(iso)
        _, poff, psize = game.disc.file('Packfile.dat')
        disc_end, pak_file, pak_base = os.path.getsize(iso), game.disc.f, poff
        dol = None
    else:                                            # the port's imported game (tools/import_game.py)
        if not os.path.exists(os.path.join(gamedir, 'game.txt')):
            raise SystemExit('No imported game at %s (run tools/import_game.py <disc.iso> once).' % gamedir)
        game = GameFolder(gamedir)
        poff, psize, disc_end, pak_file, pak_base = game.pak_off, game.pak_size, game.disc_size, game.f, 0
        dol = os.path.join(gamedir, 'sys', 'main.dol')
    for f in folders:
        probs = C.check(f, game, quiet=True)
        if probs:
            raise SystemExit('Pack %s has problems:\n  %s' % (f, '\n  '.join(probs)))
    ext = ((disc_end - poff + 0x100000) + 0xFFFFF) & ~0xFFFFF        # past the disc end, 1 MB aligned
    vf = VFile(pak_file, pak_base, psize, ext)
    P = VPak(vf)
    offsets = field_offsets(dol) if chars else {}    # (only characters need them: 1.7 s of reading main.dol)
    reg = ['# registry manifest from tools/packbuild.py (port/runtime/registry.c)']
    import portui
    portui.install(P, online=online)                 # Options > Video (the port's settings)
    import usavoices
    usavoices.install(P, None if iso else gamedir)   # USA voice lines the EU disc dropped (if imported once)
    import musicfix
    musicfix.install(P)                              # Dragon's Castle / Lair music on the Music volume (channels)
    icon_sets = []
    for k, f in enumerate(chars):
        lines, icons = install_character(P, game, f, offsets, k)
        reg += lines
        icon_sets.append(icons)
    st, pages = install_icons(P, game, icon_sets) if icon_sets else (None, [])
    if tracks:                                       # after the characters: new levels get their HUD pages
        reg += install_tracks(P, game, tracks, st, pages)
    if cups:                                         # after the tracks: their race levels
        reg += install_cups(P, cups, tracks)
    os.makedirs(out, exist_ok=True)
    import uiart
    uiart.write(game, out)                           # the port-drawn menu pages' art (horn, flags, fonts)
    table = vf.table or bytes(P.table)
    open(os.path.join(out, 'packfile_table.bin'), 'wb').write(table)
    open(os.path.join(out, 'packfile_ext.bin'), 'wb').write(bytes(vf.extbuf))
    new_len = ext + len(vf.extbuf)
    open(os.path.join(out, 'vfs.txt'), 'w', newline='\n').write(
        '# disc offset of Packfile.dat, its length, the new length, table length, extension offset in the file\n'
        'packfile %X %X %X %X %X\n' % (poff, psize, new_len, len(table), ext))
    open(os.path.join(out, 'registry.txt'), 'w', newline='\n').write('\n'.join(reg) + '\n')
    print('%s: table %d bytes, extension %.1f MB at Packfile.dat +%X (disc %X), %d registry lines'
          % (out, len(table), len(vf.extbuf) / 1e6, ext, poff + ext, len(reg) - 1))


if __name__ == '__main__':
    main(sys.argv[1:])
