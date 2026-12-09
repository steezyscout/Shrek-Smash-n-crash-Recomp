/* THE SNC TOOL: PHOTO MODE (user 2026-11-23, in place of "Detach camera": "the camera can be moved around and flown
   ... After positioning the camera, there should be a setting to allow you to control the racer while the camera is
   positioned else where so you can get good footage of the game for editing").

   While it is on the chase camera's update 0x80045CC0 is skipped (tool.c, as Detach did) and the race camera's frame
   is written here, at every RwCameraBeginUpdate of the race camera (tool.c tool_cam_begin): the RwFrame (camera +4)
   modelling matrix +0x10 and LTM +0x50 (RwMatrix rows right / up / at / position, 16 bytes each) - so it holds for
   every drawn frame, also between game ticks at refresh rates above 60. Zoom scales the camera's view window
   (+0x68 / +0x6C) and its reciprocal (+0x70 / +0x74) as RwCameraSetViewWindow would.

   Input: the game's own pad state for port 1 (input.c, after the player's bindings: keyboard and controller alike) is
   read here as the camera's controls and, unless "Drive the racer" is on, the game gets a neutral pad (START still
   pauses). Left stick fly (forward / back along the view, sideways), Gas up / Reverse down, right stick (C stick) or
   the mouse with the left button held look around, L / R tilt (Z levels it), Y held fast / X held slow, D-pad up /
   down zoom, left / right the move speed. F2 switches photo mode on and off (overlay.cpp).
   Options: drive the racer (the camera stays; the mouse still turns it), look at the racer, follow the racer (the
   camera keeps its offset from the kart), speed / turn speed / smoothing, zoom, two saved camera spots.
   Off in online play (the cheats' rule). */
#include "tool_int.h"

#include <SDL3/SDL.h>

enum { B_LEFT = 0x0001, B_RIGHT = 0x0002, B_DOWN = 0x0004, B_UP = 0x0008, B_Z = 0x0010, B_R = 0x0020,
       B_L = 0x0040, B_A = 0x0100, B_B = 0x0200, B_X = 0x0400, B_Y = 0x0800, B_START = 0x1000 };

static struct { u16 b; u8 sx, sy, cx, cy, tl, tr; } g_pad;        /* the last pad read (game thread) */
static struct {
    bool on;                                                        /* the camera is ours (set up from the game's) */
    float pos[3], yaw, pitch, roll, hand;                           /* hand: +1 / -1, the frame's handedness */
    float vel[3], off[3], rel_yaw;                                  /* follow: offset, yaw from the heading */
    bool reoff, was_follow, was_turn;
    u64 t;
    float base_win[2], wrote_win[2];                                /* zoom: the game's view window, what we wrote */
    bool have_base;
    u32 ent;                                                        /* the game's camera entity behind this camera */
} P;
static struct { bool set; float pos[3], yaw, pitch, roll; } g_spot[2];
static volatile int g_ask;                                         /* panel buttons (GL thread): 1/2 save, 3/4 go to */
float g_photo_zoom = 1.0f;                                          /* (not saved) */

bool tool_photo_active(void) { return g_tool.photo && !tool_net_on(); }
void tool_photo_toggle(void) { g_tool.photo = !g_tool.photo; }

/* KEYBOARD AND MOUSE (user 2026-12-09: "WASD to move forward and sideways ... Shift to go down and space to go up";
   the race bindings did not fit - W is Gas = up, Space jump = tilt, Shift look back = level). While the camera has
   the controls (photo mode on, not driving, a race that is not paused: its tick 0x803EE16C moved in the last 0.3 s,
   as input.c race_mode) W / S fly forward / back along the view, A / D sideways, Space up, Shift down, and those
   keys are taken out of what the game sees (snc_keys, overlay.cpp), so their race bindings do nothing too. The
   other bound keys still reach the camera through the pad (I J K L look, T / G zoom ...). Paused, the menus get
   W A S D back.
   The mouse: while the left button is held the cursor is locked in the window's middle (relative mouse mode) and
   only turns the camera - it can no longer drift onto another program or monitor; let go, it shows in the middle.
   Tests: SNC_PHOTOKEYS=<keys held> (W A S D, " " Space, "^" Shift) in place of the keyboard. */
