/* THE SNC TOOL: TRIGGERS, CHECKPOINTS, BOOSTS, ENTITIES, PATHS, AGGRO RANGES AND RESPAWN (GL thread).
   Ported from shrek_collision_tools: checkpoints.py, boosts.py, triggers.py, entities.py, aipath.py, progress.py and
   snc_viewer.py (trigger_setup, update_triggers, resp_setup, respawn_map, update_resp_x).

   LEVEL TEXT: the level's entity file stays in RAM as text during a race (PLACEMENTS { ... } CONNECTIONS { ... }):
   "\n\tEntity<Type> |_ENTITIES|<name>\r\n\t{ ... \n\t}" blocks with a Transform (4 rows: right, up, at, position) and
   fields "<type> <field> = <value>"; CONNECTIONS lines "<from> <Output> <to> <Input>". X is mirrored in game.
   - checkpoints: EntityLevel m_pFirstCheckPoint -> EntityCheckPoint chain (m_pNextCheckPoint, m_bFinishLine), each
     triggered by the EntityAreaTrigger boxes that CONNECT ..._Output_Enter -> EntityCheckPoint_Input_Trigger
     (Transform + m_v4Extent half sizes). Next = player entity +0xAC0 (live checkpoint, class 0x802AB300, position
     +0x98). Green = next, white = finish line, blue = the others.
   - boosts: EntityBoostTrigger (Transform + m_pAreaTrigger block whose Transform is relative to it); with
     m_pBoostJumpFrame = purple (launch, a line to that EntityFrame), else blue.
   - triggers: every other box, by what entering it leads to (also through EntityTimer / EntityAccumulator): death
     (EntityRespawnPlayer_Input_Respawn, red), camera (EntityCamera_Input_* / EntityCameraFX_Input_*, yellow, a line to
     the camera), damage (EntitySpinoutTrigger, orange), other (white). Each box is tied to its live area trigger object
     (class 0x802B8F50: +0x70 half sizes, +0x80/+0x90/+0xA0 rows, +0xB0 position; same half sizes, nearest position) and
     its owner (the area trigger itself, else [area +0x18] - 0xC): flags halfword +8 bit 0 = switched on (hidden when
     off, unless "show switched off": dim). Moving ones (m_pAttachedEntity) follow their live object. Also every racer's
     melee swipe (racer entity +0xB2C, class 0x802AB620, area [+0xCC] class 0x802B90E0: rows +0x198, half sizes +0x1D8,
     on = flags bit 2), creatures' attack boxes (EntitySpinoutTrigger objects 0x802B1BB0 not in the text) and live
     explosions (0x802AC5C0: radius +0xC4 on a bone [+0xEC] +0x30; owner [+0x18] - 0xC): spheres.
   - links: every CONNECTIONS line with a position at both ends (box centre, else the entity's), dim at the source,
     bright with a cross at the target; colour by what the target does; switching something off = darker.
   - entities: rigid bodies (type +4 = 0x80344530 in the Physics heap, owned by an EntityDynamicObject 0x802B8780):
     spheres / convex hulls (as their box) of their collision aggregate in the body frame (+0x60 rows, +0x90 origin);
     flags +0x2C4: 0x2000 breakable (orange), 0x40 pickup (green, 0x100 = collected), else creature (pink).
   - entity paths: "Entity m_p...Path = <EntityFrame>" chains (m_pNext), arrows and waypoint crosses; ghosts' roam
     circles (dim) and live heading arrows; dangling spiders' drop lines; lab technicians' throws (m_pThrowTarget);
     a red line from a patroller to the racer it chases (+0xBC = that racer entity's id, entity +4).
   - aggro: patrollers (0x802AFC70: +0x50 dynamic object, +0x104 EntityStaticPatroller: +0xAC alert range^2), ghosts
     (static 0x803EF5DC +0xB0), evil trees (0x802AC430: +0x98 position, +0xB4 attack range^2): a circle, red while
     chasing.
   RESPAWN (aipath.py): the racing line (progress manager +0x14 -> map object +0x10 = path: section count, node count,
   u16 section offsets, 16-byte nodes {s16 x, y, z, next, dir x3, u16 flags: bit 15 = no respawn}; sections: s16 x, y, z
   then 12-byte links {start width, start node << 8 | target section, ...} ended by -1). The respawn record (player
   entity +0xC0: section, start node, current node, next section) is copied from the current one (+0xC4) while on the
   ground, except while the last node passed is a no-respawn node. Respawn tint: per polygon the node one would be
   past there (the nearest link segment; outside a corner the later one) -> red if no-respawn. Respawn X: the record's
   newest unflagged node, a post 5 up (where the racer appears); white posts = every respawn point (Respawn tint). */
#include "tool_int.h"
#include "colcheck.h"                                     /* (the Respawn tint: cc_resp_node, cc_resp_color) */

#include <SDL3/SDL.h>

/* ---------------- level text ---------------- */
typedef struct { const char *type, *name, *body; int tlen, nlen, blen; } Ent;
static char* g_text;
static int g_textlen;
static Ent* g_ents;
static int g_nents;
static int* g_hash;                                    /* open addressing: entity index + 1 */
static int g_hcap;
typedef struct { int a, b; const char *out, *in; int olen, ilen; } Con;  /* entity indices (-1: unknown) */
static Con* g_cons;
static int g_ncons;

