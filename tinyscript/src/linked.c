/* Code compiled at run time (d-linked-images): the tinyscript:compiler import's cache of linked
 * images, their instances beside a program and the sessions' links to them, the bridge frame that
 * switches the invocation's module, and the cold paths a program reaches them by. A program that
 * never compiles reaches none of this. */
#include "runtime.h"

/* A compilation's bridge: its main's i32 closure handle is boxed as a function on return. The bits
 * are a subnormal number, which no callee (the other bridges' second local) is. */
static const uint64_t TA_LINKED_BOX_FUNCTION = 1;
/* A direct eval's bridge: main's closure is given its caller's cells and called (ta_direct_eval_link). */
static const uint64_t TA_LINKED_BOX_DIRECT = 2;
/* evaluateScript's bridge: the program takes undefined, not the Script's completion value. */
static const uint64_t TA_LINKED_BOX_SCRIPT = 3;
/* A dynamic function constructed with a new target of its own (ta_dynamic_function): boxed as
 * TA_LINKED_BOX_FUNCTION, then given the new target's prototype, the new target lying below the
 * bridge's base; the bits above this are the constructor's native id. */
static const uint64_t TA_LINKED_BOX_CONSTRUCTED = 0x10000;
static const uint8_t TA_LINKED_HANDLE_RESULT = 0x7f; /* WASM i32. */
enum {
    /* The compile kind, the runtime's version, the program's frame width, the parameters' length. */
    TA_LINKED_KEY_HEADER = 7,
    TA_LINKED_KIND_FUNCTION = 1,
    TA_LINKED_KIND_ASYNC = 3, /* AsyncFunction(...): an async function. */
    TA_LINKED_KIND_GENERATOR = 4, /* GeneratorFunction(...): a generator function. */
    TA_LINKED_KIND_ASYNC_GENERATOR = 5, /* AsyncGeneratorFunction(...): an async generator function. */
    TA_LINKED_KIND_EVAL = 6, /* Indirect eval: strict global code, whose completion value main returns. */
    TA_LINKED_KIND_DIRECT_EVAL = 7, /* Direct eval: eval code main returns as a closure over its caller's names. */
    TA_LINKED_KIND_CREATED = 8, /* Function(...): an ordinary function as compile makes it, but this bound non-strict. */
    TA_LINKED_KIND_SCRIPT = 9, /* A Script, its source compiled as a script entry named main, which returns its completion value. */
    /* ShadowRealm's evaluate: a Script as TA_LINKED_KIND_SCRIPT, whose top-level let, const and class
     * are the evaluation's own (PerformShadowRealmEval), so its image is not a Script's. */
    TA_LINKED_KIND_EVALUATION = 10,
    /* ShadowRealm's importValue: a module's text compiled as an instance of the realm's own, whose
     * main runs its body and returns a record of its exports' values (ta_wrapped_function). */
    TA_LINKED_KIND_MODULE = 11,
    /* In compile_source's word: the caller takes a Script's completion value (a realm's evalScript,
     * ShadowRealm's evaluate); evaluateScript's takes undefined. */
    TA_LINKED_WORD_COMPLETION = 1024,
    /* In compile_source's word: a dynamic function's new target lies below the operands. */
    TA_LINKED_WORD_NEW_TARGET = 2048,
    TA_LINKED_KIND_DEBUG = 0x80, /* Beside a program that keeps its functions' source text (a debug image). */
    TA_LINKED_VERSION = 1,
    TA_LINKED_FIRST_LINKS = 8,
    TA_LINKED_PREPARE_SLACK = 64,
    TA_LINKED_CODE_SECTION = 10,
};
/* What a compile costs in fuel (d-linked-images), calibrated with Callgrind at about eleven machine
 * instructions a step. Before it starts: the base, which pays for the image every compile makes
 * (its generic entry and drivers, about 4 KiB of register code, about a million instructions), and
 * the scan of its key, about 50 instructions a byte. After it: the lowering of the code its source made, about 5,300 instructions
 * a byte of register code past the base's. A hit costs about seven instructions a key byte. */
static const uint64_t TA_LINKED_FUEL_BASE = 90000, TA_LINKED_FUEL_PER_BYTE = 8, TA_LINKED_FUEL_PER_CODE_BYTE = 500;
static const size_t TA_LINKED_BASE_CODE = 4096;
/* A compilation's first workspace, from the allocator for the call; the image gets a 32nd of the
 * workspace. A larger image, or a source above an eighth of it, outgrows it into one four times
 * larger, until the compile fits or the allocator refuses (d-no-arbitrary-limits). */
static const size_t TA_LINKED_WORKSPACE = (size_t)16 << 20;
/* What a library bundle's prepare may take before it is refused. */
static const size_t TA_LINKED_BUNDLE_WORKSPACE = (size_t)64 << 20;
static const char ta_linked_head[] = "export function main(){return function anonymous(";
/* Eval code: a function main calls with the global this, which the compiler knows as eval code
 * (ta_wrapped_function.eval) and makes return its completion value. */
static const char ta_eval_head[] = "export function main(){return function(){";
static const char ta_eval_tail[] = "\n}.call(globalThis);}";
/* Direct eval code: a closure main returns, made before main declares the caller's names (each a let,
 * or a const when it is read-only, holding its index in the records), so every read of one checks its
 * dead zone and every write of a const throws; ta_direct_eval_link then gives the closure the
 * caller's cells for them. */
static const char ta_direct_head[] = "export function main(){const $tinyscript$eval = function(){";
static const char ta_direct_middle[] = "\n};";
static const char ta_direct_tail[] = "return $tinyscript$eval;}";
/* Direct eval code whose caller is in a class body: the closure is made inside a class of its own
 * that declares the caller's private names (the records' 'p' lines, each "#name;" between the
 * head and the open), so the code may name them; ta_direct_eval_link gives each of that class's
 * private names the caller's cell of the same spelling. */
static const char ta_direct_class_head[] = "export function main(){let $tinyscript$eval;(class{";
static const char ta_direct_class_open[] = "[($tinyscript$eval = function(){";
static const char ta_direct_class_middle[] = "\n}, 0)](){}});";
/* The heads of the other kinds CreateDynamicFunction makes (20.2.1.1.1), by TA_LINKED_KIND_ minus the
 * async kind's: the same prefix, then the kind's keywords. */
static const char *const ta_linked_kind_heads[] = {
    "export function main(){return async function anonymous(",
    "export function main(){return function* anonymous(",
    "export function main(){return async function* anonymous(",
};
static const char ta_linked_middle[] = "\n) {\n";
static const char ta_linked_tail[] = "\n};}";
static const char ta_template_decl[] = "const $tinyscript$templates=[];";

static bool ta_has_backtick(ta_bytes units)
{
    for (size_t i = 0; i + 1 < units.length; i += 2)
        if (units.data[i] == '`' && units.data[i + 1] == 0) return true;
    return false;
}

static size_t ta_linked_copy_head(uint8_t *dst, ta_bytes head, bool templates)
{
    enum { OPEN = sizeof "export function main(){" - 1, DECL = sizeof ta_template_decl - 1 };
    if (!templates) {
        ta_copy(dst, head.data, head.length);
        return head.length;
    }
    ta_copy(dst, head.data, OPEN);
    ta_copy(dst + OPEN, ta_template_decl, DECL);
    ta_copy(dst + OPEN + DECL, head.data + OPEN, head.length - OPEN);
    return head.length + DECL;
}
/* The head's text before "function anonymous(": what CreateDynamicFunction's source text (20.2.1.1.1)
 * does not have, so a position on its first line is moved back by its length. */
static const uint32_t TA_LINKED_FUNCTION_START = sizeof "export function main(){return " - 1;

/* A linked image beside one program: the program's session state and the image's code. */
struct ta_linked_instance {
    ta_tinyscript_module module; /* First: a running instance is the invocation's module. */
    ta_linked_instance *next;
    ta_linked_entry *entry;
    const ta_tinyscript_module *program;
    uint32_t links;
    uint16_t guest_realm; /* The guest realm its code runs in (p4-realms): its calls switch to it. */
    uint32_t session_links; /* During a collection: how many of the running session's links name it. */
    bool seen; /* Found by the running session's last collection. */
};

/* One compiled source: its block holds this header, the key, the image and the prepared module. */
struct ta_linked_entry {
    ta_linked_entry *next;
    size_t bytes;
    ta_bytes key;
    ta_bytes image; /* The linked image the module was prepared from, which an offload bundles. */
    const ta_tinyscript_module *module;
    const ta_prepared_function *main;
    ta_linked_instance *instances; /* None: no session holds it, and it may be evicted. */
    uint32_t literal_base;
    uint32_t first_line_shift; /* The wrapper's text before the source on its first line (positions). */
    uint32_t serial; /* Its number in the order entries are made (ta_linked_cache.kept). */
};

static void *ta_linked_allocate(ta_tinyscript_executor *state, size_t bytes)
{
    return state->allocator.allocate(state->allocator.context, bytes, 8);
}

/* The executor's cache, made at its first compile: programs that never compile pay nothing. */
static ta_linked_cache *ta_linked_open(ta_tinyscript_executor *executor)
{
    if (executor->linked) return executor->linked;
    ta_linked_cache *cache = ta_linked_allocate(executor, sizeof *cache);
    if (!cache) return NULL;
    ta_zero(cache, sizeof *cache);
    cache->next_base = TA_LINKED_BASE;
    executor->linked = cache;
    return cache;
}


static void ta_linked_release(ta_tinyscript_executor *state, void *block, size_t bytes)
{
    state->allocator.release(state->allocator.context, block, bytes);
}

/* Whether a compile's LIMIT is memory that ran out, which a larger workspace meets: its message names
 * a workspace or the image's output buffer, or it has none. The CLI grows its compile by the same rule. */
static bool ta_linked_outgrown(const char *message)
{
    if (message == NULL) return true;
    static const char *const grown[] = {"workspace", "output buffer"};
    ta_bytes text = ta_text(message);
    for (uint32_t kind = 0; kind < sizeof grown / sizeof grown[0]; ++kind) {
        ta_bytes name = ta_text(grown[kind]);
        for (size_t at = 0; at + name.length <= text.length; ++at)
            if (ta_equal((ta_bytes){text.data + at, name.length}, name)) return true;
    }
    return false;
}

/* The instance a linked closure runs in: its last two cells hold the pointer. */
static ta_linked_instance *ta_linked_closure_instance(const ta_closure *closure)
{
    if (!(closure->function & TA_LINKED_FLAG) || closure->capacity < 2) return NULL;
    uint64_t bits = closure->cells[closure->capacity - 2] | (uint64_t)closure->cells[closure->capacity - 1] << 32;
    return (ta_linked_instance *)(uintptr_t)bits;
}

static ta_linked_instance *ta_linked_closure(const ta_tinyscript_executor *state, ta_binary64 value, uint32_t *slot)
{
    if (ta_tag_kind(value.bits) != TA_FUNCTION) return NULL;
    const ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(value));
    ta_linked_instance *instance = closure ? ta_linked_closure_instance(closure) : NULL;
    if (instance && slot) *slot = closure->function & ~TA_LINKED_FLAG;
    return instance;
}

/* The constructor of a dynamic function's kind, ta_dynamic_kind's inverse. */
static uint32_t ta_dynamic_native(uint32_t kind)
{
    return kind == TA_LINKED_KIND_ASYNC ? TA_NATIVE_ASYNC_FUNCTION : kind == TA_LINKED_KIND_GENERATOR ? TA_NATIVE_GENERATOR_FUNCTION :
        kind == TA_LINKED_KIND_ASYNC_GENERATOR ? TA_NATIVE_ASYNC_GENERATOR_FUNCTION : TA_NATIVE_GLOBAL_FUNCTION;
}

/* The bridge frame's function, the same for every executor (as ta_driver_function): it restores the
 * module in its local 0 on return (instruction 2) or rethrows there (3, its catch-all's target). */
enum { TA_BRIDGE_RETURNED = 2, TA_BRIDGE_THREW = 3, TA_BRIDGE_CODE = 4, TA_BRIDGE_SLOTS = 2 };
static const ta_type ta_bridge_type = {.count = 0, .result = TA_DYNAMIC};
static const ta_instruction ta_bridge_code[TA_BRIDGE_CODE] = {
    {.opcode = TA_OP_TRY_TABLE, .block_end = TA_BRIDGE_THREW},
    {.opcode = TA_OP_UNREACHABLE}, {.opcode = TA_OP_UNREACHABLE}, {.opcode = TA_OP_UNREACHABLE},
};
static const ta_handler ta_bridge_handler = {.opening = 0, .tag = UINT32_MAX, .target = TA_BRIDGE_THREW, .base = 0};
static const uint8_t ta_bridge_locals[TA_BRIDGE_SLOTS] = {TA_I64, TA_I64};
const ta_prepared_function ta_bridge_function = {
    .type = &ta_bridge_type,
    .handlers = (ta_handler *)(uintptr_t)&ta_bridge_handler,
    .handler_count = 1,
    .instructions = (ta_instruction *)(uintptr_t)ta_bridge_code,
    .count = TA_BRIDGE_CODE,
    .local_count = TA_BRIDGE_SLOTS,
    .root_count = TA_BRIDGE_SLOTS,
    .frame_width = TA_BRIDGE_SLOTS,
    .local_types = (uint8_t *)(uintptr_t)ta_bridge_locals,
};

/* A bridge frame under the frame a call is about to start: it keeps the module to go back to. */
static ta_frame *ta_push_bridge(ta_tinyscript_executor *state, uint32_t base, ta_binary64 callee)
{
    ta_frame *frame = ta_push_frame(state, TA_BRIDGE_SLOTS);
    if (frame == NULL) return NULL;
    frame->function = &ta_bridge_function;
    frame->position = 2;
    frame->generator = 0;
    frame->value_base = base;
    frame->truth_result = false;
    frame->return_mode = TA_RETURN_PLAIN;
    frame->locals[0].bits = (uint64_t)(uintptr_t)state->session.module;
    frame->locals[1] = callee;
    frame->guest_realm = state->session.guest_realm;
    return frame;
}

static bool ta_compile_source(ta_tinyscript_executor *state, bool resumed);

/* The UTF-16 unit at of a string's units (the records, a source). */
static uint16_t ta_record_unit(ta_bytes records, size_t at)
{
    return (uint16_t)(records.data[2 * at] | records.data[2 * at + 1] << 8);
}

