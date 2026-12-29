#ifndef CALC_H
#define CALC_H
void calc_init(void);
void calc_key(int k);
int  calc_click(int wx, int wy, int mx, int my);
void calc_draw(int wx, int wy);
int  calc_tick(int mouse_down);   /* 1 = a pressed button was released */
#endif
