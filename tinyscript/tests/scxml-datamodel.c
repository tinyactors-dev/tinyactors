/* The SCXML adapter (scxml-datamodel.h). TinyActors executes the chart, while every expression
 * and assignment runs in one Tinyscript realm per SCXML session. */
#include "tinyscript.h"
#include "scxml-datamodel.h"
#include <tinyactors/system.h>
#include <tinyactors/cbor.h>
#include <tinyactors/compile.h>
#include <tinyactors/table.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

/* A chart's variable: a <data> id or a <foreach> item it does not declare, and its slot. The
 * name is a view into the image, which outlives the attachment. */
typedef struct {
    ta_string_view name;
    uint32_t slot;
} chart_variable;

typedef struct {
    const ta_image *image;
    uint64_t hash; /* The image's content hash: with chart, what a session's blob names. */
    uint32_t segment; /* The host's segment of the attachment, which a snapshot names. */
    chart_variable *variables;
    uint32_t variable_count;
    uint32_t chart, expressions, states, slot_count;
    uint32_t loop_base, loop_count; /* The slots of nested <foreach> copies. */
    ta_tinyscript_buffer wasm, prepared;
    ta_tinyscript_module *module;
    char (*script_names)[32];
    char (*declare_names)[32]; /* A chart-level script's declare entry, made again on a wake. */
    bool uses_in, uses_processors; /* The chart's code names In or _ioprocessors. */
} chart_code;

typedef struct {
    chart_code *code;
    bool has_initial_data, has_dom, has_event;
    ta_tinyscript_invocation *realm;
    uint8_t *old_variables; /* After the deserialize of another chart's blob: its "v", until migrate. */
    size_t old_size;
    uint8_t *membership;
    uint32_t loops;
} chart_instance;

typedef struct {
    uint32_t refs;
    size_t size, dom_size;
    uint8_t bytes[];
} message_data;

typedef ta_scxml_observation observation;

/* Bytes the datamodel hands out (serialize, to_wire, payload_serialize, a snapshot's parts): valid
 * until its next call (datamodel.h). */
typedef struct {
    uint8_t *data;
    size_t length, capacity;
    bool failed;
} output_buffer;

struct ta_scxml_datamodel {
    observation observation;
    ta_allocator allocator;
    ta_table sessions; /* Rows: chart_instance *. */
    ta_table payloads; /* Rows: message_data *. */
    chart_code **charts; /* Attached, for a restore to find by segment and chart. */
    uint32_t chart_count, chart_capacity;
    output_buffer output;
    char error[256];
};

static chart_instance *instance_of(const ta_datamodel_call *call) {
    chart_instance **row = ta_table_get(&((ta_scxml_datamodel *)call->datamodel)->sessions, call->instance);
    return row ? *row : NULL;
}

static message_data *payload_of(const ta_scxml_datamodel *datamodel, ta_payload id) {
    message_data **row = id ? ta_table_get(&datamodel->payloads, id) : NULL;
    return row ? *row : NULL;
}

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
            ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = shared.memory, .allocator = heaps()},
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
    scripts->exports[index] = (ta_tinyscript_script){.source = index + 1, .export_name = text(name)};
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
            if (expr.kind == TA_EXPRESSION_GLOBAL_SCRIPT) {
                snprintf(code->declare_names[i], sizeof *code->declare_names, "$tsDeclare%u", i);
                scripts->exports[scripts->count - 1].declare_name = text(code->declare_names[i]);
            }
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
    ta_scxml_datamodel *datamodel = context;
    chart_code *code = attached;
    if (!code) return;
    for (uint32_t i = 0; i < datamodel->chart_count; ++i)
        if (datamodel->charts[i] == code) datamodel->charts[i] = datamodel->charts[--datamodel->chart_count];
    free(code->variables);
    free(code->script_names);
    free(code->declare_names);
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
    code->segment = chart->segment;
    ta_image_info info;
    ta_image_get_info(code->image, &info);
    code->hash = info.content_hash;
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
    code->declare_names = calloc(expressions + 1, sizeof *code->declare_names);
    if (!code->wasm.data || !code->prepared.data || !scripts.sources || !scripts.exports ||
        !scripts.blocks || !code->script_names || !code->declare_names || !scripts.variables) goto done;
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
    ta_tinyscript_status prepared;
    /* A chart that uses promises carries the promise driver: its image needs a larger workspace. */
    while ((prepared = ta_tinyscript_prepare(&prepare, &module)) == TA_TINYSCRIPT_LIMIT &&
           code->prepared.capacity < COMPILE_SPACE) {
        free(code->prepared.data);
        code->prepared = prepare.workspace = region(2 * code->prepared.capacity);
        if (!code->prepared.data) goto done;
    }
    if (prepared != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "chart image byte %u: %s\n", module.diagnostic.offset,
                module.diagnostic.message ? module.diagnostic.message : "prepare failed");
        goto done;
    }
    code->module = module.module;
    /* The chart's own variables, which a session's blob names (d-session-values). */
    status = TA_ERROR_NO_MEMORY;
    code->variable_count = scripts.variable_count - SYSTEM_VARIABLES;
    code->variables = calloc(code->variable_count + 1, sizeof *code->variables);
    if (!code->variables) goto done;
    for (uint32_t i = 0; i < code->variable_count; ++i) {
        const ta_tinyscript_session_variable *variable = &scripts.variables[SYSTEM_VARIABLES + i];
        code->variables[i] = (chart_variable){{(const char *)variable->name.data, (uint32_t)variable->name.length},
                                              variable->slot};
    }
    ta_scxml_datamodel *datamodel = context;
    if (datamodel->chart_count == datamodel->chart_capacity) {
        uint32_t capacity = datamodel->chart_capacity ? 2 * datamodel->chart_capacity : 8;
        chart_code **charts = realloc(datamodel->charts, capacity * sizeof *charts);
        if (!charts) goto done;
        datamodel->charts = charts;
        datamodel->chart_capacity = capacity;
    }
    datamodel->charts[datamodel->chart_count++] = code;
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

