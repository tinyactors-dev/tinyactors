/* The ECMA-262 host hooks an engine reports through host protocol version 2 when its request asks
 * (host_hooks): HostPromiseRejectionTracker as promise.rejection notifications at a turn's end. */
#include "support.h"

static const char rejections_source[] =
    "let kept;\n"
    "let rejectLater;\n"
    "export function caught() { const p = Promise.reject(new Error('caught')); p.catch(() => {}); return 1; }\n"
    "export function caughtLater() { const p = Promise.reject(2); Promise.resolve().then(() => p.catch(() => {})); return 2; }\n"
    "export function lost() { Promise.reject(new TypeError('boom')); return 3; }\n"
    "export function keep() { kept = Promise.reject(7); return 4; }\n"
    "export function late() { kept.catch(() => {}); return 5; }\n"
    "export function drop() { kept = undefined; return 6; }\n"
    "export async function fails() { throw new Error('async'); }\n"
    "export function pending() { return new Promise((_, reject) => { rejectLater = reject; }); }\n"
    "export function fire() { rejectLater(new Error('later')); return 7; }\n"
    "export function thrown() { throw Promise.reject(8); }\n"
    "export function many(count) { for (let i = 0; i < count; ++i) Promise.reject(i); return count; }\n"
    "export function large() { Promise.reject('x'.repeat(4000)); return 9; }\n"
    "export function lone() { Promise.reject('a\\uD800b'); return 10; }\n"
    "export function shown() { Promise.reject({ order: 17, lines: [1, 2] }); return 11; }\n";

static ta_tinyscript_status hooked_engine(regions memory, ta_tinyscript_buffer packet, ta_tinyscript_engine **engine)
{
    static uint8_t scratch[16384];
    return ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .host_packet = packet, .host_scratch = {scratch, sizeof scratch, 0},
        .host_hooks = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, engine);
}

/* The CBOR of a promise.rejection notification's head, for a batch of count entries (count < 24). */
static size_t notification_head(uint8_t *head, uint8_t count)
{
    static const uint8_t prefix[] = {0x83, 0x04, 0x71, 'p','r','o','m','i','s','e','.','r','e','j','e','c','t','i','o','n', 0x81};
    memcpy(head, prefix, sizeof prefix);
    head[sizeof prefix] = (uint8_t)(0x80 | count);
    return sizeof prefix + 1;
}

/* A batch a notification should carry: its entries' CBOR and how many there are. */
typedef struct { const uint8_t *entries; size_t length; uint8_t count; } expected_batch;

/* Whether the step is a promise.rejection notification carrying the batch. */
static bool rejection_frame(const ta_tinyscript_step *out, const expected_batch *batch)
{
    uint8_t frame[256];
    size_t head = notification_head(frame, batch->count);
    if (head + batch->length > sizeof frame) return false;
    memcpy(frame + head, batch->entries, batch->length);
    size_t length = batch->length;
    return out->request == 0 && ta_equal(out->message, (ta_bytes){frame, head + length});
}

/* An export called (with argument unless it is NaN); its run goes on past each notification, which it counts. */
typedef struct { const char *name; double argument; uint32_t notifications; } hook_call;

static ta_tinyscript_status call_through(ta_tinyscript_session *session, hook_call *call, ta_tinyscript_step *out)
{
    ta_tinyscript_value argument = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = call->argument};
    ta_tinyscript_status status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text(call->name),
        .argument_count = call->argument == call->argument ? 1 : 0, .values = &argument});
    call->notifications = 0;
    if (status != TA_TINYSCRIPT_OK) return status;
    while ((status = ta_tinyscript_run(session, 1000000, out)) == TA_TINYSCRIPT_NOTIFY || status == TA_TINYSCRIPT_YIELD)
        call->notifications += status == TA_TINYSCRIPT_NOTIFY;
    return status;
}

