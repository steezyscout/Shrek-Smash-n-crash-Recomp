"""SnC Track Editor's exporter (LEVEL_EDITOR_PLAN.md section 5): an editor project -> a track pack folder that the
port loads from mods/ (track.json + the level files as deltas against the stock Suburbs files, or raw).

  python tools/trackbuild.py <project.json> <game folder> <out pack folder> [--fast] [--colcheck <file>] [--budget <file>]
                             [--memo <folder>]

The game folder is the player's imported game (a PC port's game/, or its parent): read only. Phase 1 builds what
shrek_collision_tools/devtools/testtrack.py builds for Custom Circuit, from the project's roads (tools/trackroads.py):
  - every road (its own width) with grass verges, 5-high walls facing the road, joints and crossings where roads meet
    (walls cut at the other road, verges flattened, heights eased), bridges over lower parts, a wall across dead
    ends; a catch plane 25 below the lowest point;
  - the level model with baked light, the terrain around the roads and the houses / props (devtools/trackworld.py,
    trackdeco.py) unless the project says scenery: false;
  - the entities of Suburbs' slot moved along the race route: start (finish gate, grid, start flags, intro), the two
    other checkpoints (moved off parts a branch goes round), the podium (on the floor there, else at the finish line), rows of item boxes, the
    respawn trigger over the catch plane;
  - a racing line (.path) for the AI and respawn: the race route, and a branch for each road whose two ends join it.
--fast (the editor's Test): sun light without shadows (no shadow rays: most of the time), and no intro fly-through
(the level's LevelLoaded starts the start flags directly), so a test is driving sooner.
--colcheck <file>: the level's collision (.wcol) as built, also written to that file (the editor's collision view reads it;
the pack may hold it as a delta).
--budget <file>: the level's sizes and counts as the game loads them (level_budget), as JSON (the editor's budget meter),
with the race's pieces as built (level_verify: grid, checkpoints, racing line, respawn boxes; the editor's checks list).
--memo <folder> (the editor's Test): answers that are the same from one run to the next are kept in that folder
(rwgeom.strips_keep: the meshes' triangle strips); the pack is the same with or without it.
Packs never carry game data: contentpack.store makes deltas against the stock files and refuses raw copies.

Project (JSON, written by the editor):
  {"format": 1, "name": "...", "id": "...", "laps": 3, "scenery": true,
   "roads": [{"closed": true, "race": true, "width": 18, "points": [{"x": .., "y": .., "z": .., "width": 18, "bank": 0}, ...]},
             {"closed": false, "width": 12, "points": [...]}, ...],
   "rooms": [{"x": .., "y": .., "z": .., "radius": 60, "sides": 24 | 8}, ...],
   "hazards": [{"kind": "pit" | "spin", "x": .., "y": .., "z": .., "radius": 8}, ...],
   "zones": [{"kind": "respawn" | "lava" | "water", "x", "y" (its top / surface), "z", "w", "d" (half sizes), "yaw",
              "shape": "box" | "round", "depth", "deep" (water), "look" (a theme)}, ...]   (trackroads.Zone),
   "auto_items": true, "objects": [{"type": "item" | "potion" | "row" | "boost" | "launch" | "breakable", "x", "z",
               "yaw", ...}, ...]}   (object_entities)
"terrain": [{"kind": "hill" | "plateau" | "ridge" | "valley" | "crater" | "terraces", "x", "z", "yaw", "width",
  "length", "height", "top", "steps", "ground"}]: the Ground tool's terrain shapes (terrain_shapes).
"route_on_ground": true (a track without a road loop, ground placed by hand): the race line follows the ground
  (route_heights).
"ground_smooth": true: the ground is lit smoothly - each corner by the mean slope round it, not each square by its
  own (trackworld.SMOOTH / smooth_normals, trackbake refine with a normal per corner).
"ground_road_level": true (ground placed by hand): it is made level with the nearest roads, not rising or
  falling to the natural ground's height away from them (trackworld.ROAD_LEVEL; the editor's new tracks have it).
"racing_line": [{"x", "y", "z"}, ...] (a track without a road loop; 3 or more points): the racing line drawn by
  hand, a closed line through the points in their order, in place of the one through the finish line and the
  checkpoints (auto_route, hand_line).
A point may have "jump": "ramp" | "launch" (no road from it to the next point).
The race route is the closed road marked "race" (else the first closed one); width is the half width (6..40).
Coordinates are game space (x, height, z); the files' own mirroring is the builders' business.
"""
import json
import math
import os
import re
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))
DEV = os.path.abspath(os.path.join(HERE, '..', '..', 'shrek_collision_tools', 'devtools'))
if not os.path.isdir(DEV):                                # (the public repository / the editor download)
    DEV = os.path.abspath(os.path.join(HERE, '..', 'devtools'))
sys.path.insert(0, DEV)
sys.path.insert(0, HERE)
import contentpack as C      # noqa: E402
import scenegroups as SG     # noqa: E402

SUBURBS = 'r04_suburbs'
MAX_LEVEL_NAME = 24          # the model's own name field holds 'levels|<name>/<name>.trm' in 64 bytes


def level_paths(lid):
    return {'ent': 'common/levels/%s/%s.ent' % (lid, lid), 'path': 'common/levels/%s/%s.path' % (lid, lid),
            'wcol': 'common/levels/%s/%s.wcol' % (lid, lid), 'uvanim': 'common/levels/%s/%s.uvanim' % (lid, lid),
            'trm': 'gcn/levels/%s/%s.trm' % (lid, lid), 'tex': 'gcn/textures/%s/%s.tex' % (lid, lid)}


def open_game(folder):
    """The read-only game (snc_pc/tools/packbuild.GameFolder: game.txt + Packfile.dat). Loaded by file name: the
    devtools have a packbuild module of their own that may already be imported."""
    import importlib.util
    spec = importlib.util.spec_from_file_location('snc_port_packbuild', os.path.join(HERE, 'packbuild.py'))
    pb = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pb)
    g = folder if os.path.exists(os.path.join(folder, 'game.txt')) else os.path.join(folder, 'game')
    return pb.GameFolder(g)


def level_name_of(project):
    """R_<id>: a level name of letters, digits and _ (the game loads common/levels/<name>/...), unique per project."""
    raw = project.get('id') or project.get('name') or 'track'
    ident = re.sub(r'[^A-Za-z0-9]', '', raw)[:MAX_LEVEL_NAME - 2] or 'Track'
    return 'R_' + ident


AUTO_ROUTE_WIDTH = 24.0    # (a track without a loop: auto_route) the racing line's half width for the drivable ground
PODIUM_HALF = 10.0        # the podium's floor: this far out from its middle on all four sides (its losers stand ~8 out)
PODIUM_REACH = 40.0       # a floor this far above / below the podium's spot (the start's road height) counts
_PODIUM = {}              # the race route's frames, as testtrack.build used them (its pad_quads call)
AUTO_ROUTE_RADIUS = 150.0  # its circle's radius when only the finish line (or nothing) says where it goes


def hand_line(project):
    """The racing line drawn by hand (project "racing_line": 3 or more points, in the order racers drive them), as
    [(x, y, z)]; None without one."""
    P = [(float(p.get('x', 0)), float(p.get('y', 0)), float(p.get('z', 0)))
         for p in project.get('racing_line') or [] if isinstance(p, dict)]
    return P if len(P) >= 3 else None


def auto_route(project):
    """A track without a road joined into a loop: the race route is no road ("ghost": nothing is built for it, the
    ground stays as it is and is driven on), only the line the game needs for the start grid, the checkpoints and the
    AI's racing line: through the placed finish line and checkpoints in their order; with the finish line alone a
    circle through it (leaving the way it faces); with nothing placed a circle round the middle of what is on the
    track. Its '_index' is one past the project's roads. A racing line drawn by hand (hand_line) takes the place of
    all of those: the line goes through its points, and the finish line and the checkpoints are taken where they
    stand ('_hand': True)."""
    objs = project.get('objects') or []
    marks = [o for o in objs if o.get('type') == 'finish'][:1] + [o for o in objs if o.get('type') == 'checkpoint']
    P = [(float(o.get('x', 0)), float(o.get('y', 0)), float(o.get('z', 0))) for o in marks]
    hand = hand_line(project)
    if hand:
        P = hand
    elif len(P) == 2:                                 # finish and one checkpoint: out one side, back the other
        (ax, ay, az), (bx, by, bz) = P
        d = math.hypot(bx - ax, bz - az) or 1.0
        nx, nz = -(bz - az) / d, (bx - ax) / d
        o = max(40.0, d / 3)
        mx, mz, my = (ax + bx) / 2, (az + bz) / 2, (ay + by) / 2
        P = [P[0], (mx + nx * o, my, mz + nz * o), P[1], (mx - nx * o, my, mz - nz * o)]
    elif len(P) < 2:
        R = AUTO_ROUTE_RADIUS
        if P:                                         # the finish line: a circle leaving it the way it faces
            x0, y0, z0 = P[0]
            a = math.radians(float(marks[0].get('yaw', 0)))
            fx, fz = math.sin(a), math.cos(a)
            cx, cz = x0 + fz * R, z0 - fx * R         # (the centre to its side)
            ux, uz = x0 - cx, z0 - cz
        else:                                         # nothing placed: round the middle of the track's content
            xs = [float(p['x']) for r in project.get('roads') or [] for p in r.get('points', [])]
            zs = [float(p['z']) for r in project.get('roads') or [] for p in r.get('points', [])]
            xs += [float(o.get('x', 0)) for o in objs]
            zs += [float(o.get('z', 0)) for o in objs]
            cx = (max(xs) + min(xs)) / 2 if xs else 0.0
            cz = (max(zs) + min(zs)) / 2 if zs else 0.0
            y0, ux, uz, fx, fz = 0.0, -R, 0.0, 0.0, 1.0
        # p(t) = c + cos t * u + sin t * R f: through the finish at t = 0, going its way
        P = [(cx + math.cos(t) * ux + math.sin(t) * R * fx, y0, cz + math.cos(t) * uz + math.sin(t) * R * fz)
             for t in (2 * math.pi * k / 8 for k in range(8))]
    # "route_on_ground" (ground placed by hand): the line follows the ground as shaped; it does not shape it
    spec = {'points': [{'x': x, 'y': y, 'z': z} for x, y, z in P], 'closed': True, 'race': True, 'ghost': True,
            'width': AUTO_ROUTE_WIDTH, '_index': len(project.get('roads') or []), '_auto': True,
            'on_ground': bool(project.get('route_on_ground')) and project.get('ground_auto', True) is False}
    if hand:
        spec['_hand'] = True
    return spec


SPLIT_INDEX = 1000     # a racing-line split's '_index' (its log line: "split N")


def split_specs(project):
    """The racing line's splits drawn by hand (project "racing_splits": [{"points": [{x, y, z}, ...], "odds": 0..100}],
    the AI tool; UX 13, user 2026-12-08: "split the racing line and on points where the Y type of a split happens ...
    set the chances on which way the Bot goes"): each one a branch of the racing line that is no road (a ghost as
    auto_route's: nothing is built, it follows the ground), from its first point (on the race route: the fork) to its
    last (the merge; trackroads.Network.attach_split); the AI takes it "odds" %% of the time (ai_branch_odds)."""
    out = []
    for k, s in enumerate(project.get('racing_splits') or []):
        if not isinstance(s, dict):
            continue
        pts = [p for p in s.get('points') or [] if isinstance(p, dict)]
        if len(pts) < 2:                              # (two: straight from the split to where it joins)
            continue
        o = s.get('odds', 40)                         # ("length" or under 0: as its length says)
        odds = 'length' if o == 'length' or (isinstance(o, (int, float)) and o < 0) else max(0, min(100, int(round(float(o)))))
        out.append({'points': [{'x': float(p.get('x', 0)), 'y': float(p.get('y', 0)), 'z': float(p.get('z', 0))} for p in pts],
                    'closed': False, 'ghost': True, 'on_ground': True, 'width': AUTO_ROUTE_WIDTH, 'ai': str(odds),
                    '_index': SPLIT_INDEX + k, '_split': k})
    return out


def road_specs(project):
    """The project's roads, the race route first (the road marked "race", else the first closed one; two points
    make a loop: trackroads.oval_points), then the others in the project's order. Each spec keeps its index in the
    project as '_index'. No loop: the race route is no road (auto_route) and leads."""
    roads = [dict(r, _index=k) for k, r in enumerate(project.get('roads') or []) if len(r.get('points', [])) >= 2]
    loops = [r for r in roads if r.get('closed')]
    race = [r for r in loops if r.get('race')] or loops
    if not race:
        return [auto_route(project)] + roads + split_specs(project)
    first = race[0]
    return [first] + [r for r in roads if r is not first] + split_specs(project)


def menu_pictures(folder, net, fast, picture=None):
    """The track menu's two pictures (the patcher frames them): a top-down drawing of the roads on grass, seen as the
    race shows the track (game x to the left: game space is the race mirrored; the editor's map view the same); or
    the project's own picture ("menu_image": the editor's "Use this view as the track's picture"), cut to the shape."""
    from PIL import Image, ImageDraw
    if picture:
        try:
            from PIL import ImageOps
            src = Image.open(picture).convert('RGB')
            out = {}
            for key, (w, h, grey) in (('on', (112, 96, False)), ('off', (96, 82, True))):
                img = ImageOps.fit(src, (w, h), Image.LANCZOS)
                if grey:
                    img = img.convert('L').convert('RGB')
                img.save(os.path.join(folder, 'menu_%s.png' % key))
                out[key] = 'menu_%s.png' % key
            return out
        except OSError as e:
            print('menu picture %s: %s; the roads drawn instead' % (picture, e))
    xs = [p[0] for a in net.all_roads for p in a.c]       # (a race route that is no road: framed, drawn thin)
    zs = [p[2] for a in net.all_roads for p in a.c]
    out = {}
    for key, (w, h, grey) in (('on', (112, 96, False)), ('off', (96, 82, True))):
        S = 4
        img = Image.new('RGB', (w * S, h * S), (92, 140, 64))
        d = ImageDraw.Draw(img)
        span = max(max(xs) - min(xs), max(zs) - min(zs)) or 1.0
        sc = 0.86 * min(w, h) * S / span
        cx, cz = (max(xs) + min(xs)) / 2, (max(zs) + min(zs)) / 2
        for rm in net.rooms:
            d.polygon([(w * S / 2 - (p[0] - cx) * sc, h * S / 2 + (p[1] - cz) * sc) for p in rm.poly], fill=(70, 70, 76))
        for a in sorted(net.all_roads, key=lambda r: -r.order):
            pts = [(w * S / 2 - (p[0] - cx) * sc, h * S / 2 + (p[2] - cz) * sc) for p in a.c]
            if a.closed:
                pts = pts + pts[:1]
            if not a.ghost:
                d.line(pts, fill=(70, 70, 76), width=max(3, int(2 * a.road * sc)), joint='curve')
            d.line(pts, fill=(230, 230, 230), width=max(1, int(2 * S / 2)), joint='curve')
        img = img.resize((w, h), Image.LANCZOS)
        if grey:
            img = img.convert('L').convert('RGB')
        name = 'menu_%s.png' % key
        img.save(os.path.join(folder, name))
        out[key] = name
    return out


AI_PLAN_LEAD = 250.0      # no checkpoint this far before a fork (the AI plans its way at a checkpoint: RE-E7)
AI_MERGE_PAST = 60.0      # a checkpoint moved off a branch goes this far past the merge


def gate_fractions(TT, spans, log, lap=None):
    """Start and checkpoints (testtrack.NEW_AT lap fractions) moved off the parts of the race route that a branch
    goes round (a racer taking the branch would miss them and the lap would not count), and off the stretch just
    before a fork: the AI plans its way to the next checkpoint when it passes one (RE-E7: 0x8016CC00, an A* over the
    racing line, one section a frame), so the checkpoint before a fork must leave it time to plan, and the next one
    must lie after the merge or the plan never takes the branch. Moved after the merge (else the nearest free place
    that keeps the gates in order)."""
    lead = AI_PLAN_LEAD / lap if lap else 0.0
    after = AI_MERGE_PAST / lap if lap else 0.03
    def span_of(f):
        for s, e in spans:
            rel = (f - s + lead) % 1.0
            if rel <= (e - s) % 1.0 + lead + 0.015 or rel >= 1.0 - 0.015:
                return s, e
        return None
    def inside(f):
        return span_of(f) is not None
    base = (('start', 0.08), ('cp2', 0.08 + 1 / 3), ('cp3', 0.08 + 2 / 3))
    out = {}
    for key, f in base:
        g = f
        if inside(f):
            g = None
            h = f
            for _ in range(len(spans) + 1):          # past the merge (and past any span that starts right there)
                sp = span_of(h)
                if sp is None:
                    g = h
                    break
                h = (sp[1] + after) % 1.0
            prev = out[base[len(out) - 1][0]] if out else None
            if g is not None and prev is not None and ((g - prev) % 1.0 < 0.04 or (g - prev) % 1.0 > (f - prev) % 1.0 + 0.30):
                g = None                             # (it would pass the next gate or crowd the last one)
            if g is None:
                g = f
                for k in range(1, 200):
                    for sg in (1, -1):
                        if not inside((f + sg * k * 0.005) % 1.0):
                            g = (f + sg * k * 0.005) % 1.0
                            break
                    if g != f:
                        break
            log('%s moved from %.0f %% to %.0f %% of the lap (a branch goes round it)' % (key, f * 100, g * 100))
        out[key] = g
    TT.NEW_AT = out


CHECKPOINT_WIDTH = 60.0    # a placed checkpoint's default width (its trigger box across the way it faces)
CHECKPOINT_HIGH = 30.0     # its trigger box's height


def finish_fraction(objects, race):
    """The placed finish line (object "finish", the first one): the lap fraction of the race route's sample nearest
    to it (the start grid and the finish stay on the route, facing along it); None without one."""
    f = next((o for o in objects if o.get('type') == 'finish'), None)
    if f is None or not race.c:
        return None
    x, z = float(f.get('x', 0)), float(f.get('z', 0))
    i = min(range(len(race.c)), key=lambda k: (race.c[k][0] - x) ** 2 + (race.c[k][2] - z) ** 2)
    return (race.arc[i] / race.length) % 1.0 if race.length else 0.0


def user_checkpoints(ent, objects, net, log):
    """Placed checkpoints (objects "checkpoint", in the project's order: the race takes them in that order after the
    finish line): each an EntityCheckPoint and its EntityAreaTrigger (as the stock ones: Enter -> the checkpoint's
    Trigger), "width" across the way it faces ("yaw"), CHECKPOINT_HIGH high from its foot. They replace the two
    automatic ones (Checkpoint_Checkpoint2 / Checkpoint_Checkpoint and their triggers); the chain runs finish ->
    the first -> ... -> the last -> finish, and the level's first checkpoint is the first placed one. None placed:
    the file as it was."""
    cps = [o for o in objects if o.get('type') == 'checkpoint']
    if not cps:
        return ent
    T, N = '\t', '\n'
    F = (-1.0, 1.0, 1.0)
    text = ent.decode('latin1')
    for nm, cls in (('Checkpoint_Checkpoint2', 'EntityCheckPoint'), ('Checkpoint_Checkpoint', 'EntityCheckPoint'),
                    ('AREATRIGGER_AREATRIGGER3', 'EntityAreaTrigger'), ('AREATRIGGER_AREATRIGGER1', 'EntityAreaTrigger')):
        text, n = re.subn(r'\n\t%s \|_ENTITIES\|%s\n\t\{.*?\n\t\}' % (cls, nm), '', text, count=1, flags=re.S)
        if n != 1:
            raise SystemExit('checkpoints: %s not in the level' % nm)
        text = re.sub(r'\n[^\n]*\|_ENTITIES\|%s [^\n]*(?=\n)' % nm, '', text)   # (its connections)
    blocks, conns = [], []
    names = ['Checkpoint_SNCK%d' % i for i in range(len(cps))]
    for i, o in enumerate(cps):
        x, z = float(o.get('x', 0)), float(o.get('z', 0))
        y = float(o['y']) if 'y' in o else object_height(net, x, z)
        a = math.radians(float(o.get('yaw', 0)))
        fx, fz = math.sin(a), math.cos(a)
        R = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]
        rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] for c in range(3)) for r in range(3)]
        w = max(4.0, float(o.get('width', CHECKPOINT_WIDTH)))
        hh = max(4.0, min(400.0, float(o.get('height', CHECKPOINT_HIGH))))   # (its height: the editor's, user 2026-12-08)
        blocks.append(T + 'EntityAreaTrigger |_ENTITIES|AreaTrigger_SNCK%d' % i + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
                      ''.join(T * 3 + r + N for r in rows) + T * 3 + '%.6f %.6f %.6f 1.000000' % (-x, y + hh / 2 - 2.0, z) + N +
                      T * 2 + '}' + N + T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f 2.500000 0' % (w / 2, hh / 2) + N + T + '}' + N)
        blocks.append(T + 'EntityCheckPoint |_ENTITIES|' + names[i] + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
                      T * 3 + '1.000000 0.000000 0.000000 0.000000' + N + T * 3 + '0.000000 1.000000 0.000000 0.000000' + N +
                      T * 3 + '0.000000 0.000000 1.000000 0.000000' + N + T * 3 + '%.6f %.6f %.6f 1.000000' % (-x, y, z) + N + T * 2 + '}' + N +
                      T * 2 + 'Entity m_pNextCheckPoint = |_ENTITIES|' + (names[i + 1] if i + 1 < len(cps) else 'Checkpoint_Checkpoint1') + N + T + '}' + N)
        conns.append(T + '|_ENTITIES|AreaTrigger_SNCK%d EntityAreaTrigger_Output_Enter |_ENTITIES|%s EntityCheckPoint_Input_Trigger' % (i, names[i]) + N)
        log('checkpoint %d at (%.0f, %.0f, %.0f), facing %.0f, %.0f wide, %.0f high' % (i + 1, x, y, z, float(o.get('yaw', 0)), w, hh))
    # the finish line's next, and the level's first: the first placed checkpoint
    text, n = re.subn(r'(EntityCheckPoint \|_ENTITIES\|Checkpoint_Checkpoint1\n\t\{.*?Entity m_pNextCheckPoint = \|_ENTITIES\|)\S+',
                      lambda m: m.group(1) + names[0], text, count=1, flags=re.S)
    text, n2 = re.subn(r'(Entity m_pFirstCheckPoint = \|_ENTITIES\|)\S+', lambda m: m.group(1) + names[0], text, count=1)
    if n != 1 or n2 != 1:
        raise SystemExit('checkpoints: the finish line or the level\'s first checkpoint not found')
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    close = text.rfind('}')                         # CONNECTIONS' closing brace (the file's last)
    text = text[:close] + ''.join(conns) + text[close:]
    log('checkpoints: %d placed (finish -> %s -> finish)' % (len(cps), ' -> '.join(str(k + 1) for k in range(len(cps)))))
    return text.encode('latin1')


SPLIT_CP_CLEAR = 14.0      # a skipped checkpoint's trigger on a split: this clear of the race route beside it
SPLIT_CP_WIDTH = 60.0      # ... at most this wide, and this high from 6 under the split
SPLIT_CP_HEIGHT = 60.0


def split_checkpoints(ent, objects, net, log):
    """The checkpoints a racing-line split goes round, on the split too (2026-12-26, user: "why are the bots refusing to
    take the split route ... it skips a checkpoint on the track but I am fine with it": a racer that took it kept the
    skipped checkpoint as its next one and its laps never counted). For each split the computer racers take, each
    checkpoint on the part of the race route it goes round gets a second trigger (EntityAreaTrigger, Enter -> the
    same checkpoint's Trigger) across the split, in their order, where the split is clear of the race route. The
    checkpoint only counts for a racer whose next one it is (0x8001126C), so the two triggers do not disturb each
    other. A finish line on that part is left alone (the lap ends there)."""
    race = net.race
    n = race.n
    text = ent.decode('latin1')
    near = lambda x, z: min(range(n), key=lambda k: (race.c[k][0] - x) ** 2 + (race.c[k][2] - z) ** 2)
    cps = [(near(float(o.get('x', 0)), float(o.get('z', 0))), 'Checkpoint_SNCK%d' % i, 'checkpoint %d' % (i + 1))
           for i, o in enumerate(o for o in objects if o.get('type') == 'checkpoint')]
    if not cps:                                                  # (the two automatic ones: testtrack.GATE_ENTITIES)
        TT = sys.modules['testtrack']
        cps = [(int(round(TT.NEW_AT[k] * n)) % n, nm, 'checkpoint %d' % (i + 1))
               for i, (k, nm) in enumerate((('cp2', 'Checkpoint_Checkpoint2'), ('cp3', 'Checkpoint_Checkpoint')))]
    T, N = '\t', '\n'
    F = (-1.0, 1.0, 1.0)
    blocks, conns = [], []
    for a, rev, s, e in net.branches():
        if getattr(a, 'split', None) is None or s[0] is not race or e[0] is not race or a.ai in ('never', '0'):
            continue
        span = (e[1] - s[1]) % n
        got = sorted(((k - s[1]) % n, nm, what) for k, nm, what in cps if 0 < (k - s[1]) % n < span)
        if not got:
            continue
        P = [tuple(c[:3]) for c in a.c][::-1] if rev else [tuple(c[:3]) for c in a.c]
        arc = [0.0]
        for p, q in zip(P, P[1:]):
            arc.append(arc[-1] + math.dist(p, q))
        def clear(p):                                            # how far from the race route (its height counts double)
            return min(math.sqrt((c[0] - p[0]) ** 2 + (c[2] - p[2]) ** 2 + 4 * (c[1] - p[1]) ** 2) for c in race.c)
        ok = [(k, clear(P[k])) for k in range(1, len(P) - 1) if 0.2 * arc[-1] <= arc[k] <= 0.92 * arc[-1]]
        ok = [t for t in ok if t[1] >= SPLIT_CP_CLEAR] or ok
        if len(ok) < len(got) or (len(got) > 1 and arc[ok[-1][0]] - arc[ok[0][0]] < 8.0 * (len(got) - 1)):
            log('racing line split %d: too short for the checkpoints it goes round (its racers miss them)' % (a.split + 1))
            continue
        a0, a1 = arc[ok[0][0]], arc[ok[-1][0]]
        for m, (_, nm, what) in enumerate(got):
            at = a0 + (a1 - a0) * (m + 1) / (len(got) + 1)
            k, d = min(ok, key=lambda t: abs(arc[t[0]] - at))
            p, q0, q1 = P[k], P[max(0, k - 2)], P[min(len(P) - 1, k + 2)]
            fx, fz = q1[0] - q0[0], q1[2] - q0[2]
            L = math.hypot(fx, fz) or 1.0
            fx, fz = fx / L, fz / L
            R = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]
            rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] for c in range(3)) for r in range(3)]
            w = max(20.0, min(SPLIT_CP_WIDTH, 2.0 * (d - 4.0)))
            tn = 'AreaTrigger_SNSP%d_%d' % (a.split, m)
            blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + tn + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
                          ''.join(T * 3 + r + N for r in rows) + T * 3 + '%.6f %.6f %.6f 1.000000' % (-p[0], p[1] - 6.0 + SPLIT_CP_HEIGHT / 2, p[2]) + N +
                          T * 2 + '}' + N + T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f 4.000000 0' % (w / 2, SPLIT_CP_HEIGHT / 2) + N + T + '}' + N)
            conns.append(T + '|_ENTITIES|%s EntityAreaTrigger_Output_Enter |_ENTITIES|%s EntityCheckPoint_Input_Trigger' % (tn, nm) + N)
            log('racing line split %d goes round %s: it counts on the split too, at (%.0f, %.0f, %.0f), %.0f wide' % (a.split + 1, what, *p, w))
    if not blocks:
        return ent
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    close = text.rfind('}')                         # CONNECTIONS' closing brace (the file's last)
    text = text[:close] + ''.join(conns) + text[close:]
    return text.encode('latin1')


def finish_size(ent, objects, log):
    """The finish line's trigger (the stock one, moved to the finish: the box whose Enter triggers Checkpoint_Checkpoint1)
    sized as the editor's finish line says: "width" across, "height" up from where its bottom was (3.26 under the line's
    foot). Only a finish line saved with a "height" (the editor since 2026-12-08); one from before keeps the game's
    90.2 x 42.9, as it had."""
    f = next((o for o in objects if o.get('type') == 'finish'), None)
    if not f or 'height' not in f:
        return ent
    text = ent.decode('latin1')
    m = re.search(r'\|_ENTITIES\|(\S+) EntityAreaTrigger_Output_Enter \|_ENTITIES\|Checkpoint_Checkpoint1 EntityCheckPoint_Input_Trigger', text)
    if not m:
        log('finish line: its trigger not found, the game\'s size kept')
        return ent
    name = m.group(1)
    b = re.search(r'\n\tEntityAreaTrigger \|_ENTITIES\|%s\n\t\{.*?\n\t\}' % re.escape(name), text, re.S)
    if not b:
        log('finish line: its trigger not found, the game\'s size kept')
        return ent
    block = b.group(0)
    tm = re.search(r'(Transform\s*\{\s*(?:\S+\s+){13})(\S+)', block)
    em = re.search(r'm_v4Extent = (\S+) (\S+) (\S+) (\S+)', block)
    if not tm or not em:
        return ent
    w = max(4.0, min(1000.0, float(f.get('width', 90.2))))
    h = max(4.0, min(400.0, float(f['height'])))
    if abs(w - 2 * float(em.group(1))) < 0.1 and abs(h - 2 * float(em.group(2))) < 0.1:
        return ent                                                   # (the game's size, as saved to 0.1: the file as it was)
    cy = float(tm.group(2)) - float(em.group(2)) + h / 2           # (its bottom where it was)
    nb = block[:tm.start(2)] + '%.6f' % cy + block[tm.end(2):]
    em = re.search(r'm_v4Extent = (\S+) (\S+) (\S+) (\S+)', nb)
    nb = nb[:em.start()] + 'm_v4Extent = %.6f %.6f %s %s' % (w / 2, h / 2, em.group(3), em.group(4)) + nb[em.end():]
    log('finish line: its trigger %.0f wide, %.0f high' % (w, h))
    return text.replace(block, nb, 1).encode('latin1')


def test_spawn(ent, project, log):
    """The editor's Test from a spot of the user's choosing (project "test_spawn" {x, y, z, yaw}: only in the test's
    project file): the starting grid moved there, its slots' middle on the spot, facing yaw (as a checkpoint's
    frame: rows right (fz, 0, -fx), up, forward (fx, 0, fz); the .ent stores X negated)."""
    sp = project.get('test_spawn')
    if not sp:
        return ent
    text = ent.decode('latin1')
    m = re.search(r'(EntityStartingGrid \|_ENTITIES\|\S+\n\t\{\n\t\tTransform\n\t\t\{\n)([^}]*)(\t\t\})', text)
    if not m:
        log('test start: no starting grid in the level')
        return ent
    end = text.find('\n\t}', m.end())
    slots = [[float(x) for x in g.group(1).split()]
             for g in re.finditer(r'm_pGridPos\d\s*\{\s*Transform\s*\{\s*([^}]*)\}', text[m.end():end])]
    lx = sum(-v[12] for v in slots) / len(slots) if slots else 0.0     # (the slots' middle, the grid's own frame)
    lz = sum(v[14] for v in slots) / len(slots) if slots else 0.0
    a = math.radians(float(sp.get('yaw', 0)))
    fx, fz = math.sin(a), math.cos(a)
    R = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]
    x = float(sp['x']) - lx * R[0][0] - lz * R[2][0]
    z = float(sp['z']) - lx * R[0][2] - lz * R[2][2]
    y = float(sp.get('y', 0)) + 1.0
    F = (-1.0, 1.0, 1.0)
    rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] for c in range(3)) for r in range(3)]
    rows.append('%.6f %.6f %.6f 1.000000' % (-x, y, z))
    text = text[:m.start(2)] + ''.join('\t\t\t%s\n' % r for r in rows) + text[m.start(3):]
    log('test start: the starting grid at (%.0f, %.0f, %.0f), facing %.0f' % (float(sp['x']), y, float(sp['z']), float(sp.get('yaw', 0))))
    return text.encode('latin1')


def launch_entities(ent, launches, pads=()):
    """The jumps' launch pads: an EntityBoostTrigger (purple: m_pBoostJumpFrame) and its EntityFrame per launch,
    added inside PLACEMENTS (as Dragon's Lair's: an area trigger box, the frame the boost throws the racer at).
    The .ent stores X negated: game rows R -> file rows R[r][c] * F[c] * F[r], F = (-1, 1, 1)."""
    if not launches and not pads:
        return ent
    text = ent.decode('latin1')
    T, N = '\t', '\n'
    ident = [T * 4 + r + N for r in ('1.000000 0.000000 0.000000 0.000000', '0.000000 1.000000 0.000000 0.000000',
                                     '0.000000 0.000000 1.000000 0.000000')]
    blocks = []
    F = (-1.0, 1.0, 1.0)
    items = [(k, p, f, h, aim) for k, (p, f, h, aim) in enumerate(launches)] +             [(100 + k, p, f, h, None) for k, (p, f, h, _) in enumerate(pads)]
    for k, (x, y, z), (fx, fz), half, aim in items:
        R = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]      # x across, y up, z forward (det +1)
        rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] for c in range(3)) for r in range(3)]
        b = (T + 'EntityBoostTrigger |_ENTITIES|BoostTrigger_SNC%d' % k + N + T + '{' + N + T * 2 + 'Transform' + N +
             T * 2 + '{' + N + ''.join(T * 3 + r + N for r in rows) +
             T * 3 + '%.6f %.6f %.6f 1.000000' % (-x, y + 2.0, z) + N + T * 2 + '}' + N +
             T * 2 + 'EntityAreaTrigger m_pAreaTrigger' + N + T * 2 + '{' + N + T * 3 + 'Transform' + N + T * 3 + '{' + N +
             ''.join(ident) + T * 4 + '0.000000 0.000000 0.000000 1.000000' + N + T * 3 + '}' + N +
             T * 3 + 'TSEVec4 m_v4Extent = %.6f 6.000000 4.000000 0' % max(4.0, half) + N + T * 2 + '}' + N +
             (T * 2 + 'Entity m_pBoostJumpFrame = |_ENTITIES|Frame_SNC%d' % k if aim else
              T * 2 + 'fp32 m_fBoostSpeedKmH = 250.000000') + N + T + '}' + N)
        if not aim:                                   # a blue speed pad (as Dragon's Lair's BoostTrigger3)
            blocks.append(b)
            continue
        f = (T + 'EntityFrame |_ENTITIES|Frame_SNC%d' % k + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
             ''.join(r[1:] for r in ident) + T * 3 + '%.6f %.6f %.6f 1.000000' % (-aim[0], aim[1], aim[2]) + N +
             T * 2 + '}' + N + T + '}' + N)
        blocks += [b, f]
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    return text.encode('latin1')


def hazard_entities(ent, hazards):
    """Hazards' triggers: a pit gets an EntityAreaTrigger PIT_TRIGGER below the road, wired Enter -> the level's
    RespawnPlayer (as Suburbs' catch-plane trigger); a spin patch an EntitySpinoutTrigger (as Dragon's Lair's on the
    knight statue's hammer, standing still here). The .ent stores X negated."""
    if not hazards:
        return ent
    import trackroads as TR
    text = ent.decode('latin1')
    T, N = '\t', '\n'
    ident = ''.join(T * 4 + r + N for r in ('1.000000 0.000000 0.000000 0.000000', '0.000000 1.000000 0.000000 0.000000',
                                            '0.000000 0.000000 1.000000 0.000000'))
    blocks, conns = [], []
    for hz in hazards:
        if hz.kind == 'pit':
            nm = 'AreaTrigger_SNCPIT%d' % hz.k
            # (its outline's box; a bottom of its own higher up than PIT_TRIGGER: just over the bottom, so racers
            # respawn as they reach it - pitshape, UX 13)
            xs, zs = [p[0] for p in hz.pts] or [hz.x - hz.r, hz.x + hz.r], [p[1] for p in hz.pts] or [hz.z - hz.r, hz.z + hz.r]
            cx, cz, ex, ez = (min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2, (max(xs) - min(xs)) / 2, (max(zs) - min(zs)) / 2
            below = TR.PIT_TRIGGER
            if hz.pit and hz.pit['bottom']:
                below = max(4.0, min(below, hz.pit['bottom_depth'] - 1.0))
            blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + nm + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
                          ''.join(r[1:] for r in ident.splitlines(True)) +
                          T * 3 + '%.6f %.6f %.6f 1.000000' % (-cx, hz.y - below, cz) + N + T * 2 + '}' + N +
                          T * 2 + 'TSEVec4 m_v4Extent = %.6f 3.000000 %.6f 0' % (ex, ez) + N + T + '}' + N)
            conns.append(T + '|_ENTITIES|' + nm + ' EntityAreaTrigger_Output_Enter |_ENTITIES|RespawnPlayer_RespawnPlayer '
                         'EntityRespawnPlayer_Input_Respawn' + N)
        else:
            nm = 'SpinoutTrigger_SNC%d' % hz.k
            blocks.append(T + 'EntitySpinoutTrigger |_ENTITIES|' + nm + N + T + '{' + N + T * 2 + 'Transform' + N + T * 2 + '{' + N +
                          ''.join(r[1:] for r in ident.splitlines(True)) +
                          T * 3 + '%.6f %.6f %.6f 1.000000' % (-hz.x, hz.y + 1.0, hz.z) + N + T * 2 + '}' + N +
                          T * 2 + 'EntityAreaTrigger m_pAreaTrigger' + N + T * 2 + '{' + N + T * 3 + 'Transform' + N + T * 3 + '{' + N +
                          ident + T * 4 + '0.000000 0.000000 0.000000 1.000000' + N + T * 3 + '}' + N +
                          T * 3 + 'TSEVec4 m_v4Extent = %.6f 3.000000 %.6f 0' % (hz.r, hz.r) + N + T * 2 + '}' + N +
                          (T * 2 + 'TSEBool m_bActivateOnInitialisation = 0' + N if hz.off else '') + T + '}' + N)
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    if conns:
        i = text.find('CONNECTIONS')
        close = text.rfind('}')                     # CONNECTIONS' closing brace (the file's last)
        text = text[:close] + ''.join(conns) + text[close:]
    return text.encode('latin1')


def zone_entities(ent, zones):
    """Zones' entities (trackroads.Zone), added inside PLACEMENTS: a respawn box per box of a deadly zone (respawn,
    lava, deep water: EntityAreaTrigger wired Enter -> the level's RespawnPlayer, as the pits), and for water the
    game's EntityWaterVolume per box (as Swamp's ponds: a box from its surface down `depth`; a racer whose middle is
    in it is slowed, and skims at speed when it is under 1 deep). Turned by the zone's yaw; the .ent stores X
    negated: game rows R -> file rows R[r][c] * F[c] * F[r], F = (-1, 1, 1)."""
    if not zones:
        return ent
    text = ent.decode('latin1')
    T, N = '\t', '\n'
    F = (-1.0, 1.0, 1.0)
    blocks, conns = [], []

    def transform(zn, cx, y, cz):
        U, V = zn.U, zn.V
        R = [(U[0], 0.0, U[1]), (0.0, 1.0, 0.0), (V[0], 0.0, V[1])]   # x across, y up, z along
        rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] for c in range(3)) for r in range(3)]
        return (T * 2 + 'Transform' + N + T * 2 + '{' + N + ''.join(T * 3 + r + N for r in rows) +
                T * 3 + '%.6f %.6f %.6f 1.000000' % (-cx, y, cz) + N + T * 2 + '}' + N)
    def transform0(cx, y, cz):                       # (square to the world)
        rows = ['%.6f %.6f %.6f 0.000000' % tuple((1.0 if r == c else 0.0) * F[c] * F[r] for c in range(3)) for r in range(3)]
        return (T * 2 + 'Transform' + N + T * 2 + '{' + N + ''.join(T * 3 + r + N for r in rows) +
                T * 3 + '%.6f %.6f %.6f 1.000000' % (-cx, y, cz) + N + T * 2 + '}' + N)
    for zn in zones:
        boxes = zn.boxes()
        sp = zn.span()
        square = not zn.poly and not zn.round and abs(zn.U[1]) < 1e-6 and zn.U[0] > 0   # (a box square to the world: itself)
        if sp and not square:                       # (any other: world-square strips inside its edge - not turned boxes,
            for b, (cx, cz, hx, hz) in enumerate(zn.world_boxes()):   #  whose reach the game may take square)
                nm = 'AreaTrigger_SNCZ%d_w%d' % (zn.k, b)
                blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + nm + N + T + '{' + N + transform0(cx, (sp[0] + sp[1]) / 2, cz) +
                              T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (hx, (sp[1] - sp[0]) / 2, hz) + N + T + '}' + N)
                conns.append(T + '|_ENTITIES|' + nm + ' EntityAreaTrigger_Output_Enter |_ENTITIES|RespawnPlayer_RespawnPlayer '
                             'EntityRespawnPlayer_Input_Respawn' + N)
        for b, (cx, cz, hu, hv) in enumerate(boxes):
            if sp and square:
                nm = 'AreaTrigger_SNCZ%d_%d' % (zn.k, b)
                blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + nm + N + T + '{' + N + transform(zn, cx, (sp[0] + sp[1]) / 2, cz) +
                              T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (hu, (sp[1] - sp[0]) / 2, hv) + N + T + '}' + N)
                conns.append(T + '|_ENTITIES|' + nm + ' EntityAreaTrigger_Output_Enter |_ENTITIES|RespawnPlayer_RespawnPlayer '
                             'EntityRespawnPlayer_Input_Respawn' + N)
            if zn.kind == 'water' and not zn.inert and not (zn.fill and zn.fill_depth == 0.0):   # (a water level with no water: none)
                depth = DEEP_WATER if zn.deep else zn.depth
                if zn.fill:                                 # (a water level: down to its deepest ground)
                    depth = max(1.0, zn.fill_depth if zn.fill_depth is not None else FILL_VOLUME)
                blocks.append(T + 'EntityWaterVolume |_ENTITIES|WaterVolume_SNCZ%d_%d' % (zn.k, b) + N + T + '{' + N +
                              transform(zn, cx, zn.y - depth / 2, cz) +
                              T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (hu, depth / 2, hv) + N + T + '}' + N)
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)                   # PLACEMENTS' closing brace
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    if conns:
        close = text.rfind('}')                     # CONNECTIONS' closing brace (the file's last)
        text = text[:close] + ''.join(conns) + text[close:]
    return text.encode('latin1')


DEEP_WATER = 30.0          # deep water's water volume: this deep (the racer sinks through it to the respawn box)
WATER_LOOK = ('r04_suburbs:sub_water', [120, 140, 236, 120])     # (themes without water / lava of their own)
LAVA_LOOK = ('r09_dragonslair:dl_lava', [255, 232, 130, 255])
POOL_TEX = 'r02_forest:for_riverbed'
FILL_VOLUME = 40.0         # a water level's water volume when its ground was not measured: this deep
FILL_QUADS = 12000         # a water level's surface: at most about this many quads (a coarser grid over a large zone)


def fill_surface(zn, net, TT, tex, colour, uv):
    """A water level's surface (a water zone with "fill"; a testtrack.MODELS entry, game space, or None when no ground
    in it is lower than it): flat quads at its surface over every cell of the ground's grid (trackworld.CELL; several
    cells wide over a large zone) that has ground, its middle inside the zone and a corner lower than the surface. The
    ground hides the water where it is higher, so the shore follows the ground. Sets zn.fill_depth (how far the
    deepest ground lies under the surface) and returns (the model, the number of quads)."""
    import trackworld as Wd
    fr_all, _, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = Wd.PAD
    C = Wd.CELL
    r = math.hypot(zn.w, zn.d)
    i0, i1 = int(math.floor((zn.x - r) / C)), int(math.floor((zn.x + r) / C))
    j0, j1 = int(math.floor((zn.z - r) / C)), int(math.floor((zn.z + r) / C))
    k = 1
    while ((i1 - i0) // k + 1) * ((j1 - j0) // k + 1) > FILL_QUADS:
        k += 1
    H = {}

    def h(i, j):
        if (i, j) not in H:
            H[i, j] = Wd.height(tr, i * C, j * C, TT.VERGE, TT.VERGE_RISE)[0]
        return H[i, j]
    y = zn.y + 0.05
    vid, pos, tris = {}, [], []
    deepest = None
    for i in range(i0 - i0 % k, i1 + 1, k):
        for j in range(j0 - j0 % k, j1 + 1, k):
            if not zn.inside((i + k / 2.0) * C, (j + k / 2.0) * C):
                continue
            if not any(Wd.placed((i + a + 0.5) * C, (j + b + 0.5) * C) for a in range(k) for b in range(k)):
                continue
            low = min(h(i + a, j + b) for a in range(k + 1) for b in range(k + 1))
            if low >= zn.y:
                continue
            deepest = low if deepest is None else min(deepest, low)
            ids = []
            for a, b in ((0, 0), (0, k), (k, k), (k, 0)):
                if (i + a, j + b) not in vid:
                    vid[i + a, j + b] = len(pos)
                    pos.append(((i + a) * C, y, (j + b) * C))
                ids.append(vid[i + a, j + b])
            tris += [(ids[0], ids[1], ids[2]), (ids[0], ids[2], ids[3])]
    zn.fill_depth = (zn.y - deepest) if deepest is not None else 0.0
    if not tris:
        return None, 0
    uu, uv2 = uv[:2] if isinstance(uv, tuple) else (uv, uv)
    import trackworld as Wm
    return (pos, [tuple(colour)] * len(pos), [Wm.uv_move((p[0] / uu, p[2] / uv2), getattr(zn, 'tex_move', None)) for p in pos], [tris], [tex]), len(tris) // 2


def zone_models(project, net, TT, game, log):
    """The water / lava zones' surfaces (trackroads.Network.zone_model) appended to testtrack.MODELS, their look from
    the zone's "look" theme (themes.json "liquids"; default the roads' look, else WATER_LOOK / LAVA_LOOK). Returns
    (the stock textures they need, the .uvanim lines for them: each texture's own line in its level's .uvanim)."""
    if not net.zones:
        return set(), []
    th = themes()
    texs, lines = set(), []
    speeds = {}                                             # (texture, speed) -> the name it is drawn with
    models = list(TT.MODELS)
    have = set()                                            # (Suburbs' own scrolling lines: in every pack's .uvanim)
    for ln in game.get(level_paths(SUBURBS)['uvanim']).decode('latin1').splitlines():
        f = ln.split()
        if len(f) >= 4 and f[1] == 'scroll':
            have.add(f[0].lower())
    for zn in net.zones:
        if zn.kind == 'respawn':
            log('respawn zone %d at (%.0f, %.0f, %.0f): %.0f x %.0f, %.0f deep%s' % (zn.k + 1, zn.x, zn.y, zn.z, 2 * zn.w, 2 * zn.d, zn.depth,
                                                                            ', round' if zn.round else ''))
            continue
        if zn.show == 'none':                                 # (water shown as nothing: the drag only)
            log('water %d at (%.0f, %.0f, %.0f): %.0f x %.0f, not shown' % (zn.k + 1, zn.x, zn.y, zn.z, 2 * zn.w, 2 * zn.d))
            continue
        key = zn.look or project.get('look') or ''
        which = 'lava' if zn.show == 'lava' else 'water'
        if zn.show == 'custom':                               # (a texture of its own, any game texture; UX 13)
            (lv, name) = zn.tex.split(':', 1)
            colour = [255, 255, 255, 170] if zn.kind == 'water' else [255, 255, 255, 255]
            _TEX_FROM.setdefault(name, lv)
        else:
            liq = ((th.get(key) or {}).get('liquids') or {}).get(which) or (WATER_LOOK if which == 'water' else LAVA_LOOK)
            (lv, name), colour = liq[0].split(':', 1), liq[1]
        base = 40.0 if zn.kind == 'water' else 30.0
        uvs = (base * zn.tex_size[0], base * zn.tex_size[1])
        # its scroll: the stock texture's own line (Suburbs' are in every pack), times its speed; a custom texture
        # (no line of its own) flows 0.5 a second at speed 1. A texture scrolls at one speed: a later zone with the same
        # texture at another speed gets a renamed copy of it (_TEX_AS, contentpack tex_add "as"; 2026-12-09, user:
        # "preview flow only shows the normal animation speed")
        stock = None
        for src in ((SUBURBS,) if name.lower() in have else ()) + (lv,):
            p = 'common/levels/%s/%s.uvanim' % (src, src)
            if stock is None and game.has(p):
                for ln in game.get(p).decode('latin1').splitlines():
                    f = ln.split()
                    if len(f) >= 4 and f[0].lower() == name.lower() and f[1] == 'scroll':
                        stock = (float(f[2]), float(f[3]))
                        break
        if stock is None and zn.show == 'custom':
            stock = (0.0, 0.5)
        sp = zn.speed if stock is not None else 1.0
        key = (name.lower(), round(sp, 6))
        if key not in speeds:
            if not any(k[0] == name.lower() for k in speeds):
                speeds[key] = name
            else:
                n = sum(1 for k in speeds if k[0] == name.lower())
                speeds[key] = '%s_z%d' % (name[:27], n)
                _TEX_AS[speeds[key]] = (lv, name)
                log('zone %d: %s at speed %.2f: its own copy %s' % (zn.k + 1, name, sp, speeds[key]))
        stock_name, name = name, speeds[key]
        if zn.fill:
            m, nq = fill_surface(zn, net, TT, name, colour, uvs)
            if m is None:
                log('water level %d at (%.0f, %.0f, %.0f): no ground in it is lower than it (no water)' % (zn.k + 1, zn.x, zn.y, zn.z))
                continue
        else:
            m = net.zone_model(zn, name, colour, uvs, POOL_TEX.split(':')[1], POOL_TEX.split(':')[1])
        scroll = stock is not None and zn.speed > 0
        mine = [x for x in lines if x.split()[0].lower() == name.lower()]
        if not mine and stock is not None and (name.lower() not in have or abs(zn.speed - 1.0) > 1e-6):
            lines.append('%s\tscroll\t%g\t%g' % (name, stock[0] * zn.speed, stock[1] * zn.speed))
        # (water see-through: TOR flags 7, as every stock water atomic; lava opaque; scrolling: the MatFX UV transform)
        models.append(m + ({'flags': 7 if zn.show == 'water' or (zn.show == 'custom' and zn.kind == 'water') else 0, 'scroll': [name] if scroll else []},))
        texs |= set(m[4])
        if zn.fill:
            log('water level %d at (%.0f, %.0f, %.0f): %.0f x %.0f%s, %s, %d surface quads, the deepest ground %.1f under it%s' % (
                zn.k + 1, zn.x, zn.y, zn.z, 2 * zn.w, 2 * zn.d, ', round' if zn.round else '', name, nq, zn.fill_depth,
                ', racers respawn deeper than %.1f' % zn.depth if zn.deep else ''))
            continue
        log('%s %d at (%.0f, %.0f, %.0f): %.0f x %.0f%s, %s%s, %s' % (
            zn.kind, zn.k + 1, zn.x, zn.y, zn.z, 2 * zn.w, 2 * zn.d, ', round' if zn.round else '', name,
            '' if abs(zn.speed - 1) < 1e-6 and zn.tex_size == (1.0, 1.0) else ' (speed %.2f, size %.2f x %.2f)' % (zn.speed, zn.tex_size[0], zn.tex_size[1]),
            'deep (respawn under it)' if zn.deep else ('%.1f deep, %d floor cells' % (zn.depth, len(net._pool_cells(zn)))) if zn.kind == 'water' else 'respawn at its surface'))
    TT.MODELS = tuple(models)
    blocked = {(a.spec_index, k) for a, k in net.zone_blocked}
    if blocked:
        log('the racing line cannot pass beside a deadly zone at %d cross-sections (the AI will drive in)' % len(blocked))
    return texs, lines


ONE_THROW = 17      # "Clobberin' Time (one throw)": not a game item - the game's 15 with 1 use instead of 3 (swing,
                    # swing, throw), so the first press throws it (port/runtime/itemodds.c); "force" 17 or odds item 17
ITEM_NAMES = {1: 'Speed', 2: 'Strength', 3: 'Cold Aura', 4: 'Whirl Wind', 5: 'Swamp Gas', 6: 'Fairy Dust', 7: 'Shield',
              8: "Winter's Chill", 9: 'Chicken Bomb', 10: 'Frog Balloon', 11: 'Pumpkin of Doom', 12: 'Jack in the Box',
              13: 'Dwarf Tossa', 14: 'Suicidal Monkey', 15: "Clobberin' Time", 16: 'Beanstalk'}    # template_pickups.txt (14: cut, never given)
SUBURBS_BREAKABLES = ('DestPlanter1', 'DestPostBox', 'DestRowBoat', 'DestStreetLight', 'DestUmbrella')


RACE_LEVELS = ('r01_swamp', 'r02_forest', 'r03_hauntedwoods', 'r04_suburbs', 'r05_downtown', 'r06_fionascastle',
               'r07_mountainpass', 'r08_dragonscastle', 'r09_dragonslair', 'r10_farmland', 'r11_fgmsfactoryexterior',
               'r12_fgmsfactoryinterior')
CREATURE_MODELS = {'troll': 'CreatureTroll', 'peasant': 'CreaturePeasant'}    # (common/globals/template.txt)
_FOREIGN_CACHE = {}


def home_block(game, cls, model):
    """(level, block text) of the first `cls` entity whose graphics model is models|<model>.trm in the stock race
    levels (Suburbs first: its blocks are in every exported pack's base)."""
    key = (cls, model)
    if key not in _FOREIGN_CACHE:
        found = None
        for lv in ('r04_suburbs',) + tuple(l for l in RACE_LEVELS if l != 'r04_suburbs'):
            p = 'common/levels/%s/%s.ent' % (lv, lv)
            if not game.has(p):
                continue
            t = game.get(p).decode('latin1')
            for m in re.finditer(r'(\t%s \|_ENTITIES\|\S+\s*\{.*?\n\t\})' % re.escape(cls), t, re.S):
                mm = re.search(r'm_szGraphicsModelName = "models\|(\w+)\.trm"', m.group(1))
                if mm and mm.group(1) == model:
                    found = (lv, m.group(1))
                    break
            if found:
                break
        _FOREIGN_CACHE[key] = found
    return _FOREIGN_CACHE[key]


def model_textures(game, model):
    """The texture names a models|<model>.trm draws with (devtools/trm2gltf, as the editor's asset cache reads it)."""
    import trmclips as TM
    import trm2gltf as TG
    p = 'gcn/models/%s.trm' % model.lower()          # (the packfile's names are lower case)
    if not game.has(p):
        return set()
    names = set()
    try:
        for ai, tbone, mesh, sk, tex in TG.model_meshes(TM.Trm(game.get(p))):
            for n in (mesh.get('texs') or [tex]):
                if n:
                    names.add(n)
    except Exception:                                   # (a model the reader does not know: no textures added)
        pass
    return names


def texture_recipe(game, models, have):
    """tex_add's "add" list: for every texture the models need and the level's dictionary lacks (`have`: its chunk
    names), the first stock race level's dictionary that holds it."""
    import rwtex
    want = set()
    for m in models:
        want |= model_textures(game, m)
    want = sorted(n for n in want if n not in have)
    out = {}
    dicts = {}
    for n in want:
        for lv in RACE_LEVELS:
            p = 'gcn/textures/%s/%s.tex' % (lv, lv)
            if p not in dicts:
                dicts[p] = rwtex.chunks_of(game.get(p)) if game.has(p) else {}
            if n in dicts[p]:
                out.setdefault(p, []).append(n)
                break
    return [{'from': p, 'names': ns} for p, ns in sorted(out.items())]


_MODEL_BOUNDS = {}


def model_bounds(game, model):
    """(lo, hi): a models|<model>.trm's bounds in its own axes as the editor's asset cache has them (X negated: x its
    side, z its front, as an entity Transform places it), or None (devtools/trm2gltf.model_meshes)."""
    key = model.lower()
    if key not in _MODEL_BOUNDS:
        res = None
        p = 'gcn/models/%s.trm' % key
        if game is not None and game.has(p):
            try:
                import trmclips as TM
                import trm2gltf as TG
                pts = []
                for ai, tbone, mesh, sk, tex in TG.model_meshes(TM.Trm(game.get(p))):
                    pos, ip = mesh['arrays'][9], mesh['attrs'].index(9)
                    pts += [pos[v[ip]] for tris in mesh['dl_tris'] for tri in tris for v in tri]
                if pts:
                    res = ([-max(q[0] for q in pts), min(q[1] for q in pts), min(q[2] for q in pts)],
                           [-min(q[0] for q in pts), max(q[1] for q in pts), max(q[2] for q in pts)])
            except Exception:                           # (a model the reader does not know)
                res = None
        _MODEL_BOUNDS[key] = res
    return _MODEL_BOUNDS[key]


_ATOMIC_CACHE = {}


def scenery_atomic(game, level, ai):
    """(texture names, local bounds (min xyz, max xyz) as stored: X mirrored, frame space) of atomic `ai` of a stock
    level model (devtools/trm2gltf.model_meshes, as the editor's asset cache reads it), or None."""
    key = (level, ai)
    if key not in _ATOMIC_CACHE:
        import trmclips as TM
        import trm2gltf as TG
        p = 'gcn/levels/%s/%s.trm' % (level, level)
        res = None
        if game.has(p):
            if level not in _ATOMIC_CACHE:
                _ATOMIC_CACHE[level] = TG.model_meshes(TM.Trm(game.get(p)))
            for a, tbone, mesh, sk, tex in _ATOMIC_CACHE[level]:
                if a != ai:
                    continue
                pos = mesh['arrays'][9]                    # (as stored: X mirrored; dl_tris index it by attrs)
                ip = mesh['attrs'].index(9)
                used = sorted({v[ip] for tris in mesh['dl_tris'] for tri in tris for v in tri})
                pts = [pos[i] for i in used] or pos
                lo = [min(q[k] for q in pts) for k in range(3)]
                hi = [max(q[k] for q in pts) for k in range(3)]
                res = (set(n for n in (mesh.get('texs') or [tex]) if n), lo, hi)
                break
        _ATOMIC_CACHE[key] = res
    return _ATOMIC_CACHE[key]


def scenery_group(game, level, gid):
    """An assembled piece of a stock level (tools/scenegroups.py; id 10000+): {'members': [(atomic, ox, oy, oz)], ...}
    or None."""
    import trmclips as TM
    p = 'gcn/levels/%s/%s.trm' % (level, level)
    if not game.has(p):
        return None
    t = TM.Trm(game.get(p))
    return SG.group_by_id(SG.level_groups(level, t.d, t.counts, lambda a: scenery_atomic(game, level, a)), gid)


_GROUP_COL = {}


def scenery_group_collision(game, level, grp):
    """The stock level's own collision of an assembled piece (scenegroups group `grp`): the polygons of the level's
    .wcol whose every corner lies on the piece's drawn surface (within 0.4 of one of its members' vertices: the
    terrain and other things under or round it left out), [(material, [(x, y, z) game space from the group's
    origin])], as wound (a loop's road faces its middle); [] when there are none (boxes then). Cached."""
    key = (level, grp['id'], tuple(grp.get('hidden', ())))
    if key in _GROUP_COL:
        return _GROUP_COL[key]
    import collections
    import wcol
    res = []
    p = 'common/levels/%s/%s.wcol' % (level, level)
    if game.has(p) and grp['members'] and 'origin' in grp:
        scenery_atomic(game, level, grp['members'][0][0])    # (the level's meshes read: _ATOMIC_CACHE[level])
        cell = collections.defaultdict(list)
        pts = []
        for a, ox, oy, oz in grp['members']:
            for aa, tbone, mesh, sk, tex in _ATOMIC_CACHE.get(level) or []:
                if aa == a:                                  # (stored x mirrored: game x = the member's - stored)
                    pts += [(ox - v[0], oy + v[1], oz + v[2]) for v in mesh['arrays'][9]]
        for q in pts:
            cell[(int(q[0] // 1), int(q[1] // 1), int(q[2] // 1))].append(q)
        lo = [min(q[k] for q in pts) - 1 for k in range(3)] if pts else [0] * 3
        hi = [max(q[k] for q in pts) + 1 for k in range(3)] if pts else [0] * 3

        def on(q, e=0.4):
            i, j, k = int(q[0] // 1), int(q[1] // 1), int(q[2] // 1)
            return any(abs(r[0] - q[0]) < e and abs(r[1] - q[1]) < e and abs(r[2] - q[2]) < e
                       for a in (i - 1, i, i + 1) for b in (j - 1, j, j + 1) for c in (k - 1, k, k + 1) for r in cell.get((a, b, c), ()))
        w = wcol.Wcol(game.get(p))
        O = grp['origin']
        rel = [(v[0] - O[0], v[1] - O[1], v[2] - O[2]) for v in w.verts]
        for mat, vi in w.polys:
            q = [rel[i] for i in vi]
            if all(lo[k] <= c[k] <= hi[k] for c in q for k in range(3)) and all(on(c) for c in q):
                res.append((mat, q))
    _GROUP_COL[key] = res
    return res


PIECE_RETEX_TILE = 8.0      # a plain piece with a game texture ("retex" top / side): units a repeat (the editor's the same)


def obj_visible(o):
    """Drawn in the race? "visible": false (the editor's Visible box, user 2026-12-26): not drawn, but its collision and
    what it does stay (static objects: their geometry left out; breakables, movers and levers: their models emptied)."""
    return o.get('visible') is not False


def hide_model(e, game):
    """A trm_clip entry whose model draws nothing: every atomic emptied (its bones, clips and collision stay)."""
    import trmclips
    for kk in ('atomics', 'geometry', 'retex', 'retex_size', 'scale', 'scale_clips'):
        e.pop(kk, None)
    e['empty'] = list(range(trmclips.Trm(game.get(e['base'])).counts[2]))


def obj_retex(o):
    """An object's swapped textures (the editor's Textures list, user 2026-12-05): "retex" {<its texture's name> (a plain
    piece's "top" / "side"): "<level>:<name>"} -> {old: (level, name)}; {} none."""
    out = {}
    rt = o.get('retex')
    if isinstance(rt, dict):
        for k, v in rt.items():
            if isinstance(k, str) and k and isinstance(v, str) and ':' in v:
                lv, nm = v.split(':', 1)
                if nm and nm != k:
                    out[k] = (lv, nm)
    return out


def retex_size(o):
    """A game model's own textures' size ("retex_size" [w, l]: they look that many times larger; the editor's Width /
    Length, user 2026-12-09: "Texture width, height and chain are not shown on gates, trapdoors, drawbridges, levers,
    breakables, objects"), as contentpack's "retex_size" (rwgeom.scale_uvs), or None (none / 1 x 1 / no own textures).
    Plain pieces read theirs as PIECE_RETEX_TILE units (place_pieces)."""
    rs = o.get('retex_size')
    if o.get('type') == 'piece' or not obj_retex(o):
        return None
    w = ln = 1.0
    if isinstance(rs, (list, tuple)) and len(rs) >= 2:
        try:
            w, ln = (round(max(0.05, min(20.0, float(v))), 4) for v in rs[:2])
        except (TypeError, ValueError):
            w = ln = 1.0
    import trackworld as Wm
    mv = Wm.mv_of(o.get('retex_move'))                   # (moved / turned too: [w, l, u, v, degrees], rwgeom.scale_uvs)
    if mv:
        return [w, ln] + [round(x, 4) for x in mv]
    return None if (w, ln) == (1.0, 1.0) else [w, ln]


def retex_texs(objects, log):
    """The textures the objects' "retex" bring (copied by the tex_add recipe from their own tracks: _TEX_FROM)."""
    names, n = set(), 0
    for o in objects:
        rt = obj_retex(o) if obj_visible(o) else {}
        n += 1 if rt else 0
        for lv, nm in rt.values():
            _TEX_FROM.setdefault(nm, lv)
            names.add(nm)
    if names:
        log('own textures: %d object(s): %s' % (n, ', '.join(sorted(names))))
    return names


_PTEX = {}


def effect_texs(objects, game, log):
    """The particle textures the placed effects need (user 2026-12-09: "I can't get the particle effects to show"): a
    level keeps each effect's texture in its own .tex as "<file>0" (template_particles m_szParticleTexture
    "seap|particles/<file>.bin"; Fiona's Castle: Flame0, Flame20); Suburbs' (ours) has the common ones (Smoke0,
    Water_Spray0 ...), the rest are copied from a stock track that has them (_TEX_FROM)."""
    kinds = set()
    for o in objects:
        if o.get('type') == 'effect':
            kd = str(o.get('kind', ''))
            kinds.add(kd)
            if kd.startswith('FireWork_'):
                kinds.add('FireWorkSparkle_' + kd[9:])
    if not kinds or game is None:
        return set()
    import rwtex
    if not _PTEX:
        t = game.get('common/globals/template_particles.txt').decode('latin1')
        k = t.find('TEMPLATE EntityStaticParticleParametersList')
        for b in re.findall(r'EntityStaticParticleParameters\s*\{(.*?)\n\t\t\}', t[k:], re.S):
            nm = re.search(r'm_szName\s*=\s*"([^"]*)"', b)
            tx = re.search(r'm_szParticleTexture\s*=\s*"seap\|particles/([^"]*)\.bin"', b)
            if nm and tx:
                _PTEX[nm.group(1)] = tx.group(1) + '0'
        _PTEX['_have'] = {lv: set(rwtex.chunks_of(game.get(level_paths(lv)['tex']))) for lv in RACE_LEVELS
                          if game.has(level_paths(lv)['tex'])}
    have = _PTEX['_have']
    names, missing = set(), []
    for kd in sorted(kinds):
        nm = _PTEX.get(kd)
        if not nm or nm in have.get(SUBURBS, ()):
            continue
        lv = next((lv for lv in RACE_LEVELS if nm in have.get(lv, ())), None)
        if lv is None:
            missing.append(kd)
            continue
        _TEX_FROM.setdefault(nm, lv)
        names.add(nm)
    if names:
        log('effect textures: %s' % ', '.join('%s (%s)' % (n, _TEX_FROM[n]) for n in sorted(names)))
    if missing:
        log('effects with no texture in any track: %s' % ', '.join(missing))
    return names


def _tipped_piece(m, o, W, L, H, ground):
    """A themed piece tipped / turned over (the editor's Rotation; user 2026-12-09): its own shape at its height ("y",
    else the ground at its middle), turned about its box's middle (roll_place); normals, floors and walls with it."""
    import trackroads as TR
    import piecekit as PK
    x, z = float(o.get('x', 0.0)), float(o.get('z', 0.0))
    y = float(o['y']) if 'y' in o else ground(x, z)
    a = math.radians(float(o.get('yaw', 0.0)))
    fx, fz = math.sin(a), math.cos(a)
    rx, rz = fz, -fx
    G0 = lambda p: (x + rx * p[0] + fx * (p[2] - L / 2), y + p[1] + TR.PIECE_LIFT, z + rz * p[0] + fz * (p[2] - L / 2))
    G1, R = roll_place(G0, (-W / 2, 0.0, 0.0), (W / 2, max(1.0, H) + 2 * TR.PIECE_LIFT, L), (fx, fz), obj_roll(o), (x, y, z), obj_pitch(o))
    N = lambda n: R((rx * n[0] + fx * n[2], n[1], rz * n[0] + fz * n[2]))
    w = PK.Model(m.name)
    for tex, p in m.parts.items():
        w.parts[tex] = {'pos': [G1(q) for q in p['pos']], 'uv': list(p['uv']), 'nrm': [N(n) for n in p['nrm']],
                        'ao': list(p['ao']), 'tris': list(p['tris'])}
    w.floors = [[G1(q) for q in f] for f in m.floors]
    w.walls = [([G1(q) for q in f], N(PK.newell(f))) for f in m.walls]
    return w


def obj_size3(o):
    """A game model's / custom model's own size across, up and along, times its "scale" ("size3"; the editor's Shift +
    resize handle, 2026-12-09); (1, 1, 1) when not set."""
    a = o.get('size3')
    if isinstance(a, (list, tuple)) and len(a) >= 3:
        try:
            v = tuple(min(20.0, max(0.05, float(a[i]))) for i in range(3))
            if all(math.isfinite(x) for x in v):
                return v
        except (TypeError, ValueError):
            pass
    return (1.0, 1.0, 1.0)


def obj_roll(o):
    """An object's turn over (degrees, about its front-back line): "roll", or the old "upside_down": true = 180."""
    try:
        r = float(o.get('roll', 180.0 if o.get('upside_down') else 0.0))
    except (TypeError, ValueError):
        r = 0.0
    return r if math.isfinite(r) else 0.0


def obj_pitch(o):
    """An object's tip forward (degrees, about the level line across it; the editor's Rotation, 2026-12-05): "pitch"."""
    try:
        r = float(o.get('pitch', 0.0) or 0.0)
    except (TypeError, ValueError):
        r = 0.0
    return r if math.isfinite(r) else 0.0


def roll_place(G0, lo, hi, axis, deg, pivot, pitch=0.0):
    """A placement turned over (the editor's Rotation "turn over", roll_model there): G0 maps a local point to game
    space; the result G1 is G0 turned `deg` degrees about the level line through `pivot` along `axis` (x, z: the
    piece's front-back line), then `pitch` degrees about the level line across it (its top to its front), then moved
    so the middle of the local bounds lo..hi stays where it was (turned about its middle; `pivot` does not matter). Returns
    (G1, R): R turns a direction (normals)."""
    import itertools
    ax, az = axis
    n = math.hypot(ax, az)
    ax, az = ax / n, az / n
    sx, sz = az, -ax

    def turner(kx, kz, dg):                               # (Rodrigues about the level (kx, 0, kz))
        c, s = math.cos(math.radians(dg)), math.sin(math.radians(dg))
        if dg % 90 == 0:
            c, s = float(round(c)), float(round(s))

        def T(v):
            vx, vy, vz = v
            qx, qy, qz = -kz * vy, kz * vx - kx * vz, kx * vy
            d = kx * vx + kz * vz
            return (vx * c + qx * s + kx * d * (1 - c), vy * c + qy * s, vz * c + qz * s + kz * d * (1 - c))
        return T
    Tr = turner(ax, az, deg) if deg else (lambda v: v)
    Tp = turner(sx, sz, pitch) if pitch else (lambda v: v)

    def R(v):
        return Tp(Tr(v))
    px, py, pz = pivot

    def rot(w):
        r = R((w[0] - px, w[1] - py, w[2] - pz))
        return (r[0] + px, r[1] + py, r[2] + pz)

    def rng(ws):
        ss = [w[0] * sx + w[2] * sz for w in ws]
        fs = [w[0] * ax + w[2] * az for w in ws]
        return (min(ss) + max(ss)) / 2, min(w[1] for w in ws), (min(fs) + max(fs)) / 2
    # (turned about the box's middle, which stays where it was - the editor's roll_model; 2026-12-05, user: "make it
    # so the objects don't jump around when you rotate them": the bottom kept and the middle re-centred moved it)
    c0 = G0(tuple((a + b) / 2 for a, b in zip(lo, hi)))
    c1 = rot(c0)
    dx, dy, dz = c0[0] - c1[0], c0[1] - c1[1], c0[2] - c1[2]

    def G1(p):
        w = rot(G0(p))
        return (w[0] + dx, w[1] + dy, w[2] + dz)
    return G1, R


MESH_COL_MAX = 2000         # a placed game model's collision: its drawn triangles, up to this many (more: its box)
_TRIS_CACHE = {}


def scenery_tris(game, level, ai):
    """The drawn triangles of atomic `ai` of a stock level model, as stored (X mirrored, frame space): [(a, b, c)] as
    drawn; [] none. Cached. Which way they face differs per model (measured 2026-12-08: most - Swamp's log 49 and shoe
    house 229, the dragon statues dl 392 / dca 303 - have (b-a)x(c-a) out as stored, dca_flatconcrete 161 in):
    tris_outward decides per connected part."""
    key = (level, ai)
    if key not in _TRIS_CACHE:
        res = []
        if scenery_atomic(game, level, ai) is not None:
            for a, tbone, mesh, sk, tex in _ATOMIC_CACHE.get(level) or []:
                if a != ai:
                    continue
                pos, ip = mesh['arrays'][9], mesh['attrs'].index(9)
                for tris in mesh['dl_tris']:
                    for tri in tris:
                        res.append(tuple(tuple(pos[v[ip]]) for v in tri))
                break
        _TRIS_CACHE[key] = res
    return _TRIS_CACHE[key]


def tris_outward(tris):
    """Per triangle (stored space): True when its (b-a)x(c-a) faces out of the part it belongs to (parts: triangles
    joined by shared corners; out = the part's signed volume about its box middle is positive). A part whose volume is
    about nothing (a flat card, an open strip: under 2% of its box) keeps the usual way (True: as most stock models)."""
    root = list(range(len(tris)))

    def find(i):
        while root[i] != i:
            root[i] = root[root[i]]
            i = root[i]
        return i
    at = {}
    for i, t in enumerate(tris):
        for p in t:
            k = (round(p[0], 3), round(p[1], 3), round(p[2], 3))
            if k in at:
                a_, b_ = find(i), find(at[k])
                if a_ != b_:
                    root[a_] = b_
            else:
                at[k] = i
    parts = {}
    for i in range(len(tris)):
        parts.setdefault(find(i), []).append(i)
    out = [True] * len(tris)
    for ids in parts.values():
        pts = [p for i in ids for p in tris[i]]
        lo = [min(p[k] for p in pts) for k in range(3)]
        hi = [max(p[k] for p in pts) for k in range(3)]
        C = [(lo[k] + hi[k]) / 2 for k in range(3)]
        V = 0.0
        for i in ids:
            P, Q, Rr = ([p[k] - C[k] for k in range(3)] for p in tris[i])
            V += (P[0] * (Q[1] * Rr[2] - Q[2] * Rr[1]) - P[1] * (Q[0] * Rr[2] - Q[2] * Rr[0]) + P[2] * (Q[0] * Rr[1] - Q[1] * Rr[0])) / 6
        box = (hi[0] - lo[0]) * (hi[1] - lo[1]) * (hi[2] - lo[2])
        if V < -0.02 * box:
            for i in ids:
                out[i] = False
    return out


def tris_open_sides(tris, G, reach=4.0):
    """Collision sides "Both sides" per triangle (placed by G): (front, back) to keep. A side is open when nothing of the
    model lies within `reach` in front of it (a ray from its middle along that side's normal). Both kept only where both
    are open (a card, a sheet); a face of a solid keeps its open side alone (as drawn when neither is). (User 2026-12-08:
    "Game crashes when approaching an object from the side with Both sides" - dca_flatconcrete 161's doorway: each wall
    face and its turned-round copy 0.3 behind it; a kart touching both walls of the doorway was pulled into both.)"""
    P = [[G(p) for p in t] for t in tris]
    box = [([min(q[k] for q in t) for k in range(3)], [max(q[k] for q in t) for k in range(3)]) for t in P]

    def hit(o, dv, skip):
        e_lo = [min(o[k], o[k] + dv[k] * reach) - 1e-3 for k in range(3)]
        e_hi = [max(o[k], o[k] + dv[k] * reach) + 1e-3 for k in range(3)]
        for j, t in enumerate(P):
            if j == skip:
                continue
            lo, hi = box[j]
            if any(hi[k] < e_lo[k] or lo[k] > e_hi[k] for k in range(3)):
                continue
            a, b, c = t
            e1 = [b[k] - a[k] for k in range(3)]
            e2 = [c[k] - a[k] for k in range(3)]
            pv = (dv[1] * e2[2] - dv[2] * e2[1], dv[2] * e2[0] - dv[0] * e2[2], dv[0] * e2[1] - dv[1] * e2[0])
            det = sum(e1[k] * pv[k] for k in range(3))
            if abs(det) < 1e-9:
                continue
            tv = [o[k] - a[k] for k in range(3)]
            u = sum(tv[k] * pv[k] for k in range(3)) / det
            if u < 0 or u > 1:
                continue
            qv = (tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0])
            v = sum(dv[k] * qv[k] for k in range(3)) / det
            if v < 0 or u + v > 1:
                continue
            s = sum(e2[k] * qv[k] for k in range(3)) / det
            if 0.02 < s < reach:
                return True
        return False
    out = []
    for i, (a, b, c) in enumerate(P):
        u = [b[k] - a[k] for k in range(3)]
        v = [c[k] - a[k] for k in range(3)]
        n = (-(u[1] * v[2] - u[2] * v[1]), -(u[2] * v[0] - u[0] * v[2]), -(u[0] * v[1] - u[1] * v[0]))   # (as mesh_collision)
        L = math.sqrt(sum(x * x for x in n))
        if L < 1e-9:
            out.append((True, False))
            continue
        n = [x / L for x in n]
        m = [(a[k] + b[k] + c[k]) / 3 for k in range(3)]
        of = not hit(m, n, i)
        ob = not hit(m, [-x for x in n], i)
        out.append((of or not ob, ob))
    return out


COL_SIDES = ('auto', 'front', 'back', 'both')


def group_backs(placed, TT, gap=0.45, road=None, drive_gap=2.0):
    """The backs of a whole stock piece's own collision (scenery_group_collision: one-sided, facing the way the stock
    track drives it - user 2026-12-10, "racers can approach the loop from the left side and clip through the side
    wall to enter the loop"): each polygon's back that is no floor (facing up under 60 degrees) as a wall, `gap`
    behind its front (faces back to back under 0.25 pull a touching kart in: the collision view's orange "thin
    walls", colcheck.c cc_thin_walls; a quad is not flat, so 0.3 measured 0.2 at a corner).
    User 2026-12-12: "I once got stuck on the loop where I couldn't move at all. It acted as the \"orange\" striped
    walls where I was getting pushed into the wall" - the swamp loop had 176 such pairs:
    - a surface karts drive on - a floor (its front up over 60 degrees), a loop's road (material `road`, at any
      angle) - has its back `drive_gap` behind it (0.3 under the road was a thin wall all the way round, and under
      the flat ends it stood 0.2 under the track's own road);
    - a back with another face of the piece right behind its front (within its gap + 1.5, over most of it) is left
      out: a rail of two layers (its inner layer's back stood between them, facing the outer one), a thin part with
      a face on both sides (the two backs lay on each other), a deck with an underside. What is behind keeps the
      kart out, with its own back if it faces the same way."""
    fronts = []
    for mat, q in placed:
        if len(q) < 3:
            fronts.append(None)
            continue
        a, b, c = q[0], q[1], q[2]
        u = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        v = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        n = (-(u[1] * v[2] - u[2] * v[1]), -(u[2] * v[0] - u[0] * v[2]), -(u[0] * v[1] - u[1] * v[0]))   # (its front)
        L = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
        if L < 1e-6:
            fronts.append(None)
            continue
        m = tuple(sum(p[k] for p in q) / len(q) for k in range(3))
        fronts.append(((n[0] / L, n[1] / L, n[2] / L), q, m, max(math.dist(m, p) for p in q)))

    def ray_tri(o, d, a, b, c, far):                      # the ray o + t d meets the triangle at 0 < t < far
        e1 = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        e2 = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        p = (d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0])
        det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2]
        if abs(det) < 1e-9:
            return False
        s = (o[0] - a[0], o[1] - a[1], o[2] - a[2])
        u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det
        if u < 0.0 or u > 1.0:
            return False
        w = (s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0])
        v = (d[0] * w[0] + d[1] * w[1] + d[2] * w[2]) / det
        if v < 0.0 or u + v > 1.0:
            return False
        return 1e-6 < (e2[0] * w[0] + e2[1] * w[1] + e2[2] * w[2]) / det < far

    def covered(i, far):                                  # another face behind most of front i, within `far`
        n, q, m, r = fronts[i]
        d = (-n[0], -n[1], -n[2])
        near = [f for j, f in enumerate(fronts) if f is not None and j != i and math.dist(m, f[2]) < r + f[3] + far]
        if not near:
            return False
        pts = [m] + [tuple(p[k] + (m[k] - p[k]) * 0.15 for k in range(3)) for p in q]   # (corners drawn 15% in)
        hit = 0
        for p in pts:
            o = (p[0] + d[0] * 0.05, p[1] + d[1] * 0.05, p[2] + d[2] * 0.05)
            if any(ray_tri(o, d, f[1][0], f[1][k], f[1][k + 1], far) for f in near for k in range(1, len(f[1]) - 1)):
                hit += 1
        return hit * 2 > len(pts)
    out = []
    for i, (mat, q) in enumerate(placed):
        if fronts[i] is None:
            continue
        n = fronts[i][0]
        if -n[1] > 0.5:                                  # (its back a floor: a ceiling's top - left alone)
            continue
        g = drive_gap if (n[1] > 0.5 or (road is not None and mat == road)) else gap
        if covered(i, g + 1.5):
            continue
        out.append((TT.MAT_WALL, [(p[0] - n[0] * g, p[1] - n[1] * g, p[2] - n[2] * g) for p in reversed(q)]))
    return out


def obj_col_side(o):
    """A placed game model's collision sides (the editor's "Collision sides", user 2026-12-08: "a toggle to decide
    between front facing collision, back facing collision or collision on both sides"): "col_side" auto (default: each
    part facing out, tris_outward) / front (as drawn: the way most stock models face out) / back (turned round) / both."""
    v = o.get('col_side', 'auto')
    return v if v in COL_SIDES else 'auto'


def mesh_collision(tris, G, TT, side='auto'):
    """Collision of a placed game model from its drawn triangles (user 2026-12-08: "Fix hitboxes on all game models to be
    accurate to visuals" - "dca_flatconcrete 161" had a square box): each triangle placed by G (stored point -> game
    space, mirrored as the drawing is), kept as wound: facing up more than 60 degrees a floor (the game's road), the rest
    the game's wall; slivers left out; each part facing out (tris_outward: user 2026-12-08, "dl_dragonstatue 392 pushes
    you inside it and you get stuck there" - it faced in when one way was taken for all). Faces turned opposite ways closer than 0.25 over each other (a thin card back to
    back, a statue's overlapping parts facing each other: the collision view's "thin walls" - the game pulls a kart
    touching one into it, colcheck.c cc_thin_walls) are moved apart, each along its own normal (back to back) or
    against it (facing each other), to THIN_GAP. [(material, [3 points])]."""
    import collections
    THIN_GAP = 0.3
    fs = []
    if side == 'front':
        pairs = [(t, True) for t in tris]
    elif side == 'back':
        pairs = [(t, False) for t in tris]
    elif side == 'both':                                 # (both faces where the side is open: tris_open_sides)
        pairs = [(t, o_) for t, (f_, b_) in zip(tris, tris_open_sides(tris, G)) for o_, k_ in ((True, f_), (False, b_)) if k_]
    else:
        pairs = list(zip(tris, tris_outward(tris)))
    for t, o_ in pairs:
        # (out as stored -> mirrored into game space -(b-a)x(c-a) out, the stock .wcol normal; else turned round)
        a, b, c = (G(p) for p in (t if o_ else (t[0], t[2], t[1])))
        u = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        v = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        n = (-(u[1] * v[2] - u[2] * v[1]), -(u[2] * v[0] - u[0] * v[2]), -(u[0] * v[1] - u[1] * v[0]))
        L = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
        es = (math.dist(a, b), math.dist(b, c), math.dist(c, a))
        if L < 1e-4 or min(es) < 0.01 or L / max(es) < 0.01:   # (the game skips edges under 0.005; slivers: below)
            continue                                     # (a sliver - its corners nearly on one line, under 0.01 across: the
            # game's own normal of it is garbage and a kart touching it goes NaN, the game crashes. User 2026-12-08:
            # "Game crashes when approaching an object from the side" - dca_flatconcrete 161's far doorway has one 121 long)
        n = (n[0] / L, n[1] / L, n[2] / L)
        m = tuple((a[k] + b[k] + c[k]) / 3 for k in range(3))
        fs.append([[a, b, c], n, m, ([min(p[k] for p in (a, b, c)) for k in range(3)], [max(p[k] for p in (a, b, c)) for k in range(3)]), 0.0])
    for _round in range(6):                               # (layered faces: a move can make a new pair; again until none)
        for f in fs:
            f[4] = 0.0
        order = sorted(range(len(fs)), key=lambda i: fs[i][3][0][0])   # (a sweep along x, as cc_thin_walls)
        for a_, i in enumerate(order):
            f = fs[i]
            lo, hi = f[3]
            for j in order[a_ + 1:]:
                g = fs[j]
                lo2, hi2 = g[3]
                if lo2[0] > hi[0] + 0.25:
                    break
                if sum(f[1][k] * g[1][k] for k in range(3)) > -0.95 or any(hi[k] + 0.25 < lo2[k] or hi2[k] + 0.25 < lo[k] for k in range(3)):
                    continue
                d = sum((g[0][0][k] - f[0][0][k]) * f[1][k] for k in range(3))   # (g's plane from f's: < 0 behind it)
                if abs(d) < THIN_GAP - 1e-3:
                    s = (THIN_GAP - abs(d)) / 2 * (1 if d <= 0 else -1)          # (back to back: out; facing: back)
                    for h in (f, g):
                        h[4] = s if abs(s) > abs(h[4]) else h[4]
        moved = False
        for f in fs:
            if f[4]:
                f[0] = [tuple(p[k] + f[1][k] * f[4] for k in range(3)) for p in f[0]]
                f[3] = ([min(p[k] for p in f[0]) for k in range(3)], [max(p[k] for p in f[0]) for k in range(3)])
                moved = True
        if not moved:
            break
    return [(TT.MAT_ROAD if n[1] > 0.5 else TT.MAT_WALL, q) for q, n, m, bx, s in fs]


def scenery_box(x, y, z, yaw, sc, lo, hi):
    """Box collision of a placed scenery piece: 4 walls facing out (wall material) and the top (a floor), from its
    local bounds placed as testtrack.level_header places the instance (local x is stored mirrored)."""
    import trackroads as TR
    cy, sn = math.cos(yaw) * sc, math.sin(yaw) * sc

    def P(lx, lz):
        return (x - lx * cy - lz * sn, z - lx * sn + lz * cy)
    c = [P(lo[0], lo[2]), P(hi[0], lo[2]), P(hi[0], hi[2]), P(lo[0], hi[2])]
    y0, y1 = y + lo[1] * sc, y + hi[1] * sc
    mx, mz = sum(p[0] for p in c) / 4, sum(p[1] for p in c) / 4
    walls = []
    for k in range(4):
        a, b = c[k], c[(k + 1) % 4]
        q = ((a[0], y0, a[1]), (b[0], y0, b[1]), (b[0], y1, b[1]), (a[0], y1, a[1]))
        walls.append(TR._facing(q, ((0, 1), (1, 1), (1, 0), (0, 0)), ((a[0] + b[0]) / 2 - mx, 0.0, (a[1] + b[1]) / 2 - mz)))
    top = (tuple((p[0], y1, p[1]) for p in c), ((0, 0), (1, 0), (1, 1), (0, 1)))
    return walls, top


def place_scenery(objects, net, TT, game, log, extra=()):
    """The project's "scenery" objects ({"level", "atomic", "x", "z", "yaw", "scale", "collide", "roll"}) and `extra` placed
    pieces [(level, atomic, x, y, z, yaw, scale, draw)] (other tracks' plants: place_deco): testtrack.SCENERY
    placements (one slot per piece, shared by its placements: SCENERY_OF, SCENERY_DRAW), box collision into
    testtrack.EXTRA, and what the recipes need: the pieces [(level, atomic)] in slot order and their texture names.
    Height: the road / verge / room surface there, else the terrain's (trackworld.height, as the ground is made)."""
    import trackworld as Wd
    sc_objs = [o for o in objects if o.get('type') == 'scenery']
    TT.SCENERY_OF, TT.SCENERY_DRAW = None, {}
    TT.STOCK_POLYS = ()
    del _STOCK_LOOPS[:]
    if not sc_objs and not extra:
        TT.SCENERY = ()
        return [], set()
    fr_all, pad, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None
    places, srcs, texs = [], [], set()
    walls, tops, stock = [], [], []
    nmesh = nbox = 0
    src_of, of, draw = {}, [], {}

    def source(lv, ai, dd=None, rt=(), rs=None):     # (rt: its "retex", old -> new names; rs their size; one source each)
        key = (lv, ai, rt, tuple(rs) if rs and rt else None)
        if key not in src_of:
            src_of[key] = len(srcs)
            srcs.append(key)
        i = src_of[key]
        if dd is not None:
            draw[i] = max(draw.get(i, 0), dd)
        return i
    for o in sc_objs:
        lv, ai = o.get('level', ''), int(o.get('atomic', -1))
        x, z = float(o.get('x', 0)), float(o.get('z', 0))
        rtm = {k.lower(): nm for k, (l_, nm) in obj_retex(o).items()}
        rt = tuple(sorted(rtm.items()))
        if 'y' in o:                                     # (where the editor put it: raised, on a deck, ...)
            y = float(o['y'])
        else:
            hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
            y = max(hits) if hits else Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0]
        yaw, sc = math.radians(float(o.get('yaw', 0))), max(0.1, float(o.get('scale', 1.0)))
        if ai >= SG.GROUP_BASE:                          # assembled scenery (scenegroups): its pieces where they were
            grp = scenery_group(game, lv, ai)
            if grp is None:
                log('scenery %s group %d: not found; left out' % (lv, ai))
                continue
            grp_all = grp                                # (all its parts: the editor turns it about their box's middle)
            hide = sorted({int(i) for i in o.get('hide') or [] if isinstance(i, (int, float))})
            if hide:                                     # (parts taken off in the editor: their models and collision left out)
                grp = dict(grp, members=[m for k, m in enumerate(grp['members']) if k not in hide], hidden=hide)
            cy_, sn_ = math.cos(yaw) * sc, math.sin(yaw) * sc
            s3 = obj_size3(o)
            Gg = lambda q, x=x, y=y, z=z, cy_=cy_, sn_=sn_, s3=s3: (x + q[0] * s3[0] * cy_ - q[2] * s3[2] * sn_, y + q[1] * s3[1] * sc,
                                                                    z + q[0] * s3[0] * sn_ + q[2] * s3[2] * cy_)
            groll, gpitch = obj_roll(o), obj_pitch(o)
            gfree = s3 != (1.0, 1.0, 1.0)
            if groll or gpitch:                          # (tipped / turned over, as the editor turns it - about the middle of its
                glo, ghi = [1e30] * 3, [-1e30] * 3       #  parts' box: roll_place; user 2026-12-09)
                for a, ox, oy, oz in grp_all['members']:
                    info = scenery_atomic(game, lv, a)
                    if info is None:
                        continue
                    _, lo_, hi_ = info
                    for k_, (u0, u1) in enumerate(((ox - hi_[0], ox - lo_[0]), (oy + lo_[1], oy + hi_[1]), (oz + lo_[2], oz + hi_[2]))):
                        glo[k_], ghi[k_] = min(glo[k_], u0), max(ghi[k_], u1)
                if glo[0] < 1e29:
                    Gg, _ = roll_place(Gg, glo, ghi, (-sn_, cy_), groll, (x, y, z), gpitch)
                    log('scenery %s group %d: tipped %.0f, turned over %.0f' % (lv, ai, gpitch, groll))
                else:
                    groll = gpitch = 0.0
            own = scenery_group_collision(game, lv, grp) if o.get('collide', True) else []
            if own:                                      # (its level's own collision: a loop drives as a loop)
                placed = [(mat, [Gg((px, py, pz)) for px, py, pz in q]) for mat, q in own]
                stock += placed
                shp_any = stock_loop_shape(placed)           # (a loop, tipped or not: its road's backs stand off)
                if obj_col_side(o) != 'front':
                    stock += group_backs(placed, TT, road=shp_any['mat'] if shp_any else None)
                shp = shp_any if not (groll or gpitch) else None   # (a loop: the AI racers need the port's help round it)
                if shp:
                    shp['name'] = '%s %d' % (lv, ai)
                    _STOCK_LOOPS.append(shp)
            for a, ox, oy, oz in grp['members']:
                info = scenery_atomic(game, lv, a)
                if info is None:
                    continue
                np_ = len(places)
                mx, mz, my = x + ox * cy_ - oz * sn_, z + ox * sn_ + oz * cy_, y + oy * sc
                Gm = lambda p, mx=mx, my=my, mz=mz: (mx - p[0] * cy_ - p[2] * sn_, my + p[1] * sc, mz - p[0] * sn_ + p[2] * cy_)
                if groll or gpitch or gfree:             # (its part turned / sized with the whole: model space through the group's)
                    Gm = lambda p, ox=ox, oy=oy, oz=oz, Gg=Gg: Gg((ox - p[0], oy + p[1], oz + p[2]))
                    o0 = Gm((0.0, 0.0, 0.0))
                    rows = []
                    for e in ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)):
                        w_ = Gm(e)
                        rows += [-(w_[0] - o0[0]), w_[1] - o0[1], w_[2] - o0[2], 0.0]
                    places.append((o0[0], o0[1], o0[2], yaw, sc, tuple(rows + [-o0[0], o0[1], o0[2], 1.0])))
                else:
                    places.append((mx, my, mz, yaw, sc))
                if obj_visible(o):
                    of.append(source(lv, a, rt=rt, rs=retex_size(o)))
                    texs |= {rtm.get(n.lower(), n) for n in info[0]}
                else:
                    del places[np_:]                     # (invisible: its collision only)
                if o.get('collide', True) and not own:
                    tr_ = scenery_tris(game, lv, a) if o.get('collide') != 'box' else []
                    if 0 < len(tr_) <= MESH_COL_MAX or (tr_ and (groll or gpitch or gfree)):
                        stock += mesh_collision(tr_, Gm, TT, obj_col_side(o))
                        nmesh += 1
                    else:
                        w, t = scenery_box(mx, my, mz, yaw, sc, info[1], info[2])
                        walls += w
                        tops.append(t)
                        nbox += 1
            continue
        info = scenery_atomic(game, lv, ai)
        if info is None:
            log('scenery %s atomic %d: not found; left out' % (lv, ai))
            continue
        names, lo, hi = info
        # the piece's middle at (x, z) and its bottom on the ground (some stock pieces are stored in level space)
        s3 = obj_size3(o)                                # (its own size each way: size3)
        cl, cz_ = (lo[0] + hi[0]) / 2 * s3[0], (lo[2] + hi[2]) / 2 * s3[2]
        cy_, sn_ = math.cos(yaw) * sc, math.sin(yaw) * sc
        X, Z, Y = x + cl * cy_ + cz_ * sn_, z + cl * sn_ - cz_ * cy_, y - lo[1] * sc * s3[1]
        x, z, y = X, Z, Y
        roll, pitch = obj_roll(o), obj_pitch(o)
        np_ = len(places)
        G1 = lambda p, X=X, Y=Y, Z=Z, cy_=cy_, sn_=sn_, s3=s3: (X - p[0] * s3[0] * cy_ - p[2] * s3[2] * sn_, Y + p[1] * s3[1] * sc,
                                                                Z - p[0] * s3[0] * sn_ + p[2] * s3[2] * cy_)
        free3 = s3 != (1.0, 1.0, 1.0)
        if roll or pitch or free3:                       # (the editor's Rotation: roll_place in game space; the frame's
            if roll or pitch:                            #  rows to testtrack .level_header; sized each way: the same rows)
                G1, _ = roll_place(G1, lo, hi, (-sn_, cy_), roll, (X, Y, Z), pitch)
            o0 = G1((0.0, 0.0, 0.0))                     # .level_header as its 6th value, model space (x negated)
            rows = []
            for e in ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)):
                w = G1(e)
                rows += [-(w[0] - o0[0]), w[1] - o0[1], w[2] - o0[2], 0.0]
            places.append((X, Y, Z, yaw, sc, tuple(rows + [-o0[0], o0[1], o0[2], 1.0])))
            # its box: the turned corners in the unturned piece's own axes (scenery_box's lx, ly; lz stays)
            import itertools
            cw = [G1(p) for p in itertools.product(*zip(lo, hi))]
            lxs = [-((w[0] - X) * cy_ + (w[2] - Z) * sn_) / (sc * sc) for w in cw]
            lys = [(w[1] - Y) / sc for w in cw]
            lzs = [(-(w[0] - X) * sn_ + (w[2] - Z) * cy_) / (sc * sc) for w in cw]   # (tipped: its length changes too)
            lo, hi = (min(lxs), min(lys), min(lzs) if pitch or free3 else lo[2]), (max(lxs), max(lys), max(lzs) if pitch or free3 else hi[2])
        else:
            places.append((X, Y, Z, yaw, sc))
        if obj_visible(o):
            of.append(source(lv, ai, rt=rt, rs=retex_size(o)))
            texs |= {rtm.get(n.lower(), n) for n in names}
        else:
            del places[np_:]                             # (invisible: its collision only)
        if o.get('collide', True):                       # (its drawn triangles; "collide": "box" or a heavy model: its box)
            tr_ = scenery_tris(game, lv, ai) if o.get('collide') != 'box' else []
            if 0 < len(tr_) <= MESH_COL_MAX:
                stock += mesh_collision(tr_, G1, TT, obj_col_side(o))
                nmesh += 1
            else:
                w, t = scenery_box(x, y, z, yaw, sc, lo, hi)
                walls += w
                tops.append(t)
                nbox += 1
    if nmesh or nbox:
        log('game models\' collision: %d as drawn, %d boxes (%d own polygons in all)' % (nmesh, nbox, len(stock)))
    for lv, ai, x, y, z, yaw, sc, dd in extra:
        info = scenery_atomic(game, lv, ai)
        if info is None:
            log('plant %s atomic %d: not found; left out' % (lv, ai))
            continue
        texs |= info[0]
        places.append((x, y, z, yaw, sc))
        of.append(source(lv, ai, dd))
    TT.SCENERY = tuple(places)
    TT.STOCK_POLYS = tuple(stock)
    TT.SCENERY_OF, TT.SCENERY_DRAW = of, {i: d for i, d in draw.items() if d}
    if walls or tops:
        if TT.EXTRA is None:
            TT.EXTRA = net.extra()
        TT.EXTRA.collision[1].extend(tops)                  # (floors: oriented by testtrack.collision)
        TT.EXTRA.collision[2].extend(walls)
    log('scenery: %d placed, %d piece(s) from %s%s' % (len(places), len(srcs), ', '.join(sorted({s[0] for s in srcs})),
                                                      ' (%d with own textures)' % sum(1 for s in srcs if s[2]) if any(s[2] for s in srcs) else ''))
    return srcs, texs


MODEL_TRIS_PER_ATOMIC = 15000   # a custom model is split into atomics of at most this many triangles (u16 indices)
MODEL_MESH_COLLISION_MAX = 6000 # "mesh" collision above this many triangles falls back to a box (the collision budget)


def place_models(objects, net, TT, project_dir, log):
    """The project's "model" objects ({"file", "x", "z", "yaw", "scale", "collide": "box" | "mesh" | "none"}): the
    modder's own model files (tools/modelimport.py: .obj, .gltf / .glb, anything else through their Blender) as
    level geometry (testtrack.MODELS, their textures testtrack.EXTRA_TEXTURES, CI8 up to 256 x 256) with collision
    in testtrack.EXTRA. The model's middle goes to (x, z) and its bottom onto the surface / terrain there; light: the
    the road baker's sun and ambient by the normals (no shadows)."""
    import hashlib
    import modelimport as MI
    import trackworld as Wd
    import trackroads as TR
    import tracksign
    mobjs = [o for o in objects if o.get('type') in ('model', 'sign')]
    TT.MODELS, TT.EXTRA_TEXTURES = (), ()
    if not mobjs:
        return
    fr_all, pad, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None
    import trackbake as B                                    # (the road baker's sun and ambient: the game brightens
    sun = B.SUN                                              #  vertex colours, so the same values as the stock prelight)
    models, texs, tex_names = [], [], {}
    floors, walls = [], []

    def tex_of(img, big=False):
        if img is None:
            key = 'white'
            if key not in tex_names:
                tex_names[key] = 'cm_white'
                texs.append(('cm_white', 8, 8, bytes([255]) * (8 * 8 * 4)))
            return tex_names[key]
        rgba, w, h = MI.game_texture(img, max(256, min(1024, max(img.size))) if big else 256)   # (a sign: its "res")
        key = hashlib.sha1(rgba).hexdigest()[:12]
        if key not in tex_names:
            tex_names[key] = 'cm_' + key
            texs.append((tex_names[key], w, h, rgba))
        return tex_names[key]
    for o in mobjs:
        path = o.get('file', '')
        if path and not os.path.isabs(path):
            path = os.path.join(project_dir, path)
        try:
            m = tracksign.model(o, project_dir) if o.get('type') == 'sign' else MI.load(path)
        except (SystemExit, OSError, ValueError, KeyError) as e:
            log('model %s: %s; left out' % (o.get('file'), e))
            continue
        lo, hi = m['lo'], m['hi']
        cx, cz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
        x, z = float(o.get('x', 0)), float(o.get('z', 0))
        if 'y' in o:                                     # (where the editor put it: raised, on placed ground, on a deck;
            y = float(o['y'])                            #  as place_scenery. User 2026-12-05: "Photo object is not on
        else:                                            #  the same spot in editor as in race")
            hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
            y = max(hits) if hits else Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0]
        yaw = math.radians(float(o.get('yaw', 0)))
        sc = 1.0 if o.get('type') == 'sign' else max(0.01, float(o.get('scale', 1.0)))
        fx, fz = math.sin(yaw), math.cos(yaw)

        # model X is negated: game space is the game's view mirrored (the level model and .ent are stored with x = -x,
        # the camera is right-handed in that stored space), so a right-handed model would come out mirrored; with the
        # negation its +Z front faces (sin yaw, cos yaw) and it looks in the race as in the modelling program
        s3 = obj_size3(o) if o.get('type') == 'model' else (1.0, 1.0, 1.0)   # (its own size each way: size3)

        def W(p):
            dx, dz = -(p[0] - cx) * sc * s3[0], (p[2] - cz) * sc * s3[2]
            return (x + dx * fz + dz * fx, y + (p[1] - lo[1]) * sc * s3[1], z - dx * fx + dz * fz)

        def Wn(n):
            if s3 != (1.0, 1.0, 1.0):                        # (sized unevenly: the normal by the inverse, kept 1 long)
                n = (n[0] / s3[0], n[1] / s3[1], n[2] / s3[2])
                ln = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) or 1.0
                n = (n[0] / ln, n[1] / ln, n[2] / ln)
            return (-n[0] * fz + n[2] * fx, n[1], n[0] * fx + n[2] * fz)
        roll, pitch = obj_roll(o), obj_pitch(o)              # (the editor's Rotation: turned over, tipped, kept centred, on
        if roll or pitch:                                    #  the ground; a proper turn: the winding stays)
            W, Rr = roll_place(W, lo, hi, (fx, fz), roll, (x, y, z), pitch)
            Wn0 = Wn

            def Wn(n):
                return Rr(Wn0(n))
        pos, col, uv, lists, names = [], [], [], [], []
        ntri, n0 = 0, len(models)

        def flush():
            if pos:
                models.append((list(pos), list(col), list(uv), [list(t) for t in lists], list(names)))
            pos.clear(); col.clear(); uv.clear(); lists.clear(); names.clear()
        all_tris = []
        for p in m['parts']:
            tn = tex_of(p['image'], o.get('type') == 'sign')
            base_c = p['color'] if p['image'] is None else (255, 255, 255, p['color'][3])
            if ntri + len(p['tris']) > MODEL_TRIS_PER_ATOMIC and pos:
                flush()
                ntri = 0
            if tn not in names:
                names.append(tn)
                lists.append([])
            li = names.index(tn)
            off = len(pos)
            for q, t, n in zip(p['pos'], p['uv'], p['nrm']):
                wn = Wn(n or (0.0, 1.0, 0.0))
                ln = math.sqrt(sum(v * v for v in wn)) or 1.0
                ndl = max(0.0, sum(wn[k] / ln * sun[k] for k in range(3)))
                pos.append(W(q))
                if p.get('light'):                       # (a sign's board: lit evenly)
                    col.append(tuple(int(p['light'][k] * base_c[k] / 255) for k in range(3)) + (base_c[3],))
                else:
                    col.append(tuple(int(min(255, (B.AMBIENT[k] + B.SUN_COLOUR[k] * ndl) * base_c[k] / 255)) for k in range(3)) + (base_c[3],))
                uv.append((float(t[0]), float(t[1])))
            lists[li] += [(a + off, b + off, c + off) for a, b, c in p['tris']]
            ntri += len(p['tris'])
            all_tris += [(W(p['pos'][a]), W(p['pos'][c]), W(p['pos'][b])) for a, b, c in p['tris']]   # (mirrored: winding back)
        flush()
        if not obj_visible(o):
            del models[n0:]                                  # (invisible: its collision only)
        mode = o.get('collide', 'none' if o.get('type') == 'sign' else 'box')
        if mode == 'mesh' and len(all_tris) > MODEL_MESH_COLLISION_MAX:
            log('model %s: %d triangles is too many for mesh collision (%d); a box instead' % (o.get('file'), len(all_tris), MODEL_MESH_COLLISION_MAX))
            mode = 'box'
        if mode == 'box':
            # (the box in the model's own axes: scenery_box with the model's bounds round its middle, bottom at 0)
            lo2 = (-(hi[0] - lo[0]) / 2, 0.0, -(hi[2] - lo[2]) / 2)
            hi2 = ((hi[0] - lo[0]) / 2, hi[1] - lo[1], (hi[2] - lo[2]) / 2)
            if roll:                                         # (turned over: the box round the turned model, across x up)
                import itertools
                cw = [W(p) for p in itertools.product(*zip(lo, hi))]
                ss = [(w[0] - x) * fz - (w[2] - z) * fx for w in cw]
                hw = (max(ss) - min(ss)) / 2 / sc
                lo2 = (-hw, 0.0, lo2[2])
                hi2 = (hw, (max(w[1] for w in cw) - min(w[1] for w in cw)) / sc, hi2[2])
            w, t = scenery_box(x, y, z, -yaw, sc, (-hi2[0], lo2[1], lo2[2]), (-lo2[0], hi2[1], hi2[2]))
            walls += w
            floors.append(t)
        elif mode == 'mesh':
            for a, b, c in all_tris:
                u = [b[k] - a[k] for k in range(3)]
                v = [c[k] - a[k] for k in range(3)]
                n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
                ln = math.sqrt(sum(q * q for q in n))
                if ln < 1e-6:
                    continue
                n = tuple(q / ln for q in n)
                if n[1] > 0.5:
                    floors.append(((a, b, c), ((0, 0), (1, 0), (1, 1))))
                elif n[1] > -0.5:                            # (a steep face: a wall facing out; ceilings left out)
                    walls.append(TR._facing((a, b, c), ((0, 0), (1, 0), (1, 1)), n))
        log('model %s: %d triangles in %d atomic(s), collision %s' % (o.get('file') or 'sign %r' % o.get('text', ''), len(all_tris), len(models) - n0, mode))
    TT.MODELS, TT.EXTRA_TEXTURES = tuple(models), tuple(texs)
    if floors or walls:
        if TT.EXTRA is None:
            TT.EXTRA = net.extra()
        TT.EXTRA.collision[1].extend(floors)
        TT.EXTRA.collision[2].extend(walls)


IW_STEP = 6.0             # an invisible wall drawn by hand follows the ground in pieces this long (the editor's IW_STEP)


def place_inv_walls(project, net, TT, log):
    """The Walls tool's invisible walls ("inv_walls" [{"pts": [[x, z] ...], "h", "depth", "closed"}]; user 2026-12-10):
    collision only (no model), a wall facing each way along the line, standing on the ground there (foot: as the
    editor's obj_height) h high, from depth below it."""
    import trackworld as Wd
    import trackroads as TR
    TT.NO_BACK = set()                                       # (this build's invisible wall faces: drive_ground's back())
    ws = [w for w in project.get('inv_walls') or [] if isinstance(w, dict) and len(w.get('pts') or []) >= 2]
    if not ws:
        return
    fr_all, pad, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None
    mesh = ground_mesh_height(tr, TT)

    def foot(x, z):
        """the ground under a wall as the editor stands it (main.cpp obj_height): on a road, verge or room the highest
        surface there; else the placed ground as its mesh has it; else the height of the nearest point of any road
        (the race route and the racing line's splits too, as the editor's Net). (2026-12-12, user: "some invisible
        walls that are not present even though they show in editor": the ground's own height was used - under a
        raised road 45 - 52 lower than drawn, the wall buried under the road)"""
        hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
        if hits:
            return max(hits)
        if Wd.CELLS is None:
            return Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0]
        y = mesh(x, z)
        if y is not None:
            return y
        return min(((math.hypot(p[0] - x, p[2] - z), p[1]) for a in (getattr(net, 'all_roads', None) or net.roads) for p in a.c),
                   default=(0, 0.0))[1]
    walls, floors, length = [], [], 0.0
    nfloor = nceil = 0
    for w in ws:
        # (collision on its top: a floor, karts drive / slide on it; under its bottom: a ceiling. User 2026-12-12:
        #  "currently 18 and 19 walls I use as surface you can slide on top of don't have collision on the top")
        cap_top, cap_bot = bool(w.get('top')), bool(w.get('bottom'))
        pts = [(float(p[0]), float(p[1])) for p in w['pts'] if isinstance(p, (list, tuple)) and len(p) >= 2]
        # (each corner's own top / bottom added: [x, z, top, bottom] - the editor's corner handles; between, in a line)
        offs = [(float(p[2]), float(p[3])) if len(p) >= 4 else (0.0, 0.0) for p in w['pts'] if isinstance(p, (list, tuple)) and len(p) >= 2]
        h = min(400.0, max(0.5, float(w.get('h', 30.0))))
        dp = min(100.0, max(0.0, float(w.get('depth', 4.0))))
        th = min(60.0, max(0.2, float(w.get('thick', 2.0)))) / 2       # (its two sides this far each way of its line)
        lift = min(400.0, max(-100.0, float(w.get('lift', 0.0))))       # (its foot this far over the ground)
        n = len(pts)
        segs = n if w.get('closed') and n >= 3 else n - 1
        for s in range(segs):
            a, b = pts[s], pts[(s + 1) % n]
            ln = math.hypot(b[0] - a[0], b[1] - a[1])
            if ln < 1e-3:
                continue
            length += ln
            m = max(1, int(math.ceil(ln / IW_STEP)))
            nx, nz = -(b[1] - a[1]) / ln, (b[0] - a[0]) / ln
            oa, ob = offs[s], offs[(s + 1) % n]
            prev = None
            for k in range(m + 1):
                t = k / m
                x, z = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
                top = h + oa[0] + (ob[0] - oa[0]) * t
                bot = -dp + oa[1] + (ob[1] - oa[1]) * t
                bot = min(bot, top - 0.5)
                cur = (x, foot(x, z) + lift, z, top, bot)
                if prev is not None:
                    for sd in (1.0, -1.0):
                        ox, oz = nx * th * sd, nz * th * sd
                        p0, p1 = (prev[0] + ox, prev[1], prev[2] + oz), (cur[0] + ox, cur[1], cur[2] + oz)
                        q = ((p0[0], p0[1] + prev[4], p0[2]), (p1[0], p1[1] + cur[4], p1[2]), (p1[0], p1[1] + cur[3], p1[2]), (p0[0], p0[1] + prev[3], p0[2]))
                        uv = ((0, 1), (1, 1), (1, 0), (0, 0))
                        walls.append(TR._facing(q, uv, (nx * sd, 0.0, nz * sd)))
                    ox, oz = nx * th, nz * th
                    for on, k_, up in ((cap_top, 3, 1.0), (cap_bot, 4, -1.0)):
                        if not on:
                            continue
                        q = ((prev[0] + ox, prev[1] + prev[k_], prev[2] + oz), (cur[0] + ox, cur[1] + cur[k_], cur[2] + oz),
                             (cur[0] - ox, cur[1] + cur[k_], cur[2] - oz), (prev[0] - ox, prev[1] + prev[k_], prev[2] - oz))
                        if up > 0:
                            floors.append(TR._facing(q, ((0, 0), (1, 0), (1, 1), (0, 1)), (0.0, 1.0, 0.0)))
                            nfloor += 1
                        else:
                            walls.append(TR._facing(q, ((0, 0), (1, 0), (1, 1), (0, 1)), (0.0, -1.0, 0.0)))
                            nceil += 1
                prev = cur
        # a bend's outer side: the two pieces' sides end apart there - a face from one to the other fills it (user
        # 2026-12-11: "it leaves a big gap if the bend is too big"); the editor's iw_bevel the same
        for i in range(n):
            if n < 3 or (not (w.get('closed') and n >= 3) and (i == 0 or i == n - 1)):
                continue
            a, p, b = pts[(i - 1) % n], pts[i], pts[(i + 1) % n]
            l1, l2 = math.hypot(p[0] - a[0], p[1] - a[1]), math.hypot(b[0] - p[0], b[1] - p[1])
            if l1 < 1e-3 or l2 < 1e-3:
                continue
            d1 = ((p[0] - a[0]) / l1, (p[1] - a[1]) / l1)
            d2 = ((b[0] - p[0]) / l2, (b[1] - p[1]) / l2)
            n1, n2 = (-d1[1], d1[0]), (-d2[1], d2[0])
            if n1[0] * n2[0] + n1[1] * n2[1] > 0.9995:
                continue
            sd = 1.0 if n2[0] * d1[0] + n2[1] * d1[1] > 0 else -1.0
            x0, z0 = p[0] + n1[0] * th * sd, p[1] + n1[1] * th * sd
            x1, z1 = p[0] + n2[0] * th * sd, p[1] + n2[1] * th * sd
            y = foot(p[0], p[1]) + lift
            top = h + offs[i][0]
            bot = min(-dp + offs[i][1], top - 0.5)
            fx, fz = (n1[0] + n2[0]) * sd, (n1[1] + n2[1]) * sd
            fl = math.hypot(fx, fz) or 1.0
            q = ((x0, y + bot, z0), (x1, y + bot, z1), (x1, y + top, z1), (x0, y + top, z0))
            walls.append(TR._facing(q, ((0, 1), (1, 1), (1, 0), (0, 0)), (fx / fl, 0.0, fz / fl)))
            if cap_top:                                  # (the bend's wedge on its top / bottom filled too)
                floors.append(TR._facing(((x0, y + top, z0), (x1, y + top, z1), (p[0], y + top, p[1])), ((0, 0), (1, 0), (1, 1)), (0.0, 1.0, 0.0)))
            if cap_bot:
                walls.append(TR._facing(((x0, y + bot, z0), (x1, y + bot, z1), (p[0], y + bot, p[1])), ((0, 0), (1, 0), (1, 1)), (0.0, -1.0, 0.0)))
    if walls or floors:
        if TT.EXTRA is None:
            TT.EXTRA = net.extra()
        TT.EXTRA.collision[0].extend(floors)                # (tops: the road's material - not grass, which slows
        TT.EXTRA.collision[2].extend(walls)                 #  karts; floors oriented up by testtrack.collision)
        # (closed boxes, a face on each side: no back wall from drive_ground - it stood WALL_GAP outside the wall,
        #  1.1 off a 0.8 wall's line, and crossed small rings; user 2026-12-13 "the wall collision is not at where it
        #  should be" / "extra walls that I didn't add")
        TT.NO_BACK = {id(q) for q, _ in walls}
    log('invisible walls drawn by hand: %d, %.0f long, %d collision faces (%d on tops, %d under bottoms)'
        % (len(ws), length, len(walls) + len(floors), nfloor, nceil))


LAUNCH_CYCLE = 1.0        # a launch pad with more landing spots: seconds the ring of its spots takes round
LAUNCH_SLICE_MIN = 0.04   # ... the least time a spot is on (a frame or two)


def launch_spots(o):
    """A launch pad's landing spots [(x, y or None, z, chance)]: its own (\"tx\", \"ty\", \"tz\", \"chance\" default 100), then
    \"landings\" [[x, y, z, chance]]; spots with no chance left out (the first kept when all have none)."""
    x, z = float(o.get('x', 0)), float(o.get('z', 0))
    yaw = math.radians(float(o.get('yaw', 0)))
    main = (float(o.get('tx', x + math.sin(yaw) * 80)), float(o['ty']) if 'ty' in o else None,
            float(o.get('tz', z + math.cos(yaw) * 80)), max(0.0, float(o.get('chance', 100))))
    spots = [main] + [(float(L[0]), float(L[1]), float(L[2]), max(0.0, float(L[3]) if len(L) > 3 else 100.0))
                      for L in (o.get('landings') or []) if isinstance(L, (list, tuple)) and len(L) >= 3]
    kept = [p for p in spots if p[3] > 0]
    return kept or spots[:1]


def launch_name(k, i):
    return 'BoostTrigger_SNCO%d' % k + ('_L%d' % i if i else '')


def roulette_name(k, i):
    return 'LaunchRing_SNCO%d_%d' % (k, i)


def themes():
    """tools/themes.json: the Auto Populate themes."""
    return {k: v for k, v in json.load(open(os.path.join(HERE, 'themes.json'), encoding='utf-8')).items() if not k.startswith('_')}


def theme_draws():
    """{(level, atomic): draw distance} of every theme's plants."""
    out = {}
    for t in themes().values():
        for layer in ('trees', 'shrubs', 'small', 'extras'):
            for a, r, h, kind, dd in t[layer]:
                out[(t['level'], a)] = float(dd)
    return out


TRAIL_TEX = 'r10_farmland:fam_gengrnd'   # a trail's surface where the theme's road is generated (the circuit's)
LOOK_UV = {'road': (1.5, 2.25), 'verge': (0.75, 0.75), 'wall': (2.0, 1.0)}    # stock textures: ~16 units a repeat
# a road's "surface": its collision material (common/globals/matattr.txt: friction - sideways grip, accelerating and
# braking -, bounce, resistance); default its look's road material (a trail's: dirt where its look's road is generated).
# Its "verge_surface": its verges' (default its look's verge material; a trail's: the open ground's, ground_mat)
SURFACES = {'stone': 13, 'dirt': 17, 'sand': 16, 'snow': 23, 'wood': 7, 'gravel': 18, 'mud': 35, 'ice': 24, 'grass': 8}


ROAD_TEX_KEYS = ('road_tex', 'verge_tex', 'wall_tex')   # a road's own textures ("<level>:<name>"), over its look's
_TEX_FROM = {}             # texture name -> the stock level a road's own texture was picked from (tex_add looks there first)
_TEX_AS = {}               # a renamed copy -> the stock texture it is (zone_models: water / lava at a speed of its own)


def _tex_suffix(sp):
    """A road's own textures as a look key suffix ('' when none): '|<road>|<verge>|<wall>' (empty parts: its look's),
    then its textures' sizes ("tex_size": [[w, h] road, verge, wall]) as '#w,h,w,h,w,h' when any is not 1."""
    own = [str(sp.get(k) or '') for k in ROAD_TEX_KEYS]
    s = '|' + '|'.join(own) if any(own) else ''
    ts = sp.get('tex_size')
    v = [1.0] * 6
    if ts:
        v = [max(0.05, float(ts[q][c])) for q in range(3) for c in range(2)]
    import trackworld as Wd
    tm = sp.get('tex_move')
    mv = [Wd.mv_of(tm[q]) if isinstance(tm, list) and q < len(tm) else None for q in range(3)]
    if any(abs(x - 1.0) > 1e-6 for x in v) or any(mv):           # (moved / turned: '@u,v,deg' each, after the sizes)
        s += '#' + ','.join('%g' % x for x in v)
        if any(mv):
            s += '@' + ','.join('%g' % x for m in mv for x in (m or (0, 0, 0)))
    return s


def apply_looks(project, specs, TT, log):
    """The roads' and the ground's looks (themes.json "look"): "look" of the project (every road; default the
    Suburbs circuit: the generated textures), "look" of a road (that road's pieces), "ground_look" (the terrain;
    default the project's). Sets testtrack.LOOKS / PIECE_LOOK, the collision materials (the project's look) and
    trackworld.GRASS; returns the stock texture names they need (copied by the tex_add recipe)."""
    import trackworld as Wd
    th = themes()
    TT.LOOKS, TT.PIECE_LOOK, TT.PIECE_MAT = None, None, None
    TT.MAT_ROAD, TT.MAT_GRASS, TT.MAT_WALL = 13, 8, 12
    Wd.GRASS = 'sub_grass1'
    key = project.get('look') or 'suburbs'
    gkey = project.get('ground_look') or key
    # a trail (road "edge": "trail"): its look's road texture ("trail" if the theme has one; TRAIL_TEX for the
    # generated circuit road) and the ground's texture on its verge
    keys = [('trail:' if sp.get('edge') == 'trail' else '') + (sp.get('look') or key) + _tex_suffix(sp) + ('~' if sp.get('tex_stretch') else '')
            for sp in specs]                                 # ('~': "tex_stretch", its textures stretched across as made)
    _TEX_FROM.clear()
    _TEX_AS.clear()
    for sp in specs:
        for k in ROAD_TEX_KEYS:
            v = str(sp.get(k) or '')
            if ':' in v:
                _TEX_FROM[v.split(':')[-1]] = v.split(':')[0]
    of_index = {sp.get('_index', i): i for i, sp in enumerate(specs)}   # (EXTRA's owners are project road indices)
    base = tuple((th.get(key) or th['suburbs'])['look']['mat'])
    gm = ground_mat(project)
    mats = [road_mats(th, k.rstrip('~').split('#')[0].split('|')[0], gkey, sp.get('surface'), sp.get('verge_surface'), gm) for k, sp in zip(keys, specs)]
    if any(m != base for m in mats):
        TT.PIECE_MAT = lambda o: mats[0] if o is None else mats[of_index[o]] if o in of_index else base
        log('surfaces: ' + ', '.join('road %d %s' % (sp.get('_index', i) + 1, '/'.join(MAT_NAMES.get(x, str(x)) for x in m))
                                     for i, (sp, m) in enumerate(zip(specs, mats))))
    if key == 'suburbs' and gkey == 'suburbs' and all(k.rstrip('~') == 'suburbs' for k in keys):
        return set()                                         # (the circuit as it always was)

    def look(k):
        # (not '~' - "tex_stretch" off: the road's and verge's textures square, their u scaled as v: trackroads quads
        # gives u in v's units; then its textures' sizes)
        sq = not k.endswith('~')
        k = k.rstrip('~')
        sz = None
        mv = None
        if '#' in k:                                         # (its textures' sizes: the repeats that much bigger)
            k, sz = k.rsplit('#', 1)
            if '@' in sz:                                    # (... moved / turned: testtrack's uvs (su, sv, u, v, deg))
                sz, mv = sz.split('@', 1)
        names, uvs = base_look(k)
        if sq:
            uvs = ((uvs[0][1], uvs[0][1]), (uvs[1][1], uvs[1][1]), uvs[2])
        if sz:
            v = [float(x) for x in sz.split(',')]
            uvs = tuple((uvs[i][0] / v[2 * i], uvs[i][1] / v[2 * i + 1]) for i in range(3))
        if mv:
            m = [float(x) for x in mv.split(',')]
            uvs = tuple(tuple(uvs[i][:2]) + tuple(m[3 * i:3 * i + 3]) for i in range(3))
        return names, uvs

    def base_look(k):
        if '|' in k:                                         # (a road's own textures over its look's; LOOK_UV scales)
            base, own = k.split('|')[0], k.split('|')[1:]
            names, uvs = base_look(base)
            slots = ('road', 'verge', 'wall')
            return (tuple(own[i].split(':')[-1] if own[i] else names[i] for i in range(3)),
                    tuple(tuple(LOOK_UV[slots[i]]) if own[i] else uvs[i] for i in range(3)))
        if k.startswith('trail:'):
            L = (th.get(k[6:]) or th['suburbs'])['look']
            G = (th.get(gkey) or th['suburbs'])['look']
            road = L.get('trail') or (L['road'] if not L['road'].startswith('tt_') else TRAIL_TEX)
            uv = L.get('uv', {}) if not L['road'].startswith('tt_') else {}
            return ((road.split(':')[-1], G['ground'].split(':')[-1], L['wall'].split(':')[-1]),
                    (tuple(uv.get('road', LOOK_UV['road'])), LOOK_UV['verge'], tuple(uv.get('wall', LOOK_UV['wall']))))
        L = (th.get(k) or th['suburbs'])['look']
        uv = L.get('uv', {})
        return (tuple(L[x].split(':')[-1] for x in ('road', 'verge', 'wall')),
                tuple(tuple(uv.get(x, LOOK_UV[x])) for x in ('road', 'verge', 'wall')))
    order = []
    for k in [key] + keys:
        if k not in order:
            order.append(k)
    TT.LOOKS = [look(k) for k in order]
    idx = {k: i for i, k in enumerate(order)}

    def piece_look(kind, k):
        if kind == 'seg':
            return idx[keys[0]]
        o = TT.EXTRA.owner[k] if TT.EXTRA is not None and k < len(TT.EXTRA.owner) else -1
        return idx[keys[of_index[o]]] if o in of_index and o >= 0 else idx[key]
    TT.PIECE_LOOK = piece_look
    TT.MAT_ROAD, TT.MAT_GRASS, TT.MAT_WALL = (th.get(key) or th['suburbs'])['look']['mat']
    Wd.GRASS = (th.get(gkey) or th['suburbs'])['look']['ground'].split(':')[-1]
    names = {n for lt, _ in TT.LOOKS for n in lt} | {Wd.GRASS}
    log('looks: roads %s, ground %s' % (', '.join(order), gkey))
    if _TEX_FROM:
        log('own road textures: %s' % ', '.join('%s (%s)' % (n, lv) for n, lv in sorted(_TEX_FROM.items())))
    return {n for n in names if not n.startswith('tt_')}


MAT_NAMES = {13: 'stone', 17: 'dirt', 16: 'sand', 23: 'snow', 7: 'wood', 18: 'gravel', 35: 'mud', 24: 'ice', 8: 'grass',
             12: 'brick'}


def road_mats(th, k, gkey, surface=None, verge_surface=None, gmat=None):
    """(road, verge, wall) collision materials of a road of look `k` ('trail:<look>' for a trail; `gkey` the ground's
    look, `gmat` the open ground's material: a trail's verge is the ground), its road material `surface` and its
    verges' `verge_surface` (SURFACES) if given."""
    if k.startswith('trail:'):
        L = (th.get(k[6:]) or th['suburbs'])['look']
        G = (th.get(gkey) or th['suburbs'])['look']
        generated = L['road'].startswith('tt_') and not L.get('trail')
        road = (th.get('farmland') or {'look': {'mat': [17]}})['look']['mat'][0] if generated else L['mat'][0]
        m = [road, G['mat'][1] if gmat is None else gmat, L['mat'][2]]
    else:
        m = list((th.get(k) or th['suburbs'])['look']['mat'])
    if surface in SURFACES:
        m[0] = SURFACES[surface]
    if verge_surface in SURFACES:
        m[1] = SURFACES[verge_surface]
    return tuple(m)


def place_deco(objects, net, TT, log):
    """The project's houses and plants (Auto Populate, or placed by hand): {"type": "house", "x", "z", "yaw", "w", "d",
    "floors", "roof", "wall_tex", "roof_tex", "window_tex"} built by trackdeco.house_at (Suburbs' textures, its walls
    solid) on the surface / terrain there; {"type": "plant", "atomic", "x", "z", "yaw", "scale"}: one of Suburbs' own
    props (trackworld TREES / SHRUBS / SMALL / EXTRAS: atomics the level keeps) on the terrain, as the automatic
    scatter places them. Sets testtrack.HOUSES / PLANTS when there are any; returns the houses' footprints
    [(x, z, radius)] (the podium keeps clear of them)."""
    import trackdeco as D
    import trackworld as Wd
    hs = [o for o in objects if o.get('type') == 'house']
    ps = [o for o in objects if o.get('type') == 'plant' and obj_visible(o)]   # (nothing hits a plant: an invisible one is not there)
    fp = []
    TT.FOREIGN_PLANTS = []
    if not hs and not ps:
        return fp
    fr_all, pad, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None

    def ground(x, z):
        hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
        return max(hits) if hits else Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0]

    def house_y(o, x, z):
        """where the editor stands the house (its "y", main.cpp house_faces); else the surface there. (2026-12-12, user:
        invisible walls lined up with a house's roof "go way higher" in game - the house was put on the road under
        it, 2 lower than drawn)"""
        return float(o['y']) if 'y' in o else ground(x, z)
    if hs:
        TT.HOUSES = []
        for o in hs:
            x, z = float(o.get('x', 0)), float(o.get('z', 0))
            W, Dp = max(6.0, float(o.get('w', 24))), max(6.0, float(o.get('d', 16)))
            TT.HOUSES.append(D.house_at(x, house_y(o, x, z), z, math.radians(float(o.get('yaw', 0))), W, Dp,
                                        max(1, min(6, int(o.get('floors', 3)))), float(o.get('roof', 7)),
                                        int(o.get('wall_tex', 0)), int(o.get('roof_tex', 0)), int(o.get('window_tex', 0))))
            hrt = {k.lower(): nm for k, (l_, nm) in obj_retex(o).items()}
            if hrt:                                     # (its own textures: the faces' names swapped)
                faces, col = TT.HOUSES[-1]
                TT.HOUSES[-1] = ([(hrt.get(f[0].lower(), f[0]),) + tuple(f[1:]) for f in faces], col)
            roll, pitch = obj_roll(o), obj_pitch(o)
            if roll or pitch:                           # (the editor's Rotation: tipped / turned over about its box, kept
                faces, col = TT.HOUSES[-1]              #  centred, sitting where it was - the editor's house_turn)
                gy, fl = house_y(o, x, z), max(1, min(6, int(o.get('floors', 3))))
                fx, fz = math.sin(math.radians(float(o.get('yaw', 0)))), math.cos(math.radians(float(o.get('yaw', 0))))
                lx, lz = fz, -fx

                def G0(p, x=x, gy=gy, z=z, lx=lx, lz=lz, fx=fx, fz=fz):
                    return (x + lx * p[0] + fx * p[2], gy + p[1], z + lz * p[0] + fz * p[2])
                lo = (-W / 2 - 1, 0.0, -Dp / 2 - 1)
                hi = (W / 2 + 1, fl * 7.0 + 1.0 + float(o.get('roof', 7)), Dp / 2 + 1)
                G1, Rt = roll_place(G0, lo, hi, (fx, fz), roll, (x, gy, z), pitch)

                def turn(w, x=x, gy=gy, z=z, lx=lx, lz=lz, fx=fx, fz=fz, G1=G1):
                    dx, dz = w[0] - x, w[2] - z
                    return G1((dx * lx + dz * lz, w[1] - gy, dx * fx + dz * fz))
                faces = [(f[0], tuple(turn(w) for w in f[1]), f[2], Rt(f[3]), f[4]) + tuple(f[5:]) for f in faces]
                col = [tuple(turn(w) for w in q) for q in col]
                TT.HOUSES[-1] = (faces, col)
                log('house at (%.0f, %.0f): tipped %g, turned over %g' % (x, z, pitch, roll))
            if not obj_visible(o):                      # (invisible: its walls only)
                TT.HOUSES[-1] = ([], TT.HOUSES[-1][1])
            fp.append((x, z, math.hypot(W, Dp) / 2 + 4))
    TT.FOREIGN_PLANTS = []
    if ps:
        table = {a: (r, h, kind) for a, r, h, kind, _ in Wd.TREES + Wd.SHRUBS + Wd.SMALL + Wd.EXTRAS}
        draws = theme_draws()
        plants = []
        for o in ps:
            lv = o.get('level') or 'r04_suburbs'
            if lv != 'r04_suburbs':                          # another track's: copied (place_scenery, trm_add)
                x, z = float(o.get('x', 0)), float(o.get('z', 0))
                a = int(o.get('atomic', -1))
                TT.FOREIGN_PLANTS.append((lv, a, x, Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0] - 0.3, z,
                                          math.radians(float(o.get('yaw', 0))), max(0.2, min(4.0, float(o.get('scale', 1.0)))),
                                          draws.get((lv, a), 400.0)))
                continue
            a = int(o.get('atomic', -1))
            if a not in table:
                log('plant: atomic %d is not one of the kept props; left out' % a)
                continue
            r, h, kind = table[a]
            plants.append((a, float(o.get('x', 0)), float(o.get('z', 0)), math.radians(float(o.get('yaw', 0))),
                           max(0.2, min(4.0, float(o.get('scale', 1.0)))), r, h, kind))

        def put(tr2, clear):                                 # (clear[-1]: the podium; houses are the user's to place)
            return [(a, x, Wd.height(tr2, x, z, TT.VERGE, TT.VERGE_RISE)[0] - 0.3, z, yaw, sc, r * sc, h * sc, kind)
                    for a, x, z, yaw, sc, r, h, kind in plants
                    if all(math.hypot(x - cx, z - cz) > cr + r * sc * 0.5 for cx, cz, cr in clear[-1:])]
        if plants:
            TT.PLANTS = put
    log('houses %d, plants %d (placed)' % (len(hs), len(ps)))
    return fp


# placed ambient sounds (object "sound", "kind"): a stock world bank's looping samples (EntitySound, m_bLooping, started by
# the level's LevelLoaded, as the stock tracks' waterfalls and windmills). Full volume within the sample's own distance
# (its FSB3 header: 20-100), fading past it. The world bank picks them up like every other sample (world_bank).
AMBIENT_SOUNDS = {
    'lake': 'env_water_lake_01.wav', 'river': 'env_water_river_01.wav', 'stream': 'env_water_stream_01.wav',
    'waterfall': 'env_water_waterfall.wav', 'geyser': 'wld_gyser.wav', 'lava_flow': 'env_lava_flow.wav',
    'lava_erupt': 'env_lavaerupt_explode_01.wav', 'windmill': 'wld_windmill.wav', 'waterwheel': 'wld_waterwheel.wav',
    'bigwheel': 'wld_swamp_bigwheel.wav', 'cyclone': 'wld_cyclone.wav', 'crowd': 'wld_crowd_cheer.wav',
    'beans': 'wld_beans_cheer.wav', 'fireworks': 'wld_fireworks01.wav', 'flute': 'wld_piedpiper_fluteloop.wav',
    'rats': 'wld_piedpiper_rats.wav', 'boulder': 'wld_boulder_roll.wav', 'cart': 'wld_horsecart_anim_01.wav',
    'bubbling': 'wld_magicpotionbubble.wav'}
# one-shot sounds (object "sound", "kind"): stock world-bank samples without a loop (gates, drawbridges, avalanches,
# creatures' calls), played once each time they start (best started by an area: every racer who drives in)
ONESHOT_SOUNDS = {
    'floodgate': 'wld_floodgate_open.wav',
    'drawbridge': 'wld_drawbridge_anim_01.wav',
    'drawbridge_shut': 'wld_drawbridge_closed_01.wav',
    'trapdoor': 'wld_trapdoor_open.wav',
    'lever': 'wld_switch.wav',
    'boot': 'wld_boot_open.wav',
    'frog': 'wld_giantfrog.wav',
    'sheep': 'wld_dynobj_sheep01.wav',
    'log_swing': 'wld_swinglog_swing_01.wav',
    'log_hit': 'wld_swinglog_hit_01.wav',
    'avalanche': 'wld_avalanche_hit01.wav',
    'rock_impact': 'dyn_rock_impact01.wav',
    'lavaball_launch': 'env_lavaball_launch.wav',
    'lavaball_hit': 'env_lavaball_hit.wav',
    'statue_hammer': 'wld_knightstatue_wack.wav',
    'chandelier': 'wld_chand_hit_01.wav',
    'ice_crack': 'wld_ice_impact01.wav',
    'splat': 'wld_dynobj_splat_01.wav',
    'pottery': 'wld_dynobj_potterysmash_01.wav',
    'ghost': 'crt_ghost_alert_01.wav',
    'evil_tree': 'crt_eviltree_attack_01.wav',
    'troll': 'crt_troll_alert_01.wav',
    'peasant': 'crt_peasant_alert_01.wav',
    'knight': 'crt_ffapd_alert_01.wav',
    'giant_step': 'crt_mongo_step01.wav',
}
# a one-shot's other recordings (the stock banks' _02 / _03 of the same sound): started by an area, the variants take
# turns (an EntityAccumulator per variant counting the racers who drive in; the game has no random pick), or with
# "variant_order": "random" race (an EntityTimer per variant with a random time; the first to fire plays its own)
ONESHOT_VARIANTS = {
    'sheep': ['wld_dynobj_sheep02.wav'],
    'log_swing': ['wld_swinglog_swing_02.wav'],
    'avalanche': ['wld_avalanche_hit02.wav', 'wld_avalanche_hit03.wav'],
    'rock_impact': ['dyn_rock_impact02.wav', 'dyn_rock_impact03.wav'],
    'ice_crack': ['wld_ice_impact02.wav', 'wld_ice_impact03.wav'],
    'splat': ['wld_dynobj_splat_02.wav'],
    'evil_tree': ['crt_eviltree_attack_02.wav'],
    'peasant': ['crt_peasant_alert_02.wav'],
    'knight': ['crt_ffapd_alert_02.wav'],
    'giant_step': ['crt_mongo_step02.wav'],
}
SOUND_RISE = 4.0             # a placed sound's height above the ground / road there
RANDOM_TIME = (0.0, 0.1)     # "variant_order": "random": each recording's timer draws a time in this range (seconds)

# Movers (LEVEL_EDITOR_PLAN 4.12, Phase 5): the stock tracks' moving pieces, as EntityWorldAnimation blocks of our own
# (their models and collision hulls are the game's shared files, models| / modelscommon|; textures by tex_add). Their
# one clip ("idle") goes from closed to open: ResumeForward opens, ResumeBackward closes (as Swamp's trapdoor).
#   floodgate: Fiona's Castle gate, 13.8 wide, 15.4 high, 0.8 thick (its .col hull); rises 15 in 2 s
#   trapdoor:  Swamp's trapdoor, 15.9 x 19.3 floor (two leaves), the leaves swing down 90 degrees in 0.5 s
#   bridge:    Suburbs' drawbridge, 64 long (two 32 x 32 halves), both halves tilt up about 40 degrees in 8 s
# (decoded 2026-12-03: trmclips reads them since the [7] table fix; .col hulls: little-endian, 8 corners each)
MOVERS = {
    'floodgate': {'model': 'AnimFionaFloodgate', 'col': 'AnimFionaFloodgate', 'sound': 'wld_floodgate_open.wav',
                  'leaves': [('x_AnimFionaFloodgate', 0, 0)]},
    'trapdoor': {'model': 'AnimSwampTrapdoor', 'col': 'AnimSwampTrapDoor', 'sound': 'wld_trapdoor_open.wav',
                 'leaves': [('x_trapdoor1', 0, -1), ('x_trapdoor2', 1, 1)]},
    'bridge': {'model': 'AnimSuburbsBridge', 'col': 'AnimSuburbsBridge', 'sound': 'wld_drawbridge_closed_01.wav',
               'leaves': [('x_bottom1', 7, -1), ('x_bottom', 4, 1)], 'reverse': True},
    # a moving object (2026-12-14, user: "custom moveable objects. Where the object can be chosen and the way it moves"):
    # the floodgate's one-bone model carrying any look - a stock level model ("level" + "atomic", "scale"), the
    # modder's own ("model"), or the gate's own - and a clip made from its "motion" keys (mover_clips), playing once /
    # back and forth (PingPong) / round and round (Repeat) from the race start or when set off; no sounds
    'object': {'model': 'AnimFionaFloodgate', 'col': 'AnimFionaFloodgate', 'sound': None,
               'leaves': [('x_AnimFionaFloodgate', 0, 0)], 'object': True},
}
# 'leaves': the parts a model of its own is cut into (mover_models): (bone name, its atomic, the half it takes: -1 behind
# the mover's middle, 1 in front, 0 all); the bridge's other atomics (beams, chains) are left empty then.
# 'reverse': the stock clip raises the drawbridge (2 s wait, 6 s to 30 degrees), so ours plays it backwards: shut =
# raised (the way closed, as a shut gate), open = lowered (mover_clips); the leaves turn from 0 s to 8 s
def mover_size(o):
    """The drawbridge's size: 1 = the stock bridge (32 wide, 64 between the hinges), 0.4 .. 2.5."""
    try:
        return min(2.5, max(0.4, float(o.get('size', 1.0))))
    except (TypeError, ValueError):
        return 1.0


def mover_place(o, k, x, y, z, fx, fz):
    """A gate / trapdoor / drawbridge tipped or turned over (the editor's Rotation; user 2026-12-27: "you can't rotate
    the opening and closing bridge upside down"): (its entity's place, its rows side / up / front), or None when it
    stands as usual. Turned about its middle over its spot (track.h mover_pivot: the gate's half height, the middle of
    a floor's thickness; a model of its own: half its height); the entity's Transform turns its look, its movement and
    its hulls together (unlike a scale, which racers' hits ignore)."""
    pitch, roll = obj_pitch(o), obj_roll(o)
    if not pitch and not roll:
        return None
    kind = o.get('kind')
    h = _MOINFO.get(k, {}).get('h') if k in _MESHES else None
    if kind == 'floodgate':
        py = h / 2 if h else MOVER_GATE_H / 2
    else:
        py = (-h / 2 if h else -1.0 if kind == 'bridge' else 0.4) * (mover_size(o) if kind == 'bridge' else 1.0)
    p, r = math.radians(pitch), math.radians(roll)       # Ry(face) Rx(pitch) Rz(roll), as the pads' (boost)
    cp, sp, cr, sr = math.cos(p), math.sin(p), math.cos(r), math.sin(r)
    mm = lambda A, B: [[sum(A[i][j] * B[j][c] for j in range(3)) for c in range(3)] for i in range(3)]
    M = mm(((fz, 0.0, fx), (0.0, 1.0, 0.0), (-fx, 0.0, fz)),
           mm(((1.0, 0.0, 0.0), (0.0, cp, -sp), (0.0, sp, cp)), ((cr, -sr, 0.0), (sr, cr, 0.0), (0.0, 0.0, 1.0))))
    R = [tuple(M[i][c] for i in range(3)) for c in range(3)]
    return (x - py * R[1][0], y + py - py * R[1][1], z - py * R[1][2]), R


BRIDGE_RISE = (2.0, 8.0, 30.0)  # the stock bridge clip: its chains' first 2 s (their first key is a stray spot), its length, the leaves' angle at the end
LEVER_MODEL = 'AnimSwitchLever'
HOLD_ZONE = (7.0, 4.0)       # a gate's hold zone: half across, half along (on the way to the gate, where it leaves the other)
HOLD_AHEAD = 10.0            # ... this far on from that way's first racing-line section
LEVER_ZONE = (6.0, 5.0, 6.0)  # a lever's zone: half sizes across, up, along (a racer driving into it pulls the lever)
SOUND_AREA_H = 24.0          # the height of a sound's trigger area (from 2 under the ground / road there)


def object_height(net, x, z):
    """A placed object's height: the highest road / verge / room surface there, else the nearest road's height."""
    hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
    if hits:
        return max(hits)
    best = min(((math.hypot(p[0] - x, p[2] - z), p[1]) for a in net.roads for p in a.c), default=(0, 0.0))
    return best[1]


# links (the editor's Logic nodes, the Advanced view): {"from": ref, "out": pin, "to": ref, "in": pin}, ref "race", "o<id>"
# (an object's "id") or "h<id>" (a hazard's); each becomes one CONNECTIONS line. Pins in plain words -> (entity name,
# its output / input); %d is the object's (or hazard's) index. A "back" or "ends" needs the lever's / timer's time.
LINK_OUT = {
    'race': {'starts': ('AnimStartFlags_AnimStartFlags', 'EntityWorldAnimation_Output_AnimFinished'),
             'loaded': ('LEVEL_LEVEL', 'EntityLevel_Output_LevelLoaded')},
    'lever': {'pulled': ('LeverZone_SNCL%d', 'EntityAreaTrigger_Output_Enter'), 'back': ('LeverTime_SNCL%d', 'EntityTimer_Output_Trigger')},
    'breakable': {'smashed': ('DestProp_SNCO%d', 'EntitySimpleDestructible_Output_DestructionStarted'),
                  'broken': ('DestProp_SNCO%d', 'EntitySimpleDestructible_Output_DestructionEnded')},
    'timer': {'fires': ('Clock_SNCT%d', 'EntityTimer_Output_Trigger'), 'ends': ('ClockOn_SNCT%d', 'EntityTimer_Output_Trigger')},
    'counter': {'reached': ('Counter_SNCC%d', 'EntityAccumulator_Output_Equals')},
    'mover': {'done': ('Mover_SNCM%d', 'EntityWorldAnimation_Output_AnimFinished')},
    'launch': {'used': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Output_BoostPlayer')},
    'boost': {'used': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Output_BoostPlayer')},
    'item': {'picked': ('PickupItem_SNCO%d', 'EntityPickup_Output_PickedUp')},
    'potion': {'picked': ('PickupItem_SNCO%d', 'EntityPickup_Output_PickedUp')},
    'spin': {'hit': ('SpinoutTrigger_SNC%d', 'EntitySpinoutTrigger_Output_HitDetected')},
    'pit': {'fell': ('AreaTrigger_SNCPIT%d', 'EntityAreaTrigger_Output_Enter')},
}
LINK_IN = {
    'lever': {'arm': ('LeverZone_SNCL%d', 'EntityAreaTrigger_Input_Activate'), 'disarm': ('LeverZone_SNCL%d', 'EntityAreaTrigger_Input_Deactivate')},
    'breakable': {'smash': ('DestProp_SNCO%d', 'EntitySimpleDestructible_Input_Destroy')},
    'timer': {'start': ('Clock_SNCT%d', 'EntityTimer_Input_Start'), 'stop': ('Clock_SNCT%d', 'EntityTimer_Input_Stop')},
    'counter': {'add': ('Counter_SNCC%d', 'EntityAccumulator_Input_Increment'), 'take': ('Counter_SNCC%d', 'EntityAccumulator_Input_Decrement')},
    'mover': {'open': ('Mover_SNCM%d', 'EntityWorldAnimation_Input_ResumeForward'), 'close': ('Mover_SNCM%d', 'EntityWorldAnimation_Input_ResumeBackward'),
              'flip': ('Mover_SNCM%d', 'EntityWorldAnimation_Input_ReverseAndResume')},
    'launch': {'on': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Input_TurnOn'), 'off': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Input_TurnOff')},
    'boost': {'on': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Input_TurnOn'), 'off': ('BoostTrigger_SNCO%d', 'EntityBoostTrigger_Input_TurnOff')},
    'item': {'respawn': ('PickupItem_SNCO%d', 'EntityPickup_Input_Enable')},
    'potion': {'respawn': ('PickupItem_SNCO%d', 'EntityPickup_Input_Enable')},
    'sound': {'play': ('Sound_SNCS%d', 'EntitySound_Input_Play'), 'stop': ('Sound_SNCS%d', 'EntitySound_Input_Stop')},
    'effect': {'start': ('Effect_SNCE%dE', 'EntityParticleEmitter_Input_Start'), 'stop': ('Effect_SNCE%dE', 'EntityParticleEmitter_Input_Stop')},
    'spin': {'on': ('SpinoutTrigger_SNC%d', 'EntitySpinoutTrigger_Input_Activate'), 'off': ('SpinoutTrigger_SNC%d', 'EntitySpinoutTrigger_Input_Deactivate')},
}


def linked_on(links):
    """ids ("o<id>" / "h<id>" -> id) that a link turns on: those pads and spin patches start off"""
    out = set()
    for L in links or []:
        r = str(L.get('to', ''))
        if L.get('in') == 'on' and r[:1] in 'oh' and r[1:].lstrip('-').isdigit():
            out.add(int(r[1:]))
    return out


_PKINDS = {}


def particle_kinds(game):
    """The particle effects the game knows (EntityParticleEmitter's m_nParticleParametersType list)."""
    if 'k' not in _PKINDS:
        t = game.get('common/globals/template_particles.txt').decode('latin1')
        i = t.find('m_nParticleParametersType')
        j = t.find('}', i)
        _PKINDS['k'] = set(re.findall(r'^\s*(\w+)', t[t.find('{', i) + 1:j], re.M))
    return _PKINDS['k']


UNUSED_KINDS = {                 # object "unused": kind -> (class, its area trigger sub-block or None); template.txt
    'mine': ('EntityMine', None),                                     # a pumpkin bomb that goes off when touched
    'oilslick': ('EntityOilSlick', 'EntityAreaTrigger m_pEntityAreaTrigger'),
    'sewerrat': ('EntitySewerRat', None),                             # (its model CreatureRat.trm is not in the game)
    'vulture': ('EntityVulture', None),                               # (CreatureWitch.trm is not in the game)
    'switch': ('EntitySwitch', None),                                 # (DynSwitchOn / Off, AnimSwitch not in the game)
    'particles': ('EntityParticleTrigger', 'EntityAreaTrigger m_pAreaTrigger'),
    'glow': ('EntityGlowVolume', 'EntityClientAreaTrigger m_pAreaTrigger'),
    'dismount': ('EntityVehicleDismount', 'EntityAreaTrigger m_pAreaTrigger'),   # (AnimParkingPointer.trm not in it)
}


def object_entities(ent, objects, net, stock_ent, log, boxes=None, foreign=None, game=None, links=None):
    """The project's placed objects as entities, inside PLACEMENTS (Phase 2, LEVEL_EDITOR_PLAN 4.9 / 4.11):
      item / potion   EntityPickup (category Item / Powerup); "force" 1-16 = always that item (m_bForceType,
                      m_uType); "respawn" -1 = never comes back (m_bRespawnAutomatically 0), N > 0 = comes back N
                      times (m_uRespawnCount), 0 = as usual;
      row             count (2-6) item boxes across, spacing apart, square to "yaw" (the road's direction);
      boost           a blue speed pad (EntityBoostTrigger, 250 km/h), size = its half width;
      launch          a purple boost aimed (EntityFrame) at the top of the arc to its target (tx, ty, tz);
      breakable       a stock breakable (Suburbs' blocks: SUBURBS_BREAKABLES; others need recipes, later);
      knight          a knight walking round its "path" ([[x, z], ...]) and chasing racers who come near;
      sound           an ambient sound: "kind" (AMBIENT_SOUNDS: they loop; ONESHOT_SOUNDS: once) or "sample" (a world-bank
                      sample; "loop": false if it has no loop of its own), SOUND_RISE above its point; "start": "enter"
                      with "area" {"x", "z", "w", "d" (half sizes), "yaw"}: started when a racer drives into that box
                      (an EntityAreaTrigger SOUND_AREA_H high; a one-shot again by every racer), else at the level's start;
                      a one-shot with ONESHOT_VARIANTS started by an area: its recordings take turns ("variants": false:
                      the first only; "variant_order": "random": a random one each time, up to RANDOM_TIME later).
    Positions are game space; y is found on the road / ground (object_height) unless given. yaw: degrees, forward
    = (sin, cos) in x, z. The .ent stores X negated."""
    if not objects:
        return ent
    import trackroads as TR
    T, N = '\t', '\n'
    F = (-1.0, 1.0, 1.0)

    def transform(x, y, z, fx=0.0, fz=1.0, ind=2, s=1.0):
        R = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]
        rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] * s for c in range(3)) for r in range(3)]
        return (T * ind + 'Transform' + N + T * ind + '{' + N + ''.join(T * (ind + 1) + r + N for r in rows) +
                T * (ind + 1) + '%.6f %.6f %.6f 1.000000' % (-x, y, z) + N + T * ind + '}' + N)
    ident = transform(0, 0, 0, 0, 1, 3).replace('-0.000000', '0.000000')
    tmpl = {}
    for m in re.finditer(r'(\tEntitySimpleDestructible \|_ENTITIES\|\S+\s*\{.*?\n\t\})', stock_ent, re.S):
        mm = re.search(r'm_szGraphicsModelName = "models\|(\w+)\.trm"', m.group(1))
        if mm and mm.group(1) not in tmpl:
            tmpl[mm.group(1)] = m.group(1)
    blocks, conns = [], []

    def pickup(name, x, y, z, o):
        cat = 'Powerup' if o.get('type') == 'potion' or o.get('potion') else 'Item'
        f = int(o.get('force', 0) or 0)
        if boxes is not None and cat == 'Item' and f not in ITEM_NAMES and f != ONE_THROW:     # (item odds: a box that rolls)
            boxes.append((x, y + 3.0, z, int(o.get('odds', -1))))
        rs = int(o.get('respawn', 0) or 0)
        sz = round(max(0.2, min(5.0, float(o.get('scale', 1.0)))), 4)   # (its size: the port scales its model, sizes.txt;
        if f == ONE_THROW and cat == 'Item':             # (Clobberin' Time, one throw: the game's 15, its box listed for the
            _SINGLES.append((x, y + 3.0 * sz, z))        #  port (itemodds.txt "single"), which gives it 1 use)
            f = 15
        if sz != 1.0:                                                    #  the game draws it at its stock size whatever
            _SPOTS.append((x, y + 3.0 * sz, z, sz))                      #  its Transform says)
        b = T + 'EntityPickup |_ENTITIES|' + name + N + T + '{' + N + transform(x, y + 3.0 * sz, z)
        if rs > 0:
            b += T * 2 + 'u32 m_uRespawnCount = %d' % rs + N
        if rs < 0:
            b += T * 2 + 'TSEBool m_bRespawnAutomatically = 0' + N
        if f in ITEM_NAMES:
            b += T * 2 + 'u32 m_uType = %d' % f + N + T * 2 + 'TSEBool m_bForceType = 1' + N
        if sz != 1.0:                                    # (where racers pick it up: its sphere scaled, pickup_cols)
            _PCOLS.add(sz)
            b += (T * 2 + 'EntityDynamicObject m_pDynamicObject' + N + T * 2 + '{' + N +
                  T * 3 + 'text m_szCollisionModelName = "levelscommon|%s/%s_p%d.col"' % (_LEVEL[0], _LEVEL[0], round(sz * 100)) + N +
                  T * 2 + '}' + N)
        b += T * 2 + 'enum m_uCategory = %s' % cat + N + T + '}' + N
        return b

    def transform_rows(x, y, z, R, ind=2):
        """transform with its rows given (project space: side, up, front)"""
        rows = ['%.6f %.6f %.6f 0.000000' % tuple(R[r][c] * F[c] * F[r] + 0.0 for c in range(3)) for r in range(3)]
        return (T * ind + 'Transform' + N + T * ind + '{' + N + ''.join(T * (ind + 1) + r + N for r in rows) +
                T * (ind + 1) + '%.6f %.6f %.6f 1.000000' % (-x, y, z) + N + T * ind + '}' + N)

    def boost(name, x, y, z, fx, fz, half, frame=None, on=True, hidden=False, pitch=0.0, roll=0.0, back=False):
        # back: turned round about its up (its side and front negated) - a speed pad's glow arrows point along its -z
        # in the game (user 2026-12-09: "Pixie dust boosts arrows point the wrong way"; pads boost from either way:
        # "boost pad option 'works from any direction' ... they already work like that normally", option removed)
        if pitch or roll:                            # (tipped / turned over: the editor's obj_rot Ry(face) Rx(pitch) Rz(roll),
            p, r = math.radians(pitch), math.radians(roll)   # its rows the turned side, up, front; 2 up along its own up)
            cp, sp, cr, sr = math.cos(p), math.sin(p), math.cos(r), math.sin(r)
            Ry = ((fz, 0.0, fx), (0.0, 1.0, 0.0), (-fx, 0.0, fz))
            Rx = ((1.0, 0.0, 0.0), (0.0, cp, -sp), (0.0, sp, cp))
            Rz = ((cr, -sr, 0.0), (sr, cr, 0.0), (0.0, 0.0, 1.0))
            mm = lambda A, B: [[sum(A[i][k] * B[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
            M = mm(Ry, mm(Rx, Rz))
            R = [tuple(M[i][c] for i in range(3)) for c in range(3)]
            if back:
                R = [tuple(-v for v in R[0]), R[1], tuple(-v for v in R[2])]
            tr = transform_rows(x + 2.0 * R[1][0], y + 2.0 * R[1][1], z + 2.0 * R[1][2], R)
        else:
            tr = transform(x, y + 2.0, z, -fx if back else fx, -fz if back else fz)
        b = (T + 'EntityBoostTrigger |_ENTITIES|' + name + N + T + '{' + N + tr +
             T * 2 + 'EntityAreaTrigger m_pAreaTrigger' + N + T * 2 + '{' + N + ident +
             T * 3 + 'TSEVec4 m_v4Extent = %.6f 6.000000 4.000000 0' % half + N + T * 2 + '}' + N +
             (T * 2 + 'Entity m_pBoostJumpFrame = |_ENTITIES|' + frame if frame else T * 2 + 'fp32 m_fBoostSpeedKmH = 250.000000') +
             N + ('' if on else T * 2 + 'TSEBool m_bOn = 0' + N) +          # (off: until a lever turns it on)
             (T * 2 + 'TSEBool m_bDisableParticles = 1' + N if hidden else '') +     # (no glow: Swamp's hidden launchers)
             T + '}' + N)
        return b
    worked = {int(i) for q in objects if q.get('type') in ('lever', 'breakable', 'timer') for i in q.get('opens', [])}   # ids levers / breakables / timers work: pads start off
    links = [L for L in links or [] if isinstance(L, dict)]
    worked |= linked_on(links)
    by_id = {int(q['id']): j for j, q in enumerate(objects) if isinstance(q.get('id'), (int, float))}
    linked = {by_id.get(int(str(L.get(e, ''))[1:]), -1) for L in links for e in ('from', 'to')
              if str(L.get(e, ''))[:1] == 'o' and str(L.get(e, ''))[1:].lstrip('-').isdigit()}
    started = {by_id.get(int(str(L.get('to', ''))[1:]), -1) for L in links if L.get('in') == 'start'
               and str(L.get('to', ''))[:1] == 'o' and str(L.get('to', ''))[1:].lstrip('-').isdigit()}
    spins = {hz.id: hz for hz in getattr(net, 'hazards', []) if hz.kind == 'spin' and hz.id >= 0}   # spin patches they turn on
    works = {int(q.get('id', -1)): j for j, q in enumerate(objects) if (q.get('type') == 'mover' and q.get('kind') in MOVERS) or
             (q.get('type') in ('launch', 'boost') and 'id' in q)}      # movers and pads by id

    def fire(src, js, hzs, undo=False):
        """connections from `src` (an output) that work objects js (movers open / close, pads on) and spin patches hzs
        (on); undo: back again"""
        out = []
        for j in js:
            if objects[j].get('type') == 'mover':
                fwd = (objects[j].get('start') == 'open') == undo
                out.append(T + src + ' |_ENTITIES|Mover_SNCM%d EntityWorldAnimation_Input_Resume%s' % (j, 'Forward' if fwd else 'Backward') + N)
            elif len(launch_spots(objects[j])) > 1:      # (a pad with more landing spots: its ring stopped, then started again)
                n = len(launch_spots(objects[j]))
                for i in range(n):
                    out.append(T + src + ' |_ENTITIES|%s EntityTimer_Input_Stop' % roulette_name(j, i) + N)
                    out.append(T + src + ' |_ENTITIES|%s EntityBoostTrigger_Input_TurnOff' % launch_name(j, i) + N)
                if not undo:
                    out.append(T + src + ' |_ENTITIES|%s EntityBoostTrigger_Input_TurnOn' % launch_name(j, 0) + N)
                    out.append(T + src + ' |_ENTITIES|%s EntityTimer_Input_Start' % roulette_name(j, 0) + N)
            else:
                out.append(T + src + ' |_ENTITIES|BoostTrigger_SNCO%d EntityBoostTrigger_Input_Turn%s' % (j, 'Off' if undo else 'On') + N)
        for hz in hzs:
            out.append(T + src + ' |_ENTITIES|SpinoutTrigger_SNC%d EntitySpinoutTrigger_Input_%s' % (hz.k, 'Deactivate' if undo else 'Activate') + N)
        return out

    def what_of(js, hzs):
        mv = [j for j in js if objects[j].get('type') == 'mover']
        pd = [j for j in js if objects[j].get('type') != 'mover']
        what = []
        if mv:
            what.append('%s mover(s) %s' % ('closes' if all(objects[j].get('start') == 'open' for j in mv) else 'opens', ', '.join(str(j) for j in mv)))
        if pd:
            what.append('turns on pad(s) %s' % ', '.join(str(j) for j in pd))
        if hzs:
            what.append('turns on spin patch(es) %s' % ', '.join(str(hz.k) for hz in hzs))
        return ' and '.join(what)
    gate_of = {}               # mover object -> the racing-line link it stands on (net.gate_links: gates.txt, hold zones)
    for k, o in enumerate(objects):
        if o.get('type') == 'mover' and o.get('kind') in MOVERS and not MOVERS[o['kind']].get('reverse') and not MOVERS[o['kind']].get('object') and hasattr(net, 'gate_links'):   # (raised, the bridge is a jump: no route change; moving objects: none)
            g = net.gate_links(float(o.get('x', 0)), float(o.get('z', 0)))
            if g:
                gate_of[k] = g
    for k, o in enumerate(objects):
        typ = o.get('type')
        if retex_size(o):
            _RSIZE[k] = retex_size(o)
        x, z = float(o.get('x', 0)), float(o.get('z', 0))
        y = float(o['y']) if 'y' in o else object_height(net, x, z)
        yaw = math.radians(float(o.get('yaw', 0)))
        fx, fz = math.sin(yaw), math.cos(yaw)
        lx, lz = fz, -fx                                         # across (to the right of forward)
        if typ in ('item', 'potion'):
            blocks.append(pickup('PickupItem_SNCO%d' % k, x, y, z, o))
        elif typ == 'row':
            n = max(2, min(6, int(o.get('count', 3))))
            sp = float(o.get('spacing', 10.0))
            for q in range(n):
                off = (q - (n - 1) / 2) * sp
                px, pz = x + lx * off, z + lz * off
                blocks.append(pickup('PickupItem_SNCO%d_%d' % (k, q), px, object_height(net, px, pz), pz, o))
        elif typ == 'boost':
            blocks.append(boost('BoostTrigger_SNCO%d' % k, x, y, z, fx, fz, max(3.0, float(o.get('size', 10))), on=int(o.get('id', -1)) not in worked,
                                hidden=bool(o.get('hidden')), pitch=obj_pitch(o), roll=obj_roll(o)))   # (its particles flow along the editor's arrow: user 2026-12-09)
        elif typ == 'launch':
            spots = launch_spots(o)
            on0 = int(o.get('id', -1)) not in worked
            for i, (tx, ty, tz, w) in enumerate(spots):
                if ty is None:
                    ty = object_height(net, tx, tz)
                D = math.hypot(tx - x, tz - z) or 1.0
                top = max(y, ty) + max(6.0, TR.LAUNCH_RISE * D)
                t1, t2 = math.sqrt(2 * (top - y) / 24.525), math.sqrt(2 * (top - ty) / 24.525)
                f = t1 / (t1 + t2)
                fr = 'Frame_SNCO%d' % k + ('_L%d' % i if i else '')
                blocks.append(boost(launch_name(k, i), x, y, z, fx, fz, max(3.0, float(o.get('size', 10))), fr, on=on0 and i == 0,
                                    hidden=bool(o.get('hidden')), pitch=obj_pitch(o), roll=obj_roll(o)))
                blocks.append(T + 'EntityFrame |_ENTITIES|' + fr + N + T + '{' + N +
                              transform(x + (tx - x) * f, top, z + (tz - z) * f) + T + '}' + N)
            if len(spots) > 1:
                # a landing spot at random (as the chances): one pad per spot, one on at a time; a ring of timers turns
                # each on for its share of LAUNCH_CYCLE seconds, so where a racer lands depends on when it gets there
                tot = sum(w for _, _, _, w in spots)
                n = len(spots)
                for i in range(n):
                    d = max(LAUNCH_SLICE_MIN, LAUNCH_CYCLE * spots[i][3] / tot)
                    blocks.append(T + 'EntityTimer |_ENTITIES|' + roulette_name(k, i) + N + T + '{' + N + transform(x, y + 10.0 + i, z) +
                                  T * 2 + 'fp32 m_fMaxTime = %.6f' % d + N + T * 2 + 'fp32 m_fMinTime = %.6f' % d + N +
                                  T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
                    nx = (i + 1) % n
                    src = T + '|_ENTITIES|' + roulette_name(k, i) + ' EntityTimer_Output_Trigger |_ENTITIES|'
                    conns.append(src + launch_name(k, i) + ' EntityBoostTrigger_Input_TurnOff' + N)
                    conns.append(src + launch_name(k, nx) + ' EntityBoostTrigger_Input_TurnOn' + N)
                    conns.append(src + roulette_name(k, nx) + ' EntityTimer_Input_Start' + N)
                if on0:
                    conns.append(T + '|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|' + roulette_name(k, 0) + ' EntityTimer_Input_Start' + N)
                log('launch pad %d: %d landing spots at random (%s %%)' % (k, n, ', '.join('%.0f' % (100.0 * w / tot) for _, _, _, w in spots)))
        elif typ == 'creature' and o.get('kind') == 'frog':
            # Swamp's giant frog (WORLDANIMATION4, 20 x its model): "idle" loops; every 2 s (TIMER5) it plays "attack"
            # once, then idle again (COUNTER2 -> ChangeAnimation1 + Resume; TIMER 0.1 s -> Start); its tongue's tip
            # (bone x_tongue3) carries a spin-out trigger (SpinoutTrigger6)
            fr, tg, ev, ag, ct = ('Frog_SNC%d' % k, 'FrogTongue_SNC%d' % k, 'FrogEvery_SNC%d' % k, 'FrogAgain_SNC%d' % k,
                                  'FrogCount_SNC%d' % k)
            # (its size, "scale" 0.25 - 4: user 2026-12-09, "frog can't be scaled"; its tongue's hit box scaled with it.
            # The game draws it at its stock size whatever its Transform says - user 2026-12-10, "The giant frog is not
            # scaled up in game" - so its Transform keeps the stock frog's 20 and the port scales its model: sizes.txt,
            # packsizes.c, as item boxes and creatures; the port scales its bones, so its eyes and the tongue's box on
            # x_tongue3 grow with it: the box's axes carry the size, its extent stays the stock one - user 2026-12-10,
            # "Frog's tongue hitbox is not scaled with the frog")
            fsz = round(max(0.25, min(4.0, float(o.get('scale', 1.0)))), 4)
            if fsz != 1.0:
                _SPOTS.append((x, y - 5.0 * fsz, z, fsz))
            blocks.append(T + 'EntityWorldAnimation |_ENTITIES|' + fr + N + T + '{' + N + transform(x, y - 5.0 * fsz, z, fx, fz, s=20.0) +
                          T * 2 + 's32 m_nAnimEvent1ForAudio = 22' + N + T * 2 + 'text m_szAudioOnAnimEvent1 = "wld_giantfrog.wav"' + N +
                          T * 2 + 'text m_szAnimationName2 = "attack"' + N + T * 2 + 'text m_szAnimationName = "idle"' + N +
                          T * 2 + 'text m_szGraphicsModelName = "models|AnimGiantFrog.trm"' + N +
                          T * 2 + 'fp32 m_fAnimationBlendTime = 0.100000' + N + T * 2 + 'enum m_uLoopType2 = Repeat' + N +
                          T * 2 + 'u32 m_uLoop2 = 1' + N + T * 2 + 'enum m_uLoopType = Repeat' + N + T * 2 + 'u32 m_uLoop = 0' + N +
                          T * 2 + 'TSEBool m_bInitiallyAnimating = 1' + N + T + '}' + N)
            blocks.append(T + 'EntitySpinoutTrigger |_ENTITIES|' + tg + N + T + '{' + N + transform(x + fx * 24.5 * fsz, y + 7.0 * fsz, z + fz * 24.5 * fsz) +
                          T * 2 + 'EntityAreaTrigger m_pAreaTrigger' + N + T * 2 + '{' + N + ident +
                          T * 3 + 'TSEVec4 m_v4Extent = 1.500000 2.000000 2.500000 0' + N + T * 2 + '}' + N +
                          T * 2 + 'HashedText m_uAttachedBoneNameHash = "x_tongue3"' + N +
                          T * 2 + 'Entity m_pAttachedEntity = |_ENTITIES|' + fr + N + T + '}' + N)
            blocks.append(T + 'EntityTimer |_ENTITIES|' + ev + N + T + '{' + N + transform(x, y + 20.0, z) +
                          T * 2 + 'fp32 m_fMinTime = 2.000000' + N + T * 2 + 'u32 m_uLoop = 0' + N + T + '}' + N)
            blocks.append(T + 'EntityTimer |_ENTITIES|' + ag + N + T + '{' + N + transform(x, y + 24.0, z) +
                          T * 2 + 'fp32 m_fMaxTime = 0.100000' + N + T * 2 + 'fp32 m_fMinTime = 0.100000' + N +
                          T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
            blocks.append(T + 'EntityAccumulator |_ENTITIES|' + ct + N + T + '{' + N + transform(x, y + 28.0, z) +
                          T * 2 + 's32 m_nValue = 1' + N + T * 2 + 's32 m_nMinValue = 1' + N + T * 2 + 's32 m_nMaxValue = 1' + N +
                          T * 2 + 's32 m_nInitialValue = 0' + N + T * 2 + 'u32 m_uLoop = 0' + N +
                          T * 2 + 'TSEBool m_bSingleShot = 0' + N + T * 2 + 'TSEBool m_bResetAfterEqual = 1' + N + T + '}' + N)
            E_ = '|_ENTITIES|'
            for src, out, dst, inp in (('LEVEL_LEVEL', 'EntityLevel_Output_LevelLoaded', fr, 'EntityWorldAnimation_Input_Start'),
                                       ('LEVEL_LEVEL', 'EntityLevel_Output_LevelLoaded', ev, 'EntityTimer_Input_Start'),
                                       (fr, 'EntityWorldAnimation_Output_AnimFinished2', ct, 'EntityAccumulator_Input_Increment'),
                                       (ct, 'EntityAccumulator_Output_Equals', fr, 'EntityWorldAnimation_Input_ChangeAnimation1'),
                                       (ct, 'EntityAccumulator_Output_Equals', fr, 'EntityWorldAnimation_Input_Resume'),
                                       (fr, 'EntityWorldAnimation_Output_AnimFinished2', ag, 'EntityTimer_Input_Start'),
                                       (ag, 'EntityTimer_Output_Trigger', fr, 'EntityWorldAnimation_Input_Start'),
                                       (ev, 'EntityTimer_Output_Trigger', fr, 'EntityWorldAnimation_Input_ChangeAnimation2'),
                                       (ev, 'EntityTimer_Output_Trigger', fr, 'EntityWorldAnimation_Input_Start')):
                conns.append(T + E_ + src + ' ' + out + ' ' + E_ + dst + ' ' + inp + N)
            if foreign is not None:
                foreign['models'].add('AnimGiantFrog')               # (its textures: tex_add)
            if fsz != 1.0:
                log('frog %d: %g times its size' % (k, fsz))
        elif typ == 'creature' and o.get('kind') == 'hammer':
            # Dragon's Lair's knight statue (AnimKnightStatue): its "idle" clip is the hammer swing, played once every
            # 1.2 s (TIMER10; the stock level starts it when racers come near); the hammer (bone x_hammer) carries a
            # spin-out trigger that sets off a knock-back explosion (SpinoutTrigger / EXPLOSION, WORLDANIM attack)
            ks, hh, hb, ev = 'Hammer_SNC%d' % k, 'HammerHit_SNC%d' % k, 'HammerBoom_SNC%d' % k, 'HammerEvery_SNC%d' % k
            blocks.append(T + 'EntityWorldAnimation |_ENTITIES|' + ks + N + T + '{' + N + transform(x, y, z, fx, fz) +
                          T * 2 + 'fp32 m_fSleepRangeSq = 100000.000000' + N +
                          T * 2 + 's32 m_nAnimEvent1ForAudio = 22' + N + T * 2 + 'text m_szAudioOnAnimEvent1 = "wld_knightstatue_wack.wav"' + N +
                          T * 2 + 'text m_szAnimationName = "idle"' + N +
                          T * 2 + 'text m_szCollisionModelName = "modelscommon|AnimKnightStatue.col"' + N +
                          T * 2 + 'text m_szGraphicsModelName = "models|AnimKnightStatue.trm"' + N +
                          T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bInitiallyAnimating = 0' + N + T + '}' + N)
            blocks.append(T + 'EntityExplosion |_ENTITIES|' + hb + N + T + '{' + N + transform(x, y, z, s=5.0) +
                          T * 2 + 'HashedText m_uAttachedBoneNameHash = "x_hammer"' + N +
                          T * 2 + 'Entity m_pAttachedEntity = |_ENTITIES|' + ks + N +
                          T * 2 + 'enum m_ePlayerAttackType = WORLDANIM' + N + T * 2 + 'fp32 m_fExplosionRadius = 5.000000' + N +
                          T * 2 + 'TSEBool m_bUseAttackResponseScript = 1' + N + T + '}' + N)
            blocks.append(T + 'EntitySpinoutTrigger |_ENTITIES|' + hh + N + T + '{' + N + transform(x, y, z) +
                          T * 2 + 'EntityAreaTrigger m_pAreaTrigger' + N + T * 2 + '{' + N + ident +
                          T * 3 + 'TSEVec4 m_v4Extent = 1.500000 1.500000 2.250000 0' + N + T * 2 + '}' + N +
                          T * 2 + 'HashedText m_uAttachedBoneNameHash = "x_hammer"' + N +
                          T * 2 + 'Entity m_pAttachedEntity = |_ENTITIES|' + ks + N + T + '}' + N)
            blocks.append(T + 'EntityTimer |_ENTITIES|' + ev + N + T + '{' + N + transform(x, y + 15.0, z, s=5.0) +
                          T * 2 + 'fp32 m_fMinTime = 1.200000' + N + T * 2 + 'u32 m_uLoop = 0' + N + T + '}' + N)
            conns.append(T + '|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|' + ev + ' EntityTimer_Input_Start' + N)
            conns.append(T + '|_ENTITIES|' + ev + ' EntityTimer_Output_Trigger |_ENTITIES|' + ks + ' EntityWorldAnimation_Input_Start' + N)
            conns.append(T + '|_ENTITIES|' + hh + ' EntitySpinoutTrigger_Output_HitDetected |_ENTITIES|' + hb + ' EntityExplosion_Input_TriggerExplosion' + N)
            if foreign is not None:
                foreign['models'].add('AnimKnightStatue')
        elif typ in ('knight', 'creature'):
            # a knight (Suburbs' own creature: EntityKnight, its m_pPath a closed chain of EntityFrames linked by
            # m_pNext that it walks round, chasing racers who come near); path = [[x, z], ...] (game space), else a
            # small loop round it
            pts = [(float(p[0]), float(p[1])) for p in (o.get('path') or [])]
            if len(pts) < 2:
                pts = [(x + 12 * math.cos(a), z + 12 * math.sin(a)) for a in (0.0, 1.5708, 3.1416, 4.7124)]
            names = ['Frame_SNCK%d_%d' % (k, q) for q in range(len(pts))]
            cls = {'knight': 'EntityKnight', 'troll': 'EntityFallenHero', 'peasant': 'EntityPeasant'}.get(o.get('kind', 'knight'), 'EntityKnight')
            csz = round(max(0.25, min(4.0, float(o.get('scale', 1.0)))), 4)   # (its size: the port scales its model)
            if csz != 1.0:
                _SPOTS.append((x, y, z, csz))
            if cls == 'EntityFallenHero':
                _TROLLS[0] = True                        # (trolls walk with their run clip: packsizes.c)
            if foreign is not None and o.get('kind') in CREATURE_MODELS:
                foreign['models'].add(CREATURE_MODELS[o['kind']])        # (its textures: tex_add)
            blocks.append(T + cls + ' |_ENTITIES|Creature_SNC%d' % k + N + T + '{' + N +
                          transform(x, y, z, fx, fz) + T * 2 + 'Entity m_pPath = |_ENTITIES|' + names[0] + N + T + '}' + N)
            for q, (px, pz) in enumerate(pts):
                nx, nz = pts[(q + 1) % len(pts)]
                d = math.hypot(nx - px, nz - pz) or 1.0
                blocks.append(T + 'EntityFrame |_ENTITIES|' + names[q] + N + T + '{' + N +
                              transform(px, object_height(net, px, pz), pz, (nx - px) / d, (nz - pz) / d) +
                              T * 2 + 'Entity m_pNext = |_ENTITIES|' + names[(q + 1) % len(pts)] + N + T + '}' + N)
        elif typ == 'unused':
            # the game's unused entities (code and template.txt settings, never placed on a stock track): as the
            # template makes them, area triggers sized by "size" (half width), the vulture flying a path
            cls, area = UNUSED_KINDS.get(o.get('kind', ''), (None, None))
            if cls is None:
                log('unused object %d: no kind %r; left out' % (k, o.get('kind')))
                continue
            sz = max(1.0, float(o.get('size', 6)))
            b = T + cls + ' |_ENTITIES|Unused_SNCU%d' % k + N + T + '{' + N + transform(x, y + (1.0 if cls == 'EntityMine' else 0.0), z, fx, fz)
            if area:
                b += (T * 2 + area + N + T * 2 + '{' + N + T * 3 + 'TSEVec4 m_v4Extent = %.3f %.3f %.3f 0' % (sz, 4.0, sz) + N +
                      T * 2 + '}' + N)
            if cls == 'EntityVulture':
                pts = [(float(p[0]), float(p[1])) for p in (o.get('path') or [])]
                if len(pts) < 2:
                    pts = [(x + 12 * math.cos(a), z + 12 * math.sin(a)) for a in (0.0, 1.5708, 3.1416, 4.7124)]
                names = ['Frame_SNCU%d_%d' % (k, q) for q in range(len(pts))]
                b += T * 2 + 'Entity m_pPath = |_ENTITIES|' + names[0] + N
            blocks.append(b + T + '}' + N)
            if cls == 'EntityVulture':
                for q, (px, pz) in enumerate(pts):
                    nx, nz = pts[(q + 1) % len(pts)]
                    d = math.hypot(nx - px, nz - pz) or 1.0
                    blocks.append(T + 'EntityFrame |_ENTITIES|' + names[q] + N + T + '{' + N +
                                  transform(px, y + 6.0, pz, (nx - px) / d, (nz - pz) / d) +
                                  T * 2 + 'Entity m_pNext = |_ENTITIES|' + names[(q + 1) % len(pts)] + N + T + '}' + N)
            log('unused %s (%s) at (%.0f, %.0f, %.0f)' % (o.get('kind'), cls, x, y, z))
        elif typ == 'breakable':
            model = o.get('model', '')
            home = None
            if model not in tmpl:                            # another track's: copied from the player's game (ent_add)
                home = home_block(game, 'EntitySimpleDestructible', model) if game is not None else None
                if home is None or foreign is None:
                    log('breakable %s: not found in the stock tracks; left out' % model)
                    continue
            blk = tmpl[model] if home is None else home[1]
            rows = re.search(r'Transform\s*\{([^}]*)\}', blk).group(1).split()
            sz = round(max(0.1, min(5.0, float(o.get('scale', 1.0)))), 4)   # (its size: times its stock one)
            sc = math.sqrt(float(rows[0]) ** 2 + float(rows[2]) ** 2)  # (the entity at its stock size: the game draws it
            sy = float(rows[5])                                         #  so whatever its Transform says; a scaled copy
            gfx = dgfx = None                                           #  of its models instead, and its hit box scaled)
            brt = {k: nm for k, (l_, nm) in obj_retex(o).items()}       # (its own textures: a copy of its models, renamed)
            hid = not obj_visible(o)                                    # (invisible: copies of its models that draw nothing)
            if sz != 1.0 or brt or hid:
                mm = re.search(r'm_szGraphicsModelName = "models\|(\w+)\.trm"', blk)
                dm = re.search(r'm_szDestroyGraphicsModelName = "models\|(\w+)\.trm"', blk)
                lv = _LEVEL[0]
                if mm:
                    gfx = 'levels|%s/%s_b%d.trm' % (lv, lv, k)
                    _BREAKS.append((k, mm.group(1), '%s_b%d.trm' % (lv, k), sz, brt, hid))
                if dm:
                    dgfx = 'levels|%s/%s_b%dx.trm' % (lv, lv, k)
                    _BREAKS.append((k, dm.group(1), '%s_b%dx.trm' % (lv, k), sz, brt, hid))
            cy, sn = math.cos(-yaw), math.sin(-yaw)
            # its rows (file: X negated) and place: faces its way; or tipped / turned over (the editor's Rotation, about
            # its model's box, kept centred, sitting where it was: roll_model there, roll_place here; 2026-12-05)
            frows = [(sc * cy, 0.0, -sc * sn), (0.0, sy, 0.0), (sc * sn, 0.0, sc * cy)]
            px, py, pz = x, y, z
            roll, pitch = obj_roll(o), obj_pitch(o)
            if roll or pitch:
                lo, hi = model_bounds(game, model) or ([-1.0, 0.0, -1.0], [1.0, 3.0, 1.0])   # (the editor's box without it)
                GR = [(fz, 0.0, -fx), (0.0, 1.0, 0.0), (fx, 0.0, fz)]          # (game space: its side, up, its front)

                def G0(p, GR=GR):
                    return tuple((x, y, z)[i] + sz * (p[0] * GR[0][i] + p[1] * GR[1][i] + p[2] * GR[2][i]) for i in range(3))
                G1, _ = roll_place(G0, lo, hi, (fx, fz), roll, (x, y, z), pitch)
                px, py, pz = G1((0.0, 0.0, 0.0))
                Fs = (sc, sy, sc)
                GR = [tuple((G1(e)[i] - (px, py, pz)[i]) / sz for i in range(3)) for e in ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))]
                frows = [tuple(GR[r][c] * F[c] * F[r] * Fs[r] + 0.0 for c in range(3)) for r in range(3)]
                log('breakable %d: tipped %g, turned over %g' % (k, pitch, roll))
            blk = re.sub(r'^\t\w+ \|_ENTITIES\|\S+', '\tEntitySimpleDestructible |_ENTITIES|DestProp_SNCO%d' % k, blk)
            if o.get('opens'):
                # its rule card: when a racer smashes it (its break played out: DestructionEnded, as Swamp's outhouse
                # turns its SpinoutTrigger5 on) its spin patches turn on, movers open (or close), pads turn on; after
                # "time" seconds they go back (0, the default: for good)
                js = [works[i] for i in o['opens'] if i in works]
                hzs = [spins[i] for i in o['opens'] if i in spins and i not in works]
                src = '|_ENTITIES|DestProp_SNCO%d EntitySimpleDestructible_Output_DestructionEnded' % k
                secs = max(0.0, float(o.get('time', 0)))
                if js or hzs:
                    conns.extend(fire(src, js, hzs))
                    if secs > 0:
                        tm = 'SmashTime_SNCO%d' % k
                        blocks.append(T + 'EntityTimer |_ENTITIES|' + tm + N + T + '{' + N + transform(x, y + 8.0, z) +
                                      T * 2 + 'fp32 m_fInitialDelay = 0.000000' + N +
                                      T * 2 + 'fp32 m_fMinTime = %.6f' % secs + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % secs + N +
                                      T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
                        conns.append(T + src + ' |_ENTITIES|' + tm + ' EntityTimer_Input_Start' + N)
                        conns.extend(fire('|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger', js, hzs, undo=True))
                    log('breakable %d at (%.0f, %.0f): when smashed %s%s' % (k, x, z, what_of(js, hzs), ' for %g s' % secs if secs > 0 else ' for good'))
                else:
                    log('breakable %d: works nothing that is there (ids %s)' % (k, o['opens']))
            if not (roll or pitch):
                blk = re.sub(r'Transform\s*\{[^}]*\}', 'Transform\n\t\t{\n\t\t\t%.6f 0.000000 %.6f 0.000000\n'
                             '\t\t\t0.000000 %.6f 0.000000 0.000000\n\t\t\t%.6f 0.000000 %.6f 0.000000\n'
                             '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (sc * cy, -sc * sn, sy, sc * sn, sc * cy, -x, y, z),
                             blk, count=1)
            else:
                blk = re.sub(r'Transform\s*\{[^}]*\}', lambda m_: 'Transform\n\t\t{\n' + ''.join(
                    '\t\t\t%.6f %.6f %.6f 0.000000\n' % r_ for r_ in frows) + '\t\t\t%.6f %.6f %.6f 1.000000\n\t\t}' % (-px, py, pz),
                    blk, count=1)
            if home is not None:
                v = re.search(r'Transform\s*\{([^}]*)\}', blk).group(1).split()     # (the new rows, as above)
                tr = [frows[0][0], frows[0][1], frows[0][2], float(v[3]), frows[1][0], frows[1][1], frows[1][2], float(v[7]),
                      frows[2][0], frows[2][1], frows[2][2], float(v[11]), -px, py, pz, 1.0]
                fb = {'level': home[0], 'class': 'EntitySimpleDestructible', 'model': model, 'name': 'DestProp_SNCO%d' % k, 'transform': tr}
                if sz != 1.0 or brt or hid:              # (ent_add: contentpack.sized_block)
                    fb.update(size=sz, **({'gfx': gfx} if gfx else {}), **({'destroy_gfx': dgfx} if dgfx else {}))
                foreign['blocks'].append(fb)
                for mm in re.findall(r'"models\|(\w+)\.trm"', blk):
                    foreign['models'].add(mm)
                continue
            if sz != 1.0 or brt or hid:
                blk = C.sized_block(blk, sz, gfx, dgfx)
            blocks.append(blk + N)
        elif typ == 'effect':
            # a particle effect (user 2026-12-09: "Particle effect support"): the game's own EntityParticleEmitter, as
            # stock tracks place them (Fiona's Castle's flames, Swamp's mud geysers, Forest's spray): one of the
            # effects of common/globals/template_particles.txt (textures gcn/seap/particles, loaded for any level);
            # "start": "off" = only rule cards start it; "every" N: a looping timer starts it again every N seconds
            # (one-shot effects: fireworks); a firework also gets its sparkles, as the stock ones
            kd = str(o.get('kind', ''))
            if not re.match(r'^\w+$', kd) or (game is not None and kd not in particle_kinds(game)):
                log('effect %d: unknown effect %r; left out' % (k, kd))
                continue
            p, r = math.radians(obj_pitch(o)), math.radians(obj_roll(o))
            cp, sp, cr, sr = math.cos(p), math.sin(p), math.cos(r), math.sin(r)
            Ry = ((fz, 0.0, fx), (0.0, 1.0, 0.0), (-fx, 0.0, fz))
            Rx = ((1.0, 0.0, 0.0), (0.0, cp, -sp), (0.0, sp, cp))
            Rz = ((cr, -sr, 0.0), (sr, cr, 0.0), (0.0, 0.0, 1.0))
            mm = lambda A, B: [[sum(A[i][q] * B[q][j] for q in range(3)) for j in range(3)] for i in range(3)]
            Mt = mm(Ry, mm(Rx, Rz))
            R = [tuple(Mt[i][c] for i in range(3)) for c in range(3)]
            every = float(o.get('every', 0) or 0)
            every = min(max(every, 0.5), 600.0) if every > 0 else 0.0
            on = o.get('start') != 'off' and k not in started and not every
            kinds = [kd] + (['FireWorkSparkle_' + kd[9:]] if kd.startswith('FireWork_') else [])
            nm = 'Effect_SNCE%dE' % k
            for i, kq in enumerate(kinds):
                en = nm if i == 0 else 'EffectMore_SNCE%dE%d' % (k, i)
                blocks.append(T + 'EntityParticleEmitter |_ENTITIES|' + en + N + T + '{' + N + transform_rows(x, y, z, R) +
                              T * 2 + 'enum m_nParticleParametersType = %s' % kq + N +
                              T * 2 + 'TSEBool m_bStartOnInitialise = %d' % (1 if on else 0) + N + T + '}' + N)
                if i:                                       # (its sparkles: started and stopped with it)
                    for io in ('Start', 'Stop'):
                        conns.append(T + '|_ENTITIES|' + nm + ' EntityParticleEmitter_Output_On%s |_ENTITIES|%s EntityParticleEmitter_Input_%s' %
                                     ('Started' if io == 'Start' else 'Stopped', en, io) + N)
            if every:
                cn = 'EffectClock_SNCE%dE' % k
                blocks.append(T + 'EntityTimer |_ENTITIES|' + cn + N + T + '{' + N + transform(x, y + 8.0, z) +
                              T * 2 + 'fp32 m_fInitialDelay = 0.000000' + N +
                              T * 2 + 'fp32 m_fMinTime = %.6f' % every + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % every + N +
                              T * 2 + 'u32 m_uLoop = 0' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
                if o.get('start') != 'off' and k not in started:
                    conns.append(T + '|_ENTITIES|AnimStartFlags_AnimStartFlags EntityWorldAnimation_Output_AnimFinished |_ENTITIES|' + cn + ' EntityTimer_Input_Start' + N)
                conns.append(T + '|_ENTITIES|' + cn + ' EntityTimer_Output_Trigger |_ENTITIES|' + nm + ' EntityParticleEmitter_Input_Start' + N)
            log('effect %d: %s%s' % (k, '+'.join(kinds), (' every %g s' % every) if every else '' if on else ' (started by a rule)'))
        elif typ == 'sound':
            smp = AMBIENT_SOUNDS.get(o.get('kind', '')) or ONESHOT_SOUNDS.get(o.get('kind', '')) or o.get('sample') or ''
            if not re.match(r'^\w+\.wav$', smp):
                log('sound %d: unknown sound %r; left out' % (k, o.get('kind') or o.get('sample')))
                continue
            nm = 'Sound_SNCS%d' % k
            # (whether it loops is the sample's own: m_bLooping 0 doesn't stop a looping sample, measured 2026-12-02)
            loop = o.get('kind') in AMBIENT_SOUNDS or (o.get('kind') not in ONESHOT_SOUNDS and o.get('loop', True) is not False)
            blocks.append(T + 'EntitySound |_ENTITIES|' + nm + N + T + '{' + N + transform(x, y + SOUND_RISE, z) +
                          (T * 2 + 'TSEBool m_bLooping = 1' + N if loop else '') +
                          T * 2 + 'text m_szSampleName = "%s"' % smp + N + T + '}' + N)
            ar = o.get('area') if o.get('start') == 'enter' else None
            more = ONESHOT_VARIANTS.get(o.get('kind', ''), []) if isinstance(ar, dict) and o.get('variants', True) is not False else []
            # (the other recordings: sounds of their own, same place; no name may start with another one's whole name:
            # a connection to "Sound_SNCS5v1" also reached "Sound_SNCS5", measured 2026-12-02)
            vname = lambda i: 'SoundTurn_SNCS%dv%d' % (k, i)
            if more:
                blocks[-1] = blocks[-1].replace('|_ENTITIES|' + nm + N, '|_ENTITIES|' + vname(0) + N, 1)
            for i, sv in enumerate(more):
                blocks.append(T + 'EntitySound |_ENTITIES|' + vname(i + 1) + N + T + '{' + N +
                              transform(x, y + SOUND_RISE, z) + T * 2 + 'text m_szSampleName = "%s"' % sv + N + T + '}' + N)
            if isinstance(ar, dict):                   # started when a racer drives into its area (as Downtown's piper)
                ax, az = float(ar.get('x', o.get('x', 0))), float(ar.get('z', o.get('z', 0)))
                aw = min(max(float(ar.get('w', 20)), 2.0), 300.0)
                ad = min(max(float(ar.get('d', 20)), 2.0), 300.0)
                ay = object_height(net, ax, az)
                a = math.radians(float(ar.get('yaw', 0)))
                tn = 'AreaTrigger_SNCS%d' % k
                blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + tn + N + T + '{' + N +
                              transform(ax, ay + SOUND_AREA_H / 2 - 2.0, az, math.sin(a), math.cos(a)) +
                              T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (aw, SOUND_AREA_H / 2, ad) + N + T + '}' + N)
                # every racer who drives in fires Enter; a sound plays again only once stopped (measured 2026-12-02):
                # a one-shot is stopped and played each time, a looping one starts at the first and plays on
                if more and o.get('variant_order') == 'random':
                    # variants race: Enter resets timer i (EntityTimer_Input_Reset, 0x80166B90: a new random time in
                    # [m_fMinTime, m_fMaxTime], started); the first to fire (m_uLoop 1: then stops itself) plays its
                    # recording and stops the others (decoded from main.dol 2026-12-02; a Reset of the others as well
                    # restarted them: they took turns firing on and on, measured)
                    n = len(more) + 1
                    rn = lambda i: 'Random_SNCS%dv%d' % (k, i)
                    for i in range(n):
                        blocks.append(T + 'EntityTimer |_ENTITIES|' + rn(i) + N + T + '{' + N + transform(x, y + SOUND_RISE, z) +
                                      T * 2 + 'fp32 m_fInitialDelay = 0.000000' + N +
                                      T * 2 + 'fp32 m_fMinTime = %.6f' % RANDOM_TIME[0] + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % RANDOM_TIME[1] + N +
                                      T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
                        conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + rn(i) + ' EntityTimer_Input_Reset' + N)
                    for i in range(n):
                        for j in range(n):
                            if j != i:
                                conns.append(T + '|_ENTITIES|' + rn(i) + ' EntityTimer_Output_Trigger |_ENTITIES|' + rn(j) + ' EntityTimer_Input_Stop' + N)
                        for inp in ('Stop', 'Play'):
                            conns.append(T + '|_ENTITIES|' + rn(i) + ' EntityTimer_Output_Trigger |_ENTITIES|' + vname(i) + ' EntitySound_Input_' + inp + N)
                elif more:
                    # variants take turns: counter i (0 .. n-1, wrapping, as Swamp's COUNTER_* count racers) plays
                    # variant i when it reaches i + 1: the 1st racer variant 0, the 2nd variant 1, ..., the nth variant n-1
                    n = len(more) + 1
                    for i in range(n):
                        cn, sn = 'Count_SNCS%dv%d' % (k, i), vname(i)
                        blocks.append(T + 'EntityAccumulator |_ENTITIES|' + cn + N + T + '{' + N + transform(x, y + SOUND_RISE, z) +
                                      T * 2 + 's32 m_nValue = %d' % ((i + 1) % n) + N + T * 2 + 's32 m_nInitialValue = 0' + N +
                                      T * 2 + 's32 m_nMinValue = 0' + N + T * 2 + 's32 m_nMaxValue = %d' % (n - 1) + N +
                                      T * 2 + 'TSEBool m_bAllowValueWrap = 1' + N +
                                      T * 2 + 'TSEBool m_bResetAfterEqual = 0' + N + T + '}' + N)   # (its default is 1: back to 0)
                        conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + cn + ' EntityAccumulator_Input_Increment' + N)
                        for inp in ('Stop', 'Play'):
                            conns.append(T + '|_ENTITIES|' + cn + ' EntityAccumulator_Output_Equals |_ENTITIES|' + sn + ' EntitySound_Input_' + inp + N)
                else:
                    for inp in ([] if loop else ['Stop']) + ['Play']:
                        conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + nm + ' EntitySound_Input_' + inp + N)
            else:
                conns.append(T + '|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|' + nm + ' EntitySound_Input_Play' + N)
        elif typ == 'mover':
            mv = MOVERS.get(o.get('kind', ''))
            if mv is None:
                log('mover %d: unknown kind %r; left out' % (k, o.get('kind')))
                continue
            nm = 'Mover_SNCM%d' % k
            col = 'modelscommon|%s.col' % mv['col']
            own = k in _MESHES                               # a model of its own (mover_models)
            hull = o.get('hull')
            if own and not isinstance(hull, list):           # (its collision: the model's bounds, or "hull": "shape")
                hull = 'shape' if hull == 'shape' else 'model'
            _SIZES[k] = mover_size(o) if mv.get('reverse') else 1.0   # the bridge's size: its model, clip and hulls scaled (an
            if _SIZES[k] != 1.0 and not hull:                # entity's transform scales how it looks but not what racers hit)
                hull = 'stock'
            if hull and (own or isinstance(hull, list) or hull == 'stock'):   # its own collision hull(s): a .col of the pack's own
                _COLS.append((k, mv, hull))
                col = 'levelscommon|%s/%s_m%d.col' % (_LEVEL[0], _LEVEL[0], k)
            gfx = 'models|%s.trm' % mv['model']
            game_look = 'game' in _MOINFO.get(k, {})         # (a moving object with a stock level model's look)
            mrt = {} if own and not game_look else {a: nm for a, (l_, nm) in obj_retex(o).items()}   # (its own textures: user 2026-12-09, "Add
            if mrt:                                          #  texture support to gates, trapdoors, drawbridges, levers")
                _MRETEX[k] = mrt
            tip = None if mv.get('object') else mover_place(o, k, x, y, z, fx, fz)   # (tipped / turned over: its entity's place, rows)
            ex, ey, ez = tip[0] if tip else (x, y, z)
            _LAUNCH.append((ex, ey, ez, mover_launch(o)))    # (movehit.txt: the port moves its collision exactly with it, and
                                                             #  launches the karts it hits unless its "launch" is 0)
            if not obj_visible(o):                           # (invisible: "visible": false)
                _HIDDEN.add(k)
            if mv.get('object'):                             # a moving object: always a model of ours (its motion's clip)
                _CLIPS.append((k, mv, {'motion': o.get('motion') or {}, 'stand': (obj_pitch(o), obj_roll(o))}))
                gfx = 'levels|%s/%s_m%d.trm' % (_LEVEL[0], _LEVEL[0], k)
                mo = o.get('motion') or {}
                lp = str(mo.get('loop', 'round'))
                blocks.append(T + 'EntityWorldAnimation |_ENTITIES|' + nm + N + T + '{' + N + transform(x, y, z, -fx if game_look else fx, fz) +
                              T * 2 + 'enum m_uLODType = UpdateAlways' + N +   # (a stock level model turns the other way round: as place_scenery's)
                              T * 2 + 'fp32 m_fSleepRangeSq = 100000000.000000' + N +
                              T * 2 + 'fp32 m_fAnimationBlendTime = 0.000000' + N +   # (the stock 0.1 s blend at each turn back: 20 there and back in 0.1 s moved 1)
                              T * 2 + 'text m_szAnimationName = "idle"' + N +
                              T * 2 + 'text m_szCollisionModelName = "%s"' % col + N +
                              T * 2 + 'text m_szGraphicsModelName = "%s"' % gfx + N +
                              T * 2 + 'enum m_uLoopType = %s' % ('PingPong' if lp == 'back' else 'Repeat') + N +
                              T * 2 + 'u32 m_uLoop = %d' % (1 if lp == 'once' else 0) + N +
                              T * 2 + 'TSEBool m_bRelativeTransform = 1' + N +
                              T * 2 + 'TSEBool m_bInitiallyAnimating = %d' % (0 if mo.get('start') == 'set off' else 1) + N + T + '}' + N)
                if foreign is not None and k not in _MESHES:
                    foreign['models'].add(mv['model'])
                log('moving object %d: plays %s, %s' % (k, {'once': 'once', 'back': 'back and forth'}.get(lp, 'round and round'),
                                                         'when set off' if mo.get('start') == 'set off' else 'from the race start'))
                continue
            if not obj_visible(o):
                _HIDDEN.add(k)
            if o.get('clip') or own or mv.get('reverse') or mrt or k in _HIDDEN:   # its own movement / model / textures, the bridge: the stock model with ours (trm_clip)
                _CLIPS.append((k, mv, o.get('clip') or None))
                gfx = 'levels|%s/%s_m%d.trm' % (_LEVEL[0], _LEVEL[0], k)
            if tip:
                log('mover %d: tipped %g, turned over %g' % (k, obj_pitch(o), obj_roll(o)))
            blocks.append(T + 'EntityWorldAnimation |_ENTITIES|' + nm + N + T + '{' + N +
                          (transform_rows(ex, ey, ez, tip[1]) if tip else transform(x, y, z, fx, fz)) +
                          T * 2 + 'fp32 m_fSleepRangeSq = 100000000.000000' + N +
                          (T * 2 + 'fp32 m_fAnimationBlendTime = 0.000000' + N if o.get('clip') else '') +   # (our own clip: exact)
                          T * 2 + 's32 m_nAnimEvent1ForAudio = 21' + N +
                          T * 2 + 'text m_szAudioOnAnimEvent1 = "%s"' % mv['sound'] + N +
                          T * 2 + 'text m_szAnimationName = "idle"' + N +
                          T * 2 + 'text m_szCollisionModelName = "%s"' % col + N +
                          T * 2 + 'text m_szGraphicsModelName = "%s"' % gfx + N +
                          T * 2 + 'enum m_uLoopType = Repeat' + N + T * 2 + 'u32 m_uLoop = 1' + N +
                          T * 2 + 'TSEBool m_bRelativeTransform = 1' + N +
                          T * 2 + 'TSEBool m_bInitiallyAnimating = 0' + N + T + '}' + N)
            if foreign is not None and not own:
                foreign['models'].add(mv['model'])
            if o.get('start') == 'open':                     # (open from the start: played forward at load)
                conns.append(T + '|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|' + nm + ' EntityWorldAnimation_Input_ResumeForward' + N)
            if k in gate_of:                                 # route change: while it is shut the AI racers go another way
                si, li, tgt, alt, hold = gate_of[k]
                if alt:
                    _GATES.append((ex, ez, 1 if o.get('start') == 'open' else 0, si, li))
                    log('mover %d: on the racing line (section %d, link %d): while it is shut the AI racers take another way' % (k, si, li))
                else:
                    log('mover %d: on the only way (section %d): the AI racers wait for it to open' % (k, si))
        elif typ == 'lever':
            # a racer driving into the lever's zone pulls it: its movers open (or close, if open from the start), and
            # after "time" seconds go back (0: they stay); wired as Swamp's lever and trapdoor (AREATRIGGER10, TIMER_TIMER2)
            ids = {int(q.get('id', -1)): j for j, q in enumerate(objects) if (q.get('type') == 'mover' and q.get('kind') in MOVERS) or
                   (q.get('type') in ('launch', 'boost') and 'id' in q)}      # (pads: Downtown's lever and purple boost, BoostTrigger9)
            targets = [ids[i] for i in o.get('opens', []) if i in ids]
            hzs = [spins[i] for i in o.get('opens', []) if i in spins and i not in ids]
            if not targets and not hzs and k not in linked:
                log('lever %d: opens no mover; left out' % k)
                continue
            ln, tn, tm = 'Lever_SNCL%d' % k, 'LeverZone_SNCL%d' % k, 'LeverTime_SNCL%d' % k
            lrt = {a: nm for a, (l_, nm) in obj_retex(o).items()}   # (its own textures: a copy of the lever's model, lever_models)
            lgfx = 'models|%s.trm' % LEVER_MODEL
            if lrt or not obj_visible(o):
                _LEVERS.append((k, lrt, not obj_visible(o)))
                lgfx = 'levels|%s/%s_l%d.trm' % (_LEVEL[0], _LEVEL[0], k)
            blocks.append(T + 'EntityWorldAnimation |_ENTITIES|' + ln + N + T + '{' + N + transform(x, y, z, fx, fz) +
                          T * 2 + 'fp32 m_fSleepRangeSq = 100000.000000' + N +
                          T * 2 + 'text m_szGraphicsModelName = "%s"' % lgfx + N +
                          T * 2 + 'enum m_uLoopType = Repeat' + N + T * 2 + 'u32 m_uLoop = 1' + N +
                          T * 2 + 'TSEBool m_bRelativeTransform = 1' + N +
                          T * 2 + 'TSEBool m_bInitiallyAnimating = 0' + N + T + '}' + N)
            if foreign is not None:
                foreign['models'].add(LEVER_MODEL)
            aw = min(max(float(o.get('aw', LEVER_ZONE[0])), 2.0), 60.0)
            ad = min(max(float(o.get('ad', LEVER_ZONE[2])), 2.0), 60.0)
            blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + tn + N + T + '{' + N + transform(x, y + LEVER_ZONE[1] - 1.0, z, fx, fz) +
                          T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (aw, LEVER_ZONE[1], ad) + N +
                          T * 2 + 'TSEBool m_bActive = 1' + N + T + '}' + N)
            secs = max(0.0, float(o.get('time', 5)))
            conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + ln + ' EntityWorldAnimation_Input_Start' + N)
            for j in targets:
                if objects[j].get('type') != 'mover':                 # a pad: on
                    conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|BoostTrigger_SNCO%d EntityBoostTrigger_Input_TurnOn' % j + N)
                    continue
                back = objects[j].get('start') == 'open'
                conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|Mover_SNCM%d EntityWorldAnimation_Input_Resume%s' % (j, 'Backward' if back else 'Forward') + N)
            conns += fire('|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter', [], hzs)
            if secs > 0:
                blocks.append(T + 'EntityTimer |_ENTITIES|' + tm + N + T + '{' + N + transform(x, y + 8.0, z) +
                              T * 2 + 'fp32 m_fInitialDelay = 0.000000' + N +
                              T * 2 + 'fp32 m_fMinTime = %.6f' % secs + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % secs + N +
                              T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
                conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + tm + ' EntityTimer_Input_Start' + N)
                conns.append(T + '|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger |_ENTITIES|' + tn + ' EntityAreaTrigger_Input_Activate' + N)
                conns += fire('|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger', [], hzs, undo=True)
                for j in targets:
                    if objects[j].get('type') != 'mover':             # a pad: off again
                        conns.append(T + '|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger |_ENTITIES|BoostTrigger_SNCO%d EntityBoostTrigger_Input_TurnOff' % j + N)
                        continue
                    back = objects[j].get('start') == 'open'
                    conns.append(T + '|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger |_ENTITIES|Mover_SNCM%d EntityWorldAnimation_Input_Resume%s' % (j, 'Forward' if back else 'Backward') + N)
                    if back or j not in gate_of or not gate_of[j][3]:
                        continue
                    # a gate on a way the AI may take: a racer driving onto that way while it is open starts its
                    # time again (Reset), so it stays open for those on their way to it (the AI planned it open)
                    hx, hz, ux, uz = gate_of[j][4]
                    hx, hz = hx + ux * HOLD_AHEAD, hz + uz * HOLD_AHEAD
                    hn = 'LeverHold_SNCL%d_%d' % (k, j)
                    blocks.append(T + 'EntityAreaTrigger |_ENTITIES|' + hn + N + T + '{' + N +
                                  transform(hx, object_height(net, hx, hz) + LEVER_ZONE[1] - 1.0, hz, ux, uz) +
                                  T * 2 + 'TSEVec4 m_v4Extent = %.6f %.6f %.6f 0' % (HOLD_ZONE[0], LEVER_ZONE[1], HOLD_ZONE[1]) + N +
                                  T * 2 + 'TSEBool m_bActive = 0' + N + T + '}' + N)
                    conns.append(T + '|_ENTITIES|' + tn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + hn + ' EntityAreaTrigger_Input_Activate' + N)
                    conns.append(T + '|_ENTITIES|' + hn + ' EntityAreaTrigger_Output_Enter |_ENTITIES|' + tm + ' EntityTimer_Input_Reset' + N)
                    conns.append(T + '|_ENTITIES|' + tm + ' EntityTimer_Output_Trigger |_ENTITIES|' + hn + ' EntityAreaTrigger_Input_Deactivate' + N)
                    log('lever %d: racers driving onto mover %d\'s way at (%.0f, %.0f) keep it open %g s more' % (k, j, hx, hz, secs))
            log('lever %d at (%.0f, %.0f): %s%s' % (k, x, z, what_of(targets, hzs), ' for %g s' % secs if secs > 0 else ' for good'))
        elif typ == 'timer':
            # a clock, as Fiona's Castle's flames (TIMER_TIMER2: a looping EntityTimer whose every firing starts them and
            # a one-shot timer, TIMER_TIMER3, that stops them): started by the start flags' AnimFinished (which starts
            # the race: LevelStartRace); after "delay" + "every" seconds, then every "every" seconds, its movers open
            # (or close, if open at the start), pads and spin patches turn on, for "time" seconds
            js = [works[i] for i in o.get('opens', []) if i in works]
            hzs = [spins[i] for i in o.get('opens', []) if i in spins and i not in works]
            if not js and not hzs and k not in linked:
                log('timer %d: works nothing; left out' % k)
                continue
            every = min(max(float(o.get('every', 10)), TIMER_MIN), TIMER_MAX)
            secs = min(max(float(o.get('time', 3)), 0.5), every - 0.5)
            delay = max(0.0, float(o.get('delay', 0)))
            cy, on = 'Clock_SNCT%d' % k, 'ClockOn_SNCT%d' % k
            blocks.append(T + 'EntityTimer |_ENTITIES|' + cy + N + T + '{' + N + transform(x, y + 8.0, z) +
                          T * 2 + 'fp32 m_fInitialDelay = %.6f' % delay + N +
                          T * 2 + 'fp32 m_fMinTime = %.6f' % every + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % every + N +
                          T * 2 + 'u32 m_uLoop = 0' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
            blocks.append(T + 'EntityTimer |_ENTITIES|' + on + N + T + '{' + N + transform(x, y + 9.0, z) +
                          T * 2 + 'fp32 m_fInitialDelay = 0.000000' + N +
                          T * 2 + 'fp32 m_fMinTime = %.6f' % secs + N + T * 2 + 'fp32 m_fMaxTime = %.6f' % secs + N +
                          T * 2 + 'u32 m_uLoop = 1' + N + T * 2 + 'TSEBool m_bSingleShot = 0' + N + T + '}' + N)
            if k not in started:                             # (a link to its "start" starts it instead)
                conns.append(T + '|_ENTITIES|AnimStartFlags_AnimStartFlags EntityWorldAnimation_Output_AnimFinished |_ENTITIES|' + cy + ' EntityTimer_Input_Start' + N)
            conns.extend(fire('|_ENTITIES|' + cy + ' EntityTimer_Output_Trigger', js, hzs))
            conns.append(T + '|_ENTITIES|' + cy + ' EntityTimer_Output_Trigger |_ENTITIES|' + on + ' EntityTimer_Input_Start' + N)
            conns.extend(fire('|_ENTITIES|' + on + ' EntityTimer_Output_Trigger', js, hzs, undo=True))
            log('timer %d: every %g s from %g s after %s%s for %g s' % (k, every, delay + every, 'it is started (a link)' if k in started else 'the start',
                                                                     ' ' + what_of(js, hzs) if js or hzs else '', secs))
        elif typ == 'counter':
            # a counter (Suburbs' COUNTER_COUNTER: the postbox and a planter smashed -> a boost on): its "add" / "take"
            # links count; reaching "count" fires "reached" once (m_bSingleShot), or each time ("again": back to 0)
            n = min(max(int(o.get('count', 2)), 1), 999)
            again = bool(o.get('again', False))
            blocks.append(T + 'EntityAccumulator |_ENTITIES|Counter_SNCC%d' % k + N + T + '{' + N + transform(x, y + 8.0, z) +
                          T * 2 + 's32 m_nValue = %d' % n + N + T * 2 + 's32 m_nInitialValue = 0' + N +
                          T * 2 + 's32 m_nMinValue = 0' + N + T * 2 + 's32 m_nMaxValue = %d' % (n + 1) + N +
                          T * 2 + 'TSEBool m_bSingleShot = %d' % (0 if again else 1) + N +
                          T * 2 + 'TSEBool m_bResetAfterEqual = %d' % (1 if again else 0) + N + T + '}' + N)
            log('counter %d: fires at %d%s' % (k, n, ', then counts again' if again else ', once'))
        elif typ in ('finish', 'checkpoint'):
            continue                                         # (the race's gates: finish_fraction / user_checkpoints)
        elif typ in ('scenery', 'model', 'sign', 'house', 'plant', 'piece', 'shape'):
            continue                                         # (level geometry: place_scenery / place_models / place_deco / place_pieces / place_shapes)
        else:
            log('object %d: unknown type %r; left out' % (k, typ))
    if links:
        hz_by_id = {hz.id: hz for hz in getattr(net, 'hazards', []) if hz.id >= 0}
        names = set(re.findall(r'^\t\w+ \|_ENTITIES\|(\S+)', ''.join(blocks), re.M))
        names |= {'AnimStartFlags_AnimStartFlags', 'LEVEL_LEVEL'}
        names |= set(re.findall(r'^\t\w+ \|_ENTITIES\|(\S+)', ent.decode('latin1'), re.M))
        if foreign:
            names |= {b['name'] for b in foreign['blocks']}

        def end(ref, pin, table):
            ref = str(ref)
            if ref == 'race':
                kind, k = 'race', 0
            elif ref[:1] == 'o' and ref[1:].lstrip('-').isdigit() and int(ref[1:]) in by_id:
                k = by_id[int(ref[1:])]
                kind = objects[k].get('type')
            elif ref[:1] == 'h' and ref[1:].lstrip('-').isdigit() and int(ref[1:]) in hz_by_id:
                hz = hz_by_id[int(ref[1:])]
                kind, k = hz.kind, hz.k
            else:
                return None, '%s is gone' % ref
            e = table.get(kind, {}).get(pin)
            if e is None:
                return None, '%s (%s) has no "%s"' % (ref, kind, pin)
            nm = e[0] % k if '%d' in e[0] else e[0]
            if nm not in names:
                return None, '%s (%s) is not in the level' % (ref, kind)
            return '|_ENTITIES|' + nm + ' ' + e[1], None
        def multi(ref):
            """a launch pad with more landing spots: (its index, how many), else None"""
            ref = str(ref)
            if ref[:1] == 'o' and ref[1:].lstrip('-').isdigit() and int(ref[1:]) in by_id:
                k = by_id[int(ref[1:])]
                if objects[k].get('type') == 'launch' and len(launch_spots(objects[k])) > 1:
                    return k, len(launch_spots(objects[k]))
            return None
        n = 0
        for L in links:
            a, ea = end(L.get('from'), L.get('out'), LINK_OUT)
            b, eb = end(L.get('to'), L.get('in'), LINK_IN)
            if a and b:
                srcs, dsts = [a], [b]
                if multi(L.get('from')) and L.get('out') == 'used':          # (any of its pads)
                    k, m = multi(L.get('from'))
                    srcs = ['|_ENTITIES|%s EntityBoostTrigger_Output_BoostPlayer' % launch_name(k, i) for i in range(m)]
                if multi(L.get('to')) and L.get('in') in ('on', 'off'):     # (its ring stopped; on: started again)
                    k, m = multi(L.get('to'))
                    dsts = ['|_ENTITIES|%s EntityTimer_Input_Stop' % roulette_name(k, i) for i in range(m)]
                    dsts += ['|_ENTITIES|%s EntityBoostTrigger_Input_TurnOff' % launch_name(k, i) for i in range(m)]
                    if L.get('in') == 'on':
                        dsts += ['|_ENTITIES|%s EntityBoostTrigger_Input_TurnOn' % launch_name(k, 0),
                                 '|_ENTITIES|%s EntityTimer_Input_Start' % roulette_name(k, 0)]
                for a2 in srcs:
                    for b2 in dsts:
                        conns.append(T + a2 + ' ' + b2 + N)
                n += 1
            else:
                log('link %s %s -> %s %s: left out (%s)' % (L.get('from'), L.get('out'), L.get('to'), L.get('in'), ea or eb))
        log('links: %d of %d' % (n, len(links)))
    text = ent.decode('latin1')
    i = text.find('CONNECTIONS')
    close = text.rfind('}', 0, i)
    text = text[:close] + ''.join(N + b for b in blocks) + text[close:]
    if conns:
        close = text.rfind('}')                     # CONNECTIONS' closing brace (the file's last)
        text = text[:close] + ''.join(conns) + text[close:]
    log('objects: %d placed (%d entities)' % (len(objects), len(blocks)))
    return text.encode('latin1')


_LOOPS = []                  # place_pieces: each loop piece's trackroads.loop_frame (for loops.txt)
_LAUNCH = []                 # movers that launch the karts they hit: (x, y, z, strength) (for movehit.txt)
_STOCK_LOOPS = []            # place_scenery: stock whole pieces that are loops (stock_loop_shape), their frames once
                             # the race route says which way they are driven (stock_loops_route)
TIMER_MIN, TIMER_MAX = 1.0, 600.0   # a timer's "every": seconds (editor track.h TIMER_MIN / TIMER_MAX)
_GATES = []                  # object_entities: (x, z, open at the start, section, link) of gates on a way with another (gates.txt)
_COLS = []                   # object_entities: (index, MOVERS entry, "hull") of movers with hulls of their own (mover_cols)
_LEVEL = ['']                # the level's name (lower case) while object_entities runs
_BREAKS = []                 # object_entities: (index, stock model, our file name, size, retex {old: new}) of breakables of
                             # another size or with textures of their own
_SINGLES = []                # object_entities: (x, y, z) of boxes that always give Clobberin' Time with one throw (ONE_THROW)
_SPOTS = []                  # object_entities: (x, y, z as the game has them: the project's, size) of item boxes / creatures of another size
_TROLLS = [False]            # object_entities: the track has trolls (sizes.txt: "trollwalk")
_PCOLS = set()               # object_entities: the sizes of item boxes / potions of another size (pickup_cols)
_CLIPS = []                  # object_entities: (index, MOVERS entry, "clip") of movers with a movement of their own (mover_clips)
_MRETEX = {}                 # object_entities: mover index -> its own textures {old: new} (mover_clips "retex")
_RSIZE = {}                  # object_entities: object index -> its own textures' size [w, l] (retex_size)
_HIDDEN = set()              # object_entities: movers that are invisible ("visible": false)
_LEVERS = []                 # object_entities: (index, {old: new}) levers with textures of their own (lever_models)
_SIZES = {}                  # object_entities: object index -> the drawbridge's size (mover_size; 1 for the others)
_MESHES = {}                 # mover_models: object index -> {"geo": geometry chunk, "pts": hull points, "lo", "hi"} (model space)
_MOINFO = {}                 # mover_models: a moving object's index -> {"off": its look's rest spot from its bone's, "h": its height,
                             #   "game": (.trm path, atomic) for a stock level model, "scale"} (mover_clips)
_MTEXS = set()               # mover_models: the stock textures moving objects' game models draw with (the level's dictionary)
MOVER_MODEL_TRIS = 15000     # a mover's own model: at most this many triangles (one atomic)


def turn_quat(ax, ay, az):
    """A key quaternion (x, y, z, w) for turns in degrees about the part's X, then Y, then Z axis."""
    def q1(i, a):
        q = [0.0, 0.0, 0.0, math.cos(math.radians(a) / 2)]
        q[i] = math.sin(math.radians(a) / 2)
        return q
    def mul(a, b):
        ax_, ay_, az_, aw = a
        bx, by, bz, bw = b
        return [aw * bx + ax_ * bw + ay_ * bz - az_ * by, aw * by - ax_ * bz + ay_ * bw + az_ * bx,
                aw * bz + ax_ * by - ay_ * bx + az_ * bw, aw * bw - ax_ * bx - ay_ * by - az_ * bz]
    return mul(q1(2, az), mul(q1(1, ay), q1(0, ax)))


def mover_models(objects, TT, game, project_dir, log):
    """Movers with a model of their own ("model": the modder's model file, as a "model" object's "file"; "model_scale"):
    its mesh in place of the stock model's (contentpack trm_clip "atomics": each part's bone moves its piece, so the
    mover's movement - stock or its own "clip" - moves the model). Model space as the stock model's: the file's +x is
    the mover's left (as "model" objects: they look as in the modelling program), +z its forward, its middle at the
    mover's spot; the gate's bottom at the mover's foot, a floor's (trapdoor, bridge) top. A two-leaf mover's model is
    cut at its middle: the half behind goes with the back leaf, the rest with the front
    one (MOVERS "leaves"; triangles across the middle are cut there), each in its bone's own space (the stock bone's spot at the clip's start taken off). The
    bridge's beams and chains are left out. Both windings, lit once by the road baker's sun (by the rest pose). Its
    textures go in the level's dictionary (testtrack.EXTRA_TEXTURES, "cm_<sha>" as "model" objects). Sets _MESHES
    (also the collision: mover_cols)."""
    import hashlib
    import struct
    import modelimport as MI
    import rwgeom as G
    import trackbake as B
    import trmclips
    _MESHES.clear()
    _MOINFO.clear()
    _MTEXS.clear()
    texs = list(TT.EXTRA_TEXTURES)
    have = {t[0] for t in texs}

    def tex_of(img):
        if img is None:
            name, w, h, px = 'cm_white', 8, 8, bytes([255]) * (8 * 8 * 4)
        else:
            px, w, h = MI.game_texture(img)
            name = 'cm_' + hashlib.sha1(px).hexdigest()[:12]
        if name not in have:
            have.add(name)
            texs.append((name, w, h, px))
        return name
    for k, o in enumerate(objects):
        if o.get('type') == 'mover' and o.get('kind') == 'object' and not o.get('model') and o.get('level'):
            # a stock level model: its geometry copied in by the recipe (trm_clip "atomics" "from"), its stored
            # space (x mirrored) scaled about the bone; at rest the middle of its bottom on the mover's spot
            lv, ai = str(o['level']), int(o.get('atomic', -1))
            info = scenery_atomic(game, lv, ai)
            if info is None:
                log('moving object %d: game model %s %d not found; the wooden gate instead' % (k, lv, ai))
                continue
            names, lo, hi = info
            sc = min(20.0, max(0.05, float(o.get('scale', 1.0))))
            cs = ((lo[0] + hi[0]) / 2 * sc, lo[1] * sc, (lo[2] + hi[2]) / 2 * sc)
            pts = [tuple(v * sc for v in p) for tri in scenery_tris(game, lv, ai) for p in tri]
            if not pts:
                pts = [(a * sc, b * sc, c * sc) for a in (lo[0], hi[0]) for b in (lo[1], hi[1]) for c in (lo[2], hi[2])]
            _MESHES[k] = {'atomics': {}, 'empty': [], 'pts': {mv_name: pts for mv_name, _, _ in MOVERS['object']['leaves']}}
            _MOINFO[k] = {'off': tuple(-v for v in cs), 'h': (hi[1] - lo[1]) * sc, 'game': ('gcn/levels/%s/%s.trm' % (lv, lv), ai), 'scale': sc}
            if obj_visible(o):
                rtl = {a.lower() for a in obj_retex(o)}
                _MTEXS.update(n for n in names if n.lower() not in rtl)
            log('moving object %d: game model %s %d, %.1f x %.1f x %.1f, %d texture(s)' % (
                k, lv, ai, (hi[0] - lo[0]) * sc, (hi[1] - lo[1]) * sc, (hi[2] - lo[2]) * sc, len(names)))
            continue
        if o.get('type') != 'mover' or not o.get('model'):
            continue
        mv = MOVERS.get(o.get('kind', ''))
        if mv is None:
            continue
        path = o['model']
        if not os.path.isabs(path):
            path = os.path.join(project_dir, path)
        try:
            m = MI.load(path)
        except (SystemExit, OSError, ValueError, KeyError) as e:
            log('mover %d: model %s: %s; the stock model instead' % (k, o['model'], e))
            continue
        ntri = sum(len(p['tris']) for p in m['parts'])
        if ntri > MOVER_MODEL_TRIS:
            log('mover %d: model %s has %d triangles, a mover can have %d; the stock model instead' % (k, o['model'], ntri, MOVER_MODEL_TRIS))
            continue
        t = trmclips.Trm(game.get('gcn/models/%s.trm' % mv['model'].lower()))
        first = {bh: ks[0][1] for bh, typ, ks in t.clip('idle')['channels']}
        rest = {}
        for name, atomic, side in mv['leaves']:          # (a leaf's bone: where it is at the clip's start)
            kb = first.get(trmclips_hash(name))
            rest[name] = struct.unpack_from('<3f', kb, 8) if kb is not None and len(kb) >= 20 else (0.0, 0.0, 0.0)
        lo, hi = m['lo'], m['hi']
        cx, cz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
        floor = len(mv['leaves']) > 1
        y0 = hi[1] if floor else lo[1]
        sc = max(0.01, float(o.get('model_scale', 1.0)))
        yaw = math.radians(float(o.get('yaw', 0)))
        fx, fz = math.sin(yaw), math.cos(yaw)
        L = lambda q: ((q[0] - cx) * sc, (q[1] - y0) * sc, (q[2] - cz) * sc)
        leaf = {name: dict(pos=[], col=[], uv=[], lists=[], names=[]) for name, _, _ in mv['leaves']}

        def cut(poly, sgn):                              # (the polygon's part on one side of z = 0: sgn * z >= 0)
            out = []
            for i in range(len(poly)):
                a, b = poly[i], poly[(i + 1) % len(poly)]
                da, db = sgn * a[0][2], sgn * b[0][2]
                if da >= 0:
                    out.append(a)
                if (da >= 0) != (db >= 0):
                    u = da / (da - db)
                    out.append(tuple(tuple(x + (y - x) * u for x, y in zip(va, vb)) for va, vb in zip(a, b)))
            return out
        for p in m['parts']:
            tn = tex_of(p['image'])
            base_c = p['color'] if p['image'] is None else (255, 255, 255, p['color'][3])
            vc = []
            for q, n in zip(p['pos'], p['nrm']):
                n = n or (0.0, 1.0, 0.0)
                wn = (-n[0] * fz + n[2] * fx, n[1], n[0] * fx + n[2] * fz)       # (the rest pose's world normal)
                ln = math.sqrt(sum(v * v for v in wn)) or 1.0
                ndl = max(0.0, sum(wn[i] / ln * B.SUN[i] for i in range(3)))
                vc.append(tuple(int(min(255, (B.AMBIENT[i] + B.SUN_COLOUR[i] * ndl) * base_c[i] / 255)) for i in range(3)) + (base_c[3],))
            for tri in p['tris']:
                poly = [(L(p['pos'][i]), vc[i], (float(p['uv'][i][0]), float(p['uv'][i][1]))) for i in tri]
                for name, atomic, side in mv['leaves']:  # (a two-leaf mover: cut at its middle, z = 0)
                    piece = poly if side == 0 else cut(poly, side)
                    if len(piece) < 3:
                        continue
                    lf, r = leaf[name], rest[name]
                    if tn not in lf['names']:
                        lf['names'].append(tn)
                        lf['lists'].append([])
                    off = len(lf['pos'])
                    for v, c, uv in piece:
                        lf['pos'].append((v[0] - r[0], v[1] - r[1], v[2] - r[2]))
                        lf['col'].append(tuple(int(round(x)) for x in c))
                        lf['uv'].append(uv)
                    for j in range(1, len(piece) - 1):
                        lf['lists'][lf['names'].index(tn)] += [(off, off + j, off + j + 1), (off, off + j + 1, off + j)]
        ms = {'atomics': {}, 'empty': [], 'pts': {}}
        for name, atomic, side in mv['leaves']:
            lf = leaf[name]
            if not lf['pos']:
                ms['empty'].append(atomic)
                continue
            mesh = G.make_mesh(lf['pos'], lf['col'], lf['uv'], lf['lists'])
            ms['atomics'][atomic] = G.geometry_chunk(mesh, None, atomic + 1, flags=0x0101000F,
                                                     materials=[G.material_chunk(tn) for tn in lf['names']])
            ms['pts'][name] = lf['pos']
        mine = {a for _, a, _ in mv['leaves']}
        ms['empty'] += [a for a in range(t.counts[2]) if a not in mine]        # (the bridge's beams and chains)
        _MESHES[k] = ms
        _MOINFO[k] = {'h': (hi[1] - lo[1]) * sc}         # (it turns about its middle: object_clip, mover_place)
        log('mover %d: its own model %s: %d triangles, %d texture(s), %.1f x %.1f x %.1f%s' % (
            k, o['model'], ntri, len({n for lf in leaf.values() for n in lf['names']}), (hi[0] - lo[0]) * sc, (hi[1] - lo[1]) * sc,
            (hi[2] - lo[2]) * sc, '' if not floor else ' (cut in two: %s)' % ', '.join('%s %d corners' % (n, len(leaf[n]['pos'])) for n, _, _ in mv['leaves'])))
    TT.EXTRA_TEXTURES = tuple(texs)


def trmclips_hash(name):
    """A bone's hash: case-sensitive FNV-1a of its name (trmclips.fnv1a lower-cases: clip names only)."""
    h = 0x811C9DC5
    for c in name.encode('latin1'):
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def hull_points(pts):
    """A convex hull for a .col from a point cloud: the points furthest along 26 directions (the axes, the edge and the
    corner diagonals: at most 26 corners, as the stock hulls' 8..23) and the triangles of their hull, outward, with
    normals and edge flags (colfile layout; the game keeps only the corners: a face of 4+ corners gets every triangle
    of them)."""
    dirs = [(a, b, c) for a in (-1, 0, 1) for b in (-1, 0, 1) for c in (-1, 0, 1) if (a, b, c) != (0, 0, 0)]
    v = []
    for d in dirs:
        q = max(pts, key=lambda p: p[0] * d[0] + p[1] * d[1] + p[2] * d[2])
        if all(math.dist(q, w) > 1e-4 for w in v):
            v.append(tuple(q))
    tris, nrms = [], []
    for i in range(len(v)):
        for j in range(i + 1, len(v)):
            for l in range(j + 1, len(v)):
                A, Bp, Cp = v[i], v[j], v[l]
                u = [Bp[t] - A[t] for t in range(3)]
                w = [Cp[t] - A[t] for t in range(3)]
                nn = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]]
                ln = math.sqrt(sum(x * x for x in nn))
                if ln < 1e-9:
                    continue
                nn = [x / ln for x in nn]
                sd = [sum(nn[t] * (p[t] - A[t]) for t in range(3)) for p in v]
                if all(x <= 1e-4 for x in sd):           # (every corner behind: an outward face)
                    tris.append([i, j, l]); nrms.append(nn)
                elif all(x >= -1e-4 for x in sd):        # (every corner in front: the face the other way round)
                    tris.append([i, l, j]); nrms.append([-x for x in nn])
    lo = [min(p[t] for p in v) for t in range(3)]
    hi = [max(p[t] for p in v) for t in range(3)]
    return {'min': lo, 'max': hi, 'verts': [list(p) for p in v], 'tris': tris, 'normals': nrms, 'edges': [7] * len(tris)}


def mover_clips(out, game, files, lid, log):
    """Movers with a movement of their own: the stock model with its clip "idle" replaced, as a recipe (contentpack
    trm_clip: built from the player's game when the pack is installed), files "trm_m<k>" -> gcn/levels/<level>/
    <level>_m<k>.trm. "clip" (the shut pose at 0 s, open at "seconds"; "ease": a smooth start and stop):
      the gate (one part):  "move": [right, up, forward], "turn": [tip forward, turn, lean] degrees - the editor's frame
                            (the model's own x is mirrored: its +x is the mover's left; +90 tip lays the top forward);
                            angles are scaled along the way, as the editor's preview draws it
      the trapdoor:         "swing": degrees each leaf swings down (stock 90), or [back leaf, front leaf] (minus: up)
      the bridge:           "swing": degrees its leaves are raised when shut (stock 30), "seconds" to lower them (6);
                            always a clip of ours (MOVERS "reverse": shut = raised); the beams and chains follow
      tests (one part):     "keys": [{"t", "turn", "move"}] in the model's own frame
    The stock events stay at the ends (21 at the start, 22 at the end: the open / shut sounds). A hull follows its part
    (the .col part name is the bone's case-sensitive FNV-1a hash), so the collision moves with the clip."""
    import struct
    import trmclips
    def own_model(e, k):                                 # (a model of its own: each leaf's geometry, the rest empty)
        ms = _MESHES[k]
        e['atomics'] = [{'atomic': a, 'geometry': C.store(out, '%s_m%d_a%d.geo' % (lid, k, a), g, game, [])}
                        for a, g in sorted(ms['atomics'].items())]
        if ms['empty']:
            e['empty'] = sorted(ms['empty'])
    for k, mv, clip in _CLIPS:
        path = 'gcn/models/%s.trm' % mv['model'].lower()
        if mv.get('object'):
            object_clip(out, game, files, lid, log, k, mv, clip or {}, own_model)
            continue
        if clip is None and not mv.get('reverse'):       # (a model / textures of its own with the stock movement)
            e = {'derive': 'trm_clip', 'base': path, 'name': '%s_m%d.trm' % (lid, k)}
            if k in _MESHES:
                own_model(e, k)
            if k in _MRETEX:
                e['retex'] = dict(sorted(_MRETEX[k].items()))
                if k in _RSIZE:
                    e['retex_size'] = _RSIZE[k]
            if k in _HIDDEN:
                hide_model(e, game)
            e['sha1'] = C.sha1(C.resolve(out, e, game))
            files['trm_m%d' % k] = e
            log('mover %d: %s (%s), the stock movement' % (k, 'invisible' if k in _HIDDEN else 'its own model' if k in _MESHES else 'its own textures', e['name']))
            continue
        clip = clip or {}
        t = trmclips.Trm(game.get(path))
        idle = t.clip('idle')
        chans = idle['channels']
        secs = min(max(float(clip.get('seconds', 6.0 if mv.get('reverse') else idle['seconds'])), 0.1), 60.0)
        ease = bool(clip.get('ease'))
        S = lambda f: f * f * (3 - 2 * f) if ease else f
        steps = [secs * q / 8 for q in range(9)]

        def rest(ch):
            bh, typ, ks = ch
            k0, k1 = ks[0][1], ks[-1][1]
            o = 8 if typ & 4 else 0
            q0 = trmclips.key_quat(k0) if typ & 4 else (0.0, 0.0, 0.0, 1.0)
            q1 = trmclips.key_quat(k1) if typ & 4 else (0.0, 0.0, 0.0, 1.0)
            p0 = struct.unpack_from('<3f', k0, o) if typ & 2 else (0.0, 0.0, 0.0)
            return q0, q1, p0
        out_ch = []
        if mv.get('reverse'):                            # the bridge: the stock rise scaled, backwards
            wait, span, ang = BRIDGE_RISE
            kf = float(clip.get('swing', ang)) / ang
            size = _SIZES.get(k, 1.0)                    # (its size: the bones' spots here, the geometry by the recipe's "scale")
            steps = [secs * q / 12 for q in range(13)]

            def at(ks, tau):                             # (a channel's pose at stock time tau: keys interpolated)
                j = max(i for i in range(len(ks)) if ks[i][0] <= tau + 1e-9)
                a0, a1 = ks[j], ks[min(j + 1, len(ks) - 1)]
                u = 0.0 if a1[0] <= a0[0] else (tau - a0[0]) / (a1[0] - a0[0])
                qa, qb = trmclips.key_quat(a0[1]), trmclips.key_quat(a1[1])
                if sum(x * y for x, y in zip(qa, qb)) < 0:
                    qb = [-v for v in qb]
                q = [qa[i] + (qb[i] - qa[i]) * u for i in range(4)]
                n = math.sqrt(sum(v * v for v in q))
                pa, pb = struct.unpack_from('<3f', a0[1], 8), struct.unpack_from('<3f', a1[1], 8)
                return [v / n for v in q], [pa[i] + (pb[i] - pa[i]) * u for i in range(3)]
            for bh, typ, ks in chans:
                if typ != 6:
                    raise SystemExit('mover %d: the bridge\'s channel %08X is of type %d' % (k, bh, typ))
                q0, p0 = at(ks, 0.0)[0], at(ks, wait)[1]  # (the flat pose: turns at 0 s; spots after the chains' stray first key)
                qi = (-q0[0], -q0[1], -q0[2], q0[3])
                keys = []
                for tt in steps:
                    tau = span * (1 - S(tt / secs))
                    q, pp = at(ks, tau)[0], at(ks, max(wait, tau))[1]
                    d = trmclips.qmul(qi, q)             # (from the start pose, its angle scaled)
                    w = max(-1.0, min(1.0, d[3]))
                    a = 2 * math.acos(w)
                    sn = math.sin(a / 2)
                    ax = [v / sn for v in d[:3]] if sn > 1e-9 else [1.0, 0.0, 0.0]
                    d2 = [ax[0] * math.sin(a * kf / 2), ax[1] * math.sin(a * kf / 2), ax[2] * math.sin(a * kf / 2), math.cos(a * kf / 2)]
                    keys.append([tt, list(trmclips.qmul(q0, d2)), [(p0[i] + (pp[i] - p0[i]) * kf) * size for i in range(3)]])
                out_ch.append((bh, keys))
            what = 'raised %g degrees when shut, lowered to open' % (ang * kf) + (', size %g' % size if size != 1.0 else '')
        elif clip.get('keys'):
            if len(chans) != 1:
                raise SystemExit('mover %d: "keys" works on movers of one part (the floodgate)' % k)
            keys = sorted(clip['keys'], key=lambda q: float(q.get('t', 0)))
            if len(keys) < 2 or float(keys[0].get('t', 0)) != 0 or float(keys[-1].get('t', 0)) > secs:
                raise SystemExit('mover %d: "clip" needs 2+ keys from t 0 to at most "seconds"' % k)
            out_ch.append((chans[0][0], [[float(q.get('t', 0)), list(turn_quat(*(q.get('turn') or [0, 0, 0]))),
                                          [float(v) for v in (q.get('move') or [0, 0, 0])]] for q in keys]))
            what = '%d keys' % len(keys)
        elif 'swing' in clip:
            sws = clip['swing'] if isinstance(clip['swing'], list) else None
            sw = float(sws[0] if sws else clip['swing'])
            leaf_no = {trmclips_hash(n): i for i, (n, _, _) in enumerate(mv['leaves'])}
            for ch in chans:
                if sws:                                  # (each leaf its own: [back, front])
                    sw = float(sws[min(leaf_no.get(ch[0], 0), len(sws) - 1)])
                q0, q1, p0 = rest(ch)
                if abs(q0[3]) < 0.9999 or abs(q1[3]) > 0.9999:
                    raise SystemExit('mover %d: "swing" works on parts that swing from rest (the trapdoor)' % k)
                ax = q1[:3]
                n = math.sqrt(sum(v * v for v in ax))
                ax = [v / n for v in ax]
                out_ch.append((ch[0], [[tt, [ax[0] * math.sin(math.radians(sw * S(tt / secs)) / 2),
                                             ax[1] * math.sin(math.radians(sw * S(tt / secs)) / 2),
                                             ax[2] * math.sin(math.radians(sw * S(tt / secs)) / 2),
                                             math.cos(math.radians(sw * S(tt / secs)) / 2)], list(p0)] for tt in steps]))
            what = 'its leaves swing %s degrees' % ('/'.join('%g' % float(v) for v in sws) if sws else '%g' % sw)
        else:
            if len(chans) != 1:
                raise SystemExit('mover %d: "move" / "turn" work on movers of one part (the gate); the trapdoor takes "swing"' % k)
            mr, mu, mf = [float(v) for v in (clip.get('move') or [0, 0, 0])]
            tf, tt_, tl = [float(v) for v in (clip.get('turn') or [0, 0, 0])]
            q0, _, p0 = rest(chans[0])
            out_ch.append((chans[0][0], [[tt, list(trmclips.qmul(q0, turn_quat(tf * S(tt / secs), -tt_ * S(tt / secs), -tl * S(tt / secs)))),
                                          [p0[0] - mr * S(tt / secs), p0[1] + mu * S(tt / secs), p0[2] + mf * S(tt / secs)]] for tt in steps]))
            what = 'move %g/%g/%g, turn %g/%g/%g' % (mr, mu, mf, tf, tt_, tl)
        ev = idle['events']
        events = [[0.0, ev[0][1]], [secs, ev[-1][1]]] if len(ev) >= 2 else [[e[0] * secs / idle['seconds'], e[1]] for e in ev]
        if mv.get('reverse'):                            # (backwards: its sound, event 21, as it starts to lower)
            events = [[0.0, 21], [secs, 22]]
        e = {'derive': 'trm_clip', 'base': path, 'name': '%s_m%d.trm' % (lid, k),
             'clips': [{'name': 'idle', 'seconds': secs, 'events': events,
                        'channels': [{'bone': '%08X' % bh, 'keys': [[round(float(a), 6), [round(v, 6) for v in q], [round(v, 6) for v in pp]]
                                                                    for a, q, pp in ks]} for bh, ks in out_ch]}]}
        if k in _MESHES:                                 # (and a model of its own)
            own_model(e, k)
            what += ', its own model'
        if _SIZES.get(k, 1.0) != 1.0:
            e['scale'] = round(_SIZES[k], 4)
        if k in _MRETEX:                                 # (its own textures)
            e['retex'] = dict(sorted(_MRETEX[k].items()))
            if k in _RSIZE:
                e['retex_size'] = _RSIZE[k]
            what += ', its own textures'
        if k in _HIDDEN:
            hide_model(e, game)
            what += ', invisible'
        e['sha1'] = C.sha1(C.resolve(out, e, game))
        files['trm_m%d' % k] = e
        log('mover %d: its own movement (%s): %s over %g s%s' % (k, e['name'], what, secs, ', smooth' if ease else ''))


def motion_keys(mo):
    """A moving object's "motion" keys [(t, move, turn)], in time order, from t 0 (at least two)."""
    keys = []
    for q in mo.get('keys') or []:
        if isinstance(q, dict):
            keys.append((min(600.0, max(0.0, float(q.get('t', 0)))), [float(v) for v in (q.get('move') or [0, 0, 0])][:3],
                         [float(v) for v in (q.get('turn') or [0, 0, 0])][:3]))
    keys.sort(key=lambda q: q[0])
    if not keys:
        keys = [(0.0, [0.0] * 3, [0.0] * 3), (4.0, [0.0] * 3, [0.0, 360.0, 0.0])]
    if keys[0][0] > 0:
        keys.insert(0, (0.0, keys[0][1], keys[0][2]))
    if len(keys) < 2 or keys[-1][0] < 0.1:
        keys.append((max(0.1, keys[-1][0] + 1.0), keys[-1][1], keys[-1][2]))
    return keys


def motion_pose(keys, t, ease):
    """(move, turn) at t seconds: straight (or smooth) between keys - as the editor's mo_pose."""
    if t <= keys[0][0]:
        return keys[0][1], keys[0][2]
    for (t0, m0, r0), (t1, m1, r1) in zip(keys, keys[1:]):
        if t <= t1:
            u = (t - t0) / max(1e-4, t1 - t0)
            if ease:
                u = u * u * (3 - 2 * u)
            return [a + (b - a) * u for a, b in zip(m0, m1)], [a + (b - a) * u for a, b in zip(r0, r1)]
    return keys[-1][1], keys[-1][2]


def object_clip(out, game, files, lid, log, k, mv, clip, own_model):
    """A moving object's model: the floodgate's with its look (mover_models) and a clip "idle" from its "motion" keys:
    each key's move (right, up, forward) and turn (tip forward, turn round, lean; degrees) - the editor's frame, the
    model's x mirrored as the gate's - turned about the middle of its look (its height / 2 over its bottom), sampled
    often enough for the game to follow (every 20 degrees or less; 6 a key with "ease"). No events (no sounds)."""
    import struct
    import trmclips
    path = 'gcn/models/%s.trm' % mv['model'].lower()
    t = trmclips.Trm(game.get(path))
    chans = t.clip('idle')['channels']
    bh, typ, ks = chans[0]
    k0 = ks[0][1]
    q0 = trmclips.key_quat(k0) if typ & 4 else (0.0, 0.0, 0.0, 1.0)
    p0 = struct.unpack_from('<3f', k0, 8 if typ & 4 else 0) if typ & 2 else (0.0, 0.0, 0.0)
    mo = clip.get('motion') or {}
    keys = motion_keys(mo)
    ease = bool(mo.get('ease'))
    info = _MOINFO.get(k, {})
    off = info.get('off', tuple(p0))                     # (its own model / the gate: its geometry is at the bone's rest spot)
    h = float(info.get('h', MOVER_GATE_H))
    pv = (0.0, h / 2, 0.0)
    pitch, roll = clip.get('stand') or (0.0, 0.0)        # (how it stands, its Rotation: turned over, then tipped, before its keys
    qb = turn_quat(pitch, 0.0, 0.0) if pitch else (0.0, 0.0, 0.0, 1.0)   #  turn it - the editor's mover_point; x mirrored: the roll the other way)
    if roll:
        qb = trmclips.qmul(qb, turn_quat(0.0, 0.0, -roll))
    times = []
    for (t0, m0, r0), (t1, m1, r1) in zip(keys, keys[1:]):
        if t1 <= t0:
            continue
        n = max(1, int(math.ceil(max(abs(b - a) for a, b in zip(r0, r1)) / 20.0)), 6 if ease else 1)
        n = min(n, 400)
        times += [t0 + (t1 - t0) * j / n for j in range(n)]
    times.append(keys[-1][0])
    out_keys = []
    for tt in times:
        mvv, tn = motion_pose(keys, tt, ease)
        q = trmclips.qmul(trmclips.qmul(q0, turn_quat(tn[0], -tn[1], -tn[2])), qb)
        R = trmclips.qrows(q)
        a = trmclips._vm([off[i] - pv[i] for i in range(3)], R)
        mm = (-mvv[0], mvv[1], mvv[2])
        out_keys.append([round(tt, 6), [round(v, 6) for v in q], [round(a[i] + pv[i] + mm[i], 6) for i in range(3)]])
    secs = keys[-1][0]
    e = {'derive': 'trm_clip', 'base': path, 'name': '%s_m%d.trm' % (lid, k),
         'clips': [{'name': 'idle', 'seconds': secs, 'events': [],
                    'channels': [{'bone': '%08X' % bh, 'keys': out_keys}]}]}
    what = '%d keys (%d in the clip) over %g s' % (len(keys), len(out_keys), secs)
    if 'game' in info:                                   # (a stock level model: its geometry, from the player's game)
        e['atomics'] = [{'atomic': 0, 'from': info['game'][0], 'from_atomic': info['game'][1]}]
        if info.get('scale', 1.0) != 1.0:
            e['scale'] = round(info['scale'], 4)
        what += ', game model %s %d' % (info['game'][0].split('/')[-1], info['game'][1])
    elif k in _MESHES:
        own_model(e, k)
        what += ', its own model'
    if k in _MRETEX:                                     # (its own textures: user 2026-12-26)
        e['retex'] = dict(sorted(_MRETEX[k].items()))
        if k in _RSIZE:
            e['retex_size'] = _RSIZE[k]
        what += ', its own textures'
    if k in _HIDDEN:
        hide_model(e, game)
        what += ', invisible'
    if pitch or roll:
        what += ', standing tipped %g, turned over %g' % (pitch, roll)
    e['sha1'] = C.sha1(C.resolve(out, e, game))
    files['trm_m%d' % k] = e
    log('moving object %d (%s): %s%s' % (k, e['name'], what, ', smooth' if ease else ''))


MOVER_GATE_H = 15.4          # the wooden gate's height (MOVER_KINDS in the editor): a moving object with its look turns about 7.7 up


# THE START CAMERA (user 2026-12-26: "Way to make your own flying camera that plays at the start of the race before
# countdown"): the stock intro's model (one bone, clip "idle") with a clip of our own. RE (SNC_CAMLOG against Suburbs'
# keys): the world animation is not relative (m_bRelativeTransform 0), so a key is the camera itself: its position with
# x mirrored, and M R M (M = x mirrored) for the camera's rows R = right (up x forward), up, forward; m_fSpeed is the
# clip's speed. Project "intro": {"mode": "auto" (default: Suburbs' own flight, moved to the start line) / "own" /
# "none", "smooth": true, "keys": [{"secs": from the key before, "at": [x, y, z], "yaw", "pitch": degrees}]}; the
# editor's view: forward = (cos p sin y, sin p, -cos p cos y). track.h intro_pose is the same path.
INTRO_TRM = 'gcn/models/animintrosuburbs.trm'
INTRO_GFX = b'models|AnimIntroSuburbs.trm'
INTRO_MAX = 60.0


def intro_keys(project):
    keys, t = [], 0.0
    for k in (project.get('intro') or {}).get('keys') or []:
        t += max(0.1, float(k.get('secs', 3.0))) if keys else 0.0
        yaw = float(k.get('yaw', 0.0))
        if keys:                                             # (the short way round)
            yaw = keys[-1][2] + (yaw - keys[-1][2] + 180.0) % 360.0 - 180.0
        keys.append((t, tuple(float(v) for v in k['at'][:3]), yaw, float(k.get('pitch', 0.0))))
    return keys


def intro_pose(keys, t, smooth):
    """(x, y, z, yaw, pitch) at t: straight between the keys, or a smooth curve through them that starts and ends still."""
    v = [k[1] + (k[2], k[3]) for k in keys]
    if t <= keys[0][0] or len(keys) < 2:
        return v[0]
    if t >= keys[-1][0]:
        return v[-1]
    i = max(j for j in range(len(keys) - 1) if keys[j][0] <= t)
    h = keys[i + 1][0] - keys[i][0]
    u = (t - keys[i][0]) / h
    if not smooth:
        return tuple(a + (b - a) * u for a, b in zip(v[i], v[i + 1]))

    def tan(j, c):
        if j <= 0 or j >= len(keys) - 1:
            return 0.0
        return (v[j + 1][c] - v[j - 1][c]) / (keys[j + 1][0] - keys[j - 1][0])
    u2, u3 = u * u, u * u * u
    return tuple((2 * u3 - 3 * u2 + 1) * v[i][c] + (u3 - 2 * u2 + u) * h * tan(i, c) + (3 * u2 - 2 * u3) * v[i + 1][c] + (u3 - u2) * h * tan(i + 1, c) for c in range(5))


def rows_quat(R):
    """(x, y, z, w) of rows R (trmclips.qrows the other way)."""
    import trmclips
    m = [[R[c][r] for c in range(3)] for r in range(3)]
    tr = m[0][0] + m[1][1] + m[2][2]
    if tr > 0:
        s = math.sqrt(tr + 1.0) * 2
        q = ((m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, s / 4)
    else:
        i = max(range(3), key=lambda a: m[a][a])
        j, k = (i + 1) % 3, (i + 2) % 3
        s = math.sqrt(max(1e-12, 1.0 + m[i][i] - m[j][j] - m[k][k])) * 2
        q = [0.0] * 4
        q[i] = s / 4
        q[j], q[k] = (m[j][i] + m[i][j]) / s, (m[k][i] + m[i][k]) / s
        q[3] = (m[k][j] - m[j][k]) / s
        q = tuple(q)
    n = math.sqrt(sum(a * a for a in q))
    q = tuple(a / n for a in q)

    def err(w):
        Q = trmclips.qrows(w)
        return sum(abs(Q[a][b] - R[a][b]) for a in range(3) for b in range(3))
    return min((q, (-q[0], -q[1], -q[2], q[3])), key=err)       # (either handedness of qrows)


def intro_key(pos, yaw, pitch):
    """A camera (the editor's frame) as the clip's (quaternion, position)."""
    y, p = math.radians(yaw), math.radians(pitch)
    f = (math.cos(p) * math.sin(y), math.sin(p), -math.cos(p) * math.cos(y))
    u = (-math.sin(p) * math.sin(y), math.cos(p), math.sin(p) * math.cos(y))
    r = (u[1] * f[2] - u[2] * f[1], u[2] * f[0] - u[0] * f[2], u[0] * f[1] - u[1] * f[0])
    M = (-1.0, 1.0, 1.0)
    return rows_quat([[M[a] * R[b] * M[b] for b in range(3)] for a, R in enumerate((r, u, f))]), (-pos[0], pos[1], pos[2])


def intro_mode(project, fast):
    if fast and not project.get('test_intro'):
        return 'none'
    it = project.get('intro') or {}
    m = it.get('mode', 'auto')
    return m if m in ('none', 'auto') or it.get('keys') else 'auto'


def intro_entity(ent, lid, mode):
    """The level entities: no fly-through (straight to the start flags), or our clip's model at full speed."""
    if mode == 'none':
        return ent.replace(b'|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|FlyThroughController_FlyThroughController '
                           b'EntityFlyThroughController_Input_Start',
                           b'|_ENTITIES|LEVEL_LEVEL EntityLevel_Output_LevelLoaded |_ENTITIES|AnimStartFlags_AnimStartFlags '
                           b'EntityWorldAnimation_Input_Start')
    i = ent.index(INTRO_GFX)
    j = ent.index(b'}', i)
    blk = ent[i:j].replace(INTRO_GFX, b'levels|%s/%s_intro.trm' % (lid.encode(), lid.encode()))
    return ent[:i] + re.sub(rb'(fp32 m_fSpeed = )[\d.]+', b'\\g<1>1.000000', blk) + ent[j:]


def _start_place(ent):
    """The starting grid's position and forward (game space) in level entities."""
    t = ent.decode('latin1')
    v = [float(x) for x in re.search(r'EntityStartingGrid \S+\s*\{\s*Transform\s*\{\s*([^}]*)\}', t).group(1).split()]
    n = math.hypot(v[8], v[10]) or 1.0
    return (-v[12], v[13], v[14]), (-v[8] / n, v[10] / n)


def intro_clip(out, game, files, lid, project, mode, ent, log):
    """files["trm_intro"]: the stock intro camera's model with the project's flight (see above)."""
    import struct
    import trmclips
    t = trmclips.Trm(game.get(INTRO_TRM))
    c = t.clip('idle')
    bh, typ, ks = c['channels'][0]
    if mode == 'auto':                                       # Suburbs' flight, turned and moved from its start line to this one
        (gx, gy, gz), (fx, fz) = _start_place(game.get(level_paths(SUBURBS)['ent']))
        (hx, hy, hz), (kx, kz) = _start_place(ent)
        co, si = fx * kx + fz * kz, fx * kz - fz * kx        # (the turn from one way to the other: x' = x co - z si)
        q2 = rows_quat([[co, 0.0, -si], [0.0, 1.0, 0.0], [si, 0.0, co]])   # (in the clip's mirrored x)
        secs, keys = 10.0, []
        for tt, k in ks:
            p = struct.unpack_from('<3f', k, 8)
            dx, dz = -p[0] - gx, p[2] - gz
            keys.append([round(tt * 2, 6), [round(v, 6) for v in trmclips.qmul(q2, trmclips.key_quat(k))],
                         [round(-(hx + dx * co - dz * si), 4), round(hy + p[1] - gy, 4), round(hz + dx * si + dz * co, 4)]])
        what = "Suburbs' flight at this start line, %g s" % secs
    else:
        pts = intro_keys(project)
        smooth = bool((project.get('intro') or {}).get('smooth', True))
        if len(pts) == 1:
            pts.append((3.0,) + pts[0][1:])
        if pts[-1][0] > INTRO_MAX:                           # (no longer than a minute: played faster)
            pts = [(a * INTRO_MAX / pts[-1][0],) + tuple(b) for a, *b in pts]
        secs = pts[-1][0]
        n = min(400, max(2, int(secs * 15)))
        ts = sorted({round(secs * j / n, 6) for j in range(n + 1)} | {round(p[0], 6) for p in pts})
        keys = []
        for tt in ts:
            x, y, z, yaw, pitch = intro_pose(pts, tt, smooth)
            q, p = intro_key((x, y, z), yaw, pitch)
            if keys and sum(a * b for a, b in zip(q, keys[-1][1])) < 0:
                q = tuple(-a for a in q)
            keys.append([tt, [round(v, 6) for v in q], [round(v, 4) for v in p]])
        what = 'your own flight, %d points, %.1f s%s' % (len((project.get('intro') or {}).get('keys') or []), secs, ', smooth' if smooth else '')
    e = {'derive': 'trm_clip', 'base': INTRO_TRM, 'name': '%s_intro.trm' % lid,
         'clips': [{'name': 'idle', 'seconds': secs, 'events': [], 'channels': [{'bone': '%08X' % bh, 'keys': keys}]}]}
    e['sha1'] = C.sha1(C.resolve(out, e, game))
    files['trm_intro'] = e
    log('start camera: %s' % what)


def lever_models(out, game, files, lid, log):
    """Levers with textures of their own: a copy of the lever's model (and its clip) with them renamed (contentpack
    trm_clip "retex"), files "trm_l<k>" -> gcn/levels/<level>/<level>_l<k>.trm ("levels|<level>/<name>")."""
    for k, rt, hid in _LEVERS:
        fn = '%s_l%d.trm' % (lid, k)
        e = {'derive': 'trm_clip', 'base': 'gcn/models/%s.trm' % LEVER_MODEL.lower(), 'name': fn, 'retex': dict(sorted(rt.items()))}
        if k in _RSIZE:
            e['retex_size'] = _RSIZE[k]
        if hid:                                          # (invisible: "visible": false)
            hide_model(e, game)
        e['sha1'] = C.sha1(C.resolve(out, e, game))
        files['trm_l%d' % k] = e
        log('lever %d: %s (%s)' % (k, 'invisible' if hid else 'its own textures', fn))


def breakable_models(out, game, files, lid, log):
    """Breakables of another size or with textures of their own: their models (and break models) scaled / renamed copies
    (contentpack trm_clip "scale" + "scale_clips", "retex"), files "trm_b<k>" / "trm_b<k>x" (installed at
    gcn/levels/<level>/, "levels|<level>/<name>")."""
    for k, model, fn, sz, rt, hid in _BREAKS:
        e = {'derive': 'trm_clip', 'base': 'gcn/models/%s.trm' % model.lower(), 'name': fn, 'scale': sz, 'scale_clips': True}
        if rt:
            e['retex'] = dict(sorted(rt.items()))
            if k in _RSIZE:
                e['retex_size'] = _RSIZE[k]
        if hid:
            hide_model(e, game)
        e['sha1'] = C.sha1(C.resolve(out, e, game))
        files['trm_' + fn[len(lid) + 1:-4]] = e
        log('breakable %d: %s at %g times its size%s%s (%s)' % (k, model, sz, ', own textures' if rt else '', ', invisible' if hid else '', fn))


def pickup_cols(out, game, files, lid, log):
    """Item boxes / potions of another size: where racers pick them up (common/models/pickupitem.col: one sphere)
    scaled, one .col per size, files "col_p<size x 100>" (common/levels/<level>/<level>_p<n>.col)."""
    import colfile
    for sz in sorted(_PCOLS):
        c = colfile.read(game.get('common/models/pickupitem.col'))
        c['spheres'] = [r * sz for r in c['spheres']]
        for p in c['parts']:
            if 'pos' in p:
                p['pos'] = [v * sz for v in p['pos']]
        fn = '%s_p%d.col' % (lid, round(sz * 100))
        files['col_p%d' % round(sz * 100)] = C.store(out, fn, colfile.write(c), game, [])
        log('item boxes at %g times their size: their pickup sphere %s' % (sz, fn))


def o_kind(mv):
    return next((n for n, v in MOVERS.items() if v is mv), '?')


def mover_cols(out, game, files, lid, log):
    """Movers with collision hulls of their own ("hull": [[x0, y0, z0, x1, y1, z1], ...] - boxes in the mover's own
    space - right, up, forward, as the editor - one per part of its stock .col, in that order): a .col per mover (tools/colfile.py) in the pack, files
    "col_m<k>" (devtools/installer.track_cols puts it at common/levels/<level>/<level>_m<k>.col). Each box follows the
    model node its stock part names (x_AnimFionaFloodgate, ...), so it moves with the animation as the stock hull does."""
    import colfile
    for k, mv, boxes in _COLS:
        stock = colfile.read(game.get('common/models/%s.col' % mv['col'].lower()))
        parts = stock['parts']
        if boxes == 'stock':                             # (the stock hulls, scaled below: a drawbridge of another size)
            hulls = [{kk: [list(v) for v in vv] if kk in ('verts', 'tris', 'normals') else list(vv) for kk, vv in stock['hulls'][p['index']].items()}
                     for p in parts]
            boxes = None
        elif boxes in ('model', 'shape'):                  # a model of its own: each part's piece's bounds, or its shape (mover_models)
            ms = _MESHES[k]
            hulls = []
            for pt in parts:
                pts = ms['pts'].get(pt['name'])
                if not pts:                              # (no piece on that leaf: a speck at its hinge)
                    hulls.append(colfile.hull_from_box([0.0, -0.01, 0.0], [0.01, 0.0, 0.01]))
                elif boxes == 'model':
                    hulls.append(colfile.hull_from_box([min(v[i] for v in pts) for i in range(3)], [max(v[i] for v in pts) for i in range(3)]))
                else:
                    hulls.append(hull_points(pts))
            boxes = None
        elif len(boxes) != len(parts) or any(len(b) != 6 for b in boxes):
            raise SystemExit('mover %d: "hull" needs %d box(es) of 6 numbers (x0 y0 z0 x1 y1 z1) for its %s' % (
                k, len(parts), ', '.join(p['name'] for p in parts)))
        if boxes is not None:
            hulls = [colfile.hull_from_box([-max(b[0], b[3]), min(b[1], b[4]), min(b[2], b[5])],    # (right -> the model's -x)
                                           [-min(b[0], b[3]), max(b[1], b[4]), max(b[2], b[5])]) for b in boxes]
        f = _SIZES.get(k, 1.0)
        if f != 1.0:                                     # (the drawbridge's size: hulls in its bones' space, scaled as its model)
            for h in hulls:
                h['verts'] = [[v * f for v in p] for p in h['verts']]
                h['min'] = [v * f for v in h['min']]
                h['max'] = [v * f for v in h['max']]
        c = {'magic': 0xDCDC0008, 'npool': len(parts), 'boxes': [], 'capsules': [], 'spheres': [], 'hulls': hulls, 'unk': 0,
             'parts': [{'type': 3, 'index': i, 'flags': p['flags'], 'skip': 0, 'name': p['name'], 'extra': 0,
                        'matrix': p['matrix']} for i, p in enumerate(parts)]}
        fn = '%s_m%d.col' % (lid, k)
        files['col_m%d' % k] = C.store(out, fn, colfile.write(c), game, [])
        log('mover %d: its own collision (%s): %s' % (k, fn, '; '.join('%s %s %s..%s' % (
            p['name'], 'box' if len(h['verts']) == 8 else 'shape of %d corners' % len(h['verts']), ['%g' % v for v in h['min']],
            ['%g' % v for v in h['max']]) for p, h in zip(parts, hulls))))


def gates_file(out, level, log):
    """gates.txt for the port (port/runtime/aigate.c): the level's name and each gate (mover) that stands on a way the
    racing line has another way round: its position and the racing-line link it stands on. While it is shut the port
    keeps the AI racers' plans off that link (and has them plan again whenever it opens or shuts). Nothing (and an old
    one removed) when there is none."""
    path = os.path.join(out, 'gates.txt')
    if not _GATES:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor gates (port/runtime/aigate.c)', 'level %s' % level]
    for x, z, op, si, li in _GATES:
        lines.append('gate %.3f %.3f %d %d %d' % (x, z, op, si, li))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('gates: %d for the port (the AI racers go round them while they are shut)' % len(_GATES))


def splits_file(out, level, log):
    """splits.txt for the port (port/runtime/aigate.c): the level's name and, per racing-line split drawn by hand with
    odds (UX 13), its fork section, the race route's link there ("fork <section> <link>") and the split's link with how
    often (%) the computer racers take it ("split <section> <link> <odds>"). Each time an AI racer plans its way the port
    rolls one of the ways at each fork for it and keeps the others out of its route search. Nothing (and an old one
    removed) without such splits."""
    path = os.path.join(out, 'splits.txt')
    sl = [s for s in (getattr(_NET, 'split_links', None) or []) if s[2] >= 0 and s[3] >= 0]
    if not sl:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor racing-line splits (port/runtime/aigate.c)', 'level %s' % level]
    for sec in sorted({s[1] for s in sl}):
        lines.append('fork %d %d' % (sec, next(s[2] for s in sl if s[1] == sec)))
    for sp, sec, mk, bk, pc in sl:
        lines.append('split %d %d %.1f' % (sec, bk, pc))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('splits: %d for the port (each computer racer rolls its way at a fork when it plans)' % len(sl))


# The racing line's looseness (2026-12-09, user: "Make AI more dynamic on how loosely they follow the path ... have a
# setting on the racing line which is like the "Width" option that visually shows how loosely the bots can drive on that
# racing line point. A Slider for it"): a racing-line point's "loose" (and a split point's) is how far each side of the
# line the computer racers may drive there; between points it goes evenly from one to the next
LOOSE_MAX = 40.0             # (the port's cap too)
LOOSE_REACH = 40.0           # a node this far from every line drawn by hand: not loose
LOOSE_RISE = 15.0


def loose_lines(project):
    """[(points [(x, y, z)], their "loose" values, closed)]: the racing line drawn by hand and its splits."""
    def val(p):
        try:
            v = float(p.get('loose', 0) or 0)
        except (TypeError, ValueError):
            v = 0.0
        return max(0.0, min(LOOSE_MAX, v)) if math.isfinite(v) else 0.0
    out = []
    rl = [p for p in project.get('racing_line') or [] if isinstance(p, dict)]
    if len(rl) >= 3:
        out.append(([(float(p.get('x', 0)), float(p.get('y', 0)), float(p.get('z', 0))) for p in rl], [val(p) for p in rl], True))
    for s in project.get('racing_splits') or []:
        ps = [p for p in (s.get('points') or []) if isinstance(p, dict)] if isinstance(s, dict) else []
        if len(ps) >= 2:
            out.append(([(float(p.get('x', 0)), float(p.get('y', 0)), float(p.get('z', 0))) for p in ps], [val(p) for p in ps], False))
    return out


def loose_upside(P, closed):
    """Each section of a line (points P): -1 where it runs upside down (over a loop's top), else 1. The line's "left" is
    carried along it (turned each step as the way turns, about the axis square to both: a sharp level bend keeps it
    level, a loop keeps it across): where "up" (left x way) points down, the port's across (square to the node's level
    way, which turns round there) is the other way round, so the width is given negative."""
    n = len(P)
    m = n if closed else n - 1
    out, lf, tp = [], None, None
    for i in range(m):
        a, b = P[i], P[(i + 1) % n]
        t = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        tl = math.sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2])
        if tl < 1e-6:
            out.append(out[-1] if out else 1)
            continue
        t = (t[0] / tl, t[1] / tl, t[2] / tl)
        if lf is None:
            hl = math.hypot(t[0], t[2])
            if hl < 0.2:
                out.append(1)
                continue
            lf = (-t[2] / hl, 0.0, t[0] / hl)
        else:
            ax = (tp[1] * t[2] - tp[2] * t[1], tp[2] * t[0] - tp[0] * t[2], tp[0] * t[1] - tp[1] * t[0])
            s, c = math.sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), tp[0] * t[0] + tp[1] * t[1] + tp[2] * t[2]
            if s < 1e-6 and c < 0:                         # (turned right round: about its up)
                ax, s = (lf[1] * tp[2] - lf[2] * tp[1], lf[2] * tp[0] - lf[0] * tp[2], lf[0] * tp[1] - lf[1] * tp[0]), 1.0
                sl = math.sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]) or 1.0
                k, sn, cs = (ax[0] / sl, ax[1] / sl, ax[2] / sl), 0.0, -1.0
            elif s >= 1e-6:
                k, sn, cs = (ax[0] / s, ax[1] / s, ax[2] / s), s, c
            else:
                k = None
            if k:                                          # (Rodrigues: lf turned about k)
                kv = k[0] * lf[0] + k[1] * lf[1] + k[2] * lf[2]
                cr = (k[1] * lf[2] - k[2] * lf[1], k[2] * lf[0] - k[0] * lf[2], k[0] * lf[1] - k[1] * lf[0])
                lf = tuple(lf[j] * cs + cr[j] * sn + k[j] * kv * (1 - cs) for j in range(3))
                d = lf[0] * t[0] + lf[1] * t[1] + lf[2] * t[2]   # (kept square to the way, unit)
                q = (lf[0] - t[0] * d, lf[1] - t[1] * d, lf[2] - t[2] * d)
                ql = math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2])
                if ql > 1e-6:
                    lf = (q[0] / ql, q[1] / ql, q[2] / ql)
        tp = t
        out.append(-1 if lf[2] * t[0] - lf[0] * t[2] < 0 else 1)
    return out


def loose_at(lines, x, y, z):
    """The looseness at (x, y, z): the nearest line's (in plan, within LOOSE_RISE up or down), between its two points
    there, negative where the line runs upside down (loose_upside); 0 further than LOOSE_REACH from them all."""
    best, bd = 0.0, LOOSE_REACH
    for P, V, closed in lines:
        n = len(P)
        up = loose_upside(P, closed)
        for i in range(n if closed else n - 1):
            a, b = P[i], P[(i + 1) % n]
            ax, az, bx, bz = a[0], a[2], b[0], b[2]
            vx, vz = bx - ax, bz - az
            l2 = vx * vx + vz * vz
            t = max(0.0, min(1.0, ((x - ax) * vx + (z - az) * vz) / l2)) if l2 > 1e-9 else 0.0
            if abs(a[1] + (b[1] - a[1]) * t - y) > LOOSE_RISE:
                continue
            d = math.hypot(ax + vx * t - x, az + vz * t - z)
            if d < bd:
                bd, best = d, (V[i] + (V[(i + 1) % n] - V[i]) * t) * up[i]
    return best


def loose_file(out, level, project, path, log):
    """loose.txt for the port (port/runtime/aigate.c): the level's name and each racing-line node with a looseness
    ("node <index> <width each side>"): the port moves those nodes across the line for each computer racer by its own
    drift, so each drives its own way within them. Nothing (and an old one removed) when no point is loose."""
    fn = os.path.join(out, 'loose.txt')
    lines = loose_lines(project)
    if not path or not any(v > 0 for _, V, _ in lines for v in V):
        if os.path.exists(fn):
            os.remove(fn)
        return
    import pathfile
    nodes = pathfile.Path(bytes(path)).nodes
    rows = []                                              # (loops too: user 2026-12-09, "I want the band to show on racing
    for i, n in enumerate(nodes):                          #  lines that go around up or down"; upside down: negative)
        w = loose_at(lines, float(n[0]), float(n[1]), float(n[2]))
        if abs(w) >= 0.1:
            rows.append((i, w))
    if not rows:
        if os.path.exists(fn):
            os.remove(fn)
        return
    open(fn, 'w').write(chr(10).join(['# SnC Track Editor racing-line looseness (port/runtime/botloose.c)', 'level %s' % level] +
                                      ['node %d %.2f' % r for r in rows]) + chr(10))
    log('racing line looseness: %d of %d nodes (%d upside down), up to %.0f each side (each computer racer drifts within it)'
        % (len(rows), len(nodes), sum(1 for _, w in rows if w < 0), max(abs(w) for _, w in rows)))


# Custom surfaces (the Ground tool's Surface brush, "Custom": a top speed 0-200 % and a grip 0-100 % of a normal road's;
# 2026-12-08, user: "add a "Custom" as a surface option where you can change the speed from 0% to 200%? Friction also
# from 0% to 100%"): each one takes a material slot no stock race level's collision uses (matattr GRATING, FLESH, PAPER,
# CARDBOARD, PLASTIC, SLIME, WATERPIPE, STEAMPIPE: all 1.5 / 0.5 / 0); the port (port/runtime/surfaces.c) gives the
# slot its friction and resistance on this level only
CUSTOM_SLOTS = (2, 3, 4, 5, 21, 25, 27, 28)
_CUSTOM = []                 # [(speed %, grip %)] in slot order (ground_edits)
SURFACE_NAMES = {13: 'Stone', 17: 'Dirt', 16: 'Sand', 23: 'Snow', 7: 'Wood', 18: 'Gravel', 35: 'Mud', 24: 'Ice', 8: 'Grass'}
ROAD_FRICTION = 1.5          # a normal road's friction (matattr): grip 100 %
RES_K = 2.1                  # top speed = 1 / (1 + RES_K * resistance) of a road's (measured, snc-game-internals)


def custom_surface(speed, grip):
    """(friction, resistance, speed scale) for a Custom surface: under 100 % the game's own drag (resistance) holds karts
    back; over 100 % no drag and the port raises the kart's top speed by the scale while a wheel is on it."""
    s = max(0.02, speed / 100.0)
    return ROAD_FRICTION * grip / 100.0, (1.0 / s - 1.0) / RES_K if s < 1 else 0.0, max(1.0, s)


def surfaces_file(out, level, log):
    """surfaces.txt for the port (port/runtime/surfaces.c): the level's name and each Custom surface's slot: friction,
    resistance, top speed scale. Nothing (and an old one removed) when the track has none."""
    path = os.path.join(out, 'surfaces.txt')
    if not _CUSTOM:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor custom surfaces (port/runtime/surfaces.c): custom <material> <friction> <resistance> <speed scale>',
             'level %s' % level]
    for k, (sp, gr) in enumerate(_CUSTOM):
        f, r, sc = custom_surface(sp, gr)
        lines.append('custom %d %.4f %.5f %.4f' % (CUSTOM_SLOTS[k], f, r, sc))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('custom surfaces: %d for the port (%s)' % (len(_CUSTOM), ', '.join('%d %% speed %d %% grip' % c for c in _CUSTOM)))


def stock_loop_shape(polys):
    """A stock whole piece that is a loop-the-loop (Swamp's, r01_swamp 10017; user 2026-12-09: "the bots start reversing
    when going the loop path"): from its own collision polygons [(material, [(x, y, z)] game space, wound as the
    collision's: -(b-a)x(c-a) the driven side)] the material with the most faces turned down (a loop's top half) is its
    road; its circle's plane is the one across which the road's faces turn (a level axis `ax`, the one the faces'
    normals keep off), its bottom y0 and top the road's lowest and highest, the circle's middle (sc along fw, yc); the
    road drifts sideways as it goes round (lat = l0 + k * angle, the angle from the bottom towards -fw). None when it
    is no loop (too few faces turned down, or the road off a circle)."""
    by = {}
    for mat, q in polys:
        if len(q) < 3:
            continue
        a, b, c = q[0], q[1], q[2]
        u, v = (b[0] - a[0], b[1] - a[1], b[2] - a[2]), (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        nl = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
        if nl < 1e-6:
            continue
        by.setdefault(mat, []).append(((-n[0] / nl, -n[1] / nl, -n[2] / nl), q))
    best = None
    for mat, L in by.items():
        down = sum(1 for n, q in L if n[1] < -0.5)
        if down >= 8 and (best is None or down > best[0]):
            best = (down, L, mat)
    if best is None:
        return None
    L = best[1]
    ang = min((sum((n[0] * math.cos(a) + n[2] * math.sin(a)) ** 2 for n, q in L), a) for a in (math.radians(k * 0.5) for k in range(360)))[1]
    ax, fw = (math.cos(ang), math.sin(ang)), (-math.sin(ang), math.cos(ang))
    pts = [(p[0] * fw[0] + p[2] * fw[1], p[0] * ax[0] + p[2] * ax[1], p[1]) for n, q in L for p in q]
    y0, y1 = min(p[2] for p in pts), max(p[2] for p in pts)
    R = (y1 - y0) / 2
    if not 6.0 <= R <= 120.0:
        return None
    yc = y0 + R
    circ = [p for p in pts if p[2] > y0 + 0.2 * R]
    sc = (min(p[0] for p in circ) + max(p[0] for p in circ)) / 2
    if sum(1 for p in circ if abs(math.hypot(p[0] - sc, p[2] - yc) - R) < 0.15 * R) < 0.9 * len(circ):
        return None
    th = [(math.degrees(math.atan2(-(p[0] - sc), -(p[2] - yc))) % 360.0, p[1]) for p in circ]
    mt, ml = sum(t for t, l in th) / len(th), sum(l for t, l in th) / len(th)
    var = sum((t - mt) ** 2 for t, l in th)
    if var < 1e-6:
        return None
    k = sum((t - mt) * (l - ml) for t, l in th) / var
    l0 = ml - k * mt
    dev = sorted(l - (l0 + k * t) for t, l in th)
    W = dev[int(len(dev) * 0.97)] - dev[int(len(dev) * 0.03)]
    return {'ax': ax, 'fw': fw, 'sc': sc, 'yc': yc, 'y0': y0, 'R': R, 'l0': l0, 'k': k, 'W': W, 'mat': best[2],
            'lat': (min(p[1] for p in pts), max(p[1] for p in pts))}


def stock_loops_route(roads, log):
    """The stock loops (_STOCK_LOOPS) into _LOOPS (loops.txt), each the way the race route or a split drives round it:
    the turn of their sections high on its circle (an angle growing: from the bottom towards -fw first). A loop no
    route climbs is left out (the AI racers never drive it). Returns the frames added."""
    added = []
    for shp in _STOCK_LOOPS:
        ax, fw, sc, yc, R = shp['ax'], shp['fw'], shp['sc'], shp['yc'], shp['R']
        lo, hi = shp['lat']
        turn = 0.0
        for r in roads:
            P = [tuple(p) for p in getattr(r, 'c', ()) or ()]
            prev = None
            for p in P:
                s, l = p[0] * fw[0] + p[2] * fw[1], p[0] * ax[0] + p[2] * ax[1]
                on = p[1] > shp['y0'] + 0.3 * R and lo - 5 <= l <= hi + 5 and abs(s - sc) <= R + 5
                t = math.degrees(math.atan2(-(s - sc), -(p[1] - yc))) if on else None
                if t is not None and prev is not None:
                    turn += (t - prev + 180.0) % 360.0 - 180.0
                prev = t
        if abs(turn) < 30.0:
            log('loop %s: no racing line goes round it (the AI racers get no help there)' % shp['name'])
            continue
        d = 1.0 if turn > 0 else -1.0
        l_in = shp['l0'] if d > 0 else shp['l0'] + 360.0 * shp['k']
        l_out = shp['l0'] + 360.0 * shp['k'] if d > 0 else shp['l0']
        x, z = sc * fw[0] + l_in * ax[0], sc * fw[1] + l_in * ax[1]
        fx, fz = -d * fw[0], -d * fw[1]
        D = (l_out - l_in) * (ax[0] * fz - ax[1] * fx)      # (the way out to the right of the way in: + right)
        _LOOPS.append((x, shp['y0'], z, fx, fz, R, shp['W'], D))
        added.append(_LOOPS[-1])
        log('loop %s: the AI racers are helped round it (radius %.1f, road %.1f wide, the way out %.1f to the %s)'
            % (shp['name'], R, shp['W'], abs(D), 'right' if D >= 0 else 'left'))
    return added


def mover_launch(o):
    """A mover's "launch": how hard it launches the karts it hits (0 off, 1 default, up to 3)."""
    try:
        return round(min(3.0, max(0.0, float(o.get('launch', 1.0)))), 3)
    except (TypeError, ValueError):
        return 1.0


def movehit_file(out, level, log):
    """movehit.txt for the port (port/runtime/movehit.c): each mover by its position, with how hard it launches the karts
    it hits (0: not). The port moves their collision exactly with them (the game's follows at most 25 a second, so a
    fast one lagged behind and went through the karts, 2026-12-14)."""
    path = os.path.join(out, 'movehit.txt')
    if not _LAUNCH:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor movers (port/runtime/movehit.c): position, launch strength', 'level %s' % level]
    for x, y, z, k in _LAUNCH:
        lines.append('mover %.3f %.3f %.3f %.3f' % (x, y, z, k))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('movers: %d for the port (their collision exactly with them; %d launch the karts they hit)' % (len(_LAUNCH), sum(1 for m in _LAUNCH if m[3] > 0)))


def loops_file(out, level, log):
    """loops.txt for the port (port/runtime/botloop.c): the level's name and each loop's frame (game space), so the
    game's AI racers keep the throttle on and the brake off through them (they brake once the loop's top half points
    them back, 2026-12-03). Nothing (and an old one removed) when the track has no loop."""
    path = os.path.join(out, 'loops.txt')
    if not _LOOPS:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor loops (port/runtime/botloop.c)', 'level %s' % level]
    for x, y, z, fx, fz, R, W, D in _LOOPS:
        lines.append('loop %.3f %.3f %.3f %.5f %.5f %.3f %.3f %.3f' % (x, y, z, fx, fz, R, W, D))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('loops: %d for the port (the AI racers keep the throttle on in them)' % len(_LOOPS))


RESPAWN_KINDS = (('road', 'r'), ('ground', 'g'), ('objects', 'o'))


def respawn_on(project):
    """Which surfaces update a racer's respawn (project "respawn_on": {"road", "ground", "objects"}, each default true)."""
    on = project.get('respawn_on') or {}
    return {c: bool(on.get(k, True)) for k, c in RESPAWN_KINDS}


def respawn_points(project):
    """The project's own respawn points ("respawn_points": [{"x", "y", "z", "yaw"}], yaw in degrees, forward (sin, cos)
    in x, z): [(x, y, z, fx, fz)]."""
    out = []
    for p in project.get('respawn_points') or []:
        try:
            a = math.radians(float(p.get('yaw', 0)))
            out.append((float(p['x']), float(p['y']), float(p['z']), math.sin(a), math.cos(a)))
        except (KeyError, TypeError, ValueError):
            continue
    return out


RESPAWN_REACH = 150.0        # a racing-line node respawns at a point at most this far behind it
RESPAWN_RISE = 15.0          # ... and at most this far above or below it


def respawn_map(nodes, pts):
    """Per racing-line node (pathfile nodes: x, y, z, next, direction x3 (/4096), flags): the index of the point a racer
    who last passed it respawns at - the nearest point at or behind it (along the point's facing) that faces the
    node's way (not a crossing road's), within RESPAWN_REACH and RESPAWN_RISE; -1: none (the node itself, as the game)."""
    out = []
    for n in nodes:
        nx, ny, nz = float(n[0]), float(n[1]), float(n[2])
        dx, dz = n[4] / 4096.0, n[6] / 4096.0
        dl = math.hypot(dx, dz)
        best, bd = -1, RESPAWN_REACH
        for i, (x, y, z, fx, fz) in enumerate(pts):
            if abs(ny - y) > RESPAWN_RISE:
                continue
            ax, az = nx - x, nz - z
            if ax * fx + az * fz < -2.0:                    # (ahead of the node: not passed yet)
                continue
            if dl > 0.1 and (dx * fx + dz * fz) / dl < 0.3:  # (facing across or back: another road)
                continue
            d = math.hypot(ax, az)
            if d < bd:
                best, bd = i, d
        out.append(best)
    return out


RESPAWN_ZONE_GAP = 4.0       # a respawn point this close to a deadly zone (sideways) is left out


def in_loop(p):
    """Is (x, y, z) inside a loop's box (_LOOPS: way in, forward, radius, width, the way out's side): its run under
    the circle, from the way in's left edge to the way out's right one (2026-12-11, user: bots "respawn even after
    successfully getting to the other side of the loop"; the user's track had a respawn point under a loop's ramp
    where a bot respawned twice and stuck both times)."""
    for lx, ly, lz, fx, fz, R, W, D in _LOOPS:
        mir = -1.0 if D < 0 else 1.0
        dx, dz = p[0] - lx, p[2] - lz
        s, lat, h = dx * fx + dz * fz, (dx * fz - dz * fx) * mir, p[1] - ly
        if -R - 2 < s < R + 2 and -W / 2 - 4 < lat < D * mir + W / 2 + 4 and -3 < h < 2 * R + 4:
            return True
    return False


def respawn_file(out, level, project, w, path, log, colcheck=None, zones=()):
    """respawn.txt for the port (port/runtime/respawn.c): the project's own respawn points (in race order) and which
    one each racing-line node respawns at, and the floors of the surfaces that do not update respawn (project
    "respawn_on"; w.src per polygon: r road, g ground, o object, w walls / the catch plane). Nothing (and an old
    one removed) when there are no points and every surface updates it. colcheck: also <colcheck>.src, the
    polygons' kinds for the editor's Respawn tint. zones: the deadly ones (lava, respawn boxes, deep water): a point in
    one is left out (2026-12-09: a bot respawned at a point inside a lava zone came back into it 222 times a race)."""
    import pathfile
    src = getattr(w, 'src', None) or []
    if len(src) != len(w.polys):
        log('respawn: %d polygon kinds for %d polygons: surfaces left as they are' % (len(src), len(w.polys)))
        src = ['w'] * len(w.polys)
    if colcheck:
        open(colcheck + '.src', 'w').write(''.join(src))
    fpath = os.path.join(out, 'respawn.txt')
    on = respawn_on(project)
    pts = respawn_points(project)
    keep = []
    for i, p in enumerate(pts):
        hit = [zn for zn in zones or () if zn.lethal and zn.touches(p[1]) and zn.inside(p[0], p[2], RESPAWN_ZONE_GAP)]
        if hit:
            log('note: respawn point %d at (%.0f, %.0f, %.0f) is in a %s zone: left out (racers respawning there would '
                'fall in again)' % (i + 1, p[0], p[1], p[2], hit[0].kind))
        elif in_loop(p):
            log('note: respawn point %d at (%.0f, %.0f, %.0f) is in a loop: left out (a racer put there sticks under '
                'its ramp; the point before the loop is used)' % (i + 1, p[0], p[1], p[2]))
        else:
            keep.append(p)
    pts = keep
    off = [c for c, v in on.items() if not v]
    if not pts and not off:
        if os.path.exists(fpath):
            os.remove(fpath)
        return
    lines = ['# SnC Track Editor respawn (port/runtime/respawn.c)', 'level %s' % level]
    nmap = 0
    if pts:
        nodes = pathfile.Path(bytes(path)).nodes if path else []
        m = respawn_map(nodes, pts)
        first = {}                                           # (race order: the first node each point serves)
        for k, i in enumerate(m):
            if i >= 0:
                first.setdefault(i, k)
        order = sorted(range(len(pts)), key=lambda i: (first.get(i, 1 << 30), i))
        new = {i: j for j, i in enumerate(order)}
        for i in order:
            x, y, z, fx, fz = pts[i]
            lines.append('point %.3f %.3f %.3f %.5f 0 %.5f' % (x, y, z, fx, fz))
        for k, i in enumerate(m):
            if i >= 0:
                lines.append('map %d %d' % (k, new[i]))
                nmap += 1
        unused = len(pts) - len(first)
        log('respawn: %d point(s), %d of %d racing-line nodes respawn at one%s' % (
            len(pts), nmap, len(nodes), ', %d point(s) no node uses (behind no racing line)' % unused if unused else ''))
    nf = 0
    if off:
        for (mat, ids), c in zip(w.polys, src):
            if c in off and 3 <= len(ids) <= 16:
                lines.append('floor %d %s' % (len(ids), ' '.join('%.3f %.3f %.3f' % tuple(w.verts[i][:3]) for i in ids)))
                nf += 1
        log('respawn: %s do not update respawn (%d floors)' % (', '.join(k for k, c in RESPAWN_KINDS if c in off), nf))
    open(fpath, 'w').write(chr(10).join(lines) + chr(10))


def sizes_file(out, level, log):
    """sizes.txt for the port (port/runtime/packsizes.c): the level's name, "trollwalk" when it has trolls (they walk
    their patrol with their run clip, not the game's "idle"), and each item box / potion / creature of another size:
    its spot at the start (the project's space: the game's, the .ent's X negated back) and its size; the port scales the model it finds there. Nothing (and an
    old one removed) when there is neither."""
    path = os.path.join(out, 'sizes.txt')
    if not _SPOTS and not _TROLLS[0]:
        if os.path.exists(path):
            os.remove(path)
        return
    lines = ['# SnC Track Editor sizes (port/runtime/packsizes.c)', 'level %s' % level]
    if _TROLLS[0]:
        lines.append('trollwalk')
    for x, y, z, sz in _SPOTS:
        lines.append('size %.3f %.3f %.3f %.4f' % (x, y, z, sz))
    open(path, 'w').write(chr(10).join(lines) + chr(10))
    log('sizes: %d object(s) of another size%s for the port' % (len(_SPOTS), ', trolls walk' if _TROLLS[0] else ''))


def item_odds_file(out, project, TT, auto_frames, placed, log):
    """itemodds.txt for the port (port/runtime/itemodds.c): the project's odds tables ("item_odds": {"tables":
    [{"name", "by_place", "odds": 6 columns (1st .. 6th) x 16 or 17 percents (items 1-16, 17 = ONE_THROW)}], "track": the table every
    rolling box uses unless it names its own with "odds"}) and the position of every box they apply to: the
    automatic rows (testtrack.entities_layout's positions) and the placed item boxes / rows. Nothing when the track
    keeps the game's own odds."""
    io = project.get('item_odds') or {}
    tables = io.get('tables') or []
    track = int(io.get('track', -1))
    if not tables and not _SINGLES:
        return
    if not tables:                                                 # (only one-throw boxes)
        lines = ['# SnC Track Editor item odds (port/runtime/itemodds.c)']
        lines += ['single %.3f %.3f %.3f' % b for b in _SINGLES]
        open(os.path.join(out, 'itemodds.txt'), 'w').write(chr(10).join(lines) + chr(10))
        log('item odds: none; %d one-throw box(es)' % len(_SINGLES))
        return
    boxes = []
    if 0 <= track < len(tables):
        for frac in TT.ITEM_ROWS:                                  # (as entities_layout places them)
            c, d, k = TT._new_frame(auto_frames, frac)
            l = auto_frames[k][1]
            for off in (-10.0, 0.0, 10.0):
                x, z = c[0] + l[0] * off, c[2] + l[2] * off
                y = TT.HEIGHT_AT(x, z) if TT.HEIGHT_AT else None
                boxes.append((x, (c[1] if y is None else y) + 3.0, z, track))
    for x, y, z, t in placed:
        t = t if 0 <= t < len(tables) else track
        if 0 <= t < len(tables):
            boxes.append((x, y, z, t))
    if not boxes and not _SINGLES:
        return
    lines = ['# SnC Track Editor item odds (port/runtime/itemodds.c)']
    for k, tb in enumerate(tables):
        lines.append('table %d %d' % (k, 1 if tb.get('by_place', True) else 0))
        cols = tb.get('odds') or []
        for col in range(6):
            row = (cols[col] if col < len(cols) else (cols[0] if cols else [])) + [0.0] * 17
            n = 17 if max(0.0, float(row[16])) > 0 else 16           # (item 17, one-throw Clobberin' Time: only when used)
            tot = sum(max(0.0, float(v)) for v in row[:n]) or 1.0
            lines.append('odds %d %d %s' % (k, col, ' '.join('%.3f' % (100.0 * max(0.0, float(v)) / tot) for v in row[:n])))
    for x, y, z, t in boxes:
        lines.append('box %.3f %.3f %.3f %d' % (x, y, z, t))
    lines += ['single %.3f %.3f %.3f' % b for b in _SINGLES]
    open(os.path.join(out, 'itemodds.txt'), 'w').write(chr(10).join(lines) + chr(10))
    log('item odds: %d table(s), %d box(es)%s' % (len(tables), len(boxes), ', %d one-throw box(es)' % len(_SINGLES) if _SINGLES else ''))


PLAY_MARGIN = 150.0        # off-road: the ground is drivable this far past an open road's verge (project "play_margin")
PLAY_MARGIN_RANGE = (30.0, 600.0)
EDGE_H = 30.0              # the play area's edge: an invisible wall this high over the ground
EDGE_STEP = 10.0           # the edge follows the distance contour on a grid this fine
EDGE_STYLES = ('invisible', 'fence', 'rocks', 'none')   # project "edge_style": what the edge looks like (its collision is
                                                        # the same); "none": no edge (racers past the ground fall)
GROUND_CELLS = (20.0, 10.0, 5.0)   # project "ground_cell": the ground's grid (finer: more polygons, finer paint)
_BACK = set()              # backdrop ground (ground_edits "back" [[i, j]], among the placed cells): seen, not driven on
_FREE = set()              # unstitched (ground_edits "free" [[i, j]], among the cells placed by hand; the Ground tool's
                           # Stitch mode, Unstitch): trackworld.FREE - their corners never held under a road
_JOIN = set()              # joined to the roads (ground_edits "join" [[i, j]], among the cells placed by hand; the Ground
                           # tool's "Join to the road's edge"): trackworld.JOIN with join_snap, once the roads are built


def ground_grid(project):
    """Sets trackworld's ground grid from the project: CELL ("ground_cell", 20 when not set), CELLS (with
    "ground_auto": false the ground is only where it was placed: ground_edits "cells" [[i, j]]; else None, the
    automatic ground all round) and HILLS (the automatic ground's)."""
    global _BACK, _JOIN, _FREE
    import trackworld as Wd
    c = float(project.get('ground_cell', 20.0) or 20.0)
    Wd.CELL = min(GROUND_CELLS, key=lambda g: abs(g - c))
    _BACK = set()
    _JOIN = set()
    _FREE = set()
    Wd.JOIN = None                                         # (join_snap, once the roads are built)
    Wd.FREE = None
    Wd.PAST_END = None
    Wd.COARSE = None
    if project.get('ground_auto', True) is False:
        ge = project.get('ground_edits') or {}
        Wd.CELLS = {(int(e[0]), int(e[1])) for e in ge.get('cells', []) if len(e) >= 2}
        _BACK = {(int(e[0]), int(e[1])) for e in ge.get('back', []) if len(e) >= 2} & Wd.CELLS
        Wd.COARSE = {(int(e[0]), int(e[1])): int(e[2]) for e in ge.get('coarse', [])
                     if len(e) >= 3 and int(e[2]) in (2, 4) and (int(e[0]), int(e[1])) in Wd.CELLS} or None
        _JOIN = {(int(e[0]), int(e[1])) for e in ge.get('join', []) if len(e) >= 2} & Wd.CELLS
        _FREE = {(int(e[0]), int(e[1])) for e in ge.get('free', []) if len(e) >= 2} & Wd.CELLS
        Wd.FREE = set(_FREE) or None
        unshape = {(int(e[0]), int(e[1])) for e in ge.get('unshape', []) if len(e) >= 2}   # (their cells taken away by hand)
        Wd.CELLS |= terrain_cells(project, Wd.CELL) - unshape   # (terrain shapes bring their own ground)
    else:
        Wd.CELLS = None
    Wd.HILLS = Wd.CELLS is None
    Wd.ROAD_LEVEL = Wd.CELLS is not None and project.get('ground_road_level') is True
    Wd.BORDER_SMOOTH = Wd.CELLS is not None and project.get('ground_border') == 'smooth'
    Wd.BORDER_MARK = {(int(e[0]), int(e[1])): bool(e[2]) for e in (project.get('ground_edits') or {}).get('corners', [])
                      if len(e) >= 3} if Wd.CELLS is not None else {}   # (the Cut corners brush: cut / square by hand)
    Wd.TEX_MOVE = {str(k): Wd.mv_of(v) for k, v in (project.get('ground_tex_move') or {}).items() if Wd.mv_of(v)}
    Wd.TEX_UV = {str(k): (min(20.0, max(0.05, float(v[0]))), min(20.0, max(0.05, float(v[1]))))
                 for k, v in (project.get('ground_tex_size') or {}).items() if isinstance(v, (list, tuple)) and len(v) >= 2}
    Wd.SIDED = Wd.CELLS is not None and project.get('ground_sided', project.get('ground_road_level') is True) is True
    Wd.SIDE = None                                         # (ground_sides, once the roads are built)
    return Wd.CELLS


def join_free(net):
    """trackworld.JOIN's free(x, z): a joined cell's corner on no road's surface at all (no road, verge or room quad; a
    race route that is no road does not count) - ground, not under the road (== the editor's ground.h ground_off_roads;
    2026-12-05: in a tight bend the sections' circles reach past the drawn verge's edge and held such corners under).
    A raised part overhead does not count either (2026-12-08: a road's raised part over its own open end held the
    corners past the end under it; join_snap skips raised parts too)."""
    def f(x, z):
        for r, i, _, _ in net.surface(x, z, 0.05):
            if not hasattr(r, 'seg_end'):
                return False
            if getattr(r, 'ghost', False):
                continue
            if r.raised[i] or r.raised[r.seg_end(i)]:
                continue
            return False
        return True
    return f


def past_end(net):
    """trackworld.PAST_END (== the editor's ground.h Ground.build, "past an open road's end"; 2026-12-08): f(x, z) ->
    True for a corner of placed ground behind an open road's end (not a jump's, not raised), within the verge's reach
    and on no road's surface (join_free): ground, not held under the end's sections; None: no open end."""
    ends = []
    for a in net.roads:
        if getattr(a, 'ghost', False) or a.closed or a.n < 2:
            continue
        for e in (0, a.n - 1):
            es, inn = (0, 1) if e == 0 else (a.segs - 1, a.n - 2)
            if a.gap[es] or a.raised[e]:
                continue
            fx, fz = a.c[inn][0] - a.c[e][0], a.c[inn][2] - a.c[e][2]
            fl = math.hypot(fx, fz)
            if fl < 1e-4:
                continue
            ends.append((a.c[e][0], a.c[e][2], fx / fl, fz / fl, max(a.vg[e][0], a.vg[e][1]) + 1.0))
    if not ends:
        return None
    off = join_free(net)

    def f(x, z):
        for cx, cz, fx, fz, R in ends:
            dx, dz = x - cx, z - cz
            if dx * fx + dz * fz > -0.01 or math.hypot(dx, dz) > R:
                continue
            if off(x, z):
                return True
        return False
    return f


def join_snap(net, TT):
    """trackworld.JOIN's f(x, z) for a corner of a joined cell (== the editor's ground.h ground_join_at): on a road (a
    road or verge quad, Network.surface) it is moved onto that road's verge edge - the nearest point of it on the
    corner's side (the segments 3 either way, not in a jump), at the edge's height (the verge's rise and bank):
    (x, y, z); 0: on no road (or only on a raised part: the ground runs on under it); 2: on a road but left where it
    is (a room's floor, where two roads meet, or more than 1.5 cells from the edge)."""
    import trackworld as Wd
    lim = 1.5 * Wd.CELL
    tuck, under = min(1.2, max(0.3, 0.06 * Wd.CELL)), 0.03   # (tucked in under the verge: ground.h join_tuck, JOIN_UNDER)

    def f(x, z):
        road = seg = None
        for r, i, _, _ in net.surface(x, z, 0.05):
            if not hasattr(r, 'seg_end'):
                return 2                                  # (a room's floor)
            if getattr(r, 'ghost', False):
                continue
            j = r.seg_end(i)
            if r.raised[i] or r.raised[j]:
                continue
            if road is not None and road is not r:
                return 2                                  # (where two roads meet)
            if road is None:
                road, seg = r, i
        if road is None:
            return 0
        a = road
        s = 0 if (x - a.c[seg][0]) * a.L[seg][0] + (z - a.c[seg][2]) * a.L[seg][2] >= 0 else 1
        best, bp = 1e30, None

        def tucked(k):                                    # (the verge's surface `tuck` in from its edge)
            rd, vg = a.rd[k][s], a.vg[k][s]
            o, w = max(rd, vg - tuck), vg - rd
            return a.at(k, s, o, a.rise[k][s] * TT.VERGE_RISE * ((o - rd) / w if w > 1e-4 else 1.0) - under)
        for d in range(-3, 4):
            k = seg + d
            if a.closed:
                k %= a.segs
            elif k < 0 or k >= a.segs:
                continue
            if a.gap[k]:
                continue
            j = a.seg_end(k)
            P = a.at(k, s, a.vg[k][s], a.rise[k][s] * TT.VERGE_RISE)
            Q = a.at(j, s, a.vg[j][s], a.rise[j][s] * TT.VERGE_RISE)
            ex, ez = Q[0] - P[0], Q[2] - P[2]
            l2 = ex * ex + ez * ez
            t = max(0.0, min(1.0, ((x - P[0]) * ex + (z - P[2]) * ez) / l2)) if l2 > 1e-12 else 0.0
            px, pz = P[0] + ex * t, P[2] + ez * t
            dd = math.hypot(px - x, pz - z)
            if dd < best:
                P2, Q2 = tucked(k), tucked(j)
                best, bp = dd, tuple(P2[c] + (Q2[c] - P2[c]) * t for c in range(3))
        if not a.closed and a.n >= 2:                     # (an open road's two ends: the cross line there, verge edge to
            for e in (0, a.n - 1):                        #  verge edge, tucked in along the road; == ground.h ground_join_at)
                es, inn = (0, 1) if e == 0 else (a.segs - 1, a.n - 2)
                if abs(es - seg) > 3 or a.gap[es]:
                    continue
                fx, fz = a.c[inn][0] - a.c[e][0], a.c[inn][2] - a.c[e][2]
                fl = math.hypot(fx, fz)
                if fl < 1e-4:
                    continue
                fx, fz = fx / fl, fz / fl
                u = min(a.vg[e][0], max(-a.vg[e][1], (x - a.c[e][0]) * a.L[e][0] + (z - a.c[e][2]) * a.L[e][2]))
                s2 = 0 if u >= 0 else 1
                o = abs(u)
                q = a.at(e, s2, o)
                dd = math.hypot(q[0] - x, q[2] - z)
                if dd < best:
                    rd, vg = a.rd[e][s2], a.vg[e][s2]
                    w = vg - rd
                    dy = a.rise[e][s2] * TT.VERGE_RISE * (min(1.0, (o - rd) / w) if w > 1e-4 else 1.0) if o > rd else 0.0
                    p = a.at(e, s2, o, dy - under)
                    best, bp = dd, (p[0] + fx * tuck, p[1], p[2] + fz * tuck)
        return bp if best <= lim else 2
    return f


def ground_sides(net):
    """trackworld.SIDE with "ground_road_level" (else None): per road cross-section (by its centre) its left
    direction, its verge on each side minus the race route's (narrowed in tight bends and beside another part) and
    whether it is raised over another road. == the editor's Ground.build (Sec sided / p0 / p1 / raised)."""
    import trackworld as Wd
    if not Wd.SIDED:                                       # (the road rules: as the project was made, not the switch)
        return None
    out = {}
    for a in net.all_roads:
        if getattr(a, 'ghost', False):
            continue
        for i, p in enumerate(a.c):
            out[(p[0], p[1], p[2])] = (a.L[i][0], a.L[i][2], a.vg[i][0] - net.race.verge, a.vg[i][1] - net.race.verge,
                                       bool(a.raised[i]))
    return out
EDGE_ROCK_TEX = 'r07_mountainpass:mps_wall'     # rocks of themes without a "rock" texture
FENCE_H = 5.0              # a fence on the edge: this high (the roads' walls' height)


def edge_look(project):
    """The play area's edge: (style, texture "<level>:<name>" or None, uv scale (su, sv)). A fence takes the roads'
    look's wall, rocks the look's "rock" (EDGE_ROCK_TEX)."""
    style = project.get('edge_style', 'none')             # (no automatic wall: only one asked for, 2026-12-04)
    if style == 'none':
        return 'none', None, (1.0, 1.0)
    if style not in EDGE_STYLES or style == 'invisible':
        return 'invisible', None, (1.0, 1.0)
    return (style,) + edge_tex(project, style)


def edge_tex(project, style):
    """A seen edge's texture and uv scale: a fence the roads' look's wall, rocks the look's "rock" (EDGE_ROCK_TEX)."""
    th = themes()
    L = (th.get(project.get('look') or 'suburbs') or th['suburbs'])['look']
    if style == 'fence':
        uv = L.get('uv', {}).get('wall') or (LOOK_UV['wall'] if not L['wall'].startswith('tt_') else (1.0, 1.0))
        return L['wall'], (float(uv[0]), float(uv[1]))
    return L.get('rock', EDGE_ROCK_TEX), (1.0, 1.0)


EDGE_KINDS = ('invisible', 'fence', 'rocks')   # ground_edits "edges" [[i, j, side, style 0-2, height, wall, depth]]


def edge_marks(project):
    """Walls put on the placed ground's edge by hand (the editor's Ground tool, Edges): (i, j, side) -> (style name,
    height as seen, wall: how high its collision stops racers, depth: how far below the edge it reaches)."""
    out = {}
    for e in (project.get('ground_edits') or {}).get('edges', []):
        if len(e) >= 7:
            out[int(e[0]), int(e[1]), int(e[2]) % 4] = (EDGE_KINDS[min(2, max(0, int(e[3])))], float(e[4]), float(e[5]),
                                                        max(0.0, float(e[6])))
    return out


def edge_geometry(style, segs, out_of, ground, h=None, depth=None):
    """The visible edge (models, no collision: the invisible wall stays) as quads [(4 points, 4 uvs)], both faces drawn.
    segs [((ax, az), (bx, bz))]: the edge's pieces; out_of(x, z) -> outward unit (x, z); ground(x, z) -> height.
    fence: FENCE_H high on the edge. rocks: a ridge just outside it, its top 6-14 high (a hash of the point: pieces
    that meet share their points), its foot 7-9 out at the edge's own height (past the placed ground the land can lie
    far below: user 2026-12-10, "many of the walls stretch downwards into the void"). h / depth (walls put by hand): the
    fence's height / the rocks' size (10 = as above), how far below the edge they reach. u runs a whole number of
    repeats along each piece (they tile)."""
    import trackworld as Wd
    quads = []
    for (ax, az), (bx, bz) in segs:
        ln = math.hypot(bx - ax, bz - az)
        if ln < 0.05:
            continue
        ya, yb = ground(ax, az), ground(bx, bz)
        if style == 'fence':
            k = max(1, round(ln / 10.0))
            fh, dp = (FENCE_H if h is None else h), (0.5 if depth is None else depth)
            quads.append((((ax, ya - dp, az), (bx, yb - dp, bz), (bx, yb + fh, bz), (ax, ya + fh, az)),
                          ((0, 1), (k, 1), (k, 0), (0, 0))))
            continue
        k = max(1, round(ln / 16.0))
        P = []
        for x, z, y in ((ax, az, ya), (bx, bz, yb)):
            h1, h2, h3 = (Wd._hash(round(x * 4), round(z * 4), s) for s in (11, 12, 13))
            nx, nz = out_of(x, z)
            tx, tz = x + nx * (2.0 + 1.5 * h2), z + nz * (2.0 + 1.5 * h2)
            fx, fz = x + nx * (7.0 + 2.0 * h3), z + nz * (7.0 + 2.0 * h3)
            rh, dp = (10.0 if h is None else h), (1.5 if depth is None else depth)
            P.append(((x, y - dp, z), (tx, y + rh * (0.6 + 0.8 * h1), tz), (fx, y - dp, fz)))
        (ia, ta, oa), (ib, tb, ob) = P
        quads.append(((ia, ib, tb, ta), ((0, (tb[1] - ib[1]) / 12.0), (k, (tb[1] - ib[1]) / 12.0), (k, 0), (0, 0))))
        quads.append(((ta, tb, ob, oa), ((0, 0), (k, 0), (k, (tb[1] - ob[1]) / 12.0), (0, (ta[1] - oa[1]) / 12.0))))
    return quads


def fence_models(net, TT, log):
    """Roads' walls shown as fences, rails or barriers (trackroads.Network.fences: a road's / point's "wall_style"):
    their models appended to testtrack.MODELS, their textures (made by trackroads.fence_textures) to EXTRA_TEXTURES.
    The collision is the plain wall, as before."""
    import trackroads as TR
    parts = net.fences()
    if not parts:
        return
    texs = {key: (name, w, h, px) for key, name, w, h, px in TR.fence_textures()}
    models, n = [], 0
    for key in sorted(parts):
        name = texs[key][0]
        ms = edge_model(parts[key], name, (0.25, 0.25))
        models += ms
        n += len(parts[key])
        if not any(t[0] == name for t in TT.EXTRA_TEXTURES):
            TT.EXTRA_TEXTURES = tuple(TT.EXTRA_TEXTURES) + (texs[key],)
    TT.MODELS = tuple(TT.MODELS) + tuple(models)
    styles = sorted({st for a in net.roads for st in a.wstyle if st != 'wall'})
    log('fences and rails (%s): %d quads in %d atomic(s)' % (', '.join(styles), n, len(models)))


def col_src_pad(TT):
    """TT.EXTRA.col_src as long as its collision lists (quads added before without one: objects)."""
    cs = getattr(TT.EXTRA, 'col_src', None)
    if cs is None:
        cs = TT.EXTRA.col_src = ([], [], [])
    for j in range(3):
        cs[j].extend(['o'] * (len(TT.EXTRA.collision[j]) - len(cs[j])))


def place_pieces(objects, net, TT, log):
    """The piece kit (objects of type "piece": trackroads.PIECE_KINDS): their models (our textures, lit like the roads)
    appended to testtrack.MODELS / EXTRA_TEXTURES, their collision to testtrack.EXTRA (top: the look's road; sides and
    the drop: walls). Each vertex sits on the surface there (road / verge / room), else on the terrain.
    A piece with a "style" (piecekit.STYLES: a theme's key, piecesets.py) is that track's modelled piece instead (stock textures by name,
    copied from the player's game by the tex_add recipe; its own floors and walls), without the parts in its "hide"
    (piecesets.PARTS). A shack or house is always themed (no style: Suburbs). Returns those textures' names."""
    import trackroads as TR
    import trackworld as Wd
    import piecekit as PK
    pobjs = [o for o in objects if o.get('type') == 'piece']
    if not pobjs:
        return set()
    fr_all, pad, _ = net.frames_all()
    tr = Wd.Track(fr_all)
    tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None

    def ground(x, z):
        hits = [h for b, j, kind, h in net.surface(x, z, 0.0)]
        return max(hits) if hits else Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0]
    texs = {key: (name, w, h, px) for key, name, w, h, px in TR.piece_textures()}
    parts = {'top': [], 'side': []}
    own = {}                                                 # a plain piece's game texture ("retex" top / side): name -> quads

    def put(o, key, qs, face=None):
        if not obj_visible(o):                           # (invisible: its collision only)
            return
        lv_nm = obj_retex(o).get(key)
        rs, mvv = o.get('retex_size'), o.get('retex_move')
        if face is not None:                             # (a face with a look of its own: "face_tex" / "face_tile" /
            fd = lambda k: (o.get(k) if isinstance(o.get(k), dict) else {}).get(str(face))   # "face_move"; 0 top,
            ft, fs, fm = fd('face_tex'), fd('face_tile'), fd('face_move')                       # 1 left, 2 right, 3 end)
            if isinstance(ft, str) and ':' in ft and ft.split(':', 1)[1]:
                lv_nm = tuple(ft.split(':', 1))
            if isinstance(fs, (list, tuple)) and len(fs) >= 2:
                rs = fs
            if isinstance(fm, (list, tuple)) and len(fm) >= 3:
                mvv = fm
        if lv_nm:
            if isinstance(rs, (list, tuple)) and len(rs) >= 2:
                sw, sl = (min(20.0, max(0.05, float(rs[i]))) for i in (0, 1))
                qs = [(q, tuple((t[0] / sw, t[1] / sl) for t in uv)) for q, uv in qs]
            import trackworld as Wm
            mv = Wm.mv_of(mvv)                           # (moved / turned: uv_move)
            if mv:
                qs = [(q, tuple(Wm.uv_move(t, mv) for t in uv)) for q, uv in qs]
            _TEX_FROM.setdefault(lv_nm[1], lv_nm[0])
            stock.add(lv_nm[1])
            own.setdefault(lv_nm[1], []).extend(qs)
        else:
            parts[key] += qs
    floors, walls, kinds = [], [], {}
    themed, stock = [], set()
    for o in pobjs:
        k, W, L, H = TR.piece_size(o)
        st = str(o.get('style') or 'plain')
        if st == 'plain' and k in TR.BUILDING_KINDS:          # (buildings are always modelled)
            st = 'suburbs'
        if st != 'plain':
            make = PK.STYLES.get(st, {}).get(k)
            if make is None:
                log('piece: no %s %s yet, a plain one' % (st, TR.PIECE_KINDS[k][1].lower()))
            else:
                gr = TR.piece_ground(o, ground)               # (no lower road under its end reached: PIECE_REACH)
                if o.get('rigid') or k in TR.BUILDING_KINDS:  # (its own shape at its height; buildings always)
                    y0 = float(o['y']) if 'y' in o else ground(float(o.get('x', 0.0)), float(o.get('z', 0.0)))
                    gr = lambda x2, z2, y0=y0: y0
                hide = [str(p) for p in (o.get('hide') or ()) if isinstance(p, str)]
                if (obj_roll(o) or obj_pitch(o)) and k != 'loop':   # (tipped / turned over: rigid at its height, turned
                    w = _tipped_piece(make(W, L, H, hide=hide), o, W, L, H, ground)   #  about its box's middle; the editor's piece_faces)
                else:
                    w = PK.placed(make(W, L, H, hide=hide), float(o.get('x', 0.0)), float(o.get('z', 0.0)), float(o.get('yaw', 0.0)),
                                  L, gr, TR.PIECE_LIFT)
                w = _retex_model(w, obj_retex(o))
                if obj_visible(o):
                    themed.append(w)
                    stock |= {t.split(':', 1)[1] for t in w.parts}
                    for t in w.parts:                        # (each from its own track's dictionary)
                        _TEX_FROM.setdefault(t.split(':', 1)[1], t.split(':', 1)[0])
                floors += [(tuple(f), tuple((q[0], q[2]) for q in f)) for f in w.floors]
                walls += [TR._facing(tuple(f), tuple((q[0] + q[2], q[1]) for q in f), n) for f, n in w.walls]
                kk = '%s %s' % (PK.STYLE_NAMES.get(st, st).lower(), k)
                kinds[kk] = kinds.get(kk, 0) + 1
                continue
        if k == 'loop':                                      # (its road faces the loop's middle: kept as wound)
            rd, rl = TR.loop_quads(o, ground)
            _LOOPS.append(TR.loop_frame(o, ground))
            put(o, 'top', rd)
            put(o, 'side', rl)
            TT.ORIENTED = tuple(TT.ORIENTED) + tuple((0, q) for q, _ in rd)
            walls += rl
            kinds[k] = kinds.get(k, 0) + 1
            continue
        tops, sides, drop = TR.piece_quads(o, ground)
        put(o, 'top', tops, 0)
        put(o, 'side', [q for q, up in sides[0::2]], 1)     # (piece_quads: each step's left side, then its right)
        put(o, 'side', [q for q, up in sides[1::2]], 2)
        put(o, 'side', drop, 3)
        fl, wl = TR.piece_collision(o, ground)
        floors += fl
        walls += wl
        kinds[k] = kinds.get(k, 0) + 1
    models = []
    for key in ('top', 'side'):
        if not parts[key]:
            continue
        name = texs[key][0]
        models += edge_model(parts[key], name, (0.25, 0.25))
        if not any(t[0] == name for t in TT.EXTRA_TEXTURES):
            TT.EXTRA_TEXTURES = tuple(TT.EXTRA_TEXTURES) + (texs[key],)
    for name in sorted(own):                                 # (game textures: copied in by tex_add)
        models += edge_model(own[name], name, (1.0 / PIECE_RETEX_TILE, 1.0 / PIECE_RETEX_TILE))
    if themed:                                               # (level_model doubles the triangles: both faces)
        models += PK.game_models(themed, MODEL_TRIS_PER_ATOMIC // 2 - 2)
    TT.MODELS = tuple(TT.MODELS) + tuple(models)
    if TT.EXTRA is None:
        TT.EXTRA = net.extra()
    col_src_pad(TT)
    TT.EXTRA.collision[0].extend(floors)                     # (road: no owner, the look's road material)
    TT.EXTRA.collision[2].extend(walls)
    TT.EXTRA.col_src[0].extend(['r'] * len(floors))          # (respawn: the pieces are road)
    log('pieces (%s): %d quads%s in %d atomic(s), collision %d floors and %d walls' % (
        ', '.join('%d %s' % (n, TR.PIECE_KINDS[k][1].lower() if k in TR.PIECE_KINDS else k) for k, n in sorted(kinds.items())),
        len(parts['top']) + len(parts['side']) + sum(len(q) for q in own.values()), (' and %d modelled triangles (%s)' % (sum(w.ntris() for w in themed), ', '.join(sorted(stock))))
        if themed else '', len(models), len(floors), len(walls)))
    return stock


def _retex_model(w, rt):
    """A placed themed piece (piecekit.Model) with its parts' textures swapped: rt {old name: (level, name)} (obj_retex);
    parts that end up with the same texture joined."""
    if not rt:
        return w
    low = {k.lower(): v for k, v in rt.items()}
    parts = {}
    for tex, p in w.parts.items():
        lv_nm = low.get(tex.split(':', 1)[1].lower())
        key = '%s:%s' % lv_nm if lv_nm else tex
        if key in parts:
            q, o = parts[key], len(parts[key]['pos'])
            for f in ('pos', 'uv', 'nrm', 'ao'):
                q[f] += p[f]
            q['tris'] += [(a + o, b + o, c + o) for a, b, c in p['tris']]
        else:
            parts[key] = {f: list(v) for f, v in p.items()}
    w.parts = parts
    return w


def place_shapes(objects, TT, log):
    """The project's basic shapes (trackshape.py; {"type": "shape"}): their faces in the level model (a game texture each,
    copied from the player's game as the themed pieces' are, lit by the road baker's sun, times "color"), their collision
    as wound (testtrack.STOCK_POLYS): floors (facing up more than 60 degrees) the shape's "surface" (SURFACES; default the
    game's road), the rest the game's wall. Returns the textures' names."""
    import piecekit as PK
    import trackshape as SH
    sobjs = [o for o in objects if o.get('type') == 'shape']
    if not sobjs:
        return set()
    worlds, polys, names, nfl, nwl = [], [], set(), 0, 0
    for o in sobjs:
        m, cols, st = SH.model(o)
        tint = st['color']
        if tint != (255, 255, 255):
            m.tint = tint
        if obj_visible(o):
            worlds.append(m)
        for tx in ({st['texture']} | set(st['faces'].values())) if obj_visible(o) else ():   # (its faces' own textures too: "face_tex")
            lv, nm = tx.split(':', 1)
            _TEX_FROM.setdefault(nm, lv)
            names.add(nm)
        if not st['solid']:
            continue
        fm = SURFACES.get(st['surface'], TT.MAT_ROAD)
        for q, n in cols:
            if n[1] > 0.5:
                polys.append((fm, q))
                nfl += 1
            else:
                polys.append((TT.MAT_WALL, q))
                nwl += 1
    models = PK.game_models(worlds, MODEL_TRIS_PER_ATOMIC // 2 - 2)
    TT.MODELS = tuple(TT.MODELS) + tuple(models)
    TT.STOCK_POLYS = tuple(TT.STOCK_POLYS) + tuple(polys)
    log('shapes: %d (%s), %d triangles in %d atomic(s), collision %d floors and %d walls' % (
        len(sobjs), ', '.join(sorted({SH.settings(o)['kind'] for o in sobjs})), sum(w.ntris() for w in worlds), len(models), nfl, nwl))
    return names


def pit_models(net, TT, log):
    """Pits' looks of their own (pitshape, UX 13): walls with a texture of their own (or, with fog, the stone of the
    basic shapes), its bottom (seen only), the dark fog (FOG_LAYERS black see-through layers down the shaft, the walls
    darker with depth); spin patches with a texture of their own. Appended to testtrack.MODELS; returns the textures'
    names."""
    import pitshape as PS
    import trackbake as TB
    import trackshape as SH
    import trackworld as Wd
    names = set()
    models = []

    def tex_name(key, dflt):
        k = key if ':' in key else dflt
        lv, nm = k.split(':', 1)
        _TEX_FROM.setdefault(nm, lv)
        names.add(nm)
        return nm

    def lit(n):
        ln = math.sqrt(sum(c * c for c in n)) or 1.0
        ndl = abs(sum(n[k] / ln * TB.SUN[k] for k in range(3)))
        return [min(255.0, TB.AMBIENT[k] + TB.SUN_COLOUR[k] * ndl) for k in range(3)]

    def emit(pos, col, uv, tris, tex, extra=None):
        step = MODEL_TRIS_PER_ATOMIC // 2 - 2
        for k in range(0, len(tris), step):
            part = tris[k:k + step]
            used = sorted({i for t in part for i in t})
            remap = {i: j for j, i in enumerate(used)}
            m = ([pos[i] for i in used], [col[i] for i in used], [uv[i] for i in used], [[tuple(remap[i] for i in t) for t in part]], [tex])
            models.append(m + ((extra,) if extra else ()))
    npit = 0
    for hz in net.hazards:
        if hz.kind == 'spin' and hz.spin_tex and not hz.off:
            nm = tex_name(hz.spin_tex, SH.DEFAULT_TEX)
            r, y = hz.r, hz.y + 0.06
            q = ((hz.x - r, y, hz.z - r), (hz.x + r, y, hz.z - r), (hz.x + r, y, hz.z + r), (hz.x - r, y, hz.z + r))
            c = tuple(int(v) for v in lit((0, 1, 0))) + (255,)
            sw, sl = hz.spin_size
            emit(list(q), [c] * 4, [Wd.uv_move((p[0] / (8.0 * sw), p[2] / (8.0 * sl)), hz.spin_move) for p in q], [(0, 1, 2), (0, 2, 3)], nm)
            continue
        if hz.kind != 'pit' or not hz.pit:
            continue
        P = hz.pit
        dep = max(P['depth'], P['bottom_depth'] if P['bottom'] else 0.0)
        fog_at = (lambda d: 1.0 - P['fog_dark'] * max(0.0, min(1.0, (d - P['fog_from']) / max(0.5, dep - P['fog_from'])))) if P['fog'] else (lambda d: 1.0)
        n = len(hz.pts)
        if P['wall_tex'] or P['fog']:
            nm = tex_name(P['wall_tex'], SH.DEFAULT_TEX)
            sw, sl = P['wall_size']
            pos, col, uv, tris = [], [], [], []
            bands = max(1, int(math.ceil(dep / 4.0))) if P['fog'] else 1
            run = 0.0
            for k in range(n):
                (x0, z0), (x1, z1) = hz.pts[k], hz.pts[(k + 1) % n]
                L = math.hypot(x1 - x0, z1 - z0)
                base = lit((-(z1 - z0), 0.0, x1 - x0))
                for b in range(bands):
                    d0, d1 = dep * b / bands, dep * (b + 1) / bands
                    o = len(pos)
                    for (x, z, d, along) in ((x0, z0, d0, run), (x1, z1, d0, run + L), (x1, z1, d1, run + L), (x0, z0, d1, run)):
                        pos.append((x, hz.y + 0.02 - d, z))
                        f = fog_at(d)
                        col.append(tuple(int(c * f) for c in base) + (255,))
                        uv.append(Wd.uv_move((along / (10.0 * sw), d / (10.0 * sl)), P.get('wall_move')))
                    tris += [(o, o + 1, o + 2), (o, o + 2, o + 3)]
                run += L
            emit(pos, col, uv, tris, nm)
        if P['bottom']:
            nm = tex_name(P['bottom_tex'], PS.BOTTOM_TEX)
            bw, bl = P['bottom_size']
            y = hz.y - P['bottom_depth']
            f = fog_at(P['bottom_depth'])
            c = tuple(int(v * f) for v in lit((0, 1, 0))) + (255,)
            pos, col, uv, tris = [], [], [], []
            for t in PS.triangles(hz.pts):
                o = len(pos)
                for x, z in t:
                    pos.append((x, y, z))
                    col.append(c)
                    uv.append(Wd.uv_move((x / (10.0 * bw), z / (10.0 * bl)), P.get('bottom_move')))
                tris.append((o, o + 1, o + 2))
            emit(pos, col, uv, tris, nm)
        if P['fog'] and P['fog_dark'] > 0.01:
            nm = tex_name(PS.FOG_TEX, PS.FOG_TEX)
            a = 1.0 - (1.0 - min(0.99, P['fog_dark'])) ** (1.0 / PS.FOG_LAYERS)
            top = min(P['fog_from'], dep - 0.5)
            pos, col, uv, tris = [], [], [], []
            for L in range(PS.FOG_LAYERS):
                d = top + (dep - 0.3 - top) * (L + 1) / PS.FOG_LAYERS
                for t in PS.triangles(hz.pts):
                    o = len(pos)
                    for x, z in t:
                        pos.append((x, hz.y - d, z))
                        col.append((0, 0, 0, int(255 * a)))
                        uv.append((x / 10.0, z / 10.0))
                    tris.append((o, o + 1, o + 2))
            emit(pos, col, uv, tris, nm, {'flags': 7, 'scroll': []})
        npit += 1
        log('pit %d: %s %.0f x %.0f, turned %.0f, %.0f deep%s%s%s%s' % (
            hz.k + 1, P['shape'], 2 * P['w'], 2 * P['d'], P['yaw'], P['depth'],
            ', walls %s' % P['wall_tex'] if P['wall_tex'] else '', ', a bottom %.0f under the road' % P['bottom_depth'] if P['bottom'] else '',
            ', dark fog %.0f %% from %.0f under' % (100 * P['fog_dark'], P['fog_from']) if P['fog'] else '',
            ', outline %d corners' % len(hz.pts) if P['shape'] == 'custom' else ''))
    if models:
        TT.MODELS = tuple(TT.MODELS) + tuple(models)
    return names


def edge_model(quads, tex, uvs):
    """testtrack.MODELS entries for the edge's quads: lit by the road baker's sun (either face), one texture."""
    import trackbake as TB
    out, pos, col, uv, tris = [], [], [], [], []
    for q, t in quads:
        u = [q[1][k] - q[0][k] for k in range(3)]
        v = [q[3][k] - q[0][k] for k in range(3)]
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        ln = math.sqrt(sum(c * c for c in n)) or 1.0
        ndl = abs(sum(n[k] / ln * TB.SUN[k] for k in range(3)))
        c = tuple(int(min(255, TB.AMBIENT[k] + TB.SUN_COLOUR[k] * ndl)) for k in range(3)) + (255,)
        o = len(pos)
        for p, tt in zip(q, t):
            pos.append(p)
            col.append(c)
            uv.append((tt[0] * uvs[0], tt[1] * uvs[1]))
        tris += [(o, o + 1, o + 2), (o, o + 2, o + 3)]
        if len(tris) >= MODEL_TRIS_PER_ATOMIC // 2 - 2:      # (level_model doubles them: both faces)
            out.append((pos, col, uv, [tris], [tex]))
            pos, col, uv, tris = [], [], [], []
    if tris:
        out.append((pos, col, uv, [tris], [tex]))
    return out


PATH_STEP = 2.0              # project "ground_paths": the centre line sampled about this often (path_line)
PATH_WIDTH = (1.0, 80.0)     # a path's width
PATH_TILE = (0.5, 200.0)     # its texture's size (along and across, in units)


def path_list(project):
    """The Ground tool's painted paths (project "ground_paths" [{"pts": [[x, z], ...], "width", "soft" 0 .. 1 (the share of
    the half width that fades out at each side, and as far at its ends), "tile" (the texture's size), "tex"
    "<level>:<name>", "surface" (racers drive on it as on its texture: the cells whose middle it covers)}]), checked;
    points closer than 0.01 to the one before dropped. == the editor's track.h GroundPath / path_ok."""
    out = []
    for p in project.get('ground_paths') or []:
        if not isinstance(p, dict) or not p.get('tex'):
            continue
        pts = []
        for a in p.get('pts') or []:
            if isinstance(a, (list, tuple)) and len(a) >= 2:
                q = (float(a[0]), float(a[1]))
                if not pts or math.hypot(q[0] - pts[-1][0], q[1] - pts[-1][1]) >= 0.01:
                    pts.append(q)
        if len(pts) < 2:
            continue
        out.append(dict(pts=pts, width=min(PATH_WIDTH[1], max(PATH_WIDTH[0], float(p.get('width', 6.0)))),
                        soft=min(1.0, max(0.0, float(p.get('soft', 0.35)))),
                        tile=min(PATH_TILE[1], max(PATH_TILE[0], float(p.get('tile', 6.0)))),
                        tile_w=min(PATH_TILE[1], max(PATH_TILE[0], float(p.get('tile_w', p.get('tile', 6.0))
                                                                          if p.get('tile_link') is False else p.get('tile', 6.0)))),
                        tex=str(p['tex']), surface=bool(p.get('surface', True)),
                        mv=__import__('trackworld').mv_of(p.get('tex_move'))))
    return out


def path_line(pts):
    """A path's centre line: a smooth curve through its points (Catmull-Rom, the ends doubled), each span cut into
    pieces about PATH_STEP long. == the editor's ground.h path_line (doubles)."""
    n = len(pts)
    out = [pts[0]]
    for i in range(n - 1):
        p0, p1, p2, p3 = pts[max(0, i - 1)], pts[i], pts[i + 1], pts[min(n - 1, i + 2)]
        m = max(1, int(math.ceil(math.hypot(p2[0] - p1[0], p2[1] - p1[1]) / PATH_STEP - 1e-9)))
        for k in range(1, m + 1):
            t = k / m
            t2, t3 = t * t, t * t * t
            out.append(tuple(0.5 * (2 * p1[c] + (p2[c] - p0[c]) * t + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * t2 +
                                    (3 * p1[c] - p0[c] - 3 * p2[c] + p3[c]) * t3) for c in (0, 1)))
    return out


def path_ribbon(P):
    """A path as a ribbon of triangles in x / z: [((x, z, u, v, alpha) * 3)], and its centre line. Across it, columns
    at -1, -(1 - soft), 1 - soft, 1 (of the half width; soft 0: -1, 1; soft 1: -1, 0, 1): alpha 0 at the outer two
    (soft > 0), 1 inside; along it the alpha fades in and out over soft x the half width at its ends. u across
    (0 .. width / tile), v along (its length / tile). == the editor's ground.h path_ribbon."""
    c = path_line(P['pts'])
    n = len(c)
    s = [0.0]
    for k in range(1, n):
        s.append(s[-1] + math.hypot(c[k][0] - c[k - 1][0], c[k][1] - c[k - 1][1]))
    S, W, soft, T = s[-1], P['width'], P['soft'], P['tile']
    TW = P.get('tile_w', T)                              # (its size across: UX 13)
    half = W / 2
    cols = [-1.0, 1.0] if soft <= 0 else [-1.0, 0.0, 1.0] if soft >= 1 else [-1.0, -(1 - soft), 1 - soft, 1.0]
    F = soft * half
    rows = []
    for k in range(n):
        a, b = c[max(0, k - 1)], c[min(n - 1, k + 1)]
        tx, tz = b[0] - a[0], b[1] - a[1]
        ln = math.hypot(tx, tz) or 1.0
        lx, lz = -tz / ln, tx / ln
        end = max(0.0, min(1.0, s[k] / F, (S - s[k]) / F)) if F > 0 else 1.0
        rows.append([(c[k][0] + lx * t * half, c[k][1] + lz * t * half, (t + 1) / 2 * W / TW, s[k] / T,
                      (0.0 if soft > 0 and abs(t) >= 1.0 else 1.0) * end) for t in cols])
    if P.get('mv'):                                      # (its texture moved / turned: trackworld.uv_move)
        import trackworld as Wm
        rows = [[(r[0], r[1]) + Wm.uv_move((r[2], r[3]), P['mv']) + (r[4],) for r in row] for row in rows]
    tris = []
    for k in range(n - 1):
        for j in range(len(cols) - 1):
            A, B, Cc, D = rows[k][j], rows[k + 1][j], rows[k + 1][j + 1], rows[k][j + 1]
            tris.append((A, B, Cc))
            tris.append((A, Cc, D))
    return tris, c


def path_cells(paths, C):
    """The cells (i, j) whose middle a path with "surface" covers (within half its width of its centre line): {cell:
    its texture's name}; a later path over an earlier one."""
    out = {}
    for P in paths:
        if not P['surface']:
            continue
        c = path_line(P['pts'])
        half = P['width'] / 2
        xs, zs = [p[0] for p in c], [p[1] for p in c]
        for i in range(math.floor((min(xs) - half) / C), math.floor((max(xs) + half) / C) + 1):
            for j in range(math.floor((min(zs) - half) / C), math.floor((max(zs) + half) / C) + 1):
                x, z = (i + 0.5) * C, (j + 0.5) * C
                best = 1e30
                for a, b in zip(c, c[1:]):
                    ex, ez = b[0] - a[0], b[1] - a[1]
                    l2 = ex * ex + ez * ez
                    t = max(0.0, min(1.0, ((x - a[0]) * ex + (z - a[1]) * ez) / l2)) if l2 > 1e-12 else 0.0
                    best = min(best, math.hypot(a[0] + ex * t - x, a[1] + ez * t - z))
                if best <= half:
                    out[i, j] = P['tex'].split(':')[-1]
    return out


def tex_mats():
    """{texture name: the collision material racers drive on it with}: the looks' road and trail textures (their road
    material), TRAIL_TEX, and the looks' ground textures (that look's open ground)."""
    th = themes()
    road_mat = {}
    for t in th.values():
        L = t['look']
        for key in ('road', 'trail'):
            if L.get(key) and not L[key].startswith('tt_'):
                road_mat.setdefault(L[key].split(':')[-1], L['mat'][0])
    road_mat.setdefault(TRAIL_TEX.split(':')[-1], th['farmland']['look']['mat'][0] if 'farmland' in th else 17)
    for t in th.values():                             # (a look's ground texture: that look's open ground)
        L = t['look']
        if L.get('ground') and not L['ground'].startswith('tt_'):
            road_mat.setdefault(L['ground'].split(':')[-1], L.get('ground_mat', L['mat'][1]))
    return road_mat


def ground_edits(project, TT, log):
    """The Ground tool's edits (project "ground_edits", on trackworld's terrain grid: vertex (i, j) at (i, j) * CELL):
    "raise" [[i, j, dy]] (raise / lower / smooth: added to the ground there), "level" [[i, j, y]] (flatten: the ground's
    height there), "paint_tex" [texture "<level>:<name>"] and "paint" [[i, j, k]] (cell (i, j), from (i, j) * CELL: that
    texture). Between vertices the edits blend (bilinear); beyond the verges only (trackworld.EDIT). Sets
    trackworld.EDIT / PAINT; returns (the painted textures' names, f(quad) -> its collision material or None).
    Textures by rule (project "ground_rules" [{"tex": "<level>:<name>", "when": "steeper" | "higher" | "lower",
    "value": degrees or a height}]): a cell that was not painted by hand takes the first rule's texture that holds for
    it - its slope and its height from its four corners as the ground is shown: slope = atan(|(gx, gz)|), gx / gz the
    mean rise across it in x / z; height = the corners' mean. Soft edges (project "ground_soft"): trackworld.FRINGE,
    a texture fades out over the cells beside its own (see fringe below). The editor's main.cpp ground_rule /
    ground_fringe do the same sums: keep them in sync. Painted paths (project "ground_paths", path_list): trackworld.PATHS
    (their ribbons, laid on the ground as drawn by testtrack.level_model); "surface": the cells whose middle one covers
    drive as its texture (before the paint)."""
    import trackworld as Wd
    Wd.EDIT, Wd.PAINT, Wd.FRINGE, Wd.FRINGE_TILES, Wd.TINT = None, None, None, None, None
    paths = path_list(project)
    Wd.PATHS = [(P['tex'].split(':')[-1], path_ribbon(P)[0]) for P in paths] or None
    Wd.SMOOTH = bool(project.get('ground_smooth'))          # (smooth ground lighting: testtrack.level_model)
    if Wd.SMOOTH:
        log('the ground is lit smoothly (each corner by the slope round it)')
    ge = project.get('ground_edits') or {}
    C = Wd.CELL
    rs = {(int(e[0]), int(e[1])): float(e[2]) for e in ge.get('raise', []) if len(e) >= 3}
    lv = {(int(e[0]), int(e[1])): float(e[2]) for e in ge.get('level', []) if len(e) >= 3}
    for k in lv:
        rs.pop(k, None)                                   # (a levelled vertex: its height is the level)
    texs = [str(t) for t in ge.get('paint_tex', [])]
    paint = {(int(e[0]), int(e[1])): texs[int(e[2])] for e in ge.get('paint', [])
             if len(e) >= 3 and 0 <= int(e[2]) < len(texs)}
    tint_k = {int(e[0]): (max(0, min(255, int(e[1]))), max(0, min(255, int(e[2]))), max(0, min(255, int(e[3]))))
              for e in ge.get('paint_tint', []) if len(e) >= 4}   # (a texture entry's tint, multiplied in; user 2026-12-11)
    tints = {(int(e[0]), int(e[1])): tint_k[int(e[2])] for e in ge.get('paint', [])
             if len(e) >= 3 and int(e[2]) in tint_k and tint_k[int(e[2])] != (255, 255, 255)}
    cols = [(max(0, min(255, int(c[0]))), max(0, min(255, int(c[1]))), max(0, min(255, int(c[2]))),
             max(0, min(255, int(c[3]))), bool(c[4]) if len(c) > 4 else False) for c in ge.get('colour_list', []) if len(c) >= 4]
    colour = {(int(e[0]), int(e[1])): int(e[2]) for e in ge.get('colour', []) if len(e) >= 3 and 0 <= int(e[2]) < len(cols)}
    soft_k = {int(k) for k in ge.get('paint_soft', [])}   # (painted with Soft edges on: those cells' edges are soft)
    soft_cells = {(int(e[0]), int(e[1])) for e in ge.get('paint', []) if len(e) >= 3 and int(e[2]) in soft_k}
    hard_cells = {(int(e[0]), int(e[1])) for e in ge.get('paint', []) if len(e) >= 3} - soft_cells
    all_soft = bool(project.get('ground_soft'))           # (older tracks: soft edges everywhere)
    rules = [(str(r['tex']), r['when'], float(r.get('value', 0.0) or 0.0)) for r in project.get('ground_rules') or []
             if isinstance(r, dict) and r.get('tex') and r.get('when') in RULE_KINDS]
    if rs or lv:
        def edit(x, z, y):
            fx, fz = x / C, z / C
            i, j = math.floor(fx), math.floor(fz)
            tx, tz = fx - i, fz - j
            out, hit = 0.0, False
            for a, b, w in ((0, 0, (1 - tx) * (1 - tz)), (1, 0, tx * (1 - tz)), (0, 1, (1 - tx) * tz), (1, 1, tx * tz)):
                k = (i + a, j + b)
                if k in lv:
                    out += w * lv[k]
                    hit = hit or w > 0
                else:
                    dy = rs.get(k)
                    out += w * (y + (dy or 0.0))
                    hit = hit or (dy is not None and w > 0)
            return out if hit else y
        Wd.EDIT = edit
    mat_of = None
    if tints:
        def tint(q):                                      # (a painted cell's tint, or None)
            return tints.get((round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C)))
        Wd.TINT = tint
        log('ground paint tinted: %d cells (%d tints)' % (len(tints), len(set(tints.values()))))
    if paint or rules or colour:
        th = themes()
        road_mat = tex_mats()

        def cell(q):
            return (round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C))

        ruled = {}

        def rule(q):                                      # (the first rule that holds for this cell, or None)
            k = cell(q)
            if k not in ruled:
                x0, z0 = min(p[0] for p in q), min(p[2] for p in q)
                h = {(p[0] > x0 + C / 2, p[2] > z0 + C / 2): p[1] for p in q}
                gx = ((h[True, False] + h[True, True]) - (h[False, False] + h[False, True])) / (2 * C)
                gz = ((h[False, True] + h[True, True]) - (h[False, False] + h[True, False])) / (2 * C)
                slope = math.degrees(math.atan(math.hypot(gx, gz)))
                mean = sum(p[1] for p in q) / 4
                ruled[k] = next((t for t, w, v in rules if (slope > v if w == 'steeper' else mean > v if w == 'higher'
                                                            else mean < v)), None)
            return ruled[k]

        def tex(q):
            t = paint.get(cell(q)) or (rule(q) if rules else None)
            return t.split(':')[-1] if t else None
        Wd.PAINT = tex

        def fringe(tiles, tr):
            """Soft edges: every cell's texture reaches one cell into the cells beside it (the eight round it) that
            have a texture of a lower rank, fading out: over such a cell lies a see-through copy of it with the
            higher texture, its alpha 1 at the corners that touch a cell of that texture and 0 at the others. The
            rank: the ground's own texture lowest, the others by name (the display lists' order: a later one lies
            over an earlier one). Only edges with a cell painted with Soft edges on and none painted without it
            (its edges stay hard) on either side ("paint_soft"; "ground_soft": all of them, as older tracks had it)."""
            def soft_edge(k1, k2):
                return all_soft or (k1 not in hard_cells and k2 not in hard_cells and (k1 in soft_cells or k2 in soft_cells))
            own = Wd.GRASS
            T, shown = {}, set()
            for tile in tiles:
                for q, _, _ in tile:
                    t = Wd.PAINT(q)
                    i0, j0 = cell(q)
                    tn = tints.get((i0, j0))                  # (a tinted texture: "name#rrggbb", ranked by its name)
                    if t and tn:
                        t = '%s#%02x%02x%02x' % ((t,) + tn)
                    n = max(1, round((max(p[0] for p in q) - min(p[0] for p in q)) / C))   # (a ground group's block: n cells)
                    for a in range(n):
                        for b in range(n):
                            T[i0 + a, j0 + b] = t if t and t != own else None
                            shown.add((i0 + a, j0 + b))
            out, n, nc = [], 0, 0
            for tile in tiles:
                fr = []
                for q, t, near in tile:
                    if colour:                                # the colour-only paint (colour_faces: as the editor's ground_geometry)
                        i, j = cell(q)
                        nb = max(1, round((max(p[0] for p in q) - min(p[0] for p in q)) / C))

                        def col_at(c):
                            return colour.get(c) if c in shown else None
                        me = col_at((i, j))
                        if me is not None:
                            c = cols[me]
                            fr.append((COLOUR_TEX, q, t, (c[3] / 255.0,) * 4, near, c[:3]))
                            nc += 1
                        elif nb == 1:
                            for k in sorted({col_at((i + a, j + b)) for a in (-1, 0, 1) for b in (-1, 0, 1)} - {None}):
                                c = cols[k]
                                if not c[4]:
                                    continue
                                al = tuple(c[3] / 255.0 if any(col_at((round(p[0] / C) - a, round(p[2] / C) - b)) == k
                                                              for a in (0, 1) for b in (0, 1)) else 0.0 for p in q)
                                if any(al):
                                    fr.append((COLOUR_TEX, q, t, al, near, c[:3]))
                                    nc += 1
                    if not soft_any:
                        continue
                    i, j = cell(q)
                    mine = T[i, j] or ''
                    nb = max(1, round((max(p[0] for p in q) - min(p[0] for p in q)) / C))   # (a ground group's block: n cells)
                    over = sorted({T[i + a, j + b] for a in range(-1, nb + 1) for b in range(-1, nb + 1)
                                   if not (0 <= a < nb and 0 <= b < nb) and (T.get((i + a, j + b)) or '') > mine
                                   and soft_edge((i, j), (i + a, j + b))})
                    for name in over:
                        al = tuple(1.0 if any(T.get(c) == name and soft_edge((i, j), c) for c in
                                              ((round(p[0] / C) - a, round(p[2] / C) - b) for a in (0, 1) for b in (0, 1)))
                                   else 0.0 for p in q)
                        if any(al):
                            nm, _, hx = name.partition('#')
                            fr.append((nm, q, t, al, near) + ((tuple(int(hx[x:x + 2], 16) for x in (0, 2, 4)),) if hx else ()))
                n += len(fr)
                out.append(fr)
            if soft_any:
                log('soft texture edges: %d see-through quads over the ground' % (n - nc))
            if nc:
                log('colour paint: %d see-through quads over the ground (%d colours)' % (nc, len(set(colour.values()))))
            return out
        soft_any = bool(all_soft or soft_cells)
        if soft_any or colour:
            Wd.FRINGE = fringe

        def mat_of(q):                                    # painted with a road's (or a look's ground) texture: its material
            t = tex(q)
            return road_mat.get(t) if t else None
    global _CUSTOM
    _CUSTOM = []
    surf = {}                                             # painted surfaces (the Surface brush): over paths and paint
    for e in ge.get('surface', []):
        if len(e) < 3:
            continue
        m, k = int(e[2]), (int(e[0]), int(e[1]))
        if 0 <= m < 64:
            surf[k] = m
        elif m == -1 and len(e) >= 5:
            key = (max(0, min(200, int(round(e[3])))), max(0, min(100, int(round(e[4])))))
            if key not in _CUSTOM:
                if len(_CUSTOM) >= len(CUSTOM_SLOTS):
                    continue                              # (more custom surfaces than slots: logged below)
                _CUSTOM.append(key)
            surf[k] = CUSTOM_SLOTS[_CUSTOM.index(key)]
    n_over = len({(max(0, min(200, int(round(e[3])))), max(0, min(100, int(round(e[4])))))
                  for e in ge.get('surface', []) if len(e) >= 5 and int(e[2]) == -1}) - len(_CUSTOM)
    pc = path_cells(paths, C)
    if pc:                                                # (a path's surface over the paint)
        pmat, under_path = tex_mats(), mat_of

        def mat_of(q):
            t = pc.get((round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C)))
            m = pmat.get(t) if t else None
            return m if m is not None else under_path(q) if under_path else None
    Wd.MERGE_OK = None
    if surf:
        under_surf = mat_of

        def mat_of(q):
            m = surf.get((round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C)))
            return m if m is not None else under_surf(q) if under_surf else None
        log('ground surfaces painted: %d cells (%s)%s' % (len(surf), ', '.join(
            '%d %s' % (n, SURFACE_NAMES.get(m) or 'Custom %d %% speed, %d %% grip' % _CUSTOM[CUSTOM_SLOTS.index(m)])
            for m, n in sorted(__import__('collections').Counter(surf.values()).items())),
            '; %d more Custom surfaces than the %d a track can have: left out' % (n_over, len(CUSTOM_SLOTS)) if n_over > 0 else ''))
    if Wd.COARSE:                                         # ground groups: a block is one quad (scenery or not all alike),
        mat_q, tex_q, blk = mat_of, Wd.PAINT, {}          # its texture and surface the ones most of its cells have (the
                                                          # first of them on a tie; the editor's ground_geometry the same)
        def ck(q):
            return (round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C))

        def big(q):
            return max(p[0] for p in q) - min(p[0] for p in q) > C * 1.5

        def most(xs):
            n = __import__('collections').Counter(xs)
            return max(xs, key=lambda x: (n[x], -xs.index(x)))

        def merge_ok(quads, ring):
            if len({ck(q) in _BACK for q in quads}) > 1:
                return False                              # (scenery and driven ground in one block)
            blk[ck(quads[0])] = (most([tex_q(q) for q in quads]) if tex_q else None, most([mat_q(q) for q in quads]) if mat_q else None)
            return True
        Wd.MERGE_OK = merge_ok
        if tex_q:
            def tex_blk(q):
                return blk[ck(q)][0] if big(q) and ck(q) in blk else tex_q(q)
            Wd.PAINT = tex_blk
        if mat_q:
            def mat_blk(q):
                return blk[ck(q)][1] if big(q) and ck(q) in blk else mat_q(q)
            mat_of = mat_blk
    if paths:
        log('ground paths: %d (%s), %d cells driven as their textures' % (len(paths), ', '.join(
            '%s %.1f wide' % (P['tex'].split(':')[-1], P['width']) for P in paths), len(pc)))
    if rs or lv or paint:
        log('ground edits: %d heights raised / lowered, %d levelled, %d cells painted (%d textures)'
            % (len(rs), len(lv), len(paint), len({t for t in paint.values()})))
    if rules:
        log('ground textures by rule: %s' % '; '.join('%s where %s %g' % (t, {'steeper': 'steeper than', 'higher': 'higher than',
                                                                       'lower': 'lower than'}[w], v) for t, w, v in rules))
    return {t.split(':')[-1] for t in list(paint.values()) + [r[0] for r in rules] + [P['tex'] for P in paths]
            if not t.split(':')[-1].startswith('tt_')}, mat_of


MERGE_FLAT = not os.environ.get('SNC_NO_MERGE')   # (tests: SNC_NO_MERGE=1 leaves the level squares apart)
RULE_KINDS = ('steeper', 'higher', 'lower')   # project "ground_rules": steeper than (degrees), higher / lower than (a height)
COLOUR_TEX = 'zz_colour'   # the colour-only paint's texture (white, ours; "zz": its display list after the soft edges')


def colour_texture(project, TT):
    """The colour-only paint (ground_edits "colour"): its white texture in the level's dictionary (testtrack.EXTRA_TEXTURES);
    the colour is in the quads' vertex colours, the opacity in their alpha (ground_edits fringe)."""
    ge = project.get('ground_edits') or {}
    if ge.get('colour') and not any(t[0] == COLOUR_TEX for t in TT.EXTRA_TEXTURES):
        TT.EXTRA_TEXTURES = tuple(TT.EXTRA_TEXTURES) + ((COLOUR_TEX, 8, 8, b'\xff' * (8 * 8 * 4)),)


def merge_flat(floors, C, tol=1e-4, apart=()):
    """Placed ground's floor quads (placed_ground: quads or (quad, material), a cell each) with the level ones joined:
    cells whose four corners are at one height (within tol), side by side, of one material and one height, become
    one rectangle (greedy: along x, then rows along z), which stands where the first of its cells stood in the list.
    The surface is the same; the collision has fewer polygons, vertices and grid entries. Returns (the list, the
    number of cells that went into rectangles, the number of rectangles). apart: cells left as they are (joined to a
    road: a corner moved)."""
    V, by, first = {}, {}, {}
    for n, f in enumerate(floors):
        q, m = (f[0], f[1]) if len(f) == 2 else (f, None)
        for p in q:
            V[round(p[0] / C), round(p[2] / C)] = p[1]
        ys = [p[1] for p in q]
        c = (round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C))
        if max(ys) - min(ys) <= tol and c not in apart and len(q) == 4:
            by.setdefault((m, round(sum(ys) / 4, 3)), {})[c] = n
    repl, drop, cells_in = {}, set(), 0
    for (m, _), cells in by.items():
        used = set()
        for c in sorted(cells, key=lambda c: cells[c]):
            if c in used:
                continue
            i, j = c
            w = 1
            while (i + w, j) in cells and (i + w, j) not in used:
                w += 1
            h = 1
            while all((i + a, j + h) in cells and (i + a, j + h) not in used for a in range(w)):
                h += 1
            used |= {(i + a, j + b) for a in range(w) for b in range(h)}
            if w * h == 1:
                continue
            n0 = cells[c]
            q0 = floors[n0][0] if len(floors[n0]) == 2 else floors[n0]
            x0, z0 = i * C, j * C
            q = tuple(((i + (w if p[0] > x0 + C / 2 else 0)) * C,
                       V[i + (w if p[0] > x0 + C / 2 else 0), j + (h if p[2] > z0 + C / 2 else 0)],
                       (j + (h if p[2] > z0 + C / 2 else 0)) * C) for p in q0)
            repl[n0] = (q, m) if m is not None else q
            drop |= {cells[i + a, j + b] for a in range(w) for b in range(h)} - {n0}
            cells_in += w * h
    if not repl:
        return floors, 0, 0
    return [repl.get(n, f) for n, f in enumerate(floors) if n not in drop], cells_in, len(repl)


TERRAIN_KINDS = {                 # project "terrain": the Ground tool's shapes; kind: (width, length, height, flat top) as placed
    'hill': (80.0, 80.0, 30.0, 0.0),            # round, a dome
    'plateau': (120.0, 120.0, 12.0, 0.6),       # a rounded square with a flat top
    'ridge': (50.0, 200.0, 25.0, 0.0),          # long (its length along its facing), round ends
    'valley': (60.0, 200.0, -15.0, 0.3),        # a ridge downwards with a flat bed
    'crater': (120.0, 120.0, -12.0, 0.35),      # a bowl with a raised rim
    'terraces': (160.0, 160.0, 24.0, 0.0),      # a hill in steps ("steps")
}
TERRAIN_SIZE = (10.0, 2000.0)     # a shape's width and length
TERRAIN_HEIGHT = 250.0            # its height: -250 .. 250 (under 0: it cuts into the ground)
TERRAIN_STEPS = (2, 10)           # terraces
TERRAIN_RISER = 0.3               # a terrace's riser: this share of the step
TERRAIN_RIM = (0.72, 0.8, 0.2, 0.35)   # a crater: its bowl's edge, its rim's middle and half width (shares of the radius),
                                       # the rim's height (a share of the depth)


def _sm(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def terrain_free(o):
    """A terrain shape tipped more than 60 degrees ("pitch", "roll"): a piece of its own (terrain_free_models), not in
    the ground (track.h terrain_free)."""
    return math.cos(math.radians(float(o.get('pitch', 0.0)))) * math.cos(math.radians(float(o.get('roll', 0.0)))) < 0.5 - 1e-6


def terrain_list(project, free=False):
    """The project's terrain shapes, made sane: [(kind, x, z, cos, sin, half width, half length, height, flat top,
    steps, brings its own ground, (lift, tan roll, tan pitch))] - those in the ground (free: the pieces of their own
    instead, their lift and tilt 0). The editor's track.h terrain_* does the same sums: keep them in sync."""
    out = []
    for o in project.get('terrain') or []:
        kind = o.get('kind')
        if kind not in TERRAIN_KINDS or terrain_free(o) != free:
            continue
        dw, dl, dh, dt = TERRAIN_KINDS[kind]
        lo, hi = TERRAIN_SIZE
        w = max(lo, min(hi, float(o.get('width', dw))))
        ln = max(lo, min(hi, float(o.get('length', dl))))
        h = max(-TERRAIN_HEIGHT, min(TERRAIN_HEIGHT, float(o.get('height', dh))))
        top = max(0.0, min(0.9, float(o.get('top', dt))))
        steps = max(TERRAIN_STEPS[0], min(TERRAIN_STEPS[1], int(o.get('steps', 4))))
        yaw = float(o.get('yaw', 0.0)) % 360.0
        q = yaw / 90.0
        if q == int(q):                                   # (right angles: exact)
            cs, sn = ((1.0, 0.0), (0.0, 1.0), (-1.0, 0.0), (0.0, -1.0))[int(q) % 4]
        else:
            cs, sn = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        tilt = (0.0, 0.0, 0.0)
        if not free:                                      # (a slope: its middle part lifted and tilted, terrain_add)
            p, r = float(o.get('pitch', 0.0)), float(o.get('roll', 0.0))
            tilt = (float(o.get('y', 0.0)), math.tan(math.radians(r)) if r else 0.0, math.tan(math.radians(p)) if p else 0.0)
        out.append((kind, float(o.get('x', 0.0)), float(o.get('z', 0.0)), cs, sn, w / 2, ln / 2, h, top, steps,
                    o.get('ground', True) is not False, tilt))
    return out


def _terrain_add(kind, u, v, a, b, h, top, steps, tilt):
    """The height a shape adds at u across, v along: its profile, and its lift and tilt (their share 1 over its flat
    top, down to 0 at its edge; track.h terrain_add)."""
    r = _terrain_r(kind, u, v, a, b)
    if r >= 1.0:
        return 0.0
    out = h * _terrain_f(kind, r, top, steps)
    ly, tu, tv = tilt
    if ly or tu or tv:
        out += _sm((1.0 - r) / (1.0 - top)) * (ly + u * tu - v * tv)
    return out


def _terrain_r(kind, u, v, a, b):
    """How far out of a shape (0 its middle, 1 its edge) the spot u across, v along is: a plateau a rounded square,
    a ridge / valley a capsule along its length, the others an ellipse."""
    if kind == 'plateau':
        ua, vb = u / a, v / b
        return math.sqrt(math.sqrt(ua * ua * ua * ua + vb * vb * vb * vb))
    if kind in ('ridge', 'valley') and b > a:
        dv = max(0.0, abs(v) - (b - a))
        return math.sqrt(u * u + dv * dv) / a
    ua, vb = u / a, v / b
    return math.sqrt(ua * ua + vb * vb)


def _terrain_f(kind, r, top, steps):
    """A shape's profile at r: the share of its height there (a crater: 1 its bowl's floor, under 0 its rim)."""
    if r >= 1.0:
        return 0.0
    if kind == 'terraces':
        q = (1.0 - r) * steps
        k = math.floor(q)
        return min(1.0, (k + _sm((q - k) / TERRAIN_RISER)) / steps)
    if kind == 'crater':
        e, m, hw, rim = TERRAIN_RIM
        f = _sm((e - r) / (e * (1.0 - top))) if r < e else 0.0
        g = 1.0 - abs(r - m) / hw
        return f - rim * (_sm(g) if g > 0.0 else 0.0)
    return _sm((1.0 - r) / (1.0 - top))


def terrain_cells(project, C):
    """The ground cells (i, j) (C wide) the terrain shapes bring with them ("ground": not false): those whose middle
    is inside one, and the one under its middle."""
    out = set()
    for kind, x, z, cs, sn, a, b, h, top, steps, own, tilt in terrain_list(project) + terrain_list(project, free=True):
        if not own:                                       # (tipped-over ones too: the ground under them stays)
            continue
        out.add((int(math.floor(x / C)), int(math.floor(z / C))))    # (always the cell under its middle)
        R = math.hypot(a, b)
        for i in range(int(math.floor((x - R) / C)), int(math.floor((x + R) / C)) + 1):
            for j in range(int(math.floor((z - R) / C)), int(math.floor((z + R) / C)) + 1):
                dx, dz = (i + 0.5) * C - x, (j + 0.5) * C - z
                if _terrain_r(kind, dx * cs - dz * sn, dx * sn + dz * cs, a, b) <= 1.0 + 1e-9:
                    out.add((i, j))
    return out


def terrain_shapes(project, log):
    """The Ground tool's terrain shapes (project "terrain"): hills, plateaus, ridges, valleys, craters and terraces
    placed like objects. Each adds its height (its profile over its footprint, turned by its yaw: its length along
    sin / cos of it, as a piece's front) to the ground as made, before the edits (raise / lower ride on it, a levelled
    spot stays level); beyond the verges only. Sets trackworld.SHAPES."""
    import trackworld as Wd
    Wd.SHAPES = None
    sh = terrain_list(project)
    if not sh:
        return
    box = [(x, z, math.hypot(a, b)) for kind, x, z, cs, sn, a, b, h, top, steps, own, tilt in sh]

    def dy(x, z):
        out = 0.0
        for k, (kind, sx, sz, cs, sn, a, b, h, top, steps, own, tilt) in enumerate(sh):
            dx, dz = x - sx, z - sz
            R = box[k][2]
            if dx > R or dx < -R or dz > R or dz < -R:
                continue
            out += _terrain_add(kind, dx * cs - dz * sn, dx * sn + dz * cs, a, b, h, top, steps, tilt)
        return out
    Wd.SHAPES = dy
    kinds = {}
    for s in sh:
        kinds[s[0]] = kinds.get(s[0], 0) + 1
    log('terrain shapes: %d (%s)' % (len(sh), ', '.join('%d %s' % (n, k) for k, n in sorted(kinds.items()))))


TERRAIN_FREE_THICK = 3.0          # a tipped-over terrain shape's piece: its bottom this far under its lowest point
TERRAIN_FREE_SEGS = 32            # points round its outline
TERRAIN_FREE_UV = 12.0            # its texture's size (trackworld.GRASS_UV)


def _terrain_outline(kind, a, b, n):
    """A shape's outline (r = 1), n points round it: (u across, v along) (track.h terrain_outline)."""
    out = []
    for k in range(n):
        th = 2 * math.pi * k / n
        c, s = math.cos(th), math.sin(th)
        if kind == 'plateau':
            u = a * (-1 if c < 0 else 1) * math.sqrt(abs(c))
            v = b * (-1 if s < 0 else 1) * math.sqrt(abs(s))
        elif kind in ('ridge', 'valley') and b > a:
            u, v = a * c, a * s + (-1 if s < 0 else 1) * (b - a)
        else:
            u, v = a * c, b * s
        out.append((u, v))
    return out


def terrain_free_polys(t):
    """A tipped-over terrain shape's piece (terrain_list(free=True) entry t) in its own space (u across, y up from its
    base, v along): triangles wound counter-clockwise seen from outside - its top as the ground would have it, a flat
    bottom, its sides (track.h terrain_free_polys: the same)."""
    kind, x, z, cs, sn, a, b, h, top, steps, own, tilt = t
    N, K = TERRAIN_FREE_SEGS, (max(12, steps * 4) if kind == 'terraces' else 12)
    ol = _terrain_outline(kind, a, b, N)

    def ht(u, v):
        return h * _terrain_f(kind, _terrain_r(kind, u, v, a, b), top, steps)
    P = [(0.0, ht(0.0, 0.0), 0.0)]
    lo = min(0.0, P[0][1])
    for k in range(1, K + 1):
        for i in range(N):
            sc = k / K
            u, v = ol[i][0] * sc, ol[i][1] * sc
            q = (u, 0.0 if k == K else ht(u, v), v)
            P.append(q)
            lo = min(lo, q[1])
    y0 = lo - TERRAIN_FREE_THICK

    def at(k, i):
        return P[0] if k == 0 else P[1 + (k - 1) * N + i % N]
    out = []

    def tri(p, q, r, o):
        e1 = (q[0] - p[0], q[1] - p[1], q[2] - p[2])
        e2 = (r[0] - p[0], r[1] - p[1], r[2] - p[2])
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        if n[0] * o[0] + n[1] * o[1] + n[2] * o[2] < 0:
            q, r = r, q
        out.append((p, q, r))
    for i in range(N):
        tri(at(0, 0), at(1, i), at(1, i + 1), (0, 1, 0))
    for k in range(1, K):
        for i in range(N):
            tri(at(k, i), at(k, i + 1), at(k + 1, i + 1), (0, 1, 0))
            tri(at(k, i), at(k + 1, i + 1), at(k + 1, i), (0, 1, 0))
    bc = (0.0, y0, 0.0)
    for i in range(N):
        p, q = at(K, i), at(K, i + 1)
        p0, q0 = (p[0], y0, p[2]), (q[0], y0, q[2])
        tri(bc, p0, q0, (0, -1, 0))
        o = ((p[0] + q[0]) / 2, 0, (p[2] + q[2]) / 2)
        tri(p, q, q0, o)
        tri(p, q0, p0, o)
    return out


def terrain_free_models(project, TT, log):
    """The terrain shapes tipped more than 60 degrees (terrain_free): pieces of their own in the level model (the
    ground's texture, lit by the road baker's sun) and in the collision: floors (facing up more than 60 degrees) the
    ground's material, the rest the game's wall. Turned as a basic shape (roll, pitch about its base's middle, then its
    yaw), its base's middle at its x, "y", z. Returns the textures' names."""
    import piecekit as PK
    objs = [o for o in project.get('terrain') or [] if o.get('kind') in TERRAIN_KINDS and terrain_free(o)]
    if not objs:
        return set()
    th = themes()
    gk = (th.get(project.get('ground_look') or project.get('look') or 'suburbs') or th['suburbs'])['look']['ground']
    lv, nm = gk.split(':', 1)
    _TEX_FROM.setdefault(nm, lv)
    fm = ground_mat(project)
    worlds, polys, nfl, nwl = [], [], 0, 0
    for o, t in zip(objs, terrain_list(project, free=True)):
        kind, x, z, cs, sn = t[:5]
        D = math.pi / 180.0
        cr, sr = math.cos(float(o.get('roll', 0.0)) * D), math.sin(float(o.get('roll', 0.0)) * D)
        ct, st = math.cos(float(o.get('pitch', 0.0)) * D), math.sin(float(o.get('pitch', 0.0)) * D)
        Y = float(o.get('y', 0.0))

        def W(p):
            qx, qy, qz = p[0] * cr - p[1] * sr, p[0] * sr + p[1] * cr, p[2]
            y2, z2 = qy * ct - qz * st, qy * st + qz * ct
            return (x + qx * cs + z2 * sn, Y + y2, z - qx * sn + z2 * cs)
        m = PK.Model('terrain')
        for tr in terrain_free_polys(t):
            e1 = [tr[1][k] - tr[0][k] for k in range(3)]
            e2 = [tr[2][k] - tr[0][k] for k in range(3)]
            n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
            T = TERRAIN_FREE_UV
            if abs(n[1]) > 0.7 * math.sqrt(sum(c * c for c in n)):
                uv = [(p[0] / T, -p[2] / T) for p in tr]
            elif abs(n[0]) > abs(n[2]):
                uv = [(p[2] / T, -p[1] / T) for p in tr]
            else:
                uv = [(p[0] / T, -p[1] / T) for p in tr]
            wp = [W(p) for p in tr]
            m.poly(gk, wp, uv, ao=[1.0] * 3)
            w1 = [wp[1][k] - wp[0][k] for k in range(3)]
            w2 = [wp[2][k] - wp[0][k] for k in range(3)]
            wn = (w1[1] * w2[2] - w1[2] * w2[1], w1[2] * w2[0] - w1[0] * w2[2], w1[0] * w2[1] - w1[1] * w2[0])
            ln = math.sqrt(sum(c * c for c in wn)) or 1.0
            if wn[1] / ln > 0.5:
                polys.append((fm, wp[::-1]))
                nfl += 1
            else:
                polys.append((TT.MAT_WALL, wp[::-1]))
                nwl += 1
        worlds.append(m)
    models = PK.game_models(worlds, MODEL_TRIS_PER_ATOMIC // 2 - 2)
    TT.MODELS = tuple(TT.MODELS) + tuple(models)
    TT.STOCK_POLYS = tuple(TT.STOCK_POLYS) + tuple(polys)
    log('terrain pieces of their own (tipped over): %d, %d triangles in %d atomic(s), collision %d floors and %d walls' % (
        len(objs), sum(w.ntris() for w in worlds), len(models), nfl, nwl))
    return {nm}


def ground_bank(net, roads):
    """trackworld.BANK for banked turns (the ground follows the tilt), or None."""
    if not any(r.tb for r in roads):
        return None
    owner = net.frames_all()[2]

    def bank_at(g, x, z):
        a, i = owner[g] if 0 <= g < len(owner) else (None, 0)
        tb = getattr(a, 'tb', None)
        if not tb or not tb[i]:
            return 0.0
        o = (x - a.c[i][0]) * a.L[i][0] + (z - a.c[i][2]) * a.L[i][2]
        return max(-a.vg[i][1], min(a.vg[i][0], o)) * tb[i]
    return bank_at


def ground_functions(project, specs, TT):
    """A build of the roads and the ground's functions alone, as build() sets them (trackworld CUT / PAD / BANK / OPEN
    / EDIT / SHAPES): (the network, trackworld.Track for trackworld.height)."""
    import trackroads as TR
    import trackworld as Wd

    def quiet(*_):
        pass
    roads = [TR.Road(k, s, TT, race=(k == 0)) for k, s in enumerate(specs)]
    rooms = [TR.Room(k, r) for k, r in enumerate(project.get('rooms') or [])]
    hazards = [TR.Hazard(k, h) for k, h in enumerate(project.get('hazards') or [])]
    zones = [TR.Zone(k, z) for k, z in enumerate(project.get('zones') or [])]
    net = TR.Network(roads, TT, rooms, hazards, zones)
    race = roads[0]
    Wd.CUT = net.ground_cut()
    fr_all, pad, owner = net.frames_all()
    Wd.EXTRA_FRAMES = fr_all[race.n:]
    Wd.PAD = pad if any(abs(x) > 1e-6 for x in pad) else None
    Wd.SIDE = ground_sides(net)
    Wd.JOIN = (set(_JOIN), join_snap(net, TT), join_free(net)) if _JOIN else None
    Wd.PAST_END = past_end(net) if Wd.CELLS is not None else None
    Wd.BANK = ground_bank(net, roads)
    flags = [bool(getattr(a, 'sec_open', None) and a.sec_open(i)) for a, i in owner]
    Wd.OPEN = (lambda g: flags[g] if 0 <= g < len(flags) else False) if any(flags) else None   # (as drive_ground)
    ground_edits(project, TT, quiet)
    terrain_shapes(project, quiet)
    tr = Wd.Track(fr_all)
    tr.pad = Wd.PAD
    return net, tr


def ground_mesh_height(tr, TT):
    """f(x, z) -> the placed ground's height there as its mesh has it (bilinear between the corners of the cell,
    whose heights are trackworld.height's; the editor's ground.h route_ground does the same), or None off the
    placed cells."""
    import trackworld as Wd
    C = Wd.CELL
    vh = {}

    def vert(i, j):
        if (i, j) not in vh:
            vh[i, j] = Wd.height(tr, i * C, j * C, TT.VERGE, TT.VERGE_RISE)[0]
        return vh[i, j]

    def at(x, z):
        fx, fz = x / C, z / C
        i, j = int(math.floor(fx)), int(math.floor(fz))
        if Wd.CELLS is None or (i, j) not in Wd.CELLS:
            return None
        tx, tz = fx - i, fz - j
        return (vert(i, j) * (1 - tx) * (1 - tz) + vert(i + 1, j) * tx * (1 - tz)
                + vert(i, j + 1) * (1 - tx) * tz + vert(i + 1, j + 1) * tx * tz)
    return at


def fill_gaps(hs):
    """Heights round a loop with None where there is none: those run straight (by index) between the known ones on
    either side. None when nothing is known."""
    n = len(hs)
    known = [i for i in range(n) if hs[i] is not None]
    if not known:
        return None
    out = list(hs)
    for k, i in enumerate(known):
        j = known[(k + 1) % len(known)]
        span = (j - i) % n or n
        for q in range(1, span):
            out[(i + q) % n] = hs[i] + (hs[j] - hs[i]) * q / span
    return out


ROUTE_ABOVE = 4.0   # a racing line drawn by hand lies on the highest surface up to this over its own height (== main.cpp)


def route_heights(project, specs, TT):
    """A race route that follows the ground (a track without a road loop, "route_on_ground", ground placed by hand):
    the height of each of its cross-sections = the surface there: a road or room it crosses, else the ground as
    shaped (terrain shapes, edits, the cut under water), as its mesh has it; where it has neither under it (a jump
    across a gap in the ground) straight between the surface on either side. Worked out on a build of its own (the
    roads, the ground's functions), before the real one: the route does not shape the ground (trackroads FREE_PAD),
    so the ground is the same in both. With no surface anywhere under it: the heights it had."""
    import trackroads as TR
    net, tr = ground_functions(project, specs, TT)
    race = net.all_roads[0]
    ground = ground_mesh_height(tr, TT)
    hand = any(s.get('_hand') for s in specs)
    out = []
    for c in race.c:
        hits = [h for b, j, kind, h in net.surface(c[0], c[2], 0.0)]
        if hand:                                  # (drawn by hand: the highest surface up to ROUTE_ABOVE over the line's
            g = ground(c[0], c[2])                #  own height; none: its own height - the editor's
            cand = hits + ([g] if g is not None else [])   # route_surface; 2026-12-08: no jumping onto a road above)
            under = [h for h in cand if h <= c[1] + ROUTE_ABOVE]
            out.append(max(under) if under else c[1])
            continue
        out.append(max(hits) if hits else ground(c[0], c[2]))
    return fill_gaps(out) or [c[1] for c in race.c]


def object_floor_grid(TT, cell=20.0):
    """The placed objects' collision floors so far as triangles in a grid of cells: {(i, j): [(a, b, c), ...]}: TT.EXTRA's
    floor quads past the ones the net made (which have owners: scenery boxes, custom models, pieces) and
    TT.STOCK_POLYS' floors (not wall material; wound as floors: (b-a)x(c-a) down, steeper than 60 degrees up - an
    underside is wound the other way) (whole stock pieces, basic shapes)."""
    polys = []
    ex = TT.EXTRA
    if ex is not None:
        co = getattr(ex, 'col_owner', None)
        for j in (0, 1):
            polys += [q[0] for q in ex.collision[j][len(co[j]) if co else 0:]]
    for mat, q in getattr(TT, 'STOCK_POLYS', ()) or ():
        if len(q) >= 3 and mat != TT.MAT_WALL:
            a, b, c = q[0], q[1], q[2]
            ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
            vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
            nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
            nl = math.sqrt(nx * nx + ny * ny + nz * nz)
            if nl > 1e-9 and -ny / nl > 0.5:
                polys.append(q)
    grid = {}
    for pts in polys:
            for k in range(1, len(pts) - 1):
                t = (pts[0], pts[k], pts[k + 1])
                xs, zs = [p[0] for p in t], [p[2] for p in t]
                for gi in range(int(math.floor(min(xs) / cell)), int(math.floor(max(xs) / cell)) + 1):
                    for gj in range(int(math.floor(min(zs) / cell)), int(math.floor(max(zs) / cell)) + 1):
                        grid.setdefault((gi, gj), []).append(t)
    return grid


ON_OBJECT = 6.0             # a racing line's / split's cross-section this near an object's surface (3D, as drawn) keeps
                            # the height it was drawn at: a loop's walls and top, any model shaped like one


def object_tri_grid(TT, cell=20.0, reach=ON_OBJECT):
    """All the placed objects' collision triangles (floors, walls, a loop's top: EXTRA's past the net's own, and
    TT.STOCK_POLYS), in a grid of cells widened by `reach`: {(i, j): [(a, b, c)]}."""
    polys = []
    ex = TT.EXTRA
    if ex is not None:
        co = getattr(ex, 'col_owner', None)
        for j in (0, 1, 2):
            polys += [q[0] for q in ex.collision[j][len(co[j]) if co else 0:]]
    polys += [q for mat, q in getattr(TT, 'STOCK_POLYS', ()) or () if len(q) >= 3]
    grid = {}
    for pts in polys:
        for k in range(1, len(pts) - 1):
            t = (tuple(pts[0]), tuple(pts[k]), tuple(pts[k + 1]))
            xs, zs = [p[0] for p in t], [p[2] for p in t]
            for gi in range(int(math.floor((min(xs) - reach) / cell)), int(math.floor((max(xs) + reach) / cell)) + 1):
                for gj in range(int(math.floor((min(zs) - reach) / cell)), int(math.floor((max(zs) + reach) / cell)) + 1):
                    grid.setdefault((gi, gj), []).append(t)
    return grid


def tri_dist(p, a, b, c):
    """The distance from p to the triangle abc (its nearest point: Ericson, Real-Time Collision Detection 5.1.5)."""
    def sub(u, v): return (u[0] - v[0], u[1] - v[1], u[2] - v[2])
    def dot(u, v): return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]
    ab, ac, ap = sub(b, a), sub(c, a), sub(p, a)
    d1, d2 = dot(ab, ap), dot(ac, ap)
    if d1 <= 0 and d2 <= 0:
        q = a
    else:
        bp = sub(p, b); d3, d4 = dot(ab, bp), dot(ac, bp)
        cp = sub(p, c); d5, d6 = dot(ab, cp), dot(ac, cp)
        vc, vb, va = d1 * d4 - d3 * d2, d5 * d2 - d1 * d6, d3 * d6 - d5 * d4
        if d3 >= 0 and d4 <= d3:
            q = b
        elif vc <= 0 and d1 >= 0 and d3 <= 0:
            t = d1 / (d1 - d3); q = (a[0] + ab[0] * t, a[1] + ab[1] * t, a[2] + ab[2] * t)
        elif d6 >= 0 and d5 <= d6:
            q = c
        elif vb <= 0 and d2 >= 0 and d6 <= 0:
            t = d2 / (d2 - d6); q = (a[0] + ac[0] * t, a[1] + ac[1] * t, a[2] + ac[2] * t)
        elif va <= 0 and (d4 - d3) >= 0 and (d5 - d6) >= 0:
            t = (d4 - d3) / ((d4 - d3) + (d5 - d6)); q = (b[0] + (c[0] - b[0]) * t, b[1] + (c[1] - b[1]) * t, b[2] + (c[2] - b[2]) * t)
        else:
            den = va + vb + vc
            if abs(den) < 1e-12:
                q = a
            else:
                v, w = vb / den, vc / den
                q = (a[0] + ab[0] * v + ac[0] * w, a[1] + ab[1] * v + ac[1] * w, a[2] + ab[2] * v + ac[2] * w)
    d = sub(p, q)
    return math.sqrt(dot(d, d))


def near_object(grid, p, reach=ON_OBJECT, cell=20.0):
    """True when p (x, y, z) is within `reach` of an object's triangle (object_tri_grid)."""
    for t in grid.get((int(math.floor(p[0] / cell)), int(math.floor(p[2] / cell))), ()):
        if min(q[1] for q in t) - reach <= p[1] <= max(q[1] for q in t) + reach and tri_dist(p, *t) <= reach:
            return True
    return False


def floor_heights(grid, x, z, cell=20.0):
    """The heights of the floor triangles over (x, z) (object_floor_grid)."""
    out = []
    for a, b, c in grid.get((int(math.floor(x / cell)), int(math.floor(z / cell))), ()):
        d = (b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])
        if abs(d) < 1e-9:
            continue
        u = ((b[0] - x) * (c[2] - z) - (b[2] - z) * (c[0] - x)) / d
        v = ((c[0] - x) * (a[2] - z) - (c[2] - z) * (a[0] - x)) / d
        w = 1.0 - u - v
        if u >= -1e-6 and v >= -1e-6 and w >= -1e-6:
            out.append(u * a[1] + v * b[1] + w * c[1])
    return out


BRIDGE_DECK_NEAR = 6.0       # a racing line section this near a drawbridge's lowered deck in height takes its deck


def bridge_decks(objects, links):
    """The drawbridges (movers of kind "bridge") as the racing line drives them: [(x, y, z, fx, fz, L, half W, angle)]
    - the middle (the lowered deck's top), its length axis (the mover's forward), each leaf's length (32 x size: hinges
    L from the middle), half its width (16 x size) and the angle its leaves are raised to (clip "swing", stock 30;
    0: lowered - one that starts open ("start": "open") and that no link shuts)."""
    out = []
    shut_ids = {str(L.get('to', '')) for L in links or () if L.get('in') == 'close'}
    for o in objects or ():
        if o.get('type') != 'mover' or o.get('kind') != 'bridge':
            continue
        if abs(obj_pitch(o)) > 0.01 or abs(obj_roll(o)) > 0.01:   # (tipped / turned over: no level deck to ride; the line keeps to
            continue                                     #  the road or the height it was drawn at)
        try:
            f = mover_size(o)
            a = math.radians(float(o.get('yaw', 0.0)))
            clip = o.get('clip') if isinstance(o.get('clip'), dict) else {}
            ang = float(clip.get('swing', BRIDGE_RISE[2]))
            if o.get('start') == 'open' and 'o%s' % o.get('id') not in shut_ids:
                ang = 0.0
            out.append((float(o['x']), float(o['y']), float(o['z']), math.sin(a), math.cos(a), 32.0 * f, 16.0 * f,
                        math.radians(max(0.0, min(80.0, ang)))))
        except (KeyError, TypeError, ValueError):
            continue
    return out


def bridge_deck_height(decks, x, y, z):
    """The deck height under (x, z) of a drawbridge whose lowered deck is within BRIDGE_DECK_NEAR of y, raised as
    bridge_decks says (each leaf up from its hinge; between the raised tips the tips' height); None: no bridge."""
    best = None
    for cx, cy, cz, fx, fz, L, hw, A in decks:
        dx, dz = x - cx, z - cz
        u, w = dx * fx + dz * fz, dx * fz - dz * fx
        if abs(w) > hw + 2.0 or abs(u) > L or abs(y - cy) > BRIDGE_DECK_NEAR:
            continue
        d = min(L - abs(u), L * math.cos(A))                 # (from its leaf's hinge; the gap: the tip)
        h = cy + d * math.tan(A)
        best = h if best is None else max(best, h)
    return best


def on_bridge_deck(decks, x, y, z):
    """(x, y, z) is on a raised drawbridge's deck (bridge_decks), over its lowered height."""
    for cx, cy, cz, fx, fz, L, hw, A in decks:
        dx, dz = x - cx, z - cz
        u, w = dx * fx + dz * fz, dx * fz - dz * fx
        if A > 0 and abs(w) <= hw + 2.0 and abs(u) <= L and cy + 1.0 < y <= cy + L * math.sin(A) + 3.0:
            return True
    return False


def route_on_objects(roads, own_hs, TT, log, objects=None, links=None):
    """A racing line drawn by hand and the splits ride the objects' floors too (2026-12-09, user: "placing them on
    objects is hard as the racing line points can't be put on objects"): a cross-section takes the highest object floor
    under it up to ROUTE_ABOVE over the line's own height (as drawn), when that is higher than the road / ground it lies
    on (route_heights, split_heights; the editor's route_surface the same, with the objects' triangles as drawn).
    A cross-section drawn on an object's surface (within ON_OBJECT of one of its triangles: a loop's walls and top -
    the "highest surface under it" there is the loop's own bottom road, user 2026-12-09: the bots on Swamp's loop) keeps
    the height it was drawn at. own_hs: {road index: own heights}. (race route changed, any changed): the race route
    roads[0], any line (the racing line's file is made again then).
    A drawbridge (objects, links: bridge_decks; 2026-12-09, user: "They get stuck on the drawbridge ... they brake at
    the end ... the racing line is glued to the road below it"): its hull is the mover's own, not in the level's
    collision, so a section over it takes its deck as raised (the AI read a node under a kart climbing the raised leaf
    as behind it: throttle off, steering side to side)."""
    grid = object_floor_grid(TT)
    tris = object_tri_grid(TT)
    decks = bridge_decks(objects, links)
    if not grid and not tris and not decks:
        return False, False
    changed0, n, n_on, top, n_br = False, 0, 0, None, 0
    for k, own in own_hs.items():
        r = roads[k]
        hs = [p[1] for p in r.c]
        new = list(hs)
        for i, (p, y0) in enumerate(zip(r.c, own)):
            hb = bridge_deck_height(decks, p[0], hs[i], p[2]) if decks else None
            if hb is not None:
                if abs(hb - hs[i]) > 1e-4:
                    new[i] = hb                          # (a drawbridge's deck, as raised)
                    n_br += 1
                    top = hb if top is None else max(top, hb)
                continue
            if abs(y0 - hs[i]) > 0.5 and near_object(tris, (p[0], y0, p[2])):
                new[i] = y0                              # (on the object as drawn: a loop's wall or top)
                n_on += 1
                top = y0 if top is None else max(top, y0)
                continue
            under = [h for h in floor_heights(grid, p[0], p[2]) if h <= y0 + ROUTE_ABOVE]
            if under and max(under) > hs[i] + 1e-4:
                new[i] = max(under)
                n += 1
                top = new[i] if top is None else max(top, new[i])
        if new != hs:
            r.set_heights(new)
            changed0 |= k == 0
    if n or n_on:
        log('the racing line rides objects: %d cross-sections on their floors, %d on their surfaces as drawn (up to %.1f)' % (n, n_on, top))
    if n_br:
        log('the racing line rides drawbridges: %d cross-sections on their decks (as raised)' % n_br)
    return changed0, bool(n or n_on or n_br)


def split_heights(project, specs, TT):
    """The racing line's splits (split_specs): each one's heights, as a racing line drawn by hand (route_heights): the
    highest surface up to ROUTE_ABOVE over its own height, else its own height. {spec index: [heights]}."""
    net, tr = ground_functions(project, specs, TT)
    ground = ground_mesh_height(tr, TT)
    out = {}
    for k, a in enumerate(net.all_roads):
        if getattr(a, 'split', None) is None:
            continue
        hs = []
        for c in a.c:
            cand = [h for b, j, kind, h in net.surface(c[0], c[2], 0.0) if b is not a]
            g = ground(c[0], c[2])
            under = [h for h in cand + ([g] if g is not None else []) if h <= c[1] + ROUTE_ABOVE]
            hs.append(max(under) if under else c[1])
        out[k] = hs
    return out


def play_area(project, net):
    """Off-road tracks: (dist(x, z), margin): the play area (the drivable ground) is where dist, the distance past
    the nearest open road part's verge, is within the margin. None without open parts."""
    import trackworld as Wd
    ofr = net.open_frames()
    if not ofr:
        return None
    lo, hi = PLAY_MARGIN_RANGE
    margin = max(lo, min(hi, float(project.get('play_margin', PLAY_MARGIN))))
    otr = Wd.Track([f for f, _ in ofr])
    otr.pad = [vg for _, vg in ofr]                            # (the distance past the verge's edge)

    def dist(x, z):
        return otr.near(x, z, reach=40.0)[0]
    return dist, margin


def in_play(x, z, r=0.0):
    """True when (x, z), give or take r, is on the play area's drivable ground (_PLAY, set by drive_ground /
    trackpopulate)."""
    return bool(_PLAY) and _PLAY[0](x, z) < _PLAY[1] + r


def ground_mat(project):
    """The open ground's collision material (off-road tracks, drive_ground): the project's "ground_surface" (SURFACES),
    else its ground look's "ground_mat" (themes.json: the ground texture's own, as the stock collision has it: snow,
    stone), else that look's verge material (GRASS: slower)."""
    if project.get('ground_surface') in SURFACES:
        return SURFACES[project['ground_surface']]
    th = themes()
    L = (th.get(project.get('ground_look') or project.get('look') or 'suburbs') or th['suburbs'])['look']
    return int(L.get('ground_mat', L['mat'][1]))


def drive_ground(project, net, TT, log, mat_of=None):
    """Off-road tracks: beside open road parts (trackroads open edges) the ground is drivable. The terrain's quads
    within the play margin of an open part go into the collision (the verge's material: off the road is slower) and
    the play area's edge is an invisible wall along the contour where that distance reaches the margin (marching
    squares), left out where a road, verge or room crosses it (their own walls close the gap). Sets trackworld.OPEN
    and testtrack.GROUND_DRIVE (None without open parts)."""
    global _PLAY
    import trackworld as Wd
    import trackroads as TR
    fr_all, _, owner = net.frames_all()
    flags = [bool(getattr(a, 'sec_open', None) and a.sec_open(i)) for a, i in owner]
    Wd.OPEN = (lambda g: flags[g] if 0 <= g < len(flags) else False) if any(flags) else None
    TT.GROUND_DRIVE = None
    if Wd.CELLS is not None:
        return placed_ground(project, net, TT, log, mat_of)
    _PLAY = play_area(project, net)
    if not _PLAY:
        return set()
    ofr = net.open_frames()
    style, etex, euv = edge_look(project)
    dist, margin = _PLAY
    otr = Wd.Track([f for f, _ in ofr])
    otr.pad = [vg for _, vg in ofr]
    gm = ground_mat(project)

    def make(tiles, tr):
        floors = []
        for tile in tiles:
            for q, _, _ in tile:
                cx, cz = sum(p[0] for p in q) / 4, sum(p[2] for p in q) / 4
                if dist(cx, cz) <= margin + Wd.CELL * 0.75:
                    m = mat_of(q) if mat_of else None
                    if m is None and gm != TT.MAT_GRASS:
                        m = gm                                # (the ground's own material; GRASS: plain quads)
                    floors.append((q, m) if m is not None else q)
        # the edge: the contour dist = margin on an EDGE_STEP grid round the open parts
        xs, zs = [f[0][0] for f, _ in ofr], [f[0][2] for f, _ in ofr]
        reach = margin + max(otr.pad) + 2 * EDGE_STEP
        x0, z0 = math.floor((min(xs) - reach) / EDGE_STEP) * EDGE_STEP, math.floor((min(zs) - reach) / EDGE_STEP) * EDGE_STEP
        nx, nz = int((max(xs) + reach - x0) / EDGE_STEP) + 1, int((max(zs) + reach - z0) / EDGE_STEP) + 1
        F = {}
        for i in range(nx + 1):
            for j in range(nz + 1):
                F[i, j] = dist(x0 + i * EDGE_STEP, z0 + j * EDGE_STEP) - margin

        def cross(a, b):
            (ia, ja), (ib, jb) = a, b
            fa, fb = F[a], F[b]
            t = fa / (fa - fb)
            return (x0 + (ia + (ib - ia) * t) * EDGE_STEP, z0 + (ja + (jb - ja) * t) * EDGE_STEP)
        segs = []
        for i in range(nx):
            for j in range(nz):
                c = [(i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)]
                pts = [cross(c[k], c[(k + 1) % 4]) for k in range(4) if (F[c[k]] < 0) != (F[c[(k + 1) % 4]] < 0)]
                if len(pts) == 2:
                    segs.append((pts[0], pts[1]))
                elif len(pts) == 4:                           # a saddle: pair by the middle's sign
                    mid = sum(F[k] for k in c) / 4
                    inside0 = F[c[0]] < 0
                    if (mid < 0) == inside0:
                        segs += [(pts[0], pts[1]), (pts[2], pts[3])]
                    else:
                        segs += [(pts[0], pts[3]), (pts[1], pts[2])]
        walls, shown = [], []
        for (ax, az), (bx, bz) in (segs if style != 'none' else ()):
            mx, mz = (ax + bx) / 2, (az + bz) / 2
            if any(net.surface(px, pz) for px, pz in ((mx, mz), (ax, az), (bx, bz))):
                continue                                      # (a road / verge / room crosses the edge here)
            ln = math.hypot(bx - ax, bz - az)
            if ln < 0.05:
                continue
            shown.append(((ax, az), (bx, bz)))
            nx_, nz_ = -(bz - az) / ln, (bx - ax) / ln
            inward = (nx_, 0.0, nz_) if dist(mx + nx_ * 2, mz + nz_ * 2) < dist(mx - nx_ * 2, mz - nz_ * 2) else (-nx_, 0.0, -nz_)
            ya = Wd.height(tr, ax, az, TT.VERGE, TT.VERGE_RISE)[0]
            yb = Wd.height(tr, bx, bz, TT.VERGE, TT.VERGE_RISE)[0]
            q = ((ax, ya - 2.0, az), (bx, yb - 2.0, bz), (bx, yb + EDGE_H, bz), (ax, ya + EDGE_H, az))
            walls.append(TR._facing(q, ((0, 1), (1, 1), (1, 0), (0, 0)), inward)[0])
        log('drivable ground: %d quads within %.0f of the open roads (%s); the edge: %s'
            % (len(floors), margin, MAT_NAMES.get(gm, str(gm)), '%d wall pieces (invisible)' % len(walls) if style != 'none' else 'none'))
        if style not in ('invisible', 'none'):
            def out_of(x, z):                                  # (away from the open roads: the distance's gradient)
                gx, gz = dist(x + 1.0, z) - dist(x - 1.0, z), dist(x, z + 1.0) - dist(x, z - 1.0)
                gl = math.hypot(gx, gz) or 1.0
                return gx / gl, gz / gl
            quads = edge_geometry(style, shown, out_of, lambda x, z: Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0])
            ms = edge_model(quads, etex.split(':')[-1], euv)
            TT.MODELS = tuple(TT.MODELS) + tuple(ms)
            log('the edge: %s (%s), %d quads in %d atomic(s)' % (style, etex, len(quads), len(ms)))
        return floors, walls, back

    def back(road_walls):
        """A wall facing out WALL_GAP behind each road / room / end wall whose middle is in the play area (walls have
        one face, towards the road: a racer on the ground drove through from behind), reaching 3 lower."""
        out = []
        skip = getattr(TT, 'NO_BACK', ())                     # (invisible walls: closed boxes)
        for q in road_walls:
            if id(q) in skip:
                continue
            mx, mz = sum(p[0] for p in q) / len(q), sum(p[2] for p in q) / len(q)
            if dist(mx, mz) > margin + Wd.CELL:
                continue
            nn = TR._normal(q)
            ln = math.hypot(nn[0], nn[2])
            if ln < 1e-6 or abs(nn[1]) > 0.5 * math.sqrt(nn[0] ** 2 + nn[1] ** 2 + nn[2] ** 2):
                continue                                      # (a ceiling)
            ox, oz = -nn[0] / ln * TR.WALL_GAP, -nn[2] / ln * TR.WALL_GAP
            lo = min(p[1] for p in q)
            pts = [(p[0] + ox, p[1] - 3.0 if p[1] - lo < 0.5 else p[1], p[2] + oz) for p in q]
            out.append(tuple(pts[::-1]))
        log('walls with a back (the ground beside them is driven on): %d' % len(out))
        return out
    TT.GROUND_DRIVE = make
    return {etex.split(':')[-1]} if etex and not etex.split(':')[-1].startswith('tt_') else set()


def placed_ground(project, net, TT, log, mat_of=None):
    """Ground placed by hand (trackworld.CELLS): every placed quad is driven on (its material as drive_ground's);
    the edge, unless "edge_style" is "none", is a wall along the placed ground's outline (left out where a road,
    verge or room crosses it), invisible or seen as a fence or rocks; road walls standing on it get a back."""
    global _PLAY
    import trackworld as Wd
    import trackroads as TR
    if not Wd.CELLS:
        _PLAY = None
        return set()
    C = Wd.CELL
    _PLAY = None                                          # (auto populate: on the placed ground, not off it)
    style, etex, euv = edge_look(project)
    marks = edge_marks(project)                           # (walls put by hand: the Edges mode)
    gm = ground_mat(project)
    back_cells = set(_BACK)                               # backdrop: seen, not driven on (no floor)
    driven = (Wd.CELLS - back_cells) if back_cells else Wd.CELLS

    def make(tiles, tr):
        floors = []
        for tile in tiles:
            for q, _, _ in tile:
                if back_cells and (round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C)) in back_cells:
                    continue
                m = mat_of(q) if mat_of else None
                if m is None and gm != TT.MAT_GRASS:
                    m = gm
                if Wd.BORDER_CUT:                                # (a cut cell, "ground_border" smooth: its cut corner left out)
                    c = (round(min(p[0] for p in q) / C), round(min(p[2] for p in q) / C))
                    if c in Wd.BORDER_CUT:
                        g = Wd.BORDER_CUT[c]
                        q = tuple(p for p in q if (abs(p[0] / C - round(p[0] / C)) < 1e-6 and abs(p[2] / C - round(p[2] / C)) < 1e-6
                                                   and (round(p[0] / C), round(p[2] / C)) != g))
                floors.append((q, m) if m is not None else q)
        ncell = len(floors)
        if Wd.BORDER_CUT:
            log('placed ground: smooth border, %d corner cells cut along their diagonal' % len(Wd.BORDER_CUT))
        mv = Wd.JOIN_MOVE
        apart = {(i - a, j - b) for i, j in mv for a in (0, 1) for b in (0, 1)} if mv else ()
        if Wd.COARSE_MERGED:                              # (ground groups: a block drawn as one quad stays as it is)
            apart = set(apart) | set(Wd.COARSE_MERGED)
            log('ground groups: %d blocks one quad each (%s)' % (len(Wd.COARSE_MERGED), ', '.join(
                '%d of %g' % (n, k * C) for k, n in sorted(__import__('collections').Counter(Wd.COARSE_MERGED.values()).items()))))
        floors, joined, rects = merge_flat(floors, C, apart=apart) if MERGE_FLAT else (floors, 0, 0)
        if mv:                                            # joined to the roads: their corners on the roads' edges
            moved = []
            for f in floors:
                q, m = (f[0], f[1]) if len(f) == 2 else (f, None)
                q2 = tuple(Wd.join_move(p) for p in q)
                # (a corner moved: two triangles - the collision wants convex floors in their own plane)
                parts = [tuple(q2[k] for k in tri) for tri in Wd.join_tris(q2)] if len(q2) == 4 and q2 != tuple(q) else [q2]
                moved += [(p_, m) if m is not None else p_ for p_ in parts]
            floors = moved
            log('placed ground joined to the roads: %d corners moved onto a road\'s edge' % len(mv))
        if rects:
            log('placed ground: %d level cells joined into %d rectangles (the collision: %d floor polygons, not %d)'
                % (joined, rects, len(floors), ncell))
        walls, shown, outw = [], [], {}
        # the edge: along the driven ground's outline; where backdrop ground lies beyond it, a wall whatever the
        # edge style is (with "none" an invisible one: racers do not fall through ground they can see)
        SIDES = ((0, -1), (1, 0), (0, 1), (-1, 0))           # (a cell's sides round it: from corner k to corner k + 1)
        CRN = ((0, 0), (1, 0), (1, 1), (0, 1))
        shown_m = {}                                      # (walls put by hand, seen: (style, h, depth) -> pieces)
        for i, j in (sorted(driven) if style != 'none' or back_cells or marks else ()):
            cut = Wd.BORDER_CUT.get((i, j))                          # (smooth border: the cut corner's two sides are one diagonal)
            m = CRN.index((cut[0] - i, cut[1] - j)) if cut else -1
            for s, (di, dj) in enumerate(SIDES):
                if (i + di, j + dj) in driven:
                    continue
                mark = marks.get((i, j, s))
                if style == 'none' and mark is None and (i + di, j + dj) not in back_cells:
                    continue
                if s == m:
                    continue                                  # (the side from the cut corner: in the diagonal)
                a = ((i + CRN[s][0]) * C, (j + CRN[s][1]) * C)
                e = (s + 2) % 4 if (s + 1) % 4 == m else (s + 1) % 4
                b = ((i + CRN[e][0]) * C, (j + CRN[e][1]) * C)
                if (s + 1) % 4 == m:
                    di, dj = di + SIDES[m][0], dj + SIDES[m][1]
                mx, mz = (a[0] + b[0]) / 2, (a[1] + b[1]) / 2
                if any(net.surface(px, pz) for px, pz in ((mx, mz), a, b)):
                    continue                                  # (a road / verge / room crosses the edge here)
                if mark is None:
                    shown.append((a, b))
                elif mark[0] != 'invisible':
                    shown_m.setdefault((mark[0], mark[1], mark[3]), []).append((a, b))
                for p in (a, b):
                    k = (round(p[0], 3), round(p[1], 3))
                    o = outw.get(k, (0.0, 0.0))
                    outw[k] = (o[0] + di, o[1] + dj)
                dep = Wd.COARSE_DEP or {}                     # (ground groups: their corners' heights)
                ka, kb = (round(a[0] / C), round(a[1] / C)), (round(b[0] / C), round(b[1] / C))
                ya = dep[ka] if ka in dep else Wd.height(tr, a[0], a[1], TT.VERGE, TT.VERGE_RISE)[0]
                yb = dep[kb] if kb in dep else Wd.height(tr, b[0], b[1], TT.VERGE, TT.VERGE_RISE)[0]
                wh, wd = EDGE_H, 2.0
                if mark is not None:                          # (its own: how high it stops racers, how far down it goes;
                    wh, wd = mark[2], max(2.0, mark[3])       #  before backdrop ground always a wall)
                    if (i + di, j + dj) in back_cells:
                        wh = max(wh, EDGE_H)
                if wh > 0:
                    q = ((a[0], ya - wd, a[1]), (b[0], yb - wd, b[1]), (b[0], yb + wh, b[1]), (a[0], ya + wh, a[1]))
                    walls.append(TR._facing(q, ((0, 1), (1, 1), (1, 0), (0, 0)), (-float(di), 0.0, -float(dj)))[0])
        if marks:
            log('walls put on the ground\'s edge: %d of %d marked pieces on its outline (%s)' % (
                sum(len(v) for v in shown_m.values()), len(marks),
                ', '.join('%s %g high' % (k[0], k[1]) for k in sorted(shown_m)) or 'invisible only'))
        log('placed ground: %d quads driven on (%s); the edge: %s' % (len(floors), MAT_NAMES.get(gm, str(gm)),
                                                                    '%d wall pieces (%s)' % (len(walls), style) if style != 'none' else
                                                                    'none, but %d wall pieces put by hand or before backdrop ground' % len(walls) if walls else 'none'))
        if style not in ('invisible', 'none') and shown:
            def out_of(x, z):
                o = outw.get((round(x, 3), round(z, 3)), (1.0, 0.0))
                ln = math.hypot(*o) or 1.0
                return o[0] / ln, o[1] / ln
            quads = edge_geometry(style, shown, out_of, lambda x, z: Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0])
            ms = edge_model(quads, etex.split(':')[-1], euv)
            TT.MODELS = tuple(TT.MODELS) + tuple(ms)
            log('the edge: %s (%s), %d quads in %d atomic(s)' % (style, etex, len(quads), len(ms)))
        if shown_m:
            def out_of(x, z):
                o = outw.get((round(x, 3), round(z, 3)), (1.0, 0.0))
                ln = math.hypot(*o) or 1.0
                return o[0] / ln, o[1] / ln
            by_tex = {}
            for (mst, mh, mdp), segs in sorted(shown_m.items()):
                by_tex.setdefault(mst, []).extend(edge_geometry(mst, segs, out_of, lambda x, z: Wd.height(tr, x, z, TT.VERGE, TT.VERGE_RISE)[0],
                                                                h=mh, depth=mdp))
            for mst, quads in sorted(by_tex.items()):
                mtex, muv = edge_tex(project, mst)
                ms = edge_model(quads, mtex.split(':')[-1], muv)
                TT.MODELS = tuple(TT.MODELS) + tuple(ms)
                log('the edge put by hand: %s (%s), %d quads in %d atomic(s)' % (mst, mtex, len(quads), len(ms)))
        return floors, walls, back

    def back(road_walls):
        """drive_ground's back walls, for road walls whose middle is on placed ground."""
        out = []
        skip = getattr(TT, 'NO_BACK', ())                     # (invisible walls: closed boxes)
        for q in road_walls:
            if id(q) in skip:
                continue
            mx, mz = sum(p[0] for p in q) / len(q), sum(p[2] for p in q) / len(q)
            if (math.floor(mx / C), math.floor(mz / C)) not in driven:
                continue
            nn = TR._normal(q)
            ln = math.hypot(nn[0], nn[2])
            if ln < 1e-6 or abs(nn[1]) > 0.5 * math.sqrt(nn[0] ** 2 + nn[1] ** 2 + nn[2] ** 2):
                continue
            ox, oz = -nn[0] / ln * TR.WALL_GAP, -nn[2] / ln * TR.WALL_GAP
            lo = min(p[1] for p in q)
            pts = [(p[0] + ox, p[1] - 3.0 if p[1] - lo < 0.5 else p[1], p[2] + oz) for p in q]
            out.append(tuple(pts[::-1]))
        log('walls with a back (the ground beside them is driven on): %d' % len(out))
        return out
    TT.GROUND_DRIVE = make
    need = {etex} if etex else set()
    need |= {edge_tex(project, k)[0] for k in {m[0] for m in marks.values()} if k != 'invisible'}
    return {t.split(':')[-1] for t in need if not t.split(':')[-1].startswith('tt_')}


_NET = None
_PLAY = None                 # off-road: play_area()'s (dist, margin) for this track, or None


# ---------------------------------------------------------------- sky, light, fog and music
MUSIC_STREAMS = ('stream01_swamp.fsb', 'stream02_forest.fsb', 'stream03_haunted.fsb', 'stream04_suburbs.fsb',
                 'stream05_downtown.fsb', 'stream06_fionascastle.fsb', 'stream07_mountainpass.fsb',
                 'stream08_dragonscastle.fsb', 'stream09_dragonslair.fsb', 'stream10_farmlands.fsb',
                 'stream11_factoryext.fsb', 'stream12_factoryint.fsb', 'stream_swamparena.fsb', 'stream_ffaarena.fsb',
                 'stream_factory.fsb', 'stream_dragonscastlearena.fsb')   # project "music" (the level descriptor)
DEFAULT_MUSIC = 'stream04_suburbs.fsb'
# project "atmosphere": EntityLevel fields (vectors as the game stores them: colours [w, r, g, b], sun_dir [x, y, z])
MOOD_FIELDS = (('fog', 'TSEVec4', 'm_v4FogColourRGB'), ('fog_start', 'fp32', 'm_fFogStart'), ('fog_end', 'fp32', 'm_fFogEnd'),
               ('far_clip', 'fp32', 'm_fFarClip'), ('ambient', 'TSEVec4', 'm_v4AmbientColour'),
               ('sun_colour', 'TSEVec4', 'm_v4DirectionalColour'), ('sun_dir', 'TSEVec4', 'm_v4Direction'),
               ('glow', 'fp32', 'm_fGlowAmount'))
TEMPLATE_SKY = 'skies|R04_SuburbsSky.trm'   # EntityLevel's default sky (common/globals/template.txt): Suburbs' level has no line
BAKE_RATIO = (0.4, 2.0)      # the bake's ambient / sun colours follow the level's light as a ratio to Suburbs', within these


def level_mood(game, level):
    """A stock race level's sky and light (its EntityLevel): {'sky': model name or None, and MOOD_FIELDS' keys}."""
    t = game.get(level_paths(level)['ent']).decode('latin1')
    m = re.search(r'EntityLevel\s+\S+\s*\{.*?\n\t\}', t, re.S)
    blk = m.group(0) if m else ''
    out = {}
    for key, kind, f in MOOD_FIELDS:
        m = re.search(r'%s %s = ([-\d. ]+)' % (kind, f), blk)
        if m:
            v = [float(x) for x in m.group(1).split()]
            out[key] = v[:3] if key == 'sun_dir' else v if kind == 'TSEVec4' else v[0]
    m = re.search(r'text m_szSkyGraphicsModelName = "([^"]*)"', blk)
    out['sky'] = m.group(1) if m else TEMPLATE_SKY if level == SUBURBS else None
    return out


# ---------------------------------------------------------------- world sound bank
# A level loads one world bank (descriptor m_szLevelBankName, gcn/audio/<language>/): its breakables' smash sounds,
# its creatures', its animations' and ambient emitters' and the start countdown. Sounds are found by sample name.
DESC_LIST = 'common/globals/template_staticleveldescriptorlist.txt'
_BANKS = {}


def stock_banks(game):
    """[(level, descriptor bank name, {language: [sample names]})] of the stock race levels, Suburbs first."""
    if 'banks' not in _BANKS:
        import giantgingy_assets as GA
        desc = game.get(DESC_LIST).decode('latin1')
        out = []
        for lv in (SUBURBS,) + tuple(x for x in RACE_LEVELS if x != SUBURBS):
            m = re.search(r'm_szName\s*=\s*"%s"(.*?)\}' % re.escape(lv), desc, re.S | re.I)
            b = m and re.search(r'm_szLevelBankName\s*=\s*"([^"]+)"', m.group(1))
            if not b:
                continue
            names = {}
            for lang in C.LANGS:
                p = 'gcn/audio/%s/%s' % (lang, b.group(1).lower())
                names[lang] = [n for n, _, _ in GA.fsb_samples(game.get(p))] if game.has(p) else []
            out.append((lv, b.group(1), names))
        _BANKS['banks'] = out
    return _BANKS['banks']


def class_samples(game):
    """{entity class: sample names its template names (with what it EXTENDS, its EntityStatic<name> template's, and for
    the patrollers - troll (FallenHero), knight, peasant - their type's part of EntityStaticPatrollerDefaults)}
    (common/globals/template*.txt)."""
    if 'classes' not in _BANKS:
        own, ext, text = {}, {}, {}
        for p in ('common/globals/template.txt', 'common/globals/template_pickups.txt'):
            if not game.has(p):
                continue
            t = game.get(p).decode('latin1')
            parts = re.split(r'^TEMPLATE\s+', t, flags=re.M)[1:]
            for part in parts:
                head = part.split('\n', 1)[0].split()
                if not head:
                    continue
                own[head[0]] = set(re.findall(r'"(\w+\.wav)"', part, re.I))
                text[head[0]] = part
                if len(head) > 2 and head[1] == 'EXTENDS':
                    ext[head[0]] = head[2]
        res = {}
        for c in own:
            s, k, seen = set(), c, set()
            while k in own and k not in seen:
                seen.add(k)
                s |= own[k]
                k = ext.get(k)
            res[c] = s
        for c in list(res):
            if c.startswith('Entity') and 'EntityStatic' + c[6:] in res:
                res[c] = res[c] | res['EntityStatic' + c[6:]]
        for kind, body in re.findall(r'EntityStaticPatroller\s*//\s*(\w+),\s*type\s*==\s*\d+\s*\{(.*?)\}',
                                     text.get('EntityStaticPatrollerDefaults', ''), re.S):
            res['Entity' + kind] = res.get('Entity' + kind, set()) | set(re.findall(r'"(\w+\.wav)"', body, re.I))
        _BANKS['classes'] = res
    return _BANKS['classes']


def needed_samples(game, ent):
    """The world-bank sample names a level's entity file plays: named in it, or by its entities' class templates;
    only those some stock world bank holds (the others are in the always loaded banks)."""
    names = {n for n in re.findall(r'"(\w+\.wav)"', ent, re.I)}
    cls = class_samples(game)
    for c in set(re.findall(r'^\s*(Entity\w+)\s+\S', ent, re.M)):
        names |= cls.get(c, set())
    have = {n.lower() for _, _, nm in stock_banks(game) for n in nm['english']}
    return sorted(n for n in names if n.lower() in have)


def world_bank(game, ent, prefer, level_name, log):
    """The level descriptor's world bank for a track whose entity file is `ent`: the first stock bank (Suburbs', then
    `prefer`'s - the look's level -, then the others) that holds every sample it plays in every language; else a bank
    of its own, composed from the stock banks when the pack is installed (fsb_compose recipe). (bank name, its files
    entry or None)."""
    need = needed_samples(game, ent)
    banks = stock_banks(game)
    order = sorted(banks, key=lambda b: (b[0] != SUBURBS, b[0] != prefer))
    low = [(lv, name, {lang: {n.lower(): n for n in nm} for lang, nm in names.items()}) for lv, name, names in order]
    for lv, name, by in low:
        if all(n.lower() in by[lang] for n in need for lang in C.LANGS):
            log('world sounds: %s (%d samples played)' % (name, len(need)))
            return name, None
    # a bank of its own: each sample from the first bank that has it in every language, in that bank's order
    pick, missing = {}, []
    for n in need:
        for lv, name, by in low:
            if all(n.lower() in by[lang] for lang in C.LANGS):
                pick.setdefault(name, []).append(by['english'][n.lower()])
                break
        else:
            missing.append(n)
    samples = []
    for lv, name, names in order:
        if name in pick:
            want = set(pick[name])
            ordered = []
            for n in names['english']:
                if n in want and n not in ordered:
                    ordered.append(n)
            samples.append({'bank': 'gcn/audio/{lang}/' + name.lower(), 'names': ordered})
    own = 'world%ssfx.fsb' % re.sub(r'[^a-z0-9]', '', level_name.lower())
    log('world sounds: a bank of its own, %s: %d samples from %s%s' % (
        own, len(need) - len(missing), ', '.join('%s (%d)' % (s['bank'].split('/')[-1], len(s['names'])) for s in samples),
        ('; not found in every language: ' + ', '.join(missing)) if missing else ''))
    return own, {'derive': 'fsb_compose', 'samples': samples,
                 'template': 'gcn/audio/{lang}/' + banks[0][1].lower()}


def sky_levels(game):
    """The stock race levels with a sky of their own: [(level, sky model name)]."""
    return [(lv, mo['sky']) for lv in RACE_LEVELS for mo in (level_mood(game, lv),) if mo['sky']]


def sky_textures(game, sky):
    """The texture names a skies|<name>.trm draws with."""
    import trmclips as TM
    import trm2gltf as TG
    p = 'gcn/skies/%s' % sky.split('|')[-1].lower()
    names = set()
    if game.has(p):
        try:
            for ai, tbone, mesh, sk, tex in TG.model_meshes(TM.Trm(game.get(p))):
                names |= {n for n in (mesh.get('texs') or [tex]) if n}
        except Exception:
            pass
    return names


def mood(project, game):
    """The project's sky, light and fog: (values {MOOD_FIELDS keys + 'sky'} to write, the level the sky comes from or
    None). "sky": a stock race level (its sky); "atmosphere": {"like": a stock race level (all its values), and any of
    MOOD_FIELDS' keys over them}. Nothing given: the level entity stays as testtrack makes it (Suburbs')."""
    at = project.get('atmosphere') or {}
    vals = {}
    like = at.get('like')
    if like in RACE_LEVELS:
        vals = level_mood(game, like)
        if not vals.get('sky'):
            vals.pop('sky', None)
    for key, kind, f in MOOD_FIELDS:
        if key in at:
            v = at[key]
            vals[key] = [float(x) for x in v][:3 if key == 'sun_dir' else 4] if kind == 'TSEVec4' else float(v)
    src = None
    sky = project.get('sky')
    if sky in RACE_LEVELS:
        s = level_mood(game, sky)['sky']
        if s:
            vals['sky'], src = s, sky
    elif 'sky' in vals:
        src = like
    return vals, src


def mood_entity(ent, vals):
    """The level entity with the sky, fog, light and glow `vals` (mood())."""
    i = ent.find(b'EntityLevel |_ENTITIES|LEVEL_LEVEL')
    if i < 0 or not vals:
        return ent
    j = ent.find(b'\n\t}', i)
    blk = ent[i:j].decode('latin1')
    for key, kind, f in MOOD_FIELDS:
        if key not in vals:
            continue
        v = vals[key]
        if kind == 'TSEVec4':
            v = list(v) + [0.0] * (4 - len(v))
            s = ' '.join('%.6f' % x for x in v) + ' '
            blk, n = re.subn(r'(TSEVec4 %s = )[-\d. ]+' % f, lambda m: m.group(1) + s, blk)
        else:
            blk, n = re.subn(r'(fp32 %s = )\S+' % f, lambda m: m.group(1) + '%.6f' % v, blk)
    if vals.get('sky'):
        blk, n = re.subn(r'(text m_szSkyGraphicsModelName = ")[^"]*', lambda m: m.group(1) + vals['sky'], blk)
        if not n:                                            # (the template's default: add the line)
            nl = '\r\n' if '\r\n' in blk else '\n'
            blk, n = re.subn(r'(fp32 m_fNearClip = \S+)', lambda m: m.group(1) + nl + '\t\ttext m_szSkyGraphicsModelName = "%s"' % vals['sky'], blk)
            if not n:
                blk = blk.rstrip('\r\n') + nl + '\t\ttext m_szSkyGraphicsModelName = "%s"' % vals['sky']
    return ent[:i] + blk.encode('latin1') + ent[j:]


_BAKE0 = None


def mood_bake(vals, game):
    """trackbake's sun and colours for the level's light (vals: mood()): the sun from its direction, the ambient and
    sun colours scaled by its colours' ratio to Suburbs' (BAKE_RATIO). Back to the stock bake without them."""
    global _BAKE0
    import trackbake as TBK
    if _BAKE0 is None:
        _BAKE0 = (TBK.SUN, TBK.AMBIENT, TBK.SUN_COLOUR)
    TBK.SUN, TBK.AMBIENT, TBK.SUN_COLOUR = _BAKE0
    if not any(k in vals for k in ('ambient', 'sun_colour', 'sun_dir')):
        return
    base = level_mood(game, SUBURBS)
    if 'sun_dir' in vals:
        d = vals['sun_dir'][:3]
        ln = math.sqrt(sum(c * c for c in d))
        if ln > 1e-6 and d[1] > 0.05:
            TBK.SUN = (-d[0] / ln, d[1] / ln, d[2] / ln)     # (entity vectors are X-mirrored; the bake works in track space)

    def scaled(stock, key):
        if key not in vals:
            return stock
        lo, hi = BAKE_RATIO
        return tuple(stock[k] * max(lo, min(hi, vals[key][k + 1] / max(0.01, base[key][k + 1]))) for k in range(3))
    TBK.AMBIENT = scaled(_BAKE0[1], 'ambient')
    TBK.SUN_COLOUR = scaled(_BAKE0[2], 'sun_colour')


def mood_uvanim(game, src, texs, have):
    """The sky's scrolling textures (lava under Dragon's Castle's and Dragon's Lair's skies): its level's .uvanim lines
    for them, but those the track already has."""
    if not src:
        return []
    out = []
    for ln in game.get(level_paths(src)['uvanim']).decode('latin1').splitlines():
        p = ln.split()
        if p and not ln.lstrip().startswith('//') and p[0] in texs and p[0] not in have:
            out.append(ln.rstrip())
    return out


def deco_filters(TT):
    """trackdeco's automatic houses and roadside props kept off the other roads / rooms, shared walls, narrowed
    road edges and tunnels (the network: _NET; testtrack.ROAD_AT / VERGE_AT: the race route's widths); houses and
    trackworld's scattered plants also off the play area's drivable ground (_PLAY; roadside breakables stay)."""
    import trackdeco as D
    if not getattr(D, '_snc_prop_filter', False):
        orig = D.prop_spots
        orig_houses = D.houses

        def prop_spots(fr, road, verge, rise, *a, **k):
            keep = []
            for p in orig(fr, road, verge, rise, *a, **k):
                # its own part: the nearest section in 3D (a bridge's prop is not the road's beneath)
                i = min(range(len(fr)), key=lambda s: (p[1] - fr[s][0][0]) ** 2 + (p[3] - fr[s][0][2]) ** 2 +
                        (p[2] - fr[s][0][1]) ** 2)
                d = math.hypot(p[1] - fr[i][0][0], p[3] - fr[i][0][2])
                side = 0 if (p[1] - fr[i][0][0]) * fr[i][1][0] + (p[3] - fr[i][0][2]) * fr[i][1][2] >= 0 else 1
                if TT.VERGE_AT and d > TT.VERGE_AT[i][side] - 1.0:                         # past a shared wall
                    continue
                if TT.ROAD_AT and d < TT.ROAD_AT[i][side] + 1.0:                           # on a narrowed road's edge
                    continue
                if _NET and _NET.inside_any(p[1], p[3], 1.0, skip_race=True):              # on another road
                    continue
                if _NET and any(_NET.race.tunnel[k % _NET.race.segs] for k in range(i - 3, i + 4)):   # in a tunnel
                    continue
                keep.append(p)
            return keep

        def houses(fr, road, verge, rise, *a, **k):
            return [h for h in orig_houses(fr, road, verge, rise, *a, **k)
                    if not (_NET and any(_NET.inside_any(q[0], q[2], 6.0, skip_race=True) for w in h[1] for q in w))
                    and not any(in_play(q[0], q[2], 4.0) for w in h[1] for q in w)]     # (not on the drivable ground)
        D.prop_spots = prop_spots
        D.houses = houses
        D._snc_prop_filter = True
    import trackworld as Wd
    if not getattr(Wd, '_snc_play_filter', False):
        orig_scatter = Wd.scatter

        def scatter(*a, keep=None, **k):
            """trackworld.scatter's trees and plants, none on the play area's drivable ground (they have no
            collision: racers would drive through them)."""
            def keep2(x, z, r):
                return not in_play(x, z, r + 2.0) and (keep is None or keep(x, z, r))
            return orig_scatter(*a, keep=keep2, **k)
        Wd.scatter = scatter
        Wd._snc_play_filter = True


# The budget meter's limits and the game's memory use, measured 2026-12-03 in the port (a guest RAM dump in a quick
# race, trial/editor/heaps.py + budget_fit.py: 3 stock tracks and 6 packs, fitted by least squares; largest misses
# Physics 73 KB, Level 21 KB, Graphics 110 KB). With a mod installed the port gives the game 48 MB: the Physics and
# Level heaps are 4 MB (registry.c), Graphics the rest.
BUDGET_HEAPS = {'physics': 4 << 20, 'level': 4 << 20, 'graphics': 35365888}
BUDGET_VIS_INDEX = 65536          # the visibility grid's u16 starts
BUDGET_PATH = 256                 # racing-line node / section numbers are stored in 8 bits


def level_budget(files):
    """The editor's budget meter (LEVEL_EDITOR_PLAN 4.15): sizes and counts of a level's files as the game loads them
    ({'wcol': bytes, 'trm': ..., 'tex': ..., 'ent': ..., 'path': ...}, the packs' entries resolved), the heap use they
    give (the measured model above) and the limits."""
    import struct
    import trmclips as TM
    out = {}
    w = files.get('wcol')
    if w:
        out['wcol_bytes'] = len(w)
        out['polygons'] = struct.unpack_from('<I', w, 12)[0]
        out['collision_vertices'] = struct.unpack_from('<I', w, 8)[0]
    t = files.get('trm')
    if t:
        out['trm_bytes'] = len(t)
        try:                                                # the visibility grid's index list (u16 starts)
            m = TM.Trm(bytes(t))
            ninst, nb = m.counts[3], m.counts[5]
            nrec = struct.unpack_from('>H', t, 0x28)[0]
            vis = 0x98 + 8 * ninst + 2 * nb + 64 * nb + 84 * nrec
            cells = struct.unpack_from('>512H', t, vis + 20)
            out['vis_index'] = max(cells[2 * k] + cells[2 * k + 1] for k in range(256))
            out['instances'] = ninst
        except Exception as e:                              # (a model this reader does not know)
            out['vis_error'] = str(e)
    if files.get('tex'):
        out['tex_bytes'] = len(files['tex'])
    e = files.get('ent')
    if e:
        out['ent_bytes'] = len(e)
        out['entities'] = len(re.findall(rb'^\t(Entity\w+) \|', e, re.M))
        out['dynamic_objects'] = len(re.findall(rb'^\tEntityDynamicObject \|', e, re.M))
        out['destructibles'] = len(re.findall(rb'^\tEntitySimpleDestructible \|', e, re.M))
    p = files.get('path')
    if p:
        out['path_sections'], out['path_nodes'] = struct.unpack_from('<2I', p, 0)
    if w and e:                                             # Physics: the collision (+ its runtime lists), physics bodies
        out['physics_use'] = int(815513 + 1.1531 * len(w) + 4651 * out['dynamic_objects'] + 300 * out['destructibles'])
    if e:                                                   # Level: the entities
        out['level_use'] = int(1370750 + 1.4637 * len(e))
    if t and files.get('tex'):                              # Graphics: the level model and its textures (+ the rest)
        out['graphics_use'] = int(11241689 + 1.1725 * (len(t) + len(files['tex'])))
    out['limits'] = dict(BUDGET_HEAPS, vis_index=BUDGET_VIS_INDEX, path=BUDGET_PATH)
    return out


def _ent_frame(block):
    """(position, rows) of an .ent block's own Transform in game space (the file stores X negated); rows[r] = local
    axis r (x, y, z), each [x, y, z]."""
    m = re.search(r'Transform\s*\{\s*([^}]*)\}', block)
    v = [float(x) for x in m.group(1).split()]
    F = [-1.0, 1.0, 1.0]
    rows = [[v[4 * r + c] * F[c] * F[r] for c in range(3)] for r in range(3)]
    return [-v[12], v[13], v[14]], rows


def _lap_loop(p):
    """The racing line's lap: (points [[x, y, z]], problems [(text, [x, y, z])]). A link = its start node, the nodes'
    'next' chain, then the target section; the lap is the shortest way from section 0 round back to it. Problems:
    a link to a section or node that does not exist, a section with no way on, sections the lap cannot reach or
    that cannot get back to it."""
    import heapq
    import pathfile
    pa = pathfile.Path(bytes(p))
    nodes, secs = pa.nodes, pa.sections
    probs, edges = [], {}
    for s, (pos, links, pad) in enumerate(secs):
        at = [float(v) for v in pos]
        if not links:
            probs.append(('A racing-line section with no way on: the AI and respawned racers stop there.', at))
        for l in links:
            start, tgt = (l[1] >> 8) & 0xFF, l[1] & 0xFF
            if tgt >= len(secs) or start >= len(nodes):
                probs.append(('A racing-line link to a part that does not exist.', at))
                continue
            pts, i, seen = [], start, set()
            while 0 <= i < len(nodes) and i not in seen:
                seen.add(i)
                pts.append([float(v) for v in nodes[i][:3]])
                i = nodes[i][3]
            pts.append([float(v) for v in secs[tgt][0]])
            ln = sum(math.dist(pts[k], pts[k + 1]) for k in range(len(pts) - 1)) + math.dist(at, pts[0])
            edges.setdefault(s, []).append((tgt, ln, [at] + pts))
    if not secs:
        return [], [('No racing line.', [0.0, 0.0, 0.0])]

    def reach(a, rev):
        g = {}
        for s, es in edges.items():
            for t, _, _ in es:
                (g.setdefault(t, []).append(s)) if rev else (g.setdefault(s, []).append(t))
        seen, st = {a}, [a]
        while st:
            for t in g.get(st.pop(), ()):
                if t not in seen:
                    seen.add(t)
                    st.append(t)
        return seen
    fw, bw = reach(0, False), reach(0, True)
    for s in range(len(secs)):
        if s not in fw or s not in bw:
            probs.append(('This part of the racing line is not on the lap: the race cannot get there, or cannot get '
                          'back from there.', [float(v) for v in secs[s][0]]))
    dist, prev, q, done = {}, {}, [], None                 # the shortest loop 0 -> ... -> 0
    for t, ln, pts in edges.get(0, ()):
        if ln < dist.get(t, 1e18):
            dist[t], prev[t] = ln, (None, pts)
            heapq.heappush(q, (ln, t))
    while q:
        d, s = heapq.heappop(q)
        if d > dist.get(s, 1e18):
            continue
        if s == 0:
            done = True
            break
        for t, ln, pts in edges.get(s, ()):
            if d + ln < dist.get(t, 1e18):
                dist[t], prev[t] = d + ln, (s, pts)
                heapq.heappush(q, (d + ln, t))
    if not done:
        probs.append(('The racing line does not come back round to the start: it is not closed.', [float(v) for v in secs[0][0]]))
        return [], probs
    parts, s = [], 0
    while True:
        a, pts = prev[s]
        parts.append(pts)
        if a is None:
            break
        s = a
    lap = []
    for pts in reversed(parts):
        for q in pts[:-1]:
            if not lap or math.dist(lap[-1], q) > 0.01:    # (a section and its start node: one point)
                lap.append(q)
    return lap, probs


def _resp_segments(p):
    """The Respawn tint's racing line (as the F1 tool reads it from RAM, tool_world.c path_read): the nodes [x, y, z,
    no-respawn 0/1] and the link segments [ax, ay, az, bx, by, bz, node] - each link's start node, the nodes' 'next'
    chain, then its target section; a segment belongs to the node it starts at."""
    import pathfile
    pa = pathfile.Path(bytes(p))
    nodes, secs = pa.nodes, pa.sections
    out_n = [[float(n[0]), float(n[1]), float(n[2]), 1 if (n[7] & 0x8000) else 0] for n in nodes]
    segs = []
    for pos, links, pad in secs:
        for l in links:
            start, tgt = (l[1] >> 8) & 0xFF, l[1] & 0xFF
            if start >= len(nodes) or tgt >= len(secs):
                continue
            chain, i = [], start
            while 0 <= i < len(nodes) and i not in chain:
                chain.append(i)
                i = nodes[i][3]
            for j, k in enumerate(chain):
                a = [float(v) for v in nodes[k][:3]]
                b = [float(v) for v in (nodes[chain[j + 1]][:3] if j + 1 < len(chain) else secs[tgt][0])]
                if a != b:
                    segs.append(a + b + [k])
    return out_n, segs


def level_verify(files):
    """The editor's checks list (LEVEL_EDITOR_PLAN 4.15): the race's pieces as built, in game space, for the editor
    to check against the collision and the roads - the starting grid (its slots and the way it faces), the
    checkpoints in the order the race takes them (each with its trigger box: the area trigger whose Enter triggers
    it), the racing line's lap and its problems, and the boxes that respawn racers (catch planes, pits, lava)."""
    import entfile
    out = {}
    e = files.get('ent')
    if e:
        E = entfile.Ent(bytes(e).decode('latin1'))
        conns = re.findall(r'\|_ENTITIES\|(\S+) EntityAreaTrigger_Output_Enter \|_ENTITIES\|(\S+) (\w+)', E.text())
        boxes = {}
        for cls, name, block in E.entities('EntityAreaTrigger'):
            pos, rows = _ent_frame(block)
            m = re.search(r'm_v4Extent = (\S+) (\S+) (\S+)', block)
            ext = [float(x) for x in m.groups()] if m else [0.0, 0.0, 0.0]
            boxes[name] = {'c': pos, 'ax': rows[0], 'ay': rows[1], 'az': rows[2], 'ext': ext}
        trig = {}
        out['catch'] = []
        for a, b, inp in conns:
            if a in boxes and inp == 'EntityCheckPoint_Input_Trigger':
                trig.setdefault(b, a)
            if a in boxes and inp == 'EntityRespawnPlayer_Input_Respawn':
                out['catch'].append(dict(boxes[a], name=a))
        cps = {}
        for cls, name, block in E.entities('EntityCheckPoint'):
            nx = re.search(r'm_pNextCheckPoint = \|_ENTITIES\|(\S+)', block)
            cps[name] = {'name': name, 'next': nx.group(1) if nx else '',
                         'finish': bool(re.search(r'm_bFinishLine = 1', block)), 'at': _ent_frame(block)[0],
                         'box': boxes.get(trig.get(name)) if trig.get(name) else None}
        lv = E.entities('EntityLevel')
        first = re.search(r'm_pFirstCheckPoint = \|_ENTITIES\|(\S+)', lv[0][2]) if lv else None
        out['first'] = first.group(1) if first else ''
        laps = re.search(r'm_uNumberOfLaps = (\d+)', lv[0][2]) if lv else None
        out['laps'] = int(laps.group(1)) if laps else 0
        chain, n = [], out['first']                         # the race's order: first, its next, ... (once each)
        while n in cps and n not in chain:
            chain.append(n)
            n = cps[n]['next']
        out['chain_closed'] = bool(chain) and n == out['first']
        out['checkpoints'] = [cps[k] for k in chain] + [cps[k] for k in cps if k not in chain]
        out['in_chain'] = len(chain)
        grids = E.entities('EntityStartingGrid')
        if grids:
            block = grids[0][2]
            pos, rows = _ent_frame(block)
            slots = []
            for g in re.finditer(r'm_pGridPos\d\s*\{\s*Transform\s*\{\s*([^}]*)\}', block):
                v = [float(x) for x in g.group(1).split()]
                lx, ly, lz = -v[12], v[13], v[14]           # (the slot's offset, game space: X negated as the frame's)
                slots.append([pos[c] + lx * rows[0][c] + ly * rows[1][c] + lz * rows[2][c] for c in range(3)])
            out['grid'] = {'at': pos, 'forward': rows[2], 'slots': slots}
    p = files.get('path')
    if p:
        try:
            lap, probs = _lap_loop(p)
        except Exception as ex:                             # (a racing line this reader does not know)
            lap, probs = [], [('The racing line could not be read: %s' % ex, [0.0, 0.0, 0.0])]
        out['lap'] = [[round(v, 2) for v in q] for q in lap]
        out['path_problems'] = [{'text': t, 'at': a} for t, a in probs]
        try:                                                # (the editor's Respawn tint)
            out['resp_nodes'], out['resp_segs'] = _resp_segments(p)
        except Exception:
            pass
    return out


def expand_repeats(project, log=print):
    """An object's "repeat" ({"n", "dir", "gap", "step": [x, y, z]}; the editor's Repeat it, 2026-12-09): n in all, each
    copy moved one more "step" (the editor works it out from the object's turned box and the gap) - copies without
    an "id" (rule cards name the first), but a mover's copies: they get ids of their own and what works the first
    (levers, timers, breakables: "opens"; Logic links into it) works them too (user 2026-12-25). Finish lines,
    checkpoints and the start are not repeated."""
    objs = project.get('objects') or []
    more, n_obj = [], 0
    as_int = lambda v: int(v) if isinstance(v, (int, float)) and not isinstance(v, bool) else -1
    next_id = max([0] + [as_int(q.get('id')) for key in ('objects', 'hazards') for q in project.get(key) or [] if isinstance(q, dict)]) + 1
    copies = {}                                                       # a mover's id -> its copies' ids
    for o in objs:
        rp = o.get('repeat')
        if not isinstance(rp, dict) or o.get('type') in ('finish', 'checkpoint', 'start'):
            continue
        try:
            n = max(1, min(200, int(rp.get('n', 1))))
            st = [float(v) for v in rp.get('step', [0, 0, 0])][:3]
        except (TypeError, ValueError):
            continue
        if n <= 1 or len(st) < 3 or not all(math.isfinite(v) for v in st) or not any(st):
            continue
        n_obj += 1
        at = rp.get('at') if isinstance(rp.get('at'), list) else []   # (the editor's curve / start shift: each copy's
        for i in range(1, n):                                         #  move and turn, x y z yaw; 2026-12-10)
            c = {k: v for k, v in o.items() if k not in ('repeat', 'id')}
            d = [v * i for v in st]
            a = at[i - 1] if i - 1 < len(at) and isinstance(at[i - 1], (list, tuple)) and len(at[i - 1]) >= 4 else None
            if a is not None:
                d = [float(a[0]), float(a[1]), float(a[2])]
                if float(a[3]):
                    c['yaw'] = float(o.get('yaw', 0.0)) + float(a[3])
                if len(a) >= 6 and rp.get('rise'):                    # (curving up or down: the copy's own tip)
                    c['pitch'], c['roll'] = float(a[4]), float(a[5])
            c['x'] = float(o.get('x', 0.0)) + d[0]
            c['z'] = float(o.get('z', 0.0)) + d[2]
            if 'y' in o:
                c['y'] = float(o['y']) + d[1]
            for key in ('tx', 'target_x'):
                if key in o:
                    c[key] = float(o[key]) + d[0]
            for key in ('tz', 'target_z'):
                if key in o:
                    c[key] = float(o[key]) + d[2]
            if isinstance(o.get('landings'), list):
                c['landings'] = [[p[0] + d[0], p[1] + d[1], p[2] + d[2]] + list(p[3:]) if isinstance(p, (list, tuple)) and len(p) >= 3 else p for p in o['landings']]
            if isinstance(o.get('area'), dict):
                c['area'] = dict(o['area'], x=float(o['area'].get('x', 0.0)) + d[0], z=float(o['area'].get('z', 0.0)) + d[2])
            if isinstance(o.get('path'), list):
                c['path'] = [[p[0] + d[0], p[1] + d[2]] + list(p[2:]) if isinstance(p, (list, tuple)) and len(p) >= 2 else p for p in o['path']]
            if o.get('type') == 'mover' and as_int(o.get('id')) >= 0:
                c['id'] = next_id
                copies.setdefault(int(o['id']), []).append(next_id)
                next_id += 1
            more.append(c)
    if copies:
        for q in objs + more:
            if q.get('type') in ('lever', 'breakable', 'timer') and isinstance(q.get('opens'), list):
                q['opens'] = q['opens'] + [c for i in q['opens'] for c in copies.get(as_int(i), ())]
        links = [L for L in project.get('links') or [] if isinstance(L, dict)]
        extra = [dict(L, to='o%d' % c) for L in links if re.fullmatch(r'o\d+', str(L.get('to', ''))) for c in copies.get(int(str(L['to'])[1:]), ())]
        if extra:
            project['links'] = list(project['links']) + extra
    if more:
        project['objects'] = list(objs) + more
        log('repeats: %d object(s), %d copies' % (n_obj, len(more)))
    return project


def podium_floor(b, log):
    """The podium stands on what the track has there: no stone pad of its own any more (user 2026-12-14: "hide geometry
    and collision that comes with the podium floor"). The podium group (testtrack.GROUPS['podium']: the podium, its
    three loser frames and cameras), placed by entities_layout at testtrack.podium_spot, is moved onto the floor under
    that spot (roads, ground or objects of the finished .wcol b['w'], within PODIUM_REACH of the spot's height, under
    the middle and PODIUM_HALF out on all four sides, those within 3 of the middle's height). When the spot has no
    such floor (ground placed by hand that leaves it out, a hole, a slope): the finish line, on the race route's
    middle there, facing along it (user: "a failsafe for a missing podium would be to just use the finish line
    area"). Returns the .ent bytes."""
    TT = sys.modules['testtrack']
    fr = _PODIUM.get('fr')
    if not fr:
        return b['ent']
    w = b['w']
    (sx, sy, sz), sd = TT.podium_spot(fr)
    src = getattr(w, 'src', None)
    if src is None or len(src) != len(w.polys):
        src = ['r'] * (len(w.polys) - 1) + ['w']

    def floors(px, pz):
        """Heights of the floors (roads, ground, objects; facing up) over the xz point."""
        out = []
        for (mat, ids), s in zip(w.polys, src):
            if s not in ('r', 'g', 'o'):
                continue
            ps = [w.verts[i] for i in ids]
            if min(p[0] for p in ps) > px or max(p[0] for p in ps) < px or min(p[2] for p in ps) > pz or max(p[2] for p in ps) < pz:
                continue
            a, c, d = ps[0], ps[1], ps[2]
            n = ((c[1] - a[1]) * (d[2] - a[2]) - (c[2] - a[2]) * (d[1] - a[1]),
                 (c[2] - a[2]) * (d[0] - a[0]) - (c[0] - a[0]) * (d[2] - a[2]),
                 (c[0] - a[0]) * (d[1] - a[1]) - (c[1] - a[1]) * (d[0] - a[0]))
            ln = math.sqrt(sum(x * x for x in n)) or 1.0
            if abs(n[1]) / ln < 0.7:
                continue
            inside = False
            for i in range(len(ps)):
                p, q = ps[i], ps[i - 1]
                if (p[2] > pz) != (q[2] > pz) and px < (q[0] - p[0]) * (pz - p[2]) / (q[2] - p[2]) + p[0]:
                    inside = not inside
            if inside:
                out.append(a[1] - (n[0] * (px - a[0]) + n[2] * (pz - a[2])) / n[1])
        return out

    def floor_at(x, y, z, reach):
        """The floor height under (x, z) nearest y (within reach), and only where the four sides have floor too."""
        hs = [h for h in floors(x, z) if abs(h - y) <= reach]
        if not hs:
            return None
        h = min(hs, key=lambda v: abs(v - y))
        for dx, dz in ((PODIUM_HALF, 0), (-PODIUM_HALF, 0), (0, PODIUM_HALF), (0, -PODIUM_HALF)):
            if not any(abs(v - h) <= 3.0 for v in floors(x + dx, z + dz)):
                return None
        return h
    h = floor_at(sx, sy, sz, PODIUM_REACH)
    if h is not None:
        dst, dd, where = (sx, h + 0.2, sz), sd, 'on the floor there'
    else:
        c, dd, _ = TT._new_frame(fr, TT.NEW_AT['start'])
        hs = [v for v in floors(c[0], c[2]) if abs(v - c[1]) <= PODIUM_REACH]
        h = min(hs, key=lambda v: abs(v - c[1])) if hs else c[1]
        dst, where = (c[0], h + 0.2, c[2]), 'at the finish line (nothing to stand on at its own spot)'
    log('podium at (%.0f, %.0f, %.0f), %s' % (dst + (where,)))
    src_p = (sx, sy + 0.2, sz)                                     # (where entities_layout put it)
    if math.dist(src_p, dst) < 1e-4 and math.hypot(dd[0] - sd[0], dd[1] - sd[1]) < 1e-6:
        return b['ent']
    R = TT._yaw_rows(sd, dd)
    text = b['ent'].decode('latin1')
    for name in TT.GROUPS['podium']:
        m = re.search(r'\n\t\w+ \|_ENTITIES\|%s\n\t\{.*?\n\t\}' % re.escape(name), text, re.S)
        if m:
            text = text[:m.start()] + TT._transform_block(m.group(0), R, src_p, dst) + text[m.end():]
    return text.encode('latin1')


def col_faces_off(project, b, log):
    """Collision faces switched off by hand (the editor's Collision button > "Edit faces": user 2026-12-12, "a manual
    one where you can click a face of an object or ground to decide if it has collision or not"): project "col_off"
    [{"m": material, "p": [[x, y, z] ...]}] - a polygon of the collision as built, by its corners. Every polygon of
    the finished .wcol (b['w']: roads, ground, objects, walls, the backs made here) whose middle lies within 0.06 of
    one's and that faces the same way (within 18 degrees) is left out, last of all: nothing else is built from it.
    One that matches nothing any more (its object moved or changed since) does nothing. The number left out."""
    offs = []
    for e in project.get('col_off') or []:
        p = e.get('p') if isinstance(e, dict) else None
        if isinstance(p, list) and len(p) >= 3 and all(isinstance(c, list) and len(c) >= 3 for c in p):
            offs.append([[float(c[0]), float(c[1]), float(c[2])] for c in p])
    # (switched off as a quad before bent quads became two triangles (testtrack.flat_parts, 2026-12-26): its triangles)
    parts = [(k, [q[i] for i in t]) for k, q in enumerate(offs) if len(q) == 4 for t in ((0, 1, 2), (0, 2, 3), (1, 2, 3), (1, 3, 0))]
    if not offs:
        return 0

    def mid_n(q):                                         # middle, the game's normal (the negated Newell normal)
        n = [0.0, 0.0, 0.0]
        for j in range(len(q)):
            a, c = q[j], q[(j + 1) % len(q)]
            n[0] += (a[1] - c[1]) * (a[2] + c[2])
            n[1] += (a[2] - c[2]) * (a[0] + c[0])
            n[2] += (a[0] - c[0]) * (a[1] + c[1])
        L = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) or 1.0
        return tuple(sum(c[k] for c in q) / len(q) for k in range(3)), (-n[0] / L, -n[1] / L, -n[2] / L)
    grid = {}
    for k, q in list(enumerate(offs)) + parts:
        m, n = mid_n(q)
        grid.setdefault((int(m[0] // 0.5), int(m[1] // 0.5), int(m[2] // 0.5)), []).append((k, m, n))
    w = b['w']
    src = getattr(w, 'src', None)
    src = src if src is not None and len(src) == len(w.polys) else None
    keep_p, keep_s, used = [], [], set()
    for i, (mat, ids) in enumerate(w.polys):
        m, n = mid_n([w.verts[j] for j in ids])
        ci = (int(m[0] // 0.5), int(m[1] // 0.5), int(m[2] // 0.5))
        hit = None
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    for k, m2, n2 in grid.get((ci[0] + dx, ci[1] + dy, ci[2] + dz), ()):
                        if math.dist(m, m2) < 0.06 and n[0] * n2[0] + n[1] * n2[1] + n[2] * n2[2] > 0.95:
                            hit = k
        if hit is None:
            keep_p.append((mat, ids))
            if src is not None:
                keep_s.append(src[i])
        else:
            used.add(hit)
    gone = len(w.polys) - len(keep_p)
    if gone:
        w.polys = keep_p
        if src is not None:
            w.src = keep_s
        w.extra = sum(len(ids) for _, ids in w.polys)
        w.build_cells('box')
        b['wcol'] = w.write()
    stale = len(offs) - len(used)
    log('collision faces switched off by hand: %d left out%s' % (gone, ', %d of the list on nothing any more (moved or '
        'changed since: Collision > Edit faces shows them red)' % stale if stale else ''))
    return gone


def build(project_path, game_folder, out, fast=False, log=print, colcheck=None, budget=None):
    global _NET
    project = expand_repeats(json.load(open(project_path, encoding='utf-8')), log)
    game = open_game(game_folder)
    import testtrack as TT
    import trackroads as TR
    import trackworld as Wd
    specs = road_specs(project)
    if specs[0].get('_hand'):
        log('no road joined into a loop: the racing line (no road) is drawn by hand, through %d points' % len(specs[0]['points']))
    elif specs[0].get('_auto'):
        log('no road joined into a loop: the racing line (no road) goes through %s' % ('the finish line and checkpoints' if any(o.get('type') in ('finish', 'checkpoint') for o in project.get('objects') or []) else 'the middle of the track'))
    TT.LAYOUT = [(float(p['x']), float(p.get('y', 0.0)), float(p['z'])) for p in specs[0]['points']]
    TT.ROUTE = 'layout'
    roads = [TR.Road(k, s, TT, race=(k == 0)) for k, s in enumerate(specs)]
    TT.ROAD = roads[0].road
    TT.VERGE = TT.ROAD + 12.0                                    # grass verge, then the wall
    TT.DECO = bool(project.get('scenery', True))
    TT.GROUND = None if project.get('ground') is None else bool(project.get('ground'))
    if ground_grid(project) is not None:                         # (placed by hand: the ground is where it was placed)
        TT.GROUND = bool(Wd.CELLS)
        log('ground: %d cells placed (%g wide)%s' % (len(Wd.CELLS), Wd.CELL, ', %d of them backdrop (seen, not driven on)' % len(_BACK) if _BACK else ''))
    TT.HOUSES, TT.PLANTS = None, None
    if not project.get('auto_items', True):                     # (the user places the item boxes)
        TT.ITEM_ROWS = ()
    TT.pak = types.SimpleNamespace(Pak=lambda *_: game)          # the stock Suburbs files, read only
    if fast:                                                     # (Test) sun light only: no shadow rays, no refining
        import trackbake as TBK
        if not getattr(TBK.Baker, '_snc_fast', False):
            init = TBK.Baker.__init__
            TBK.Baker.__init__ = lambda self, occ, unlit=(): init(self, TBK._NoOcc, unlit)
            TBK.Baker._snc_fast = True
        TBK.EDGE = 1e9
    # every road's cross-sections as drawn, made buildable (trackroads.Network): shared walls, narrowed bends,
    # joints and crossings (walls cut, verges flattened, heights eased), raised parts on decks over a dip in the ground
    rooms = [TR.Room(k, r) for k, r in enumerate(project.get('rooms') or [])]
    hazards = [TR.Hazard(k, h) for k, h in enumerate(project.get('hazards') or [])]
    switched = {int(i) for q in project.get('objects') or [] if q.get('type') in ('lever', 'breakable', 'timer') for i in q.get('opens', [])}
    switched |= linked_on(project.get('links'))
    for hz in hazards:
        hz.off = hz.id >= 0 and hz.id in switched    # (a lever / breakable turns it on: off until then)
    zones = [TR.Zone(k, z) for k, z in enumerate(project.get('zones') or [])]
    own_hs = {k: [p[1] for p in r.c] for k, r in enumerate(roads)   # (the lines' own heights, as drawn: route_on_objects)
              if (k == 0 and r.free and specs[0].get('_hand')) or getattr(r, 'split', None) is not None}
    if roads[0].free:                                            # (no road loop: the race line follows the ground)
        hs = route_heights(project, specs, TT)
        roads[0].set_heights(hs)
        log('the racing line follows the ground: heights %.1f .. %.1f' % (min(hs), max(hs)))
    if any(getattr(r, 'split', None) is not None for r in roads):   # (the racing line's splits: on the ground)
        for k, hs in split_heights(project, specs, TT).items():
            roads[k].set_heights(hs)
        log('racing line splits: %d (no road: on the ground)' % sum(getattr(r, 'split', None) is not None for r in roads))
    net = _NET = TR.Network(roads, TT, rooms, hazards, zones)
    if any(r.tb for r in roads):                                 # (banked turns: the auto item rows on the tilt)
        def height_at(x, z):
            hits = [h for b, j, kind, h in net.surface(x, z, 0.0) if kind == 'road']
            return max(hits) if hits else None
        TT.HEIGHT_AT = height_at
        log('banked turns: %s' % ', '.join('road %d up to %.0f degrees' % (r.order + 1, math.degrees(math.atan(max(abs(t) for t in r.tb))))
                                           for r in roads if r.tb))
    # (a split round more than half the lap: the automatic gates stay where they are, and count on it: split_checkpoints)
    gate_fractions(TT, [t for t in net.bypassed() if (t[1] - t[0]) % 1.0 <= 0.5], log, roads[0].length)
    ff = finish_fraction(project.get('objects') or [], roads[0])
    if ff is not None:                                           # (a finish line placed by hand: the start there)
        TT.NEW_AT = dict(TT.NEW_AT, start=ff)
        log('finish line placed by hand: %.0f %% of the lap' % (ff * 100))
    rr = roads[0]
    if rr.tb and rr.closed:                                      # (the start moved by a branch onto a banked stretch)
        k0 = int(round(TT.NEW_AT['start'] * rr.n)) % rr.n
        tilt = max((abs(rr.tb[i]) for i in range(rr.n) if (rr.arc[i] - rr.arc[k0]) % rr.length <= TR.GRID_AHEAD
                    or rr.length - (rr.arc[i] - rr.arc[k0]) % rr.length <= TR.GRID_BACK), default=0.0)
        if tilt > 0.05:
            log('note: the start grid is on a banked stretch (up to %.0f degrees): racers start on the tilt' % math.degrees(math.atan(tilt)))
    for hz in net.off_grid(TT.NEW_AT['start']):
        log('%s at (%.0f, %.0f) is on the start grid: left out' % ('pit' if hz.kind == 'pit' else '%s zone' % hz.kind, hz.x, hz.z))
    race = roads[0]
    pts, hs = [tuple(p) for p in race.c], [p[1] for p in race.c]
    TT.main = lambda a: (pts, hs)                                # (the race route's samples, heights eased at joints)
    TT.ROAD_AT, TT.VERGE_AT = [tuple(v) for v in race.rd], [tuple(v) for v in race.vg]
    if getattr(race, 'win', 0.0) > 0:                            # (walls moved in onto the road: the way between them)
        TT.ROAD_AT = [tuple(min(r_, max(1.0, g_ - race.win - 1.5)) for r_, g_ in zip(r, v)) for r, v in zip(race.rd, race.vg)]
    TT.QUADS = net.race_quads
    TT.UNDERSIDE = net.race_underside if any(race.raised) or any(race.tunnel) else None
    TT.EXTRA = net.extra() if len(roads) > 1 or rooms or net.hazards or net.zones else None
    Wd.CUT = net.ground_cut()
    fr_all, pad, _ = net.frames_all()
    Wd.EXTRA_FRAMES = fr_all[race.n:]
    Wd.PAD = pad if any(abs(x) > 1e-6 for x in pad) else None
    Wd.SIDE = ground_sides(net)                                  # ("ground_road_level": the verges by side, raised parts)
    Wd.JOIN = (set(_JOIN), join_snap(net, TT), join_free(net)) if _JOIN else None   # ("Join to the road's edge": joined cells)
    Wd.PAST_END = past_end(net) if Wd.CELLS is not None else None   # (placed ground past an open road's end: ground)
    Wd.BANK = ground_bank(net, roads)                            # (banked turns: the ground follows the tilt)
    paint_texs, paint_mat = ground_edits(project, TT, log)
    terrain_shapes(project, log)
    edge_texs = drive_ground(project, net, TT, log, paint_mat)
    if TT.GROUND_DRIVE and TT.GROUND is False:
        log('open roads: the ground is on (it is driven on)')
    if TT.GROUND_DRIVE:
        TT.GROUND = True
    for a in roads:
        shared = sum(1 for v in a.vg if min(v) < a.verge - 0.01)
        narrow = sum(1 for v in a.rd if min(v) < a.road - 0.01)
        cut = sum(1 for side in a.walls for i, w in enumerate(side) if w != [(0.0, 1.0)] and not a.open[i])
        log('road %d%s: %d cross-sections, %d with a narrower verge, %d with a narrower road, %d raised, %d wall '
            'pieces cut at joints, %d end walls, %d in a tunnel, %d with open edges' % (a.spec_index + 1, ' (race route)' if a.race else '',
                                                                   a.n, shared, narrow, sum(a.raised), cut, len(a.caps),
                                                                   sum(a.tunnel), sum(a.open)))
    for rm in rooms:
        log('room %d: radius %.0f, %d sides, height %.0f, %d wall pieces' % (rm.spec_index + 1, rm.radius, rm.sides, rm.y,
                                                                         sum(len(w) for w in rm.walls)))
    for a, i, moved in net.notes:
        log('road %d eases its height by up to %.1f to meet another road' % (a.spec_index + 1, moved))
    for note in net.set_loops(project.get('objects') or []):
        log(note)
    path, nsec, nbr = net.path()
    TT.path_layout = lambda fr, every=8: path
    log('racing line: %d sections, %d branches' % (nsec, nbr))
    pcs = {sp: pc for sp, _, _, _, pc in getattr(net, 'split_links', ())}
    for ri, by_len, p in getattr(net, 'ai_odds', ()):
        if p is None:                                            # (a split: the port rolls each racer's way)
            log('racing line split %d: %.0f %% of the computer racers take it (the port picks each one\'s way; by its length '
                'alone the game would send %s)' % (ri - SPLIT_INDEX + 1, pcs.get(ri - SPLIT_INDEX, 0),
                                                    '%.0f %%' % (by_len * 100) if by_len is not None else 'an unknown share: it leaves or joins another split'))
            continue
        log('%s: the AI takes it %.0f %% of the time (by its length alone %.0f %%)' % (
            'racing line split %d' % (ri - SPLIT_INDEX + 1) if ri >= SPLIT_INDEX else 'road %d' % (ri + 1), p * 100, by_len * 100))
    for sp in getattr(net, 'split_missed', ()):
        log('note: racing line split %d: %s' % (sp[0] + 1, sp[1]))
    deco_filters(TT)
    orig_podium = getattr(TT, '_snc_orig_podium', TT.podium_spot)
    TT._snc_orig_podium = orig_podium

    def podium_spot(fr):
        """testtrack.podium_spot, also clear of the other roads."""
        cx = sum(p[0][0] for p in fr) / len(fr)
        cz = sum(p[0][2] for p in fr) / len(fr)
        c, t, k = TT._new_frame(fr, 0.06)

        def clear(x, z):
            return min(math.hypot(x - p[0][0], z - p[0][2]) for p in fr) > 70 and not net.inside_any(x, z, 40.0, skip_race=True)                 and all(math.hypot(x - hx, z - hz) > hr + 30.0 for hx, hz, hr in deco_fp)
        for f in (0.15, 0.2, 0.25, 0.3, 0.4, 0.5, 0.6):
            x, z = c[0] + (cx - c[0]) * f, c[2] + (cz - c[2]) * f
            if clear(x, z):
                return (x, c[1], z), t
        # nothing clear on the way to the middle: the nearest clear spot to the start on a 10-unit grid round it
        best = None
        for i in range(-40, 41):
            for j in range(-40, 41):
                x, z = c[0] + 10 * i, c[2] + 10 * j
                d = math.hypot(10 * i, 10 * j)
                if (best is None or d < best[0]) and clear(x, z):
                    best = (d, x, z)
        x, z = (best[1], best[2]) if best else (c[0] + (cx - c[0]) * 0.15, c[2] + (cz - c[2]) * 0.15)
        return (x, c[1], z), t
    TT.podium_spot = podium_spot
    _PODIUM.clear()

    def pad_quads(fr):                                           # (no stone pad: podium_floor puts the podium on what is there)
        _PODIUM['fr'] = fr
        return []
    TT.pad_quads = pad_quads
    deco_fp = place_deco(project.get('objects') or [], net, TT, log)
    sc_srcs, sc_texs = place_scenery(project.get('objects') or [], net, TT, game, log, TT.FOREIGN_PLANTS)
    sc_texs = set(sc_texs) | apply_looks(project, specs, TT, log) | paint_texs | edge_texs
    place_models(project.get('objects') or [], net, TT, os.path.dirname(os.path.abspath(project_path)), log)
    place_inv_walls(project, net, TT, log)
    fence_models(net, TT, log)
    mover_models(project.get('objects') or [], TT, game, os.path.dirname(os.path.abspath(project_path)), log)
    del _LOOPS[:]
    del _LAUNCH[:]
    del _GATES[:]
    del _COLS[:]
    _SIZES.clear()
    del _CLIPS[:]
    _MRETEX.clear()
    _RSIZE.clear()
    del _LEVERS[:]
    _HIDDEN.clear()
    del _BREAKS[:]
    del _SPOTS[:]
    del _SINGLES[:]
    _TROLLS[0] = False
    _PCOLS.clear()
    pc_texs = place_pieces(project.get('objects') or [], net, TT, log)
    pc_texs = set(pc_texs) | place_shapes(project.get('objects') or [], TT, log) | terrain_free_models(project, TT, log)
    colour_texture(project, TT)
    ch0, ch = route_on_objects(roads, own_hs, TT, log, project.get('objects'), project.get('links')) if own_hs else (False, False)   # (drawn by hand on objects)
    if ch0:
        race = roads[0]
        pts, hs = [tuple(p) for p in race.c], [p[1] for p in race.c]
        TT.main = lambda a: (pts, hs)
    net.stock_loops = stock_loops_route(roads, log)              # (stock loops driven: loops.txt, the port's ailoop.c)
    decks = bridge_decks(project.get('objects'), project.get('links'))
    if decks:                                                    # (nodes on a drawbridge point level: trackroads.path)
        net.on_deck = lambda p: on_bridge_deck(decks, p[0], p[1], p[2])
    if ch or net.stock_loops:                                    # (the racing line's file again: its heights on the objects,
        path, nsec, nbr = net.path()                             #  straight on round the stock loops)
        TT.path_layout = lambda fr, every=8: path
        log('racing line: %d sections, %d branches (made again: the lines on the objects)' % (nsec, nbr))
    zn_texs, uv_lines = zone_models(project, net, TT, game, log)
    zn_texs = set(zn_texs) | pit_models(net, TT, log)
    sc_texs = set(sc_texs) | zn_texs | pc_texs | retex_texs(project.get('objects') or [], log) | effect_texs(project.get('objects') or [], game, log) | _MTEXS
    mood_vals, sky_src = mood(project, game)
    mood_bake(mood_vals, game)
    if sky_src:
        sk_texs = sky_textures(game, mood_vals['sky'])
        sc_texs |= sk_texs
        uv_lines = list(uv_lines) + mood_uvanim(game, sky_src, sk_texs, {l.split()[0] for l in uv_lines if l.split()})
    if mood_vals:
        log('sky and light: %s' % ', '.join('%s %s' % (k, v if not isinstance(v, list) else '/'.join('%g' % x for x in v))
                                             for k, v in sorted(mood_vals.items())))
    b = TT.build()
    col_faces_off(project, b, log)
    b['ent'] = podium_floor(b, log)
    name = level_name_of(project)
    lid = name.lower()
    trm = bytearray(b['trm'])
    nm = ('levels|%s/%s.trm' % (name, name)).encode()
    trm[0x58:0x98] = nm + bytes(64 - len(nm))                    # the model's own name field (trackslot.track_files)
    launches = net.launches()
    pads = net.speed_pads()
    ent = launch_entities(b['ent'], launches, pads)
    ent = hazard_entities(ent, net.hazards)
    ent = zone_entities(ent, net.zones)
    ent = mood_entity(ent, mood_vals)
    placed_boxes = []
    foreign = {'blocks': [], 'models': set()}               # other tracks' pieces: recipes (resolved from the game)
    _LEVEL[0] = lid
    ent = object_entities(ent, project.get('objects') or [], net, game.get(level_paths(SUBURBS)['ent']).decode('latin1'), log,
                          placed_boxes, foreign, game, project.get('links'))
    ent = user_checkpoints(ent, project.get('objects') or [], net, log)
    ent = split_checkpoints(ent, project.get('objects') or [], net, log)
    ent = finish_size(ent, project.get('objects') or [], log)
    ent = test_spawn(ent, project, log)
    for hz in net.hazards:
        log('%s at (%.0f, %.0f, %.0f), radius %.0f%s%s' % (hz.kind, hz.x, hz.y, hz.z, hz.r, ', off until turned on' if hz.off else '',
                                                       ': the racing line cannot pass beside it' if any(b[0] is hz for b in net.blocked) else ''))
    for hz in hazards:
        if hz not in net.hazards:
            log('%s at (%.0f, %.0f) is not on a road: left out' % (hz.kind, hz.x, hz.z))
    for (x, y, z), _, _, v in pads:
        log('speed pad at (%.0f, %.0f, %.0f): the ramp jump after it needs %s' % (x, y, z, '%.0f' % v if v else 'more than any speed'))
    for (x, y, z), _, _, aim in launches:
        log('launch pad at (%.0f, %.0f, %.0f), aimed at (%.0f, %.0f, %.0f)' % ((x, y, z) + tuple(aim)))
    for a in roads:
        for i0, i1, kind in a.jumps:
            A, B = a.c[i0], a.c[i1]
            log('road %d: %s jump %.0f long, landing %+.0f' % (a.spec_index + 1, kind, math.dist((A[0], A[2]), (B[0], B[2])), B[1] - A[1]))
    laps = int(project.get('laps', 3))
    ent = re.sub(rb'(u32 m_uNumberOfLaps = )\d+', b'\\g<1>%d' % laps, ent)
    imode = intro_mode(project, fast)                            # the start camera (Test: skipped, straight to the start flags)
    ent = intro_entity(ent, lid, imode)
    uvanim = game.get(level_paths(SUBURBS)['uvanim'])
    if uv_lines:                                                 # (the zones' scrolling textures, after Suburbs' own; a
        mine = {l.split()[0].lower() for l in uv_lines if l.split()}   #  Suburbs line of a texture the zones set a speed for: theirs)
        keep = [l for l in uvanim.split(b'\n') if not (l.split() and l.split()[0].decode('latin1').lower() in mine)]
        uvanim = b'\n'.join(keep).rstrip(b'\r\n') + b'\r\n' + b''.join(l.encode('latin1') + b'\r\n' for l in uv_lines)
    data = {'ent': ent, 'path': b['path'], 'wcol': b['wcol'], 'uvanim': uvanim,
            'trm': bytes(trm), 'tex': b['tex']}
    if colcheck:                                                 # (the editor's collision view: the .wcol as built)
        open(colcheck, 'wb').write(data['wcol'])
    if os.path.exists(out):
        for f in os.listdir(out):
            os.remove(os.path.join(out, f))
    os.makedirs(out, exist_ok=True)
    base = level_paths(SUBURBS)
    files = {}
    for key in ('ent', 'path', 'wcol', 'uvanim', 'trm', 'tex'):
        files[key] = C.store(out, '%s.%s' % (lid, key), data[key], game, [base[key]])
    mover_cols(out, game, files, lid, log)
    mover_clips(out, game, files, lid, log)
    breakable_models(out, game, files, lid, log)
    lever_models(out, game, files, lid, log)
    if imode != 'none':
        intro_clip(out, game, files, lid, project, imode, ent, log)
    pickup_cols(out, game, files, lid, log)
    # other tracks' objects and creatures: RECIPES (devtools/contentpack.py tex_add / ent_add), never their bytes -
    # the pack's own file is the base, the pieces are copied from the player's game when the pack is installed
    if foreign['blocks']:
        e = {'derive': 'ent_add', 'base': files['ent'], 'blocks': foreign['blocks']}
        e['sha1'] = C.sha1(C.resolve(out, e, game))
        files['ent'] = e
    if sc_srcs:                                             # other levels' buildings / scenery: trm_add
        e = {'derive': 'trm_add', 'base': files['trm'],
             'atomics': [dict({'from': 'gcn/levels/%s/%s.trm' % (lv, lv), 'atomic': ai, 'slot': slot},
                              **({'draw': TT.SCENERY_DRAW[i]} if i in TT.SCENERY_DRAW else {}), **({'retex': dict(rt)} if rt else {}),
                              **({'retex_size': list(rs)} if rt and rs else {}))
                         for i, ((lv, ai, rt, rs), slot) in enumerate(zip(sc_srcs, TT.SCENERY_SLOTS))]}
        e['sha1'] = C.sha1(C.resolve(out, e, game))
        files['trm'] = e
    if foreign['models'] or sc_texs:
        import rwtex
        have = set(rwtex.chunks_of(data['tex']))
        add = texture_recipe(game, sorted(foreign['models']), have)
        extra_names = sorted(n for n in sc_texs if n not in have and not any(n in a['names'] for a in add))
        if extra_names:                                     # (scenery textures: the first stock dictionary with each)
            dicts = {}
            byp = {a['from']: a for a in add}
            for n in extra_names:
                src_lv, old = _TEX_AS.get(n, (_TEX_FROM.get(n), n))   # (a renamed copy: its stock texture, "as")
                for lv in ([src_lv] if src_lv in RACE_LEVELS else []) + list(RACE_LEVELS):
                    p = 'gcn/textures/%s/%s.tex' % (lv, lv)
                    if p not in dicts:
                        dicts[p] = rwtex.chunks_of(game.get(p)) if game.has(p) else {}
                    if old in dicts[p]:
                        if old == n:
                            byp.setdefault(p, {'from': p, 'names': []})['names'].append(n)
                        else:
                            byp.setdefault(p, {'from': p, 'names': []}).setdefault('as', {})[n] = old
                        break
            add = [byp[p] for p in sorted(byp)]
        if add:
            e = {'derive': 'tex_add', 'base': files['tex'], 'add': add}
            e['sha1'] = C.sha1(C.resolve(out, e, game))
            files['tex'] = e
            log('recipes: %d block(s) from other tracks, %d texture(s) from %s' % (
                len(foreign['blocks']), sum(len(a['names']) for a in add), ', '.join(a['from'].split('/')[2] for a in add)))
    look_level = (themes().get(project.get('look') or '') or {}).get('level') or SUBURBS
    bank_name, bank_e = world_bank(game, C.resolve(out, files['ent'], game).decode('latin1'), look_level, name, log)
    if bank_e:
        bank_e['sha1'] = {lang: C.sha1(C.resolve(out, bank_e, game, lang)) for lang in C.LANGS}
        files['bank'] = bank_e
    mi = project.get('menu_image') or ''
    if mi and not os.path.isabs(mi):
        mi = os.path.join(os.path.dirname(os.path.abspath(project_path)), mi)
    pics = menu_pictures(out, net, fast, mi or None)
    item_odds_file(out, project, TT, TT.frames(pts, hs), placed_boxes, log)
    loops_file(out, name, log)
    movehit_file(out, name, log)
    surfaces_file(out, name, log)
    gates_file(out, name, log)
    splits_file(out, name, log)
    sizes_file(out, name, log)
    respawn_file(out, name, project, b['w'], b.get('path'), log, colcheck, zones)
    loose_file(out, name, project, b.get('path'), log)
    title = project.get('name') or name
    m = dict(format=C.FORMAT, kind='track', id=re.sub(r'[^a-z0-9_]', '_', (project.get('id') or name).lower()),
             version=str(project.get('version', '1.0')), author=project.get('author', ''), level_name=name,
             title={lang: title for lang in C.LANGS},
             descriptor=dict(music=project.get('music') if project.get('music') in MUSIC_STREAMS else DEFAULT_MUSIC,
                             sound_bank=bank_name, map='seap|MapSuburbs.bin',
                             ai_catchup=min(3.0, max(0.0, float(project.get('ai_catchup', 1.0)))),
                             ai_reverse_catchup=min(3.0, max(0.0, float(project.get('ai_reverse_catchup', 1.0))))),
             files=files, pictures=dict(menu_on=pics['on'], menu_off=pics['off']),
             editor=dict(version='0.1', project=os.path.basename(os.path.dirname(os.path.abspath(project_path)))),
             notes='Made with the SnC Track Editor.')
    C.save(out, m)
    if budget:                                                   # (the editor's budget meter: the files as the game loads them)
        lf = {k: C.resolve(out, files[k], game) for k in ('wcol', 'trm', 'tex', 'ent', 'path')}
        json.dump(dict(level_budget(lf), verify=level_verify(lf)), open(budget, 'w'), indent=1)
    log('track pack %s: level %s, %d laps' % (out, name, laps))
    return name


def _pack_times(out):
    """The pack folder's files before an export: name -> (bytes, atime, mtime)"""
    old = {}
    if os.path.isdir(out):
        for f in os.listdir(out):
            p = os.path.join(out, f)
            if os.path.isfile(p):
                st = os.stat(p)
                with open(p, 'rb') as fh:
                    old[f] = (fh.read(), st.st_atime_ns, st.st_mtime_ns)
    return old


def _keep_times(out, old):
    """Files the export wrote again with the same bytes get their old times back: the port (mods.c) hashes the
    packs' sizes and times, so an unchanged pack reuses its overlay instead of rebuilding it (2026-12-09, user: "Can the
    building of the level be made faster so testing is faster?")"""
    same = 0
    for f, (data, at, mt) in old.items():
        p = os.path.join(out, f)
        if os.path.isfile(p) and os.path.getsize(p) == len(data):
            with open(p, 'rb') as fh:
                if fh.read() == data:
                    os.utime(p, ns=(at, mt))
                    same += 1
    return same


def main(a):
    if a and a[0] == 'piecemesh':                            # (the editor: a themed piece's preview mesh; [8]: the
        import piecekit as PK                                #  parts left off, "rail+props", "-" none)
        make = PK.STYLES.get(a[1], {}).get(a[2]) if len(a) >= 7 else None
        if make is None:
            print('error: no such piece: %s' % ' '.join(a[1:3]))
            return 1
        hide = [p for p in (a[7] if len(a) >= 8 else '-').split('+') if p and p != '-']
        m = make(*[float(v) for v in a[3:6]], hide=hide)
        PK.write_sncm(m, a[6])
        print('%s: %d triangles' % (m.name, m.ntris()))
        return 0
    if len(a) < 3:
        print(__doc__)
        return 2
    try:
        cc = a[a.index('--colcheck') + 1] if '--colcheck' in a[:-1] else None
        bu = a[a.index('--budget') + 1] if '--budget' in a[:-1] else None
        old = _pack_times(a[2])
        memo = a[a.index('--memo') + 1] if '--memo' in a[:-1] else None
        if memo:
            import rwgeom
            rwgeom.strips_keep(os.path.join(memo, 'strips.json'))
        build(a[0], a[1], a[2], fast='--fast' in a, colcheck=cc, budget=bu)
        if memo:
            rwgeom.strips_save()
        if old:
            print('unchanged files kept as they were: %d of %d' % (_keep_times(a[2], old), len(os.listdir(a[2]))))
    except SystemExit as e:
        print('error: %s' % e)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
