"""Content packs (docs/CONTENT_PACKS_PLAN.md): read, rebuild and check track / character pack folders.

A pack is a folder with a manifest (track.json, character.json or cup.json) and its files. Every file the game will get is
described by an entry, so a pack carries no original game data:
  {"path": "<file in the pack>", "sha1": ...}                         raw bytes the author made
  {"delta": "<file in the pack>", "base": "<game path>", "sha1": ...}  copy/insert delta (modpatch.delta) against an
                                                                       original file of the player's disc
  {"derive": "<recipe>", ..., "sha1": ...}                             a known transform of original files (RECIPES;
                                                                       tex_add / ent_add take a "base" entry of the
                                                                       pack's own and add original pieces to it)
"sha1" is of the rebuilt (uncompressed) content; resolve() checks it.

  python devtools/contentpack.py check <pack folder> [<original.iso>]
"""
import hashlib
import json
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gcdisc                  # noqa: E402
import modpatch                # noqa: E402

FORMAT = 1
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = os.path.join(ROOT, 'content')
ORIG_ISO = os.path.join(os.path.dirname(ROOT), "DreamWorks Shrek - Smash n' Crash Racing.iso")
LANGS = ('english', 'french', 'german')
STOCK_CHARACTERS = ('Shrek', 'Donkey', 'Fiona', 'GingerbreadMan', 'PussInBoots', 'PrinceCharming', 'HumptyDumpty',
                    'RedRidingHood', 'Pinocchio', 'ThreeLittlePigs', 'Goldilocks', 'Thelonious')


def sha1(b):
    return hashlib.sha1(b).hexdigest()


class Game:
    """The player's original disc: get(path) = a Packfile.dat file's content (decompressed), stored(path) = as
    stored. Checks the game id."""

    def __init__(self, iso=ORIG_ISO):
        self.disc = gcdisc.Disc(iso)
        if self.disc.gameid != 'G4IP52':
            raise SystemExit('Not the PAL disc (G4IP52): %s' % self.disc.gameid)
        _, poff, _ = self.disc.file('Packfile.dat')
        self.pak = modpatch.RPak(self.disc.f, poff)
        self._cache = {}

    def get(self, path):
        if path not in self._cache:
            if path not in self.pak.files:
                raise KeyError('%s is not a file of the original game' % path)
            self._cache[path] = self.pak.get(path)
        return self._cache[path]

    def has(self, path):
        return path in self.pak.files


# ---------------- recipes: transforms of original files, run by the patcher ----------------

def _r_texture_dict(game, e, lang=None):
    """A texture dictionary holding the named textures copied from an original dictionary."""
    import rwtex
    src = game.get(e['from'])
    ch = rwtex.chunks_of(src)
    return rwtex.build_dict([ch[n] for n in e['names']])


def _r_hidden_mount(game, e, lang=None):
    """A stock mount model drawn with zero-area triangles (invisible but still posed, keeps its clips), with clips
    slowed to given lengths (the spin-out lasts as long as the mount's 'spin')."""
    import giantgingy_assets as G
    m, _ = G.hidden(game.get(e['from']))
    for name, seconds in e.get('stretch', {}).items():
        m, _ = G.stretch_clip(m, name, seconds)
    return m


def _r_fsb_compose(game, e, lang):
    """An FSB3 bank (stored raw) from samples of original banks: {"bank", "names": [...]} copies those samples;
    {"bank", "prefix", "rename_prefix", "rate"} copies every sample starting with prefix, renamed, with the header
    sample rate changed (a lower rate = a deeper voice). '{lang}' in bank paths = the language."""
    import giantgingy_assets as G
    out = []
    for s in e['samples']:
        bank = G.fsb_samples(game.get(s['bank'].format(lang=lang)))
        if 'names' in s:
            got, seen = [], set()                  # (each name's first sample: banks repeat some names)
            for x in bank:
                if x[0] in s['names'] and x[0] not in seen:
                    seen.add(x[0])
                    got.append(x)
            assert [x[0] for x in got] == list(s['names']), (s['bank'], s['names'])
            out += got
        else:
            for n, h, d in bank:
                if n.startswith(s['prefix']):
                    nn = s['rename_prefix'] + n[len(s['prefix']):]
                    out.append((nn, G.renamed(h, nn, s['rate']), d))
    return G.fsb_build(out, game.get(e['template'].format(lang=lang)))


