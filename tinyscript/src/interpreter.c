/* The run loop: frames and the value stack, instructions and register blocks, calls and returns,
 * exceptions and unwinding, linear memory, integer and floating-point operations, effects and
 * resumption. */
#include "runtime.h"

ta_frame *ta_chunk_frame(ta_tinyscript_executor *state, uint32_t index)
{
    index -= TA_FRAME_INLINE;
    return &state->frame_chunks[index / TA_FRAME_CHUNK][index % TA_FRAME_CHUNK];
}

/* Storage for frames past the inline ones: the rest of the executor's own workspace first, then
 * its allocator; NULL when neither has room. */
static void *ta_executor_take(ta_tinyscript_executor *state, size_t size, size_t align)
{
    uintptr_t at = ((uintptr_t)state->rest_top + align - 1) & ~(uintptr_t)(align - 1);
    if (state->rest_top != NULL && at <= (uintptr_t)state->rest_end && size <= (uintptr_t)state->rest_end - at) {
        state->rest_top = (uint8_t *)at + size;
        return (void *)at;
    }
    return state->allocator.allocate ? state->allocator.allocate(state->allocator.context, size, align) : NULL;
}

/* A block ta_executor_take gave: the allocator's back to it; the workspace's stays the executor's. */
static void ta_executor_give(ta_tinyscript_executor *state, void *block, size_t size)
{
    if ((uint8_t *)block >= state->rest_base && (uint8_t *)block < state->rest_end) return;
    state->allocator.release(state->allocator.context, block, size);
}

/* No room for more frames: past the workspace without an allocator, the guest's stack is full (a
 * RangeError); an allocator that refuses is the host's limit. */
static void ta_executor_short(ta_tinyscript_executor *state)
{
    if (state->allocator.allocate) ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    else ta_language_error(state, TA_ERROR_RANGEERROR, "Maximum call stack size exceeded");
}

ta_frame *ta_grow_frames(ta_tinyscript_executor *state)
{
    uint32_t index = state->frame_count;
    /* A call past the inline frames leaves the value stack room to make the RangeError it throws
     * when the stack is full. */
    bool values = state->hot.value_count <= TA_VALUE_DEPTH - TA_VALUE_HEADROOM;
    uint32_t limit = state->frame_limit ? state->frame_limit : TA_FRAME_DEFAULT_LIMIT;
    uint32_t chunk = (index - TA_FRAME_INLINE) / TA_FRAME_CHUNK;
    if (!values || index >= limit) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Maximum call stack size exceeded");
        return NULL;
    }
    if (chunk >= state->frame_chunk_count) {
        if (chunk == state->frame_chunk_capacity) {
            /* The table of chunks doubles, from eight. */
            uint32_t capacity = chunk ? chunk * 2 : 8;
            ta_frame **table = ta_executor_take(state, capacity * sizeof *table, _Alignof(ta_frame *));
            if (!table) return ta_executor_short(state), NULL;
            for (uint32_t i = 0; i < chunk; ++i) table[i] = state->frame_chunks[i];
            if (chunk) ta_executor_give(state, state->frame_chunks, chunk * sizeof *table);
            state->frame_chunks = table;
            state->frame_chunk_capacity = capacity;
        }
        ta_frame *made = ta_executor_take(state, TA_FRAME_CHUNK * sizeof(ta_frame), _Alignof(ta_frame));
        if (!made) return ta_executor_short(state), NULL;
        state->frame_chunks[state->frame_chunk_count++] = made;
    }
    ++state->frame_count;
    return ta_frame_at(state, index);
}

ta_binary64 *ta_grow_locals(ta_tinyscript_executor *state, uint32_t width)
{
    /* The segment after the current one: the inline segment comes first, then the chunks in order. */
    uint32_t next = 0;
    if (state->local_end != state->local_inline + TA_LOCAL_INLINE)
        while (next < state->local_chunk_count && state->local_chunks[next++] + TA_LOCAL_CHUNK != state->local_end) {}
    if (width > TA_LOCAL_CHUNK) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Maximum call stack size exceeded");
        return NULL;
    }
    if (next == state->local_chunk_count) {
        if (next == state->local_chunk_capacity) {
            uint32_t capacity = next ? next * 2 : 8;
            ta_binary64 **table = ta_executor_take(state, capacity * sizeof *table, _Alignof(ta_binary64 *));
            if (!table) return ta_executor_short(state), NULL;
            for (uint32_t i = 0; i < next; ++i) table[i] = state->local_chunks[i];
            if (next) ta_executor_give(state, state->local_chunks, next * sizeof *table);
            state->local_chunks = table;
            state->local_chunk_capacity = capacity;
        }
        ta_binary64 *made = ta_executor_take(state, TA_LOCAL_CHUNK * sizeof *made, _Alignof(ta_binary64));
        if (!made) return ta_executor_short(state), NULL;
        state->local_chunks[state->local_chunk_count++] = made;
    }
    state->local_top = state->local_chunks[next];
    state->local_end = state->local_top + TA_LOCAL_CHUNK;
    return state->local_top;
}

void ta_release_frames(ta_tinyscript_executor *state)
{
    for (uint32_t i = 0; i < state->local_chunk_count; ++i)
        ta_executor_give(state, state->local_chunks[i], TA_LOCAL_CHUNK * sizeof(ta_binary64));
    if (state->local_chunk_capacity)
        ta_executor_give(state, state->local_chunks, state->local_chunk_capacity * sizeof *state->local_chunks);
    state->local_chunks = NULL;
    state->local_chunk_count = state->local_chunk_capacity = 0;
    for (uint32_t i = 0; i < state->frame_chunk_count; ++i)
        ta_executor_give(state, state->frame_chunks[i], TA_FRAME_CHUNK * sizeof(ta_frame));
    if (state->frame_chunk_capacity)
        ta_executor_give(state, state->frame_chunks, state->frame_chunk_capacity * sizeof *state->frame_chunks);
    state->frame_chunks = NULL;
    state->frame_chunk_count = state->frame_chunk_capacity = 0;
    state->rest_top = state->rest_base;
    if (state->regexp_stack) state->allocator.release(state->allocator.context, state->regexp_stack, state->regexp_stack_words * sizeof *state->regexp_stack);
    state->regexp_stack = NULL;
    state->regexp_stack_words = 0;
}

/* A call of the plain dispatch whose callee is a non-hooked TA_NATIVE: invokes ta_call_native
 * directly on the dispatch's operand window, skipping both the dispatch frame and the native
 * trampoline frame. Sets *handled when it ran the call (returning ta_call_native's status). */
static bool ta_dispatch_native(ta_tinyscript_executor *state, uint32_t callee, bool *handled)
{
    const ta_tinyscript_module *module = state->module;
    if (!module->plain_native_dispatch) return true;
    uint32_t width = module->functions[callee].type->count, arity = width - 3;
    if (state->hot.value_count < width) return true;
    ta_binary64 function = state->hot.values[state->hot.value_count - width + 1];
    if (ta_tag_kind(function.bits) != TA_NATIVE) return true;
    uint32_t id = (uint32_t)function.bits;
    if (id == 0 || id >= TA_NATIVE_COUNT) return true;
    for (uint8_t i = 0; i < module->dispatch_hook_count; ++i)
        if (module->dispatch_hook_natives[i] == id) return true;
    *handled = true;
    return ta_call_native(state, (ta_native_frame){arity, true, false, false});
}

/* A call of the plain dispatch (ta_plain_dispatch) whose callee is a guest function: the operands
 * rearranged as the dispatch passes them (receiver, arguments, callee, undefined, count) and callee
 * set to the function its indirect call would start, so no frame is made for the dispatch. False,
 * with the operands untouched, for any other callee: the dispatch runs and decides. */
static bool ta_dispatch_direct(ta_tinyscript_executor *state, uint32_t *callee)
{
    const ta_tinyscript_module *module = state->module;
    const ta_instruction *call = module->plain_dispatch;
    uint32_t width = module->functions[*callee].type->count, arity = width - 3;
    if (state->hot.value_count < width || state->hot.value_count == TA_VALUE_DEPTH) return false;
    ta_binary64 *window = state->hot.values + state->hot.value_count - width;
    ta_binary64 function = window[1];
    if (ta_tag_kind(function.bits) != TA_FUNCTION) return false;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(function));
    const ta_funcref_table *table = &module->tables[call->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] == 0) return false;
    uint32_t target = table->slots[slot] - 1;
    const ta_type *actual = module->functions[target].type, *expected = &module->types[call->argument];
    if (target < module->import_count || (actual != expected && (actual->result != expected->result ||
        !ta_equal((ta_bytes){actual->arguments, actual->count}, (ta_bytes){expected->arguments, expected->count}))))
        return false;
    ta_binary64 count = window[arity + 2];
    for (uint32_t k = 1; k <= arity; ++k) window[k] = window[k + 1];
    window[arity + 1] = function;
    window[arity + 2] = ta_pack_value(TA_VOID, 0);
    window[arity + 3] = count;
    ++state->hot.value_count;
    *callee = target;
    return true;
}

bool ta_start_frame(ta_tinyscript_executor *invocation, const ta_prepared_function *function)
{
    if (invocation->hot.value_count < function->type->count) return false;
    ta_frame *frame = ta_push_frame(invocation, function->frame_width);
    if (frame == NULL) return false;
    frame->function = function;
    frame->position = 0;
    frame->generator = 0; /* Beside position: one store clears both. */
    frame->truth_result = false;
    frame->in_bc = false;
    frame->return_mode = TA_RETURN_PLAIN;
    uint32_t base = invocation->hot.value_count -= function->type->count;
    frame->value_base = base;
    ta_binary64 *locals = frame->locals;
    uint32_t param_count = function->type->count;
    for (uint32_t i = 0; i < param_count; ++i) locals[i] = invocation->hot.values[base + i];
    for (uint32_t i = param_count; i < function->root_count; ++i) locals[i].bits = 0;
    if (function->constant_count != 0) {
        ta_binary64 *dst = locals + function->const_base;
        const double *src = function->constants;
        for (uint32_t i = 0; i < function->constant_count; ++i) dst[i].number = src[i];
    }
    return true;
}

/* Prepare the requested export underneath the start frame. Fuel and effect
 * handling work normally during initialization. Its first instruction can
 * run only after the start function has returned successfully. */
bool ta_enter_export(ta_tinyscript_executor *state, const ta_prepared_function *fn)
{
    state->promise_draining = false; /* Jobs a drain left queued stay: they run before the call's own (d-jobs-between-events). */
    if (fn && !ta_start_frame(state, fn)) return false;
    if (state->module->start_function && !state->started) {
        state->started = true;
        state->initializing = state->frame_count + 1;
        return ta_start_frame(state, &state->module->functions[state->module->start_function - 1]);
    }
    if (!fn) state->hot.status = TA_TINYSCRIPT_DONE;
    return true;
}

const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name)
{
    if (!name.data || !name.length) return NULL;
    for (uint32_t i = module->import_count; i < module->function_count; ++i)
        if (ta_equal(module->functions[i].name, name)) return &module->functions[i];
    return NULL;
}

/* Logical page zero occupies the last page of the caller's workspace.
 * Growing toward the heap leaves existing guest bytes in place. Only the
 * table of stable handle IDs, if present, moves below the new pages. */
static uint8_t *ta_linear_address(const ta_tinyscript_executor *state, uint64_t address)
{
    size_t page = (size_t)(address / TA_PAGE_BYTES);
    return state->workspace_end - (page + 1) * TA_PAGE_BYTES + address % TA_PAGE_BYTES;
}

bool ta_grow_memory(ta_tinyscript_executor *state, uint32_t delta)
{
    if (delta > state->module->maximum_pages - state->pages) return false;
    if (delta && state->module->memory_writable) {
        size_t bytes = (size_t)delta * TA_PAGE_BYTES;
        if (!ta_arena_lower_top(&state->hot.managed, bytes)) return false;
        size_t handles = state->hot.object_count * sizeof *state->hot.objects;
        uint8_t *end = (uint8_t *)state->hot.objects;
        ta_copy(end - bytes - handles, end - handles, handles);
        ta_zero(end - bytes, bytes);
        state->hot.objects = (ta_object *)(end - bytes);
    }
    state->pages += delta;
    return true;
}

void ta_linear_copy(ta_tinyscript_executor *state, uint64_t address, ta_bytes data)
{
    while (data.length) {
        size_t n = TA_PAGE_BYTES - (size_t)(address % TA_PAGE_BYTES);
        if (n > data.length) n = data.length;
        ta_copy(ta_linear_address(state, address), data.data, n);
        data.data += n;
        data.length -= n;
        address += n;
    }
}

/* The largest valid branch table is shorter than UINT32_MAX. A negative
 * offset wraps past its end, just like WebAssembly's unsigned table selector. */
static double ta_number_case_index(double value, double lower)
{
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return -1;
    return (int32_t)((uint32_t)(int32_t)value - ta_integer_bits(lower));
}

static bool ta_managed_log(ta_tinyscript_executor *invocation, ta_wire_request *request, ta_buffer *bytes)
{
    const ta_bigint *value = ta_bigint_at(invocation, ta_pop(invocation));
    if (value == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    ta_bigint_encoding encoding = value->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE;
    if (!ta_bigint_encode(value, bytes, encoding)) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    request->argument_count = 1;
    request->argument = (ta_wire_value){
        .kind = value->negative ? TA_WIRE_BIGINT_NEGATIVE : TA_WIRE_BIGINT_POSITIVE,
        .bytes = {bytes->data, bytes->length},
    };
    return true;
}

/* Throws an outcome (its value, whether it carries one, its lane) with tag; thrown is not read. */
static bool ta_unwind(ta_tinyscript_executor *state, uint32_t tag, ta_promise_outcome outcome);

/* Generators (ECMA-262 27.5). A generator's frame lies on the executor's stack while its body runs
 * and in its record while it is suspended. Nothing recurses in C: next, return and throw move the
 * frame back onto the stack and return to the run loop, which runs the body; generator_yield and
 * generator_return move it off and hand the run loop the result for next's caller. The body the
 * embedder calls has no record and runs none of these: its yields park the invocation for the host
 * (ta_effect), which resumes it with a number. */

ta_generator_record *ta_generator_at(ta_tinyscript_executor *state, double handle)
{
    const ta_object *object = ta_object_at(state, handle, TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_GENERATOR ?
        (ta_generator_record *)object->value.ordinary.record : NULL;
}

/* Leaves the running generator's frame, its result pushed for the caller as a return pushes it. */
static bool ta_generator_leave(ta_tinyscript_executor *state, ta_binary64 result)
{
    const ta_frame *frame = ta_pop_frame(state);
    state->hot.value_count = frame->value_base;
    if (!ta_push_slot(state, result)) return false;
    return !frame->truth_result || ta_boolean_result(state);
}

/* The running frame, and its values above the operands already taken, into the generator's record.
 * A register frame's temporaries are its operand stack: they go with its locals. */
static bool ta_generator_save(ta_tinyscript_executor *state, double handle)
{
    const ta_frame *frame = ta_frame_top(state);
    const ta_prepared_function *fn = frame->function;
    uint32_t locals = fn->bc_direct ? fn->root_count : fn->local_count, values = state->hot.value_count - frame->value_base;
    ta_generator_record *generator = ta_generator_at(state, handle);
    ta_generator_frame *saved = generator->frame;
    if (!saved || saved->capacity < locals + values) {
        int32_t linked = saved ? saved->linked : 0;
        saved = ta_allocate(&state->hot.managed, sizeof *saved + (locals + values) * sizeof *saved->slots,
                            _Alignof(ta_generator_frame));
        if (!saved) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        saved->capacity = locals + values;
        saved->linked = linked;
        generator->frame = saved;
    }
    saved->function = (uint32_t)(fn - state->module->functions);
    saved->position = frame->position;
    saved->local_count = locals;
    saved->value_count = values;
    ta_copy(saved->slots, frame->locals, locals * sizeof *saved->slots);
    ta_copy(saved->slots + locals, state->hot.values + frame->value_base, values * sizeof *saved->slots);
    return true;
}

/* generator_start(callee): after the parameters are bound, the call returns the generator object
 * (27.5.3.1, 15.5.2); its first next resumes here with the object's handle as this call's result. */
static bool ta_generator_start(ta_tinyscript_executor *state)
{
    ta_binary64 callee = ta_pop_slot(state);
    if (ta_tag_kind(callee.bits) != TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 prototype;
    if (!ta_generator_prototype(state, callee, &prototype)) return false;
    ta_generator_record *generator = ta_allocate(&state->hot.managed, sizeof *generator, _Alignof(ta_generator_record));
    if (!generator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *generator = (ta_generator_record){.ordinary.prototype = prototype, .state = TA_GENERATOR_SUSPENDED_START};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &generator->ordinary, .brand = TA_BRAND_GENERATOR}})) return false;
    double handle = ta_pop(state);
    if (ta_function_info(state, callee).callable_kind == TA_JS_ASYNC_GENERATOR) {
        /* An async generator's state and 1-slot fast request queue (27.6.3). */
        ta_async_generator_state *ag = ta_allocate(&state->hot.managed, sizeof *ag, _Alignof(ta_async_generator_state));
        if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *ag = (ta_async_generator_state){.head_value = ta_pack_value(TA_VOID, 0), .head_promise = ta_pack_value(TA_VOID, 0),
            .inner = ta_pack_value(TA_VOID, 0)};
        ta_generator_at(state, handle)->async_state = ag;
    }
    if (!ta_generator_save(state, handle)) return false;
    /* Compiled at run time: the frame's function is its image's, which the closure keeps. */
    if (state->module->linked) ta_generator_at(state, handle)->frame->linked = (int32_t)ta_unpack_scalar(callee);
    return ta_generator_leave(state, ta_pack_value(TA_RECORD, handle));
}

/* async_start(callee): an async function's call (27.7.5.1). Its frame becomes a generator's, the
 * native async driver (ta_promise_async) takes the frame's place and steps it, and the call's result
 * is the promise the driver returns. The generator never reaches guest code, so it has no prototype. */
static bool ta_async_start(ta_tinyscript_executor *state)
{
    ta_binary64 callee = ta_pop_slot(state);
    ta_generator_record *generator = ta_allocate(&state->hot.managed, sizeof *generator, _Alignof(ta_generator_record));
    if (!generator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *generator = (ta_generator_record){.ordinary.prototype = ta_pack_value(TA_NULL, 0), .state = TA_GENERATOR_SUSPENDED_START};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &generator->ordinary, .brand = TA_BRAND_GENERATOR}})) return false;
    double handle = ta_pop(state);
    if (!ta_generator_save(state, handle)) return false;
    if (state->module->linked) ta_generator_at(state, handle)->frame->linked = (int32_t)ta_unpack_scalar(callee); /* As generator_start's. */
    const ta_frame *frame = ta_pop_frame(state);
    state->hot.value_count = frame->value_base;
    return ta_promise_async(state, ta_pack_value(TA_RECORD, handle), frame->truth_result);
}

/* The generator whose body runs in the top frame, from its handle operand. */
static ta_generator_record *ta_running_generator(ta_tinyscript_executor *state, double handle)
{
    ta_generator_record *generator = ta_generator_at(state, handle);
    if (generator && ta_frame_top(state)->generator == (uint32_t)(int32_t)handle) return generator;
    ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return NULL;
}

/* generator_yield(generator, value) -> the value next sent; resume_kind says how it resumed. */
static bool ta_generator_yield(ta_tinyscript_executor *state)
{
    ta_binary64 value = ta_pop_slot(state);
    double handle = ta_pop(state);
    uint8_t mode = ta_frame_top(state)->return_mode;
    ta_generator_record *generator = ta_running_generator(state, handle);
    if (!generator || !ta_generator_save(state, handle)) return false;
    generator = ta_generator_at(state, handle);
    generator->state = TA_GENERATOR_SUSPENDED_YIELD;
    generator->flags &= (uint8_t)~TA_GEN_DELEGATED;
    if (mode == TA_RETURN_GENERATOR_STEP || mode == TA_RETURN_GENERATOR_VALUE) return ta_generator_leave(state, value);
    if (!ta_iteration_result(state, value, false)) return false;
    return ta_generator_leave(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* generator_delegate(generator, result): yield* gives next's caller the inner iterator's result
 * object itself (27.5.3.7 with an IteratorResult; 15.5.5 yield*). */
static bool ta_generator_delegate(ta_tinyscript_executor *state)
{
    ta_binary64 result = ta_pop_slot(state);
    double handle = ta_pop(state);
    uint8_t mode = ta_frame_top(state)->return_mode;
    if (!ta_running_generator(state, handle) || !ta_generator_save(state, handle)) return false;
    ta_generator_record *generator = ta_generator_at(state, handle);
    generator->state = TA_GENERATOR_SUSPENDED_YIELD;
    generator->flags |= TA_GEN_DELEGATED;
    if (mode == TA_RETURN_GENERATOR_VALUE) {
        const ta_frame *frame = ta_pop_frame(state);
        state->hot.value_count = frame->value_base;
        return ta_push_slot(state, result) && ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_VALUE)) &&
            ta_vm_property_on(state, TA_INTRINSIC_PROPERTY_READ, NULL);
    }
    return ta_generator_leave(state, result);
}

/* generator_return(generator, value): the body completes with value (27.5.3.2). */
static bool ta_generator_return(ta_tinyscript_executor *state)
{
    ta_binary64 value = ta_pop_slot(state);
    double handle = ta_pop(state);
    uint8_t mode = ta_frame_top(state)->return_mode;
    ta_generator_record *generator = ta_running_generator(state, handle);
    if (!generator) return false;
    generator->state = TA_GENERATOR_COMPLETED;
    generator->flags &= (uint8_t)~TA_GEN_DELEGATED;
    generator->frame = NULL;
    if (mode == TA_RETURN_GENERATOR_STEP) return ta_generator_leave(state, value);
    if (mode == TA_RETURN_GENERATOR_VALUE) return ta_generator_leave(state, (ta_binary64){.bits = ta_tag_prefix(0)});
    if (!ta_iteration_result(state, value, true)) return false;
    return ta_generator_leave(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

bool ta_generator_resume(ta_tinyscript_executor *state, const ta_generator_call *call)
{
    double handle = ta_tag_kind(call->receiver.bits) == TA_RECORD ? ta_unpack_scalar(call->receiver) : 0;
    ta_generator_record *generator = handle != 0 ? ta_generator_at(state, handle) : NULL;
    if (!generator) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not a generator");
    if (generator->state == TA_GENERATOR_EXECUTING) {
        /* A body an exception left is complete (27.5.3.3); one still on the stack runs. */
        if (generator->depth < state->frame_count && ta_frame_at(state, generator->depth)->generator == (uint32_t)(int32_t)handle) {
            if (call->return_mode == TA_RETURN_GENERATOR_VALUE) generator->flags |= TA_GEN_THREW;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Generator is already running");
        }
        generator->state = TA_GENERATOR_COMPLETED;
    }
    if (generator->state == TA_GENERATOR_SUSPENDED_START && call->method != TA_NATIVE_GENERATOR_NEXT)
        generator->state = TA_GENERATOR_COMPLETED;
    if (generator->state == TA_GENERATOR_COMPLETED) {
        generator->frame = NULL;
        generator->flags &= (uint8_t)~TA_GEN_DELEGATED;
        if (call->method == TA_NATIVE_GENERATOR_THROW)
            return ta_throw_value(state, call->value);
        ta_binary64 value = call->method == TA_NATIVE_GENERATOR_RETURN ? call->value : ta_pack_value(TA_VOID, 0);
        if (call->return_mode == TA_RETURN_GENERATOR_STEP) return ta_push_slot(state, value);
        if (call->return_mode == TA_RETURN_GENERATOR_VALUE) return ta_push_slot(state, (ta_binary64){.bits = ta_tag_prefix(0)});
        if (!ta_iteration_result(state, value, true) || !ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)))) return false;
        return !call->truth_result || ta_boolean_result(state);
    }
    const ta_generator_frame *saved = generator->frame;
    /* Its function's module: the program's, or the image its closure holds; run behind a bridge, which
     * gives the caller's module back, when it is not the running one. */
    const ta_tinyscript_module *module = state->module;
    bool bridged = false;
    if (__builtin_expect(saved->linked != 0 || module->linked, 0)) {
        module = saved->linked ? ta_linked_closure_module(state, ta_pack_value(TA_FUNCTION, saved->linked)) : ta_linked_program(module);
        if (module == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        bridged = module != state->module;
        if (bridged && !ta_linked_bridge(state, call->truth_result)) return false;
    }
    const ta_prepared_function *fn = &module->functions[saved->function];
    if (saved->value_count + 1u > TA_VALUE_DEPTH - state->hot.value_count)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_frame *frame = ta_push_frame(state, fn->frame_width);
    if (frame == NULL) return false;
    state->module = module;
    frame->function = fn;
    frame->position = saved->position;
    frame->value_base = state->hot.value_count;
    frame->truth_result = call->truth_result && !bridged;
    frame->in_bc = false;
    frame->return_mode = call->return_mode;
    frame->generator = (uint32_t)(int32_t)handle;
    ta_copy(frame->locals, saved->slots, saved->local_count * sizeof *saved->slots);
    for (uint32_t i = saved->local_count; i < fn->root_count; ++i) frame->locals[i].bits = 0;
    if (fn->constant_count != 0)
        ta_copy(frame->locals + fn->const_base, fn->constants, fn->constant_count * sizeof(double));
    ta_copy(state->hot.values + state->hot.value_count, saved->slots + saved->local_count, saved->value_count * sizeof *saved->slots);
    state->hot.value_count += saved->value_count;
    bool start = generator->state == TA_GENERATOR_SUSPENDED_START;
    generator->state = TA_GENERATOR_EXECUTING;
    generator->depth = (uint16_t)(state->frame_count - 1);
    generator->frame->local_count = generator->frame->value_count = 0; /* Nothing for the collector to keep. */
    if (start) return ta_push(state, handle);
    state->resume_kind = call->method == TA_NATIVE_GENERATOR_NEXT ? TA_TINYSCRIPT_NEXT :
        call->method == TA_NATIVE_GENERATOR_RETURN ? TA_TINYSCRIPT_RETURN : TA_TINYSCRIPT_THROW;
    return ta_push_slot(state, call->value);
}

