/* Array's and %TypedArray%.prototype's callback methods as a native driver (d-native-builtins,
 * docs/native-drivers.md): forEach, map, filter, some, every, find, findLast, findIndex,
 * findLastIndex, reduce and reduceRight over an array receiver (23.1.3) or a typed array (23.2.3);
 * and the driver reads they share (ta_driver_get). The loop, the element reads and the result's writes are C; each callback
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
    TA_VISIT_COLLECTION, /* Map's and Set's forEach: (value, key, receiver) per live entry, its cursor in len and k. */
    TA_VISIT_FLATMAP, /* Array.prototype.flatMap: in bytecode (arrVisit); its mode number only. */
    TA_VISIT_COMPUTE, /* getOrInsertComputed of Map and WeakMap: the callback's value for a missing key, stored. */
    TA_VISIT_MODES
};
/* A phase: the next index to visit, an index getter's result, a callback's result; a typed array's
 * TypedArraySpeciesCreate (from's TypedArrayCreateFromConstructor): its start, the constructor's
 * getter's result, the species getter's result, the constructor's result; from's start, its
 * source's iterator method, the list the iteration driver collected, an array-like's length (its
 * Get, then ToNumber of an object, a request of Number); and a typed array result's element stored by
 * TYPEDARRAY_SET_ELEMENT (ta_visit_typed_set). */
enum {
    TA_VISIT_NEXT, TA_VISIT_GOT, TA_VISIT_CALLED, TA_VISIT_CREATE, TA_VISIT_CONSTRUCTOR, TA_VISIT_SPECIES, TA_VISIT_MADE,
    TA_VISIT_FROM_START, TA_VISIT_FROM_METHOD, TA_VISIT_COLLECTED, TA_VISIT_FROM_LENGTH, TA_VISIT_STORED, TA_VISIT_PHASES = 32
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

/* CreateDataPropertyOrThrow(A, index, value) on an array's map or filter result, an array only this
 * call holds (a species of the program's runs in bytecode); append takes filter's next index. */
typedef struct { ta_binary64 result; double index; ta_binary64 value; bool append; } ta_visit_definition;

static bool ta_visit_put(ta_tinyscript_executor *state, const ta_visit_definition *entry)
{
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(entry->result));
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double index = entry->append ? list->length : entry->index;
    if (!ta_push_slot(state, entry->result) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) ||
        !ta_push_slot(state, entry->value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* Whether %TypedArray%.prototype's method drives a typed array. Every index below len is present,
 * its Get undefined once out of bounds; map's and filter's results are typed arrays. */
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

static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

static bool ta_visit_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    bool typed = ta_visit_typed(state, driver);
    if (typed && mode == TA_VISIT_MAP) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
    if (typed && mode == TA_VISIT_FILTER) return ta_visit_create(state, &(ta_visit){driver, mode});
    if (mode == TA_VISIT_FROM) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
    switch (mode) {
        case TA_VISIT_MAP: {
            /* ArraySpeciesCreate(O, len): its holes stay, and its length is len; a species made its A with len. */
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

/* Set(A, k, value, true) of a typed array result A at k (TypedArraySetElement): a primitive's in C;
 * an object's ToNumber or ToBigInt can be guest code, so it is a request of the restartable native
 * TYPEDARRAY_SET_ELEMENT, answered at STORED, which goes on to the next element (requested set). */
typedef struct { ta_binary64 value; bool requested; } ta_visit_store;

static bool ta_visit_typed_set(ta_tinyscript_executor *state, const ta_visit *visit, ta_visit_store *store)
{
    ta_binary64 *locals = visit->driver->locals;
    if (!ta_object_type(ta_tag_kind(store->value.bits)))
        return ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, store->value});
    store->requested = true;
    const ta_binary64 arguments[3] = {locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX], store->value};
    return ta_driver_call(state, visit->driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_TYPEDARRAY_SET_ELEMENT),
        locals[TA_VISIT_RESULT], arguments, 3, ta_visit_step(visit->mode, TA_VISIT_STORED)});
}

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
            ta_visit_store store = {locals[TA_VISIT_VALUE], false};
            if (!ta_visit_typed_set(state, &(ta_visit){driver, mode}, &store)) return false;
            if (store.requested) return true;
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

