#ifndef DOVE_DISK_H
#define DOVE_DISK_H

#include <stdbool.h>
#include <stdint.h>

#define DISK_SECTOR_SIZE 512u

void disk_init(void);
int64_t disk_sectors(void);
bool disk_read(uint64_t lba, void *data);
bool disk_write(uint64_t lba, const void *data);
bool disk_flush(void);

#endif
