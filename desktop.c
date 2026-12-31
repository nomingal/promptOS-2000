/* Desktop icons: multi-selection, dragging, deleting and the context menu */
#include "desktop.h"
#include "graphics.h"
#include "keyboard.h"
#include "notepad.h"
#include "rtc.h"
#define N 4
typedef struct { const char* name; int icon, win, x, y, sel, gone, ox, oy, was; } item_t;
static item_t it[N] = {
    {"Notepad", ICON_NOTEPAD, 1, 32, 12, 0, 0, 0, 0, 0},
    {"Calculator", 7, 2, 32, 80, 0, 0, 0, 0, 0},
    {"About", ICON_ABOUT, 0, 32, 148, 0, 0, 0, 0, 0},
    {"File Explorer", ICON_EXPLORER, 3, 32, 216, 0, 0, 0, 0, 0},
};
enum { IDLE, PRESSED, MOVING, BAND };
static int mode, sx, sy, ex, ey, last = -1, menu_x, menu_y;
static uint32_t last_time;
int desk_menu_visible;

static int hit(int mx, int my) {
    for (int i = N - 1; i >= 0; i--)
        if (!it[i].gone && mx >= it[i].x - 24 && mx < it[i].x + 56 && my >= it[i].y && my < it[i].y + 52) return i;
    return -1;
}
static void select_all(int v) { for (int i = 0; i < N; i++) it[i].sel = v && !it[i].gone; }

int desk_press(int mx, int my, int ctrl) {
    int i = hit(mx, my);
    sx = ex = mx; sy = ey = my;
    if (i < 0) {
        if (!ctrl) select_all(0);
        for (int k = 0; k < N; k++) it[k].was = it[k].sel;
        mode = BAND; last = -1;
        return -1;
    }
    if (ctrl) { it[i].sel = !it[i].sel; last = -1; return -1; }
    if (i == last && timer_get_ticks() - last_time < 40) { last = -1; return it[i].win; }
    last = i; last_time = timer_get_ticks();
    if (!it[i].sel) { select_all(0); it[i].sel = 1; }
    for (int k = 0; k < N; k++) { it[k].ox = it[k].x; it[k].oy = it[k].y; }
    mode = PRESSED;
    return -1;
}
void desk_drag(int mx, int my) {
    ex = mx; ey = my;
    int dx = mx - sx, dy = my - sy;
    if (mode == PRESSED && (dx > 4 || dx < -4 || dy > 4 || dy < -4)) { mode = MOVING; last = -1; }
    if (mode == MOVING)
        for (int i = 0; i < N; i++) {
            if (!it[i].sel) continue;
            int x = it[i].ox + dx, y = it[i].oy + dy;
            int maxx = (int)screen_w - 56, maxy = (int)screen_h - 80;
            it[i].x = x < 24 ? 24 : x > maxx ? maxx : x;
            it[i].y = y < 0 ? 0 : y > maxy ? maxy : y;
        }
    if (mode == BAND) {
        int x0 = mx < sx ? mx : sx, x1 = mx < sx ? sx : mx, y0 = my < sy ? my : sy, y1 = my < sy ? sy : my;
        for (int i = 0; i < N; i++) {
            int w = measure_string(it[i].name);
            int ix0 = it[i].x + 14 - w / 2;
            int ix1 = ix0 + w + 4;
            if (ix0 > it[i].x) ix0 = it[i].x;
            if (ix1 < it[i].x + 32) ix1 = it[i].x + 32;
            it[i].sel = !it[i].gone && (it[i].was ||
                (x1 >= ix0 && x0 <= ix1 && y1 >= it[i].y && y0 <= it[i].y + 51));
        }
    }
}
void desk_release(void) { mode = IDLE; }

