/* Online play, stage A (PC_PORT_PLAN.md 7.8 / 7.9 step 6): the lobby, drawn by the port over the game's MULTIPLAYER
   screen (tools/portui.py: Local / LAN / Host / Join; settings.c opens the pages here).

   - HOST: a lobby on UDP port 7100 (SNC_ONLINE_PORT). It answers LAN searches, takes up to 3 players (JOIN),
     refuses another version of the port, another game or other mods (the contract, below), shows the players and
     their ping; Start Game (2+ players) hands every PC the session (token, key, player number) and they all start it.
   - LAN: searches this network (broadcast every second) and lists the games found; A joins one.
   - JOIN: an address typed in (IP or name, ":port" optional; Ctrl+V pastes), for games over the internet (the host
     forwards UDP port 7100 on its router; nobody else needs to).
   - In a lobby (as a player who joined): the players, "waiting for the host"; B leaves.
   The game gets no controller input while a page is open; Esc / B closes it.

   THE SESSION: every PC restarts the port as a session (online_start: the same program, the same arguments, the
   environment below) and the game starts from power-on on all of them at once - the same start state with no
   game data sent: SNC_NETPLAY (player number, the host's address; the others' through the host: SNC_NETSTAR,
   netsock.c relays), SNC_NETKEY / SNC_NETTOKEN (packets of strangers are ignored), no memory card (every PC must
   have the same one: a card of its own would give each PC its own save, unlocks and options), 60 Hz. Player 1
   (the host) drives the game's menus, each player picks a character on their own controller (port = player).

   TESTS (trial/net/lobby_test.sh): SNC_ONLINE_AUTO=host:<players> starts the game once that many are in the lobby;
   =join:<address> connects to it as the Join page opens; =lan joins the first LAN game found. The session started
   gets SNC_ONLINE_PRESS as its press script (the lobby's own SNC_PRESS is dropped: it walked to the lobby).

   THE CONTRACT: three hashes - the port program (its .exe file), the imported game (game/game.txt: the disc's files
   with their sha1) and the mods overlay (mods/.cache/state.txt: the packs + the port's menus). A different one ->
   the host refuses the player and says which. */
#define _WIN32_WINNT 0x0A00                   /* compressapi.h: Windows 8 and later */
#include <winsock2.h>
#include <ws2tcpip.h>

#include "machine.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input.h"
#include "snap.h"
#include <stddef.h>

int uid_begin(int w, int h);
void uid_rect(int x, int y, int w, int h, int radius, unsigned rgb, unsigned border_rgb, int border_w);
void uid_text(int x, int y, int w, int h, const char* s, int px, int bold, unsigned rgb, int align, int symbol);
void uid_alpha_rect(int x, int y, int w, int h, int a);
const unsigned char* uid_end(void);
void gfx_ui_overlay(const u8* bgra, int w, int h, bool on);
bool gfx_window_to_game(float wx, float wy, float* gx, float* gy);

#define LPORT_DEFAULT 7100
#define LMAGIC 0x4C434E53u                     /* "SNCL" */
#define LVERSION 1
#define MAXP 4
enum { L_DISCOVER = 1, L_OFFER, L_JOIN, L_LOBBY, L_REFUSE, L_PING, L_LEAVE, L_START, L_START_ACK, L_CLOSE };
enum { R_FULL = 1, R_EXE, R_GAME, R_MODS, R_STARTED, R_LANONLY };
static bool g_host_online;                     /* the host lobby's LAN / Online switch: Online = joins from anywhere */
static bool private_addr(const struct sockaddr_in* a) {   /* this network (or this PC) */
    u32 ip = ntohl(a->sin_addr.s_addr);
    return (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 || (ip >> 24) == 127 || (ip >> 16) == 0xA9FE;
}
enum { P_NONE, P_LAN, P_HOST, P_JOIN, P_CLIENT, P_PAUSE };
static bool g_pause_host, g_pause_leave;
static int g_pause_all;                        /* ticks of START still to give the game (Pause for Everyone) */

typedef struct { u32 magic; u16 version; u8 type, a; u32 b, c; u64 d, e, f; } LHead;   /* 40 bytes, host order */

static int g_page;
static bool g_fresh;                           /* a page just opened: the press that opened it is still held */
static bool g_dirty;
static int g_sel;
static char g_status[160];
static unsigned g_status_col;
static SOCKET g_ls = INVALID_SOCKET;
static int g_lport = LPORT_DEFAULT;
static u64 g_cexe, g_cgame, g_cmods;           /* the contract */
static bool g_wsa;

/* host */
typedef struct { bool used; struct sockaddr_in addr; u64 seen_us; double ping; u32 nonce; bool acked; } Peer;
static Peer g_peers[MAXP];                     /* [0] = the host itself */
static bool g_starting;
static u64 g_start_us;
static u32 g_token;
static u64 g_key;
/* LAN search */
typedef struct { struct sockaddr_in addr; u64 seen_us; int players, max, state; } Found;
static Found g_found[16];
static int g_nfound;
/* join / client */
static char g_addr_text[96];
static struct sockaddr_in g_host;
static bool g_connected;
static int g_my_slot, g_lobby_np;
static double g_lobby_ping[MAXP];
static u64 g_last_lobby_us, g_join_sent_us;

static u64 now_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (u64)((double)c.QuadPart * 1e6 / (double)f.QuadPart);
}
static u64 fnv(u64 h, const void* p, size_t n) {
    const u8* b = (const u8*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}
static u64 hash_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    u64 h = 1469598103934665603ull;
    static u8 buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) h = fnv(h, buf, n);
    fclose(f);
    return h;
}
static void contract(void) {
    if (g_cexe) return;
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    g_cexe = hash_file(exe);
#ifdef SNC_PLAYER
    /* the online ISO patcher compiles the program on every PC (not byte-identical: folder names in its line
       tables): it writes port_id.txt, the id of what it built (the same patcher + the same disc = the same game) */
    if (hash_file("port_id.txt")) g_cexe = hash_file("port_id.txt");
#endif
    g_cgame = hash_file("game/game.txt");
    /* the mods: their content fingerprint (mods.c content.txt: names and bytes, not file dates - the same pack copied
       at different times matches; level editor plan W-2), else the old fingerprint state.txt (a prebuilt overlay) */
    const char* packs = getenv("SNC_PACKS");
    char p[1024];
    snprintf(p, sizeof p, "%s/content.txt", packs ? packs : "");
    g_cmods = packs ? hash_file(p) : 0x11;
    if (packs && !g_cmods) { snprintf(p, sizeof p, "%s/state.txt", packs); g_cmods = hash_file(p); }
}

/* online_log.txt: the lobby's connection log (what this PC sent, what arrived and from where, every message on the
   screen) - for finding why players cannot connect (the session log of net.c goes to the same file) */
