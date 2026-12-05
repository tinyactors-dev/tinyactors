/* Lowering of declarations: initializer targets, private environments, cells, script preparation,
 * var hoisting, scopes and declarators. */
#include "compiler-internal.h"

/* Recover a small exact set from a checked initializer: a declaration
 * reference, an immutable alias, or a conditional with two named arms. */
static ta_targets ta_initializer_targets(const ta_reader *reader, ta_body *body, uint32_t start)
{
    uint32_t end = reader->position;
    const ta_token *tokens = reader->source->tokens;
    if (end == start + 1) {
        ta_binding *local = ta_local(body, tokens[start].text);
        if (local) return local->targets;
    } else {
        if (end < start + 5 || !ta_is(tokens[end - 4], "?") || !ta_is(tokens[end - 2], ":"))
            return (ta_targets){0};
        for (uint32_t i = start; i < end - 4; ++i)
            if (ta_is(tokens[i], "?")) return (ta_targets){0};
        start = end - 3;
    }
    uint32_t first = ta_callable(body->program, reader->source_index, tokens[start].text);
    uint32_t second = ta_callable(body->program, reader->source_index, tokens[end - 1].text);
    if (first == UINT32_MAX || second == UINT32_MAX || ta_local(body, tokens[start].text) ||
        ta_local(body, tokens[end - 1].text)) return (ta_targets){0};
    const ta_function *a = &body->program->functions[first], *b = &body->program->functions[second];
    if (!a->code.data || !b->code.data || a->result_type != b->result_type ||
        !ta_equal((ta_bytes){a->parameter_types, a->parameter_count}, (ta_bytes){b->parameter_types, b->parameter_count}))
        return (ta_targets){0};
    return (ta_targets){(uint16_t)(first + 1), (uint16_t)(second + 1)};
}

/* Eliminate a factory call only when the initializer is exactly that direct
 * call and every reference to the result is in callee position. Checking the
 * actual argument representations at each use can still reject the plan. */
static bool ta_private_environment(ta_reader *reader, ta_body *body, uint32_t start, ta_bytes name)
{
    ta_program *p = body->program;
    ta_function *caller = body->function;
    if (body->private_disabled || body->generic_source || caller->generator) return false;
    const ta_token *tokens = reader->source->tokens;
    uint32_t end = reader->position;
    if (end < start + 3 || !ta_is(tokens[start + 1], "(") || !ta_is(tokens[end - 1], ")") ||
        ta_local(body, tokens[start].text)) return false;
    uint32_t id = ta_callable(p, reader->source_index, tokens[start].text);
    if (id == UINT32_MAX || !p->workers[id]) return false;
    uint32_t nesting = 0;
    for (uint32_t i = start + 1; i < end; ++i) {
        if (ta_is(tokens[i], "(")) ++nesting;
        if (ta_is(tokens[i], ")") && --nesting == 0 && i + 1 != end) return false;
    }
    for (uint32_t i = end; i < caller->end; ++i)
        if (ta_equal(tokens[i].text, name) && (i + 1 >= caller->end || !ta_is(tokens[i + 1], "("))) return false;
    ta_call_site *site = p->calls;
    const ta_private_worker *worker = p->workers[id];
    uint32_t argc = p->functions[id].parameter_count;
    uint32_t first = caller->parameter_count + caller->local_count;
    if (!site || site->function != id || site->operand + 2 != p->code.data + p->code.length ||
        argc + worker->captures > TA_MAX_LOCALS - first || body->binding_count >= TA_MAX_LOCALS) return false;
    /* All argument evaluation remains in the output, including side effects. */
    p->code.length -= 3;
    p->calls = site->previous;
    for (uint32_t i = 0; i < argc; ++i) caller->local_types[caller->local_count++] = TA_NUMBER;
    for (uint32_t i = argc; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, first + i - 1);
    uint32_t homes = first + argc;
    for (uint32_t i = 0; i < worker->captures; ++i) {
        ta_capture_seed seed = worker->seeds[i];
        if (seed.argument == UINT32_MAX) ta_number_constant(&body->writer, seed.number);
        else ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, first + seed.argument);
        caller->local_types[caller->local_count++] = TA_NUMBER;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, homes + i);
    }
    body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = homes, .type = TA_FUNCTION,
        .worker = (uint16_t)(id + 1)};
    return true;
}

bool ta_cell_if_captured(ta_reader *reader, ta_body *body, ta_binding *binding)
{
    if (binding->cell || !ta_captured(body, binding->name)) return true;
    if (binding->type != TA_VOID) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, binding->slot);
    ta_box_value(body, binding->type);
    ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
    return ta_store_cell_local(reader, body, binding);
}

