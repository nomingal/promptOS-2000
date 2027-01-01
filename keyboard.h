#ifndef KEYBOARD_H
#define KEYBOARD_H
#include <stdint.h>
enum { KEY_LEFT = 0x100, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, KEY_DEL, KEY_F5, KEY_F6, KEY_META };
#define KEY_SHIFT 0x1000
#define KEY_CTRL  0x2000
void keyboard_init(void);
void keyboard_scancode(uint8_t scancode);   /* PS/2 set 1; used by USB too */
int  keyboard_pop_key(void);
int  keyboard_shift_down(void);
int  keyboard_ctrl_down(void);
int  mouse_x_now(void);
int  mouse_y_now(void);
#endif
