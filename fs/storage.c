#include <stdint.h>
#include "blockdev.h"
#include "fat32.h"
#include "../drivers/ata.h"
#include "../ports.h"
#include "../usb.h"

#define USB_DRIVE 0x40   /* 0x40.. = USB, 0x80.. = BIOS, below = ATA */

static void serial_init(void)
{
    outb(0x3F9, 0);
    outb(0x3FB, 0x80);
    outb(0x3F8, 3);
    outb(0x3F9, 0);
    outb(0x3FB, 3);
    outb(0x3FA, 0xC7);
    outb(0x3FC, 0x0B);
}

static void serial_char(char c)
{
    uint32_t timeout = 100000;

    while (!(inb(0x3FD) & 0x20) && --timeout) {
    }

    outb(0x3F8, (uint8_t)c);
}

static void serial_str(const char *s)
{
    while (*s) {
        serial_char(*s++);
    }
}

static void serial_hex(uint32_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    int i;

    for (i = 7; i >= 0; --i) {
        serial_char(hex[(value >> (i * 4)) & 0x0F]);
    }
}

static void serial_dec(uint32_t value)
{
    char digits[10];
    int count = 0;

    do {
        digits[count++] = (char)('0' + (value % 10));
        value /= 10;
    } while (value && count < (int)sizeof(digits));

    while (count) {
        serial_char(digits[--count]);
    }
}

static block_device_t devices[BLOCK_MAX_DEVICES];
static partition_t partitions[BLOCK_MAX_DEVICES][PARTITION_MAX];
static int partition_counts[BLOCK_MAX_DEVICES];
static int device_count;

static uint8_t sector_buffer[512] __attribute__((aligned(2)));
static uint8_t file_buffer[512] __attribute__((aligned(2)));

uint8_t bios_boot_drive; /* set by kmain from multiboot */
extern char bios_thunk[], bios_thunk_end[];
static uint32_t cache_lba;
static int cache_ok;

/* reads through a 32 KB read-ahead cache at 0x10000 */
static int bios_read(uint8_t drive, uint32_t lba, uint8_t count, void *buffer)
{
    volatile uint16_t *r = (volatile uint16_t *)0x7000;
    volatile uint32_t *dap = (volatile uint32_t *)0x7100;
    uint8_t *out = buffer;
    for (; count; --count, ++lba, out += 512) {
        if (!cache_ok || lba < cache_lba || lba - cache_lba >= 64) {
            int n;
            cache_ok = 0;
            for (n = 64; n && !cache_ok; n = n > 1 ? 1 : 0) { /* retry 1 sector at disk end */
                dap[0] = 0x10 | ((uint32_t)n << 16);
                dap[1] = 0x10000000; /* 1000:0000 */
                dap[2] = lba;
                dap[3] = 0;
                r[0] = 0x4200; r[1] = drive; r[2] = 0x7100;
                ((void (*)(void))0x8000)();
                cache_ok = !(r[3] & 1);
                if (cache_ok) cache_lba = lba;
            }
            if (!cache_ok) return -1;
        }
        const uint8_t *src = (const uint8_t *)(0x10000 + (lba - cache_lba) * 512);
        for (int i = 0; i < 512; ++i) out[i] = src[i];
    }
    return 0;
}

static void copy_model(char *dst)
{
    const char *s = "USB disk";
    while ((*dst++ = *s++)) {}
}

/* add the boot pendrive/disk, unless ATA already sees the same disk */
static void add_boot_drive(void)
{
    static uint8_t a[512], b[512];
    int i, j;
    if (bios_boot_drive < 0x80 || bios_boot_drive >= 0xE0 || device_count >= BLOCK_MAX_DEVICES) return;
    for (i = 0; i < bios_thunk_end - bios_thunk; ++i) ((volatile char *)0x8000)[i] = bios_thunk[i];
    if (bios_read(bios_boot_drive, 0, 1, a) < 0) return;
    for (i = 0; i < device_count; ++i) {
        if (block_read(devices[i].drive, 0, 1, b) < 0) continue;
        for (j = 0; j < 512 && a[j] == b[j]; ++j) {}
        if (j == 512) return;
    }
    devices[device_count].present = 1;
    devices[device_count].drive = bios_boot_drive;
    devices[device_count].sector_count = 0xFFFFFFFF;
    ++device_count;
}