/* In, when the chart's code names it: a function over a dictionary of the active states, which
 * refresh_states keeps (a new session's membership is all inactive). */
static int initialize_membership(chart_instance *instance) {
    const uint32_t membership = ACTIVE;
    return !instance->code->uses_in ||
           (run(instance, "dictionary", NULL, 0) &&
            ta_tinyscript_save_result(instance->realm, ACTIVE) == TA_TINYSCRIPT_OK &&
            run(instance, "membership", &membership, 1) &&
            ta_tinyscript_save_result(instance->realm, IN_FUNCTION) == TA_TINYSCRIPT_OK);
}

/* The system variables a chart's code can read: _sessionid and _name always, _ioprocessors and In
 * only when the code names them (else their slots stay undefined, which nothing can see). */
static int initialize_system(chart_instance *instance, const ta_datamodel_system_variables *vars) {
    const uint32_t processor[] = {PROCESSORS, FIELD_KEY, FIELD_VALUE, EXPRESSION};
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
    return initialize_membership(instance);
}

static bool ensure_dom(chart_instance *instance) {
    if (!instance->has_dom)
        instance->has_dom = run(instance, "createDom", NULL, 0) &&
            ta_tinyscript_save_result(instance->realm, DOM) == TA_TINYSCRIPT_OK;
    return instance->has_dom;
}

static bool import_payload(chart_instance *instance, uint32_t slot, const message_data *message) {
    if (!message) return ta_tinyscript_write_slot(instance->realm, slot, NULL) == TA_TINYSCRIPT_OK;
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
    ta_scxml_datamodel *datamodel = context;
    message_data *message = payload_of(datamodel, id);
    if (message && !--message->refs) {
        free(message);
        ta_table_remove(&datamodel->payloads, id);
        --datamodel->observation.live_payloads;
    }
}

static void retain(void *context, ta_payload id) {
    message_data *message = payload_of(context, id);
    if (message) ++message->refs;
}

/* A new payload of one reference holding the CBOR value and its DOM side table; 0 when the heap
 * refused. */
typedef struct {
    ta_bytes value, documents;
} payload_parts;

static ta_payload payload_new(ta_scxml_datamodel *datamodel, const payload_parts *parts) {
    message_data *message = malloc(sizeof *message + parts->value.length + parts->documents.length);
    uint64_t handle = 0;
    message_data **row = message ? ta_table_add(&datamodel->payloads, &handle) : NULL;
    if (!row) {
        free(message);
        return 0;
    }
    if (parts->value.length) memcpy(message->bytes, parts->value.pointer, parts->value.length);
    if (parts->documents.length)
        memcpy(message->bytes + parts->value.length, parts->documents.pointer, parts->documents.length);
    message->refs = 1;
    message->size = parts->value.length;
    message->dom_size = parts->documents.length;
    *row = message;
    ++datamodel->observation.live_payloads;
    return handle;
}

/* A realm for a session of the chart, its system variables set; NULL when it cannot be had. */
static chart_instance *instance_open(chart_code *code, const ta_datamodel_system_variables *system) {
    chart_instance *instance = calloc(1, sizeof *instance);
    thread_runtime *shared = runtime();
    if (!instance) return NULL;
    instance->code = code;
    if (code->uses_in) instance->membership = calloc(code->states, 1);
    if ((code->uses_in && !instance->membership) || !shared ||
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){
            .module = code->module, .workspace = {NULL, REALM_SPACE, 0}, .slot_count = code->slot_count,
            .executor = shared->executor}, &instance->realm) != TA_TINYSCRIPT_OK ||
        !(system ? initialize_system(instance, system) : initialize_membership(instance))) {
        if (instance->realm) ta_tinyscript_close_realm(instance->realm);
        free(instance->membership);
        free(instance);
        return NULL;
    }
    return instance;
}

static void instance_close(chart_instance *instance) {
    ta_tinyscript_close_realm(instance->realm);
    free(instance->old_variables);
    free(instance->membership);
    free(instance);
}

/* The instance under a new handle; 0 when the table refused, the instance closed. */
static ta_status instance_add(ta_scxml_datamodel *datamodel, chart_instance *instance, uint64_t *handle) {
    chart_instance **row = ta_table_add(&datamodel->sessions, handle);
    if (!row) {
        instance_close(instance);
        return TA_ERROR_NO_MEMORY;
    }
    *row = instance;
    return TA_OK;
}

static ta_status create(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    ta_scxml_datamodel *datamodel = context;
    chart_instance *instance = instance_open(start->chart_context, start->system_variables);
    if (instance) instance->has_initial_data = start->init != 0;
    bool ok = instance && import_payload(instance, INIT_DATA, payload_of(datamodel, start->init));
    release(context, start->init); /* Core moves this reference into create. */
    if (!ok) {
        if (instance) instance_close(instance);
        return TA_ERROR_EXECUTION;
    }
    return instance_add(datamodel, instance, handle);
}