/* The callback's prepared function when a visit or a sort runs it without leaving the driver
 * (ta_visit_run_fast): a single pure returning register block; or, on a host that runs the module's
 * functions itself (state->external_call), any of the module's functions. NULL otherwise. */
static const ta_prepared_function *ta_visit_fast_function(const ta_tinyscript_executor *state, ta_binary64 callback)
{
    if (ta_tag_kind(callback.bits) != TA_FUNCTION) return NULL;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callback));
    if (slot < TA_FIRST_GUEST_SLOT || !state->module->table_count ||
        slot >= state->module->tables[0].length || state->module->tables[0].slots[slot] == 0)
        return NULL;
    const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
    if (__builtin_expect(state->external_call != NULL, 0))
        return ta_bound_at(state, callback) || ta_proxy_object(state, callback) ? NULL : fn;
    return fn->fast_entry ? fn : NULL;
}

/* A fast loop's call of its callback (ta_visit_fast_function): transactional, undone when it bails
 * (ta_run_fast_function); or the host runs it to its end (external_call), the generic entry's window
 * laid out as ta_call_native lays it out. The callback may then change the list, grow the heap or
 * throw, so a loop reads its list again after each call. False with nothing done when it bails or the
 * host declines, or with the error pending (a thrown value on the stack's top) when it failed. */
static bool ta_visit_run_fast(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
    if (__builtin_expect(state->external_call == NULL, 1)) return ta_run_fast_function(state, fn, call);
    uint32_t wanted = fn->type->count - 4u, count = call->count;
    /* More than it takes, to a function that reads only its formals: those (d-call-overflow). */
    if (count > wanted && fn->argument_reach && fn->argument_reach - 1u <= wanted) count = fn->argument_reach - 1u;
    uint32_t base = state->hot.value_count;
    if (count > wanted || base + wanted + 4u > TA_VALUE_DEPTH) return false;
    state->hot.values[base] = call->receiver;
    for (uint32_t i = 0; i < wanted; ++i) state->hot.values[base + 1 + i] = i < count ? call->arguments[i] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = base + wanted + 1;
    if (!ta_push_slot(state, call->callee) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_push(state, count))
        return false;
    if (!state->external_call(state, (uint32_t)(fn - state->module->functions))) {
        state->hot.value_count = base;
        return false;
    }
    if (state->hot.pending_error || state->hot.status != TA_TINYSCRIPT_YIELD) return false;
    if (state->hot.value_count <= base) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    call->result = state->hot.values[state->hot.value_count - 1];
    call->cost = 0;
    state->hot.value_count = base;
    return true;
}

/* getOrInsertComputed's value stored for its key in the Map or WeakMap after the callback ran: an
 * entry the callback inserted for the key is overwritten (24.1.3.8, 24.3.3.4). */
typedef struct { ta_binary64 map, key, value; } ta_map_entry;

