#include <stdint.h>
#include "ata.h"
#include "../ports.h"

#define ATA_REG_DATA       0
#define ATA_REG_SECCOUNT   2
#define ATA_REG_LBA0       3
#define ATA_REG_LBA1       4
#define ATA_REG_LBA2       5
#define ATA_REG_DRIVE      6
#define ATA_REG_STATUS     7
#define ATA_REG_COMMAND    7

#define ATA_CMD_IDENTIFY   0xEC
#define ATA_CMD_READ       0x20
#define ATA_CMD_WRITE      0x30
#define ATA_CMD_FLUSH      0xE7

#define ATA_SR_ERR         0x01
#define ATA_SR_DRQ         0x08
#define ATA_SR_DF          0x20
#define ATA_SR_BSY         0x80

#define ATA_LBA28_LIMIT    0x10000000UL
#define ATA_SECTOR_SIZE    512
#define ATA_POLL_LIMIT     1000000UL

static const uint16_t channel_base[4] = {
    0x1F0, 0x1F0, 0x170, 0x170
};
static const uint16_t channel_control[4] = {
    0x3F6, 0x3F6, 0x376, 0x376
};
static const uint8_t device_slave[4] = { 0, 1, 0, 1 };

static block_device_t *known_devices;
static int known_device_count;

/* Reading alternate status four times provides the ATA 400 ns delay. */
static void ata_delay_400ns(uint16_t control)
{
    (void)inb(control);
    (void)inb(control);
    (void)inb(control);
    (void)inb(control);
}

/* Wait until BSY clears; reject a floating bus and device error states. */
static int ata_wait_ready(uint16_t base)
{
    uint32_t timeout = ATA_POLL_LIMIT;

    while (timeout--) {
        uint8_t status = inb(base + ATA_REG_STATUS);

        if (status == 0x00 || status == 0xFF) {
            return -1;
        }
        if (status & ATA_SR_BSY) {
            continue;
        }
        if (status & (ATA_SR_ERR | ATA_SR_DF)) {
            return -1;
        }
        return 0;
    }

    return -1;
}

/* Wait for the data phase after the command has been issued. */
static int ata_wait_drq(uint16_t base)
{
    uint32_t timeout = ATA_POLL_LIMIT;

    while (timeout--) {
        uint8_t status = inb(base + ATA_REG_STATUS);

        if (status == 0x00 || status == 0xFF) {
            return -1;
        }
        if (status & ATA_SR_BSY) {
            continue;
        }
        if (status & (ATA_SR_ERR | ATA_SR_DF)) {
            return -1;
        }
        if (status & ATA_SR_DRQ) {
            return 0;
        }
    }

    return -1;
}

static void ata_select_device(uint8_t drive)
{
    uint16_t base = channel_base[drive];

    outb(base + ATA_REG_DRIVE,
         (uint8_t)(0xA0 | (device_slave[drive] << 4)));
    ata_delay_400ns(channel_control[drive]);
}

static void ata_read_model(const uint16_t *identify, char *model)
{
    int i;

    for (i = 0; i < 20; ++i) {
        model[i * 2] = (char)(identify[27 + i] >> 8);
        model[i * 2 + 1] = (char)(identify[27 + i] & 0xFF);
    }
    model[40] = '\0';

    for (i = 39; i >= 0 && model[i] == ' '; --i) {
        model[i] = '\0';
    }
}

static int ata_identify(uint8_t drive, block_device_t *out)
{
    uint16_t base = channel_base[drive];
    uint16_t identify[256];
    uint32_t sectors;
    int i;

    ata_select_device(drive);
    if (ata_wait_ready(base) < 0) {
        return -1;
    }

    /* IDENTIFY uses zero in the task-file address/count registers. */
    outb(base + ATA_REG_SECCOUNT, 0);
    outb(base + ATA_REG_LBA0, 0);
    outb(base + ATA_REG_LBA1, 0);
    outb(base + ATA_REG_LBA2, 0);
    outb(base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);

    if (ata_wait_ready(base) < 0) {
        return -1;
    }

    /* Non-zero LBA mid/high after IDENTIFY indicates non-ATA signature. */
    if (inb(base + ATA_REG_LBA1) != 0 ||
        inb(base + ATA_REG_LBA2) != 0 ||
        ata_wait_drq(base) < 0) {
        return -1;
    }

    for (i = 0; i < 256; ++i) {
        identify[i] = inw(base + ATA_REG_DATA);
    }

    sectors = (uint32_t)identify[60] |
               ((uint32_t)identify[61] << 16);
    if (sectors == 0) {
        return -1;
    }

    out->present = 1;
    out->drive = drive;
    out->sector_count = sectors;
    ata_read_model(identify, out->model);
    return 0;
}

