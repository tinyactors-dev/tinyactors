/* Modules: source resolution, imports, the host module and module bindings. */
#include "compiler-internal.h"
#include "lower-tree.h"

static bool ta_typescript_name(ta_bytes name);

static bool ta_relative_path(ta_bytes path)
{
    size_t start = 0;
    for (size_t index = 0; index <= path.length; ++index) {
        uint8_t byte = index == path.length ? '/' : path.data[index];
        if (byte == '/') {
            ta_bytes part = {path.data + start, index - start};
            if (part.length == 0 || ta_equal(part, ta_text(".")) || ta_equal(part, ta_text(".."))) return false;
            start = index + 1;
        } else if (byte < 32 || byte == '\\' || byte == ':') return false;
    }
    return true;
}


/* A path to resolve; dynamic: an import()'s, whose source the request lacks is no failure here (it rejects). */
typedef struct { ta_bytes folder, relative; uint32_t offset; bool dynamic; } ta_source_path;

/* ta_import_source's answer for an import()'s source the request does not have. */
static const uint32_t TA_SOURCE_MISSING = UINT32_MAX - 1;

static ta_place ta_reader_place(const ta_module_reader *reader, uint32_t offset)
{
    return ta_tree_place(reader->compilation, reader->tree, offset);
}

/* Whether a source's package (its nearest package.json) has "type": "module" (imports.c, below). */
static bool ta_module_typed(void *context, uint32_t index);

static bool ta_commonjs_read(const ta_module_reader *reader, uint32_t index);
static ta_source_shift *ta_commonjs_shift(const ta_module_reader *reader, uint32_t index);
static bool ta_commonjs_reexported(void *context, uint32_t index, ta_commonjs_reexport *reexport);

static uint32_t ta_resolve_source(const ta_module_reader *reader, ta_source_path source)
{
    ta_compilation *compilation = reader->compilation;
    ta_bytes folder = source.folder, relative = source.relative;
    if (!ta_can_lookup(compilation) || !ta_relative_path(relative) ||
        (folder.length != 0 && !ta_relative_path((ta_bytes){folder.data, folder.length - 1}))) return UINT32_MAX;
    uint8_t *path = NULL;
    if (ta_reserve_sources(compilation, reader->program, compilation->source_count + 1) && folder.length <= SIZE_MAX - relative.length)
        path = ta_allocate(&compilation->arena, folder.length + relative.length, 1);
    if (path == NULL) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"module workspace exhausted", reader->tree->source, source.offset, {0}});
        return UINT32_MAX;
    }
    ta_copy(path, folder.data, folder.length);
    ta_copy(path + folder.length, relative.data, relative.length);
    ta_bytes name = {path, folder.length + relative.length};
    ta_bytes text = {0};
    ta_tinyscript_status status = ta_read_file(compilation, name, &text);
    if (status == TA_TINYSCRIPT_INVALID && source.dynamic) return TA_SOURCE_MISSING;
    if (status != TA_TINYSCRIPT_OK || (text.length != 0 && text.data == NULL) || text.length > UINT32_MAX) {
        ta_fail(compilation, status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_INVALID : status,
                (ta_tinyscript_diagnostic){"could not resolve imported source", reader->tree->source, source.offset, {0}});
        return UINT32_MAX;
    }
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){name, text};
    return ta_commonjs_read(reader, index) ? index : UINT32_MAX;
}

/* A CommonJS module is compiled as its wrapper (d-commonjs-interop): the source's text becomes the
 * wrapper's, and its diagnostics and positions are shifted back into the original. */
static bool ta_commonjs_read(const ta_module_reader *reader, uint32_t index)
{
    ta_compilation *compilation = reader->compilation;
    const ta_tinyscript_source read = compilation->sources[index];
    ta_commonjs_result wrapped;
    ta_commonjs_source source = {read.name, read.text, index, ta_module_typed, ta_commonjs_reexported, (void *)reader};
    if (!ta_commonjs_wrap(compilation, &source, &wrapped)) return false;
    if (!wrapped.commonjs) return true;
    /* Its entry, made already when a re-export of it was resolved while it was wrapped. */
    ta_source_shift *shift = ta_commonjs_shift(reader, index);
    if (shift == NULL) return false;
    *shift = (ta_source_shift){shift->next, index, wrapped.shift, wrapped.names, wrapped.name_count};
    /* Read again: resolving a re-export reads sources, which may move the table. */
    compilation->sources[index].text = wrapped.text;
    return true;
}

/* The source's entry among the compilation's shifts, made (shift 1, no names yet) when it has none. */
static ta_source_shift *ta_commonjs_shift(const ta_module_reader *reader, uint32_t index)
{
    ta_compilation *compilation = reader->compilation;
    for (ta_source_shift *shift = compilation->shifts; shift != NULL; shift = shift->next)
        if (shift->source == index) return shift;
    ta_source_shift *shift = ta_allocate(&compilation->arena, sizeof *shift, _Alignof(ta_source_shift));
    if (shift == NULL) {
        ta_place place = ta_reader_place(reader, reader->offset);
        return ta_limit(&place, "module workspace exhausted"), NULL;
    }
    *shift = (ta_source_shift){compilation->shifts, index, 1, NULL, 0};
    compilation->shifts = shift;
    return shift;
}

/* module.exports = require(specifier) in the CommonJS source being wrapped: the module it names,
 * resolved as a require of that source's is (which reads and wraps it first), and when that one is
 * CommonJS, its named exports, as Node's cjs-module-lexer follows re-exports. */
static bool ta_commonjs_reexported(void *context, uint32_t index, ta_commonjs_reexport *reexport)
{
    const ta_module_reader *importer = context;
    ta_compilation *compilation = importer->compilation;
    /* The source resolves its requires as CommonJS (ta_import_path) while it is wrapped. */
    if (ta_commonjs_shift(importer, index) == NULL) return false;
    ta_source_tree tree = {NULL, compilation->sources[index].text, index, importer->program->sources[index]};
    const ta_module_reader reader = {compilation, &tree, importer->program, reexport->offset};
    uint32_t target = ta_import_path(&reader, (ta_specifier){reexport->specifier, reexport->offset}, false);
    if (compilation->status != TA_TINYSCRIPT_OK) return false;
    reexport->commonjs = false;
    reexport->target = target;
    for (const ta_source_shift *shift = compilation->shifts; target != UINT32_MAX && shift != NULL; shift = shift->next)
        if (shift->source == target) {
            /* One still being wrapped (a cycle) has no names yet, as Node's lexer finds none. */
            *reexport = (ta_commonjs_reexport){reexport->specifier, reexport->offset, shift->names, shift->name_count, true, target};
            break;
        }
    return true;
}

bool ta_commonjs_supplied(ta_compilation *compilation, ta_program *program, uint32_t index)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    for (uint32_t k = 0; k < request->script_count; ++k)
        if (request->scripts[k].source == index) return true;
    ta_source_tree tree = {NULL, compilation->sources[index].text, index, program->sources[index]};
    return ta_commonjs_read(&(ta_module_reader){compilation, &tree, program, 0}, index);
}

/* The source at folder + relative: one already read, else the request's. */
static uint32_t ta_read_source(const ta_module_reader *reader, ta_source_path path)
{
    const ta_compilation *compilation = reader->compilation;
    const ta_tinyscript_compile_request *request = compilation->request;
    ta_bytes base = path.folder, relative = path.relative;
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        ta_bytes name = compilation->sources[index].name;
        bool script = false;
        for (uint32_t i = 0; i < request->script_count; ++i) script |= request->scripts[i].source == index;
        /* A Script's file imported is a module of its own, read again (16.2.1.7, a Source Text
         * Module Record of the same text), as the module whose name it has. */
        if (!script && name.length == base.length + relative.length && ta_equal((ta_bytes){name.data, base.length}, base) &&
            ta_equal((ta_bytes){name.data + base.length, relative.length}, relative)) return index;
    }
    return ta_resolve_source(reader, path);
}

/* A relative specifier from a TypeScript source, as tsc's moduleResolution "bundler" reads it
 * (d-typescript-specifiers): without an extension it tries .ts, .js, /index.ts and /index.js; a .js
 * whose file is missing tries the same name with .ts; any other is exact. */
static uint32_t ta_typescript_specifier(const ta_module_reader *reader, ta_source_path wanted)
{
    ta_bytes relative = wanted.relative;
    size_t last = relative.length;
    while (last != 0 && relative.data[last - 1] != '/') --last;
    bool dotted = false;
    for (size_t i = last + 1; i < relative.length; ++i) dotted = dotted || relative.data[i] == '.';
    bool javascript = relative.length > 3 && ta_equal((ta_bytes){relative.data + relative.length - 3, 3}, ta_text(".js"));
    if (dotted && !javascript) return ta_read_source(reader, wanted);
    static const char *const extensionless[] = {".ts", ".js", "/index.ts", "/index.js"};
    static const char *const scripted[] = {"", ".ts"};
    const char *const *suffixes = javascript ? scripted : extensionless;
    size_t count = javascript ? 2 : 4, stem = javascript && relative.length > 3 ? relative.length - 3 : relative.length;
    for (size_t k = 0; k < count; ++k) {
        ta_bytes suffix = javascript && k == 0 ? ta_text(".js") : ta_text(suffixes[k]);
        uint8_t *name = ta_allocate(&reader->compilation->arena, stem + suffix.length, 1);
        if (!name) {
            ta_place place = ta_reader_place(reader, wanted.offset);
            return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
        }
        ta_copy(name, relative.data, stem);
        ta_copy(name + stem, suffix.data, suffix.length);
        /* Every probe but the last is quiet: a missing file is the next probe's turn. */
        ta_source_path probe = {wanted.folder, {name, stem + suffix.length}, wanted.offset, k + 1 == count ? wanted.dynamic : true};
        uint32_t source = ta_read_source(reader, probe);
        if (source != TA_SOURCE_MISSING || k + 1 == count) return source;
    }
    return UINT32_MAX;
}

/* A relative require of a CommonJS module, as Node's require resolves it: a name with an extension
 * as written, then with .js, then as a folder's index.js. */
static uint32_t ta_commonjs_specifier(const ta_module_reader *reader, ta_source_path wanted)
{
    ta_bytes relative = wanted.relative;
    size_t last = relative.length;
    while (last != 0 && relative.data[last - 1] != '/') --last;
    bool dotted = false;
    for (size_t i = last + 1; i < relative.length; ++i) dotted = dotted || relative.data[i] == '.';
    static const char *const suffixes[] = {"", ".js", "/index.js"};
    for (size_t k = dotted ? 0 : 1; k < 3; ++k) {
        ta_bytes suffix = ta_text(suffixes[k]);
        uint8_t *name = ta_allocate(&reader->compilation->arena, relative.length + suffix.length, 1);
        if (!name) {
            ta_place place = ta_reader_place(reader, wanted.offset);
            return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
        }
        ta_copy(name, relative.data, relative.length);
        ta_copy(name + relative.length, suffix.data, suffix.length);
        ta_source_path probe = {wanted.folder, {name, relative.length + suffix.length}, wanted.offset, k == 2 ? wanted.dynamic : true};
        uint32_t source = ta_read_source(reader, probe);
        if (source != TA_SOURCE_MISSING || k == 2) return source;
    }
    return UINT32_MAX;
}

/* These sources have unique addresses. Only their wrappers can emit the host and compiler
 * intrinsics. A user module may freely bind the same spellings. */
const uint8_t ta_host_source[] =
    "export function request(method:unknown,args:unknown):unknown{return exchange(method,args);}"
    /* A promise of the realm's intrinsic %Promise% (TA_PROMISE_WITH_RESOLVERS_OP = 12), whatever
     * globalThis.Promise holds, as an async function's is. */
    "export function requestAsync(method:unknown,args:unknown):unknown{"
    "const r:any=promiseOperation(12,undefined,undefined);"
    "exchangeAsync(method,args,[r.resolve,r.reject]);return r.promise;}"
    "export function notify(method:unknown,args:unknown):unknown{return notifyHost(method,args);}";
const uint8_t ta_compiler_source[] =
    "export function compile(parameters:unknown,body:unknown):unknown{return compileSource(parameters,body);}"
    "export function evaluateScript(source:unknown):unknown{return evaluateSource(source);}"
    "export function createRealm():unknown{return createRealmSource();}";

/* %AbstractModuleSource% (source phase imports, 28.4): a function that throws, called or
 * constructed, whose prototype's @@toStringTag getter answers a module source's class name; and the
 * one module source this host provides, \"<module source>\"'s (a TinyscriptModuleSource). Read only
 * by a program that imports a source phase or names the module. */
static const uint8_t ta_module_source_source[] =
    "const names=new WeakMap<object,string>();"
    "function AbstractModuleSource():any{throw new TypeError(\"%AbstractModuleSource% is not a constructor\");}"
    "Object.defineProperty(AbstractModuleSource,\"prototype\",{writable:false});"
    "const tag:any={get [Symbol.toStringTag](){return names.get(this as any);}};"
    "Object.defineProperty(AbstractModuleSource.prototype,Symbol.toStringTag,"
    "{get:Object.getOwnPropertyDescriptor(tag,Symbol.toStringTag)!.get,enumerable:false,configurable:true});"
    "export{AbstractModuleSource};"
    "const TinyscriptModuleSource=Object.create(AbstractModuleSource.prototype);"
    "export const moduleSource=Object.create(TinyscriptModuleSource);"
    "names.set(moduleSource,\"TinyscriptModuleSource\");"
    "export async function hostSource():Promise<any>{return moduleSource;}";

/* The source a module specifier (a string node) names: a builtin, a source already read, or one
 * the request resolves; UINT32_MAX for none. */
static uint32_t ta_subpath_import(const ta_module_reader *reader, ta_specifier specifier, bool dynamic);
typedef struct { ta_bytes specifier, folder; uint32_t offset; bool dynamic; } ta_bare_request;
static uint32_t ta_bare_import(const ta_module_reader *reader, const ta_bare_request *bare);

static uint32_t ta_import_source(const ta_module_reader *reader, const ta_syntax_node *specifier, bool dynamic)
{
    if (ta_node_symbol(specifier) != TA_GRAMMAR_string) return UINT32_MAX;
    return ta_import_path(reader, (ta_specifier){ta_node_text(reader->tree, specifier), ta_node_start(specifier)}, dynamic);
}

uint32_t ta_import_path(const ta_module_reader *reader, ta_specifier specifier, bool dynamic)
{
    ta_bytes path = specifier.quoted;
    if (path.length < 2) return UINT32_MAX;
    if (path.length > 2 && path.data[1] == '#') return ta_subpath_import(reader, specifier, dynamic);
    static const struct { const char *specifier, *name; const uint8_t *text; size_t length; } builtins[] = {
        {"tinyscript:host", "tinyscript:host.ts", ta_host_source, sizeof ta_host_source - 1},
        {"tinyscript:compiler", "tinyscript:compiler.ts", ta_compiler_source, sizeof ta_compiler_source - 1},
        {"tinyscript:module-source", "tinyscript:module-source.ts", ta_module_source_source, sizeof ta_module_source_source - 1},
    };
    ta_compilation *compilation = reader->compilation;
    for (unsigned k = 0; k < sizeof builtins / sizeof builtins[0]; ++k) {
        if (!ta_equal((ta_bytes){path.data + 1, path.length - 2}, ta_text(builtins[k].specifier))) continue;
        for (uint32_t i = 0; i < compilation->source_count; ++i)
            if (compilation->sources[i].text.data == builtins[k].text) return i;
        if (!ta_reserve_sources(compilation, reader->program, compilation->source_count + 1)) return UINT32_MAX;
        uint32_t source = compilation->source_count++;
        compilation->sources[source] = (ta_tinyscript_source){ta_text(builtins[k].name), {builtins[k].text, builtins[k].length}};
        return source;
    }
    /* ./name, or ../ steps up from the importer's folder first; never above the sources' root. */
    ta_bytes relative = {path.data + 1, path.length - 2};
    ta_bytes caller = compilation->sources[reader->tree->source].name;
    size_t parent = caller.length;
    while (parent != 0 && caller.data[parent - 1] != '/')
        --parent;
    if (relative.length != 0 && relative.data[0] != '.' && relative.data[0] != '/')
        return ta_bare_import(reader, &(ta_bare_request){relative, {caller.data, parent}, specifier.offset, dynamic});
    if (relative.length < 3 || relative.data[0] != '.') return UINT32_MAX;
    for (;;) {
        if (relative.length >= 2 && ta_equal((ta_bytes){relative.data, 2}, ta_text("./"))) {
            relative = (ta_bytes){relative.data + 2, relative.length - 2};
        } else if (relative.length >= 3 && ta_equal((ta_bytes){relative.data, 3}, ta_text("../"))) {
            if (parent == 0) return UINT32_MAX;
            --parent;
            while (parent != 0 && caller.data[parent - 1] != '/') --parent;
            relative = (ta_bytes){relative.data + 3, relative.length - 3};
        } else break;
    }
    if (relative.length == 0 || relative.data == path.data + 1) return UINT32_MAX;
    ta_source_path wanted = {{caller.data, parent}, relative, specifier.offset, dynamic};
    bool typescript = caller.length >= 3 && ta_equal((ta_bytes){caller.data + caller.length - 3, 3}, ta_text(".ts"));
    if (typescript) return ta_typescript_specifier(reader, wanted);
    /* A CommonJS module's require, as Node's require resolves a relative path: the file, X.js, X/index.js. */
    if (ta_source_shift_of(compilation, reader->tree->source) != 0) return ta_commonjs_specifier(reader, wanted);
    return ta_read_source(reader, wanted);
}

void ta_include_module(ta_program *program, uint32_t source)
{
    if (!program->wanted[source]) {
        program->wanted[source] = true;
        program->modules[program->module_count++] = source;
    }
}

static uint32_t ta_key_code_point(ta_bytes text, size_t *at);

/* An IdentifierName with \u escapes, as the name it spells: its code points in UTF-8, in the arena. */
static bool ta_decoded_identifier(ta_arena *arena, ta_bytes text, ta_bytes *name)
{
    /* Each escape (at least six bytes) spells at most four bytes of UTF-8. */
    uint8_t *data = ta_allocate(arena, text.length, 1);
    if (data == NULL) return false;
    size_t length = 0;
    for (size_t at = 0; at < text.length;) {
        if (text.data[at] != '\\') { data[length++] = text.data[at++]; continue; }
        uint32_t point = ta_key_code_point(text, &at) & UINT32_C(0x7fffffff);
        if (point < 0x80) data[length++] = (uint8_t)point;
        else if (point < 0x800) {
            data[length++] = (uint8_t)(0xc0 | (point >> 6));
            data[length++] = (uint8_t)(0x80 | (point & 0x3f));
        } else if (point < 0x10000) {
            data[length++] = (uint8_t)(0xe0 | (point >> 12));
            data[length++] = (uint8_t)(0x80 | ((point >> 6) & 0x3f));
            data[length++] = (uint8_t)(0x80 | (point & 0x3f));
        } else {
            data[length++] = (uint8_t)(0xf0 | (point >> 18));
            data[length++] = (uint8_t)(0x80 | ((point >> 12) & 0x3f));
            data[length++] = (uint8_t)(0x80 | ((point >> 6) & 0x3f));
            data[length++] = (uint8_t)(0x80 | (point & 0x3f));
        }
    }
    *name = (ta_bytes){data, length};
    return true;
}

/* A string literal's ModuleExportName, its escapes decoded, as UTF-8 in the compilation's arena; one
 * that is not well-formed Unicode (a lone surrogate) is an early error (16.2.1.1). */
static bool ta_export_string(const ta_module_reader *reader, ta_bytes literal, ta_bytes *name)
{
    ta_place place = ta_reader_place(reader, reader->offset);
    ta_arena *arena = &reader->compilation->arena;
    ta_buffer units = {ta_allocate(arena, literal.length * 2 + 2, 2), literal.length * 2 + 2, 0};
    if (!units.data) return ta_limit(&place, "export names exceed compilation workspace");
    if (!ta_string_decode(literal, &units)) return ta_early_error(&place, "invalid string in a module export name");
    for (size_t at = 0; at < units.length;) {
        uint32_t point = ta_next_codepoint((ta_bytes){units.data, units.length}, &at);
        if (point >= 0xd800 && point <= 0xdfff) return ta_early_error(&place, "a module export name is not well-formed Unicode");
    }
    ta_buffer bytes = {ta_allocate(arena, units.length * 2 + 1, 1), units.length * 2 + 1, 0};
    if (!bytes.data || !ta_string_utf8((ta_bytes){units.data, units.length}, &bytes))
        return ta_limit(&place, "export names exceed compilation workspace");
    *name = (ta_bytes){bytes.data, bytes.length};
    return true;
}

/* An export or import name (an import_name node): an IdentifierName, reserved words included, its
 * escapes decoded, or a string literal, its escapes decoded (ta_export_string). */
static bool ta_export_name(const ta_module_reader *reader, const ta_syntax_node *node, ta_bytes *name)
{
    ta_syntax_node inner = *node;
    ta_place place = ta_reader_place(reader, ta_node_start(node));
    if (!ta_node_first(&inner)) return ta_error(&place, "expected an export name");
    ta_bytes text = ta_node_text(reader->tree, &inner);
    if (ta_node_symbol(&inner) == TA_GRAMMAR_string && text.length >= 2) {
        for (size_t i = 1; i + 1 < text.length; ++i)
            if (text.data[i] == '\\' || text.data[i] == '"')
                return ta_export_string(&(ta_module_reader){reader->compilation, reader->tree, reader->program, ta_node_start(node)},
                    text, name);
        text = (ta_bytes){text.data + 1, text.length - 2};
    } else if (!text.length) return ta_error(&place, "expected an export name");
    else
        for (size_t i = 0; i < text.length; ++i)
            if (text.data[i] == '\\')
                return ta_decoded_identifier(&reader->compilation->arena, text, name) ||
                    ta_limit(&place, "export names exceed compilation workspace");
    *name = text;
    return true;
}

/* A contextual keyword (from, as) is written without escapes. */
static bool ta_plain_keywords(const ta_module_reader *reader, const ta_syntax_node *node)
{
    ta_syntax_node child = *node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        ta_bytes text = ta_node_text(reader->tree, &child);
        if ((symbol == TA_GRAMMAR_kw_from && !ta_equal(text, ta_text("from"))) ||
            (symbol == TA_GRAMMAR_kw_as && !ta_equal(text, ta_text("as")))) {
            ta_place place = ta_reader_place(reader, ta_node_start(&child));
            return ta_early_error(&place, "escaped contextual keyword");
        }
    }
    return true;
}

