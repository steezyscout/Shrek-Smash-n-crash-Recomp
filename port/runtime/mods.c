/* The mods folder (PC_PORT_PLAN.md 6.1): packs are dropped into mods/ and work in game. At start, before anything
   reads the game, the pack folders (mods/<name>/ with a character.json or a track.json) are listed in name order (which also gives
   their character numbers 12, 13, ...) and fingerprinted (every file's path, size and modification time). If the
   fingerprint differs from mods/.cache/state.txt, the pack builder writes the Packfile.dat overlay and the registry
   manifest into mods/.cache (tools/snc_packbuild.exe when shipped, else `python tools/packbuild.py`; it reads the
   imported game, not the disc image). Then SNC_PACKS points di.c and registry.c at the cache. After a rebuild
   mods/.cache/content.txt gets the packs' CONTENT fingerprint (names and bytes, no file dates), which the online
   contract compares between PCs (hash_tree_content).

   The overlay is built even without packs: it also carries the port's own menus (Options > Video, tools/portui.py;
   PORT_UI below is part of the fingerprint - raise it when portui.py changes). A missing mods folder is created.

   SNC_MODS=<dir> uses another mods folder, SNC_MODS=none turns mods off (exact comparisons; no port menus), and an
   explicit SNC_PACKS=<prebuilt dir> skips all of this. */
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#include <direct.h>
#endif

#define MAX_PACKS 15                                     /* 4 characters, 3 tracks, 8 cups (packbuild checks each kind) */
#define PORT_UI "portui 35"                   /* the port's menus in the overlay (tools/portui.py); 35: musicfix.py */                          /* 4 characters + 3 tracks (the pack builder checks each) */

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

/* every file below dir (path relative to it, size, mtime) into the hash; dot-names skipped */
static uint64_t hash_tree(uint64_t h, const char* dir, const char* rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s%s%s", dir, *rel ? "/" : "", rel);
    DIR* d = opendir(path);
    if (!d) return h;
    char* names[512];
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < 512)
        if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    closedir(d);
    for (int i = 1; i < n; i++)                         /* sorted: the hash does not depend on listing order */
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) { char* t = names[j]; names[j] = names[j - 1]; names[j - 1] = t; }
    for (int i = 0; i < n; i++) {
        char sub[1024], full[1024];
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", names[i]);
        snprintf(full, sizeof full, "%s/%s", dir, sub);
        struct stat st;
        if (stat(full, &st) == 0) {
            h = fnv(h, sub, strlen(sub) + 1);
            if (S_ISDIR(st.st_mode)) h = hash_tree(h, dir, sub);
            else { long long sz = st.st_size, mt = st.st_mtime; h = fnv(h, &sz, sizeof sz); h = fnv(h, &mt, sizeof mt); }
        }
        free(names[i]);
    }
    return h;
}

/* the same walk, hashing each file's CONTENTS instead of its modification time: the packs' content fingerprint
   (online.c's contract compares it between PCs - two copies of one pack made at different times must match; level
   editor plan W-2). Pack folder names stay in (they give the character numbers). Only run when the overlay is
   rebuilt (or content.txt is missing), so a normal start reads no pack bytes. */
static uint64_t hash_tree_content(uint64_t h, const char* dir, const char* rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s%s%s", dir, *rel ? "/" : "", rel);
    DIR* d = opendir(path);
    if (!d) return h;
    char* names[512];
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < 512)
        if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    closedir(d);
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) { char* t = names[j]; names[j] = names[j - 1]; names[j - 1] = t; }
    static unsigned char buf[1 << 16];
    for (int i = 0; i < n; i++) {
        char sub[1024], full[1024];
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", names[i]);
        snprintf(full, sizeof full, "%s/%s", dir, sub);
        struct stat st;
        if (stat(full, &st) == 0) {
            h = fnv(h, sub, strlen(sub) + 1);
            if (S_ISDIR(st.st_mode)) h = hash_tree_content(h, dir, sub);
            else {
                long long sz = st.st_size;
                h = fnv(h, &sz, sizeof sz);
                FILE* f = fopen(full, "rb");
                size_t k;
                if (f) { while ((k = fread(buf, 1, sizeof buf, f)) > 0) h = fnv(h, buf, k); fclose(f); }
            }
        }
        free(names[i]);
    }
    return h;
}

