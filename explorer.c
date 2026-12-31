#include <stdint.h>
#include "explorer.h"
#include "graphics.h"
#include "keyboard.h"
#include "fs/fat32.h"
#include "fs/blockdev.h"
#include "rtc.h"

#define EX_MAX_ENTRIES 128
#define EX_MAX_VOLUMES 8
#define EX_MAX_DEPTH 16
#define EX_PREVIEW_BYTES 2048
#define EX_ROW_HEIGHT 19
#define PANE(w) ((w) >= 440 ? 170 : 0)

static fat32_volume_t volumes[EX_MAX_VOLUMES];
static fat32_dirent_t entries[EX_MAX_ENTRIES + 1];
static int volume_count, volume_index, count, selected = -1;
static int mounted, mount_attempted, truncated, scroll_offset;
static uint32_t directory_stack[EX_MAX_DEPTH];
static char directory_names[EX_MAX_DEPTH][FAT32_NAME_MAX];
static int depth;
static char path[128] = "/";
static char status[80] = "Searching for FAT32 volumes...";
static char preview[EX_PREVIEW_BYTES];
static int preview_mode, preview_size;

static int sort_col, sort_dir = 1;
static fat32_volume_t *current_volume(void) { return &volumes[volume_index]; }
static int is_dir(int i) { return (entries[i].attributes & FAT32_ATTR_DIRECTORY) != 0; }
static void copy_text(char *dst, const char *src, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    while (src[i] && i < cap - 1) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
}
static void set_status(const char *s) { copy_text(status, s, sizeof(status)); }
static char lower_ascii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int name_compare(const char *a, const char *b)
{
    while (*a && *b) {
        char x = lower_ascii(*a), y = lower_ascii(*b);
        if (x != y) return (unsigned char)x - (unsigned char)y;
        ++a; ++b;
    }
    return (unsigned char)*a - (unsigned char)*b;
}
static void sort_entries(void)
{
    int i;
    for (i = 1; i < count; ++i) {
        fat32_dirent_t item = entries[i];
        int j = i;
        while (j > 0) {
            int a_dir = (item.attributes & FAT32_ATTR_DIRECTORY) != 0;
            int b_dir = (entries[j - 1].attributes & FAT32_ATTR_DIRECTORY) != 0;
            int cmp = sort_col == 1 ? (item.size > entries[j - 1].size) - (item.size < entries[j - 1].size) : 0;
            if (!cmp) cmp = name_compare(item.name, entries[j - 1].name);
            int before = a_dir != b_dir ? a_dir : cmp * sort_dir < 0;
            if (!before) break;
            entries[j] = entries[j - 1];
            --j;
        }
        entries[j] = item;
    }
}
static void rebuild_path(void)
{
    int pos = 0, i, j;
    path[pos++] = '/';
    for (i = 0; i < depth && pos < (int)sizeof(path) - 2; ++i) {
        if (pos > 1) path[pos++] = '/';
        for (j = 0; directory_names[i][j] && pos < (int)sizeof(path) - 1; ++j)
            path[pos++] = directory_names[i][j];
    }
    path[pos] = 0;
}
static void refresh(void)
{
    int n;
    if (!mounted || volume_count <= 0) { count = 0; return; }
    n = fat32_list_directory(current_volume(),
            depth ? directory_stack[depth - 1] : current_volume()->root_cluster,
            entries, EX_MAX_ENTRIES + 1);
    if (n < 0) {
        count = 0;
        truncated = 0;
        set_status("Unable to read this folder. Press F5 to retry.");
        return;
    }
    truncated = n > EX_MAX_ENTRIES;
    count = n > EX_MAX_ENTRIES ? EX_MAX_ENTRIES : n;
    sort_entries();
    selected = count ? 0 : -1;
    scroll_offset = 0;
    if (truncated) set_status("Showing first 128 items. More entries exist.");
    else set_status("Ready");
}
void explorer_init(void)
{
    int d, p;
    if (mount_attempted) return;
    mount_attempted = 1;
    for (d = 0; d < block_device_count() && volume_count < EX_MAX_VOLUMES; ++d) {
        const block_device_t *disk = block_device_get(d);
        if (!disk) continue;
        for (p = 0; p < partition_count(disk->drive) && volume_count < EX_MAX_VOLUMES; ++p) {
            if (fat32_mount(disk->drive, p, &volumes[volume_count]) == 0)
                ++volume_count;
        }
    }
    if (!volume_count) {
        set_status("No valid FAT32 volume found.");
        return;
    }
    volume_index = 0;
    mounted = 1;
    depth = 0;
    refresh();
}
/* navigation history */
typedef struct { int vol, depth; uint32_t stack[EX_MAX_DEPTH]; char names[EX_MAX_DEPTH][FAT32_NAME_MAX]; } loc_t;
#define HIST 8
static loc_t hist[HIST];
static int hist_n, hist_pos;
enum { P_INFO, P_SEARCH, P_FOLDERS, P_HISTORY };
static int panel, icons_view, menu_open = -1, held, last_row = -1;
static int search_focus;
static int menu_mouse_x, menu_mouse_y;
static uint32_t last_time;
static char query[32];
static int qlen;

