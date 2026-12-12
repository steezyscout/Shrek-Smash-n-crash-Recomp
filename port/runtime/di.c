/* DVD interface (0xCC006000) reading the player's own disc image, plus the boot state the IPL and the disc's
   apploader leave in memory. Behaviour as Dolphin's HW/DVD/DVDInterface.cpp and Boot_BS2Emu.cpp.
   Registers (32-bit): +00 DISR (0 BRK, 1 DE mask, 2 DE int, 3 TC mask, 4 TC int, 5 BRK mask, 6 BRK int),
   +04 DICVR (0 cover open, 1 mask, 2 int), +08/+0C/+10 command buffer, +14 DMA address, +18 DMA length,
   +1C DICR (0 TSTART, 1 DMA, 2 write), +20 immediate buffer, +24 DICFG. */
#include "machine.h"
#include <time.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE* g_iso;
static struct { u32 sr, cvr, cmd[3], mar, len, cr, imm, cfg; } di;
static u64 g_reads, g_read_bytes;

static void update_int(void) {
    u32 s = di.sr, c = di.cvr;
    bool on = ((s >> 1) & (s >> 2) & 1) || ((s >> 3) & (s >> 4) & 1) || ((s >> 5) & (s >> 6) & 1) ||
              ((c >> 1) & (c >> 2) & 1);
    if (on) pi_raise(INT_DI); else pi_clear(INT_DI);
}

/* The port's own game folder (tools/import_game.py; the disc image is not needed after the import): game.txt lists
   the disc regions (system area, FST, DOL, every file) and the files that hold them; a read at a disc offset is
   served from those (gaps, e.g. the apploader the port does not run: zeros). */
static struct {
    bool on;
    int n;
    struct { u64 off, size; FILE* f; } r[64];
} gd;

static bool gamedir_open(const char* dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/game.txt", dir);
    FILE* t = fopen(path, "r");
    if (!t) return false;
    static const char* const SYS[][2] = {{"boot", "boot.bin"}, {"bi2", "bi2.bin"}, {"fst", "fst.bin"}, {"dol", "main.dol"}};
    char line[1100], a[64], name[1024];
    unsigned long long off, size;
    gd.n = 0;
    while (fgets(line, sizeof line, t) && gd.n < 64) {
        line[strcspn(line, "\r\n")] = 0;
        int pos = 0;
        if (sscanf(line, "sys %63s %llx %llx", a, &off, &size) == 3) {
            for (int k = 0; k < 4; k++)
                if (!strcmp(a, SYS[k][0])) {
                    snprintf(path, sizeof path, "%s/sys/%s", dir, SYS[k][1]);
                    gd.r[gd.n].f = fopen(path, "rb");
                    gd.r[gd.n].off = off; gd.r[gd.n].size = size;
                    if (gd.r[gd.n].f) gd.n++;
                }
        } else if (sscanf(line, "file %llx %llx %63s %n", &off, &size, a, &pos) == 3 && pos) {
            snprintf(name, sizeof name, "%s", line + pos);
            snprintf(path, sizeof path, "%s/files/%s", dir, name);
            gd.r[gd.n].f = fopen(path, "rb");
            if (!gd.r[gd.n].f) { fprintf(stderr, "game folder: missing %s\n", path); fclose(t); return false; }
            gd.r[gd.n].off = off; gd.r[gd.n].size = size;
            gd.n++;
        }
    }
    fclose(t);
    gd.on = gd.n > 0;
    if (gd.on) fprintf(stderr, "[di] game folder %s (%d regions)\n", dir, gd.n);
    return gd.on;
}

static bool disc_read(u64 off, u8* dst, u32 n) {
    if (!gd.on) {
        if (!g_iso || fseeko64(g_iso, (off64_t)off, SEEK_SET) != 0) return false;
        return fread(dst, 1, n, g_iso) == n;
    }
    while (n) {
        int hit = -1;
        u64 next = ~0ull;
        for (int i = 0; i < gd.n; i++) {
            if (off >= gd.r[i].off && off < gd.r[i].off + gd.r[i].size) { hit = i; break; }
            if (gd.r[i].off > off && gd.r[i].off < next) next = gd.r[i].off;
        }
        u32 k;
        if (hit >= 0) {
            u64 left = gd.r[hit].off + gd.r[hit].size - off;
            k = (u32)(left < n ? left : n);
            if (fseeko64(gd.r[hit].f, (off64_t)(off - gd.r[hit].off), SEEK_SET) != 0 || fread(dst, 1, k, gd.r[hit].f) != k)
                return false;
        } else {                                                        /* between regions: zeros */
            u64 left = next - off;
            k = (u32)(left < n ? left : n);
            memset(dst, 0, k);
        }
        off += k; dst += k; n -= k;
    }
    return true;
}

