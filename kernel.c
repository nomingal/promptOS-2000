#include "usb.h"
#include <stdint.h>
#include "gdt.h"
#include "idt.h"
#include "graphics.h"
#include "mouse.h"
#include "keyboard.h"
#include "rtc.h"
#include "notepad.h"
#include "calc.h"
#include "desktop.h"
#include "explorer.h"
#include "ports.h"
#include "version.h"
#include "fs/blockdev.h"

typedef struct {
    uint32_t flags;
    uint32_t mem_lower;
    uint32_t mem_upper;
    uint32_t boot_device;
    uint32_t cmdline;
    uint32_t mods_count;
    uint32_t mods_addr;
    uint32_t syms[4];
    uint32_t mmap_length;
    uint32_t mmap_addr;
    uint32_t drives_length;
    uint32_t drives_addr;
    uint32_t config_table;
    uint32_t boot_loader_name;
    uint32_t apm_table;
    uint32_t vbe_control_info;
    uint32_t vbe_mode_info;
    uint16_t vbe_mode;
    uint16_t vbe_interface_seg;
    uint16_t vbe_interface_off;
    uint16_t vbe_interface_len;
    uint64_t framebuffer_addr;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint8_t framebuffer_bpp;
    uint8_t framebuffer_type;
} __attribute__((packed)) multiboot_info_t;

typedef struct {
    int id;
    int icon_id;
    const char* title;
    int x, y, w, h;
    int visible;
    int minimized;
    int maximized, rx, ry, rw, rh;
} window_t;

#define MAX_WINDOWS 4
static window_t windows[MAX_WINDOWS];
static int z_order[MAX_WINDOWS] = {2, 0, 1, 3};

static int dragging_win = -1;
static int drag_offset_x = 0;
static int drag_offset_y = 0;
static uint8_t prev_mouse_buttons = 0;
static int start_menu_open = 0;
static int start_btn_held = 0;
static int pressed_close_win = -1;
static int pressed_min_win = -1;
static int pressed_ok = 0;
static int pressed_max_win = -1;

/* Taskbar & Window System Context Menu state (Windows 2000 right-click menu) */
static int tb_menu_win = -1;
static int tb_menu_x = 0;
static int tb_menu_y = 0;
static int tb_menu_sel = -1;
static int kbd_move_win = -1;
static int kbd_size_win = -1;

static int point_in_ok_btn(int wx, int wy, int ww, int wh, int px, int py) {
    return px >= wx + ww - 87 && px < wx + ww - 12 && py >= wy + wh - 34 && py < wy + wh - 11;
}
static uint32_t total_ram_mb = 0;

static void int_to_str(int val, char* buf) {
    if (val == 0) {
        buf[0] = '0';
        buf[1] = '\0';
        return;
    }
    char tmp[16];
    int i = 0;
    while (val > 0) {
        tmp[i++] = '0' + (val % 10);
        val /= 10;
    }
    int j = 0;
    while (i > 0) {
        buf[j++] = tmp[--i];
    }
    buf[j] = '\0';
}

static void format_two_digits(uint8_t val, char* out) {
    out[0] = '0' + (val / 10);
    out[1] = '0' + (val % 10);
    out[2] = '\0';
}

static void system_shutdown(void) {
    __asm__ volatile("cli");

    draw_rect(0, 0, screen_w, screen_h, 0x000000);
    const char* msg = "It is now safe to turn off your computer.";
    int mw = measure_string(msg);
    draw_string_bold(((int)screen_w - mw) / 2, ((int)screen_h - 13) / 2, msg, 0xFF8000);
    gfx_flip();

    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);

    while (1) {
        __asm__ volatile("hlt");
    }
}

static void bring_to_front(int win_id) {
    int pos = -1;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (z_order[i] == win_id) {
            pos = i;
            break;
        }
    }
    if (pos == -1) return;
    for (int i = pos; i < MAX_WINDOWS - 1; i++) {
        z_order[i] = z_order[i + 1];
    }
    z_order[MAX_WINDOWS - 1] = win_id;
}

static int get_top_visible_window(void) {
    for (int i = MAX_WINDOWS - 1; i >= 0; i--) {
        int id = z_order[i];
        if (windows[id].visible && !windows[id].minimized) return id;
    }
    return -1;
}

static int point_in_close_btn(const window_t* win, int px, int py) {
    int bx = win->x + win->w - 21;
    int by = win->y + 5;
    return (px >= bx && px <= bx + 16 && py >= by && py <= by + 14);
}

static int point_in_min_btn(const window_t* win, int px, int py) {
    int bx = win->x + win->w - 55;
    int by = win->y + 5;
    return (px >= bx && px <= bx + 16 && py >= by && py <= by + 14);
}

/* which borders of the window are under (px, py): 1 left, 2 right, 4 top, 8 bottom */
static int resize_edges(const window_t* w, int px, int py) {
    if (w->id == 2 || w->maximized || py >= (int)screen_h - 28) return 0;
    if (px < w->x || px > w->x + w->w || py < w->y || py > w->y + w->h) return 0;
    int edge = 0;
    if (px < w->x + 5) edge |= 1;
    if (px >= w->x + w->w - 5) edge |= 2;
    if (py < w->y + 5) edge |= 4;
    if (py >= w->y + w->h - 5) edge |= 8;
    return edge;
}

static void render_desktop(void);
static int anim_on, anim_x, anim_y, anim_w, anim_h;

/* minimize (min=1) or restore with a shrinking/growing outline */
static void set_minimized(int id, int min) {
    window_t* win = &windows[id];
    int bx = 68;
    for (int i = 0; i < id; i++) if (windows[i].visible) bx += 154;
    int by = (int)screen_h - 24;
    if (id == 1) notepad_close_menu();
    win->minimized = 1;
    for (int f = 0; f <= 8; f++) {
        int t = min ? f : 8 - f;
        anim_x = win->x + (bx - win->x) * t / 8;
        anim_y = win->y + (by - win->y) * t / 8;
        anim_w = win->w + (150 - win->w) * t / 8;
        anim_h = win->h + (22 - win->h) * t / 8;
        anim_on = 1;
        render_desktop();
        uint32_t until = timer_get_ticks() + 2;
        while (timer_get_ticks() < until) cpu_idle();
    }
    anim_on = 0;
    win->minimized = min;
    if (!min) bring_to_front(id);
    ui_dirty = 1;
}

