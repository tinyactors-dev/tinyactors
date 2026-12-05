/* Lowering of functions and closures: closure creation, factory seeds, workers, intrinsic kernels,
 * generic entries and frames. */
#include "compiler-internal.h"

bool ta_emit_closure(ta_reader *reader, ta_body *body, uint32_t id)
{
    ta_program *program = body->program;
    ta_lexical *fn = program->closures[id - 1];
    uint32_t slots[TA_MAX_LOCALS], count = 0;
    ta_capture captures[TA_MAX_LOCALS];
    for (uint32_t i = 0; i < body->binding_count; ++i) {
        const ta_binding *b = &body->bindings[i];
        if (!b->cell || ta_local(body, b->name) != b || !ta_lexical_uses(program, fn, b->name)) continue;
        slots[count] = b->slot;
        captures[count++] = (ta_capture){.name = b->name, .shape = b->shape, .host_layout = b->host_layout, .writable = b->writable};
    }
    if (count && !fn->captures) {
        /* Capture layouts survive speculative emission rollback. The inventory
         * reserved storage for each lexical site before emitting any bodies. */
        return ta_error(reader, "missing closure layout");
    }
    if (count) ta_copy(fn->captures, captures, count * sizeof captures[0]);
    fn->capture_count = count;
    uint32_t definition = program->definitions + id - 1;
    if (!ta_address_definition(program, definition)) return ta_error(reader, "closure exceeds compilation workspace");
    ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + definition);
    /* A method using super reserves one private cell for its home object.
     * Its defining literal supplies that cell after the owner exists. */
    ta_integer(&body->writer, count + (fn->home ? 1u : 0u));
    ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_NEW);
    for (uint32_t i = 0; i < count; ++i) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[i]);
        ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CAPTURE);
    }
    if (fn->home) {
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, TA_UNBOUND_HOME);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CAPTURE);
    }
    reader->position = fn->after;
    return true;
}

/* Recognize factories which only bind scalar inputs and return one closure.
 * Resolve each capture to its original argument or constant. Other factory
 * bodies keep their ordinary allocation, control flow and escape semantics. */
static ta_lexical *ta_factory_seeds(const ta_program *p, const ta_function *fn, ta_capture_seed *seeds)
{
    if (fn->result_type != TA_FUNCTION || !p->closure_count || !ta_plain_parameters(fn)) return NULL;
    const ta_token *tokens = p->sources[fn->source]->tokens;
    ta_bytes names[TA_MAX_LOCALS];
    ta_capture_seed bindings[TA_MAX_LOCALS];
    uint32_t count = fn->parameter_count;
    for (uint32_t i = 0; i < count; ++i) {
        if (fn->parameter_types[i] != TA_NUMBER) return NULL;
        names[i] = fn->parameters[i];
        bindings[i] = (ta_capture_seed){.argument = i};
    }
    uint32_t at = fn->body;
    while (at + 4 < fn->end && (ta_is(tokens[at], "let") || ta_is(tokens[at], "const"))) {
        if (count == TA_MAX_LOCALS || !ta_is(tokens[at + 2], "=") || !ta_is(tokens[at + 4], ";")) return NULL;
        ta_token value = tokens[at + 3];
        ta_capture_seed seed = {.argument = UINT32_MAX};
        if (value.kind == TA_LITERAL_NUMBER) {
            if (!ta_parse_number(value.text, TA_NUMBER_SOURCE, &seed.number)) return NULL;
        } else {
            uint32_t j = 0;
            while (j < count && !ta_equal(names[j], value.text)) ++j;
            if (j == count) return NULL;
            seed = bindings[j];
        }
        names[count] = tokens[at + 1].text;
        bindings[count++] = seed;
        at += 5;
    }
    if (at + 1 >= fn->end || !ta_is(tokens[at], "return") || !tokens[at + 1].closure) return NULL;
    ta_lexical *site = p->closures[tokens[at + 1].closure - 1];
    if (!ta_plain_parameters(&site->source)) return NULL;
    if (!site->arrow || !site->capture_count || site->capture_count + site->source.parameter_count > TA_MAX_PARAMETERS ||
        (site->after != fn->end && (site->after + 1 != fn->end || !ta_is(tokens[site->after], ";")))) return NULL;
    for (uint32_t i = 0; i < site->capture_count; ++i) {
        uint32_t j = 0;
        while (j < count && !ta_equal(names[j], site->captures[i].name)) ++j;
        if (j == count) return NULL;
        seeds[i] = bindings[j];
    }
    return site;
}

/* Lower the candidate with the existing numeric compiler, in isolation.
 * Keep it only if emission proves that every instruction is scalar and local.
 * Generic code remains available for escaped, mixed-type or suspended calls. */
