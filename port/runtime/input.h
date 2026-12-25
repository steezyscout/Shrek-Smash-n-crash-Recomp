/* input.c: the GameCube inputs the keyboard and gamepads are bound to (Options > Controls; settings.c) */
#ifndef SNC_INPUT_H
#define SNC_INPUT_H
#include <stdbool.h>
enum { ACT_A, ACT_B, ACT_X, ACT_Y, ACT_Z, ACT_L, ACT_R, ACT_START, ACT_STICK_UP, ACT_STICK_DOWN, ACT_STICK_LEFT,
       ACT_STICK_RIGHT, ACT_C_UP, ACT_C_DOWN, ACT_C_LEFT, ACT_C_RIGHT, ACT_D_UP, ACT_D_DOWN, ACT_D_LEFT, ACT_D_RIGHT,
       ACT_N };
#define PAD_LT 1000                  /* gamepad binding: the left / right trigger (else an SDL gamepad button) */
#define PAD_RT 1001
/* a stick direction: SDL axis LEFTX 0 / LEFTY 1 / RIGHTX 2 / RIGHTY 3, pos 1 = the positive side (right / down) */
#define PAD_AXIS(ax, pos) (1100 + (ax) * 2 + (pos))
#define PAD_IS_AXIS(in) ((in) >= 1100 && (in) < 1108)
extern int g_key_binds[4][ACT_N], g_pad_binds[4][ACT_N], g_bind_player;   /* a set per player; the one on the Remap page: */
#define g_key_bind g_key_binds[g_bind_player]
#define g_pad_bind g_pad_binds[g_bind_player]
void input_binds_copy(int player);                  /* player 1's to another */
int input_page_player(int* dev);
                                                      /* SDL scancode; SDL gamepad button / PAD_LT / PAD_RT / PAD_AXIS / -1 */
void input_bind_defaults(int which);                /* 1 keyboard, 2 gamepad, 3 both */
void input_capture_begin(int kind, int act);        /* 1 a key, 2 a gamepad button / trigger / stick direction */
bool input_capturing(void);
const char* input_key_name(int sc);
int input_key_from_name(const char* n);
const char* input_pad_name(int in, bool friendly);  /* friendly: for the menu, else for settings.txt */
int input_pad_from_name(const char* n);
bool input_race_mode(void);                         /* racing, not paused: the remapped bindings are in use */
void input_inject(unsigned short buttons, int n60);     /* GameCube buttons (input.c B_*) on port 1 for n/60 s guest time */
bool input_host(void);
int input_last_device(void);                        /* 1 keyboard (and mouse), 2 gamepad */
/* local multiplayer: the players' devices (input.c) - a device: 0 none, -1 the keyboard, else a gamepad's SDL id */
int input_player_dev(int p);
bool input_own_devices(void);                       /* each port is its player's device alone (character select, races) */
#define GC_A 0x0100
#define GC_B 0x0200
#define GC_LEFT 0x0001
#define GC_RIGHT 0x0002
#define GC_DOWN 0x0004
#define GC_UP 0x0008
#define GC_START 0x1000
#endif
