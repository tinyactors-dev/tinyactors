/* The tinyscript tool's agents and the memory they share. The library calls no thread or clock
 * function; this host does, as any embedder of shared memory would:
 *
 * - SharedArrayBuffer's blocks, from calloc, counted references, named by a growing id, for every
 *   executor of the process;
 * - Atomics' waiter list (ECMA-262 25.4.3, WaiterList): one list in the order the waits came, a
 *   waiter at a byte index of a block. A wait compares the element and joins the list under the
 *   lock a notify takes, so no notify falls between them. A sync waiter is its thread, parked on the
 *   condition; a waitAsync waiter is its async request, answered by its own thread (agents_next);
 * - test262's agents (INTERPRETING.md, $262.agent): each a Script on a thread of its own, with its
 *   own executor; broadcast hands each one a block and a value, and waits until each took it or
 *   ended; reports queue in the order they came.
 *
 * One lock guards it all, and one condition says that something changed, its timed waits on the
 * clock deadlines read (platform.h). */
#define _XOPEN_SOURCE 700 /* A feature-test macro: POSIX 2008 threads and clocks. */
#include "agents.h"
#include "platform.h"

#include <errno.h>
#include <math.h> /* INFINITY */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    /* A broadcast's value: a Number, or a BigInt of at most this many bytes. */
    BROADCAST_BYTES = 16,
    /* An agent's thread: room for the compiler's recursion, as the main thread's. */
    AGENT_STACK_BYTES = 64 * 1024 * 1024,
};

typedef struct agent_block {
    ta_tinyscript_shared_block block;
    struct agent_block *next;
    uint32_t references;
} agent_block;

/* A waiter: its thread (owner), the async request a waitAsync answers (async), and its deadline.
 * notify sets woken and replaces the deadline with the wake time, leaving removal to its owner. */
typedef struct waiter {
    struct waiter *next;
    const void *owner;
    const void *scope;
    uint64_t block, index, async;
    double deadline;
    int woken;
} waiter;

/* A broadcast an agent has not taken yet: its block's id and its value. */
typedef struct {
    int held;
    uint64_t block;
    ta_wire_value value;
    uint8_t bytes[BROADCAST_BYTES];
} broadcast;

typedef struct agent {
    struct agent *next;
    pthread_t thread;
    ta_tinyscript_bytes source;
    broadcast mailbox;
    int ready, ended; /* It asked for a broadcast; its Script ended. */
} agent;

typedef struct report {
    struct report *next;
    size_t length;
    uint8_t text[];
} report;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    agent_block *blocks;
    uint64_t next_block;
    waiter *waiters;
    agent *agents;
    report *reports, **last_report;
    int cannot_block;
} world = {.lock = PTHREAD_MUTEX_INITIALIZER, .last_report = &world.reports};

static pthread_once_t world_once = PTHREAD_ONCE_INIT;

/* This thread: its address names it as a waiter's owner; its agent, NULL on the main thread; and
 * the async request its receiveBroadcast waits on. */
static _Thread_local char self;
static _Thread_local agent *current;
static _Thread_local struct { int pending; uint64_t id; } receiving;
static _Thread_local const agents_wasm_request *wasm_request;

static void world_start(void)
{
    platform_condition_init(&world.changed);
}

static void world_lock(void)
{
    pthread_once(&world_once, world_start);
    pthread_mutex_lock(&world.lock);
}

static void world_unlock(void)
{
    pthread_mutex_unlock(&world.lock);
}

double agents_now(void)
{
    struct timespec time;
    platform_clock_now(&time);
    return (double)time.tv_sec * 1000 + (double)time.tv_nsec / 1e6;
}

/* Waits on the condition until deadline (milliseconds on agents_now's clock; +Infinity for none). */
static void world_wait(double deadline)
{
    if (!(deadline < INFINITY)) {
        pthread_cond_wait(&world.changed, &world.lock);
        return;
    }
    time_t seconds = (time_t)(deadline / 1000);
    struct timespec until = {seconds, (long)((deadline - (double)seconds * 1000) * 1e6)};
    if (until.tv_nsec >= 1000000000L) until.tv_nsec = 999999999L;
    pthread_cond_timedwait(&world.changed, &world.lock, &until);
}

