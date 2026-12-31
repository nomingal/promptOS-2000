#include <stdint.h>
#include "fat32.h"

#define FAT32_EOC_MIN 0x0FFFFFF8UL
#define FAT32_BAD_CLUSTER 0x0FFFFFF7UL
#define FAT32_RESERVED_MIN 0x0FFFFFF0UL
#define FAT32_CLUSTER_MASK 0x0FFFFFFFUL

static uint8_t fat_sector_buffer[BLOCK_SECTOR_SIZE] __attribute__((aligned(2)));
static uint8_t data_sector_buffer[BLOCK_SECTOR_SIZE] __attribute__((aligned(2)));

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int is_power_of_two(uint32_t value)
{
    return value && !(value & (value - 1));
}

static int valid_cluster(const fat32_volume_t *v, uint32_t cluster)
{
    return cluster >= 2 && cluster < v->cluster_count + 2;
}

static int read_cluster_sector(const fat32_volume_t *v,
                               uint32_t cluster, uint32_t sector_offset,
                               uint8_t *buffer)
{
    uint32_t lba;

    if (!valid_cluster(v, cluster) ||
        sector_offset >= v->sectors_per_cluster) {
        return -1;
    }

    lba = v->data_start +
          (cluster - 2) * (uint32_t)v->sectors_per_cluster + sector_offset;
    if (lba < v->partition_start ||
        lba >= v->partition_start + v->total_sectors) {
        return -1;
    }

    return block_read(v->device, lba, 1, buffer);
}

static int next_cluster(const fat32_volume_t *v, uint32_t cluster,
                        uint32_t *next)
{
    uint32_t fat_offset;
    uint32_t fat_sector;
    uint32_t entry_offset;
    uint32_t value;

    if (!valid_cluster(v, cluster) || !next) {
        return -1;
    }

    fat_offset = cluster * 4;
    fat_sector = fat_offset / BLOCK_SECTOR_SIZE;
    entry_offset = fat_offset % BLOCK_SECTOR_SIZE;
    if (fat_sector >= v->fat_sectors) {
        return -1;
    }

    if (block_read(v->device, v->fat_start + fat_sector, 1,
                   fat_sector_buffer) < 0) {
        return -1;
    }

    value = read_le32(&fat_sector_buffer[entry_offset]) & FAT32_CLUSTER_MASK;
    if (value >= FAT32_EOC_MIN) {
        *next = 0;
        return 0;
    }
    if (value == FAT32_BAD_CLUSTER || value >= FAT32_RESERVED_MIN ||
        !valid_cluster(v, value)) {
        return -1;
    }

    *next = value;
    return 0;
}

int fat32_mount(uint8_t device, int partition_index, fat32_volume_t *volume)
{
    const partition_t *partition;
    const block_device_t *disk;
    uint8_t boot[BLOCK_SECTOR_SIZE] __attribute__((aligned(2)));
    uint32_t total_sectors;
    uint32_t fat_sectors;
    uint32_t data_sectors;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t reserved_sectors;
    uint32_t fat_count;
    uint32_t sectors_per_cluster;
    uint32_t fat_area;
    uint32_t data_start;
    uint32_t bytes_per_sector;

    if (!volume || partition_index < 0 ||
        partition_index >= partition_count(device)) {
        return -1;
    }

    partition = partition_get(device, partition_index);
    disk = 0;
    {
        int i;
        for (i = 0; i < block_device_count(); ++i) {
            const block_device_t *candidate = block_device_get(i);
            if (candidate && candidate->drive == device) {
                disk = candidate;
                break;
            }
        }
    }
    if (!partition || !disk ||
        (partition->type != 0x0B && partition->type != 0x0C) ||
        partition->sector_count < 1) {
        return -1;
    }

    if (block_read(device, partition->first_lba, 1, boot) < 0 ||
        boot[510] != 0x55 || boot[511] != 0xAA) {
        return -1;
    }

    bytes_per_sector = read_le16(&boot[11]);
    sectors_per_cluster = boot[13];
    reserved_sectors = read_le16(&boot[14]);
    fat_count = boot[16];
    total_sectors = read_le16(&boot[19]);
    if (!total_sectors) {
        total_sectors = read_le32(&boot[32]);
    }
    fat_sectors = read_le32(&boot[36]);
    root_cluster = read_le32(&boot[44]) & FAT32_CLUSTER_MASK;

    if (bytes_per_sector != BLOCK_SECTOR_SIZE ||
        !is_power_of_two(sectors_per_cluster) ||
        sectors_per_cluster > 128 || reserved_sectors == 0 ||
        fat_count == 0 || fat_count > 2 || fat_sectors == 0 ||
        total_sectors == 0 || total_sectors > partition->sector_count ||
        partition->first_lba >= disk->sector_count ||
        total_sectors > disk->sector_count - partition->first_lba ||
        read_le16(&boot[17]) != 0 || read_le16(&boot[22]) != 0 ||
        read_le16(&boot[42]) != 0) {
        return -1;
    }

    fat_area = fat_count * fat_sectors;
    if (reserved_sectors > total_sectors ||
        fat_area > total_sectors - reserved_sectors) {
        return -1;
    }

    data_sectors = total_sectors - reserved_sectors - fat_area;
    cluster_count = data_sectors / sectors_per_cluster;
    /* FAT32 is defined for at least 65,525 data clusters. */
    if (cluster_count < 65525 || cluster_count > 0x0FFFFFEDUL ||
        fat_sectors < ((cluster_count + 2) * 4 + 511) / 512 ||
        root_cluster < 2 || root_cluster >= cluster_count + 2) {
        return -1;
    }

    data_start = partition->first_lba + reserved_sectors + fat_area;
    if (data_start < partition->first_lba ||
        data_start >= partition->first_lba + total_sectors) {
        return -1;
    }

    volume->device = device;
    volume->partition_index = (uint8_t)partition_index;
    volume->sectors_per_cluster = (uint8_t)sectors_per_cluster;
    volume->fat_count = (uint8_t)fat_count;
    volume->partition_start = partition->first_lba;
    volume->total_sectors = total_sectors;
    volume->fat_start = partition->first_lba + reserved_sectors;
    volume->fat_sectors = fat_sectors;
    volume->data_start = data_start;
    volume->cluster_count = cluster_count;
    volume->root_cluster = root_cluster;
    return 0;
}

