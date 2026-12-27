#define _GNU_SOURCE
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include "host.h"

static int disk;

static int64_t call(uint64_t op, uint64_t a, uint64_t b, uint64_t c)
{
    (void)a, (void)b, (void)c;
    return op == DOVE_TICKS ? 0 : -1;
}

void disk_init(void) { }

int64_t disk_sectors(void)
{
    struct stat st;
    return fstat(disk, &st) ? -1 : st.st_size / DISK_SECTOR_SIZE;
}

bool disk_read(uint64_t lba, void *data)
{
    return pread(disk, data, DISK_SECTOR_SIZE, lba * DISK_SECTOR_SIZE) == DISK_SECTOR_SIZE;
}

bool disk_write(uint64_t lba, const void *data)
{
    return pwrite(disk, data, DISK_SECTOR_SIZE, lba * DISK_SECTOR_SIZE) == DISK_SECTOR_SIZE;
}

bool disk_flush(void)
{
    return !fsync(disk);
}

int main(int argc, char **argv)
{
    static uint8_t data[OBJECT_DATA_MAX + 1];
    if (argc != 4 || !argv[2][0] || strlen(argv[2]) >= OBJECT_NAME_MAX) {
        fprintf(stderr, "usage: put STORE NAME FILE\n");
        return 1;
    }
    int file = open(argv[3], O_RDONLY);
    ssize_t size = file < 0 ? -1 : read(file, data, sizeof(data));
    if (size < 0 || size > OBJECT_DATA_MAX) {
        fprintf(stderr, "%s: unreadable or too large\n", argv[3]);
        return 1;
    }
    struct flock lock = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    disk = open(argv[1], O_RDWR);
    if (disk < 0 || fcntl(disk, F_OFD_SETLK, &lock)) {
        fprintf(stderr, "%s: unavailable or in use\n", argv[1]);
        return 1;
    }
    mount();
    struct object_reply r;
    struct object_request q = { .op = OBJECT_FIND, .args.find.type = OBJECT_PROGRAM };
    int status;
    while ((status = ask(q, &r)) == OBJECT_OK && strcmp(r.result.info.name, argv[2]))
        q.id = r.id;
    if (status == OBJECT_END) {
        q = (struct object_request) { .op = OBJECT_CREATE, .args.create.type = OBJECT_PROGRAM };
        strcpy(q.args.create.name, argv[2]);
        status = ask(q, &r);
    }
    if (status == OBJECT_OK)
        status = replace(r.id, data, size);
    if (status != OBJECT_OK) {
        fprintf(stderr, "cannot store object: %d\n", status);
        return 1;
    }
    return 0;
}