void agents_cannot_block(void)
{
    world.cannot_block = 1;
}

/* The blocks. */

static ta_tinyscript_shared_block *shared_create(void *context, const ta_tinyscript_shared_request *request)
{
    (void)context;
    agent_block *made = calloc(1, sizeof *made);
    uint8_t *data = made ? calloc(request->max_length ? request->max_length : 1, 1) : NULL;
    if (!data) {
        free(made);
        return NULL;
    }
    world_lock();
    made->block = (ta_tinyscript_shared_block){data, request->max_length, request->length, ++world.next_block, request->growable};
    made->references = 1;
    made->next = world.blocks;
    world.blocks = made;
    world_unlock();
    return &made->block;
}

/* The block of an id, under the lock. */
static agent_block *block_named(uint64_t id)
{
    for (agent_block *block = world.blocks; block; block = block->next)
        if (block->block.id == id) return block;
    return NULL;
}

static ta_tinyscript_shared_block *shared_open(void *context, uint64_t id)
{
    (void)context;
    world_lock();
    agent_block *block = block_named(id);
    if (block) ++block->references;
    world_unlock();
    return block ? &block->block : NULL;
}

static void shared_release(void *context, ta_tinyscript_shared_block *released)
{
    (void)context;
    agent_block *freed = NULL;
    world_lock();
    for (agent_block **at = &world.blocks; *at; at = &(*at)->next) {
        if (&(*at)->block != released) continue;
        if (--(*at)->references == 0) {
            freed = *at;
            *at = freed->next;
        }
        break;
    }
    world_unlock();
    if (freed) {
        free(freed->block.data);
        free(freed);
    }
}

const ta_tinyscript_shared_memory agents_shared_memory = {NULL, shared_create, shared_open, shared_release};

/* Replies. */

typedef struct {
    uint8_t bytes[128];
    ta_buffer output;
    ta_writer writer;
} reply_frame;

static void reply_start(reply_frame *frame, uint64_t kind, uint64_t id)
{
    frame->output = (ta_buffer){frame->bytes, sizeof frame->bytes, 0};
    frame->writer = (ta_writer){&frame->output, false};
    ta_wire_prefix(&frame->writer, &(ta_wire_head){3, kind, id});
}

static int reply_send(ta_tinyscript_session *invocation, reply_frame *frame)
{
    if (frame->writer.failed) return 0;
    if (invocation)
        return ta_tinyscript_reply(invocation, (ta_bytes){frame->output.data, frame->output.length}) == TA_TINYSCRIPT_OK;
    if (!wasm_request || frame->output.length > wasm_request->reply->capacity) return 0;
    memcpy(wasm_request->reply->data, frame->output.data, frame->output.length);
    wasm_request->reply->length = frame->output.length;
    return 1;
}

/* [2, id, value]; undefined for a NULL value. */
static int reply_value(ta_tinyscript_session *invocation, uint64_t id, const ta_wire_value *value)
{
    reply_frame frame;
    reply_start(&frame, TA_WIRE_REPLY, id);
    if (value) ta_wire_value_write(&frame.writer, value, NULL);
    else ta_write(&frame.writer, (ta_bytes){(const uint8_t[]){TA_CBOR_UNDEFINED}, 1});
    return reply_send(invocation, &frame);
}

static int reply_text(ta_tinyscript_session *invocation, uint64_t id, const char *answer)
{
    return reply_value(invocation, id, &(ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {(const uint8_t *)answer, strlen(answer)}});
}

/* [3, id, {name, message}]: the TypeError of an agent that cannot suspend (AgentCanSuspend). */
static int reply_cannot_suspend(ta_tinyscript_session *invocation, uint64_t id)
{
    static const char name[] = "TypeError", text[] = "Atomics.wait cannot suspend this agent";
    reply_frame frame;
    reply_start(&frame, TA_WIRE_THROWN_REPLY, id);
    ta_cbor_head(&frame.writer, TA_CBOR_MAP, 2);
    ta_wire_value_write(&frame.writer, &(ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {(const uint8_t *)"name", 4}}, NULL);
    ta_wire_value_write(&frame.writer, &(ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {(const uint8_t *)name, sizeof name - 1}}, NULL);
    ta_wire_value_write(&frame.writer, &(ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {(const uint8_t *)"message", 7}}, NULL);
    ta_wire_value_write(&frame.writer, &(ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {(const uint8_t *)text, sizeof text - 1}}, NULL);
    return reply_send(invocation, &frame);
}

