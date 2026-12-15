/* The ECMA-262 host hooks an engine reports through the host protocol when its request asks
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

/* A run past its yields. */
static ta_tinyscript_status run_on(ta_tinyscript_session *session, ta_tinyscript_step *out)
{
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(session, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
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

/* A batch's notifications go on after the session is offloaded between two of them and reloaded:
 * every entry arrives once. */
static int rejections_offloaded_mid_batch(regions memory)
{
    static uint8_t packet[256], blob[1 << 17];
    ta_tinyscript_engine *engine = NULL;
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("rejections.ts"), ta_text(rejections_source)});
    ta_tinyscript_session *session = NULL;
    if (!program || !check(hooked_engine(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open a session to offload mid-batch")) return 0;
    ta_tinyscript_value forty = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 40};
    ta_tinyscript_step out;
    bool first = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("many"), .argument_count = 1,
        .values = &forty}) == TA_TINYSCRIPT_OK && run_on(session, &out) == TA_TINYSCRIPT_NOTIFY;
    uint32_t before = first ? batch_count(out.message) : 0, after = 0;
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool offloaded = first && before < 40 && ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    ta_tinyscript_session *back = NULL;
    ta_tinyscript_status status = offloaded && ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program,
        .engine = engine, .workspace = {memory.compiler, RUN_BYTES, 0}, .image = {blob, output.length}}, &back, NULL) == TA_TINYSCRIPT_OK ?
        TA_TINYSCRIPT_NOTIFY : TA_TINYSCRIPT_INVALID;
    while (status == TA_TINYSCRIPT_NOTIFY && (status = run_on(back, &out)) == TA_TINYSCRIPT_NOTIFY) after += batch_count(out.message);
    if (back) ta_tinyscript_session_close(back);
    ta_tinyscript_engine_close(engine);
    return check(offloaded && status == TA_TINYSCRIPT_DONE && before + after == 40,
                 "a batch offloaded between its notifications sends the rest after the reload, each entry once");
}

/* A top-level await's rejection is the module start's throw, so it is never reported too; a stray
 * rejection the module leaves is. */
static const char settings_source[] =
    "Promise.reject(new TypeError('stray'));\n"
    "const settings = await Promise.reject(new RangeError('no settings'));\n"
    "export function main() { return 1; }\n";

