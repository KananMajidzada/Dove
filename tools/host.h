#ifndef DOVE_HOST_H
#define DOVE_HOST_H

#include <stdio.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); _exit(1); } } while (0)

#define exit service_exit
#define DOVE_CALL_H
#include "../kernel/syscall.h"
#include <stddef.h>
static int64_t call(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
static int64_t send(uint64_t dest, const void *data, size_t size) { return call(DOVE_SEND, dest, (uintptr_t)data, size); }
static int64_t receive(struct dove_message *msg) { return call(DOVE_RECEIVE, (uintptr_t)msg, 0, 0); }
static void debug(const char *s, size_t size) { (void)s; (void)size; }
static _Noreturn void service_exit(int status) { _exit(status); }
#include "../user/store.c"
#include "../user/object.c"
#undef exit

static void mount(void)
{
    enum store_result mode = store_open(&state);
    CHECK(mode != STORE_ERROR && state_valid());
}

static int ask(struct object_request q, struct object_reply *r)
{
    *r = (struct object_reply){0};
    int status = request(7, 1, &q, r, true);
    CHECK(status != OBJECT_IO && status != OBJECT_CORRUPT);
    if (status == OBJECT_OK && mutates(q.op))
        CHECK(store_commit(&state));
    return status;
}

static int replace(uint64_t id, const uint8_t *data, unsigned size)
{
    struct object_reply r;
    struct object_request q = { .op = OBJECT_REPLACE_BEGIN, .id = id, .args.data.size = size };
    int status = ask(q, &r);
    for (unsigned off = 0; status == OBJECT_OK && off < size; off += q.args.data.size) {
        q = (struct object_request) { .op = OBJECT_REPLACE_CHUNK, .id = id, .args.data.offset = off };
        q.args.data.size = size - off < OBJECT_CHUNK ? size - off : OBJECT_CHUNK;
        __builtin_memcpy(q.args.data.bytes, data + off, q.args.data.size);
        status = ask(q, &r);
    }
    if (status != OBJECT_OK)
        return status;
    return ask((struct object_request) { .op = OBJECT_REPLACE_COMMIT, .id = id }, &r);
}

#endif