static void destroy(const ta_datamodel_call *call) {
    chart_instance *instance = instance_of(call);
    if (!instance) return;
    ta_table_remove(&((ta_scxml_datamodel *)call->datamodel)->sessions, call->instance);
    instance_close(instance);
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
    chart_instance *instance = instance_of(call);
    observation *stats = &((ta_scxml_datamodel *)call->datamodel)->observation;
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
    chart_instance *instance = instance_of(call);
    if (evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return evaluate(call, location, 1);
}

static ta_status initialize(const ta_datamodel_call *call, uint32_t i) {
    chart_instance *instance = instance_of(call);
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
    chart_instance *instance = instance_of(call);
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
    chart_instance *instance = instance_of(call);
    return put_text(instance, VALUE, value) ? evaluate(call, expr, 1) : TA_ERROR_EXECUTION;
}

static ta_status bind_event(const ta_datamodel_call *call, const ta_event_view *event) {
    chart_instance *instance = instance_of(call);
    if (event->type > TA_EVENT_TYPE_EXTERNAL) {
        ++((ta_scxml_datamodel *)call->datamodel)->observation.errors;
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
    if (!import_payload(instance, EVENT_DATA, payload_of(call->datamodel, event->data)) ||
        !run(instance, "event", slots, 8) || ta_tinyscript_save_result(instance->realm, EVENT) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    instance->has_event = true;
    return TA_OK;
}

static ta_status log_text(const ta_datamodel_call *call, ta_expression expr, ta_string_view *out) {
    chart_instance *instance = instance_of(call);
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
    chart_instance *instance = instance_of(call);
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
    chart_instance *instance = instance_of(call);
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
    chart_instance *instance = instance_of(call);
    if (!instance->loops || loop->iter != instance->code->loop_base + instance->loops - 1) return;
    ta_tinyscript_write_slot(instance->realm, (uint32_t)loop->iter, NULL);
    --instance->loops;
}

static ta_status capture(const ta_datamodel_call *call, const ta_datamodel_capture *request,
                         ta_payload *out) {
    chart_instance *instance = instance_of(call);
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
            uint64_t handle = 0;
            message_data **row = ta_table_add(&((ta_scxml_datamodel *)call->datamodel)->payloads, &handle);
            if (!row) {
                free(message);
                return TA_ERROR_NO_MEMORY;
            }
            message->size = bytes.length;
            message->refs = 1;
            *row = message;
            *out = handle;
            ++((ta_scxml_datamodel *)call->datamodel)->observation.live_payloads;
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


/* ---- a session stored as its values (d-session-values) ----------------------------------------
 * A blob is [1, the image's content hash, the chart index, {"v": {name: value} the chart's
 * variable slots, "e": _event once bound, "i": the init parameters while they can be read, "g" and
 * "l": the realm's globals and lexicals as ta_tinyscript_read_globals writes them}], each value the
 * value table's CBOR as ta_tinyscript_read_cbor_slot writes it. A value outside the table (a
 * function, a promise, an XML document) refuses the session, naming the variable. A function a
 * chart-level script declares is not stored: its declare entry makes it again on the wake. */

enum { BLOB_FORMAT = 1, CBOR_UNSIGNED = 0, CBOR_TEXT_MAJOR = 3, CBOR_ARRAY_MAJOR = 4, CBOR_MAP_MAJOR = 5,
       CBOR_BYTES_MAJOR = 2, CBOR_NULL_BYTE = 0xf6, MAX_VALUE_BYTES = 64 * 1024 * 1024 };

static bool output_reserve(output_buffer *out, size_t more) {
    if (out->failed || more > SIZE_MAX / 2 - out->length) return out->failed = true, false;
    size_t need = out->length + more;
    if (need <= out->capacity) return true;
    size_t capacity = out->capacity ? out->capacity : 256;
    while (capacity < need) capacity *= 2;
    uint8_t *data = realloc(out->data, capacity);
    if (!data) return out->failed = true, false;
    out->data = data;
    out->capacity = capacity;
    return true;
}

static void output_bytes(output_buffer *out, ta_bytes bytes) {
    if (!output_reserve(out, bytes.length)) return;
    if (bytes.length) memcpy(out->data + out->length, bytes.pointer, bytes.length);
    out->length += bytes.length;
}

/* A CBOR head of `major` and `value` in its shortest form. */
typedef struct {
    unsigned major;
    uint64_t value;
} cbor_head;

static void output_head(output_buffer *out, cbor_head head) {
    uint8_t bytes[9];
    size_t length = 1;
    unsigned shift = 0;
    if (head.value < 24) bytes[0] = (uint8_t)(head.major << 5 | head.value);
    else {
        unsigned extra = head.value <= 0xff ? 0 : head.value <= 0xffff ? 1 : head.value <= 0xffffffffu ? 2 : 3;
        bytes[0] = (uint8_t)(head.major << 5 | (24 + extra));
        length = 1 + ((size_t)1 << extra);
        shift = (unsigned)(8 * (length - 1));
        for (size_t i = 1; i < length; ++i) {
            shift -= 8;
            bytes[i] = (uint8_t)(head.value >> shift);
        }
    }
    output_bytes(out, (ta_bytes){bytes, length});
}

static void output_text(output_buffer *out, ta_string_view text_value) {
    output_head(out, (cbor_head){CBOR_TEXT_MAJOR, text_value.length});
    output_bytes(out, (ta_bytes){(const uint8_t *)text_value.pointer, text_value.length});
}

/* A slot's value appended to out; LIMIT when it needs more than MAX_VALUE_BYTES. */
static ta_tinyscript_status output_slot(output_buffer *out, chart_instance *instance, uint32_t slot) {
    for (size_t room = 256; room <= MAX_VALUE_BYTES; room *= 2) {
        if (!output_reserve(out, room)) return TA_TINYSCRIPT_LIMIT;
        ta_tinyscript_buffer bytes = {out->data + out->length, out->capacity - out->length, 0};
        ta_tinyscript_status status = ta_tinyscript_read_cbor_slot(instance->realm,
            &(ta_tinyscript_cbor_read){.slot = slot, .scratch = runtime()->scratch}, &bytes);
        if (status == TA_TINYSCRIPT_OK) {
            out->length += bytes.length;
            return status;
        }
        if (status != TA_TINYSCRIPT_LIMIT) return status;
    }
    return TA_TINYSCRIPT_LIMIT;
}

/* Variable `name`, a slot of the session, appended as a value; its status, with the reason when
 * it cannot be stored. */
typedef struct {
    ta_string_view name;
    uint32_t slot;
} stored_slot;

static ta_status output_variable(ta_scxml_datamodel *datamodel, chart_instance *instance, stored_slot variable) {
    ta_tinyscript_status status = output_slot(&datamodel->output, instance, variable.slot);
    if (datamodel->output.failed) return TA_ERROR_NO_MEMORY;
    if (status == TA_TINYSCRIPT_OK) return TA_OK;
    snprintf(datamodel->error, sizeof datamodel->error,
             "variable '%.*s' cannot be stored: it holds a value outside the value table (a function, a promise, "
             "an XML document, a cycle, or one too large)", (int)variable.name.length, variable.name.pointer);
    return TA_ERROR_UNSUPPORTED;
}

/* The realm's globals and lexicals appended as the blob's "g" and "l" pairs: the map
 * ta_tinyscript_read_globals writes, without its head. */
static ta_status output_globals(ta_scxml_datamodel *datamodel, chart_instance *instance) {
    output_buffer *out = &datamodel->output;
    uint8_t name[128];
    ta_tinyscript_buffer refused = {name, sizeof name, 0};
    for (size_t room = 256; room <= MAX_VALUE_BYTES; room *= 2) {
        if (!output_reserve(out, room)) return TA_ERROR_NO_MEMORY;
        ta_tinyscript_buffer bytes = {out->data + out->length, out->capacity - out->length, 0};
        ta_tinyscript_status status = ta_tinyscript_read_globals(instance->realm,
            &(ta_tinyscript_globals_read){.scratch = runtime()->scratch, .refused = &refused}, &bytes);
        if (status == TA_TINYSCRIPT_OK) {
            if (!bytes.length || bytes.data[0] != (CBOR_MAP_MAJOR << 5 | 2)) return TA_ERROR_INVALID;
            memmove(bytes.data, bytes.data + 1, bytes.length - 1);
            out->length += bytes.length - 1;
            return TA_OK;
        }
        if (status == TA_TINYSCRIPT_UNSUPPORTED) {
            int shown = refused.length <= sizeof name ? (int)refused.length : 0;
            snprintf(datamodel->error, sizeof datamodel->error,
                     "global '%.*s' cannot be stored: it holds a value outside the value table (a function a "
                     "script did not declare, a promise, an XML document, a cycle, or one too large)",
                     shown, (const char *)name);
            return TA_ERROR_UNSUPPORTED;
        }
        if (status != TA_TINYSCRIPT_LIMIT) return TA_ERROR_INVALID;
    }
    return TA_ERROR_UNSUPPORTED;
}

/* The session's blob appended to the output. */
static ta_status output_session(ta_scxml_datamodel *datamodel, chart_instance *instance) {
    chart_code *code = instance->code;
    output_buffer *out = &datamodel->output;
    output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, 4});
    output_head(out, (cbor_head){CBOR_UNSIGNED, BLOB_FORMAT});
    output_head(out, (cbor_head){CBOR_UNSIGNED, code->hash});
    output_head(out, (cbor_head){CBOR_UNSIGNED, code->chart});
    output_head(out, (cbor_head){CBOR_MAP_MAJOR, 3u + instance->has_event + instance->has_initial_data});
    output_text(out, ta_string("v"));
    output_head(out, (cbor_head){CBOR_MAP_MAJOR, code->variable_count});
    ta_status status = TA_OK;
    for (uint32_t i = 0; i < code->variable_count && status == TA_OK; ++i) {
        output_text(out, code->variables[i].name);
        status = output_variable(datamodel, instance, (stored_slot){code->variables[i].name, code->variables[i].slot});
    }
    if (status == TA_OK && instance->has_event) {
        output_text(out, ta_string("e"));
        status = output_variable(datamodel, instance, (stored_slot){ta_string("_event"), EVENT});
    }
    if (status == TA_OK && instance->has_initial_data) {
        output_text(out, ta_string("i"));
        status = output_variable(datamodel, instance, (stored_slot){ta_string("the init parameters"), INIT_DATA});
    }
    if (status == TA_OK) status = output_globals(datamodel, instance);
    return status == TA_OK && out->failed ? TA_ERROR_NO_MEMORY : status;
}

static void output_reset(ta_scxml_datamodel *datamodel) {
    datamodel->output.length = 0;
    datamodel->output.failed = false;
    datamodel->error[0] = 0;
}

static ta_status serialize(const ta_datamodel_call *call, ta_bytes *out) {
    ta_scxml_datamodel *datamodel = call->datamodel;
    chart_instance *instance = instance_of(call);
    *out = (ta_bytes){0};
    if (!instance) return TA_ERROR_INVALID;
    output_reset(datamodel);
    ta_status status = output_session(datamodel, instance);
    if (status == TA_OK) *out = (ta_bytes){datamodel->output.data, datamodel->output.length};
    return status;
}

/* The next item of a reader, whole: a view of its bytes. */
static bool read_whole(ta_cbor_reader *reader, ta_bytes *out) {
    size_t start = reader->at;
    uint32_t depth = reader->depth;
    ta_cbor_item item;
    if (ta_cbor_read(reader, &item) != 1) return false;
    while (reader->depth > depth)
        if (ta_cbor_read(reader, &item) != 1) return false;
    *out = (ta_bytes){(const uint8_t *)reader->message.pointer + start, reader->at - start};
    return true;
}

static bool read_item(ta_cbor_reader *reader, uint32_t kind, ta_cbor_item *item) {
    return ta_cbor_read(reader, item) == 1 && item->kind == kind;
}

typedef struct {
    uint64_t hash;
    uint32_t chart;
    ta_bytes variables, event, init, globals, lexicals; /* Empty: absent. */
} session_blob;

static bool read_blob(ta_bytes bytes, session_blob *blob) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    *blob = (session_blob){0};
    ta_cbor_reader_init(&reader, bytes);
    if (!read_item(&reader, TA_CBOR_ARRAY, &item) || item.count != 4 || !read_item(&reader, TA_CBOR_UINT, &item) ||
        item.value != BLOB_FORMAT || !read_item(&reader, TA_CBOR_UINT, &item))
        return false;
    blob->hash = item.value;
    if (!read_item(&reader, TA_CBOR_UINT, &item) || item.value > UINT32_MAX) return false;
    blob->chart = (uint32_t)item.value;
    if (!read_item(&reader, TA_CBOR_MAP, &item)) return false;
    for (uint32_t pairs = item.count; pairs; --pairs) {
        ta_bytes value;
        if (!read_item(&reader, TA_CBOR_TEXT, &item) || item.count != 1 || !read_whole(&reader, &value)) return false;
        uint8_t key = ((const uint8_t *)item.bytes.pointer)[0];
        ta_bytes *field = key == 'v' ? &blob->variables : key == 'e' ? &blob->event : key == 'i' ? &blob->init :
                          key == 'g' ? &blob->globals : key == 'l' ? &blob->lexicals : NULL;
        if (field) *field = value;
    }
    return blob->variables.length && ta_cbor_read(&reader, &item) == 0;
}

static bool write_value(chart_instance *instance, uint32_t slot, ta_bytes value) {
    return ta_tinyscript_write_cbor_slot(instance->realm, &(ta_tinyscript_cbor_write){
               .slot = slot, .message = {value.pointer, value.length}, .scratch = runtime()->scratch}) ==
           TA_TINYSCRIPT_OK;
}

/* The chart-level scripts' declarations made again in a new session (their functions, their
 * lexicals uninitialized), then, for a blob of this chart, its globals and lexicals given back. A
 * migration's new chart keeps its own declarations: the old chart's globals are not its. */
static ta_status restore_globals(chart_instance *instance, const session_blob *blob) {
    chart_code *code = instance->code;
    for (uint32_t i = 0; i < code->expressions; ++i)
        if (code->declare_names[i][0] && !run(instance, code->declare_names[i], NULL, 0)) return TA_ERROR_INVALID;
    if (blob->hash != code->hash || blob->chart != code->chart || !blob->globals.length || !blob->lexicals.length)
        return TA_OK;
    size_t size = 5 + blob->globals.length + blob->lexicals.length;
    uint8_t *message = malloc(size);
    if (!message) return TA_ERROR_NO_MEMORY;
    message[0] = CBOR_MAP_MAJOR << 5 | 2;
    message[1] = CBOR_TEXT_MAJOR << 5 | 1;
    message[2] = 'g';
    memcpy(message + 3, blob->globals.pointer, blob->globals.length);
    uint8_t *lexicals = message + 3 + blob->globals.length;
    lexicals[0] = CBOR_TEXT_MAJOR << 5 | 1;
    lexicals[1] = 'l';
    memcpy(lexicals + 2, blob->lexicals.pointer, blob->lexicals.length);
    ta_tinyscript_status status = ta_tinyscript_write_globals(instance->realm, &(ta_tinyscript_globals_write){
        .message = {message, size}, .scratch = runtime()->scratch});
    free(message);
    return status == TA_TINYSCRIPT_OK ? TA_OK : TA_ERROR_INVALID;
}

/* The blob's values into a new session of its chart, or of a newer version of it (a migration:
 * the variables the new chart declares, by name; the old ones kept for migrate). */
static ta_status apply_blob(chart_instance *instance, const session_blob *blob) {
    chart_code *code = instance->code;
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, blob->variables);
    if (!read_item(&reader, TA_CBOR_MAP, &item)) return TA_ERROR_INVALID;
    for (uint32_t pairs = item.count; pairs; --pairs) {
        ta_bytes value;
        if (!read_item(&reader, TA_CBOR_TEXT, &item)) return TA_ERROR_INVALID;
        ta_bytes name = item.bytes;
        if (!read_whole(&reader, &value)) return TA_ERROR_INVALID;
        for (uint32_t i = 0; i < code->variable_count; ++i)
            if (code->variables[i].name.length == name.length &&
                !memcmp(code->variables[i].name.pointer, name.pointer, name.length)) {
                if (!write_value(instance, code->variables[i].slot, value)) return TA_ERROR_INVALID;
                break;
            }
    }
    ta_status status = restore_globals(instance, blob);
    if (status != TA_OK) return status;
    if (blob->hash != code->hash || blob->chart != code->chart) {
        if (!(instance->old_variables = malloc(blob->variables.length))) return TA_ERROR_NO_MEMORY;
        memcpy(instance->old_variables, blob->variables.pointer, blob->variables.length);
        instance->old_size = blob->variables.length;
    }
    if (blob->event.length) {
        if (!write_value(instance, EVENT, blob->event)) return TA_ERROR_INVALID;
        instance->has_event = true;
    }
    if (blob->init.length) {
        if (!write_value(instance, INIT_DATA, blob->init)) return TA_ERROR_INVALID;
        instance->has_initial_data = true;
    }
    return TA_OK;
}