/* The next code point of an attribute key's text, its escapes decoded. */
static uint32_t ta_key_code_point(ta_bytes text, size_t *at)
{
    uint8_t byte = text.data[(*at)++];
    if (byte != '\\' || *at >= text.length) return byte;
    uint8_t escape = text.data[(*at)++];
    if (escape != 'u') return escape;
    bool braced = *at < text.length && text.data[*at] == '{';
    if (braced) ++*at;
    uint32_t value = 0;
    for (unsigned digits = 0; *at < text.length && (braced || digits < 4); ++digits) {
        uint8_t digit = text.data[*at];
        if (braced && digit == '}') { ++*at; break; }
        uint32_t nibble = digit <= '9' ? (uint32_t)(digit - '0') : (uint32_t)((digit | 0x20) - 'a' + 10);
        value = value * 16 + nibble;
        ++*at;
    }
    /* Past ASCII an escape never equals a raw UTF-8 byte. */
    return value < 0x80 ? value : value | UINT32_C(0x80000000);
}

static void ta_put(ta_buffer *text, ta_bytes bytes);

/* ---- JSON modules (import ... with { type: "json" }; ECMA-262 16.2.1.7.1, ParseJSONModule). */

/* JSON's whitespace (ECMA-404). */
static void ta_json_space(ta_bytes text, size_t *at)
{
    while (*at < text.length && (text.data[*at] == ' ' || text.data[*at] == '\t' || text.data[*at] == '\n' || text.data[*at] == '\r'))
        ++*at;
}

static bool ta_json_digits(ta_bytes text, size_t *at)
{
    size_t start = *at;
    while (*at < text.length && text.data[*at] >= '0' && text.data[*at] <= '9') ++*at;
    return *at > start;
}

/* A JSON string at *at (its opening quote), past its closing quote. */
static bool ta_json_string(ta_bytes text, size_t *at)
{
    if (*at >= text.length || text.data[*at] != '"') return false;
    for (++*at; *at < text.length; ++*at) {
        uint8_t byte = text.data[*at];
        if (byte == '"') { ++*at; return true; }
        if (byte < 0x20) return false;
        if (byte != '\\') continue;
        if (++*at >= text.length) return false;
        byte = text.data[*at];
        if (byte == 'u') {
            for (int i = 0; i < 4; ++i) {
                uint8_t digit = ++*at < text.length ? (uint8_t)(text.data[*at] | 0x20) : 0;
                if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'))) return false;
            }
        } else if (byte != '"' && byte != '\\' && byte != '/' && byte != 'b' && byte != 'f' && byte != 'n' && byte != 'r' && byte != 't')
            return false;
    }
    return false;
}

/* A number, true, false or null at *at. */
static bool ta_json_scalar(ta_bytes text, size_t *at)
{
    static const char *const words[] = {"true", "false", "null"};
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) {
        ta_bytes word = ta_text(words[i]);
        if (text.length - *at >= word.length && ta_equal((ta_bytes){text.data + *at, word.length}, word)) {
            *at += word.length;
            return true;
        }
    }
    if (*at < text.length && text.data[*at] == '-') ++*at;
    if (*at < text.length && text.data[*at] == '0') ++*at;
    else if (!ta_json_digits(text, at)) return false;
    if (*at < text.length && text.data[*at] == '.' && (++*at, !ta_json_digits(text, at))) return false;
    if (*at < text.length && (text.data[*at] | 0x20) == 'e') {
        ++*at;
        if (*at < text.length && (text.data[*at] == '+' || text.data[*at] == '-')) ++*at;
        if (!ta_json_digits(text, at)) return false;
    }
    return true;
}

/* An object's key and its colon, at *at after a brace or a comma. */
static bool ta_json_key(ta_bytes text, size_t *at)
{
    ta_json_space(text, at);
    if (!ta_json_string(text, at)) return false;
    ta_json_space(text, at);
    if (*at >= text.length || text.data[*at] != ':') return false;
    ++*at;
    return true;
}

/* Whether text is one JSON text (ECMA-404): what JSON.parse accepts, its nesting kept on a stack
 * of open containers in the arena, at most one per byte of the text, given back after. */
static ta_tinyscript_status ta_json_nesting(ta_bytes text, uint8_t *open);

static ta_tinyscript_status ta_json_text(ta_arena *arena, ta_bytes text)
{
    uint8_t *open = ta_allocate(arena, text.length + 1, 1);
    if (open == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_status status = ta_json_nesting(text, open);
    ta_arena_trim(arena, open + text.length + 1, text.length + 1);
    return status;
}

static ta_tinyscript_status ta_json_nesting(ta_bytes text, uint8_t *open)
{
    size_t depth = 0, at = 0;
    for (;;) {
        /* A value. */
        ta_json_space(text, &at);
        if (at >= text.length) return TA_TINYSCRIPT_INVALID;
        uint8_t byte = text.data[at];
        if (byte == '{' || byte == '[') {
            open[depth++] = byte;
            ++at;
            ta_json_space(text, &at);
            if (at < text.length && text.data[at] == (byte == '{' ? '}' : ']')) { --depth; ++at; }
            else if (byte == '[' || ta_json_key(text, &at)) continue;
            else return TA_TINYSCRIPT_INVALID;
        } else if (!(byte == '"' ? ta_json_string(text, &at) : ta_json_scalar(text, &at))) return TA_TINYSCRIPT_INVALID;
        /* After a value: the end, a comma, or a container's close. */
        for (;;) {
            ta_json_space(text, &at);
            if (depth == 0) return at == text.length ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
            if (at >= text.length) return TA_TINYSCRIPT_INVALID;
            byte = text.data[at++];
            if (byte == ',') {
                if (open[depth - 1] == '{' && !ta_json_key(text, &at)) return TA_TINYSCRIPT_INVALID;
                break;
            }
            if (byte != (open[depth - 1] == '{' ? '}' : ']')) return TA_TINYSCRIPT_INVALID;
            --depth;
        }
    }
}

/* The generated module of a JSON module: its one export, default, is the value JSON.parse makes of
 * its text, which the module holds as a string literal. */
static void ta_write_json_module(ta_buffer *text, ta_bytes json)
{
    ta_put(text, ta_text("export default JSON.parse(\""));
    for (size_t i = 0; i < json.length; ++i) {
        uint8_t byte = json.data[i];
        if (byte == '"' || byte == '\\') ta_put(text, byte == '"' ? ta_text("\\\"") : ta_text("\\\\"));
        else if (byte == '\n' || byte == '\r') ta_put(text, byte == '\n' ? ta_text("\\n") : ta_text("\\r"));
        /* U+2028 and U+2029, which a string literal may hold, escaped all the same. */
        else if (byte == 0xE2 && i + 2 < json.length && json.data[i + 1] == 0x80 && (json.data[i + 2] == 0xA8 || json.data[i + 2] == 0xA9)) {
            ta_put(text, json.data[i + 2] == 0xA8 ? ta_text("\\u2028") : ta_text("\\u2029"));
            i += 2;
        } else ta_put(text, (ta_bytes){&json.data[i], 1});
    }
    ta_put(text, ta_text("\");\n"));
}

/* What an import's attributes ask for: the type attribute's value, if any. */
typedef struct { ta_bytes type; bool typed; uint32_t offset; } ta_module_request;

/* The length of the well-formed UTF-8 sequence at text[at], or 0 for an ill-formed one (WHATWG
 * Encoding, UTF-8 decode: no overlong forms, surrogates or code points above U+10FFFF). */
static size_t ta_utf8_sequence(ta_bytes text, size_t at)
{
    uint8_t lead = text.data[at];
    if (lead < 0x80) return 1;
    size_t length = lead >= 0xC2 && lead <= 0xDF ? 2 : lead >= 0xE0 && lead <= 0xEF ? 3 : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
    if (length == 0 || at + length > text.length) return 0;
    uint8_t second = text.data[at + 1];
    uint8_t low = lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80, high = lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
    if (second < low || second > high) return 0;
    for (size_t i = 2; i < length; ++i)
        if ((text.data[at + i] & 0xC0) != 0x80) return 0;
    return length;
}

/* The generated module of a text module (import ... with { type: "text" }): its one export,
 * default, is its source decoded as UTF-8 (a leading byte order mark dropped, each ill-formed
 * sequence U+FFFD), held as a string literal. */
static void ta_write_text_module(ta_buffer *text, ta_bytes source)
{
    ta_put(text, ta_text("export default \""));
    size_t at = source.length >= 3 && source.data[0] == 0xEF && source.data[1] == 0xBB && source.data[2] == 0xBF ? 3 : 0;
    while (at < source.length) {
        uint8_t byte = source.data[at];
        size_t length = ta_utf8_sequence(source, at);
        if (length == 0) ta_put(text, ta_text("\\uFFFD"));
        else if (byte == '"' || byte == '\\') ta_put(text, byte == '"' ? ta_text("\\\"") : ta_text("\\\\"));
        else if (byte == '\n' || byte == '\r') ta_put(text, byte == '\n' ? ta_text("\\n") : ta_text("\\r"));
        else if (length == 3 && byte == 0xE2 && source.data[at + 1] == 0x80 && (source.data[at + 2] == 0xA8 || source.data[at + 2] == 0xA9))
            ta_put(text, source.data[at + 2] == 0xA8 ? ta_text("\\u2028") : ta_text("\\u2029"));
        else ta_put(text, (ta_bytes){&source.data[at], length});
        at += length ? length : 1;
    }
    ta_put(text, ta_text("\";\n"));
}

/* The generated module of a bytes module (import ... with { type: "bytes" }): its one export,
 * default, is a Uint8Array over an immutable ArrayBuffer holding the source's bytes, written as hex. */
static void ta_write_bytes_module(ta_buffer *text, ta_bytes source)
{
    static const char digits[] = "0123456789abcdef";
    ta_put(text, ta_text("export default new Uint8Array(Uint8Array.fromHex(\""));
    for (size_t i = 0; i < source.length; ++i) {
        uint8_t pair[2] = {(uint8_t)digits[source.data[i] >> 4], (uint8_t)digits[source.data[i] & 15]};
        ta_put(text, (ta_bytes){pair, 2});
    }
    ta_put(text, ta_text("\").buffer.transferToImmutable());\n"));
}

/* The generated module ("<name>#json", "<name>#text" or "<name>#bytes") of the source an import
 * names with type "json", "text" or "bytes"; made once per source and type. Text that is no JSON text is the SyntaxError
 * ParseJSONModule throws, at the import's specifier. UINT32_MAX fails the compilation. */
static uint32_t ta_typed_module(const ta_module_reader *reader, uint32_t source, const ta_module_request *request)
{
    ta_compilation *compilation = reader->compilation;
    ta_program *program = reader->program;
    ta_place place = ta_reader_place(reader, request->offset);
    ta_bytes name = compilation->sources[source].name, contents = compilation->sources[source].text;
    bool json = ta_equal(request->type, ta_text("json")), bytes = ta_equal(request->type, ta_text("bytes"));
    ta_bytes suffix = json ? ta_text("#json") : bytes ? ta_text("#bytes") : ta_text("#text");
    void (*write)(ta_buffer *, ta_bytes) = json ? ta_write_json_module : bytes ? ta_write_bytes_module : ta_write_text_module;
    for (uint32_t i = 0; i < compilation->source_count; ++i) {
        ta_bytes other = compilation->sources[i].name;
        if (other.length == name.length + suffix.length && ta_equal((ta_bytes){other.data, name.length}, name) &&
            ta_equal((ta_bytes){other.data + name.length, suffix.length}, suffix)) return i;
    }
    ta_tinyscript_status valid = json ? ta_json_text(&reader->compilation->arena, contents) : TA_TINYSCRIPT_OK;
    if (valid == TA_TINYSCRIPT_LIMIT) return ta_error(&place, "a JSON module nests deeper than 256"), UINT32_MAX;
    if (valid != TA_TINYSCRIPT_OK) return ta_early_error(&place, "a JSON module's source is not JSON text"), UINT32_MAX;
    /* Written twice: once to count its bytes (a buffer of no capacity), then into the arena. */
    ta_buffer text = {0};
    write(&text, contents);
    text.capacity = text.length;
    text.data = ta_allocate(&compilation->arena, text.capacity, 1);
    text.length = 0;
    uint8_t *spelled = ta_allocate(&compilation->arena, name.length + suffix.length, 1);
    if (!text.data || !spelled || !ta_reserve_sources(compilation, program, compilation->source_count + 1))
        return ta_error(&place, "too many modules"), UINT32_MAX;
    write(&text, contents);
    ta_copy(spelled, name.data, name.length);
    ta_copy(spelled + name.length, suffix.data, suffix.length);
    uint32_t module = compilation->source_count++;
    compilation->sources[module] = (ta_tinyscript_source){{spelled, name.length + suffix.length}, {text.data, text.length}};
    return module;
}

/* ---- Reading package.json: a member, a target through its conditions, a subpath map's entry. */

/* A JSON value at *at skipped (the text is valid JSON: ta_json_text checked it). */
static void ta_json_skip(ta_bytes text, size_t *at)
{
    ta_json_space(text, at);
    if (*at >= text.length) return;
    uint8_t byte = text.data[*at];
    if (byte == '"') { (void)ta_json_string(text, at); return; }
    if (byte != '{' && byte != '[') { (void)ta_json_scalar(text, at); return; }
    uint32_t depth = 0;
    do {
        byte = text.data[*at];
        if (byte == '"') { (void)ta_json_string(text, at); continue; }
        if (byte == '{' || byte == '[') ++depth;
        else if (byte == '}' || byte == ']') --depth;
        ++*at;
    } while (depth != 0 && *at < text.length);
}

/* An object's members in order: *at at its brace, then after each member; false past the last. The
 * key is a string's raw contents (escapes left as written: such a key matches nothing). */
typedef struct { ta_bytes key; size_t value; } ta_json_member;

static bool ta_json_next_member(ta_bytes text, size_t *at, ta_json_member *member)
{
    ta_json_space(text, at);
    if (*at >= text.length) return false;
    if (text.data[*at] == '{' || text.data[*at] == ',') ++*at;
    ta_json_space(text, at);
    if (*at >= text.length || text.data[*at] != '"') return false;
    size_t start = *at + 1;
    if (!ta_json_string(text, at)) return false;
    member->key = (ta_bytes){text.data + start, *at - start - 1};
    ta_json_space(text, at);
    ++*at; /* the colon */
    ta_json_space(text, at);
    member->value = *at;
    ta_json_skip(text, at);
    return true;
}

static bool ta_json_is(ta_bytes text, size_t at, uint8_t byte)
{
    return at < text.length && text.data[at] == byte;
}

/* The target a value of the imports field gives: a string's contents, or a conditions object's first
 * matching condition's, depth first; an array (a fallback list) or null gives none. */
static bool ta_subpath_target(ta_bytes text, size_t at, ta_bytes *target)
{
    for (uint32_t depth = 0; depth < 16; ++depth) {
        if (ta_json_is(text, at, '"')) {
            size_t end = at;
            if (!ta_json_string(text, &end)) return false;
            *target = (ta_bytes){text.data + at + 1, end - at - 2};
            return true;
        }
        if (!ta_json_is(text, at, '{')) return false;
        size_t cursor = at;
        ta_json_member member;
        bool chosen = false;
        while (!chosen && ta_json_next_member(text, &cursor, &member))
            if (ta_equal(member.key, ta_text("import")) || ta_equal(member.key, ta_text("default"))) {
                at = member.value;
                chosen = true;
            }
        if (!chosen) return false;
    }
    return false;
}

/* The imports field's entry for specifier: an exact key, else the pattern key Node's
 * PATTERN_KEY_COMPARE puts first (the longest prefix before its *, then the longest key), whose * part
 * goes in the target's *. */
typedef struct { ta_bytes specifier; ta_bytes target; ta_bytes star; bool patterned; } ta_subpath_match;

static bool ta_subpath_entry(ta_bytes text, size_t imports, ta_subpath_match *match)
{
    ta_bytes specifier = match->specifier, best = {0};
    size_t cursor = imports, best_value = 0;
    ta_json_member member;
    while (ta_json_next_member(text, &cursor, &member)) {
        if (ta_equal(member.key, specifier)) return ta_subpath_target(text, member.value, &match->target);
        size_t star = 0;
        while (star < member.key.length && member.key.data[star] != '*') ++star;
        if (star == member.key.length) continue;
        ta_bytes prefix = {member.key.data, star}, suffix = {member.key.data + star + 1, member.key.length - star - 1};
        if (specifier.length < prefix.length + suffix.length || !ta_equal((ta_bytes){specifier.data, prefix.length}, prefix) ||
            !ta_equal((ta_bytes){specifier.data + specifier.length - suffix.length, suffix.length}, suffix)) continue;
        size_t best_star = 0;
        while (best_star < best.length && best.data[best_star] != '*') ++best_star;
        if (best.length && (star < best_star || (star == best_star && member.key.length <= best.length))) continue;
        best = member.key;
        best_value = member.value;
        match->star = (ta_bytes){specifier.data + prefix.length, specifier.length - prefix.length - suffix.length};
    }
    if (!best.length) return false;
    match->patterned = true;
    return ta_subpath_target(text, best_value, &match->target);
}

/* ---- Packages: # specifiers through package.json's "imports" (d-subpath-imports), and bare
 * specifiers through node_modules and package.json's "exports" (d-bare-specifiers), as Node's ES
 * module resolution reads them. Every package.json is read by name (ta_read_file); conditions match as
 * "import", then "default". */

/* A package.json's top-level member's value, or SIZE_MAX. */
static size_t ta_json_field(ta_bytes text, const char *key)
{
    size_t cursor = 0, found = SIZE_MAX;
    ta_json_member member;
    ta_json_space(text, &cursor);
    if (ta_json_is(text, cursor, '{'))
        while (found == SIZE_MAX && ta_json_next_member(text, &cursor, &member))
            if (ta_equal(member.key, ta_text(key))) found = member.value;
    return found;
}

/* A string value's raw contents, or {0}. */
static ta_bytes ta_json_string_at(ta_bytes text, size_t at)
{
    size_t end = at;
    if (at == SIZE_MAX || !ta_json_is(text, at, '"') || !ta_json_string(text, &end)) return (ta_bytes){0};
    return (ta_bytes){text.data + at + 1, end - at - 2};
}

/* folder + below + "package.json", read by name: a package.json that is JSON, or {0}. */
typedef struct { ta_bytes folder, below; } ta_package_path;

static ta_bytes ta_package_json(const ta_module_reader *reader, ta_package_path path)
{
    ta_compilation *compilation = reader->compilation;
    size_t length = path.folder.length + path.below.length + sizeof "package.json" - 1;
    uint8_t *name = ta_allocate(&compilation->arena, length, 1);
    ta_bytes text = {0};
    if (!name) {
        ta_place place = ta_reader_place(reader, reader->offset);
        return ta_limit(&place, "module workspace exhausted"), text;
    }
    ta_copy(name, path.folder.data, path.folder.length);
    ta_copy(name + path.folder.length, path.below.data, path.below.length);
    ta_copy(name + path.folder.length + path.below.length, "package.json", sizeof "package.json" - 1);
    if (ta_read_file(compilation, (ta_bytes){name, length}, &text) != TA_TINYSCRIPT_OK || !text.data)
        return (ta_bytes){0};
    if (ta_json_text(&compilation->arena, text) != TA_TINYSCRIPT_OK) {
        ta_place place = ta_reader_place(reader, reader->offset);
        return ta_error(&place, "a package.json that is not JSON"), (ta_bytes){0};
    }
    return text;
}

/* The folder above a folder (a source name's prefix ending in /, or empty); false at the root. */
static bool ta_folder_up(ta_bytes *folder)
{
    if (folder->length == 0) return false;
    size_t at = folder->length - 1;
    while (at != 0 && folder->data[at - 1] != '/') --at;
    folder->length = at;
    return true;
}

/* The nearest package.json at or above a folder: its text and its folder; {0} when there is none. */
typedef struct { ta_bytes text, folder; } ta_package;

static ta_package ta_nearest_package(const ta_module_reader *reader, ta_bytes folder)
{
    do {
        ta_bytes text = ta_package_json(reader, (ta_package_path){folder, {0}});
        if (text.data) return (ta_package){text, folder};
    } while (ta_folder_up(&folder));
    return (ta_package){0};
}

static bool ta_module_typed(void *context, uint32_t index)
{
    const ta_module_reader *reader = context;
    if (!ta_can_lookup(reader->compilation)) return false;
    ta_bytes name = reader->compilation->sources[index].name;
    size_t folder = name.length;
    while (folder != 0 && name.data[folder - 1] != '/') --folder;
    ta_package package = ta_nearest_package(reader, (ta_bytes){name.data, folder});
    return package.text.data != NULL &&
        ta_equal(ta_json_string_at(package.text, ta_json_field(package.text, "type")), ta_text("module"));
}

/* A resolved target in a package: its folder, the target ("./path", a pattern's * filled from match),
 * and where the specifier is. */
typedef struct { ta_bytes folder; const ta_subpath_match *match; uint32_t offset; bool dynamic; } ta_package_target;

static uint32_t ta_package_source(const ta_module_reader *reader, const ta_package_target *request)
{
    ta_compilation *compilation = reader->compilation;
    const ta_subpath_match *match = request->match;
    ta_place place = ta_reader_place(reader, request->offset);
    ta_bytes target = match->target;
    if (target.length < 3 || target.data[0] != '.' || target.data[1] != '/')
        return ta_error(&place, "a package target that is not ./ in its package is not supported"), UINT32_MAX;
    size_t star = target.length;
    if (match->patterned) for (star = 0; star < target.length && target.data[star] != '*'; ++star) {}
    size_t length = target.length - 2 + (star < target.length ? match->star.length - 1 : 0);
    uint8_t *relative = ta_allocate(&compilation->arena, length + 1, 1);
    if (!relative) return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
    size_t written = 0;
    for (size_t i = 2; i < target.length; ++i) {
        if (i == star) { ta_copy(relative + written, match->star.data, match->star.length); written += match->star.length; }
        else relative[written++] = target.data[i];
    }
    ta_bytes path = {relative, written}, base = request->folder;
    /* ta_relative_path refuses a target that leaves the package (a .. part). */
    if (!ta_relative_path(path)) return ta_error(&place, "a package target leaves its package"), UINT32_MAX;
    return ta_read_source(reader, (ta_source_path){base, path, request->offset, request->dynamic});
}

/* A package's exports (or, without them, its main) for a subpath ("." or "./name"): match->target. */
static bool ta_package_exports(ta_bytes package, ta_subpath_match *match)
{
    size_t exports = ta_json_field(package, "exports");
    if (exports == SIZE_MAX) {
        /* No exports: the package's files are its subpaths, and "." is its main, else index.js. */
        if (match->specifier.length > 1) { match->target = match->specifier; return true; }
        ta_bytes main = ta_json_string_at(package, ta_json_field(package, "main"));
        match->target = main.length ? main : ta_text("./index.js");
        return true;
    }
    /* A subpath map's keys start with "."; anything else is the "." entry's value itself. */
    size_t cursor = exports;
    ta_json_member member;
    if (ta_json_is(package, exports, '{') && ta_json_next_member(package, &cursor, &member) &&
        member.key.length != 0 && member.key.data[0] == '.') return ta_subpath_entry(package, exports, match);
    return ta_equal(match->specifier, ta_text(".")) && ta_subpath_target(package, exports, &match->target);
}

/* Node's built-in modules, which win over node_modules there; a program here cannot have them. */
static bool ta_node_builtin(ta_bytes name)
{
    static const char *const builtins[] = {
        "assert", "async_hooks", "buffer", "child_process", "cluster", "console", "constants", "crypto",
        "dgram", "diagnostics_channel", "dns", "domain", "events", "fs", "http", "http2", "https",
        "inspector", "module", "net", "os", "path", "perf_hooks", "process", "punycode", "querystring",
        "readline", "repl", "stream", "string_decoder", "sys", "timers", "tls", "trace_events", "tty",
        "url", "util", "v8", "vm", "wasi", "worker_threads", "zlib",
    };
    for (size_t k = 0; k < sizeof builtins / sizeof builtins[0]; ++k)
        if (ta_equal(name, ta_text(builtins[k]))) return true;
    return false;
}

/* A node: specifier the embedder provides: a source, a request's file or a host's answer named
 * exactly as written ("node:fs"), which is the module. TA_SOURCE_MISSING when it provides none, as
 * in a closed world, and for any other scheme. */
static uint32_t ta_node_specifier(const ta_module_reader *reader, ta_bytes specifier)
{
    ta_compilation *compilation = reader->compilation;
    static const char scheme[] = "node:";
    if (specifier.length <= sizeof scheme - 1 || !ta_equal((ta_bytes){specifier.data, sizeof scheme - 1}, ta_text(scheme)))
        return TA_SOURCE_MISSING;
    for (uint32_t index = 0; index < compilation->source_count; ++index)
        if (ta_equal(compilation->sources[index].name, specifier)) return index;
    ta_bytes text = {0};
    if (ta_read_file(compilation, specifier, &text) != TA_TINYSCRIPT_OK || (text.length != 0 && text.data == NULL) ||
        text.length > UINT32_MAX) return TA_SOURCE_MISSING;
    uint8_t *name = NULL;
    if (ta_reserve_sources(compilation, reader->program, compilation->source_count + 1))
        name = ta_allocate(&compilation->arena, specifier.length, 1);
    if (name == NULL) {
        ta_place place = ta_reader_place(reader, reader->offset);
        return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
    }
    ta_copy(name, specifier.data, specifier.length);
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){{name, specifier.length}, text};
    return ta_commonjs_read(reader, index) ? index : UINT32_MAX;
}

