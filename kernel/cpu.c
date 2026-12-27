#include <stddef.h>
#include <stdint.h>
#include "cpu.h"
#include "console.h"
#include "keyboard.h"
#include "serial.h"
#include "thread.h"
#include "syscall.h"

struct table_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct tss {
    uint32_t reserved0;
    uint64_t rsp[3];
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap;
    uint8_t ports[129];
} __attribute__((packed));

struct idt_gate {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t flags;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
} __attribute__((packed));

struct exception_frame {
    uint64_t vector, error, rip, cs, rflags, rsp, ss;
};

_Static_assert(sizeof(struct tss) == 233, "Invalid TSS size");
_Static_assert(sizeof(struct idt_gate) == 16, "Invalid IDT gate size");
_Static_assert(sizeof(struct table_ptr) == 10, "Invalid descriptor pointer size");

static uint64_t gdt[7] = {
    0, 0x00af9a000000ffff, 0x00cf92000000ffff, 0, 0,
    0x00affa000000ffff, 0x00cff2000000ffff
};
static struct tss tss;
static _Alignas(16) uint8_t df_stack[8192];
static struct idt_gate idt[256];

extern void gdt_load(const struct table_ptr *ptr);
extern void (*const exception_stubs[32])(void);
extern void (*const irq_stubs[18])(void);
extern void irq_handler(uint64_t irq);

void cpu_init(void)
{
    uint64_t base = (uintptr_t)&tss;
    uint64_t limit = sizeof(tss) - 1;

    tss.ist[0] = (uintptr_t)(df_stack + sizeof(df_stack));
    for (unsigned i = 0; i < sizeof(tss.ports); i++)
        tss.ports[i] = 0xff;
    tss.ports[0x1f0 / 8] = 0;
    tss.ports[0x3f6 / 8] = (uint8_t)~(1u << (0x3f6 % 8));
    cpu_disk_ports(false);
    gdt[3] = limit | ((base & 0xffffff) << 16) | (0x89ULL << 40)
           | (((base >> 24) & 0xff) << 56);
    gdt[4] = base >> 32;
    struct table_ptr gdtr = { sizeof(gdt) - 1, (uintptr_t)gdt };
    gdt_load(&gdtr);

    for (unsigned i = 0; i < 50; i++) {
        uint64_t addr = (uintptr_t)(i < 32 ? exception_stubs[i] : irq_stubs[i - 32]);
        idt[i] = (struct idt_gate) {
            .offset_low = addr,
            .selector = 8,
            .ist = i == 8 ? 1 : 0,
            .flags = i == DOVE_CALL_VECTOR ? 0xee : 0x8e,
            .offset_mid = addr >> 16,
            .offset_high = addr >> 32
        };
    }
    struct table_ptr idtr = { sizeof(idt) - 1, (uintptr_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(idtr) : "memory");
    uint32_t a, b, c, d;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                      : "a"(1), "c"(0));
    if (d & (1u << 11))
        __asm__ volatile ("wrmsr" : : "a"(0), "d"(0), "c"(0x174));
}

void cpu_kernel_stack(uint64_t sp)
{
    tss.rsp[0] = sp;
}

void cpu_disk_ports(bool allow)
{
    tss.iomap = allow ? offsetof(struct tss, ports) : sizeof(tss);
}

_Noreturn void exception_handler(const struct exception_frame *frame)
{
    bool user = (frame->cs & 3) == 3 && frame->vector != 2 &&
                frame->vector != 8 && frame->vector != 18;
    if (user) {
        console_write("Process ");
        console_hex(process_id());
        console_write(" ");
    }
    console_write("CPU exception ");
    console_hex(frame->vector);
    console_write(" error=");
    console_hex(frame->error);
    console_write(" rip=");
    console_hex(frame->rip);
    console_write(" rsp=");
    console_hex(frame->rsp);
    if (frame->vector == 14) {
        uint64_t addr;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(addr));
        console_write(" cr2=");
        console_hex(addr);
    }
    console_write("\r\n");
    if (user)
        thread_exit();
    for (;;)
        __asm__ volatile ("cli; hlt");
}

struct irq_frame *interrupt_handler(struct irq_frame *frame)
{
    if (frame->irq == 1)
        keyboard_interrupt();
    if (frame->irq == 4)
        serial_interrupt();
    if (frame->irq == 1 || frame->irq == 4)
        console_wakeup();
    if (frame->irq < 16)
        irq_handler(frame->irq);
    if ((frame->cs & 3) == 3 &&
        (frame->rip >= (1ULL << 47) || frame->rsp >= (1ULL << 47))) {
        console_write("Process ");
        console_hex(process_id());
        console_write(" invalid user return address\r\n");
        thread_exit();
    }
    if (frame->irq == DOVE_CALL_VECTOR - 32)
        return process_call(frame);
    if (frame->irq == 0 || frame->irq == 1 || frame->irq == 4 || frame->irq == 16)
        return schedule(frame);
    return frame;
}