static u32 fnv(const char* s, int n) { u32 h = 0x811C9DC5u; for (int i = 0; i < n; i++) { h ^= (u8)s[i]; h *= 0x01000193u; } return h; }
static int ent_find(const char* s, int n) {
    if (!g_hcap) return -1;
    for (u32 h = fnv(s, n) & (u32)(g_hcap - 1);; h = (h + 1) & (u32)(g_hcap - 1)) {
        int e = g_hash[h] - 1;
        if (e < 0) return -1;
        if (g_ents[e].nlen == n && !memcmp(g_ents[e].name, s, (size_t)n)) return e;
    }
}
static bool is_w(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static bool is_nm(char c) { return is_w(c) || c == '|'; }
static const char* memfind(const char* h, int hn, const char* nd) {
    int n = (int)strlen(nd);
    for (int i = 0; i + n <= hn; i++) if (h[i] == nd[0] && !memcmp(h + i, nd, (size_t)n)) return h + i;
    return NULL;
}
static bool type_is(const Ent* e, const char* t) { return e->tlen == (int)strlen(t) && !memcmp(e->type, t, (size_t)e->tlen); }

/* the text (copied) and its entities / connections */
static bool text_load(void) {
    const char* ram = (const char*)g_m.cpu->ram;
    const int N = (int)SNC_GAME_RAM;
    const char* key = "m_pFirstCheckPoint = ";
    for (int i = 0;; i++) {
        const char* f = memfind(ram + i, N - i, key);
        if (!f) return false;
        i = (int)(f - ram);
        int a = -1;
        for (int k = i; k > i - 0x2000 && k > 10; k--) if (!memcmp(ram + k, "PLACEMENTS", 10)) { a = k; break; }
        if (a < 0) continue;
        const char* c = memfind(ram + i, N - i, "CONNECTIONS");
        if (!c) return false;
        int end = (int)(c - ram);
        while (end < N && ram[end]) end++;
        g_textlen = end - a;
        g_text = (char*)malloc((size_t)g_textlen + 1);
        memcpy(g_text, ram + a, (size_t)g_textlen);
        g_text[g_textlen] = 0;
        return true;
    }
}
static void text_parse(void) {
    const char* t = g_text;
    int n = g_textlen, cap = 0;
    for (int i = 0; i + 8 < n; i++) {
        if (t[i] != '\n' || t[i + 1] != '\t' || memcmp(t + i + 2, "Entity", 6)) continue;
        int p = i + 2, ts = p;
        while (p < n && is_w(t[p])) p++;
        int te = p;
        if (p >= n || t[p] != ' ' || t[p + 1] != '|') continue;
        int ns = ++p;
        while (p < n && is_nm(t[p])) p++;
        int ne = p;
        if (p < n && t[p] == '\r') p++;
        if (p + 2 >= n || t[p] != '\n' || t[p + 1] != '\t' || t[p + 2] != '{') continue;
        int bs = p + 3, be = -1;
        for (int q = bs; q + 2 < n; q++) if (t[q] == '\n' && t[q + 1] == '\t' && t[q + 2] == '}') { be = q; break; }
        if (be < 0) break;
        if (g_nents == cap) { cap = cap ? cap * 2 : 1024; g_ents = (Ent*)realloc(g_ents, sizeof(Ent) * (size_t)cap); }
        g_ents[g_nents++] = (Ent){t + ts, t + ns, t + bs, te - ts, ne - ns, be - bs};
        i = be;
    }
    g_hcap = 1; while (g_hcap < 2 * g_nents + 2) g_hcap *= 2;
    g_hash = (int*)calloc((size_t)g_hcap, sizeof(int));
    for (int e = 0; e < g_nents; e++) {
        u32 h = fnv(g_ents[e].name, g_ents[e].nlen) & (u32)(g_hcap - 1);
        while (g_hash[h]) h = (h + 1) & (u32)(g_hcap - 1);
        g_hash[h] = e + 1;
    }
    /* CONNECTIONS: "<|name> <Output> <|name> <Input>" */
    const char* c = memfind(t, n, "CONNECTIONS");
    if (!c) return;
    int cc = 0;
    for (int p = (int)(c - t); p < n; p++) {
        if (t[p] != '|' || (p > 0 && is_nm(t[p - 1]))) continue;
        int q = p, a0 = q; while (q < n && is_nm(t[q])) q++;
        int a1 = q;
        if (q >= n || t[q] != ' ') continue;
        int o0 = ++q; while (q < n && is_w(t[q])) q++;
        int o1 = q;
        if (o1 == o0 || q >= n || t[q] != ' ' || t[q + 1] != '|') continue;
        int b0 = ++q; while (q < n && is_nm(t[q])) q++;
        int b1 = q;
        if (q >= n || t[q] != ' ') continue;
        int i0 = ++q; while (q < n && is_w(t[q])) q++;
        int i1 = q;
        if (i1 == i0) continue;
        if (g_ncons == cc) { cc = cc ? cc * 2 : 1024; g_cons = (Con*)realloc(g_cons, sizeof(Con) * (size_t)cc); }
        g_cons[g_ncons++] = (Con){ent_find(t + a0, a1 - a0), ent_find(t + b0, b1 - b0), t + o0, t + i0, o1 - o0, i1 - i0};
        p = i1 - 1;
    }
}
/* field "key = value": the value's start (NULL: not there) */
static const char* field(const char* body, int blen, const char* key) {
    const char* end = body + blen;
    for (const char* f = body; (f = memfind(f, (int)(end - f), key)) != NULL; f++) {
        const char* v = f + strlen(key);
        if (v >= end || (*v != ' ' && *v != '=')) continue;      /* (m_pNext must not match m_pNextCheckPoint) */
        while (v < end && *v == ' ') v++;
        if (v < end && *v == '=') v++; else continue;
        while (v < end && *v == ' ') v++;
        return v;
    }
    return NULL;
}
static bool eq(const char* s, int n, const char* x) { return n == (int)strlen(x) && !memcmp(s, x, (size_t)n); }
static int ref_ent(const char* body, int blen, const char* key) {   /* "key = |_ENTITIES|name" -> entity */
    const char* v = field(body, blen, key);
    if (!v || *v != '|') return -1;
    const char* e = v; while (e < body + blen && is_nm(*e)) e++;
    return ent_find(v, (int)(e - v));
}
static bool num(const char** s, const char* end, float* out) {     /* -?[\d.]+ */
    const char* p = *s;
    if (p < end && *p == '-') p++;
    const char* d = p;
    while (p < end && ((*p >= '0' && *p <= '9') || *p == '.')) p++;
    if (p == d) return false;
    char buf[48]; int l = (int)(p - *s); if (l > 47) l = 47;
    memcpy(buf, *s, (size_t)l); buf[l] = 0;
    *out = strtof(buf, NULL);
    *s = p;
    return true;
}
/* the first 4 rows "a b c d" after "Transform" (within 400 characters): rows[0..3] = right, up, at, position */
static bool transform(const char* body, int blen, float rows[4][3]) {
    const char* t = memfind(body, blen, "Transform");
    if (!t) return false;
    const char* end = t + 400 < body + blen ? t + 400 : body + blen;
    int r = 0;
    for (const char* p = t; p < end && r < 4;) {
        const char* q = p; float v[4]; int k = 0;
        while (k < 4 && num(&q, end, &v[k])) { k++; if (k < 4) { if (q < end && *q == ' ') q++; else break; } }
        if (k == 4) { rows[r][0] = v[0]; rows[r][1] = v[1]; rows[r][2] = v[2]; r++; p = q; }
        else p++;
    }
    return r == 4;
}
static bool extent(const char* body, int blen, float e[3]) {
    const char* v = field(body, blen, "m_v4Extent");
    if (!v) return false;
    const char* end = body + blen;
    for (int k = 0; k < 3; k++) { if (!num(&v, end, &e[k])) return false; if (v < end && *v == ' ') v++; }
    return true;
}
static void mir(float* v) { v[0] = -v[0]; }
/* a box entity: centre, axes (scaled), half sizes; game coordinates */
static bool ent_box(const Ent* e, float c[3], float ax[3][3], float ext[3]) {
    float o[4][3];
    if (!transform(e->body, e->blen, o) || !extent(e->body, e->blen, ext)) return false;
    const char* at = memfind(e->body, e->blen, "m_pAreaTrigger");
    float in[4][3];
    if (at && transform(at, e->blen - (int)(at - e->body), in)) {
        for (int r = 0; r < 4; r++) {
            float w[3];
            for (int k = 0; k < 3; k++) w[k] = in[r][0] * o[0][k] + in[r][1] * o[1][k] + in[r][2] * o[2][k];
            if (r < 3) memcpy(ax[r], w, 12); else for (int k = 0; k < 3; k++) c[k] = o[3][k] + w[k];
        }
    } else { memcpy(ax[0], o[0], 12); memcpy(ax[1], o[1], 12); memcpy(ax[2], o[2], 12); memcpy(c, o[3], 12); }
    mir(c); mir(ax[0]); mir(ax[1]); mir(ax[2]);
    return true;
}
static bool ent_pos(int e, float p[3]) {                          /* box centre, else the transform position */
    if (e < 0) return false;
    float ax[3][3], ext[3], rows[4][3];
    if (ent_box(&g_ents[e], p, ax, ext)) return true;
    if (!transform(g_ents[e].body, g_ents[e].blen, rows)) return false;
    memcpy(p, rows[3], 12); mir(p);
    return true;
}
static bool starts(const char* s, int n, const char* pre) { int l = (int)strlen(pre); return n >= l && !memcmp(s, pre, (size_t)l); }
static bool contains(const char* s, int n, const char* x) { return memfind(s, n, x) != NULL; }

/* ---------------- boxes ---------------- */
enum { K_DEATH, K_CAMERA, K_DAMAGE, K_OTHER, K_BLUE, K_PURPLE, NK };
static const u32 KFILL[NK] = {0xFF202040, 0xFFD02030, 0xFF801040, 0xD0D0D020, 0x2090FF38, 0xB040FF38};
static const u32 KLINE[NK] = {0xFF4040F0, 0xFFE040E0, 0xFF9020F0, 0xE0E0E0A0, 0x50B0FFE0, 0xD070FFE0};
#define LIVE_CLASS 0x802B8F50u
typedef struct {
    int kind, ent;                         /* ent: the level text entity (-1: found in RAM only) */
    float c[3], ax[3][3], ext[3];
    bool cam_on, tgt_on; float cam[3], tgt[3];
    bool attached, sphere, area_type, active, gone;
    float rad;
    u32 live, cls, rows_at, owner, ocls, on_mask, bonemat;
} Trig;
static Trig* g_tr;
static int g_ntr, g_trcap;
static Trig* trig_new(void) {
    if (g_ntr == g_trcap) { g_trcap = g_trcap ? g_trcap * 2 : 256; g_tr = (Trig*)realloc(g_tr, sizeof(Trig) * (size_t)g_trcap); }
    Trig* t = &g_tr[g_ntr++];
    memset(t, 0, sizeof *t);
    t->ent = -1; t->on_mask = 1; t->active = true; t->rows_at = 0x80; t->cls = LIVE_CLASS;
    return t;
}
static void corners(const float c[3], const float ax[3][3], const float e[3], float cs[8][3]) {
    for (int i = 0; i < 8; i++) {
        float sx = (i & 4) ? 1.f : -1.f, sy = (i & 2) ? 1.f : -1.f, sz = (i & 1) ? 1.f : -1.f;
        for (int k = 0; k < 3; k++) cs[i][k] = c[k] + sx * e[0] * ax[0][k] + sy * e[1] * ax[1][k] + sz * e[2] * ax[2][k];
    }
}
static const int FACES[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
static const int EDGES[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
static void box(VBuf* f, VBuf* l, float cs[8][3], u32 cf, u32 cl) {
    if (f && (cf & 0xFF))
        for (int i = 0; i < 6; i++) {
            const int* q = FACES[i];
            vb_put(f, cs[q[0]], cf); vb_put(f, cs[q[1]], cf); vb_put(f, cs[q[2]], cf);
            vb_put(f, cs[q[0]], cf); vb_put(f, cs[q[2]], cf); vb_put(f, cs[q[3]], cf);
        }
    for (int i = 0; i < 12; i++) vb_line(l, cs[EDGES[i][0]], cs[EDGES[i][1]], cl);
}
static void cross3(VBuf* l, const float* p, float s, u32 col) {
    for (int k = 0; k < 3; k++) {
        float a[3] = {p[0], p[1], p[2]}, b[3] = {p[0], p[1], p[2]};
        a[k] -= s; b[k] += s;
        vb_line(l, a, b, col);
    }
}
static void diamond(VBuf* l, const float* p, float s, u32 col) {
    float x = p[0], y = p[1], z = p[2];
    float P[6][3] = {{x - s, y, z}, {x, y + s, z}, {x + s, y, z}, {x, y - s, z}, {x, y, z - s}, {x, y, z + s}};
    const int E[8][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 1}, {1, 5}, {5, 3}, {3, 4}};
    for (int i = 0; i < 8; i++) vb_line(l, P[E[i][0]], P[E[i][1]], col);
}
static void rings(VBuf* l, const float* c, float r, int n, u32 col) {
    static const int AX[3][2] = {{0, 1}, {1, 2}, {0, 2}};
    for (int a = 0; a < 3; a++) {
        float prev[3];
        for (int i = 0; i <= n; i++) {
            float p[3] = {c[0], c[1], c[2]}, an = 6.2831853f * (float)i / (float)n;
            p[AX[a][0]] += r * cosf(an); p[AX[a][1]] += r * sinf(an);
            if (i) vb_line(l, prev, p, col);
            memcpy(prev, p, 12);
        }
    }
}
static void circle_h(VBuf* l, const float* c, float r, int n, u32 col) {
    float prev[3];
    for (int i = 0; i <= n; i++) {
        float an = 6.2831853f * (float)i / (float)n, p[3] = {c[0] + r * cosf(an), c[1], c[2] + r * sinf(an)};
        if (i) vb_line(l, prev, p, col);
        memcpy(prev, p, 12);
    }
}
static void arrow_h(VBuf* l, const float* a, const float* b, u32 col, bool line) {   /* head at b, along a -> b */
    float dx = b[0] - a[0], dz = b[2] - a[2], L = sqrtf(dx * dx + dz * dz);
    if (L < 1e-6f) L = 1;
    float ux = dx / L, uz = dz / L;
    if (line) vb_line(l, a, b, col);
    for (int s = -1; s <= 1; s += 2) {
        float t[3] = {b[0] - 1.5f * ux + (float)s * 0.9f * uz, b[1], b[2] - 1.5f * uz - (float)s * 0.9f * ux};
        vb_line(l, b, t, col);
    }
}
static u32 dim(u32 c, u32 k) { u32 a = (c & 0xFF) / k; return (c & 0xFFFFFF00u) | (a < 0x10 ? 0x10 : a); }

/* ---------------- checkpoints ---------------- */
#define CP_CLASS 0x802AB300u
typedef struct { float c[3], ax[3][3], ext[3]; int cp; } CpBox;
static float g_cp_pos[64][3];
static bool g_cp_fin[64];
static int g_ncp;
static CpBox* g_cpb;
static int g_ncpb;
static void checkpoints_parse(void) {
    int first = -1;
    for (int e = 0; e < g_nents && first < 0; e++) first = ref_ent(g_ents[e].body, g_ents[e].blen, "m_pFirstCheckPoint");
    int cur = first, cap = 0;
    static int order[64];
    while (cur >= 0 && g_ncp < 64) {
        for (int i = 0; i < g_ncp; i++) if (order[i] == cur) { cur = -1; break; }
        if (cur < 0) break;
        order[g_ncp] = cur;
        const Ent* e = &g_ents[cur];
        float rows[4][3];
        if (transform(e->body, e->blen, rows)) { memcpy(g_cp_pos[g_ncp], rows[3], 12); mir(g_cp_pos[g_ncp]); }
        else g_cp_pos[g_ncp][1] = -1e9f;
        g_cp_fin[g_ncp] = memfind(e->body, e->blen, "m_bFinishLine = 1") != NULL;
        for (int k = 0; k < g_ncons; k++) {
            const Con* c = &g_cons[k];
            if (c->b != cur || c->a < 0 || !eq(c->in, c->ilen, "EntityCheckPoint_Input_Trigger") ||
                !eq(c->out, c->olen, "EntityAreaTrigger_Output_Enter")) continue;
            CpBox b;
            if (!ent_box(&g_ents[c->a], b.c, b.ax, b.ext)) continue;
            b.cp = g_ncp;
            if (g_ncpb == cap) { cap = cap ? cap * 2 : 64; g_cpb = (CpBox*)realloc(g_cpb, sizeof(CpBox) * (size_t)cap); }
            g_cpb[g_ncpb++] = b;
        }
        g_ncp++;
        cur = ref_ent(e->body, e->blen, "m_pNextCheckPoint");
    }
}
static int cp_next(void) {                                         /* index of the checkpoint to hit next (-1) */
    u32 p = tool_player_entity(tool_player_kart());
    u32 o = p ? rok(p + 0xAC0) : 0;
    if (!ok(o, 0xA4) || r32(o) != CP_CLASS) return -1;
    float q[3] = {rf(o + 0x98), rf(o + 0x9C), rf(o + 0xA0)};
    for (int i = 0; i < g_ncp; i++) {
        float d = 0; for (int k = 0; k < 3; k++) d += (q[k] - g_cp_pos[i][k]) * (q[k] - g_cp_pos[i][k]);
        if (d < 0.01f) return i;
    }
    return -1;
}

/* ---------------- triggers from the text ---------------- */
static bool reaches(int e, const char* pre, int depth, int* hit_ent) {   /* an output leads to an input "pre..." */
    for (int k = 0; k < g_ncons; k++) {
        const Con* c = &g_cons[k];
        if (c->a != e) continue;
        if (starts(c->in, c->ilen, pre)) { if (hit_ent) *hit_ent = c->b; return true; }
        if (depth > 1 && c->b >= 0 && (type_is(&g_ents[c->b], "EntityTimer") || type_is(&g_ents[c->b], "EntityAccumulator")) &&
            reaches(c->b, pre, depth - 1, hit_ent)) return true;
    }
    return false;
}
static void triggers_parse(void) {
    for (int e = 0; e < g_nents; e++) {
        const Ent* en = &g_ents[e];
        if (type_is(en, "EntityCheckPoint")) continue;
        bool cpt = false;
        for (int k = 0; k < g_ncons && !cpt; k++)
            if (g_cons[k].a == e && eq(g_cons[k].in, g_cons[k].ilen, "EntityCheckPoint_Input_Trigger")) cpt = true;
        if (cpt) continue;
        float c[3], ax[3][3], ext[3];
        if (!ent_box(en, c, ax, ext)) continue;
        bool boost = type_is(en, "EntityBoostTrigger");
        for (int pass = boost ? 0 : 1; pass < 2; pass++) {             /* a boost: its own box, and maybe a trigger's */
        int kind, camh = -1;
        if (pass == 0) { const char* v = field(en->body, en->blen, "m_pBoostJumpFrame"); kind = v && *v == '|' ? K_PURPLE : K_BLUE; }
        else if (reaches(e, "EntityRespawnPlayer_Input_Respawn", 2, NULL)) kind = K_DEATH;
        else if (reaches(e, "EntityCamera_Input", 2, &camh) || reaches(e, "EntityCameraFX_Input", 2, NULL)) kind = K_CAMERA;
        else if (boost) break;                                        /* plain boosts: the boost box only */
        else if (type_is(en, "EntitySpinoutTrigger")) kind = K_DAMAGE;
        else kind = K_OTHER;
        Trig* t = trig_new();
        t->kind = kind; t->ent = e;
        memcpy(t->c, c, 12); memcpy(t->ax, ax, sizeof ax); memcpy(t->ext, ext, 12);
        t->attached = memfind(en->body, en->blen, "m_pAttachedEntity") != NULL;
        t->area_type = type_is(en, "EntityAreaTrigger");
        if (kind == K_CAMERA && camh >= 0) {
            float rows[4][3];
            if (transform(g_ents[camh].body, g_ents[camh].blen, rows)) { memcpy(t->cam, rows[3], 12); mir(t->cam); t->cam_on = true; }
        }
        if (kind == K_PURPLE) {
            int jf = ref_ent(en->body, en->blen, "m_pBoostJumpFrame");
            float rows[4][3];
            if (jf >= 0 && transform(g_ents[jf].body, g_ents[jf].blen, rows)) { memcpy(t->tgt, rows[3], 12); mir(t->tgt); t->tgt_on = true; }
        }
        }
    }
}

/* ---------------- RAM objects (one pass over the RAM per track) ---------------- */
#define RACER_CLASS 0x802B05D0u
#define SWIPE_CLASS 0x802AB620u
#define SWIPE_AREA_CLASS 0x802B90E0u
#define CREATURE_SPINOUT_CLASS 0x802B1BB0u
#define EXPLOSION_CLASS 0x802AC5C0u
#define BODY_TYPE 0x80344530u
#define AGG_TYPE 0x803445F8u
#define SPHERE_TYPE 0x80344720u
#define HULL_TYPE 0x80344630u
#define DYN_CLASS 0x802B8780u
#define PATROLLER_CLASS 0x802AFC70u
#define STATIC_PATROLLER 0x802B5260u
#define GHOST_CLASS 0x802ACF20u
#define GHOST_STATIC_PTR 0x803EF5DCu
#define TREE_CLASS 0x802AC430u
#define SPIDER_CLASS 0x802ABDF0u
typedef struct { u32* a; int n, cap; } U32s;
static void u32s_add(U32s* s, u32 v) { if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 64; s->a = (u32*)realloc(s->a, 4 * (size_t)s->cap); } s->a[s->n++] = v; }
static U32s g_lives, g_racers, g_cspin, g_expl, g_bodies, g_pat, g_ghost, g_tree, g_spider;
static u32 g_level;
u32 world_level(void) { return g_level; }                        /* the level (class 0x802AE500: +0x244 first checkpoint) */
static void ram_scan(void) {
    U32s* all[] = {&g_lives, &g_racers, &g_cspin, &g_expl, &g_bodies, &g_pat, &g_ghost, &g_tree, &g_spider};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) all[i]->n = 0;
    g_level = 0;
    const u8* ram = g_m.cpu->ram;
    for (u32 o = 0; o + 0x300 < SNC_GAME_RAM; o += 4) {
        if (ram[o] != 0x80) continue;
        u32 v = (u32)ram[o] << 24 | (u32)ram[o + 1] << 16 | (u32)ram[o + 2] << 8 | ram[o + 3];
        u32 a = 0x80000000u + o;
        switch (v) {
        case LIVE_CLASS: u32s_add(&g_lives, a); break;
        case RACER_CLASS: u32s_add(&g_racers, a); break;
        case CREATURE_SPINOUT_CLASS: if (o >= 0x400000) u32s_add(&g_cspin, a); break;
        case EXPLOSION_CLASS: if (o >= 0x400000) u32s_add(&g_expl, a); break;
        case BODY_TYPE: if (o >= 0x1000004) u32s_add(&g_bodies, a - 4); break;
        case PATROLLER_CLASS: if (o >= 0x400000) u32s_add(&g_pat, a); break;
        case GHOST_CLASS: if (o >= 0x400000) u32s_add(&g_ghost, a); break;
        case TREE_CLASS: if (o >= 0x400000) u32s_add(&g_tree, a); break;
        case SPIDER_CLASS: if (o >= 0x400000) u32s_add(&g_spider, a); break;
        case 0x802AE500u: if (o >= 0x400000 && !g_level && ok(r32(a + 0x244), 4) && r32(r32(a + 0x244)) == CP_CLASS) g_level = a; break;
        default: break;
        }
    }
}
static void find_live(void) {
    bool* used = (bool*)calloc((size_t)g_lives.n + 1, 1);
    for (int pass = 0; pass < 2; pass++)                          /* static ones first (exact matches) */
        for (int i = 0; i < g_ntr; i++) {
            Trig* t = &g_tr[i];
            if (t->ent < 0 || t->attached != (pass == 1)) continue;
            int best = -1; float bd = 0;
            for (int j = 0; j < g_lives.n; j++) {
                u32 a = g_lives.a[j];
                if (used[j] || !ok(a, 0xC0)) continue;
                bool same = true;
                for (int k = 0; k < 3; k++) if (fabsf(rf(a + 0x70 + 4 * (u32)k) - t->ext[k]) > 1e-3f) same = false;
                if (!same) continue;
                float d = 0; for (int k = 0; k < 3; k++) { float x = rf(a + 0xB0 + 4 * (u32)k) - t->c[k]; d += x * x; }
                if ((t->attached || d < 1.0f) && (best < 0 || d < bd)) { best = j; bd = d; }
            }
            if (best < 0) continue;
            used[best] = true;
            u32 a = g_lives.a[best];
            t->live = a;
            u32 o = r32(a + 0x18) - 0xC;
            t->owner = t->area_type ? a : ok(o, 0x10) ? o : a;
        }
    free(used);
}
static bool live_known(u32 a) { for (int i = 0; i < g_ntr; i++) if (g_tr[i].live == a) return true; return false; }
static void ram_triggers(void) {
    for (int i = 0; i < g_racers.n; i++) {                          /* melee swipes */
        u32 r = g_racers.a[i], sw = rok(r + 0xB2C);
        if (!ok(sw, 0xD0) || r32(sw) != SWIPE_CLASS) continue;
        u32 area = r32(sw + 0xCC);
        if (!ok(area, 0x1E4) || r32(area) != SWIPE_AREA_CLASS) continue;
        float e[3] = {rf(area + 0x1D8), rf(area + 0x1DC), rf(area + 0x1E0)};
        if (!(e[0] > 0 && e[0] < 50 && e[1] > 0 && e[1] < 50 && e[2] > 0 && e[2] < 50)) continue;
        Trig* t = trig_new();
        t->kind = K_DAMAGE; memcpy(t->ext, e, 12); t->attached = true;
        t->live = area; t->cls = SWIPE_AREA_CLASS; t->rows_at = 0x198; t->owner = sw; t->on_mask = 4;
    }
    for (int i = 0; i < g_cspin.n; i++) {                           /* creatures' attack boxes */
        u32 o = g_cspin.a[i], area = rok(o + 0xC4);
        if (live_known(area) || !ok(area, 0xC0) || r32(area) != LIVE_CLASS || !(r32(o + 8) >> 28)) continue;
        float e[3] = {rf(area + 0x70), rf(area + 0x74), rf(area + 0x78)}, p[3] = {rf(area + 0xB0), rf(area + 0xB4), rf(area + 0xB8)};
        if (!(e[0] > 0 && e[0] < 50 && e[1] > 0 && e[1] < 50 && e[2] > 0 && e[2] < 50)) continue;
        if (!(fabsf(p[0]) > 1e-3f || fabsf(p[1]) > 1e-3f || fabsf(p[2]) > 1e-3f)) continue;
        Trig* t = trig_new();
        t->kind = K_DAMAGE; memcpy(t->ext, e, 12); t->attached = true; t->live = area; t->owner = o;
    }
    for (int i = 0; i < g_expl.n; i++) {                            /* live explosions (spheres on bones) */
        u32 e = g_expl.a[i];
        float r = rf(e + 0xC4);
        u32 bm = rok(e + 0xEC), own = rok(e + 0x18) - 0xC;
        if (!(r > 0 && r < 100) || !ok(bm, 0x40) || (!r32(bm) && !r32(bm + 0x30)) || !ok(own, 4) || r32(own) >> 20 != 0x802) continue;
        Trig* t = trig_new();
        t->kind = K_DAMAGE; t->sphere = true; t->rad = r; t->bonemat = bm; t->attached = true; t->owner = own;
    }
}
static void read_states(void) {
    for (int i = 0; i < g_ntr; i++) {
        Trig* t = &g_tr[i];
        if (t->gone) continue;
        if (t->owner) {
            if (!ok(t->owner, 0xC)) { t->gone = true; continue; }
            u32 cl = r32(t->owner);
            if (!t->ocls) t->ocls = cl;
            else if (cl != t->ocls) { t->gone = true; continue; }        /* freed: the race is being torn down */
            t->active = (r16(t->owner + 8) & t->on_mask) != 0;
        }
        if (!t->attached) continue;
        if (t->bonemat) {
            float p[3] = {rf(t->bonemat + 0x30), rf(t->bonemat + 0x34), rf(t->bonemat + 0x38)};
            if (fabsf(p[0]) < 1e5f && fabsf(p[1]) < 1e5f && fabsf(p[2]) < 1e5f) memcpy(t->c, p, 12);
            continue;
        }
        u32 a = t->live, at = t->rows_at;
        if (!ok(a, at + 0x40) || r32(a) != t->cls) continue;
        float p[3] = {rf(a + at + 0x30), rf(a + at + 0x34), rf(a + at + 0x38)};
        if (!(fabsf(p[0]) < 1e5f && fabsf(p[1]) < 1e5f && fabsf(p[2]) < 1e5f)) continue;
        for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) t->ax[r][k] = rf(a + at + 16 * (u32)r + 4 * (u32)k);
        memcpy(t->c, p, 12);
    }
}
static bool kind_shown(int k) {
    switch (k) {
    case K_DEATH: return g_tool.trig_death;
    case K_CAMERA: return g_tool.trig_cam;
    case K_DAMAGE: return g_tool.trig_damage;
    case K_OTHER: return g_tool.trig_other;
    default: return g_tool.boosts;
    }
}
static int box_state(const Trig* t) { return t->gone ? 0 : t->active ? 2 : g_tool.trig_off ? 1 : 0; }   /* 2 on, 1 dim, 0 hidden */

