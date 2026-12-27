#ifndef DOVE_SERIAL_H
#define DOVE_SERIAL_H

#include <stdint.h>

void serial_init(void);
void serial_enable_input(void);
void serial_interrupt(void);
void serial_put(uint8_t byte);

#endif