static int rejections_top_level(regions memory)
{
    static uint8_t packet[4096];
    ta_tinyscript_engine *engine = NULL;
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("settings.ts"), ta_text(settings_source)});
    ta_tinyscript_session *session = NULL;
    if (!program || !check(hooked_engine(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open a session of a rejecting module")) return 0;
    static const uint8_t stray[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0xa2, 0x64, 'n','a','m','e',
        0x69, 'T','y','p','e','E','r','r','o','r', 0x67, 'm','e','s','s','a','g','e', 0x65, 's','t','r','a','y'};
    bool passed = reports(session, &(reported_call){"main", stray, sizeof stray, 1, TA_TINYSCRIPT_THROWN});
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(passed, "a top-level await's rejection is the start's throw, not reported as well; a stray one is");
}

/* An async function a module without top-level await calls from its top level is the guest's, not
 * the module body: its unhandled rejection is reported. */
static const char fired_source[] =
    "async function boom() { throw new Error('top'); }\n"
    "boom();\n"
    "export function main() { return 1; }\n";

static int rejections_top_level_call(regions memory)
{
    static uint8_t packet[4096];
    ta_tinyscript_engine *engine = NULL;
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("fired.ts"), ta_text(fired_source)});
    ta_tinyscript_session *session = NULL;
    if (!program || !check(hooked_engine(memory, (ta_tinyscript_buffer){packet, sizeof packet, 0}, &engine) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open a session of a firing module")) return 0;
    static const uint8_t top[] = {0x83, 0x01, 0x66, 'r','e','j','e','c','t', 0xa2, 0x64, 'n','a','m','e',
        0x65, 'E','r','r','o','r', 0x67, 'm','e','s','s','a','g','e', 0x63, 't','o','p'};
    bool passed = reports(session, &(reported_call){"main", top, sizeof top, 1, TA_TINYSCRIPT_DONE});
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(passed, "an async function the module's top level calls and leaves rejected is reported");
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

/* Code compiled from strings at run time, for compiler.allow (HostEnsureCanCompileStrings). */
static const char compiles_source[] =
    "export function indirect() { return (0, eval)('40 + 2'); }\n"
    "export function empty() { (0, eval)(''); return 1; }\n"
    "export function literal() { (0, eval)('/r/g'); return 2; }\n"
    "export function direct() { const total = 7; return eval('total * 2'); }\n"
    "export function made() { return new Function('a', 'b', 'return a * b')(6, 7); }\n"
    "export function cached() { return (0, eval)('6 + 1'); }\n"
    "export function guarded() { try { return (0, eval)('1'); } catch (e) { return e instanceof EvalError ? (e.message === 'policy' ? 3 : 2) : 0; } }\n"
    "export function guardedDirect() { const base = 40; try { return eval('base'); } catch (e) { return (e instanceof EvalError ? 2 : 0) + base; } }\n"
    "export function guardedNew() { const base = 40; try { return new Function('return 1')(); } catch (e) { return (e instanceof EvalError ? 2 : 0) + base; } }\n"
    "export function surrogate() { try { return (0, eval)('/*\\uD800*/ 3'); } catch (e) { return e instanceof EvalError ? 2 : 0; } }\n"
    "export function shadow() { const realm = new ShadowRealm(); try { return realm.evaluate('5'); } catch (e) { return e instanceof EvalError ? 2 : e instanceof TypeError ? 1 : 0; } }\n";

/* An engine that asks compiler.allow, with a compile cache from the counted allocator. */
static ta_tinyscript_engine *vetting_engine(regions memory, heap_count *count, uint32_t hooks)
{
    static uint8_t packet[4096];
    ta_tinyscript_engine *engine = NULL;
    return ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {count, counted_allocate, counted_release}, .compile_cache_bytes = 4u << 20,
        .host_packet = {packet, sizeof packet, 0}, .host_scratch = {NULL, 16384, 0}, .host_hooks = hooks}, &engine) ==
        TA_TINYSCRIPT_OK ? engine : NULL;
}

/* A session whose heap is the allocator's: a ShadowRealm's realm needs more than RUN_BYTES. */
static ta_tinyscript_session *compiles_session(const ta_tinyscript_program *program, ta_tinyscript_engine *engine)
{
    ta_tinyscript_session *session = NULL;
    if (!program || !engine || ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = program,
            .workspace = {NULL, 8u << 20, 0}}, &session) != TA_TINYSCRIPT_OK) return NULL;
    return session;
}

static ta_tinyscript_status start(ta_tinyscript_session *session, const char *name, ta_tinyscript_step *out)
{
    ta_tinyscript_status status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text(name)});
    return status == TA_TINYSCRIPT_OK ? run_on(session, out) : status;
}

/* What a compiler.allow request should ask: [0, id, "compiler.allow", [kind, params, body, realm]]. */
typedef struct { const char *kind; ta_bytes params, body; uint64_t realm; } allow_question;

static bool asks(ta_tinyscript_status status, const ta_tinyscript_step *out, const allow_question *want)
{
    ta_wire_frame frame;
    ta_bytes arguments, kind, params, body;
    uint64_t count, realm;
    if (status != TA_TINYSCRIPT_EFFECT || !ta_wire_read_frame(out->message, &frame) || frame.kind != TA_WIRE_REQUEST ||
        frame.id != out->request || !ta_equal(frame.method, ta_text("compiler.allow"))) return false;
    arguments = frame.arguments;
    return ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) && count == 4 &&
        ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &kind) && ta_equal(kind, ta_text(want->kind)) &&
        ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &params) && ta_equal(params, want->params) &&
        ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &body) && ta_equal(body, want->body) &&
        ta_cbor_read_head(&arguments, TA_CBOR_UNSIGNED, &realm) && realm == want->realm && arguments.length == 0;
}

