#include "keyboard.h"
#include "idt.h"
#include "ports.h"
#include "mouse.h"

#define KBD_QUEUE_SIZE 64

static volatile int kbd_queue[KBD_QUEUE_SIZE];
static volatile int q_head = 0;
static volatile int q_tail = 0;
static int shift_pressed = 0;
static int ctrl_pressed = 0;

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

static void keyboard_callback(registers_t* regs) {
    (void)regs;
    uint8_t status = inb(0x64);
    if ((status & 0x01) == 0) return;

    uint8_t scancode = inb(0x60);
    if (status & 0x20) return;

    static int extended = 0;
    if (scancode == 0xE0) { extended = 1; return; }
    int ext = extended;
    extended = 0;
    if (ext && (scancode & 0x7F) == 0x2A) return;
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

    if (scancode & 0x80) return;

    int key = shift_pressed ? scancode_upper[scancode] : scancode_lower[scancode];
    switch (scancode) {
        case 0x4B: key = KEY_LEFT; break;
        case 0x4D: key = KEY_RIGHT; break;
        case 0x48: key = KEY_UP; break;
        case 0x50: key = KEY_DOWN; break;
        case 0x47: key = KEY_HOME; break;
        case 0x4F: key = KEY_END; break;
        case 0x53: key = KEY_DEL; break;
        case 0x3F: key = KEY_F5; break;
    }
    if (key) keyboard_push_key(key | (shift_pressed ? KEY_SHIFT : 0) | (ctrl_pressed ? KEY_CTRL : 0));
}

void keyboard_init(void) {
    q_head = 0;
    q_tail = 0;
    register_interrupt_handler(33, keyboard_callback);
}