static const SDL_Scancode FLY_KEYS[] = {SDL_SCANCODE_W, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D,
                                        SDL_SCANCODE_SPACE, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT};
static SDL_Window* g_lock_win;                                     /* the cursor is locked in it (left button held) */
static void mouse_lock(bool on) {
    SDL_Window* w = on ? SDL_GetMouseFocus() : g_lock_win;
    if (on && !w) w = SDL_GetKeyboardFocus();
    if (!w) { g_lock_win = NULL; return; }
    int ww = 0, wh = 0;
    SDL_GetWindowSize(w, &ww, &wh);
    if (on) SDL_WarpMouseInWindow(w, ww * 0.5f, wh * 0.5f);
    SDL_SetWindowRelativeMouseMode(w, on);
    if (!on) SDL_WarpMouseInWindow(w, ww * 0.5f, wh * 0.5f);
    g_lock_win = on ? w : NULL;
}
static bool photo_takes_keys(void) {
    if (!tool_photo_active() || g_tool.photo_drive || !tool_player_kart()) return false;
    static u32 last; static u64 seen;
    u32 t = r32(0x803EE16Cu);
    u64 now = SDL_GetTicksNS();
    if (t != last) { last = t; seen = now; }
    return now - seen < 300000000ull;
}
/* overlay.cpp snc_keys (game thread, every read of the keyboard): the game's view of the keys */
const bool* tool_photo_game_keys(const bool* k) {
    if (g_lock_win && (!(SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK) || !tool_photo_active())) mouse_lock(false);
    if (!k || !photo_takes_keys()) return k;
    static bool cp[SDL_SCANCODE_COUNT];
    memcpy(cp, k, sizeof cp);
    for (size_t i = 0; i < sizeof FLY_KEYS / sizeof FLY_KEYS[0]; i++) cp[FLY_KEYS[i]] = false;
    return cp;
}
/* the camera's view of the keys (none while the panel types) */
static const bool* fly_keys(void) {
    static bool test[SDL_SCANCODE_COUNT]; static int tn = -1;
    if (tn < 0) {
        const char* e = getenv("SNC_PHOTOKEYS");
        tn = e != NULL;
        for (; e && *e; e++) {
            char ch = *e;
            if (ch == 'W' || ch == 'w') test[SDL_SCANCODE_W] = true;
            else if (ch == 'A' || ch == 'a') test[SDL_SCANCODE_A] = true;
            else if (ch == 'S' || ch == 's') test[SDL_SCANCODE_S] = true;
            else if (ch == 'D' || ch == 'd') test[SDL_SCANCODE_D] = true;
            else if (ch == ' ') test[SDL_SCANCODE_SPACE] = true;
            else if (ch == '^') test[SDL_SCANCODE_LSHIFT] = true;
        }
    }
    if (tn) return test;
    if (ovl_wants_keys()) return NULL;
    return SDL_GetKeyboardState(NULL);
}

/* input.c input_pad, port 1 (game thread): the controls; the racer gets a neutral pad unless driving */
void tool_photo_pad(u16* b, u8* sx, u8* sy, u8* cx, u8* cy, u8* tl, u8* tr) {
    if (!tool_photo_active() || !tool_player_kart()) return;      /* (in a race only: menus keep their input) */
    g_pad.b = *b; g_pad.sx = *sx; g_pad.sy = *sy; g_pad.cx = *cx; g_pad.cy = *cy; g_pad.tl = *tl; g_pad.tr = *tr;
    if (g_tool.photo_drive) { *cx = *cy = 0x80; return; }      /* driving: the right stick still turns the camera */
    *b &= B_START;
    *sx = *sy = *cx = *cy = 0x80;
    *tl = *tr = 0;
}

/* the directions (user 2026-11-23: moving and turning were both reversed left / right and up / down; the panel's
   invert switches flip them again) */
#define YAW_SIGN (-1.0f)
#define STRAFE_SIGN (-1.0f)
#define FWD_SIGN (-1.0f)
#define PITCH_SIGN (-1.0f)