/* A direct eval's main has returned its closure (ta_direct_head): the stack holds, below where its
 * result goes, the call's environment closure, its this and its records. Each cell the closure holds
 * is one of main's declarations, whose value is its index in the records: it becomes the caller's
 * cell of that name, the environment's in the records' order; a name the call cannot reach ('u')
 * refuses. Then the closure is called with the caller's this, its result the call's. */
typedef struct { ta_binary64 closure; uint32_t base; bool truth_result; } ta_direct_link;

/* The records' line of a private name ('p') spelled as name (UTF-16 units), whose cell the code's own
 * class around it took (ta_direct_class_head); UINT32_MAX when none. */
static uint32_t ta_direct_private_line(ta_bytes records, ta_bytes name)
{
    size_t count = records.length / 2;
    uint32_t line = 0;
    for (size_t at = 0; at < count; ++line) {
        size_t end = at;
        while (end < count && (records.data[2 * end] | records.data[2 * end + 1] << 8) != '\n') ++end;
        if ((records.data[2 * at] | records.data[2 * at + 1] << 8) == 'p' && 2 * (end - at - 1) == name.length &&
            ta_equal((ta_bytes){records.data + 2 * (at + 1), name.length}, name)) return line;
        at = end + 1;
    }
    return UINT32_MAX;
}

static bool ta_direct_eval_link(ta_tinyscript_executor *state, const ta_direct_link *link)
{
    uint32_t base = link->base - 3;
    ta_binary64 environment = state->hot.values[base], receiver = state->hot.values[base + 1], records = state->hot.values[base + 2];
    ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(link->closure));
    const ta_closure *cells = ta_closure_at(state, ta_unpack_scalar(environment));
    ta_string_view text;
    if (!closure || !cells || !ta_string_view_at(state, ta_unpack_scalar(records), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t k = 0; k < closure->count; ++k) {
        const ta_object *cell = ta_cell_at(state, closure->cells[k]);
        ta_binary64 index = cell ? (ta_binary64){.bits = cell->value.cell} : (ta_binary64){0};
        if (cell && ta_tag_kind(index.bits) == TA_ARRAY) continue; /* $tinyscript$templates stays main()'s own cache. */
        /* $tinyscript$eval, which eval code holding a direct eval of its own captures with every name. */
        if (cell && index.bits == link->closure.bits) continue;
        /* A private name of the code's own class: the caller's of the same spelling. */
        const ta_symbol *private_name = cell ? ta_private_symbol(state, index) : NULL;
        if (private_name) {
            ta_string_view spelling;
            if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = private_name->description}), &spelling))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            uint32_t line = ta_direct_private_line(text.units, spelling.units);
            if (line == UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            index = (ta_binary64){.number = line};
        }
        if (!cell || ta_tag_kind(index.bits) != TA_NUMBER) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        /* The records' line of the index, and how many cells come before it. */
        uint32_t wanted = (uint32_t)index.number, line = 0, cell_index = 0;
        size_t count = text.units.length / 2;
        uint16_t kind = 0;
        for (size_t at = 0; at < count; ++at) {
            uint16_t unit = (uint16_t)(text.units.data[2 * at] | text.units.data[2 * at + 1] << 8);
            bool first = at == 0 || (text.units.data[2 * at - 2] | text.units.data[2 * at - 1] << 8) == '\n';
            if (!first) continue;
            if (line == wanted) { kind = unit; break; }
            if (unit == 'l' || unit == 'c' || unit == 'f' || unit == 'p') ++cell_index;
            ++line;
        }
        if (kind == 'u')
            return ta_unsupported(state, "a direct eval reading a binding of a module, which its code cannot reach yet");
        if ((kind != 'l' && kind != 'c' && kind != 'f' && kind != 'p') || cell_index + 2 >= cells->count)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        closure->cells[k] = cells->cells[cell_index + 2];
    }
    state->hot.value_count = base;
    if (!ta_push_slot(state, receiver) || !ta_push_slot(state, link->closure)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_linked_call(state, &(ta_linked_site){base, base, 0, false, link->truth_result});
}

/* Eval code that takes no compile (PerformEval, 19.2.1.1): a source of white space and comments
 * alone, whose completion is undefined, or one regular expression literal between them, optionally
 * with a semicolon, whose completion is RegExpCreate of its body and flags (13.2.7.3), which throws
 * the SyntaxError the literal's early errors would. A program of such a shape compiles to an image
 * that dwarfs its own work, and a program that builds sources in a loop runs thousands of them. Any
 * other source, or one the scan is not sure of (an HTML-like comment, a line terminator or a slash
 * in the literal's class, a flag that is no ASCII letter), goes to ta_compile_source. */
typedef struct {
    ta_binary64 source;
    bool truth_result;
    bool done; /* Set when the result, or the exception, is the call's. */
} ta_eval_shortcut;

static bool ta_eval_space(uint16_t unit)
{
    return unit == 0x09 || unit == 0x0b || unit == 0x0c || unit == 0x20 || unit == 0xa0 || unit == 0xfeff ||
        unit == 0x1680 || (unit >= 0x2000 && unit <= 0x200a) || unit == 0x202f || unit == 0x205f || unit == 0x3000 ||
        unit == 0x0a || unit == 0x0d || unit == 0x2028 || unit == 0x2029;
}

/* The index past white space and comments from at; SIZE_MAX when the source ends in an unclosed
 * comment, which the compiler reports. */
static size_t ta_eval_skip(ta_bytes units, size_t at)
{
    size_t count = units.length / 2;
    while (at < count) {
        uint16_t unit = ta_record_unit(units, at);
        if (ta_eval_space(unit)) { ++at; continue; }
        if (unit != '/' || at + 1 >= count) return at;
        uint16_t next = ta_record_unit(units, at + 1);
        if (next == '/') {
            for (at += 2; at < count; ++at) {
                uint16_t inside = ta_record_unit(units, at);
                if (inside == 0x0a || inside == 0x0d || inside == 0x2028 || inside == 0x2029) break;
            }
        } else if (next == '*') {
            size_t end = at + 2;
            while (end + 1 < count && !(ta_record_unit(units, end) == '*' && ta_record_unit(units, end + 1) == '/')) ++end;
            if (end + 1 >= count) return SIZE_MAX;
            at = end + 2;
        } else return at;
    }
    return at;
}

static bool ta_eval_shortcut_run(ta_tinyscript_executor *state, ta_eval_shortcut *shortcut)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(shortcut->source), &view)) return true;
    ta_bytes units = view.units;
    size_t count = units.length / 2, at = ta_eval_skip(units, 0);
    if (at == SIZE_MAX) return true;
    if (at == count) {
        shortcut->done = true;
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && (!shortcut->truth_result || ta_boolean_result(state));
    }
    if (ta_record_unit(units, at) != '/') return true;
    /* RegularExpressionBody (12.9.5): its first character is not *, which ta_eval_skip took as a comment. */
    size_t body = at + 1, end = body;
    bool in_class = false;
    for (;; ++end) {
        if (end >= count) return true;
        uint16_t unit = ta_record_unit(units, end);
        if (unit == 0x0a || unit == 0x0d || unit == 0x2028 || unit == 0x2029) return true;
        if (unit == '\\') {
            if (end + 1 >= count) return true;
            uint16_t escaped = ta_record_unit(units, end + 1);
            if (escaped == 0x0a || escaped == 0x0d || escaped == 0x2028 || escaped == 0x2029) return true;
            ++end;
        } else if (unit == '[') in_class = true;
        else if (unit == ']') in_class = false;
        else if (unit == '/') {
            if (in_class) return true; /* Its source would be escaped by the constructor, not by the literal. */
            break;
        }
    }
    size_t flags = end + 1, flags_end = flags;
    while (flags_end < count) {
        uint16_t unit = ta_record_unit(units, flags_end);
        if ((unit | 0x20) >= 'a' && (unit | 0x20) <= 'z') { ++flags_end; continue; }
        if ((unit >= '0' && unit <= '9') || unit == '_' || unit == '$' || unit == '\\' || unit >= 0x80) return true;
        break;
    }
    size_t rest = ta_eval_skip(units, flags_end);
    if (rest != SIZE_MAX && rest < count && ta_record_unit(units, rest) == ';') rest = ta_eval_skip(units, rest + 1);
    if (rest != count || end == body) return true;
    /* The literal's text is held only by the source, whose units the strings below copy. */
    double input = ta_unpack_scalar(shortcut->source);
    shortcut->done = true;
    if (!ta_regexp_substring(state, &(ta_regexp_range){input, (uint32_t)body, (uint32_t)end}) ||
        !ta_regexp_substring(state, &(ta_regexp_range){input, (uint32_t)flags, (uint32_t)flags_end}) ||
        !ta_regexp_create(state, *ta_peek(state, 1), *ta_peek(state, 0)))
        return false;
    ta_binary64 made = ta_pop_slot(state);
    ta_drop(state, 2);
    return ta_push_slot(state, made) && (!shortcut->truth_result || ta_boolean_result(state));
}

/* A direct eval (19.2.1.1, strict): its source compiled as eval code whose free names include the
 * caller's (the records), linked to the caller's cells when main returns (ta_direct_eval_link). A
 * source that is no string is the result as it is. */
bool ta_direct_eval(ta_tinyscript_executor *state, const ta_direct_call *call)
{
    /* The one argument, the environment: its first cells the records and the source. */
    ta_binary64 environment = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    const ta_closure *carried = ta_tag_kind(environment.bits) == TA_FUNCTION ? ta_closure_at(state, ta_unpack_scalar(environment)) : NULL;
    const ta_object *records_cell = carried && carried->count >= 2 ? ta_cell_at(state, carried->cells[0]) : NULL;
    const ta_object *source_cell = carried && carried->count >= 2 ? ta_cell_at(state, carried->cells[1]) : NULL;
    if (!records_cell || !source_cell) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 records = {.bits = records_cell->value.cell}, source = {.bits = source_cell->value.cell};
    state->hot.value_count = call->base;
    if (ta_tag_kind(source.bits) != TA_STRING)
        return ta_push_slot(state, source) && (!call->truth_result || ta_boolean_result(state));
    if (ta_tag_kind(records.bits) != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_eval_shortcut shortcut = {.source = source, .truth_result = call->truth_result};
    /* With compiler.allow, every string compiles, so the host is asked about every eval (19.2.1.1). */
    bool shortcut_ran = !(state->vet_compile && state->compile_cache_bytes) && ta_eval_shortcut_run(state, &shortcut);
    if (shortcut.done) return shortcut_ran;
    if (!ta_push_slot(state, environment) || !ta_push_slot(state, call->receiver) || !ta_push_slot(state, records) ||
        !ta_push_slot(state, records) || !ta_push(state, TA_LINKED_KIND_DIRECT_EVAL + (call->truth_result ? 256u : 0u)) ||
        !ta_push_slot(state, source))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

const ta_tinyscript_module *ta_linked_closure_module(const ta_tinyscript_executor *state, ta_binary64 closure, uint32_t *realm)
{
    const ta_linked_instance *instance = ta_linked_closure(state, closure, NULL);
    if (instance) *realm = instance->guest_realm;
    return instance ? &instance->module : NULL;
}

bool ta_linked_bridge(ta_tinyscript_executor *state, uint32_t base, bool truth_result)
{
    ta_frame *bridge = ta_push_bridge(state, base, ta_pack_value(TA_VOID, 0));
    if (!bridge) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    bridge->truth_result = truth_result;
    return true;
}

bool ta_unreachable(ta_tinyscript_executor *state, const ta_instruction *op)
{
    if (ta_driver_code_at(op)) return ta_driver_resume(state, op);
    if (op != &ta_bridge_code[TA_BRIDGE_RETURNED] && op != &ta_bridge_code[TA_BRIDGE_THREW]) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_frame *frame = ta_frame_top(state);
    state->session.module = (const ta_tinyscript_module *)(uintptr_t)frame->locals[0].bits;
    if (__builtin_expect(frame->guest_realm != state->session.guest_realm, 0) && !ta_guest_realm_switch(state, frame->guest_realm)) return false;
    uint32_t base = frame->value_base;
    bool truth_result = frame->truth_result;
    uint8_t mode = frame->return_mode; /* A listing intrinsic's (TA_RETURN_HANDLE) or an own test's (TA_RETURN_OWNED ...). */
    ta_pop_frame(state);
    if (op == &ta_bridge_code[TA_BRIDGE_THREW]) {
        state->hot.value_count = base;
        return ta_throw_value(state, (ta_binary64){.bits = state->thrown.bits});
    }
    ta_binary64 value = frame->locals[1].bits == TA_LINKED_BOX_SCRIPT ? ta_pack_value(TA_VOID, 0) :
        state->hot.values[state->hot.value_count - 1];
    /* Its main returns the closure as a handle, or boxed when the eval code holds a direct eval of its own. */
    if (frame->locals[1].bits == TA_LINKED_BOX_DIRECT)
        return ta_direct_eval_link(state, &(ta_direct_link){ta_tag_kind(value.bits) == TA_FUNCTION ? value : ta_pack_value(TA_FUNCTION, value.number),
            base, truth_result});
    /* A compilation's main returns its function as a closure handle; the program takes a value. */
    if (frame->locals[1].bits == TA_LINKED_BOX_FUNCTION) value = ta_pack_value(TA_FUNCTION, value.number);
    if (frame->locals[1].bits >= TA_LINKED_BOX_CONSTRUCTED && frame->locals[1].bits < 2 * TA_LINKED_BOX_CONSTRUCTED) {
        /* CreateDynamicFunction's GetPrototypeFromConstructor, after the parse: the new target's
         * prototype, or the constructor's in the new target's realm. */
        value = ta_pack_value(TA_FUNCTION, value.number);
        uint32_t native = (uint32_t)(frame->locals[1].bits - TA_LINKED_BOX_CONSTRUCTED);
        ta_binary64 new_target = state->hot.values[--base], prototype;
        bool untrapped = true;
        if (ta_proxy_object(state, new_target) && !ta_proxy_untrapped_get(state, new_target, &untrapped)) return false;
        if (!untrapped) { /* Its get trap runs in bytecode (builtins/proxy.ts). */
            uint32_t caller;
            if (!ta_enter_function_realm(state, new_target, &caller)) return false;
            bool read = ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, native), &prototype);
            if (!ta_leave_function_realm(state, caller) || !read) return false;
            state->hot.value_count = base;
            return ta_dynamic_prototype_start(state, &(ta_dynamic_prototype){value, new_target, prototype, truth_result, mode});
        }
        if (!ta_prototype_from_constructor(state, &(ta_prototype_source){new_target, native}, &prototype) ||
            !ta_change_parent(state, value, prototype)) return false;
    }
    state->hot.value_count = base;
    if (mode > TA_RETURN_SAVED) return ta_trap_return(state, mode, value); /* A listing's handle, an own test's answer. */
    if (!ta_push_slot(state, value)) return false;
    return !truth_result || ta_boolean_result(state);
}