/* ---------------- links ---------------- */
typedef struct { int a, b, ta, tb; float pa[3], pb[3]; u32 col; } Link;   /* ta / tb: trigger index (-1: fixed pos) */
static Link* g_links;
static int g_nlinks;
static int trig_of_ent(int e) { if (e < 0) return -1; for (int i = 0; i < g_ntr; i++) if (g_tr[i].ent == e) return i; return -1; }
static void links_parse(void) {
    static const struct { const char* pre; u32 col; } LC[] = {
        {"EntityRespawnPlayer", 0xFF3030FF}, {"EntityCamera", 0xFFE040FF}, {"EntitySpinoutTrigger", 0xFF9020FF},
        {"EntityParticleEmitter", 0x40E0FFFF}, {"EntitySound", 0x40E0FFFF}, {"EntityWorldAnimation", 0x60FF60FF},
        {"EntityAreaTrigger", 0xFFFFFFFF}, {"EntityCheckPoint", 0x60FF80FF}};
    int cap = 0;
    for (int k = 0; k < g_ncons; k++) {
        const Con* c = &g_cons[k];
        if ((c->ilen == 30 && !memcmp(c->in, "EntityCheckPoint_Input_Trigger", 30)) ||
            (c->ilen == 33 && !memcmp(c->in, "EntityRespawnPlayer_Input_Respawn", 33))) continue;
        if (c->a < 0 || c->b < 0 || c->a == c->b) continue;
        Link L; L.a = c->a; L.b = c->b;
        L.ta = trig_of_ent(c->a); L.tb = trig_of_ent(c->b);
        if (L.ta < 0 && !ent_pos(c->a, L.pa)) continue;
        if (L.tb < 0 && !ent_pos(c->b, L.pb)) continue;
        u32 col = 0xA0A0FFFFu;
        for (size_t i = 0; i < sizeof LC / sizeof LC[0]; i++) if (starts(c->in, c->ilen, LC[i].pre)) { col = LC[i].col; break; }
        if (contains(c->in, c->ilen, "Deactivate") || contains(c->in, c->ilen, "Stop") || contains(c->in, c->ilen, "TurnOff") ||
            contains(c->in, c->ilen, "Pause")) col = (col & 0xFFFFFF00u) | 0x90;
        L.col = col;
        bool dup = false;
        for (int i = 0; i < g_nlinks && !dup; i++) dup = g_links[i].a == L.a && g_links[i].b == L.b && g_links[i].col == col;
        if (dup) continue;
        if (g_nlinks == cap) { cap = cap ? cap * 2 : 256; g_links = (Link*)realloc(g_links, sizeof(Link) * (size_t)cap); }
        g_links[g_nlinks++] = L;
    }
}

