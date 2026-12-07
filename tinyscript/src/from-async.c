/* Array.fromAsync(items, mapper, thisArg) (ECMA-262 sec-array.fromasync) on the driver
 * TA_DRIVER_FROM_ASYNC (docs/native-drivers.md). An async built-in: it answers a promise at once,
 * and every abrupt completion rejects that promise rather than throwing. Each Await ends the
 * driver's run (ta_promise_await_driver): the awaited value's reaction starts the driver again from
 * its operands, the settled value last. Every read that can meet guest code is ta_driver_get, every
 * call a request. A sync iterator is stepped as CreateAsyncFromSyncIterator would step it: each
 * value awaited, a rejected value closing the iterator unless it was done. */
#include "runtime.h"

/* The operands: the promise answered, the record below, the iterator and its next method, the
 * array made, the index k; the value an await settled with is the last. */
enum { TA_FROMASYNC_PROMISE = 1, TA_FROMASYNC_RECORD, TA_FROMASYNC_ITERATOR, TA_FROMASYNC_NEXT, TA_FROMASYNC_TARGET, TA_FROMASYNC_INDEX,
       TA_FROMASYNC_SETTLED };
/* The record, an internal array: the constructor (this), the mapper, thisArg, the items (an
 * array-like's object), an array-like's length, the mode, whether a run has suspended (a later run
 * answers undefined to its promise job), the exception a close rethrows, the iterator result being
 * read, a sync result's done, and the object a construction made when it returns none. */
enum { TA_FROMASYNC_CONSTRUCTOR, TA_FROMASYNC_MAPPER, TA_FROMASYNC_THIS, TA_FROMASYNC_ITEMS, TA_FROMASYNC_LENGTH, TA_FROMASYNC_MODE,
       TA_FROMASYNC_RESUMED, TA_FROMASYNC_THROWN, TA_FROMASYNC_RESULT, TA_FROMASYNC_DONE, TA_FROMASYNC_RECEIVER, TA_FROMASYNC_FIELDS };
enum { TA_FROMASYNC_ASYNC, TA_FROMASYNC_SYNC, TA_FROMASYNC_LIKE };
/* The phases: the start; @@asyncIterator and @@iterator read; the iterator, its next; the
 * construction; next's result; a sync result's done and value; an async result's done and value; the
 * mapper's call; the element defined; length set; the close's return read and its call; an
 * array-like's length, its ToNumber, its construction and an element read. Then each await's
 * attachment, fulfilment and rejection. */
enum {
    TA_FROMASYNC_START = 1, TA_FROMASYNC_ASYNC_METHOD, TA_FROMASYNC_SYNC_METHOD, TA_FROMASYNC_GOT_ITERATOR, TA_FROMASYNC_GOT_NEXT,
    TA_FROMASYNC_CONSTRUCTED, TA_FROMASYNC_STEPPED, TA_FROMASYNC_SYNC_DONE, TA_FROMASYNC_SYNC_VALUE, TA_FROMASYNC_RESULT_DONE,
    TA_FROMASYNC_RESULT_VALUE, TA_FROMASYNC_MAPPED, TA_FROMASYNC_DEFINED, TA_FROMASYNC_LENGTH_SET, TA_FROMASYNC_CLOSE_METHOD,
    TA_FROMASYNC_CLOSE_CALLED, TA_FROMASYNC_LIKE_LENGTH, TA_FROMASYNC_LIKE_NUMBER, TA_FROMASYNC_LIKE_CONSTRUCTED, TA_FROMASYNC_LIKE_GOT,
    TA_FROMASYNC_AWAITS
};
/* What an await waits for: an async next's result, a sync result's value, the mapper's result, the
 * close's result, an array-like's element and its mapped value. */
enum { TA_FROMASYNC_AWAIT_RESULT, TA_FROMASYNC_AWAIT_VALUE, TA_FROMASYNC_AWAIT_MAPPED, TA_FROMASYNC_AWAIT_CLOSE,
       TA_FROMASYNC_AWAIT_LIKE_VALUE, TA_FROMASYNC_AWAIT_LIKE_MAPPED };
