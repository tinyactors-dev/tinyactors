/* Optional integration test. TinyActors executes the chart, while every
 * expression and assignment runs in one Tinyscript realm per SCXML session. */
#include "tinyscript.h"
#include <tinyactors/system.h>
#include <tinyactors/basic_http.h>
#include <tinyactors/cbor.h>
#include <stdbool.h>
#include "compile_util.h"
#include "compile/xml.h"

enum { IMAGE_SPACE = 512 * 1024, PREPARED_SPACE = IMAGE_SPACE + 96 * 1024 /* and the image heap, built at prepare */, REALM_SPACE = 512 * 1024 /* a realm's ceiling */, EXECUTOR_SPACE = 256 * 1024, COMPILE_SPACE = 16 * 1024 * 1024 };
enum {
    EXPRESSION,
    VALUE,
    SESSION_ID,
    CHART_NAME,
    PROCESSORS,
    ACTIVE,
    FIELD_KEY,
    FIELD_VALUE,
    EVENT_NAME,
    EVENT_TYPE,
    SEND_ID,
    ORIGIN,
    ORIGIN_TYPE,
    INVOKE_ID,
    RAW,
    EVENT_DATA,
    INIT_DATA,
    CAPTURE,
    DOM, DOM_WIRE, DOM_METADATA,
    IN_FUNCTION, EVENT, /* With SESSION_ID, CHART_NAME and PROCESSORS, the system variables. */
    /* The chart's variables (its <data>, then <foreach> items it does not declare) follow, then a
     * slot per <foreach> of the chart (chart_code.loop_base), the most that can nest. */
    VARIABLE_BASE
};

typedef struct {
    const ta_image *image;
    uint32_t chart, expressions, states, slot_count;
    uint32_t loop_base, loop_count; /* The slots of nested <foreach> copies. */
    ta_tinyscript_buffer wasm, prepared;
    ta_tinyscript_module *module;
    char (*script_names)[32];
    bool uses_in, uses_processors; /* The chart's code names In or _ioprocessors. */
} chart_code;

typedef struct {
    chart_code *code;
    bool has_initial_data, has_dom;
    ta_tinyscript_invocation *realm;
    uint8_t *membership;
    uint32_t loops;
} chart_instance;

typedef struct {
    uint32_t refs;
    size_t size, dom_size;
    uint8_t bytes[];
} message_data;

typedef struct {
    unsigned errors, exceptions, evaluations, live_payloads;
} observation;

static ta_tinyscript_bytes text(const char *s) {
    return (ta_tinyscript_bytes){(const uint8_t *)s, strlen(s)};
}

static ta_tinyscript_buffer region(size_t size) {
    return (ta_tinyscript_buffer){malloc(size), size, 0};
}

/* Core's allocator, passed through: realms' heaps grow and shrink in it. */
static ta_tinyscript_allocator heaps(void) {
    ta_allocator core = ta_compile_default_allocator();
    return (ta_tinyscript_allocator){core.context, core.alloc, core.free};
}

/* What every session of this thread shares: the executor its realms run on, and the scratch of
 * their CBOR exchange. NULL when either cannot be had. */
typedef struct {
    ta_tinyscript_executor *executor;
    ta_tinyscript_buffer memory, scratch;
    char log[4096]; /* A <log>'s text: a datamodel's output lives until its next call. */
} thread_runtime;

static thread_runtime *runtime(void) {
    static thread_runtime shared;
    if (!shared.executor) {
        if (!shared.memory.data) shared.memory = region(EXECUTOR_SPACE);
        if (!shared.scratch.data) shared.scratch = region(REALM_SPACE);
        if (!shared.memory.data || !shared.scratch.data ||
            ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){shared.memory, heaps()},
                                        &shared.executor) != TA_TINYSCRIPT_OK)
            return NULL;
    }
    return &shared;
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

static int name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '$' || c == '_' ||
           (unsigned char)c >= 0x80;
}

/* Whether code names an identifier: any occurrence not inside a longer name, strings and comments
 * included, so a chart that may read it always has it. */
