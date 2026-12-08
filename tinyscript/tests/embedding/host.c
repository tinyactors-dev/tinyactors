/* The host protocol: requests, notifications and replies, effect natives and host policies. */
#include "support.h"

/* Two invocations of the clock program, version 1: each request answered with [1, id, value]. */
static int clock_sequence_v1(ta_tinyscript_invocation *first, ta_tinyscript_invocation *second)
{
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 0, &outcome) == TA_TINYSCRIPT_YIELD, "zero fuel pauses")) return 0;
    static const uint8_t clock_request[] = {0x84, 0x01, 0x01, 0x69,
        'c', 'l', 'o', 'c', 'k', '.', 'n', 'o', 'w', 0x80};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){clock_request, sizeof clock_request}), "request clock as CBOR")) return 0;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               outcome.instructions == 0, "parked clock is stable")) return 0;
    static const uint8_t invalid_reply[] = {0x83, 0x01, 0x18, 0x01, 0xf6};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){invalid_reply, sizeof invalid_reply}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NULL, 0, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NUMBER, 0.25, {0}}}) == TA_TINYSCRIPT_INVALID,
               "refuse malformed, stale, and invalid clock replies")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               reply(second, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1000, {0}}}) == TA_TINYSCRIPT_OK,
               "advance second clock first")) return 0;
    static const uint8_t clock_reply[] = {0x83, 0x01, 0x01, 0x18, 123};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){clock_reply, sizeof clock_reply}) == TA_TINYSCRIPT_OK,
               "reply to first clock")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 1000, {0}}}),
               "second invocation owns its clock")) return 0;
    static const uint8_t output_reply[] = {0x83, 0x01, 0x02, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) &&
               ta_tinyscript_reply(first, (ta_bytes){output_reply, sizeof output_reply}) == TA_TINYSCRIPT_OK,
               "accept first log")) return 0;
    static const uint8_t integer_request[] = {0x84, 0x01, 0x03, 0x6d,
        'c', 'o', 'n', 's', 'o', 'l', 'e', '.', 'w', 'r', 'i', 't', 'e', 0x81, 0x43, '-', '1', 'n'};
    static const uint8_t integer_reply[] = {0x83, 0x01, 0x03, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){integer_request, sizeof integer_request}) &&
               ta_tinyscript_reply(first, (ta_bytes){integer_reply, sizeof integer_reply}) == TA_TINYSCRIPT_OK,
               "a bigint is logged as its formatted text, -1n")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "random.next", (ta_wire_reply){.id = 4}), "request random")) return 0;
    if (!check(reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 1, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 0.5, {0}}}) == TA_TINYSCRIPT_OK,
               "validate random range")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 0;
    return 1;
}

/* The same under version 2: requests [0, id, ...] answered with [2, id, value]; console.write a
 * notification with no id and no reply, which takes no request id, so random.next is request 2. */
static int clock_sequence_v2(ta_tinyscript_invocation *first, ta_tinyscript_invocation *second)
{
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 0, &outcome) == TA_TINYSCRIPT_YIELD, "zero fuel pauses")) return 0;
    static const uint8_t clock_request[] = {0x84, 0x00, 0x01, 0x69,
        'c', 'l', 'o', 'c', 'k', '.', 'n', 'o', 'w', 0x80};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT && outcome.request == 1 &&
               ta_equal(outcome.message, (ta_bytes){clock_request, sizeof clock_request}), "request clock as CBOR")) return 0;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               outcome.instructions == 0, "parked clock is stable")) return 0;
    static const uint8_t non_minimal[] = {0x83, 0x02, 0x18, 0x01, 0xf6}, null_value[] = {0x83, 0x02, 0x01, 0xf6},
        stale[] = {0x83, 0x02, 0x02, 0x18, 123}, fraction[] = {0x83, 0x02, 0x01, 0xfb, 0x3f, 0xd0, 0, 0, 0, 0, 0, 0},
        version_one[] = {0x83, 0x01, 0x01, 0x18, 123}, thrown[] = {0x83, 0x03, 0x01, 0xf6};
    static const ta_bytes refused[] = {{non_minimal, sizeof non_minimal}, {null_value, sizeof null_value},
        {stale, sizeof stale}, {fraction, sizeof fraction}, {version_one, sizeof version_one}, {thrown, sizeof thrown}};
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i)
        if (!check(ta_tinyscript_reply(first, refused[i]) == TA_TINYSCRIPT_INVALID,
                   "refuse malformed, null, stale, fractional, version 1 and thrown clock replies")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               reply(second, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1000, {0}}}) == TA_TINYSCRIPT_OK,
               "advance second clock first")) return 0;
    static const uint8_t clock_reply[] = {0x83, 0x02, 0x01, 0x18, 123};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){clock_reply, sizeof clock_reply}) == TA_TINYSCRIPT_OK,
               "reply to first clock")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY && outcome.request == 0 &&
               check_request(outcome, "console.write", (ta_wire_reply){0, {TA_WIRE_NUMBER, 1000, {0}}}),
               "second invocation owns its clock")) return 0;
    static const uint8_t output_reply[] = {0x83, 0x02, 0x02, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY &&
               check_request(outcome, "console.write", (ta_wire_reply){0, {TA_WIRE_NUMBER, 123, {0}}}) &&
               ta_tinyscript_reply(first, (ta_bytes){output_reply, sizeof output_reply}) == TA_TINYSCRIPT_INVALID,
               "a log is a notification, which refuses a reply")) return 0;
    static const uint8_t integer_notification[] = {0x83, 0x04, 0x6d,
        'c', 'o', 'n', 's', 'o', 'l', 'e', '.', 'w', 'r', 'i', 't', 'e', 0x81, 0x43, '-', '1', 'n'};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY &&
               ta_equal(outcome.message, (ta_bytes){integer_notification, sizeof integer_notification}),
               "a bigint is logged as its formatted text, -1n")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT && outcome.request == 2 &&
               check_request(outcome, "random.next", (ta_wire_reply){.id = 2}), "request random")) return 0;
    if (!check(reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 1, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 0.5, {0}}}) == TA_TINYSCRIPT_OK,
               "validate random range")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 0;
    return 1;
}

