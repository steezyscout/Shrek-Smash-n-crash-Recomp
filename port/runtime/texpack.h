/* Texture packs (texpack.c): replacement textures by content hash, and the texture dump. */
#ifndef SNC_TEXPACK_H
#define SNC_TEXPACK_H

#include "machine.h"

#define TEX_MAX_LEVELS 16
typedef struct {
    u32 w, h, levels;
    u32 gl_format;                       /* 0: RGBA8 rows; else a GL compressed format (BC1 / BC2 / BC3 / BC7) */
    u8* data[TEX_MAX_LEVELS];
    u32 size[TEX_MAX_LEVELS];
} TexImage;

void texpack_init(void);
bool texpack_active(void);
u64 texpack_hash(const u8* base, u32 base_bytes, const u8* tlut, u32 tlut_bytes, u32 fmt, u32 w, u32 h);
const TexImage* texpack_find(u64 hash);
void texpack_dump(u64 hash, u32 addr, const u8* rgba, u32 w, u32 h, u32 fmt);
void texpack_report(void);

#endif