def _r_tex_add(game, e, lang=None):
    """A level texture dictionary (its own entry: "base", e.g. a delta against Suburbs') with named textures copied
    in from other original dictionaries: "add": [{"from": <game .tex path>, "names": [...]}] (SnC Track Editor:
    other tracks' objects and creatures need their home level's textures)."""
    import rwtex
    base = resolve(e['_folder'], e['base'], game, lang)
    ch = rwtex.chunks_of(base)
    for src in e.get('add', []):
        sch = rwtex.chunks_of(game.get(src['from']))
        for n in src['names']:
            if n not in ch and n in sch:
                ch[n] = sch[n]
        for new, old in sorted((src.get('as') or {}).items()):   # ("as": {new: old}, a copy under a name of its own:
            if new not in ch and old in sch:                     #  water at a speed of its own, trackbuild.zone_models)
                c = bytearray(sch[old])
                c[48:80] = new.encode('latin1')[:31].ljust(32, b'\0')   # (chunk 12 + struct 12 + name at 24)
                ch[new] = bytes(c)
    return rwtex.build_dict(list(ch.values()), device=struct.unpack_from('<H', base, 26)[0])


def sized_block(blk, f, gfx=None, destroy_gfx=None):
    """An entity block (an EntitySimpleDestructible's) f times its size where racers hit it: its EntityDynamicObject's
    spot (its Transform's last row), m_v4BoxExtent and m_fRadius scaled (the game draws it at its stock size whatever
    the entity's Transform says, measured 2026-12-04: its look is a scaled copy of its model, gfx / destroy_gfx: the
    models' new names, "levels|<level>/<name>")."""
    import re
    if gfx:
        blk = re.sub(r'(text m_szGraphicsModelName = )"[^"]*"', lambda m: '%s"%s"' % (m.group(1), gfx), blk, count=1)
    if destroy_gfx:
        blk = re.sub(r'(text m_szDestroyGraphicsModelName = )"[^"]*"', lambda m: '%s"%s"' % (m.group(1), destroy_gfx), blk, count=1)
    if f == 1.0:
        return blk
    i = blk.find('EntityDynamicObject m_pDynamicObject')
    if i < 0:
        return blk
    dyn = blk[i:]
    ex = re.search(r'TSEVec4 m_v4BoxExtent = [-\d.e]+ ([-\d.e]+)', dyn)
    rd = re.search(r'fp32 m_fRadius = ([-\d.e]+)', dyn)
    low = float(ex.group(1)) if ex else float(rd.group(1)) if rd else 0.0   # (how far its shape reaches under its spot)

    def row4(m):                                 # (the dynamic object's own Transform: its spot scaled, its bottom kept
        v = m.group(1).split()                   #  where the stock one's is: the game rests it on that, measured: a 3x
        oy = float(v[13])                        #  barrel's scaled box left it floating 3 over the road, stock ones 1)
        v[12:15] = ['%.6f' % (float(v[12]) * f), '%.6f' % (oy + (f - 1) * low), '%.6f' % (float(v[14]) * f)]
        return 'Transform\n\t\t\t{\n' + ''.join('\t\t\t\t%s\n' % ' '.join(v[4 * r:4 * r + 4]) for r in range(4)) + '\t\t\t}'
    dyn = re.sub(r'Transform\s*\{([^}]*)\}', row4, dyn, count=1)
    dyn = re.sub(r'(TSEVec4 m_v4BoxExtent = )([-\d.e]+) ([-\d.e]+) ([-\d.e]+)',
                 lambda m: m.group(1) + ' '.join('%.6f' % (float(m.group(k)) * f) for k in (2, 3, 4)), dyn, count=1)
    dyn = re.sub(r'(fp32 m_fRadius = )([-\d.e]+)', lambda m: m.group(1) + '%.6f' % (float(m.group(2)) * f), dyn, count=1)
    return blk[:i] + dyn


