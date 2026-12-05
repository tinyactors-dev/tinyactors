/* Lowering of literals: strings, BigInts, regular-expression matchers, array and object literal
 * layouts and names. */
#include "compiler-internal.h"
#include "regexp.h"


/* A literal .test can bake each address into WASM. The protocol wrapper
 * accepts an image descriptor in a local and runs the same transition loop
 * for any compiled pattern. A real automaton has at least one column. */
static void ta_match_field(ta_writer *writer, const ta_regex_table *table, unsigned field)
{
    if (table->width) {
        uint32_t values[] = {table->classes, table->transitions, table->accepting, table->width, table->end_only};
        ta_integer(writer, values[field]);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, table->classes);
        ta_write_byte(writer, TA_OP_I32_LOAD);
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, (field + 2u) * 4u); /* source, flags, then five DFA fields */
    }
}

static void ta_match_accept(ta_writer *writer, const ta_regex_table *table, uint32_t state)
{
    ta_match_field(writer, table, 2);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
}

bool ta_emit_matcher(ta_reader *reader, ta_body *body, const ta_regex_table *table, bool cli)
{
    ta_function *function = body->function;
    uint32_t position = function->parameter_count + function->local_count;
    uint32_t state = position + 1, length = position + 2, string = position + 3;
    uint32_t unit = position + 4, best = position + 5;
    unsigned slots = cli ? 3u : (table->reverse ? 6u : 5u);
    if (position > TA_MAX_LOCALS - slots) return ta_error(reader, "regexp exceeds local workspace");
    for (unsigned i = 0; i < slots; ++i) function->local_types[function->local_count++] = TA_BOOLEAN;
    ta_writer *writer = &body->writer;
    if (cli) {
        ta_integer(writer, TA_INPUT_ADDRESS);
        ta_load(writer, TA_OP_I32_LOAD);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, string);
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_SET, length);
    if (table->reverse) {
        ta_integer(writer, UINT32_MAX);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, best);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, length);
    } else ta_integer(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    ta_integer(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state);
    ta_empty_block(writer, TA_OP_BLOCK);
    ta_empty_block(writer, TA_OP_LOOP);
    if (table->reverse) {
        /* Each acceptance is the start of a complete forward match. Retain
         * it and continue towards the beginning to find the leftmost start. */
        ta_match_accept(writer, table, state);
        if (table->end_only || !table->width) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
            ta_write_byte(writer, TA_OP_I32_EQZ);
            if (!table->width) {
                ta_match_field(writer, table, 4);
                ta_write_byte(writer, TA_OP_I32_EQZ);
                ta_write_byte(writer, TA_OP_I32_OR);
            }
            ta_write_byte(writer, TA_OP_I32_AND);
        }
        ta_empty_block(writer, TA_OP_IF);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, best);
        ta_write_byte(writer, TA_OP_END);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_index_instruction(writer, TA_OP_BR_IF, 1);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_integer(writer, 1);
        ta_write_byte(writer, TA_OP_I32_SUB);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    } else {
        if (!table->end_only) {
            ta_match_accept(writer, table, state);
            ta_index_instruction(writer, TA_OP_BR_IF, 1);
        }
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, length);
        ta_write_byte(writer, TA_OP_I32_GE_U);
        ta_index_instruction(writer, TA_OP_BR_IF, 1);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state);
    ta_match_field(writer, table, 3);
    ta_write_byte(writer, TA_OP_I32_MUL);
    if (cli) {
        ta_integer(writer, TA_INPUT_ADDRESS + 4);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_write_byte(writer, TA_OP_I32_ADD);
        ta_load(writer, TA_OP_I32_LOAD8_U);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, string);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_CODE_UNIT);
        /* Values above byte range share character class zero. */
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, unit);
        ta_integer(writer, 256);
        ta_write_byte(writer, TA_OP_I32_LT_U);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_BOOLEAN);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, unit);
        ta_write_byte(writer, TA_OP_ELSE);
        ta_integer(writer, 128);
        ta_write_byte(writer, TA_OP_END);
    }
    ta_match_field(writer, table, 0);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_match_field(writer, table, 1);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state);
    if (!table->reverse) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_integer(writer, 1);
        ta_write_byte(writer, TA_OP_I32_ADD);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    }
    ta_index_instruction(writer, TA_OP_BR, 0);
    ta_write_byte(writer, TA_OP_END);
    ta_write_byte(writer, TA_OP_END);
    if (table->reverse) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, best);
        ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
    } else ta_match_accept(writer, table, state);
    return !writer->failed;
}

bool ta_match_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_bytes literal = ta_peek(reader).text;
    bool fold = literal.length >= 3 && literal.data[literal.length - 1] == 'i';
    size_t suffix = fold ? 2u : 1u;
    if (literal.length <= suffix || literal.data[literal.length - suffix] != '/')
        return ta_error(reader, "unsupported regexp flags");
    ta_bytes pattern = {literal.data + 1, literal.length - 1 - suffix};
    ++reader->position;
    if (!ta_expect(reader, ".") || !ta_expect(reader, "test") || !ta_expect(reader, "(")) return false;
    ta_regex_table table;
    if (!ta_compile_regex((ta_regex_request){pattern, fold, false, 0}, &body->program->data, &table)) return ta_error(reader, "unsupported regexp pattern or automaton limit");
    body->program->export_memory = true;
    ta_reader look = *reader;
    if (body->function->arguments_main && ta_equal(ta_peek(&look).text, body->function->parameters[0])) {
        ++look.position;
        if (ta_take(&look, "[") && ta_take(&look, "0") && ta_take(&look, "]") && ta_take(&look, ")")) {
            *reader = look;
            body->program->input_memory = true;
            if (!ta_emit_matcher(reader, body, &table, true)) return false;
            expression->types[expression->depth++] = TA_BOOLEAN;
            expression->wants_operand = false;
            return true;
        }
    }
    ta_regex_table *saved = ta_allocate(body->program->scratch, sizeof *saved, _Alignof(ta_regex_table));
    if (!saved) return ta_error(reader, "regexp exceeds compiler workspace");
    *saved = table;
    expression->operators[expression->count++] = (ta_operator){.kind = TA_REGEX_CALL, .base = expression->depth, .matcher = saved};
    return true;
}