static float axis(u8 v) {                                            /* -1 .. 1, with a dead zone */
    float a = ((float)v - 128.0f) / 100.0f;
    if (a > 1) a = 1;
    if (a < -1) a = -1;
    return fabsf(a) < 0.12f ? 0.0f : (a - (a > 0 ? 0.12f : -0.12f)) / 0.88f;
}
static void norm3(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
static void cross3(const float* a, const float* b, float* o) {
    o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0];
}
static void basis(float* right, float* up, float* at) {
    at[0] = cosf(P.pitch) * sinf(P.yaw); at[1] = sinf(P.pitch); at[2] = cosf(P.pitch) * cosf(P.yaw);
    const float wu[3] = {0, 1, 0};
    float r[3], u[3];
    cross3(wu, at, r); norm3(r);
    for (int k = 0; k < 3; k++) r[k] *= P.hand;
    cross3(at, r, u);
    for (int k = 0; k < 3; k++) u[k] *= P.hand;
    float c = cosf(P.roll), s = sinf(P.roll);
    for (int k = 0; k < 3; k++) { right[k] = r[k] * c + u[k] * s; up[k] = u[k] * c - r[k] * s; }
}
/* the point on the racer that look-at / follow use: its body origin + aim height along its up + aim forward along
   its heading (panel sliders) */
static void kart_target(u32 k, float* t) {
    for (int i = 0; i < 3; i++)
        t[i] = rf(k + 0x90 + 4 * i) + g_tool.photo_aim_up * rf(k + 0x70 + 4 * i) + g_tool.photo_aim_fwd * rf(k + 0x80 + 4 * i);
}
static float kart_heading(u32 k) { return atan2f(rf(k + 0x80), rf(k + 0x88)); }
/* the followed point and heading, smoothed (the kart's body bounces on its springs every tick and the drawn
   frames between ticks: following it raw shook the camera, user 2026-11-23) */
static struct { bool ok; float p[3], o[3], v[2], head; } T;        /* p smoothed, o = p + the lag made up */
static void target_step(u32 k, float dt) {
    float t[3], h = kart_heading(k);
    kart_target(k, t);
    float tau = g_tool.photo_follow_smooth / 100.0f;                /* seconds */
    float a = !T.ok || tau <= 0 ? 1.0f : 1.0f - expf(-dt / tau);
    float v[2] = {rf(k + 0x210), rf(k + 0x218)};
    for (int i = 0; i < 3; i++) T.p[i] += (t[i] - T.p[i]) * (T.ok ? a : 1.0f);
    for (int i = 0; i < 2; i++) T.v[i] += (v[i] - T.v[i]) * (T.ok ? a : 1.0f);
    float dh = h - T.head;
    while (dh > 3.14159265f) dh -= 6.2831853f;
    while (dh < -3.14159265f) dh += 6.2831853f;
    T.head = T.ok ? T.head + dh * a : h;
    T.ok = true;
    /* the smoothing's lag at a steady speed is velocity x tau: led by the kart's horizontal velocity (+0x210 / +0x218,
       smoothed the same way - raw it brought the shake back) so the camera keeps its distance; the vertical (the
       springs' bounce) only smoothed */
    T.o[0] = T.p[0] + (tau > 0 ? T.v[0] * tau : 0);
    T.o[1] = T.p[1];
    T.o[2] = T.p[2] + (tau > 0 ? T.v[1] * tau : 0);
}

/* The game's camera entity (EntityCamera, class 0x802AAE50: rows +0xC0 right, +0xD0 up, +0xE0 at, +0xF0 position,
   the position also at +0x70) that drives this RwCamera: one of the player entity's three cameras (+0xB14 / +0xB18 /
   +0xB1C; the race view is +0xB18), the one placed where the frame is. Every tick the game copies its matrix into the
   camera's frame, and the sky and the level's drawing follow it - left behind, the sky stayed where photo mode
   started and far away the screen went white (user 2026-11-23: "the skybox not moving with the camera ... The world
   is not rendering correctly"). So it gets the photo camera too. */
