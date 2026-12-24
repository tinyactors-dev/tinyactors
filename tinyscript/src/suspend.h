/* The compiled WebAssembly continuation frame. Slots are eight bytes, in the shadow region while
 * executing, in traced runtime locals while a call waits, and in a generator's traced heap frame
 * across a yield. Shallow calls can stay on the engine stack until their budget runs out. */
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
    TA_SUSPEND_TARGET,
    TA_SUSPEND_ARGUMENTS,
    TA_SUSPEND_COUNT,
    TA_SUSPEND_COMPLETION,
    TA_SUSPEND_RESULT,
    TA_SUSPEND_HEADER,
};

/* RESULT is zero for no result; otherwise its low i32 is the destination's byte offset in the
 * frame, with bit zero marking an i32 result returned in the runtime's numeric lane. Suspension
 * intrinsics (including generator start) already receive raw lanes and never set that bit.
 * Offsets are eight-byte aligned. Its nonzero value also tells the driver to consume a result. */
enum { TA_SUSPEND_RESULT_NUMERIC_I32 = 1 };

/* Internal dispatcher requests, disjoint from the intrinsic IDs. */
enum {
    TA_SUSPEND_ENTER = 65536, TA_SUSPEND_CALL, TA_SUSPEND_INDIRECT, TA_SUSPEND_RETURN,
    TA_SUSPEND_TAIL_CALL, TA_SUSPEND_TAIL_INDIRECT, TA_SUSPEND_ENGINE_TAIL, TA_SUSPEND_FRAME,
    /* A compact call window targeting the full dispatcher. COUNT - 3 is the supplied arity;
     * its final lane is ignored, as in the compiler-built compact adapter. */
    TA_SUSPEND_DISPATCH, TA_SUSPEND_TAIL_DISPATCH
};
enum { TA_SUSPEND_NORMAL, TA_SUSPEND_WAITING, TA_SUSPEND_THROWN, TA_SUSPEND_TAIL_ENTERED };

/* The entry selector's high bit means an ordinary call using numeric runtime parameter lanes,
 * rather than restoring a saved continuation frame with raw WebAssembly lanes. */
enum { TA_SUSPEND_INVOKE = -2147483647 - 1 };

#endif
