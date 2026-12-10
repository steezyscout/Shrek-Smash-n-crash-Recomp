"""SnC Track Editor: "Get game assets" (LEVEL_EDITOR_PLAN.md 3.3). Reads the player's own patched PC port (its imported
game, read only) and writes the editor's asset cache - nothing from the game ships with the editor.

  python -I editor/tools/assetcache.py <port folder or its game folder> <cache folder> [--groups]

  --groups: only (re)write groups.txt (quick: an older cache gets the whole pieces' parts without reading it all again)

Cache:
  assets.txt       one line per asset, tab separated: id, kind, category, name, mesh, thumbnail, source, triangles,
                   bounding box (min x y z max x y z)
  meshes/<id>.sncm the mesh in game space (see write_sncm)
  thumbs/<id>.png  96 x 96 picture (PIL, painter's algorithm)
  aliases.txt      scenery pieces left out as duplicates: their source -> the listed one's
  groups.txt       each whole piece's parts (scenegroups): its source, then "atomic,x,y,z" per part (its offset in
                   the whole piece's mesh space), tab separated - the editor draws a whole piece part by part when
                   parts are taken off (an object's "hide")
  tex/<dict>/<name>.png  the textures the meshes use (and the generated houses'), decoded
  progress.txt     'stage<TAB>done<TAB>total' while it runs; 'done ...' or 'error<TAB>message' at the end
  source.txt       the game it was made from (game.txt's disc line + port_id.txt)
  atmosphere.txt   each stock race level's sky and light (its EntityLevel): the level, then key=value (vectors comma
                   separated, as stored): sky, fog, fog_start, fog_end, far_clip, ambient, sun_colour, sun_dir, glow
  skies/<level>.sncm  that level's sky model (textures in tex/), for the editor's sky preview
  materials.txt    the collision materials (matattr.txt): id, name, friction, restitution, resistance

Assets (Phase 0 set):
  entity models - every models|*.trm a stock race level's entities name (m_szGraphicsModelName): breakables,
                  movers (a collision model too), animated decoration, physics props;
  scenery       - the atomics of each stock race level small enough to be props or buildings (bounding box under
                  150 units; bigger ones are terrain), duplicates removed.
Geometry: positions as stored with X negated (level models and entity placements are X-mirrored relative to the game
world, CUSTOM_TRACK_PLAN.md), so the triangle winding is flipped too. Scenery atomics are in their frame's space.
"""
import hashlib
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SNC = os.path.abspath(os.path.join(HERE, '..', '..'))
DEV = os.path.join(SNC, '..', 'shrek_collision_tools', 'devtools')   # (the public repository / the editor download:
if not os.path.isdir(DEV):                                            # devtools beside tools)
    DEV = os.path.join(SNC, 'devtools')
sys.path.insert(0, DEV)
import modpatch          # noqa: E402
import trm2gltf as TG    # noqa: E402
import trmclips as T     # noqa: E402
sys.path.insert(0, os.path.join(SNC, 'tools'))
import scenegroups as SG  # noqa: E402

RACES = ['r01_swamp', 'r02_forest', 'r03_hauntedwoods', 'r04_suburbs', 'r05_downtown', 'r06_fionascastle',
         'r07_mountainpass', 'r08_dragonscastle', 'r09_dragonslair', 'r10_farmland', 'r11_fgmsfactoryexterior',
         'r12_fgmsfactoryinterior']
NICE = {'r01_swamp': 'Swamp', 'r02_forest': 'Green Forest', 'r03_hauntedwoods': 'Haunted Woods',
        'r04_suburbs': 'Suburbs', 'r05_downtown': 'Downtown', 'r06_fionascastle': 'Far Far Away Castle',
        'r07_mountainpass': 'Mountain Pass', 'r08_dragonscastle': "Dragon's Castle", 'r09_dragonslair': "Dragon's Lair",
        'r10_farmland': 'Farmland', 'r11_fgmsfactoryexterior': 'Factory Exterior',
        'r12_fgmsfactoryinterior': 'Factory Interior'}
SCENERY_MAX = 150.0
THUMB = 96


