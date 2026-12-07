/* CommonJS modules, as Node interoperates with them (d-commonjs-interop): which sources are
 * CommonJS, and each one's text wrapped as an ES module. The wrapper runs the original text once, at
 * the module's place in the evaluation order, as the body of a function of exports, require, module,
 * __filename and __dirname. A require of a string literal is an import of the wrapper's; the default
 * export is module.exports, and the named exports are those Node's cjs-module-lexer finds. Everything
 * here is read from tokens, as that lexer reads them, so a program with no CommonJS source pays one
 * token pass over each .js source it reads, and nothing at run time. */
#include "compiler-internal.h"

/* ---- Tokens: names, strings, punctuators and everything else, with comments, templates and regular
 * expression literals skipped. */

enum { TA_CJS_NAME, TA_CJS_STRING, TA_CJS_PUNCTUATOR, TA_CJS_OTHER };

typedef struct {
    uint32_t start, end;
    uint8_t kind;
} ta_cjs_token;

typedef struct {
    ta_bytes text;
    ta_cjs_token *tokens;
    uint32_t count, capacity;
    /* The brace depths at which an open template's ${ substitutions close, innermost last. */
    uint32_t *templates;
    uint32_t template_count, template_capacity, braces;
    ta_arena *arena;
} ta_cjs_lexer;

static bool ta_cjs_name_byte(uint8_t byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        byte == '_' || byte == '$' || byte == '\\' || byte >= 0x80;
}

/* A table that grows from the arena: its entries, its capacity and an entry's size. */
typedef struct {
    void **entries;
    uint32_t *capacity;
    size_t size;
} ta_cjs_table;

static bool ta_cjs_grow(ta_cjs_lexer *lexer, ta_cjs_table table)
{
    uint32_t grown = *table.capacity ? *table.capacity * 2 : 64;
    if (grown <= *table.capacity) return false;
    void *larger = ta_allocate(lexer->arena, (size_t)grown * table.size, 8);
    if (larger == NULL) return false;
    if (*table.entries != NULL) ta_copy(larger, *table.entries, (size_t)*table.capacity * table.size);
    *table.entries = larger;
    *table.capacity = grown;
    return true;
}

static bool ta_cjs_push(ta_cjs_lexer *lexer, ta_cjs_token token)
{
    if (lexer->count == lexer->capacity &&
        !ta_cjs_grow(lexer, (ta_cjs_table){(void **)&lexer->tokens, &lexer->capacity, sizeof *lexer->tokens})) return false;
    lexer->tokens[lexer->count++] = token;
    return true;
}

static bool ta_cjs_is(const ta_cjs_lexer *lexer, uint32_t index, const char *text)
{
    if (index >= lexer->count) return false;
    const ta_cjs_token *token = &lexer->tokens[index];
    /* The first byte first: most tokens differ there, and the word is not measured. */
    if (token->end == token->start || lexer->text.data[token->start] != (uint8_t)text[0]) return false;
    return ta_equal((ta_bytes){lexer->text.data + token->start, token->end - token->start}, ta_text(text));
}

static bool ta_cjs_kind(const ta_cjs_lexer *lexer, uint32_t index, uint8_t kind)
{
    return index < lexer->count && lexer->tokens[index].kind == kind;
}

/* Whether a / after the last token starts a regular expression: after an operator, an opening
 * bracket or a keyword that takes an expression; not after a name, a literal or a closing bracket. */
static bool ta_cjs_regex_allowed(const ta_cjs_lexer *lexer)
{
    if (lexer->count == 0) return true;
    uint32_t last = lexer->count - 1;
    uint8_t kind = lexer->tokens[last].kind;
    if (kind == TA_CJS_STRING || kind == TA_CJS_OTHER) return false;
    if (kind == TA_CJS_PUNCTUATOR) return !ta_cjs_is(lexer, last, ")") && !ta_cjs_is(lexer, last, "]") && !ta_cjs_is(lexer, last, "}");
    static const char *const keywords[] = {"return", "typeof", "instanceof", "in", "of", "new", "delete", "void",
                                           "throw", "case", "do", "else", "yield", "await"};
    for (size_t k = 0; k < sizeof keywords / sizeof keywords[0]; ++k)
        if (ta_cjs_is(lexer, last, keywords[k])) return true;
    return false;
}

/* The rest of a template from at (after ` or a substitution's }): to its end, or into a ${, whose
 * closing brace's depth is pushed. */
