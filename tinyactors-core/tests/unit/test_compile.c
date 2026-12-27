/* ta_compile: SCXML -> image structure. */
#include "../harness/harness.h"
#include "../support/compile_util.h"
#include "image/records.h"
#include "compile/compile_support.h"
#include "compile/xml.h"

/* Dirty backing storage detects reliance on allocator zeroing. The header
 * records each exact allocation size so cleanup is checked on both hosts. */
typedef struct compile_memory {
    size_t live_bytes, live_blocks;
    int refuse;
    size_t allocations, fail_after;
} compile_memory;

static void *compile_memory_alloc(void *context, size_t size, size_t align) {
    compile_memory *memory = context;
    CHECK(align <= 8);
    if (memory->fail_after && memory->allocations >= memory->fail_after) return NULL;
    if (memory->refuse) return NULL;
    uint64_t *block = malloc(sizeof *block + size);
    if (!block) return NULL;
    *block = size;
    memory->live_bytes += size;
    memory->live_blocks++;
    memory->allocations++;
    memset(block + 1, 0xa5, size);
    return block + 1;
}

static void compile_memory_free(void *context, void *pointer, size_t size) {
    compile_memory *memory = context;
    uint64_t *block = (uint64_t *)pointer - 1;
    CHECK_EQUAL(*block, size);
    memory->live_bytes -= size;
    memory->live_blocks--;
    free(block);
}

static void test_arena_storage(void) {
    compile_memory memory = {0};
    ta_allocator allocator = {&memory, compile_memory_alloc, compile_memory_free};
    ta_growable_arena arena;
    ta_growable_arena_init(&arena, &(ta_growable_arena_config){
        sizeof(ta_growable_arena_config), 0, 32, &allocator});
    int failed = 0;
    unsigned char *object = ta_compile_alloc(&arena, 8, &failed);
    CHECK(object != NULL && (uintptr_t)object % 8 == 0);
    for (size_t i = 0; object && i < 8; i++) CHECK_EQUAL(object[i], 0);
    char *empty = ta_compile_copy(&arena, (ta_string_view){NULL, 0}, &failed);
    char *text = ta_compile_copy(&arena, (ta_string_view){"abc", 3}, &failed);
    CHECK(empty && empty[0] == 0);
    CHECK(text && strcmp(text, "abc") == 0);
    CHECK_EQUAL(failed, 0);
    memory.refuse = 1;
    CHECK(ta_compile_alloc(&arena, 64, &failed) == NULL);
    CHECK_EQUAL(failed, 1);
    memory.refuse = 0;
    CHECK(ta_compile_alloc(&arena, 64, &failed) != NULL);
    CHECK_EQUAL(failed, 1); /* later success must not hide the earlier refusal */
    CHECK(text && strcmp(text, "abc") == 0); /* growth leaves earlier storage intact */
    ta_growable_arena_free(&arena);
    CHECK_EQUAL(memory.live_blocks, 0);
    CHECK_EQUAL(memory.live_bytes, 0);
}

static void test_diagnostics_outlive_scratch(void) {
    compile_memory memory = {0};
    ta_allocator allocator = {&memory, compile_memory_alloc, compile_memory_free};
    ta_compile_options options = {0};
    options.size = sizeof options;
    options.alloc = allocator;
    char name[] = "bad.scxml";
    ta_source source = {{name, 9}, {"<wrong/>", 8}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result), TA_ERROR_INVALID);
    memset(name, 'x', 9);
    const ta_diagnostic *diagnostics;
    uint32_t count = ta_compile_diagnostics(result, &diagnostics);
    CHECK(count > 0);
    if (count) {
        CHECK_EQUAL(diagnostics[0].file.length, 9);
        CHECK(memcmp(diagnostics[0].file.pointer, "bad.scxml", 9) == 0);
        CHECK(strstr(diagnostics[0].message.pointer, "root element") != NULL);
    }
    CHECK(memory.live_blocks > 0); /* result storage survives compiler cleanup */
    ta_compile_free(result);
    CHECK_EQUAL(memory.live_blocks, 0);
    CHECK_EQUAL(memory.live_bytes, 0);
}

static void test_xml_arena_refusal(void) {
    /* One-byte regular chunks give every object/copy its own chunk on
     * both pointer widths. Refuse the element and attribute name copies;
     * neither may reach string operations with a NULL pointer. Parser
     * vectors use a separate allocator so their sizes cannot move the
     * two selected arena refusal points. */
    const size_t allowed[] = {1, 3};
    for (size_t i = 0; i < sizeof allowed / sizeof allowed[0]; i++) {
        compile_memory memory = {0};
        compile_memory vectors = {0};
        memory.fail_after = allowed[i];
        ta_allocator allocator = {&memory, compile_memory_alloc, compile_memory_free};
        ta_allocator vector_allocator = {&vectors, compile_memory_alloc, compile_memory_free};
        ta_growable_arena arena;
        ta_growable_arena_init(&arena, &(ta_growable_arena_config){
            sizeof(ta_growable_arena_config), 0, 1, &allocator});
        ta_diagnostics diagnostics = {0};
        diagnostics.arena = &arena;
        ta_vector_init(&diagnostics.list, &vector_allocator, sizeof(ta_diagnostic));
        int failed = 0, aborted = 0;
        const char *text = "<root attribute='value'/>";
        CHECK(ta_xml_parse(&arena, &(ta_xml_parse_request){
            {text, (uint32_t)strlen(text)}, &diagnostics, &vector_allocator,
            "test.xml", NULL, &aborted, &failed, NULL}) == NULL);
        CHECK_EQUAL(failed, 1);
        CHECK_EQUAL(memory.allocations, allowed[i]);
        ta_vector_free(&diagnostics.list);
        ta_growable_arena_free(&arena);
        CHECK_EQUAL(memory.live_blocks, 0);
        CHECK_EQUAL(memory.live_bytes, 0);
        CHECK_EQUAL(vectors.live_blocks, 0);
        CHECK_EQUAL(vectors.live_bytes, 0);
    }
}

typedef struct resolver_fixture {
    int mode; /* 0: sources; 1: structured refusal; 2: status only; 3: location only */
    uint32_t calls;
    ta_growable_arena *scratch;
} resolver_fixture;

/* Deliberately omit the NUL: resolver results are length-delimited views. */
static ta_string_view resolver_copy(const ta_resolve_request *request, const char *text) {
    size_t length = strlen(text);
    char *copy = ta_growable_arena_alloc(request->scratch, length, 1);
    if (copy) memcpy(copy, text, length);
    return (ta_string_view){copy, (uint32_t)length};
}

static ta_status scratch_resolve(void *context, const ta_resolve_request *request,
                                 ta_resolve_result *out) {
    resolver_fixture *fixture = context;
    CHECK(request->scratch != NULL);
    CHECK(out->source.name.pointer == NULL && out->source.text.pointer == NULL);
    CHECK(out->error.message.pointer == NULL && out->error.line == 0 && out->error.column == 0);
    if (fixture->scratch) CHECK(fixture->scratch == request->scratch);
    fixture->scratch = request->scratch;
    fixture->calls++;
    if (fixture->mode == 2) return TA_ERROR_INVALID;
    if (fixture->mode == 1 || fixture->mode == 3) {
        out->source.name = resolver_copy(request, "sources/reader.py");
        out->error.line = 7;
        out->error.column = 11;
        if (fixture->mode == 1)
            out->error.message = resolver_copy(request, "name %s is not allowed");
        return TA_ERROR_INVALID;
    }
    static const test_file files[] = {
        {"data.txt", "41"}, {"script.js", "x = 7;"},
        {"child.scxml", "<scxml name='child' initial='done'><final id='done'/></scxml>"},
        {NULL, NULL}};
    for (const test_file *file = files; file->name; file++)
        if (request->source.length == strlen(file->name) &&
            memcmp(request->source.pointer, file->name, request->source.length) == 0) {
            out->source.name = resolver_copy(request, file->name);
            out->source.text = resolver_copy(request, file->text);
            return out->source.name.pointer && out->source.text.pointer ? TA_OK : TA_ERROR_NO_MEMORY;
        }
    return TA_ERROR_INVALID;
}

static void test_resolver_scratch(void) {
    resolver_fixture fixture = {0};
    compile_memory memory = {0};
    ta_compile_options options = {0};
    options.size = sizeof options;
    options.alloc = (ta_allocator){&memory, compile_memory_alloc, compile_memory_free};
    options.resolve = scratch_resolve;
    options.resolve_context = &fixture;
    const char *text = "<scxml datamodel='ecmascript' initial='ready'>"
                       "<datamodel><data id='x' src='data.txt'/></datamodel>"
                       "<state id='ready'><onentry><script src='script.js'/></onentry>"
                       "<invoke src='child.scxml'/></state></scxml>";
    ta_source source = {{"parent.scxml", 12}, {text, (uint32_t)strlen(text)}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result), TA_OK);
    CHECK_EQUAL(fixture.calls, 3);
    ta_string_view bytes = ta_compile_image(result);
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image), TA_OK);
    CHECK(ta_image_chart_by_name(&image, (ta_string_view){"child", 5}) != TA_NIL);
    int data_found = 0, script_found = 0;
    for (uint32_t i = 0; i < ta_image_expression_count(&image, 0); i++) {
        ta_expression_info expression = {0};
        CHECK_EQUAL(ta_image_expression(&image, (ta_chart_item){0, i}, &expression), TA_OK);
        if (expression.source.length == 2 && memcmp(expression.source.pointer, "41", 2) == 0)
            data_found = 1;
        if (expression.source.length == 6 && memcmp(expression.source.pointer, "x = 7;", 6) == 0)
            script_found = 1;
    }
    CHECK(data_found && script_found); /* compiler scratch has already been freed */
    ta_compile_free(result);
    CHECK_EQUAL(memory.live_blocks, 0);
    CHECK_EQUAL(memory.live_bytes, 0);
}

