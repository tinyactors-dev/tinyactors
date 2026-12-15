/* The built-ins' bytecode (d-bc-builtins): calls of the reentrant built-ins written in
 * builtins/NAME.ts, compiled ahead of time into ta_builtins_module (builtins-bc.c); their closures;
 * and their literals, whose references start at TA_BUILTINS_LITERAL_BASE, above every other. */
#include "runtime.h"

bool ta_call_builtin_bc(ta_tinyscript_executor *state, const ta_builtin_bc_call *call)
{
    const ta_prepared_function *fn = &ta_builtins_module.functions[ta_builtins_entries[call->id]];
    uint32_t base = state->hot.value_count;
    if (call->count != fn->type->count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (base + call->count > TA_VALUE_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < call->count; ++i) state->hot.values[base + i] = call->args[i];
    state->hot.value_count = base + call->count;
    /* The bridge keeps the running module and realm, and answers as the native's call would. */
    if (!ta_linked_bridge(state, base, call->truth_result)) return false;
    ta_frame_top(state)->return_mode = call->return_mode;
    if (!ta_start_frame(state, fn)) {
        ta_pop_frame(state);
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    state->session.module = &ta_builtins_module;
    return true;
}

/* A built-in's closure: its function is a slot of the built-ins' table with TA_BUILTINS_FLAG, which
 * TA_LINKED_FLAG (linked.c) never is, and its one cell past count holds the guest realm that made it
 * (GetFunctionRealm); count stays below capacity, so no program slot names it (ta_function_target). */
static const uint32_t TA_BUILTINS_FLAG = 1u << 30;

bool ta_builtins_closure_new(ta_tinyscript_executor *state, const ta_builtins_closure_spec *spec)
{
    if (spec->count > TA_MAX_LOCALS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_closure *closure = ta_allocate(ta_heap_arena(state), sizeof *closure + (spec->count + 1) * sizeof(uint32_t), _Alignof(ta_closure));
    if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *closure = (ta_closure){.function = spec->slot | TA_BUILTINS_FLAG, .capacity = spec->count + 1};
    closure->cells[spec->count] = state->session.guest_realm;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CLOSURE, .value.closure = closure});
}

bool ta_builtins_closure(const ta_tinyscript_executor *state, ta_binary64 value, ta_builtins_closure_info *found)
{
    if (ta_tag_kind(value.bits) != TA_FUNCTION) return false;
    const ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(value));
    if (!closure || (closure->function & (TA_BUILTINS_FLAG | TA_LINKED_FLAG)) != TA_BUILTINS_FLAG || closure->capacity < 1) return false;
    if (found) *found = (ta_builtins_closure_info){closure->function & ~TA_BUILTINS_FLAG, closure->cells[closure->capacity - 1]};
    return true;
}

bool ta_builtins_data(uint32_t reference, ta_bytes *data)
{
    if (!ta_builtins_literal_ref((double)reference)) return false;
    uint32_t offset = reference - TA_BUILTINS_LITERAL_BASE;
    if (offset >= ta_builtins_module.data.length) return false;
    *data = (ta_bytes){ta_builtins_module.data.data + offset, ta_builtins_module.data.length - offset};
    return true;
}

bool ta_builtins_literal(uint32_t reference, ta_bytes *units)
{
    return ta_builtins_literal_ref((double)reference) &&
        ta_literal_utf16_at(ta_builtins_module.data, reference - TA_BUILTINS_LITERAL_BASE, units);
}

/* An array iterator's step over a Proxy or a length getter (builtin.h), in builtins/array.ts. */
bool ta_array_step_start(ta_tinyscript_executor *state, const ta_array_step *request)
{
    const ta_binary64 operands[] = {request->iterator, {.number = request->answer}};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_ITER_STEP, operands, 2, request->truth_result,
        request->return_mode});
}

/* A base constructor's this over a new target whose prototype a Proxy's get trap reads (builtin.h),
 * in builtins/proxy.ts. */
bool ta_proxy_receiver_start(ta_tinyscript_executor *state, ta_binary64 new_target)
{
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_RECEIVER, &new_target, 1, false, TA_RETURN_PLAIN});
}

/* A class's heritage whose prototype a getter or a get trap reads (builtin.h), in builtins/object.ts. */
bool ta_link_class_start(ta_tinyscript_executor *state, const ta_class_link *link)
{
    const ta_binary64 operands[] = {{.number = link->reference}, link->parent};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_P6R_LINK_CLASS, operands, 2, false, TA_RETURN_PLAIN});
}

/* A global identifier a Proxy on the global object's chain answers (builtin.h), in builtins/object.ts. */
bool ta_global_binding_start(ta_tinyscript_executor *state, const ta_global_proxied *binding)
{
    const ta_binary64 operands[] = {binding->global, binding->name, {.number = binding->mode}, binding->value};
    bool write = binding->mode > TA_ENV_PRESENT;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_P6R_GLOBAL_BINDING, operands, 4, false,
        write ? TA_RETURN_DISCARD : TA_RETURN_PLAIN});
}

/* Function.prototype.bind of a Proxy (builtin.h), in builtins/object.ts: the bound this and arguments
 * as one array, made while the window still roots them. */
bool ta_bind_start(ta_tinyscript_executor *state, const ta_bind_request *request)
{
    if (!ta_array_from_arguments(state, request->args, false)) return false;
    const ta_binary64 operands[] = {request->target, ta_pop_slot(state)};
    state->hot.value_count = request->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_P6R_BIND, operands, 2, request->truth_result, TA_RETURN_PLAIN});
}

/* A dynamic function's prototype read by a Proxy new target's get trap (builtin.h), in builtins/proxy.ts. */
bool ta_dynamic_prototype_start(ta_tinyscript_executor *state, const ta_dynamic_prototype *request)
{
    const ta_binary64 operands[] = {request->made, request->new_target, request->fallback};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_DYNAMIC_PROTOTYPE, operands, 3, request->truth_result,
        request->return_mode});
}

/* A for-of's step over a RegExp String Iterator whose matcher's exec is the program's (builtin.h),
 * in builtins/regexp-protocol.ts. */
bool ta_regexp_step_start(ta_tinyscript_executor *state, ta_binary64 iterator)
{
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_RX_ITERATOR_STEP, &iterator, 1, false, TA_RETURN_PLAIN});
}