static bool ta_cjs_template(ta_cjs_lexer *lexer, size_t *at)
{
    ta_bytes text = lexer->text;
    while (*at < text.length) {
        uint8_t byte = text.data[*at];
        if (byte == '\\') { *at += 2; continue; }
        if (byte == '`') { ++*at; return true; }
        if (byte == '$' && *at + 1 < text.length && text.data[*at + 1] == '{') {
            *at += 2;
            if (lexer->template_count == lexer->template_capacity &&
                !ta_cjs_grow(lexer, (ta_cjs_table){(void **)&lexer->templates, &lexer->template_capacity, sizeof *lexer->templates})) return false;
            lexer->templates[lexer->template_count++] = lexer->braces++;
            return true;
        }
        ++*at;
    }
    return true;
}

static bool ta_cjs_tokens(ta_cjs_lexer *lexer)
{
    ta_bytes text = lexer->text;
    size_t at = 0;
    /* A hashbang line is a comment. */
    if (text.length >= 2 && text.data[0] == '#' && text.data[1] == '!')
        while (at < text.length && text.data[at] != '\n') ++at;
    while (at < text.length) {
        uint8_t byte = text.data[at];
        size_t start = at;
        if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == '\f' || byte == '\v') { ++at; continue; }
        if (byte == '/' && at + 1 < text.length && text.data[at + 1] == '/') {
            while (at < text.length && text.data[at] != '\n') ++at;
            continue;
        }
        if (byte == '/' && at + 1 < text.length && text.data[at + 1] == '*') {
            at += 2;
            while (at + 1 < text.length && !(text.data[at] == '*' && text.data[at + 1] == '/')) ++at;
            at += 2;
            continue;
        }
        uint8_t kind = TA_CJS_PUNCTUATOR;
        if (byte == '"' || byte == '\'') {
            for (++at; at < text.length && text.data[at] != byte && text.data[at] != '\n'; ++at)
                if (text.data[at] == '\\') ++at;
            ++at;
            kind = TA_CJS_STRING;
        } else if (byte == '`') {
            ++at;
            if (!ta_cjs_template(lexer, &at)) return false;
            kind = TA_CJS_OTHER;
        } else if (byte == '/' && ta_cjs_regex_allowed(lexer)) {
            bool in_class = false;
            for (++at; at < text.length && text.data[at] != '\n'; ++at) {
                uint8_t c = text.data[at];
                if (c == '\\') ++at;
                else if (c == '[') in_class = true;
                else if (c == ']') in_class = false;
                else if (c == '/' && !in_class) break;
            }
            for (++at; at < text.length && ta_cjs_name_byte(text.data[at]); ++at) {}
            kind = TA_CJS_OTHER;
        } else if (byte >= '0' && byte <= '9') {
            while (at < text.length && (ta_cjs_name_byte(text.data[at]) || text.data[at] == '.')) ++at;
            kind = TA_CJS_OTHER;
        } else if (ta_cjs_name_byte(byte)) {
            while (at < text.length && ta_cjs_name_byte(text.data[at])) ++at;
            kind = TA_CJS_NAME;
        } else if (byte == '.' && at + 2 < text.length && text.data[at + 1] == '.' && text.data[at + 2] == '.') {
            at += 3;
        } else if (byte == '=' && at + 1 < text.length && (text.data[at + 1] == '=' || text.data[at + 1] == '>')) {
            at += 2;
            kind = TA_CJS_OTHER;
        } else if (byte == '{') {
            ++lexer->braces;
            ++at;
        } else if (byte == '}') {
            ++at;
            if (lexer->braces != 0) --lexer->braces;
            if (lexer->template_count != 0 && lexer->templates[lexer->template_count - 1] == lexer->braces) {
                --lexer->template_count;
                if (!ta_cjs_template(lexer, &at)) return false;
                kind = TA_CJS_OTHER;
            }
        } else if (byte == '!' || byte == '<' || byte == '>' || byte == '+' || byte == '-' || byte == '*' ||
                   byte == '%' || byte == '&' || byte == '|' || byte == '^' || byte == '?' || byte == '~') {
            /* An operator; with = after it, a compound assignment, never the plain = a pattern looks for. */
            for (++at; at < text.length && (text.data[at] == '=' || text.data[at] == byte); ++at) {}
            kind = TA_CJS_OTHER;
        } else {
            ++at;
        }
        if (at > text.length) at = text.length;
        if (!ta_cjs_push(lexer, (ta_cjs_token){(uint32_t)start, (uint32_t)at, kind})) return false;
    }
    return true;
}