static void test_resolver_errors(void) {
    /* Both entry points must preserve error views after scratch cleanup. */
    for (uint32_t manifest = 0; manifest < 2; manifest++) {
        for (int mode = 1; mode <= 3; mode++) {
            resolver_fixture fixture = {0};
            fixture.mode = mode;
            compile_memory memory = {0};
            ta_compile_options options = {0};
            options.size = sizeof options;
            options.alloc = (ta_allocator){&memory, compile_memory_alloc, compile_memory_free};
            options.resolve = scratch_resolve;
            options.resolve_context = &fixture;
            const char *text = manifest
                ? "<system><chart src='reader.py'/></system>"
                : "<scxml initial='ready'><state id='ready'><onentry>"
                  "<script src='reader.py'/></onentry></state></scxml>";
            ta_source source = {{"parent.xml", 10}, {text, (uint32_t)strlen(text)}};
            ta_compile_result *result = NULL;
            CHECK_EQUAL(manifest ? ta_compile_system(&options, &source, &result)
                                 : ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                        TA_ERROR_INVALID);
            CHECK_EQUAL(fixture.calls, 1);
            const ta_diagnostic *diagnostic;
            CHECK_EQUAL(ta_compile_diagnostics(result, &diagnostic), 1);
            CHECK_EQUAL(diagnostic[0].severity, TA_DIAGNOSTIC_ERROR);
            CHECK_EQUAL(diagnostic[0].line, mode != 2 ? 7 : 0);
            CHECK_EQUAL(diagnostic[0].column, mode != 2 ? 11 : 0);
            const char *file = mode != 2 ? "sources/reader.py" : "reader.py";
            const char *message = mode == 1 ? "name %s is not allowed" : "cannot resolve src";
            CHECK_EQUAL(diagnostic[0].file.length, strlen(file));
            CHECK(memcmp(diagnostic[0].file.pointer, file, strlen(file)) == 0);
            CHECK_EQUAL(diagnostic[0].message.length, strlen(message));
            CHECK(memcmp(diagnostic[0].message.pointer, message, strlen(message)) == 0);
            ta_compile_free(result);
            CHECK_EQUAL(memory.live_blocks, 0);
            CHECK_EQUAL(memory.live_bytes, 0);
        }
    }
}

static const char *CHART =
    "<?xml version='1.0'?>\n"
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' version='1.0' datamodel='ecmascript'\n"
    "       initial='p' name='demo'>\n"
    "  <datamodel><data id='x' expr='0'/><data id='y'>[1, 2]</data></datamodel>\n"
    "  <parallel id='p'>\n"
    "    <state id='a' initial='a2'>\n"
    "      <onentry><raise event='go.now'/><log label='hi' expr='x'/></onentry>\n"
    "      <onexit><assign location='x' expr='x + 1'/></onexit>\n"
    "      <state id='a1'><transition event='go' target='a2'/></state>\n"
    "      <state id='a2'>\n"
    "        <transition event='error.* go.later' cond='x &gt; 1' target='a1'>\n"
    "          <if cond='x == 1'><raise event='one'/><elseif cond='x == 2'/><raise event='two'/>\n"
    "          <else/><raise event='many'/></if>\n"
    "          <foreach array='y' item='i' index='j'><send event='item' "
    "target='#_parent'/></foreach>\n"
    "        </transition>\n"
    "      </state>\n"
    "      <history id='h' type='deep'><transition target='a1'/></history>\n"
    "    </state>\n"
    "    <state id='b'>\n"
    "      <transition target='done' cond='true'/>\n"
    "      <transition event='*' type='internal'/>\n"
    "      <invoke id='w' src='worker.scxml'><param name='n' expr='x'/></invoke>\n"
    "      <invoke id='inl'><content><scxml initial='z'><final "
    "id='z'/></scxml></content></invoke>\n"
    "    </state>\n"
    "  </parallel>\n"
    "  <final id='done'><donedata><param name='r' expr='x'/></donedata></final>\n"
    "</scxml>\n";

static const test_file FILES[] = {{"worker.scxml",
                                   "<scxml xmlns='http://www.w3.org/2005/07/scxml' initial='w'>"
                                   "<state id='w'><transition event='stop' target='f'/></state>"
                                   "<final id='f'/></scxml>"},
                                  {NULL, NULL}};

static uint32_t sid_of(const ta_image *image, uint32_t chart, const char *id) {
    ta_string_view s = {id, (uint32_t)strlen(id)};
    return ta_image_state_by_name(image, chart, s);
}

static int name_matches(const ta_image_view *view, uint32_t lo, uint32_t hi, const char *name) {
    int exact;
    uint32_t e = ta_event_name_lookup(view, name, (uint32_t)strlen(name), &exact);
    return lo <= e && e < hi;
}

static void test_structure(void) {
    size_t length;
    void *bytes = compile_chart("demo.scxml", CHART, FILES, &length, 0);
    CHECK(bytes != NULL);
    if (!bytes) return;
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){bytes, length}, &image), TA_OK);
    const ta_image_view *view = ta_image_view_of(&image);
    CHECK_EQUAL(view->chart_count, 3); /* demo, worker (linked), inline */
    ta_string_view datamodel = ta_image_chart_datamodel(&image, 0);
    CHECK(datamodel.length == 10 && memcmp(datamodel.pointer, "ecmascript", 10) == 0);
    CHECK_EQUAL(ta_image_chart_by_name(&image, (ta_string_view){"demo", 4}), 0);
    CHECK_EQUAL(ta_image_chart_by_name(&image, (ta_string_view){"worker.scxml", 12}), 1);

    const ta_chart_record *chart = &view->charts[0];
    const ta_state_record *state = ta_chart_states(view, chart);
    /* document order: root, p, a, a1, a2, h, b, done */
    CHECK_EQUAL(chart->state_count, 8);
    uint32_t p = sid_of(&image, 0, "p"), a = sid_of(&image, 0, "a"), a1 = sid_of(&image, 0, "a1");
    uint32_t a2 = sid_of(&image, 0, "a2"), h = sid_of(&image, 0, "h"), b = sid_of(&image, 0, "b");
    uint32_t done = sid_of(&image, 0, "done");
    CHECK_EQUAL(p, 1);
    CHECK_EQUAL(a, 2);
    CHECK_EQUAL(a1, 3);
    CHECK_EQUAL(a2, 4);
    CHECK_EQUAL(h, 5);
    CHECK_EQUAL(b, 6);
    CHECK_EQUAL(done, 7);
    CHECK_EQUAL(state[0].kind, TA_STATE_COMPOUND);
    CHECK_EQUAL(state[p].kind, TA_STATE_PARALLEL);
    CHECK_EQUAL(state[a].kind, TA_STATE_COMPOUND);
    CHECK_EQUAL(state[a1].kind, TA_STATE_ATOMIC);
    CHECK_EQUAL(state[h].kind, TA_STATE_HISTORY_DEEP);
    CHECK_EQUAL(state[done].kind, TA_STATE_FINAL);
    CHECK_EQUAL(state[p].end, done);
    CHECK_EQUAL(state[a].end, b);
    CHECK_EQUAL(state[a1].depth, 3);
    CHECK_EQUAL(chart->max_depth, 3);
    CHECK(state[b].flags & TA_STATE_FLAG_HAS_EVENTLESS_TRANSITIONS);
    CHECK(view->u32[chart->eventless_mask] & (1u << b));
    CHECK(state[done].donedata != TA_NIL);
    CHECK_EQUAL(chart->data_count, 2);
    CHECK_EQUAL(chart->max_foreach, 1);
    CHECK(chart->history_word_count >= 1);

    /* initial transitions */
    const ta_transition_record *transition_record = ta_chart_transitions(view, chart);
    const ta_transition_record *ri = &transition_record[state[0].initial];
    CHECK(ri->flags & TA_TRANSITION_FLAG_INITIAL);
    CHECK_EQUAL(ri->domain, 0);
    CHECK_EQUAL(view->u32[ri->targets_offset], p);
    CHECK_EQUAL(view->u32[transition_record[state[a].initial].targets_offset], a2);
    CHECK_EQUAL(transition_record[state[h].initial].domain, a);

    /* a2's transition: two descriptors, cond, LCCA domain = a */
    const ta_transition_record *transition = &transition_record[state[a2].first_transition];
    CHECK_EQUAL(transition->event_count, 2);
    CHECK(transition->condition != TA_NIL);
    CHECK_EQUAL(transition->domain, a);
    CHECK(transition->action != TA_NIL);
    uint32_t lo0 = view->u32[transition->events_offset],
             hi0 = view->u32[transition->events_offset + 1];
    uint32_t lo1 = view->u32[transition->events_offset + 2],
             hi1 = view->u32[transition->events_offset + 3];
    CHECK(name_matches(view, lo0, hi0, "error.execution"));
    CHECK(name_matches(view, lo0, hi0, "error.anything.at.all"));
    CHECK(!name_matches(view, lo0, hi0, "errors"));
    CHECK(name_matches(view, lo1, hi1, "go.later"));
    CHECK(name_matches(view, lo1, hi1, "go.later.still"));
    CHECK(!name_matches(view, lo1, hi1, "go"));
    /* b: eventless external transition to done -> domain root; '*' internal targetless */
    const ta_transition_record *transitions_b = &transition_record[state[b].first_transition];
    CHECK_EQUAL(transitions_b[0].event_count, 0);
    CHECK_EQUAL(transitions_b[0].domain, 0);
    CHECK_EQUAL(transitions_b[1].domain, TA_NIL);
    CHECK(transitions_b[1].flags & TA_TRANSITION_FLAG_INTERNAL);
    CHECK(name_matches(view, view->u32[transitions_b[1].events_offset],
                       view->u32[transitions_b[1].events_offset + 1], "whatever"));

    /* done.state.<id> name ids exist for compound/parallel states */
    ta_string_view dn = ta_image_event_name(&image, state[a].done_event);
    CHECK(dn.length == 12 && memcmp(dn.pointer, "done.state.a", 12) == 0);

    /* invokes: linked src chart, inline chart, static id slots */
    CHECK_EQUAL(chart->invoke_count, 2);
    const ta_invoke_record *invoke = &view->invokes[chart->first_invoke];
    CHECK_EQUAL(invoke[0].state, b);
    CHECK_EQUAL(invoke[0].source_chart, 1);
    CHECK(invoke[0].capture != TA_NIL);
    CHECK_EQUAL(invoke[1].source_chart, 2);
    CHECK_EQUAL(view->charts[2].state_count, 2);

    /* sends: #_parent target */
    CHECK_EQUAL(chart->send_count, 1);
    CHECK_EQUAL(view->sends[chart->first_send].target_kind, TA_SEND_TARGET_PARENT);

    /* bytecode of onentry: BLOCK end RAISE <go.now> LOG ... END */
    const uint32_t *code = view->code;
    uint32_t pc = state[a].onentry;
    CHECK_EQUAL(code[pc], TA_OPCODE_BLOCK);
    CHECK_EQUAL(code[pc + 2], TA_OPCODE_RAISE);
    ta_string_view rn = ta_image_event_name(&image, code[pc + 3]);
    CHECK(rn.length == 6 && memcmp(rn.pointer, "go.now", 6) == 0);
    CHECK_EQUAL(code[pc + 4], TA_OPCODE_LOG);

    /* expressions carry their kind and source */
    ta_expression_info expression_info;
    CHECK_EQUAL(
        ta_image_expression(&image, (ta_chart_item){0, transition->condition}, &expression_info),
        TA_OK);
    CHECK_EQUAL(expression_info.kind, TA_EXPRESSION_CONDITION);
    CHECK(expression_info.source.length == 5 &&
          memcmp(expression_info.source.pointer, "x > 1", 5) == 0);
    ta_data_info data_info;
    CHECK_EQUAL(ta_image_data(&image, (ta_chart_item){0, 1}, &data_info), TA_OK);
    CHECK(data_info.id.length == 1 && data_info.id.pointer[0] == 'y');
    CHECK_EQUAL(
        ta_image_expression(&image, (ta_chart_item){0, data_info.expression}, &expression_info),
        TA_OK);
    CHECK_EQUAL(expression_info.kind, TA_EXPRESSION_CONTENT);
    CHECK(expression_info.source.length == 6 &&
          memcmp(expression_info.source.pointer, "[1, 2]", 6) == 0);
    free(bytes);
}