static uint32_t last_click;
static int last_target = -1;
static int desk_focus; /* keys go to the desktop */
static int rs_win = -1, rs_edge, rs_mx, rs_my, rs_x, rs_y, rs_w, rs_h;

static void open_window(int id) {
    desk_focus = 0;
    windows[id].visible = 1;
    windows[id].minimized = 0;
    bring_to_front(id);
}

static void close_window_request(int wid) {
    if (wid < 0 || wid >= MAX_WINDOWS) return;
    if (wid == 1 && !notepad_request_close()) {
        open_window(1);
        return;
    }
    windows[wid].visible = 0;
    windows[wid].minimized = 0;
}

static void toggle_maximize(window_t* w) {
    if (w->id == 2) return;
    if (w->maximized) { w->x = w->rx; w->y = w->ry; w->w = w->rw; w->h = w->rh; }
    else {
        w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h;
        w->x = w->y = 0; w->w = screen_w; w->h = screen_h - 28;
    }
    w->maximized = !w->maximized;
    notepad_close_menu();
}

static int double_click(int target) {
    int hit = target == last_target && timer_get_ticks() - last_click < 40;
    last_target = hit ? -1 : target;
    last_click = timer_get_ticks();
    return hit;
}

static int point_in_max_btn(const window_t* w, int px, int py) {
    int bx = w->x + w->w - 39, by = w->y + 5;
    return px >= bx && px < bx + 16 && py >= by && py < by + 14;
}

static void draw_max_button(const window_t* w) {
    int down = pressed_max_win == w->id && point_in_max_btn(w, mouse_x, mouse_y);
    int x = w->x + w->w - 39, y = w->y + 5;
    draw_3d_box(x, y, 16, 14, 0xD4D0C8, down);
    x += down; y += down;
    /* one square to maximize, two overlapping squares to restore */
    for (int i = w->maximized ? 0 : 1; i < 2; i++) {
        int bx = w->maximized ? x + (i ? 3 : 5) : x + 3;
        int by = w->maximized ? y + (i ? 5 : 2) : y + 2;
        int bw = w->maximized ? 6 : 9, bh = w->maximized ? 6 : 9;
        if (w->maximized && i) draw_rect(bx, by, bw, bh, 0xD4D0C8);
        draw_rect(bx, by, bw, 2, 0x000000);
        draw_rect(bx, by, 1, bh, 0x000000);
        draw_rect(bx + bw - 1, by, 1, bh, 0x000000);
        draw_rect(bx, by + bh - 1, bw, 1, 0x000000);
    }
}

/* Taskbar & Window System Menu helpers (Restore, Move, Size, Minimize, Maximize, Close) */
#define TB_MENU_W 136
#define TB_MENU_ITEMS 7
#define TB_MENU_H (TB_MENU_ITEMS * 18 + 6)

static int tb_menu_item_enabled(int win_id, int item) {
    if (win_id < 0 || win_id >= MAX_WINDOWS || !windows[win_id].visible) return 0;
    const window_t* w = &windows[win_id];
    switch (item) {
        case 0: /* Restore */
            return w->minimized || w->maximized;
        case 1: /* Move */
            return !w->minimized && !w->maximized;
        case 2: /* Size */
            return !w->minimized && !w->maximized && w->id != 2;
        case 3: /* Minimize */
            return !w->minimized;
        case 4: /* Maximize */
            return !w->maximized && w->id != 2;
        case 5: /* Separator */
            return 0;
        case 6: /* Close */
            return 1;
    }
    return 0;
}

static void open_tb_context_menu(int win_id, int mx, int my, int above_taskbar) {
    tb_menu_win = win_id;
    tb_menu_sel = -1;
    tb_menu_x = mx;
    if (tb_menu_x + TB_MENU_W > (int)screen_w - 2) tb_menu_x = (int)screen_w - TB_MENU_W - 2;
    if (tb_menu_x < 2) tb_menu_x = 2;

    if (above_taskbar) {
        tb_menu_y = (int)screen_h - 28 - TB_MENU_H;
    } else {
        tb_menu_y = my;
        if (tb_menu_y + TB_MENU_H > (int)screen_h - 28) tb_menu_y = (int)screen_h - 28 - TB_MENU_H;
    }
    if (tb_menu_y < 2) tb_menu_y = 2;
}

static void execute_tb_menu_item(int win_id, int item) {
    if (!tb_menu_item_enabled(win_id, item)) return;
    window_t* w = &windows[win_id];
    desk_focus = 0;
    if (item == 0) { /* Restore */
        if (w->minimized) set_minimized(win_id, 0);
        else if (w->maximized) toggle_maximize(w);
        bring_to_front(win_id);
    } else if (item == 1) { /* Move */
        bring_to_front(win_id);
        kbd_move_win = win_id;
        kbd_size_win = -1;
    } else if (item == 2) { /* Size */
        bring_to_front(win_id);
        kbd_size_win = win_id;
        kbd_move_win = -1;
    } else if (item == 3) { /* Minimize */
        set_minimized(win_id, 1);
    } else if (item == 4) { /* Maximize */
        if (w->minimized) set_minimized(win_id, 0);
        if (!w->maximized) toggle_maximize(w);
        bring_to_front(win_id);
    } else if (item == 6) { /* Close */
        close_window_request(win_id);
    }
}

