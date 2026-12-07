/* Iterator.zip and Iterator.zipKeyed (joint iteration) on the driver TA_DRIVER_ZIP
 * (docs/native-drivers.md). The start reads the options and the iterables, each iterator found by
 * GetIteratorFlattenable, and makes an iterator helper (TA_HELPER_ZIP) whose next and return run as
 * this driver again (IteratorZip's closure). Every read that can meet guest code is ta_driver_get,
 * every call a request; an abrupt completion closes the open iterators last first
 * (IteratorCloseAll). */
#include "runtime.h"

/* The zip's record, an internal array in the driver's first operand and in the helper's callback
 * slot: the mode; the iterators and their next methods two by two, pair 0 the iterator being read
 * (the iterables' or the padding's) while the helper is made, then null, and a pair whose iterator
 * is null closed or done; the padding; zipKeyed's keys (undefined for zip); a round's results; the
 * padding option; zipKeyed's own keys of the iterables; the helper, once made. */
enum { TA_ZIP_MODE, TA_ZIP_ITERS, TA_ZIP_PADDING, TA_ZIP_KEYS, TA_ZIP_RESULTS, TA_ZIP_OPTION, TA_ZIP_OWN, TA_ZIP_HELPER, TA_ZIP_FIELDS };
enum { TA_ZIP_SHORTEST, TA_ZIP_LONGEST, TA_ZIP_STRICT };
/* The operands: the record, the iterables, the options, a value being read (a result, an object
 * whose iterator is taken, an iterator closed), an index (of an own key, a padding, an iterator), the
 * exception IteratorCloseAll rethrows. */
enum { TA_ZIP_RECORD = 1, TA_ZIP_ITERABLES, TA_ZIP_OPTIONS, TA_ZIP_VALUE, TA_ZIP_INDEX, TA_ZIP_THROWN };
/* The phases. The start: the mode and the padding read; GetIterator of the iterables (or of the
 * padding, the flag set): @@iterator, the iterator, its next; the step of pair 0: the result, done,
 * value; GetIteratorFlattenable: @@iterator, the iterator, its next; zipKeyed: the own keys, a key's
 * descriptor, its enumerable, its value, a padding's value; the padding iterator's close. The
 * helper: its next and return entered, a round's next's result, done, value; strict's check of the others: the result, done;
 * IteratorCloseAll (the flag set for a throw completion): return's read, its call. */
enum {
    TA_ZIP_START = 1, TA_ZIP_MODE_GOT, TA_ZIP_PADDING_GOT, TA_ZIP_GET_METHOD, TA_ZIP_GET_ITERATOR, TA_ZIP_GET_NEXT,
    TA_ZIP_SOURCE_RESULT, TA_ZIP_SOURCE_DONE, TA_ZIP_SOURCE_VALUE, TA_ZIP_FLAT_METHOD, TA_ZIP_FLAT_ITERATOR, TA_ZIP_FLAT_NEXT,
    TA_ZIP_OWN_KEYS, TA_ZIP_KEY_DESCRIPTOR, TA_ZIP_KEY_ENUMERABLE, TA_ZIP_KEY_VALUE, TA_ZIP_PAD_VALUE, TA_ZIP_PAD_CLOSE_METHOD,
    TA_ZIP_PAD_CLOSED, TA_ZIP_NEXT, TA_ZIP_RETURN, TA_ZIP_STEP_RESULT, TA_ZIP_STEP_DONE, TA_ZIP_STEP_VALUE, TA_ZIP_STRICT_RESULT, TA_ZIP_STRICT_DONE,
    TA_ZIP_CLOSE_METHOD, TA_ZIP_CLOSED, TA_ZIP_PHASES
};

static uint32_t ta_zip_step(unsigned phase, bool flag)
{
    return phase + (flag ? TA_ZIP_PHASES : 0);
}

static ta_binary64 ta_zip_number(double number)
{
    return (ta_binary64){.number = number};
}

static ta_binary64 ta_zip_field_key(int32_t reference)
{
    return ta_pack_value(TA_STRING, reference);
}

static ta_binary64 ta_zip_element(ta_tinyscript_executor *state, ta_binary64 list, double index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return (ta_binary64){.bits = array && index < array->length ? ta_array_element(state, array, index) : ta_tag_prefix(TA_VOID)};
}

static double ta_zip_length(ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return array ? array->length : 0;
}

/* A list's element stored at an index (its length appends). */
typedef struct { ta_binary64 list; double index; ta_binary64 value; } ta_zip_entry;

