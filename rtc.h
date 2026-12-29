#ifndef RTC_H
#define RTC_H

#include <stdint.h>

typedef struct {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t day;
    uint8_t month;
    uint16_t year;
} rtc_time_t;

void rtc_read(rtc_time_t* t);
void timer_init(uint32_t freq_hz);
uint32_t timer_get_ticks(void);

#endif
