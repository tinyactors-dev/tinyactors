/* The TypeScript parser's entries in tinyscript-runtime.wasm, on tinyparse's VM: the generated
 * parser is one function too large for the WebAssembly backend to compile within a build machine's
 * memory, so at its first use the runtime compiles the grammar from its schemes, which the build
 * embeds (generate-parser --schemes), and parses with tinyparse_finish, which builds the tree the
 * generated parser builds. (A packed grammar would not do: its image holds the packing build's
 * structure sizes, which a wasm32 load refuses.) TypeScript compiled at run time is the library's
 * visitors (Array.prototype.ts). */
#include "tinyparse.h"

#include <stddef.h>
#include <stdint.h>

tinyparse_string ta_typescript_scheme(unsigned index);
tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result typescript_run(tinyparse_parser *parser);
/* tinyparse's own (src/internal.h), which the generated parsers' tables come from: it fills every
 * cache a parse would otherwise fill lazily, so a parse writes nothing to the grammar. */
tinyparse_result tp_grammar_freeze(tinyparse_engine *engine, tinyparse_grammar *grammar);

/* The compiled and frozen grammar takes about 4 MiB; the engine grows past this if it must. */
static const size_t TA_TYPESCRIPT_GRANT = (size_t)4 << 20;
static const size_t TA_TYPESCRIPT_PAGE = 65536;
enum { TA_SCHEME_JAVASCRIPT, TA_SCHEME_TYPESCRIPT, TA_SCHEME_EXTENSION };

/* The grammar, compiled once in an engine of its own, whose memory outlives every compiler's
 * engine, and frozen there: a parse otherwise fills the grammar's caches from its parser's engine,
 * which a compiler resets. A parser of any engine then reads it. */
static tinyparse_grammar *ta_typescript_grammar;

static void *ta_typescript_pages(size_t bytes, size_t *got)
{
    size_t pages = (bytes + TA_TYPESCRIPT_PAGE - 1) / TA_TYPESCRIPT_PAGE;
    size_t old = __builtin_wasm_memory_grow(0, pages);
    if (old == SIZE_MAX) return NULL;
    *got = pages * TA_TYPESCRIPT_PAGE;
    return (void *)(old * TA_TYPESCRIPT_PAGE);
}

static void *ta_typescript_grow(void *user, size_t need, size_t *got)
{
    (void)user;
    return ta_typescript_pages(need, got);
}

static int ta_scheme_named(tinyparse_string name, const char *text)
{
    uint32_t length = 0;
    while (text[length] && length < name.length && name.pointer[length] == (uint8_t)text[length]) ++length;
    return length == name.length && text[length] == 0;
}

/* The schemes the extension composes: std.javascript and std.typescript. */
static tinyparse_result ta_typescript_resolve(void *context, tinyparse_string name, tinyparse_source *out)
{
    (void)context;
    if (ta_scheme_named(name, "std.javascript")) out->bytes = ta_typescript_scheme(TA_SCHEME_JAVASCRIPT);
    else if (ta_scheme_named(name, "std.typescript")) out->bytes = ta_typescript_scheme(TA_SCHEME_TYPESCRIPT);
    else return TINYPARSE_INVALID;
    return TINYPARSE_OK;
}

static tinyparse_result ta_typescript_compile(void)
{
    size_t size = 0;
    void *base = ta_typescript_pages(TA_TYPESCRIPT_GRANT, &size);
    tinyparse_engine *own = base == NULL ? NULL : tinyparse_open((tinyparse_configuration){
        .memory = {.base = base, .size = size, .grow = ta_typescript_grow}});
    if (own == NULL) return TINYPARSE_OUT_OF_MEMORY;
    static const uint8_t types[] = "types";
    tinyparse_grammar *grammar = NULL;
    tinyparse_result result = tinyparse_set_module_resolver(own, ta_typescript_resolve, NULL);
    if (result == TINYPARSE_OK) result = tinyparse_set_param(own, (tinyparse_string){types, sizeof types - 1}, 1);
    if (result == TINYPARSE_OK)
        result = tinyparse_compile_scheme(own, (tinyparse_source){.bytes = ta_typescript_scheme(TA_SCHEME_EXTENSION)}, &grammar);
    if (result == TINYPARSE_OK) result = tp_grammar_freeze(own, grammar);
    if (result == TINYPARSE_OK) ta_typescript_grammar = grammar;
    return result;
}

tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar)
{
    if (engine == NULL || grammar == NULL) return TINYPARSE_INVALID;
    tinyparse_result result = ta_typescript_grammar ? TINYPARSE_OK : ta_typescript_compile();
    *grammar = ta_typescript_grammar;
    return result;
}

tinyparse_result typescript_run(tinyparse_parser *parser)
{
    return parser == NULL ? TINYPARSE_INVALID : tinyparse_finish(parser);
}