static bool ta_zip_store(ta_tinyscript_executor *state, const ta_zip_entry *entry)
{
    if (!ta_push_slot(state, entry->list) || !ta_push_slot(state, ta_zip_number(entry->index)) || !ta_push_slot(state, entry->value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

static bool ta_zip_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    return ta_zip_store(state, &(ta_zip_entry){list, ta_zip_length(state, list), value});
}

static bool ta_zip_new_list(ta_tinyscript_executor *state, ta_binary64 *list)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *list = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

static ta_binary64 ta_zip_field(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    return ta_zip_element(state, driver->locals[TA_ZIP_RECORD], field);
}

static bool ta_zip_set(ta_tinyscript_executor *state, const ta_frame *driver, const ta_zip_entry *field)
{
    return ta_zip_store(state, &(ta_zip_entry){driver->locals[TA_ZIP_RECORD], field->index, field->value});
}

/* The iterators made into the helper, pair 0 aside. */
static double ta_zip_count(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_zip_length(state, ta_zip_field(state, driver, TA_ZIP_ITERS)) / 2 - 1;
}

static ta_binary64 ta_zip_iterator(ta_tinyscript_executor *state, const ta_frame *driver, double pair)
{
    return ta_zip_element(state, ta_zip_field(state, driver, TA_ZIP_ITERS), 2 * pair);
}

/* The pair closed or done: its iterator null, so IteratorCloseAll passes it. */
static bool ta_zip_forget(ta_tinyscript_executor *state, const ta_frame *driver, double pair)
{
    return ta_zip_store(state, &(ta_zip_entry){ta_zip_field(state, driver, TA_ZIP_ITERS), 2 * pair, ta_pack_value(TA_NULL, 0)});
}

/* Call(next, iterator) of a pair, its outcome taken at the phase. */
typedef struct { double pair; unsigned phase; bool flag; } ta_zip_next;

static bool ta_zip_call_next(ta_tinyscript_executor *state, ta_frame *driver, const ta_zip_next *next)
{
    ta_binary64 iters = ta_zip_field(state, driver, TA_ZIP_ITERS);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_zip_element(state, iters, 2 * next->pair + 1),
        ta_zip_element(state, iters, 2 * next->pair), NULL, 0, ta_zip_step(next->phase, next->flag)});
}

/* The helper completed: its next answers done from now on. */
static void ta_zip_complete(ta_tinyscript_executor *state, const ta_frame *driver)
{
    uint64_t *slots = ta_iterator_helper_slots(state, ta_zip_field(state, driver, TA_ZIP_HELPER));
    if (slots) slots[TA_HELPER_STATE] = ta_zip_number(TA_HELPER_COMPLETED).bits;
}

static bool ta_zip_throw(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_zip_complete(state, driver);
    return ta_driver_throw(state, driver, value);
}

/* The helper's answer { value, done }: suspended at a yield, or completed when done. */
typedef struct { ta_binary64 value; bool done; } ta_zip_yielded;

static bool ta_zip_yield(ta_tinyscript_executor *state, ta_frame *driver, ta_zip_yielded yielded)
{
    if (yielded.done) ta_zip_complete(state, driver);
    else {
        uint64_t *slots = ta_iterator_helper_slots(state, ta_zip_field(state, driver, TA_ZIP_HELPER));
        if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        slots[TA_HELPER_STATE] = ta_zip_number(TA_HELPER_SUSPENDED_YIELD).bits;
    }
    if (!ta_iteration_result(state, yielded.value, yielded.done)) return false;
    return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* IteratorCloseAll from the pair below the index operand down: each open iterator's return read and
 * called. With a throw completion (throwing) what a close throws is dropped and the exception is
 * thrown at the end; with a normal one, the first a close throws becomes the exception, and the
 * helper otherwise answers done. */
static bool ta_zip_close_all(ta_tinyscript_executor *state, ta_frame *driver, bool throwing)
{
    ta_binary64 *locals = driver->locals;
    for (;;) {
        double pair = locals[TA_ZIP_INDEX].number - 1;
        if (pair < 0) break;
        locals[TA_ZIP_INDEX] = ta_zip_number(pair);
        ta_binary64 iterator = ta_zip_iterator(state, driver, pair);
        if (!ta_object_type(ta_tag_kind(iterator.bits))) continue;
        if (!ta_zip_forget(state, driver, pair)) return false;
        locals[TA_ZIP_VALUE] = iterator;
        ta_binary64 method;
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){iterator,
            ta_zip_field_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), ta_zip_step(TA_ZIP_CLOSE_METHOD, throwing), &method});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        uint8_t kind = ta_tag_kind(method.bits);
        if (kind == TA_VOID || kind == TA_NULL) continue;
        if (ta_callable(method))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){method, iterator, NULL, 0, ta_zip_step(TA_ZIP_CLOSED, throwing)});
        if (throwing) continue;
        if (!ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's return is not a function"},
                &locals[TA_ZIP_THROWN])) return false;
        throwing = true;
    }
    if (throwing) return ta_zip_throw(state, driver, locals[TA_ZIP_THROWN]);
    return ta_zip_yield(state, driver, (ta_zip_yielded){ta_pack_value(TA_VOID, 0), true});
}