/* A bare specifier (a package's name, then a subpath) from a module in folder. */

static uint32_t ta_bare_import(const ta_module_reader *reader, const ta_bare_request *bare)
{
    ta_compilation *compilation = reader->compilation;
    ta_place place = ta_reader_place(reader, bare->offset);
    ta_bytes specifier = bare->specifier;
    uint32_t provided = ta_node_specifier(reader, specifier);
    if (provided != TA_SOURCE_MISSING) return provided;
    if (!ta_can_lookup(compilation)) return ta_error(&place, "a package import needs the request's files or a resumable compile"), UINT32_MAX;
    for (size_t i = 0; i < specifier.length; ++i) {
        /* An import() of one rejects when it runs, as in a host without Node's modules; code that tries
         * node:crypto and falls back keeps working. */
        if (specifier.data[i] == ':') return bare->dynamic ? TA_SOURCE_MISSING :
            (ta_error(&place, "a node: or URL specifier is not supported"), UINT32_MAX);
        if (specifier.data[i] == '\\' || specifier.data[i] == '%')
            return ta_error(&place, "a package specifier with \\ or % is not supported"), UINT32_MAX;
    }
    /* The package's name: its first part, or a scope's two. */
    bool scoped = specifier.length != 0 && specifier.data[0] == '@';
    size_t end = 0;
    while (end < specifier.length && specifier.data[end] != '/') ++end;
    size_t scope = end;
    if (scoped && end < specifier.length) for (++end; end < specifier.length && specifier.data[end] != '/';) ++end;
    ta_bytes name = {specifier.data, end};
    if (name.length == 0 || name.data[0] == '.' || (scoped && (scope < 2 || end <= scope + 1)))
        return ta_error(&place, "an invalid package name"), UINT32_MAX;
    if (ta_node_builtin(name)) return bare->dynamic ? TA_SOURCE_MISSING :
        (ta_error(&place, "a Node built-in module is not supported"), UINT32_MAX);
    /* The subpath: "." and the rest of the specifier. */
    uint8_t *subpath = ta_allocate(&compilation->arena, specifier.length - end + 1, 1);
    if (!subpath) return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
    subpath[0] = '.';
    ta_copy(subpath + 1, specifier.data + end, specifier.length - end);
    ta_subpath_match match = {.specifier = {subpath, specifier.length - end + 1}};
    if (match.specifier.length > 1 && match.specifier.data[match.specifier.length - 1] == '/')
        return ta_error(&place, "a package subpath ending in / is not supported"), UINT32_MAX;
    /* The package itself, by the name in its own package.json, when that has exports. */
    ta_package package = ta_nearest_package(reader, bare->folder);
    if (compilation->status != TA_TINYSCRIPT_OK) return UINT32_MAX;
    if (!package.text.data || ta_json_field(package.text, "exports") == SIZE_MAX ||
        !ta_equal(ta_json_string_at(package.text, ta_json_field(package.text, "name")), name)) {
        /* node_modules/<name>/ in the importer's folder, then in each folder above it. */
        uint8_t *below = ta_allocate(&compilation->arena, sizeof "node_modules/" + name.length, 1);
        if (!below) return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
        ta_copy(below, "node_modules/", sizeof "node_modules/" - 1);
        ta_copy(below + sizeof "node_modules/" - 1, name.data, name.length);
        below[sizeof "node_modules/" - 1 + name.length] = '/';
        ta_package_path path = {bare->folder, {below, sizeof "node_modules/" + name.length}};
        package = (ta_package){0};
        do {
            /* As Node: a folder named node_modules has no node_modules of its own to look in. */
            ta_bytes walked = path.folder;
            if (walked.length >= sizeof "node_modules/" - 1 &&
                ta_equal((ta_bytes){walked.data + walked.length - (sizeof "node_modules/" - 1), sizeof "node_modules/" - 1},
                         ta_text("node_modules/")) &&
                (walked.length == sizeof "node_modules/" - 1 || walked.data[walked.length - sizeof "node_modules/"] == '/'))
                continue;
            ta_bytes text = ta_package_json(reader, path);
            if (compilation->status != TA_TINYSCRIPT_OK) return UINT32_MAX;
            if (text.data) {
                /* The package's folder: a source name's prefix, so its own imports resolve below it. */
                uint8_t *folder = ta_allocate(&compilation->arena, path.folder.length + path.below.length, 1);
                if (!folder) return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
                ta_copy(folder, path.folder.data, path.folder.length);
                ta_copy(folder + path.folder.length, path.below.data, path.below.length);
                package = (ta_package){text, {folder, path.folder.length + path.below.length}};
            }
        } while (!package.text.data && ta_folder_up(&path.folder));
        if (!package.text.data) {
            if (bare->dynamic) return TA_SOURCE_MISSING;
            return ta_error(&place, "no package of this name in a node_modules at or above the module"), UINT32_MAX;
        }
    }
    if (!ta_package_exports(package.text, &match)) {
        if (bare->dynamic) return TA_SOURCE_MISSING;
        return ta_error(&place, "the package's exports field maps no target for this subpath"), UINT32_MAX;
    }
    /* A main named without ./ is still in the package. */
    if (match.target.length >= 1 && match.target.data[0] != '.' && match.target.data[0] != '/' &&
        ta_json_field(package.text, "exports") == SIZE_MAX) {
        uint8_t *dotted = ta_allocate(&compilation->arena, match.target.length + 2, 1);
        if (!dotted) return ta_limit(&place, "module workspace exhausted"), UINT32_MAX;
        ta_copy(dotted, "./", 2);
        ta_copy(dotted + 2, match.target.data, match.target.length);
        match.target = (ta_bytes){dotted, match.target.length + 2};
    }
    return ta_package_source(reader, &(ta_package_target){package.folder, &match, bare->offset, bare->dynamic});
}

/* The source a # specifier names, or UINT32_MAX (a refusal reported) or, for an import(), TA_SOURCE_MISSING. */
static uint32_t ta_subpath_import(const ta_module_reader *reader, ta_specifier specifier, bool dynamic)
{
    ta_compilation *compilation = reader->compilation;
    ta_bytes quoted = specifier.quoted;
    ta_subpath_match match = {.specifier = {quoted.data + 1, quoted.length - 2}};
    uint32_t offset = specifier.offset;
    ta_place place = ta_reader_place(reader, offset);
    for (size_t i = 0; i < match.specifier.length; ++i)
        if (match.specifier.data[i] == '\\') return ta_error(&place, "an escaped # specifier is not supported"), UINT32_MAX;
    if (!ta_can_lookup(compilation)) return ta_error(&place, "a # specifier needs the request's files or a resumable compile"), UINT32_MAX;
    ta_bytes caller = compilation->sources[reader->tree->source].name;
    size_t folder = caller.length;
    while (folder != 0 && caller.data[folder - 1] != '/') --folder;
    ta_package package = ta_nearest_package(reader, (ta_bytes){caller.data, folder});
    if (compilation->status != TA_TINYSCRIPT_OK) return UINT32_MAX;
    if (!package.text.data) return ta_error(&place, "a # specifier with no package.json at or above its module"), UINT32_MAX;
    size_t imports = ta_json_field(package.text, "imports");
    if (imports == SIZE_MAX || !ta_json_is(package.text, imports, '{') || !ta_subpath_entry(package.text, imports, &match)) {
        if (dynamic) return TA_SOURCE_MISSING;
        return ta_error(&place, "the package's imports field maps no target for this # specifier"), UINT32_MAX;
    }
    /* A bare target names a package, resolved from this package's folder (Node's PACKAGE_RESOLVE). */
    ta_bytes target = match.target;
    if (target.length != 0 && target.data[0] != '.' && target.data[0] != '/') {
        if (match.patterned) return ta_error(&place, "a # pattern whose target is a package is not supported"), UINT32_MAX;
        return ta_bare_import(reader, &(ta_bare_request){target, package.folder, offset, dynamic});
    }
    return ta_package_source(reader, &(ta_package_target){package.folder, &match, offset, dynamic});
}

/* Whether a source's name ends in .json. */
static bool ta_json_name(ta_bytes name)
{
    return name.length >= 5 && ta_equal((ta_bytes){name.data + name.length - 5, 5}, ta_text(".json"));
}

/* Two attribute keys name one key when their values agree, whether written
 * as identifiers or strings, escaped or not. Non-ASCII text compares by its
 * bytes and an escape past ASCII by its value, so the two never meet. */
static bool ta_same_key(ta_bytes left, ta_bytes right)
{
    size_t i = 0, j = 0;
    while (i < left.length && j < right.length) {
        if (ta_key_code_point(left, &i) != ta_key_code_point(right, &j)) return false;
    }
    return i == left.length && j == right.length;
}

/* An attribute's key (a pair's): its text, a string's without its quotes; false for another key. */
static bool ta_key_text(const ta_module_reader *reader, const ta_syntax_node *pair, ta_bytes *text)
{
    ta_syntax_node key = *pair;
    if (!ta_node_field(&key, TA_GRAMMAR_FIELD_key) || !ta_node_first(&key)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&key);
    *text = ta_node_text(reader->tree, &key);
    if (symbol == TA_GRAMMAR_string && text->length >= 2) *text = (ta_bytes){text->data + 1, text->length - 2};
    else if (symbol != TA_GRAMMAR_identifier_name && symbol != TA_GRAMMAR_identifier) return false;
    return true;
}

/* Import attributes, with { type: "json" }: each key once (ECMA-262 16.2.2.1, WithClause); the
 * type's value goes to request, other keys are skipped. */
static bool ta_attributes(const ta_module_reader *reader, const ta_syntax_node *attributes, ta_module_request *request)
{
    ta_syntax_node pair = *attributes;
    for (bool more = ta_node_first(&pair); more; more = ta_node_next(&pair)) {
        if (ta_node_symbol(&pair) != TA_GRAMMAR_pair) continue;
        ta_place place = ta_reader_place(reader, ta_node_start(&pair));
        ta_bytes key;
        if (!ta_key_text(reader, &pair, &key)) return ta_error(&place, "expected an attribute key");
        ta_syntax_node earlier = *attributes;
        for (bool before = ta_node_first(&earlier); before && ta_node_start(&earlier) < ta_node_start(&pair);
             before = ta_node_next(&earlier)) {
            ta_bytes other;
            if (ta_node_symbol(&earlier) == TA_GRAMMAR_pair && ta_key_text(reader, &earlier, &other) && ta_same_key(other, key))
                return ta_early_error(&place, "duplicate import attribute key");
        }
        ta_syntax_node value = pair;
        if (!ta_node_field(&value, TA_GRAMMAR_FIELD_value) || ta_node_symbol(&value) != TA_GRAMMAR_string) {
            place.offset = ta_node_start(&value);
            return ta_error(&place, "an import attribute value is a string");
        }
        if (!ta_same_key(key, ta_text("type"))) continue;
        ta_bytes text = ta_node_text(reader->tree, &value);
        request->type = (ta_bytes){text.data + 1, text.length - 2};
        request->typed = true;
        for (size_t i = 0; i < request->type.length; ++i)
            if (request->type.data[i] == '\\') return ta_error(&place, "an escaped import attribute type is not supported");
    }
    return true;
}

/* The module a request loads: the source it names, or for type "json" the JSON module made of it.
 * Another type, or a .json source without type "json", is refused. UINT32_MAX fails. */
static uint32_t ta_requested_module(const ta_module_reader *reader, uint32_t source, const ta_module_request *request)
{
    ta_place place = ta_reader_place(reader, request->offset);
    if (request->typed && (ta_equal(request->type, ta_text("json")) || ta_equal(request->type, ta_text("text")) ||
                           ta_equal(request->type, ta_text("bytes"))))
        return ta_typed_module(reader, source, request);
    if (request->typed) return ta_error(&place, "an import attribute type other than json, text or bytes is not supported"), UINT32_MAX;
    if (ta_json_name(reader->compilation->sources[source].name))
        return ta_error(&place, "a .json source is imported with { type: \"json\" }"), UINT32_MAX;
    return source;
}

static bool ta_add_dependency(const ta_module_reader *reader, uint32_t source)
{
    ta_program *program = reader->program;
    ta_include_module(program, source);
    ta_module_plan *plan = &program->plans[reader->tree->source];
    ta_dependency *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_dependency));
    ta_place place = ta_reader_place(reader, reader->offset);
    if (!edge) return ta_limit(&place, "module dependencies exceed workspace");
    *edge = (ta_dependency){.source = source};
    if (plan->last_dependency) plan->last_dependency->next = edge;
    else plan->dependency = edge;
    plan->last_dependency = edge;
    return true;
}

/* The generated module whose binding "namespace" is the namespace object of
 * source: made the first time a namespace is asked for, its text written
 * once every module is read (ta_namespace_text). */
static uint32_t ta_namespace_module(const ta_module_reader *reader, uint32_t source)
{
    ta_program *program = reader->program;
    if (program->namespace_module[source]) return program->namespace_module[source] - 1;
    ta_compilation *compilation = reader->compilation;
    ta_bytes name = compilation->sources[source].name;
    static const char suffix[] = "#namespace";
    uint8_t *text = ta_reserve_sources(compilation, program, compilation->source_count + 1) ?
        ta_allocate(&compilation->arena, name.length + sizeof suffix - 1, 1) : NULL;
    if (!text) {
        ta_place place = ta_reader_place(reader, reader->offset);
        ta_error(&place, "too many modules");
        return UINT32_MAX;
    }
    ta_copy(text, name.data, name.length);
    ta_copy(text + name.length, suffix, sizeof suffix - 1);
    uint32_t module = compilation->source_count++;
    compilation->sources[module] = (ta_tinyscript_source){{text, name.length + sizeof suffix - 1}, {0}};
    program->namespace_module[source] = module + 1;
    program->namespace_target[module] = source + 1;
    return module;
}

/* The generated module "<name>#deferred" of an import defer of source: its one export, namespace,
 * is source's deferred namespace object (import defer), which the import helper's deferredNamespace
 * makes over the evaluator of source's namespace module: a Proxy whose string keys but "then"
 * evaluate the module on first use (for a CommonJS require cycle's, an object whose accessors
 * do). Made once per source; it imports nothing, so the start leaves source to the evaluator
 * unless another module imports it eagerly. */
static uint32_t ta_deferred_module(const ta_module_reader *reader, uint32_t source)
{
    ta_compilation *compilation = reader->compilation;
    ta_program *program = reader->program;
    ta_bytes name = compilation->sources[source].name, suffix = ta_text("#deferred");
    for (uint32_t i = 0; i < compilation->source_count; ++i) {
        ta_bytes other = compilation->sources[i].name;
        if (other.length == name.length + suffix.length && ta_equal((ta_bytes){other.data, name.length}, name) &&
            ta_equal((ta_bytes){other.data + name.length, suffix.length}, suffix)) return i;
    }
    static const char text[] = "export const namespace = __deferred__();\n";
    uint8_t *spelled = ta_reserve_sources(compilation, program, compilation->source_count + 1) ?
        ta_allocate(&compilation->arena, name.length + suffix.length, 1) : NULL;
    if (!spelled) {
        ta_place place = ta_reader_place(reader, reader->offset);
        ta_error(&place, "too many modules");
        return UINT32_MAX;
    }
    ta_copy(spelled, name.data, name.length);
    ta_copy(spelled + name.length, suffix.data, suffix.length);
    uint32_t module = compilation->source_count++;
    compilation->sources[module] = (ta_tinyscript_source){{spelled, name.length + suffix.length},
        {(const uint8_t *)text, sizeof text - 1}};
    program->plans[module].deferred = source + 1;
    return module;
}

static ta_bytes ta_namespace_binding(void)
{
    return ta_text("namespace");
}

/* A name a declaration binds (an identifier node): a BindingIdentifier of strict code. */
static bool ta_binding_name(const ta_module_reader *reader, const ta_syntax_node *node, ta_bytes *name)
{
    ta_place place = ta_reader_place(reader, ta_node_start(node));
    ta_grammar_symbol symbol = ta_node_symbol(node);
    ta_bytes text = ta_node_text(reader->tree, node);
    if ((symbol != TA_GRAMMAR_identifier && symbol != TA_GRAMMAR_identifier_name) || !text.length)
        return ta_error(&place, "expected identifier");
    if (ta_reserved_binding(text)) return ta_early_error(&place, "reserved word in binding");
    *name = text;
    return true;
}

/* An imported binding is a strict-mode BindingIdentifier: never eval or
 * arguments. Sets the import's name and where its source binds it. */
static bool ta_import_binding(const ta_module_reader *reader, const ta_syntax_node *node, ta_import *item)
{
    item->binding = ta_node_start(node);
    ta_bytes *name = &item->name;
    ta_bytes text = ta_node_text(reader->tree, node);
    if (ta_equal(text, ta_text("eval")) || ta_equal(text, ta_text("arguments"))) {
        ta_place place = ta_reader_place(reader, ta_node_start(node));
        return ta_early_error(&place, "eval and arguments cannot be imported bindings");
    }
    return ta_binding_name(reader, node, name);
}

static ta_import *ta_new_import(const ta_module_reader *reader, uint32_t offset)
{
    ta_program *program = reader->program;
    if (!ta_reserve_imports(program, program->import_count + 1)) {
        ta_place place = ta_reader_place(reader, offset);
        ta_limit(&place, "imports exceed compilation workspace");
        return NULL;
    }
    ta_import *item = &program->imports[program->import_count++];
    *item = (ta_import){.source = reader->tree->source, .offset = offset};
    return item;
}

/* The binding node of a namespace import (* as name) or a default import: its last identifier. */
static bool ta_last_identifier(const ta_syntax_node *node, ta_syntax_node *name)
{
    ta_syntax_node child = *node;
    bool found = false;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name) {
            *name = child;
            found = true;
        }
    }
    return found;
}

/* A type-only import binding, retained for a summary link but never a runtime import. */
static ta_ts_declaration *ta_type_import_add(const ta_module_reader *reader, const ta_import *item)
{
    ta_ts_declaration *declared = ta_allocate(&reader->compilation->arena, sizeof *declared, _Alignof(ta_ts_declaration));
    ta_type_import *import = ta_allocate(&reader->compilation->arena, sizeof *import, _Alignof(ta_type_import));
    if (!declared || !import) {
        ta_place place = ta_reader_place(reader, item->offset);
        ta_limit(&place, "type imports exceed compilation workspace");
        return NULL;
    }
    *import = (ta_type_import){.original = item->original, .target = UINT32_MAX};
    *declared = (ta_ts_declaration){.next = reader->tree->facts->type_names, .name = item->name,
        .source = reader->tree->source, .import = import, .kind = TA_TYPE_NAME_IMPORT};
    if (item->name.length) reader->tree->facts->type_names = declared;
    return declared;
}