class Game:
    """The imported game (tools/import_game.py): game.txt + files/Packfile.dat, opened read only."""

    def __init__(self, folder):
        g = folder if os.path.exists(os.path.join(folder, 'game.txt')) else os.path.join(folder, 'game')
        if not os.path.exists(os.path.join(g, 'game.txt')):
            raise SystemExit('No PC port game here: %s (pick the folder the ISO patcher made)' % folder)
        self.disc = None
        for ln in open(os.path.join(g, 'game.txt')):
            p = ln.split()
            if p and p[0] == 'disc':
                self.disc = ln.strip()
                if p[1] != 'G4IP52':
                    raise SystemExit('Not the PAL game (G4IP52): %s' % p[1])
        if not self.disc:
            raise SystemExit('game.txt has no disc line: %s' % g)
        pak = os.path.join(g, 'files', 'Packfile.dat')
        if not os.path.exists(pak) or not os.path.exists(os.path.join(g, 'sys', 'main.dol')):
            raise SystemExit('The game folder is incomplete (Packfile.dat / main.dol missing): %s' % g)
        self.f = open(pak, 'rb')
        self.pak = modpatch.RPak(self.f, 0)
        self.port = os.path.dirname(g) if os.path.basename(g) == 'game' else g
        pid = os.path.join(self.port, 'port_id.txt')
        self.port_id = open(pid).readline().strip() if os.path.exists(pid) else 'dev build'

    def get(self, path):
        return self.pak.get(path)

    def has(self, path):
        return path in self.pak.files


class Progress:
    def __init__(self, cache):
        self.path = os.path.join(cache, 'progress.txt')

    def __call__(self, stage, done=0, total=0, final=False):
        """Best effort: the editor reads the file while this runs, and Windows refuses to replace a file another
        program has open - such an update is skipped (the final one is retried)."""
        tmp = self.path + '.tmp'
        open(tmp, 'w').write('%s\t%d\t%d\n' % (stage, done, total))
        import time
        for _ in range(50 if final else 1):
            try:
                os.replace(tmp, self.path)
                return
            except PermissionError:
                time.sleep(0.05)


def safe(s):
    return re.sub(r'[^A-Za-z0-9_.-]', '_', s)


# ---------------- textures ----------------