#include <stdarg.h>
#include <time.h>
static void olog(const char* fmt, ...) {
    FILE* f = fopen("online_log.txt", "a");
    if (!f) return;
    time_t now = time(NULL);
    struct tm* tm = localtime(&now);
    char ts[32];
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", tm);
    fprintf(f, "%s lobby: ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc(10, f);
    fclose(f);
}
/* net.c / netsock.c: their lines in the same log (the session's start, who it hears, why it ended) */
void online_logf(const char* fmt, ...) {
    char s[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    olog("%s", s);
}
/* a crash in an online game leaves its line in the log (the joining PC's log just stopped after the game state).
   VECTORED (it sees the fault first, on any thread, whatever filter another library set) and without the heap: the
   log file is opened beforehand, the line written with WriteFile from a static buffer. Only fatal codes: the port
   handles no exceptions of its own. */
static HANDLE g_crash_file = INVALID_HANDLE_VALUE;
static LONG WINAPI crash_vectored(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_IN_PAGE_ERROR &&
        code != 0xC0000374u /* heap corruption */)
        return EXCEPTION_CONTINUE_SEARCH;
    static LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    static char buf[1024];
    HMODULE exe = GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const char*)exe + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew);
    DWORD64 lo = (DWORD64)exe, hi = lo + nt->OptionalHeader.SizeOfImage, rip = ep->ContextRecord->Rip;
    SYSTEMTIME tm;
    GetLocalTime(&tm);
    int k = snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d lobby: CRASHED (thread %lu): exception 0x%08lX at %s0x%llX",
                     tm.wYear, tm.wMonth, tm.wDay, tm.wHour, tm.wMinute, tm.wSecond, (unsigned long)GetCurrentThreadId(),
                     (unsigned long)code, rip >= lo && rip < hi ? "program +" : "", (unsigned long long)(rip >= lo && rip < hi ? rip - lo : rip));
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        k += snprintf(buf + k, sizeof buf - (size_t)k, " (%s address 0x%llX)", ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                      (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
    k += snprintf(buf + k, sizeof buf - (size_t)k, "; program addresses on its stack:");
    DWORD64 sp = ep->ContextRecord->Rsp;
    MEMORY_BASIC_INFORMATION mb;
    if (code != EXCEPTION_STACK_OVERFLOW && VirtualQuery((void*)sp, &mb, sizeof mb) && mb.State == MEM_COMMIT) {
        DWORD64 end = (DWORD64)mb.BaseAddress + mb.RegionSize;
        int n = 0;
        for (DWORD64 a = sp & ~7ull; a + 8 <= end && a < sp + 32768 && n < 12; a += 8) {
            DWORD64 v = *(const DWORD64*)a;
            if (v > lo + 0x1000 && v < hi) { k += snprintf(buf + k, sizeof buf - (size_t)k, " +0x%llX", (unsigned long long)(v - lo)); n++; }
        }
    }
    k += snprintf(buf + k, sizeof buf - (size_t)k, "\r\n");
    if (g_crash_file != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(g_crash_file, buf, (DWORD)k, &w, NULL); FlushFileBuffers(g_crash_file); }
    return EXCEPTION_CONTINUE_SEARCH;
}
/* abort() (machine.c: an exception of the game's own code the port cannot handle, a guest call that never returns):
   no Windows crash record - a line here, the reason is in port_log.txt (stderr) */
#include <signal.h>
static void on_abort(int sig) {
    (void)sig;
    static char b[200];
    SYSTEMTIME tm;
    GetLocalTime(&tm);
    int k = snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d lobby: STOPPED: the port stopped the game (abort) - the reason is the last "
                     "line of port_log.txt\r\n", tm.wYear, tm.wMonth, tm.wDay, tm.wHour, tm.wMinute, tm.wSecond);
    HANDLE f = CreateFileA("online_log.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, b, (DWORD)k, &w, NULL); CloseHandle(f); }
    fflush(stderr);
}
void online_abort_hook(void) { signal(SIGABRT, on_abort); }
static LONG WINAPI crash_log(EXCEPTION_POINTERS* ep) {
    HMODULE m = GetModuleHandleA(NULL);
    void* at = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : NULL;
    olog("CRASHED: exception 0x%08lX at program offset 0x%llX", ep && ep->ExceptionRecord ? (unsigned long)ep->ExceptionRecord->ExceptionCode : 0ul,
         (unsigned long long)((const char*)at - (const char*)m));
    return EXCEPTION_CONTINUE_SEARCH;
}
/* WATCHDOG (2026-11-22: the user's joining PC froze ~215 s in its first session frames, its log silent): when the
   session's frames stop for 3 s, every thread's place in the code goes into the log (then every 5 s while it lasts):
   its instruction pointer and the return addresses found on its stack, as module + offset - the build's .map file
   names them. Collected with the thread suspended (no locks taken), logged after it runs again. */
#include <tlhelp32.h>
static volatile LONG64 g_beat;
void online_heartbeat(void) { InterlockedIncrement64(&g_beat); }
typedef struct { DWORD tid; DWORD64 rip; DWORD64 ret[8]; int nret; } ThreadSpot;
static void dump_threads(int secs) {
    HMODULE exe = GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const char*)exe + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew);
    DWORD64 lo = (DWORD64)exe, hi = lo + nt->OptionalHeader.SizeOfImage;
    static ThreadSpot spots[64];
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te;
    te.dwSize = sizeof te;
    DWORD me = GetCurrentThreadId(), pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok && n < 64; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        if (SuspendThread(th) != (DWORD)-1) {
            CONTEXT c;
            memset(&c, 0, sizeof c);
            c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if (GetThreadContext(th, &c)) {
                ThreadSpot* s = &spots[n++];
                s->tid = te.th32ThreadID; s->rip = c.Rip; s->nret = 0;
                MEMORY_BASIC_INFORMATION mb;           /* the stack: return addresses into the program */
                if (VirtualQuery((void*)c.Rsp, &mb, sizeof mb) && mb.State == MEM_COMMIT) {
                    DWORD64 end = (DWORD64)mb.BaseAddress + mb.RegionSize;
                    for (DWORD64 a = c.Rsp & ~7ull; a + 8 <= end && a < c.Rsp + 16384 && s->nret < 8; a += 8) {
                        DWORD64 v = *(const DWORD64*)a;
                        if (v > lo + 0x1000 && v < hi) s->ret[s->nret++] = v - lo;
                    }
                }
            }
            ResumeThread(th);
        }
        CloseHandle(th);
    }
    CloseHandle(snap);
    for (int i = 0; i < n; i++) {                      /* (now nothing is suspended: logging is safe) */
        ThreadSpot* s = &spots[i];
        char where[160], mod[MAX_PATH] = "?";
        HMODULE hm = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)(uintptr_t)s->rip, &hm) && hm) {
            GetModuleFileNameA(hm, mod, sizeof mod);
            const char* b = strrchr(mod, 92);
            snprintf(where, sizeof where, "%s+0x%llX", b ? b + 1 : mod, (unsigned long long)(s->rip - (DWORD64)hm));
        } else snprintf(where, sizeof where, "0x%llX", (unsigned long long)s->rip);
        char st[200] = "";
        int k = 0;
        for (int j = 0; j < s->nret; j++) k += snprintf(st + k, sizeof st - (size_t)k, " +0x%llX", (unsigned long long)s->ret[j]);
        olog("frozen %d s: thread %lu at %s; program addresses on its stack:%s", secs, (unsigned long)s->tid, where, st);
    }
}
static DWORD WINAPI watchdog(void* p) {
    (void)p;
    LONG64 last = -1;
    int stuck = 0;
    bool net_ticks_on(void);
    for (;;) {
        Sleep(1000);
        LONG64 b = g_beat;
        if (!net_ticks_on() || b != last) {
            if (stuck >= 3) olog("the session's frames run again after about %d s", stuck);
            last = b; stuck = 0;
            continue;
        }
        stuck++;
        if (stuck == 3 || (stuck > 3 && stuck % 5 == 0 && stuck <= 300)) dump_threads(stuck);
    }
    return 0;
}
static const char* ltype(int t);
static void status(const char* s, unsigned col) {
    if (strcmp(s, g_status)) olog("screen: %s", s);
    snprintf(g_status, sizeof g_status, "%s", s); g_status_col = col; g_dirty = true;
}
static const char* addr_str(const struct sockaddr_in* a) {
    static char s[4][64];
    static int k;
    k = (k + 1) & 3;
    char ip[32];
    inet_ntop(AF_INET, &a->sin_addr, ip, sizeof ip);
    if (ntohs(a->sin_port) == g_lport) snprintf(s[k], sizeof s[k], "%s", ip);
    else snprintf(s[k], sizeof s[k], "%s:%d", ip, ntohs(a->sin_port));
    return s[k];
}
static bool same(const struct sockaddr_in* a, const struct sockaddr_in* b) {
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

/* ---- the lobby socket ---- */
static void lclose(void) {
    if (g_ls != INVALID_SOCKET) closesocket(g_ls);
    g_ls = INVALID_SOCKET;
}
static bool lopen(int port) {
    lclose();
    if (!g_wsa) { WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false; g_wsa = true; }
    const char* e = getenv("SNC_ONLINE_PORT");
    if (e && *e) g_lport = atoi(e);
    g_ls = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_ls == INVALID_SOCKET) return false;
    BOOL on = TRUE;
    setsockopt(g_ls, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on);
    struct sockaddr_in me;
    memset(&me, 0, sizeof me);
    me.sin_family = AF_INET;
    me.sin_port = htons((u_short)(port < 0 ? g_lport : port));
    if (bind(g_ls, (struct sockaddr*)&me, sizeof me) != 0) {
        olog("could not open UDP port %d (error %d)", port < 0 ? g_lport : port, WSAGetLastError());
        lclose();
        return false;
    }
    {   struct sockaddr_in got; int gl = sizeof got;
        if (getsockname(g_ls, (struct sockaddr*)&got, &gl) == 0) olog("listening on UDP port %d", ntohs(got.sin_port)); }
    u_long nb = 1;
    ioctlsocket(g_ls, FIONBIO, &nb);
    return true;
}
static void lsend(const struct sockaddr_in* to, u8 type, u8 a, u32 b, u32 c, u64 d, u64 e, u64 f) {
    if (g_ls == INVALID_SOCKET) return;
    if (type == L_JOIN || type == L_REFUSE || type == L_START) {      /* (not the frequent ones) */
        static u64 last_us; static u8 last_t; static u32 last_ip;
        u64 t = now_us();
        if (type != last_t || to->sin_addr.s_addr != last_ip || t - last_us > 5000000ull) {
            olog("sending %s to %s", ltype(type), addr_str(to));
            last_us = t; last_t = type; last_ip = to->sin_addr.s_addr;
        }
    }
    LHead h;
    memset(&h, 0, sizeof h);
    h.magic = LMAGIC; h.version = LVERSION; h.type = type; h.a = a; h.b = b; h.c = c; h.d = d; h.e = e; h.f = f;
    sendto(g_ls, (const char*)&h, sizeof h, 0, (const struct sockaddr*)to, sizeof *to);
}
static const char* ltype(int t) {
    static const char* n[] = {"?", "LAN search", "LAN answer", "join request", "lobby update", "refusal", "ping", "leave",
                              "start", "start answer", "close"};
    static char o[24];
    if (t >= 1 && t <= 10) return n[t];
    if (t >= 20 && t <= 23) return t == 23 ? "game state piece" : "game state message";
    snprintf(o, sizeof o, "packet type %d", t);
    return o;
}
static int lrecv(LHead* h, struct sockaddr_in* from) {
    if (g_ls == INVALID_SOCKET) return 0;
    int fl = sizeof *from;
    int n = recvfrom(g_ls, (char*)h, sizeof *h, 0, (struct sockaddr*)from, &fl);
    if (n < 0) {
        static int last_err;
        int e = WSAGetLastError();
        if (e != WSAEWOULDBLOCK && e != last_err) { olog("receive error %d (10054: the other side's port is closed)", e); last_err = e; }
        return 0;
    }
    /* the first packet from each address and kind, in the log */
    static struct { u32 ip; u16 port; u8 type; } seen[64];
    static int nseen;
    u8 ty = n == (int)sizeof *h && h->magic == LMAGIC ? h->type : 0xFF;
    int i = 0;
    while (i < nseen && !(seen[i].ip == from->sin_addr.s_addr && seen[i].port == from->sin_port && seen[i].type == ty)) i++;
    if (i == nseen && nseen < 64) {
        seen[nseen].ip = from->sin_addr.s_addr; seen[nseen].port = from->sin_port; seen[nseen].type = ty; nseen++;
        if (n != (int)sizeof *h || h->magic != LMAGIC) olog("a packet that is not this game's lobby from %s (%d bytes)", addr_str(from), n);
        else if (h->version != LVERSION) olog("%s from %s: another version of the lobby (%d, this is %d)", ltype(h->type), addr_str(from), h->version, LVERSION);
        else olog("first %s from %s", ltype(h->type), addr_str(from));
    }
    if (n != (int)sizeof *h || h->magic != LMAGIC || h->version != LVERSION) return n > 0 ? -1 : 0;
    return 1;
}

