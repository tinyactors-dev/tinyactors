/* Array's and %TypedArray%.prototype's callback methods as a native driver (d-native-builtins,
 * docs/native-drivers.md): forEach, map, filter, some, every, find, findLast, findIndex,
 * findLastIndex, reduce and reduceRight over an array receiver (23.1.3) or a typed array (23.2.3);
 * and the iteration driver (TA_DRIVER_ITERATE, at the end). The loop, the element reads and the result's writes are C; each callback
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
    TA_VISIT_FINDINDEX, TA_VISIT_FINDLASTINDEX, TA_VISIT_REDUCE, TA_VISIT_REDUCERIGHT,
    TA_VISIT_FROM, /* %TypedArray%.from: no array-visitors.xsl method; its list's elements mapped into a typed array. */
    TA_VISIT_SLICE, /* %TypedArray%.prototype.slice with a species of its own: its result made, then copied into. */
    TA_VISIT_PARAMS, /* URLSearchParams.prototype.forEach: (value, name, params) per pair of its live list. */
    TA_VISIT_MODES
};
/* A phase: the next index to visit, an index getter's result, a callback's result; a typed array's
 * TypedArraySpeciesCreate (from's TypedArrayCreateFromConstructor): its start, the constructor's
 * getter's result, the species getter's result, the constructor's result; and from's start, its
 * source's iterator method, and the list the iteration driver collected. */
enum {
    TA_VISIT_NEXT, TA_VISIT_GOT, TA_VISIT_CALLED, TA_VISIT_CREATE, TA_VISIT_CONSTRUCTOR, TA_VISIT_SPECIES, TA_VISIT_MADE,
    TA_VISIT_FROM_START, TA_VISIT_FROM_METHOD, TA_VISIT_COLLECTED, TA_VISIT_PHASES = 16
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
    if (visit->mode == TA_VISIT_SLICE) { /* 23.2.3.27 steps 14 and 15: the elements from k, read and set one by one. */
        double start = locals[TA_VISIT_INDEX].number, count = locals[TA_VISIT_LENGTH].number;
        if (count > 0 && ta_detached_view(state, locals[TA_VISIT_LIST])) return ta_detached_error(state);
        double end = start + count, length = ta_typed_length(state, locals[TA_VISIT_LIST]);
        if (end > length) end = length;
        for (double index = start; index < end; ++index) {
            ta_binary64 value;
            if (!ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = index}, &value) ||
                !ta_typed_write(state, &(ta_typed_slot){made, index - start, value})) return false;
        }
        return ta_driver_return(state, visit->driver, made);
    }
    if (visit->mode == TA_VISIT_MAP || visit->mode == TA_VISIT_FROM) {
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
    if (visit->mode == TA_VISIT_MAP || visit->mode == TA_VISIT_FROM || visit->mode == TA_VISIT_SLICE) return locals[TA_VISIT_LENGTH].number;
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
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 fallback = visit->mode == TA_VISIT_FROM ? undefined : ta_typed_constructor(state, list);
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
        if (visit->mode == TA_VISIT_FROM && ta_tag_kind(value.bits) == TA_NATIVE &&
            ta_typedarray_type((uint32_t)ta_unpack_scalar(value)) >= 0) { /* An intrinsic constructor: made in C. */
            if (!ta_typed_create(state, &(ta_typed_shape){(uint8_t)ta_typedarray_type((uint32_t)ta_unpack_scalar(value)), count})) return false;
            return ta_visit_made(state, visit, ta_pop_slot(state));
        }
        if (visit->mode != TA_VISIT_FROM && (kind == TA_VOID || kind == TA_NULL || value.bits == fallback.bits)) {
            if (!ta_typed_create(state, &(ta_typed_shape){(uint8_t)ta_typedarray_type((uint32_t)ta_unpack_scalar(fallback)), count})) return false;
            return ta_visit_made(state, visit, ta_pop_slot(state));
        }
        if (!ta_require_constructor(state, value) || !ta_construct_receiver(state, value, value)) return false;
        ta_binary64 receiver = ta_pop_slot(state), arguments[1] = {ta_pack_value(TA_NUMBER, count)};
        /* A primitive the constructor returns leaves its receiver, no typed array: the check's TypeError. */
        return ta_driver_construct(state, driver, &(ta_driver_call_spec){value, receiver, arguments, 1,
            ta_visit_step(visit->mode, TA_VISIT_MADE)});
    }
    ta_binary64 exemplar = visit->mode == TA_VISIT_FROM ? undefined : list;
    if (!ta_typed_species_result(state, &(ta_typed_species){value, exemplar, count})) return false;
    return ta_visit_made(state, visit, value);
}

/* TypedArraySpeciesCreate's start: Get(O, "constructor"), a request when it is a getter; from's
 * TypedArrayCreateFromConstructor(C, «len») takes its constructor as the species. */