enum { TA_FROMASYNC_ATTACHED, TA_FROMASYNC_FULFILLED, TA_FROMASYNC_REJECTED, TA_FROMASYNC_OUTCOMES };

static ta_binary64 ta_fromasync_number(double number)
{
    return (ta_binary64){.number = number};
}

static ta_binary64 ta_fromasync_key(int32_t reference)
{
    return ta_pack_value(TA_STRING, reference);
}

static ta_binary64 ta_fromasync_field(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_FROMASYNC_RECORD]));
    return (ta_binary64){.bits = array && field < array->length ? ta_array_element(state, array, field) : ta_tag_prefix(TA_VOID)};
}

/* An element stored in a list at an index. */
typedef struct { ta_binary64 list; double index; ta_binary64 value; } ta_fromasync_entry;

static bool ta_fromasync_store(ta_tinyscript_executor *state, const ta_fromasync_entry *entry)
{
    if (!ta_push_slot(state, entry->list) || !ta_push_slot(state, ta_fromasync_number(entry->index)) || !ta_push_slot(state, entry->value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

typedef struct { unsigned field; ta_binary64 value; } ta_fromasync_set;

static bool ta_fromasync_set_field(ta_tinyscript_executor *state, const ta_frame *driver, ta_fromasync_set set)
{
    return ta_fromasync_store(state, &(ta_fromasync_entry){driver->locals[TA_FROMASYNC_RECORD], set.field, set.value});
}

static unsigned ta_fromasync_mode(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return (unsigned)ta_fromasync_field(state, driver, TA_FROMASYNC_MODE).number;
}

static bool ta_fromasync_resumed(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_fromasync_field(state, driver, TA_FROMASYNC_RESUMED).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* The promise settled, and the run's answer: the promise on the first run, undefined on a run a
 * promise job started. */
typedef struct { ta_binary64 value; bool rejected; } ta_fromasync_settle;

static bool ta_fromasync_finish_run(ta_tinyscript_executor *state, ta_frame *driver, const ta_fromasync_settle *settle)
{
    ta_binary64 promise = driver->locals[TA_FROMASYNC_PROMISE];
    if (!ta_promise_conclude(state, &(ta_promise_conclusion){promise, settle->value, settle->rejected})) return false;
    return ta_driver_return(state, driver, ta_fromasync_resumed(state, driver) ? ta_pack_value(TA_VOID, 0) : promise);
}

static bool ta_fromasync_reject(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    return ta_fromasync_finish_run(state, driver, &(ta_fromasync_settle){value, true});
}

static bool ta_fromasync_fail(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_error *error)
{
    ta_binary64 value;
    return ta_iterate_error_value(state, error, &value) && ta_fromasync_reject(state, driver, value);
}

/* The run ends while an await is pending: the first answers the promise, a later one undefined. */
static bool ta_fromasync_suspend(ta_tinyscript_executor *state, ta_frame *driver)
{
    if (ta_fromasync_resumed(state, driver)) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_RESUMED, ta_pack_value(TA_BOOLEAN, 1)})) return false;
    return ta_driver_return(state, driver, driver->locals[TA_FROMASYNC_PROMISE]);
}

/* Await(value) for one of the awaits. */
typedef struct { ta_binary64 value; unsigned kind; } ta_fromasync_wait;

static bool ta_fromasync_await(ta_tinyscript_executor *state, ta_frame *driver, const ta_fromasync_wait *wait)
{
    ta_binary64 saved[TA_DRIVER_SLOTS - 2];
    for (unsigned i = 0; i < TA_DRIVER_SLOTS - 2; ++i) saved[i] = driver->locals[1 + i];
    uint32_t base = TA_FROMASYNC_AWAITS + wait->kind * TA_FROMASYNC_OUTCOMES;
    bool waiting = false;
    if (!ta_promise_await_driver(state, driver, &(ta_driver_await_spec){wait->value, saved, TA_DRIVER_FROM_ASYNC,
            base + TA_FROMASYNC_FULFILLED, base + TA_FROMASYNC_REJECTED, base + TA_FROMASYNC_ATTACHED, &waiting})) return false;
    return waiting || ta_fromasync_suspend(state, driver);
}

/* Where a step goes on: its phase and the value it takes. */
typedef struct { unsigned phase; ta_binary64 value; } ta_fromasync_at;

static bool ta_fromasync_on(ta_tinyscript_executor *state, ta_frame *driver, ta_fromasync_at at);

/* Get(object, key): the value now goes on at the phase; a getter or a proxy's trap is a request. */
typedef struct { ta_binary64 object, key; unsigned phase; } ta_fromasync_read;

static bool ta_fromasync_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_fromasync_read *read)
{
    ta_binary64 value;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){read->object, read->key, read->phase, &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_fromasync_on(state, driver, (ta_fromasync_at){read->phase, value});
}