/* [2, id, [shared [block], value]]: a broadcast, for receiveBroadcast's promise. */
static int reply_broadcast(ta_tinyscript_session *invocation, uint64_t id, const broadcast *message)
{
    reply_frame frame;
    reply_start(&frame, TA_WIRE_REPLY, id);
    ta_cbor_head(&frame.writer, TA_CBOR_ARRAY, 2);
    ta_cbor_head(&frame.writer, TA_CBOR_TAG, TA_CBOR_TAG_SHARED);
    ta_cbor_head(&frame.writer, TA_CBOR_ARRAY, 1);
    ta_cbor_head(&frame.writer, TA_CBOR_UNSIGNED, message->block);
    ta_wire_value value = message->value;
    value.bytes.data = message->bytes;
    ta_wire_value_write(&frame.writer, &value, NULL);
    return reply_send(invocation, &frame);
}

/* Atomics. */

/* A frame's [shared [block], ...] head: the block's id, the rest of the values read into values. */
typedef struct {
    uint64_t block;
    ta_wire_value values[5];
    uint64_t count;
} atomics_arguments;

static int read_atomics(const ta_wire_frame *frame, atomics_arguments *read)
{
    uint64_t count, tag, items;
    ta_bytes arguments = frame->arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) || count < 2 || count > 6 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_TAG, &tag) || tag != TA_CBOR_TAG_SHARED ||
        !ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &items) || items != 1 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_UNSIGNED, &read->block)) return 0;
    read->count = count - 1;
    for (uint64_t index = 0; index < read->count; ++index)
        if (!ta_wire_value_read(&arguments, &read->values[index])) return 0;
    return arguments.length == 0 && read->values[0].kind == TA_WIRE_NUMBER;
}

/* A Number or a BigInt of the wire as an element's 64 bits, two's complement. */
static int wire_bits(const ta_wire_value *value, uint64_t *bits)
{
    if (value->kind == TA_WIRE_NUMBER) {
        *bits = (uint64_t)(int64_t)value->number;
        return 1;
    }
    if ((value->kind != TA_WIRE_BIGINT_POSITIVE && value->kind != TA_WIRE_BIGINT_NEGATIVE) || value->bytes.length > 8) return 0;
    uint64_t magnitude = 0;
    for (size_t index = 0; index < value->bytes.length; ++index) magnitude = magnitude << 8 | value->bytes.data[index];
    *bits = value->kind == TA_WIRE_BIGINT_NEGATIVE ? ~magnitude : magnitude;
    return 1;
}

static void waiter_append(waiter *added)
{
    waiter **at = &world.waiters;
    while (*at) at = &(*at)->next;
    *at = added;
}

static void waiter_remove(const waiter *removed)
{
    for (waiter **at = &world.waiters; *at; at = &(*at)->next)
        if (*at == removed) {
            *at = removed->next;
            return;
        }
}

/* atomics.notify [shared [block], index, count]: wakes the first count waiters at the index, in the
 * order they came; answers how many. */
static int atomics_notify(ta_tinyscript_session *invocation, uint64_t id, const atomics_arguments *read)
{
    if (read->count != 2 || read->values[1].kind != TA_WIRE_NUMBER) return 0;
    double wake = read->values[1].number, woken = 0;
    world_lock();
    double now = agents_now();
    for (waiter *each = world.waiters; each && woken < wake; each = each->next) {
        if (each->scope != (wasm_request ? wasm_request->scope : NULL) || each->woken ||
            each->deadline <= now || each->block != read->block || (double)each->index != read->values[0].number) continue;
        each->woken = 1;
        each->deadline = now;
        ++woken;
    }
    pthread_cond_broadcast(&world.changed);
    world_unlock();
    return reply_value(invocation, id, &(ta_wire_value){.kind = TA_WIRE_NUMBER, .number = woken});
}

/* The element at the waiter's index equals the value it expects: a sequentially consistent load of
 * 4 or 8 bytes, under the lock. */
