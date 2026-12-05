/* Optional integration test. TinyActors executes the chart, while every expression and assignment
 * runs in one Tinyscript realm per SCXML session (the datamodel library, datamodel/datamodel.c). */
#include <tinyactors/system.h>
#include <tinyactors/basic_http.h>
#include <tinyactors/cbor.h>
#include <stdbool.h>
#include "compile_util.h"
#include "datamodel.h"
#include "compile/compile_support.h"

typedef ta_tinyscript_datamodel_observation observation;

static int same(ta_string_view s, const char *name) {
    return s.length == strlen(name) && !memcmp(s.pointer, name, s.length);
}

static char *read_stream(FILE *f) {
    if (fseek(f, 0, SEEK_END)) return NULL;
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET)) return NULL;
    char *result = malloc((size_t)n + 1);
    if (!result) return NULL;
    if (fread(result, 1, (size_t)n, f) != (size_t)n) {
        free(result);
        return NULL;
    }
    result[n] = 0;
    return result;
}

/* A runtime srcexpr selects a linked chart by its document name. A static
 * src can also ask the resolver for JS, XML or plain-text dependencies. */
static ta_compile_result *compile_fixture(const char *entry, const char *body, const test_file *files) {
    size_t count = 1;
    for (const test_file *f = files; f && f->name; ++f) ++count;
    ta_source *charts = calloc(count, sizeof *charts);
    if (!charts) return NULL;
    const char *name = strrchr(entry, '/');
    charts[0] = (ta_source){ta_string(name ? name + 1 : entry), ta_string(body)};
    uint32_t used = 1;
    for (const test_file *f = files; f && f->name; ++f) {
        size_t length = strlen(f->name);
        if (!strncmp(f->name, "file:", 5) || length < 6 || strcmp(f->name + length - 6, ".scxml")) continue;
        charts[used++] = (ta_source){ta_string(f->name), ta_string(f->text)};
    }
    ta_compile_options options = {.size = sizeof options, .resolve = test_resolve, .resolve_context = (void *)files};
    ta_compile_result *result = NULL;
    ta_status status = ta_compile_charts(&options, (ta_source_list){charts, used}, &result);
    free(charts);
    if (status != TA_OK) {
        if (result) print_diagnostics(result);
        ta_compile_free(result);
        return NULL;
    }
    return result;
}

#define HTTP_LOCATION "http://localhost:8080/scxml"

/* Exercise the BasicHTTP wire format on loopback. Outgoing form fields and
 * the incoming event are separated by an actual encode/parse round trip. */
/* A payload read as a BasicHTTP form: its post, the fields' array, and room for values that are not text. */
typedef struct {
    ta_http_post *post;
    ta_http_field *fields;
    ta_buffer room;
} http_form_out;

static bool http_form(ta_bytes data, http_form_out *form) {
    ta_http_post *post = form->post;
    ta_http_field *fields = form->fields;
    ta_buffer room = form->room;
    if (!data.pointer) return true;
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, data);
    if (ta_cbor_read(&reader, &item) != 1) return false;
    if (item.kind == TA_CBOR_TEXT) {
        post->body = (ta_string_view){item.bytes.pointer, item.count};
        return ta_cbor_read(&reader, &item) == 0;
    }
    if (item.kind != TA_CBOR_MAP || item.count > 32) return false;
    post->fields = fields;
    post->field_count = item.count;
    for (uint32_t i = 0; i < post->field_count; ++i) {
        if (ta_cbor_read(&reader, &item) != 1 || item.kind != TA_CBOR_TEXT) return false;
        fields[i].name = (ta_string_view){item.bytes.pointer, item.count};
        size_t start = reader.at;
        if (ta_cbor_read(&reader, &item) != 1) return false;
        if (item.kind == TA_CBOR_TEXT) {
            fields[i].value = (ta_string_view){item.bytes.pointer, item.count};
            continue;
        }
        while (reader.depth > 1)
            if (ta_cbor_read(&reader, &item) != 1) return false;
        ta_buffer out = {(char *)room.pointer + room.length, room.capacity - room.length, 0};
        if (ta_cbor_diagnostic((ta_bytes){(const uint8_t *)data.pointer + start, reader.at - start}, &out) != TA_OK) return false;
        fields[i].value = (ta_string_view){out.pointer, (uint32_t)out.length};
        room.length += out.length;
    }
    return ta_cbor_read(&reader, &item) == 0;
}

