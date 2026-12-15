/* Tinyscript's SCXML datamodel (datamodel.h): tinyactors-core's datamodel interface over Tinyscript
 * realms, one realm per SCXML session, its chart's expressions compiled into one module per chart
 * (d-datamodel-library). TinyActors executes the chart; every expression, assignment and script runs
 * in the session's realm. It allocates only through the allocator its configuration gives: a chart's
 * memory at chart_attach, a session's at create, a payload's with the payload, and the buffers its
 * outputs are written into, which grow and are kept. */
#include "tinyscript.h"
#include "datamodel.h"
#include <tinyactors/arena.h>
#include <tinyactors/cbor.h>
#include <tinyactors/compile.h>
#include <tinyactors/table.h>
#include <stdbool.h>
#include <txml.h>

enum {
    IMAGE_SPACE = 512 * 1024,
    REALM_SPACE = 512 * 1024,                 /* a realm's ceiling, and the CBOR exchange's scratch */
    EXECUTOR_SPACE = 384 * 1024,
    COMPILE_SPACE = 16 * 1024 * 1024,
    FUEL = 1000000,                           /* instructions per call of an export */
    JOB_RUNS = 4,                             /* runs of queued promise jobs per stable point */
    PACKET_SPACE = 64 * 1024,                   /* a request's frame (the host protocol) */
    NAME_SPACE = 32,                          /* a script entry's name: "$tsDeclare" and a number */
    XML_STAGING = 4096                        /* txml's input window */
};
/* A session's slots. The first hold a call's arguments and results, which no slot keeps between
 * the datamodel's calls: bind_event's eight fields take all of them, the other calls' share them
 * (bind_event imports its data first, so DOM_METADATA is free again when RAW is written). The
 * rest are what the session keeps. */
enum {
    EXPRESSION,
    VALUE,
    FIELD_KEY,
    FIELD_VALUE,
    CAPTURE,
    DOM_WIRE,
    RAW,
    EVENT_DATA,
    EVENT_NAME = EXPRESSION,
    EVENT_TYPE = VALUE,
    SEND_ID = FIELD_KEY,
    ORIGIN = FIELD_VALUE,
    ORIGIN_TYPE = CAPTURE,
    INVOKE_ID = DOM_WIRE,
    DOM_METADATA = RAW,
    SESSION_ID = EVENT_DATA + 1,
    CHART_NAME,
    PROCESSORS,
    ACTIVE,
    INIT_DATA,
    DOM,
    IN_FUNCTION, EVENT, /* With SESSION_ID, CHART_NAME and PROCESSORS, the system variables. */
    /* The chart's variables (its <data>, then <foreach> items it does not declare) follow, then a
     * slot per <foreach> of the chart (chart_code.loop_base), the most that can nest. */
    VARIABLE_BASE
};

typedef struct ta_adapter_chart ta_adapter_chart;

/* A waiting event's data that an expression can take as arguments instead of _event (its $tsF):
 * a map of at most PROJECTED_FIELDS scalars in at most PROJECTED_DATA_SPACE bytes. */
enum { PROJECTED_FIELDS = 8, PROJECTED_DATA_SPACE = 1024 };

/* The CBOR a session's values cross as: major types, and the simple values and floats tinyscript
 * reads as scalars. */
enum {
    CBOR_UNSIGNED = 0, CBOR_NEGATIVE = 1, CBOR_BYTES_MAJOR = 2, CBOR_TEXT_MAJOR = 3, CBOR_ARRAY_MAJOR = 4,
    CBOR_MAP_MAJOR = 5, CBOR_FALSE_BYTE = 0xf4, CBOR_TRUE_BYTE = 0xf5, CBOR_NULL_BYTE = 0xf6,
    CBOR_UNDEFINED_BYTE = 0xf7, CBOR_HALF_BYTE = 0xf9, CBOR_SINGLE_BYTE = 0xfa, CBOR_DOUBLE_BYTE = 0xfb
};

/* The fields of _event.data an expression's $tsF takes, after the event's name id and type: views
 * into the image's expression source. */
typedef struct {
    uint32_t count;
    ta_string_view fields[PROJECTED_FIELDS];
} ta_adapter_projection;

/* Bytes the datamodel writes and keeps: grown through the allocator, never truncated. A failed
 * growth is remembered; the output's writer reports it once. */
typedef struct {
    const ta_allocator *allocator;
    uint8_t *data;
    size_t length, capacity;
    bool failed;
} ta_adapter_output;

/* A chart's variable: a <data> id or a <foreach> item it does not declare, and its slot. The
 * name is a view into the image, which outlives the attachment. */
typedef struct {
    ta_string_view name;
    uint32_t slot;
} ta_adapter_variable;

struct ta_adapter_chart {
    ta_tinyscript_datamodel *datamodel;
    const ta_image *image;
    uint64_t hash; /* The image's content hash: with chart, what a session's blob names. */
    uint32_t segment; /* The host's segment of the attachment, which a snapshot names. */
    ta_growable_arena arena; /* What lives as long as the attachment: variables and entry names. */
    ta_adapter_variable *variables;
    uint32_t variable_count;
    uint32_t chart, expressions, states, slot_count;
    uint32_t loop_base, loop_count; /* The slots of nested <foreach> copies. */
    ta_tinyscript_buffer wasm;
    ta_tinyscript_program *module;
    /* Each expression's export (write_module): "$tsE" and its id, which reads it, or "$tsScript" and
     * its id for a script; empty for none. A location's write is "$tsW" and its id. */
    char (*entry_names)[NAME_SPACE];
    uint8_t *entries; /* Each expression's entry kind (NO_ENTRY ...). */
    /* Each expression's $tsF, which reads a waiting event's scalars as arguments, or NULL. */
    ta_adapter_projection **projections;
    /* Each location's chart variable slot, when the location is that variable's name alone: an
     * <assign> saves its value there (assign); 0 for any other. */
    uint32_t *variable_slots;
    char (*declare_names)[NAME_SPACE]; /* A chart-level script's declare entry, made again on a wake. */
    bool uses_in, uses_processors; /* The chart's code names In or _ioprocessors. */
    /* Code of the chart may read _event without naming it (event_dynamic): a session's _event is
     * then made as its event is bound. */
    bool event_dynamic;
};

/* A session. Its last event's _event is made in its realm only when code that can read it runs
 * (materialize_event): until then the event waits here, its data's payload retained. */
typedef struct {
    ta_adapter_chart *code;
    ta_tinyscript_session *realm;
    uint8_t *old_variables; /* After the deserialize of another chart's blob: its "v", until migrate. */
    uint8_t *membership; /* code->states bytes, when the chart names In. */
    /* The running call's, which answers the session's clock; NULL outside a step (instance_of). */
    const ta_datamodel_environment *environment;
    ta_payload pending_data; /* The waiting event's data, or 0. */
    uint32_t old_size;
    uint32_t loops;
    uint32_t pending_name; /* The waiting event's name, an image event name's id. */
    uint8_t pending_type : 2; /* Its type: 0 platform, 1 internal, 2 external. */
    bool event_pending : 1;
    bool has_initial_data : 1, has_dom : 1, has_event : 1;
} ta_adapter_session;

typedef struct {
    uint32_t refs;
    size_t size, dom_size;
    uint8_t bytes[];
} ta_adapter_payload;

struct ta_tinyscript_datamodel {
    ta_tinyscript_datamodel_observation observation;
    ta_allocator allocator;
    ta_table sessions; /* Rows: ta_adapter_session *. */
    ta_table payloads; /* Rows: ta_adapter_payload *. */
    ta_adapter_chart **charts; /* Attached, for a restore to find by segment and chart. */
    uint32_t chart_count, chart_capacity;
    /* What every session shares: the engine its realms run on, which holds their CBOR exchange's
     * scratch. */
    ta_tinyscript_engine *executor;
    ta_tinyscript_buffer executor_memory;
    ta_growable_arena xml; /* txml's blocks, above a mark released after each parse. */
    ta_adapter_output output; /* serialize, to_wire, payload_serialize, a snapshot: until the next call. */
    ta_adapter_output text;   /* A <log>'s or a string's UTF-8: until the next call. */
    ta_adapter_output units;  /* UTF-16 on its way into a realm, within one call. */
    ta_adapter_output error;  /* Why the last serialize or snapshot refused a session. */
};

/* ---- memory, bytes and text, without the C library ------------------------------------------------ */

static void *ta_adapter_alloc(const ta_tinyscript_datamodel *datamodel, size_t size) {
    return size ? datamodel->allocator.alloc(datamodel->allocator.context, size, 8) : NULL;
}

/* A block back with the size it was allocated with; NULL is nothing. */
static void ta_adapter_give_back(const ta_tinyscript_datamodel *datamodel, void *block, size_t size) {
    if (block) datamodel->allocator.free(datamodel->allocator.context, block, size);
}

static void *ta_adapter_zeroed(const ta_tinyscript_datamodel *datamodel, size_t size) {
    uint8_t *block = ta_adapter_alloc(datamodel, size);
    for (size_t i = 0; block && i < size; ++i) block[i] = 0;
    return block;
}

static void ta_adapter_copy(void *to, const void *from, size_t length) {
    uint8_t *out = to;
    const uint8_t *in = from;
    for (size_t i = 0; i < length; ++i) out[i] = in[i];
}

static bool ta_adapter_equal(const void *left, const void *right, size_t length) {
    const uint8_t *a = left, *b = right;
    for (size_t i = 0; i < length; ++i)
        if (a[i] != b[i]) return false;
    return true;
}

static size_t ta_adapter_length(const char *s) {
    size_t length = 0;
    while (s[length]) ++length;
    return length;
}

static bool ta_adapter_contains(const char *set, char c) {
    for (; *set; ++set)
        if (*set == c) return true;
    return false;
}

static bool ta_adapter_reserve(ta_adapter_output *out, size_t more) {
    if (out->failed) return false;
    if (more <= out->capacity - out->length) return true;
    size_t capacity = out->capacity ? out->capacity : 256;
    while (capacity - out->length < more) {
        if (capacity > SIZE_MAX / 2) return !(out->failed = true);
        capacity *= 2;
    }
    uint8_t *data = out->allocator->alloc(out->allocator->context, capacity, 8);
    if (!data) return !(out->failed = true);
    if (out->length) ta_adapter_copy(data, out->data, out->length);
    if (out->data) out->allocator->free(out->allocator->context, out->data, out->capacity);
    out->data = data;
    out->capacity = capacity;
    return true;
}

static void ta_adapter_bytes(ta_adapter_output *out, ta_bytes bytes) {
    if (!ta_adapter_reserve(out, bytes.length)) return;
    if (bytes.length) ta_adapter_copy(out->data + out->length, bytes.pointer, bytes.length);
    out->length += bytes.length;
}

static void ta_adapter_view(ta_adapter_output *out, ta_string_view text_value) {
    ta_adapter_bytes(out, (ta_bytes){text_value.pointer, text_value.length});
}

static void ta_adapter_put(ta_adapter_output *out, const char *text_value) {
    ta_adapter_bytes(out, (ta_bytes){text_value, ta_adapter_length(text_value)});
}

static void ta_adapter_number(ta_adapter_output *out, uint64_t value) {
    char digits[20];
    unsigned count = 0;
    do digits[sizeof digits - ++count] = (char)('0' + value % 10);
    while ((value /= 10) && count < sizeof digits);
    ta_adapter_bytes(out, (ta_bytes){digits + sizeof digits - count, count});
}

static void ta_adapter_output_free(ta_adapter_output *out) {
    if (out->data) out->allocator->free(out->allocator->context, out->data, out->capacity);
    *out = (ta_adapter_output){.allocator = out->allocator};
}

/* A name and a number into a fixed entry name ("$tsScript12"): the longest fits NAME_SPACE. */
static void ta_adapter_entry_name(char *out, const char *prefix, uint32_t number) {
    size_t at = 0;
    for (; prefix[at]; ++at) out[at] = prefix[at];
    char digits[10];
    unsigned count = 0;
    do digits[count++] = (char)('0' + number % 10);
    while ((number /= 10));
    while (count) out[at++] = digits[--count];
    out[at] = 0;
}

/* ---- the datamodel's rows ---------------------------------------------------------------------- */

/* The session a call names, which runs in the call's environment from here on. */
static ta_adapter_session *ta_adapter_instance_of(const ta_datamodel_call *call) {
    ta_adapter_session **row = ta_table_get(&((ta_tinyscript_datamodel *)call->datamodel)->sessions, call->instance);
    if (row && *row) (*row)->environment = call->environment;
    return row ? *row : NULL;
}

static ta_adapter_payload *ta_adapter_payload_of(const ta_tinyscript_datamodel *datamodel, ta_payload id) {
    ta_adapter_payload **row = id ? ta_table_get(&datamodel->payloads, id) : NULL;
    return row ? *row : NULL;
}

static size_t ta_adapter_payload_size(const ta_adapter_payload *message) {
    return sizeof *message + message->size + message->dom_size;
}

static ta_tinyscript_datamodel *ta_adapter_of(const ta_adapter_session *instance) {
    return instance->code->datamodel;
}

static ta_tinyscript_bytes ta_adapter_text(const char *s) {
    return (ta_tinyscript_bytes){(const uint8_t *)s, ta_adapter_length(s)};
}

static int ta_adapter_same(ta_string_view s, const char *name) {
    return s.length == ta_adapter_length(name) && ta_adapter_equal(s.pointer, name, s.length);
}

static int ta_adapter_identifier(ta_string_view s) {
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

static int ta_adapter_name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '$' || c == '_' ||
           (unsigned char)c >= 0x80;
}

/* Whether code names an identifier: any occurrence not inside a longer name, strings and comments
 * included, so a chart that may read it always has it. */
static bool ta_adapter_mentions(ta_string_view code, const char *name) {
    size_t length = ta_adapter_length(name);
    for (size_t i = 0; i + length <= code.length; ++i)
        if (ta_adapter_equal(code.pointer + i, name, length) && (i == 0 || !ta_adapter_name_char(code.pointer[i - 1])) &&
            (i + length == code.length || !ta_adapter_name_char(code.pointer[i + length])))
            return true;
    return false;
}

/* System variables belong to the session. A chart that writes one must
 * receive error.execution when the assignment runs, even on an otherwise
 * valid path through a compiled chart. */
static int ta_adapter_protected_location(ta_string_view s) {
    while (s.length && (unsigned char)*s.pointer <= ' ') {
        ++s.pointer;
        --s.length;
    }
    uint32_t length = 0;
    while (length < s.length && s.pointer[length] != '.' && s.pointer[length] != '[' &&
           (unsigned char)s.pointer[length] > ' ')
        ++length;
    ta_string_view name = {s.pointer, length};
    return ta_adapter_same(name, "_sessionid") || ta_adapter_same(name, "_name") || ta_adapter_same(name, "_ioprocessors") ||
           ta_adapter_same(name, "_event") || ta_adapter_same(name, "In");
}

typedef struct {
    ta_tinyscript_source *sources;
    ta_tinyscript_script *exports;
    uint32_t count;
    ta_tinyscript_session_variable *variables;
    uint32_t variable_count;
    ta_growable_arena *arena; /* attach's: the action scripts' blocks */
} ta_adapter_scripts;

/* The system variables, read-only, in these slots. */
enum { SYSTEM_VARIABLES = 5 };
static const char *const ta_adapter_system_names[SYSTEM_VARIABLES] = {"_sessionid", "_name", "_ioprocessors", "In", "_event"};
static const uint32_t ta_adapter_system_slots[SYSTEM_VARIABLES] = {SESSION_ID, CHART_NAME, PROCESSORS, IN_FUNCTION, EVENT};

/* Source 0 contains the expression module. Each further source has a named
 * script entry. Core decides when that entry executes in the session. */
static void ta_adapter_add_script(ta_adapter_scripts *scripts, const char *name, ta_tinyscript_bytes source) {
    uint32_t index = scripts->count++;
    scripts->sources[index + 1] = (ta_tinyscript_source){ta_adapter_text(name), source};
    scripts->exports[index] = (ta_tinyscript_script){.source = index + 1, .export_name = ta_adapter_text(name)};
}

/* An expression's entry: a read ($tsE and its id, called with no arguments), a location's read
 * and write ($tsW and its id, called with the value), or a script ($tsScript and its id); with
 * READS_EVENT when its source names _event. */
enum { NO_ENTRY, READ_ENTRY, LOCATION_ENTRY, SCRIPT_ENTRY, ENTRY_KIND = 3, READS_EVENT = 4 };

/* Whether code reaches _event other than by naming it in the expression that runs: a script (its
 * functions outlive it), code made from text or reached through the global object, or a function
 * written beside a mention of _event, which an expression that does not name it can call. */
static bool ta_adapter_event_dynamic(const ta_expression_info *expr) {
    static const char *const dynamic[] = {"eval", "Function", "globalThis", "import", "this"};
    static const char *const closures[] = {"function", "class", "get", "set"};
    if (expr->kind == TA_EXPRESSION_SCRIPT || expr->kind == TA_EXPRESSION_GLOBAL_SCRIPT) return true;
    for (unsigned i = 0; i < sizeof dynamic / sizeof dynamic[0]; ++i)
        if (ta_adapter_mentions(expr->source, dynamic[i])) return true;
    if (!ta_adapter_mentions(expr->source, "_event")) return false;
    /* An arrow function's "=>", or a method's ")" then "{". */
    for (uint32_t i = 0; i + 1 < expr->source.length; ++i) {
        if (expr->source.pointer[i] == '=' && expr->source.pointer[i + 1] == '>') return true;
        uint32_t next = i + 1;
        while (next < expr->source.length && ta_adapter_contains(" \t\n\r", expr->source.pointer[next])) ++next;
        if (expr->source.pointer[i] == ')' && next < expr->source.length && expr->source.pointer[next] == '{') return true;
    }
    for (unsigned i = 0; i < sizeof closures / sizeof closures[0]; ++i)
        if (ta_adapter_mentions(expr->source, closures[i])) return true;
    return false;
}

/* A chart's variable, a realm slot every source names directly (d-session-variables); false when
 * the name is one already. */
