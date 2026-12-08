"""Auto Populate for the SnC Track Editor (LEVEL_EDITOR_PLAN 4.11): the houses, trees and plants, roadside
breakables, item box rows and speed pads the exporter used to add by itself, as ordinary project objects the user
can then move, change or delete.

  python tools/trackpopulate.py <project.json> <settings.json> <out.json>

settings: {"theme": "suburbs", "houses": 1.0, "plants": 1.0, "roadside": 1.0, "item_rows": 6, "pads": 1, "seed": 0}
  theme: tools/themes.json (each track's own trees, bushes, rocks and breakables; houses where the theme has them);
  houses / plants / roadside: x the automatic amount (0 = none, 1 = as the automatic scenery, up to 2);
  item_rows: rows of three boxes on the race route's straightest stretches (0-12);
  pads: speed pads at the start of long straights: 0 none, 1 few (straights of 200+), 2 more (120+).
out: {"objects": [... each with "auto": true], "log": [lines]}. Needs no game files (positions only); heights are
found again when the track is exported. Seed 0 gives the automatic scenery's own houses and plants."""
import json
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import trackbuild as TB      # noqa: E402  (sets the devtools path)

MAX_PLANTS = 700             # the level's render instances (1019, shared): the automatic scatter makes ~650


def network(project):
    import testtrack as TT
    import trackroads as TR
    specs = TB.road_specs(project)
    TT.LAYOUT = [(float(p['x']), float(p.get('y', 0.0)), float(p['z'])) for p in specs[0]['points']]
    TT.ROUTE = 'layout'
    roads = [TR.Road(k, s, TT, race=(k == 0)) for k, s in enumerate(specs)]
    TT.ROAD = roads[0].road
    TT.VERGE = TT.ROAD + 12.0
    rooms = [TR.Room(k, r) for k, r in enumerate(project.get('rooms') or [])]
    hazards = [TR.Hazard(k, h) for k, h in enumerate(project.get('hazards') or [])]
    net = TR.Network(roads, TT, rooms, hazards)
    TB._NET = net
    import trackworld as Wd
    TB.ground_grid(project)                              # (ground placed by hand: houses and plants only on it)
    TB._PLAY = TB.play_area(project, net) if Wd.CELLS is None else None   # (off-road: they stay off the drivable ground)
    TT.ROAD_AT, TT.VERGE_AT = [tuple(v) for v in net.race.rd], [tuple(v) for v in net.race.vg]
    return TT, net


def heading(fr, i):
    l = fr[i][1]
    return math.atan2(l[2], -l[0])                     # forward (l.z, -l.x), as yaw: atan2(fx, fz)


def bends(race):
    """Per sample: how much the road turns over +-4 samples (radians)."""
    fr = race.frames()
    n = len(fr)
    out = []
    for i in range(n):
        if not race.closed and (i < 4 or i > n - 5):
            out.append(9.0)
            continue
        a, b = heading(fr, (i - 4) % n), heading(fr, (i + 4) % n)
        out.append(abs((b - a + math.pi) % (2 * math.pi) - math.pi))
    return out


