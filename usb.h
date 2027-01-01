#ifndef USB_H
#define USB_H
#include <stdint.h>
void usb_init(void);
void usb_poll(void);
int  usb_disk_count(void);
uint32_t usb_disk_sectors(int unit);
int  usb_disk_read(int unit, uint32_t lba, uint32_t count, void* out);
extern char usb_log[10][48];
extern int usb_log_lines;
#endif
