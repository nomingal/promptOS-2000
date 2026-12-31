#include "notepad.h"
#include "graphics.h"
#include "rtc.h"

#define MAX_TEXT      4096
#define MAX_FILES     6
#define MAX_NAME      32
#define LINE_H        13
#define MENUBAR_H     18
#define STATUSBAR_H   20
#define SCROLLBAR_SZ  16

/* Document & edit buffers (starts completely empty like Windows 2000 Notepad) */
static char buf[MAX_TEXT];
static char clip[MAX_TEXT];
static char undo_buf[MAX_TEXT];
static int len = 0;
static int cur = 0;
static int anchor = 0;
static int clip_len = 0;
static int undo_len = -1;
static int modified = 0;

/* In-memory virtual filesystem for Open / Save / Save As */
typedef struct {
    int used;
    char name[MAX_NAME];
    int len;
    char data[MAX_TEXT];
} np_file_t;

static np_file_t vfiles[MAX_FILES];
static char current_file[MAX_NAME] = "Untitled";
static char title_buf[48] = "Untitled - Notepad";
static int has_saved_name = 0;

/* View & formatting state */
static int wrap = 0;          /* Off by default like Windows 2000 Notepad, toggleable */
static int status_bar = 1;    /* Visible when Word Wrap is off */
static int font_bold = 0;     /* Regular vs Bold font style */
static int top_line = 0;
static int h_scroll = 0;

/* Menu & mouse interaction state */
static int open_menu = -1;    /* 0=File, 1=Edit, 2=Format, 3=View, 4=Help */
static int ctx_menu = 0;      /* Right-click context menu inside text area */
static int ctx_x = 0, ctx_y = 0;
static int drag_mode = 0;     /* 0=none, 1=text select, 2=vscroll thumb, 3=hscroll thumb */
static int scroll_drag_offset = 0;
static uint32_t last_click_tick = 0;
static int last_click_pos = -1;
static int pending_exit = 0;
static char status_msg[48] = "";
static uint32_t status_msg_until = 0;

/* Cached client area geometry */
static int ax = 0, ay = 0, aw = 400, ah = 190;
static int last_wx = 240, last_wy = 220, last_ww = 450, last_wh = 260;

/* Modal dialogs */
enum {
    DLG_NONE = 0,
    DLG_FIND,
    DLG_REPLACE,
    DLG_GOTO,
    DLG_FONT,
    DLG_OPEN,
    DLG_SAVEAS,
    DLG_PAGESETUP,
    DLG_PRINT,
    DLG_CONFIRM_SAVE,
    DLG_ABOUT,
    DLG_HELP,
    DLG_ALERT
};

static int active_dlg = DLG_NONE;
static int dlg_after_save = 0; /* 1 = New, 2 = Exit, 3 = Open */
static int dlg_focus = 0;
static char find_str[64] = "";
static char repl_str[64] = "";
static char goto_str[16] = "1";
static char name_str[MAX_NAME] = "Untitled.txt";
static char alert_msg[80] = "";
static int match_case = 0;
static int find_down = 1;
static int open_sel_idx = 0;
static int page_landscape = 0;
static char page_header[24] = "&f";
static char page_footer[24] = "Page &p";
static int font_tmp_bold = 0;

/* Top-level Menu Bar definition (authentic Windows 2000 Notepad) */
static const int menu_x[5] = { 5, 33, 63, 107, 141 };
static const int menu_w[5] = { 28, 30, 44, 34, 32 };
static const char* menu_titles[5] = { "File", "Edit", "Format", "View", "Help" };
static const int menu_underline[5] = { 0, 0, 1, 0, 0 }; /* F, E, o, V, H */
static const int menu_popup_w[5] = { 148, 168, 124, 124, 130 };

typedef struct {
    const char* label;
    const char* shortcut;
    int underline_idx;
} menu_item_t;

static const menu_item_t menu_items[5][14] = {
    { /* File (9 items) */
        { "New",           "Ctrl+N", 0 },
        { "Open...",       "Ctrl+O", 0 },
        { "Save",          "Ctrl+S", 0 },
        { "Save As...",    "",       5 },
        { "-",             "",      -1 },
        { "Page Setup...", "",       8 },
        { "Print...",      "Ctrl+P", 0 },
        { "-",             "",      -1 },
        { "Exit",          "",       1 }
    },
    { /* Edit (14 items) */
        { "Undo",          "Ctrl+Z", 0 },
        { "-",             "",      -1 },
        { "Cut",           "Ctrl+X", 2 },
        { "Copy",          "Ctrl+C", 0 },
        { "Paste",         "Ctrl+V", 0 },
        { "Delete",        "Del",    2 },
        { "-",             "",      -1 },
        { "Find...",       "Ctrl+F", 0 },
        { "Find Next",     "F3",     5 },
        { "Replace...",    "Ctrl+H", 0 },
        { "Go To...",      "Ctrl+G", 0 },
        { "-",             "",      -1 },
        { "Select All",    "Ctrl+A", 7 },
        { "Time/Date",     "F5",     5 }
    },
    { /* Format (2 items) */
        { "Word Wrap",     "",       0 },
        { "Font...",       "",       0 }
    },
    { /* View (1 item) */
        { "Status Bar",    "",       0 }
    },
    { /* Help (3 items) */
        { "Help Topics",   "",       0 },
        { "-",             "",      -1 },
        { "About Notepad", "",       0 }
    }
};
static const int menu_counts[5] = { 9, 14, 2, 1, 3 };

/* Context menu items (right-click inside edit area) */
static const menu_item_t ctx_items[8] = {
    { "Undo",       "", 0 },
    { "-",          "", -1 },
    { "Cut",        "", 2 },
    { "Copy",       "", 0 },
    { "Paste",      "", 0 },
    { "Delete",     "", 2 },
    { "-",          "", -1 },
    { "Select All", "", 7 }
};

