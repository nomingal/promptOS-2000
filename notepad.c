#include "notepad.h"
#include "graphics.h"
#include "rtc.h"
#define MAX 4096
#define LH 13
static char buf[MAX] = "Welcome to promptOS 2000!\nType freely here...", clip[MAX], undo[MAX];
static int len = 45, cur, anchor, clip_len, undo_len = -1;
static int wrap = 1, top, hs, menu = -1, dragging;
static int ax, ay, aw = 400, ah = 190;     /* text area */

static const int menu_x[4] = {5, 33, 63, 107}, menu_w[4] = {26, 28, 42, 30};
static const char* titles[4] = {"File", "Edit", "Format", "Help"};
static const char* items[4][9] = {
    {"New", "Exit"},
    {"Undo      Ctrl+Z", "-", "Cut       Ctrl+X", "Copy    Ctrl+C", "Paste   Ctrl+V", "Delete       Del",
     "-", "Select All  Ctrl+A", "Time/Date   F5"},
    {"Word Wrap"},
    {"About Notepad"}};
static const int count[4] = {2, 9, 1, 1};

static int cw(char c) { char s[2] = {c, 0}; return measure_string(s); }
static int lo(void) { return cur < anchor ? cur : anchor; }
static int hi(void) { return cur > anchor ? cur : anchor; }

static void step(int i, int* l, int* x) {
    if (buf[i] == '\n') { (*l)++; *x = 0; return; }
    *x += cw(buf[i]);
    if (wrap && i + 1 < len && buf[i + 1] != '\n' && *x + cw(buf[i + 1]) > aw - 4) { (*l)++; *x = 0; }
}
static void pos_of(int idx, int* l, int* x) {
    *l = 0; *x = 0;
    for (int i = 0; i < idx; i++) step(i, l, x);
}
static int idx_at(int line, int px) {
    int l = 0, x = 0, prev = 0, best = -1;
    for (int i = 0; i <= len && l <= line; i++) {
        if (l == line) {
            if (best < 0 || (x + prev) / 2 <= px) best = i;
            prev = x;
        }
        if (i < len) step(i, &l, &x);
    }
    return best < 0 ? len : best;
}
static void show_caret(void) {
    int l, x, rows = ah / LH;
    pos_of(cur, &l, &x);
    if (l < top) top = l;
    if (l >= top + rows) top = l - rows + 1;
    if (wrap || x < hs) hs = wrap ? 0 : x;
    else if (x > hs + aw - 6) hs = x - aw + 6;
}
static void snapshot(void) {
    for (int i = 0; i < len; i++) undo[i] = buf[i];
    undo_len = len;
}
/* replace the selection with s[0..n) */
static void replace(const char* s, int n) {
    int a = lo(), b = hi(), tail = len - b;
    if (len - (b - a) + n >= MAX || (a == b && n == 0)) return;
    snapshot();
    if (a + n < b) for (int i = 0; i < tail; i++) buf[a + n + i] = buf[b + i];
    else for (int i = tail - 1; i >= 0; i--) buf[a + n + i] = buf[b + i];
    for (int i = 0; i < n; i++) buf[a + i] = s[i];
    len = a + n + tail;
    cur = anchor = a + n;
}
static void copy(void) {
    if (lo() == hi()) return;
    clip_len = hi() - lo();
    for (int i = 0; i < clip_len; i++) clip[i] = buf[lo() + i];
}
static void do_undo(void) {
    if (undo_len < 0) return;
    int n = undo_len > len ? undo_len : len;
    for (int i = 0; i < n; i++) { char t = buf[i]; buf[i] = undo[i]; undo[i] = t; }
    int t = len; len = undo_len; undo_len = t;
    cur = anchor = len;
}
static void time_date(void) {
    rtc_time_t t;
    rtc_read(&t);
    int v[5] = {t.hour, t.minute, t.day, t.month, t.year % 100};
    char s[] = "00:00 00/00/00";
    for (int i = 0; i < 5; i++) { s[i * 3] = '0' + v[i] / 10; s[i * 3 + 1] = '0' + v[i] % 10; }
    replace(s, 14);
}

