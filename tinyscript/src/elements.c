/* Array.prototype's element loops on the driver TA_DRIVER_ELEMENTS (docs/native-drivers.md), when the
 * receiver can run guest code in one of their steps: a Proxy, an object that inherits from one, an
 * accessor among its elements or on its chain, a length that is a getter. Every other call stays the
 * array native's (builtin-array.c). The methods are reverse, toReversed, with, toSpliced, copyWithin,
 * fill, unshift, shift, push, includes, indexOf and lastIndexOf, each in its specification's order:
 * LengthOfArrayLike, the arguments' ToIntegerOrInfinity, then its loop of HasProperty, Get, Set and
 * DeletePropertyOrThrow. Each Get is ta_driver_get; HasProperty and DeletePropertyOrThrow are answered
 * in C unless their object is a Proxy, then a request of Reflect's; a Set is answered in C unless it
 * meets a setter or a Proxy, then a request of Reflect.set, whose false is a TypeError. A step answers
 * what it can in C and makes at most one request. join, toString and fill run here once their native
 * has refused guest code (ta_elements_restart; fill's: a typed array's element set to an object,
 * converted at each Set): join converts each element in order, an object's
 * ToString a request, and an array met again inside its own join as ""; toString calls Get(O, "join")
 * or, when that is not callable, Object.prototype.toString. */
#include "runtime.h"

/* The modes, one per method. */
enum {
    TA_ELEMENTS_REVERSE, TA_ELEMENTS_TO_REVERSED, TA_ELEMENTS_WITH, TA_ELEMENTS_TO_SPLICED, TA_ELEMENTS_COPY_WITHIN,
    TA_ELEMENTS_FILL, TA_ELEMENTS_UNSHIFT, TA_ELEMENTS_SHIFT, TA_ELEMENTS_PUSH, TA_ELEMENTS_INCLUDES, TA_ELEMENTS_INDEX_OF,
    TA_ELEMENTS_LAST_INDEX_OF, TA_ELEMENTS_JOIN, TA_ELEMENTS_LOCALES, TA_ELEMENTS_TO_STRING, TA_ELEMENTS_MODES
};
/* The operands: O, the record, A (the array made, or reverse's upper value), k (the index read),
 * a value kept across requests, the index written (or a loop's end), and a count (or reverse's
 * flags). */
enum { TA_ELEMENTS_OBJECT = 1, TA_ELEMENTS_RECORD, TA_ELEMENTS_RESULT, TA_ELEMENTS_INDEX, TA_ELEMENTS_HELD, TA_ELEMENTS_TO, TA_ELEMENTS_COUNT };
/* The record, an internal array: len, the arguments converted by ToIntegerOrInfinity (or the values
 * a mode derives from them), then the call's arguments. */
enum { TA_ELEMENTS_LENGTH, TA_ELEMENTS_FIRST, TA_ELEMENTS_SECOND, TA_ELEMENTS_THIRD, TA_ELEMENTS_ARGUMENTS };
/* The phases. The start: len, the arguments; the copies into A: Get, CreateDataProperty; the moves
 * of copyWithin, unshift and shift: HasProperty, Get, the Set or the delete; the stores of fill,
 * unshift and push; Set(O, "length"); the searches: HasProperty, Get; reverse's pairs. */
enum {
    TA_ELEMENTS_START = 1, TA_ELEMENTS_LENGTH_GOT, TA_ELEMENTS_CONVERT, TA_ELEMENTS_CONVERTED, TA_ELEMENTS_PREPARE,
    TA_ELEMENTS_COPY, TA_ELEMENTS_COPY_GOT, TA_ELEMENTS_MOVE, TA_ELEMENTS_MOVE_HAS, TA_ELEMENTS_MOVE_GOT, TA_ELEMENTS_MOVED,
    TA_ELEMENTS_MOVES_DONE, TA_ELEMENTS_SHIFT_GOT, TA_ELEMENTS_SHIFT_DELETED, TA_ELEMENTS_STORE, TA_ELEMENTS_STORED,
    TA_ELEMENTS_LENGTH_SET, TA_ELEMENTS_SEARCH, TA_ELEMENTS_SEARCH_HAS, TA_ELEMENTS_SEARCH_GOT,
    TA_ELEMENTS_PAIR, TA_ELEMENTS_LOWER_HAS, TA_ELEMENTS_LOWER_GOT, TA_ELEMENTS_UPPER_HAS, TA_ELEMENTS_UPPER_GOT,
    TA_ELEMENTS_PAIR_WRITTEN, TA_ELEMENTS_SHIFT_FIRST, TA_ELEMENTS_LENGTH_WRITTEN,
    TA_ELEMENTS_JOIN_SEP, TA_ELEMENTS_JOIN_SEP_GOT, TA_ELEMENTS_JOIN_NEXT, TA_ELEMENTS_JOIN_GOT, TA_ELEMENTS_JOIN_STR, TA_ELEMENTS_JOIN_DONE,
    TA_ELEMENTS_LOCALE_NEXT, TA_ELEMENTS_LOCALE_HAS, TA_ELEMENTS_LOCALE_GOT, TA_ELEMENTS_METHOD_GOT,
    TA_ELEMENTS_PHASES
};
/* Reverse's flags: lowerExists, upperExists, and its writes done (two bits). */
enum { TA_ELEMENTS_LOWER = 1, TA_ELEMENTS_UPPER = 2, TA_ELEMENTS_WRITES = 4 };
/* The elements a step answers in C before it lets the run loop go on (a bounded scan). */
enum { TA_ELEMENTS_BUDGET = 1024 };
static const double ta_elements_safe = 9007199254740991.0, ta_elements_array_limit = 4294967295.0;

static uint32_t ta_elements_step(unsigned mode, unsigned phase)
{
    return phase + mode * TA_ELEMENTS_PHASES;
}

static ta_binary64 ta_elements_number(double number)
{
    return (ta_binary64){.number = number};
}

static ta_binary64 ta_elements_field(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t field)
{
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_ELEMENTS_RECORD]));
    return (ta_binary64){.bits = record && field < record->length ? ta_array_element(state, record, field) : ta_tag_prefix(TA_VOID)};
}

static double ta_elements_count(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t field)
{
    return ta_elements_field(state, driver, field).number;
}

static uint32_t ta_elements_arguments(ta_tinyscript_executor *state, const ta_frame *driver)
{
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_ELEMENTS_RECORD]));
    return record ? record->length - TA_ELEMENTS_ARGUMENTS : 0;
}

static ta_binary64 ta_elements_argument(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    return index < ta_elements_arguments(state, driver) ? ta_elements_field(state, driver, TA_ELEMENTS_ARGUMENTS + index) :
        ta_pack_value(TA_VOID, 0);
}

/* An element stored at an index of an array made here. */
typedef struct { ta_binary64 list; double index; ta_binary64 value; } ta_elements_entry;