static void save_loc(loc_t *l) {
    l->vol = volume_index; l->depth = depth;
    for (int i = 0; i < depth; ++i) { l->stack[i] = directory_stack[i]; copy_text(l->names[i], directory_names[i], FAT32_NAME_MAX); }
}
static void show(void) { qlen = 0; query[0] = 0; preview_mode = 0; rebuild_path(); refresh(); }
static void remember(void) {
    if (!hist_n) return;
    if (hist_pos == HIST - 1) { for (int i = 1; i < HIST; ++i) hist[i - 1] = hist[i]; --hist_pos; }
    save_loc(&hist[++hist_pos]);
    hist_n = hist_pos + 1;
}
static void history_go(int p) {
    if (p < 0 || p >= hist_n) return;
    hist_pos = p;
    volume_index = hist[p].vol; depth = hist[p].depth;
    for (int i = 0; i < depth; ++i) { directory_stack[i] = hist[p].stack[i]; copy_text(directory_names[i], hist[p].names[i], FAT32_NAME_MAX); }
    show();
}
static void history_start(void) { if (!hist_n && mounted) { save_loc(&hist[0]); hist_n = 1; } }
static void jump(int vol, int d) { if (!mounted) return; volume_index = vol; depth = d; show(); remember(); }
static void switch_volume(int dir) { if (volume_count > 1) jump((volume_index + dir + volume_count) % volume_count, 0); }
static void enter_selected(void)
{
    fat32_dirent_t *entry;
    if (selected < 0 || selected >= count) return;
    entry = &entries[selected];
    if (!is_dir(selected)) {
        int bytes;
        if (entry->size > EX_PREVIEW_BYTES) {
            set_status("Preview limit is 2 KB. File was not opened.");
            return;
        }
        bytes = fat32_read_file(current_volume(), entry, preview, sizeof(preview));
        if (bytes < 0) { set_status("File read failed. Check the FAT chain or disk."); return; }
        preview_size = bytes;
        preview_mode = 1;
        return;
    }
    if (depth >= EX_MAX_DEPTH) { set_status("Maximum folder depth reached."); return; }
    if (entry->first_cluster < 2 || entry->first_cluster >= current_volume()->cluster_count + 2) {
        set_status("Folder has an invalid cluster."); return;
    }
    directory_stack[depth] = entry->first_cluster;
    copy_text(directory_names[depth], entry->name, FAT32_NAME_MAX);
    ++depth;
    show();
    remember();
}
static void go_up(void) { if (depth > 0) jump(volume_index, depth - 1); }
static void keep_selection_visible(int visible)
{
    if (visible < 1) visible = 1;
    if (selected < 0) return;
    if (selected < scroll_offset) scroll_offset = selected;
    if (selected >= scroll_offset + visible) scroll_offset = selected - visible + 1;
    if (scroll_offset < 0) scroll_offset = 0;
    if (scroll_offset > count - visible) scroll_offset = count > visible ? count - visible : 0;
}
static int contains(const char *s, const char *q) {
    for (; *s; ++s) {
        int i = 0;
        while (q[i] && lower_ascii(s[i]) == lower_ascii(q[i])) ++i;
        if (!q[i]) return 1;
    }
    return !*q;
}
static void search(void) {          /* filters the current folder */
    int n = 0;
    refresh();
    for (int i = 0; i < count; ++i) if (contains(entries[i].name, query)) entries[n++] = entries[i];
    count = n; selected = n ? 0 : -1;
}
static void toggle_panel(int p) { panel = panel == p ? P_INFO : p; search_focus = 0; if (qlen) { qlen = 0; query[0] = 0; refresh(); } }

static const char *const menus[6] = {"File", "Edit", "View", "Favorites", "Tools", "Help"};
static const char *const items[6][3] = {{"Open", "Close"}, {"Copy (read-only)", "Paste (read-only)"},
    {"Large Icons", "Details", "Refresh"}, {"Drive root"}, {"Next Drive"}, {"About promptOS"}};