class Textures:
    def __init__(self, game, cache):
        self.game, self.cache = game, cache
        self.dicts = {}
        self.done = {}          # (dict, name) -> (relative png path, average rgb) or None

    def dict_bytes(self, level):
        if level not in self.dicts:
            p = 'gcn/textures/%s/%s.tex' % (level, level)
            self.dicts[level] = self.game.get(p) if self.game.has(p) else b''
        return self.dicts[level]

    def find(self, name, levels):
        """(png path relative to the cache, average colour) of texture `name`, looked up in `levels` in order."""
        for lv in levels:
            k = (lv, name.lower())
            if k in self.done:
                if self.done[k]:
                    return self.done[k]
                continue
            d = self.dict_bytes(lv)
            res = None
            if d:
                try:
                    w, h, rgba = TG.decode_texture(d, name)
                    rel = 'tex/%s/%s.png' % (lv, safe(name))
                    os.makedirs(os.path.join(self.cache, 'tex', lv), exist_ok=True)
                    open(os.path.join(self.cache, rel), 'wb').write(TG.png(w, h, rgba))
                    n = w * h
                    a = [rgba[i + 3] for i in range(0, 4 * n, 4)]
                    wsum = sum(a) or 1
                    avg = tuple(sum(rgba[i + c] * rgba[i + 3] for i in range(0, 4 * n, 4)) // wsum for c in range(3))
                    res = (rel, avg)
                except (KeyError, ValueError, AssertionError):
                    res = None
            self.done[k] = res
            if res:
                return res
        return None


# ---------------- meshes ----------------

def mesh_parts(mesh, texs):
    """[(texture name or None, positions, uvs, colours, triangles)] of one atomic, game space (X negated, winding
    flipped)."""
    attrs = mesh['attrs']
    ip = attrs.index(9)
    iu = attrs.index(13) if 13 in attrs else None
    ic = attrs.index(11) if 11 in attrs else None
    out = []
    for li, tris in enumerate(mesh['dl_tris']):
        if not tris:
            continue
        vid, pos, uv, col, idx = {}, [], [], [], []
        for tri in tris:
            for v in (tri[0], tri[2], tri[1]):                     # flipped: X is negated below
                if v not in vid:
                    vid[v] = len(pos)
                    p = mesh['arrays'][9][v[ip]]
                    pos.append((-p[0], p[1], p[2]))
                    uv.append(mesh['arrays'][13][v[iu]][:2] if iu is not None and 13 in mesh['arrays'] else (0.0, 0.0))
                    col.append(mesh['arrays'][11][v[ic]] if ic is not None and 11 in mesh['arrays'] else (255, 255, 255, 255))
                idx.append(vid[v])
        tex = texs[li] if li < len(texs) else (texs[0] if texs else None)
        out.append((tex, pos, uv, col, [tuple(idx[i:i + 3]) for i in range(0, len(idx), 3)]))
    return out


def skin_scale(meshes, W):
    """How many of a model's bone units make one unit of its skinned mesh (the giant frog: 8; most models 1): the size
    of a skinned bone's rest matrix times its inverse bind matrix."""
    def det(m):
        return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
    for _, _, _, sk, _ in meshes:
        if not sk:
            continue
        for bs in sk['bones']:                           # (each vertex's bones)
            b = bs[0] if isinstance(bs, (tuple, list)) else bs
            if b < len(sk['inv']) and b < len(W):
                v = sk['inv'][b]
                d = abs(det([v[0:3], v[4:7], v[8:11]]) * det(W[b][0]))
                if d > 1e-6:
                    return float(d ** (1.0 / 3.0))
    return 1.0


def write_sncm(path, parts, texinfo):
    """'SNCM', u32 version 1, u32 vertices, u32 indices, u32 materials; vertices {f32 pos[3], f32 uv[2], u8 rgba[4]}
    (24 bytes); u32 indices; materials {u32 first index, u32 index count, char texture[96] (png path relative to the
    cache, or empty)}. Little endian."""
    vb, ib, mats = bytearray(), bytearray(), []
    base = 0
    nidx = 0
    for tex, pos, uv, col, tris in parts:
        for p, t, c in zip(pos, uv, col):
            vb += struct.pack('<5f4B', p[0], p[1], p[2], t[0], t[1], *c)
        first = nidx
        for a, b, c in tris:
            ib += struct.pack('<3I', a + base, b + base, c + base)
            nidx += 3
        info = texinfo.get(tex)
        mats.append((first, nidx - first, (info[0] if info else '').encode('latin1')[:95]))
        base += len(pos)
    out = struct.pack('<4s4I', b'SNCM', 1, base, nidx, len(mats)) + bytes(vb) + bytes(ib)
    for first, cnt, t in mats:
        out += struct.pack('<2I96s', first, cnt, t)
    open(path, 'wb').write(out)


def thumbnail(path, parts, texinfo):
    """A 96 x 96 picture: orthographic 3/4 view, triangles back to front, colour = texture average x vertex colour x
    a simple light (2x supersampled)."""
    from PIL import Image, ImageDraw
    import math
    S = THUMB * 2
    allp = [p for _, pos, _, _, _ in parts for p in pos]
    if not allp:
        return
    mn = [min(p[k] for p in allp) for k in range(3)]
    mx = [max(p[k] for p in allp) for k in range(3)]
    c = [(a + b) / 2 for a, b in zip(mn, mx)]
    yaw, pitch = math.radians(35), math.radians(28)
    cy, sy, cp, sp = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch)

    def view(p):
        x, y, z = p[0] - c[0], p[1] - c[1], p[2] - c[2]
        x, z = cy * x - sy * z, sy * x + cy * z
        y, z = cp * y - sp * z, sp * y + cp * z
        return x, y, z
    vs = [view(p) for p in allp]
    ext = max(max(abs(v[0]) for v in vs), max(abs(v[1]) for v in vs)) or 1.0
    scale = (S * 0.44) / ext
    light = (0.45, 0.75, -0.48)
    polys = []
    for tex, pos, uv, col, tris in parts:
        info = texinfo.get(tex)
        tc = info[1] if info else (200, 200, 200)
        pv = [view(p) for p in pos]
        for a, b, cc in tris:
            A, B, C = pv[a], pv[b], pv[cc]
            u = [B[k] - A[k] for k in range(3)]
            w = [C[k] - A[k] for k in range(3)]
            n = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
            ln = math.sqrt(sum(x * x for x in n)) or 1.0
            lam = 0.55 + 0.45 * abs(sum(n[k] * light[k] for k in range(3)) / ln)
            vc = [(col[a][k] + col[b][k] + col[cc][k]) / 3.0 for k in range(3)]
            rgb = tuple(min(255, int(tc[k] * (vc[k] / 255.0 * 1.4) * lam)) for k in range(3))
            pts = [(S / 2 + q[0] * scale, S / 2 - q[1] * scale) for q in (A, B, C)]
            polys.append(((A[2] + B[2] + C[2]) / 3, pts, rgb))
    polys.sort(key=lambda t: -t[0])
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    dr = ImageDraw.Draw(img)
    for _, pts, rgb in polys:
        dr.polygon(pts, fill=rgb + (255,))
    img.resize((THUMB, THUMB), Image.LANCZOS).save(path)


