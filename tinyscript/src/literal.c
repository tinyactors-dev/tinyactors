/* Literals in the image: strings, regular-expression matchers and programs, and module namespaces. */
#include "compiler-internal.h"
#include "regexp.h"


/* A slot whose record a restored emission took back: it keeps its place in its probe sequence and
 * matches nothing, and a growth drops it. */
static const uint32_t ta_literal_gone = UINT32_MAX;

void ta_drop_literals_after(ta_program *program, size_t data_length)
{
    for (uint32_t i = 0; i < program->literal_capacity; ++i)
        if (program->literals[i].offset != ta_literal_gone && program->literals[i].offset > data_length)
            program->literals[i].offset = ta_literal_gone;
}

/* The literal table made (128 slots or more) or grown by doubling, every slot rehashed from its kept
 * hash, sized for a function of source_bytes. Called before a function's lowering takes its stacks, never inside an emission: an emission
 * gives back the arena's top when it ends, which would take a table grown inside it. When the arena
 * has no room the table stays as it is; a table too full to take a literal leaves it undeduplicated. */
void ta_reserve_literals(ta_program *program, uint32_t source_bytes)
{
    /* The function may intern about one literal per 32 bytes of its source, and the table stays at
     * most half full with them. */
    uint64_t wanted = 2 * ((uint64_t)program->literal_count + source_bytes / 32 + 1);
    if (wanted <= program->literal_capacity || wanted > UINT32_MAX / 2) return;
    uint32_t capacity = program->literal_capacity ? program->literal_capacity : 128;
    while (capacity < wanted) capacity *= 2;
    ta_literal_slot *grown = ta_grow_table(program->scratch, (ta_bytes){0}, (size_t)capacity * sizeof *grown);
    if (grown == NULL) return;
    for (uint32_t i = 0; i < program->literal_capacity; ++i) {
        ta_literal_slot slot = program->literals[i];
        if (slot.offset == 0 || slot.offset == ta_literal_gone) continue;
        uint32_t at = slot.hash & (capacity - 1);
        while (grown[at].offset != 0) at = (at + 1) & (capacity - 1);
        grown[at] = slot;
    }
    program->literals = grown;
    program->literal_capacity = capacity;
    program->literal_count = 0;
    for (uint32_t i = 0; i < capacity; ++i) program->literal_count += grown[i].offset != 0;
}

/* An image owns its literals. Reading length or choosing a literal through
 * a branch needs no invocation heap allocation or host call. */