static bool ta_compute_store(ta_tinyscript_executor *state, const ta_map_entry *entry)
{
    ta_map_pair pair = {.key = {.type = ta_tag_kind(entry->key.bits), .value = ta_unpack_scalar(entry->key)}, .value = entry->value.bits};
    ta_ordered_table *map = ta_table_at(state, ta_unpack_scalar(entry->map), ta_tag_kind(entry->map.bits));
    if (!map || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_map_put(map, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Map's and Set's forEach from the cursor (len, k): the next live entry's callback(value, key,
 * receiver) with thisArg, the collection read again at each entry, so entries the callback adds are
 * visited and those it deletes are not (24.1.3.5, 24.2.3.6). A fast callback runs here, entry after
 * entry, until it bails or the fuel is low; then the entry's call is a request. */
static bool ta_visit_entry(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, collection = locals[TA_VISIT_RESULT];
    uint8_t kind = ta_tag_kind(collection.bits);
    const ta_prepared_function *fn = ta_visit_fast_function(state, locals[TA_VISIT_CALLBACK]);
    for (;;) {
        const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(collection), kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_table_cursor cursor = {(uint64_t)locals[TA_VISIT_INDEX].number, (uint32_t)locals[TA_VISIT_LENGTH].number};
        uint32_t slot = ta_table_advance(table, &cursor);
        if (!slot) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
        const ta_key *entry = &table->entries[slot - 1].key;
        ta_binary64 key = ta_pack_value(entry->type, entry->value);
        ta_binary64 arguments[3] = {kind == TA_MAP ? (ta_binary64){.bits = table->values[slot - 1]} : key, key, locals[TA_VISIT_LIST]};
        if (fn && state->native.journal.fuel >= 4) {
            ta_cell_undo_log undo = {0};
            uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
            ta_fast_call call = {.callee = locals[TA_VISIT_CALLBACK], .receiver = locals[TA_VISIT_THIS], .arguments = arguments,
                .count = 3, .budget = limit, .undo = &undo};
            if (ta_visit_run_fast(state, fn, &call)) {
                state->native.journal.fuel -= (uint64_t)call.cost + 2;
                locals[TA_VISIT_INDEX].number = (double)cursor.after;
                locals[TA_VISIT_LENGTH].number = cursor.hint;
                continue;
            }
            if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
            fn = NULL; /* Bailed with nothing done: this entry's call is a request, as every later one. */
        }
        locals[TA_VISIT_INDEX].number = (double)cursor.after;
        locals[TA_VISIT_LENGTH].number = cursor.hint;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
            ta_visit_step(TA_VISIT_COLLECTION, TA_VISIT_CALLED)});
    }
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
    if (!typed && ta_tag_kind(list.bits) != TA_ARRAY) return false;
    const ta_prepared_function *fn = ta_visit_fast_function(state, callback);
    if (!fn || (fn == state->hot.visit_bailed && driver == state->hot.visit_bailed_driver)) return false;
    const ta_array *array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
    if (!typed && (!array || !array->elements.dense)) return false;
    bool reverse = ta_visit_reverse(mode), reduces = ta_visit_reduces(mode);
    double length = locals[TA_VISIT_LENGTH].number;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    for (;;) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= length) return ta_visit_finish(state, driver, mode);
        if (state->native.journal.fuel < 4) return false;
        if (__builtin_expect(state->external_call != NULL, 0)) { /* The last callback may have changed the list. */
            if (typed ? ta_detached_view(state, list) : !(array = ta_array_at(state, ta_unpack_scalar(list))) || !array->elements.dense)
                return false;
        }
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
        if (!ta_visit_run_fast(state, fn, &call)) {
            /* A callback that bails here does so again on its next element: the rest of this visit
             * calls it through the driver. */
            state->hot.visit_bailed = fn;
            state->hot.visit_bailed_driver = driver;
            return false;
        }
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
    if (mode == TA_VISIT_COLLECTION) return ta_visit_entry(state, driver);
    if (mode == TA_VISIT_COMPUTE)
        return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_VISIT_CALLBACK], ta_pack_value(TA_VOID, 0),
            &driver->locals[TA_VISIT_VALUE], 1, ta_visit_step(mode, TA_VISIT_CALLED)});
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
            ta_visit_store store = {value, false};
            if (!ta_visit_typed_set(state, &(ta_visit){driver, mode}, &store)) return false;
            if (store.requested) return true;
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
    if (mode == TA_VISIT_COLLECTION) return ta_visit_entry(state, driver); /* Its cursor moved past the entry already. */
    if (mode == TA_VISIT_COMPUTE)
        return ta_compute_store(state, &(ta_map_entry){locals[TA_VISIT_RESULT], locals[TA_VISIT_VALUE], value}) &&
            ta_driver_return(state, driver, value);
    if (mode != TA_VISIT_FOREACH && mode != TA_VISIT_MAP && mode != TA_VISIT_FROM && mode != TA_VISIT_PARAMS && !ta_visit_reduces(mode)) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        truth = ta_pop(state) != 0;
    }
    switch (mode) {
        case TA_VISIT_MAP: /* CreateDataPropertyOrThrow(A, k, mappedValue), or a typed array's Set(A, k, mappedValue, true). */
            if (ta_visit_typed(state, driver)) {
                ta_visit_store store = {value, false};
                if (!ta_visit_typed_set(state, visit, &store)) return false;
                if (store.requested) return true;
                break;
            }
            if (!ta_visit_put(state, &(ta_visit_definition){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, value, false})) return false;
            break;
        case TA_VISIT_FILTER:
            if (truth && !ta_visit_put(state, &(ta_visit_definition){locals[TA_VISIT_RESULT], 0, locals[TA_VISIT_VALUE], true})) return false;
            break;
        case TA_VISIT_SOME: if (truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1)); break;
        case TA_VISIT_EVERY: if (!truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0)); break;
        case TA_VISIT_FIND: case TA_VISIT_FINDLAST: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_VALUE]); break;
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_INDEX]); break;
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT: locals[TA_VISIT_ACCUMULATOR] = value; break;
        case TA_VISIT_FROM: { /* Set(targetObj, Pk, mappedValue, true). */
            ta_visit_store store = {value, false};
            if (!ta_visit_typed_set(state, visit, &store)) return false;
            if (store.requested) return true;
            break;
        }
        default: break;
    }
    locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
    return ta_visit_next(state, driver, mode);
}