static void draw_tb_menu_glyph(int x, int y, int item, uint32_t col) {
    if (item == 0) { /* Restore overlapping rectangles */
        draw_rect(x + 3, y + 1, 6, 2, col);
        draw_rect(x + 3, y + 1, 1, 5, col);
        draw_rect(x + 8, y + 1, 1, 5, col);
        draw_rect(x + 1, y + 4, 6, 2, col);
        draw_rect(x + 1, y + 4, 1, 5, col);
        draw_rect(x + 6, y + 4, 1, 5, col);
        draw_rect(x + 1, y + 8, 6, 1, col);
    } else if (item == 3) { /* Minimize bar */
        draw_rect(x + 2, y + 7, 6, 2, col);
    } else if (item == 4) { /* Maximize square */
        draw_rect(x + 1, y + 1, 8, 2, col);
        draw_rect(x + 1, y + 1, 1, 8, col);
        draw_rect(x + 8, y + 1, 1, 8, col);
        draw_rect(x + 1, y + 8, 8, 1, col);
    } else if (item == 6) { /* Close X */
        for (int i = 0; i < 6; i++) {
            draw_rect(x + 2 + i, y + 2 + i, 2, 1, col);
            draw_rect(x + 7 - i, y + 2 + i, 2, 1, col);
        }
    }
}

static void draw_tb_context_menu(void) {
    if (tb_menu_win < 0) return;
    static const char* labels[TB_MENU_ITEMS] = {
        "Restore", "Move", "Size", "Minimize", "Maximize", "-", "Close"
    };
    static const int ul_idx[TB_MENU_ITEMS] = { 0, 0, 0, 2, 2, -1, 0 };

    draw_3d_box(tb_menu_x, tb_menu_y, TB_MENU_W, TB_MENU_H, 0xD4D0C8, 0);

    for (int i = 0; i < TB_MENU_ITEMS; i++) {
        int iy = tb_menu_y + 3 + i * 18;
        if (i == 5) {
            draw_rect(tb_menu_x + 3, iy + 8, TB_MENU_W - 6, 1, 0x808080);
            draw_rect(tb_menu_x + 3, iy + 9, TB_MENU_W - 6, 1, 0xFFFFFF);
            continue;
        }
        int on = tb_menu_item_enabled(tb_menu_win, i);
        int mouse_hov = (mouse_x >= tb_menu_x && mouse_x < tb_menu_x + TB_MENU_W &&
                         mouse_y >= iy && mouse_y < iy + 18);
        if (mouse_hov) tb_menu_sel = i;
        int hov = on && (mouse_hov || tb_menu_sel == i);

        if (hov) draw_rect(tb_menu_x + 3, iy, TB_MENU_W - 6, 18, 0x0A246A);
        uint32_t col = !on ? 0x808080 : (hov ? 0xFFFFFF : 0x000000);

        if (!on) draw_tb_menu_glyph(tb_menu_x + 7, iy + 5, i, 0xFFFFFF);
        draw_tb_menu_glyph(tb_menu_x + 6, iy + 4, i, col);

        int is_def = (i == 0 && windows[tb_menu_win].minimized);
        int tx = tb_menu_x + 20;
        if (!on) draw_string(tx + 1, iy + 3, labels[i], 0xFFFFFF);
        if (is_def) draw_string_bold(tx, iy + 2, labels[i], col);
        else draw_string(tx, iy + 2, labels[i], col);

        if (ul_idx[i] >= 0) {
            int ux = tx;
            for (int c = 0; c < ul_idx[i]; c++) {
                char s[2] = { labels[i][c], 0 };
                ux += measure_string(s);
            }
            char uc[2] = { labels[i][ul_idx[i]], 0 };
            int uw = measure_string(uc);
            if (!on) draw_rect(ux + 1, iy + 14, uw > 1 ? uw - 1 : 1, 1, 0xFFFFFF);
            draw_rect(ux, iy + 13, uw > 1 ? uw - 1 : 1, 1, col);
        }

        if (i == 6) {
            const char* sc = "Alt+F4";
            int sw = measure_string(sc);
            draw_string(tb_menu_x + TB_MENU_W - 8 - sw, iy + 2, sc, col);
        }
    }
}

