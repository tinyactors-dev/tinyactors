/* A compile that asks the host for its files (d-compile-rounds, docs/resumable-compile.md).
 * Discovery finds every file the compile will read: each source is parsed once for the specifiers
 * of its imports, exports and import()s, and each specifier is resolved by the compiler's own
 * resolution (ta_import_path) over the lookup table, in a compilation of discovery's own whose
 * sources are the files found. A resolution that asks a name the table does not hold is blocked:
 * nothing it found is kept, and it is tried again once the round's answers are in. When nothing is
 * blocked, today's compile runs over the request and the table, which then answers every name. */
#include "compiler-internal.h"
#include "wire.h"

/* A specifier discovery found: as written, where, in which source, and whether it is settled. */
typedef struct {
    ta_specifier specifier;
    uint32_t importer;
    bool dynamic, settled;
} ta_found_specifier;

enum { TA_COMPILE_RUNNING, TA_COMPILE_FINISHED };

struct ta_tinyscript_compilation {
    ta_tinyscript_compiler *scanner;  /* Discovery's own, in its workspace. */
    ta_tinyscript_compiler *compiler; /* The caller's, for the compile; NULL: it opens its own. */
    const ta_tinyscript_compile_request *request;
    ta_lookup_table table;
    ta_compilation discovery; /* Its sources: the request's, then the files found. */
    ta_program *program;      /* Discovery's, for its tables: never compiled. */
    ta_tinyscript_diagnostic diagnostic;
    ta_found_specifier *specifiers;
    uint32_t specifier_count, specifier_capacity;
    bool *checked;            /* The request's sources whose CommonJS check settled. */
    uint32_t extracted;       /* Sources whose specifiers are found. */
    uint32_t emitted;         /* Table entries whose request went out. */
    bool notified;            /* Paused on NOTIFY: no reply until the next run. */
    const char *failure;      /* A host's error for a request, which ends the compile. */
    bool exhausted;           /* Discovery's workspace ran out. */
    uint8_t phase;
    ta_tinyscript_status finished;
};

static bool ta_found_add(ta_tinyscript_compilation *c, ta_found_specifier found)
{
    if (c->specifier_count == c->specifier_capacity) {
        uint32_t capacity = c->specifier_capacity ? c->specifier_capacity * 2 : 64;
        ta_found_specifier *grown = ta_allocate(&c->discovery.arena, capacity * sizeof *grown, _Alignof(ta_found_specifier));
        if (grown == NULL) return false;
        if (c->specifier_count) ta_copy(grown, c->specifiers, c->specifier_count * sizeof *grown);
        c->specifiers = grown;
        c->specifier_capacity = capacity;
    }
    c->specifiers[c->specifier_count++] = found;
    return true;
}

/* The specifier of an import or export statement (its source field), or of an import() (its
 * first argument): false when it has none or it is not a string. */
static bool ta_specifier_node(const ta_syntax_node *node, ta_syntax_node *specifier)
{
    ta_grammar_symbol symbol = ta_node_symbol(node);
    *specifier = *node;
    if (symbol == TA_GRAMMAR_import_statement || symbol == TA_GRAMMAR_export_statement)
        return ta_node_field(specifier, TA_GRAMMAR_FIELD_source) && ta_node_symbol(specifier) == TA_GRAMMAR_string;
    if (symbol != TA_GRAMMAR_import_expression || !ta_node_field(specifier, TA_GRAMMAR_FIELD_arguments)) return false;
    for (bool more = ta_node_first(specifier); more; more = ta_node_next(specifier)) {
        ta_grammar_symbol argument = ta_node_symbol(specifier);
        if (argument == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || ta_trivia_symbol(argument)) continue;
        return argument == TA_GRAMMAR_string;
    }
    return false;
}

typedef struct { ta_tinyscript_compilation *compilation; bool good; } ta_specifier_walk;

/* Each specifier of the parsed source: of its import and export statements and its import()s. */
static bool ta_collect_specifiers(const ta_source_tree *tree, void *context)
{
    ta_specifier_walk *found = context;
    ta_syntax_node root = {tree->syntax, {0}}, specifier;
    tinyparse_tree_cursor_init(&root.storage, tree->syntax->tree);
    ta_node_walk walk;
    ta_walk_begin(&walk, &root);
    for (bool skip = false; ta_walk_next(&walk, skip);) {
        skip = false;
        if (!ta_specifier_node(&walk.node, &specifier)) continue;
        bool dynamic = ta_node_symbol(&walk.node) == TA_GRAMMAR_import_expression;
        ta_found_specifier entry = {{ta_node_text(tree, &specifier), ta_node_start(&specifier)}, tree->source, dynamic, false};
        if (!ta_found_add(found->compilation, entry)) return found->good = false;
    }
    return true;
}

