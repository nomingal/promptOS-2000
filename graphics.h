#ifndef GRAPHICS_H
#define GRAPHICS_H

#include <stdint.h>

extern uint32_t screen_w;
extern uint32_t screen_h;

enum {
    ICON_ABOUT = 0,
    ICON_NOTEPAD = 1,
    ICON_SYSTEM = 2,
    ICON_RESTART = 3,
    ICON_SHUTDOWN = 4,
    ICON_EXPLORER = 8
};

void gfx_init(uint64_t addr, uint32_t pitch, uint32_t width, uint32_t height);
void gfx_flip(void);
void draw_rect(int x, int y, int w, int h, uint32_t color);
void draw_3d_box(int x, int y, int w, int h, uint32_t bg, int sunken);
void draw_focus_rect(int x, int y, int w, int h, uint32_t color);
void draw_win2k_checked_box(int x, int y, int w, int h);
void draw_win2k_frame_box(int x, int y, int w, int h, uint32_t bg);
void draw_gradient_bar(int x, int y, int w, int h, uint32_t c1, uint32_t c2);
void draw_gradient_bar_v(int x, int y, int w, int h, uint32_t c1, uint32_t c2);
int  draw_char(int x, int y, char c, uint32_t color);
int  draw_char_bold(int x, int y, char c, uint32_t color);
int  draw_string(int x, int y, const char* str, uint32_t color);
int  draw_string_bold(int x, int y, const char* str, uint32_t color);
int  draw_string_vertical(int x, int y, const char* str, uint32_t color, int bold);
int  measure_string(const char* str);
void draw_start_flag(int x, int y);
void draw_icon_scaled(int x, int y, int id, int k);
void draw_icon_16(int x, int y, int icon_id);
void draw_tray_speaker(int x, int y);
void draw_window_frame(int x, int y, int w, int h, const char* title, int icon_id, int active,
                       int min_pressed, int min_hovered, int close_pressed, int close_hovered, int has_menubar);
enum { CURSOR_ARROW, CURSOR_SIZE_WE, CURSOR_SIZE_NS, CURSOR_SIZE_NWSE, CURSOR_SIZE_NESW };
void gfx_set_backbuffer(uint32_t addr);
void gfx_set_bpp(uint32_t bpp);
uint32_t map_mmio(uint64_t phys, int slot);
void draw_cursor(int x, int y, int shape);

#endif