static bool ta_visit_create(ta_tinyscript_executor *state, const ta_visit *visit)
{
    if (visit->mode == TA_VISIT_FROM)
        return ta_visit_species(state, visit, &(ta_visit_outcome){TA_VISIT_SPECIES, visit->driver->locals[TA_VISIT_VALUE]});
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
    if (mode == TA_VISIT_FROM) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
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
    if (mode == TA_VISIT_FROM) { /* mapfn(kValue, k) with thisArg, or with no mapfn the value as it is. */
        if (ta_tag_kind(locals[TA_VISIT_CALLBACK].bits) == TA_VOID) {
            if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, locals[TA_VISIT_VALUE]}))
                return false;
            locals[TA_VISIT_INDEX].number += 1;
            return ta_visit_next(state, driver, mode);
        }
        ta_binary64 arguments[2] = {locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 2,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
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
    if (mode == TA_VISIT_FROM) return false;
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
    if (mode == TA_VISIT_PARAMS) { /* The list is read again at each index: the callback may change it. */
        ta_binary64 *locals = driver->locals;
        ta_params_pair pair = {.index = (uint32_t)locals[TA_VISIT_INDEX].number};
        if (!ta_params_entry(state, locals[TA_VISIT_LIST], &pair)) return false;
        if (!pair.present) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
        ta_binary64 arguments[3] = {pair.value, pair.name, locals[TA_VISIT_LIST]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
    if (ta_visit_fast(state, driver, mode)) return true;
    if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
    ta_binary64 *locals = driver->locals;
    bool reverse = ta_visit_reverse(mode), typed = ta_visit_typed(state, driver);
    /* from with no mapfn writes each value as it reads it, with no request. */
    bool copies = mode == TA_VISIT_FROM && ta_tag_kind(locals[TA_VISIT_CALLBACK].bits) == TA_VOID;
    for (unsigned skipped = 0;; ++skipped) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= locals[TA_VISIT_LENGTH].number) return ta_visit_finish(state, driver, mode);
        if (skipped == TA_VISIT_SKIP) { /* Holes or copies for this step's fuel: the run loop resumes the scan. */
            ta_driver_continue(driver, ta_visit_step(mode, TA_VISIT_NEXT));
            return true;
        }
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = k}, &value)) return false;
        } else {
            ta_visit_element element = ta_visit_read(state, locals[TA_VISIT_LIST], k);
            /* The find methods and from Get every index (23.1.3.9 to .12, 23.2.2.1): a hole is undefined. */
            if (!element.present && !((mode >= TA_VISIT_FIND && mode <= TA_VISIT_FINDLASTINDEX) || mode == TA_VISIT_FROM)) {
                locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                continue;
            }
            if (element.present && ta_tag_kind(element.raw) == TA_ACCESSOR) {
                ta_accessor_descriptor pair;
                if (!ta_accessor_pair(state, element.raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (ta_callable(pair.get))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, locals[TA_VISIT_LIST], NULL, 0,
                        ta_visit_step(mode, TA_VISIT_GOT)});
            } else if (element.present) value.bits = element.raw;
        }
        if (copies) {
            if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], k, value})) return false;
            locals[TA_VISIT_INDEX].number += 1;
            continue;
        }
        locals[TA_VISIT_VALUE] = value;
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
    if (mode != TA_VISIT_FOREACH && mode != TA_VISIT_MAP && mode != TA_VISIT_FROM && mode != TA_VISIT_PARAMS && !ta_visit_reduces(mode)) {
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
        case TA_VISIT_FROM: /* Set(targetObj, Pk, mappedValue, true). */
            if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, value})) return false;
            break;
        default: break;
    }
    locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
    return ta_visit_next(state, driver, mode);
}

static bool ta_visit_length(ta_tinyscript_executor *state, ta_binary64 list, double *length);

/* Whether an array's iteration reads its elements in order as the array-like path does: a dense
 * array or a typed array whose @@iterator and %ArrayIteratorPrototype%.next are the intrinsic ones. */
static bool ta_visit_plain_iteration(const ta_tinyscript_executor *state, ta_binary64 source, ta_binary64 method)
{
    if (ta_byte_array_at(state, source)) {
        if (method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_TYPEDARRAY_VALUES).bits) return false;
    } else {
        if (ta_tag_kind(source.bits) != TA_ARRAY || method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits) return false;
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(source));
        if (!array || !array->elements.dense || array->length != array->elements.size) return false;
    }
    uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!species) return true;
    const ta_record *prototype = ta_record_at(state, species);
    ta_key next = ta_fixed_key(TA_FIELD_NEXT);
    uint64_t found = 0;
    return prototype && ta_record_own(prototype, &next, &found) && found == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_ITERATOR_NEXT).bits;
}

/* %TypedArray%.from's steps before its loop (23.2.2.1): GetMethod(source, @@iterator); with one,
 * IteratorToList on the iteration driver, a request; without, the source as an array-like object.
 * Then the target, made by the constructor (ta_visit_create), and the loop. */