static void make_short_name(const uint8_t *raw, char *out)
{
    int i, pos = 0, base_end = 8, ext_end = 11;
    while (base_end > 0 && raw[base_end - 1] == ' ') --base_end;
    while (ext_end > 8 && raw[ext_end - 1] == ' ') --ext_end;
    for (i = 0; i < base_end && pos < FAT32_NAME_MAX - 1; ++i) {
        char c = (char)raw[i];
        if (i == 0 && c == (char)0x05) c = (char)0xE5;
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        out[pos++] = c;
    }
    if (ext_end > 8 && pos < FAT32_NAME_MAX - 1) {
        out[pos++] = '.';
        for (i = 8; i < ext_end && pos < FAT32_NAME_MAX - 1; ++i) {
            char c = (char)raw[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            out[pos++] = c;
        }
    }
    out[pos] = '\0';
}

static uint8_t lfn_checksum(const uint8_t *name)
{
    uint8_t sum = 0;
    int i;
    for (i = 0; i < 11; ++i)
        sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + name[i]);
    return sum;
}

static void lfn_reset(char *name, int *valid, uint8_t *checksum)
{
    int i;
    for (i = 0; i < FAT32_NAME_MAX; ++i) name[i] = 0;
    *valid = 0;
    *checksum = 0;
}

static void lfn_add(const uint8_t *raw, char *name, int *valid,
                    uint8_t *checksum)
{
    static const uint8_t offsets[13] = {
        1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30
    };
    uint8_t order = raw[0] & 0x1F;
    int i;
    if (raw[0] & 0x40) {
        lfn_reset(name, valid, checksum);
        if (order == 0 || order > 20) return;
        *valid = 1;
        *checksum = raw[13];
    }
    if (!*valid || order == 0 || order > 20 || raw[13] != *checksum) {
        *valid = 0;
        return;
    }
    for (i = 0; i < 13; ++i) {
        uint16_t ch = read_le16(&raw[offsets[i]]);
        uint32_t pos = (uint32_t)(order - 1) * 13 + (uint32_t)i;
        if (pos >= FAT32_NAME_MAX - 1) continue;
        if (ch == 0x0000 || ch == 0xFFFF) name[pos] = '\0';
        else name[pos] = ch < 0x80 ? (char)ch : '?';
    }
    name[FAT32_NAME_MAX - 1] = '\0';
}

