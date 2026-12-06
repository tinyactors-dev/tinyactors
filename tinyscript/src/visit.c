/* Array's callback methods as a native driver (d-native-builtins, docs/native-drivers.md): forEach,
 * map, filter, some, every, find, findLast, findIndex, findLastIndex, reduce and reduceRight over an
 * array receiver (23.1.3). The loop, the element reads and the result's writes are C; each callback
 * call is a request, and so is an index getter's (the element's Get). The driver never calls guest
 * code from C (d-native-reentry): every step ends in a request, a return or a throw.
 *
 * The receiver is an array or an ordinary object whose length C reads (ta_visit_length).
 *
 * The frame's operands (locals 1 to 7): the receiver O, the callback, thisArg (a reduce's accumulator),
 * len, k, the result A (a reduce's whether it has an accumulator), and the element's value kValue
 * after its Get. The step's word holds the visitor mode (ta_visitor_modes, 1 to 11) above the phase. */
#include "runtime.h"

enum { TA_VISIT_LIST = 1, TA_VISIT_CALLBACK, TA_VISIT_THIS, TA_VISIT_LENGTH, TA_VISIT_INDEX, TA_VISIT_RESULT, TA_VISIT_VALUE };
enum { TA_VISIT_ACCUMULATOR = TA_VISIT_THIS, TA_VISIT_ACCUMULATED = TA_VISIT_RESULT };
/* The modes, as array-visitors.xsl numbers them (its methods in order). */
enum {
    TA_VISIT_FOREACH = 1, TA_VISIT_MAP, TA_VISIT_FILTER, TA_VISIT_SOME, TA_VISIT_EVERY, TA_VISIT_FIND, TA_VISIT_FINDLAST,
    TA_VISIT_FINDINDEX, TA_VISIT_FINDLASTINDEX, TA_VISIT_REDUCE, TA_VISIT_REDUCERIGHT, TA_VISIT_MODES
};
/* A phase: the next index to visit, an index getter's result, a callback's result; and a typed
 * array's TypedArraySpeciesCreate: its start, the constructor's getter's result, the species getter's
 * result, the species constructor's result. */
enum {
    TA_VISIT_NEXT, TA_VISIT_GOT, TA_VISIT_CALLED, TA_VISIT_CREATE, TA_VISIT_CONSTRUCTOR, TA_VISIT_SPECIES, TA_VISIT_MADE,
    TA_VISIT_PHASES = 8
};
/* At most this many absent indices are skipped in one step: a sparse array's holes cost fuel too. */
enum { TA_VISIT_SKIP = 256 };

static bool ta_visit_reverse(unsigned mode)
{
    return mode == TA_VISIT_FINDLAST || mode == TA_VISIT_FINDLASTINDEX || mode == TA_VISIT_REDUCERIGHT;
}

static bool ta_visit_reduces(unsigned mode)
{
    return mode == TA_VISIT_REDUCE || mode == TA_VISIT_REDUCERIGHT;
}

static uint32_t ta_visit_step(unsigned mode, unsigned phase)
{
    return mode * TA_VISIT_PHASES + phase;
}

/* Whether the receiver is a typed array, which only %TypedArray%.prototype's methods drive: Array's
 * methods leave a typed array to the guest visitor (ta_visit_length). Every index below len is
 * present, its Get undefined once out of bounds; map's and filter's results are typed arrays. */
static bool ta_visit_typed(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_byte_array_at(state, driver->locals[TA_VISIT_LIST]) != NULL;
}

/* The element at index of the receiver, as HasProperty and Get read it: false in *present when no
 * own or inherited property has the index; its raw word otherwise, which may be an accessor. */
typedef struct { uint64_t raw; bool present; } ta_visit_element;

static ta_visit_element ta_visit_read(ta_tinyscript_executor *state, ta_binary64 list, double index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (array && array->elements.dense && index < array->elements.size)
        return (ta_visit_element){array->elements.values[(uint32_t)index], true};
    ta_visit_element element = {0};
    ta_key key = ta_index_key(index);
    element.present = ta_chain_lookup(state, (ta_key_query){list, &key}, &element.raw);
    return element;
}