/* 0 Open, 1 Delete, 2 Select All, 3 Arrange Icons, 4 Restore Deleted, 5 New Text Document */
static int run(int a) {
    if (a == 0) for (int i = 0; i < N; i++) if (it[i].sel) return it[i].win;
    if (a == 1) for (int i = 0; i < N; i++) if (it[i].sel) { it[i].gone = 1; it[i].sel = 0; }
    if (a == 2) select_all(1);
    if (a == 3) for (int i = 0, row = 0; i < N; i++) if (!it[i].gone) { it[i].x = 32; it[i].y = 12 + 68 * row++; }
    if (a == 4) for (int i = 0; i < N; i++) it[i].gone = 0;
    if (a == 5) { notepad_new(); return 1; }
    return -1;
}
int desk_key(int key) {
    int k = key & 0xFFF;
    if (k == KEY_DEL) return run(1);
    if ((key & KEY_CTRL) && (k == 'a' || k == 'A')) return run(2);
    if (k == 27) { select_all(0); desk_menu_visible = 0; }
    if (k == '\n') return run(0);
    return -1;
}

static const char* labels[6] = {"Open", "Delete", "Select All", "Arrange Icons", "Restore Deleted", "New Text Document"};
static int enabled(int a) {
    int sel = 0, gone = 0;
    for (int i = 0; i < N; i++) { sel += it[i].sel; gone += it[i].gone; }
    return a <= 1 ? sel > 0 : a == 4 ? gone > 0 : 1;
}
void desk_menu_open(int mx, int my) {
    int i = hit(mx, my);
    if (i < 0) select_all(0);
    else if (!it[i].sel) { select_all(0); it[i].sel = 1; }
    menu_x = mx > (int)screen_w - 160 ? (int)screen_w - 160 : mx;
    menu_y = my > (int)screen_h - 156 ? (int)screen_h - 156 : my;
    desk_menu_visible = 1;
}
int desk_menu_click(int mx, int my) {
    desk_menu_visible = 0;
    int a = (my - menu_y - 3) / 20;
    if (mx < menu_x || mx >= menu_x + 160 || my < menu_y + 3 || a > 5 || !enabled(a)) return -1;
    return run(a);
}
void desk_menu_draw(int mx, int my) {
    if (!desk_menu_visible) return;
    draw_3d_box(menu_x, menu_y, 160, 126, 0xD4D0C8, 0);
    for (int a = 0; a < 6; a++) {
        int y = menu_y + 3 + a * 20, on = enabled(a);
        int hov = on && mx >= menu_x && mx < menu_x + 160 && my >= y && my < y + 20;
        if (hov) draw_rect(menu_x + 3, y, 154, 20, 0x0A246A);
        draw_string(menu_x + 20, y + 3, labels[a], !on ? 0x808080 : hov ? 0xFFFFFF : 0x000000);
    }
}
void desk_draw(void) {
    for (int i = 0; i < N; i++) {
        if (it[i].gone) continue;
        int w = measure_string(it[i].name), x = it[i].x, y = it[i].y;
        draw_icon_scaled(x, y, it[i].icon, 2);
        if (it[i].sel) draw_rect(x + 14 - w / 2, y + 36, w + 4, 15, 0x0A246A);
        draw_string(x + 16 - w / 2, y + 37, it[i].name, 0xFFFFFF);
    }
    if (mode == BAND) {
        int x0 = ex < sx ? ex : sx, y0 = ey < sy ? ey : sy;
        int w = (ex < sx ? sx - ex : ex - sx) + 1, h = (ey < sy ? sy - ey : ey - sy) + 1;
        for (int x = 0; x < w; x += 2) { draw_rect(x0 + x, y0, 1, 1, 0xFFFFFF); draw_rect(x0 + x, y0 + h - 1, 1, 1, 0xFFFFFF); }
        for (int y = 0; y < h; y += 2) { draw_rect(x0, y0 + y, 1, 1, 0xFFFFFF); draw_rect(x0 + w - 1, y0 + y, 1, 1, 0xFFFFFF); }
    }
}
