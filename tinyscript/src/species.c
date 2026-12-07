/* Array.prototype.slice, splice, concat and flat on the driver TA_DRIVER_SPECIES (docs/native-drivers.md),
 * when a step of theirs can meet guest code: a receiver that is a Proxy, an array whose species is
 * not plainly %Array% (ArraySpeciesCreate, 10.4.2.3, with a getter, a proxy or a constructor of the
 * program's), a length or Symbol.isConcatSpreadable that is a getter. Every other call stays the
 * array native's (builtin-array.c). Each Get is ta_driver_get; HasProperty, DeletePropertyOrThrow
 * and CreateDataPropertyOrThrow are answered in C unless their object is a Proxy, then a request of
 * Reflect's; every Set is a request of Reflect.set, which may meet a setter. A step answers what it
 * can in C and makes at most one request. */
#include "runtime.h"

/* The modes: Array.prototype.slice, splice, concat and flat (ArraySpeciesCreate, 10.4.2.3); %TypedArray%.prototype.subarray
 * and ArrayBuffer.prototype.slice and SharedArrayBuffer.prototype.slice (SpeciesConstructor, 7.3.22),
 * whose start reads only the constructor and @@species the same way. */
enum { TA_SPECIES_SLICE, TA_SPECIES_SPLICE, TA_SPECIES_CONCAT, TA_SPECIES_FLAT, TA_SPECIES_SUBARRAY, TA_SPECIES_BUFFER, TA_SPECIES_SHARED };
/* The operands: O (the receiver as an object), A (the result), the record, k (the index read), n
 * (the index written), the object read (O, or concat's item E), a value kept across a request (the
 * receiver of a construct). */
enum { TA_SPECIES_OBJECT = 1, TA_SPECIES_RESULT, TA_SPECIES_RECORD, TA_SPECIES_INDEX, TA_SPECIES_TO, TA_SPECIES_SOURCE, TA_SPECIES_VALUE };
/* The record, an internal array: len; slice's start (splice's actualStart); ArraySpeciesCreate's
 * length (slice's count, splice's actualDeleteCount); the copy's end; concat's item, splice's item
 * being inserted; whether A is the array made here (ArrayCreate); the call's arguments. */
enum { TA_SPECIES_LENGTH, TA_SPECIES_START, TA_SPECIES_COUNT, TA_SPECIES_LAST, TA_SPECIES_CURSOR, TA_SPECIES_OWN, TA_SPECIES_ARGUMENTS };
/* The phases. The start: len, start, end (splice's deleteCount); ArraySpeciesCreate: IsArray(O),
 * constructor, @@species, A constructed; the copy into A: HasProperty, Get, CreateDataProperty; Set(A,
 * "length"); concat's item: @@isConcatSpreadable, IsArray, its length, its append; splice's moves:
 * HasProperty, Get, the Set or delete, the trim's deletes, the items' Sets, Set(O, "length"). */
enum {
    TA_SPECIES_START_READ = 1, TA_SPECIES_LENGTH_GOT, TA_SPECIES_START_GOT, TA_SPECIES_END_GOT, TA_SPECIES_CREATE,
    TA_SPECIES_ISARRAY, TA_SPECIES_CONSTRUCTOR_GOT, TA_SPECIES_SPECIES_GOT, TA_SPECIES_CONSTRUCT, TA_SPECIES_MADE,
    TA_SPECIES_COPY, TA_SPECIES_HAS, TA_SPECIES_GOT, TA_SPECIES_DEFINED, TA_SPECIES_COPIED, TA_SPECIES_FINISH, TA_SPECIES_RESULT_LENGTH,
    TA_SPECIES_ITEM, TA_SPECIES_SPREAD_GOT, TA_SPECIES_SPREAD, TA_SPECIES_ITEM_LENGTH_GOT, TA_SPECIES_APPENDED,
    TA_SPECIES_SHIFT, TA_SPECIES_SHIFT_HAS, TA_SPECIES_SHIFT_GOT, TA_SPECIES_SHIFTED, TA_SPECIES_TRIM, TA_SPECIES_TRIMMED,
    TA_SPECIES_INSERT, TA_SPECIES_INSERTED, TA_SPECIES_OBJECT_LENGTH, TA_SPECIES_VIEW, TA_SPECIES_VIEW_BEGIN, TA_SPECIES_VIEW_END,
    TA_SPECIES_VIEW_CONSTRUCTOR, TA_SPECIES_VIEW_SPECIES, TA_SPECIES_VIEW_MADE,
    TA_SPECIES_DEPTH_GOT, TA_SPECIES_FLAT_NEXT, TA_SPECIES_FLAT_HAS, TA_SPECIES_FLAT_GOT, TA_SPECIES_FLAT_ISARRAY,
    TA_SPECIES_FLAT_LENGTH_GOT, TA_SPECIES_FLAT_DEFINED, TA_SPECIES_PHASES
};
/* The elements a step answers in C before it lets the run loop go on (a bounded scan). */
enum { TA_SPECIES_BUDGET = 1024 };
static const double ta_species_safe = 9007199254740991.0;

static uint32_t ta_species_step(unsigned mode, unsigned phase)
{
    return phase + mode * TA_SPECIES_PHASES;
}

static ta_binary64 ta_species_number(double number)
{
    return (ta_binary64){.number = number};
}

static ta_binary64 ta_species_field(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t field)
{
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_SPECIES_RECORD]));
    return (ta_binary64){.bits = record && field < record->length ? ta_array_element(state, record, field) : ta_tag_prefix(TA_VOID)};
}

static double ta_species_count(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t field)
{
    return ta_species_field(state, driver, field).number;
}

static uint32_t ta_species_arguments(ta_tinyscript_executor *state, const ta_frame *driver)
{
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_SPECIES_RECORD]));
    return record ? record->length - TA_SPECIES_ARGUMENTS : 0;
}

static ta_binary64 ta_species_argument(ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    return ta_species_field(state, driver, TA_SPECIES_ARGUMENTS + index);
}

/* An element stored at an index of an array made here. */
typedef struct { ta_binary64 list; double index; ta_binary64 value; } ta_species_entry;

static bool ta_species_store(ta_tinyscript_executor *state, const ta_species_entry *entry)
{
    if (!ta_push_slot(state, entry->list) || !ta_push_slot(state, ta_species_number(entry->index)) || !ta_push_slot(state, entry->value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* A field of the record and the number stored there. */
typedef struct { uint32_t field; double number; } ta_species_slot;

static bool ta_species_set_field(ta_tinyscript_executor *state, const ta_frame *driver, ta_species_slot slot)
{
    return ta_species_store(state, &(ta_species_entry){driver->locals[TA_SPECIES_RECORD], slot.field, ta_species_number(slot.number)});
}

static bool ta_species_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

static ta_binary64 ta_species_key(int32_t field)
{
    return ta_pack_value(TA_STRING, field);
}

/* A request of a Reflect function (or another native) whose outcome the step takes; value takes
 * an answer given in C. */
typedef struct { uint32_t native; const ta_binary64 *arguments; uint32_t count, step; ta_binary64 *value; } ta_species_request;
/* The step that takes a request's outcome, and the value answered in C. */
typedef struct { uint32_t step; ta_binary64 *value; } ta_species_answer;
/* DeletePropertyOrThrow's index, and the step that takes a trap's outcome. */
typedef struct { double index; uint32_t step; } ta_species_removal;

static bool ta_species_native(ta_tinyscript_executor *state, ta_frame *driver, const ta_species_request *request)
{
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, request->native), ta_pack_value(TA_VOID, 0),
        request->arguments, request->count, request->step});
}