static bool ta_elements_store(ta_tinyscript_executor *state, const ta_elements_entry *entry)
{
    if (!ta_push_slot(state, entry->list) || !ta_push_slot(state, ta_elements_number(entry->index)) || !ta_push_slot(state, entry->value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* A field of the record and the number stored there. */
typedef struct { uint32_t field; double number; } ta_elements_slot;

static bool ta_elements_set_field(ta_tinyscript_executor *state, const ta_frame *driver, ta_elements_slot slot)
{
    return ta_elements_store(state, &(ta_elements_entry){driver->locals[TA_ELEMENTS_RECORD], slot.field, ta_elements_number(slot.number)});
}

static bool ta_elements_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* A request of a native whose outcome step takes. */
typedef struct { uint32_t native; const ta_binary64 *arguments; uint32_t count, step; } ta_elements_request;

static ta_driver_got ta_elements_native(ta_tinyscript_executor *state, ta_frame *driver, const ta_elements_request *request)
{
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, request->native), ta_pack_value(TA_VOID, 0),
        request->arguments, request->count, request->step}) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
}

/* An access to O at an index (or a key), the value it writes, the step that takes a request's outcome,
 * and where a value answered in C goes. */
typedef struct { ta_binary64 key, value; uint32_t step; ta_binary64 *answer; } ta_elements_access;

/* HasProperty(O, key): a Proxy's trap is a request; any other object answers in C. */
static ta_driver_got ta_elements_has(ta_tinyscript_executor *state, ta_frame *driver, const ta_elements_access *access)
{
    const ta_binary64 arguments[2] = {driver->locals[TA_ELEMENTS_OBJECT], access->key};
    if (ta_proxy_object(state, arguments[0]))
        return ta_elements_native(state, driver, &(ta_elements_request){TA_NATIVE_STATIC_REFLECT_HAS, arguments, 2, access->step});
    if (!ta_reflect_property(state, (ta_reflect_call){TA_NATIVE_STATIC_REFLECT_HAS, {arguments, 2}}, NULL)) return TA_DRIVER_GET_FAILED;
    *access->answer = ta_pop_slot(state);
    return TA_DRIVER_GET_VALUE;
}

static ta_driver_got ta_elements_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_elements_access *access)
{
    return ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_ELEMENTS_OBJECT], access->key, access->step, access->answer});
}

static bool ta_elements_typed(const ta_tinyscript_executor *state, ta_binary64 object)
{
    const ta_record *record = ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(object)) : NULL;
    return record && ta_typed_indices(record);
}

/* Set(O, key, value, true): in C unless it meets a setter or a Proxy, then a request of Reflect.set;
 * true is the answer either way, false a TypeError (ta_elements_written). */
static ta_driver_got ta_elements_set(ta_tinyscript_executor *state, ta_frame *driver, const ta_elements_access *access)
{
    ta_binary64 object = driver->locals[TA_ELEMENTS_OBJECT];
    /* A typed array's element set to an object converts it (TypedArraySetElement), which may be guest
     * code: Reflect.set as a request replays it. */
    if (!ta_proxy_object(state, object) && !(ta_object_type(ta_tag_kind(access->value.bits)) && ta_elements_typed(state, object))) {
        ta_map_pair pair = {.value = access->value.bits};
        ta_binary64 result;
        if (!ta_property_key(state, access->key, &pair.key) || !ta_set_property_on(state, (ta_set_request){object, object, &pair}, &result))
            return TA_DRIVER_GET_FAILED;
        if (!ta_callable(result)) {
            *access->answer = result;
            return TA_DRIVER_GET_VALUE;
        }
    }
    const ta_binary64 arguments[3] = {object, access->key, access->value};
    return ta_elements_native(state, driver, &(ta_elements_request){TA_NATIVE_STATIC_REFLECT_SET, arguments, 3, access->step});
}

/* DeletePropertyOrThrow(O, key): a Proxy's trap is a request whose false is a TypeError. */
static ta_driver_got ta_elements_delete(ta_tinyscript_executor *state, ta_frame *driver, const ta_elements_access *access)
{
    const ta_binary64 arguments[2] = {driver->locals[TA_ELEMENTS_OBJECT], access->key};
    if (ta_proxy_object(state, arguments[0]))
        return ta_elements_native(state, driver, &(ta_elements_request){TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY, arguments, 2, access->step});
    if (!ta_delete_property(state, (ta_property_query){arguments[0], access->key}, true)) return TA_DRIVER_GET_FAILED;
    ta_drop(state, 1);
    *access->answer = ta_pack_value(TA_BOOLEAN, 1);
    return TA_DRIVER_GET_VALUE;
}