/* Two invocations of one clock program, each with its own clock, under the suite's protocol. */
static int clock_sequence(regions memory)
{
    static const uint8_t source[] =
        "function start(){ let now = 0; const read = () => now; "
        "const fetch = () => { [0].forEach(() => { now = Date.now(); }); }; return {read,fetch}; } "
        "export function main() { const clock = start(); Reflect.apply(clock.fetch,clock,[]); const now = Number(clock.read()); "
        "console.log(now); console.log(-1n); return now + Number(Math.random()); }";
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("clock.js"), {source, sizeof source - 1}});
    if (!module) return 0;
    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, .name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(module, &invoke, &first) == TA_TINYSCRIPT_OK, "start first")) return 0;
    invoke.workspace.data = memory.other_frames;
    if (!check(ta_tinyscript_invoke(module, &invoke, &second) == TA_TINYSCRIPT_OK, "start second")) return 0;
    return host_protocol == 2 ? clock_sequence_v2(first, second) : clock_sequence_v1(first, second);
}

static int aggregate_effects(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/aggregate-error.js");
    if (!module) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("parked"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *state;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    ta_buffer scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_invoke(module, &request, &state) == TA_TINYSCRIPT_OK, "invoke aggregate protocol")) return 0;
    for (unsigned phase = 1; phase <= 4; ++phase) {
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        /* One check per phase, not one per instruction, as the collection checks below. */
        bool retained = true;
        for (unsigned steps = 0; retained && steps < 10000 && status == TA_TINYSCRIPT_YIELD; ++steps) {
            status = ta_tinyscript_run(state, 1, &out);
            retained = ta_tinyscript_collect(state, scratch, &stats) == TA_TINYSCRIPT_OK;
        }
        if (!check(retained, "retain a partially filled errors list")) return 0;
        if (phase == 4) return check(status == TA_TINYSCRIPT_DONE && out.number == 6, "finish the resumed errors list");
        if (!check(status == TA_TINYSCRIPT_EFFECT && check_request(out, "clock.now", (ta_wire_reply){.id=phase}) &&
                   reply(state, (ta_wire_reply){phase, {TA_WIRE_NUMBER, phase, {0}}}) == TA_TINYSCRIPT_OK,
                   "resume the cause getter and both iterator values")) return 0;
    }
    return 0;
}

/* Date.now and console.log read as values are effect natives (d-effect-natives): a call through
 * the value raises the effect the direct call raises, byte for byte (several arguments formatted into
 * the one message), and its session suspends with no native below it, so it parks while another
 * session runs and resumes on the reply. */