/* Reflect.has on an object: a request for a Proxy, which runs its trap, else answered in C (it runs
 * no guest code on any other object). */
static ta_driver_got ta_species_reflect(ta_tinyscript_executor *state, ta_frame *driver, const ta_species_request *request)
{
    ta_binary64 *value = request->value;
    if (ta_proxy_object(state, request->arguments[0]))
        return ta_species_native(state, driver, request) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    if (!ta_reflect_property(state, (ta_reflect_call){request->native, {request->arguments, request->count}}, NULL)) return TA_DRIVER_GET_FAILED;
    *value = ta_pop_slot(state);
    return TA_DRIVER_GET_VALUE;
}

/* ToIntegerOrInfinity (a NaN 0, a -0 +0): an object's ToNumber is a request of Number, which runs
 * its ToPrimitive on a guest frame and comes back to the same step as a number (an object whose
 * conversion gives a BigInt converts, where ToNumber throws). */
static ta_driver_got ta_species_integer(ta_tinyscript_executor *state, ta_frame *driver, ta_species_answer answer)
{
    ta_binary64 *value = answer.value;
    uint32_t step = answer.step;
    double number;
    if (ta_object_type(ta_tag_kind(value->bits)))
        return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_GLOBAL_NUMBER, value, 1, step, NULL}) ?
            TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    if (!ta_require_number(state, *value, &number)) return TA_DRIVER_GET_FAILED;
    *value = ta_species_number(number != number ? 0 : ta_round_integral(TA_OP_F64_TRUNC, number) + 0.0);
    return TA_DRIVER_GET_VALUE;
}

/* A relative position as an index in 0..len. */
static double ta_species_position(double relative, double length)
{
    if (relative < 0) return relative + length < 0 ? 0 : relative + length;
    return relative > length ? length : relative;
}

/* CreateDataPropertyOrThrow(A, n, value) of the copy or concat's append: stored when A is the
 * array made here; its answer, false where it throws, is the value. */
static ta_driver_got ta_species_define(ta_tinyscript_executor *state, ta_frame *driver, ta_species_answer answer)
{
    ta_binary64 *value = answer.value;
    uint32_t step = answer.step;
    ta_binary64 *locals = driver->locals;
    if (ta_species_count(state, driver, TA_SPECIES_OWN) != 0) {
        if (!ta_species_store(state, &(ta_species_entry){locals[TA_SPECIES_RESULT], locals[TA_SPECIES_TO].number, *value}))
            return TA_DRIVER_GET_FAILED;
        *value = ta_pack_value(TA_BOOLEAN, 1);
        return TA_DRIVER_GET_VALUE;
    }
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1), target = locals[TA_SPECIES_RESULT];
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
        .values = {[TA_DESC_VALUE] = *value, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    if (!ta_proxy_object(state, target)) {
        ta_key key;
        if (!ta_property_key(state, locals[TA_SPECIES_TO], &key) ||
            !ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, target, key, input}))
            return TA_DRIVER_GET_FAILED;
        *value = ta_pop_slot(state);
        return TA_DRIVER_GET_VALUE;
    }
    if (!ta_descriptor_object(state, &input)) return TA_DRIVER_GET_FAILED;
    const ta_binary64 arguments[3] = {target, locals[TA_SPECIES_TO], ta_pop_slot(state)};
    return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, arguments, 3, step, NULL}) ?
        TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
}

/* Set(object, key, value, true) as a request of Reflect.set, whose false is a TypeError. */
typedef struct { ta_binary64 object, key, value; uint32_t step; } ta_species_write;

static bool ta_species_set(ta_tinyscript_executor *state, ta_frame *driver, const ta_species_write *write)
{
    const ta_binary64 arguments[3] = {write->object, write->key, write->value};
    return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_SET, arguments, 3, write->step, NULL});
}

/* DeletePropertyOrThrow(O, index): a Proxy's trap is a request whose false is a TypeError. */
static ta_driver_got ta_species_delete(ta_tinyscript_executor *state, ta_frame *driver, ta_species_removal removal)
{
    double index = removal.index;
    uint32_t step = removal.step;
    ta_binary64 object = driver->locals[TA_SPECIES_OBJECT];
    if (ta_proxy_object(state, object)) {
        const ta_binary64 arguments[2] = {object, ta_species_number(index)};
        return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY, arguments, 2, step, NULL}) ?
            TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    }
    if (!ta_delete_property(state, (ta_property_query){object, ta_species_number(index)}, true)) return TA_DRIVER_GET_FAILED;
    ta_drop(state, 1);
    return TA_DRIVER_GET_VALUE;
}

/* A refused CreateDataPropertyOrThrow, Set or delete. */
static bool ta_species_refused(ta_tinyscript_executor *state, unsigned phase)
{
    if (phase == TA_SPECIES_DEFINED || phase == TA_SPECIES_APPENDED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot define a property of the array species result");
    if (phase == TA_SPECIES_TRIMMED) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete property");
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a read-only property");
}

/* The items splice inserts. */
static double ta_species_items(ta_tinyscript_executor *state, const ta_frame *driver)
{
    uint32_t count = ta_species_arguments(state, driver);
    return count > 2 ? count - 2 : 0;
}

/* Splice's moves start after Set(A, "length"): shifting the tail down (and trimming) or up, then the items. */
static unsigned ta_species_moves(ta_tinyscript_executor *state, ta_frame *driver)
{
    double items = ta_species_items(state, driver), removed = ta_species_count(state, driver, TA_SPECIES_COUNT);
    double start = ta_species_count(state, driver, TA_SPECIES_START), length = ta_species_count(state, driver, TA_SPECIES_LENGTH);
    if (items == removed) return TA_SPECIES_INSERT;
    driver->locals[TA_SPECIES_INDEX] = ta_species_number(items < removed ? start : length - removed);
    return TA_SPECIES_SHIFT;
}

/* flat's levels of FlattenIntoArray, the deepest last, four values each in a list held in the
 * operand TA_SPECIES_VALUE once A is made: a source, its length, the next index read, the depth
 * left. The record's TA_SPECIES_CURSOR counts them; the list grows as deep as the arrays nest. */
enum { TA_FLAT_SOURCE, TA_FLAT_LENGTH, TA_FLAT_INDEX, TA_FLAT_DEPTH, TA_FLAT_FIELDS };

static ta_binary64 ta_flat_field(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    const ta_array *levels = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_SPECIES_VALUE]));
    double at = (ta_species_count(state, driver, TA_SPECIES_CURSOR) - 1) * (double)TA_FLAT_FIELDS + field;
    return (ta_binary64){.bits = levels && at < levels->length ? ta_array_element(state, levels, (uint32_t)at) : ta_tag_prefix(TA_VOID)};
}