bool ta_intern_string(ta_emitter at, ta_string_request request, uint32_t *offset)
{
    ta_body *body = at.body;
    ta_literal literal = request.literal;
    ta_bytes *decoded_units = request.decoded_units;
    ta_buffer *data = &body->program->data;
    size_t start = data->length;
    size_t room = data->capacity - start;
    bool decoded = false;
    if (room >= 4) {
        data->length += 4;
        decoded = literal.kind == TA_LITERAL_REGEX ?
            true : literal.kind == TA_WORD ? ta_identifier_string(literal.text, data) :
            literal.kind == TA_TEMPLATE_CHUNK ? ta_template_decode(literal.text, data) :
            literal.kind == TA_TEMPLATE_RAW ? ta_template_raw(literal.text, data) : ta_string_decode(literal.text, data);
        if (literal.kind == TA_LITERAL_REGEX) {
            ta_buffer raw = {data->data + data->length, data->capacity - data->length, 0};
            decoded = ta_tinyscript_decode_utf8(literal.text, &raw) == TA_TINYSCRIPT_OK;
            data->length += raw.length;
        }
    }
    if (!decoded) {
        data->length = start;
        /* Each byte of the literal's text gives at most one code unit: with room for that, the text
         * is what failed. Without, the data is full: a LIMIT, the program's output full, which the
         * compile names (the image's buffer, or the workspace when that bounds the data) and a host
         * meets with more room. */
        if (room >= 4 && (room - 4) / 2 >= literal.text.length) return ta_error(at.place, "invalid string literal");
        body->program->output_full = true;
        return ta_limit(at.place, NULL);
    }
    uint32_t units = (uint32_t)((data->length - start - 4) / 2);
    for (unsigned index = 0; index < 4; ++index)
        data->data[start + index] = (uint8_t)(units >> (8 * index));
    body->program->export_memory = true;
    ta_bytes entry = {data->data + start, data->length - start};
    uint32_t hash = 2166136261u;
    for (size_t i = 4; i < entry.length; ++i) hash = (hash ^ entry.data[i]) * 16777619u;
    ta_program *program = body->program;
    uint32_t mask = program->literal_capacity - 1u;
    ta_literal_slot *empty = NULL;
    for (uint32_t probe = 0; program->literal_capacity && probe <= mask; ++probe) {
        ta_literal_slot *slot = &program->literals[(hash + probe) & mask];
        if (slot->offset == 0) {
            empty = slot;
            break;
        }
        if (slot->offset != ta_literal_gone && slot->hash == hash && entry.length <= start - (slot->offset - 1) &&
            ta_equal(entry, (ta_bytes){data->data + (slot->offset - 1), entry.length})) {
            data->length = start;
            start = slot->offset - 1;
            break;
        }
    }
    if (empty && (program->literal_count + 1) * 8 <= program->literal_capacity * 7) {
        *empty = (ta_literal_slot){(uint32_t)start + 1, hash};
        ++program->literal_count;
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
bool ta_regex_dfa_fits(ta_arena *scratch, ta_bytes text)
{
    ta_regex_request request;
    if (!ta_regex_literal(text, &request) || (request.flags & ~(uint32_t)TA_REGEXP_IGNORE_CASE)) return false;
    size_t arena_mark = scratch->used;
    ta_buffer units = {scratch->data + arena_mark, scratch->capacity - arena_mark, 0};
    bool decoded = ta_tinyscript_decode_utf8(request.pattern, &units) == TA_TINYSCRIPT_OK;
    scratch->used += units.length;
    ta_pattern_build build = {.source = {{units.data, units.length}, request.flags}};
    ta_regex_table table;
    bool built = decoded && ta_build_program(scratch, &build) == TA_REGEXP_OK;
    ta_buffer scratch_data = {scratch->data + scratch->used, scratch->capacity - scratch->used, 0};
    bool good = built &&
                ta_compile_regex((ta_regex_request){request.pattern, request.ignore_case, false, request.flags}, &scratch_data, &table) &&
                table.width != 0;
    scratch->used = arena_mark;
    return good;
}

static bool ta_dfa_literal(ta_program *program, ta_literal literal)
{
    return ta_regex_dfa_fits(program->scratch, literal.text);
}

static bool ta_collect_pattern(ta_emitter at, ta_literal literal)
{
    ta_body *body = at.body;
    bool text = literal.kind != TA_LITERAL_REGEX;
    uint32_t spelling;
    ta_bytes units;
    ta_regex_request request = {.reverse = true};
    if (text) {
        if (!ta_intern_string(at, (ta_string_request){literal, &units}, &spelling)) return false;
        uint8_t *bytes = ta_allocate(body->program->scratch, literal.text.length, 1);
        ta_buffer raw = {bytes, literal.text.length, 0};
        if (!bytes || !ta_string_utf8(units, &raw)) return false;
        request.pattern = (ta_bytes){raw.data, raw.length};
    } else {
        if (!ta_regex_literal(literal.text, &request)) return ta_early_error(at.place, "invalid regular expression flags");
        if (!ta_intern_string(at, (ta_string_request){(ta_literal){.kind = TA_LITERAL_REGEX, .text = request.pattern}, &units}, &spelling)) return false;
    }
    ta_compiled_pattern *known = ta_pattern_at(body->program, request);
    if (known) { known->string_argument |= text; return true; }
    ta_pattern_build build = {.source = {units, request.flags}};
    ta_regexp_status status = ta_build_program(body->program->scratch, &build);
    if (status != TA_REGEXP_OK) {
        /* An ordinary object can accept arbitrary text in its own search() method. Defer a string
         * pattern the engine refuses to the built-in call. */
        if (text) return true;
        if (status == TA_REGEXP_SYNTAX) return ta_early_error(at.place, build.error);
        return ta_limit(at.place, "regular expression exceeds the compiler workspace");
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
    ta_literal flag_token = {.kind = TA_LITERAL_REGEX, .text = {(const uint8_t *)flag_text, flag_length}};
    if (!ta_intern_string(at, (ta_string_request){.literal = flag_token}, &flags)) return false;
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
    if (writer.failed) body->program->output_full = true;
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
    for (ta_namespace_plan *plan = program->namespaces; plan; plan = plan->next) {
        ta_place at = {compilation, program->sources[plan->module], plan->module, 0};
        ta_body literals = {.program = program};
        plan->exports = ta_allocate(program->scratch, (size_t)plan->count * sizeof *plan->exports + 1, _Alignof(ta_namespace_export));
        if (!plan->exports) return ta_limit(&at, "module namespace exceeds workspace");
        for (uint32_t i = 0; i < plan->count; ++i) {
            ta_bytes name = plan->names[i];
            uint8_t *quoted = ta_allocate(program->scratch, name.length + 2, 1);
            if (!quoted) return ta_limit(&at, "module namespace exceeds workspace");
            quoted[0] = quoted[name.length + 1] = '"';
            ta_copy(quoted + 1, name.data, name.length);
            ta_namespace_export *item = &plan->exports[i];
            *item = (ta_namespace_export){.function = UINT32_MAX, .type = TA_DYNAMIC};
            if (!ta_intern_string((ta_emitter){&at, &literals}, (ta_string_request){.literal = (ta_literal){.kind = TA_LITERAL_STRING, .text = {quoted, name.length + 2}}}, &item->key))
                return false;
            ta_resolution resolved = ta_resolve_export(program, plan->target, name);
            if (resolved.kind != TA_RESOLVED_VALUE) return ta_error(&at, "module namespace export does not resolve");
            if (resolved.binding) {
                item->binding = resolved.binding->index + 1;
                item->flag = resolved.binding->flag;
                item->type = resolved.binding->type;
            } else item->function = resolved.function;
        }
    }
    return true;
}

/* Preserve descriptor indices embedded in code without emitting dead table references. */
bool ta_emit_namespaces(ta_program *program)
{
    if (!program->namespaces) return true;
    size_t total = ta_leb_size(program->namespace_count);
    for (ta_namespace_plan *plan = program->namespaces; plan; plan = plan->next) {
        if (!plan->reachable) plan->count = 0;
        total += ta_leb_size(plan->count);
        for (uint32_t i = 0; i < plan->count; ++i) {
            const ta_namespace_export *item = &plan->exports[i];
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

/* Whether site is inside an arguments main and tests its parameter[0]: a literal's .test(name[0])
 * matches with its DFA over the command line's input (lower-tree-expression.c). */
static bool ta_input_argument(const ta_program *program, uint32_t source, const ta_literal_site *site)
{
    for (uint32_t i = 0; i < program->function_count; ++i) {
        const ta_function *function = &program->functions[i];
        if (function->arguments_main && function->source == source &&
            site->offset >= function->text_start && site->offset < function->text_end &&
            ta_equal(function->parameters[0], site->input))
            return true;
    }
    return false;
}

bool ta_collect_regexes(ta_compilation *compilation, ta_program *program)
{
    bool search = false, literals_made = false;
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        const ta_source_facts *source = program->sources[i];
        search = search || source->names_search;
        /* Naming RegExp asks for the search protocol in the dispatch, which a linked image's calls
         * do not take: they take the program's (TA_INTRINSIC_LINKED_CALL_FRAME). */
        if (source->names_regexp && !program->linked) program->regex_objects = true;
        for (const ta_literal_site *site = source->literals; site; site = site->next)
            if (site->literal.kind == TA_LITERAL_REGEX && !(site->input.length && ta_input_argument(program, i, site) &&
                                                             ta_dfa_literal(program, site->literal)))
                literals_made = true;
    }
    /* A linked image makes a literal's RegExp at run time (ta_tree_regex), with no pattern of the
     * image's: its patterns are compiled only for their early errors. */
    program->regex_objects |= search || (literals_made && !program->linked);
    if (!program->regex_objects && !literals_made) return true;
    if (!program->arity) program->arity = 1;
    /* It calls RegExp(source, flags) for each literal. */
    if (program->linked && program->arity < 2) program->arity = 2;
    ta_body literals = {.program = program};
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        ta_place place = {compilation, program->sources[i], i, 0};
        if (i == 0 && !ta_collect_pattern((ta_emitter){&place, &literals}, (ta_literal){.kind = TA_LITERAL_STRING, .text = ta_text("''")}))
            return false;
        for (const ta_literal_site *site = program->sources[i]->literals; site; site = site->next) {
            place.offset = site->offset;
            if (!ta_collect_pattern((ta_emitter){&place, &literals}, site->literal)) return false;
        }
    }
    return program->linked || ta_regexp_section(program);
}