static void process_input(void) {
    windows[1].title = notepad_window_title();
    if (notepad_poll_exit()) {
        windows[1].visible = 0;
        windows[1].minimized = 0;
        ui_dirty = 1;
    }

    int key;
    while ((key = keyboard_pop_key()) != 0) {
        int k = key & 0xFFF;

        /* Keyboard Move / Size mode triggered from Taskbar or Window context menu */
        if (kbd_move_win >= 0) {
            window_t* w = &windows[kbd_move_win];
            int step = (key & KEY_CTRL) ? 1 : 8;
            if (k == KEY_LEFT) w->x -= step;
            else if (k == KEY_RIGHT) w->x += step;
            else if (k == KEY_UP) { w->y -= step; if (w->y < 0) w->y = 0; }
            else if (k == KEY_DOWN) { w->y += step; if (w->y > (int)screen_h - 50) w->y = (int)screen_h - 50; }
            else if (k == '\n' || k == 27) kbd_move_win = -1;
            ui_dirty = 1;
            continue;
        }
        if (kbd_size_win >= 0) {
            window_t* w = &windows[kbd_size_win];
            int minw = (w->id == 0) ? 450 : (w->id == 3 ? 300 : 220);
            int minh = (w->id == 0) ? 250 : (w->id == 3 ? 250 : 130);
            int step = (key & KEY_CTRL) ? 1 : 8;
            if (k == KEY_LEFT && w->w - step >= minw) w->w -= step;
            else if (k == KEY_RIGHT && w->x + w->w + step <= (int)screen_w) w->w += step;
            else if (k == KEY_UP && w->h - step >= minh) w->h -= step;
            else if (k == KEY_DOWN && w->y + w->h + step <= (int)screen_h - 28) w->h += step;
            else if (k == '\n' || k == 27) kbd_size_win = -1;
            ui_dirty = 1;
            continue;
        }

        /* Keyboard navigation inside Taskbar right-click menu */
        if (tb_menu_win >= 0) {
            if (k == 27) {
                tb_menu_win = -1;
            } else if (k == KEY_DOWN) {
                for (int step = 1; step <= TB_MENU_ITEMS; step++) {
                    int idx = (tb_menu_sel + step + TB_MENU_ITEMS) % TB_MENU_ITEMS;
                    if (tb_menu_item_enabled(tb_menu_win, idx)) { tb_menu_sel = idx; break; }
                }
            } else if (k == KEY_UP) {
                for (int step = 1; step <= TB_MENU_ITEMS; step++) {
                    int idx = (tb_menu_sel - step + TB_MENU_ITEMS) % TB_MENU_ITEMS;
                    if (tb_menu_item_enabled(tb_menu_win, idx)) { tb_menu_sel = idx; break; }
                }
            } else if (k == '\n' && tb_menu_sel >= 0) {
                int wid = tb_menu_win, it = tb_menu_sel;
                tb_menu_win = -1;
                execute_tb_menu_item(wid, it);
            }
            ui_dirty = 1;
            continue;
        }

        if (k == KEY_META || key == (KEY_CTRL | 27) ||
            (start_menu_open && k == 27)) {
            start_menu_open = (k == 27 && !(key & KEY_CTRL)) ? 0 : !start_menu_open;
            desk_menu_visible = 0;
            tb_menu_win = -1;
            notepad_close_menu();
            ui_dirty = 1;
            continue;
        }
        if (desk_focus) {
            int id = desk_key(key);
            if (id >= 0) open_window(id);
        }
        else if (get_top_visible_window() == 1) notepad_key(key);
        else if (get_top_visible_window() == 2) calc_key(k);
        else if (get_top_visible_window() == 3) explorer_key(key);
        ui_dirty = 1;
    }

    int left_down = (mouse_buttons & 1) != 0;
    int left_just_pressed = left_down && !(prev_mouse_buttons & 1);
    int left_just_released = !left_down && (prev_mouse_buttons & 1);
    int right_pressed = (mouse_buttons & 2) && !(prev_mouse_buttons & 2);
    prev_mouse_buttons = mouse_buttons;

    int tb_y = (int)screen_h - 28;

    if (right_pressed) {
        desk_menu_visible = 0;
        start_menu_open = 0;
        tb_menu_win = -1;
        kbd_move_win = -1;
        kbd_size_win = -1;

        /* 1. Right-click on a program button in the Taskbar */
        if (mouse_y >= tb_y) {
            notepad_close_menu();
            int btn_x = 68;
            for (int i = 0; i < MAX_WINDOWS; i++) {
                if (!windows[i].visible) continue;
                if (mouse_x >= btn_x && mouse_x <= btn_x + 150 &&
                    mouse_y >= tb_y + 4 && mouse_y <= tb_y + 26) {
                    open_tb_context_menu(i, mouse_x, mouse_y, 1);
                    break;
                }
                btn_x += 154;
            }
            ui_dirty = 1;
            return;
        }

        /* 2. Right-click on an open window (titlebar -> system menu; Notepad body -> Edit menu) */
        int on_window = 0;
        for (int i = MAX_WINDOWS - 1; i >= 0; i--) {
            int id = z_order[i];
            window_t* w = &windows[id];
            if (!w->visible || w->minimized) continue;
            if (mouse_x >= w->x && mouse_x < w->x + w->w &&
                mouse_y >= w->y && mouse_y < w->y + w->h) {
                on_window = 1;
                bring_to_front(id);
                desk_focus = 0;
                if (mouse_y >= w->y + 3 && mouse_y <= w->y + 21) {
                    notepad_close_menu();
                    open_tb_context_menu(id, mouse_x, mouse_y, 0);
                } else if (id == 1) {
                    notepad_right_click(w->x, w->y, w->w, w->h, mouse_x, mouse_y);
                } else {
                    notepad_close_menu();
                }
                break;
            }
        }

        /* 3. Right-click on the Desktop */
        if (!on_window) {
            notepad_close_menu();
            desk_menu_open(mouse_x, mouse_y);
            desk_focus = 1;
        }
        ui_dirty = 1;
    }

    if (left_just_released) {
        dragging_win = -1;
        notepad_release();
        if (get_top_visible_window() == 3) {
            window_t* e = &windows[3];
            int r = explorer_release(e->x, e->y, e->w, e->h, mouse_x, mouse_y);
            if (r == 1) e->visible = 0;
            if (r == 2) { windows[0].visible = 1; windows[0].minimized = 0; bring_to_front(0); }
            ui_dirty = 1;
        }
        desk_release();
        rs_win = -1;
        ui_dirty = 1;
        if (pressed_max_win != -1) {
            window_t* w = &windows[pressed_max_win];
            pressed_max_win = -1;
            if (w->visible && !w->minimized && point_in_max_btn(w, mouse_x, mouse_y)) toggle_maximize(w);
            ui_dirty = 1;
        }
        if (pressed_ok) {
            pressed_ok = 0;
            window_t* w = &windows[0];
            if (point_in_ok_btn(w->x, w->y, w->w, w->h, mouse_x, mouse_y)) w->visible = 0;
            ui_dirty = 1;
        }

        if (start_btn_held) {
            start_btn_held = 0;
            if (mouse_x >= 2 && mouse_x <= 56 && mouse_y >= tb_y + 4 && mouse_y <= tb_y + 26) {
                start_menu_open = !start_menu_open;
            }
            ui_dirty = 1;
        }

        if (pressed_close_win != -1) {
            int wid = pressed_close_win;
            pressed_close_win = -1;
            if (windows[wid].visible && !windows[wid].minimized &&
                point_in_close_btn(&windows[wid], mouse_x, mouse_y)) {
                close_window_request(wid);
            }
            ui_dirty = 1;
        }

        if (pressed_min_win != -1) {
            int wid = pressed_min_win;
            pressed_min_win = -1;
            if (windows[wid].visible && !windows[wid].minimized &&
                point_in_min_btn(&windows[wid], mouse_x, mouse_y)) {
                set_minimized(wid, 1);
            }
            ui_dirty = 1;
        }
    }

    if (rs_win != -1 && left_down) {
        window_t* w = &windows[rs_win];
        int minw = rs_win == 0 ? 450 : (rs_win == 3 ? 300 : 220), minh = rs_win == 0 ? 250 : (rs_win == 3 ? 250 : 130);
        int dx = mouse_x - rs_mx, dy = mouse_y - rs_my;
        if (rs_edge & 2) w->w = rs_w + dx < minw ? minw : rs_w + dx;
        if (rs_edge & 1) { w->w = rs_w - dx < minw ? minw : rs_w - dx; w->x = rs_x + rs_w - w->w; }
        if (rs_edge & 8) {
            w->h = rs_h + dy > tb_y - rs_y ? tb_y - rs_y : rs_h + dy;
            if (w->h < minh) w->h = minh;
        }
        if (rs_edge & 4) {
            int h = rs_h - dy < minh ? minh : rs_h - dy;
            if (h > rs_y + rs_h) h = rs_y + rs_h;
            w->h = h; w->y = rs_y + rs_h - h;
        }
        ui_dirty = 1;
        return;
    }

    if (dragging_win != -1 && left_down) {
        windows[dragging_win].x = mouse_x - drag_offset_x;
        windows[dragging_win].y = mouse_y - drag_offset_y;
        if (windows[dragging_win].y < 0) windows[dragging_win].y = 0;
        if (windows[dragging_win].y > tb_y - 22) windows[dragging_win].y = tb_y - 22;
        return;
    }

    if (left_down && !left_just_pressed) { notepad_drag(mouse_x, mouse_y); desk_drag(mouse_x, mouse_y); }
    if (!left_just_pressed) return;

    kbd_move_win = -1;
    kbd_size_win = -1;

    /* Click inside open Taskbar / Window System Context Menu */
    if (tb_menu_win >= 0) {
        int wid = tb_menu_win;
        tb_menu_win = -1;
        if (mouse_x >= tb_menu_x && mouse_x < tb_menu_x + TB_MENU_W &&
            mouse_y >= tb_menu_y + 3 && mouse_y < tb_menu_y + 3 + TB_MENU_ITEMS * 18) {
            int it = (mouse_y - tb_menu_y - 3) / 18;
            execute_tb_menu_item(wid, it);
        }
        ui_dirty = 1;
        return;
    }

    if (desk_menu_visible) {
        int id = desk_menu_click(mouse_x, mouse_y);
        if (id >= 0) open_window(id);
        ui_dirty = 1;
        return;
    }

    // Click on Start button (55px wide)
    if (mouse_x >= 2 && mouse_x <= 56 && mouse_y >= tb_y + 4 && mouse_y <= tb_y + 26) {
        start_btn_held = 1;
        ui_dirty = 1;
        return;
    }

    // Click inside open Start Menu
    if (start_menu_open) {
        int sm_x = 2, sm_w = 180, sm_h = 180, sm_y = tb_y - sm_h;
        if (mouse_x >= sm_x && mouse_x <= sm_x + sm_w && mouse_y >= sm_y && mouse_y <= sm_y + sm_h) {
            int item_y[6] = { sm_y + 4, sm_y + 32, sm_y + 60, sm_y + 88, sm_y + 120, sm_y + 148 };
            if (mouse_x >= sm_x + 25 && mouse_x <= sm_x + sm_w - 4) {
                for (int i = 0; i < 6; i++) {
                    if (mouse_y >= item_y[i] && mouse_y < item_y[i] + 26) {
                        start_menu_open = 0;
                        if (i == 0) open_window(1);
                        else if (i == 1) open_window(2);
                        else if (i == 2) open_window(0);
                        else if (i == 3) open_window(3);
                        else if (i == 4) outb(0x64, 0xFE);
                        else if (i == 5) system_shutdown();
                        break;
                    }
                }
            }
            ui_dirty = 1;
            return;
        }
        start_menu_open = 0;
        ui_dirty = 1;
    }

    /* Notepad's open menu or dialog sits above everything */
    if (get_top_visible_window() == 1 && mouse_y < tb_y) {
        window_t* np = &windows[1];
        int r = notepad_click(np->x, np->y, np->w, np->h, mouse_x, mouse_y);
        if (r != NP_NONE) {
            if (r == NP_EXIT) np->visible = 0;
            if (r == NP_ABOUT) { windows[0].visible = 1; windows[0].minimized = 0; bring_to_front(0); }
            ui_dirty = 1;
            return;
        }
    } else notepad_close_menu();

    // Click on open window buttons in the Taskbar
    if (mouse_y >= tb_y) desk_focus = 0;
    int btn_x = 68;
    int top_win = get_top_visible_window();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].visible) continue;
        if (mouse_x >= btn_x && mouse_x <= btn_x + 150 && mouse_y >= tb_y + 4 && mouse_y <= tb_y + 26) {
            if (windows[i].minimized) {
                set_minimized(i, 0);
            } else if (i == top_win) {
                set_minimized(i, 1);
            } else {
                bring_to_front(i);
            }
            ui_dirty = 1;
            return;
        }
        btn_x += 154;
    }

    // Click on windows (top-to-bottom in Z-order)
    for (int i = MAX_WINDOWS - 1; i >= 0; i--) {
        int id = z_order[i];
        window_t* win = &windows[id];
        if (!win->visible || win->minimized) continue;

        if (mouse_x >= win->x && mouse_x <= win->x + win->w &&
            mouse_y >= win->y && mouse_y <= win->y + win->h) {

            bring_to_front(id);
            desk_focus = 0;

            int edge = resize_edges(win, mouse_x, mouse_y);
            if (edge) {
                rs_win = id; rs_edge = edge;
                rs_mx = mouse_x; rs_my = mouse_y;
                rs_x = win->x; rs_y = win->y; rs_w = win->w; rs_h = win->h;
                ui_dirty = 1;
                return;
            }

            if (point_in_close_btn(win, mouse_x, mouse_y)) {
                pressed_close_win = id;
                ui_dirty = 1;
                return;
            }

            if (point_in_min_btn(win, mouse_x, mouse_y)) {
                pressed_min_win = id;
                ui_dirty = 1;
                return;
            }

            if (mouse_y >= win->y + 5 && mouse_y <= win->y + 19 &&
                mouse_x >= win->x + win->w - 39 && mouse_x <= win->x + win->w - 23) {
                if (id != 2) pressed_max_win = id;
                ui_dirty = 1;
                return;
            }
            if (id == 0 && point_in_ok_btn(win->x, win->y, win->w, win->h, mouse_x, mouse_y)) {
                pressed_ok = 1;
                ui_dirty = 1;
                return;
            }
            if (id == 2) calc_click(win->x, win->y, mouse_x, mouse_y);
            if (id == 3) explorer_click(win->x, win->y, win->w, win->h, mouse_x, mouse_y);
            if (mouse_y >= win->y + 3 && mouse_y <= win->y + 21) {
                /* Left-clicking the 16x16 window titlebar icon opens the system menu */
                if (mouse_x >= win->x + 5 && mouse_x <= win->x + 21) {
                    open_tb_context_menu(id, win->x + 4, win->y + 22, 0);
                    ui_dirty = 1;
                    return;
                }
                if (double_click(id)) toggle_maximize(win);
                if (!win->maximized)
                    dragging_win = id;
                drag_offset_x = mouse_x - win->x;
                drag_offset_y = mouse_y - win->y;
            }
            ui_dirty = 1;
            return;
        }
    }

    if (mouse_y < tb_y) {
        desk_focus = 1;
        int id = desk_press(mouse_x, mouse_y, keyboard_ctrl_down());
        if (id >= 0) open_window(id);
        ui_dirty = 1;
    }
}