static void test_errors(void) {
    CHECK(compile_error_contains("<scxml><state id='a'><transition target='nope'/></state></scxml>",
                                 "unknown state id"));
    CHECK(compile_error_contains("<scxml><state id='a'></scxml>", "XML"));
    CHECK(compile_error_contains("<scxml><state id='a'/><state id='a'/></scxml>", "duplicate"));
    CHECK(compile_error_contains("<scxml><state id='a'><onentry><bogus/></onentry></state></scxml>",
                                 "unknown executable"));
    CHECK(compile_error_contains("<scxml><state id='a'><onentry><send event='e' delay='5 parsecs'/>"
                                 "</onentry></state></scxml>",
                                 "invalid delay"));
    CHECK(compile_error_contains("<foo/>", "root element"));
    CHECK(compile_error_contains("<scxml/>", "at least one state"));
    CHECK(compile_error_contains(
        "<scxml><state id='a'><invoke src='missing.scxml'/></state></scxml>", "src"));
    CHECK(compile_error_contains(
        "<scxml><state id='a'><history id='h'/><state id='b'/></state></scxml>", "default"));
}

/* The document's structure: what SCXML does not allow is refused, never
 * skipped or resolved by letting one side win. */
static void test_structure_is_checked(void) {
    static const struct {
        const char *document, *message;
    } cases[] = {
        {"<scxml><state id='a'><transtion target='a'/></state></scxml>", "unknown element <transtion>"},
        {"<scxml><state id='a'><raise event='e'/></state></scxml>", "<raise> is not allowed in <state>"},
        {"<scxml><state id='a'><donedata/></state></scxml>", "<donedata> is not allowed in <state>"},
        {"<scxml><final id='f'><donedata/><donedata/></final></scxml>", "at most one <donedata>"},
        {"<scxml><state id='a'><onentry><send event='e' delay='1s' delayexpr='x'/></onentry></state></scxml>",
         "<send> has both delay and delayexpr"},
        {"<scxml><state id='a'><onentry><send event='e' type='a' typeexpr='x'/></onentry></state></scxml>",
         "<send> has both type and typeexpr"},
        {"<scxml><state id='a'><invoke src='x' srcexpr='y'/></state></scxml>", "<invoke> has both src and srcexpr"},
        {"<scxml><state id='a'><invoke type='t' src='s' id='i' idlocation='l'/></state></scxml>",
         "<invoke> has both id and idlocation"},
        {"<scxml><state id='a'><onentry><cancel sendid='a' sendidexpr='b'/></onentry></state></scxml>",
         "<cancel> has both sendid and sendidexpr"},
        {"<scxml><state id='a'><onentry><send event='e'><param name='p' expr='1' location='x'/></send>"
         "</onentry></state></scxml>",
         "<param> has both expr and location"},
        {"<scxml><datamodel><data id='d' expr='1'>2</data></datamodel><state id='a'/></scxml>",
         "<data> has both an attribute and content"},
        {"<scxml><state id='a'><onentry><assign location='x' expr='1'>2</assign></onentry></state></scxml>",
         "<assign> has both an attribute and content"},
        {"<scxml><script src='x.js'>var y;</script><state id='a'/></scxml>", "<script> has both an attribute"},
        {"<scxml><datamodel><data id='d'/><data id='d'/></datamodel><state id='a'/></scxml>", "declared twice"},
        {"<scxml><state id='a'><invoke id='i' type='t' src='s'/><invoke id='i' type='t' src='s'/></state></scxml>",
         "<invoke id='i'> is used twice"},
        {"<scxml><state id='a'><history id='h' type='Deep'><transition target='b'/></history>"
         "<state id='b'/></state></scxml>",
         "invalid history type 'Deep'"},
        {"<scxml><state id='a'><history id='h'><transition target='b'/><transition target='b'/></history>"
         "<state id='b'/></state></scxml>",
         "at most one <transition>"},
        {"<scxml><state id='a'><initial><transition event='e' target='b'/></initial><state id='b'/></state></scxml>",
         "has no cond or event"},
        {"<scxml><state id='a'><invoke type='t' src='s' autoforward='yes'/></state></scxml>", "invalid autoforward"},
        {"<scxml><state id='a'><onentry><send event='a b'/></onentry></state></scxml>", "has no spaces"},
        {"<scxml><state id='a' initial='b'/><state id='b'/></scxml>", "an atomic <state> has no initial"},
        {"<scxml version='2.0'><state id='a'/></scxml>", "version '2.0'"},
        {"<scxml xmlns='urn:other'><state id='a'/></scxml>", "not in the SCXML namespace"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int found = compile_error_contains(cases[i].document, cases[i].message);
        CHECK(found);
        if (!found) fprintf(stderr, "  no \"%s\" for %s\n", cases[i].message, cases[i].document);
    }
    /* an attribute SCXML does not define is a warning: the chart compiles */
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    static const char text[] = "<scxml><state id='a' colour='red' x:note='hers' xmlns:x='urn:x'/></scxml>";
    ta_source source = {{"warn.scxml", 10}, {text, sizeof text - 1}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result), TA_OK);
    const ta_diagnostic *diagnostic;
    CHECK_EQUAL(ta_compile_diagnostics(result, &diagnostic), 1u); /* colour; x:note is its namespace's */
    CHECK(diagnostic[0].severity == TA_DIAGNOSTIC_WARNING &&
          strstr(diagnostic[0].message.pointer, "<state> has no attribute 'colour'") != NULL);
    ta_compile_free(result);
}

/* Diagnostics come by file, then line and column, whatever order the
 * compiler found them in (it checks structure after attributes). */
static void test_diagnostics_sorted(void) {
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    static const char text[] = "<scxml>\n"
                               "  <state id='a'>\n"
                               "    <transtion/>\n"
                               "  </state>\n"
                               "  <history id='h'/>\n"
                               "  <state id='b' colour='red'/>\n"
                               "</scxml>";
    ta_source source = {{"order.scxml", 11}, {text, sizeof text - 1}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result), TA_ERROR_INVALID);
    const ta_diagnostic *diagnostic;
    uint32_t count = ta_compile_diagnostics(result, &diagnostic);
    CHECK(count >= 3);
    for (uint32_t i = 1; i < count; i++)
        CHECK(diagnostic[i - 1].line < diagnostic[i].line ||
              (diagnostic[i - 1].line == diagnostic[i].line && diagnostic[i - 1].column <= diagnostic[i].column));
    ta_compile_free(result);
}

/* An expression written twice keeps each place: <data> listings and
 * error.execution name the line of the one that ran. */
