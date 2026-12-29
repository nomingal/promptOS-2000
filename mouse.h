#ifndef MOUSE_H
#define MOUSE_H

#include <stdint.h>

extern volatile int mouse_x;
extern volatile int mouse_y;
extern volatile uint8_t mouse_buttons;
extern volatile int ui_dirty;

void mouse_init(void);

#endif