/* ---- What the tokens say: ES module syntax, CommonJS names, requires and exports. */

/* A name as a free reference: not a property (after .) and not a key (before :). */
static bool ta_cjs_free(const ta_cjs_lexer *lexer, uint32_t index, const char *name)
{
    return ta_cjs_is(lexer, index, name) && !(index > 0 && ta_cjs_is(lexer, index - 1, ".")) &&
        !ta_cjs_is(lexer, index + 1, ":");
}

/* import and export as Node's detection sees them: an import declaration or import.meta, or an
 * export declaration; import(...) is allowed in CommonJS. */
static bool ta_cjs_module_syntax(const ta_cjs_lexer *lexer)
{
    for (uint32_t i = 0; i < lexer->count; ++i) {
        if (ta_cjs_free(lexer, i, "import") && !ta_cjs_is(lexer, i + 1, "(")) return true;
        if (ta_cjs_free(lexer, i, "export") &&
            (ta_cjs_kind(lexer, i + 1, TA_CJS_NAME) || ta_cjs_is(lexer, i + 1, "{") || ta_cjs_is(lexer, i + 1, "*"))) return true;
    }
    return false;
}

static bool ta_cjs_names_used(const ta_cjs_lexer *lexer)
{
    static const char *const names[] = {"exports", "module", "require", "__filename", "__dirname"};
    for (uint32_t i = 0; i < lexer->count; ++i)
        for (size_t k = 0; k < sizeof names / sizeof names[0]; ++k)
            if (ta_cjs_free(lexer, i, names[k])) return true;
    return false;
}

/* A list of token indices (a require's string, an export's name), kept once each by their text. */
typedef struct {
    uint32_t *items;
    uint32_t count, capacity;
} ta_cjs_list;

/* A name's or a string's text, a string's without its quotes (an escape in it is kept as written). */
static ta_bytes ta_cjs_value(const ta_cjs_lexer *lexer, uint32_t index)
{
    const ta_cjs_token *token = &lexer->tokens[index];
    ta_bytes text = {lexer->text.data + token->start, token->end - token->start};
    if (token->kind == TA_CJS_STRING && text.length >= 2) text = (ta_bytes){text.data + 1, text.length - 2};
    return text;
}

static bool ta_cjs_add(ta_cjs_lexer *lexer, ta_cjs_list *list, uint32_t token)
{
    ta_bytes text = ta_cjs_value(lexer, token);
    for (uint32_t k = 0; k < list->count; ++k)
        if (ta_equal(ta_cjs_value(lexer, list->items[k]), text)) return true;
    if (list->count == list->capacity && !ta_cjs_grow(lexer, (ta_cjs_table){(void **)&list->items, &list->capacity, sizeof *list->items}))
        return false;
    list->items[list->count++] = token;
    return true;
}

/* require("x") at i: the string's token, or UINT32_MAX. */
static uint32_t ta_cjs_require_at(const ta_cjs_lexer *lexer, uint32_t i)
{
    if (ta_cjs_free(lexer, i, "require") && ta_cjs_is(lexer, i + 1, "(") && ta_cjs_kind(lexer, i + 2, TA_CJS_STRING) &&
        ta_cjs_is(lexer, i + 3, ")")) return i + 2;
    return UINT32_MAX;
}

typedef struct {
    ta_cjs_list requires, names, reexports;
    uint32_t refused; /* A token a refusal points at, or UINT32_MAX. */
    const char *why;
} ta_cjs_facts;