/* ---------------- entities (rigid bodies) ---------------- */
typedef struct { int type; float r, c[3], lo[3], hi[3]; } Shape;   /* type 0 sphere, 1 box */
typedef struct { u32 body; int cat, s0, ns; } Body;                /* cat 0 breakable, 1 pickup, 2 creature */
static Body* g_bd; static int g_nbd;
static Shape* g_sh; static int g_nsh;
static void bodies_find(void) {
    int bcap = 0, scap = 0;
    for (int i = 0; i < g_bodies.n; i++) {
        u32 b = g_bodies.a[i];
        if (!ok(b, 0x2F0)) continue;
        u32 dyn = r32(b + 0x2EC);
        if (!ok(dyn, 4) || r32(dyn) != DYN_CLASS) continue;
        u32 agg = r32(b + 0x2E4);
        if (!ok(agg, 0x14) || r32(agg + 4) != AGG_TYPE) continue;
        u32 node = r32(agg + 0x10);
        if (!ok(node, 0x10)) continue;
        u32 n = r32(node), arr = r32(node + 0xC);
        if (n < 1 || n > 8 || !ok(arr, 4 * n)) continue;
        int s0 = g_nsh;
        for (u32 k = 0; k < n; k++) {
            u32 c = r32(arr + 4 * k);
            if (!ok(c, 0x20)) continue;
            u32 t = r32(c + 4);
            Shape sh; memset(&sh, 0, sizeof sh);
            if (t == SPHERE_TYPE) { sh.type = 0; sh.r = rf(c + 0xC); for (int q = 0; q < 3; q++) sh.c[q] = rf(c + 0x10 + 4 * (u32)q); }
            else if (t == HULL_TYPE) {
                u32 h = r32(c + 0xC);
                if (!ok(h, 0x24)) continue;
                u32 nv = r32(h + 0x14), vp = r32(h + 0x20);
                if (nv < 1 || nv > 64 || !ok(vp, 16 * nv)) continue;
                sh.type = 1;
                for (int q = 0; q < 3; q++) { sh.lo[q] = 1e30f; sh.hi[q] = -1e30f; }
                for (u32 j = 0; j < nv; j++) for (int q = 0; q < 3; q++) {
                    float v = rf(vp + 16 * j + 4 * (u32)q);
                    if (v < sh.lo[q]) sh.lo[q] = v;
                    if (v > sh.hi[q]) sh.hi[q] = v;
                }
            } else continue;
            if (g_nsh == scap) { scap = scap ? scap * 2 : 256; g_sh = (Shape*)realloc(g_sh, sizeof(Shape) * (size_t)scap); }
            g_sh[g_nsh++] = sh;
        }
        if (g_nsh == s0) continue;
        u32 fl = r32(b + 0x2C4);
        if (g_nbd == bcap) { bcap = bcap ? bcap * 2 : 128; g_bd = (Body*)realloc(g_bd, sizeof(Body) * (size_t)bcap); }
        g_bd[g_nbd++] = (Body){b, (fl & 0x2000) ? 0 : (fl & 0x40) ? 1 : 2, s0, g_nsh - s0};
    }
}
static void bodies_draw(VBuf* l) {
    static const u32 COL[3] = {0xFFB040E0, 0x40FF80E0, 0xFF40C0F0};
    for (int i = 0; i < g_nbd; i++) {
        const Body* B = &g_bd[i];
        u32 b = B->body;
        if (!ok(b, 0x2C8) || r32(b + 4) != BODY_TYPE) continue;
        if (B->cat == 1 && (r32(b + 0x2C4) & 0x100)) continue;      /* collected */
        float R[3][3], O[3];
        for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) R[r][k] = rf(b + 0x60 + 16 * (u32)r + 4 * (u32)k);
        for (int k = 0; k < 3; k++) O[k] = rf(b + 0x90 + 4 * (u32)k);
        if (!(fabsf(O[0]) < 1e5f && fabsf(O[1]) < 1e5f && fabsf(O[2]) < 1e5f)) continue;
#define XF(v, w) for (int k_ = 0; k_ < 3; k_++) w[k_] = O[k_] + v[0] * R[0][k_] + v[1] * R[1][k_] + v[2] * R[2][k_]
        for (int s = 0; s < B->ns; s++) {
            const Shape* sh = &g_sh[B->s0 + s];
            if (sh->type == 0) {
                static const int AX[3][2] = {{0, 1}, {1, 2}, {0, 2}};
                for (int a = 0; a < 3; a++) {
                    float prev[3];
                    for (int j = 0; j <= 12; j++) {
                        float v[3] = {sh->c[0], sh->c[1], sh->c[2]}, w[3], an = 6.2831853f * (float)j / 12;
                        v[AX[a][0]] += sh->r * cosf(an); v[AX[a][1]] += sh->r * sinf(an);
                        XF(v, w);
                        if (j) vb_line(l, prev, w, COL[B->cat]);
                        memcpy(prev, w, 12);
                    }
                }
            } else {
                float cs[8][3];
                for (int j = 0; j < 8; j++) {
                    float v[3] = {(j & 1) ? sh->hi[0] : sh->lo[0], (j & 2) ? sh->hi[1] : sh->lo[1], (j & 4) ? sh->hi[2] : sh->lo[2]};
                    XF(v, cs[j]);
                }
                static const int E[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
                for (int j = 0; j < 12; j++) vb_line(l, cs[E[j][0]], cs[E[j][1]], COL[B->cat]);
            }
        }
#undef XF
    }
}