static bool ta_host_request(ta_tinyscript_executor *state)
{
    ta_binary64 args = state->hot.values[--state->hot.value_count];
    ta_binary64 method = state->hot.values[--state->hot.value_count];
    ta_string_view name;
    if (ta_tag_kind(method.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(method), &name) ||
        !name.units.length || ta_tag_kind(args.bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request requires a method name and an argument array");
    if (state->next_request == UINT64_MAX || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, state->protocol == 2 ? TA_WIRE_REQUEST : TA_HOST_PROTOCOL_VERSION,
                                            state->next_request});
    ta_tinyscript_status status = ta_cbor_write_text(&writer, name.units);
    if (status == TA_TINYSCRIPT_OK) status = ta_export_cbor(state, (ta_cbor_export){args, state->host_scratch}, &packet);
    if (status == TA_TINYSCRIPT_UNSUPPORTED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request contains a value outside the CBOR data model");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    state->pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->effect = (ta_tinyscript_outcome){.request = state->next_request++, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

/* Records an async request's resolving functions under its id (pending_requests). */
static bool ta_pending_add(ta_tinyscript_executor *state, uint64_t id, ta_binary64 settle)
{
    ta_arena *arena = &state->hot.managed;
    if (!state->pending_requests) {
        ta_ordered_table *map = ta_allocate(arena, sizeof *map, _Alignof(ta_ordered_table));
        if (!map) return false;
        *map = (ta_ordered_table){.mapped = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = map})) return false;
        state->pending_requests = (uint32_t)ta_pop(state);
    }
    ta_map_pair pair = {.key = ta_index_key((double)id), .value = settle.bits};
    return ta_map_put(ta_handle_slot(state, state->pending_requests)->value.table, &pair, arena);
}

/* requestAsync's [1, id, method, args] and notify's [4, method, args] (host protocol version 2): the
 * run pauses on NOTIFY with the frame, the call's result, undefined, already on the stack. An async
 * request's promise is settled by a later reply with its id (ta_tinyscript_reply). */
static __attribute__((noinline, cold)) bool ta_host_send(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    bool async = intrinsic == TA_INTRINSIC_HOST_REQUEST_ASYNC;
    ta_binary64 settle = async ? state->hot.values[--state->hot.value_count] : ta_pack_value(TA_VOID, 0);
    ta_binary64 args = state->hot.values[--state->hot.value_count];
    ta_binary64 method = state->hot.values[--state->hot.value_count];
    ta_string_view name;
    if (ta_tag_kind(method.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(method), &name) ||
        !name.units.length || ta_tag_kind(args.bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request requires a method name and an argument array");
    if (state->protocol != 2)
        return ta_unsupported(state, async ? "requestAsync needs host protocol version 2" : "notify needs host protocol version 2");
    /* An id past 2^32 - 1 has no key in the pending table. */
    if ((async && state->next_request > UINT32_MAX) || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t id = async ? state->next_request : 0;
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, &(ta_wire_head){async ? 4 : 3, async ? TA_WIRE_ASYNC_REQUEST : TA_WIRE_NOTIFICATION, id});
    ta_tinyscript_status status = ta_cbor_write_text(&writer, name.units);
    if (status == TA_TINYSCRIPT_OK) status = ta_export_cbor(state, (ta_cbor_export){args, state->host_scratch}, &packet);
    if (status == TA_TINYSCRIPT_UNSUPPORTED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request contains a value outside the CBOR data model");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    if (async && !ta_pending_add(state, id, settle)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (async) ++state->next_request;
    state->effect = (ta_tinyscript_outcome){.request = id, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_NOTIFY);
}

__attribute__((noinline, cold)) bool ta_unsupported(ta_tinyscript_executor *state, const char *reason)
{
    state->effect.message = ta_text(reason);
    return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
}

/* A use of a planned global the program has not defined (d-planned-globals):
 * unsupported, with the feature's name as the outcome's reason (d-unsupported-reason). */
static __attribute__((noinline, cold)) bool ta_refuse_planned_global(ta_tinyscript_executor *state)
{
    uint32_t index = (uint32_t)(int32_t)ta_pop(state);
    if (index == TA_PLANNED_DIRECT_EVAL) return ta_unsupported(state, "direct eval at a module's top level, or in code compiled at run time");
    if (index >= sizeof ta_planned_globals / sizeof ta_planned_globals[0])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_unsupported(state, ta_planned_globals[index]);
}

bool ta_effect(ta_tinyscript_executor *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_LOG_VALUE) {
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        uint8_t kind = ta_tag_kind(value.bits);
        /* A number but -0 goes as a number; a string as it is; anything else as util.inspect
         * formats it (d-console-inspect): 1n, -0, [ 1, 2 ], { a: 1 }. */
        if (kind == TA_NUMBER && !(value.number == 0 && 1 / value.number < 0)) {
            intrinsic = TA_INTRINSIC_LOG_NUMBER;
            if (!ta_push(invocation, ta_unpack_scalar(value))) return false;
        } else {
            if (!(kind == TA_STRING ? ta_value_string(invocation, value) : ta_console_inspect(invocation, value))) return false;
            intrinsic = TA_INTRINSIC_STRING_LOG;
        }
    }
    if (invocation->next_request == UINT64_MAX) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    uint64_t request_id = invocation->next_request++;
    bool tagged_yield = intrinsic == TA_INTRINSIC_YIELD_VALUE || intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE;
    if (tagged_yield || intrinsic == TA_INTRINSIC_YIELD_NUMBER || intrinsic == TA_INTRINSIC_YIELD_GUARDED) {
        invocation->pending_intrinsic = intrinsic;
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        invocation->result_bits = value.bits;
        invocation->effect = (ta_tinyscript_outcome){
            .number = tagged_yield && ta_tag_kind(value.bits) != TA_NUMBER ? 0 : value.number, .has_result = 1, .request = request_id,
        };
        invocation->hot.status = TA_TINYSCRIPT_SUSPENDED;
        return false;
    }
    ta_wire_request request = {.id = request_id, .method = ta_text(ta_intrinsics[intrinsic].method)};
    const ta_wire_join *join = NULL;
    uint8_t magnitude[TA_BIGINT_BYTES];
    ta_string_view view = {0};
    if (intrinsic == TA_INTRINSIC_STRING_LOG) {
        if (!ta_string_view_at(invocation, ta_pop(invocation), &view)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        request.argument_count = 1;
    } else if (intrinsic == TA_INTRINSIC_BIGINT_LOG) {
        ta_buffer bytes = {magnitude, sizeof magnitude, 0};
        if (!ta_managed_log(invocation, &request, &bytes)) return false;
    } else if (intrinsic == TA_INTRINSIC_LOG_NUMBER) {
        request.argument_count = 1;
        request.argument = (ta_wire_value){.kind = TA_WIRE_NUMBER, .number = ta_pop(invocation)};
    } else if (ta_intrinsics[intrinsic].type == TA_INTRINSIC_BYTES_TO_VOID) {
        double count = ta_pop(invocation);
        double offset = ta_pop(invocation);
        ta_bytes data = invocation->module->data;
        if (offset < 0 || count < 0 || offset > (double)data.length || count > (double)data.length - offset) {
            invocation->hot.status = TA_TINYSCRIPT_TRAP;
            return false;
        }
        request.argument_count = 1;
        request.argument = (ta_wire_value){
            .kind = TA_WIRE_BYTES,
            .bytes = {offset == 0 ? data.data : data.data + (size_t)offset, (size_t)count},
        };
        if (intrinsic == TA_INTRINSIC_LOG_ARGUMENTS) join = &invocation->cli_arguments;
    } else if (intrinsic == TA_INTRINSIC_NAMESPACE_NEW) {
        /* Not an effect: the run loop's chain ends here, and past the yields it costs them nothing. */
        --invocation->next_request;
        return ta_module_namespace_new(invocation);
    } else if (intrinsic == TA_INTRINSIC_PLANNED_GLOBAL) {
        --invocation->next_request; /* Off the path of every other effect: a refusal takes no request. */
        return ta_refuse_planned_global(invocation);
    } else if (intrinsic - TA_INTRINSIC_GENERATOR_START <= TA_INTRINSIC_GENERATOR_RETURN - TA_INTRINSIC_GENERATOR_START ||
               intrinsic == TA_INTRINSIC_GENERATOR_DELEGATE) {
        /* No effect either: a generator object's frame switch, kept off every other intrinsic's path
         * (yield*'s delegate came after the module namespace's id, so it is tested on its own). */
        --invocation->next_request;
        return intrinsic == TA_INTRINSIC_GENERATOR_START ? ta_generator_start(invocation) :
            intrinsic == TA_INTRINSIC_GENERATOR_YIELD ? ta_generator_yield(invocation) :
            intrinsic == TA_INTRINSIC_GENERATOR_RETURN ? ta_generator_return(invocation) : ta_generator_delegate(invocation);
    } else if (intrinsic - TA_INTRINSIC_PROMISE_OPERATION <= TA_INTRINSIC_LIBRARY_VISIT - TA_INTRINSIC_PROMISE_OPERATION) {
        --invocation->next_request;
        return intrinsic == TA_INTRINSIC_PROMISE_OPERATION ? ta_promise_operation(invocation) :
            intrinsic == TA_INTRINSIC_ASYNC_START ? ta_async_start(invocation) : ta_linked_intrinsic(invocation, intrinsic);
    } else if (intrinsic - TA_INTRINSIC_STATIC_ORIGINAL <= TA_INTRINSIC_JSON_STRINGIFY_THREE - TA_INTRINSIC_STATIC_ORIGINAL) {
        /* No effects: a guarded static's test, the library's JSON calls and a program's JSON calls written
         * with more than one argument (d-patched-builtins), off every other intrinsic's path. */
        --invocation->next_request;
        if (intrinsic == TA_INTRINSIC_STATIC_ORIGINAL) return ta_static_original(invocation);
        if (intrinsic >= TA_INTRINSIC_JSON_PARSE_TWO) return ta_json_call(invocation, (uint8_t)intrinsic);
        return intrinsic == TA_INTRINSIC_JSON_PARSE_LIBRARY ? ta_parse_json(invocation) : ta_stringify_json(invocation);
    } else if (intrinsic == TA_INTRINSIC_HOST_REQUEST_ASYNC || intrinsic == TA_INTRINSIC_HOST_NOTIFY) {
        /* Version 2's async requests and notifications, past every yield's path; they take their ids. */
        --invocation->next_request;
        return ta_host_send(invocation, intrinsic);
    }
    /* Version 2 sends console.write as a notification, which takes no request id and no reply, and
     * clock.now and random.next as requests. */
    bool notification = false;
    if (invocation->protocol == 2) {
        notification = ta_intrinsics[intrinsic].type != TA_INTRINSIC_VOID_TO_NUMBER;
        request.protocol = 2;
        request.kind = notification ? TA_WIRE_NOTIFICATION : TA_WIRE_REQUEST;
        if (notification) {
            request.id = 0;
            --invocation->next_request;
        }
    }
    /* The message is written in the heap's gap; past it, in a block from the overflow path, which a
     * packed session's heap always needs (d-heap-sizing-small). */
    ta_arena *heap = &invocation->hot.managed;
    ta_buffer room = {heap->data + heap->used, heap->capacity - heap->used, 0}, message;
    for (;;) {
        message = room;
        bool written = true;
        if (intrinsic == TA_INTRINSIC_STRING_LOG) {
            written = ta_string_utf8(view.units, &message);
            request.argument = (ta_wire_value){.kind = TA_WIRE_BYTES, .bytes = {message.data, message.length}};
            message.data += message.length;
            message.capacity -= message.length;
            message.length = 0;
        }
        if (written && ta_wire_write_request(&message, &request, join)) break;
        if (!ta_heap_room_grow(heap, &room)) {
            invocation->hot.status = TA_TINYSCRIPT_LIMIT;
            return false;
        }
    }
    invocation->pending_intrinsic = intrinsic;
    invocation->effect = (ta_tinyscript_outcome){
        .message = {message.data, message.length}, .request = request.id,
    };
    invocation->hot.status = notification ? TA_TINYSCRIPT_NOTIFY : TA_TINYSCRIPT_EFFECT;
    return false;
}

/* The run goes on past a notification or an async request's frame (host protocol version 2): the
 * call that paused it returns what a reply would have left, undefined and its truth test. */
static __attribute__((noinline, cold)) bool ta_notified(ta_tinyscript_executor *invocation)
{
    invocation->effect = (ta_tinyscript_outcome){0};
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    if (invocation->effect_undefined_result) {
        invocation->effect_undefined_result = false;
        if (!ta_push_slot(invocation, ta_pack_value(TA_VOID, 0))) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    }
    if (invocation->effect_truth_result) {
        invocation->effect_truth_result = false;
        if (!ta_boolean_result(invocation)) return false;
    }
    return true;
}

bool ta_leave_frame(ta_tinyscript_executor *invocation)
{
    const ta_frame *frame = ta_pop_frame(invocation);
    bool has_result = frame->function->type->result != TA_VOID;
    ta_binary64 value = has_result ? invocation->hot.values[--invocation->hot.value_count] : (ta_binary64){0};
    invocation->hot.value_count = frame->value_base;
    if (frame->return_mode) {
        /* A Proxy trap's frame finishes out of line: it never returns to the host or to a truth test. */
        if (__builtin_expect(frame->return_mode > TA_RETURN_SAVED, 0)) return ta_trap_return(invocation, frame->return_mode, value);
        value = invocation->hot.values[--invocation->hot.value_count];
    }
    if (invocation->frame_count + 1 == invocation->initializing) invocation->initializing = 0;
    if (invocation->frame_count == 0) {
        if (__builtin_expect(invocation->promise_jobs || invocation->promise_draining, 0)) {
            ta_promise_outcome outcome = {value, has_result, false, invocation->result_type};
            if (!invocation->promise_draining) return ta_promise_drain(invocation, &outcome);
            ta_promise_drained(invocation, &outcome);
            if (outcome.thrown) return ta_unwind(invocation, 0, outcome);
            value = outcome.value;
            has_result = outcome.has_result;
            invocation->result_type = outcome.lane;
        }
        invocation->result_bits = value.bits;
        if (has_result && invocation->result_type == TA_DYNAMIC && ta_tag_kind(value.bits) == TA_NUMBER)
            invocation->result_type = TA_NUMBER;
        invocation->effect = (ta_tinyscript_outcome){.has_result = has_result,
            .number = invocation->result_type == TA_F32 ? ta_promote_f32((uint32_t)value.bits) :
                (invocation->result_type == TA_I64 || invocation->result_type == TA_DYNAMIC) ? 0 : value.number};
        invocation->hot.status = TA_TINYSCRIPT_DONE;
        return false;
    }
    if (!has_result || !frame->truth_result) return !has_result || ta_push_slot(invocation, value);
    return ta_push_slot(invocation, value) && ta_boolean_result(invocation);
}

double ta_extremum(uint8_t opcode, double left, double right)
{
    if (left != left || right != right) return ta_binary64_nan();
    if (left == right) {
        ta_binary64 a = {.number = left}, b = {.number = right};
        a.bits = opcode == TA_OP_F64_MIN ? a.bits | b.bits : a.bits & b.bits;
        return a.number;
    }
    return (opcode == TA_OP_F64_MIN ? left < right : left > right) ? left : right;
}

static double ta_arithmetic(uint8_t opcode, double left, double right)
{
    switch (opcode) {
        case TA_OP_I32_EQ: return left == right;
        case TA_OP_F64_ADD: return left + right;
        case TA_OP_F64_SUB: return left - right;
        case TA_OP_F64_MUL: return left * right;
        case TA_OP_F64_DIV: return left / right;
        case TA_OP_F64_EQ: return left == right;
        case TA_OP_F64_NE: return left != right;
        case TA_OP_F64_LT: return left < right;
        case TA_OP_F64_LE: return left <= right;
        case TA_OP_F64_GT: return left > right;
        default: return left >= right;
    }
}


double ta_integer_value(uint32_t bits)
{
    int32_t number;
    ta_copy(&number, &bits, sizeof bits);
    return (double)number;
}

static bool ta_truncate_integer(ta_tinyscript_executor *state, uint8_t opcode)
{
    ta_binary64 *top = &state->hot.values[state->hot.value_count - 1];
    double value = ta_round_integral(TA_OP_F64_TRUNC, top->number);
    bool wide = opcode == TA_OP_I64_TRUNC_F64_S || opcode == TA_OP_I64_TRUNC_F64_U;
    bool signed_lane = opcode == TA_OP_I32_TRUNC_F64_S || opcode == TA_OP_I64_TRUNC_F64_S;
    double upper = wide ? 0x1p64 : 0x1p32;
    if (signed_lane) upper *= 0.5;
    if (!(value >= (signed_lane ? -upper : 0) && value < upper)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint64_t bits = value < 0 ? UINT64_C(0) - (uint64_t)(-value) : (uint64_t)value;
    if (wide) top->bits = bits;
    else top->number = ta_integer_value((uint32_t)bits);
    return true;
}

static uint8_t ta_image_byte(const ta_tinyscript_executor *state, uint64_t address)
{
    const ta_tinyscript_module *module = state->module;
    if (address < module->data.length) return module->data.data[address];
    if (module->input_memory && address >= TA_INPUT_ADDRESS &&
        address < TA_INPUT_ADDRESS + 4 + state->input.length) {
        address -= TA_INPUT_ADDRESS;
        if (address < 4) return (uint8_t)((uint32_t)state->input.length >> (unsigned)(8 * address));
        return state->input.data[address - 4];
    }
    for (uint32_t i = module->data.length ? 0 : module->segment_count; i; --i) {
        const ta_data_segment *segment = &module->segments[i - 1];
        if (address >= segment->offset && address - segment->offset < segment->bytes.length)
            return segment->bytes.data[address - segment->offset];
    }
    return 0;
}

static uint64_t ta_extend_sign(uint64_t value, unsigned width);

static bool ta_access_memory(ta_tinyscript_executor *state, const ta_instruction *operation)
{
    unsigned index = operation->opcode - TA_OP_I32_LOAD;
    unsigned width = 1u << ta_memory_ops[index].align;
    bool store = operation->opcode >= TA_OP_I32_STORE;
    ta_binary64 value = {0};
    if (store) value = state->hot.values[--state->hot.value_count];
    uint64_t address = (uint64_t)ta_integer_bits(ta_pop(state)) + operation->argument;
    if (address + width > (uint64_t)state->pages * TA_PAGE_BYTES)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool word = ta_memory_ops[index].lane == TA_BOOLEAN;
    if (store) {
        uint64_t bits = word ? ta_integer_bits(value.number) : value.bits;
        for (unsigned i = 0; i < width; ++i)
            *ta_linear_address(state, address + i) = (uint8_t)(bits >> (8 * i));
        return true;
    }
    for (unsigned i = 0; i < width; ++i) {
        uint8_t byte = state->module->memory_writable ? *ta_linear_address(state, address + i) :
            ta_image_byte(state, address + i);
        value.bits |= (uint64_t)byte << (8 * i);
    }
    if (ta_memory_ops[index].sign_extend) value.bits = ta_extend_sign(value.bits, width * 8);
    if (word) value.number = ta_integer_value((uint32_t)value.bits);
    return ta_push_slot(state, value);
}

static bool ta_integer_comparison(uint8_t opcode, int32_t left, int32_t right)
{
    switch (opcode) {
        case TA_OP_I32_EQ: return left == right;
        case TA_OP_I32_NE: return left != right;
        case TA_OP_I32_LT_S: return left < right;
        case TA_OP_I32_GT_S: return left > right;
        case TA_OP_I32_LE_S: return left <= right;
        default: return left >= right;
    }
}

static bool ta_integer_division(ta_tinyscript_executor *invocation, uint8_t opcode)
{
    double right_value = ta_pop(invocation);
    double *slot = &invocation->hot.values[invocation->hot.value_count - 1].number;
    if (right_value == 0) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (opcode == TA_OP_I32_DIV_U || opcode == TA_OP_I32_REM_U) {
        uint32_t right = ta_integer_bits(right_value);
        uint32_t left = ta_integer_bits(*slot);
        *slot = ta_integer_value(opcode == TA_OP_I32_DIV_U ? left / right : left % right);
        return true;
    }
    int32_t left = (int32_t)*slot;
    int32_t right = (int32_t)right_value;
    if (left == INT32_MIN && right == -1) {
        if (opcode == TA_OP_I32_DIV_S) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        *slot = 0;
    } else {
        *slot = opcode == TA_OP_I32_DIV_S ? left / right : left % right;
    }
    return true;
}

uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right)
{
    uint32_t shift = right & 31u;
    switch (opcode) {
        case TA_OP_I32_ADD: return left + right;
        case TA_OP_I32_SUB: return left - right;
        case TA_OP_I32_MUL: return left * right;
        case TA_OP_I32_LT_U: return left < right;
        case TA_OP_I32_GT_U: return left > right;
        case TA_OP_I32_LE_U: return left <= right;
        case TA_OP_I32_GE_U: return left >= right;
        case TA_OP_I32_AND: return left & right;
        case TA_OP_I32_OR: return left | right;
        case TA_OP_I32_XOR: return left ^ right;
        case TA_OP_I32_SHL: return left << shift;
        case TA_OP_I32_SHR_U: return left >> shift;
        case TA_OP_I32_SHR_S: {
            uint32_t sign = left & UINT32_C(0x80000000);
            uint32_t mask = sign != 0 && shift != 0 ? UINT32_MAX << (32u - shift) : 0;
            return (left >> shift) | mask;
        }
        case TA_OP_I32_ROTL: return (left << shift) | (left >> ((32u - shift) & 31u));
        default: return (left >> shift) | (left << ((32u - shift) & 31u));
    }
}

uint32_t ta_integer_count(uint8_t opcode, uint32_t bits)
{
    uint32_t count = 0;
    if (opcode == TA_OP_I32_POPCNT) {
        while (bits != 0) {
            bits &= bits - 1;
            ++count;
        }
        return count;
    }
    if (bits == 0) return 32;
    if (opcode == TA_OP_I32_CTZ) {
        while ((bits & 1u) == 0) {
            bits >>= 1;
            ++count;
        }
    } else {
        while ((bits & UINT32_C(0x80000000)) == 0) {
            bits <<= 1;
            ++count;
        }
    }
    return count;
}

static uint64_t ta_extend_sign(uint64_t value, unsigned width)
{
    uint64_t sign = UINT64_C(1) << (width - 1);
    return ((value & (sign + sign - 1)) ^ sign) - sign;
}

static bool ta_wide_compare(uint8_t opcode, uint64_t left, uint64_t right)
{
    /* Flipping the sign bit maps signed order to unsigned order. */
    const uint64_t sign = UINT64_C(1) << 63;
    switch (opcode) {
        case TA_OP_I64_EQ: return left == right;
        case TA_OP_I64_NE: return left != right;
        case TA_OP_I64_LT_S: return (left ^ sign) < (right ^ sign);
        case TA_OP_I64_GT_S: return (left ^ sign) > (right ^ sign);
        case TA_OP_I64_LE_S: return (left ^ sign) <= (right ^ sign);
        case TA_OP_I64_GE_S: return (left ^ sign) >= (right ^ sign);
        case TA_OP_I64_LT_U: return left < right;
        case TA_OP_I64_GT_U: return left > right;
        case TA_OP_I64_LE_U: return left <= right;
        default: return left >= right;
    }
}

static uint64_t ta_wide_count(uint8_t opcode, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    if (opcode == TA_OP_I64_POPCNT)
        return ta_integer_count(TA_OP_I32_POPCNT, low) + ta_integer_count(TA_OP_I32_POPCNT, high);
    if (opcode == TA_OP_I64_CTZ)
        return low ? ta_integer_count(TA_OP_I32_CTZ, low) : 32 + ta_integer_count(TA_OP_I32_CTZ, high);
    return high ? ta_integer_count(TA_OP_I32_CLZ, high) : 32 + ta_integer_count(TA_OP_I32_CLZ, low);
}

static bool ta_wide_binary(ta_tinyscript_executor *state, uint8_t opcode)
{
    uint64_t right = state->hot.values[--state->hot.value_count].bits;
    ta_binary64 *slot = &state->hot.values[state->hot.value_count - 1];
    uint64_t left = slot->bits;
    unsigned shift = (unsigned)(right & 63);
    switch (opcode) {
        case TA_OP_I64_ADD: slot->bits = left + right; break;
        case TA_OP_I64_SUB: slot->bits = left - right; break;
        case TA_OP_I64_MUL: slot->bits = left * right; break;
        case TA_OP_I64_DIV_S: case TA_OP_I64_REM_S: {
            uint64_t sign = UINT64_C(1) << 63;
            if (right == 0 || (opcode == TA_OP_I64_DIV_S && left == sign && right == UINT64_MAX))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            uint64_t a = (left & sign) ? 0 - left : left;
            uint64_t b = (right & sign) ? 0 - right : right;
            uint64_t magnitude = opcode == TA_OP_I64_DIV_S ? a / b : a % b;
            uint64_t polarity = opcode == TA_OP_I64_DIV_S ? left ^ right : left;
            slot->bits = (polarity & sign) ? 0 - magnitude : magnitude;
            break;
        }
        case TA_OP_I64_DIV_U: case TA_OP_I64_REM_U:
            if (right == 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            slot->bits = opcode == TA_OP_I64_DIV_U ? left / right : left % right;
            break;
        case TA_OP_I64_AND: slot->bits = left & right; break;
        case TA_OP_I64_OR: slot->bits = left | right; break;
        case TA_OP_I64_XOR: slot->bits = left ^ right; break;
        case TA_OP_I64_SHL: slot->bits = left << shift; break;
        case TA_OP_I64_SHR_S: slot->bits = (left >> 63) ? ~(~left >> shift) : left >> shift; break;
        case TA_OP_I64_SHR_U: slot->bits = left >> shift; break;
        case TA_OP_I64_ROTL: slot->bits = (left << shift) | (left >> ((0u - shift) & 63)); break;
        default: slot->bits = (left >> shift) | (left << ((0u - shift) & 63)); break;
    }
    return true;
}

static void ta_branch(ta_tinyscript_executor *invocation, ta_frame *frame,
                      const ta_instruction *operation)
{
    if (operation->trims_stack) {
        uint32_t base = frame->value_base + operation->block_end;
        if (operation->carries_value) invocation->hot.values[base++] = invocation->hot.values[--invocation->hot.value_count];
        invocation->hot.value_count = base;
    }
    frame->position = operation->target;
}

/* At this boundary all guest operands still live in the frame and value
 * stack. The free gap between payloads and handles provides planner space.
 * A large live set can exhaust this scratch. Defer the next attempt so a
 * nearly full heap can continue executing allocation-free guest code. */
static void ta_collect_under_pressure(ta_tinyscript_executor *state)
{
    if (state->hot.managed.spill) {
        state->pressure = true;
        ta_heap_settle(state);
        state->pressure = false;
        return;
    }
    size_t gap = state->hot.managed.capacity - state->hot.managed.used;
    ta_buffer scratch = {state->hot.managed.data + state->hot.managed.used, gap, 0};
    ta_tinyscript_collection result;
    ta_collect_paused(state, scratch, &result);
    gap = state->hot.managed.capacity - state->hot.managed.used;
    state->collect_below = gap / 2;
}

/* Slower-path binary32 operations use raw lanes. Handle whole instruction
 * families here so the JS binary64 register executor stays independent. */
static bool ta_step_f32(ta_tinyscript_executor *state, const ta_instruction *op)
{
    uint8_t code = op->opcode;
    if (code == TA_OP_F32_CONST) return ta_push_slot(state, (ta_binary64){.bits = op->bits});
    if (code >= TA_OP_F32_EQ && code <= TA_OP_F32_GE) {
        double right = ta_promote_f32((uint32_t)state->hot.values[--state->hot.value_count].bits);
        ta_binary64 *left = &state->hot.values[state->hot.value_count - 1];
        left->number = ta_arithmetic((uint8_t)(TA_OP_F64_EQ + code - TA_OP_F32_EQ), ta_promote_f32((uint32_t)left->bits), right);
        return true;
    }
    if (code >= TA_OP_F32_ADD && code <= TA_OP_F32_COPYSIGN) {
        uint32_t right = (uint32_t)state->hot.values[--state->hot.value_count].bits;
        ta_binary64 *left = &state->hot.values[state->hot.value_count - 1];
        left->bits = ta_f32_binary(code, (uint32_t)left->bits, right);
        return true;
    }
    if (!state->hot.value_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 *top = &state->hot.values[state->hot.value_count - 1];
    if (code >= TA_OP_F32_ABS && code <= TA_OP_F32_SQRT) {
        top->bits = ta_f32_unary(code, (uint32_t)top->bits);
        return true;
    }
    switch (code) {
        case TA_OP_F32_DEMOTE_F64: top->bits = ta_demote_f64(top->number); break;
        case TA_OP_F64_PROMOTE_F32: top->number = ta_promote_f32((uint32_t)top->bits); break;
        case TA_OP_F32_REINTERPRET_I32: top->bits = ta_integer_bits(top->number); break;
        case TA_OP_I32_REINTERPRET_F32: top->number = ta_integer_value((uint32_t)top->bits); break;
        case TA_OP_F32_CONVERT_I32_U: top->bits = ta_integer_f32(ta_integer_bits(top->number), false); break;
        case TA_OP_F32_CONVERT_I32_S: top->bits = ta_demote_f64(top->number); break;
        case TA_OP_F32_CONVERT_I64_S: case TA_OP_F32_CONVERT_I64_U: {
            bool negative = code == TA_OP_F32_CONVERT_I64_S && top->bits >> 63;
            top->bits = ta_integer_f32(negative ? UINT64_C(0) - top->bits : top->bits, negative);
            break;
        }
        case TA_OP_I32_TRUNC_F32_S: case TA_OP_I32_TRUNC_F32_U:
        case TA_OP_I64_TRUNC_F32_S: case TA_OP_I64_TRUNC_F32_U:
            top->number = ta_promote_f32((uint32_t)top->bits);
            return ta_truncate_integer(state, (uint8_t)(code + 2));
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return true;
}

/* Where an error is made, recorded as where it is first thrown (ta_unwind keeps the site of a value
 * thrown again): an uncaught error is reported where it was constructed, as V8 reports its stack's
 * top, the new or the call of its constructor: the top frame, and the ones below it, the first of
 * which with a source position the report takes when the top is a driver's (a construction's). An error a class
 * that extends Error makes (a class constructor among the top frames, between drivers) keeps its
 * throw site. A different value thrown first replaces it. */
void ta_error_site(ta_tinyscript_executor *state, uint64_t bits)
{
    uint32_t depth = state->frame_count;
    if (depth == 0) return;
    for (uint32_t above = 0; above < 3 && above < depth; ++above)
        if (ta_frame_at(state, depth - 1 - above)->function->callable_kind >= TA_JS_CLASS) return;
    const ta_frame *frame = ta_frame_at(state, depth - 1);
    state->thrown.owner = state->current;
    state->thrown.bits = bits;
    state->thrown.function = frame->function;
    state->thrown.instruction = frame->position - 1;
    for (uint32_t index = 0; index < TA_ERROR_SITE_FRAMES; ++index) {
        const ta_frame *below = index + 1 < depth ? ta_frame_at(state, depth - 2 - index) : NULL;
        state->thrown.below[index].function = below ? below->function : NULL;
        state->thrown.below[index].instruction = below ? below->position - 1 : 0;
    }
}

static bool ta_unwind(ta_tinyscript_executor *state, uint32_t tag, ta_promise_outcome outcome)
{
    ta_binary64 payload = outcome.value;
    bool carries = outcome.has_result;
    uint8_t lane = outcome.lane;
    if (state->frame_count && (state->thrown.bits != payload.bits || state->thrown.owner != state->current)) {
        const ta_frame *top = ta_frame_top(state);
        state->thrown.owner = state->current;
        state->thrown.bits = payload.bits;
        state->thrown.function = top->function;
        state->thrown.instruction = top->position - 1;
        state->thrown.below[0].function = NULL;
    }
    for (uint32_t depth = state->frame_count; depth; --depth) {
        ta_frame *frame = ta_frame_at(state, depth - 1);
        const ta_prepared_function *fn = frame->function;
        uint32_t site = frame->position - 1;
        if (fn->bc_direct) {
            /* The register PC's innermost catch, which takes the payload in a register. */
            const ta_bc_handler *caught = NULL;
            for (uint32_t i = 0; i < fn->bc_handler_count && !caught; ++i) {
                const ta_bc_handler *entry = &fn->bc_handlers[i];
                if (entry->tag == tag && entry->start <= site && site < entry->end) caught = entry;
            }
            if (caught) {
                ta_cut_frames(state, depth);
                state->hot.value_count = frame->value_base;
                frame->position = caught->target;
                frame->locals[caught->destination] = carries ? payload : ta_pack_value(TA_VOID, 0);
                return true;
            }
        }
        const ta_handler *best = NULL;
        for (uint32_t i = 0; i < fn->handler_count && !fn->bc_direct; ++i) {
            const ta_handler *entry = &fn->handlers[i];
            if ((entry->tag == tag || entry->tag == TA_NO_TARGET) && entry->opening < site &&
                site < fn->instructions[entry->opening].block_end - 1 &&
                (!best || entry->opening > best->opening)) best = entry;
        }
        if (!best) {
            if (frame->generator && frame->return_mode == TA_RETURN_GENERATOR_VALUE) {
                ta_generator_record *generator = ta_generator_at(state, frame->generator);
                if (generator) generator->flags |= TA_GEN_THREW;
            }
            continue;
        }
        ta_cut_frames(state, depth);
        state->hot.value_count = frame->value_base + best->base;
        frame->position = best->target;
        /* A native driver catches everything, and takes the payload on its stack, where a collection
         * while paused before its resume finds it. */
        if ((best->tag != TA_NO_TARGET || ta_driver_code_at(fn->instructions)) && carries) return ta_push_slot(state, payload);
        return true;
    }
    if (__builtin_expect(state->promise_jobs || state->promise_draining, 0)) {
        if (!state->promise_draining) return ta_promise_drain(state, &(ta_promise_outcome){payload, carries, true, lane});
        state->promise_draining = false; /* The driver itself threw: the queued jobs go with the outcome it kept. */
        if (state->module->linked) state->module = ta_linked_program(state->module); /* A driver compiled at run time threw. */
        state->promise_jobs = state->promise_head = 0;
    }
    ta_clear_frames(state);
    state->hot.value_count = 0;
    /* A thrown Number reaches the embedder as a number, as a returned one does (ta_leave_frame). */
    state->result_type = lane == TA_DYNAMIC && carries && ta_tag_kind(payload.bits) == TA_NUMBER ? TA_NUMBER : lane;
    state->result_bits = payload.bits;
    state->effect = (ta_tinyscript_outcome){.has_result = carries,
        .number = state->result_type == TA_F32 ? ta_promote_f32((uint32_t)payload.bits) :
            state->result_type == TA_NUMBER || state->result_type == TA_BOOLEAN ? payload.number : 0};
    return ta_runtime_error(state, TA_TINYSCRIPT_THROWN);
}

bool ta_throw_value(ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_unwind(state, state->module->exception_tag - 1, (ta_promise_outcome){value, true, true, TA_DYNAMIC});
}

static bool ta_throw_tag(ta_tinyscript_executor *state, uint32_t tag)
{
    const ta_type *type = state->module->tags[tag];
    bool carries = type->count == 1;
    ta_binary64 value = carries ? state->hot.values[state->hot.value_count - 1] : (ta_binary64){0};
    uint8_t lane = state->module->exception_tag == tag + 1 ? TA_DYNAMIC : carries ? type->arguments[0] : TA_VOID;
    return ta_unwind(state, tag, (ta_promise_outcome){value, carries, true, lane});
}

/* A paused native (TA_ERROR_PAUSED) ends the run, its fuel spent; the next run finishes it. A value a
 * native threw (TA_ERROR_THROW_VALUE) is thrown as it is; any other kind is a new error of the kind. */
static inline __attribute__((always_inline)) bool ta_dispatch_error(ta_tinyscript_executor *state, uint64_t *spent, uint64_t fuel)
{
    unsigned kind = state->hot.pending_error;
    if (__builtin_expect(kind == TA_ERROR_PAUSED, 0)) {
        *spent = fuel;
        return false;
    }
    state->hot.pending_error = 0;
    if (__builtin_expect(kind == TA_ERROR_JOB_TAKE, 0))
        return ta_promise_next(state, fuel - *spent >= fuel / TA_PROMISE_RESERVE_SHARE);
    if (__builtin_expect(kind == TA_ERROR_THROW_VALUE, 0)) {
        ta_binary64 thrown = state->hot.values[--state->hot.value_count];
        state->hot.status = TA_TINYSCRIPT_YIELD;
        return ta_throw_value(state, thrown);
    }
    if (!ta_ascii_value(state, ta_text(state->hot.error_message))) return false;
    ta_binary64 message = state->hot.values[--state->hot.value_count];
    if (!ta_push(state, kind) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    ta_binary64 value = ta_pack_value(TA_RECORD, ta_pop(state));
    state->hot.status = TA_TINYSCRIPT_YIELD;
    /* With no declared JS tag a native WASM catch_all may still receive it. */
    return ta_throw_value(state, value);
}

/* Operators enter a guest frame only when an ordinary object needs
 * conversion. Primitive operations keep their original native kernel. */
static bool ta_coercion_required(const ta_tinyscript_executor *state, const ta_prepared_function *import, unsigned intrinsic)
{
    const ta_binary64 *args = state->hot.values + state->hot.value_count - import->coercion_depth;
    unsigned mask = import->coercion_mask;
    if (intrinsic == TA_INTRINSIC_PROPERTY_READ || intrinsic == TA_INTRINSIC_PROPERTY_WRITE ||
        intrinsic == TA_INTRINSIC_PROPERTY_DELETE) {
        uint8_t receiver = ta_tag_kind(args[0].bits);
        if (receiver == TA_NULL || receiver == TA_VOID) return false;
    }
    if (intrinsic == TA_INTRINSIC_VALUE_LOOSE_EQUAL) {
        uint8_t a = ta_tag_kind(args[0].bits), b = ta_tag_kind(args[1].bits);
        if (a == TA_NULL || a == TA_VOID || b == TA_NULL || b == TA_VOID || (ta_object_type(a) && ta_object_type(b)))
            return false;
    }
    return ((mask & 1u) && ta_tag_kind(args[0].bits) == TA_RECORD) ||
           ((mask & 2u) && ta_tag_kind(args[1].bits) == TA_RECORD);
}

typedef struct { uint32_t slot; unsigned intrinsic; } ta_session_operand;

/* A module binding a direct eval's code names (d-eval-module-bindings): the program's global
 * (TA_SESSION_GLOBAL), checked first against its dead zone's flag (TA_SESSION_FLAG, 0 for none). */
static bool ta_session_module_binding(ta_tinyscript_executor *state, const ta_session_operand *operand)
{
    const ta_tinyscript_module *program = ta_linked_program(state->module);
    uint32_t index = operand->slot & TA_SESSION_GLOBAL, flag = (operand->slot & TA_SESSION_FLAG) >> TA_SESSION_FLAG_SHIFT;
    if (index >= program->global_count || flag > program->global_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* A global no code writes keeps its initial value and has no slot (a const's). */
    const ta_global *global = &program->globals[index], *mark = flag ? &program->globals[flag - 1] : NULL;
    if (mark && (mark->slot ? state->globals[mark->slot - 1] : mark->initial).number == 0)
        return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
    if (operand->intrinsic == TA_INTRINSIC_SESSION_READ)
        return ta_push_slot(state, global->slot ? state->globals[global->slot - 1] : global->initial);
    if (!global->slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    state->globals[global->slot - 1] = ta_pop_slot(state);
    return true;
}

/* A session variable of the compile request (d-session-variables): its realm slot; or, with
 * TA_SESSION_MODULE set, a module binding (ta_session_module_binding). */
static bool ta_session_variable(ta_tinyscript_executor *state, unsigned intrinsic)
{
    uint32_t slot = (uint32_t)(int32_t)ta_pop(state);
    if (slot & TA_SESSION_MODULE) return ta_session_module_binding(state, &(ta_session_operand){slot, intrinsic});
    if (slot >= state->slot_count) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Session variable has no realm slot");
    if (intrinsic == TA_INTRINSIC_SESSION_READ) return ta_push_slot(state, state->slots[slot]);
    state->slots[slot] = ta_pop_slot(state);
    return true;
}

/* Dispatches an imported intrinsic by jump table so step mode hits hot operations in one branch. */
bool ta_step_intrinsic(ta_tinyscript_executor *invocation, uint32_t callee)
{
    if (__builtin_expect(invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->collect_below, 0))
        ta_collect_under_pressure(invocation);
    uint32_t intrinsic = invocation->module->imports[callee];
    if (intrinsic == TA_INTRINSIC_SHAPE_LITERAL)
        return ta_construct_literal(invocation, invocation->module->functions[callee].type->count - 1);
    const ta_prepared_function *import = &invocation->module->functions[callee];
    if (__builtin_expect(import->coercion && ta_coercion_required(invocation, import, intrinsic), 0))
        return ta_start_frame(invocation, &invocation->module->functions[import->coercion - 1]) ||
            ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    switch (intrinsic) {
    case TA_INTRINSIC_VALUE_NUMBER: {
        ta_binary64 *slot = &invocation->hot.values[invocation->hot.value_count - 1];
        *slot = ta_pack_value(TA_NUMBER, slot->number);
        return true;
    }
    case TA_INTRINSIC_VALUE_ADD: return ta_value_add(invocation);
    case TA_INTRINSIC_VALUE_ARITHMETIC: return ta_value_arithmetic(invocation);
    case TA_INTRINSIC_VALUE_RELATIONAL: return ta_value_relational(invocation);
    case TA_INTRINSIC_VALUE_TRUTH: case TA_INTRINSIC_VALUE_EQUAL:
        return ta_value_test(invocation, intrinsic);
    case TA_INTRINSIC_VALUE_LOOSE_EQUAL: return ta_loose_equal(invocation);
    case TA_INTRINSIC_VALUE_DEFAULT: {
        ta_binary64 fallback = invocation->hot.values[--invocation->hot.value_count];
        ta_binary64 *value = &invocation->hot.values[invocation->hot.value_count - 1];
        if (value->bits == ta_tag_prefix(TA_VOID) || value->bits == ta_tag_prefix(TA_NULL)) *value = fallback;
        return true;
    }
    case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS: case TA_INTRINSIC_VALUE_TO_BIGINT:
        return ta_value_convert(invocation, intrinsic);
    case TA_INTRINSIC_VALUE_NUMBER_PREDICATE: return ta_value_predicate(invocation);
    case TA_INTRINSIC_VALUE_BIT_NOT: {
        ta_binary64 operand = invocation->hot.values[--invocation->hot.value_count];
        return ta_to_numeric(invocation, &operand) && ta_value_bits(invocation, (ta_operands){operand, operand}, TA_BITWISE_NOT);
    }
    case TA_INTRINSIC_VALUE_NEGATE: return ta_value_negate(invocation);
    case TA_INTRINSIC_VALUE_UPDATE: return ta_value_update(invocation);
    case TA_INTRINSIC_VALUE_TO_STRING: return ta_value_string(invocation, invocation->hot.values[--invocation->hot.value_count]);
    case TA_INTRINSIC_VALUE_TYPEOF: {
        unsigned name = ta_type_name(ta_tag_kind(invocation->hot.values[--invocation->hot.value_count].bits));
        return name == TA_NAME_COUNT ? ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP) :
            ta_push(invocation, TA_NAME_REFERENCE + (int32_t)name);
    }
    case TA_INTRINSIC_PROPERTY_READ: case TA_INTRINSIC_PROPERTY_WRITE: case TA_INTRINSIC_PROPERTY_HAS:
    case TA_INTRINSIC_ARRAY_LOOKUP_METHOD:
        return ta_vm_property_on(invocation, intrinsic, NULL);
    case TA_INTRINSIC_SHAPE_READ: case TA_INTRINSIC_OBJECT_READ_FIELD: case TA_INTRINSIC_VALUE_READ_FIELD: {
        bool hinted = intrinsic == TA_INTRINSIC_SHAPE_READ;
        bool tagged = intrinsic != TA_INTRINSIC_OBJECT_READ_FIELD;
        uint32_t slot = hinted ? (uint32_t)(int32_t)ta_pop(invocation) : 0;
        int32_t name = (int32_t)ta_pop(invocation);
        ta_binary64 receiver = invocation->hot.values[invocation->hot.value_count - 1];
        if (tagged && ta_tag_kind(receiver.bits) != TA_RECORD)
            return ta_push_slot(invocation, ta_pack_value(TA_STRING, name)) && ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_READ, NULL);
        --invocation->hot.value_count;
        uint32_t ref = tagged ? (uint32_t)receiver.bits : (uint32_t)(int32_t)receiver.number;
        ta_field_read read = {.name = name, .object = ref};
        if (hinted) {
            const ta_record *record = ta_record_at(invocation, ref);
            const uint64_t *field = record ? ta_guarded_own_slot(record, slot, name) : NULL;
            if (field) return ta_push_slot(invocation, (ta_binary64){.bits = *field});
        }
        if (!ta_read_field(invocation, &read)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        if (!ta_push_slot(invocation, (ta_binary64){.bits = read.value})) return false;
        if (ta_tag_kind(read.value) != TA_ACCESSOR) return true;
        ta_accessor_call call = {0};
        return ta_get_plan(invocation, ta_pack_value(TA_RECORD, ref), &call) && ta_complete_access(invocation, &call);
    }
    case TA_INTRINSIC_SHAPE_WRITE: {
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        uint32_t slot = (uint32_t)(int32_t)ta_pop(invocation);
        int32_t name = (int32_t)ta_pop(invocation);
        ta_binary64 receiver = invocation->hot.values[invocation->hot.value_count - 1];
        if (ta_tag_kind(receiver.bits) == TA_RECORD && (uint32_t)receiver.bits != invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT]) {
            const ta_record *existing = ta_record_at(invocation, (uint32_t)receiver.bits);
            ta_record *record = existing ? ta_writable_record(invocation, existing) : NULL;
            uint64_t *field = record ? ta_guarded_writable_slot(record, slot, name) : NULL;
            if (field) {
                *field = value.bits;
                ta_invalidate_record_fields(invocation, record);
                invocation->hot.values[invocation->hot.value_count - 1] = value;
                return true;
            }
        }
        return ta_push_slot(invocation, ta_pack_value(TA_STRING, name)) && ta_push_slot(invocation, value) &&
            ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_WRITE, NULL);
    }
    case TA_INTRINSIC_ARRAY_READ: case TA_INTRINSIC_ARRAY_WRITE:
        if (__builtin_expect(invocation->hot.has_guest_accessors, 0)) {
            bool write = intrinsic == TA_INTRINSIC_ARRAY_WRITE;
            ta_binary64 value = write ? invocation->hot.values[--invocation->hot.value_count] : ta_pack_value(TA_VOID, 0);
            double index = ta_pop(invocation), array = ta_pop(invocation);
            if (!ta_push_slot(invocation, ta_pack_value(TA_ARRAY, array)) ||
                !ta_push_slot(invocation, ta_pack_value(TA_NUMBER, index)) || (write && !ta_push_slot(invocation, value))) return false;
            return ta_vm_property_on(invocation, write ? TA_INTRINSIC_PROPERTY_WRITE : TA_INTRINSIC_PROPERTY_READ, NULL);
        }
        return ta_array_instruction(invocation, intrinsic);
    case TA_INTRINSIC_CELL_NEW: case TA_INTRINSIC_CELL_READ: case TA_INTRINSIC_CELL_WRITE:
    case TA_INTRINSIC_CLOSURE_NEW: case TA_INTRINSIC_CLOSURE_CAPTURE: case TA_INTRINSIC_CLOSURE_CELL:
    case TA_INTRINSIC_CELL_INIT:
        return ta_closure_operation(invocation, intrinsic);
    case TA_INTRINSIC_READ_INTRINSIC_BINDING: return ta_read_intrinsic_binding(invocation);
    case TA_INTRINSIC_CALL_UNARY: return ta_call_unary(invocation);
    case TA_INTRINSIC_CALL_NATIVE_FRAME: case TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME:
        return ta_call_native(invocation, (ta_native_frame){invocation->module->functions[callee].type->count - 3u, true,
            intrinsic == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME, false});
    case TA_INTRINSIC_CONSTRUCT_BOUND_FRAME:
        return ta_call_native(invocation, (ta_native_frame){invocation->module->functions[callee].type->count - 4u, true, true, true});
    case TA_INTRINSIC_CALL_NATIVE: case TA_INTRINSIC_CALL_NATIVE_PAIR:
        return ta_call_native(invocation, (ta_native_frame){intrinsic == TA_INTRINSIC_CALL_NATIVE_PAIR ? 2 : 1, false, false, false});
    case TA_INTRINSIC_FUNCTION_SLOT: case TA_INTRINSIC_DISPATCH_SLOT: {
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        uint8_t kind = ta_tag_kind(value.bits);
        uint32_t slot = (uint32_t)value.bits;
        if (kind == TA_NATIVE && slot > 0 && slot < TA_NATIVE_COUNT) {
            if (intrinsic == TA_INTRINSIC_DISPATCH_SLOT) return ta_push(invocation, 1);
            if (slot <= TA_NATIVE_ISPROTOTYPEOF) return ta_push(invocation, slot);
            if (slot == TA_NATIVE_ERROR_TOSTRING) return ta_push(invocation, TA_FIRST_GUEST_SLOT - 1);
        }
        if (kind == TA_FUNCTION) {
            uint32_t target = ta_function_target(invocation, ta_unpack_scalar(value));
            if (target) return ta_push(invocation, target);
        }
        if (kind != TA_NATIVE && kind != TA_FUNCTION)
            return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Value is not callable");
        return ta_linked_slot(invocation, intrinsic, value);
    }
    case TA_INTRINSIC_STRING_EQUAL: case TA_INTRINSIC_STRING_CONCAT: case TA_INTRINSIC_STRING_LENGTH:
        return ta_string_operation(invocation, intrinsic);
    case TA_INTRINSIC_STRING_COERCE: {
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        return ta_tag_kind(value.bits) == TA_SYMBOL ?
            ta_language_error(invocation, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string") :
            ta_value_string(invocation, value);
    }
    case TA_INTRINSIC_STRING_CODE_UNIT: {
        uint32_t index = (uint32_t)(int32_t)ta_pop(invocation);
        ta_string_view view;
        if (!ta_string_view_at(invocation, ta_pop(invocation), &view) || index >= view.units.length / 2)
            return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        const uint8_t *unit = view.units.data + (size_t)index * 2;
        return ta_push(invocation, unit[0] | ((uint32_t)unit[1] << 8));
    }
    case TA_INTRINSIC_STRING_TO_NUMBER: {
        ta_string_view text;
        if (!ta_string_view_at(invocation, ta_pop(invocation), &text))
            return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        double value;
        if (!ta_parse_number(text.units, TA_NUMBER_STRING, &value)) value = ta_binary64_nan();
        return ta_push(invocation, value);
    }
    case TA_INTRINSIC_STRING_ITER_ELEMENT: return ta_string_iter_element(invocation);
    case TA_INTRINSIC_NUMBER_REMAINDER: case TA_INTRINSIC_NUMBER_POWER: {
        double right = ta_pop(invocation);
        double *left = &invocation->hot.values[invocation->hot.value_count - 1].number;
        *left = intrinsic == TA_INTRINSIC_NUMBER_POWER ? ta_number_power(*left, right) : ta_number_remainder(*left, right);
        return true;
    }
    case TA_INTRINSIC_NUMBER_CASE_INDEX: {
        double lower = ta_pop(invocation), value = ta_pop(invocation);
        return ta_push(invocation, ta_number_case_index(value, lower));
    }
    case TA_INTRINSIC_NUMBER_INT32: return ta_push(invocation, (int32_t)ta_number_word(ta_pop(invocation)));
    case TA_INTRINSIC_JSON_PARSE:
        return invocation->hot.builtins_patched ? ta_json_call(invocation, TA_INTRINSIC_JSON_PARSE) : ta_parse_json(invocation);
    case TA_INTRINSIC_JSON_STRINGIFY:
        return ta_json_call(invocation, TA_INTRINSIC_JSON_STRINGIFY);
    case TA_INTRINSIC_CONSTRUCTOR_ORIGINAL: return ta_constructor_original(invocation);
    case TA_INTRINSIC_MATH_ORIGINAL: return ta_math_original(invocation);
    case TA_INTRINSIC_GLOBAL_OBJECT: return ta_global_object(invocation);
    case TA_INTRINSIC_BUILTIN_OVERRIDE: return ta_builtin_override(invocation);
    case TA_INTRINSIC_SCRIPT_ENVIRONMENT: return ta_script_environment(invocation);
    case TA_INTRINSIC_GLOBAL_DECLARE: case TA_INTRINSIC_GLOBAL_PUT: case TA_INTRINSIC_INITIALIZE_LEXICAL:
        return ta_global_binding(invocation, intrinsic);
    case TA_INTRINSIC_MODULE_INITIALIZED: return ta_pop(invocation) != 0 ||
        ta_language_error(invocation, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
    case TA_INTRINSIC_OBJECT_HAS_OWN: {
        ta_binary64 name = invocation->hot.values[--invocation->hot.value_count];
        ta_binary64 receiver = invocation->hot.values[--invocation->hot.value_count];
        if (__builtin_expect(ta_proxy_object(invocation, receiver) != NULL, 0))
            return ta_proxy_own_test(invocation, &(ta_own_route){receiver, name, TA_RETURN_OWNED});
        return ta_own_test(invocation, TA_NATIVE_STATIC_OBJECT_HASOWN, (ta_property_query){receiver, name});
    }
    case TA_INTRINSIC_PROPERTY_DELETE: {
        bool strict = ta_pop(invocation) != 0;
        ta_binary64 name = invocation->hot.values[--invocation->hot.value_count];
        ta_binary64 receiver = invocation->hot.values[--invocation->hot.value_count];
        if (ta_proxy_object(invocation, receiver)) return ta_proxy_delete(invocation, receiver, name);
        return ta_delete_property(invocation, (ta_property_query){receiver, name}, strict);
    }
    case TA_INTRINSIC_OWN_ENUMERABLE: {
        ta_binary64 name = invocation->hot.values[--invocation->hot.value_count], source = invocation->hot.values[--invocation->hot.value_count];
        if (__builtin_expect(ta_tag_kind(source.bits) == TA_PROXY, 0) || (ta_tag_kind(source.bits) == TA_FUNCTION && ta_proxy_object(invocation, source)))
            return ta_proxy_own_test(invocation, &(ta_own_route){source, name, TA_RETURN_ENUMERABLE});
        return ta_own_test(invocation, TA_NATIVE_PROPERTYISENUMERABLE, (ta_property_query){source, name});
    }
    case TA_INTRINSIC_COLLECT_OWN_VALUE: return ta_collect_own_value(invocation);
    case TA_INTRINSIC_OBJECT_SPREAD: return ta_object_spread(invocation);
    case TA_INTRINSIC_ASSIGN_SOURCE: {
        ta_binary64 source = invocation->hot.values[--invocation->hot.value_count];
        uint32_t destination = (uint32_t)(int32_t)ta_pop(invocation);
        return ta_tag_kind(source.bits) == TA_NULL || ta_tag_kind(source.bits) == TA_VOID ||
            ta_visit_source_keys(invocation, (ta_own_visit){source, TA_VISIT_ASSIGN_KEYS, destination});
    }
    case TA_INTRINSIC_APPLY_STAGED_PROPERTIES: return ta_apply_staged_properties(invocation);
    case TA_INTRINSIC_APPLY_DESCRIPTOR: return ta_finish_descriptor(invocation);
    case TA_INTRINSIC_CLASS_EXTENDS: return ta_link_class(invocation);
    case TA_INTRINSIC_SUPER_CONSTRUCTOR: return ta_super_constructor(invocation);
    case TA_INTRINSIC_BIND_SUPER: case TA_INTRINSIC_DERIVED_RESULT:
        return ta_derived_receiver(invocation, intrinsic == TA_INTRINSIC_BIND_SUPER);
    case TA_INTRINSIC_FUNCTION_NAME: {
        ta_binary64 name = invocation->hot.values[--invocation->hot.value_count];
        double ref = ta_pop(invocation);
        return ta_name_new_function(invocation, ta_pack_value(TA_FUNCTION, ref), (ta_function_naming){.key = name}) && ta_push(invocation, ref);
    }
    case TA_INTRINSIC_FIELD_REGISTER: return ta_register_class_field(invocation);
    case TA_INTRINSIC_FIELD_DEFINE: return ta_define_public_field(invocation);
    case TA_INTRINSIC_CLASS_METHOD: return ta_define_class_method(invocation);
    case TA_INTRINSIC_SET_FROM_ARRAY: case TA_INTRINSIC_MAP_FROM_ARRAY:
        return ta_construct_table(invocation, intrinsic);
    case TA_INTRINSIC_MAP_CONSUME: case TA_INTRINSIC_SET_CONSUME: {
        ta_binary64 element = invocation->hot.values[--invocation->hot.value_count];
        ta_ordered_table *table = ta_table_at(invocation, ta_pop(invocation), intrinsic == TA_INTRINSIC_MAP_CONSUME ? TA_MAP : TA_SET);
        return table ? ta_table_consume(invocation, table, element) : ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    }
    case TA_INTRINSIC_WEAK_REF_NEW: case TA_INTRINSIC_WEAK_REF_DEREF:
        return ta_weak_ref_instruction(invocation, intrinsic);
    case TA_INTRINSIC_ARGUMENT_LENGTH: case TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH:
        return ta_argument_length(invocation, intrinsic == TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH);
    case TA_INTRINSIC_ARRAY_CONCAT_ITEM: return ta_concat_item(invocation);
    case TA_INTRINSIC_ARRAY_CONCAT_FINISH: {
        const ta_array *out = ta_array_at(invocation, invocation->hot.values[invocation->hot.value_count - 1].number);
        if (!out) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        return !out->concat_high || ta_language_error(invocation, TA_ERROR_RANGEERROR, "Invalid array length");
    }
    case TA_INTRINSIC_ARRAY_NUMBER_SPAN: return ta_array_number_span(invocation);
    case TA_INTRINSIC_ARRAY_DEFINE_ELEMENT: return ta_define_array_result(invocation);
    case TA_INTRINSIC_ARGUMENTS_FROM_ARRAY: return ta_arguments_from_array(invocation);
    case TA_INTRINSIC_ARRAY_DEFAULT_SPECIES:
        return ta_push(invocation, ta_default_array_species(invocation, invocation->hot.values[--invocation->hot.value_count]));
    case TA_INTRINSIC_EMPTY_REDUCE: return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Reduce of empty array with no initial value");
    case TA_INTRINSIC_BUILTIN_FUNCTION: {
        ta_string_view path;
        if (!ta_string_view_at(invocation, ta_pop(invocation), &path)) return false;
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
            if (ta_equals_ascii(path.units, ta_text(ta_static_functions[i].path)))
                return ta_push_slot(invocation, ta_pack_value(TA_NATIVE, ta_static_functions[i].id));
        }
        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    }
    case TA_INTRINSIC_ARRAY_PROTOTYPE: return ta_array_prototype(invocation);
    case TA_INTRINSIC_REGEXP_NEW: return ta_regexp_object(invocation);
    case TA_INTRINSIC_REGEXP_PROTOTYPE: return ta_regexp_prototype(invocation);
    case TA_INTRINSIC_REGEXP_UNCOMPILED: return ta_regexp_uncompiled(invocation);
    case TA_INTRINSIC_REGEXP_DESCRIPTOR: {
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        ta_object *entry = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(invocation, (uint32_t)value.bits, TA_OBJECT_RECORD) : NULL;
        if (!entry || entry->kind != TA_OBJECT_RECORD || !entry->value.ordinary.regexp)
            return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
        return ta_push(invocation, ta_regexp_automaton(invocation, entry->value.ordinary.regexp));
    }
    case TA_INTRINSIC_NUMBER_PROTOTYPE: case TA_INTRINSIC_BIGINT_PROTOTYPE:
        return ta_get_primitive_prototype(invocation, intrinsic == TA_INTRINSIC_NUMBER_PROTOTYPE ? TA_NUMBER : TA_BIGINT);
    case TA_INTRINSIC_REQUIRE_CONSTRUCTOR:
        return ta_require_constructor(invocation, invocation->hot.values[invocation->hot.value_count - 1]);
    case TA_INTRINSIC_CONSTRUCT_RECEIVER: case TA_INTRINSIC_CONSTRUCT_WITH_TARGET: {
        ta_binary64 target = invocation->hot.values[--invocation->hot.value_count];
        ta_binary64 callee_value = intrinsic == TA_INTRINSIC_CONSTRUCT_RECEIVER ? target :
                                   invocation->hot.values[--invocation->hot.value_count];
        return ta_construct_receiver(invocation, callee_value, target);
    }
    case TA_INTRINSIC_CONSTRUCT_RESULT: {
        ta_binary64 result = invocation->hot.values[--invocation->hot.value_count];
        ta_binary64 receiver = invocation->hot.values[--invocation->hot.value_count];
        return ta_push_slot(invocation, ta_object_type(ta_tag_kind(result.bits)) ? result : receiver);
    }
    case TA_INTRINSIC_OBJECT_BOX: {
        uint32_t mode = (uint32_t)(int32_t)ta_pop(invocation);
        return ta_box_object(invocation, invocation->hot.values[--invocation->hot.value_count], mode);
    }
    case TA_INTRINSIC_STRING_PROTOTYPE: return ta_get_primitive_prototype(invocation, TA_STRING);
    case TA_INTRINSIC_INSTANCE_METHOD: return ta_instance_method(invocation);
    case TA_INTRINSIC_ORDINARY_INSTANCE: return ta_ordinary_instance(invocation);
    case TA_INTRINSIC_REQUIRE_OBJECT:
        return ta_object_type(ta_tag_kind(invocation->hot.values[invocation->hot.value_count - 1].bits)) ||
            ta_language_error(invocation, TA_ERROR_TYPEERROR, "Iterator result must be an object");
    case TA_INTRINSIC_ITERATOR_FALLBACK:
        return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Value is not iterable");
    case TA_INTRINSIC_BIGINT_AS_INT_N: case TA_INTRINSIC_BIGINT_AS_UINT_N:
        return ta_bigint_width(invocation, intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N);
    case TA_INTRINSIC_RESUME_KIND: return ta_push(invocation, invocation->resume_kind);
    case TA_INTRINSIC_GENERATOR_COMPLETE: return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    case TA_INTRINSIC_HOST_REQUEST: return ta_host_request(invocation);
    case TA_INTRINSIC_SESSION_READ: case TA_INTRINSIC_SESSION_WRITE:
        return ta_session_variable(invocation, intrinsic);
    case TA_INTRINSIC_PRIVATE_NAME: return ta_private_name(invocation);
    case TA_INTRINSIC_CALL_OVERFLOW: return ta_take_overflow(invocation);
    default: break;
    }
    if ((intrinsic >= TA_INTRINSIC_ARRAY_NEW && intrinsic <= TA_INTRINSIC_ARRAY_UNPACK) ||
        intrinsic == TA_INTRINSIC_ARRAY_HAS || intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH ||
        (intrinsic >= TA_INTRINSIC_ARRAY_POP && intrinsic <= TA_INTRINSIC_ARRAY_IS_ARRAY))
        return ta_array_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_ITER_MAKE && intrinsic <= TA_INTRINSIC_ITER_RESULT_VALUE)
        return ta_iter_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_OBJECT_KEYS && intrinsic <= TA_INTRINSIC_REFLECT_KEYS) {
        ta_binary64 listed = invocation->hot.values[invocation->hot.value_count - 1];
        uint8_t kind = ta_tag_kind(listed.bits);
        if (__builtin_expect((kind == TA_PROXY || kind == TA_FUNCTION) && ta_proxy_object(invocation, listed), 0))
            return ta_proxy_listing(invocation, intrinsic);
        if ((intrinsic == TA_INTRINSIC_OBJECT_VALUES || intrinsic == TA_INTRINSIC_OBJECT_ENTRIES) &&
            ta_needs_own_visits(invocation, invocation->hot.values[invocation->hot.value_count - 1])) {
            ta_binary64 source = invocation->hot.values[--invocation->hot.value_count];
            return ta_begin_values(invocation, source, (ta_values_request){intrinsic, TA_VALUES_HANDLE});
        }
        return ta_enumerate(invocation, intrinsic);
    }
    if (intrinsic == TA_INTRINSIC_OBJECT_DEFINE_NAMED || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD ||
        (intrinsic >= TA_INTRINSIC_OBJECT_LITERAL && intrinsic <= TA_INTRINSIC_PROPERTY_NAME))
        return ta_literal_operation(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_OBJECT_CREATE && intrinsic <= TA_INTRINSIC_OBJECT_SET_PROTOTYPE)
        return ta_record_operation(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_MAP_NEW && intrinsic <= TA_INTRINSIC_MAP_CLEAR)
        return ta_map_instruction(invocation, intrinsic);
    if ((intrinsic >= TA_INTRINSIC_SET_ADD_VALUE && intrinsic <= TA_INTRINSIC_SET_DELETE_VALUE) ||
        (intrinsic >= TA_INTRINSIC_SET_NEW && intrinsic <= TA_INTRINSIC_SET_FROM_STRING))
        return ta_set_instruction(invocation, intrinsic);
    if ((intrinsic >= TA_INTRINSIC_STRING_REPEAT && intrinsic <= TA_INTRINSIC_STRING_PAD_END) ||
        (intrinsic >= TA_INTRINSIC_STRING_AT && intrinsic <= TA_INTRINSIC_STRING_TO_WELL_FORMED) ||
        intrinsic == TA_INTRINSIC_STRING_CHAR_AT || intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT)
        return ta_apply_text_method(invocation, intrinsic);
    if ((intrinsic >= TA_INTRINSIC_BIGINT_LITERAL && intrinsic <= TA_INTRINSIC_BIGINT_COMPARE) ||
        intrinsic == TA_INTRINSIC_BIGINT_NONZERO || intrinsic == TA_INTRINSIC_BIGINT_DIVIDE ||
        intrinsic == TA_INTRINSIC_BIGINT_REMAINDER || intrinsic == TA_INTRINSIC_BIGINT_POWER)
        return ta_bigint_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_BIGINT_FROM_NUMBER && intrinsic <= TA_INTRINSIC_BIGINT_TO_NUMBER)
        return ta_convert_bigint(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_SYMBOL_NEW && intrinsic <= TA_INTRINSIC_SYMBOL_DESCRIPTION)
        return ta_symbol_operation(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_WEAK_MAP_NEW && intrinsic <= TA_INTRINSIC_WEAK_SET_CONSUME)
        return ta_weak_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_ERROR_NEW && intrinsic <= TA_INTRINSIC_ERROR_IS_ERROR)
        return ta_error_operation(invocation, intrinsic);
    if (intrinsic == TA_INTRINSIC_LINKED_CALL_FRAME) invocation->linked_import = callee;
    return ta_effect(invocation, intrinsic);
}

static bool ta_step(ta_tinyscript_executor *invocation, ta_frame *frame, const ta_instruction *operation)
{
    switch (operation->opcode) {
        case TA_OP_I64_CONST: return ta_push_slot(invocation, (ta_binary64){.bits = operation->bits});
        case TA_OP_I64_REINTERPRET_F64: case TA_OP_F64_REINTERPRET_I64: break;
        case TA_OP_I64_EQZ: case TA_OP_I32_WRAP_I64:
        case TA_OP_I64_EXTEND_I32_S: case TA_OP_I64_EXTEND_I32_U:
        case TA_OP_I64_EXTEND8_S: case TA_OP_I64_EXTEND16_S: case TA_OP_I64_EXTEND32_S:
        case TA_OP_I64_CLZ: case TA_OP_I64_CTZ: case TA_OP_I64_POPCNT: {
            ta_binary64 *top = &invocation->hot.values[invocation->hot.value_count - 1];
            switch (operation->opcode) {
                case TA_OP_I64_EQZ: top->number = top->bits == 0; break;
                case TA_OP_I32_WRAP_I64: top->number = ta_integer_value((uint32_t)top->bits); break;
                case TA_OP_I64_EXTEND_I32_S: top->bits = ta_extend_sign(ta_integer_bits(top->number), 32); break;
                case TA_OP_I64_EXTEND_I32_U: top->bits = ta_integer_bits(top->number); break;
                case TA_OP_I64_EXTEND8_S: top->bits = ta_extend_sign(top->bits, 8); break;
                case TA_OP_I64_EXTEND16_S: top->bits = ta_extend_sign(top->bits, 16); break;
                case TA_OP_I64_EXTEND32_S: top->bits = ta_extend_sign(top->bits, 32); break;
                default: top->bits = ta_wide_count(operation->opcode, top->bits); break;
            }
            break;
        }
        case TA_OP_I64_EQ: case TA_OP_I64_NE: case TA_OP_I64_LT_S: case TA_OP_I64_LT_U:
        case TA_OP_I64_GT_S: case TA_OP_I64_GT_U: case TA_OP_I64_LE_S: case TA_OP_I64_LE_U:
        case TA_OP_I64_GE_S: case TA_OP_I64_GE_U: {
            uint64_t right = invocation->hot.values[--invocation->hot.value_count].bits;
            ta_binary64 *left = &invocation->hot.values[invocation->hot.value_count - 1];
            left->number = ta_wide_compare(operation->opcode, left->bits, right);
            break;
        }
        case TA_OP_I64_ADD: case TA_OP_I64_SUB: case TA_OP_I64_MUL: case TA_OP_I64_DIV_S:
        case TA_OP_I64_DIV_U: case TA_OP_I64_REM_S: case TA_OP_I64_REM_U: case TA_OP_I64_AND:
        case TA_OP_I64_OR: case TA_OP_I64_XOR: case TA_OP_I64_SHL: case TA_OP_I64_SHR_S:
        case TA_OP_I64_SHR_U: case TA_OP_I64_ROTL: case TA_OP_I64_ROTR:
            return ta_wide_binary(invocation, operation->opcode);
        case TA_OP_GLOBAL_GET:
            return ta_push_slot(invocation, operation->global_slot ? invocation->globals[operation->global_slot - 1] :
                (ta_binary64){.bits = operation->bits});
        case TA_OP_GLOBAL_SET:
            invocation->globals[operation->global_slot - 1] = invocation->hot.values[--invocation->hot.value_count]; break;
        case TA_OP_LOCAL_GET: return ta_push_slot(invocation, frame->locals[operation->argument]);
        case TA_OP_LOCAL_TEE: frame->locals[operation->argument] = invocation->hot.values[invocation->hot.value_count - 1]; break;
        case TA_OP_LOCAL_SET: frame->locals[operation->argument] = invocation->hot.values[--invocation->hot.value_count]; break;
        case TA_OP_I32_CONST: case TA_OP_F64_CONST: return ta_push(invocation, operation->number);
        case TA_OP_DROP: --invocation->hot.value_count; break;
        case TA_OP_I32_LOAD: case TA_OP_I64_LOAD: case TA_OP_F32_LOAD: case TA_OP_F64_LOAD:
        case TA_OP_I32_LOAD8_S: case TA_OP_I32_LOAD8_U: case TA_OP_I32_LOAD16_S: case TA_OP_I32_LOAD16_U:
        case TA_OP_I64_LOAD8_S: case TA_OP_I64_LOAD8_U: case TA_OP_I64_LOAD16_S: case TA_OP_I64_LOAD16_U:
        case TA_OP_I64_LOAD32_S: case TA_OP_I64_LOAD32_U:
        case TA_OP_I32_STORE: case TA_OP_I64_STORE: case TA_OP_F32_STORE: case TA_OP_F64_STORE:
        case TA_OP_I32_STORE8: case TA_OP_I32_STORE16:
        case TA_OP_I64_STORE8: case TA_OP_I64_STORE16: case TA_OP_I64_STORE32:
            return ta_access_memory(invocation, operation);
        case TA_OP_MEMORY_SIZE: return ta_push(invocation, invocation->pages);
        case TA_OP_MEMORY_GROW: {
            uint32_t delta = ta_integer_bits(ta_pop(invocation)), previous = invocation->pages;
            return ta_push(invocation, ta_grow_memory(invocation, delta) ? (double)previous : -1);
        }
        case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_I32_LT_S: case TA_OP_I32_GT_S:
        case TA_OP_I32_LE_S: case TA_OP_I32_GE_S: {
            int32_t right = (int32_t)ta_pop(invocation);
            double *left = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *left = ta_integer_comparison(operation->opcode, (int32_t)*left, right);
            break;
        }
        case TA_OP_I32_DIV_S: case TA_OP_I32_DIV_U: case TA_OP_I32_REM_S: case TA_OP_I32_REM_U:
            return ta_integer_division(invocation, operation->opcode);
        case TA_OP_I32_ADD: case TA_OP_I32_SUB: case TA_OP_I32_MUL:
        case TA_OP_I32_LT_U: case TA_OP_I32_GT_U: case TA_OP_I32_LE_U: case TA_OP_I32_GE_U:
        case TA_OP_I32_AND: case TA_OP_I32_OR: case TA_OP_I32_XOR: case TA_OP_I32_SHL:
        case TA_OP_I32_SHR_S: case TA_OP_I32_SHR_U: case TA_OP_I32_ROTL: case TA_OP_I32_ROTR: {
            uint32_t right = ta_integer_bits(ta_pop(invocation));
            double *slot = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *slot = ta_integer_value(ta_integer_binary(operation->opcode, ta_integer_bits(*slot), right));
            break;
        }
        case TA_OP_I32_CLZ: case TA_OP_I32_CTZ: case TA_OP_I32_POPCNT: {
            double *slot = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *slot = ta_integer_count(operation->opcode, ta_integer_bits(*slot));
            break;
        }
        case TA_OP_I32_EQZ: invocation->hot.values[invocation->hot.value_count - 1].number = invocation->hot.values[invocation->hot.value_count - 1].number == 0; break;
        case TA_OP_I32_TRUNC_F64_S: case TA_OP_I32_TRUNC_F64_U:
        case TA_OP_I64_TRUNC_F64_S: case TA_OP_I64_TRUNC_F64_U: return ta_truncate_integer(invocation, operation->opcode);
        case TA_OP_I32_EXTEND8_S: case TA_OP_I32_EXTEND16_S: {
            ta_binary64 *top = &invocation->hot.values[invocation->hot.value_count - 1];
            top->number = ta_integer_value((uint32_t)ta_extend_sign(ta_integer_bits(top->number),
                operation->opcode == TA_OP_I32_EXTEND8_S ? 8u : 16u));
            break;
        }
        case TA_OP_F64_CONVERT_I64_S: case TA_OP_F64_CONVERT_I64_U: {
            ta_binary64 *top = &invocation->hot.values[invocation->hot.value_count - 1];
            uint64_t bits = top->bits;
            top->number = operation->opcode == TA_OP_F64_CONVERT_I64_S && bits >> 63
                ? -(double)(UINT64_C(0) - bits) : (double)bits;
            break;
        }
        case TA_OP_F64_CONVERT_I32_U: {
            double *top = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *top = ta_integer_bits(*top);
            break;
        }
        case TA_OP_F64_SQRT: {
            double *top = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *top = ta_square_root(*top);
            break;
        }
        case TA_OP_F64_COPYSIGN: {
            uint64_t sign = invocation->hot.values[--invocation->hot.value_count].bits & (UINT64_C(1) << 63);
            uint64_t *bits = &invocation->hot.values[invocation->hot.value_count - 1].bits;
            *bits = (*bits & (UINT64_MAX >> 1)) | sign;
            break;
        }
        case TA_OP_F64_CONVERT_I32_S: break; /* The scalar stack already stores signed i32 exactly as double. */
        case TA_OP_F64_ABS: {
            double *slot = &invocation->hot.values[invocation->hot.value_count - 1].number;
            ta_binary64 value = {.number = *slot};
            value.bits &= UINT64_MAX >> 1;
            *slot = value.number;
            break;
        }
        case TA_OP_F64_NEAREST: case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: {
            double *slot = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *slot = ta_round_integral(operation->opcode, *slot);
            break;
        }
        case TA_OP_F64_MIN: case TA_OP_F64_MAX: {
            double right = ta_pop(invocation);
            double *left = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *left = ta_extremum(operation->opcode, *left, right);
            break;
        }
        case TA_OP_F64_NEG: invocation->hot.values[invocation->hot.value_count - 1].bits ^= UINT64_C(1) << 63; break;
        case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
        case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_LE:
        case TA_OP_F64_GT: case TA_OP_F64_GE: {
            double right = ta_pop(invocation);
            double *left = &invocation->hot.values[invocation->hot.value_count - 1].number;
            *left = ta_arithmetic(operation->opcode, *left, right);
            break;
        }
        case TA_OP_THROW: return ta_throw_tag(invocation, operation->argument);
        case TA_OP_TRY_TABLE: case TA_OP_BLOCK: case TA_OP_LOOP: break;
        case TA_OP_IF: if (ta_pop(invocation) == 0) frame->position = operation->target; break;
        case TA_OP_ELSE: frame->position = operation->target; break;
        case TA_OP_BR_TABLE: {
            uint32_t index = ta_integer_bits(ta_pop(invocation));
            ta_jump dest = operation->jumps[index < operation->argument ? index : operation->argument];
            uint32_t base = frame->value_base + dest.base;
            if (operation->carries_value) invocation->hot.values[base++] = invocation->hot.values[--invocation->hot.value_count];
            invocation->hot.value_count = base;
            frame->position = dest.target;
            break;
        }
        case TA_OP_BR: ta_branch(invocation, frame, operation); break;
        case TA_OP_BR_IF: if (ta_pop(invocation) != 0) ta_branch(invocation, frame, operation); break;
        case TA_OP_END:
            if (frame->position == frame->function->count) return ta_leave_frame(invocation);
            break;
        case TA_OP_RETURN: return ta_leave_frame(invocation);
        case TA_OP_UNREACHABLE: return ta_unreachable(invocation, operation);
        case TA_OP_DISPATCH_CALL: {
            uint32_t callee = operation->argument;
            bool handled = false;
            if (!ta_dispatch_native(invocation, callee, &handled)) return false;
            if (handled) break;
            ta_dispatch_direct(invocation, &callee);
            if (!ta_start_frame(invocation, &invocation->module->functions[callee])) {
                invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            break;
        }
        case TA_OP_CALL: case TA_OP_CALL_INDIRECT: {
            uint32_t callee = operation->argument;
            if (operation->opcode == TA_OP_CALL_INDIRECT) {
                const ta_funcref_table *table = &invocation->module->tables[operation->table_index];
                uint32_t slot = ta_integer_bits(ta_pop(invocation));
                if (slot >= table->length || table->slots[slot] == 0)
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                callee = table->slots[slot] - 1;
                const ta_type *actual = invocation->module->functions[callee].type;
                const ta_type *expected = &invocation->module->types[operation->argument];
                if (actual != expected && (actual->result != expected->result ||
                    !ta_equal((ta_bytes){actual->arguments, actual->count},
                              (ta_bytes){expected->arguments, expected->count})))
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
            }
            if (callee < invocation->module->import_count) return ta_step_intrinsic(invocation, callee);
            if (!ta_start_frame(invocation, &invocation->module->functions[callee])) {
                invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            break;
        }
        default: return ta_step_f32(invocation, operation);
    }
    return true;
}

static const uint32_t TA_BLOCK_RAN = UINT32_MAX;

static void ta_run_numeric_ops(ta_binary64 *registers, const ta_numeric_block *block)
{
    for (uint32_t i = 0; i < block->count; ++i) {
        ta_register_op op = block->operations[i];
        double left = registers[op.left].number;
        double right = registers[op.right].number;
        double value;
        /* A plain block holds local.get, i32.eqz and f64 operations only (ta_register_expression). */
        if (op.opcode < TA_OP_LOCAL_GET || op.opcode > TA_OP_F64_MAX) __builtin_unreachable();
        switch (op.opcode) {
            case TA_OP_LOCAL_GET: registers[op.destination] = registers[op.left]; continue;
            case TA_OP_I32_EQZ: value = left == 0; break;
            case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST:
                value = ta_round_integral(op.opcode, left); break;
            case TA_OP_F64_NEG: value = -left; break;
            case TA_OP_F64_MIN: case TA_OP_F64_MAX: value = ta_extremum(op.opcode, left, right); break;
            default: value = ta_arithmetic(op.opcode, left, right); break;
        }
        registers[op.destination].number = value;
    }
}

typedef struct { ta_binary64 *registers; const ta_numeric_block *block; } ta_fast_block;

/* Runs a single fast-safe extended block (no TA_REG_DISPATCH_1, no non-cell heap writes) inside
 * ta_run_fast_inline, breaking mutual recursion with ta_value_registers. */
static inline bool ta_fast_block_ops(ta_tinyscript_executor *state, ta_fast_block target, ta_fast_call *call)
{
    ta_binary64 *registers = target.registers;
    const ta_numeric_block *block = target.block;
    for (uint32_t i = 0; i < block->count; ++i) {
        ta_register_op op = block->operations[i];
        double left = registers[op.left].number;
        double right = registers[op.right].number;
        switch (op.opcode) {
            case TA_REG_CLOSURE_CELL: {
                if (ta_tag_kind(registers[op.left].bits) != TA_FUNCTION) return false;
                int32_t raw = (int32_t)registers[op.left].bits;
                if (raw >= 0) return false;
                const ta_object *slot = ta_session_object_at(state, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
                const ta_closure *closure = slot ? slot->value.closure : NULL;
                uint32_t index = (uint32_t)(int32_t)right;
                if (!closure || index >= closure->count) return false;
                registers[op.destination].number = closure->cells[index];
                continue;
            }
            case TA_REG_CELL_READ: {
                const ta_object *cell = ta_session_object_at(state, (uint32_t)(int32_t)left, TA_OBJECT_CELL);
                if (!cell || cell->value.cell == ta_tag_prefix(0)) return false;
                registers[op.destination].bits = cell->value.cell;
                continue;
            }
            case TA_REG_CELL_WRITE: {
                ta_object *cell = ta_session_object_at(state, (uint32_t)(int32_t)left, TA_OBJECT_CELL);
                if (!cell || cell->value.cell == ta_tag_prefix(0)) return false;
                if (call->undo) {
                    if (call->undo->count == TA_CELL_UNDO_LIMIT) return false;
                    call->undo->entries[call->undo->count++] = (ta_cell_undo){cell, cell->value.cell, call->undo_operation};
                }
                cell->value.cell = registers[op.right].bits;
                continue;
            }
            case TA_REG_VALUE_ADD:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left + right);
                continue;
            case TA_REG_VALUE_SUBTRACT:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left - right);
                continue;
            case TA_REG_VALUE_MULTIPLY:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left * right);
                continue;
            case TA_REG_VALUE_DIVIDE:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left / right);
                continue;
            case TA_REG_VALUE_LT: case TA_REG_VALUE_GT: case TA_REG_VALUE_LE: case TA_REG_VALUE_GE:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination].number = op.opcode == TA_REG_VALUE_LT ? left < right :
                    op.opcode == TA_REG_VALUE_GT ? left > right : op.opcode == TA_REG_VALUE_LE ? left <= right : left >= right;
                continue;
            case TA_REG_BOX_NUMBER: registers[op.destination] = ta_pack_value(TA_NUMBER, left); continue;
            case TA_REG_TO_NUMBER:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER) return false;
                registers[op.destination].number = left;
                continue;
            case TA_REG_VALUE_FIELD_READ: {
                if (ta_tag_kind(registers[op.left].bits) != TA_RECORD) return false;
                uint32_t ref = (uint32_t)registers[op.left].bits;
                const ta_object *slot = ta_session_object_at(state, ref, TA_OBJECT_RECORD);
                const ta_record *record = slot ? slot->value.ordinary.record : NULL;
                ta_field_read read = {.object = ref, .name = (int32_t)right};
                if (!record || !ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) return false;
                registers[op.destination].bits = read.value;
                continue;
            }
            case TA_REG_SHAPE_READ: {
                if (ta_tag_kind(registers[op.left].bits) != TA_RECORD) return false;
                uint32_t ref = (uint32_t)registers[op.left].bits;
                const ta_object *slot = ta_session_object_at(state, ref, TA_OBJECT_RECORD);
                const ta_record *record = slot ? slot->value.ordinary.record : NULL;
                const uint8_t slot_reg = ((const uint8_t *)(block->operations + block->count))[i];
                const uint64_t *field = record ? ta_guarded_own_slot(record, (uint32_t)(int32_t)registers[slot_reg].number, (int32_t)right) : NULL;
                if (field) { registers[op.destination].bits = *field; continue; }
                ta_field_read read = {.object = ref, .name = (int32_t)right};
                if (!ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) return false;
                registers[op.destination].bits = read.value;
                continue;
            }
            case TA_REG_PACK_WORD:
                registers[op.destination].bits = ta_integer_bits(left) | registers[op.right].bits;
                continue;
            case TA_OP_LOCAL_GET: registers[op.destination] = registers[op.left]; continue;
            case TA_OP_I32_EQZ: registers[op.destination].number = left == 0; continue;
            case TA_OP_I64_EQ: registers[op.destination].number = registers[op.left].bits == registers[op.right].bits; continue;
            case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST:
                registers[op.destination].number = ta_round_integral(op.opcode, left); continue;
            case TA_OP_F64_NEG: registers[op.destination].number = -left; continue;
            case TA_OP_F64_MIN: case TA_OP_F64_MAX: registers[op.destination].number = ta_extremum(op.opcode, left, right); continue;
            case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
            case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_GT: case TA_OP_F64_LE: case TA_OP_F64_GE:
                registers[op.destination].number = ta_arithmetic(op.opcode, left, right); continue;
            default: return false;
        }
    }
    return true;
}

static int ta_bc_strings_equal(const ta_tinyscript_executor *invocation, double left_ref, double right_ref);

/* A transactional call of a bc_direct fast_entry function, nested depth calls deep. */
typedef struct {
    const ta_prepared_function *function;
    ta_fast_call *call;
    uint32_t depth;
} ta_fast_bc_call;

enum { TA_FAST_BC_DEPTH = 3 };

/* Runs a bc_direct fast_entry function's register code in registers on the C stack, without a frame:
 * each instruction takes only its fast path, and the first that would leave it (a type guard, a
 * cache miss, an effect other than a cell write, the budget) gives up. Giving up puts the cells back
 * as they were, so the caller can make the call again on a frame from the start. */
static bool ta_run_fast_bc(ta_tinyscript_executor *state, const ta_fast_bc_call *request)
{
    const ta_prepared_function *fn = request->function;
    ta_fast_call *call = request->call;
    uint32_t total = fn->type->count;
    uint32_t wanted = total - 4u, count = call->count;
    if (count > wanted) {
        if (!fn->argument_reach || fn->argument_reach - 1u > wanted) return false;
        count = fn->argument_reach - 1u;
    }
    ta_binary64 locals[TA_FAST_REGISTERS];
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    locals[0] = call->receiver;
    for (uint32_t i = 0; i < wanted; ++i) locals[1 + i] = i < count ? call->arguments[i] : undefined;
    locals[wanted + 1] = call->callee;
    locals[wanted + 2] = undefined;
    locals[wanted + 3] = (ta_binary64){.number = (double)count};
    for (uint32_t i = total; i < fn->root_count; ++i) locals[i].bits = 0;
    for (uint32_t i = 0; i < fn->constant_count; ++i) locals[fn->const_base + i].number = fn->constants[i];
    uint32_t saved_undo = call->undo ? call->undo->count : 0;
    uint32_t spent = 0;
    const ta_bc_op *bc = fn->bc;
    const ta_bc_op *ip = bc;
    for (;;) {
        if (spent + ip->cost > call->budget) goto bail;
        spent += ip->cost;
        switch (ip->opcode) {
            case TA_BC_NOP: break;
            case TA_BC_MOV:
                locals[ip->dst] = locals[ip->a];
                if (ip->c) locals[ip->b] = locals[ip->a];
                break;
            case TA_BC_PACK_WORD: locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number) | locals[ip->b].bits; break;
            case TA_BC_GLOBAL_GET: locals[ip->dst] = state->globals[ip->aux - 1u]; break;
            case TA_BC_GLOBAL_INIT_GET:
                if (state->globals[ip->a - 1u].number == 0) goto bail;
                locals[ip->dst] = state->globals[ip->aux - 1u];
                break;
            case TA_BC_MODULE_INITIALIZED:
                if (locals[ip->a].number == 0) goto bail;
                break;
            case TA_BC_F64_ADD: locals[ip->dst].number = locals[ip->a].number + locals[ip->b].number; break;
            case TA_BC_F64_SUB: locals[ip->dst].number = locals[ip->a].number - locals[ip->b].number; break;
            case TA_BC_F64_MUL: locals[ip->dst].number = locals[ip->a].number * locals[ip->b].number; break;
            case TA_BC_F64_DIV: locals[ip->dst].number = locals[ip->a].number / locals[ip->b].number; break;
            case TA_BC_F64_NEG: locals[ip->dst].number = -locals[ip->a].number; break;
            case TA_BC_F64_CMP: locals[ip->dst].number = ta_arithmetic(ip->c, locals[ip->a].number, locals[ip->b].number); break;
            case TA_BC_I32_ARITH:
                locals[ip->dst].number = ta_integer_value(ta_integer_binary(ip->c, ta_integer_bits(locals[ip->a].number),
                                                                            ta_integer_bits(locals[ip->b].number)));
                break;
            case TA_BC_I32_CMP: {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                locals[ip->dst].number = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                break;
            }
            case TA_BC_I32_EQZ: locals[ip->dst].number = locals[ip->a].number == 0; break;
            case TA_BC_I64_EQ: locals[ip->dst].number = locals[ip->a].bits == locals[ip->b].bits; break;
            case TA_BC_I64_NE: locals[ip->dst].number = locals[ip->a].bits != locals[ip->b].bits; break;
            case TA_BC_I64_OR: locals[ip->dst].bits = locals[ip->a].bits | locals[ip->b].bits; break;
            case TA_BC_I64_EXTEND_I32_U: locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number); break;
            case TA_BC_I32_WRAP_I64: locals[ip->dst].number = ta_integer_value((uint32_t)locals[ip->a].bits); break;
            case TA_BC_F64_CONVERT_I32_S: locals[ip->dst].number = (double)(int32_t)locals[ip->a].number; break;
            case TA_BC_JMP:
                if (ip->c) locals[ip->dst] = locals[ip->a];
                ip = bc + ip->aux;
                continue;
            case TA_BC_JMP_FALSE:
                ip = locals[ip->a].number == 0 ? bc + ip->aux : ip + 1;
                continue;
            case TA_BC_JMP_TRUE:
                ip = locals[ip->a].number != 0 ? bc + ip->aux : ip + 1;
                continue;
            case TA_BC_JMP_I64_CMP: {
                bool equal = locals[ip->a].bits == locals[ip->b].bits;
                bool cond = ip->c == TA_OP_I64_EQ ? equal : !equal;
                ip = cond != (ip->dst != 0) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_JMP_F64_CMP: {
                bool cond = ta_arithmetic(ip->c, locals[ip->a].number, locals[ip->b].number) != 0;
                ip = cond != (ip->dst != 0) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_JMP_I32_CMP: {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                bool cond = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                ip = cond != (ip->dst != 0) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_RETURN:
                call->result = ip->a ? locals[ip->dst] : undefined;
                call->cost = spent;
                return true;
            case TA_BC_VALUE_NUMBER: locals[ip->dst] = ta_pack_value(TA_NUMBER, locals[ip->a].number); break;
            case TA_BC_NUMBER_INT32: locals[ip->dst].number = (double)(int32_t)ta_number_word(locals[ip->a].number); break;
            case TA_BC_VALUE_ADD:
                if (ta_tag_kind(locals[ip->a].bits) != TA_NUMBER || ta_tag_kind(locals[ip->b].bits) != TA_NUMBER) goto bail;
                locals[ip->dst] = ta_pack_value(TA_NUMBER, locals[ip->a].number + locals[ip->b].number);
                break;
            case TA_BC_VALUE_ARITH: {
                if (ta_tag_kind(locals[ip->a].bits) != TA_NUMBER || ta_tag_kind(locals[ip->b].bits) != TA_NUMBER) goto bail;
                int32_t sub = (int32_t)locals[ip->c].number;
                double left = locals[ip->a].number, right = locals[ip->b].number, out;
                if (sub == TA_OP_F64_SUB) out = left - right;
                else if (sub == TA_OP_F64_MUL) out = left * right;
                else if (sub == TA_OP_F64_DIV) out = left / right;
                else if (sub >= TA_OP_I32_AND && sub <= TA_OP_I32_SHR_U) {
                    uint32_t bits = ta_integer_binary((uint8_t)sub, ta_number_word(left), ta_number_word(right));
                    out = sub == TA_OP_I32_SHR_U ? (double)bits : (double)(int32_t)bits;
                } else goto bail;
                locals[ip->dst] = ta_pack_value(TA_NUMBER, out);
                break;
            }
            case TA_BC_VALUE_REL: {
                if (ta_tag_kind(locals[ip->a].bits) != TA_NUMBER || ta_tag_kind(locals[ip->b].bits) != TA_NUMBER) goto bail;
                int32_t sub = (int32_t)locals[ip->c].number;
                if (sub < TA_OP_F64_LT || sub > TA_OP_F64_GE) goto bail;
                locals[ip->dst].number = ta_arithmetic((uint8_t)sub, locals[ip->a].number, locals[ip->b].number);
                break;
            }
            case TA_BC_VALUE_EQUAL: {
                ta_binary64 left = locals[ip->a], right = locals[ip->b];
                uint8_t kind = ta_tag_kind(left.bits);
                if (kind != ta_tag_kind(right.bits)) locals[ip->dst].number = 0;
                else if (kind == TA_NUMBER) locals[ip->dst].number = left.number == right.number;
                else if (left.bits == right.bits && kind != TA_BIGINT) locals[ip->dst].number = 1;
                else if (kind == TA_STRING) {
                    int equal = ta_bc_strings_equal(state, ta_unpack_scalar(left), ta_unpack_scalar(right));
                    if (equal < 0) goto bail;
                    locals[ip->dst].number = (double)equal;
                } else if (kind != TA_BIGINT && kind != TA_VOID && kind != TA_NULL && kind != TA_BOOLEAN) locals[ip->dst].number = 0;
                else if (kind == TA_BOOLEAN && (uint32_t)left.bits <= 1 && (uint32_t)right.bits <= 1) locals[ip->dst].number = 0;
                else goto bail;
                break;
            }
            case TA_BC_STRING_EQUAL: {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                int equal = left == right ? 1 : ta_bc_strings_equal(state, left, right);
                if (equal < 0) goto bail;
                locals[ip->dst].number = (double)equal;
                break;
            }
            case TA_BC_VALUE_TRUTH: {
                ta_binary64 value = locals[ip->a];
                uint8_t kind = ta_tag_kind(value.bits);
                if (kind == TA_NUMBER) locals[ip->dst].number = value.number != 0 && value.number == value.number;
                else if (kind == TA_BOOLEAN && (uint32_t)value.bits <= 1) locals[ip->dst].number = (uint32_t)value.bits != 0;
                else if ((kind == TA_VOID || kind == TA_NULL) && (uint32_t)value.bits == 0) locals[ip->dst].number = 0;
                else if (kind == TA_RECORD && ta_session_object_at(state, (uint32_t)value.bits, TA_OBJECT_RECORD) != NULL)
                    locals[ip->dst].number = 1;
                else goto bail;
                break;
            }
            case TA_BC_VALUE_TYPEOF: {
                unsigned name = ta_type_name(ta_tag_kind(locals[ip->a].bits));
                if (name == TA_NAME_COUNT) goto bail;
                locals[ip->dst].number = (double)(TA_NAME_REFERENCE + (int32_t)name);
                break;
            }
            case TA_BC_VALUE_READ_FIELD: case TA_BC_OBJECT_READ_FIELD: {
                ta_binary64 receiver = locals[ip->a];
                int32_t name = (int32_t)locals[ip->b].number;
                uint32_t ref;
                if (ip->opcode == TA_BC_OBJECT_READ_FIELD) ref = (uint32_t)(int32_t)receiver.number;
                else if (ta_tag_kind(receiver.bits) == TA_RECORD) ref = (uint32_t)receiver.bits;
                else if (ta_tag_kind(receiver.bits) == TA_ARRAY && name == state->module->length_offset && name >= 0) {
                    const ta_array *array = ta_array_at(state, (double)(uint32_t)receiver.bits);
                    if (!array) goto bail;
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                    break;
                } else goto bail;
                ta_field_read read = {.object = ref, .name = name};
                if (!ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) goto bail;
                locals[ip->dst].bits = read.value;
                break;
            }
            case TA_BC_SHAPE_READ: {
                ta_binary64 receiver = locals[ip->a];
                if (ta_tag_kind(receiver.bits) != TA_RECORD) goto bail;
                const ta_object *object = ta_session_object_at(state, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                const uint64_t *field = object ? ta_guarded_own_slot(object->value.ordinary.record,
                    (uint32_t)(int32_t)locals[ip->c].number, (int32_t)locals[ip->b].number) : NULL;
                if (!field || ta_tag_kind(*field) == TA_ACCESSOR) goto bail;
                locals[ip->dst].bits = *field;
                break;
            }
            case TA_BC_CELL_READ: {
                const ta_object *cell = ta_session_object_at(state, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (!cell || cell->value.cell == ta_tag_prefix(0)) goto bail;
                locals[ip->dst].bits = cell->value.cell;
                break;
            }
            case TA_BC_CELL_WRITE: {
                ta_object *cell = ta_session_object_at(state, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (!cell || cell->value.cell == ta_tag_prefix(0) || !call->undo || call->undo->count == TA_CELL_UNDO_LIMIT)
                    goto bail;
                call->undo->entries[call->undo->count++] = (ta_cell_undo){cell, cell->value.cell, call->undo_operation};
                cell->value.cell = locals[ip->b].bits;
                break;
            }
            case TA_BC_CLOSURE_CELL: {
                if (ta_tag_kind(locals[ip->a].bits) != TA_FUNCTION) goto bail;
                const ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(locals[ip->a]));
                uint32_t index = (uint32_t)(int32_t)locals[ip->b].number;
                if (!closure || index >= closure->count) goto bail;
                locals[ip->dst].number = (double)closure->cells[index];
                break;
            }
            case TA_BC_INTRINSIC_BINDING: {
                uint32_t id = (uint32_t)(int32_t)locals[ip->a].number;
                if (state->hot.builtins_patched || id == 0 || id >= TA_NATIVE_COUNT || !ta_initial_binding[id]) goto bail;
                locals[ip->dst] = ta_pack_value(TA_NATIVE, (double)id);
                break;
            }
            case TA_BC_REQUIRE_OBJECT:
                if (!ta_object_type(ta_tag_kind(locals[ip->a].bits))) goto bail;
                locals[ip->dst] = locals[ip->a];
                break;
            case TA_BC_CASE_INDEX: locals[ip->dst].number = ta_number_case_index(locals[ip->a].number, locals[ip->b].number); break;
            case TA_BC_REMAINDER: locals[ip->dst].number = ta_number_remainder(locals[ip->a].number, locals[ip->b].number); break;
            case TA_BC_DEFAULT: {
                uint64_t word = locals[ip->a].bits;
                locals[ip->dst] = word == ta_tag_prefix(TA_VOID) || word == ta_tag_prefix(TA_NULL) ? locals[ip->b] : locals[ip->a];
                break;
            }
            case TA_BC_TO_NUMBER:
                if (ta_tag_kind(locals[ip->a].bits) != TA_NUMBER) goto bail;
                locals[ip->dst] = locals[ip->a];
                break;
            case TA_BC_MAP_GET: case TA_BC_MAP_HAS: {
                const ta_ordered_table *map = ta_table_at(state, locals[ip->a].number, TA_MAP);
                ta_binary64 tagged = locals[ip->b];
                ta_key key = {.type = ta_tag_kind(tagged.bits), .value = ta_unpack_scalar(tagged)};
                if (!map || !ta_make_key(state, &key)) goto bail;
                uint64_t value = ta_tag_prefix(TA_VOID);
                bool present = ta_map_get(map, &key, &value);
                if (ip->opcode == TA_BC_MAP_HAS) locals[ip->dst].number = present;
                else locals[ip->dst].bits = value;
                break;
            }
            case TA_BC_ARRAY_READ: {
                const ta_array *array = ta_array_at(state, locals[ip->a].number);
                if (!array) goto bail;
                uint64_t value = ta_array_element(state, array, locals[ip->b].number);
                if (ta_tag_kind(value) == TA_ACCESSOR) goto bail;
                locals[ip->dst].bits = value;
                break;
            }
            case TA_BC_DISPATCH_CALL: {
                /* A guest callee that is itself fast runs nested; any other call gives up. */
                const ta_tinyscript_module *module = state->module;
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                uint32_t supplied = ip->a;
                ta_binary64 callee = locals[regs[1]];
                if (request->depth + 1u >= TA_FAST_BC_DEPTH || supplied > 4u || !module->plain_dispatch ||
                    ip->aux + 1u != module->dispatch || ta_tag_kind(callee.bits) != TA_FUNCTION) goto bail;
                uint32_t slot = ta_function_target(state, ta_unpack_scalar(callee));
                const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
                if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] <= module->import_count) goto bail;
                const ta_prepared_function *target = &module->functions[table->slots[slot] - 1];
                if (!target->fast_entry || !target->bc_direct || !target->dispatch_match) goto bail;
                ta_binary64 arguments[4];
                for (uint32_t k = 0; k < supplied; ++k) arguments[k] = locals[regs[2u + k]];
                ta_fast_call nested = {.receiver = locals[regs[0]], .callee = callee, .arguments = arguments, .count = supplied,
                                       .budget = call->budget - spent, .undo = call->undo, .undo_operation = call->undo_operation};
                if (!ta_run_fast_bc(state, &(ta_fast_bc_call){target, &nested, request->depth + 1u})) goto bail;
                spent += nested.cost;
                locals[ip->dst] = nested.result;
                break;
            }
            default: goto bail;
        }
        ++ip;
    }
bail:
    if (call->undo) {
        while (call->undo->count > saved_undo) {
            ta_cell_undo entry = call->undo->entries[--call->undo->count];
            entry.cell->value.cell = entry.previous;
        }
    }
    return false;
}

/* Runs a fast_entry function (loop-free block DAG, at most cell writes) in caller-provided
 * stack registers without allocating a frame. */
static inline bool ta_run_fast_inline(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
    if (!fn->fast_entry) return false;
    if (fn->bc_direct) return ta_run_fast_bc(state, &(ta_fast_bc_call){fn, call, 0});
    uint32_t total = fn->type->count;
    uint32_t wanted = total - 4u, count = call->count;
    if (count > wanted) {
        if (!fn->argument_reach || fn->argument_reach - 1u > wanted) return false;
        count = fn->argument_reach - 1u;
    }
    ta_binary64 registers[TA_FAST_REGISTERS];
    registers[0] = call->receiver;
    for (uint32_t i = 0; i < wanted; ++i)
        registers[1 + i] = i < count ? call->arguments[i] : ta_pack_value(TA_VOID, 0);
    registers[wanted + 1] = call->callee;
    registers[wanted + 2] = ta_pack_value(TA_VOID, 0);
    registers[wanted + 3] = (ta_binary64){.number = (double)count};
    for (uint32_t i = total; i < fn->local_count; ++i) registers[i].bits = 0;
    for (uint32_t i = 0; i < fn->constant_count; ++i)
        registers[fn->local_count + TA_REGION_OPERATIONS + i].number = fn->constants[i];
    uint32_t saved_undo = call->undo ? call->undo->count : 0;
    uint32_t pc = 0, spent = 0;
    for (;;) {
        const ta_numeric_block *block = fn->blocks[pc];
        if (!block || spent + block->cost > call->budget) goto bail;
        if (block->extended) {
            if (!ta_fast_block_ops(state, (ta_fast_block){registers, block}, call)) goto bail;
        } else {
            ta_run_numeric_ops(registers, block);
        }
        spent += block->cost;
        if (block->taken == TA_RETURN_TARGET) {
            call->result = registers[block->condition];
            call->cost = spent;
            return true;
        }
        pc = block->next;
        if (block->taken != TA_NO_TARGET && (registers[block->condition].number == 0) == block->branch_on_zero)
            pc = block->taken;
    }
bail:
    if (call->undo) {
        while (call->undo->count > saved_undo) {
            ta_cell_undo entry = call->undo->entries[--call->undo->count];
            entry.cell->value.cell = entry.previous;
        }
    }
    return false;
}

typedef struct {
    ta_binary64 *registers;
    const ta_numeric_block *block;
    uint64_t remaining;
    ta_cell_undo_log *undo;
    uint32_t call_costs[4];
    uint8_t call_operations[4];
    uint32_t call_count;
    uint32_t extra_cost;
} ta_block_run;

/* Runs an extended block's operations: TA_BLOCK_RAN when all ran, else the operation whose guard
 * failed. */
static uint32_t ta_value_registers(ta_tinyscript_executor *state, ta_block_run *run)
{
    ta_binary64 *registers = run->registers;
    const ta_numeric_block *block = run->block;
    for (uint32_t i = 0; i < block->count; ++i) {
        ta_register_op op = block->operations[i];
        double left = registers[op.left].number;
        double right = registers[op.right].number;
        switch (op.opcode) {
            case TA_REG_INTRINSIC_BINDING: {
                uint32_t id = (uint32_t)(int32_t)left;
                if (state->hot.builtins_patched || id >= TA_NATIVE_COUNT || !ta_initial_binding[id]) return i;
                registers[op.destination] = ta_pack_value(TA_NATIVE, id);
                continue;
            }
            case TA_REG_CALL_UNARY: {
                ta_binary64 target = registers[op.left], arg = registers[op.right];
                if (ta_identity_conversion(target, arg)) {
                    registers[op.destination] = arg;
                    continue;
                }
                if (ta_tag_kind(target.bits) == TA_NATIVE && (uint32_t)target.bits == TA_NATIVE_GLOBAL_NUMBER) {
                    uint8_t kind = ta_tag_kind(arg.bits);
                    if (kind == TA_BOOLEAN) { registers[op.destination] = ta_pack_value(TA_NUMBER, (uint32_t)arg.bits ? 1.0 : 0.0); continue; }
                    if (kind == TA_NULL) { registers[op.destination] = ta_pack_value(TA_NUMBER, 0.0); continue; }
                    if (kind == TA_VOID) { registers[op.destination] = ta_pack_value(TA_NUMBER, ta_binary64_nan()); continue; }
                }
                return i;
            }
            case TA_REG_VALUE_ADD:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return i;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left + right);
                continue;
            case TA_REG_VALUE_LT: case TA_REG_VALUE_GT: case TA_REG_VALUE_LE: case TA_REG_VALUE_GE:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return i;
                registers[op.destination].number = op.opcode == TA_REG_VALUE_LT ? left < right : op.opcode == TA_REG_VALUE_GT ?
                    left > right : op.opcode == TA_REG_VALUE_LE ? left <= right : left >= right;
                continue;
            case TA_REG_VALUE_SUBTRACT: case TA_REG_VALUE_MULTIPLY: case TA_REG_VALUE_DIVIDE:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return i;
                registers[op.destination] = ta_pack_value(TA_NUMBER, op.opcode == TA_REG_VALUE_SUBTRACT ? left - right :
                    op.opcode == TA_REG_VALUE_MULTIPLY ? left * right : left / right);
                continue;
            case TA_REG_ARRAY_WRITE: {
                const ta_array *existing = ta_array_at(state, left);
                ta_array *array = existing ? ta_writable_array(state, existing, left) : NULL;
                if (!array || !array->elements.dense || !(right >= 0 && right < array->elements.size) ||
                    (uint32_t)right != right) return i;
                const uint8_t written = ((const uint8_t *)(block->operations + block->count))[i];
                array->elements.values[(uint32_t)right] = registers[written].bits;
                registers[op.destination] = registers[written];
                continue;
            }
            case TA_OP_I64_EQ:
                registers[op.destination].number = registers[op.left].bits == registers[op.right].bits;
                continue;
            case TA_REG_ITER_STEP: {
                const ta_object *obj = ta_iterator_object(state, left);
                if (!obj || obj->value.iterator->mode == TA_ITER_ENTRIES || obj->value.iterator->source == TA_STRING) return i;
                ta_iterator *it = obj->value.iterator;
                if (!ta_iterator_advance(state, it)) return i; /* An index getter's step is the slow one's. */
                registers[op.destination].bits = it->done ? ta_tag_prefix(0) : it->current;
                continue;
            }
            case TA_REG_SHAPE_READ: {
                if (ta_tag_kind(registers[op.left].bits) != TA_RECORD) return i;
                uint32_t ref = (uint32_t)registers[op.left].bits;
                const ta_record *record = ta_record_at(state, ref);
                const uint8_t slot_reg = ((const uint8_t *)(block->operations + block->count))[i];
                const uint64_t *field = record ? ta_guarded_own_slot(record, (uint32_t)(int32_t)registers[slot_reg].number, (int32_t)right) : NULL;
                if (field) {
                    registers[op.destination].bits = *field;
                    continue;
                }
                ta_field_read read = {.object = ref, .name = (int32_t)right};
                if (!ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) return i;
                registers[op.destination].bits = read.value;
                continue;
            }
            case TA_REG_FIELD_READ: case TA_REG_VALUE_FIELD_READ: {
                uint32_t ref;
                if (op.opcode == TA_REG_VALUE_FIELD_READ) {
                    if (ta_tag_kind(registers[op.left].bits) != TA_RECORD) return i;
                    ref = (uint32_t)registers[op.left].bits;
                } else ref = (uint32_t)(int32_t)left;
                ta_field_read read = {.object = ref, .name = (int32_t)right};
                if (!ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) return i;
                registers[op.destination].bits = read.value;
                continue;
            }
            case TA_REG_MAP_GET: case TA_REG_MAP_HAS: {
                const ta_ordered_table *map = ta_table_at(state, left, TA_MAP);
                if (!map) return i;
                ta_binary64 tagged = registers[op.right];
                ta_key key = {.type = ta_tag_kind(tagged.bits), .value = ta_unpack_scalar(tagged)};
                if (!ta_make_key(state, &key)) return i;
                uint64_t value = ta_tag_prefix(TA_VOID);
                bool present = ta_map_get(map, &key, &value);
                if (op.opcode == TA_REG_MAP_HAS) registers[op.destination].number = present;
                else registers[op.destination].bits = value;
                continue;
            }
            case TA_REG_SELECT: {
                const uint8_t *alternatives = (const uint8_t *)(block->operations + block->count);
                registers[op.destination] = registers[left != 0 ? op.right : alternatives[i]];
                continue;
            }
            case TA_REG_ARRAY_NUMBER: case TA_REG_ARRAY_READ: {
                const ta_array *array = ta_array_at(state, left);
                if (!array) return i;
                ta_binary64 value = {.bits = ta_array_element(state, array, right)};
                if (ta_tag_kind(value.bits) == TA_ACCESSOR) return i;
                if (op.opcode == TA_REG_ARRAY_NUMBER && ta_tag_kind(value.bits) != TA_NUMBER) return i;
                registers[op.destination] = value;
                continue;
            }
            case TA_REG_TO_NUMBER:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER) return i;
                registers[op.destination] = registers[op.left];
                continue;
            case TA_REG_TO_INT32: registers[op.destination].number = ta_integer_value(ta_number_word(left)); continue;
            case TA_OP_I32_CLZ: registers[op.destination].number = ta_integer_count(op.opcode, ta_integer_bits(left)); continue;
            case TA_OP_I32_MUL: registers[op.destination].number = ta_integer_value(ta_integer_bits(left) * ta_integer_bits(right)); continue;
            case TA_REG_LOOKUP_RETURN: {
                if (state->frame_count >= TA_FRAME_INLINE) return i;
                const ta_prepared_function *fn = &state->module->functions[(uint32_t)right];
                const ta_instruction *table = &fn->instructions[fn->return_table];
                double key = fn->type->arguments[0] == TA_NUMBER ?
                    ta_number_case_index(left, table[-2].number) : left;
                uint32_t index = ta_integer_bits(key);
                uint32_t target = table->jumps[index < table->argument ? index : table->argument].target;
                registers[op.destination].bits = fn->instructions[target].bits;
                continue;
            }
            case TA_REG_CASE_INDEX: registers[op.destination].number = ta_number_case_index(left, right); continue;
            case TA_REG_REMAINDER: registers[op.destination].number = ta_number_remainder(left, right); continue;
            case TA_REG_BOX_NUMBER: registers[op.destination] = ta_pack_value(TA_NUMBER, left); continue;
            case TA_REG_DEFAULT: {
                uint64_t word = registers[op.left].bits;
                registers[op.destination] = word == ta_tag_prefix(TA_VOID) || word == ta_tag_prefix(TA_NULL)
                    ? registers[op.right] : registers[op.left];
                continue;
            }
            case TA_REG_CLOSURE_CELL: {
                if (ta_tag_kind(registers[op.left].bits) != TA_FUNCTION) return i;
                const ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(registers[op.left]));
                uint32_t index = (uint32_t)(int32_t)right;
                if (!closure || index >= closure->count) return i;
                registers[op.destination].number = closure->cells[index];
                continue;
            }
            case TA_REG_CELL_READ: {
                const ta_object *obj = ta_cell_at(state, left);
                if (!obj || obj->value.cell == ta_tag_prefix(0)) return i;
                registers[op.destination].bits = obj->value.cell;
                continue;
            }
            case TA_REG_CELL_WRITE: {
                ta_object *cell = ta_session_object_at(state, (uint32_t)(int32_t)left, TA_OBJECT_CELL);
                if (!cell || cell->value.cell == ta_tag_prefix(0)) return i;
                if (run->undo) {
                    if (run->undo->count == TA_CELL_UNDO_LIMIT) return i;
                    run->undo->entries[run->undo->count++] = (ta_cell_undo){cell, cell->value.cell, (uint8_t)i};
                }
                cell->value.cell = registers[op.right].bits;
                continue;
            }
            case TA_REG_PACK_WORD:
                registers[op.destination].bits = ta_integer_bits(left) | registers[op.right].bits;
                continue;
            case TA_REG_DISPATCH_1: {
                if (run->call_count == 4) return i;
                ta_binary64 function = registers[op.right];
                if (ta_tag_kind(function.bits) != TA_FUNCTION) return i;
                int32_t raw = (int32_t)function.bits;
                uint32_t slot = 0;
                if (raw >= 0) slot = (uint32_t)raw;
                else {
                    const ta_object *entry = ta_session_object_at(state, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
                    const ta_closure *closure = entry ? entry->value.closure : NULL;
                    if (closure && closure->count == closure->capacity) slot = closure->function;
                }
                const ta_tinyscript_module *module = state->module;
                const ta_instruction *dispatch = module->plain_dispatch;
                if (!dispatch) return i;
                const ta_funcref_table *table = &module->tables[dispatch->table_index];
                if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] == 0) return i;
                uint32_t target = table->slots[slot] - 1;
                if (target < module->import_count) return i;
                const ta_prepared_function *fn = &module->functions[target];
                if (!fn->fast_entry || !fn->dispatch_match) return i;
                uint8_t argument_reg = ((const uint8_t *)(block->operations + block->count))[i];
                ta_binary64 argument = registers[argument_reg];
                uint32_t limit = run->remaining > UINT32_MAX ? UINT32_MAX : (uint32_t)run->remaining;
                ta_fast_call call = {
                    .receiver = registers[op.left], .callee = function, .arguments = &argument, .count = 1,
                    .budget = limit, .undo = run->undo, .undo_operation = (uint8_t)i,
                };
                if (!ta_run_fast_inline(state, fn, &call)) return i;
                run->remaining -= call.cost;
                run->extra_cost += call.cost;
                run->call_costs[run->call_count] = call.cost;
                run->call_operations[run->call_count++] = (uint8_t)i;
                registers[op.destination] = call.result;
                continue;
            }
            case TA_OP_LOCAL_GET: registers[op.destination] = registers[op.left]; continue;
            case TA_OP_I32_EQZ: registers[op.destination].number = left == 0; continue;
            case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST:
                registers[op.destination].number = ta_round_integral(op.opcode, left); continue;
            case TA_OP_F64_NEG: registers[op.destination].number = -left; continue;
            case TA_OP_F64_MIN: case TA_OP_F64_MAX:
                registers[op.destination].number = ta_extremum(op.opcode, left, right);
                continue;
            default: registers[op.destination].number = ta_arithmetic(op.opcode, left, right); continue;
        }
    }
    return TA_BLOCK_RAN;
}