/* Freestanding string & integer helpers */
static int np_strlen(const char* s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void np_strcpy(char* dst, const char* src, int max_len) {
    int i = 0;
    if (max_len <= 0) return;
    while (src[i] && i < max_len - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int np_strcmp(const char* a, const char* b) {
    int i = 0;
    while (a[i] && b[i] && a[i] == b[i]) i++;
    return (unsigned char)a[i] - (unsigned char)b[i];
}

static void np_int_to_str(int v, char* out) {
    if (v <= 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    char tmp[16];
    int n = 0;
    while (v > 0 && n < 15) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

static int np_str_to_int(const char* s) {
    int v = 0, i = 0;
    while (s[i] >= '0' && s[i] <= '9') {
        v = v * 10 + (s[i] - '0');
        i++;
    }
    return v;
}

static char np_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static void update_title(void) {
    int i = 0;
    while (current_file[i] && i < 32) {
        title_buf[i] = current_file[i];
        i++;
    }
    const char* suffix = " - Notepad";
    int j = 0;
    while (suffix[j] && i < 47) {
        title_buf[i++] = suffix[j++];
    }
    title_buf[i] = '\0';
}

const char* notepad_window_title(void) {
    return title_buf;
}

static void set_status_flash(const char* msg) {
    np_strcpy(status_msg, msg, sizeof(status_msg));
    status_msg_until = timer_get_ticks() + 250;
}

/* Text measurement & layout helpers */
static int space_w(void) {
    return measure_string(" ");
}

static int glyph_w(char c) {
    if (c == '\t') return space_w() * 8;
    char s[2] = { c, 0 };
    int w = measure_string(s);
    return font_bold ? w + 1 : w;
}

static int measure_text_run(const char* s) {
    int w = 0;
    for (int i = 0; s[i]; i++) w += glyph_w(s[i]);
    return w;
}

static void draw_text_run(int x, int y, const char* s, uint32_t color) {
    int cx = x;
    for (int i = 0; s[i]; i++) {
        if (font_bold) cx += draw_char_bold(cx, y, s[i], color);
        else cx += draw_char(cx, y, s[i], color);
    }
}

static int lo(void) { return cur < anchor ? cur : anchor; }
static int hi(void) { return cur > anchor ? cur : anchor; }

static int char_advance(int idx, int x) {
    char c = buf[idx];
    if (c == '\t') {
        int tab_px = space_w() * 8;
        if (tab_px <= 0) tab_px = 24;
        int rem = x % tab_px;
        return tab_px - rem;
    }
    return glyph_w(c);
}

static void step(int i, int* l, int* x) {
    if (buf[i] == '\n') {
        (*l)++;
        *x = 0;
        return;
    }
    int adv = char_advance(i, *x);
    *x += adv;
    if (wrap && i + 1 < len && buf[i + 1] != '\n') {
        int next_adv = char_advance(i + 1, *x);
        if (*x + next_adv > aw - 6) {
            (*l)++;
            *x = 0;
        }
    }
}

static void pos_of(int idx, int* l, int* x) {
    *l = 0;
    *x = 0;
    if (idx > len) idx = len;
    for (int i = 0; i < idx; i++) step(i, l, x);
}

static int total_lines(void) {
    int l = 0, x = 0;
    for (int i = 0; i < len; i++) step(i, &l, &x);
    return l + 1;
}

static int max_line_width(void) {
    int l = 0, x = 0, max_w = 0;
    for (int i = 0; i < len; i++) {
        step(i, &l, &x);
        if (x > max_w) max_w = x;
    }
    return max_w;
}

static int idx_at(int line, int px) {
    int l = 0, x = 0, prev = 0, best = -1;
    if (px < 0) px = 0;
    for (int i = 0; i <= len && l <= line; i++) {
        if (l == line) {
            if (best < 0 || (x + prev) / 2 <= px) best = i;
            prev = x;
        }
        if (i < len) step(i, &l, &x);
    }
    return best < 0 ? len : best;
}

static void logical_ln_col(int idx, int* out_ln, int* out_col) {
    int ln = 1, col = 1;
    for (int i = 0; i < idx && i < len; i++) {
        if (buf[i] == '\n') {
            ln++;
            col = 1;
        } else if (buf[i] == '\t') {
            col += 8 - ((col - 1) % 8);
        } else {
            col++;
        }
    }
    *out_ln = ln;
    *out_col = col;
}

static void show_caret(void) {
    int l, x;
    int rows = ah / LINE_H;
    if (rows < 1) rows = 1;
    pos_of(cur, &l, &x);
    if (l < top_line) top_line = l;
    if (l >= top_line + rows) top_line = l - rows + 1;
    if (top_line < 0) top_line = 0;
    if (wrap) {
        h_scroll = 0;
    } else {
        if (x < h_scroll) h_scroll = x;
        else if (x > h_scroll + aw - 8) h_scroll = x - aw + 8;
        if (h_scroll < 0) h_scroll = 0;
    }
}

static void snapshot(void) {
    for (int i = 0; i < len; i++) undo_buf[i] = buf[i];
    undo_len = len;
}

static void replace_range(const char* s, int n) {
    int a = lo(), b = hi(), tail = len - b;
    if (len - (b - a) + n >= MAX_TEXT || (a == b && n == 0)) return;
    snapshot();
    if (a + n < b) {
        for (int i = 0; i < tail; i++) buf[a + n + i] = buf[b + i];
    } else {
        for (int i = tail - 1; i >= 0; i--) buf[a + n + i] = buf[b + i];
    }
    for (int i = 0; i < n; i++) buf[a + i] = s[i];
    len = a + n + tail;
    buf[len] = '\0';
    cur = anchor = a + n;
    modified = 1;
}

static void copy_sel(void) {
    if (lo() == hi()) return;
    clip_len = hi() - lo();
    for (int i = 0; i < clip_len; i++) clip[i] = buf[lo() + i];
    clip[clip_len] = '\0';
}

static void do_undo(void) {
    if (undo_len < 0) return;
    int n = undo_len > len ? undo_len : len;
    for (int i = 0; i < n; i++) {
        char t = buf[i];
        buf[i] = undo_buf[i];
        undo_buf[i] = t;
    }
    int t = len;
    len = undo_len;
    undo_len = t;
    buf[len] = '\0';
    if (cur > len) cur = len;
    anchor = cur;
    modified = 1;
}

static void insert_time_date(void) {
    rtc_time_t t;
    rtc_read(&t);
    char s[17];
    s[0] = (char)('0' + (t.hour / 10) % 10);
    s[1] = (char)('0' + t.hour % 10);
    s[2] = ':';
    s[3] = (char)('0' + (t.minute / 10) % 10);
    s[4] = (char)('0' + t.minute % 10);
    s[5] = ' ';
    s[6] = (char)('0' + (t.day / 10) % 10);
    s[7] = (char)('0' + t.day % 10);
    s[8] = '/';
    s[9] = (char)('0' + (t.month / 10) % 10);
    s[10] = (char)('0' + t.month % 10);
    s[11] = '/';
    int yr = t.year;
    s[12] = (char)('0' + (yr / 1000) % 10);
    s[13] = (char)('0' + (yr / 100) % 10);
    s[14] = (char)('0' + (yr / 10) % 10);
    s[15] = (char)('0' + yr % 10);
    s[16] = '\0';
    replace_range(s, 16);
}

/* Word boundary helpers for double-click and Ctrl+Left / Ctrl+Right */
static int is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void select_word_at(int pos) {
    if (len == 0) return;
    if (pos >= len) pos = len - 1;
    int a = pos, b = pos;
    if (is_word_char(buf[pos])) {
        while (a > 0 && is_word_char(buf[a - 1])) a--;
        while (b < len && is_word_char(buf[b])) b++;
    } else {
        b = pos + 1;
    }
    anchor = a;
    cur = b;
}

/* Virtual file save/load helpers */
static void do_new_doc(void) {
    snapshot();
    len = 0;
    buf[0] = '\0';
    cur = anchor = top_line = h_scroll = 0;
    modified = 0;
    has_saved_name = 0;
    np_strcpy(current_file, "Untitled", MAX_NAME);
    update_title();
}

static void save_to_vfile(const char* fname) {
    int slot = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (vfiles[i].used && np_strcmp(vfiles[i].name, fname) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < MAX_FILES; i++) {
            if (!vfiles[i].used) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) slot = 0;
    vfiles[slot].used = 1;
    np_strcpy(vfiles[slot].name, fname, MAX_NAME);
    vfiles[slot].len = len;
    for (int i = 0; i < len; i++) vfiles[slot].data[i] = buf[i];
    vfiles[slot].data[len] = '\0';

    np_strcpy(current_file, fname, MAX_NAME);
    has_saved_name = 1;
    modified = 0;
    update_title();
    set_status_flash("File saved.");
}

static int load_from_vfile(const char* fname) {
    for (int i = 0; i < MAX_FILES; i++) {
        if (vfiles[i].used && np_strcmp(vfiles[i].name, fname) == 0) {
            snapshot();
            len = vfiles[i].len;
            for (int j = 0; j < len; j++) buf[j] = vfiles[i].data[j];
            buf[len] = '\0';
            cur = anchor = top_line = h_scroll = 0;
            modified = 0;
            has_saved_name = 1;
            np_strcpy(current_file, vfiles[i].name, MAX_NAME);
            update_title();
            return 1;
        }
    }
    return 0;
}

static void trigger_save(void) {
    if (has_saved_name) {
        save_to_vfile(current_file);
        if (dlg_after_save == 1) { dlg_after_save = 0; do_new_doc(); }
        else if (dlg_after_save == 2) { dlg_after_save = 0; pending_exit = 1; }
        else if (dlg_after_save == 3) { dlg_after_save = 0; active_dlg = DLG_OPEN; dlg_focus = 0; }
    } else {
        np_strcpy(name_str, "Untitled.txt", MAX_NAME);
        active_dlg = DLG_SAVEAS;
        dlg_focus = 0;
    }
}

/* Search & Replace engine */
static int match_at(int pos, const char* pat, int plen) {
    if (pos < 0 || pos + plen > len) return 0;
    for (int i = 0; i < plen; i++) {
        char a = buf[pos + i];
        char b = pat[i];
        if (!match_case) {
            a = np_lower(a);
            b = np_lower(b);
        }
        if (a != b) return 0;
    }
    return 1;
}

static int do_find_next(int show_alert_if_missing) {
    int plen = np_strlen(find_str);
    if (plen == 0) {
        active_dlg = DLG_FIND;
        dlg_focus = 0;
        return 0;
    }
    if (find_down) {
        int start = hi();
        for (int i = start; i <= len - plen; i++) {
            if (match_at(i, find_str, plen)) {
                anchor = i;
                cur = i + plen;
                show_caret();
                return 1;
            }
        }
    } else {
        int start = lo() - 1;
        if (start > len - plen) start = len - plen;
        for (int i = start; i >= 0; i--) {
            if (match_at(i, find_str, plen)) {
                anchor = i;
                cur = i + plen;
                show_caret();
                return 1;
            }
        }
    }
    if (show_alert_if_missing) {
        np_strcpy(alert_msg, "Cannot find \"", sizeof(alert_msg));
        int p = np_strlen(alert_msg);
        for (int i = 0; find_str[i] && p < 74; i++) alert_msg[p++] = find_str[i];
        alert_msg[p++] = '"';
        alert_msg[p] = '\0';
        active_dlg = DLG_ALERT;
    }
    return 0;
}

static void do_replace_one(void) {
    int plen = np_strlen(find_str);
    int rlen = np_strlen(repl_str);
    if (plen == 0) return;
    if (hi() - lo() == plen && match_at(lo(), find_str, plen)) {
        replace_range(repl_str, rlen);
    }
    do_find_next(1);
}

static void do_replace_all(void) {
    int plen = np_strlen(find_str);
    int rlen = np_strlen(repl_str);
    if (plen == 0) return;
    int pos = 0, count = 0;
    while (pos <= len - plen) {
        if (match_at(pos, find_str, plen)) {
            anchor = pos;
            cur = pos + plen;
            replace_range(repl_str, rlen);
            pos += rlen;
            count++;
        } else {
            pos++;
        }
    }
    if (count == 0) {
        do_find_next(1);
    } else {
        char msg[40];
        np_int_to_str(count, msg);
        int p = np_strlen(msg);
        np_strcpy(msg + p, " occurrence(s) replaced.", sizeof(msg) - p);
        set_status_flash(msg);
    }
}

static void do_goto_line(int target_ln) {
    if (target_ln < 1) target_ln = 1;
    int ln = 1, i = 0;
    while (i < len && ln < target_ln) {
        if (buf[i] == '\n') ln++;
        i++;
    }
    cur = anchor = i;
    show_caret();
}

/* Geometry calculation */
static int show_status_bar(void) {
    return status_bar && !wrap;
}

static int show_h_scrollbar(void) {
    return !wrap;
}

static void compute_area(int wx, int wy, int ww, int wh) {
    last_wx = wx;
    last_wy = wy;
    last_ww = ww;
    last_wh = wh;
    int sb_h = show_status_bar() ? (STATUSBAR_H + 2) : 0;
    int hs_h = show_h_scrollbar() ? SCROLLBAR_SZ : 0;
    ax = wx + 6;
    ay = wy + 42;
    aw = ww - 12 - SCROLLBAR_SZ;
    ah = wh - 46 - sb_h - hs_h;
    if (aw < 20) aw = 20;
    if (ah < LINE_H) ah = LINE_H;
}

/* Public close / exit lifecycle hooks */
int notepad_request_close(void) {
    open_menu = -1;
    ctx_menu = 0;
    if (!modified) return 1;
    dlg_after_save = 2;
    active_dlg = DLG_CONFIRM_SAVE;
    dlg_focus = 0;
    return 0;
}

int notepad_poll_exit(void) {
    if (pending_exit) {
        pending_exit = 0;
        return 1;
    }
    return 0;
}

/* New blank document, asking to save first if there are unsaved changes */
void notepad_new(void) {
    open_menu = -1;
    ctx_menu = 0;
    if (modified) {
        dlg_after_save = 1;
        active_dlg = DLG_CONFIRM_SAVE;
        dlg_focus = 0;
    } else {
        active_dlg = DLG_NONE;
        dlg_after_save = 0;
        do_new_doc();
    }
}

/* Execute menu command */
static int run_menu_cmd(int m, int i) {
    if (m == 0) { /* File */
        if (i == 0) { /* New */
            if (modified) { dlg_after_save = 1; active_dlg = DLG_CONFIRM_SAVE; dlg_focus = 0; }
            else do_new_doc();
        } else if (i == 1) { /* Open */
            if (modified) { dlg_after_save = 3; active_dlg = DLG_CONFIRM_SAVE; dlg_focus = 0; }
            else { active_dlg = DLG_OPEN; dlg_focus = 0; open_sel_idx = 0; }
        } else if (i == 2) { /* Save */
            dlg_after_save = 0;
            trigger_save();
        } else if (i == 3) { /* Save As */
            dlg_after_save = 0;
            np_strcpy(name_str, has_saved_name ? current_file : "Untitled.txt", MAX_NAME);
            active_dlg = DLG_SAVEAS;
            dlg_focus = 0;
        } else if (i == 5) { /* Page Setup */
            active_dlg = DLG_PAGESETUP;
            dlg_focus = 0;
        } else if (i == 6) { /* Print */
            active_dlg = DLG_PRINT;
            dlg_focus = 0;
        } else if (i == 8) { /* Exit */
            if (notepad_request_close()) return NP_EXIT;
        }
    } else if (m == 1) { /* Edit */
        if (i == 0) do_undo();
        else if (i == 2) { copy_sel(); replace_range("", 0); }
        else if (i == 3) copy_sel();
        else if (i == 4) replace_range(clip, clip_len);
        else if (i == 5) replace_range("", 0);
        else if (i == 7) { active_dlg = DLG_FIND; dlg_focus = 0; }
        else if (i == 8) do_find_next(1);
        else if (i == 9) { active_dlg = DLG_REPLACE; dlg_focus = 0; }
        else if (i == 10) {
            int ln, col;
            logical_ln_col(cur, &ln, &col);
            np_int_to_str(ln, goto_str);
            active_dlg = DLG_GOTO;
            dlg_focus = 0;
        }
        else if (i == 12) { anchor = 0; cur = len; }
        else if (i == 13) insert_time_date();
        show_caret();
    } else if (m == 2) { /* Format */
        if (i == 0) {
            wrap = !wrap;
            top_line = 0;
            h_scroll = 0;
            show_caret();
        } else if (i == 1) {
            font_tmp_bold = font_bold;
            active_dlg = DLG_FONT;
            dlg_focus = 0;
        }
    } else if (m == 3) { /* View */
        if (i == 0 && !wrap) {
            status_bar = !status_bar;
        }
    } else if (m == 4) { /* Help */
        if (i == 0) active_dlg = DLG_HELP;
        else if (i == 2) active_dlg = DLG_ABOUT;
    }
    return NP_USED;
}

/* Modal dialog keyboard handler */
static void handle_dialog_key(int key) {
    int k = key & 0xFFF;
    if (k == 27) { /* Esc */
        active_dlg = DLG_NONE;
        dlg_after_save = 0;
        return;
    }
    if (active_dlg == DLG_ALERT || active_dlg == DLG_ABOUT || active_dlg == DLG_HELP) {
        if (k == '\n' || k == ' ') active_dlg = DLG_NONE;
        return;
    }
    if (active_dlg == DLG_CONFIRM_SAVE) {
        if (k == 'y' || k == 'Y' || k == '\n') {
            active_dlg = DLG_NONE;
            trigger_save();
        } else if (k == 'n' || k == 'N') {
            int act = dlg_after_save;
            dlg_after_save = 0;
            active_dlg = DLG_NONE;
            if (act == 1) do_new_doc();
            else if (act == 2) pending_exit = 1;
            else if (act == 3) { active_dlg = DLG_OPEN; dlg_focus = 0; }
        }
        return;
    }
    if (k == '\t') {
        dlg_focus = (dlg_focus + 1) % 3;
        return;
    }
    if (active_dlg == DLG_FIND) {
        int flen = np_strlen(find_str);
        if (k == '\n') {
            do_find_next(1);
        } else if (k == '\b' && flen > 0) {
            find_str[flen - 1] = '\0';
        } else if (k >= 32 && k <= 126 && flen < 60) {
            find_str[flen] = (char)k;
            find_str[flen + 1] = '\0';
        }
        return;
    }
    if (active_dlg == DLG_REPLACE) {
        char* target = (dlg_focus == 0) ? find_str : repl_str;
        int tlen = np_strlen(target);
        if (k == '\n') {
            do_find_next(1);
        } else if (k == '\b' && tlen > 0) {
            target[tlen - 1] = '\0';
        } else if (k >= 32 && k <= 126 && tlen < 60) {
            target[tlen] = (char)k;
            target[tlen + 1] = '\0';
        }
        return;
    }
    if (active_dlg == DLG_GOTO) {
        int glen = np_strlen(goto_str);
        if (k == '\n') {
            int ln = np_str_to_int(goto_str);
            active_dlg = DLG_NONE;
            do_goto_line(ln);
        } else if (k == '\b' && glen > 0) {
            goto_str[glen - 1] = '\0';
        } else if (k >= '0' && k <= '9' && glen < 8) {
            goto_str[glen] = (char)k;
            goto_str[glen + 1] = '\0';
        }
        return;
    }
    if (active_dlg == DLG_SAVEAS || active_dlg == DLG_OPEN) {
        int nlen = np_strlen(name_str);
        if (k == '\n') {
            if (active_dlg == DLG_SAVEAS && nlen > 0) {
                int act = dlg_after_save;
                dlg_after_save = 0;
                active_dlg = DLG_NONE;
                save_to_vfile(name_str);
                if (act == 1) do_new_doc();
                else if (act == 2) pending_exit = 1;
                else if (act == 3) { active_dlg = DLG_OPEN; dlg_focus = 0; }
            } else if (active_dlg == DLG_OPEN && nlen > 0) {
                if (load_from_vfile(name_str)) {
                    active_dlg = DLG_NONE;
                } else {
                    np_strcpy(alert_msg, "File not found.", sizeof(alert_msg));
                    active_dlg = DLG_ALERT;
                }
            }
        } else if (k == '\b' && nlen > 0) {
            name_str[nlen - 1] = '\0';
        } else if (k >= 32 && k <= 126 && nlen < MAX_NAME - 1) {
            name_str[nlen] = (char)k;
            name_str[nlen + 1] = '\0';
        }
        return;
    }
    if (active_dlg == DLG_FONT) {
        if (k == KEY_UP || k == KEY_DOWN) font_tmp_bold = !font_tmp_bold;
        else if (k == '\n') {
            font_bold = font_tmp_bold;
            active_dlg = DLG_NONE;
            show_caret();
        }
        return;
    }
    if (active_dlg == DLG_PAGESETUP) {
        char* target = (dlg_focus == 0) ? page_header : page_footer;
        int tlen = np_strlen(target);
        if (k == '\n') active_dlg = DLG_NONE;
        else if (k == '\b' && tlen > 0) target[tlen - 1] = '\0';
        else if (k >= 32 && k <= 126 && tlen < 20) {
            target[tlen] = (char)k;
            target[tlen + 1] = '\0';
        }
        return;
    }
    if (active_dlg == DLG_PRINT) {
        if (k == '\n') {
            active_dlg = DLG_NONE;
            set_status_flash("Document sent to printer.");
        }
        return;
    }
}

/* Main keyboard entry point */
void notepad_key(int key) {
    int shift = key & KEY_SHIFT;
    int ctrl = key & KEY_CTRL;
    int k = key & 0xFFF;
    int l, x;

    if (active_dlg != DLG_NONE) {
        handle_dialog_key(key);
        return;
    }

    if (k == 27) {
        open_menu = -1;
        ctx_menu = 0;
        return;
    }

    if (open_menu >= 0) {
        if (k == KEY_LEFT) {
            open_menu = (open_menu + 4) % 5;
            return;
        }
        if (k == KEY_RIGHT) {
            open_menu = (open_menu + 1) % 5;
            return;
        }
        open_menu = -1;
    }
    ctx_menu = 0;

    if (ctrl) {
        if (k == 'n' || k == 'N') { run_menu_cmd(0, 0); return; }
        if (k == 'o' || k == 'O') { run_menu_cmd(0, 1); return; }
        if (k == 's' || k == 'S') { run_menu_cmd(0, 2); return; }
        if (k == 'p' || k == 'P') { run_menu_cmd(0, 6); return; }
        if (k == 'f' || k == 'F') { run_menu_cmd(1, 7); return; }
        if (k == 'h' || k == 'H') { run_menu_cmd(1, 9); return; }
        if (k == 'g' || k == 'G') { run_menu_cmd(1, 10); return; }
        if (k == 'a' || k == 'A') { anchor = 0; cur = len; show_caret(); return; }
        if (k == 'c' || k == 'C') { copy_sel(); return; }
        if (k == 'x' || k == 'X') { copy_sel(); replace_range("", 0); show_caret(); return; }
        if (k == 'v' || k == 'V') { replace_range(clip, clip_len); show_caret(); return; }
        if (k == 'z' || k == 'Z') { do_undo(); show_caret(); return; }
        if (k == KEY_HOME) { cur = 0; if (!shift) anchor = cur; show_caret(); return; }
        if (k == KEY_END) { cur = len; if (!shift) anchor = cur; show_caret(); return; }
        if (k == KEY_LEFT) {
            while (cur > 0 && !is_word_char(buf[cur - 1])) cur--;
            while (cur > 0 && is_word_char(buf[cur - 1])) cur--;
            if (!shift) anchor = cur;
            show_caret();
            return;
        }
        if (k == KEY_RIGHT) {
            while (cur < len && is_word_char(buf[cur])) cur++;
            while (cur < len && !is_word_char(buf[cur])) cur++;
            if (!shift) anchor = cur;
            show_caret();
            return;
        }
    }

    if (k >= KEY_LEFT && k <= KEY_END) {
        pos_of(cur, &l, &x);
        if (k == KEY_LEFT && cur > 0) cur--;
        else if (k == KEY_RIGHT && cur < len) cur++;
        else if (k == KEY_UP && l > 0) cur = idx_at(l - 1, x);
        else if (k == KEY_DOWN) cur = idx_at(l + 1, x);
        else if (k == KEY_HOME) cur = idx_at(l, 0);
        else if (k == KEY_END) cur = idx_at(l, 1000000);
        if (!shift) anchor = cur;
    } else if (k == '\b' || k == KEY_DEL) {
        if (cur == anchor) {
            if (k == '\b' && cur > 0) anchor = cur - 1;
            if (k == KEY_DEL && cur < len) anchor = cur + 1;
        }
        replace_range("", 0);
    } else if (k == KEY_F5) {
        insert_time_date();
    } else if (k == '\t') {
        char tab_c = '\t';
        replace_range(&tab_c, 1);
    } else if (k == '\n' || (k >= 32 && k <= 126)) {
        char c = (char)k;
        replace_range(&c, 1);
    }
    show_caret();
}

static void mouse_to_cursor(int mx, int my) {
    int line = top_line + (my >= ay ? (my - ay) / LINE_H : -1);
    cur = idx_at(line < 0 ? 0 : line, mx - ax - 2 + h_scroll);
}

static int item_disabled(int m, int i) {
    if (m == 1) {
        if (i == 0 && undo_len < 0) return 1;
        if ((i == 2 || i == 3 || i == 5) && lo() == hi()) return 1;
        if (i == 4 && clip_len == 0) return 1;
    } else if (m == 3 && i == 0 && wrap) {
        return 1;
    }
    return 0;
}

static int ctx_item_disabled(int i) {
    if (i == 0 && undo_len < 0) return 1;
    if ((i == 2 || i == 3 || i == 5) && lo() == hi()) return 1;
    if (i == 4 && clip_len == 0) return 1;
    return 0;
}

/* Modal dialog drawing & click handling */
static void get_dialog_rect(int wx, int wy, int ww, int wh, int* dx, int* dy, int* dw, int* dh) {
    *dw = 270;
    *dh = 126;
    if (active_dlg == DLG_REPLACE) { *dw = 286; *dh = 148; }
    else if (active_dlg == DLG_FONT) { *dw = 266; *dh = 152; }
    else if (active_dlg == DLG_OPEN || active_dlg == DLG_SAVEAS) { *dw = 276; *dh = 156; }
    else if (active_dlg == DLG_PAGESETUP) { *dw = 276; *dh = 146; }
    else if (active_dlg == DLG_HELP) { *dw = 290; *dh = 156; }
    else if (active_dlg == DLG_ABOUT) { *dw = 276; *dh = 142; }
    else if (active_dlg == DLG_CONFIRM_SAVE) { *dw = 278; *dh = 108; }
    else if (active_dlg == DLG_ALERT) { *dw = 250; *dh = 96; }
    *dx = wx + (ww - *dw) / 2;
    *dy = wy + (wh - *dh) / 2;
    if (*dx < 4) *dx = 4;
    if (*dy < 4) *dy = 4;
}

static int pt_in(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static int handle_dialog_click(int wx, int wy, int ww, int wh, int mx, int my) {
    int dx, dy, dw, dh;
    get_dialog_rect(wx, wy, ww, wh, &dx, &dy, &dw, &dh);
    if (!pt_in(mx, my, dx, dy, dw, dh)) return 1; /* modal block */

    /* Titlebar [X] close button */
    if (pt_in(mx, my, dx + dw - 21, dy + 5, 16, 14)) {
        active_dlg = DLG_NONE;
        dlg_after_save = 0;
        return 1;
    }

    if (active_dlg == DLG_FIND) {
        if (pt_in(mx, my, dx + 68, dy + 30, 122, 19)) dlg_focus = 0;
        else if (pt_in(mx, my, dx + 10, dy + 62, 86, 16)) match_case = !match_case;
        else if (pt_in(mx, my, dx + 108, dy + 62, 38, 16)) find_down = 0;
        else if (pt_in(mx, my, dx + 148, dy + 62, 46, 16)) find_down = 1;
        else if (pt_in(mx, my, dx + dw - 74, dy + 28, 64, 21)) do_find_next(1);
        else if (pt_in(mx, my, dx + dw - 74, dy + 54, 64, 21)) active_dlg = DLG_NONE;
        return 1;
    }

    if (active_dlg == DLG_REPLACE) {
        if (pt_in(mx, my, dx + 78, dy + 28, 124, 19)) dlg_focus = 0;
        else if (pt_in(mx, my, dx + 78, dy + 52, 124, 19)) dlg_focus = 1;
        else if (pt_in(mx, my, dx + 10, dy + 80, 92, 16)) match_case = !match_case;
        else if (pt_in(mx, my, dx + dw - 76, dy + 28, 66, 20)) do_find_next(1);
        else if (pt_in(mx, my, dx + dw - 76, dy + 52, 66, 20)) do_replace_one();
        else if (pt_in(mx, my, dx + dw - 76, dy + 76, 66, 20)) do_replace_all();
        else if (pt_in(mx, my, dx + dw - 76, dy + 100, 66, 20)) active_dlg = DLG_NONE;
        return 1;
    }

    if (active_dlg == DLG_GOTO) {
        if (pt_in(mx, my, dx + 14, dy + 48, dw - 28, 20)) dlg_focus = 0;
        else if (pt_in(mx, my, dx + dw - 144, dy + dh - 30, 62, 21)) {
            int ln = np_str_to_int(goto_str);
            active_dlg = DLG_NONE;
            do_goto_line(ln);
        } else if (pt_in(mx, my, dx + dw - 74, dy + dh - 30, 62, 21)) {
            active_dlg = DLG_NONE;
        }
        return 1;
    }

    if (active_dlg == DLG_FONT) {
        if (pt_in(mx, my, dx + 12, dy + 42, 114, 18)) font_tmp_bold = 0;
        else if (pt_in(mx, my, dx + 12, dy + 60, 114, 18)) font_tmp_bold = 1;
        else if (pt_in(mx, my, dx + dw - 144, dy + dh - 30, 62, 21)) {
            font_bold = font_tmp_bold;
            active_dlg = DLG_NONE;
            show_caret();
        } else if (pt_in(mx, my, dx + dw - 74, dy + dh - 30, 62, 21)) {
            active_dlg = DLG_NONE;
        }
        return 1;
    }

    if (active_dlg == DLG_OPEN || active_dlg == DLG_SAVEAS) {
        /* Click on saved file list */
        int row = 0;
        for (int i = 0; i < MAX_FILES; i++) {
            if (!vfiles[i].used) continue;
            if (pt_in(mx, my, dx + 14, dy + 32 + row * 15, dw - 28, 15)) {
                open_sel_idx = i;
                np_strcpy(name_str, vfiles[i].name, MAX_NAME);
            }
            row++;
        }
        if (pt_in(mx, my, dx + dw - 144, dy + dh - 30, 62, 21)) {
            if (active_dlg == DLG_SAVEAS && np_strlen(name_str) > 0) {
                int act = dlg_after_save;
                dlg_after_save = 0;
                active_dlg = DLG_NONE;
                save_to_vfile(name_str);
                if (act == 1) do_new_doc();
                else if (act == 2) pending_exit = 1;
                else if (act == 3) { active_dlg = DLG_OPEN; dlg_focus = 0; }
            } else if (active_dlg == DLG_OPEN && np_strlen(name_str) > 0) {
                if (load_from_vfile(name_str)) active_dlg = DLG_NONE;
                else {
                    np_strcpy(alert_msg, "File not found.", sizeof(alert_msg));
                    active_dlg = DLG_ALERT;
                }
            }
        } else if (pt_in(mx, my, dx + dw - 74, dy + dh - 30, 62, 21)) {
            active_dlg = DLG_NONE;
            dlg_after_save = 0;
        }
        return 1;
    }

    if (active_dlg == DLG_PAGESETUP) {
        if (pt_in(mx, my, dx + 16, dy + 44, 72, 16)) page_landscape = 0;
        else if (pt_in(mx, my, dx + 96, dy + 44, 82, 16)) page_landscape = 1;
        else if (pt_in(mx, my, dx + 68, dy + 68, 190, 18)) dlg_focus = 0;
        else if (pt_in(mx, my, dx + 68, dy + 90, 190, 18)) dlg_focus = 1;
        else if (pt_in(mx, my, dx + dw - 144, dy + dh - 30, 62, 21)) active_dlg = DLG_NONE;
        else if (pt_in(mx, my, dx + dw - 74, dy + dh - 30, 62, 21)) active_dlg = DLG_NONE;
        return 1;
    }

    if (active_dlg == DLG_PRINT) {
        if (pt_in(mx, my, dx + dw - 144, dy + dh - 30, 62, 21)) {
            active_dlg = DLG_NONE;
            set_status_flash("Document sent to printer.");
        } else if (pt_in(mx, my, dx + dw - 74, dy + dh - 30, 62, 21)) {
            active_dlg = DLG_NONE;
        }
        return 1;
    }

    if (active_dlg == DLG_CONFIRM_SAVE) {
        if (pt_in(mx, my, dx + 26, dy + dh - 30, 68, 21)) { /* Yes */
            active_dlg = DLG_NONE;
            trigger_save();
        } else if (pt_in(mx, my, dx + 104, dy + dh - 30, 68, 21)) { /* No */
            int act = dlg_after_save;
            dlg_after_save = 0;
            active_dlg = DLG_NONE;
            if (act == 1) do_new_doc();
            else if (act == 2) pending_exit = 1;
            else if (act == 3) { active_dlg = DLG_OPEN; dlg_focus = 0; }
        } else if (pt_in(mx, my, dx + 182, dy + dh - 30, 68, 21)) { /* Cancel */
            active_dlg = DLG_NONE;
            dlg_after_save = 0;
        }
        return 1;
    }

    if (active_dlg == DLG_ALERT || active_dlg == DLG_ABOUT || active_dlg == DLG_HELP) {
        if (pt_in(mx, my, dx + (dw - 72) / 2, dy + dh - 30, 72, 21)) {
            active_dlg = DLG_NONE;
        }
        return 1;
    }

    return 1;
}

/* Left click inside Notepad */
int notepad_click(int wx, int wy, int ww, int wh, int mx, int my) {
    compute_area(wx, wy, ww, wh);

    if (active_dlg != DLG_NONE) {
        return handle_dialog_click(wx, wy, ww, wh, mx, my) ? NP_USED : NP_NONE;
    }

    /* Check open context menu first */
    if (ctx_menu) {
        int cw = 114, ch = 8 * 18 + 6;
        if (mx >= ctx_x && mx < ctx_x + cw && my >= ctx_y && my < ctx_y + ch) {
            int i = (my - ctx_y - 3) / 18;
            ctx_menu = 0;
            if (i >= 0 && i < 8 && ctx_items[i].label[0] != '-' && !ctx_item_disabled(i)) {
                if (i == 0) do_undo();
                else if (i == 2) { copy_sel(); replace_range("", 0); }
                else if (i == 3) copy_sel();
                else if (i == 4) replace_range(clip, clip_len);
                else if (i == 5) replace_range("", 0);
                else if (i == 7) { anchor = 0; cur = len; }
                show_caret();
            }
            return NP_USED;
        }
        ctx_menu = 0;
    }

    /* Check open dropdown menu */
    if (open_menu >= 0) {
        int m = open_menu;
        int x = wx + menu_x[m];
        int y = wy + 40;
        int pw = menu_popup_w[m];
        int ph = menu_counts[m] * 18 + 6;
        if (mx >= x && mx < x + pw && my >= y && my < y + ph) {
            int i = (my - y - 3) / 18;
            if (i < 0 || i >= menu_counts[m] || menu_items[m][i].label[0] == '-' || item_disabled(m, i)) {
                return NP_USED;
            }
            open_menu = -1;
            return run_menu_cmd(m, i);
        }
    }

    /* Check top-level menu bar */
    for (int m = 0; m < 5; m++) {
        if (my >= wy + 22 && my < wy + 40 && mx >= wx + menu_x[m] && mx < wx + menu_x[m] + menu_w[m]) {
            open_menu = (open_menu == m) ? -1 : m;
            return NP_USED;
        }
    }

    if (open_menu >= 0) {
        open_menu = -1;
        return NP_USED;
    }

    /* Text editing area */
    if (mx >= ax && mx < ax + aw && my >= ay && my < ay + ah) {
        mouse_to_cursor(mx, my);
        uint32_t now_tick = timer_get_ticks();
        if (cur == last_click_pos && (now_tick - last_click_tick) < 40 && !keyboard_shift_down()) {
            select_word_at(cur);
            last_click_pos = -1;
        } else {
            if (!keyboard_shift_down()) anchor = cur;
            last_click_pos = cur;
            last_click_tick = now_tick;
            drag_mode = 1;
        }
        return NP_USED;
    }

    /* Vertical scrollbar */
    if (mx >= ax + aw && mx < ax + aw + SCROLLBAR_SZ && my >= ay && my < ay + ah) {
        int tot = total_lines();
        int rows = ah / LINE_H;
        if (rows < 1) rows = 1;
        if (my < ay + 16) {
            if (top_line > 0) top_line--;
        } else if (my >= ay + ah - 16) {
            if (top_line < tot - rows) top_line++;
        } else if (tot > rows) {
            int track = ah - 32;
            int th = track * rows / tot;
            if (th < 12) th = 12;
            int max_top = tot - rows;
            int thumb_y = ay + 16 + (track - th) * top_line / max_top;
            if (my >= thumb_y && my < thumb_y + th) {
                drag_mode = 2;
                scroll_drag_offset = my - thumb_y;
            } else if (my < thumb_y) {
                top_line -= rows;
                if (top_line < 0) top_line = 0;
            } else {
                top_line += rows;
                if (top_line > max_top) top_line = max_top;
            }
        }
        return NP_USED;
    }

    /* Horizontal scrollbar (when Word Wrap is off) */
    if (show_h_scrollbar() && mx >= ax && mx < ax + aw && my >= ay + ah && my < ay + ah + SCROLLBAR_SZ) {
        int max_w = max_line_width() + 16;
        if (mx < ax + 16) {
            h_scroll -= 16;
            if (h_scroll < 0) h_scroll = 0;
        } else if (mx >= ax + aw - 16) {
            if (max_w > aw && h_scroll < max_w - aw) h_scroll += 16;
        } else if (max_w > aw) {
            int track = aw - 32;
            int tw = track * aw / max_w;
            if (tw < 14) tw = 14;
            int max_hs = max_w - aw;
            int thumb_x = ax + 16 + (track - tw) * h_scroll / max_hs;
            if (mx >= thumb_x && mx < thumb_x + tw) {
                drag_mode = 3;
                scroll_drag_offset = mx - thumb_x;
            } else if (mx < thumb_x) {
                h_scroll -= aw / 2;
                if (h_scroll < 0) h_scroll = 0;
            } else {
                h_scroll += aw / 2;
                if (h_scroll > max_hs) h_scroll = max_hs;
            }
        }
        return NP_USED;
    }

    return NP_NONE;
}

int notepad_right_click(int wx, int wy, int ww, int wh, int mx, int my) {
    compute_area(wx, wy, ww, wh);
    if (active_dlg != DLG_NONE) return 1;
    open_menu = -1;
    if (mx >= ax && mx < ax + aw && my >= ay && my < ay + ah) {
        int cw = 114, ch = 8 * 18 + 6;
        ctx_x = (mx + cw > (int)screen_w - 4) ? (int)screen_w - cw - 4 : mx;
        ctx_y = (my + ch > (int)screen_h - 32) ? (int)screen_h - ch - 32 : my;
        ctx_menu = 1;
        return 1;
    }
    ctx_menu = 0;
    return 0;
}

void notepad_drag(int mx, int my) {
    if (drag_mode == 1) {
        mouse_to_cursor(mx, my);
        show_caret();
    } else if (drag_mode == 2) {
        int tot = total_lines();
        int rows = ah / LINE_H;
        if (rows < 1) rows = 1;
        if (tot > rows) {
            int track = ah - 32;
            int th = track * rows / tot;
            if (th < 12) th = 12;
            int travel = track - th;
            if (travel > 0) {
                int pos = my - scroll_drag_offset - (ay + 16);
                if (pos < 0) pos = 0;
                if (pos > travel) pos = travel;
                top_line = pos * (tot - rows) / travel;
            }
        }
    } else if (drag_mode == 3) {
        int max_w = max_line_width() + 16;
        if (max_w > aw) {
            int track = aw - 32;
            int tw = track * aw / max_w;
            if (tw < 14) tw = 14;
            int travel = track - tw;
            if (travel > 0) {
                int pos = mx - scroll_drag_offset - (ax + 16);
                if (pos < 0) pos = 0;
                if (pos > travel) pos = travel;
                h_scroll = pos * (max_w - aw) / travel;
            }
        }
    }
}

void notepad_release(void) {
    drag_mode = 0;
}

void notepad_close_menu(void) {
    open_menu = -1;
    ctx_menu = 0;
    drag_mode = 0;
}

int notepad_menu_open(void) {
    return open_menu >= 0 || ctx_menu || active_dlg != DLG_NONE;
}

/* Drawing helpers for authentic Windows 2000 look */
static void draw_string_underlined(int x, int y, const char* s, int ul_idx, uint32_t color) {
    int cx = x;
    for (int i = 0; s[i]; i++) {
        int w = draw_char(cx, y, s[i], color);
        if (i == ul_idx) {
            draw_rect(cx, y + 11, w > 1 ? w - 1 : 1, 1, color);
        }
        cx += w;
    }
}

static void draw_checkmark(int x, int y, uint32_t color) {
    draw_rect(x + 0, y + 4, 1, 2, color);
    draw_rect(x + 1, y + 5, 1, 2, color);
    draw_rect(x + 2, y + 6, 1, 2, color);
    draw_rect(x + 3, y + 5, 1, 2, color);
    draw_rect(x + 4, y + 4, 1, 2, color);
    draw_rect(x + 5, y + 3, 1, 2, color);
    draw_rect(x + 6, y + 2, 1, 2, color);
}

static void draw_scroll_arrow(int x, int y, int dir, int disabled) {
    /* dir: 0=up, 1=down, 2=left, 3=right */
    draw_3d_box(x, y, 16, 16, 0xD4D0C8, 0);
    uint32_t col = disabled ? 0x808080 : 0x000000;
    if (dir == 0 || dir == 1) {
        for (int i = 0; i < 4; i++) {
            int ry = dir == 0 ? (y + 6 + i) : (y + 9 - i);
            if (disabled) draw_rect(x + 8 - i, ry + 1, 1 + 2 * i, 1, 0xFFFFFF);
            draw_rect(x + 7 - i, ry, 1 + 2 * i, 1, col);
        }
    } else {
        for (int i = 0; i < 4; i++) {
            int rx = dir == 2 ? (x + 6 + i) : (x + 9 - i);
            if (disabled) draw_rect(rx + 1, y + 8 - i, 1, 1 + 2 * i, 0xFFFFFF);
            draw_rect(rx, y + 7 - i, 1, 1 + 2 * i, col);
        }
    }
}

static void draw_checker_track(int x, int y, int w, int h) {
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            uint32_t col = ((x + c + y + r) & 1) ? 0xFFFFFF : 0xD4D0C8;
            draw_rect(x + c, y + r, 1, 1, col);
        }
    }
}

static void draw_checkbox(int x, int y, int checked, const char* label) {
    draw_3d_box(x, y + 1, 13, 13, 0xFFFFFF, 1);
    if (checked) draw_checkmark(x + 3, y + 3, 0x000000);
    draw_string(x + 18, y + 1, label, 0x000000);
}

static void draw_radio(int x, int y, int selected, const char* label) {
    draw_3d_box(x, y + 2, 12, 12, 0xFFFFFF, 1);
    if (selected) draw_rect(x + 4, y + 6, 4, 4, 0x000000);
    draw_string(x + 16, y + 1, label, 0x000000);
}

static void draw_dialog_btn(int x, int y, int w, int h, const char* label, int is_default) {
    draw_3d_box(x, y, w, h, 0xD4D0C8, 0);
    if (is_default) {
        draw_rect(x, y, w, 1, 0x000000);
        draw_rect(x, y, 1, h, 0x000000);
        draw_rect(x, y + h - 1, w, 1, 0x000000);
        draw_rect(x + w - 1, y, 1, h, 0x000000);
        draw_focus_rect(x + 3, y + 3, w - 6, h - 6, 0x000000);
    }
    int tw = measure_string(label);
    draw_string(x + (w - tw) / 2, y + 4, label, 0x000000);
}

static void draw_modal_dialog(int wx, int wy, int ww, int wh) {
    if (active_dlg == DLG_NONE) return;
    int dx, dy, dw, dh;
    get_dialog_rect(wx, wy, ww, wh, &dx, &dy, &dw, &dh);

    const char* title = "Notepad";
    if (active_dlg == DLG_FIND) title = "Find";
    else if (active_dlg == DLG_REPLACE) title = "Replace";
    else if (active_dlg == DLG_GOTO) title = "Go To Line";
    else if (active_dlg == DLG_FONT) title = "Font";
    else if (active_dlg == DLG_OPEN) title = "Open";
    else if (active_dlg == DLG_SAVEAS) title = "Save As";
    else if (active_dlg == DLG_PAGESETUP) title = "Page Setup";
    else if (active_dlg == DLG_PRINT) title = "Print";
    else if (active_dlg == DLG_ABOUT) title = "About Notepad";
    else if (active_dlg == DLG_HELP) title = "Notepad Help";

    draw_win2k_frame_box(dx, dy, dw, dh, 0xD4D0C8);
    draw_gradient_bar(dx + 3, dy + 3, dw - 6, 18, 0x0A246A, 0xA6CAF0);
    draw_string_bold(dx + 7, dy + 5, title, 0xFFFFFF);

    /* Dialog [X] button */
    int cx = dx + dw - 21, cy = dy + 5;
    draw_3d_box(cx, cy, 16, 14, 0xD4D0C8, 0);
    for (int i = 0; i < 7; i++) {
        draw_rect(cx + 4 + i, cy + 3 + i, 2, 1, 0x000000);
        draw_rect(cx + 10 - i, cy + 3 + i, 2, 1, 0x000000);
    }

    int blink = !((timer_get_ticks() / 53) & 1);

    if (active_dlg == DLG_FIND) {
        draw_string(dx + 10, dy + 33, "Find what:", 0x000000);
        draw_3d_box(dx + 68, dy + 30, 122, 19, 0xFFFFFF, 1);
        int tw = draw_string(dx + 72, dy + 33, find_str, 0x000000);
        if (blink) draw_rect(dx + 72 + tw, dy + 32, 1, 13, 0x000000);

        draw_checkbox(dx + 10, dy + 62, match_case, "Match case");
        draw_radio(dx + 108, dy + 62, !find_down, "Up");
        draw_radio(dx + 148, dy + 62, find_down, "Down");

        draw_dialog_btn(dx + dw - 74, dy + 28, 64, 21, "Find Next", 1);
        draw_dialog_btn(dx + dw - 74, dy + 54, 64, 21, "Cancel", 0);
    } else if (active_dlg == DLG_REPLACE) {
        draw_string(dx + 10, dy + 31, "Find what:", 0x000000);
        draw_3d_box(dx + 78, dy + 28, 124, 19, 0xFFFFFF, 1);
        int tw0 = draw_string(dx + 82, dy + 31, find_str, 0x000000);
        if (blink && dlg_focus == 0) draw_rect(dx + 82 + tw0, dy + 30, 1, 13, 0x000000);

        draw_string(dx + 10, dy + 55, "Replace with:", 0x000000);
        draw_3d_box(dx + 78, dy + 52, 124, 19, 0xFFFFFF, 1);
        int tw1 = draw_string(dx + 82, dy + 55, repl_str, 0x000000);
        if (blink && dlg_focus == 1) draw_rect(dx + 82 + tw1, dy + 54, 1, 13, 0x000000);

        draw_checkbox(dx + 10, dy + 82, match_case, "Match case");

        draw_dialog_btn(dx + dw - 76, dy + 28, 66, 20, "Find Next", 1);
        draw_dialog_btn(dx + dw - 76, dy + 52, 66, 20, "Replace", 0);
        draw_dialog_btn(dx + dw - 76, dy + 76, 66, 20, "Replace All", 0);
        draw_dialog_btn(dx + dw - 76, dy + 100, 66, 20, "Cancel", 0);
    } else if (active_dlg == DLG_GOTO) {
        draw_string(dx + 14, dy + 30, "Line number:", 0x000000);
        draw_3d_box(dx + 14, dy + 48, dw - 28, 20, 0xFFFFFF, 1);
        int tw = draw_string(dx + 18, dy + 51, goto_str, 0x000000);
        if (blink) draw_rect(dx + 18 + tw, dy + 50, 1, 13, 0x000000);

        draw_dialog_btn(dx + dw - 144, dy + dh - 30, 62, 21, "OK", 1);
        draw_dialog_btn(dx + dw - 74, dy + dh - 30, 62, 21, "Cancel", 0);
    } else if (active_dlg == DLG_FONT) {
        draw_string(dx + 12, dy + 26, "Font: Tahoma (8pt)", 0x000000);
        draw_3d_box(dx + 12, dy + 42, 114, 42, 0xFFFFFF, 1);
        if (!font_tmp_bold) draw_rect(dx + 14, dy + 44, 110, 17, 0x0A246A);
        draw_string(dx + 18, dy + 46, "Regular", !font_tmp_bold ? 0xFFFFFF : 0x000000);
        if (font_tmp_bold) draw_rect(dx + 14, dy + 62, 110, 17, 0x0A246A);
        draw_string_bold(dx + 18, dy + 64, "Bold", font_tmp_bold ? 0xFFFFFF : 0x000000);

        draw_3d_box(dx + 136, dy + 42, 116, 42, 0xD4D0C8, 1);
        draw_string(dx + 142, dy + 26, "Sample:", 0x000000);
        if (font_tmp_bold) draw_string_bold(dx + 162, dy + 56, "AaBbYyZz", 0x000000);
        else draw_string(dx + 162, dy + 56, "AaBbYyZz", 0x000000);

        draw_dialog_btn(dx + dw - 144, dy + dh - 30, 62, 21, "OK", 1);
        draw_dialog_btn(dx + dw - 74, dy + dh - 30, 62, 21, "Cancel", 0);
    } else if (active_dlg == DLG_OPEN || active_dlg == DLG_SAVEAS) {
        draw_3d_box(dx + 12, dy + 28, dw - 24, 64, 0xFFFFFF, 1);
        int row = 0;
        for (int i = 0; i < MAX_FILES; i++) {
            if (!vfiles[i].used) continue;
            int ry = dy + 31 + row * 15;
            if (i == open_sel_idx) draw_rect(dx + 14, ry, dw - 28, 15, 0x0A246A);
            draw_icon_16(dx + 16, ry - 1, ICON_NOTEPAD);
            draw_string(dx + 36, ry + 1, vfiles[i].name, i == open_sel_idx ? 0xFFFFFF : 0x000000);
            row++;
        }
        if (row == 0) draw_string(dx + 18, dy + 34, "(No saved files in memory)", 0x808080);

        draw_string(dx + 12, dy + 100, "File name:", 0x000000);
        draw_3d_box(dx + 68, dy + 97, dw - 80, 19, 0xFFFFFF, 1);
        int tw = draw_string(dx + 72, dy + 100, name_str, 0x000000);
        if (blink) draw_rect(dx + 72 + tw, dy + 99, 1, 13, 0x000000);

        draw_dialog_btn(dx + dw - 144, dy + dh - 30, 62, 21,
                        active_dlg == DLG_OPEN ? "Open" : "Save", 1);
        draw_dialog_btn(dx + dw - 74, dy + dh - 30, 62, 21, "Cancel", 0);
    } else if (active_dlg == DLG_PAGESETUP) {
        draw_string(dx + 14, dy + 28, "Paper: Letter (8.5 x 11 in)", 0x000000);
        draw_radio(dx + 16, dy + 44, !page_landscape, "Portrait");
        draw_radio(dx + 96, dy + 44, page_landscape, "Landscape");

        draw_string(dx + 14, dy + 70, "Header:", 0x000000);
        draw_3d_box(dx + 68, dy + 68, 190, 18, 0xFFFFFF, 1);
        int tw0 = draw_string(dx + 72, dy + 70, page_header, 0x000000);
        if (blink && dlg_focus == 0) draw_rect(dx + 72 + tw0, dy + 69, 1, 13, 0x000000);

        draw_string(dx + 14, dy + 92, "Footer:", 0x000000);
        draw_3d_box(dx + 68, dy + 90, 190, 18, 0xFFFFFF, 1);
        int tw1 = draw_string(dx + 72, dy + 92, page_footer, 0x000000);
        if (blink && dlg_focus == 1) draw_rect(dx + 72 + tw1, dy + 91, 1, 13, 0x000000);

        draw_dialog_btn(dx + dw - 144, dy + dh - 30, 62, 21, "OK", 1);
        draw_dialog_btn(dx + dw - 74, dy + dh - 30, 62, 21, "Cancel", 0);
    } else if (active_dlg == DLG_PRINT) {
        draw_string(dx + 14, dy + 32, "Printer: Generic / Text Only", 0x000000);
        draw_string(dx + 14, dy + 50, "Status: Ready", 0x000000);
        draw_string(dx + 14, dy + 68, "Print range: All   Copies: 1", 0x000000);
        draw_dialog_btn(dx + dw - 144, dy + dh - 30, 62, 21, "Print", 1);
        draw_dialog_btn(dx + dw - 74, dy + dh - 30, 62, 21, "Cancel", 0);
    } else if (active_dlg == DLG_CONFIRM_SAVE) {
        draw_icon_scaled(dx + 14, dy + 32, ICON_NOTEPAD, 2);
        draw_string(dx + 56, dy + 34, "The text in the file has changed.", 0x000000);
        draw_string(dx + 56, dy + 52, "Do you want to save the changes?", 0x000000);
        draw_dialog_btn(dx + 26, dy + dh - 30, 68, 21, "Yes", 1);
        draw_dialog_btn(dx + 104, dy + dh - 30, 68, 21, "No", 0);
        draw_dialog_btn(dx + 182, dy + dh - 30, 68, 21, "Cancel", 0);
    } else if (active_dlg == DLG_ABOUT) {
        draw_icon_scaled(dx + 14, dy + 32, ICON_NOTEPAD, 2);
        draw_string_bold(dx + 56, dy + 32, "promptOS 2000", 0x000000);
        draw_string(dx + 56, dy + 48, "Version 5.0 (Build 2195)", 0x000000);
        draw_string(dx + 56, dy + 64, "Notepad", 0x000000);
        draw_rect(dx + 14, dy + 84, dw - 28, 1, 0x808080);
        draw_rect(dx + 14, dy + 85, dw - 28, 1, 0xFFFFFF);
        draw_string(dx + 14, dy + 92, "Licensed to: promptOS User", 0x000000);
        draw_dialog_btn(dx + (dw - 72) / 2, dy + dh - 30, 72, 21, "OK", 1);
    } else if (active_dlg == DLG_HELP) {
        draw_string_bold(dx + 14, dy + 28, "Notepad Keyboard Shortcuts:", 0x000000);
        draw_string(dx + 14, dy + 46, "Ctrl+N New   Ctrl+O Open   Ctrl+S Save", 0x000000);
        draw_string(dx + 14, dy + 62, "Ctrl+Z Undo  Ctrl+X Cut    Ctrl+C Copy", 0x000000);
        draw_string(dx + 14, dy + 78, "Ctrl+V Paste Ctrl+F Find   F3 Find Next", 0x000000);
        draw_string(dx + 14, dy + 94, "Ctrl+H Replace  Ctrl+G Go To  F5 Date", 0x000000);
        draw_dialog_btn(dx + (dw - 72) / 2, dy + dh - 30, 72, 21, "OK", 1);
    } else if (active_dlg == DLG_ALERT) {
        draw_string(dx + 16, dy + 36, alert_msg, 0x000000);
        draw_dialog_btn(dx + (dw - 72) / 2, dy + dh - 30, 72, 21, "OK", 1);
    }
}

/* Main window interior rendering */
void notepad_draw(int wx, int wy, int ww, int wh, int caret) {
    compute_area(wx, wy, ww, wh);
    int mx = mouse_x_now(), my = mouse_y_now();

    /* Menu bar background + hover / open switching */
    draw_rect(wx + 4, wy + 22, ww - 8, MENUBAR_H, 0xD4D0C8);
    if (open_menu >= 0) {
        for (int m = 0; m < 5; m++) {
            if (my >= wy + 22 && my < wy + 40 && mx >= wx + menu_x[m] && mx < wx + menu_x[m] + menu_w[m]) {
                open_menu = m;
            }
        }
    }

    for (int m = 0; m < 5; m++) {
        int tx = wx + menu_x[m];
        int ty = wy + 22;
        int tw = menu_w[m];
        int hov = (active_dlg == DLG_NONE && my >= ty && my < ty + 18 && mx >= tx && mx < tx + tw);
        if (open_menu == m) {
            /* Classic Win2k sunken menu title */
            draw_rect(tx, ty, tw, 1, 0x808080);
            draw_rect(tx, ty, 1, 18, 0x808080);
            draw_rect(tx, ty + 17, tw, 1, 0xFFFFFF);
            draw_rect(tx + tw - 1, ty, 1, 18, 0xFFFFFF);
            draw_string_underlined(tx + 5, ty + 3, menu_titles[m], menu_underline[m], 0x000000);
        } else {
            if (hov) {
                /* Classic Win2k raised menu hover border */
                draw_rect(tx, ty, tw, 1, 0xFFFFFF);
                draw_rect(tx, ty, 1, 18, 0xFFFFFF);
                draw_rect(tx, ty + 17, tw, 1, 0x808080);
                draw_rect(tx + tw - 1, ty, 1, 18, 0x808080);
            }
            draw_string_underlined(tx + 4, ty + 2, menu_titles[m], menu_underline[m], 0x000000);
        }
    }

    /* Sunken 3D client edge around text + scrollbars */
    int sb_h = show_status_bar() ? (STATUSBAR_H + 2) : 0;
    draw_3d_box(wx + 4, wy + 40, ww - 8, wh - 44 - sb_h, 0xFFFFFF, 1);

    /* Render visible text & selection */
    int l = 0, x = 0;
    int rows = ah / LINE_H;
    if (rows < 1) rows = 1;
    int a = lo(), b = hi();

    for (int i = 0; i <= len; i++) {
        int sx = ax + 2 + x - h_scroll;
        int sy = ay + (l - top_line) * LINE_H;
        if (l >= top_line && l < top_line + rows) {
            if (i < len) {
                int adv = (buf[i] == '\n') ? 4 : char_advance(i, x);
                int sel = (i >= a && i < b);
                if (sel && sx + adv > ax && sx < ax + aw) {
                    int rx0 = sx < ax ? ax : sx;
                    int rx1 = sx + adv > ax + aw ? ax + aw : sx + adv;
                    if (rx1 > rx0) draw_rect(rx0, sy, rx1 - rx0, LINE_H, 0x0A246A);
                }
                if (buf[i] != '\n' && buf[i] != '\t' && sx >= ax && sx + adv <= ax + aw) {
                    uint32_t tc = sel ? 0xFFFFFF : 0x000000;
                    if (font_bold) draw_char_bold(sx, sy, buf[i], tc);
                    else draw_char(sx, sy, buf[i], tc);
                }
            }
            if (i == cur && caret && active_dlg == DLG_NONE && sx >= ax && sx < ax + aw) {
                draw_rect(sx, sy, 1, LINE_H, 0x000000);
            }
        }
        if (i < len) step(i, &l, &x);
    }

    /* Vertical scrollbar (always visible in Windows 2000 Notepad) */
    int vbx = ax + aw;
    int tot = l + 1;
    int v_active = (tot > rows);
    draw_checker_track(vbx, ay, SCROLLBAR_SZ, ah);
    draw_scroll_arrow(vbx, ay, 0, !v_active);
    draw_scroll_arrow(vbx, ay + ah - 16, 1, !v_active);
    int vtrack = ah - 32;
    if (v_active && vtrack > 12) {
        int th = vtrack * rows / tot;
        if (th < 12) th = 12;
        int max_top = tot - rows;
        int t = top_line > max_top ? max_top : top_line;
        int ty = ay + 16 + (vtrack - th) * t / max_top;
        draw_3d_box(vbx, ty, SCROLLBAR_SZ, th, 0xD4D0C8, 0);
    }

    /* Horizontal scrollbar (visible when Word Wrap is OFF) */
    if (show_h_scrollbar()) {
        int hby = ay + ah;
        int max_w = max_line_width() + 16;
        int h_active = (max_w > aw);
        draw_checker_track(ax, hby, aw, SCROLLBAR_SZ);
        draw_scroll_arrow(ax, hby, 2, !h_active);
        draw_scroll_arrow(ax + aw - 16, hby, 3, !h_active);
        int htrack = aw - 32;
        if (h_active && htrack > 14) {
            int tw = htrack * aw / max_w;
            if (tw < 14) tw = 14;
            int max_hs = max_w - aw;
            int hs = h_scroll > max_hs ? max_hs : h_scroll;
            int tx = ax + 16 + (htrack - tw) * hs / max_hs;
            draw_3d_box(tx, hby, tw, SCROLLBAR_SZ, 0xD4D0C8, 0);
        }
        /* Dead corner square where vertical & horizontal scrollbars meet */
        draw_rect(ax + aw, hby, SCROLLBAR_SZ, SCROLLBAR_SZ, 0xD4D0C8);
    }

    /* Windows 2000 Status Bar (when enabled & Word Wrap is OFF) */
    if (show_status_bar()) {
        int sby = wh + wy - STATUSBAR_H - 3;
        int sbw = ww - 8;
        int right_w = 124;
        if (right_w > sbw / 2) right_w = sbw / 2;
        int left_w = sbw - right_w - 2;

        draw_rect(wx + 4, sby - 2, sbw, 2, 0xD4D0C8);

        /* Left sunken status cell */
        draw_rect(wx + 4, sby, left_w, STATUSBAR_H - 1, 0xD4D0C8);
        draw_rect(wx + 4, sby, left_w, 1, 0x808080);
        draw_rect(wx + 4, sby, 1, STATUSBAR_H - 1, 0x808080);
        draw_rect(wx + 4, sby + STATUSBAR_H - 2, left_w, 1, 0xFFFFFF);
        draw_rect(wx + 4 + left_w - 1, sby, 1, STATUSBAR_H - 1, 0xFFFFFF);

        if (status_msg[0] && timer_get_ticks() < status_msg_until) {
            draw_string(wx + 9, sby + 3, status_msg, 0x000000);
        }

        /* Right sunken Ln/Col cell */
        int rx = wx + 4 + left_w + 2;
        draw_rect(rx, sby, right_w, STATUSBAR_H - 1, 0xD4D0C8);
        draw_rect(rx, sby, right_w, 1, 0x808080);
        draw_rect(rx, sby, 1, STATUSBAR_H - 1, 0x808080);
        draw_rect(rx, sby + STATUSBAR_H - 2, right_w, 1, 0xFFFFFF);
        draw_rect(rx + right_w - 1, sby, 1, STATUSBAR_H - 1, 0xFFFFFF);

        int ln, col;
        logical_ln_col(cur, &ln, &col);
        char pos_str[32], num[16];
        np_strcpy(pos_str, "Ln ", sizeof(pos_str));
        np_int_to_str(ln, num);
        np_strcpy(pos_str + np_strlen(pos_str), num, sizeof(pos_str) - np_strlen(pos_str));
        np_strcpy(pos_str + np_strlen(pos_str), ", Col ", sizeof(pos_str) - np_strlen(pos_str));
        np_int_to_str(col, num);
        np_strcpy(pos_str + np_strlen(pos_str), num, sizeof(pos_str) - np_strlen(pos_str));
        draw_string(rx + 6, sby + 3, pos_str, 0x000000);

        /* Classic Win2k diagonal resize grip dots in bottom-right corner */
        int gx = rx + right_w - 4;
        int gy = sby + STATUSBAR_H - 4;
        for (int k = 0; k < 3; k++) {
            for (int d = 0; d <= k * 3; d++) {
                draw_rect(gx - k * 3 + d, gy - d, 1, 1, 0x808080);
                draw_rect(gx - k * 3 + d + 1, gy - d + 1, 1, 1, 0xFFFFFF);
            }
        }
    }
}

/* Top-most overlays: dropdown menus, right-click context menu, modal dialogs */
void notepad_draw_menu(int wx, int wy) {
    int mx = mouse_x_now(), my = mouse_y_now();

    if (open_menu >= 0) {
        int x = wx + menu_x[open_menu];
        int y = wy + 40;
        int pw = menu_popup_w[open_menu];
        int cnt = menu_counts[open_menu];
        draw_3d_box(x, y, pw, cnt * 18 + 6, 0xD4D0C8, 0);

        for (int i = 0; i < cnt; i++) {
            int iy = y + 3 + i * 18;
            const menu_item_t* it = &menu_items[open_menu][i];
            if (it->label[0] == '-') {
                draw_rect(x + 3, iy + 8, pw - 6, 1, 0x808080);
                draw_rect(x + 3, iy + 9, pw - 6, 1, 0xFFFFFF);
                continue;
            }
            int off = item_disabled(open_menu, i);
            int hov = !off && mx >= x && mx < x + pw && my >= iy && my < iy + 18;
            if (hov) draw_rect(x + 3, iy, pw - 6, 18, 0x0A246A);

            uint32_t col = off ? 0x808080 : (hov ? 0xFFFFFF : 0x000000);
            int checked = (open_menu == 2 && i == 0 && wrap) ||
                          (open_menu == 3 && i == 0 && status_bar && !wrap);
            if (checked) {
                if (off) draw_checkmark(x + 8, iy + 5, 0xFFFFFF);
                draw_checkmark(x + 7, iy + 4, col);
            }

            if (off) {
                draw_string(x + 21, iy + 3, it->label, 0xFFFFFF);
            }
            draw_string_underlined(x + 20, iy + 2, it->label, it->underline_idx, col);

            if (it->shortcut[0]) {
                int sw = measure_string(it->shortcut);
                int sx = x + pw - 10 - sw;
                if (off) draw_string(sx + 1, iy + 3, it->shortcut, 0xFFFFFF);
                draw_string(sx, iy + 2, it->shortcut, col);
            }
        }
    }

    if (ctx_menu) {
        int cw = 114, ch = 8 * 18 + 6;
        draw_3d_box(ctx_x, ctx_y, cw, ch, 0xD4D0C8, 0);
        for (int i = 0; i < 8; i++) {
            int iy = ctx_y + 3 + i * 18;
            const menu_item_t* it = &ctx_items[i];
            if (it->label[0] == '-') {
                draw_rect(ctx_x + 3, iy + 8, cw - 6, 1, 0x808080);
                draw_rect(ctx_x + 3, iy + 9, cw - 6, 1, 0xFFFFFF);
                continue;
            }
            int off = ctx_item_disabled(i);
            int hov = !off && mx >= ctx_x && mx < ctx_x + cw && my >= iy && my < iy + 18;
            if (hov) draw_rect(ctx_x + 3, iy, cw - 6, 18, 0x0A246A);
            uint32_t col = off ? 0x808080 : (hov ? 0xFFFFFF : 0x000000);
            if (off) draw_string(ctx_x + 17, iy + 3, it->label, 0xFFFFFF);
            draw_string_underlined(ctx_x + 16, iy + 2, it->label, it->underline_idx, col);
        }
    }

    if (active_dlg != DLG_NONE) {
        draw_modal_dialog(last_wx, last_wy, last_ww, last_wh);
    }
}
