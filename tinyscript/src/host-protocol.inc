/* Generated from spec/host-protocol-v2.xml by spec/host-protocol-generate.xq (mise run
   protocol-generate); do not edit. The frame kinds, each frame's validation rules, the built-in
   methods and the status values of the host protocol's version 2. */

enum { TA_HOST_PROTOCOL_NEWEST = 2 };

/* Slot 0 of every frame. */
enum ta_wire_kind {
    TA_WIRE_REQUEST = 0,
    TA_WIRE_ASYNC_REQUEST = 1,
    TA_WIRE_REPLY = 2,
    TA_WIRE_THROWN_REPLY = 3,
    TA_WIRE_NOTIFICATION = 4,
    TA_WIRE_KINDS = 5
};

enum ta_wire_cbor { TA_WIRE_CBOR_UNSIGNED, TA_WIRE_CBOR_TEXT, TA_WIRE_CBOR_ARRAY, TA_WIRE_CBOR_ANY };
enum ta_wire_direction { TA_WIRE_ENGINE_TO_HOST, TA_WIRE_HOST_TO_ENGINE };
enum { TA_WIRE_FIELDS = 4 };

/* A field's CBOR item and its least value: an unsigned's (slot 0's is the kind itself), or 1 for
   a text that must not be empty. */
typedef struct { uint8_t cbor; uint8_t least; } ta_wire_field_rule;
typedef struct { uint8_t arity, direction; ta_wire_field_rule fields[TA_WIRE_FIELDS]; } ta_wire_frame_rule;

static const ta_wire_frame_rule ta_wire_frame_rules[TA_WIRE_KINDS] = {
    [TA_WIRE_REQUEST] = {4, TA_WIRE_ENGINE_TO_HOST, {{TA_WIRE_CBOR_UNSIGNED, 0}, {TA_WIRE_CBOR_UNSIGNED, 1}, {TA_WIRE_CBOR_TEXT, 1}, {TA_WIRE_CBOR_ARRAY, 0}}},
    [TA_WIRE_ASYNC_REQUEST] = {4, TA_WIRE_ENGINE_TO_HOST, {{TA_WIRE_CBOR_UNSIGNED, 1}, {TA_WIRE_CBOR_UNSIGNED, 1}, {TA_WIRE_CBOR_TEXT, 1}, {TA_WIRE_CBOR_ARRAY, 0}}},
    [TA_WIRE_REPLY] = {3, TA_WIRE_HOST_TO_ENGINE, {{TA_WIRE_CBOR_UNSIGNED, 2}, {TA_WIRE_CBOR_UNSIGNED, 1}, {TA_WIRE_CBOR_ANY, 0}}},
    [TA_WIRE_THROWN_REPLY] = {3, TA_WIRE_HOST_TO_ENGINE, {{TA_WIRE_CBOR_UNSIGNED, 3}, {TA_WIRE_CBOR_UNSIGNED, 1}, {TA_WIRE_CBOR_ANY, 0}}},
    [TA_WIRE_NOTIFICATION] = {3, TA_WIRE_ENGINE_TO_HOST, {{TA_WIRE_CBOR_UNSIGNED, 4}, {TA_WIRE_CBOR_TEXT, 1}, {TA_WIRE_CBOR_ARRAY, 0}}},
};

/* The built-in methods: the frame each is sent in, its argument count, and whether a thrown
   reply answers it. */
