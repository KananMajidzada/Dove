#include "serial.h"
#include "io.h"
#include "console.h"

#define COM1 0x3f8

void serial_init(void)
{
    outb(COM1 + 1, 0);
    outb(COM1 + 3, 0x80);
    outb(COM1, 1);
    outb(COM1 + 1, 0);
    outb(COM1 + 3, 3);
    outb(COM1 + 2, 0x07);
    outb(COM1 + 4, 0x0b);
}

void serial_put(uint8_t byte)
{
    while (!(inb(COM1 + 5) & 0x20))
        __asm__ volatile ("pause");
    outb(COM1, byte);
}

void serial_enable_input(void)
{
    outb(COM1 + 1, 1);
}

void serial_interrupt(void)
{
    for (;;) {
        uint8_t status = inb(COM1 + 5);
        if (status == 0xff)
            break;
        if (status & 0x1e)
            console_lost();
        if (!(status & 1))
            break;
        uint8_t byte = inb(COM1);
        if (!(status & 0x1c))
            console_input(byte);
    }
}