/* processor name reported by CPUID */
static void cpu_name(char* out) {
    uint32_t r[4];
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0x80000000u), "c"(0));
    int brand = r[0] >= 0x80000004u;
    for (int i = 0; i < (brand ? 3 : 1); i++) {
        uint32_t leaf = brand ? 0x80000002u + i : 0;
        __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
        if (brand)
            for (int j = 0; j < 16; j++) out[i * 16 + j] = ((char*)r)[j];
        else { /* vendor string: EBX, EDX, ECX */
            uint32_t v[3] = {r[1], r[3], r[2]};
            for (int j = 0; j < 12; j++) out[j] = ((char*)v)[j];
        }
    }
    out[brand ? 48 : 12] = 0;
}

static void render_window_content(window_t* win, int active, const rtc_time_t* now) {
    (void)now;
    int cx = win->x + 12;
    int cy = win->y + 33;
    char num_buf[16];

    if (win->id == 0) {
        int x = win->x + 4, y = win->y + 24, w = win->w - 8;
        draw_gradient_bar(x, y, w, 40, 0x0A246A, 0xA6CAF0);
        draw_icon_scaled(x + 10, y + 4, ICON_ABOUT, 2);
        draw_string_bold(x + 52, y + 7, "promptOS 2000", 0xFFFFFF);
        draw_string(x + 52, y + 22, "Version " OS_VERSION " (built " __DATE__ ")", 0xFFFFFF);

        char cpu[49], line[64];
        cpu_name(cpu);
        const char* label[5] = {"Processor:", "Physical memory:", "Display:", "Kernel:", "Up time:"};
        for (int i = 0; i < 5; i++) draw_string_bold(cx, cy + 40 + i * 18, label[i], 0x000000);
        int tx = cx + 110;
        draw_string(tx, cy + 40, cpu, 0x000000);

        int_to_str((int)total_ram_mb, line);
        int n = draw_string(tx, cy + 58, line, 0x000000);
        draw_string(tx + n + 4, cy + 58, "MB", 0x000000);

        int_to_str((int)screen_w, line);
        n = draw_string(tx, cy + 76, line, 0x000000);
        n += draw_string(tx + n, cy + 76, " x ", 0x000000);
        int_to_str((int)screen_h, line);
        n += draw_string(tx + n, cy + 76, line, 0x000000);
        draw_string(tx + n, cy + 76, ", 32-bit color", 0x000000);

        draw_string(tx, cy + 94, "32-bit x86, protected mode", 0x000000);

        uint32_t sec = timer_get_ticks() / 100;
        char up[] = "00:00:00";
        uint32_t part[3] = {(sec / 3600) % 100, (sec / 60) % 60, sec % 60};
        for (int i = 0; i < 3; i++) format_two_digits((uint8_t)part[i], num_buf), up[i * 3] = num_buf[0], up[i * 3 + 1] = num_buf[1];
        draw_string(tx, cy + 112, up, 0x000000);

        int down = pressed_ok && point_in_ok_btn(win->x, win->y, win->w, win->h, mouse_x, mouse_y);
        draw_3d_box(win->x + win->w - 87, win->y + win->h - 34, 75, 23, 0xD4D0C8, down);
        draw_string(win->x + win->w - 57 + down, win->y + win->h - 29 + down, "OK", 0x000000);
    } else if (win->id == 1) {
        notepad_draw(win->x, win->y, win->w, win->h, active && !((timer_get_ticks() / 53) & 1));
    } else if (win->id == 2) {
        calc_draw(win->x, win->y);
    } else if (win->id == 3) {
        explorer_draw(win->x, win->y, win->w, win->h, mouse_x, mouse_y);
    }
}