bool ta_emit_bigint(ta_reader *reader, ta_body *body, ta_bytes literal)
{
    ta_arena *arena = &reader->compilation->arena;
    size_t mark = arena->used;
    ta_bigint *value = ta_bigint_literal(arena, literal);
    ta_buffer *data = &body->program->data;
    ta_buffer encoded = {data->data + data->length, data->capacity - data->length, 0};
    bool good = value != NULL && ta_bigint_encode(value, &encoded, TA_BIGINT_MAGNITUDE);
    arena->used = mark;
    if (!good) return ta_error(reader, "invalid BigInt literal or BigInt workspace exhausted");
    body->program->export_memory = true;
    ta_integer(&body->writer, (uint32_t)data->length);
    ta_integer(&body->writer, (uint32_t)encoded.length);
    ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_LITERAL);
    data->length += encoded.length;
    return true;
}

/* An image owns its literals. Reading length or choosing a literal through
 * a branch needs no invocation heap allocation or host call. */
bool ta_intern_string(ta_reader *reader, ta_body *body, ta_token literal, uint32_t *offset, ta_bytes *decoded_units)
{
    ta_buffer *data = &body->program->data;
    size_t start = data->length;
    if (data->capacity - start < 4) return ta_error(reader, "literal data workspace exhausted");
    data->length += 4;
    bool decoded = literal.kind == TA_LITERAL_REGEX ?
        true : literal.kind == TA_WORD ? ta_identifier_string(literal.text, data) :
        literal.kind == TA_TEMPLATE_CHUNK ? ta_template_decode(literal.text, data) : ta_string_decode(literal.text, data);
    if (literal.kind == TA_LITERAL_REGEX) {
        ta_buffer raw = {data->data + data->length, data->capacity - data->length, 0};
        decoded = ta_tinyscript_decode_utf8(literal.text, &raw) == TA_TINYSCRIPT_OK;
        data->length += raw.length;
    }
    if (!decoded) return ta_error(reader, "invalid string or literal data workspace exhausted");
    uint32_t units = (uint32_t)((data->length - start - 4) / 2);
    for (unsigned index = 0; index < 4; ++index)
        data->data[start + index] = (uint8_t)(units >> (8 * index));
    body->program->export_memory = true;
    ta_bytes entry = {data->data + start, data->length - start};
    uint32_t hash = 2166136261u;
    for (size_t i = 4; i < entry.length; ++i) hash = (hash ^ entry.data[i]) * 16777619u;
    uint32_t *slot = &body->program->literal_offsets[hash % 256];
    if (*slot && entry.length <= start - (*slot - 1) &&
        ta_equal(entry, (ta_bytes){data->data + (*slot - 1), entry.length})) {
        data->length = start;
        start = *slot - 1;
    } else {
        *slot = (uint32_t)start + 1;
    }
    if (decoded_units) *decoded_units = (ta_bytes){data->data + start + 4, entry.length - 4};
    *offset = (uint32_t)start + body->program->literal_base;
    return true;
}

bool ta_regex_literal(ta_bytes literal, ta_regex_request *request)
{
    size_t slash = literal.length;
    while (slash > 1 && literal.data[slash - 1] != '/') --slash;
    if (slash < 2) return false;
    ta_bytes flags = {literal.data + slash, literal.length - slash};
    uint8_t units[2 * TA_REGEXP_FLAG_COUNT];
    if (flags.length > TA_REGEXP_FLAG_COUNT) return false;
    for (size_t index = 0; index < flags.length; ++index) {
        units[2 * index] = flags.data[index];
        units[2 * index + 1] = 0;
    }
    uint32_t set;
    if (!ta_regexp_parse_flags((ta_bytes){units, 2 * flags.length}, &set)) return false;
    *request = (ta_regex_request){{literal.data + 1, slash - 2}, (set & TA_REGEXP_IGNORE_CASE) != 0, true, set};
    return true;
}

ta_compiled_pattern *ta_pattern_at(const ta_program *program, ta_regex_request request)
{
    for (ta_compiled_pattern *p = program->patterns; p; p = p->next)
        if (p->flags == request.flags && ta_equal(p->source, request.pattern)) return p;
    return NULL;
}

typedef struct {
    ta_regexp_source source;
    ta_bytes program;
    const char *error;
} ta_pattern_build;

/* Compile a pattern for the backtracking VM at the top of the compilation's arena: its program
 * stays there, the parser's scratch above it is released. */