/* A field of the deepest level and the value stored there. */
typedef struct { unsigned field; ta_binary64 value; } ta_flat_slot;

static bool ta_flat_store(ta_tinyscript_executor *state, const ta_frame *driver, ta_flat_slot slot)
{
    double at = (ta_species_count(state, driver, TA_SPECIES_CURSOR) - 1) * (double)TA_FLAT_FIELDS + slot.field;
    return ta_species_store(state, &(ta_species_entry){driver->locals[TA_SPECIES_VALUE], at, slot.value});
}

/* A level pushed: a source, with its length and the depth left; its next index is 0. */
typedef struct { ta_binary64 source; double length, depth; } ta_flat_level;

static bool ta_flat_push(ta_tinyscript_executor *state, const ta_frame *driver, const ta_flat_level *level)
{
    double count = ta_species_count(state, driver, TA_SPECIES_CURSOR) + 1;
    return ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, count}) &&
        ta_flat_store(state, driver, (ta_flat_slot){TA_FLAT_SOURCE, level->source}) &&
        ta_flat_store(state, driver, (ta_flat_slot){TA_FLAT_LENGTH, ta_species_number(level->length)}) &&
        ta_flat_store(state, driver, (ta_flat_slot){TA_FLAT_INDEX, ta_species_number(0)}) &&
        ta_flat_store(state, driver, (ta_flat_slot){TA_FLAT_DEPTH, ta_species_number(level->depth)});
}

/* The deepest level's next index, read or past. */
static bool ta_flat_advance(ta_tinyscript_executor *state, const ta_frame *driver)
{
    double index = ta_flat_field(state, driver, TA_FLAT_INDEX).number;
    return ta_flat_store(state, driver, (ta_flat_slot){TA_FLAT_INDEX, ta_species_number(index + 1)});
}

/* Where a step resumes: its mode and phase, and the value its request answered. */
typedef struct { unsigned mode, phase; ta_binary64 value; } ta_species_at;

/* The steps from the phase on, answered in C until one makes a request (each got outcome other
 * than a value ends the step: a request made, or an error), the step's budget runs out, or the
 * driver returns. */