static void test_expression_positions(void) {
    static const char text[] = "<scxml datamodel='ecmascript'><datamodel>\n"
                               "  <data id='total' expr='0'/>\n"
                               "  <data id='attempts' expr='0'/>\n"
                               "</datamodel><state id='open'/></scxml>";
    size_t length;
    void *bytes = compile_chart("order.scxml", text, NULL, &length, 0);
    CHECK(bytes != NULL);
    if (!bytes) return;
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){bytes, length}, &image), TA_OK);
    const ta_image_view *view = ta_image_view_of(&image);
    const ta_chart_record *chart = &view->charts[0];
    CHECK_EQUAL(chart->data_count, 2);
    uint32_t first = view->data[chart->first_data].expression, second = view->data[chart->first_data + 1].expression;
    CHECK(first != second);
    CHECK_EQUAL(view->expressions[chart->first_expression + first].line, 2);
    CHECK_EQUAL(view->expressions[chart->first_expression + second].line, 3);
    free(bytes);
}

/* Where an error is reported: the start of the element it is about (these
 * cases come from the tests of the SCXML codec tinyactors-scxml held). */
#define NS "xmlns=\"http://www.w3.org/2005/07/scxml\""
typedef struct position_case {
    const char *document;
    const char *message; /* a part of the error's message */
    uint32_t line, column;
} position_case;

static const position_case POSITION_CASES[] = {
    {"<scxml " NS ">\n  <state>\n</scxml>", "mismatched end tag", 3, 1},
    {"<other/>", "root element", 1, 1},
    {"<scxml " NS "><state><onentry><bogus/></onentry></state></scxml>", "unknown executable", 1,
     64},
    {"<scxml " NS "><state><onentry><raise/></onentry></state></scxml>", "requires 'event'", 1, 64},
    {"<scxml " NS "><state><onentry><send event=\"a\" eventexpr=\"b\"/></onentry></state></scxml>",
     "both event and eventexpr", 1, 64},
    {"<scxml " NS "><state><transition type=\"sideways\"/></state></scxml>",
     "invalid transition type", 1, 55},
    {"<scxml " NS "><state><onentry><if cond=\"c\"><else/><elseif cond=\"d\"/></if></onentry>"
     "</state></scxml>",
     "<elseif> after <else>", 1, 84},
    {"<scxml " NS "><datamodel><data id=\"x\" src=\"file:missing\"/></datamodel><final/></scxml>",
     "requires a resolver", 1, 59},
    {"<scxml " NS " name=\"c\">\n  <state id=\"idle\">\n    <transition event=\"go\" "
     "target=\"idel\"/>\n  </state>\n</scxml>",
     "unknown state id 'idel'", 3, 5},
    {"<scxml " NS " name=\"c\">\n  <state id=\"a\"/>\n  <state id=\"a\"/>\n</scxml>",
     "duplicate state id", 3, 3},
    {"<scxml " NS " name=\"c\">\n  <state id=\"s\">\n    <onentry><send event=\"e\" "
     "delay=\"soon\"/></onentry>\n  </state>\n</scxml>",
     "invalid delay", 3, 14},
};

static void test_error_positions(void) {
    for (size_t i = 0; i < sizeof POSITION_CASES / sizeof POSITION_CASES[0]; i++) {
        const position_case *item = &POSITION_CASES[i];
        ta_compile_options options;
        memset(&options, 0, sizeof options);
        options.size = sizeof options;
        ta_source source = {{"bad.scxml", 9}, {item->document, (uint32_t)strlen(item->document)}};
        ta_compile_result *result = NULL;
        CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                    TA_ERROR_INVALID);
        const ta_diagnostic *diagnostic;
        uint32_t count = ta_compile_diagnostics(result, &diagnostic);
        int found = 0;
        for (uint32_t k = 0; k < count; k++) {
            char message[256];
            snprintf(message, sizeof message, "%.*s", (int)diagnostic[k].message.length,
                     diagnostic[k].message.pointer);
            if (diagnostic[k].severity == TA_DIAGNOSTIC_ERROR && strstr(message, item->message) &&
                diagnostic[k].line == item->line && diagnostic[k].column == item->column)
                found = 1;
        }
        if (!found) print_diagnostics(result);
        CHECK(found);
        ta_compile_free(result);
    }
}

/* Copies `text` to `p` and answers the end, for documents sized up front. */
static char *append(char *p, const char *text) {
    size_t length = strlen(text);
    memcpy(p, text, length);
    return p + length;
}

/* A growable string for generated documents. */
static char *repeat_document(const char *head, const char *unit, int n, const char *mid,
                             const char *unit2, int n2, const char *tail) {
    size_t length = strlen(head) + strlen(unit) * (size_t)n + strlen(mid) +
                    strlen(unit2) * (size_t)n2 + strlen(tail) + 1;
    char *d = (char *)malloc(length), *p = d;
    p = append(p, head);
    for (int i = 0; i < n; i++)
        p = append(p, unit);
    p = append(p, mid);
    for (int i = 0; i < n2; i++)
        p = append(p, unit2);
    p = append(p, tail);
    *p = '\0';
    return d;
}

static int compiles(const char *document) {
    size_t length;
    void *b = compile_chart("gen.scxml", document, NULL, &length, 1);
    free(b);
    return b != NULL;
}

/* An actor's instance must fit one slab page (4096 B): a chart asking for
 * more can never spawn, so the compiler refuses it and names the chart and
 * the limit. 480 invokes fit; 500 do not. */
static void test_instance_limit(void) {
    char *d = repeat_document("<scxml name='wide'>",
                              "<state><invoke type='svc' src='svc://x'/></state>", 480, "", "",
                              0, "</scxml>");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml name='wide'>",
                        "<state><invoke type='svc' src='svc://x'/></state>", 500, "", "", 0,
                        "</scxml>");
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    ta_source source = {{"wide.scxml", 10}, {d, (uint32_t)strlen(d)}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                TA_ERROR_INVALID);
    const ta_diagnostic *diagnostic;
    uint32_t count = ta_compile_diagnostics(result, &diagnostic);
    int found = 0;
    for (uint32_t i = 0; i < count; i++) {
        char message[512];
        snprintf(message, sizeof message, "%.*s", (int)diagnostic[i].message.length,
                 diagnostic[i].message.pointer);
        if (diagnostic[i].severity == TA_DIAGNOSTIC_ERROR && strstr(message, "wide") &&
            strstr(message, "4096") && strstr(message, "slab page"))
            found = 1;
    }
    CHECK(found);
    if (!found) print_diagnostics(result);
    ta_compile_free(result);
    free(d);
}

/* An invoke id and a generated "<stateid>.<serial>" id must leave room for
 * "done.invoke." in core's 1024-byte scratch: the compiler refuses a chart
 * over the limit and names the chart and the limit. */
static void test_invoke_id_limit(void) {
    char *d = repeat_document("<scxml name='ids'><state id='s'><invoke id='", "a", 1012,
                              "' type='svc' src='svc://x'/></state></scxml>", "", 0, "");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml name='ids'><state id='s'><invoke id='", "a", 1013,
                        "' type='svc' src='svc://x'/></state></scxml>", "", 0, "");
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    ta_source source = {{"ids.scxml", 9}, {d, (uint32_t)strlen(d)}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                TA_ERROR_INVALID);
    const ta_diagnostic *diagnostic;
    uint32_t count = ta_compile_diagnostics(result, &diagnostic);
    int found = 0;
    for (uint32_t i = 0; i < count; i++) {
        char message[512];
        snprintf(message, sizeof message, "%.*s", (int)diagnostic[i].message.length,
                 diagnostic[i].message.pointer);
        if (diagnostic[i].severity == TA_DIAGNOSTIC_ERROR && strstr(message, "ids") &&
            strstr(message, "1012") && strstr(message, "invoke id"))
            found = 1;
    }
    CHECK(found);
    if (!found) print_diagnostics(result);
    ta_compile_free(result);
    free(d);
    /* a state id of 1001 bytes leaves room for the dot and 10 serial digits */
    d = repeat_document("<scxml name='ids'><state id='", "s", 1001,
                        "'><invoke type='svc' src='svc://x'/></state></scxml>", "", 0, "");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml name='ids'><state id='", "s", 1002,
                        "'><invoke type='svc' src='svc://x'/></state></scxml>", "", 0, "");
    result = NULL;
    source = (ta_source){{"ids.scxml", 9}, {d, (uint32_t)strlen(d)}};
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                TA_ERROR_INVALID);
    count = ta_compile_diagnostics(result, &diagnostic);
    found = 0;
    for (uint32_t i = 0; i < count; i++) {
        char message[512];
        snprintf(message, sizeof message, "%.*s", (int)diagnostic[i].message.length,
                 diagnostic[i].message.pointer);
        if (diagnostic[i].severity == TA_DIAGNOSTIC_ERROR && strstr(message, "ids") &&
            strstr(message, "1012") && strstr(message, "state id"))
            found = 1;
    }
    CHECK(found);
    if (!found) print_diagnostics(result);
    ta_compile_free(result);
    free(d);
}

/* Nesting and count limits: rejected with a diagnostic, never wrapped
 * around or recursed into. */
