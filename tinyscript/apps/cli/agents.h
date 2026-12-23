/* The tinyscript tool's agents and the memory they share (apps/cli/agents.c): SharedArrayBuffer's
 * blocks, Atomics' waiter list, and test262's $262.agent, each agent a Script on a thread of its own. */
#ifndef TINYSCRIPT_AGENTS_H
#define TINYSCRIPT_AGENTS_H

#include "tinyscript.h"
#include "wire.h"

/* The blocks every executor of the process lends: one list, behind the agents' lock. */
extern const ta_tinyscript_shared_memory agents_shared_memory;

/* --cannot-block: the main agent cannot suspend, so its Atomics.wait throws a TypeError. */
void agents_cannot_block(void);

/* An atomics.* or agent.* frame of the realm's run, answered; 0 when it is malformed. */
int agents_frame(ta_tinyscript_session *invocation, const ta_wire_frame *frame);

/* Waits, until deadline on the monotonic clock (milliseconds), for this thread's next answer: a
 * broadcast its receiveBroadcast waits for, or the earliest waitAsync wake or timeout no later
 * than deadline (even when several are overdue). 1 once one is answered, 0 when the deadline
 * came or this thread waits for none, -1 when the reply failed. */
int agents_next(ta_tinyscript_session *invocation, double deadline);

/* Private WASM adapter: the caller resolves a guest descriptor afresh during the service call.
 * scope identifies the linear memory (ids from different instances must never meet). No guest
 * memory view is retained by a waiter; replies are copied, never delivered by re-entering WASM. */
typedef struct {
    const void *scope;
    const ta_tinyscript_shared_block *block;
    const ta_wire_frame *frame;
    ta_tinyscript_buffer *reply;
} agents_wasm_request;

int agents_wasm_frame(const agents_wasm_request *request);
int agents_wasm_next(const void *scope, double deadline, ta_tinyscript_buffer *reply);
void agents_wasm_close(const void *scope);

double agents_now(void);

/* apps/cli/main.c: runs an agent's source as a Script whose $262 the --global's module makes. */
int agents_run(ta_tinyscript_bytes source);

#endif