def _r_ent_add(game, e, lang=None):
    """A level entity file (its own entry: "base") with entity blocks copied in from other original levels:
    "blocks": [{"level": <level id>, "class": ..., "model": <m_szGraphicsModelName's file name> | null, "name":
    <new name>, "transform": [16 numbers, the file's own (X negated) order], "size": f, "gfx", "destroy_gfx" (optional:
    sized_block)}] - the first block of that class (and model) in that level, renamed and moved, inserted at the end
    of PLACEMENTS (SnC Track Editor: other tracks' breakables)."""
    import re
    text = resolve(e['_folder'], e['base'], game, lang).decode('latin1')
    add = []
    cache = {}
    for b in e.get('blocks', []):
        lv = b['level']
        if lv not in cache:
            cache[lv] = game.get('common/levels/%s/%s.ent' % (lv, lv)).decode('latin1')
        src = cache[lv]
        blk = None
        for m in re.finditer(r'(\t%s \|_ENTITIES\|\S+\s*\{.*?\n\t\})' % re.escape(b['class']), src, re.S):
            mm = re.search(r'm_szGraphicsModelName = "models\|(\w+)\.trm"', m.group(1))
            if not b.get('model') or (mm and mm.group(1) == b['model']):
                blk = m.group(1)
                break
        if blk is None:
            raise ValueError('no %s %s in %s' % (b['class'], b.get('model'), lv))
        blk = re.sub(r'^\t\w+ \|_ENTITIES\|\S+', '\t%s |_ENTITIES|%s' % (b['class'], b['name']), blk)
        v = ['%.6f' % float(x) for x in b['transform']]
        rows = ''.join('\t\t\t%s\n' % ' '.join(v[4 * r:4 * r + 4]) for r in range(4))
        blk = re.sub(r'Transform\s*\{[^}]*\}', lambda _m: 'Transform\n\t\t{\n' + rows + '\t\t}', blk, count=1)
        if b.get('size') or b.get('gfx') or b.get('destroy_gfx'):
            blk = sized_block(blk, float(b.get('size', 1.0)), b.get('gfx'), b.get('destroy_gfx'))
        add.append(blk)
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)
    text = text[:close] + ''.join('\n' + b + '\n' for b in add) + text[close:]
    return text.encode('latin1')


