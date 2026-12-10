"""The game's own menu art for the port-drawn menu pages (port/runtime/ui_page.c): the horn, the flags and two fonts,
decoded from the user's game when the menus overlay is built (tools/packbuild.py) into <out>/portui_art.bin.

Sprites (gcn/seap/<name>.bin): u16 frames, pictures, pictures2, pages; frames x 26 bytes {u16 w, h, ?, ?, page;
f32 u0, v0, u1, v1}; pictures x 12 bytes {u16 ?, ?, frame, x, y, ?} (a font: picture = character code). Pages are
the textures "<Name><page>" of gcn/textures/structure/structure.tex (RenderWare GCN: pixel data at +132 of the
TextureNative chunk, its width / height at +116 big-endian, format at +122: 14 = CMPR).

portui_art.bin: "SNCA" u32 version 1, u32 count, then per item: char name[24], u32 kind (1 image, 2 bytes),
u32 a, u32 b, u32 length, data. An image: a = width, b = height, RGBA8 rows top down. Bytes: a raw sprite file.
"""
import os
import struct
import sys

sys.path.append(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'shrek_collision_tools', 'devtools'))
sys.path.append(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'devtools'))   # (public source tree)

PAGES = ['MovingFlag_ShortRed0', 'MovingFlag_ShortWhite0', 'MM_Btn01_Generic0', 'Font40', 'Font41', 'Font10', 'Font11']
SPRITES = ['movingflag_shortred', 'movingflag_shortwhite', 'mm_btn01_generic', 'font4', 'font1']


def _565(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def decode_cmpr(data, w, h):
    """GameCube CMPR (8x8 tiles of four 4x4 DXT1 blocks, big-endian) -> RGBA8 bytes, rows top down"""
    out = bytearray(w * h * 4)
    p = 0
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for sub in range(4):
                bx, by = tx + (sub & 1) * 4, ty + (sub >> 1) * 4
                c0, c1 = struct.unpack_from('>HH', data, p)
                idx = data[p + 4:p + 8]
                p += 8
                a, b = _565(c0), _565(c1)
                if c0 > c1:
                    pal = [a + (255,), b + (255,), tuple((2 * x + y) // 3 for x, y in zip(a, b)) + (255,),
                           tuple((x + 2 * y) // 3 for x, y in zip(a, b)) + (255,)]
                else:
                    pal = [a + (255,), b + (255,), tuple((x + y) // 2 for x, y in zip(a, b)) + (255,), (0, 0, 0, 0)]
                for yy in range(4):
                    row = idx[yy]
                    y = by + yy
                    if y >= h:
                        continue
                    for xx in range(4):
                        x = bx + xx
                        if x >= w:
                            continue
                        q = (y * w + x) * 4
                        out[q:q + 4] = bytes(pal[(row >> (6 - 2 * xx)) & 3])
    return bytes(out)


def build(game):
    """the art file's bytes from a game (get(path) -> bytes)"""
    import rwtex
    import diskmemo
    st = game.get('gcn/textures/structure/structure.tex')
    tex = {n: (at, ln) for n, at, ln in rwtex.textures(st)}
    items = []
    for name in PAGES:
        if name not in tex:
            continue
        at, ln = tex[name]
        ch = st[at:at + ln]
        w, h = struct.unpack_from('>HH', ch, 24 + 92)
        if ch[24 + 98] != 14:
            raise ValueError('%s: not CMPR' % name)
        cm = ch[132:132 + w * h // 2]
        items.append((name, 1, w, h, diskmemo.memo('uiart.cmpr', [w, h, cm], lambda cm=cm, w=w, h=h: decode_cmpr(cm, w, h))))
    for s in SPRITES:
        b = game.get('gcn/seap/%s.bin' % s)
        items.append((s, 2, 0, 0, b))
    out = bytearray(b'SNCA' + struct.pack('<II', 1, len(items)))
    for name, kind, a, b, data in items:
        out += name.encode().ljust(24, b'\0')[:24] + struct.pack('<IIII', kind, a, b, len(data)) + data
    return bytes(out)


def write(game, out_dir):
    path = os.path.join(out_dir, 'portui_art.bin')
    open(path, 'wb').write(build(game))
    return path


if __name__ == '__main__':                                   # python tools/uiart.py <out dir> [png dir]: test
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import packbuild
    g = packbuild.GameFolder(packbuild.GAME_DIR)
    p = write(g, sys.argv[1])
    print(p, os.path.getsize(p))
    if len(sys.argv) > 2:
        from PIL import Image
        import rwtex
        st = g.get('gcn/textures/structure/structure.tex')
        for n, at, ln in rwtex.textures(st):
            if n in PAGES:
                ch = st[at:at + ln]
                w, h = struct.unpack_from('>HH', ch, 24 + 92)
                Image.frombytes('RGBA', (w, h), decode_cmpr(ch[132:132 + w * h // 2], w, h)).save(os.path.join(sys.argv[2], n + '.png'))