static ta_regexp_status ta_build_program(ta_arena *arena, ta_pattern_build *build)
{
    size_t mark = arena->used, half = (arena->capacity - mark) / 2;
    ta_buffer program = {arena->data + mark, half, 0};
    ta_buffer scratch = {arena->data + mark + half, arena->capacity - mark - half, 0};
    ta_regexp_output output = {&program, &scratch, NULL};
    ta_regexp_status status = ta_regexp_compile(&build->source, &output);
    build->error = output.error;
    if (status != TA_REGEXP_OK) return status;
    arena->used = mark + program.length;
    build->program = (ta_bytes){program.data, program.length};
    return TA_REGEXP_OK;
}

/* Whether a literal's `.test(` call can run its DFA without a RegExp object: flags i at most, a
 * pattern the DFA takes, and one the engine takes too (else its error is the literal's). */
static bool ta_dfa_literal(ta_program *program, ta_token literal)
{
    ta_regex_request request;
    if (!ta_regex_literal(literal.text, &request) || (request.flags & ~(uint32_t)TA_REGEXP_IGNORE_CASE)) return false;
    ta_buffer *data = &program->data;
    size_t data_mark = data->length, arena_mark = program->scratch->used;
    ta_buffer units = {program->scratch->data + arena_mark, program->scratch->capacity - arena_mark, 0};
    bool decoded = ta_tinyscript_decode_utf8(request.pattern, &units) == TA_TINYSCRIPT_OK;
    program->scratch->used += units.length;
    ta_pattern_build build = {.source = {{units.data, units.length}, request.flags}};
    ta_regex_table table;
    bool good = decoded && ta_build_program(program->scratch, &build) == TA_REGEXP_OK &&
                ta_compile_regex((ta_regex_request){request.pattern, request.ignore_case, false, request.flags}, data, &table);
    data->length = data_mark;
    program->scratch->used = arena_mark;
    return good;
}

static bool ta_collect_pattern(ta_reader *reader, ta_body *body, ta_token literal)
{
    bool text = literal.kind != TA_LITERAL_REGEX;
    uint32_t spelling;
    ta_bytes units;
    ta_regex_request request = {.reverse = true};
    if (text) {
        if (!ta_intern_string(reader, body, literal, &spelling, &units)) return false;
        uint8_t *bytes = ta_allocate(body->program->scratch, literal.text.length, 1);
        ta_buffer raw = {bytes, literal.text.length, 0};
        if (!bytes || !ta_string_utf8(units, &raw)) return false;
        request.pattern = (ta_bytes){raw.data, raw.length};
    } else {
        if (!ta_regex_literal(literal.text, &request)) return ta_early_error(reader, "invalid regular expression flags");
        if (!ta_intern_string(reader, body, (ta_token){.kind = TA_LITERAL_REGEX, .text = request.pattern}, &spelling, &units)) return false;
    }
    ta_compiled_pattern *known = ta_pattern_at(body->program, request);
    if (known) { known->string_argument |= text; return true; }
    ta_pattern_build build = {.source = {units, request.flags}};
    ta_regexp_status status = ta_build_program(body->program->scratch, &build);
    if (status != TA_REGEXP_OK) {
        /* An ordinary object can accept arbitrary text in its own search() method. Defer a string
         * pattern the engine refuses to the built-in call. */
        if (text) return true;
        if (status == TA_REGEXP_SYNTAX) return ta_early_error(reader, build.error);
        return ta_error(reader, status == TA_REGEXP_UNSUPPORTED ?
            "unsupported regular expression (Unicode properties of strings)" : "regular expression exceeds the compiler workspace");
    }
    /* The DFA serves test and search when the flags are i at most; others run the engine. */
    ta_buffer *data = &body->program->data;
    size_t data_mark = data->length;
    ta_regex_table table = {0};
    if ((request.flags & ~(uint32_t)TA_REGEXP_IGNORE_CASE) || !ta_compile_regex(request, data, &table)) {
        data->length = data_mark;
        table = (ta_regex_table){0};
    }
    char flag_text[TA_REGEXP_FLAG_COUNT];
    size_t flag_length = ta_regexp_flags_text(request.flags, flag_text);
    uint32_t flags;
    ta_token flag_token = {.kind = TA_LITERAL_REGEX, .text = {(const uint8_t *)flag_text, flag_length}};
    if (!ta_intern_string(reader, body, flag_token, &flags, NULL)) return false;
    ta_compiled_pattern *item = ta_allocate(body->program->scratch, sizeof *item, _Alignof(ta_compiled_pattern));
    if (!item) return false;
    *item = (ta_compiled_pattern){body->program->patterns, request.pattern, spelling, (uint32_t)data->length,
        request.ignore_case, text, request.flags, body->program->pattern_count++, build.program};
    body->program->patterns = item;
    /* The descriptor: spelling, flags text, the DFA's classes (0: none), transitions, accepting,
     * width and end_only, the flag set, and the program's index in tinyscript.regexp. */
    uint32_t fields[] = {spelling, flags, table.classes, table.transitions, table.accepting, table.width, table.end_only,
                         request.flags, item->record};
    ta_writer writer = {data, false};
    for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; ++i)
        for (unsigned shift = 0; shift < 32; shift += 8)
            ta_write_byte(&writer, (uint8_t)(fields[i] >> shift));
    return !writer.failed && data->length <= TA_INPUT_ADDRESS;
}

static size_t ta_leb_size(uint32_t value)
{
    size_t size = 1;
    while (value >>= 7) ++size;
    return size;
}

static void ta_leb_write(uint8_t **at, uint32_t value)
{
    do {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        *(*at)++ = (uint8_t)(byte | (value ? 0x80 : 0));
    } while (value);
}

