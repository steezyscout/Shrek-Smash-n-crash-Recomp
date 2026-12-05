"""Mongo's race HUD icons (user, 2026-11-17: "take the current gingy icon, mirror it and make him look mad").

From Gingy's three HUD expressions (seap|PlayerIcons.bin pictures 9, 10, 11 = icon sequence 3 x 3 + mood):
mirrored left-right, the blue icing brows painted out with the cookie around them, and angry brows drawn back in
(thick icing slanting down toward the nose, inner ends low), drawn at 8x and scaled down for smooth edges.

  python devtools/mongoicon.py <out dir>     writes mongo_icon_0..2.png and a 6x preview sheet

Used by giantgingy_assets (HUD icons step): pictures 39..41 = icon sequence 13 (thirteen.py sets
m_uCharacterIconSequence), after a filler picture 38; 36 / 37 are the circles behind the icons.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pak                    # noqa: E402
import trm2gltf as X          # noqa: E402

SEAP = 'gcn/seap/playericons.bin'
TEX = 'gcn/textures/structure/structure.tex'
GINGY_PICTURES = (9, 10, 11)
BROW = (150, 225, 240, 255)        # icing, light blue (as Gingy's)
BROW_EDGE = (55, 105, 125, 255)


def frames(b):
    nf = struct.unpack_from('<H', b, 0)[0]
    return [struct.unpack_from('<5H4f', b, 8 + 26 * i) for i in range(nf)]


def picture_frames(b):
    nf, npic = struct.unpack_from('<2H', b, 0)
    o, out = 8 + 26 * nf, []
    for _ in range(npic):
        o += 2
        dur, fr, x, y, natt = struct.unpack_from('<5H', b, o)
        out.append((fr, x, y))
        o += 10 + 6 * natt
    return out


def gingy_icons(p):
    """[(RGBA image, frame tuple, picture (frame, x, y))] for Gingy's three pictures, from the shipped files."""
    from PIL import Image
    b = p.get(SEAP)
    fr, pics = frames(b), picture_frames(b)
    st = p.get(TEX)
    out = []
    for k in GINGY_PICTURES:
        f = fr[pics[k][0]]
        w, h, _, _, pg, u0, v0, u1, v1 = f
        W, H, px = X.decode_texture(st, 'PlayerIcons%d' % pg)[:3]
        page = Image.frombytes('RGBA', (W, H), bytes(px))
        out.append((page.crop((round(u0 * W), round(v0 * H), round(u0 * W) + w, round(v0 * H) + h)), f, pics[k]))
    return out


def _blue(c):
    r, g, b, a = c
    return a > 40 and b > r + 25 and b > 120


def _white(c):
    r, g, b, a = c
    return a > 200 and min(r, g, b) > 195