/* A name ending in .json: a JSON module, which imports nothing. */
static bool ta_json_source(ta_bytes name)
{
    return name.length >= 5 && ta_equal((ta_bytes){name.data + name.length - 5, 5}, ta_text(".json"));
}

/* What a try that may block can change in discovery's compilation, kept to restore. */
typedef struct {
    uint32_t source_count;
    ta_source_shift *shifts;
} ta_discovery_mark;

static ta_discovery_mark ta_discovery_marked(const ta_tinyscript_compilation *c)
{
    return (ta_discovery_mark){c->discovery.source_count, c->discovery.shifts};
}

/* After a try: a failure discovery does not report (the compile will); blocked, what it found goes. */
static bool ta_discovery_settle(ta_tinyscript_compilation *c, ta_discovery_mark mark)
{
    bool blocked = c->table.blocked;
    /* A workspace that ran out is discovery's own failure: what it would have found stays unknown. */
    c->exhausted = c->exhausted || c->table.full || (!blocked && c->discovery.status == TA_TINYSCRIPT_LIMIT);
    if (blocked) {
        c->discovery.source_count = mark.source_count;
        c->discovery.shifts = mark.shifts;
    }
    c->table.blocked = false;
    c->discovery.status = TA_TINYSCRIPT_OK;
    c->diagnostic = (ta_tinyscript_diagnostic){0};
    return !blocked;
}

