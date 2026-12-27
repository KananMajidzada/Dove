#include <stddef.h>
#include "thread.h"
#include "cpu.h"
#include "memory.h"
#include "console.h"
#include "syscall.h"
#include "timer.h"

#define MAILBOX_CAPACITY 4

enum wait_kind { WAIT_NONE, WAIT_MESSAGE, WAIT_CONSOLE, WAIT_PROCESS };

struct thread {
    struct thread *next;
    struct thread *process_next;
    struct irq_frame *frame;
    uint64_t space;
    uint64_t id;
    uint64_t parent;
    uint64_t principal;
    unsigned grants;
    bool dead;
    enum wait_kind wait;
    uint64_t wait_arg;
    unsigned msg_head;
    unsigned msg_count;
    struct dove_message mailbox[MAILBOX_CAPACITY];
} __attribute__((aligned(16)));

_Static_assert(sizeof(struct dove_message) == DOVE_MSG_SIZE, "Invalid message ABI");
_Static_assert(offsetof(struct dove_message, data) == DOVE_MSG_DATA, "Invalid message layout");
_Static_assert(sizeof(struct irq_frame) == 168, "Invalid IRQ frame size");
_Static_assert(offsetof(struct irq_frame, irq) == 120, "Invalid IRQ frame layout");

static struct thread idle;
static struct thread *current = &idle;
static struct thread *head;
static struct thread *tail;
static struct thread *retired;
static uint64_t next_id = 1;
static struct thread *processes;
static struct thread *console_waiter;
static struct thread *foreground;

static void enqueue(struct thread *t)
{
    t->next = NULL;
    if (tail)
        tail->next = t;
    else
        head = t;
    tail = t;
}

_Noreturn void thread_exit(void)
{
    __asm__ volatile ("cli" : : : "memory");
    current->dead = true;
    __asm__ volatile ("int $48; ud2" : : : "memory");
    __builtin_unreachable();
}

static _Noreturn void thread_start(void (*entry)(void *), void *arg)
{
    entry(arg);
    thread_exit();
}

static struct thread *thread_alloc(void)
{
    uint8_t *stack = stack_alloc();
    if (!stack)
        return NULL;
    struct thread *t = (struct thread *)(stack + PAGE_SIZE) - 1;
    uintptr_t sp = (uintptr_t)t - 8;
    struct irq_frame *frame = (void *)(sp - sizeof(*frame));
    *frame = (struct irq_frame) { .rflags = 0x202 };
    t->frame = frame;
    t->space = 0;
    t->id = 0;
    t->parent = 0;
    t->principal = 0;
    t->grants = 0;
    t->dead = false;
    t->wait = WAIT_NONE;
    t->msg_head = 0;
    t->msg_count = 0;
    return t;
}

static void thread_free(struct thread *t)
{
    vm_space_destroy(t->space);
    stack_free((void *)((uintptr_t)t & ~(PAGE_SIZE - 1)));
}

bool thread_create(void (*entry)(void *), void *arg)
{
    if (!entry)
        return false;
    struct thread *t = thread_alloc();
    if (!t)
        return false;
    t->frame->rdi = (uintptr_t)entry;
    t->frame->rsi = (uintptr_t)arg;
    t->frame->rip = (uintptr_t)thread_start;
    t->frame->cs = 8;
    t->frame->rsp = (uintptr_t)t - 8;
    t->frame->ss = 16;
    uint64_t flags = irq_save();
    enqueue(t);
    irq_restore(flags);
    return true;
}

#define USER_IMAGE 0x400000ULL
#define USER_STACK 0x00007ffffff00000ULL