static void test_limits(void) {
    char *d;
    /* <if>/<foreach> nesting: TA_COMPILE_MAX_CONTENT_NESTING levels */
    d = repeat_document("<scxml><state id='a'><onentry>", "<if cond='c'>", 64, "<raise event='e'/>",
                        "</if>", 64, "</onentry></state></scxml>");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml><state id='a'><onentry>", "<if cond='c'>", 65, "", "</if>", 65,
                        "</onentry></state></scxml>");
    CHECK(compile_error_contains(d, "<if> nested too deep"));
    free(d);
    d = repeat_document("<scxml><state id='a'><onentry>",
                        "<foreach array='a' item='i'><if cond='c'>", 33, "", "</if></foreach>", 33,
                        "</onentry></state></scxml>");
    CHECK(compile_error_contains(d, "nested too deep"));
    free(d);
    d = repeat_document("<scxml><state id='a'><onentry>",
                        "<foreach array='a' item='i'><if cond='c'>", 32, "", "</if></foreach>", 32,
                        "</onentry></state></scxml>");
    CHECK(compiles(d));
    free(d);
    /* state nesting: 200 levels below <scxml> */
    d = repeat_document("<scxml>", "<state>", 200, "", "</state>", 200, "</scxml>");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml>", "<state>", 201, "", "</state>", 201, "</scxml>");
    CHECK(compile_error_contains(d, "state nesting too deep"));
    free(d);
    /* descriptor and target lists are stored with 16-bit counts */
    d = repeat_document("<scxml><state id='a'><transition event='", "e ", 65535, "' target='a'/>",
                        "", 0, "</state></scxml>");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml><state id='a'><transition event='", "e ", 65536, "' target='a'/>",
                        "", 0, "</state></scxml>");
    CHECK(compile_error_contains(d, "more than 65535 event descriptors"));
    free(d);
    d = repeat_document("<scxml><parallel id='p'><state id='a'/><state id='b'/></parallel>"
                        "<state id='t'><transition event='go' target='",
                        "a b ", 32768, "'/>", "", 0, "</state></scxml>");
    CHECK(compile_error_contains(d, "more than 65535 targets"));
    free(d);
    /* event names: at most 64 dot-separated parts (every prefix is stored) */
    d = repeat_document("<scxml><state id='a'><transition event='e", ".x", 63, "' target='a'/>", "",
                        0, "</state></scxml>");
    CHECK(compiles(d));
    free(d);
    d = repeat_document("<scxml><state id='a'><onentry><raise event='e", ".x", 64, "'/></onentry>",
                        "", 0, "</state></scxml>");
    CHECK(compile_error_contains(d, "more than 64 dot-separated parts"));
    free(d);
    /* an error on every line: a bounded list of diagnostics */
    d = repeat_document("<scxml>", "<state id='a'/>\n", 1000, "", "", 0, "</scxml>");
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    ta_source source = {{"dup.scxml", 9}, {d, (uint32_t)strlen(d)}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result),
                TA_ERROR_INVALID);
    const ta_diagnostic *diagnostic;
    CHECK_EQUAL(ta_compile_diagnostics(result, &diagnostic), 200);
    CHECK(diagnostic[198].severity == TA_DIAGNOSTIC_ERROR && diagnostic[198].line == 200);
    CHECK(diagnostic[199].severity == TA_DIAGNOSTIC_NOTE && diagnostic[199].message.length > 0 &&
          memcmp(diagnostic[199].message.pointer, "too many diagnostics", 20) == 0);
    ta_compile_free(result);
    free(d);
}

/* Inline documents nested beyond what fits a 256-byte chart name still get
 * a chart each (a truncated name used to alias the deeper ones). */
static void test_deep_inline_documents(void) {
    char *d = repeat_document("<scxml>", "<state><invoke><content><scxml>", 60, "<final id='z'/>",
                              "</scxml></content></invoke></state>", 60, "</scxml>");
    size_t length;
    void *b =
        compile_chart("a-long-source-name-for-the-inline-documents.scxml", d, NULL, &length, 0);
    CHECK(b != NULL);
    if (b) {
        ta_image image;
        CHECK_EQUAL(ta_image_open((ta_bytes){b, length}, &image), TA_OK);
        const ta_image_view *view = ta_image_view_of(&image);
        CHECK_EQUAL(view->chart_count, 61);
        CHECK_EQUAL(view->invoke_count, 60);
        for (uint32_t i = 0; i < view->invoke_count; i++) /* chart i invokes chart i + 1 */
            CHECK_EQUAL(view->invokes[i].source_chart, i + 1);
    }
    free(b);
    free(d);
}

/* Prefixes and default namespaces are scoped per element. */
static void test_namespaces(void) {
    const char *document =
        "<s:scxml xmlns:s='http://www.w3.org/2005/07/scxml' xmlns='urn:other' initial='a'>"
        "<s:state id='a'><s:onentry><foo xmlns:s='urn:shadow'><s:raise event='x'/></foo>"
        "<s:raise event='y'/></s:onentry><s:transition event='x' target='b'/></s:state>"
        "<s:state id='b' xmlns='http://www.w3.org/2005/07/scxml'><state id='b1'/>"
        "<state xmlns='' id='b2'/><s:final id='b3' xmlns:s='urn:x'/></s:state>"
        "<s:final id='f'/><state id='other'/></s:scxml>";
    size_t length;
    void *b = compile_chart("ns.scxml", document, NULL, &length, 1);
    CHECK(b != NULL);
    if (!b) return;
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){b, length}, &image), TA_OK);
    CHECK_EQUAL(ta_image_state_count(&image, 0), 6); /* root a b b1 b2 f */
    CHECK(sid_of(&image, 0, "b2") != TA_NIL);
    CHECK_EQUAL(sid_of(&image, 0, "b3"), TA_NIL);    /* s: rebound to urn:x */
    CHECK_EQUAL(sid_of(&image, 0, "other"), TA_NIL); /* the default namespace is urn:other */
    const ta_image_view *view = ta_image_view_of(&image);
    const ta_chart_record *chart = &view->charts[0];
    uint32_t raises = 0;
    for (uint32_t p = chart->first_code; p < chart->first_code + chart->code_count;
         p += ta_opcode_length[view->code[p]])
        raises += view->code[p] == TA_OPCODE_RAISE;
    CHECK_EQUAL(raises, 1); /* <s:raise event='x'/> inside <foo> is foreign */
    free(b);
}

/* Generated ids: the smallest free _ta_s<k> with k >= the state's index. */
static void test_generated_ids(void) {
    const char *document = "<scxml><state/><state id='_ta_s2'/><state/><state id='_ta_s1'/><state/>"
                           "<state id='_ta_s6'/><state/></scxml>";
    size_t length;
    void *b = compile_chart("ids.scxml", document, NULL, &length, 0);
    CHECK(b != NULL);
    if (!b) return;
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){b, length}, &image), TA_OK);
    static const char *const want[] = {"",       "_ta_s3", "_ta_s2", "_ta_s4",
                                       "_ta_s1", "_ta_s5", "_ta_s6", "_ta_s7"};
    for (uint32_t i = 0; i < 8; i++) {
        ta_string_view n = ta_image_state_name(&image, 0, i);
        CHECK(n.length == strlen(want[i]) && memcmp(n.pointer, want[i], n.length) == 0);
    }
    free(b);
}

/* The host's abort flag stops a compile: before it starts, from inside it
 * (here: set by the resolver), and is ignored when `size` does not cover it. */
static volatile int abort_now;
static ta_status abort_resolve(void *context, const ta_resolve_request *request, ta_resolve_result *out) {
    abort_now = 1;
    return test_resolve(context, request, out);
}

static ta_status compile_with_flag(uint32_t size, ta_resolve_function resolve, const char *document,
                                   ta_compile_result **result) {
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = size;
    options.resolve = resolve;
    options.resolve_context = (void *)FILES;
    options.abort_flag = &abort_now;
    ta_source source = {{"demo.scxml", 10}, {document, (uint32_t)strlen(document)}};
    return ta_compile_charts(&options, (ta_source_list){&source, 1}, result);
}

static void test_abort(void) {
    ta_compile_result *result = NULL;
    const ta_diagnostic *diagnostic;
    abort_now = 1;
    CHECK_EQUAL(compile_with_flag(sizeof(ta_compile_options), test_resolve, CHART, &result),
                TA_ERROR_ABORTED);
    CHECK_EQUAL(ta_compile_image(result).length, 0);
    CHECK_EQUAL(ta_compile_diagnostics(result, &diagnostic), 1);
    CHECK(diagnostic[0].severity == TA_DIAGNOSTIC_ERROR && diagnostic[0].message.length == 19 &&
          memcmp(diagnostic[0].message.pointer, "compilation aborted", 19) == 0);
    ta_compile_free(result);
    /* a caller built against the older, shorter struct: no flag */
    CHECK_EQUAL(compile_with_flag((uint32_t)offsetof(ta_compile_options, abort_flag), test_resolve,
                                  CHART, &result),
                TA_OK);
    ta_compile_free(result);
    /* set while compiling (CHART's <invoke src> calls the resolver) */
    abort_now = 0;
    CHECK_EQUAL(compile_with_flag(sizeof(ta_compile_options), abort_resolve, CHART, &result),
                TA_ERROR_ABORTED);
    CHECK_EQUAL(ta_compile_image(result).length, 0);
    ta_compile_free(result);
    /* and in the parser of a big document */
    abort_now = 0;
    char *big = repeat_document("<scxml>", "<state/>", 100000, "", "", 0, "</scxml>");
    abort_now = 1;
    CHECK_EQUAL(compile_with_flag(sizeof(ta_compile_options), test_resolve, big, &result),
                TA_ERROR_ABORTED);
    ta_compile_free(result);
    free(big);
    /* a system manifest */
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    options.abort_flag = &abort_now;
    const char *manifest = "<system><chart src='x.scxml'/></system>";
    ta_source m = {{"sys.xml", 7}, {manifest, (uint32_t)strlen(manifest)}};
    CHECK_EQUAL(ta_compile_system(&options, &m, &result), TA_ERROR_ABORTED);
    ta_compile_free(result);
    abort_now = 0;
    CHECK_EQUAL(compile_with_flag(sizeof(ta_compile_options), test_resolve, CHART, &result), TA_OK);
    ta_compile_free(result);
}

int ta_parse_duration_ns(const char *s, uint64_t *out);

