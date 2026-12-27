/* core_internal.h — kernel internals: event records, instance and workspace
 * layouts, phases, the step contract used by ta_system. */
#ifndef TINYACTORS_CORE_CORE_INTERNAL_H
#define TINYACTORS_CORE_CORE_INTERNAL_H

#include <tinyactors/core.h>
#include <tinyactors/system.h>
#include <tinyactors/trace.h>
#include "base/bitset.h"
#include "base/journal.h"
#include "image/records.h"
#include "base/pool.h"
#include "base/slab.h"

/* ---- tagged string references ------------------------------------------------
 * < 0x80000000: image string id; TA_STRING_REF_SLAB|(offset>>TA_STRING_REF_SHIFT):
 * refcounted slab string at that offset of the slab's pages; TA_NIL: none. A
 * slab string is a ta_shared_string followed by its bytes and a terminator.
 * The region's description names all of this (src/system/region_layout.c). */
#define TA_STRING_REF_SLAB       0x80000000u
#define TA_STRING_REF_IS_SLAB(r) ((r) != TA_NIL && ((r) & TA_STRING_REF_SLAB))
enum { TA_STRING_REF_SHIFT = 3 }; /* slab objects are 8-aligned */

typedef struct ta_shared_string {
    uint32_t refs, length; /* then char data[length + 1] */
} ta_shared_string;

/* ---- events ------------------------------------------------------------------ */
enum {
    TA_EVENT_FLAG_FROM_CHILD = 1u << 0,
    TA_EVENT_FLAG_FROM_EXTERNAL_INVOKE = 1u << 1,
    TA_EVENT_FLAG_DONE = 1u << 2,
    TA_EVENT_FLAG_RAISE_ERROR_COMMUNICATION = 1u
        << 3, /* parked for a hibernated actor: raise error.communication */
    TA_EVENT_FLAG_BLOB_PAYLOAD = 1u
        << 4 /* adoption in progress: the payload handle is the blob's */
};

typedef struct ta_event {
    uint32_t next; /* intrusive link: mailbox / internal queue / timer / free list */
    uint16_t refs;
    uint8_t type;      /* TA_EVENT_TYPE_* */
    uint8_t datamodel; /* datamodel binding owning `payload`, 0xFF = none */
    uint32_t name_id;
    uint32_t name;          /* string reference */
    uint32_t sendid;        /* string reference or NIL */
    uint32_t origin;        /* sender actor handle, 0 = none */
    uint32_t origin_string; /* string reference (external origin) or NIL */
    uint32_t origintype;    /* string reference or NIL (NIL + origin != 0 => SCXML processor) */
    uint32_t invokeid;      /* string reference or NIL */
    uint16_t invoke_slot;   /* receiver-side invoke slot or TA_EVENT_NO_SLOT */
    uint16_t flags;         /* TA_EVENT_FLAG_* */
    uint32_t raw;           /* string reference (I/O-processor raw message) or NIL */
    uint32_t trace; /* the context of the step that caused it (context pool), TA_NIL if untraced */
    uint64_t payload;
    uint64_t origin_session; /* the sender's session, 0 = none: `origin` is a handle, which
                                names another actor once the sender ended and its slot was
                                reused, so _event.origin and traces read this */
} ta_event;
/* The trace reference took its four bytes from invoke_slot and flags: an event
 * costs nothing more with tracing (docs/adr/0006). */
TA_STATIC_ASSERT(sizeof(ta_event) == 64, event_record_is_64_bytes);
#define TA_EVENT_NO_SLOT 0xFFFFu
TA_STATIC_ASSERT(TA_CHART_MAX_INVOKES < TA_EVENT_NO_SLOT, invoke_slots_fit_events);

/* ---- trace contexts -----------------------------------------------------------------
 * A pool of reference-counted contexts in the system block (docs/adr/0006,
 * section 5): the trace, the W3C flags and the step that caused what holds
 * it. The parent span is that step's span (ta_step_key_span_id of the cause;
 * a host's cause has session 0 and its span ID in `macrostep`). Events, timers
 * and an instance's current macrostep hold references. */
typedef struct ta_trace_entry {
    ta_trace_id trace;
    uint64_t session, macrostep; /* the cause */
    uint32_t microstep;
    uint32_t flags;
    uint32_t refs;
    uint32_t pad;
} ta_trace_entry;
TA_STATIC_ASSERT(sizeof(ta_trace_entry) == 48, trace_entry_is_48_bytes);