static bool http_loopback(ta_system *system, const ta_effect *effect, ta_tinyscript_datamodel *datamodel) {
    const ta_datamodel_vtable *vtable = ta_tinyscript_datamodel_binding(datamodel).vtable;
    ta_event_in event = {.size = sizeof event, .target = effect->actor};
    if (!same(effect->target, HTTP_LOCATION)) {
        event.flags = TA_EVENT_IN_ERROR_COMMUNICATION;
        event.sendid = effect->sendid;
        return ta_system_send(system, &event) == TA_OK;
    }
    char values[TA_SYSTEM_MAX_STRING], wire[TA_SYSTEM_MAX_STRING], decoded[TA_SYSTEM_MAX_STRING];
    ta_http_field fields[32];
    ta_http_post post = {.url = effect->target, .event = effect->event};
    ta_buffer bytes = {wire, sizeof wire, 0}, scratch = {decoded, sizeof decoded, 0};
    ta_http_request incoming;
    if (!http_form(ta_tinyscript_datamodel_payload_bytes(datamodel, effect->payload),
                   &(http_form_out){.post = &post, .fields = fields, .room = {values, sizeof values, 0}}) ||
        ta_http_encode_post(&post, &bytes) != TA_OK ||
        ta_http_parse_request((ta_bytes){wire, bytes.length}, &scratch, &incoming) != TA_OK) return false;

    ta_cbor_writer writer;
    ta_allocator allocator = ta_compile_default_allocator();
    ta_cbor_writer_init(&writer, (ta_buffer){0}, &allocator);
    ta_cbor_write_map(&writer, incoming.field_count);
    for (uint32_t i = 0; i < incoming.field_count; ++i) {
        ta_cbor_write_text(&writer, incoming.fields[i].name);
        ta_cbor_write_text(&writer, incoming.fields[i].value);
    }
    ta_bytes data;
    ta_payload payload = 0;
    bool written = ta_cbor_writer_bytes(&writer, &data) == TA_OK &&
                   vtable->from_wire(ta_tinyscript_datamodel_binding(datamodel).datamodel, data, &payload) == TA_OK;
    ta_cbor_writer_free(&writer);
    if (!written) return false;
    event.name = incoming.event;
    event.origin = ta_string(HTTP_LOCATION);
    event.origintype = ta_string(TA_BASIC_HTTP_TYPE);
    event.raw = (ta_string_view){wire, (uint32_t)bytes.length};
    event.data = payload;
    if (ta_system_send(system, &event) == TA_OK) return true;
    vtable->release(datamodel, event.data);
    return false;
}

