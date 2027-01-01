#include "rtc.h"
#include "ports.h"
#include "idt.h"
#include "mouse.h"

static volatile uint32_t system_ticks = 0;
static uint8_t last_minute = 255;

static inline uint32_t irq_save_disable(void) {
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint32_t flags) {
    __asm__ volatile("pushl %0; popfl" : : "r"(flags) : "memory", "cc");
}

static uint8_t cmos_read_reg(uint8_t reg) {
    uint32_t flags = irq_save_disable();
    outb(0x70, reg);
    uint8_t val = inb(0x71);
    irq_restore(flags);
    return val;
}

static int cmos_updating(void) {
    return (cmos_read_reg(0x0A) & 0x80) != 0;
}

static uint8_t bcd_to_bin(uint8_t val) {
    return ((val / 16) * 10) + (val & 0x0F);
}

void rtc_read(rtc_time_t* t) {
    uint8_t sec, min, hour, day, month, year, reg_b;
    uint8_t last_sec, last_min, last_hour, last_day, last_month, last_year;

    while (cmos_updating());
    sec = cmos_read_reg(0x00);
    min = cmos_read_reg(0x02);
    hour = cmos_read_reg(0x04);
    day = cmos_read_reg(0x07);
    month = cmos_read_reg(0x08);
    year = cmos_read_reg(0x09);

    do {
        last_sec = sec; last_min = min; last_hour = hour;
        last_day = day; last_month = month; last_year = year;

        while (cmos_updating());
        sec = cmos_read_reg(0x00);
        min = cmos_read_reg(0x02);
        hour = cmos_read_reg(0x04);
        day = cmos_read_reg(0x07);
        month = cmos_read_reg(0x08);
        year = cmos_read_reg(0x09);
    } while (sec != last_sec || min != last_min || hour != last_hour ||
             day != last_day || month != last_month || year != last_year);

    reg_b = cmos_read_reg(0x0B);

    if (!(reg_b & 0x04)) {
        sec = bcd_to_bin(sec);
        min = bcd_to_bin(min);
        hour = ((hour & 0x80) ? 0x80 : 0) | bcd_to_bin(hour & 0x7F);
        day = bcd_to_bin(day);
        month = bcd_to_bin(month);
        year = bcd_to_bin(year);
    }

    if (!(reg_b & 0x02) && (hour & 0x80)) {
        hour = ((hour & 0x7F) + 12) % 24;
    }

    t->second = sec;
    t->minute = min;
    t->hour = hour;
    t->day = day;
    t->month = month;
    t->year = 2000 + year;
}

static void timer_callback(registers_t* regs) {
    (void)regs;
    system_ticks++;

    if ((system_ticks % 100) == 0 && !cmos_updating()) {
        uint8_t min = cmos_read_reg(0x02);
        if (min != last_minute) {
            last_minute = min;
            ui_dirty = 1;
        }
    }
}

void timer_init(uint32_t freq_hz) {
    register_interrupt_handler(32, timer_callback);
    uint32_t divisor = 1193180 / freq_hz;
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
}

/* TSC rate in MHz from CPUID 0x16 (the PIT is often gated on new Intel PCs) */
static uint32_t tsc_mhz(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 0x16) return 2000;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16), "c"(0));
    return (a & 0xFFFF) ? (a & 0xFFFF) : 2000;
}

uint32_t timer_get_ticks(void) {
    extern int polled_mode;
    if (polled_mode) {
        static uint32_t per_tick;
        uint32_t lo, hi, q, r;
        if (!per_tick) per_tick = tsc_mhz() * 10000; /* 10 ms */
        __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
        hi %= per_tick;
        __asm__ volatile("divl %4" : "=a"(q), "=d"(r) : "a"(lo), "d"(hi), "rm"(per_tick));
        return q;
    }
    return system_ticks;
}