static int element_equals(const ta_tinyscript_shared_block *block, const atomics_arguments *read)
{
    double at = read->values[0].number, size = read->values[1].number;
    uint64_t expected, seen;
    if (!wire_bits(&read->values[2], &expected) || (size != 4 && size != 8) || !(at >= 0) ||
        at + size > (double)atomic_load_explicit((const _Atomic size_t *)&block->length, memory_order_seq_cst) ||
        at != (double)(uint64_t)at || (uint64_t)at % (uint64_t)size != 0 ||
        !block->data) return -1;
    const void *element = block->data + (size_t)at;
    seen = size == 8 ? atomic_load_explicit((const _Atomic uint64_t *)element, memory_order_seq_cst) :
        atomic_load_explicit((const _Atomic uint32_t *)element, memory_order_seq_cst);
    if (size == 4) expected &= UINT32_MAX;
    return seen == expected;
}

/* atomics.wait [shared [block], index, size, value, timeout] and atomics.waitAsync (its async
 * request's id after them). A sync wait parks this thread until a notify or its timeout; a
 * waitAsync joins the list and answers "async", its own answer coming from agents_next. */
static int atomics_wait(ta_tinyscript_session *invocation, const ta_wire_frame *frame, const atomics_arguments *read)
{
    int queued = ta_equal(frame->method, ta_text("atomics.waitAsync"));
    if (read->count != (queued ? 5u : 4u) || read->values[3].kind != TA_WIRE_NUMBER) return 0;
    if (!queued && world.cannot_block && !current) return reply_cannot_suspend(invocation, frame->id);
    double timeout = read->values[3].number, deadline = timeout < INFINITY ? agents_now() + timeout : INFINITY;
    waiter parked = {.owner = &self, .scope = wasm_request ? wasm_request->scope : NULL,
        .block = read->block, .index = (uint64_t)read->values[0].number, .deadline = deadline};
    world_lock();
    agent_block *block = block_named(read->block);
    const ta_tinyscript_shared_block *shared = wasm_request ? wasm_request->block : block ? &block->block : NULL;
    int equal = shared && shared->id == read->block ? element_equals(shared, read) : -1;
    if (equal <= 0) {
        world_unlock();
        return equal < 0 ? 0 : reply_text(invocation, frame->id, "not-equal");
    }
    if (queued) {
        waiter *made = malloc(sizeof *made);
        if (!made || read->values[4].kind != TA_WIRE_NUMBER) {
            world_unlock();
            free(made);
            return 0;
        }
        parked.async = (uint64_t)read->values[4].number;
        *made = parked;
        waiter_append(made);
        world_unlock();
        return reply_text(invocation, frame->id, "async");
    }
    waiter_append(&parked);
    while (!parked.woken && agents_now() < deadline) world_wait(deadline);
    waiter_remove(&parked);
    world_unlock();
    return reply_text(invocation, frame->id, parked.woken ? "ok" : "timed-out");
}

/* Agents. */

static void *agent_main(void *argument)
{
    agent *started = argument;
    current = started;
    agents_run(started->source);
    world_lock();
    started->ended = 1;
    pthread_cond_broadcast(&world.changed);
    world_unlock();
    return NULL;
}

/* agent.start [source]: a new agent runs the source on a thread of its own. */
static int agent_start(const ta_wire_value *source)
{
    if (source->kind != TA_WIRE_TEXT) return 0;
    agent *made = calloc(1, sizeof *made);
    uint8_t *copy = made ? malloc(source->bytes.length + 1) : NULL;
    if (!copy) {
        free(made);
        return 0;
    }
    memcpy(copy, source->bytes.data, source->bytes.length);
    copy[source->bytes.length] = 0;
    made->source = (ta_tinyscript_bytes){copy, source->bytes.length};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, AGENT_STACK_BYTES);
    world_lock();
    int failed = pthread_create(&made->thread, &attributes, agent_main, made);
    if (!failed) {
        pthread_detach(made->thread);
        made->next = world.agents;
        world.agents = made;
    }
    world_unlock();
    pthread_attr_destroy(&attributes);
    if (failed) {
        free(copy);
        free(made);
    }
    return !failed;
}

/* agent.broadcast [shared [block], value]: each agent's mailbox gets it; returns once each took it
 * or ended. */