/* The reply [2, id, value], or [3, id, value] when thrown. */
typedef struct { uint64_t id; ta_bytes value; bool thrown; } allow_answer;

static ta_tinyscript_status answer(ta_tinyscript_session *session, const allow_answer *reply)
{
    uint8_t bytes[128];
    ta_buffer output = {bytes, sizeof bytes, 0};
    ta_writer writer = {&output, false, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, reply->thrown ? TA_WIRE_THROWN_REPLY : TA_WIRE_REPLY, reply->id});
    ta_write(&writer, reply->value);
    return writer.failed ? TA_TINYSCRIPT_INVALID : ta_tinyscript_reply(session, (ta_bytes){output.data, output.length});
}

static const uint8_t allow_true[] = {0xf5}, allow_false[] = {0xf4}, allow_cache[] = {0x65, 'c','a','c','h','e'};

/* The request the run stopped on is answered with value; the run then ends with the number result. */
typedef struct { const char *name; allow_question question; ta_bytes value; double result; } allowed_call;

static bool allowed(ta_tinyscript_session *session, const allowed_call *call)
{
    ta_tinyscript_step out;
    ta_tinyscript_status status = start(session, call->name, &out);
    if (!asks(status, &out, &call->question) ||
        answer(session, &(allow_answer){out.request, call->value, false}) != TA_TINYSCRIPT_OK) return false;
    return run_on(session, &out) == TA_TINYSCRIPT_DONE && out.number == call->result;
}

static int compile_allowed(regions memory)
{
    heap_count count = {0};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("compiles.ts"), ta_text(compiles_source)});
    ta_tinyscript_engine *engine = vetting_engine(memory, &count, TA_TINYSCRIPT_HOOK_COMPILE_STRINGS);
    ta_tinyscript_session *session = compiles_session(program, engine);
    if (!check(session != NULL, "open a session on an engine that vets compiles")) return 0;
    ta_bytes yes = {allow_true, sizeof allow_true}, none = ta_text("");
    allowed_call indirect = {"indirect", {"eval", none, ta_text("40 + 2"), 0}, yes, 42};
    bool once = check(allowed(session, &indirect) && allowed(session, &indirect),
                      "an indirect eval is asked about, and true allows it once: the next is asked again");
    bool shortcuts = check(allowed(session, &(allowed_call){"empty", {"eval", none, none, 0}, yes, 1}) &&
                           allowed(session, &(allowed_call){"literal", {"eval", none, ta_text("/r/g"), 0}, yes, 2}),
                           "an eval the engine answers without compiling is asked about too");
    bool direct = check(allowed(session, &(allowed_call){"direct", {"direct-eval", none, ta_text("total * 2"), 0}, yes, 14}),
                        "a direct eval is asked about with empty params, then reads its scope");
    bool made = check(allowed(session, &(allowed_call){"made", {"function", ta_text("a,b"), ta_text("return a * b"), 0}, yes, 42}),
                      "new Function is asked about with its parameters and body");
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(once && shortcuts && direct && made && count.blocks == 0, "the vetting engine gives back what it took");
}