static bool mentions(ta_string_view code, const char *name) {
    size_t length = strlen(name);
    for (size_t i = 0; i + length <= code.length; ++i)
        if (!memcmp(code.pointer + i, name, length) && (i == 0 || !name_char(code.pointer[i - 1])) &&
            (i + length == code.length || !name_char(code.pointer[i + length])))
            return true;
    return false;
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

/* System variables belong to the session. A chart that writes one must
 * receive error.execution when the assignment runs, even on an otherwise
 * valid path through a compiled chart. */
static int protected_location(ta_string_view s) {
    while (s.length && (unsigned char)*s.pointer <= ' ') {
        ++s.pointer;
        --s.length;
    }
    uint32_t length = 0;
    while (length < s.length && s.pointer[length] != '.' && s.pointer[length] != '[' &&
           (unsigned char)s.pointer[length] > ' ')
        ++length;
    ta_string_view name = {s.pointer, length};
    return same(name, "_sessionid") || same(name, "_name") || same(name, "_ioprocessors") ||
           same(name, "_event") || same(name, "In");
}

typedef struct {
    ta_tinyscript_source *sources;
    ta_tinyscript_script *exports;
    char **blocks;
    uint32_t count;
    ta_tinyscript_session_variable *variables;
    uint32_t variable_count;
} chart_scripts;

/* The system variables, read-only, in these slots. */
enum { SYSTEM_VARIABLES = 5 };
static const char *const system_names[SYSTEM_VARIABLES] = {"_sessionid", "_name", "_ioprocessors", "In", "_event"};
static const uint32_t system_slots[SYSTEM_VARIABLES] = {SESSION_ID, CHART_NAME, PROCESSORS, IN_FUNCTION, EVENT};

/* Source 0 contains the expression module. Each further source has a named
 * script entry. Core decides when that entry executes in the session. */
static void add_script(chart_scripts *scripts, const char *name, ta_tinyscript_bytes source) {
    uint32_t index = scripts->count++;
    scripts->sources[index + 1] = (ta_tinyscript_source){text(name), source};
    scripts->exports[index] = (ta_tinyscript_script){index + 1, text(name)};
}

/* What an expression function allows: read calls it with no arguments, write (a location's)
 * passes the value and true. */
enum { NO_ENTRY, READ_ENTRY, LOCATION_ENTRY, ENTRY_CHUNK = 64, MAX_CHUNKS = 128 };

/* read(id) and write(id, value): a switch over chunks of 64 ids, each a switch over its ids,
 * so both compile to two branch tables (a switch's cases are at most 128). */
static int write_dispatch(FILE *source, const uint8_t *entries, uint32_t count) {
    if ((count + ENTRY_CHUNK - 1) / ENTRY_CHUNK > MAX_CHUNKS) return 0;
    static const char *const names[] = {"R", "W"};
    for (unsigned writing = 0; writing < 2; ++writing) {
        bool any_chunk = false;
        fprintf(source, "export function %s(id:number%s){", writing ? "write" : "read",
                writing ? ",v:unknown" : "");
        for (uint32_t chunk = 0; chunk * ENTRY_CHUNK < count; ++chunk) {
            bool any = false;
            for (uint32_t i = chunk * ENTRY_CHUNK; i < count && i < (chunk + 1) * ENTRY_CHUNK; ++i)
                any |= writing ? entries[i] == LOCATION_ENTRY : entries[i] != NO_ENTRY;
            if (!any) continue;
            if (!any_chunk) fputs("switch(id>>>6){", source);
            any_chunk = true;
            fprintf(source, writing ? "case %u:$tsW%u(id,v);return;" : "case %u:return $tsR%u(id);", chunk, chunk);
        }
        fputs(any_chunk ? "}throw new TypeError('no such expression');}\n" : "throw new TypeError('no such expression');}\n", source);
        for (uint32_t chunk = 0; chunk * ENTRY_CHUNK < count; ++chunk) {
            bool any = false;
            for (uint32_t i = chunk * ENTRY_CHUNK; i < count && i < (chunk + 1) * ENTRY_CHUNK; ++i) {
                bool wanted = writing ? entries[i] == LOCATION_ENTRY : entries[i] != NO_ENTRY;
                if (!wanted) continue;
                if (!any) fprintf(source, "function $ts%s%u(id:number%s){switch(id){", names[writing], chunk,
                                  writing ? ",v:unknown" : "");
                any = true;
                if (!writing) fprintf(source, "case %u:return $tsE%u();", i, i);
                else fprintf(source, "case %u:$tsE%u(v,true);return;", i, i);
            }
            if (any) fputs("}throw new TypeError('no such expression');}\n", source);
        }
    }
    return !ferror(source);
}

/* A chart's variable, a realm slot every source names directly (d-session-variables); false when
 * the name is one already. */
static bool add_variable(chart_scripts *scripts, ta_string_view name, bool read_only) {
    for (uint32_t i = 0; i < scripts->variable_count; ++i)
        if (scripts->variables[i].name.length == name.length &&
            !memcmp(scripts->variables[i].name.data, name.pointer, name.length))
            return false;
    uint32_t slot = scripts->variable_count < SYSTEM_VARIABLES ? system_slots[scripts->variable_count]
                                                                 : VARIABLE_BASE + scripts->variable_count - SYSTEM_VARIABLES;
    scripts->variables[scripts->variable_count++] = (ta_tinyscript_session_variable){
        {(const uint8_t *)name.pointer, name.length}, slot, read_only};
    return true;
}

/* _event.name and _event.type as the module's string literals, which live in the image, so a
 * session's _event holds no string of its own for them, as QuickJS's atoms do. A name is the
 * image's event name bind_event passes by its id (event_literal); any other is passed as text. */
static bool event_literal(ta_string_view name) {
    if (!name.length) return false;
    for (uint32_t i = 0; i < name.length; ++i) {
        char c = name.pointer[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-' || c == ':'))
            return false;
    }
    return true;
}

static int write_event_names(FILE *source, const chart_code *code) {
    ta_image_info info;
    ta_image_get_info(code->image, &info);
    fputs("function $tsEventName(i:number){switch(i){", source);
    for (uint32_t i = 0; i < info.event_name_count; ++i) {
        ta_string_view name = ta_image_event_name(code->image, i);
        if (event_literal(name)) fprintf(source, "case %u:return \"%.*s\";", i, (int)name.length, name.pointer);
    }
    fputs("}return \"\";}\n", source);
    return !ferror(source);
}

static int write_module(FILE *source, chart_code *code, chart_scripts *scripts,
                        ta_tinyscript_compiler *compiler) {
    fputs("export function membership(active:unknown){return (id:string)=>active[id]===true;}\n", source);
    for (unsigned i = 0; i < SYSTEM_VARIABLES; ++i) add_variable(scripts, ta_string(system_names[i]), true);
    uint32_t n = ta_image_data_count(code->image, code->chart);
    for (uint32_t i = 0; i < n; ++i) {
        ta_data_info data;
        if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK ||
            !identifier(data.id) || (data.id.length >= 3 && !memcmp(data.id.pointer, "$ts", 3)) ||
            !add_variable(scripts, data.id, false))
            return 0;
    }
    for (uint32_t i = 0; i < code->expressions; ++i) {
        ta_expression_info expr;
        if (ta_image_expression(code->image, (ta_chart_item){code->chart, i}, &expr) != TA_OK)
            return 0;
        if (expr.kind == TA_EXPRESSION_ITEM && code->loop_count < TA_COMPILE_MAX_CONTENT_NESTING) ++code->loop_count;
        if (expr.kind == TA_EXPRESSION_ITEM && identifier(expr.source) && !protected_location(expr.source))
            add_variable(scripts, expr.source, false);
        code->uses_in = code->uses_in || mentions(expr.source, "In");
        code->uses_processors = code->uses_processors || mentions(expr.source, "_ioprocessors");
    }
    uint8_t *entries = calloc((size_t)code->expressions + 1, 1);
    if (!entries) return 0;
    for (uint32_t i = 0; i < code->expressions; ++i) {
        ta_expression_info expr;
        if (ta_image_expression(code->image, (ta_chart_item){code->chart, i}, &expr) != TA_OK)
            return 0;
        int nbytes = (int)expr.source.length;
        const char *s = expr.source.pointer;
        /* SCXML reports a syntax error when it evaluates that expression.
         * Valid syntax with missing compiler support must still fail attach. */
        bool script = expr.kind == TA_EXPRESSION_SCRIPT || expr.kind == TA_EXPRESSION_GLOBAL_SCRIPT;
        if (script || expr.kind == TA_EXPRESSION_CONDITION ||
            expr.kind == TA_EXPRESSION_STRING || expr.kind == TA_EXPRESSION_VALUE ||
            expr.kind == TA_EXPRESSION_LOCATION) {
            ta_tinyscript_source input = {text("fragment.js"), {(const uint8_t *)s, expr.source.length}};
            ta_tinyscript_diagnostic diagnostic;
            ta_tinyscript_status result = ta_tinyscript_check_syntax(compiler,
                &(ta_tinyscript_syntax_request){
                    .source = &input,
                    .goal = script ? TA_TINYSCRIPT_PROGRAM_SYNTAX : TA_TINYSCRIPT_EXPRESSION_SYNTAX},
                &diagnostic);
            /* An ECMAScript expression statement can end in a semicolon.
             * Strip its terminator only if the remaining source is one
             * complete expression. Locations still require an assignment target. */
            if (result == TA_TINYSCRIPT_INVALID && !script && expr.kind != TA_EXPRESSION_LOCATION) {
                size_t end = input.text.length;
                while (end && strchr(" \t\n\r\v\f", s[end - 1])) --end;
                if (end && s[end - 1] == ';') {
                    input.text.length = end - 1;
                    result = ta_tinyscript_check_syntax(compiler,
                        &(ta_tinyscript_syntax_request){.source = &input, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX},
                        &diagnostic);
                    if (result == TA_TINYSCRIPT_OK) nbytes = (int)input.text.length;
                }
            }
            if (result == TA_TINYSCRIPT_INVALID) {
                fprintf(source, "function $tsE%u(){throw new SyntaxError('Invalid SCXML expression at byte %u');}\n", i, diagnostic.offset);
                entries[i] = LOCATION_ENTRY;
                continue;
            }
            if (result != TA_TINYSCRIPT_OK) goto fail;
        }
        switch (expr.kind) {
        case TA_EXPRESSION_CONDITION:
            fprintf(source, "function $tsE%u(){return !!(%.*s\n);}\n", i, nbytes, s);
            entries[i] = READ_ENTRY;
            break;
        case TA_EXPRESSION_STRING:
            fprintf(source, "function $tsE%u(){return String((%.*s\n));}\n", i, nbytes, s);
            entries[i] = READ_ENTRY;
            break;
        case TA_EXPRESSION_VALUE:
            fprintf(source, "function $tsE%u(){return (%.*s\n);}\n", i, nbytes, s);
            entries[i] = READ_ENTRY;
            break;
        case TA_EXPRESSION_SCRIPT:
        case TA_EXPRESSION_GLOBAL_SCRIPT: {
            ta_tinyscript_bytes body = {(const uint8_t *)s, expr.source.length};
            if (expr.kind == TA_EXPRESSION_SCRIPT) {
                /* Action-level lexicals live for one execution. var declarations
                 * still belong to the script's global variable environment. */
                size_t size = (size_t)expr.source.length + 4;
                if (size < expr.source.length) goto fail;
                char *block = scripts->blocks[i] = malloc(size);
                if (!block) goto fail;
                memcpy(block, "{\n", 2);
                memcpy(block + 2, s, expr.source.length);
                memcpy(block + 2 + expr.source.length, "\n}", 2);
                body = (ta_tinyscript_bytes){(const uint8_t *)block, size};
            }
            snprintf(code->script_names[i], sizeof *code->script_names, "$tsScript%u", i);
            add_script(scripts, code->script_names[i], body);
            break;
        }
        case TA_EXPRESSION_CONTENT:
            break;
        case TA_EXPRESSION_ITEM:
        case TA_EXPRESSION_LOCATION:
            if (protected_location(expr.source) ||
                (expr.kind == TA_EXPRESSION_ITEM && !identifier(expr.source)))
                break;
            fprintf(source,
                    "function $tsE%u($tsValue:unknown,$tsWrite:unknown){if($tsWrite){%.*s=$tsValue;}"
                    "else{return (%.*s);}}\n",
                    i, nbytes, s, nbytes, s);
            entries[i] = LOCATION_ENTRY;
            break;
        default:
            goto fail;
        }
    }
    if (!write_dispatch(source, entries, code->expressions)) goto fail;
    free(entries);
    fputs("export function literal(v:string){return v;}export function "
          "parseContent(v:string){return JSON.parse(v);}"
          "export function loopValues(a:unknown){if(!Array.isArray(a))return undefined;"
          "const out=[];for(let i=0;i<a.length;i++){out.push(a[i]);}return out;}"
          "export function loopLength(a:unknown){return Array.isArray(a)?Number(a.length):-1;}"
          "export function loopValue(a:unknown,i:number){return a[i];}"
          "export function dictionary(){return Object.create(null);}"
          "export function hasField(obj:unknown,key:string){return Object.hasOwn(obj,key);}"
          "export function getField(obj:unknown,key:string){return obj[key];}"
          "export function setField(obj:unknown,key:string,v:unknown){obj[key]=v;}"
          "export function addProcessor(obj:unknown,key:string,location:string,alias:string){"
          "const entry={location};obj[key]=entry;if(alias) obj[alias]=entry;}"
          "export function "
          "event(name:unknown,type:number,sendid:unknown,origin:unknown,origintype:unknown,"
          "invokeid:unknown,raw:unknown,data:unknown){return "
          "{name:typeof name===\"number\"?$tsEventName(name):name,"
          "type:type===0?\"platform\":type===1?\"internal\":\"external\","
          "sendid,origin,origintype,invokeid,raw,data};}\n",
          source);
    if (!write_event_names(source, code)) return 0;
    static const unsigned char dom_source[] = {
#include "scxml-dom.inc"
    };
    return fwrite(dom_source, 1, sizeof dom_source, source) == sizeof dom_source && !ferror(source);
fail:
    free(entries);
    return 0;
}

static void detach(void *context, void *attached) {
    (void)context;
    chart_code *code = attached;
    if (!code) return;
    free(code->script_names);
    free(code->prepared.data);
    free(code->wasm.data);
    free(code);
}

static ta_status attach(void *context, const ta_datamodel_chart *chart, void **attached) {
    chart_code *code = calloc(1, sizeof *code);
    FILE *f = tmpfile();
    chart_scripts scripts = {0};
    uint32_t expressions = 0;
    ta_tinyscript_buffer scratch = region(COMPILE_SPACE);
    ta_tinyscript_buffer parser = region(COMPILE_SPACE);
    ta_tinyscript_compiler *compiler;
    char *source = NULL;
    ta_status status = TA_ERROR_NO_MEMORY;
    if (!code || !f || !scratch.data || ta_tinyscript_compiler_init(parser, &compiler) != TA_TINYSCRIPT_OK) goto done;
    code->chart = chart->chart;
    code->image = chart->image;
    code->states = ta_image_state_count(code->image, code->chart);
    code->expressions = ta_image_expression_count(code->image, code->chart);
    code->wasm = region(IMAGE_SPACE);
    code->prepared = region(PREPARED_SPACE);
    expressions = code->expressions;
    /* At most one source per expression, plus the expression module; a variable per system
     * variable, <data> and <foreach> item. Keep names and source bytes through emit. */
    uint32_t data_count = ta_image_data_count(code->image, code->chart);
    if (expressions > UINT32_MAX - 2 || data_count > UINT32_MAX - SYSTEM_VARIABLES - expressions) goto done;
    scripts.variables = calloc(SYSTEM_VARIABLES + data_count + expressions, sizeof *scripts.variables);
    scripts.sources = calloc(expressions + 2, sizeof *scripts.sources);
    scripts.exports = calloc(expressions + 1, sizeof *scripts.exports);
    scripts.blocks = calloc(expressions + 1, sizeof *scripts.blocks);
    code->script_names = calloc(expressions + 1, sizeof *code->script_names);
    if (!code->wasm.data || !code->prepared.data || !scripts.sources || !scripts.exports ||
        !scripts.blocks || !code->script_names || !scripts.variables) goto done;
    status = TA_ERROR_UNSUPPORTED;
    if (!write_module(f, code, &scripts, compiler) || !(source = read_stream(f))) goto done;
    scripts.sources[0] = (ta_tinyscript_source){text("chart.ts"), text(source)};
    code->loop_base = VARIABLE_BASE + scripts.variable_count - SYSTEM_VARIABLES;
    code->slot_count = code->loop_base + code->loop_count;
    ta_tinyscript_compile_request request = {
        .sources = scripts.sources, .source_count = scripts.count + 1,
        .scripts = scripts.exports, .script_count = scripts.count, .workspace = scratch,
        .session_variables = scripts.variables, .session_variable_count = scripts.variable_count};
    ta_tinyscript_compile_result compiled = {.image = code->wasm};
    if (ta_tinyscript_compile_with(compiler, &request, &compiled) != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "chart source %u byte %u: %s\n", compiled.diagnostic.source, compiled.diagnostic.offset,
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
    if (scripts.blocks)
        for (uint32_t i = 0; i < expressions; ++i) free(scripts.blocks[i]);
    free(scripts.blocks);
    free(scripts.sources);
    free(scripts.exports);
    free(scripts.variables);
    free(source);
    if (f) fclose(f);
    free(parser.data);
    free(scratch.data);
    return status;
}

static ta_tinyscript_status run_status(chart_instance *instance, const char *name,
                                       const uint32_t *slots, uint32_t count) {
    ta_tinyscript_call_request call = {text(name), slots, count};
    ta_tinyscript_outcome result;
    ta_tinyscript_status status = ta_tinyscript_call(instance->realm, &call);
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(instance->realm, 1000000, &result)
                                      : status;
}

static int run(chart_instance *instance, const char *name, const uint32_t *slots, uint32_t count) {
    return run_status(instance, name, slots, count) == TA_TINYSCRIPT_DONE;
}

static int put_text(chart_instance *instance, uint32_t slot, ta_string_view s) {
    uint8_t units[8192];
    ta_tinyscript_buffer storage = {units, sizeof units, 0};
    ta_tinyscript_bytes input = {(const uint8_t *)s.pointer, s.length};
    if (ta_tinyscript_decode_utf8(input, &storage) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
                                 .bytes = {units, storage.length}};
    return ta_tinyscript_write_slot(instance->realm, slot, &value) == TA_TINYSCRIPT_OK;
}

/* The system variables a chart's code can read: _sessionid and _name always, _ioprocessors and In
 * only when the code names them (else their slots stay undefined, which nothing can see). */
static int initialize_system(chart_instance *instance, const ta_datamodel_system_variables *vars) {
    const uint32_t processor[] = {PROCESSORS, FIELD_KEY, FIELD_VALUE, EXPRESSION};
    const uint32_t membership = ACTIVE;
    if (!vars || !put_text(instance, SESSION_ID, vars->sessionid) || !put_text(instance, CHART_NAME, vars->name))
        return 0;
    if (instance->code->uses_processors) {
        if (!run(instance, "dictionary", NULL, 0) ||
            ta_tinyscript_save_result(instance->realm, PROCESSORS) != TA_TINYSCRIPT_OK)
            return 0;
        for (uint32_t i = 0; i < vars->io_processor_count; ++i) {
            const ta_io_processor_entry *entry = &vars->io_processors[i];
            const char *alias =
                same(entry->type, "http://www.w3.org/TR/scxml/#SCXMLEventProcessor")       ? "scxml"
                : same(entry->type, "http://www.w3.org/TR/scxml/#BasicHTTPEventProcessor") ? "basichttp"
                                                                                           : "";
            if (!put_text(instance, EXPRESSION, ta_string(alias)) ||
                !put_text(instance, FIELD_KEY, entry->type) ||
                !put_text(instance, FIELD_VALUE, entry->location) ||
                !run(instance, "addProcessor", processor, 4))
                return 0;
        }
    }
    /* The slots are the variables (d-session-variables); _event stays undefined until an event. */
    return !instance->code->uses_in ||
           (run(instance, "dictionary", NULL, 0) &&
            ta_tinyscript_save_result(instance->realm, ACTIVE) == TA_TINYSCRIPT_OK &&
            run(instance, "membership", &membership, 1) &&
            ta_tinyscript_save_result(instance->realm, IN_FUNCTION) == TA_TINYSCRIPT_OK);
}

static bool ensure_dom(chart_instance *instance) {
    if (!instance->has_dom)
        instance->has_dom = run(instance, "createDom", NULL, 0) &&
            ta_tinyscript_save_result(instance->realm, DOM) == TA_TINYSCRIPT_OK;
    return instance->has_dom;
}

static bool import_payload(chart_instance *instance, uint32_t slot, ta_payload id) {
    if (!id) return ta_tinyscript_write_slot(instance->realm, slot, NULL) == TA_TINYSCRIPT_OK;
    const message_data *message = (const message_data *)(uintptr_t)id;
    if (ta_tinyscript_write_cbor_slot(instance->realm, &(ta_tinyscript_cbor_write){
            .slot = slot, .message = {message->bytes, message->size}, .scratch = runtime()->scratch}) !=
        TA_TINYSCRIPT_OK)
        return false;
    if (!message->dom_size) return true;
    const uint32_t args[] = {DOM, slot, DOM_METADATA};
    return ensure_dom(instance) && ta_tinyscript_write_cbor_slot(instance->realm, &(ta_tinyscript_cbor_write){
               .slot = DOM_METADATA, .message = {message->bytes + message->size, message->dom_size},
               .scratch = runtime()->scratch}) == TA_TINYSCRIPT_OK &&
           run(instance, "unpackDocuments", args, 3) &&
           ta_tinyscript_save_result(instance->realm, slot) == TA_TINYSCRIPT_OK;
}

static void release(void *context, ta_payload id) {
    if (id && !--((message_data *)(uintptr_t)id)->refs) {
        free((void *)(uintptr_t)id);
        --((observation *)context)->live_payloads;
    }
}

static ta_status create(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    chart_instance *instance = calloc(1, sizeof *instance);
    if (!instance) {
        release(context, start->init);
        return TA_ERROR_NO_MEMORY;
    }
    instance->code = start->chart_context;
    instance->has_initial_data = start->init != 0;
    if (instance->code->uses_in) instance->membership = calloc(instance->code->states, 1);
    thread_runtime *shared = runtime();
    if ((instance->code->uses_in && !instance->membership) || !shared ||
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){
            .module = instance->code->module, .workspace = {NULL, REALM_SPACE, 0}, .slot_count = instance->code->slot_count,
            .executor = shared->executor}, &instance->realm) !=
            TA_TINYSCRIPT_OK ||
        !import_payload(instance, INIT_DATA, start->init) ||
        !initialize_system(instance, start->system_variables)) {
        release(context, start->init);
        if (instance->realm) ta_tinyscript_close_realm(instance->realm);
        free(instance->membership);
        free(instance);
        return TA_ERROR_EXECUTION;
    }
    release(context, start->init); /* Core moves this reference into create. */
    *handle = (uintptr_t)instance;
    return TA_OK;
}