enum ta_wire_method {
    TA_WIRE_METHOD_CONSOLE_WRITE,
    TA_WIRE_METHOD_TIMER_SET,
    TA_WIRE_METHOD_TIMER_CANCEL,
    TA_WIRE_METHOD_PROMISE_REJECTION,
    TA_WIRE_METHOD_CLOCK_NOW,
    TA_WIRE_METHOD_RANDOM_NEXT,
    TA_WIRE_METHOD_INTL_LOCALEDATA,
    TA_WIRE_METHOD_INTL_TIMEZONE,
    TA_WIRE_METHOD_INTL_CALENDARDATA,
    TA_WIRE_METHOD_ATOMICS_WAIT,
    TA_WIRE_METHOD_ATOMICS_WAITASYNC,
    TA_WIRE_METHOD_ATOMICS_NOTIFY,
    TA_WIRE_METHOD_COMPILER_ALLOW,
    TA_WIRE_METHODS
};
typedef struct { const char *name; uint8_t kind, arguments_min, arguments_max; bool thrown_reply; } ta_wire_method_rule;
static const ta_wire_method_rule ta_wire_method_rules[TA_WIRE_METHODS] = {
    [TA_WIRE_METHOD_CONSOLE_WRITE] = {"console.write", TA_WIRE_NOTIFICATION, 1, 1, false},
    [TA_WIRE_METHOD_TIMER_SET] = {"timer.set", TA_WIRE_ASYNC_REQUEST, 1, 1, false},
    [TA_WIRE_METHOD_TIMER_CANCEL] = {"timer.cancel", TA_WIRE_NOTIFICATION, 1, 1, false},
    [TA_WIRE_METHOD_PROMISE_REJECTION] = {"promise.rejection", TA_WIRE_NOTIFICATION, 1, 1, false},
    [TA_WIRE_METHOD_CLOCK_NOW] = {"clock.now", TA_WIRE_REQUEST, 0, 0, false},
    [TA_WIRE_METHOD_RANDOM_NEXT] = {"random.next", TA_WIRE_REQUEST, 0, 0, false},
    [TA_WIRE_METHOD_INTL_LOCALEDATA] = {"intl.localeData", TA_WIRE_REQUEST, 1, 1, true},
    [TA_WIRE_METHOD_INTL_TIMEZONE] = {"intl.timeZone", TA_WIRE_REQUEST, 1, 1, true},
    [TA_WIRE_METHOD_INTL_CALENDARDATA] = {"intl.calendarData", TA_WIRE_REQUEST, 1, 1, true},
    [TA_WIRE_METHOD_ATOMICS_WAIT] = {"atomics.wait", TA_WIRE_REQUEST, 5, 5, true},
    [TA_WIRE_METHOD_ATOMICS_WAITASYNC] = {"atomics.waitAsync", TA_WIRE_REQUEST, 6, 6, false},
    [TA_WIRE_METHOD_ATOMICS_NOTIFY] = {"atomics.notify", TA_WIRE_REQUEST, 3, 3, false},
    [TA_WIRE_METHOD_COMPILER_ALLOW] = {"compiler.allow", TA_WIRE_REQUEST, 4, 4, true},
};

/* The public header's statuses have the values the protocol gives them. */
_Static_assert(TA_TINYSCRIPT_OK == 0, "TA_TINYSCRIPT_OK is 0");
_Static_assert(TA_TINYSCRIPT_YIELD == 5, "TA_TINYSCRIPT_YIELD is 5");
_Static_assert(TA_TINYSCRIPT_EFFECT == 6, "TA_TINYSCRIPT_EFFECT is 6");
_Static_assert(TA_TINYSCRIPT_NOTIFY == 10, "TA_TINYSCRIPT_NOTIFY is 10");
_Static_assert(TA_TINYSCRIPT_WAITING == 11, "TA_TINYSCRIPT_WAITING is 11");
_Static_assert(TA_TINYSCRIPT_SUSPENDED == 8, "TA_TINYSCRIPT_SUSPENDED is 8");
_Static_assert(TA_TINYSCRIPT_DONE == 7, "TA_TINYSCRIPT_DONE is 7");
_Static_assert(TA_TINYSCRIPT_THROWN == 9, "TA_TINYSCRIPT_THROWN is 9");
_Static_assert(TA_TINYSCRIPT_TRAP == 4, "TA_TINYSCRIPT_TRAP is 4");
_Static_assert(TA_TINYSCRIPT_LIMIT == 3, "TA_TINYSCRIPT_LIMIT is 3");
_Static_assert(TA_TINYSCRIPT_UNSUPPORTED == 2, "TA_TINYSCRIPT_UNSUPPORTED is 2");
_Static_assert(TA_TINYSCRIPT_INVALID == 1, "TA_TINYSCRIPT_INVALID is 1");