static bool ta_visit_from(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, value = outcome->value;
    switch (outcome->phase) {
        case TA_VISIT_FROM_START: {
            uint8_t kind = ta_tag_kind(locals[TA_VISIT_LIST].bits);
            if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "from requires an array-like or iterable");
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_VISIT_LIST], ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                ta_visit_step(visit->mode, TA_VISIT_FROM_METHOD), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        }
        /* fall through */
        case TA_VISIT_FROM_METHOD: {
            uint8_t kind = ta_tag_kind(value.bits);
            ta_binary64 source = locals[TA_VISIT_LIST];
            if (kind != TA_VOID && kind != TA_NULL && !ta_visit_plain_iteration(state, source, value)) {
                if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.iterator is not a function");
                ta_driver_await(driver, ta_visit_step(visit->mode, TA_VISIT_COLLECTED));
                return ta_iterate_start(state, &(ta_iterate_request){.iterable = source, .method = value, .target = ta_pack_value(TA_VOID, 0),
                    .prototype = ta_pack_value(TA_VOID, 0), .mode = TA_ITERATE_COLLECT});
            }
            /* An array-like object (or an array whose iteration reads it in order): ToObject, then its length. */
            if (!ta_object_type(ta_tag_kind(source.bits))) {
                if (!ta_box_object(state, source, TA_BOX_TO_OBJECT)) return false;
                locals[TA_VISIT_LIST] = source = ta_pop_slot(state);
            }
            double length;
            if (!ta_visit_length(state, source, &length)) return false;
            if (length < 0) {
                length = ta_typed_length(state, source);
                if (length < 0) return ta_unsupported(state, "a typed array's from of an array-like object whose length is a getter or an object");
            }
            locals[TA_VISIT_LENGTH] = (ta_binary64){.number = length};
            return ta_visit_create(state, visit);
        }
        default: { /* TA_VISIT_COLLECTED */
            const ta_array *list = ta_array_at(state, ta_unpack_scalar(value));
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            locals[TA_VISIT_LIST] = value;
            locals[TA_VISIT_LENGTH] = (ta_binary64){.number = list->length};
            return ta_visit_create(state, visit);
        }
    }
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
    if (mode == TA_VISIT_FROM && phase >= TA_VISIT_FROM_START)
        return ta_visit_from(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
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

/* ---- The iteration driver, TA_DRIVER_ITERATE (docs/native-drivers.md) ----
 *
 * GetIterator, IteratorStepValue and IteratorClose (7.4) as driver steps, for a built-in that takes
 * an iterable: IteratorToList (COLLECT, which returns an array of the values, and TYPED, which makes
 * a typed array of them, and PARAMS, which makes a URLSearchParams of them), and AddEntriesFromIterable and its Set form (MAP and SET, which call the
 * adder per value and close the iterator when the adder or an entry's read throws). Each value
 * costs at least the next method's call, a request, so no step loops over the iterable in C.
 *
 * The frame's operands: the iterable, then the iterator; the next method (before the start, an
 * iterator method already read); the target (the list, or the collection); the adder (TYPED: the
 * element type); the iteration result, then the entry; the entry's key (TYPED: the prototype); the
 * exception an IteratorClose rethrows. */
enum { TA_ITERATE_SOURCE = 1, TA_ITERATE_NEXT, TA_ITERATE_TARGET, TA_ITERATE_ADDER, TA_ITERATE_VALUE, TA_ITERATE_KEY, TA_ITERATE_THROWN };
enum { TA_ITERATE_TYPE = TA_ITERATE_ADDER, TA_ITERATE_PROTOTYPE = TA_ITERATE_KEY };
/* A phase: the adder's read (SET and MAP) and its value; the iterator method's read, the method,
 * the iterator, the next method, the next call, its result, done, value, an entry's key and value,
 * the adder's result; IteratorClose's return method and its call. */
enum {
    TA_ITERATE_ADDER_READ, TA_ITERATE_ADDER_GOT, TA_ITERATE_START, TA_ITERATE_METHOD, TA_ITERATE_ITERATOR, TA_ITERATE_NEXT_METHOD,
    TA_ITERATE_STEP, TA_ITERATE_RESULT, TA_ITERATE_DONE, TA_ITERATE_VALUE_GOT, TA_ITERATE_ENTRY_KEY, TA_ITERATE_ENTRY_VALUE,
    TA_ITERATE_ADDED, TA_ITERATE_CLOSE_METHOD, TA_ITERATE_CLOSED, TA_ITERATE_PHASES = 16
};

static uint32_t ta_iterate_step(unsigned mode, unsigned phase)
{
    return mode * TA_ITERATE_PHASES + phase;
}

ta_driver_got ta_driver_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_read *read)
{
    ta_binary64 *value = read->value;
    ta_binary64 object = read->object;
    uint8_t kind = ta_tag_kind(object.bits);
    bool plain = kind == TA_ARRAY || kind == TA_ITERATOR || ta_callable(object) ||
        (kind == TA_RECORD && !ta_byte_array_at(state, object));
    if (!plain || ta_proxy_object(state, object)) {
        /* Reflect.get(ToObject(object), key, object): a proxy's trap, an exotic object's own properties. */
        ta_binary64 target = object;
        if (!ta_object_type(kind)) {
            if (!ta_box_object(state, object, TA_BOX_TO_OBJECT)) return TA_DRIVER_GET_FAILED;
            target = ta_pop_slot(state);
        }
        const ta_binary64 arguments[3] = {target, read->key, object};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, read->step}) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    }
    ta_key key;
    if (!ta_property_key(state, read->key, &key)) return TA_DRIVER_GET_FAILED;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){object, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, raw, &pair)) {
            ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            return TA_DRIVER_GET_FAILED;
        }
        if (ta_callable(pair.get))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, object, NULL, 0, read->step}) ?
                TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
        raw = ta_tag_prefix(TA_VOID);
    }
    value->bits = raw;
    return TA_DRIVER_GET_VALUE;
}