static int rejection_engine_requests(regions memory)
{
    ta_tinyscript_engine *engine = NULL;
    uint8_t packet[64], scratch[64];
    heap_count count = {0};
    ta_tinyscript_allocator allocator = {&count, counted_allocate, counted_release};
    ta_tinyscript_buffer workspace = {memory.other_frames, RUN_BYTES, 0};
    bool unknown = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace,
        .host_packet = {packet, sizeof packet, 0}, .host_scratch = {scratch, sizeof scratch, 0}, .host_hooks = 4}, &engine) ==
        TA_TINYSCRIPT_INVALID && !engine;
    bool no_packet = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace,
        .host_scratch = {scratch, sizeof scratch, 0}, .host_hooks = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, &engine) ==
        TA_TINYSCRIPT_INVALID && !engine;
    bool no_scratch = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace,
        .host_packet = {packet, sizeof packet, 0}, .host_hooks = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, &engine) ==
        TA_TINYSCRIPT_INVALID && !engine;
    /* A capacity without data is a block of the allocator's: none without one. */
    bool unallocated = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace,
        .host_packet = {NULL, 256, 0}, .host_scratch = {scratch, sizeof scratch, 0},
        .host_hooks = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, &engine) == TA_TINYSCRIPT_INVALID && !engine;
    bool allocated = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace, .allocator = allocator,
        .host_packet = {NULL, 256, 0}, .host_scratch = {NULL, 256, 0},
        .host_hooks = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, &engine) == TA_TINYSCRIPT_OK && engine &&
        ta_tinyscript_engine_close(engine) == TA_TINYSCRIPT_OK && count.blocks == 0;
    engine = NULL;
    bool plain = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = workspace}, &engine) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_engine_close(engine) == TA_TINYSCRIPT_OK;
    return check(unknown && no_packet && no_scratch && unallocated && allocated && plain,
                 "an engine refuses unknown hooks, and hooks without a host packet and scratch");
}

/* A session of the rejections program on an engine that tracks them, its host packet packet. */
static ta_tinyscript_session *rejections_session(regions memory, ta_tinyscript_buffer packet, ta_tinyscript_engine **engine)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("rejections.ts"), ta_text(rejections_source)});
    ta_tinyscript_session *session = NULL;
    if (!program || hooked_engine(memory, packet, engine) != TA_TINYSCRIPT_OK) return NULL;
    if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = *engine, .program = program,
            .workspace = {memory.frames, RUN_BYTES, 0}}, &session) != TA_TINYSCRIPT_OK) return NULL;
    return session;
}

/* The export called, which must stop on one promise.rejection notification of entries, then end. */
typedef struct { const char *name; const uint8_t *entries; size_t length; uint8_t count; ta_tinyscript_status end; } reported_call;

static bool reports(ta_tinyscript_session *session, const reported_call *call)
{
    ta_tinyscript_step out;
    if (ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text(call->name)}) != TA_TINYSCRIPT_OK) return false;
    if (call->count) {
        if (ta_tinyscript_run(session, 1000000, &out) != TA_TINYSCRIPT_NOTIFY ||
            !rejection_frame(&out, &(expected_batch){call->entries, call->length, call->count})) return false;
        /* A notification takes no reply. */
        static const uint8_t answer[] = {0x83, 0x02, 0x01, 0xf6};
        if (ta_tinyscript_reply(session, (ta_bytes){answer, sizeof answer}) != TA_TINYSCRIPT_INVALID) return false;
    }
    return ta_tinyscript_run(session, 1000000, &out) == call->end;
}