/* IteratorCloseAll of every open iterator with a throw completion of the value. */
static bool ta_zip_abort(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    driver->locals[TA_ZIP_THROWN] = value;
    driver->locals[TA_ZIP_INDEX] = ta_zip_number(ta_zip_count(state, driver) + 1);
    return ta_zip_close_all(state, driver, true);
}

static bool ta_zip_fail(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_error *error)
{
    ta_binary64 value;
    return ta_iterate_error_value(state, error, &value) && ta_zip_abort(state, driver, value);
}

static bool ta_zip_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

static bool ta_zip_keyed(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_tag_kind(ta_zip_field(state, driver, TA_ZIP_KEYS).bits) == TA_ARRAY;
}

/* Whether a driver step's read gave its value now; else *going is what the step answers (true for a
 * request, false for a failure). */
static bool ta_zip_got(ta_driver_got got, bool *going)
{
    *going = got == TA_DRIVER_GET_REQUESTED;
    return got == TA_DRIVER_GET_VALUE;
}

/* Where a step goes on: its phase, its flag, and the value the phase takes (read or returned). */
typedef struct { unsigned phase; bool flag; ta_binary64 value; } ta_zip_at;

static bool ta_zip_on(ta_tinyscript_executor *state, ta_frame *driver, ta_zip_at at);

/* The helper made of the iterators, its padding complete. */
static bool ta_zip_make(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_zip_forget(state, driver, 0)) return false;
    const ta_binary64 slots[TA_HELPER_SLOTS] = {
        [TA_HELPER_UNDERLYING] = undefined, [TA_HELPER_NEXT] = undefined, [TA_HELPER_CALLBACK] = driver->locals[TA_ZIP_RECORD],
        [TA_HELPER_COUNTER] = ta_zip_number(0), [TA_HELPER_KIND] = ta_zip_number(TA_HELPER_ZIP),
        [TA_HELPER_STATE] = ta_zip_number(TA_HELPER_SUSPENDED_START), [TA_HELPER_INNER] = undefined, [TA_HELPER_INNER_NEXT] = undefined,
    };
    if (!ta_iterator_helper_make(state, slots)) return false;
    ta_binary64 helper = ta_pop_slot(state);
    if (!ta_zip_set(state, driver, &(ta_zip_entry){.index = TA_ZIP_HELPER, .value = helper})) return false;
    return ta_driver_return(state, driver, helper);
}

/* The padding (14): undefined for each iterator unless longest has a padding option, read through
 * its iterator (zip) or by the keys (zipKeyed). */
static bool ta_zip_padding(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, option = ta_zip_field(state, driver, TA_ZIP_OPTION);
    double count = ta_zip_count(state, driver);
    if ((unsigned)ta_zip_field(state, driver, TA_ZIP_MODE).number != TA_ZIP_LONGEST) return ta_zip_make(state, driver);
    if (ta_tag_kind(option.bits) == TA_VOID) {
        ta_binary64 padding = ta_zip_field(state, driver, TA_ZIP_PADDING);
        for (double i = 0; i < count; ++i)
            if (!ta_zip_append(state, padding, option)) return false;
        return ta_zip_make(state, driver);
    }
    locals[TA_ZIP_INDEX] = ta_zip_number(0);
    if (ta_zip_keyed(state, driver)) return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_PAD_VALUE, false, ta_pack_value(TA_VOID, 0)});
    ta_binary64 method;
    bool going;
    
    if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){option, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
            ta_zip_step(TA_ZIP_GET_METHOD, true), &method}), &going)) return going;
    return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_GET_METHOD, true, method});
}

/* zipKeyed's next own key (12): its descriptor read by Reflect.getOwnPropertyDescriptor, a request,
 * or the padding once every key is seen. */
static bool ta_zip_next_key(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, own = ta_zip_field(state, driver, TA_ZIP_OWN);
    if (locals[TA_ZIP_INDEX].number >= ta_zip_length(state, own)) return ta_zip_padding(state, driver);
    const ta_binary64 arguments[2] = {locals[TA_ZIP_ITERABLES], ta_zip_element(state, own, locals[TA_ZIP_INDEX].number)};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
        ta_pack_value(TA_VOID, 0), arguments, 2, TA_ZIP_KEY_DESCRIPTOR});
}