static bool ta_adapter_add_variable(ta_adapter_scripts *scripts, ta_string_view name, bool read_only) {
    for (uint32_t i = 0; i < scripts->variable_count; ++i)
        if (scripts->variables[i].name.length == name.length &&
            ta_adapter_equal(scripts->variables[i].name.data, name.pointer, name.length))
            return false;
    uint32_t slot = scripts->variable_count < SYSTEM_VARIABLES ? ta_adapter_system_slots[scripts->variable_count]
                                                                 : VARIABLE_BASE + scripts->variable_count - SYSTEM_VARIABLES;
    scripts->variables[scripts->variable_count++] = (ta_tinyscript_session_variable){
        {(const uint8_t *)name.pointer, name.length}, slot, read_only};
    return true;
}

/* _event.name and _event.type as the module's string literals, which live in the image, so a
 * session's _event holds no string of its own for them, as QuickJS's atoms do. A name is the
 * image's event name bind_event passes by its id (event_literal); any other is passed as text. */
static bool ta_adapter_event_literal(ta_string_view name) {
    if (!name.length) return false;
    for (uint32_t i = 0; i < name.length; ++i) {
        char c = name.pointer[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-' || c == ':'))
            return false;
    }
    return true;
}

static int ta_adapter_write_event_names(ta_adapter_output *source, const ta_adapter_chart *code) {
    ta_image_info info;
    ta_image_get_info(code->image, &info);
    ta_adapter_put(source, "function $tsEventName(i:number){switch(i){");
    for (uint32_t i = 0; i < info.event_name_count; ++i) {
        ta_string_view name = ta_image_event_name(code->image, i);
        if (!ta_adapter_event_literal(name)) continue;
        ta_adapter_put(source, "case ");
        ta_adapter_number(source, i);
        ta_adapter_put(source, ":return \"");
        ta_adapter_view(source, name);
        ta_adapter_put(source, "\";");
    }
    ta_adapter_put(source, "}return \"\";}\n");
    return !source->failed;
}

/* One expression's export: its kind's wrapper around its source, named prefix ("$tsE" or "$tsW") and
 * its id. */
typedef struct {
    uint32_t id;
    ta_string_view code;
    const char *prefix;
} ta_adapter_expression;

static void ta_adapter_function(ta_adapter_output *source, const ta_adapter_expression *expression, const char *parts) {
    /* parts: the text before the source, '|' where the source goes, the text after. */
    ta_adapter_put(source, "export function ");
    ta_adapter_put(source, expression->prefix);
    ta_adapter_number(source, expression->id);
    for (const char *at = parts; *at; ++at) {
        if (*at == '|') ta_adapter_view(source, expression->code);
        else ta_adapter_bytes(source, (ta_bytes){at, 1});
    }
}

/* An expression that reads a waiting event's scalars: its source, the fields of _event.data it
 * reads, and its source rewritten to take them as $tsF's parameters. */
typedef struct {
    ta_string_view code;
    ta_adapter_projection *projection;
    ta_adapter_output *rewritten;
} ta_adapter_event_reads;

/* Whether the '=' at `at` assigns: anything but ==, ===, !=, !==, <= and >= (<<= and >>= assign). */
static bool ta_adapter_assigns(ta_string_view code, uint32_t at) {
    char before = at ? code.pointer[at - 1] : 0, earlier = at > 1 ? code.pointer[at - 2] : 0;
    char after = at + 1 < code.length ? code.pointer[at + 1] : 0;
    if (after == '>') return true; /* an arrow */
    if (after == '=' || before == '=' || before == '!') return false;
    return !((before == '<' || before == '>') && earlier != '<' && earlier != '>');
}

/* A run of name characters at *at, which it passes. */
static bool ta_adapter_read_word(ta_string_view code, uint32_t *at, ta_string_view *word) {
    uint32_t start = *at;
    while (*at < code.length && ta_adapter_name_char(code.pointer[*at])) ++*at;
    *word = (ta_string_view){code.pointer + start, *at - start};
    return *at > start;
}

static const char ta_adapter_event_type[] = "($tsT===0?\"platform\":$tsT===1?\"internal\":\"external\")";

/* Whether every _event the expression names is _event.name, _event.type or _event.data.<identifier>,
 * read and never written: then the value of each is a scalar the call can pass, as eventShort would
 * have made it, and nothing else of _event or _event.data can be reached. The scan refuses what it
 * cannot follow: template literals, comments and regular expressions ('/'), escapes outside a string,
 * any assignment, ++ and --, delete, arguments (which would see the parameters), and names of $ts. */
static bool ta_adapter_scan_event_reads(const ta_adapter_event_reads *reads) {
    ta_string_view code = reads->code;
    ta_adapter_projection *projection = reads->projection;
    ta_adapter_output *out = reads->rewritten;
    if (ta_adapter_mentions(code, "delete") || ta_adapter_mentions(code, "arguments")) return false;
    projection->count = 0;
    bool reads_event = false;
    uint32_t copied = 0;
    for (uint32_t at = 0; at < code.length;) {
        char c = code.pointer[at];
        if (c == '\'' || c == '"') {
            for (++at; at < code.length && code.pointer[at] != c; ++at)
                if (code.pointer[at] == '\\') ++at;
            if (at >= code.length) return false;
            ++at;
            continue;
        }
        if (c == '`' || c == '/' || c == '\\' || (c == '=' && ta_adapter_assigns(code, at)) ||
            ((c == '+' || c == '-') && at + 1 < code.length && code.pointer[at + 1] == c) ||
            (c == '$' && at + 2 < code.length && code.pointer[at + 1] == 't' && code.pointer[at + 2] == 's'))
            return false;
        bool event = at + 6 <= code.length && ta_adapter_equal(code.pointer + at, "_event", 6) &&
                     (at == 0 || !ta_adapter_name_char(code.pointer[at - 1])) &&
                     (at + 6 == code.length || !ta_adapter_name_char(code.pointer[at + 6]));
        if (!event) {
            ++at;
            continue;
        }
        /* _event itself, never a property named _event of something else. */
        uint32_t before = at;
        while (before && ta_adapter_contains(" \t\n\r", code.pointer[before - 1])) --before;
        if (before && code.pointer[before - 1] == '.') return false;
        uint32_t end = at + 6;
        ta_string_view member, field = {0};
        if (end >= code.length || code.pointer[end++] != '.' || !ta_adapter_read_word(code, &end, &member)) return false;
        if (ta_adapter_same(member, "data")) {
            if (end >= code.length || code.pointer[end++] != '.' || !ta_adapter_read_word(code, &end, &field) ||
                !ta_adapter_identifier(field) || ta_adapter_same(field, "__proto__"))
                return false;
        } else if (!ta_adapter_same(member, "name") && !ta_adapter_same(member, "type"))
            return false;
        ta_adapter_view(out, (ta_string_view){code.pointer + copied, at - copied});
        if (field.length) {
            uint32_t k = 0;
            while (k < projection->count && !(projection->fields[k].length == field.length &&
                                              ta_adapter_equal(projection->fields[k].pointer, field.pointer, field.length)))
                ++k;
            if (k == projection->count) {
                if (k == PROJECTED_FIELDS) return false;
                projection->fields[projection->count++] = field;
            }
            ta_adapter_put(out, "($tsD");
            ta_adapter_number(out, k);
            ta_adapter_put(out, ")");
        } else
            ta_adapter_put(out, ta_adapter_same(member, "name") ? "($tsEventName($tsN))" : ta_adapter_event_type);
        copied = at = end;
        reads_event = true;
    }
    ta_adapter_view(out, (ta_string_view){code.pointer + copied, code.length - copied});
    return reads_event;
}

static const char ta_adapter_helpers[] =
    "export function literal(v:string){return v;}export function "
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
    "sendid,origin,origintype,invokeid,raw,data};}"
    "export function eventShort(name:unknown,type:number,data:unknown){return "
    "{name:typeof name===\"number\"?$tsEventName(name):name,"
    "type:type===0?\"platform\":type===1?\"internal\":\"external\","
    "sendid:undefined,origin:undefined,origintype:undefined,invokeid:undefined,raw:undefined,data};}\n";

static const unsigned char ta_adapter_dom_source[] = {
#include "datamodel-dom.inc"
};

static const char ta_adapter_membership[] = "export function membership(active:unknown){return (id:string)=>active[id]===true;}\n";

/* What write_module works with: the chart, its scripts, the compiler that checks each expression's
 * syntax, and the module's source text. */
typedef struct {
    ta_adapter_chart *code;
    ta_adapter_scripts *scripts;
    ta_tinyscript_compiler *compiler;
    ta_adapter_output *source;
} ta_adapter_module;

/* An expression's $tsF beside its $tsE, when the chart cannot reach _event unnamed and the expression
 * only reads scalars of it (scan_event_reads): the same wrapper (parts, as function's) around the
 * rewritten source, called with the event's name id, its type and the fields of its data. The
 * rewritten source is checked as the original was; one that does not parse gets no $tsF. False
 * when memory ran out. */
static bool ta_adapter_add_projection(const ta_adapter_module *module, const ta_adapter_expression *expression,
                                      const char *parts) {
    ta_adapter_chart *code = module->code;
    if (code->event_dynamic) return true;
    ta_adapter_output rewritten = {.allocator = &code->datamodel->allocator};
    ta_adapter_projection projection;
    bool made = true;
    if (ta_adapter_scan_event_reads(&(ta_adapter_event_reads){expression->code, &projection, &rewritten})) {
        ta_tinyscript_source input = {ta_adapter_text("fragment.js"), {rewritten.data, rewritten.length}};
        ta_tinyscript_diagnostic diagnostic;
        ta_adapter_projection *kept = NULL;
        made = !rewritten.failed;
        if (made && ta_tinyscript_check_syntax(module->compiler,
                &(ta_tinyscript_syntax_request){.source = &input, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX},
                &diagnostic) == TA_TINYSCRIPT_OK) {
            made = (kept = ta_growable_arena_alloc(&code->arena, sizeof *kept, 8)) != NULL;
        }
        if (kept) {
            *kept = projection;
            ta_adapter_output *source = module->source;
            ta_adapter_put(source, "export function $tsF");
            ta_adapter_number(source, expression->id);
            ta_adapter_put(source, "($tsN:number,$tsT:number");
            for (uint32_t k = 0; k < projection.count; ++k) {
                ta_adapter_put(source, ",$tsD");
                ta_adapter_number(source, k);
                ta_adapter_put(source, ":unknown");
            }
            ta_adapter_put(source, ")");
            for (const char *at = parts + 2; *at; ++at) { /* parts begin "()" */
                if (*at == '|') ta_adapter_view(source, (ta_string_view){(const char *)rewritten.data, (uint32_t)rewritten.length});
                else ta_adapter_bytes(source, (ta_bytes){at, 1});
            }
            code->projections[expression->id] = kept;
        }
    }
    ta_adapter_output_free(&rewritten);
    return made;
}

/* Whether the module's own code (its helpers, the DOM's and In's) names an identifier: a name it
 * declares at its top level binds there before a session variable of that name. */
static bool ta_adapter_module_names(ta_string_view name) {
    char text[NAME_SPACE + 1];
    if (name.length > NAME_SPACE) return true;
    ta_adapter_copy(text, name.pointer, name.length);
    text[name.length] = 0;
    return ta_adapter_mentions(ta_string(ta_adapter_helpers), text) || ta_adapter_mentions(ta_string(ta_adapter_membership), text) ||
           ta_adapter_mentions((ta_string_view){(const char *)ta_adapter_dom_source, sizeof ta_adapter_dom_source}, text);
}

/* The chart variable a location names alone, as an <assign> may write it straight into its slot
 * (assign): a <data> id or a <foreach> item the chart declares, which every source reads and writes
 * in that slot (d-session-variables); 0 for any other. A name the module's own code declares binds
 * there first, and names a strict program treats as special keep their meaning: both are left to
 * $tsW. */
static uint32_t ta_adapter_variable_slot(const ta_adapter_scripts *scripts, ta_string_view location) {
    static const char *const special[] = {"undefined", "NaN", "Infinity", "eval", "arguments", "globalThis"};
    if (!ta_adapter_identifier(location) || ta_adapter_protected_location(location) || ta_adapter_module_names(location))
        return 0;
    for (unsigned i = 0; i < sizeof special / sizeof special[0]; ++i)
        if (ta_adapter_same(location, special[i])) return 0;
    for (uint32_t i = SYSTEM_VARIABLES; i < scripts->variable_count; ++i)
        if (scripts->variables[i].name.length == location.length &&
            ta_adapter_equal(scripts->variables[i].name.data, location.pointer, location.length))
            return scripts->variables[i].slot;
    return 0;
}

static int ta_adapter_write_module(const ta_adapter_module *module) {
    ta_adapter_chart *code = module->code;
    ta_adapter_scripts *scripts = module->scripts;
    ta_adapter_output *source = module->source;
    ta_adapter_put(source, ta_adapter_membership);
    for (unsigned i = 0; i < SYSTEM_VARIABLES; ++i) ta_adapter_add_variable(scripts, ta_string(ta_adapter_system_names[i]), true);
    uint32_t n = ta_image_data_count(code->image, code->chart);
    for (uint32_t i = 0; i < n; ++i) {
        ta_data_info data;
        if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK ||
            !ta_adapter_identifier(data.id) || (data.id.length >= 3 && ta_adapter_equal(data.id.pointer, "$ts", 3)) ||
            !ta_adapter_add_variable(scripts, data.id, false))
            return 0;
    }
    for (uint32_t i = 0; i < code->expressions; ++i) {
        ta_expression_info expr;
        if (ta_image_expression(code->image, (ta_chart_item){code->chart, i}, &expr) != TA_OK)
            return 0;
        if (expr.kind == TA_EXPRESSION_ITEM && code->loop_count < TA_COMPILE_MAX_CONTENT_NESTING) ++code->loop_count;
        if (expr.kind == TA_EXPRESSION_ITEM && ta_adapter_identifier(expr.source) && !ta_adapter_protected_location(expr.source))
            ta_adapter_add_variable(scripts, expr.source, false);
        code->uses_in = code->uses_in || ta_adapter_mentions(expr.source, "In");
        code->uses_processors = code->uses_processors || ta_adapter_mentions(expr.source, "_ioprocessors");
        code->event_dynamic = code->event_dynamic || ta_adapter_event_dynamic(&expr);
    }
    uint8_t *entries = code->entries;
    for (uint32_t i = 0; i < code->expressions; ++i) {
        ta_expression_info expr;
        if (ta_image_expression(code->image, (ta_chart_item){code->chart, i}, &expr) != TA_OK)
            return 0;
        ta_adapter_expression expression = {i, expr.source, "$tsE"};
        const char *s = expr.source.pointer;
        /* SCXML reports a syntax error when it evaluates that expression.
         * Valid syntax with missing compiler support must still fail attach. */
        bool script = expr.kind == TA_EXPRESSION_SCRIPT || expr.kind == TA_EXPRESSION_GLOBAL_SCRIPT;
        if (script || expr.kind == TA_EXPRESSION_CONDITION ||
            expr.kind == TA_EXPRESSION_STRING || expr.kind == TA_EXPRESSION_VALUE ||
            expr.kind == TA_EXPRESSION_LOCATION) {
            ta_tinyscript_source input = {ta_adapter_text("fragment.js"), {(const uint8_t *)s, expr.source.length}};
            ta_tinyscript_diagnostic diagnostic;
            ta_tinyscript_status result = ta_tinyscript_check_syntax(module->compiler,
                &(ta_tinyscript_syntax_request){
                    .source = &input,
                    .goal = script ? TA_TINYSCRIPT_PROGRAM_SYNTAX : TA_TINYSCRIPT_EXPRESSION_SYNTAX},
                &diagnostic);
            /* An ECMAScript expression statement can end in a semicolon.
             * Strip its terminator only if the remaining source is one
             * complete expression. Locations still require an assignment target. */
            if (result == TA_TINYSCRIPT_INVALID && !script && expr.kind != TA_EXPRESSION_LOCATION) {
                size_t end = input.text.length;
                while (end && ta_adapter_contains(" \t\n\r\v\f", s[end - 1])) --end;
                if (end && s[end - 1] == ';') {
                    input.text.length = end - 1;
                    result = ta_tinyscript_check_syntax(module->compiler,
                        &(ta_tinyscript_syntax_request){.source = &input, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX},
                        &diagnostic);
                    if (result == TA_TINYSCRIPT_OK) expression.code.length = (uint32_t)input.text.length;
                }
            }
            if (result == TA_TINYSCRIPT_INVALID) {
                /* Its read and its write throw, whatever its kind. */
                for (unsigned writing = 0; writing < 2; ++writing) {
                    ta_adapter_put(source, writing ? "export function $tsW" : "export function $tsE");
                    ta_adapter_number(source, i);
                    ta_adapter_put(source, writing ? "($tsValue:unknown){" : "(){");
                    ta_adapter_put(source, "throw new SyntaxError('Invalid SCXML expression at byte ");
                    ta_adapter_number(source, diagnostic.offset);
                    ta_adapter_put(source, "');}\n");
                }
                ta_adapter_entry_name(code->entry_names[i], "$tsE", i);
                entries[i] = LOCATION_ENTRY;
                continue;
            }
            if (result != TA_TINYSCRIPT_OK) return 0;
        }
        switch (expr.kind) {
        case TA_EXPRESSION_CONDITION:
            ta_adapter_function(source, &expression, "(){return !!(|\n);}\n");
            if (ta_adapter_mentions(expr.source, "_event") && !ta_adapter_add_projection(module, &expression, "(){return !!(|\n);}\n"))
                return 0;
            entries[i] = READ_ENTRY;
            ta_adapter_entry_name(code->entry_names[i], "$tsE", i);
            break;
        case TA_EXPRESSION_STRING:
            ta_adapter_function(source, &expression, "(){return String((|\n));}\n");
            if (ta_adapter_mentions(expr.source, "_event") && !ta_adapter_add_projection(module, &expression, "(){return String((|\n));}\n"))
                return 0;
            entries[i] = READ_ENTRY;
            ta_adapter_entry_name(code->entry_names[i], "$tsE", i);
            break;
        case TA_EXPRESSION_VALUE:
            ta_adapter_function(source, &expression, "(){return (|\n);}\n");
            if (ta_adapter_mentions(expr.source, "_event") && !ta_adapter_add_projection(module, &expression, "(){return (|\n);}\n"))
                return 0;
            entries[i] = READ_ENTRY;
            ta_adapter_entry_name(code->entry_names[i], "$tsE", i);
            break;
        case TA_EXPRESSION_SCRIPT:
        case TA_EXPRESSION_GLOBAL_SCRIPT: {
            ta_tinyscript_bytes body = {(const uint8_t *)s, expr.source.length};
            if (expr.kind == TA_EXPRESSION_SCRIPT) {
                /* Action-level lexicals live for one execution. var declarations
                 * still belong to the script's global variable environment. */
                size_t size = (size_t)expr.source.length + 4;
                if (size < expr.source.length) return 0;
                char *block = ta_growable_arena_alloc(scripts->arena, size, 1);
                if (!block) return 0;
                ta_adapter_copy(block, "{\n", 2);
                ta_adapter_copy(block + 2, s, expr.source.length);
                ta_adapter_copy(block + 2 + expr.source.length, "\n}", 2);
                body = (ta_tinyscript_bytes){(const uint8_t *)block, size};
            }
            ta_adapter_entry_name(code->entry_names[i], "$tsScript", i);
            ta_adapter_add_script(scripts, code->entry_names[i], body);
            entries[i] = SCRIPT_ENTRY;
            if (expr.kind == TA_EXPRESSION_GLOBAL_SCRIPT) {
                ta_adapter_entry_name(code->declare_names[i], "$tsDeclare", i);
                scripts->exports[scripts->count - 1].declare_name = ta_adapter_text(code->declare_names[i]);
            }
            break;
        }
        case TA_EXPRESSION_CONTENT:
            break;
        case TA_EXPRESSION_ITEM:
        case TA_EXPRESSION_LOCATION:
            if (ta_adapter_protected_location(expr.source) ||
                (expr.kind == TA_EXPRESSION_ITEM && !ta_adapter_identifier(expr.source)))
                break;
            ta_adapter_entry_name(code->entry_names[i], "$tsE", i);
            ta_adapter_function(source, &expression, "(){return (|);}\n");
            expression.prefix = "$tsW";
            ta_adapter_function(source, &expression, "($tsValue:unknown){|=$tsValue;}\n");
            entries[i] = LOCATION_ENTRY;
            if (expr.kind == TA_EXPRESSION_LOCATION) code->variable_slots[i] = ta_adapter_variable_slot(scripts, expr.source);
            break;
        default:
            return 0;
        }
        if (ta_adapter_mentions(expr.source, "_event")) entries[i] = (uint8_t)(entries[i] | READS_EVENT);
    }
    ta_adapter_put(source, ta_adapter_helpers);
    if (!ta_adapter_write_event_names(source, code)) return 0;
    ta_adapter_bytes(source, (ta_bytes){ta_adapter_dom_source, sizeof ta_adapter_dom_source});
    return !source->failed;
}