/* A Set's or a delete's answer: false is the TypeError of its OrThrow. */
static bool ta_elements_written(ta_tinyscript_executor *state, ta_binary64 answer)
{
    if (ta_tag_kind(answer.bits) == TA_BOOLEAN && !(uint32_t)answer.bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to or delete a property of the array");
    return true;
}

/* ToIntegerOrInfinity: an object's ToNumber is a request of Number, which comes back to the same step
 * as a number. */
static ta_driver_got ta_elements_integer(ta_tinyscript_executor *state, ta_frame *driver, ta_elements_access *access)
{
    ta_binary64 *value = access->answer;
    double number;
    if (ta_object_type(ta_tag_kind(value->bits)))
        return ta_elements_native(state, driver, &(ta_elements_request){TA_NATIVE_GLOBAL_NUMBER, value, 1, access->step});
    if (!ta_require_number(state, *value, &number)) return TA_DRIVER_GET_FAILED;
    *value = ta_elements_number(number != number ? 0 : ta_round_integral(TA_OP_F64_TRUNC, number) + 0.0);
    return TA_DRIVER_GET_VALUE;
}

/* A relative position as an index in 0..len. */
static double ta_elements_position(double relative, double length)
{
    if (relative < 0) return relative + length < 0 ? 0 : relative + length;
    return relative > length ? length : relative;
}

/* The argument a mode converts as its slot-th integer (-1 past the last), and its value when it is
 * absent or undefined: 0 (ToIntegerOrInfinity(undefined)), len for an end, len - 1 for an absent
 * fromIndex of lastIndexOf, NaN for an absent deleteCount of toSpliced (decided by its count). */
typedef struct { int position; bool end; } ta_elements_operand;

static ta_elements_operand ta_elements_operand_of(unsigned mode, unsigned slot)
{
    switch (mode) {
        case TA_ELEMENTS_WITH: return (ta_elements_operand){slot == 0 ? 0 : -1, false};
        case TA_ELEMENTS_TO_SPLICED: return (ta_elements_operand){slot < 2 ? (int)slot : -1, false};
        case TA_ELEMENTS_COPY_WITHIN: return (ta_elements_operand){slot < 3 ? (int)slot : -1, slot == 2};
        case TA_ELEMENTS_FILL: return (ta_elements_operand){slot < 2 ? (int)slot + 1 : -1, slot == 1};
        case TA_ELEMENTS_INCLUDES: case TA_ELEMENTS_INDEX_OF: case TA_ELEMENTS_LAST_INDEX_OF:
            return (ta_elements_operand){slot == 0 ? 1 : -1, false};
        default: return (ta_elements_operand){-1, false};
    }
}

static bool ta_elements_search(unsigned mode)
{
    return mode == TA_ELEMENTS_INCLUDES || mode == TA_ELEMENTS_INDEX_OF || mode == TA_ELEMENTS_LAST_INDEX_OF;
}

static ta_binary64 ta_elements_miss(unsigned mode)
{
    return mode == TA_ELEMENTS_INCLUDES ? ta_pack_value(TA_BOOLEAN, 0) : ta_elements_number(-1);
}

/* ArrayCreate(length) as A. */
static bool ta_elements_create(ta_tinyscript_executor *state, ta_frame *driver, double length)
{
    if (length > ta_elements_array_limit) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (!ta_array_from_arguments(state, (ta_native_arguments){NULL, 0}, false)) return false;
    driver->locals[TA_ELEMENTS_RESULT] = ta_pop_slot(state);
    return true;
}

/* Where a step resumes: its mode and phase, and the value its request answered. */
typedef struct { unsigned mode, phase; ta_binary64 value; } ta_elements_at;

/* A copy's source for A[k]: the index read, or the value given (with's, toSpliced's items). */
typedef struct { double from; bool given; ta_binary64 value; } ta_elements_source;

static ta_elements_source ta_elements_source_of(ta_tinyscript_executor *state, const ta_frame *driver, unsigned mode)
{
    double k = driver->locals[TA_ELEMENTS_INDEX].number, length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH);
    if (mode == TA_ELEMENTS_TO_REVERSED) return (ta_elements_source){length - k - 1, false, {0}};
    if (mode == TA_ELEMENTS_WITH) {
        bool given = k == ta_elements_count(state, driver, TA_ELEMENTS_FIRST);
        return (ta_elements_source){k, given, given ? ta_elements_argument(state, driver, 1) : ta_pack_value(TA_VOID, 0)};
    }
    double start = ta_elements_count(state, driver, TA_ELEMENTS_FIRST), skip = ta_elements_count(state, driver, TA_ELEMENTS_SECOND);
    double inserted = ta_elements_arguments(state, driver) > 2 ? ta_elements_arguments(state, driver) - 2 : 0;
    if (k < start) return (ta_elements_source){k, false, {0}};
    if (k < start + inserted) return (ta_elements_source){0, true, ta_elements_argument(state, driver, (uint32_t)(k - start) + 2)};
    return (ta_elements_source){k - inserted + skip, false, {0}};
}

/* The mode's values derived from len and its converted arguments, and its loop's first phase. */
static bool ta_elements_prepare(ta_tinyscript_executor *state, ta_frame *driver, ta_elements_at *at)
{
    ta_binary64 *locals = driver->locals;
    unsigned mode = at->mode;
    double length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH), first = ta_elements_count(state, driver, TA_ELEMENTS_FIRST);
    double second = ta_elements_count(state, driver, TA_ELEMENTS_SECOND), third = ta_elements_count(state, driver, TA_ELEMENTS_THIRD);
    uint32_t count = ta_elements_arguments(state, driver);
    locals[TA_ELEMENTS_INDEX] = ta_elements_number(0);
    switch (mode) {
        case TA_ELEMENTS_REVERSE:
            locals[TA_ELEMENTS_TO] = ta_elements_number(ta_round_integral(TA_OP_F64_FLOOR, length / 2));
            locals[TA_ELEMENTS_COUNT] = ta_elements_number(0);
            at->phase = TA_ELEMENTS_PAIR;
            return true;
        case TA_ELEMENTS_TO_REVERSED:
            locals[TA_ELEMENTS_TO] = ta_elements_number(length);
            at->phase = TA_ELEMENTS_COPY;
            return ta_elements_create(state, driver, length);
        case TA_ELEMENTS_WITH: {
            double actual = first >= 0 ? first : length + first;
            if (actual >= length || actual < 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid index");
            locals[TA_ELEMENTS_TO] = ta_elements_number(length);
            at->phase = TA_ELEMENTS_COPY;
            return ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_FIRST, actual}) && ta_elements_create(state, driver, length);
        }
        case TA_ELEMENTS_TO_SPLICED: {
            double start = ta_elements_position(first, length), inserted = count > 2 ? count - 2 : 0;
            double skip = count == 0 ? 0 : count == 1 ? length - start : second < 0 ? 0 : second > length - start ? length - start : second;
            double size = length + inserted - skip;
            if (size > ta_elements_safe) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
            locals[TA_ELEMENTS_TO] = ta_elements_number(size);
            at->phase = TA_ELEMENTS_COPY;
            return ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_FIRST, start}) &&
                ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_SECOND, skip + 0.0}) && ta_elements_create(state, driver, size);
        }
        case TA_ELEMENTS_COPY_WITHIN: {
            double to = ta_elements_position(first, length), from = ta_elements_position(second, length);
            double final = ta_elements_position(third, length), moves = final - from < length - to ? final - from : length - to;
            double direction = 1;
            if (from < to && to < from + moves) {
                direction = -1;
                from += moves - 1;
                to += moves - 1;
            }
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(from);
            locals[TA_ELEMENTS_TO] = ta_elements_number(to);
            locals[TA_ELEMENTS_COUNT] = ta_elements_number(moves > 0 ? moves : 0);
            at->phase = TA_ELEMENTS_MOVE;
            return ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_THIRD, direction});
        }
        case TA_ELEMENTS_FILL:
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(ta_elements_position(first, length));
            locals[TA_ELEMENTS_TO] = ta_elements_number(ta_elements_position(second, length));
            at->phase = TA_ELEMENTS_STORE;
            return true;
        case TA_ELEMENTS_UNSHIFT:
            if (count > 0 && length + count > ta_elements_safe)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(length - 1);
            locals[TA_ELEMENTS_TO] = ta_elements_number(length - 1 + count);
            locals[TA_ELEMENTS_COUNT] = ta_elements_number(count > 0 ? length : 0);
            at->phase = TA_ELEMENTS_MOVE;
            return ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_THIRD, -1});
        case TA_ELEMENTS_SHIFT:
            if (length == 0) {
                locals[TA_ELEMENTS_HELD] = ta_pack_value(TA_VOID, 0);
                at->phase = TA_ELEMENTS_LENGTH_SET;
                return true;
            }
            at->phase = TA_ELEMENTS_SHIFT_FIRST;
            return true;
        case TA_ELEMENTS_PUSH:
            if (length + count > ta_elements_safe) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(length);
            locals[TA_ELEMENTS_TO] = ta_elements_number(length + count);
            at->phase = TA_ELEMENTS_STORE;
            return true;
        case TA_ELEMENTS_JOIN: {
            if (!ta_elements_create(state, driver, 0)) return false;
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(0);
            ta_binary64 sep = ta_elements_argument(state, driver, 0);
            uint8_t sep_kind = ta_tag_kind(sep.bits);
            if (sep_kind == TA_VOID) {
                locals[TA_ELEMENTS_HELD] = ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + ',');
                at->phase = TA_ELEMENTS_JOIN_NEXT;
                return true;
            }
            if (sep_kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
            if (ta_object_type(sep_kind)) {
                locals[TA_ELEMENTS_HELD] = sep;
                at->phase = TA_ELEMENTS_JOIN_SEP;
                return true;
            }
            if (!ta_value_string(state, sep)) return false;
            locals[TA_ELEMENTS_HELD] = ta_pack_value(TA_STRING, ta_pop(state));
            at->phase = TA_ELEMENTS_JOIN_NEXT;
            return true;
        }
        case TA_ELEMENTS_LOCALES:
            if (!ta_elements_create(state, driver, 0)) return false;
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(0);
            locals[TA_ELEMENTS_TO] = ta_elements_number(0);
            at->phase = TA_ELEMENTS_LOCALE_NEXT;
            return true;
        default: { /* includes, indexOf, lastIndexOf: fromIndex as k (none past the end: a miss). */
            double k;
            if (mode == TA_ELEMENTS_LAST_INDEX_OF) {
                if (count < 2) first = length - 1;
                k = first >= 0 ? (first < length - 1 ? first : length - 1) : length + first;
                if (first == -__builtin_inf()) k = -1;
            } else {
                if (first == __builtin_inf()) k = length;
                else k = first >= 0 ? first : (length + first > 0 ? length + first : 0);
            }
            locals[TA_ELEMENTS_INDEX] = ta_elements_number(k);
            at->phase = TA_ELEMENTS_SEARCH;
            return true;
        }
    }
}