/* ---- step results (public ones from tinyactors/core.h, plus internal) ---------------- */
enum {
    TA_STEP_LOG = 10,         /* out.label, out.text */
    TA_STEP_AUTOFORWARD = 11, /* out.slot, out.event */
    TA_STEP_EXHAUSTED = 12    /* event pool / slab exhausted; retry after growth */
};

enum {
    TA_ROUTE_SELF = 0,
    TA_ROUTE_PARENT = 1,
    TA_ROUTE_CHILD = 2,   /* arg = child actor handle */
    TA_ROUTE_SESSION = 3, /* target = "#_scxml_<id>" string reference */
    TA_ROUTE_EXTERNAL = 4 /* arg = io_processor index, target = string reference */
};

typedef struct ta_core_out {
    uint32_t event; /* send / autoforward: event pool index (one reference owned by caller) */
    uint32_t route, arg, target;
    uint32_t sendid; /* cancel: string reference (borrowed) */
    uint32_t slot, chart, source, type, invokeid, autoforward, child;
    uint32_t label;      /* log label string reference */
    ta_string_view text; /* log text (borrowed from datamodel; copy immediately) */
    uint64_t delay_ns;
    uint64_t payload;     /* invoke params / done data (ownership passes to caller) */
    uint32_t final_state; /* done: top-level final state that ended the session, or TA_NIL */
    uint32_t fault;
} ta_core_out;

/* ---- kernel context ---------------------------------------------------------- */
struct ta_core {
    ta_image_view image_view;
    const ta_image *image;
    ta_pool *events;
    ta_pool *timers; /* a delayed send needs a free slot here (NULL: unlimited); marked refused when none is */
    ta_pool *requests; /* an <invoke> needs a free slot here before it evaluates anything (NULL:
                          unlimited); marked refused when none is */
    ta_pool *workspaces;
    ta_slab *slab;
    const ta_datamodel_binding *datamodels;
    uint32_t datamodel_count;
    uint32_t reserve;               /* event slots reserved for platform error events */
    const uint8_t *chart_datamodel; /* per chart: datamodel binding index */
    void *const *chart_context;     /* per chart: datamodel chart context */
    ta_chart_stats *chart_stats;    /* per chart: what its actors did (tinyactors/stats.h) */
    const ta_io_processor_entry *io_processors;
    ta_string_view base; /* the system's address base (ta_system_config.base) */
    uint32_t io_processor_count;
    uint32_t dropped_errors;
    /* Fuel overrun: when fuel runs out inside a microstep, finish it on up to
     * `overrun_max` units of debt and yield at the boundary (workspace
     * released). `overrun` reports the debt incurred by the last step. */
    uint32_t overrun_max;
    uint32_t overrun;
    uint64_t (*serial_of)(void *system, uint32_t actor);
    uint32_t (*name_of)(void *system, uint32_t actor); /* string reference, TA_NIL if none */
    /* before a session ends: what its end sends (its parent's done.invoke)
     * is made now, so the end cannot lose it; 0 when a pool or the slab
     * refused it (the end is retried after growth) */
    int (*done_event)(void *system, uint32_t actor);
    void *system;
    /* tracing (docs/adr/0006): the kinds to write (0: none), where, the
     * context pool, and what stamps a record: the fuel clock at the start of
     * the current step (the system keeps it), the fuel the step started with,
     * and the logical time */
    ta_journal *journal;
    ta_pool *contexts;
    uint32_t trace_kinds; /* every class's kinds together: 0 writes nothing (docs/adr/0007) */
    uint32_t class_kinds[TA_TRACE_DETAILS]; /* the kinds of each detail class */
    uint32_t trace_step_fuel;
    uint64_t trace_clock;
    uint64_t trace_now;
    /* the system's other clock and its rate, for ta_datamodel_environment_time
     * (trace_now is the monotonic one) */
    uint64_t wall_ns;
    uint64_t ticks_per_second;
    uint64_t contexts_dropped; /* events left untraced because the pool was full */
    /* the macrostep records were last written about: its actor, session and
     * number, the mix its span IDs share, its span and its cause's. A cache,
     * cleared whenever a macrostep begins (so an actor handle used again
     * never finds an earlier actor's session here). */
    uint32_t span_actor, span_pad;
    uint64_t span_session, span_macrostep, span_prefix;
    ta_span_id span_macro, span_cause;
    ta_core_out out;
    char scratch[1024]; /* formatting: origins, generated ids, done.invoke names, document keys */
};
TA_STATIC_ASSERT(TA_CHART_MAX_INVOKE_ID + (uint32_t)sizeof("done.invoke.") - 1u <=
                     sizeof(((ta_core *)0)->scratch),
                 invoke_id_fits_scratch);