uint64_t process_spawn(uint64_t from, uint64_t image, size_t size, size_t data_size, uint64_t arg, uint64_t principal, unsigned grants)
{
    uint64_t limit = USER_STACK - 2 * PAGE_SIZE - USER_IMAGE;
    if (!image || !size || size > limit || data_size > limit - size)
        return 0;
    uint64_t image_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t data_pages = (data_size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (image_pages + data_pages > limit / PAGE_SIZE)
        return 0;
    struct thread *t = thread_alloc();
    if (!t)
        return 0;
    t->space = vm_space_create();
    if (!t->space)
        goto fail;
    uint64_t va = USER_IMAGE;
    while (size) {
        uint64_t pa = vm_user_page(t->space, va, VM_EXEC);
        if (!pa)
            goto fail;
        uint8_t *dst = phys_ptr(pa);
        size_t n = size < PAGE_SIZE ? size : PAGE_SIZE;
        if (from) {
            if (!vm_user_read(from, dst, image, n))
                goto fail;
        } else {
            const uint8_t *src = (const uint8_t *)image;
            for (size_t i = 0; i < n; i++)
                dst[i] = src[i];
        }
        image += n;
        size -= n;
        va += PAGE_SIZE;
    }
    for (uint64_t i = 0; i < data_pages; i++, va += PAGE_SIZE) {
        if (!vm_user_page(t->space, va, VM_WRITE))
            goto fail;
    }
    if (!vm_user_page(t->space, USER_STACK - PAGE_SIZE, VM_WRITE))
        goto fail;
    t->frame->rdi = arg;
    t->frame->rip = USER_IMAGE;
    t->frame->cs = USER_CS;
    t->frame->rsp = USER_STACK;
    t->frame->ss = USER_DS;
    uint64_t flags = irq_save();
    if (!next_id) {
        irq_restore(flags);
        goto fail;
    }
    uint64_t id = next_id++;
    t->id = id;
    t->parent = current->id;
    t->principal = principal;
    t->grants = grants;
    t->process_next = processes;
    processes = t;
    enqueue(t);
    irq_restore(flags);
    return id;
fail:
    thread_free(t);
    return 0;
}

uint64_t process_id(void)
{
    return current->id;
}

static struct thread *process_find(uint64_t id)
{
    for (struct thread *t = processes; t; t = t->process_next) {
        if (t->id == id)
            return t;
    }
    return NULL;
}

static void process_remove(struct thread *t)
{
    struct thread **link = &processes;
    while (*link != t)
        link = &(*link)->process_next;
    *link = t->process_next;
    if (foreground == t)
        foreground = NULL;
    for (struct thread *w = processes; w; w = w->process_next) {
        if (w->wait == WAIT_PROCESS && w->wait_arg == t->id) {
            w->frame->rax = 0;
            w->wait = WAIT_NONE;
            enqueue(w);
        }
    }
}

static void process_kill(struct thread *t)
{
    if (t == current) {
        t->dead = true;
        return;
    }
    if (t->wait == WAIT_NONE) {
        struct thread *prev = NULL, *p = head;
        while (p != t) {
            prev = p;
            p = p->next;
        }
        if (prev)
            prev->next = t->next;
        else
            head = t->next;
        if (tail == t)
            tail = prev;
    }
    if (console_waiter == t)
        console_waiter = NULL;
    process_remove(t);
    thread_free(t);
}

bool process_break(void)
{
    if (!foreground)
        return false;
    console_write("^C\r\n");
    process_kill(foreground);
    return true;
}

static bool may_send(const struct thread *dest)
{
    return ((current->grants | dest->grants) & PROCESS_SERVICE) ||
           dest->parent == current->id;
}

static int message_send(uint64_t id, uint64_t addr, uint64_t size)
{
    if (size > DOVE_MSG_MAX)
        return DOVE_INVALID;
    struct thread *dest = process_find(id);
    if (!dest || !may_send(dest))
        return DOVE_NO_PROCESS;
    if (dest->msg_count == MAILBOX_CAPACITY)
        return DOVE_MAILBOX_FULL;
    struct dove_message msg = { .sender = current->id, .size = size, .principal = current->principal };
    if (size && !vm_user_read(current->space, msg.data, addr, size))
        return DOVE_INVALID;

    if (dest->wait == WAIT_MESSAGE) {
        if (!vm_user_write(dest->space, dest->wait_arg, &msg, sizeof(msg)))
            return DOVE_INVALID;
        dest->frame->rax = 0;
        dest->wait = WAIT_NONE;
        dest->wait_arg = 0;
        enqueue(dest);
    } else {
        unsigned slot = (dest->msg_head + dest->msg_count) % MAILBOX_CAPACITY;
        dest->mailbox[slot] = msg;
        dest->msg_count++;
    }
    return 0;
}

static struct irq_frame *message_receive(struct irq_frame *frame)
{
    uint64_t addr = frame->rdi;
    if (current->msg_count) {
        struct dove_message *msg = &current->mailbox[current->msg_head];
        if (!vm_user_write(current->space, addr, msg, sizeof(*msg))) {
            frame->rax = (uint64_t)DOVE_INVALID;
            return frame;
        }
        current->msg_head = (current->msg_head + 1) % MAILBOX_CAPACITY;
        current->msg_count--;
        frame->rax = 0;
        return frame;
    }
    if (!vm_user_writable(current->space, addr, sizeof(struct dove_message))) {
        frame->rax = (uint64_t)DOVE_INVALID;
        return frame;
    }
    current->wait_arg = addr;
    current->wait = WAIT_MESSAGE;
    return schedule(frame);
}

void console_wakeup(void)
{
    if (!console_waiter)
        return;
    int byte = console_get();
    if (byte == -1)
        return;
    console_waiter->frame->rax = (int64_t)byte;
    console_waiter->wait = WAIT_NONE;
    enqueue(console_waiter);
    console_waiter = NULL;
}

static struct irq_frame *console_read(struct irq_frame *frame)
{
    if (!(current->grants & PROCESS_CONSOLE) || console_waiter) {
        frame->rax = (uint64_t)DOVE_INVALID;
        return frame;
    }
    int byte = console_get();
    if (byte != -1) {
        frame->rax = (int64_t)byte;
        return frame;
    }
    console_waiter = current;
    current->wait = WAIT_CONSOLE;
    return schedule(frame);
}

static int64_t spawn_call(const struct irq_frame *frame)
{
    uint64_t data_size;
    if (!(current->grants & PROCESS_SPAWN) || frame->rsi <= sizeof(data_size) ||
        !vm_user_read(current->space, &data_size, frame->rdi, sizeof(data_size)))
        return DOVE_INVALID;
    uint64_t id = process_spawn(current->space, frame->rdi + sizeof(data_size),
                                frame->rsi - sizeof(data_size), data_size,
                                frame->rdx, current->principal,
                                current->grants & PROCESS_CONSOLE);
    if (!id)
        return DOVE_INVALID;
    if (current->grants & PROCESS_CONSOLE)
        foreground = process_find(id);
    return id;
}

static struct irq_frame *process_wait(struct irq_frame *frame)
{
    uint64_t id = frame->rdi;
    if (!id || id >= next_id || id == current->id) {
        frame->rax = (uint64_t)DOVE_INVALID;
        return frame;
    }
    const struct thread *child = process_find(id);
    if (!child || child->parent != current->id) {
        frame->rax = child ? (uint64_t)DOVE_INVALID : 0;
        return frame;
    }
    current->wait_arg = id;
    current->wait = WAIT_PROCESS;
    return schedule(frame);
}

struct irq_frame *process_call(struct irq_frame *frame)
{
    if ((frame->cs & 3) != 3) {
        frame->rax = (uint64_t)DOVE_INVALID;
        return frame;
    }
    switch (frame->rax) {
    case DOVE_EXIT:
        if (frame->rdi) {
            console_write("Process ");
            console_hex(current->id);
            console_write(" exited status=");
            console_hex(frame->rdi);
            console_write("\r\n");
        }
        thread_exit();
    case DOVE_DEBUG_WRITE:
        if (frame->rsi <= DOVE_DEBUG_MAX) {
            char buf[DOVE_DEBUG_MAX];
            if (vm_user_read(current->space, buf, frame->rdi, frame->rsi)) {
                console_write_n(buf, frame->rsi);
                frame->rax = frame->rsi;
                return frame;
            }
        }
        break;
    case DOVE_SELF:
        frame->rax = current->id;
        return frame;
    case DOVE_SEND:
        frame->rax = message_send(frame->rdi, frame->rsi, frame->rdx);
        return frame;
    case DOVE_RECEIVE:
        return message_receive(frame);
    case DOVE_TICKS:
        frame->rax = timer_ticks();
        return frame;
    case DOVE_CONSOLE_READ:
        return console_read(frame);
    case DOVE_SPAWN:
        frame->rax = spawn_call(frame);
        return frame;
    case DOVE_WAIT:
        return process_wait(frame);
    case DOVE_TIME:
        frame->rax = rtc_seconds();
        return frame;
    case DOVE_SET_USER:
        if (!(current->grants & PROCESS_SPAWN))
            break;
        current->principal = frame->rdi;
        frame->rax = 0;
        return frame;
    }
    frame->rax = (uint64_t)DOVE_INVALID;
    return frame;
}

struct irq_frame *schedule(struct irq_frame *frame)
{
    if (retired) {
        thread_free(retired);
        retired = NULL;
    }
    current->frame = frame;
    if (current != &idle) {
        if (current->dead) {
            if (current->id)
                process_remove(current);
            retired = current;
        } else if (current->wait == WAIT_NONE)
            enqueue(current);
    }
    current = &idle;
    if (head) {
        current = head;
        head = head->next;
        if (!head)
            tail = NULL;
    }
    vm_space_switch(current->space);
    cpu_disk_ports(current->grants & PROCESS_DISK);
    if (current->space)
        cpu_kernel_stack((uintptr_t)current);
    return current->frame;
}