static int cursor_shape(void) {
    int edge = 0;
    if (rs_win != -1) edge = rs_edge; /* keep the shape while resizing */
    else if (!(mouse_buttons & 1) && !desk_menu_visible && !notepad_menu_open() && tb_menu_win < 0 &&
             !(start_menu_open && mouse_x <= 182 && mouse_y >= (int)screen_h - 180)) {
        for (int i = MAX_WINDOWS - 1; i >= 0; i--) { /* topmost window only */
            const window_t* w = &windows[z_order[i]];
            if (!w->visible || w->minimized || mouse_x < w->x || mouse_x > w->x + w->w ||
                mouse_y < w->y || mouse_y > w->y + w->h) continue;
            edge = resize_edges(w, mouse_x, mouse_y);
            break;
        }
    }
    if ((edge & 3) && (edge & 12)) return edge == 5 || edge == 10 ? CURSOR_SIZE_NWSE : CURSOR_SIZE_NESW;
    return edge & 3 ? CURSOR_SIZE_WE : edge ? CURSOR_SIZE_NS : CURSOR_ARROW;
}

static void render_desktop(void) {
    rtc_time_t now;
    rtc_read(&now);

    // 1. Official Windows 2000 desktop wallpaper (#3A6EA5)
    draw_rect(0, 0, screen_w, screen_h, 0x3A6EA5);

    desk_draw();

    // 2. Render visible, non-minimized windows in Z-order
    int top_win = get_top_visible_window();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        int id = z_order[i];
        window_t* win = &windows[id];
        if (!win->visible || win->minimized) continue;

        int is_active = (id == top_win);
        int close_hovered = point_in_close_btn(win, mouse_x, mouse_y);
        int close_pressed = (pressed_close_win == id) && close_hovered;
        int min_hovered = point_in_min_btn(win, mouse_x, mouse_y);
        int min_pressed = (pressed_min_win == id) && min_hovered;
        int has_menubar = (win->id == 1);

        draw_window_frame(win->x, win->y, win->w, win->h, win->title, win->icon_id, is_active,
                          min_pressed, min_hovered, close_pressed, close_hovered, has_menubar);
        if (win->id != 2) draw_max_button(win);
        render_window_content(win, is_active, &now);
    }

    if (top_win == 1) notepad_draw_menu(windows[1].x, windows[1].y);

    // 3. Official Windows 2000 bottom Taskbar (28px)
    int tb_h = 28;
    int tb_y = screen_h - tb_h;
    draw_rect(0, tb_y, screen_w, tb_h, 0xD4D0C8);
    draw_rect(0, tb_y + 1, screen_w, 1, 0xFFFFFF);

    // 4. Authentic Windows 2000 Start Button (54x22 with waving 4-color flag & dotted focus rect)
    int start_sunken = start_menu_open ||
                       (start_btn_held && mouse_x >= 2 && mouse_x <= 56 && mouse_y >= tb_y + 4 && mouse_y <= tb_y + 26);
    int soff = start_sunken ? 1 : 0;
    draw_3d_box(2, tb_y + 4, 54, 22, 0xD4D0C8, start_sunken);
    draw_start_flag(5 + soff, tb_y + 8 + soff);
    draw_string_bold(24 + soff, tb_y + 8 + soff, "Start", 0x000000);
    if (start_menu_open) {
        draw_focus_rect(5, tb_y + 7, 48, 16, 0x000000);
    }

    // Taskbar etched divider + gripper handle
    draw_rect(59, tb_y + 4, 1, 22, 0x808080);
    draw_rect(60, tb_y + 4, 1, 22, 0xFFFFFF);
    draw_rect(63, tb_y + 6, 1, 18, 0xFFFFFF);
    draw_rect(63, tb_y + 6, 2, 1, 0xFFFFFF);
    draw_rect(65, tb_y + 6, 1, 18, 0x808080);
    draw_rect(63, tb_y + 23, 3, 1, 0x808080);

    // 5. Open Window Buttons on the Taskbar
    int btn_x = 68;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].visible) continue;
        int is_active = (i == top_win);
        if (is_active) {
            draw_win2k_checked_box(btn_x, tb_y + 4, 150, 22);
            draw_icon_16(btn_x + 5, tb_y + 8, windows[i].icon_id);
            draw_string_bold(btn_x + 25, tb_y + 9, windows[i].title, 0x000000);
        } else {
            draw_3d_box(btn_x, tb_y + 4, 150, 22, 0xD4D0C8, 0);
            draw_icon_16(btn_x + 4, tb_y + 7, windows[i].icon_id);
            draw_string(btn_x + 24, tb_y + 8, windows[i].title, 0x000000);
        }
        btn_x += 154;
    }

    // 6. System Tray with Speaker Icon and Real CMOS Clock
    int tray_w = 72;
    int tray_x = screen_w - tray_w - 2;
    draw_rect(tray_x, tb_y + 4, tray_w, 22, 0xD4D0C8);
    draw_rect(tray_x, tb_y + 4, tray_w, 1, 0x808080);
    draw_rect(tray_x, tb_y + 4, 1, 22, 0x808080);
    draw_rect(tray_x, tb_y + 25, tray_w, 1, 0xFFFFFF);
    draw_rect(tray_x + tray_w - 1, tb_y + 4, 1, 22, 0xFFFFFF);

    draw_tray_speaker(tray_x + 5, tb_y + 8);

    char clock_str[6];
    format_two_digits(now.hour, clock_str);
    clock_str[2] = ':';
    format_two_digits(now.minute, clock_str + 3);
    int cw = measure_string(clock_str);
    draw_string(tray_x + 22 + (46 - cw) / 2, tb_y + 8, clock_str, 0x000000);

    // 7. Start Menu Popup (Windows 2000 classic style)
    if (start_menu_open) {
        int sm_x = 2, sm_w = 180, sm_h = 180, sm_y = tb_y - sm_h;
        draw_3d_box(sm_x, sm_y, sm_w, sm_h, 0xD4D0C8, 0);

        draw_gradient_bar_v(sm_x + 3, sm_y + 3, 21, sm_h - 6, 0x0A246A, 0x000080);
        int h_part = draw_string_vertical(sm_x + 7, sm_y + sm_h - 10, "promptOS ", 0xFFFFFF, 1);
        h_part += draw_string_vertical(sm_x + 7, sm_y + sm_h - 10 - h_part, "2000", 0xD4D0C8, 0);
        draw_string_vertical(sm_x + 7, sm_y + sm_h - 10 - h_part, " v" OS_VERSION, 0xD4D0C8, 0);

        const char* items[6] = {
            "Notepad", "Calculator", "About promptOS 2000",
            "File Explorer", "Restart", "Shut Down..."
        };
        int item_icons[6] = { ICON_NOTEPAD, 7, ICON_ABOUT, ICON_EXPLORER, ICON_RESTART, ICON_SHUTDOWN };
        int item_y[6] = { sm_y + 4, sm_y + 32, sm_y + 60, sm_y + 88, sm_y + 120, sm_y + 148 };

        draw_rect(sm_x + 27, sm_y + 117, sm_w - 31, 1, 0x808080);
        draw_rect(sm_x + 27, sm_y + 118, sm_w - 31, 1, 0xFFFFFF);

        for (int i = 0; i < 6; i++) {
            int hovered = (mouse_x >= sm_x + 25 && mouse_x <= sm_x + sm_w - 4 &&
                           mouse_y >= item_y[i] && mouse_y < item_y[i] + 26);
            if (hovered) {
                draw_rect(sm_x + 25, item_y[i], sm_w - 29, 26, 0x0A246A);
                draw_icon_16(sm_x + 30, item_y[i] + 5, item_icons[i]);
                draw_string(sm_x + 52, item_y[i] + 7, items[i], 0xFFFFFF);
            } else {
                draw_icon_16(sm_x + 30, item_y[i] + 5, item_icons[i]);
                draw_string(sm_x + 52, item_y[i] + 7, items[i], 0x000000);
            }
        }
    }

    desk_menu_draw(mouse_x, mouse_y);
    draw_tb_context_menu();

    if (anim_on) {
        draw_rect(anim_x, anim_y, anim_w, 2, 0x000000);
        draw_rect(anim_x, anim_y + anim_h - 2, anim_w, 2, 0x000000);
        draw_rect(anim_x, anim_y, 2, anim_h, 0x000000);
        draw_rect(anim_x + anim_w - 2, anim_y, 2, anim_h, 0x000000);
    }

    // 8. Cursor on top of everything
    draw_cursor(mouse_x, mouse_y, cursor_shape());
    gfx_flip();
}

