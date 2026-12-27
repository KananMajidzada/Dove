#ifndef DOVE_SCREEN_H
#define DOVE_SCREEN_H

#include <stdint.h>

void screen_init(void);
void screen_put(uint8_t byte);
uint64_t screen_buffer(uint64_t *addr);

#endif