/* The next value of pair 0, the iterables' iterator (flag clear) or the padding's (flag set). */
static bool ta_zip_source_step(ta_tinyscript_executor *state, ta_frame *driver, bool padding)
{
    if (padding && ta_zip_length(state, ta_zip_field(state, driver, TA_ZIP_PADDING)) >= ta_zip_count(state, driver)) {
        /* IteratorClose(paddingIter, NormalCompletion): return read and called, its result an object. */
        ta_binary64 method;
        bool going;
        
        if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){ta_zip_iterator(state, driver, 0),
                ta_zip_field_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), TA_ZIP_PAD_CLOSE_METHOD, &method}), &going))
            return going;
        return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_PAD_CLOSE_METHOD, false, method});
    }
    return ta_zip_call_next(state, driver, &(ta_zip_next){0, TA_ZIP_SOURCE_RESULT, padding});
}

/* GetIteratorFlattenable(value, reject-strings) (each of its errors closing every iterator): the
 * object's @@iterator read. */
static bool ta_zip_flatten(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (!ta_object_type(ta_tag_kind(value.bits)))
        return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator.zip: an iterable is not an object"});
    driver->locals[TA_ZIP_VALUE] = value;
    ta_binary64 method;
    bool going;
    
    if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
            TA_ZIP_FLAT_METHOD, &method}), &going)) return going;
    return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_FLAT_METHOD, false, method});
}

/* finishResults: zip's array of the round's results, or zipKeyed's object with a null prototype
 * whose keys take them. */
static bool ta_zip_finish_round(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 results = ta_zip_field(state, driver, TA_ZIP_RESULTS);
    if (!ta_zip_keyed(state, driver)) return ta_zip_yield(state, driver, (ta_zip_yielded){results, false});
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_binary64 object = ta_pack_value(TA_RECORD, ta_pop(state)), keys = ta_zip_field(state, driver, TA_ZIP_KEYS);
    if (!ta_push_slot(state, object)) return false; /* Kept while it fills. */
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    for (double i = 0; i < ta_zip_length(state, keys); ++i) {
        ta_key property;
        if (!ta_property_key(state, ta_zip_element(state, keys, i), &property)) return false;
        ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
            .values = {[TA_DESC_VALUE] = ta_zip_element(state, results, i), [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes,
                [TA_DESC_CONFIGURABLE] = yes}};
        if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, object, property, input})) return false;
        ta_drop(state, 1);
    }
    return ta_zip_yield(state, driver, (ta_zip_yielded){ta_pop_slot(state), false});
}

/* A round of IteratorZip's closure (3.b.iii) from the iterator at the index operand: a done one's
 * padding taken, an open one's next called. */
static bool ta_zip_round(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    double count = ta_zip_count(state, driver);
    for (double i = locals[TA_ZIP_INDEX].number; i < count; ++i) {
        locals[TA_ZIP_INDEX] = ta_zip_number(i);
        if (ta_object_type(ta_tag_kind(ta_zip_iterator(state, driver, i + 1).bits)))
            return ta_zip_call_next(state, driver, &(ta_zip_next){i + 1, TA_ZIP_STEP_RESULT, false});
        if (!ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_RESULTS), ta_zip_element(state, ta_zip_field(state, driver, TA_ZIP_PADDING), i)))
            return false;
    }
    return ta_zip_finish_round(state, driver);
}

/* strict's check that the iterators after the first are done too (3.b.iii.3.d.iii.2). */
static bool ta_zip_strict(ta_tinyscript_executor *state, ta_frame *driver)
{
    double k = driver->locals[TA_ZIP_INDEX].number;
    if (k >= ta_zip_count(state, driver)) return ta_zip_yield(state, driver, (ta_zip_yielded){ta_pack_value(TA_VOID, 0), true});
    return ta_zip_call_next(state, driver, &(ta_zip_next){k + 1, TA_ZIP_STRICT_RESULT, false});
}

/* The iterator at the index operand is done (3.b.iii.3.d). */
static bool ta_zip_done(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    double i = locals[TA_ZIP_INDEX].number, count = ta_zip_count(state, driver);
    if (!ta_zip_forget(state, driver, i + 1)) return false;
    unsigned mode = (unsigned)ta_zip_field(state, driver, TA_ZIP_MODE).number;
    if (mode == TA_ZIP_SHORTEST) {
        locals[TA_ZIP_INDEX] = ta_zip_number(count + 1);
        return ta_zip_close_all(state, driver, false);
    }
    if (mode == TA_ZIP_STRICT) {
        if (i != 0) return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator.zip: the iterables have different lengths"});
        locals[TA_ZIP_INDEX] = ta_zip_number(1);
        return ta_zip_strict(state, driver);
    }
    bool open = false;
    for (double pair = 1; pair <= count && !open; ++pair) open = ta_object_type(ta_tag_kind(ta_zip_iterator(state, driver, pair).bits));
    if (!open) return ta_zip_yield(state, driver, (ta_zip_yielded){ta_pack_value(TA_VOID, 0), true});
    if (!ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_RESULTS), ta_zip_element(state, ta_zip_field(state, driver, TA_ZIP_PADDING), i)))
        return false;
    locals[TA_ZIP_INDEX] = ta_zip_number(i + 1);
    return ta_zip_round(state, driver);
}

