/* Optional integration test. TinyActors executes the chart, while every
 * expression and assignment runs in one Tinyscript realm per SCXML session. */
#include "tinyscript.h"
#include <tinyactors/system.h>
#include "compile_util.h"

enum { IMAGE_SPACE = 512 * 1024, REALM_SPACE = 512 * 1024, COMPILE_SPACE = 16 * 1024 * 1024 };
enum { FUNCTIONS, EXPRESSION, VALUE, SLOT_COUNT };

typedef struct {
    const ta_image *image;
    uint32_t chart, expressions;
    ta_tinyscript_buffer wasm, prepared;
    ta_tinyscript_module *module;
} chart_code;

typedef struct {
    chart_code *code;
    void *memory;
    ta_tinyscript_invocation *realm;
    char log[4096];
} chart_instance;

typedef struct {
    unsigned errors, evaluations;
} observation;

static ta_tinyscript_bytes text(const char *s) {
    return (ta_tinyscript_bytes){(const uint8_t *)s, strlen(s)};
}

static ta_tinyscript_buffer region(size_t size) {
    return (ta_tinyscript_buffer){malloc(size), size, 0};
}

static int same(ta_string_view s, const char *name) {
    return s.length == strlen(name) && !memcmp(s.pointer, name, s.length);
}

static int identifier(ta_string_view s) {
    if (!s.length) return 0;
    for (uint32_t i = 0; i < s.length; ++i) {
        char c = s.pointer[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '$' || c == '_' ||
            (i && c >= '0' && c <= '9'))
            continue;
        return 0;
    }
    return 1;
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

static int write_module(FILE *source, const chart_code *code) {
    fputs("export function create(){let _event:unknown=undefined;\n", source);
    uint32_t n = ta_image_data_count(code->image, code->chart);
    for (uint32_t i = 0; i < n; ++i) {
        ta_data_info data;
        if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK ||
            !identifier(data.id) || same(data.id, "$tsValue") || same(data.id, "_event"))
            return 0;
        fprintf(source, "let %.*s:unknown=undefined;\n", (int)data.id.length, data.id.pointer);
    }
    fputs("return [\n", source);
    for (uint32_t i = 0; i < code->expressions; ++i) {
        ta_expression_info expr;
        if (ta_image_expression(code->image, (ta_chart_item){code->chart, i}, &expr) != TA_OK)
            return 0;
        int nbytes = (int)expr.source.length;
        const char *s = expr.source.pointer;
        switch (expr.kind) {
        case TA_EXPRESSION_CONDITION:
            fprintf(source, "()=>!!(%.*s\n),\n", nbytes, s);
            break;
        case TA_EXPRESSION_STRING:
            fprintf(source, "()=>String((%.*s\n)),\n", nbytes, s);
            break;
        case TA_EXPRESSION_VALUE:
            fprintf(source, "()=>(%.*s\n),\n", nbytes, s);
            break;
        case TA_EXPRESSION_LOCATION:
            fprintf(source, "($tsValue:unknown)=>{%.*s=$tsValue;},\n", nbytes, s);
            break;
        default:
            return 0;
        }
    }
    /* Store data initializer results and bind the next event through the
     * same closure cells the expressions captured at session creation. */
    for (uint32_t i = 0; i < n; ++i) {
        ta_data_info data;
        if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK) return 0;
        fprintf(source, "($tsValue:unknown)=>{%.*s=$tsValue;},\n", (int)data.id.length,
                data.id.pointer);
    }
    fputs("($tsValue:unknown)=>{_event=$tsValue;}];}\n"
          "export function read(fs:unknown,id:number){return fs[id]();}\n"
          "export function write(fs:unknown,id:number,v:unknown){fs[id](v);}\n"
          "export function event(name:unknown,type:unknown){return {name,type};}\n",
          source);
    return !ferror(source);
}

static void detach(void *context, void *attached) {
    (void)context;
    chart_code *code = attached;
    if (!code) return;
    free(code->prepared.data);
    free(code->wasm.data);
    free(code);
}