static ta_status deserialize(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    session_blob blob;
    if (!read_blob(start->state, &blob)) return TA_ERROR_INVALID;
    chart_instance *instance = instance_open(start->chart_context, start->system_variables);
    if (!instance) return TA_ERROR_EXECUTION;
    ta_status status = apply_blob(instance, &blob);
    if (status != TA_OK) {
        instance_close(instance);
        return status;
    }
    return instance_add(context, instance, handle);
}

/* After a deserialize of an older version's blob: its variables, all of them, as one payload. */
static ta_status migrate(const ta_datamodel_call *call, ta_payload *bindings) {
    chart_instance *instance = instance_of(call);
    *bindings = 0;
    if (!instance) return TA_ERROR_INVALID;
    if (!instance->old_variables) return TA_OK;
    *bindings = payload_new(call->datamodel, &(payload_parts){{instance->old_variables, instance->old_size}, {0}});
    free(instance->old_variables);
    instance->old_variables = NULL;
    instance->old_size = 0;
    return *bindings ? TA_OK : TA_ERROR_NO_MEMORY;
}

/* ---- payloads in blobs and at core's neutral interfaces -----------------------------------------
 * A payload in a blob is [value, its documents' side table or null]; at to_wire and from_wire it
 * is its value. */

static ta_status payload_serialize(void *context, ta_payload id, ta_bytes *out) {
    ta_scxml_datamodel *datamodel = context;
    message_data *message = payload_of(datamodel, id);
    *out = (ta_bytes){0};
    if (!message) return TA_ERROR_INVALID;
    output_reset(datamodel);
    output_head(&datamodel->output, (cbor_head){CBOR_ARRAY_MAJOR, 2});
    output_bytes(&datamodel->output, (ta_bytes){message->bytes, message->size});
    if (message->dom_size) output_bytes(&datamodel->output, (ta_bytes){message->bytes + message->size, message->dom_size});
    else output_bytes(&datamodel->output, (ta_bytes){(const uint8_t[]){CBOR_NULL_BYTE}, 1});
    if (datamodel->output.failed) return TA_ERROR_NO_MEMORY;
    *out = (ta_bytes){datamodel->output.data, datamodel->output.length};
    return TA_OK;
}