/* Where the iteration goes on: its mode, the phase, and the value the phase takes. */
typedef struct { unsigned mode, phase; ta_binary64 value; } ta_iterate_at;

static ta_binary64 ta_iterate_key(int32_t reference)
{
    return ta_pack_value(TA_STRING, reference);
}

/* IteratorClose with a throw completion (7.4.11): the iterator's return is read and called, what
 * either throws is dropped, and the exception is thrown. */
static bool ta_iterate_close(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_at *at)
{
    driver->locals[TA_ITERATE_THROWN] = at->value;
    ta_binary64 method;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_ITERATE_SOURCE],
        ta_iterate_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), ta_iterate_step(at->mode, TA_ITERATE_CLOSE_METHOD), &method});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    if (!ta_callable(method)) return ta_driver_throw(state, driver, driver->locals[TA_ITERATE_THROWN]);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, driver->locals[TA_ITERATE_SOURCE], NULL, 0,
        ta_iterate_step(at->mode, TA_ITERATE_CLOSED)});
}

/* A TypeError made as a value, for the iterator's close to rethrow. */
static bool ta_iterate_close_type_error(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_at *at)
{
    if (!ta_ascii_value(state, ta_text("Iterator value is not an entry object"))) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_push(state, TA_ERROR_TYPEERROR) || !ta_push_slot(state, text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    return ta_iterate_close(state, driver, &(ta_iterate_at){at->mode, TA_ITERATE_CLOSE_METHOD, ta_pack_value(TA_RECORD, ta_pop(state))});
}

/* The iterator is done: the list, the collection, or a typed array made of the list. */
static bool ta_iterate_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    if (mode == TA_ITERATE_TYPED) {
        if (!ta_typed_from_list(state, &(ta_typed_list){locals[TA_ITERATE_TARGET], locals[TA_ITERATE_PROTOTYPE],
                (uint8_t)locals[TA_ITERATE_TYPE].number})) return false;
        return ta_driver_return(state, driver, ta_pop_slot(state));
    }
    if (mode == TA_ITERATE_PARAMS) {
        /* new URLSearchParams(list), its new target kept in the prototype's slot. */
        if (!ta_url_construct(state, &(ta_web_call){TA_NATIVE_GLOBAL_URLSEARCHPARAMS, locals[TA_ITERATE_PROTOTYPE],
                {&locals[TA_ITERATE_TARGET], 1}})) return false;
        return ta_driver_return(state, driver, ta_pop_slot(state));
    }
    return ta_driver_return(state, driver, locals[TA_ITERATE_TARGET]);
}