static void test_durations(void) {
    uint64_t ns = 0;
    CHECK(ta_parse_duration_ns("2s", &ns) && ns == 2000000000ull);
    CHECK(ta_parse_duration_ns(" 1.5s ", &ns) && ns == 1500000000ull);
    CHECK(ta_parse_duration_ns("250ms", &ns) && ns == 250000000ull);
    CHECK(ta_parse_duration_ns(".5s", &ns) && ns == 500000000ull);
    /* beyond 64 bits of nanoseconds: saturated ("never"), not wrapped around */
    CHECK(ta_parse_duration_ns("300000000000s", &ns) && ns == UINT64_MAX);
    CHECK(ta_parse_duration_ns("18446744072s", &ns) && ns == 18446744072000000000ull);
    CHECK(!ta_parse_duration_ns("5", &ns));
    CHECK(!ta_parse_duration_ns("s", &ns));
    CHECK(!ta_parse_duration_ns("1h", &ns));
}

/* <foreach>'s item and index are ITEM expressions, apart from an <assign>
 * to the same name: a datamodel declares those variables (SCXML 4.6). */
static void test_foreach_items(void) {
    static const char document[] =
        "<scxml initial='s' datamodel='ecmascript'><datamodel><data id='xs' expr='[1]'/></datamodel>"
        "<state id='s'><onentry><foreach item='v' index='i' array='xs'/><assign location='v' expr='2'/>"
        "</onentry></state></scxml>";
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    ta_source source = {{"items.scxml", 11}, {document, (uint32_t)strlen(document)}};
    ta_compile_result *result = NULL;
    CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &result), TA_OK);
    ta_string_view bytes = ta_compile_image(result);
    void *copy = aligned_alloc(8, (bytes.length + 7) & ~7u);
    memcpy(copy, bytes.pointer, bytes.length);
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){copy, bytes.length}, &image), TA_OK);
    uint32_t items = 0, locations = 0;
    for (uint32_t e = 0; e < ta_image_expression_count(&image, 0); e++) {
        ta_expression_info info;
        CHECK_EQUAL(ta_image_expression(&image, (ta_chart_item){0, e}, &info), TA_OK);
        if (info.kind == TA_EXPRESSION_ITEM)
            items += info.source.length == 1 && (info.source.pointer[0] == 'v' || info.source.pointer[0] == 'i');
        if (info.kind == TA_EXPRESSION_LOCATION) locations += info.source.length == 1 && info.source.pointer[0] == 'v';
    }
    CHECK_EQUAL(items, 2);
    CHECK_EQUAL(locations, 1);
    free(copy);
    ta_compile_free(result);
}

static void test_manifest(void) {
    static const test_file files[] = {{"ping.scxml", "<scxml initial='s'><state id='s'/></scxml>"},
                                      {"pong.scxml", "<scxml initial='s'><state id='s'/></scxml>"},
                                      {NULL, NULL}};
    const char *manifest = "<system><chart name='ping' src='ping.scxml'/>"
                           "<chart src='pong.scxml'/>"
                           "<actor name='p1' chart='ping'/><actor name='p2' chart='pong.scxml'/>"
                           "<actor name='p3' chart='ping'/></system>";
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.resolve = test_resolve;
    options.resolve_context = (void *)files;
    ta_source m = {{"sys.xml", 7}, {manifest, (uint32_t)strlen(manifest)}};
    ta_compile_result *result;
    CHECK_EQUAL(ta_compile_system(&options, &m, &result), TA_OK);
    ta_string_view bytes = ta_compile_image(result);
    void *copy = aligned_alloc(8, (bytes.length + 7) & ~7u);
    memcpy(copy, bytes.pointer, bytes.length);
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){copy, bytes.length}, &image), TA_OK);
    ta_image_info info;
    ta_image_get_info(&image, &info);
    CHECK_EQUAL(info.chart_count, 2);
    CHECK_EQUAL(info.boot_actor_count, 3);
    CHECK_EQUAL(ta_image_chart_by_name(&image, (ta_string_view){"ping", 4}), 0);
    const ta_image_view *view = ta_image_view_of(&image);
    CHECK_EQUAL(view->actors[1].chart, 1);
    /* the public view of the boot list */
    ta_boot_actor actor = {{NULL, 0}, 99, 0};
    CHECK_EQUAL(ta_image_boot_actor(&image, 1, &actor), TA_OK);
    CHECK(actor.name.length == 2 && memcmp(actor.name.pointer, "p2", 2) == 0 && actor.chart == 1);
    CHECK_EQUAL(ta_image_boot_actor(&image, 2, &actor), TA_OK);
    CHECK(actor.name.length == 2 && memcmp(actor.name.pointer, "p3", 2) == 0 && actor.chart == 0);
    CHECK_EQUAL(ta_image_boot_actor(&image, 3, &actor), TA_ERROR_INVALID);
    free(copy);
    ta_compile_free(result);
}

/* ---- ta_xml_writer ---------------------------------------------------------- */

static ta_string_view view_of(const char *text) {
    ta_string_view view = {text, (uint32_t)strlen(text)};
    return view;
}

static int text_is(ta_string_view text, const char *expected) {
    int same = text.length == strlen(expected) && memcmp(text.pointer, expected, text.length) == 0;
    if (!same) fprintf(stderr, "  wrote: [%.*s]\n", (int)text.length, text.pointer);
    return same;
}

/* <name a="value"...>: attributes are name/value pairs, NULL-terminated */
static void open_with(ta_xml_writer *writer, const char *name, const char *const *attributes) {
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of(name)), TA_OK);
    for (; attributes && attributes[0]; attributes += 2)
        CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of(attributes[0]), view_of(attributes[1])),
                    TA_OK);
}

static void test_xml_writer(void) {
    ta_xml_writer *writer;
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    open_with(writer, "scxml",
              (const char *const[]){"xmlns", "http://www.w3.org/2005/07/scxml", "initial", "a",
                                    "datamodel", "ecmascript", NULL});
    open_with(writer, "state", (const char *const[]){"id", "a", NULL});
    open_with(writer, "onentry", NULL);
    open_with(writer, "log", (const char *const[]){"expr", "x < 1 && y > \"2\"", NULL});
    ta_xml_writer_close(writer);
    open_with(writer, "log", (const char *const[]){"expr", "'a' + \"b\"\n", NULL});
    ta_xml_writer_close(writer);
    open_with(writer, "script", NULL);
    CHECK_EQUAL(ta_xml_writer_text(writer, view_of("if (a < b && c]]> d) {}\r\n")), TA_OK);
    ta_xml_writer_close(writer);
    ta_xml_writer_close(writer);
    open_with(writer, "transition", (const char *const[]){"event", "go", "target", "b", NULL});
    ta_xml_writer_close(writer);
    ta_xml_writer_close(writer);
    open_with(writer, "final", (const char *const[]){"id", "b", NULL});
    ta_xml_writer_close(writer);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    ta_string_view text;
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_OK);
    const char *expected =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" initial=\"a\" datamodel=\"ecmascript\">\n"
        "  <state id=\"a\">\n"
        "    <onentry>\n"
        "      <log expr='x &lt; 1 &amp;&amp; y > \"2\"'/>\n"
        "      <log expr=\"'a' + &quot;b&quot;&#10;\"/>\n"
        "      <script>if (a &lt; b &amp;&amp; c]]&gt; d) {}&#13;\n</script>\n"
        "    </onentry>\n"
        "    <transition event=\"go\" target=\"b\"/>\n"
        "  </state>\n"
        "  <final id=\"b\"/>\n"
        "</scxml>";
    CHECK(text_is(text, expected));

    /* the text compiles to the same image as the same chart written by hand */
    const char *by_hand =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' initial='a' datamodel='ecmascript'>"
        "<state id='a'><onentry><log expr='x &lt; 1 &amp;&amp; y &gt; \"2\"'/>"
        "<log expr=\"&apos;a&apos; + &quot;b&quot;&#10;\"/>"
        "<script>if (a &lt; b &amp;&amp; c]]&gt; d) {}&#13;\n</script></onentry>"
        "<transition event='go' target='b'/></state><final id='b'/></scxml>";
    char *written = (char *)malloc(text.length + 1);
    memcpy(written, text.pointer, text.length);
    written[text.length] = 0;
    size_t length_written = 0, length_by_hand = 0;
    void *image_written = compile_chart("c.scxml", written, NULL, &length_written, 0);
    void *image_by_hand = compile_chart("c.scxml", by_hand, NULL, &length_by_hand, 0);
    CHECK(image_written && image_by_hand);
    if (image_written && image_by_hand) {
        ta_image image;
        CHECK_EQUAL(ta_image_open((ta_bytes){image_written, length_written}, &image), TA_OK);
        ta_expression_info first, second;
        CHECK_EQUAL(ta_image_expression(&image, (ta_chart_item){0, 0}, &first), TA_OK);
        CHECK(text_is(first.source, "x < 1 && y > \"2\""));
        ta_image by_hand_image;
        CHECK_EQUAL(ta_image_open((ta_bytes){image_by_hand, length_by_hand}, &by_hand_image), TA_OK);
        CHECK_EQUAL(ta_image_expression_count(&image, 0),
                    ta_image_expression_count(&by_hand_image, 0));
        for (uint32_t e = 0; e < ta_image_expression_count(&image, 0); e++) {
            CHECK_EQUAL(ta_image_expression(&image, (ta_chart_item){0, e}, &first), TA_OK);
            CHECK_EQUAL(ta_image_expression(&by_hand_image, (ta_chart_item){0, e}, &second), TA_OK);
            CHECK(first.kind == second.kind && first.source.length == second.source.length &&
                  memcmp(first.source.pointer, second.source.pointer, first.source.length) == 0);
        }
        CHECK_EQUAL(ta_image_state_count(&image, 0), ta_image_state_count(&by_hand_image, 0));
    }
    free(image_written);
    free(image_by_hand);
    free(written);
    ta_xml_writer_free(writer);

    /* refused calls; the first error sticks */
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_ERROR_STATE);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("a")), TA_ERROR_STATE);
    ta_xml_writer_free(writer);
    const char *bad_names[] = {"", "1a", "a b", "a<", "-a"};
    for (size_t i = 0; i < sizeof bad_names / sizeof bad_names[0]; i++) {
        CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
        CHECK_EQUAL(ta_xml_writer_open(writer, view_of(bad_names[i])), TA_ERROR_INVALID);
        ta_xml_writer_free(writer);
    }
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("s:scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("x"), view_of("a\001")), TA_ERROR_INVALID);
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("a")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_text(writer, view_of("t")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("x"), view_of("1")), TA_ERROR_STATE);
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("a")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_ERROR_STATE); /* <a> is open */
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_ERROR_STATE); /* no root */
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("a")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("b")), TA_ERROR_STATE); /* a second root */
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_ERROR_STATE);
    ta_xml_writer_free(writer);
}
/* What a document written again needs: comments and the XML declaration in
 * their places, attribute values and content kept as written, and every
 * refusal. */