static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

/* A driver and its method's mode. */
typedef struct { ta_frame *driver; unsigned mode; } ta_visit;

/* TypedArraySpeciesCreate(O, «count») (23.2.4.1) made: map's A before its loop, or filter's after
 * it, which takes the kept elements (the result operand, an array). */
static bool ta_visit_made(ta_tinyscript_executor *state, const ta_visit *visit, ta_binary64 made)
{
    ta_binary64 *locals = visit->driver->locals;
    if (visit->mode == TA_VISIT_MAP) {
        locals[TA_VISIT_RESULT] = made;
        return ta_visit_next(state, visit->driver, visit->mode);
    }
    const ta_array *kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    if (!kept) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t index = 0; index < kept->length; ++index) {
        ta_binary64 value = {.bits = ta_visit_read(state, locals[TA_VISIT_RESULT], index).raw};
        if (!ta_typed_write(state, &(ta_typed_slot){made, index, value})) return false;
        kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    }
    return ta_driver_return(state, visit->driver, made);
}

/* The species' count: len for map, the kept elements' for filter. */
static double ta_visit_count(const ta_tinyscript_executor *state, const ta_visit *visit)
{
    ta_binary64 *locals = visit->driver->locals;
    if (visit->mode == TA_VISIT_MAP) return locals[TA_VISIT_LENGTH].number;
    const ta_array *kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    return kept ? kept->length : 0;
}

/* The steps of TypedArraySpeciesCreate after its start (ta_visit_create) read O.constructor: with
 * the constructor (CONSTRUCTOR), its @@species (SPECIES), or the species constructor's result
 * (MADE). The value operand holds the constructor, then the species. A plain read is C; a getter is
 * a request, and the intrinsic %TypedArray%[@@species] answers its receiver. */
typedef struct { unsigned phase; ta_binary64 value; } ta_visit_outcome;

static bool ta_visit_species(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    unsigned phase = outcome->phase;
    ta_binary64 value = outcome->value;
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, list = locals[TA_VISIT_LIST];
    ta_binary64 fallback = ta_typed_constructor(state, list), undefined = ta_pack_value(TA_VOID, 0);
    double count = ta_visit_count(state, visit);
    if (phase == TA_VISIT_CONSTRUCTOR) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_VOID) value = fallback;
        else if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object.constructor is not an object");
        else {
            if (ta_proxy_object(state, value)) return ta_unsupported(state, "a typed array's constructor that is a Proxy");
            locals[TA_VISIT_VALUE] = value;
            ta_binary64 holder = value;
            if (!ta_function_properties(state, &holder)) return false;
            ta_key key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            uint64_t raw = undefined.bits;
            ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
            if (ta_tag_kind(raw) == TA_ACCESSOR) {
                ta_accessor_descriptor pair;
                if (!ta_accessor_pair(state, raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_SPECIES).bits) raw = locals[TA_VISIT_VALUE].bits;
                else if (ta_callable(pair.get))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, locals[TA_VISIT_VALUE], NULL, 0,
                        ta_visit_step(visit->mode, TA_VISIT_SPECIES)});
                else raw = undefined.bits;
            }
            value = (ta_binary64){.bits = raw};
        }
        phase = TA_VISIT_SPECIES;
    }
    if (phase == TA_VISIT_SPECIES) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_VOID || kind == TA_NULL || value.bits == fallback.bits) {
            if (!ta_typed_create(state, list, count)) return false;
            return ta_visit_made(state, visit, ta_pop_slot(state));
        }
        if (!ta_require_constructor(state, value)) return false;
        ta_binary64 arguments[1] = {ta_pack_value(TA_NUMBER, count)};
        return ta_driver_construct(state, driver, &(ta_driver_call_spec){value, undefined, arguments, 1,
            ta_visit_step(visit->mode, TA_VISIT_MADE)});
    }
    if (!ta_typed_species_result(state, &(ta_typed_species){value, list, count})) return false;
    return ta_visit_made(state, visit, value);
}