/* The iteration from a phase, with the value it takes, until a request, the end or an error. */
static bool ta_iterate_on(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_at at)
{
    ta_binary64 *locals = driver->locals;
    for (;;) {
        ta_driver_got got = TA_DRIVER_GET_VALUE;
        switch (at.phase) {
            case TA_ITERATE_ADDER_READ:
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_TARGET], at.mode == TA_ITERATE_SET ?
                    ta_iterate_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_SET_ADD) : ta_iterate_key(TA_FIELD_SET),
                    ta_iterate_step(at.mode, TA_ITERATE_ADDER_GOT), &at.value});
                at.phase = TA_ITERATE_ADDER_GOT;
                break;
            case TA_ITERATE_ADDER_GOT:
                if (!ta_callable(at.value))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, at.mode == TA_ITERATE_SET ? "'add' returned for property 'add' of object is not a function" :
                        "'set' returned for property 'set' of object is not a function");
                locals[TA_ITERATE_ADDER] = at.value;
                at.phase = TA_ITERATE_START;
                continue;
            case TA_ITERATE_START: {
                ta_binary64 iterable = locals[TA_ITERATE_SOURCE];
                uint8_t kind = ta_tag_kind(iterable.bits);
                if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "object is not iterable");
                got = ta_driver_get(state, driver, &(ta_driver_read){iterable, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    ta_iterate_step(at.mode, TA_ITERATE_METHOD), &at.value});
                at.phase = TA_ITERATE_METHOD;
                break;
            }
            case TA_ITERATE_METHOD:
                if (!ta_callable(at.value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object is not iterable");
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_ITERATOR)});
            case TA_ITERATE_ITERATOR:
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object");
                locals[TA_ITERATE_SOURCE] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_NEXT),
                    ta_iterate_step(at.mode, TA_ITERATE_NEXT_METHOD), &at.value});
                at.phase = TA_ITERATE_NEXT_METHOD;
                break;
            case TA_ITERATE_NEXT_METHOD:
                locals[TA_ITERATE_NEXT] = at.value;
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_STEP:
                return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_NEXT], locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_RESULT)});
            case TA_ITERATE_RESULT:
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator result is not an object");
                locals[TA_ITERATE_VALUE] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_DONE),
                    ta_iterate_step(at.mode, TA_ITERATE_DONE), &at.value});
                at.phase = TA_ITERATE_DONE;
                break;
            case TA_ITERATE_DONE: {
                if (!ta_push_slot(state, at.value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
                if (ta_pop(state) != 0) return ta_iterate_finish(state, driver, at.mode);
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_VALUE], ta_iterate_key(TA_FIELD_VALUE),
                    ta_iterate_step(at.mode, TA_ITERATE_VALUE_GOT), &at.value});
                at.phase = TA_ITERATE_VALUE_GOT;
                break;
            }
            case TA_ITERATE_VALUE_GOT:
                if (at.mode == TA_ITERATE_SET)
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_ADDER], locals[TA_ITERATE_TARGET], &at.value, 1,
                        ta_iterate_step(at.mode, TA_ITERATE_ADDED)});
                if (at.mode == TA_ITERATE_MAP) {
                    if (!ta_object_type(ta_tag_kind(at.value.bits))) return ta_iterate_close_type_error(state, driver, &at);
                    locals[TA_ITERATE_VALUE] = at.value;
                    got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_pack_value(TA_NUMBER, 0),
                        ta_iterate_step(at.mode, TA_ITERATE_ENTRY_KEY), &at.value});
                    at.phase = TA_ITERATE_ENTRY_KEY;
                    break;
                }
                { /* COLLECT and TYPED append the value to the list. */
                    const ta_array *list = ta_array_at(state, ta_unpack_scalar(locals[TA_ITERATE_TARGET]));
                    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                    if (!ta_push_slot(state, locals[TA_ITERATE_TARGET]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, list->length)) ||
                        !ta_push_slot(state, at.value) || !ta_define_array_result(state)) return false;
                    ta_drop(state, 1);
                }
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_ENTRY_KEY:
                locals[TA_ITERATE_KEY] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_VALUE], ta_pack_value(TA_NUMBER, 1),
                    ta_iterate_step(at.mode, TA_ITERATE_ENTRY_VALUE), &at.value});
                at.phase = TA_ITERATE_ENTRY_VALUE;
                break;
            case TA_ITERATE_ENTRY_VALUE: {
                const ta_binary64 arguments[2] = {locals[TA_ITERATE_KEY], at.value};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_ADDER], locals[TA_ITERATE_TARGET], arguments, 2,
                    ta_iterate_step(at.mode, TA_ITERATE_ADDED)});
            }
            case TA_ITERATE_ADDED:
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_CLOSE_METHOD:
                if (!ta_callable(at.value)) return ta_driver_throw(state, driver, locals[TA_ITERATE_THROWN]);
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_CLOSED)});
            default: /* TA_ITERATE_CLOSED */
                return ta_driver_throw(state, driver, locals[TA_ITERATE_THROWN]);
        }
        if (got == TA_DRIVER_GET_FAILED) return false;
        if (got == TA_DRIVER_GET_REQUESTED) return true;
    }
}

bool ta_iterate_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_ITERATE_PHASES, phase = input->step % TA_ITERATE_PHASES;
    if (mode == 0 || mode >= TA_ITERATE_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) {
        /* What the adder or an entry's read throws closes the iterator (IfAbruptCloseIterator); what
         * the iterator's own methods throw, and what its return throws while closing, does not. */
        if (phase == TA_ITERATE_ADDED || phase == TA_ITERATE_ENTRY_KEY || phase == TA_ITERATE_ENTRY_VALUE)
            return ta_iterate_close(state, driver, &(ta_iterate_at){mode, phase, input->value});
        if (phase == TA_ITERATE_CLOSE_METHOD || phase == TA_ITERATE_CLOSED)
            return ta_driver_throw(state, driver, driver->locals[TA_ITERATE_THROWN]);
        return ta_driver_throw(state, driver, input->value);
    }
    ta_binary64 value = input->value;
    if (input->how == TA_DRIVER_INPUT_STARTED && phase == TA_ITERATE_METHOD) value = driver->locals[TA_ITERATE_NEXT];
    return ta_iterate_on(state, driver, (ta_iterate_at){mode, phase, value});
}

bool ta_iterate_start(ta_tinyscript_executor *state, const ta_iterate_request *request)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), target = request->target;
    unsigned phase = request->mode == TA_ITERATE_SET || request->mode == TA_ITERATE_MAP ? TA_ITERATE_ADDER_READ :
        ta_tag_kind(request->method.bits) != TA_VOID ? TA_ITERATE_METHOD : TA_ITERATE_START;
    if (request->mode == TA_ITERATE_COLLECT || request->mode == TA_ITERATE_TYPED || request->mode == TA_ITERATE_PARAMS) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        target = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ITERATE_SOURCE - 1] = request->iterable, [TA_ITERATE_NEXT - 1] = request->method, [TA_ITERATE_TARGET - 1] = target,
        [TA_ITERATE_ADDER - 1] = {.number = request->type}, [TA_ITERATE_VALUE - 1] = undefined,
        [TA_ITERATE_KEY - 1] = request->prototype, [TA_ITERATE_THROWN - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ITERATE, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_iterate_step(request->mode, phase));
    return true;
}