static void test_xml_writer_keeps_markup(void) {
    ta_xml_writer *writer;
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("xml"), view_of("version=\"1.0\"")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" a payment ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("name"), view_of("payment")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" authorized, then captured ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("state")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("id"), view_of("authorizing")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("transition")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("cond"), view_of("amount &gt; 0 && x")),
                TA_ERROR_INVALID); /* '&' starts no reference */
    ta_xml_writer_free(writer);

    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("xml"), view_of("version=\"1.0\"")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" a payment ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" authorized, then captured ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("state")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("id"), view_of("authorizing")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("transition")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("cond"),
                                               view_of("amount &gt; 0 &amp;&amp; currency == \"EUR\"")),
                TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("onentry")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("script")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_markup(writer, view_of("<![CDATA[\n  if (amount < 0) refund();\n]]>")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("audit"), view_of("")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" end ")), TA_OK);
    ta_string_view text;
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_OK);
    CHECK(text_is(text, "<?xml version=\"1.0\"?>\n"
                        "<!-- a payment -->\n"
                        "<scxml>\n"
                        "  <!-- authorized, then captured -->\n"
                        "  <state id=\"authorizing\">\n"
                        "    <transition cond='amount &gt; 0 &amp;&amp; currency == \"EUR\"'/>\n"
                        "    <onentry>\n"
                        "      <script><![CDATA[\n  if (amount < 0) refund();\n]]></script>\n"
                        "      <?audit?>\n"
                        "    </onentry>\n"
                        "  </state>\n"
                        "</scxml>\n"
                        "<!-- end -->"));
    ta_xml_writer_free(writer);

    /* refusals */
    static const char *const bad_markup[] = {"<a>", "</b>", "a < b", "a & b", "&nbsp;", "x\001"};
    for (size_t i = 0; i < sizeof bad_markup / sizeof bad_markup[0]; i++) {
        CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
        CHECK_EQUAL(ta_xml_writer_open(writer, view_of("data")), TA_OK);
        CHECK_EQUAL(ta_xml_writer_markup(writer, view_of(bad_markup[i])), TA_ERROR_INVALID);
        ta_xml_writer_free(writer);
    }
    static const char *const bad_values[] = {"a < b", "a & b", "&#;", "'\"", "\001"};
    for (size_t i = 0; i < sizeof bad_values / sizeof bad_values[0]; i++) {
        CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
        CHECK_EQUAL(ta_xml_writer_open(writer, view_of("log")), TA_OK);
        CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("expr"), view_of(bad_values[i])),
                    TA_ERROR_INVALID);
        ta_xml_writer_free(writer);
    }
    static const char *const bad_comments[] = {"a -- b", "ends with -", "\001"};
    for (size_t i = 0; i < sizeof bad_comments / sizeof bad_comments[0]; i++) {
        CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
        CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(bad_comments[i])), TA_ERROR_INVALID);
        ta_xml_writer_free(writer);
    }
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("audit"), view_of("a ?> b")), TA_ERROR_INVALID);
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" first ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("XML"), view_of("version=\"1.0\"")), TA_ERROR_STATE);
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_markup(writer, view_of("text")), TA_ERROR_STATE); /* no open element */
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("a")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_markup(writer, view_of("t")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute_markup(writer, view_of("x"), view_of("1")), TA_ERROR_STATE);
    ta_xml_writer_free(writer);
}

/* An empty line between elements: written before the next line at its
 * level only, one for several, none at the start or end of an element's
 * children or of the document, refused after text. */
