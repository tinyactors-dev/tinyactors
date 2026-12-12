/* The run loop: frames and the value stack, instructions and register code, calls and returns,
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
    uint32_t index = state->session.frame_count;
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
    ++state->session.frame_count;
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
    if (state->effect_packet.data) ta_executor_give(state, state->effect_packet.data, state->effect_packet.capacity);
    state->effect_packet = (ta_buffer){0};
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
    const ta_tinyscript_module *module = state->session.module;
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
    return ta_call_native(state, (ta_native_frame){arity, true, false, false, false, true});
}

/* A call of the plain dispatch (ta_plain_dispatch) whose callee is a guest function: the operands
 * rearranged as the dispatch passes them (receiver, arguments, callee, undefined, count) and callee
 * set to the function its indirect call would start, so no frame is made for the dispatch. False,
 * with the operands untouched, for any other callee: the dispatch runs and decides. */
static bool ta_dispatch_direct(ta_tinyscript_executor *state, uint32_t *callee)
{
    const ta_tinyscript_module *module = state->session.module;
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

/* Clears a new frame's roots from first and copies its constants in. The counts are read once:
 * a store into the frame could alias the function record, so a loop bound read through it is
 * reloaded on every slot and the loop is never vectorized. */
static inline __attribute__((always_inline)) void ta_fill_frame(ta_binary64 *locals, const ta_prepared_function *function,
                                                                uint32_t first)
{
    typedef struct { uint64_t words[4]; } ta_frame_block;
    uint32_t roots = function->root_count, count = function->constant_count;
    const double *source = function->constants;
    ta_binary64 *constants = locals + function->const_base;
    for (uint32_t k = first; k < roots; ++k) locals[k].bits = 0;
    uint32_t k = 0;
    for (; k + 4u <= count; k += 4u) {
        ta_frame_block block;
        __builtin_memcpy(&block, source + k, sizeof block);
        __builtin_memcpy(constants + k, &block, sizeof block);
    }
    for (; k < count; ++k) constants[k].number = source[k];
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
    frame->return_mode = TA_RETURN_PLAIN;
    uint32_t base = invocation->hot.value_count -= function->type->count;
    frame->value_base = base;
    ta_binary64 *locals = frame->locals;
    const ta_binary64 *from = invocation->hot.values + base;
    uint32_t param_count = function->type->count;
    if (function->dropped_lanes) { /* The lanes it keeps, then the callee, new.target and the count. */
        param_count -= function->dropped_lanes;
        for (uint32_t i = 0; i + 3u < param_count; ++i) locals[i] = from[i];
        from += function->dropped_lanes;
        for (uint32_t i = param_count - 3u; i < param_count; ++i) locals[i] = from[i];
    } else
        for (uint32_t i = 0; i < param_count; ++i) locals[i] = from[i];
    ta_fill_frame(locals, function, param_count);
    return true;
}

/* Prepare the requested export underneath the start frame. Fuel and effect
 * handling work normally during initialization. Its first instruction can
 * run only after the start function has returned successfully. */
bool ta_enter_export(ta_tinyscript_executor *state, const ta_prepared_function *fn)
{
    state->session.promise_draining = false; /* Jobs a drain left queued stay: they run before the call's own (d-jobs-between-events). */
    if (fn && !ta_start_frame(state, fn)) return false;
    if (state->session.module->start_function && !state->session.started) {
        state->session.started = true;
        state->session.initializing = state->session.frame_count + 1;
        return ta_start_frame(state, &state->session.module->functions[state->session.module->start_function - 1]);
    }
    if (!fn) state->hot.status = TA_TINYSCRIPT_DONE;
    return true;
}

const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name)
{
    if (!name.data || !name.length || !module->export_index) return NULL;
    uint32_t mask = module->export_mask;
    for (uint32_t slot = ta_export_hash(name) & mask; module->export_index[slot]; slot = (slot + 1) & mask) {
        const ta_prepared_function *function = &module->functions[module->export_index[slot] - 1];
        if (ta_equal(function->name, name)) return function;
    }
    return NULL;
}

/* Logical page zero occupies the last page of the caller's workspace.
 * Growing toward the heap leaves existing guest bytes in place. Only the
 * table of stable handle IDs, if present, moves below the new pages. */
static uint8_t *ta_linear_address(const ta_tinyscript_executor *state, uint64_t address)
{
    size_t page = (size_t)(address / TA_PAGE_BYTES);
    return state->session.workspace_end - (page + 1) * TA_PAGE_BYTES + address % TA_PAGE_BYTES;
}

