/* Iterator.prototype's methods, Iterator.from, Iterator.concat and the helpers' next and return:
 * the receiver of a helper's method checked here, the rest builtins/iterator.ts in bytecode. */
#include "runtime.h"

/* Iterator.prototype's methods (27.1.4), Iterator.from and concat (27.1.3.2), and the next and
 * return of %IteratorHelperPrototype% and %WrapForValidIteratorPrototype%: the helper's receiver
 * checked here, everything else in builtins/iterator.ts. */
bool ta_iterator_method_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0];
    ta_binary64 first = call->count ? call->frame[2] : undefined, second = call->count > 1 ? call->frame[3] : undefined;
    uint32_t id = call->id;
    bool closing = id == TA_NATIVE_ITERATOR_WRAP_RETURN || id == TA_NATIVE_ITERATOR_HELPER_RETURN;
    ta_builtin_bc_call bytecode = {.truth_result = call->truth_result, .return_mode = TA_RETURN_PLAIN};
    ta_binary64 operands[5] = {receiver, first, second};
    if (id == TA_NATIVE_ITERATOR_WRAP_NEXT || id == TA_NATIVE_ITERATOR_WRAP_RETURN) {
        const uint64_t *slots = ta_iterator_helper_slots(state, receiver);
        if (!slots || (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number != TA_HELPER_WRAP)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "WrapForValidIteratorPrototype method called on an incompatible receiver");
        operands[0] = (ta_binary64){.bits = slots[TA_HELPER_CALLBACK]};
        operands[1] = ta_pack_value(TA_BOOLEAN, closing);
        bytecode.id = TA_BUILTIN_BC_ITER_WRAP_STEP;
        bytecode.count = 2;
    } else if (id == TA_NATIVE_ITERATOR_HELPER_NEXT || id == TA_NATIVE_ITERATOR_HELPER_RETURN) {
        uint64_t *slots = ta_iterator_helper_slots(state, receiver);
        if (slots && (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number == TA_HELPER_WRAP) slots = NULL;
        if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator helper method called on an incompatible receiver");
        unsigned now = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_STATE]}).number;
        if (now == TA_HELPER_RUNNING) return ta_language_error(state, TA_ERROR_TYPEERROR, "Generator is already running");
        if (now == TA_HELPER_COMPLETED) {
            state->hot.value_count = call->base;
            if (!ta_iteration_result(state, undefined, true)) return false;
            return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) && (!call->truth_result || ta_boolean_result(state));
        }
        /* A return before the first next completes the helper first. */
        slots[TA_HELPER_STATE] = (ta_binary64){.number = closing && now == TA_HELPER_SUSPENDED_START ? TA_HELPER_COMPLETED : TA_HELPER_RUNNING}.bits;
        operands[1] = (ta_binary64){.bits = slots[TA_HELPER_CALLBACK]};
        operands[2] = ta_pack_value(TA_BOOLEAN, closing);
        bytecode.id = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number == TA_HELPER_ZIP ?
            TA_BUILTIN_BC_ITER_ZIP_STEP : TA_BUILTIN_BC_ITER_HELPER_STEP;
        bytecode.count = 3;
    } else if (id == TA_NATIVE_STATIC_ITERATOR_FROM) {
        operands[0] = first;
        operands[1] = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE));
        bytecode.id = TA_BUILTIN_BC_ITER_FROM;
        bytecode.count = 2;
    } else if (id == TA_NATIVE_STATIC_ITERATOR_CONCAT) {
        if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
        operands[0] = ta_pop_slot(state);
        bytecode.id = TA_BUILTIN_BC_ITER_CONCAT;
        bytecode.count = 1;
    } else {
        static const struct { uint32_t id; unsigned helper, mode; } methods[] = {
            {TA_NATIVE_PROTO_ITERATOR_MAP, TA_HELPER_MAP, 0}, {TA_NATIVE_PROTO_ITERATOR_FILTER, TA_HELPER_FILTER, 0},
            {TA_NATIVE_PROTO_ITERATOR_TAKE, TA_HELPER_TAKE, 0}, {TA_NATIVE_PROTO_ITERATOR_DROP, TA_HELPER_DROP, 0},
            {TA_NATIVE_PROTO_ITERATOR_FLATMAP, TA_HELPER_FLATMAP, 0}, {TA_NATIVE_PROTO_ITERATOR_CHUNKS, TA_HELPER_CHUNKS, 0},
            {TA_NATIVE_PROTO_ITERATOR_WINDOWS, TA_HELPER_WINDOWS, 0},
            {TA_NATIVE_PROTO_ITERATOR_FOREACH, 0, 0}, {TA_NATIVE_PROTO_ITERATOR_SOME, 0, 1}, {TA_NATIVE_PROTO_ITERATOR_EVERY, 0, 2},
            {TA_NATIVE_PROTO_ITERATOR_FIND, 0, 3}, {TA_NATIVE_PROTO_ITERATOR_REDUCE, 0, 4}, {TA_NATIVE_PROTO_ITERATOR_TOARRAY, 0, 5},
            {TA_NATIVE_PROTO_ITERATOR_INCLUDES, 0, 6}, {TA_NATIVE_PROTO_ITERATOR_JOIN, 0, 7},
        };
        size_t found = 0;
        while (found < sizeof methods / sizeof methods[0] && methods[found].id != id) ++found;
        if (found == sizeof methods / sizeof methods[0]) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (methods[found].helper) {
            operands[0] = (ta_binary64){.number = methods[found].helper};
            operands[1] = receiver;
            operands[2] = first;
            operands[3] = second;
            bytecode.id = TA_BUILTIN_BC_ITER_HELPER;
            bytecode.count = 4;
        } else {
            operands[0] = (ta_binary64){.number = methods[found].mode};
            operands[1] = receiver;
            operands[2] = first;
            operands[3] = second;
            operands[4] = ta_pack_value(TA_BOOLEAN, call->count > 1);
            bytecode.id = TA_BUILTIN_BC_ITER_CONSUME;
            bytecode.count = 5;
        }
    }
    bytecode.args = operands;
    state->hot.value_count = call->base;
    return ta_call_builtin_bc(state, &bytecode);
}