bool ta_linked_call(ta_tinyscript_executor *state, const ta_linked_site *site)
{
    ta_binary64 *window = state->hot.values + site->frame;
    /* A construct's window holds new.target where a call's holds its receiver, which lies below at
     * base, made by ta_construct_receiver (as a program closure's, ta_call_native). */
    ta_binary64 callee = window[1], receiver = site->construct ? state->hot.values[site->base] : window[0];
    ta_binary64 new_target = site->construct ? window[0] : ta_pack_value(TA_VOID, 0);
    uint32_t slot;
    ta_linked_instance *instance = ta_linked_closure(state, callee, &slot);
    /* A built-in's closure runs in the built-ins' module, in the realm that made it. */
    ta_builtins_closure_info builtin = {0};
    if (!instance && !ta_builtins_closure(state, callee, &builtin)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_tinyscript_module *code = instance ? instance->entry->module : &ta_builtins_module;
    if (!instance) slot = builtin.slot;
    const ta_prepared_function *fn = &code->functions[code->tables[0].slots[slot] - 1];
    /* Compiled at least as wide as its program, it takes every argument of the program's calls; past
     * its width, the window holds the rest after it (ta_call_native), as for a program function. */
    uint32_t width = fn->type->count - 4u, count = site->count;
    uint32_t base = site->base;
    /* More than it takes: a function that reads only its formals gets those. */
    if (count > width && fn->argument_reach && fn->argument_reach - 1u <= width) count = fn->argument_reach - 1u;
    /* One that reads its arguments or a rest parameter takes the rest in its prologue (d-call-overflow). */
    if (count > width && !fn->argument_reach) {
        if (!ta_array_from_arguments(state, (ta_native_arguments){window + 2 + width, count - width}, false)) return false;
        state->session.call_overflow = (uint32_t)ta_pop_slot(state).bits; /* Nothing runs before its prologue takes it. */
    } else if (count > width) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (base + width + 4u > TA_VALUE_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* The window becomes the callee's generic entry's: each value moves down or stays. */
    ta_binary64 *values = state->hot.values;
    values[base] = receiver;
    for (uint32_t i = 0; i < width; ++i) values[base + 1 + i] = i < count ? window[2 + i] : ta_pack_value(TA_VOID, 0);
    values[base + 1 + width] = callee;
    values[base + 2 + width] = new_target;
    values[base + 3 + width] = (ta_binary64){.number = count};
    state->hot.value_count = base + width + 4u;
    ta_frame *bridge = ta_push_bridge(state, base, callee);
    if (!bridge) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    bridge->truth_result = site->truth_result;
    if (instance && state->external_linked_call) {
        state->session.module = &instance->module;
        if (instance->guest_realm != state->session.guest_realm && !ta_guest_realm_switch(state, instance->guest_realm)) return false;
        return state->external_linked_call(state, (uint32_t)(fn - code->functions));
    }
    if (!ta_start_frame(state, fn)) {
        ta_pop_frame(state);
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    state->session.module = instance ? &instance->module : code;
    uint32_t realm = instance ? instance->guest_realm : builtin.realm;
    return realm == state->session.guest_realm || ta_guest_realm_switch(state, realm);
}

bool ta_linked_function(const ta_tinyscript_executor *state, ta_binary64 value, ta_guest_function *info)
{
    uint32_t slot;
    const ta_linked_instance *instance = ta_linked_closure(state, value, &slot);
    if (!instance) return false;
    if (!info) return true;
    const ta_linked_entry *entry = instance->entry;
    const ta_tinyscript_module *code = entry->module;
    const ta_prepared_function *fn = &code->functions[code->tables[0].slots[slot] - 1];
    /* Its name is a literal of its image: a reference in the image's range. */
    *info = (ta_guest_function){fn->callable_kind, fn->source_arity, entry->literal_base + fn->name_offset,
        code->source_text ? code->source_text[slot] : (ta_bytes){0}, fn->argument_reach};
    return true;
}

/* GetFunctionRealm (ECMA-262 7.3.24): a realm's built-in's realm, a bound function's or a Proxy's
 * target's, a function compiled at run time its instance's, the program's own 0, and a shared native
 * the running realm's. */
uint32_t ta_function_realm(const ta_tinyscript_executor *state, ta_binary64 function)
{
    for (unsigned depth = 0; depth < TA_FRAME_INLINE; ++depth) {
        const ta_bound_function *bound = ta_bound_at(state, function);
        const ta_object *proxy = bound ? NULL : ta_proxy_object(state, function);
        if (bound && ta_realm_native(bound)) return ta_realm_native(bound);
        if (bound && bound->target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_WRAPPED_FUNCTION_CALL).bits)
            return ta_wrapped_function_realm(state, bound->receiver); /* A WrappedFunction's [[Realm]], not its target's. */
        if (bound || (proxy && ta_object_type(ta_tag_kind(proxy->value.proxy.target.bits)))) {
            function = bound ? bound->target : proxy->value.proxy.target;
            continue;
        }
        uint32_t slot;
        const ta_linked_instance *instance = ta_linked_closure(state, function, &slot);
        if (instance) return instance->guest_realm;
        ta_builtins_closure_info builtin;
        if (ta_builtins_closure(state, function, &builtin)) return builtin.realm; /* The realm that made it. */
        return proxy ? state->session.guest_realm : 0;
    }
    return state->session.guest_realm;
}

bool ta_linked_position(const ta_tinyscript_executor *state, const ta_prepared_function *function, ta_throw_position *position)
{
    for (const ta_linked_entry *entry = state->linked ? state->linked->entries : NULL; entry; entry = entry->next) {
        const ta_tinyscript_module *code = entry->module;
        if (function < code->functions || function >= code->functions + code->function_count) continue;
        position->function = (uint32_t)(function - code->functions);
        ta_bytes records = function->bc ? code->bc_position_records : code->position_records;
        if (!records.length || !ta_find_position(records, position)) return false;
        if (position->line == 1 && position->column > entry->first_line_shift) position->column -= entry->first_line_shift;
        return true;
    }
    return false;
}

bool ta_linked_slot(ta_tinyscript_executor *state, uint32_t intrinsic, ta_binary64 value)
{
    (void)intrinsic;
    /* As a bound function's: the native forwarding slot, which reaches ta_linked_call. */
    if (ta_linked_closure(state, value, NULL)) return ta_push(state, 1);
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

bool ta_linked_data(const ta_tinyscript_executor *state, uint32_t reference, ta_bytes *data)
{
    if (!ta_linked_literal_ref((double)reference)) return false;
    for (const ta_linked_entry *entry = state->linked ? state->linked->entries : NULL; entry; entry = entry->next) {
        uint32_t offset = reference - entry->literal_base;
        if (reference >= entry->literal_base && offset < entry->module->data.length) {
            *data = (ta_bytes){entry->module->data.data + offset, entry->module->data.length - offset};
            return true;
        }
    }
    return false;
}

bool ta_linked_literal(const ta_tinyscript_executor *state, uint32_t reference, ta_bytes *units)
{
    ta_bytes data;
    return ta_linked_data(state, reference, &data) && ta_literal_utf16_at(data, 0, units);
}

/* linked_function: closure_new in a linked image. The closure's last two cells hold the instance;
 * its count stays below its capacity, so no program slot names it (ta_function_target). */
static bool ta_linked_closure_new(ta_tinyscript_executor *state)
{
    uint32_t count = (uint32_t)(int32_t)ta_pop(state);
    double slot = ta_pop(state);
    if (state->session.module == &ta_builtins_module) { /* A built-in's closure (builtins.c). */
        const ta_funcref_table *table = &ta_builtins_module.tables[0];
        if (!(slot >= (double)TA_FIRST_GUEST_SLOT && slot < table->length) || table->slots[(uint32_t)slot] <= ta_builtins_module.import_count)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_builtins_closure_new(state, &(ta_builtins_closure_spec){(uint32_t)slot, count});
    }
    if (!state->session.module->linked) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_linked_instance *instance = (ta_linked_instance *)(uintptr_t)state->session.module;
    const ta_funcref_table *table = &instance->entry->module->tables[0];
    if (!(slot >= (double)TA_FIRST_GUEST_SLOT && slot < table->length) || count > TA_MAX_LOCALS ||
        table->slots[(uint32_t)slot] <= instance->entry->module->import_count)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_closure *closure = ta_allocate(ta_heap_arena(state), sizeof *closure + (count + 2) * sizeof(uint32_t), _Alignof(ta_closure));
    if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *closure = (ta_closure){.function = (uint32_t)slot | TA_LINKED_FLAG, .capacity = count + 2};
    uint64_t bits = (uint64_t)(uintptr_t)instance;
    closure->cells[count] = (uint32_t)bits;
    closure->cells[count + 1] = (uint32_t)(bits >> 32);
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CLOSURE, .value.closure = closure});
}

/* linked_call_frame: a linked image's call of a callee it does not know. Under a bridge back to the
 * image, the program's module runs the call as its own frame imports would, its window first made
 * the program's width. */
static bool ta_linked_call_out(ta_tinyscript_executor *state)
{
    const ta_prepared_function *import = &state->session.module->functions[state->session.linked_import];
    uint32_t original = import->name_offset;
    bool counted = original != TA_INTRINSIC_CALL_NATIVE && original != TA_INTRINSIC_CALL_NATIVE_PAIR;
    bool has_receiver = original == TA_INTRINSIC_CONSTRUCT_BOUND_FRAME;
    bool construct = has_receiver || original == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME;
    uint32_t width = !counted ? (original == TA_INTRINSIC_CALL_NATIVE_PAIR ? 2u : 1u) : import->type->count - (has_receiver ? 4u : 3u);
    const ta_tinyscript_module *program = state->session.program;
    uint32_t base = state->hot.value_count - (counted ? 1u : 0u) - width - 2u - (has_receiver ? 1u : 0u);
    /* A narrower window is widened to the program's; a wider one stays, its count whole (a program
     * function takes no more than its width, ta_call_native). */
    if (counted && program->dispatch && program->functions[program->dispatch - 1].type->count - 3u > width) {
        uint32_t wanted = program->functions[program->dispatch - 1].type->count - 3u;
        uint32_t frame = base + (has_receiver ? 1u : 0u);
        if (frame + wanted + 3u > TA_VALUE_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        double count = state->hot.values[state->hot.value_count - 1].number;
        for (uint32_t i = width; i < wanted; ++i) state->hot.values[frame + 2 + i] = ta_pack_value(TA_VOID, 0);
        state->hot.values[frame + 2 + wanted] = (ta_binary64){.number = count};
        state->hot.value_count = frame + 3 + wanted;
        width = wanted;
    }
    if (!ta_push_bridge(state, base, ta_pack_value(TA_VOID, 0))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->session.module = program;
    return ta_call_native(state, (ta_native_frame){width, counted, construct, has_receiver, false, counted});
}

/* The image a compilation makes, refused when it needs what a linked image cannot have. */
static bool ta_linked_supported(const ta_tinyscript_module *module)
{
    /* An engine owns its globals and bodies; the interpreter's image restrictions do not apply. */
    if (module->engine_image) return true;
    /* A generator runs on its frame, which a resume brings back with its image's module; an async
     * function or generator runs on the image's own promise drivers. */
    if (module->global_count || module->regexp_count || module->namespace_count || module->layout_count ||
        module->start_function) return false;
    for (uint32_t i = 0; i < module->import_count; ++i) {
        unsigned intrinsic = module->imports[i];
        if (intrinsic == TA_INTRINSIC_YIELD_NUMBER || intrinsic == TA_INTRINSIC_YIELD_GUARDED ||
            intrinsic == TA_INTRINSIC_YIELD_VALUE || intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE ||
            intrinsic == TA_INTRINSIC_REGEXP_NEW ||
            intrinsic == TA_INTRINSIC_SHAPE_LITERAL || intrinsic == TA_INTRINSIC_HOST_REQUEST ||
            intrinsic == TA_INTRINSIC_HOST_REQUEST_ASYNC || intrinsic == TA_INTRINSIC_HOST_NOTIFY ||
            intrinsic == TA_INTRINSIC_GENERATOR_COMPLETE || intrinsic == TA_INTRINSIC_COMPILE_SOURCE) return false;
    }
    return true;
}

void ta_link_imports(ta_tinyscript_module *module)
{
    module->plain_native_dispatch = false;
    for (uint32_t i = 0; i < module->import_count; ++i) {
        unsigned intrinsic = module->imports[i];
        if (intrinsic == TA_INTRINSIC_CLOSURE_NEW) module->imports[i] = TA_INTRINSIC_LINKED_FUNCTION;
        if (intrinsic == TA_INTRINSIC_CALL_NATIVE_FRAME || intrinsic == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME ||
            intrinsic == TA_INTRINSIC_CONSTRUCT_BOUND_FRAME || intrinsic == TA_INTRINSIC_CALL_NATIVE ||
            intrinsic == TA_INTRINSIC_CALL_NATIVE_PAIR) {
            module->imports[i] = TA_INTRINSIC_LINKED_CALL_FRAME;
            ta_preparing_functions(module)[i].name_offset = intrinsic;
        }
    }
}

/* Room for one more entry's literal range. */
static bool ta_linked_reserve_range(ta_tinyscript_executor *state)
{
    ta_linked_cache *cache = state->linked;
    if (cache->range_count < cache->range_capacity) return true;
    uint32_t capacity = cache->range_capacity ? 2 * cache->range_capacity : TA_LINKED_FIRST_LINKS;
    ta_heap_literal_range *ranges = ta_linked_allocate(state, capacity * sizeof *ranges);
    if (!ranges) return false;
    if (cache->range_count) ta_copy(ranges, cache->ranges, cache->range_count * sizeof *ranges);
    if (cache->ranges) ta_linked_release(state, cache->ranges, cache->range_capacity * sizeof *ranges);
    cache->ranges = ranges;
    cache->range_capacity = capacity;
    return true;
}

/* The range of an entry's literals, by its base (the ranges ascend): NULL for none. */
static ta_heap_literal_range *ta_linked_range(const ta_linked_cache *cache, uint32_t base)
{
    uint32_t low = 0, high = cache->range_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->ranges[middle].base < base) low = middle + 1;
        else high = middle;
    }
    return low < cache->range_count && cache->ranges[low].base == base ? &cache->ranges[low] : NULL;
}

static void ta_linked_evict(ta_tinyscript_executor *state, ta_linked_entry *entry)
{
    ta_linked_cache *cache = state->linked;
    ta_heap_literal_range *range = ta_linked_range(cache, entry->literal_base);
    if (range) {
        uint32_t index = (uint32_t)(range - cache->ranges);
        for (uint32_t i = index; i + 1 < cache->range_count; ++i) cache->ranges[i] = cache->ranges[i + 1];
        --cache->range_count;
    }
    ta_linked_release(state, entry, entry->bytes);
}

/* Unreferenced entries go, least recently used first, until room for more fits the ceiling. */
static void ta_linked_trim(ta_tinyscript_executor *state, size_t more)
{
    ta_linked_cache *cache = state->linked;
    while (cache->bytes + more > state->compile_cache_bytes) {
        ta_linked_entry **victim = NULL;
        for (ta_linked_entry **at = &cache->entries; *at; at = &(*at)->next)
            if (!(*at)->instances && (*at)->serial > cache->kept) victim = at;
        if (!victim) return;
        ta_linked_entry *entry = *victim;
        *victim = entry->next;
        cache->bytes -= entry->bytes;
        ta_linked_evict(state, entry);
    }
}

typedef struct {
    ta_bytes key, parameters, body;
    ta_bytes variables; /* The program's session-variable records (d-eval-session-variables), or empty. */
    uint32_t arity; /* The program's frame width: a call of the program's fits the function's. */
    bool debug; /* Keep the source text, as the program does (Function.prototype.toString). */
    uint8_t kind; /* TA_LINKED_KIND_ASYNC, _GENERATOR or _ASYNC_GENERATOR; any other an ordinary function. */
} ta_linked_source;

static ta_bytes ta_carve(uint8_t **at, size_t bytes)
{
    ta_bytes block = {*at, bytes};
    *at += (bytes + 7u) & ~(size_t)7u;
    return block;
}

/* Preparing decodes each function body into room for one instruction per byte, then gives back
 * what it did not use: the largest body is the most a prepare needs above what it keeps. */
static size_t ta_linked_decoding_room(ta_bytes image)
{
    ta_input input = {image, 8, false};
    size_t largest = 0;
    while (!input.failed && input.position < image.length) {
        uint8_t id = ta_byte(&input);
        ta_input section = {ta_slice(&input, ta_unsigned(&input)), 0, false};
        if (id != TA_LINKED_CODE_SECTION) continue;
        for (uint32_t count = ta_unsigned(&section); count && !section.failed; --count) {
            uint32_t length = ta_unsigned(&section);
            if (length > largest) largest = length;
            ta_slice(&section, length);
        }
    }
    return (largest + 1) * sizeof(ta_instruction);
}

/* The private names of a direct eval's records ('p' lines), each "#name;" for the class of its own
 * (ta_direct_class_head); *any is whether there is one. A name beyond ASCII is not written yet: false. */
static bool ta_direct_private_names(ta_bytes records, ta_buffer *text, bool *any)
{
    size_t at = 0, count = records.length / 2;
    *any = false;
    while (at < count) {
        size_t end = at + 1;
        while (end < count && (records.data[2 * end] | records.data[2 * end + 1] << 8) != '\n') ++end;
        if ((records.data[2 * at] | records.data[2 * at + 1] << 8) == 'p') {
            if (text->length + (end - at) + 1 > text->capacity) return false;
            for (size_t unit = at + 1; unit < end; ++unit) {
                uint16_t code = (uint16_t)(records.data[2 * unit] | records.data[2 * unit + 1] << 8);
                if (code >= 0x80) return false;
                text->data[text->length++] = (uint8_t)code;
            }
            text->data[text->length++] = ';';
            *any = true;
        }
        at = end + 1;
    }
    return true;
}

/* Compiles a source into a new entry, in a workspace from the allocator for the call only. */
/* The declarations of a direct eval's names (ta_direct_head): one line of the records (UTF-16 code
 * units: a kind, 'l', 'c', 'm', 'n' or 'u', then the name) each, "let name = index;" or "const name =
 * index;"; a module binding's ('m', 'n') has none. A name beyond ASCII is not written yet: false. */
static bool ta_direct_declarations(ta_bytes records, ta_buffer *text)
{
    uint32_t index = 0;
    size_t at = 0, count = records.length / 2;
    while (at < count) {
        uint16_t kind = (uint16_t)(records.data[2 * at] | records.data[2 * at + 1] << 8);
        size_t end = at + 1;
        while (end < count && (records.data[2 * end] | records.data[2 * end + 1] << 8) != '\n') ++end;
        /* The wrapper's own names ($tinyscript$eval, $tinyscript$templates), which an enclosing eval
         * code's records hold, are this wrapper's too; the caller's importer ($tinyscript$import,
         * ta_tree_direct_eval_call) is a name of the caller's. */
        static const char wrapper[] = "$tinyscript$", importer[] = "$tinyscript$import";
        bool own = end - at > sizeof wrapper - 1, imports = end - at - 1 == sizeof importer - 1;
        for (size_t unit = 0; own && unit < sizeof wrapper - 1; ++unit)
            own = (records.data[2 * (at + 1 + unit)] | records.data[2 * (at + 1 + unit) + 1] << 8) == (uint8_t)wrapper[unit];
        for (size_t unit = 0; own && imports && unit < sizeof importer - 1; ++unit)
            imports = (records.data[2 * (at + 1 + unit)] | records.data[2 * (at + 1 + unit) + 1] << 8) == (uint8_t)importer[unit];
        own = own && !imports;
        if (kind == 'm' || kind == 'n' || kind == 'f' || kind == 'p' || own) { /* A module binding, a frame or a private name: no declaration. */
            ++index;
            at = end + 1;
            continue;
        }
        ta_bytes keyword = kind == 'c' ? ta_text("const ") : ta_text("let ");
        if (text->length + keyword.length + (end - at) + 16 > text->capacity) return false;
        ta_copy(text->data + text->length, keyword.data, keyword.length);
        text->length += keyword.length;
        for (size_t unit = at + 1; unit < end; ++unit) {
            uint16_t code = (uint16_t)(records.data[2 * unit] | records.data[2 * unit + 1] << 8);
            if (code >= 0x80) return false;
            text->data[text->length++] = (uint8_t)code;
        }
        uint8_t digits[10];
        unsigned digit_count = 0;
        uint32_t value = index++;
        do { digits[digit_count++] = (uint8_t)('0' + value % 10); value /= 10; } while (value);
        text->data[text->length++] = ' ';
        text->data[text->length++] = '=';
        text->data[text->length++] = ' ';
        while (digit_count) text->data[text->length++] = digits[--digit_count];
        text->data[text->length++] = ';';
        at = end + 1;
    }
    return true;
}

/* A direct eval's module bindings (d-eval-module-bindings), from each 'm' or 'n' line of the records:
 * its kind, its operand in decimal and a comma, then its name. They and
 * their names are carved from the scratch at *at, before end; false for a name beyond ASCII, a line that
 * does not parse, or too little scratch. */
typedef struct {
    uint8_t **at, *end;
    ta_eval_module_binding *bindings;
    uint32_t count;
    uint32_t frames[TA_EVAL_FRAME_NAMES]; /* One past the line of each 'f' record, 0 for none. */
} ta_direct_modules;

static bool ta_direct_module_bindings(ta_bytes records, ta_direct_modules *modules)
{
    size_t count = records.length / 2, lines = 0, name_bytes = 0;
    for (size_t at = 0, end; at < count; at = end + 1) {
        for (end = at + 1; end < count && ta_record_unit(records, end) != '\n'; ++end) {}
        uint16_t kind = ta_record_unit(records, at);
        if (kind == 'm' || kind == 'n') ++lines, name_bytes += end - at + 8;
    }
    size_t needed = lines * sizeof *modules->bindings + 8 + name_bytes;
    if (needed > (size_t)(modules->end - *modules->at)) return false;
    modules->bindings = (ta_eval_module_binding *)(void *)ta_carve(modules->at, lines * sizeof *modules->bindings).data;
    modules->count = 0;
    uint32_t line = 0;
    for (size_t at = 0, end; at < count; at = end + 1, ++line) {
        for (end = at + 1; end < count && ta_record_unit(records, end) != '\n'; ++end) {}
        uint16_t kind = ta_record_unit(records, at);
        for (unsigned frame = 0; kind == 'f' && frame < TA_EVAL_FRAME_NAMES; ++frame) { /* A frame name. */
            const char *name = ta_eval_frame_names[frame];
            size_t length = 0;
            while (name[length] != '\0' && at + 1 + length < end && ta_record_unit(records, at + 1 + length) == (uint8_t)name[length])
                ++length;
            if (name[length] == '\0' && at + 1 + length == end) modules->frames[frame] = line + 1;
        }
        if (kind != 'm' && kind != 'n') continue;
        uint32_t operand = 0;
        size_t unit = at + 1;
        if (unit >= end || ta_record_unit(records, unit) == ',') return false;
        for (; unit < end && ta_record_unit(records, unit) != ','; ++unit) {
            uint16_t digit = ta_record_unit(records, unit);
            if (digit < '0' || digit > '9' || operand > (UINT32_MAX - 9) / 10) return false;
            operand = operand * 10 + (uint32_t)(digit - '0');
        }
        if (++unit >= end || !(operand & TA_SESSION_MODULE)) return false;
        ta_bytes name = ta_carve(modules->at, end - unit);
        uint8_t *bytes = (uint8_t *)(uintptr_t)name.data;
        for (size_t i = 0; unit + i < end; ++i) {
            uint16_t code = ta_record_unit(records, unit + i);
            if (code >= 0x80) return false;
            bytes[i] = (uint8_t)code;
        }
        modules->bindings[modules->count++] = (ta_eval_module_binding){name, operand, kind == 'n'};
    }
    return true;
}

/* Source compiled at run time that does not parse throws the SyntaxError a program's own code gets
 * (d-transparent-compiler): the compiler's message, made a string before the scratch that holds it is
 * given back. Without a message, or with one beyond ASCII, the message is a general one. */
static bool ta_linked_syntax_error(ta_tinyscript_executor *state, const char *message)
{
    size_t length = 0;
    bool ascii = message != NULL;
    while (ascii && message[length] != '\0') ascii = (uint8_t)message[length++] < 0x80;
    if (!ascii || length == 0) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "invalid source compiled at run time");
    if (!ta_ascii_value(state, (ta_bytes){(const uint8_t *)message, length})) return false;
    /* The message stays on the value stack, where the collector sees it, while the error is made. */
    ta_native_arguments args = {&state->hot.values[state->hot.value_count - 1], 1};
    if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_SYNTAXERROR, args, ta_pack_value(TA_VOID, 0)})) return false;
    ta_binary64 error = ta_pop_slot(state);
    --state->hot.value_count;
    return ta_throw_pending(state, error);
}