/* A denied compile throws an EvalError, false's own or the one a thrown reply names. */
static int compile_denied(regions memory)
{
    heap_count count = {0};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("compiles.ts"), ta_text(compiles_source)});
    ta_tinyscript_engine *engine = vetting_engine(memory, &count, TA_TINYSCRIPT_HOOK_COMPILE_STRINGS);
    ta_tinyscript_session *session = compiles_session(program, engine);
    if (!check(session != NULL, "open a session for denials")) return 0;
    ta_bytes no = {allow_false, sizeof allow_false}, none = ta_text("");
    bool denied = check(allowed(session, &(allowed_call){"guarded", {"eval", none, ta_text("1"), 0}, no, 2}),
                        "false makes the eval throw a catchable EvalError") &&
        check(allowed(session, &(allowed_call){"guardedDirect", {"direct-eval", none, ta_text("base"), 0}, no, 42}) &&
              allowed(session, &(allowed_call){"guardedNew", {"function", none, ta_text("return 1"), 0}, no, 42}),
              "a denied direct eval or new Function leaves its caller's frame as it was");
    static const uint8_t policy[] = {0xa2, 0x64, 'n','a','m','e', 0x69, 'E','v','a','l','E','r','r','o','r',
        0x67, 'm','e','s','s','a','g','e', 0x66, 'p','o','l','i','c','y'};
    ta_tinyscript_step out;
    ta_tinyscript_status status = start(session, "guarded", &out);
    bool thrown = check(asks(status, &out, &(allow_question){"eval", none, ta_text("1"), 0}) &&
                        answer(session, &(allow_answer){out.request, {policy, sizeof policy}, true}) == TA_TINYSCRIPT_OK &&
                        run_on(session, &out) == TA_TINYSCRIPT_DONE && out.number == 3,
                        "a thrown reply is the error the eval throws");
    /* A lone surrogate is sent as U+FFFD; an answer that is none of true, "cache" or false changes nothing. */
    static const uint8_t replaced[] = {'/', '*', 0xef, 0xbf, 0xbd, '*', '/', ' ', '3'};
    static const uint8_t five[] = {0x05};
    status = start(session, "surrogate", &out);
    uint64_t request = out.request;
    bool lone = check(asks(status, &out, &(allow_question){"eval", none, {replaced, sizeof replaced}, 0}) &&
                      answer(session, &(allow_answer){request, {five, sizeof five}, false}) == TA_TINYSCRIPT_INVALID &&
                      answer(session, &(allow_answer){request, no, false}) == TA_TINYSCRIPT_OK &&
                      run_on(session, &out) == TA_TINYSCRIPT_DONE && out.number == 2,
                      "a lone surrogate is asked about as U+FFFD, and another answer is INVALID");
    bool shadow = check(allowed(session, &(allowed_call){"shadow", {"shadow-realm-eval", none, ta_text("5"), 1}, no, 2}),
                        "a ShadowRealm's evaluate throws the denial as it is, no TypeError");
    bool shadow_allowed = check(allowed(session, &(allowed_call){"shadow", {"shadow-realm-eval", none, ta_text("5"), 2}, {allow_true, 1}, 5}),
                                "an allowed evaluate runs in its realm");
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return denied && thrown && lone && shadow && shadow_allowed && count.blocks == 0;
}

/* "cache" allows the same code in the same realm for the rest of the session, and only that session. */
static int compile_cached(regions memory)
{
    heap_count count = {0};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("compiles.ts"), ta_text(compiles_source)});
    ta_tinyscript_engine *engine = vetting_engine(memory, &count, TA_TINYSCRIPT_HOOK_COMPILE_STRINGS);
    ta_tinyscript_session *first = compiles_session(program, engine);
    ta_tinyscript_session *second = compiles_session(program, engine);
    if (!check(first && second, "open two sessions on a vetting engine")) return 0;
    allowed_call cached = {"cached", {"eval", ta_text(""), ta_text("6 + 1"), 0}, {allow_cache, sizeof allow_cache}, 7};
    ta_tinyscript_step out;
    bool passed = check(allowed(first, &cached) && start(first, "cached", &out) == TA_TINYSCRIPT_DONE && out.number == 7,
                        "a cached compile is not asked about again in its session") &&
        check(allowed(second, &cached) && start(second, "cached", &out) == TA_TINYSCRIPT_DONE && out.number == 7,
              "another session on the same engine is asked about it");
    ta_tinyscript_session_close(first);
    ta_tinyscript_session_close(second);
    ta_tinyscript_engine_close(engine);
    return passed && count.blocks == 0;
}

