#ifndef DOVE_CPU_H
#define DOVE_CPU_H

#include <stdbool.h>
#include <stdint.h>

struct irq_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rbp, rdx, rcx, rbx, rax;
    uint64_t irq, rip, cs, rflags, rsp, ss;
};

#define USER_CS 0x2b
#define USER_DS 0x33

void cpu_init(void);
void cpu_kernel_stack(uint64_t sp);
void cpu_disk_ports(bool allow);

static inline uint64_t irq_save(void)
{
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags)
{
    if (flags & (1ULL << 9))
        __asm__ volatile ("sti" : : : "memory");
}

#endif
