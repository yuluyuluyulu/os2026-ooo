#ifndef __KERN_DRIVER_CLOCK_H__
#define __KERN_DRIVER_CLOCK_H__

#include <defs.h>

extern volatile size_t ticks;

void clock_init(void);
void clock_set_next_event(void);
uint64_t clock_read_time(void);
#define CLOCK_TICK_CYCLES 100000UL

#endif /* !__KERN_DRIVER_CLOCK_H__ */