/* Content packs (SNC_PACKS=<dir>, written by tools/packbuild.py): an overlay on Packfile.dat. Its table area comes
   from packfile_table.bin; reads from Packfile.dat + EXT on (past the end of the disc image) come from
   packfile_ext.bin; Packfile.dat's FST length is raised at boot to cover them. The disc image is never written. */
static struct {
    bool on;
    u64 pak, old_len, new_len, table_len, ext;
    u8* table;
    FILE* extf;
} vfs;

static void vfs_init(void) {
    const char* dir = getenv("SNC_PACKS");
    if (!dir || !*dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/vfs.txt", dir);
    FILE* f = fopen(path, "r");
    if (!f) { fprintf(stderr, "packs: no %s; no packs\n", path); return; }
    char line[256];
    unsigned long long a = 0, b = 0, c = 0, d = 0, e = 0;
    bool ok = false;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "packfile %llx %llx %llx %llx %llx", &a, &b, &c, &d, &e) == 5) ok = true;
    fclose(f);
    if (!ok) { fprintf(stderr, "packs: %s has no packfile line\n", path); return; }
    vfs.pak = a; vfs.old_len = b; vfs.new_len = c; vfs.table_len = d; vfs.ext = e;
    snprintf(path, sizeof path, "%s/packfile_table.bin", dir);
    f = fopen(path, "rb");
    vfs.table = (u8*)malloc((size_t)vfs.table_len);
    if (!f || !vfs.table || fread(vfs.table, 1, (size_t)vfs.table_len, f) != vfs.table_len) {
        fprintf(stderr, "packs: cannot read %s\n", path);
        if (f) fclose(f);
        return;
    }
    fclose(f);
    snprintf(path, sizeof path, "%s/packfile_ext.bin", dir);
    vfs.extf = fopen(path, "rb");
    if (!vfs.extf) { fprintf(stderr, "packs: cannot open %s\n", path); return; }
    vfs.on = true;
    fprintf(stderr, "packs: Packfile.dat overlay from %s (table %llX bytes, %llX bytes of new data)\n", dir,
            (unsigned long long)vfs.table_len, (unsigned long long)(vfs.new_len - vfs.ext));
}

static bool iso_read_raw(u64 off, u8* dst, u32 n);
/* reads go through a host buffer and are then copied into guest RAM with a normal user-mode write: netplay's fast
   state (net.c) finds changed RAM pages with the OS write watch, and a file read straight into the buffer (the C
   library hands large ones to ReadFile = a kernel write) might not be seen there */
static bool iso_read(u64 off, u8* dst, u32 n) {
    static u8 tmp[1u << 20];
    while (n) {
        u32 k = n < sizeof tmp ? n : (u32)sizeof tmp;
        if (!iso_read_raw(off, tmp, k)) return false;
        memcpy(dst, tmp, k);
        off += k; dst += k; n -= k;
    }
    return true;
}
static bool iso_read_raw(u64 off, u8* dst, u32 n) {
    if (!vfs.on) return disc_read(off, dst, n);
    u64 t0 = vfs.pak, t1 = vfs.pak + vfs.table_len, e0 = vfs.pak + vfs.ext, e1 = vfs.pak + vfs.new_len;
    while (n) {
        u32 k;
        if (off >= t0 && off < t1) {                                   /* the new table */
            k = (u32)(t1 - off < n ? t1 - off : n);
            memcpy(dst, vfs.table + (off - t0), k);
        } else if (off >= e0 && off < e1) {                            /* the packs' data */
            k = (u32)(e1 - off < n ? e1 - off : n);
            if (fseeko64(vfs.extf, (off64_t)(off - e0), SEEK_SET) != 0 || fread(dst, 1, k, vfs.extf) != k)
                return false;
        } else {                                                       /* the disc, up to the next region */
            u64 lim = off + n;
            if (off < t0 && lim > t0) lim = t0;
            if (off < e0 && lim > e0) lim = e0;
            k = (u32)(lim - off);
            if (!disc_read(off, dst, k)) return false;
        }
        off += k; dst += k; n -= k;
    }
    return true;
}