/* TypedArraySpeciesCreate's start: Get(O, "constructor"), a request when it is a getter. */
static bool ta_visit_create(ta_tinyscript_executor *state, const ta_visit *visit)
{
    ta_binary64 list = visit->driver->locals[TA_VISIT_LIST];
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    uint64_t raw = ta_pack_value(TA_VOID, 0).bits;
    ta_chain_lookup(state, (ta_key_query){list, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_callable(pair.get))
            return ta_driver_call(state, visit->driver, &(ta_driver_call_spec){pair.get, list, NULL, 0,
                ta_visit_step(visit->mode, TA_VISIT_CONSTRUCTOR)});
        raw = ta_pack_value(TA_VOID, 0).bits;
    }
    return ta_visit_species(state, visit, &(ta_visit_outcome){TA_VISIT_CONSTRUCTOR, {.bits = raw}});
}

static bool ta_visit_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    bool typed = ta_visit_typed(state, driver);
    if (typed && mode == TA_VISIT_MAP) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
    if (typed && mode == TA_VISIT_FILTER) return ta_visit_create(state, &(ta_visit){driver, mode});
    switch (mode) {
        case TA_VISIT_MAP: {
            /* ArraySpeciesCreate(O, len): its holes stay, and its length is len. */
            const ta_array *existing = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
            ta_array *result = existing ? ta_writable_array(state, existing, ta_unpack_scalar(locals[TA_VISIT_RESULT])) : NULL;
            if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (result->length < locals[TA_VISIT_LENGTH].number) result->length = (uint32_t)locals[TA_VISIT_LENGTH].number;
            return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
        }
        case TA_VISIT_FILTER: return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
        case TA_VISIT_SOME: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
        case TA_VISIT_EVERY: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: return ta_driver_return(state, driver, ta_pack_value(TA_NUMBER, -1));
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT:
            if (locals[TA_VISIT_ACCUMULATED].number == 0) {
                state->hot.value_count = driver->value_base;
                ta_pop_frame(state);
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Reduce of empty array with no initial value");
            }
            return ta_driver_return(state, driver, locals[TA_VISIT_ACCUMULATOR]);
        default: return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    }
}

/* The callback's call for the element whose value is in kValue: (kValue, k, O) with thisArg, or a
 * reduce's (accumulator, kValue, k, O). A reduce without an accumulator takes the element as its
 * first and goes on to the next index. */
static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

static bool ta_visit_call(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    if (ta_visit_reduces(mode) && locals[TA_VISIT_ACCUMULATED].number == 0) {
        locals[TA_VISIT_ACCUMULATOR] = locals[TA_VISIT_VALUE];
        locals[TA_VISIT_ACCUMULATED] = (ta_binary64){.number = 1};
        locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
        return ta_visit_next(state, driver, mode);
    }
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (ta_visit_reduces(mode)) {
        ta_binary64 arguments[4] = {locals[TA_VISIT_ACCUMULATOR], locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX], locals[TA_VISIT_LIST]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], undefined, arguments, 4,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
    ta_binary64 arguments[3] = {locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX], locals[TA_VISIT_LIST]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
        ta_visit_step(mode, TA_VISIT_CALLED)});
}

/* Runs dense-array iterations whose callback is a single pure returning register block without
 * leaving the driver; returns true when the visit finished or paused, false to fall back to the
 * general path at the current index. */