static bool ta_fromasync_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* AsyncIteratorClose (or, for a sync iterator, IteratorClose) with a throw completion: return read
 * and called, what either does dropped, and the promise rejected with the exception. */
static bool ta_fromasync_close(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_THROWN, error})) return false;
    return ta_fromasync_get(state, driver, &(ta_fromasync_read){driver->locals[TA_FROMASYNC_ITERATOR],
        ta_fromasync_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), TA_FROMASYNC_CLOSE_METHOD});
}

/* An abrupt completion of the mapper or the define: the iterator closed, an array-like's rejected. */
static bool ta_fromasync_abrupt(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    if (ta_fromasync_mode(state, driver) == TA_FROMASYNC_LIKE) return ta_fromasync_reject(state, driver, error);
    return ta_fromasync_close(state, driver, error);
}

static bool ta_fromasync_makes_array(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_from_makes_array(ta_fromasync_field(state, driver, TA_FROMASYNC_CONSTRUCTOR));
}

/* The iteration's next step: next called, or an array-like's next element read. */
static bool ta_fromasync_step(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    if (ta_fromasync_mode(state, driver) == TA_FROMASYNC_LIKE) {
        if (locals[TA_FROMASYNC_INDEX].number >= ta_fromasync_field(state, driver, TA_FROMASYNC_LENGTH).number)
            return ta_fromasync_on(state, driver, (ta_fromasync_at){TA_FROMASYNC_LENGTH_SET, ta_pack_value(TA_VOID, 0)});
        return ta_fromasync_get(state, driver, &(ta_fromasync_read){ta_fromasync_field(state, driver, TA_FROMASYNC_ITEMS),
            locals[TA_FROMASYNC_INDEX], TA_FROMASYNC_LIKE_GOT});
    }
    if (!ta_callable(locals[TA_FROMASYNC_NEXT])) return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's next is not a function"});
    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_FROMASYNC_NEXT], locals[TA_FROMASYNC_ITERATOR], NULL, 0,
        TA_FROMASYNC_STEPPED});
}

/* The iteration is done: Set(A, "length", k, true) unless A is the array made here, then A. */
static bool ta_fromasync_done(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    if (ta_fromasync_makes_array(state, driver))
        return ta_fromasync_finish_run(state, driver, &(ta_fromasync_settle){locals[TA_FROMASYNC_TARGET], false});
    const ta_binary64 arguments[3] = {locals[TA_FROMASYNC_TARGET], ta_fromasync_key(TA_FIELD_LENGTH), locals[TA_FROMASYNC_INDEX]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET), ta_pack_value(TA_VOID, 0),
        arguments, 3, TA_FROMASYNC_LENGTH_SET});
}

/* CreateDataPropertyOrThrow(A, k, value): appended to the array made here, else Reflect.defineProperty. */
static bool ta_fromasync_define(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_binary64 *locals = driver->locals;
    if (ta_fromasync_makes_array(state, driver)) {
        if (!ta_fromasync_store(state, &(ta_fromasync_entry){locals[TA_FROMASYNC_TARGET], locals[TA_FROMASYNC_INDEX].number, value})) return false;
        locals[TA_FROMASYNC_INDEX].number += 1;
        return ta_fromasync_step(state, driver);
    }
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
        .values = {[TA_DESC_VALUE] = value, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    if (!ta_descriptor_object(state, &input)) return false;
    const ta_binary64 arguments[3] = {locals[TA_FROMASYNC_TARGET], locals[TA_FROMASYNC_INDEX], ta_pop_slot(state)};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_FROMASYNC_DEFINED});
}