/* Whether a join below is joining list, whose ToString is then "" as engines answer a cycle (the
 * specification's recursion would exhaust the stack). */
static bool ta_elements_joining(ta_tinyscript_executor *state, ta_binary64 list)
{
    for (uint32_t i = 0; i < state->frame_count; ++i) {
        const ta_frame *frame = ta_frame_at(state, i);
        uint32_t step;
        if (ta_driver_step_of(frame, &step) && ta_driver_kind_of(frame) == TA_DRIVER_ELEMENTS &&
            step / TA_ELEMENTS_PHASES == TA_ELEMENTS_JOIN && frame->locals[TA_ELEMENTS_OBJECT].bits == list.bits) return true;
    }
    return false;
}

/* join's result: A's strings with the separator between them, joined here, not by a call of join,
 * which A's chain could send back to this driver. */
static bool ta_elements_joined(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    uint32_t first = ta_stack_depth(state);
    ta_join_levels levels = {0};
    for (double i = 0;; ++i) {
        const ta_array *parts = ta_array_at(state, ta_unpack_scalar(locals[TA_ELEMENTS_RESULT]));
        if (!parts) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= parts->length) break;
        uint32_t before = ta_stack_depth(state);
        if ((i > 0 && !ta_push(state, ta_unpack_scalar(locals[TA_ELEMENTS_HELD]))) ||
            !ta_push(state, ta_unpack_scalar((ta_binary64){.bits = ta_array_element(state, parts, i)})) ||
            !ta_join_levels_settle(state, &levels, ta_stack_depth(state) - before)) return false;
    }
    return ta_join_text_parts(state, first) && ta_driver_return(state, driver, ta_pop_slot(state));
}

/* A step's answer that is not a value ends the step: a request made (true), or an error (false). */
static bool ta_elements_ended(ta_driver_got got)
{
    return got == TA_DRIVER_GET_REQUESTED;
}

/* The steps from the phase on, answered in C until one makes a request, the step's budget runs out,
 * or the driver returns. */