/* this PC's IPv4 addresses (for the host page, and the LAN broadcasts: x.y.z.255 of each) */
static int local_ips(u32* out, int max) {
    char name[256];
    if (gethostname(name, sizeof name) != 0) return 0;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    if (getaddrinfo(name, NULL, &hints, &res) != 0) return 0;
    int n = 0;
    for (struct addrinfo* r = res; r && n < max; r = r->ai_next) {
        u32 a = ((struct sockaddr_in*)r->ai_addr)->sin_addr.s_addr;
        bool dup = false;
        for (int i = 0; i < n; i++) if (out[i] == a) dup = true;
        if (!dup && (ntohl(a) >> 24) != 127) out[n++] = a;
    }
    freeaddrinfo(res);
    return n;
}

/* ---- pages ---- */
static int host_players(void) { int n = 0; for (int i = 0; i < MAXP; i++) n += g_peers[i].used; return n; }
static int rows_of_page(void) {
    switch (g_page) {
    case P_LAN: return g_nfound + 1;                     /* the games, Back */
    case P_HOST: return 2;                               /* Start Game, Close */
    case P_JOIN: return 2;                               /* Connect, Back */
    case P_CLIENT: return 1;                             /* Leave */
    case P_PAUSE: return g_pause_host ? 3 : 2;           /* Resume, [Pause for Everyone], Leave Online Game */
    }
    return 0;
}

void online_open(int page) {
    { bool net_ticks_on(void); if (net_ticks_on()) return; }        /* in a session already */
    contract();
    { static bool once; if (!once) { once = true; SetUnhandledExceptionFilter(crash_log);
                                      g_crash_file = CreateFileA("online_log.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                                 NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                                      AddVectoredExceptionHandler(1, crash_vectored);
                                      CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL)); } }
    olog("---- %s page opened (build %016llx, game %016llx, menus %016llx)", page == 1 ? "LAN" : page == 2 ? "Host" : "Join",
         (unsigned long long)g_cexe, (unsigned long long)g_cgame, (unsigned long long)g_cmods);
    g_sel = 0;
    g_status[0] = 0;
    g_dirty = true;
    g_fresh = true;
    g_starting = false;
    g_connected = false;
    if (page == 1) {
        if (!lopen(0)) { status("Could not open a network socket.", 0xFF6B6B); }
        g_nfound = 0;
        g_page = P_LAN;
    } else if (page == 2) {
        memset(g_peers, 0, sizeof g_peers);
        g_peers[0].used = true;
        if (!lopen(-1)) {
            char s[160];
            snprintf(s, sizeof s, "Port %d is in use (another copy hosting?). Close it and try again.", g_lport);
            status(s, 0xFF6B6B);
        }
        g_page = P_HOST;
    } else {
        if (!g_addr_text[0]) {
            FILE* f = fopen("online_last.txt", "r");
            if (f) { if (fgets(g_addr_text, sizeof g_addr_text, f)) g_addr_text[strcspn(g_addr_text, "\r\n")] = 0; fclose(f); }
        }
        g_page = P_JOIN;
    }
}
bool online_lobby_address_done(void);
static void page_close(void) {
    if (g_page == P_JOIN && online_lobby_address_done()) { g_page = P_LAN; g_dirty = false; return; }   /* (Back on the address page: the game's Join screen) */
    if (g_page == P_HOST)
        for (int i = 1; i < MAXP; i++) if (g_peers[i].used) lsend(&g_peers[i].addr, L_CLOSE, 0, 0, 0, 0, 0, 0);
    if (g_page == P_CLIENT && g_connected) lsend(&g_host, L_LEAVE, 0, 0, 0, 0, 0, 0);
    lclose();
    g_page = P_NONE;
    gfx_ui_overlay(NULL, 0, 0, false);
}
/* input.c: no controller input reaches the game while a page is open */
static bool g_headless;                        /* the lobby under the game's own screens (netmgr.c): no drawing, no input */
/* a page closed by Esc / Backspace / B / a right click: the game gets no input until that is let go (user 2026-11-29:
   "Closing the current overlay for connecting also kicks you out of the join screen" - the same press, still held,
   was the game's Back on its Join screen) */
static bool g_release_wait;
static bool back_held(void) {
    const bool* ks = SDL_GetKeyboardState(NULL);
    bool h = ks && (ks[SDL_SCANCODE_ESCAPE] || ks[SDL_SCANCODE_BACKSPACE]);
    if (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_RMASK) h = true;
    int n = 0; SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n && i < 4; i++) { SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]); if (g && (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST) || SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START))) h = true; }
    SDL_free(ids);
    return h;
}
bool online_blocking(void) { return (g_page != P_NONE && !g_headless) || g_release_wait; }

/* ---- starting the session: this program again, as a session ---- */
static bool g_begun;                           /* net_online_begin called (once per Start) */
static int g_np_session;
static void start_session(int me, int np, const struct sockaddr_in* host, u32 token, u64 key) {
    if (g_begun) return;
    char v[512], hs[64], ip[32];
    if (me == 0) snprintf(hs, sizeof hs, "0.0.0.0:%d", g_lport);
    else { inet_ntop(AF_INET, &host->sin_addr, ip, sizeof ip); snprintf(hs, sizeof hs, "%s:%d", ip, ntohs(host->sin_port)); }
    int k = snprintf(v, sizeof v, "%d:%s", me, hs);
    for (int p = 1; p < np; p++) k += snprintf(v + k, sizeof v - (size_t)k, ",%s", p == me ? "0.0.0.0:0" : "*");
    fprintf(stderr, "online: starting the session as player %d of %d%c", me + 1, np, 10);
    g_begun = true;
    g_np_session = np;
    if (g_headless) putenv((char*)"SNC_NETMGR=1");    /* host / client mode: every PC runs its own game (net.c) */
    if (g_headless) status("Starting ...", 0x8EE08E);   /* (host / client mode: nothing is sent, every PC runs its own game) */
    else status(me == 0 ? "Starting: sending the game to the players ..." : "Starting: getting the game from the host ...", 0x8EE08E);
    void net_online_begin(int me, const char* addr_list, u32 token, u64 key);
    net_online_begin(me, v, token, key);         /* at the main loop's next top: online_prepare (below) */
}

/* ---- per field: the network ---- */
static void host_pump(void) {
    LHead h;
    struct sockaddr_in from;
    int r;
    u64 t = now_us();
    while ((r = lrecv(&h, &from)) != 0) {
        if (r < 0) continue;
        int slot = -1;
        for (int i = 1; i < MAXP; i++) if (g_peers[i].used && same(&g_peers[i].addr, &from)) slot = i;
        switch (h.type) {
        case L_DISCOVER:
            lsend(&from, L_OFFER, (u8)host_players(), MAXP, g_starting ? 1 : 0, 0, 0, 0);
            break;
        case L_JOIN: {
            int why = g_starting ? R_STARTED : h.d != g_cexe ? R_EXE : h.e != g_cgame ? R_GAME : h.f != g_cmods ? R_MODS : 0;
            if (!why && !g_host_online && !private_addr(&from)) why = R_LANONLY;   /* (the host's LAN / Online switch) */
            if (!why && slot < 0) {
                for (int i = 1; i < MAXP && slot < 0; i++) if (!g_peers[i].used) slot = i;
                if (slot < 0) why = R_FULL;
                else {
                    memset(&g_peers[slot], 0, sizeof g_peers[slot]);
                    g_peers[slot].used = true;
                    g_peers[slot].addr = from;
                    g_peers[slot].nonce = h.b;
                    char s[160];
                    snprintf(s, sizeof s, "%s joined.", addr_str(&from));
                    status(s, 0x8EE08E);
                }
            }
            if (why) {
                static u32 lw_ip; static int lw;
                if (from.sin_addr.s_addr != lw_ip || why != lw) {
                    olog("refusing %s: %s", addr_str(&from), why == R_FULL ? "the game is full" : why == R_EXE ? "another build of the port (port_id.txt differs)" :
                         why == R_GAME ? "another imported game" : why == R_MODS ? "other mods / menus" : why == R_LANONLY ? "not on this network (LAN game)" : "the game has started");
                    lw_ip = from.sin_addr.s_addr; lw = why;
                }
                lsend(&from, L_REFUSE, (u8)why, 0, 0, 0, 0, 0);
                break;
            }
            g_peers[slot].seen_us = t;
            g_dirty = true;
            break;
        }
        case L_PING:
            if (slot < 0) break;
            g_peers[slot].seen_us = t;
            if (h.c) { double p = (double)((u32)(t / 1000u) - h.c); if (p >= 0 && p < 5000) g_peers[slot].ping = g_peers[slot].ping ? 0.7 * g_peers[slot].ping + 0.3 * p : p; }
            break;
        case L_LEAVE:
            if (slot < 0) break;
            {
                char s[160];
                snprintf(s, sizeof s, "%s left.", addr_str(&g_peers[slot].addr));
                status(s, 0xE8C070);
            }
            g_peers[slot].used = false;
            g_dirty = true;
            break;
        case L_START_ACK:
            if (slot >= 0) g_peers[slot].acked = true;
            break;
        }
    }
    /* players silent for 4 s: gone; the list (with slot, player count, pings) to every player 4 times a second */
    static u64 last;
    for (int i = 1; i < MAXP; i++)
        if (g_peers[i].used && !g_starting && t - g_peers[i].seen_us > 30000000ull) { g_peers[i].used = false; status("A player stopped answering.", 0xE8C070); }
    if (t - last < 250000ull && !g_starting) return;
    last = t;
    int np = host_players();
    u64 pings = 0;
    for (int i = 1; i < MAXP; i++) pings |= (u64)(g_peers[i].used ? (g_peers[i].ping > 4000 ? 4000 : (u32)g_peers[i].ping) + 1 : 0) << (16 * i);
    if (g_starting) {
        /* every player has the session (or 3 s passed): start; until then START again */
        bool all = true;
        int k = 1;
        for (int i = 1; i < MAXP; i++) if (g_peers[i].used) {
            lsend(&g_peers[i].addr, L_START, (u8)k, g_token, (u32)np, g_key, 0, 0);
            if (!g_peers[i].acked) all = false;
            k++;
        }
        if (all || t - g_start_us > 3000000ull) {
            /* the players' order = their slots in order (player 2, 3, ...) */
            start_session(0, np, NULL, g_token, g_key);
        }
        return;
    }
    int k = 1;
    for (int i = 1; i < MAXP; i++) if (g_peers[i].used) {
        u32 used = 0;
        for (int j = 0; j < MAXP; j++) if (g_peers[j].used) used |= 1u << j;
        lsend(&g_peers[i].addr, L_LOBBY, (u8)k, (u32)np, (u32)(t / 1000u), pings, used, 0);
        k++;
    }
    g_dirty = true;
}