static bool ta_visit_fast(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    ta_binary64 list = locals[TA_VISIT_LIST], callback = locals[TA_VISIT_CALLBACK];
    bool typed = ta_visit_typed(state, driver);
    if ((!typed && ta_tag_kind(list.bits) != TA_ARRAY) || ta_tag_kind(callback.bits) != TA_FUNCTION) return false;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callback));
    if (slot < TA_FIRST_GUEST_SLOT || !state->module->table_count ||
        slot >= state->module->tables[0].length || state->module->tables[0].slots[slot] == 0)
        return false;
    const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
    if (!fn->fast_entry) return false;
    const ta_array *array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
    if (!typed && (!array || !array->elements.dense)) return false;
    bool reverse = ta_visit_reverse(mode), reduces = ta_visit_reduces(mode);
    double length = locals[TA_VISIT_LENGTH].number;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    for (;;) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= length) return ta_visit_finish(state, driver, mode);
        if (state->native.journal.fuel < 4) return false;
        ta_binary64 element;
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = list, .index = k}, &element)) return false;
        } else {
            if (k < 0 || k >= array->elements.size) return false;
            element.bits = array->elements.values[(uint32_t)k];
            if (ta_tag_kind(element.bits) == TA_ACCESSOR) return false;
        }
        if (reduces && locals[TA_VISIT_ACCUMULATED].number == 0) {
            locals[TA_VISIT_ACCUMULATOR] = element;
            locals[TA_VISIT_ACCUMULATED] = (ta_binary64){.number = 1};
            locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
            continue;
        }
        ta_binary64 args[4];
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = callback, .arguments = args, .budget = limit, .undo = &undo};
        if (reduces) {
            args[0] = locals[TA_VISIT_ACCUMULATOR];
            args[1] = element;
            args[2] = ta_pack_value(TA_NUMBER, k);
            args[3] = list;
            call.receiver = undefined;
            call.count = 4;
        } else {
            args[0] = element;
            args[1] = ta_pack_value(TA_NUMBER, k);
            args[2] = list;
            call.receiver = locals[TA_VISIT_THIS];
            call.count = 3;
        }
        if (!ta_run_fast_function(state, fn, &call)) return false;
        state->native.journal.fuel -= (uint64_t)call.cost + 2;
        ta_binary64 value = call.result;
        if (reduces) {
            locals[TA_VISIT_ACCUMULATOR] = value;
        } else if (mode == TA_VISIT_MAP && typed) {
            if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], k, value})) return false;
        } else if (mode == TA_VISIT_MAP) {
            if (!ta_push_slot(state, locals[TA_VISIT_RESULT]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, k)) ||
                !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
            ta_drop(state, 1);
            array = ta_array_at(state, ta_unpack_scalar(list));
            if (!array || !array->elements.dense) {
                locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                return false;
            }
        } else if (mode != TA_VISIT_FOREACH) {
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            bool truth = ta_pop(state) != 0;
            if (mode == TA_VISIT_FILTER) {
                if (truth) {
                    const ta_array *result = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
                    if (!result || !ta_push_slot(state, locals[TA_VISIT_RESULT]) ||
                        !ta_push_slot(state, ta_pack_value(TA_NUMBER, result->length)) ||
                        !ta_push_slot(state, element) || !ta_define_array_result(state)) return false;
                    ta_drop(state, 1);
                    array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
                    if (!typed && (!array || !array->elements.dense)) {
                        locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                        return false;
                    }
                }
            } else if (mode == TA_VISIT_SOME && truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
            else if (mode == TA_VISIT_EVERY && !truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
            else if ((mode == TA_VISIT_FIND || mode == TA_VISIT_FINDLAST) && truth) return ta_driver_return(state, driver, element);
            else if ((mode == TA_VISIT_FINDINDEX || mode == TA_VISIT_FINDLASTINDEX) && truth)
                return ta_driver_return(state, driver, ta_pack_value(TA_NUMBER, k));
        }
        locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
    }
}

/* From k: the next present index (HasProperty), its value read (Get, an index getter's a request of
 * its own), then the callback's call; past the last index, the result. */