def angry(im):
    """Mirrored icon with the brows replaced by angry ones."""
    from PIL import Image, ImageDraw, ImageFilter
    im = im.transpose(Image.FLIP_LEFT_RIGHT).convert('RGBA')
    w, h = im.size
    px = im.load()
    brow = {(x, y) for x in range(w) for y in range(h) if _blue(px[x, y])}
    # grow the brow mask by two pixels (its outline and the shading under the icing), but keep the eyes and the
    # dark ring around them; then fill from the cookie around it, outside in
    near_eye = {(x + dx, y + dy) for x in range(w) for y in range(h) if _white(px[x, y])
                for dx in (-1, 0, 1) for dy in (-1, 0, 1)}
    grow = set(brow)
    for x, y in brow:
        for dx in (-2, -1, 0, 1, 2):
            for dy in (-2, -1, 0, 1, 2):
                q = (x + dx, y + dy)
                if 0 <= q[0] < w and 0 <= q[1] < h and px[q][3] > 200 and q not in near_eye:
                    grow.add(q)
    hole = set(grow)
    while hole:
        done = []
        for x, y in hole:
            nb = [px[x + dx, y + dy] for dx in (-1, 0, 1) for dy in (-1, 0, 1)
                  if (dx or dy) and 0 <= x + dx < w and 0 <= y + dy < h and (x + dx, y + dy) not in hole
                  and px[x + dx, y + dy][3] > 200 and not _white(px[x + dx, y + dy])]
            if len(nb) >= 2:
                done.append(((x, y), tuple(sum(c[i] for c in nb) // len(nb) for i in range(3)) + (255,)))
        if not done:
            break
        for q, c in done:
            px[q] = c
            hole.discard(q)
    # eyes: the white blobs, left and right of the middle
    eyes = []
    for half in (range(0, w // 2), range(w // 2, w)):
        pts = [(x, y) for x in half for y in range(h) if _white(px[x, y])]
        eyes.append((sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts)))
    ys = [y for (_, y) in brow] or [eyes[0][1] - 7]
    # angry brows at 8x: from above the outer corner of each eye, slanting down to the inner corner
    S = 8
    big = Image.new('RGBA', (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    mid = w / 2
    for ex, ey in eyes:
        side = -1 if ex < mid else 1                       # -1: the eye left of the middle
        outer = (ex + side * 6.5, ey - 9.0)
        inner = (ex - side * 3.5, ey - 4.5)
        seg = [(outer[0] * S, outer[1] * S), (inner[0] * S, inner[1] * S)]
        d.line(seg, fill=BROW_EDGE, width=int(4.6 * S))
        for x, y in seg:
            r = 2.3 * S
            d.ellipse((x - r, y - r, x + r, y + r), fill=BROW_EDGE)
        d.line(seg, fill=BROW, width=int(3.0 * S))
        for x, y in seg:
            r = 1.5 * S
            d.ellipse((x - r, y - r, x + r, y + r), fill=BROW)
    small = big.resize((w, h), Image.LANCZOS)
    im.alpha_composite(small)
    return im


def build(p):
    """[(angry RGBA image, Gingy's frame tuple, Gingy's picture (frame, x, y))] x 3."""
    return [(angry(im), f, pic) for im, f, pic in gingy_icons(p)]


USER_ICONS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'previews', 'icons',
                          'mongo_icon_user_%d.png')      # the user's own edit of the three icons (2026-11-17), if any
PAGE, PAGE_COPY = 'PlayerIcons5', 'PlayerIcons2'      # new 6th page (128x256 CMPR, format copied from page 2)
SLOTS = [(0, 0), (64, 0), (0, 64)]                    # where the three icons go on the new page
ICON_SEQUENCE = 13                                    # thirteen.py m_uCharacterIconSequence: pictures 39..41


def final_icons(p):
    """The three RGBA icons to install: the user's edit when present, else the generated ones."""
    from PIL import Image
    if all(os.path.exists(USER_ICONS % k) for k in range(3)):
        return [Image.open(USER_ICONS % k).convert('RGBA') for k in range(3)]
    return [im for im, _, _ in build(p)]


def encode_block_best(px):
    """8 bytes of CMPR for 16 RGBA pixels: every pair of the block's colours (and trackmenu's brightness pair) tried
    as endpoints, the closest kept (the brightness pair alone left grey boxes around the icing brows)."""
    import trackmenu as TM
    trans = any(p[3] < 128 for p in px)
    opq = sorted({p[:3] for p in px if p[3] >= 128}) or [(0, 0, 0)]
    cands = {_BASE_ENCODE(px)}
    for i in range(len(opq)):
        for j in range(i, len(opq)):
            a, b = TM._c565(opq[i]), TM._c565(opq[j])
            if trans:
                pairs = [(min(a, b), max(a, b))]
            else:
                if a == b:
                    b = b - 1 if b else 1
                pairs = [(max(a, b), min(a, b))]
            for c0, c1 in pairs:
                e0, e1 = TM._e565(c0), TM._e565(c1)
                if c0 > c1:
                    pal = [e0, e1, tuple((2 * x + y) // 3 for x, y in zip(e0, e1)),
                           tuple((x + 2 * y) // 3 for x, y in zip(e0, e1))]
                else:
                    pal = [e0, e1, tuple((x + y) // 2 for x, y in zip(e0, e1))]
                bits = 0
                for k, p in enumerate(px):
                    if trans and p[3] < 128:
                        idx = 3
                    else:
                        idx = min(range(len(pal)), key=lambda q: sum((p[t] - pal[q][t]) ** 2 for t in range(3)))
                    bits |= idx << (30 - 2 * k)
                cands.add(struct.pack('>HHI', c0, c1, bits))

    def err(blk):
        c0, c1, bits = struct.unpack('>HHI', blk)
        e0, e1 = TM._e565(c0), TM._e565(c1)
        pal = ([e0, e1, tuple((2 * x + y) // 3 for x, y in zip(e0, e1)), tuple((x + 2 * y) // 3 for x, y in zip(e0, e1))]
               if c0 > c1 else [e0, e1, tuple((x + y) // 2 for x, y in zip(e0, e1)), None])
        s = 0
        for k, p in enumerate(px):
            q = pal[(bits >> (30 - 2 * k)) & 3]
            if p[3] < 128:
                s += 0 if q is None else 10 ** 6
            else:
                s += 10 ** 6 if q is None else sum((p[t] - q[t]) ** 2 for t in range(3))
        return s
    return min(sorted(cands), key=err)          # sorted: ties pick the same block every run (a set's order varies)


import trackmenu as _trackmenu       # noqa: E402
_BASE_ENCODE = _trackmenu.encode_block


def paint_best(d, name, img, x0, y0):
    """trackmenu.paint with encode_block_best."""
    _trackmenu.encode_block = encode_block_best
    try:
        return _trackmenu.paint(d, name, img, x0, y0)
    finally:
        _trackmenu.encode_block = _BASE_ENCODE


def hud(st, seap_stock, icons):
    """(structure.tex with the PlayerIcons5 page holding the icons, PlayerIcons.bin with 3 frames on it, a filler
    picture 38 and Mongo's pictures 39..41 = sequence 13 x 3 + mood, 6 pages). seap_stock: the shipped file.
    The HUD finds a character's pictures at m_uCharacterIconSequence x 3 (+ mood 0..2; readers 0x80028B18,
    0x8002AED8, 0x8002AFC0, 0x800660C0) and a sprite file's pages by '%s%d' (name + page number)."""
    import rwtex
    import trackmenu
    names = [n for n, _, _ in rwtex.textures(st)]
    if PAGE not in names:
        ch = bytearray(rwtex.chunks_of(st)[PAGE_COPY])
        ch[48:80] = PAGE.encode().ljust(32, b'\0')
        w, h = struct.unpack_from('>HH', ch, 24 + 92)
        assert ch[24 + 98] == 14 and (w, h) == (128, 256)
        clear = struct.pack('>HHI', 0, 0, 0xFFFFFFFF)            # c0 <= c1, every pixel index 3 = transparent
        ch[132:132 + w * h // 2] = clear * (w * h // 16)        # 8 bytes per 4x4 block
        st = rwtex.add(st, rwtex.build_dict([bytes(ch)]), PAGE)
    d = bytearray(st)
    for im, xy in zip(icons, SLOTS):
        d = paint_best(d, PAGE, im, *xy)
    # sprite file: frames 52..54 on page 5, pictures 38 (filler: the blue circle's frame 36), 39..41
    b = seap_stock
    nf, npic, npic2, npages = struct.unpack_from('<4H', b, 0)
    assert (nf, npic, npages) == (52, 38, 5), (nf, npic, npages)
    fend = 8 + 26 * nf
    frames = b''
    for im, (x, y) in zip(icons, SLOTS):
        fw, fh = im.size
        frames += struct.pack('<5H4f', fw, fh, 0, 0, npages, x / 128, y / 256, (x + fw) / 128, (y + fh) / 256)
    pics = struct.pack('<6H', 1, 59, 36, 32, 32, 0)                        # 38: filler (never shown)
    for k, im in enumerate(icons):
        pics += struct.pack('<6H', 1, 59, nf + k, 27, 24, 0)               # Gingy's pictures sit at (27, 24)
    out = struct.pack('<4H', nf + 3, npic + 4, npic2 + 4, npages + 1) + b[8:fend] + frames + b[fend:] + pics
    assert ICON_SEQUENCE * 3 == npic + 1
    return bytes(d), out


def with_page(d, page_dict):
    """Texture dictionary d with page_dict's PAGE texture in it (replaced when there, else added).
    Every race level's own .tex (gcn/textures/aNN_* / rNN_*) carries copies of PlayerIcons0..4 and the race HUD
    reads them there, not from structure.tex: with the 6-page PlayerIcons.bin and no PlayerIcons5 in the level
    textures EVERY racer's icon vanished (user, 2026-11-17). So every dictionary that has PlayerIcons0 gets it."""
    import rwtex
    new = rwtex.chunks_of(page_dict)[PAGE]
    for n, at, ln in rwtex.textures(d):
        if n == PAGE:
            assert ln == len(new)
            return d[:at] + new + d[at + ln:]
    return rwtex.add(d, page_dict, PAGE)


def icon_dicts(p):
    """Every texture dictionary in the pack that holds the PlayerIcons pages (structure + each level)."""
    import rwtex
    out = []
    for f in sorted(p.files):
        if f.startswith('gcn/textures/') and f.endswith('.tex'):
            d = p.get(f)
            if b'PlayerIcons0' in d and any(n == 'PlayerIcons0' for n, _, _ in rwtex.textures(d)):
                out.append(f)
    return out


def main(a):
    from PIL import Image
    import giantgingy_assets as G
    out = a[0]
    os.makedirs(out, exist_ok=True)
    icons = build(pak.Pak(G.PACK))
    sheet = Image.new('RGBA', (2 * 3 * 60 * 6, 60 * 6), (60, 60, 60, 255))
    for k, (im, f, pic) in enumerate(icons):
        im.save(os.path.join(out, 'mongo_icon_%d.png' % k))
    for k, (im, _, _) in enumerate(gingy_icons(pak.Pak(G.PACK))):
        sheet.alpha_composite(im.resize((im.width * 6, im.height * 6), Image.NEAREST), (k * 360, 0))
    for k, (im, _, _) in enumerate(icons):
        sheet.alpha_composite(im.resize((im.width * 6, im.height * 6), Image.NEAREST), (1080 + k * 360, 0))
    sheet.save(os.path.join(out, 'mongo_icons_preview.png'))
    print('wrote', out)


if __name__ == '__main__':
    main(sys.argv[1:])