/* ---------------- entity paths, throws, creatures ---------------- */
typedef struct { float (*p)[3]; int n; bool closed; } Path;
static Path* g_paths; static int g_npaths;
typedef struct { float a[3], b[3]; } Seg;
static Seg* g_throws; static int g_nthrows;
static void paths_parse(void) {
    int cap = 0, tcap = 0;
    for (int e = 0; e < g_nents; e++) {
        const Ent* en = &g_ents[e];
        for (const char* p = en->body; (p = memfind(p, (int)(en->body + en->blen - p), "Entity m_p")) != NULL; p += 10) {
            const char* f = p + 7, *fe = f;
            while (fe < en->body + en->blen && is_w(*fe)) fe++;
            if (!contains(f, (int)(fe - f), "Path")) continue;
            int cur;
            {   const char* v = fe; while (v < en->body + en->blen && (*v == ' ' || *v == '=')) v++;
                const char* ve = v; while (ve < en->body + en->blen && is_nm(*ve)) ve++;
                cur = v < en->body + en->blen && *v == '|' ? ent_find(v, (int)(ve - v)) : -1; }
            Path P = {NULL, 0, false};
            int cap2 = 0, guard = 0;
            int seen[256]; int ns = 0;
            while (cur >= 0 && guard++ < 256) {
                bool rep = false; for (int i = 0; i < ns; i++) if (seen[i] == cur) rep = true;
                if (rep) { P.closed = true; break; }
                seen[ns++] = cur;
                float rows[4][3];
                if (!transform(g_ents[cur].body, g_ents[cur].blen, rows)) break;
                if (P.n == cap2) { cap2 = cap2 ? cap2 * 2 : 16; P.p = realloc(P.p, sizeof(float[3]) * (size_t)cap2); }
                P.p[P.n][0] = -rows[3][0]; P.p[P.n][1] = rows[3][1] + 0.5f; P.p[P.n][2] = rows[3][2];
                P.n++;
                cur = ref_ent(g_ents[cur].body, g_ents[cur].blen, "Entity m_pNext");
            }
            if (P.n >= 2) {
                if (g_npaths == cap) { cap = cap ? cap * 2 : 16; g_paths = (Path*)realloc(g_paths, sizeof(Path) * (size_t)cap); }
                g_paths[g_npaths++] = P;
            } else free(P.p);
        }
        int tg = ref_ent(en->body, en->blen, "Entity m_pThrowTarget");
        float ra[4][3], rb[4][3];
        if (tg >= 0 && transform(en->body, en->blen, ra) && transform(g_ents[tg].body, g_ents[tg].blen, rb)) {
            if (g_nthrows == tcap) { tcap = tcap ? tcap * 2 : 16; g_throws = (Seg*)realloc(g_throws, sizeof(Seg) * (size_t)tcap); }
            g_throws[g_nthrows++] = (Seg){{-ra[3][0], ra[3][1] + 1.0f, ra[3][2]}, {-rb[3][0], rb[3][1], rb[3][2]}};
        }
    }
}
static u32 body_of(u32 dyn) {
    if (!ok(dyn, 0x118) || r32(dyn) != DYN_CLASS) return 0;
    u32 b = r32(dyn + 0x114);
    return ok(b, 0xA0) && r32(b + 4) == BODY_TYPE ? b : 0;
}
static void paths_draw(VBuf* l) {
    const u32 PC = 0xFF60D0E0u, PD = 0xFF60D060u;
    for (int i = 0; i < g_npaths; i++) {
        const Path* P = &g_paths[i];
        int legs = P->n - 1 + (P->closed ? 1 : 0);
        for (int j = 0; j < legs; j++) {
            const float *a = P->p[j], *b = P->p[(j + 1) % P->n];
            vb_line(l, a, b, PC);
            float mid[3] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2};
            float pre[3] = {mid[0] - (b[0] - a[0]), mid[1], mid[2] - (b[2] - a[2])};
            arrow_h(l, pre, mid, PC, false);
        }
        for (int j = 0; j < P->n; j++) cross3(l, P->p[j], 1.0f, PC);
    }
    for (int i = 0; i < g_nthrows; i++) {
        arrow_h(l, g_throws[i].a, g_throws[i].b, PC, true);
        float* b = g_throws[i].b;
        float x0[3] = {b[0] - 1, b[1], b[2]}, x1[3] = {b[0] + 1, b[1], b[2]}, z0[3] = {b[0], b[1], b[2] - 1}, z1[3] = {b[0], b[1], b[2] + 1};
        vb_line(l, x0, x1, PC); vb_line(l, z0, z1, PC);
    }
    u32 gs = rok(GHOST_STATIC_PTR);
    float roam2 = ok(gs, 0xB4) ? rf(gs + 0xAC) : 0;
    for (int i = 0; i < g_ghost.n; i++) {                           /* ghosts: roam area (dim), heading arrow */
        u32 o = g_ghost.a[i];
        if (!ok(o, 0xBC) || r32(o) != GHOST_CLASS) continue;
        u32 b = body_of(rok(o + 0x50));
        if (!b) continue;
        if (roam2 > 0 && roam2 < 1e7f) {
            float h[3] = {rf(o + 0x70), rf(o + 0x74) + 0.5f, rf(o + 0x78)};
            circle_h(l, h, sqrtf(roam2), 24, PD);
            float x0[3] = {h[0] - 1, h[1], h[2]}, x1[3] = {h[0] + 1, h[1], h[2]}, z0[3] = {h[0], h[1], h[2] - 1}, z1[3] = {h[0], h[1], h[2] + 1};
            vb_line(l, x0, x1, PD); vb_line(l, z0, z1, PD);
        }
        float p[3] = {rf(b + 0x90), rf(b + 0x94), rf(b + 0x98)}, dx = rf(o + 0xB0), dz = rf(o + 0xB8), L = sqrtf(dx * dx + dz * dz);
        if (L < 1e-6f) L = 1;
        float tip[3] = {p[0] + 4.0f * dx / L, p[1], p[2] + 4.0f * dz / L};
        arrow_h(l, p, tip, PC, true);
    }
    for (int i = 0; i < g_spider.n; i++) {                          /* dangling spiders: their drop */
        u32 o = g_spider.a[i];
        if (!ok(o, 0xEC) || r32(o) != SPIDER_CLASS || !body_of(rok(o + 0x60))) continue;
        float x = rf(o + 0xE0), y = rf(o + 0xE4), z = rf(o + 0xE8), h = rf(o + 0x68);
        if (!(h > 0 && h < 1000)) continue;
        float a[3] = {x, y, z}, b[3] = {x, y + h, z};
        vb_line(l, a, b, PC);
        for (int k = 0; k < 2; k++) { float yy = k ? y + h : y; float x0[3] = {x - 1, yy, z}, x1[3] = {x + 1, yy, z}, z0[3] = {x, yy, z - 1}, z1[3] = {x, yy, z + 1};
            vb_line(l, x0, x1, PC); vb_line(l, z0, z1, PC); }
    }
    /* chase lines: a patroller -> the racer it chases (+0xBC = racer entity id, entity +4) */
    for (int i = 0; i < g_pat.n; i++) {
        u32 p = g_pat.a[i];
        if (!ok(p, 0x108) || r32(p) != PATROLLER_CLASS) continue;
        u32 tid = r32(p + 0xBC), b = body_of(rok(p + 0x50));
        if (!tid || !b) continue;
        u32 base = rok(RACERS_PTR), k0 = ok(base, 0xEC) ? r32(base + 0xE8) : 0;
        for (u32 k = 0; k < MAX_RACERS; k++) {
            u32 kt = k0 + RACER_STRIDE * k;
            if (!ok(kt, 0x980) || r32(kt + 4) != RACER_TYPE) break;
            u32 car = r32(kt + 0x2EC), ent = ok(car, 0x2E4) ? r32(car + 0x2E0) : 0;
            if (!ok(ent, 8) || r32(ent + 4) != tid) continue;
            float a[3] = {rf(b + 0x90), rf(b + 0x94), rf(b + 0x98)}, c[3] = {rf(kt + 0x1F0), rf(kt + 0x1F4), rf(kt + 0x1F8)};
            arrow_h(l, a, c, 0xFF3030FFu, true);
            break;
        }
    }
}
static void aggro_draw(VBuf* l) {
    const u32 AC = 0xFFA020C0u, AX = 0xFF2020FFu;
    for (int i = 0; i < g_pat.n; i++) {
        u32 p = g_pat.a[i];
        if (!ok(p, 0x108) || r32(p) != PATROLLER_CLASS) continue;
        u32 cfg = r32(p + 0x104), b = body_of(rok(p + 0x50));
        if (!b || !ok(cfg, 0xB0) || r32(cfg) != STATIC_PATROLLER) continue;
        float r2 = rf(cfg + 0xAC);
        if (!(r2 > 0 && r2 < 1e8f)) continue;
        float c[3] = {rf(b + 0x90), rf(b + 0x94) + 0.3f, rf(b + 0x98)};
        circle_h(l, c, sqrtf(r2), 40, r32(p + 0xBC) ? AX : AC);
    }
    u32 gs = rok(GHOST_STATIC_PTR);
    for (int i = 0; i < g_ghost.n && ok(gs, 0xB4); i++) {
        u32 o = g_ghost.a[i];
        if (!ok(o, 0x54) || r32(o) != GHOST_CLASS) continue;
        u32 b = body_of(rok(o + 0x50));
        float r2 = rf(gs + 0xB0);
        if (!b || !(r2 > 0 && r2 < 1e8f)) continue;
        float c[3] = {rf(b + 0x90), rf(b + 0x94) + 0.3f, rf(b + 0x98)};
        circle_h(l, c, sqrtf(r2), 40, AC);
    }
    for (int i = 0; i < g_tree.n; i++) {
        u32 o = g_tree.a[i];
        if (!ok(o, 0xB8) || r32(o) != TREE_CLASS || !body_of(rok(o + 0x50))) continue;
        float r2 = rf(o + 0xB4);
        if (!(r2 > 0 && r2 < 1e7f)) continue;
        float c[3] = {rf(o + 0x98), rf(o + 0x9C) + 0.3f, rf(o + 0xA0)};
        circle_h(l, c, sqrtf(r2), 40, AC);
    }
}