static void destroy(const ta_datamodel_call *call) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    ta_tinyscript_close_realm(instance->realm);
    free(instance->membership);
    free(instance);
}

static int refresh_states(chart_instance *instance, const ta_datamodel_environment *environment) {
    chart_code *code = instance->code;
    if (!environment || !code->uses_in) return 1;
    const uint32_t slots[] = {ACTIVE, FIELD_KEY, FIELD_VALUE};
    for (uint32_t i = 0; i < code->states; ++i) {
        uint8_t active = !!ta_datamodel_environment_in(environment, i);
        if (instance->membership[i] == active) continue;
        ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_BOOLEAN_VALUE, .number = active};
        if (!put_text(instance, FIELD_KEY, ta_image_state_name(code->image, code->chart, i)) ||
            ta_tinyscript_write_slot(instance->realm, FIELD_VALUE, &value) != TA_TINYSCRIPT_OK ||
            !run(instance, "setField", slots, 3))
            return 0;
        instance->membership[i] = active;
    }
    return 1;
}

static int xml_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

/* A flat preorder table preserves element order at any XML nesting depth.
 * The guest receives a single CBOR value and supplies this realm's DOM views. */
static ta_status read_xml(chart_instance *instance, ta_string_view markup) {
    ta_allocator allocator = ta_compile_default_allocator();
    ta_growable_arena arena;
    ta_growable_arena_init(&arena, &(ta_growable_arena_config){sizeof(ta_growable_arena_config), 0, 0, &allocator});
    ta_diagnostics diagnostics = {.arena = &arena};
    ta_vector_init(&diagnostics.list, &allocator, sizeof(ta_diagnostic));
    int no_memory = 0;
    ta_xml_parse_request request = {.source = markup, .diagnostics = &diagnostics,
        .allocator = &allocator, .file = "SCXML content", .out_of_memory = &no_memory};
    const ta_xml_node *node = ta_xml_parse(&arena, &request);
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){0}, &allocator);
    ta_status status = no_memory || diagnostics.out_of_memory || diagnostics.list.out_of_memory
        ? TA_ERROR_NO_MEMORY : TA_ERROR_INVALID;
    if (node) {
        ta_cbor_write_array(&writer, 2);
        ta_cbor_write_text(&writer, markup);
        ta_cbor_write_array(&writer, TA_CBOR_COUNT_LATER);
        uint32_t depth = 0;
        while (node) {
            ta_cbor_write_array(&writer, 5);
            ta_cbor_write_uint(&writer, depth);
            ta_cbor_write_text(&writer, ta_string(node->prefix ? node->prefix : ""));
            ta_cbor_write_text(&writer, ta_string(node->name));
            ta_cbor_write_text(&writer, ta_string(node->namespace_uri ? node->namespace_uri : ""));
            ta_cbor_write_map(&writer, TA_CBOR_COUNT_LATER);
            for (const ta_xml_attribute *attr = node->attributes; attr; attr = attr->next) {
                ta_cbor_write_text(&writer, ta_string(attr->name));
                ta_cbor_write_text(&writer, (ta_string_view){attr->value, attr->value_length});
            }
            ta_cbor_write_end(&writer);
            if (node->first) { node = node->first; ++depth; continue; }
            while (node->parent && !node->next) { node = node->parent; --depth; }
            node = node->next;
        }
        ta_cbor_write_end(&writer);
        ta_bytes wire;
        status = ta_cbor_writer_bytes(&writer, &wire);
        const uint32_t args[] = {DOM, DOM_WIRE};
        if (status == TA_OK && (!ensure_dom(instance) ||
            ta_tinyscript_write_cbor_slot(instance->realm, &(ta_tinyscript_cbor_write){
                .slot = DOM_WIRE, .message = {wire.pointer, wire.length}, .scratch = runtime()->scratch}) !=
                TA_TINYSCRIPT_OK ||
            !run(instance, "readDocument", args, 2))) status = TA_ERROR_EXECUTION;
    }
    ta_cbor_writer_free(&writer);
    ta_vector_free(&diagnostics.list);
    ta_growable_arena_free(&arena);
    return status;
}

