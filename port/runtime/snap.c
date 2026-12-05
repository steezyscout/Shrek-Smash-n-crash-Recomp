#include "snap.h"

#include "gfx.h"
#include "machine.h"
#include "registry.h"

#include <stdlib.h>
#include <string.h>

#define SNAP_MAGIC 0x534E4331u        /* 'SNC1' */
#define SNAP_REG_MAGIC 0x52454734u    /* 'REG4': registry + behaviours + used registry RAM (0x83000000); older tails = no tail */

bool g_snap_hashing;
bool g_snap_fast;
const char* const g_snap_part_names[SNAP_PARTS] = {"header", "machine", "guest", "hw", "dsp+aram", "ax", "exi", "di",
                                                   "vi", "ai", "si", "gx", "gfx", "ram", "tmem", "registry"};

void snap_io(Snap* s, void* p, size_t n) {
    if (!s->ok) return;
    if (s->f) {
        size_t k = s->load ? fread(p, 1, n, s->f) : fwrite(p, 1, n, s->f);
        if (k != n) s->ok = false;
        return;
    }
    SnapBuf* b = s->mem;
    if (s->load) {
        if (s->pos + n > b->len) { s->ok = false; return; }
        memcpy(p, b->p + s->pos, n);
        s->pos += n;
        return;
    }
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : (64u << 20);
        while (cap < b->len + n) cap *= 2;
        unsigned char* q = (unsigned char*)realloc(b->p, cap);
        if (!q) { s->ok = false; return; }
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->len, p, n);
    b->len += n;
}

/* the end of a part (memory targets only: where it ends in the buffer) */
static void mark(Snap* s, int i) {
    if (!s->mem || s->load || i >= SNAP_PARTS) return;
    s->mem->mark[i] = s->mem->len;
    s->mem->nmark = i + 1;
}

/* the state itself, the same layout for files and memory */
static bool body(Snap* s) {
    bool load = s->load;
    unsigned magic = SNAP_MAGIC;
    SNAP(s, magic);
    if (magic != SNAP_MAGIC) { fprintf(stderr, "snapshot: not a snapshot\n"); return false; }
    unsigned ram = SNC_GAME_RAM;                       /* the game's RAM (24 / 48 MB) here; registry RAM in the tail */
    SNAP(s, ram);
    if (load) {
        if (ram < 0x01800000u || ram > 0x03000000u || (ram & 0xFFFFF)) {
            fprintf(stderr, "snapshot: game RAM size %X not supported\n", ram); return false;
        }
        if (ram != SNC_GAME_RAM) fprintf(stderr, "snapshot: game RAM %u MB (was %u MB)\n", ram >> 20, SNC_GAME_RAM >> 20);
        g_game_ram = ram;
    }
    mark(s, 0);
    machine_snap(s); mark(s, 1);
    guest_snap(s); mark(s, 2);
    hw_snap(s); mark(s, 3);
    dsp_snap(s); mark(s, 4);
    ax_snap(s); mark(s, 5);
    exi_snap(s); mark(s, 6);
    di_snap(s); mark(s, 7);
    vi_snap(s); mark(s, 8);
    ai_snap(s); mark(s, 9);
    si_snap(s); mark(s, 10);
    gx_snap(s); mark(s, 11);
    /* the fast state (net.c) leaves out what it keeps itself (RAM: changed pages) and the renderer's parts */
    if (!g_snap_fast) gfx_snap(s);
    mark(s, 12);
    if (!g_snap_fast) snap_io(s, g_m.cpu->ram, SNC_GAME_RAM);
    mark(s, 13);
    if (!g_snap_fast) snap_io(s, gx_tmem, sizeof gx_tmem);
    mark(s, 14);
    /* optional tail: registry state and registry RAM (older snapshots end here: stock registry, empty registry RAM) */
    unsigned tail = SNAP_REG_MAGIC;
    if (s->ok && load) {
        bool more = s->f ? fread(&tail, 1, sizeof tail, s->f) == sizeof tail : s->pos + sizeof tail <= s->mem->len;
        if (!more) tail = 0;
        else if (!s->f) { memcpy(&tail, s->mem->p + s->pos, sizeof tail); s->pos += sizeof tail; }
    } else if (s->ok) SNAP(s, tail);
    if (s->ok && tail == SNAP_REG_MAGIC) {
        registry_snap(s);                              /* g_reg first: its allocator says how much is in use */
        u32 used = g_reg.ram_next > SNC_REG_RAM_BASE ? g_reg.ram_next - SNC_REG_RAM_BASE : 0;
        if (!g_snap_fast) {                            /* (fast state: registry RAM is guest RAM, kept by pages) */
            if (load) memset(g_m.cpu->ram + SNC_GAME_RAM, 0, g_m.cpu->ram_size - SNC_GAME_RAM);
            snap_io(s, g_m.cpu->ram + (SNC_REG_RAM_BASE - 0x80000000u), used);
        }
    } else if (s->ok && load) {
        registry_init();
        memset(g_m.cpu->ram + SNC_GAME_RAM, 0, g_m.cpu->ram_size - SNC_GAME_RAM);
        registry_guest_ready();
    }
    mark(s, 15);
    return s->ok;
}

static bool run(const char* path, bool load) {
    gfxq_sync();                                       /* render thread idle while its state is saved / replaced */
    Snap s = {fopen(path, load ? "rb" : "wb"), load, true, NULL, 0};
    if (!s.f) { fprintf(stderr, "snapshot: cannot open %s\n", path); return false; }
    bool ok = body(&s);
    fclose(s.f);
    if (load) gfxq_after_load();
    if (!ok) fprintf(stderr, "snapshot: %s failed (%s)\n", path, load ? "load" : "save");
    else fprintf(stderr, "[snap] %s %s\n", load ? "loaded" : "saved", path);
    return ok;
}

bool snap_save(const char* path) { return run(path, false); }
bool snap_load(const char* path) { return run(path, true); }

/* the same state in memory (net.c: per-tick hashes, the sync test's restore points); quiet */
bool snap_mem_save(SnapBuf* b) {
    gfxq_sync();
    b->len = 0;
    b->nmark = 0;
    Snap s = {NULL, false, true, b, 0};
    return body(&s);
}
bool snap_mem_load(SnapBuf* b) {
    gfxq_sync();
    Snap s = {NULL, true, true, b, 0};
    bool ok = body(&s);
    gfxq_after_load();
    if (!ok) fprintf(stderr, "snapshot: memory state failed (load)\n");
    return ok;
}

/* net.c fast state: no render-thread sync (the parts the render threads touch are left out) and no renderer reset
   after the load (a rollback keeps the renderer as it is); the caller syncs before it restores RAM */
bool snap_mem_save_fast(SnapBuf* b) {
    b->len = 0;
    b->nmark = 0;
    g_snap_fast = true;
    Snap s = {NULL, false, true, b, 0};
    bool ok = body(&s);
    g_snap_fast = false;
    return ok;
}
bool snap_mem_load_fast(SnapBuf* b) {
    g_snap_fast = true;
    Snap s = {NULL, true, true, b, 0};
    bool ok = body(&s);
    g_snap_fast = false;
    if (!ok) fprintf(stderr, "snapshot: fast state failed (load)\n");
    return ok;
}
