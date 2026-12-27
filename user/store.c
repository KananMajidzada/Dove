#include "disk.h"
#include "store.h"

#define SNAPSHOT_SECTORS (sizeof(struct store_state) / STORE_SECTOR_SIZE)
#define DATA_START (2 + 2 * SNAPSHOT_SECTORS)
#define RAM_SECTORS 256

struct superblock {
    char magic[8];
    uint64_t generation;
    uint32_t slot, sectors, snapshot_crc, header_crc;
    uint8_t reserved[480];
};

_Static_assert(sizeof(struct superblock) == STORE_SECTOR_SIZE, "Invalid superblock size");
_Static_assert(offsetof(struct superblock, header_crc) == 28, "Invalid checksum offset");
_Static_assert(STORE_SECTOR_SIZE == DISK_SECTOR_SIZE, "Invalid sector size");

static unsigned active_slot;
static uint64_t generation;
static uint64_t limit;
static bool persistent;
static struct store_state written[2];
static bool known[2];
static uint8_t ram[RAM_SECTORS][STORE_SECTOR_SIZE];

static uint32_t crc32(const void *data, size_t size)
{
    const uint8_t *p = data;
    uint32_t crc = UINT32_MAX;
    while (size--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static bool equal(const void *a, const void *b, size_t size)
{
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < size; i++) {
        if (x[i] != y[i])
            return false;
    }
    return true;
}

static bool zero(const void *data, size_t size)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < size; i++) {
        if (p[i])
            return false;
    }
    return true;
}

static bool valid_checksum(struct superblock *s)
{
    uint32_t saved = s->header_crc;
    s->header_crc = 0;
    uint32_t actual = crc32(s, sizeof(*s));
    s->header_crc = saved;
    return actual == saved;
}

static bool valid_header(struct superblock *s, unsigned slot)
{
    return equal(s->magic, "DOVESTOR", 8) && s->slot == slot && s->generation &&
           s->sectors == SNAPSHOT_SECTORS &&
           zero(s->reserved, sizeof(s->reserved)) && valid_checksum(s);
}

static bool initial_marker(const struct superblock *s)
{
    const uint8_t *bytes = (const uint8_t *)s;
    return equal(bytes, "DOVEINIT", 8) && zero(bytes + 8, sizeof(*s) - 8);
}

static bool read_sectors(uint64_t lba, void *data, unsigned count)
{
    uint8_t *p = data;
    for (unsigned i = 0; i < count; i++) {
        if (!disk_read(lba + i, p + i * STORE_SECTOR_SIZE))
            return false;
    }
    return true;
}

static uint64_t snapshot_lba(unsigned slot)
{
    return 2 + slot * SNAPSHOT_SECTORS;
}

bool store_commit(const struct store_state *state)
{
    if (generation == UINT64_MAX)
        return false;
    unsigned slot = active_slot ^ 1u;
    const uint8_t *data = (const uint8_t *)state;
    const uint8_t *old = (const uint8_t *)&written[slot];

    for (unsigned i = 0; i < SNAPSHOT_SECTORS; i++) {
        size_t off = i * STORE_SECTOR_SIZE;
        if (known[slot] && equal(data + off, old + off, STORE_SECTOR_SIZE))
            continue;
        if (!disk_write(snapshot_lba(slot) + i, data + off))
            return false;
    }
    if (!disk_flush())
        return false;
    struct superblock s = {
        .magic = { 'D','O','V','E','S','T','O','R' }, .slot = slot,
        .generation = generation + 1, .sectors = SNAPSHOT_SECTORS,
        .snapshot_crc = crc32(state, sizeof(*state))
    };
    s.header_crc = crc32(&s, sizeof(s));
    if (!disk_write(slot, &s) || !disk_flush())
        return false;
    __builtin_memcpy(&written[slot], state, sizeof(*state));
    known[slot] = true;
    active_slot = slot;
    generation = s.generation;
    return true;
}

static uint64_t sector_count(size_t size)
{
    return (size + STORE_SECTOR_SIZE - 1) / STORE_SECTOR_SIZE;
}

static uint64_t conflict(const struct store_state *state, uint64_t start, uint64_t count)
{
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        const struct object *o = &state->objects[i];
        uint64_t end = o->start + sector_count(o->size);
        if (o->size && o->start < start + count && start < end)
            return end;
    }
    return 0;
}