static int agent_broadcast(ta_bytes arguments)
{
    uint64_t tag, items;
    broadcast message = {.held = 1};
    if (!ta_cbor_read_head(&arguments, TA_CBOR_TAG, &tag) || tag != TA_CBOR_TAG_SHARED ||
        !ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &items) || items != 1 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_UNSIGNED, &message.block) ||
        !ta_wire_value_read(&arguments, &message.value) || message.value.bytes.length > BROADCAST_BYTES ||
        (message.value.kind != TA_WIRE_NUMBER && message.value.kind != TA_WIRE_BIGINT_POSITIVE &&
         message.value.kind != TA_WIRE_BIGINT_NEGATIVE)) return 0;
    if (message.value.bytes.length) memcpy(message.bytes, message.value.bytes.data, message.value.bytes.length);
    world_lock();
    for (agent *each = world.agents; each; each = each->next)
        if (!each->ended) each->mailbox = message;
    pthread_cond_broadcast(&world.changed);
    for (;;) {
        int waiting = 0;
        for (agent *each = world.agents; each; each = each->next) waiting |= each->mailbox.held && !each->ended;
        if (!waiting) break;
        world_wait(INFINITY);
    }
    world_unlock();
    return 1;
}

/* agent.report [text]: queued for getReport. */
static int agent_report(const ta_wire_value *text)
{
    if (text->kind != TA_WIRE_TEXT) return 0;
    report *made = malloc(sizeof *made + text->bytes.length);
    if (!made) return 0;
    made->next = NULL;
    made->length = text->bytes.length;
    memcpy(made->text, text->bytes.data, text->bytes.length);
    world_lock();
    *world.last_report = made;
    world.last_report = &made->next;
    world_unlock();
    return 1;
}

/* agent.getReport []: the first report not taken yet, or null. */
static int agent_get_report(ta_tinyscript_session *invocation, uint64_t id)
{
    world_lock();
    report *taken = world.reports;
    if (taken) {
        world.reports = taken->next;
        if (!world.reports) world.last_report = &world.reports;
    }
    world_unlock();
    ta_wire_value value = {.kind = TA_WIRE_NULL};
    if (taken) value = (ta_wire_value){.kind = TA_WIRE_TEXT, .bytes = {taken->text, taken->length}};
    int replied = reply_value(invocation, id, &value);
    free(taken);
    return replied;
}

static void agent_sleep(double milliseconds)
{
    if (!(milliseconds > 0)) return;
    time_t seconds = (time_t)(milliseconds / 1000);
    struct timespec pause = {seconds, (long)((milliseconds - (double)seconds * 1000) * 1e6)};
    while (nanosleep(&pause, &pause) != 0 && errno == EINTR) {}
}

static int agent_frame(ta_tinyscript_session *invocation, const ta_wire_frame *frame)
{
    uint64_t count;
    ta_bytes arguments = frame->arguments;
    ta_wire_value first = {.kind = TA_WIRE_NULL};
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count)) return 0;
    if (ta_equal(frame->method, ta_text("agent.receiveBroadcast"))) {
        if (frame->kind != TA_WIRE_ASYNC_REQUEST || count != 0 || !current || receiving.pending) return 0;
        receiving.pending = 1;
        receiving.id = frame->id;
        world_lock();
        current->ready = 1;
        world_unlock();
        return 1;
    }
    if (frame->kind != TA_WIRE_REQUEST) return 0;
    if (ta_equal(frame->method, ta_text("agent.broadcast")))
        return count == 2 && agent_broadcast(arguments) && reply_value(invocation, frame->id, NULL);
    if (ta_equal(frame->method, ta_text("agent.getReport"))) return count == 0 && agent_get_report(invocation, frame->id);
    if (ta_equal(frame->method, ta_text("agent.monotonicNow")))
        return count == 0 && reply_value(invocation, frame->id, &(ta_wire_value){.kind = TA_WIRE_NUMBER, .number = (double)(int64_t)agents_now()});
    if (ta_equal(frame->method, ta_text("agent.leaving"))) return count == 0 && reply_value(invocation, frame->id, NULL);
    if (count != 1 || !ta_wire_value_read(&arguments, &first)) return 0;
    if (ta_equal(frame->method, ta_text("agent.start"))) return agent_start(&first) && reply_value(invocation, frame->id, NULL);
    if (ta_equal(frame->method, ta_text("agent.report"))) return agent_report(&first) && reply_value(invocation, frame->id, NULL);
    if (ta_equal(frame->method, ta_text("agent.sleep")) && first.kind == TA_WIRE_NUMBER) {
        agent_sleep(first.number);
        return reply_value(invocation, frame->id, NULL);
    }
    return 0;
}