def populate(project, st):
    TT, net = network(project)
    import trackdeco as D
    import trackworld as Wd
    log, objs = [], []
    seed = int(st.get('seed', 0))
    th = TB.themes().get(st.get('theme') or 'suburbs') or TB.themes()['suburbs']
    lv = th['level']
    race = net.race
    fr = race.frames()
    n = len(fr)
    TB.deco_filters(TT)
    start = TT._new_frame(fr, 0.06)[0]
    gap = [any(race.gap[k % race.segs] for k in range(i - 2, i + 3)) if race.segs else False for i in range(n)]

    def near_hazard(x, z, m):
        return any(math.hypot(x - h.x, z - h.z) < h.r + m for h in net.hazards)
    # houses: trackdeco's sites (the sun side first, clear of the lap), as house objects
    fp = []
    dens = max(0.0, min(2.0, float(st.get('houses', 1.0)))) if th.get('houses') else 0.0
    if dens > 0:
        rnd = random.Random(11 + seed)
        for i, s in D.sites(fr, race.road, race.verge, [start], count=max(1, int(round(16 * dens))), seed=11 + seed):
            W, Dp, floors, rh, wt, rt, wn = D.house_params(rnd)
            c, l, _ = fr[i]
            out = (l[0] * s, l[2] * s)
            d = race.verge + D.GAP + Dp / 2
            x, z = c[0] + out[0] * d, c[2] + out[1] * d
            r = math.hypot(W, Dp) / 2
            if net.inside_any(x, z, r + 6.0, skip_race=True) or near_hazard(x, z, r + 10) or TB.in_play(x, z, r + 6.0) or not Wd.placed(x, z):
                continue
            objs.append({'type': 'house', 'x': round(x, 2), 'z': round(z, 2),
                         'yaw': round(math.degrees(math.atan2(-out[0], -out[1])), 1), 'w': round(W, 2), 'd': round(Dp, 2),
                         'floors': floors, 'roof': round(rh, 2), 'wall_tex': wt, 'roof_tex': rt, 'window_tex': wn})
            fp.append((x, z, r + 4))
        log.append('houses: %d' % len(fp) + (' (none on the drivable ground)' if TB._PLAY else ''))
    # roadside breakables: trackdeco's prop spots (street lights, planters, post boxes), through the exporter's filter
    dens = max(0.0, min(2.0, float(st.get('roadside', 1.0))))
    if dens > 0:
        k0 = len(objs)
        for kind, x, y, z, yaw in D.prop_spots(fr, race.road, race.verge, TT.VERGE_RISE, every=max(3, int(round(10 / dens))),
                                              avoid=[start], seed=5 + seed):
            if any(math.hypot(x - hx, z - hz) < hr for hx, hz, hr in fp) or near_hazard(x, z, 4):
                continue
            rs = th['roadside']
            if not rs:
                continue
            model = rs[0] if kind == 0 or len(rs) == 1 else rs[1 + (kind - 1 + seed) % (len(rs) - 1)]
            objs.append({'type': 'breakable', 'model': model, 'x': round(x, 2), 'z': round(z, 2),
                         'yaw': round(math.degrees(yaw), 1)})
        log.append('roadside objects: %d' % (len(objs) - k0))
    # trees and plants: trackworld's scatter round every road, off the roads and rooms and the houses
    dens = max(0.0, min(2.0, float(st.get('plants', 1.0))))
    if dens > 0:
        fr_all, pad, _ = net.frames_all()
        tr = Wd.Track(fr_all)
        tr.pad = pad if any(abs(v) > 1e-6 for v in pad) else None
        fpp = fp + [(start[0], start[2], 30.0)]
        tab = [[tuple(e) for e in th[k]] for k in ('trees', 'shrubs', 'small')]
        tab[1] += [tuple(e) for e in th['extras']]
        if not tab[0] and th['extras']:
            tab[0] = [tuple(e) for e in th['extras']]       # (no trees: rocks and the like spread wider)
        got = Wd.scatter(fr, tr, race.verge, TT.VERGE_RISE, fpp, seed=3 + seed, amount=(dens, dens, dens),
                         keep=lambda x, z, r: not net.inside_any(x, z, r + 2.0) and not near_hazard(x, z, r + 4) and Wd.placed(x, z),
                         tables=tab)
        for a, x, y, z, yaw, sc, r, h, kind in got[:MAX_PLANTS]:
            o = {'type': 'plant', 'atomic': a, 'kind': kind, 'x': round(x, 2), 'z': round(z, 2),
                 'yaw': round(math.degrees(yaw), 1), 'scale': round(sc, 3)}
            if lv != 'r04_suburbs':
                o['level'] = lv
            objs.append(o)
        log.append('trees and plants: %d' % min(len(got), MAX_PLANTS) + (' (none on the drivable ground)' if TB._PLAY else ''))
    log.insert(0, 'theme: %s' % th['name'])
    # item rows: on the straightest sample of each stretch of the lap (not on a jump, a pit or the start)
    rows = max(0, min(12, int(st.get('item_rows', 6))))
    bd = bends(race)
    if rows:
        k0 = len(objs)
        for k in range(rows):
            a, b = int(n * (0.08 + 0.88 * k / rows)), int(n * (0.08 + 0.88 * (k + 1) / rows))
            cand = [i for i in range(a, max(a + 1, b)) if i < n and not gap[i] and bd[i] < 9.0
                    and not near_hazard(fr[i][0][0], fr[i][0][2], 12)]
            if not cand:
                continue
            i = min(cand, key=lambda q: bd[q])
            objs.append({'type': 'row', 'x': round(fr[i][0][0], 2), 'z': round(fr[i][0][2], 2),
                         'yaw': round(math.degrees(heading(fr, i)), 1), 'count': 3,
                         'spacing': round(min(10.0, race.road * 0.8), 2)})
        log.append('item rows: %d' % (len(objs) - k0))
    # speed pads: the start of each long straight (none just before a jump: it would change the jump)
    pads = max(0, min(2, int(st.get('pads', 1))))
    if pads:
        k0 = len(objs)
        need = (200.0 if pads == 1 else 120.0) / 6.0          # samples (trackroads.STEP 6)
        i, end = 0, n
        while i < end:
            if bd[i] < 0.12 and not gap[i]:
                j = i
                while j + 1 < end and bd[j + 1] < 0.12 and not gap[j + 1]:
                    j += 1
                if j - i >= need:
                    p = i + 3
                    before_jump = any(gap[q % n] for q in range(j, j + 25))
                    c = fr[p][0]
                    if not before_jump and math.hypot(c[0] - start[0], c[2] - start[2]) > 60 and not near_hazard(c[0], c[2], 15):
                        objs.append({'type': 'boost', 'x': round(c[0], 2), 'z': round(c[2], 2),
                                     'yaw': round(math.degrees(heading(fr, p)), 1), 'size': round(race.road * 0.6, 2)})
                i = j + 1
            else:
                i += 1
        log.append('speed pads: %d' % (len(objs) - k0))
    for o in objs:
        o['auto'] = True
    return objs, log


def main(a):
    if len(a) < 3:
        print(__doc__)
        return 2
    project = json.load(open(a[0], encoding='utf-8'))
    st = json.load(open(a[1], encoding='utf-8'))
    try:
        objs, log = populate(project, st)
    except Exception as e:                                  # (the editor shows the last line)
        import traceback
        traceback.print_exc()
        print('error: %s' % e)
        return 1
    json.dump({'objects': objs, 'log': log}, open(a[2], 'w', encoding='utf-8'), indent=0)
    for ln in log:
        print(ln)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