/* ---------------- respawn (racing line) ---------------- */
typedef struct { float p[3]; int next; bool no; } Node;
static Node* g_nodes; static int g_nnodes;
typedef CcRSeg RSeg;                                             /* (colcheck.h: shared with the editor's Respawn tint) */
static RSeg* g_rseg; static int g_nrseg;
static int* g_cell_start; static int* g_cell_idx;               /* 40-unit XZ grid of segment indices */
static int g_cx0, g_cz0, g_cw, g_ch;
static u32 g_path_obj;
static u32 find_path(void) {
    u32 k = tool_player_kart();
    if (!k) return 0;
    float kp[3] = {rf(k + 0x1F0), rf(k + 0x1F4), rf(k + 0x1F8)};
    const u8* ram = g_m.cpu->ram;
    for (u32 o = 12; o + 0x48 < SNC_GAME_RAM; o += 4) {            /* tracker records: vec4 position (w = 1), entity ... */
        if (ram[o] != 0x3F || ram[o + 1] != 0x80 || ram[o + 2] || ram[o + 3]) continue;
        u32 rec = 0x80000000u + o - 12;
        bool nearp = true;
        for (int i = 0; i < 3 && nearp; i++) nearp = fabsf(rf(rec + 4 * (u32)i) - kp[i]) < 6;
        if (!nearp) continue;
        u32 mgr = r32(rec + 0x20);
        if (!ok(mgr, 0x18) || r32(mgr + 4) != rec + 0x18) continue;
        u32 obj = r32(mgr + 0x14);
        if (ok(obj, 0x14)) return r32(obj + 0x10);
    }
    return rok(0x8032819Cu);                                       /* (can be stale after a track change) */
}
static bool path_read(u32 p) {
    if (!ok(p, 16)) return false;
    u32 ns = r32(p), nn = r32(p + 4), offs = r32(p + 8), arr = r32(p + 12);
    if (ns < 2 || ns > 2000 || nn < 2 || nn > 4000 || !ok(arr, 16 * nn) || !ok(offs, 2 * ns)) return false;
    g_nodes = (Node*)malloc(sizeof(Node) * nn); g_nnodes = (int)nn;
    for (u32 i = 0; i < nn; i++) {
        u32 a = arr + 16 * i;
        g_nodes[i].p[0] = (float)(s16)r16(a); g_nodes[i].p[1] = (float)(s16)r16(a + 2); g_nodes[i].p[2] = (float)(s16)r16(a + 4);
        g_nodes[i].next = (s16)r16(a + 6);
        g_nodes[i].no = (r16(a + 14) & 0x8000) != 0;
    }
    float (*sp)[3] = malloc(sizeof(float[3]) * ns);
    int cap = 0;
    for (u32 n = 0; n < ns; n++) {
        u32 o = r16(offs + 2 * n), sz = n + 1 < ns ? (u32)r16(offs + 2 * n + 2) - o : 0x40;
        u32 s = p + o;
        if (!ok(s, sz < 6 ? 6 : sz)) { sp[n][0] = sp[n][1] = sp[n][2] = 0; continue; }
        sp[n][0] = (float)(s16)r16(s); sp[n][1] = (float)(s16)r16(s + 2); sp[n][2] = (float)(s16)r16(s + 4);
    }
    for (u32 n = 0; n < ns; n++) {
        u32 o = r16(offs + 2 * n), sz = n + 1 < ns ? (u32)r16(offs + 2 * n + 2) - o : 0x40;
        u32 s = p + o;
        if (!ok(s, sz)) continue;
        for (u32 k = 6; k + 12 <= sz; k += 12) {
            s16 w0 = (s16)r16(s + k), code = (s16)r16(s + k + 2);
            if (w0 == -1) break;
            int start = (code >> 8) & 0xFF, target = code & 0xFF;
            if (start >= (int)nn || target >= (int)ns) continue;
            /* chain: start node, its 'next' chain, then the target section */
            int chain[4096], nc = 0;
            for (int i = start; i >= 0 && i < (int)nn && nc < 4096; i = g_nodes[i].next) {
                bool rep = false; for (int q = 0; q < nc && !rep; q++) rep = chain[q] == i;
                if (rep) break;
                chain[nc++] = i;
            }
            for (int j = 0; j < nc; j++) {
                const float* a = g_nodes[chain[j]].p;
                const float* b = j + 1 < nc ? g_nodes[chain[j + 1]].p : sp[target];
                if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) continue;
                if (g_nrseg == cap) { cap = cap ? cap * 2 : 1024; g_rseg = (RSeg*)realloc(g_rseg, sizeof(RSeg) * (size_t)cap); }
                RSeg* r = &g_rseg[g_nrseg++];
                memcpy(r->a, a, 12); memcpy(r->b, b, 12); r->node = chain[j];
            }
        }
    }
    free(sp);
    if (!g_nrseg) return false;
    /* the grid (cells of 40, each segment in every cell within 60 of its box) */
    float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    for (int i = 0; i < g_nrseg; i++) {
        RSeg* r = &g_rseg[i];
        x0 = fminf(x0, fminf(r->a[0], r->b[0])); x1 = fmaxf(x1, fmaxf(r->a[0], r->b[0]));
        z0 = fminf(z0, fminf(r->a[2], r->b[2])); z1 = fmaxf(z1, fmaxf(r->a[2], r->b[2]));
    }
    g_cx0 = (int)floorf((x0 - 60) / 40); g_cz0 = (int)floorf((z0 - 60) / 40);
    g_cw = (int)floorf((x1 + 60) / 40) - g_cx0 + 1; g_ch = (int)floorf((z1 + 60) / 40) - g_cz0 + 1;
    int nc = g_cw * g_ch;
    int* cnt = (int*)calloc((size_t)nc + 1, sizeof(int));
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            g_cell_start = (int*)malloc(sizeof(int) * ((size_t)nc + 1));
            int s = 0; for (int i = 0; i < nc; i++) { g_cell_start[i] = s; s += cnt[i]; cnt[i] = 0; } g_cell_start[nc] = s;
            g_cell_idx = (int*)malloc(sizeof(int) * (size_t)(s ? s : 1));
        }
        for (int i = 0; i < g_nrseg; i++) {
            RSeg* r = &g_rseg[i];
            int ax = (int)floorf((fminf(r->a[0], r->b[0]) - 60) / 40) - g_cx0, bx = (int)floorf((fmaxf(r->a[0], r->b[0]) + 60) / 40) - g_cx0;
            int az = (int)floorf((fminf(r->a[2], r->b[2]) - 60) / 40) - g_cz0, bz = (int)floorf((fmaxf(r->a[2], r->b[2]) + 60) / 40) - g_cz0;
            for (int gx = ax; gx <= bx; gx++) for (int gz = az; gz <= bz; gz++) {
                int c = gx * g_ch + gz;
                if (pass == 0) cnt[c]++; else g_cell_idx[g_cell_start[c] + cnt[c]++] = i;
            }
        }
    }
    free(cnt);
    return true;
}
static void path_free(void) {
    free(g_nodes); g_nodes = NULL; g_nnodes = 0;
    free(g_rseg); g_rseg = NULL; g_nrseg = 0;
    free(g_cell_start); free(g_cell_idx); g_cell_start = g_cell_idx = NULL;
    g_path_obj = 0;
}
static int node_at(const float* p) {
    int gx = (int)floorf(p[0] / 40) - g_cx0, gz = (int)floorf(p[2] / 40) - g_cz0;
    int s0 = 0, s1 = g_nrseg;
    const int* idx = NULL;
    if (gx >= 0 && gx < g_cw && gz >= 0 && gz < g_ch && g_cell_start[gx * g_ch + gz] < g_cell_start[gx * g_ch + gz + 1]) {
        idx = g_cell_idx; s0 = g_cell_start[gx * g_ch + gz]; s1 = g_cell_start[gx * g_ch + gz + 1];
    }
    return cc_resp_node(g_rseg, idx ? idx + s0 : NULL, s1 - s0, p);
}
u32 world_resp_color(const float* c, float ny) {
    if (!g_nrseg) return 0;
    int n = node_at(c);
    return cc_resp_color(n >= 0 && g_nodes[n].no, ny);
}
static int respawn_node(void) {
    u32 p = tool_player_entity(tool_player_kart());
    if (!p || !g_nnodes) return -1;
    int start = ramp(p + 0xC0)[1], cur = ramp(p + 0xC0)[2], best = -1, guard = 0;
    for (int i = start; i >= 0 && i < g_nnodes && guard++ < 4096; i = g_nodes[i].next) {
        if (!g_nodes[i].no) best = i;
        if (i == cur) break;
    }
    return best;
}