void notepad_key(int key) {
    int shift = key & KEY_SHIFT, ctrl = key & KEY_CTRL, k = key & 0xFFF, l, x;
    if (k == 27) { menu = -1; return; }
    menu = -1;
    if (ctrl) {
        if (k == 'a' || k == 'A') { anchor = 0; cur = len; }
        else if (k == 'c' || k == 'C') copy();
        else if (k == 'x' || k == 'X') { copy(); replace("", 0); }
        else if (k == 'v' || k == 'V') replace(clip, clip_len);
        else if (k == 'z' || k == 'Z') do_undo();
    } else if (k >= KEY_LEFT && k <= KEY_END) {
        pos_of(cur, &l, &x);
        if (k == KEY_LEFT && cur > 0) cur--;
        if (k == KEY_RIGHT && cur < len) cur++;
        if (k == KEY_UP && l > 0) cur = idx_at(l - 1, x);
        if (k == KEY_DOWN) cur = idx_at(l + 1, x);
        if (k == KEY_HOME) cur = idx_at(l, 0);
        if (k == KEY_END) cur = idx_at(l, 1000000);
        if (!shift) anchor = cur;
    } else if (k == '\b' || k == KEY_DEL) {
        if (cur == anchor) {
            if (k == '\b' && cur > 0) anchor = cur - 1;
            if (k == KEY_DEL && cur < len) anchor = cur + 1;
        }
        replace("", 0);
    } else if (k == KEY_F5) time_date();
    else if (k == '\t') replace("    ", 4);
    else if (k == '\n' || (k >= 32 && k <= 126)) { char c = (char)k; replace(&c, 1); }
    show_caret();
}

static int run(int m, int i) {
    if (m == 0) {
        if (i == 1) return NP_EXIT;
        snapshot(); len = cur = anchor = top = hs = 0;
    } else if (m == 1) {
        if (i == 0) do_undo();
        if (i == 2) { copy(); replace("", 0); }
        if (i == 3) copy();
        if (i == 4) replace(clip, clip_len);
        if (i == 5) replace("", 0);
        if (i == 7) { anchor = 0; cur = len; }
        if (i == 8) time_date();
        show_caret();
    } else if (m == 2) { wrap = !wrap; top = hs = 0; show_caret(); }
    else return NP_ABOUT;
    return NP_USED;
}
static void mouse_to_cursor(int mx, int my) {
    int line = top + (my >= ay ? (my - ay) / LH : -1);
    cur = idx_at(line < 0 ? 0 : line, mx - ax - 2 + hs);
}
static void set_area(int wx, int wy, int ww, int wh) {
    ax = wx + 6; ay = wy + 42; aw = ww - 28; ah = wh - 48;
}

int notepad_click(int wx, int wy, int ww, int wh, int mx, int my) {
    set_area(wx, wy, ww, wh);
    if (menu >= 0) {
        int m = menu, x = wx + menu_x[m], y = wy + 40;
        if (mx >= x && mx < x + 150 && my >= y && my < y + count[m] * 18 + 6) {
            int i = (my - y - 3) / 18;
            if (i < 0 || i >= count[m] || items[m][i][0] == '-') return NP_USED;
            menu = -1;
            return run(m, i);
        }
    }
    for (int m = 0; m < 4; m++)
        if (my >= wy + 23 && my < wy + 39 && mx >= wx + menu_x[m] && mx < wx + menu_x[m] + menu_w[m]) {
            menu = menu == m ? -1 : m;
            return NP_USED;
        }
    if (menu >= 0) { menu = -1; return NP_USED; }
    if (mx >= ax && mx < ax + aw && my >= ay && my < ay + ah) {
        mouse_to_cursor(mx, my);
        if (!keyboard_shift_down()) anchor = cur;
        dragging = 1;
        return NP_USED;
    }
    if (mx >= ax + aw && mx < ax + aw + 16 && my >= ay && my < ay + ah) {   /* scrollbar */
        int l, x;
        pos_of(len, &l, &x);
        if (my < ay + ah / 2) { if (top > 0) top--; }
        else if (top < l) top++;
        return NP_USED;
    }
    return NP_NONE;
}
void notepad_drag(int mx, int my) { if (dragging) { mouse_to_cursor(mx, my); show_caret(); } }
void notepad_release(void) { dragging = 0; }
void notepad_close_menu(void) { menu = -1; dragging = 0; }

