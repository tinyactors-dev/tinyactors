/* The clock the tool's waits and timers read, one file per platform (mise/lib/platform_files.rb):
 * tools/clock_linux.c reads the monotonic clock; tools/clock_macos.c reads the realtime clock,
 * since macOS cannot time a condition's waits on another. */
#ifndef TINYSCRIPT_CLOCK_H
#define TINYSCRIPT_CLOCK_H

#include <pthread.h>
#include <time.h>

/* A condition whose timed waits read the clock clock_now reads. */
void clock_condition_init(pthread_cond_t *condition);

/* The time on that clock. */
void clock_now(struct timespec *now);

#endif
