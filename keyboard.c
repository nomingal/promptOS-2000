#include "keyboard.h"
#include "idt.h"
#include "ports.h"
#include "graphics.h"
#include "mouse.h"

#define KBD_QUEUE_SIZE 64

static volatile int kbd_queue[KBD_QUEUE_SIZE];
static volatile int q_head = 0;
static volatile int q_tail = 0;
static int shift_pressed = 0;
static int ctrl_pressed = 0;
static int caps_lock = 0;

static const char scancode_lower[128] = {
    0, 27, '1','2','3','4','5','6','7','8','9','0','-','=','\b',
    '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
    0, 'a','s','d','f','g','h','j','k','l',';','\'','`',
    0, '\\','z','x','c','v','b','n','m',',','.','/', 0,
    '*', 0, ' ', 0
};

static const char scancode_upper[128] = {
    0, 27, '!','@','#','$','%','^','&','*','(',')','_','+','\b',
    '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
    0, 'A','S','D','F','G','H','J','K','L',':','"','~',
    0, '|','Z','X','C','V','B','N','M','<','>','?', 0,
    '*', 0, ' ', 0
};

static void keyboard_push_key(int c) {
    int next = (q_head + 1) % KBD_QUEUE_SIZE;
    if (next != q_tail) {
        kbd_queue[q_head] = c;
        q_head = next;
        ui_dirty = 1;
    }
}

int keyboard_shift_down(void) { return shift_pressed; }
int keyboard_ctrl_down(void) { return ctrl_pressed; }
int mouse_x_now(void) { return mouse_x; }
int mouse_y_now(void) { return mouse_y; }

int keyboard_pop_key(void) {
    if (q_head == q_tail) return 0;
    int c = kbd_queue[q_tail];
    q_tail = (q_tail + 1) % KBD_QUEUE_SIZE;
    return c;
}

void keyboard_scancode(uint8_t scancode) {
    static int extended = 0;
    if (scancode == 0xE0) { extended = 1; return; }
    int ext = extended;
    extended = 0;
    if (ext && (scancode & 0x7F) == 0x2A) return;

    static int mouse_keys = 0;
    if (scancode == 0x42) { mouse_keys = !mouse_keys; mouse_buttons = 0; return; } /* F8 */
    if (mouse_keys) {
        uint8_t code = scancode & 0x7F;
        int down = !(scancode & 0x80), step = shift_pressed ? 2 : 16;
        if (code == 0x1C || code == 0x39) { /* Enter = left, Space = right */
            mouse_buttons = down ? (code == 0x1C ? 1 : 2) : 0;
            ui_dirty = 1;
            return;
        }
        if (ext && (code == 0x48 || code == 0x50 || code == 0x4B || code == 0x4D)) {
            if (down) {
                int x = mouse_x + (code == 0x4B ? -step : code == 0x4D ? step : 0);
                int y = mouse_y + (code == 0x48 ? -step : code == 0x50 ? step : 0);
                if (x >= 0 && x < (int)screen_w) mouse_x = x;
                if (y >= 0 && y < (int)screen_h) mouse_y = y;
                ui_dirty = 1;
            }
            return;
        }
    }
    /* Windows/Meta keys act on release, so key repeat does not flicker the menu */
    if (ext && (scancode == 0xDB || scancode == 0xDC)) { keyboard_push_key(KEY_META); return; }
    if (ext && (scancode == 0x5B || scancode == 0x5C)) return;
    if ((scancode & 0x7F) == 0x1D) { ctrl_pressed = !(scancode & 0x80); return; }

    if (scancode == 0x2A || scancode == 0x36) {
        shift_pressed = 1;
        return;
    }
    if (scancode == 0xAA || scancode == 0xB6) {
        shift_pressed = 0;
        return;
    }
    if (scancode == 0x3A) {
        caps_lock = !caps_lock;
        return;
    }

    if (scancode & 0x80) return;

    char lo = scancode_lower[scancode];
    int is_alpha = (lo >= 'a' && lo <= 'z');
    int use_upper = is_alpha ? (shift_pressed ^ caps_lock) : shift_pressed;
    int key = use_upper ? scancode_upper[scancode] : lo;

    if (ext) {
        switch (scancode) {
            case 0x35: key = '/'; break;
            case 0x4B: key = KEY_LEFT; break;
            case 0x4D: key = KEY_RIGHT; break;
            case 0x48: key = KEY_UP; break;
            case 0x50: key = KEY_DOWN; break;
            case 0x47: key = KEY_HOME; break;
            case 0x4F: key = KEY_END; break;
            case 0x53: key = KEY_DEL; break;
        }
    } else {
        switch (scancode) {
            case 0x3F: key = KEY_F5; break;
            case 0x40: key = KEY_F6; break;
            case 0x47: key = '7'; break;
            case 0x48: key = '8'; break;
            case 0x49: key = '9'; break;
            case 0x4A: key = '-'; break;
            case 0x4B: key = '4'; break;
            case 0x4C: key = '5'; break;
            case 0x4D: key = '6'; break;
            case 0x4E: key = '+'; break;
            case 0x4F: key = '1'; break;
            case 0x50: key = '2'; break;
            case 0x51: key = '3'; break;
            case 0x52: key = '0'; break;
            case 0x53: key = '.'; break;
        }
    }

    if (key) keyboard_push_key(key | (shift_pressed ? KEY_SHIFT : 0) | (ctrl_pressed ? KEY_CTRL : 0));
}

static void keyboard_callback(registers_t* regs) {
    (void)regs;
    uint8_t status = inb(0x64);
    if ((status & 0x01) == 0) return;
    uint8_t scancode = inb(0x60);
    if (status & 0x20) return;
    keyboard_scancode(scancode);
}

void keyboard_init(void) {
    q_head = 0;
    q_tail = 0;
    register_interrupt_handler(33, keyboard_callback);
}