static void lan_pump(void) {
    LHead h;
    struct sockaddr_in from;
    int r;
    u64 t = now_us();
    u32 mine[8];
    int nmine = -1;
    while ((r = lrecv(&h, &from)) != 0) {
        if (r < 0 || h.type != L_OFFER) continue;
        /* a host on this PC answers both on loopback and on this PC's own address: one game, listed once */
        if (nmine < 0) nmine = local_ips(mine, 8);
        bool here = (ntohl(from.sin_addr.s_addr) >> 24) == 127;
        for (int k = 0; k < nmine; k++) here |= mine[k] == from.sin_addr.s_addr;
        int i = 0;
        while (i < g_nfound && !same(&g_found[i].addr, &from)) {
            if (here && g_found[i].addr.sin_port == from.sin_port) {
                bool h2 = (ntohl(g_found[i].addr.sin_addr.s_addr) >> 24) == 127;
                for (int k = 0; k < nmine; k++) h2 |= mine[k] == g_found[i].addr.sin_addr.s_addr;
                if (h2) { from = g_found[i].addr; break; }
            }
            i++;
        }
        if (i == g_nfound) { if (g_nfound == 16) continue; g_nfound++; }
        g_found[i].addr = from; g_found[i].seen_us = t; g_found[i].players = h.a; g_found[i].max = (int)h.b; g_found[i].state = (int)h.c;
        g_dirty = true;
    }
    for (int i = 0; i < g_nfound; i++)
        if (t - g_found[i].seen_us > 3500000ull) { g_found[i] = g_found[--g_nfound]; i--; g_dirty = true; }
    static u64 last;
    if (t - last < 1000000ull) return;
    last = t;
    struct sockaddr_in b;
    memset(&b, 0, sizeof b);
    b.sin_family = AF_INET;
    b.sin_port = htons((u_short)g_lport);
    b.sin_addr.s_addr = INADDR_BROADCAST;
    lsend(&b, L_DISCOVER, 0, 0, 0, 0, 0, 0);
    u32 ips[8];
    int n = local_ips(ips, 8);
    for (int i = 0; i < n; i++) { b.sin_addr.s_addr = ips[i] | htonl(0xFFu); lsend(&b, L_DISCOVER, 0, 0, 0, 0, 0, 0); }
    b.sin_addr.s_addr = htonl(INADDR_LOOPBACK);          /* a host on this PC (tests, two copies) */
    lsend(&b, L_DISCOVER, 0, 0, 0, 0, 0, 0);
}

bool online_lobby_address_done(void);
static void join_to(const struct sockaddr_in* a) {
    online_lobby_address_done();                 /* (typed on the address page: on under the game's screens again) */
    if (g_ls == INVALID_SOCKET && !lopen(0)) { status("Could not open a network socket.", 0xFF6B6B); return; }
    g_host = *a;
    olog("joining %s:%d (typed: %s)", addr_str(a), ntohs(a->sin_port), g_addr_text);
    g_connected = false;
    g_page = P_CLIENT;
    g_sel = 0;
    g_join_sent_us = 0;
    g_last_lobby_us = now_us();
    char s[160];
    snprintf(s, sizeof s, "Connecting to %s ...", addr_str(a));
    status(s, 0xD7DCE5);
}
static bool resolve(const char* text, struct sockaddr_in* a) {
    char host[96];
    snprintf(host, sizeof host, "%s", text);
    int port = g_lport;
    char* c = strrchr(host, ':');
    if (c) { *c = 0; port = atoi(c + 1); }
    if (!host[0] || port <= 0 || port > 65535) return false;
    if (!g_wsa) { WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false; g_wsa = true; }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return false;
    *a = *(struct sockaddr_in*)res->ai_addr;
    a->sin_port = htons((u_short)port);
    freeaddrinfo(res);
    return true;
}

static void client_pump(void) {
    LHead h;
    struct sockaddr_in from;
    int r;
    u64 t = now_us();
    static u32 nonce;
    if (!nonce) nonce = (u32)t | 1u;
    static u32 host_ts;
    while ((r = lrecv(&h, &from)) != 0) {
        if (r < 0 || !same(&from, &g_host)) continue;
        switch (h.type) {
        case L_LOBBY:
            if (!g_connected) status("In the lobby. Waiting for the host to start the game.", 0x8EE08E);
            g_connected = true;
            g_last_lobby_us = t;
            g_my_slot = h.a;
            g_lobby_np = (int)h.b;
            host_ts = h.c;
            lsend(&g_host, L_PING, 0, 0, host_ts, 0, 0, 0);    /* at once: the host measures the round trip */
            for (int i = 0; i < MAXP; i++) { u32 v = (u32)(h.d >> (16 * i)) & 0xFFFFu; g_lobby_ping[i] = v ? v - 1.0 : -1.0; }
            g_dirty = true;
            break;
        case L_REFUSE:
            status(h.a == R_FULL ? "The game is full (4 players)." :
                   h.a == R_EXE ? "Refused: different versions of the port. Run Update.cmd in the game folder on both PCs." :
                   h.a == R_GAME ? "Refused: your imported game differs from the host's." :
                   h.a == R_MODS ? "Refused: different mods (the mods folders must hold the same packs)." :
                   h.a == R_LANONLY ? "Refused: the host's game is LAN only." :
                   "The game has already started.", 0xFF6B6B);
            g_connected = false;
            g_join_sent_us = t + 1000000000ull;             /* no more tries */
            break;
        case L_CLOSE:
            status("The host closed the game.", 0xFF6B6B);
            g_connected = false;
            g_join_sent_us = t + 1000000000ull;
            break;
        case L_START:
            for (int i = 0; i < 5; i++) lsend(&g_host, L_START_ACK, 0, 0, 0, 0, 0, 0);
            status("Starting ...", 0x8EE08E);
            start_session(h.a, (int)h.c, &g_host, h.b, h.d);
            break;
        }
    }
    if (!g_connected) {
        if (g_join_sent_us < t && t - g_join_sent_us > 500000ull) {
            g_join_sent_us = t;
            lsend(&g_host, L_JOIN, 0, nonce, 0, g_cexe, g_cgame, g_cmods);
        }
        if (g_join_sent_us < t + 500000000ull && t - g_last_lobby_us > 8000000ull) {
            status("No answer. Check the address, that the host chose Host, and (over the internet) the host's port forward.", 0xFF6B6B);
            g_last_lobby_us = t;
        }
        return;
    }
    if (t - g_last_lobby_us > 30000000ull) { status("Lost the host.", 0xFF6B6B); g_connected = false; g_join_sent_us = t + 1000000000ull; }
}

/* ---- drawing ---- */
#define S 2
#define PX0 72
#define PX1 568
#define TOP 96
#define ROWH 24
static int g_row_y0;
static void text(int x, int y, int w, int h, const char* s, int px, unsigned col, int align) {
    uid_text(x * S, y * S, w * S, h * S, s, px, 1, col, align, 0);
}
static void row(int r, int y, const char* s, bool enabled) {
    bool sel = r == g_sel;
    uid_rect((PX0 + 10) * S, y * S, (PX1 - PX0 - 20) * S, (ROWH - 3) * S, 4, sel ? 0x3A3220 : 0x23272F, sel ? 0xE8A33A : 0xFF000000u, 3);
    text(PX0 + 10, y, PX1 - PX0 - 20, ROWH - 3, s, 23, !enabled ? 0x6B7180 : sel ? 0xFFD38A : 0xE3E7EE, 1);
}
/* THE ADDRESS PAGE in the game's look (user 2026-11-29: "Rework the overlay where you type the IP to connect to look
   like a native game overlay"): the port's game-style page (ui_page.c page_draw: the horn, the flag banner, the rows'
   font) - the address in a framed box with its cursor, Connect, Back; the help line over the box, the status under
   the rows */
