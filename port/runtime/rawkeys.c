/* THE REAL KEYBOARD (user 2026-12-25: "the controller is controlling player 1 and 2" once player 2 was the keyboard):
   Steam's desktop layout (any game not started from Steam) turns a controller into keys too - its D-pad and sticks the
   arrows, A Enter, Back Esc - so in local multiplayer a gamepad player also drove the keyboard player. Windows' raw
   input tells them apart: a key a program sent (SendInput) comes with no device. This keeps which keys are down on a
   real keyboard; input.c uses it for the keyboard player while a gamepad is connected. The normal key messages stay
   as they are. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>

static volatile bool g_real[SDL_SCANCODE_COUNT];
static volatile bool g_on, g_seen;                    /* registered; a key message has come (none ever: the keys stay as they were) */
#define SC(x) SDL_SCANCODE_##x
static const short MAKE[0x59] = {                      /* PC scan codes (set 1) */
    0, SC(ESCAPE), SC(1), SC(2), SC(3), SC(4), SC(5), SC(6), SC(7), SC(8), SC(9), SC(0), SC(MINUS), SC(EQUALS), SC(BACKSPACE), SC(TAB),
    SC(Q), SC(W), SC(E), SC(R), SC(T), SC(Y), SC(U), SC(I), SC(O), SC(P), SC(LEFTBRACKET), SC(RIGHTBRACKET), SC(RETURN), SC(LCTRL), SC(A), SC(S),
    SC(D), SC(F), SC(G), SC(H), SC(J), SC(K), SC(L), SC(SEMICOLON), SC(APOSTROPHE), SC(GRAVE), SC(LSHIFT), SC(BACKSLASH), SC(Z), SC(X), SC(C), SC(V),
    SC(B), SC(N), SC(M), SC(COMMA), SC(PERIOD), SC(SLASH), SC(RSHIFT), SC(KP_MULTIPLY), SC(LALT), SC(SPACE), SC(CAPSLOCK), SC(F1), SC(F2), SC(F3), SC(F4), SC(F5),
    SC(F6), SC(F7), SC(F8), SC(F9), SC(F10), SC(NUMLOCKCLEAR), SC(SCROLLLOCK), SC(KP_7), SC(KP_8), SC(KP_9), SC(KP_MINUS), SC(KP_4), SC(KP_5), SC(KP_6), SC(KP_PLUS), SC(KP_1),
    SC(KP_2), SC(KP_3), SC(KP_0), SC(KP_PERIOD), 0, 0, SC(NONUSBACKSLASH), SC(F11), SC(F12)};
static int e0_code(int m) {
    switch (m) {
    case 0x1C: return SC(KP_ENTER); case 0x1D: return SC(RCTRL); case 0x35: return SC(KP_DIVIDE); case 0x37: return SC(PRINTSCREEN);
    case 0x38: return SC(RALT); case 0x47: return SC(HOME); case 0x48: return SC(UP); case 0x49: return SC(PAGEUP);
    case 0x4B: return SC(LEFT); case 0x4D: return SC(RIGHT); case 0x4F: return SC(END); case 0x50: return SC(DOWN);
    case 0x51: return SC(PAGEDOWN); case 0x52: return SC(INSERT); case 0x53: return SC(DELETE); case 0x5B: return SC(LGUI);
    case 0x5C: return SC(RGUI); case 0x5D: return SC(APPLICATION);
    default: return 0;
    }
}
static bool SDLCALL on_msg(void* u, MSG* m) {
    (void)u;
    if (m->message != WM_INPUT) return true;
    RAWINPUT r; UINT n = sizeof r;
    if (GetRawInputData((HRAWINPUT)m->lParam, RID_INPUT, &r, &n, sizeof(RAWINPUTHEADER)) == (UINT)-1 || r.header.dwType != RIM_TYPEKEYBOARD) return true;
    g_seen = true;
    const RAWKEYBOARD* k = &r.data.keyboard;
    const bool down = !(k->Flags & RI_KEY_BREAK);
    const int mk = k->MakeCode, sc = (k->Flags & RI_KEY_E1) ? 0 : (k->Flags & RI_KEY_E0) ? e0_code(mk) : mk < 0x59 ? MAKE[mk] : 0;
    static int lg = -1; if (lg < 0) lg = getenv("SNC_RAWKEYLOG") != NULL;   /* (tests) */
    if (lg) fprintf(stderr, "rawkey: make %02X flags %X -> %d %s %s%c", mk, k->Flags, sc, down ? "down" : "up", r.header.hDevice ? "keyboard" : "sent by a program", 10);
    if (sc > 0 && r.header.hDevice) g_real[sc] = down;
    return true;
}
/* gfx_gl.c, the window's thread, once the window is there: the messages go to the window with the focus */
void rawkeys_start(void) {
    static bool done; if (done) return; done = true;
    RAWINPUTDEVICE d = {1, 6, 0, NULL};
    if (!RegisterRawInputDevices(&d, 1, sizeof d)) { fprintf(stderr, "input: no raw keyboard (%lu)%c", GetLastError(), 10); return; }
    SDL_SetWindowsMessageHook(on_msg, NULL);
    g_on = true;
}
/* the keys k (the game's view of them) without those only programs hold down */
const bool* rawkeys_filter(const bool* k) {
    static bool out[SDL_SCANCODE_COUNT];
    if (!g_on || !g_seen || !k) return k;
    if (!SDL_GetKeyboardFocus()) { for (int i = 0; i < SDL_SCANCODE_COUNT; i++) g_real[i] = false; return k; }   /* (their releases go elsewhere) */
    /* (k is SDL's own state unless the tool or photo mode took keys out: then the real keys as they are - a key held on
       the keyboard counts as let go in SDL's once a program lets go of the same one) */
    const bool own = k == SDL_GetKeyboardState(NULL);
    for (int i = 0; i < SDL_SCANCODE_COUNT; i++) out[i] = g_real[i] && (own || k[i]);
    return out;
}
#else
void rawkeys_start(void) {}
const bool* rawkeys_filter(const bool* k) { return k; }
#endif