static const int item_count[6] = {2, 2, 3, 1, 1, 1};
static int menu_x(int x, int m) { int mx = x + 14; for (int i = 0; i < m; ++i) mx += measure_string(menus[i]) + 14; return mx; }
static int menu_drop_x(int x, int w, int m)
{
    int mx = menu_x(x, m) - 6;
    int mw = w - (mx - x) - 8;
    if (mw > 160) mw = 160;
    if (mw < 92) mw = 92;
    if (mx + mw > x + w - 7) mx = x + w - 7 - mw;
    return mx;
}
static int run_menu(int m, int i) {
    if (m == 0) { if (i == 1) return 1; enter_selected(); }
    if (m == 2) { if (i < 2) icons_view = !i; else refresh(); scroll_offset = 0; }
    if (m == 3) jump(volume_index, 0);
    if (m == 4) switch_volume(1);
    return m == 5 ? 2 : 0;
}
/* toolbar: Back, Forward, Up, Search, Folders, History, Views */
static const int tb_x[7] = {8, 66, 96, 126, 190, 254, 318}, tb_w[7] = {56, 28, 28, 62, 62, 62, 36};
static int tb_enabled(int i) {
    return i == 0 ? hist_pos > 0 : i == 1 ? hist_pos < hist_n - 1 : i == 2 ? depth > 0 : mounted;
}
static int tb_pos(int i, int w) {
    static const int compact[7] = {8, 42, 72, 102, 142, 182, 222};
    return w < 370 ? compact[i] : tb_x[i];
}
static int tb_width(int i, int w) {
    static const int compact[7] = {32, 28, 28, 38, 38, 38, 32};
    return w < 370 ? compact[i] : tb_w[i];
}
/* held: 1-7 toolbar, 8 drive button, 9-11 column headers, 12/13 scroll arrows */
static int button_at(int x, int y, int w, int h, int mx, int my) {
    int lx = x + 8 + PANE(w), lw = w - 16 - PANE(w), type_x = lx + lw - 106, size_x = type_x - 64;
    if (my >= y + 52 && my < y + 80) for (int i = 0; i < 7; ++i) if (mx >= x + tb_pos(i, w) && mx < x + tb_pos(i, w) + tb_width(i, w)) return i + 1;
    if (my >= y + 89 && my < y + 106 && mx >= x + w - 27 && mx < x + w - 10) return 8;
    if (!icons_view && my >= y + 111 && my < y + 129 && mx >= lx && mx < lx + lw - 16) return mx < size_x ? 9 : mx < type_x ? 10 : 11;
    if (mx >= x + w - 24 && mx < x + w - 8) {
        if (my >= y + 129 && my < y + 145) return 12;
        if (my >= y + h - 43 && my < y + h - 27) return 13;
    }
    return 0;
}
static int columns(int w) { int c = (w - 32 - PANE(w)) / 80; return c < 1 ? 1 : c; }