static bool read_payload(ta_bytes blob, payload_parts *parts) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, blob);
    if (!read_item(&reader, TA_CBOR_ARRAY, &item) || item.count != 2 || !read_whole(&reader, &parts->value) ||
        !read_whole(&reader, &parts->documents) || ta_cbor_read(&reader, &item) != 0)
        return false;
    if (parts->documents.length == 1 && ((const uint8_t *)parts->documents.pointer)[0] == CBOR_NULL_BYTE) parts->documents = (ta_bytes){0};
    return true;
}

static ta_status payload_deserialize(void *context, ta_bytes blob, ta_payload *out) {
    payload_parts parts;
    *out = 0;
    if (!read_payload(blob, &parts)) return TA_ERROR_INVALID;
    *out = payload_new(context, &parts);
    return *out ? TA_OK : TA_ERROR_NO_MEMORY;
}

static ta_status to_wire(void *context, ta_payload id, ta_bytes *out) {
    message_data *message = payload_of(context, id);
    *out = (ta_bytes){0};
    if (!message) return TA_ERROR_INVALID;
    *out = (ta_bytes){message->bytes, message->size};
    return TA_OK;
}

static ta_status from_wire(void *context, ta_bytes cbor, ta_payload *out) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_bytes whole;
    *out = 0;
    ta_cbor_reader_init(&reader, cbor);
    if (!read_whole(&reader, &whole) || ta_cbor_read(&reader, &item) != 0) return TA_ERROR_INVALID;
    *out = payload_new(context, &(payload_parts){cbor, {0}});
    return *out ? TA_OK : TA_ERROR_NO_MEMORY;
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
                                           .release = release,
                                           .serialize = serialize,
                                           .deserialize = deserialize,
                                           .migrate = migrate,
                                           .to_wire = to_wire,
                                           .from_wire = from_wire,
                                           .payload_serialize = payload_serialize,
                                           .payload_deserialize = payload_deserialize};