static int rejections_reported(regions memory)
{
    static uint8_t packet[4096];
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *session = rejections_session(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine);
    if (!check(session != NULL, "open a session on an engine that tracks rejections")) return 0;
    hook_call caught = {"caught", 0.0 / 0.0, 0}, later = {"caughtLater", 0.0 / 0.0, 0};
    ta_tinyscript_step out;
    if (!check(call_through(session, &caught, &out) == TA_TINYSCRIPT_DONE && caught.notifications == 0 &&
               call_through(session, &later, &out) == TA_TINYSCRIPT_DONE && later.notifications == 0,
               "a rejection handled in its turn, or by a job of the same drain, sends nothing")) return 0;
    static const uint8_t lost[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0xa2, 0x64, 'n','a','m','e',
        0x69, 'T','y','p','e','E','r','r','o','r', 0x67, 'm','e','s','s','a','g','e', 0x64, 'b','o','o','m'};
    static const uint8_t kept[] = {0x83, 0x02, 0x66, 'r','e','j','e','c','t', 0x07};
    static const uint8_t handled[] = {0x82, 0x02, 0x66, 'h','a','n','d','l','e'};
    if (!check(reports(session, &(reported_call){"lost", lost, sizeof lost, 1, TA_TINYSCRIPT_DONE}),
               "an unhandled rejection is reported at the turn's end, an Error as its name and message") ||
        !check(reports(session, &(reported_call){"keep", kept, sizeof kept, 1, TA_TINYSCRIPT_DONE}) &&
               reports(session, &(reported_call){"late", handled, sizeof handled, 1, TA_TINYSCRIPT_DONE}),
               "a later handler is reported as handle, with the reject's id")) return 0;
    hook_call fails = {"fails", 0.0 / 0.0, 0}, pending = {"pending", 0.0 / 0.0, 0}, fire = {"fire", 0.0 / 0.0, 0};
    ta_tinyscript_settled settled;
    uint8_t storage[256];
    ta_tinyscript_buffer room = {storage, sizeof storage, 0};
    ta_tinyscript_status ended = call_through(session, &fails, &out);
    ta_tinyscript_status read = ta_tinyscript_read_settled(session, &room, &settled);
    /* The reason, an Error, is no value read_settled gives (LIMIT); the state comes first. */
    bool rejected = ended == TA_TINYSCRIPT_DONE && fails.notifications == 0 && read != TA_TINYSCRIPT_INVALID &&
        settled.state == TA_TINYSCRIPT_PROMISE_REJECTED;
    if (!check(rejected && call_through(session, &pending, &out) == TA_TINYSCRIPT_DONE &&
               call_through(session, &fire, &out) == TA_TINYSCRIPT_DONE && pending.notifications + fire.notifications == 0,
               "the promise an export returns is the host's: rejected now or in a later call, it is never reported")) return 0;
    static const uint8_t thrown[] = {0x83, 0x03, 0x66, 'r','e','j','e','c','t', 0x08};
    static const uint8_t lone[] = {0x83, 0x04, 0x66, 'r','e','j','e','c','t', 0x65, 'a', 0xef, 0xbf, 0xbd, 'b'};
    static const uint8_t shown[] = {0x83, 0x05, 0x66, 'r','e','j','e','c','t', 0x78, 0x1e,
        '{',' ','o','r','d','e','r',':',' ','1','7',',',' ','l','i','n','e','s',':',' ','[',' ','1',',',' ','2',' ',']',' ','}'};
    bool passed = check(reports(session, &(reported_call){"thrown", thrown, sizeof thrown, 1, TA_TINYSCRIPT_THROWN}),
                        "a thrown promise is no returned one: its rejection is reported, then the call throws") &&
        check(reports(session, &(reported_call){"lone", lone, sizeof lone, 1, TA_TINYSCRIPT_DONE}),
              "a reason's lone surrogate is sent as U+FFFD") &&
        check(reports(session, &(reported_call){"shown", shown, sizeof shown, 1, TA_TINYSCRIPT_DONE}),
              "an object reason is sent as console.log shows it, with no guest code run");
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return passed;
}

/* The entries of a promise.rejection notification: the batch array's count. */
static uint32_t batch_count(ta_bytes message)
{
    static const size_t head = 21; /* [4, "promise.rejection", [ */
    if (message.length <= head) return 0;
    uint8_t first = message.data[head];
    if ((first & 0xe0) != 0x80) return 0;
    if ((first & 0x1f) < 24) return first & 0x1fu;
    return first == 0x98 && message.length > head + 1 ? message.data[head + 1] : 0;
}

/* A batch larger than the host packet is sent in as many notifications as it takes, in order; a
 * reason larger than the packet alone is cut short with "...". */
static int rejections_chunked(regions memory)
{
    static uint8_t packet[256];
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *session = rejections_session(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine);
    if (!check(session != NULL, "open a session with a small host packet")) return 0;
    ta_tinyscript_value forty = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 40};
    ta_tinyscript_step out;
    ta_tinyscript_status status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("many"),
        .argument_count = 1, .values = &forty});
    uint32_t frames = 0, entries = 0;
    bool fit = true;
    while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_NOTIFY || status == TA_TINYSCRIPT_YIELD) {
        status = ta_tinyscript_run(session, 1000000, &out);
        if (status != TA_TINYSCRIPT_NOTIFY) continue;
        ++frames;
        entries += batch_count(out.message);
        fit = fit && out.message.length <= sizeof packet && out.message.data == packet;
    }
    if (!check(status == TA_TINYSCRIPT_DONE && frames > 1 && entries == 40 && fit,
               "forty rejections go in several notifications, each in the packet")) return 0;
    hook_call large = {"large", 0.0 / 0.0, 0};
    status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text(large.name)});
    status = status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(session, 1000000, &out) : status;
    bool cut = status == TA_TINYSCRIPT_NOTIFY && batch_count(out.message) == 1 && out.message.length <= sizeof packet &&
        out.message.length > 3 && memcmp(out.message.data + out.message.length - 3, "...", 3) == 0 &&
        ta_tinyscript_run(session, 1000000, &out) == TA_TINYSCRIPT_DONE;
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(cut, "a reason larger than the packet is cut short with ...");
}

/* A reported promise the guest drops is collected: the tracker holds it weakly, and its id is not
 * reused, so a later rejection gets the next one. */