#define JY0 168.0f
#define JSTEP 44.0f
void page_draw(const char* const* rows, const bool* arrows, int n, int sel, float y0, float step, float sc,
               void (*extra)(int k, float cy, bool sel));
void page_title(const char* t);
float page_text_width(const char* t, float sc);
void page_text_at(const char* t, float cx, float cy, float sc, unsigned tint);
static void join_extra(int k, float cy, bool sel) {
    (void)sel;
    if (k == 0) {                                       /* the box, its cursor, the help line */
        const int x0 = 150, x1 = 490, y0 = (int)cy - 17, y1 = (int)cy + 15;
        uid_rect(x0 * S, y0 * S, (x1 - x0) * S, 2 * S, 0, 0xF0C060, 0, 0);
        uid_rect(x0 * S, (y1 - 2) * S, (x1 - x0) * S, 2 * S, 0, 0xF0C060, 0, 0);
        uid_rect(x0 * S, y0 * S, 2 * S, (y1 - y0) * S, 0, 0xF0C060, 0, 0);
        uid_rect((x1 - 2) * S, y0 * S, 2 * S, (y1 - y0) * S, 0, 0xF0C060, 0, 0);
        if ((SDL_GetTicks() / 500) & 1) {
            float w = g_addr_text[0] ? page_text_width(g_addr_text, 0.7f) : 0.0f;
            int cx = (int)(320.0f + w / 2.0f + 3.0f);
            uid_rect(cx * S, ((int)cy - 11) * S, 3 * S, 22 * S, 0, 0xFFE04A, 0, 0);
        }
        if (g_addr_text[0]) page_text_at(g_addr_text, 320.0f, cy, 0.7f, 0xFFFFFF);
        page_text_at("IP or name  (:port if not 7100)  Ctrl+V pastes", 320.0f, cy - 34.0f, 0.42f, 0xFFF0C0);
    }
    if (k == 2 && g_status[0])                          /* the status line under the rows */
        uid_text(110 * S, ((int)cy + 30) * S, 420 * S, 20 * S, g_status, 16, 1, g_status_col, 1, 0);
}
static void draw_join(void) {
    const char* rows[3] = {" ", "Connect", "Back"};      /* (the address: join_extra, in white) */
    bool arrows[3] = {false, false, false};
    void page_backdrop(int a);
    page_title("JOIN GAME");
    page_backdrop(215);                                   /* (the game's Join screen behind: darkened) */
    page_draw(rows, arrows, 3, g_sel + 1, JY0, JSTEP, 0.7f, join_extra);
    page_backdrop(0);
}
static void draw(void) {
    if (g_page == P_JOIN) { draw_join(); return; }
    const int W = 640 * S, H = 480 * S;
    if (!uid_begin(W, H)) return;
    const int bottom = 400;
    uid_rect(PX0 * S, TOP * S, (PX1 - PX0) * S, (bottom - TOP) * S, 10, 0x15181F, 0x3C4250, 2);
    static const char* const TITLE[] = {"", "LAN GAMES", "HOST GAME", "JOIN GAME", "LOBBY", "PAUSED"};
    text(PX0, TOP + 6, PX1 - PX0, 22, TITLE[g_page], 26, 0xF2C14E, 1);
    int y = TOP + 34;
    char s[200];
    if (g_page == P_LAN) {
        text(PX0 + 16, y, PX1 - PX0 - 32, 18, g_nfound ? "Games on your network:" : "Searching your network ...  (the host chooses Host)", 18, 0x9AA3B5, 0);
        y += 24;
        g_row_y0 = y;
        for (int i = 0; i < g_nfound; i++) {
            snprintf(s, sizeof s, "%s   -   %d / %d players%s", addr_str(&g_found[i].addr), g_found[i].players, g_found[i].max,
                     g_found[i].state ? "  (started)" : "");
            row(i, y, s, !g_found[i].state && g_found[i].players < g_found[i].max);
            y += ROWH;
        }
        row(g_nfound, y, "Back", true);
    } else if (g_page == P_HOST || g_page == P_CLIENT) {
        if (g_page == P_HOST) {
            u32 ips[8];
            int n = local_ips(ips, 8), k = snprintf(s, sizeof s, "Your address on this network: ");
            char ip[32];
            for (int i = 0; i < n && i < 3; i++) { inet_ntop(AF_INET, &ips[i], ip, sizeof ip); k += snprintf(s + k, sizeof s - (size_t)k, "%s%s", i ? ", " : "", ip); }
            if (!n) snprintf(s, sizeof s, "No network address found.");
            text(PX0 + 16, y, PX1 - PX0 - 32, 18, s, 18, 0xD7DCE5, 0);
            y += 20;
            snprintf(s, sizeof s, "Internet: forward UDP port %d on your router to this PC; players Join with your public address.", g_lport);
            text(PX0 + 16, y, PX1 - PX0 - 32, 18, s, 15, 0x9AA3B5, 0);
            y += 18;
            text(PX0 + 16, y, PX1 - PX0 - 32, 18, "Windows Firewall must allow ShrekSnC.exe (README.txt). Log: online_log.txt", 15, 0x9AA3B5, 0);
            y += 26;
        } else {
            snprintf(s, sizeof s, "Host: %s", addr_str(&g_host));
            text(PX0 + 16, y, PX1 - PX0 - 32, 18, s, 18, 0xD7DCE5, 0);
            y += 30;
        }
        text(PX0 + 16, y, PX1 - PX0 - 32, 18, "PLAYERS", 17, 0x8A93A6, 0);
        y += 20;
        for (int i = 0; i < MAXP; i++) {
            bool used, me;
            double ping;
            int num;
            if (g_page == P_HOST) {
                used = g_peers[i].used; me = i == 0; ping = i ? g_peers[i].ping : -1;
                num = 0;
                for (int j = 0; j <= i; j++) num += g_peers[j].used;
            } else {
                used = i < g_lobby_np; me = i == g_my_slot; ping = -1; num = i + 1;
                if (used && i > 0) { int k = 0; for (int j = 1; j < MAXP; j++) if (g_lobby_ping[j] >= 0 && ++k == i) ping = g_lobby_ping[j]; }
            }
            if (!used) continue;
            if (g_page == P_HOST && i > 0) snprintf(s, sizeof s, "Player %d   %s   %.0f ms", num, addr_str(&g_peers[i].addr), ping);
            else snprintf(s, sizeof s, "Player %d%s%s", num, i == 0 ? "   (host)" : "", me ? "   (you)" : "");
            if (g_page == P_CLIENT && i > 0 && ping >= 0) { size_t l = strlen(s); snprintf(s + l, sizeof s - l, "   %.0f ms to the host", ping); }
            text(PX0 + 28, y, PX1 - PX0 - 56, 18, s, 19, me ? 0xFFFFFF : 0xD7DCE5, 0);
            y += 21;
        }
        y = bottom - 30 - ROWH * rows_of_page();
        g_row_y0 = y;
        if (g_page == P_HOST) {
            int np = host_players();
            snprintf(s, sizeof s, np >= 2 ? "Start Game  (%d players)" : "Start Game  (waiting for players)", np);
            row(0, y, g_starting ? "Starting ..." : s, np >= 2 && !g_starting);
            row(1, y + ROWH, "Close", true);
        } else row(0, y, "Leave", true);
    } else if (g_page == P_PAUSE) {
        text(PX0 + 16, y, PX1 - PX0 - 32, 18, "Online: the race goes on. Your kart coasts while this is open.", 17, 0x9AA3B5, 1);
        y += 50;
        g_row_y0 = y;
        int r = 0;
        row(r++, y, "Resume", true); y += ROWH;
        if (g_pause_host) { row(r++, y, "Pause for Everyone (the game's pause menu)", true); y += ROWH; }
        row(r, y, "Leave Online Game", true);
    } else if (g_page == P_JOIN) {
        text(PX0 + 16, y, PX1 - PX0 - 32, 18, "The host's address (IP or name; :port if not 7100). Ctrl+V pastes.", 17, 0x9AA3B5, 0);
        y += 24;
        uid_rect((PX0 + 16) * S, y * S, (PX1 - PX0 - 32) * S, 26 * S, 4, 0x0E1014, 0x8D93A0, 2);
        snprintf(s, sizeof s, "%s%s", g_addr_text, (SDL_GetTicks() / 500) & 1 ? "_" : " ");
        text(PX0 + 24, y, PX1 - PX0 - 48, 26, s, 24, 0xFFFFFF, 0);
        y += 40;
        g_row_y0 = y;
        row(0, y, "Connect", g_addr_text[0] != 0);
        row(1, y + ROWH, "Back", true);
    }
    if (g_status[0]) text(PX0 + 12, bottom - 26, PX1 - PX0 - 24, 20, g_status, 16, g_status_col, 1);
    uid_alpha_rect(0, 0, W, H, 240);
    gfx_ui_overlay(uid_end(), W, H, true);
}