/* Where a block whose guard failed at `failed` goes on as instructions: its first instruction
 * (cost 0) when that is the first expression's, else the failed expression's. */
static __attribute__((noinline, cold)) ta_block_resume ta_block_failed(const ta_numeric_block *block, uint32_t failed)
{
    const ta_block_resume *resume = ta_block_resumes(block);
    uint32_t r = block->resume_count;
    while (r > 0 && resume[r - 1].first > failed) --r;
    return r > 0 ? resume[r - 1] : (ta_block_resume){.position = TA_NO_TARGET};
}

static __attribute__((noinline)) uint64_t ta_run_blocks(ta_tinyscript_executor *state, ta_frame *frame, uint64_t budget)
{
    const ta_numeric_block *const *blocks = frame->function->blocks;
    ta_binary64 *registers = frame->locals;
    uint32_t pc = frame->position;
    uint64_t remaining = budget;
    const ta_numeric_block *block;
    uint32_t failed = TA_BLOCK_RAN;
    ta_cell_undo_log undo = {0};
    ta_block_run run = {0};
    while ((block = blocks[pc]) != NULL && block->cost <= remaining) {
        if (block->extended) {
            undo.count = 0;
            run = (ta_block_run){.registers = registers, .block = block, .remaining = remaining - block->cost, .undo = &undo};
            failed = ta_value_registers(state, &run);
            if (__builtin_expect(failed != TA_BLOCK_RAN, 0)) break;
            remaining -= run.extra_cost;
            if (block->taken == TA_TABLE_TARGET) {
                const ta_instruction *table = &frame->function->instructions[block->next];
                uint32_t index = ta_integer_bits(registers[block->condition].number);
                pc = table->jumps[index < table->argument ? index : table->argument].target;
                remaining -= block->cost;
                continue;
            }
        } else {
            ta_run_numeric_ops(registers, block);
        }
        if (block->taken == TA_RETURN_TARGET) {
            ta_binary64 value = registers[block->condition];
            if (state->frame_count > 1 && !frame->return_mode && !frame->truth_result &&
                state->frame_count != state->initializing) {
                remaining -= block->cost;
                state->hot.value_count = frame->value_base;
                ta_pop_frame(state);
                state->hot.values[state->hot.value_count++] = value;
                return budget - remaining;
            }
            remaining -= block->cost - 1;
            frame->position = block->next;
            state->hot.values[state->hot.value_count++] = value;
            return budget - remaining;
        }
        remaining -= block->cost;
        pc = block->next;
        if (block->taken != TA_NO_TARGET && (registers[block->condition].number == 0) == block->branch_on_zero)
            pc = block->taken;
    }
    if (__builtin_expect(failed != TA_BLOCK_RAN, 0)) {
        /* The guarded expression that failed runs as instructions, after the ones before it. */
        ta_block_resume resume = ta_block_failed(block, failed);
        uint32_t resume_first = resume.position != TA_NO_TARGET ? resume.first : 0;
        while (undo.count > 0 && undo.entries[undo.count - 1].operation >= resume_first) {
            ta_cell_undo entry = undo.entries[--undo.count];
            entry.cell->value.cell = entry.previous;
        }
        if (resume.position != TA_NO_TARGET) {
            pc = resume.position;
            remaining -= resume.cost;
            for (uint32_t c = 0; c < run.call_count; ++c)
                if (run.call_operations[c] < resume_first) remaining -= run.call_costs[c];
        }
    }
    frame->position = pc;
    return budget - remaining;
}