static void ta_adapter_detach(void *context, void *attached) {
    ta_tinyscript_datamodel *datamodel = context;
    ta_adapter_chart *code = attached;
    if (!code) return;
    for (uint32_t i = 0; i < datamodel->chart_count; ++i)
        if (datamodel->charts[i] == code) datamodel->charts[i] = datamodel->charts[--datamodel->chart_count];
    if (code->module) ta_tinyscript_program_close(code->module);
    ta_adapter_give_back(datamodel, code->wasm.data, code->wasm.capacity);
    ta_growable_arena_free(&code->arena);
    ta_adapter_give_back(datamodel, code, sizeof *code);
}

static ta_tinyscript_buffer ta_adapter_region(const ta_tinyscript_datamodel *datamodel, size_t size) {
    void *data = ta_adapter_alloc(datamodel, size);
    return (ta_tinyscript_buffer){data, data ? size : 0, 0};
}

/* The chart in the datamodel's list, which a restore searches. */
static bool ta_adapter_list_chart(ta_tinyscript_datamodel *datamodel, ta_adapter_chart *code) {
    if (datamodel->chart_count == datamodel->chart_capacity) {
        uint32_t capacity = datamodel->chart_capacity ? 2 * datamodel->chart_capacity : 8;
        ta_adapter_chart **charts = ta_adapter_alloc(datamodel, capacity * sizeof *charts);
        if (!charts) return false;
        if (datamodel->chart_count) ta_adapter_copy(charts, datamodel->charts, datamodel->chart_count * sizeof *charts);
        ta_adapter_give_back(datamodel, datamodel->charts, datamodel->chart_capacity * sizeof *charts);
        datamodel->charts = charts;
        datamodel->chart_capacity = capacity;
    }
    datamodel->charts[datamodel->chart_count++] = code;
    return true;
}

/* The chart's module compiled and prepared from its source; the diagnostic in the datamodel's error. */
static ta_status ta_adapter_compile_chart(const ta_adapter_module *module) {
    ta_adapter_chart *code = module->code;
    ta_adapter_scripts *scripts = module->scripts;
    ta_tinyscript_datamodel *datamodel = code->datamodel;
    ta_tinyscript_buffer scratch = ta_adapter_region(datamodel, COMPILE_SPACE);
    if (!scratch.data) return TA_ERROR_NO_MEMORY;
    scripts->sources[0] = (ta_tinyscript_source){ta_adapter_text("chart.ts"), {module->source->data, module->source->length}};
    ta_tinyscript_compile_request request = {
        .sources = scripts->sources, .source_count = scripts->count + 1,
        .scripts = scripts->exports, .script_count = scripts->count, .workspace = scratch,
        .session_variables = scripts->variables, .session_variable_count = scripts->variable_count,
        .compiler = module->compiler};
    ta_tinyscript_compile_result compiled = {.image = code->wasm};
    ta_status status = TA_ERROR_UNSUPPORTED;
    if (ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK) {
        ta_adapter_output *error = &datamodel->error;
        error->length = 0;
        ta_adapter_put(error, "chart source ");
        ta_adapter_number(error, compiled.diagnostic.source);
        ta_adapter_put(error, " byte ");
        ta_adapter_number(error, compiled.diagnostic.offset);
        ta_adapter_put(error, ": ");
        ta_adapter_put(error, compiled.diagnostic.message ? compiled.diagnostic.message : "compilation failed");
    } else {
        /* The program's storage comes from the environment's allocator, sized from the image. */
        ta_allocator allocator = datamodel->allocator;
        ta_tinyscript_program_request open = {.image = {compiled.image.data, compiled.image.length},
            .allocator = {allocator.context, allocator.alloc, allocator.free}};
        ta_tinyscript_diagnostic diagnostic = {0};
        ta_tinyscript_status result = ta_tinyscript_program_open(&open, &code->module, &diagnostic);
        if (result == TA_TINYSCRIPT_OK) status = TA_OK;
        else if (result == TA_TINYSCRIPT_LIMIT) status = TA_ERROR_NO_MEMORY;
        else {
            ta_adapter_output *error = &datamodel->error;
            error->length = 0;
            ta_adapter_put(error, "chart image byte ");
            ta_adapter_number(error, diagnostic.offset);
            ta_adapter_put(error, ": ");
            ta_adapter_put(error, diagnostic.message ? diagnostic.message : "prepare failed");
        }
    }
    ta_adapter_give_back(datamodel, scratch.data, scratch.capacity);
    return status;
}

/* The chart's tables, in its arena (entry names) and attach's (sources and scripts). */
static bool ta_adapter_chart_tables(ta_adapter_chart *code, ta_adapter_scripts *scripts) {
    uint32_t expressions = code->expressions;
    uint32_t data_count = ta_image_data_count(code->image, code->chart);
    if (expressions > UINT32_MAX - 2 || data_count > UINT32_MAX - SYSTEM_VARIABLES - expressions) return false;
    scripts->variables = ta_growable_arena_alloc(scripts->arena,
        ((size_t)SYSTEM_VARIABLES + data_count + expressions) * sizeof *scripts->variables, 8);
    scripts->sources = ta_growable_arena_alloc(scripts->arena, ((size_t)expressions + 2) * sizeof *scripts->sources, 8);
    scripts->exports = ta_growable_arena_alloc(scripts->arena, ((size_t)expressions + 1) * sizeof *scripts->exports, 8);
    code->entry_names = ta_growable_arena_alloc(&code->arena, ((size_t)expressions + 1) * sizeof *code->entry_names, 1);
    code->entries = ta_growable_arena_alloc(&code->arena, (size_t)expressions + 1, 1);
    code->declare_names = ta_growable_arena_alloc(&code->arena, ((size_t)expressions + 1) * sizeof *code->declare_names, 1);
    code->projections = ta_growable_arena_alloc(&code->arena, ((size_t)expressions + 1) * sizeof *code->projections, 8);
    code->variable_slots = ta_growable_arena_alloc(&code->arena, ((size_t)expressions + 1) * sizeof *code->variable_slots, 8);
    if (!scripts->variables || !scripts->sources || !scripts->exports || !code->entry_names || !code->entries ||
        !code->declare_names || !code->projections || !code->variable_slots)
        return false;
    for (uint32_t i = 0; i <= expressions; ++i) {
        code->entry_names[i][0] = code->declare_names[i][0] = 0;
        code->entries[i] = NO_ENTRY;
        code->projections[i] = NULL;
        code->variable_slots[i] = 0;
    }
    for (uint32_t i = 0; i < expressions + 1; ++i) scripts->exports[i] = (ta_tinyscript_script){0};
    return true;
}

static ta_status ta_adapter_attach(void *context, const ta_datamodel_chart *chart, void **attached) {
    ta_tinyscript_datamodel *datamodel = context;
    ta_adapter_chart *code = ta_adapter_zeroed(datamodel, sizeof *code);
    if (!code) return TA_ERROR_NO_MEMORY;
    code->datamodel = datamodel;
    ta_growable_arena_init(&code->arena, &(ta_growable_arena_config){sizeof(ta_growable_arena_config), 0, 0, &datamodel->allocator});
    ta_growable_arena work;
    ta_growable_arena_init(&work, &(ta_growable_arena_config){sizeof(ta_growable_arena_config), 0, 0, &datamodel->allocator});
    ta_adapter_scripts scripts = {.arena = &work};
    ta_adapter_output source = {.allocator = &datamodel->allocator};
    ta_tinyscript_buffer parser = ta_adapter_region(datamodel, COMPILE_SPACE);
    ta_tinyscript_compiler *compiler;
    ta_status status = TA_ERROR_NO_MEMORY;
    code->chart = chart->chart;
    code->image = chart->image;
    code->segment = chart->segment;
    ta_image_info info;
    ta_image_get_info(code->image, &info);
    code->hash = info.content_hash;
    code->states = ta_image_state_count(code->image, code->chart);
    code->expressions = ta_image_expression_count(code->image, code->chart);
    code->wasm = ta_adapter_region(datamodel, IMAGE_SPACE);
    if (!parser.data || !code->wasm.data || !ta_adapter_chart_tables(code, &scripts) ||
        ta_tinyscript_compiler_init(parser, &compiler) != TA_TINYSCRIPT_OK)
        goto done;
    ta_adapter_module module = {code, &scripts, compiler, &source};
    status = TA_ERROR_UNSUPPORTED;
    if (!ta_adapter_write_module(&module)) {
        if (source.failed) status = TA_ERROR_NO_MEMORY;
        goto done;
    }
    code->loop_base = VARIABLE_BASE + scripts.variable_count - SYSTEM_VARIABLES;
    code->slot_count = code->loop_base + code->loop_count;
    if ((status = ta_adapter_compile_chart(&module)) != TA_OK) goto done;
    /* The chart's own variables, which a session's blob names (d-session-values). */
    status = TA_ERROR_NO_MEMORY;
    code->variable_count = scripts.variable_count - SYSTEM_VARIABLES;
    code->variables = ta_growable_arena_alloc(&code->arena, ((size_t)code->variable_count + 1) * sizeof *code->variables, 8);
    if (!code->variables) goto done;
    for (uint32_t i = 0; i < code->variable_count; ++i) {
        const ta_tinyscript_session_variable *variable = &scripts.variables[SYSTEM_VARIABLES + i];
        code->variables[i] = (ta_adapter_variable){{(const char *)variable->name.data, (uint32_t)variable->name.length},
                                                   variable->slot};
    }
    if (!ta_adapter_list_chart(datamodel, code)) goto done;
    *attached = code;
    code = NULL;
    status = TA_OK;
done:
    ta_adapter_detach(context, code);
    ta_adapter_output_free(&source);
    ta_growable_arena_free(&work);
    ta_adapter_give_back(datamodel, parser.data, parser.capacity);
    return status;
}

/* A call of one of the module's exports: its name and the slots of its arguments. */
typedef struct {
    const char *name;
    const uint32_t *slots;
    uint32_t count;
} ta_adapter_call;

/* The reply to a request of the session (the host protocol, spec/host-protocol.xml): clock.now is
 * the system's time of day in the call's environment, in milliseconds. The datamodel serves nothing
 * else, and no clock outside a step. */
static bool ta_adapter_answer(ta_adapter_session *instance, ta_tinyscript_bytes message) {
    static const char clock[] = "clock.now";
    ta_tinyscript_cbor_frame frame;
    ta_datamodel_time time;
    if (ta_tinyscript_cbor_read_frame(message, &frame) != TA_TINYSCRIPT_OK || frame.kind != TA_TINYSCRIPT_FRAME_REQUEST ||
        !ta_adapter_same((ta_string_view){(const char *)frame.method.data, (uint32_t)frame.method.length}, clock) ||
        ta_datamodel_environment_time(instance->environment, &time) != TA_OK) return false;
    uint8_t bytes[32];
    ta_tinyscript_buffer reply = {bytes, sizeof bytes, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &reply);
    ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_REPLY, .id = frame.id});
    ta_tinyscript_cbor_write_number(&writer, (double)(time.wall_ns / 1000000u));
    return ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_OK &&
           ta_tinyscript_reply(instance->realm, (ta_tinyscript_bytes){reply.data, reply.length}) == TA_TINYSCRIPT_OK;
}

/* Runs the session's call to its end on FUEL instructions, as the call's host: a request is
 * answered (ta_adapter_answer) and the run goes on; a notification, which takes no answer, is
 * dropped. A request the datamodel does not serve ends the call, cancelled, as UNSUPPORTED: the
 * evaluation fails, and the session takes its next call. */
static ta_tinyscript_status ta_adapter_drive(ta_adapter_session *instance) {
    uint64_t fuel = FUEL;
    for (;;) {
        ta_tinyscript_step step;
        ta_tinyscript_status status = ta_tinyscript_run(instance->realm, fuel, &step);
        fuel -= step.instructions < fuel ? step.instructions : fuel;
        if (status == TA_TINYSCRIPT_NOTIFY) {
            ta_tinyscript_cbor_frame frame;
            if (ta_tinyscript_cbor_read_frame(step.message, &frame) == TA_TINYSCRIPT_OK && frame.kind == TA_TINYSCRIPT_FRAME_NOTIFICATION) continue;
        } else if (status != TA_TINYSCRIPT_EFFECT) {
            return status;
        } else if (ta_adapter_answer(instance, step.message)) {
            continue;
        }
        ta_tinyscript_cancel(instance->realm);
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
}

static ta_tinyscript_status ta_adapter_run_request(ta_adapter_session *instance, const ta_tinyscript_call_request *request) {
    ta_tinyscript_status status = ta_tinyscript_call(instance->realm, request);
    return status == TA_TINYSCRIPT_OK ? ta_adapter_drive(instance) : status;
}

static ta_tinyscript_status ta_adapter_run_status(ta_adapter_session *instance, const ta_adapter_call *call) {
    return ta_adapter_run_request(instance, &(ta_tinyscript_call_request){
        .name = ta_adapter_text(call->name), .slots = call->slots, .argument_count = call->count});
}

static int ta_adapter_run(ta_adapter_session *instance, const ta_adapter_call *call) {
    return ta_adapter_run_status(instance, call) == TA_TINYSCRIPT_DONE;
}

/* The promise jobs the session's calls left queued, run at a stable point (d-jobs-between-events):
 * each run with its own fuel, until none is queued or JOB_RUNS runs are spent, so a chain of jobs
 * that never ends costs a stable point a bounded amount of fuel; a run its fuel stopped mid-job is
 * abandoned by the next call (d-fuel-abandon), the jobs after it kept. Whether none is queued. */
static bool ta_adapter_run_jobs(ta_adapter_session *instance) {
    for (unsigned run = 0; run < JOB_RUNS; ++run) {
        ta_tinyscript_status status = ta_tinyscript_run_jobs(instance->realm);
        if (status == TA_TINYSCRIPT_DONE) return true;
        if (status != TA_TINYSCRIPT_OK || ta_adapter_drive(instance) != TA_TINYSCRIPT_DONE) return false;
    }
    /* Jobs left set up the driver again: the session's next call abandons it before it takes one. */
    return ta_tinyscript_run_jobs(instance->realm) == TA_TINYSCRIPT_DONE;
}

/* Text into a slot, as a string. */
static int ta_adapter_put_text(ta_adapter_session *instance, uint32_t slot, ta_string_view s) {
    ta_adapter_output *units = &ta_adapter_of(instance)->units;
    units->length = 0;
    if (!ta_adapter_reserve(units, 2 * (size_t)s.length + 2)) return 0;
    ta_tinyscript_buffer storage = {units->data, units->capacity, 0};
    ta_tinyscript_bytes input = {(const uint8_t *)s.pointer, s.length};
    if (ta_tinyscript_decode_utf8(input, &storage) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units->data, storage.length}};
    return ta_tinyscript_write_slot(instance->realm, slot, &value) == TA_TINYSCRIPT_OK;
}

/* In, when the chart's code names it: a function over a dictionary of the active states, which
 * refresh_states keeps (a new session's membership is all inactive). */