def _r_trm_clip(game, e, lang=None):
    """An original animated model ("base": its game path) with its clips replaced by our own (SnC Track Editor: a
    mover's own movement): "clips": [{"name", "seconds", "events": [[time, anim event id]], "channels": [{"bone":
    <bone hash, 8 hex digits>, "keys": [[time, [qx, qy, qz, qw], [x, y, z]], ...]}]}] - rotation + translation keys
    (type 6) in the bone's parent space. No "clips": the original's own. "geometry": a pack entry (the modder's own
    model, rwgeom.geometry_chunk bytes) put in the first atomic in place of the original's geometry (the atomic's
    struct and extension stay): the mover's own model, following the original's bone; "atomics": [{"atomic": n, (or "from": <game .trm path>, "from_atomic": m: a stock
    model's own geometry, from the player's game - a moving object's game model)
    "geometry": entry}] the same for any atomic (a trapdoor's / bridge's leaves); "empty": [n, ...] atomics left
    empty (the bridge's beams and chains under a model of the modder's own); "scale": f, every atomic's geometry scaled
    by f about its bone (rwgeom.scale_atomic; a drawbridge of another size: the clip's spots are scaled with it);
    "scale_clips": true with "scale" - the original's clips' bone spots and its bones' rest spots scaled too (the whole
    model f times its size: a breakable's break model). "retex": {old: new} its textures renamed (rwgeom.retexture: a
    breakable with textures of its own; tex_add brings them)."""
    import trmclips as T
    clips = []
    for c in e.get('clips', []):
        chans = [(int(ch['bone'], 16), 6, [(float(t), T.quat_key(q) + struct.pack('<3f', *p)) for t, q, p in ch['keys']])
                 for ch in c['channels']]
        clips.append(dict(hash=T.fnv1a(c['name']), seconds=float(c['seconds']), channels=chans,
                          events=[(float(t), int(i)) for t, i in c.get('events', [])]))
    out = T.build(T.Trm(game.get(e['base'])), clips) if 'clips' in e else game.get(e['base'])
    geos = [{'atomic': 0, 'geometry': e['geometry']}] if e.get('geometry') else []
    geos += e.get('atomics', [])
    if geos or e.get('empty'):                   # "atomics": [{"atomic", "geometry"}] (each a part's own model, as
        import rwgeom as G                       # "geometry"); "empty": atomics drawn as nothing (one empty triangle)
        ats = G.atomics(out)
        new = {}
        for g in geos:
            a, ln = ats[g['atomic']]
            if 'from' in g:                      # (a stock model's geometry, from the player's game: a moving object)
                geo = _stock_geometry(game.get(g['from']), int(g['from_atomic']), g['atomic'], g.get('retex'), g.get('retex_size'))
            else:
                geo = resolve(e['_folder'], g['geometry'], game, lang)
            new[g['atomic']] = G.atomic_chunk(out[a:a + ln], geo)
        for n in e.get('empty', []):
            a, ln = ats[n]
            mesh = dict(arrays={9: [(0.0, 0.0, 0.0)], 11: [(0, 0, 0, 0)], 13: [(0.0, 0.0)]}, corners=[(0, 0, 0)], lists=[[(0, 0, 0)]])
            new[n] = G.atomic_chunk(out[a:a + ln], G.geometry_chunk(mesh, None, n + 1, flags=0x0101000F, materials=[G.material_chunk(None)]))
        out = G.replace_atomics(out, new)
    if e.get('scale_clips') and float(e.get('scale', 1.0)) != 1.0:
        f = float(e['scale'])
        t = T.Trm(out)

        def spot(typ, kd):                       # (a key's translation: after the rotation when it has one)
            if not typ & 2:
                return kd
            o = 8 if typ & 4 else 0
            return kd[:o] + struct.pack('<3f', *(v * f for v in struct.unpack_from('<3f', kd, o))) + kd[o + 12:]
        out = bytearray(T.build(t, [dict(c, channels=[(bh, typ, [(tt, spot(typ, kd)) for tt, kd in ks]) for bh, typ, ks in c['channels']])
                                    for c in t.clips], True))
        c = t.counts
        mats = 0x98 + 8 * c[2] + 8 * c[6] + t.extra + 2 * c[5]       # (the bones' rest matrices: their spots)
        for i in range(c[5]):
            a = mats + 0x40 * i + 48
            struct.pack_into('>3f', out, a, *(v * f for v in struct.unpack_from('>3f', out, a)))
        out = bytes(out)
    if float(e.get('scale', 1.0)) != 1.0:
        import rwgeom as G
        f = float(e['scale'])
        out = G.replace_atomics(out, {n: G.scale_atomic(out[a:a + ln], f) for n, (a, ln) in enumerate(G.atomics(out))})
    if e.get('retex'):
        import rwgeom as G
        if e.get('retex_size'):                      # (their size: the UVs they draw with, before the names change)
            out = G.replace_atomics(out, {n: G.scale_uvs(out[a:a + ln], list(e['retex']), e['retex_size']) for n, (a, ln) in enumerate(G.atomics(out))})
        out = G.replace_atomics(out, {n: G.retexture(out[a:a + ln], e['retex']) for n, (a, ln) in enumerate(G.atomics(out))})
    return out


def _stock_geometry(src, ai, slot, retex=None, retex_size=None):
    """The geometry chunk of atomic `ai` of a stock model (`src` bytes), its textures renamed (optional), its native
    mesh's serial set to slot + 1 (as the model's own geometry)."""
    import rwgeom as G
    o, ln = G.atomics(src)[ai]
    sat = src[o:o + ln]
    geo = next(sat[x:x + 12 + y] for t, x, y in G.X.rw_chunks(sat, 12, len(sat)) if t == 0x0F)
    if retex and retex_size:
        geo = G.scale_uvs(geo, list(retex), retex_size)
    geo = bytearray(G.retexture(geo, retex) if retex else geo)
    for t, x, y in G.X.rw_chunks(bytes(geo), 12, len(geo)):
        if t == 3:
            for t2, x2, y2 in G.X.rw_chunks(bytes(geo), x + 12, x + 12 + y):
                if t2 == 0x510:
                    for t3, x3, y3 in G.X.rw_chunks(bytes(geo), x2 + 12, x2 + 12 + y2):
                        if t3 == 1:
                            struct.pack_into('>H', geo, x3 + 12 + 14, slot + 1)
    return bytes(geo)


