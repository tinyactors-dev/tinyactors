/* Array's and %TypedArray%.prototype's callback methods, Map's and Set's forEach and
 * getOrInsertComputed (d-native-builtins, docs/native-drivers.md): the loop over a dense array or a
 * plain typed array whose callback is a pure register block runs here, in C (ta_visit_fast), each
 * call transactional (ta_run_fast_function); every other call, and the rest of one whose callback
 * bailed, runs in bytecode (arrVisit, taVisit, collForEach, collCompute in builtins/), from where
 * the C loop stopped. Also: Array sort's choice of the bytecode sort, and %TypedArray%.prototype.slice
 * with a species of the program's. */
#include "runtime.h"
#include "execution.h"

/* The modes, as arrVisit numbers them. */
enum {
    TA_VISIT_FOREACH = 1, TA_VISIT_MAP, TA_VISIT_FILTER, TA_VISIT_SOME, TA_VISIT_EVERY, TA_VISIT_FIND, TA_VISIT_FINDLAST,
    TA_VISIT_FINDINDEX, TA_VISIT_FINDLASTINDEX, TA_VISIT_REDUCE, TA_VISIT_REDUCERIGHT,
    TA_VISIT_FLATMAP = 16, TA_VISIT_MODES
};

static bool ta_visit_reverse(unsigned mode)
{
    return mode == TA_VISIT_FINDLAST || mode == TA_VISIT_FINDLASTINDEX || mode == TA_VISIT_REDUCERIGHT;
}

static bool ta_visit_reduces(unsigned mode)
{
    return mode == TA_VISIT_REDUCE || mode == TA_VISIT_REDUCERIGHT;
}

/* The callback's prepared function when a visit or a sort runs it without leaving the driver
 * (ta_visit_run_fast): a single pure returning register block; or, on a host that runs the module's
 * functions itself (state->external_call), any of the module's functions. NULL otherwise. */
static const ta_prepared_function *ta_visit_fast_function(const ta_tinyscript_executor *state, ta_binary64 callback)
{
    if (ta_tag_kind(callback.bits) != TA_FUNCTION) return NULL;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callback));
    if (slot < TA_FIRST_GUEST_SLOT || !state->session.module->table_count ||
        slot >= state->session.module->tables[0].length || state->session.module->tables[0].slots[slot] == 0)
        return NULL;
    const ta_prepared_function *fn = &state->session.module->functions[state->session.module->tables[0].slots[slot] - 1];
    if (__builtin_expect(state->external_call != NULL, 0))
        return ta_bound_at(state, callback) || ta_proxy_object(state, callback) ? NULL : fn;
    return TA_EXECUTE_REGISTER_CODE && fn->fast_entry ? fn : NULL;
}

/* A fast loop's call of its callback (ta_visit_fast_function): transactional, undone when it bails
 * (ta_run_fast_function); or the host runs it to its end (external_call), the generic entry's window
 * laid out as ta_call_native lays it out. The callback may then change the list, grow the heap or
 * throw, so a loop reads its list again after each call. False with nothing done when it bails or the
 * host declines, or with the error pending (a thrown value on the stack's top) when it failed. */
static bool ta_visit_run_fast(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)state;
    (void)fn;
    (void)call;
    return false;
#else
    if (TA_EXECUTE_REGISTER_CODE && __builtin_expect(state->external_call == NULL, 1))
        return ta_run_fast_function(state, fn, call);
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
    if (!state->external_call(state, (uint32_t)(fn - state->session.module->functions))) {
        state->hot.value_count = base;
        return false;
    }
    if (state->hot.pending_error || state->hot.status != TA_TINYSCRIPT_YIELD) return false;
    if (state->hot.value_count <= base) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    call->result = state->hot.values[state->hot.value_count - 1];
    call->cost = 0;
    state->hot.value_count = base;
    return true;
#endif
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

/* The longest array the compiled loop visits with a callback the C loop could run itself: the C
 * loop's start (the native's call, ta_visit_start) costs more than this many calls from the loop. */
enum { TA_VISIT_COMPILED_FAST = 8 };