static int ta_adapter_initialize_membership(ta_adapter_session *instance) {
    const uint32_t membership = ACTIVE;
    return !instance->code->uses_in ||
           (ta_adapter_run(instance, &(ta_adapter_call){"dictionary", NULL, 0}) &&
            ta_tinyscript_save_result(instance->realm, ACTIVE) == TA_TINYSCRIPT_OK &&
            ta_adapter_run(instance, &(ta_adapter_call){"membership", &membership, 1}) &&
            ta_tinyscript_save_result(instance->realm, IN_FUNCTION) == TA_TINYSCRIPT_OK);
}

/* The system variables a chart's code can read: _sessionid and _name always, _ioprocessors and In
 * only when the code names them (else their slots stay undefined, which nothing can see). */
static int ta_adapter_initialize_system(ta_adapter_session *instance, const ta_datamodel_system_variables *vars) {
    const uint32_t processor[] = {PROCESSORS, FIELD_KEY, FIELD_VALUE, EXPRESSION};
    if (!vars || !ta_adapter_put_text(instance, SESSION_ID, vars->sessionid) || !ta_adapter_put_text(instance, CHART_NAME, vars->name))
        return 0;
    if (instance->code->uses_processors) {
        if (!ta_adapter_run(instance, &(ta_adapter_call){"dictionary", NULL, 0}) ||
            ta_tinyscript_save_result(instance->realm, PROCESSORS) != TA_TINYSCRIPT_OK)
            return 0;
        for (uint32_t i = 0; i < vars->io_processor_count; ++i) {
            const ta_io_processor_entry *entry = &vars->io_processors[i];
            const char *alias =
                ta_adapter_same(entry->type, "http://www.w3.org/TR/scxml/#SCXMLEventProcessor")       ? "scxml"
                : ta_adapter_same(entry->type, "http://www.w3.org/TR/scxml/#BasicHTTPEventProcessor") ? "basichttp"
                                                                                           : "";
            if (!ta_adapter_put_text(instance, EXPRESSION, ta_string(alias)) ||
                !ta_adapter_put_text(instance, FIELD_KEY, entry->type) ||
                !ta_adapter_put_text(instance, FIELD_VALUE, entry->location) ||
                !ta_adapter_run(instance, &(ta_adapter_call){"addProcessor", processor, 4}))
                return 0;
        }
    }
    /* The slots are the variables (d-session-variables); _event stays undefined until an event. */
    return ta_adapter_initialize_membership(instance);
}

static bool ta_adapter_ensure_dom(ta_adapter_session *instance) {
    if (!instance->has_dom)
        instance->has_dom = ta_adapter_run(instance, &(ta_adapter_call){"createDOM", NULL, 0}) &&
            ta_tinyscript_save_result(instance->realm, DOM) == TA_TINYSCRIPT_OK;
    return instance->has_dom;
}

static bool ta_adapter_import_payload(ta_adapter_session *instance, uint32_t slot, const ta_adapter_payload *message) {
    if (!message) return ta_tinyscript_write_slot(instance->realm, slot, NULL) == TA_TINYSCRIPT_OK;
    if (ta_tinyscript_write_cbor_slot(instance->realm, slot, (ta_tinyscript_bytes){message->bytes, message->size}) !=
        TA_TINYSCRIPT_OK)
        return false;
    if (!message->dom_size) return true;
    const uint32_t args[] = {DOM, slot, DOM_METADATA};
    return ta_adapter_ensure_dom(instance) && ta_tinyscript_write_cbor_slot(instance->realm, DOM_METADATA, (ta_tinyscript_bytes){message->bytes + message->size, message->dom_size}) == TA_TINYSCRIPT_OK &&
           ta_adapter_run(instance, &(ta_adapter_call){"unpackDocuments", args, 3}) &&
           ta_tinyscript_save_result(instance->realm, slot) == TA_TINYSCRIPT_OK;
}

static void ta_adapter_release(void *context, ta_payload id) {
    ta_tinyscript_datamodel *datamodel = context;
    ta_adapter_payload *message = ta_adapter_payload_of(datamodel, id);
    if (message && !--message->refs) {
        ta_adapter_give_back(datamodel, message, ta_adapter_payload_size(message));
        ta_table_remove(&datamodel->payloads, id);
        --datamodel->observation.live_payloads;
    }
}

static void ta_adapter_retain(void *context, ta_payload id) {
    ta_adapter_payload *message = ta_adapter_payload_of(context, id);
    if (message) ++message->refs;
}

/* A new payload of one reference holding the CBOR value and its DOM side table; 0 when the heap
 * refused. */
typedef struct {
    ta_bytes value, documents;
} ta_adapter_payload_parts;

static ta_payload ta_adapter_payload_new(ta_tinyscript_datamodel *datamodel, const ta_adapter_payload_parts *parts) {
    size_t size = sizeof(ta_adapter_payload) + parts->value.length + parts->documents.length;
    ta_adapter_payload *message = ta_adapter_alloc(datamodel, size);
    uint64_t handle = 0;
    ta_adapter_payload **row = message ? ta_table_add(&datamodel->payloads, &handle) : NULL;
    if (!row) {
        ta_adapter_give_back(datamodel, message, size);
        return 0;
    }
    if (parts->value.length) ta_adapter_copy(message->bytes, parts->value.pointer, parts->value.length);
    if (parts->documents.length)
        ta_adapter_copy(message->bytes + parts->value.length, parts->documents.pointer, parts->documents.length);
    message->refs = 1;
    message->size = parts->value.length;
    message->dom_size = parts->documents.length;
    *row = message;
    ++datamodel->observation.live_payloads;
    return handle;
}

/* ---- a waiting event's data as scalars, without its _event ------------------------------------- */

/* The largest integer CBOR gives the realm as a Number: a head of magnitude m and major type 0 or 1
 * is m (or -1 - m) at most this less the major; anything larger is a BigInt. */
static const uint64_t ta_adapter_safe_magnitude = UINT64_C(9007199254740991);

/* A waiting event's data as the realm's import would read it: a map of text keys and scalars. A
 * string's bytes are its UTF-8 until project decodes them. */
typedef struct {
    bool present; /* The event has data; without, _event.data is undefined. */
    uint32_t count;
    ta_bytes keys[PROJECTED_FIELDS];
    ta_tinyscript_value values[PROJECTED_FIELDS];
} ta_adapter_fields;

/* The bytes of a big-endian number of `width` bytes at the reader's position, which it passes. */
static bool ta_adapter_read_bytes(ta_bytes *input, size_t width, uint64_t *value) {
    if (width > input->length) return false;
    const uint8_t *at = input->pointer;
    *value = 0;
    for (size_t i = 0; i < width; ++i) *value = *value << 8 | at[i];
    *input = (ta_bytes){at + width, input->length - width};
    return true;
}

/* A CBOR head of `major` in its shortest form, as the realm's import requires one. */
static bool ta_adapter_read_head(ta_bytes *input, unsigned major, uint64_t *value) {
    static const uint64_t minimum[] = {24, 256, UINT64_C(65536), UINT64_C(4294967296)};
    uint64_t head;
    if (!ta_adapter_read_bytes(input, 1, &head) || head >> 5 != major) return false;
    unsigned code = (unsigned)(head & 31);
    if (code < 24) {
        *value = code;
        return true;
    }
    return code <= 27 && ta_adapter_read_bytes(input, (size_t)1 << (code - 24), value) && *value >= minimum[code - 24];
}

/* Text the realm takes: well-formed UTF-8, as its decoder reads it. */
static bool ta_adapter_valid_text(ta_bytes text) {
    uint8_t units[2 * PROJECTED_DATA_SPACE];
    ta_tinyscript_buffer decoded = {units, sizeof units, 0};
    return text.length <= PROJECTED_DATA_SPACE &&
           ta_tinyscript_decode_utf8((ta_tinyscript_bytes){text.pointer, text.length}, &decoded) == TA_TINYSCRIPT_OK;
}

static double ta_adapter_double_of(uint64_t bits) {
    double number;
    ta_adapter_copy(&number, &bits, sizeof number);
    return number;
}

/* A half-precision float's value, exact in a double. */
static double ta_adapter_half(uint64_t bits) {
    unsigned exponent = (unsigned)(bits >> 10 & 31), fraction = (unsigned)(bits & 1023);
    double number;
    if (exponent == 31) number = ta_adapter_double_of(fraction ? UINT64_C(0x7ff8000000000000) : UINT64_C(0x7ff0000000000000));
    else {
        number = exponent ? 1024.0 + fraction : (double)fraction;
        for (unsigned i = exponent ? exponent : 1; i < 25; ++i) number /= 2;
        for (unsigned i = 25; i < exponent; ++i) number *= 2;
    }
    return bits & 0x8000 ? -number : number;
}

/* A scalar the realm imports as a primitive: a Number (an integer within the safe range, or a
 * float of any width, -0.0 kept), a boolean, null, undefined, or a string. Anything else (a BigInt,
 * bytes, a tag, an array, a map, another simple value) is refused. */
static bool ta_adapter_read_scalar(ta_bytes *input, ta_tinyscript_value *value) {
    if (!input->length) return false;
    uint8_t head = *(const uint8_t *)input->pointer;
    unsigned major = head >> 5;
    uint64_t number;
    if (major == CBOR_UNSIGNED || major == CBOR_NEGATIVE) {
        if (!ta_adapter_read_head(input, major, &number) || number > ta_adapter_safe_magnitude - major) return false;
        *value = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = major ? -1.0 - (double)number : (double)number};
        return true;
    }
    if (major == CBOR_TEXT_MAJOR) {
        if (!ta_adapter_read_head(input, major, &number) || number > input->length) return false;
        ta_bytes text = {input->pointer, (size_t)number};
        *input = (ta_bytes){(const uint8_t *)input->pointer + text.length, input->length - text.length};
        *value = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {text.pointer, text.length}};
        return ta_adapter_valid_text(text);
    }
    if (head >= CBOR_FALSE_BYTE && head <= CBOR_UNDEFINED_BYTE) {
        static const ta_tinyscript_value_kind kinds[] = {TA_TINYSCRIPT_BOOLEAN_VALUE, TA_TINYSCRIPT_BOOLEAN_VALUE,
                                                         TA_TINYSCRIPT_NULL_VALUE, TA_TINYSCRIPT_UNDEFINED_VALUE};
        *value = (ta_tinyscript_value){.kind = kinds[head - CBOR_FALSE_BYTE], .number = head == CBOR_TRUE_BYTE};
        *input = (ta_bytes){(const uint8_t *)input->pointer + 1, input->length - 1};
        return true;
    }
    if (head < CBOR_HALF_BYTE || head > CBOR_DOUBLE_BYTE) return false;
    *input = (ta_bytes){(const uint8_t *)input->pointer + 1, input->length - 1};
    if (!ta_adapter_read_bytes(input, (size_t)1 << (head - CBOR_HALF_BYTE + 1), &number)) return false;
    float single;
    uint32_t single_bits = (uint32_t)number;
    ta_adapter_copy(&single, &single_bits, sizeof single);
    double read = head == CBOR_HALF_BYTE ? ta_adapter_half(number) : head == CBOR_SINGLE_BYTE ? (double)single
                                                                                              : ta_adapter_double_of(number);
    *value = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = read};
    return true;
}

/* The waiting event's data, when the realm would import it as a flat object of scalars: a map of at
 * most PROJECTED_FIELDS distinct keys, each well-formed text, and scalar values, in at most PROJECTED_DATA_SPACE bytes with nothing after it. False
 * for anything else: the event is then made, and its import refuses what the realm would refuse. */
static bool ta_adapter_pending_fields(const ta_adapter_session *instance, ta_adapter_fields *fields) {
    fields->count = 0;
    fields->present = instance->pending_data != 0;
    if (!fields->present) return true;
    const ta_adapter_payload *message = ta_adapter_payload_of(ta_adapter_of(instance), instance->pending_data);
    if (!message || message->dom_size || message->size > PROJECTED_DATA_SPACE) return false;
    ta_bytes input = {message->bytes, message->size};
    uint64_t count, length;
    if (!ta_adapter_read_head(&input, CBOR_MAP_MAJOR, &count) || count > PROJECTED_FIELDS) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!ta_adapter_read_head(&input, CBOR_TEXT_MAJOR, &length) || length > input.length) return false;
        ta_bytes key = {input.pointer, (size_t)length};
        input = (ta_bytes){(const uint8_t *)input.pointer + key.length, input.length - key.length};
        if (!ta_adapter_valid_text(key)) return false;
        /* Well-formed UTF-8 is one string's only spelling: equal strings are equal bytes. */
        for (uint32_t j = 0; j < i; ++j)
            if (fields->keys[j].length == key.length && ta_adapter_equal(fields->keys[j].pointer, key.pointer, key.length))
                return false;
        fields->keys[i] = key;
        if (!ta_adapter_read_scalar(&input, &fields->values[i])) return false;
        fields->count = i + 1;
    }
    return input.length == 0;
}

/* The arguments of an expression's $tsF for the waiting event: its name id, its type, and the
 * fields the expression reads, each of which the data must hold as its own; a string decoded into
 * the datamodel's text, which the call copies. False when the event must be made instead. */
static bool ta_adapter_project(const ta_adapter_session *instance, const ta_adapter_projection *projection,
                               ta_tinyscript_value *values) {
    ta_adapter_fields fields;
    if (!ta_adapter_pending_fields(instance, &fields) || (projection->count && !fields.present)) return false;
    values[0] = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = instance->pending_name};
    values[1] = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = instance->pending_type};
    ta_adapter_output *units = &ta_adapter_of(instance)->text;
    units->length = 0;
    if (projection->count && !ta_adapter_reserve(units, 2 * PROJECTED_DATA_SPACE)) return false;
    for (uint32_t k = 0; k < projection->count; ++k) {
        ta_string_view field = projection->fields[k];
        uint32_t j = 0;
        while (j < fields.count && !(fields.keys[j].length == field.length &&
                                     ta_adapter_equal(fields.keys[j].pointer, field.pointer, field.length)))
            ++j;
        if (j == fields.count) return false; /* What it would read is not the data's own. */
        ta_tinyscript_value value = fields.values[j];
        if (value.kind == TA_TINYSCRIPT_STRING_VALUE) {
            ta_tinyscript_buffer decoded = {units->data + units->length, units->capacity - units->length, 0};
            if (ta_tinyscript_decode_utf8(value.bytes, &decoded) != TA_TINYSCRIPT_OK) return false;
            value.bytes = (ta_tinyscript_bytes){decoded.data, decoded.length};
            units->length += decoded.length;
        }
        values[2 + k] = value;
    }
    return true;
}

/* The waiting event's _event made in the session's realm, as event would make it, its data's
 * payload released. The slots it takes are none a call holds across an evaluation: EVENT_DATA,
 * DOM_WIRE and RAW (which import_payload fills first, for a document's metadata). */
static bool ta_adapter_materialize_event(ta_adapter_session *instance) {
    if (!instance->event_pending) return true;
    ta_tinyscript_datamodel *datamodel = ta_adapter_of(instance);
    ta_payload data = instance->pending_data;
    instance->event_pending = false;
    instance->pending_data = 0;
    const uint32_t slots[] = {DOM_WIRE, RAW, EVENT_DATA};
    ta_tinyscript_value name = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = instance->pending_name};
    ta_tinyscript_value type = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = instance->pending_type};
    bool made = ta_adapter_import_payload(instance, EVENT_DATA, ta_adapter_payload_of(datamodel, data)) &&
                ta_tinyscript_write_slot(instance->realm, DOM_WIRE, &name) == TA_TINYSCRIPT_OK &&
                ta_tinyscript_write_slot(instance->realm, RAW, &type) == TA_TINYSCRIPT_OK &&
                ta_adapter_run(instance, &(ta_adapter_call){"eventShort", slots, 3}) &&
                ta_tinyscript_save_result(instance->realm, EVENT) == TA_TINYSCRIPT_OK;
    ta_adapter_release(datamodel, data);
    return made;
}

/* A waiting event no code read: its data's payload goes back. */
static void ta_adapter_drop_event(ta_adapter_session *instance) {
    if (instance->event_pending) ta_adapter_release(ta_adapter_of(instance), instance->pending_data);
    instance->event_pending = false;
    instance->pending_data = 0;
}

static void ta_adapter_instance_close(ta_adapter_session *instance) {
    ta_tinyscript_datamodel *datamodel = ta_adapter_of(instance);
    ta_adapter_drop_event(instance);
    if (instance->realm) ta_tinyscript_session_close(instance->realm);
    ta_adapter_give_back(datamodel, instance->old_variables, instance->old_size);
    ta_adapter_give_back(datamodel, instance->membership, instance->code->uses_in ? instance->code->states : 0);
    ta_adapter_give_back(datamodel, instance, sizeof *instance);
}

/* A realm for a session of the chart, its system variables set; NULL when it cannot be had. */
static ta_adapter_session *ta_adapter_instance_open(ta_adapter_chart *code, const ta_datamodel_system_variables *system) {
    ta_tinyscript_datamodel *datamodel = code->datamodel;
    ta_adapter_session *instance = ta_adapter_zeroed(datamodel, sizeof *instance);
    if (!instance) return NULL;
    instance->code = code;
    if (code->uses_in) instance->membership = ta_adapter_zeroed(datamodel, code->states);
    if ((code->uses_in && code->states && !instance->membership) ||
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){
            .program = code->module, .engine = datamodel->executor, .workspace = {NULL, REALM_SPACE, 0},
            .slot_count = code->slot_count}, &instance->realm) != TA_TINYSCRIPT_OK ||
        !(system ? ta_adapter_initialize_system(instance, system) : ta_adapter_initialize_membership(instance))) {
        ta_adapter_instance_close(instance);
        return NULL;
    }
    return instance;
}

/* The instance under a new handle; 0 when the table refused, the instance closed. */
static ta_status ta_adapter_instance_add(ta_tinyscript_datamodel *datamodel, ta_adapter_session *instance, uint64_t *handle) {
    ta_adapter_session **row = ta_table_add(&datamodel->sessions, handle);
    if (!row) {
        ta_adapter_instance_close(instance);
        return TA_ERROR_NO_MEMORY;
    }
    *row = instance;
    return TA_OK;
}