static void arrow_button(int x, int y, int up) {
    draw_3d_box(x, y, 16, 16, 0xD4D0C8, 0);
    for (int i = 0; i < 4; i++) draw_rect(x + 7 - i, y + (up ? 6 + i : 9 - i), 1 + 2 * i, 1, 0x000000);
}

void notepad_draw(int wx, int wy, int ww, int wh, int caret) {
    set_area(wx, wy, ww, wh);
    if (menu >= 0) {
        draw_rect(wx + menu_x[menu], wy + 23, menu_w[menu], 16, 0x0A246A);
        draw_string(wx + menu_x[menu] + 4, wy + 24, titles[menu], 0xFFFFFF);
    }
    int l = 0, x = 0, rows = ah / LH, a = lo(), b = hi();
    for (int i = 0; i <= len; i++) {
        int sx = ax + 2 + x - hs, sy = ay + (l - top) * LH;
        if (l >= top && l < top + rows) {
            if (i < len) {
                int w = buf[i] == '\n' ? 4 : cw(buf[i]);
                if (sx >= ax && sx + w <= ax + aw) {
                    int sel = i >= a && i < b;
                    if (sel) draw_rect(sx, sy, w, LH, 0x0A246A);
                    if (buf[i] != '\n') draw_char(sx, sy, buf[i], sel ? 0xFFFFFF : 0x000000);
                }
            }
            if (i == cur && caret && sx >= ax && sx < ax + aw) draw_rect(sx, sy, 1, LH, 0x000000);
        }
        if (i < len) step(i, &l, &x);
    }
    int bx = ax + aw;
    draw_rect(bx, ay, 16, ah, 0xEAE8E3);
    arrow_button(bx, ay, 1);
    arrow_button(bx, ay + ah - 16, 0);
    int total = l + 1, track = ah - 32;
    if (total > rows && track > 8) {
        int th = track * rows / total;
        if (th < 8) th = 8;
        int t = top > total - rows ? total - rows : top;
        draw_3d_box(bx, ay + 16 + (track - th) * t / (total - rows), 16, th, 0xD4D0C8, 0);
    }
}

void notepad_draw_menu(int wx, int wy) {
    if (menu < 0) return;
    int x = wx + menu_x[menu], y = wy + 40, mx = mouse_x_now(), my = mouse_y_now();
    draw_3d_box(x, y, 150, count[menu] * 18 + 6, 0xD4D0C8, 0);
    for (int i = 0; i < count[menu]; i++) {
        int iy = y + 3 + i * 18;
        const char* s = items[menu][i];
        if (s[0] == '-') { draw_rect(x + 3, iy + 8, 144, 1, 0x808080); draw_rect(x + 3, iy + 9, 144, 1, 0xFFFFFF); continue; }
        int off = (menu == 1 && ((i == 0 && undo_len < 0) || ((i == 2 || i == 3 || i == 5) && lo() == hi()) || (i == 4 && !clip_len)));
        int hov = !off && mx >= x && mx < x + 150 && my >= iy && my < iy + 18;
        if (hov) draw_rect(x + 3, iy, 144, 18, 0x0A246A);
        uint32_t c = off ? 0x808080 : (hov ? 0xFFFFFF : 0x000000);
        if (menu == 2 && wrap) draw_string_bold(x + 8, iy + 2, "v", c);
        draw_string(x + 22, iy + 2, s, c);
    }
}