void ta_prepare_worker(ta_compilation *compilation, ta_program *p, uint32_t factory)
{
    ta_private_worker worker = {0};
    ta_lexical *site = ta_factory_seeds(p, &p->functions[factory], worker.seeds);
    if (!site) return;
    ta_function *fn = &worker.code;
    const ta_function *source = &site->source;
    worker.arguments = source->parameter_count;
    worker.captures = site->capture_count;
    fn->source = source->source;
    fn->body = source->body;
    fn->end = source->end;
    fn->parameter_count = worker.arguments + worker.captures;
    fn->infer_result = true;
    fn->result_type = TA_VOID;
    for (uint32_t i = 0; i < fn->parameter_count; ++i) {
        fn->parameter_types[i] = TA_NUMBER;
        fn->parameters[i] = i < worker.arguments ? source->parameters[i] : site->captures[i - worker.arguments].name;
    }
    const ta_tokens *tokens = p->sources[fn->source];
    /* Each child closure, nonlocal call or this-reference needs its original
     * lexical environment. Keep those on the general implementation. */
    for (uint32_t i = fn->body; i < fn->end; ++i) {
        ta_token t = tokens->tokens[i];
        if (t.closure || ta_is(t, "this") || (t.kind == TA_WORD && i + 1 < fn->end &&
            ta_is(tokens->tokens[i + 1], "(") && ta_callable(p, fn->source, t.text) != UINT32_MAX)) return;
    }
    ta_compilation trial = *compilation;
    ta_tinyscript_diagnostic diagnostic = {0};
    trial.diagnostic = &diagnostic;
    ta_reader reader = {&trial, tokens, fn->source, fn->body};
    ta_body body = {.function = fn, .owner = UINT32_MAX, .program = p, .private_disabled = true, .writer = {&p->code, false}};
    ta_emission_mark mark = ta_mark_emission(&body);
    bool ok;
    if (site->expression) {
        ta_tokens limited = *tokens;
        limited.count = fn->end;
        reader.source = &limited;
        fn->result_type = ta_compile_expression(&reader, &body);
        ok = reader.position == fn->end;
        ta_write_byte(&body.writer, TA_OP_RETURN);
        ta_write_byte(&body.writer, TA_OP_UNREACHABLE);
        ta_write_byte(&body.writer, TA_OP_END);
    } else ok = ta_compile_body(&reader, &body);
    fn->code = (ta_bytes){p->code.data + mark.code_length, p->code.length - mark.code_length};
    ok = ok && !body.writer.failed && trial.status == TA_TINYSCRIPT_OK &&
        (fn->result_type == TA_NUMBER || fn->result_type == TA_BOOLEAN) && ta_inline_branch_body(fn, 0);
    uint32_t locals = fn->local_count;
    ta_restore_emission(&body, &mark);
    if (!ok) return;
    fn->local_count = locals;
    ta_private_worker *saved = ta_allocate(p->scratch, sizeof *saved + fn->code.length, _Alignof(ta_private_worker));
    if (!saved) return;
    *saved = worker;
    uint8_t *bytes = (uint8_t *)(saved + 1);
    ta_copy(bytes, fn->code.data, fn->code.length);
    saved->code.code.data = bytes;
    p->workers[factory] = saved;
}

/* Keep the ordinary, writable-realm implementation as the fallback. A
 * numeric body which cannot call into guest or host code can check all its
 * intrinsic callees at entry and keep loop locals in scalar WASM registers.
 * The realm rejects host mutation during a running or fuel-paused call. */