static ta_status ta_adapter_create(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    ta_tinyscript_datamodel *datamodel = context;
    ta_adapter_session *instance = ta_adapter_instance_open(start->chart_context, start->system_variables);
    if (instance) instance->has_initial_data = start->init != 0;
    bool ok = instance && ta_adapter_import_payload(instance, INIT_DATA, ta_adapter_payload_of(datamodel, start->init));
    ta_adapter_release(context, start->init); /* Core moves this reference into create. */
    if (!ok) {
        if (instance) ta_adapter_instance_close(instance);
        return TA_ERROR_EXECUTION;
    }
    (void)ta_adapter_run_jobs(instance);
    return ta_adapter_instance_add(datamodel, instance, handle);
}

static void ta_adapter_destroy(const ta_datamodel_call *call) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (!instance) return;
    ta_table_remove(&((ta_tinyscript_datamodel *)call->datamodel)->sessions, call->instance);
    ta_adapter_instance_close(instance);
}

static int ta_adapter_refresh_states(ta_adapter_session *instance, const ta_datamodel_environment *environment) {
    ta_adapter_chart *code = instance->code;
    if (!environment || !code->uses_in) return 1;
    const uint32_t slots[] = {ACTIVE, FIELD_KEY, FIELD_VALUE};
    for (uint32_t i = 0; i < code->states; ++i) {
        uint8_t active = !!ta_datamodel_environment_in(environment, i);
        if (instance->membership[i] == active) continue;
        ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_BOOLEAN_VALUE, .number = active};
        if (!ta_adapter_put_text(instance, FIELD_KEY, ta_image_state_name(code->image, code->chart, i)) ||
            ta_tinyscript_write_slot(instance->realm, FIELD_VALUE, &value) != TA_TINYSCRIPT_OK ||
            !ta_adapter_run(instance, &(ta_adapter_call){"setField", slots, 3}))
            return 0;
        instance->membership[i] = active;
    }
    return 1;
}

static int ta_adapter_xml_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

/* txml's blocks come from the datamodel's XML arena above a mark released after the parse, so its
 * frees are nothing and a warmed parse calls no allocator. A block aligned above 8, which the arena
 * does not give, is a larger block aligned by hand. */
static void *ta_adapter_txml_alloc(void *self, size_t size, size_t alignment) {
    ta_growable_arena *arena = self;
    if (alignment <= 8) return ta_growable_arena_alloc(arena, size, alignment ? alignment : 1);
    uint8_t *block = ta_growable_arena_alloc(arena, size + alignment, 8);
    return block ? (void *)(((uintptr_t)block + alignment - 1) & ~(uintptr_t)(alignment - 1)) : NULL;
}

static void ta_adapter_txml_free(void *self, const txml_allocator_free_params *params) {
    (void)self; /* the parse's mark releases it */
    (void)params;
}

static const txml_allocator_vtable ta_adapter_txml_vtable = {ta_adapter_txml_alloc, ta_adapter_txml_free};

static ta_string_view ta_adapter_txml_view(txml_str text_value) {
    return (ta_string_view){text_value.ptr ? text_value.ptr : "", text_value.length};
}

/* One element's row: [depth, prefix, local name, namespace, {attribute: value}]. */
typedef struct {
    ta_cbor_writer *writer;
    ta_adapter_output *name; /* a qualified attribute name, built here */
    uint32_t depth;
} ta_adapter_rows;

static void ta_adapter_element_row(ta_adapter_rows *rows, txml_cursor cursor) {
    ta_cbor_writer *writer = rows->writer;
    txml_qname name = {{0}, {0}};
    txml_doc_name_at(cursor.doc, txml_node_name_id(cursor), &name);
    ta_cbor_write_array(writer, 5);
    ta_cbor_write_uint(writer, rows->depth);
    ta_cbor_write_text(writer, ta_adapter_txml_view(txml_node_prefix(cursor)));
    ta_cbor_write_text(writer, ta_adapter_txml_view(name.local));
    ta_cbor_write_text(writer, ta_adapter_txml_view(name.ns));
    ta_cbor_write_map(writer, TA_CBOR_COUNT_LATER);
    txml_attr_cursor attribute;
    for (txml_move moved = txml_first_attribute(cursor, &attribute); moved == TXML_MOVED;
         moved = txml_next_attribute(&attribute)) {
        txml_attribute_view view;
        txml_qname key = {{0}, {0}};
        if (txml_attribute_read(attribute, &view) != TXML_OK || txml_doc_name_at(cursor.doc, view.name, &key) != TXML_OK)
            continue;
        rows->name->length = 0;
        if (view.prefix.length && !(key.local.length == view.prefix.length &&
                                    ta_adapter_equal(key.local.ptr, view.prefix.ptr, view.prefix.length))) {
            ta_adapter_view(rows->name, ta_adapter_txml_view(view.prefix));
            ta_adapter_put(rows->name, ":");
        }
        ta_adapter_view(rows->name, ta_adapter_txml_view(key.local));
        ta_cbor_write_text(writer, (ta_string_view){(const char *)rows->name->data, (uint32_t)rows->name->length});
        ta_cbor_write_text(writer, ta_adapter_txml_view(view.value));
    }
    ta_cbor_write_end(writer);
}

/* The document's elements as a flat preorder table, which preserves element order at any depth:
 * [markup, [row...]]. The guest receives it as one CBOR value and makes this realm's DOM views. */
static ta_status ta_adapter_write_rows(ta_adapter_rows *rows, const txml_doc *doc) {
    txml_cursor cursor = txml_doc_root(doc);
    rows->depth = 0;
    if (txml_first_child(&cursor) != TXML_MOVED) return TA_ERROR_INVALID;
    for (;;) {
        bool element = txml_kind(cursor) == TXML_NODE_ELEMENT;
        if (element) ta_adapter_element_row(rows, cursor);
        txml_cursor child = cursor;
        if (element && txml_first_child(&child) == TXML_MOVED) {
            cursor = child;
            ++rows->depth;
            continue;
        }
        while (txml_next_sibling(&cursor) != TXML_MOVED) {
            if (!rows->depth || txml_parent(&cursor) != TXML_MOVED) return rows->name->failed ? TA_ERROR_NO_MEMORY : TA_OK;
            --rows->depth;
        }
    }
}

/* XML content parsed with txml into the session's DOM (DOM slot); INVALID when it is not
 * well-formed, so the caller reads it as text. */
static ta_status ta_adapter_read_xml(ta_adapter_session *instance, ta_string_view markup) {
    ta_tinyscript_datamodel *datamodel = ta_adapter_of(instance);
    ta_growable_arena *arena = &datamodel->xml;
    ta_growable_arena_mark mark = ta_growable_arena_position(arena);
    txml_parser_config config = {{(void *)arena, &ta_adapter_txml_vtable}, TXML_LIMITS_DEFAULT, XML_STAGING, 0, 0};
    txml_parser *parser = NULL;
    if (txml_parser_init(&parser, &config) != TXML_OK) {
        ta_growable_arena_release(arena, mark);
        return TA_ERROR_NO_MEMORY;
    }
    const uint8_t *bytes = (const uint8_t *)markup.pointer;
    uint32_t fed = 0;
    txml_step step = TXML_STEP_NEED_INPUT;
    for (unsigned rounds = 0; rounds < 1u << 20; ++rounds) {
        if (step == TXML_STEP_NEED_INPUT) fed += txml_parse_feed(parser, (txml_bytes){bytes + fed, markup.length - fed}, true);
        step = txml_parse_step(parser);
        if (step == TXML_STEP_DONE || step == TXML_STEP_FAILED || step == TXML_STEP_NEED_MEMORY) break;
        if (step == TXML_STEP_NEED_INPUT && fed == markup.length) {
            step = TXML_STEP_FAILED; /* everything was given: it cannot end */
            break;
        }
    }
    ta_status status = step == TXML_STEP_NEED_MEMORY ? TA_ERROR_NO_MEMORY : TA_ERROR_INVALID;
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){0}, &datamodel->allocator);
    if (step == TXML_STEP_DONE) {
        ta_cbor_write_array(&writer, 2);
        ta_cbor_write_text(&writer, markup);
        ta_cbor_write_array(&writer, TA_CBOR_COUNT_LATER);
        ta_adapter_rows rows = {&writer, &datamodel->text, 0};
        status = ta_adapter_write_rows(&rows, txml_parser_doc(parser));
        ta_cbor_write_end(&writer);
    }
    txml_parser_destroy(parser);
    ta_growable_arena_release(arena, mark); /* the tree is read: the parse's blocks end */
    ta_bytes wire;
    if (status == TA_OK) status = ta_cbor_writer_bytes(&writer, &wire);
    const uint32_t args[] = {DOM, DOM_WIRE};
    if (status == TA_OK && (!ta_adapter_ensure_dom(instance) ||
        ta_tinyscript_write_cbor_slot(instance->realm, DOM_WIRE, (ta_tinyscript_bytes){wire.pointer, wire.length}) !=
            TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"readDocument", args, 2}))) status = TA_ERROR_EXECUTION;
    ta_cbor_writer_free(&writer);
    return status;
}

static ta_status ta_adapter_read_content(ta_adapter_session *instance, ta_string_view text_value) {
    uint32_t start = 0;
    while (start < text_value.length && ta_adapter_xml_space(text_value.pointer[start]))
        ++start;
    if (start < text_value.length && text_value.pointer[start] == '<') {
        ta_status status = ta_adapter_read_xml(instance, text_value);
        if (status != TA_ERROR_INVALID) return status;
    }
    const uint32_t slot = FIELD_VALUE;
    if (!ta_adapter_put_text(instance, slot, text_value)) return TA_ERROR_NO_MEMORY;
    if (start < text_value.length && ta_adapter_contains("{[\"-0123456789tfn", text_value.pointer[start])) {
        ta_tinyscript_status status = ta_adapter_run_status(instance, &(ta_adapter_call){"parseContent", &slot, 1});
        if (status == TA_TINYSCRIPT_DONE) return TA_OK;
        if (status != TA_TINYSCRIPT_THROWN) return TA_ERROR_EXECUTION;
    }
    ta_adapter_output *text_out = &ta_adapter_of(instance)->text;
    text_out->length = 0;
    if (!ta_adapter_reserve(text_out, (size_t)text_value.length + 1)) return TA_ERROR_NO_MEMORY;
    char *normalized = (char *)text_out->data;
    uint32_t n = 0;
    int space = 0;
    for (uint32_t i = start; i < text_value.length; ++i) {
        char ch = text_value.pointer[i];
        if (ta_adapter_xml_space(ch))
            space = 1;
        else {
            if (space && n) normalized[n++] = ' ';
            normalized[n++] = ch;
            space = 0;
        }
    }
    int ok = ta_adapter_put_text(instance, slot, (ta_string_view){normalized, n}) &&
             ta_adapter_run(instance, &(ta_adapter_call){"literal", &slot, 1});
    return ok ? TA_OK : TA_ERROR_EXECUTION;
}

static ta_status ta_adapter_evaluate(const ta_datamodel_call *call, uint32_t id, int write) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    ta_tinyscript_datamodel_observation *stats = &((ta_tinyscript_datamodel *)call->datamodel)->observation;
    if (id < instance->code->expressions) {
        ta_expression_info expr;
        if (ta_image_expression(instance->code->image, (ta_chart_item){instance->code->chart, id},
                                &expr) != TA_OK)
            return TA_ERROR_INVALID;
        if (!write && expr.kind == TA_EXPRESSION_CONTENT) {
            ++stats->evaluations;
            ta_status status = ta_adapter_read_content(instance, expr.source);
            if (status != TA_OK) ++stats->errors;
            return status;
        }
        if (write && ((expr.kind == TA_EXPRESSION_LOCATION && ta_adapter_protected_location(expr.source)) ||
                      (expr.kind == TA_EXPRESSION_ITEM &&
                       (!ta_adapter_identifier(expr.source) || ta_adapter_protected_location(expr.source)))))
            return TA_ERROR_EXECUTION;
    }
    const ta_adapter_chart *code = instance->code;
    uint8_t entry = id < code->expressions ? code->entries[id] : NO_ENTRY;
    /* An expression that reads only scalars of a waiting event takes them as its $tsF's arguments,
     * and the event goes on waiting: no _event is made. */
    ta_tinyscript_value projected[2 + PROJECTED_FIELDS];
    const ta_adapter_projection *projection = NULL;
    if ((entry & READS_EVENT) && !write && instance->event_pending && code->projections[id] &&
        ta_adapter_project(instance, code->projections[id], projected))
        projection = code->projections[id];
    else if ((entry & READS_EVENT) && !ta_adapter_materialize_event(instance)) {
        ++stats->errors;
        return TA_ERROR_EXECUTION;
    }
    entry = (uint8_t)(entry & ENTRY_KIND);
    ++stats->evaluations;
    if (ta_adapter_refresh_states(instance, call->environment)) {
        /* The expression's own export: its read, a location's write with the value, or a script. An
         * expression without that entry throws, as a TypeError would. */
        ta_tinyscript_status status = TA_TINYSCRIPT_THROWN;
        if (write ? entry == LOCATION_ENTRY : entry != NO_ENTRY) {
            char name[NAME_SPACE];
            if (write) ta_adapter_entry_name(name, "$tsW", id);
            if (projection) ta_adapter_entry_name(name, "$tsF", id);
            const uint32_t value = VALUE;
            status = projection
                ? ta_adapter_run_request(instance, &(ta_tinyscript_call_request){
                      .name = ta_adapter_text(name), .values = projected, .argument_count = 2 + projection->count})
                : ta_adapter_run_status(instance, &(ta_adapter_call){write ? name : code->entry_names[id],
                                                                      write ? &value : NULL, write ? 1u : 0u});
        }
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

static ta_status ta_adapter_assign(const ta_datamodel_call *call, ta_expression location, ta_expression expr) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    uint32_t slot = location < instance->code->expressions ? instance->code->variable_slots[location] : 0;
    if (ta_adapter_evaluate(call, expr, 0) != TA_OK) return TA_ERROR_EXECUTION;
    if (slot) {
        /* A chart variable named alone is its slot, which $tsW would write without a check that can
         * throw: the value goes there, and the write counts as the evaluation it replaces. */
        ++((ta_tinyscript_datamodel *)call->datamodel)->observation.evaluations;
        return ta_tinyscript_save_result(instance->realm, slot) == TA_TINYSCRIPT_OK ? TA_OK : TA_ERROR_EXECUTION;
    }
    if (ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK) return TA_ERROR_EXECUTION;
    return ta_adapter_evaluate(call, location, 1);
}

/* A value expression that is a literal a slot takes as it is, with nothing to run and nothing to
 * allocate: undefined, null, true, false, or a decimal integer of at most 15 digits (exact as a
 * double), around spaces. */
static bool ta_adapter_literal(ta_string_view s, ta_tinyscript_value *value) {
    while (s.length && ta_adapter_contains(" \t\n\r", *s.pointer)) ++s.pointer, --s.length;
    while (s.length && ta_adapter_contains(" \t\n\r", s.pointer[s.length - 1])) --s.length;
    static const char *const words[] = {"undefined", "null", "true", "false"};
    static const ta_tinyscript_value_kind kinds[] = {TA_TINYSCRIPT_UNDEFINED_VALUE, TA_TINYSCRIPT_NULL_VALUE,
                                                     TA_TINYSCRIPT_BOOLEAN_VALUE, TA_TINYSCRIPT_BOOLEAN_VALUE};
    for (unsigned i = 0; i < sizeof words / sizeof words[0]; ++i)
        if (ta_adapter_same(s, words[i])) {
            *value = (ta_tinyscript_value){.kind = kinds[i], .number = i == 2};
            return true;
        }
    if (!s.length || s.length > 15 || (s.length > 1 && s.pointer[0] == '0')) return false;
    double number = 0;
    for (uint32_t i = 0; i < s.length; ++i) {
        if (s.pointer[i] < '0' || s.pointer[i] > '9') return false;
        number = number * 10 + (s.pointer[i] - '0');
    }
    *value = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = number};
    return true;
}

static ta_status ta_adapter_initialize(const ta_datamodel_call *call, uint32_t i) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    ta_adapter_chart *code = instance->code;
    ta_data_info data;
    if (ta_image_data(code->image, (ta_chart_item){code->chart, i}, &data) != TA_OK)
        return TA_ERROR_INVALID;
    if (instance->has_initial_data) {
        const uint32_t args[] = {INIT_DATA, FIELD_KEY};
        ta_tinyscript_value value;
        ta_tinyscript_buffer scalar = {0};
        if (!ta_adapter_put_text(instance, FIELD_KEY, data.id) || !ta_adapter_run(instance, &(ta_adapter_call){"hasField", args, 2}) ||
            ta_tinyscript_read_result(instance->realm, &scalar, &value) != TA_TINYSCRIPT_OK ||
            value.kind != TA_TINYSCRIPT_BOOLEAN_VALUE)
            return TA_ERROR_EXECUTION;
        if (value.number != 0) {
            return ta_adapter_run(instance, &(ta_adapter_call){"getField", args, 2}) &&
                   ta_tinyscript_save_result(instance->realm, VARIABLE_BASE + i) == TA_TINYSCRIPT_OK
                ? TA_OK : TA_ERROR_EXECUTION;
        }
    }
    if (data.expression == TA_NIL) return TA_OK;
    /* <data> i is the chart's variable in slot VARIABLE_BASE + i (write_module). A literal the slot
     * holds as it is goes there without a call. */
    ta_expression_info expr;
    ta_tinyscript_value literal;
    if (ta_image_expression(code->image, (ta_chart_item){code->chart, data.expression}, &expr) == TA_OK &&
        expr.kind == TA_EXPRESSION_VALUE && ta_adapter_literal(expr.source, &literal))
        return ta_tinyscript_write_slot(instance->realm, VARIABLE_BASE + i, &literal) == TA_TINYSCRIPT_OK ? TA_OK
                                                                                                    : TA_ERROR_EXECUTION;
    if (ta_adapter_evaluate(call, data.expression, 0) != TA_OK) return TA_ERROR_EXECUTION;
    return ta_tinyscript_save_result(instance->realm, VARIABLE_BASE + i) == TA_TINYSCRIPT_OK ? TA_OK : TA_ERROR_EXECUTION;
}