/* module.exports = { a, b: x, "c": y, ...require("d") }: its keys, from the brace at i. */
static bool ta_cjs_object_keys(ta_cjs_lexer *lexer, uint32_t i, ta_cjs_facts *facts)
{
    for (++i; i < lexer->count && !ta_cjs_is(lexer, i, "}");) {
        if (ta_cjs_is(lexer, i, "...")) {
            uint32_t required = ta_cjs_require_at(lexer, i + 1);
            if (required == UINT32_MAX) return true;
            if (!ta_cjs_add(lexer, &facts->reexports, required)) return false;
            i += 5;
        } else if (ta_cjs_kind(lexer, i, TA_CJS_NAME) || ta_cjs_kind(lexer, i, TA_CJS_STRING)) {
            if (!(ta_cjs_is(lexer, i + 1, ",") || ta_cjs_is(lexer, i + 1, "}") || ta_cjs_is(lexer, i + 1, ":"))) return true;
            if (!ta_cjs_add(lexer, &facts->names, i)) return false;
            if (ta_cjs_is(lexer, i + 1, ":")) {
                /* The value, to the next comma at this depth. */
                uint32_t depth = 0;
                for (i += 2; i < lexer->count; ++i) {
                    if (ta_cjs_is(lexer, i, "(") || ta_cjs_is(lexer, i, "[") || ta_cjs_is(lexer, i, "{")) ++depth;
                    else if (ta_cjs_is(lexer, i, ")") || ta_cjs_is(lexer, i, "]") || ta_cjs_is(lexer, i, "}")) {
                        if (depth == 0) break;
                        --depth;
                    } else if (depth == 0 && ta_cjs_is(lexer, i, ",")) break;
                }
            } else ++i;
        } else return true;
        if (ta_cjs_is(lexer, i, ",")) ++i;
    }
    return true;
}

static bool ta_cjs_facts_of(ta_cjs_lexer *lexer, ta_cjs_facts *facts)
{
    facts->refused = UINT32_MAX;
    for (uint32_t i = 0; i < lexer->count; ++i) {
        uint32_t required = ta_cjs_require_at(lexer, i);
        if (required != UINT32_MAX) {
            if (!ta_cjs_add(lexer, &facts->requires, required)) return false;
        } else if (ta_cjs_free(lexer, i, "require") && facts->refused == UINT32_MAX) {
            if (ta_cjs_is(lexer, i + 1, "(")) { facts->refused = i; facts->why = "a require whose specifier is not a string literal is not supported"; }
            else if (ta_cjs_is(lexer, i + 1, ".")) { facts->refused = i; facts->why = "require's properties (require.resolve, require.cache) are not supported"; }
        }
        /* exports.x =, exports["x"] =, module.exports.x =, module.exports["x"] = */
        uint32_t at = UINT32_MAX;
        if (ta_cjs_free(lexer, i, "exports")) at = i + 1;
        else if (ta_cjs_free(lexer, i, "module") && ta_cjs_is(lexer, i + 1, ".") && ta_cjs_is(lexer, i + 2, "exports")) at = i + 3;
        if (at != UINT32_MAX) {
            if (ta_cjs_is(lexer, at, ".") && ta_cjs_kind(lexer, at + 1, TA_CJS_NAME) && ta_cjs_is(lexer, at + 2, "=")) {
                if (!ta_cjs_add(lexer, &facts->names, at + 1)) return false;
            } else if (ta_cjs_is(lexer, at, "[") && ta_cjs_kind(lexer, at + 1, TA_CJS_STRING) && ta_cjs_is(lexer, at + 2, "]") &&
                       ta_cjs_is(lexer, at + 3, "=")) {
                if (!ta_cjs_add(lexer, &facts->names, at + 1)) return false;
            } else if (at == i + 3 && ta_cjs_is(lexer, at, "=")) {
                /* module.exports = require("x") or = { ... } */
                uint32_t reexported = ta_cjs_require_at(lexer, at + 1);
                if (reexported != UINT32_MAX) {
                    if (!ta_cjs_add(lexer, &facts->reexports, reexported)) return false;
                } else if (ta_cjs_is(lexer, at + 1, "{") && !ta_cjs_object_keys(lexer, at + 1, facts)) return false;
            }
        }
        /* Object.defineProperty(exports, "x", ...) and (module.exports, "x", ...) */
        if (ta_cjs_free(lexer, i, "Object") && ta_cjs_is(lexer, i + 1, ".") && ta_cjs_is(lexer, i + 2, "defineProperty") &&
            ta_cjs_is(lexer, i + 3, "(")) {
            uint32_t target = i + 4;
            if (ta_cjs_is(lexer, target, "exports")) target += 1;
            else if (ta_cjs_is(lexer, target, "module") && ta_cjs_is(lexer, target + 1, ".") && ta_cjs_is(lexer, target + 2, "exports")) target += 3;
            else target = UINT32_MAX;
            if (target != UINT32_MAX && ta_cjs_is(lexer, target, ",") && ta_cjs_kind(lexer, target + 1, TA_CJS_STRING) &&
                !ta_cjs_add(lexer, &facts->names, target + 1)) return false;
        }
        /* __exportStar(require("x"), exports) and __export(require("x")), as TypeScript emits them. */
        if ((ta_cjs_is(lexer, i, "__exportStar") || ta_cjs_is(lexer, i, "__export")) && ta_cjs_is(lexer, i + 1, "(")) {
            uint32_t reexported = ta_cjs_require_at(lexer, i + 2);
            if (reexported != UINT32_MAX && !ta_cjs_add(lexer, &facts->reexports, reexported)) return false;
        }
    }
    return true;
}