/* ---- the whole datamodel, for a host snapshot ----------------------------------------------------
 * {"s": the sessions table's namespace, "p": the payloads', "sessions": [[handle, segment, chart,
 * [_sessionid, _name, _ioprocessors], blob]], "payloads": [[handle, references, payload blob]]}. */

/* A table's namespace appended as a byte string. */
static ta_status output_table(output_buffer *out, const ta_table *table) {
    ta_buffer probe = {NULL, 0, 0};
    ta_status status = ta_table_snapshot(table, &probe);
    if (status != TA_OK && status != TA_ERROR_NO_MEMORY) return status;
    output_head(out, (cbor_head){CBOR_BYTES_MAJOR, probe.length});
    if (!output_reserve(out, probe.length)) return TA_ERROR_NO_MEMORY;
    ta_buffer room = {out->data + out->length, probe.length, 0};
    if ((status = ta_table_snapshot(table, &room)) != TA_OK) return status;
    out->length += room.length;
    return TA_OK;
}

static ta_status output_rows(ta_scxml_datamodel *datamodel) {
    output_buffer *out = &datamodel->output;
    static const uint32_t system_slots_stored[] = {SESSION_ID, CHART_NAME, PROCESSORS};
    output_text(out, ta_string("sessions"));
    output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, datamodel->sessions.count});
    for (uint32_t slot = 0; slot < datamodel->sessions.capacity; ++slot) {
        chart_instance **row = ta_table_at(&datamodel->sessions, slot);
        if (!row) continue;
        chart_instance *instance = *row;
        output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, 5});
        output_head(out, (cbor_head){CBOR_UNSIGNED, ta_table_handle(&datamodel->sessions, slot)});
        output_head(out, (cbor_head){CBOR_UNSIGNED, instance->code->segment});
        output_head(out, (cbor_head){CBOR_UNSIGNED, instance->code->chart});
        output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, 3});
        for (unsigned i = 0; i < 3; ++i) {
            ta_status status = output_variable(datamodel, instance, (stored_slot){ta_string(system_names[i]), system_slots_stored[i]});
            if (status != TA_OK) return status;
        }
        ta_status status = output_session(datamodel, instance);
        if (status != TA_OK) return status;
    }
    output_text(out, ta_string("payloads"));
    output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, datamodel->payloads.count});
    for (uint32_t slot = 0; slot < datamodel->payloads.capacity; ++slot) {
        message_data **row = ta_table_at(&datamodel->payloads, slot);
        if (!row) continue;
        message_data *message = *row;
        output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, 3});
        output_head(out, (cbor_head){CBOR_UNSIGNED, ta_table_handle(&datamodel->payloads, slot)});
        output_head(out, (cbor_head){CBOR_UNSIGNED, message->refs});
        output_head(out, (cbor_head){CBOR_ARRAY_MAJOR, 2});
        output_bytes(out, (ta_bytes){message->bytes, message->size});
        if (message->dom_size) output_bytes(out, (ta_bytes){message->bytes + message->size, message->dom_size});
        else output_bytes(out, (ta_bytes){(const uint8_t[]){CBOR_NULL_BYTE}, 1});
    }
    return out->failed ? TA_ERROR_NO_MEMORY : TA_OK;
}