/* Whether the loop a compiled call of Array.prototype's map, filter, some, every, forEach or reduce
 * lowers to (ta_tree_array_visit) may stand for the method: an array, whose species is %Array% when
 * the method makes its result with it (map, filter), no Proxy whose has trap HasProperty would run,
 * and a function, one the C loop runs itself (ta_visit_fast_function) only over a short array. */
bool ta_array_plain_visit(ta_tinyscript_executor *state)
{
    bool species = ta_pop(state) != 0;
    ta_binary64 callback = ta_pop_slot(state), list = ta_pop_slot(state);
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    bool plain = array != NULL && !state->hot.has_proxies && ta_tag_kind(callback.bits) == TA_FUNCTION &&
        (array->length <= TA_VISIT_COMPILED_FAST || ta_visit_fast_function(state, callback) == NULL) &&
        (!species || ta_default_array_species(state, list));
    return ta_push(state, plain);
}

/* Whether an array's iteration reads its elements in order as the array-like path does: a dense
 * array or a typed array whose @@iterator and %ArrayIteratorPrototype%.next are the intrinsic ones. */
bool ta_visit_plain_iteration(const ta_tinyscript_executor *state, ta_binary64 source, ta_binary64 method)
{
    if (ta_byte_array_at(state, source)) {
        if (method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_TYPEDARRAY_VALUES).bits) return false;
    } else {
        if (ta_tag_kind(source.bits) != TA_ARRAY || method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits) return false;
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(source));
        if (!array || array->sparse || array->length != array->count) return false;
    }
    uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!species) return true;
    const ta_record *prototype = ta_record_at(state, species);
    ta_key next = ta_fixed_key(TA_FIELD_NEXT);
    uint64_t found = 0;
    return prototype && ta_record_own(prototype, &next, &found) && found == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_ITERATOR_NEXT).bits;
}

/* A callback method's loop: the receiver O, the callback, thisArg, len and k; the result A (a typed
 * array's map result, or filter's kept elements, an array), or a reduce's accumulator and whether
 * it has one; the answer once the loop finished. */
typedef struct {
    ta_binary64 list, callback, option, result, accumulator, answer;
    double length, index;
    unsigned mode;
    bool typed, accumulated;
} ta_visit_loop;

/* The answer of a loop that ran to len: map's and filter's result (a typed array's filter answers
 * false in *finished, its result made in bytecode by the species), some false, every true, the
 * find indices -1, a reduce its accumulator or a TypeError with none. */
static bool ta_visit_end(ta_tinyscript_executor *state, ta_visit_loop *loop, bool *finished)
{
    unsigned mode = loop->mode;
    *finished = !(loop->typed && mode == TA_VISIT_FILTER);
    switch (mode) {
        case TA_VISIT_MAP:
            if (!loop->typed) { /* ArraySpeciesCreate(O, len): its holes stay, and its length is len. */
                const ta_array *existing = ta_array_at(state, ta_unpack_scalar(loop->result));
                ta_array *result = existing ? ta_writable_array(state, existing, ta_unpack_scalar(loop->result)) : NULL;
                if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (result->length < loop->length) result->length = (uint32_t)loop->length;
            }
            loop->answer = loop->result;
            return true;
        case TA_VISIT_FILTER: loop->answer = loop->result; return true;
        case TA_VISIT_SOME: loop->answer = ta_pack_value(TA_BOOLEAN, 0); return true;
        case TA_VISIT_EVERY: loop->answer = ta_pack_value(TA_BOOLEAN, 1); return true;
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: loop->answer = ta_pack_value(TA_NUMBER, -1); return true;
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT:
            if (!loop->accumulated) return ta_language_error(state, TA_ERROR_TYPEERROR, "Reduce of empty array with no initial value");
            loop->answer = loop->accumulator;
            return true;
        default: loop->answer = ta_pack_value(TA_VOID, 0); return true;
    }
}

/* The loop over a dense array or a typed array whose callback is a single pure returning register
 * block, without leaving the native: true with *finished set when it answered (loop->answer), true
 * with *finished clear when the rest goes to bytecode from loop->index (a hole, an accessor, a list
 * no longer dense, low fuel, or a callback that bailed); false on an error. */