/* ---- instance ---------------------------------------------------------------- */
enum {
    PHASE_INIT = 0,
    PHASE_INIT_SCRIPT,
    PHASE_INIT_ENTER,
    PHASE_EVENTLESS,
    PHASE_INTERNAL,
    PHASE_INVOKE,
    PHASE_STABLE,
    PHASE_EXTERNAL,
    PHASE_MICROSTEP,
    PHASE_EXIT,
    PHASE_DONE
};
enum {
    INSTANCE_FLAG_FINAL = 1u << 0,   /* top-level final entered: stop after this microstep */
    INSTANCE_FLAG_CANCEL = 1u << 1,  /* exit at the next stable point */
    INSTANCE_FLAG_DETACHED = 1u << 2 /* datamodel detached _event (TA_DATAMODEL_EVENT_DETACHABLE) */
};

struct ta_instance {
    uint32_t chart;
    uint8_t phase, flags;
    uint16_t subphase;
    uint32_t cursor, cursor2;
    uint32_t current_event; /* _event pin (event pool index) or TA_NIL */
    uint32_t internal_queue_head, internal_queue_tail;
    uint32_t workspace; /* workspace pool index or TA_NIL */
    uint32_t actor;     /* owning actor handle (origin of sends) */
    uint32_t ids;       /* ids generated so far (idlocation sendids, invokeids): session state, so
                           the ids a session generates depend on nothing else (docs/durability.md) */
    uint64_t datamodel;
    /* the step counters (docs/adr/0006): macrosteps count from 1 per session,
     * microsteps from 1 within their macrostep; session state like `ids` */
    uint64_t macrostep;
    uint32_t microstep;
    uint32_t trace; /* the current macrostep's context, TA_NIL outside one or untraced */
};
TA_STATIC_ASSERT(sizeof(struct ta_instance) == TA_INSTANCE_HEADER_WORDS * 4,
                 instance_header_is_64_bytes);

typedef struct ta_instance_layout {
    uint32_t state_words; /* words per state bitset */
    uint32_t config, to_invoke, data_init, history_recorded, history, invoke_children, invoke_ids,
        size;
} ta_instance_layout;

TA_INLINE ta_instance_layout ta_instance_layout_of(const ta_chart_record *chart) {
    ta_chart_instance_layout c = ta_chart_instance_layout_of(chart);
    ta_instance_layout l;
    l.state_words = c.state_words;
    l.config = c.config;
    l.to_invoke = c.to_invoke;
    l.data_init = c.data_init;               /* only late binding needs per-state data flags */
    l.history_recorded = c.history_recorded; /* only charts with history need "recorded" flags */
    l.history = c.history;
    l.invoke_children = c.invoke_children;
    l.invoke_ids = c.invoke_ids;
    l.size = (uint32_t)c.words * 4;
    return l;
}
TA_INLINE uint32_t *ta_instance_word(ta_instance *instance, uint32_t word) {
    return (uint32_t *)(void *)instance + word;
}

/* ---- workspace (held only inside a microstep or while running code) ---------- */
typedef struct ta_foreach_frame {
    uint64_t iteration;
    uint32_t i, count, body, item, index, pad;
} ta_foreach_frame;

typedef struct ta_workspace {
    uint8_t subphase, vm_active, foreach_top, pad;
    uint32_t instruction, block_end;
    uint32_t cursor, cursor2;
    uint32_t selected_count;
    uint32_t stack_top;
    uint32_t auxiliary;
    uint32_t final_state;  /* exitInterpreter: the top-level final that ended the session */
    uint32_t trace;        /* the context the step's events share (one reference), TA_NIL */
    uint64_t done_payload; /* exitInterpreter: <donedata> of the top-level final */
    uint64_t trace_fuel;   /* the fuel clock when the microstep began */
    uint32_t trace_event;  /* the event the microstep took (event pool index), TA_NIL: eventless */
    uint32_t pad3;
} ta_workspace;

typedef struct ta_workspace_layout {
    uint32_t state_words, transition_words, selected, domains, transitions_seen, exit, entry,
        default_entry, history_default_entry, expanded, stack, stack_capacity, foreach_frames,
        size;
} ta_workspace_layout;

