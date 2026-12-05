/* Netplay transport (PC_PORT_PLAN.md 7.8): UDP, non-blocking, one socket per process, peers by address.
   Test shim SNC_NETSIM=<latency ms>:<jitter ms>:<loss percent> (e.g. 50:10:2): every outgoing packet is dropped
   with that probability, else held back for latency +- jitter and sent when due (so packets can also arrive out of
   order, as on the internet). The shim uses its own random numbers (host side; nothing of the guest).

   STAR (SNC_NETSTAR=1, sessions started from the online lobby, online.c): player 1 is the host and the only one
   whose address is known (and the only one that needs a forwarded port). Every packet goes wrapped (RELAY header:
   from, to): a player sends all of theirs to the host; the host takes those for itself and forwards the others
   to their player. The host learns a player's address from their packets - only from those whose payload passes
   the session's own check (net.c: token + keyed checksum, ns_set_check), so a stranger cannot take a place. A
   peer address "*" = not known yet (learned). */
#include <winsock2.h>
#include <ws2tcpip.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXPEER 8
static SOCKET g_s = INVALID_SOCKET;
static struct sockaddr_in g_peer[MAXPEER];
static int g_npeer;
static int g_lat, g_jit, g_loss;               /* shim */
static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
typedef struct { uint64_t due; int peer, n; uint8_t d[1400]; } Held;
#define HELD 4096
static Held g_held[HELD];
static int g_nheld;
static uint64_t g_sent, g_dropped, g_recvd, g_relayed;
static bool g_star, g_known[MAXPEER];
static int g_self;
#define RMAGIC 0x59524E53u                    /* "SNRY" */
typedef struct { uint32_t magic; uint8_t from, to, pad[2]; } RHead;
static bool (*g_check)(const void*, int);
void ns_set_check(bool (*f)(const void*, int)) { g_check = f; }

static uint64_t now_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e6 / (double)f.QuadPart);
}
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 16); }

static bool parse(const char* s, struct sockaddr_in* a) {
    char host[128];
    const char* c = strrchr(s, ':');
    if (!c || c - s >= (int)sizeof host) return false;
    memcpy(host, s, (size_t)(c - s));
    host[c - s] = 0;
    memset(a, 0, sizeof *a);
    a->sin_family = AF_INET;
    a->sin_port = htons((u_short)atoi(c + 1));
    return inet_pton(AF_INET, host, &a->sin_addr) == 1;
}

/* bind to `self` (host:port) and remember the peers (host:port each, index = player) */
bool ns_open(const char* self, int npeer, const char* const* peers, uint32_t seed) {
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return false;
    struct sockaddr_in me;
    if (!parse(self, &me)) { fprintf(stderr, "net: bad address %s\n", self); return false; }
    g_s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_s == INVALID_SOCKET) return false;
    /* (the lobby's process may still hold the port for a moment: a few tries) */
    int tries = 0;
    while (bind(g_s, (struct sockaddr*)&me, sizeof me) != 0) {
        if (++tries > 50) { fprintf(stderr, "net: cannot bind %s\n", self); return false; }
        Sleep(100);
    }
    u_long nb = 1;
    ioctlsocket(g_s, FIONBIO, &nb);
    int buf = 1 << 20;
    setsockopt(g_s, SOL_SOCKET, SO_RCVBUF, (const char*)&buf, sizeof buf);
    g_npeer = npeer < MAXPEER ? npeer : MAXPEER;
    const char* st = getenv("SNC_NETSTAR");
    g_star = st && *st && strcmp(st, "0");
    g_self = (int)seed - 1;
    for (int i = 0; i < g_npeer; i++) {
        g_known[i] = false;
        if (!peers[i] || !strcmp(peers[i], "*")) continue;
        if (!parse(peers[i], &g_peer[i])) { fprintf(stderr, "net: bad address %s\n", peers[i]); return false; }
        g_known[i] = i != g_self;
    }
    if (g_star) fprintf(stderr, "net: star: %s\n", g_self == 0 ? "host (relays the others)" : "through the host");
    const char* e = getenv("SNC_NETSIM");
    if (e && *e) {
        g_lat = atoi(e);
        const char* c = strchr(e, ':');
        if (c) { g_jit = atoi(c + 1); c = strchr(c + 1, ':'); if (c) g_loss = atoi(c + 1); }
        fprintf(stderr, "net: shim: %d ms latency, +-%d ms jitter, %d%% loss\n", g_lat, g_jit, g_loss);
    }
    g_rng ^= (uint64_t)seed * 0xBF58476D1CE4E5B9ull;
    return true;
}

static void raw_send(int peer, const void* p, int n) {
    if (peer < 0 || peer >= g_npeer || g_s == INVALID_SOCKET) return;
    if (g_star) {                                  /* wrapped; a player's go to the host */
        uint8_t b[1500];
        RHead h = {RMAGIC, (uint8_t)g_self, (uint8_t)peer, {0, 0}};
        memcpy(b, &h, sizeof h);
        memcpy(b + sizeof h, p, (size_t)n);
        int via = g_self == 0 ? peer : 0;
        if (!g_known[via]) return;
        sendto(g_s, (const char*)b, n + (int)sizeof h, 0, (struct sockaddr*)&g_peer[via], sizeof g_peer[via]);
        return;
    }
    sendto(g_s, (const char*)p, n, 0, (struct sockaddr*)&g_peer[peer], sizeof g_peer[peer]);
}

