/* What the tool needs of the operating system that differs between them, one file per platform
 * (mise/lib/platform_files.rb chooses by suffix): apps/cli/platform_linux.c and
 * apps/cli/platform_macos.c. Today that is the clock the tool's waits and timers read: Linux's
 * monotonic clock, or on macOS the realtime clock, since macOS cannot time a condition's waits on
 * another. */
#ifndef TINYSCRIPT_PLATFORM_H
#define TINYSCRIPT_PLATFORM_H

#include <pthread.h>
#include <time.h>

/* A condition whose timed waits read the clock platform_clock_now reads. */
void platform_condition_init(pthread_cond_t *condition);

/* The time on that clock. */
void platform_clock_now(struct timespec *now);

#endif