#define CLASS_CAMERA 0x802AAE50u
static u32 camera_entity(u32 fr) {
    /* (the player entity found here without tool_player_entity's character check: it takes types 0..11 only, and
       with a new character (type 12) photo mode never found the camera - user 2026-11-23, Suburbs) */
    u32 kart = tool_player_kart(), car = ok(kart, 0x2F0) ? r32(kart + 0x2EC) : 0, pl = ok(car, 0x2E4) ? r32(car + 0x2E0) : 0;
    u32 best = 0;
    float bd = 1e30f;
    if (!ok(pl, 0xB20) || r32(pl) != CLASS_PLAYER) return 0;
    for (u32 o = 0xB14; o <= 0xB1C; o += 4) {
        u32 e = r32(pl + o);
        if (!ok(e, 0x130) || r32(e) != CLASS_CAMERA) continue;
        float d = 0;
        for (int k = 0; k < 3; k++) { float x = rf(e + 0xF0 + 4 * k) - rf(fr + 0x80 + 4 * k); d += x * x; }
        if (d < bd) { bd = d; best = e; }
    }
    return best;                                                    /* (the nearest; the unused ones sit at 0, 0, 0) */
}
static bool camera_entity_ok(u32 e) {                               /* still one of the player's cameras? */
    u32 kart = tool_player_kart(), car = ok(kart, 0x2F0) ? r32(kart + 0x2EC) : 0, pl = ok(car, 0x2E4) ? r32(car + 0x2E0) : 0;
    if (!e || !ok(pl, 0xB20) || !ok(e, 0x130) || r32(e) != CLASS_CAMERA) return false;
    return r32(pl + 0xB14) == e || r32(pl + 0xB18) == e || r32(pl + 0xB1C) == e;
}

int g_spin_cam = 1;
static void spin_cam(u32 fr) { (void)fr; }   /* (the drop-in tool DLL can't reach nmodel.c's g_rs_t / nmodel_part_world:
                                                no spin-out camera there, as the orbit camera below) */