/* A value taken: the mapper called with it and k, or the value defined. */
static bool ta_fromasync_map(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_binary64 mapper = ta_fromasync_field(state, driver, TA_FROMASYNC_MAPPER);
    if (ta_tag_kind(mapper.bits) == TA_VOID) return ta_fromasync_define(state, driver, value);
    const ta_binary64 arguments[2] = {value, driver->locals[TA_FROMASYNC_INDEX]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){mapper, ta_fromasync_field(state, driver, TA_FROMASYNC_THIS), arguments, 2,
        TA_FROMASYNC_MAPPED});
}

/* A = Construct(C) for an iterator, Construct(C, « len ») for an array-like (count 1); ArrayCreate
 * when C is no constructor. */
typedef struct { unsigned phase; ta_binary64 length; uint32_t count; } ta_fromasync_make;

static bool ta_fromasync_construct(ta_tinyscript_executor *state, ta_frame *driver, const ta_fromasync_make *make)
{
    ta_binary64 constructor = ta_fromasync_field(state, driver, TA_FROMASYNC_CONSTRUCTOR);
    driver->locals[TA_FROMASYNC_INDEX] = ta_fromasync_number(0);
    if (ta_from_makes_array(constructor)) {
        if (make->count && make->length.number > 4294967295.0)
            return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_RANGEERROR, "Invalid array length"});
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        driver->locals[TA_FROMASYNC_TARGET] = ta_pack_value(TA_ARRAY, ta_pop(state));
        return ta_fromasync_step(state, driver);
    }
    if (!ta_construct_receiver(state, constructor, constructor)) return false;
    ta_binary64 receiver = ta_pop_slot(state);
    if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_RECEIVER, receiver})) return false;
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, receiver, &make->length, make->count, make->phase});
}

/* An array-like's length: ToLength, then the array made. */
static bool ta_fromasync_length(ta_tinyscript_executor *state, ta_frame *driver, double number)
{
    double length = number != number || number <= 0 ? 0 : ta_round_integral(TA_OP_F64_TRUNC, number);
    if (length > 9007199254740991.0) length = 9007199254740991.0;
    ta_binary64 value = ta_fromasync_number(length);
    if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_LENGTH, value})) return false;
    return ta_fromasync_construct(state, driver, &(ta_fromasync_make){TA_FROMASYNC_LIKE_CONSTRUCTED, value, 1});
}

/* GetMethod's value: undefined for undefined and null; a TypeError for another that is not callable. */
static bool ta_fromasync_method(ta_binary64 value, bool *absent)
{
    uint8_t kind = ta_tag_kind(value.bits);
    *absent = kind == TA_VOID || kind == TA_NULL;
    return *absent || ta_callable(value);
}