# ---------------- collecting the assets ----------------

ENT_MODEL = re.compile(r'^\t(\w+) \|_ENTITIES\|')
GFX = re.compile(r'text m_szGraphicsModelName = "models\|([^"]+)"')
COL = re.compile(r'text m_szCollisionModelName = "([^"]+)"')
CATEGORY = {'EntitySimpleDestructible': 'Breakables', 'EntityDynamicObject': 'Physics props',
            'EntityWorldAnimation': 'Animated', 'EntityPickup': 'Pickups'}


def entity_models(game):
    """{model file (lower case): (display name, category, home level, classes)} named by the stock levels' entities."""
    found = {}
    for lv in RACES:
        p = 'common/levels/%s/%s.ent' % (lv, lv)
        if not game.has(p):
            continue
        cls, has_col = None, False
        for line in game.get(p).decode('latin1').splitlines():
            m = ENT_MODEL.match(line)
            if m:
                cls, has_col = m.group(1), False
                continue
            if COL.search(line):
                has_col = True
            m = GFX.search(line)
            if m and cls:
                name = m.group(1)
                key = name.lower()
                cat = CATEGORY.get(cls, 'Objects')
                if cls == 'EntityWorldAnimation' and has_col:
                    cat = 'Movers'
                if key not in found:
                    found[key] = [os.path.splitext(name)[0], cat, lv, {cls}]
                else:
                    found[key][3].add(cls)
                    if cat == 'Movers':
                        found[key][1] = 'Movers'
    for key, v in TEMPLATE_MODELS.items():                  # (models the classes' templates name: the editor's Real models)
        found.setdefault(key, [v[0], v[1], 'r04_suburbs', {v[2]}])
    return found


# the item barrel, the potion and the creatures: their classes' templates name the model (common/globals/template*.txt),
# not the levels' entities; the editor draws them for items, potions, rows and creatures (Real models)
TEMPLATE_MODELS = {'pickupitem.trm': ('PickupItem', 'Pickups', 'EntityPickup'), 'potionblue.trm': ('PotionBlue', 'Pickups', 'EntityPickup'),
                   'creaturetroll.trm': ('CreatureTroll', 'Creatures', 'EntityFallenHero'),
                   'pickuppumpkinbomb.trm': ('PickupPumpkinBomb', 'Pickups', 'EntityMine'),
                   'creatureknight.trm': ('CreatureKnight', 'Creatures', 'EntityKnight'),
                   'creaturepeasant.trm': ('CreaturePeasant', 'Creatures', 'EntityPeasant')}


PICKUPS = {'eSpeed': 1, 'eStrength': 2, 'eColdAura': 3, 'eWhirlWind': 4, 'eSwampGas': 5, 'eRocketPants': 6, 'eShield': 7,
           'eWintersChill': 8, 'eChickenBomb': 9, 'eFrogBaloon': 10, 'ePumpkinBomb': 11, 'eJackInTheBox': 12, 'eDwarf': 13,
           'eSuicidalMonkey': 14, 'eMeleeWeapon': 15, 'eBeanStalk': 16}


# devtools/trackdeco.py WALL_TEX, ROOF_TEX, WINDOW_TEX, DOOR_TEX: the generated houses' textures (Suburbs')
HOUSE_TEX = ('sub_building4_01', 'sub_building2_02', 'sub_building2_05', 'sub_roof_01', 'sub_roof_02',
             'sub_window03', 'sub_window06', 'sub_window01', 'sub_door02')