bool ta_run_fast_function(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
    return ta_run_fast_inline(state, fn, call);
}

/* Tries to run a TA_OP_DISPATCH_CALL whose callee is a fast_entry register-block DAG without
 * allocating a frame; returns the fuel spent (0 when the call falls through to ta_step). */
static uint64_t ta_try_fast_dispatch(ta_tinyscript_executor *state, uint32_t callee_index, uint64_t remaining)
{
    const ta_tinyscript_module *module = state->module;
    const ta_instruction *call = module->plain_dispatch;
    uint32_t width = module->functions[callee_index].type->count;
    if (state->hot.value_count < width || remaining <= 1) return 0;
    ta_binary64 *window = state->hot.values + state->hot.value_count - width;
    ta_binary64 function = window[1];
    if (ta_tag_kind(function.bits) != TA_FUNCTION) return 0;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(function));
    const ta_funcref_table *table = &module->tables[call->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] == 0) return 0;
    uint32_t target = table->slots[slot] - 1;
    if (target < module->import_count) return 0;
    const ta_prepared_function *fn = &module->functions[target];
    if (!fn->fast_entry || !fn->dispatch_match) return 0;
    uint32_t supplied = (uint32_t)(int32_t)window[width - 1].number;
    uint32_t limit = remaining - 1 > UINT32_MAX ? UINT32_MAX : (uint32_t)(remaining - 1);
    ta_cell_undo_log undo = {0};
    ta_fast_call fast = {.receiver = window[0], .callee = function, .arguments = window + 2, .count = supplied,
                         .budget = limit, .undo = &undo};
    if (!ta_run_fast_function(state, fn, &fast)) return 0;
    state->hot.value_count -= width - 1;
    window[0] = fast.result;
    return (uint64_t)fast.cost + 1;
}