void explorer_click(int x, int y, int w, int h, int mx, int my)
{
    int lx = x + 8 + PANE(w), row;
    /* Keep the window and its menus usable even when no volume is mounted.
       F5 is the explicit retry path for newly attached disks. */
    search_focus = 0;
    history_start();
    if (preview_mode) { if (my < y + 59 && mx < x + 60) preview_mode = 0; return; }
    if (my >= y + 26 && my < y + 45) {
        for (int m = 0; m < 6; ++m) {
            if (mx >= menu_x(x, m) - 6 && mx < menu_x(x, m + 1) - 6) {
                menu_open = m;
                menu_mouse_x = mx; menu_mouse_y = my;
                return;
            }
        }
    }
    if (menu_open >= 0) return; /* menu items act on release */
    if ((held = button_at(x, y, w, h, mx, my))) return;
    if (PANE(w) && mx >= x + 7 && mx < lx && my >= y + 117 && my < y + h - 27) {
        int py = y + 112;
        int local_y = my - py;
        if (panel == P_SEARCH) {
            /* Search field: click to focus and show a blinking insertion caret. */
            if (local_y >= 55 && local_y < 76) { search_focus = 1; return; }
            if (local_y >= 111 && local_y < 134) { search(); return; }
            return;
        }
        if (panel == P_FOLDERS) {
            if (local_y >= 55) {
                row = (local_y - 55) / 20;
                if (row >= 0 && row < volume_count) jump(row, 0);
                else if (row >= volume_count && row - volume_count < depth)
                    jump(volume_index, row - volume_count + 1);
            } else if (local_y >= 30 && local_y < 50) jump(volume_index, 0);
            return;
        }
        if (panel == P_HISTORY) {
            if (local_y >= 34) history_go((local_y - 34) / 19);
            return;
        }
        /* My Computer task-pane hyperlinks */
        if (local_y >= 36 && local_y < 65) { toggle_panel(P_SEARCH); return; }
        if (local_y >= 70 && local_y < 101) { refresh(); return; }
        if (local_y >= 143 && local_y < 162) { jump(volume_index, 0); return; }
        if (local_y >= 169 && local_y < 188) { jump(volume_index, 0); return; }
        return;
    }
    if (mx < lx || mx >= x + w - 24 || my < y + 129 || my >= y + h - 27) return;
    if (icons_view) row = scroll_offset + (my - y - 129) / 52 * columns(w) + (mx - lx) / 80;
    else row = scroll_offset + (my - y - 129) / EX_ROW_HEIGHT;
    if (row >= count) { selected = -1; return; }
    selected = row;
    if (row == last_row && timer_get_ticks() - last_time < 40) { last_row = -1; enter_selected(); }
    else { last_row = row; last_time = timer_get_ticks(); }
}
/* returns 1 to close the window, 2 to open About */
int explorer_release(int x, int y, int w, int h, int mx, int my)
{
    int b = held;
    held = 0;
    if (menu_open >= 0) {
        int m = menu_open, i = (my - y - 48) / 20;
        int dx = menu_drop_x(x, w, m);
        if (mx >= dx + 3 && mx < dx + 157 && my >= y + 48 && i >= 0 && i < item_count[m]) { menu_open = -1; return run_menu(m, i); }
        if (my >= y + 47 || my < y + 26) menu_open = -1;
        return 0;
    }
    if (!b || b != button_at(x, y, w, h, mx, my)) return 0;
    if (b <= 7 && !tb_enabled(b - 1)) return 0;
    if (b == 1) history_go(hist_pos - 1);
    if (b == 2) history_go(hist_pos + 1);
    if (b == 3) go_up();
    if (b >= 4 && b <= 6) toggle_panel(b - 3);
    if (b == 7) { icons_view = !icons_view; scroll_offset = 0; }
    if (b == 8) switch_volume(1);
    if (b >= 9 && b <= 11) {
        int col = b - 9;
        sort_dir = col == sort_col ? -sort_dir : 1; sort_col = col;
        sort_entries();
    }
    if (b == 12 && scroll_offset > 0) scroll_offset -= icons_view ? columns(w) : 1;
    if (b == 13 && scroll_offset < count - 1) scroll_offset += icons_view ? columns(w) : 1;
    if (scroll_offset < 0) scroll_offset = 0;
    return 0;
}
void explorer_key(int key)
{
    int k = key & 0x0FFF;
    history_start();
    if (k == 27) { menu_open = -1; preview_mode = 0; if (panel == P_SEARCH) toggle_panel(P_SEARCH); return; }
    if (preview_mode) { if (k == 8 || k == KEY_LEFT) preview_mode = 0; return; }
    if (panel == P_SEARCH && search_focus && ((k >= 32 && k <= 126) || k == 8)) {
        if (k == 8) { if (qlen) query[--qlen] = 0; }
        else if (qlen < 20) { query[qlen++] = (char)k; query[qlen] = 0; }
        search();
        return;
    }
    if (k == KEY_UP && selected > 0) --selected;
    else if (k == KEY_DOWN && selected < count - 1) ++selected;
    else if (k == KEY_HOME) selected = count ? 0 : -1;
    else if (k == KEY_END) selected = count - 1;
    else if (k == KEY_LEFT || k == 8) go_up();
    else if (k == KEY_RIGHT || k == '\n') enter_selected();
    else if (k == KEY_F5) { if (!mounted) { mount_attempted = 0; explorer_init(); } else refresh(); }
    else if (k == KEY_F6) switch_volume(1);
    keep_selection_visible(10);
}
static void draw_folder_icon(int x, int y)
{
    /* Classic Windows 2000 yellow folder: raised tab and shaded front lip. */
    draw_rect(x + 1, y + 3, 7, 3, 0x8A5A18);
    draw_rect(x + 2, y + 3, 6, 2, 0xE9C45B);
    draw_rect(x + 1, y + 6, 15, 10, 0x765018);
    draw_rect(x + 2, y + 7, 13, 8, 0xD7A62F);
    draw_rect(x + 2, y + 7, 13, 2, 0xFFE58A);
    draw_rect(x + 3, y + 9, 11, 5, 0xF4CB59);
    draw_rect(x + 1, y + 6, 15, 1, 0xFFF2B2);
    draw_rect(x + 1, y + 15, 15, 1, 0x6D4A16);
}
static void draw_file_icon(int x, int y)
{
    draw_rect(x + 3, y + 1, 10, 14, 0x607080);
    draw_rect(x + 4, y + 2, 8, 12, 0xFFFFFF);
    draw_rect(x + 6, y + 6, 5, 1, 0x4A78A8);
    draw_rect(x + 6, y + 8, 5, 1, 0x4A78A8);
    draw_rect(x + 6, y + 10, 4, 1, 0x4A78A8);
}
static void draw_fit(int x, int y, int max_width, const char *s, uint32_t color)
{
    char tmp[64];
    int n = 0;
    if (max_width < 8) return;
    while (s[n] && n < (int)sizeof(tmp) - 1) {
        tmp[n] = s[n];
        tmp[n + 1] = 0;
        if (measure_string(tmp) > max_width) break;
        ++n;
    }
    tmp[n] = 0;
    draw_string(x, y, tmp, color);
}
static void draw_size(int x, int y, uint32_t value)
{
    char digits[12]; int n = 0, i;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < 10);
    for (i = 0; i < n / 2; ++i) { char t = digits[i]; digits[i] = digits[n - 1 - i]; digits[n - 1 - i] = t; }
    digits[n] = 0;
    draw_string(x, y, digits, 0x000000);
}
static void draw_toolbar_button(int x, int y, int w, const char *label, int enabled)
{
    draw_3d_box(x, y, w, 23, 0xD4D0C8, 0);
    draw_string(x + 8, y + 5, label, enabled ? 0x000000 : 0x808080);
}
static void draw_preview(int x, int y, int w, int h)
{
    int i, top = y + 24;
        int px = x + 12, py = top + 48, col = 0, row = 0;
        draw_toolbar_button(x + 8, top + 5, 52, "Back", 1);
        draw_rect(x + 8, top + 35, w - 16, h - 65, 0xFFFFFF);
        draw_3d_box(x + 8, top + 35, w - 16, h - 65, 0xFFFFFF, 1);
        draw_string(px, py, "Text document preview", 0x000080);
        if (selected >= 0 && selected < count) draw_string(px + 150, py, entries[selected].name, 0x000000);
        py += 22;
        for (i = 0; i < preview_size && row < (h - 105) / 14; ++i) {
            char c = preview[i];
            if (c == '\r') continue;
            if (c == '\n' || col >= (w - 32) / 8) {
                py += 14; px = x + 12; col = 0; ++row;
                if (c == '\n') continue;
            }
            if (c >= 32 && c <= 126) { char one[2] = {c, 0}; draw_string(px, py, one, 0x000000); }
            else if (c == '\t') { px += 24; col += 3; continue; }
            else draw_string(px, py, ".", 0x808080);
            px += 8; ++col;
        }
        draw_rect(x + 6, y + h - 20, w - 12, 18, 0xD4D0C8);
        draw_string(x + 9, y + h - 15, "Read-only preview", 0x000000);
}