static bool ta_visit_fast(ta_tinyscript_executor *state, ta_visit_loop *loop, bool *finished)
{
    *finished = false;
    unsigned mode = loop->mode;
    ta_binary64 list = loop->list, callback = loop->callback;
    bool typed = loop->typed;
    const ta_prepared_function *fn = ta_visit_fast_function(state, callback);
    if (!fn) return true;
    const ta_array *array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
    if (!typed && (!array || array->sparse)) return true;
    bool reverse = ta_visit_reverse(mode), reduces = ta_visit_reduces(mode);
    double length = loop->length;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    for (;;) {
        double k = loop->index;
        if (reverse ? k < 0 : k >= length) return ta_visit_end(state, loop, finished);
        if (state->native.journal.fuel < 4) return true;
        if (__builtin_expect(state->external_call != NULL, 0)) { /* The last callback may have changed the list. */
            if (typed ? ta_detached_view(state, list) : !(array = ta_array_at(state, ta_unpack_scalar(list))) || array->sparse)
                return true;
        }
        ta_binary64 element;
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = list, .index = k}, &element)) return false;
        } else {
            if (k < 0 || k >= array->count) return true;
            element.bits = array->values[(uint32_t)k];
            if (ta_tag_kind(element.bits) == TA_ACCESSOR) return true;
        }
        if (reduces && !loop->accumulated) {
            loop->accumulator = element;
            loop->accumulated = true;
            loop->index += reverse ? -1 : 1;
            continue;
        }
        ta_binary64 args[4];
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = callback, .arguments = args, .budget = limit, .undo = &undo};
        if (reduces) {
            args[0] = loop->accumulator;
            args[1] = element;
            args[2] = ta_pack_value(TA_NUMBER, k);
            args[3] = list;
            call.receiver = undefined;
            call.count = 4;
        } else {
            args[0] = element;
            args[1] = ta_pack_value(TA_NUMBER, k);
            args[2] = list;
            call.receiver = loop->option;
            call.count = 3;
        }
        /* A callback that bails, with nothing done, does so again on its next element: the rest of
         * the visit calls it from bytecode. */
        if (!ta_visit_run_fast(state, fn, &call)) return state->hot.status == TA_TINYSCRIPT_YIELD && !state->hot.pending_error;
        state->native.journal.fuel -= (uint64_t)call.cost + 2;
        ta_binary64 value = call.result;
        if (reduces) {
            loop->accumulator = value;
        } else if (mode == TA_VISIT_MAP && typed) {
            if (!ta_typed_write(state, &(ta_typed_slot){loop->result, k, value})) return false;
        } else if (mode == TA_VISIT_MAP) {
            if (!ta_push_slot(state, loop->result) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, k)) ||
                !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
            ta_drop(state, 1);
            array = ta_array_at(state, ta_unpack_scalar(list));
            if (!array || array->sparse) {
                loop->index += reverse ? -1 : 1;
                return true;
            }
        } else if (mode != TA_VISIT_FOREACH) {
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            bool truth = ta_pop(state) != 0;
            if (mode == TA_VISIT_FILTER) {
                if (truth) {
                    const ta_array *result = ta_array_at(state, ta_unpack_scalar(loop->result));
                    if (!result || !ta_push_slot(state, loop->result) ||
                        !ta_push_slot(state, ta_pack_value(TA_NUMBER, result->length)) ||
                        !ta_push_slot(state, element) || !ta_define_array_result(state)) return false;
                    ta_drop(state, 1);
                    array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
                    if (!typed && (!array || array->sparse)) {
                        loop->index += reverse ? -1 : 1;
                        return true;
                    }
                }
            } else if ((mode == TA_VISIT_SOME && truth) || (mode == TA_VISIT_EVERY && !truth)) {
                loop->answer = ta_pack_value(TA_BOOLEAN, truth);
                *finished = true;
                return true;
            } else if ((mode == TA_VISIT_FIND || mode == TA_VISIT_FINDLAST) && truth) {
                loop->answer = element;
                *finished = true;
                return true;
            } else if ((mode == TA_VISIT_FINDINDEX || mode == TA_VISIT_FINDLASTINDEX) && truth) {
                loop->answer = ta_pack_value(TA_NUMBER, k);
                *finished = true;
                return true;
            }
        }
        loop->index += reverse ? -1 : 1;
    }
}