static ta_status ta_adapter_condition(const ta_datamodel_call *call, ta_expression expr, int *out) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    ta_tinyscript_value result;
    ta_tinyscript_buffer storage = {0};
    if (ta_adapter_evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_read_result(instance->realm, &storage, &result) != TA_TINYSCRIPT_OK ||
        result.kind != TA_TINYSCRIPT_BOOLEAN_VALUE)
        return TA_ERROR_EXECUTION;
    *out = result.number != 0;
    return TA_OK;
}

static ta_status ta_adapter_script(const ta_datamodel_call *call, ta_expression expr) {
    return ta_adapter_evaluate(call, expr, 0);
}

static ta_status ta_adapter_assign_string(const ta_datamodel_call *call, ta_expression expr,
                               ta_string_view value) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    return ta_adapter_put_text(instance, VALUE, value) ? ta_adapter_evaluate(call, expr, 1) : TA_ERROR_EXECUTION;
}

static ta_status ta_adapter_bind_event(const ta_datamodel_call *call, const ta_event_view *event) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (instance) (void)ta_adapter_run_jobs(instance); /* Before the event: what the last step left. */
    if (event->type > TA_EVENT_TYPE_EXTERNAL) {
        ++((ta_tinyscript_datamodel *)call->datamodel)->observation.errors;
        return TA_ERROR_UNSUPPORTED;
    }
    const uint32_t slots[] = {EVENT_NAME,  EVENT_TYPE, SEND_ID, ORIGIN,
                              ORIGIN_TYPE, INVOKE_ID,  RAW,     EVENT_DATA};
    const ta_string_view fields[] = {event->name,       {NULL, 0},
                                     event->sendid,     event->origin,
                                     event->origintype, event->invokeid,
                                     event->raw};
    ta_string_view known = ta_image_event_name(instance->code->image, event->name_id);
    bool literal = ta_adapter_event_literal(event->name) && known.length == event->name.length &&
                   ta_adapter_equal(known.pointer, event->name.pointer, known.length);
    /* An event with an image name and none of the fields a peer gives waits until code that can
     * read _event runs (materialize_event); a chart whose code can read it unnamed makes it now. */
    ta_adapter_drop_event(instance);
    if (literal && !event->sendid.length && !event->origin.length && !event->origintype.length &&
        !event->invokeid.length && !event->raw.length) {
        ta_adapter_retain(call->datamodel, event->data);
        instance->pending_data = event->data;
        instance->pending_name = event->name_id;
        instance->pending_type = (uint8_t)(event->type & 3u);
        instance->event_pending = true;
        if (instance->code->event_dynamic && !ta_adapter_materialize_event(instance)) return TA_ERROR_EXECUTION;
        instance->has_event = true;
        return TA_OK;
    }
    ta_tinyscript_value name_id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = event->name_id};
    ta_tinyscript_value type = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = event->type};
    /* The data first: its documents' metadata takes a slot a field takes after it. */
    if (!ta_adapter_import_payload(instance, EVENT_DATA, ta_adapter_payload_of(call->datamodel, event->data)))
        return TA_ERROR_EXECUTION;
    if ((literal && ta_tinyscript_write_slot(instance->realm, EVENT_NAME, &name_id) != TA_TINYSCRIPT_OK) ||
        ta_tinyscript_write_slot(instance->realm, EVENT_TYPE, &type) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    for (unsigned i = literal ? 2 : 0; i < sizeof fields / sizeof fields[0]; ++i) {
        if (i == 1) continue;
        if (i < 2 || fields[i].length) {
            if (!ta_adapter_put_text(instance, slots[i], fields[i])) return TA_ERROR_EXECUTION;
        } else if (ta_tinyscript_write_slot(instance->realm, slots[i], NULL) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    }
    if (!ta_adapter_run(instance, &(ta_adapter_call){"event", slots, 8}) || ta_tinyscript_save_result(instance->realm, EVENT) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    instance->has_event = true;
    return TA_OK;
}

static ta_status ta_adapter_log_text(const ta_datamodel_call *call, ta_expression expr, ta_string_view *out) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    ta_tinyscript_datamodel *datamodel = call->datamodel;
    ta_tinyscript_value result;
    if (ta_adapter_evaluate(call, expr, 0) != TA_OK) return TA_ERROR_EXECUTION;
    const uint32_t args[] = {DOM, VALUE};
    if (instance->has_dom && (ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"documentText", args, 2}))) return TA_ERROR_EXECUTION;
    /* The string's UTF-16, then its UTF-8 (at most three bytes for two), each in a buffer that
     * grows: a long line is never cut. */
    ta_adapter_output *units = &datamodel->units, *text_out = &datamodel->text;
    units->length = text_out->length = 0;
    ta_tinyscript_buffer storage = {0};
    ta_tinyscript_status status = ta_tinyscript_read_result(instance->realm, &storage, &result);
    if (status == TA_TINYSCRIPT_LIMIT) {
        if (!ta_adapter_reserve(units, storage.length)) return TA_ERROR_NO_MEMORY;
        storage = (ta_tinyscript_buffer){units->data, units->capacity, 0};
        status = ta_tinyscript_read_result(instance->realm, &storage, &result);
    }
    if (status != TA_TINYSCRIPT_OK || result.kind != TA_TINYSCRIPT_STRING_VALUE) return TA_ERROR_EXECUTION;
    if (!ta_adapter_reserve(text_out, result.bytes.length / 2 * 3 + 1)) return TA_ERROR_NO_MEMORY;
    ta_tinyscript_buffer utf8 = {text_out->data, text_out->capacity, 0};
    if (ta_tinyscript_encode_utf8(result.bytes, &utf8) != TA_TINYSCRIPT_OK) return TA_ERROR_EXECUTION;
    *out = (ta_string_view){(const char *)text_out->data, (uint32_t)utf8.length};
    return TA_OK;
}

/* Each nested loop roots its own shallow copy. Changes to the original
 * array cannot replace the next item, while object identities stay live. */
static ta_status ta_adapter_foreach_begin(const ta_datamodel_call *call, ta_expression expr,
                               ta_datamodel_loop *loop) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (instance->loops >= instance->code->loop_count) return TA_ERROR_NO_MEMORY;
    uint32_t slot = instance->code->loop_base + instance->loops;
    uint32_t input = VALUE;
    if (ta_adapter_evaluate(call, expr, 0) != TA_OK ||
        ta_tinyscript_save_result(instance->realm, input) != TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"loopValues", &input, 1}) ||
        ta_tinyscript_save_result(instance->realm, slot) != TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"loopLength", &slot, 1}))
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

static ta_status ta_adapter_foreach_item(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (loop->iter < instance->code->loop_base || loop->iter >= instance->code->loop_base + instance->loops)
        return TA_ERROR_INVALID;
    const uint32_t slots[] = {(uint32_t)loop->iter, FIELD_KEY};
    ta_tinyscript_value index = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = loop->i};
    if (ta_tinyscript_write_slot(instance->realm, FIELD_KEY, &index) != TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"loopValue", slots, 2}) ||
        ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
        ta_adapter_evaluate(call, loop->item, 1) != TA_OK)
        return TA_ERROR_EXECUTION;
    if (loop->index == TA_NIL) return TA_OK;
    if (ta_tinyscript_write_slot(instance->realm, VALUE, &index) != TA_TINYSCRIPT_OK)
        return TA_ERROR_EXECUTION;
    return ta_adapter_evaluate(call, loop->index, 1);
}

static void ta_adapter_foreach_end(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (!instance->loops || loop->iter != instance->code->loop_base + instance->loops - 1) return;
    ta_tinyscript_write_slot(instance->realm, (uint32_t)loop->iter, NULL);
    --instance->loops;
}

static ta_status ta_adapter_capture(const ta_datamodel_call *call, const ta_datamodel_capture *request,
                         ta_payload *captured) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    *captured = 0;
    if (request->content != TA_NIL) {
        if (ta_adapter_evaluate(call, request->content, 0) != TA_OK ||
            ta_tinyscript_save_result(instance->realm, CAPTURE) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    } else {
        if (!request->param_count && !request->namelist_count) return TA_OK;
        if (!ta_adapter_run(instance, &(ta_adapter_call){"dictionary", NULL, 0}) ||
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
            if (ta_adapter_evaluate(call, id, 0) != TA_OK ||
                ta_tinyscript_save_result(instance->realm, VALUE) != TA_TINYSCRIPT_OK ||
                !ta_adapter_put_text(instance, FIELD_KEY, name) || !ta_adapter_run(instance, &(ta_adapter_call){"setField", args, 3}))
                return TA_ERROR_EXECUTION;
        }
    }
    if (instance->has_dom) {
        const uint32_t args[] = {DOM, CAPTURE}, pair = DOM_WIRE;
        if (!ta_adapter_run(instance, &(ta_adapter_call){"packDocuments", args, 2}) ||
            ta_tinyscript_save_result(instance->realm, pair) != TA_TINYSCRIPT_OK ||
            !ta_adapter_run(instance, &(ta_adapter_call){"firstPart", &pair, 1}) ||
            ta_tinyscript_save_result(instance->realm, CAPTURE) != TA_TINYSCRIPT_OK ||
            !ta_adapter_run(instance, &(ta_adapter_call){"secondPart", &pair, 1}) ||
            ta_tinyscript_save_result(instance->realm, DOM_METADATA) != TA_TINYSCRIPT_OK)
            return TA_ERROR_EXECUTION;
    }
    /* The value and its documents are read into the datamodel's output, then copied into a
     * payload of exactly their size. */
    ta_tinyscript_datamodel *datamodel = call->datamodel;
    ta_adapter_output *out = &datamodel->output;
    /* A short output's LIMIT says the size each part needs: the value, then its side table, each
     * read again once with that much room. LIMIT with no size is the engine's scratch. */
    size_t capacity = 128;
    for (unsigned tries = 0; tries < 3 && capacity <= REALM_SPACE; ++tries) {
        out->length = 0;
        if (!ta_adapter_reserve(out, capacity)) return TA_ERROR_NO_MEMORY;
        ta_tinyscript_buffer bytes = {out->data, out->capacity, 0};
        ta_tinyscript_status status =
            ta_tinyscript_read_cbor_slot(instance->realm, CAPTURE, &bytes);
        if (status == TA_TINYSCRIPT_LIMIT && bytes.length > bytes.capacity) {
            capacity = bytes.length;
            continue;
        }
        size_t dom_size = 0;
        if (status == TA_TINYSCRIPT_OK && instance->has_dom) {
            ta_tinyscript_buffer meta = {out->data + bytes.length, out->capacity - bytes.length, 0};
            status = ta_tinyscript_read_cbor_slot(instance->realm, DOM_METADATA, &meta);
            if (status == TA_TINYSCRIPT_LIMIT && meta.length > meta.capacity) {
                capacity = bytes.length + meta.length;
                continue;
            }
            /* The empty CBOR array has a one-byte encoding. Its side table
             * adds nothing to a plain payload, even in a realm that read XML. */
            if (meta.length > 1) dom_size = meta.length;
        }
        if (status == TA_TINYSCRIPT_OK) {
            ta_adapter_payload *message = ta_adapter_alloc(datamodel, sizeof *message + bytes.length + dom_size);
            if (!message) return TA_ERROR_NO_MEMORY;
            message->size = bytes.length;
            message->dom_size = dom_size;
            message->refs = 1;
            ta_adapter_copy(message->bytes, out->data, bytes.length + dom_size);
            uint64_t handle = 0;
            ta_adapter_payload **row = ta_table_add(&datamodel->payloads, &handle);
            if (!row) {
                ta_adapter_give_back(datamodel, message, ta_adapter_payload_size(message));
                return TA_ERROR_NO_MEMORY;
            }
            *row = message;
            *captured = handle;
            ++datamodel->observation.live_payloads;
            ta_tinyscript_write_slot(instance->realm, CAPTURE, NULL);
            ta_tinyscript_write_slot(instance->realm, DOM_WIRE, NULL);
            ta_tinyscript_write_slot(instance->realm, DOM_METADATA, NULL);
            return TA_OK;
        }
        return status == TA_TINYSCRIPT_LIMIT ? TA_ERROR_NO_MEMORY : TA_ERROR_UNSUPPORTED;
    }
    return TA_ERROR_NO_MEMORY;
}


/* ---- a session stored as its values (d-session-values) ----------------------------------------
 * A blob is [1, the image's content hash, the chart index, {"v": {name: value} the chart's
 * variable slots, "e": _event once bound, "i": the init parameters while they can be read, "g", "l"
 * and, when not empty, "a" and "d": the realm's globals as ta_tinyscript_read_globals writes them}],
 * each value the
 * value table's CBOR as ta_tinyscript_read_cbor_slot writes it. A value outside the table (a
 * function, a promise, an XML document) refuses the session, naming the variable. A function a
 * chart-level script declares is not stored: its declare entry makes it again on the wake. */

enum { BLOB_FORMAT = 1, MAX_VALUE_BYTES = 64 * 1024 * 1024, GLOBAL_PARTS = 4 /* "g", "l", "a", "d" */ };

/* A CBOR head of `major` and `value` in its shortest form. */
typedef struct {
    unsigned major;
    uint64_t value;
} ta_adapter_head;

static void ta_adapter_output_head(ta_adapter_output *out, ta_adapter_head head) {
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
    ta_adapter_bytes(out, (ta_bytes){bytes, length});
}

static void ta_adapter_output_text(ta_adapter_output *out, ta_string_view text_value) {
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_TEXT_MAJOR, text_value.length});
    ta_adapter_bytes(out, (ta_bytes){(const uint8_t *)text_value.pointer, text_value.length});
}

/* A slot's value appended to out; LIMIT when it needs more than MAX_VALUE_BYTES or the engine's
 * scratch is short. A short output's LIMIT says the size the value needs, so one retry reads it. */
static ta_tinyscript_status ta_adapter_output_slot(ta_adapter_output *out, ta_adapter_session *instance, uint32_t slot) {
    size_t room = 256;
    for (unsigned tries = 0; tries < 2; ++tries) {
        if (!ta_adapter_reserve(out, room)) return TA_TINYSCRIPT_LIMIT;
        ta_tinyscript_buffer bytes = {out->data + out->length, out->capacity - out->length, 0};
        ta_tinyscript_status status = ta_tinyscript_read_cbor_slot(instance->realm, slot, &bytes);
        if (status == TA_TINYSCRIPT_OK) out->length += bytes.length;
        if (status != TA_TINYSCRIPT_LIMIT || bytes.length <= bytes.capacity || bytes.length > MAX_VALUE_BYTES) return status;
        room = bytes.length;
    }
    return TA_TINYSCRIPT_LIMIT;
}

/* Variable `name`, a slot of the session, appended as a value; its status, with the reason when
 * it cannot be stored. */
typedef struct {
    ta_string_view name;
    uint32_t slot;
} ta_adapter_stored;

/* Whether a slot's value holds an XML document or one of its nodes, in a realm that made a DOM:
 * the value table would write a node as a plain object and the wake would give back one without
 * its document (d-session-xml-refused), so such a session is refused. Its side table, as
 * packDocuments writes it for a capture, is one byte (the empty array) when it holds none. A value
 * packDocuments refuses (a cycle) is left to the value table, which refuses it too. */
static bool ta_adapter_holds_document(ta_adapter_session *instance, uint32_t slot) {
    if (!instance->has_dom) return false;
    const uint32_t args[] = {DOM, slot}, pair = DOM_WIRE;
    if (!ta_adapter_run(instance, &(ta_adapter_call){"packDocuments", args, 2}) ||
        ta_tinyscript_save_result(instance->realm, pair) != TA_TINYSCRIPT_OK ||
        !ta_adapter_run(instance, &(ta_adapter_call){"secondPart", &pair, 1}) ||
        ta_tinyscript_save_result(instance->realm, DOM_METADATA) != TA_TINYSCRIPT_OK)
        return false;
    uint8_t empty[1];
    ta_tinyscript_buffer side = {empty, sizeof empty, 0};
    return ta_tinyscript_read_cbor_slot(instance->realm, DOM_METADATA, &side) ==
           TA_TINYSCRIPT_LIMIT;
}

static ta_status ta_adapter_output_variable(
ta_tinyscript_datamodel *datamodel, ta_adapter_session *instance, ta_adapter_stored variable) {
    if (ta_adapter_holds_document(instance, variable.slot)) {
        ta_adapter_output *error = &datamodel->error;
        error->length = 0;
        ta_adapter_put(error, "variable '");
        ta_adapter_view(error, variable.name);
        ta_adapter_put(error, "' cannot be stored: it holds an XML document, which a hibernated session does not carry");
        return TA_ERROR_UNSUPPORTED;
    }
    ta_tinyscript_status status = ta_adapter_output_slot(&datamodel->output, instance, variable.slot);
    if (datamodel->output.failed) return TA_ERROR_NO_MEMORY;
    if (status == TA_TINYSCRIPT_OK) return TA_OK;
    ta_adapter_output *error = &datamodel->error;
    error->length = 0;
    ta_adapter_put(error, "variable '");
    ta_adapter_view(error, variable.name);
    ta_adapter_put(error, "' cannot be stored: it holds a value outside the value table (a function, a promise, "
                          "an XML document, a cycle, or one too large)");
    return TA_ERROR_UNSUPPORTED;
}

/* The realm's globals appended as the blob's "g", "l", "a" and "d" pairs, the map head at `head`
 * counting the parts "a" and "d" too: the map
 * ta_tinyscript_read_globals writes, without its head. */
