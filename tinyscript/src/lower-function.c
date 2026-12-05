/* Lowering of functions and closures: closure creation, factory seeds, workers, intrinsic kernels,
 * generic entries and frames. */
#include "compiler-internal.h"

/* Generic entries share a WASM signature. Arguments live in the WASM frame,
 * so selecting a callback at runtime requires no heap argument array. */
ta_function *ta_generic_entry(ta_program *program, uint32_t parameters)
{
    if (!ta_reserve_functions(program, program->function_count + 1)) return NULL;
    ta_function *fn = &program->functions[program->function_count++];
    fn->parameter_count = parameters;
    for (uint32_t i = 0; i + 1 < parameters; ++i) fn->parameter_types[i] = TA_DYNAMIC;
    fn->parameter_types[parameters - 1] = TA_BOOLEAN; /* WASM i32 argc */
    fn->result_type = TA_DYNAMIC;
    return fn;
}

/* Preserve observable source facts after compiling the generic frame, whose
 * WASM signature includes the receiver, callee and actual argument count. */
bool ta_describe_callable(ta_emitter at, const ta_function *source, ta_function *entry)
{
    ta_reader *reader = at.reader;
    ta_body *body = at.body;
    entry->callable_kind = source->async_generator ? TA_JS_ASYNC_GENERATOR : source->async ? TA_JS_ASYNC : source->generator ? TA_JS_GENERATOR : source->callable_kind ? source->callable_kind : TA_JS_CONSTRUCTOR;
    entry->source_arity = (uint8_t)ta_parameter_length(source);
    entry->text_start = source->text_start;
    entry->text_end = source->text_end;
    ta_token name = {.kind = TA_WORD, .text = source->name};
    if (!name.text.length && source->inferred_name && source->inferred_name != UINT32_MAX)
        name = body->program->sources[source->source]->tokens[source->inferred_name - 1];
    return ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = name}, &entry->name_offset);
}

uint32_t ta_frame_local(ta_function *fn, uint8_t type)
{
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (slot >= TA_MAX_LOCALS) return UINT32_MAX;
    fn->local_types[fn->local_count++] = type;
    return slot;
}

void ta_release_temporaries(ta_body *body, uint32_t count)
{
    uint32_t top = body->function->parameter_count + body->function->local_count;
    while (body->live_temporary_count > count) {
        uint16_t slot = body->live_temporaries[--body->live_temporary_count];
        if (slot < top) body->free_locals[slot] = true;
    }
}