/* tool.c tool_cam_begin, the race camera's RwCameraBeginUpdate (game thread) */
void tool_photo_frame(u32 cam) {
    u32 fr = ok(cam, 8) ? r32(cam + 4) : 0;
    if (!ok(fr, 0x90)) return;
    if (!tool_photo_active()) {
        if (P.on && P.have_base && ok(cam, 0x78) && rf(cam + 0x68) == P.wrote_win[0]) {   /* zoom back */
            wf(cam + 0x68, P.base_win[0]); wf(cam + 0x6C, P.base_win[1]);
            wf(cam + 0x70, 1.0f / P.base_win[0]); wf(cam + 0x74, 1.0f / P.base_win[1]);
        }
        P.on = false;
        if (g_lock_win) mouse_lock(false);
        spin_cam(fr);                                               /* (dev build only) */
        return;
    }
    u64 now = SDL_GetTicksNS();
    if (!P.on) {                                                    /* start from where the game's camera is */
        float r[3], u[3], a[3];
        for (int k = 0; k < 3; k++) {
            r[k] = rf(fr + 0x50 + 4 * k); u[k] = rf(fr + 0x60 + 4 * k); a[k] = rf(fr + 0x70 + 4 * k);
            P.pos[k] = rf(fr + 0x80 + 4 * k); P.vel[k] = 0;
        }
        norm3(a);
        float c[3];
        cross3(u, a, c);
        P.hand = c[0] * r[0] + c[1] * r[1] + c[2] * r[2] < 0 ? -1.0f : 1.0f;
        P.yaw = atan2f(a[0], a[2]);
        P.pitch = asinf(a[1] < -1 ? -1 : a[1] > 1 ? 1 : a[1]);
        P.roll = 0;
        P.ent = 0;
        P.t = now;
        P.have_base = false;
        T.ok = false;
        P.on = true;
        P.reoff = true;
    }
    if (!camera_entity_ok(P.ent)) P.ent = camera_entity(fr);       /* (also a new race: photo mode can stay on) */
    float dt = (float)(now - P.t) / 1e9f;
    P.t = now;
    if (dt > 0.1f) dt = 0.1f;
    {   static int fixed = -1; if (fixed < 0) fixed = getenv("SNC_PHOTODT") != NULL;   /* tests: 1/60 s a frame */
        if (fixed) dt = 1.0f / 60.0f; }
    if (dt < 0) dt = 0;

    /* saved spots (panel) */
    int ask = g_ask;
    if (ask) {
        g_ask = 0;
        int i = (ask - 1) & 1;
        if (ask <= 2) { g_spot[i].set = true; memcpy(g_spot[i].pos, P.pos, 12); g_spot[i].yaw = P.yaw; g_spot[i].pitch = P.pitch; g_spot[i].roll = P.roll; }
        else if (g_spot[i].set) {
            memcpy(P.pos, g_spot[i].pos, 12); P.yaw = g_spot[i].yaw; P.pitch = g_spot[i].pitch; P.roll = g_spot[i].roll;
            memset(P.vel, 0, sizeof P.vel);
            P.reoff = true;
        }
    }

    /* the controls (the pad only while it is the camera's) */
    float yaw0 = P.yaw;                                            /* (follow + turn: the turning done here) */
    bool pad = !g_tool.photo_drive;
    u16 b = pad ? g_pad.b : 0;
    float ix = g_tool.photo_inv_x ? -1.0f : 1.0f, iy = g_tool.photo_inv_y ? -1.0f : 1.0f;
    float mx = pad ? axis(g_pad.sx) * STRAFE_SIGN * ix : 0, my = pad ? axis(g_pad.sy) * FWD_SIGN * iy : 0;
    float kv = 0;                                                  /* the keyboard: W A S D, Space / Shift (above) */
    {   const bool* k = pad && photo_takes_keys() ? fly_keys() : NULL;
        if (k) {
            float kx = (k[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_A] ? 1.0f : 0.0f);
            float ky = (k[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_S] ? 1.0f : 0.0f);
            if (kx != 0 && ky != 0) { kx *= 0.7071f; ky *= 0.7071f; }   /* (diagonals no faster) */
            mx += kx * STRAFE_SIGN;                                /* D = the stick to the right, W = forward (as the
                                                                      stick with the default settings; the invert
                                                                      switches are for the sticks and the mouse) */
            my += ky;
            kv = (k[SDL_SCANCODE_SPACE] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT] ? 1.0f : 0.0f);
            mx = mx > 1 ? 1 : mx < -1 ? -1 : mx; my = my > 1 ? 1 : my < -1 ? -1 : my;
        }
    }
    float lx = axis(g_pad.cx) * ix, ly = axis(g_pad.cy) * PITCH_SIGN * iy;   /* (the right stick also while driving) */
    float speed = (float)g_tool.photo_speed;
    if (b & B_Y) speed *= 4.0f;
    if (b & B_X) speed *= 0.25f;
    float turn = (float)g_tool.photo_turn * 0.0174533f;            /* degrees a second */
    P.yaw += lx * turn * dt * P.hand * YAW_SIGN;
    P.pitch += ly * turn * dt;
    {   /* the mouse: turn while the left button is held (pressed outside the open panel); the cursor locked meanwhile */
        float dx = 0, dy = 0;
        SDL_MouseButtonFlags mb = SDL_GetRelativeMouseState(&dx, &dy);
        static bool turning;
        bool held = (mb & SDL_BUTTON_LMASK) != 0;
        if (held && !turning && !ovl_wants_mouse()) { turning = true; mouse_lock(true); dx = dy = 0; }
        if (!held && turning) { turning = false; if (g_lock_win) mouse_lock(false); }
        if (turning) {
            float sens = (float)g_tool.photo_turn * 0.0174533f * 0.0025f;          /* radians a pixel */
            P.yaw += dx * sens * P.hand * YAW_SIGN * ix;
            P.pitch -= dy * sens * PITCH_SIGN * iy;
        }
    }
    if (P.pitch > 1.55f) P.pitch = 1.55f;
    if (P.pitch < -1.55f) P.pitch = -1.55f;
    float tilt = (pad && ((b & B_R) || g_pad.tr > 40) ? 1.0f : 0.0f) - (pad && ((b & B_L) || g_pad.tl > 40) ? 1.0f : 0.0f);
    P.roll += tilt * 0.8f * dt;
    if (b & B_Z) P.roll -= P.roll * (dt * 6.0f > 1 ? 1 : dt * 6.0f);
    if (b & B_UP) g_photo_zoom *= 1.0f - 0.8f * dt;                 /* zoom in */
    if (b & B_DOWN) g_photo_zoom *= 1.0f + 0.8f * dt;
    if (g_photo_zoom < 0.15f) g_photo_zoom = 0.15f;
    if (g_photo_zoom > 2.5f) g_photo_zoom = 2.5f;
    {   static float acc;                                           /* D-pad left / right: the move speed */
        acc += ((b & B_RIGHT) ? dt : 0) - ((b & B_LEFT) ? dt : 0);
        if (acc > 0.15f || acc < -0.15f) {
            int s = g_tool.photo_speed + (acc > 0 ? 1 : -1) * (g_tool.photo_speed >= 20 ? 5 : 1);
            g_tool.photo_speed = s < 1 ? 1 : s > 200 ? 200 : s;
            acc = 0;
        }
    }

    float right[3], up[3], at[3];
    basis(right, up, at);
    float want[3];
    float vert = ((b & B_A) ? 1.0f : 0.0f) - ((b & B_B) ? 1.0f : 0.0f) + kv;
    vert = vert > 1 ? 1 : vert < -1 ? -1 : vert;
    for (int k = 0; k < 3; k++) want[k] = speed * (at[k] * my + right[k] * mx + (k == 1 ? vert : 0.0f));
    float sm = (float)g_tool.photo_smooth / 100.0f;                 /* 0 = instant .. 0.95 = very soft */
    float f = sm <= 0 ? 1.0f : 1.0f - powf(sm, dt * 8.0f);
    for (int k = 0; k < 3; k++) P.vel[k] += (want[k] - P.vel[k]) * f;

    u32 kart = tool_player_kart();
    if (kart) target_step(kart, dt); else T.ok = false;
    bool follow = g_tool.photo_follow && kart, fturn = follow && g_tool.photo_follow_turn;
    if (follow && (P.reoff || !P.was_follow || fturn != P.was_turn)) {   /* take the offset from where the camera is */
        float d[3];
        for (int k = 0; k < 3; k++) d[k] = P.pos[k] - T.o[k];
        if (fturn) {                                                 /* in the heading's frame (y up) */
            float c = cosf(T.head), sn = sinf(T.head);
            P.off[0] = d[0] * c - d[2] * sn; P.off[1] = d[1]; P.off[2] = d[0] * sn + d[2] * c;
            P.rel_yaw = P.yaw - T.head;
        } else memcpy(P.off, d, 12);
    }
    P.reoff = false; P.was_follow = follow; P.was_turn = fturn;
    if (follow) {
        if (fturn) {
            float c = cosf(T.head), sn = sinf(T.head);
            float lv[3] = {P.vel[0] * c - P.vel[2] * sn, P.vel[1], P.vel[0] * sn + P.vel[2] * c};
            for (int k = 0; k < 3; k++) P.off[k] += lv[k] * dt;
            float wx = P.off[0] * c + P.off[2] * sn, wz = -P.off[0] * sn + P.off[2] * c;
            P.pos[0] = T.o[0] + wx; P.pos[1] = T.o[1] + P.off[1]; P.pos[2] = T.o[2] + wz;
            P.rel_yaw += P.yaw - yaw0;                              /* (the stick / mouse turn it relative to the racer) */
            if (!g_tool.photo_lookat) P.yaw = T.head + P.rel_yaw;
        } else {
            for (int k = 0; k < 3; k++) P.off[k] += P.vel[k] * dt;
            for (int k = 0; k < 3; k++) P.pos[k] = T.o[k] + P.off[k];
        }
    } else for (int k = 0; k < 3; k++) P.pos[k] += P.vel[k] * dt;
    if (g_tool.photo_lookat && kart) {
        float d[3];
        for (int k = 0; k < 3; k++) d[k] = T.o[k] - P.pos[k];
        float h = sqrtf(d[0] * d[0] + d[2] * d[2]);
        if (h > 1e-3f || fabsf(d[1]) > 1e-3f) { P.yaw = atan2f(d[0], d[2]); P.pitch = atan2f(d[1], h); }
        basis(right, up, at);
    } else basis(right, up, at);

    /* the camera frame: modelling matrix and LTM (rows right, up, at, position; the rows' 4th words kept) */
    for (u32 m = 0x10; m <= 0x50; m += 0x40)
        for (int k = 0; k < 3; k++) {
            wf(fr + m + 0x00 + 4 * k, right[k]);
            wf(fr + m + 0x10 + 4 * k, up[k]);
            wf(fr + m + 0x20 + 4 * k, at[k]);
            wf(fr + m + 0x30 + 4 * k, P.pos[k]);
        }
    /* the game's camera entity: the same camera (its right row is the frame's negated - the game's X is mirrored; written
       as is it flipped the handedness and the level vanished). SNC_PHOTOENT=0 (tests): the old way, the frame only. */
    {   static int em = -1; if (em < 0) em = getenv("SNC_PHOTOENT") ? atoi(getenv("SNC_PHOTOENT")) : 1;
        if (em && camera_entity_ok(P.ent))
            for (int k = 0; k < 3; k++) {
                wf(P.ent + 0xC0 + 4 * k, -right[k]);
                wf(P.ent + 0xD0 + 4 * k, up[k]);
                wf(P.ent + 0xE0 + 4 * k, at[k]);
                wf(P.ent + 0xF0 + 4 * k, P.pos[k]);
                wf(P.ent + 0x70 + 4 * k, P.pos[k]);                 /* (a second copy of the position) */
            }
    }

    {   static FILE* pl; static int plo = -1;                     /* tests: SNC_PHOTOLOG=path, a line a frame */
        if (plo < 0) { const char* e = getenv("SNC_PHOTOLOG"); plo = e && (pl = fopen(e, "w")) != NULL; }
        if (pl && kart) fprintf(pl, "%u %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", g_game_frame, P.pos[0], P.pos[1], P.pos[2],
                                rf(kart + 0x90), rf(kart + 0x94), rf(kart + 0x98), P.yaw);
    }
    {   static int lg = -1; static u32 n;
        if (lg < 0) lg = getenv("SNC_TOOLLOG") != NULL;
        if (lg && n++ % 30 == 0)
            fprintf(stderr, "photo: cam %08X frame %08X ent %08X pos %.1f %.1f %.1f yaw %.2f pitch %.2f pad %04X %02X %02X dt %.3f\n",
                    cam, fr, P.ent, P.pos[0], P.pos[1], P.pos[2], P.yaw, P.pitch, g_pad.b, g_pad.sx, g_pad.sy, dt);
    }
    /* zoom: the view window (the game's own value kept as the base while it does not change it) */
    if (ok(cam, 0x78)) {
        float w0 = rf(cam + 0x68), w1 = rf(cam + 0x6C);
        if (!P.have_base || w0 != P.wrote_win[0] || w1 != P.wrote_win[1]) { P.base_win[0] = w0; P.base_win[1] = w1; P.have_base = w0 > 0 && w1 > 0; }
        if (P.have_base) {
            float n0 = P.base_win[0] * g_photo_zoom, n1 = P.base_win[1] * g_photo_zoom;
            wf(cam + 0x68, n0); wf(cam + 0x6C, n1); wf(cam + 0x70, 1.0f / n0); wf(cam + 0x74, 1.0f / n1);
            P.wrote_win[0] = n0; P.wrote_win[1] = n1;
        }
    }
}