static ta_status ta_adapter_output_globals(ta_tinyscript_datamodel *datamodel, ta_adapter_session *instance, size_t head) {
    ta_adapter_output *out = &datamodel->output;
    uint8_t name[128];
    ta_tinyscript_buffer refused = {name, sizeof name, 0};
    size_t room = 256;
    for (unsigned tries = 0; tries < 2; ++tries) {
        if (!ta_adapter_reserve(out, room)) return TA_ERROR_NO_MEMORY;
        ta_tinyscript_buffer bytes = {out->data + out->length, out->capacity - out->length, 0};
        ta_tinyscript_status status = ta_tinyscript_read_globals(instance->realm, &bytes, &refused);
        if (status == TA_TINYSCRIPT_OK) {
            if (!bytes.length || bytes.data[0] < (CBOR_MAP_MAJOR << 5 | 2) || bytes.data[0] > (CBOR_MAP_MAJOR << 5 | GLOBAL_PARTS))
                return TA_ERROR_INVALID;
            out->data[head] = (uint8_t)(out->data[head] + (bytes.data[0] - (CBOR_MAP_MAJOR << 5 | 2)));
            for (size_t i = 1; i < bytes.length; ++i) bytes.data[i - 1] = bytes.data[i];
            out->length += bytes.length - 1;
            return TA_OK;
        }
        if (status == TA_TINYSCRIPT_UNSUPPORTED) {
            ta_adapter_output *error = &datamodel->error;
            error->length = 0;
            ta_adapter_put(error, "global '");
            if (refused.length <= sizeof name) ta_adapter_bytes(error, (ta_bytes){name, refused.length});
            ta_adapter_put(error, "' cannot be stored: it holds a value outside the value table (a function a "
                                  "script did not declare, a promise, an XML document, a cycle, or one too large)");
            return TA_ERROR_UNSUPPORTED;
        }
        if (status != TA_TINYSCRIPT_LIMIT) return TA_ERROR_INVALID;
        /* A short output's LIMIT says the size the map needs; 0 is the engine's scratch. */
        if (bytes.length <= bytes.capacity || bytes.length > MAX_VALUE_BYTES) break;
        room = bytes.length;
    }
    return TA_ERROR_UNSUPPORTED;
}

/* A scalar as the realm's export writes it: a Number that is a safe integer other than -0 as an
 * integer, any other as a double (NaN as one NaN); a string as its UTF-8, which is the payload's. */
static void ta_adapter_output_scalar(ta_adapter_output *out, const ta_tinyscript_value *value) {
    if (value->kind == TA_TINYSCRIPT_STRING_VALUE) {
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_TEXT_MAJOR, value->bytes.length});
        ta_adapter_bytes(out, (ta_bytes){value->bytes.data, value->bytes.length});
        return;
    }
    if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE) {
        uint8_t simple = value->kind == TA_TINYSCRIPT_BOOLEAN_VALUE ? (value->number != 0 ? CBOR_TRUE_BYTE : CBOR_FALSE_BYTE)
                         : value->kind == TA_TINYSCRIPT_NULL_VALUE ? CBOR_NULL_BYTE : CBOR_UNDEFINED_BYTE;
        ta_adapter_bytes(out, (ta_bytes){&simple, 1});
        return;
    }
    double number = value->number;
    uint64_t bits;
    ta_adapter_copy(&bits, &number, sizeof bits);
    double safe = (double)ta_adapter_safe_magnitude;
    if (number >= -safe && number <= safe && (double)(int64_t)number == number && bits != UINT64_C(1) << 63) {
        ta_adapter_output_head(out, number < 0 ? (ta_adapter_head){CBOR_NEGATIVE, (uint64_t)(-1.0 - number)}
                                               : (ta_adapter_head){CBOR_UNSIGNED, (uint64_t)number});
        return;
    }
    if ((bits & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000)) bits = UINT64_C(0x7ff8000000000000);
    uint8_t bytes[9] = {CBOR_DOUBLE_BYTE};
    for (unsigned i = 0; i < 8; ++i) bytes[8 - i] = (uint8_t)(bits >> (8 * i));
    ta_adapter_bytes(out, (ta_bytes){bytes, sizeof bytes});
}

/* A waiting event's _event appended as the realm's export of eventShort's object writes it, without
 * making it: {name, type, sendid, origin, origintype, invokeid, raw (each undefined), data}. Only an
 * event whose data pending_fields reads; any other is made and written from the realm. */
static void ta_adapter_output_pending(ta_adapter_output *out, const ta_adapter_session *instance,
                                      const ta_adapter_fields *fields) {
    static const char *const types[] = {"platform", "internal", "external"};
    static const char *const absent[] = {"sendid", "origin", "origintype", "invokeid", "raw"};
    static const uint8_t undefined_byte = CBOR_UNDEFINED_BYTE;
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_MAP_MAJOR, 8});
    ta_adapter_output_text(out, ta_string("name"));
    ta_adapter_output_text(out, ta_image_event_name(instance->code->image, instance->pending_name));
    ta_adapter_output_text(out, ta_string("type"));
    ta_adapter_output_text(out, ta_string(types[instance->pending_type < 2 ? instance->pending_type : 2]));
    for (unsigned i = 0; i < sizeof absent / sizeof absent[0]; ++i) {
        ta_adapter_output_text(out, ta_string(absent[i]));
        ta_adapter_bytes(out, (ta_bytes){&undefined_byte, 1});
    }
    ta_adapter_output_text(out, ta_string("data"));
    if (!fields->present) {
        ta_adapter_bytes(out, (ta_bytes){&undefined_byte, 1});
        return;
    }
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_MAP_MAJOR, fields->count});
    for (uint32_t i = 0; i < fields->count; ++i) {
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_TEXT_MAJOR, fields->keys[i].length});
        ta_adapter_bytes(out, fields->keys[i]);
        ta_adapter_output_scalar(out, &fields->values[i]);
    }
}

/* The session's blob appended to the output. */
static ta_status ta_adapter_output_session(ta_tinyscript_datamodel *datamodel, ta_adapter_session *instance) {
    ta_adapter_chart *code = instance->code;
    /* A blob stores _event as the realm's value. A waiting event of scalar data is written as that
     * value without being made, so a snapshot of many sessions makes none; any other is made first. */
    ta_adapter_fields fields;
    bool pending = instance->event_pending && ta_adapter_pending_fields(instance, &fields);
    if (!pending && !ta_adapter_materialize_event(instance)) return TA_ERROR_EXECUTION;
    ta_adapter_output *out = &datamodel->output;
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, 4});
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, BLOB_FORMAT});
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, code->hash});
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, code->chart});
    size_t head = out->length; /* At most 9 pairs: one byte, which the globals' parts "a" and "d" count up. */
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_MAP_MAJOR, 3u + instance->has_event + instance->has_initial_data});
    ta_adapter_output_text(out, ta_string("v"));
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_MAP_MAJOR, code->variable_count});
    ta_status status = TA_OK;
    for (uint32_t i = 0; i < code->variable_count && status == TA_OK; ++i) {
        ta_adapter_output_text(out, code->variables[i].name);
        status = ta_adapter_output_variable(datamodel, instance, (ta_adapter_stored){code->variables[i].name, code->variables[i].slot});
    }
    if (status == TA_OK && instance->has_event) {
        ta_adapter_output_text(out, ta_string("e"));
        if (pending) ta_adapter_output_pending(out, instance, &fields);
        else status = ta_adapter_output_variable(datamodel, instance, (ta_adapter_stored){ta_string("_event"), EVENT});
    }
    if (status == TA_OK && instance->has_initial_data) {
        ta_adapter_output_text(out, ta_string("i"));
        status = ta_adapter_output_variable(datamodel, instance, (ta_adapter_stored){ta_string("the init parameters"), INIT_DATA});
    }
    if (status == TA_OK) status = ta_adapter_output_globals(datamodel, instance, head);
    return status == TA_OK && out->failed ? TA_ERROR_NO_MEMORY : status;
}

static void ta_adapter_output_reset(ta_tinyscript_datamodel *datamodel) {
    datamodel->output.length = 0;
    datamodel->output.failed = false;
    datamodel->error.length = 0;
}

/* The stable point after a macrostep: the jobs its calls left queued run. */
static void ta_adapter_detach_event(const ta_datamodel_call *call) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    if (instance) (void)ta_adapter_run_jobs(instance);
}

static ta_status ta_adapter_serialize(const ta_datamodel_call *call, ta_bytes *out) {
    ta_tinyscript_datamodel *datamodel = call->datamodel;
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    *out = (ta_bytes){0};
    if (!instance) return TA_ERROR_INVALID;
    /* A blob holds no job: while jobs stay queued the session stays resident, and core asks again. */
    if (!ta_adapter_run_jobs(instance)) return TA_ERROR_STATE;
    ta_adapter_output_reset(datamodel);
    ta_status status = ta_adapter_output_session(datamodel, instance);
    if (status == TA_OK) *out = (ta_bytes){datamodel->output.data, datamodel->output.length};
    return status;
}

/* The next item of a reader, whole: a view of its bytes. */
static bool ta_adapter_read_whole(ta_cbor_reader *reader, ta_bytes *out) {
    size_t start = reader->at;
    uint32_t depth = reader->depth;
    ta_cbor_item item;
    if (ta_cbor_read(reader, &item) != 1) return false;
    while (reader->depth > depth)
        if (ta_cbor_read(reader, &item) != 1) return false;
    *out = (ta_bytes){(const uint8_t *)reader->message.pointer + start, reader->at - start};
    return true;
}

static bool ta_adapter_read_item(ta_cbor_reader *reader, uint32_t kind, ta_cbor_item *item) {
    return ta_cbor_read(reader, item) == 1 && item->kind == kind;
}

typedef struct {
    uint64_t hash;
    uint32_t chart;
    ta_bytes variables, event, init, globals, lexicals, attributed, deleted; /* Empty: absent. */
} ta_adapter_blob;

static bool ta_adapter_read_blob(ta_bytes bytes, ta_adapter_blob *blob) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    *blob = (ta_adapter_blob){0};
    ta_cbor_reader_init(&reader, bytes);
    if (!ta_adapter_read_item(&reader, TA_CBOR_ARRAY, &item) || item.count != 4 || !ta_adapter_read_item(&reader, TA_CBOR_UINT, &item) ||
        item.value != BLOB_FORMAT || !ta_adapter_read_item(&reader, TA_CBOR_UINT, &item))
        return false;
    blob->hash = item.value;
    if (!ta_adapter_read_item(&reader, TA_CBOR_UINT, &item) || item.value > UINT32_MAX) return false;
    blob->chart = (uint32_t)item.value;
    if (!ta_adapter_read_item(&reader, TA_CBOR_MAP, &item)) return false;
    for (uint32_t pairs = item.count; pairs; --pairs) {
        ta_bytes value;
        if (!ta_adapter_read_item(&reader, TA_CBOR_TEXT, &item) || item.count != 1 || !ta_adapter_read_whole(&reader, &value)) return false;
        uint8_t key = ((const uint8_t *)item.bytes.pointer)[0];
        ta_bytes *field = key == 'v' ? &blob->variables : key == 'e' ? &blob->event : key == 'i' ? &blob->init :
                          key == 'g' ? &blob->globals : key == 'l' ? &blob->lexicals :
                          key == 'a' ? &blob->attributed : key == 'd' ? &blob->deleted : NULL;
        if (field) *field = value;
    }
    return blob->variables.length && ta_cbor_read(&reader, &item) == 0;
}

static bool ta_adapter_write_value(ta_adapter_session *instance, uint32_t slot, ta_bytes value) {
    return ta_tinyscript_write_cbor_slot(instance->realm, slot, (ta_tinyscript_bytes){value.pointer, value.length}) ==
           TA_TINYSCRIPT_OK;
}

/* The chart-level scripts' declarations made again in a new session (their functions, their
 * lexicals uninitialized), then, for a blob of this chart, its globals and lexicals given back. A
 * migration's new chart keeps its own declarations: the old chart's globals are not its. */
static ta_status ta_adapter_restore_globals(ta_adapter_session *instance, const ta_adapter_blob *blob) {
    ta_adapter_chart *code = instance->code;
    for (uint32_t i = 0; i < code->expressions; ++i)
        if (code->declare_names[i][0] && !ta_adapter_run(instance, &(ta_adapter_call){code->declare_names[i], NULL, 0})) return TA_ERROR_INVALID;
    if (blob->hash != code->hash || blob->chart != code->chart || !blob->globals.length || !blob->lexicals.length)
        return TA_OK;
    const ta_bytes parts[GLOBAL_PARTS] = {blob->globals, blob->lexicals, blob->attributed, blob->deleted};
    static const char names[GLOBAL_PARTS] = {'g', 'l', 'a', 'd'};
    size_t size = 1;
    unsigned count = 0;
    for (unsigned i = 0; i < GLOBAL_PARTS; ++i) {
        size += parts[i].length ? 2 + parts[i].length : 0;
        count += parts[i].length != 0;
    }
    ta_adapter_output *joined = &ta_adapter_of(instance)->text; /* No string is handed out during a wake. */
    joined->length = 0;
    if (!ta_adapter_reserve(joined, size)) return TA_ERROR_NO_MEMORY;
    uint8_t *message = joined->data, *at = message + 1;
    message[0] = (uint8_t)(CBOR_MAP_MAJOR << 5 | count);
    for (unsigned i = 0; i < GLOBAL_PARTS; ++i) {
        if (!parts[i].length) continue;
        at[0] = CBOR_TEXT_MAJOR << 5 | 1;
        at[1] = (uint8_t)names[i];
        ta_adapter_copy(at + 2, parts[i].pointer, parts[i].length);
        at += 2 + parts[i].length;
    }
    ta_tinyscript_status status = ta_tinyscript_write_globals(instance->realm, (ta_tinyscript_bytes){message, size});
    return status == TA_TINYSCRIPT_OK ? TA_OK : TA_ERROR_INVALID;
}

/* The blob's values into a new session of its chart, or of a newer version of it (a migration:
 * the variables the new chart declares, by name; the old ones kept for migrate). */
static ta_status ta_adapter_apply_blob(ta_adapter_session *instance, const ta_adapter_blob *blob) {
    ta_adapter_chart *code = instance->code;
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, blob->variables);
    if (!ta_adapter_read_item(&reader, TA_CBOR_MAP, &item)) return TA_ERROR_INVALID;
    for (uint32_t pairs = item.count; pairs; --pairs) {
        ta_bytes value;
        if (!ta_adapter_read_item(&reader, TA_CBOR_TEXT, &item)) return TA_ERROR_INVALID;
        ta_bytes name = item.bytes;
        if (!ta_adapter_read_whole(&reader, &value)) return TA_ERROR_INVALID;
        for (uint32_t i = 0; i < code->variable_count; ++i)
            if (code->variables[i].name.length == name.length &&
                ta_adapter_equal(code->variables[i].name.pointer, name.pointer, name.length)) {
                if (!ta_adapter_write_value(instance, code->variables[i].slot, value)) return TA_ERROR_INVALID;
                break;
            }
    }
    ta_status status = ta_adapter_restore_globals(instance, blob);
    if (status != TA_OK) return status;
    if (blob->hash != code->hash || blob->chart != code->chart) {
        if (blob->variables.length > UINT32_MAX ||
            !(instance->old_variables = ta_adapter_alloc(ta_adapter_of(instance), blob->variables.length)))
            return TA_ERROR_NO_MEMORY;
        ta_adapter_copy(instance->old_variables, blob->variables.pointer, blob->variables.length);
        instance->old_size = (uint32_t)blob->variables.length;
    }
    if (blob->event.length) {
        if (!ta_adapter_write_value(instance, EVENT, blob->event)) return TA_ERROR_INVALID;
        instance->has_event = true;
    }
    if (blob->init.length) {
        if (!ta_adapter_write_value(instance, INIT_DATA, blob->init)) return TA_ERROR_INVALID;
        instance->has_initial_data = true;
    }
    return TA_OK;
}

static ta_status ta_adapter_deserialize(void *context, const ta_datamodel_start *start, uint64_t *handle) {
    ta_adapter_blob blob;
    if (!ta_adapter_read_blob(start->state, &blob)) return TA_ERROR_INVALID;
    ta_adapter_session *instance = ta_adapter_instance_open(start->chart_context, start->system_variables);
    if (!instance) return TA_ERROR_EXECUTION;
    ta_status status = ta_adapter_apply_blob(instance, &blob);
    if (status != TA_OK) {
        ta_adapter_instance_close(instance);
        return status;
    }
    return ta_adapter_instance_add(context, instance, handle);
}

/* After a deserialize of an older version's blob: its variables, all of them, as one payload. */
static ta_status ta_adapter_migrate(const ta_datamodel_call *call, ta_payload *bindings) {
    ta_adapter_session *instance = ta_adapter_instance_of(call);
    *bindings = 0;
    if (!instance) return TA_ERROR_INVALID;
    if (!instance->old_variables) return TA_OK;
    *bindings = ta_adapter_payload_new(call->datamodel, &(ta_adapter_payload_parts){{instance->old_variables, instance->old_size}, {0}});
    ta_adapter_give_back(call->datamodel, instance->old_variables, instance->old_size);
    instance->old_variables = NULL;
    instance->old_size = 0;
    return *bindings ? TA_OK : TA_ERROR_NO_MEMORY;
}

/* ---- payloads in blobs and at core's neutral interfaces -----------------------------------------
 * A payload in a blob is [value, its documents' side table or null]; at to_wire and from_wire it
 * is its value. */

static ta_status ta_adapter_payload_serialize(void *context, ta_payload id, ta_bytes *out) {
    ta_tinyscript_datamodel *datamodel = context;
    ta_adapter_payload *message = ta_adapter_payload_of(datamodel, id);
    *out = (ta_bytes){0};
    if (!message) return TA_ERROR_INVALID;
    ta_adapter_output_reset(datamodel);
    ta_adapter_output_head(&datamodel->output, (ta_adapter_head){CBOR_ARRAY_MAJOR, 2});
    ta_adapter_bytes(&datamodel->output, (ta_bytes){message->bytes, message->size});
    if (message->dom_size) ta_adapter_bytes(&datamodel->output, (ta_bytes){message->bytes + message->size, message->dom_size});
    else ta_adapter_bytes(&datamodel->output, (ta_bytes){(const uint8_t[]){CBOR_NULL_BYTE}, 1});
    if (datamodel->output.failed) return TA_ERROR_NO_MEMORY;
    *out = (ta_bytes){datamodel->output.data, datamodel->output.length};
    return TA_OK;
}

static bool ta_adapter_read_payload(ta_bytes blob, ta_adapter_payload_parts *parts) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_cbor_reader_init(&reader, blob);
    if (!ta_adapter_read_item(&reader, TA_CBOR_ARRAY, &item) || item.count != 2 || !ta_adapter_read_whole(&reader, &parts->value) ||
        !ta_adapter_read_whole(&reader, &parts->documents) || ta_cbor_read(&reader, &item) != 0)
        return false;
    if (parts->documents.length == 1 && ((const uint8_t *)parts->documents.pointer)[0] == CBOR_NULL_BYTE) parts->documents = (ta_bytes){0};
    return true;
}