/* tinyscript.regexp's body: the count, then each program by its index, with its length. */
static bool ta_regexp_section(ta_program *program)
{
    size_t total = ta_leb_size(program->pattern_count);
    for (ta_compiled_pattern *p = program->patterns; p; p = p->next)
        total += ta_leb_size((uint32_t)p->program.length) + p->program.length;
    ta_compiled_pattern **order = ta_allocate(program->scratch, program->pattern_count * sizeof *order, _Alignof(ta_compiled_pattern *));
    uint8_t *bytes = ta_allocate(program->scratch, total, 1);
    if (!order || !bytes) return false;
    for (ta_compiled_pattern *p = program->patterns; p; p = p->next) order[p->record] = p;
    uint8_t *at = bytes;
    ta_leb_write(&at, program->pattern_count);
    for (uint32_t index = 0; index < program->pattern_count; ++index) {
        ta_leb_write(&at, (uint32_t)order[index]->program.length);
        ta_copy(at, order[index]->program.data, order[index]->program.length);
        at += order[index]->program.length;
    }
    program->regexps = (ta_bytes){bytes, total};
    return true;
}

/* tinyscript.namespace's body (d-namespace-object): the count of descriptors, then each one's
 * export count and its exports in code-unit order, each its key's record in the data, its
 * binding's global index + 1 (0 for a function), its TDZ flag's global index + 1 (0 for none), the
 * function's table slot (0 for a binding) and the binding's type, all unsigned LEB128. */
bool ta_collect_namespaces(ta_compilation *compilation, ta_program *program)
{
    if (!program->namespaces) return true;
    size_t total = ta_leb_size(program->namespace_count);
    for (ta_namespace_plan *plan = program->namespaces; plan; plan = plan->next) {
        ta_reader at = {compilation, program->sources[plan->module], plan->module, 0};
        ta_body literals = {.program = program};
        plan->exports = ta_allocate(program->scratch, (size_t)plan->count * sizeof *plan->exports + 1, _Alignof(ta_namespace_export));
        if (!plan->exports) return ta_error(&at, "module namespace exceeds workspace");
        total += ta_leb_size(plan->count);
        for (uint32_t i = 0; i < plan->count; ++i) {
            ta_bytes name = plan->names[i];
            uint8_t *quoted = ta_allocate(program->scratch, name.length + 2, 1);
            if (!quoted) return ta_error(&at, "module namespace exceeds workspace");
            quoted[0] = quoted[name.length + 1] = '"';
            ta_copy(quoted + 1, name.data, name.length);
            ta_namespace_export *item = &plan->exports[i];
            *item = (ta_namespace_export){.function = UINT32_MAX, .type = TA_DYNAMIC};
            if (!ta_intern_string(&at, &literals, (ta_token){.kind = TA_LITERAL_STRING, .text = {quoted, name.length + 2}}, &item->key, NULL))
                return false;
            ta_resolution resolved = ta_resolve_export(program, plan->target, name);
            if (resolved.kind != TA_RESOLVED_VALUE) return ta_error(&at, "module namespace export does not resolve");
            if (resolved.binding) {
                item->binding = resolved.binding->index + 1;
                item->flag = resolved.binding->flag;
                item->type = resolved.binding->type;
            } else item->function = resolved.function;
            uint32_t slot = item->function == UINT32_MAX ? 0 : TA_FIRST_GUEST_SLOT + item->function;
            total += ta_leb_size(item->key) + ta_leb_size(item->binding) + ta_leb_size(item->flag) + ta_leb_size(slot) + 1;
        }
    }
    uint8_t *bytes = ta_allocate(program->scratch, total, 1);
    if (!bytes) return false;
    uint8_t *at = bytes;
    ta_leb_write(&at, program->namespace_count);
    for (const ta_namespace_plan *plan = program->namespaces; plan; plan = plan->next) {
        ta_leb_write(&at, plan->count);
        for (uint32_t i = 0; i < plan->count; ++i) {
            const ta_namespace_export *item = &plan->exports[i];
            ta_leb_write(&at, item->key);
            ta_leb_write(&at, item->binding);
            ta_leb_write(&at, item->flag);
            ta_leb_write(&at, item->function == UINT32_MAX ? 0 : TA_FIRST_GUEST_SLOT + item->function);
            *at++ = item->type;
        }
    }
    program->namespace_section = (ta_bytes){bytes, total};
    return true;
}

bool ta_collect_regexes(ta_compilation *compilation, ta_program *program)
{
    bool search = false;
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        ta_tokens *source = program->sources[i];
        for (unsigned j = 0; j < source->count; ++j) {
            ta_token token = source->tokens[j];
            if (ta_is(token, "search") || ta_is(token, "'search'") || ta_is(token, "\"search\"")) search = true;
            if (ta_is(token, "RegExp")) program->regex_objects = true;
            if (token.kind == TA_LITERAL_REGEX && !(j + 3 < source->count && ta_is(source->tokens[j + 1], ".") &&
                    ta_is(source->tokens[j + 2], "test") && ta_is(source->tokens[j + 3], "(") && ta_dfa_literal(program, token)))
                program->regex_objects = true;
        }
    }
    program->regex_objects |= search;
    if (!program->regex_objects) return true;
    if (!program->arity) program->arity = 1;
    ta_body literals = {.program = program};
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        ta_tokens *source = program->sources[i];
        ta_reader reader = {compilation, source, i, 0};
        if (i == 0 && !ta_collect_pattern(&reader, &literals, (ta_token){.kind = TA_LITERAL_STRING, .text = ta_text("''")})) return false;
        for (; reader.position < source->count; ++reader.position) {
            ta_token token = ta_peek(&reader);
            bool static_argument = reader.position >= 2 && token.kind == TA_LITERAL_STRING &&
                ta_is(source->tokens[reader.position - 1], "(") && ta_is(source->tokens[reader.position - 2], "search");
            if ((token.kind == TA_LITERAL_REGEX || static_argument) && !ta_collect_pattern(&reader, &literals, token)) return false;
        }
    }
    return ta_regexp_section(program);
}

