/* GX textures -> RGBA8 (bytes r, g, b, a), as Dolphin's TextureDecoder_Common.cpp: tiled formats I4 / I8 / IA4 /
   IA8 / RGB565 / RGB5A3 / RGBA8 / C4 / C8 / C14X2 / CMPR, palettes (IA8, RGB565, RGB5A3) from TMEM.
   Texture map n: BP 0x80/0xA0 + (n & 3): mode0, +4 mode1, +8 image0 (w-1, h-1, format), +0xC image1,
   +0x10 image2, +0x14 image3 (address >> 5), +0x18 TLUT (TMEM offset << 9, format). TLUT loads: BP 0x64 (RAM
   address >> 5), 0x65 (TMEM offset << 9 in bits 0-9, count in 16-byte units... as Dolphin: bits 10-20 << 5 bytes). */
#define GFX_GL_SIDE
#include "gfx.h"

#include <stdlib.h>
#include <string.h>

u8 gx_tmem[0x100000];

static u32 c3(u32 v) { return (v << 5) | (v << 2) | (v >> 1); }
static u32 c4(u32 v) { return (v << 4) | v; }
static u32 c5(u32 v) { return (v << 3) | (v >> 2); }
static u32 c6(u32 v) { return (v << 2) | (v >> 4); }

static void put(u8* d, u32 r, u32 g, u32 b, u32 a) { d[0] = (u8)r; d[1] = (u8)g; d[2] = (u8)b; d[3] = (u8)a; }

static void px565(u8* d, u32 v) { put(d, c5((v >> 11) & 31), c6((v >> 5) & 63), c5(v & 31), 255); }
static void px5a3(u8* d, u32 v) {
    if (v & 0x8000) put(d, c5((v >> 10) & 31), c5((v >> 5) & 31), c5(v & 31), 255);
    else put(d, c4((v >> 8) & 15), c4((v >> 4) & 15), c4(v & 15), c3((v >> 12) & 7));
}
static void pxpal(u8* d, const u8* tlut, u32 idx, u32 fmt) {
    u32 v = ((u32)tlut[2 * idx] << 8) | tlut[2 * idx + 1];
    if (fmt == 0) put(d, v & 0xFF, v & 0xFF, v & 0xFF, v >> 8);     /* IA8: first byte alpha, second intensity */
    else if (fmt == 1) px565(d, v);
    else px5a3(d, v);
}

static u32 blk_w(u32 f) { return (f == 0 || f == 8 || f == 14) ? 8 : (f == 1 || f == 2 || f == 9) ? 8 : 4; }
static u32 blk_h(u32 f) { return (f == 0 || f == 8 || f == 14) ? 8 : 4; }
static u32 bpp(u32 f) {
    switch (f) { case 0: case 8: case 14: return 4; case 1: case 2: case 9: return 8; case 6: return 32; default: return 16; }
}

u32 gfx_tex_bytes(u32 fmt, u32 w, u32 h) {
    u32 bw = blk_w(fmt), bh = blk_h(fmt);
    u32 nx = (w + bw - 1) / bw, ny = (h + bh - 1) / bh;
    return nx * ny * (fmt == 6 ? 64 : 32);
}