/* A named import, { [type] name [as alias] }: added unless it is a type's. */
static bool ta_named_import(const ta_module_reader *reader, const ta_syntax_node *specifier, bool statement_type_only)
{
    ta_syntax_node child = *specifier, name = *specifier, alias = *specifier;
    bool type = statement_type_only || (ta_node_first(&child) && ta_node_symbol(&child) == TA_GRAMMAR_kw_type);
    ta_place place = ta_reader_place(reader, ta_node_start(specifier));
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return ta_error(&place, "unexpected token in supported syntax");
    ta_import item = {.source = reader->tree->source, .offset = ta_node_start(specifier)};
    if (!ta_export_name(reader, &name, &item.original)) return false;
    if (ta_node_field(&alias, TA_GRAMMAR_FIELD_alias)) {
        if (!ta_import_binding(reader, &alias, &item)) return false;
    } else {
        ta_syntax_node inner = name;
        if (!ta_node_first(&inner) || !ta_import_binding(reader, &inner, &item)) return false;
    }
    if (type) return ta_type_import_add(reader, &item) != NULL;
    /* A plain named import in TypeScript may name an interface used in type position. Keep
     * its type declaration beside the runtime import; JavaScript sources need no type entry. */
    if (ta_typescript_name(reader->compilation->sources[reader->tree->source].name) &&
        !ta_type_import_add(reader, &item)) return false;
    ta_import *added = ta_new_import(reader, ta_node_start(specifier));
    if (!added) return false;
    *added = item;
    return true;
}

/* ---- import() (ECMA-262 13.3.10): the module it names is read with the program, and evaluated
 * only when an import() of it runs, in a job: dynamicImport, a generated module's function, calls
 * the namespace module's evaluator (ta_plan_dynamic_imports) from a reaction. An evaluation that
 * threw throws again for its own module; after it, an import() whose graph holds a module begun and
 * never finished refuses (traps), since that module is left half evaluated: its module's ready
 * function says (ta_tree_ready), and a computed import(), which passes none, always refuses. */
static const char ta_import_helper_name[] = "tinyscript:import.ts";
static const char ta_import_helper_text[] =
    "export function dynamicImport(evaluate: any, refuse: any, options: any, expected: any, missing: any, ready?: any): any {\n"
    "  if (options !== undefined) {\n"
    "    let type: any = undefined;\n"
    "    try {\n"
    "      if ((typeof options !== \"object\" && typeof options !== \"function\") || options === null)\n"
    "        throw new TypeError(\"import() options are not an object\");\n"
    "      const attributes = options.with;\n"
    "      if (attributes !== undefined) {\n"
    "        if ((typeof attributes !== \"object\" && typeof attributes !== \"function\") || attributes === null)\n"
    "          throw new TypeError(\"import() options' with is not an object\");\n"
    "        const keys = [];\n"
    "        for (const [key, value] of Object.entries(attributes)) {\n"
    "          if (typeof value !== \"string\") throw new TypeError(\"an import attribute's value is not a string\");\n"
    "          keys.push(key);\n"
    "          if (key === \"type\") type = value;\n"
    "        }\n"
    "        for (const key of keys)\n"
    "          if (key !== \"type\") throw new TypeError(\"the import attribute \" + key + \" is not supported\");\n"
    "      }\n"
    "    } catch (error) {\n"
    "      return (async () => { throw error; })();\n"
    "    }\n"
    "    if ((type === undefined ? 0 : type === \"json\" ? 1 : type === \"text\" ? 2 : type === \"bytes\" ? 3 : -1) !== expected) refuse();\n"
    "  } else if (expected !== 0) refuse();\n"
    "  return (async () => {\n"
    "    await undefined;\n"
    "    if (missing === 2) {\n"
    "      if (evaluate.promise === undefined) evaluate.promise = evaluate();\n"
    "      return await evaluate.promise;\n"
    "    }\n"
    "    if (evaluate.failed) throw evaluate.error;\n"
    "    if (dynamicImport.failed && !evaluate.done && !(ready && ready())) refuse();\n"
    "    try {\n"
    "      const namespace = evaluate();\n"
    "      evaluate.done = true;\n"
    "      return namespace;\n"
    "    } catch (error) {\n"
    "      if (missing === true) throw error;\n"
    "      evaluate.failed = true;\n"
    "      evaluate.error = error;\n"
    "      dynamicImport.failed = true;\n"
    "      throw error;\n"
    "    }\n"
    "  })();\n"
    "}\n"
    "export function sourceImport(specifier: any, found: any): any {\n"
    "  try {\n"
    "    `${specifier}`;\n"
    "  } catch (error) {\n"
    "    return (async () => { throw error; })();\n"
    "  }\n"
    "  return (async () => {\n"
    "    throw found ? new SyntaxError(\"a source text module has no source phase\") :\n"
    "      new TypeError(\"import.source() names a module that does not exist\");\n"
    "  })();\n"
    "}\n";

/* The rest of the import helper (one literal would exceed what C requires a compiler to accept). */
static const char ta_import_helper_defer[] =
    "export function deferredNamespace(evaluate: any, shape: any, ready: any): any {\n"
    "  let state = 0, real: any;\n"
    "  const t = Object.create(null);\n"
    "  const at = (k: any) => {\n"
    "    if (typeof k === \"symbol\" || k === \"then\") return t;\n"
    "    if (state === 2) throw real;\n"
    "    if (state === 0) {\n"
    "      if (evaluate.failed) { state = 2; real = evaluate.error; throw real; }\n"
    "      if (ready && !ready()) throw new TypeError(\"a deferred namespace is read while its module is evaluating\");\n"
    "      try { real = evaluate(); } catch (e) {\n"
    "        state = 2; real = e;\n"
    "        evaluate.failed = true; evaluate.error = e; dynamicImport.failed = true;\n"
    "        throw e;\n"
    "      }\n"
    "      evaluate.done = true;\n"
    "      state = 1;\n"
    "    }\n"
    "    return real;\n"
    "  };\n"
    /* ready false: only CommonJS require cycles' wrappers read it, by key (commonjs.c), so
     * accessors evaluate the module, and no Proxy slows the rest of the program. */
    "  for (const k of Reflect.ownKeys(shape))\n"
    "    if (typeof k === \"string\" && k !== \"then\")\n"
    "      Object.defineProperty(t, k, ready === false ? { get: () => at(k)[k], enumerable: true } : { writable: true, enumerable: true });\n"
    "  Object.defineProperty(t, Symbol.toStringTag, { value: \"Deferred Module\" });\n"
    "  Object.preventExtensions(t);\n"
    "  if (ready === false) return t;\n"
    "  return new Proxy(t, {\n"
    "    get: (_: any, k: any) => at(k)[k],\n"
    "    has: (_: any, k: any) => k in at(k),\n"
    "    getOwnPropertyDescriptor: (_: any, k: any) => Reflect.getOwnPropertyDescriptor(at(k), k),\n"
    "    defineProperty: (_: any, k: any, d: any) => Reflect.defineProperty(at(k), k, d),\n"
    "    deleteProperty: (_: any, k: any) => Reflect.deleteProperty(at(k), k),\n"
    "    ownKeys: () => { at(\"\"); return Reflect.ownKeys(t); },\n"
    "    set: () => false,\n"
    "  });\n"
    "}\n"
    "export function computedImport(specifier: any, referrer: any, names: any, evaluators: any, linked: any, refuse: any, options: any, missing: any): any {\n"
    "  let path: any;\n"
    "  try {\n"
    "    path = `${specifier}`;\n"
    "  } catch (error) {\n"
    "    return (async () => { throw error; })();\n"
    "  }\n"
    "  if (path.startsWith(\"./\") || path.startsWith(\"../\")) {\n"
    "    const parts = referrer.split(\"/\");\n"
    "    parts.pop();\n"
    "    for (const part of path.split(\"/\")) {\n"
    "      if (part === \"..\") {\n"
    "        if (parts.length === 0) return dynamicImport(missing, refuse, options, 0, true);\n"
    "        parts.pop();\n"
    "      } else if (part !== \".\") parts.push(part);\n"
    "    }\n"
    "    path = parts.join(\"/\");\n"
    "  }\n"
    "  const index = names.indexOf(path);\n"
    "  return index < 0 ? dynamicImport(missing, refuse, options, 0, true) : dynamicImport(evaluators[index], refuse, options, 0, index >= linked);\n"
    "}\n"
    "export function evalImporter(referrer: any, names: any, evaluators: any, linked: any, refuse: any, missing: any): any {\n"
    "  return (specifier: any, options: any) => computedImport(specifier, referrer, names, evaluators, linked, refuse, options, missing);\n"
    "}\n";

/* The helper module, made the first time an import() is read. */
static bool ta_import_helper(const ta_module_reader *reader)
{
    ta_compilation *compilation = reader->compilation;
    ta_program *program = reader->program;
    if (program->import_helper) return true;
    ta_place place = ta_reader_place(reader, reader->offset);
    if (!ta_reserve_sources(compilation, program, compilation->source_count + 1)) return ta_error(&place, "too many modules");
    size_t first = sizeof ta_import_helper_text - 1, second = sizeof ta_import_helper_defer - 1;
    uint8_t *text = ta_allocate(program->scratch, first + second, 1);
    if (!text) return ta_limit(&place, "modules exceed compilation workspace");
    ta_copy(text, ta_import_helper_text, first);
    ta_copy(text + first, ta_import_helper_defer, second);
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){ta_text(ta_import_helper_name), {text, first + second}};
    program->import_helper = index + 1;
    ta_include_module(program, index);
    return true;
}

/* The evaluate helper: asyncEvaluate starts an async evaluator (a module with a top-level await, or
 * one waiting for such a module, ta_async_evaluators) once and hands every caller the same promise,
 * as dynamicImport does for an import() of one. Added only to a program that has such an evaluator.
 * An importer outside an import cycle of async evaluators calls cycleEvaluate with the cycle's
 * (ta_async_cycles): the first member started is the cycle's root, whose promise it gets. */
static const char ta_evaluate_helper_text[] =
    "export function asyncEvaluate(evaluate: any): any {\n"
    "  if (evaluate.promise === undefined) evaluate.promise = evaluate();\n"
    "  return evaluate.promise;\n"
    "}\n"
    "export function cycleEvaluate(evaluate: any, cycle: any): any {\n"
    "  if (cycle.root === undefined) cycle.root = evaluate;\n"
    "  asyncEvaluate(evaluate);\n"
    "  return cycle.root.promise;\n"
    "}\n";

bool ta_evaluate_helper(ta_compilation *compilation, ta_program *program)
{
    if (program->evaluate_helper) return true;
    ta_place place = {compilation, program->sources[compilation->request->entry_source], compilation->request->entry_source, 0};
    if (!ta_reserve_sources(compilation, program, compilation->source_count + 1)) return ta_error(&place, "too many modules");
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){ta_text("tinyscript:evaluate.ts"),
        {(const uint8_t *)ta_evaluate_helper_text, sizeof ta_evaluate_helper_text - 1}};
    program->evaluate_helper = index + 1;
    ta_include_module(program, index);
    return true;
}

/* The decorators helper (decorators proposal, stage 3), a generated module added to a program the
 * first time a decorator is read, so a program without one pays nothing. A decorated class's
 * evaluation (lower-tree-class.c) calls it: decoratorsBegin for the class's record, decoratorsClass
 * for each class decorator, decoratorsElement, decoratorsAdd and decoratorsDescribe for each
 * decorated element as its decorators and key are evaluated, then decoratorsFinish once every
 * element is defined: it makes the metadata object, applies the elements' decorators (static
 * methods and accessors first, then instance ones, then static fields, then instance fields; each
 * element's last decorator first), defines Symbol.metadata and applies the class decorators, whose
 * result the class's bindings take. A field's or an auto-accessor's initial value passes through
 * decoratorsValue as it is defined; decoratorsExtra runs a placement's extra initializers before
 * its fields, and decoratorsDone the class's after its static fields. Each decorator is called
 * with this undefined, and addInitializer refuses once its decorator returned. */
static const char ta_decorator_helper_name[] = "tinyscript:decorators.ts";
static const char ta_decorator_helper_text[] =
    "export function decoratorsBegin(): any {\n"
    "  return { classDecorators: [], elements: [], instanceExtra: [], staticExtra: [], classExtra: [], metadata: undefined };\n"
    "}\n"
    "export function decoratorsClass(record: any, decorator: any): any { record.classDecorators.push(decorator); }\n"
    "export function decoratorsElement(record: any): any {\n"
    "  const element = { decorators: [], kind: \"\", key: undefined, isStatic: false, inits: [], extra: [] };\n"
    "  record.elements.push(element);\n"
    "  return element;\n"
    "}\n"
    "export function decoratorsAdd(element: any, decorator: any): any { element.decorators.push(decorator); }\n"
    "export function decoratorsDescribe(element: any, kind: any, key: any, isStatic: any): any {\n"
    "  element.kind = [\"method\", \"getter\", \"setter\", \"accessor\", \"field\"][kind];\n"
    "  element.key = typeof key === \"number\" ? String(key) : key;\n"
    "  element.isStatic = !!isStatic;\n"
    "}\n"
    "export function decoratorsValue(element: any, receiver: any, value: any): any {\n"
    "  for (const init of element.inits) value = init.call(receiver, value);\n"
    "  for (const extra of element.extra) extra.call(receiver);\n"
    "  return value;\n"
    "}\n"
    "export function decoratorsExtra(record: any, receiver: any, isStatic: any): any {\n"
    "  for (const extra of isStatic ? record.staticExtra : record.instanceExtra) extra.call(receiver);\n"
    "}\n"
    "export function decoratorsDone(record: any, value: any): any {\n"
    "  for (const extra of record.classExtra) extra.call(value);\n"
    "}\n"
    "function context(record: any, fields: any, extra: any): any {\n"
    "  const state = { done: false };\n"
    "  fields.metadata = record.metadata;\n"
    "  fields.addInitializer = function (initializer: any): any {\n"
    "    if (state.done) throw new TypeError(\"addInitializer is called after its decorator returned\");\n"
    "    if (typeof initializer !== \"function\") throw new TypeError(\"An initializer must be a function\");\n"
    "    extra.push(initializer);\n"
    "  };\n"
    "  return [fields, state];\n"
    "}\n"
    "function elementContext(record: any, element: any, extra: any): any {\n"
    "  const key = element.key, kind = element.kind;\n"
    "  const access: any = { has(object: any): any { return key in object; } };\n"
    "  if (kind !== \"setter\") access.get = function (object: any): any { return object[key]; };\n"
    "  if (kind !== \"method\" && kind !== \"getter\") access.set = function (object: any, value: any): any { object[key] = value; };\n"
    "  return context(record, { kind, name: key, static: element.isStatic, private: false, access }, extra);\n"
    "}\n"
    "function decorated(result: any, what: any): any {\n"
    "  if (result !== undefined && typeof result !== \"function\") throw new TypeError(what + \" decorator must return a function or undefined\");\n"
    "  return result;\n"
    "}\n";
/* Its second part: C compilers need not take a longer string literal, so the text is joined. */
static const char ta_decorator_helper_apply[] =
    "function decorate(record: any, element: any, klass: any): any {\n"
    "  const decorators = element.decorators, kind = element.kind;\n"
    "  if (kind === \"field\") {\n"
    "    for (let i = decorators.length - 1; i >= 0; i--) {\n"
    "      const [fields, state] = elementContext(record, element, element.extra);\n"
    "      const init = decorated(decorators[i].call(undefined, undefined, fields), \"A field\");\n"
    "      state.done = true;\n"
    "      if (init !== undefined) element.inits.unshift(init);\n"
    "    }\n"
    "    return;\n"
    "  }\n"
    "  const target = element.isStatic ? klass : klass.prototype;\n"
    "  const extra = element.isStatic ? record.staticExtra : record.instanceExtra;\n"
    "  const descriptor: any = Object.getOwnPropertyDescriptor(target, element.key);\n"
    "  if (kind === \"accessor\") {\n"
    "    let get = descriptor.get, set = descriptor.set;\n"
    "    for (let i = decorators.length - 1; i >= 0; i--) {\n"
    "      const [fields, state] = elementContext(record, element, extra);\n"
    "      const result = decorators[i].call(undefined, { get, set }, fields);\n"
    "      state.done = true;\n"
    "      if (result === undefined) continue;\n"
    "      if (typeof result !== \"object\" || result === null) throw new TypeError(\"An accessor decorator must return an object or undefined\");\n"
    "      if (decorated(result.get, \"An accessor's get\") !== undefined) get = result.get;\n"
    "      if (decorated(result.set, \"An accessor's set\") !== undefined) set = result.set;\n"
    "      if (decorated(result.init, \"An accessor's init\") !== undefined) element.inits.unshift(result.init);\n"
    "    }\n"
    "    Object.defineProperty(target, element.key, { get, set });\n"
    "    return;\n"
    "  }\n"
    "  const slot = kind === \"getter\" ? \"get\" : kind === \"setter\" ? \"set\" : \"value\";\n"
    "  let value = descriptor[slot];\n"
    "  for (let i = decorators.length - 1; i >= 0; i--) {\n"
    "    const [fields, state] = elementContext(record, element, extra);\n"
    "    const result = decorated(decorators[i].call(undefined, value, fields), \"A method\");\n"
    "    state.done = true;\n"
    "    if (result !== undefined) value = result;\n"
    "  }\n"
    "  const changed: any = {};\n"
    "  changed[slot] = value;\n"
    "  Object.defineProperty(target, element.key, changed);\n"
    "}\n"
    "export function decoratorsFinish(record: any, klass: any): any {\n"
    "  const parent = Object.getPrototypeOf(klass);\n"
    "  const inherited = parent === null ? undefined : parent[Symbol.metadata];\n"
    "  record.metadata = Object.create(inherited === undefined ? null : inherited);\n"
    "  for (const fieldPass of [false, true])\n"
    "    for (const staticPass of [true, false])\n"
    "      for (const element of record.elements)\n"
    "        if (element.isStatic === staticPass && (element.kind === \"field\") === fieldPass) decorate(record, element, klass);\n"
    "  Object.defineProperty(klass, Symbol.metadata, { value: record.metadata, writable: true, enumerable: true, configurable: true });\n"
    "  let value = klass;\n"
    "  for (let i = record.classDecorators.length - 1; i >= 0; i--) {\n"
    "    const [fields, state] = context(record, { kind: \"class\", name: klass.name }, record.classExtra);\n"
    "    const result = decorated(record.classDecorators[i].call(undefined, value, fields), \"A class\");\n"
    "    state.done = true;\n"
    "    if (result !== undefined) value = result;\n"
    "  }\n"
    "  return value;\n"
    "}\n";

/* The decorators helper module, made the first time a decorator is read. */
bool ta_decorator_helper(const ta_module_reader *reader)
{
    ta_compilation *compilation = reader->compilation;
    ta_program *program = reader->program;
    if (program->decorator_helper) return true;
    ta_place place = ta_reader_place(reader, reader->offset);
    if (!ta_reserve_sources(compilation, program, compilation->source_count + 1)) return ta_error(&place, "too many modules");
    size_t first = sizeof ta_decorator_helper_text - 1, second = sizeof ta_decorator_helper_apply - 1;
    uint8_t *text = ta_allocate(program->scratch, first + second, 1);
    if (!text) return ta_limit(&place, "modules exceed compilation workspace");
    ta_copy(text, ta_decorator_helper_text, first);
    ta_copy(text + first, ta_decorator_helper_apply, second);
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){ta_text(ta_decorator_helper_name), {text, first + second}};
    program->decorator_helper = index + 1;
    ta_include_module(program, index);
    return true;
}

/* A pair's value whose key is name (an identifier or a string without escapes), in an object node. */
/* Which pair a search wants: the reader of its tree, and the key. */
typedef struct { const ta_module_reader *reader; const char *name; } ta_pair_query;

static bool ta_literal_pair(const ta_pair_query *query, const ta_syntax_node *object, ta_syntax_node *value)
{
    const ta_module_reader *reader = query->reader;
    const char *name = query->name;
    ta_syntax_node pair = *object;
    for (bool more = ta_node_first(&pair); more; more = ta_node_next(&pair)) {
        ta_syntax_node member = pair;
        if (ta_node_symbol(&member) == TA_GRAMMAR_object_member && !ta_node_first(&member)) continue;
        if (ta_node_symbol(&member) != TA_GRAMMAR_pair) continue;
        ta_bytes key;
        if (!ta_key_text(reader, &member, &key) || !ta_equal(key, ta_text(name))) continue;
        *value = member;
        return ta_node_field(value, TA_GRAMMAR_FIELD_value);
    }
    return false;
}

/* import(specifier, { with: { type: "..." } }): the type a literal names; nothing for other options. */
static void ta_literal_import_type(const ta_module_reader *reader, const ta_syntax_node *arguments, ta_module_request *request)
{
    ta_syntax_node options = *arguments, with, type;
    uint32_t seen = 0;
    for (bool more = ta_node_first(&options); more; more = ta_node_next(&options)) {
        ta_grammar_symbol symbol = ta_node_symbol(&options);
        if (symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
            symbol == TA_GRAMMAR_TOKEN_COMMA || ta_trivia_symbol(symbol)) continue;
        if (++seen == 2) break;
    }
    if (seen != 2 || ta_node_symbol(&options) != TA_GRAMMAR_object || !ta_literal_pair(&(ta_pair_query){reader, "with"}, &options, &with) ||
        ta_node_symbol(&with) != TA_GRAMMAR_object || !ta_literal_pair(&(ta_pair_query){reader, "type"}, &with, &type) ||
        ta_node_symbol(&type) != TA_GRAMMAR_string) return;
    ta_bytes text = ta_node_text(reader->tree, &type);
    for (size_t i = 1; i + 1 < text.length; ++i) if (text.data[i] == '\\') return;
    request->type = (ta_bytes){text.data + 1, text.length - 2};
    request->typed = true;
}

bool ta_read_direct_eval(const ta_module_reader *reader, const ta_syntax_node *node)
{
    ta_program *program = reader->program;
    if (program->linked || program->eval_imports) return true;
    ta_place place = ta_reader_place(reader, ta_node_start(node));
    ta_dynamic_import *computed = ta_allocate(program->scratch, sizeof *computed, _Alignof(ta_dynamic_import));
    if (!computed) return ta_limit(&place, "imports exceed compilation workspace");
    if (!ta_import_helper(reader)) return false;
    *computed = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), TA_IMPORT_COMPUTED, 0, false};
    program->dynamic_imports = computed;
    program->computed_imports = program->eval_imports = true;
    program->evaluate_modules = true;
    return true;
}