/* One pass over what is not settled; progress when anything settled or a file was found. */
static ta_tinyscript_status ta_discover_pass(ta_tinyscript_compilation *c, bool *progress)
{
    const ta_tinyscript_compile_request *request = c->request;
    *progress = false;
    /* The CommonJS check of each of the request's sources (a package.json walk). */
    for (uint32_t i = 0; i < request->source_count; ++i) {
        if (c->checked[i]) continue;
        ta_discovery_mark mark = ta_discovery_marked(c);
        ta_tinyscript_source text = c->discovery.sources[i];
        (void)ta_commonjs_supplied(&c->discovery, c->program, i);
        if (c->table.blocked) c->discovery.sources[i] = text;
        if (ta_discovery_settle(c, mark)) c->checked[i] = *progress = true;
    }
    /* The specifiers of each source found, once its text is final. */
    while (c->extracted < c->discovery.source_count && (c->extracted >= request->source_count || c->checked[c->extracted])) {
        uint32_t index = c->extracted++;
        *progress = true;
        if (ta_json_source(c->discovery.sources[index].name)) continue;
        ta_specifier_walk walk = {c, true};
        /* A source that does not parse has no specifiers to find: the compile reports it. */
        (void)ta_scan(c->scanner, (ta_scan_request){&c->discovery, c->program->sources[index], index, ta_collect_specifiers, &walk});
        if (!walk.good || c->discovery.status == TA_TINYSCRIPT_LIMIT) return TA_TINYSCRIPT_LIMIT;
        c->discovery.status = TA_TINYSCRIPT_OK;
        c->diagnostic = (ta_tinyscript_diagnostic){0};
    }
    /* Each specifier not settled, resolved; a blocked one waits for the round's answers. */
    for (uint32_t i = 0; i < c->specifier_count; ++i) {
        ta_found_specifier *found = &c->specifiers[i];
        if (found->settled) continue;
        ta_discovery_mark mark = ta_discovery_marked(c);
        ta_source_tree tree = {NULL, c->discovery.sources[found->importer].text, found->importer, c->program->sources[found->importer]};
        ta_module_reader reader = {&c->discovery, &tree, c->program, found->specifier.offset};
        (void)ta_import_path(&reader, found->specifier, found->dynamic);
        if (ta_discovery_settle(c, mark)) found->settled = *progress = true;
    }
    return c->exhausted ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_compile_begin(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_start *start,
                                                ta_tinyscript_compilation **compilation)
{
    if (compilation == NULL) return TA_TINYSCRIPT_INVALID;
    *compilation = NULL;
    if (start == NULL || start->request == NULL || start->workspace.data == NULL) return TA_TINYSCRIPT_INVALID;
    const ta_tinyscript_compile_request *request = start->request;
    if (request->resolve != NULL || request->source_count == 0 || request->sources == NULL ||
        request->entry_source >= request->source_count) return TA_TINYSCRIPT_INVALID;
    ta_arena arena = {start->workspace.data, start->workspace.capacity, 0, NULL};
    ta_tinyscript_compilation *c = ta_allocate(&arena, sizeof *c, _Alignof(ta_tinyscript_compilation));
    if (c == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(c, sizeof *c);
    c->request = request;
    c->compiler = compiler;
    c->discovery = (ta_compilation){.request = request, .source_count = request->source_count, .diagnostic = &c->diagnostic,
        .arena = arena, .lookup = &c->table};
    c->table = (ta_lookup_table){.arena = &c->discovery.arena, .recording = true};
    ta_arena *own = &c->discovery.arena;
    c->program = ta_allocate(own, sizeof *c->program, _Alignof(ta_program));
    c->checked = ta_allocate(own, request->source_count, _Alignof(bool));
    if (c->program == NULL || c->checked == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(c->program, sizeof *c->program);
    ta_zero(c->checked, request->source_count);
    c->program->scratch = own;
    if (!ta_reserve_sources(&c->discovery, c->program, request->source_count + 1)) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < request->source_count; ++i) {
        ta_tinyscript_source source = request->sources[i];
        if (source.name.length == 0 || source.name.data == NULL || (source.text.length != 0 && source.text.data == NULL))
            return TA_TINYSCRIPT_INVALID;
        c->discovery.sources[i] = source;
    }
    c->scanner = ta_scanner_open(own, (own->capacity - own->used) / 2);
    if (c->scanner == NULL) return TA_TINYSCRIPT_LIMIT;
    *compilation = c;
    return TA_TINYSCRIPT_OK;
}

/* The request of the table's entry at index, [1, index + 1, "source.read", [name]], written in the
 * workspace; false when it has no room. */
static bool ta_source_request(ta_tinyscript_compilation *c, uint32_t index, ta_tinyscript_outcome *outcome)
{
    ta_bytes name = c->table.entries[index].name;
    size_t bytes = name.length + 32;
    uint8_t *frame = ta_allocate(&c->discovery.arena, bytes, 1);
    if (frame == NULL) return false;
    ta_buffer output = {frame, bytes, 0};
    ta_writer writer = {&output, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_ASYNC_REQUEST, (uint64_t)index + 1});
    ta_cbor_head(&writer, TA_CBOR_TEXT, sizeof "source.read" - 1);
    ta_write(&writer, ta_text("source.read"));
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 1);
    ta_cbor_head(&writer, TA_CBOR_TEXT, name.length);
    ta_write(&writer, name);
    if (writer.failed) return false;
    *outcome = (ta_tinyscript_outcome){.message = {frame, output.length}, .request = (uint64_t)index + 1};
    return true;
}

static ta_tinyscript_status ta_compile_finish(ta_tinyscript_compilation *c, ta_tinyscript_compile_result *result,
                                              ta_tinyscript_status status)
{
    c->phase = TA_COMPILE_FINISHED;
    c->finished = status;
    if (status != TA_TINYSCRIPT_OK && result->diagnostic.message == NULL)
        result->diagnostic = (ta_tinyscript_diagnostic){"compilation workspace exhausted", c->request->entry_source, 0, {0}};
    return status;
}

