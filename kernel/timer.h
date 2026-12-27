#ifndef DOVE_TIMER_H
#define DOVE_TIMER_H

#include <stdint.h>

#define TIMER_HZ 100u

void timer_init(void);
uint64_t timer_ticks(void);
uint64_t rtc_seconds(void);

#endif
