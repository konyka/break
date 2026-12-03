#pragma once
#include <core/types.h>

void  time_init(void);
f64   time_seconds(void);
u64   time_microseconds(void);
bool  time_microseconds_checked(u64 *out_us);
f64   time_delta_since(u64 last_us);
void  time_sleep_us(u64 microseconds);

#ifdef BREAK_PLATFORM_TIME_TESTING
void time_set_failure_for_test(bool failure);
void time_set_overflow_for_test(bool overflow);
#endif
