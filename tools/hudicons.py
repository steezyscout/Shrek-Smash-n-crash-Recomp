"""Race HUD icons for any number of pack characters (generalises shrek_collision_tools/devtools/mongoicon.hud,
which adds one).

The HUD finds a character's three pictures (moods) at m_uCharacterIconSequence x 3 + mood in seap|PlayerIcons.bin
(readers 0x80028B18, 0x8002AED8, 0x8002AFC0, 0x800660C0) and a sprite file's pages as '%s%d' (name + page number).
The shipped file has 52 frames, 38 pictures (36 / 37 = the circles behind the icons) and 5 pages. Pack character k
(0, 1, ...) gets: page PlayerIcons(5 + k) (128x256 CMPR, format copied from page 2) with its three 64x64 icons at
(0, 0), (64, 0), (0, 64); frames 52 + 3k..; pictures 39 + 3k.. = icon sequence 13 + k; picture 38 is a filler (the
blue circle's frame) so the first sequence starts at a multiple of 3. Every texture dictionary holding the
PlayerIcons pages (structure.tex and each race level's own .tex: the race HUD reads them there) needs the new pages
too: with_pages(). The runtime registry raises the HUD's highest drawn picture (0x80173220, stock 35) to match.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'shrek_collision_tools',
                                'devtools'))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'devtools'))   # (public source tree)
import mongoicon as MI          # noqa: E402

FIRST_SEQUENCE = 13
SLOTS = MI.SLOTS                 # [(0, 0), (64, 0), (0, 64)]


def page_name(k):
    return 'PlayerIcons%d' % (5 + k)


def hud(st, seap_stock, icon_sets):
    """(structure.tex with a page per character, PlayerIcons.bin with their frames and pictures, page names).
    icon_sets: per pack character, its three RGBA images (64x64 at most)."""
    import rwtex
    d = bytes(st)
    names = [n for n, _, _ in rwtex.textures(d)]
    pages = [page_name(k) for k in range(len(icon_sets))]
    for k, (page, icons) in enumerate(zip(pages, icon_sets)):
        if page not in names:
            ch = bytearray(rwtex.chunks_of(d)[MI.PAGE_COPY])
            ch[48:80] = page.encode().ljust(32, b'\0')
            w, h = struct.unpack_from('>HH', ch, 24 + 92)
            assert ch[24 + 98] == 14 and (w, h) == (128, 256)
            clear = struct.pack('>HHI', 0, 0, 0xFFFFFFFF)        # every pixel index 3 = transparent
            ch[132:132 + w * h // 2] = clear * (w * h // 16)
            d = rwtex.add(d, rwtex.build_dict([bytes(ch)]), page)
        b = bytearray(d)
        for im, xy in zip(icons, SLOTS):
            b = MI.paint_best(b, page, im, *xy)
        d = bytes(b)
    b = seap_stock
    nf, npic, npic2, npages = struct.unpack_from('<4H', b, 0)
    assert (nf, npic, npages) == (52, 38, 5), (nf, npic, npages)
    fend = 8 + 26 * nf
    frames, pics = b'', struct.pack('<6H', 1, 59, 36, 32, 32, 0)     # 38: filler (never shown)
    for k, icons in enumerate(icon_sets):
        for j, (im, (x, y)) in enumerate(zip(icons, SLOTS)):
            fw, fh = im.size
            frames += struct.pack('<5H4f', fw, fh, 0, 0, npages + k, x / 128, y / 256, (x + fw) / 128, (y + fh) / 256)
            pics += struct.pack('<6H', 1, 59, nf + 3 * k + j, 27, 24, 0)  # Gingy's pictures sit at (27, 24)
    n = len(icon_sets)
    out = (struct.pack('<4H', nf + 3 * n, npic + 1 + 3 * n, npic2 + 1 + 3 * n, npages + n) + b[8:fend] + frames
           + b[fend:] + pics)
    assert FIRST_SEQUENCE * 3 == npic + 1
    return d, out, pages


def with_pages(d, page_dict, pages):
    """Texture dictionary d with page_dict's pages in it (replaced when there, else added)."""
    import rwtex
    chunks = rwtex.chunks_of(page_dict)
    for page in pages:
        new = chunks[page]
        for n, at, ln in rwtex.textures(d):
            if n == page:
                assert ln == len(new)
                d = d[:at] + new + d[at + ln:]
                break
        else:
            d = rwtex.add(d, page_dict, page)
    return d