static int effect_natives(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("effects.js"), ta_text(
        "export function clockDirect(){return Date.now()+1;}"
        "export function clockValue(){const now=Date.now;return now()+1;}"
        "export function logDirect(){console.log('order 7');return 3;}"
        "export function logValue(){const log=console.log;return log('%s %d','order',7)===undefined?3:0;}")});
    if (!module) return 0;
    static const char *const pairs[2][2] = {{"clockDirect", "clockValue"}, {"logDirect", "logValue"}};
    for (unsigned pair = 0; pair < 2; ++pair) {
        ta_tinyscript_invocation *realms[2];
        ta_tinyscript_outcome out[2];
        ta_wire_request effect[2];
        uint8_t messages[2][64];
        size_t lengths[2];
        void *workspaces[2] = {memory.frames, memory.other_frames};
        for (unsigned i = 0; i < 2; ++i) {
            if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                    .workspace = {workspaces[i], RUN_BYTES, 0}, .slot_count = 0}, &realms[i]) == TA_TINYSCRIPT_OK &&
                    effect_status(run_export(realms[i], (export_call){.name = pairs[pair][i]}, &out[i])) &&
                    read_request(out[i].message, &effect[i]) && out[i].message.length <= sizeof messages[i],
                    "an effect native suspends with its effect")) return 0;
            /* The request is the executor's until its next run: keep a copy. */
            memcpy(messages[i], out[i].message.data, out[i].message.length);
            lengths[i] = out[i].message.length;
        }
        /* Both sessions are suspended: the value's call parked while the direct call ran. */
        if (!check(lengths[0] == lengths[1] && memcmp(messages[0], messages[1], lengths[0]) == 0 &&
                   read_request((ta_bytes){messages[0], lengths[0]}, &effect[0]) &&
                   ta_equal(effect[0].method, ta_text(pair ? "console.write" : "clock.now")),
                   "a call through the value raises the direct call's effect, byte for byte")) return 0;
        ta_wire_reply response = pair ? (ta_wire_reply){effect[0].id, {TA_WIRE_NULL, 0, {0}}} :
            (ta_wire_reply){effect[0].id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}};
        double wanted = pair ? 3 : 1733300000001.0;
        for (unsigned j = 2; j-- > 0;) {
            ta_tinyscript_status status = reply(realms[j], response);
            while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realms[j], 1000000, &out[j]);
            if (!check(status == TA_TINYSCRIPT_DONE && out[j].number == wanted,
                       "the parked call resumes on the reply with the direct call's result")) return 0;
        }
        for (unsigned i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    }
    return 1;
}

/* Date's policies (d-date-policy): local time from the time-zone table the realm request lends, a
 * local time in a gap or an overlap taking the offset before the transition, UTC without a table;
 * new Date() and Date() read the clock as Date.now's effect, and its reply makes the object or the
 * string. The table is Berlin's in 2024: +01:00, +02:00 from 31 March 01:00 UTC, +01:00 from
 * 27 October 01:00 UTC. */