static ta_status read_content(chart_instance *instance, ta_string_view text_value) {
    uint32_t start = 0;
    while (start < text_value.length && xml_space(text_value.pointer[start]))
        ++start;
    if (start < text_value.length && text_value.pointer[start] == '<') {
        ta_status status = read_xml(instance, text_value);
        if (status != TA_ERROR_INVALID) return status;
    }
    const uint32_t slot = FIELD_VALUE;
    if (!put_text(instance, slot, text_value)) return TA_ERROR_NO_MEMORY;
    if (start < text_value.length && strchr("{[\"-0123456789tfn", text_value.pointer[start])) {
        ta_tinyscript_status status = run_status(instance, "parseContent", &slot, 1);
        if (status == TA_TINYSCRIPT_DONE) return TA_OK;
        if (status != TA_TINYSCRIPT_THROWN) return TA_ERROR_EXECUTION;
    }
    char *normalized = malloc((size_t)text_value.length + 1);
    if (!normalized) return TA_ERROR_NO_MEMORY;
    uint32_t n = 0;
    int space = 0;
    for (uint32_t i = start; i < text_value.length; ++i) {
        char ch = text_value.pointer[i];
        if (xml_space(ch))
            space = 1;
        else {
            if (space && n) normalized[n++] = ' ';
            normalized[n++] = ch;
            space = 0;
        }
    }
    int ok = put_text(instance, slot, (ta_string_view){normalized, n}) &&
             run(instance, "literal", &slot, 1);
    free(normalized);
    return ok ? TA_OK : TA_ERROR_EXECUTION;
}