def _r_trm_add(game, e, lang=None):
    """A level model (its own entry: "base") with atomics copied in from original level models: "atomics": [{"from":
    <game .trm path>, "atomic": <its atomic number>, "slot": <the base's atomic to fill>, "draw": <draw distance>,
    "retex": {old: new} (optional: its textures renamed, rwgeom.retexture)}] - the source atomic's geometry (its
    materials name the textures; tex_add brings them) in the slot's atomic, whose instances the base already has (SnC
    Track Editor: other tracks' buildings and scenery)."""
    import rwgeom as G
    base = resolve(e['_folder'], e['base'], game, lang)
    ats = G.atomics(base)
    new = {}
    srcs = {}
    for a in e.get('atomics', []):
        if a['from'] not in srcs:
            srcs[a['from']] = game.get(a['from'])
        src = srcs[a['from']]
        o, ln = G.atomics(src)[a['atomic']]
        sat = src[o:o + ln]
        geo = next(sat[x:x + 12 + y] for t, x, y in G.X.rw_chunks(sat, 12, len(sat)) if t == 0x0F)
        if a.get('retex') and a.get('retex_size'):   # (their size: the UVs they draw with, before the names change)
            geo = G.scale_uvs(geo, list(a['retex']), a['retex_size'])
        geo = bytearray(G.retexture(geo, a['retex']) if a.get('retex') else geo)
        # its native mesh's serial (0x510 > struct: '<3I' then '>BBH...', the H at +14) = slot + 1, as the level's
        # own geometry (a serial from another level could match one of this level's)
        for t, x, y in G.X.rw_chunks(bytes(geo), 12, len(geo)):
            if t == 3:
                for t2, x2, y2 in G.X.rw_chunks(bytes(geo), x + 12, x + 12 + y):
                    if t2 == 0x510:
                        for t3, x3, y3 in G.X.rw_chunks(bytes(geo), x2 + 12, x2 + 12 + y2):
                            if t3 == 1:
                                struct.pack_into('>H', geo, x3 + 12 + 14, a['slot'] + 1)
        geo = bytes(geo)
        bo, bl = ats[a['slot']]
        new[a['slot']] = G.atomic_chunk(base[bo:bo + bl], geo, draw_distance=float(a.get('draw', 600.0)))
    return G.replace_atomics(base, new)


RECIPES = {'texture_dict': _r_texture_dict, 'hidden_mount': _r_hidden_mount, 'fsb_compose': _r_fsb_compose,
           'tex_add': _r_tex_add, 'ent_add': _r_ent_add, 'trm_add': _r_trm_add, 'trm_clip': _r_trm_clip}


# ---------------- entries ----------------

def resolve(folder, e, game, lang=None):
    """The bytes an entry stands for (checked against its sha1)."""
    if 'path' in e:
        out = open(os.path.join(folder, e['path']), 'rb').read()
    elif 'delta' in e:
        out = modpatch.undelta(game.get(e['base']), open(os.path.join(folder, e['delta']), 'rb').read())
    elif 'derive' in e:
        out = RECIPES[e['derive']](game, dict(e, _folder=folder), lang)   # (recipes built on the pack's own entries)
    else:
        raise ValueError('entry has no path / delta / derive: %r' % e)
    want = e.get('sha1') if lang is None else e.get('sha1', {}).get(lang)
    if want and sha1(out) != want:
        raise ValueError('rebuilt file does not match its sha1: %r' % {k: v for k, v in e.items() if k != 'sha1'})
    return out