/* ---- The wrapper. */

static void ta_cjs_put(ta_buffer *out, ta_bytes bytes)
{
    if (out->length + bytes.length <= out->capacity) ta_copy(out->data + out->length, bytes.data, bytes.length);
    out->length += bytes.length;
}

static void ta_cjs_put_number(ta_buffer *out, uint32_t number)
{
    uint8_t digits[10];
    uint32_t count = 0;
    do digits[count++] = (uint8_t)('0' + number % 10); while ((number /= 10) != 0);
    while (count != 0) ta_cjs_put(out, (ta_bytes){&digits[--count], 1});
}

/* A string literal of bytes: quoted, with " and \ escaped and line breaks as escapes. */
static void ta_cjs_put_string(ta_buffer *out, ta_bytes bytes)
{
    ta_cjs_put(out, ta_text("\""));
    for (size_t i = 0; i < bytes.length; ++i) {
        uint8_t byte = bytes.data[i];
        if (byte == '"' || byte == '\\') ta_cjs_put(out, byte == '"' ? ta_text("\\\"") : ta_text("\\\\"));
        else if (byte == '\n' || byte == '\r') ta_cjs_put(out, byte == '\n' ? ta_text("\\n") : ta_text("\\r"));
        else ta_cjs_put(out, (ta_bytes){&bytes.data[i], 1});
    }
    ta_cjs_put(out, ta_text("\""));
}

/* A token's text as a string literal: a string as written, a name quoted. */
static void ta_cjs_put_key(ta_buffer *out, const ta_cjs_lexer *lexer, uint32_t index)
{
    const ta_cjs_token *token = &lexer->tokens[index];
    ta_bytes text = {lexer->text.data + token->start, token->end - token->start};
    if (token->kind == TA_CJS_STRING) ta_cjs_put(out, text);
    else ta_cjs_put_string(out, text);
}

static bool ta_cjs_json_specifier(const ta_cjs_lexer *lexer, uint32_t index)
{
    const ta_cjs_token *token = &lexer->tokens[index];
    return token->end - token->start >= 7 &&
        ta_equal((ta_bytes){lexer->text.data + token->end - 6, 5}, ta_text(".json"));
}

/* A CommonJS source being wrapped, on the compilation's stack of them: its requires are resolved in
 * order (current is the one resolving), which wraps the CommonJS sources they name first. A require
 * that names a source on the stack closes a cycle. Node runs a module's text until a require runs
 * the module required, and a module required while it runs gives its exports so far; an import's
 * module runs before its importer. So the edge into the cycle from the source it closes on (that
 * source's current require) is an import defer, whose module runs when the require reads it; that
 * source's module.exports is a live binding, and the require closing the cycle imports it by name,
 * not through a namespace object, which is made once the module has run. A program without a cycle
 * among its CommonJS modules imports as before. */
enum { TA_CJS_IMPORT, TA_CJS_DEFER, TA_CJS_LIVE };

typedef struct ta_cjs_frame {
    struct ta_cjs_frame *next;
    uint32_t index, current;
    uint8_t *kinds; /* Per require, how it is imported: TA_CJS_IMPORT, TA_CJS_DEFER or TA_CJS_LIVE. */
    bool live;
} ta_cjs_frame;

/* What the wrapper declares: the facts, each re-export's answer (ta_commonjs_reexport), and the
 * named exports, its own (the facts' names) first, then those its CommonJS re-exports add; which
 * requires are deferred, and whether module.exports is live (ta_cjs_frame). */
typedef struct {
    const ta_cjs_lexer *lexer;
    const ta_cjs_facts *facts;
    ta_bytes name, original;
    const ta_commonjs_reexport *reexports;
    const ta_bytes *names;
    uint32_t own_count, name_count;
    const ta_cjs_frame *frame;
} ta_cjs_wrapping;