def look_textures():
    """[(level, texture)] of the road / verge / wall / ground looks in tools/themes.json (beside the editor's tools, or
    the snc_pc tools folder)."""
    import json
    here = os.path.dirname(os.path.abspath(__file__))
    for p in (os.path.join(here, 'themes.json'), os.path.join(here, '..', '..', 'tools', 'themes.json')):
        if os.path.exists(p):
            th = json.load(open(p, encoding='utf-8'))
            return sorted({tuple(v.split(':', 1)) for k, t in th.items() if not k.startswith('_')
                           for v in (t.get('look') or {}).values() if isinstance(v, str) and ':' in v})
    return []


def item_odds(game, cache):
    """odds.txt: the game's own item odds (common/globals/template_pickups.txt EntityStaticPickupProbabilityDefaults),
    one line per set - 'set <k>' and 16 percents (items 1-16): sets 0-5 = race places 1st-6th, 6 = battle. The editor's
    "Game default" odds preset reads it (the editor ships no game data)."""
    t = game.get('common/globals/template_pickups.txt').decode('latin1')
    i = t.find('TEMPLATE EntityStaticPickupProbabilityDefaults')
    j = t.find('TEMPLATE', i + 20)
    seg = t[i:j if j > 0 else len(t)]
    m = re.search(r'm_nPerSetPickupCount\s*=\s*(\d+)', seg)
    per = int(m.group(1)) if m else 13
    rows = re.findall(r'm_uPickupType\s*=\s*(\w+)\s*\r?\n\s*fp32\s+m_fProbability\s*=\s*([\d.]+)', seg)
    lines = []
    for k in range(0, len(rows) // per):
        v = [0.0] * 16
        for name, p in rows[k * per:(k + 1) * per]:
            if name in PICKUPS:
                v[PICKUPS[name] - 1] += float(p)
        lines.append('set %d %s' % (k, ' '.join('%g' % x for x in v)))
    open(os.path.join(cache, 'odds.txt'), 'w').write(chr(10).join(lines) + chr(10))


def materials(game, cache):
    """materials.txt: the game's collision materials (common/globals/matattr.txt), one line per material - id, name,
    friction, restitution, resistance. The editor's collision view tints by them ("Speed"; the editor ships no game
    data)."""
    t = game.get('common/globals/matattr.txt').decode('latin1')
    rows = re.findall(r'^(\d+)\s+"([^"]*)"\s+([-\d.]+)\s+([-\d.]+)\s+([-\d.]+)', t, re.M)
    open(os.path.join(cache, 'materials.txt'), 'w', newline='\n').write(''.join('%s %s %s %s %s\n' % r for r in rows))


MOOD_FIELDS = (('fog', 'TSEVec4', 'm_v4FogColourRGB'), ('fog_start', 'fp32', 'm_fFogStart'), ('fog_end', 'fp32', 'm_fFogEnd'),
               ('far_clip', 'fp32', 'm_fFarClip'), ('ambient', 'TSEVec4', 'm_v4AmbientColour'),
               ('sun_colour', 'TSEVec4', 'm_v4DirectionalColour'), ('sun_dir', 'TSEVec4', 'm_v4Direction'),
               ('glow', 'fp32', 'm_fGlowAmount'))      # (= tools/trackbuild.py MOOD_FIELDS)
TEMPLATE_SKY = 'skies|R04_SuburbsSky.trm'               # (EntityLevel's default: Suburbs' level has no line)


def atmosphere(game, cache, texs):
    """atmosphere.txt and skies/<level>.sncm (see the module's notes): the editor's "Sky, light and fog" presets and
    sky preview (the editor ships no game data)."""
    lines = []
    os.makedirs(os.path.join(cache, 'skies'), exist_ok=True)
    for lv in RACES:
        p = 'common/levels/%s/%s.ent' % (lv, lv)
        if not game.has(p):
            continue
        t = game.get(p).decode('latin1')
        m = re.search(r'EntityLevel\s+\S+\s*\{.*?\n\t\}', t, re.S)
        blk = m.group(0) if m else ''
        kv = []
        m = re.search(r'text m_szSkyGraphicsModelName = "([^"]*)"', blk)
        sky = m.group(1) if m else TEMPLATE_SKY if lv == 'r04_suburbs' else ''
        if sky:
            kv.append('sky=' + sky)
        for key, kind, f in MOOD_FIELDS:
            m = re.search(r'%s %s = ([-\d. ]+)' % (kind, f), blk)
            if m:
                v = m.group(1).split()
                kv.append('%s=%s' % (key, ','.join(v[:3] if key == 'sun_dir' else v if kind == 'TSEVec4' else v[:1])))
        lines.append(' '.join([lv] + kv))
        sp = 'gcn/skies/%s' % sky.split('|')[-1].lower() if sky else ''
        if sp and game.has(sp):
            try:
                parts = []
                for ai, tbone, mesh, sk, tex in TG.model_meshes(T.Trm(game.get(sp))):
                    parts += mesh_parts(mesh, mesh.get('texs') or [tex])
                texinfo = {}
                for tex, *_ in parts:
                    if tex and tex not in texinfo:
                        texinfo[tex] = texs.find(tex, [lv] + [r for r in RACES if r != lv])
                if parts:
                    write_sncm(os.path.join(cache, 'skies', '%s.sncm' % lv), parts, texinfo)
            except Exception as e:                           # (a sky this reader does not know: no preview)
                print('sky %s skipped: %s' % (lv, e))
    open(os.path.join(cache, 'atmosphere.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')


def level_groups_of(lv, trm, atoms):
    """scenegroups' whole pieces of level lv (its .trm and model_meshes), [] when it has none."""
    by_ai = {ai: (mesh, tex) for ai, tbone, mesh, sk, tex in atoms}

    def bounds(ai):
        if ai not in by_ai:
            return None
        mesh, tex = by_ai[ai]
        pos, ip = mesh['arrays'][9], mesh['attrs'].index(9)
        used = sorted({v[ip] for tris in mesh['dl_tris'] for tri in tris for v in tri})
        pts = [pos[i] for i in used] or pos
        if not pts:
            return None
        return (set(n for n in (mesh.get('texs') or [tex]) if n), [min(q[k] for q in pts) for k in range(3)],
                [max(q[k] for q in pts) for k in range(3)])
    try:
        return SG.level_groups(lv, trm.d, trm.counts, bounds)
    except Exception as e:
        print('no assembled pieces in %s: %s' % (lv, e))
        return []


def group_line(lv, gr):
    return 'level:%s;atomic:%d\t%s' % (lv, gr['id'], '\t'.join('%d,%.4f,%.4f,%.4f' % m for m in gr['members']))


def write_groups(cache, glines):
    open(os.path.join(cache, 'groups.txt'), 'w', encoding='utf-8', newline='\n').write(
        '# a whole piece\tits parts: atomic,x,y,z (offset in the whole piece\'s mesh space)\n' + '\n'.join(glines) + '\n')


def main(a):
    groups_only = '--groups' in a
    a = [x for x in a if x != '--groups']
    if len(a) < 2:
        print(__doc__)
        return 2
    cache = a[1]
    os.makedirs(cache, exist_ok=True)
    prog = Progress(cache)
    try:
        game = Game(a[0])
    except SystemExit as e:
        prog('error\t%s' % e, 0, 0, final=True)
        print(e)
        return 1
    if groups_only:                                         # (groups.txt only)
        glines = []
        for li, lv in enumerate(RACES):
            p = 'gcn/levels/%s/%s.trm' % (lv, lv)
            if not game.has(p):
                continue
            prog('Whole pieces: %s' % NICE[lv], li, len(RACES))
            try:
                trm = T.Trm(game.get(p))
                atoms = TG.model_meshes(trm)
            except Exception as e:
                print('skipped level %s: %s' % (lv, e))
                continue
            glines += [group_line(lv, gr) for gr in level_groups_of(lv, trm, atoms)]
        write_groups(cache, glines)
        prog('done', len(glines), len(glines), final=True)
        print('%d whole pieces in %s' % (len(glines), cache))
        return 0
    for sub in ('meshes', 'thumbs', 'tex'):
        os.makedirs(os.path.join(cache, sub), exist_ok=True)
    open(os.path.join(cache, 'source.txt'), 'w').write('%s\n%s\n' % (game.disc, game.port_id))
    item_odds(game, cache)
    materials(game, cache)
    texs = Textures(game, cache)
    for n in HOUSE_TEX:                                     # (the editor draws houses with them: "Show the real models")
        texs.find(n, ['r04_suburbs'])
    for lv, n in look_textures():                           # (and the roads' looks: tools/themes.json)
        texs.find(n, [lv])
    atmosphere(game, cache, texs)                           # (the stock skies, light and fog: presets, sky preview)
    lines = []
    seen = {}                                               # mesh hash -> the first piece's source
    aliases = []                                            # (a duplicate's source, the kept one's): aliases.txt
    glines = []                                             # (groups.txt)

    def emit(aid, kind, cat, name, parts, source, tex_levels):
        texinfo = {}
        for tex, *_ in parts:
            if tex and tex not in texinfo:
                texinfo[tex] = texs.find(tex, tex_levels)
        mpath, tpath = 'meshes/%s.sncm' % aid, 'thumbs/%s.png' % aid
        write_sncm(os.path.join(cache, mpath), parts, texinfo)
        thumbnail(os.path.join(cache, tpath), parts, texinfo)
        allp = [p for _, pos, _, _, _ in parts for p in pos]
        mn = [min(p[k] for p in allp) for k in range(3)]
        mx = [max(p[k] for p in allp) for k in range(3)]
        ntri = sum(len(t) for *_, t in parts)
        lines.append('\t'.join([aid, kind, cat, name, mpath, tpath, source, str(ntri),
                                ' '.join('%.2f' % v for v in mn + mx)]))

    # the textures' scroll lines (the editor's water / lava "Preview flow"): level, texture, u, v per second
    uv = []
    for lv in RACES:
        p = 'common/levels/%s/%s.uvanim' % (lv, lv)
        if game.has(p):
            for ln in game.get(p).decode('latin1').splitlines():
                f = ln.split()
                if len(f) >= 4 and f[1] == 'scroll':
                    uv.append('%s\t%s\t%s\t%s' % (lv, f[0], f[2], f[3]))
    open(os.path.join(cache, 'uvanim.txt'), 'w').write('\n'.join(uv) + '\n')

    # entity models
    models = entity_models(game)
    keys = sorted(models)
    for k, key in enumerate(keys):
        prog('Entity models', k, len(keys))
        name, cat, home, classes = models[key]
        path = 'gcn/models/%s' % key
        if not game.has(path):
            continue
        try:
            trm = T.Trm(game.get(path))
            parts = []
            W, f = None, 1.0
            meshes = list(TG.model_meshes(trm))
            posed = None
            if (cat == 'Movers' or key == 'animswitchlever') and trm.clips:
                posed = T.ref_pose(trm, trm.clips[0], 0.0)
            for ai, tbone, mesh, sk, tex in meshes:
                if key in TEMPLATE_MODELS and tex in ('White', 'glow'):   # (the item barrel's / potion's light rays: effects)
                    continue
                if sk is None and tbone is not None and posed is not None:   # a mover's / lever's parts: in their bones' space,
                    if tbone < len(posed):                       #  posed as its clip's first frame (shut; the trapdoor
                        R, P = posed[tbone]                      #  centred on its middle, as its collision: user 2026-12-09,
                        mesh = dict(mesh, arrays=dict(mesh['arrays']))   # "Objects from Moving parts and levers category
                        mesh['arrays'][9] = [tuple(x + y for x, y in zip(T._vm(list(p), R), P)) for p in mesh['arrays'][9]]   # don't show their in-game look")
                elif sk is None and tbone is not None:          # a rigid part on a bone (the giant frog's eyes; user
                    if W is None:                                #  2026-12-09: "Frog has an extra model inside of it in
                        W = T._pose(trm, T._rig(trm), {}, 0.0)   #  editor"): stored round the origin, in its bone's space -
                        f = skin_scale(meshes, W)                #  moved to the bone at rest, in the skinned body's units
                    if tbone < len(W):                           #  (the frog's bones are 8 x its body's mesh)
                        ps = mesh['arrays'][9]
                        c = [sum(p[k] for p in ps) / len(ps) for k in range(3)] if ps else [0.0, 0.0, 0.0]
                        R, P = W[tbone]
                        if sum(x * x for x in c) < min(2.25, sum((c[k] - P[k]) ** 2 for k in range(3))):   # (small, at the origin: eyes)
                            mesh = dict(mesh, arrays=dict(mesh['arrays']))
                            mesh['arrays'][9] = [tuple((x + y) / f for x, y in zip(T._vm(list(p), R), P)) for p in ps]
                parts += mesh_parts(mesh, mesh.get('texs') or [tex])
        except Exception as e:                                   # (a model this reader does not know yet)
            print('skipped %s: %s' % (key, e))
            continue
        if not parts:
            continue
        emit('m_' + safe(os.path.splitext(key)[0]), 'entity_model', cat, name, parts,
             'model:models|%s;classes:%s' % (name + '.trm', ','.join(sorted(classes))), [home] + [r for r in RACES if r != home])

    # scenery atomics
    for li, lv in enumerate(RACES):
        p = 'gcn/levels/%s/%s.trm' % (lv, lv)
        if not game.has(p):
            continue
        prog('Scenery: %s' % NICE[lv], li, len(RACES))
        try:
            trm = T.Trm(game.get(p))
            atoms = TG.model_meshes(trm)
        except Exception as e:
            print('skipped level %s: %s' % (lv, e))
            continue
        for ai, tbone, mesh, sk, tex in atoms:
            parts = mesh_parts(mesh, mesh.get('texs') or [tex])
            allp = [q for _, pos, _, _, _ in parts for q in pos]
            if len(allp) < 3:
                continue
            mn = [min(q[k] for q in allp) for k in range(3)]
            mx = [max(q[k] for q in allp) for k in range(3)]
            diag = sum((b - a) ** 2 for a, b in zip(mn, mx)) ** 0.5
            if diag > SCENERY_MAX:
                continue
            h = hashlib.sha1(repr([(t, pos, tris) for t, pos, _, _, tris in parts]).encode()).hexdigest()
            if h in seen:
                aliases.append('level:%s;atomic:%d\t%s' % (lv, ai, seen[h]))
                continue
            seen[h] = 'level:%s;atomic:%d' % (lv, ai)
            first = next((t for t, *_ in parts if t), 'piece')
            emit('s_%s_%03d' % (lv[:3], ai), 'scenery', 'Scenery: %s' % NICE[lv], '%s %d' % (first, ai), parts,
                 'level:%s;atomic:%d' % (lv, ai), [lv])
        # assembled pieces (the boot house, the pipe loop, whole trees ...): one asset each, its pieces merged
        by_ai = {ai: (mesh, tex) for ai, tbone, mesh, sk, tex in atoms}
        groups = level_groups_of(lv, trm, atoms)
        glines += [group_line(lv, gr) for gr in groups]
        for gr in groups:
            parts, uses = [], {}
            for ai, ox, oy, oz in gr['members']:
                mesh, tex = by_ai[ai]
                for t, pos, uv, col, tris in mesh_parts(mesh, mesh.get('texs') or [tex]):
                    parts.append((t, [(p[0] + ox, p[1] + oy, p[2] + oz) for p in pos], uv, col, tris))
                    if t:
                        uses[t] = uses.get(t, 0) + len(tris)
            if not parts:
                continue
            first = max(uses, key=lambda t: uses[t]) if uses else 'piece'
            emit('s_%s_g%05d' % (lv[:3], gr['id']), 'scenery', 'Scenery: %s' % NICE[lv],
                 '%s (whole, %d parts)' % (first, len(gr['members'])), parts, 'level:%s;atomic:%d' % (lv, gr['id']), [lv])
    open(os.path.join(cache, 'assets.txt'), 'w', encoding='utf-8', newline='\n').write(
        '# id\tkind\tcategory\tname\tmesh\tthumbnail\tsource\ttriangles\tbbox\n' + '\n'.join(lines) + '\n')
    open(os.path.join(cache, 'aliases.txt'), 'w', encoding='utf-8', newline='\n').write(
        '# a duplicate piece\tthe listed piece with the same mesh\n' + '\n'.join(aliases) + '\n')
    write_groups(cache, glines)
    prog('done', len(lines), len(lines), final=True)
    print('%d assets in %s' % (len(lines), cache))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