def store(folder, name, content, game, bases=(), min_gain=0.9):
    """Write `content` into the pack as the smallest of: a delta against one of `bases` (original game paths), or
    raw. A raw file that is largely an original file is refused (packs carry no game data)."""
    best = None
    for b in bases:
        if game.has(b):
            ops = modpatch.delta(game.get(b), content)
            if best is None or len(ops) < len(best[1]):
                best = (b, ops)
    if best and len(best[1]) < min_gain * len(content):
        open(os.path.join(folder, name + '.delta'), 'wb').write(best[1])
        return dict(delta=name + '.delta', base=best[0], sha1=sha1(content))
    for b in bases:
        if game.has(b) and _copied_fraction(game.get(b), content) > 0.25:
            raise ValueError('%s would carry original game data (%s); keep it as a delta or a recipe' % (name, b))
    open(os.path.join(folder, name), 'wb').write(content)
    return dict(path=name, sha1=sha1(content))


def _copied_fraction(base, target, block=64):
    if len(target) < block:
        return 0.0
    idx = {base[i:i + block] for i in range(0, len(base) - block + 1, block)}
    hit = sum(1 for i in range(0, len(target) - block + 1, block) if target[i:i + block] in idx)
    return hit * block / len(target)


# ---------------- manifests ----------------

def load(folder):
    for kind in ('track', 'character', 'cup'):       # (a cup: its name and 3 track packs' ids, no files)
        p = os.path.join(folder, kind + '.json')
        if os.path.exists(p):
            m = json.load(open(p, encoding='utf-8'))
            assert m.get('kind') == kind, p
            return m
    raise FileNotFoundError('no track.json, character.json or cup.json in %s' % folder)


def save(folder, manifest):
    json.dump(manifest, open(os.path.join(folder, manifest['kind'] + '.json'), 'w', encoding='utf-8'), indent=1,
              ensure_ascii=False)


def entries(m):
    """(label, entry, per-language) for every file entry in a manifest."""
    out = []
    for k, e in m.get('files', {}).items():
        out.append(('files.' + k, e, k == 'bank'))        # (a track's world sound bank: one per language)
    for k in ('model', 'texture', 'texture_select', 'mount', 'mount_select', 'sound_descriptor'):
        if isinstance(m.get(k), dict) and any(x in m[k] for x in ('path', 'delta', 'derive')):
            out.append((k, m[k], False))
    for k, e in m.get('sounds', {}).get('banks', {}).items():
        out.append(('sounds.banks.' + k, e, True))
    return out


def check(folder, game=None, quiet=False):
    """Schema basics + every file rebuilt and its sha1 checked. Returns a list of problems (empty = OK)."""
    game = game or Game()
    probs = []
    try:
        m = load(folder)
    except Exception as ex:
        return [str(ex)]
    if m.get('format') != FORMAT:
        probs.append('format %r (this patcher reads %d)' % (m.get('format'), FORMAT))
    for k in ('id', 'kind', 'version'):
        if not m.get(k):
            probs.append('missing "%s"' % k)
    names = m.get('title') or m.get('name') or {}
    for lang in LANGS:
        if not names.get(lang):
            probs.append('missing the %s name' % lang)
    if m['kind'] == 'cup' and (not isinstance(m.get('tracks'), list) or len(m['tracks']) != 3):
        probs.append('a cup needs "tracks": 3 track pack ids')
    if m['kind'] == 'character' and m.get('base_character') not in STOCK_CHARACTERS:
        probs.append('base_character must be one of %s' % ', '.join(STOCK_CHARACTERS))
    for label, e, per_lang in entries(m):
        for lang in (LANGS if per_lang else (None,)):
            try:
                b = resolve(folder, e, game, lang)
                if not quiet:
                    print('  ok %-28s %-8s %9d bytes' % (label, lang or '', len(b)))
            except Exception as ex:
                probs.append('%s%s: %s' % (label, ' (%s)' % lang if lang else '', ex))
    for p in m.get('pictures', {}).values():
        if not os.path.exists(os.path.join(folder, p)):
            probs.append('missing picture %s' % p)
    return probs


if __name__ == '__main__':
    a = sys.argv[1:]
    if a and a[0] == 'check':
        probs = check(a[1], Game(a[2]) if len(a) > 2 else None)
        print('OK' if not probs else '\n'.join('PROBLEM: ' + p for p in probs))
        sys.exit(1 if probs else 0)
    print(__doc__)
