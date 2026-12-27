#ifndef DOVE_CONSOLE_H
#define DOVE_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

void console_write(const char *s);
void console_write_n(const char *s, size_t size);
void console_hex(uint64_t value);
void console_input(uint8_t byte);
void console_lost(void);
int console_get(void);

#endif