static bool ta_visit_length(ta_tinyscript_executor *state, ta_binary64 list, double *length);

/* Whether an array's iteration reads its elements in order as the array-like path does: a dense
 * array or a typed array whose @@iterator and %ArrayIteratorPrototype%.next are the intrinsic ones. */
bool ta_visit_plain_iteration(const ta_tinyscript_executor *state, ta_binary64 source, ta_binary64 method)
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
    if (phase == TA_VISIT_STORED) { /* TYPEDARRAY_SET_ELEMENT answered: the next element. */
        driver->locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
        return ta_visit_next(state, driver, mode);
    }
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
    state->hot.visit_bailed = NULL; /* Each visit tries its callback's fast run again (ta_visit_fast). */
    double length;
    bool species = false;
    if (request->typed) {
        /* ValidateTypedArray (23.2.4.4), then len: a TypeError for another value or a detached buffer. */
        length = ta_typed_length(state, list);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, list)) return ta_detached_error(state);
    } else {
        if (!ta_visit_length(state, list, &length)) return false;
        /* A receiver whose length or elements C does not read (a Proxy, a typed array, a String
         * object, a length getter), a species other than plainly %Array%'s, and flatMap run in
         * bytecode (arrVisit in builtins/array.ts). */
        species = (mode == TA_VISIT_MAP || mode == TA_VISIT_FILTER) && !ta_default_array_species(state, list);
        if (length < 0 || species || mode == TA_VISIT_FLATMAP) {
            state->hot.value_count = request->base;
            *started = true;
            const ta_binary64 operands[] = {{.number = mode}, list, request->callback, request->option,
                ta_pack_value(TA_BOOLEAN, request->provided)};
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_VISIT, operands, 5, request->truth_result, TA_RETURN_PLAIN});
        }
    }
    state->hot.value_count = request->base;
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    /* ArrayCreate(len) of a map past 2^32 - 1 elements. */
    if (!request->typed && mode == TA_VISIT_MAP && length > 4294967295.0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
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
    unsigned phase = request->typed && mode == TA_VISIT_MAP ? TA_VISIT_CREATE : TA_VISIT_NEXT;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(mode, phase));
    *started = true;
    return true;
}