static ta_status attach(void *context, const ta_datamodel_chart *chart, void **attached) {
    chart_code *code = calloc(1, sizeof *code);
    FILE *f = tmpfile();
    ta_tinyscript_buffer scratch = region(COMPILE_SPACE);
    char *source = NULL;
    ta_status status = TA_ERROR_NO_MEMORY;
    if (!code || !f || !scratch.data) goto done;
    code->chart = chart->chart;
    code->image = chart->image;
    code->expressions = ta_image_expression_count(code->image, code->chart);
    code->wasm = region(IMAGE_SPACE);
    code->prepared = region(IMAGE_SPACE);
    if (!code->wasm.data || !code->prepared.data) goto done;
    status = TA_ERROR_UNSUPPORTED;
    if (!write_module(f, code) || !(source = read_stream(f))) goto done;
    ta_tinyscript_source unit = {text("chart.ts"), text(source)};
    ta_tinyscript_compile_request request = {
        .sources = &unit, .source_count = 1, .workspace = scratch};
    ta_tinyscript_compile_result compiled = {.image = code->wasm};
    if (ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "chart.ts byte %u: %s\n", compiled.diagnostic.offset,
                compiled.diagnostic.message ? compiled.diagnostic.message : "compilation failed");
        goto done;
    }
    ta_tinyscript_prepare_request prepare = {{compiled.image.data, compiled.image.length},
                                             code->prepared};
    ta_tinyscript_prepare_result module;
    if (ta_tinyscript_prepare(&prepare, &module) != TA_TINYSCRIPT_OK) goto done;
    code->module = module.module;
    *attached = code;
    code = NULL;
    status = TA_OK;
done:
    detach(context, code);
    free(source);
    if (f) fclose(f);
    free(scratch.data);
    return status;
}

static int run(chart_instance *instance, const char *name, const uint32_t *slots, uint32_t count) {
    ta_tinyscript_call_request call = {text(name), slots, count};
    ta_tinyscript_outcome result;
    return ta_tinyscript_call(instance->realm, &call) == TA_TINYSCRIPT_OK &&
           ta_tinyscript_run(instance->realm, 1000000, &result) == TA_TINYSCRIPT_DONE;
}

static ta_status create(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    (void)context;
    if (start->init) return TA_ERROR_UNSUPPORTED;
    chart_instance *instance = calloc(1, sizeof *instance);
    if (!instance) return TA_ERROR_NO_MEMORY;
    instance->code = start->chart_context;
    ta_tinyscript_buffer memory = region(REALM_SPACE);
    instance->memory = memory.data;
    if (!memory.data ||
        ta_tinyscript_open_realm(instance->code->module, memory, SLOT_COUNT, &instance->realm) !=
            TA_TINYSCRIPT_OK ||
        !run(instance, "create", NULL, 0) ||
        ta_tinyscript_save_result(instance->realm, FUNCTIONS) != TA_TINYSCRIPT_OK) {
        free(instance->memory);
        free(instance);
        return TA_ERROR_EXECUTION;
    }
    *handle = (uintptr_t)instance;
    return TA_OK;
}

static void destroy(const ta_datamodel_call *call) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    free(instance->memory);
    free(instance);
}

static ta_status evaluate(const ta_datamodel_call *call, uint32_t id, int write) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    observation *stats = call->datamodel;
    ++stats->evaluations;
    ta_tinyscript_value number = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = id};
    const uint32_t slots[] = {FUNCTIONS, EXPRESSION, VALUE};
    if (ta_tinyscript_write_slot(instance->realm, EXPRESSION, &number) == TA_TINYSCRIPT_OK &&
        run(instance, write ? "write" : "read", slots, write ? 3u : 2u))
        return TA_OK;
    ++stats->errors;
    return TA_ERROR_EXECUTION;
}

static ta_status assign(const ta_datamodel_call *call, ta_expression location, ta_expression expr) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    if (evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return evaluate(call, location, 1);
}

static ta_status initialize(const ta_datamodel_call *call, uint32_t i) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    chart_code *code = instance->code;
    ta_data_info data;
    if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK)
        return TA_ERROR_INVALID;
    if (data.expression == TA_NIL) return TA_OK;
    return assign(call, code->expressions + i, data.expression);
}

static ta_status condition(const ta_datamodel_call *call, ta_expression expr, int *out) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    ta_tinyscript_value result;
    ta_tinyscript_buffer storage = {0};
    if (evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_read_result(instance->realm, &storage, &result) != TA_TINYSCRIPT_OK ||
        result.kind != TA_TINYSCRIPT_BOOLEAN_VALUE)
        return TA_ERROR_EXECUTION;
    *out = result.number != 0;
    return TA_OK;
}

/* This runner's selected W3C fixtures use ASCII event names and log text.
 * Reject any other text until the adapter has general UTF conversion. */
