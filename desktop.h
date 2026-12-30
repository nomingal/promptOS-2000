#ifndef DESKTOP_H
#define DESKTOP_H
extern int desk_menu_visible;
/* functions returning int give the window id to open, or -1 */
int  desk_press(int mx, int my, int ctrl);
void desk_drag(int mx, int my);
void desk_release(void);
int  desk_key(int key);
void desk_menu_open(int mx, int my);
int  desk_menu_click(int mx, int my);
void desk_menu_draw(int mx, int my);
void desk_draw(void);
#endif
