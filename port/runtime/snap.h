/* Savestates: the whole machine (CPU, RAM, ARAM, TMEM, every device module's state, pending events) to a file
   and back. Same build only (no version migration). Rendered output is not saved: the EFB refills on the next
   frame and textures are re-decoded from RAM. Also the basis for rollback netcode (phase 7, net.c): the same
   state can go to a memory buffer (SnapBuf) instead of a file. */
#ifndef SNC_SNAP_H
#define SNC_SNAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* a savestate in memory; `mark` = the buffer offset where each part of the state ends (net.c hashes them
   separately, so a difference names the part) */
#define SNAP_PARTS 16
typedef struct {
    unsigned char* p;
    size_t len, cap;
    size_t mark[SNAP_PARTS];
    int nmark;
} SnapBuf;

typedef struct {
    FILE* f;               /* file target, or NULL: the memory buffer `mem` */
    bool load;
    bool ok;
    SnapBuf* mem;
    size_t pos;            /* read position in `mem` when loading */
} Snap;

void snap_io(Snap* s, void* p, size_t n);
#define SNAP(s, v) snap_io((s), &(v), sizeof(v))

bool snap_save(const char* path);
bool snap_load(const char* path);
bool snap_mem_save(SnapBuf* b);
bool snap_mem_load(SnapBuf* b);
extern const char* const g_snap_part_names[SNAP_PARTS];

/* set while a state is saved only to be hashed / compared between processes (net.c): modules write 0 where they
   would save a host pointer, so two processes' states have equal bytes when their guest states are equal */
extern bool g_snap_hashing;
/* set while net.c saves / loads its fast state: no RAM, ARAM, TMEM, renderer registers (it keeps RAM / ARAM itself) */
extern bool g_snap_fast;
bool snap_mem_save_fast(SnapBuf* b);
bool snap_mem_load_fast(SnapBuf* b);

/* per-module state (defined in each module) */
void machine_snap(Snap* s);
void guest_snap(Snap* s);
void hw_snap(Snap* s);
void dsp_snap(Snap* s);
void ax_snap(Snap* s);
void exi_snap(Snap* s);
void registry_snap(Snap* s);
void di_snap(Snap* s);
void vi_snap(Snap* s);
void ai_snap(Snap* s);
void si_snap(Snap* s);
void gx_snap(Snap* s);
void gfx_snap(Snap* s);

#endif
