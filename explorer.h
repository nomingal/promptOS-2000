#ifndef PROMPTOS_EXPLORER_H
#define PROMPTOS_EXPLORER_H
void explorer_init(void);
void explorer_draw(int x, int y, int w, int h, int mouse_x, int mouse_y);
int  explorer_release(int x, int y, int w, int h, int mx, int my);
void explorer_click(int x, int y, int w, int h, int mx, int my);
void explorer_key(int key);
#endif