ta_tinyscript_status ta_tinyscript_compile_run(ta_tinyscript_compilation *c, ta_tinyscript_compile_result *result,
                                              ta_tinyscript_outcome *outcome)
{
    if (c == NULL || result == NULL || outcome == NULL) return TA_TINYSCRIPT_INVALID;
    *outcome = (ta_tinyscript_outcome){0};
    c->notified = false;
    if (c->phase == TA_COMPILE_FINISHED) return c->finished == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_DONE : c->finished;
    if (c->failure != NULL) {
        result->diagnostic = (ta_tinyscript_diagnostic){c->failure, c->request->entry_source, 0, {0}};
        return ta_compile_finish(c, result, TA_TINYSCRIPT_INVALID);
    }
    for (;;) {
        /* A request of the round not handed out yet. */
        for (; c->emitted < c->table.count; ++c->emitted) {
            if (c->table.entries[c->emitted].state != TA_LOOKUP_ASKED) continue;
            if (!ta_source_request(c, c->emitted, outcome)) return ta_compile_finish(c, result, TA_TINYSCRIPT_LIMIT);
            ++c->emitted;
            c->notified = true;
            return TA_TINYSCRIPT_NOTIFY;
        }
        for (uint32_t i = 0; i < c->table.count; ++i)
            if (c->table.entries[i].state == TA_LOOKUP_ASKED) return TA_TINYSCRIPT_WAITING;
        /* Every answer is in: discovery goes on until it settles or asks again. */
        bool progress = true;
        uint32_t asked = c->table.count;
        while (progress && c->table.count == asked) {
            ta_tinyscript_status status = ta_discover_pass(c, &progress);
            if (status != TA_TINYSCRIPT_OK) return ta_compile_finish(c, result, status);
        }
        if (c->table.count != asked) continue;
        break;
    }
    /* Nothing is blocked: the compile, over the request's files and the answers. */
    c->table.recording = false;
    ta_tinyscript_status status = ta_compile_resolved(&(ta_compile_call){.compiler = c->compiler, .request = c->request,
        .result = result, .lookup = &c->table});
    if (status == TA_TINYSCRIPT_OK && c->table.strays != 0) {
        result->diagnostic = (ta_tinyscript_diagnostic){"the compile read a file its discovery did not ask for", c->request->entry_source, 0, {0}};
        status = TA_TINYSCRIPT_INVALID;
    }
    ta_compile_finish(c, result, status);
    return status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_DONE : status;
}

/* A text field of a thrown reply's error (a map): false when it has none. */
static bool ta_error_field(ta_bytes error, ta_bytes key, ta_bytes *text)
{
    uint64_t count;
    if (!ta_cbor_read_head(&error, TA_CBOR_MAP, &count)) return false;
    for (uint64_t i = 0; i < count; ++i) {
        ta_bytes field;
        if (!ta_cbor_read_span(&error, TA_CBOR_TEXT, &field)) return false;
        if (ta_equal(field, key)) return ta_cbor_read_span(&error, TA_CBOR_TEXT, text);
        if (!ta_cbor_skip(&error)) return false;
    }
    return false;
}

/* A thrown reply other than NotFoundError fails the compile with the error's message. */
static void ta_host_failure(ta_tinyscript_compilation *c, ta_bytes error)
{
    ta_bytes message;
    char *text = NULL;
    if (ta_error_field(error, ta_text("message"), &message) && message.length < SIZE_MAX &&
        (text = ta_allocate(&c->discovery.arena, message.length + 1, 1)) != NULL) {
        ta_copy(text, message.data, message.length);
        text[message.length] = 0;
    }
    c->failure = text ? text : "the host failed a source.read request";
}

ta_tinyscript_status ta_tinyscript_compile_reply(ta_tinyscript_compilation *c, ta_tinyscript_bytes frame)
{
    ta_wire_frame read;
    if (c == NULL || c->notified || c->phase == TA_COMPILE_FINISHED || !ta_wire_read_frame(frame, &read) ||
        (read.kind != TA_WIRE_REPLY && read.kind != TA_WIRE_THROWN_REPLY) || read.id == 0 || read.id > c->emitted)
        return TA_TINYSCRIPT_INVALID;
    ta_lookup_entry *entry = &c->table.entries[read.id - 1];
    if (entry->state != TA_LOOKUP_ASKED) return TA_TINYSCRIPT_INVALID;
    if (read.kind == TA_WIRE_THROWN_REPLY) {
        ta_bytes name;
        if (!ta_error_field(read.value, ta_text("name"), &name) || !ta_equal(name, ta_text("NotFoundError")))
            ta_host_failure(c, read.value);
        entry->state = TA_LOOKUP_MISSING;
        return TA_TINYSCRIPT_OK;
    }
    ta_bytes value = read.value, text;
    if (!ta_cbor_read_span(&value, TA_CBOR_BYTES, &text) || value.length != 0 || text.length > UINT32_MAX)
        return TA_TINYSCRIPT_INVALID;
    entry->text = text;
    entry->state = TA_LOOKUP_FOUND;
    return TA_TINYSCRIPT_OK;
}

void ta_tinyscript_compile_close(ta_tinyscript_compilation *compilation)
{
    /* Everything is the caller's workspace: nothing to give back. */
    (void)compilation;
}