bool ta_emit_string(ta_reader *reader, ta_body *body, ta_token literal)
{
    uint32_t offset;
    if (!ta_intern_string(reader, body, literal, &offset, NULL)) return false;
    ta_integer(&body->writer, offset);
    return true;
}

/* Preserve the evaluated receiver as 'this' across method lookup and the
 * argument expressions. Nested calls may reuse the scratch slot safely. */
bool ta_duplicate_receiver(ta_reader *reader, ta_body *body)
{
    uint32_t slot = ta_scratch_slot(body, TA_DYNAMIC);
    if (slot == UINT32_MAX) return ta_error(reader, "method call exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, slot);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    return true;
}

/* Keep the evaluated reference below its old value while evaluating the
 * right-hand side. Shared scratch slots hold no state across that evaluation,
 * so nested member assignments and calls can reuse them. */
/* A reference that is read and then written converts its key once, after
 * the receiver's check (GetValue, 6.2.5.5): a null or undefined receiver
 * throws its TypeError before the key's toString runs. The receiver and
 * the key are on the stack, and stay there with the key converted. */
static bool ta_reference_key(ta_reader *reader, ta_body *body)
{
    if (!ta_argument_locals(reader, body, 2)) return false;
    uint32_t receiver = body->argument_slots[0], key = body->argument_slots[1];
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_SET, key);
    ta_index_instruction(w, TA_OP_LOCAL_SET, receiver);
    ta_index_instruction(w, TA_OP_LOCAL_GET, receiver);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_VOID));
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_index_instruction(w, TA_OP_LOCAL_GET, receiver);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_NULL));
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, receiver); /* Throws the read's TypeError. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
    return true;
}

bool ta_read_for_write(ta_reader *reader, ta_body *body)
{
    if (!ta_argument_locals(reader, body, 2)) return false;
    uint32_t receiver = body->argument_slots[0], key = body->argument_slots[1];
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, key);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, key);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, key);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    return true;
}

/* ++ and -- on a property reference (13.4.2-13.4.5): the receiver and the
 * boxed key are on the stack. The old value is read once and converted with
 * ToNumeric, which keeps BigInt; the new value is written with the strict
 * [[Set]]; the expression is the new value, or the converted old one. */
bool ta_member_update(ta_reader *reader, ta_body *body, ta_member_update_operation operation)
{
    uint32_t saved = 0;
    if (operation.result == TA_POSTFIX_UPDATE) {
        saved = ta_scratch_slot(body, TA_DYNAMIC);
        if (saved == UINT32_MAX) return ta_error(reader, "update exceeds local limit");
    }
    if (!ta_read_for_write(reader, body)) return false;
    if (operation.result == TA_POSTFIX_UPDATE) {
        ta_integer(&body->writer, 0);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    }
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, operation.opcode == TA_OP_F64_ADD ? 1 : -1);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_WRITE);
    if (operation.result != TA_POSTFIX_UPDATE) return true;
    ta_write_byte(&body->writer, TA_OP_DROP);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    return true;
}

/* A prefix ++ or -- whose operand is the reference that ends at the reader:
 * o.x, a[i] or o.#p, possibly parenthesized. An optional chain is no reference. */
static ta_operator *ta_update_subject(const ta_reader *reader, ta_expression *expr)
{
    uint32_t count = expr->count, after = reader->position + 1;
    while (count && expr->operators[count - 1].kind == TA_GROUP && !expr->operators[count - 1].commas) {
        if (after >= reader->source->count || !ta_is(reader->source->tokens[after], ")")) return NULL;
        --count;
        ++after;
    }
    if (!count || expr->operators[count - 1].kind != TA_UPDATE_EXPRESSION) return NULL;
    if (after < reader->source->count) {
        ta_token next = reader->source->tokens[after];
        if (ta_is(next, ".") || ta_is(next, "[") || ta_is(next, "(") || ta_is(next, "?.") ||
            next.kind == TA_TEMPLATE_BEGIN) return NULL;
    }
    return &expr->operators[count - 1];
}

/* The member reference ending at the reader (its last token), with the
 * operators above its receiver popped, is updated: by a prefix operator
 * waiting for it, or by a postfix one after it on the same line. Returns
 * false with no error when neither applies. */
bool ta_update_operation(ta_reader *reader, ta_expression *expr, ta_member_update_operation *out)
{
    ta_operator *prefix = ta_update_subject(reader, expr);
    if (prefix) {
        prefix->function = 1;
        *out = (ta_member_update_operation){prefix->opcode, TA_PREFIX_UPDATE};
        return true;
    }
    if (reader->position + 1 >= reader->source->count) return false;
    ta_token follow = reader->source->tokens[reader->position + 1];
    if (!ta_update_token(follow) || !ta_same_line_after(reader)) return false;
    *out = (ta_member_update_operation){ta_is(follow, "++") ? TA_OP_F64_ADD : TA_OP_F64_SUB, TA_POSTFIX_UPDATE};
    /* An optional chain is no reference (13.4.1); the caller sees the status. */
    if (expr->count && expr->operators[expr->count - 1].kind == TA_OPTIONAL_CHAIN)
        ta_early_error(reader, "an optional chain is not an update target");
    return true;
}

