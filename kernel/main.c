#include <stdint.h>
#include <stddef.h>
#include "memory.h"
#include "cpu.h"
#include "console.h"
#include "keyboard.h"
#include "screen.h"
#include "serial.h"
#include "timer.h"
#include "thread.h"

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t requests_start[] = {
    0xf6b8f4b39de7d1ae, 0xfab91a6940fcb9cf,
    0x785c6ed015d3e316, 0x181e920a7852b9d9
};

__attribute__((used, section(".limine_requests")))
static volatile uint64_t base_revision[] = {
    0xf9562b2d5c95a6c8, 0x6a7b384944536bdc, 3
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t requests_end[] = {
    0xadc0e0531bb10d03, 0x9572709f31764c62
};

extern const uint8_t object_image_start[], object_image_end[];
extern const uint8_t dsh_image_start[], dsh_image_end[];

static uint64_t spawn_image(const uint8_t *begin, const uint8_t *end, uint64_t arg, uint64_t principal, unsigned grants)
{
    size_t size = (uintptr_t)end - (uintptr_t)begin;
    if (size <= sizeof(uint64_t))
        return 0;
    uint64_t data_size;
    __builtin_memcpy(&data_size, begin, sizeof(data_size));
    return process_spawn(0, (uintptr_t)begin + sizeof(data_size), size - sizeof(data_size), data_size, arg, principal, grants);
}

static void startup(void *arg)
{
    (void)arg;
    console_write("kernel: interrupts enabled\r\n");
    uint64_t server = spawn_image(object_image_start, object_image_end, 0, 0, PROCESS_DISK | PROCESS_SERVICE);
    if (!server || !spawn_image(dsh_image_start, dsh_image_end, server, 1, PROCESS_CONSOLE | PROCESS_SPAWN))
        console_write("Initial process creation failed\r\n");
}

void kmain(void)
{
    serial_init();
    screen_init();
    if (base_revision[2] != 0) {
        console_write("Unsupported Limine base revision\r\n");
        return;
    }
    console_write("d:     ____\r\n"
                  "d:    / __ \\____ _   _____\r\n"
                  "d:   / / / / __ \\ | / / _ \\\r\n"
                  "d:  / /_/ / /_/ / |/ /  __/\r\n"
                  "d: /_____/\\____/|___/\\___/\r\n"
                  "\r\n"
                  "Dove 0.1.0 (x86_64)\r\n"
                  "Copyright (c) Kanan Majidzada\r\n\r\n");
    cpu_init();
    if (!memory_init()) {
        console_write("Physical memory initialization failed\r\n");
        return;
    }
    if (!vm_init()) {
        console_write("Virtual memory initialization failed\r\n");
        return;
    }
    console_write("kernel: memory initialized\r\n");
    if (!thread_create(startup, NULL)) {
        console_write("Initial thread creation failed\r\n");
        return;
    }
    keyboard_init();
    timer_init();
    serial_enable_input();
    for (;;)
        __asm__ volatile ("sti; hlt" : : : "memory");
}