/* ---- Driver reads, shared by the visit driver ---- */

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
    if (__builtin_expect(raw == ta_proxy_on_chain(), 0)) { /* A Proxy on the chain: Reflect.get runs its trap. */
        const ta_binary64 arguments[3] = {object, read->key, object};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, read->step}) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    }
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

bool ta_iterate_error_value(ta_tinyscript_executor *state, const ta_iterate_error *error, ta_binary64 *value)
{
    if (!ta_ascii_value(state, ta_text(error->message))) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_push(state, error->kind) || !ta_push_slot(state, text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    *value = ta_pack_value(TA_RECORD, ta_pop(state));
    return true;
}

/* Whether an own slot of an array's or a plain record's storage holds an index whose value is an
 * accessor (any value when values is set: an object's ToString may be guest code). */
typedef struct { const ta_own_source *source; bool values; } ta_sort_slots;

static bool ta_sort_slot_guest(ta_sort_slots slots)
{
    for (uint32_t i = 0; i < slots.source->named + slots.source->slots; ++i) {
        ta_map_pair pair = ta_own_slot(slots.source, i);
        if (pair.key.type != TA_NUMBER) continue;
        uint8_t held = ta_tag_kind(pair.value);
        if (held == TA_ACCESSOR || (slots.values && ta_object_type(held))) return true;
    }
    return false;
}

/* Whether sort or toSorted without a comparator meets guest code the array native refuses: a
 * receiver that is an object but no array, or an array with a read-only length, an element that is
 * an accessor or an object (its ToString), or, when it has holes, an index accessor on its chain
 * (a prototype that is no array or plain record counts as one). The scan visits the array's own
 * slots, and its chain's only for an array with holes. */
static bool ta_sort_guest(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (!ta_object_type(kind)) return false;
    if (kind != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
    if (!array || array->length_read_only || array->has_own_accessors) return true;
    ta_own_source own = {.table = &array->elements, .slots = array->elements.size};
    if (ta_sort_slot_guest((ta_sort_slots){&own, true})) return true;
    bool holes = array->elements.size < array->length;
    for (uint32_t i = 0; !holes && array->elements.dense && i < array->elements.size; ++i)
        holes = ta_tag_kind(array->elements.values[i]) == 0;
    if (!holes) return false;
    for (ta_binary64 owner = ta_parent_ref(state, receiver); ta_tag_kind(owner.bits) != TA_NULL; owner = ta_parent_ref(state, owner)) {
        if (!(uint32_t)owner.bits) continue; /* An intrinsic prototype not made yet holds no index. */
        if (ta_proxy_object(state, owner)) return true;
        ta_own_source source = {0};
        if (ta_tag_kind(owner.bits) == TA_ARRAY) {
            const ta_array *parent = ta_array_at(state, ta_unpack_scalar(owner));
            if (!parent || parent->has_own_accessors) return true;
            continue;
        }
        const ta_record *record = ta_tag_kind(owner.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(owner)) : NULL;
        if (!record || record->indices != TA_INDICES_NONE) return true;
        ta_record_own_source(record, &source);
        if (ta_sort_slot_guest((ta_sort_slots){&source, false})) return true;
    }
    return false;
}

/* SortIndexedProperties (23.1.3.30.1) as arrSort in builtins/array.ts: with a comparator, and for
 * an Array method without one whose reads, writes or ToString meet guest code; else the native sorts.
 * A typed receiver is validated here, toSorted's result made here. */
bool ta_sort_start(ta_tinyscript_executor *state, const ta_sort_request *request, bool *started)
{
    *started = false;
    ta_binary64 receiver = request->receiver, made = ta_pack_value(TA_VOID, 0);
    bool typed = request->mode == TA_SORT_TYPED || request->mode == TA_SORT_TYPED_COPY;
    bool ordered = ta_tag_kind(request->compare.bits) == TA_VOID && !typed &&
        (ta_proxy_object(state, receiver) || ta_sort_guest(state, receiver));
    if (!ta_callable(request->compare) && !ordered) return true;
    double length = -1;
    if (typed) {
        length = ta_typed_length(state, receiver);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, receiver)) return ta_detached_error(state);
        if (request->mode == TA_SORT_TYPED_COPY) {
            const ta_byte_box *box = ta_byte_array_at(state, receiver);
            if (!ta_typed_create(state, &(ta_typed_shape){box->type, length})) return false;
            made = ta_pop_slot(state);
        }
    } else {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
        if (!ta_object_type(kind)) {
            if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
            receiver = ta_pop_slot(state);
        }
    }
    state->hot.value_count = request->base;
    *started = true;
    const ta_binary64 operands[] = {{.number = request->mode}, receiver, request->compare, {.number = length}, made};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_SORT, operands, 5, request->truth_result, TA_RETURN_PLAIN});
}