/* ---- per field: input ---- */
static bool g_kprev[SDL_SCANCODE_COUNT];
static u32 g_padprev;
static void activate(void) {
    if (g_page == P_LAN) {
        if (g_sel == g_nfound) { page_close(); return; }
        if (g_found[g_sel].state || g_found[g_sel].players >= g_found[g_sel].max) return;
        struct sockaddr_in a = g_found[g_sel].addr;
        join_to(&a);
    } else if (g_page == P_HOST) {
        if (g_sel == 1) { page_close(); return; }
        if (host_players() < 2 || g_starting) return;
        u64 t = now_us();
        g_token = (u32)(t * 2654435761u) | 1u;
        g_key = fnv(fnv(1469598103934665603ull, &t, sizeof t), &g_peers, sizeof g_peers);
        g_starting = true;
        g_start_us = t;
        status("Starting ...", 0x8EE08E);
    } else if (g_page == P_JOIN) {
        if (g_sel == 1) { page_close(); return; }
        struct sockaddr_in a;
        if (!g_addr_text[0]) return;
        if (!resolve(g_addr_text, &a)) { status("Not an address this PC can find.", 0xFF6B6B); return; }
        FILE* f = fopen("online_last.txt", "w");
        if (f) { fprintf(f, "%s\n", g_addr_text); fclose(f); }
        join_to(&a);
    } else if (g_page == P_CLIENT) page_close();
    else if (g_page == P_PAUSE) {
        int leave_row = g_pause_host ? 2 : 1;
        if (g_sel == leave_row) g_pause_leave = true;
        else if (g_pause_host && g_sel == 1) g_pause_all = 3;
        g_page = P_NONE;
        gfx_ui_overlay(NULL, 0, 0, false);
    }
}
static void type_key(const bool* ks, SDL_Scancode k, char lower, char upper) {
    if (!ks[k] || g_kprev[k]) return;
    bool shift = ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT];
    size_t n = strlen(g_addr_text);
    if (n + 1 < sizeof g_addr_text) { g_addr_text[n] = shift ? upper : lower; g_addr_text[n + 1] = 0; g_dirty = true; }
}

/* SNC_ONLINE_AUTO (tests): the lobby's choices made by themselves */
static void auto_step(void) {
    static const char* a = (const char*)1;
    if (a == (const char*)1) a = getenv("SNC_ONLINE_AUTO");
    if (!a || !*a) return;
    static bool once;
    if (g_page == P_HOST && !strncmp(a, "host:", 5) && host_players() >= atoi(a + 5) && !g_starting && !once) { once = true; g_sel = 0; activate(); }
    else if (g_page == P_JOIN && !strncmp(a, "join:", 5)) { snprintf(g_addr_text, sizeof g_addr_text, "%s", a + 5); g_sel = 0; activate(); }
    else if (g_headless && g_page == P_LAN && !strncmp(a, "join:", 5)) {   /* (the Join screen: an address typed) */
        struct sockaddr_in ad; snprintf(g_addr_text, sizeof g_addr_text, "%s", a + 5); if (resolve(g_addr_text, &ad)) join_to(&ad); }
    else if (g_page == P_LAN && !strcmp(a, "lan") && g_nfound > 0) { g_sel = 0; activate(); }
}

void online_update(void) {
    if (g_release_wait && !back_held()) g_release_wait = false;
    if (g_page == P_NONE) return;
    auto_step();
    if (g_page == P_NONE) return;
    if (g_page == P_HOST) host_pump();
    else if (g_page == P_LAN) lan_pump();
    else if (g_page == P_CLIENT) client_pump();
    if (g_page == P_NONE) return;
    if (g_headless) return;                              /* (the game's screens take the input) */
    const bool* ks = SDL_GetKeyboardState(NULL);
    u32 pad = 0;
    {
        int n = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&n);
        SDL_Gamepad* g = n > 0 ? SDL_GetGamepadFromID(ids[0]) : NULL;
        SDL_free(ids);
        if (g) {
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) < -20000) pad |= 1;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) > 20000) pad |= 2;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH)) pad |= 4;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST)) pad |= 8;
            if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START)) pad |= 16;
        }
    }
    u32 pe = pad & ~g_padprev;
    g_padprev = pad;
    bool fresh_mouse = false;
    if (g_fresh) {                                        /* only take the keys' state this time */
        g_fresh = false;
        pe = 0;
        if (ks) memcpy(g_kprev, ks, sizeof g_kprev);
        fresh_mouse = true;
    }
    #define EDGE(k) (ks && ks[k] && !g_kprev[k])
    int nrows = rows_of_page();
    if (EDGE(SDL_SCANCODE_UP) || (pe & 1)) { g_sel = (g_sel + nrows - 1) % nrows; g_dirty = true; }
    if (EDGE(SDL_SCANCODE_DOWN) || (pe & 2)) { g_sel = (g_sel + 1) % nrows; g_dirty = true; }
    float mx, my, gx, gy;
    static float pmx, pmy;
    SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);
    static SDL_MouseButtonFlags pmb;
    if (fresh_mouse) { pmb = mb; fresh_mouse = false; }    /* a held button is no click */
    bool click = (mb & SDL_BUTTON_LMASK) && !(pmb & SDL_BUTTON_LMASK), rclick = (mb & SDL_BUTTON_RMASK) && !(pmb & SDL_BUTTON_RMASK);
    int hover = -1;
    if (gfx_window_to_game(mx, my, &gx, &gy) && gx >= PX0 && gx < PX1 && gy >= g_row_y0 && gy < g_row_y0 + ROWH * nrows)
        hover = (int)(gy - g_row_y0) / ROWH;
    if (g_page == P_JOIN) {                               /* (the game-style page: rows centred JY0 + JSTEP * r) */
        hover = -1;
        if (gfx_window_to_game(mx, my, &gx, &gy) && gx >= 140 && gx < 500)
            for (int r = 0; r < nrows + 1; r++) if (gy >= JY0 + JSTEP * r - JSTEP / 2 && gy < JY0 + JSTEP * r + JSTEP / 2) hover = r;
        if (hover == 0) hover = -1;                         /* (the address box: not a row to click) */
        else if (hover > 0) hover -= 1;
    }
    if ((mx != pmx || my != pmy) && hover >= 0 && hover != g_sel) { g_sel = hover; g_dirty = true; }
    pmx = mx; pmy = my; pmb = mb;
    if (g_sel >= nrows) g_sel = nrows - 1;
    if (g_page == P_JOIN && ks) {
        for (int k = 0; k < 26; k++) type_key(ks, (SDL_Scancode)(SDL_SCANCODE_A + k), (char)('a' + k), (char)('a' + k));
        for (int k = 0; k < 9; k++) type_key(ks, (SDL_Scancode)(SDL_SCANCODE_1 + k), (char)('1' + k), (char)('1' + k));
        type_key(ks, SDL_SCANCODE_0, '0', '0');
        for (int k = 0; k < 9; k++) type_key(ks, (SDL_Scancode)(SDL_SCANCODE_KP_1 + k), (char)('1' + k), (char)('1' + k));
        type_key(ks, SDL_SCANCODE_KP_0, '0', '0');
        type_key(ks, SDL_SCANCODE_PERIOD, '.', ':');
        type_key(ks, SDL_SCANCODE_KP_PERIOD, '.', '.');
        type_key(ks, SDL_SCANCODE_SEMICOLON, ':', ':');
        type_key(ks, SDL_SCANCODE_MINUS, '-', '-');
        bool ctrl = ks[SDL_SCANCODE_LCTRL] || ks[SDL_SCANCODE_RCTRL];
        if (ctrl && EDGE(SDL_SCANCODE_V)) {
            g_addr_text[strlen(g_addr_text) - (g_addr_text[0] && g_addr_text[strlen(g_addr_text) - 1] == 'v' ? 1 : 0)] = 0;
            char* c = SDL_GetClipboardText();
            if (c) {
                size_t n = strlen(g_addr_text);
                for (const char* q = c; *q && n + 1 < sizeof g_addr_text; q++)
                    if ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '.' || *q == ':' || *q == '-') g_addr_text[n++] = *q;
                g_addr_text[n] = 0;
                SDL_free(c);
            }
            g_dirty = true;
        }
        if (EDGE(SDL_SCANCODE_BACKSPACE) && g_addr_text[0]) { g_addr_text[strlen(g_addr_text) - 1] = 0; g_dirty = true; }
        { static u32 blink; u32 b = SDL_GetTicks() / 500; if (b != blink) { blink = b; g_dirty = true; } }
    }
    if (EDGE(SDL_SCANCODE_RETURN) || EDGE(SDL_SCANCODE_KP_ENTER) || (pe & 4) || (click && hover >= 0)) activate();
    else if (EDGE(SDL_SCANCODE_ESCAPE) || (pe & 8) || rclick || (g_page == P_PAUSE && (pe & 16))) { page_close(); g_release_wait = true; }
    #undef EDGE
    if (ks) memcpy(g_kprev, ks, sizeof g_kprev);
    /* (not once a join from the address page handed the screen back to the game's: that drawing stayed over the
       game's screens - user's test of R, "client screen blocked after joining by the address overlay") */
    if (g_page != P_NONE && g_dirty && !g_headless) { g_dirty = false; draw(); }
}

/* ---- THE START STATE (net.c online_prepare, at the top of the main loop, tick mode on): the host's machine state
   and memory card, compressed (Windows' XPRESS + Huffman), in 1200-byte chunks over the lobby socket; each player
   says which chunks it has (NEED: the first missing one + a bitmap of the next 128) and the host sends the missing
   ones of that window (again after 150 ms); DONE when a player has it all and the hash matches. Then every PC has
   the host's state (the host keeps its own) and the host's card (in memory), and the session opens. ---- */
#include <compressapi.h>
#define CH 1200u
#define WIN 128u
enum { L_META = 20, L_NEED, L_DONE, L_CHUNK };
typedef struct { u32 magic; u16 version; u8 type, a; u32 index; u32 len; u8 data[CH]; } LChunk;
static int trecv(u8* b, int cap, struct sockaddr_in* from) {
    int fl = sizeof *from;
    int n = recvfrom(g_ls, (char*)b, cap, 0, (struct sockaddr*)from, &fl);
    if (n < 8) return 0;
    u32 m; u16 v;
    memcpy(&m, b, 4); memcpy(&v, b + 4, 2);
    return m == LMAGIC && v == LVERSION ? n : -1;
}
static void progress(const char* what, u64 done, u64 total) {
    char s[160];
    snprintf(s, sizeof s, "%s %d%%", what, total ? (int)(100 * done / total) : 0);
    status(s, 0x8EE08E);
    draw();
    SDL_PumpEvents();
    void gfxq_present_again(void);
    gfxq_present_again();
}
static void lobby_closed(void) { lclose(); g_page = P_NONE; g_begun = false; gfx_ui_overlay(NULL, 0, 0, false); }
void exi_session_card(const u8* img, u32 n);
const u8* exi_card_image(u32* n);