/* ---------------- setup / update / build ---------------- */
static ToolOver g_over;
static VBuf g_bf, g_bl, g_btf, g_btl;
static u64 g_last_build, g_path_try;
static bool g_ready;
static char g_wstatus[200] = "no track";
const ToolOver* tool_over(void) { return g_ready ? &g_over : NULL; }
void world_reset(void) {
    g_ready = false;
    free(g_text); g_text = NULL; g_textlen = 0;
    free(g_ents); g_ents = NULL; g_nents = 0;
    free(g_hash); g_hash = NULL; g_hcap = 0;
    free(g_cons); g_cons = NULL; g_ncons = 0;
    g_ntr = 0; g_ncp = 0; g_ncpb = 0; g_nlinks = 0; g_nbd = 0; g_nsh = 0; g_nthrows = 0;
    for (int i = 0; i < g_npaths; i++) free(g_paths[i].p);
    g_npaths = 0;
    path_free();
    g_over.nfill = g_over.nline = g_over.ntopfill = g_over.ntopline = 0; g_over.gen++;
    snprintf(g_wstatus, sizeof g_wstatus, "no track");
}
void world_setup(void) {
    u64 t0 = SDL_GetTicksNS();
    if (text_load()) {
        text_parse();
        checkpoints_parse();
        triggers_parse();
    }
    ram_scan();
    find_live();
    ram_triggers();
    read_states();
    links_parse();
    bodies_find();
    paths_parse();
    g_path_obj = find_path();
    if (!path_read(g_path_obj)) path_free();
    g_path_try = SDL_GetTicks();
    g_ready = true;
    g_last_build = 0;
    int nk[NK] = {0};
    for (int i = 0; i < g_ntr; i++) nk[g_tr[i].kind]++;
    snprintf(g_wstatus, sizeof g_wstatus, "%d checkpoints, %d boosts, triggers: %d camera, %d death, %d damage, %d other; "
             "%d links, %d objects, %d paths; racing line %s", g_ncp, nk[K_BLUE] + nk[K_PURPLE], nk[K_CAMERA], nk[K_DEATH],
             nk[K_DAMAGE], nk[K_OTHER], g_nlinks, g_nbd, g_npaths + g_nthrows, g_nrseg ? "found" : "not found");
    if (getenv("SNC_TOOLLOG")) {
        fprintf(stderr, "tool: world %d entities, %d connections, %s (%.1f ms)\n", g_nents, g_ncons, g_wstatus,
                (double)(SDL_GetTicksNS() - t0) / 1e6);
        u32 k = tool_player_kart();
        if (k) fprintf(stderr, "tool: kart at %.1f %.1f %.1f\n", rf(k + 0x1F0), rf(k + 0x1F4), rf(k + 0x1F8));
        for (int i = 0; i < g_ncpb; i++) fprintf(stderr, "tool: checkpoint %d box at %.1f %.1f %.1f ext %.1f %.1f %.1f\n", g_cpb[i].cp,
                                                 g_cpb[i].c[0], g_cpb[i].c[1], g_cpb[i].c[2], g_cpb[i].ext[0], g_cpb[i].ext[1], g_cpb[i].ext[2]);
        for (int i = 0; i < g_ntr && i < 40; i++) fprintf(stderr, "tool: trig %d kind %d at %.1f %.1f %.1f live %08X owner %08X %s\n", i, g_tr[i].kind,
                                                 g_tr[i].c[0], g_tr[i].c[1], g_tr[i].c[2], g_tr[i].live, g_tr[i].owner, g_tr[i].active ? "on" : "off");
    }
}
void world_status(char* s, int n) { snprintf(s, (size_t)n, "%s", g_wstatus); }