int fat32_list_directory(const fat32_volume_t *v,
                         uint32_t directory_cluster,
                         fat32_dirent_t *entries, int capacity)
{
    uint32_t cluster, visited;
    int count = 0, lfn_valid = 0;
    uint8_t lfn_sum = 0;
    char lfn_name[FAT32_NAME_MAX];

    if (!v || !entries || capacity < 0) return -1;
    if (directory_cluster == 0) directory_cluster = v->root_cluster;
    if (!valid_cluster(v, directory_cluster)) return -1;
    lfn_reset(lfn_name, &lfn_valid, &lfn_sum);

    cluster = directory_cluster;
    for (visited = 0; visited < v->cluster_count; ++visited) {
        uint32_t sector;
        for (sector = 0; sector < v->sectors_per_cluster; ++sector) {
            uint32_t offset;
            if (read_cluster_sector(v, cluster, sector, data_sector_buffer) < 0)
                return -1;
            for (offset = 0; offset < BLOCK_SECTOR_SIZE; offset += 32) {
                const uint8_t *raw = &data_sector_buffer[offset];
                uint8_t attr = raw[11];
                uint32_t first;
                if (raw[0] == 0x00) return count;
                if (raw[0] == 0xE5) {
                    lfn_reset(lfn_name, &lfn_valid, &lfn_sum);
                    continue;
                }
                if (attr == 0x0F) {
                    lfn_add(raw, lfn_name, &lfn_valid, &lfn_sum);
                    continue;
                }
                if (attr & FAT32_ATTR_VOLUME_ID) {
                    lfn_reset(lfn_name, &lfn_valid, &lfn_sum);
                    continue;
                }
                /* Dot entries are navigation metadata, not user files. */
                if (raw[0] == '.' && (raw[1] == ' ' || raw[1] == '.')) {
                    lfn_reset(lfn_name, &lfn_valid, &lfn_sum);
                    continue;
                }
                if (count >= capacity) return count;
                first = ((uint32_t)read_le16(&raw[20]) << 16) |
                        read_le16(&raw[26]);
                entries[count].attributes = attr;
                entries[count].first_cluster = first & FAT32_CLUSTER_MASK;
                entries[count].size = read_le32(&raw[28]);
                if (lfn_valid && lfn_sum == lfn_checksum(raw)) {
                    int n = 0;
                    while (n < FAT32_NAME_MAX - 1 && lfn_name[n]) {
                        entries[count].name[n] = lfn_name[n];
                        ++n;
                    }
                    entries[count].name[n] = '\0';
                    if (n == 0) make_short_name(raw, entries[count].name);
                } else {
                    make_short_name(raw, entries[count].name);
                }
                ++count;
                lfn_reset(lfn_name, &lfn_valid, &lfn_sum);
            }
        }
        {
            uint32_t next;
            if (next_cluster(v, cluster, &next) < 0) return -1;
            if (next == 0) return count;
            cluster = next;
        }
    }
    return -1; /* cyclic or impossibly long directory chain */
}

static char ascii_upper(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - ('a' - 'A'));
    return c;
}

static int name_equal(const char *a, const char *b)
{
    while (*a && *b) {
        if (ascii_upper(*a) != ascii_upper(*b)) return 0;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

int fat32_find_path(const fat32_volume_t *v, const char *path,
                    fat32_dirent_t *result)
{
    uint32_t directory;
    const char *p;
    static fat32_dirent_t entries[128];

    if (!v || !path || !result) return -1;
    p = path;
    while (*p == '/') ++p;
    directory = v->root_cluster;

    if (!*p) {
        result->name[0] = '/';
        result->name[1] = '\0';
        result->attributes = FAT32_ATTR_DIRECTORY;
        result->first_cluster = v->root_cluster;
        result->size = 0;
        return 0;
    }

    while (*p) {
        char component[FAT32_NAME_MAX];
        int n = 0;
        int count, i, found = 0;
        fat32_dirent_t selected;

        while (*p && *p != '/') {
            if (n >= FAT32_NAME_MAX - 1) return -1;
            component[n++] = *p++;
        }
        component[n] = '\0';
        while (*p == '/') ++p;
        if (!n || name_equal(component, ".")) continue;
        if (name_equal(component, "..")) return -1; /* parent traversal not exposed */

        count = fat32_list_directory(v, directory, entries,
                                     (int)(sizeof(entries) / sizeof(entries[0])));
        if (count < 0) return -1;
        for (i = 0; i < count; ++i) {
            if (name_equal(component, entries[i].name)) {
                selected = entries[i];
                found = 1;
                break;
            }
        }
        if (!found) return -1;

        if (*p) {
            if (!(selected.attributes & FAT32_ATTR_DIRECTORY) ||
                !valid_cluster(v, selected.first_cluster)) return -1;
            directory = selected.first_cluster;
        } else {
            *result = selected;
            return 0;
        }
    }
    return -1;
}

int fat32_read_file(const fat32_volume_t *v,
                    const fat32_dirent_t *entry,
                    void *buffer, uint32_t capacity)
{
    uint8_t *out = (uint8_t *)buffer;
    uint32_t remaining;
    uint32_t cluster;
    uint32_t visited = 0;
    uint32_t copied = 0;

    if (!v || !entry || (!buffer && entry->size) ||
        (entry->attributes & FAT32_ATTR_DIRECTORY) ||
        entry->size > capacity || entry->size > 0x7FFFFFFFUL) {
        return -1;
    }
    if (entry->size == 0) return 0;
    if (!valid_cluster(v, entry->first_cluster)) return -1;

    remaining = entry->size;
    cluster = entry->first_cluster;
    while (remaining && visited < v->cluster_count) {
        uint32_t s;
        for (s = 0; s < v->sectors_per_cluster && remaining; ++s) {
            uint32_t amount = remaining < BLOCK_SECTOR_SIZE ?
                              remaining : BLOCK_SECTOR_SIZE;
            if (read_cluster_sector(v, cluster, s, data_sector_buffer) < 0)
                return -1;
            {
                uint32_t i;
                for (i = 0; i < amount; ++i) out[copied + i] = data_sector_buffer[i];
            }
            copied += amount;
            remaining -= amount;
        }
        ++visited;
        if (remaining) {
            uint32_t next;
            if (next_cluster(v, cluster, &next) < 0 || next == 0) return -1;
            cluster = next;
        }
    }

    return remaining == 0 ? (int)copied : -1;
}