TA_INLINE ta_workspace_layout ta_workspace_layout_of(const ta_chart_record *chart) {
    ta_workspace_layout l;
    l.state_words = (chart->state_count + 31) / 32;
    l.transition_words = (chart->transition_count + 31) / 32;
    uint32_t offset = (uint32_t)sizeof(ta_workspace) / 4;
    l.selected = offset;
    offset += chart->state_count;
    l.domains = offset;
    offset += chart->state_count;
    l.transitions_seen = offset;
    offset += l.transition_words;
    l.exit = offset;
    offset += l.state_words;
    l.entry = offset;
    offset += l.state_words;
    l.default_entry = offset;
    offset += l.state_words;
    l.history_default_entry = offset;
    offset += l.state_words;
    l.expanded = offset; /* states whose DESCENDANTS task was queued */
    offset += l.state_words;
    l.stack = offset;
    l.stack_capacity = chart->stack_words ? chart->stack_words : 4 * chart->state_count + 16;
    offset += l.stack_capacity;
    offset = (offset + 1) & ~1u; /* 8-align frames */
    l.foreach_frames = offset;
    offset +=
        (uint32_t)(sizeof(ta_foreach_frame) / 4) * (chart->max_foreach ? chart->max_foreach : 1);
    l.size = offset * 4;
    return l;
}

/* ---- internal API used by ta_system ------------------------------------------- */
uint32_t ta_core_chart_instance_size(const ta_core *core, uint32_t chart);
uint32_t ta_core_chart_workspace_size(const ta_core *core, uint32_t chart);
ta_status ta_core_instance_init(ta_core *core, ta_instance *in, uint32_t chart, uint32_t actor,
                                const ta_datamodel_system_variables *sv, ta_payload init);
void ta_core_instance_deinit(ta_core *core, ta_instance *in);
void ta_core_cancel(ta_core *core, ta_instance *in);
void ta_core_release_out(ta_core *core); /* release strings owned by core->out */
void ta_core_set_invoke_child(ta_core *core, ta_instance *in, uint32_t slot, uint32_t child);
void ta_core_clear_invoke_child(ta_core *core, ta_instance *in, uint32_t slot);
/* The invoke core->out describes could not start (a pool of the system ran
 * out): the instance's next step starts it again, evaluating it anew, as a
 * <send> refused for memory is. Called in the step that returned
 * TA_STEP_INVOKE; the caller releases out's payload. */
void ta_core_invoke_retry(ta_core *core, ta_instance *in);
uint32_t ta_core_invoke_child(ta_core *core, ta_instance *in, uint32_t slot);
uint32_t ta_core_invoke_id(ta_core *core, ta_instance *in, uint32_t slot);
/* "done.invoke.<id>" in core->scratch; 0 when id is longer than
 * TA_CHART_MAX_INVOKE_ID (the scratch would truncate it). */
int ta_core_done_name(ta_core *core, ta_string_view id, uint32_t *length);
/* A payload of datamodel `from` as a payload of datamodel `to`
 * (ta_core_payload_conversion): written by one's to_wire, read by the other's
 * from_wire. The payload's reference is consumed on every path; `*out` holds
 * the new one, 0 when the conversion failed (TA_ERROR_UNSUPPORTED when `from`
 * has no to_wire, else the hook's status) or when `to` reads no values (no
 * from_wire, as the null datamodel: TA_OK, the data dropped). Same datamodel, no payload or
 * an index out of range: `*out` is the payload itself, nothing is called. */
typedef struct ta_core_payload_conversion {
    uint32_t from, to;
    ta_payload payload;
} ta_core_payload_conversion;
ta_status ta_core_payload_convert(ta_core *core, ta_core_payload_conversion conversion,
                                  ta_payload *out);
/* Raise a platform event (e.g. error.communication) into the internal queue;
 * returns it (TA_NIL if there was no room). It gets the context of the
 * instance's current step. */
uint32_t ta_core_raise_platform(ta_core *core, ta_instance *in, const char *name, uint32_t sendid);
/* ... with a payload (owned by the instance's datamodel; released on failure). */
ta_status ta_core_raise_platform_data(ta_core *core, ta_instance *in, const char *name,
                                      ta_payload data);
/* Initialize one <data> declaration now (error.execution on failure). */
void ta_core_init_declaration(ta_core *core, ta_instance *in, uint32_t declaration);
/* The datamodel's migrate hook (bindings = 0 if it has none). */
ta_status ta_core_datamodel_migrate(ta_core *core, ta_instance *in, ta_payload *bindings);
int ta_core_in_state(const ta_core *core, ta_instance *in, uint32_t state);

