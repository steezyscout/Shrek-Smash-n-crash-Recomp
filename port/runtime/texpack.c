/* Texture packs (native renderer, pack formats): any texture the game uses can be replaced by a PNG or DDS file of
   any size, found by the CONTENT of the original (not its address, which changes between runs):

     mods/<any pack>/textures/(any subfolders)/tex_<w>x<h>_<fmt>_<hash>.png   (or .dds; <hash> = 16 hex digits)

   SNC_TEXDUMP=1 writes every texture the game draws with, once, as texdump/tex_<w>x<h>_<fmt>_<hash>.png (the
   original size, RGBA): edit or upscale it, keep the name, put it in a pack's textures folder. An address whose
   contents keep changing (THP movie frames, animated textures) stops being dumped after 4 changes.
   The hash covers the base level's bytes, the palette entries a paletted format uses, the format and the size.
   PNG through SDL (SDL_LoadPNG); DDS: BC1 / BC2 / BC3 / BC7 (DX10 header) with their mip levels, or 32-bit
   uncompressed. Texture coordinates are normalised, so a replacement may have any size (keep the aspect).
   SNC_MODS=none turns replacements off, like the other packs. */
#include "machine.h"
#include "texpack.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct { u64 hash; char* path; TexImage* img; bool failed; } Entry;
static Entry* g_ent;
static u32 g_nent, g_cap;
static bool g_dump;
static u64 st_hits, st_dumped;

u64 texpack_hash(const u8* base, u32 base_bytes, const u8* tlut, u32 tlut_bytes, u32 fmt, u32 w, u32 h) {
    u64 x = 0x84222325CBF29CE4ull ^ ((u64)fmt << 48) ^ ((u64)w << 24) ^ h;
    for (u32 i = 0; i + 8 <= base_bytes; i += 8) {
        u64 v; memcpy(&v, base + i, 8);
        x = (x ^ (v * 0xC2B2AE3D27D4EB4Full)) * 0x9E3779B97F4A7C15ull; x = (x << 31) | (x >> 33);
    }
    for (u32 i = base_bytes & ~7u; i < base_bytes; i++) { x ^= base[i]; x *= 0x100000001B3ull; }
    for (u32 i = 0; i < tlut_bytes; i++) { x ^= tlut[i]; x *= 0x100000001B3ull; }
    return x ^ (x >> 29);
}

static void add(u64 hash, const char* path) {
    for (u32 i = 0; i < g_nent; i++) if (g_ent[i].hash == hash) return;      /* the first pack wins */
    if (g_nent == g_cap) { g_cap = g_cap ? 2 * g_cap : 256; g_ent = (Entry*)realloc(g_ent, g_cap * sizeof *g_ent); }
    g_ent[g_nent].hash = hash; g_ent[g_nent].path = strdup(path); g_ent[g_nent].img = NULL; g_ent[g_nent].failed = false;
    g_nent++;
}

/* tex_..._<16 hex>.png / .dds */
static bool parse_name(const char* name, u64* hash) {
    size_t n = strlen(name);
    const char* dot = strrchr(name, '.');
    if (!dot || (SDL_strcasecmp(dot, ".png") && SDL_strcasecmp(dot, ".dds"))) return false;
    if (dot - name < 17 || dot[-17] != '_') return false;
    (void)n;
    u64 v = 0;
    for (const char* p = dot - 16; p < dot; p++) {
        int d = (*p >= '0' && *p <= '9') ? *p - '0' : (*p >= 'a' && *p <= 'f') ? *p - 'a' + 10 : (*p >= 'A' && *p <= 'F') ? *p - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | (u64)d;
    }
    *hash = v;
    return true;
}

static void scan(const char* dir, int depth) {
    DIR* d = opendir(dir);
    if (!d || depth > 8) { if (d) closedir(d); return; }
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) { scan(path, depth + 1); continue; }
        u64 h;
        if (parse_name(e->d_name, &h)) add(h, path);
    }
    closedir(d);
}

void texpack_init(void) {
    g_dump = getenv("SNC_TEXDUMP") && atoi(getenv("SNC_TEXDUMP"));
    if (g_dump) SDL_CreateDirectory("texdump");
    const char* root = getenv("SNC_MODS");
    if (!root) root = "mods";
    if (!strcmp(root, "none")) return;
    DIR* d = opendir(root);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char tdir[1024];
        snprintf(tdir, sizeof tdir, "%s/%s/textures", root, e->d_name);
        scan(tdir, 0);
    }
    closedir(d);
    if (g_nent) fprintf(stderr, "texture packs: %u replacement textures\n", g_nent);
}

bool texpack_active(void) { return g_nent || g_dump; }

/* ---- loaders ---- */
static TexImage* load_png(const char* path) {
    SDL_Surface* s = SDL_LoadPNG(path);
    if (!s) { fprintf(stderr, "texture packs: %s: %s\n", path, SDL_GetError()); return NULL; }
    SDL_Surface* r = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    if (!r) return NULL;
    TexImage* t = (TexImage*)calloc(1, sizeof *t);
    t->w = (u32)r->w; t->h = (u32)r->h; t->levels = 1; t->gl_format = 0;
    t->size[0] = t->w * t->h * 4;
    t->data[0] = (u8*)malloc(t->size[0]);
    for (u32 y = 0; y < t->h; y++) memcpy(t->data[0] + (size_t)y * t->w * 4, (u8*)r->pixels + (size_t)y * r->pitch, t->w * 4);
    SDL_DestroySurface(r);
    return t;
}