/* ---- the panel (GL thread) ---- */
void photo_panel(bool* changed) {
    if (tool_net_on()) { ui_text_dim("Photo mode is off in online play."); return; }
    bool was = g_tool.photo;
    ui_check("Photo mode (F2)", &g_tool.photo);
    ui_tooltip("A free camera. Keyboard: W / S forward / back, A / D sideways, Space up, Shift down.\n"
               "Mouse: hold the left button and move to look around (the cursor stays locked in the middle).\n"
               "Controller: left stick fly, Gas up, Reverse down, right stick look around.\n"
               "L / R: tilt, Z: level it. Hold Y: fast, hold X: slow. D-pad up / down: zoom, left / right: speed.\n"
               "Your racer gets no input while you fly the camera (Start still pauses).");
    if (was && !g_tool.photo) g_photo_zoom = 1.0f;
    ui_check("Drive the racer (camera stays)", &g_tool.photo_drive);
    ui_tooltip("The controls go back to your racer; the camera stays where you put it.\n"
               "The right stick (and the mouse) still turn the camera while you drive.");
    ui_check("Look at the racer", &g_tool.photo_lookat);
    ui_tooltip("The camera keeps pointing at your racer while it stays where it is (or follows).");
    ui_check("Follow the racer", &g_tool.photo_follow);
    ui_tooltip("The camera moves with your racer, keeping its offset (a tracking shot).");
    ui_same_line();
    ui_check("Turn with it", &g_tool.photo_follow_turn);
    ui_tooltip("Follow: the camera also turns with the racer's heading (stays behind / beside it).");
    ui_text("The point on the racer (look at / follow)");
    *changed |= ui_slider_f("Height", &g_tool.photo_aim_up, -5.0f, 15.0f, "%.1f");
    ui_tooltip("Up from the kart's body centre: about 1.5 her middle, higher her head (she is 2x size).");
    *changed |= ui_slider_f("Forward / back", &g_tool.photo_aim_fwd, -15.0f, 15.0f, "%.1f");
    ui_tooltip("Along the racer's heading: positive ahead of it, negative behind.");
    if (ui_button("Reset point")) { g_tool.photo_aim_up = 1.5f; g_tool.photo_aim_fwd = 0; *changed = true; }
    *changed |= ui_slider_i("Follow smoothing", &g_tool.photo_follow_smooth, 0, 100);
    ui_tooltip("How softly look-at / follow track the racer (hundredths of a second): 0 = rigid (shakes with the\n"
               "kart's springs), 25 = steady, 100 = slow and floaty.");
    *changed |= ui_check("Invert left / right", &g_tool.photo_inv_x);
    ui_same_line();
    *changed |= ui_check("Invert up / down", &g_tool.photo_inv_y);
    ui_tooltip("Flip the sticks' (and the mouse's) directions for moving and looking.");
    *changed |= ui_slider_i("Move speed", &g_tool.photo_speed, 1, 200);
    *changed |= ui_slider_i("Turn speed", &g_tool.photo_turn, 10, 360);
    ui_tooltip("Degrees a second at full stick; also the mouse's sensitivity.");
    *changed |= ui_slider_i("Smoothing", &g_tool.photo_smooth, 0, 95);
    ui_tooltip("0: the camera stops at once; higher: it eases in and out (smoother footage).");
    *changed |= ui_check("Draw the whole level", &g_tool.photo_far);
    ui_tooltip("While photo mode is on, the scenery has no draw distance limit, so the level is drawn from\n"
               "up high and far away too (the game's own limits are for the chase camera). Off: the\n"
               "Draw distance setting in Camera applies.");
    ui_slider_f("Zoom", &g_photo_zoom, 0.15f, 2.5f, "%.2f");
    ui_tooltip("Below 1 zooms in, above 1 out (the field of view). D-pad up / down too.");
    if (ui_button("Zoom 1.0")) g_photo_zoom = 1.0f;
    ui_same_line();
    bool hide = !g_tool.game_ui;
    if (ui_check("Hide the game's HUD", &hide)) { g_tool.game_ui = !hide; *changed = true; }
    ui_text("Saved camera spots");
    if (ui_button("Save 1")) g_ask = 1;
    ui_same_line();
    if (ui_button("Go to 1")) g_ask = 3;
    ui_same_line();
    if (ui_button("Save 2")) g_ask = 2;
    ui_same_line();
    if (ui_button("Go to 2")) g_ask = 4;
    if (g_tool.photo && ui_button("Back to the chase camera")) { g_tool.photo = false; g_photo_zoom = 1.0f; }
}