/* A step: the phase takes its value. */
static bool ta_zip_on(ta_tinyscript_executor *state, ta_frame *driver, ta_zip_at at)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0), value = at.value;
    bool going;
    uint8_t kind = ta_tag_kind(value.bits);
    switch (at.phase) {
        case TA_ZIP_START: { /* Get(options, "mode") (3). */
            if (ta_tag_kind(locals[TA_ZIP_OPTIONS].bits) == TA_VOID) return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_MODE_GOT, false, undefined});
            if (!ta_ascii_value(state, ta_text("mode"))) return false;
            ta_binary64 key = ta_pop_slot(state);
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_OPTIONS], key, TA_ZIP_MODE_GOT, &value}), &going))
                return going;
            return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_MODE_GOT, false, value});
        }
        case TA_ZIP_MODE_GOT: { /* 4 to 7: the mode, and longest's padding option. */
            unsigned mode = TA_ZIP_SHORTEST;
            bool text = kind == TA_STRING;
            if (text && ta_string_is(state, value, "longest")) mode = TA_ZIP_LONGEST;
            else if (text && ta_string_is(state, value, "strict")) mode = TA_ZIP_STRICT;
            else if (kind != TA_VOID && !(text && ta_string_is(state, value, "shortest")))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.zip: mode must be \"shortest\", \"longest\" or \"strict\"");
            if (!ta_zip_set(state, driver, &(ta_zip_entry){.index = TA_ZIP_MODE, .value = ta_zip_number(mode)})) return false;
            if (mode != TA_ZIP_LONGEST || ta_tag_kind(locals[TA_ZIP_OPTIONS].bits) == TA_VOID)
                return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_PADDING_GOT, false, undefined});
            if (!ta_ascii_value(state, ta_text("padding"))) return false;
            ta_binary64 key = ta_pop_slot(state);
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_OPTIONS], key, TA_ZIP_PADDING_GOT, &value}), &going))
                return going;
            return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_PADDING_GOT, false, value});
        }
        case TA_ZIP_PADDING_GOT: /* 7.b, then the iterables: zip's GetIterator (10), zipKeyed's own keys (10). */
            if (kind != TA_VOID && !ta_object_type(kind))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.zip: padding must be an object");
            if (!ta_zip_set(state, driver, &(ta_zip_entry){.index = TA_ZIP_OPTION, .value = value})) return false;
            if (ta_zip_keyed(state, driver))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS),
                    undefined, &locals[TA_ZIP_ITERABLES], 1, TA_ZIP_OWN_KEYS});
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_ITERABLES], ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    ta_zip_step(TA_ZIP_GET_METHOD, false), &value}), &going)) return going;
            return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_GET_METHOD, false, value});
        case TA_ZIP_GET_METHOD: /* GetIterator(obj, sync): the method, its call. */
            if (!ta_callable(value))
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, at.flag ? "Iterator.zip: padding is not iterable" :
                    "Iterator.zip: the iterables are not iterable"});
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value,
                at.flag ? ta_zip_field(state, driver, TA_ZIP_OPTION) : locals[TA_ZIP_ITERABLES], NULL, 0, ta_zip_step(TA_ZIP_GET_ITERATOR, at.flag)});
        case TA_ZIP_GET_ITERATOR:
            if (!ta_object_type(kind))
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object"});
            locals[TA_ZIP_VALUE] = value;
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_zip_field_key(TA_FIELD_NEXT),
                    ta_zip_step(TA_ZIP_GET_NEXT, at.flag), &value}), &going)) return going;
        /* fall through: the next method read in C */
        case TA_ZIP_GET_NEXT: {
            ta_binary64 iters = ta_zip_field(state, driver, TA_ZIP_ITERS);
            if (!ta_zip_store(state, &(ta_zip_entry){iters, 0, locals[TA_ZIP_VALUE]}) || !ta_zip_store(state, &(ta_zip_entry){iters, 1, value}))
                return false;
            return ta_zip_source_step(state, driver, at.flag);
        }
        case TA_ZIP_SOURCE_RESULT: /* IteratorStepValue of pair 0. */
            if (!ta_object_type(kind)) {
                if (!ta_zip_forget(state, driver, 0)) return false;
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator result is not an object"});
            }
            locals[TA_ZIP_VALUE] = value;
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_zip_field_key(TA_FIELD_DONE),
                    ta_zip_step(TA_ZIP_SOURCE_DONE, at.flag), &value}), &going)) return going;
        /* fall through */
        case TA_ZIP_SOURCE_DONE: {
            bool done;
            if (!ta_zip_truth(state, value, &done)) return false;
            if (done) {
                if (!ta_zip_forget(state, driver, 0)) return false;
                if (!at.flag) return ta_zip_padding(state, driver);
                /* The padding iterator is done: undefined for the rest, and no close. */
                ta_binary64 padding = ta_zip_field(state, driver, TA_ZIP_PADDING);
                while (ta_zip_length(state, padding) < ta_zip_count(state, driver))
                    if (!ta_zip_append(state, padding, undefined)) return false;
                return ta_zip_make(state, driver);
            }
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_VALUE], ta_zip_field_key(TA_FIELD_VALUE),
                    ta_zip_step(TA_ZIP_SOURCE_VALUE, at.flag), &value}), &going)) return going;
        }
        /* fall through */
        case TA_ZIP_SOURCE_VALUE:
            if (!at.flag) return ta_zip_flatten(state, driver, value);
            if (!ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_PADDING), value)) return false;
            return ta_zip_source_step(state, driver, true);
        case TA_ZIP_FLAT_METHOD: /* GetMethod(obj, @@iterator): undefined takes obj as the iterator. */
            if (kind == TA_VOID || kind == TA_NULL) return ta_zip_on(state, driver, (ta_zip_at){TA_ZIP_FLAT_ITERATOR, false, locals[TA_ZIP_VALUE]});
            if (!ta_callable(value)) return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Symbol.iterator is not a function"});
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_ZIP_VALUE], NULL, 0, TA_ZIP_FLAT_ITERATOR});
        case TA_ZIP_FLAT_ITERATOR:
            if (!ta_object_type(kind))
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object"});
            locals[TA_ZIP_VALUE] = value;
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_zip_field_key(TA_FIELD_NEXT), TA_ZIP_FLAT_NEXT, &value}), &going))
                return going;
        /* fall through */
        case TA_ZIP_FLAT_NEXT: { /* The iterator and its next appended; zipKeyed its key too. */
            ta_binary64 iters = ta_zip_field(state, driver, TA_ZIP_ITERS);
            if (!ta_zip_append(state, iters, locals[TA_ZIP_VALUE]) || !ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_ITERS), value)) return false;
            if (!ta_zip_keyed(state, driver)) return ta_zip_source_step(state, driver, false);
            ta_binary64 key = ta_zip_element(state, ta_zip_field(state, driver, TA_ZIP_OWN), locals[TA_ZIP_INDEX].number);
            if (!ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_KEYS), key)) return false;
            locals[TA_ZIP_INDEX].number += 1;
            return ta_zip_next_key(state, driver);
        }
        case TA_ZIP_OWN_KEYS:
            if (!ta_zip_set(state, driver, &(ta_zip_entry){.index = TA_ZIP_OWN, .value = value})) return false;
            locals[TA_ZIP_INDEX] = ta_zip_number(0);
            return ta_zip_next_key(state, driver);
        case TA_ZIP_KEY_DESCRIPTOR: /* An enumerable own property's value (12.c). */
            if (kind == TA_VOID) {
                locals[TA_ZIP_INDEX].number += 1;
                return ta_zip_next_key(state, driver);
            }
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_zip_field_key(TA_FIELD_ENUMERABLE), TA_ZIP_KEY_ENUMERABLE, &value}), &going))
                return going;
        /* fall through */
        case TA_ZIP_KEY_ENUMERABLE: {
            bool enumerable;
            if (!ta_zip_truth(state, value, &enumerable)) return false;
            if (!enumerable) {
                locals[TA_ZIP_INDEX].number += 1;
                return ta_zip_next_key(state, driver);
            }
            ta_binary64 key = ta_zip_element(state, ta_zip_field(state, driver, TA_ZIP_OWN), locals[TA_ZIP_INDEX].number);
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_ITERABLES], key, TA_ZIP_KEY_VALUE, &value}), &going))
                return going;
        }
        /* fall through */
        case TA_ZIP_KEY_VALUE:
            if (ta_tag_kind(value.bits) == TA_VOID) {
                locals[TA_ZIP_INDEX].number += 1;
                return ta_zip_next_key(state, driver);
            }
            return ta_zip_flatten(state, driver, value);
        case TA_ZIP_PAD_VALUE: { /* zipKeyed: Get(paddingOption, key) for each key (14.b). */
            ta_binary64 padding = ta_zip_field(state, driver, TA_ZIP_PADDING), keys = ta_zip_field(state, driver, TA_ZIP_KEYS);
            for (;;) {
                if (at.flag && !ta_zip_append(state, padding, value)) return false;
                at.flag = true;
                double i = ta_zip_length(state, padding);
                if (i >= ta_zip_length(state, keys)) return ta_zip_make(state, driver);
                if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){ta_zip_field(state, driver, TA_ZIP_OPTION),
                        ta_zip_element(state, keys, i), ta_zip_step(TA_ZIP_PAD_VALUE, true), &value}), &going)) return going;
            }
        }
        case TA_ZIP_PAD_CLOSE_METHOD:
            if (kind == TA_VOID || kind == TA_NULL) return ta_zip_make(state, driver);
            if (!ta_callable(value)) {
                if (!ta_zip_forget(state, driver, 0)) return false;
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's return is not a function"});
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, ta_zip_iterator(state, driver, 0), NULL, 0, TA_ZIP_PAD_CLOSED});
        case TA_ZIP_PAD_CLOSED:
            if (ta_object_type(kind)) return ta_zip_make(state, driver);
            if (!ta_zip_forget(state, driver, 0)) return false;
            return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's return result is not an object"});
        case TA_ZIP_NEXT: { /* The helper's next: a round of results, none when it zips no iterator. */
            if (ta_zip_count(state, driver) == 0) return ta_zip_yield(state, driver, (ta_zip_yielded){undefined, true});
            ta_binary64 results;
            if (!ta_zip_new_list(state, &results) || !ta_zip_set(state, driver, &(ta_zip_entry){.index = TA_ZIP_RESULTS, .value = results}))
                return false;
            locals[TA_ZIP_INDEX] = ta_zip_number(0);
            return ta_zip_round(state, driver);
        }
        case TA_ZIP_RETURN: /* The helper's return: every open iterator closed. */
            locals[TA_ZIP_INDEX] = ta_zip_number(ta_zip_count(state, driver) + 1);
            return ta_zip_close_all(state, driver, false);
        case TA_ZIP_STEP_RESULT: /* IteratorStepValue of the iterator at the index operand. */
        case TA_ZIP_STRICT_RESULT: { /* IteratorStep of it. */
            double pair = locals[TA_ZIP_INDEX].number + 1;
            if (!ta_object_type(kind)) {
                if (!ta_zip_forget(state, driver, pair)) return false;
                return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator result is not an object"});
            }
            locals[TA_ZIP_VALUE] = value;
            unsigned next = at.phase == TA_ZIP_STEP_RESULT ? TA_ZIP_STEP_DONE : TA_ZIP_STRICT_DONE;
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){value, ta_zip_field_key(TA_FIELD_DONE), next, &value}), &going))
                return going;
            return ta_zip_on(state, driver, (ta_zip_at){next, false, value});
        }
        case TA_ZIP_STEP_DONE: {
            bool done;
            if (!ta_zip_truth(state, value, &done)) return false;
            if (done) return ta_zip_done(state, driver);
            if (!ta_zip_got(ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ZIP_VALUE], ta_zip_field_key(TA_FIELD_VALUE),
                    TA_ZIP_STEP_VALUE, &value}), &going)) return going;
        }
        /* fall through */
        case TA_ZIP_STEP_VALUE:
            if (!ta_zip_append(state, ta_zip_field(state, driver, TA_ZIP_RESULTS), value)) return false;
            locals[TA_ZIP_INDEX].number += 1;
            return ta_zip_round(state, driver);
        case TA_ZIP_STRICT_DONE: {
            bool done;
            if (!ta_zip_truth(state, value, &done)) return false;
            if (!done) return ta_zip_fail(state, driver, &(ta_iterate_error){TA_ERROR_TYPEERROR, "Iterator.zip: the iterables have different lengths"});
            if (!ta_zip_forget(state, driver, locals[TA_ZIP_INDEX].number + 1)) return false;
            locals[TA_ZIP_INDEX].number += 1;
            return ta_zip_strict(state, driver);
        }
        case TA_ZIP_CLOSE_METHOD: /* The return read while closing: undefined passes the iterator. */
            if (kind == TA_VOID || kind == TA_NULL) return ta_zip_close_all(state, driver, at.flag);
            if (ta_callable(value))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_ZIP_VALUE], NULL, 0, ta_zip_step(TA_ZIP_CLOSED, at.flag)});
            if (!at.flag && !ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's return is not a function"},
                    &locals[TA_ZIP_THROWN])) return false;
            return ta_zip_close_all(state, driver, true);
        case TA_ZIP_CLOSED:
            if (!at.flag && !ta_object_type(kind)) {
                if (!ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, "The iterator's return result is not an object"},
                        &locals[TA_ZIP_THROWN])) return false;
                at.flag = true;
            }
            return ta_zip_close_all(state, driver, at.flag);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_zip_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_zip_at at = {input->step % TA_ZIP_PHASES, input->step >= TA_ZIP_PHASES, input->value};
    if (input->how == TA_DRIVER_INPUT_THREW) {
        switch (at.phase) {
            case TA_ZIP_START: case TA_ZIP_MODE_GOT: case TA_ZIP_PADDING_GOT: case TA_ZIP_OWN_KEYS:
                return ta_zip_throw(state, driver, input->value); /* No iterator is open yet. */
            case TA_ZIP_FLAT_METHOD: case TA_ZIP_FLAT_ITERATOR: case TA_ZIP_FLAT_NEXT: case TA_ZIP_KEY_DESCRIPTOR:
            case TA_ZIP_KEY_ENUMERABLE: case TA_ZIP_KEY_VALUE: case TA_ZIP_PAD_VALUE:
                return ta_zip_abort(state, driver, input->value); /* The iterables' iterator closed too. */
            case TA_ZIP_STEP_RESULT: case TA_ZIP_STEP_DONE: case TA_ZIP_STEP_VALUE: case TA_ZIP_STRICT_RESULT: case TA_ZIP_STRICT_DONE:
                if (!ta_zip_forget(state, driver, driver->locals[TA_ZIP_INDEX].number + 1)) return false;
                return ta_zip_abort(state, driver, input->value);
            case TA_ZIP_CLOSE_METHOD: case TA_ZIP_CLOSED:
                if (!at.flag) driver->locals[TA_ZIP_THROWN] = input->value; /* A normal completion takes the first exception. */
                return ta_zip_close_all(state, driver, true);
            default: /* GetIterator, the step of pair 0, the padding's close: pair 0 is done. */
                if (!ta_zip_forget(state, driver, 0)) return false;
                return ta_zip_abort(state, driver, input->value);
        }
    }
    if (ta_zip_on(state, driver, at)) return true;
    ta_zip_complete(state, driver);
    return false;
}

