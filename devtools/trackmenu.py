"""Track-menu pictures for the custom track (docs/CUSTOM_TRACK_PLAN.md, menu picture). Test copy only.

  python devtools/trackmenu.py build <shot.png> <out dir>    compose the two pictures (PNG previews), no install
  python devtools/trackmenu.py install <shot.png>            write them into the test copy's Packfile.dat

The track menu draws two picture sets (decoded 2026-11-16):
  seap|LevelShots_FocusOn.bin   the selected track (yellow border, 126x110; 13 pictures: tracks 0..11, 12 = padlock),
                                frames on textures LevelShots_FocusOn0..3 (256x256 CMPR) in textures|structure
  seap|LevelShots_FocusOff.bin  the list (grey, white border, 106x92; 17: tracks, 12 = padlock, 13..16 = arenas),
                                one texture LevelShots_FocusOff0 (512x512 CMPR)
seap file (LE): u16 frames, u16 pictures, u16 pictures, u16 pages; frames x 26 bytes {u16 w, u16 h, u16 0, u16 0,
  u16 page, u16 0, f32 u0, v0, u1, v1}; pictures x 12 bytes {u16 1, u16 0x3B, u16 frame, u16 x, u16 y, u16 0}; then
  (FocusOn only) a 14-byte trailer. A new frame goes at the END of the frame list (the yellow set has 5 border
  frames after its 13 shots) and a new picture after the existing pictures, before the trailer.
The new track (item 24) shows picture 13 (selected) / 17 (list): thirteen.py MENU_SRC.
The pictures replace only the CMPR blocks under a free, block-aligned area of a page (the other pictures stay
byte-identical); borders and the transparent drop-shadow margin are copied from a stock picture.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pak                    # noqa: E402
import rwtex                  # noqa: E402
import trm2gltf as X          # noqa: E402

TEST = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'G4IP52_tracktest', 'files', 'Packfile.dat')
TEX = 'gcn/textures/structure/structure.tex'
# (seap file, page texture, page size, frame size, free area (x, y), stock frame for the border (x, y),
#  photo box inside the frame, picture x/y words)
SETS = {'on': ('gcn/seap/levelshots_focuson.bin', 'LevelShots_FocusOn3', 3, 256, (126, 110), (128, 0), 'LevelShots_FocusOn0',
               (0, 0), (6, 6, 118, 102), (0x38, 0x30)),
        'off': ('gcn/seap/levelshots_focusoff.bin', 'LevelShots_FocusOff0', 0, 512, (106, 92), (108, 372),
                'LevelShots_FocusOff0', (0, 0), (3, 3, 99, 85), (0x30, 0x29))}
CROP = (120, 0, 645, 450)       # from the 800x450 render: the start straight, houses, trees
# free, block-aligned spots for the new tracks' pictures (track 24, 25, ...): FocusOn page 3 (only stock frame 0 at
# 0,0 is used), FocusOff0 row 5 after stock frame 16
SLOTS = {'on': [(128, 0), (0, 128), (128, 128)], 'off': [(108, 372), (216, 372), (324, 372)]}


def _tex(d, name):
    for n, at, ln in rwtex.textures(d):
        if n == name:
            b = at + 24
            w, h = struct.unpack_from('>HH', d, b + 92)
            assert d[b + 98] == 14, (name, 'not CMPR')
            return b + 108, w, h
    raise KeyError(name)


def _page(d, name):
    from PIL import Image
    import diskmemo

    def make():                                          # (0.08 s a page; kept between runs when the tool asks: diskmemo)
        w, h, px = X.decode_texture(d, name)[:3]
        return struct.pack('<II', w, h) + bytes(px)
    b = diskmemo.memo('trackmenu._page', [name, d], make)
    w, h = struct.unpack_from('<II', b)
    return Image.frombytes('RGBA', (w, h), b[8:])


def compose(shot):
    """{'on': RGBA image (126x110), 'off': RGBA (106x92)} from the render."""
    from PIL import Image, ImageEnhance
    d = pak.Pak(TEST).get(TEX)
    src = Image.open(shot).convert('RGB').crop(CROP)
    out = {}
    for k, (_, _, _, _, (fw, fh), _, stock, (sx, sy), box, _) in SETS.items():
        frame = _page(d, stock).crop((sx, sy, sx + fw, sy + fh))
        bw, bh = box[2] - box[0], box[3] - box[1]
        ph = src.resize((bw, bh), Image.LANCZOS)
        if k == 'off':                                   # the list's pictures are grey and a little flat
            ph = ImageEnhance.Contrast(ph.convert('L').convert('RGB')).enhance(0.85)
        frame.paste(ph.convert('RGBA'), box[:2])
        out[k] = frame
    return out


def _c565(c):
    return ((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3)


def _e565(v):
    return ((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31


def encode_block(px):
    """8 bytes of CMPR for 16 RGBA pixels (row major)."""
    trans = any(p[3] < 128 for p in px)
    opq = [p for p in px if p[3] >= 128] or [(0, 0, 0, 255)]
    lum = lambda p: 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]
    lo, hi = min(opq, key=lum), max(opq, key=lum)
    # endpoints: the extremes pulled in a little (a common range fit)
    a = tuple(int(hi[k] * 0.94 + lo[k] * 0.06) for k in range(3))
    b = tuple(int(lo[k] * 0.94 + hi[k] * 0.06) for k in range(3))
    c0, c1 = _c565(a), _c565(b)
    if trans:
        c0, c1 = min(c0, c1), max(c0, c1)               # c0 <= c1: 3 colours + transparent
    else:
        if c0 == c1:
            c1 = c1 - 1 if c1 else 1
        if c0 < c1:
            c0, c1 = c1, c0
    e0, e1 = _e565(c0), _e565(c1)
    if c0 > c1:
        pal = [e0, e1, tuple((2 * x + y) // 3 for x, y in zip(e0, e1)), tuple((x + 2 * y) // 3 for x, y in zip(e0, e1))]
    else:
        pal = [e0, e1, tuple((x + y) // 2 for x, y in zip(e0, e1))]
    bits = 0
    for i, p in enumerate(px):
        if trans and p[3] < 128:
            k = 3
        else:
            k = min(range(len(pal)), key=lambda j: sum((p[t] - pal[j][t]) ** 2 for t in range(3)))
        bits |= k << (30 - 2 * i)
    return struct.pack('>HHI', c0, c1, bits)


def paint(d, name, img, x0, y0):
    """The texture dictionary `d` (bytearray) with img pasted at (x0, y0) of texture `name` (CMPR); only the 4x4
    blocks under it are re-encoded."""
    from PIL import Image
    data, w, h = _tex(d, name)
    page = _page(bytes(d), name)
    page.paste(img, (x0, y0))
    x1, y1 = x0 + img.size[0], y0 + img.size[1]
    for by in range(y0 // 4 * 4, min(h, (y1 + 3) // 4 * 4), 4):
        for bx in range(x0 // 4 * 4, min(w, (x1 + 3) // 4 * 4), 4):
            px = [page.getpixel((bx + i, by + j)) for j in range(4) for i in range(4)]
            tile = (by // 8) * (w // 8) + bx // 8
            sub = ((by % 8) // 4) * 2 + (bx % 8) // 4
            o = data + (tile * 4 + sub) * 8
            d[o:o + 8] = encode_block(px)
    return d


def seap_add(b, page, pw, size, xy, pic_xy):
    """The seap file with one more frame (at the end of the frames) and one more picture showing it."""
    nf, npic, npic2, npages = struct.unpack_from('<4H', b, 0)
    fend = 8 + 26 * nf
    # pictures: u16 frame count, then per frame {u16 duration (59), u16 frame, u16 x, u16 y, u16 attachment count,
    # attachments x 6 bytes}; the padlock (FocusOn picture 12) has 2 attachments, so a new picture must go after
    # the last picture's attachments (2026-11-16: inserted before them, the game read them as the new picture)
    pend = fend
    for _ in range(npic):
        cnt = struct.unpack_from('<H', b, pend)[0]
        pend += 2
        for _ in range(cnt):
            natt = struct.unpack_from('<H', b, pend + 8)[0]
            pend += 10 + 6 * natt
    assert pend == len(b), (pend, len(b))
    fw, fh = size
    x, y = xy
    frame = struct.pack('<5H4f', fw, fh, 0, 0, page, x / pw, y / pw, (x + fw) / pw, (y + fh) / pw)
    assert len(frame) == 26
    pic = struct.pack('<6H', 1, 0x3B, nf, pic_xy[0], pic_xy[1], 0)
    out = struct.pack('<4H', nf + 1, npic + 1, npic2 + 1, npages) + b[8:fend] + frame + b[fend:pend] + pic + b[pend:]
    return out, nf, npic


def main(a):
    if a[0] == 'build':
        pics = compose(a[1])
        os.makedirs(a[2], exist_ok=True)
        for k, im in pics.items():
            im.save(os.path.join(a[2], 'menu_%s.png' % k))
            im.resize((im.size[0] * 3, im.size[1] * 3)).save(os.path.join(a[2], 'menu_%s_x3.png' % k))
        print('wrote', a[2])
    elif a[0] == 'install':
        # one render per new track, in track order (levels 24, 25, ...): picture 13, 14, ... (selected) and 17,
        # 18, ... (list), placed in SLOTS[set][k]; the seap files are rebuilt from the stock ones each time
        shots = a[1:]
        pics = [compose(s) for s in shots]
        p = pak.Pak(TEST)
        d = bytearray(p.get(TEX))
        for k, pk in enumerate(pics):
            for key, (seap, tex, page, pw, size, xy, _, _, _, pxy) in SETS.items():
                d = paint(d, tex, pk[key], *SLOTS[key][k])
        p.put(TEX, bytes(d))
        p = pak.Pak(TEST)
        # the shipped seap files (devtools/stock/, saved 2026-11-16 before G4IP52_mod got the new tracks' pictures)
        stock_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'stock')
        for key, (seap, tex, page, pw, size, xy, _, _, _, pxy) in SETS.items():
            b = open(os.path.join(stock_dir, seap.split('/')[-1]), 'rb').read()
            for k in range(len(pics)):
                b, frame, pic = seap_add(b, page, pw, size, SLOTS[key][k], pxy)
                print(seap, 'track', 24 + k, 'frame', frame, 'picture', pic)
            p.put(seap, b)
            p = pak.Pak(TEST)
        # check: the new pictures decode back close to what was painted
        d2 = p.get(TEX)
        for k, pk in enumerate(pics):
            for key, (seap, tex, page, pw, size, xy, _, _, _, _) in SETS.items():
                x0, y0 = SLOTS[key][k]
                got = _page(d2, tex).crop((x0, y0, x0 + size[0], y0 + size[1])).convert('RGB')
                want = pk[key].convert('RGB')
                err = sum(abs(a_ - b_) for p1, p2 in zip(got.getdata(), want.getdata()) for a_, b_ in zip(p1, p2))
                print(tex, 'track', 24 + k, 'mean abs error %.1f' % (err / (size[0] * size[1] * 3)))
        print('installed into', TEST)


if __name__ == '__main__':
    main(sys.argv[1:])