void storage_init(void)
{
    int i;
    int j;

    serial_init();
    serial_str("\r\npromptOS storage: ATA PIO probe\r\n");

    device_count = ata_init_devices(devices, BLOCK_MAX_DEVICES);
    add_boot_drive();

    /* USB sticks go first, so the pendrive is drive C: */
    for (i = usb_disk_count() - 1; i >= 0; --i) {
        if (device_count >= BLOCK_MAX_DEVICES) break;
        for (j = device_count; j > 0; --j) devices[j] = devices[j - 1];
        devices[0].present = 1;
        devices[0].drive = (uint8_t)(USB_DRIVE + i);
        devices[0].sector_count = usb_disk_sectors(i);
        copy_model(devices[0].model);
        ++device_count;
    }

    serial_str("ATA disks: ");
    serial_char((char)('0' + device_count));
    serial_str("\r\n");

    for (i = 0; i < device_count; ++i) {
        int read_result;

        serial_str(" disk model: ");
        serial_str(devices[i].model);
        serial_str(" sectors: ");
        serial_hex(devices[i].sector_count);
        serial_str("\r\n");

        /*
         * Read LBA 0 separately so the serial log tells us whether
         * the ATA read itself failed or the MBR signature is invalid.
         */
        read_result = block_read(devices[i].drive, 0, 1, sector_buffer);

        serial_str(" LBA0 read: ");
        serial_str(read_result == 0 ? "OK\r\n" : "ERROR\r\n");

        if (read_result == 0) {
            serial_str(" MBR signature: ");
            serial_hex(sector_buffer[510]);
            serial_hex(sector_buffer[511]);
            serial_str("\r\n");
        }

        partition_scan(devices[i].drive);

        serial_str(" MBR partitions: ");
        serial_char((char)('0' + partition_counts[i]));
        serial_str("\r\n");

        for (j = 0; j < partition_counts[i]; ++j) {
            fat32_volume_t volume;
            fat32_dirent_t root_entries[16];
            int root_count;
            int k;

            serial_str("  type=0x");
            serial_hex(partitions[i][j].type);
            serial_str(" start=0x");
            serial_hex(partitions[i][j].first_lba);
            serial_str(" size=0x");
            serial_hex(partitions[i][j].sector_count);
            serial_str("\r\n");

            if (fat32_mount(devices[i].drive, j, &volume) == 0) {
                serial_str("  FAT32: mounted, cluster sectors=0x");
                serial_hex(volume.sectors_per_cluster);
                serial_str(" clusters=0x");
                serial_hex(volume.cluster_count);
                serial_str(" root=0x");
                serial_hex(volume.root_cluster);
                serial_str("\r\n");

                root_count = fat32_list_directory(&volume, 0,
                                                  root_entries, 16);
                if (root_count < 0) {
                    serial_str("  FAT32 root: read error\r\n");
                } else {
                    serial_str("  FAT32 root entries (max 16): ");
                    serial_dec((uint32_t)root_count);
                    serial_str("\r\n");
                    for (k = 0; k < root_count; ++k) {
                        serial_str("   ");
                        serial_str(root_entries[k].name);
                        if (root_entries[k].attributes & FAT32_ATTR_DIRECTORY) {
                            serial_str(" <DIR>");
                        } else {
                            serial_str(" size=0x");
                            serial_hex(root_entries[k].size);
                        }
                        serial_str("\r\n");
                    }

                    /* Read the first regular file as an end-to-end FAT32 test. */
                    for (k = 0; k < root_count; ++k) {
                        int bytes;
                        int b;
                        if (root_entries[k].attributes & FAT32_ATTR_DIRECTORY)
                            continue;
                        bytes = fat32_read_file(&volume, &root_entries[k],
                                                file_buffer, sizeof(file_buffer));
                        serial_str("  FAT32 file read ");
                        serial_str(root_entries[k].name);
                        serial_str(": ");
                        if (bytes < 0) {
                            serial_str("ERROR\r\n");
                        } else {
                            serial_dec((uint32_t)bytes);
                            serial_str(" bytes; preview: ");
                            for (b = 0; b < bytes && b < 128; ++b) {
                                char c = (char)file_buffer[b];
                                if (c == '\r' || c == '\n' ||
                                    (c >= 32 && c <= 126)) serial_char(c);
                                else serial_char('.');
                            }
                            serial_str("\r\n");
                        }
                        break;
                    }
                }
            } else if (partitions[i][j].type == 0x0B ||
                       partitions[i][j].type == 0x0C) {
                serial_str("  FAT32: not mounted (unformatted or invalid BPB)\r\n");
            }
        }
    }
}