static bool ta_species_run(ta_tinyscript_executor *state, ta_frame *driver, ta_species_at at)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0), value = at.value;
    unsigned mode = at.mode, phase = at.phase, budget = TA_SPECIES_BUDGET;
    ta_driver_got got;
    for (;;) {
        if ((phase == TA_SPECIES_COPY || phase == TA_SPECIES_SHIFT || phase == TA_SPECIES_TRIM || phase == TA_SPECIES_INSERT ||
             phase == TA_SPECIES_ITEM || phase == TA_SPECIES_FLAT_NEXT) && budget-- == 0) {
            ta_driver_continue(driver, ta_species_step(mode, phase));
            return true;
        }
        switch (phase) {
            case TA_SPECIES_START_READ:
                if (mode == TA_SPECIES_CONCAT) {
                    phase = TA_SPECIES_CREATE;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_OBJECT], ta_species_key(TA_FIELD_LENGTH),
                    ta_species_step(mode, TA_SPECIES_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                /* fall through */
            case TA_SPECIES_LENGTH_GOT:
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_LENGTH, value.number < 0 ? 0 : value.number > ta_species_safe ?
                        ta_species_safe : value.number})) return false;
                value = ta_species_argument(state, driver, 0);
                if (mode == TA_SPECIES_FLAT) {
                    phase = TA_SPECIES_DEPTH_GOT;
                    break;
                }
                if (ta_species_arguments(state, driver) == 0) value = undefined;
                /* fall through */
            case TA_SPECIES_START_GOT: {
                double length = ta_species_count(state, driver, TA_SPECIES_LENGTH);
                if (ta_tag_kind(value.bits) == TA_VOID) value = ta_species_number(0);
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_START_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                double start = ta_species_position(value.number, length);
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_START, start})) return false;
                uint32_t count = ta_species_arguments(state, driver);
                if (mode == TA_SPECIES_SPLICE && count < 2) {
                    double removed = count == 0 ? 0 : length - start;
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_COUNT, removed})) return false;
                    phase = TA_SPECIES_CREATE;
                    break;
                }
                value = count > 1 ? ta_species_argument(state, driver, 1) : undefined;
            }
            /* fall through */
            case TA_SPECIES_END_GOT: {
                double length = ta_species_count(state, driver, TA_SPECIES_LENGTH), start = ta_species_count(state, driver, TA_SPECIES_START);
                if (mode == TA_SPECIES_SLICE && ta_tag_kind(value.bits) == TA_VOID) value = ta_species_number(length);
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_END_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                double count;
                if (mode == TA_SPECIES_SLICE) {
                    double final = ta_species_position(value.number, length);
                    count = final > start ? final - start : 0;
                } else count = value.number < 0 ? 0 : value.number > length - start ? length - start : value.number;
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_COUNT, count + 0.0})) return false;
                phase = TA_SPECIES_CREATE;
                break;
            }
            case TA_SPECIES_DEPTH_GOT: /* flat's depthNum: 1 when undefined, else ToIntegerOrInfinity, at least 0. */
                if (ta_tag_kind(value.bits) == TA_VOID) value = ta_species_number(1);
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_DEPTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_START, value.number < 0 ? 0 : value.number})) return false;
                phase = TA_SPECIES_CREATE;
                break;
            case TA_SPECIES_CREATE: { /* ArraySpeciesCreate(O, length): IsArray(O), a proxy's a request. */
                ta_binary64 object = locals[TA_SPECIES_OBJECT];
                if (mode == TA_SPECIES_SPLICE && ta_species_count(state, driver, TA_SPECIES_LENGTH) + ta_species_items(state, driver) -
                        ta_species_count(state, driver, TA_SPECIES_COUNT) > ta_species_safe)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
                if (ta_proxy_object(state, object))
                    return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &object, 1, ta_species_step(mode, TA_SPECIES_ISARRAY), NULL});
                value = ta_pack_value(TA_BOOLEAN, ta_tag_kind(object.bits) == TA_ARRAY);
            }
            /* fall through */
            case TA_SPECIES_ISARRAY: {
                bool array;
                if (!ta_species_truth(state, value, &array)) return false;
                if (!array) {
                    value = undefined;
                    phase = TA_SPECIES_CONSTRUCT;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_OBJECT], ta_species_key(TA_FIELD_CONSTRUCTOR),
                    ta_species_step(mode, TA_SPECIES_CONSTRUCTOR_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_CONSTRUCTOR_GOT:
                if (ta_other_realm_array(state, value)) value = undefined;
                if (!ta_object_type(ta_tag_kind(value.bits))) {
                    phase = TA_SPECIES_CONSTRUCT;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_SPECIES),
                    ta_species_step(mode, TA_SPECIES_SPECIES_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                /* fall through */
            case TA_SPECIES_SPECIES_GOT:
                if (ta_tag_kind(value.bits) == TA_NULL) value = undefined;
                /* fall through */
            case TA_SPECIES_CONSTRUCT: {
                double count = ta_species_count(state, driver, TA_SPECIES_COUNT);
                if (ta_tag_kind(value.bits) == TA_VOID ||
                    ta_running_native(state, value).bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) {
                    if (count > 4294967295.0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
                    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
                    locals[TA_SPECIES_RESULT] = ta_pack_value(TA_ARRAY, ta_pop(state));
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_OWN, 1})) return false;
                    value = locals[TA_SPECIES_RESULT];
                    phase = TA_SPECIES_MADE;
                    break;
                }
                if (!ta_require_constructor(state, value) || !ta_construct_receiver(state, value, value)) return false;
                ta_binary64 receiver = ta_pop_slot(state), arguments[1] = {ta_species_number(count)};
                locals[TA_SPECIES_VALUE] = receiver;
                return ta_driver_construct(state, driver, &(ta_driver_call_spec){value, receiver, arguments, 1,
                    ta_species_step(mode, TA_SPECIES_MADE)});
            }
            case TA_SPECIES_MADE: /* A constructor's primitive result leaves its receiver. */
                if (!ta_object_type(ta_tag_kind(value.bits))) value = locals[TA_SPECIES_VALUE];
                locals[TA_SPECIES_VALUE] = undefined;
                locals[TA_SPECIES_RESULT] = value;
                locals[TA_SPECIES_TO] = ta_species_number(0);
                if (mode == TA_SPECIES_CONCAT) {
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, 0})) return false;
                    phase = TA_SPECIES_ITEM;
                    break;
                }
                if (mode == TA_SPECIES_FLAT) { /* FlattenIntoArray(A, O, sourceLen, 0, depthNum). */
                    if (!ta_array_from_arguments(state, (ta_native_arguments){&undefined, 0}, false)) return false;
                    locals[TA_SPECIES_VALUE] = ta_pop_slot(state);
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, 0}) ||
                        !ta_flat_push(state, driver, &(ta_flat_level){locals[TA_SPECIES_OBJECT], ta_species_count(state, driver, TA_SPECIES_LENGTH),
                            ta_species_count(state, driver, TA_SPECIES_START)})) return false;
                    phase = TA_SPECIES_FLAT_NEXT;
                    break;
                }
                {
                    double start = ta_species_count(state, driver, TA_SPECIES_START), count = ta_species_count(state, driver, TA_SPECIES_COUNT);
                    locals[TA_SPECIES_SOURCE] = locals[TA_SPECIES_OBJECT];
                    locals[TA_SPECIES_INDEX] = ta_species_number(start);
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_LAST, start + count})) return false;
                }
                phase = TA_SPECIES_COPY;
                break;
            case TA_SPECIES_COPY: { /* k up to the copy's end: HasProperty(source, k). */
                if (locals[TA_SPECIES_INDEX].number >= ta_species_count(state, driver, TA_SPECIES_LAST)) {
                    phase = TA_SPECIES_COPIED;
                    break;
                }
                const ta_binary64 arguments[2] = {locals[TA_SPECIES_SOURCE], locals[TA_SPECIES_INDEX]};
                got = ta_species_reflect(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_HAS, arguments, 2, ta_species_step(mode, TA_SPECIES_HAS), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_HAS: {
                bool present;
                if (!ta_species_truth(state, value, &present)) return false;
                if (!present) {
                    locals[TA_SPECIES_INDEX].number += 1;
                    locals[TA_SPECIES_TO].number += 1;
                    phase = TA_SPECIES_COPY;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_SOURCE], locals[TA_SPECIES_INDEX],
                    ta_species_step(mode, TA_SPECIES_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_GOT:
                got = ta_species_define(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_DEFINED), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                /* fall through */
            case TA_SPECIES_DEFINED: {
                bool defined;
                if (!ta_species_truth(state, value, &defined)) return false;
                if (!defined) return ta_species_refused(state, TA_SPECIES_DEFINED);
                locals[TA_SPECIES_INDEX].number += 1;
                locals[TA_SPECIES_TO].number += 1;
                phase = TA_SPECIES_COPY;
                break;
            }
            case TA_SPECIES_COPIED: /* past the copy: concat's next item, or Set(A, "length", n, true). */
                if (mode == TA_SPECIES_CONCAT) {
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, ta_species_count(state, driver, TA_SPECIES_CURSOR) + 1}))
                        return false;
                    phase = TA_SPECIES_ITEM;
                    break;
                }
                /* fall through */
            case TA_SPECIES_FINISH: {
                double length = locals[TA_SPECIES_TO].number;
                if (ta_species_count(state, driver, TA_SPECIES_OWN) != 0) {
                    if (length > 4294967295.0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
                    const ta_array *list = ta_array_at(state, ta_unpack_scalar(locals[TA_SPECIES_RESULT]));
                    ta_array *writable = list ? ta_writable_array(state, list, ta_unpack_scalar(locals[TA_SPECIES_RESULT])) : NULL;
                    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                    if (length > writable->length) writable->length = (uint32_t)length;
                    value = ta_pack_value(TA_BOOLEAN, 1);
                    phase = TA_SPECIES_RESULT_LENGTH;
                    break;
                }
                return ta_species_set(state, driver, &(ta_species_write){locals[TA_SPECIES_RESULT], ta_species_key(TA_FIELD_LENGTH),
                    ta_species_number(length), ta_species_step(mode, TA_SPECIES_RESULT_LENGTH)});
            }
            case TA_SPECIES_RESULT_LENGTH: {
                bool set;
                if (!ta_species_truth(state, value, &set)) return false;
                if (!set) return ta_species_refused(state, TA_SPECIES_RESULT_LENGTH);
                if (mode != TA_SPECIES_SPLICE) return ta_driver_return(state, driver, locals[TA_SPECIES_RESULT]);
                phase = ta_species_moves(state, driver);
                break;
            }
            case TA_SPECIES_ITEM: { /* concat's next item E: O, then each argument; past them Set(A, "length"). */
                double cursor = ta_species_count(state, driver, TA_SPECIES_CURSOR);
                if (cursor > ta_species_arguments(state, driver)) {
                    phase = TA_SPECIES_FINISH;
                    break;
                }
                ta_binary64 item = cursor == 0 ? locals[TA_SPECIES_OBJECT] : ta_species_argument(state, driver, (uint32_t)cursor - 1);
                locals[TA_SPECIES_SOURCE] = item;
                if (!ta_object_type(ta_tag_kind(item.bits))) {
                    value = ta_pack_value(TA_BOOLEAN, 0);
                    phase = TA_SPECIES_SPREAD;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){item, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ISCONCATSPREADABLE),
                    ta_species_step(mode, TA_SPECIES_SPREAD_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_SPREAD_GOT: { /* IsConcatSpreadable: the symbol's value when defined, else IsArray(E). */
                if (ta_tag_kind(value.bits) == TA_VOID) {
                    ta_binary64 item = locals[TA_SPECIES_SOURCE];
                    if (ta_proxy_object(state, item))
                        return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &item, 1, ta_species_step(mode, TA_SPECIES_SPREAD), NULL});
                    value = ta_pack_value(TA_BOOLEAN, ta_tag_kind(item.bits) == TA_ARRAY);
                }
            }
            /* fall through */
            case TA_SPECIES_SPREAD: {
                bool spread;
                if (!ta_species_truth(state, value, &spread)) return false;
                if (!spread) {
                    if (locals[TA_SPECIES_TO].number >= ta_species_safe)
                        return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
                    value = locals[TA_SPECIES_SOURCE];
                    got = ta_species_define(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_APPENDED), &value});
                    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                    phase = TA_SPECIES_APPENDED;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_SOURCE], ta_species_key(TA_FIELD_LENGTH),
                    ta_species_step(mode, TA_SPECIES_ITEM_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_ITEM_LENGTH_GOT: {
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_ITEM_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                double length = value.number < 0 ? 0 : value.number > ta_species_safe ? ta_species_safe : value.number;
                if (locals[TA_SPECIES_TO].number + length > ta_species_safe)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
                locals[TA_SPECIES_INDEX] = ta_species_number(0);
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_LAST, length})) return false;
                phase = TA_SPECIES_COPY;
                break;
            }
            case TA_SPECIES_APPENDED: {
                bool defined;
                if (!ta_species_truth(state, value, &defined)) return false;
                if (!defined) return ta_species_refused(state, TA_SPECIES_APPENDED);
                locals[TA_SPECIES_TO].number += 1;
                phase = TA_SPECIES_COPIED;
                break;
            }
            case TA_SPECIES_FLAT_NEXT: { /* the deepest level's next index: HasProperty(source, P); past its length, the level above. */
                double count = ta_species_count(state, driver, TA_SPECIES_CURSOR);
                if (ta_flat_field(state, driver, TA_FLAT_INDEX).number >= ta_flat_field(state, driver, TA_FLAT_LENGTH).number) {
                    if (count == 1) return ta_driver_return(state, driver, locals[TA_SPECIES_RESULT]);
                    if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, count - 1})) return false;
                    break;
                }
                const ta_binary64 arguments[2] = {ta_flat_field(state, driver, TA_FLAT_SOURCE), ta_flat_field(state, driver, TA_FLAT_INDEX)};
                got = ta_species_reflect(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_HAS, arguments, 2,
                    ta_species_step(mode, TA_SPECIES_FLAT_HAS), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_FLAT_HAS: {
                bool present;
                if (!ta_species_truth(state, value, &present)) return false;
                if (!present) {
                    if (!ta_flat_advance(state, driver)) return false;
                    phase = TA_SPECIES_FLAT_NEXT;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){ta_flat_field(state, driver, TA_FLAT_SOURCE),
                    ta_flat_field(state, driver, TA_FLAT_INDEX), ta_species_step(mode, TA_SPECIES_FLAT_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_FLAT_GOT: /* the element, kept; IsArray(element) while depth is left, a proxy's a request. */
                locals[TA_SPECIES_SOURCE] = value;
                if (!(ta_flat_field(state, driver, TA_FLAT_DEPTH).number > 0)) value = ta_pack_value(TA_BOOLEAN, 0);
                else if (ta_object_type(ta_tag_kind(value.bits)) && ta_proxy_object(state, value))
                    return ta_species_native(state, driver, &(ta_species_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &value, 1,
                        ta_species_step(mode, TA_SPECIES_FLAT_ISARRAY), NULL});
                else value = ta_pack_value(TA_BOOLEAN, ta_tag_kind(value.bits) == TA_ARRAY);
                /* fall through */
            case TA_SPECIES_FLAT_ISARRAY: {
                bool array;
                if (!ta_species_truth(state, value, &array)) return false;
                if (!ta_flat_advance(state, driver)) return false;
                if (!array) {
                    if (locals[TA_SPECIES_TO].number >= ta_species_safe)
                        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
                    value = locals[TA_SPECIES_SOURCE];
                    got = ta_species_define(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_FLAT_DEFINED), &value});
                    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                    phase = TA_SPECIES_FLAT_DEFINED;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_SOURCE], ta_species_key(TA_FIELD_LENGTH),
                    ta_species_step(mode, TA_SPECIES_FLAT_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_FLAT_LENGTH_GOT: { /* LengthOfArrayLike(element): its level, one depth less. */
                got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_FLAT_LENGTH_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                double length = value.number < 0 ? 0 : value.number > ta_species_safe ? ta_species_safe : value.number;
                double depth = ta_flat_field(state, driver, TA_FLAT_DEPTH).number - 1;
                if (!ta_flat_push(state, driver, &(ta_flat_level){locals[TA_SPECIES_SOURCE], length, depth})) return false;
                locals[TA_SPECIES_SOURCE] = undefined;
                phase = TA_SPECIES_FLAT_NEXT;
                break;
            }
            case TA_SPECIES_FLAT_DEFINED: {
                bool defined;
                if (!ta_species_truth(state, value, &defined)) return false;
                if (!defined) return ta_species_refused(state, TA_SPECIES_DEFINED);
                locals[TA_SPECIES_TO].number += 1;
                locals[TA_SPECIES_SOURCE] = undefined;
                phase = TA_SPECIES_FLAT_NEXT;
                break;
            }
            case TA_SPECIES_SHIFT: { /* splice's tail moved by itemCount - actualDeleteCount, k down or up. */
                double items = ta_species_items(state, driver), removed = ta_species_count(state, driver, TA_SPECIES_COUNT);
                double start = ta_species_count(state, driver, TA_SPECIES_START), length = ta_species_count(state, driver, TA_SPECIES_LENGTH);
                double k = locals[TA_SPECIES_INDEX].number, from;
                if (items < removed) {
                    if (k >= length - removed) {
                        locals[TA_SPECIES_INDEX] = ta_species_number(length);
                        phase = TA_SPECIES_TRIM;
                        break;
                    }
                    from = k + removed;
                } else {
                    if (k <= start) {
                        phase = TA_SPECIES_INSERT;
                        break;
                    }
                    from = k + removed - 1;
                }
                const ta_binary64 arguments[2] = {locals[TA_SPECIES_OBJECT], ta_species_number(from)};
                got = ta_species_reflect(state, driver, &(ta_species_request){TA_NATIVE_STATIC_REFLECT_HAS, arguments, 2, ta_species_step(mode, TA_SPECIES_SHIFT_HAS), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_SHIFT_HAS: {
                double items = ta_species_items(state, driver), removed = ta_species_count(state, driver, TA_SPECIES_COUNT);
                double k = locals[TA_SPECIES_INDEX].number;
                bool down = items < removed;
                double from = down ? k + removed : k + removed - 1, to = down ? k + items : k + items - 1;
                bool present;
                if (!ta_species_truth(state, value, &present)) return false;
                if (!present) {
                    got = ta_species_delete(state, driver, (ta_species_removal){to, ta_species_step(mode, TA_SPECIES_SHIFTED)});
                    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                    value = ta_pack_value(TA_BOOLEAN, 1);
                    phase = TA_SPECIES_SHIFTED;
                    break;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SPECIES_OBJECT], ta_species_number(from),
                    ta_species_step(mode, TA_SPECIES_SHIFT_GOT), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_SPECIES_SHIFT_GOT: {
                double items = ta_species_items(state, driver), removed = ta_species_count(state, driver, TA_SPECIES_COUNT);
                double k = locals[TA_SPECIES_INDEX].number, to = items < removed ? k + items : k + items - 1;
                return ta_species_set(state, driver, &(ta_species_write){locals[TA_SPECIES_OBJECT], ta_species_number(to), value,
                    ta_species_step(mode, TA_SPECIES_SHIFTED)});
            }
            case TA_SPECIES_SHIFTED: {
                bool done;
                if (!ta_species_truth(state, value, &done)) return false;
                if (!done) return ta_species_refused(state, TA_SPECIES_SHIFTED);
                bool down = ta_species_items(state, driver) < ta_species_count(state, driver, TA_SPECIES_COUNT);
                locals[TA_SPECIES_INDEX].number += down ? 1 : -1;
                phase = TA_SPECIES_SHIFT;
                break;
            }
            case TA_SPECIES_TRIM: { /* DeletePropertyOrThrow(O, k - 1) while k > len - actualDeleteCount + itemCount. */
                double k = locals[TA_SPECIES_INDEX].number;
                if (k <= ta_species_count(state, driver, TA_SPECIES_LENGTH) - ta_species_count(state, driver, TA_SPECIES_COUNT) +
                        ta_species_items(state, driver)) {
                    phase = TA_SPECIES_INSERT;
                    break;
                }
                got = ta_species_delete(state, driver, (ta_species_removal){k - 1, ta_species_step(mode, TA_SPECIES_TRIMMED)});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                value = ta_pack_value(TA_BOOLEAN, 1);
            }
            /* fall through */
            case TA_SPECIES_TRIMMED: {
                bool done;
                if (!ta_species_truth(state, value, &done)) return false;
                if (!done) return ta_species_refused(state, TA_SPECIES_TRIMMED);
                locals[TA_SPECIES_INDEX].number -= 1;
                phase = TA_SPECIES_TRIM;
                break;
            }
            case TA_SPECIES_INSERT: { /* Set(O, actualStart + i, item, true), then Set(O, "length"). */
                double i = ta_species_count(state, driver, TA_SPECIES_CURSOR), items = ta_species_items(state, driver);
                double start = ta_species_count(state, driver, TA_SPECIES_START);
                if (i >= items) {
                    double length = ta_species_count(state, driver, TA_SPECIES_LENGTH) - ta_species_count(state, driver, TA_SPECIES_COUNT) + items;
                    return ta_species_set(state, driver, &(ta_species_write){locals[TA_SPECIES_OBJECT], ta_species_key(TA_FIELD_LENGTH),
                        ta_species_number(length), ta_species_step(mode, TA_SPECIES_OBJECT_LENGTH)});
                }
                return ta_species_set(state, driver, &(ta_species_write){locals[TA_SPECIES_OBJECT], ta_species_number(start + i),
                    ta_species_argument(state, driver, 2 + (uint32_t)i), ta_species_step(mode, TA_SPECIES_INSERTED)});
            }
            case TA_SPECIES_INSERTED: {
                bool done;
                if (!ta_species_truth(state, value, &done)) return false;
                if (!done) return ta_species_refused(state, TA_SPECIES_INSERTED);
                if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_CURSOR, ta_species_count(state, driver, TA_SPECIES_CURSOR) + 1})) return false;
                phase = TA_SPECIES_INSERT;
                break;
            }
            case TA_SPECIES_OBJECT_LENGTH: {
                bool done;
                if (!ta_species_truth(state, value, &done)) return false;
                if (!done) return ta_species_refused(state, TA_SPECIES_OBJECT_LENGTH);
                return ta_driver_return(state, driver, locals[TA_SPECIES_RESULT]);
            }
            default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
    }
}

/* The view modes keep in the record: len (the receiver's length before the conversions), the start
 * index, the new length, whether a subarray's construct omits its length (a length-tracking
 * receiver and no end; LAST), and a subarray's byte offset (CURSOR); the source operand holds a
 * subarray's ArrayBuffer. */

/* The constructor SpeciesConstructor answers when it finds none: the receiver's own kind's. */
static ta_binary64 ta_species_default(ta_tinyscript_executor *state, const ta_frame *driver, unsigned mode)
{
    if (mode == TA_SPECIES_BUFFER) return ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAYBUFFER);
    if (mode == TA_SPECIES_SHARED) return ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER);
    const ta_byte_box *box = ta_byte_array_at(state, driver->locals[TA_SPECIES_OBJECT]);
    return ta_pack_value(TA_NATIVE, box ? ta_typedarray_constructor(box->type) : 0);
}

/* Construct(C, argumentList) as a request: a subarray's «buffer, beginByteOffset[, newLength]»
 * (TypedArraySpeciesCreate), an ArrayBuffer slice's «newLen». */
static bool ta_species_view_construct(ta_tinyscript_executor *state, ta_frame *driver, ta_species_at at)
{
    ta_binary64 *locals = driver->locals, constructor = at.value;
    if (!ta_require_constructor(state, constructor) || !ta_construct_receiver(state, constructor, constructor)) return false;
    ta_binary64 receiver = ta_pop_slot(state), arguments[3];
    double length = ta_species_count(state, driver, TA_SPECIES_COUNT);
    uint32_t count = 1;
    arguments[0] = ta_species_number(length);
    if (at.mode == TA_SPECIES_SUBARRAY) {
        const ta_byte_box *box = ta_byte_array_at(state, locals[TA_SPECIES_OBJECT]);
        if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double begin = ta_species_count(state, driver, TA_SPECIES_CURSOR) +
            ta_species_count(state, driver, TA_SPECIES_START) * (double)ta_element_size(box->type);
        arguments[0] = locals[TA_SPECIES_SOURCE];
        arguments[1] = ta_species_number(begin);
        arguments[2] = ta_species_number(length);
        count = ta_species_count(state, driver, TA_SPECIES_LAST) != 0 ? 2 : 3;
    }
    locals[TA_SPECIES_VALUE] = receiver;
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, receiver, arguments, count,
        ta_species_step(at.mode, TA_SPECIES_VIEW_MADE)});
}

