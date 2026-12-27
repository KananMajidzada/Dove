#ifndef DOVE_CALL_H
#define DOVE_CALL_H

#include <stddef.h>
#include "../kernel/syscall.h"

static inline int64_t call(uint64_t op, uint64_t a, uint64_t b, uint64_t c)
{
    __asm__ volatile ("int $49" : "+a"(op) : "D"(a), "S"(b), "d"(c) : "memory", "cc");
    return (int64_t)op;
}

static inline int64_t send(uint64_t dest, const void *data, size_t size)
{
    return call(DOVE_SEND, dest, (uintptr_t)data, size);
}

static inline int64_t receive(struct dove_message *msg)
{
    return call(DOVE_RECEIVE, (uintptr_t)msg, 0, 0);
}

static inline void debug(const char *s, size_t size)
{
    call(DOVE_DEBUG_WRITE, (uintptr_t)s, size, 0);
}

static inline _Noreturn void exit(int status)
{
    call(DOVE_EXIT, (uint64_t)status, 0, 0);
    __builtin_unreachable();
}

#endif