static int inspect(const char *path, const test_file *files) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 0;
    }
    char *source = read_stream(f);
    fclose(f);
    if (!source) return 0;
    ta_compile_result *compiled = compile_fixture(path, source, files);
    free(source);
    ta_image image;
    ta_system *system = NULL;
    void *memory = NULL;
    ta_allocator allocator = ta_compile_default_allocator();
    ta_tinyscript_datamodel *datamodel = NULL;
    ta_tinyscript_datamodel_new(&(ta_tinyscript_datamodel_config){.size = sizeof(ta_tinyscript_datamodel_config), .allocator = allocator}, &datamodel);
    observation none = {0}, *stats = datamodel ? ta_tinyscript_datamodel_observe(datamodel) : &none;
    int passed = 0;
    if (!compiled || !datamodel) goto done;
    ta_string_view bytes = ta_compile_image(compiled);
    if (ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image) != TA_OK) goto done;
    ta_io_processor_entry http = {ta_string(TA_BASIC_HTTP_TYPE), ta_string(HTTP_LOCATION)};
    ta_system_config config = {.size = sizeof config, .ticks_per_second = 1000, .io_processor_count = 1, .io_processors = &http};
    ta_datamodel_binding binding = ta_tinyscript_datamodel_binding(datamodel);
    size_t need;
    if (ta_system_layout(&image, &config, &need) != TA_OK || !(memory = malloc(need))) goto done;
    ta_system_setup setup = {{memory, need}, &image, &config, &binding, 1, 0, NULL};
    if (ta_system_init(&setup, &system) != TA_OK || ta_system_boot(system) != TA_OK) goto done;
    uint32_t root = 0, cursor = 0;
    if (ta_system_actors(system, &cursor, (ta_uint32_array){&root, 1}) != 1) goto done;
    unsigned pass = 0, fail = 0, finished = 0;
    for (unsigned step = 0; step < 100; ++step) {
        ta_run result = ta_system_run(system, 100000);
        const ta_effect *effects;
        uint32_t n = ta_system_effects(system, &effects);
        bool delivered = false;
        for (uint32_t i = 0; i < n; ++i) {
            if (effects[i].kind == TA_EFFECT_SEND && effects[i].io_processor == 1) {
                if (!http_loopback(system, &effects[i], datamodel)) ++stats->errors;
                delivered = true;
            }
            if (effects[i].actor != root) continue;
            if (effects[i].kind == TA_EFFECT_DONE) ++finished;
            if (effects[i].kind != TA_EFFECT_LOG || !same(effects[i].auxiliary, "Outcome"))
                continue;
            if (same(effects[i].event, "pass"))
                ++pass;
            else
                ++fail;
        }
        ta_system_effects_ack(system, n);
        if (result.status == TA_RUN_IDLE) {
            if (delivered) continue;
            if (!finished && result.next_deadline != UINT64_MAX) {
                ta_system_advance_time(system, (ta_system_time){.monotonic = result.next_deadline});
                continue;
            }
            passed = pass == 1 && !fail && finished == 1 && !stats->errors;
            break;
        }
        if (result.status == TA_RUN_FAULT) break;
    }
done:
    if (system) ta_system_deinit(system);
    if (stats->live_payloads) {
        fprintf(stderr, "%u payloads still live after system teardown\n", stats->live_payloads);
        passed = 0;
    }
    free(memory);
    ta_compile_free(compiled);
    printf("%s %s (%u Tinyscript evaluations, %u guest exceptions, %u adapter errors)\n", passed ? "PASS" : "FAIL", path,
           stats->evaluations, stats->exceptions, stats->errors);
    ta_string_view why = datamodel ? ta_tinyscript_datamodel_error(datamodel) : (ta_string_view){0};
    if (!passed && why.length) fprintf(stderr, "%s: %.*s\n", path, (int)why.length, why.pointer);
    ta_tinyscript_datamodel_free(datamodel);
    return passed;
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "--fixture")) {
        size_t count = (size_t)(argc - 3);
        test_file *files = calloc(2 * count + 1, sizeof *files);
        if (!files) return 1;
        size_t used = 0;
        for (int i = 3; i < argc; ++i) {
            const char *file = argv[i];
            FILE *f = fopen(file, "rb");
            if (!f) break;
            char *bytes = read_stream(f);
            fclose(f);
            const char *name = strrchr(file, '/');
            name = name ? name + 1 : file;
            char *uri = malloc(strlen(name) + 6);
            if (!bytes || !uri) {
                free(bytes);
                free(uri);
                break;
            }
            sprintf(uri, "file:%s", name);
            files[used++] = (test_file){uri, bytes};
            files[used++] = (test_file){name, bytes};
        }
        int ok = used == 2 * count && inspect(argv[2], files);
        for (size_t i = 0; i < used; i += 2) {
            free((void *)files[i].name);
            free((void *)files[i].text);
        }
        free(files);
        return ok ? 0 : 1;
    }
    int good = argc > 1;
    for (int i = 1; i < argc; ++i)
        if (!inspect(argv[i], NULL)) good = 0;
    return good ? 0 : 1;
}