static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    if (ta_visit_fast(state, driver, mode)) return true;
    if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
    ta_binary64 *locals = driver->locals;
    bool reverse = ta_visit_reverse(mode);
    for (unsigned skipped = 0;; ++skipped) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= locals[TA_VISIT_LENGTH].number) return ta_visit_finish(state, driver, mode);
        if (ta_visit_typed(state, driver))
            return ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = k}, &locals[TA_VISIT_VALUE]) && ta_visit_call(state, driver, mode);
        if (skipped == TA_VISIT_SKIP) { /* Holes for this step's fuel: the run loop resumes the scan. */
            ta_driver_continue(driver, ta_visit_step(mode, TA_VISIT_NEXT));
            return true;
        }
        ta_visit_element element = ta_visit_read(state, locals[TA_VISIT_LIST], k);
        if (!element.present) {
            /* The find methods Get every index (23.1.3.9 to .12): a hole is undefined. */
            if (mode >= TA_VISIT_FIND && mode <= TA_VISIT_FINDLASTINDEX) {
                locals[TA_VISIT_VALUE] = ta_pack_value(TA_VOID, 0);
                return ta_visit_call(state, driver, mode);
            }
            locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
            continue;
        }
        if (ta_tag_kind(element.raw) == TA_ACCESSOR) {
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, element.raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_callable(pair.get))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, locals[TA_VISIT_LIST], NULL, 0,
                    ta_visit_step(mode, TA_VISIT_GOT)});
            element.raw = ta_pack_value(TA_VOID, 0).bits;
        }
        locals[TA_VISIT_VALUE] = (ta_binary64){.bits = element.raw};
        return ta_visit_call(state, driver, mode);
    }
}

/* The callback returned value for the element at k. */
static bool ta_visit_called(ta_tinyscript_executor *state, const ta_visit *visit, ta_binary64 value)
{
    ta_frame *driver = visit->driver;
    unsigned mode = visit->mode;
    ta_binary64 *locals = driver->locals;
    bool truth = false;
    if (mode != TA_VISIT_FOREACH && mode != TA_VISIT_MAP && !ta_visit_reduces(mode)) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        truth = ta_pop(state) != 0;
    }
    switch (mode) {
        case TA_VISIT_MAP: /* CreateDataPropertyOrThrow(A, k, mappedValue), or a typed array's Set(A, k, mappedValue, true). */
            if (ta_visit_typed(state, driver)) {
                if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, value})) return false;
                break;
            }
            if (!ta_push_slot(state, locals[TA_VISIT_RESULT]) || !ta_push_slot(state, locals[TA_VISIT_INDEX]) ||
                !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
            ta_drop(state, 1);
            break;
        case TA_VISIT_FILTER:
            if (truth) {
                const ta_array *result = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
                if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (!ta_push_slot(state, locals[TA_VISIT_RESULT]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, result->length)) ||
                    !ta_push_slot(state, locals[TA_VISIT_VALUE]) || !ta_define_array_result(state)) return false;
                ta_drop(state, 1);
            }
            break;
        case TA_VISIT_SOME: if (truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1)); break;
        case TA_VISIT_EVERY: if (!truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0)); break;
        case TA_VISIT_FIND: case TA_VISIT_FINDLAST: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_VALUE]); break;
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_INDEX]); break;
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT: locals[TA_VISIT_ACCUMULATOR] = value; break;
        default: break;
    }
    locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
    return ta_visit_next(state, driver, mode);
}

bool ta_visit_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_VISIT_PHASES, phase = input->step % TA_VISIT_PHASES;
    if (mode == 0 || mode >= TA_VISIT_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase == TA_VISIT_GOT) {
        driver->locals[TA_VISIT_VALUE] = input->value;
        return ta_visit_call(state, driver, mode);
    }
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase == TA_VISIT_CALLED)
        return ta_visit_called(state, &(ta_visit){driver, mode}, input->value);
    if (phase == TA_VISIT_CREATE) return ta_visit_create(state, &(ta_visit){driver, mode});
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase >= TA_VISIT_CONSTRUCTOR)
        return ta_visit_species(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
    return ta_visit_next(state, driver, mode);
}

/* LengthOfArrayLike(O) when C reads it with no guest code: an array's length, or an ordinary object's
 * length that is a data property holding a primitive (ToLength of ToNumber). -1 in *length for a
 * receiver the guest visitor takes: a Proxy, a typed array, a String object, a function, a length
 * that is a getter or an object (its ToPrimitive is guest code). Nothing observable happens before. */