bool ta_read_dynamic_import(const ta_module_reader *reader, const ta_syntax_node *node)
{
    ta_program *program = reader->program;
    ta_place place = ta_reader_place(reader, ta_node_start(node));
    ta_syntax_node phase = *node, arguments = *node;
    bool phased = ta_node_field(&phase, TA_GRAMMAR_FIELD_phase);
    if (!ta_node_field(&arguments, TA_GRAMMAR_FIELD_arguments)) return ta_error(&place, "expected import() arguments");
    ta_syntax_node argument = arguments, specifier = arguments;
    bool spread = false;
    uint32_t count = 0;
    for (bool more = ta_node_first(&argument); more; more = ta_node_next(&argument)) {
        ta_grammar_symbol symbol = ta_node_symbol(&argument);
        if (symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
            symbol == TA_GRAMMAR_TOKEN_COMMA || ta_trivia_symbol(symbol)) continue;
        if (!count++) specifier = argument;
        spread = spread || symbol == TA_GRAMMAR_spread_element;
    }
    /* ImportCall (13.3.10): one AssignmentExpression and an optional second, no spread; an import
     * phase's call takes exactly one. */
    if (spread || count == 0 || count > (phased ? 1u : 2u))
        return ta_early_error(&place, phased ? "import.defer() and import.source() take one argument" :
            "import() takes a specifier and an optional options argument");
    /* A direct eval's code calls the importer its caller passed (ta_tree_eval_import): it reads no module. */
    if (program->linked && reader->compilation->wrapped.direct && !phased) return true;
    if (phased && ta_equal(ta_node_text(reader->tree, &phase), ta_text("source"))) {
        /* import.source() (source phase imports): every module this program can have is a source
         * text module, which has no source phase, so the import rejects with a SyntaxError (a
         * specifier that names none, with a TypeError) after converting the specifier. */
        ta_dynamic_import *entry = ta_allocate(program->scratch, sizeof *entry, _Alignof(ta_dynamic_import));
        if (!entry) return ta_limit(&place, "imports exceed compilation workspace");
        if (!ta_import_helper(reader)) return false;
        ta_bytes quoted = ta_node_symbol(&specifier) == TA_GRAMMAR_string ? ta_node_text(reader->tree, &specifier) : ta_text("");
        if (quoted.length == 17 && ta_equal((ta_bytes){quoted.data + 1, 15}, ta_text("<module source>"))) {
            /* The host's one module source (type 2): its module evaluated with the importer's. */
            uint32_t host = ta_import_path(reader, (ta_specifier){ta_text("\"tinyscript:module-source\""), ta_node_start(&specifier)}, false);
            if (host == UINT32_MAX || !ta_add_dependency(reader, host)) return false;
            *entry = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), TA_IMPORT_SOURCE, 2, false};
            program->dynamic_imports = entry;
            program->evaluate_modules = true;
            return true;
        }
        uint32_t source = ta_node_symbol(&specifier) == TA_GRAMMAR_string ? ta_import_source(reader, &specifier, true) : 0;
        if (source == UINT32_MAX && reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        *entry = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), TA_IMPORT_SOURCE,
            source != UINT32_MAX && source != TA_SOURCE_MISSING, false};
        program->dynamic_imports = entry;
        program->evaluate_modules = true;
        return true;
    }
    if (phased && ta_node_symbol(&specifier) == TA_GRAMMAR_string) {
        /* import.defer(m): a promise of m's deferred namespace object, the one import defer * binds
         * (ta_deferred_module). The deferred module's evaluator returns it; the namespace module's is
         * what the object calls when a key first needs m evaluated. */
        uint32_t source = ta_import_source(reader, &specifier, true);
        place.offset = ta_node_start(&specifier);
        if (source == UINT32_MAX && reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        if (source == UINT32_MAX || source == TA_SOURCE_MISSING) return ta_error(&place, "import.defer() of a module the program lacks is not supported");
        ta_include_module(program, source);
        uint32_t namespace = ta_namespace_module(reader, source), module = ta_deferred_module(reader, source);
        if (namespace == UINT32_MAX || module == UINT32_MAX || !ta_import_helper(reader)) return false;
        ta_include_module(program, namespace);
        ta_include_module(program, module);
        for (uint32_t i = 0; i < 2; ++i) {
            ta_dynamic_import *entry = ta_allocate(program->scratch, sizeof *entry, _Alignof(ta_dynamic_import));
            if (!entry) return ta_limit(&place, "imports exceed compilation workspace");
            *entry = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), i ? module : namespace, 0, false};
            program->dynamic_imports = entry;
        }
        program->evaluate_modules = true;
        return true;
    }
    if (ta_node_symbol(&specifier) != TA_GRAMMAR_string) {
        /* A computed specifier: resolved when the import() runs, among the program's modules, every
         * one of which gets a namespace module (ta_computed_import_targets); any other rejects. A
         * computed import.defer() resolves among their deferred modules, which each gets too. */
        ta_dynamic_import *computed = ta_allocate(program->scratch, sizeof *computed, _Alignof(ta_dynamic_import));
        if (!computed) return ta_limit(&place, "imports exceed compilation workspace");
        if (!ta_import_helper(reader)) return false;
        *computed = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), TA_IMPORT_COMPUTED, phased, false};
        program->dynamic_imports = computed;
        program->computed_imports = true;
        program->computed_defers = program->computed_defers || phased;
        program->evaluate_modules = true;
        return true;
    }
    uint32_t source = ta_import_source(reader, &specifier, true);
    place.offset = ta_node_start(&specifier);
    /* A specifier that names no module this program can have ('' among them) rejects when the import()
     * runs, as a host's loader rejects it; a refusal already reported stands. */
    if (source == UINT32_MAX && reader->compilation->status != TA_TINYSCRIPT_OK) return false;
    if (source == UINT32_MAX) source = TA_SOURCE_MISSING;
    if (source == TA_SOURCE_MISSING) {
        /* A module the request does not have: the import() rejects when it runs (ta_tree_evaluator). */
        ta_dynamic_import *missing = ta_allocate(program->scratch, sizeof *missing, _Alignof(ta_dynamic_import));
        if (!missing) return ta_limit(&place, "imports exceed compilation workspace");
        if (!ta_import_helper(reader)) return false;
        *missing = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), TA_IMPORT_MISSING, false, false};
        program->dynamic_imports = missing;
        program->evaluate_modules = true;
        return true;
    }
    /* The type the options name, when they are an object literal whose with is one with a string
     * type: the module the compilation reads; the helper checks the options at run time and refuses
     * a type that differs. */
    ta_module_request request = {.offset = place.offset};
    if (count > 1) ta_literal_import_type(reader, &arguments, &request);
    /* Options the compilation cannot read, of a .json source: only type "json" loads it, which the
     * helper checks when the import() runs. */
    if (count > 1 && !request.typed && ta_json_name(reader->compilation->sources[source].name))
        request.type = ta_text("json"), request.typed = true;
    source = ta_requested_module(reader, source, &request);
    if (source == UINT32_MAX || !ta_import_helper(reader)) return false;
    uint32_t namespace = ta_namespace_module(reader, source);
    ta_dynamic_import *entry = ta_allocate(program->scratch, sizeof *entry, _Alignof(ta_dynamic_import));
    if (namespace == UINT32_MAX || !entry) return namespace != UINT32_MAX ? ta_limit(&place, "imports exceed compilation workspace") : false;
    ta_include_module(program, source);
    ta_include_module(program, namespace);
    *entry = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(node), namespace,
        !request.typed ? 0 : ta_equal(request.type, ta_text("json")) ? 1 : ta_equal(request.type, ta_text("bytes")) ? 3 : 2, false};
    program->dynamic_imports = entry;
    program->evaluate_modules = true;
    return true;
}

/* Whether a computed import() cannot name the source: a built-in module, a JSON source (whose
 * type an import() must name) or package.json, or a generated JSON, text, bytes or deferred module. */
static bool ta_unnamed_by_import(ta_bytes name)
{
    ta_bytes end = name.length >= 5 ? (ta_bytes){name.data + name.length - 5, 5} : ta_text("");
    ta_bytes end6 = name.length >= 6 ? (ta_bytes){name.data + name.length - 6, 6} : ta_text("");
    ta_bytes end9 = name.length >= 9 ? (ta_bytes){name.data + name.length - 9, 9} : ta_text("");
    return (name.length >= 11 && ta_equal((ta_bytes){name.data, 11}, ta_text("tinyscript:"))) ||
           ta_equal(end, ta_text(".json")) || ta_equal(end, ta_text("#json")) || ta_equal(end, ta_text("#text")) ||
           ta_equal(end6, ta_text("#bytes")) || ta_equal(end9, ta_text("#deferred"));
}

void ta_computed_import_candidates(ta_compilation *compilation, ta_program *program)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    if (!program->computed_imports) return;
    for (uint32_t source = 0; source < request->source_count; ++source) {
        bool script = false;
        for (uint32_t i = 0; i < request->script_count; ++i) script |= request->scripts[i].source == source;
        /* The compilation's copy of the source: the request's array is the host's, which may have
         * moved since, as a load callback that adds a source to it grows it. */
        if (!script && !ta_unnamed_by_import(compilation->sources[source].name)) ta_include_module(program, source);
    }
}

bool ta_computed_import_targets(ta_compilation *compilation, ta_program *program)
{
    if (!program->computed_imports) return true;
    const ta_dynamic_import *first = program->dynamic_imports;
    ta_source_tree tree = {.text = compilation->sources[first->source].text, .source = first->source,
        .facts = program->sources[first->source]};
    const ta_module_reader reader = {compilation, &tree, program, first->offset};
    /* The modules read so far, not those this adds: a JSON module needs its type named, and the
     * helper and the built-in modules are no import()'s to name. */
    for (uint32_t offset = 0, count = program->module_count; offset < count; ++offset) {
        uint32_t source = program->modules[offset];
        ta_bytes name = compilation->sources[source].name;
        if (program->namespace_target[source] || source + 1 == program->import_helper || ta_unnamed_by_import(name)) continue;
        if (!program->namespace_module[source]) {
            uint32_t namespace = ta_namespace_module(&reader, source);
            if (namespace == UINT32_MAX) return false;
            ta_include_module(program, namespace);
        }
        if (!program->computed_defers) continue;
        uint32_t deferred = ta_deferred_module(&reader, source);
        if (deferred == UINT32_MAX) return false;
        ta_include_module(program, deferred);
    }
    return true;
}

static const ta_resolved_source *ta_reader_resolved(const ta_module_reader *reader);
static bool ta_unloaded_import(const ta_module_reader *reader, const ta_place *place);

/* Whether a module-scope import binding of this name is read or called anywhere in the source as a
 * value: a reference the resolver made to it. A name used only in types has none. */
static bool ta_value_used(const ta_module_reader *reader, ta_bytes name)
{
    const ta_resolved_source *resolved = ta_reader_resolved(reader);
    for (uint32_t b = 0; b < resolved->binding_count; ++b) {
        const ta_resolved_binding *binding = &resolved->bindings[b];
        if (binding->kind != TA_BIND_IMPORT || resolved->scopes[binding->scope].kind != TA_SCOPE_MODULE ||
            !ta_equal(binding->name, name)) continue;
        return binding->exported || binding->first_use != TA_RESOLVE_NONE;
    }
    /* No binding found: keep the import, as before. */
    return true;
}

bool ta_imports(const ta_module_reader *reader, const ta_syntax_node *statement)
{
    ta_program *program = reader->program;
    uint32_t start = program->import_count;
    ta_ts_declaration *types_before = reader->tree->facts->type_names;
    bool type_only = false, bindings = false, has_source = false, has_attributes = false, deferred = false, phased = false;
    uint32_t namespace_import = UINT32_MAX;
    ta_syntax_node child = *statement, specifier = *statement, attributes = *statement;
    if (!ta_plain_keywords(reader, statement)) return false;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_type) type_only = true;
        /* An import phase: import source x binds its module's source (ta_source_phase_module);
         * import defer * as ns binds its module's deferred namespace object (ta_deferred_module). */
        else if (symbol == TA_GRAMMAR_kw_source) {
            phased = true;
        } else if (symbol == TA_GRAMMAR_identifier && phased) {
            ta_import *item = ta_new_import(reader, ta_node_start(&child));
            if (!item) return false;
            item->original = ta_text("moduleSource");
            if (!ta_import_binding(reader, &child, item)) return false;
            bindings = true;
        } else if (symbol == TA_GRAMMAR_kw_defer) {
            deferred = true;
        } else if (symbol == TA_GRAMMAR_namespace_import) { /* import defer's, outside a clause. */
            ta_syntax_node name = child;
            ta_place place = ta_reader_place(reader, ta_node_start(&child));
            if (!ta_plain_keywords(reader, &child)) return false;
            if (!ta_last_identifier(&child, &name)) return ta_error(&place, "expected identifier");
            ta_import *item = ta_new_import(reader, ta_node_start(&child));
            if (!item) return false;
            item->original = ta_namespace_binding();
            if (!ta_import_binding(reader, &name, item)) return false;
            namespace_import = program->import_count - 1;
            bindings = true;
        } else if (symbol == TA_GRAMMAR_import_attributes) {
            attributes = child;
            has_attributes = true;
        } else if (symbol == TA_GRAMMAR_import_clause) {
            ta_syntax_node part = child;
            for (bool parts = ta_node_first(&part); parts; parts = ta_node_next(&part)) {
                ta_grammar_symbol kind = ta_node_symbol(&part);
                if (!ta_plain_keywords(reader, &part)) return false;
                /* The default's name is an identifier of the clause (JavaScript) or its own node. */
                if (kind == TA_GRAMMAR_identifier || kind == TA_GRAMMAR_import_default_name || kind == TA_GRAMMAR_namespace_import) {
                    ta_syntax_node name = part;
                    ta_place place = ta_reader_place(reader, ta_node_start(&part));
                    if (kind != TA_GRAMMAR_identifier && !ta_last_identifier(&part, &name)) return ta_error(&place, "expected identifier");
                    ta_import *item = ta_new_import(reader, ta_node_start(&part));
                    if (!item) return false;
                    item->original = kind == TA_GRAMMAR_namespace_import ? ta_namespace_binding() : ta_text("default");
                    if (!ta_import_binding(reader, &name, item)) return false;
                    if (kind == TA_GRAMMAR_namespace_import) namespace_import = program->import_count - 1;
                    bindings = true;
                } else if (kind == TA_GRAMMAR_named_imports) {
                    ta_syntax_node named = part;
                    for (bool names = ta_node_first(&named); names; names = ta_node_next(&named)) {
                        if (ta_node_symbol(&named) != TA_GRAMMAR_import_specifier) continue;
                        if (!ta_plain_keywords(reader, &named) || !ta_named_import(reader, &named, type_only)) return false;
                        bindings = true;
                    }
                }
            }
        }
    }
    has_source = ta_node_field(&specifier, TA_GRAMMAR_FIELD_source);
    ta_place place = ta_reader_place(reader, ta_node_start(statement));
    if (!has_source) return ta_error(&place, "expected a module specifier");
    ta_bytes written = ta_node_text(reader->tree, &specifier);
    for (ta_ts_declaration *type = reader->tree->facts->type_names; type != types_before; type = type->next)
        if (type->kind == TA_TYPE_NAME_IMPORT) type->import->specifier = written;
    ta_module_request request = {.offset = ta_node_start(&specifier)};
    if (has_attributes && !ta_attributes(reader, &attributes, &request)) return false;
    /* An import of types only is erased with its module, as TypeScript
     * erases it: import type, and braces whose every specifier is a type. In
     * a TypeScript module, so is one none of whose bindings is used as a
     * value (tsc's default, without verbatimModuleSyntax): `import "x"`,
     * which binds nothing, stays. */
    bool used = !bindings || !ta_typescript_name(reader->compilation->sources[reader->tree->source].name);
    for (uint32_t index = start; !used && index < program->import_count; ++index)
        used = ta_value_used(reader, program->imports[index].name);
    if (type_only || (bindings && program->import_count == start) || !used) {
        program->import_count = start;
        return true;
    }
    /* A name two imports of the module bind: an early error (16.2.1.1), found before the module the
     * import names is read. */
    for (uint32_t index = start; index < program->import_count; ++index)
        for (uint32_t previous = 0; previous < index; ++previous)
            if (program->imports[previous].source == program->imports[index].source &&
                ta_equal(program->imports[previous].name, program->imports[index].name)) {
                ta_place twice = ta_reader_place(reader, program->imports[index].offset);
                return ta_early_error(&twice, "duplicate import");
            }
    if (phased) {
        /* GetModuleSource (source phase imports): the host's one module source, which
         * "<module source>" names; a source text module has none, which is a SyntaxError of linking. */
        place.offset = ta_node_start(&specifier);
        ta_bytes quoted = ta_node_text(reader->tree, &specifier);
        bool host = quoted.length == 17 && ta_equal((ta_bytes){quoted.data + 1, 15}, ta_text("<module source>"));
        uint32_t found = host ? ta_import_path(reader, (ta_specifier){ta_text("\"tinyscript:module-source\""), place.offset}, false) :
            ta_import_source(reader, &specifier, false);
        if (found == UINT32_MAX) return ta_unloaded_import(reader, &place);
        if (!host) return ta_early_error(&place, "a source text module has no source phase");
        if (!ta_add_dependency(reader, found)) return false;
        for (uint32_t index = start; index < program->import_count; ++index) program->imports[index].target = found;
        return true;
    }
    uint32_t source = ta_import_source(reader, &specifier, false);
    place.offset = ta_node_start(&specifier);
    if (source == UINT32_MAX) return ta_unloaded_import(reader, &place);
    source = ta_requested_module(reader, source, &request);
    if (source != UINT32_MAX && deferred) {
        /* The module is read with the program but is no dependency: its namespace module gets an
         * evaluator, as an import()'s does (ta_plan_dynamic_imports), which the deferred namespace
         * calls when a key first needs the module evaluated. */
        if (namespace_import == UINT32_MAX) return ta_early_error(&place, "import defer takes only a namespace import");
        ta_include_module(program, source);
        uint32_t namespace = ta_namespace_module(reader, source), module = ta_deferred_module(reader, source);
        ta_dynamic_import *entry = ta_allocate(program->scratch, sizeof *entry, _Alignof(ta_dynamic_import));
        if (namespace == UINT32_MAX || module == UINT32_MAX) return false;
        if (!entry) return ta_limit(&place, "imports exceed compilation workspace");
        if (!ta_import_helper(reader) || !ta_add_dependency(reader, module)) return false;
        ta_include_module(program, namespace);
        *entry = (ta_dynamic_import){program->dynamic_imports, reader->tree->source, ta_node_start(statement), namespace, 0, true};
        program->dynamic_imports = entry;
        program->evaluate_modules = true;
        program->imports[namespace_import].target = module;
        return true;
    }
    if (source == UINT32_MAX || !ta_add_dependency(reader, source)) return false;
    program->plans[reader->tree->source].last_dependency->specifier = written;
    uint32_t namespace = source;
    if (namespace_import != UINT32_MAX) {
        ta_import *item = &program->imports[namespace_import];
        if (ta_reader_resolved(reader)->direct_eval || ta_value_used(reader, item->name)) {
            namespace = ta_namespace_module(reader, source);
            if (namespace == UINT32_MAX || !ta_add_dependency(reader, namespace)) return false;
        } else item->namespace_unused = true;
    }
    for (uint32_t index = start; index < program->import_count; ++index)
        program->imports[index].target = index == namespace_import ? namespace : source;
    for (ta_ts_declaration *type = reader->tree->facts->type_names; type != types_before; type = type->next)
        if (type->kind == TA_TYPE_NAME_IMPORT) type->import->target = source;
    return true;
}

bool ta_add_export(const ta_module_reader *reader, ta_export_entry entry)
{
    ta_program *program = reader->program;
    ta_export_entry *copy = ta_allocate(program->scratch, sizeof *copy, _Alignof(ta_export_entry));
    if (!copy) {
        ta_place place = ta_reader_place(reader, reader->offset);
        return ta_limit(&place, "module exports exceed workspace");
    }
    *copy = entry;
    copy->next = NULL;
    if (!copy->offset) copy->offset = reader->offset;
    copy->source = reader->tree->source;
    if (program->last_export) program->last_export->next = copy;
    else program->exports = copy;
    program->last_export = copy;
    return true;
}

/* The name a TypeScript declaration after export declares as a type:
 * export interface N, export type N = ..., export declare ... N, and an overload's. */