static int put_text(chart_instance *instance, uint32_t slot, ta_string_view s) {
    uint8_t units[4096];
    if (s.length > sizeof units / 2) return 0;
    for (uint32_t i = 0; i < s.length; ++i) {
        unsigned char c = (unsigned char)s.pointer[i];
        if (c >= 128) return 0;
        units[i * 2] = c;
        units[i * 2 + 1] = 0;
    }
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
                                 .bytes = {units, s.length * 2u}};
    return ta_tinyscript_write_slot(instance->realm, slot, &value) == TA_TINYSCRIPT_OK;
}

static ta_status bind_event(const ta_datamodel_call *call, const ta_event_view *event) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    chart_code *code = instance->code;
    const char *types[] = {"platform", "internal", "external"};
    if (event->type > 2 || event->data || event->origin.length || event->origintype.length ||
        event->sendid.length || event->invokeid.length || event->raw.length)
        return TA_ERROR_UNSUPPORTED;
    const uint32_t slots[] = {EXPRESSION, VALUE};
    if (!put_text(instance, EXPRESSION, event->name) ||
        !put_text(instance, VALUE, ta_string(types[event->type])) ||
        !run(instance, "event", slots, 2) ||
        ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return evaluate(call, code->expressions + ta_image_data_count(code->image, code->chart), 1);
}

static ta_status log_text(const ta_datamodel_call *call, ta_expression expr, ta_string_view *out) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    uint8_t units[sizeof instance->log * 2];
    ta_tinyscript_buffer storage = {units, sizeof units, 0};
    ta_tinyscript_value result;
    if (evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_read_result(instance->realm, &storage, &result) != TA_TINYSCRIPT_OK ||
        result.kind != TA_TINYSCRIPT_STRING_VALUE)
        return TA_ERROR_EXECUTION;
    for (size_t i = 0; i < storage.length; i += 2) {
        if (units[i] >= 128 || units[i + 1]) return TA_ERROR_UNSUPPORTED;
        instance->log[i / 2] = (char)units[i];
    }
    *out = (ta_string_view){instance->log, (uint32_t)(storage.length / 2)};
    return TA_OK;
}

static ta_status capture(const ta_datamodel_call *call, const ta_datamodel_capture *request,
                         ta_payload *out) {
    (void)call;
    *out = 0;
    return request->content == TA_NIL && !request->param_count && !request->namelist_count
               ? TA_OK
               : TA_ERROR_UNSUPPORTED;
}

static const ta_datamodel_vtable vtable = {.size = sizeof vtable,
                                           .name = "ecmascript",
                                           .chart_attach = attach,
                                           .chart_detach = detach,
                                           .create = create,
                                           .destroy = destroy,
                                           .init_data = initialize,
                                           .bind_event = bind_event,
                                           .eval_condition = condition,
                                           .assign = assign,
                                           .log = log_text,
                                           .eval_string = log_text,
                                           .capture = capture};

static int inspect(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return 0;
    }
    char *source = read_stream(f);
    fclose(f);
    if (!source) return 0;
    size_t bytes = 0;
    void *image_bytes = compile_chart(path, source, NULL, &bytes, 0);
    free(source);
    ta_image image;
    ta_system *system = NULL;
    void *memory = NULL;
    observation stats = {0};
    int passed = 0;
    if (!image_bytes || ta_image_open((ta_bytes){image_bytes, bytes}, &image) != TA_OK) goto done;
    ta_system_config config = {.size = sizeof config};
    ta_datamodel_binding binding = {&vtable, &stats};
    size_t need;
    if (ta_system_layout(&image, &config, &need) != TA_OK || !(memory = malloc(need))) goto done;
    ta_system_setup setup = {{memory, need}, &image, &config, &binding, 1, 0};
    if (ta_system_init(&setup, &system) != TA_OK || ta_system_boot(system) != TA_OK) goto done;
    unsigned pass = 0, fail = 0, finished = 0;
    for (unsigned step = 0; step < 100; ++step) {
        ta_run result = ta_system_run(system, 100000);
        const ta_effect *effects;
        uint32_t n = ta_system_effects(system, &effects);
        for (uint32_t i = 0; i < n; ++i) {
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
            passed = pass == 1 && !fail && finished == 1 && !stats.errors;
            break;
        }
        if (result.status == TA_RUN_FAULT) break;
    }
done:
    if (system) ta_system_deinit(system);
    free(memory);
    free(image_bytes);
    printf("%s %s (%u Tinyscript evaluations, %u errors)\n", passed ? "PASS" : "FAIL", path,
           stats.evaluations, stats.errors);
    return passed;
}

int main(int argc, char **argv) {
    int good = argc > 1;
    for (int i = 1; i < argc; ++i)
        if (!inspect(argv[i])) good = 0;
    return good ? 0 : 1;
}