static ta_status evaluate(const ta_datamodel_call *call, uint32_t id, int write) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    observation *stats = call->datamodel;
    if (id < instance->code->expressions) {
        ta_expression_info expr;
        if (ta_image_expression(instance->code->image, (ta_chart_item){instance->code->chart, id},
                                &expr) != TA_OK)
            return TA_ERROR_INVALID;
        if (!write && expr.kind == TA_EXPRESSION_CONTENT) {
            ++stats->evaluations;
            ta_status status = read_content(instance, expr.source);
            if (status != TA_OK) ++stats->errors;
            return status;
        }
        if (write && ((expr.kind == TA_EXPRESSION_LOCATION && protected_location(expr.source)) ||
                      (expr.kind == TA_EXPRESSION_ITEM &&
                       (!identifier(expr.source) || protected_location(expr.source)))))
            return TA_ERROR_EXECUTION;
    }
    ++stats->evaluations;
    ta_tinyscript_value number = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = id};
    const uint32_t slots[] = {EXPRESSION, VALUE};
    if (refresh_states(instance, call->environment)) {
        ta_tinyscript_status status = TA_TINYSCRIPT_INVALID;
        if (!write && id < instance->code->expressions && instance->code->script_names[id][0])
            status = run_status(instance, instance->code->script_names[id], NULL, 0);
        else if (ta_tinyscript_write_slot(instance->realm, EXPRESSION, &number) == TA_TINYSCRIPT_OK)
            status = run_status(instance, write ? "write" : "read", slots, write ? 2u : 1u);
        if (status == TA_TINYSCRIPT_DONE) return TA_OK;
        if (status == TA_TINYSCRIPT_THROWN) {
            /* The processor queues error.execution. The chart decides how to
             * handle that event and must still reach its passing final state. */
            ++stats->exceptions;
            return TA_ERROR_EXECUTION;
        }
    }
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
    if (instance->has_initial_data) {
        const uint32_t args[] = {INIT_DATA, FIELD_KEY};
        ta_tinyscript_value value;
        ta_tinyscript_buffer scalar = {0};
        if (!put_text(instance, FIELD_KEY, data.id) || !run(instance, "hasField", args, 2) ||
            ta_tinyscript_read_result(instance->realm, &scalar, &value) != TA_TINYSCRIPT_OK ||
            value.kind != TA_TINYSCRIPT_BOOLEAN_VALUE)
            return TA_ERROR_EXECUTION;
        if (value.number != 0) {
            return run(instance, "getField", args, 2) &&
                   ta_tinyscript_save_result(instance->realm, VARIABLE_BASE + i) == TA_TINYSCRIPT_OK
                ? TA_OK : TA_ERROR_EXECUTION;
        }
    }
    if (data.expression == TA_NIL) return TA_OK;
    /* <data> i is the chart's variable in slot VARIABLE_BASE + i (write_module). */
    if (evaluate(call, data.expression, 0) != TA_OK) return TA_ERROR_EXECUTION;
    return ta_tinyscript_save_result(instance->realm, VARIABLE_BASE + i) == TA_TINYSCRIPT_OK ? TA_OK : TA_ERROR_EXECUTION;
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

