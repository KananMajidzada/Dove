#include <stdbool.h>
#include "keyboard.h"
#include "console.h"
#include "io.h"

#define KBD_DATA    0x60
#define KBD_STATUS  0x64
#define KBD_COMMAND 0x64

static const char plain[] = "\0\0" "1234567890-=\b\tqwertyuiop[]\r\0"
                            "asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[] = "\0\0" "!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0"
                              "ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

static bool shift, ctrl, caps, extended;

static bool ready(uint8_t mask, uint8_t value)
{
    for (unsigned i = 0; i < 100000; i++) {
        if ((inb(KBD_STATUS) & mask) == value)
            return true;
    }
    return false;
}

static void drain(void)
{
    for (unsigned i = 0; i < 32 && (inb(KBD_STATUS) & 1); i++)
        inb(KBD_DATA);
}

void keyboard_init(void)
{
    if (inb(KBD_STATUS) == 0xff)
        return;
    drain();
    outb(KBD_COMMAND, 0x20);
    if (!ready(1, 1))
        return;
    uint8_t config = (inb(KBD_DATA) | 0x41) & (uint8_t)~0x10;
    outb(KBD_COMMAND, 0x60);
    if (!ready(2, 0))
        return;
    outb(KBD_DATA, config);
    if (!ready(2, 0))
        return;
    drain();
}

static void key(uint8_t code)
{
    bool pressed = !(code & 0x80);
    bool prefixed = extended;
    code &= 0x7f;
    extended = false;
    if (code == 0x1d) {
        ctrl = pressed;
        return;
    }
    if (prefixed && code != 0x1c && code != 0x35)
        return;
    if (code == 0x2a || code == 0x36) {
        shift = pressed;
        return;
    }
    if (!pressed)
        return;
    if (code == 0x3a) {
        caps = !caps;
        return;
    }
    if (code >= sizeof(plain) - 1)
        return;
    char ch = plain[code];
    bool letter = ch >= 'a' && ch <= 'z';
    if (letter && ctrl)
        ch &= 0x1f;
    else if (letter ? shift != caps : shift)
        ch = shifted[code];
    if (ch)
        console_input(ch);
}

void keyboard_interrupt(void)
{
    while (inb(KBD_STATUS) & 1) {
        uint8_t code = inb(KBD_DATA);
        if (code == 0xe0)
            extended = true;
        else
            key(code);
    }
}