static bool ta_fromasync_on(ta_tinyscript_executor *state, ta_frame *driver, ta_fromasync_at at)
{
    ta_binary64 *locals = driver->locals, value = at.value, undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 items = ta_fromasync_field(state, driver, TA_FROMASYNC_ITEMS);
    uint8_t kind = ta_tag_kind(value.bits);
    bool absent;
    switch (at.phase) {
        case TA_FROMASYNC_START: {
            ta_binary64 mapper = ta_fromasync_field(state, driver, TA_FROMASYNC_MAPPER);
            if (ta_tag_kind(mapper.bits) != TA_VOID && !ta_callable(mapper))
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Array.fromAsync: the mapper is not a function"});
            uint8_t type = ta_tag_kind(items.bits);
            if (type == TA_VOID || type == TA_NULL)
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Array.fromAsync: items is null or undefined"});
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){items, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ASYNCITERATOR),
                TA_FROMASYNC_ASYNC_METHOD});
        }
        case TA_FROMASYNC_ASYNC_METHOD: case TA_FROMASYNC_SYNC_METHOD: {
            bool sync = at.phase == TA_FROMASYNC_SYNC_METHOD;
            if (!ta_fromasync_method(value, &absent))
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Array.fromAsync: the iterator method is not a function"});
            if (absent && !sync)
                return ta_fromasync_get(state, driver, &(ta_fromasync_read){items, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    TA_FROMASYNC_SYNC_METHOD});
            if (absent) { /* An array-like: ToObject, then its length. */
                if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_MODE, ta_fromasync_number(TA_FROMASYNC_LIKE)})) return false;
                if (!ta_object_type(ta_tag_kind(items.bits))) {
                    if (!ta_box_object(state, items, TA_BOX_TO_OBJECT)) return false;
                    items = ta_pop_slot(state);
                    if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_ITEMS, items})) return false;
                }
                return ta_fromasync_get(state, driver, &(ta_fromasync_read){items, ta_fromasync_key(TA_FIELD_LENGTH), TA_FROMASYNC_LIKE_LENGTH});
            }
            if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_MODE,
                    ta_fromasync_number(sync ? TA_FROMASYNC_SYNC : TA_FROMASYNC_ASYNC)})) return false;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, items, NULL, 0, TA_FROMASYNC_GOT_ITERATOR});
        }
        case TA_FROMASYNC_GOT_ITERATOR:
            if (!ta_object_type(kind))
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Result of the iterator method is not an object"});
            locals[TA_FROMASYNC_ITERATOR] = value;
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){value, ta_fromasync_key(TA_FIELD_NEXT), TA_FROMASYNC_GOT_NEXT});
        case TA_FROMASYNC_GOT_NEXT:
            locals[TA_FROMASYNC_NEXT] = value;
            return ta_fromasync_construct(state, driver, &(ta_fromasync_make){TA_FROMASYNC_CONSTRUCTED, undefined, 0});
        case TA_FROMASYNC_CONSTRUCTED: case TA_FROMASYNC_LIKE_CONSTRUCTED:
            locals[TA_FROMASYNC_TARGET] = ta_object_type(kind) ? value : ta_fromasync_field(state, driver, TA_FROMASYNC_RECEIVER);
            return ta_fromasync_step(state, driver);
        case TA_FROMASYNC_STEPPED:
            if (ta_fromasync_mode(state, driver) == TA_FROMASYNC_ASYNC)
                return ta_fromasync_await(state, driver, &(ta_fromasync_wait){value, TA_FROMASYNC_AWAIT_RESULT});
            if (!ta_object_type(kind))
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator result is not an object"});
            if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_RESULT, value})) return false;
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){value, ta_fromasync_key(TA_FIELD_DONE), TA_FROMASYNC_SYNC_DONE});
        case TA_FROMASYNC_SYNC_DONE: { /* AsyncFromSyncIteratorContinuation: done, then the value, which is awaited. */
            bool done;
            if (!ta_fromasync_truth(state, value, &done) ||
                !ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_DONE, ta_pack_value(TA_BOOLEAN, done)})) return false;
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){ta_fromasync_field(state, driver, TA_FROMASYNC_RESULT),
                ta_fromasync_key(TA_FIELD_VALUE), TA_FROMASYNC_SYNC_VALUE});
        }
        case TA_FROMASYNC_SYNC_VALUE: return ta_fromasync_await(state, driver, &(ta_fromasync_wait){value, TA_FROMASYNC_AWAIT_VALUE});
        case TA_FROMASYNC_RESULT_DONE: {
            bool done;
            if (!ta_fromasync_truth(state, value, &done)) return false;
            if (done) return ta_fromasync_done(state, driver);
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){ta_fromasync_field(state, driver, TA_FROMASYNC_RESULT),
                ta_fromasync_key(TA_FIELD_VALUE), TA_FROMASYNC_RESULT_VALUE});
        }
        case TA_FROMASYNC_RESULT_VALUE: return ta_fromasync_map(state, driver, value);
        case TA_FROMASYNC_MAPPED:
            return ta_fromasync_await(state, driver, &(ta_fromasync_wait){value, ta_fromasync_mode(state, driver) == TA_FROMASYNC_LIKE ?
                TA_FROMASYNC_AWAIT_LIKE_MAPPED : TA_FROMASYNC_AWAIT_MAPPED});
        case TA_FROMASYNC_DEFINED: {
            bool defined;
            if (!ta_fromasync_truth(state, value, &defined)) return false;
            if (!defined) {
                ta_binary64 error;
                if (!ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Cannot define the array's element"}, &error)) return false;
                return ta_fromasync_abrupt(state, driver, error);
            }
            locals[TA_FROMASYNC_INDEX].number += 1;
            return ta_fromasync_step(state, driver);
        }
        case TA_FROMASYNC_LENGTH_SET: {
            if (kind == TA_VOID) return ta_fromasync_done(state, driver); /* An array-like's end. */
            bool set;
            if (!ta_fromasync_truth(state, value, &set)) return false;
            if (!set) return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Cannot set the array's length"});
            return ta_fromasync_finish_run(state, driver, &(ta_fromasync_settle){locals[TA_FROMASYNC_TARGET], false});
        }
        case TA_FROMASYNC_CLOSE_METHOD:
            if (!ta_fromasync_method(value, &absent) || absent)
                return ta_fromasync_reject(state, driver, ta_fromasync_field(state, driver, TA_FROMASYNC_THROWN));
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_FROMASYNC_ITERATOR], NULL, 0, TA_FROMASYNC_CLOSE_CALLED});
        case TA_FROMASYNC_CLOSE_CALLED:
            if (ta_fromasync_mode(state, driver) == TA_FROMASYNC_ASYNC)
                return ta_fromasync_await(state, driver, &(ta_fromasync_wait){value, TA_FROMASYNC_AWAIT_CLOSE});
            return ta_fromasync_reject(state, driver, ta_fromasync_field(state, driver, TA_FROMASYNC_THROWN));
        case TA_FROMASYNC_LIKE_LENGTH: /* ToNumber: an object's is Number(value), a request. */
            if (kind == TA_NUMBER) return ta_fromasync_length(state, driver, value.number);
            if (ta_object_type(kind))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER), undefined,
                    &value, 1, TA_FROMASYNC_LIKE_NUMBER});
            if (kind == TA_SYMBOL || kind == TA_BIGINT)
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Cannot convert the length to a number"});
            if (!ta_to_numeric(state, &value)) return false;
            return ta_fromasync_length(state, driver, value.number);
        case TA_FROMASYNC_LIKE_NUMBER: return ta_fromasync_length(state, driver, kind == TA_NUMBER ? value.number : 0);
        case TA_FROMASYNC_LIKE_GOT: return ta_fromasync_await(state, driver, &(ta_fromasync_wait){value, TA_FROMASYNC_AWAIT_LIKE_VALUE});
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* An await settled (or its attachment threw, as a rejection). */
typedef struct { unsigned kind; bool rejected; ta_binary64 value; } ta_fromasync_settled;