static ta_status script(const ta_datamodel_call *call, ta_expression expr) {
    return evaluate(call, expr, 0);
}

static ta_status assign_string(const ta_datamodel_call *call, ta_expression expr,
                               ta_string_view value) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    return put_text(instance, VALUE, value) ? evaluate(call, expr, 1) : TA_ERROR_EXECUTION;
}

static ta_status bind_event(const ta_datamodel_call *call, const ta_event_view *event) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    if (event->type > TA_EVENT_TYPE_EXTERNAL) {
        ++((observation *)call->datamodel)->errors;
        return TA_ERROR_UNSUPPORTED;
    }
    const uint32_t slots[] = {EVENT_NAME,  EVENT_TYPE, SEND_ID, ORIGIN,
                              ORIGIN_TYPE, INVOKE_ID,  RAW,     EVENT_DATA};
    const ta_string_view fields[] = {event->name,       {NULL, 0},
                                     event->sendid,     event->origin,
                                     event->origintype, event->invokeid,
                                     event->raw};
    ta_string_view known = ta_image_event_name(instance->code->image, event->name_id);
    bool literal = event_literal(event->name) && known.length == event->name.length &&
                   !memcmp(known.pointer, event->name.pointer, known.length);
    ta_tinyscript_value name_id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = event->name_id};
    ta_tinyscript_value type = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = event->type};
    if ((literal && ta_tinyscript_write_slot(instance->realm, EVENT_NAME, &name_id) != TA_TINYSCRIPT_OK) ||
        ta_tinyscript_write_slot(instance->realm, EVENT_TYPE, &type) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    for (unsigned i = literal ? 2 : 0; i < sizeof fields / sizeof fields[0]; ++i) {
        if (i == 1) continue;
        if (i < 2 || fields[i].length) {
            if (!put_text(instance, slots[i], fields[i])) return TA_ERROR_EXECUTION;
        } else if (ta_tinyscript_write_slot(instance->realm, slots[i], NULL) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    }
    if (!import_payload(instance, EVENT_DATA, event->data) || !run(instance, "event", slots, 8) ||
        ta_tinyscript_save_result(instance->realm, EVENT) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return TA_OK;
}

static ta_status log_text(const ta_datamodel_call *call, ta_expression expr, ta_string_view *out) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    thread_runtime *shared = runtime();
    if (!shared) return TA_ERROR_EXECUTION;
    uint8_t units[sizeof shared->log * 2];
    ta_tinyscript_buffer storage = {units, sizeof units, 0};
    ta_tinyscript_value result;
    if (evaluate(call, expr, 0) != TA_OK) return TA_ERROR_EXECUTION;
    const uint32_t args[] = {DOM, VALUE};
    if (instance->has_dom && (ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
        !run(instance, "documentText", args, 2))) return TA_ERROR_EXECUTION;
    if (ta_tinyscript_read_result(instance->realm, &storage, &result) != TA_TINYSCRIPT_OK ||
        result.kind != TA_TINYSCRIPT_STRING_VALUE)
        return TA_ERROR_EXECUTION;
    ta_tinyscript_buffer utf8 = {(uint8_t *)shared->log, sizeof shared->log, 0};
    if (ta_tinyscript_encode_utf8(result.bytes, &utf8) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    *out = (ta_string_view){shared->log, (uint32_t)utf8.length};
    return TA_OK;
}

/* Each nested loop roots its own shallow copy. Changes to the original
 * array cannot replace the next item, while object identities stay live. */
static ta_status foreach_begin(const ta_datamodel_call *call, ta_expression expr,
                               ta_datamodel_loop *loop) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    if (instance->loops >= instance->code->loop_count) return TA_ERROR_NO_MEMORY;
    uint32_t slot = instance->code->loop_base + instance->loops;
    uint32_t input = VALUE;
    if (evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_save_result(instance->realm, input) != TA_TINYSCRIPT_OK ||
        !run(instance, "loopValues", &input, 1) ||
        ta_tinyscript_save_result(instance->realm, slot) != TA_TINYSCRIPT_OK ||
        !run(instance, "loopLength", &slot, 1))
        return TA_ERROR_EXECUTION;
    ta_tinyscript_value result;
    ta_tinyscript_buffer storage = {0};
    if (ta_tinyscript_read_result(instance->realm, &storage, &result) != TA_TINYSCRIPT_OK ||
        result.kind != TA_TINYSCRIPT_NUMBER_VALUE ||
        !(result.number >= 0 && result.number <= UINT32_MAX)) {
        ta_tinyscript_write_slot(instance->realm, slot, NULL);
        return TA_ERROR_EXECUTION;
    }
    ++instance->loops;
    loop->iter = slot;
    loop->n = (uint32_t)result.number;
    return TA_OK;
}

static ta_status foreach_item(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    if (loop->iter < instance->code->loop_base || loop->iter >= instance->code->loop_base + instance->loops)
        return TA_ERROR_INVALID;
    const uint32_t slots[] = {(uint32_t)loop->iter, FIELD_KEY};
    ta_tinyscript_value index = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = loop->i};
    if (ta_tinyscript_write_slot(instance->realm, FIELD_KEY, &index) != TA_TINYSCRIPT_OK ||
        !run(instance, "loopValue", slots, 2) ||
        ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
        evaluate(call, loop->item, 1) != TA_OK)
        return TA_ERROR_EXECUTION;
    if (loop->index == TA_NIL) return TA_OK;
    if (ta_tinyscript_write_slot(instance->realm, VALUE, &index) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return evaluate(call, loop->index, 1);
}

static void foreach_end(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    if (!instance->loops || loop->iter != instance->code->loop_base + instance->loops - 1) return;
    ta_tinyscript_write_slot(instance->realm, (uint32_t)loop->iter, NULL);
    --instance->loops;
}

static ta_status capture(const ta_datamodel_call *call, const ta_datamodel_capture *request,
                         ta_payload *out) {
    chart_instance *instance = (chart_instance *)(uintptr_t)call->instance;
    *out = 0;
    if (request->content != TA_NIL) {
        if (evaluate(call, request->content, 0) != TA_OK ||
            ta_tinyscript_save_result(instance->realm, CAPTURE) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    } else {
        if (!request->param_count && !request->namelist_count) return TA_OK;
        if (!run(instance, "dictionary", NULL, 0) ||
            ta_tinyscript_save_result(instance->realm, CAPTURE) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
        const uint32_t args[] = {CAPTURE, FIELD_KEY, VALUE};
        for (uint32_t i = 0; i < request->namelist_count + request->param_count; ++i) {
            bool named = i < request->namelist_count;
            uint32_t j = named ? i : i - request->namelist_count;
            ta_expression id = named ? request->namelist[j] : request->params[2 * j + 1];
            ta_string_view name;
            if (named) {
                ta_expression_info expr;
                if (ta_image_expression(instance->code->image,
                                        (ta_chart_item){instance->code->chart, id}, &expr) != TA_OK)
                    return TA_ERROR_INVALID;
                name = expr.source;
            } else
                name = ta_image_string(instance->code->image, request->params[2 * j]);
            if (evaluate(call, id, 0) != TA_OK ||
                ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
                !put_text(instance, FIELD_KEY, name) || !run(instance, "setField", args, 3))
                return TA_ERROR_EXECUTION;
        }
    }
    if (instance->has_dom) {
        const uint32_t args[] = {DOM, CAPTURE}, pair = DOM_WIRE;
        if (!run(instance, "packDocuments", args, 2) ||
            ta_tinyscript_save_result(instance->realm, pair) != TA_TINYSCRIPT_OK ||
            !run(instance, "firstPart", &pair, 1) ||
            ta_tinyscript_save_result(instance->realm, CAPTURE) != TA_TINYSCRIPT_OK ||
            !run(instance, "secondPart", &pair, 1) ||
            ta_tinyscript_save_result(instance->realm, DOM_METADATA) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    }
    for (size_t capacity = 128; capacity <= REALM_SPACE; capacity *= 2) {
        message_data *message = malloc(sizeof *message + capacity);
        if (!message) return TA_ERROR_NO_MEMORY;
        ta_tinyscript_buffer bytes = {message->bytes, capacity, 0};
        ta_tinyscript_status status =
            ta_tinyscript_read_cbor_slot(instance->realm,
                &(ta_tinyscript_cbor_read){.slot = CAPTURE, .scratch = runtime()->scratch}, &bytes);
        message->dom_size = 0;
        if (status == TA_TINYSCRIPT_OK && instance->has_dom) {
            ta_tinyscript_buffer meta = {message->bytes + bytes.length, capacity - bytes.length, 0};
            status = ta_tinyscript_read_cbor_slot(instance->realm,
                &(ta_tinyscript_cbor_read){.slot = DOM_METADATA, .scratch = runtime()->scratch}, &meta);
            /* The empty CBOR array has a one-byte encoding. Its side table
             * adds nothing to a plain payload, even in a realm that read XML. */
            if (meta.length > 1) message->dom_size = meta.length;
        }
        if (status == TA_TINYSCRIPT_OK) {
            message->size = bytes.length;
            message->refs = 1;
            *out = (uintptr_t)message;
            ++((observation *)call->datamodel)->live_payloads;
            ta_tinyscript_write_slot(instance->realm, CAPTURE, NULL);
            ta_tinyscript_write_slot(instance->realm, DOM_WIRE, NULL);
            ta_tinyscript_write_slot(instance->realm, DOM_METADATA, NULL);
            return TA_OK;
        }
        free(message);
        if (status != TA_TINYSCRIPT_LIMIT) return TA_ERROR_UNSUPPORTED;
    }
    return TA_ERROR_NO_MEMORY;
}

static void retain(void *context, ta_payload id) {
    (void)context;
    if (id) ++((message_data *)(uintptr_t)id)->refs;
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
                                           .assign_string = assign_string,
                                           .script = script,
                                           .log = log_text,
                                           .eval_string = log_text,
                                           .foreach_begin = foreach_begin,
                                           .foreach_item = foreach_item,
                                           .foreach_end = foreach_end,
                                           .capture = capture,
                                           .retain = retain,
                                           .release = release};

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
static bool http_form(const message_data *data, ta_http_post *post, ta_http_field *fields, ta_buffer room) {
    if (!data) return true;
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, (ta_bytes){data->bytes, data->size});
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
        if (ta_cbor_diagnostic((ta_bytes){data->bytes + start, reader.at - start}, &out) != TA_OK) return false;
        fields[i].value = (ta_string_view){out.pointer, (uint32_t)out.length};
        room.length += out.length;
    }
    return ta_cbor_read(&reader, &item) == 0;
}

static bool http_loopback(ta_system *system, const ta_effect *effect, observation *stats) {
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
    if (!http_form((const message_data *)(uintptr_t)effect->payload, &post, fields,
                   (ta_buffer){values, sizeof values, 0}) ||
        ta_http_encode_post(&post, &bytes) != TA_OK ||
        ta_http_parse_request((ta_bytes){wire, bytes.length}, &scratch, &incoming) != TA_OK) return false;

    size_t capacity = bytes.length * 2 + 64;
    message_data *payload = malloc(sizeof *payload + capacity);
    if (!payload) return false;
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){payload->bytes, capacity, 0}, NULL);
    ta_cbor_write_map(&writer, incoming.field_count);
    for (uint32_t i = 0; i < incoming.field_count; ++i) {
        ta_cbor_write_text(&writer, incoming.fields[i].name);
        ta_cbor_write_text(&writer, incoming.fields[i].value);
    }
    ta_bytes data;
    if (ta_cbor_writer_bytes(&writer, &data) != TA_OK) { free(payload); return false; }
    payload->size = data.length;
    payload->dom_size = 0;
    payload->refs = 1;
    ++stats->live_payloads;
    event.name = incoming.event;
    event.origin = ta_string(HTTP_LOCATION);
    event.origintype = ta_string(TA_BASIC_HTTP_TYPE);
    event.raw = (ta_string_view){wire, (uint32_t)bytes.length};
    event.data = (uintptr_t)payload;
    if (ta_system_send(system, &event) == TA_OK) return true;
    release(stats, event.data);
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
    observation stats = {0};
    int passed = 0;
    if (!compiled) goto done;
    ta_string_view bytes = ta_compile_image(compiled);
    if (ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image) != TA_OK) goto done;
    ta_io_processor_entry http = {ta_string(TA_BASIC_HTTP_TYPE), ta_string(HTTP_LOCATION)};
    ta_system_config config = {.size = sizeof config, .ticks_per_second = 1000, .io_processor_count = 1, .io_processors = &http};
    ta_datamodel_binding binding = {&vtable, &stats};
    size_t need;
    if (ta_system_layout(&image, &config, &need) != TA_OK || !(memory = malloc(need))) goto done;
    ta_system_setup setup = {{memory, need}, &image, &config, &binding, 1, 0};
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
                if (!http_loopback(system, &effects[i], &stats)) ++stats.errors;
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
            passed = pass == 1 && !fail && finished == 1 && !stats.errors;
            break;
        }
        if (result.status == TA_RUN_FAULT) break;
    }
done:
    if (system) ta_system_deinit(system);
    if (stats.live_payloads) {
        fprintf(stderr, "%u payloads still live after system teardown\n", stats.live_payloads);
        passed = 0;
    }
    free(memory);
    ta_compile_free(compiled);
    printf("%s %s (%u Tinyscript evaluations, %u guest exceptions, %u adapter errors)\n", passed ? "PASS" : "FAIL", path,
           stats.evaluations, stats.exceptions, stats.errors);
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