bool ta_store_cell_local(ta_reader *reader, ta_body *body, ta_binding *binding)
{
    ta_function *fn = body->function;
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (slot >= TA_MAX_LOCALS) return ta_error(reader, "capture exceeds local limit");
    fn->local_types[fn->local_count++] = TA_BOOLEAN; /* Private i32 handle. */
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    binding->cell = true;
    binding->type = TA_DYNAMIC;
    binding->slot = slot;
    return true;
}

/* Inspect declarations in the script's variable environment. A nested block
 * contributes var declarations. Only direct children contribute lexicals and
 * functions. Validate every name before the first declaration becomes visible. */
bool ta_prepare_script(ta_reader *r, ta_body *body)
{
    uint32_t first = body->binding_count, depth = 0, pattern_close = 0;
    uint8_t modes[TA_MAX_LOCALS];
    ta_reader end = *r;
    end.position = body->function->end;
    if (!ta_private_names_valid(&end, r->position)) return false;
    for (uint32_t i = r->position; i < body->function->end; ++i) {
        ta_token name = r->source->tokens[i];
        uint32_t mode = 0;
        /* A Script's StatementList holds no ImportDeclaration or ExportDeclaration (16.1). */
        bool member = i > r->position && (ta_is(r->source->tokens[i - 1], ".") || ta_is(r->source->tokens[i - 1], "?."));
        ta_token next = i + 1 < body->function->end ? r->source->tokens[i + 1] : (ta_token){0};
        if (!depth && !member && (ta_is(name, "export") ||
            (ta_is(name, "import") && !ta_is(next, "(") && !ta_is(next, ".")))) {
            ta_reader at = *r;
            at.position = i;
            return ta_early_error(&at, "import and export declarations belong to modules");
        }
        if (!depth && name.lexical && ta_pattern_head(name)) pattern_close = ta_pattern_close(r->source, i);
        if (name.closure) {
            ta_lexical *fn = body->program->closures[name.closure - 1];
            if (!depth && fn->declaration) {
                mode = TA_ENV_CHECK_FUNCTION;
                name = (ta_token){.kind = TA_WORD, .text = fn->source.name};
            }
            i = fn->after - 1;
        } else if (name.function_var && !ta_pattern_head(name)) mode = TA_ENV_CHECK_VAR;
        else if ((!depth || i < pattern_close) && name.lexical && !ta_pattern_head(name))
            mode = name.lexical == TA_LEXICAL_LET ? TA_ENV_CHECK_LET : TA_ENV_CHECK_CONST;
        else if (ta_is(name, "(") || ta_is(name, "[") || ta_is(name, "{")) ++depth;
        else if (ta_is(name, ")") || ta_is(name, "]") || ta_is(name, "}")) --depth;
        if (!mode) continue;
        /* Strict code binds neither eval nor arguments, nor a reserved word (13.1.1). */
        ta_reader at = *r;
        at.position = i;
        ta_bytes checked;
        if (mode != TA_ENV_CHECK_FUNCTION && !ta_identifier(&at, &checked)) return false;
        if (ta_equal(name.text, ta_text("eval")) || ta_equal(name.text, ta_text("arguments")))
            return ta_early_error(&at, "eval and arguments cannot be bound in strict code");
        /* These built-ins currently compile directly to instructions. Until
         * they have realm objects, a different script cannot observe a
         * replacement for the same name through normal lookup. */
        if (ta_is(name, "console") || (ta_global_type(name) >= 0 && !ta_is(name, "globalThis") &&
            !ta_is(name, "undefined") && !ta_is(name, "Infinity") && !ta_is(name, "NaN")))
            return ta_error(r, "script binding shadows a builtin without a first-class realm object");
        ta_binding session;
        if (ta_session_binding(r, name.text, &session)) {
            if (mode != TA_ENV_CHECK_VAR) return ta_error(r, "declaration of a session variable");
            continue; /* var declares nothing: the session's slot is the binding. */
        }
        ta_binding *b = ta_local(body, name.text);
        if (b) {
            uint32_t slot = (uint32_t)(b - body->bindings);
            if (slot < first || mode >= TA_ENV_CHECK_LET || modes[slot] >= TA_ENV_CHECK_LET)
                return ta_early_error(r, "duplicate script lexical declaration");
            if (mode == TA_ENV_CHECK_FUNCTION) modes[slot] = (uint8_t)mode;
            continue;
        }
        if (body->binding_count == TA_MAX_LOCALS) return ta_error(r, "too many script bindings");
        uint32_t key;
        if (!ta_intern_string(r, body, name, &key, NULL)) return false;
        modes[body->binding_count] = (uint8_t)mode;
        b = &body->bindings[body->binding_count++];
        *b = (ta_binding){.name = name.text, .slot = key, .global = true, .writable = true,
            .type = TA_DYNAMIC, .declaration = mode >= TA_ENV_CHECK_LET ? i + 1 : UINT32_MAX};
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_environment_op(body, body->bindings[i].slot, modes[i]);
        ta_write_byte(&body->writer, TA_OP_DROP);
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        uint32_t key = body->bindings[i].slot;
        ta_environment_op(body, key, (uint32_t)modes[i] + (TA_ENV_CREATE_VAR - TA_ENV_CHECK_VAR));
        ta_write_byte(&body->writer, TA_OP_DROP);
        if (modes[i] <= TA_ENV_CHECK_FUNCTION) {
            ta_integer(&body->writer, key);
            ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_DECLARE);
        }
    }
    return true;
}