static bool ta_fromasync_awaited(ta_tinyscript_executor *state, ta_frame *driver, const ta_fromasync_settled *settled)
{
    ta_binary64 value = settled->value;
    bool done = ta_fromasync_field(state, driver, TA_FROMASYNC_DONE).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
    switch (settled->kind) {
        case TA_FROMASYNC_AWAIT_RESULT:
            if (settled->rejected) return ta_fromasync_reject(state, driver, value);
            if (!ta_object_type(ta_tag_kind(value.bits)))
                return ta_fromasync_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator result is not an object"});
            if (!ta_fromasync_set_field(state, driver, (ta_fromasync_set){TA_FROMASYNC_RESULT, value})) return false;
            return ta_fromasync_get(state, driver, &(ta_fromasync_read){value, ta_fromasync_key(TA_FIELD_DONE), TA_FROMASYNC_RESULT_DONE});
        case TA_FROMASYNC_AWAIT_VALUE: /* A sync iterator's rejected value closes it unless it was done. */
            if (settled->rejected) return done ? ta_fromasync_reject(state, driver, value) : ta_fromasync_close(state, driver, value);
            return done ? ta_fromasync_done(state, driver) : ta_fromasync_map(state, driver, value);
        case TA_FROMASYNC_AWAIT_MAPPED:
            return settled->rejected ? ta_fromasync_close(state, driver, value) : ta_fromasync_define(state, driver, value);
        case TA_FROMASYNC_AWAIT_CLOSE: return ta_fromasync_reject(state, driver, ta_fromasync_field(state, driver, TA_FROMASYNC_THROWN));
        case TA_FROMASYNC_AWAIT_LIKE_VALUE:
            return settled->rejected ? ta_fromasync_reject(state, driver, value) : ta_fromasync_map(state, driver, value);
        case TA_FROMASYNC_AWAIT_LIKE_MAPPED:
            return settled->rejected ? ta_fromasync_reject(state, driver, value) : ta_fromasync_define(state, driver, value);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_from_async_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    bool threw = input->how == TA_DRIVER_INPUT_THREW;
    if (input->step >= TA_FROMASYNC_AWAITS) {
        unsigned kind = (input->step - TA_FROMASYNC_AWAITS) / TA_FROMASYNC_OUTCOMES, outcome = (input->step - TA_FROMASYNC_AWAITS) % TA_FROMASYNC_OUTCOMES;
        if (outcome == TA_FROMASYNC_ATTACHED) {
            if (!threw) return ta_fromasync_suspend(state, driver); /* The reaction attached after a guest read. */
            return ta_fromasync_awaited(state, driver, &(ta_fromasync_settled){kind, true, input->value}); /* Await threw. */
        }
        return ta_fromasync_awaited(state, driver, &(ta_fromasync_settled){kind, outcome == TA_FROMASYNC_REJECTED,
            driver->locals[TA_FROMASYNC_SETTLED]});
    }
    if (threw) {
        switch (input->step) {
            case TA_FROMASYNC_CLOSE_METHOD: case TA_FROMASYNC_CLOSE_CALLED: /* The close's own throw is dropped. */
                return ta_fromasync_reject(state, driver, ta_fromasync_field(state, driver, TA_FROMASYNC_THROWN));
            case TA_FROMASYNC_MAPPED: case TA_FROMASYNC_DEFINED: return ta_fromasync_abrupt(state, driver, input->value);
            default: return ta_fromasync_reject(state, driver, input->value);
        }
    }
    return ta_fromasync_on(state, driver, (ta_fromasync_at){input->step, input->value});
}

bool ta_from_async_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 items = call->count ? call->frame[2] : undefined, mapper = call->count > 1 ? call->frame[3] : undefined;
    ta_binary64 option = call->count > 2 ? call->frame[4] : undefined;
    if (!ta_promise_make(state)) return false; /* Kept on the stack while the record is made. */
    ta_binary64 promise = *ta_peek(state, 0);
    const ta_binary64 fields[TA_FROMASYNC_FIELDS] = {
        [TA_FROMASYNC_CONSTRUCTOR] = call->frame[0], [TA_FROMASYNC_MAPPER] = mapper, [TA_FROMASYNC_THIS] = option,
        [TA_FROMASYNC_ITEMS] = items, [TA_FROMASYNC_LENGTH] = ta_fromasync_number(0), [TA_FROMASYNC_MODE] = ta_fromasync_number(TA_FROMASYNC_ASYNC),
        [TA_FROMASYNC_RESUMED] = ta_pack_value(TA_BOOLEAN, 0), [TA_FROMASYNC_THROWN] = undefined, [TA_FROMASYNC_RESULT] = undefined,
        [TA_FROMASYNC_DONE] = ta_pack_value(TA_BOOLEAN, 0), [TA_FROMASYNC_RECEIVER] = undefined,
    };
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_FROMASYNC_FIELDS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    state->hot.value_count = call->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_FROMASYNC_PROMISE - 1] = promise, [TA_FROMASYNC_RECORD - 1] = record, [TA_FROMASYNC_ITERATOR - 1] = undefined,
        [TA_FROMASYNC_NEXT - 1] = undefined, [TA_FROMASYNC_TARGET - 1] = undefined, [TA_FROMASYNC_INDEX - 1] = ta_fromasync_number(0),
        [TA_FROMASYNC_SETTLED - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_FROM_ASYNC, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_FROMASYNC_START);
    return true;
}