/* The method's answer pushed at the native's base (truth_result: as a boolean). */
static bool ta_visit_answer(ta_tinyscript_executor *state, const ta_visit_request *request, ta_binary64 answer)
{
    state->hot.value_count = request->base;
    return ta_push_slot(state, answer) && (!request->truth_result || ta_boolean_result(state));
}

bool ta_visit_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    *started = false;
    unsigned mode = request->mode;
    ta_binary64 list = request->list, undefined = ta_pack_value(TA_VOID, 0);
    if (mode == 0 || mode >= TA_VISIT_MODES) return true;
    double length;
    if (request->typed) {
        /* ValidateTypedArray (23.2.4.4), then len: a TypeError for another value or a detached buffer. */
        length = ta_typed_length(state, list);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, list)) return ta_detached_error(state);
    } else {
        if (!ta_visit_length(state, list, &length)) return false;
        /* A receiver whose length or elements C does not read (a Proxy, a typed array, a String
         * object, a length getter), a species other than plainly %Array%'s, and flatMap run in
         * bytecode from the start (arrVisit in builtins/array.ts). */
        bool species = (mode == TA_VISIT_MAP || mode == TA_VISIT_FILTER) && !ta_default_array_species(state, list);
        if (length < 0 || species || mode == TA_VISIT_FLATMAP) {
            state->hot.value_count = request->base;
            *started = true;
            const ta_binary64 operands[] = {{.number = mode}, list, request->callback, request->option,
                ta_pack_value(TA_BOOLEAN, request->provided), undefined};
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_VISIT, operands, 6, request->truth_result, TA_RETURN_PLAIN});
        }
    }
    *started = true;
    state->hot.value_count = request->base;
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    /* ArrayCreate(len) of a map past 2^32 - 1 elements. */
    if (!request->typed && mode == TA_VISIT_MAP && length > 4294967295.0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    ta_visit_loop loop = {.list = list, .callback = request->callback, .option = request->option, .result = undefined,
        .accumulator = request->option, .answer = undefined, .length = length, .index = ta_visit_reverse(mode) ? length - 1 : 0,
        .mode = mode, .typed = request->typed, .accumulated = request->provided};
    /* A typed array's map with the default species makes its result first, in C; with another, in
     * bytecode. filter keeps its elements in an array, for the result made at the end. */
    bool plain = !request->typed || !(mode == TA_VISIT_MAP || mode == TA_VISIT_FILTER) || ta_typed_default_species(state, list);
    if (plain && (mode == TA_VISIT_FILTER || mode == TA_VISIT_MAP)) {
        if (request->typed && mode == TA_VISIT_MAP) {
            if (!ta_typed_create(state, &(ta_typed_shape){(uint8_t)ta_typedarray_type((uint32_t)ta_unpack_scalar(ta_typed_constructor(state, list))),
                    length})) return false;
        } else if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        else if (!ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)))) return false;
        loop.result = *ta_peek(state, 0); /* Held on the stack while the loop runs. */
    } else if (!plain && mode == TA_VISIT_FILTER) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)))) return false;
        loop.result = *ta_peek(state, 0);
    }
    bool finished = false;
    if (plain && !ta_visit_fast(state, &loop, &finished)) return false;
    if (finished) return ta_visit_answer(state, request, loop.answer);
    /* The rest from k in bytecode, with len, A or the accumulator, and whether it has one. */
    const ta_binary64 progress[4] = {{.number = loop.length}, {.number = loop.index},
        ta_visit_reduces(mode) ? loop.accumulator : loop.result, ta_pack_value(TA_BOOLEAN, loop.accumulated)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){progress, 4}, false)) return false;
    ta_binary64 resume = ta_pop_slot(state);
    state->hot.value_count = request->base;
    if (request->typed) {
        const ta_binary64 operands[] = {{.number = mode}, list, request->callback, request->option, resume};
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_VISIT, operands, 5, request->truth_result, TA_RETURN_PLAIN});
    }
    const ta_binary64 operands[] = {{.number = mode}, list, request->callback, request->option, ta_pack_value(TA_BOOLEAN, request->provided), resume};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_VISIT, operands, 6, request->truth_result, TA_RETURN_PLAIN});
}