bool ta_visit_from_start(ta_tinyscript_executor *state, const ta_typed_from *from, bool *started)
{
    *started = false;
    ta_binary64 constructor = from->constructor, mapfn = from->mapfn;
    bool intrinsic = ta_tag_kind(constructor.bits) == TA_NATIVE && ta_typedarray_type((uint32_t)ta_unpack_scalar(constructor)) >= 0;
    bool mapping = ta_tag_kind(mapfn.bits) != TA_VOID;
    if (!intrinsic && !ta_require_constructor(state, constructor)) return false;
    if (mapping && !ta_callable(mapfn)) return ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    /* The native copies an array, a typed array or an array-like object into an intrinsic constructor's array. */
    if (intrinsic && !mapping && ta_tag_kind(from->source.bits) != TA_STRING && !ta_typed_iterates(state, from->source)) return true;
    state->hot.value_count = from->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = from->source, [TA_VISIT_CALLBACK - 1] = mapfn, [TA_VISIT_THIS - 1] = from->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = undefined,
        [TA_VISIT_VALUE - 1] = constructor,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = from->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_FROM, TA_VISIT_FROM_START));
    *started = true;
    return true;
}

/* ---- The sort driver, TA_DRIVER_SORT ----
 *
 * SortIndexedProperties with a comparator (23.1.3.30.1, 23.2.3.29) as a bottom-up merge sort,
 * stable as the standard requires: every comparison is the comparator's call, a request, or a
 * transactional fast call (ta_run_fast_function) when the comparator is a loop-free fast_entry
 * function; a copy without a comparison costs a step for at most TA_VISIT_SKIP of them. The values
 * were read before the driver started, so the receiver is not read while sorting; the sorted values
 * are written once at the end (a typed array's write after its buffer was detached does nothing).
 *
 * The operands: the object written at the end (sort's receiver, or toSorted's new array), the
 * comparator, the values to merge from (an array), the array merged into, the width of the runs
 * being merged, and the left and right runs' cursors. A run of 2 * width starting at s merges
 * [s, s + width) and [s + width, s + 2 * width), cut at the length; s is the left cursor rounded down
 * to a multiple of 2 * width, and the next value goes to left + right - (s + width). For an array the
 * object is [the array written, its length, the count of its undefined values]: those were left out
 * of the values and are written after them, and sort deletes the indices past them (its holes). */
enum { TA_SORT_OBJECT = 1, TA_SORT_COMPARE, TA_SORT_FROM, TA_SORT_INTO, TA_SORT_WIDTH, TA_SORT_LEFT, TA_SORT_RIGHT };
enum { TA_SORT_MERGE, TA_SORT_COMPARED, TA_SORT_PHASES = 4 };

static uint32_t ta_sort_step(unsigned mode, unsigned phase)
{
    return mode * TA_SORT_PHASES + phase;
}

/* The fast_entry function a callee runs, or NULL. */
static const ta_prepared_function *ta_fast_callee(const ta_tinyscript_executor *state, ta_binary64 callee)
{
    if (ta_tag_kind(callee.bits) != TA_FUNCTION) return NULL;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callee));
    if (slot < TA_FIRST_GUEST_SLOT || !state->module->table_count ||
        slot >= state->module->tables[0].length || state->module->tables[0].slots[slot] == 0) return NULL;
    const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
    return fn->fast_entry ? fn : NULL;
}

/* An element of a dense array the driver made, written in place. */
typedef struct { ta_binary64 array; uint32_t index; ta_binary64 value; } ta_sort_slot;

static bool ta_sort_put(ta_tinyscript_executor *state, const ta_sort_slot *slot)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(slot->array));
    ta_array *writable = array ? ta_writable_array(state, array, ta_unpack_scalar(slot->array)) : NULL;
    if (!writable || !writable->elements.dense || slot->index >= writable->elements.size) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    writable->elements.values[slot->index] = slot->value.bits;
    return true;
}

static ta_binary64 ta_sort_at(const ta_tinyscript_executor *state, ta_binary64 list, uint32_t index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return (ta_binary64){.bits = array && array->elements.dense && index < array->elements.size ?
        array->elements.values[index] : ta_pack_value(TA_VOID, 0).bits};
}

static uint32_t ta_sort_count(const ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return array ? array->elements.size : 0;
}