static bool ta_elements_run(ta_tinyscript_executor *state, ta_frame *driver, ta_elements_at at)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0);
    unsigned mode = at.mode, budget = TA_ELEMENTS_BUDGET;
    ta_driver_got got;
    for (;;) {
        if ((at.phase == TA_ELEMENTS_COPY || at.phase == TA_ELEMENTS_MOVE || at.phase == TA_ELEMENTS_STORE ||
             at.phase == TA_ELEMENTS_SEARCH || at.phase == TA_ELEMENTS_PAIR || at.phase == TA_ELEMENTS_JOIN_NEXT ||
             at.phase == TA_ELEMENTS_LOCALE_NEXT) && budget-- == 0) {
            ta_driver_continue(driver, ta_elements_step(mode, at.phase));
            return true;
        }
        double k = locals[TA_ELEMENTS_INDEX].number;
        switch (at.phase) {
            case TA_ELEMENTS_START:
                if (mode == TA_ELEMENTS_TO_STRING) { /* toString: Get(O, "join"). */
                    got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ELEMENTS_OBJECT],
                        ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_PROTO_ARRAY_JOIN), ta_elements_step(mode, TA_ELEMENTS_METHOD_GOT), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                    at.phase = TA_ELEMENTS_METHOD_GOT;
                    continue;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ELEMENTS_OBJECT], ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                    ta_elements_step(mode, TA_ELEMENTS_LENGTH_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_LENGTH_GOT: {
                got = ta_elements_integer(state, driver, &(ta_elements_access){.step = ta_elements_step(mode, TA_ELEMENTS_LENGTH_GOT), .answer = &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                double length = at.value.number < 0 ? 0 : at.value.number > ta_elements_safe ? ta_elements_safe : at.value.number;
                if (!ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_LENGTH, length})) return false;
                if (ta_elements_search(mode) && length == 0) return ta_driver_return(state, driver, ta_elements_miss(mode));
                locals[TA_ELEMENTS_COUNT] = ta_elements_number(0);
                at.phase = TA_ELEMENTS_CONVERT;
                continue;
            }
            case TA_ELEMENTS_CONVERT: {
                unsigned slot = (unsigned)locals[TA_ELEMENTS_COUNT].number;
                ta_elements_operand operand = ta_elements_operand_of(mode, slot);
                if (operand.position < 0) {
                    at.phase = TA_ELEMENTS_PREPARE;
                    continue;
                }
                bool absent = (uint32_t)operand.position >= ta_elements_arguments(state, driver);
                at.value = ta_elements_argument(state, driver, (uint32_t)operand.position);
                if (ta_tag_kind(at.value.bits) == TA_VOID && (operand.end || absent))
                    at.value = ta_elements_number(operand.end ? ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) : 0);
            }
            /* fall through */
            case TA_ELEMENTS_CONVERTED: {
                got = ta_elements_integer(state, driver, &(ta_elements_access){.step = ta_elements_step(mode, TA_ELEMENTS_CONVERTED), .answer = &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                unsigned slot = (unsigned)locals[TA_ELEMENTS_COUNT].number;
                if (!ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_FIRST + slot, at.value.number})) return false;
                locals[TA_ELEMENTS_COUNT] = ta_elements_number(slot + 1);
                at.phase = TA_ELEMENTS_CONVERT;
                continue;
            }
            case TA_ELEMENTS_PREPARE:
                if (!ta_elements_prepare(state, driver, &at)) return false;
                continue;

            /* toReversed, with and toSpliced: A[k] from O's element or the value given. */
            case TA_ELEMENTS_COPY: {
                if (k >= locals[TA_ELEMENTS_TO].number) return ta_driver_return(state, driver, locals[TA_ELEMENTS_RESULT]);
                ta_elements_source source = ta_elements_source_of(state, driver, mode);
                at.value = source.value;
                if (!source.given) {
                    got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(source.from), undefined,
                        ta_elements_step(mode, TA_ELEMENTS_COPY_GOT), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                }
            }
            /* fall through */
            case TA_ELEMENTS_COPY_GOT:
                if (!ta_elements_store(state, &(ta_elements_entry){locals[TA_ELEMENTS_RESULT], k, at.value})) return false;
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                at.phase = TA_ELEMENTS_COPY;
                continue;

            /* copyWithin's, unshift's and shift's moves: count of them, from k to the index written,
             * each a HasProperty, then a Get and a Set, or a delete. */
            case TA_ELEMENTS_MOVE:
                if (locals[TA_ELEMENTS_COUNT].number <= 0) {
                    at.phase = TA_ELEMENTS_MOVES_DONE;
                    continue;
                }
                got = ta_elements_has(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_MOVE_HAS), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_MOVE_HAS: {
                bool present;
                if (!ta_elements_truth(state, at.value, &present)) return false;
                if (!present) {
                    got = ta_elements_delete(state, driver, &(ta_elements_access){locals[TA_ELEMENTS_TO], undefined,
                        ta_elements_step(mode, TA_ELEMENTS_MOVED), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                    at.phase = TA_ELEMENTS_MOVED;
                    continue;
                }
                got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_MOVE_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_MOVE_GOT:
                got = ta_elements_set(state, driver, &(ta_elements_access){locals[TA_ELEMENTS_TO], at.value,
                    ta_elements_step(mode, TA_ELEMENTS_MOVED), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_MOVED: {
                if (!ta_elements_written(state, at.value)) return false;
                double direction = ta_elements_count(state, driver, TA_ELEMENTS_THIRD);
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + direction);
                locals[TA_ELEMENTS_TO] = ta_elements_number(locals[TA_ELEMENTS_TO].number + direction);
                locals[TA_ELEMENTS_COUNT] = ta_elements_number(locals[TA_ELEMENTS_COUNT].number - 1);
                at.phase = TA_ELEMENTS_MOVE;
                continue;
            }
            case TA_ELEMENTS_MOVES_DONE:
                if (mode == TA_ELEMENTS_COPY_WITHIN) return ta_driver_return(state, driver, locals[TA_ELEMENTS_OBJECT]);
                if (mode == TA_ELEMENTS_SHIFT) { /* DeletePropertyOrThrow(O, len - 1). */
                    got = ta_elements_delete(state, driver, &(ta_elements_access){
                        ta_elements_number(ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) - 1), undefined,
                        ta_elements_step(mode, TA_ELEMENTS_SHIFT_DELETED), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                    at.phase = TA_ELEMENTS_SHIFT_DELETED;
                    continue;
                }
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(0); /* unshift's items, from index 0. */
                locals[TA_ELEMENTS_TO] = ta_elements_number(ta_elements_arguments(state, driver));
                at.phase = TA_ELEMENTS_STORE;
                continue;
            case TA_ELEMENTS_SHIFT_FIRST: /* shift's Get(O, 0), then the moves down by one. */
                got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(0), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_SHIFT_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_SHIFT_GOT:
                locals[TA_ELEMENTS_HELD] = at.value;
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(1);
                locals[TA_ELEMENTS_TO] = ta_elements_number(0);
                locals[TA_ELEMENTS_COUNT] = ta_elements_number(ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) - 1);
                if (!ta_elements_set_field(state, driver, (ta_elements_slot){TA_ELEMENTS_THIRD, 1})) return false;
                at.phase = TA_ELEMENTS_MOVE;
                continue;
            case TA_ELEMENTS_SHIFT_DELETED:
                if (!ta_elements_written(state, at.value)) return false;
                at.phase = TA_ELEMENTS_LENGTH_SET;
                continue;

            /* fill's, push's and unshift's Sets, k up to the end: fill's value, or the argument at k
             * (unshift) or k - len (push). */
            case TA_ELEMENTS_STORE: {
                if (k >= locals[TA_ELEMENTS_TO].number) {
                    if (mode == TA_ELEMENTS_FILL) return ta_driver_return(state, driver, locals[TA_ELEMENTS_OBJECT]);
                    at.phase = TA_ELEMENTS_LENGTH_SET;
                    continue;
                }
                double length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH);
                uint32_t argument = mode == TA_ELEMENTS_FILL ? 0 : (uint32_t)(mode == TA_ELEMENTS_PUSH ? k - length : k);
                got = ta_elements_set(state, driver, &(ta_elements_access){ta_elements_number(k), ta_elements_argument(state, driver, argument),
                    ta_elements_step(mode, TA_ELEMENTS_STORED), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_STORED:
                if (!ta_elements_written(state, at.value)) return false;
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                at.phase = TA_ELEMENTS_STORE;
                continue;

            /* Set(O, "length", the new length, true), then the answer: shift's first element, else the length. */
            case TA_ELEMENTS_LENGTH_SET: {
                double length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH);
                double size = mode == TA_ELEMENTS_SHIFT ? (length > 0 ? length - 1 : 0) : length + ta_elements_arguments(state, driver);
                locals[TA_ELEMENTS_TO] = ta_elements_number(size);
                got = ta_elements_set(state, driver, &(ta_elements_access){ta_pack_value(TA_STRING, TA_FIELD_LENGTH), ta_elements_number(size),
                    ta_elements_step(mode, TA_ELEMENTS_LENGTH_WRITTEN), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_LENGTH_WRITTEN:
                if (!ta_elements_written(state, at.value)) return false;
                return ta_driver_return(state, driver, mode == TA_ELEMENTS_SHIFT ? locals[TA_ELEMENTS_HELD] : locals[TA_ELEMENTS_TO]);

            /* includes (a Get of each), indexOf and lastIndexOf (HasProperty, then a Get). */
            case TA_ELEMENTS_SEARCH:
                if (k < 0 || k >= ta_elements_count(state, driver, TA_ELEMENTS_LENGTH)) return ta_driver_return(state, driver, ta_elements_miss(mode));
                if (mode == TA_ELEMENTS_INCLUDES) at.value = ta_pack_value(TA_BOOLEAN, 1);
                else {
                    got = ta_elements_has(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                        ta_elements_step(mode, TA_ELEMENTS_SEARCH_HAS), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                }
                /* fall through */
            case TA_ELEMENTS_SEARCH_HAS: {
                bool present;
                if (!ta_elements_truth(state, at.value, &present)) return false;
                locals[TA_ELEMENTS_HELD] = ta_pack_value(TA_BOOLEAN, present);
                if (!present) {
                    at.phase = TA_ELEMENTS_SEARCH_GOT;
                    continue;
                }
                got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_SEARCH_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_SEARCH_GOT: {
                /* SameValueZero for includes, IsStrictlyEqual for the others; an absent index matches nothing. */
                ta_search_match match = {.target = ta_elements_argument(state, driver, 0), .element = at.value, .includes = mode == TA_ELEMENTS_INCLUDES};
                bool present = locals[TA_ELEMENTS_HELD].bits == ta_pack_value(TA_BOOLEAN, 1).bits;
                if (present && !ta_array_search_equal(state, &match)) return false;
                if (present && match.equal) return ta_driver_return(state, driver, mode == TA_ELEMENTS_INCLUDES ? ta_pack_value(TA_BOOLEAN, 1) : ta_elements_number(k));
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(mode == TA_ELEMENTS_LAST_INDEX_OF ? k - 1 : k + 1);
                at.phase = TA_ELEMENTS_SEARCH;
                continue;
            }

            /* reverse: the pair lower = k and upper = len - k - 1, up to the middle; lower's value is
             * kept as the held value, upper's as the result. */
            case TA_ELEMENTS_PAIR:
                if (k >= locals[TA_ELEMENTS_TO].number) return ta_driver_return(state, driver, locals[TA_ELEMENTS_OBJECT]);
                locals[TA_ELEMENTS_COUNT] = ta_elements_number(0);
                got = ta_elements_has(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_LOWER_HAS), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_LOWER_HAS: {
                bool present;
                if (!ta_elements_truth(state, at.value, &present)) return false;
                at.value = undefined;
                if (present) {
                    locals[TA_ELEMENTS_COUNT] = ta_elements_number((double)TA_ELEMENTS_LOWER);
                    got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                        ta_elements_step(mode, TA_ELEMENTS_LOWER_GOT), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                }
            }
            /* fall through */
            case TA_ELEMENTS_LOWER_GOT:
                locals[TA_ELEMENTS_HELD] = at.value;
                got = ta_elements_has(state, driver, &(ta_elements_access){ta_elements_number(ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) - k - 1),
                    undefined, ta_elements_step(mode, TA_ELEMENTS_UPPER_HAS), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                /* fall through */
            case TA_ELEMENTS_UPPER_HAS: {
                bool present;
                if (!ta_elements_truth(state, at.value, &present)) return false;
                at.value = undefined;
                if (present) {
                    locals[TA_ELEMENTS_COUNT] = ta_elements_number(locals[TA_ELEMENTS_COUNT].number + (double)TA_ELEMENTS_UPPER);
                    got = ta_elements_get(state, driver, &(ta_elements_access){ta_elements_number(ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) - k - 1),
                        undefined, ta_elements_step(mode, TA_ELEMENTS_UPPER_GOT), &at.value});
                    if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                }
            }
            /* fall through */
            case TA_ELEMENTS_UPPER_GOT:
                locals[TA_ELEMENTS_RESULT] = at.value;
                at.value = ta_pack_value(TA_BOOLEAN, 1);
                /* fall through */
            case TA_ELEMENTS_PAIR_WRITTEN: {
                /* The pair's two writes in order, the first at lower: a Set of the other's value where
                 * the other exists, else a delete (both absent: none). */
                if (!ta_elements_written(state, at.value)) return false;
                unsigned flags = (unsigned)locals[TA_ELEMENTS_COUNT].number, done = flags / TA_ELEMENTS_WRITES;
                bool lower = flags & TA_ELEMENTS_LOWER, upper = flags & TA_ELEMENTS_UPPER;
                if (done >= ((lower || upper) ? 2u : 0u)) {
                    locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                    at.phase = TA_ELEMENTS_PAIR;
                    continue;
                }
                locals[TA_ELEMENTS_COUNT] = ta_elements_number((double)(flags + TA_ELEMENTS_WRITES));
                bool first = done == 0;
                double index = first ? k : ta_elements_count(state, driver, TA_ELEMENTS_LENGTH) - k - 1;
                ta_elements_access write = {ta_elements_number(index), first ? locals[TA_ELEMENTS_RESULT] : locals[TA_ELEMENTS_HELD],
                    ta_elements_step(mode, TA_ELEMENTS_PAIR_WRITTEN), &at.value};
                got = (first ? !upper : !lower) ? ta_elements_delete(state, driver, &write) : ta_elements_set(state, driver, &write);
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
                at.phase = TA_ELEMENTS_PAIR_WRITTEN;
                continue;
            }
            case TA_ELEMENTS_JOIN_SEP:
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
                    undefined, &locals[TA_ELEMENTS_HELD], 1, ta_elements_step(mode, TA_ELEMENTS_JOIN_SEP_GOT)});
            case TA_ELEMENTS_JOIN_SEP_GOT:
                locals[TA_ELEMENTS_HELD] = at.value;
                at.phase = TA_ELEMENTS_JOIN_NEXT;
                continue;
            case TA_ELEMENTS_JOIN_NEXT: {
                double length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH);
                if (k >= length) return ta_elements_joined(state, driver);
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ELEMENTS_OBJECT], ta_elements_number(k),
                    ta_elements_step(mode, TA_ELEMENTS_JOIN_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_JOIN_GOT: {
                uint8_t kind = ta_tag_kind(at.value.bits);
                if (kind == TA_VOID || kind == TA_NULL || (kind == TA_ARRAY && ta_elements_joining(state, at.value))) {
                    at.value = ta_pack_value(TA_STRING, (double)INT32_MIN);
                } else if (kind == TA_SYMBOL) {
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
                } else if (ta_object_type(kind)) {
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
                        undefined, &at.value, 1, ta_elements_step(mode, TA_ELEMENTS_JOIN_STR)});
                } else {
                    if (!ta_value_string(state, at.value)) return false;
                    at.value = ta_pack_value(TA_STRING, ta_pop(state));
                }
            }
            /* fall through */
            case TA_ELEMENTS_JOIN_STR:
                if (!ta_elements_store(state, &(ta_elements_entry){locals[TA_ELEMENTS_RESULT], k, at.value})) return false;
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                at.phase = TA_ELEMENTS_JOIN_NEXT;
                continue;
            case TA_ELEMENTS_METHOD_GOT: /* toString: Call(join, O), or Object.prototype.toString when join is not callable. */
                return ta_driver_call(state, driver, &(ta_driver_call_spec){
                    ta_callable(at.value) ? at.value : ta_pack_value(TA_NATIVE, TA_NATIVE_TOSTRING), locals[TA_ELEMENTS_OBJECT], NULL, 0,
                    ta_elements_step(mode, TA_ELEMENTS_JOIN_DONE)});
            case TA_ELEMENTS_LOCALE_NEXT: {
                double length = ta_elements_count(state, driver, TA_ELEMENTS_LENGTH);
                if (k >= length) {
                    ta_binary64 callee = ta_elements_field(state, driver, TA_ELEMENTS_FIRST);
                    ta_binary64 receiver = ta_elements_field(state, driver, TA_ELEMENTS_SECOND);
                    bool as_ctor = ta_elements_count(state, driver, TA_ELEMENTS_THIRD) != 0;
                    uint32_t argc = ta_elements_arguments(state, driver);
                    ta_binary64 call_args[2] = {locals[TA_ELEMENTS_RESULT], argc > 1 ? ta_elements_argument(state, driver, 1) : undefined};
                    ta_driver_call_spec spec = {callee, receiver, call_args, argc > 1 ? 2u : 1u, ta_elements_step(mode, TA_ELEMENTS_JOIN_DONE)};
                    return as_ctor ? ta_driver_construct(state, driver, &spec) : ta_driver_call(state, driver, &spec);
                }
                got = ta_elements_has(state, driver, &(ta_elements_access){ta_elements_number(k), undefined,
                    ta_elements_step(mode, TA_ELEMENTS_LOCALE_HAS), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_LOCALE_HAS: {
                bool present = false;
                if (!ta_elements_truth(state, at.value, &present)) return false;
                if (!present) {
                    locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                    at.phase = TA_ELEMENTS_LOCALE_NEXT;
                    continue;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ELEMENTS_OBJECT], ta_elements_number(k),
                    ta_elements_step(mode, TA_ELEMENTS_LOCALE_GOT), &at.value});
                if (got != TA_DRIVER_GET_VALUE) return ta_elements_ended(got);
            }
            /* fall through */
            case TA_ELEMENTS_LOCALE_GOT: {
                uint8_t kind = ta_tag_kind(at.value.bits);
                if (kind != TA_STRING && !ta_object_type(kind))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Language ID should be string or object");
                double out = locals[TA_ELEMENTS_TO].number;
                if (!ta_elements_store(state, &(ta_elements_entry){locals[TA_ELEMENTS_RESULT], out, at.value})) return false;
                locals[TA_ELEMENTS_TO] = ta_elements_number(out + 1);
                locals[TA_ELEMENTS_INDEX] = ta_elements_number(k + 1);
                at.phase = TA_ELEMENTS_LOCALE_NEXT;
                continue;
            }
            case TA_ELEMENTS_JOIN_DONE:
                return ta_driver_return(state, driver, at.value);
            default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
    }
}

bool ta_elements_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    return ta_elements_run(state, driver, (ta_elements_at){input->step / TA_ELEMENTS_PHASES, input->step % TA_ELEMENTS_PHASES, input->value});
}

/* The mode of a native this driver runs, or TA_ELEMENTS_MODES. */
static unsigned ta_elements_mode(uint32_t id)
{
    static const uint16_t natives[TA_ELEMENTS_MODES] = {
        [TA_ELEMENTS_REVERSE] = TA_NATIVE_PROTO_ARRAY_REVERSE, [TA_ELEMENTS_TO_REVERSED] = TA_NATIVE_ARRAY_TO_REVERSED,
        [TA_ELEMENTS_WITH] = TA_NATIVE_ARRAY_WITH, [TA_ELEMENTS_TO_SPLICED] = TA_NATIVE_PROTO_ARRAY_TOSPLICED,
        [TA_ELEMENTS_COPY_WITHIN] = TA_NATIVE_PROTO_ARRAY_COPYWITHIN, [TA_ELEMENTS_FILL] = TA_NATIVE_PROTO_ARRAY_FILL,
        [TA_ELEMENTS_UNSHIFT] = TA_NATIVE_PROTO_ARRAY_UNSHIFT, [TA_ELEMENTS_SHIFT] = TA_NATIVE_PROTO_ARRAY_SHIFT,
        [TA_ELEMENTS_PUSH] = TA_NATIVE_ARRAY_APPEND, [TA_ELEMENTS_INCLUDES] = TA_NATIVE_ARRAY_INCLUDES,
        [TA_ELEMENTS_INDEX_OF] = TA_NATIVE_ARRAY_INDEX_OF, [TA_ELEMENTS_LAST_INDEX_OF] = TA_NATIVE_ARRAY_LAST_INDEX_OF,
        [TA_ELEMENTS_JOIN] = TA_NATIVE_PROTO_ARRAY_JOIN, [TA_ELEMENTS_TO_STRING] = TA_NATIVE_PROTO_ARRAY_TOSTRING,
    };
    unsigned mode = 0;
    while (mode < TA_ELEMENTS_MODES && natives[mode] != id) ++mode;
    return mode;
}

/* Whether object holds an accessor under an index key: found; false with an error pending. An
 * array's accessors are marked on it (one under a name counts too). */
static bool ta_elements_index_accessor(ta_tinyscript_executor *state, ta_binary64 object, bool *found)
{
    *found = false;
    if (ta_tag_kind(object.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(object));
        *found = !array || array->has_own_accessors;
        return true;
    }
    ta_own_source data = {0};
    if (!ta_own_source_for(state, object, &data)) return false;
    if (data.byte_indices || data.string.units.length) return true; /* A typed array's or a String's indices are data. */
    for (uint32_t slot = 0; slot < data.named + data.slots && !*found; ++slot) {
        ta_map_pair item;
        if (!ta_own_slot_value(state, (ta_own_position){&data, slot}, &item)) return false;
        *found = item.key.type == TA_NUMBER && ta_tag_kind(item.value) == TA_ACCESSOR;
    }
    return true;
}

/* What a receiver's chain, from its prototype, holds: an index accessor, a Proxy. */
typedef struct { bool accessor, proxy; } ta_elements_chain;

/* The chain from parent, remembered as plain_chain when it holds neither (ta_elements_plain). */
static bool ta_elements_chain_of(ta_tinyscript_executor *state, ta_binary64 parent, ta_elements_chain *chain)
{
    *chain = (ta_elements_chain){false, false};
    ta_hot_state *hot = ta_hot(state);
    if (hot->plain_chain.parent == parent.bits && hot->plain_chain.epoch == hot->field_epoch) return true;
    for (ta_binary64 object = parent; ta_tag_kind(object.bits) != TA_NULL && !chain->proxy; object = ta_parent_ref(state, object)) {
        uint8_t holder = ta_tag_kind(object.bits);
        chain->proxy = ta_proxy_object(state, object) != NULL;
        if (chain->proxy || chain->accessor || (holder != TA_RECORD && holder != TA_ARRAY) || !(uint32_t)object.bits) continue;
        if (!ta_elements_index_accessor(state, object, &chain->accessor)) return false;
    }
    if (!chain->accessor && !chain->proxy) {
        hot->plain_chain.parent = parent.bits;
        hot->plain_chain.epoch = hot->field_epoch;
    }
    return true;
}

/* A method's mode and the record or array it runs on. */
typedef struct { unsigned mode; ta_binary64 receiver; } ta_elements_on;

/* Whether a step of the method can meet a getter: a length getter, or an index accessor on the
 * receiver or its chain (push reads only its chain's: the indices it writes are past the
 * receiver's). Looked for only once the program has defined an accessor. An object that inherits
 * from a Proxy stays the native's, which refuses it. */
static bool ta_elements_accessors(ta_tinyscript_executor *state, ta_elements_on on, bool *guest)
{
    ta_binary64 receiver = on.receiver;
    uint8_t kind = ta_tag_kind(receiver.bits);
    *guest = false;
    if (!state->hot.has_guest_accessors) return true;
    bool own = false;
    if (!(on.mode == TA_ELEMENTS_PUSH && kind == TA_ARRAY) && (uint32_t)receiver.bits && !ta_elements_index_accessor(state, receiver, &own))
        return false;
    ta_elements_chain chain;
    if (!ta_elements_chain_of(state, ta_parent_ref(state, receiver), &chain)) return false;
    if (chain.proxy) return true;
    *guest = own || chain.accessor;
    if (*guest || kind == TA_ARRAY) return true;
    ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &length}, &raw);
    *guest = ta_tag_kind(raw) == TA_ACCESSOR;
    return true;
}

bool ta_elements_getters(ta_tinyscript_executor *state, ta_binary64 object, bool *guest)
{
    uint8_t kind = ta_tag_kind(object.bits);
    *guest = false;
    if (kind != TA_RECORD && kind != TA_ARRAY) return true;
    return ta_elements_accessors(state, (ta_elements_on){TA_ELEMENTS_JOIN, object}, guest);
}

/* Whether join meets an element whose ToString can run guest code, or a getter. */
static bool ta_elements_join_guest(ta_tinyscript_executor *state, ta_binary64 receiver, bool *guest)
{
    if (!ta_elements_accessors(state, (ta_elements_on){TA_ELEMENTS_JOIN, receiver}, guest)) return false;
    if (*guest) return true;
    const ta_array *array = ta_tag_kind(receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (array && array->elements.dense) {
        *guest = ta_elements_text_guest(state, array);
        return true;
    }
    ta_own_source data = {0};
    if (!ta_own_source_for(state, receiver, &data)) return false;
    for (uint32_t slot = 0; slot < data.named + data.slots && !*guest; ++slot) {
        ta_map_pair item;
        if (!ta_own_slot_value(state, (ta_own_position){&data, slot}, &item)) return false;
        *guest = item.key.type == TA_NUMBER && ta_text_guest(state, (ta_binary64){.bits = item.value});
    }
    return true;
}

/* Whether a call of the method on receiver runs guest code the array native refuses, so that it runs
 * here from its start, before the native could run any (its replay would, and running it again
 * here would repeat it): a Proxy receiver, a getter it meets, join's element whose ToString is
 * guest code, or toString's join that is a getter, a function of the program's, or the built-in
 * join that would run here. */
static bool ta_elements_guest(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *guest)
{
    unsigned mode = ta_elements_mode(call->id);
    ta_binary64 receiver = call->frame[0];
    uint8_t kind = ta_tag_kind(receiver.bits);
    *guest = ta_proxy_object(state, receiver) != NULL;
    if (*guest || (kind != TA_RECORD && kind != TA_ARRAY)) return true;
    /* fill of a typed array with an object: each Set converts it, which may be guest code. */
    *guest = mode == TA_ELEMENTS_FILL && call->count && ta_object_type(ta_tag_kind(call->frame[2].bits)) && ta_elements_typed(state, receiver);
    if (*guest) return true;
    if (mode == TA_ELEMENTS_JOIN) return ta_elements_join_guest(state, receiver, guest);
    if (mode != TA_ELEMENTS_TO_STRING) return ta_elements_accessors(state, (ta_elements_on){mode, receiver}, guest);
    ta_key key = ta_native_key(TA_NATIVE_PROTO_ARRAY_JOIN);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw);
    if (raw == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ARRAY_JOIN).bits) return ta_elements_join_guest(state, receiver, guest);
    *guest = ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == TA_FUNCTION;
    return true;
}

static bool ta_elements_launch(ta_tinyscript_executor *state, const ta_iterator_method *call, unsigned mode)
{
    ta_binary64 zero = ta_elements_number(0), undefined = ta_pack_value(TA_VOID, 0);
    const ta_binary64 fields[TA_ELEMENTS_ARGUMENTS] = {zero, zero, zero, zero};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_ELEMENTS_ARGUMENTS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_elements_store(state, &(ta_elements_entry){record, TA_ELEMENTS_ARGUMENTS + i, call->frame[2 + i]})) return false;
    state->hot.value_count = call->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ELEMENTS_OBJECT - 1] = call->frame[0], [TA_ELEMENTS_RECORD - 1] = record, [TA_ELEMENTS_RESULT - 1] = undefined,
        [TA_ELEMENTS_INDEX - 1] = zero, [TA_ELEMENTS_HELD - 1] = undefined, [TA_ELEMENTS_TO - 1] = zero, [TA_ELEMENTS_COUNT - 1] = zero,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ELEMENTS, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_elements_step(mode, TA_ELEMENTS_START));
    return true;
}

