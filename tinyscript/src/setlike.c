/* Set.prototype's union, intersection, difference, symmetricDifference, isSubsetOf, isSupersetOf and
 * isDisjointFrom (ECMA-262 24.2.4) with a set-like the C path (ta_set_operation) does not take, on the
 * driver TA_DRIVER_SETLIKE (docs/native-drivers.md). GetSetRecord's reads of size, has and keys are
 * ta_driver_get steps, size's ToNumber of an object a request of Number. Then each method walks this
 * Set by index, calling has with each element (a request), or steps the iterator keys returns
 * (keys, next, done and value as requests or C reads), as the specification chooses by the sizes;
 * the result Set is written in C. isSupersetOf and isDisjointFrom close the iterator when they
 * answer false early. */
#include "runtime.h"

/* The operands: this Set (its collection value), the set-like, its has method, its keys method (then
 * the iterator), its size (then the iterator's next method, or the element has was called with),
 * the result Set (an answer's methods: unused), the next index of this Set. */
enum { TA_SETLIKE_SELF = 1, TA_SETLIKE_OTHER, TA_SETLIKE_HAS, TA_SETLIKE_KEYS, TA_SETLIKE_SIZE, TA_SETLIKE_RESULT, TA_SETLIKE_INDEX };
enum { TA_SETLIKE_ITERATOR = TA_SETLIKE_KEYS, TA_SETLIKE_NEXT = TA_SETLIKE_SIZE, TA_SETLIKE_ELEMENT = TA_SETLIKE_SIZE };
/* The modes, one per method. */
enum {
    TA_SETLIKE_UNION = 1, TA_SETLIKE_INTERSECTION, TA_SETLIKE_DIFFERENCE, TA_SETLIKE_SYMMETRIC, TA_SETLIKE_SUBSET,
    TA_SETLIKE_SUPERSET, TA_SETLIKE_DISJOINT, TA_SETLIKE_MODES
};
/* A phase: the start; size read and its ToNumber; has and keys read; has called; the iterator made,
 * its next method read, a step's result, its done and its value read; the return method read and
 * its result (an early false). */
enum {
    TA_SETLIKE_START, TA_SETLIKE_SIZE_GOT, TA_SETLIKE_SIZE_NUMBER, TA_SETLIKE_HAS_GOT, TA_SETLIKE_KEYS_GOT, TA_SETLIKE_HAS_CALLED,
    TA_SETLIKE_ITERATOR_MADE, TA_SETLIKE_NEXT_GOT, TA_SETLIKE_STEPPED, TA_SETLIKE_DONE_GOT, TA_SETLIKE_VALUE_GOT,
    TA_SETLIKE_CLOSE_METHOD, TA_SETLIKE_CLOSED, TA_SETLIKE_PHASES = 16
};

static uint32_t ta_setlike_step(unsigned mode, unsigned phase)
{
    return mode * TA_SETLIKE_PHASES + phase;
}

/* A Set operand's table; NULL only for a value that is not one (a trap). */
static ta_ordered_table *ta_setlike_table(const ta_tinyscript_executor *state, ta_binary64 set)
{
    return ta_tag_kind(set.bits) == TA_SET ? ta_table_at(state, ta_unpack_scalar(set), TA_SET) : NULL;
}

/* A value as a Set key, -0 as +0 (CanonicalizeKeyedCollectionKey). */
static bool ta_setlike_key(const ta_tinyscript_executor *state, ta_binary64 value, ta_key *key)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER && value.number == 0) value = ta_pack_value(TA_NUMBER, 0);
    *key = (ta_key){.type = ta_tag_kind(value.bits), .value = ta_unpack_scalar(value)};
    return ta_make_key(state, key);
}

static bool ta_setlike_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* A read of one of an object's members by name, as a ta_driver_get step. */
typedef struct { ta_binary64 object, name; uint32_t step; } ta_setlike_read;

static bool ta_setlike_steps_on(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

static bool ta_setlike_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_setlike_read *read)
{
    ta_binary64 value;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){read->object, read->name, read->step, &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_setlike_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, read->step, value});
}

/* has, keys and return are read by a native's name (Set.prototype.has, Map.prototype.keys,
 * Generator.prototype.return), which allocates nothing. */