/* The constructed object checked: a subarray's is a typed array in bounds of the receiver's content
 * type (ValidateTypedArray); an ArrayBuffer slice's is another ArrayBuffer, neither shared, immutable
 * nor detached, of at least newLen bytes, into which the bytes still in the receiver are copied. */
static bool ta_species_view_made(ta_tinyscript_executor *state, ta_frame *driver, ta_species_at at)
{
    ta_binary64 *locals = driver->locals, value = at.value;
    if (!ta_object_type(ta_tag_kind(value.bits))) value = locals[TA_SPECIES_VALUE]; /* A primitive result leaves its receiver. */
    locals[TA_SPECIES_VALUE] = ta_pack_value(TA_VOID, 0);
    if (at.mode == TA_SPECIES_SUBARRAY) {
        const ta_byte_box *made = ta_byte_array_at(state, value), *exemplar = ta_byte_array_at(state, locals[TA_SPECIES_OBJECT]);
        if (!made) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor did not make a typed array");
        if (ta_detached_view(state, value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a typed array out of bounds");
        if (exemplar && (made->type >= TA_ELEMENT_BIGINT64) != (exemplar->type >= TA_ELEMENT_BIGINT64))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot mix BigInt and other types, use explicit conversions");
        return ta_driver_return(state, driver, value);
    }
    /* ArrayBuffer's checks (25.1.6.7 steps 16 to 22) and SharedArrayBuffer's (25.2.5.6 steps 15 to
     * 18), whose sameness is of the data blocks, so a second object over the receiver's block fails. */
    bool shared = at.mode == TA_SPECIES_SHARED;
    const ta_buffer_box *made = ta_buffer_at(state, value), *source = ta_buffer_at(state, locals[TA_SPECIES_OBJECT]);
    if (!made || made->shared != shared)
        return ta_language_error(state, TA_ERROR_TYPEERROR, shared ? "The species constructor did not make a SharedArrayBuffer" :
            "The species constructor did not make an ArrayBuffer");
    if (made->immutable) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made an immutable ArrayBuffer");
    if (made->detached) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a detached ArrayBuffer");
    if (value.bits == locals[TA_SPECIES_OBJECT].bits || (shared && source && made->store == source->store))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor answered the buffer being sliced");
    double count = ta_species_count(state, driver, TA_SPECIES_COUNT), first = ta_species_count(state, driver, TA_SPECIES_START);
    if ((double)made->length < count) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a buffer that is too short");
    if (!source || source->detached) return ta_detached_error(state);
    double copied = first < (double)source->length ? (double)source->length - first : 0;
    if (copied > count) copied = count;
    if (copied > 0) ta_copy(ta_store_data(state, made->store), ta_store_data(state, source->store) + (size_t)first, (size_t)copied);
    return ta_driver_return(state, driver, value);
}

/* %TypedArray%.prototype.subarray (23.2.3.30), ArrayBuffer.prototype.slice (25.1.6.7) and
 * SharedArrayBuffer.prototype.slice (25.2.5.6): start and
 * end by ToIntegerOrInfinity, then SpeciesConstructor (7.3.22), each Get with ta_driver_get, then
 * the construct and the result's checks. */
static bool ta_species_view(ta_tinyscript_executor *state, ta_frame *driver, ta_species_at at)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), value = at.value;
    unsigned mode = at.mode;
    ta_driver_got got;
    switch (at.phase) {
        case TA_SPECIES_VIEW:
            value = ta_species_arguments(state, driver) ? ta_species_argument(state, driver, 0) : undefined;
            /* fall through */
        case TA_SPECIES_VIEW_BEGIN: {
            got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_VIEW_BEGIN), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            double length = ta_species_count(state, driver, TA_SPECIES_LENGTH);
            if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_START, ta_species_position(value.number, length)})) return false;
            value = ta_species_arguments(state, driver) > 1 ? ta_species_argument(state, driver, 1) : undefined;
            if (ta_tag_kind(value.bits) == TA_VOID) value = ta_species_number(length);
            else if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_LAST, 0})) return false;
        }
        /* fall through */
        case TA_SPECIES_VIEW_END: {
            got = ta_species_integer(state, driver, (ta_species_answer){ta_species_step(mode, TA_SPECIES_VIEW_END), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            double start = ta_species_count(state, driver, TA_SPECIES_START);
            double final = ta_species_position(value.number, ta_species_count(state, driver, TA_SPECIES_LENGTH));
            if (!ta_species_set_field(state, driver, (ta_species_slot){TA_SPECIES_COUNT, final > start ? final - start : 0})) return false;
            got = ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_SPECIES_OBJECT], ta_species_key(TA_FIELD_CONSTRUCTOR),
                ta_species_step(mode, TA_SPECIES_VIEW_CONSTRUCTOR), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        }
        /* fall through */
        case TA_SPECIES_VIEW_CONSTRUCTOR: {
            uint8_t kind = ta_tag_kind(value.bits);
            if (kind == TA_VOID)
                return ta_species_view_construct(state, driver, (ta_species_at){mode, 0, ta_species_default(state, driver, mode)});
            if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object.constructor is not an object");
            got = ta_driver_get(state, driver, &(ta_driver_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_SPECIES),
                ta_species_step(mode, TA_SPECIES_VIEW_SPECIES), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        }
        /* fall through */
        case TA_SPECIES_VIEW_SPECIES: {
            uint8_t kind = ta_tag_kind(value.bits);
            if (kind == TA_VOID || kind == TA_NULL) value = ta_species_default(state, driver, mode);
            return ta_species_view_construct(state, driver, (ta_species_at){mode, 0, value});
        }
        case TA_SPECIES_VIEW_MADE: return ta_species_view_made(state, driver, at);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_species_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_species_at at = {input->step / TA_SPECIES_PHASES, input->step % TA_SPECIES_PHASES, input->value};
    return at.mode >= TA_SPECIES_SUBARRAY ? ta_species_view(state, driver, at) : ta_species_run(state, driver, at);
}

/* Whether a value read from an object is guest code the array native refuses: a getter of the
 * program's, or an object whose conversion may call one. */
static bool ta_species_guest_value(ta_tinyscript_executor *state, uint64_t raw)
{
    uint8_t kind = ta_tag_kind(raw);
    if (kind == 0) return true;
    if (kind != TA_ACCESSOR) return ta_object_type(kind);
    ta_accessor_descriptor pair;
    return !ta_accessor_pair(state, raw, &pair) || (ta_callable(pair.get) && ta_tag_kind(pair.get.bits) != TA_NATIVE);
}

/* Whether reading an object can run guest code the array native refuses: a Proxy, a length that
 * is a getter or an object (an array's is its own number), concat's Symbol.isConcatSpreadable that
 * is a getter. */
static bool ta_species_guest_read(ta_tinyscript_executor *state, ta_binary64 item, bool concat)
{
    uint8_t kind = ta_tag_kind(item.bits);
    if (!ta_object_type(kind) || ta_callable(item)) return false;
    if (ta_proxy_object(state, item)) return true;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (kind != TA_ARRAY) {
        ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
        ta_chain_lookup(state, (ta_key_query){item, &length}, &raw);
        if (ta_species_guest_value(state, raw)) return true;
    }
    if (!concat) return false;
    ta_key spreadable = ta_protocol_key(TA_WELL_KNOWN_ISCONCATSPREADABLE);
    raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){item, &spreadable}, &raw);
    return ta_tag_kind(raw) != TA_ACCESSOR ? ta_tag_kind(raw) == 0 : ta_species_guest_value(state, raw);
}