static u32 le32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static TexImage* load_dds(const char* path) {
    size_t n = 0;
    u8* f = (u8*)SDL_LoadFile(path, &n);
    if (!f || n < 128 || memcmp(f, "DDS ", 4)) { SDL_free(f); fprintf(stderr, "texture packs: %s: not a DDS file\n", path); return NULL; }
    u32 h = le32(f + 12), w = le32(f + 16), mips = le32(f + 28), pflags = le32(f + 80), four = le32(f + 84), bits = le32(f + 88);
    u32 off = 128, block = 0, glf = 0;
    if (!mips) mips = 1;
    if (pflags & 4) {                                            /* fourCC */
        if (four == 0x31545844u) { glf = 0x83F1; block = 8; }    /* DXT1 -> COMPRESSED_RGBA_S3TC_DXT1 */
        else if (four == 0x33545844u) { glf = 0x83F2; block = 16; }
        else if (four == 0x35545844u) { glf = 0x83F3; block = 16; }
        else if (four == 0x30315844u && n >= 148) {              /* DX10 */
            u32 dxgi = le32(f + 128);
            off = 148;
            if (dxgi == 71 || dxgi == 72) { glf = 0x83F1; block = 8; }
            else if (dxgi == 74 || dxgi == 75) { glf = 0x83F2; block = 16; }
            else if (dxgi == 77 || dxgi == 78) { glf = 0x83F3; block = 16; }
            else if (dxgi == 98 || dxgi == 99) { glf = 0x8E8C; block = 16; }   /* BC7 -> COMPRESSED_RGBA_BPTC_UNORM */
            else if (dxgi == 28 || dxgi == 29) { glf = 0; block = 0; }         /* R8G8B8A8 */
            else { SDL_free(f); fprintf(stderr, "texture packs: %s: DXGI format %u not supported\n", path, dxgi); return NULL; }
        } else { SDL_free(f); fprintf(stderr, "texture packs: %s: format not supported\n", path); return NULL; }
    } else if (!(pflags & 0x40) || bits != 32) {
        SDL_free(f); fprintf(stderr, "texture packs: %s: only BC1 / BC2 / BC3 / BC7 or 32-bit DDS\n", path); return NULL;
    }
    TexImage* t = (TexImage*)calloc(1, sizeof *t);
    t->w = w; t->h = h; t->gl_format = glf;
    u32 rmask = le32(f + 92), bmask = le32(f + 100);
    for (u32 l = 0, lw = w, lh = h; l < mips && l < TEX_MAX_LEVELS; l++) {
        size_t sz = block ? (size_t)((lw + 3) / 4) * ((lh + 3) / 4) * block : (size_t)lw * lh * 4;
        if (off + sz > n) break;
        t->data[l] = (u8*)malloc(sz);
        memcpy(t->data[l], f + off, sz);
        if (!block && rmask == 0x00FF0000u && bmask == 0xFFu)      /* BGRA in memory -> RGBA */
            for (size_t i = 0; i < sz; i += 4) { u8 x = t->data[l][i]; t->data[l][i] = t->data[l][i + 2]; t->data[l][i + 2] = x; }
        t->size[l] = (u32)sz;
        t->levels = l + 1;
        off += sz;
        if (lw > 1) lw >>= 1;
        if (lh > 1) lh >>= 1;
    }
    SDL_free(f);
    if (!t->levels) { free(t); return NULL; }
    return t;
}

const TexImage* texpack_find(u64 hash) {
    for (u32 i = 0; i < g_nent; i++) {
        Entry* e = &g_ent[i];
        if (e->hash != hash) continue;
        if (!e->img && !e->failed) {
            const char* dot = strrchr(e->path, '.');
            e->img = SDL_strcasecmp(dot, ".dds") ? load_png(e->path) : load_dds(e->path);
            if (!e->img) e->failed = true;
        }
        if (e->img) st_hits++;
        return e->img;
    }
    return NULL;
}

/* dumping: one file per hash; an address whose contents keep changing is dropped after 4 changes */
void texpack_dump(u64 hash, u32 addr, const u8* rgba, u32 w, u32 h, u32 fmt) {
    if (!g_dump) return;
    static struct { u32 addr, changes; u64 last; } seen_addr[4096];
    u32 s = (addr >> 5) & 4095;
    if (seen_addr[s].addr == addr) {
        if (seen_addr[s].last != hash) { seen_addr[s].changes++; seen_addr[s].last = hash; }
        if (seen_addr[s].changes > 4) return;
    } else { seen_addr[s].addr = addr; seen_addr[s].changes = 0; seen_addr[s].last = hash; }
    static u64* done;
    static u32 ndone, capdone;
    for (u32 i = 0; i < ndone; i++) if (done[i] == hash) return;
    if (ndone == capdone) { capdone = capdone ? 2 * capdone : 1024; done = (u64*)realloc(done, capdone * sizeof *done); }
    done[ndone++] = hash;
    char path[256];
    snprintf(path, sizeof path, "texdump/tex_%ux%u_%u_%016llx.png", w, h, fmt, (unsigned long long)hash);
    SDL_Surface* srf = SDL_CreateSurfaceFrom((int)w, (int)h, SDL_PIXELFORMAT_RGBA32, (void*)rgba, (int)w * 4);
    if (srf) { if (SDL_SavePNG(srf, path)) st_dumped++; SDL_DestroySurface(srf); }
}

void texpack_report(void) {
    if (g_nent || st_dumped) printf("texture packs: %u replacements known, %llu uploads replaced, %llu dumped\n", g_nent,
                                    (unsigned long long)st_hits, (unsigned long long)st_dumped);
}
