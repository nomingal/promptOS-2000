#include "mouse.h"
#include "idt.h"
#include "ports.h"
#include "graphics.h"

volatile int mouse_x = 512;
volatile int mouse_y = 384;
volatile uint8_t mouse_buttons = 0;
volatile int ui_dirty = 1;

static uint8_t mouse_cycle = 0;
static uint8_t mouse_packet[3];

static void mouse_wait_write(void) {
    int timeout = 100000;
    while (timeout--) {
        if ((inb(0x64) & 2) == 0) return;
    }
}

static void mouse_wait_read(void) {
    int timeout = 100000;
    while (timeout--) {
        if ((inb(0x64) & 1) == 1) return;
    }
}

static void mouse_write(uint8_t data) {
    mouse_wait_write();
    outb(0x64, 0xD4);
    mouse_wait_write();
    outb(0x60, data);
}

static uint8_t mouse_read(void) {
    mouse_wait_read();
    return inb(0x60);
}

static void mouse_callback(registers_t* regs) {
    (void)regs;
    uint8_t status = inb(0x64);
    if ((status & 0x01) == 0) return;

    uint8_t data = inb(0x60);
    if ((status & 0x20) == 0) return;

    if (mouse_cycle == 0) {
        if ((data & 0x08) == 0) return;
        mouse_packet[0] = data;
        mouse_cycle = 1;
    } else if (mouse_cycle == 1) {
        mouse_packet[1] = data;
        mouse_cycle = 2;
    } else if (mouse_cycle == 2) {
        mouse_packet[2] = data;
        mouse_cycle = 0;

        uint8_t flags = mouse_packet[0];
        if (flags & 0xC0) return;

        int dx = (int)mouse_packet[1];
        int dy = (int)mouse_packet[2];

        if (flags & 0x10) dx |= 0xFFFFFF00;
        if (flags & 0x20) dy |= 0xFFFFFF00;

        mouse_x += dx;
        mouse_y -= dy;

        if (mouse_x < 0) mouse_x = 0;
        if (mouse_y < 0) mouse_y = 0;
        if (screen_w > 0 && mouse_x >= (int)screen_w) mouse_x = (int)screen_w - 1;
        if (screen_h > 0 && mouse_y >= (int)screen_h) mouse_y = (int)screen_h - 1;

        mouse_buttons = flags & 0x07;
        ui_dirty = 1;
    }
}

uint8_t ps2_status, ps2_config, ps2_ack;   /* shown by the on-screen diagnostic */

/* UEFI firmware may leave the keyboard port off or not scanning */
static void ps2_keyboard_enable(void) {
    ps2_status = inb(0x64);
    if (ps2_status == 0xFF) return;                  /* no i8042 controller */
    mouse_wait_write(); outb(0x64, 0xAD);            /* both ports off while configuring */
    mouse_wait_write(); outb(0x64, 0xA7);
    for (int n = 0; n < 64 && (inb(0x64) & 1); n++) inb(0x60);
    mouse_wait_write(); outb(0x64, 0x20);
    mouse_wait_read();  ps2_config = inb(0x60);
    ps2_config = (ps2_config & ~0x30) | 0x41;        /* clocks on, translation on */
    mouse_wait_write(); outb(0x64, 0x60);
    mouse_wait_write(); outb(0x60, ps2_config);
    mouse_wait_write(); outb(0x64, 0xAE);
    mouse_wait_write(); outb(0x60, 0xF4);            /* keyboard: start scanning */
    ps2_ack = mouse_read();                          /* 0xFA = keyboard answered */
}

void mouse_init(void) {
    ps2_keyboard_enable();
    mouse_wait_write();
    outb(0x64, 0xA8);
    mouse_wait_write();
    outb(0x64, 0xAE);   /* keyboard port */

    mouse_wait_write();
    outb(0x64, 0x20);
    mouse_wait_read();
    uint8_t status = inb(0x60);
    status |= 0x02;
    status &= ~0x30;
    status |= 0x41;   /* both ports on, keyboard IRQ, scancode set 1 translation */

    mouse_wait_write();
    outb(0x64, 0x60);
    mouse_wait_write();
    outb(0x60, status);

    mouse_write(0xF6);
    mouse_read();

    mouse_write(0xF4);
    mouse_read();

    for (int n = 0; n < 64 && (inb(0x64) & 1); n++) {
        inb(0x60);
    }

    register_interrupt_handler(44, mouse_callback);
}
