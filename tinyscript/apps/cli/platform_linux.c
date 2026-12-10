/* The platform on Linux: the monotonic clock, which a condition's timed waits can read. */
#define _XOPEN_SOURCE 700 /* A feature-test macro: clock_gettime and pthread_condattr_setclock. */
#include "platform.h"

void platform_condition_init(pthread_cond_t *condition)
{
    pthread_condattr_t attributes;
    pthread_condattr_init(&attributes);
    pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
    pthread_cond_init(condition, &attributes);
    pthread_condattr_destroy(&attributes);
}

void platform_clock_now(struct timespec *now)
{
    clock_gettime(CLOCK_MONOTONIC, now);
}