/* Instantiate var once per call, even when its statement never runs.
 * Uncaptured names live in tagged WASM locals. Closures share one cell
 * across blocks, redeclarations and loop iterations. */
bool ta_hoist_vars(ta_reader *reader, ta_body *body, uint32_t parameter_base)
{
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    const ta_token *tokens = reader->source->tokens;
    for (uint32_t i = source->body; i < source->end; ++i) {
        ta_token name = tokens[i];
        if (name.closure) { i = body->program->closures[name.closure - 1]->after - 1; continue; }
        if (!name.function_var || ta_pattern_head(name)) continue;
        if (name.kind != TA_WORD || ta_is(name, "console"))
            return ta_error(reader, "unsupported var binding");
        ta_binding *b = ta_local(body, name.text);
        if (b && b->declaration == UINT32_MAX) continue;
        bool parameter = b && b >= body->bindings + parameter_base &&
                         b < body->bindings + parameter_base + source->parameter_count;
        if (parameter && (b->cell || b->type == TA_DYNAMIC)) {
            b->declaration = UINT32_MAX;
            continue;
        }
        if (parameter) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
            ta_box_value(body, b->type);
        } else {
            if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many function bindings");
            b = &body->bindings[body->binding_count++];
            *b = (ta_binding){.name = name.text, .writable = true};
            ta_box_value(body, TA_VOID);
        }
        b->declaration = UINT32_MAX;
        b->type = TA_DYNAMIC;
        if (ta_captured(body, name.text)) {
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
            if (!ta_store_cell_local(reader, body, b)) return false;
        } else {
            ta_function *fn = body->function;
            b->slot = fn->parameter_count + fn->local_count;
            if (b->slot >= TA_MAX_LOCALS) return ta_error(reader, "var exceeds local workspace");
            fn->local_types[fn->local_count++] = TA_DYNAMIC;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, b->slot);
        }
    }
    return true;
}

/* One-based: the function that runs the statements of every module's top level, the start or, with
 * a top-level await, the async body the start calls (d-tla-settle); 0 without modules. */
uint32_t ta_module_steps(const ta_program *program)
{
    return program->module_body ? program->module_body : program->start_function;
}

/* Whether the body runs the module steps. */
bool ta_module_start(const ta_body *body)
{
    const ta_program *program = body->program;
    return program->start_function && body->function == &program->functions[ta_module_steps(program) - 1];
}

/* The binding a var declaration of location->name assigns: the function's hoisted var, or in
 * a module's top-level statement the module's. NULL when the name is a
 * lexical binding there instead. */
ta_binding *ta_var_target(ta_reader *reader, ta_body *body, ta_binding *location)
{
    ta_bytes name = location->name;
    ta_binding *b = ta_local(body, name);
    if (!b && ta_module_start(body)) {
        const ta_module_binding *own = ta_own_binding(body->program, reader->source_index, name);
        if (own && own->hoisted) {
            b = ta_resolve_value(reader, body, name, location);
            if (b) b->declaration = UINT32_MAX;
        }
    }
    if (!b && body->function->script) b = ta_session_binding(reader, name, location);
    return b && b->declaration == UINT32_MAX ? b : NULL;
}