typedef struct {
    ta_binary64 *window;
    uint32_t supplied;
    uint32_t arity;
} ta_padded_frame;

static bool ta_start_frame_padded(ta_tinyscript_executor *invocation, const ta_prepared_function *function,
                                  ta_padded_frame call)
{
    ta_frame *frame = ta_push_frame(invocation, function->frame_width);
    if (frame == NULL) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    frame->function = function;
    frame->position = 0;
    frame->generator = 0;
    frame->truth_result = false;
    frame->in_bc = false;
    frame->return_mode = TA_RETURN_PLAIN;
    uint32_t base = invocation->hot.value_count -= call.supplied + 2u;
    frame->value_base = base;
    ta_binary64 *locals = frame->locals;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    locals[0] = call.window[0];
    for (uint32_t i = 0; i < call.supplied; ++i) locals[1 + i] = call.window[2 + i];
    for (uint32_t i = call.supplied; i < call.arity; ++i) locals[1 + i] = undef;
    locals[call.arity + 1] = call.window[1];
    locals[call.arity + 2] = undef;
    locals[call.arity + 3].number = (double)call.supplied;
    uint32_t param_count = call.arity + 4u;
    for (uint32_t i = param_count; i < function->root_count; ++i) locals[i].bits = 0;
    if (function->constant_count != 0) {
        ta_binary64 *dst = locals + function->const_base;
        const double *src = function->constants;
        for (uint32_t i = 0; i < function->constant_count; ++i) dst[i].number = src[i];
    }
    return true;
}

typedef struct {
    uint64_t remaining;
    uint64_t spent;
    uint32_t pad;
    uint32_t supplied;
} ta_padded_dispatch;

/* Executes a fused [I64_CONST(undefined) * pad, I32_CONST(supplied), TA_OP_DISPATCH_CALL] sequence
 * without pushing or shifting the undefined padding slots on the operand stack. */
static bool ta_dispatch_padded(ta_tinyscript_executor *state, const ta_instruction *dispatch_op,
                               ta_padded_dispatch *call)
{
    const ta_tinyscript_module *module = state->module;
    uint32_t callee_index = dispatch_op->argument;
    uint32_t width = module->functions[callee_index].type->count;
    uint32_t arity = width - 3u;
    uint32_t supplied = call->supplied;
    uint32_t used = supplied + 2u;
    bool plain = callee_index + 1u == module->dispatch && module->plain_dispatch != NULL;
    if (plain && state->hot.value_count >= used && state->hot.value_count - used + arity + 4u <= TA_VALUE_DEPTH) {
        ta_binary64 *window = state->hot.values + state->hot.value_count - used;
        ta_binary64 function = window[1];
        uint8_t kind = ta_tag_kind(function.bits);
        if (kind == TA_FUNCTION) {
            const ta_instruction *indirect = module->plain_dispatch;
            uint32_t slot = ta_function_target(state, ta_unpack_scalar(function));
            const ta_funcref_table *table = &module->tables[indirect->table_index];
            if (slot >= TA_FIRST_GUEST_SLOT && slot < table->length && table->slots[slot] != 0) {
                uint32_t target = table->slots[slot] - 1;
                if (target >= module->import_count) {
                    const ta_prepared_function *fn = &module->functions[target];
                    if (fn->dispatch_match) {
                        if (fn->fast_entry && call->remaining > 1) {
                            uint32_t limit = call->remaining - 1 > UINT32_MAX ? UINT32_MAX : (uint32_t)(call->remaining - 1);
                            ta_cell_undo_log undo;
                            undo.count = 0;
                            ta_fast_call fast = {.receiver = window[0], .callee = function, .arguments = window + 2,
                                                 .count = supplied, .budget = limit, .undo = &undo};
                            if (ta_run_fast_function(state, fn, &fast)) {
                                state->hot.value_count -= supplied + 1u;
                                window[0] = fast.result;
                                call->spent = (uint64_t)fast.cost;
                                return true;
                            }
                        }
                        return ta_start_frame_padded(state, fn, (ta_padded_frame){window, supplied, arity});
                    }
                }
            }
        } else if (kind == TA_NATIVE && module->plain_native_dispatch) {
            uint32_t id = (uint32_t)function.bits;
            if (id != 0 && id < TA_NATIVE_COUNT && id != TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) {
                bool hooked = false;
                for (uint8_t i = 0; i < module->dispatch_hook_count; ++i)
                    if (module->dispatch_hook_natives[i] == id) { hooked = true; break; }
                if (!hooked)
                    return ta_call_native(state, (ta_native_frame){supplied, false, false, false});
            }
        }
    }
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    for (uint32_t k = 0; k < call->pad; ++k)
        if (!ta_push_slot(state, undef)) return false;
    if (!ta_push(state, (double)supplied)) return false;
    if (plain) return ta_step(state, ta_frame_top(state), dispatch_op);
    /* The dispatch with a hook before it, or the native frame import a program without guest call
     * targets calls in its place. */
    if (callee_index < module->import_count) return ta_step_intrinsic(state, callee_index);
    if (ta_start_frame(state, &module->functions[callee_index])) return true;
    state->hot.status = TA_TINYSCRIPT_LIMIT;
    return false;
}

/* The session's status and pending error as one word: a run that starts with a session to go on
 * and no error pending reads it once. */
static inline uint64_t ta_entry_word(const ta_hot_state *hot)
{
    _Static_assert(offsetof(ta_hot_state, pending_error) == offsetof(ta_hot_state, status) + sizeof hot->status &&
                   sizeof hot->status + sizeof hot->pending_error == sizeof(uint64_t), "status, then pending_error");
    uint64_t word;
    __builtin_memcpy(&word, &hot->status, sizeof word);
    return word;
}

static inline uint64_t ta_yield_word(void)
{
    const uint32_t pair[2] = {TA_TINYSCRIPT_YIELD, 0};
    uint64_t word;
    __builtin_memcpy(&word, pair, sizeof word);
    return word;
}

/* The native that paused in an earlier run finishes first (d-native-fuel): the steps it took, or
 * the run's whole fuel when it pauses again or ends the run with an error no handler takes. */
static __attribute__((noinline)) uint64_t ta_resume_paused(ta_tinyscript_executor *invocation, uint64_t fuel)
{
    if (!fuel) return 0;
    invocation->hot.pending_error = 0;
    uint64_t spent = 0;
    if (!ta_native_resume(invocation) &&
        (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel))) return fuel;
    return fuel - invocation->native.journal.fuel;
}

typedef struct {
    uint64_t spent;
    uint64_t fuel;
    bool step_wasm;
} ta_bc_run;

typedef enum {
    TA_BC_STEP_CONTINUE = 0,
    TA_BC_STEP_RELOAD = 1,
    TA_BC_STEP_EXIT = 2
} ta_bc_step_result;

typedef struct {
    ta_frame *frame;
    const ta_bc_op *ip;
    uint64_t remaining;
    uint64_t fuel;
} ta_bc_step;

typedef struct {
    uint32_t depth;
    uint16_t stack_map;
} ta_bc_stack_slice;

static inline void ta_bc_push_below(ta_tinyscript_executor *invocation, const ta_frame *frame, ta_bc_stack_slice slice)
{
    if (slice.depth == 0) return;
    ta_binary64 *dst = invocation->hot.values + frame->value_base;
    const ta_binary64 *locals = frame->locals;
    const ta_prepared_function *fn = frame->function;
    if (slice.stack_map == 0xffffu) {
        ta_copy(dst, locals + fn->local_count, (size_t)slice.depth * sizeof(ta_binary64));
        return;
    }
    const uint8_t *map = fn->bc_stack_maps + slice.stack_map;
    for (uint32_t k = 0; k < slice.depth; ++k) dst[k] = locals[map[k]];
}

static __attribute__((noinline)) void ta_bc_materialize(ta_tinyscript_executor *invocation, ta_frame *frame, uint32_t rpc)
{
    const ta_prepared_function *fn = frame->function;
    const ta_bc_meta info = fn->bc_meta[rpc];
    ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.entry_depth, info.stack_map});
    invocation->hot.value_count = frame->value_base + info.entry_depth;
    frame->position = info.wasm_pc;
}

static const uint64_t TA_ARRAY_LENGTH_MARK = UINT64_MAX;

static inline bool ta_bc_static_string(int32_t name)
{
    return name >= 0 || name < TA_ERROR_NAME_REFERENCE;
}

static bool ta_bc_chain_has_proxy(const ta_tinyscript_executor *invocation, ta_binary64 parent)
{
    for (unsigned depth = 0; depth < 16u; ++depth) {
        uint8_t kind = ta_tag_kind(parent.bits);
        if (kind == 0 || kind == TA_NULL) return false;
        if (kind == TA_PROXY) return true;
        if (kind == TA_RECORD) {
            const ta_record *record = ta_record_at(invocation, (double)(uint32_t)parent.bits);
            if (!record) return true;
            parent = record->prototype;
        } else if (kind == TA_ARRAY) {
            const ta_array *array = ta_array_at(invocation, (double)(uint32_t)parent.bits);
            if (!array) return true;
            parent = array->prototype;
            if (parent.bits == 0) {
                if (!invocation->hot.root) return false;
                parent = invocation->hot.root->prototype;
            }
        } else {
            return true;
        }
    }
    return true;
}

typedef struct {
    uint8_t opcode;
    ta_binary64 first;
    ta_binary64 second;
    ta_binary64 result;
} ta_bc_cache_outcome;

static void ta_bc_cache_array_or_native(ta_tinyscript_executor *invocation, ta_binary64 receiver,
                                        const ta_bc_cache_outcome *outcome)
{
    int32_t name = outcome->opcode == TA_BC_VALUE_READ_FIELD
        ? (int32_t)outcome->second.number : (int32_t)outcome->second.bits;
    uint8_t receiver_kind = ta_tag_kind(receiver.bits);
    if (receiver_kind == TA_NATIVE && !invocation->hot.builtins_patched &&
        ta_tag_kind(outcome->result.bits) == TA_NATIVE &&
        name >= 0 && (uint32_t)name < TA_LINKED_BASE) {
        uint32_t native_id = (uint32_t)receiver.bits;
        uint32_t slot = ((native_id * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
        invocation->native_fields[slot].native = native_id;
        invocation->native_fields[slot].name = name;
        invocation->native_fields[slot].value = outcome->result.bits;
    } else if (receiver_kind == TA_ARRAY && ta_bc_static_string(name)) {
        const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
        if (array == NULL) return;
        ta_string_view view;
        uint32_t slot = ta_array_cache_index(name);
        if (ta_string_view_at(invocation, (double)name, &view) &&
            ta_equals_ascii(view.units, ta_text("length"))) {
            invocation->hot.array_fields[slot].epoch = invocation->hot.field_epoch;
            invocation->hot.array_fields[slot].name = name;
            invocation->hot.array_fields[slot].value = TA_ARRAY_LENGTH_MARK;
        } else if (array->elements.dense && array->prototype.bits == 0 &&
                   ta_tag_kind(outcome->result.bits) == TA_NATIVE &&
                   !ta_has_guest_accessors(invocation)) {
            uint32_t array_proto = invocation->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE];
            if (array_proto != 0 && ta_bc_chain_has_proxy(invocation, ta_pack_value(TA_ARRAY, (double)array_proto)))
                return;
            if (invocation->hot.root != NULL && ta_bc_chain_has_proxy(invocation, invocation->hot.root->prototype))
                return;
            invocation->hot.array_fields[slot].epoch = invocation->hot.field_epoch;
            invocation->hot.array_fields[slot].name = name;
            invocation->hot.array_fields[slot].value = outcome->result.bits;
        }
    }
}

/* Remembers, by element type, that a typed array's prototype reads "length" through
 * %TypedArray%.prototype's intrinsic getter: the first own "length" on its chain is that accessor.
 * The getter's call leaves the register loop, so the read's slow path never sees its result: the
 * fast path asks here when it misses. */
static __attribute__((noinline, cold)) void ta_bc_cache_typed_length(ta_tinyscript_executor *invocation, const ta_byte_box *box)
{
    ta_key length;
    if (!ta_property_key(invocation, ta_pack_value(TA_STRING, invocation->module->length_offset), &length)) return;
    ta_binary64 link = box->ordinary.prototype;
    while (ta_tag_kind(link.bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(invocation, (uint32_t)link.bits);
        if (record == NULL || record->indices != TA_INDICES_NONE) return;
        ta_own_source source = {0};
        ta_record_own_source(record, &source);
        for (uint32_t slot = 0; slot < source.named + source.slots; ++slot) {
            ta_map_pair pair = ta_own_slot(&source, slot);
            if (!ta_same_property(&pair.key, &length)) continue;
            ta_accessor_descriptor accessor;
            if (ta_tag_kind(pair.value) != TA_ACCESSOR || !ta_accessor_pair(invocation, pair.value, &accessor) ||
                accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_LENGTH).bits) return;
            invocation->hot.typed_lengths[box->type].prototype = (uint32_t)box->ordinary.prototype.bits;
            invocation->hot.typed_lengths[box->type].epoch = invocation->hot.field_epoch;
            return;
        }
        link = record->prototype;
    }
}

static __attribute__((noinline)) void ta_bc_cache_slow_result(ta_tinyscript_executor *invocation,
                                                              const ta_bc_cache_outcome *outcome)
{
    if (outcome->opcode == TA_BC_VALUE_READ_FIELD) {
        ta_bc_cache_array_or_native(invocation, outcome->first, outcome);
    } else if (outcome->opcode == TA_BC_PROPERTY_READ) {
        uint8_t receiver_kind = ta_tag_kind(outcome->first.bits);
        uint8_t key_kind = ta_tag_kind(outcome->second.bits);
        if (key_kind == TA_STRING && (receiver_kind == TA_ARRAY || receiver_kind == TA_NATIVE)) {
            ta_bc_cache_array_or_native(invocation, outcome->first, outcome);
            return;
        }
        if (receiver_kind != TA_RECORD) return;
        uint32_t ref = (uint32_t)outcome->first.bits;
        const ta_record *record = ta_record_at(invocation, (double)ref);
        if (record == NULL || ta_typed_indices(record)) return;
        if (key_kind == TA_SYMBOL) {
            int32_t symbol = (int32_t)outcome->second.bits;
            if (symbol < 0 && symbol >= -64 && record->field_count == 0 &&
                ta_tag_kind(record->prototype.bits) == TA_RECORD &&
                !ta_has_guest_accessors(invocation) &&
                !ta_bc_chain_has_proxy(invocation, record->prototype) &&
                ta_tag_kind(outcome->result.bits) != TA_ACCESSOR) {
                uint32_t proto_ref = (uint32_t)record->prototype.bits;
                if (proto_ref != 0) {
                    ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(proto_ref, symbol)];
                    cached->object = proto_ref;
                    cached->name = symbol;
                    cached->value = outcome->result.bits;
                }
            }
            return;
        }
        if (key_kind != TA_STRING) return;
        int32_t name = (int32_t)outcome->second.bits;
        if (!ta_bc_static_string(name)) return;
        ta_key key;
        if (!ta_property_key(invocation, outcome->second, &key)) return;
        if (record->field_count == TA_RECORD_SHAPED) {
            const ta_record_shape *shape = record->compact.shape;
            uint32_t found_slot = ta_shape_find(shape, &key);
            if (found_slot < shape->count) {
                if (ta_tag_kind(ta_field_value(record, found_slot)) != TA_ACCESSOR) {
                    uint32_t identity = shape->identity;
                    uint32_t slot_index = ta_layout_cache_index(identity, name);
                    invocation->layout_fields[slot_index].layout = identity;
                    invocation->layout_fields[slot_index].name = name;
                    invocation->layout_fields[slot_index].slot = found_slot;
                    invocation->layout_fields[slot_index].epoch = invocation->layout_epoch;
                }
                return;
            }
        }
        if (ref != 0 && !ta_has_guest_accessors(invocation) &&
            !ta_bc_chain_has_proxy(invocation, record->prototype) &&
            ta_tag_kind(outcome->result.bits) != TA_ACCESSOR &&
            key.type == TA_STRING && !ta_equals_ascii(key.tail, ta_text("length")) &&
            !ta_equals_ascii(key.tail, ta_text("lastIndex"))) {
            uint32_t cache_ref = (record->field_count == 0 && ta_tag_kind(record->prototype.bits) == TA_RECORD &&
                                  (uint32_t)record->prototype.bits != 0)
                ? (uint32_t)record->prototype.bits : ref;
            ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(cache_ref, name)];
            cached->object = cache_ref;
            cached->name = name;
            cached->value = outcome->result.bits;
        }
    } else if (outcome->opcode == TA_BC_PROPERTY_WRITE) {
        if (ta_tag_kind(outcome->first.bits) != TA_RECORD || ta_tag_kind(outcome->second.bits) != TA_STRING) return;
        int32_t name = (int32_t)outcome->second.bits;
        if (!ta_bc_static_string(name)) return;
        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)outcome->first.bits, TA_OBJECT_RECORD);
        if (obj == NULL) return;
        const ta_record *record = obj->value.ordinary.record;
        if (record->field_count != TA_RECORD_SHAPED || ta_typed_indices(record)) return;
        ta_key key;
        if (!ta_property_key(invocation, outcome->second, &key)) return;
        const ta_record_shape *shape = record->compact.shape;
        uint32_t found_slot = ta_shape_find(shape, &key);
        if (found_slot < shape->count && ta_tag_kind(ta_field_value(record, found_slot)) != TA_ACCESSOR) {
            uint32_t identity = shape->identity;
            uint32_t slot_index = ta_layout_cache_index(identity, name);
            invocation->layout_fields[slot_index].layout = identity;
            invocation->layout_fields[slot_index].name = name;
            invocation->layout_fields[slot_index].slot = found_slot;
            invocation->layout_fields[slot_index].epoch = invocation->layout_epoch;
        }
    } else if (outcome->opcode == TA_BC_PROPERTY_HAS) {
        if (ta_tag_kind(outcome->second.bits) != TA_RECORD || ta_tag_kind(outcome->first.bits) != TA_STRING) return;
        int32_t name = (int32_t)outcome->first.bits;
        if (!ta_bc_static_string(name)) return;
        uint32_t ref = (uint32_t)outcome->second.bits;
        const ta_record *record = ta_record_at(invocation, (double)ref);
        if (record == NULL || ta_typed_indices(record) ||
            ta_bc_chain_has_proxy(invocation, record->prototype)) return;
        uint32_t slot = ta_has_cache_index(ref, name);
        invocation->hot.has_fields[slot].object = ref;
        invocation->hot.has_fields[slot].epoch = invocation->hot.field_epoch;
        invocation->hot.has_fields[slot].name = name;
        invocation->hot.has_fields[slot].present = outcome->result.number != 0 ? 1u : 0u;
    }
}