/* tracing (core/trace_step.c) */
/* A new context (one reference), TA_NIL when tracing is off or the pool is
 * full (counted in contexts_dropped). */
uint32_t ta_trace_context_new(ta_core *core, ta_trace_id trace, uint32_t flags, ta_step_key cause);
void ta_trace_context_retain(ta_core *core, uint32_t context);
void ta_trace_context_release(ta_core *core, uint32_t context);
TA_INLINE ta_trace_entry *ta_trace_entry_at(const ta_core *core, uint32_t context) {
    return (ta_trace_entry *)ta_pool_at(core->contexts, context);
}
/* The value of a context: its trace, flags, and the cause's span as parent. */
ta_trace_context ta_trace_context_value(const ta_core *core, uint32_t context);
/* The context the events a step of `instance` creates get (one reference
 * for the caller), TA_NIL if its macrostep is untraced. */
uint32_t ta_core_step_context(ta_core *core, ta_instance *instance);
/* The step's context as a value (for effects); no trace if untraced. */
ta_trace_context ta_core_step_trace(const ta_core *core, const ta_instance *instance);
/* The fuel clock now: inside a step, `fuel` is the step's fuel; outside
 * one, NULL. */
uint64_t ta_core_trace_fuel(const ta_core *core, const uint32_t *fuel);
/* A record of `kind` about the current step of `instance` (`microstep` 0:
 * about its macrostep), its header filled, or NULL when the kind is off,
 * the macrostep untraced or the journal full. Commit it with
 * ta_trace_record_commit. */
ta_trace_record *ta_core_trace_step(ta_core *core, ta_instance *instance, uint32_t kind,
                                    uint32_t size, uint32_t microstep, const uint32_t *fuel);
/* Release what a record holds (strings, payloads), after it was read. */
void ta_core_trace_release(ta_core *core, const ta_trace_record *record);
/* The kinds the current macrostep of `instance` writes: its context's
 * class's (docs/adr/0007), none without a context. */
TA_INLINE uint32_t ta_core_kinds_of(const ta_core *core, const ta_instance *instance) {
    if (instance->trace == TA_NIL) return 0;
    return core->class_kinds[TA_TRACE_DETAIL(ta_trace_entry_at(core, instance->trace)->flags)];
}

/* events */
uint32_t ta_event_new(ta_core *core, int reserve_ok);
void ta_event_retain(ta_core *core, uint32_t event);
void ta_event_release(ta_core *core, uint32_t event);
TA_INLINE ta_event *ta_event_at(const ta_core *core, uint32_t event) {
    return (ta_event *)ta_pool_at(core->events, event);
}
/* Set name from a string (trie lookup; slab copy if not an exact node). */
ta_status ta_event_set_name(ta_core *core, ta_event *e, const char *name, uint32_t length);
void ta_event_view_of(ta_core *core, uint32_t event, ta_event_view *out);

/* strings */
uint32_t ta_shared_string_new(ta_core *core, const char *p, uint32_t length);
/* Only slab strings are counted; image strings and TA_NIL cost a test here,
 * not a call (trace records hold many of them). */
void ta_shared_string_retain_slab(ta_core *core, uint32_t string_ref);
void ta_shared_string_release_slab(ta_core *core, uint32_t string_ref);
TA_INLINE void ta_shared_string_retain(ta_core *core, uint32_t string_ref) {
    if (TA_STRING_REF_IS_SLAB(string_ref)) ta_shared_string_retain_slab(core, string_ref);
}
TA_INLINE void ta_shared_string_release(ta_core *core, uint32_t string_ref) {
    if (TA_STRING_REF_IS_SLAB(string_ref)) ta_shared_string_release_slab(core, string_ref);
}
ta_string_view ta_shared_string_get(const ta_core *core, uint32_t string_ref);
int ta_shared_string_equal(const ta_core *core, uint32_t a, ta_string_view b);
int ta_core_parse_duration(ta_string_view s, uint64_t *ns);

/* datamodel helpers */
TA_INLINE const ta_datamodel_binding *ta_core_datamodel(const ta_core *core, uint32_t chart) {
    return &core->datamodels[core->chart_datamodel[chart]];
}

#define TA_SCXML_IO_PROCESSOR "http://www.w3.org/TR/scxml/#SCXMLEventProcessor"

#endif /* TINYACTORS_CORE_CORE_INTERNAL_H */