static bool ta_iterator_bytecode(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_builtin_bc_call bytecode)
{
    state->hot.value_count = call->base;
    bytecode.truth_result = call->truth_result;
    bytecode.return_mode = TA_RETURN_PLAIN;
    return ta_call_builtin_bc(state, &bytecode);
}

/* Array.from when C does not walk the items (builtins/array.ts, arrFrom). */
bool ta_array_from_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    const ta_binary64 operands[] = {call->frame[0], call->count ? call->frame[2] : undefined, call->count > 1 ? call->frame[3] : undefined,
        call->count > 2 ? call->frame[4] : undefined};
    return ta_iterator_bytecode(state, call, (ta_builtin_bc_call){.id = TA_BUILTIN_BC_ARR_FROM, .args = operands, .count = 4});
}

/* Array.of with a this other than %Array% (builtins/array.ts, arrOf over the arguments' list). */
bool ta_array_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    const ta_binary64 operands[] = {call->frame[0], ta_pop_slot(state)};
    return ta_iterator_bytecode(state, call, (ta_builtin_bc_call){.id = TA_BUILTIN_BC_ARR_OF, .args = operands, .count = 2});
}

/* %TypedArray%.of with a constructor of the program's or items to convert (builtins/typed-array.ts, taOf). */
bool ta_visit_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    if (!ta_require_constructor(state, call->frame[0]) ||
        !ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    const ta_binary64 operands[] = {call->frame[0], ta_pop_slot(state)};
    return ta_iterator_bytecode(state, call, (ta_builtin_bc_call){.id = TA_BUILTIN_BC_TA_OF, .args = operands, .count = 2});
}

/* Math.sumPrecise (builtins/iterator.ts, iterSum; the sum itself math_sum_list's, in C). */
bool ta_sum_precise_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    const ta_binary64 operands[] = {call->count ? call->frame[2] : ta_pack_value(TA_VOID, 0)};
    return ta_iterator_bytecode(state, call, (ta_builtin_bc_call){.id = TA_BUILTIN_BC_ITER_SUM, .args = operands, .count = 1});
}

/* Object.groupBy and Map.groupBy (builtins/iterator.ts, iterGroupBy) into a target made here. */
bool ta_group_by_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    bool map = call->id == TA_NATIVE_STATIC_MAP_GROUPBY;
    if (map ? !ta_map_instruction(state, TA_INTRINSIC_MAP_NEW, false) : !ta_new_record(state, NULL, NULL)) return false;
    const ta_binary64 operands[] = {call->count ? call->frame[2] : undefined, call->count > 1 ? call->frame[3] : undefined,
        ta_pack_value(map ? TA_MAP : TA_RECORD, ta_pop(state)), ta_pack_value(TA_BOOLEAN, !map)};
    return ta_iterator_bytecode(state, call, (ta_builtin_bc_call){.id = TA_BUILTIN_BC_ITER_GROUP_BY, .args = operands, .count = 4});
}

/* %TypedArray%.from: the native copies an array, a typed array or an array-like object into an
 * intrinsic constructor's array; anything else is builtins/typed-array.ts's taFrom. */
bool ta_visit_from_start(ta_tinyscript_executor *state, const ta_typed_from *from, bool *started)
{
    *started = false;
    ta_binary64 constructor = from->constructor, mapfn = from->mapfn;
    /* A typed array constructor of the running realm; in a guest realm a bare one is the program's. */
    bool intrinsic = ta_tag_kind(constructor.bits) == TA_NATIVE && !state->session.guest_realm &&
        ta_typedarray_type((uint32_t)ta_unpack_scalar(constructor)) >= 0;
    bool mapping = ta_tag_kind(mapfn.bits) != TA_VOID;
    if (!intrinsic && !ta_require_constructor(state, constructor)) return false;
    if (mapping && !ta_callable(mapfn)) return ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    if (intrinsic && !mapping && ta_tag_kind(from->source.bits) != TA_STRING && !ta_typed_iterates(state, from->source)) return true;
    uint8_t kind = ta_tag_kind(from->source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "from requires an array-like or iterable");
    const ta_binary64 operands[] = {constructor, from->source, mapfn, from->option};
    state->hot.value_count = from->base;
    *started = true;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_FROM, operands, 4, from->truth_result, TA_RETURN_PLAIN});
}
