#ifndef PROMPTOS_BLOCKDEV_H
#define PROMPTOS_BLOCKDEV_H
#include <stdint.h>
#define BLOCK_SECTOR_SIZE 512
#define BLOCK_MAX_DEVICES 4
#define PARTITION_MAX 4
typedef struct { uint8_t present, drive; uint32_t sector_count; char model[41]; } block_device_t;
typedef struct { uint8_t present, type, bootable; uint32_t first_lba, sector_count; } partition_t;
void storage_init(void);
int block_device_count(void);
const block_device_t *block_device_get(int index);
int block_read(uint8_t device, uint32_t lba, uint8_t count, void *buffer);
int block_write(uint8_t device, uint32_t lba, uint8_t count, const void *buffer);
int partition_scan(uint8_t device);
int partition_count(uint8_t device);
const partition_t *partition_get(uint8_t device, int index);
#endif