ta_status ta_scxml_datamodel_snapshot(ta_scxml_datamodel *datamodel, ta_buffer *out) {
    output_reset(datamodel);
    output_head(&datamodel->output, (cbor_head){CBOR_MAP_MAJOR, 4});
    output_text(&datamodel->output, ta_string("s"));
    ta_status status = output_table(&datamodel->output, &datamodel->sessions);
    if (status == TA_OK) {
        output_text(&datamodel->output, ta_string("p"));
        status = output_table(&datamodel->output, &datamodel->payloads);
    }
    if (status == TA_OK) status = output_rows(datamodel);
    if (status != TA_OK) return status;
    size_t length = datamodel->output.length;
    if (length > out->capacity) {
        out->length = length;
        return TA_ERROR_NO_MEMORY;
    }
    memcpy(out->pointer, datamodel->output.data, length);
    out->length = length;
    return TA_OK;
}

static chart_code *chart_at(const ta_scxml_datamodel *datamodel, uint64_t segment, uint64_t chart) {
    for (uint32_t i = 0; i < datamodel->chart_count; ++i)
        if (datamodel->charts[i]->segment == segment && datamodel->charts[i]->chart == chart) return datamodel->charts[i];
    return NULL;
}

/* A session row of a snapshot into the session table's row of its handle. */
static ta_status restore_session(ta_scxml_datamodel *datamodel, ta_cbor_reader *reader) {
    ta_cbor_item item;
    uint64_t numbers[3];
    ta_bytes system[3], blob_bytes;
    if (!read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 5) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 3; ++i) {
        if (!read_item(reader, TA_CBOR_UINT, &item)) return TA_ERROR_INVALID;
        numbers[i] = item.value;
    }
    if (!read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 3) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 3; ++i)
        if (!read_whole(reader, &system[i])) return TA_ERROR_INVALID;
    session_blob blob;
    chart_instance **row = ta_table_get(&datamodel->sessions, numbers[0]);
    chart_code *code = chart_at(datamodel, numbers[1], numbers[2]);
    if (!read_whole(reader, &blob_bytes) || !read_blob(blob_bytes, &blob) || !row || *row || !code)
        return TA_ERROR_INVALID;
    chart_instance *instance = instance_open(code, NULL);
    if (!instance) return TA_ERROR_EXECUTION;
    static const uint32_t system_slots_stored[] = {SESSION_ID, CHART_NAME, PROCESSORS};
    ta_status status = TA_OK;
    for (unsigned i = 0; i < 3 && status == TA_OK; ++i)
        if (!write_value(instance, system_slots_stored[i], system[i])) status = TA_ERROR_INVALID;
    if (status == TA_OK) status = apply_blob(instance, &blob);
    if (status != TA_OK) {
        instance_close(instance);
        return status;
    }
    *(chart_instance **)ta_table_get(&datamodel->sessions, numbers[0]) = instance;
    return TA_OK;
}