/* At least the UTF-8 bytes of units: three a unit above 0x7FF, which a pair's four are below. */
static size_t ta_linked_utf8_bound(ta_bytes units)
{
    size_t bytes = 0, count = units.length / 2;
    for (size_t at = 0; at < count; ++at) {
        uint16_t unit = ta_record_unit(units, at);
        bytes += unit < 0x80 ? 1u : unit < 0x800 ? 2u : 3u;
    }
    return bytes;
}

/* A dynamic function's parameters (UTF-8) with each SingleLineHTMLCloseComment (Annex B.1.1: -->
 * after a line terminator, white space and comments) made a line comment of the same length, //>:
 * the grammar reads --> only where a statement may begin. Strings, templates and comments are
 * skipped, so no --> of theirs changes. */
static void ta_linked_close_comments(ta_buffer *text)
{
    uint8_t *data = text->data;
    size_t length = text->length;
    bool line_start = false;
    for (size_t at = 0; at < length;) {
        uint8_t byte = data[at];
        bool separator = byte == 0xE2 && at + 2 < length && data[at + 1] == 0x80 && (data[at + 2] == 0xA8 || data[at + 2] == 0xA9);
        if (byte == '\n' || byte == '\r' || separator) {
            line_start = true;
            at += separator ? 3 : 1;
        } else if (byte == ' ' || byte == '\t' || byte == '\v' || byte == '\f') ++at;
        else if (line_start && byte == '-' && at + 2 < length && data[at + 1] == '-' && data[at + 2] == '>') {
            data[at] = data[at + 1] = '/';
            line_start = false;
        } else if (byte == '/' && at + 1 < length && data[at + 1] == '/') {
            while (at < length && data[at] != '\n' && data[at] != '\r') ++at;
        } else if (byte == '/' && at + 1 < length && data[at + 1] == '*') {
            for (at += 2; at < length && !(data[at] == '*' && at + 1 < length && data[at + 1] == '/'); ++at)
                if (data[at] == '\n' || data[at] == '\r') line_start = true;
            at += 2;
        } else if (byte == '"' || byte == '\'' || byte == '`') {
            for (++at; at < length && data[at] != byte; ++at)
                if (data[at] == '\\') ++at;
            ++at;
            line_start = false;
        } else {
            ++at;
            line_start = false;
        }
    }
}