int block_device_count(void)
{
    return device_count;
}

const block_device_t *block_device_get(int index)
{
    if (index < 0 || index >= device_count) {
        return 0;
    }

    return &devices[index];
}

int block_read(uint8_t drive, uint32_t lba, uint8_t count, void *buffer)
{
    if (drive >= 0x80) return bios_read(drive, lba, count, buffer);
    if (drive >= USB_DRIVE) return usb_disk_read(drive - USB_DRIVE, lba, count, buffer);
    return ata_read_sectors(drive, lba, count, buffer);
}

int block_write(uint8_t drive, uint32_t lba, uint8_t count,
                const void *buffer)
{
    if (drive >= USB_DRIVE) return -1;
    return ata_write_sectors(drive, lba, count, buffer);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void add_partition(int d, uint32_t first, uint32_t sectors)
{
    partition_t *p;
    if (partition_counts[d] >= PARTITION_MAX) return;
    p = &partitions[d][partition_counts[d]++];
    p->present = 1;
    p->type = 0x0C;          /* fat32_mount still validates the boot sector */
    p->bootable = 0;
    p->first_lba = first;
    p->sector_count = sectors;
}
int partition_scan(uint8_t drive)
{
    int i;
    int device_index = -1;

    for (i = 0; i < device_count; ++i) {
        if (devices[i].drive == drive) {
            device_index = i;
            break;
        }
    }

    if (device_index < 0) {
        return -1;
    }

    if (block_read(drive, 0, 1, sector_buffer) < 0) {
        partition_counts[device_index] = 0;
        return -1;
    }

    partition_counts[device_index] = 0;

    if (sector_buffer[510] != 0x55 || sector_buffer[511] != 0xAA) {
        return 0;
    }

    /* whole stick formatted as FAT32, without a partition table */
    if (sector_buffer[82] == 'F' && sector_buffer[83] == 'A' && sector_buffer[84] == 'T' && sector_buffer[85] == '3') {
        add_partition(device_index, 0, devices[device_index].sector_count);
        return 0;
    }
    if (sector_buffer[450] == 0xEE) {          /* GPT: first four entries */
        if (block_read(drive, 2, 1, sector_buffer) < 0) return -1;
        for (i = 0; i < 4; ++i) {
            const uint8_t *e = &sector_buffer[i * 128];
            uint32_t first = le32(e + 32), last = le32(e + 40);
            if (le32(e) && !le32(e + 36) && !le32(e + 44) && last >= first)
                add_partition(device_index, first, last - first + 1);
        }
        return 0;
    }
    for (i = 0; i < 4; ++i) {
        const uint8_t *entry = &sector_buffer[446 + (i * 16)];
        uint32_t start_lba;
        uint32_t sector_count_entry;

        start_lba =
            (uint32_t)entry[8] |
            ((uint32_t)entry[9] << 8) |
            ((uint32_t)entry[10] << 16) |
            ((uint32_t)entry[11] << 24);

        sector_count_entry =
            (uint32_t)entry[12] |
            ((uint32_t)entry[13] << 8) |
            ((uint32_t)entry[14] << 16) |
            ((uint32_t)entry[15] << 24);

        if (entry[4] != 0 &&
            sector_count_entry != 0 &&
            start_lba < devices[device_index].sector_count &&
            sector_count_entry <=
                devices[device_index].sector_count - start_lba &&
            partition_counts[device_index] < PARTITION_MAX) {

            partition_t *partition =
                &partitions[device_index][partition_counts[device_index]++];

            partition->present = 1;
            partition->type = entry[4];
            partition->bootable = (entry[0] == 0x80);
            partition->first_lba = start_lba;
            partition->sector_count = sector_count_entry;
        }
    }

    return partition_counts[device_index];
}

int partition_count(uint8_t drive)
{
    int i;

    for (i = 0; i < device_count; ++i) {
        if (devices[i].drive == drive) {
            return partition_counts[i];
        }
    }

    return -1;
}

const partition_t *partition_get(uint8_t drive, int index)
{
    int i;

    for (i = 0; i < device_count; ++i) {
        if (devices[i].drive == drive) {
            if (index < 0 || index >= partition_counts[i]) {
                return 0;
            }

            return &partitions[i][index];
        }
    }

    return 0;
}
