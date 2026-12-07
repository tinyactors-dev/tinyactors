/* The tinyscript tool's agents and the memory they share (tools/agents.c): SharedArrayBuffer's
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
int agents_frame(ta_tinyscript_invocation *invocation, const ta_wire_frame *frame);

/* Waits, until deadline on the monotonic clock (milliseconds), for this thread's next answer: a
 * broadcast its receiveBroadcast waits for, or a waitAsync woken or timed out. 1 once one is
 * answered, 0 when the deadline came or this thread waits for none, -1 when the reply failed. */
int agents_next(ta_tinyscript_invocation *invocation, double deadline);

double agents_now(void);

/* tools/main.c: runs an agent's source as a Script whose $262 the --global's module makes. */
int agents_run(ta_tinyscript_bytes source);

#endif
