#include "disk.h"
#include "../kernel/io.h"

#define ATA_DATA    0x1f0
#define ATA_COUNT   0x1f2
#define ATA_LBA0    0x1f3
#define ATA_LBA1    0x1f4
#define ATA_LBA2    0x1f5
#define ATA_DRIVE   0x1f6
#define ATA_STATUS  0x1f7
#define ATA_COMMAND 0x1f7
#define ATA_CONTROL 0x3f6

#define ATA_BSY  0x80
#define ATA_DRDY 0x40
#define ATA_DF   0x20
#define ATA_DRQ  0x08
#define ATA_ERR  0x01

static uint64_t sectors;
static bool unavailable;

static void read_words(void *data)
{
    unsigned long n = DISK_SECTOR_SIZE / 2;
    __asm__ volatile ("rep insw" : "+D"(data), "+c"(n) : "d"(ATA_DATA) : "memory");
}

static void write_words(const void *data)
{
    unsigned long n = DISK_SECTOR_SIZE / 2;
    __asm__ volatile ("rep outsw" : "+S"(data), "+c"(n) : "d"(ATA_DATA) : "memory");
}

static void delay(void)
{
    for (unsigned i = 0; i < 4; i++)
        inb(ATA_CONTROL);
}

static bool wait_status(uint8_t set, uint8_t clear, bool errors)
{
    for (unsigned i = 0; i < 1000000; i++) {
        uint8_t status = inb(ATA_STATUS);
        if (!status || status == 0xff)
            return false;
        if (status & ATA_BSY)
            continue;
        if (errors && (status & (ATA_ERR | ATA_DF)))
            return false;
        if ((status & set) == set && !(status & clear))
            return true;
    }
    return false;
}

void disk_init(void)
{
    outb(ATA_DRIVE, 0xa0);
    delay();
    uint8_t status = inb(ATA_STATUS);
    if (!status || status == 0xff)
        return;
    unavailable = true;
    outb(ATA_CONTROL, 2);
    if (!wait_status(0, ATA_DRQ, false))
        return;
    outb(ATA_COUNT, 0);
    outb(ATA_LBA0, 0);
    outb(ATA_LBA1, 0);
    outb(ATA_LBA2, 0);
    outb(ATA_COMMAND, 0xec);
    delay();
    if (!wait_status(ATA_DRQ, 0, true) || inb(ATA_LBA1) || inb(ATA_LBA2))
        return;
    uint16_t id[256];
    read_words(id);
    delay();
    if (!wait_status(0, ATA_DRQ, true) || !(id[49] & (1u << 9)) ||
        (id[83] & 0xc000) != 0x4000 || !(id[83] & (1u << 12)))
        return;
    if ((id[106] & 0xd000) == 0x5000 &&
        ((uint32_t)id[117] | ((uint32_t)id[118] << 16)) != 256)
        return;
    sectors = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    if (sectors > (1ULL << 28))
        sectors = 1ULL << 28;
    unavailable = !sectors;
}

int64_t disk_sectors(void)
{
    return unavailable ? -1 : (int64_t)sectors;
}

static bool start(uint64_t lba, uint8_t command)
{
    if (!wait_status(ATA_DRDY, ATA_DRQ, false))
        return false;
    outb(ATA_DRIVE, 0xe0 | ((lba >> 24) & 15));
    delay();
    if (!wait_status(ATA_DRDY, ATA_DRQ, false))
        return false;
    outb(ATA_COUNT, 1);
    outb(ATA_LBA0, lba);
    outb(ATA_LBA1, lba >> 8);
    outb(ATA_LBA2, lba >> 16);
    outb(ATA_COMMAND, command);
    delay();
    return wait_status(ATA_DRQ, 0, true);
}

static bool failed(void)
{
    sectors = 0;
    unavailable = true;
    return false;
}

bool disk_read(uint64_t lba, void *data)
{
    if (lba >= sectors)
        return false;
    if (!start(lba, 0x20))
        return failed();
    read_words(data);
    delay();
    if (!wait_status(0, ATA_DRQ, true))
        return failed();
    return true;
}

bool disk_write(uint64_t lba, const void *data)
{
    if (lba >= sectors)
        return false;
    if (!start(lba, 0x30))
        return failed();
    write_words(data);
    delay();
    if (!wait_status(0, ATA_DRQ, true))
        return failed();
    return true;
}

bool disk_flush(void)
{
    if (!sectors)
        return false;
    if (!wait_status(ATA_DRDY, ATA_DRQ, false))
        return failed();
    outb(ATA_COMMAND, 0xe7);
    delay();
    if (!wait_status(0, ATA_DRQ, true))
        return failed();
    return true;
}