static ta_status ta_adapter_payload_deserialize(void *context, ta_bytes blob, ta_payload *out) {
    ta_adapter_payload_parts parts;
    *out = 0;
    if (!ta_adapter_read_payload(blob, &parts)) return TA_ERROR_INVALID;
    *out = ta_adapter_payload_new(context, &parts);
    return *out ? TA_OK : TA_ERROR_NO_MEMORY;
}

static ta_status ta_adapter_to_wire(void *context, ta_payload id, ta_bytes *out) {
    ta_adapter_payload *message = ta_adapter_payload_of(context, id);
    *out = (ta_bytes){0};
    if (!message) return TA_ERROR_INVALID;
    *out = (ta_bytes){message->bytes, message->size};
    return TA_OK;
}

static ta_status ta_adapter_from_wire(void *context, ta_bytes cbor, ta_payload *out) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    ta_bytes whole;
    *out = 0;
    ta_cbor_reader_init(&reader, cbor);
    if (!ta_adapter_read_whole(&reader, &whole) || ta_cbor_read(&reader, &item) != 0) return TA_ERROR_INVALID;
    *out = ta_adapter_payload_new(context, &(ta_adapter_payload_parts){cbor, {0}});
    return *out ? TA_OK : TA_ERROR_NO_MEMORY;
}

static const ta_datamodel_vtable ta_adapter_vtable = {.size = sizeof ta_adapter_vtable,
                                           .flags = TA_DATAMODEL_EVENT_DETACHABLE,
                                           .name = "ecmascript",
                                           .chart_attach = ta_adapter_attach,
                                           .chart_detach = ta_adapter_detach,
                                           .create = ta_adapter_create,
                                           .destroy = ta_adapter_destroy,
                                           .init_data = ta_adapter_initialize,
                                           .bind_event = ta_adapter_bind_event,
                                           .detach_event = ta_adapter_detach_event,
                                           .eval_condition = ta_adapter_condition,
                                           .assign = ta_adapter_assign,
                                           .assign_string = ta_adapter_assign_string,
                                           .script = ta_adapter_script,
                                           .log = ta_adapter_log_text,
                                           .eval_string = ta_adapter_log_text,
                                           .foreach_begin = ta_adapter_foreach_begin,
                                           .foreach_item = ta_adapter_foreach_item,
                                           .foreach_end = ta_adapter_foreach_end,
                                           .capture = ta_adapter_capture,
                                           .retain = ta_adapter_retain,
                                           .release = ta_adapter_release,
                                           .serialize = ta_adapter_serialize,
                                           .deserialize = ta_adapter_deserialize,
                                           .migrate = ta_adapter_migrate,
                                           .to_wire = ta_adapter_to_wire,
                                           .from_wire = ta_adapter_from_wire,
                                           .payload_serialize = ta_adapter_payload_serialize,
                                           .payload_deserialize = ta_adapter_payload_deserialize};

/* ---- the whole datamodel, for a host snapshot ----------------------------------------------------
 * {"s": the sessions table's namespace, "p": the payloads', "sessions": [[handle, segment, chart,
 * [_sessionid, _name, _ioprocessors], blob]], "payloads": [[handle, references, payload blob]]}. */

/* A table's namespace appended as a byte string. */
static ta_status ta_adapter_output_table(ta_adapter_output *out, const ta_table *table) {
    ta_buffer probe = {NULL, 0, 0};
    ta_status status = ta_table_snapshot(table, &probe);
    if (status != TA_OK && status != TA_ERROR_NO_MEMORY) return status;
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_BYTES_MAJOR, probe.length});
    if (!ta_adapter_reserve(out, probe.length)) return TA_ERROR_NO_MEMORY;
    ta_buffer room = {out->data + out->length, probe.length, 0};
    if ((status = ta_table_snapshot(table, &room)) != TA_OK) return status;
    out->length += room.length;
    return TA_OK;
}

static ta_status ta_adapter_output_rows(ta_tinyscript_datamodel *datamodel) {
    ta_adapter_output *out = &datamodel->output;
    static const uint32_t system_slots_stored[] = {SESSION_ID, CHART_NAME, PROCESSORS};
    ta_adapter_output_text(out, ta_string("sessions"));
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, datamodel->sessions.count});
    for (uint32_t slot = 0; slot < datamodel->sessions.capacity; ++slot) {
        ta_adapter_session **row = ta_table_at(&datamodel->sessions, slot);
        if (!row) continue;
        ta_adapter_session *instance = *row;
        instance->environment = NULL; /* A snapshot is no step's: the last call's environment has ended. */
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, 5});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, ta_table_handle(&datamodel->sessions, slot)});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, instance->code->segment});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, instance->code->chart});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, 3});
        for (unsigned i = 0; i < 3; ++i) {
            ta_status status = ta_adapter_output_variable(datamodel, instance, (ta_adapter_stored){ta_string(ta_adapter_system_names[i]), system_slots_stored[i]});
            if (status != TA_OK) return status;
        }
        ta_status status = ta_adapter_output_session(datamodel, instance);
        if (status != TA_OK) return status;
    }
    ta_adapter_output_text(out, ta_string("payloads"));
    ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, datamodel->payloads.count});
    for (uint32_t slot = 0; slot < datamodel->payloads.capacity; ++slot) {
        ta_adapter_payload **row = ta_table_at(&datamodel->payloads, slot);
        if (!row) continue;
        ta_adapter_payload *message = *row;
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, 3});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, ta_table_handle(&datamodel->payloads, slot)});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_UNSIGNED, message->refs});
        ta_adapter_output_head(out, (ta_adapter_head){CBOR_ARRAY_MAJOR, 2});
        ta_adapter_bytes(out, (ta_bytes){message->bytes, message->size});
        if (message->dom_size) ta_adapter_bytes(out, (ta_bytes){message->bytes + message->size, message->dom_size});
        else ta_adapter_bytes(out, (ta_bytes){(const uint8_t[]){CBOR_NULL_BYTE}, 1});
    }
    return out->failed ? TA_ERROR_NO_MEMORY : TA_OK;
}

ta_status ta_tinyscript_datamodel_snapshot(ta_tinyscript_datamodel *datamodel, ta_buffer *out) {
    ta_adapter_output_reset(datamodel);
    ta_adapter_output_head(&datamodel->output, (ta_adapter_head){CBOR_MAP_MAJOR, 4});
    ta_adapter_output_text(&datamodel->output, ta_string("s"));
    ta_status status = ta_adapter_output_table(&datamodel->output, &datamodel->sessions);
    if (status == TA_OK) {
        ta_adapter_output_text(&datamodel->output, ta_string("p"));
        status = ta_adapter_output_table(&datamodel->output, &datamodel->payloads);
    }
    if (status == TA_OK) status = ta_adapter_output_rows(datamodel);
    if (status != TA_OK) return status;
    size_t length = datamodel->output.length;
    if (length > out->capacity) {
        out->length = length;
        return TA_ERROR_NO_MEMORY;
    }
    ta_adapter_copy(out->pointer, datamodel->output.data, length);
    out->length = length;
    return TA_OK;
}

static ta_adapter_chart *ta_adapter_chart_at(const ta_tinyscript_datamodel *datamodel, uint64_t segment, uint64_t chart) {
    for (uint32_t i = 0; i < datamodel->chart_count; ++i)
        if (datamodel->charts[i]->segment == segment && datamodel->charts[i]->chart == chart) return datamodel->charts[i];
    return NULL;
}

/* A session row of a snapshot into the session table's row of its handle. */
static ta_status ta_adapter_restore_session(ta_tinyscript_datamodel *datamodel, ta_cbor_reader *reader) {
    ta_cbor_item item;
    uint64_t numbers[3];
    ta_bytes system[3], blob_bytes;
    if (!ta_adapter_read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 5) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 3; ++i) {
        if (!ta_adapter_read_item(reader, TA_CBOR_UINT, &item)) return TA_ERROR_INVALID;
        numbers[i] = item.value;
    }
    if (!ta_adapter_read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 3) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 3; ++i)
        if (!ta_adapter_read_whole(reader, &system[i])) return TA_ERROR_INVALID;
    ta_adapter_blob blob;
    ta_adapter_session **row = ta_table_get(&datamodel->sessions, numbers[0]);
    ta_adapter_chart *code = ta_adapter_chart_at(datamodel, numbers[1], numbers[2]);
    if (!ta_adapter_read_whole(reader, &blob_bytes) || !ta_adapter_read_blob(blob_bytes, &blob) || !row || *row || !code)
        return TA_ERROR_INVALID;
    ta_adapter_session *instance = ta_adapter_instance_open(code, NULL);
    if (!instance) return TA_ERROR_EXECUTION;
    static const uint32_t system_slots_stored[] = {SESSION_ID, CHART_NAME, PROCESSORS};
    ta_status status = TA_OK;
    for (unsigned i = 0; i < 3 && status == TA_OK; ++i)
        if (!ta_adapter_write_value(instance, system_slots_stored[i], system[i])) status = TA_ERROR_INVALID;
    if (status == TA_OK) status = ta_adapter_apply_blob(instance, &blob);
    if (status != TA_OK) {
        ta_adapter_instance_close(instance);
        return status;
    }
    *(ta_adapter_session **)ta_table_get(&datamodel->sessions, numbers[0]) = instance;
    return TA_OK;
}

static ta_status ta_adapter_restore_payload(ta_tinyscript_datamodel *datamodel, ta_cbor_reader *reader) {
    ta_cbor_item item;
    ta_bytes blob;
    ta_adapter_payload_parts parts;
    if (!ta_adapter_read_item(reader, TA_CBOR_ARRAY, &item) || item.count != 3 || !ta_adapter_read_item(reader, TA_CBOR_UINT, &item))
        return TA_ERROR_INVALID;
    uint64_t handle = item.value;
    if (!ta_adapter_read_item(reader, TA_CBOR_UINT, &item) || !item.value || item.value > UINT32_MAX) return TA_ERROR_INVALID;
    uint32_t refs = (uint32_t)item.value;
    ta_adapter_payload **row = ta_table_get(&datamodel->payloads, handle);
    if (!ta_adapter_read_whole(reader, &blob) || !ta_adapter_read_payload(blob, &parts) || !row || *row) return TA_ERROR_INVALID;
    ta_adapter_payload *message = ta_adapter_alloc(datamodel, sizeof *message + parts.value.length + parts.documents.length);
    if (!message) return TA_ERROR_NO_MEMORY;
    ta_adapter_copy(message->bytes, parts.value.pointer, parts.value.length);
    if (parts.documents.length) ta_adapter_copy(message->bytes + parts.value.length, parts.documents.pointer, parts.documents.length);
    message->refs = refs;
    message->size = parts.value.length;
    message->dom_size = parts.documents.length;
    *row = message;
    ++datamodel->observation.live_payloads;
    return TA_OK;
}

ta_status ta_tinyscript_datamodel_restore(ta_tinyscript_datamodel *datamodel, ta_bytes state) {
    ta_cbor_reader reader;
    ta_cbor_item item;
    if (datamodel->sessions.count || datamodel->payloads.count) return TA_ERROR_STATE;
    ta_cbor_reader_init(&reader, state);
    if (!ta_adapter_read_item(&reader, TA_CBOR_MAP, &item) || item.count != 4) return TA_ERROR_INVALID;
    for (unsigned i = 0; i < 2; ++i) {
        if (!ta_adapter_read_item(&reader, TA_CBOR_TEXT, &item) || !ta_adapter_read_item(&reader, TA_CBOR_BYTES, &item)) return TA_ERROR_INVALID;
        ta_status status = ta_table_restore(i ? &datamodel->payloads : &datamodel->sessions, item.bytes);
        if (status != TA_OK) return status;
    }
    /* Payloads first: a session's restore runs no code that takes one, but its rows are counted. */
    ta_cbor_reader sessions = reader;
    if (!ta_adapter_read_item(&reader, TA_CBOR_TEXT, &item)) return TA_ERROR_INVALID;
    ta_bytes rows;
    if (!ta_adapter_read_whole(&reader, &rows)) return TA_ERROR_INVALID;
    if (!ta_adapter_read_item(&reader, TA_CBOR_TEXT, &item) || !ta_adapter_read_item(&reader, TA_CBOR_ARRAY, &item)) return TA_ERROR_INVALID;
    for (uint32_t n = item.count; n; --n) {
        ta_status status = ta_adapter_restore_payload(datamodel, &reader);
        if (status != TA_OK) return status;
    }
    if (!ta_adapter_read_item(&sessions, TA_CBOR_TEXT, &item) || !ta_adapter_read_item(&sessions, TA_CBOR_ARRAY, &item)) return TA_ERROR_INVALID;
    for (uint32_t n = item.count; n; --n) {
        ta_status status = ta_adapter_restore_session(datamodel, &sessions);
        if (status != TA_OK) return status;
    }
    return TA_OK;
}

/* ---- the datamodel ----------------------------------------------------------------------------- */

static void ta_adapter_close(ta_tinyscript_datamodel *datamodel) {
    for (uint32_t slot = 0; slot < datamodel->sessions.capacity; ++slot) {
        ta_adapter_session **row = ta_table_at(&datamodel->sessions, slot);
        if (row && *row) ta_adapter_instance_close(*row);
    }
    for (uint32_t slot = 0; slot < datamodel->payloads.capacity; ++slot) {
        ta_adapter_payload **row = ta_table_at(&datamodel->payloads, slot);
        if (row && *row) ta_adapter_give_back(datamodel, *row, ta_adapter_payload_size(*row));
    }
    ta_table_free(&datamodel->sessions);
    ta_table_free(&datamodel->payloads);
    if (datamodel->executor) ta_tinyscript_engine_close(datamodel->executor);
    ta_adapter_give_back(datamodel, datamodel->executor_memory.data, datamodel->executor_memory.capacity);
    ta_adapter_give_back(datamodel, datamodel->charts, datamodel->chart_capacity * sizeof *datamodel->charts);
    ta_growable_arena_free(&datamodel->xml);
    ta_adapter_output_free(&datamodel->output);
    ta_adapter_output_free(&datamodel->text);
    ta_adapter_output_free(&datamodel->units);
    ta_adapter_output_free(&datamodel->error);
}

ta_status ta_tinyscript_datamodel_new(const ta_tinyscript_datamodel_config *config, ta_tinyscript_datamodel **out) {
    *out = NULL;
    if (!config || config->size < sizeof *config || !config->allocator.alloc || !config->allocator.free)
        return TA_ERROR_INVALID;
    ta_allocator allocator = config->allocator;
    ta_tinyscript_datamodel *datamodel = allocator.alloc(allocator.context, sizeof *datamodel, 8);
    if (!datamodel) return TA_ERROR_NO_MEMORY;
    uint8_t *bytes = (uint8_t *)datamodel;
    for (size_t i = 0; i < sizeof *datamodel; ++i) bytes[i] = 0;
    datamodel->allocator = allocator;
    const ta_allocator *own = &datamodel->allocator;
    datamodel->output.allocator = datamodel->text.allocator = datamodel->units.allocator = datamodel->error.allocator = own;
    ta_table_init(&datamodel->sessions, &(ta_table_config){sizeof(ta_table_config), sizeof(ta_adapter_session *), own});
    ta_table_init(&datamodel->payloads, &(ta_table_config){sizeof(ta_table_config), sizeof(ta_adapter_payload *), own});
    ta_growable_arena_init(&datamodel->xml, &(ta_growable_arena_config){sizeof(ta_growable_arena_config), 0, 0, own});
    datamodel->executor_memory = (ta_tinyscript_buffer){ta_adapter_alloc(datamodel, EXECUTOR_SPACE), EXECUTOR_SPACE, 0};
    ta_status status = TA_OK;
    if (!datamodel->executor_memory.data) status = TA_ERROR_NO_MEMORY;
    /* Realms' heaps, and the CBOR exchange's scratch, come from the environment's allocator. */
    else if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
                 .workspace = datamodel->executor_memory,
                 .allocator = {allocator.context, allocator.alloc, allocator.free},
                 .host_packet = {NULL, PACKET_SPACE, 0},
                 .host_scratch = {NULL, REALM_SPACE, 0}}, &datamodel->executor) != TA_TINYSCRIPT_OK)
        status = TA_ERROR_NO_MEMORY;
    if (status != TA_OK) {
        ta_adapter_close(datamodel);
        allocator.free(allocator.context, datamodel, sizeof *datamodel);
        return status;
    }
    *out = datamodel;
    return TA_OK;
}

void ta_tinyscript_datamodel_free(ta_tinyscript_datamodel *datamodel) {
    if (!datamodel) return;
    ta_allocator allocator = datamodel->allocator;
    ta_adapter_close(datamodel);
    allocator.free(allocator.context, datamodel, sizeof *datamodel);
}

ta_datamodel_binding ta_tinyscript_datamodel_binding(ta_tinyscript_datamodel *datamodel) {
    return (ta_datamodel_binding){&ta_adapter_vtable, datamodel};
}

ta_tinyscript_datamodel_observation *ta_tinyscript_datamodel_observe(ta_tinyscript_datamodel *datamodel) {
    return &datamodel->observation;
}

ta_string_view ta_tinyscript_datamodel_error(const ta_tinyscript_datamodel *datamodel) {
    return (ta_string_view){(const char *)datamodel->error.data, (uint32_t)datamodel->error.length};
}

ta_bytes ta_tinyscript_datamodel_payload_bytes(const ta_tinyscript_datamodel *datamodel, ta_payload payload) {
    const ta_adapter_payload *message = ta_adapter_payload_of(datamodel, payload);
    return message ? (ta_bytes){message->bytes, message->size} : (ta_bytes){0};
}

ta_tinyscript_session *ta_tinyscript_datamodel_session(const ta_tinyscript_datamodel *datamodel, uint64_t instance) {
    ta_adapter_session *const *row = ta_table_get(&datamodel->sessions, instance);
    return row && *row ? (*row)->realm : NULL;
}