static inline bool ta_bc_op_writes_dst(const ta_tinyscript_module *module, const ta_bc_op *op)
{
    if (op->opcode == TA_BC_DISPATCH_CALL || op->opcode == TA_BC_SCALAR) return true;
    if (op->opcode == TA_BC_CALL_GUEST || op->opcode == TA_BC_CALL_INTRINSIC || op->opcode == TA_BC_CALL_INDIRECT)
        return (op->c & 0x80u) != 0;
    return op->opcode >= TA_BC_VALUE_NUMBER && op->opcode < TA_BC_CALL_INTRINSIC &&
           module->functions[op->aux].type->result != TA_VOID;
}

static __attribute__((noinline)) ta_bc_step_result ta_bc_intrinsic_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    bool direct = fn->bc_direct;
    const ta_bc_meta info = direct ? (ta_bc_meta){0} : fn->bc_meta[rpc];
    uint32_t base_depth = direct ? 0u : info.base_depth;
    uint64_t step_cost = direct ? (step->remaining < ip->cost ? step->remaining : (uint64_t)ip->cost)
                                : (uint64_t)info.throw_delta + 1u;
    ta_binary64 *locals = frame->locals;
    const ta_type *type = invocation->module->functions[ip->aux].type;
    uint32_t argc = type->count;
    bool has_res = type->result != TA_VOID;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + base_depth + argc > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    if (!direct) ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.base_depth, info.stack_map});
    ta_binary64 *dst_args = invocation->hot.values + base + base_depth;
    if (ip->opcode == TA_BC_SHAPE_WRITE || ip->opcode == TA_BC_SHAPE_LITERAL ||
        (ip->opcode == TA_BC_CALL_INTRINSIC && argc > 2u)) {
        const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) dst_args[k] = locals[regs[k]];
    } else {
        if (argc >= 1u) dst_args[0] = locals[ip->a];
        if (argc >= 2u) dst_args[1] = locals[ip->b];
        if (argc >= 3u) dst_args[2] = locals[ip->c];
    }
    invocation->hot.value_count = base + base_depth + argc;
    uint32_t expected_pc = direct ? rpc + 1u : (uint32_t)info.wasm_pc + (uint32_t)info.throw_delta + 1u;
    frame->position = expected_pc;
    uint32_t saved_frames = invocation->frame_count;
    bool ok = ta_step_intrinsic(invocation, ip->aux);
    if (!ok) {
        uint64_t spent = step->fuel - step->remaining + step_cost;
        if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, step->fuel)) {
            step->remaining = step->fuel - spent;
            return TA_BC_STEP_EXIT;
        }
        step->remaining = step->fuel - spent;
        return invocation->hot.status == TA_TINYSCRIPT_YIELD ? TA_BC_STEP_RELOAD : TA_BC_STEP_EXIT;
    }
    if (invocation->hot.status != TA_TINYSCRIPT_YIELD) {
        step->remaining -= step_cost;
        return TA_BC_STEP_EXIT;
    }
    if (__builtin_expect(invocation->frame_count != saved_frames || frame != ta_frame_top(invocation) ||
                         frame->function != fn || frame->locals != locals || frame->position != expected_pc, 0)) {
        step->remaining -= step_cost;
        return TA_BC_STEP_RELOAD;
    }
    if (has_res) {
        ta_binary64 first = locals[ip->a];
        ta_binary64 second = locals[ip->b];
        ta_binary64 res = invocation->hot.values[--invocation->hot.value_count];
        locals[ip->dst] = res;
        if (ip->opcode == TA_BC_VALUE_READ_FIELD || ip->opcode == TA_BC_PROPERTY_READ ||
            ip->opcode == TA_BC_PROPERTY_WRITE || ip->opcode == TA_BC_PROPERTY_HAS) {
            ta_bc_cache_outcome outcome = {.opcode = ip->opcode, .first = first, .second = second, .result = res};
            ta_bc_cache_slow_result(invocation, &outcome);
        }
    }
    invocation->hot.value_count = base;
    step->remaining -= direct ? step_cost : ip->cost;
    return TA_BC_STEP_CONTINUE;
}

static __attribute__((noinline)) int ta_bc_strings_equal(const ta_tinyscript_executor *invocation, double left_ref, double right_ref)
{
    ta_string_view left_view, right_view;
    if (!ta_string_view_at(invocation, left_ref, &left_view) ||
        !ta_string_view_at(invocation, right_ref, &right_view)) return -1;
    return left_view.units.length == right_view.units.length && ta_equal(left_view.units, right_view.units);
}

static __attribute__((noinline)) bool ta_bc_string_to_uint(const ta_tinyscript_executor *invocation, ta_binary64 arg, double *out)
{
    ta_string_view view;
    if (!ta_string_view_at(invocation, ta_unpack_scalar(arg), &view)) return false;
    size_t byte_length = view.units.length;
    if (byte_length < 2u || byte_length > 30u) return false;
    const uint8_t *data = view.units.data;
    uint64_t value = 0;
    for (size_t at = 0; at < byte_length; at += 2u) {
        if (data[at + 1u] != 0 || data[at] < '0' || data[at] > '9') return false;
        value = value * 10u + (uint64_t)(data[at] - '0');
    }
    *out = (double)value;
    return true;
}

static __attribute__((noinline)) bool ta_bc_array_push_grow(ta_tinyscript_executor *invocation, ta_array *array, uint64_t value)
{
    ta_arena *arena = &invocation->hot.managed;
    if (array->elements.capacity > UINT32_MAX / 2) return false;
    uint32_t capacity = array->elements.capacity ? array->elements.capacity * 2u : 8u;
    if (capacity > ta_arena_room(arena) / sizeof *array->elements.values) return false;
    uint64_t *values = ta_allocate(arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t));
    if (values == NULL) return false;
    if (array->elements.size != 0)
        ta_copy(values, array->elements.values, (size_t)array->elements.size * sizeof *values);
    array->elements.values = values;
    array->elements.capacity = capacity;
    values[array->length] = value;
    array->elements.used = array->elements.size = ++array->length;
    return true;
}

static __attribute__((noinline)) bool ta_bc_string_length(const ta_tinyscript_executor *invocation, ta_binary64 receiver, double *out)
{
    ta_string_view view;
    if (!ta_string_view_at(invocation, ta_unpack_scalar(receiver), &view)) return false;
    *out = (double)(view.units.length / 2u);
    return true;
}

typedef struct { ta_binary64 target, key, value, result; } ta_bc_ternary_op;

static bool ta_bc_plain_prototype_check(const ta_tinyscript_executor *invocation, ta_binary64 prototype, const ta_key *key)
{
    if (ta_tag_kind(prototype.bits) == TA_NULL) return false;
    if (prototype.bits == ta_pack_value(TA_RECORD, 0).bits) {
        ta_binary64 word = ta_pack_value(TA_VOID, 0);
        return ta_inherited_method(invocation, (ta_property_reference){TA_RECORD, key}, &word);
    }
    const ta_record *root = invocation->hot.root;
    if (root && prototype.bits == ta_record_ref(root).bits && ta_tag_kind(root->prototype.bits) == TA_NULL) {
        uint64_t ignored = 0;
        return ta_record_own(root, key, &ignored);
    }
    return true;
}

static bool ta_bc_plain_prototype_known(const ta_tinyscript_executor *invocation, ta_binary64 prototype)
{
    if (ta_tag_kind(prototype.bits) == TA_NULL || prototype.bits == ta_pack_value(TA_RECORD, 0).bits) return true;
    const ta_record *root = invocation->hot.root;
    return root && prototype.bits == ta_record_ref(root).bits && ta_tag_kind(root->prototype.bits) == TA_NULL;
}

static __attribute__((noinline)) bool ta_bc_object_keys(ta_tinyscript_executor *invocation, ta_binary64 target, ta_binary64 *out)
{
    ta_hot_state *hot = &invocation->hot;
    if (__builtin_expect(hot->importing_data ||
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->collect_below), 0))
        return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)target.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    const ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE) return false;
    uint32_t max_count = record->field_count == TA_RECORD_TABLE ? record->properties.size
        : record->field_count == TA_RECORD_SHAPED ? record->compact.shape->count : record->field_count;
    size_t need = sizeof(ta_array) + (size_t)max_count * sizeof(uint64_t) + sizeof(ta_object) + 64u;
    if (hot->managed.capacity - hot->managed.used < need ||
        (hot->free_head == 0 && hot->object_count >= TA_IMAGE_BASE - 1u)) return false;
    size_t saved_used = hot->managed.used;
    uint64_t *values = max_count ? ta_allocate(&hot->managed, (size_t)max_count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (max_count && values == NULL) { hot->managed.used = saved_used; return false; }
    uint32_t count = 0;
    if (record->field_count == TA_RECORD_TABLE) {
        const ta_key_entry *entries = record->properties.entries;
        for (uint32_t i = 0; i < record->properties.used; ++i) {
            const ta_key *k = &entries[i].key;
            if (!k->type || k->hidden || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    } else if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        for (uint32_t i = 0; i < shape->count; ++i) {
            const ta_key *k = &shape->keys[i];
            if (!k->type || k->hidden || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    } else {
        for (uint32_t i = 0; i < record->field_count; ++i) {
            const ta_key *k = &record->fields[i].key;
            if (!k->type || k->hidden || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    }
    ta_array *array = ta_allocate(&hot->managed, sizeof *array, _Alignof(ta_array));
    if (array == NULL) { hot->managed.used = saved_used; return false; }
    *array = (ta_array){.length = count,
        .elements = {.mapped = true, .dense = true, .size = count, .used = count, .capacity = max_count, .values = values}};
    uint32_t id = hot->free_head;
    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array};
    *out = ta_pack_value(TA_ARRAY, (double)id);
    return true;
}

static __attribute__((noinline)) bool ta_bc_reflect_has(ta_tinyscript_executor *invocation, ta_bc_binary_op *op)
{
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)op->left.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    const ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE) return false;
    ta_key key;
    if (!ta_property_key(invocation, op->right, &key)) return false;
    uint64_t val = 0;
    if (ta_record_own(record, &key, &val)) {
        op->result = ta_pack_value(TA_BOOLEAN, 1);
        return true;
    }
    if (!ta_bc_plain_prototype_known(invocation, record->prototype)) return false;
    op->result = ta_pack_value(TA_BOOLEAN, ta_bc_plain_prototype_check(invocation, record->prototype, &key) ? 1 : 0);
    return true;
}

static __attribute__((noinline)) bool ta_bc_reflect_get(ta_tinyscript_executor *invocation, ta_bc_binary_op *op)
{
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)op->left.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    const ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE) return false;
    ta_key key;
    if (!ta_property_key(invocation, op->right, &key)) return false;
    uint64_t val = 0;
    if (ta_record_own(record, &key, &val)) {
        if (ta_tag_kind(val) == TA_ACCESSOR) return false;
        op->result.bits = val;
        return true;
    }
    if (!ta_bc_plain_prototype_known(invocation, record->prototype)) return false;
    if (ta_bc_plain_prototype_check(invocation, record->prototype, &key)) return false;
    op->result = ta_pack_value(TA_VOID, 0);
    return true;
}

static __attribute__((noinline)) bool ta_bc_reflect_set(ta_tinyscript_executor *invocation, ta_bc_ternary_op *op)
{
    ta_hot_state *hot = &invocation->hot;
    if (__builtin_expect(hot->importing_data || hot->has_guest_accessors ||
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->collect_below) ||
        hot->managed.capacity - hot->managed.used < 2048u, 0))
        return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)op->target.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE || record->nonextensible || record->has_own_accessors || record->is_prototype)
        return false;
    ta_key key;
    if (!ta_property_key(invocation, op->key, &key)) return false;
    const ta_key *stored = ta_own_key(record, &key);
    ta_map_pair pair = {.key = key, .value = op->value.bits};
    if (stored != NULL) {
        if (stored->read_only) return false;
        uint64_t existing = 0;
        if (ta_record_own(record, &key, &existing) && ta_tag_kind(existing) == TA_ACCESSOR) return false;
        if (!ta_record_store(record, &pair, (ta_store_mode){&hot->managed, false})) return false;
    } else {
        if (!ta_bc_plain_prototype_known(invocation, record->prototype)) return false;
        if (ta_bc_plain_prototype_check(invocation, record->prototype, &key)) return false;
        if (!ta_put_data_field(invocation, record, &pair)) return false;
    }
    ta_invalidate_record_fields(invocation, record);
    op->result = ta_pack_value(TA_BOOLEAN, 1);
    return true;
}

static __attribute__((noinline)) bool ta_bc_reflect_delete(ta_tinyscript_executor *invocation, ta_bc_binary_op *op)
{
    ta_hot_state *hot = &invocation->hot;
    if (__builtin_expect(hot->importing_data ||
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->collect_below) ||
        hot->managed.capacity - hot->managed.used < 1024u, 0))
        return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)op->left.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE || record->is_prototype) return false;
    ta_key key;
    if (!ta_property_key(invocation, op->right, &key)) return false;
    const ta_key *stored = ta_own_key(record, &key);
    if (stored == NULL) {
        op->result = ta_pack_value(TA_BOOLEAN, 1);
        return true;
    }
    if (stored->permanent) {
        op->result = ta_pack_value(TA_BOOLEAN, 0);
        return true;
    }
    if (!ta_remove_own_record(invocation, record, &key)) return false;
    op->result = ta_pack_value(TA_BOOLEAN, 1);
    return true;
}

static __attribute__((noinline)) ta_bc_step_result ta_bc_guest_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    bool direct = fn->bc_direct;
    const ta_bc_meta info = direct ? (ta_bc_meta){0} : fn->bc_meta[rpc];
    uint32_t base_depth = direct ? 0u : info.base_depth;
    ta_binary64 *locals = frame->locals;
    uint32_t argc = ip->c & 0x7fu;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + base_depth + argc > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    if (!direct) ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.base_depth, info.stack_map});
    ta_binary64 *dst_args = invocation->hot.values + base + base_depth;
    if (argc > 2u) {
        const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) dst_args[k] = locals[regs[k]];
    } else {
        if (argc >= 1u) dst_args[0] = locals[ip->a];
        if (argc >= 2u) dst_args[1] = locals[ip->b];
    }
    invocation->hot.value_count = base + base_depth + argc;
    frame->position = direct ? rpc + 1u : (uint32_t)info.wasm_pc + (uint32_t)ip->cost;
    step->remaining -= direct && step->remaining < ip->cost ? step->remaining : ip->cost;
    if (!ta_start_frame(invocation, &invocation->module->functions[ip->aux])) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    return TA_BC_STEP_RELOAD;
}

static __attribute__((noinline)) ta_bc_step_result ta_bc_dispatch_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    bool direct = fn->bc_direct;
    const ta_bc_meta info = direct ? (ta_bc_meta){0} : fn->bc_meta[rpc];
    uint32_t base_depth = direct ? 0u : info.base_depth;
    ta_binary64 *locals = frame->locals;
    uint32_t used = (uint32_t)ip->a + 2u;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + base_depth + used > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    if (!direct) ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.base_depth, info.stack_map});
    ta_binary64 *dst_args = invocation->hot.values + base + base_depth;
    const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
    for (uint32_t k = 0; k < used; ++k) dst_args[k] = locals[regs[k]];
    invocation->hot.value_count = base + base_depth + used;
    uint32_t expected_pc = direct ? rpc + 1u : (uint32_t)info.wasm_pc + (uint32_t)ip->cost;
    frame->position = expected_pc;
    uint32_t saved_frames = invocation->frame_count;
    step->remaining -= direct && step->remaining < ip->cost ? step->remaining : ip->cost;
    uint32_t pad = invocation->module->functions[ip->aux].type->count - 3u - (uint32_t)ip->a;
    ta_padded_dispatch call = {.remaining = step->remaining + 1u, .spent = 0, .pad = pad, .supplied = ip->a};
    ta_instruction synthetic = {.opcode = TA_OP_DISPATCH_CALL, .argument = ip->aux};
    const ta_instruction *dispatch_op = direct ? &synthetic : &fn->instructions[(uint32_t)info.wasm_pc + (uint32_t)info.throw_delta];
    bool ok = ta_dispatch_padded(invocation, dispatch_op, &call);
    step->remaining = call.spent <= step->remaining ? step->remaining - call.spent : 0;
    if (!ok) {
        uint64_t spent = step->fuel - step->remaining;
        if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, step->fuel)) {
            step->remaining = step->fuel - spent;
            return TA_BC_STEP_EXIT;
        }
        step->remaining = step->fuel - spent;
        return invocation->hot.status == TA_TINYSCRIPT_YIELD ? TA_BC_STEP_RELOAD : TA_BC_STEP_EXIT;
    }
    if (invocation->hot.status != TA_TINYSCRIPT_YIELD) return TA_BC_STEP_EXIT;
    if (invocation->frame_count == saved_frames && frame == ta_frame_top(invocation) &&
        frame->function == fn && frame->locals == locals && frame->position == expected_pc) {
        locals[ip->dst] = invocation->hot.values[--invocation->hot.value_count];
        invocation->hot.value_count = base;
        return TA_BC_STEP_CONTINUE;
    }
    return TA_BC_STEP_RELOAD;
}

/* TA_BC_CALL_INDIRECT: the arguments and the slot onto the value stack, then the table call as
 * WebAssembly's call_indirect makes it; a guest callee's frame returns its result to dst. */
static ta_bc_step_result ta_bc_indirect_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    ta_binary64 *locals = frame->locals;
    uint32_t argc = ip->c & 0x7fu;
    uint32_t base = frame->value_base;
    uint64_t step_cost = step->remaining < ip->cost ? step->remaining : (uint64_t)ip->cost;
    if (__builtin_expect(base + argc > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    ta_binary64 *dst_args = invocation->hot.values + base;
    if (argc > 2u) {
        const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) dst_args[k] = locals[regs[k]];
    } else {
        dst_args[0] = locals[ip->a];
        if (argc >= 2u) dst_args[1] = locals[ip->b];
    }
    invocation->hot.value_count = base + argc;
    frame->position = rpc + 1u;
    uint32_t saved_frames = invocation->frame_count;
    ta_instruction call = {.opcode = TA_OP_CALL_INDIRECT, .argument = ip->aux};
    if (!ta_step(invocation, frame, &call)) {
        uint64_t spent = step->fuel - step->remaining + step_cost;
        if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, step->fuel)) {
            step->remaining = step->fuel - spent;
            return TA_BC_STEP_EXIT;
        }
        step->remaining = step->fuel - spent;
        return invocation->hot.status == TA_TINYSCRIPT_YIELD ? TA_BC_STEP_RELOAD : TA_BC_STEP_EXIT;
    }
    step->remaining -= step_cost;
    if (invocation->hot.status != TA_TINYSCRIPT_YIELD) return TA_BC_STEP_EXIT;
    if (invocation->frame_count != saved_frames || frame != ta_frame_top(invocation) ||
        frame->locals != locals || frame->position != rpc + 1u) return TA_BC_STEP_RELOAD;
    if (ip->c & 0x80u) locals[ip->dst] = invocation->hot.values[--invocation->hot.value_count];
    invocation->hot.value_count = base;
    return TA_BC_STEP_CONTINUE;
}

/* TA_BC_SCALAR: the operator as the stack machine's step runs it, on the operands' registers. False
 * when it trapped. */
static bool ta_bc_scalar(ta_tinyscript_executor *invocation, ta_frame *frame, const ta_bc_op *ip)
{
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + 2u > TA_VALUE_DEPTH, 0)) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    ta_binary64 *values = invocation->hot.values;
    values[base] = frame->locals[ip->a];
    if (ip->aux == 2u) values[base + 1u] = frame->locals[ip->b];
    invocation->hot.value_count = base + ip->aux;
    ta_instruction scalar = {.opcode = ip->c};
    if (!ta_step(invocation, frame, &scalar)) return false;
    frame->locals[ip->dst] = values[base];
    invocation->hot.value_count = base;
    return true;
}

/* The operators the register loop leaves to the stack machine's step, out of its way: TA_BC_SCALAR
 * and TA_BC_CALL_INDIRECT. */
static __attribute__((noinline)) ta_bc_step_result ta_bc_rare_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    if (step->ip->opcode == TA_BC_CALL_INDIRECT) return ta_bc_indirect_slow(invocation, step);
    ta_frame *frame = step->frame;
    uint64_t step_cost = step->remaining < step->ip->cost ? step->remaining : (uint64_t)step->ip->cost;
    step->remaining -= step_cost;
    if (__builtin_expect(ta_bc_scalar(invocation, frame, step->ip), 1)) return TA_BC_STEP_CONTINUE;
    frame->position = (uint32_t)(step->ip - frame->function->bc) + 1u;
    invocation->hot.value_count = frame->value_base;
    return TA_BC_STEP_EXIT;
}

/* Whole-function register bytecode loop: runs 8-byte register instructions directly on
 * frame->locals[] with all hot pointers (ip, bc, locals, remaining, invocation) in registers. */