static int date_policies(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("dates.js"), ta_text(
        "export function zone(){"
        "if(new Date(2024,2,31,2,30).getTime()!==Date.UTC(2024,2,31,1,30)) return 1;"
        "if(new Date(2024,2,31,2,30).getHours()!==3) return 2;"
        "if(new Date(2024,9,27,2,30).getTime()!==Date.UTC(2024,9,27,0,30)) return 3;"
        "if(new Date(Date.UTC(2024,6,1)).getTimezoneOffset()!==-120) return 4;"
        "if(new Date(Date.UTC(2024,0,1)).getTimezoneOffset()!==-60) return 5;"
        "if(new Date(Date.UTC(2024,6,1)).toString()!=='Mon Jul 01 2024 02:00:00 GMT+0200') return 6;"
        "if(Date.parse('2024-07-01T02:00')!==Date.UTC(2024,6,1)) return 7;"
        "if(Date.parse('Mon Jul 01 2024 02:00:00 GMT+0200')!==Date.UTC(2024,6,1)) return 8;"
        "const d=new Date(2024,9,27,1,0); d.setHours(2,30); if(d.getTime()!==Date.UTC(2024,9,27,0,30)) return 9;"
        "return 0;}"
        "export function utc(){return new Date(2024,6,1).getTimezoneOffset()===0&&new Date(2024,6,1).getTime()===Date.UTC(2024,6,1)?0:1;}"
        "export function now(){return new Date().getTime()+1;}"
        "export function text(){return Date()==='Wed Dec 04 2024 09:13:20 GMT+0100'?0:1;}")});
    if (!module) return 0;
    static const ta_tinyscript_zone_transition transitions[] = {{1711846800000, 7200000}, {1729990800000, 3600000}};
    ta_tinyscript_time_zone berlin = {transitions, 2, 3600000};
    ta_tinyscript_invocation *realm, *plain;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                   .workspace = {memory.frames, RUN_BYTES, 0}, .time_zone = &berlin}, &realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                   .workspace = {memory.other_frames, RUN_BYTES, 0}}, &plain) == TA_TINYSCRIPT_OK,
               "open realms with and without a time zone")) return 0;
    if (!check(run_export(realm, (export_call){.name = "zone"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "local time follows the realm's table, gaps and overlaps taking the offset before")) return 0;
    if (!check(run_export(plain, (export_call){.name = "utc"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "a realm without a table keeps local time in UTC")) return 0;
    static const char *const clocks[] = {"now", "text"};
    static const double wanted[] = {1733300000001.0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        ta_wire_request effect;
        if (!check(run_export(realm, (export_call){.name = clocks[i]}, &out) == TA_TINYSCRIPT_EFFECT &&
                   read_request(out.message, &effect) && ta_equal(effect.method, ta_text("clock.now")),
                   "new Date() and Date() read the clock as Date.now's effect")) return 0;
        ta_tinyscript_status status = reply(realm, (ta_wire_reply){effect.id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}});
        while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realm, 1000000, &out);
        if (!check(status == TA_TINYSCRIPT_DONE && out.number == wanted[i],
                   "the clock's reply makes the Date or its string")) return 0;
    }
    ta_tinyscript_close_realm(realm);
    ta_tinyscript_close_realm(plain);
    return 1;
}

/* A native function's [[Extensible]] is the session's: closing one in a realm leaves it open in
 * another realm of the same module, and a collection keeps it closed. */
static int native_extensible(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.ts"), ta_text("export function close(){Object.preventExtensions(Math.max);return Object.isExtensible(Math.max)?1:0;} "
            "export function open(){return (Object.isExtensible(Math.max)?1:0)+(Object.isExtensible(Math.min)?2:0);}")},
    };
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_prepare_request prepare = {{memory.image, 0}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *first, *second;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile the extensibility fixture")) return 0;
    prepare.image.length = compiled.image.length;
    return check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module,
            .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}}, &first) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module,
            .workspace = (ta_buffer){memory.other_frames, RUN_BYTES, 0}}, &second) == TA_TINYSCRIPT_OK &&
        run_export(first, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 3 &&
        run_export(first, (export_call){.name = "close"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(first, (ta_buffer){memory.compilation, RUN_BYTES, 0}, &stats) == TA_TINYSCRIPT_OK &&
        run_export(first, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2 &&
        run_export(second, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 3,
        "a native function made non-extensible stays so in its session only, across a collection");
}

/* An UNSUPPORTED outcome names its reason in outcome.message when the runtime has
 * one (a planned global, d-unsupported-reason), and leaves it empty when not. */
static int unsupported_reason(regions memory)
{
    static const char source[] =
        "export function planned() { return WebAssembly.validate(new Map()); } "
        "export function bare() { return Object.defineProperty(new WeakRef({}), 'x', {value: 1}); }";
    static const char *const names[] = {"planned", "bare"};
    static const char *const reasons[] = {"WebAssembly", ""};
    const ta_tinyscript_module *module = prepare_source(memory,
        (ta_tinyscript_source){ta_text("unsupported.js"), {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    for (size_t index = 0; index < 2; ++index) {
        ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text(names[index]), .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_invocation *state;
        ta_tinyscript_outcome out = {0};
        size_t length = strlen(reasons[index]);
        if (!check(ta_tinyscript_invoke(module, &request, &state) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_run(state, 100000, &out) == TA_TINYSCRIPT_UNSUPPORTED &&
                   out.message.length == length && (length == 0 || memcmp(out.message.data, reasons[index], length) == 0),
                   index ? "an unsupported operation with no reason leaves the message empty"
                         : "a planned global is refused with its name as the reason")) return 0;
    }
    return 1;
}

static int host_globals(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/global-object.js");
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "channelName"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "channelValue"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(realm, 0, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 1, NULL) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, scratch, &gc) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "inspectChannel"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2,
        "host-owned property remains rooted, hidden and read-only after collection")) return 0;
    return check(run_export(realm, (export_call){.name = "reservedName"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(realm, 0, 1) == TA_TINYSCRIPT_INVALID &&
        ta_tinyscript_bind_global(realm, 1, 0) == TA_TINYSCRIPT_INVALID,
        "the host cannot replace a standard global or bind a non-string key");
}

static int host_request(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/host-request.ts");
    ta_tinyscript_invocation *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, gc_scratch = {memory.other_frames, RUN_BYTES, 0};
    uint8_t bytes[256], work[2048];
    ta_buffer packet = {bytes, sizeof bytes, 0}, scratch = {work, sizeof work, 0};
    ta_tinyscript_outcome out;
    /* Slot 0: version 1's version (1) or thrown (2); version 2's request (0), reply (2), thrown (3). */
    const uint8_t request_kind = host_protocol == 2 ? 0 : 1, reply_kind = host_protocol == 2 ? 2 : 1,
        thrown_kind = host_protocol == 2 ? 3 : 2;
    const uint8_t expected[] = {0x84,request_kind,1,0x6a,'q','u','e','u','e','.','r','e','a','d',0x82,
        0xa2,0x65,'q','u','e','u','e',0x64,'j','o','b','s',0x65,'a','f','t','e','r',0xc2,0x41,12,0xf5};
    const uint8_t response[] = {0x83,reply_kind,1,0xa1,0x64,'r','o','w','s',0x81,2};
    const uint8_t stale[] = {0x83,reply_kind,2,0xf6};
    if (!check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_set_host_buffers(realm, packet, packet) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_set_host_buffers(realm, workspace, scratch) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_set_host_buffers(realm, packet, scratch) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_EFFECT &&
            out.request == 1 && out.message.data == bytes &&
            ta_equal(out.message, (ta_bytes){expected, sizeof expected}), "send host method with nested arguments")) return 0;
    ta_tinyscript_collection gc;
    if (!check(ta_tinyscript_collect(realm, gc_scratch, &gc) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_set_host_buffers(realm, packet, scratch) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_reply(realm, (ta_bytes){stale,sizeof stale}) == TA_TINYSCRIPT_INVALID,
            "collect a parked call and reject a stale structured reply")) return 0;
    for (size_t i = 0; i < sizeof response; ++i)
        if (!check(ta_tinyscript_reply(realm, (ta_bytes){response,i}) == TA_TINYSCRIPT_INVALID,
                   "incomplete host reply leaves the call parked")) return 0;
    /* The collection emptied version 2's message; version 1 keeps it in the packet buffer. */
    if (!check(ta_tinyscript_run(realm, 5, &out) == TA_TINYSCRIPT_EFFECT && out.instructions == 0 && out.request == 1 &&
            (host_protocol == 2 ? out.message.length == 0 : ta_equal(out.message, (ta_bytes){expected,sizeof expected})) &&
            ta_tinyscript_reply(realm,(ta_bytes){response,sizeof response}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE && out.number == 42,
            "resume with a decoded record and preserve a live operand beneath the call")) return 0;
    ta_tinyscript_value value;
    if (!check(run_export(realm, (export_call){.name = "invalid"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &packet, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE && value.bytes.length == 18 && bytes[0] == 'T',
               "cyclic request throws TypeError before emission")) return 0;
    /* d-thrown-reply: a thrown reply, [2, id, error] in version 1 and [3, id, error] in version 2, makes the request throw an instance of the named class. */
    const uint8_t thrown[] = {0x83,thrown_kind,2,0xa3,0x64,'n','a','m','e',0x6a,'R','a','n','g','e','E','r','r','o','r',
        0x67,'m','e','s','s','a','g','e',0x62,'n','o',0x64,'c','o','d','e',7};
    static const char refusal[] = "true RangeError no 7 1";
    uint8_t text[64];
    ta_buffer result = {text, sizeof text, 0};
    ta_tinyscript_buffer utf8 = {bytes, sizeof bytes, 0};
    if (!check(run_export(realm, (export_call){.name = "refused"}, &out) == TA_TINYSCRIPT_EFFECT && out.request == 2 &&
               ta_tinyscript_reply(realm, (ta_bytes){thrown, sizeof thrown}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &result, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE &&
               ta_tinyscript_encode_utf8(value.bytes, &utf8) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){utf8.data, utf8.length}, ta_text(refusal)),
               "a thrown reply throws an instance of the named error class from the request")) return 0;
    const uint8_t uncaught[] = {0x83,thrown_kind,3,0x63,'n','o','!'};
    return check(run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_EFFECT && out.request == 3 &&
                 ta_tinyscript_reply(realm, (ta_bytes){uncaught, sizeof uncaught}) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_THROWN &&
                 ta_tinyscript_read_result(realm, &result, &value) == TA_TINYSCRIPT_OK &&
                 value.kind == TA_TINYSCRIPT_STRING_VALUE && value.bytes.length == 6,
                 "a thrown reply no handler takes ends the call as thrown, with the value as it came");
}

#include "embedding/host.inc"