bool ta_visit_slice_start(ta_tinyscript_executor *state, const ta_typed_slice *slice, bool *started)
{
    *started = false;
    ta_typed_range range;
    if (!ta_typed_slice_range(state, &(ta_typedarray_call){TA_NATIVE_PROTO_TYPEDARRAY_SLICE, slice->receiver, slice->args}, &range))
        return false;
    if (ta_typed_default_species(state, slice->receiver)) return true; /* The native copies the bytes. */
    *started = true;
    return ta_visit_slice_run(state, slice, range);
}

bool ta_visit_slice_run(ta_tinyscript_executor *state, const ta_typed_slice *slice, ta_typed_range range)
{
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

bool ta_visit_flatmap_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    ta_visit_request flat = *request;
    flat.mode = TA_VISIT_FLATMAP;
    return ta_visit_start(state, &flat, started);
}

bool ta_visit_collection_start(ta_tinyscript_executor *state, const ta_collection_visit *request)
{
    ta_binary64 collection = ta_collection_value(state, request->receiver);
    if (ta_tag_kind(collection.bits) != request->owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(collection), request->owner);
    if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_table_observe(table, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); /* Ordinals for the cursor. */
    state->hot.value_count = request->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->receiver, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = request->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = collection,
        [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_COLLECTION, TA_VISIT_NEXT));
    return true;
}

bool ta_visit_compute_start(ta_tinyscript_executor *state, const ta_collection_visit *request)
{
    ta_binary64 collection = ta_collection_value(state, request->receiver), key = request->option, value;
    if (ta_tag_kind(collection.bits) != request->owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    ta_key lookup = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
    if (request->owner == TA_WEAK_MAP && !ta_can_be_held_weakly(state, &lookup))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    if (ta_tag_kind(key.bits) == TA_NUMBER && key.number == 0) { /* -0 is +0. */
        key = ta_pack_value(TA_NUMBER, 0);
        lookup.value = 0;
    }
    const ta_ordered_table *map = ta_table_at(state, ta_unpack_scalar(collection), request->owner);
    if (!map || !ta_make_key(state, &lookup)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool answered = ta_map_get(map, &lookup, &value.bits); /* Present: its value, no call. */
    const ta_prepared_function *fn = answered ? NULL : ta_visit_fast_function(state, request->callback);
    if (fn && state->native.journal.fuel >= 4) { /* A fast callback runs here (ta_visit_run_fast). */
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = request->callback, .receiver = ta_pack_value(TA_VOID, 0), .arguments = &key, .count = 1,
            .budget = limit, .undo = &undo};
        answered = ta_visit_run_fast(state, fn, &call);
        if (!answered && (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error)) return false;
        if (answered) {
            state->native.journal.fuel -= (uint64_t)call.cost + 2;
            value = call.result;
            if (!ta_compute_store(state, &(ta_map_entry){collection, key, value})) return false;
        }
    }
    state->hot.value_count = request->base;
    if (answered) return ta_push_slot(state, value) && (!request->truth_result || ta_boolean_result(state));
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->receiver, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = undefined,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = collection,
        [TA_VISIT_VALUE - 1] = key,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_COMPUTE, TA_VISIT_NEXT));
    return true;
}