bool ta_zip_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 iterables = call->count ? call->frame[2] : undefined, options = call->count > 1 ? call->frame[3] : undefined;
    if (!ta_object_type(ta_tag_kind(iterables.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.zip: iterables must be an object");
    uint8_t kind = ta_tag_kind(options.bits);
    if (kind != TA_VOID && !ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.zip: options must be an object");
    ta_binary64 lists[4];
    for (unsigned i = 0; i < 4; ++i)
        if (!ta_zip_new_list(state, &lists[i]) || !ta_push_slot(state, lists[i])) return false; /* Kept while the record is made. */
    ta_binary64 iters = lists[0];
    if (!ta_zip_append(state, iters, ta_pack_value(TA_NULL, 0)) || !ta_zip_append(state, iters, undefined)) return false;
    const ta_binary64 fields[TA_ZIP_FIELDS] = {
        [TA_ZIP_MODE] = ta_zip_number(TA_ZIP_SHORTEST), [TA_ZIP_ITERS] = iters, [TA_ZIP_PADDING] = lists[1],
        [TA_ZIP_KEYS] = call->id == TA_NATIVE_STATIC_ITERATOR_ZIPKEYED ? lists[2] : undefined, [TA_ZIP_RESULTS] = lists[3],
        [TA_ZIP_OPTION] = undefined, [TA_ZIP_OWN] = undefined, [TA_ZIP_HELPER] = undefined,
    };
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_ZIP_FIELDS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    state->hot.value_count = call->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ZIP_RECORD - 1] = record, [TA_ZIP_ITERABLES - 1] = iterables, [TA_ZIP_OPTIONS - 1] = options,
        [TA_ZIP_VALUE - 1] = undefined, [TA_ZIP_INDEX - 1] = ta_zip_number(0), [TA_ZIP_THROWN - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ZIP, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_ZIP_START);
    return true;
}

bool ta_zip_resume(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 receiver = call->frame[0], undefined = ta_pack_value(TA_VOID, 0);
    uint64_t *slots = ta_iterator_helper_slots(state, receiver);
    if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 record = {.bits = slots[TA_HELPER_CALLBACK]};
    bool closing = call->id == TA_NATIVE_ITERATOR_HELPER_RETURN;
    /* A return before the first next completes the helper before closing (GeneratorResumeAbrupt
     * runs it, executing, at its yield otherwise). */
    bool started = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_STATE]}).number != TA_HELPER_SUSPENDED_START;
    slots[TA_HELPER_STATE] = ta_zip_number(closing && !started ? TA_HELPER_COMPLETED : TA_HELPER_RUNNING).bits;
    state->hot.value_count = call->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ZIP_RECORD - 1] = record, [TA_ZIP_ITERABLES - 1] = undefined, [TA_ZIP_OPTIONS - 1] = undefined,
        [TA_ZIP_VALUE - 1] = undefined, [TA_ZIP_INDEX - 1] = ta_zip_number(0), [TA_ZIP_THROWN - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ZIP, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), closing ? TA_ZIP_RETURN : TA_ZIP_NEXT);
    return true;
}
