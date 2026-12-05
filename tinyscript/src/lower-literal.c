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

bool ta_emit_matcher(ta_emitter at, const ta_regex_table *table, bool cli)
{
    ta_reader *reader = at.reader;
    ta_body *body = at.body;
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

/* An image owns its literals. Reading length or choosing a literal through
 * a branch needs no invocation heap allocation or host call. */
bool ta_intern_string(ta_emitter at, ta_string_request request, uint32_t *offset)
{
    ta_reader *reader = at.reader;
    ta_body *body = at.body;
    ta_token literal = request.literal;
    ta_bytes *decoded_units = request.decoded_units;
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
        if (!ta_intern_string((ta_emitter){reader, body}, (ta_string_request){literal, &units}, &spelling)) return false;
        uint8_t *bytes = ta_allocate(body->program->scratch, literal.text.length, 1);
        ta_buffer raw = {bytes, literal.text.length, 0};
        if (!bytes || !ta_string_utf8(units, &raw)) return false;
        request.pattern = (ta_bytes){raw.data, raw.length};
    } else {
        if (!ta_regex_literal(literal.text, &request)) return ta_early_error(reader, "invalid regular expression flags");
        if (!ta_intern_string((ta_emitter){reader, body}, (ta_string_request){(ta_token){.kind = TA_LITERAL_REGEX, .text = request.pattern}, &units}, &spelling)) return false;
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
    if (!ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = flag_token}, &flags)) return false;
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
            if (!ta_intern_string((ta_emitter){&at, &literals}, (ta_string_request){.literal = (ta_token){.kind = TA_LITERAL_STRING, .text = {quoted, name.length + 2}}}, &item->key))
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

/* Whether the tokens at position are an arguments main's first argument and the call's end, input[0]),
 * which a literal's .test matches with its DFA over the command line's input (lower-tree-expression.c). */
static bool ta_input_argument(const ta_program *program, const ta_tokens *source, unsigned position)
{
    if (position + 5 > source->count || !ta_is(source->tokens[position + 1], "[") || !ta_is(source->tokens[position + 2], "0") ||
        !ta_is(source->tokens[position + 3], "]") || !ta_is(source->tokens[position + 4], ")")) return false;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].arguments_main && ta_equal(program->functions[i].parameters[0], source->tokens[position].text))
            return true;
    return false;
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
                    ta_is(source->tokens[j + 2], "test") && ta_is(source->tokens[j + 3], "(") &&
                    ta_input_argument(program, source, j + 4) && ta_dfa_literal(program, token)))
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
    if (!ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = literal}, &offset)) return false;
    ta_integer(&body->writer, offset);
    return true;
}