/* The receiver stays below this element on the WASM stack. Each comma
 * commits one element, including an elision. A closing bracket commits
 * only a present element, so a trailing comma adds no hole. */
bool ta_array_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator marker = expr->operators[expr->count - 1];
    /* A private member o.#x is an index whose key is the name's binding, closed at the name. */
    bool close = ta_is(ta_peek(reader), "]") || (marker.kind == TA_ARRAY_INDEX && marker.opcode);
    if (marker.kind == TA_ARRAY_INDEX) {
        if (!close || expr->wants_operand || expr->depth != marker.base + 1)
            return ta_error(reader, "expected property key");
        uint8_t key = expr->types[expr->depth - 1];
        ta_token follow = reader->position + 1 < reader->source->count ? reader->source->tokens[reader->position + 1] : (ta_token){0};
        bool construct = expr->count > 1 && expr->operators[expr->count - 2].kind == TA_NEW_TARGET;
        bool call = !construct && ta_is(follow, "(");
        uint8_t opcode = 0;
        bool assignment = ta_assignment_opcode(follow, &opcode);
        ta_operator *deletion = ta_delete_subject(reader, expr, expr->count - 1, reader->position + 1);
        uint32_t delayed = ta_delayed_call(reader, expr, expr->count - 1, reader->position + 1);
        if (assignment && expr->count > 1 && expr->operators[expr->count - 2].kind == TA_OPTIONAL_CHAIN)
            return ta_early_error(reader, "optional chain is not an assignment target");
        ta_member_update_operation update = {0};
        bool updating = false;
        if (!deletion && !delayed && !call && !assignment) {
            --expr->count; /* The update waits below this index's marker. */
            updating = ta_update_operation(reader, expr, &update);
            ++expr->count;
            if (reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        }
        bool indexed = !deletion && !delayed && !call && !opcode && !updating && marker.value_type == TA_ARRAY && key == TA_NUMBER;
        if (!indexed) {
            size_t previous = body->writer.output->length;
            if (!ta_box_prior_arm(body, marker.code_start, marker.value_type)) return ta_error(reader, "property access exceeds workspace");
            if (call) {
                size_t end = body->writer.output->length;
                size_t insert = marker.code_start + (end - previous);
                if (!ta_duplicate_receiver(reader, body) || !ta_insert_conversion(body, insert, end)) return false;
            }
            ta_box_value(body, key);
            if ((updating || opcode) && (ta_object_type(key) || key == TA_DYNAMIC) &&
                !ta_reference_key(reader, body)) return false;
        }
        if (delayed) {
            uint32_t saved = ta_scratch_slot(body, TA_DYNAMIC);
            if (saved == UINT32_MAX || !ta_argument_locals(reader, body, 1)) return ta_error(reader, "method call exceeds local limit");
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, body->argument_slots[0]);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
            expr->reference_call = delayed;
        }
        if (call) {
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
            expr->depth = marker.base;
            expr->operators[expr->count - 1] = (ta_operator){.kind = TA_METHOD_CALL, .base = marker.base,
                .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
            expr->wants_operand = true;
            reader->position += 2;
            return !ta_spread_arguments(reader) || ta_spread_call(reader, body, expr);
        }
        if (assignment) {
            ta_operator write = {.kind = TA_ARRAY_WRITE, .base = marker.base, .opcode = opcode,
                .function = indexed ? TA_INTRINSIC_ARRAY_WRITE : TA_INTRINSIC_PROPERTY_WRITE};
            if (ta_logical_opcode(opcode)) {
                if (!ta_logical_write_start(reader, body, &write)) return false;
            } else if (opcode && !ta_read_for_write(reader, body)) return false;
            expr->operators[expr->count - 1] = write;
            expr->depth = marker.base;
            expr->wants_operand = true;
            reader->position += 2;
            return true;
        }
        if (updating) {
            if (!ta_member_update(reader, body, update)) return false;
            expr->types[expr->depth - 1] = TA_DYNAMIC;
            if (update.result == TA_POSTFIX_UPDATE) ++reader->position;
        } else if (deletion) {
            ta_integer(&body->writer, deletion->opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_DELETE);
            deletion->function = 1;
            expr->types[expr->depth - 1] = TA_BOOLEAN;
        } else {
            ta_call_intrinsic(body, indexed ? TA_INTRINSIC_ARRAY_READ : TA_INTRINSIC_PROPERTY_READ);
            expr->types[expr->depth - 1] = TA_DYNAMIC;
        }
    } else {
        if (!expr->wants_operand) {
            if (expr->depth != marker.base + 1) return ta_error(reader, "invalid array element");
            ta_box_value(body, expr->types[--expr->depth]);
            if (marker.opcode) { /* A spread element. */
                expr->operators[expr->count - 1].opcode = 0;
                if (!ta_spread_elements(reader, body)) return false;
            } else ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        } else if (marker.opcode) return ta_error(reader, "expected a spread value");
        else if (!close) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_HOLE);
        if (close) expr->types[expr->depth++] = TA_ARRAY;
    }
    if (close) --expr->count;
    expr->wants_operand = !close;
    ++reader->position;
    return true;
}