static uint64_t allocate(const struct store_state *state, uint64_t count)
{
    uint64_t start = DATA_START, end;
    while ((end = conflict(state, start, count)))
        start = end;
    return start + count <= limit ? start : 0;
}

static bool write_data(uint64_t start, const uint8_t *data, size_t size)
{
    for (uint64_t lba = start; size; lba++) {
        uint8_t sector[STORE_SECTOR_SIZE] = {0};
        size_t n = size < sizeof(sector) ? size : sizeof(sector);
        __builtin_memcpy(sector, data, n);
        if (!persistent)
            __builtin_memcpy(ram[lba - DATA_START], sector, sizeof(sector));
        else if (!disk_write(lba, sector))
            return false;
        data += n;
        size -= n;
    }
    return true;
}

int store_write(const struct store_state *state, struct object *o, const uint8_t *data, size_t size)
{
    uint64_t start = 0;
    if (size) {
        start = allocate(state, sector_count(size));
        if (!start)
            return OBJECT_FULL;
        if (!write_data(start, data, size))
            return OBJECT_IO;
    }
    o->start = start;
    o->size = size;
    o->crc = crc32(data, size);
    return OBJECT_OK;
}

int store_read(const struct object *o, uint8_t *data)
{
    uint64_t lba = o->start;
    for (size_t off = 0; off < o->size; off += STORE_SECTOR_SIZE, lba++) {
        uint8_t sector[STORE_SECTOR_SIZE];
        size_t n = o->size - off < sizeof(sector) ? o->size - off : sizeof(sector);
        if (!persistent)
            __builtin_memcpy(sector, ram[lba - DATA_START], sizeof(sector));
        else if (!disk_read(lba, sector))
            return OBJECT_IO;
        __builtin_memcpy(data + off, sector, n);
    }
    return crc32(data, o->size) == o->crc ? OBJECT_OK : OBJECT_CORRUPT;
}

bool store_extents_valid(const struct store_state *state)
{
    for (unsigned i = 0; i < OBJECT_COUNT; i++) {
        const struct object *o = &state->objects[i];
        uint64_t end = o->start + sector_count(o->size);
        if (!o->size) {
            if (o->start || o->crc)
                return false;
            continue;
        }
        if (!o->id || o->start < DATA_START || end > limit)
            return false;
        for (unsigned j = 0; j < i; j++) {
            const struct object *p = &state->objects[j];
            if (p->size && p->start < end && o->start < p->start + sector_count(p->size))
                return false;
        }
    }
    return true;
}

enum store_result store_open(struct store_state *state)
{
    disk_init();
    int64_t count = disk_sectors();
    if (!count) {
        limit = DATA_START + RAM_SECTORS;
        state->next_id = 1;
        return STORE_VOLATILE;
    }
    if (count < 0 || (uint64_t)count <= DATA_START)
        return STORE_ERROR;
    persistent = true;
    limit = count;
    struct superblock headers[2];
    if (!read_sectors(0, headers, 2))
        return STORE_ERROR;
    bool valid[2];
    for (unsigned i = 0; i < 2; i++) {
        valid[i] = valid_header(&headers[i], i);
        if (!valid[i])
            continue;
        if (!read_sectors(snapshot_lba(i), &written[i], SNAPSHOT_SECTORS))
            return STORE_ERROR;
        known[i] = crc32(&written[i], sizeof(written[i])) == headers[i].snapshot_crc;
    }
    if (valid[0] || valid[1]) {
        unsigned slot = valid[1] && (!valid[0] || headers[1].generation > headers[0].generation);
        if (valid[0] && valid[1] &&
            headers[slot].generation - headers[slot ^ 1u].generation != 1)
            return STORE_ERROR;
        for (unsigned attempt = 0; attempt < 2; attempt++, slot ^= 1u) {
            if (!known[slot])
                continue;
            active_slot = slot;
            generation = headers[slot].generation;
            __builtin_memcpy(state, &written[slot], sizeof(*state));
            return STORE_READY;
        }
        return STORE_ERROR;
    }
    if (!initial_marker(&headers[0]) || !zero(&headers[1], sizeof(headers[1])))
        return STORE_ERROR;
    state->next_id = 1;
    return store_commit(state) ? STORE_READY : STORE_ERROR;
}