bool ta_grow_memory(ta_tinyscript_executor *state, uint32_t delta)
{
    if (delta > state->session.program->maximum_pages - state->session.pages) return false;
    if (delta && state->session.program->memory_writable) {
        size_t bytes = (size_t)delta * TA_PAGE_BYTES;
        if (!ta_arena_lower_top(&state->hot.managed, bytes)) return false;
        size_t handles = state->hot.object_count * sizeof *state->hot.objects;
        uint8_t *end = (uint8_t *)state->hot.objects;
        ta_copy(end - bytes - handles, end - handles, handles);
        ta_zero(end - bytes, bytes);
        state->hot.objects = (ta_object *)(end - bytes);
    }
    state->session.pages += delta;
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
 * A register frame's temporaries are its operand stack: the ones live where it suspends go with its
 * locals (suspended_width), and its resume starts the rest empty. */
static bool ta_generator_save(ta_tinyscript_executor *state, double handle)
{
    const ta_frame *frame = ta_frame_top(state);
    const ta_prepared_function *fn = frame->function;
    uint32_t locals = fn->bc ? fn->suspended_width : fn->local_count, values = state->hot.value_count - frame->value_base;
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
    saved->function = (uint32_t)(fn - state->session.module->functions);
    saved->position = frame->position;
    saved->local_count = locals;
    saved->value_count = values;
    ta_copy(saved->slots, frame->locals, locals * sizeof *saved->slots);
    ta_copy(saved->slots + locals, state->hot.values + frame->value_base, values * sizeof *saved->slots);
    return true;
}

/* Which module a saved frame's function belongs to, when it is not the program's: a function compiled
 * at run time keeps its closure, whose image holds it; a built-in's the static built-ins' module. */
static void ta_generator_frame_owner(ta_tinyscript_executor *state, double handle, ta_binary64 callee)
{
    if (state->session.module->linked) ta_generator_at(state, handle)->frame->linked = (int32_t)ta_unpack_scalar(callee);
    else if (__builtin_expect(state->session.module == &ta_builtins_module, 0)) ta_generator_at(state, handle)->frame->linked = TA_GENERATOR_BUILTINS;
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
    /* The body running generator_start is the callee's own (its generic entry), whose kind says
     * whether it is an async generator. */
    if (ta_frame_top(state)->function->callable_kind == TA_JS_ASYNC_GENERATOR) {
        /* An async generator's state and 1-slot fast request queue (27.6.3). */
        ta_async_generator_state *ag = ta_allocate(&state->hot.managed, sizeof *ag, _Alignof(ta_async_generator_state));
        if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *ag = (ta_async_generator_state){.head_value = ta_pack_value(TA_VOID, 0), .head_promise = ta_pack_value(TA_VOID, 0),
            .inner = ta_pack_value(TA_VOID, 0)};
        ta_generator_at(state, handle)->async_state = ag;
    }
    if (!ta_generator_save(state, handle)) return false;
    /* Compiled at run time: the frame's function is its image's, which the closure keeps. */
    ta_generator_frame_owner(state, handle, callee);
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
    ta_generator_frame_owner(state, handle, callee); /* As generator_start's. */
    const ta_frame *frame = ta_pop_frame(state);
    state->hot.value_count = frame->value_base;
    /* The module body is the one async function started without a callee by the start function;
     * a guest's async function the module's top level calls has its own function as callee. */
    const ta_tinyscript_module *module = state->session.module;
    bool body = __builtin_expect(state->track_rejections, 0) && ta_tag_kind(callee.bits) == TA_VOID && module->start_function &&
        state->session.frame_count && ta_frame_top(state)->function == &module->functions[module->start_function - 1];
    return ta_promise_async(state, &(ta_async_call){ta_pack_value(TA_RECORD, handle), frame->truth_result, body});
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
        /* An inner generator's { value, done }, still in the layout it was made in: value is its
         * first field, an own data property, so the read needs no lookup. */
        const ta_record *own = ta_tag_kind(result.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(result)) : NULL;
        if (own && own->field_count == TA_RECORD_SHAPED && state->session.iterator_result_layout &&
            own->compact.shape == ta_iterator_result_layout(state) && ta_tag_kind(own->compact.values[0]) != TA_ACCESSOR)
            return ta_push_slot(state, (ta_binary64){.bits = own->compact.values[0]});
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
        if (generator->depth < state->session.frame_count && ta_frame_at(state, generator->depth)->generator == (uint32_t)(int32_t)handle) {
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
    const ta_tinyscript_module *module = state->session.module;
    bool bridged = false;
    /* A program generator runs in the program's guest realm, a linked one in its instance's. */
    if (__builtin_expect(saved->linked != 0 || module != state->session.program || state->session.guest_realm != 0, 0)) {
        uint32_t realm = 0;
        /* A built-in's frame runs in the realm that resumes it, as its intrinsics read that realm's. */
        if (saved->linked == TA_GENERATOR_BUILTINS) {
            module = &ta_builtins_module;
            realm = state->session.guest_realm;
        } else
            module = saved->linked ? ta_linked_closure_module(state, ta_pack_value(TA_FUNCTION, saved->linked), &realm) :
                state->session.program;
        if (module == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        bridged = module != state->session.module || realm != state->session.guest_realm;
        if (bridged && !ta_linked_bridge(state, state->hot.value_count, call->truth_result)) return false;
        if (realm != state->session.guest_realm && !ta_guest_realm_switch(state, realm)) return false;
    }
    const ta_prepared_function *fn = &module->functions[saved->function];
    if (saved->value_count + 1u > TA_VALUE_DEPTH - state->hot.value_count)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_frame *frame = ta_push_frame(state, fn->frame_width);
    if (frame == NULL) return false;
    state->session.module = module;
    frame->function = fn;
    frame->position = saved->position;
    frame->value_base = state->hot.value_count;
    frame->truth_result = call->truth_result && !bridged;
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
    generator->depth = (uint16_t)(state->session.frame_count - 1);
    generator->frame->local_count = generator->frame->value_count = 0; /* Nothing for the collector to keep. */
    if (start) return ta_push(state, handle);
    state->session.resume_kind = call->method == TA_NATIVE_GENERATOR_NEXT ? TA_TINYSCRIPT_NEXT :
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
    if (state->session.next_request == UINT64_MAX || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_REQUEST, state->session.next_request});
    ta_tinyscript_status status = ta_cbor_write_text(&writer, name.units);
    if (status == TA_TINYSCRIPT_OK) status = ta_export_cbor(state, (ta_cbor_export){args, state->host_scratch, true}, &packet);
    if (status == TA_TINYSCRIPT_UNSUPPORTED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request contains a value outside the CBOR data model");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    state->session.pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->session.effect = (ta_tinyscript_outcome){.request = state->session.next_request++, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

/* Records an async request's resolving functions under its id (pending_requests). */
bool ta_pending_add(ta_tinyscript_executor *state, uint64_t id, ta_binary64 settle)
{
    ta_arena *arena = &state->hot.managed;
    if (!state->session.pending_requests) {
        ta_ordered_table *map = ta_allocate(arena, sizeof *map, _Alignof(ta_ordered_table));
        if (!map) return false;
        *map = (ta_ordered_table){.mapped = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = map})) return false;
        state->session.pending_requests = (uint32_t)ta_pop(state);
    }
    ta_map_pair pair = {.key = ta_index_key((double)id), .value = settle.bits};
    return ta_map_put(ta_handle_slot(state, state->session.pending_requests)->value.table, &pair, arena);
}

/* requestAsync's [1, id, method, args] and notify's [4, method, args] (the host protocol): the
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
    /* An id past 2^32 - 1 has no key in the pending table. */
    if ((async && state->session.next_request > UINT32_MAX) || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t id = async ? state->session.next_request : 0;
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, &(ta_wire_head){async ? 4 : 3, async ? TA_WIRE_ASYNC_REQUEST : TA_WIRE_NOTIFICATION, id});
    ta_tinyscript_status status = ta_cbor_write_text(&writer, name.units);
    if (status == TA_TINYSCRIPT_OK) status = ta_export_cbor(state, (ta_cbor_export){args, state->host_scratch, true}, &packet);
    if (status == TA_TINYSCRIPT_UNSUPPORTED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request contains a value outside the CBOR data model");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    if (async && !ta_pending_add(state, id, settle)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (async) ++state->session.next_request;
    state->session.effect = (ta_tinyscript_outcome){.request = id, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_NOTIFY);
}

__attribute__((noinline, cold)) bool ta_unsupported(ta_tinyscript_executor *state, const char *reason)
{
    state->session.effect.message = ta_text(reason);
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
    if (invocation->session.next_request == UINT64_MAX) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    uint64_t request_id = invocation->session.next_request++;
    bool tagged_yield = intrinsic == TA_INTRINSIC_YIELD_VALUE || intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE;
    if (tagged_yield || intrinsic == TA_INTRINSIC_YIELD_NUMBER || intrinsic == TA_INTRINSIC_YIELD_GUARDED) {
        invocation->session.pending_intrinsic = intrinsic;
        ta_binary64 value = invocation->hot.values[--invocation->hot.value_count];
        invocation->session.result_bits = value.bits;
        invocation->session.effect = (ta_tinyscript_outcome){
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
        ta_bytes data = invocation->session.program->data;
        if (offset < 0 || count < 0 || offset > (double)data.length || count > (double)data.length - offset) {
            invocation->hot.status = TA_TINYSCRIPT_TRAP;
            return false;
        }
        request.argument_count = 1;
        request.argument = (ta_wire_value){
            .kind = TA_WIRE_BYTES,
            .bytes = {offset == 0 ? data.data : data.data + (size_t)offset, (size_t)count},
        };
        if (intrinsic == TA_INTRINSIC_LOG_ARGUMENTS) join = &invocation->session.cli_arguments;
    } else if (intrinsic == TA_INTRINSIC_NAMESPACE_NEW) {
        /* Not an effect: the run loop's chain ends here, and past the yields it costs them nothing. */
        --invocation->session.next_request;
        return ta_module_namespace_new(invocation);
    } else if (intrinsic == TA_INTRINSIC_PLANNED_GLOBAL) {
        --invocation->session.next_request; /* Off the path of every other effect: a refusal takes no request. */
        return ta_refuse_planned_global(invocation);
    } else if (intrinsic - TA_INTRINSIC_PROMISE_OPERATION <= TA_INTRINSIC_LINKED_CALL_FRAME - TA_INTRINSIC_PROMISE_OPERATION) {
        --invocation->session.next_request;
        return intrinsic == TA_INTRINSIC_PROMISE_OPERATION ? ta_promise_operation(invocation) :
            intrinsic == TA_INTRINSIC_ASYNC_START ? ta_async_start(invocation) : ta_linked_intrinsic(invocation, intrinsic);
    } else if (intrinsic - TA_INTRINSIC_STATIC_ORIGINAL <= TA_INTRINSIC_JSON_STRINGIFY_THREE - TA_INTRINSIC_STATIC_ORIGINAL) {
        /* No effects: a guarded static's test, the library's JSON calls and a program's JSON calls written
         * with more than one argument (d-patched-builtins), off every other intrinsic's path. */
        --invocation->session.next_request;
        if (intrinsic == TA_INTRINSIC_STATIC_ORIGINAL) return ta_static_original(invocation);
        if (intrinsic >= TA_INTRINSIC_JSON_PARSE_TWO) return ta_json_call(invocation, (uint16_t)intrinsic);
        return intrinsic == TA_INTRINSIC_JSON_PARSE_LIBRARY ? ta_parse_json(invocation) : ta_stringify_json(invocation);
    } else if (intrinsic == TA_INTRINSIC_HOST_REQUEST_ASYNC || intrinsic == TA_INTRINSIC_HOST_NOTIFY) {
        /* Version 2's async requests and notifications, past every yield's path; they take their ids. */
        --invocation->session.next_request;
        return ta_host_send(invocation, intrinsic);
    } else if (intrinsic - TA_PROMISES_WEB_INTRINSIC_FIRST < TA_PROMISES_WEB_INTRINSIC_COUNT) {
        /* No effects: the leaves of the Promise, ShadowRealm and Web built-ins in bytecode, which only
         * the built-ins call, past every yield's path. */
        --invocation->session.next_request;
        return ta_promises_web_intrinsic(invocation, intrinsic);
    } else if (intrinsic - TA_ARRAYS_INTRINSIC_FIRST < TA_ARRAYS_INTRINSIC_COUNT) {
        /* No effects: the leaves of the Array, TypedArray, Iterator, collection and disposable
         * built-ins in bytecode (block 384..447), which only the built-ins call, past every yield's path. */
        --invocation->session.next_request;
        return ta_arrays_intrinsic(invocation, intrinsic);
    } else if (intrinsic - TA_STRICT_RUNTIME_INTRINSIC_FIRST < TA_STRICT_RUNTIME_INTRINSIC_COUNT) {
        /* No effects: the leaves of the bytecode built-ins for realms, Proxy and conversions (block
         * 576..607), past every yield's path. */
        --invocation->session.next_request;
        return ta_strict_runtime_intrinsic(invocation, intrinsic);
    }
    /* console.write is a notification, which takes no request id and no reply; clock.now and
     * random.next are requests. */
    bool notification = ta_intrinsics[intrinsic].type != TA_INTRINSIC_VOID_TO_NUMBER;
    request.kind = notification ? TA_WIRE_NOTIFICATION : TA_WIRE_REQUEST;
    if (notification) {
        request.id = 0;
        --invocation->session.next_request;
    }
    /* The message is written in the executor's packet, grown from its workspace or allocator as it
     * needs; an executor with neither (one in a realm's workspace) writes it in the heap's gap, and
     * past it in a block from the overflow path (d-heap-sizing-small). */
    ta_arena *heap = &invocation->hot.managed;
    bool own = invocation->rest_top || invocation->allocator.allocate;
    ta_buffer room = own ? invocation->effect_packet : (ta_buffer){heap->data + heap->used, heap->capacity - heap->used, 0}, message;
    room.length = 0;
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
        if (own) {
            size_t bytes = room.capacity > SIZE_MAX / 4 ? 0 : room.capacity * 2 > 256 ? room.capacity * 2 : 256;
            uint8_t *data = bytes ? ta_executor_take(invocation, bytes, 8) : NULL;
            if (data) {
                if (room.data) ta_executor_give(invocation, room.data, room.capacity);
                invocation->effect_packet = room = (ta_buffer){data, bytes, 0};
                continue;
            }
        }
        if (!ta_heap_room_grow(heap, &room)) {
            invocation->hot.status = TA_TINYSCRIPT_LIMIT;
            return false;
        }
    }
    invocation->session.pending_intrinsic = intrinsic;
    invocation->session.effect = (ta_tinyscript_outcome){
        .message = {message.data, message.length}, .request = request.id,
    };
    invocation->hot.status = notification ? TA_TINYSCRIPT_NOTIFY : TA_TINYSCRIPT_EFFECT;
    return false;
}

/* The run goes on past a notification or an async request's frame (the host protocol): the
 * call that paused it returns what a reply would have left, undefined and its truth test. */
static __attribute__((noinline, cold)) bool ta_notified(ta_tinyscript_executor *invocation)
{
    invocation->session.effect = (ta_tinyscript_outcome){0};
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    if (invocation->session.effect_result) {
        ta_binary64 result = {.bits = invocation->session.effect_result};
        invocation->session.effect_result = 0;
        if (!ta_push_slot(invocation, result)) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    }
    if (invocation->session.effect_truth_result) {
        invocation->session.effect_truth_result = false;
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
    if (invocation->session.frame_count + 1 == invocation->session.initializing) invocation->session.initializing = 0;
    if (invocation->session.frame_count == 0) {
        if (__builtin_expect(invocation->session.promise_jobs || invocation->session.promise_draining || invocation->session.rejections_queued, 0)) {
            ta_promise_outcome outcome = {value, has_result, false, invocation->session.result_type};
            if (!invocation->session.promise_draining) return ta_promise_drain(invocation, &outcome);
            ta_promise_drained(invocation, &outcome);
            if (outcome.thrown) return ta_unwind(invocation, 0, outcome);
            value = outcome.value;
            has_result = outcome.has_result;
            invocation->session.result_type = outcome.lane;
        }
        /* The promise an export returns is the host's to handle: its rejection is never reported. */
        if (__builtin_expect(invocation->track_rejections, 0) && has_result)
            ta_rejection_returned(invocation, value, invocation->session.result_type);
        invocation->session.result_bits = value.bits;
        if (has_result && invocation->session.result_type == TA_DYNAMIC && ta_tag_kind(value.bits) == TA_NUMBER)
            invocation->session.result_type = TA_NUMBER;
        invocation->session.effect = (ta_tinyscript_outcome){.has_result = has_result,
            .number = invocation->session.result_type == TA_F32 ? ta_promote_f32((uint32_t)value.bits) :
                (invocation->session.result_type == TA_I64 || invocation->session.result_type == TA_DYNAMIC) ? 0 : value.number};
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
    /* The bits as a two's complement int32, by arithmetic: no copy of them through memory. */
    return bits & UINT32_C(0x80000000) ? (double)bits - 4294967296.0 : (double)bits;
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
    const ta_tinyscript_module *module = state->session.program;
    if (address < module->data.length) return module->data.data[address];
    if (module->input_memory && address >= TA_INPUT_ADDRESS &&
        address < TA_INPUT_ADDRESS + 4 + state->session.input.length) {
        address -= TA_INPUT_ADDRESS;
        if (address < 4) return (uint8_t)((uint32_t)state->session.input.length >> (unsigned)(8 * address));
        return state->session.input.data[address - 4];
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
    if (address + width > (uint64_t)state->session.pages * TA_PAGE_BYTES)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool word = ta_memory_ops[index].lane == TA_BOOLEAN;
    if (store) {
        uint64_t bits = word ? ta_integer_bits(value.number) : value.bits;
        for (unsigned i = 0; i < width; ++i)
            *ta_linear_address(state, address + i) = (uint8_t)(bits >> (8 * i));
        return true;
    }
    for (unsigned i = 0; i < width; ++i) {
        uint8_t byte = state->session.program->memory_writable ? *ta_linear_address(state, address + i) :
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
void ta_collect_under_pressure(ta_tinyscript_executor *state)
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
    state->session.collect_below = gap / 2;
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

/* The frames below an error's site again, when a bridge was among them: a bridge has no position and
 * is no call of the program's, so it takes none of the kept entries, and a user frame under a chain
 * of them is still found. */
static __attribute__((cold, noinline)) void ta_error_site_bridged(ta_tinyscript_executor *state)
{
    uint32_t next = state->session.frame_count - 1, index = 0;
    while (next > 0 && index < TA_ERROR_SITE_FRAMES) {
        const ta_frame *below = ta_frame_at(state, --next);
        if (below->function == &ta_bridge_function) continue;
        state->thrown.below[index].function = below->function;
        state->thrown.below[index++].instruction = below->position - 1;
    }
    for (; index < TA_ERROR_SITE_FRAMES; ++index) {
        state->thrown.below[index].function = NULL;
        state->thrown.below[index].instruction = 0;
    }
}

/* Where an error is made, recorded as where it is first thrown (ta_unwind keeps the site of a value
 * thrown again): an uncaught error is reported where it was constructed, as V8 reports its stack's
 * top, the new or the call of its constructor: the top frame, and the ones below it, the first of
 * which with a source position the report takes when the top is a driver's (a construction's). An error a class
 * that extends Error makes (a class constructor among the top frames, between drivers) keeps its
 * throw site. A different value thrown first replaces it. */
void ta_error_site(ta_tinyscript_executor *state, uint64_t bits)
{
    uint32_t depth = state->session.frame_count;
    if (depth == 0) return;
    for (uint32_t above = 0; above < 3 && above < depth; ++above)
        if (ta_frame_at(state, depth - 1 - above)->function->callable_kind >= TA_JS_CLASS) return;
    const ta_frame *frame = ta_frame_at(state, depth - 1);
    state->thrown.owner = state->current;
    state->thrown.bits = bits;
    state->thrown.function = frame->function;
    state->thrown.instruction = frame->position - 1;
    bool bridged = false;
    for (uint32_t index = 0; index < TA_ERROR_SITE_FRAMES; ++index) {
        const ta_frame *below = index + 1 < depth ? ta_frame_at(state, depth - 2 - index) : NULL;
        state->thrown.below[index].function = below ? below->function : NULL;
        state->thrown.below[index].instruction = below ? below->position - 1 : 0;
        bridged |= below && below->function == &ta_bridge_function;
    }
    if (__builtin_expect(bridged, 0)) ta_error_site_bridged(state);
}

static bool ta_unwind(ta_tinyscript_executor *state, uint32_t tag, ta_promise_outcome outcome)
{
    ta_binary64 payload = outcome.value;
    bool carries = outcome.has_result;
    uint8_t lane = outcome.lane;
    if (state->session.frame_count && (state->thrown.bits != payload.bits || state->thrown.owner != state->current)) {
        const ta_frame *top = ta_frame_top(state);
        state->thrown.owner = state->current;
        state->thrown.bits = payload.bits;
        state->thrown.function = top->function;
        state->thrown.instruction = top->position - 1;
        state->thrown.below[0].function = NULL;
    }
    for (uint32_t depth = state->session.frame_count; depth; --depth) {
        ta_frame *frame = ta_frame_at(state, depth - 1);
        const ta_prepared_function *fn = frame->function;
        uint32_t site = frame->position - 1;
        if (fn->bc) {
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
        for (uint32_t i = 0; i < fn->handler_count && !fn->bc; ++i) {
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
    if (__builtin_expect(state->session.promise_jobs || state->session.promise_draining || state->session.rejections_queued, 0)) {
        if (!state->session.promise_draining) return ta_promise_drain(state, &(ta_promise_outcome){payload, carries, true, lane});
        state->session.promise_draining = false; /* The driver itself threw: the queued jobs go with the outcome it kept. */
        state->session.module = state->session.program;
        ta_guest_realm_home(state); /* A driver compiled at run time threw. */
        state->session.promise_jobs = state->session.promise_head = 0;
    }
    ta_clear_frames(state);
    state->hot.value_count = 0;
    /* A thrown Number reaches the embedder as a number, as a returned one does (ta_leave_frame). */
    state->session.result_type = lane == TA_DYNAMIC && carries && ta_tag_kind(payload.bits) == TA_NUMBER ? TA_NUMBER : lane;
    state->session.result_bits = payload.bits;
    state->session.effect = (ta_tinyscript_outcome){.has_result = carries,
        .number = state->session.result_type == TA_F32 ? ta_promote_f32((uint32_t)payload.bits) :
            state->session.result_type == TA_NUMBER || state->session.result_type == TA_BOOLEAN ? payload.number : 0};
    return ta_runtime_error(state, TA_TINYSCRIPT_THROWN);
}

bool ta_throw_value(ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_unwind(state, state->session.module->exception_tag - 1, (ta_promise_outcome){value, true, true, TA_DYNAMIC});
}

static bool ta_throw_tag(ta_tinyscript_executor *state, uint32_t tag)
{
    const ta_type *type = state->session.module->tags[tag];
    bool carries = type->count == 1;
    ta_binary64 value = carries ? state->hot.values[state->hot.value_count - 1] : (ta_binary64){0};
    uint8_t lane = state->session.module->exception_tag == tag + 1 ? TA_DYNAMIC : carries ? type->arguments[0] : TA_VOID;
    return ta_unwind(state, tag, (ta_promise_outcome){value, carries, true, lane});
}

/* A paused native (TA_ERROR_PAUSED) ends the run, its fuel spent; the next run finishes it. A value a
 * native threw (TA_ERROR_THROW_VALUE) is thrown as it is; any other kind is a new error of the kind. */
static inline __attribute__((always_inline)) bool ta_dispatch_error(ta_tinyscript_executor *state, uint64_t *spent, uint64_t fuel)
{
    unsigned kind = state->hot.pending_error;
    if (__builtin_expect(kind == TA_ERROR_PAUSED, 0)) {
        *spent = fuel;
        /* A compile paused on its compiler.allow request: the run stops on it (linked.c). */
        if (state->session.compile_vet == TA_VET_ASKED) state->hot.status = TA_TINYSCRIPT_EFFECT;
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
    for (unsigned i = 0; i < 2u; ++i) {
        if (!(mask & (1u << i))) continue;
        uint8_t kind = ta_tag_kind(args[i].bits);
        /* A Proxy's and a module namespace's methods are read as properties too: through the traps,
         * or the namespace's exports (none: a TypeError). The coercion driver names their tags as literals. */
        _Static_assert(TA_PROXY == 23 && TA_NAMESPACE == 22, "the coercion driver's tag prefixes (spec/tinyscript.xml)");
        if (kind == TA_RECORD) return true;
        if (__builtin_expect(kind == TA_PROXY || kind == TA_NAMESPACE, 0)) return true;
        /* An array or a function whose conversion is the program's: its methods run on guest frames too. */
        if ((kind == TA_ARRAY || ta_callable(args[i])) &&
            (ta_guest_conversion(state, args[i]) || (state->hot.has_proxies && ta_proxy_object(state, args[i])))) return true;
    }
    return false;
}

typedef struct { uint32_t slot; unsigned intrinsic; } ta_session_operand;

/* A module binding a direct eval's code names (d-eval-module-bindings): the program's global
 * (TA_SESSION_GLOBAL), checked first against its dead zone's flag (TA_SESSION_FLAG, 0 for none). */
static bool ta_session_module_binding(ta_tinyscript_executor *state, const ta_session_operand *operand)
{
    const ta_tinyscript_module *program = state->session.program;
    uint32_t index = operand->slot & TA_SESSION_GLOBAL, flag = (operand->slot & TA_SESSION_FLAG) >> TA_SESSION_FLAG_SHIFT;
    if (index >= program->global_count || flag > program->global_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* A global no code writes keeps its initial value and has no slot (a const's). */
    const ta_global *global = &program->globals[index], *mark = flag ? &program->globals[flag - 1] : NULL;
    if (mark && (mark->slot ? state->session.globals[mark->slot - 1] : mark->initial).number == 0)
        return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
    if (operand->intrinsic == TA_INTRINSIC_SESSION_READ)
        return ta_push_slot(state, global->slot ? state->session.globals[global->slot - 1] : global->initial);
    if (!global->slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    state->session.globals[global->slot - 1] = ta_pop_slot(state);
    return true;
}

/* A session variable of the compile request (d-session-variables): its realm slot; or, with
 * TA_SESSION_MODULE set, a module binding (ta_session_module_binding). */
static bool ta_session_variable(ta_tinyscript_executor *state, unsigned intrinsic)
{
    uint32_t slot = (uint32_t)(int32_t)ta_pop(state);
    if (slot & TA_SESSION_MODULE) return ta_session_module_binding(state, &(ta_session_operand){slot, intrinsic});
    if (slot >= state->session.slot_count) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Session variable has no realm slot");
    if (intrinsic == TA_INTRINSIC_SESSION_READ) return ta_push_slot(state, state->session.slots[slot]);
    state->session.slots[slot] = ta_pop_slot(state);
    return true;
}

/* A property write (receiver, key, value on the stack) of an element a sparse array owns (a
 * negative or far index made it hashed, as Myers' diagonals in jsdiff do): a writable own data
 * element takes the value whatever the chain holds (10.1.9.2 step 2), and the value is the
 * result. False, the stack untouched, for any other write: a key the array lacks (ta_array_put
 * adds it), an accessor, or a read-only or host-owned element. */
static __attribute__((noinline)) bool ta_sparse_element_write(ta_tinyscript_executor *invocation)
{
    const ta_binary64 *top = &invocation->hot.values[invocation->hot.value_count - 3];
    if (ta_tag_kind(top[0].bits) != TA_ARRAY || ta_tag_kind(top[1].bits) != TA_NUMBER) return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)top[0].bits, TA_OBJECT_ARRAY);
    if (obj == NULL || !obj->value.array->sparse) return false;
    ta_array *array = ta_writable_array(invocation, obj->value.array, (double)(uint32_t)top[0].bits);
    if (array == NULL) return false;
    ta_key key = ta_index_key(top[1].number);
    const ta_key *stored = ta_array_stored_key(array, &key);
    if (stored == NULL || stored->read_only || stored->host_owned) return false;
    uint64_t *slot = &array->sparse->values[(const ta_key_entry *)(const void *)stored - array->sparse->entries];
    if (ta_tag_kind(*slot) == TA_ACCESSOR) return false;
    ta_binary64 value = top[2];
    *slot = value.bits;
    invocation->hot.value_count -= 3;
    return ta_push_slot(invocation, value);
}

static bool ta_bc_own_answer(ta_tinyscript_executor *invocation, uint32_t intrinsic, ta_bc_binary_op *op);

/* for-in's steps on a plain record (ta_bc_own_answer), from the value stack: its operands replaced by
 * the answer. False, with the stack as it was, when the general intrinsic must answer. A test in
 * ta_run_bc's TA_BC_CALL_INTRINSIC instead changes how the compiler lays out the whole loop, which
 * costs every other instruction more than it saves here. */
static bool ta_own_query_step(ta_tinyscript_executor *invocation, uint32_t intrinsic)
{
    bool keyed = intrinsic == TA_INTRINSIC_OWN_ENUMERABLE || intrinsic == TA_INTRINSIC_OBJECT_HAS_OWN;
    uint32_t count = keyed ? 2u : 1u, top = invocation->hot.value_count;
    if (top < count) return false;
    ta_binary64 *operands = invocation->hot.values + top - count;
    ta_bc_binary_op op = {.left = operands[0], .right = keyed ? operands[1] : ta_pack_value(TA_VOID, 0)};
    if (!ta_bc_own_answer(invocation, intrinsic, &op)) return false;
    operands[0] = op.result;
    invocation->hot.value_count = top - count + 1u;
    return true;
}

/* Dispatches an imported intrinsic by jump table so step mode hits hot operations in one branch. */
bool ta_step_intrinsic(ta_tinyscript_executor *invocation, uint32_t callee)
{
    if (__builtin_expect(invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below, 0))
        ta_collect_under_pressure(invocation);
    uint32_t intrinsic = invocation->session.module->imports[callee];
    if (intrinsic == TA_INTRINSIC_SHAPE_LITERAL)
        return ta_construct_literal(invocation, invocation->session.module->functions[callee].type->count - 1);
    const ta_prepared_function *import = &invocation->session.module->functions[callee];
    if (__builtin_expect(import->coercion && ta_coercion_required(invocation, import, intrinsic), 0))
        return ta_start_frame(invocation, &invocation->session.module->functions[import->coercion - 1]) ||
            ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    switch (intrinsic) {
    /* A generator object's frame switch, no effect: here, before the range tests and the request
     * an effect builds. */
    case TA_INTRINSIC_GENERATOR_START: return ta_generator_start(invocation);
    case TA_INTRINSIC_GENERATOR_YIELD: return ta_generator_yield(invocation);
    case TA_INTRINSIC_GENERATOR_RETURN: return ta_generator_return(invocation);
    case TA_INTRINSIC_GENERATOR_DELEGATE: return ta_generator_delegate(invocation);
    /* A compiled call of a collection's method: its intrinsic while the method is the built-in one. */
    case TA_INTRINSIC_MAP_SET: return ta_map_instruction(invocation, TA_INTRINSIC_MAP_SET, true);
    case TA_INTRINSIC_MAP_GET: return ta_map_instruction(invocation, TA_INTRINSIC_MAP_GET, true);
    case TA_INTRINSIC_MAP_HAS: return ta_map_instruction(invocation, TA_INTRINSIC_MAP_HAS, true);
    case TA_INTRINSIC_MAP_DELETE: return ta_map_instruction(invocation, TA_INTRINSIC_MAP_DELETE, true);
    case TA_INTRINSIC_MAP_CLEAR: return ta_map_instruction(invocation, TA_INTRINSIC_MAP_CLEAR, true);
    case TA_INTRINSIC_SET_ADD_VALUE: return ta_set_instruction(invocation, TA_INTRINSIC_SET_ADD_VALUE, true);
    case TA_INTRINSIC_SET_HAS_VALUE: return ta_set_instruction(invocation, TA_INTRINSIC_SET_HAS_VALUE, true);
    case TA_INTRINSIC_SET_DELETE_VALUE: return ta_set_instruction(invocation, TA_INTRINSIC_SET_DELETE_VALUE, true);
    case TA_INTRINSIC_SET_CLEAR: return ta_set_instruction(invocation, TA_INTRINSIC_SET_CLEAR, true);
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
    case TA_INTRINSIC_ARRAY_PLAIN_VISIT: return ta_array_plain_visit(invocation);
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
    case TA_INTRINSIC_PROPERTY_WRITE:
        if (ta_sparse_element_write(invocation)) return true;
        return ta_vm_property_on(invocation, intrinsic, NULL);
    case TA_INTRINSIC_PROPERTY_READ: case TA_INTRINSIC_PROPERTY_HAS: case TA_INTRINSIC_ARRAY_LOOKUP_METHOD:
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
        if (__builtin_expect(read.value == ta_proxy_on_chain(), 0)) /* A Proxy on its chain: the general read runs its trap. */
            return ta_push_slot(invocation, ta_pack_value(TA_RECORD, ref)) && ta_push_slot(invocation, ta_pack_value(TA_STRING, name)) &&
                ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_READ, NULL);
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
    case TA_INTRINSIC_ARRAY_HAS:
        if (__builtin_expect(invocation->hot.has_prototype_proxies, 0)) {
            double array = ta_pop(invocation), index = ta_pop(invocation);
            if (!ta_push_slot(invocation, ta_pack_value(TA_NUMBER, index)) ||
                !ta_push_slot(invocation, ta_pack_value(TA_ARRAY, array))) return false;
            return ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_HAS, NULL);
        }
        return ta_array_instruction(invocation, intrinsic);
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
        return ta_call_native(invocation, (ta_native_frame){invocation->session.module->functions[callee].type->count - 3u, true,
            intrinsic == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME, false, false, true});
    case TA_INTRINSIC_CONSTRUCT_BOUND_FRAME:
        return ta_call_native(invocation, (ta_native_frame){invocation->session.module->functions[callee].type->count - 4u, true, true, true, false, true});
    case TA_INTRINSIC_CALL_NATIVE: case TA_INTRINSIC_CALL_NATIVE_PAIR:
        return ta_call_native(invocation, (ta_native_frame){intrinsic == TA_INTRINSIC_CALL_NATIVE_PAIR ? 2 : 1, false, false, false, false, false});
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
    case TA_INTRINSIC_STRING_PART_DEFAULT: case TA_INTRINSIC_STRING_PART_TEXT:
        return ta_string_part(invocation, intrinsic == TA_INTRINSIC_STRING_PART_TEXT);
    case TA_INTRINSIC_STRING_JOIN_2: case TA_INTRINSIC_STRING_JOIN_3: case TA_INTRINSIC_STRING_JOIN_4:
    case TA_INTRINSIC_STRING_JOIN_5: case TA_INTRINSIC_STRING_JOIN_6: case TA_INTRINSIC_STRING_JOIN_7:
    case TA_INTRINSIC_STRING_JOIN_8:
        return ta_string_join(invocation, 2u + (intrinsic - TA_INTRINSIC_STRING_JOIN_2));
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
        return (invocation->hot.builtins_patched ||
                ta_object_type(ta_tag_kind(invocation->hot.values[invocation->hot.value_count - 2].bits))) ?
            ta_json_call(invocation, TA_INTRINSIC_JSON_PARSE) : ta_parse_json(invocation);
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
    case TA_INTRINSIC_OBJECT_PROTOTYPE: case TA_INTRINSIC_OBJECT_KEYS: case TA_INTRINSIC_OBJECT_NAMES:
        if (ta_own_query_step(invocation, intrinsic)) return true;
        break; /* The listing and the prototype below. */
    case TA_INTRINSIC_OBJECT_HAS_OWN: {
        if (ta_own_query_step(invocation, intrinsic)) return true;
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
        if (ta_own_query_step(invocation, intrinsic)) return true;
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
    case TA_INTRINSIC_TYPE_ERROR: return ta_type_error_intrinsic(invocation);
    case TA_INTRINSIC_PROXY_TARGET: case TA_INTRINSIC_PROXY_HANDLER: return ta_proxy_part(invocation, intrinsic);
    case TA_INTRINSIC_ORDINARY_OPERATION: return ta_ordinary_operation_intrinsic(invocation);
    case TA_INTRINSIC_JSON_QUOTE: case TA_INTRINSIC_JSON_PARSE_SOURCE: case TA_INTRINSIC_JSON_WRAPPER: case TA_INTRINSIC_JSON_IS_RAW:
    case TA_INTRINSIC_JSON_NATIVE:
        return ta_json_leaf(invocation, intrinsic);
    case TA_INTRINSIC_REGEXP_COMPOSE: case TA_INTRINSIC_REGEXP_SUBSTRING: case TA_INTRINSIC_REGEXP_CODE_UNIT:
    case TA_INTRINSIC_REGEXP_STRING_ITERATOR: case TA_INTRINSIC_REGEXP_ITERATOR: case TA_INTRINSIC_REGEXP_ORIGINAL:
        return ta_regexp_leaf(invocation, intrinsic);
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
        /* A guest base constructor that is its own new target, neither bound nor a Proxy, whose
         * prototype is a record's data field: an ordinary object of it at once (OrdinaryCreateFromConstructor),
         * without ta_construct_receiver's unwrapping. Anything else, untouched, takes that path. */
        if (callee_value.bits == target.bits && ta_tag_kind(target.bits) == TA_FUNCTION) {
            /* The prototype an earlier new of the same constructor found, while no prototype has been
             * written and nothing collected since: the constructor's record is marked a prototype, so
             * a write of its prototype property moves field_epoch. */
            const ta_function_prototype_read *read = ta_function_prototype_entry(&invocation->hot, ta_construct_key(target));
            if (read->callee == ta_construct_key(target) && read->epoch == invocation->hot.field_epoch &&
                invocation->hot.root != NULL) {
                if (!ta_new_record(invocation, NULL, NULL)) return false;
                ta_record *instance = ta_new_record_at(invocation, ta_pop(invocation));
                instance->prototype.bits = read->prototype;
                return ta_push_slot(invocation, ta_record_ref(instance));
            }
        }
        if (callee_value.bits == target.bits && ta_tag_kind(target.bits) == TA_FUNCTION && !ta_bound_at(invocation, target) &&
            !ta_proxy_object(invocation, target) && ta_guest_function_value(invocation, ta_unpack_scalar(target))) {
            uint8_t callable = ta_function_info(invocation, target).callable_kind;
            ta_binary64 properties = target;
            if ((callable == TA_JS_CONSTRUCTOR || callable == TA_JS_CLASS) && ta_function_properties(invocation, &properties)) {
                ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
                uint64_t prototype = ta_tag_prefix(TA_VOID);
                ta_record_lookup(invocation, (ta_record_key){ta_record_at(invocation, ta_unpack_scalar(properties)), &key}, &prototype);
                if (ta_tag_kind(prototype) == TA_RECORD) {
                    if (!ta_ensure_root(invocation) || !ta_new_record(invocation, NULL, NULL)) return false;
                    ta_record *instance = ta_new_record_at(invocation, ta_pop(invocation));
                    instance->prototype.bits = prototype;
                    ta_mark_prototype(invocation, instance->prototype);
                    ta_mark_prototype(invocation, properties);
                    *ta_function_prototype_entry(&invocation->hot, ta_construct_key(target)) =
                        (ta_function_prototype_read){ta_construct_key(target), prototype, invocation->hot.field_epoch};
                    return ta_push_slot(invocation, ta_record_ref(instance));
                }
            }
        }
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
    case TA_INTRINSIC_INSTANCE_METHOD: {
        ta_binary64 constructor = invocation->hot.values[invocation->hot.value_count - 1];
        if (!ta_object_type(ta_tag_kind(constructor.bits)))
            return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Right operand of instanceof must be an object");
        uint32_t frames = invocation->session.frame_count;
        if (!ta_push_slot(invocation, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_HASINSTANCE)) ||
            !ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_READ, NULL)) return false;
        if (invocation->session.frame_count > frames) return true;
        ta_binary64 *method = &invocation->hot.values[invocation->hot.value_count - 1];
        ta_binary64 ordinary = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE);
        if (method->bits == ordinary.bits || ta_tag_kind(method->bits) == TA_NULL || ta_tag_kind(method->bits) == TA_VOID)
            *method = ta_bound_at(invocation, constructor) ? ordinary : ta_pack_value(TA_VOID, 0);
        return true;
    }
    case TA_INTRINSIC_ORDINARY_INSTANCE: {
        if (__builtin_expect(invocation->hot.has_guest_accessors || invocation->hot.has_proxies, 0)) {
            ta_binary64 constructor = invocation->hot.values[invocation->hot.value_count - 1];
            ta_binary64 candidate = invocation->hot.values[invocation->hot.value_count - 2];
            uint8_t kind = ta_tag_kind(constructor.bits);
            if ((kind == TA_NATIVE || kind == TA_FUNCTION) && ta_object_type(ta_tag_kind(candidate.bits)) && !ta_bound_at(invocation, constructor)) {
                /* OrdinaryHasInstance in builtins/object.ts, answering a raw truth: a Proxy on the candidate's chain (its
                 * [[GetPrototypeOf]]), a callable Proxy, or a prototype read through a getter or a Proxy. */
                bool generic = ta_proxy_object(invocation, constructor) || ta_chain_has_proxy(invocation, candidate);
                if (!generic) {
                    ta_binary64 holder = constructor;
                    if (!ta_function_properties(invocation, &holder)) return false;
                    ta_key proto_key = ta_fixed_key(TA_FIELD_PROTOTYPE);
                    uint64_t raw = ta_tag_prefix(TA_VOID);
                    generic = ta_tag_kind(holder.bits) == TA_RECORD &&
                        ta_record_lookup(invocation, (ta_record_key){ta_record_at(invocation, ta_unpack_scalar(holder)), &proto_key}, &raw) &&
                        (ta_tag_kind(raw) == TA_ACCESSOR || raw == ta_proxy_on_chain());
                }
                if (generic) {
                    ta_binary64 arguments[] = {constructor, candidate};
                    invocation->hot.value_count -= 2;
                    return ta_call_builtin_bc(invocation, &(ta_builtin_bc_call){TA_BUILTIN_BC_OBJ_HAS_INSTANCE, arguments, 2, false, TA_TRAP_HAS});
                }
            }
        }
        return ta_ordinary_instance(invocation);
    }
    case TA_INTRINSIC_REQUIRE_OBJECT:
        return ta_object_type(ta_tag_kind(invocation->hot.values[invocation->hot.value_count - 1].bits)) ||
            ta_language_error(invocation, TA_ERROR_TYPEERROR, "Iterator result must be an object");
    case TA_INTRINSIC_ITERATOR_FALLBACK:
        return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Value is not iterable");
    case TA_INTRINSIC_BIGINT_AS_INT_N: case TA_INTRINSIC_BIGINT_AS_UINT_N:
        return ta_bigint_width(invocation, intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N);
    case TA_INTRINSIC_RESUME_KIND: return ta_push(invocation, invocation->session.resume_kind);
    case TA_INTRINSIC_GENERATOR_COMPLETE: return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    case TA_INTRINSIC_HOST_REQUEST: return ta_host_request(invocation);
    case TA_INTRINSIC_SESSION_READ: case TA_INTRINSIC_SESSION_WRITE:
        return ta_session_variable(invocation, intrinsic);
    case TA_INTRINSIC_PRIVATE_NAME: return ta_private_name(invocation);
    case TA_INTRINSIC_CALL_OVERFLOW: return ta_take_overflow(invocation);
    default: break;
    }
    if ((intrinsic >= TA_INTRINSIC_ARRAY_NEW && intrinsic <= TA_INTRINSIC_ARRAY_UNPACK) ||
        intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH ||
        (intrinsic >= TA_INTRINSIC_ARRAY_POP && intrinsic <= TA_INTRINSIC_ARRAY_IS_ARRAY))
        return ta_array_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_ITER_MAKE && intrinsic <= TA_INTRINSIC_ITER_RESULT_VALUE)
        return ta_iter_instruction(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_OBJECT_KEYS && intrinsic <= TA_INTRINSIC_REFLECT_KEYS) {
        ta_binary64 listed = invocation->hot.values[invocation->hot.value_count - 1];
        uint8_t kind = ta_tag_kind(listed.bits);
        /* The keys intrinsic meets a Proxy only as for-in's step up the chain (lower-tree-statement.c; Object.keys
         * reaches a Proxy through its native): the loop tests each name at its visit (own_enumerable), so the
         * proxy lists its names, and its getOwnPropertyDescriptor runs once per key, as EnumerateObjectProperties'. */
        if (__builtin_expect((kind == TA_PROXY || kind == TA_FUNCTION) && ta_proxy_object(invocation, listed), 0))
            return ta_proxy_listing(invocation, intrinsic == TA_INTRINSIC_OBJECT_KEYS ? TA_INTRINSIC_OBJECT_NAMES : intrinsic);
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
        return ta_map_instruction(invocation, intrinsic, false);
    if ((intrinsic >= TA_INTRINSIC_SET_ADD_VALUE && intrinsic <= TA_INTRINSIC_SET_DELETE_VALUE) ||
        (intrinsic >= TA_INTRINSIC_SET_NEW && intrinsic <= TA_INTRINSIC_SET_FROM_STRING))
        return ta_set_instruction(invocation, intrinsic, false);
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
    if (intrinsic == TA_INTRINSIC_LINKED_CALL_FRAME) invocation->session.linked_import = callee;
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
            return ta_push_slot(invocation, operation->global_slot ? invocation->session.globals[operation->global_slot - 1] :
                (ta_binary64){.bits = operation->bits});
        case TA_OP_GLOBAL_SET:
            invocation->session.globals[operation->global_slot - 1] = invocation->hot.values[--invocation->hot.value_count]; break;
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
        case TA_OP_MEMORY_SIZE: return ta_push(invocation, invocation->session.pages);
        case TA_OP_MEMORY_GROW: {
            uint32_t delta = ta_integer_bits(ta_pop(invocation)), previous = invocation->session.pages;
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
            if (!ta_start_frame(invocation, &invocation->session.module->functions[callee])) {
                invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            break;
        }
        case TA_OP_CALL: case TA_OP_CALL_INDIRECT: {
            uint32_t callee = operation->argument;
            if (operation->opcode == TA_OP_CALL_INDIRECT) {
                const ta_funcref_table *table = &invocation->session.module->tables[operation->table_index];
                uint32_t slot = ta_integer_bits(ta_pop(invocation));
                if (slot >= table->length || table->slots[slot] == 0)
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                callee = table->slots[slot] - 1;
                const ta_type *actual = invocation->session.module->functions[callee].type;
                const ta_type *expected = &invocation->session.module->types[operation->argument];
                if (actual != expected && (actual->result != expected->result ||
                    !ta_equal((ta_bytes){actual->arguments, actual->count},
                              (ta_bytes){expected->arguments, expected->count})))
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
            }
            if (callee < invocation->session.module->import_count) return ta_step_intrinsic(invocation, callee);
            if (!ta_start_frame(invocation, &invocation->session.module->functions[callee])) {
                invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            break;
        }
        default: return ta_step_f32(invocation, operation);
    }
    return true;
}

static int ta_bc_strings_equal(const ta_tinyscript_executor *invocation, double left_ref, double right_ref);

/* A transactional call of a fast_entry function, nested depth calls deep. */
typedef struct {
    const ta_prepared_function *function;
    ta_fast_call *call;
    uint32_t depth;
} ta_fast_bc_call;

enum { TA_FAST_BC_DEPTH = 3 };

/* Runs a fast_entry function's register code in registers on the C stack, without a frame:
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
    uint32_t lanes = fn->lanes;
    locals[0] = call->receiver;
    for (uint32_t i = 0; i < lanes; ++i) locals[1 + i] = i < count ? call->arguments[i] : undefined;
    locals[lanes + 1] = call->callee;
    locals[lanes + 2] = undefined;
    locals[lanes + 3] = (ta_binary64){.number = (double)count};
    for (uint32_t i = lanes + 4u; i < fn->root_count; ++i) locals[i].bits = 0;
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
            case TA_BC_GLOBAL_GET: locals[ip->dst] = state->session.globals[ip->aux - 1u]; break;
            case TA_BC_GLOBAL_INIT_GET:
                if (state->session.globals[(ip->b | (uint32_t)ip->c << 8) - 1u].number == 0) goto bail;
                locals[ip->dst] = state->session.globals[ip->aux - 1u];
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
                else if (sub == TA_NUMERIC_REMAINDER) out = ta_number_remainder(left, right);
                else if (sub == TA_NUMERIC_POWER) out = ta_number_power(left, right);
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
                else if (ta_tag_kind(receiver.bits) == TA_ARRAY && name == state->session.module->length_offset && name >= 0) {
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
                if (!map || !ta_collection_plain(state, map, TA_MAP) || !ta_make_key(state, &key)) goto bail;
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
                const ta_tinyscript_module *module = state->session.module;
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                uint32_t supplied = ip->a;
                ta_binary64 callee = locals[regs[1]];
                if (request->depth + 1u >= TA_FAST_BC_DEPTH || supplied > 4u || !module->plain_dispatch ||
                    ip->aux + 1u != module->dispatch || ta_tag_kind(callee.bits) != TA_FUNCTION) goto bail;
                uint32_t slot = ta_function_target(state, ta_unpack_scalar(callee));
                const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
                if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] <= module->import_count) goto bail;
                const ta_prepared_function *target = &module->functions[table->slots[slot] - 1];
                if (!target->fast_entry || !target->dispatch_match) goto bail;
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

bool ta_run_fast_function(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
    return fn->fast_entry && ta_run_fast_bc(state, &(ta_fast_bc_call){fn, call, 0});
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
    frame->return_mode = TA_RETURN_PLAIN;
    uint32_t base = invocation->hot.value_count -= call.supplied + 2u;
    frame->value_base = base;
    ta_binary64 *locals = frame->locals;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    uint32_t lanes = call.arity - function->dropped_lanes, copied = call.supplied < lanes ? call.supplied : lanes;
    locals[0] = call.window[0];
    for (uint32_t i = 0; i < copied; ++i) locals[1 + i] = call.window[2 + i];
    for (uint32_t i = copied; i < lanes; ++i) locals[1 + i] = undef;
    locals[lanes + 1] = call.window[1];
    locals[lanes + 2] = undef;
    locals[lanes + 3].number = (double)call.supplied;
    ta_fill_frame(locals, function, lanes + 4u);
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
    const ta_tinyscript_module *module = state->session.module;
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
            /* Generator.prototype.next, return and throw on a record: the generator resumes as
             * ta_call_window resumes it, none of whose routes before that is theirs. */
            _Static_assert(TA_NATIVE_GENERATOR_RETURN == TA_NATIVE_GENERATOR_NEXT + 1 &&
                           TA_NATIVE_GENERATOR_THROW == TA_NATIVE_GENERATOR_NEXT + 2, "next, return and throw are consecutive");
            if (id - TA_NATIVE_GENERATOR_NEXT <= 2u && ta_tag_kind(window[0].bits) == TA_RECORD && !module->linked) {
                state->hot.value_count -= used;
                return ta_generator_resume(state, &(ta_generator_call){.receiver = window[0], .method = id,
                    .value = supplied ? window[2] : ta_pack_value(TA_VOID, 0)});
            }
            if (id != 0 && id < TA_NATIVE_COUNT && id != TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) {
                bool hooked = false;
                for (uint8_t i = 0; i < module->dispatch_hook_count; ++i)
                    if (module->dispatch_hook_natives[i] == id) { hooked = true; break; }
                if (!hooked)
                    return ta_call_native(state, (ta_native_frame){supplied, false, false, false, false, true});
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
        if (kind == TA_PROXY || kind == TA_NAMESPACE) return true; /* Its traps or its exports answer. */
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
    const ta_bc_op *site; /* The read's instruction, for the site cache (ta_bc_record_read); NULL for none. */
} ta_bc_cache_outcome;

/* Whether a value of the kind is a Map, a Set, a WeakMap or a WeakSet, a table whose methods its
 * prototype's chain holds. */
static inline bool ta_bc_collection_kind(uint8_t kind)
{
    return kind == TA_MAP || kind == TA_SET || kind == TA_WEAK_MAP || kind == TA_WEAK_SET;
}

/* A Map's, Set's, WeakMap's or WeakSet's method by name, while it has no own properties
 * (ta_bc_cache_array_or_native), or 0: a native's word is never 0. */
static __attribute__((noinline)) uint64_t ta_bc_collection_method(const ta_tinyscript_executor *invocation, ta_binary64 receiver, int32_t name)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    uint32_t slot = ta_collection_cache_index(name, kind);
    if (!ta_cache_epoch_valid(&invocation->hot, invocation->hot.collection_fields[slot].epoch) ||
        invocation->hot.collection_fields[slot].name != name || invocation->hot.collection_fields[slot].kind != kind) return 0;
    const ta_object *obj = ta_object_at(invocation, ta_unpack_scalar(receiver), TA_OBJECT_TABLE);
    return obj == NULL || obj->value.table->properties ? 0 : invocation->hot.collection_fields[slot].value;
}

static void ta_bc_cache_array_or_native(ta_tinyscript_executor *invocation, ta_binary64 receiver,
                                        const ta_bc_cache_outcome *outcome)
{
    int32_t name = outcome->opcode == TA_BC_VALUE_READ_FIELD
        ? (int32_t)outcome->second.number : (int32_t)outcome->second.bits;
    uint8_t receiver_kind = ta_tag_kind(receiver.bits);
    /* A method, or a well-known symbol Symbol holds (Symbol.replace, read by every replace). */
    if (receiver_kind == TA_NATIVE && !invocation->hot.builtins_patched &&
        (ta_tag_kind(outcome->result.bits) == TA_NATIVE || ta_tag_kind(outcome->result.bits) == TA_SYMBOL) &&
        name >= 0 && (uint32_t)name < TA_LINKED_BASE) {
        uint32_t native_id = (uint32_t)receiver.bits;
        uint32_t slot = ((native_id * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
        invocation->native_fields[slot].native = native_id;
        invocation->native_fields[slot].name = name;
        /* An own property changes only as the realm's built-ins are patched; an inherited one, from
         * Function.prototype or Object.prototype, also on a prototype write (field_epoch). */
        const ta_record *own = ta_cached_function_record(invocation, receiver);
        ta_key key;
        uint64_t word;
        bool owned = own != NULL && ta_property_key(invocation, ta_pack_value(TA_STRING, name), &key) &&
            ta_record_own(own, &key, &word) && word == outcome->result.bits;
        invocation->native_fields[slot].epoch = owned ? 0 : invocation->hot.field_epoch;
        invocation->native_fields[slot].value = outcome->result.bits;
    } else if (receiver_kind == TA_ARRAY && ta_bc_static_string(name)) {
        const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
        if (array == NULL) return;
        ta_string_view view;
        uint32_t slot = ta_array_cache_index(name);
        if (ta_string_view_at(invocation, (double)name, &view) &&
            ta_equals_ascii(view.units, ta_text("length"))) {
            /* An array's own length, whatever its chain: every session's answer. */
            invocation->hot.array_fields[slot].epoch = invocation->hot.shared_epoch;
            invocation->hot.array_fields[slot].name = name;
            invocation->hot.array_fields[slot].value = TA_ARRAY_LENGTH_MARK;
        } else if (!array->sparse && array->prototype.bits == 0 &&
                   ta_tag_kind(outcome->result.bits) == TA_NATIVE) {
            uint32_t array_proto = ta_implicit_array_prototype(invocation);
            if (array_proto != 0 && ta_bc_chain_has_proxy(invocation, ta_pack_value(TA_ARRAY, (double)array_proto)))
                return;
            if (invocation->hot.root != NULL && ta_bc_chain_has_proxy(invocation, invocation->hot.root->prototype))
                return;
            /* With a guest accessor anywhere, kept when the array's chain holds it as a data property:
             * no getter ran for it. */
            ta_key key;
            uint64_t raw = ta_tag_prefix(TA_VOID);
            if (ta_has_guest_accessors(invocation) && (!ta_property_key(invocation, ta_pack_value(TA_STRING, name), &key) ||
                !ta_array_lookup(invocation, (ta_array_key){array, &key}, &raw) ||
                raw != outcome->result.bits)) return;
            invocation->hot.array_fields[slot].epoch = ta_answer_epoch(&invocation->hot, array_proto, outcome->result.bits);
            invocation->hot.array_fields[slot].name = name;
            invocation->hot.array_fields[slot].value = outcome->result.bits;
        }
    } else if (receiver_kind == TA_STRING && ta_bc_static_string(name) && ta_tag_kind(outcome->result.bits) == TA_NATIVE) {
        /* A string's own properties are its indices and length, never a function: a native came from
         * String.prototype's chain, kept when that chain holds it as a data property, past no proxy. */
        uint32_t string_proto = invocation->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE];
        if (string_proto == 0 || ta_bc_chain_has_proxy(invocation, ta_pack_value(TA_RECORD, (double)string_proto))) return;
        ta_key key;
        uint64_t raw = ta_tag_prefix(TA_VOID);
        if (ta_has_guest_accessors(invocation) && (!ta_property_key(invocation, ta_pack_value(TA_STRING, name), &key) ||
            !ta_chain_lookup(invocation, (ta_key_query){ta_pack_value(TA_RECORD, (double)string_proto), &key}, &raw) ||
            raw != outcome->result.bits)) return;
        uint32_t slot = ta_array_cache_index(name);
        invocation->hot.string_fields[slot].epoch = ta_answer_epoch(&invocation->hot, string_proto, outcome->result.bits);
        invocation->hot.string_fields[slot].name = name;
        invocation->hot.string_fields[slot].value = outcome->result.bits;
    } else if (ta_bc_collection_kind(receiver_kind) && ta_bc_static_string(name) &&
               ta_tag_kind(outcome->result.bits) == TA_NATIVE) {
        /* A collection without own properties reads its prototype's chain, then its kind's intrinsic
         * method: kept when the chain holds the native as a data property, or nothing, past no proxy.
         * Its prototype is marked one, so a write there moves field_epoch. */
        const ta_ordered_table *table = ta_table_at(invocation, ta_unpack_scalar(receiver), receiver_kind);
        if (table == NULL || table->properties) return;
        ta_binary64 parent = ta_parent_ref(invocation, receiver);
        if (ta_tag_kind(parent.bits) != TA_RECORD || ta_bc_chain_has_proxy(invocation, parent)) return;
        ta_key key;
        uint64_t raw = ta_tag_prefix(TA_VOID);
        if (!ta_property_key(invocation, ta_pack_value(TA_STRING, name), &key) ||
            (ta_chain_lookup(invocation, (ta_key_query){parent, &key}, &raw) && raw != outcome->result.bits)) return;
        ta_mark_prototype(invocation, parent);
        uint32_t slot = ta_collection_cache_index(name, receiver_kind);
        /* Without own properties its prototype is its kind's intrinsic one (ta_parent_ref). */
        invocation->hot.collection_fields[slot].epoch = ta_answer_epoch(&invocation->hot, (uint32_t)parent.bits, outcome->result.bits);
        invocation->hot.collection_fields[slot].name = name;
        invocation->hot.collection_fields[slot].kind = receiver_kind;
        invocation->hot.collection_fields[slot].value = outcome->result.bits;
    }
}

/* Remembers, by element type, that a typed array's prototype reads "length" through
 * %TypedArray%.prototype's intrinsic getter: the first own "length" on its chain is that accessor.
 * The getter's call leaves the register loop, so the read's slow path never sees its result: the
 * fast path asks here when it misses. */
static __attribute__((noinline, cold)) void ta_bc_cache_typed_length(ta_tinyscript_executor *invocation, const ta_byte_box *box)
{
    ta_key length;
    if (!ta_property_key(invocation, ta_pack_value(TA_STRING, invocation->session.module->length_offset), &length)) return;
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

/* A name whose value the field cache must not hold, since it changes without a write the cache
 * sees: "length" or "lastIndex" (tail, UTF-16). Its length rules out most names before a compare. */
static inline bool ta_bc_live_name(ta_bytes tail)
{
    static const char length[] = "length", last_index[] = "lastIndex";
    if (tail.length == 2 * (sizeof length - 1)) return ta_equals_ascii(tail, (ta_bytes){(const uint8_t *)length, sizeof length - 1});
    return tail.length == 2 * (sizeof last_index - 1) &&
           ta_equals_ascii(tail, (ta_bytes){(const uint8_t *)last_index, sizeof last_index - 1});
}

static __attribute__((noinline)) void ta_bc_cache_slow_result(ta_tinyscript_executor *invocation,
                                                              const ta_bc_cache_outcome *outcome)
{
    if (outcome->opcode == TA_BC_VALUE_READ_FIELD) {
        ta_bc_cache_array_or_native(invocation, outcome->first, outcome);
    } else if (outcome->opcode == TA_BC_PROPERTY_READ) {
        uint8_t receiver_kind = ta_tag_kind(outcome->first.bits);
        uint8_t key_kind = ta_tag_kind(outcome->second.bits);
        if (key_kind == TA_STRING && (receiver_kind == TA_ARRAY || receiver_kind == TA_NATIVE ||
                                      ta_bc_collection_kind(receiver_kind))) {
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
                    ta_note_cached_record(&invocation->hot, proto_ref);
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
            key.type == TA_STRING && !ta_bc_live_name(key.tail)) {
            uint32_t cache_ref = (record->field_count == 0 && ta_tag_kind(record->prototype.bits) == TA_RECORD &&
                                  (uint32_t)record->prototype.bits != 0)
                ? (uint32_t)record->prototype.bits : ref;
            ta_field_read *cached = &invocation->hot.fields[ta_field_cache_index(cache_ref, name)];
            ta_note_cached_record(&invocation->hot, cache_ref);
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
        ta_note_cached_record(&invocation->hot, ref);
        invocation->hot.has_fields[slot].object = ref;
        invocation->hot.has_fields[slot].epoch = invocation->hot.field_epoch;
        invocation->hot.has_fields[slot].name = name;
        invocation->hot.has_fields[slot].present = outcome->result.number != 0 ? 1u : 0u;
        if (record->field_count == TA_RECORD_SHAPED && outcome->result.number != 0) {
            ta_key key;
            if (!ta_property_key(invocation, outcome->first, &key)) return;
            const ta_record_shape *shape = record->compact.shape;
            uint32_t found_slot = ta_shape_find(shape, &key);
            if (found_slot < shape->count) {
                uint32_t slot_index = ta_layout_cache_index(shape->identity, name);
                invocation->layout_fields[slot_index].layout = shape->identity;
                invocation->layout_fields[slot_index].name = name;
                invocation->layout_fields[slot_index].slot = found_slot;
                invocation->layout_fields[slot_index].epoch = invocation->layout_epoch;
            }
        }
    }
}

/* A record's property read that missed the caches (read's first and second: the receiver and its
 * static name or well-known symbol), answered by the lookup the general path makes for a record,
 * ta_record_lookup, without its operand stack; then the caches are filled as after that path: a
 * named field read (TA_BC_VALUE_READ_FIELD, its name a string) as ta_read_field fills them. False
 * when the general path must answer: an accessor, a raw getter, a typed array's numeric key. A
 * symbol of a handle is ta_bc_symbol_read's. */
static __attribute__((noinline)) bool ta_bc_symbol_read(ta_tinyscript_executor *invocation, ta_bc_cache_outcome *read);

/* Notes at the read's site what it found for a shaped record of the key (found's): the own field's
 * slot, or the data value its prototype's chain answered (read's result), which a record of the
 * same layout and prototype reads alike while no prototype is written. A live name (length,
 * lastIndex), an accessor or a Proxy's chain is not noted. */
typedef struct { const ta_record *record; const ta_key *key; uint32_t slot; /* UINT32_MAX: not searched yet. */ } ta_bc_site_found;

/* Whether a layout is one of the program's literal layouts, the same in every session; a session's
 * own layouts take identities another session's take too. */
static inline bool ta_bc_literal_layout(uint32_t layout)
{
    return (layout & UINT32_C(0x80000000)) != 0;
}

/* The epoch of an inherited answer for records of layout (0: a record found to lack the name) whose
 * prototype is parent: the program's when the layout and the chain are every session's. */
static inline uint32_t ta_bc_inherited_epoch(const ta_hot_state *hot, const ta_inherited_read *answer)
{
    return answer->layout == 0 || ta_bc_literal_layout(answer->layout) ? ta_answer_epoch(hot, answer->prototype, answer->value)
                                                                         : hot->field_epoch;
}

/* The inherited cache's set of two ways for a layout, a prototype and a name. */
static inline ta_inherited_read *ta_bc_inherited_set(ta_tinyscript_executor *invocation, const ta_inherited_read *query)
{
    uint32_t index = ta_layout_cache_index(query->layout ^ query->prototype * UINT32_C(0x9E3779B1), query->name);
    return &invocation->hot.inherited[index & (TA_INHERITED_CACHE_SIZE - 2u)];
}

/* The answer a set holds for the query's layout, prototype and name, or NULL. */
static inline const ta_inherited_read *ta_bc_inherited_find(const ta_hot_state *hot, const ta_inherited_read *set,
                                                             const ta_inherited_read *query)
{
    for (unsigned way = 0; way < 2; ++way)
        if (set[way].layout == query->layout && set[way].prototype == query->prototype && set[way].name == query->name &&
            ta_cache_epoch_valid(hot, set[way].epoch)) return &set[way];
    return NULL;
}

/* A shaped record's read at a site, as the site's ways answer it (site_reads), inline in the run
 * loop. False when no way holds its layout: the caller asks the other caches. */
typedef struct { const void *site; uint64_t key; const ta_record *record; } ta_bc_site_query;

static inline bool ta_bc_site_hit(const ta_hot_state *hot, const ta_bc_site_query *query, uint64_t *value)
{
    const ta_site_read *entry = &hot->site_reads[ta_site_read_at(query->site)];
    if (entry->site != query->site || entry->key != query->key) return false;
    const ta_record *record = query->record;
    uint32_t layout = record->compact.shape->identity;
    for (unsigned w = 0; w < TA_SITE_WAYS; ++w) {
        const ta_site_way *way = &entry->ways[w];
        if (way->layout != layout || !ta_cache_epoch_valid(hot, way->epoch)) continue;
        if (way->parent == 0) {
            uint64_t own = ta_field_value(record, way->slot);
            if (__builtin_expect(ta_tag_kind(own) == TA_ACCESSOR, 0)) return false;
            *value = own;
            return true;
        }
        if (record->prototype.bits != ta_pack_value(TA_RECORD, way->parent).bits) continue;
        *value = way->value;
        return true;
    }
    return false;
}

static void ta_bc_site_note(ta_tinyscript_executor *invocation, const ta_bc_cache_outcome *read, ta_bc_site_found found)
{
    const ta_record *record = found.record;
    if (!read->site || record->field_count != TA_RECORD_SHAPED || record->indices != TA_INDICES_NONE) return;
    ta_site_read *entry = &invocation->hot.site_reads[ta_site_read_at(read->site)];
    const ta_record_shape *shape = record->compact.shape;
    uint32_t slot = found.slot != UINT32_MAX ? found.slot : ta_shape_find(shape, found.key), parent = 0;
    uint64_t value = read->result.bits;
    if (slot >= shape->count) {
        /* An index is an array's element on the chain, which its writes change without an epoch. */
        if (found.key->type == TA_NUMBER ||
            ta_tag_kind(record->prototype.bits) != TA_RECORD || (uint32_t)record->prototype.bits == 0 ||
            ta_tag_kind(value) == 0 || ta_tag_kind(value) == TA_ACCESSOR ||
            (found.key->type == TA_STRING && ta_bc_live_name(found.key->tail))) return;
        parent = (uint32_t)record->prototype.bits;
    }
    /* A literal layout's slot is every session's; an inherited value is too when its chain is the
     * image's. Anything else is the session's own. */
    const ta_hot_state *hot = &invocation->hot;
    uint32_t epoch = !ta_bc_literal_layout(shape->identity) ? hot->field_epoch
                   : parent == 0 ? hot->shared_epoch : ta_answer_epoch(hot, parent, value);
    if (entry->site != read->site || entry->key != read->second.bits) {
        ta_zero(entry, sizeof *entry);
        entry->site = read->site;
        entry->key = read->second.bits;
    }
    /* The newest layout first: a site that reads more layouts than it has ways keeps the latest. */
    _Static_assert(TA_SITE_WAYS == 2, "a note moves the first way to the second");
    if (entry->ways[0].layout != shape->identity) entry->ways[1] = entry->ways[0];
    entry->ways[0] = (ta_site_way){shape->identity, parent, slot, epoch, value};
}

static __attribute__((noinline)) bool ta_bc_record_read(ta_tinyscript_executor *invocation, ta_bc_cache_outcome *read)
{
    const ta_record *record = ta_record_at(invocation, (double)(uint32_t)read->first.bits);
    /* The run loop asked the site's ways (ta_bc_site_hit) for a name; a symbol's are asked here. */
    if (record != NULL && read->site != NULL && ta_tag_kind(read->second.bits) == TA_SYMBOL &&
        record->field_count == TA_RECORD_SHAPED && record->indices == TA_INDICES_NONE &&
        ta_bc_site_hit(&invocation->hot, &(ta_bc_site_query){read->site, read->second.bits, record}, &read->result.bits))
        return true;
    /* A shaped record's layout lists
     * every own key, so an inherited read cached for its layout, its prototype and the name answers
     * before the key is made: the name is none of its own. A site whose ways other layouts took
     * finds it here. */
    if (record != NULL && record->field_count == TA_RECORD_SHAPED && record->indices == TA_INDICES_NONE &&
        ta_tag_kind(record->prototype.bits) == TA_RECORD && (uint32_t)record->prototype.bits != 0 &&
        ((int32_t)read->second.bits < 0 || ta_tag_kind(read->second.bits) == TA_STRING)) { /* A handle's symbol shares no entry. */
        ta_inherited_read query = {.layout = record->compact.shape->identity, .prototype = (uint32_t)record->prototype.bits,
                                   .name = (int32_t)read->second.bits};
        const ta_inherited_read *inherited =
            ta_bc_inherited_find(&invocation->hot, ta_bc_inherited_set(invocation, &query), &query);
        if (inherited) {
            /* Answered for the layout: no entry per instance, which would push other reads out. */
            read->result.bits = inherited->value;
            return true;
        }
    }
    ta_key key;
    if (record == NULL || !ta_property_key(invocation, read->second, &key) ||
        (ta_typed_indices(record) && ta_numeric_key(&key))) return false;
    /* A name a record lacks is read from its chain, which only a prototype's write (or a
     * collection) changes: both move field_epoch. A shaped record's layout (its identity) lists
     * every own key; a record of one or two fields (layout 0) is asked at once. A well-known
     * symbol's name (-64 to -1) is no static string's, so it is cached as a name is. */
    int32_t name = (int32_t)read->second.bits;
    bool cacheable = key.type == TA_STRING || (key.type == TA_SYMBOL && name < 0 && name >= -64);
    if (__builtin_expect(!cacheable && key.type == TA_SYMBOL, 0)) { /* A handle's. */
        if (!ta_bc_symbol_read(invocation, read)) return false;
        ta_bc_site_note(invocation, read, (ta_bc_site_found){record, &key, UINT32_MAX});
        return true;
    }
    uint32_t parent = (uint32_t)record->prototype.bits, layout = UINT32_MAX;
    const uint64_t *own = NULL; /* The record's own field of the name, when it is found here. */
    uint64_t table_value;
    bool shaped = record->field_count == TA_RECORD_SHAPED;
    uint32_t slot = UINT32_MAX;
    if (shaped) {
        slot = ta_shape_find(record->compact.shape, &key);
        if (slot < record->compact.shape->count) own = ta_field_address((ta_record *)(uintptr_t)record, slot);
        else layout = record->compact.shape->identity;
    } else if (record->field_count < TA_RECORD_TABLE) {
        for (uint32_t i = 0; i < record->field_count; ++i)
            if (ta_same_property(&ta_record_pairs(record)[i].key, &key)) own = &ta_record_pairs(record)[i].value;
        if (!own) layout = 0;
    } else if (ta_map_get(record->table, &key, &table_value)) {
        own = &table_value;
    } else {
        layout = 0; /* A table of fields lacks the name too: its chain answers as a small record's. */
    }
    if (record->indices != TA_INDICES_NONE || !cacheable || ta_tag_kind(record->prototype.bits) != TA_RECORD || parent == 0)
        layout = UINT32_MAX;
    ta_inherited_read query = {.layout = layout, .prototype = parent, .name = name};
    ta_inherited_read *inherited = layout == UINT32_MAX ? NULL : ta_bc_inherited_set(invocation, &query);
    const ta_inherited_read *hit = inherited ? ta_bc_inherited_find(&invocation->hot, inherited, &query) : NULL;
    uint64_t value = ta_tag_prefix(TA_VOID);
    bool live = false;
    if (hit) {
        value = hit->value;
    } else {
        bool found = own && record->indices == TA_INDICES_NONE;
        if (found) value = *own;
        else found = ta_record_lookup(invocation, (ta_record_key){record, &key}, &value);
        if ((!found && __builtin_expect(invocation->hot.has_proxies, 0)) || ta_tag_kind(value) == TA_ACCESSOR ||
            value - ta_tag_prefix(0) < (uint64_t)TA_REGEX_FLAG_GETTER + TA_REGEX_FLAG_GETTERS) return false;
        live = key.type != TA_STRING || ta_bc_live_name(key.tail);
        if (inherited && ta_tag_kind(value) != 0 && (key.type == TA_SYMBOL || !live)) {
            /* The newer answer in the first way, the older in the second: two layouts or prototypes
             * that meet in one set both stay. */
            query.value = value;
            query.epoch = ta_bc_inherited_epoch(&invocation->hot, &query);
            inherited[1] = inherited[0];
            inherited[0] = query;
        }
    }
    read->result.bits = value;
    if (shaped) ta_bc_site_note(invocation, read, (ta_bc_site_found){record, &key, slot});
    if (read->opcode == TA_BC_VALUE_READ_FIELD) {
        if (shaped && own) {
            read->opcode = TA_BC_PROPERTY_READ; /* Its slot in the layout cache, as the property read's. */
        } else {
            if (!live) {
                ta_note_cached_record(&invocation->hot, (uint32_t)read->first.bits);
                invocation->hot.fields[ta_field_cache_index((uint32_t)read->first.bits, (int32_t)read->second.bits)] =
                    (ta_field_read){.object = (uint32_t)read->first.bits, .name = (int32_t)read->second.bits, .value = value};
            }
            return true;
        }
    }
    ta_bc_cache_slow_result(invocation, read);
    return true;
}

/* A record's field named by a symbol of a handle (Symbol.for's, Symbol()'s; read's second): its own
 * or inherited data field, as ta_bc_record_read finds a name's, uncached. False for the general
 * path: a private name (a TypeError when the record lacks it), an accessor or a Proxy's chain. */
static __attribute__((noinline)) bool ta_bc_symbol_read(ta_tinyscript_executor *invocation, ta_bc_cache_outcome *read)
{
    const ta_record *record = ta_record_at(invocation, (double)(uint32_t)read->first.bits);
    ta_key key;
    if (record == NULL || ta_private_symbol(invocation, read->second) || !ta_property_key(invocation, read->second, &key))
        return false;
    uint64_t value = ta_tag_prefix(TA_VOID);
    bool found = ta_record_lookup(invocation, (ta_record_key){record, &key}, &value);
    if ((!found && __builtin_expect(invocation->hot.has_proxies, 0)) || ta_tag_kind(value) == TA_ACCESSOR ||
        value - ta_tag_prefix(0) < (uint64_t)TA_REGEX_FLAG_GETTER + TA_REGEX_FLAG_GETTERS) return false;
    read->result.bits = value;
    return true;
}

/* HasProperty of an ordinary record (the in operator) for a string or symbol key, by the lookup a
 * record read makes: 1 or 0, or -1 for the general path. That path answers while any Proxy exists
 * (a chain may reach its has trap), and for a record with exotic indices or a global's bindings.
 * An array answers 1 for its own element at an integer index (k in O, as the Array methods ask for
 * each index), whatever its chain holds; any other key of an array takes the general path. */
static __attribute__((noinline)) int ta_bc_record_has(ta_tinyscript_executor *invocation, ta_binary64 receiver, ta_binary64 key_value)
{
    uint8_t kind = ta_tag_kind(key_value.bits);
    if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        const ta_array *array = kind == TA_NUMBER ? ta_array_at(invocation, (double)(uint32_t)receiver.bits) : NULL;
        double d = key_value.number;
        const ta_ordered_table *sparse = array ? array->sparse : NULL;
        if (array == NULL || !(d >= 0 && d < (double)(sparse ? sparse->used : array->count))) return -1;
        uint32_t index = (uint32_t)d;
        return (double)index == d && (!sparse ||
            (sparse->entries[index].key.type == TA_NUMBER && sparse->entries[index].key.value == d)) ? 1 : -1;
    }
    if ((kind != TA_STRING && kind != TA_SYMBOL) || invocation->hot.has_proxies) return -1;
    const ta_record *record = ta_record_at(invocation, (double)(uint32_t)receiver.bits);
    ta_key key;
    if (record == NULL || record->indices != TA_INDICES_NONE || record->builtin_namespace ||
        !ta_property_key(invocation, key_value, &key) || (kind == TA_SYMBOL && ta_private_symbol(invocation, key_value))) return -1;
    uint64_t value;
    if (!ta_record_lookup(invocation, (ta_record_key){record, &key}, &value)) return 0;
    return value == ta_proxy_on_chain() ? -1 : 1; /* A namespace parent's exports answer on the general path. */
}

/* A named field read on a module namespace (read's first, its second the name): the export's live
 * value, as its module reads it. False for the general path: a name that is no export, or a binding
 * still uninitialized. */
static __attribute__((noinline)) bool ta_bc_namespace_read(ta_tinyscript_executor *invocation, ta_bc_cache_outcome *read)
{
    int32_t name = (int32_t)read->second.bits;
    const ta_object *object = ta_object_at(invocation, ta_unpack_scalar(read->first), TA_OBJECT_NAMESPACE);
    if (!object || !ta_bc_static_string(name)) return false;
#ifdef TA_DEBUG_CACHE_ORACLE
    ta_key key;
    if (!ta_property_key(invocation, read->second, &key)) return false;
    const ta_namespace_entry *entry = ta_module_namespace_find(invocation, read->first, &key);
    if (!entry) return false;
    return ta_module_namespace_read(invocation, entry, &read->result);
#else
    const ta_namespace_descriptor *descriptor = &invocation->session.program->namespaces[object->value.namespace_index];
    ta_namespace_read *cached = &invocation->hot.namespace_reads[((uint32_t)name ^ object->value.namespace_index * 7u) & (TA_NAMESPACE_CACHE_SIZE - 1u)];
    if (cached->descriptor != descriptor || cached->name != name) {
        ta_key key;
        if (!ta_property_key(invocation, read->second, &key)) return false;
        const ta_namespace_entry *entry = ta_module_namespace_find(invocation, read->first, &key);
        if (!entry) return false;
        *cached = (ta_namespace_read){descriptor, name, (uint32_t)(entry - descriptor->exports)};
    }
    return ta_module_namespace_read(invocation, &descriptor->exports[cached->export_index], &read->result);
#endif
}

/* String.prototype's methods from charCodeAt to toWellFormed on a string receiver whose arguments are
 * strings, numbers or undefined: converting them runs no guest code and their results are no longer
 * than the receiver, so with that much room on the heap they answer without the dispatch. */
static __attribute__((noinline)) bool ta_bc_text_method(ta_tinyscript_executor *invocation, const ta_method_call *call, ta_binary64 *out)
{
    ta_binary64 arguments[2] = {call->argument, call->second};
    for (uint32_t i = 0; i < 2; ++i) {
        uint8_t kind = ta_tag_kind(arguments[i].bits);
        if (kind != TA_STRING && kind != TA_NUMBER && kind != TA_VOID) return false;
    }
    ta_string_view view;
    if (!ta_string_view_at(invocation, ta_unpack_scalar(call->receiver), &view)) return false;
    const ta_arena *arena = ta_heap_arena(invocation);
    if (arena->capacity - arena->used < view.units.length + 512u || invocation->hot.value_count + 4u > TA_VALUE_DEPTH) return false;
    uint32_t base = invocation->hot.value_count;
    if (!ta_invoke_text_method(invocation, call)) return false;
    *out = invocation->hot.values[invocation->hot.value_count - 1u];
    invocation->hot.value_count = base;
    return true;
}

/* Whether RegExp.prototype.test on the record runs the built-in exec (RegExpExec, 22.2.7.1): its only
 * own property is lastIndex, its prototype the realm's RegExp.prototype, whose exec, found on its
 * chain, is the built-in. That last is remembered until a prototype is written (field_epoch). */
bool ta_plain_regexp(ta_tinyscript_executor *invocation, ta_binary64 receiver)
{
    uint32_t prototype = invocation->hot.well_known[TA_WELL_KNOWN_REGEXP_PROTOTYPE];
    const ta_record *record = ta_record_at(invocation, ta_unpack_scalar(receiver));
    if (!prototype || !record || record->field_count != 1 || record->prototype.bits != ta_pack_value(TA_RECORD, prototype).bits) return false;
    if (invocation->hot.regexp_exec_epoch == invocation->hot.field_epoch) return true;
    ta_key exec = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
    uint64_t method = ta_tag_prefix(TA_VOID);
    if (!ta_chain_lookup(invocation, (ta_key_query){ta_pack_value(TA_RECORD, prototype), &exec}, &method) ||
        method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits) return false;
    invocation->hot.regexp_exec_epoch = invocation->hot.field_epoch;
    return true;
}

/* A tail call (PrepareForTailCall 15.10.3): the caller's frame, at the top, and the call; next, the
 * callee's frame that took its place, or NULL with the error its push raised. */
typedef struct { ta_frame *frame; const ta_bc_op *ip; const uint8_t *args; ta_frame *next; } ta_bc_tail_call;
enum { TA_BC_TAIL_ARGUMENTS = 16, TA_BC_TAIL_JUMPS = 8 };

/* Whether the call at ip, a TA_BC_CALL_GUEST or TA_BC_DISPATCH_CALL with a result, is in tail
 * position (HasCallInTailPosition, 15.10.2): the op after it, or the end of the plain jumps from
 * there, returns its result, and no handler covers it, so nothing of the function runs after it.
 * Every function is strict code, where such a call is a tail call. Asked only past the inline
 * frames, where the call would grow the frames. */
static __attribute__((noinline)) bool ta_bc_tail_position(const ta_prepared_function *fn, const ta_bc_op *ip)
{
    uint32_t site = (uint32_t)(ip - fn->bc), at = site + 1u;
    if (ip->opcode == TA_BC_CALL_GUEST && (ip->c & 0x80u) == 0) return false;
    for (uint32_t jumps = 0; jumps < TA_BC_TAIL_JUMPS && at < fn->bc_count && fn->bc[at].opcode == TA_BC_JMP && fn->bc[at].c == 0; ++jumps)
        at = fn->bc[at].aux;
    if (at >= fn->bc_count || fn->bc[at].opcode != TA_BC_RETURN || fn->bc[at].a == 0 || fn->bc[at].dst != ip->dst) return false;
    for (uint32_t k = 0; k < fn->bc_handler_count; ++k)
        if (fn->bc_handlers[k].start <= site && site < fn->bc_handlers[k].end) return false;
    return true;
}

/* A direct call's (TA_BC_CALL_GUEST): the callee's frame takes the caller's when it has register
 * code, its arguments in its first locals as TA_BC_CALL_GUEST passes them. */
static bool ta_bc_tail_guest(ta_tinyscript_executor *invocation, ta_bc_tail_call *tail)
{
    const ta_bc_op *ip = tail->ip;
    const ta_prepared_function *target = &invocation->session.module->functions[ip->aux];
    const ta_binary64 *locals = tail->frame->locals;
    uint32_t argc = ip->c & 0x7fu, base = tail->frame->value_base;
    if (target->bc == NULL || argc > TA_BC_TAIL_ARGUMENTS) return false;
    ta_binary64 moved[TA_BC_TAIL_ARGUMENTS];
    if (argc > 2u) {
        const uint8_t *regs = tail->args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) moved[k] = locals[regs[k]];
    } else {
        if (argc >= 1u) moved[0] = locals[ip->a];
        if (argc >= 2u) moved[1] = locals[ip->b];
    }
    ta_pop_frame(invocation);
    invocation->hot.value_count = base;
    ta_frame *next = tail->next = ta_push_frame(invocation, target->frame_width);
    if (next == NULL) return true;
    next->function = target;
    next->position = 0;
    next->generator = 0;
    next->truth_result = false;
    next->return_mode = TA_RETURN_PLAIN;
    next->value_base = base;
    for (uint32_t k = 0; k < argc; ++k) next->locals[k] = moved[k];
    ta_fill_frame(next->locals, target, argc);
    return true;
}

/* Replaces the caller's frame by the callee's when the callee is a guest function the plain dispatch
 * reaches with register code and the caller's return does nothing but give its result: not a
 * generator's, a trap's, a constructor's or one a truth result waits on. False leaves everything as
 * it was, for the dispatch call, whose result the RETURN after it gives. */
static __attribute__((noinline)) bool ta_bc_tail_frame(ta_tinyscript_executor *invocation, ta_bc_tail_call *tail)
{
    const ta_tinyscript_module *module = invocation->session.module;
    const ta_bc_op *ip = tail->ip;
    const ta_frame *frame = tail->frame;
    ta_binary64 *locals = frame->locals;
    if (invocation->session.frame_count < TA_FRAME_INLINE || frame->generator != 0 || frame->return_mode != TA_RETURN_PLAIN ||
        frame->truth_result || invocation->session.frame_count == invocation->session.initializing) return false;
    if (ip->opcode == TA_BC_CALL_GUEST) return ta_bc_tail_guest(invocation, tail);
    const uint8_t *regs = tail->args + ta_bc_args_offset(ip);
    ta_binary64 callee = locals[regs[1]];
    uint32_t supplied = ip->a;
    if (ta_tag_kind(callee.bits) != TA_FUNCTION || module->plain_dispatch == NULL || ip->aux + 1u != module->dispatch ||
        supplied > TA_BC_TAIL_ARGUMENTS) return false;
    int32_t raw = (int32_t)callee.bits;
    uint32_t slot = raw >= 0 ? (uint32_t)raw : 0;
    if (raw < 0) {
        const ta_object *entry = ta_session_object_at(invocation, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
        const ta_closure *closure = entry ? entry->value.closure : NULL;
        if (closure && closure->count == closure->capacity) slot = closure->function;
    }
    const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] == 0 ||
        table->slots[slot] - 1 < module->import_count) return false;
    const ta_prepared_function *target = &module->functions[table->slots[slot] - 1];
    if (!target->dispatch_match || target->bc == NULL) return false;
    /* The arguments leave the caller's locals before the callee's frame takes their place. */
    uint32_t base = frame->value_base;
    ta_binary64 moved[TA_BC_TAIL_ARGUMENTS + 1], undefined = ta_pack_value(TA_VOID, 0);
    moved[0] = locals[regs[0]];
    for (uint32_t k = 0; k < supplied; ++k) moved[1u + k] = locals[regs[2u + k]];
    ta_pop_frame(invocation);
    invocation->hot.value_count = base;
    ta_frame *next = tail->next = ta_push_frame(invocation, target->frame_width);
    if (next == NULL) return true;
    next->function = target;
    next->position = 0;
    next->generator = 0;
    next->truth_result = false;
    next->return_mode = TA_RETURN_PLAIN;
    next->value_base = base;
    ta_binary64 *into = next->locals;
    uint32_t lanes = target->lanes, copied = supplied < lanes ? supplied : lanes;
    for (uint32_t k = 0; k <= copied; ++k) into[k] = moved[k];
    for (uint32_t k = copied; k < lanes; ++k) into[1u + k] = undefined;
    into[lanes + 1u] = callee;
    into[lanes + 2u] = undefined;
    into[lanes + 3u].number = (double)supplied;
    ta_fill_frame(into, target, lanes + 4u);
    return true;
}

static inline bool ta_bc_op_writes_dst(const ta_tinyscript_module *module, const ta_bc_op *op)
{
    if (op->opcode == TA_BC_DISPATCH_CALL || op->opcode == TA_BC_SCALAR) return true;
    if (op->opcode == TA_BC_CALL_GUEST || op->opcode == TA_BC_CALL_INTRINSIC || op->opcode == TA_BC_CALL_INDIRECT)
        return (op->c & 0x80u) != 0;
    return op->opcode >= TA_BC_VALUE_NUMBER && op->opcode < TA_BC_CALL_INTRINSIC &&
           module->functions[op->aux].type->result != TA_VOID;
}

/* A cell's or closure's handle and its payload of bytes, made as ta_store_object makes them, or
 * NULL to leave the instruction to its intrinsic: while data is imported, or once the heap's gap
 * falls below what the intrinsic's step would collect at. */
typedef struct { uint8_t kind; size_t bytes; uint32_t id; } ta_bc_new_object;

static inline void *ta_bc_new_object_at(ta_hot_state *hot, size_t collect_below, ta_bc_new_object *made)
{
    size_t gap = hot->managed.capacity - hot->managed.used;
    if (__builtin_expect(hot->importing_data || gap < collect_below || gap < made->bytes + sizeof(ta_object) + 16u ||
                         (hot->free_head == 0 && hot->object_count >= TA_IMAGE_BASE - 1u), 0)) return NULL;
    void *payload = hot->managed.data + hot->managed.used;
    if (made->bytes) {
        size_t addr = (size_t)(uintptr_t)payload;
        size_t pad = (_Alignof(ta_closure) - (addr & (_Alignof(ta_closure) - 1u))) & (_Alignof(ta_closure) - 1u);
        payload = hot->managed.data + hot->managed.used + pad;
        hot->managed.used += pad + made->bytes;
    }
    uint32_t id = hot->free_head;
    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = made->kind};
    made->id = id;
    return payload;
}

/* instanceof's @@hasInstance lookup (TA_INTRINSIC_INSTANCE_METHOD) on a callable that is neither a
 * Proxy nor bound: a walk of its chain that reads no accessor, VOID where the ordinary method
 * applies. False leaves the operand to the intrinsic. */
static __attribute__((noinline)) bool ta_bc_instance_method(const ta_tinyscript_executor *invocation, ta_binary64 target, ta_binary64 *method)
{
    uint8_t kind = ta_tag_kind(target.bits);
    if ((kind != TA_FUNCTION && kind != TA_NATIVE) || invocation->hot.has_proxies || ta_bound_at(invocation, target)) return false;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_HASINSTANCE);
    uint64_t found = ta_tag_prefix(TA_VOID);
    /* Function.prototype's @@hasInstance is neither writable nor configurable: under it, the callable's
     * own property is the only other one the chain can hold. */
    const ta_record *own = ta_cached_function_record(invocation, target);
    if (own && own->prototype.bits == ta_function_proto_ref().bits) ta_record_own(own, &key, &found);
    else ta_chain_lookup(invocation, (ta_key_query){target, &key}, &found);
    uint8_t found_kind = ta_tag_kind(found);
    if (found_kind == TA_ACCESSOR) return false;
    bool ordinary = found == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE).bits;
    method->bits = ordinary || found_kind == TA_NULL || found_kind == TA_VOID ? ta_tag_prefix(TA_VOID) : found;
    return true;
}

/* OrdinaryHasInstance (TA_INTRINSIC_ORDINARY_INSTANCE) of candidate over a callable that is neither
 * a Proxy nor bound and whose prototype is an own data property holding an object: 1 or 0, or -1
 * to leave it to the intrinsic. */
static __attribute__((noinline)) int ta_bc_ordinary_instance(const ta_tinyscript_executor *invocation, ta_binary64 candidate, ta_binary64 target)
{
    uint8_t kind = ta_tag_kind(target.bits);
    if ((kind != TA_FUNCTION && kind != TA_NATIVE) || invocation->hot.has_proxies || ta_bound_at(invocation, target)) return -1;
    if (!ta_object_type(ta_tag_kind(candidate.bits))) return 0;
    const ta_record *record = ta_cached_function_record(invocation, target);
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    uint64_t prototype;
    if (!record || !ta_record_own(record, &key, &prototype) || !ta_object_type(ta_tag_kind(prototype))) return -1;
    return ta_ancestor(invocation, (ta_binary64){.bits = prototype}, ta_parent_ref(invocation, candidate));
}

static bool ta_bc_forward_guest(ta_tinyscript_executor *invocation, const ta_bc_step *step);

static __attribute__((noinline)) ta_bc_step_result ta_bc_intrinsic_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    uint64_t step_cost = step->remaining < ip->cost ? step->remaining : (uint64_t)ip->cost;
    ta_binary64 *locals = frame->locals;
    const ta_type *type = invocation->session.module->functions[ip->aux].type;
    uint32_t argc = type->count;
    bool has_res = type->result != TA_VOID;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + argc > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    ta_binary64 *dst_args = invocation->hot.values + base;
    if (ip->opcode == TA_BC_SHAPE_WRITE || ip->opcode == TA_BC_SHAPE_LITERAL ||
        (ip->opcode == TA_BC_CALL_INTRINSIC && argc > 2u)) {
        const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) dst_args[k] = locals[regs[k]];
    } else {
        if (argc >= 1u) dst_args[0] = locals[ip->a];
        if (argc >= 2u) dst_args[1] = locals[ip->b];
        if (argc >= 3u) dst_args[2] = locals[ip->c];
    }
    invocation->hot.value_count = base + argc;
    uint32_t expected_pc = rpc + 1u;
    frame->position = expected_pc;
    uint32_t saved_frames = invocation->session.frame_count;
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
    if (__builtin_expect(invocation->session.frame_count != saved_frames || frame != ta_frame_top(invocation) ||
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
    step->remaining -= step_cost;
    return TA_BC_STEP_CONTINUE;
}

/* A string's UTF-16 units, read at once for the references most strings have: a code unit (single,
 * its storage), a string the session made, or the image's literal; ta_string_view_at reads the rest
 * (a code point past the first plane and the names every image shares, just above them). */
static inline __attribute__((always_inline)) bool ta_bc_string_units(const ta_tinyscript_executor *invocation, double ref, ta_string_view *view)
{
    if (ref < 0 && ref > (double)TA_PROTO_NAME_REFERENCE + 4096.0) {
        const ta_object *object = ta_object_at(invocation, -ref, TA_OBJECT_STRING);
        if (!object) return false;
        view->units = (ta_bytes){ta_string_bytes(object), object->value.string.length};
        return true;
    }
    if (ref >= 0 && ref < (double)TA_LINKED_BASE) return ta_literal_utf16_at(invocation->session.program->data, (uint32_t)ref, &view->units);
    if (ref > (double)INT32_MIN && ref <= (double)INT32_MIN + 0x10000) {
        uint32_t unit = (uint32_t)(ref - (double)INT32_MIN) - 1u;
        view->single[0] = (uint8_t)unit;
        view->single[1] = (uint8_t)(unit >> 8);
        view->units = (ta_bytes){view->single, 2};
        return true;
    }
    return ta_string_view_at(invocation, ref, view);
}

static __attribute__((noinline)) int ta_bc_strings_equal(const ta_tinyscript_executor *invocation, double left_ref, double right_ref)
{
    /* Two code points (or empty strings) are the same string only by the same reference. */
    if (left_ref <= (double)INT32_MIN + 0x110000 && right_ref <= (double)INT32_MIN + 0x110000) return left_ref == right_ref;
    ta_string_view left_view, right_view;
    if (!ta_bc_string_units(invocation, left_ref, &left_view) ||
        !ta_bc_string_units(invocation, right_ref, &right_view)) return -1;
    ta_bytes left = left_view.units, right = right_view.units;
    if (left.length != right.length) return 0;
    /* One unit, as a character compared with a one-character literal: compare it here. */
    if (left.length == 2) return left.data[0] == right.data[0] && left.data[1] == right.data[1];
    return ta_equal(left, right);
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
    if (array->capacity > UINT32_MAX / 2) return false;
    uint32_t capacity = array->capacity ? array->capacity * 2u : 8u;
    if (capacity > ta_arena_room(arena) / sizeof *array->values) return false;
    uint64_t *values = ta_allocate(arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t));
    if (values == NULL) return false;
    if (array->count != 0)
        ta_copy(values, array->values, (size_t)array->count * sizeof *values);
    array->values = values;
    array->capacity = capacity;
    values[array->length] = value;
    array->count = ++array->length;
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

/* A plain record's string keys as a new array, in order: Object.keys' enumerable ones, or with hidden
 * also the non-enumerable ones, as for-in's names of its receiver (TA_INTRINSIC_OBJECT_NAMES). False,
 * with nothing made, for a record with an integer key or without room for the array. */
typedef struct { ta_binary64 target; bool hidden; } ta_bc_key_listing;

static __attribute__((noinline)) bool ta_bc_object_keys(ta_tinyscript_executor *invocation, const ta_bc_key_listing *listing, ta_binary64 *out)
{
    ta_binary64 target = listing->target;
    bool hidden = listing->hidden;
    ta_hot_state *hot = &invocation->hot;
    if (__builtin_expect(hot->importing_data ||
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->session.collect_below), 0))
        return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)target.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    const ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE) return false;
    uint32_t max_count = record->field_count == TA_RECORD_TABLE ? record->table->size
        : record->field_count == TA_RECORD_SHAPED ? record->compact.shape->count : record->field_count;
    size_t need = sizeof(ta_array) + (size_t)max_count * sizeof(uint64_t) + sizeof(ta_object) + 64u;
    if (hot->managed.capacity - hot->managed.used < need ||
        (hot->free_head == 0 && hot->object_count >= TA_IMAGE_BASE - 1u)) return false;
    size_t saved_used = hot->managed.used;
    uint64_t *values = max_count ? ta_allocate(&hot->managed, (size_t)max_count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (max_count && values == NULL) { hot->managed.used = saved_used; return false; }
    uint32_t count = 0;
    if (record->field_count == TA_RECORD_TABLE) {
        const ta_key_entry *entries = record->table->entries;
        for (uint32_t i = 0; i < record->table->used; ++i) {
            const ta_key *k = &entries[i].key;
            if (!k->type || (k->hidden && !hidden) || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    } else if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        for (uint32_t i = 0; i < shape->count; ++i) {
            const ta_key *k = &shape->keys[i];
            if (!k->type || (k->hidden && !hidden) || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    } else {
        for (uint32_t i = 0; i < record->field_count; ++i) {
            const ta_key *k = &ta_record_pairs(record)[i].key;
            if (!k->type || (k->hidden && !hidden) || k->private_name || k->type == TA_SYMBOL) continue;
            if (k->type != TA_STRING) { hot->managed.used = saved_used; return false; }
            values[count++] = ta_pack_value(TA_STRING, k->value).bits;
        }
    }
    ta_array *array = ta_allocate(&hot->managed, sizeof *array, _Alignof(ta_array));
    if (array == NULL) { hot->managed.used = saved_used; return false; }
    *array = (ta_array){.length = count, .count = count, .capacity = max_count, .values = values};
    if (__builtin_expect(invocation->session.guest_realm != 0, 0)) ta_realm_array_prototype(invocation, array);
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

/* The intrinsics for-in steps with (lower-tree-statement.c) and super's base, on a plain record of
 * the session, answered as the general intrinsic answers them: a record's
 * prototype (OBJECT_PROTOTYPE), whether it has a string key as its own (OBJECT_HAS_OWN) or as its own
 * enumerable one (OWN_ENUMERABLE), and its keys (OBJECT_KEYS, OBJECT_NAMES). False when the general
 * intrinsic must answer: another receiver, a key that is not a string, an unmade prototype. */
static __attribute__((noinline)) bool ta_bc_own_answer(ta_tinyscript_executor *invocation, uint32_t intrinsic, ta_bc_binary_op *op)
{
    if (ta_tag_kind(op->left.bits) != TA_RECORD) return false;
    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)op->left.bits, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    const ta_record *record = obj->value.ordinary.record;
    switch (intrinsic) {
        case TA_INTRINSIC_OBJECT_PROTOTYPE: {
            /* A zero handle is an intrinsic prototype not made yet: ta_parent_of makes it. */
            ta_binary64 parent = record->prototype;
            if (!(uint32_t)parent.bits && ta_tag_kind(parent.bits) != TA_NULL) return false;
            op->result = parent;
            return true;
        }
        case TA_INTRINSIC_OBJECT_HAS_OWN: case TA_INTRINSIC_OWN_ENUMERABLE: {
            if (record->indices != TA_INDICES_NONE || ta_tag_kind(op->right.bits) != TA_STRING) return false;
            ta_key key;
            if (!ta_property_key(invocation, op->right, &key)) return false;
            const ta_key *stored = ta_own_key(record, &key);
            bool found = stored && (intrinsic == TA_INTRINSIC_OBJECT_HAS_OWN || !stored->hidden);
            op->result = (ta_binary64){.number = found};
            return true;
        }
        case TA_INTRINSIC_OBJECT_KEYS: case TA_INTRINSIC_OBJECT_NAMES: {
            ta_binary64 out;
            if (!ta_bc_object_keys(invocation, &(ta_bc_key_listing){op->left, intrinsic == TA_INTRINSIC_OBJECT_NAMES}, &out)) return false;
            op->result = (ta_binary64){.number = ta_unpack_scalar(out)};
            return true;
        }
        default: return false;
    }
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
        /* Kind 0 is a built-in's getter (RegExp.prototype.source, __proto__), which the native calls. */
        if (ta_tag_kind(val) == TA_ACCESSOR || ta_tag_kind(val) == 0) return false;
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
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->session.collect_below) ||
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

/* An object literal's member defined on the literal's own record (TA_INTRINSIC_OBJECT_DEFINE: op's
 * target the record's handle, its key a static string, its value the member's): the data property
 * ta_literal_operation defines, without the operand stack. False leaves it to the intrinsic: an own
 * accessor it would replace, a key that is no string, data imported or a heap low on room. */
static __attribute__((noinline)) bool ta_bc_object_define(ta_tinyscript_executor *invocation, ta_bc_ternary_op *op)
{
    ta_hot_state *hot = &invocation->hot;
    size_t gap = hot->managed.capacity - hot->managed.used;
    uint32_t ref = (uint32_t)(int32_t)op->target.number;
    if (__builtin_expect(hot->importing_data || gap < invocation->session.collect_below || gap < 2048u ||
                         ref == 0 || ref > hot->object_count, 0)) return false;
    const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
    if (obj == NULL) return false;
    ta_record *record = obj->value.ordinary.record;
    if (record->indices != TA_INDICES_NONE || record->nonextensible || record->has_own_accessors || record->builtin_namespace)
        return false;
    ta_map_pair pair = {.value = op->value.bits};
    if (!ta_property_key(invocation, op->key, &pair.key) || pair.key.type != TA_STRING) return false;
    if (!ta_put_data_field(invocation, record, &pair) || !ta_install_home(invocation, op->value, ta_record_ref(record))) return false;
    ta_invalidate_record_fields(invocation, record);
    op->result = op->target;
    return true;
}

static __attribute__((noinline)) bool ta_bc_reflect_delete(ta_tinyscript_executor *invocation, ta_bc_binary_op *op)
{
    ta_hot_state *hot = &invocation->hot;
    if (__builtin_expect(hot->importing_data ||
        (hot->managed.spill != NULL && hot->managed.capacity - hot->managed.used < invocation->session.collect_below) ||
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
    ta_binary64 *locals = frame->locals;
    uint32_t argc = ip->c & 0x7fu;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + argc > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    ta_binary64 *dst_args = invocation->hot.values + base;
    if (argc > 2u) {
        const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
        for (uint32_t k = 0; k < argc; ++k) dst_args[k] = locals[regs[k]];
    } else {
        if (argc >= 1u) dst_args[0] = locals[ip->a];
        if (argc >= 2u) dst_args[1] = locals[ip->b];
    }
    invocation->hot.value_count = base + argc;
    frame->position = rpc + 1u;
    step->remaining -= step->remaining < ip->cost ? step->remaining : ip->cost;
    if (!ta_start_frame(invocation, &invocation->session.module->functions[ip->aux])) {
        /* A full stack is a RangeError the guest catches, as a dispatched call's is. */
        uint64_t spent = step->fuel - step->remaining;
        if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, step->fuel)) {
            if (!invocation->hot.pending_error && invocation->hot.status == TA_TINYSCRIPT_OK) invocation->hot.status = TA_TINYSCRIPT_LIMIT;
            step->remaining = step->fuel - spent;
            return TA_BC_STEP_EXIT;
        }
        step->remaining = step->fuel - spent;
        return invocation->hot.status == TA_TINYSCRIPT_YIELD ? TA_BC_STEP_RELOAD : TA_BC_STEP_EXIT;
    }
    return TA_BC_STEP_RELOAD;
}

/* A Map's, Set's, WeakMap's or WeakSet's get, has, set, add or delete called on the collection itself,
 * run at once as ta_call_window would run it (ta_invoke_collection_method), the result in *out. False,
 * with nothing changed, when the general call must make it: another receiver, a weak key the
 * collection cannot hold (a TypeError), or a heap that may collect while it adds. */
static __attribute__((noinline)) bool ta_bc_collection_call(ta_tinyscript_executor *invocation, const ta_method_call *call,
                                                            ta_binary64 *out)
{
    uint32_t id = call->id;
    if (id < TA_NATIVE_SET_ADD || id > TA_NATIVE_WEAK_SET_DELETE || id == TA_NATIVE_SET_CLEAR || id == TA_NATIVE_MAP_CLEAR)
        return false;
    if (ta_tag_kind(call->receiver.bits) != ta_native_method_at(id)->owner) return false;
    bool adds = id == TA_NATIVE_SET_ADD || id == TA_NATIVE_MAP_SET || id == TA_NATIVE_WEAK_MAP_SET || id == TA_NATIVE_WEAK_SET_ADD;
    if (adds && invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below) return false;
    if ((id == TA_NATIVE_WEAK_MAP_SET || id == TA_NATIVE_WEAK_SET_ADD) && !ta_object_type(ta_tag_kind(call->argument.bits)))
        return false;
    uint32_t base = invocation->hot.value_count;
    if (base + 3u > TA_VALUE_DEPTH) return false;
    if (!ta_invoke_collection_method(invocation, call)) {
        /* Only running out of memory is left: the general call reports it again. */
        invocation->hot.value_count = base;
        invocation->hot.status = TA_TINYSCRIPT_YIELD;
        return false;
    }
    *out = invocation->hot.values[--invocation->hot.value_count];
    invocation->hot.value_count = base;
    return true;
}

/* Whether a dispatched call answers its call's in the run loop (TA_BC_DISPATCH_CALL), unhooked: a native
 * none of these is goes to the general path at once. */
static bool ta_bc_inline_native(uint32_t id)
{
    if (id >= TA_NATIVE_STRING_CHAR_CODE_AT && id <= TA_NATIVE_STRING_TO_WELL_FORMED) return true;
    switch (id) {
        case TA_NATIVE_STATIC_MATH_IMUL: case TA_NATIVE_STATIC_MATH_MIN: case TA_NATIVE_STATIC_MATH_MAX:
        case TA_NATIVE_STATIC_MATH_FLOOR: case TA_NATIVE_ASYNC_ITERATOR: case TA_NATIVE_PROTO_ARRAY_JOIN:
        case TA_NATIVE_STATIC_JSON_STRINGIFY: case TA_NATIVE_ARRAY_APPEND: case TA_NATIVE_STATIC_OBJECT_KEYS:
        case TA_NATIVE_STATIC_REFLECT_HAS: case TA_NATIVE_STATIC_REFLECT_GET: case TA_NATIVE_STATIC_REFLECT_SET:
        case TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY: case TA_NATIVE_PROTO_REGEXP_EXEC: case TA_NATIVE_STATIC_ARRAY_ISARRAY:
        case TA_NATIVE_STATIC_NUMBER_ISFINITE: case TA_NATIVE_STATIC_NUMBER_ISNAN: case TA_NATIVE_STATIC_NUMBER_ISINTEGER:
        case TA_NATIVE_STATIC_NUMBER_ISSAFEINTEGER: case TA_NATIVE_PROTO_ITERATOR_ITERATOR: return true;
        default: return false;
    }
}

/* Whether a call site's entry answers a call of the callee (query's key, its word) now: a native is
 * the program's (program_epoch), a closure's handle the session's (field_epoch). */
static inline bool ta_bc_call_site_hit(const ta_hot_state *hot, const ta_call_site *entry, const ta_bc_site_query *query)
{
    return entry->site == query->site && entry->callee == query->key &&
           (entry->epoch == hot->program_epoch || entry->epoch == hot->field_epoch);
}

/* The function a slot calls through the module's dispatch table, when the run loop can start it
 * itself (a plain guest function of this module), else NULL. */
static inline const ta_prepared_function *ta_bc_slot_target(const ta_tinyscript_module *module, uint32_t slot)
{
    const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] == 0) return NULL;
    uint32_t target = table->slots[slot] - 1;
    return target >= module->import_count && module->functions[target].dispatch_match ? &module->functions[target] : NULL;
}

/* A closure's function (ta_bc_slot_target of its slot), noted at the site for the next call of the
 * closure there: its handle is the session's until a collection, which moves field_epoch, and once
 * complete it keeps its function (a closure being made has no cells yet for its body). */
static __attribute__((noinline, cold)) const ta_prepared_function *ta_bc_closure_target(ta_tinyscript_executor *invocation, const ta_bc_op *site,
                                                                                   ta_binary64 callee)
{
    const ta_object *entry = ta_session_object_at(invocation, (uint32_t)(-(int32_t)callee.bits), TA_OBJECT_CLOSURE);
    const ta_closure *closure = entry ? entry->value.closure : NULL;
    if (!closure || closure->count != closure->capacity) return NULL;
    const ta_prepared_function *target = ta_bc_slot_target(invocation->session.module, closure->function);
    if (target)
        invocation->hot.call_sites[ta_call_site_at(site)] = (ta_call_site){site, callee.bits, target, invocation->hot.field_epoch, TA_CALL_GENERAL};
    return target;
}

/* Where the run loop sends a native callee at the site: its hooked RegExp test, its inline answers,
 * or the general path; noted at the site, as the module's hooks and the native are the program's. */
static __attribute__((noinline, cold)) uint8_t ta_bc_native_route(ta_tinyscript_executor *invocation, const ta_bc_op *site, ta_binary64 callee)
{
    const ta_tinyscript_module *module = invocation->session.module;
    uint32_t id = (uint32_t)callee.bits;
    bool hooked = false;
    for (uint8_t k = 0; k < module->dispatch_hook_count; ++k)
        if (module->dispatch_hook_natives[k] == id) { hooked = true; break; }
    uint8_t route = hooked ? (id == TA_NATIVE_PROTO_REGEXP_TEST ? TA_CALL_HOOKED : TA_CALL_GENERAL)
                           : (ta_bc_inline_native(id) ? TA_CALL_INLINE : TA_CALL_GENERAL);
    invocation->hot.call_sites[ta_call_site_at(site)] = (ta_call_site){site, callee.bits, NULL, invocation->hot.program_epoch, route};
    return route;
}

static __attribute__((noinline)) ta_bc_step_result ta_bc_dispatch_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    {
        /* A collection's method on the collection itself, without the native call's window. */
        const ta_bc_op *call_ip = step->ip;
        const ta_binary64 *call_locals = step->frame->locals;
        const uint8_t *call_regs = step->frame->function->bc_args + ta_bc_args_offset(call_ip);
        ta_binary64 callee = call_locals[call_regs[1]];
        uint32_t nid = (uint32_t)callee.bits, supplied = call_ip->a;
        if (ta_tag_kind(callee.bits) == TA_NATIVE && nid >= TA_NATIVE_SET_ADD && nid <= TA_NATIVE_WEAK_SET_DELETE) {
            ta_binary64 undefined = ta_pack_value(TA_VOID, 0), out;
            ta_method_call collection = {nid, call_locals[call_regs[0]], supplied ? call_locals[call_regs[2]] : undefined,
                                         supplied > 1u ? call_locals[call_regs[3]] : undefined};
            if (ta_bc_collection_call(invocation, &collection, &out)) {
                step->frame->locals[call_ip->dst] = out;
                step->remaining -= step->remaining < call_ip->cost ? step->remaining : call_ip->cost;
                return TA_BC_STEP_CONTINUE;
            }
        }
        /* Function.prototype.call and apply of a program function: its frame, without the native's window. */
        if (ta_tag_kind(callee.bits) == TA_NATIVE && (nid == TA_NATIVE_PROTO_FUNCTION_CALL || nid == TA_NATIVE_PROTO_FUNCTION_APPLY) &&
            invocation->session.module->plain_native_dispatch) {
            const ta_tinyscript_module *module = invocation->session.module;
            bool hooked = false;
            for (uint8_t k = 0; k < module->dispatch_hook_count && !hooked; ++k) hooked = module->dispatch_hook_natives[k] == nid;
            if (!hooked && ta_bc_forward_guest(invocation, step)) {
                step->remaining -= step->remaining < call_ip->cost ? step->remaining : call_ip->cost;
                return TA_BC_STEP_RELOAD;
            }
        }
    }
    ta_frame *frame = step->frame;
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *ip = step->ip;
    uint32_t rpc = (uint32_t)(ip - fn->bc);
    ta_binary64 *locals = frame->locals;
    uint32_t used = (uint32_t)ip->a + 2u;
    uint32_t base = frame->value_base;
    if (__builtin_expect(base + used > TA_VALUE_DEPTH, 0)) {
        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
        return TA_BC_STEP_EXIT;
    }
    ta_binary64 *dst_args = invocation->hot.values + base;
    const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
    for (uint32_t k = 0; k < used; ++k) dst_args[k] = locals[regs[k]];
    invocation->hot.value_count = base + used;
    uint32_t expected_pc = rpc + 1u;
    frame->position = expected_pc;
    uint32_t saved_frames = invocation->session.frame_count;
    step->remaining -= step->remaining < ip->cost ? step->remaining : ip->cost;
    uint32_t pad = invocation->session.module->functions[ip->aux].type->count - 3u - (uint32_t)ip->a;
    ta_padded_dispatch call = {.remaining = step->remaining + 1u, .spent = 0, .pad = pad, .supplied = ip->a};
    ta_instruction synthetic = {.opcode = TA_OP_DISPATCH_CALL, .argument = ip->aux};
    bool ok = ta_dispatch_padded(invocation, &synthetic, &call);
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
    if (invocation->session.frame_count == saved_frames && frame == ta_frame_top(invocation) &&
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
    uint32_t saved_frames = invocation->session.frame_count;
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
    if (invocation->session.frame_count != saved_frames || frame != ta_frame_top(invocation) ||
        frame->locals != locals || frame->position != rpc + 1u) return TA_BC_STEP_RELOAD;
    if (ip->c & 0x80u) locals[ip->dst] = invocation->hot.values[--invocation->hot.value_count];
    invocation->hot.value_count = base;
    return TA_BC_STEP_CONTINUE;
}

/* Whether a conditional far jump goes to its target: the test of the near jump it stands for. */
static bool ta_bc_far_jump_taken(const ta_bc_op *ip, const ta_binary64 *locals)
{
    switch (ip->opcode) {
        case TA_BC_JMP_FALSE_FAR: return locals[ip->a].number == 0;
        case TA_BC_JMP_TRUE_FAR: return locals[ip->a].number != 0;
        case TA_BC_JMP_I64_CMP_FAR: {
            bool equal = locals[ip->a].bits == locals[ip->b].bits;
            return (ip->c == TA_OP_I64_EQ ? equal : !equal) != (ip->dst != 0);
        }
        case TA_BC_JMP_F64_CMP_FAR: {
            double left = locals[ip->a].number, right = locals[ip->b].number;
            uint8_t sub = ip->c;
            bool cond = sub == TA_OP_F64_EQ ? left == right : sub == TA_OP_F64_NE ? left != right :
                sub == TA_OP_F64_LT ? left < right : sub == TA_OP_F64_GT ? left > right :
                sub == TA_OP_F64_LE ? left <= right : left >= right;
            return cond != (ip->dst != 0);
        }
        default: {
            int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
            uint8_t sub = ip->c;
            bool cond = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                sub == TA_OP_I32_LE_S ? left <= right : left >= right;
            return cond != (ip->dst != 0);
        }
    }
}

/* TA_BC_SCALAR: the operator as the stack machine's step runs it, on the operands' registers. False
 * when it trapped. */
static bool ta_bc_scalar(ta_tinyscript_executor *invocation, ta_frame *frame, const ta_bc_op *ip)
{
    const ta_tinyscript_module *module = invocation->session.module;
    if (ip->c >= TA_OP_I32_LOAD && ip->c <= TA_OP_I64_LOAD32_U && !module->memory_writable) {
        /* A load from the image's data, read-only here: its bytes at once, as ta_access_memory reads them. */
        unsigned index = ip->c - TA_OP_I32_LOAD, width = 1u << ta_memory_ops[index].align;
        uint64_t address = (uint64_t)ta_integer_bits(frame->locals[ip->a].number);
        if (address + width <= module->data.length && address + width <= (uint64_t)invocation->session.pages * TA_PAGE_BYTES) {
            uint64_t bits = 0;
            for (unsigned i = 0; i < width; ++i) bits |= (uint64_t)module->data.data[address + i] << (8 * i);
            if (ta_memory_ops[index].sign_extend) bits = ta_extend_sign(bits, width * 8);
            ta_binary64 value = {.bits = bits};
            if (ta_memory_ops[index].lane == TA_BOOLEAN) value.number = ta_integer_value((uint32_t)bits);
            frame->locals[ip->dst] = value;
            return true;
        }
    }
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

/* A tail call: the callee's frame in the caller's place, or, when ta_bc_tail_frame declines, the
 * call the instruction stands for. */
static __attribute__((noinline)) ta_bc_step_result ta_bc_tail_slow(ta_tinyscript_executor *invocation, ta_bc_step *step)
{
    ta_bc_tail_call tail = {.frame = step->frame, .ip = step->ip, .args = step->frame->function->bc_args};
    if (!ta_bc_tail_frame(invocation, &tail))
        return step->ip->opcode == TA_BC_CALL_GUEST ? ta_bc_guest_slow(invocation, step) : ta_bc_dispatch_slow(invocation, step);
    step->remaining -= step->remaining < step->ip->cost ? step->remaining : step->ip->cost;
    if (tail.next != NULL) return TA_BC_STEP_RELOAD;
    uint64_t spent = step->fuel - step->remaining;
    bool caught = invocation->hot.pending_error && ta_dispatch_error(invocation, &spent, step->fuel);
    step->remaining = step->fuel - spent;
    return caught ? TA_BC_STEP_RELOAD : TA_BC_STEP_EXIT;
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

/* TA_BC_DISPATCH_CALL in a linked image or the built-ins' bytecode (neither dispatch has a table) of
 * a program function with register code: behind a bridge back to the image, as ta_linked_call_out
 * runs it, the callee's frame laid out at the program's width. False when the general call must make
 * it. */
static __attribute__((noinline)) bool ta_bc_linked_guest(ta_tinyscript_executor *invocation, const ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_bc_op *ip = step->ip;
    const ta_prepared_function *fn = frame->function;
    const ta_tinyscript_module *program = invocation->session.program;
    /* A program function runs in the program's realm: from another, the general call switches to it
     * behind the bridge (ta_call_native), which gives the caller's realm back. */
    if (program->plain_dispatch == NULL || invocation->session.guest_realm != 0) return false;
    const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
    ta_binary64 callee = frame->locals[regs[1]];
    int32_t raw = (int32_t)callee.bits;
    uint32_t slot = 0;
    if (raw >= 0) slot = (uint32_t)raw;
    else {
        /* A linked closure's count stays below its capacity (ta_linked_closure_new): only the program's match. */
        const ta_object *entry = ta_session_object_at(invocation, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
        const ta_closure *closure = entry ? entry->value.closure : NULL;
        if (closure && closure->count == closure->capacity) slot = closure->function;
    }
    const ta_funcref_table *table = &program->tables[program->plain_dispatch->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] <= program->import_count) return false;
    const ta_prepared_function *target = &program->functions[table->slots[slot] - 1];
    uint32_t arity = program->functions[program->dispatch - 1].type->count - 3u, base = frame->value_base;
    if (!target->dispatch_match || target->bc == NULL || ip->a > arity || base > TA_VALUE_DEPTH) return false;
    invocation->hot.value_count = base;
    frame->position = (uint32_t)(ip - fn->bc) + 1u;
    if (!ta_linked_bridge(invocation, base, false)) return false;
    ta_frame *next = ta_push_frame(invocation, target->frame_width);
    if (next == NULL) {
        ta_pop_frame(invocation); /* The general call reports it. */
        return false;
    }
    invocation->session.module = program;
    /* The frame TA_BC_DISPATCH_CALL's guest path lays out in ta_run_bc, kept there inline: a shared
     * helper costs that path instructions. */
    uint32_t supplied = ip->a;
    const ta_binary64 *locals = frame->locals;
    ta_binary64 *next_locals = next->locals, undef = ta_pack_value(TA_VOID, 0);
    next->function = target;
    next->position = 0;
    next->generator = 0;
    next->truth_result = false;
    next->return_mode = TA_RETURN_PLAIN;
    next->value_base = base;
    uint32_t lanes = target->lanes, copied = supplied < lanes ? supplied : lanes;
    next_locals[0] = locals[regs[0]];
    for (uint32_t k = 0; k < copied; ++k) next_locals[1u + k] = locals[regs[2u + k]];
    for (uint32_t k = copied; k < lanes; ++k) next_locals[1u + k] = undef;
    next_locals[lanes + 1u] = callee;
    next_locals[lanes + 2u] = undef;
    next_locals[lanes + 3u].number = (double)supplied;
    ta_fill_frame(next_locals, target, lanes + 4u);
    return true;
}

/* TA_BC_DISPATCH_CALL of Function.prototype.call or apply on a program function with register code:
 * the frame the native forwards to (ta_call_native), laid out as the guest path lays out its own, so
 * the call takes no native window. call's arguments are its own after the first; apply's, a dense
 * array's elements, or none for null or undefined. False when the general call must make it. */
static __attribute__((noinline)) bool ta_bc_forward_guest(ta_tinyscript_executor *invocation, const ta_bc_step *step)
{
    ta_frame *frame = step->frame;
    const ta_bc_op *ip = step->ip;
    const ta_prepared_function *fn = frame->function;
    const ta_tinyscript_module *module = invocation->session.module;
    const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
    const ta_binary64 *locals = frame->locals;
    ta_binary64 target = locals[regs[0]], undef = ta_pack_value(TA_VOID, 0);
    uint32_t supplied = ip->a, base = frame->value_base;
    if (ta_tag_kind(target.bits) != TA_FUNCTION || module->plain_dispatch == NULL || module->linked || invocation->session.guest_realm != 0 ||
        base > TA_VALUE_DEPTH || invocation->session.frame_count >= TA_FRAME_INLINE) return false;
    int32_t raw = (int32_t)target.bits;
    uint32_t slot = 0;
    if (raw >= 0) slot = (uint32_t)raw;
    else {
        const ta_object *entry = ta_session_object_at(invocation, (uint32_t)(-raw), TA_OBJECT_CLOSURE);
        const ta_closure *closure = entry ? entry->value.closure : NULL;
        if (closure && closure->count == closure->capacity) slot = closure->function;
    }
    const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
    if (slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] <= module->import_count) return false;
    const ta_prepared_function *callee = &module->functions[table->slots[slot] - 1];
    if (!callee->dispatch_match || callee->bc == NULL) return false;
    const uint64_t *list = NULL;
    uint32_t count = supplied ? supplied - 1u : 0;
    if ((uint32_t)locals[regs[1]].bits == TA_NATIVE_PROTO_FUNCTION_APPLY) {
        ta_binary64 given = supplied > 1u ? locals[regs[3]] : undef;
        uint8_t kind = ta_tag_kind(given.bits);
        count = 0;
        if (kind == TA_ARRAY) {
            const ta_array *array = ta_array_at(invocation, ta_unpack_scalar(given));
            uint32_t arity = module->functions[module->dispatch - 1].type->count - 3u;
            /* A hole or a getter would read the chain or run code: the native reads those. */
            if (!array || array->sparse || array->length != array->count || array->has_own_accessors ||
                array->length > arity) return false;
            list = array->values;
            count = array->length;
        } else if (kind != TA_VOID && kind != TA_NULL) return false;
    }
    ta_frame *next = ta_push_frame(invocation, callee->frame_width);
    if (next == NULL) return false;
    invocation->hot.value_count = base;
    frame->position = (uint32_t)(ip - fn->bc) + 1u;
    ta_binary64 *next_locals = next->locals;
    next->function = callee;
    next->position = 0;
    next->generator = 0;
    next->truth_result = false;
    next->return_mode = TA_RETURN_PLAIN;
    next->value_base = base;
    uint32_t lanes = callee->lanes, copied = count < lanes ? count : lanes;
    next_locals[0] = supplied ? locals[regs[2]] : undef;
    for (uint32_t k = 0; k < copied; ++k) next_locals[1u + k] = list ? (ta_binary64){.bits = list[k]} : locals[regs[3u + k]];
    for (uint32_t k = copied; k < lanes; ++k) next_locals[1u + k] = undef;
    next_locals[lanes + 1u] = target;
    next_locals[lanes + 2u] = undef;
    next_locals[lanes + 3u].number = (double)count;
    ta_fill_frame(next_locals, callee, lanes + 4u);
    return true;
}

/* Dispatch. Each handler ends with TA_BC_NEXT, which starts the next instruction: the fuel test,
 * then its handler. Every instruction costs at least one (ta_bc_validate_op), so the test also
 * stops the run when no fuel is left. Where GNU C's labels as values are available, outside
 * WebAssembly (whose br_table gains nothing from it), each handler jumps through the table of
 * handlers itself, so that a CPU predicts each handler's successor apart from the others'.
 * Elsewhere TA_BC_NEXT goes back to the loop's head, whose switch dispatches. TA_BC_CASE labels a
 * handler for both.
 *
 * Threaded, the loop's head jumps through the table too, and the switch only places the labels:
 * reached from the switch as well, the handlers would form a loop of many entries, whose blocks
 * the optimizer then counts as rarely run, and the helpers they call would no longer be inlined.
 * Clang gives a function one indirect branch, which every goto * reaches, and relies on tail
 * duplication to copy it back to each; here it first sinks the handlers' common dispatch into
 * that branch and then copies nothing, leaving one shared jump again. The empty asm, which it
 * neither merges nor moves, keeps each handler's dispatch its own. */
#if defined(__GNUC__) && !defined(__wasm__)
#define TA_BC_THREADED 1
#define TA_BC_CASE(op) case op: ta_bc_handler_##op
#ifdef TA_DEBUG_CACHE_ORACLE
#define TA_BC_NEXT                                                                                 \
    do {                                                                                           \
        cost = ip->cost;                                                                           \
        if (__builtin_expect(remaining < cost, 0)) goto out_of_fuel;                               \
        ta_oracle_invalidate_step(invocation);                                                     \
        __asm__ volatile("");                                                                      \
        goto *handlers[ip->opcode];                                                                \
    } while (0)
#else
#define TA_BC_NEXT                                                                                 \
    do {                                                                                           \
        cost = ip->cost;                                                                           \
        if (__builtin_expect(remaining < cost, 0)) goto out_of_fuel;                               \
        __asm__ volatile("");                                                                      \
        goto *handlers[ip->opcode];                                                                \
    } while (0)
#endif
/* Labels as values are GNU C, which -Wpedantic reports: allowed in ta_run_bc only. Clang names
 * that one warning, so its other pedantic checks still apply there; GCC has no narrower name. */
#pragma GCC diagnostic push
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-label-as-value"
#else
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#else
#define TA_BC_THREADED 0
#define TA_BC_CASE(op) case op
#define TA_BC_NEXT continue
#endif

/* Whole-function register bytecode loop: runs 8-byte register instructions directly on
 * frame->locals[] with all hot pointers (ip, bc, locals, remaining, invocation) in registers. */
static __attribute__((noinline)) void ta_run_bc(ta_tinyscript_executor *invocation, ta_bc_run *run)
{
    uint64_t fuel = run->fuel;
    uint64_t credit = invocation->session.fuel_credit;
    invocation->session.fuel_credit = 0;
    uint64_t remaining = (fuel - run->spent) + credit;
    ta_frame *frame = ta_frame_top(invocation);
    const ta_prepared_function *fn = frame->function;
    const ta_bc_op *bc = fn->bc;
    ta_binary64 *locals = frame->locals;
    const ta_bc_op *ip = bc + frame->position;
    if (invocation->hot.value_count > frame->value_base) {
        ta_binary64 returned = invocation->hot.values[invocation->hot.value_count - 1u];
        invocation->hot.value_count = frame->value_base;
        if (frame->position > 0 && ta_bc_op_writes_dst(invocation->session.module, &bc[frame->position - 1u]))
            locals[bc[frame->position - 1u].dst] = returned;
    }
#if TA_BC_THREADED
    /* Every TA_BC_CASE's label: one left out here is an unused label, which -Wall refuses. */
    static const void *const handlers[TA_BC_OPCODE_COUNT] = {
#define TA_BC_HANDLER_ENTRY(op) [op] = &&ta_bc_handler_##op
        TA_BC_HANDLER_ENTRY(TA_BC_NOP), TA_BC_HANDLER_ENTRY(TA_BC_MOV), TA_BC_HANDLER_ENTRY(TA_BC_GLOBAL_GET),
        TA_BC_HANDLER_ENTRY(TA_BC_GLOBAL_SET), TA_BC_HANDLER_ENTRY(TA_BC_GLOBAL_INIT_GET),
        TA_BC_HANDLER_ENTRY(TA_BC_PACK_WORD), TA_BC_HANDLER_ENTRY(TA_BC_F64_ADD), TA_BC_HANDLER_ENTRY(TA_BC_F64_SUB),
        TA_BC_HANDLER_ENTRY(TA_BC_F64_MUL), TA_BC_HANDLER_ENTRY(TA_BC_F64_DIV), TA_BC_HANDLER_ENTRY(TA_BC_F64_NEG),
        TA_BC_HANDLER_ENTRY(TA_BC_F64_CMP), TA_BC_HANDLER_ENTRY(TA_BC_I32_ARITH), TA_BC_HANDLER_ENTRY(TA_BC_I32_CMP),
        TA_BC_HANDLER_ENTRY(TA_BC_I32_EQZ), TA_BC_HANDLER_ENTRY(TA_BC_I64_EQ), TA_BC_HANDLER_ENTRY(TA_BC_I64_NE),
        TA_BC_HANDLER_ENTRY(TA_BC_I64_OR), TA_BC_HANDLER_ENTRY(TA_BC_I64_EXTEND_I32_U),
        TA_BC_HANDLER_ENTRY(TA_BC_I32_WRAP_I64), TA_BC_HANDLER_ENTRY(TA_BC_F64_CONVERT_I32_S),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP), TA_BC_HANDLER_ENTRY(TA_BC_JMP_FALSE), TA_BC_HANDLER_ENTRY(TA_BC_JMP_TRUE),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_I64_CMP), TA_BC_HANDLER_ENTRY(TA_BC_JMP_F64_CMP),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_I32_CMP), TA_BC_HANDLER_ENTRY(TA_BC_RETURN),
        TA_BC_HANDLER_ENTRY(TA_BC_VALUE_NUMBER), TA_BC_HANDLER_ENTRY(TA_BC_VALUE_ADD),
        TA_BC_HANDLER_ENTRY(TA_BC_VALUE_ARITH), TA_BC_HANDLER_ENTRY(TA_BC_VALUE_REL),
        TA_BC_HANDLER_ENTRY(TA_BC_VALUE_EQUAL), TA_BC_HANDLER_ENTRY(TA_BC_VALUE_TRUTH),
        TA_BC_HANDLER_ENTRY(TA_BC_NUMBER_INT32), TA_BC_HANDLER_ENTRY(TA_BC_VALUE_READ_FIELD),
        TA_BC_HANDLER_ENTRY(TA_BC_OBJECT_READ_FIELD), TA_BC_HANDLER_ENTRY(TA_BC_SHAPE_READ),
        TA_BC_HANDLER_ENTRY(TA_BC_SHAPE_WRITE), TA_BC_HANDLER_ENTRY(TA_BC_CELL_READ),
        TA_BC_HANDLER_ENTRY(TA_BC_CELL_WRITE), TA_BC_HANDLER_ENTRY(TA_BC_CLOSURE_CELL),
        TA_BC_HANDLER_ENTRY(TA_BC_INTRINSIC_BINDING), TA_BC_HANDLER_ENTRY(TA_BC_STATIC_ORIGINAL),
        TA_BC_HANDLER_ENTRY(TA_BC_GLOBAL_OBJECT), TA_BC_HANDLER_ENTRY(TA_BC_REQUIRE_OBJECT),
        TA_BC_HANDLER_ENTRY(TA_BC_RESUME_KIND), TA_BC_HANDLER_ENTRY(TA_BC_DISPATCH_SLOT),
        TA_BC_HANDLER_ENTRY(TA_BC_CASE_INDEX), TA_BC_HANDLER_ENTRY(TA_BC_MODULE_INITIALIZED),
        TA_BC_HANDLER_ENTRY(TA_BC_PROPERTY_READ), TA_BC_HANDLER_ENTRY(TA_BC_PROPERTY_WRITE),
        TA_BC_HANDLER_ENTRY(TA_BC_PROPERTY_HAS), TA_BC_HANDLER_ENTRY(TA_BC_REMAINDER),
        TA_BC_HANDLER_ENTRY(TA_BC_CALL_UNARY), TA_BC_HANDLER_ENTRY(TA_BC_DEFAULT), TA_BC_HANDLER_ENTRY(TA_BC_TO_NUMBER),
        TA_BC_HANDLER_ENTRY(TA_BC_MAP_GET), TA_BC_HANDLER_ENTRY(TA_BC_MAP_HAS), TA_BC_HANDLER_ENTRY(TA_BC_ITER_STEP),
        TA_BC_HANDLER_ENTRY(TA_BC_ARRAY_NEW), TA_BC_HANDLER_ENTRY(TA_BC_ARRAY_APPEND),
        TA_BC_HANDLER_ENTRY(TA_BC_ARRAY_READ), TA_BC_HANDLER_ENTRY(TA_BC_ARRAY_WRITE),
        TA_BC_HANDLER_ENTRY(TA_BC_ARRAY_LENGTH), TA_BC_HANDLER_ENTRY(TA_BC_SHAPE_LITERAL),
        TA_BC_HANDLER_ENTRY(TA_BC_OBJECT_LITERAL), TA_BC_HANDLER_ENTRY(TA_BC_STRING_EQUAL),
        TA_BC_HANDLER_ENTRY(TA_BC_VALUE_TYPEOF), TA_BC_HANDLER_ENTRY(TA_BC_INSTANCE_METHOD),
        TA_BC_HANDLER_ENTRY(TA_BC_ORDINARY_INSTANCE), TA_BC_HANDLER_ENTRY(TA_BC_CELL_NEW),
        TA_BC_HANDLER_ENTRY(TA_BC_CELL_INIT), TA_BC_HANDLER_ENTRY(TA_BC_CLOSURE_NEW),
        TA_BC_HANDLER_ENTRY(TA_BC_CLOSURE_CAPTURE), TA_BC_HANDLER_ENTRY(TA_BC_OBJECT_DEFINE),
        TA_BC_HANDLER_ENTRY(TA_BC_CALL_INTRINSIC), TA_BC_HANDLER_ENTRY(TA_BC_CALL_GUEST),
        TA_BC_HANDLER_ENTRY(TA_BC_DISPATCH_CALL), TA_BC_HANDLER_ENTRY(TA_BC_THROW), TA_BC_HANDLER_ENTRY(TA_BC_TRAP),
        TA_BC_HANDLER_ENTRY(TA_BC_SCALAR), TA_BC_HANDLER_ENTRY(TA_BC_CALL_INDIRECT), TA_BC_HANDLER_ENTRY(TA_BC_CONST),
        TA_BC_HANDLER_ENTRY(TA_BC_WIDE_GET), TA_BC_HANDLER_ENTRY(TA_BC_WIDE_SET),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_FAR), TA_BC_HANDLER_ENTRY(TA_BC_JMP_FALSE_FAR),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_TRUE_FAR), TA_BC_HANDLER_ENTRY(TA_BC_JMP_I64_CMP_FAR),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_F64_CMP_FAR), TA_BC_HANDLER_ENTRY(TA_BC_JMP_I32_CMP_FAR),
        TA_BC_HANDLER_ENTRY(TA_BC_JMP_TABLE),
        /* Never runs: the TA_BC_FAR_TARGETs are operands of the jump before them. */
        [TA_BC_FAR_TARGET] = &&ta_bc_handler_invalid,
#undef TA_BC_HANDLER_ENTRY
    };
