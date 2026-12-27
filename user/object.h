#ifndef DOVE_OBJECT_H
#define DOVE_OBJECT_H

#include <stdint.h>

#define OBJECT_NAME_MAX 24
#define OBJECT_KEY_MAX 16
#define OBJECT_VALUE_MAX 24
#define OBJECT_CHUNK 40
#define OBJECT_PASSWORD_MAX 24
#define OBJECT_DATA_MAX 32768
#define OBJECT_PUBLIC_READ 1u

enum object_type {
    OBJECT_DOCUMENT = 1, OBJECT_PROGRAM, OBJECT_RESOURCE,
    OBJECT_CONFIGURATION, OBJECT_LIBRARY, OBJECT_COLLECTION,
    OBJECT_USER
};

enum object_op {
    OBJECT_CREATE = 1, OBJECT_INFO, OBJECT_RENAME, OBJECT_DESTROY,
    OBJECT_FIND, OBJECT_PERMISSIONS, OBJECT_ATTR_SET, OBJECT_ATTR_GET,
    OBJECT_ATTR_REMOVE, OBJECT_ATTR_NEXT, OBJECT_RELATE, OBJECT_UNLINK,
    OBJECT_REL_NEXT, OBJECT_READ, OBJECT_WRITE, OBJECT_RESIZE,
    OBJECT_REPLACE_BEGIN, OBJECT_REPLACE_CHUNK, OBJECT_REPLACE_COMMIT,
    OBJECT_REL_IN_NEXT, OBJECT_USER_ADD, OBJECT_AUTH, OBJECT_USER_PASS
};

enum object_status {
    OBJECT_OK = 0, OBJECT_INVALID = -1, OBJECT_MISSING = -2,
    OBJECT_DENIED = -3, OBJECT_FULL = -4, OBJECT_EXISTS = -5,
    OBJECT_END = -6, OBJECT_IO = -7, OBJECT_CORRUPT = -8,
    OBJECT_AMBIGUOUS = -9
};

struct object_request {
    uint64_t id;
    uint32_t op;
    uint32_t reserved;
    union {
        struct { uint32_t type, permissions; char name[OBJECT_NAME_MAX]; } create;
        char name[OBJECT_NAME_MAX];
        uint32_t permissions;
        struct { uint32_t type; char key[OBJECT_KEY_MAX]; char value[OBJECT_VALUE_MAX]; } find;
        struct { char key[OBJECT_KEY_MAX]; char value[OBJECT_VALUE_MAX]; } attr;
        struct { uint64_t target; char name[OBJECT_NAME_MAX]; uint32_t cursor; } relation;
        struct { uint32_t offset, size; uint8_t bytes[OBJECT_CHUNK]; } data;
        struct { char name[OBJECT_NAME_MAX]; char password[OBJECT_PASSWORD_MAX]; } user;
        uint32_t cursor;
    } args;
};

struct object_reply {
    int32_t status;
    uint8_t type, permissions;
    uint16_t data_size;
    uint64_t id;
    union {
        struct { uint64_t owner, created, modified; char name[OBJECT_NAME_MAX]; } info;
        struct { uint32_t cursor; char key[OBJECT_KEY_MAX]; char value[OBJECT_VALUE_MAX]; } attr;
        struct { uint64_t target; char name[OBJECT_NAME_MAX]; uint32_t cursor; } relation;
        struct { uint32_t size; uint8_t bytes[OBJECT_CHUNK]; } data;
    } result;
};

_Static_assert(sizeof(struct object_request) == 64, "Invalid object request size");
_Static_assert(sizeof(struct object_reply) == 64, "Invalid object reply size");

#endif