static int rejections_collected(regions memory)
{
    static uint8_t packet[4096];
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *session = rejections_session(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine);
    if (!check(session != NULL, "open a session for collection")) return 0;
    static const uint8_t first[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0x07};
    static const uint8_t second[] = {0x83, 0x02, 0x66, 'r','e','j','e','c','t', 0x07};
    static const uint8_t handled[] = {0x82, 0x02, 0x66, 'h','a','n','d','l','e'};
    ta_tinyscript_collection before, after;
    hook_call drop = {"drop", 0.0 / 0.0, 0};
    ta_tinyscript_step out;
    bool passed = reports(session, &(reported_call){"keep", first, sizeof first, 1, TA_TINYSCRIPT_DONE}) &&
        ta_tinyscript_collect(session, &before) == TA_TINYSCRIPT_OK &&
        call_through(session, &drop, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(session, &after) == TA_TINYSCRIPT_OK && after.live_handles < before.live_handles &&
        reports(session, &(reported_call){"keep", second, sizeof second, 1, TA_TINYSCRIPT_DONE}) &&
        reports(session, &(reported_call){"late", handled, sizeof handled, 1, TA_TINYSCRIPT_DONE});
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(passed, "a collected reported promise leaves the tracker, and ids are not reused");
}

/* Two sessions on one engine take turns: each keeps its own tracker in its heap across parking, and
 * a session offloaded with a reported promise reloads to report its handle with the same id. */
static int rejections_parked_offloaded(regions memory)
{
    static uint8_t packet[4096], blob[1 << 17];
    ta_tinyscript_engine *engine = NULL;
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("rejections.ts"), ta_text(rejections_source)});
    ta_tinyscript_session *first = NULL, *second = NULL;
    if (!program || !check(hooked_engine(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
                .workspace = {memory.frames, RUN_BYTES, 0}}, &first) == TA_TINYSCRIPT_OK && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
            .workspace = {memory.compiler, RUN_BYTES, 0}}, &second) == TA_TINYSCRIPT_OK, "open two sessions on one engine")) return 0;
    static const uint8_t lost[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0xa2, 0x64, 'n','a','m','e',
        0x69, 'T','y','p','e','E','r','r','o','r', 0x67, 'm','e','s','s','a','g','e', 0x64, 'b','o','o','m'};
    static const uint8_t kept[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0x07};
    static const uint8_t kept_second[] = {0x83, 0x02, 0x66, 'r','e','j','e','c','t', 0x07};
    static const uint8_t handled[] = {0x82, 0x01, 0x66, 'h','a','n','d','l','e'};
    bool parked = reports(first, &(reported_call){"keep", kept, sizeof kept, 1, TA_TINYSCRIPT_DONE}) &&
        reports(second, &(reported_call){"lost", lost, sizeof lost, 1, TA_TINYSCRIPT_DONE}) &&
        reports(second, &(reported_call){"keep", kept_second, sizeof kept_second, 1, TA_TINYSCRIPT_DONE}) &&
        reports(first, &(reported_call){"late", handled, sizeof handled, 1, TA_TINYSCRIPT_DONE});
    if (!check(parked, "each session's rejections keep their own ids across parking")) return 0;
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool offloaded = ta_tinyscript_session_offload(second, NULL, &output) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(second);
    ta_tinyscript_session *back = NULL;
    static const uint8_t late[] = {0x82, 0x02, 0x66, 'h','a','n','d','l','e'};
    bool reloaded = offloaded && ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {memory.compiler, RUN_BYTES, 0}, .image = {blob, output.length}}, &back, NULL) == TA_TINYSCRIPT_OK &&
        reports(back, &(reported_call){"late", late, sizeof late, 1, TA_TINYSCRIPT_DONE});
    if (back) ta_tinyscript_session_close(back);
    ta_tinyscript_session_close(first);
    ta_tinyscript_engine_close(engine);
    return check(reloaded, "an offloaded session reports a reported promise's later handle with its id");
}

/* An engine without the hook (the suite's) sends nothing for the same program: the default. */
static int rejections_untracked(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("rejections.ts"), ta_text(rejections_source)});
    ta_tinyscript_session *session = NULL;
    if (!program || !check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
            .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open a session without hooks")) return 0;
    const char *names[] = {"lost", "keep", "late", "thrown"};
    uint32_t notifications = 0;
    ta_tinyscript_step out;
    bool ended = true;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        hook_call call = {names[i], 0.0 / 0.0, 0};
        ta_tinyscript_status status = call_through(session, &call, &out);
        ended = ended && (status == TA_TINYSCRIPT_DONE || (i == 3 && status == TA_TINYSCRIPT_THROWN));
        notifications += call.notifications;
    }
    ta_tinyscript_session_close(session);
    return check(ended && notifications == 0, "without host_hooks no rejection is reported");
}

#include "embedding/hooks.inc"