bool ta_var_statement(ta_reader *reader, ta_body *body)
{
    do {
        if (ta_pattern_head(ta_peek(reader))) {
            if (!ta_declare_pattern(reader, body, TA_PATTERN_VAR)) return false;
            continue;
        }
        ta_bytes name;
        if (!ta_identifier(reader, &name)) return false;
        ta_binding location = {.name = name};
        ta_binding *b = ta_var_target(reader, body, &location);
        if (!b) return ta_error(reader, "var conflicts with a lexical binding");
        (void)ta_annotation(reader, 0, NULL);
        if (ta_take(reader, "=")) {
            if (b->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
            uint8_t type = ta_compile_expression(reader, body);
            if (!type) return false;
            ta_box_value(body, type);
            ta_set_binding(body, b);
        }
    } while (ta_take(reader, ","));
    return ta_end_statement(reader);
}

/* Whether the block opening at open declares name with let, const or class at its own
 * level: a use of name inside it is that binding's, not an early use of an outer one. */
typedef struct { uint32_t open; ta_bytes name; } ta_block_name;

static bool ta_block_declares(const ta_body *body, const ta_tokens *source, ta_block_name block)
{
    uint32_t depth = 0;
    for (uint32_t i = block.open; i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (token.closure) { i = body->program->closures[token.closure - 1]->after - 1; continue; }
        if (depth == 1 && token.lexical && ta_equal(token.text, block.name)) return true;
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if ((ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) && --depth == 0) return false;
    }
    return false;
}

/* Instantiate the enclosing block before running its statements. Functions
 * can capture an uninitialized binding. Reading or writing it throws
 * ReferenceError until its declaration executes. Block entry runs anew on each iteration. */
bool ta_scope_bindings(ta_reader *reader, ta_body *body, bool switch_scope)
{
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    bool function_scope = reader->position == source->body;
    uint32_t first = body->binding_count, depth = 0, pattern_close = 0;
    for (uint32_t i = reader->position; i < reader->source->count && i < body->function->end; ++i) {
        ta_token token = reader->source->tokens[i];
        bool declaration = token.form == TA_FORM_DECLARATION && token.closure;
        if (!depth && token.lexical && ta_pattern_head(token)) pattern_close = ta_pattern_close(reader->source, i);
        else if ((!depth || i < pattern_close) && (declaration || token.lexical)) {
            ta_bytes name = declaration ? body->program->closures[token.closure - 1]->source.name :
                token.text;
            if (function_scope && body->function->script) {
                if (!declaration) continue;
                ta_binding *b = ta_local(body, name);
                ta_reader at = *reader;
                if (!b || !ta_emit_closure(&at, body, token.closure)) return false;
                ta_box_value(body, TA_FUNCTION);
                ta_set_binding(body, b);
                i = body->program->closures[token.closure - 1]->after - 1;
                continue;
            }
            if (!declaration && function_scope) {
                const ta_binding *local = ta_local(body, name);
                if (local && local->declaration == UINT32_MAX)
                    return ta_early_error(reader, "lexical declaration redeclares a var");
                for (uint32_t j = 0; j < source->parameter_count; ++j)
                    if (ta_equal(source->parameters[j], name)) return ta_early_error(reader, "lexical declaration redeclares a parameter");
            }
            bool early_use = false;
            for (uint32_t j = reader->position; j < i && !early_use; ++j) {
                ta_token earlier = reader->source->tokens[j];
                if (earlier.closure) j = body->program->closures[earlier.closure - 1]->after - 1;
                else if (ta_is(earlier, "{") && ta_block_declares(body, reader->source, (ta_block_name){j, name}))
                    j = ta_pattern_close(reader->source, j);
                else early_use = earlier.identifier && ta_equal(earlier.text, name);
            }
            if ((i && reader->source->tokens[i - 1].class_declaration) || switch_scope || declaration || early_use || ta_captured(body, name) || ta_local(body, name)) {
                if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
                for (uint32_t j = first; j < body->binding_count; ++j)
                    if (ta_equal(body->bindings[j].name, name)) return ta_early_error(reader, "duplicate lexical binding");
                ta_binding *b = &body->bindings[body->binding_count++];
                *b = (ta_binding){.name = name, .writable = declaration || token.lexical == TA_LEXICAL_LET, .declaration = i + 1};
                ta_write_byte(&body->writer, TA_OP_I64_CONST);
                ta_write_signed64(&body->writer, ta_tag_prefix(0));
                ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
                if (!ta_store_cell_local(reader, body, b)) return false;
            }
        }
        if (token.closure) { i = body->program->closures[token.closure - 1]->after - 1; continue; }
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        }
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_binding *b = &body->bindings[i];
        if (b->global) continue;
        ta_token head = reader->source->tokens[b->declaration - 1];
        if (head.form != TA_FORM_DECLARATION) continue;
        ta_reader at = *reader;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
        if (!ta_emit_closure(&at, body, head.closure)) return false;
        ta_box_value(body, TA_FUNCTION);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
        if (function_scope) {
            for (uint32_t j = 0; j < first; ++j)
                if (body->bindings[j].declaration == UINT32_MAX && ta_equal(b->name, body->bindings[j].name)) {
                    b->declaration = UINT32_MAX;
                    break;
                }
        }
    }
    return true;
}