static void test_xml_writer_blank_line(void) {
    ta_xml_writer *writer;
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* nothing written yet: none */
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" a subscription ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* in the start tag: none */
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("name"), view_of("subscription")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("state")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("id"), view_of("trial")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* before its first child: none */
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("transition")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* after its last child: none */
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* two in a row: one */
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("state")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("id"), view_of("active")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" billed monthly ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("data")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_attribute(writer, view_of("id"), view_of("price")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_text(writer, view_of("12")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_instruction(writer, view_of("audit"), view_of("")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* nothing follows at this level: none */
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_comment(writer, view_of(" end ")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK); /* the document finishes: none */
    ta_string_view text;
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_OK);
    CHECK(text_is(text, "<!-- a subscription -->\n"
                        "\n"
                        "<scxml name=\"subscription\">\n"
                        "  <state id=\"trial\">\n"
                        "    <transition/>\n"
                        "  </state>\n"
                        "\n"
                        "  <state id=\"active\"/>\n"
                        "\n"
                        "  <!-- billed monthly -->\n"
                        "\n"
                        "  <data id=\"price\">12</data>\n"
                        "  <?audit?>\n"
                        "</scxml>\n"
                        "\n"
                        "<!-- end -->"));
    ta_xml_writer_free(writer);

    /* text comes next: none; after text, where a line end would be content: refused */
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("final")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_text(writer, view_of("cancelled")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_ERROR_STATE);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_ERROR_STATE); /* the first error, kept */
    ta_xml_writer_free(writer);
    CHECK_EQUAL(ta_xml_writer_new(NULL, &writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("scxml")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_open(writer, view_of("final")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_blank_line(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_markup(writer, view_of("cancelled")), TA_OK);
    CHECK_EQUAL(ta_xml_writer_close(writer), TA_OK);
    CHECK_EQUAL(ta_xml_writer_finish(writer, &text), TA_OK);
    CHECK(text_is(text, "<scxml>\n  <final/>cancelled</scxml>"));
    ta_xml_writer_free(writer);
}

/* The parser's content, when asked for: every piece in document order, as
 * written, the document's own pieces around the root. */
static void test_xml_content(void) {
    ta_allocator allocator = ta_compile_default_allocator();
    ta_growable_arena arena;
    ta_growable_arena_init(&arena, &(ta_growable_arena_config){sizeof(ta_growable_arena_config), 0, 0,
                                                               &allocator});
    ta_diagnostics diagnostics = {0};
    diagnostics.arena = &arena;
    ta_vector_init(&diagnostics.list, &allocator, sizeof(ta_diagnostic));
    int failed = 0, aborted = 0;
    const char *text = "<?xml version='1.0'?>\n<!-- a ticket -->\n"
                       "<scxml a='x &gt; 1'> <!-- open --><state id='open'/>"
                       "<script><![CDATA[go()]]></script>t&amp;</scxml>\n<?after?>";
    ta_xml_content *document = NULL;
    ta_xml_node *root = ta_xml_parse(&arena, &(ta_xml_parse_request){
        {text, (uint32_t)strlen(text)}, &diagnostics, &allocator, "ticket.scxml", NULL, &aborted,
        &failed, &document});
    CHECK(root != NULL);
    static const uint32_t document_kinds[] = {TA_XML_CONTENT_INSTRUCTION, TA_XML_CONTENT_COMMENT,
                                              TA_XML_CONTENT_ELEMENT, TA_XML_CONTENT_INSTRUCTION};
    const ta_xml_content *piece = document;
    for (size_t i = 0; i < sizeof document_kinds / sizeof document_kinds[0]; i++, piece = piece->next) {
        CHECK(piece != NULL);
        if (!piece) break;
        CHECK_EQUAL(piece->kind, document_kinds[i]);
    }
    CHECK(piece == NULL);
    CHECK(text_is(document->next->markup, "<!-- a ticket -->"));
    CHECK(document->next->next->element == root);
    CHECK(text_is(document->next->next->markup, "<scxml a='x &gt; 1'> <!-- open --><state id='open'/>"
                                                "<script><![CDATA[go()]]></script>t&amp;</scxml>"));
    CHECK(text_is(root->attributes->markup, "x &gt; 1"));
    static const uint32_t root_kinds[] = {TA_XML_CONTENT_TEXT, TA_XML_CONTENT_COMMENT, TA_XML_CONTENT_ELEMENT,
                                          TA_XML_CONTENT_ELEMENT, TA_XML_CONTENT_TEXT};
    piece = root->content;
    for (size_t i = 0; i < sizeof root_kinds / sizeof root_kinds[0]; i++, piece = piece->next) {
        CHECK(piece != NULL);
        if (!piece) break;
        CHECK_EQUAL(piece->kind, root_kinds[i]);
    }
    CHECK(piece == NULL);
    const ta_xml_content *script = root->content->next->next->next;
    CHECK(text_is(script->markup, "<script><![CDATA[go()]]></script>"));
    CHECK_EQUAL(script->element->content->kind, (uint32_t)TA_XML_CONTENT_CDATA);
    CHECK(text_is(script->element->content->markup, "<![CDATA[go()]]>"));
    CHECK(text_is(script->next->markup, "t&amp;"));
    ta_vector_free(&diagnostics.list);
    ta_growable_arena_free(&arena);
}

/* TA_COMPILE_STRIP_DEBUG: a chart laid out again compiles to the same image;
 * without it, the expressions' positions differ. */
static void test_strip_debug(void) {
    static const char tight[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' datamodel='ecmascript' name='refund'>"
        "<state id='open'><transition event='refund' cond='amount &gt; 0' target='done'/></state>"
        "<final id='done'/></scxml>";
    static const char loose[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' datamodel='ecmascript' name='refund'>\n"
        "  <state id='open'>\n"
        "    <transition event='refund' cond='amount &gt; 0' target='done'/>\n"
        "  </state>\n"
        "  <final id='done'/>\n"
        "</scxml>\n";
    const char *texts[] = {tight, loose};
    ta_string_view images[2][2];
    ta_compile_result *results[2][2];
    for (uint32_t strip = 0; strip < 2; strip++)
        for (uint32_t i = 0; i < 2; i++) {
            ta_compile_options options;
            memset(&options, 0, sizeof options);
            options.size = sizeof options;
            options.flags = strip ? TA_COMPILE_STRIP_DEBUG : 0;
            ta_source source = {{"refund.scxml", 12}, {texts[i], (uint32_t)strlen(texts[i])}};
            results[strip][i] = NULL;
            CHECK_EQUAL(ta_compile_charts(&options, (ta_source_list){&source, 1}, &results[strip][i]), TA_OK);
            images[strip][i] = ta_compile_image(results[strip][i]);
        }
    CHECK(!(images[0][0].length == images[0][1].length &&
            memcmp(images[0][0].pointer, images[0][1].pointer, images[0][0].length) == 0));
    CHECK(images[1][0].length == images[1][1].length &&
          memcmp(images[1][0].pointer, images[1][1].pointer, images[1][0].length) == 0);
    for (uint32_t strip = 0; strip < 2; strip++)
        for (uint32_t i = 0; i < 2; i++)
            ta_compile_free(results[strip][i]);
}

/* Modules: a chart-level <script src="*.mjs"> stores the text once in the
 * image's module table under the resolver's name, and declares it in the
 * chart; the refusals each at the element's line. */
typedef struct module_files {
    const test_file *files;
} module_files;

static ta_status module_resolve(void *context, const ta_resolve_request *request,
                                ta_resolve_result *out) {
    const module_files *fixture = context;
    for (const test_file *file = fixture->files; file->name; file++)
        if (request->source.length == strlen(file->name) &&
            memcmp(request->source.pointer, file->name, request->source.length) == 0) {
            char key[64];
            snprintf(key, sizeof key, "lib/%s", file->name);
            out->source.name = resolver_copy(request, key);
            out->source.text = resolver_copy(request, file->text);
            return TA_OK;
        }
    return TA_ERROR_INVALID;
}

typedef struct module_compile {
    const char *const *texts; /* the charts, NULL-ended */
    const test_file *files;
} module_compile;

static ta_compile_result *compile_modules(const module_compile *input, ta_status *status) {
    module_files fixture = {input->files};
    ta_compile_options options = {0};
    options.size = sizeof options;
    options.resolve = module_resolve;
    options.resolve_context = &fixture;
    ta_source sources[4];
    uint32_t count = 0;
    static const char *const names[] = {"a.scxml", "b.scxml", "c.scxml", "d.scxml"};
    for (; input->texts[count]; count++)
        sources[count] = (ta_source){{names[count], 7}, {input->texts[count], (uint32_t)strlen(input->texts[count])}};
    ta_compile_result *result = NULL;
    *status = ta_compile_charts(&options, (ta_source_list){sources, count}, &result);
    return result;
}

static uint32_t declarations(const ta_image *image, uint32_t chart, ta_string_view *first) {
    uint32_t found = 0;
    for (uint32_t i = 0; i < ta_image_expression_count(image, chart); i++) {
        ta_expression_info expression = {0};
        CHECK_EQUAL(ta_image_expression(image, (ta_chart_item){chart, i}, &expression), TA_OK);
        if (expression.kind != TA_EXPRESSION_MODULE) continue;
        if (!found++ && first) *first = expression.source;
    }
    return found;
}

static int view_equal(ta_string_view view, const char *text) {
    return view.length == strlen(text) && !memcmp(view.pointer, text, view.length);
}

static void test_modules(void) {
    static const test_file files[] = {{"pricing.mjs", "export const total = (o) => o.n * 2;"},
                                      {"tax.mjs", "export const rate = 0.2;"},
                                      {"two-words.mjs", "export const x = 1;"},
                                      {"script.js", "var y = 1;"},
                                      {NULL, NULL}};
    static const char *const two[] = {
        "<scxml name='a' datamodel='ecmascript'><script src='pricing.mjs'/><script src='tax.mjs'/>"
        "<script src='script.js'/><state id='s'/></scxml>",
        "<scxml name='b' datamodel='ecmascript'><script src='tax.mjs'/><state id='s'/></scxml>", NULL};
    ta_status status;
    ta_compile_result *result = compile_modules(&(module_compile){two, files}, &status);
    CHECK_EQUAL(status, TA_OK);
    ta_string_view bytes = ta_compile_image(result);
    ta_image image;
    CHECK_EQUAL(ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image), TA_OK);
    ta_image_info info;
    info.size = sizeof info;
    ta_image_get_info(&image, &info);
    CHECK_EQUAL(info.version, TA_IMAGE_VERSION);
    CHECK_EQUAL(info.module_count, 2); /* tax.mjs once for both charts */
    ta_image_module_info module;
    CHECK_EQUAL(ta_image_module(&image, 0, &module), TA_OK);
    CHECK(view_equal(module.key, "lib/pricing.mjs"));
    CHECK(module.text.length == strlen(files[0].text) && !memcmp(module.text.pointer, files[0].text, module.text.length));
    CHECK_EQUAL(ta_image_module(&image, 1, &module), TA_OK);
    CHECK(view_equal(module.key, "lib/tax.mjs"));
    CHECK_EQUAL(ta_image_module(&image, 2, &module), TA_ERROR_INVALID);
    CHECK_EQUAL(ta_image_module_by_key(&image, (ta_string_view){"lib/tax.mjs", 11}), 1);
    CHECK_EQUAL(ta_image_module_by_key(&image, (ta_string_view){"tax.mjs", 7}), TA_NIL);
    ta_string_view first = {0};
    CHECK_EQUAL(declarations(&image, 0, &first), 2);
    CHECK(view_equal(first, "lib/pricing.mjs"));
    CHECK_EQUAL(declarations(&image, 1, &first), 1);
    CHECK(view_equal(first, "lib/tax.mjs"));
    int script_kept = 0; /* a .js src is a script, as before */
    for (uint32_t i = 0; i < ta_image_expression_count(&image, 0); i++) {
        ta_expression_info expression = {0};
        ta_image_expression(&image, (ta_chart_item){0, i}, &expression);
        if (expression.kind == TA_EXPRESSION_GLOBAL_SCRIPT && view_equal(expression.source, "var y = 1;")) script_kept = 1;
    }
    CHECK(script_kept);
    uint64_t hash = info.content_hash;
    ta_compile_free(result);

    /* one module's text differs: another content hash */
    static const test_file changed[] = {{"pricing.mjs", "export const total = (o) => o.n * 3;"},
                                        {"tax.mjs", "export const rate = 0.2;"},
                                        {"script.js", "var y = 1;"},
                                        {NULL, NULL}};
    result = compile_modules(&(module_compile){two, changed}, &status);
    CHECK_EQUAL(status, TA_OK);
    bytes = ta_compile_image(result);
    CHECK_EQUAL(ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image), TA_OK);
    ta_image_get_info(&image, &info);
    CHECK(info.content_hash != hash);
    ta_compile_free(result);

    /* the refusals, each a diagnostic at the element's line */
    static const struct {
        const char *text, *message;
    } refused[] = {
        {"<scxml datamodel='ecmascript'>\n<state id='s'><onentry>\n<script src='tax.mjs'/></onentry></state></scxml>",
         "a module is declared at the chart's top level only"},
        {"<scxml datamodel='ecmascript'>\n\n<script src='two-words.mjs'/><state id='s'/></scxml>",
         "must be an identifier"},
        {"<scxml datamodel='ecmascript'><script src='tax.mjs'/>\n\n<script src='tax.mjs'/><state id='s'/></scxml>",
         "another module of this name"},
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        const char *const one[] = {refused[i].text, NULL};
        result = compile_modules(&(module_compile){one, files}, &status);
        CHECK(status != TA_OK);
        const ta_diagnostic *list = NULL;
        uint32_t count = ta_compile_diagnostics(result, &list);
        int seen = 0;
        for (uint32_t k = 0; k < count; k++) {
            const ta_diagnostic *d = &list[k];
            if (d->severity == TA_DIAGNOSTIC_ERROR && strstr(d->message.pointer, refused[i].message)) {
                seen = 1;
                CHECK_EQUAL(d->line, 3);
            }
        }
        CHECK(seen);
        ta_compile_free(result);
    }
}

int main(void) {
    RUN(test_resolver_scratch);
    RUN(test_resolver_errors);
    RUN(test_modules);
    RUN(test_arena_storage);
    RUN(test_diagnostics_outlive_scratch);
    RUN(test_diagnostics_sorted);
    RUN(test_expression_positions);
    RUN(test_xml_arena_refusal);
    RUN(test_structure);
    RUN(test_errors);
    RUN(test_structure_is_checked);
    RUN(test_error_positions);
    RUN(test_durations);
    RUN(test_manifest);
    RUN(test_foreach_items);
    RUN(test_instance_limit);
    RUN(test_invoke_id_limit);
    RUN(test_limits);
    RUN(test_deep_inline_documents);
    RUN(test_namespaces);
    RUN(test_generated_ids);
    RUN(test_abort);
    RUN(test_xml_writer);
    RUN(test_xml_writer_keeps_markup);
    RUN(test_xml_writer_blank_line);
    RUN(test_xml_content);
    RUN(test_strip_debug);
    TEST_MAIN_END();
}