static bool ta_visit_length(ta_tinyscript_executor *state, ta_binary64 list, double *length)
{
    *length = -1;
    uint8_t kind = ta_tag_kind(list.bits);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = array->length;
        return true;
    }
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(list)) : NULL;
    if (!record || record->indices != TA_INDICES_NONE || ta_proxy_object(state, list)) return true;
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw = ta_pack_value(TA_VOID, 0).bits;
    ta_chain_lookup(state, (ta_key_query){list, &key}, &raw);
    uint8_t found = ta_tag_kind(raw);
    if (found == TA_ACCESSOR || found == 0 || ta_object_type(found)) return true;
    if (!ta_push_slot(state, (ta_binary64){.bits = raw}) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    double n = ta_pop(state);
    *length = !(n >= 1) ? 0 : n >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)n;
    return true;
}

unsigned ta_visit_typed_mode(uint32_t id)
{
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_FOREACH: return TA_VISIT_FOREACH;
        case TA_NATIVE_PROTO_TYPEDARRAY_MAP: return TA_VISIT_MAP;
        case TA_NATIVE_PROTO_TYPEDARRAY_FILTER: return TA_VISIT_FILTER;
        case TA_NATIVE_PROTO_TYPEDARRAY_SOME: return TA_VISIT_SOME;
        case TA_NATIVE_PROTO_TYPEDARRAY_EVERY: return TA_VISIT_EVERY;
        case TA_NATIVE_PROTO_TYPEDARRAY_FIND: return TA_VISIT_FIND;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDLAST: return TA_VISIT_FINDLAST;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDINDEX: return TA_VISIT_FINDINDEX;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDLASTINDEX: return TA_VISIT_FINDLASTINDEX;
        case TA_NATIVE_PROTO_TYPEDARRAY_REDUCE: return TA_VISIT_REDUCE;
        case TA_NATIVE_PROTO_TYPEDARRAY_REDUCERIGHT: return TA_VISIT_REDUCERIGHT;
        default: return 0;
    }
}

bool ta_visit_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    *started = false;
    unsigned mode = request->mode;
    ta_binary64 list = request->list;
    if (mode == 0 || mode >= TA_VISIT_MODES) return true;
    double length;
    if (request->typed) {
        /* ValidateTypedArray (23.2.4.4), then len: a TypeError for another value or a detached buffer. */
        length = ta_typed_length(state, list);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, list)) return ta_detached_error(state);
    } else {
        if (!ta_visit_length(state, list, &length)) return false;
        /* A map's result past 2^32 - 1 elements is ArrayCreate's RangeError, which the guest body raises. */
        if (length < 0 || (mode == TA_VISIT_MAP && length > 4294967295.0)) return true;
        /* A species other than %Array% constructs the result through guest code: the guest body makes it. */
        if ((mode == TA_VISIT_MAP || mode == TA_VISIT_FILTER) && !ta_default_array_species(state, list)) return true;
    }
    state->hot.value_count = request->base;
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    ta_binary64 result = ta_pack_value(TA_VOID, 0), accumulator = request->option, accumulated = {.number = request->provided};
    /* A typed array's map makes its result by TypedArraySpeciesCreate first; filter keeps its
     * elements in an array, for the one it makes at the end. */
    if (mode == TA_VISIT_FILTER || (mode == TA_VISIT_MAP && !request->typed)) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        result = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    bool reduces = ta_visit_reduces(mode);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = list, [TA_VISIT_CALLBACK - 1] = request->callback,
        [TA_VISIT_THIS - 1] = reduces ? accumulator : request->option, [TA_VISIT_LENGTH - 1] = {.number = length},
        [TA_VISIT_INDEX - 1] = {.number = ta_visit_reverse(mode) ? length - 1 : 0},
        [TA_VISIT_RESULT - 1] = reduces ? accumulated : result, [TA_VISIT_VALUE - 1] = ta_pack_value(TA_VOID, 0),
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(mode, request->typed && mode == TA_VISIT_MAP ? TA_VISIT_CREATE : TA_VISIT_NEXT));
    *started = true;
    return true;
}