/* A subarray's or an ArrayBuffer slice's start: whether it meets guest code (a start or end that is
 * an object, or a species that is not plainly the receiver's kind's), the receiver's length before
 * the conversions, and a subarray's length-tracking flag, byte offset and ArrayBuffer. A receiver
 * the native refuses (no typed array; a shared or detached ArrayBuffer) stays the native's. */
typedef struct { bool guest; double length, tracking, offset; ta_binary64 buffer; } ta_species_shape;

/* Whether an ArrayBuffer or SharedArrayBuffer slice's SpeciesConstructor is plainly the receiver's
 * kind's intrinsic: the receiver's constructor is it, and its @@species the intrinsic getter. */
static bool ta_species_buffer_plain(ta_tinyscript_executor *state, ta_binary64 receiver, bool shared)
{
    ta_binary64 standard = ta_pack_value(TA_NATIVE, shared ? TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER : TA_NATIVE_GLOBAL_ARRAYBUFFER);
    ta_binary64 holder = standard;
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw);
    if (raw != standard.bits || !ta_function_properties(state, &holder)) return false;
    raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, &species}, &raw);
    ta_accessor_descriptor pair;
    return ta_tag_kind(raw) == TA_ACCESSOR && ta_accessor_pair(state, raw, &pair) &&
        pair.get.bits == ta_pack_value(TA_NATIVE, shared ? TA_NATIVE_GET_SHAREDARRAYBUFFER_SPECIES : TA_NATIVE_GET_ARRAYBUFFER_SPECIES).bits;
}