/* Whether a name a re-export adds can be written between double quotes as it is. */
static bool ta_cjs_plain_name(ta_bytes name)
{
    for (size_t i = 0; i < name.length; ++i)
        if (name.data[i] == '"' || name.data[i] == '\\' || name.data[i] == '\n' || name.data[i] == '\r') return false;
    return name.length != 0 && !ta_equal(name, ta_text("default")) && !ta_equal(name, ta_text("module.exports"));
}

/* The prefix (one line, so the original's lines keep their numbers), the original and the suffix. */
static void ta_cjs_write(ta_buffer *out, const ta_cjs_wrapping *wrapping, uint32_t *shift)
{
    const ta_cjs_lexer *lexer = wrapping->lexer;
    const ta_cjs_facts *facts = wrapping->facts;
    const ta_cjs_frame *frame = wrapping->frame;
    for (uint32_t k = 0; k < facts->requires.count; ++k) {
        uint8_t kind = frame->kinds ? frame->kinds[k] : TA_CJS_IMPORT;
        ta_cjs_put(out, kind == TA_CJS_DEFER ? ta_text("import defer * as __tinyscript_cjs_") :
                        kind == TA_CJS_LIVE ? ta_text("import { \"module.exports\" as __tinyscript_cjs_") :
                        ta_text("import * as __tinyscript_cjs_"));
        ta_cjs_put_number(out, k);
        ta_cjs_put(out, kind == TA_CJS_LIVE ? ta_text(" } from ") : ta_text(" from "));
        ta_cjs_put_key(out, lexer, facts->requires.items[k]);
        if (ta_cjs_json_specifier(lexer, facts->requires.items[k])) ta_cjs_put(out, ta_text(" with { type: \"json\" }"));
        ta_cjs_put(out, ta_text("; "));
    }
    ta_cjs_put(out, frame->live ?
        ta_text("var __tinyscript_cjs_exports = {}; const __tinyscript_cjs = { get exports() { return __tinyscript_cjs_exports; }, "
                "set exports(value) { __tinyscript_cjs_exports = value; } }; ") :
        ta_text("const __tinyscript_cjs = { exports: {} }; "));
    ta_cjs_put(out, ta_text("function __tinyscript_cjs_value(namespace) { return \"module.exports\" in namespace ? "
                            "namespace[\"module.exports\"] : namespace; } "
                            "const __tinyscript_cjs_require = function require(specifier) { switch (specifier) { "));
    for (uint32_t k = 0; k < facts->requires.count; ++k) {
        ta_cjs_put(out, ta_text("case "));
        ta_cjs_put_key(out, lexer, facts->requires.items[k]);
        ta_cjs_put(out, ta_text(": return "));
        if (ta_cjs_json_specifier(lexer, facts->requires.items[k])) {
            ta_cjs_put(out, ta_text("__tinyscript_cjs_"));
            ta_cjs_put_number(out, k);
            ta_cjs_put(out, ta_text(".default; "));
        } else if (frame->kinds && frame->kinds[k] == TA_CJS_LIVE) {
            ta_cjs_put(out, ta_text("__tinyscript_cjs_"));
            ta_cjs_put_number(out, k);
            ta_cjs_put(out, ta_text("; "));
        } else {
            ta_cjs_put(out, ta_text("__tinyscript_cjs_value(__tinyscript_cjs_"));
            ta_cjs_put_number(out, k);
            ta_cjs_put(out, ta_text("); "));
        }
    }
    ta_cjs_put(out, ta_text("} throw new Error(\"Cannot find module '\" + specifier + \"'\"); }; "
                            "(function (exports, require, module, __filename, __dirname) {"));
    *shift = (uint32_t)out->length;
    /* The original text; a hashbang becomes a line comment of the same length. */
    ta_bytes original = wrapping->original;
    if (original.length >= 2 && original.data[0] == '#' && original.data[1] == '!') {
        ta_cjs_put(out, ta_text("//"));
        original = (ta_bytes){original.data + 2, original.length - 2};
    }
    ta_cjs_put(out, original);
    ta_bytes name = wrapping->name;
    size_t folder = name.length;
    while (folder != 0 && name.data[folder - 1] != '/') --folder;
    ta_cjs_put(out, ta_text("\n}).call(__tinyscript_cjs.exports, __tinyscript_cjs.exports, __tinyscript_cjs_require, "
                            "__tinyscript_cjs, "));
    ta_cjs_put_string(out, name);
    ta_cjs_put(out, ta_text(", "));
    ta_cjs_put_string(out, (ta_bytes){name.data, folder != 0 ? folder - 1 : 0});
    ta_cjs_put(out, frame->live ? ta_text(");\n") : ta_text(");\nconst __tinyscript_cjs_exports = __tinyscript_cjs.exports;\n"));
    ta_cjs_put(out, ta_text("export { __tinyscript_cjs_exports as default, __tinyscript_cjs_exports as \"module.exports\" };\n"));
    for (uint32_t k = 0; k < facts->names.count; ++k) {
        uint32_t token = facts->names.items[k];
        ta_bytes text = ta_cjs_value(lexer, token);
        if (ta_equal(text, ta_text("default")) || ta_equal(text, ta_text("module.exports"))) continue;
        ta_cjs_put(out, ta_text("const __tinyscript_cjs_n"));
        ta_cjs_put_number(out, k);
        ta_cjs_put(out, ta_text(" = __tinyscript_cjs_exports?.["));
        ta_cjs_put_key(out, lexer, token);
        ta_cjs_put(out, ta_text("]; export { __tinyscript_cjs_n"));
        ta_cjs_put_number(out, k);
        ta_cjs_put(out, ta_text(" as "));
        ta_cjs_put_key(out, lexer, token);
        ta_cjs_put(out, ta_text(" };\n"));
    }
    /* A CommonJS re-export's names are this module's own, read from its module.exports, as Node
     * reads them; two re-exports of the same names (React's production and development builds,
     * chosen by an if) then declare each once. */
    for (uint32_t k = wrapping->own_count; k < wrapping->name_count; ++k) {
        ta_cjs_put(out, ta_text("const __tinyscript_cjs_r"));
        ta_cjs_put_number(out, k);
        ta_cjs_put(out, ta_text(" = __tinyscript_cjs_exports?.[\""));
        ta_cjs_put(out, wrapping->names[k]);
        ta_cjs_put(out, ta_text("\"]; export { __tinyscript_cjs_r"));
        ta_cjs_put_number(out, k);
        ta_cjs_put(out, ta_text(" as \""));
        ta_cjs_put(out, wrapping->names[k]);
        ta_cjs_put(out, ta_text("\" };\n"));
    }
    for (uint32_t k = 0; k < facts->reexports.count; ++k) {
        if (wrapping->reexports[k].commonjs) continue;
        ta_cjs_put(out, ta_text("export * from "));
        ta_cjs_put_key(out, lexer, facts->reexports.items[k]);
        ta_cjs_put(out, ta_text(";\n"));
    }
}