int ata_init_devices(block_device_t *devices, int max_devices)
{
    int drive;
    int count = 0;

    if (!devices || max_devices <= 0) {
        known_devices = 0;
        known_device_count = 0;
        return 0;
    }

    known_devices = devices;
    known_device_count = 0;

    for (drive = 0; drive < 4 && count < max_devices; ++drive) {
        block_device_t found = { 0 };

        if (ata_identify((uint8_t)drive, &found) == 0) {
            devices[count++] = found;
        }
    }

    known_device_count = count;
    return count;
}

static int ata_device_valid(uint8_t drive, uint32_t lba, uint8_t count)
{
    int i;

    if (drive > 3 || count == 0 || !known_devices ||
        lba >= ATA_LBA28_LIMIT || count > ATA_LBA28_LIMIT - lba) {
        return 0;
    }

    for (i = 0; i < known_device_count; ++i) {
        if (known_devices[i].drive == drive) {
            return lba < known_devices[i].sector_count &&
                   count <= known_devices[i].sector_count - lba;
        }
    }

    return 0;
}

static int ata_transfer(uint8_t drive, uint32_t lba, uint8_t count,
                        void *buffer, int write)
{
    uint16_t base;
    uint16_t control;
    uint8_t *bytes = (uint8_t *)buffer;
    uint32_t sector;

    if (!buffer || !ata_device_valid(drive, lba, count)) {
        return -1;
    }

    base = channel_base[drive];
    control = channel_control[drive];

    for (sector = 0; sector < count; ++sector) {
        uint32_t current_lba = lba + sector;
        uint16_t i;
        uint8_t select;

        /*
         * Select the target before polling its status. Polling first can
         * observe the other device on a shared IDE channel and fail spuriously.
         */
        select = (uint8_t)(0xE0 |
                          (device_slave[drive] << 4) |
                          ((current_lba >> 24) & 0x0F));
        outb(base + ATA_REG_DRIVE, select);
        ata_delay_400ns(control);

        if (ata_wait_ready(base) < 0) {
            return -1;
        }

        outb(base + ATA_REG_SECCOUNT, 1);
        outb(base + ATA_REG_LBA0, (uint8_t)current_lba);
        outb(base + ATA_REG_LBA1, (uint8_t)(current_lba >> 8));
        outb(base + ATA_REG_LBA2, (uint8_t)(current_lba >> 16));
        outb(base + ATA_REG_COMMAND,
             write ? ATA_CMD_WRITE : ATA_CMD_READ);

        if (ata_wait_drq(base) < 0) {
            return -1;
        }

        if (write) {
            const uint16_t *words =
                (const uint16_t *)(bytes + sector * ATA_SECTOR_SIZE);
            for (i = 0; i < 256; ++i) {
                outw(base + ATA_REG_DATA, words[i]);
            }
            ata_delay_400ns(control);
            if (ata_wait_ready(base) < 0) {
                return -1;
            }
        } else {
            uint16_t *words =
                (uint16_t *)(bytes + sector * ATA_SECTOR_SIZE);
            for (i = 0; i < 256; ++i) {
                words[i] = inw(base + ATA_REG_DATA);
            }
        }
    }

    if (write) {
        /* Flush the drive's write cache after the final sector. */
        outb(base + ATA_REG_COMMAND, ATA_CMD_FLUSH);
        if (ata_wait_ready(base) < 0) {
            return -1;
        }
    }

    return 0;
}

int ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count,
                     void *buffer)
{
    return ata_transfer(drive, lba, count, buffer, 0);
}

int ata_write_sectors(uint8_t drive, uint32_t lba, uint8_t count,
                      const void *buffer)
{
    return ata_transfer(drive, lba, count, (void *)buffer, 1);
}