bool ta_exported_type(const ta_module_reader *reader, const ta_syntax_node *declaration)
{
    ta_grammar_symbol symbol = ta_node_symbol(declaration);
    ta_bytes name = {0};
    if (symbol == TA_GRAMMAR_interface_declaration || symbol == TA_GRAMMAR_type_alias_declaration) {
        ta_syntax_node field = *declaration;
        if (ta_node_field(&field, TA_GRAMMAR_FIELD_name)) name = ta_node_text(reader->tree, &field);
    } else {
        /* declare [abstract] const|let|var|function|class|enum|namespace|module N, function N(...) */
        ta_bytes head = ta_node_text(reader->tree, declaration);
        size_t at = 0, words = 0;
        while (at < head.length && words < 4) {
            while (at < head.length && (head.data[at] == ' ' || head.data[at] == '\t' ||
                                        head.data[at] == '\n' || head.data[at] == '\r')) ++at;
            size_t begin = at;
            while (at < head.length) {
                uint8_t byte = head.data[at];
                if (!((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
                      byte == '_' || byte == '$' || byte >= 0x80)) break;
                ++at;
            }
            if (at == begin) break;
            name = (ta_bytes){head.data + begin, at - begin};
            ++words;
            if (!ta_equal(name, ta_text("declare")) && !ta_equal(name, ta_text("abstract")) &&
                !ta_equal(name, ta_text("const")) && !ta_equal(name, ta_text("let")) && !ta_equal(name, ta_text("var")) &&
                !ta_equal(name, ta_text("function")) && !ta_equal(name, ta_text("class")) && !ta_equal(name, ta_text("enum")) &&
                !ta_equal(name, ta_text("namespace")) && !ta_equal(name, ta_text("module"))) break;
            name = (ta_bytes){0};
        }
    }
    if (!name.length) return true;
    return ta_add_export(reader, (ta_export_entry){.target = UINT32_MAX, .name = name, .local = name, .type = true});
}

/* An export statement that declares nothing: export {...} [from], export *
 * [as N] from, and their type-only forms, which are erased. Sets handled. */
bool ta_exports(const ta_module_reader *reader, const ta_syntax_node *statement, bool *handled)
{
    *handled = false;
    bool type_only = false, star = false, namespace_export = false, from = false, has_clause = false, has_attributes = false;
    bool value_entry = false;
    ta_bytes namespace_name = {0};
    ta_syntax_node child = *statement, clause = *statement, specifier = *statement, attributes = *statement;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_type) type_only = true;
        else if (symbol == TA_GRAMMAR_kw_from) from = true;
        else if (symbol == TA_GRAMMAR_kw_as) namespace_export = true;
        else if (symbol == TA_GRAMMAR_import_attributes) {
            attributes = child;
            has_attributes = true;
        } else if (symbol == TA_GRAMMAR_export_clause) {
            clause = child;
            has_clause = true;
        } else if (symbol == TA_GRAMMAR_import_name && namespace_export) {
            if (!ta_export_name(reader, &child, &namespace_name)) return false;
        } else if (ta_equal(ta_node_text(reader->tree, &child), ta_text("*"))) star = true;
    }
    if (!has_clause && !star) return true;
    *handled = true;
    if (!ta_plain_keywords(reader, statement)) return false;
    /* The specifiers, as many as the clause has (a bundle's export lists name hundreds). */
    uint32_t specifiers = 0, count = 0;
    ta_syntax_node item = clause;
    for (bool more = has_clause && ta_node_first(&item); more; more = ta_node_next(&item))
        specifiers += ta_node_symbol(&item) == TA_GRAMMAR_export_specifier;
    ta_export_entry *entries = ta_allocate(reader->program->scratch, (size_t)specifiers * sizeof *entries + 1, _Alignof(ta_export_entry));
    ta_syntax_node *locals = ta_allocate(reader->program->scratch, (size_t)specifiers * sizeof *locals + 1, _Alignof(ta_syntax_node));
    if (!entries || !locals) {
        ta_place at = ta_reader_place(reader, ta_node_start(statement));
        return ta_limit(&at, "modules exceed compilation workspace");
    }
    if (has_clause) {
        item = clause;
        for (bool more = ta_node_first(&item); more; more = ta_node_next(&item)) {
            if (ta_node_symbol(&item) != TA_GRAMMAR_export_specifier) continue;
            ta_place place = ta_reader_place(reader, ta_node_start(&item));
            if (!ta_plain_keywords(reader, &item)) return false;
            ta_syntax_node first = item, name = item, alias = item;
            bool type = ta_node_first(&first) && ta_node_symbol(&first) == TA_GRAMMAR_kw_type;
            ta_export_entry entry = {.target = UINT32_MAX, .offset = ta_node_start(&item), .type = type || type_only};
            if (!entry.type) value_entry = true;
            if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return ta_error(&place, "unexpected token in supported syntax");
            if (!ta_export_name(reader, &name, &entry.local)) return false;
            entry.name = entry.local;
            if (ta_node_field(&alias, TA_GRAMMAR_FIELD_alias) && !ta_export_name(reader, &alias, &entry.name)) return false;
            locals[count] = name;
            entries[count++] = entry;
        }
    }
    /* A named clause of only type specifiers is erased with its module, as `export type` is; its
     * names stay as types for importers, without reading the module it names. */
    bool erased = type_only || (has_clause && count != 0 && !value_entry);
    uint32_t source = UINT32_MAX;
    ta_place place = ta_reader_place(reader, ta_node_start(statement));
    /* export * as N of a name an earlier export of the module has: an early error (16.2.1.1), found
     * before the module it names is read. */
    if (namespace_export && !type_only) {
        const ta_module_binding *own = ta_own_binding(reader->program, reader->tree->source, namespace_name);
        bool twice = own != NULL && own->exported;
        for (const ta_export_entry *e = reader->program->exports; e && !twice; e = e->next)
            twice = e->source == reader->tree->source && !e->type && e->name.length && ta_equal(e->name, namespace_name);
        if (twice) return ta_early_error(&place, "duplicate export name");
    }
    if (from) {
        if (!ta_node_field(&specifier, TA_GRAMMAR_FIELD_source)) return ta_error(&place, "expected a module specifier");
        if (!erased) {
            source = ta_import_source(reader, &specifier, false);
            place.offset = ta_node_start(&specifier);
            if (source == UINT32_MAX) return ta_error(&place, "export must name a supplied relative JS or TS file");
        }
        ta_module_request request = {.offset = ta_node_start(&specifier)};
        if (has_attributes && !ta_attributes(reader, &attributes, &request)) return false;
        if (!erased) {
            source = ta_requested_module(reader, source, &request);
            if (source == UINT32_MAX || !ta_add_dependency(reader, source)) return false;
            reader->program->plans[reader->tree->source].last_dependency->specifier = ta_node_text(reader->tree, &specifier);
        }
    } else if (star) return ta_early_error(&place, "export * requires from");
    if (type_only && star) {
        /* A type-only star re-export is erased at runtime, but records its written specifier
         * so a later type link can follow the same source's value dependency edge. */
        if (namespace_export || !ta_typescript_name(reader->compilation->sources[reader->tree->source].name)) return true;
        ta_ts_declaration *forward = ta_type_import_add(reader, &(ta_import){
            .source = reader->tree->source, .offset = ta_node_start(statement)});
        if (!forward) return false;
        forward->import->specifier = ta_node_text(reader->tree, &specifier);
        return ta_add_export(reader, (ta_export_entry){.target = UINT32_MAX, .offset = ta_node_start(statement),
            .type = true, .forward = forward});
    }
    if (namespace_export) {
        uint32_t module = ta_namespace_module(reader, source);
        if (module == UINT32_MAX || !ta_add_dependency(reader, module) ||
            !ta_add_export(reader, (ta_export_entry){.target = module, .name = namespace_name,
                                                     .local = ta_namespace_binding()})) return false;
    } else if (star) {
        if (!ta_add_export(reader, (ta_export_entry){.target = source})) return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        entries[i].target = source;
        if (from && entries[i].type) {
            ta_ts_declaration *forward = ta_type_import_add(reader, &(ta_import){
                .original = entries[i].local, .offset = entries[i].offset});
            if (!forward) return false;
            forward->import->specifier = ta_node_text(reader->tree, &specifier);
            forward->import->target = source;
            entries[i].forward = forward;
        }
        if (source == UINT32_MAX && !entries[i].type) {
            ta_syntax_node inner = locals[i];
            ta_bytes local;
            if (!ta_node_first(&inner)) return false;
            if (ta_node_symbol(&inner) == TA_GRAMMAR_string) { /* export { "a" } names no binding (16.2.3.1). */
                ta_place at = ta_reader_place(reader, ta_node_start(&inner));
                return ta_early_error(&at, "a string names no local binding in an export without from");
            }
            if (!ta_binding_name(reader, &inner, &local)) return false;
        }
        if (!ta_add_export(reader, entries[i])) return false;
    }
    return true;
}

uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (!program->functions[index].script && !program->functions[index].rebound && !program->functions[index].closure_entry &&
            program->functions[index].specialization == NULL &&
            program->functions[index].source == source &&
            ta_equal(program->functions[index].name, name))
            return index;
    return UINT32_MAX;
}

const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name)
{
    for (const ta_module_binding *b = p->bindings; b; b = b->next)
        if (b->source == source && ta_equal(b->name, name)) return b;
    return NULL;
}

bool ta_add_module_step(const ta_module_reader *reader, ta_module_step step)
{
    ta_program *p = reader->program;
    ta_module_plan *plan = &p->plans[reader->tree->source];
    ta_module_step *added = ta_allocate(p->scratch, sizeof *added, _Alignof(ta_module_step));
    if (!added) {
        ta_place place = ta_reader_place(reader, step.begin);
        return ta_limit(&place, "module initialization exceeds workspace");
    }
    *added = step;
    if (plan->last) plan->last->next = added;
    else plan->first = added;
    plan->last = added;
    return true;
}

void ta_append_binding(ta_program *p, ta_module_binding *b)
{
    if (p->last_binding) p->last_binding->next = b;
    else p->bindings = b;
    p->last_binding = b;
}

/* The source's resolved tables, made at its scan. */
static const ta_resolved_source *ta_reader_resolved(const ta_module_reader *reader)
{
    return &reader->tree->facts->tree_facts->resolved;
}

/* A new binding of the module, of kind, for a name its declaration binds at offset; the module's
 * earlier one when a var repeats a var (*repeated); NULL refuses. */
typedef struct { const ta_module_binding *kind; ta_bytes name; uint32_t offset; } ta_module_name_request;

static ta_module_binding *ta_new_module_binding(const ta_module_reader *reader, const ta_module_name_request *request,
                                                const ta_module_binding **repeated)
{
    ta_program *p = reader->program;
    ta_place place = ta_reader_place(reader, request->offset);
    uint32_t source = reader->tree->source;
    *repeated = NULL;
    if (ta_equal(request->name, ta_text("eval")) || ta_equal(request->name, ta_text("arguments"))) {
        ta_early_error(&place, "eval and arguments cannot be bound in strict code");
        return NULL;
    }
    /* A var may repeat a var, including one a nested statement hoisted: the step assigns the one
     * binding. */
    const ta_module_binding *previous = ta_own_binding(p, source, request->name);
    if (previous && request->kind->hoisted && previous->hoisted) *repeated = previous;
    else if (previous || ta_find_function(p, source, request->name) != UINT32_MAX) {
        ta_early_error(&place, "duplicate module binding");
        return NULL;
    }
    ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
    if (!b) {
        ta_limit(&place, "module bindings exceed workspace");
        return NULL;
    }
    *b = *request->kind;
    b->name = request->name;
    b->source = source;
    b->index = *repeated ? (*repeated)->index : p->binding_count;
    return b;
}

/* A module declarator whose target is a pattern: a binding per name it declares (the resolve
 * pass's, in the module's scope), and one step that evaluates the initializer and binds them. */
static bool ta_module_pattern(const ta_module_reader *reader, const ta_syntax_node *declarator, const ta_module_binding *kind)
{
    ta_program *p = reader->program;
    const ta_resolved_source *resolved = ta_reader_resolved(reader);
    uint32_t begin = ta_node_start(declarator), end = ta_node_end(declarator);
    for (uint32_t i = 0; i < resolved->binding_count; ++i) {
        const ta_resolved_binding *name = &resolved->bindings[i];
        if (name->start < begin || name->start >= end || name->scope != 0 ||
            (name->kind != TA_BIND_VAR && name->kind != TA_BIND_LET && name->kind != TA_BIND_CONST)) continue;
        const ta_module_binding *repeated;
        ta_module_binding *b = ta_new_module_binding(reader, &(ta_module_name_request){kind, name->name, name->start}, &repeated);
        if (!b) return false;
        if (repeated) continue;
        ++p->binding_count;
        b->type = TA_DYNAMIC;
        b->bits = ta_tag_prefix(TA_VOID);
        ta_append_binding(p, b);
    }
    ta_syntax_node value = *declarator;
    if (!ta_node_field(&value, TA_GRAMMAR_FIELD_value)) {
        ta_place place = ta_reader_place(reader, end);
        return ta_error(&place, "unexpected token in supported syntax");
    }
    p->evaluate_modules = true;
    if (!ta_add_module_step(reader, (ta_module_step){.begin = begin, .end = end})) return false;
    p->plans[reader->tree->source].last->pattern = true;
    return true;
}

/* A one-node initializer's constant: a number (not a bigint), a negated one, a string, null, true
 * or false; TA_DYNAMIC for anything else. */
typedef struct {
    ta_module_binding *binding; /* Its literal and bits are written. */
    uint8_t kind; /* Out: the constant's type. */
} ta_module_constant_result;

static bool ta_module_constant(const ta_module_reader *reader, const ta_syntax_node *value, ta_module_constant_result *result)
{
    ta_module_binding *b = result->binding;
    uint8_t *kind = &result->kind;
    ta_grammar_symbol symbol = ta_node_symbol(value);
    ta_syntax_node number = *value;
    bool negative = false;
    if (symbol == TA_GRAMMAR_prefixed_unary_expression) {
        ta_syntax_node operator = *value;
        negative = ta_node_field(&operator, TA_GRAMMAR_FIELD_operator) && ta_node_symbol(&operator) == TA_GRAMMAR_unary_minus &&
            ta_node_field(&number, TA_GRAMMAR_FIELD_argument) && ta_node_symbol(&number) == TA_GRAMMAR_number;
    }
    ta_bytes text = ta_node_text(reader->tree, &number);
    b->literal = (ta_literal){text, TA_WORD};
    *kind = TA_DYNAMIC;
    if ((negative || symbol == TA_GRAMMAR_number) && !(text.length > 1 && text.data[text.length - 1] == 'n')) {
        double n;
        b->literal.kind = TA_LITERAL_NUMBER;
        if (!ta_parse_number(text, TA_NUMBER_SOURCE, &n)) {
            ta_place place = ta_reader_place(reader, ta_node_start(&number));
            return ta_error(&place, "invalid module number");
        }
        b->bits = (ta_binary64){.number = negative ? -n : n}.bits;
        *kind = TA_NUMBER;
    } else if (symbol == TA_GRAMMAR_string) {
        b->literal.kind = TA_LITERAL_STRING;
        *kind = TA_STRING;
    } else if (symbol == TA_GRAMMAR_kw_null) *kind = TA_NULL;
    else if (symbol == TA_GRAMMAR_kw_true || symbol == TA_GRAMMAR_kw_false) {
        *kind = TA_BOOLEAN;
        b->bits = symbol == TA_GRAMMAR_kw_true;
    } else if (symbol == TA_GRAMMAR_number) b->literal.kind = TA_LITERAL_NUMBER;
    return true;
}

/* One declarator of a module's declaration: its binding and the step that initializes it. */
static bool ta_module_declarator(const ta_module_reader *reader, const ta_syntax_node *declarator, ta_declaration_flags flags)
{
    ta_program *p = reader->program;
    bool writable = flags.writable, hoisted = flags.hoisted;
    ta_module_binding kind = {.writable = writable, .exported = flags.exported, .hoisted = hoisted};
    ta_syntax_node target = *declarator, name = *declarator;
    ta_place place = ta_reader_place(reader, ta_node_start(declarator));
    if (!ta_node_field(&target, TA_GRAMMAR_FIELD_name)) return ta_error(&place, "unexpected token in supported syntax");
    /* A using declarator's name is the identifier itself, no binding target: its value is never a
     * constant, since the step that evaluates it adds the resource the module's end disposes of. */
    bool using = ta_node_symbol(&target) == TA_GRAMMAR_identifier;
    if (!using && !ta_node_first(&target)) return ta_error(&place, "unexpected token in supported syntax");
    if (ta_node_symbol(&target) != TA_GRAMMAR_identifier) return ta_module_pattern(reader, declarator, &kind);
    name = target;
    ta_bytes text;
    if (!ta_binding_name(reader, &name, &text)) return false;
    const ta_module_binding *repeated;
    ta_module_binding *b = ta_new_module_binding(reader, &(ta_module_name_request){&kind, text, ta_node_start(&name)}, &repeated);
    if (!b) return false;
    /* export var a, a: a name the module exports twice (16.2.1.1, ExportedNames). */
    if (repeated && flags.exported && repeated->exported) return ta_early_error(&place, "duplicate export name");
    uint8_t value_kind = TA_VOID;
    ta_syntax_node value = *declarator;
    if (ta_node_field(&value, TA_GRAMMAR_FIELD_value)) {
        b->begin = ta_node_start(&value);
        b->end = ta_node_end(&value);
        ta_module_constant_result constant = {b, TA_DYNAMIC};
        if (!using && !ta_module_constant(reader, &value, &constant)) return false;
        value_kind = constant.kind;
        if (value_kind == TA_DYNAMIC) p->evaluate_modules = true;
        if (!writable && !using && ta_node_symbol(&value) == TA_GRAMMAR_array) b->holds = TA_ARRAY;
    } else if (!writable) return ta_error(&place, "const requires a module initializer");
    /* The binding holds what its initializer is, its annotation erased: every function of the program
     * reads its global, so no lowering can widen it, and a value any TypeScript annotation lets in
     * (x as any, a call returning any, let x!: T) is stored as JavaScript stores it. A const of a
     * constant keeps the constant's type; anything else is a tagged value. */
    b->type = writable || value_kind == TA_VOID ? TA_DYNAMIC : value_kind;
    if (b->type == TA_VOID) b->type = TA_DYNAMIC;
    if (b->type == TA_DYNAMIC && value_kind != TA_NUMBER) b->bits |= ta_tag_prefix(value_kind);
    if (repeated) {
        b->type = TA_DYNAMIC;
        b->holds = 0;
        p->evaluate_modules = true;
        return !b->end || ta_add_module_step(reader, (ta_module_step){.binding = b, .begin = b->begin, .end = b->end});
    }
    ta_append_binding(p, b);
    ++p->binding_count;
    return (hoisted && !b->end) || ta_add_module_step(reader, (ta_module_step){.binding = b, .begin = b->begin, .end = b->end});
}

bool ta_module_declaration(const ta_module_reader *reader, const ta_syntax_node *declaration, ta_declaration_flags flags)
{
    ta_syntax_node child = *declaration;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child))
        if (ta_node_symbol(&child) == TA_GRAMMAR_variable_declarator && !ta_module_declarator(reader, &child, flags)) return false;
    return true;
}

static bool ta_class_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression;
}

/* A var inside a top-level statement belongs to the module's scope, as
 * one in a function body belongs to the function. Nested functions and
 * classes keep their own. The statement's step assigns it when it runs.
 * A private name outside every class body is an early error (AllPrivateNamesValid,
 * 16.1.1 and 16.2.1.1). */
bool ta_hoist_module_vars(const ta_module_reader *reader, const ta_syntax_node *statement)
{
    ta_program *p = reader->program;
    ta_node_walk walk;
    ta_walk_begin(&walk, statement);
    for (bool skip = false; ta_walk_next(&walk, skip);) {
        ta_grammar_symbol symbol = ta_node_symbol(&walk.node);
        skip = ta_class_symbol(symbol);
        if (symbol == TA_GRAMMAR_private_property_identifier) {
            ta_place place = ta_reader_place(reader, ta_node_start(&walk.node));
            return ta_early_error(&place, "private name outside a class body");
        }
    }
    const ta_resolved_source *resolved = ta_reader_resolved(reader);
    uint32_t begin = ta_node_start(statement), end = ta_node_end(statement);
    ta_module_binding kind = {.writable = true, .hoisted = true};
    for (uint32_t i = 0; i < resolved->binding_count; ++i) {
        const ta_resolved_binding *name = &resolved->bindings[i];
        if (name->start < begin || name->start >= end || name->scope != 0 || name->kind != TA_BIND_VAR) continue;
        ta_place place = ta_reader_place(reader, name->start);
        const ta_module_binding *previous = ta_own_binding(p, reader->tree->source, name->name);
        if (previous) {
            if (!previous->hoisted) return ta_early_error(&place, "duplicate module binding");
            continue;
        }
        const ta_module_binding *repeated;
        ta_module_binding *b = ta_new_module_binding(reader, &(ta_module_name_request){&kind, name->name, name->start}, &repeated);
        if (!b) return false;
        ++p->binding_count;
        b->type = TA_DYNAMIC;
        b->bits = ta_tag_prefix(TA_VOID);
        ta_append_binding(p, b);
    }
    return true;
}

/* The value-import edge a type-only import follows, if the module was read for a value. */
static uint32_t ta_type_import_target(const ta_program *program, uint32_t source, const ta_type_import *type)
{
    if (type->target != UINT32_MAX) return type->target;
    if (!program->plans || type->specifier.length < 2) return UINT32_MAX;
    uint32_t found = UINT32_MAX;
    for (const ta_dependency *edge = program->plans[source].dependency; edge; edge = edge->next) {
        if (edge->specifier.length != type->specifier.length ||
            !ta_equal((ta_bytes){edge->specifier.data + 1, edge->specifier.length - 2},
                      (ta_bytes){type->specifier.data + 1, type->specifier.length - 2})) continue;
        if (found != UINT32_MAX && found != edge->source) return UINT32_MAX;
        found = edge->source;
    }
    return found;
}

typedef struct {
    uint32_t source;
    bool type_only;
    ta_bytes name;
    ta_export_entry *forward;
} ta_export_request;

/* A declaration and an imported type share the local type namespace. Merged names
 * are still types, but no single declaration describes all of their fields. */
static ta_resolution ta_resolve_local_type(const ta_program *program, ta_export_request local)
{
    ta_resolution found = {.function = UINT32_MAX, .kind = TA_RESOLVED_NONE};
    if (local.source < program->source_capacity && program->sources[local.source] != NULL)
        for (const ta_ts_declaration *decl = program->sources[local.source]->type_names; decl; decl = decl->next) {
            if (decl->scope_end || !ta_equal(decl->name, local.name)) continue;
            if (found.type) return (ta_resolution){.function = UINT32_MAX, .kind = TA_RESOLVED_TYPE};
            found.kind = TA_RESOLVED_TYPE;
            found.type = decl;
        }
    return found;
}

/* A list of requests: its first entries in the caller's storage, then in the arena as it grows. */
typedef struct {
    ta_export_request *items;
    uint32_t count, capacity;
    ta_arena *arena;
} ta_request_list;