#ifdef SNC_PLAYER
static bool exists(const char* p) { FILE* f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
/* the port's menus as the patcher built them once into menus/ */
static void use_menus(void) {
    if (exists("menus/vfs.txt")) { putenv(strdup("SNC_PACKS=menus")); putenv(strdup("SNC_PACKS_N=0")); }
    else fprintf(stderr, "mods: no menus/ folder (run the patcher again): starting without the port's menus\n");
}
/* mods/ holds at least one pack folder (character.json / track.json) */
static bool has_packs(const char* root) {
    DIR* d = opendir(root);
    if (!d) return false;
    struct dirent* e;
    bool any = false;
    while (!any && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char m[1024];
        snprintf(m, sizeof m, "%s/%s/track.json", root, e->d_name); any = exists(m);
        if (!any) { snprintf(m, sizeof m, "%s/%s/character.json", root, e->d_name); any = exists(m); }
        if (!any) { snprintf(m, sizeof m, "%s/%s/cup.json", root, e->d_name); any = exists(m); }
    }
    closedir(d);
    return any;
}
#endif

void mods_prepare(void) {
    if (getenv("SNC_PACKS")) return;                    /* a prebuilt overlay given explicitly */
    const char* root = getenv("SNC_MODS");
#ifdef SNC_PLAYER
    /* the player build (ISO patcher): the port's menus were built once by the patcher into menus/. DROP-IN PACKS (level
       editor plan W-1): when mods/ holds pack folders and the game folder has the pack builder the patcher put there
       (tools/python/python.exe, tools/scripts/packbuild.py), the overlay - menus included - is built into mods/.cache
       as in the dev build; without packs, or if that fails, menus/ as before */
    /* (also with SNC_MODS=<folder>: the level editor's Test runs a player build on its own test mods folder) */
    const bool player = exists("tools/python/python.exe") && exists("tools/scripts/packbuild.py");
    if (!root) {
        if (!has_packs("mods") || !player) { use_menus(); return; }
        root = "mods";
    }
#endif
    if (!root) root = "mods";
    if (!strcmp(root, "none")) return;
    DIR* d = opendir(root);
    if (!d) {
#ifdef _WIN32
        mkdir(root);
#else
        mkdir(root, 0777);
#endif
        d = opendir(root);
        if (!d) return;
    }
    char* packs[64];
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d)) && n < 64) {
        if (e->d_name[0] == '.') continue;
        char man[1024];
        snprintf(man, sizeof man, "%s/%s/character.json", root, e->d_name);
        FILE* f = fopen(man, "r");
        if (!f) { snprintf(man, sizeof man, "%s/%s/track.json", root, e->d_name); f = fopen(man, "r"); }
        if (!f) { snprintf(man, sizeof man, "%s/%s/cup.json", root, e->d_name); f = fopen(man, "r"); }   /* a custom cup (cups.c) */
        if (f) { fclose(f); packs[n++] = strdup(e->d_name); }
    }
    closedir(d);
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && strcmp(packs[j - 1], packs[j]) > 0; j--) { char* t = packs[j]; packs[j] = packs[j - 1]; packs[j - 1] = t; }
    if (n > MAX_PACKS) {
        fprintf(stderr, "mods: %d packs, using the first %d\n", n, MAX_PACKS);
        n = MAX_PACKS;
    }
    uint64_t h = fnv(0xCBF29CE484222325ull, PORT_UI, sizeof PORT_UI);
    for (int i = 0; i < n; i++) {
        char dir[1024];
        snprintf(dir, sizeof dir, "%s/%s", root, packs[i]);
        h = fnv(h, packs[i], strlen(packs[i]) + 1);
        h = hash_tree(h, dir, "");
    }
    FILE* uv = fopen("game/usa_voices/list.txt", "rb");
    if (uv) fclose(uv);
    if (uv)                                               /* USA voice lines put back (tools/usavoices.py import): rebuild when imported */
        h = hash_tree(h, "game/usa_voices", "");
    char cache[1024], state_path[1024], want[64], have[64] = "";
    snprintf(cache, sizeof cache, "%s/.cache", root);
    snprintf(state_path, sizeof state_path, "%s/state.txt", cache);
    snprintf(want, sizeof want, "%016llx", (unsigned long long)h);
    FILE* sf = fopen(state_path, "r");
    if (sf) { if (!fgets(have, sizeof have, sf)) have[0] = 0; fclose(sf); have[strcspn(have, "\r\n")] = 0; }
    if (strcmp(have, want)) {
        char cmd[8192];
        FILE* exe = fopen("tools/snc_packbuild.exe", "rb");
        int k = exe ? snprintf(cmd, sizeof cmd, "\"tools\\snc_packbuild.exe\" --out \"%s\"", cache)
                    : snprintf(cmd, sizeof cmd, "python tools/packbuild.py --out \"%s\"", cache);
        if (exe) fclose(exe);
#ifdef SNC_PLAYER
        if (player)                                     /* (the patcher's Python and scripts; the offline build keeps the game's own Multiplayer menu) */
            k = snprintf(cmd, sizeof cmd, "\"\"tools\\python\\python.exe\" \"tools\\scripts\\packbuild.py\" --game game%s --out \"%s\"",
#ifdef SNC_ONLINE
                         "",
#else
                         " --no-online",
#endif
                         cache);
#endif
        for (int i = 0; i < n && k < (int)sizeof cmd - 1100; i++) k += snprintf(cmd + k, sizeof cmd - k, " \"%s/%s\"", root, packs[i]);
#ifdef SNC_PLAYER
        if (player && k < (int)sizeof cmd - 2) { cmd[k++] = '"'; cmd[k] = 0; }   /* (cmd /c: the whole line quoted once more) */
#endif
        fprintf(stderr, "mods: %d pack(s) / port menus changed, building the overlay: %s\n", n, cmd);
        remove(state_path);
        int rc = system(cmd);
        if (rc != 0) {
            fprintf(stderr, "mods: the pack builder failed (%d); starting without mods\n", rc);
            for (int i = 0; i < n; i++) free(packs[i]);
#ifdef SNC_PLAYER
            if (player) use_menus();
#endif
            return;
        }
        if ((sf = fopen(state_path, "w"))) { fprintf(sf, "%s\n", want); fclose(sf); }
        char cp[1100]; snprintf(cp, sizeof cp, "%s/content.txt", cache);
        remove(cp);                                       /* (made again below) */
    } else fprintf(stderr, "mods: %d pack(s), overlay up to date\n", n);
    {   /* the content fingerprint (hash_tree_content), when the overlay was rebuilt or the file is missing */
        char cp[1100]; snprintf(cp, sizeof cp, "%s/content.txt", cache);
        FILE* cf = fopen(cp, "r");
        if (cf) fclose(cf);
        else {
            uint64_t c = fnv(0xCBF29CE484222325ull, PORT_UI, sizeof PORT_UI);
            for (int i = 0; i < n; i++) {
                char dir[1024];
                snprintf(dir, sizeof dir, "%s/%s", root, packs[i]);
                c = fnv(c, packs[i], strlen(packs[i]) + 1);
                c = hash_tree_content(c, dir, "");
            }
            if ((cf = fopen(cp, "w"))) { fprintf(cf, "%016llx\n", (unsigned long long)c); fclose(cf); }
            fprintf(stderr, "mods: content fingerprint %016llx\n", (unsigned long long)c);
        }
    }
    for (int i = 0; i < n; i++) {
        fprintf(stderr, "mods:   %s\n", packs[i]);
        char dir[1024]; snprintf(dir, sizeof dir, "%s/%s", root, packs[i]);
        void itemodds_load(const char*); itemodds_load(dir);    /* a track pack's item odds (itemodds.c) */
        void botroute_load(const char*); botroute_load(dir);    /* its racing-line splits (botroute.c) */
        void botloose_load(const char*); botloose_load(dir);    /* its racing line's looseness (botloose.c) */
        void botloop_load(const char*); botloop_load(dir);      /* its loops (botloop.c) */
        void movehit_load(const char*); movehit_load(dir);      /* its movers that launch karts (movehit.c) */
        void packsizes_load(const char*); packsizes_load(dir);  /* its sizes and walking trolls (packsizes.c) */
        void respawn_load(const char*); respawn_load(dir);      /* its respawn points and surfaces (respawn.c) */
        void surfaces_load(const char*); surfaces_load(dir);    /* its Custom surfaces (surfaces.c) */
        free(packs[i]);
    }
    char env[1100];
    snprintf(env, sizeof env, "SNC_PACKS=%s", cache);
    putenv(strdup(env));
    snprintf(env, sizeof env, "SNC_PACKS_N=%d", n);   /* 0: only the port's menus (harness.c keeps 24 MB RAM) */
    putenv(strdup(env));
}
