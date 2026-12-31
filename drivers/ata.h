#ifndef PROMPTOS_ATA_H
#define PROMPTOS_ATA_H
#include <stdint.h>
#include "../fs/blockdev.h"
int ata_init_devices(block_device_t *devices, int max_devices);
int ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count, void *buffer);
int ata_write_sectors(uint8_t drive, uint32_t lba, uint8_t count, const void *buffer);
#endif