static bool host_send(SnapBuf* pre) {
    if (!snap_mem_save(pre)) { status("Could not save the game state.", 0xFF6B6B); return false; }
    {   /* tests: SNC_ONLINE_STARTSNAP=path keeps the start state as a savestate file (offline replays) */
        const char* e = getenv("SNC_ONLINE_STARTSNAP");
        FILE* f = e && *e ? fopen(e, "wb") : NULL;
        if (f) { fwrite(pre->p, 1, pre->len, f); fclose(f); }
    }
    u32 cn;
    const u8* card = exi_card_image(&cn);
    size_t rawn = 16 + pre->len + cn;
    u8* raw = (u8*)malloc(rawn);
    u32 hd[4] = {0x53434E53u, (u32)pre->len, cn, 0};
    memcpy(raw, hd, 16); memcpy(raw + 16, pre->p, pre->len); if (cn) memcpy(raw + 16 + pre->len, card, cn);
    exi_session_card(card, cn);                          /* the host plays with an in-memory copy too */
    u64 hash = fnv(1469598103934665603ull, raw, rawn);
    COMPRESSOR_HANDLE ch;
    SIZE_T cl = 0;
    u8* comp = NULL;
    if (CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &ch)) {
        Compress(ch, raw, rawn, NULL, 0, &cl);
        comp = (u8*)malloc(cl);
        if (!Compress(ch, raw, rawn, comp, cl, &cl)) { free(comp); comp = NULL; }
        CloseCompressor(ch);
    }
    free(raw);
    if (!comp) { status("Could not compress the game state.", 0xFF6B6B); return false; }
    u32 nch = (u32)((cl + CH - 1) / CH);
    fprintf(stderr, "online: start state %zu bytes (card %u), compressed %zu, %u chunks\n", rawn, cn, (size_t)cl, nch);
    olog("sending the game state: %zu bytes compressed, %u pieces", (size_t)cl, nch);
    struct { bool on, done, meta; u32 base; u8* have; u64* sent; } pl[MAXP];
    memset(pl, 0, sizeof pl);
    for (int i = 1; i < MAXP; i++)
        if (g_peers[i].used) { pl[i].on = true; pl[i].have = (u8*)calloc(nch, 1); pl[i].sent = (u64*)calloc(nch, 8); }
    u64 t0 = now_us(), last_draw = 0, last_meta = 0;
    bool ok = false;
    for (;;) {
        u64 t = now_us();
        u8 b[1500];
        struct sockaddr_in from;
        int n;
        while ((n = trecv(b, sizeof b, &from)) != 0) {
            if (n < (int)sizeof(LHead)) continue;
            LHead h;
            memcpy(&h, b, sizeof h);
            int i = 0;
            for (int k = 1; k < MAXP; k++) if (pl[k].on && same(&g_peers[k].addr, &from)) i = k;
            if (!i) continue;
            if (h.type == L_NEED) {
                if (!h.a) continue;                  /* (asks before it has the META: send it again) */
                pl[i].meta = true;
                if (h.b > pl[i].base) pl[i].base = h.b < nch ? h.b : nch;
                for (u32 k = 0; k < pl[i].base; k++) pl[i].have[k] = 1;
                for (u32 k = 0; k < WIN && pl[i].base + k < nch; k++)
                    if ((k < 64 ? h.d >> k : h.e >> (k - 64)) & 1) pl[i].have[pl[i].base + k] = 1;
            } else if (h.type == L_DONE) pl[i].done = true;
        }
        bool all = true;
        u64 have = 0, want = 0;
        for (int i = 1; i < MAXP; i++) {
            if (!pl[i].on) continue;
            want += nch; have += pl[i].done ? nch : pl[i].base;
            if (pl[i].done) continue;
            all = false;
            if (!pl[i].meta && t - last_meta > 100000) lsend(&g_peers[i].addr, L_META, 0, nch, (u32)cl, (u64)rawn, hash, 0);
            /* a piece again only when its answer is late: 150 ms, or twice the lobby's round trip + 60 ms over the
               internet (re-sending every 150 ms at a 177 ms round trip sent everything twice and choked the uplink) */
            u64 again = 150000;
            if (g_peers[i].ping > 0) { u64 r = (u64)(g_peers[i].ping * 2000.0) + 60000; if (r > again) again = r > 1500000 ? 1500000 : r; }
            for (u32 k = pl[i].base; k < pl[i].base + WIN && k < nch; k++) {
                if (pl[i].have[k] || t - pl[i].sent[k] < again) continue;
                LChunk c;
                c.magic = LMAGIC; c.version = LVERSION; c.type = L_CHUNK; c.a = 0; c.index = k;
                c.len = (u32)(k + 1 < nch ? CH : cl - (size_t)k * CH);
                memcpy(c.data, comp + (size_t)k * CH, c.len);
                sendto(g_ls, (const char*)&c, (int)(offsetof(LChunk, data) + c.len), 0, (const struct sockaddr*)&g_peers[i].addr, sizeof g_peers[i].addr);
                pl[i].sent[k] = t;
            }
        }
        if (t - last_meta > 100000) last_meta = t;
        if (all) { ok = true; break; }
        if (t - t0 > 600000000ull) { status("A player did not get the game in time.", 0xFF6B6B); break; }
        if (t - last_draw > 150000) { last_draw = t; progress("Starting: sending the game to the players ...", have, want); }
        Sleep(1);
    }
    for (int i = 1; i < MAXP; i++) { free(pl[i].have); free(pl[i].sent); }
    free(comp);
    fprintf(stderr, "online: start state sent in %.1f s%s\n", (double)(now_us() - t0) / 1e6, ok ? "" : " (FAILED)");
    olog("game state %s in %.1f s", ok ? "sent to everyone" : "NOT delivered", (double)(now_us() - t0) / 1e6);
    return ok;
}

static bool client_get(SnapBuf* pre) {
    if (!snap_mem_save(pre)) { status("Could not save the game state.", 0xFF6B6B); return false; }
    u32 nch = 0, cl = 0;
    u64 rawn = 0, hash = 0;
    u8 *comp = NULL, *have = NULL;
    u32 base = 0, fresh = 0;
    u64 t0 = now_us(), last_need = 0, last_draw = 0;
    bool ok = false;
    for (;;) {
        u64 t = now_us();
        u8 b[1500];
        struct sockaddr_in from;
        int n;
        while ((n = trecv(b, sizeof b, &from)) != 0) {
            if (n < 0 || !same(&from, &g_host)) continue;
            u8 type = b[6];
            if (type == L_META && n >= (int)sizeof(LHead) && !comp) {
                LHead h;
                memcpy(&h, b, sizeof h);
                nch = h.b; cl = h.c; rawn = h.d; hash = h.e;
                if (!nch || nch > 200000 || rawn > (1ull << 30)) continue;
                comp = (u8*)malloc((size_t)nch * CH);
                have = (u8*)calloc(nch, 1);
            } else if (type == L_CHUNK && comp && n > (int)offsetof(LChunk, data)) {
                LChunk c;
                memcpy(&c, b, (size_t)n);
                if (c.index >= nch || c.len > CH || (int)(offsetof(LChunk, data) + c.len) != n || have[c.index]) continue;
                memcpy(comp + (size_t)c.index * CH, c.data, c.len);
                have[c.index] = 1;
                fresh++;
                while (base < nch && have[base]) base++;
            }
        }
        if (comp && base == nch) break;
        if (fresh >= 32 || t - last_need > 20000) {           /* where I am, and what I have past it */
            u64 lo = 0, hi = 0;
            for (u32 k = 0; k < WIN && comp && base + k < nch; k++)
                if (have[base + k]) { if (k < 64) lo |= 1ull << k; else hi |= 1ull << (k - 64); }
            lsend(&g_host, L_NEED, comp ? 1 : 0, base, 0, lo, hi, 0);   /* a = 1: I have the META */
            fresh = 0; last_need = t;
        }
        if (t - t0 > 600000000ull) { status("The game did not arrive from the host in time.", 0xFF6B6B); break; }
        if (t - last_draw > 150000) { last_draw = t; progress("Starting: getting the game from the host ...", base, nch ? nch : 1); }
        Sleep(0);
    }
    if (comp && base == nch) {
        u8* raw = (u8*)malloc((size_t)rawn);
        DECOMPRESSOR_HANDLE dh;
        SIZE_T got = 0;
        if (raw && CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &dh)) {
            if (!Decompress(dh, comp, cl, raw, (SIZE_T)rawn, &got)) got = 0;
            CloseDecompressor(dh);
        }
        u32 hd[4];
        if (got == rawn && fnv(1469598103934665603ull, raw, (size_t)rawn) == hash && (memcpy(hd, raw, 16), hd[0] == 0x53434E53u) &&
            16ull + hd[1] + hd[2] == rawn) {
            for (int i = 0; i < 5; i++) lsend(&g_host, L_DONE, 0, 0, 0, 0, 0, 0);
            exi_session_card(raw + 16 + hd[1], hd[2]);
            SnapBuf sb;
            memset(&sb, 0, sizeof sb);
            sb.p = raw + 16; sb.len = sb.cap = hd[1];
            ok = snap_mem_load(&sb);
            if (!ok) status("The host's game state did not load (another version?).", 0xFF6B6B);
        } else status("The game from the host arrived damaged.", 0xFF6B6B);
        free(raw);
    }
    free(comp); free(have);
    fprintf(stderr, "online: start state %s in %.1f s\n", ok ? "loaded" : "NOT loaded", (double)(now_us() - t0) / 1e6);
    olog("game state from the host: %s in %.1f s (%u of %u pieces)", ok ? "loaded" : "NOT loaded", (double)(now_us() - t0) / 1e6,
         base, nch);
    return ok;
}