void ta_version_intrinsic_kernel(ta_reader *reader, ta_body *generic, size_t start)
{
    const ta_function *fn = generic->function;
    if (fn->generator || fn->script || generic->lexical || fn->arguments_main || !generic->saw_return) return;
    for (uint32_t i = 0; i < fn->parameter_count; ++i)
        if (fn->parameter_types[i] != TA_NUMBER && fn->parameter_types[i] != TA_BOOLEAN) return;
    enum { methods = sizeof ta_math_methods / sizeof ta_math_methods[0] };
    const ta_token *names[methods] = {0}, *conversions[TA_CTOR_COUNT] = {0};
    bool found = false;
    for (uint32_t i = fn->body; i + 1 < fn->end; ++i) {
        const ta_token *t = &reader->source->tokens[i];
        if (t->closure) return;
        if (ta_is(t[1], "(")) {
            unsigned slot = ta_is(t[0], "Boolean") ? TA_CTOR_BOOLEAN : ta_is(t[0], "Number") ? TA_CTOR_NUMBER :
                ta_is(t[0], "BigInt") ? TA_CTOR_BIGINT : ta_is(t[0], "String") ? TA_CTOR_STRING : 0;
            if (slot) { conversions[slot] = t; found = true; }
        }
        if (i + 3 >= fn->end) continue;
        if (!ta_is(t[0], "Math") || !ta_is(t[1], ".") || !ta_is(t[3], "(")) continue;
        unsigned index = ta_math_method(t[2]);
        if (index < methods && ta_math_methods[index].kind != TA_MATH_HOST) {
            found = true;
            names[index] = &t[2];
        }
    }
    if (!found) return;

    ta_function accelerated = *fn;
    accelerated.infer_result = false;
    ta_program *p = generic->program;
    ta_compilation trial = *reader->compilation;
    ta_tinyscript_diagnostic diagnostic = {0};
    trial.diagnostic = &diagnostic;
    ta_reader at = {&trial, reader->source, fn->source, fn->body};
    ta_body fast = {.function = &accelerated, .owner = generic->owner, .program = p,
        .private_disabled = generic->private_disabled, .writer = {&p->code, false}};
    ta_emission_mark mark = ta_mark_emission(&fast);
    bool had_exception = p->exception_tag, first = true;
    for (unsigned i = 0; i < methods + TA_CTOR_COUNT; ++i) {
        const ta_token *name = i < methods ? names[i] : conversions[i - methods];
        if (!name) continue;
        uint32_t offset;
        if (!ta_intern_string(&at, &fast, *name, &offset, NULL)) goto discard;
        ta_integer(&fast.writer, offset);
        ta_call_intrinsic(&fast, i < methods ? TA_INTRINSIC_MATH_ORIGINAL : TA_INTRINSIC_CONSTRUCTOR_ORIGINAL);
        if (!first) ta_write_byte(&fast.writer, TA_OP_I32_AND);
        first = false;
    }
    ta_empty_block(&fast.writer, TA_OP_IF);
    fast.original_intrinsics = true;
    if (!ta_compile_body(&at, &fast) || fast.effectful || p->calls != mark.calls || fast.writer.failed ||
        p->code.data[p->code.length - 2] != TA_OP_UNREACHABLE) goto discard;

    /* The fast body's final END closes the guard. Move that whole prefix
     * ahead of the generic body and relocate its existing direct calls. */
    size_t width = p->code.length - mark.code_length;
    size_t scratch = p->scratch->used;
    uint8_t *prefix = ta_allocate(p->scratch, width, 1);
    if (!prefix) goto discard;
    ta_copy(prefix, p->code.data + mark.code_length, width);
    for (size_t i = mark.code_length; i > start; --i) p->code.data[i - 1 + width] = p->code.data[i - 1];
    ta_copy(p->code.data + start, prefix, width);
    p->scratch->used = scratch;
    for (ta_call_site *site = p->calls; site && site->operand >= p->code.data + start; site = site->previous)
        site->operand += width;
    /* The fast body's position sites go: its numeric code throws nothing a position helps with. */
    p->positions = mark.positions;
    for (ta_position_site *site = p->positions; site && site->at >= p->code.data + start; site = site->previous)
        site->at += width;
    ta_copy(generic->function->local_types, accelerated.local_types, sizeof accelerated.local_types);
    generic->function->local_count = accelerated.local_count;
    return;
discard:
    ta_restore_emission(&fast, &mark);
    p->exception_tag = had_exception;
}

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
bool ta_describe_callable(ta_reader *reader, ta_body *body, const ta_function *source, ta_function *entry)
{
    entry->callable_kind = source->async_generator ? TA_JS_ASYNC_GENERATOR : source->async ? TA_JS_ASYNC : source->generator ? TA_JS_GENERATOR : source->callable_kind ? source->callable_kind : TA_JS_CONSTRUCTOR;
    entry->source_arity = (uint8_t)ta_parameter_length(source);
    entry->text_start = source->text_start;
    entry->text_end = source->text_end;
    ta_token name = {.kind = TA_WORD, .text = source->name};
    if (!name.text.length && source->inferred_name && source->inferred_name != UINT32_MAX)
        name = body->program->sources[source->source]->tokens[source->inferred_name - 1];
    return ta_intern_string(reader, body, name, &entry->name_offset, NULL);
}

uint32_t ta_frame_local(ta_function *fn, uint8_t type)
{
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (slot >= TA_MAX_LOCALS) return UINT32_MAX;
    fn->local_types[fn->local_count++] = type;
    return slot;
}

uint32_t ta_temporary_local(ta_body *body, uint8_t type)
{
    return ta_temporary_run(body, &type, 1);
}

uint32_t ta_temporary_run(ta_body *body, const uint8_t *types, uint32_t count)
{
    ta_function *fn = body->function;
    uint32_t first = fn->parameter_count, top = fn->parameter_count + fn->local_count, taken = 0;
    /* The first run of free slots of these types; else the rest of the run at the frame's end. */
    for (; first < top; ++first) {
        for (taken = 0; taken < count && first + taken < top; ++taken)
            if (!body->free_locals[first + taken] || fn->local_types[first + taken - fn->parameter_count] != types[taken]) break;
        if (taken == count || first + taken == top) break;
    }
    if (first + count > TA_MAX_LOCALS) return UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t slot = first + i;
        if (i < taken) body->free_locals[slot] = false;
        else if (ta_frame_local(fn, types[i]) != slot) return UINT32_MAX;
        body->live_temporaries[body->live_temporary_count++] = (uint16_t)slot;
    }
    return first;
}

void ta_release_temporaries(ta_body *body, uint32_t count)
{
    uint32_t top = body->function->parameter_count + body->function->local_count;
    while (body->live_temporary_count > count) {
        uint16_t slot = body->live_temporaries[--body->live_temporary_count];
        if (slot < top) body->free_locals[slot] = true;
    }
}

void ta_keep_local(ta_body *body, uint32_t slot)
{
    for (uint32_t i = 0; i < body->live_temporary_count; ++i)
        if (body->live_temporaries[i] == slot) body->live_temporaries[i] = UINT16_MAX;
}