/* A session offloaded on a compiler.allow request reloads parked on it, and forgets what it cached. */
static int compile_vet_offloaded(regions memory)
{
    static uint8_t blob[1 << 18];
    heap_count count = {0};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("compiles.ts"), ta_text(compiles_source)});
    ta_tinyscript_engine *engine = vetting_engine(memory, &count, TA_TINYSCRIPT_HOOK_COMPILE_STRINGS);
    ta_tinyscript_session *session = compiles_session(program, engine);
    if (!check(session != NULL, "open a session to offload")) return 0;
    allowed_call cached = {"cached", {"eval", ta_text(""), ta_text("6 + 1"), 0}, {allow_cache, sizeof allow_cache}, 7};
    ta_tinyscript_step out;
    bool parked = allowed(session, &cached) &&
        start(session, "cached", &out) == TA_TINYSCRIPT_DONE && out.number == 7 &&
        asks(start(session, "indirect", &out), &out, &(allow_question){"eval", ta_text(""), ta_text("40 + 2"), 0});
    uint64_t request = out.request;
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool offloaded = parked && ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    ta_tinyscript_session *back = NULL;
    bool reloaded = offloaded && ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {memory.compiler, RUN_BYTES, 0}, .image = {blob, output.length}}, &back, NULL) == TA_TINYSCRIPT_OK &&
        answer(back, &(allow_answer){request, {allow_true, 1}, false}) == TA_TINYSCRIPT_OK &&
        run_on(back, &out) == TA_TINYSCRIPT_DONE && out.number == 42;
    bool forgot = reloaded && allowed(back, &cached);
    if (back) ta_tinyscript_session_close(back);
    ta_tinyscript_engine_close(engine);
    return check(parked && offloaded && reloaded, "a session offloaded on compiler.allow takes its reply after the reload") &&
        check(forgot, "a reloaded session asks again about what it cached") && count.blocks == 0;
}

/* Without the hook every compile is allowed, unasked; the hook without a compile cache is no error. */
static int compile_unvetted(regions memory)
{
    heap_count count = {0};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("compiles.ts"), ta_text(compiles_source)});
    ta_tinyscript_engine *engine = vetting_engine(memory, &count, 0);
    ta_tinyscript_session *session = compiles_session(program, engine);
    ta_tinyscript_step out;
    bool plain = session && start(session, "indirect", &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
        start(session, "guarded", &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
        start(session, "shadow", &out) == TA_TINYSCRIPT_DONE && out.number == 5;
    if (session) ta_tinyscript_session_close(session);
    if (engine) ta_tinyscript_engine_close(engine);
    /* A request larger than the host packet stops the run with LIMIT, nothing compiled. */
    static uint8_t small[24];
    heap_count small_count = {0};
    ta_tinyscript_engine *tight = NULL;
    ta_tinyscript_session *cramped = NULL;
    bool limited = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&small_count, counted_allocate, counted_release}, .compile_cache_bytes = 4u << 20,
        .host_packet = {small, sizeof small, 0}, .host_scratch = {NULL, 16384, 0},
        .host_hooks = TA_TINYSCRIPT_HOOK_COMPILE_STRINGS}, &tight) == TA_TINYSCRIPT_OK &&
        (cramped = compiles_session(program, tight)) != NULL && start(cramped, "indirect", &out) == TA_TINYSCRIPT_LIMIT;
    if (cramped) ta_tinyscript_session_close(cramped);
    if (tight) ta_tinyscript_engine_close(tight);
    check(limited && small_count.blocks == 0, "a compiler.allow request larger than the host packet stops with LIMIT");
    static uint8_t packet[64], scratch[64];
    ta_tinyscript_engine *uncached = NULL;
    bool opened = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .host_packet = {packet, sizeof packet, 0}, .host_scratch = {scratch, sizeof scratch, 0},
        .host_hooks = TA_TINYSCRIPT_HOOK_COMPILE_STRINGS | TA_TINYSCRIPT_HOOK_PROMISE_REJECTION}, &uncached) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_engine_close(uncached) == TA_TINYSCRIPT_OK;
    return check(plain && opened && count.blocks == 0, "without the hook nothing is asked; both hooks open without a compile cache") &&
        limited && small_count.blocks == 0;
}

#include "embedding/hooks.inc"