#endif
    for (;;) {
        uint64_t cost = ip->cost;
        if (__builtin_expect(remaining < cost, 0)) goto out_of_fuel;
#ifdef TA_DEBUG_CACHE_ORACLE
        ta_oracle_invalidate_step(invocation);
#endif
#if TA_BC_THREADED
        goto *handlers[ip->opcode];
#endif
        switch (ip->opcode) {
            TA_BC_CASE(TA_BC_NOP):
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_MOV): {
                ta_binary64 val = locals[ip->a];
                locals[ip->dst] = val;
                if (ip->c) locals[ip->b] = val;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_CONST):
                locals[ip->dst].number = fn->pool[ta_bc_wide_operand(ip)];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_WIDE_GET):
                locals[ip->dst] = locals[ip->aux];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_WIDE_SET):
                locals[ip->aux] = locals[ip->a];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_PACK_WORD):
                locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number) | locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_GLOBAL_GET):
                locals[ip->dst] = invocation->session.globals[ip->aux - 1u];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_GLOBAL_SET):
                invocation->session.globals[ip->aux - 1u] = locals[ip->a];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_GLOBAL_INIT_GET):
                if (__builtin_expect(invocation->session.globals[(ip->b | (uint32_t)ip->c << 8) - 1u].number != 0, 1)) {
                    locals[ip->dst] = invocation->session.globals[ip->aux - 1u];
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                {
                    frame->position = (uint32_t)(ip - bc) + 1u;
                    invocation->hot.value_count = frame->value_base;
                    ta_language_error(invocation, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
                    uint64_t spent = fuel - remaining + cost;
                    if (!ta_dispatch_error(invocation, &spent, fuel)) {
                        run->spent = spent;
                        return;
                    }
                    remaining = fuel - spent;
                    goto reload_bc;
                }
            TA_BC_CASE(TA_BC_I32_EQZ):
                locals[ip->dst].number = locals[ip->a].number == 0;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_I64_EXTEND_I32_U):
                locals[ip->dst].bits = ta_integer_bits(locals[ip->a].number);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_I32_WRAP_I64):
                locals[ip->dst].number = ta_integer_value((uint32_t)locals[ip->a].bits);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_CONVERT_I32_S):
                locals[ip->dst].number = (double)(int32_t)locals[ip->a].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_NEG):
                locals[ip->dst].number = -locals[ip->a].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_ADD):
                locals[ip->dst].number = locals[ip->a].number + locals[ip->b].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_SUB):
                locals[ip->dst].number = locals[ip->a].number - locals[ip->b].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_MUL):
                locals[ip->dst].number = locals[ip->a].number * locals[ip->b].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_DIV):
                locals[ip->dst].number = locals[ip->a].number / locals[ip->b].number;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_I64_EQ):
                locals[ip->dst].number = locals[ip->a].bits == locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_I64_NE):
                locals[ip->dst].number = locals[ip->a].bits != locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_I64_OR):
                locals[ip->dst].bits = locals[ip->a].bits | locals[ip->b].bits;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_F64_CMP): {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                uint8_t sub = ip->c;
                bool res = sub == TA_OP_F64_EQ ? left == right : sub == TA_OP_F64_NE ? left != right :
                    sub == TA_OP_F64_LT ? left < right : sub == TA_OP_F64_GT ? left > right :
                    sub == TA_OP_F64_LE ? left <= right : left >= right;
                locals[ip->dst].number = res;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_I32_ARITH): {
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
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_I32_CMP): {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                bool res = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                locals[ip->dst].number = res;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_JMP):
                if (ip->c) locals[ip->dst] = locals[ip->a];
                remaining -= cost;
                ip = bc + ip->aux;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_JMP_FALSE):
                remaining -= cost;
                ip = locals[ip->a].number == 0 ? bc + ip->aux : ip + 1;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_JMP_TRUE):
                remaining -= cost;
                ip = locals[ip->a].number != 0 ? bc + ip->aux : ip + 1;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_JMP_I64_CMP): {
                bool cond = ip->c == TA_OP_I64_EQ ? locals[ip->a].bits == locals[ip->b].bits
                                                  : locals[ip->a].bits != locals[ip->b].bits;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_JMP_F64_CMP): {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                uint8_t sub = ip->c;
                bool cond = sub == TA_OP_F64_EQ ? left == right : sub == TA_OP_F64_NE ? left != right :
                    sub == TA_OP_F64_LT ? left < right : sub == TA_OP_F64_GT ? left > right :
                    sub == TA_OP_F64_LE ? left <= right : left >= right;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_JMP_I32_CMP): {
                int32_t left = (int32_t)locals[ip->a].number, right = (int32_t)locals[ip->b].number;
                uint8_t sub = ip->c;
                bool cond = sub == TA_OP_I32_EQ ? left == right : sub == TA_OP_I32_NE ? left != right :
                    sub == TA_OP_I32_LT_S ? left < right : sub == TA_OP_I32_GT_S ? left > right :
                    sub == TA_OP_I32_LE_S ? left <= right : left >= right;
                remaining -= cost;
                ip = (cond != (ip->dst != 0)) ? bc + ip->aux : ip + 1;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_JMP_FAR):
                if (ip->c) locals[ip->dst] = locals[ip->a];
                remaining -= cost;
                ip = bc + ta_bc_wide_operand(ip + 1);
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_JMP_FALSE_FAR):
            TA_BC_CASE(TA_BC_JMP_TRUE_FAR):
            TA_BC_CASE(TA_BC_JMP_I64_CMP_FAR):
            TA_BC_CASE(TA_BC_JMP_F64_CMP_FAR):
            TA_BC_CASE(TA_BC_JMP_I32_CMP_FAR):
                remaining -= cost;
                ip = ta_bc_far_jump_taken(ip, locals) ? bc + ta_bc_wide_operand(ip + 1) : ip + 2;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_JMP_TABLE): {
                uint32_t index = (uint32_t)(int32_t)locals[ip->a].number, last = ip->aux;
                remaining -= cost;
                ip = bc + ta_bc_wide_operand(ip + 1u + (index < last ? index : last - 1u));
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_RETURN):
                if (invocation->session.frame_count > 1 && frame->return_mode == TA_RETURN_PLAIN &&
                    !frame->truth_result && invocation->session.frame_count != invocation->session.initializing) {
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
                {
                    bool has_res = ip->a != 0;
                    uint32_t base = frame->value_base;
                    if (has_res && base >= TA_VALUE_DEPTH) {
                        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                        run->spent = fuel - remaining;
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
                            return;
                        }
                        remaining = fuel - spent;
                    }
                    goto reload_bc;
                }
            TA_BC_CASE(TA_BC_VALUE_NUMBER):
                locals[ip->dst] = ta_pack_value(TA_NUMBER, locals[ip->a].number);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_NUMBER_INT32):
                locals[ip->dst].number = (double)(int32_t)ta_number_word(locals[ip->a].number);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_VALUE_ADD): {
                ta_binary64 left = locals[ip->a], right = locals[ip->b];
                uint8_t lkind = ta_tag_kind(left.bits), rkind = ta_tag_kind(right.bits);
                if (lkind == TA_NUMBER && rkind == TA_NUMBER) {
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, left.number + right.number);
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if ((lkind == TA_STRING || rkind == TA_STRING) &&
                    !(invocation->hot.managed.spill != NULL &&
                      invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below) &&
                    !invocation->hot.importing_data && invocation->hot.value_count < TA_VALUE_DEPTH) {
                    ta_bc_binary_op add_op = {.left = left, .right = right};
                    int done = ta_bc_string_add(invocation, &add_op);
                    if (done > 0) {
                        locals[ip->dst] = add_op.result;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                    if (done < 0) {
                        run->spent = fuel - remaining;
                        return;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_VALUE_ARITH):
                if (ta_tag_kind(locals[ip->a].bits) == TA_NUMBER && ta_tag_kind(locals[ip->b].bits) == TA_NUMBER) {
                    int32_t sub = (int32_t)locals[ip->c].number;
                    double left = locals[ip->a].number, right = locals[ip->b].number, out;
                    if (sub == TA_OP_F64_SUB) out = left - right;
                    else if (sub == TA_OP_F64_MUL) out = left * right;
                    else if (sub == TA_OP_F64_DIV) out = left / right;
                    else if (sub == TA_NUMERIC_REMAINDER) out = ta_number_remainder(left, right);
                    else if (sub == TA_NUMERIC_POWER) out = ta_number_power(left, right);
                    else if (sub >= TA_OP_I32_AND && sub <= TA_OP_I32_SHR_U) {
                        uint32_t bits = ta_integer_binary((uint8_t)sub, ta_number_word(left), ta_number_word(right));
                        out = sub == TA_OP_I32_SHR_U ? (double)bits : (double)(int32_t)bits;
                    } else goto slow_intrinsic;
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, out);
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_VALUE_REL):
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
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_VALUE_EQUAL): {
                ta_binary64 left = locals[ip->a], right = locals[ip->b];
                uint8_t l_kind = ta_tag_kind(left.bits), r_kind = ta_tag_kind(right.bits);
                if (l_kind != r_kind) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (l_kind == TA_NUMBER) {
                    locals[ip->dst].number = left.number == right.number;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (left.bits == right.bits && l_kind != TA_BIGINT) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (l_kind == TA_STRING) {
                    int eq = ta_bc_strings_equal(invocation, ta_unpack_scalar(left), ta_unpack_scalar(right));
                    if (eq >= 0) {
                        locals[ip->dst].number = (double)eq;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (l_kind != TA_BIGINT && l_kind != TA_VOID && l_kind != TA_NULL && l_kind != TA_BOOLEAN) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                } else if (l_kind == TA_BOOLEAN && (uint32_t)left.bits <= 1 && (uint32_t)right.bits <= 1) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_STRING_EQUAL): {
                double left_ref = locals[ip->a].number, right_ref = locals[ip->b].number;
                if (left_ref == right_ref) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                int eq = ta_bc_strings_equal(invocation, left_ref, right_ref);
                if (eq >= 0) {
                    locals[ip->dst].number = (double)eq;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_VALUE_TYPEOF): {
                unsigned name = ta_type_name(ta_tag_kind(locals[ip->a].bits));
                if (__builtin_expect(name != TA_NAME_COUNT, 1)) {
                    locals[ip->dst].number = (double)(TA_NAME_REFERENCE + (int32_t)name);
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CELL_NEW): {
                ta_bc_new_object made = {.kind = TA_OBJECT_CELL};
                if (__builtin_expect(ta_bc_new_object_at(&invocation->hot, invocation->session.collect_below, &made) != NULL, 1)) {
                    invocation->hot.objects[-(ptrdiff_t)made.id].value.cell = locals[ip->a].bits;
                    locals[ip->dst].number = (double)made.id;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CELL_INIT): {
                ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (__builtin_expect(cell != NULL && cell->value.cell == ta_tag_prefix(0), 1)) {
                    cell->value.cell = locals[ip->b].bits;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CLOSURE_NEW): { /* A linked image makes its closures with its bridge (ta_link_imports). */
                double function = locals[ip->a].number;
                uint32_t capacity = (uint32_t)(int32_t)locals[ip->b].number;
                if (__builtin_expect(invocation->session.module->imports[ip->aux] == TA_INTRINSIC_CLOSURE_NEW &&
                                     ta_guest_function_reference(invocation, function) && capacity <= TA_MAX_LOCALS, 1)) {
                    ta_bc_new_object made = {.kind = TA_OBJECT_CLOSURE, .bytes = sizeof(ta_closure) + capacity * sizeof(uint32_t)};
                    ta_closure *closure = ta_bc_new_object_at(&invocation->hot, invocation->session.collect_below, &made);
                    if (__builtin_expect(closure != NULL, 1)) {
                        *closure = (ta_closure){.function = (uint32_t)function, .capacity = capacity};
                        invocation->hot.objects[-(ptrdiff_t)made.id].value.closure = closure;
                        locals[ip->dst].number = -(double)made.id;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CLOSURE_CAPTURE): {
                ta_closure *closure = ta_closure_at(invocation, locals[ip->a].number);
                uint32_t cell = (uint32_t)(int32_t)locals[ip->b].number;
                if (__builtin_expect(closure != NULL && closure->count < closure->capacity &&
                                     ta_session_object_at(invocation, cell, TA_OBJECT_CELL) != NULL, 1)) {
                    closure->cells[closure->count++] = cell;
                    locals[ip->dst] = locals[ip->a];
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_OBJECT_DEFINE): {
                ta_binary64 key = locals[ip->b];
                if (ta_tag_kind(key.bits) == TA_STRING && ta_bc_static_string((int32_t)key.bits)) {
                    ta_bc_ternary_op op = {.target = locals[ip->a], .key = key, .value = locals[ip->c]};
                    if (ta_bc_object_define(invocation, &op)) {
                        locals[ip->dst] = op.result;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_INSTANCE_METHOD): {
                if (ta_bc_instance_method(invocation, locals[ip->a], &locals[ip->dst])) {
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ORDINARY_INSTANCE): {
                int instance = ta_bc_ordinary_instance(invocation, locals[ip->a], locals[ip->b]);
                if (instance >= 0) {
                    locals[ip->dst].number = (double)instance;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_VALUE_TRUTH): {
                ta_binary64 val = locals[ip->a];
                uint8_t kind = ta_tag_kind(val.bits);
                if (kind == TA_NUMBER) {
                    locals[ip->dst].number = val.number != 0 && val.number == val.number;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (kind == TA_BOOLEAN && (uint32_t)val.bits <= 1) {
                    locals[ip->dst].number = (uint32_t)val.bits != 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if ((kind == TA_VOID || kind == TA_NULL) && (uint32_t)val.bits == 0) {
                    locals[ip->dst].number = 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (kind == TA_RECORD && ta_session_object_at(invocation, (uint32_t)val.bits, TA_OBJECT_RECORD) != NULL) {
                    locals[ip->dst].number = 1;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                /* A string is true when it is not empty; an array or a function always is. */
                ta_string_view text;
                if ((kind == TA_STRING && ta_string_view_at(invocation, ta_unpack_scalar(val), &text)) ||
                    ((kind == TA_ARRAY || kind == TA_FUNCTION) && ta_identity_valid(invocation, kind, ta_unpack_scalar(val)))) {
                    locals[ip->dst].number = kind != TA_STRING || text.units.length != 0;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_VALUE_READ_FIELD): {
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
                                ta_layout_entry_valid(invocation, identity, invocation->layout_fields[slot_index].epoch)) {
                                uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                    locals[ip->dst].bits = val;
                                    remaining -= cost;
                                    ++ip;
                                    TA_BC_NEXT;
                                }
                            }
                            uint64_t site_value;
                            if (record->indices == TA_INDICES_NONE &&
                                ta_bc_site_hit(&invocation->hot, &(ta_bc_site_query){ip, ta_pack_value(TA_STRING, name).bits, record}, &site_value)) {
                                locals[ip->dst].bits = site_value;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        } else if (record->field_count < TA_RECORD_TABLE) {
                            for (uint32_t k = 0; k < record->field_count; ++k) {
                                const ta_map_pair *field = &ta_record_pairs(record)[k];
                                if (field->key.type == TA_STRING && (int32_t)field->key.value == name &&
                                    __builtin_expect(ta_tag_kind(field->value) != TA_ACCESSOR, 1)) {
                                    locals[ip->dst].bits = field->value;
                                    remaining -= cost;
                                    ++ip;
                                    goto next_bc_op;
                                }
                            }
                            /* A typed array's length, while its chain reads it through the intrinsic getter. */
                            if (record->field_count == 0 && ta_typed_indices(record) && name == invocation->session.module->length_offset) {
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
                                    TA_BC_NEXT;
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
                        TA_BC_NEXT;
                    }
                    /* A key another site named (its own literal, or a linked image's), a table of fields or an
                     * inherited one: the record lookup, without the operand stack. */
                    if (ta_bc_static_string(name) &&
                        invocation->hot.managed.capacity - invocation->hot.managed.used >= invocation->session.collect_below) {
                        ta_bc_cache_outcome read = {.opcode = TA_BC_VALUE_READ_FIELD, .first = receiver,
                                                    .second = ta_pack_value(TA_STRING, name), .site = ip};
                        if (ta_bc_record_read(invocation, &read)) {
                            locals[ip->dst] = read.result;
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                } else if (rkind == TA_ARRAY) {
                    const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
                    if (array != NULL) {
                        if (name == invocation->session.module->length_offset && name >= 0) {
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                        uint32_t slot = ta_array_cache_index(name);
                        if (ta_cache_epoch_valid(&invocation->hot, invocation->hot.array_fields[slot].epoch) &&
                            invocation->hot.array_fields[slot].name == name) {
                            uint64_t cached_value = invocation->hot.array_fields[slot].value;
                            if (cached_value == TA_ARRAY_LENGTH_MARK) {
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                            if (!array->sparse && array->prototype.bits == 0) {
                                locals[ip->dst].bits = cached_value;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    }
                } else if (rkind == TA_NATIVE && !invocation->hot.builtins_patched) {
                    uint32_t nid = (uint32_t)receiver.bits;
                    uint32_t slot = ((nid * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
                    if (invocation->native_fields[slot].native == nid && invocation->native_fields[slot].name == name &&
                        ta_native_field_valid(invocation, invocation->native_fields[slot].epoch) &&
                        invocation->native_fields[slot].value != 0) {
                        locals[ip->dst].bits = invocation->native_fields[slot].value;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (rkind == TA_STRING && name == invocation->session.module->length_offset && name >= 0) {
                    double string_length;
                    if (ta_bc_string_length(invocation, receiver, &string_length)) {
                        locals[ip->dst] = ta_pack_value(TA_NUMBER, string_length);
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (rkind == TA_STRING) {
                    uint32_t slot = ta_array_cache_index(name);
                    if (ta_cache_epoch_valid(&invocation->hot, invocation->hot.string_fields[slot].epoch) &&
                        invocation->hot.string_fields[slot].name == name) {
                        locals[ip->dst].bits = invocation->hot.string_fields[slot].value;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (rkind == TA_NAMESPACE) {
                    ta_bc_cache_outcome read = {.first = receiver, .second = ta_pack_value(TA_STRING, name)};
                    if (ta_bc_namespace_read(invocation, &read)) {
                        locals[ip->dst] = read.result;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (ta_bc_collection_kind(rkind)) {
                    uint64_t method = ta_bc_collection_method(invocation, receiver, name);
                    if (method != 0) {
                        locals[ip->dst].bits = method;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            next_bc_op:
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_OBJECT_READ_FIELD): {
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
                            ta_layout_entry_valid(invocation, identity, invocation->layout_fields[slot_index].epoch)) {
                            uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                            if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                locals[ip->dst].bits = val;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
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
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_SHAPE_READ): {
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
                                TA_BC_NEXT;
                            }
                            goto slow_intrinsic;
                        }
                        const uint64_t *field = ta_guarded_own_slot(record, slot, name);
                        if (field != NULL && __builtin_expect(ta_tag_kind(*field) != TA_ACCESSOR, 1)) {
                            locals[ip->dst].bits = *field;
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_SHAPE_WRITE): {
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
                            TA_BC_NEXT;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CELL_READ): {
                const ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                    locals[ip->dst].bits = cell->value.cell;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CELL_WRITE): {
                ta_object *cell = ta_session_object_at(invocation, (uint32_t)(int32_t)locals[ip->a].number, TA_OBJECT_CELL);
                if (__builtin_expect(cell != NULL && cell->value.cell != ta_tag_prefix(0), 1)) {
                    cell->value.cell = locals[ip->b].bits;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CLOSURE_CELL): {
                ta_binary64 fn_val = locals[ip->a];
                if (ta_tag_kind(fn_val.bits) == TA_FUNCTION) {
                    const ta_closure *closure = ta_closure_at(invocation, ta_unpack_scalar(fn_val));
                    uint32_t index = (uint32_t)(int32_t)locals[ip->b].number;
                    if (__builtin_expect(closure != NULL && index < closure->count, 1)) {
                        locals[ip->dst].number = (double)closure->cells[index];
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_INTRINSIC_BINDING):
                if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                    uint32_t id = (uint32_t)(int32_t)locals[ip->a].number;
                    if (__builtin_expect(id != 0 && id < TA_NATIVE_COUNT && ta_initial_binding[id], 1)) {
                        locals[ip->dst] = ta_pack_value(TA_NATIVE, (double)id);
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_STATIC_ORIGINAL):
                if (__builtin_expect(!invocation->hot.builtins_patched, 1)) {
                    uint32_t index = (uint32_t)(int32_t)locals[ip->a].number;
                    if (__builtin_expect(index != 0 && index < sizeof ta_static_functions / sizeof ta_static_functions[0], 1)) {
                        locals[ip->dst].number = 1.0;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_GLOBAL_OBJECT): {
                uint32_t global_id = invocation->hot.well_known[TA_WELL_KNOWN_GLOBAL_OBJECT];
                if (__builtin_expect(global_id != 0, 1)) {
                    locals[ip->dst].number = (double)global_id;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_REQUIRE_OBJECT):
                if (__builtin_expect(ta_object_type(ta_tag_kind(locals[ip->a].bits)), 1)) {
                    locals[ip->dst] = locals[ip->a];
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_RESUME_KIND):
                locals[ip->dst].number = (double)invocation->session.resume_kind;
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_DISPATCH_SLOT): {
                ta_binary64 value = locals[ip->a];
                uint8_t kind = ta_tag_kind(value.bits);
                if (kind == TA_FUNCTION) {
                    uint32_t target = ta_function_target(invocation, ta_unpack_scalar(value));
                    if (target != 0) {
                        locals[ip->dst].number = (double)target;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (kind == TA_NATIVE) {
                    uint32_t slot = (uint32_t)value.bits;
                    if (slot != 0 && slot < TA_NATIVE_COUNT) {
                        locals[ip->dst].number = 1.0;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CASE_INDEX):
                locals[ip->dst].number = ta_number_case_index(locals[ip->a].number, locals[ip->b].number);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            TA_BC_CASE(TA_BC_MODULE_INITIALIZED):
                if (__builtin_expect(locals[ip->a].number != 0, 1)) {
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_PROPERTY_READ): {
                ta_binary64 receiver = locals[ip->a], key = locals[ip->b];
                uint8_t rkind = ta_tag_kind(receiver.bits);
                uint8_t kkind = ta_tag_kind(key.bits);
                if (rkind == TA_ARRAY) {
                    if (kkind == TA_NUMBER) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_ARRAY);
                        if (obj != NULL) {
                            const ta_array *array = obj->value.array;
                            const ta_ordered_table *sparse = array->sparse;
                            double d = key.number;
                            if (d >= 0 && d < (double)(sparse ? sparse->used : array->count)) {
                                uint32_t element_index = (uint32_t)d;
                                if ((double)element_index == d &&
                                    (!sparse || (sparse->entries[element_index].key.type == TA_NUMBER &&
                                                 sparse->entries[element_index].key.value == d))) {
                                    uint64_t val = (sparse ? sparse->values : array->values)[element_index];
                                    if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                        locals[ip->dst].bits = val;
                                        remaining -= cost;
                                        ++ip;
                                        TA_BC_NEXT;
                                    }
                                }
                            }
                            /* Any other index (a hole, past the end, negative): the slow path's own and
                             * chain lookup (ta_array_lookup) without its generic steps; a getter or a
                             * Proxy on the chain still goes there. */
                            ta_key index = ta_index_key(d);
                            uint64_t word = ta_tag_prefix(TA_VOID);
                            ta_array_lookup(invocation, (ta_array_key){array, &index}, &word);
                            if (ta_tag_kind(word) != TA_ACCESSOR) {
                                locals[ip->dst].bits = word;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    } else if (kkind == TA_STRING) {
                        int32_t name = (int32_t)key.bits;
                        const ta_array *array = ta_array_at(invocation, (double)(uint32_t)receiver.bits);
                        if (array != NULL) {
                            if (name == invocation->session.module->length_offset && name >= 0) {
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                            uint32_t slot = ta_array_cache_index(name);
                            if (ta_cache_epoch_valid(&invocation->hot, invocation->hot.array_fields[slot].epoch) &&
                                invocation->hot.array_fields[slot].name == name) {
                                uint64_t cached_value = invocation->hot.array_fields[slot].value;
                                if (cached_value == TA_ARRAY_LENGTH_MARK) {
                                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                    remaining -= cost;
                                    ++ip;
                                    TA_BC_NEXT;
                                }
                                if (!array->sparse && array->prototype.bits == 0) {
                                    locals[ip->dst].bits = cached_value;
                                    remaining -= cost;
                                    ++ip;
                                    TA_BC_NEXT;
                                }
                            }
                        }
                    }
                } else if (rkind == TA_STRING && kkind == TA_NUMBER) {
                    /* A string's code unit at an integer index below its length: an own index of
                     * the string exotic object (10.4.3.5), which no prototype can shadow. */
                    ta_string_view view;
                    double d = key.number;
                    if (ta_bc_string_units(invocation, ta_unpack_scalar(receiver), &view) &&
                        d >= 0 && d < (double)(view.units.length / 2) && d == (double)(size_t)d) {
                        locals[ip->dst] = ta_unit_value(view.units, (size_t)d);
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                } else if (rkind == TA_NATIVE && kkind == TA_STRING && !invocation->hot.builtins_patched) {
                    int32_t name = (int32_t)key.bits;
                    uint32_t nid = (uint32_t)receiver.bits;
                    uint32_t slot = ((nid * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
                    if (invocation->native_fields[slot].native == nid && invocation->native_fields[slot].name == name &&
                        ta_native_field_valid(invocation, invocation->native_fields[slot].epoch) &&
                        invocation->native_fields[slot].value != 0) {
                        locals[ip->dst].bits = invocation->native_fields[slot].value;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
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
                                    ta_layout_entry_valid(invocation, identity, invocation->layout_fields[slot_index].epoch)) {
                                    uint64_t val = ta_field_value(record, invocation->layout_fields[slot_index].slot);
                                    if (__builtin_expect(ta_tag_kind(val) != TA_ACCESSOR, 1)) {
                                        locals[ip->dst].bits = val;
                                        remaining -= cost;
                                        ++ip;
                                        TA_BC_NEXT;
                                    }
                                }
                                uint64_t site_value;
                                if (record->indices == TA_INDICES_NONE &&
                                    ta_bc_site_hit(&invocation->hot, &(ta_bc_site_query){ip, key.bits, record}, &site_value)) {
                                    locals[ip->dst].bits = site_value;
                                    remaining -= cost;
                                    ++ip;
                                    TA_BC_NEXT;
                                }
                            } else if (record->field_count == 0 && !ta_typed_indices(record)) {
                                if (ta_tag_kind(record->prototype.bits) == TA_RECORD && (uint32_t)record->prototype.bits != 0)
                                    cache_ref = (uint32_t)record->prototype.bits;
                            } else if (record->field_count < TA_RECORD_TABLE && !ta_typed_indices(record)) {
                                for (uint32_t k = 0; k < record->field_count; ++k) {
                                    const ta_map_pair *field = &ta_record_pairs(record)[k];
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
                            TA_BC_NEXT;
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
                                TA_BC_NEXT;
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
                            TA_BC_NEXT;
                        }
                    }
                } else if ((rkind == TA_MAP || rkind == TA_SET) && kkind == TA_STRING) {
                    uint64_t method = ta_bc_collection_method(invocation, receiver, (int32_t)key.bits);
                    if (method != 0) {
                        locals[ip->dst].bits = method;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                if (rkind == TA_RECORD && (kkind == TA_STRING ? ta_bc_static_string((int32_t)key.bits)
                                                              : kkind == TA_SYMBOL && (int32_t)key.bits >= -64)) {
                    ta_bc_cache_outcome read = {.opcode = TA_BC_PROPERTY_READ, .first = receiver, .second = key, .site = ip};
                    if (ta_bc_record_read(invocation, &read)) {
                        locals[ip->dst] = read.result;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            next_prop_read:
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_PROPERTY_WRITE): {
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
                                        ta_layout_entry_valid(invocation, identity, invocation->layout_fields[slot_index].epoch)) {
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
                                            TA_BC_NEXT;
                                        }
                                    }
                                } else if (record->field_count < TA_RECORD_TABLE) {
                                    for (uint32_t k = 0; k < record->field_count; ++k) {
                                        ta_map_pair *field = &ta_record_pairs(record)[k];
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
                    /* A key another site named, a new key or a table of fields: the plain record write, when
                     * nothing on the chain can intercept it (ta_record_write_plain), without the operand stack. */
                    if (ta_bc_static_string(name) && !invocation->hot.importing_data &&
                        invocation->hot.managed.capacity - invocation->hot.managed.used >= invocation->session.collect_below &&
                        invocation->hot.managed.capacity - invocation->hot.managed.used >= 2048u) {
                        const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                        if (obj != NULL && !obj->value.ordinary.record->nonextensible) {
                            ta_record_write write = {.receiver = receiver, .name = key, .value = value};
                            if (!ta_record_write_plain(invocation, &write)) goto slow_intrinsic;
                            if (write.done) {
                                locals[ip->dst] = value;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    }
                } else if (ta_tag_kind(receiver.bits) == TA_RECORD && ta_tag_kind(key.bits) == TA_NUMBER && ta_tag_kind(value.bits) == TA_NUMBER) {
                    /* A Number stored in a Number typed array's element at an integer index below its length. */
                    const ta_object *obj = ta_session_object_at(invocation, (uint32_t)receiver.bits, TA_OBJECT_RECORD);
                    if (obj != NULL && obj->value.ordinary.record->indices == TA_INDICES_BYTES) {
                        const ta_byte_box *box = (const ta_byte_box *)obj->value.ordinary.record;
                        double d = key.number;
                        if (!box->immutable && d >= 0 && d < (double)(box->bytes.length / ta_element_size(box->type)) && d == (double)(size_t)d) {
                            const ta_byte_box *writable = (const ta_byte_box *)ta_writable_record(invocation, &box->ordinary);
                            if (writable != NULL) {
                                size_t size = ta_element_size(writable->type);
                                ta_element_store((uint8_t *)(uintptr_t)writable->bytes.data + (size_t)d * size, writable->type, value.number);
                                locals[ip->dst] = value;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    }
                }
                goto slow_intrinsic;
            next_prop_write:
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_PROPERTY_HAS): {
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
                            TA_BC_NEXT;
                        }
                        /* An own key: the layout cache names its slot, or a pair holds it. */
                        const ta_object *obj = ta_session_object_at(invocation, ref, TA_OBJECT_RECORD);
                        if (obj != NULL && !ta_typed_indices(obj->value.ordinary.record)) {
                            const ta_record *record = obj->value.ordinary.record;
                            bool own = false;
                            if (record->field_count == TA_RECORD_SHAPED) {
                                uint32_t identity = record->compact.shape->identity;
                                uint32_t slot_index = ta_layout_cache_index(identity, name);
                                own = invocation->layout_fields[slot_index].layout == identity &&
                                    invocation->layout_fields[slot_index].name == name &&
                                    ta_layout_entry_valid(invocation, identity, invocation->layout_fields[slot_index].epoch);
                            } else if (record->field_count < TA_RECORD_TABLE) {
                                for (uint32_t k = 0; k < record->field_count && !own; ++k) {
                                    const ta_map_pair *field = &ta_record_pairs(record)[k];
                                    own = field->key.type == TA_STRING && (int32_t)field->key.value == name;
                                }
                            }
                            if (own) {
                                locals[ip->dst].number = 1;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    }
                }
                if (ta_tag_kind(receiver.bits) == TA_RECORD || ta_tag_kind(receiver.bits) == TA_ARRAY) {
                    int has = ta_bc_record_has(invocation, receiver, key);
                    if (has >= 0) {
                        locals[ip->dst].number = has;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_REMAINDER): {
                double left = locals[ip->a].number, right = locals[ip->b].number;
                if (left >= 0.0 && right > 0.0 && left < 4503599627370496.0 && right < 4503599627370496.0 &&
                    ((ta_binary64){.number = left}.bits >> 63) == 0) {
                    uint64_t ia = (uint64_t)left, ib = (uint64_t)right;
                    if ((double)ia == left && (double)ib == right) {
                        locals[ip->dst].number = (double)(ia % ib);
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                locals[ip->dst].number = ta_number_remainder(left, right);
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_CALL_UNARY): {
                ta_binary64 target = locals[ip->a], arg = locals[ip->b];
                if (ta_identity_conversion(target, arg)) {
                    locals[ip->dst] = arg;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                if (ta_tag_kind(target.bits) == TA_NATIVE && (uint32_t)target.bits == TA_NATIVE_GLOBAL_NUMBER) {
                    uint8_t kind = ta_tag_kind(arg.bits);
                    if (kind == TA_STRING) {
                        double parsed;
                        if (ta_bc_string_to_uint(invocation, arg, &parsed)) {
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, parsed);
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                    if (kind == TA_BOOLEAN) { locals[ip->dst] = ta_pack_value(TA_NUMBER, (uint32_t)arg.bits ? 1.0 : 0.0); remaining -= cost; ++ip; TA_BC_NEXT; }
                    if (kind == TA_NULL) { locals[ip->dst] = ta_pack_value(TA_NUMBER, 0.0); remaining -= cost; ++ip; TA_BC_NEXT; }
                    if (kind == TA_VOID) { locals[ip->dst] = ta_pack_value(TA_NUMBER, ta_binary64_nan()); remaining -= cost; ++ip; TA_BC_NEXT; }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_DEFAULT): {
                uint64_t word = locals[ip->a].bits;
                locals[ip->dst] = (word == ta_tag_prefix(TA_VOID) || word == ta_tag_prefix(TA_NULL)) ? locals[ip->b] : locals[ip->a];
                remaining -= cost;
                ++ip;
                TA_BC_NEXT;
            }
            TA_BC_CASE(TA_BC_TO_NUMBER):
                if (ta_tag_kind(locals[ip->a].bits) == TA_NUMBER) {
                    locals[ip->dst] = locals[ip->a];
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            TA_BC_CASE(TA_BC_MAP_GET):
            TA_BC_CASE(TA_BC_MAP_HAS): {
                const ta_ordered_table *map = ta_table_at(invocation, locals[ip->a].number, TA_MAP);
                if (map != NULL && ta_collection_plain(invocation, map, TA_MAP)) {
                    ta_binary64 tagged = locals[ip->b];
                    ta_key key = {.type = ta_tag_kind(tagged.bits), .value = ta_unpack_scalar(tagged)};
                    if (ta_make_key(invocation, &key)) {
                        uint64_t val = ta_tag_prefix(TA_VOID);
                        bool present = ta_map_get(map, &key, &val);
                        if (ip->opcode == TA_BC_MAP_HAS) locals[ip->dst].number = present;
                        else locals[ip->dst].bits = val;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ITER_STEP): {
                const ta_object *obj = ta_iterator_object(invocation, locals[ip->a].number);
                if (obj != NULL && obj->value.iterator->mode != TA_ITER_ENTRIES && obj->value.iterator->source != TA_STRING) {
                    ta_iterator *it = obj->value.iterator;
                    if (ta_iterator_advance(invocation, it)) {
                        locals[ip->dst].bits = it->done ? ta_tag_prefix(0) : it->current;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ARRAY_NEW): {
                ta_hot_state *hot = &invocation->hot;
                if (__builtin_expect(!hot->importing_data &&
                    hot->managed.capacity - hot->managed.used >= sizeof(ta_array) + sizeof(ta_object) + 16u &&
                    (hot->free_head != 0 || hot->object_count < TA_IMAGE_BASE - 1u), 1)) {
                    size_t addr = (size_t)(uintptr_t)(hot->managed.data + hot->managed.used);
                    size_t pad = (_Alignof(ta_array) - (addr & (_Alignof(ta_array) - 1u))) & (_Alignof(ta_array) - 1u);
                    ta_array *array = (ta_array *)(void *)(hot->managed.data + hot->managed.used + pad);
                    hot->managed.used += pad + sizeof(ta_array);
                    *array = (ta_array){0};
                    if (__builtin_expect(invocation->session.guest_realm != 0, 0)) ta_realm_array_prototype(invocation, array);
                    uint32_t id = hot->free_head;
                    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
                    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
                    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array};
                    locals[ip->dst].number = (double)id;
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ARRAY_APPEND): {
                double handle = locals[ip->a].number;
                if (handle >= 1.0 && handle <= (double)invocation->hot.object_count) {
                    uint32_t ref = (uint32_t)handle;
                    const ta_object *obj = invocation->hot.objects - ref;
                    if (obj->kind == TA_OBJECT_ARRAY) {
                        ta_array *array = obj->value.array;
                        if (!array->sparse && array->length == array->count &&
                            !array->nonextensible && !array->length_read_only && !array->has_own_accessors &&
                            !invocation->hot.has_read_only_index && !invocation->hot.has_guest_accessors) {
                            if (array->length < array->capacity) {
                                array->values[array->length] = locals[ip->b].bits;
                                array->count = ++array->length;
                                locals[ip->dst] = locals[ip->a];
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                            if (ta_bc_array_push_grow(invocation, array, locals[ip->b].bits)) {
                                locals[ip->dst] = locals[ip->a];
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ARRAY_READ): {
                const ta_array *array = ta_array_at(invocation, locals[ip->a].number);
                if (array != NULL) {
                    double index = locals[ip->b].number;
                    uint64_t val = (!array->sparse && index >= 0 && index < (double)array->count && (uint32_t)index == index)
                        ? array->values[(uint32_t)index]
                        : ta_array_element(invocation, array, index);
                    if (ta_tag_kind(val) != TA_ACCESSOR) {
                        locals[ip->dst].bits = val;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ARRAY_LENGTH): {
                const ta_array *array = ta_array_at(invocation, locals[ip->a].number);
                if (__builtin_expect(array != NULL, 1)) {
                    locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                    remaining -= cost;
                    ++ip;
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_ARRAY_WRITE): {
                double handle = locals[ip->a].number, index = locals[ip->b].number;
                const ta_array *existing = ta_array_at(invocation, handle);
                ta_array *array = existing != NULL ? ta_writable_array(invocation, existing, handle) : NULL;
                if (array != NULL && !array->sparse && index >= 0 && (double)(uint32_t)index == index) {
                    uint32_t pos = (uint32_t)index;
                    if (pos < array->count) {
                        ta_binary64 val = locals[ip->c];
                        array->values[pos] = val.bits;
                        locals[ip->dst] = val;
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                    if (pos == array->count && array->length == array->count &&
                        !array->nonextensible && !array->length_read_only && !array->has_own_accessors &&
                        !invocation->hot.has_read_only_index && !invocation->hot.has_guest_accessors) {
                        ta_binary64 val = locals[ip->c];
                        if (pos < array->capacity) {
                            array->values[pos] = val.bits;
                            array->count = ++array->length;
                            locals[ip->dst] = val;
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                        if (ta_bc_array_push_grow(invocation, array, val.bits)) {
                            locals[ip->dst] = val;
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_OBJECT_LITERAL): {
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
                    TA_BC_NEXT;
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_SHAPE_LITERAL): {
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                uint32_t count = (uint32_t)ip->a - 1u;
                uint32_t descriptor = (uint32_t)(int32_t)locals[regs[0]].number;
                ta_hot_state *hot = &invocation->hot;
                /* Values past the inline ones take a block right after the record. */
                size_t extra = count > TA_SHAPE_INLINE ? ta_overflow_capacity(count) * sizeof(uint64_t) : 0;
                if (__builtin_expect(count <= TA_SHAPE_FIELDS && descriptor < invocation->session.module->layout_count &&
                    hot->root != NULL && !hot->importing_data &&
                    hot->managed.capacity - hot->managed.used >= sizeof(ta_record) + extra + sizeof(ta_object) + 16u &&
                    (hot->free_head != 0 || hot->object_count < TA_IMAGE_BASE - 1u), 1)) {
                    const ta_record_shape *shape = invocation->session.module->literal_layouts[descriptor];
                    if (__builtin_expect(shape->count == count, 1)) {
                        size_t addr = (size_t)(uintptr_t)(hot->managed.data + hot->managed.used);
                        size_t pad = (_Alignof(ta_record) - (addr & (_Alignof(ta_record) - 1u))) & (_Alignof(ta_record) - 1u);
                        ta_record *record = (ta_record *)(void *)(hot->managed.data + hot->managed.used + pad);
                        void *block = record + 1;
                        hot->managed.used += pad + sizeof(ta_record) + extra;
                        record->prototype = ta_record_ref(hot->root);
                        record->indices = TA_INDICES_NONE;
                        record->nonextensible = record->has_own_accessors = record->builtin_namespace = record->is_prototype = false;
                        /* One field fits the record's inline pair; more take the literal's layout. */
                        if (count == 1) {
                            record->pair = (ta_map_pair){.key = shape->keys[0], .value = locals[regs[1]].bits};
                            record->field_count = 1;
                        } else {
                            record->compact.shape = shape;
                            record->compact.overflow = count > TA_SHAPE_INLINE ? block : NULL;
                            for (uint32_t k = 0; k < count; ++k) *ta_field_address(record, k) = locals[regs[1u + k]].bits;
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
                        TA_BC_NEXT;
                    }
                }
                goto slow_intrinsic;
            }
            TA_BC_CASE(TA_BC_CALL_INTRINSIC):
                /* Two string registers joined (string += string): in place while the heap has room. */
                if (invocation->session.module->imports[ip->aux] == TA_INTRINSIC_STRING_CONCAT) {
                    ta_bc_binary_op op = {.left = ta_pack_value(TA_STRING, locals[ip->a].number),
                                          .right = ta_pack_value(TA_STRING, locals[ip->b].number)};
                    if (ta_bc_string_add(invocation, &op) > 0) {
                        locals[ip->dst].number = ta_unpack_scalar(op.result);
                        remaining -= cost;
                        ++ip;
                        TA_BC_NEXT;
                    }
                }
                /* fall through */
            slow_intrinsic: {
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_intrinsic_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; TA_BC_NEXT; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                return;
            }
            TA_BC_CASE(TA_BC_CALL_GUEST): {
                const ta_prepared_function *target_fn = &invocation->session.module->functions[ip->aux];
                if (__builtin_expect(target_fn->bc != NULL, 1)) {
                    uint32_t rpc = (uint32_t)(ip - bc);
                    uint32_t base = frame->value_base;
                    if (__builtin_expect(base <= TA_VALUE_DEPTH, 1)) {
                        /* Past the inline frames a tail call's callee takes its caller's frame. */
                        if (__builtin_expect(invocation->session.frame_count >= TA_FRAME_INLINE, 0) && ta_bc_tail_position(fn, ip)) goto tail_call;
                        ta_frame *next = ta_push_frame(invocation, target_fn->frame_width);
                        if (next != NULL) {
                            invocation->hot.value_count = base;
                            frame->position = rpc + 1u;
                            next->function = target_fn;
                            next->position = 0;
                            next->generator = 0;
                            next->truth_result = false;
                            next->return_mode = TA_RETURN_PLAIN;
                            next->value_base = base;
                            ta_binary64 *next_locals = next->locals;
                            uint32_t argc = ip->c & 0x7fu;
                            if (argc > 2u) {
                                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                                for (uint32_t k = 0; k < argc; ++k) next_locals[k] = locals[regs[k]];
                            } else {
                                if (argc >= 1u) next_locals[0] = locals[ip->a];
                                if (argc >= 2u) next_locals[1] = locals[ip->b];
                            }
                            ta_fill_frame(next_locals, target_fn, argc);
                            remaining -= cost;
                            frame = next;
                            fn = target_fn;
                            bc = target_fn->bc;
                            locals = next_locals;
                            ip = bc;
                            TA_BC_NEXT;
                        }
                    }
                }
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_guest_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                return;
            }
            TA_BC_CASE(TA_BC_DISPATCH_CALL): {
                const uint8_t *regs = fn->bc_args + ta_bc_args_offset(ip);
                ta_binary64 callee = locals[regs[1]];
                uint32_t supplied = ip->a;
                uint8_t ckind = ta_tag_kind(callee.bits);
                if (ckind == TA_FUNCTION && invocation->session.module->plain_dispatch != NULL) {
                    /* A function's own slot is looked up at once; a closure's function, as the site last
                     * found it (ta_bc_closure_target), which skips the lookup of its handle. */
                    const ta_call_site *call_site = &invocation->hot.call_sites[ta_call_site_at(ip)];
                    const ta_prepared_function *target_fn =
                        (int32_t)callee.bits >= 0 ? ta_bc_slot_target(invocation->session.module, (uint32_t)callee.bits)
                        : ta_bc_call_site_hit(&invocation->hot, call_site, &(ta_bc_site_query){ip, callee.bits, NULL})
                            ? (const ta_prepared_function *)call_site->target : ta_bc_closure_target(invocation, ip, callee);
                    if (target_fn != NULL) {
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
                                TA_BC_NEXT;
                            }
                        }
                        if (target_fn->bc != NULL) {
                            uint32_t rpc = (uint32_t)(ip - bc);
                            uint32_t base = frame->value_base;
                            if (__builtin_expect(base <= TA_VALUE_DEPTH, 1)) {
                                if (__builtin_expect(invocation->session.frame_count >= TA_FRAME_INLINE, 0) && ta_bc_tail_position(fn, ip))
                                    goto tail_call;
                                ta_frame *next = ta_push_frame(invocation, target_fn->frame_width);
                                if (next != NULL) {
                                    invocation->hot.value_count = base;
                                    frame->position = rpc + 1u;
                                    uint32_t lanes = target_fn->lanes;
                                    uint32_t copied = supplied < lanes ? supplied : lanes;
                                    next->function = target_fn;
                                    next->position = 0;
                                    next->generator = 0;
                                    next->truth_result = false;
                                    next->return_mode = TA_RETURN_PLAIN;
                                    next->value_base = base;
                                    ta_binary64 *next_locals = next->locals;
                                    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
                                    next_locals[0] = locals[regs[0]];
                                    for (uint32_t k = 0; k < copied; ++k) next_locals[1u + k] = locals[regs[2u + k]];
                                    for (uint32_t k = copied; k < lanes; ++k) next_locals[1u + k] = undef;
                                    next_locals[lanes + 1u] = callee;
                                    next_locals[lanes + 2u] = undef;
                                    next_locals[lanes + 3u].number = (double)supplied;
                                    ta_fill_frame(next_locals, target_fn, lanes + 4u);
                                    remaining -= cost;
                                    frame = next;
                                    fn = target_fn;
                                    bc = target_fn->bc;
                                    locals = next_locals;
                                    ip = bc;
                                    TA_BC_NEXT;
                                }
                            }
                        }
                    }
                } else if (ckind == TA_FUNCTION && (invocation->session.module->linked || invocation->session.module == &ta_builtins_module)) {
                    ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                    if (ta_bc_linked_guest(invocation, &step)) {
                        remaining -= cost;
                        goto reload_bc;
                    }
                } else if (ckind == TA_NATIVE && invocation->session.module->plain_native_dispatch && !invocation->session.module->linked) {
                    uint32_t nid = (uint32_t)callee.bits;
                    /* The site's route for the native, as last found (ta_bc_native_route). */
                    const ta_call_site *call_site = &invocation->hot.call_sites[ta_call_site_at(ip)];
                    uint8_t route = ta_bc_call_site_hit(&invocation->hot, call_site, &(ta_bc_site_query){ip, callee.bits, NULL})
                        ? call_site->route : ta_bc_native_route(invocation, ip, callee);
                    if (route == TA_CALL_HOOKED && supplied == 1u &&
                        ta_tag_kind(locals[regs[0]].bits) == TA_RECORD &&
                        ta_tag_kind(locals[regs[2]].bits) == TA_STRING &&
                        !(invocation->hot.managed.spill != NULL &&
                          invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below) &&
                        invocation->hot.value_count < TA_VALUE_DEPTH && ta_plain_regexp(invocation, locals[regs[0]])) {
                        ta_bc_binary_op op = {.left = locals[regs[0]], .right = locals[regs[2]]};
                        if (ta_bc_regexp_exec(invocation, &op, TA_REGEXP_EXEC_FOR_TEST)) {
                            locals[ip->dst] = ta_pack_value(TA_BOOLEAN, ta_tag_kind(op.result.bits) != TA_NULL);
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                    if (route == TA_CALL_INLINE) {
                        if (nid >= TA_NATIVE_STRING_CHAR_CODE_AT && nid <= TA_NATIVE_STRING_TO_WELL_FORMED && supplied <= 2u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_STRING) {
                            ta_binary64 undefined = ta_pack_value(TA_VOID, 0), out;
                            ta_method_call text = {nid, locals[regs[0]], supplied ? locals[regs[2]] : undefined,
                                                   supplied > 1u ? locals[regs[3]] : undefined};
                            if (ta_bc_text_method(invocation, &text, &out)) {
                                locals[ip->dst] = out;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_MATH_IMUL && supplied >= 2u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_NUMBER &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_NUMBER) {
                            uint32_t prod = ta_number_word(locals[regs[2]].number) * ta_number_word(locals[regs[3]].number);
                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)(int32_t)prod);
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                        if ((nid == TA_NATIVE_STATIC_MATH_MIN || nid == TA_NATIVE_STATIC_MATH_MAX) && supplied <= 4u) {
                            /* Of numbers only, whose ToNumber runs no guest code: NaN if any is, and -0
                             * below +0 (21.3.2.24, 21.3.2.25). */
                            bool min = nid == TA_NATIVE_STATIC_MATH_MIN, numbers = true;
                            double result = min ? __builtin_inf() : -__builtin_inf();
                            for (uint32_t k = 0; k < supplied && numbers; ++k) {
                                ta_binary64 value = locals[regs[2u + k]];
                                numbers = ta_tag_kind(value.bits) == TA_NUMBER;
                                double x = value.number;
                                if (x != x || result != result) result = x != x ? x : result;
                                else if (min ? (x < result || (x == result && __builtin_signbit(x))) :
                                               (x > result || (x == result && !__builtin_signbit(x)))) result = x;
                            }
                            if (numbers) {
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, result);
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_MATH_FLOOR && supplied >= 1u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_NUMBER) {
                            double x = locals[regs[2]].number;
                            if (x == 0.0) {
                                locals[ip->dst] = locals[regs[2]];
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                            if (x >= -2147483648.0 && x < 2147483648.0) {
                                int32_t iv = (int32_t)x;
                                locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)(x < (double)iv ? iv - 1 : iv));
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                        if (nid == TA_NATIVE_ASYNC_ITERATOR) {
                            locals[ip->dst] = locals[regs[0]];
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                        if (nid == TA_NATIVE_PROTO_ARRAY_JOIN && supplied <= 1u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_ARRAY &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below)) {
                            ta_bc_binary_op op = {
                                .left = locals[regs[0]],
                                .right = supplied == 1u ? locals[regs[2]] : ta_pack_value(TA_VOID, 0),
                            };
                            if (ta_bc_array_join(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_JSON_STRINGIFY && supplied == 1u &&
                            !invocation->hot.builtins_patched &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below)) {
                            ta_binary64 out = {0};
                            if (ta_bc_json_stringify(invocation, locals[regs[2]], &out)) {
                                locals[ip->dst] = out;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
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
                                    if (!array->sparse && !array->nonextensible && !array->length_read_only &&
                                        !array->has_own_accessors && array->length == array->count) {
                                        if (array->length < array->capacity) {
                                            array->values[array->length] = locals[regs[2]].bits;
                                            array->count = ++array->length;
                                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                            remaining -= cost;
                                            ++ip;
                                            TA_BC_NEXT;
                                        }
                                        if (ta_bc_array_push_grow(invocation, array, locals[regs[2]].bits)) {
                                            locals[ip->dst] = ta_pack_value(TA_NUMBER, (double)array->length);
                                            remaining -= cost;
                                            ++ip;
                                            TA_BC_NEXT;
                                        }
                                    }
                                }
                            }
                        }
                        if (nid == TA_NATIVE_STATIC_OBJECT_KEYS && supplied == 1u &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD) {
                            ta_binary64 out = {0};
                            if (ta_bc_object_keys(invocation, &(ta_bc_key_listing){locals[regs[2]], false}, &out)) {
                                locals[ip->dst] = out;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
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
                                TA_BC_NEXT;
                            }
                        }
                        /* A receiver (super.x's this) matters only to a getter, which ta_bc_reflect_get leaves to the native. */
                        if (nid == TA_NATIVE_STATIC_REFLECT_GET && (supplied == 2u || supplied == 3u) &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[3]].bits) == TA_STRING) {
                            ta_bc_binary_op op = {.left = locals[regs[2]], .right = locals[regs[3]]};
                            if (ta_bc_reflect_get(invocation, &op)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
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
                                TA_BC_NEXT;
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
                                TA_BC_NEXT;
                            }
                        }
                        if (nid == TA_NATIVE_PROTO_REGEXP_EXEC && supplied == 1u &&
                            ta_tag_kind(locals[regs[0]].bits) == TA_RECORD &&
                            ta_tag_kind(locals[regs[2]].bits) == TA_STRING &&
                            !(invocation->hot.managed.spill != NULL &&
                              invocation->hot.managed.capacity - invocation->hot.managed.used < invocation->session.collect_below) &&
                            invocation->hot.value_count < TA_VALUE_DEPTH) {
                            ta_bc_binary_op op = {.left = locals[regs[0]], .right = locals[regs[2]]};
                            /* The dispatcher running RegExp.prototype.test (its local 1 is the
                             * native it runs) reads only whether exec's result is null. */
                            const ta_tinyscript_module *running = invocation->session.module;
                            bool for_test = running->dispatch && frame->function == &running->functions[running->dispatch - 1u] &&
                                locals[1].bits == (ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_TEST);
                            if (ta_bc_regexp_exec(invocation, &op, for_test ? TA_REGEXP_EXEC_FOR_TEST : TA_REGEXP_EXEC_ARRAY)) {
                                locals[ip->dst] = op.result;
                                remaining -= cost;
                                ++ip;
                                TA_BC_NEXT;
                            }
                        }
                        /* Tests of a value's kind, and %IteratorPrototype%[@@iterator], which returns its
                         * receiver: answered here as ta_invoke_native answers them, a proxy left to it. */
                        ta_binary64 first = supplied ? locals[regs[2]] : ta_pack_value(TA_VOID, 0);
                        bool answered = true;
                        ta_binary64 answer = {0};
                        switch (nid) {
                            case TA_NATIVE_STATIC_ARRAY_ISARRAY:
                                answered = ta_proxy_object(invocation, first) == NULL;
                                answer = ta_pack_value(TA_BOOLEAN, ta_tag_kind(first.bits) == TA_ARRAY);
                                break;
                            case TA_NATIVE_STATIC_NUMBER_ISFINITE: case TA_NATIVE_STATIC_NUMBER_ISNAN:
                            case TA_NATIVE_STATIC_NUMBER_ISINTEGER: case TA_NATIVE_STATIC_NUMBER_ISSAFEINTEGER:
                                answer = ta_pack_value(TA_BOOLEAN, ta_number_predicate(first,
                                    nid == TA_NATIVE_STATIC_NUMBER_ISFINITE ? TA_NUMBER_ISFINITE : nid == TA_NATIVE_STATIC_NUMBER_ISNAN ? TA_NUMBER_ISNAN :
                                    nid == TA_NATIVE_STATIC_NUMBER_ISINTEGER ? TA_NUMBER_ISINTEGER : TA_NUMBER_ISSAFEINTEGER));
                                break;
                            case TA_NATIVE_PROTO_ITERATOR_ITERATOR: answer = locals[regs[0]]; break;
                            default: answered = false; break;
                        }
                        if (answered) {
                            locals[ip->dst] = answer;
                            remaining -= cost;
                            ++ip;
                            TA_BC_NEXT;
                        }
                    }
                }
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_dispatch_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; TA_BC_NEXT; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                return;
            }
            tail_call: {
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_tail_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; TA_BC_NEXT; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                return;
            }
            TA_BC_CASE(TA_BC_SCALAR):
            TA_BC_CASE(TA_BC_CALL_INDIRECT): {
                ta_bc_step step = {.frame = frame, .ip = ip, .remaining = remaining, .fuel = fuel};
                ta_bc_step_result res = ta_bc_rare_slow(invocation, &step);
                remaining = step.remaining;
                if (res == TA_BC_STEP_CONTINUE) { ++ip; TA_BC_NEXT; }
                if (res == TA_BC_STEP_RELOAD) goto reload_bc;
                run->spent = fuel - remaining;
                return;
            }
            TA_BC_CASE(TA_BC_THROW): {
                frame->position = (uint32_t)(ip - bc) + 1u;
                invocation->hot.value_count = frame->value_base;
                if (ip->b != 0) {
                    if (invocation->hot.value_count >= TA_VALUE_DEPTH) {
                        invocation->hot.status = TA_TINYSCRIPT_LIMIT;
                        run->spent = fuel - remaining;
                        return;
                    }
                    invocation->hot.values[invocation->hot.value_count++] = locals[ip->a];
                }
                uint64_t spent = fuel - remaining + cost;
                if (!ta_throw_tag(invocation, ip->aux)) {
                    run->spent = spent;
                    return;
                }
                remaining = fuel - spent;
                goto reload_bc;
            }
            TA_BC_CASE(TA_BC_TRAP):
                frame->position = (uint32_t)(ip - bc) + 1u;
                invocation->hot.value_count = frame->value_base;
                ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                run->spent = fuel - remaining + cost;
                return;
            default:
#if TA_BC_THREADED
            ta_bc_handler_invalid:
#endif
                /* The loader admits only the instructions above (ta_bc_validate_op). */
                __builtin_unreachable();
        }
    reload_bc:
        if (invocation->hot.status != TA_TINYSCRIPT_YIELD || invocation->session.frame_count == 0) {
            run->spent = fuel - remaining;
            return;
        }
        frame = ta_frame_top(invocation);
        fn = frame->function;
        if (fn->bc != NULL) {
            if (frame->position >= fn->bc_count) {
                run->spent = fuel - remaining;
                return;
            }
            bc = fn->bc;
            locals = frame->locals;
            ip = bc + frame->position;
            if (invocation->hot.value_count > frame->value_base) {
                ta_binary64 returned = invocation->hot.values[invocation->hot.value_count - 1u];
                invocation->hot.value_count = frame->value_base;
                if (frame->position > 0 && ta_bc_op_writes_dst(invocation->session.module, &bc[frame->position - 1u]))
                    locals[bc[frame->position - 1u].dst] = returned;
            }
            continue;
        }
        if (frame->position < fn->count && fn->instructions[frame->position].opcode == TA_OP_UNREACHABLE && remaining != 0) {
            /* A native driver's or a linked bridge's resume (driver.c, linked.c): it runs here, as the
             * stack machine's step would run it, and the frame it leaves at the top goes on here too. */
            const ta_instruction *resume = &fn->instructions[frame->position++];
            --remaining;
            if (!ta_unreachable(invocation, resume)) {
                uint64_t spent = fuel - remaining;
                if (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel)) {
                    run->spent = spent;
                    return;
                }
                remaining = fuel - spent;
            }
            goto reload_bc;
        }
        /* A function of an image without register code: the stack machine runs it. */
        run->spent = fuel - remaining;
        return;
    }
out_of_fuel:
    invocation->session.fuel_credit = (uint32_t)remaining;
    frame->position = (uint32_t)(ip - bc);
    run->spent = fuel;
}
#if TA_BC_THREADED
#pragma GCC diagnostic pop
#endif
#undef TA_BC_CASE
#undef TA_BC_NEXT
#undef TA_BC_THREADED

ta_tinyscript_status ta_executor_run(ta_tinyscript_executor *invocation, uint64_t fuel,
                                      ta_tinyscript_outcome *outcome)
{
    if (invocation == NULL || outcome == NULL) return TA_TINYSCRIPT_INVALID;
    uint64_t spent = 0;
    invocation->native.journal.fuel = fuel; /* Natives take as many steps as the run may (d-native-fuel). */
    if (__builtin_expect(ta_entry_word(&invocation->hot) != ta_yield_word(), 0)) {
        if (invocation->hot.status == TA_TINYSCRIPT_NOTIFY && !ta_notified(invocation)) goto finished;
        /* A module start waiting on async replies (ta_promise_settled) goes on with its job loop. */
        if (invocation->hot.status == TA_TINYSCRIPT_WAITING) invocation->hot.status = TA_TINYSCRIPT_YIELD;
        if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto finished;
        if (invocation->hot.pending_error == TA_ERROR_PAUSED) {
            spent = ta_resume_paused(invocation, fuel);
            if (invocation->hot.status != TA_TINYSCRIPT_YIELD) goto finished;
        }
    }
    /* Every function runs on register code. A frame without it is a native driver's or a linked
     * bridge's (driver.c, linked.c) at its resume; any other belongs to an image the register machine
     * cannot run (one made by hand, or damaged). */
    while (spent < fuel) {
        ta_frame *frame = ta_frame_top(invocation);
        const ta_prepared_function *fn = frame->function;
        if (fn->bc != NULL && frame->position < fn->bc_count) {
            ta_bc_run run = {.spent = spent, .fuel = fuel};
            ta_run_bc(invocation, &run);
            spent = run.spent;
        } else if (frame->position < fn->count && fn->instructions[frame->position].opcode == TA_OP_UNREACHABLE) {
            ++spent;
            if (!ta_unreachable(invocation, &fn->instructions[frame->position++]) &&
                (!invocation->hot.pending_error || !ta_dispatch_error(invocation, &spent, fuel))) break;
        } else {
            ta_unsupported(invocation, "a function without register code: the image has no tinyscript.bc for it");
            break;
        }
        if (invocation->hot.status != TA_TINYSCRIPT_YIELD) break;
    }
finished:
    *outcome = invocation->session.effect;
    if (invocation->hot.status == TA_TINYSCRIPT_DONE && ta_wasm_type(invocation->session.result_type) != invocation->session.result_type)
        outcome->number = 0; /* The managed reference stays private to this invocation. */
    outcome->instructions = spent;
    return (ta_tinyscript_status)invocation->hot.status;
}