/* The values sorted: written to the object, then the undefined values and the holes of an array. */
static bool ta_sort_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals, object = locals[TA_SORT_OBJECT], values = locals[TA_SORT_FROM];
    uint32_t count = ta_sort_count(state, values);
    if (mode == TA_SORT_TYPED || mode == TA_SORT_TYPED_COPY) {
        for (uint32_t index = 0; index < count; ++index)
            if (!ta_typed_write(state, &(ta_typed_slot){object, index, ta_sort_at(state, values, index)})) return false;
        return ta_driver_return(state, driver, object);
    }
    /* An array: [the array written, its length, its undefined values' count]. The sorted values, then
     * the undefined values, then for sort the holes deleted. */
    uint32_t total = (uint32_t)ta_sort_at(state, object, 1).number, undefineds = (uint32_t)ta_sort_at(state, object, 2).number;
    object = ta_sort_at(state, object, 0);
    for (uint32_t index = 0; index < total; ++index) {
        ta_binary64 value = index < count ? ta_sort_at(state, values, index) : ta_pack_value(TA_VOID, 0);
        if (index >= count + undefineds) {
            /* sort: DeletePropertyOrThrow of each index past the values (the receiver is a plain array). */
            const ta_array *current = ta_array_at(state, ta_unpack_scalar(object));
            ta_array *writable = current ? ta_writable_array(state, current, ta_unpack_scalar(object)) : NULL;
            if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_key key = ta_index_key(index);
            if (ta_map_delete(&writable->elements, &key, ta_heap_arena(state)) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            continue;
        }
        if (!ta_push_slot(state, object) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) || !ta_push_slot(state, value) ||
            !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return ta_driver_return(state, driver, object);
}

/* The comparison's outcome: the right value goes first when the comparator answered more than 0. */
static bool ta_sort_take(ta_tinyscript_executor *state, ta_frame *driver, bool right)
{
    ta_binary64 *locals = driver->locals;
    double width = locals[TA_SORT_WIDTH].number, left = locals[TA_SORT_LEFT].number, at = locals[TA_SORT_RIGHT].number;
    double start = (double)(uint64_t)(left / (2 * width)) * 2 * width;
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    double middle = start + width < count ? start + width : count;
    uint32_t from = (uint32_t)(right ? at : left);
    if (!ta_sort_put(state, &(ta_sort_slot){locals[TA_SORT_INTO], (uint32_t)(left + at - middle), ta_sort_at(state, locals[TA_SORT_FROM], from)}))
        return false;
    locals[right ? TA_SORT_RIGHT : TA_SORT_LEFT].number += 1;
    return true;
}

/* The comparator's answer as a number: ToNumber, NaN as +0. */
static bool ta_sort_answer(ta_tinyscript_executor *state, ta_binary64 value, bool *right)
{
    double number = value.number;
    if (ta_tag_kind(value.bits) != TA_NUMBER) {
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        number = ta_pop(state);
    }
    *right = number > 0;
    return true;
}

static bool ta_sort_merge(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    const ta_prepared_function *fast = ta_fast_callee(state, locals[TA_SORT_COMPARE]);
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    for (unsigned copies = 0;; ++copies) {
        double width = locals[TA_SORT_WIDTH].number;
        if (width >= count) return ta_sort_finish(state, driver, mode);
        if (copies == TA_VISIT_SKIP) {
            ta_driver_continue(driver, ta_sort_step(mode, TA_SORT_MERGE));
            return true;
        }
        double left = locals[TA_SORT_LEFT].number, right = locals[TA_SORT_RIGHT].number;
        double start = (double)(uint64_t)(left / (2 * width)) * 2 * width;
        double middle = start + width < count ? start + width : count, end = start + 2 * width < count ? start + 2 * width : count;
        if (left < middle && right < end) {
            ta_binary64 arguments[2] = {ta_sort_at(state, locals[TA_SORT_FROM], (uint32_t)left), ta_sort_at(state, locals[TA_SORT_FROM], (uint32_t)right)};
            if (fast && state->native.journal.fuel >= 4) {
                ta_cell_undo_log undo = {0};
                uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
                ta_fast_call call = {.callee = locals[TA_SORT_COMPARE], .receiver = ta_pack_value(TA_VOID, 0), .arguments = arguments,
                    .count = 2, .budget = limit, .undo = &undo};
                if (ta_run_fast_function(state, fast, &call)) {
                    state->native.journal.fuel -= (uint64_t)call.cost + 2;
                    bool later;
                    if (!ta_sort_answer(state, call.result, &later) || !ta_sort_take(state, driver, later)) return false;
                    copies = 0;
                    continue;
                }
                if (state->hot.pending_error) return false;
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_SORT_COMPARE], ta_pack_value(TA_VOID, 0), arguments, 2,
                ta_sort_step(mode, TA_SORT_COMPARED)});
        }
        if (left < middle || right < end) {
            if (!ta_sort_take(state, driver, !(left < middle))) return false;
            continue;
        }
        /* The run is merged: the next one, or the next width with the arrays swapped. */
        double next = start + 2 * width;
        if (next >= count) {
            ta_binary64 from = locals[TA_SORT_FROM];
            locals[TA_SORT_FROM] = locals[TA_SORT_INTO];
            locals[TA_SORT_INTO] = from;
            locals[TA_SORT_WIDTH].number = width *= 2;
            next = 0;
        }
        locals[TA_SORT_LEFT].number = next;
        locals[TA_SORT_RIGHT].number = next + width < count ? next + width : count;
    }
}