bool ta_elements_restart(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    return ta_elements_launch(state, call, ta_elements_mode(call->id));
}

bool ta_elements_locales_start(ta_tinyscript_executor *state, const ta_locales_request *request)
{
    ta_binary64 zero = ta_elements_number(0), undefined = ta_pack_value(TA_VOID, 0);
    const ta_binary64 fields[TA_ELEMENTS_ARGUMENTS] = {zero, request->frame[1], request->frame[0], ta_elements_number(request->construct ? 1 : 0)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_ELEMENTS_ARGUMENTS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    for (uint32_t i = 0; i < request->count; ++i)
        if (!ta_elements_store(state, &(ta_elements_entry){record, TA_ELEMENTS_ARGUMENTS + i, request->frame[2 + i]})) return false;
    state->hot.value_count = request->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ELEMENTS_OBJECT - 1] = request->frame[2], [TA_ELEMENTS_RECORD - 1] = record, [TA_ELEMENTS_RESULT - 1] = undefined,
        [TA_ELEMENTS_INDEX - 1] = zero, [TA_ELEMENTS_HELD - 1] = undefined, [TA_ELEMENTS_TO - 1] = zero, [TA_ELEMENTS_COUNT - 1] = zero,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ELEMENTS, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_elements_step(TA_ELEMENTS_LOCALES, TA_ELEMENTS_START));
    return true;
}

bool ta_elements_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven)
{
    unsigned mode = ta_elements_mode(call->id);
    *driven = false;
    if (mode == TA_ELEMENTS_MODES) return true;
    if (!ta_elements_guest(state, call, driven)) return false;
    if (!*driven) return true;
    *driven = false;
    if (!ta_elements_launch(state, call, mode)) return false;
    *driven = true;
    return true;
}