static ta_linked_entry *ta_linked_build(ta_tinyscript_executor *state, const ta_linked_source *source)
{
    ta_linked_cache *cache = state->linked;
    enum { TA_LINKED_COMPILER_BYTES = 2u << 20, TA_LINKED_SCRATCH_BYTES = 2u << 20, TA_LINKED_DIRECT_IMAGE_MAX = 16384u };
    bool other_kind = source->kind >= TA_LINKED_KIND_ASYNC && source->kind <= TA_LINKED_KIND_ASYNC_GENERATOR;
    ta_bytes head = other_kind ? ta_text(ta_linked_kind_heads[source->kind - TA_LINKED_KIND_ASYNC]) :
        (ta_bytes){(const uint8_t *)ta_linked_head, sizeof ta_linked_head - 1};
    bool direct = source->kind == TA_LINKED_KIND_DIRECT_EVAL, eval = source->kind == TA_LINKED_KIND_EVAL || direct;
    bool script = source->kind == TA_LINKED_KIND_SCRIPT || source->kind == TA_LINKED_KIND_EVALUATION ||
        source->kind == TA_LINKED_KIND_MODULE;
    bool templates = !script && ta_has_backtick(source->body);
    size_t template_shift = templates ? sizeof ta_template_decl - 1 : 0;
    size_t text_bytes = head.length + template_shift + 1 + sizeof ta_linked_middle + sizeof ta_linked_tail + sizeof ta_eval_head + sizeof ta_eval_tail +
        sizeof ta_direct_head + sizeof ta_direct_middle + sizeof ta_direct_tail +
        sizeof ta_direct_class_head + sizeof ta_direct_class_open + sizeof ta_direct_class_middle +
        ta_linked_utf8_bound(source->parameters) + ta_linked_utf8_bound(source->body) +
        (direct ? source->parameters.length / 2 * 24 : 0);
    bool use_cached = state->compile_cache_bytes >= (2u << 20) &&
        text_bytes <= TA_LINKED_SCRATCH_BYTES / 8;
    size_t bytes = use_cached ? TA_LINKED_SCRATCH_BYTES : TA_LINKED_WORKSPACE;
    for (bool cached_attempt = use_cached; bytes <= SIZE_MAX / 4;
         bytes = cached_attempt ? TA_LINKED_WORKSPACE : bytes * 4, cached_attempt = false) {
        if (text_bytes > bytes / 8) continue;
        uint8_t *scratch = NULL;
        if (cached_attempt) {
            /* The executor's compiler, which ta_compile_linked makes in this space at its first use. */
            if (!cache->compiler_space) {
                cache->compiler_space = ta_linked_allocate(state, TA_LINKED_COMPILER_BYTES);
                cache->compiler_bytes = cache->compiler_space ? TA_LINKED_COMPILER_BYTES : 0;
            }
            if (!cache->compiler_space) continue;
            scratch = ta_linked_allocate(state, bytes);
            if (!scratch) { ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); return NULL; }
        } else {
            scratch = ta_linked_allocate(state, bytes);
            if (!scratch) { ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); return NULL; }
        }
        ta_buffer text = {scratch, text_bytes, 0};
        ta_buffer part;
        ta_wrapped_function wrapped = {.function_start = TA_LINKED_FUNCTION_START + (uint32_t)template_shift};
        bool encoded;
        ta_bytes middle = {0}; /* A direct eval's, after its source: its function's close, and its class's. */
        uint32_t direct_shift = 0; /* A direct eval's head, before its source's first line. */
        if (script) {
            /* The source alone, compiled as a script entry: no wrapper, so its names and positions are
             * the Script's own (d-transparent-compiler). */
            wrapped = (ta_wrapped_function){.script_completes = true, .evaluation = source->kind == TA_LINKED_KIND_EVALUATION,
                .module_instance = source->kind == TA_LINKED_KIND_MODULE};
            encoded = ta_tinyscript_encode_utf8(source->body, &text) == TA_TINYSCRIPT_OK;
        } else if (direct) {
            /* A caller with private names makes the closure in a class of its own that declares them. */
            bool privates = false;
            text.length = ta_linked_copy_head(text.data, ta_text(ta_direct_class_head), templates);
            bool named = ta_direct_private_names(source->parameters, &text, &privates);
            if (named && privates) {
                ta_copy(text.data + text.length, ta_direct_class_open, sizeof ta_direct_class_open - 1);
                text.length += sizeof ta_direct_class_open - 1;
            } else text.length = ta_linked_copy_head(text.data, (ta_bytes){(const uint8_t *)ta_direct_head, sizeof ta_direct_head - 1}, templates);
            middle = privates ? ta_text(ta_direct_class_middle) : ta_text(ta_direct_middle);
            direct_shift = (uint32_t)(text.length - template_shift);
            wrapped = (ta_wrapped_function){(uint32_t)(text.length - (sizeof "function(){" - 1)), (uint32_t)text.length - 3, (uint32_t)text.length - 2, (uint32_t)text.length - 1, 0, true, true, false, NULL, 0, {0}, false, false, false};
            part = (ta_buffer){text.data + text.length, text.capacity - text.length, 0};
            encoded = named && ta_tinyscript_encode_utf8(source->body, &part) == TA_TINYSCRIPT_OK;
            /* HashbangComment (12.5) at byte 0 of eval code becomes a line comment inside the wrapper. */
            if (encoded && part.length >= 2 && part.data[0] == '#' && part.data[1] == '!') part.data[0] = part.data[1] = '/';
            text.length += part.length;
            wrapped.body_close = (uint32_t)text.length + 1;
            ta_copy(text.data + text.length, middle.data, middle.length);
            text.length += middle.length;
            encoded = encoded && ta_direct_declarations(source->parameters, &text);
            ta_copy(text.data + text.length, ta_direct_tail, sizeof ta_direct_tail - 1);
            text.length += sizeof ta_direct_tail - 1;
        } else if (eval) {
            /* function(){ then the source: its parameters (), its body's braces around the source. */
            text.length = ta_linked_copy_head(text.data, (ta_bytes){(const uint8_t *)ta_eval_head, sizeof ta_eval_head - 1}, templates);
            wrapped = (ta_wrapped_function){TA_LINKED_FUNCTION_START + (uint32_t)template_shift, (uint32_t)text.length - 3, (uint32_t)text.length - 2, (uint32_t)text.length - 1, 0, true, false, false, NULL, 0, {0}, false, false, false};
            part = (ta_buffer){text.data + text.length, text.capacity - text.length, 0};
            encoded = ta_tinyscript_encode_utf8(source->body, &part) == TA_TINYSCRIPT_OK;
            if (encoded && part.length >= 2 && part.data[0] == '#' && part.data[1] == '!') part.data[0] = part.data[1] = '/';
            text.length += part.length;
            wrapped.body_close = (uint32_t)text.length + 1;
            ta_copy(text.data + text.length, ta_eval_tail, sizeof ta_eval_tail - 1);
            text.length += sizeof ta_eval_tail - 1;
        } else {
            text.length = ta_linked_copy_head(text.data, head, templates);
            wrapped.parameters_open = (uint32_t)text.length - 1;
            part = (ta_buffer){text.data + text.length, text.capacity - text.length, 0};
            encoded = ta_tinyscript_encode_utf8(source->parameters, &part) == TA_TINYSCRIPT_OK;
            if (encoded) ta_linked_close_comments(&part);
            text.length += part.length;
            wrapped.parameters_close = (uint32_t)text.length + 1;
            wrapped.body_open = (uint32_t)text.length + 3;
            ta_copy(text.data + text.length, ta_linked_middle, sizeof ta_linked_middle - 1);
            text.length += sizeof ta_linked_middle - 1;
            part = (ta_buffer){text.data + text.length, text.capacity - text.length, 0};
            encoded = encoded && ta_tinyscript_encode_utf8(source->body, &part) == TA_TINYSCRIPT_OK;
            text.length += part.length;
            wrapped.body_close = (uint32_t)text.length + 1;
            ta_copy(text.data + text.length, ta_linked_tail, sizeof ta_linked_tail - 1);
            text.length += sizeof ta_linked_tail - 1;
        }
        uint8_t *at = scratch + ((text_bytes + 7u) & ~(size_t)7u);
        size_t rest = bytes - (size_t)(at - scratch);
        ta_buffer image = {at, rest / 32, 0};
        ta_carve(&at, rest / 32);
        /* The program's session variables, bound as its own code binds them; names stay in its image. */
        ta_input records = {source->variables, 0, false};
        uint32_t variable_count = source->variables.length ? ta_unsigned(&records) : 0;
        ta_tinyscript_session_variable *variables = (ta_tinyscript_session_variable *)(void *)at;
        ta_carve(&at, (size_t)variable_count * sizeof *variables);
        for (uint32_t i = 0; i < variable_count; ++i) {
            ta_bytes name = ta_slice(&records, ta_unsigned(&records));
            uint32_t slot = ta_unsigned(&records);
            variables[i] = (ta_tinyscript_session_variable){{name.data, name.length}, slot, ta_byte(&records)};
        }
        if (direct) {
            ta_direct_modules modules = {&at, scratch + bytes, NULL, 0, {0}};
            encoded = encoded && ta_direct_module_bindings(source->parameters, &modules);
            wrapped.module_bindings = modules.bindings;
            wrapped.module_binding_count = modules.count;
            ta_copy(wrapped.frame_records, modules.frames, sizeof modules.frames);
        }
        ta_bytes workspace = {at, bytes - (size_t)(at - scratch)};
        const ta_tinyscript_source unit = {ta_text("anonymous"), {text.data, text.length}};
        ta_tinyscript_compile_result compiled = {.image = image};
        ta_tinyscript_status status = !encoded ? TA_TINYSCRIPT_INVALID : ta_compile_linked(&(ta_compile_call){
            .cached = cached_attempt ? &cache->compiler : NULL,
            .cached_space = {cache->compiler_space, cache->compiler_bytes, 0},
            .request = &(ta_tinyscript_compile_request){.sources = &unit, .source_count = 1, .debug = source->debug,
                .target = state->external_link ? TA_TINYSCRIPT_TARGET_WASM : TA_TINYSCRIPT_TARGET_BYTECODE,
                .workspace = {(uint8_t *)workspace.data, workspace.length, 0},
                .session_variables = variables, .session_variable_count = variable_count,
                .scripts = script ? &(ta_tinyscript_script){.source = 0, .export_name = ta_text("main")} : NULL,
                .script_count = script ? 1 : 0},
            .result = &compiled, .literal_base = cache->next_base, .arity = source->arity, .linked = true,
            .wrapped = (wrapped.sloppy_this = source->kind == TA_LINKED_KIND_CREATED || other_kind, wrapped)});
        if (status == TA_TINYSCRIPT_LIMIT) {
            /* Only memory that ran out is grown: a limit of the image format or of a function stands. */
            bool outgrown = cached_attempt || ta_linked_outgrown(compiled.diagnostic.message);
            ta_linked_release(state, scratch, bytes);
            if (outgrown) continue;
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return NULL;
        }
        if (status != TA_TINYSCRIPT_OK) {
            /* The SyntaxError is made, and a refusal's reason found, while the scratch still holds the
             * compiler's message. */
            if (status != TA_TINYSCRIPT_UNSUPPORTED) ta_linked_syntax_error(state, compiled.diagnostic.message);
            const char *reason = "the source uses what compiling at run time does not support";
            for (uint32_t i = 0; i < TA_LINKED_REFUSALS && compiled.diagnostic.message != NULL; ++i)
                if (ta_equal(ta_text(compiled.diagnostic.message), ta_text(ta_linked_refusals[i]))) reason = ta_linked_refusals[i];
            ta_linked_release(state, scratch, bytes);
            if (status == TA_TINYSCRIPT_UNSUPPORTED) ta_unsupported(state, reason);
            return NULL;
        }
        size_t header = (sizeof(ta_linked_entry) + 7u) & ~(size_t)7u;
        size_t prefix = header + ((source->key.length + 7u) & ~(size_t)7u) + ((compiled.image.length + 7u) & ~(size_t)7u);
        ta_linked_entry *entry = NULL;
        size_t total = 0;
        ta_bytes key = {0}, kept_image = {0};
        ta_tinyscript_module *prepared = NULL;
        if (cached_attempt && compiled.image.length <= TA_LINKED_DIRECT_IMAGE_MAX) {
            size_t estimate = (compiled.image.length * 16u + 16384u + 7u) & ~(size_t)7u;
            total = prefix + estimate + ta_linked_decoding_room((ta_bytes){compiled.image.data, compiled.image.length}) + TA_LINKED_PREPARE_SLACK;
            ta_linked_trim(state, total);
            entry = ta_linked_reserve_range(state) ? ta_linked_allocate(state, total) : NULL;
            if (entry) {
                uint8_t *place = (uint8_t *)entry + header;
                key = ta_carve(&place, source->key.length);
                ta_copy((uint8_t *)key.data, source->key.data, key.length);
                ta_bytes kept = kept_image = ta_carve(&place, compiled.image.length);
                ta_copy((uint8_t *)kept.data, compiled.image.data, kept.length);
                ta_prepare_call direct_prepare = {.request = &(ta_tinyscript_prepare_request){
                    .image = {kept.data, kept.length}, .workspace = {place, total - (size_t)(place - (uint8_t *)entry), 0}},
                    .result = &(ta_tinyscript_prepare_result){0}, .linked = true};
                ta_tinyscript_status prep_status = ta_prepare_module(&direct_prepare);
                if (prep_status == TA_TINYSCRIPT_OK) {
                    prepared = direct_prepare.result->module;
                    if (!ta_linked_supported(prepared) || !ta_find_export(prepared, ta_text("main")) ||
                        ta_find_export(prepared, ta_text("main"))->type->count != 0 ||
                        (!eval && !script && ta_find_export(prepared, ta_text("main"))->type->result != TA_LINKED_HANDLE_RESULT) ||
                        cache->next_base >= TA_LINKED_RANGE_END || prepared->data.length > TA_LINKED_RANGE_END - cache->next_base) {
                        ta_linked_release(state, entry, total);
                        ta_linked_release(state, scratch, bytes);
                        ta_unsupported(state, "the source uses what compiling at run time does not support");
                        return NULL;
                    }
                    ta_linked_release(state, scratch, bytes);
                } else {
                    ta_linked_release(state, entry, total);
                    entry = NULL;
                    if (prep_status != TA_TINYSCRIPT_LIMIT) {
                        ta_linked_release(state, scratch, bytes);
                        ta_unsupported(state, "the source uses what compiling at run time does not support");
                        return NULL;
                    }
                }
            }
        }
        if (!entry) {
            /* Prepared once in the scratch's rest to learn its size, then again in the entry's block. */
            ta_prepare_call trial = {.request = &(ta_tinyscript_prepare_request){
                .image = {compiled.image.data, compiled.image.length}, .workspace = {(uint8_t *)workspace.data, workspace.length, 0}},
                .result = &(ta_tinyscript_prepare_result){0}, .linked = true};
            status = ta_prepare_module(&trial);
            const ta_tinyscript_module *module = trial.result->module;
            if (status != TA_TINYSCRIPT_OK || !ta_linked_supported(module) ||
                !ta_find_export(module, ta_text("main")) || ta_find_export(module, ta_text("main"))->type->count != 0 ||
                (!eval && !script && ta_find_export(module, ta_text("main"))->type->result != TA_LINKED_HANDLE_RESULT) ||
                cache->next_base >= TA_LINKED_RANGE_END || module->data.length > TA_LINKED_RANGE_END - cache->next_base) {
                ta_linked_release(state, scratch, bytes);
                if (status == TA_TINYSCRIPT_LIMIT) continue;
                ta_unsupported(state, "the source uses what compiling at run time does not support");
                return NULL;
            }
            total = prefix + trial.used + ta_linked_decoding_room((ta_bytes){compiled.image.data, compiled.image.length}) + TA_LINKED_PREPARE_SLACK;
            ta_linked_trim(state, total);
            entry = ta_linked_reserve_range(state) ? ta_linked_allocate(state, total) : NULL;
            if (!entry) {
                ta_linked_release(state, scratch, bytes);
                ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                return NULL;
            }
            uint8_t *place = (uint8_t *)entry + header;
            key = ta_carve(&place, source->key.length);
            ta_copy((uint8_t *)key.data, source->key.data, key.length);
            ta_bytes kept = kept_image = ta_carve(&place, compiled.image.length);
            ta_copy((uint8_t *)kept.data, compiled.image.data, kept.length);
            ta_linked_release(state, scratch, bytes);
            ta_prepare_call final = {.request = &(ta_tinyscript_prepare_request){
                .image = {kept.data, kept.length}, .workspace = {place, total - (size_t)(place - (uint8_t *)entry), 0}},
                .result = &(ta_tinyscript_prepare_result){0}, .linked = true};
            if (ta_prepare_module(&final) != TA_TINYSCRIPT_OK) {
                ta_linked_release(state, entry, total);
                ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                return NULL;
            }
            prepared = final.result->module;
        }
        ta_link_imports(prepared);
        *entry = (ta_linked_entry){.next = cache->entries, .bytes = total, .key = key, .image = kept_image, .module = prepared,
            .main = ta_find_export(prepared, ta_text("main")), .literal_base = cache->next_base, .serial = ++cache->serial,
            .first_line_shift = direct ? direct_shift : eval ? (uint32_t)sizeof ta_eval_head - 1 :
                TA_LINKED_FUNCTION_START};
        cache->next_base += (prepared->data.length + 7u) & ~7u;
        if (cache->next_base == entry->literal_base) cache->next_base += 8;
        cache->ranges[cache->range_count++] = (ta_heap_literal_range){entry->literal_base, (uint32_t)prepared->data.length, false};
        cache->entries = entry;
        cache->bytes += total;
        return entry;
    }
    ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return NULL;
}