static bool ta_species_view_shape(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_species_shape *shape)
{
    ta_binary64 receiver = call->frame[0];
    bool converts = false;
    for (uint32_t i = 0; i < call->count && i < 2; ++i) converts = converts || ta_object_type(ta_tag_kind(call->frame[2 + i].bits));
    if (call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY) {
        if (!ta_byte_array_at(state, receiver)) return true;
        shape->guest = converts || !ta_typed_default_species(state, receiver);
        if (!shape->guest) return true;
        if (!ta_view_buffer(state, receiver)) return false;
        const ta_byte_box *box = ta_byte_array_at(state, receiver);
        shape->length = ta_typed_length(state, receiver);
        shape->tracking = box->tracking;
        shape->offset = box->offset;
        shape->buffer = ta_pack_value(TA_RECORD, box->buffer);
        return true;
    }
    bool shared = call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE;
    const ta_buffer_box *buffer = ta_buffer_at(state, receiver);
    if (!buffer || buffer->shared != shared || buffer->detached) return true;
    shape->guest = converts || !ta_species_buffer_plain(state, receiver, shared);
    shape->length = buffer->length;
    return true;
}

bool ta_species_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven)
{
    ta_binary64 receiver = call->frame[0], undefined = ta_pack_value(TA_VOID, 0), zero = ta_species_number(0);
    bool concat = call->id == TA_NATIVE_PROTO_ARRAY_CONCAT;
    bool view = call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY || call->id == TA_NATIVE_PROTO_ARRAYBUFFER_SLICE ||
        call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE;
    ta_species_shape shape = {.buffer = undefined};
    if (view && !ta_species_view_shape(state, call, &shape)) return false;
    bool guest = shape.guest;
    if (!view) {
        guest = ta_species_guest_read(state, receiver, concat) ||
            (ta_tag_kind(receiver.bits) == TA_ARRAY && !ta_default_array_species(state, receiver));
        for (uint32_t i = 0; concat && !guest && i < call->count; ++i) guest = ta_species_guest_read(state, call->frame[2 + i], true);
        /* An index getter on the receiver, an item or their chains: the driver's Get runs it. */
        if (!guest && !ta_elements_getters(state, receiver, &guest)) return false;
        for (uint32_t i = 0; concat && !guest && i < call->count; ++i)
            if (!ta_elements_getters(state, call->frame[2 + i], &guest)) return false;
    }
    /* flat reads nested arrays the receiver's scan does not reach: once the program has made a Proxy
     * or a getter, one of them may be either. */
    if (call->id == TA_NATIVE_PROTO_ARRAY_FLAT && ta_object_type(ta_tag_kind(receiver.bits)))
        guest = guest || state->hot.has_proxies || state->hot.has_guest_accessors;
    *driven = guest;
    if (!guest) return true;
    const ta_binary64 fields[TA_SPECIES_ARGUMENTS] = {
        [TA_SPECIES_LENGTH] = ta_species_number(shape.length), [TA_SPECIES_START] = zero, [TA_SPECIES_COUNT] = zero,
        [TA_SPECIES_LAST] = ta_species_number(shape.tracking), [TA_SPECIES_CURSOR] = ta_species_number(shape.offset), [TA_SPECIES_OWN] = zero,
    };
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_SPECIES_ARGUMENTS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_species_store(state, &(ta_species_entry){record, TA_SPECIES_ARGUMENTS + i, call->frame[2 + i]})) return false;
    unsigned mode = concat ? TA_SPECIES_CONCAT : call->id == TA_NATIVE_PROTO_ARRAY_SPLICE ? TA_SPECIES_SPLICE :
        call->id == TA_NATIVE_PROTO_ARRAY_FLAT ? TA_SPECIES_FLAT :
        call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY ? TA_SPECIES_SUBARRAY :
        call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE ? TA_SPECIES_SHARED : view ? TA_SPECIES_BUFFER : TA_SPECIES_SLICE;
    state->hot.value_count = call->base;
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_SPECIES_OBJECT - 1] = receiver, [TA_SPECIES_RESULT - 1] = undefined, [TA_SPECIES_RECORD - 1] = record,
        [TA_SPECIES_INDEX - 1] = zero, [TA_SPECIES_TO - 1] = zero, [TA_SPECIES_SOURCE - 1] = shape.buffer, [TA_SPECIES_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SPECIES, .operands = operands, .count = TA_DRIVER_SLOTS - 1,
            .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_species_step(mode, view ? TA_SPECIES_VIEW : TA_SPECIES_START_READ));
    return true;
}