static bool ta_needs_key_name(const ta_reader *reader, const ta_body *body)
{
    uint32_t i = reader->position;
    while (i < reader->source->count) {
        ta_token token = reader->source->tokens[i++];
        if (token.closure)
            return token.inferred_name == UINT32_MAX && !body->program->closures[token.closure - 1]->source.name.length;
        if (!ta_is(token, "(")) break;
    }
    return false;
}

/* get and set are also ordinary method and shorthand property names.
 * The parser accepts an accessor prefix only before a second property name.
 * A generator method's * and an async method's async (15.8, with no line break before the key)
 * are passed over: ta_read_lexical reads them from the method's text. */
uint8_t ta_accessor_prefix(ta_reader *r)
{
    if (ta_take(r, "*")) return 0;
    ta_token prefix = ta_peek(r);
    if (ta_is(prefix, "async") && r->position + 1 < r->source->count) {
        ta_token key = r->source->tokens[r->position + 1];
        ta_reader after = *r;
        ++after.position;
        if ((key.kind == TA_WORD || key.kind == TA_LITERAL_NUMBER || key.kind == TA_LITERAL_STRING || ta_is(key, "[") ||
             ta_is(key, "*")) && !ta_line_break(&after)) {
            ++r->position;
            ta_take(r, "*");
            return 0;
        }
    }
    if ((!ta_is(prefix, "get") && !ta_is(prefix, "set")) || r->position + 1 >= r->source->count) return 0;
    ta_token key = r->source->tokens[r->position + 1];
    if (key.kind != TA_WORD && key.kind != TA_LITERAL_NUMBER && key.kind != TA_LITERAL_STRING && !ta_is(key, "[")) return 0;
    ++r->position;
    return ta_is(prefix, "get") ? TA_METHOD_GET : TA_METHOD_SET;
}

bool ta_check_accessor(ta_reader *r, const ta_body *body, uint8_t accessor)
{
    if (!accessor) return true;
    ta_token fn = ta_peek(r);
    if (fn.form != TA_FORM_METHOD || !fn.closure) return ta_error(r, "expected accessor declaration");
    uint32_t parameters = body->program->closures[fn.closure - 1]->source.parameter_count;
    if (accessor == TA_METHOD_GET && parameters != 0) return ta_early_error(r, "getter must have no parameters");
    if (accessor == TA_METHOD_SET && parameters != 1) return ta_early_error(r, "setter must have one parameter");
    return true;
}

/* A fixed own-key sequence is immutable image data. Member spans come from
 * tinyparse, so calls, nested literals and suspended RHSs stay on the
 * ordinary expression path. Return zero to use incremental definitions. */
unsigned ta_literal_layout(ta_reader *reader, ta_body *body, uint32_t *descriptor)
{
    if (body->program->linked) return 0; /* A linked image has no literal layouts (d-linked-images). */
    const ta_tokens *source = reader->source;
    uint32_t at = reader->position;
    const ta_token *fields[TA_LITERAL_FIELDS];
    unsigned count = 0;
    while (at < source->count && !ta_is(source->tokens[at], "}")) {
        const ta_token *field = &source->tokens[at];
        if (count == TA_LITERAL_FIELDS || field->type_fact != TA_LITERAL_MEMBER ||
            (field->kind != TA_WORD && field->kind != TA_LITERAL_STRING)) return 0;
        const ta_token *after = field + 1;
        if (!ta_is(*after, ":") && !ta_is(*after, ",") && !ta_is(*after, "}")) return 0;
        if (ta_is(*after, ":")) {
            ta_reader value = *reader;
            value.position = at + 2;
            if (ta_needs_key_name(&value, body)) return 0;
        }
        fields[count++] = field;
        at = ta_token_at_byte(reader, field->type_end);
        if (at < source->count && ta_is(source->tokens[at], ",")) ++at;
    }
    if (!count) return 0;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t refs[TA_LITERAL_FIELDS], hash = 2166136261u;
    for (unsigned i = 0; i < count; ++i) {
        if (!ta_intern_string(reader, body, *fields[i], &refs[i], &names[i]) || !ta_image_field_name(names[i])) return 0;
        for (unsigned j = 0; j < i; ++j) if (ta_equal(names[i], names[j])) return 0;
        hash = (hash ^ (uint32_t)names[i].length) * 16777619u;
        for (size_t j = 0; j < names[i].length; ++j) hash = (hash ^ names[i].data[j]) * 16777619u;
    }
    ta_program *program = body->program;
    const ta_image_layout **bucket = &program->layout_buckets[hash % 64];
    ta_bytes data = {program->data.data, program->data.length};
    for (const ta_image_layout *layout = *bucket; layout; layout = layout->bucket_next) {
        if (layout->hash != hash || layout->count != count) continue;
        unsigned i = 0;
        for (; i < count; ++i) {
            ta_bytes previous;
            if (layout->names[i] != refs[i] &&
                (!ta_literal_utf16_at(data, layout->names[i], &previous) || !ta_equal(previous, names[i]))) break;
        }
        if (i == count) { *descriptor = layout->index; return count; }
    }
    size_t names_bytes = count * sizeof *refs;
    ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + names_bytes, _Alignof(ta_image_layout));
    if (!layout) { ta_error(reader, "literal layout exceeds image workspace"); return 0; }
    layout->previous = program->layouts;
    layout->index = layout->previous ? layout->previous->index + 1 : 0;
    layout->hash = hash;
    layout->bucket_next = *bucket;
    layout->count = count;
    ta_copy(layout->names, refs, names_bytes);
    *bucket = layout;
    program->layouts = layout;
    *descriptor = layout->index;
    return count;
}