/* grub.cfg passes $grub_platform: "pc" = BIOS, anything else = UEFI */
static int booted_by_bios(const multiboot_info_t* mbi) {
    if (!(mbi->flags & 4)) return 0;
    for (const char* c = (const char*)(uintptr_t)mbi->cmdline; *c; c++)
        if (c[0] == ' ' && c[1] == 'p' && c[2] == 'c') return 1;
    return 0;
}

/* first free RAM at/above 32 MB big enough for the back buffer (from the
   firmware memory map); also returns the total usable RAM in MB */
static uint32_t scan_memory(const multiboot_info_t* mbi, uint32_t need, uint32_t* total_mb) {
    uint64_t total = 0;
    uint32_t found = 0;
    for (uint32_t off = 0; (mbi->flags & 0x40) && off < mbi->mmap_length;) {
        const uint32_t* e = (const uint32_t*)(uintptr_t)(mbi->mmap_addr + off);
        uint64_t base = e[1] | ((uint64_t)e[2] << 32), len = e[3] | ((uint64_t)e[4] << 32);
        off += e[0] + 4;
        if (e[5] != 1) continue;
        total += len;
        uint64_t start = base < 0x2000000 ? 0x2000000 : base;
        if (!found && start + need <= base + len && start + need < 0xC0000000u) found = (uint32_t)start;
    }
    *total_mb = (uint32_t)((total + 0xFFFFF) >> 20);
    return found ? found : 0x2000000;
}

