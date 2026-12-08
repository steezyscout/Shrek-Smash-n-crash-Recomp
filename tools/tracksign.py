"""Text signs for the track editor: a project's "sign" object ({"text", "width", "height", "lift", "font", "text_color",
"bg_color", "outline", "post", "two_sided"}) as a model in modelimport's Model form (tools/modelimport.py), so the
exporter places it as a "model" object (trackbuild.place_models) and the editor previews it as one (modelimport.py
sign <json> <out dir>). The text is drawn with a Windows font (else PIL's own) into a power-of-two RGBA texture, as
large as fits the board (lines centred); a background colour with alpha 0 is floating text (see-through pixels, the
texture is stored RGB5A3; it has one face, so from behind it reads mirrored). The model's front is +Z (its text reads from +Z), its bottom (the ground) at y 0; the
board from `lift` up, a post (two for a wide board) under it."""
import json
import math
import os

FONTS = {   # the editor's font names -> Windows font files (the first found)
    'bold': ('arialbd.ttf', 'segoeuib.ttf', 'verdanab.ttf'),
    'regular': ('arial.ttf', 'segoeui.ttf', 'verdana.ttf'),
    'impact': ('impact.ttf', 'arialbd.ttf'),
    'comic': ('comicbd.ttf', 'comic.ttf', 'arialbd.ttf'),
    'serif': ('georgiab.ttf', 'timesbd.ttf', 'arialbd.ttf'),
}
DEFAULTS = {'text': 'Sign', 'width': 24.0, 'height': 8.0, 'lift': 5.0, 'font': 'bold', 'text_color': [255, 255, 255, 255],
            'bg_color': [40, 60, 120, 255], 'outline': True, 'post': True, 'two_sided': True, 'picture': '', 'res': 256}
PICTURE_SHARE = 0.68       # a picture with text under it: the picture's share of the board's height
POST_COLOR = (105, 78, 52, 255)
TEX_MAX = 256
LIGHT = (225, 225, 225)    # the board's vertex colour (lit evenly: the text reads the same whichever way it faces)
THICK = 0.3                # the board's thickness (a two-sided board's back face this far behind)


def settings(o):
    s = dict(DEFAULTS)
    for k in DEFAULTS:
        if k in o and o[k] is not None:
            s[k] = o[k]
    s['width'] = max(0.5, min(400.0, float(s['width'])))
    s['height'] = max(0.5, min(400.0, float(s['height'])))
    s['lift'] = max(0.0, min(200.0, float(s['lift'])))
    s['text'] = str(s['text'])
    try:                                                  # (the texture's long side: 128 / 256 / 512 / 1024)
        r = int(s['res'])
    except (TypeError, ValueError):
        r = TEX_MAX
    s['res'] = 128 if r <= 128 else 256 if r <= 256 else 512 if r <= 512 else 1024
    return s


def _font(name, size):
    from PIL import ImageFont
    win = os.path.join(os.environ.get('WINDIR', 'C:/Windows'), 'Fonts')
    for f in FONTS.get(name, FONTS['bold']):
        try:
            return ImageFont.truetype(os.path.join(win, f), size)
        except OSError:
            continue
    try:
        return ImageFont.load_default(size)
    except TypeError:
        return ImageFont.load_default()


def _p2(v, top=TEX_MAX):
    return max(8, min(top, 1 << max(0, int(round(math.log2(max(1.0, v)))))))


def texture_size(s):
    """(w, h): powers of two, the board's shape as near as they get, the long side the sign's "res" (TEX_MAX)."""
    a = s['width'] / s['height']
    R = s.get('res', TEX_MAX)
    if a >= 1:
        return R, _p2(R / a, R)
    return _p2(R * a, R), R


def _picture(s, base):
    """The sign's picture (RGBA), or None (none, or it could not be read: a warning)."""
    p = str(s.get('picture') or '')
    if not p:
        return None
    if not os.path.isabs(p) and base:
        p = os.path.join(base, p)
    try:
        from PIL import Image
        return Image.open(p).convert('RGBA')
    except (OSError, ValueError) as e:
        import sys
        print('sign picture %s: %s; left out' % (p, e), file=sys.stderr)
        return None