bool ta_literal_name(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *marker = &expr->operators[expr->count - 1];
    if (ta_take(reader, "}")) {
        if (marker->function) ta_call_intrinsic(body, TA_ALL_INTRINSICS + marker->function - 1);
        else if (!marker->has_object) ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
        expr->types[expr->depth++] = TA_RECORD;
        --expr->count;
        expr->wants_operand = false;
        return true;
    }
    bool generator = ta_is(ta_peek(reader), "*");
    marker->accessor = ta_accessor_prefix(reader);
    ta_token name = ta_peek(reader);
    if (generator && name.text.length && name.text.data[0] == '#') return ta_early_error(reader, "private name outside a class");
    if (marker->function) {
        ++reader->position;
        if (!ta_take(reader, ":")) --reader->position; /* Shorthand binding. */
        marker->opcode = TA_LITERAL_VALUE;
        return true;
    }
    if (!marker->has_object && (marker->accessor || (name.kind != TA_WORD && name.kind != TA_LITERAL_STRING))) {
        ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
        marker->has_object = true;
    }
    if (ta_take(reader, "...")) { marker->opcode = TA_LITERAL_SPREAD; return true; }
    if (ta_take(reader, "[")) { marker->opcode = TA_COMPUTED_NAME; return true; }
    bool proto = false;
    if (name.kind == TA_WORD || name.kind == TA_LITERAL_STRING) {
        ta_bytes decoded;
        uint32_t offset;
        if (!ta_intern_string(reader, body, name, &offset, &decoded)) return false;
        static const uint8_t proto_units[] = "_\0_\0p\0r\0o\0t\0o\0_\0_";
        proto = ta_equal(decoded, (ta_bytes){proto_units, sizeof proto_units});
        if (proto && !marker->has_object) {
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
            marker->has_object = true;
        }
        ta_integer(&body->writer, offset);
        if (marker->has_object) ta_box_value(body, TA_STRING);
    } else if (ta_bigint_token(name)) {
        if (!ta_emit_bigint(reader, body, name.text)) return false;
        ta_box_value(body, TA_BIGINT);
    } else if (name.kind == TA_LITERAL_NUMBER) {
        double n;
        if (!ta_parse_number(name.text, TA_NUMBER_SOURCE, &n)) return ta_error(reader, "invalid numeric property name");
        ta_number_constant(&body->writer, n);
        ta_box_value(body, TA_NUMBER);
    } else return ta_error(reader, "expected object property name");
    ++reader->position;
    if (!ta_check_accessor(reader, body, marker->accessor)) return false;
    if (ta_peek(reader).form == TA_FORM_METHOD) proto = false;
    else if (!ta_take(reader, ":")) {
        if (name.kind != TA_WORD || (!ta_is(ta_peek(reader), ",") && !ta_is(ta_peek(reader), "}")))
            return ta_error(reader, "expected colon or shorthand object property");
        --reader->position; /* Evaluate the shorthand binding as the member value. */
        proto = false;
    }
    if (proto && marker->saved_slot) return ta_early_error(reader, "duplicate object literal prototype");
    if (proto) marker->saved_slot = 1;
    marker->opcode = proto ? TA_LITERAL_PROTO : ta_needs_key_name(reader, body) ? TA_LITERAL_NAMED_VALUE : TA_LITERAL_VALUE;
    return true;
}

bool ta_literal_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *marker = &expr->operators[expr->count - 1];
    if (expr->wants_operand || expr->depth != marker->base + 1) return ta_error(reader, "missing object key or value");
    uint8_t type = expr->types[--expr->depth];
    bool accessor_value = marker->accessor && marker->opcode != TA_COMPUTED_NAME;
    if (!accessor_value) ta_box_value(body, type);
    if (marker->opcode == TA_COMPUTED_NAME) {
        if (!ta_expect(reader, "]") || (ta_peek(reader).form != TA_FORM_METHOD && !ta_expect(reader, ":"))) return false;
        if (!ta_check_accessor(reader, body, marker->accessor)) return false;
        if (ta_object_type(type) || type == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
        marker->opcode = ta_needs_key_name(reader, body) ? TA_LITERAL_NAMED_VALUE : TA_LITERAL_VALUE;
    } else {
        uint8_t init = !marker->has_object ? TA_INTRINSIC_OBJECT_FROM_FIELD :
            marker->opcode == TA_LITERAL_PROTO ? TA_INTRINSIC_OBJECT_LITERAL_PROTO : TA_INTRINSIC_OBJECT_DEFINE;
        if (marker->opcode == TA_LITERAL_NAMED_VALUE) init = TA_INTRINSIC_OBJECT_DEFINE_NAMED;
        if (marker->opcode == TA_LITERAL_SPREAD) init = TA_INTRINSIC_OBJECT_SPREAD;
        if (accessor_value) {
            ta_integer(&body->writer, TA_METHOD_LITERAL | marker->accessor);
            init = TA_INTRINSIC_CLASS_METHOD;
        }
        if (!marker->function) ta_call_intrinsic(body, init);
        marker->has_object = true;
        if (ta_take(reader, "}")) {
            if (marker->function) ta_call_intrinsic(body, TA_ALL_INTRINSICS + marker->function - 1);
            expr->types[expr->depth++] = TA_RECORD;
            --expr->count;
            expr->wants_operand = false;
            return true;
        }
        if (!ta_expect(reader, ",")) return false;
        marker->opcode = TA_LITERAL_NAME;
    }
    expr->wants_operand = true;
    return true;
}