/* toolbar glyphs: round green arrow (dir -1 left, 1 right, 0 up) */
static void arrow(int x, int y, int dir, uint32_t c)
{
    for (int i = 0; i < 8; ++i) {
        if (!dir) draw_rect(x + 9 - i, y + i, 2 * i + 2, 1, c);
        else draw_rect(dir < 0 ? x + i : x + 17 - i, y + 8 - i, 1, 2 * i + 2, c);
    }
    if (!dir) draw_rect(x + 6, y + 8, 8, 9, c);
    else draw_rect(dir < 0 ? x + 8 : x, y + 5, 10, 8, c);
}

static void tri(int x, int y, int down)
{
    for (int i = 0; i < 4; ++i) draw_rect(x + i, y + (down ? i : 3 - i), 7 - 2 * i, 1, 0);
}
static void button(int x, int y, int w, int h, int down) { draw_3d_box(x, y, w, h, 0xD4D0C8, down); }

void explorer_draw(int x, int y, int w, int h, int mouse_x, int mouse_y)
{
    static const char *const labels[7] = {"Back", "", "", "Search", "Folders", "History", "Views"};
    int pane = PANE(w), lx = x + 8 + pane, lw = w - 16 - pane, type_x = lx + lw - 106, size_x = type_x - 64;
    int rows = y + 129, bottom = y + h - 27, i;
    char address[140] = "C:\\";

    /* While a menu is open, hovering another menu heading switches it. */
    if (menu_open >= 0 && mouse_y >= y + 26 && mouse_y < y + 45) {
        for (i = 0; i < 6; ++i) {
            if (mouse_x >= menu_x(x, i) - 6 && mouse_x < menu_x(x, i + 1) - 6) {
                menu_open = i; break;
            }
        }
    }
    menu_mouse_x = mouse_x; menu_mouse_y = mouse_y;
    history_start();
    draw_rect(x + 6, y + 26, w - 12, h - 32, 0xD4D0C8);
    if (preview_mode) { draw_preview(x, y, w, h); return; }
    for (i = 0; i < 6; ++i) {
        int tx = menu_x(x, i) - 6;
        int tw = measure_string(menus[i]) + 12;
        int hover = mouse_x >= tx && mouse_x < tx + tw &&
                    mouse_y >= y + 27 && mouse_y < y + 44;
        /* Classic Windows 2000 menu-bar feedback: raise on hover,
           keep the active heading pressed while its drop-down is open. */
        if (hover || i == menu_open)
            draw_3d_box(tx, y + 27, tw, 17, 0xD4D0C8, i == menu_open);
        draw_string(tx + 5, y + 29, menus[i], 0x000000);
    }
    {
        draw_rect(x + 7, y + 51, w - 14, 30, 0xD4D0C8);
        for (i = 0; i < 7; ++i) {
            int on = tb_enabled(i), down = held == i + 1 && on;
            int hover = on && mouse_x >= x + tb_pos(i, w) &&
                        mouse_x < x + tb_pos(i, w) + tb_width(i, w) &&
                        mouse_y >= y + 52 && mouse_y < y + 79;
            int active = (i >= 3 && i <= 5 && panel == i - 2);
            int tx = tb_pos(i, w), tw = tb_width(i, w);
            int bx = x + tx + (down ? 1 : 0), by = y + 52 + (down ? 1 : 0);
            /* Raised Windows 2000 button appears on hover; pressed while held. */
            if (down || active || hover)
                draw_3d_box(x + tx, y + 52, tw, 27, 0xD4D0C8, down || active);
            if (i < 3) {
                arrow(bx + (i ? 5 : 4), by + 4, i == 0 ? -1 : i == 1 ? 1 : 0,
                      on ? (i == 0 ? 0x208020 : 0x000000) : 0x808080);
                if (i == 0 && tw >= 48) draw_string(bx + 25, by + 7, "Back", on ? 0 : 0x808080);
            } else {
                /* Small classic toolbar glyphs: magnifier, folder tree, clock, view list. */
                int gx = bx + 5, gy = by + 5;
                if (i == 3) {
                    draw_3d_box(gx + 1, gy, 10, 10, 0xFFFFFF, 1);
                    draw_rect(gx + 9, gy + 8, 6, 2, 0x000000);
                    draw_rect(gx + 12, gy + 7, 2, 5, 0x000000);
                } else if (i == 4) {
                    draw_folder_icon(gx, gy + 1);
                    draw_rect(gx + 4, gy + 15, 1, 5, 0x000000);
                    draw_rect(gx + 4, gy + 18, 10, 1, 0x000000);
                } else if (i == 5) {
                    draw_3d_box(gx + 1, gy, 15, 15, 0xFFFFFF, 1);
                    draw_rect(gx + 8, gy + 3, 1, 6, 0x000000);
                    draw_rect(gx + 8, gy + 8, 4, 1, 0x000000);
                } else {
                    draw_3d_box(gx, gy + 1, 16, 14, 0xFFFFFF, 1);
                    for (int r = 0; r < 3; ++r) {
                        draw_rect(gx + 3, gy + 4 + r * 4, 2, 2, 0x000000);
                        draw_rect(gx + 7, gy + 4 + r * 4, 6, 1, 0x000000);
                    }
                }
                if (tw >= 60) draw_string(bx + 23, by + 7, labels[i], on ? 0 : 0x808080);
            }
        }
        if (w >= 370) {
            draw_rect(x + 123, y + 55, 1, 21, 0x808080);
            draw_rect(x + 124, y + 55, 1, 21, 0xFFFFFF);
            draw_rect(x + 187, y + 55, 1, 21, 0x808080);
            draw_rect(x + 188, y + 55, 1, 21, 0xFFFFFF);
            draw_rect(x + 251, y + 55, 1, 21, 0x808080);
            draw_rect(x + 252, y + 55, 1, 21, 0xFFFFFF);
        }
        for (i = 0; path[i + 1] && i + 3 < (int)sizeof(address) - 1; ++i) address[i + 3] = path[i + 1] == '/' ? '\\' : path[i + 1];
        address[i + 3] = 0;
        address[0] = (char)('C' + volume_index);
        draw_string(x + 10, y + 90, "Address", 0);
        draw_3d_box(x + 62, y + 87, w - 70, 21, 0xFFFFFF, 1);
        draw_folder_icon(x + 66, y + 89);
        draw_fit(x + 86, y + 90, w - 102, mounted ? address : "My Computer", 0);
        button(x + w - 27, y + 89, 17, 17, held == 8);
        tri(x + w - 22, y + 96, 1);

        /* Windows 2000 Web View task pane. Every element is bounded by
           the actual client height; short windows omit lower sections. */
        if (pane && h > 150) {
            int px = x + 7, pw = pane - 9, py = y + 112;
            int ph = h - 139;
            int textw = pw - 24;
            if (ph < 0) ph = 0;
            draw_rect(px, py, pw, ph, 0xF1F0E8);
            draw_rect(px + pw - 1, py, 1, ph, 0x808080);
            draw_rect(px + pw, py, 1, ph, 0xFFFFFF);
#define SIDE_BAR(yy, caption) do { if ((yy) + 20 <= py + ph) { draw_gradient_bar(px + 5, (yy), pw - 11, 20, 0xDCEAF7, 0xB8D2EA); draw_fit(px + 12, (yy) + 5, textw, (caption), 0x000000); } } while (0)
#define SIDE_TEXT(xx, yy, caption, color) do { if ((yy) + 13 <= py + ph) draw_fit((xx), (yy), px + pw - 10 - (xx), (caption), (color)); } while (0)
            if (panel == P_SEARCH) {
                SIDE_BAR(py + 5, "Search this folder");
                SIDE_TEXT(px + 11, py + 36, "What do you want to search for?", 0x000000);
                if (py + 76 <= py + ph) {
                    int field_x = px + 10, field_y = py + 55, field_w = pw - 21;
                    int text_x = px + 14;
                    draw_3d_box(field_x, field_y, field_w, 21, 0xFFFFFF, 1);
                    draw_fit(text_x, py + 61, pw - 30, query[0] ? query : "All files and folders", query[0] ? 0 : 0x808080);
                    /* 100 Hz system timer: blink the caret at roughly 1 Hz. */
                    if (search_focus && ((timer_get_ticks() / 50) & 1) == 0) {
                        int caret_x = text_x + measure_string(query);
                        int caret_right = field_x + field_w - 4;
                        if (caret_x > caret_right) caret_x = caret_right;
                        if (caret_x < text_x) caret_x = text_x;
                        draw_rect(caret_x, py + 60, 1, 12, 0x000000);
                    }
                }
                SIDE_TEXT(px + 11, py + 86, "Type a name or part of a name.", 0x404040);
                if (py + 132 <= py + ph) {
                    draw_3d_box(px + 10, py + 111, 72, 21, 0xD4D0C8, 0);
                    draw_string(px + 22, py + 117, "Search", 0x000000);
                }
                SIDE_TEXT(px + 11, py + 145, "Results appear in the", 0x404040);
                SIDE_TEXT(px + 11, py + 158, "right pane.", 0x404040);
            } else if (panel == P_FOLDERS) {
                SIDE_BAR(py + 5, "Folders");
                SIDE_TEXT(px + 11, py + 34, "My Computer", 0x000000);
                for (i = 0; i < volume_count && i < 6; ++i) {
                    char d[] = "Local Disk (C:)";
                    int yy = py + 55 + i * 20;
                    d[12] = (char)('C' + i);
                    if (yy + 16 > py + ph) break;
                    draw_icon_16(px + 12, yy, ICON_SYSTEM);
                    SIDE_TEXT(px + 32, yy + 4, d, 0x000000);
                }
                for (i = 0; i < depth && i < 5; ++i) {
                    int yy = py + 55 + (volume_count + i) * 20;
                    if (yy + 16 > py + ph) break;
                    draw_folder_icon(px + 18, yy);
                    SIDE_TEXT(px + 38, yy + 4, directory_names[i], 0x000000);
                }
            } else if (panel == P_HISTORY) {
                SIDE_BAR(py + 5, "History");
                for (i = 0; i < hist_n && i < 10; ++i) {
                    int yy = py + 34 + i * 19;
                    if (yy + 17 > py + ph) break;
                    if (i == hist_pos) draw_rect(px + 8, yy, pw - 17, 17, 0xDCE6F7);
                    draw_folder_icon(px + 12, yy + 1);
                    SIDE_TEXT(px + 32, yy + 4,
                              hist[i].depth ? hist[i].names[hist[i].depth - 1] : "Local Disk",
                              i == hist_pos ? 0x0A246A : 0x000000);
                }
            } else {
                SIDE_BAR(py + 5, depth ? "Folder Tasks" : "My Computer");
                if (py + 64 <= py + ph) {
                    draw_icon_16(px + 12, py + 36, ICON_EXPLORER);
                    SIDE_TEXT(px + 34, py + 40, "Search for files", 0x000080);
                    SIDE_TEXT(px + 34, py + 52, "or folders", 0x000080);
                }
                if (py + 102 <= py + ph) {
                    draw_icon_16(px + 12, py + 70, ICON_EXPLORER);
                    SIDE_TEXT(px + 34, py + 74, "Refresh this", 0x000080);
                    SIDE_TEXT(px + 34, py + 86, "folder", 0x000080);
                }
                SIDE_BAR(py + 111, "See also");
                if (py + 160 <= py + ph) {
                    draw_icon_16(px + 12, py + 143, ICON_SYSTEM);
                    SIDE_TEXT(px + 34, py + 147, "My Computer", 0x000080);
                }
                if (py + 184 <= py + ph) {
                    draw_folder_icon(px + 13, py + 169);
                    SIDE_TEXT(px + 34, py + 171, "Local Disk", 0x000080);
                }
                if (py + 219 <= py + ph) {
                    SIDE_BAR(py + 199, "Details");
                    if (py + 242 <= py + ph) {
                        if (selected >= 0 && selected < count) {
                            SIDE_TEXT(px + 11, py + 226, entries[selected].name, 0x000000);
                            SIDE_TEXT(px + 11, py + 241, is_dir(selected) ? "File Folder" : "File", 0x404040);
                        } else {
                            SIDE_TEXT(px + 11, py + 226, "Select an item to", 0x404040);
                            SIDE_TEXT(px + 11, py + 239, "view its details.", 0x404040);
                        }
                    }
                    if (selected >= 0 && selected < count && !is_dir(selected) && py + 270 <= py + ph) {
                        SIDE_TEXT(px + 11, py + 254, "Size:", 0x404040);
                        draw_size(px + 43, py + 254, entries[selected].size);
                        SIDE_TEXT(px + 11, py + 267, "bytes", 0x404040);
                    }
                }
            }
#undef SIDE_BAR
#undef SIDE_TEXT
        }
        {
            int content_h = h - 135;
            if (content_h < 1) content_h = 1;
            draw_rect(lx, y + 110, lw - 7, content_h, 0xFFFFFF);
        }
        if (!mounted || volume_count == 0) {
            int msg_y = rows + (bottom - rows) / 2 - 12;
            if (msg_y < rows + 4) msg_y = rows + 4;
            draw_string(lx + 12, msg_y, "No drives are available.", 0x404040);
            draw_string(lx + 12, msg_y + 17, "Connect a disk and press F5 to refresh.", 0x606060);
        }
        if (!icons_view && bottom > rows) {
            static const char *const head[3] = {"Name", "Size", "Type"};
            int hx[4] = {lx, size_x, type_x, lx + lw - 16};
            for (i = 0; i < 3; ++i) {
                int down = held == 9 + i;
                button(hx[i], y + 111, hx[i + 1] - hx[i], 18, down);
                draw_string(hx[i] + 6 + down, y + 113 + down, head[i], 0);
                if (sort_col == i) tri(hx[i + 1] - 14, y + 118, sort_dir < 0);
            }
        }
        int cols = columns(w), available_h = bottom - rows;
        int per = available_h > 0 ? (icons_view ? (available_h / 52) * cols : available_h / EX_ROW_HEIGHT) : 0;
        if (per < 0) per = 0;
        for (i = 0; i < per && i + scroll_offset < count; ++i) {
            int n = i + scroll_offset, sel = n == selected;
            if (icons_view) {
                int cx = lx + (i % cols) * 80, cy = rows + (i / cols) * 52;
                char shortname[12];
                copy_text(shortname, entries[n].name, sizeof(shortname));
                int name_width = measure_string(shortname);
                int name_x = name_width <= 70 ? cx + 40 - name_width / 2 : cx + 5;
                if (sel) {
                    int sw = name_width + 6;
                    if (sw > 76) sw = 76;
                    if (sw < 8) sw = 8;
                    draw_rect(cx + 40 - sw / 2, cy + 24, sw, 16, 0x0A246A);
                }
                if (is_dir(n)) draw_folder_icon(cx + 28, cy + 4); else draw_file_icon(cx + 28, cy + 4);
                draw_fit(name_x, cy + 25, name_width <= 70 ? 70 : 70, shortname, sel ? 0xFFFFFF : 0);
                continue;
            }
            int yy = rows + i * EX_ROW_HEIGHT;
            if (sel) { int sw = measure_string(entries[n].name) + 6; int maxsw = size_x - lx - 25; if (sw > maxsw) sw = maxsw; if (sw > 0) draw_rect(lx + 22, yy + 1, sw, EX_ROW_HEIGHT - 2, 0x0A246A); }
            if (is_dir(n)) draw_folder_icon(lx + 4, yy + 1); else draw_file_icon(lx + 4, yy + 1);
            draw_fit(lx + 25, yy + 3, size_x - lx - 29, entries[n].name, sel ? 0xFFFFFF : 0);
            if (!is_dir(n)) { draw_size(size_x + 6, yy + 3, entries[n].size / 1024 + (entries[n].size % 1024 != 0)); draw_string(size_x + 40, yy + 3, "KB", 0); }
            draw_string(type_x + 6, yy + 3, is_dir(n) ? "File Folder" : "File", 0);
        }
        draw_rect(x + w - 24, rows, 16, bottom - rows, 0xEAE8E3);
        button(x + w - 24, rows, 16, 16, held == 12); tri(x + w - 20, rows + 6, 0);
        button(x + w - 24, bottom - 16, 16, 16, held == 13); tri(x + w - 20, bottom - 10, 1);
        draw_3d_box(x + 6, y + h - 24, w - 12, 19, 0xD4D0C8, 1);
        draw_size(x + 11, y + h - 21, (uint32_t)count);
        draw_string(x + 40, y + h - 21, "object(s)", 0);
        draw_fit(x + 110, y + h - 21, w - 146, status, 0);
    }
    if (menu_open >= 0) {
        int mx = menu_drop_x(x, w, menu_open);
        int mw = w - (mx - x) - 8;
        if (mw > 160) mw = 160;
        if (mw < 92) mw = 92;
        int mh = item_count[menu_open] * 20 + 6;
        if (y + 45 + mh > y + h - 25) mh = y + h - 25 - (y + 45);
        if (mh < 22) mh = 22;
        draw_3d_box(mx, y + 45, mw, mh, 0xD4D0C8, 0);
        for (i = 0; i < item_count[menu_open] && y + 50 + i * 20 < y + 45 + mh - 3; ++i) {
            int iy = y + 48 + i * 20;
            int hover = mouse_x >= mx + 3 && mouse_x < mx + mw - 3 && mouse_y >= iy && mouse_y < iy + 19;
            if (hover) draw_rect(mx + 3, iy, mw - 6, 19, 0x0A246A);
            draw_fit(mx + 18, iy + 3, mw - 25, items[menu_open][i],
                     menu_open == 1 ? (hover ? 0xFFFFFF : 0x808080) : (hover ? 0xFFFFFF : 0x000000));
        }
    }
}