bool ta_sort_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_SORT_PHASES, phase = input->step % TA_SORT_PHASES;
    if (mode == 0 || mode >= TA_SORT_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase == TA_SORT_COMPARED) {
        bool right;
        if (!ta_sort_answer(state, input->value, &right) || !ta_sort_take(state, driver, right)) return false;
    }
    return ta_sort_merge(state, driver, mode);
}

/* An array of len elements of a list, with nothing in it: the array a merge writes into. */
static bool ta_sort_copy(ta_tinyscript_executor *state, ta_binary64 values, ta_binary64 *copy)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *copy = ta_pack_value(TA_ARRAY, ta_pop(state));
    uint32_t count = ta_sort_count(state, values);
    for (uint32_t index = 0; index < count; ++index) {
        if (!ta_push_slot(state, *copy) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) ||
            !ta_push_slot(state, ta_sort_at(state, values, index)) || !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return true;
}

static bool ta_sort_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_sort_count(state, list))) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_sort_start(ta_tinyscript_executor *state, const ta_sort_request *request, bool *started)
{
    *started = false;
    ta_binary64 receiver = request->receiver, object = receiver;
    bool typed = request->mode == TA_SORT_TYPED || request->mode == TA_SORT_TYPED_COPY;
    if (!ta_callable(request->compare)) return true;
    double length = 0;
    if (typed) {
        length = ta_typed_length(state, receiver);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, receiver)) return ta_detached_error(state);
    } else {
        /* A plain array whose elements and holes read no getter; anything else stays with the guest body. */
        const ta_array *array = ta_tag_kind(receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
        if (!array || array->length_read_only || ta_proxy_object(state, receiver)) return true;
        length = array->length;
        for (double index = 0; index < length; ++index) {
            ta_visit_element element = ta_visit_read(state, receiver, index);
            if (element.present && ta_tag_kind(element.raw) == TA_ACCESSOR) return true;
        }
    }
    state->hot.value_count = request->base;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 values = ta_pack_value(TA_ARRAY, ta_pop(state)), into;
    double undefineds = 0;
    for (double index = 0; index < length; ++index) {
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = receiver, .index = index}, &value)) return false;
        } else {
            ta_visit_element element = ta_visit_read(state, receiver, index);
            if (!element.present && request->mode == TA_SORT_ARRAY) continue; /* sort skips holes; toSorted reads them as undefined. */
            if (element.present) value.bits = element.raw;
            if (ta_tag_kind(value.bits) == TA_VOID) {
                undefineds += 1;
                continue;
            }
        }
        if (!ta_sort_append(state, values, value)) return false;
    }
    if (!ta_sort_copy(state, values, &into)) return false;
    if (request->mode == TA_SORT_TYPED_COPY) {
        const ta_byte_box *box = ta_byte_array_at(state, receiver);
        if (!ta_typed_create(state, &(ta_typed_shape){box->type, length})) return false;
        object = ta_pop_slot(state);
    } else if (!typed) {
        ta_binary64 target = receiver;
        if (request->mode == TA_SORT_ARRAY_COPY) {
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            target = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
        const ta_binary64 record[3] = {target, ta_pack_value(TA_NUMBER, length), ta_pack_value(TA_NUMBER, undefineds)};
        if (!ta_array_from_arguments(state, (ta_native_arguments){record, 3}, false)) return false;
        object = ta_pop_slot(state);
    }
    uint32_t count = ta_sort_count(state, values);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_SORT_OBJECT - 1] = object, [TA_SORT_COMPARE - 1] = request->compare, [TA_SORT_FROM - 1] = values,
        [TA_SORT_INTO - 1] = into, [TA_SORT_WIDTH - 1] = {.number = 1}, [TA_SORT_LEFT - 1] = {.number = 0},
        [TA_SORT_RIGHT - 1] = {.number = count < 1 ? count : 1},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SORT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_sort_step(request->mode, TA_SORT_MERGE));
    *started = true;
    return true;
}

bool ta_visit_slice_start(ta_tinyscript_executor *state, const ta_typed_slice *slice, bool *started)
{
    *started = false;
    ta_typed_range range;
    if (!ta_typed_slice_range(state, &(ta_typedarray_call){TA_NATIVE_PROTO_TYPEDARRAY_SLICE, slice->receiver, slice->args}, &range))
        return false;
    if (ta_typed_default_species(state, slice->receiver)) return true; /* The native copies the bytes. */
    state->hot.value_count = slice->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = slice->receiver, [TA_VISIT_CALLBACK - 1] = undefined, [TA_VISIT_THIS - 1] = undefined,
        [TA_VISIT_LENGTH - 1] = {.number = range.count}, [TA_VISIT_INDEX - 1] = {.number = range.start},
        [TA_VISIT_RESULT - 1] = undefined, [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = slice->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_SLICE, TA_VISIT_CREATE));
    *started = true;
    return true;
}

bool ta_visit_params_start(ta_tinyscript_executor *state, const ta_visit_request *request)
{
    ta_params_pair probe = {.index = UINT32_MAX};
    if (!ta_params_entry(state, request->list, &probe)) return false; /* Its TypeError for another receiver. */
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    state->hot.value_count = request->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->list, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = request->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = undefined,
        [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_PARAMS, TA_VISIT_NEXT));
    return true;
}