static bool ta_request_push(ta_request_list *list, ta_export_request request)
{
    if (list->count == list->capacity) {
        uint32_t capacity = list->capacity * 2;
        ta_export_request *grown = capacity > list->capacity ?
            ta_allocate(list->arena, (size_t)capacity * sizeof *grown, _Alignof(ta_export_request)) : NULL;
        if (grown == NULL) return false;
        ta_copy(grown, list->items, (size_t)list->count * sizeof *grown);
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = request;
    return true;
}

/* What name means as a binding of source: its own binding or function, an
 * import followed on (*next), or a type. */
static ta_resolution ta_resolve_local(const ta_program *program, ta_export_request local, ta_export_request *next)
{
    uint32_t source = local.source;
    ta_bytes name = local.name;
    const ta_module_binding *binding = ta_own_binding(program, source, name);
    if (binding) return (ta_resolution){{binding}, UINT32_MAX, TA_RESOLVED_VALUE};
    uint32_t function = ta_find_function(program, source, name);
    if (function != UINT32_MAX) return (ta_resolution){{NULL}, function, TA_RESOLVED_VALUE};
    for (uint32_t i = 0; i < program->import_count; ++i) {
        const ta_import *item = &program->imports[i];
        if (item->source == source && ta_equal(item->name, name)) {
            *next = (ta_export_request){item->target, local.type_only, item->original, NULL};
            return (ta_resolution){{NULL}, UINT32_MAX, TA_RESOLVED_NONE};
        }
    }
    return ta_resolve_local_type(program, local);
}

/* ResolveExport (ECMA-262 16.2.1.6.3) over the compile-time module graph,
 * with an explicit work list: a name a module exports itself wins over its
 * export * lists; names two export * lists give different bindings for are
 * ambiguous; default never comes through export *. A type is found only
 * where no value is. */
static ta_resolution ta_walk_exports(const ta_program *program, ta_export_request start, bool linking)
{
    ta_export_request work_storage[64], seen_storage[64];
    ta_request_list work = {work_storage, 0, 64, program->scratch}, seen = {seen_storage, 0, 64, program->scratch};
    static const ta_resolution exhausted = {{NULL}, UINT32_MAX, TA_RESOLVED_LIMIT};
    (void)ta_request_push(&work, start);
    ta_resolution found = {{NULL}, UINT32_MAX, TA_RESOLVED_NONE};
    bool type = false, type_ambiguous = false;
    const ta_ts_declaration *type_decl = NULL;
    while (work.count) {
        ta_export_request request = work.items[--work.count];
        bool repeated = false;
        for (uint32_t i = 0; i < seen.count; ++i)
            if (seen.items[i].source == request.source && seen.items[i].type_only == request.type_only &&
                ta_equal(seen.items[i].name, request.name)) repeated = true;
        if (repeated) continue;
        if (!ta_request_push(&seen, request)) return exhausted;
        ta_resolution here = {{NULL}, UINT32_MAX, TA_RESOLVED_NONE};
        ta_export_request next = {.source = UINT32_MAX};
        bool direct = false;
        /* A namespace module's binding exists once its text is read. */
        if (!request.type_only && program->namespace_target[request.source] && ta_equal(request.name, ta_namespace_binding())) {
            here = (ta_resolution){{ta_own_binding(program, request.source, request.name)}, UINT32_MAX, TA_RESOLVED_VALUE};
            direct = true;
        }
        for (const ta_module_binding *b = program->bindings; b && !direct && !request.type_only; b = b->next)
            if (b->source == request.source && b->exported && ta_equal(b->name, request.name)) {
                here = (ta_resolution){{b}, UINT32_MAX, TA_RESOLVED_VALUE};
                direct = true;
            }
        uint32_t function = direct || request.type_only ? UINT32_MAX : ta_find_function(program, request.source, request.name);
        if (function != UINT32_MAX && program->functions[function].exported) {
            here = (ta_resolution){{NULL}, function, TA_RESOLVED_VALUE};
            direct = true;
        }
        for (ta_export_entry *e = program->exports; e && !direct; e = e->next) {
            if (e->source != request.source || !e->name.length || !ta_equal(e->name, request.name)) continue;
            ta_export_request local = {request.source, request.type_only, e->local, NULL};
            if (!request.type_only && e->resolved.kind == TA_RESOLVED_VALUE) here = e->resolved;
            else if (e->type) {
                here.kind = TA_RESOLVED_TYPE;
                here.type = e->forward ? e->forward : ta_resolve_local_type(program, local).type;
            } else if (e->target != UINT32_MAX) next = (ta_export_request){e->target, request.type_only, e->local, NULL};
            else if (request.type_only) here = ta_resolve_local_type(program, local);
            else here = ta_resolve_local(program, local, &next);
            if (linking && next.source != UINT32_MAX) seen.items[seen.count - 1].forward = e;
            direct = here.kind == TA_RESOLVED_VALUE || here.kind == TA_RESOLVED_TYPE || next.source != UINT32_MAX;
        }
        if (next.source != UINT32_MAX) {
            if (!ta_request_push(&work, next)) return exhausted;
            continue;
        }
        if (here.kind == TA_RESOLVED_TYPE) {
            type = true;
            if (here.type != NULL) {
                if (type_decl == NULL) type_decl = here.type;
                else if (type_decl != here.type) type_ambiguous = true;
            }
        }
        if (here.kind == TA_RESOLVED_VALUE) {
            if (found.kind == TA_RESOLVED_VALUE && (found.binding != here.binding || found.function != here.function))
                return (ta_resolution){{NULL}, UINT32_MAX, TA_RESOLVED_AMBIGUOUS};
            found = here;
            continue;
        }
        if (direct || ta_equal(request.name, ta_text("default"))) continue;
        /* Only the named prefix shares the final answer. Star branches can
         * resolve to different bindings or contribute no binding at all. */
        linking = false;
        for (const ta_export_entry *e = program->exports; e; e = e->next) {
            if (e->source != request.source || e->name.length || e->target == UINT32_MAX) continue;
            if (!ta_request_push(&work, (ta_export_request){e->target, request.type_only || e->type, request.name, NULL})) return exhausted;
        }
    }
    if (found.kind == TA_RESOLVED_NONE && type) {
        found.kind = TA_RESOLVED_TYPE;
        found.type = type_ambiguous ? NULL : type_decl;
    }
    if (found.kind == TA_RESOLVED_VALUE)
        for (uint32_t i = 0; i < seen.count && seen.items[i].forward; ++i)
            seen.items[i].forward->resolved = found;
    return found;
}

ta_resolution ta_resolve_export(const ta_program *program, uint32_t source, ta_bytes name)
{
    return ta_walk_exports(program, (ta_export_request){.source = source, .name = name}, false);
}

ta_resolution ta_resolve_import(const ta_program *program, const ta_import *item)
{
    if (item->resolved.kind != TA_RESOLVED_NONE) return item->resolved;
    return ta_resolve_export(program, item->target, item->original);
}

/* Link before scheduling bodies. A private literal stays private only if every
 * call ignores its receiver. One unknown method can replace every other field.
 * Evaluation still reads each binding in source order. */
void ta_link_member_calls(const ta_compilation *compilation, const ta_program *program)
{
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        if (!program->sources[s]->tree_facts) continue;
        const ta_resolved_source *resolved = &program->sources[s]->tree_facts->resolved;
        if (!resolved->step_count) continue;
        bool invalidated = false;
        for (uint32_t i = 0; i < resolved->call_count; ++i) {
            ta_resolved_call *call = &resolved->calls[i];
            if (call->first == call->end) continue;
            ta_resolved_step *last = &resolved->steps[call->end - 1];
            if (last->initializer && call->end == call->first + 1 && resolved->flow.binding_escape) {
                uint32_t binding = resolved->references[call->reference].binding;
                if (binding == TA_RESOLVE_NONE || resolved->flow.binding_escape[binding] != TA_ESCAPE_RECEIVER) continue;
                uint32_t ref = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                    sizeof *resolved->references}, last->initializer - 1);
                uint32_t definition = ref == TA_RESOLVE_NONE ? UINT32_MAX :
                    ta_callable_definition((ta_callable_source){program, s, resolved}, resolved->references[ref].binding);
                if (ta_call_receiver_independent(program, definition)) call->definition = definition;
                else {
                    resolved->flow.binding_escape[binding] |= TA_ESCAPE_VALUE_USE;
                    invalidated = true;
                }
                continue;
            }
            if (!program->namespace_target) continue;
            uint32_t root = ta_resolve_alias_target(resolved, resolved->references[call->reference].binding);
            if (root == TA_RESOLVE_NONE) continue;
            const ta_resolved_binding *entry = &resolved->bindings[root];
            if (entry->kind != TA_BIND_IMPORT || resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) continue;
            const ta_import *item = ta_import_named(program, s, entry->name);
            if (!item || item->binding != entry->start) continue;
            ta_resolution current = ta_resolve_import(program, item);
            for (uint32_t j = call->first; j < call->end; ++j) {
                const ta_module_binding *binding = current.binding;
                if (current.kind != TA_RESOLVED_VALUE || !binding || binding->writable) break;
                uint32_t module = binding->source;
                if (!program->namespace_target[module] || (program->plans && program->plans[module].deferred) ||
                    ta_own_binding(program, module, ta_namespace_binding()) != binding) break;
                ta_resolved_step *step = &resolved->steps[j];
                ta_bytes name = {compilation->sources[s].text.data + step->offset, step->length};
                if (ta_equal(name, ta_text("default"))) break;
                current = ta_resolve_export(program, program->namespace_target[module] - 1, name);
                if (j + 1 == call->end) call->definition = ta_export_definition(program, current);
            }
        }
        if (!invalidated) continue;
        for (uint32_t i = 0; i < resolved->call_count; ++i) {
            ta_resolved_call *call = &resolved->calls[i];
            if (call->end != call->first + 1) continue;
            ta_resolved_step *step = &resolved->steps[call->first];
            if (step->initializer && resolved->flow.binding_escape[resolved->references[call->reference].binding] != TA_ESCAPE_RECEIVER)
                call->definition = TA_RESOLVE_NONE;
        }
    }
}

/* After the inventory: resolve every import once, check every local export
 * names a binding, and export under their own names the declarations an
 * export list names, so the entry's functions stay its WASM exports. */
/* A module exports each name once (ECMA-262 16.2.1.1, ExportedNames). Types
 * merge with values in TypeScript, so only value exports count. */
static bool ta_exported_twice(const ta_program *program, const ta_export_entry *entry)
{
    for (const ta_export_entry *e = entry->next; e; e = e->next)
        if (e->source == entry->source && !e->type && ta_equal(e->name, entry->name)) return true;
    for (const ta_module_binding *b = program->bindings; b; b = b->next)
        if (b->source == entry->source && b->exported && ta_equal(b->name, entry->name)) return true;
    uint32_t function = ta_find_function(program, entry->source, entry->name);
    return function != UINT32_MAX && program->functions[function].exported;
}

/* Whether the start reaches source: the entry, the scripts, which all run, or what their imports
 * reach; the start evaluates it, and links it before anything runs. A module only an import()
 * reaches links when that import() runs. */
bool ta_statically_reached(const ta_program *program, const ta_tinyscript_compile_request *request, uint32_t source)
{
    uint32_t sources = program->source_capacity;
    bool *seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    uint32_t *work = ta_allocate(program->scratch, ((size_t)sources + request->script_count + 1) * sizeof *work, _Alignof(uint32_t));
    if (!seen || !work) return true;
    ta_zero(seen, sources);
    uint32_t pending = 0;
    work[pending++] = request->entry_source;
    seen[request->entry_source] = true;
    for (uint32_t i = 0; i < request->script_count; ++i) {
        uint32_t script = request->scripts[i].source;
        if (script < sources && !seen[script]) {
            seen[script] = true;
            work[pending++] = script;
        }
    }
    while (pending) {
        uint32_t at = work[--pending];
        if (at == source) return true;
        for (const ta_dependency *d = program->plans[at].dependency; d; d = d->next)
            if (!seen[d->source]) { seen[d->source] = true; work[pending++] = d->source; }
        uint32_t deferred = program->plans[at].deferred; /* Loaded and linked, if not evaluated. */
        if (deferred && !seen[deferred - 1]) { seen[deferred - 1] = true; work[pending++] = deferred - 1; }
    }
    return false;
}

/* A link error (16.2.1.6.3): a SyntaxError of the program in a module the start links; in a module
 * only an import() reaches, kept on its plan (link_error): the import()s whose graph holds it reject
 * with it, and its own code is left out (ta_tree_evaluator, ta_tree_function). */
static bool ta_link_error(ta_program *program, const ta_place *at, const char *message)
{
    if (ta_statically_reached(program, at->compilation->request, at->source_index)) return ta_early_error(at, message);
    if (!program->plans[at->source_index].link_error) program->plans[at->source_index].link_error = message;
    return true;
}

/* An import that names no module the program can have: refused, or the refusal already reported
 * stands, and the module is marked unloaded: a module only an import() reaches is then not read
 * further, and the import()s that reach it reject (ta_inventory_kept, ta_settle_early_errors). */
static bool ta_unloaded_import(const ta_module_reader *reader, const ta_place *place)
{
    ta_compilation *compilation = reader->compilation;
    ta_error(place, "import must name a supplied relative JS or TS file");
    if (compilation->status == TA_TINYSCRIPT_INVALID || compilation->status == TA_TINYSCRIPT_UNSUPPORTED)
        reader->program->plans[reader->tree->source].unloaded = compilation->status;
    return false;
}

static bool ta_typescript_name(ta_bytes name)
{
    return name.length >= 3 && ta_equal((ta_bytes){name.data + name.length - 3, 3}, ta_text(".ts"));
}

/* A type-only star re-export follows only a value dependency edge the same source already has. */
static void ta_link_type_star_targets(ta_program *program)
{
    for (ta_export_entry *e = program->exports; e; e = e->next) {
        if (!e->type || e->name.length || e->forward == NULL || e->forward->import == NULL) continue;
        uint32_t target = ta_type_import_target(program, e->source, e->forward->import);
        if (target != UINT32_MAX) e->target = target;
    }
}

bool ta_link_exports(ta_place *reader, ta_program *program)
{
    ta_link_type_star_targets(program);
    for (const ta_export_entry *e = program->exports; e; e = e->next) {
        if (e->type || !e->name.length) continue;
        ta_place at = {reader->compilation, program->sources[e->source], e->source, e->offset};
        if (ta_exported_twice(program, e)) return ta_early_error(&at, "duplicate export name");
        if (e->target == UINT32_MAX) continue;
        /* An indirect export must resolve, as an import of it would. */
        ta_resolution resolved = e->resolved.kind == TA_RESOLVED_VALUE ? e->resolved :
            ta_walk_exports(program, (ta_export_request){.source = e->source, .name = e->name}, true);
        if (resolved.kind == TA_RESOLVED_LIMIT) return ta_limit(&at, "module resolution exceeds compilation workspace");
        if (resolved.kind == TA_RESOLVED_AMBIGUOUS) { if (!ta_link_error(program, &at, "export names an ambiguous export")) return false; continue; }
        if (resolved.kind == TA_RESOLVED_NONE) { if (!ta_link_error(program, &at, "export does not name an exported binding")) return false; continue; }
    }
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import *item = &program->imports[index];
        if (item->namespace_unused) continue;
        ta_place at = {reader->compilation, program->sources[item->source], item->source, item->offset};
        item->resolved = ta_resolve_export(program, item->target, item->original);
        /* A TypeScript module's import of a name a JavaScript module does not export is a type's, as
         * tsc elides an import used only as a type (xstate's tests import its types from its build);
         * a use of it as a value is still refused. */
        if (item->resolved.kind == TA_RESOLVED_NONE && ta_typescript_name(reader->compilation->sources[item->source].name) &&
            !ta_typescript_name(reader->compilation->sources[item->target].name))
            item->resolved.kind = TA_RESOLVED_TYPE;
        if (item->resolved.kind == TA_RESOLVED_LIMIT) return ta_limit(&at, "module resolution exceeds compilation workspace");
        if (item->resolved.kind == TA_RESOLVED_AMBIGUOUS) { if (!ta_link_error(program, &at, "import names an ambiguous export")) return false; continue; }
        if (item->resolved.kind == TA_RESOLVED_NONE) { if (!ta_link_error(program, &at, "import does not name an exported binding")) return false; continue; }
    }
    for (ta_export_entry *e = program->exports; e; e = e->next) {
        if (e->type || e->target != UINT32_MAX) continue;
        ta_place at = {reader->compilation, program->sources[e->source], e->source, e->offset};
        ta_export_request next = {.source = UINT32_MAX};
        ta_resolution local = ta_resolve_local(program, (ta_export_request){.source = e->source, .name = e->local}, &next);
        if (local.kind == TA_RESOLVED_NONE && next.source == UINT32_MAX) { if (!ta_link_error(program, &at, "export does not name a binding")) return false; continue; }
        if (local.kind != TA_RESOLVED_VALUE || !ta_equal(e->name, e->local)) continue;
        if (local.function != UINT32_MAX && program->functions[local.function].async_generator &&
            e->source == reader->compilation->request->entry_source && !ta_error(&at, "an exported async generator has no host form"))
            return false;
        if (local.function != UINT32_MAX) program->functions[local.function].exported = true;
        else if (local.binding) ((ta_module_binding *)local.binding)->exported = true;
    }
    return true;
}

/* Resolve fields and their scalar types through the same alias chain. Every import
 * hop uses the export resolution result, never a spelling lookup in the target module. */
static const ta_ts_summary *ta_type_summary_for(const ta_program *program, const ta_ts_declaration *decl, bool *optional)
{
    const ta_ts_declaration *checkpoint = NULL;
    bool nullable = false;
    for (size_t step = 1; decl; ++step) {
        if (decl == checkpoint) return NULL;
        if ((step & (step - 1)) == 0) checkpoint = decl;
        if (decl->kind == TA_TYPE_NAME_IMPORT) {
            if (decl->import == NULL) return NULL;
            uint32_t target = ta_type_import_target(program, decl->source, decl->import);
            if (target == UINT32_MAX) return NULL;
            ta_resolution resolved = ta_walk_exports(program, (ta_export_request){
                .source = target, .type_only = true, .name = decl->import->original}, false);
            if (resolved.kind != TA_RESOLVED_TYPE || resolved.type == NULL) return NULL;
            decl = resolved.type;
            continue;
        }
        if (decl->kind != TA_TYPE_NAME_DECLARATION) return NULL;
        const ta_ts_summary *summary = decl->summary;
        if (summary == NULL) return NULL;
        if (optional) *optional |= summary->optional;
        if (summary->kind == TA_TS_SUMMARY_FIELDS || summary->kind == TA_TS_SUMMARY_SCALAR ||
            summary->kind == TA_TS_SUMMARY_FUNCTION) return summary;
        /* An alias that admits undefined is not a collection representation, though its fields
         * and elements still resolve through it. */
        if (summary->kind == TA_TS_SUMMARY_COLLECTION) return nullable ? NULL : summary;
        if (summary->kind != TA_TS_SUMMARY_ALIAS || summary->parameter != 0) return NULL;
        nullable = nullable || summary->optional;
        decl = ta_resolve_local_type(program, (ta_export_request){.source = decl->source, .name = summary->alias}).type;
    }
    return NULL;
}

typedef struct {
    const ta_program *program;
    uint32_t source;
} ta_type_link;

/* Links a collection summary in the source that declares it: its inline element summaries in
 * that same source's type namespace, and a named element to its own declaration's summary. A
 * named summary is linked when its own declaration is reached, so no module resolves another
 * module's element name. */
static void ta_link_collection_summary(const ta_type_link *link, ta_ts_summary *summary)
{
    if (summary == NULL || summary->kind != TA_TS_SUMMARY_COLLECTION || summary->parameter != 0) return;
    if (summary->element != NULL) {
        if (summary->element->kind == TA_TS_SUMMARY_COLLECTION)
            ta_link_collection_summary(link, summary->element);
        return;
    }
    if (summary->alias.length == 0) return;
    ta_resolution element = ta_resolve_local_type(link->program, (ta_export_request){.source = link->source, .name = summary->alias});
    if (element.kind != TA_RESOLVED_TYPE) return;
    const ta_ts_summary *resolved = ta_type_summary_for(link->program, element.type, &summary->optional);
    if (resolved != NULL && resolved != summary &&
        (resolved->kind == TA_TS_SUMMARY_FIELDS || resolved->kind == TA_TS_SUMMARY_SCALAR ||
         resolved->kind == TA_TS_SUMMARY_COLLECTION))
        summary->element = (ta_ts_summary *)resolved;
}

/* The collection representation a linked imported summary gives a name, or 0 for any other. */
static uint8_t ta_linked_collection_kind(const ta_source_facts *facts, ta_bytes name)
{
    const ta_ts_summary *summary = ta_imported_type_summary(facts, name);
    if (summary == NULL || summary->kind != TA_TS_SUMMARY_COLLECTION) return 0;
    return summary->collection;
}

/* Applies linked imported collection kinds to deferred annotations in one pass over the
 * sparse lists; each entry names its owner function or closure directly. */
static void ta_link_annotations(ta_program *program)
{
    for (uint32_t source = 0; source < program->source_capacity; ++source) {
        const ta_source_facts *facts = program->sources[source];
        if (facts == NULL) continue;
        for (const ta_ts_annotation *entry = facts->annotations; entry != NULL; entry = entry->next) {
            if (entry->summary != NULL || entry->imported || entry->deferred_result) continue;
            ta_function *function;
            if (entry->closure) {
                if (entry->owner == 0 || entry->owner > program->closure_count) continue;
                ta_lexical *closure = program->closures[entry->owner - 1];
                if (closure == NULL) continue;
                function = &closure->source;
            } else {
                if (entry->owner >= program->function_count) continue;
                function = &program->functions[entry->owner];
            }
            if (entry->parameter == TA_TS_ANNOTATION_RESULT) {
                if (function->result_type != TA_DYNAMIC || function->result_contract != 0 || function->result_optional != 0) continue;
                uint8_t kind = ta_linked_collection_kind(facts, entry->name);
                if (kind != 0) function->result_type = kind;
            } else if (entry->parameter < function->parameter_count &&
                       function->parameter_types[entry->parameter] == TA_DYNAMIC) {
                uint8_t kind = ta_linked_collection_kind(facts, entry->name);
                if (kind != 0) function->parameter_types[entry->parameter] = kind;
            }
        }
    }
}

static const ta_ts_summary *ta_type_summary_at(const ta_program *program, uint32_t source, ta_bytes name);

typedef struct {
    const ta_program *program;
    uint32_t source;
    ta_arena *arena;
    ta_ts_summary *arguments[2];
    uint8_t count;
} ta_summary_link;

static bool ta_summary_copy(const ta_summary_link *link, const ta_ts_summary *source, ta_ts_summary *out)
{
    *out = *source;
    out->element = NULL;
    if (source->count == 0 || source->fields == NULL) return true;
    out->fields = ta_allocate(link->arena, (size_t)source->count * sizeof *out->fields, _Alignof(ta_ts_field));
    if (out->fields == NULL) return false;
    ta_copy(out->fields, source->fields, (size_t)source->count * sizeof *out->fields);
    return true;
}

/* Substitutes a linked generic alias summary's parameter ordinals with the retained argument
 * summaries, so the result links in the declaring source like any other collection summary. */