/* The instance of entry beside the running session's program, and the session's link to it. */
static ta_linked_instance *ta_linked_instance_for(ta_tinyscript_executor *state, ta_linked_entry *entry)
{
    ta_linked_cache *cache = state->linked;
    const ta_tinyscript_module *program = state->session.program;
    ta_linked_instance *instance = entry->instances;
    while (instance && (instance->program != program || instance->guest_realm != state->session.guest_realm)) instance = instance->next;
    for (uint32_t i = 0; instance && i < cache->link_count; ++i)
        if (cache->links[i].instance == instance && cache->links[i].session == state->current) return instance;
    if (cache->link_count == cache->link_capacity) {
        uint32_t capacity = cache->link_capacity ? 2 * cache->link_capacity : TA_LINKED_FIRST_LINKS;
        ta_linked_link *links = ta_linked_allocate(state, capacity * sizeof *links);
        if (!links) return NULL;
        if (cache->link_count) ta_copy(links, cache->links, cache->link_count * sizeof *links);
        if (cache->links) ta_linked_release(state, cache->links, cache->link_capacity * sizeof *links);
        cache->links = links;
        cache->link_capacity = capacity;
    }
    if (!instance) {
        instance = ta_linked_allocate(state, sizeof *instance);
        if (!instance) return NULL;
        const ta_tinyscript_module *code = entry->module;
        ta_tinyscript_module *module = &instance->module;
        *module = *program;
        module->functions = code->functions;
        module->function_count = code->function_count;
        module->import_count = code->import_count;
        ta_copy(module->imports, code->imports, sizeof module->imports);
        module->types = code->types;
        module->type_count = code->type_count;
        module->tags = code->tags;
        module->tag_count = code->tag_count;
        module->exception_tag = code->exception_tag;
        /* The program's data: a value the program made (a literal key, a string) names its offsets
         * there, read on a linked frame too. The image's own literals are above TA_LINKED_BASE, read
         * from its entry (ta_linked_literal), and a linked image reads no memory (no regexps). */
        module->data = program->data;
        module->segments = program->segments;
        module->segment_count = program->segment_count;
        module->dispatch = code->dispatch;
        module->plain_dispatch = code->plain_dispatch;
        module->definition_driver = code->definition_driver;
        module->own_value_driver = code->own_value_driver;
        module->iterable_driver = code->iterable_driver;
        module->literal_layouts = NULL;
        module->layout_count = 0;
        module->regexp_count = 0;
        module->namespace_count = 0;
        module->position_records = code->position_records;
        module->bc_position_records = code->bc_position_records;
        module->start_function = 0;
        module->slot_functions = program->slot_functions;
        module->linked = true;
        if (state->external_link) {
            module->globals = code->globals;
            module->global_count = code->global_count;
            module->mutable_globals = code->mutable_globals;
            module->tables = code->tables;
            module->table_count = code->table_count;
            module->export_index = code->export_index;
            module->export_mask = code->export_mask;
            if (!state->external_link(state, module, entry->image)) {
                ta_linked_release(state, instance, sizeof *instance);
                return NULL;
            }
        }
        instance->next = entry->instances;
        instance->entry = entry;
        instance->program = program;
        instance->links = 0;
        instance->guest_realm = state->session.guest_realm;
        instance->session_links = 0;
        instance->seen = false;
        entry->instances = instance;
    }
    cache->links[cache->link_count++] = (ta_linked_link){state->current, instance};
    ++instance->links;
    return instance;
}

/* HostEnsureCanCompileStrings (19.2.1.1.1) on an engine that asks the host (host_hooks): a compile of a
 * string first parks on the request [0, id, "compiler.allow", [kind, params, body, realm]], its
 * operands left on the stack as a compile paused for fuel leaves them, and the reply decides
 * (ta_compile_vet_reply, realm.c). The code the host allowed with "cache" is the session's to compile
 * again unasked: a map of the program realm's function registry, under ta_compile_vets_key, from an
 * entry's serial and the realm to true. Entries are the engine's and serials its own, so the map is
 * forgotten when the session is reloaded (ta_compile_vets_forget). */
static ta_key ta_compile_vets_key(void)
{
    return ta_index_key(-2.5); /* Beside ta_guest_realms_key's -0.5 and the rejection tracker's -1.5. */
}

static ta_key ta_compile_vet_key(uint32_t serial, uint32_t realm)
{
    return ta_index_key((double)serial * 65536.0 + realm);
}

/* The vetted map's table, or NULL before the session's first "cache". */
static ta_ordered_table *ta_compile_vets(const ta_tinyscript_executor *state)
{
    uint32_t registry = ta_program_well_known(state, TA_WELL_KNOWN_FUNCTION_REGISTRY);
    ta_key key = ta_compile_vets_key();
    uint64_t word;
    if (!registry || !ta_record_own(ta_record_at(state, registry), &key, &word) || ta_tag_kind(word) != TA_MAP) return NULL;
    return ta_table_at(state, ta_unpack_scalar((ta_binary64){.bits = word}), TA_MAP);
}

static bool ta_compile_vetted(const ta_tinyscript_executor *state, const ta_linked_entry *entry, uint32_t realm)
{
    const ta_ordered_table *vets = entry ? ta_compile_vets(state) : NULL;
    ta_key key = ta_compile_vet_key(entry ? entry->serial : 0, realm);
    uint64_t word;
    return vets && ta_map_get(vets, &key, &word);
}