static ta_status restore_payload(ta_scxml_datamodel *datamodel, ta_cbor_reader *reader) {
    ta_cbor_item item;
    ta_bytes blob;
    payload_parts parts;
    if (!read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 3 || !read_item(reader, TA_CBOR_UINT, &item))
        return TA_ERROR_INVALID;
    uint64_t handle = item.value;
    if (!read_item(reader, TA_CBOR_UINT, &item) || !item.value || item.value > UINT32_MAX) return TA_ERROR_INVALID;
    uint32_t refs = (uint32_t)item.value;
    message_data **row = ta_table_get(&datamodel->payloads, handle);
    if (!read_whole(reader, &blob) || !read_payload(blob, &parts) || !row || *row) return TA_ERROR_INVALID;
    message_data *message = malloc(sizeof *message + parts.value.length + parts.documents.length);
    if (!message) return TA_ERROR_NO_MEMORY;
    memcpy(message->bytes, parts.value.pointer, parts.value.length);
    if (parts.documents.length) memcpy(message->bytes + parts.value.length, parts.documents.pointer, parts.documents.length);
    message->refs = refs;
    message->size = parts.value.length;
    message->dom_size = parts.documents.length;
    *row = message;
    ++datamodel->observation.live_payloads;
    return TA_OK;
}

ta_status ta_scxml_datamodel_restore(ta_scxml_datamodel *datamodel, ta_bytes state) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    if (datamodel->sessions.count || datamodel->payloads.count) return TA_ERROR_STATE;
    ta_cbor_reader_init(&reader, state);
    if (!read_item(&reader, TA_CBOR_MAP, &item) || item.count != 4) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 2; ++i) {
        if (!read_item(&reader, TA_CBOR_TEXT, &item) || !read_item(&reader, TA_CBOR_BYTES, &item)) return TA_ERROR_INVALID;
        ta_status status = ta_table_restore(i ? &datamodel->payloads : &datamodel->sessions, item.bytes);
        if (status != TA_OK) return status;
    }
    /* Payloads first: a session's restore runs no code that takes one, but its rows are counted. */
    ta_cbor_reader sessions = reader;
    if (!read_item(&reader, TA_CBOR_TEXT, &item)) return TA_ERROR_INVALID;
    ta_bytes rows;
    if (!read_whole(&reader, &rows)) return TA_ERROR_INVALID;
    if (!read_item(&reader, TA_CBOR_TEXT, &item) || !read_item(&reader, TA_CBOR_ARRAY, &item)) return TA_ERROR_INVALID;
    for (uint32_t n = item.count; n; --n) {
        ta_status status = restore_payload(datamodel, &reader);
        if (status != TA_OK) return status;
    }
    if (!read_item(&sessions, TA_CBOR_TEXT, &item) || !read_item(&sessions, TA_CBOR_ARRAY, &item)) return TA_ERROR_INVALID;
    for (uint32_t n = item.count; n; --n) {
        ta_status status = restore_session(datamodel, &sessions);
        if (status != TA_OK) return status;
    }
    return TA_OK;
}

/* ---- the datamodel ----------------------------------------------------------------------------- */

ta_scxml_datamodel *ta_scxml_datamodel_new(void) {
    ta_scxml_datamodel *datamodel = calloc(1, sizeof *datamodel);
    if (!datamodel) return NULL;
    datamodel->allocator = ta_compile_default_allocator();
    ta_table_init(&datamodel->sessions, &(ta_table_config){sizeof(ta_table_config), sizeof(chart_instance *), &datamodel->allocator});
    ta_table_init(&datamodel->payloads, &(ta_table_config){sizeof(ta_table_config), sizeof(message_data *), &datamodel->allocator});
    return datamodel;
}

void ta_scxml_datamodel_free(ta_scxml_datamodel *datamodel) {
    if (!datamodel) return;
    for (uint32_t slot = 0; slot < datamodel->sessions.capacity; ++slot) {
        chart_instance **row = ta_table_at(&datamodel->sessions, slot);
        if (row && *row) instance_close(*row);
    }
    for (uint32_t slot = 0; slot < datamodel->payloads.capacity; ++slot) {
        message_data **row = ta_table_at(&datamodel->payloads, slot);
        if (row && *row) free(*row);
    }
    ta_table_free(&datamodel->sessions);
    ta_table_free(&datamodel->payloads);
    free(datamodel->charts);
    free(datamodel->output.data);
    free(datamodel);
}

ta_datamodel_binding ta_scxml_datamodel_binding(ta_scxml_datamodel *datamodel) {
    return (ta_datamodel_binding){&vtable, datamodel};
}

ta_scxml_observation *ta_scxml_datamodel_observation(ta_scxml_datamodel *datamodel) {
    return &datamodel->observation;
}

const char *ta_scxml_datamodel_error(const ta_scxml_datamodel *datamodel) {
    return datamodel->error;
}

ta_bytes ta_scxml_payload_bytes(const ta_scxml_datamodel *datamodel, ta_payload payload) {
    const message_data *message = payload_of(datamodel, payload);
    return message ? (ta_bytes){message->bytes, message->size} : (ta_bytes){0};
}

ta_tinyscript_invocation *ta_scxml_datamodel_realm(const ta_scxml_datamodel *datamodel, uint64_t instance) {
    chart_instance *const *row = ta_table_get(&datamodel->sessions, instance);
    return row && *row ? (*row)->realm : NULL;
}