static bool ta_summary_substitute(const ta_summary_link *link, const ta_ts_summary *source, ta_ts_summary **out)
{
    *out = NULL;
    if (source == NULL) return true;
    if (source->kind == TA_TS_SUMMARY_PARAMETER) {
        ta_ts_summary *result = ta_allocate(link->arena, sizeof *result, _Alignof(ta_ts_summary));
        if (result == NULL) return false;
        *result = *source;
        *out = result;
        return true;
    }
    if (source->parameter != 0) {
        uint32_t ordinal = (uint32_t)source->parameter - 1u;
        if (ordinal >= link->count || link->arguments[ordinal] == NULL) return true;
        const ta_ts_summary *argument = link->arguments[ordinal];
        if (source->kind == TA_TS_SUMMARY_ALIAS) return ta_summary_substitute(link, argument, out);
        if (source->kind != TA_TS_SUMMARY_COLLECTION) return true;
        ta_ts_summary *result = ta_allocate(link->arena, sizeof *result, _Alignof(ta_ts_summary));
        if (result == NULL) return false;
        if (argument->kind == TA_TS_SUMMARY_PARAMETER ||
            (argument->kind == TA_TS_SUMMARY_ALIAS && argument->parameter != 0)) {
            *result = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = source->collection,
                .optional = source->optional || argument->optional, .parameter = argument->parameter};
            *out = result;
            return true;
        }
        if (argument->kind == TA_TS_SUMMARY_ALIAS) {
            *result = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = source->collection,
                .optional = source->optional || argument->optional, .alias = argument->alias};
            *out = result;
            return true;
        }
        *result = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = source->collection,
            .optional = source->optional};
        if (!ta_summary_substitute(link, argument, &result->element)) return false;
        if (result->element == NULL) return true;
        *out = result;
        return true;
    }
    if (source->kind == TA_TS_SUMMARY_APPLICATION) return true;
    ta_ts_summary *result = ta_allocate(link->arena, sizeof *result, _Alignof(ta_ts_summary));
    if (result == NULL) return false;
    if (!ta_summary_copy(link, source, result)) return false;
    if (source->kind == TA_TS_SUMMARY_FIELDS && result->fields != NULL) {
        for (uint32_t index = 0; index < result->count; ++index) {
            ta_ts_field *field = &result->fields[index];
            if (field->parameter == 0) continue;
            uint32_t ordinal = (uint32_t)field->parameter - 1u;
            if (ordinal >= link->count || link->arguments[ordinal] == NULL) return true;
            const ta_ts_summary *argument = link->arguments[ordinal];
            field->parameter = 0;
            field->optional = field->optional || argument->optional;
            field->alias = (ta_bytes){0};
            field->type = 0;
            if (argument->kind == TA_TS_SUMMARY_SCALAR) {
                field->type = argument->type;
            } else if (argument->kind == TA_TS_SUMMARY_PARAMETER) {
                field->parameter = argument->parameter;
            } else if (argument->kind == TA_TS_SUMMARY_ALIAS && argument->parameter == 0 && argument->alias.length != 0) {
                const ta_ts_summary *resolved = link->program != NULL ?
                    ta_type_summary_at(link->program, link->source, argument->alias) : NULL;
                if (resolved != NULL && resolved->kind == TA_TS_SUMMARY_SCALAR) {
                    field->type = resolved->type;
                    field->optional = field->optional || resolved->optional;
                } else {
                    field->alias = argument->alias;
                }
            }
        }
    }
    if (source->kind == TA_TS_SUMMARY_COLLECTION) {
        if (source->element != NULL) {
            if (!ta_summary_substitute(link, source->element, &result->element)) return false;
            if (result->element == NULL) return true;
        } else if (source->alias.length != 0) {
            /* The imported declaration's element name must link in its own source, never here. */
            return true;
        }
    }
    *out = result;
    return true;
}

static const ta_ts_summary *ta_type_summary_at(const ta_program *program, uint32_t source, ta_bytes name)
{
    ta_resolution local = ta_resolve_local_type(program, (ta_export_request){.source = source, .name = name});
    if (local.kind != TA_RESOLVED_TYPE || local.type == NULL) return NULL;
    return ta_type_summary_for(program, local.type, NULL);
}

static bool ta_link_summary_application(const ta_program *program, uint32_t source, ta_ts_summary *summary)
{
    const ta_ts_summary *target = ta_type_summary_at(program, source, summary->alias);
    if (target == NULL || target == summary || target->kind == TA_TS_SUMMARY_APPLICATION ||
        target->kind == TA_TS_SUMMARY_PARAMETER || target->kind == TA_TS_SUMMARY_NONE) return true;
    ta_summary_link link = {.program = program, .source = source, .arena = program->scratch,
        .count = summary->argument_count};
    link.arguments[0] = summary->arguments[0];
    link.arguments[1] = summary->arguments[1];
    ta_ts_summary *made = NULL;
    if (!ta_summary_substitute(&link, target, &made)) return false;
    if (made != NULL) {
        if (summary->wrapper != TA_TS_WRAPPER_NONE && made->kind == TA_TS_SUMMARY_FIELDS)
            for (uint32_t index = 0; index < made->count; ++index)
                made->fields[index].optional = summary->wrapper == TA_TS_WRAPPER_OPTIONAL;
        made->wrapper = TA_TS_WRAPPER_NONE;
        *summary = *made;
    }
    return true;
}

static bool ta_link_declared_summaries(ta_program *program)
{
    bool changed;
    do {
        changed = false;
        for (uint32_t source = 0; source < program->source_capacity; ++source) {
            ta_source_facts *facts = program->sources[source];
            if (facts == NULL) continue;
            for (ta_ts_declaration *decl = facts->type_names; decl; decl = decl->next) {
                if (decl->kind == TA_TYPE_NAME_IMPORT && decl->import && decl->import->summary == NULL) {
                    const ta_ts_summary *summary = ta_type_summary_for(program, decl, NULL);
                    if (summary != NULL) {
                        decl->import->summary = summary;
                        changed = true;
                    }
                    continue;
                }
                if (decl->kind != TA_TYPE_NAME_DECLARATION || decl->summary == NULL ||
                    decl->summary->kind != TA_TS_SUMMARY_APPLICATION) continue;
                if (!ta_link_summary_application(program, source, decl->summary)) return false;
                if (decl->summary->kind != TA_TS_SUMMARY_APPLICATION) changed = true;
            }
        }
    } while (changed);
    return true;
}

enum { TA_RESULT_LINK_DEPTH = 12 };
typedef struct {
    const ta_program *program;
    uint32_t source;
    uint32_t depth;
} ta_result_link;

/* Resolves a result summary's named record, wrapper application or function return type once
 * module type summaries link; nested function return summaries resolve recursively in the
 * declaring source. */
static bool ta_link_result_summary(const ta_result_link *link, ta_ts_summary **slot)
{
    if (slot == NULL || *slot == NULL || link->depth >= TA_RESULT_LINK_DEPTH) return true;
    ta_ts_summary *summary = *slot;
    if (summary->kind == TA_TS_SUMMARY_ALIAS && summary->parameter == 0 && summary->alias.length != 0) {
        const ta_ts_summary *resolved = ta_type_summary_at(link->program, link->source, summary->alias);
        if (resolved == NULL || resolved == summary) return true;
        if (resolved->kind != TA_TS_SUMMARY_FIELDS && resolved->kind != TA_TS_SUMMARY_COLLECTION &&
            resolved->kind != TA_TS_SUMMARY_FUNCTION) return true;
        *slot = (ta_ts_summary *)resolved;
        summary = *slot;
    }
    if (summary->kind == TA_TS_SUMMARY_APPLICATION) {
        if (!ta_link_summary_application(link->program, link->source, summary)) return false;
        if (summary->kind == TA_TS_SUMMARY_APPLICATION) return true;
    }
    if (summary->kind == TA_TS_SUMMARY_FUNCTION) {
        if (summary->element == NULL) return true;
        ta_ts_summary *returned = summary->element;
        ta_result_link nested = {.program = link->program, .source = link->source, .depth = link->depth + 1};
        if (!ta_link_result_summary(&nested, &returned)) return false;
        summary->element = returned;
    }
    return true;
}

static bool ta_link_result_shapes(ta_program *program)
{
    for (uint32_t source = 0; source < program->source_capacity; ++source) {
        ta_source_facts *facts = program->sources[source];
        if (facts == NULL) continue;
        for (ta_ts_annotation *entry = facts->annotations; entry != NULL; entry = entry->next) {
            if (!entry->deferred_result || entry->summary != NULL) continue;
            const ta_ts_summary *alias = ta_type_summary_at(program, source, entry->name);
            if (alias == NULL || (alias->kind != TA_TS_SUMMARY_COLLECTION && alias->kind != TA_TS_SUMMARY_FIELDS)) continue;
            ta_summary_link link = {.program = program, .source = source, .arena = program->scratch,
                .count = entry->argument_count};
            link.arguments[0] = entry->arguments[0];
            link.arguments[1] = entry->arguments[1];
            if (!ta_summary_substitute(&link, alias, &entry->summary)) return false;
        }
    }
    return true;
}

bool ta_link_type_summaries(ta_program *program)
{
    if (!ta_link_declared_summaries(program)) return false;
    for (uint32_t source = 0; source < program->source_capacity; ++source) {
        ta_source_facts *facts = program->sources[source];
        if (facts == NULL) continue;
        for (ta_ts_declaration *decl = facts->type_names; decl; decl = decl->next) {
            if (decl->kind != TA_TYPE_NAME_DECLARATION || decl->summary == NULL) continue;
            ta_ts_summary *summary = decl->summary;
            if (summary->kind == TA_TS_SUMMARY_COLLECTION) {
                ta_type_link link = {.program = program, .source = source};
                ta_link_collection_summary(&link, summary);
                continue;
            }
            if (summary->kind == TA_TS_SUMMARY_FUNCTION) {
                ta_result_link result = {.program = program, .source = source, .depth = 0};
                if (!ta_link_result_summary(&result, &decl->summary)) return false;
                continue;
            }
            if (summary->kind != TA_TS_SUMMARY_FIELDS) continue;
            for (uint32_t index = 0; index < summary->count; ++index) {
                ta_ts_field *field = &summary->fields[index];
                if (!field->alias.length || field->parameter) continue;
                ta_resolution local = ta_resolve_local_type(program, (ta_export_request){.source = source, .name = field->alias});
                if (local.kind != TA_RESOLVED_TYPE) continue;
                const ta_ts_summary *scalar = ta_type_summary_for(program, local.type, &field->optional);
                if (scalar && scalar->kind == TA_TS_SUMMARY_SCALAR) field->type = scalar->type;
            }
        }
    }
    if (!ta_link_declared_summaries(program)) return false;
    if (!ta_link_result_shapes(program)) return false;
    /* Result collection summaries link in the source that declares them, after every type name's
     * summary is linked, then reach each importer whose export is a stable function definition. */
    for (uint32_t source = 0; source < program->source_capacity; ++source) {
        ta_source_facts *facts = program->sources[source];
        if (facts == NULL) continue;
        ta_type_link link = {.program = program, .source = source};
        for (ta_ts_annotation *entry = facts->annotations; entry != NULL; entry = entry->next) {
            if (entry->imported || entry->summary == NULL) continue;
            ta_result_link result = {.program = program, .source = source, .depth = 0};
            if (!ta_link_result_summary(&result, &entry->summary)) return false;
            if (entry->summary != NULL && entry->summary->kind == TA_TS_SUMMARY_COLLECTION)
                ta_link_collection_summary(&link, entry->summary);
        }
    }
    ta_ts_annotation *links = NULL;
    if (program->import_count != 0) {
        links = ta_allocate(program->scratch, (size_t)program->import_count * sizeof *links, _Alignof(ta_ts_annotation));
        if (links == NULL) return false;
    }
    uint32_t link_count = 0;
    for (uint32_t index = 0; index < program->import_count; ++index) {
        const ta_import *item = &program->imports[index];
        ta_source_facts *consumer = item->source < program->source_capacity ? program->sources[item->source] : NULL;
        if (consumer == NULL) continue;
        uint32_t function = ta_export_definition(program, ta_resolve_import(program, item));
        if (function >= program->function_count) continue;
        uint32_t source = program->functions[function].source;
        const ta_source_facts *declaring = source < program->source_capacity ? program->sources[source] : NULL;
        if (declaring == NULL) continue;
        ta_ts_summary *summary = NULL;
        for (const ta_ts_annotation *entry = declaring->annotations; entry != NULL; entry = entry->next) {
            if (entry->imported || entry->summary == NULL || entry->owner != function ||
                entry->parameter != TA_TS_ANNOTATION_RESULT || entry->closure) continue;
            summary = entry->summary;
            break;
        }
        if (summary == NULL) continue;
        ta_ts_annotation *linked = &links[link_count++];
        *linked = (ta_ts_annotation){.next = consumer->annotations, .owner = item->binding,
            .parameter = TA_TS_ANNOTATION_RESULT, .imported = true, .summary = summary};
        consumer->annotations = linked;
    }
    ta_link_annotations(program);
    return true;
}

typedef struct {
    ta_bytes *names;
    uint32_t count, capacity;
    bool *visited; /* Per source: the export * walk's marks and its work list. */
    uint32_t *work;
} ta_name_list;

static void ta_add_name(ta_name_list *list, ta_bytes name)
{
    for (uint32_t i = 0; list->names && i < list->count; ++i)
        if (ta_equal(list->names[i], name)) return;
    if (list->names && list->count < list->capacity) list->names[list->count] = name;
    ++list->count;
}

/* Every name module exports, its export * lists followed (without default),
 * each once; with no storage, only counted (an upper bound). */
static void ta_export_names(const ta_program *program, uint32_t module, ta_name_list *list)
{
    bool *visited = list->visited;
    uint32_t *work = list->work, pending = 1;
    for (uint32_t i = 0; i < program->source_capacity; ++i) visited[i] = false;
    work[0] = module;
    visited[module] = true;
    while (pending) {
        uint32_t source = work[--pending];
        bool root = source == module;
        for (const ta_module_binding *b = program->bindings; b; b = b->next)
            if (b->source == source && b->exported && (root || !ta_equal(b->name, ta_text("default")))) ta_add_name(list, b->name);
        for (uint32_t i = 0; i < program->function_count; ++i) {
            const ta_function *fn = &program->functions[i];
            if (!fn->script && fn->source == source && fn->exported) ta_add_name(list, fn->name);
        }
        for (const ta_export_entry *e = program->exports; e; e = e->next) {
            if (e->source != source || e->type) continue;
            if (e->name.length && (root || !ta_equal(e->name, ta_text("default")))) ta_add_name(list, e->name);
            else if (!e->name.length && !visited[e->target]) {
                visited[e->target] = true;
                work[pending++] = e->target;
            }
        }
    }
}

static bool ta_name_before(ta_bytes left, ta_bytes right)
{
    size_t common = left.length < right.length ? left.length : right.length;
    for (size_t i = 0; i < common; ++i)
        if (left.data[i] != right.data[i]) return left.data[i] < right.data[i];
    return left.length < right.length;
}

static size_t ta_decimal_width(uint32_t number)
{
    size_t width = 1;
    while (number >= 10) {
        number /= 10;
        ++width;
    }
    return width;
}

static void ta_put(ta_buffer *text, ta_bytes bytes)
{
    if (text->data && bytes.length <= text->capacity - text->length) ta_copy(text->data + text->length, bytes.data, bytes.length);
    text->length += bytes.length;
}

static void ta_put_number(ta_buffer *text, uint32_t number)
{
    uint8_t digits[10];
    size_t width = ta_decimal_width(number);
    for (size_t i = width; i-- > 0; number /= 10) digits[i] = (uint8_t)('0' + number % 10);
    ta_put(text, (ta_bytes){digits, width});
}

/* The text of the namespace module of a module (ECMA-262 10.4.6): its exports, sorted, imported so
 * the module is evaluated first, and the namespace object, whose exports the plan holds and the
 * image's tinyscript.namespace describes (d-namespace-object). */
static void ta_write_namespace(ta_buffer *text, const ta_name_list *names, ta_bytes specifier)
{
    ta_put(text, ta_text("import {"));
    for (uint32_t i = 0; i < names->count; ++i) {
        ta_put(text, ta_text(i ? ", \"" : "\""));
        ta_put(text, names->names[i]);
        ta_put(text, ta_text("\" as a"));
        ta_put_number(text, i);
    }
    ta_put(text, ta_text("} from \""));
    ta_put(text, specifier);
    ta_put(text, ta_text("\";\nexport const namespace = __namespace__();\n"));
}

bool ta_namespace_text(ta_compilation *compilation, ta_program *program, uint32_t module)
{
    uint32_t target = program->namespace_target[module] - 1;
    ta_place at = {compilation, program->sources[target], target, 0};
    ta_name_list names = {
        .visited = ta_allocate(program->scratch, program->source_capacity * sizeof(bool), _Alignof(bool)),
        .work = ta_allocate(program->scratch, program->source_capacity * sizeof(uint32_t), _Alignof(uint32_t)),
    };
    if (!names.visited || !names.work) return ta_limit(&at, "module namespace exceeds workspace");
    ta_export_names(program, target, &names);
    names.capacity = names.count;
    names.names = ta_allocate(program->scratch, (size_t)names.capacity * sizeof *names.names + 1, _Alignof(ta_bytes));
    if (!names.names) return ta_limit(&at, "module namespace exceeds workspace");
    names.count = 0;
    ta_export_names(program, target, &names);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < names.count; ++i) {
        ta_bytes name = names.names[i];
        if (ta_resolve_export(program, target, name).kind != TA_RESOLVED_VALUE) continue;
        uint32_t j = kept++;
        while (j && ta_name_before(name, names.names[j - 1])) {
            names.names[j] = names.names[j - 1];
            --j;
        }
        names.names[j] = name;
    }
    names.count = kept;
    ta_bytes path = compilation->sources[target].name;
    size_t base = path.length;
    while (base && path.data[base - 1] != '/') --base;
    uint8_t relative[256];
    const uint8_t *builtin = compilation->sources[target].text.data;
    ta_bytes specifier = ta_text(builtin == ta_compiler_source ? "tinyscript:compiler" :
        builtin == ta_module_source_source ? "tinyscript:module-source" : "tinyscript:host");
    if (builtin != ta_host_source && builtin != ta_compiler_source && builtin != ta_module_source_source) {
        if (path.length - base > sizeof relative - 2) return ta_error(&at, "module name too long for its namespace");
        relative[0] = '.';
        relative[1] = '/';
        ta_copy(relative + 2, path.data + base, path.length - base);
        specifier = (ta_bytes){relative, path.length - base + 2};
    }
    ta_buffer text = {0};
    ta_write_namespace(&text, &names, specifier);
    text.capacity = text.length;
    text.data = ta_allocate(&compilation->arena, text.capacity, 1);
    if (!text.data) return ta_limit(&at, "module namespace exceeds workspace");
    text.length = 0;
    ta_write_namespace(&text, &names, specifier);
    compilation->sources[module].text = (ta_bytes){text.data, text.length};
    ta_namespace_plan *plan = ta_allocate(program->scratch, sizeof *plan, _Alignof(ta_namespace_plan));
    if (!plan) return ta_limit(&at, "module namespace exceeds workspace");
    *plan = (ta_namespace_plan){.module = module, .target = target, .index = program->namespace_count++,
        .count = names.count, .names = names.names};
    if (program->last_namespace) program->last_namespace->next = plan;
    else program->namespaces = plan;
    program->last_namespace = plan;
    return true;
}

const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name)
{
    if (!p->bindings) return NULL;
    const ta_module_binding *b = ta_own_binding(p, source, name);
    if (b) return b;
    for (uint32_t i = 0; i < p->import_count; ++i) {
        const ta_import *item = &p->imports[i];
        if (item->source == source && ta_equal(item->name, name)) {
            ta_resolution resolved = ta_resolve_import(p, item);
            return resolved.kind == TA_RESOLVED_VALUE ? resolved.binding : NULL;
        }
    }
    return NULL;
}

/* ---- Files by name (d-compile-rounds): the request's files, and a resumable compile's
 * answers, which discovery fills round by round through the host protocol ---- */

bool ta_can_lookup(const ta_compilation *compilation)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    return request->file_count != 0 || compilation->lookup != NULL;
}

/* The table's entry for the name, or NULL. */
static ta_lookup_entry *ta_lookup_entry_of(ta_lookup_table *table, ta_bytes name)
{
    for (uint32_t i = 0; i < table->count; ++i)
        if (ta_equal(table->entries[i].name, name)) return &table->entries[i];
    return NULL;
}

/* A name the table does not hold, asked: copied into the table's arena. */
static ta_tinyscript_status ta_lookup_ask(ta_lookup_table *table, ta_bytes name)
{
    if (table->count == table->capacity) {
        uint32_t capacity = table->capacity ? table->capacity * 2 : 16;
        ta_lookup_entry *grown = ta_allocate(table->arena, capacity * sizeof *grown, _Alignof(ta_lookup_entry));
        if (grown == NULL) return TA_TINYSCRIPT_LIMIT;
        if (table->count) ta_copy(grown, table->entries, table->count * sizeof *grown);
        table->entries = grown;
        table->capacity = capacity;
    }
    uint8_t *copy = ta_allocate(table->arena, name.length ? name.length : 1, 1);
    if (copy == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_copy(copy, name.data, name.length);
    table->entries[table->count++] = (ta_lookup_entry){.name = {copy, name.length}, .state = TA_LOOKUP_ASKED};
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_read_file(ta_compilation *compilation, ta_bytes name, ta_bytes *text)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    for (uint32_t i = 0; i < request->file_count; ++i) {
        if (!ta_equal(request->files[i].name, name)) continue;
        *text = request->files[i].text;
        return TA_TINYSCRIPT_OK;
    }
    ta_lookup_table *table = compilation->lookup;
    if (table == NULL) return TA_TINYSCRIPT_INVALID;
    ta_lookup_entry *entry = ta_lookup_entry_of(table, name);
    if (entry != NULL && entry->state == TA_LOOKUP_FOUND) {
        *text = entry->text;
        return TA_TINYSCRIPT_OK;
    }
    if (entry != NULL && entry->state == TA_LOOKUP_MISSING) return TA_TINYSCRIPT_INVALID;
    if (!table->recording) {
        /* A compile over the table asked what discovery did not: they disagree (an internal error). */
        if (entry == NULL) ++table->strays;
        return TA_TINYSCRIPT_INVALID;
    }
    /* Asked now, or asked before and not answered yet: the resolution that wanted it is blocked. */
    table->blocked = true;
    if (entry == NULL) {
        ta_tinyscript_status status = ta_lookup_ask(table, name);
        if (status != TA_TINYSCRIPT_OK) return table->full = true, status;
    }
    return TA_TINYSCRIPT_INVALID;
}
