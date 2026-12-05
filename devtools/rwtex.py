"""RenderWare GCN texture dictionaries (.tex): list textures, copy one texture into another dictionary.

Layout (little-endian chunk headers {type, size, version}):
  0x16 TexDictionary { 0x01 Struct {u16 count, u16 device}, 0x15 TextureNative x count, 0x03 Extension }
The texture name is at +24 of the TextureNative's struct payload (see the asset notes).

  python devtools/rwtex.py list <file.tex>
"""
import struct
import sys


def chunks(d, at, end):
    while at + 12 <= end:
        t, size, ver = struct.unpack_from('<3I', d, at)
        yield t, at, size, ver
        at += 12 + size


def textures(d):
    """[(name, chunk offset, chunk length)] of every TextureNative in the dictionary."""
    t, size, _ = struct.unpack_from('<3I', d, 0)
    if t != 0x16:
        raise ValueError('not a texture dictionary')
    out = []
    for t, at, size, ver in chunks(d, 12, 12 + size):
        if t == 0x15:
            body = at + 12 + 12                    # skip the inner struct chunk header
            name = d[body + 24:body + 24 + 32].split(b'\0')[0].decode('latin1')
            out.append((name, at, 12 + size))
    return out


def add(dst, src, name):
    """dst dictionary with src's texture `name` appended (count and sizes fixed)."""
    hit = [x for x in textures(src) if x[0].lower() == name.lower()]
    if not hit:
        raise KeyError(name)
    if any(n.lower() == name.lower() for n, _, _ in textures(dst)):
        return bytes(dst)
    _, at, ln = hit[0]
    piece = src[at:at + ln]
    d = bytearray(dst)
    last = textures(d)[-1]
    ins = last[1] + last[2]                        # after the last texture, before the extension
    d[ins:ins] = piece
    struct.pack_into('<I', d, 4, struct.unpack_from('<I', d, 4)[0] + ln)
    cnt = struct.unpack_from('<H', d, 24)[0]       # struct payload at 12 + 12
    struct.pack_into('<H', d, 24, cnt + 1)
    return bytes(d)


# ---- encoding (2026-11-15) ----
# TextureNative payload (after its struct chunk header), CI8: +0 u32 BE 6, +4 filter / address (0x1102), +8 0, +12 1,
# +16 1, +20 0, +24 name[32], +56 mask[32], +88 u32 BE raster format (0x2204 = PAL8 RGB565, 0x2304 = PAL8 RGB5A3),
# +92 u16 BE width, height, +96 depth 8, mip levels, GX format 9 (CI8), palette format (1 RGB565, 2 RGB5A3),
# +100 u32 BE has alpha, +104 256 x u16 BE palette, +616 u32 BE data size, the 8x4-tiled indices; then an empty
# extension chunk. Chunk: 0x15 {struct (1) {payload}, extension (3) {}}. Version word 0x1803FFFF.
VER = 0x1803FFFF