/* decode src (w x h, format fmt) to rgba (w * h * 4) */
void gfx_tex_decode(const u8* src, u32 fmt, u32 w, u32 h, const u8* tlut, u32 tlut_fmt, u8* rgba) {
    u32 bw = blk_w(fmt), bh = blk_h(fmt);
    const u8* s = src;
    for (u32 by = 0; by < h; by += bh) {
        for (u32 bx = 0; bx < w; bx += bw) {
            if (fmt == 14) {                                         /* CMPR: 2x2 DXT1 sub-blocks of 4x4 */
                for (u32 sb = 0; sb < 4; sb++) {
                    const u8* b = s + sb * 8;
                    u32 cA = (b[0] << 8) | b[1], cB = (b[2] << 8) | b[3];
                    u32 r1 = c5((cA >> 11) & 31), g1 = c6((cA >> 5) & 63), b1 = c5(cA & 31);
                    u32 r2 = c5((cB >> 11) & 31), g2 = c6((cB >> 5) & 63), b2 = c5(cB & 31);
                    u8 pal[4][4];
                    put(pal[0], r1, g1, b1, 255);
                    put(pal[1], r2, g2, b2, 255);
                    if (cA > cB) {
                        put(pal[2], (r2 * 3 + r1 * 5) >> 3, (g2 * 3 + g1 * 5) >> 3, (b2 * 3 + b1 * 5) >> 3, 255);
                        put(pal[3], (r1 * 3 + r2 * 5) >> 3, (g1 * 3 + g2 * 5) >> 3, (b1 * 3 + b2 * 5) >> 3, 255);
                    } else {
                        put(pal[2], (r1 + r2) / 2, (g1 + g2) / 2, (b1 + b2) / 2, 255);
                        put(pal[3], (r1 + r2) / 2, (g1 + g2) / 2, (b1 + b2) / 2, 0);
                    }
                    u32 ox = bx + (sb & 1) * 4, oy = by + (sb >> 1) * 4;
                    for (u32 y = 0; y < 4; y++) {
                        u8 line = b[4 + y];
                        for (u32 x = 0; x < 4; x++) {
                            u32 px = ox + x, py = oy + y;
                            if (px < w && py < h) memcpy(rgba + 4 * (py * w + px), pal[(line >> (6 - 2 * x)) & 3], 4);
                        }
                    }
                }
                s += 32;
                continue;
            }
            if (fmt == 6) {                                          /* RGBA8: AR half then GB half */
                for (u32 i = 0; i < 16; i++) {
                    u32 px = bx + (i & 3), py = by + (i >> 2);
                    if (px < w && py < h) put(rgba + 4 * (py * w + px), s[2 * i + 1], s[32 + 2 * i], s[32 + 2 * i + 1], s[2 * i]);
                }
                s += 64;
                continue;
            }
            for (u32 y = 0; y < bh; y++) {
                for (u32 x = 0; x < bw; x++) {
                    u32 i = y * bw + x, px = bx + x, py = by + y;
                    u8 tmp[4];
                    switch (fmt) {
                    case 0: { u32 v = (s[i / 2] >> ((i & 1) ? 0 : 4)) & 15; v = c4(v); put(tmp, v, v, v, v); break; }
                    case 1: put(tmp, s[i], s[i], s[i], s[i]); break;
                    case 2: { u32 a = c4(s[i] >> 4), v = c4(s[i] & 15); put(tmp, v, v, v, a); break; }
                    case 3: put(tmp, s[2 * i + 1], s[2 * i + 1], s[2 * i + 1], s[2 * i]); break;
                    case 4: px565(tmp, (s[2 * i] << 8) | s[2 * i + 1]); break;
                    case 5: px5a3(tmp, (s[2 * i] << 8) | s[2 * i + 1]); break;
                    case 8: pxpal(tmp, tlut, (s[i / 2] >> ((i & 1) ? 0 : 4)) & 15, tlut_fmt); break;
                    case 9: pxpal(tmp, tlut, s[i], tlut_fmt); break;
                    case 10: pxpal(tmp, tlut, ((s[2 * i] << 8) | s[2 * i + 1]) & 0x3FFF, tlut_fmt); break;
                    default: put(tmp, 255, 0, 255, 255); break;
                    }
                    if (px < w && py < h) memcpy(rgba + 4 * (py * w + px), tmp, 4);
                }
            }
            s += 32;
        }
    }
}

/* BP 0x65: copy a palette from RAM (BP 0x64 address) to TMEM (Dolphin BPStructs LOADTLUT1) */
void gfx_tlut_load(void) {
    u32 tmem = (gx_bp[0x65] & 0x3FF) << 9;
    u32 bytes = (gx_bp[0x65] & 0x1FFC00) >> 5;
    u32 addr = (gx_bp[0x64] & 0xFFFFFF) << 5;
    CPUState* c = g_m.cpu;
    u32 o = addr & 0x03FFFFFFu;
    if ((u64)o + bytes <= SNC_RAM_SIZE && (u64)tmem + bytes <= sizeof gx_tmem) {   /* the usual case: one copy (the byte
                                                                 loop was 8.8% of the GL thread with the mesh cache) */
        memcpy(gx_tmem + tmem, c->ram + o, bytes);
        return;
    }
    for (u32 i = 0; i < bytes && tmem + i < sizeof gx_tmem; i++) gx_tmem[tmem + i] = c->ram[phys(addr + i)];
}

/* registers of texture map n */
u32 gfx_texreg(int map, u32 kind) {                   /* kind: 0 mode0 .. 6 tlut */
    return gx_bp[(map < 4 ? 0x80 : 0xA0) + 4 * kind + (map & 3)];
}
