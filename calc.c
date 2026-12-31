/* Calculator using the x87 FPU, up to 9 integer and 6 decimal digits */
#include "calc.h"
#include "graphics.h"
#include "rtc.h"
static double value, acc;
static int op, error;
static char entry[20]; /* number being typed; empty = show value */
static int elen;
static char pressed;
static uint32_t pressed_at;
static const char keys[4][5] = {"789/C", "456*<", "123-~", "0 .+="};

void calc_init(void) {
    uint32_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~0xCu; /* clear EM and TS */
    __asm__ volatile("mov %0, %%cr0; fninit" : : "r"(cr0));
}
static void parse(void) {
    double v = 0, div = 1;
    int dot = 0;
    for (int i = 0; i < elen; i++) {
        if (entry[i] == '.') dot = 1;
        else if (entry[i] != '-') { v = v * 10 + (entry[i] - '0'); if (dot) div *= 10; }
    }
    value = (entry[0] == '-' ? -v : v) / div;
}
static void format(double v, char* out) {
    int neg = v < 0;
    if (neg) v = -v;
    int32_t ip = (int32_t)v;
    int32_t fp = (int32_t)((v - ip) * 1000000.0 + 0.5);
    if (fp >= 1000000) { ip++; fp -= 1000000; }
    char t[12];
    int n = 0, o = 0;
    if (neg && (ip || fp)) out[o++] = '-';
    do { t[n++] = '0' + ip % 10; ip /= 10; } while (ip);
    while (n) out[o++] = t[--n];
    if (fp) {
        out[o++] = '.';
        for (int32_t d = 100000; d && fp; d /= 10) { out[o++] = '0' + fp / d; fp %= d; }
    }
    out[o] = 0;
}
static int digits(int after_dot) {
    int n = 0, dot = 0;
    for (int i = 0; i < elen; i++) {
        if (entry[i] == '.') dot = 1;
        else if (entry[i] != '-' && dot == after_dot) n++;
    }
    return n;
}
static int has_dot(void) {
    for (int i = 0; i < elen; i++) if (entry[i] == '.') return 1;
    return 0;
}

void calc_key(int k) {
    if (k == '\n') k = '=';
    if (k == '\b') k = '<';
    if (k == ',') k = '.';
    if (k == 'c' || k == 27) k = 'C';
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 5; i++)
            if (k != ' ' && keys[r][i] == k) { pressed = (char)k; pressed_at = timer_get_ticks(); }
    if (k == 'C') { value = acc = 0; op = error = elen = 0; return; }
    if (error) return;
    if (k >= '0' && k <= '9') {
        if (digits(has_dot()) >= (has_dot() ? 6 : 9)) return;
        if (elen == 1 && entry[0] == '0') elen = 0;
        else if (elen == 2 && entry[0] == '-' && entry[1] == '0') elen = 1;
        entry[elen++] = (char)k;
        parse();
    } else if (k == '.') {
        if (has_dot()) return;
        if (!elen) entry[elen++] = '0';
        else if (elen == 1 && entry[0] == '-') entry[elen++] = '0';
        entry[elen++] = '.';
        parse();
    } else if (k == '<') {
        if (elen) {
            elen--;
            if (elen == 1 && entry[0] == '-') elen = 0;
            parse();
        }
    }
    else if (k == '~') {
        if (elen) {
            if (entry[0] == '-') { for (int i = 1; i < elen; i++) entry[i - 1] = entry[i]; elen--; }
            else { for (int i = elen; i > 0; i--) entry[i] = entry[i - 1]; entry[0] = '-'; elen++; }
            parse();
        } else value = -value;
    } else if (k == '+' || k == '-' || k == '*' || k == '/' || k == '=') {
        if (op && (elen || k == '=')) {
            if (op == '+') value = acc + value;
            if (op == '-') value = acc - value;
            if (op == '*') value = acc * value;
            if (op == '/') { if (value == 0) error = 1; else value = acc / value; }
            if (!(value < 1e9 && value > -1e9)) error = 1;
        }
        acc = value;
        op = k == '=' ? 0 : k;
        elen = 0;
    }
}
int calc_tick(int mouse_down) {
    if (!pressed || mouse_down || timer_get_ticks() - pressed_at < 12) return 0;
    pressed = 0;
    return 1;
}
int calc_click(int wx, int wy, int mx, int my) {
    int dx = mx - wx - 10, dy = my - wy - 58;
    if (dx < 0 || dy < 0 || dx >= 180 || dy >= 120 || dx % 36 >= 32 || dy % 30 >= 26) return 0;
    char k = keys[dy / 30][dx / 36];
    if (k != ' ') calc_key(k);
    return 1;
}
void calc_draw(int wx, int wy) {
    draw_rect(wx + 4, wy + 24, 192, 158, 0xD4D0C8);
    draw_3d_box(wx + 10, wy + 30, 176, 20, 0xFFFFFF, 1);
    char out[24];
    if (elen) { for (int i = 0; i < elen; i++) out[i] = entry[i]; out[elen] = 0; }
    else format(value, out);
    const char* txt = error ? "Error" : out;
    draw_string(wx + 180 - measure_string(txt), wy + 34, txt, 0x000000);
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 5; c++) {
            char k = keys[r][c];
            if (k == ' ') continue;
            char label[3] = {k, 0, 0};
            if (k == '<') label[1] = '-';
            if (k == '~') { label[0] = '+'; label[1] = '-'; }
            int x = wx + 10 + c * 36, y = wy + 58 + r * 30;
            int down = k == pressed;
            draw_3d_box(x, y, 32, 26, 0xD4D0C8, down);
            draw_string(x + 16 - measure_string(label) / 2 + down, y + 7 + down, label, 0x000000);
        }
}
