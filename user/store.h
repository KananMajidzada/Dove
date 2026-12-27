#ifndef DOVE_STORE_H
#define DOVE_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include "object.h"

#define STORE_SECTOR_SIZE 512
#define OBJECT_COUNT 128
#define ATTR_COUNT 256
#define REL_COUNT 256

struct object {
    uint64_t id, owner, created, modified;
    uint8_t type, permissions;
    uint16_t size;
    uint32_t start, crc;
    char name[OBJECT_NAME_MAX];
    uint32_t reserved;
};

struct attribute {
    uint64_t object;
    char key[OBJECT_KEY_MAX];
    char value[OBJECT_VALUE_MAX];
};

struct relationship {
    uint64_t source, target;
    char name[OBJECT_NAME_MAX];
};

struct store_state {
    uint64_t next_id, last_time;
    uint8_t reserved[496];
    struct object objects[OBJECT_COUNT];
    struct attribute attrs[ATTR_COUNT];
    struct relationship rels[REL_COUNT];
};

_Static_assert(sizeof(struct object) == 72, "Invalid object table layout");
_Static_assert(sizeof(struct attribute) == 48, "Invalid attribute table layout");
_Static_assert(sizeof(struct relationship) == 40, "Invalid relationship table layout");
_Static_assert(offsetof(struct store_state, objects) == 512, "Invalid object table offset");
_Static_assert(offsetof(struct store_state, attrs) == 9728, "Invalid attribute table offset");
_Static_assert(offsetof(struct store_state, rels) == 22016, "Invalid relationship table offset");
_Static_assert(sizeof(struct store_state) == 32256, "Invalid snapshot size");

enum store_result { STORE_VOLATILE, STORE_READY, STORE_ERROR };

enum store_result store_open(struct store_state *state);
bool store_commit(const struct store_state *state);

bool store_extents_valid(const struct store_state *state);
int store_read(const struct object *o, uint8_t *data);
int store_write(const struct store_state *state, struct object *o, const uint8_t *data, size_t size);

#endif