/* Packfile.dat's FST entry (12-byte entries: flags | name offset, disc offset, length): raise its length */
static void vfs_patch_fst(CPUState* c, u32 fst) {
    if (!vfs.on) return;
    u32 n = mem_read32(c, fst + 8);
    for (u32 i = 1; i < n && i < 100000; i++) {
        u32 e = fst + 12 * i;
        if (mem_read32(c, e) >> 24) continue;                         /* directory */
        if (mem_read32(c, e + 4) == (u32)vfs.pak && mem_read32(c, e + 8) == (u32)vfs.old_len) {
            mem_write32(c, e + 8, (u32)vfs.new_len);
            fprintf(stderr, "packs: Packfile.dat (FST entry %u) length %llX -> %llX\n", i,
                    (unsigned long long)vfs.old_len, (unsigned long long)vfs.new_len);
            return;
        }
    }
    fprintf(stderr, "packs: Packfile.dat not found in the FST (another disc?); overlay off\n");
    vfs.on = false;
}

static void complete(u64 now, u32 arg) {
    (void)now; (void)arg;
    di.cr &= ~1u;
    di.sr |= 0x10;                       /* TC interrupt */
    update_int();
}

static void execute(void) {
    CPUState* c = g_m.cpu;
    u32 op = di.cmd[0] >> 24;
    u32 bytes = 0;
    if (g_m.trace_io && op != 0xA8)
        fprintf(stderr, "[di] command %08X %08X %08X (pc %08X)\n", di.cmd[0], di.cmd[1], di.cmd[2], c->pc);
    switch (op) {
    case 0x12: {                          /* inquiry: drive revision (values as Dolphin) */
        u32 a = di.mar | 0x80000000u;
        mem_write32(c, a, 0x00000002u);
        mem_write32(c, a + 4, 0x20060526u);
        mem_write32(c, a + 8, 0x41000000u);
        bytes = di.len;
        break;
    }
    case 0xA8: {                          /* read: offset cmd1 << 2, length cmd2 (0xA8000040: disc ID) */
        u64 off = (di.cmd[0] & 0xFF) == 0x40 ? 0 : (u64)di.cmd[1] << 2;
        u32 n = di.len;
        u32 a = phys(di.mar);
        struct timespec t0, t1; timespec_get(&t0, TIME_UTC);
        bool rok = a + n <= c->ram_size && iso_read(off, c->ram + a, n);
        timespec_get(&t1, TIME_UTC);
        {   extern u64 g_spk_disc_ns, g_spk_disc_bytes; extern u32 g_spk_disc_n;   /* (vi.c SNC_SPIKELOG) */
            g_spk_disc_ns += (u64)((t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec)); g_spk_disc_bytes += n; g_spk_disc_n++; }
        if (!rok)
            fprintf(stderr, "[di] read failed: offset %llX length %X to %08X\n", (unsigned long long)off, n, di.mar);
        g_reads++; g_read_bytes += n;
        if (g_m.trace_io) fprintf(stderr, "[di] read %08llX +%X -> %08X\n", (unsigned long long)off, n, di.mar);
        {   /* SNC_DILOG=path (tests): every disc read - offset, length */
            static FILE* lg; static int on = -1;
            if (on < 0) { const char* e = getenv("SNC_DILOG"); on = e && *e && (lg = fopen(e, "w")) != NULL; }
            if (on) { fprintf(lg, "%llX %X field %llu guest %.3f%c", (unsigned long long)off, n, (unsigned long long)vi_fields(), (double)g_m.cycles / CPU_HZ, 10); fflush(lg); }
        }
        bytes = n;
        break;
    }
    case 0xAB: break;                     /* seek */
    case 0xE0: di.imm = 0; break;         /* request error: none */
    case 0xE1: case 0xE2: di.imm = 0; break;   /* audio streaming: not used by the game */
    case 0xE3: break;                     /* stop motor */
    case 0xE4: break;                     /* audio buffer config */
    default:
        fprintf(stderr, "[di] unknown command %08X %08X %08X (pc %08X)\n", di.cmd[0], di.cmd[1], di.cmd[2], c->pc);
        break;
    }
    if (di.cr & 2) { di.mar += bytes; di.len -= bytes < di.len ? bytes : di.len; }
    /* rough drive timing: 0.1 ms + 3 MB/s - the loading screens waited on it with everything already here (user
       2026-11-28: "Remove built in wait time in loading screens (maybe setting to restore it. Should be ignored
       online)"): Fast Loading (Options > Video, on by default) reads at about 120 MB/s, 10 us a read; an online
       session keeps the drive's own timing */
    bool settings_fast_loading(void), net_in_session(void);
    bool fast = settings_fast_loading() && !net_in_session();
    m_schedule(fast ? 4860 + (u64)bytes * 4 : 48600 + (u64)bytes * 162, complete, 0);
}