bool ta_scope_cells(ta_reader *reader, ta_body *body)
{
    return ta_scope_bindings(reader, body, false);
}

static bool ta_declarator(ta_reader *reader, ta_body *body, bool writable)
{
    if (ta_pattern_head(ta_peek(reader)))
        return ta_declare_pattern(reader, body, writable ? TA_PATTERN_LET : TA_PATTERN_CONST);
    ta_bytes name;
    if (!ta_identifier(reader, &name)) return false;
    ta_binding *pending = ta_local(body, name);
    bool predeclared = pending && pending->declaration == reader->position;
    if ((pending && !predeclared) || ta_equal(name, ta_text("console")) ||
        (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
        return ta_error(reader, "shadowing is outside the initial profile");
    uint32_t declaration = reader->position; /* One-based binding identifier. */
    uint8_t expected = ta_annotation(reader, 0, NULL);
    const ta_token *shape = ta_declared_shape(reader, declaration, expected);
    bool inferred_local = writable && !expected;
    if (inferred_local && !body->original_intrinsics && reader->source->tokens[declaration - 1].widened) expected = TA_DYNAMIC;
    bool initialized = ta_take(reader, "=");
    if (!initialized && !writable) return ta_early_error(reader, "const requires an initializer");
    uint32_t start = reader->position;
    if (predeclared && !pending->global) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, pending->slot);
    uint8_t type = TA_VOID;
    if (initialized) {
        body->initializing = name;
        type = ta_compile_expression(reader, body);
        body->initializing = (ta_bytes){0};
        if (!type) return false;
        const ta_token *first = &reader->source->tokens[start];
        if (!shape && first->type_fact == TA_LITERAL_LAYOUT) {
            uint32_t tail = reader->position;
            while (tail > start + 1 && reader->source->tokens[tail - 1].kind == TA_ASSERTION) --tail;
            if (first->type_end == reader->source->tokens[tail - 1].source_end) shape = first;
        }
    }
    if (!initialized || (!expected && writable && type == TA_VOID)) expected = TA_DYNAMIC;
    if (predeclared) {
        pending->shape = shape;
        ta_box_value(body, type);
        if (pending->global) {
            ta_integer(&body->writer, pending->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_INITIALIZE_LEXICAL);
        } else ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
        return true;
    }
    if (ta_captured(body, name)) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many captured bindings");
        ta_binding *b = &body->bindings[body->binding_count++];
        *b = (ta_binding){.name = name, .writable = writable, .shape = shape};
        ta_box_value(body, type);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        return ta_store_cell_local(reader, body, b);
    }
    if (!writable && !expected && type == TA_FUNCTION && ta_private_environment(reader, body, start, name))
        return true;
    if (expected == TA_DYNAMIC) { ta_box_value(body, type); type = TA_DYNAMIC; }
    if (type != TA_DYNAMIC && type != TA_NUMBER && type != TA_BOOLEAN && type != TA_BIGINT && type != TA_NULL && type != TA_STRING && type != TA_SYMBOL && !ta_object_type(type))
        return ta_error(reader, "local must hold a Number, BigInt, boolean, string or null");
    if (expected != 0 && expected != type) return ta_error(reader, "local initializer type mismatch");
    ta_function *function = body->function;
    if (function->local_count >= TA_MAX_LOCALS - function->parameter_count)
        return ta_error(reader, "too many function locals");
    uint32_t slot = function->parameter_count + function->local_count;
    function->local_types[function->local_count++] = type;
    ta_targets targets = {0};
    if (!writable && type == TA_FUNCTION) targets = ta_initializer_targets(reader, body, start);
    if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
    body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = slot, .type = type, .writable = writable, .targets = targets, .shape = shape,
        .declaration = inferred_local ? declaration : 0};
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    return true;
}

bool ta_declare(ta_reader *reader, ta_body *body, bool writable)
{
    do {
        if (!ta_declarator(reader, body, writable)) return false;
    } while (ta_take(reader, ","));
    return ta_end_statement(reader);
}
