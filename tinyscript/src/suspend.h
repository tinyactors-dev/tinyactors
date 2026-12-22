/* The compiled WebAssembly continuation frame. Slots are eight bytes, in the shadow region while
 * executing and in a generator's traced frame between entries. No engine stack survives a yield. */
#ifndef TA_SUSPEND_H
#define TA_SUSPEND_H

enum {
    TA_SUSPEND_FUNCTION,
    TA_SUSPEND_POSITION,
    TA_SUSPEND_WIDTH,
    TA_SUSPEND_KIND,
    TA_SUSPEND_INPUT,
    TA_SUSPEND_OPERATION,
    TA_SUSPEND_VALUE,
    TA_SUSPEND_HEADER,
};

/* The entry selector's high bit means an ordinary call using numeric runtime parameter lanes,
 * rather than restoring a saved continuation frame with raw WebAssembly lanes. */
enum { TA_SUSPEND_INVOKE = -2147483647 - 1 };

#endif