def image(o, base=None):
    """The board's picture: the board's shape drawn 4 x large (TEX_MAX x 4 on its long side), RGBA; the model's uvs
    stretch the power-of-two texture over the board. A picture (its "picture", relative to `base`) fills the board
    (its shape kept), or its top PICTURE_SHARE when there is text: the text then fits the rest."""
    from PIL import Image, ImageDraw
    s = settings(o)
    SS = 4 if s['res'] <= 512 else 2                     # (drawn this many times as large, at most 2048 px)
    long_px = s['res'] * SS
    if s['width'] >= s['height']:
        W, H = long_px, max(8, int(round(long_px * s['height'] / s['width'])))
    else:
        W, H = max(8, int(round(long_px * s['width'] / s['height']))), long_px
    bg = tuple(int(c) for c in (list(s['bg_color']) + [255])[:4])
    tc = tuple(int(c) for c in (list(s['text_color']) + [255])[:4])
    im = Image.new('RGBA', (W, H), bg if bg[3] else tc[:3] + (0,))
    d = ImageDraw.Draw(im)
    lines = s['text'].replace('\r', '').split('\n') or ['']
    pic = _picture(s, base)
    BX0, BY0, BW, BH = 0, 0, W, H                         # the text's box (the whole board, or under the picture)
    if pic is not None:
        has_text = bool(s['text'].strip())
        pm = int(0.04 * min(W, H))
        ph = int(H * PICTURE_SHARE) if has_text else H
        k = min((W - 2 * pm) / pic.width, (ph - 2 * pm) / pic.height)
        pw2, ph2 = max(1, int(pic.width * k)), max(1, int(pic.height * k))
        pic = pic.resize((pw2, ph2), Image.LANCZOS)
        layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
        layer.paste(pic, ((W - pw2) // 2, (ph - ph2) // 2))
        im = Image.alpha_composite(im, layer)
        d = ImageDraw.Draw(im)
        if not has_text:
            tw, th = texture_size(s)
            return im.resize((tw, th), Image.LANCZOS)
        BY0, BH = ph, H - ph
    margin = 0.08 * min(BW, BH)
    ow = 1 if s['outline'] else 0
    lo, hi, best = 4, BH, 4
    while lo <= hi:                                       # the largest font size whose lines fit the board
        mid = (lo + hi) // 2
        f = _font(s['font'], mid)
        sw = int(round(mid * 0.08)) * ow
        bb = d.multiline_textbbox((0, 0), '\n'.join(lines), font=f, align='center', stroke_width=sw, spacing=mid // 6)
        if bb[2] - bb[0] <= BW - 2 * margin and bb[3] - bb[1] <= BH - 2 * margin:
            best, lo = mid, mid + 1
        else:
            hi = mid - 1
    f = _font(s['font'], best)
    sw = max(1, int(round(best * 0.08))) if ow else 0
    text = '\n'.join(lines)
    bb = d.multiline_textbbox((0, 0), text, font=f, align='center', stroke_width=sw, spacing=best // 6)
    x = BX0 + (BW - (bb[2] - bb[0])) / 2 - bb[0]
    y = BY0 + (BH - (bb[3] - bb[1])) / 2 - bb[1]
    oc = (0, 0, 0, 255) if sum(tc[:3]) > 300 else (255, 255, 255, 255)
    d.multiline_text((x, y), text, font=f, fill=tc, align='center', stroke_width=sw, stroke_fill=oc, spacing=best // 6)
    tw, th = texture_size(s)
    return im.resize((tw, th), Image.LANCZOS)


def _box(x0, y0, z0, x1, y1, z1):
    """A box's 6 faces: (pos, nrm, uv, tris), front faces counter-clockwise from outside (glTF's winding)."""
    pos, nrm, uv, tris = [], [], [], []
    faces = (((1, 0, 0), [(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)]),
             ((-1, 0, 0), [(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)]),
             ((0, 0, 1), [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]),
             ((0, 0, -1), [(x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)]),
             ((0, 1, 0), [(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)]))
    for n, q in faces:
        b = len(pos)
        pos += q
        nrm += [n] * 4
        uv += [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)]
        tris += [(b, b + 1, b + 2), (b, b + 2, b + 3)]
    return pos, nrm, uv, tris


def model(o, base=None):
    """The sign as modelimport's Model: parts with 'light' (a fixed vertex colour: lit evenly), lo / hi with the
    ground at y 0 (so a floating board keeps its height)."""
    s = settings(o)
    w, h, y0 = s['width'], s['height'], s['lift']
    img = image(o, base)
    hw = w / 2
    parts = []
    front = {'image': img, 'color': (255, 255, 255, 255), 'light': LIGHT,
             'pos': [(-hw, y0, 0.0), (hw, y0, 0.0), (hw, y0 + h, 0.0), (-hw, y0 + h, 0.0)],
             'uv': [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)], 'nrm': [(0, 0, 1)] * 4, 'tris': [(0, 1, 2), (0, 2, 3)]}
    parts.append(front)
    opaque = int((list(s['bg_color']) + [255])[3]) >= 255
    back_z = -THICK if opaque else 0.0
    if s['two_sided'] and opaque:
        # the back reads the right way round from behind: its u runs the other way. (Floating text has no back: the
        # game draws both sides of a face, and a mirrored copy behind see-through text shows through its gaps)
        parts.append({'image': img, 'color': (255, 255, 255, 255), 'light': LIGHT,
                      'pos': [(hw, y0, back_z), (-hw, y0, back_z), (-hw, y0 + h, back_z), (hw, y0 + h, back_z)],
                      'uv': [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)], 'nrm': [(0, 0, -1)] * 4,
                      'tris': [(0, 1, 2), (0, 2, 3)]})
    elif opaque:
        bg = tuple(int(c) for c in (list(s['bg_color']) + [255])[:4])
        parts.append({'image': None, 'color': tuple(int(c * 0.6) for c in bg[:3]) + (255,), 'light': None,
                      'pos': [(hw, y0, back_z), (-hw, y0, back_z), (-hw, y0 + h, back_z), (hw, y0 + h, back_z)],
                      'uv': [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)], 'nrm': [(0, 0, -1)] * 4,
                      'tris': [(0, 1, 2), (0, 2, 3)]})
    if opaque:
        # the board's edges (top, sides; a thin frame of the background colour, darker)
        bg = tuple(int(c) for c in (list(s['bg_color']) + [255])[:4])
        pos, nrm, uv, tris = [], [], [], []
        for p, n, t, tr in (_box(-hw - 0.15, y0 - 0.15, back_z, hw + 0.15, y0, 0.0),
                            _box(-hw - 0.15, y0 + h, back_z, hw + 0.15, y0 + h + 0.15, 0.0),
                            _box(-hw - 0.15, y0, back_z, -hw, y0 + h, 0.0),
                            _box(hw, y0, back_z, hw + 0.15, y0 + h, 0.0)):
            b = len(pos)
            pos += p; nrm += n; uv += t; tris += [(a + b, c + b, d + b) for a, c, d in tr]
        parts.append({'image': None, 'color': tuple(int(c * 0.5) for c in bg[:3]) + (255,), 'light': None,
                      'pos': pos, 'uv': uv, 'nrm': nrm, 'tris': tris})
    if s['post'] and y0 > 0.05:
        pw = max(0.3, min(1.2, 0.05 * w))
        zc = back_z / 2 if opaque else 0.0
        xs = (-hw * 0.7, hw * 0.7) if w > 3 * h and w > 10 else (0.0,)
        pos, nrm, uv, tris = [], [], [], []
        for xc in xs:
            p, n, t, tr = _box(xc - pw / 2, 0.0, zc - pw / 2, xc + pw / 2, y0, zc + pw / 2)
            b = len(pos)
            pos += p; nrm += n; uv += t; tris += [(a + b, c + b, d + b) for a, c, d in tr]
        parts.append({'image': None, 'color': POST_COLOR, 'light': None, 'pos': pos, 'uv': uv, 'nrm': nrm, 'tris': tris})
    pts = [q for p in parts for q in p['pos']]
    lo = (min(q[0] for q in pts), 0.0, min(q[2] for q in pts))
    hi = (max(q[0] for q in pts), max(q[1] for q in pts), max(q[2] for q in pts))
    # (centred on the board's middle: x 0, z of the board's middle, so turning the sign turns it about the board)
    return {'parts': parts, 'lo': lo, 'hi': hi}


def load_arg(a):
    """A sign's settings: a JSON file, or JSON text."""
    if os.path.isfile(a):
        return json.load(open(a, encoding='utf-8'))
    return json.loads(a)