static void build_over(void) {
    g_bf.n = g_bl.n = g_btf.n = g_btl.n = 0;
    int nxt = cp_next();
    if (g_tool.checkpoints)
        for (int i = 0; i < g_ncpb; i++) {
            const CpBox* b = &g_cpb[i];
            u32 cf = b->cp == nxt ? 0x30FF5040u : g_cp_fin[b->cp] ? 0xFFFFFF30u : 0x4090FF28u;
            u32 cl = b->cp == nxt ? 0x60FF80FFu : g_cp_fin[b->cp] ? 0xFFFFFFD0u : 0x60A0FFB0u;
            float cs[8][3]; corners(b->c, b->ax, b->ext, cs);
            box(g_tool.cp_top ? &g_btf : &g_bf, g_tool.cp_top ? &g_btl : &g_bl, cs, cf, cl);
        }
    for (int i = 0; i < g_ntr; i++) {
        const Trig* t = &g_tr[i];
        if (!kind_shown(t->kind)) continue;
        int st = box_state(t);
        if (!st) continue;
        u32 cf = st == 2 ? KFILL[t->kind] : dim(KFILL[t->kind], 3), cl = st == 2 ? KLINE[t->kind] : dim(KLINE[t->kind], 2);
        if (t->sphere) { rings(&g_bl, t->c, t->rad, 16, cl); continue; }
        float cs[8][3]; corners(t->c, t->ax, t->ext, cs);
        box(&g_bf, &g_bl, cs, cf, cl);
        if (t->cam_on) { u32 cc = st == 2 ? 0xFFE040B0u : dim(0xFFE040B0u, 2); vb_line(&g_bl, t->c, t->cam, cc); cross3(&g_bl, t->cam, 2.0f, cc); }
        if (t->tgt_on) { u32 cc = st == 2 ? 0xD070FFC0u : dim(0xD070FFC0u, 2); vb_line(&g_bl, t->c, t->tgt, cc); diamond(&g_bl, t->tgt, 2.0f, cc); }
    }
    if (g_tool.trig_links)
        for (int i = 0; i < g_nlinks; i++) {
            const Link* L = &g_links[i];
            const Trig* ta = L->ta >= 0 ? &g_tr[L->ta] : NULL;
            const Trig* tb = L->tb >= 0 ? &g_tr[L->tb] : NULL;
            if (ta && (!box_state(ta) || !kind_shown(ta->kind))) continue;   /* the source's box is hidden: its action too */
            const float* a = ta ? ta->c : L->pa;
            const float* b = tb ? tb->c : L->pb;
            vb_line2(&g_btl, a, (L->col & 0xFFFFFF00u) | 0x30, b, L->col);
            cross3(&g_btl, b, 1.2f, L->col);
        }
    if (g_tool.ents) bodies_draw(&g_bl);
    if (g_tool.ent_paths) paths_draw(&g_bl);
    if (g_tool.ent_aggro) aggro_draw(&g_bl);
    if (g_nnodes && g_tool.tint == TINT_RESPAWN) {                 /* every respawn point: white posts */
        for (int i = 0; i < g_nnodes; i++) {
            if (g_nodes[i].no) continue;
            bool dup = false;
            for (int j = 0; j < i && !dup; j++) dup = !g_nodes[j].no && !memcmp(g_nodes[j].p, g_nodes[i].p, 12);
            if (dup) continue;
            float p[3] = {g_nodes[i].p[0], g_nodes[i].p[1] + 0.3f, g_nodes[i].p[2]};
            float a[3] = {p[0] - 2, p[1], p[2]}, b[3] = {p[0] + 2, p[1], p[2]}, c[3] = {p[0], p[1], p[2] - 2}, d[3] = {p[0], p[1], p[2] + 2};
            float up[3] = {p[0], p[1] + 5.0f, p[2]};
            vb_line(&g_bl, a, b, 0xFFFFFFC0u); vb_line(&g_bl, c, d, 0xFFFFFFC0u); vb_line(&g_bl, p, up, 0xFFFFFFC0u);
        }
    }
    if (g_tool.resp_x) {
        int n = respawn_node();
        if (n >= 0) {
            const float* q = g_nodes[n].p;
            for (int s = -1; s <= 1; s++) {
                float o = 0.12f * (float)s, y = q[1] + 0.3f;
                float a[3] = {q[0] - 5 + o, y, q[2] - 5 - o}, b[3] = {q[0] + 5 + o, y, q[2] + 5 - o};
                float c[3] = {q[0] - 5 + o, y, q[2] + 5 + o}, d[3] = {q[0] + 5 + o, y, q[2] - 5 + o};
                vb_line(&g_btl, a, b, 0xFF1010FFu); vb_line(&g_btl, c, d, 0xFF1010FFu);
            }
            float up[3] = {q[0], q[1] + 5.0f, q[2]};
            vb_line(&g_btl, q, up, 0xFF1010FFu);
        }
    }
    g_over.fill = g_bf.v; g_over.nfill = g_bf.n;
    g_over.line = g_bl.v; g_over.nline = g_bl.n;
    g_over.topfill = g_btf.v; g_over.ntopfill = g_btf.n;
    g_over.topline = g_btl.v; g_over.ntopline = g_btl.n;
    g_over.gen++;
}
void world_tick(void) {
    if (!g_ready) return;
    u64 now = SDL_GetTicks();
    if (!g_nrseg && now - g_path_try > 1000) {                    /* the racing line: until found */
        g_path_try = now;
        u32 p = find_path();
        path_free();
        if (p && path_read(p)) {
            g_path_obj = p;
            void tool_rebuild(void);
            if (g_tool.tint == TINT_RESPAWN) tool_rebuild();
        } else path_free();
    }
    u32 rate = g_tool.rate == 60 ? 16 : g_tool.rate == 30 ? 33 : 100;
    if (now - g_last_build < rate) return;
    g_last_build = now;
    read_states();
    build_over();
}

/* ---------------- the panel ---------------- */
/* the panel's Markers tab: track markers and triggers */
void world_panel(bool* ch) {
    ui_text("Track");
    *ch |= ui_check("Checkpoints", &g_tool.checkpoints);
    ui_tooltip("The lap checkpoint triggers: green = the one to hit next, white = finish line, blue = the others.");
    ui_same_line();
    *ch |= ui_check("on top", &g_tool.cp_top);
    ui_tooltip("Drawn over everything (else the scenery / tint in front hides them).");
    *ch |= ui_check("Respawn X", &g_tool.resp_x);
    ui_tooltip("A red X where you would respawn now, with a post up to where the racer appears.\n"
               "With the Respawn tint: white posts at every respawn point.");
    *ch |= ui_check("Boost triggers", &g_tool.boosts);
    ui_tooltip("Blue = pushes you the way you are going; purple = launches you along a path (line to its target).");
    ui_text("Triggers");
    *ch |= ui_check("Camera", &g_tool.trig_cam); ui_same_line();
    *ch |= ui_check("Death", &g_tool.trig_death); ui_same_line();
    *ch |= ui_check("Damage", &g_tool.trig_damage); ui_same_line();
    *ch |= ui_check("Other", &g_tool.trig_other);
    ui_tooltip("Camera (yellow, a line to the camera), death = respawns you (red), damage = spins you out (orange),\n"
               "other (white): water, conveyors, AI, animation / particle / sound triggers.");
    *ch |= ui_check("Links", &g_tool.trig_links);
    ui_tooltip("What each trigger switches: dim at the source, bright with a cross at the target.\n"
               "Red respawn, yellow camera, orange damage, cyan particles / sound, green animation, white another trigger.");
    ui_same_line();
    *ch |= ui_check("Show switched off", &g_tool.trig_off);
    ui_tooltip("Triggers the game has switched off, dimmed (else hidden until switched on).");
    ui_text_dim(g_wstatus);
}
/* the panel's Objects tab: hitboxes, paths, aggro and how often the live overlays update */
void world_objects_panel(bool* ch) {
    ui_text("Objects");
    *ch |= ui_check("Hitboxes", &g_tool.ents); ui_same_line();
    *ch |= ui_check("Paths", &g_tool.ent_paths); ui_same_line();
    *ch |= ui_check("Aggro", &g_tool.ent_aggro);
    ui_tooltip("Hitboxes: breakables (orange), pickups (green), creatures (pink).\n"
               "Paths: where creatures walk (arrows), ghosts' roam areas, spiders' drops, potion throws, who is chasing you.\n"
               "Aggro: the distance at which a creature notices you (red while it chases someone).");
    int r = g_tool.rate;
    ui_text("Updates per second"); ui_same_line();
    *ch |= ui_radio("10", &r, 10); ui_same_line();
    *ch |= ui_radio("30", &r, 30); ui_same_line();
    *ch |= ui_radio("60", &r, 60);
    ui_tooltip("How often the markers, triggers, objects and your kart's lines are redrawn (higher costs more).");
    g_tool.rate = r;
}
