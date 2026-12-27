#ifndef DOVE_SYSCALL_H
#define DOVE_SYSCALL_H

#define DOVE_EXIT         0
#define DOVE_DEBUG_WRITE  1
#define DOVE_SELF         2
#define DOVE_SEND         3
#define DOVE_RECEIVE      4
#define DOVE_TICKS        5
#define DOVE_CONSOLE_READ 6
#define DOVE_SPAWN        7
#define DOVE_WAIT         8
#define DOVE_TIME         9
#define DOVE_SET_USER     10
#define DOVE_CALL_VECTOR  49
#define DOVE_DEBUG_MAX    256
#define DOVE_MSG_MAX      64
#define DOVE_MSG_SIZE     88
#define DOVE_MSG_DATA     16

#define DOVE_INVALID      -1
#define DOVE_NO_PROCESS   -2
#define DOVE_MAILBOX_FULL -3
#define DOVE_INPUT_LOST   -2

#ifndef __ASSEMBLER__
#include <stdint.h>

struct dove_message {
    uint64_t sender;
    uint64_t size;
    uint8_t data[DOVE_MSG_MAX];
    uint64_t principal;
};
#endif

#endif