void kmain(multiboot_info_t* mbi) {
    int bios = booted_by_bios(mbi);
    polled_mode = !bios;
    gdt_init();
    idt_init();
    gfx_set_bpp(mbi->framebuffer_bpp);
    gfx_init(mbi->framebuffer_addr, mbi->framebuffer_pitch,
             mbi->framebuffer_width, mbi->framebuffer_height);

    { uint32_t mb; gfx_set_backbuffer(scan_memory(mbi, 2560 * 1600 * 4, &mb)); total_ram_mb = mb; }

    windows[0] = (window_t){0, ICON_ABOUT, "About promptOS 2000", 110, 90, 450, 250, 1, 0, 0, 0, 0, 0, 0};
    windows[1] = (window_t){1, ICON_NOTEPAD, notepad_window_title(), 240, 220, 450, 260, 0, 0, 0, 0, 0, 0, 0};
    windows[2] = (window_t){2, 7, "Calculator", 720, 340, 200, 186, 0, 0, 0, 0, 0, 0, 0};
    windows[3] = (window_t){3, ICON_EXPLORER, "File Explorer", 300, 100, 520, 360, 0, 0, 0, 0, 0, 0, 0};

    calc_init();
    timer_init(100);
    keyboard_init();
    mouse_init();
    extern uint8_t bios_boot_drive;
    if (bios && (((uint32_t*)mbi)[0] & 2)) bios_boot_drive = ((uint32_t*)mbi)[3] >> 24;
    if (polled_mode) usb_init();   /* before storage: it finds the pendrive. BIOS boot keeps the firmware drivers */
    storage_init(); /* Detect ATA disks and scan their MBR partition tables. */
    explorer_init();

    if (!polled_mode) __asm__ volatile("sti");

    uint32_t blink = 0;
    while (1) {
        if (timer_get_ticks() / 53 != blink) { blink = timer_get_ticks() / 53; ui_dirty = 1; }
        process_input();
        if (calc_tick(mouse_buttons & 1)) ui_dirty = 1;
        if (ui_dirty) {
            ui_dirty = 0;
            render_desktop();
        }
        cpu_idle();
    }
}