static bool ta_compile_vet_record(ta_tinyscript_executor *state, const ta_linked_entry *entry, uint32_t realm)
{
    ta_ordered_table *vets = ta_compile_vets(state);
    if (!vets) {
        vets = ta_allocate(ta_heap_arena(state), sizeof *vets, _Alignof(ta_ordered_table));
        if (!vets) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *vets = (ta_ordered_table){.mapped = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = vets})) return false;
        ta_binary64 made = ta_pack_value(TA_MAP, ta_pop(state));
        if (!state->session.guest_realm && !ta_get_function_registry(state)) return false;
        uint32_t registry = ta_program_well_known(state, TA_WELL_KNOWN_FUNCTION_REGISTRY);
        ta_record *record = registry ? ta_writable_record(state, ta_record_at(state, registry)) : NULL;
        ta_map_pair entry_pair = {.key = ta_compile_vets_key(), .value = made.bits};
        if (!record || !ta_record_put(record, &entry_pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_map_pair pair = {.key = ta_compile_vet_key(entry->serial, realm), .value = ta_pack_value(TA_BOOLEAN, 1).bits};
    return ta_map_put(vets, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

void ta_compile_vets_forget(ta_tinyscript_executor *state)
{
    uint32_t registry = ta_program_well_known(state, TA_WELL_KNOWN_FUNCTION_REGISTRY);
    ta_key key = ta_compile_vets_key();
    uint64_t word;
    if (!registry || !ta_record_own(ta_record_at(state, registry), &key, &word)) return;
    ta_record *record = ta_writable_record(state, ta_record_at(state, registry));
    ta_map_pair cleared = {.key = key, .value = ta_pack_value(TA_VOID, 0).bits}; /* An existing key: written in place. */
    if (record) ta_record_put(record, &cleared, ta_heap_arena(state));
}

uint32_t ta_compile_vet_operands(const ta_tinyscript_executor *state)
{
    ta_binary64 word = state->hot.values[state->hot.value_count - 2];
    if (ta_tag_kind(word.bits) != TA_NUMBER) return 2;
    uint32_t bits = (uint32_t)word.number;
    return 3 + ((bits & TA_LINKED_WORD_NEW_TARGET) ? 1u : 0u) + ((bits & 255u) == TA_LINKED_KIND_DIRECT_EVAL ? 3u : 0u);
}

/* The kind a compiler.allow request names, by the compile's kind. */
static const char *ta_compile_vet_kind(uint32_t kind, bool dynamic)
{
    if (!dynamic) return "compile";
    switch (kind) {
        case TA_LINKED_KIND_EVAL: return "eval";
        case TA_LINKED_KIND_DIRECT_EVAL: return "direct-eval";
        case TA_LINKED_KIND_CREATED: return "function";
        case TA_LINKED_KIND_ASYNC: return "async-function";
        case TA_LINKED_KIND_GENERATOR: return "generator-function";
        case TA_LINKED_KIND_ASYNC_GENERATOR: return "async-generator-function";
        case TA_LINKED_KIND_SCRIPT: return "script";
        case TA_LINKED_KIND_EVALUATION: return "shadow-realm-eval";
        default: return "compile";
    }
}

/* The source the host is asked about, and where. */
typedef struct { const char *kind; ta_bytes params, body; uint32_t realm; } ta_compile_question;

/* The request written in the host packet; the compile pauses on it as on fuel, and the run's
 * dispatch makes the pause the request's EFFECT (TA_VET_ASKED). */
static __attribute__((noinline, cold)) bool ta_compile_ask(ta_tinyscript_executor *state, const ta_compile_question *question)
{
    if (state->session.next_request == UINT64_MAX || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    static const char method[] = "compiler.allow";
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_REQUEST, state->session.next_request});
    ta_cbor_head(&writer, TA_CBOR_TEXT, sizeof method - 1);
    ta_write(&writer, ta_text(method));
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 4);
    ta_bytes kind = ta_text(question->kind);
    ta_cbor_head(&writer, TA_CBOR_TEXT, kind.length);
    ta_write(&writer, kind);
    ta_cbor_text_units(&writer, &(ta_cbor_units){question->params, SIZE_MAX});
    ta_cbor_text_units(&writer, &(ta_cbor_units){question->body, SIZE_MAX});
    ta_cbor_head(&writer, TA_CBOR_UNSIGNED, question->realm);
    if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->session.effect = (ta_tinyscript_outcome){.request = state->session.next_request++, .message = {packet.data, packet.length}};
    state->session.compile_vet = TA_VET_ASKED;
    state->hot.pending_error = TA_ERROR_PAUSED; /* hot.pending stays 0: the pause is this compile's. */
    return false;
}

/* compile_source: the function the parameters and body make, as new Function would make it. Its
 * operands stay on the stack until it is charged: with too little of the run's native fuel left it
 * pauses there, and the next run compiles (ta_linked_resume) whatever its fuel, ending spent when
 * the cost is above it. */
static bool ta_compile_source(ta_tinyscript_executor *state, bool resumed)
{
    /* compile's operands are the parameters and the body; CreateDynamicFunction's (ta_dynamic_function)
     * put a word between them: the function's kind, and 256 when the call wants a truth result. */
    ta_binary64 body = state->hot.values[state->hot.value_count - 1];
    ta_binary64 word = state->hot.values[state->hot.value_count - 2];
    bool dynamic = ta_tag_kind(word.bits) == TA_NUMBER;
    uint32_t operands = dynamic ? 3 : 2, kind = dynamic ? (uint32_t)word.number & 255u : TA_LINKED_KIND_FUNCTION;
    bool truth_result = dynamic && ((uint32_t)word.number & 256u) != 0;
    /* A realm's evalScript names the guest realm it compiles in, plus one, from bit 16; 0 is the current. */
    uint32_t caller = state->session.guest_realm, realm = dynamic && (uint32_t)word.number >> 16 ? ((uint32_t)word.number >> 16) - 1 : caller;
    ta_binary64 parameters = state->hot.values[state->hot.value_count - operands];
    ta_string_view first, second;
    bool strings = ta_tag_kind(parameters.bits) == TA_STRING && ta_tag_kind(body.bits) == TA_STRING &&
        ta_string_view_at(state, ta_unpack_scalar(parameters), &first) && ta_string_view_at(state, ta_unpack_scalar(body), &second);
    bool compiles = state->compile_cache_bytes && state->allocator.allocate;
    if (!compiles || !strings) {
        state->hot.value_count -= operands;
        if (!compiles)
            return ta_unsupported(state, "compiling at run time without an executor allocator and compile_cache_bytes");
        return ta_language_error(state, TA_ERROR_TYPEERROR, "compile takes the parameters and the body as strings");
    }
    ta_bytes params = first.units, text = second.units;
    /* The key ends with the program's session-variable records: one text binds other slots in another
     * program (d-eval-session-variables). */
    ta_bytes variables = state->session.program->session_variable_records;
    size_t key_length = TA_LINKED_KEY_HEADER + params.length + text.length + variables.length;
    ta_linked_cache *cache = ta_linked_open(state);
    if (!cache) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    const ta_tinyscript_module *program = state->session.program;
    if (program->image.count >= TA_LINKED_BASE - TA_IMAGE_BASE) {
        state->hot.value_count -= operands;
        return ta_unsupported(state, "compiling at run time beside an image heap that reaches the linked range");
    }
    bool debug = program->source_text != NULL;
    /* The program calls with its dispatch's width; the function takes as many arguments. */
    uint32_t arity = program->dispatch ? program->functions[program->dispatch - 1].type->count - 3u : 0;
    uint8_t header[TA_LINKED_KEY_HEADER] = {(uint8_t)(kind | (debug ? TA_LINKED_KIND_DEBUG : 0)), TA_LINKED_VERSION,
        (uint8_t)arity, (uint8_t)params.length, (uint8_t)(params.length >> 8), (uint8_t)(params.length >> 16),
        (uint8_t)(params.length >> 24)};
    ta_linked_entry **at = &cache->entries;
    for (; *at; at = &(*at)->next) {
        ta_bytes key = (*at)->key;
        if (key.length == key_length && ta_equal((ta_bytes){key.data, sizeof header}, (ta_bytes){header, sizeof header}) &&
            ta_equal((ta_bytes){key.data + sizeof header, params.length}, params) &&
            ta_equal((ta_bytes){key.data + sizeof header + params.length, text.length}, text) &&
            ta_equal((ta_bytes){key.data + sizeof header + params.length + text.length, variables.length}, variables)) break;
    }
    ta_linked_entry *entry = *at;
    /* HostEnsureCanCompileStrings: asked before anything is charged or built, unless the host
     * allowed this compile (its reply resumes it) or cached it for the session. A module of the
     * image (ShadowRealm's importValue) is no string the guest made. */
    bool cache_vet = false;
    if (__builtin_expect(state->vet_compile, 0) && kind != TA_LINKED_KIND_MODULE) {
        uint8_t vet = state->session.compile_vet;
        state->session.compile_vet = TA_VET_NONE;
        cache_vet = vet == TA_VET_CACHE;
        if (vet != TA_VET_ONCE && !cache_vet && !ta_compile_vetted(state, entry, realm)) {
            ta_bytes asked = kind == TA_LINKED_KIND_DIRECT_EVAL ? (ta_bytes){0} : params; /* Not the binding records. */
            return ta_compile_ask(state, &(ta_compile_question){ta_compile_vet_kind(kind, dynamic), asked, text, realm});
        }
        /* Allowed: a ShadowRealm evaluate's failed array is no longer the denial's to mark. */
        state->session.compile_vet_failed = 0;
    }
    uint64_t cost = entry ? key_length / 2 : TA_LINKED_FUEL_BASE + TA_LINKED_FUEL_PER_BYTE * (uint64_t)key_length;
    uint64_t *fuel = &state->native.journal.fuel;
    if (cost > *fuel && !resumed) {
        state->hot.pending_error = TA_ERROR_PAUSED; /* hot.pending stays 0: the pause is this call's. */
        return false;
    }
    *fuel = cost > *fuel ? 0 : *fuel - cost;
    state->hot.value_count -= operands;
    if (entry) {
        *at = entry->next;
        entry->next = cache->entries;
        cache->entries = entry;
    } else {
        /* The key is written in the heap's gap for the build, which copies it into the entry. */
        ta_arena *heap = ta_heap_arena(state);
        if (heap->capacity - heap->used < key_length) {
            uint8_t *spare = ta_linked_allocate(state, key_length);
            if (!spare) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_copy(spare, header, sizeof header);
            ta_copy(spare + sizeof header, params.data, params.length);
            ta_copy(spare + sizeof header + params.length, text.data, text.length);
            ta_copy(spare + sizeof header + params.length + text.length, variables.data, variables.length);
            entry = ta_linked_build(state, &(ta_linked_source){{spare, key_length}, params, text, variables, arity, debug, (uint8_t)kind});
            ta_linked_release(state, spare, key_length);
        } else {
            uint8_t *key = heap->data + heap->used;
            ta_copy(key, header, sizeof header);
            ta_copy(key + sizeof header, params.data, params.length);
            ta_copy(key + sizeof header + params.length, text.data, text.length);
            ta_copy(key + sizeof header + params.length + text.length, variables.data, variables.length);
            entry = ta_linked_build(state, &(ta_linked_source){{key, key_length}, params, text, variables, arity, debug, (uint8_t)kind});
        }
        if (!entry) return false;
        /* The lowering of the code the source made, which only the build knows: charged now, the run
         * ending spent when it is above the fuel left. */
        size_t code = entry->module->bc_records.length;
        uint64_t lowered = code > TA_LINKED_BASE_CODE ? TA_LINKED_FUEL_PER_CODE_BYTE * (uint64_t)(code - TA_LINKED_BASE_CODE) : 0;
        *fuel = lowered > *fuel ? 0 : *fuel - lowered;
    }
    if (cache_vet && !ta_compile_vet_record(state, entry, realm)) return false;
    if (realm != caller && !ta_guest_realm_switch(state, realm)) return false;
    ta_linked_instance *instance = ta_linked_instance_for(state, entry);
    if (!instance) return state->hot.status == TA_TINYSCRIPT_UNSUPPORTED ? false : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* Eval code's and a Script's main return their completion value, which the program takes as it is
     * (evaluateScript's caller takes undefined). */
    bool completion = dynamic && ((uint32_t)word.number & TA_LINKED_WORD_COMPLETION) != 0;
    bool constructed = dynamic && ((uint32_t)word.number & TA_LINKED_WORD_NEW_TARGET) != 0;
    ta_frame *bridge = ta_push_bridge(state, state->hot.value_count, (ta_binary64){.bits = constructed ?
        TA_LINKED_BOX_CONSTRUCTED + ta_dynamic_native(kind) : kind == TA_LINKED_KIND_EVAL ? 0 :
        kind == TA_LINKED_KIND_DIRECT_EVAL ? TA_LINKED_BOX_DIRECT :
        kind == TA_LINKED_KIND_SCRIPT || kind == TA_LINKED_KIND_EVALUATION || kind == TA_LINKED_KIND_MODULE ?
            (completion ? 0 : TA_LINKED_BOX_SCRIPT) :
        TA_LINKED_BOX_FUNCTION});
    if (!bridge) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    bridge->truth_result = truth_result;
    bridge->guest_realm = (uint16_t)caller; /* Its exit gives the caller's realm back. */
    state->session.module = &instance->module;
    if (state->external_linked_call)
        return state->external_linked_call(state, (uint32_t)(entry->main - entry->module->functions));
    if (!ta_start_frame(state, entry->main)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* Function, AsyncFunction, GeneratorFunction and AsyncGeneratorFunction, called or constructed
 * (CreateDynamicFunction, 20.2.1.1.1): every argument but the last converted to a string and joined
 * with commas, the parameters; the last converted, the body; then compiled as compile does, with the
 * kind between them. A conversion that would run guest code refuses (ta_value_string). */
bool ta_dynamic_function(ta_tinyscript_executor *state, const ta_dynamic_call *call)
{
    uint32_t count = call->args.count, first = ta_stack_depth(state);
    for (uint32_t i = 0; i + 1 < count; ++i) {
        if (i && !ta_ascii_value(state, ta_text(","))) return false;
        if (i) ta_stack_at(state, ta_stack_depth(state) - 1)->number = ta_unpack_scalar(*ta_stack_at(state, ta_stack_depth(state) - 1));
        if (!ta_value_string(state, call->args.values[i])) return false;
    }
    if (!ta_join_text_parts(state, first)) return false;
    ta_binary64 parameters = ta_pop_slot(state);
    ta_binary64 body = ta_pack_value(TA_STRING, (double)INT32_MIN);
    if (count) {
        if (!ta_value_string(state, call->args.values[count - 1])) return false;
        body = ta_pack_value(TA_STRING, ta_pop(state));
    }
    state->hot.value_count = call->base;
    /* The new target waits below the operands for the function the compile makes (TA_LINKED_BOX_CONSTRUCTED). */
    uint32_t word = call->kind + (call->truth_result ? 256u : 0u) + (call->new_target.bits ? TA_LINKED_WORD_NEW_TARGET : 0u);
    if ((call->new_target.bits && !ta_push_slot(state, call->new_target)) ||
        !ta_push_slot(state, parameters) || !ta_push(state, word) || !ta_push_slot(state, body))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

/* tinyscript:compiler's evaluateScript (ScriptEvaluation, 16.1.6): source, a string, compiled as a Script
 * in the caller's realm, its declarations instantiated as GlobalDeclarationInstantiation does (16.1.7)
 * and its statements run; the result is undefined, not the Script's completion value. */
bool ta_evaluate_script(ta_tinyscript_executor *state, const ta_dynamic_call *call)
{
    ta_binary64 source = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = call->base;
    if (ta_tag_kind(source.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "evaluateScript takes a string");
    if (!ta_push_slot(state, ta_pack_value(TA_STRING, (double)INT32_MIN)) ||
        !ta_push(state, TA_LINKED_KIND_SCRIPT + (call->truth_result ? 256u : 0u)) || !ta_push_slot(state, source))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

/* A field of createRealm's record, named by its ASCII text. */
typedef struct { const char *name; ta_binary64 value; } ta_realm_field;

static bool ta_realm_record_field(ta_tinyscript_executor *state, uint32_t record, ta_realm_field field)
{
    ta_map_pair pair = {.value = field.value.bits};
    if (!ta_ascii_value(state, ta_text(field.name)) || !ta_property_key(state, ta_pop_slot(state), &pair.key)) return false;
    ta_record *writable = ta_writable_record(state, ta_record_at(state, record));
    return writable ? ta_put_data_field(state, writable, &pair) : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

bool ta_guest_realm_open(ta_tinyscript_executor *state, uint32_t *realm)
{
    if (!state->compile_cache_bytes || !state->allocator.allocate)
        return ta_unsupported(state, "creating a realm without an executor allocator and compile_cache_bytes");
    if (!ta_linked_open(state)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_guest_realm_create(state, realm);
}

/* tinyscript:compiler's createRealm (test262's $262.createRealm): a new guest realm, as the record
 * {global, evalScript}, its evalScript a built-in closure over REALM_EVAL_SCRIPT whose receiver is the
 * realm's index. */
bool ta_create_realm(ta_tinyscript_executor *state, const ta_dynamic_call *call)
{
    state->hot.value_count = call->base;
    uint32_t realm;
    if (!ta_guest_realm_open(state, &realm)) return false;
    uint32_t global = ta_guest_realm_well_known(state, (ta_guest_realm_query){realm, TA_WELL_KNOWN_GLOBAL_OBJECT});
    if (!global || !ta_new_record(state, ta_object_prototype(state), NULL)) return global ? false : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t record = (uint32_t)ta_pop(state);
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, record)) ||
        !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_REALM_EVAL_SCRIPT, ta_pack_value(TA_NUMBER, realm), 1}))
        return false;
    ta_binary64 evaluate = ta_pop_slot(state);
    if (!ta_realm_record_field(state, record, (ta_realm_field){"global", ta_pack_value(TA_RECORD, global)}) ||
        !ta_realm_record_field(state, record, (ta_realm_field){"evalScript", evaluate}))
        return false;
    return !call->truth_result || ta_boolean_result(state);
}

/* A guest realm's evalScript: source compiled as a Script in the realm its receiver names
 * (call->kind), as evaluateScript compiles one in the caller's; its result is the Script's
 * completion value, as test262's $262.evalScript gives it. */
bool ta_realm_eval_script(ta_tinyscript_executor *state, const ta_dynamic_call *call)
{
    ta_binary64 source = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = call->base;
    if (ta_tag_kind(source.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "evalScript takes a string");
    uint32_t word = TA_LINKED_KIND_SCRIPT + TA_LINKED_WORD_COMPLETION + (call->truth_result ? 256u : 0u) + ((call->kind + 1u) << 16);
    if (!ta_push_slot(state, ta_pack_value(TA_STRING, (double)INT32_MIN)) || !ta_push(state, word) || !ta_push_slot(state, source))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

bool ta_guest_realm_eval(ta_tinyscript_executor *state, const ta_guest_eval *eval)
{
    uint32_t kind = eval->module ? TA_LINKED_KIND_MODULE : TA_LINKED_KIND_EVALUATION;
    uint32_t word = kind + TA_LINKED_WORD_COMPLETION + ((eval->realm + 1u) << 16);
    ta_binary64 source = eval->source;
    if (!ta_push_slot(state, ta_pack_value(TA_STRING, (double)INT32_MIN)) || !ta_push(state, word) || !ta_push_slot(state, source))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

/* Indirect eval (PerformEval, 19.2.1.1, strict): a value that is not a string is the result as it
 * is; a string is compiled as eval code, whose main returns its completion value. */
bool ta_indirect_eval(ta_tinyscript_executor *state, const ta_dynamic_call *call)
{
    ta_binary64 source = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = call->base;
    if (ta_tag_kind(source.bits) != TA_STRING)
        return ta_push_slot(state, source) && (!call->truth_result || ta_boolean_result(state));
    ta_eval_shortcut shortcut = {.source = source, .truth_result = call->truth_result};
    /* With compiler.allow, every string compiles, so the host is asked about every eval (19.2.1.1). */
    bool shortcut_ran = !(state->vet_compile && state->compile_cache_bytes) && ta_eval_shortcut_run(state, &shortcut);
    if (shortcut.done) return shortcut_ran;
    if (!ta_push_slot(state, ta_pack_value(TA_STRING, (double)INT32_MIN)) ||
        !ta_push(state, TA_LINKED_KIND_EVAL + (call->truth_result ? 256u : 0u)) || !ta_push_slot(state, source))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_compile_source(state, false);
}

uint32_t ta_dynamic_kind(uint32_t native)
{
    return native == TA_NATIVE_GLOBAL_FUNCTION ? TA_LINKED_KIND_CREATED : native == TA_NATIVE_ASYNC_FUNCTION ? TA_LINKED_KIND_ASYNC :
        native == TA_NATIVE_GENERATOR_FUNCTION ? TA_LINKED_KIND_GENERATOR :
        native == TA_NATIVE_ASYNC_GENERATOR_FUNCTION ? TA_LINKED_KIND_ASYNC_GENERATOR : 0;
}

bool ta_linked_resume(ta_tinyscript_executor *state)
{
    return ta_compile_source(state, true);
}

bool ta_linked_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_COMPILE_SOURCE) return ta_compile_source(state, false);
    if (!state->session.module->linked && state->session.module != &ta_builtins_module) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return intrinsic == TA_INTRINSIC_LINKED_FUNCTION ? ta_linked_closure_new(state) : ta_linked_call_out(state);
}

static void ta_linked_drop(ta_tinyscript_executor *state, uint32_t index)
{
    ta_linked_cache *cache = state->linked;
    ta_linked_instance *instance = cache->links[index].instance;
    cache->links[index] = cache->links[--cache->link_count];
    if (--instance->links) return;
    ta_linked_instance **at = &instance->entry->instances;
    while (*at != instance) at = &(*at)->next;
    *at = instance->next;
    ta_zero(state->hot.namespace_reads, sizeof state->hot.namespace_reads);
    /* The program's answers may name its module and its code's sites, which another instance's take. */
    ta_new_program_epoch(state);
    if (state->external_unlink) state->external_unlink(state, &instance->module);
    ta_linked_release(state, instance, sizeof *instance);
}

void ta_linked_collecting(const ta_tinyscript_executor *state, ta_heap *heap)
{
    ta_linked_cache *cache = state->linked;
    for (uint32_t i = 0; i < cache->range_count; ++i) cache->ranges[i].seen = false;
    heap->literals = cache->ranges;
    heap->literal_count = cache->range_count;
}

/* An instance the session keeps, and how many of its links remain unseen after it. */
static void ta_linked_keep(ta_linked_instance *instance, uint32_t *unseen)
{
    if (instance->seen) return;
    instance->seen = true;
    *unseen -= instance->session_links;
}

static void ta_linked_mark_module(const ta_tinyscript_module *module, uint32_t *unseen)
{
    if (module && module->linked) ta_linked_keep((ta_linked_instance *)(uintptr_t)module, unseen);
}

/* After a collection that traced the session's values (ta_linked_collecting): the session keeps an
 * instance a live closure runs in, one a frame runs or a bridge returns to, and one whose entry's
 * literals a value holds. Nothing else pins it: a number never does. */
void ta_linked_collected(ta_tinyscript_executor *state)
{
    ta_linked_cache *cache = state->linked;
    const ta_tinyscript_invocation *session = state->current;
    const ta_tinyscript_module *program = state->session.program;
    for (uint32_t i = 0; i < cache->link_count; ++i) {
        cache->links[i].instance->seen = false;
        cache->links[i].instance->session_links = 0;
    }
    /* The scans stop once each of the session's links names an instance found. */
    uint32_t unseen = 0;
    for (uint32_t i = 0; i < cache->link_count; ++i) {
        if (cache->links[i].session != session) continue;
        ++cache->links[i].instance->session_links;
        ++unseen;
    }
    ta_linked_mark_module(state->session.module, &unseen);
    for (uint32_t i = 0; unseen && i < state->session.frame_count; ++i)
        if (ta_frame_at(state, i)->function == &ta_bridge_function)
            ta_linked_mark_module((const ta_tinyscript_module *)(uintptr_t)ta_frame_at(state, i)->locals[0].bits, &unseen);
    for (uint32_t id = 1; unseen && id <= state->hot.object_count; ++id) {
        const ta_object *object = &state->hot.objects[-(ptrdiff_t)id];
        ta_linked_instance *instance = object->kind == TA_OBJECT_CLOSURE ? ta_linked_closure_instance(object->value.closure) : NULL;
        if (instance) ta_linked_keep(instance, &unseen);
    }
    for (ta_linked_entry *entry = unseen ? cache->entries : NULL; entry; entry = entry->next) {
        const ta_heap_literal_range *range = ta_linked_range(cache, entry->literal_base);
        if (!range || !range->seen) continue;
        for (ta_linked_instance *instance = entry->instances; instance; instance = instance->next)
            if (instance->program == program) ta_linked_keep(instance, &unseen);
    }
    for (uint32_t i = unseen ? cache->link_count : 0; i; --i)
        if (cache->links[i - 1].session == session && !cache->links[i - 1].instance->seen) ta_linked_drop(state, i - 1);
    ta_linked_trim(state, 0);
}

/* The index-th instance the running session links, in the cache's order of links; false past the
 * last. A session links each instance once (ta_linked_instance_for). */
bool ta_linked_bundle_at(const ta_tinyscript_executor *state, uint32_t index, ta_linked_bundle *bundle)
{
    const ta_linked_cache *cache = state->linked;
    for (uint32_t i = 0; cache && i < cache->link_count; ++i) {
        if (cache->links[i].session != state->current || index--) continue;
        const ta_linked_instance *instance = cache->links[i].instance;
        const ta_linked_entry *entry = instance->entry;
        *bundle = (ta_linked_bundle){.module = &instance->module, .key = entry->key, .image = entry->image,
            .literal_base = entry->literal_base, .data_length = (uint32_t)entry->module->data.length,
            .first_line_shift = entry->first_line_shift, .guest_realm = instance->guest_realm,
            .function_count = entry->module->function_count};
        return true;
    }
    return false;
}

/* Whether a range of literal references is free in the cache: no entry's overlaps it. */
static bool ta_linked_range_free(const ta_linked_cache *cache, uint32_t base, uint32_t length)
{
    uint32_t end = base + ((length + 7u) & ~7u) + (length ? 0u : 8u);
    if (base < TA_LINKED_BASE || end > TA_LINKED_RANGE_END || end <= base) return false;
    for (uint32_t i = 0; i < cache->range_count; ++i) {
        uint32_t length_i = cache->ranges[i].length;
        uint32_t other = cache->ranges[i].base, other_end = other + ((length_i + 7u) & ~7u) + (length_i ? 0u : 8u);
        if (base < other_end && other < end) return false;
    }
    return true;
}

/* An entry made from a bundled image at the base it was compiled for, which no entry of the cache
 * holds: prepared again, never compiled. LIMIT when there is no room; INVALID for an image this build
 * does not prepare as the offload's did. */
static ta_tinyscript_status ta_linked_place(ta_tinyscript_executor *state, const ta_linked_bundle *bundle, ta_linked_entry **placed)
{
    ta_linked_cache *cache = state->linked;
    size_t header = (sizeof(ta_linked_entry) + 7u) & ~(size_t)7u;
    size_t prefix = header + ((bundle->key.length + 7u) & ~(size_t)7u) + ((bundle->image.length + 7u) & ~(size_t)7u);
    for (size_t estimate = (bundle->image.length * 16u + 16384u + 7u) & ~(size_t)7u; estimate <= TA_LINKED_BUNDLE_WORKSPACE;
         estimate *= 4) {
        size_t total = prefix + estimate + ta_linked_decoding_room(bundle->image) + TA_LINKED_PREPARE_SLACK;
        ta_linked_trim(state, total);
        ta_linked_entry *entry = ta_linked_reserve_range(state) ? ta_linked_allocate(state, total) : NULL;
        if (!entry) return TA_TINYSCRIPT_LIMIT;
        uint8_t *place = (uint8_t *)entry + header;
        ta_bytes key = ta_carve(&place, bundle->key.length), image = ta_carve(&place, bundle->image.length);
        ta_copy((uint8_t *)key.data, bundle->key.data, key.length);
        ta_copy((uint8_t *)image.data, bundle->image.data, image.length);
        ta_prepare_call call = {.request = &(ta_tinyscript_prepare_request){.image = image,
            .workspace = {place, total - (size_t)(place - (uint8_t *)entry), 0}},
            .result = &(ta_tinyscript_prepare_result){0}, .linked = true};
        ta_tinyscript_status status = ta_prepare_module(&call);
        if (status != TA_TINYSCRIPT_OK) {
            ta_linked_release(state, entry, total);
            if (status == TA_TINYSCRIPT_LIMIT) continue;
            return TA_TINYSCRIPT_INVALID;
        }
        ta_tinyscript_module *prepared = call.result->module;
        if (prepared->data.length != bundle->data_length || prepared->function_count != bundle->function_count ||
            !ta_find_export(prepared, ta_text("main"))) {
            ta_linked_release(state, entry, total);
            return TA_TINYSCRIPT_INVALID;
        }
        ta_link_imports(prepared);
        *entry = (ta_linked_entry){.next = cache->entries, .bytes = total, .key = key, .image = image, .module = prepared,
            .main = ta_find_export(prepared, ta_text("main")), .literal_base = bundle->literal_base,
            .first_line_shift = bundle->first_line_shift, .serial = ++cache->serial};
        /* Its range among the others, which ascend; the next compile starts past every one. */
        uint32_t at = cache->range_count;
        while (at && cache->ranges[at - 1].base > bundle->literal_base) {
            cache->ranges[at] = cache->ranges[at - 1];
            --at;
        }
        cache->ranges[at] = (ta_heap_literal_range){bundle->literal_base, bundle->data_length, false};
        ++cache->range_count;
        uint32_t end = bundle->literal_base + ((bundle->data_length + 7u) & ~7u) + (bundle->data_length ? 0u : 8u);
        if (cache->next_base < end) cache->next_base = end;
        cache->entries = entry;
        cache->bytes += total;
        *placed = entry;
        return TA_TINYSCRIPT_OK;
    }
    return TA_TINYSCRIPT_LIMIT;
}

/* The entry of a bundled image on this executor: the cache's of the same key, the image placed at
 * its own base when that range is free, or else compiled again from the key at the next base. */
static ta_tinyscript_status ta_linked_entry_for(ta_tinyscript_executor *state, const ta_linked_bundle *bundle, ta_linked_entry **found)
{
    ta_linked_cache *cache = state->linked;
    for (ta_linked_entry *entry = cache->entries; entry; entry = entry->next)
        if (ta_equal(entry->key, bundle->key)) {
            *found = entry;
            return entry->module->data.length == bundle->data_length && entry->module->function_count == bundle->function_count ?
                TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
        }
    if (ta_linked_range_free(cache, bundle->literal_base, bundle->data_length)) return ta_linked_place(state, bundle, found);
    /* The key: the kind (with the debug bit), the version, the arity and the parameters' length, then
     * the parameters, the body and the program's session-variable records. */
    ta_bytes key = bundle->key;
    if (key.length < TA_LINKED_KEY_HEADER || key.data[1] != TA_LINKED_VERSION) return TA_TINYSCRIPT_INVALID;
    uint32_t params = (uint32_t)key.data[3] | (uint32_t)key.data[4] << 8 | (uint32_t)key.data[5] << 16 | (uint32_t)key.data[6] << 24;
    ta_bytes variables = state->session.program->session_variable_records;
    if (params > key.length - TA_LINKED_KEY_HEADER || variables.length > key.length - TA_LINKED_KEY_HEADER - params)
        return TA_TINYSCRIPT_INVALID;
    size_t body = key.length - TA_LINKED_KEY_HEADER - params - variables.length;
    /* A compile that fails says why in the session's status, which the reload sets after. */
    state->hot.status = TA_TINYSCRIPT_OK;
    ta_linked_entry *entry = ta_linked_build(state, &(ta_linked_source){key,
        {key.data + TA_LINKED_KEY_HEADER, params}, {key.data + TA_LINKED_KEY_HEADER + params, body}, variables,
        key.data[2], (key.data[0] & TA_LINKED_KIND_DEBUG) != 0, (uint8_t)(key.data[0] & ~TA_LINKED_KIND_DEBUG)});
    if (!entry) return state->hot.status == TA_TINYSCRIPT_LIMIT ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID;
    /* Another build compiles it otherwise: the runtime ABI hash should have said so. */
    if (entry->module->data.length != bundle->data_length || entry->module->function_count != bundle->function_count)
        return TA_TINYSCRIPT_INVALID;
    *found = entry;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_linked_restore(ta_tinyscript_executor *state, const ta_linked_bundle *bundle, ta_linked_restored *restored)
{
    ta_tinyscript_status status = ta_linked_ready(state);
    ta_linked_entry *entry = NULL;
    if (status == TA_TINYSCRIPT_OK) status = ta_linked_entry_for(state, bundle, &entry);
    if (status != TA_TINYSCRIPT_OK) return status;
    uint16_t realm = state->session.guest_realm;
    state->session.guest_realm = bundle->guest_realm;
    ta_linked_instance *instance = ta_linked_instance_for(state, entry);
    state->session.guest_realm = realm;
    if (!instance) return TA_TINYSCRIPT_LIMIT;
    *restored = (ta_linked_restored){&instance->module, entry->literal_base};
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_linked_ready(ta_tinyscript_executor *state)
{
    if (!state->compile_cache_bytes || !state->allocator.allocate) return TA_TINYSCRIPT_INVALID;
    return ta_linked_open(state) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
}

ta_linked_mark ta_linked_reload_begin(ta_tinyscript_executor *state)
{
    ta_linked_cache *cache = state->linked;
    if (!cache) return (ta_linked_mark){0};
    cache->kept = cache->serial;
    return (ta_linked_mark){cache->serial, cache->next_base, true, cache->compiler_space != NULL};
}

void ta_linked_reload_end(ta_tinyscript_executor *state, ta_linked_mark mark, bool kept)
{
    ta_linked_cache *cache = state->linked;
    if (!cache) return;
    cache->kept = 0;
    if (!kept) {
        bool every = true;
        for (ta_linked_entry **at = &cache->entries; *at;) {
            ta_linked_entry *entry = *at;
            if (entry->serial <= mark.serial || entry->instances) {
                every = every && entry->serial <= mark.serial;
                at = &entry->next;
                continue;
            }
            *at = entry->next;
            cache->bytes -= entry->bytes;
            ta_linked_evict(state, entry);
        }
        if (every && mark.opened) cache->next_base = mark.next_base;
        if (!mark.compiler && cache->compiler_space) {
            ta_linked_release(state, cache->compiler_space, cache->compiler_bytes);
            cache->compiler_space = NULL;
            cache->compiler_bytes = 0;
            cache->compiler = NULL;
        }
        /* The entries it had are as they were: trimming them is a reload's that is kept. */
        if (!mark.opened && !cache->link_count && !cache->entries) ta_linked_close(state);
        return;
    }
    ta_linked_trim(state, 0);
}

void ta_linked_forget(ta_tinyscript_executor *executor, const ta_tinyscript_invocation *session)
{
    for (uint32_t i = executor->linked->link_count; i; --i)
        if (executor->linked->links[i - 1].session == session) ta_linked_drop(executor, i - 1);
}

void ta_linked_close(ta_tinyscript_executor *executor)
{
    ta_linked_cache *cache = executor->linked;
    while (cache->link_count) ta_linked_drop(executor, cache->link_count - 1);
    if (cache->links) ta_linked_release(executor, cache->links, cache->link_capacity * sizeof *cache->links);
    if (cache->ranges) ta_linked_release(executor, cache->ranges, cache->range_capacity * sizeof *cache->ranges);
    while (cache->entries) {
        ta_linked_entry *entry = cache->entries;
        cache->entries = entry->next;
        ta_linked_release(executor, entry, entry->bytes);
    }
    if (cache->compiler_space) ta_linked_release(executor, cache->compiler_space, cache->compiler_bytes);
    executor->linked = NULL;
    ta_linked_release(executor, cache, sizeof *cache);
}
