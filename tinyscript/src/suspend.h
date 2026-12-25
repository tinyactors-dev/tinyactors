/* The compiled WebAssembly continuation frame. Slots are eight bytes, in the shadow region while
 * executing and in traced runtime locals or a generator's heap frame across a true suspension.
 * Ordinary calls, including those in a saved body, stay on the engine's synchronous stack. */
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
    TA_SUSPEND_HANDLER,
    TA_SUSPEND_HANDLER_BASE,
    /* Zero for no result; otherwise the destination's byte offset in this frame. Suspension
     * inputs use raw WebAssembly lanes. Offsets are eight-byte aligned. */
    TA_SUSPEND_RESULT,
    TA_SUSPEND_HEADER,
};

/* Internal dispatcher requests, disjoint from the intrinsic IDs. */
enum {
    TA_SUSPEND_ENTER = 65536, TA_SUSPEND_RETURN, TA_SUSPEND_FRAME,
};

/* The entry selector's high bit means an ordinary call using numeric runtime parameter lanes,
 * rather than restoring a saved continuation frame with raw WebAssembly lanes. */
enum { TA_SUSPEND_INVOKE = -2147483647 - 1 };

#endif
