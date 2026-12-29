#ifndef NOTEPAD_H
#define NOTEPAD_H
#include "keyboard.h"
enum { NP_NONE, NP_USED, NP_EXIT, NP_ABOUT };
void notepad_key(int key);
int  notepad_click(int wx, int wy, int ww, int wh, int mx, int my);
void notepad_drag(int mx, int my);
void notepad_release(void);
void notepad_draw(int wx, int wy, int ww, int wh, int caret);
void notepad_draw_menu(int wx, int wy);
void notepad_close_menu(void);
#endif