int agents_frame(ta_tinyscript_session *invocation, const ta_wire_frame *frame)
{
    if (frame->method.length > 6 && ta_equal((ta_bytes){frame->method.data, 6}, ta_text("agent.")))
        return agent_frame(invocation, frame);
    atomics_arguments read;
    if (frame->kind != TA_WIRE_REQUEST || !read_atomics(frame, &read)) return 0;
    if (ta_equal(frame->method, ta_text("atomics.notify"))) return atomics_notify(invocation, frame->id, &read);
    return atomics_wait(invocation, frame, &read);
}

/* This thread's next answer, under the lock: a broadcast its receiveBroadcast waits for, or a
 * waitAsync woken or past its deadline, taken off the list (*answer the waiter, *timed whether it
 * timed out). 0 when none is due; *next the earliest deadline of those still waiting, and
 * *pending whether any is. */
typedef struct {
    broadcast message;
    waiter *answer;
    double next;
    int timed, pending;
} due_answer;

static int answer_due(due_answer *due, double deadline)
{
    double now = agents_now();
    due->next = INFINITY;
    due->pending = receiving.pending;
    if (receiving.pending && current && current->mailbox.held) {
        due->message = current->mailbox;
        current->mailbox.held = 0;
        pthread_cond_broadcast(&world.changed);
        return 1;
    }
    for (waiter *each = world.waiters; each; each = each->next) {
        if (each->owner != &self || each->scope != (wasm_request ? wasm_request->scope : NULL)) continue;
        if (each->deadline <= now && each->deadline <= deadline &&
            (!due->answer || each->deadline < due->answer->deadline)) {
            due->answer = each;
        }
        due->pending = 1;
        if (each->deadline < due->next) due->next = each->deadline;
    }
    if (due->answer) {
        waiter_remove(due->answer);
        due->timed = !due->answer->woken;
        return 1;
    }
    return 0;
}

int agents_next(ta_tinyscript_session *invocation, double deadline)
{
    due_answer due = {0};
    world_lock();
    for (;;) {
        if (answer_due(&due, deadline)) break;
        /* An unbounded waitAsync alone does not keep a WASM instance's host loop alive. */
        if (!due.pending || agents_now() >= deadline || (wasm_request && due.next == INFINITY && deadline == INFINITY)) {
            world_unlock();
            return 0;
        }
        world_wait(due.next < deadline ? due.next : deadline);
    }
    world_unlock();
    if (!due.answer) {
        receiving.pending = 0;
        return reply_broadcast(invocation, receiving.id, &due.message) ? 1 : -1;
    }
    uint64_t id = due.answer->async;
    int timed = due.timed;
    free(due.answer);
    return reply_text(invocation, id, timed ? "timed-out" : "ok") ? 1 : -1;
}

int agents_wasm_frame(const agents_wasm_request *request)
{
    if (!request || !request->scope || !request->reply || !request->frame || wasm_request ||
        !(ta_equal(request->frame->method, ta_text("atomics.wait")) ||
          ta_equal(request->frame->method, ta_text("atomics.waitAsync")) ||
          ta_equal(request->frame->method, ta_text("atomics.notify")))) return 0;
    wasm_request = request;
    int good = agents_frame(NULL, request->frame);
    wasm_request = NULL;
    return good;
}

int agents_wasm_next(const void *scope, double deadline, ta_tinyscript_buffer *reply)
{
    if (!scope || !reply || wasm_request) return -1;
    agents_wasm_request request = {.scope = scope, .reply = reply};
    wasm_request = &request;
    int next = agents_next(NULL, deadline);
    wasm_request = NULL;
    return next;
}

void agents_wasm_close(const void *scope)
{
    world_lock();
    waiter **at = &world.waiters;
    while (*at) {
        waiter *each = *at;
        if (each->scope != scope) { at = &each->next; continue; }
        *at = each->next;
        free(each);
    }
    world_unlock();
}