bool ta_visit_flatmap_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    ta_visit_request flat = *request;
    flat.mode = TA_VISIT_FLATMAP;
    return ta_visit_start(state, &flat, started);
}

/* Map's and Set's forEach from the cursor (len, k): the next live entry's callback(value, key,
 * receiver) with thisArg, the collection read again at each entry, so entries the callback adds are
 * visited and those it deletes are not (24.1.3.5, 24.2.3.6). A fast callback runs here, entry after
 * entry, until it bails or the fuel is low; the rest is collForEach in bytecode, from the cursor. */
bool ta_visit_collection_start(ta_tinyscript_executor *state, const ta_collection_visit *request)
{
    ta_binary64 collection = ta_collection_value(state, request->receiver);
    uint8_t kind = request->owner;
    if (ta_tag_kind(collection.bits) != kind) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    ta_ordered_table *observed = ta_table_at(state, ta_unpack_scalar(collection), kind);
    if (!observed) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_table_observe(observed, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); /* Ordinals for the cursor. */
    state->hot.value_count = request->base;
    const ta_prepared_function *fn = ta_visit_fast_function(state, request->callback);
    ta_table_cursor cursor = {0, 0};
    while (fn && state->native.journal.fuel >= 4) {
        const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(collection), kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_table_cursor next = cursor;
        uint32_t slot = ta_table_advance(table, &next);
        if (!slot) return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && (!request->truth_result || ta_boolean_result(state));
        const ta_key *entry = &table->entries[slot - 1].key;
        ta_binary64 key = ta_pack_value(entry->type, entry->value);
        ta_binary64 arguments[3] = {kind == TA_MAP ? (ta_binary64){.bits = table->values[slot - 1]} : key, key, request->receiver};
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = request->callback, .receiver = request->option, .arguments = arguments,
            .count = 3, .budget = limit, .undo = &undo};
        if (!ta_visit_run_fast(state, fn, &call)) {
            if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
            break; /* Bailed with nothing done: this entry's call and every later one from bytecode. */
        }
        state->native.journal.fuel -= (uint64_t)call.cost + 2;
        cursor = next;
    }
    const ta_binary64 position[4] = {{.number = (double)cursor.after}, {.number = cursor.hint}, ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){position, 4}, false)) return false;
    const ta_binary64 operands[] = {collection, request->callback, request->option, request->receiver, ta_pop_slot(state)};
    state->hot.value_count = request->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_COLL_FOR_EACH, operands, 5, request->truth_result, TA_RETURN_PLAIN});
}

/* getOrInsertComputed of a Map or a WeakMap: a present key's value at once; a missing key's
 * callback here when it runs fast, else collCompute in bytecode; its value stored for the key. */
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
    const ta_binary64 operands[] = {collection, key, request->callback};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_COLL_COMPUTE, operands, 3, request->truth_result, TA_RETURN_PLAIN});
}

/* %TypedArray%.prototype.slice with a species of the program's (taSlice in builtins/typed-array.ts),
 * the native's conversions done: from range. */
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
    const ta_binary64 operands[] = {slice->receiver, {.number = range.start}, {.number = range.count}};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_SLICE, operands, 3, slice->truth_result, TA_RETURN_PLAIN});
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
    ta_own_source own = {0};
    ta_array_own_source(array, &own);
    if (ta_sort_slot_guest((ta_sort_slots){&own, true})) return true;
    bool holes = array->count < array->length;
    for (uint32_t i = 0; !holes && !array->sparse && i < array->count; ++i)
        holes = ta_tag_kind(array->values[i]) == 0;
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