/* Whether a source is CommonJS by Node's rules: .cjs always; .js when it has no ES module syntax,
 * uses a CommonJS name, and its package's type is not "module" (asked of the caller only then);
 * .mjs, .ts and the rest never. A source that is CommonJS gets its wrapped text. */
bool ta_commonjs_wrap(ta_compilation *compilation, const ta_commonjs_source *source, ta_commonjs_result *result)
{
    ta_bytes name = source->name;
    bool cjs = name.length >= 4 && ta_equal((ta_bytes){name.data + name.length - 4, 4}, ta_text(".cjs"));
    bool js = name.length >= 3 && ta_equal((ta_bytes){name.data + name.length - 3, 3}, ta_text(".js"));
    *result = (ta_commonjs_result){source->text, 0, false, NULL, 0};
    if (!cjs && !js) return true;
    ta_cjs_lexer lexer = {.text = source->text, .arena = &compilation->arena};
    ta_cjs_facts facts = {0};
    ta_place place = {.compilation = compilation, .source_index = source->index};
    if (!ta_cjs_tokens(&lexer)) return ta_limit(&place, "CommonJS detection exceeds compilation workspace"), false;
    if (!cjs && (ta_cjs_module_syntax(&lexer) || !ta_cjs_names_used(&lexer) ||
                 source->module_type(source->context, source->index))) return true;
    if (!ta_cjs_facts_of(&lexer, &facts)) return ta_limit(&place, "CommonJS module exceeds compilation workspace"), false;
    if (facts.refused != UINT32_MAX) {
        place.offset = lexer.tokens[facts.refused].start;
        return ta_error(&place, facts.why), false;
    }
    /* Each require resolved, on the stack of sources being wrapped (ta_cjs_frame). */
    uint32_t requires = facts.requires.count;
    ta_cjs_frame frame = {compilation->commonjs_frames, source->index, 0, NULL, false};
    uint32_t *targets = requires ? ta_allocate(&compilation->arena, requires * sizeof *targets, _Alignof(uint32_t)) : NULL;
    if (requires && (targets == NULL || (frame.kinds = ta_allocate(&compilation->arena, requires, 1)) == NULL))
        return ta_limit(&place, "CommonJS module exceeds compilation workspace"), false;
    if (requires) ta_zero(frame.kinds, requires);
    compilation->commonjs_frames = &frame;
    for (uint32_t k = 0; k < requires; ++k) {
        targets[k] = UINT32_MAX;
        if (ta_cjs_json_specifier(&lexer, facts.requires.items[k])) continue;
        const ta_cjs_token *token = &lexer.tokens[facts.requires.items[k]];
        ta_commonjs_reexport asked = {{lexer.text.data + token->start, token->end - token->start}, token->start, NULL, 0, false, UINT32_MAX};
        frame.current = k;
        if (!source->reexport(source->context, source->index, &asked)) {
            compilation->commonjs_frames = frame.next;
            return false;
        }
        targets[k] = asked.target;
        for (ta_cjs_frame *on = &frame; on != NULL && asked.commonjs; on = on->next)
            if (on->index == asked.target) {
                on->live = true;
                if (on != &frame) on->kinds[on->current] = TA_CJS_DEFER;
                frame.kinds[k] = TA_CJS_LIVE;
                break;
            }
    }
    compilation->commonjs_frames = frame.next;
    /* Every require of a module one require defers or imports by name is imported the same way: an
     * import of it would run it first, or read its namespace object before it is made. */
    for (uint32_t k = 0; k < requires; ++k)
        for (uint32_t j = 0; frame.kinds[k] != TA_CJS_IMPORT && j < requires; ++j)
            if (targets[j] == targets[k]) frame.kinds[j] = frame.kinds[k];
    /* Each re-export asked of the importer, then the names: the module's own, and the plain ones
     * its CommonJS re-exports declare that it does not. */
    uint32_t reexports = facts.reexports.count, total = facts.names.count;
    ta_commonjs_reexport *answers = reexports ? ta_allocate(&compilation->arena, reexports * sizeof *answers, _Alignof(ta_commonjs_reexport)) : NULL;
    if (reexports && answers == NULL) return ta_limit(&place, "CommonJS module exceeds compilation workspace"), false;
    for (uint32_t k = 0; k < reexports; ++k) {
        const ta_cjs_token *token = &lexer.tokens[facts.reexports.items[k]];
        answers[k] = (ta_commonjs_reexport){{lexer.text.data + token->start, token->end - token->start}, token->start, NULL, 0, false, UINT32_MAX};
        if (!source->reexport(source->context, source->index, &answers[k])) return false;
        if (answers[k].commonjs) total += answers[k].name_count;
    }
    ta_bytes *names = total ? ta_allocate(&compilation->arena, total * sizeof *names, _Alignof(ta_bytes)) : NULL;
    if (total && names == NULL) return ta_limit(&place, "CommonJS module exceeds compilation workspace"), false;
    uint32_t count = 0;
    for (uint32_t k = 0; k < facts.names.count; ++k) names[count++] = ta_cjs_value(&lexer, facts.names.items[k]);
    for (uint32_t k = 0; k < reexports; ++k)
        for (uint32_t n = 0; answers[k].commonjs && n < answers[k].name_count; ++n) {
            ta_bytes added = answers[k].names[n];
            bool known = !ta_cjs_plain_name(added);
            for (uint32_t i = 0; i < count && !known; ++i) known = ta_equal(names[i], added);
            if (!known) names[count++] = added;
        }
    ta_cjs_wrapping wrapping = {&lexer, &facts, name, source->text, answers, names, facts.names.count, count, &frame};
    uint32_t shift = 0;
    ta_buffer measure = {NULL, 0, 0};
    ta_cjs_write(&measure, &wrapping, &shift);
    uint8_t *data = ta_allocate(&compilation->arena, measure.length, 1);
    if (data == NULL) return ta_limit(&place, "CommonJS module exceeds compilation workspace"), false;
    ta_buffer out = {data, measure.length, 0};
    ta_cjs_write(&out, &wrapping, &shift);
    *result = (ta_commonjs_result){{data, out.length}, shift, true, names, count};
    return true;
}