u32 di_read(u32 off) {
    switch (off) {
    case 0x00: return di.sr;
    case 0x04: return di.cvr;
    case 0x08: return di.cmd[0];
    case 0x0C: return di.cmd[1];
    case 0x10: return di.cmd[2];
    case 0x14: return di.mar;
    case 0x18: return di.len;
    case 0x1C: return di.cr;
    case 0x20: return di.imm;
    case 0x24: return di.cfg;
    default: return 0;
    }
}

void di_write(u32 off, u32 v) {
    switch (off) {
    case 0x00:
        di.sr = (di.sr & 0x54u & ~(v & 0x54u)) | (v & 0x2Bu);     /* ints write-1-to-clear; masks, BRK */
        update_int();
        break;
    case 0x04: di.cvr = (di.cvr & 5u & ~(v & 4u)) | (v & 2u); update_int(); break;
    case 0x08: di.cmd[0] = v; break;
    case 0x0C: di.cmd[1] = v; break;
    case 0x10: di.cmd[2] = v; break;
    case 0x14: di.mar = v & 0x03FFFFE0u; break;
    case 0x18: di.len = v & 0xFFFFFFE0u; break;
    case 0x1C: di.cr = v & 7u; if (v & 1) execute(); break;
    case 0x20: di.imm = v; break;
    default: break;
    }
}

/* What the IPL and the apploader leave (Dolphin's EmulatedBS2_GC / SetupGCMemory; the standard apploader puts
   the FST at the top of RAM and BI2 below it, arena high = BI2). */
bool di_boot(const char* iso_path) {
    CPUState* c = g_m.cpu;
    memset(&di, 0, sizeof di);
    di.cfg = 1;
    m_register_event(complete, "di_complete");
    /* a game folder (tools/import_game.py) or, for development, a disc image */
    if (!gamedir_open(iso_path)) {
        g_iso = fopen(iso_path, "rb");
        if (!g_iso) { fprintf(stderr, "cannot open the game folder or disc image %s\n", iso_path); return false; }
    }
    vfs_init();
    u8 hdr[0x440];
    if (!iso_read(0, hdr, sizeof hdr)) return false;
    memcpy(c->ram, hdr, 0x20);                                         /* disc ID at 0x80000000 */
    u32 fst_off = ((u32)hdr[0x424] << 24) | (hdr[0x425] << 16) | (hdr[0x426] << 8) | hdr[0x427];
    u32 fst_size = ((u32)hdr[0x428] << 24) | (hdr[0x429] << 16) | (hdr[0x42A] << 8) | hdr[0x42B];
    u32 fst_max = ((u32)hdr[0x42C] << 24) | (hdr[0x42D] << 16) | (hdr[0x42E] << 8) | hdr[0x42F];
    if (fst_max < fst_size) fst_max = fst_size;
    u32 top = GC_RAM_BASE + SNC_GAME_RAM;                /* top of the game's 24 MB (registry RAM lies above) */
    u32 fst = (top - fst_max) & ~31u;
    u32 bi2 = fst - 0x2000;
    if (!iso_read(fst_off, c->ram + (fst - GC_RAM_BASE), fst_size)) return false;
    if (!iso_read(0x440, c->ram + (bi2 - GC_RAM_BASE), 0x2000)) return false;
    vfs_patch_fst(c, fst);
    mem_write32(c, 0x80000020u, 0x0D15EA5Eu);
    mem_write32(c, 0x80000024u, 1);
    mem_write32(c, 0x80000028u, SNC_GAME_RAM);
    mem_write32(c, 0x8000002Cu, 0x10000006u);            /* console type: latest devkit, as Dolphin */
    mem_write32(c, 0x80000030u, 0);
    mem_write32(c, 0x80000034u, bi2);                    /* arena high */
    mem_write32(c, 0x80000038u, fst);
    mem_write32(c, 0x8000003Cu, fst_max);
    mem_write32(c, 0x800000CCu, 1);                      /* video mode from the IPL: PAL */
    mem_write32(c, 0x800000D0u, 0x01000000u);            /* ARAM size */
    mem_write32(c, 0x800000F4u, bi2);
    mem_write32(c, 0x800000F8u, 0x09A7EC80u);            /* bus clock */
    mem_write32(c, 0x800000FCu, 0x1CF7C580u);            /* CPU clock */
    fprintf(stderr, "[di] disc %.6s: FST %X bytes at %08X, BI2 %08X\n", (char*)hdr, fst_size, fst, bi2);
    return true;
}

#include "snap.h"
void di_snap(Snap* s) { SNAP(s, di); SNAP(s, g_reads); SNAP(s, g_read_bytes); }
