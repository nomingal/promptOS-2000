#ifndef PROMPTOS_FAT32_H
#define PROMPTOS_FAT32_H

#include <stdint.h>
#include "blockdev.h"

#define FAT32_NAME_MAX 256
#define FAT32_ATTR_DIRECTORY 0x10
#define FAT32_ATTR_VOLUME_ID 0x08

/* Mounted, validated FAT32 volume. All LBAs are absolute device LBAs. */
typedef struct {
    uint8_t device;
    uint8_t partition_index;
    uint8_t sectors_per_cluster;
    uint8_t fat_count;
    uint32_t partition_start;
    uint32_t total_sectors;
    uint32_t fat_start;
    uint32_t fat_sectors;
    uint32_t data_start;
    uint32_t cluster_count;
    uint32_t root_cluster;
} fat32_volume_t;

typedef struct {
    char name[FAT32_NAME_MAX];
    uint8_t attributes;
    uint32_t first_cluster;
    uint32_t size;
} fat32_dirent_t;

/* Returns 0 on success, -1 when the partition is not a supported FAT32 volume. */
int fat32_mount(uint8_t device, int partition_index, fat32_volume_t *volume);

/* directory_cluster=0 selects the root directory. Returns entries copied or -1. */
int fat32_list_directory(const fat32_volume_t *volume,
                         uint32_t directory_cluster,
                         fat32_dirent_t *entries, int capacity);

/* Finds an 8.3 path (for example "DOCS/README.TXT"). Paths may start with '/'.
 * Returns 0 on success and -1 when a component is absent or is not a directory.
 */
int fat32_find_path(const fat32_volume_t *volume, const char *path,
                    fat32_dirent_t *entry);

/* Reads a complete file. Returns its byte size, or -1 on error/short buffer. */
int fat32_read_file(const fat32_volume_t *volume,
                    const fat32_dirent_t *entry,
                    void *buffer, uint32_t capacity);

#endif