/* net.c, at the main loop's top in tick mode: make this PC's machine the session's start state */
bool online_prepare(int me, SnapBuf* pre) {
    bool ok = me == 0 ? host_send(pre) : client_get(pre);
    if (ok) lobby_closed();
    else {
        g_begun = false;                                 /* (the page stays open with the reason) */
        const char* e = getenv("SNC_ONLINE_EXIT");
        if (e && *e == 0x31) { fprintf(stderr, "online: start failed: %s%c", g_status, 10); fflush(stderr); exit(2); }   /* tests */
    }
    return ok;
}
/* net.c: the session ended and this PC is back where it was: say why */
void online_session_over(const char* why) {
    fprintf(stderr, "online: %s\n", why);
    if (g_page != P_NONE) { g_page = P_NONE; gfx_ui_overlay(NULL, 0, 0, false); }
    const char* hi = getenv("SNC_HOSTINPUT");
    if (!(hi && !strcmp(hi, "0"))) MessageBoxA(NULL, why, "Online game ended", MB_OK | MB_ICONINFORMATION);
}

/* net.c, every session tick (this PC's input for the tick in *buttons): the port's own pause menu in play */
int online_session_tick(u16* buttons, bool play, bool paused, int me) {
    static bool prev;
    int act = 0;
    {   /* tests: SNC_ONLINE_AUTOPAUSE=resume|all|leave picks that row 60 ticks after the pause menu opened */
        static const char* ap = (const char*)1;
        static int open_ticks;
        if (ap == (const char*)1) ap = getenv("SNC_ONLINE_AUTOPAUSE");
        if (g_page != P_PAUSE) open_ticks = 0;
        else if (ap && *ap && ++open_ticks == 60) {
            g_sel = !strcmp(ap, "leave") ? (g_pause_host ? 2 : 1) : !strcmp(ap, "all") && g_pause_host ? 1 : 0;
            fprintf(stderr, "online: pause menu test: %s%c", ap, 10);
            activate();
        }
    }
    if (g_page == P_PAUSE) online_update();             /* its keys, its drawing (the game's menus are not there) */
    bool st = (*buttons & 0x1000) != 0, edge = st && !prev;
    prev = st;
    if (play && g_page == P_NONE && !(paused && me == 0)) {
        if (edge) {
            g_page = P_PAUSE; g_sel = 0; g_fresh = true; g_dirty = true; g_status[0] = 0;
            g_pause_host = me == 0;
            draw();
        }
        *buttons &= (u16)~0x1000;
    }
    if (g_page == P_PAUSE && !play) { g_page = P_NONE; gfx_ui_overlay(NULL, 0, 0, false); }   /* the race ended */
    if (g_pause_all > 0) { *buttons |= 0x1000; g_pause_all--; }
    if (g_pause_leave) { g_pause_leave = false; act = 3; }
    return act;
}

/* net.c: a notice while the game waits (other players loading, a slow player), presented at once; NULL = off */
static bool g_notice_on;
void online_notice(const char* text) {
    void gfxq_present_again(void);
    if (!text) {
        if (g_notice_on) { g_notice_on = false; if (g_page == P_NONE) gfx_ui_overlay(NULL, 0, 0, false); }
        return;
    }
    if (g_page != P_NONE) return;                        /* (a lobby / pause page is drawn already) */
    const int W = 640 * S, H = 480 * S;
    if (!uid_begin(W, H)) return;
    uid_rect(120 * S, 196 * S, 400 * S, 70 * S, 10, 0x15181F, 0x3C4250, 2);
    uid_text(120 * S, 204 * S, 400 * S, 26 * S, "ONLINE", 22, 1, 0xF2C14E, 1, 0);
    uid_text(130 * S, 230 * S, 380 * S, 28 * S, text, 18, 1, 0xE3E7EE, 1, 0);
    {   static u32 spin; static const char* const SP[4] = {"|", "/", "-", "\\"};    /* it moves: not frozen */
        uid_text(470 * S, 204 * S, 40 * S, 26 * S, SP[spin++ & 3], 20, 1, 0x9AA3B5, 1, 0); }
    uid_alpha_rect(0, 0, W, H, 240);
    gfx_ui_overlay(uid_end(), W, H, true);
    g_notice_on = true;
    SDL_PumpEvents();
    gfxq_present_again();
}

/* ---- THE LOBBY UNDER THE GAME'S OWN SCREENS (host / client mode, 2026-11-25; netmgr.c, tools/portui.py) ----
   The same lobby (UDP 7100, the contract, LAN search, join, pings, the players' order), without drawing or input:
   the game's online screens show it (their rows' text from online_lobby_*), the game's buttons drive it. Starting
   (the host's Start Game; a player: the host's L_START) opens a host / client mode session in this process - no
   restart, no start state sent (every PC runs its own game: net.c SNC_NETMGR). */
bool online_lobby_open(int host) {
    online_open(host ? 2 : 1);
    g_headless = true;
    g_dirty = false;
    return g_page == (host ? P_HOST : P_LAN) && g_ls != INVALID_SOCKET;
}
void online_lobby_close(void) {
    if (g_page != P_NONE && !g_begun) page_close();
    g_headless = false;
}
bool online_lobby_on(void) { return g_headless && g_page != P_NONE; }
/* the players: row k -> "Player n ..." (empty: no such player); returns how many */
int online_lobby_players(char rows[4][64]) {
    int n = 0;
    for (int i = 0; i < 4; i++) rows[i][0] = 0;
    if (g_page == P_HOST) {
        for (int i = 0; i < MAXP; i++) if (g_peers[i].used) {
            if (i == 0) snprintf(rows[n], 64, "Player %d   (host, you)", n + 1);
            else snprintf(rows[n], 64, "Player %d   %s   %.0f ms", n + 1, addr_str(&g_peers[i].addr), g_peers[i].ping);
            n++;
        }
    } else if (g_page == P_CLIENT && g_connected) {
        for (int i = 0; i < g_lobby_np && i < 4; i++) {
            snprintf(rows[n], 64, "Player %d%s%s", i + 1, i == 0 ? "   (host)" : "", i == g_my_slot ? "   (you)" : "");
            n++;
        }
    }
    return n;
}
/* the games found on this network (the Join screen): row k, returns how many */
int online_lobby_found(char rows[4][64]) {
    int n = 0;
    for (int i = 0; i < 4; i++) rows[i][0] = 0;
    for (int i = 0; i < g_nfound && n < 4; i++, n++)
        snprintf(rows[n], 64, "%s   %d / %d players%s", addr_str(&g_found[i].addr), g_found[i].players, g_found[i].max,
                 g_found[i].state ? "   (started)" : "");
    return n;
}
bool online_lobby_join_found(int k) {
    if (g_page != P_LAN || k < 0 || k >= g_nfound || g_found[k].state || g_found[k].players >= g_found[k].max) return false;
    struct sockaddr_in a = g_found[k].addr;
    join_to(&a);
    return true;
}
bool online_lobby_connected(void) { return g_page == P_CLIENT && g_connected; }
const char* online_lobby_status(void) { return g_status; }
int online_lobby_count(void) { return g_page == P_HOST ? host_players() : g_page == P_CLIENT ? g_lobby_np : 0; }
/* the host's Start Game: false = not yet (fewer than 2 players) */
bool online_lobby_start(void) {
    if (g_page != P_HOST || host_players() < 2 || g_starting) return false;
    g_sel = 0;
    activate();
    return true;
}
/* net.c: a host / client mode session opened (no start state): the lobby socket is closed (the session's own takes
   its port) */
void online_lobby_started(void) { lobby_closed(); g_headless = false; }
/* the online screens' status line: 1 host lobby, 2 join (LAN search), 3 joined (client lobby); 0 none */
int online_lobby_page(void) {
    if (!g_headless) return g_page == P_CLIENT ? 3 : 0;
    return g_page == P_HOST ? 1 : g_page == P_LAN ? 2 : g_page == P_CLIENT ? 3 : 0;
}
void online_lobby_my_address(char* s, size_t n) {
    u32 ips[8];
    int k = 0, m = local_ips(ips, 8);
    s[0] = 0;
    for (int i = 0; i < m && i < 2; i++) {
        char ip[32];
        inet_ntop(AF_INET, &ips[i], ip, sizeof ip);
        k += snprintf(s + k, n - (size_t)k, "%s%s", i ? ", " : "", ip);
    }
    if (!m) snprintf(s, n, "no network");
}
/* Enter Address (the Join screen): the port's address page for typing, then back to the game's screens */
static bool g_addr_return;
void online_lobby_address(void) {
    g_headless = false;
    g_addr_return = true;
    g_page = P_JOIN; g_sel = 0; g_dirty = true; g_fresh = true;
}
bool online_lobby_address_done(void) {            /* (online.c's join_to / page_close: back under the game's screens) */
    if (!g_addr_return) return false;
    g_addr_return = false;
    g_headless = true;
    gfx_ui_overlay(NULL, 0, 0, false);
    return true;
}
void online_lobby_set_online(bool on) { g_host_online = on; }
bool online_lobby_is_online(void) { return g_host_online; }