def _rgb565(c):
    return ((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3)


def _rgb5a3(c):
    if c[3] >= 0xE0:
        return 0x8000 | ((c[0] >> 3) << 10) | ((c[1] >> 3) << 5) | (c[2] >> 3)
    return ((c[3] >> 5) << 12) | ((c[0] >> 4) << 8) | ((c[1] >> 4) << 4) | (c[2] >> 4)


def encode_ci8(name, w, h, rgba, alpha=None):
    """A TextureNative chunk (CI8, one level) for RGBA pixels: quantised to 256 colours (PIL), RGB565 palette, or
    RGB5A3 when any pixel is not opaque (or alpha=True). Width and height: powers of two, multiples of 8 / 4."""
    from PIL import Image
    assert w % 8 == 0 and h % 4 == 0, (w, h)
    img = Image.frombytes('RGBA', (w, h), bytes(rgba))
    if alpha is None:
        alpha = min(img.getchannel('A').getdata()) < 255
    if alpha:
        q = img.quantize(256, method=Image.Quantize.FASTOCTREE)
    else:
        q = img.convert('RGB').quantize(256, method=Image.Quantize.MEDIANCUT)
    pal = q.getpalette(rawmode='RGBA' if alpha else 'RGB') or []
    step = 4 if alpha else 3
    cols = [tuple(pal[i:i + step]) + (() if alpha else (255,)) for i in range(0, len(pal), step)][:256]
    cols += [(0, 0, 0, 255)] * (256 - len(cols))
    idx = q.tobytes()
    data = bytearray()
    for ty in range(0, h, 4):
        for tx in range(0, w, 8):
            for y in range(4):
                data += idx[(ty + y) * w + tx:(ty + y) * w + tx + 8]
    conv = _rgb5a3 if alpha else _rgb565
    p = bytearray(104)
    struct.pack_into('>6I', p, 0, 6, 0x1102, 0, 1, 1, 0)
    nb = name.encode('latin1')[:31]
    p[24:24 + len(nb)] = nb
    struct.pack_into('>IHHBBBBI', p, 88, 0x2304 if alpha else 0x2204, w, h, 8, 1, 9, 2 if alpha else 1,
                     1 if alpha else 0)
    payload = bytes(p) + b''.join(struct.pack('>H', conv(c)) for c in cols) + struct.pack('>I', len(data)) + data
    inner = struct.pack('<3I', 1, len(payload), VER) + payload + struct.pack('<3I', 3, 0, VER)
    return struct.pack('<3I', 0x15, len(inner), VER) + inner


def _block_dxt1(px):
    """8 bytes (GX order: BE RGB565 c0 > c1, 2-bit indices MSB first) for 16 RGB pixels: endpoints at the extremes
    of the block's principal colour axis (power iteration), each pixel the nearest of the 4 palette colours."""
    n = len(px)
    m = [sum(p[k] for p in px) / n for k in range(3)]
    cov = [[sum((p[i] - m[i]) * (p[j] - m[j]) for p in px) for j in range(3)] for i in range(3)]
    v = [1.0, 1.0, 1.0]
    for _ in range(6):
        v = [sum(cov[i][j] * v[j] for j in range(3)) for i in range(3)]
        s = max(abs(x) for x in v) or 1.0
        v = [x / s for x in v]
    t = [sum((p[k] - m[k]) * v[k] for k in range(3)) for p in px]
    lo, hi = px[t.index(min(t))], px[t.index(max(t))]
    c0, c1 = _rgb565(hi), _rgb565(lo)
    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        return struct.pack('>HHI', c0, c1, 0)

    def unpack(c):
        r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))
    a, b = unpack(c0), unpack(c1)
    pal = [a, b, tuple((2 * x + y) // 3 for x, y in zip(a, b)), tuple((x + 2 * y) // 3 for x, y in zip(a, b))]
    bits = 0
    for k, p in enumerate(px):
        best = min(range(4), key=lambda i: sum((p[j] - pal[i][j]) ** 2 for j in range(3)))
        bits |= best << (30 - 2 * k)
    return struct.pack('>HHI', c0, c1, bits)


def _block_dxt1_alpha(px, opaque):
    """8 bytes for a block with transparent pixels: 3-colour mode (c0 <= c1: c0, c1, their mean, index 3 =
    transparent), endpoints from the opaque pixels."""
    sol = [p for p, o in zip(px, opaque) if o]
    if not sol:
        return struct.pack('>HHI', 0, 0, 0xFFFFFFFF)
    t = _block_dxt1(sol + [sol[0]] * (16 - len(sol)))
    a, b = struct.unpack_from('>HH', t, 0)
    c0, c1 = min(a, b), max(a, b)

    def unpack(c):
        r, g, b_ = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b_ << 3) | (b_ >> 2))
    A, B = unpack(c0), unpack(c1)
    pal = [A, B, tuple((x + y) // 2 for x, y in zip(A, B))]
    bits = 0
    for k, (p, o) in enumerate(zip(px, opaque)):
        best = 3 if not o else min(range(3), key=lambda i: sum((p[j] - pal[i][j]) ** 2 for j in range(3)))
        bits |= best << (30 - 2 * k)
    return struct.pack('>HHI', c0, c1, bits)


def encode_cmpr(name, w, h, rgba, alpha=False, alpha_cut=128):
    """A TextureNative chunk in GX CMPR (S3TC/DXT1, 4 bits per pixel), one level: the format of the stock
    character textures (Goldilocks: raster 4, depth 4, GX format 14, palette 0xFF). 8x8 tiles of four 4x4 blocks.
    alpha=True: cut-out transparency (pixels with alpha < alpha_cut: blocks in 3-colour + transparent mode) and the
    has-alpha word set (+100; Goldilocks' own texture has it). (2026-11-17, the custom character: 1024 x 1024 = 512 KB)"""
    assert w % 8 == 0 and h % 8 == 0, (w, h)
    data = bytearray()
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for sb in range(4):
                bx, by = tx + (sb & 1) * 4, ty + (sb >> 1) * 4
                px, op = [], []
                for y in range(4):
                    o = ((by + y) * w + bx) * 4
                    px += [tuple(rgba[o + 4 * x:o + 4 * x + 3]) for x in range(4)]
                    op += [rgba[o + 4 * x + 3] >= alpha_cut for x in range(4)]
                data += _block_dxt1_alpha(px, op) if alpha and not all(op) else _block_dxt1(px)
    p = bytearray(104)
    struct.pack_into('>6I', p, 0, 6, 0x1102, 0, 1, 1, 0)
    nb = name.encode('latin1')[:31]
    p[24:24 + len(nb)] = nb
    struct.pack_into('>IHHBBBBI', p, 88, 4, w, h, 4, 1, 14, 0xFF, 1 if alpha else 0)
    payload = bytes(p) + struct.pack('>I', len(data)) + bytes(data)
    inner = struct.pack('<3I', 1, len(payload), VER) + payload + struct.pack('<3I', 3, 0, VER)
    return struct.pack('<3I', 0x15, len(inner), VER) + inner


def replace(dst, name, chunk):
    """dst dictionary with texture `name` replaced by a TextureNative chunk (count unchanged, sizes fixed)."""
    hit = [x for x in textures(dst) if x[0].lower() == name.lower()]
    if not hit:
        raise KeyError(name)
    _, at, ln = hit[0]
    d = bytearray(dst)
    d[at:at + ln] = chunk
    struct.pack_into('<I', d, 4, struct.unpack_from('<I', d, 4)[0] + len(chunk) - ln)
    return bytes(d)


def build_dict(chunks, device=3):
    """A texture dictionary (.tex) from TextureNative chunks."""
    body = struct.pack('<3I', 1, 4, VER) + struct.pack('<HH', len(chunks), device) + b''.join(chunks) + \
        struct.pack('<3I', 3, 0, VER)
    return struct.pack('<3I', 0x16, len(body), VER) + body


def chunks_of(d):
    """{name: TextureNative chunk bytes} of a dictionary, in order."""
    return {n: d[at:at + ln] for n, at, ln in textures(d)}


if __name__ == '__main__':
    if sys.argv[1] == 'list':
        d = open(sys.argv[2], 'rb').read()
        for n, at, ln in textures(d):
            print('%8X %7d %s' % (at, ln, n))