static ta_binary64 ta_setlike_name(unsigned native)
{
    return ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native);
}

static bool ta_setlike_answer(ta_tinyscript_executor *state, ta_frame *driver, bool answer)
{
    return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, answer));
}

/* The walk of this Set from the next index: has(element) for the next element present, a request;
 * past the last, the method's answer. */
static bool ta_setlike_walk(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    const ta_ordered_table *self = ta_setlike_table(state, locals[TA_SETLIKE_SELF]);
    if (!self) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (;;) {
        uint32_t index = (uint32_t)locals[TA_SETLIKE_INDEX].number;
        if (index >= ta_set_span(self)) {
            if (mode == TA_SETLIKE_SUBSET || mode == TA_SETLIKE_DISJOINT) return ta_setlike_answer(state, driver, true);
            return ta_driver_return(state, driver, locals[TA_SETLIKE_RESULT]);
        }
        locals[TA_SETLIKE_INDEX].number = index + 1;
        ta_key key = ta_set_element(state, self, index);
        if (key.type == 0) continue;
        locals[TA_SETLIKE_ELEMENT] = ta_pack_value(key.type, key.value);
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_SETLIKE_HAS], locals[TA_SETLIKE_OTHER],
            &locals[TA_SETLIKE_ELEMENT], 1, ta_setlike_step(mode, TA_SETLIKE_HAS_CALLED)});
    }
}

