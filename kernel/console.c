#include <stdbool.h>
#include "console.h"
#include "cpu.h"
#include "screen.h"
#include "serial.h"
#include "thread.h"

#define INPUT_CAPACITY 512

static uint8_t input[INPUT_CAPACITY];
static unsigned input_head, input_count;
static bool input_lost;

void console_write_n(const char *s, size_t size)
{
    uint64_t flags = irq_save();
    for (size_t i = 0; i < size; i++) {
        serial_put(s[i]);
        screen_put(s[i]);
    }
    irq_restore(flags);
}

void console_write(const char *s)
{
    size_t size = 0;
    while (s[size])
        size++;
    console_write_n(s, size);
}

void console_hex(uint64_t value)
{
    const char digits[] = "0123456789abcdef";
    char buf[18] = "0x";

    for (unsigned i = 0; i < 16; i++)
        buf[i + 2] = digits[(value >> (60 - 4 * i)) & 15];
    console_write_n(buf, sizeof(buf));
}

void console_lost(void)
{
    input_head = input_count = 0;
    input_lost = true;
}

void console_input(uint8_t byte)
{
    if (byte == 3 && process_break()) {
        input_head = input_count = 0;
        return;
    }
    if (input_count == INPUT_CAPACITY)
        console_lost();
    input[(input_head + input_count) % INPUT_CAPACITY] = byte;
    input_count++;
}

int console_get(void)
{
    if (input_lost) {
        input_lost = false;
        return -2;
    }
    if (!input_count)
        return -1;
    uint8_t byte = input[input_head];
    input_head = (input_head + 1) % INPUT_CAPACITY;
    input_count--;
    return byte;
}