static __attribute__((noinline)) void ta_run_bc(ta_tinyscript_executor *invocation, ta_bc_run *run)
{
    uint64_t fuel = run->fuel;
    uint64_t credit = invocation->fuel_credit;
    invocation->fuel_credit = 0;
    uint64_t remaining = (fuel - run->spent) + credit;
    ta_frame *frame = ta_frame_top(invocation);
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *bc = fn->bc;
    ta_binary64 *locals = frame->locals;
    const ta_bc_op *ip = bc + (fn->bc_direct ? frame->position : fn->wasm_to_bc[frame->position]);
    if (invocation->hot.value_count > frame->value_base) {
        if (fn->bc_direct) {
            ta_binary64 returned = invocation->hot.values[invocation->hot.value_count - 1u];
            invocation->hot.value_count = frame->value_base;
            if (frame->position > 0 && ta_bc_op_writes_dst(invocation->module, &bc[frame->position - 1u]))
                locals[bc[frame->position - 1u].dst] = returned;
        } else {
            uint32_t depth = invocation->hot.value_count - frame->value_base;
            ta_binary64 *dst = locals + fn->local_count;
            const ta_binary64 *src = invocation->hot.values + frame->value_base;
            for (uint32_t k = 0; k < depth; ++k) dst[k] = src[k];
            invocation->hot.value_count = frame->value_base;
        }
    }
    for (; remaining != 0;) {
        uint64_t cost = ip->cost;
        if (__builtin_expect(remaining < cost, 0)) {
            if (fn->bc_direct) {
                invocation->fuel_credit = (uint32_t)remaining;
                frame->position = (uint32_t)(ip - bc);
                run->spent = fuel;
                run->step_wasm = false;
                return;
            }
            goto bailout_wasm;
        }
        switch (ip->opcode) {
            case TA_BC_NOP:
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_MOV: {
                ta_binary64 val = locals[ip->a];
                locals[ip->dst] = val;
                if (ip->c) locals[ip->b] = val;
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_CONST:
                locals[ip->dst].number = fn->pool[ip->aux];
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_PACK_WORD:
                locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number) | locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_GLOBAL_GET:
                locals[ip->dst] = invocation->globals[ip->aux - 1u];
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_GLOBAL_SET:
                invocation->globals[ip->aux - 1u] = locals[ip->a];
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_GLOBAL_INIT_GET:
                if (__builtin_expect(invocation->globals[ip->a - 1u].number != 0, 1)) {
                    locals[ip->dst] = invocation->globals[ip->aux - 1u];
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (fn->bc_direct) {
                    frame->position = (uint32_t)(ip - bc) + 1u;
                    invocation->hot.value_count = frame->value_base;
                    ta_language_error(invocation, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
                    uint64_t spent = fuel - remaining + cost;
                    if (!ta_dispatch_error(invocation, &spent, fuel)) {
                        run->spent = spent;
                        run->step_wasm = false;
                        return;
                    }
                    remaining = fuel - spent;
                    goto reload_bc;
                }
                goto bailout_wasm;
            case TA_BC_I32_EQZ:
                locals[ip->dst].number = locals[ip->a].number == 0;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_I64_EXTEND_I32_U:
                locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number);
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_I32_WRAP_I64:
                locals[ip->dst].number = ta_integer_value((uint32_t)locals[ip->a].bits);
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_CONVERT_I32_S:
                locals[ip->dst].number = (double)(int32_t)locals[ip->a].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_NEG:
                locals[ip->dst].number = -locals[ip->a].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_ADD:
                locals[ip->dst].number = locals[ip->a].number + locals[ip->b].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_SUB:
                locals[ip->dst].number = locals[ip->a].number - locals[ip->b].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_MUL:
                locals[ip->dst].number = locals[ip->a].number * locals[ip->b].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_DIV:
                locals[ip->dst].number = locals[ip->a].number / locals[ip->b].number;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_I64_EQ:
                locals[ip->dst].number = locals[ip->a].bits == locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_I64_NE:
                locals[ip->dst].number = locals[ip->a].bits != locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_I64_OR:
                locals[ip->dst].bits = locals[ip->a].bits | locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_F64_CMP: {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                uint8_t sub = ip->c;
                bool res = sub == TA_OP_F64_EQ ? left == right : sub == TA_OP_F64_NE ? left != right :
                    sub == TA_OP_F64_LT ? left < right : sub == TA_OP_F64_GT ? left > right :
                    sub == TA_OP_F64_LE ? left <= right : left >= right;
                locals[ip->dst].number = res;
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_I32_ARITH: {
                uint32_t left = ta_integer_bits(locals[ip->a].number), right = ta_integer_bits(locals[ip->b].number);
                uint32_t out = 0;
                switch (ip->c) {
                    case TA_OP_I32_ADD: out = left + right; break;
                    case TA_OP_I32_SUB: out = left - right; break;
                    case TA_OP_I32_MUL: out = left * right; break;
                    case TA_OP_I32_AND: out = left & right; break;
                    case TA_OP_I32_OR: out = left | right; break;
                    case TA_OP_I32_XOR: out = left ^ right; break;
                    case TA_OP_I32_SHL: out = left << (right & 31u); break;
                    case TA_OP_I32_SHR_S: out = (uint32_t)((int32_t)left >> (right & 31u)); break;
                    case TA_OP_I32_SHR_U: out = left >> (right & 31u); break;
                    default: break;
                }
                locals[ip->dst].number = ta_integer_value(out);
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_I32_CMP: {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                bool res = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                locals[ip->dst].number = res;
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_JMP:
                if (ip->c) locals[ip->dst] = locals[ip->a];
                remaining -= cost;
                ip = bc + ip->aux;
                continue;
            case TA_BC_JMP_FALSE:
                remaining -= cost;
                ip = locals[ip->a].number == 0 ? bc + ip->aux : ip + 1;
                continue;
            case TA_BC_JMP_TRUE:
                remaining -= cost;
                ip = locals[ip->a].number != 0 ? bc + ip->aux : ip + 1;
                continue;
            case TA_BC_JMP_I64_CMP: {
                bool cond = ip->c == TA_OP_I64_EQ ? locals[ip->a].bits == locals[ip->b].bits
                                                  : locals[ip->a].bits != locals[ip->b].bits;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_JMP_F64_CMP: {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                uint8_t sub = ip->c;
                bool cond = sub == TA_OP_F64_EQ ? left == right : sub == TA_OP_F64_NE ? left != right :
                    sub == TA_OP_F64_LT ? left < right : sub == TA_OP_F64_GT ? left > right :
                    sub == TA_OP_F64_LE ? left <= right : left >= right;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_JMP_I32_CMP: {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                bool cond = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                continue;
            }
            case TA_BC_BR_TABLE: {
                const ta_instruction *tbl = &fn->instructions[ip->aux];
                uint32_t index = ta_integer_bits(locals[ip->a].number);
                const ta_jump *jump = &tbl->jumps[index < tbl->argument ? index : tbl->argument];
                remaining -= cost;
                ip = bc + fn->wasm_to_bc[jump->target];
                continue;
            }
            case TA_BC_RETURN:
                if (invocation->frame_count > 1 && frame->return_mode == TA_RETURN_PLAIN &&
                    !frame->truth_result && invocation->frame_count != invocation->initializing) {
                    bool has_res = ip->a != 0;
                    ta_binary64 value = has_res ? locals[ip->dst] : (ta_binary64){0};
                    uint32_t base = frame->value_base;
                    if (!has_res || base < TA_VALUE_DEPTH) {
                        if (has_res) invocation->hot.values[base++] = value;
                        invocation->hot.value_count = base;
                        ta_pop_frame(invocation);
                        remaining -= cost;
                        goto reload_bc;
                    }
                }
                if (fn->bc_direct) {
                    bool has_res = ip->a != 0;
                    uint32_t base = frame->value_base;
                    if (has_res && base >= TA_VALUE_DEPTH) {
                        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                        run->spent = fuel - remaining;
                        run->step_wasm = false;
                        return;
                    }
                    if (has_res) invocation->hot.values[base++] = locals[ip->dst];
                    invocation->hot.value_count = base;
                    remaining -= cost;
                    /* A Proxy trap's result can be refused: the TypeError unwinds from here. */
                    if (!ta_leave_frame(invocation) && invocation->hot.pending_error) {
                        uint64_t spent = fuel - remaining;
                        if (!ta_dispatch_error(invocation, &spent, fuel)) {
                            run->spent = spent;
                            run->step_wasm = false;
                            return;
                        }
                        remaining = fuel - spent;
                    }
                    goto reload_bc;
                }
                goto bailout_wasm;
            case TA_BC_VALUE_NUMBER:
                locals[ip->dst] = ta_pack_value(TA_NUMBER, locals[ip->a].number);
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_NUMBER_INT32:
                locals[ip->dst].number = (double)(int32_t)ta_number_word(locals[ip->a].number);
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_VALUE_ADD: {
                ta_binary64 left = locals[ip->a], right = locals[ip->b];
                uint8_t lkind = ta_tag_kind(left.bits), rkind = ta_tag_kind(right.bits);
                if (lkind == TA_NUMBER && rkind == TA_NUMBER) {
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, left.number + right.number);
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if ((lkind == TA_STRING || rkind == TA_STRING) &&
                    !(invocation->hot.managed.spill != NULL &&
                      invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->collect_below) &&
                    !invocation->hot.importing_data && invocation->hot.value_count < TA_VALUE_DEPTH) {
                    ta_bc_binary_op add_op = {.left = left, .right = right};
                    int done = ta_bc_string_add(invocation, &add_op);
                    if (done > 0) {
                        locals[ip->dst] = add_op.result;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                    if (done < 0) {
                        run->spent = fuel - remaining;
                        run->step_wasm = false;
                        return;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_VALUE_ARITH:
                if (ta_tag_kind(locals[ip->a].bits) == TA_NUMBER && ta_tag_kind(locals[ip->b].bits) == TA_NUMBER) {
                    int32_t sub = (int32_t)locals[ip->c].number;
                    double left = locals[ip->a].number, right = locals[ip->b].number, out;
                    if (sub == TA_OP_F64_SUB) out = left - right;
                    else if (sub == TA_OP_F64_MUL) out = left * right;
                    else if (sub == TA_OP_F64_DIV) out = left / right;
                    else if (sub >= TA_OP_I32_AND && sub <= TA_OP_I32_SHR_U) {
                        uint32_t bits = ta_integer_binary((uint8_t)sub, ta_number_word(left), ta_number_word(right));
                        out = sub == TA_OP_I32_SHR_U ? (double)bits : (double)(int32_t)bits;
                    } else goto slow_intrinsic;
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, out);
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            case TA_BC_VALUE_REL:
                if (ta_tag_kind(locals[ip->a].bits) == TA_NUMBER && ta_tag_kind(locals[ip->b].bits) == TA_NUMBER) {
                    int32_t sub = (int32_t)locals[ip->c].number;
                    double left = locals[ip->a].number, right = locals[ip->b].number;
                    bool res;
                    if (sub == TA_OP_F64_LT) res = left < right;
                    else if (sub == TA_OP_F64_GT) res = left > right;
                    else if (sub == TA_OP_F64_LE) res = left <= right;
                    else if (sub == TA_OP_F64_GE) res = left >= right;
                    else goto slow_intrinsic;
                    locals[ip->dst].number = res;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            case TA_BC_VALUE_EQUAL: {
                ta_binary64 left = locals[ip->a], right = locals[ip->b];
                uint8_t l_kind = ta_tag_kind(left.bits), r_kind = ta_tag_kind(right.bits);
                if (l_kind != r_kind) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (l_kind == TA_NUMBER) {
                    locals[ip->dst].number = left.number == right.number;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (left.bits == right.bits && l_kind != TA_BIGINT) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (l_kind == TA_STRING) {
                    int eq = ta_bc_strings_equal(invocation, ta_unpack_scalar(left), ta_unpack_scalar(right));
                    if (eq >= 0) {
                        locals[ip->dst].number = (double)eq;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                } else if (l_kind != TA_BIGINT && l_kind != TA_VOID && l_kind != TA_NULL && l_kind != TA_BOOLEAN) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    continue;
                } else if (l_kind == TA_BOOLEAN && (uint32_t)left.bits <= 1 && (uint32_t)right.bits <= 1) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_STRING_EQUAL: {
                double left_ref = locals[ip->a].number, right_ref = locals[ip->b].number;
                if (left_ref == right_ref) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                int eq = ta_bc_strings_equal(invocation, left_ref, right_ref);
                if (eq >= 0) {
                    locals[ip->dst].number = (double)eq;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_VALUE_TYPEOF: {
                unsigned name = ta_type_name(ta_tag_kind(locals[ip->a].bits));
                if (__builtin_expect(name != TA_NAME_COUNT, 1)) {
                    locals[ip->dst].number = (double)(TA_NAME_REFERENCE + (int32_t)name);
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_VALUE_TRUTH: {
                ta_binary64 val = locals[ip->a];
                uint8_t kind = ta_tag_kind(val.bits);
                if (kind == TA_NUMBER) {
                    locals[ip->dst].number = val.number != 0 && val.number == val.number;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (kind == TA_BOOLEAN && (uint32_t)val.bits <= 1) {
                    locals[ip->dst].number = (uint32_t)val.bits != 0;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if ((kind == TA_VOID || kind == TA_NULL) && (uint32_t)val.bits == 0) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (kind == TA_RECORD && ta_session_object_at(invocation, (uint32_t)val.bits, TA_OBJECT_RECORD) != NULL) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_VALUE_READ_FIELD: {
                ta_binary64 receiver = locals[ip->a];
                uint8_t rkind = ta_tag_kind(receiver.bits);
                int32_t name = (int32_t)locals[ip->b].number;
                if (rkind == TA_RECORD) {
                    uint32_t ref = (uint32_t)receiver.bits;
                    const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                    if (obj != NULL) {
                        const ta_record *record = obj->value.ordinary.record;
                        if (record->field_count == TA_RECORD_SHAPED) {
                            uint32_t identity = record->compact.shape->identity;
                            uint32_t slot_index = ta_layout_cache_index(identity, name);
                            if (invocation->layout_fields[slot_index].layout == identity &&
                                invocation->layout_fields[slot_index].name == name &&
                                ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                                uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                    locals[ip->dst].bits = val;
                                    remaining -= cost;
                                    ++ip;
                                    continue;
                                }
                            }
                        } else if (record->field_count < TA_RECORD_TABLE) {
                            for (uint32_t k = 0; k < record->field_count; ++k) {
                                const ta_map_pair *field = &record->fields[k];
                                if (field->key.type == TA_STRING && (int32_t)field->key.value == name &&
                                    __builtin_expect(ta_tag_kind(field->value) != TA_ACCESSOR, 1)) {
                                    locals[ip->dst].bits = field->value;
                                    remaining -= cost;
                                    ++ip;
                                    goto next_bc_op;
                                }
                            }
                            /* A typed array's length, while its chain reads it through the intrinsic getter. */
                            if (record->field_count == 0 && ta_typed_indices(record) && name == invocation->module->length_offset) {
                                const ta_byte_box *box = (const ta_byte_box *)record;
                                if (invocation->hot.typed_lengths[box->type].epoch != invocation->hot.field_epoch ||
                                    invocation->hot.typed_lengths[box->type].prototype != (uint32_t)record->prototype.bits)
                                    ta_bc_cache_typed_length(invocation, box);
                                if (invocation->hot.typed_lengths[box->type].epoch == invocation->hot.field_epoch &&
                                    invocation->hot.typed_lengths[box->type].prototype == (uint32_t)record->prototype.bits &&
                                    ta_tag_kind(record->prototype.bits) == TA_RECORD) {
                                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)(box->bytes.length / ta_element_size(box->type)));
                                    remaining -= cost;
                                    ++ip;
                                    continue;
                                }
                            }
                        }
                    }
                    const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(ref, name)];
                    if (ref != 0 && cached->object == ref && cached->name == name &&
                        __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                        locals[ip->dst].bits = cached->value;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                } else if (rkind == TA_ARRAY) {
                    const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
                    if (array != NULL) {
                        if (name == invocation->module->length_offset && name >= 0) {
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                        uint32_t slot = ta_array_cache_index(name);
                        if (invocation->hot.array_fields[slot].epoch == invocation->hot.field_epoch &&
                            invocation->hot.array_fields[slot].name == name) {
                            uint64_t cached_value = invocation->hot.array_fields[slot].value;
                            if (cached_value == TA_ARRAY_LENGTH_MARK) {
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                            if (array->elements.dense && array->prototype.bits == 0) {
                                locals[ip->dst].bits = cached_value;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                } else if (rkind == TA_NATIVE && !invocation->hot.builtins_patched) {
                    uint32_t nid = (uint32_t)receiver.bits;
                    uint32_t slot = ((nid * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
                    if (invocation->native_fields[slot].native == nid && invocation->native_fields[slot].name == name &&
                        invocation->native_fields[slot].value != 0) {
                        locals[ip->dst].bits = invocation->native_fields[slot].value;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                } else if (rkind == TA_STRING && name == invocation->module->length_offset && name >= 0) {
                    double string_length;
                    if (ta_bc_string_length(invocation, receiver, &string_length)) {
                        locals[ip->dst] = ta_pack_value(TA_NUMBER, string_length);
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            next_bc_op:
                continue;
            }
            case TA_BC_OBJECT_READ_FIELD: {
                uint32_t ref = (uint32_t)(int32_t)locals[ip->a].number;
                int32_t name = (int32_t)locals[ip->b].number;
                const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                if (obj != NULL) {
                    const ta_record *record = obj->value.ordinary.record;
                    if (record->field_count == TA_RECORD_SHAPED) {
                        uint32_t identity = record->compact.shape->identity;
                        uint32_t slot_index = ta_layout_cache_index(identity, name);
                        if (invocation->layout_fields[slot_index].layout == identity &&
                            invocation->layout_fields[slot_index].name == name &&
                            ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                            uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                            if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                locals[ip->dst].bits = val;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                }
                const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(ref, name)];
                if (ref != 0 && cached->object == ref && cached->name == name &&
                    __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                    locals[ip->dst].bits = cached->value;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_SHAPE_READ: {
                ta_binary64 receiver = locals[ip->a];
                if (ta_tag_kind(receiver.bits) == TA_RECORD) {
                    uint32_t ref = (uint32_t)receiver.bits;
                    int32_t name = (int32_t)locals[ip->b].number;
                    uint32_t slot = (uint32_t)(int32_t)locals[ip->c].number;
                    const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                    if (obj != NULL) {
                        /* ta_guarded_own_slot's guard on a shaped record, inline: the slot's key is the
                         * name and its value is plain data (tag 0 is a raw getter). */
                        const ta_record *record = obj->value.ordinary.record;
                        if (__builtin_expect(record->field_count == TA_RECORD_SHAPED && slot < record->compact.shape->count, 1)) {
                            const ta_key *key = &record->compact.shape->keys[slot];
                            uint64_t value = ta_field_value(record, slot);
                            if (__builtin_expect(key->type == TA_STRING && key->value == name && ta_tag_kind(value) != 0 &&
                                                 ta_tag_kind(value) != TA_ACCESSOR, 1)) {
                                locals[ip->dst].bits = value;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                            goto slow_intrinsic;
                        }
                        const uint64_t *field = ta_guarded_own_slot(record, slot, name);
                        if (field != NULL && __builtin_expect(ta_tag_kind(*field) != TA_ACCESSOR, 1)) {
                            locals[ip->dst].bits = *field;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_SHAPE_WRITE: {
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                ta_binary64 receiver = locals[regs[0]];
                if (ta_tag_kind(receiver.bits) == TA_RECORD &&
                    (uint32_t)receiver.bits != invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT]) {
                    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                    if (obj != NULL) {
                        int32_t name = (int32_t)locals[regs[1]].number;
                        uint32_t slot = (uint32_t)(int32_t)locals[regs[2]].number;
                        ta_binary64 value = locals[regs[3]];
                        ta_record *record = ta_writable_record(invocation, obj->value.ordinary.record);
                        uint64_t *field = record != NULL ? ta_guarded_writable_slot(record, slot, name) : NULL;
                        if (field != NULL) {
                            *field = value.bits;
                            ta_invalidate_record_fields(invocation, record);
                            locals[ip->dst] = value;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_CELL_READ: {
                const ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                    locals[ip->dst].bits = cell->value.cell;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_CELL_WRITE: {
                ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                    cell->value.cell = locals[ip->b].bits;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_CLOSURE_CELL: {
                ta_binary64 fn_val = locals[ip->a];
                if (ta_tag_kind(fn_val.bits) == TA_FUNCTION) {
                    const ta_closure *closure = ta_closure_at(invocation, ta_unpack_scalar(fn_val));
                    uint32_t index = (uint32_t)(int32_t)locals[ip->b].number;
                    if (__builtin_expect(closure != NULL && index < closure->count, 1)) {
                        locals[ip->dst].number = (double)closure->cells[index];
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_INTRINSIC_BINDING:
                if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                    uint32_t id = (uint32_t)(int32_t)locals[ip->a].number;
                    if (__builtin_expect(id != 0 && id < TA_NATIVE_COUNT && ta_initial_binding[id], 1)) {
                        locals[ip->dst] = ta_pack_value(TA_NATIVE, (double)id);
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            case TA_BC_STATIC_ORIGINAL:
                if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                    uint32_t index = (uint32_t)(int32_t)locals[ip->a].number;
                    if (__builtin_expect(index != 0 && index < sizeof ta_static_functions / sizeof ta_static_functions[0], 1)) {
                        locals[ip->dst].number = 1.0;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            case TA_BC_GLOBAL_OBJECT: {
                uint32_t global_id = invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT];
                if (__builtin_expect(global_id != 0, 1)) {
                    locals[ip->dst].number = (double)global_id;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_REQUIRE_OBJECT:
                if (__builtin_expect(ta_object_type(ta_tag_kind(locals[ip->a].bits)), 1)) {
                    locals[ip->dst] = locals[ip->a];
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            case TA_BC_RESUME_KIND:
                locals[ip->dst].number = (double)invocation->resume_kind;
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_DISPATCH_SLOT: {
                ta_binary64 value = locals[ip->a];
                uint8_t kind = ta_tag_kind(value.bits);
                if (kind == TA_FUNCTION) {
                    uint32_t target = ta_function_target(invocation, ta_unpack_scalar(value));
                    if (target != 0) {
                        locals[ip->dst].number = (double)target;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                } else if (kind == TA_NATIVE) {
                    uint32_t slot = (uint32_t)value.bits;
                    if (slot != 0 && slot < TA_NATIVE_COUNT) {
                        locals[ip->dst].number = 1.0;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_CASE_INDEX:
                locals[ip->dst].number = ta_number_case_index(locals[ip->a].number, locals[ip->b].number);
                remaining -= cost;
                ++ip;
                continue;
            case TA_BC_MODULE_INITIALIZED:
                if (__builtin_expect(locals[ip->a].number != 0, 1)) {
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            case TA_BC_PROPERTY_READ: {
                ta_binary64 receiver = locals[ip->a], key = locals[ip->b];
                uint8_t rkind = ta_tag_kind(receiver.bits);
                uint8_t kkind = ta_tag_kind(key.bits);
                if (rkind == TA_ARRAY) {
                    if (kkind == TA_NUMBER) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_ARRAY);
                        if (obj != NULL) {
                            const ta_array *array = obj->value.array;
                            double d = key.number;
                            if (d >= 0 && d < (double)array->elements.used) {
                                uint32_t element_index = (uint32_t)d;
                                if ((double)element_index == d &&
                                    (array->elements.dense
                                        ? element_index < array->elements.size
                                        : (array->elements.entries[element_index].key.type == TA_NUMBER &&
                                           array->elements.entries[element_index].key.value == d))) {
                                    uint64_t val = array->elements.values[element_index];
                                    if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                        locals[ip->dst].bits = val;
                                        remaining -= cost;
                                        ++ip;
                                        continue;
                                    }
                                }
                            }
                        }
                    } else if (kkind == TA_STRING) {
                        int32_t name = (int32_t)key.bits;
                        const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
                        if (array != NULL) {
                            if (name == invocation->module->length_offset && name >= 0) {
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                            uint32_t slot = ta_array_cache_index(name);
                            if (invocation->hot.array_fields[slot].epoch == invocation->hot.field_epoch &&
                                invocation->hot.array_fields[slot].name == name) {
                                uint64_t cached_value = invocation->hot.array_fields[slot].value;
                                if (cached_value == TA_ARRAY_LENGTH_MARK) {
                                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                    remaining -= cost;
                                    ++ip;
                                    continue;
                                }
                                if (array->elements.dense && array->prototype.bits == 0) {
                                    locals[ip->dst].bits = cached_value;
                                    remaining -= cost;
                                    ++ip;
                                    continue;
                                }
                            }
                        }
                    }
                } else if (rkind == TA_NATIVE && kkind == TA_STRING && !invocation->hot.builtins_patched) {
                    int32_t name = (int32_t)key.bits;
                    uint32_t nid = (uint32_t)receiver.bits;
                    uint32_t slot = ((nid * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
                    if (invocation->native_fields[slot].native == nid && invocation->native_fields[slot].name == name &&
                        invocation->native_fields[slot].value != 0) {
                        locals[ip->dst].bits = invocation->native_fields[slot].value;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                } else if (rkind == TA_RECORD && kkind == TA_STRING) {
                    int32_t name = (int32_t)key.bits;
                    if (ta_bc_static_string(name)) {
                        uint32_t ref = (uint32_t)receiver.bits;
                        uint32_t cache_ref = ref;
                        const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                        if (obj != NULL) {
                            const ta_record *record = obj->value.ordinary.record;
                            if (record->field_count == TA_RECORD_SHAPED && !ta_typed_indices(record)) {
                                uint32_t identity = record->compact.shape->identity;
                                uint32_t slot_index = ta_layout_cache_index(identity, name);
                                if (invocation->layout_fields[slot_index].layout == identity &&
                                    invocation->layout_fields[slot_index].name == name &&
                                    ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                                    uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                    if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                        locals[ip->dst].bits = val;
                                        remaining -= cost;
                                        ++ip;
                                        continue;
                                    }
                                }
                            } else if (record->field_count == 0 && !ta_typed_indices(record)) {
                                if (ta_tag_kind(record->prototype.bits) == TA_RECORD && (uint32_t)record->prototype.bits != 0)
                                    cache_ref = (uint32_t)record->prototype.bits;
                            } else if (record->field_count < TA_RECORD_TABLE && !ta_typed_indices(record)) {
                                for (uint32_t k = 0; k < record->field_count; ++k) {
                                    const ta_map_pair *field = &record->fields[k];
                                    if (field->key.type == TA_STRING && (int32_t)field->key.value == name &&
                                        __builtin_expect(ta_tag_kind(field->value) != TA_ACCESSOR, 1)) {
                                        locals[ip->dst].bits = field->value;
                                        remaining -= cost;
                                        ++ip;
                                        goto next_prop_read;
                                    }
                                }
                            }
                        }
                        const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(cache_ref, name)];
                        if (cache_ref != 0 && cached->object == cache_ref && cached->name == name &&
                            __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                            locals[ip->dst].bits = cached->value;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                } else if (rkind == TA_RECORD && kkind == TA_SYMBOL) {
                    int32_t symbol = (int32_t)key.bits;
                    if (symbol < 0 && symbol >= -64) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                        if (obj != NULL && obj->value.ordinary.record->field_count == 0 &&
                            !ta_typed_indices(obj->value.ordinary.record) &&
                            ta_tag_kind(obj->value.ordinary.record->prototype.bits) == TA_RECORD) {
                            uint32_t proto_ref = (uint32_t)obj->value.ordinary.record->prototype.bits;
                            const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(proto_ref, symbol)];
                            if (proto_ref != 0 && cached->object == proto_ref && cached->name == symbol &&
                                __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                                locals[ip->dst].bits = cached->value;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                } else if (rkind == TA_RECORD && kkind == TA_NUMBER) {
                    /* A Number typed array's element at an integer index below its length. */
                    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                    if (obj != NULL && obj->value.ordinary.record->indices == TA_INDICES_BYTES) {
                        const ta_byte_box *box = (const ta_byte_box *)obj->value.ordinary.record;
                        size_t size = ta_element_size(box->type);
                        double d = key.number;
                        if (d >= 0 && d < (double)(box->bytes.length / size) && d == (double)(size_t)d) {
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, ta_element_number(box->bytes.data + (size_t)d * size, box->type));
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                }
                goto slow_intrinsic;
            next_prop_read:
                continue;
            }
            case TA_BC_PROPERTY_WRITE: {
                ta_binary64 receiver = locals[ip->a], key = locals[ip->b], value = locals[ip->c];
                if (ta_tag_kind(receiver.bits) == TA_RECORD && ta_tag_kind(key.bits) == TA_STRING) {
                    int32_t name = (int32_t)key.bits;
                    if (ta_bc_static_string(name)) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                        if (obj != NULL) {
                            ta_record *record = obj->value.ordinary.record;
                            if (!ta_typed_indices(record) && !record->builtin_namespace) {
                                if (record->field_count == TA_RECORD_SHAPED) {
                                    uint32_t identity = record->compact.shape->identity;
                                    uint32_t slot_index = ta_layout_cache_index(identity, name);
                                    if (invocation->layout_fields[slot_index].layout == identity &&
                                        invocation->layout_fields[slot_index].name == name &&
                                        ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                                        uint32_t found_slot = invocation->layout_fields[slot_index].slot;
                                        const ta_key *slot_key = &record->compact.shape->keys[found_slot];
                                        uint64_t *slot_value = found_slot < TA_SHAPE_INLINE
                                            ? &record->compact.values[found_slot]
                                            : &record->compact.overflow[found_slot - TA_SHAPE_INLINE];
                                        if (__builtin_expect(!slot_key->read_only && !slot_key->host_owned &&
                                                             ta_tag_kind(*slot_value) != TA_ACCESSOR, 1)) {
                                            *slot_value = value.bits;
                                            ta_invalidate_record_fields(invocation, record);
                                            locals[ip->dst] = value;
                                            remaining -= cost;
                                            ++ip;
                                            continue;
                                        }
                                    }
                                } else if (record->field_count < TA_RECORD_TABLE) {
                                    for (uint32_t k = 0; k < record->field_count; ++k) {
                                        ta_map_pair *field = &record->fields[k];
                                        if (field->key.type == TA_STRING && (int32_t)field->key.value == name) {
                                            if (__builtin_expect(!field->key.read_only && !field->key.host_owned &&
                                                                 ta_tag_kind(field->value) != TA_ACCESSOR, 1)) {
                                                field->value = value.bits;
                                                ta_invalidate_record_fields(invocation, record);
                                                locals[ip->dst] = value;
                                                remaining -= cost;
                                                ++ip;
                                                goto next_prop_write;
                                            }
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                } else if (ta_tag_kind(receiver.bits) == TA_RECORD && ta_tag_kind(key.bits) == TA_NUMBER && ta_tag_kind(value.bits) == TA_NUMBER) {
                    /* A Number stored in a Number typed array's element at an integer index below its length. */
                    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                    if (obj != NULL && obj->value.ordinary.record->indices == TA_INDICES_BYTES) {
                        const ta_byte_box *box = (const ta_byte_box *)obj->value.ordinary.record;
                        double d = key.number;
                        if (d >= 0 && d < (double)(box->bytes.length / ta_element_size(box->type)) && d == (double)(size_t)d) {
                            const ta_byte_box *writable = (const ta_byte_box *)ta_writable_record(invocation, &box->ordinary);
                            if (writable != NULL) {
                                size_t size = ta_element_size(writable->type);
                                ta_element_store((uint8_t *)(uintptr_t)writable->bytes.data + (size_t)d * size, writable->type, value.number);
                                locals[ip->dst] = value;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                }
                goto slow_intrinsic;
            next_prop_write:
                continue;
            }
            case TA_BC_PROPERTY_HAS: {
                ta_binary64 key = locals[ip->a], receiver = locals[ip->b];
                if (ta_tag_kind(receiver.bits) == TA_RECORD && ta_tag_kind(key.bits) == TA_STRING) {
                    int32_t name = (int32_t)key.bits;
                    if (ta_bc_static_string(name)) {
                        uint32_t ref = (uint32_t)receiver.bits;
                        uint32_t slot = ta_has_cache_index(ref, name);
                        if (invocation->hot.has_fields[slot].epoch == invocation->hot.field_epoch &&
                            invocation->hot.has_fields[slot].object == ref &&
                            invocation->hot.has_fields[slot].name == name) {
                            locals[ip->dst].number = (double)invocation->hot.has_fields[slot].present;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_REMAINDER: {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                if (left >= 0.0 && right > 0.0 && left < 4503599627370496.0 && right < 4503599627370496.0 &&
                    ((ta_binary64){.number = left}.bits >> 63) == 0) {
                    uint64_t ia = (uint64_t)left, ib = (uint64_t)right;
                    if ((double)ia == left && (double)ib == right) {
                        locals[ip->dst].number = (double)(ia % ib);
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                locals[ip->dst].number = ta_number_remainder(left, right);
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_CALL_UNARY: {
                ta_binary64 target = locals[ip->a], arg = locals[ip->b];
                if (ta_identity_conversion(target, arg)) {
                    locals[ip->dst] = arg;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                if (ta_tag_kind(target.bits) == TA_NATIVE && (uint32_t)target.bits == TA_NATIVE_GLOBAL_NUMBER) {
                    uint8_t kind = ta_tag_kind(arg.bits);
                    if (kind == TA_STRING) {
                        double parsed;
                        if (ta_bc_string_to_uint(invocation, arg, &parsed)) {
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, parsed);
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                    if (kind == TA_BOOLEAN) { locals[ip->dst] = ta_pack_value(TA_NUMBER, (uint32_t)arg.bits ? 1.0 : 0.0); remaining -= cost; ++ip; continue; }
                    if (kind == TA_NULL) { locals[ip->dst] = ta_pack_value(TA_NUMBER, 0.0); remaining -= cost; ++ip; continue; }
                    if (kind == TA_VOID) { locals[ip->dst] = ta_pack_value(TA_NUMBER, ta_binary64_nan()); remaining -= cost; ++ip; continue; }
                }
                goto slow_intrinsic;
            }
            case TA_BC_DEFAULT: {
                uint64_t word = locals[ip->a].bits;
                locals[ip->dst] = (word == ta_tag_prefix(TA_VOID) || word == ta_tag_prefix(TA_NULL)) ? locals[ip->b] : locals[ip->a];
                remaining -= cost;
                ++ip;
                continue;
            }
            case TA_BC_TO_NUMBER:
                if (ta_tag_kind(locals[ip->a].bits) == TA_NUMBER) {
                    locals[ip->dst] = locals[ip->a];
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            case TA_BC_MAP_GET:
            case TA_BC_MAP_HAS: {
                const ta_ordered_table *map = ta_table_at(invocation, locals[ip->a].number, TA_MAP);
                if (map != NULL) {
                    ta_binary64 tagged = locals[ip->b];
                    ta_key key = {.type = ta_tag_kind(tagged.bits), .value = ta_unpack_scalar(tagged)};
                    if (ta_make_key(invocation, &key)) {
                        uint64_t val = ta_tag_prefix(TA_VOID);
                        bool present = ta_map_get(map, &key, &val);
                        if (ip->opcode == TA_BC_MAP_HAS) locals[ip->dst].number = present;
                        else locals[ip->dst].bits = val;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_ITER_STEP: {
                const ta_object *obj = ta_iterator_object(invocation, locals[ip->a].number);
                if (obj != NULL && obj->value.iterator->mode != TA_ITER_ENTRIES && obj->value.iterator->source != TA_STRING) {
                    ta_iterator *it = obj->value.iterator;
                    if (ta_iterator_advance(invocation, it)) {
                        locals[ip->dst].bits = it->done ? ta_tag_prefix(0) : it->current;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_ARRAY_NEW: {
                ta_hot_state *hot = &invocation->hot;
                if (__builtin_expect(!hot->importing_data &&
                    hot->managed.capacity - hot->managed.used >= sizeof(ta_array) + sizeof(ta_object) + 16u &&
                    (hot->free_head != 0 || hot->object_count < TA_IMAGE_BASE - 1u), 1)) {
                    size_t addr = (size_t)(uintptr_t)(hot->managed.data + hot->managed.used);
                    size_t pad = (_Alignof(ta_array) - (addr & (_Alignof(ta_array) - 1u))) & (_Alignof(ta_array) - 1u);
                    ta_array *array = (ta_array *)(void *)(hot->managed.data + hot->managed.used + pad);
                    hot->managed.used += pad + sizeof(ta_array);
                    *array = (ta_array){.elements = {.mapped = true, .dense = true}};
                    uint32_t id = hot->free_head;
                    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
                    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
                    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array};
                    locals[ip->dst].number = (double)id;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_ARRAY_APPEND: {
                double handle = locals[ip->a].number;
                if (handle >= 1.0 && handle <= (double)invocation->hot.object_count) {
                    uint32_t ref = (uint32_t)handle;
                    const ta_object *obj = invocation->hot.objects - ref;
                    if (obj->kind == TA_OBJECT_ARRAY) {
                        ta_array *array = obj->value.array;
                        if (array->elements.dense && array->length == array->elements.size &&
                            !array->nonextensible && !array->length_read_only && !array->has_own_accessors &&
                            !invocation->hot.has_read_only_index && !invocation->hot.has_guest_accessors) {
                            if (array->length < array->elements.capacity) {
                                array->elements.values[array->length] = locals[ip->b].bits;
                                array->elements.used = array->elements.size = ++array->length;
                                locals[ip->dst] = locals[ip->a];
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                            if (ta_bc_array_push_grow(invocation, array, locals[ip->b].bits)) {
                                locals[ip->dst] = locals[ip->a];
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_ARRAY_READ: {
                const ta_array *array = ta_array_at(invocation, locals[ip->a].number);
                if (array != NULL) {
                    double index = locals[ip->b].number;
                    uint64_t val = (array->elements.dense && index >= 0 && index < (double)array->elements.size && (uint32_t)index == index)
                        ? array->elements.values[(uint32_t)index]
                        : ta_array_element(invocation, array, index);
                    if (ta_tag_kind(val) != TA_ACCESSOR) {
                        locals[ip->dst].bits = val;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_ARRAY_LENGTH: {
                const ta_array *array = ta_array_at(invocation, locals[ip->a].number);
                if (__builtin_expect(array != NULL, 1)) {
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_ARRAY_WRITE: {
                double handle = locals[ip->a].number, index = locals[ip->b].number;
                const ta_array *existing = ta_array_at(invocation, handle);
                ta_array *array = existing != NULL ? ta_writable_array(invocation, existing, handle) : NULL;
                if (array != NULL && array->elements.dense && index >= 0 && (double)(uint32_t)index == index) {
                    uint32_t pos = (uint32_t)index;
                    if (pos < array->elements.size) {
                        ta_binary64 val = locals[ip->c];
                        array->elements.values[pos] = val.bits;
                        locals[ip->dst] = val;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                    if (pos == array->elements.size && array->length == array->elements.size &&
                        !array->nonextensible && !array->length_read_only && !array->has_own_accessors &&
                        !invocation->hot.has_read_only_index && !invocation->hot.has_guest_accessors) {
                        ta_binary64 val = locals[ip->c];
                        if (pos < array->elements.capacity) {
                            array->elements.values[pos] = val.bits;
                            array->elements.used = array->elements.size = ++array->length;
                            locals[ip->dst] = val;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                        if (ta_bc_array_push_grow(invocation, array, val.bits)) {
                            locals[ip->dst] = val;
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_OBJECT_LITERAL: {
                ta_hot_state *hot = &invocation->hot;
                if (__builtin_expect(hot->root != NULL && !hot->importing_data &&
                    hot->managed.capacity - hot->managed.used >= sizeof(ta_record) + sizeof(ta_object) + 16u &&
                    (hot->free_head != 0 || hot->object_count < TA_IMAGE_BASE - 1u), 1)) {
                    size_t addr = (size_t)(uintptr_t)(hot->managed.data + hot->managed.used);
                    size_t pad = (_Alignof(ta_record) - (addr & (_Alignof(ta_record) - 1u))) & (_Alignof(ta_record) - 1u);
                    ta_record *record = (ta_record *)(void *)(hot->managed.data + hot->managed.used + pad);
                    hot->managed.used += pad + sizeof(ta_record);
                    record->prototype = ta_record_ref(hot->root);
                    record->indices = TA_INDICES_NONE;
                    record->nonextensible = record->has_own_accessors = record->builtin_namespace = record->is_prototype = false;
                    record->field_count = 0;
                    uint32_t id = hot->free_head;
                    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
                    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
                    record->identity = id;
                    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = record};
                    locals[ip->dst].number = (double)id;
                    remaining -= cost;
                    ++ip;
                    continue;
                }
                goto slow_intrinsic;
            }
            case TA_BC_SHAPE_LITERAL: {
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                uint32_t count = (uint32_t)ip->a - 1u;
                uint32_t descriptor = (uint32_t)(int32_t)locals[regs[0]].number;
                ta_hot_state *hot = &invocation->hot;
                if (__builtin_expect(count <= TA_SHAPE_INLINE && descriptor < invocation->module->layout_count &&
                    hot->root != NULL && !hot->importing_data &&
                    hot->managed.capacity - hot->managed.used >= sizeof(ta_record) + sizeof(ta_object) + 16u &&
                    (hot->free_head != 0 || hot->object_count < TA_IMAGE_BASE - 1u), 1)) {
                    const ta_record_shape *shape = invocation->module->literal_layouts[descriptor];
                    if (__builtin_expect(shape->count == count, 1)) {
                        size_t addr = (size_t)(uintptr_t)(hot->managed.data + hot->managed.used);
                        size_t pad = (_Alignof(ta_record) - (addr & (_Alignof(ta_record) - 1u))) & (_Alignof(ta_record) - 1u);
                        ta_record *record = (ta_record *)(void *)(hot->managed.data + hot->managed.used + pad);
                        hot->managed.used += pad + sizeof(ta_record);
                        record->prototype = ta_record_ref(hot->root);
                        record->indices = TA_INDICES_NONE;
                        record->nonextensible = record->has_own_accessors = record->builtin_namespace = record->is_prototype = false;
                        if (count <= TA_INLINE_FIELDS) {
                            for (uint32_t k = 0; k < count; ++k)
                                record->fields[k] = (ta_map_pair){.key = shape->keys[k], .value = locals[regs[1u + k]].bits};
                            record->field_count = (uint8_t)count;
                        } else {
                            record->compact.shape = shape;
                            record->compact.overflow = NULL;
                            for (uint32_t k = 0; k < count; ++k) record->compact.values[k] = locals[regs[1u + k]].bits;
                            record->field_count = TA_RECORD_SHAPED;
                        }
                        uint32_t id = hot->free_head;
                        if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
                        else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
                        record->identity = id;
                        hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = record};
                        locals[ip->dst].number = (double)id;
                        remaining -= cost;
                        ++ip;
                        continue;
                    }
                }
                goto slow_intrinsic;
            }
            case TA_BC_CALL_INTRINSIC:
            slow_intrinsic: {
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_intrinsic_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; continue; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                run->step_wasm = false;
                return;
            }
            case TA_BC_CALL_GUEST: {
                const ta_prepared_function *target_fn = &invocation->module->functions[ip->aux];
                if (__builtin_expect(target_fn->bc != NULL, 1)) {
                    uint32_t rpc = (uint32_t)(ip - bc);
                    bool direct = fn->bc_direct;
                    const ta_bc_meta info = direct ? (ta_bc_meta){0} : fn->bc_meta[rpc];
                    uint32_t base_depth = direct ? 0u : info.base_depth;
                    uint32_t base = frame->value_base;
                    if (__builtin_expect(base + base_depth <= TA_VALUE_DEPTH, 1)) {
                        ta_frame *next = ta_push_frame(invocation, target_fn->frame_width);
                        if (next != NULL) {
                            if (base_depth != 0)
                                ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.base_depth, info.stack_map});
                            invocation->hot.value_count = base + base_depth;
                            frame->position = direct ? rpc + 1u : (uint32_t)info.wasm_pc + (uint32_t)cost;
                            next->function = target_fn;
                            next->position = 0;
                            next->generator = 0;
                            next->truth_result = false;
                            next->in_bc = false;
                            next->return_mode = TA_RETURN_PLAIN;
                            next->value_base = base + base_depth;
                            ta_binary64 *next_locals = next->locals;
                            uint32_t argc = ip->c & 0x7fu;
                            if (argc > 2u) {
                                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                                for (uint32_t k = 0; k < argc; ++k) next_locals[k] = locals[regs[k]];
                            } else {
                                if (argc >= 1u) next_locals[0] = locals[ip->a];
                                if (argc >= 2u) next_locals[1] = locals[ip->b];
                            }
                            for (uint32_t k = argc; k < target_fn->root_count; ++k) next_locals[k].bits = 0;
                            if (target_fn->constant_count != 0) {
                                ta_binary64 *cdst = next_locals + target_fn->const_base;
                                const double *csrc = target_fn->constants;
                                for (uint32_t k = 0; k < target_fn->constant_count; ++k) cdst[k].number = csrc[k];
                            }
                            remaining -= cost;
                            frame = next;
                            fn = target_fn;
                            bc = target_fn->bc;
                            locals = next_locals;
                            ip = bc;
                            continue;
                        }
                    }
                }
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_guest_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                run->step_wasm = false;
                return;
            }
            case TA_BC_DISPATCH_CALL: {
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                ta_binary64 callee = locals[regs[1]];
                uint32_t supplied = ip->a;
                uint8_t ckind = ta_tag_kind(callee.bits);
                if (ckind == TA_FUNCTION && invocation->module->plain_dispatch != NULL) {
                    const ta_tinyscript_module *module = invocation->module;
                    int32_t raw = (int32_t)callee.bits;
                    uint32_t slot = 0;
                    if (raw >= 0) slot = (uint32_t)raw;
                    else {
                        const ta_object *entry = ta_session_object_at(invocation, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
                        const ta_closure *closure = entry ? entry->value.closure : NULL;
                        if (closure && closure->count == closure->capacity) slot = closure->function;
                    }
                    const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
                    if (slot >= TA_FIRST_GUEST_SLOT && slot < table->length && table->slots[slot] != 0) {
                        uint32_t target = table->slots[slot] - 1;
                        if (target >= module->import_count) {
                            const ta_prepared_function *target_fn = &module->functions[target];
                            if (target_fn->dispatch_match) {
                                if (target_fn->fast_entry && supplied <= 4u && remaining > cost) {
                                    ta_binary64 fast_args[4];
                                    for (uint32_t k = 0; k < supplied; ++k) fast_args[k] = locals[regs[2u + k]];
                                    uint64_t avail = remaining - cost;
                                    uint32_t limit = avail > UINT32_MAX ? UINT32_MAX : (uint32_t)avail;
                                    ta_cell_undo_log undo;
                                    undo.count = 0;
                                    ta_fast_call fast = {.receiver = locals[regs[0]], .callee = callee, .arguments = fast_args,
                                                         .count = supplied, .budget = limit, .undo = &undo};
                                    if (ta_run_fast_function(invocation, target_fn, &fast)) {
                                        locals[ip->dst] = fast.result;
                                        remaining -= cost + (uint64_t)fast.cost;
                                        ++ip;
                                        continue;
                                    }
                                }
                                if (target_fn->bc != NULL) {
                                    uint32_t rpc = (uint32_t)(ip - bc);
                                    bool direct = fn->bc_direct;
                                    const ta_bc_meta info = direct ? (ta_bc_meta){0} : fn->bc_meta[rpc];
                                    uint32_t base_depth = direct ? 0u : info.base_depth;
                                    uint32_t base = frame->value_base;
                                    if (__builtin_expect(base + base_depth <= TA_VALUE_DEPTH, 1)) {
                                        ta_frame *next = ta_push_frame(invocation, target_fn->frame_width);
                                        if (next != NULL) {
                                            if (base_depth != 0)
                                                ta_bc_push_below(invocation, frame, (ta_bc_stack_slice){info.base_depth, info.stack_map});
                                            invocation->hot.value_count = base + base_depth;
                                            frame->position = direct ? rpc + 1u : (uint32_t)info.wasm_pc + (uint32_t)cost;
                                            uint32_t arity = module->functions[ip->aux].type->count - 3u;
                                            next->function = target_fn;
                                            next->position = 0;
                                            next->generator = 0;
                                            next->truth_result = false;
                                            next->in_bc = false;
                                            next->return_mode = TA_RETURN_PLAIN;
                                            next->value_base = base + base_depth;
                                            ta_binary64 *next_locals = next->locals;
                                            ta_binary64 undef = ta_pack_value(TA_VOID, 0);
                                            next_locals[0] = locals[regs[0]];
                                            for (uint32_t k = 0; k < supplied; ++k) next_locals[1u + k] = locals[regs[2u + k]];
                                            for (uint32_t k = supplied; k < arity; ++k) next_locals[1u + k] = undef;
                                            next_locals[arity + 1u] = callee;
                                            next_locals[arity + 2u] = undef;
                                            next_locals[arity + 3u].number = (double)supplied;
                                            for (uint32_t k = arity + 4u; k < target_fn->root_count; ++k) next_locals[k].bits = 0;
                                            if (target_fn->constant_count != 0) {
                                                ta_binary64 *cdst = next_locals + target_fn->const_base;
                                                const double *csrc = target_fn->constants;
                                                for (uint32_t k = 0; k < target_fn->constant_count; ++k) cdst[k].number = csrc[k];
                                            }
                                            remaining -= cost;
                                            frame = next;
                                            fn = target_fn;
                                            bc = target_fn->bc;
                                            locals = next_locals;
                                            ip = bc;
                                            continue;
                                        }
                                    }
                                }
                            }
                        }
                    }
                } else if (ckind == TA_NATIVE && invocation->module->plain_native_dispatch && !invocation->module->linked) {
                    const ta_tinyscript_module *module = invocation->module;
                    uint32_t nid = (uint32_t)callee.bits;
                    bool hooked = false;
                    for (uint8_t k = 0; k < module->dispatch_hook_count; ++k)
                        if (module->dispatch_hook_natives[k] == nid) { hooked = true; break; }
                    if (!hooked) {
                        if (nid == TA_NATIVE_STATIC_MATH_IMUL && supplied >= 2u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_NUMBER &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_NUMBER) {
                            uint32_t prod = ta_number_word(locals[regs[2]].number) * ta_number_word(locals[regs[3]].number);
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)(int32_t)prod);
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                        if (nid == TA_NATIVE_STATIC_MATH_FLOOR && supplied >= 1u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_NUMBER) {
                            double x = locals[regs[2]].number;
                            if (x == 0.0) {
                                locals[ip->dst] = locals[regs[2]];
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                            if (x >= -2147483648.0 && x < 2147483648.0) {
                                int32_t iv = (int32_t)x;
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)(x < (double)iv ? iv - 1 : iv));
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_ASYNC_ITERATOR) {
                            locals[ip->dst] = locals[regs[0]];
                            remaining -= cost;
                            ++ip;
                            continue;
                        }
                        if (nid == TA_NATIVE_PROTO_ARRAY_JOIN && supplied <= 1u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_ARRAY &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->collect_below)) {
                            ta_bc_binary_op op = {
                                .left = locals[regs[0]],
                                .right = supplied == 1u ? locals[regs[2]] : ta_pack_value(TA_VOID, 0),
                            };
                            if (ta_bc_array_join(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_JSON_STRINGIFY && supplied == 1u &&
                            !invocation->hot.builtins_patched &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->collect_below)) {
                            ta_binary64 out = {0};
                            if (ta_bc_json_stringify(invocation, locals[regs[2]], &out)) {
                                locals[ip->dst] = out;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_ARRAY_APPEND && supplied == 1u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_ARRAY &&
                            !invocation->hot.has_guest_accessors && !invocation->hot.has_read_only_index) {
                            uint32_t ref = (uint32_t)locals[regs[0]].bits;
                            if (ref - 1u < invocation->hot.object_count) {
                                const ta_object *obj = invocation->hot.objects - ref;
                                if (obj->kind == TA_OBJECT_ARRAY) {
                                    ta_array *array = obj->value.array;
                                    if (array->elements.dense && !array->nonextensible && !array->length_read_only &&
                                        !array->has_own_accessors && array->length == array->elements.size) {
                                        if (array->length < array->elements.capacity) {
                                            array->elements.values[array->length] = locals[regs[2]].bits;
                                            array->elements.used = array->elements.size = ++array->length;
                                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                            remaining -= cost;
                                            ++ip;
                                            continue;
                                        }
                                        if (ta_bc_array_push_grow(invocation, array, locals[regs[2]].bits)) {
                                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                            remaining -= cost;
                                            ++ip;
                                            continue;
                                        }
                                    }
                                }
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_OBJECT_KEYS && supplied == 1u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD) {
                            ta_binary64 out = {0};
                            if (ta_bc_object_keys(invocation, locals[regs[2]], &out)) {
                                locals[ip->dst] = out;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_REFLECT_HAS && supplied == 2u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_STRING) {
                            ta_bc_binary_op op = {.left = locals[regs[2]], .right = locals[regs[3]]};
                            if (ta_bc_reflect_has(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_REFLECT_GET && supplied == 2u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_STRING) {
                            ta_bc_binary_op op = {.left = locals[regs[2]], .right = locals[regs[3]]};
                            if (ta_bc_reflect_get(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_REFLECT_SET && supplied == 3u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_STRING) {
                            ta_bc_ternary_op op = {.target = locals[regs[2]], .key = locals[regs[3]], .value = locals[regs[4]]};
                            if (ta_bc_reflect_set(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY && supplied == 2u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_STRING) {
                            ta_bc_binary_op op = {.left = locals[regs[2]], .right = locals[regs[3]]};
                            if (ta_bc_reflect_delete(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                        if (nid == TA_NATIVE_PROTO_REGEXP_EXEC && supplied == 1u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_STRING &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->collect_below) &&
                            invocation->hot.value_count < TA_VALUE_DEPTH) {
                            ta_bc_binary_op op = {.left = locals[regs[0]], .right = locals[regs[2]]};
                            if (ta_bc_regexp_exec(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                continue;
                            }
                        }
                    }
                }
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_dispatch_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; continue; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                run->step_wasm = false;
                return;
            }
            case TA_BC_SCALAR:
            case TA_BC_CALL_INDIRECT: {
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_rare_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; continue; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                run->step_wasm = false;
                return;
            }
            case TA_BC_THROW: {
                frame->position = (uint32_t)(ip - bc) + 1u;
                invocation->hot.value_count = frame->value_base;
                if (ip->b != 0) {
                    if (invocation->hot.value_count >= TA_VALUE_DEPTH) {
                        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                        run->spent = fuel - remaining;
                        run->step_wasm = false;
                        return;
                    }
                    invocation->hot.values[invocation->hot.value_count++] = locals[ip->a];
                }
                uint64_t spent = fuel - remaining + cost;
                if (!ta_throw_tag(invocation, ip->aux)) {
                    run->spent = spent;
                    run->step_wasm = false;
                    return;
                }
                remaining = fuel - spent;
                goto reload_bc;
            }
            case TA_BC_TRAP:
                frame->position = (uint32_t)(ip - bc) + 1u;
                invocation->hot.value_count = frame->value_base;
                ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                run->spent = fuel - remaining + cost;
                run->step_wasm = false;
                return;
            default:
                goto bailout_wasm;
        }
    reload_bc:
        if (invocation->hot.status != TA_TINYSCRIPT_YIELD || invocation->frame_count == 0) {
            run->spent = fuel - remaining;
            run->step_wasm = false;
            return;
        }
        frame = ta_frame_top(invocation);
        fn = frame->function;
        if (fn->bc_direct) {
            if (frame->position >= fn->bc_count) {
                run->spent = fuel - remaining;
                run->step_wasm = false;
                return;
            }
            bc = fn->bc;
            locals = frame->locals;
            ip = bc + frame->position;
            if (invocation->hot.value_count > frame->value_base) {
                ta_binary64 returned = invocation->hot.values[invocation->hot.value_count - 1u];
                invocation->hot.value_count = frame->value_base;
                if (frame->position > 0 && ta_bc_op_writes_dst(invocation->module, &bc[frame->position - 1u]))
                    locals[bc[frame->position - 1u].dst] = returned;
            }
            continue;
        }
        if (!fn->bc && frame->position < fn->count && fn->instructions[frame->position].opcode == TA_OP_UNREACHABLE &&
            remaining != 0) {
            /* A native driver's or a linked bridge's resume (driver.c, linked.c): it runs here, as the
             * stack machine's step would run it, and the frame it leaves at the top goes on here too. */
            const ta_instruction *resume = &fn->instructions[frame->position++];
            --remaining;
            if (!ta_unreachable(invocation, resume)) {
                uint64_t spent = fuel - remaining;
                if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel)) {
                    run->spent = spent;
                    run->step_wasm = false;
                    return;
                }
                remaining = fuel - spent;
            }
            goto reload_bc;
        }
        if (!fn->bc || frame->position >= fn->count || fn->wasm_to_bc[frame->position] == 0xffffu) {
            run->spent = fuel - remaining;
            run->step_wasm = false;
            return;
        }
        bc = fn->bc;
        locals = frame->locals;
        ip = bc + fn->wasm_to_bc[frame->position];
        if (invocation->hot.value_count > frame->value_base) {
            uint32_t depth = invocation->hot.value_count - frame->value_base;
            ta_binary64 *dst = locals + fn->local_count;
            const ta_binary64 *src = invocation->hot.values + frame->value_base;
            for (uint32_t k = 0; k < depth; ++k) dst[k] = src[k];
            invocation->hot.value_count = frame->value_base;
        }
    }
    if (fn->bc_direct) {
        frame->position = (uint32_t)(ip - bc);
        run->spent = fuel - remaining;
        run->step_wasm = false;
        return;
    }
    ta_bc_materialize(invocation, frame, (uint32_t)(ip - bc));
    run->spent = fuel - remaining;
    run->step_wasm = false;
    return;
bailout_wasm:
    if (fn->bc_direct) {
        frame->position = (uint32_t)(ip - bc);
        run->spent = fuel - remaining;
        run->step_wasm = false;
        return;
    }
    ta_bc_materialize(invocation, frame, (uint32_t)(ip - bc));
    run->spent = fuel - remaining;
    run->step_wasm = true;
}

ta_tinyscript_status ta_executor_run(ta_tinyscript_executor *invocation, uint64_t fuel,
                                      ta_tinyscript_outcome *outcome)
{
    if (invocation == NULL || outcome == NULL) return TA_TINYSCRIPT_INVALID;
    uint64_t spent = 0;
    invocation->native.journal.fuel = fuel; /* Natives take as many steps as the run may (d-native-fuel). */
    if (__builtin_expect(ta_entry_word(&invocation->hot) != ta_yield_word(), 0)) {
        if (invocation->hot.status == TA_TINYSCRIPT_NOTIFY && !ta_notified(invocation)) goto finished;
        if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto finished;
        if (invocation->hot.pending_error == TA_ERROR_PAUSED) {
            spent = ta_resume_paused(invocation, fuel);
            if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto finished;
        }
    }
    if (spent < fuel) {
        ta_frame *frame = ta_frame_top(invocation);
        const ta_prepared_function *fn = frame->function;
        const ta_instruction *instructions = fn->instructions;
        ta_binary64 *locals = frame->locals;
        uint32_t pc = frame->position;
        ta_binary64 *values = invocation->hot.values;
        uint32_t sp = invocation->hot.value_count;
        bool step_wasm = false;
        for (; spent < fuel;) {
            if (!step_wasm && fn->bc != NULL &&
                (fn->bc_direct ? pc < fn->bc_count : (pc < fn->count && fn->wasm_to_bc[pc] != 0xffffu))) {
                frame->position = pc;
                invocation->hot.value_count = sp;
                ta_bc_run run = {.spent = spent, .fuel = fuel, .step_wasm = false};
                ta_run_bc(invocation, &run);
                spent = run.spent;
                step_wasm = run.step_wasm;
                if (spent >= fuel || invocation->hot.status != TA_TINYSCRIPT_YIELD) goto loop_done;
                goto reload_frame;
            }
            step_wasm = false;
            const ta_instruction *operation = &instructions[pc++];
            switch (operation->fast_op) {
                case TA_FAST_LOCAL_GET:
                    if (__builtin_expect(sp >= TA_VALUE_DEPTH, 0)) break;
                    values[sp++] = locals[operation->argument];
                    ++spent;
                    continue;
                case TA_FAST_I64_CONST:
                    if (__builtin_expect(sp >= TA_VALUE_DEPTH, 0)) break;
                    values[sp++].bits = operation->bits;
                    ++spent;
                    continue;
                case TA_FAST_NUMBER_CONST:
                    if (__builtin_expect(sp >= TA_VALUE_DEPTH, 0)) break;
                    values[sp++].number = operation->number;
                    ++spent;
                    continue;
                case TA_FAST_LOCAL_TEE:
                    locals[operation->argument] = values[sp - 1];
                    ++spent;
                    continue;
                case TA_FAST_LOCAL_SET:
                    locals[operation->argument] = values[--sp];
                    ++spent;
                    continue;
                case TA_FAST_GLOBAL_GET:
                    if (__builtin_expect(sp >= TA_VALUE_DEPTH, 0)) break;
                    values[sp++] = operation->global_slot ? invocation->globals[operation->global_slot - 1]
                                                          : (ta_binary64){.bits = operation->bits};
                    ++spent;
                    continue;
                case TA_FAST_GLOBAL_SET:
                    invocation->globals[operation->global_slot - 1] = values[--sp];
                    ++spent;
                    continue;
                case TA_FAST_DROP:
                    --sp;
                    ++spent;
                    continue;
                case TA_FAST_I32_EQZ:
                    values[sp - 1].number = values[sp - 1].number == 0;
                    ++spent;
                    continue;
                case TA_FAST_I32_EQ: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number == right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_NE: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number != right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_LT_S: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number < right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_GT_S: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number > right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_LE_S: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number <= right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_GE_S: {
                    int32_t right = (int32_t)values[--sp].number;
                    values[sp - 1].number = (int32_t)values[sp - 1].number >= right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I32_OR: {
                    uint32_t right = ta_integer_bits(values[--sp].number);
                    values[sp - 1].number = ta_integer_value(ta_integer_bits(values[sp - 1].number) | right);
                    ++spent;
                    continue;
                }
                case TA_FAST_I64_EXTEND_I32_U:
                    values[sp - 1].bits = ta_integer_bits(values[sp - 1].number);
                    ++spent;
                    continue;
                case TA_FAST_I64_OR: {
                    uint64_t right = values[--sp].bits;
                    values[sp - 1].bits |= right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I64_EQ: {
                    uint64_t right = values[--sp].bits;
                    values[sp - 1].number = values[sp - 1].bits == right;
                    ++spent;
                    continue;
                }
                case TA_FAST_I64_NE: {
                    uint64_t right = values[--sp].bits;
                    values[sp - 1].number = values[sp - 1].bits != right;
                    ++spent;
                    continue;
                }
                case TA_FAST_IF:
                    if (values[--sp].number == 0) pc = operation->target;
                    ++spent;
                    continue;
                case TA_FAST_ELSE:
                case TA_FAST_BR_SIMPLE:
                    pc = operation->target;
                    ++spent;
                    continue;
                case TA_FAST_BR_IF_SIMPLE:
                    if (values[--sp].number != 0) pc = operation->target;
                    ++spent;
                    continue;
                case TA_FAST_NOP:
                    ++spent;
                    continue;
                case TA_FAST_PACK_WORD:
                run_pack_word:
                    if (fuel - spent >= 4 && sp <= TA_VALUE_DEPTH - 2) {
                        double source = operation->opcode == TA_OP_LOCAL_GET ?
                            locals[operation->argument].number : operation->number;
                        values[sp++].bits = ta_integer_bits(source) | operation[2].bits;
                        pc += 3;
                        spent += 4;
                        continue;
                    }
                    break;
                case TA_FAST_DISPATCH_PAD:
                run_dispatch_pad: {
                    uint32_t pad = operation->dispatch_pad;
                    if (fuel - spent >= (uint64_t)pad + 2u) {
                        uint32_t supplied = (uint32_t)(int32_t)operation[pad].number;
                        uint64_t base_cost = (uint64_t)pad + 2u;
                        pc += pad + 1u;
                        frame->position = pc;
                        invocation->hot.value_count = sp;
                        spent += base_cost;
                        ta_padded_dispatch call = {.remaining = fuel - spent + 1u, .spent = 0, .pad = pad, .supplied = supplied};
                        bool ok = ta_dispatch_padded(invocation, &operation[pad + 1u], &call);
                        spent += call.spent;
                        if (!ok && (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel))) goto loop_done;
                        if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto loop_done;
                        goto reload_frame;
                    }
                    break;
                }
                case TA_FAST_DISPATCH_CALL:
                run_dispatch_call: {
                    frame->position = pc;
                    invocation->hot.value_count = sp;
                    uint64_t used = ta_try_fast_dispatch(invocation, operation->argument, fuel - spent);
                    if (used) {
                        spent += used;
                        sp = invocation->hot.value_count;
                        continue;
                    }
                    goto run_step_synced;
                }
                case TA_FAST_BLOCK: {
                    uint32_t entry_pc = pc - 1u;
                    if (sp < TA_VALUE_DEPTH - TA_REGION_INSTRUCTIONS) {
                        frame->position = entry_pc;
                        invocation->hot.value_count = sp;
                        uint32_t before_frames = invocation->frame_count;
                        uint64_t used = ta_run_blocks(invocation, frame, fuel - spent);
                        spent += used;
                        if (spent == fuel) goto loop_done;
                        if (invocation->frame_count != before_frames || frame->function != fn || frame->locals != locals) {
                            if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto loop_done;
                            goto reload_frame;
                        }
                        pc = frame->position;
                        sp = invocation->hot.value_count;
                        if (used != 0) continue;
                        ++pc;
                    }
                    if (operation->dispatch_pad != 0 && fuel - spent >= (uint64_t)operation->dispatch_pad + 2u) goto run_dispatch_pad;
                    if (operation->packs_word && fuel - spent >= 4 && sp <= TA_VALUE_DEPTH - 2) goto run_pack_word;
                    if (operation->opcode == TA_OP_DISPATCH_CALL) goto run_dispatch_call;
                    break;
                }
                case TA_FAST_RETURN:
                    if (invocation->frame_count > 1 && frame->return_mode == TA_RETURN_PLAIN &&
                        !frame->truth_result && invocation->frame_count != invocation->initializing) {
                        bool has_result = fn->type->result != TA_VOID;
                        ta_binary64 value = has_result ? values[--sp] : (ta_binary64){0};
                        sp = frame->value_base;
                        if (!has_result || sp < TA_VALUE_DEPTH) {
                            if (has_result) values[sp++] = value;
                            ta_pop_frame(invocation);
                            frame = ta_frame_top(invocation);
                            fn = frame->function;
                            instructions = fn->instructions;
                            locals = frame->locals;
                            pc = frame->position;
                            ++spent;
                            continue;
                        }
                    }
                    break;
                case TA_FAST_CALL_GUEST: {
                    frame->position = pc;
                    invocation->hot.value_count = sp;
                    ++spent;
                    if (!ta_start_frame(invocation, &invocation->module->functions[operation->argument])) {
                        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                        goto loop_done;
                    }
                    goto reload_frame;
                }
                case TA_FAST_VALUE_NUMBER:
                    values[sp - 1] = ta_pack_value(TA_NUMBER, values[sp - 1].number);
                    ++spent;
                    continue;
                case TA_FAST_GLOBAL_OBJECT: {
                    uint32_t global_id = invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT];
                    if (__builtin_expect(global_id != 0 && sp < TA_VALUE_DEPTH, 1)) {
                        values[sp++].number = (double)global_id;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_MODULE_INITIALIZED:
                    if (__builtin_expect(values[sp - 1].number != 0, 1)) {
                        --sp;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_READ_INTRINSIC_BINDING:
                    if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                        uint32_t id = (uint32_t)(int32_t)values[sp - 1].number;
                        if (__builtin_expect(id != 0 && id < TA_NATIVE_COUNT && ta_initial_binding[id], 1)) {
                            values[sp - 1] = ta_pack_value(TA_NATIVE, (double)id);
                            ++spent;
                            continue;
                        }
                    }
                    goto run_intrinsic;
                case TA_FAST_STATIC_ORIGINAL:
                    if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                        uint32_t index = (uint32_t)(int32_t)values[sp - 1].number;
                        if (__builtin_expect(index != 0 && index < sizeof ta_static_functions / sizeof ta_static_functions[0], 1)) {
                            values[sp - 1].number = 1.0;
                            ++spent;
                            continue;
                        }
                    }
                    goto run_intrinsic;
                case TA_FAST_RESUME_KIND:
                    if (__builtin_expect(sp < TA_VALUE_DEPTH, 1)) {
                        values[sp++].number = (double)invocation->resume_kind;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_NUMBER_INT32:
                    values[sp - 1].number = (double)(int32_t)ta_number_word(values[sp - 1].number);
                    ++spent;
                    continue;
                case TA_FAST_REQUIRE_OBJECT:
                    if (__builtin_expect(ta_object_type(ta_tag_kind(values[sp - 1].bits)), 1)) {
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_DISPATCH_SLOT: {
                    ta_binary64 value = values[sp - 1];
                    uint8_t kind = ta_tag_kind(value.bits);
                    if (kind == TA_FUNCTION) {
                        uint32_t target = ta_function_target(invocation, ta_unpack_scalar(value));
                        if (target != 0) {
                            values[sp - 1].number = (double)target;
                            ++spent;
                            continue;
                        }
                    } else if (kind == TA_NATIVE) {
                        uint32_t slot = (uint32_t)value.bits;
                        if (slot != 0 && slot < TA_NATIVE_COUNT) {
                            values[sp - 1].number = 1.0;
                            ++spent;
                            continue;
                        }
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_CELL_READ: {
                    const ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)values[sp - 1].number, TA_OBJECT_CELL);
                    if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                        values[sp - 1].bits = cell->value.cell;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_CELL_WRITE: {
                    ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)values[sp - 2].number, TA_OBJECT_CELL);
                    if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                        cell->value.cell = values[sp - 1].bits;
                        sp -= 2;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_VALUE_ADD:
                    if (ta_tag_kind(values[sp - 2].bits) == TA_NUMBER && ta_tag_kind(values[sp - 1].bits) == TA_NUMBER) {
                        double sum = values[sp - 2].number + values[sp - 1].number;
                        --sp;
                        values[sp - 1] = ta_pack_value(TA_NUMBER, sum);
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_VALUE_ARITHMETIC:
                    if (ta_tag_kind(values[sp - 3].bits) == TA_NUMBER && ta_tag_kind(values[sp - 2].bits) == TA_NUMBER) {
                        int32_t sub = (int32_t)values[sp - 1].number;
                        double left = values[sp - 3].number, right = values[sp - 2].number, out;
                        if (sub == TA_OP_F64_SUB) out = left - right;
                        else if (sub == TA_OP_F64_MUL) out = left * right;
                        else if (sub == TA_OP_F64_DIV) out = left / right;
                        else goto run_intrinsic;
                        sp -= 2;
                        values[sp - 1] = ta_pack_value(TA_NUMBER, out);
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_VALUE_RELATIONAL:
                    if (ta_tag_kind(values[sp - 3].bits) == TA_NUMBER && ta_tag_kind(values[sp - 2].bits) == TA_NUMBER) {
                        int32_t sub = (int32_t)values[sp - 1].number;
                        double left = values[sp - 3].number, right = values[sp - 2].number;
                        bool res;
                        if (sub == TA_OP_F64_LT) res = left < right;
                        else if (sub == TA_OP_F64_GT) res = left > right;
                        else if (sub == TA_OP_F64_LE) res = left <= right;
                        else if (sub == TA_OP_F64_GE) res = left >= right;
                        else goto run_intrinsic;
                        sp -= 2;
                        values[sp - 1].number = res;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                case TA_FAST_VALUE_EQUAL: {
                    ta_binary64 left = values[sp - 2], right = values[sp - 1];
                    uint8_t l_kind = ta_tag_kind(left.bits), r_kind = ta_tag_kind(right.bits);
                    if (l_kind != r_kind) {
                        --sp;
                        values[sp - 1].number = 0;
                        ++spent;
                        continue;
                    }
                    if (l_kind == TA_NUMBER) {
                        --sp;
                        values[sp - 1].number = left.number == right.number;
                        ++spent;
                        continue;
                    }
                    if ((l_kind == TA_VOID || l_kind == TA_NULL) && (uint32_t)left.bits == 0 && (uint32_t)right.bits == 0) {
                        --sp;
                        values[sp - 1].number = 1;
                        ++spent;
                        continue;
                    }
                    if (l_kind == TA_BOOLEAN && (uint32_t)left.bits <= 1 && (uint32_t)right.bits <= 1) {
                        --sp;
                        values[sp - 1].number = left.bits == right.bits;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_VALUE_TRUTH: {
                    ta_binary64 val = values[sp - 1];
                    uint8_t kind = ta_tag_kind(val.bits);
                    if (kind == TA_NUMBER) {
                        values[sp - 1].number = val.number != 0 && val.number == val.number;
                        ++spent;
                        continue;
                    }
                    if (kind == TA_BOOLEAN && (uint32_t)val.bits <= 1) {
                        values[sp - 1].number = (uint32_t)val.bits != 0;
                        ++spent;
                        continue;
                    }
                    if ((kind == TA_VOID || kind == TA_NULL) && (uint32_t)val.bits == 0) {
                        values[sp - 1].number = 0;
                        ++spent;
                        continue;
                    }
                    if (kind == TA_RECORD && ta_session_object_at(invocation, (uint32_t)val.bits, TA_OBJECT_RECORD) != NULL) {
                        values[sp - 1].number = 1;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_VALUE_READ_FIELD: {
                    ta_binary64 receiver = values[sp - 2];
                    if (ta_tag_kind(receiver.bits) == TA_RECORD) {
                        uint32_t ref = (uint32_t)receiver.bits;
                        int32_t name = (int32_t)values[sp - 1].number;
                        const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                        if (obj != NULL) {
                            const ta_record *record = obj->value.ordinary.record;
                            if (record->field_count == TA_RECORD_SHAPED) {
                                uint32_t identity = record->compact.shape->identity;
                                uint32_t slot_index = ta_layout_cache_index(identity, name);
                                if (invocation->layout_fields[slot_index].layout == identity &&
                                    invocation->layout_fields[slot_index].name == name &&
                                    ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                                    uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                    if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                        values[sp - 2].bits = val;
                                        --sp;
                                        ++spent;
                                        continue;
                                    }
                                }
                            }
                        }
                        const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(ref, name)];
                        if (ref != 0 && cached->object == ref && cached->name == name &&
                            __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                            values[sp - 2].bits = cached->value;
                            --sp;
                            ++spent;
                            continue;
                        }
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_OBJECT_READ_FIELD: {
                    uint32_t ref = (uint32_t)(int32_t)values[sp - 2].number;
                    int32_t name = (int32_t)values[sp - 1].number;
                    const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                    if (obj != NULL) {
                        const ta_record *record = obj->value.ordinary.record;
                        if (record->field_count == TA_RECORD_SHAPED) {
                            uint32_t identity = record->compact.shape->identity;
                            uint32_t slot_index = ta_layout_cache_index(identity, name);
                            if (invocation->layout_fields[slot_index].layout == identity &&
                                invocation->layout_fields[slot_index].name == name &&
                                ((identity & UINT32_C(0x80000000)) || invocation->layout_fields[slot_index].epoch == invocation->layout_epoch)) {
                                uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                    values[sp - 2].bits = val;
                                    --sp;
                                    ++spent;
                                    continue;
                                }
                            }
                        }
                    }
                    const ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(ref, name)];
                    if (ref != 0 && cached->object == ref && cached->name == name &&
                        __builtin_expect(ta_tag_kind(cached->value) != TA_ACCESSOR, 1)) {
                        values[sp - 2].bits = cached->value;
                        --sp;
                        ++spent;
                        continue;
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_SHAPE_READ: {
                    ta_binary64 receiver = values[sp - 3];
                    if (ta_tag_kind(receiver.bits) == TA_RECORD) {
                        uint32_t ref = (uint32_t)receiver.bits;
                        int32_t name = (int32_t)values[sp - 2].number;
                        uint32_t slot = (uint32_t)(int32_t)values[sp - 1].number;
                        const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                        if (obj != NULL) {
                            const uint64_t *field = ta_guarded_own_slot(obj->value.ordinary.record, slot, name);
                            if (field != NULL && __builtin_expect(ta_tag_kind(*field) != TA_ACCESSOR, 1)) {
                                sp -= 2;
                                values[sp - 1].bits = *field;
                                ++spent;
                                continue;
                            }
                        }
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_SHAPE_WRITE: {
                    ta_binary64 receiver = values[sp - 4];
                    if (ta_tag_kind(receiver.bits) == TA_RECORD &&
                        (uint32_t)receiver.bits != invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT]) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                        if (obj != NULL) {
                            int32_t name = (int32_t)values[sp - 3].number;
                            uint32_t slot = (uint32_t)(int32_t)values[sp - 2].number;
                            ta_binary64 value = values[sp - 1];
                            ta_record *record = ta_writable_record(invocation, obj->value.ordinary.record);
                            uint64_t *field = record != NULL ? ta_guarded_writable_slot(record, slot, name) : NULL;
                            if (field != NULL) {
                                *field = value.bits;
                                ta_invalidate_record_fields(invocation, record);
                                sp -= 3;
                                values[sp - 1] = value;
                                ++spent;
                                continue;
                            }
                        }
                    }
                    goto run_intrinsic;
                }
                case TA_FAST_INTRINSIC:
                run_intrinsic: {
                    frame->position = pc;
                    invocation->hot.value_count = sp;
                    uint32_t before_frames = invocation->frame_count;
                    ++spent;
                    if (!ta_step_intrinsic(invocation, operation->argument) &&
                        (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel))) goto loop_done;
                    if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto loop_done;
                    if (__builtin_expect(invocation->frame_count != before_frames || frame->function != fn || frame->locals != locals, 0)) goto reload_frame;
                    pc = frame->position;
                    sp = invocation->hot.value_count;
                    continue;
                }
                default:
                    break;
            }
            frame->position = pc;
            invocation->hot.value_count = sp;
        run_step_synced:
            ++spent;
            if (!ta_step(invocation, frame, operation) &&
                (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel))) goto loop_done;
            if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto loop_done;
        reload_frame:
            frame = ta_frame_top(invocation);
            fn = frame->function;
            instructions = fn->instructions;
            locals = frame->locals;
            pc = frame->position;
            sp = invocation->hot.value_count;
        }
        frame->position = pc;
        invocation->hot.value_count = sp;
    }
loop_done:
finished:
    *outcome = invocation->effect;
    if (invocation->hot.status == TA_TINYSCRIPT_DONE && ta_wasm_type(invocation->result_type) != invocation->result_type)
        outcome->number = 0; /* The managed reference stays private to this invocation. */
    outcome->instructions = spent;
    return (ta_tinyscript_status)invocation->hot.status;
}