/* has's answer for the element: kept in or taken out of the result, or the method's early answer. */
static bool ta_setlike_had(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    unsigned mode = input->step / TA_SETLIKE_PHASES;
    bool in;
    if (!ta_setlike_truth(state, input->value, &in)) return false;
    if (mode == TA_SETLIKE_SUBSET && !in) return ta_setlike_answer(state, driver, false);
    if (mode == TA_SETLIKE_DISJOINT && in) return ta_setlike_answer(state, driver, false);
    if (in && (mode == TA_SETLIKE_INTERSECTION || mode == TA_SETLIKE_DIFFERENCE)) {
        ta_key key;
        ta_ordered_table *result = ta_setlike_table(state, locals[TA_SETLIKE_RESULT]);
        if (!result || !ta_setlike_key(state, locals[TA_SETLIKE_ELEMENT], &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (mode == TA_SETLIKE_DIFFERENCE) {
            if (ta_map_delete(result, &key, ta_heap_arena(state)) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_set_has(result, &key) && !ta_set_add(result, &key, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_setlike_walk(state, driver, mode);
}

/* The iterator's value: the result written, or the method's early answer after IteratorClose. */
static bool ta_setlike_value(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    unsigned mode = input->step / TA_SETLIKE_PHASES;
    ta_key key;
    const ta_ordered_table *self = ta_setlike_table(state, locals[TA_SETLIKE_SELF]);
    if (!self || !ta_setlike_key(state, input->value, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool mine = ta_set_has(self, &key);
    if ((mode == TA_SETLIKE_SUPERSET && !mine) || (mode == TA_SETLIKE_DISJOINT && mine))
        return ta_setlike_get(state, driver, &(ta_setlike_read){locals[TA_SETLIKE_ITERATOR], ta_setlike_name(TA_NATIVE_GENERATOR_RETURN),
            ta_setlike_step(mode, TA_SETLIKE_CLOSE_METHOD)});
    if (mode != TA_SETLIKE_SUPERSET && mode != TA_SETLIKE_DISJOINT) {
        ta_ordered_table *result = ta_setlike_table(state, locals[TA_SETLIKE_RESULT]);
        if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        bool held = ta_set_has(result, &key);
        bool add = (mode == TA_SETLIKE_UNION && !held) || (mode == TA_SETLIKE_INTERSECTION && mine && !held) ||
            (mode == TA_SETLIKE_SYMMETRIC && !mine && !held);
        bool remove = held && (mode == TA_SETLIKE_DIFFERENCE || (mode == TA_SETLIKE_SYMMETRIC && mine));
        if (add && !ta_set_add(result, &key, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (remove && ta_map_delete(result, &key, ta_heap_arena(state)) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_SETLIKE_NEXT], locals[TA_SETLIKE_ITERATOR], NULL, 0,
        ta_setlike_step(mode, TA_SETLIKE_STEPPED)});
}

/* GetSetRecord read: the method's result made (a copy of this Set, or empty), then its walk of this
 * Set or of the set-like's keys, by the sizes (24.2.4's steps for each method). */
static bool ta_setlike_begin(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    const ta_ordered_table *self = ta_setlike_table(state, locals[TA_SETLIKE_SELF]);
    if (!self) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double mine = self->size, theirs = locals[TA_SETLIKE_SIZE].number;
    if (mode == TA_SETLIKE_SUBSET && mine > theirs) return ta_setlike_answer(state, driver, false);
    if (mode == TA_SETLIKE_SUPERSET && mine < theirs) return ta_setlike_answer(state, driver, false);
    if (mode <= TA_SETLIKE_SYMMETRIC) {
        if (!ta_construct_table(state, TA_INTRINSIC_SET_NEW)) return false;
        double handle = ta_pop(state);
        ta_ordered_table *result = ta_table_at(state, handle, TA_SET);
        self = ta_setlike_table(state, locals[TA_SETLIKE_SELF]);
        if (!result || !self) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (mode != TA_SETLIKE_INTERSECTION && !ta_set_copy(result, self, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        locals[TA_SETLIKE_RESULT] = ta_pack_value(TA_SET, handle);
    }
    bool walk = mode == TA_SETLIKE_SUBSET ||
        ((mode == TA_SETLIKE_INTERSECTION || mode == TA_SETLIKE_DIFFERENCE || mode == TA_SETLIKE_DISJOINT) && mine <= theirs);
    if (walk) {
        locals[TA_SETLIKE_INDEX].number = 0;
        return ta_setlike_walk(state, driver, mode);
    }
    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_SETLIKE_KEYS], locals[TA_SETLIKE_OTHER], NULL, 0,
        ta_setlike_step(mode, TA_SETLIKE_ITERATOR_MADE)});
}

static bool ta_setlike_steps_on(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, value = input->value;
    unsigned mode = input->step / TA_SETLIKE_PHASES, phase = input->step % TA_SETLIKE_PHASES;
    switch (phase) {
        case TA_SETLIKE_START: {
            ta_binary64 other = locals[TA_SETLIKE_OTHER];
            if (!ta_object_type(ta_tag_kind(other.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "The set-like argument is not an object");
            /* size names no native, so it is read by a string made of its ASCII name. */
            if (!ta_ascii_value(state, ta_text("size"))) return false;
            ta_binary64 size = ta_pop_slot(state);
            return ta_setlike_get(state, driver, &(ta_setlike_read){other, size, ta_setlike_step(mode, TA_SETLIKE_SIZE_GOT)});
        }
        case TA_SETLIKE_SIZE_GOT: case TA_SETLIKE_SIZE_NUMBER: {
            if (phase == TA_SETLIKE_SIZE_GOT && ta_object_type(ta_tag_kind(value.bits)))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                    ta_pack_value(TA_VOID, 0), &value, 1, ta_setlike_step(mode, TA_SETLIKE_SIZE_NUMBER)});
            if (ta_tag_kind(value.bits) == TA_BIGINT) /* ToNumber refuses a BigInt. */
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a BigInt value to a number");
            if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
            double size = ta_pop(state);
            if (size != size) return ta_language_error(state, TA_ERROR_TYPEERROR, "The set-like's size is not a number");
            if (size > -9e18 && size < 9e18) size = (double)(int64_t)size; /* ToIntegerOrInfinity: truncated; ±Infinity kept. */
            if (size < 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "The set-like's size is negative");
            locals[TA_SETLIKE_SIZE].number = size + 0.0;
            return ta_setlike_get(state, driver, &(ta_setlike_read){locals[TA_SETLIKE_OTHER], ta_setlike_name(TA_NATIVE_SET_HAS), ta_setlike_step(mode, TA_SETLIKE_HAS_GOT)});
        }
        case TA_SETLIKE_HAS_GOT:
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The set-like's has is not a function");
            locals[TA_SETLIKE_HAS] = value;
            return ta_setlike_get(state, driver, &(ta_setlike_read){locals[TA_SETLIKE_OTHER], ta_setlike_name(TA_NATIVE_PROTO_MAP_KEYS), ta_setlike_step(mode, TA_SETLIKE_KEYS_GOT)});
        case TA_SETLIKE_KEYS_GOT:
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The set-like's keys is not a function");
            locals[TA_SETLIKE_KEYS] = value;
            return ta_setlike_begin(state, driver, mode);
        case TA_SETLIKE_HAS_CALLED: return ta_setlike_had(state, driver, input);
        case TA_SETLIKE_ITERATOR_MADE: /* GetIteratorFromMethod: an object, then its next method read. */
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "The set-like's keys returned no iterator");
            locals[TA_SETLIKE_ITERATOR] = value;
            return ta_setlike_get(state, driver, &(ta_setlike_read){value, ta_pack_value(TA_STRING, TA_FIELD_NEXT), ta_setlike_step(mode, TA_SETLIKE_NEXT_GOT)});
        case TA_SETLIKE_NEXT_GOT:
            locals[TA_SETLIKE_NEXT] = value;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_SETLIKE_ITERATOR], NULL, 0,
                ta_setlike_step(mode, TA_SETLIKE_STEPPED)});
        case TA_SETLIKE_STEPPED: /* IteratorStepValue: the result an object, its done, then its value. */
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator result is not an object");
            locals[TA_SETLIKE_INDEX] = value; /* The step's result, while done is read. */
            return ta_setlike_get(state, driver, &(ta_setlike_read){value, ta_pack_value(TA_STRING, TA_FIELD_DONE), ta_setlike_step(mode, TA_SETLIKE_DONE_GOT)});
        case TA_SETLIKE_DONE_GOT: {
            bool done;
            if (!ta_setlike_truth(state, value, &done)) return false;
            if (done) {
                if (mode == TA_SETLIKE_SUPERSET || mode == TA_SETLIKE_DISJOINT) return ta_setlike_answer(state, driver, true);
                return ta_driver_return(state, driver, locals[TA_SETLIKE_RESULT]);
            }
            return ta_setlike_get(state, driver, &(ta_setlike_read){locals[TA_SETLIKE_INDEX], ta_pack_value(TA_STRING, TA_FIELD_VALUE),
                ta_setlike_step(mode, TA_SETLIKE_VALUE_GOT)});
        }
        case TA_SETLIKE_VALUE_GOT: return ta_setlike_value(state, driver, input);
        case TA_SETLIKE_CLOSE_METHOD: { /* IteratorClose with a normal completion. */
            uint8_t kind = ta_tag_kind(value.bits);
            if (kind == TA_VOID || kind == TA_NULL) return ta_setlike_answer(state, driver, false);
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The iterator's return is not a function");
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_SETLIKE_ITERATOR], NULL, 0,
                ta_setlike_step(mode, TA_SETLIKE_CLOSED)});
        }
        case TA_SETLIKE_CLOSED:
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator result is not an object");
            return ta_setlike_answer(state, driver, false);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_setlike_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_SETLIKE_PHASES;
    if (mode == 0 || mode >= TA_SETLIKE_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    return ta_setlike_steps_on(state, driver, input);
}

bool ta_setlike_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 receiver = ta_collection_value(state, call->frame[0]);
    if (ta_tag_kind(receiver.bits) != TA_SET) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    unsigned mode = TA_SETLIKE_UNION + (call->id - TA_NATIVE_PROTO_SET_UNION);
    if (mode >= TA_SETLIKE_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    state->hot.value_count = call->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_SETLIKE_SELF - 1] = receiver, [TA_SETLIKE_OTHER - 1] = call->count ? call->frame[2] : undefined,
        [TA_SETLIKE_HAS - 1] = undefined, [TA_SETLIKE_KEYS - 1] = undefined, [TA_SETLIKE_SIZE - 1] = {.number = 0},
        [TA_SETLIKE_RESULT - 1] = undefined, [TA_SETLIKE_INDEX - 1] = {.number = 0},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SETLIKE, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_setlike_step(mode, TA_SETLIKE_START));
    return true;
}
