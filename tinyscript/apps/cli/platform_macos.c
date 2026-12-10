/* The platform on macOS: the realtime clock, the only one a condition's timed waits read there. A
 * change of the system's time moves a pending wait's deadline with it. */
#define _XOPEN_SOURCE 700 /* A feature-test macro: clock_gettime. */
#include "platform.h"

void platform_condition_init(pthread_cond_t *condition)
{
    pthread_cond_init(condition, NULL);
}

void platform_clock_now(struct timespec *now)
{
    clock_gettime(CLOCK_REALTIME, now);
}
