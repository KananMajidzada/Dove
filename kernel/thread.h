#ifndef DOVE_THREAD_H
#define DOVE_THREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PROCESS_DISK    1u
#define PROCESS_CONSOLE 2u
#define PROCESS_SPAWN   4u
#define PROCESS_SERVICE 8u

bool thread_create(void (*entry)(void *), void *arg);
_Noreturn void thread_exit(void);

uint64_t process_spawn(uint64_t from, uint64_t image, size_t size, size_t data_size, uint64_t arg, uint64_t principal, unsigned grants);
uint64_t process_id(void);
void console_wakeup(void);
bool process_break(void);

struct irq_frame;
struct irq_frame *process_call(struct irq_frame *frame);
struct irq_frame *schedule(struct irq_frame *frame);

#endif