/* the shim's packets that are due now */
void ns_pump(void) {
    if (!g_nheld) return;
    uint64_t t = now_us();
    int j = 0;
    for (int i = 0; i < g_nheld; i++) {
        if (g_held[i].due <= t) raw_send(g_held[i].peer, g_held[i].d, g_held[i].n);
        else g_held[j++] = g_held[i];
    }
    g_nheld = j;
}

static int g_maxsz;                                /* the largest packet sent (online_log.txt) */
static bool g_first[MAXPEER];                      /* the first packet from each player logged */
void online_logf(const char* fmt, ...);
void ns_send(int peer, const void* p, int n) {
    if (n <= 0 || n > 1400) { if (n > 1400) online_logf("session: a %d-byte packet was too big to send", n); return; }
    g_sent++;
    if (n > g_maxsz) g_maxsz = n;
    if (!g_lat && !g_jit && !g_loss) { raw_send(peer, p, n); return; }
    if (g_loss && (int)(rnd() % 100) < g_loss) { g_dropped++; return; }
    if (g_nheld >= HELD) { g_dropped++; return; }
    int j = g_jit ? (int)(rnd() % (uint32_t)(2 * g_jit + 1)) - g_jit : 0;
    int d = g_lat + j < 0 ? 0 : g_lat + j;
    Held* h = &g_held[g_nheld++];
    h->due = now_us() + (uint64_t)d * 1000u;
    h->peer = peer; h->n = n;
    memcpy(h->d, p, (size_t)n);
}

/* one received packet (0: none); *peer = its sender's index, -1 = unknown address */
int ns_recv(void* buf, int cap, int* peer) {
    ns_pump();
    if (g_s == INVALID_SOCKET) return 0;
    struct sockaddr_in from;
    int fl = sizeof from;
    if (g_star) {
        for (;;) {
            uint8_t b[1500];
            fl = sizeof from;
            int n = recvfrom(g_s, (char*)b, sizeof b, 0, (struct sockaddr*)&from, &fl);
            if (n <= 0) return 0;
            RHead h;
            if (n < (int)sizeof h) continue;
            memcpy(&h, b, sizeof h);
            int m = n - (int)sizeof h;
            if (h.magic != RMAGIC || h.from >= g_npeer || h.to >= g_npeer || h.from == g_self || m > cap) continue;
            if (g_self == 0) {
                /* the host: a player's packet - checked, its address learned; for me, or forwarded */
                if (g_check && !g_check(b + sizeof h, m)) continue;
                g_peer[h.from] = from;
                g_known[h.from] = true;
                if (h.to != 0) {
                    if (g_known[h.to]) { sendto(g_s, (const char*)b, n, 0, (struct sockaddr*)&g_peer[h.to], sizeof g_peer[h.to]); g_relayed++; }
                    continue;
                }
            } else if (!g_known[0] || from.sin_addr.s_addr != g_peer[0].sin_addr.s_addr || from.sin_port != g_peer[0].sin_port) continue;
            if (h.to != g_self) continue;
            g_recvd++;
            if (h.from < MAXPEER && !g_first[h.from]) {
                g_first[h.from] = true;
                char ip[32];
                inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
                online_logf("session: first game packet from player %d (via %s:%d)", h.from + 1, ip, ntohs(from.sin_port));
            }
            memcpy(buf, b + sizeof h, (size_t)m);
            *peer = h.from;
            return m;
        }
    }
    int n = recvfrom(g_s, (char*)buf, cap, 0, (struct sockaddr*)&from, &fl);
    if (n <= 0) return 0;
    g_recvd++;
    *peer = -1;
    for (int i = 0; i < g_npeer; i++)
        if (g_peer[i].sin_port == from.sin_port && g_peer[i].sin_addr.s_addr == from.sin_addr.s_addr) *peer = i;
    return n;
}

uint64_t ns_now_us(void) { return now_us(); }
void ns_report(void) {
    online_logf("session packets: %llu sent (largest %d bytes), %llu received, %llu relayed", (unsigned long long)g_sent,
                g_maxsz, (unsigned long long)g_recvd, (unsigned long long)g_relayed);
    if (g_sent) fprintf(stderr, "net: packets: %llu sent (%llu dropped by the shim), %llu received, %llu relayed\n",
                        (unsigned long long)g_sent, (unsigned long long)g_dropped, (unsigned long long)g_recvd,
                        (unsigned long long)g_relayed);
}

/* a session started inside a running game ends: the socket closed, the next session opens its own */
void ns_close(void) {
    memset(g_first, 0, sizeof g_first);
    g_maxsz = 0;
    if (g_s != INVALID_SOCKET) closesocket(g_s);
    g_s = INVALID_SOCKET;
    g_npeer = 0; g_nheld = 0; g_star = false; g_lat = g_jit = g_loss = 0;
    g_sent = g_dropped = g_recvd = g_relayed = 0;
    for (int i = 0; i < MAXPEER; i++) g_known[i] = false;
}
