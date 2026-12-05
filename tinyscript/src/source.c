#include "resolve.h"
#include "lower-tree.h"
#include "number.h"
#include "unicode.inc"
#include "tinyparse.h"
#include "grammar-symbols.h"
#include "grammar-tables.inc"
#include "estree.h"
tinyparse_result javascript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result javascript_run(tinyparse_parser *parser);
tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result typescript_run(tinyparse_parser *parser);

/* A node of a tree: a cursor's storage, copied freely, and its tree's tables. */
typedef struct {
    const ta_syntax *syntax;
    tinyparse_tree_cursor_storage storage;
} ta_syntax_node;

enum { TA_ID_START = 1, TA_ID_CONTINUE, TA_OTHER };

static bool ta_in_unicode_property(const uint32_t *bounds, size_t count, uint32_t point)
{
    size_t low = 0;
    while (low < count) {
        size_t mid = low + (count - low) / 2;
        if (bounds[mid] <= point) low = mid + 1;
        else count = mid;
    }
    return low % 2 != 0;
}

static uint8_t ta_identifier_class(uint32_t point)
{
    if (point < 0x80) {
        if ((point >= 'a' && point <= 'z') || (point >= 'A' && point <= 'Z') ||
            point == '_' || point == '$') return TA_ID_START;
        return point >= '0' && point <= '9' ? TA_ID_CONTINUE : TA_OTHER;
    }
    if (ta_in_unicode_property(ta_ucd_id_start, sizeof ta_ucd_id_start / sizeof(uint32_t), point))
        return TA_ID_START;
    if (ta_in_unicode_property(ta_ucd_id_continue, sizeof ta_ucd_id_continue / sizeof(uint32_t), point))
        return TA_ID_CONTINUE;
    return TA_OTHER;
}

/* ID_Start or ID_Continue, for the group names of regular expressions (regexp-compile.c). */
bool ta_unicode_identifier(uint32_t point, bool start)
{
    uint8_t kind = ta_identifier_class(point);
    return kind == TA_ID_START || (!start && kind == TA_ID_CONTINUE);
}

typedef struct {
    bool names;     /* A `\u` escape or a non-ASCII character: names to check at their leaves. */
    size_t invalid; /* The offset of invalid UTF-8, or SIZE_MAX. */
} ta_lexical_view;

/* tinyparse's std grammars read UTF-8 as it is: Unicode spaces and line
 * terminators by their bytes, and every other non-ASCII character as part of a
 * name, since a byte lexer holds no ID_Start or ID_Continue table. So the source
 * is pushed unchanged once it is valid UTF-8, and a name holding a non-ASCII
 * character or an escape is checked at its leaf (ta_invalid_name). */
static tinyparse_result ta_push_source(tinyparse_parser *parser, ta_bytes text, ta_lexical_view *view)
{
    size_t pos = 0;
    while (pos < text.length) {
        uint8_t byte = text.data[pos];
        if (byte < 0x80) {
            if (byte == '\\' && pos + 1 < text.length && text.data[pos + 1] == 'u') view->names = true;
            ++pos;
            continue;
        }
        size_t start = pos;
        uint32_t point;
        if (!ta_source_point(text, &pos, &point)) {
            view->invalid = start;
            return TINYPARSE_SYNTAX_ERROR;
        }
        view->names = true;
    }
    return tinyparse_push(parser, (tinyparse_string){text.data, (uint32_t)text.length});
}

static bool ta_name_terminal(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name ||
           symbol == TA_GRAMMAR_private_property_identifier;
}

/* Bound only the reserved-word comparison. An identifier itself can be long. */
static bool ta_valid_name(ta_bytes raw, bool binding)
{
    static const char *const reserved[] = {
        "break", "case", "catch", "class", "const", "continue", "debugger", "default",
        "delete", "do", "else", "enum", "export", "extends", "false", "finally", "for",
        "function", "if", "import", "in", "instanceof", "new", "null", "return", "super",
        "switch", "this", "throw", "true", "try", "typeof", "var", "void", "while", "with",
        /* Reserved in strict code, the only code Tinyscript compiles (d-strict). */
        "implements", "interface", "let", "package", "private", "protected", "public", "static", "yield"
    };
    uint8_t spelling[10];
    size_t count = 0, pos = raw.length && raw.data[0] == '#' ? 1u : 0u;
    while (pos < raw.length) {
        uint32_t point;
        if (!ta_identifier_point(raw, &pos, &point)) return false;
        uint8_t kind = ta_identifier_class(point);
        if (kind != TA_ID_START && (count == 0 || kind != TA_ID_CONTINUE)) return false;
        if (count < sizeof spelling) spelling[count] = point < 0x80 ? (uint8_t)point : 0;
        ++count;
    }
    if (binding && count <= sizeof spelling)
        for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; ++i)
            if (ta_equal((ta_bytes){spelling, count}, ta_text(reserved[i]))) return false;
    return count != 0;
}

static bool ta_contains_escape(ta_bytes raw)
{
    for (size_t i = 0; i < raw.length; ++i)
        if (raw.data[i] == '\\') return true;
    return false;
}

/* A name the grammar admitted unchecked: one with an escape or a non-ASCII character. */
static bool ta_unchecked_name(ta_bytes raw)
{
    for (size_t i = 0; i < raw.length; ++i)
        if (raw.data[i] == '\\' || raw.data[i] >= 0x80) return true;
    return false;
}

static uint32_t ta_invalid_name(const ta_syntax *syntax, ta_bytes source, bool expression)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cur = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        if (!tinyparse_tree_cursor_goto_first_child(cur)) {
            ta_grammar_symbol symbol = ta_symbol(syntax, cur);
            if (ta_name_terminal(symbol)) {
                uint32_t start = tinyparse_tree_cursor_start_byte(cur) - (expression ? 1u : 0u);
                uint32_t end = tinyparse_tree_cursor_end_byte(cur) - (expression ? 1u : 0u);
                if (start > end || end > source.length) return 0;
                ta_bytes raw = {source.data + start, end - start};
                if (ta_unchecked_name(raw) && !ta_valid_name(raw, symbol == TA_GRAMMAR_identifier))
                    return start;
            }
            while (!tinyparse_tree_cursor_goto_next_sibling(cur))
                if (!tinyparse_tree_cursor_goto_parent(cur)) return UINT32_MAX;
        }
    }
}

/* Bindings compare the decoded UTF-8 bytes. Allocate decoded names only after
 * the contiguous terminal vector is complete. Unescaped names borrow source. */
static bool ta_decode_names(ta_compilation *compilation, ta_tokens *tokens)
{
    for (uint32_t i = 0; i < tokens->count; ++i) {
        ta_token *token = &tokens->tokens[i];
        if (!token->escaped_identifier) continue;
        ta_bytes raw = token->text;
        uint8_t *bytes = ta_allocate(&compilation->arena, raw.length, 1);
        if (!bytes) return false;
        ta_buffer buffer = {bytes, raw.length, 0};
        ta_writer out = {&buffer, false};
        for (size_t pos = 0; pos < raw.length;) {
            uint32_t point;
            if (!ta_identifier_point(raw, &pos, &point)) return false;
            ta_write_utf8_point(&out, point);
        }
        if (out.failed) return false;
        token->text = (ta_bytes){bytes, buffer.length};
    }
    return true;
}

static uint32_t ta_token_kind(ta_grammar_symbol symbol, ta_bytes text)
{
    if (symbol == TA_GRAMMAR_number) return TA_LITERAL_NUMBER;
    if (symbol == TA_GRAMMAR_string) return TA_LITERAL_STRING;
    if (symbol == TA_GRAMMAR_regex) return TA_LITERAL_REGEX;
    uint8_t head = text.data[0];
    if ((head >= 'a' && head <= 'z') || (head >= 'A' && head <= 'Z') ||
        head == '_' || head == '$' || head >= 0x80) return TA_WORD;
    return TA_PUNCTUATION;
}

static bool ta_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
        symbol == TA_GRAMMAR_block_comment || symbol == TA_GRAMMAR_html_comment ||
        symbol == TA_GRAMMAR_hash_bang;
}

typedef struct {
    ta_compilation *compilation;
    ta_tokens *output;
    uint32_t index;
    tinyparse_parser *parser;
} ta_scan_operation;

/* The engine that parses. The grammars are the generated parsers' static tables, read in place:
 * javascript_load and typescript_load hand them out and take nothing from the grant. */
struct ta_tinyscript_compiler {
    tinyparse_engine *engine;
};

static bool ta_parent_is(tinyparse_tree_cursor *cursor, const ta_syntax *syntax, ta_grammar_symbol symbol)
{
    return tinyparse_tree_cursor_goto_parent(cursor) && ta_symbol(syntax, cursor) == symbol;
}

typedef struct { uint32_t end, skip_start, skip_end; uint8_t lexical; bool function_var; } ta_pattern_names;

static bool ta_pattern_skips(const ta_pattern_names *pattern, uint32_t start)
{
    return start >= pattern->skip_start && start < pattern->skip_end;
}

/* A function or class in a pattern's default has names of its own. */
static bool ta_nested_scope(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_function_expression ||
           symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_class_expression ||
           symbol == TA_GRAMMAR_method_definition;
}

/* The declarator or for-in/of binding target under the cursor binds a
 * pattern: record the bytes its names lie in. */
static uint32_t ta_pattern_end(ta_syntax_node node)
{
    tinyparse_tree_cursor *target = (tinyparse_tree_cursor *)&node.storage;
    if (ta_symbol(node.syntax, target) != TA_GRAMMAR_binding_target &&
        !ta_goto_field(node.syntax, target, TA_GRAMMAR_FIELD_name)) return 0;
    if (!tinyparse_tree_cursor_goto_first_child(target)) return 0;
    ta_grammar_symbol shape = ta_symbol(node.syntax, target);
    if (shape != TA_GRAMMAR_array_pattern && shape != TA_GRAMMAR_object_pattern) return 0;
    return tinyparse_tree_cursor_end_byte(target);
}

/* An identifier a pattern binds: a binding target's, or a shorthand property's. */
static bool ta_pattern_name(ta_syntax_node node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    return ta_field(node.syntax, cursor) == TA_GRAMMAR_FIELD_shorthand ||
        ta_parent_is(cursor, node.syntax, TA_GRAMMAR_binding_target);
}

/* Generic declarations are indexed by the lexical extent of the function
 * or type that owns the parsed parameter list. A default is not a bound.
 * Only a standalone named or inline record bound supplies a layout. */
static bool ta_index_parameters(ta_compilation *compilation, ta_tokens *source, uint32_t begin)
{
    const ta_token *list = source->tokens + begin, *end = source->tokens + source->count;
    for (const ta_token *parameter = list + 1; parameter < end && parameter->offset < list->type_end;) {
        if (parameter->type_fact != TA_TS_PARAMETER) { ++parameter; continue; }
        uint32_t after = parameter->type_end;
        const ta_token *binding = parameter + ta_equal(parameter->text, ta_text("const"));
        if (binding >= end || !binding->identifier) return false;
        ta_ts_declaration *name = ta_allocate(&compilation->arena, sizeof *name, _Alignof(ta_ts_declaration));
        if (!name) return false;
        *name = (ta_ts_declaration){.next = source->type_names, .name = binding->text,
            .scope_begin = list->offset, .scope_end = list->type_scope_end};
        source->type_names = name;
        if (end - binding >= 3 && ta_equal(binding[1].text, ta_text("extends"))) {
            const ta_token *value = binding + 2;
            if (value->type_fact == TA_TS_OBJECT || value->identifier) {
                const ta_token *tail = ta_after_record_type(source, value);
                if (tail[-1].source_end == after || (tail < end && ta_equal(tail->text, ta_text("=")))) name->target = value;
            }
        }
        do { ++parameter; } while (parameter < end && parameter->offset < after);
    }
    return true;
}

/* Build the source-local index after decoding names. The token array stays
 * contiguous and forward alias references cost nothing in generated code. */
static bool ta_index_types(ta_compilation *compilation, ta_tokens *source)
{
    for (uint32_t i = 0; i + 2 < source->count; ++i) {
        const ta_token *decl = &source->tokens[i];
        if (decl->type_fact == TA_TS_PARAMETERS && !ta_index_parameters(compilation, source, i)) return false;
        if (decl->type_fact != TA_TS_DECLARATION) continue;
        ta_ts_declaration *name = ta_allocate(&compilation->arena, sizeof *name, _Alignof(ta_ts_declaration));
        if (!name) return false;
        *name = (ta_ts_declaration){.next = source->type_names, .name = decl[1].text};
        source->type_names = name;
        uint32_t target = i + 2;
        if (source->tokens[target].type_fact == TA_TS_PARAMETERS) {
            uint32_t after = source->tokens[target].type_end;
            do { ++target; } while (target < source->count && source->tokens[target].offset < after);
        }
        if (target < source->count && ta_equal(decl->text, ta_text("type")) &&
            ta_equal(source->tokens[target].text, ta_text("="))) ++target;
        if (target >= source->count) continue;
        ta_token *value = &source->tokens[target];
        if (ta_equal(decl->text, ta_text("interface")) && ta_equal(value->text, ta_text("extends"))) {
            value->type_fact = TA_TS_HERITAGE;
            value->type_end = decl->type_end;
            name->target = value;
            continue;
        }
        if (value->type_fact != TA_TS_OBJECT && !value->identifier) continue;
        const ta_token *tail = ta_after_record_type(source, value);
        if (tail[-1].source_end == decl->type_end ||
            (tail < source->tokens + source->count && ta_equal(tail->text, ta_text(";")) &&
             tail->source_end == decl->type_end)) name->target = value;
    }
    return true;
}

static bool ta_typescript_source(const ta_tinyscript_source *source)
{
    size_t n = source->name.length;
    return n >= 3 && ta_equal((ta_bytes){source->name.data + n - 3, 3}, ta_text(".ts"));
}

/* Use the owning syntax node to distinguish named evaluation from an
 * anonymous function nested in a conditional, comma expression or call. */
static uint32_t ta_inferred_name(ta_syntax_node node, const ta_tokens *tokens, bool method)
{
    const ta_syntax *syntax = node.syntax;
    tinyparse_tree_cursor *cur = (tinyparse_tree_cursor *)&node.storage;
    ta_grammar_field key;
    if (method) {
        /* The caller stands on the formal parameters. Method names precede
         * these, including computed names evaluated in the enclosing scope. */
        while (tinyparse_tree_cursor_goto_previous_sibling(cur))
            if (!ta_trivia(ta_symbol(syntax, cur))) break;
        key = TA_GRAMMAR_FIELD_name;
    } else for (;;) {
        ta_grammar_field role = ta_field(syntax, cur);
        if (!tinyparse_tree_cursor_goto_parent(cur)) return 0;
        ta_grammar_symbol owner = ta_symbol(syntax, cur);
        if (owner == TA_GRAMMAR_parenthesized_expression) continue;
        if (owner == TA_GRAMMAR_variable_declarator && role == TA_GRAMMAR_FIELD_value) key = TA_GRAMMAR_FIELD_name;
        else if (owner == TA_GRAMMAR_pair && role == TA_GRAMMAR_FIELD_value) key = TA_GRAMMAR_FIELD_key;
        else if (owner == TA_GRAMMAR_field_definition && role == TA_GRAMMAR_FIELD_value) key = TA_GRAMMAR_FIELD_property;
        else if (owner == TA_GRAMMAR_assignment_expression && role == TA_GRAMMAR_FIELD_right) key = TA_GRAMMAR_FIELD_left;
        else if (owner == TA_GRAMMAR_pattern_property && role == TA_GRAMMAR_FIELD_value) key = TA_GRAMMAR_FIELD_shorthand;
        /* A pattern element's or parameter's default names it after its binding target. */
        else if ((owner == TA_GRAMMAR_pattern_element || owner == TA_GRAMMAR_formal_parameter) &&
                 role == TA_GRAMMAR_FIELD_value) key = TA_GRAMMAR_NO_FIELD;
        else return 0;
        break;
    }
    if (key != TA_GRAMMAR_NO_FIELD ? !ta_goto_field(syntax, cur, key) :
        !tinyparse_tree_cursor_goto_first_child(cur)) return 0;
    uint32_t begin = tinyparse_tree_cursor_start_byte(cur), end = tinyparse_tree_cursor_end_byte(cur);
    uint32_t lo = 0, hi = tokens->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (tokens->tokens[mid].offset < begin) lo = mid + 1;
        else hi = mid;
    }
    if (lo == tokens->count) return 0;
    const ta_token *token = tokens->tokens + lo;
    if (method || key == TA_GRAMMAR_FIELD_key || key == TA_GRAMMAR_FIELD_property) {
        if (ta_equal(token->text, ta_text("[")) || token->kind == TA_LITERAL_NUMBER) return UINT32_MAX;
    }
    return token->source_end == end && (token->kind == TA_WORD || token->kind == TA_LITERAL_STRING) ? lo + 1 : 0;
}

static bool ta_scan_one(ta_scan_operation operation)
{
    ta_compilation *compilation = operation.compilation;
    ta_tokens *output = operation.output;
    bool typescript = ta_typescript_source(&compilation->sources[operation.index]);
    const ta_syntax syntax = {tinyparse_parser_tree(operation.parser), typescript ? &ta_typescript_grammar : &ta_javascript_grammar};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax.tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    const ta_bytes text = compilation->sources[operation.index].text;
    output->tokens = ta_allocate(&compilation->arena, 0, _Alignof(ta_token));
    if (output->tokens == NULL) return false;
    /* The generated parser has already resolved nested holes, braces in
     * strings, and regexp lexical goals. Record its delimiter positions
     * so raw template text never becomes a binding or a block delimiter. */
    struct { uint32_t begin, end, hole_begin, hole_end; } templates[TA_MAX_LOCALS];
    unsigned template_depth = 0;
    bool function_var = false;
    uint8_t lexical = TA_LEXICAL_NONE;
    uint32_t declarator_end = 0, statement_end = 0, case_colon = 0;
    /* A declarator's pattern: each name it binds carries the declarator's
     * let, const or var flag, not only its first token. Names a function or
     * class in a default binds are that function's. */
    ta_pattern_names pattern = {0};
    uint8_t try_clauses = 0;
    uint32_t depth = 0, function_start = 0, function_end = 0, inferred_name = 0;
    uint32_t class_end = 0, class_body = 0, class_element_end = 0;
    bool class_declaration = false;
    uint8_t class_element_kind = 0;
    uint32_t field_value = 0, field_property = 0;
    uint8_t form = TA_FORM_NONE, type_fact = TA_TS_NONE;
    uint32_t type_start = 0, type_end = 0, scope_end = 0;
    bool has_types = false;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(&syntax, cursor);
        bool assertion = typescript && symbol == TA_GRAMMAR_assertion_suffix;
        bool nonnull = typescript && symbol == TA_GRAMMAR_non_null_bang;
        if ((assertion || nonnull) && output->count &&
            ta_has_line_break(text, output->tokens[output->count - 1].source_end, tinyparse_tree_cursor_start_byte(cursor))) {
            assertion = false;
            nonnull = false;
        }
        /* An overload signature and every declare statement are erased:
         * one token the statement readers skip. */
        bool overload = typescript && (symbol == TA_GRAMMAR_function_signature ||
                                       symbol == TA_GRAMMAR_ambient_declaration);
        bool trivia = ta_trivia(symbol) || nonnull;
        /* Erase only expression position type arguments. Declaration type
         * arguments still feed annotation analysis, and relational < / >
         * remain executable wherever the grammar parsed a comparison. */
        if (typescript && symbol == TA_GRAMMAR_type_arguments_instantiation) trivia = true;
        if (typescript && symbol == TA_GRAMMAR_type_arguments) {
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&direct;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                ta_grammar_symbol kind = ta_symbol(&syntax, owner);
                trivia = kind == TA_GRAMMAR_call_tail || kind == TA_GRAMMAR_new_expression || kind == TA_GRAMMAR_type_assertion;
            }
        }
        if (symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression) {
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *field = (tinyparse_tree_cursor *)&direct;
            if (!ta_goto_field(&syntax, field, TA_GRAMMAR_FIELD_body)) return false;
            class_body = tinyparse_tree_cursor_start_byte(field);
            class_end = tinyparse_tree_cursor_end_byte(cursor);
            class_declaration = symbol == TA_GRAMMAR_class_declaration;
            inferred_name = ta_inferred_name((ta_syntax_node){&syntax, storage}, output, false);
        }
        if (symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_field_definition ||
            symbol == TA_GRAMMAR_class_static_block) {
            tinyparse_tree_cursor_storage direct = storage;
            if (ta_parent_is((tinyparse_tree_cursor *)&direct, &syntax, TA_GRAMMAR_class_body)) {
                class_element_end = tinyparse_tree_cursor_end_byte(cursor);
                bool block = symbol == TA_GRAMMAR_class_static_block;
                if (block || symbol == TA_GRAMMAR_field_definition) {
                    direct = storage;
                    tinyparse_tree_cursor *field = (tinyparse_tree_cursor *)&direct;
                    class_element_kind = block ? TA_FIELD_BLOCK : TA_FIELD_INSTANCE;
                    if (!block) {
                        if (!ta_goto_field(&syntax, field, TA_GRAMMAR_FIELD_property)) return false;
                        field_property = tinyparse_tree_cursor_start_byte(field);
                        direct = storage;
                        if (tinyparse_tree_cursor_goto_first_child(field)) do {
                            uint32_t begin = tinyparse_tree_cursor_start_byte(field), end = tinyparse_tree_cursor_end_byte(field);
                            if (begin >= field_property) break;
                            if (ta_equal((ta_bytes){text.data + begin, end - begin}, ta_text("static"))) class_element_kind = TA_FIELD_STATIC;
                        } while (tinyparse_tree_cursor_goto_next_sibling(field));
                    }
                    direct = storage;
                    if (ta_goto_field(&syntax, field, block ? TA_GRAMMAR_FIELD_body : TA_GRAMMAR_FIELD_value))
                        field_value = tinyparse_tree_cursor_start_byte(field);
                }
            }
        }
        uint32_t node_start = tinyparse_tree_cursor_start_byte(cursor);
        if (node_start < pattern.end && !ta_pattern_skips(&pattern, node_start) && ta_nested_scope(symbol)) {
            pattern.skip_start = node_start;
            pattern.skip_end = tinyparse_tree_cursor_end_byte(cursor);
        }
        uint8_t node = TA_FORM_NONE;
        if (symbol == TA_GRAMMAR_arrow_function) node = TA_FORM_ARROW;
        else if (symbol == TA_GRAMMAR_function_expression) node = TA_FORM_FUNCTION;
        else if (symbol == TA_GRAMMAR_function_declaration) node = TA_FORM_DECLARATION;
        /* A computed method name executes in the enclosing scope. Start its
         * closure at the parameter list, after any effects or nested arrows
         * in the property key. A method has no lexical self-name. */
        if (symbol == TA_GRAMMAR_arguments) {
            /* The grammar projects each argument as one direct child, even
             * when nested calls contain commas or a template substitution. */
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            uint32_t count = 0;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                ta_grammar_symbol kind = ta_symbol(&syntax, child);
                if (ta_trivia(kind) || kind == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
                    kind == TA_GRAMMAR_TOKEN_COMMA || kind == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS) continue;
                /* A spread argument supplies any number: the frame is the widest. */
                count = kind == TA_GRAMMAR_spread_element ? TA_SOURCE_PARAMETERS : count + 1;
            } while (tinyparse_tree_cursor_goto_next_sibling(child) && count < TA_SOURCE_PARAMETERS);
            if (count > compilation->supplied_arguments) compilation->supplied_arguments = count;
        }
        bool type_parameters = typescript && symbol == TA_GRAMMAR_type_parameters;
        if (type_parameters || symbol == TA_GRAMMAR_formal_parameters) {
            tinyparse_tree_cursor_storage parent = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                ta_grammar_symbol kind = ta_symbol(&syntax, owner);
                uint32_t owner_end = tinyparse_tree_cursor_end_byte(owner), owner_start = tinyparse_tree_cursor_start_byte(owner);
                if (type_parameters) {
                    type_start = tinyparse_tree_cursor_start_byte(cursor);
                    type_end = tinyparse_tree_cursor_end_byte(cursor);
                    type_fact = TA_TS_PARAMETERS;
                    scope_end = owner_end;
                }
                if (kind == TA_GRAMMAR_method_definition &&
                    (type_parameters || !ta_goto_field(&syntax, owner, TA_GRAMMAR_FIELD_type_parameters))) {
                    inferred_name = ta_inferred_name((ta_syntax_node){&syntax, storage}, output, true);
                    form = TA_FORM_METHOD;
                    function_start = owner_start;
                    function_end = owner_end;
                }
            }
        }
        if (symbol == TA_GRAMMAR_template_string) {
            if (template_depth == TA_MAX_LOCALS) {
                ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
                    "template nesting exceeds workspace", operation.index, tinyparse_tree_cursor_start_byte(cursor)});
                return false;
            }
            templates[template_depth].begin = tinyparse_tree_cursor_start_byte(cursor);
            templates[template_depth].end = tinyparse_tree_cursor_end_byte(cursor);
            templates[template_depth++].hole_end = 0;
        } else if (template_depth && symbol == TA_GRAMMAR_template_substitution) {
            templates[template_depth - 1].hole_begin = tinyparse_tree_cursor_start_byte(cursor);
            templates[template_depth - 1].hole_end = tinyparse_tree_cursor_end_byte(cursor);
        }
        /* An export statement's end bounds export default's expression. */
        if (symbol == TA_GRAMMAR_expression_statement || symbol == TA_GRAMMAR_throw_statement ||
            symbol == TA_GRAMMAR_lexical_declaration_noterm || symbol == TA_GRAMMAR_export_statement)
            statement_end = tinyparse_tree_cursor_end_byte(cursor);
        if (symbol == TA_GRAMMAR_switch_case || symbol == TA_GRAMMAR_switch_default) {
            statement_end = tinyparse_tree_cursor_end_byte(cursor);
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                uint32_t begin = tinyparse_tree_cursor_start_byte(child), end = tinyparse_tree_cursor_end_byte(child);
                if (end == begin + 1 && text.data[begin] == ':') { case_colon = begin; break; }
            } while (tinyparse_tree_cursor_goto_next_sibling(child));
        }
        /* A type annotation's colon carries the annotation's end, so a type
         * the hints do not read is skipped whole. */
        if (typescript && (symbol == TA_GRAMMAR_type_annotation || symbol == TA_GRAMMAR_return_type_annotation)) {
            type_start = tinyparse_tree_cursor_start_byte(cursor);
            type_end = tinyparse_tree_cursor_end_byte(cursor);
            type_fact = TA_TS_ANNOTATION;
        }
        if (typescript && (symbol == TA_GRAMMAR_type_parameter || (!trivia && symbol == TA_GRAMMAR_type_arguments))) {
            type_start = tinyparse_tree_cursor_start_byte(cursor);
            type_end = tinyparse_tree_cursor_end_byte(cursor);
            type_fact = symbol == TA_GRAMMAR_type_parameter ? TA_TS_PARAMETER : TA_TS_ARGUMENTS;
        }
        if (typescript && (symbol == TA_GRAMMAR_type_alias_declaration || symbol == TA_GRAMMAR_interface_declaration ||
            symbol == TA_GRAMMAR_object_type || symbol == TA_GRAMMAR_object_type_member)) {
            type_start = tinyparse_tree_cursor_start_byte(cursor);
            type_end = tinyparse_tree_cursor_end_byte(cursor);
            type_fact = symbol == TA_GRAMMAR_object_type ? TA_TS_OBJECT :
                symbol == TA_GRAMMAR_object_type_member ? TA_TS_OTHER_MEMBER : TA_TS_DECLARATION;
        } else if (typescript && symbol == TA_GRAMMAR_property_signature) {
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *field = (tinyparse_tree_cursor *)&direct;
            if (ta_goto_field(&syntax, field, TA_GRAMMAR_FIELD_name)) {
                type_start = tinyparse_tree_cursor_start_byte(field);
                type_end = tinyparse_tree_cursor_end_byte(cursor);
                type_fact = TA_TS_FIELD;
            }
        }
        /* Preserve parsed member spans even when initializer expressions
         * contain commas, methods or further object literals. */
        if (symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_object_member) {
            type_start = tinyparse_tree_cursor_start_byte(cursor);
            type_end = tinyparse_tree_cursor_end_byte(cursor);
            type_fact = symbol == TA_GRAMMAR_object ? TA_LITERAL_LAYOUT : TA_LITERAL_MEMBER;
        }
        bool declarator = symbol == TA_GRAMMAR_variable_declarator;
        if (declarator) declarator_end = tinyparse_tree_cursor_end_byte(cursor);
        if (declarator || (symbol == TA_GRAMMAR_binding_target && output->count &&
                           ta_equal(output->tokens[output->count - 1].text, ta_text("var")))) {
            tinyparse_tree_cursor_storage parent = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                ta_grammar_symbol parent_symbol = ta_symbol(&syntax, owner);
                if (declarator && (parent_symbol == TA_GRAMMAR_lexical_declaration ||
                                   parent_symbol == TA_GRAMMAR_lexical_declaration_noterm)) {
                    /* All declarators inherit the same let/const keyword,
                     * including those following a nested initializer. */
                    uint32_t start = tinyparse_tree_cursor_start_byte(owner);
                    lexical = text.data[start] == 'l' ? TA_LEXICAL_LET : TA_LEXICAL_CONST;
                }
                if (declarator ? (parent_symbol == TA_GRAMMAR_variable_declaration ||
                                  parent_symbol == TA_GRAMMAR_variable_declaration_noterm) :
                                 parent_symbol == TA_GRAMMAR_for_in_of) function_var = true;
            }
            if (tinyparse_tree_cursor_start_byte(cursor) >= pattern.end && (lexical || function_var))
                pattern = (ta_pattern_names){ta_pattern_end((ta_syntax_node){&syntax, storage}), 0, 0, lexical, function_var};
        }
        if (symbol == TA_GRAMMAR_try_statement) {
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                ta_grammar_symbol clause = ta_symbol(&syntax, child);
                if (clause == TA_GRAMMAR_catch_clause) try_clauses |= TA_HAS_CATCH;
                if (clause == TA_GRAMMAR_finally_clause) try_clauses |= TA_HAS_FINALLY;
            } while (tinyparse_tree_cursor_goto_next_sibling(child));
        }
        if (node) {
            inferred_name = node == TA_FORM_DECLARATION ? 0 : ta_inferred_name((ta_syntax_node){&syntax, storage}, output, false);
            form = node;
            function_start = tinyparse_tree_cursor_start_byte(cursor);
            function_end = tinyparse_tree_cursor_end_byte(cursor);
        }
        if (!trivia && !assertion && !overload && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
        uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
        if (!trivia && start < end) {
            ta_bytes bytes = {text.data + start, end - start};
            ta_token *token = ta_allocate(&compilation->arena, sizeof *token, _Alignof(ta_token));
            if (token == NULL) return false;
            *token = (ta_token){.text = bytes, .offset = start, .source_end = end,
                .kind = assertion ? TA_ASSERTION : overload ? TA_OVERLOAD : ta_name_terminal(symbol) ? TA_WORD : ta_token_kind(symbol, bytes),
                .escaped_identifier = ta_name_terminal(symbol) && ta_contains_escape(bytes), .property_name = ta_name_terminal(symbol) && symbol != TA_GRAMMAR_identifier,
                .identifier = symbol == TA_GRAMMAR_identifier,
                .class_end = class_end, .class_declaration = class_declaration,
                .statement_end = class_element_end ? class_element_end : statement_end, .case_colon = class_element_kind ? field_value : case_colon, .class_element_kind = class_element_kind, .field_property = field_property, .declarator_end = class_end ? class_body : declarator_end, .function_start = function_start, .function_end = function_end, .inferred_name = inferred_name, .form = form, .lexical = lexical, .function_var = function_var, .try_clauses = try_clauses};
            if (type_fact && start == type_start) {
                has_types = has_types || type_fact == TA_TS_DECLARATION || type_fact == TA_TS_PARAMETERS;
                if (type_fact == TA_TS_PARAMETERS) token->type_scope_end = scope_end;
                token->type_fact = type_fact;
                token->type_end = type_end;
                type_fact = TA_TS_NONE;
            }
            if (bytes.length == 1 && bytes.data[0] == ',') {
                tinyparse_tree_cursor_storage parent = storage;
                tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
                token->for_separator = ta_parent_is(owner, &syntax, TA_GRAMMAR_expression_sequence) &&
                                       ta_parent_is(owner, &syntax, TA_GRAMMAR_for_classic);
            }
            if (output->count && output->tokens[output->count - 1].class_declaration)
                token->lexical = TA_LEXICAL_LET;
            if (start < pattern.end && !ta_pattern_skips(&pattern, start) && token->identifier && ta_pattern_name((ta_syntax_node){&syntax, storage})) {
                token->lexical = pattern.lexical;
                token->function_var = pattern.function_var;
            }
            class_end = class_body = class_element_end = 0;
            class_declaration = false;
            class_element_kind = 0;
            field_value = field_property = 0;
            statement_end = declarator_end = case_colon = 0;
            try_clauses = 0;
            function_var = false;
            lexical = TA_LEXICAL_NONE;
            if (template_depth) {
                unsigned i = template_depth - 1;
                if (start == templates[i].begin) token->kind = TA_TEMPLATE_BEGIN;
                else if (end == templates[i].end) {
                    token->kind = TA_TEMPLATE_END;
                    --template_depth;
                } else if (!templates[i].hole_end) token->kind = TA_TEMPLATE_CHUNK;
                else if (start == templates[i].hole_begin) token->kind = TA_SUBSTITUTION_BEGIN;
                else if (end == templates[i].hole_end) {
                    token->kind = TA_SUBSTITUTION_END;
                    templates[i].hole_end = 0;
                }
            }
            form = TA_FORM_NONE;
            function_start = function_end = inferred_name = 0;
            ++output->count;
        }
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            if (depth == 0) return ta_decode_names(compilation, output) && (!has_types || ta_index_types(compilation, output));
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* Both syntax-only checks and lowering use the same generated C parser.
 * An expression gets a synthetic pair of parentheses. Check the actual
 * span of that node to rule out a closing delimiter supplied by the input. */
static bool ta_wrapped_expression(const ta_syntax *syntax, uint32_t length)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    do {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_parenthesized_expression)
            return tinyparse_tree_cursor_start_byte(cursor) == 0 && tinyparse_tree_cursor_end_byte(cursor) == length;
    } while (tinyparse_tree_cursor_goto_first_child(cursor));
    return false;
}

/* What to parse: a source, and whether it is one expression (parsed in parentheses). */
typedef struct { const ta_tinyscript_source *source; bool expression; } ta_parse_request;
/* Where a parse goes: the parser that holds the tree, and the diagnostic of a source that does not parse. */
typedef struct { tinyparse_parser **parser; ta_tinyscript_diagnostic *diagnostic; } ta_parse_output;

static ta_tinyscript_status ta_parse_source(ta_tinyscript_compiler *scanner, ta_parse_request request, ta_parse_output output)
{
    const ta_tinyscript_source *source = request.source;
    bool expression = request.expression;
    tinyparse_parser **out = output.parser;
    ta_tinyscript_diagnostic *diagnostic = output.diagnostic;
    bool typescript = ta_typescript_source(source);
    tinyparse_grammar *grammar = NULL;
    const ta_grammar_table *tables = typescript ? &ta_typescript_grammar : &ta_javascript_grammar;
    tinyparse_parser *parser = NULL;
    tinyparse_result status = typescript ? typescript_load(scanner->engine, &grammar) : javascript_load(scanner->engine, &grammar);
    if (status == TINYPARSE_OK) status = tinyparse_parser_new(scanner->engine, grammar, (tinyparse_string){0}, &parser);
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"(", 1});
    ta_lexical_view view = {.invalid = SIZE_MAX};
    if (source->text.length && status == TINYPARSE_OK) status = ta_push_source(parser, source->text, &view);
    if (view.invalid != SIZE_MAX) {
        *diagnostic = (ta_tinyscript_diagnostic){"invalid UTF-8 in source", 0, (uint32_t)view.invalid};
        tinyparse_parser_free(parser);
        return TA_TINYSCRIPT_INVALID;
    }
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"\n)", 2});
    if (status == TINYPARSE_OK) status = typescript ? typescript_run(parser) : javascript_run(parser);
    if (status == TINYPARSE_OK && !tinyparse_parser_diagnostic_count(parser) &&
        (!expression || ta_wrapped_expression(&(ta_syntax){tinyparse_parser_tree(parser), tables}, (uint32_t)source->text.length + 3))) {
        if (view.names) {
            uint32_t invalid = ta_invalid_name(&(ta_syntax){tinyparse_parser_tree(parser), tables}, source->text, expression);
            if (invalid != UINT32_MAX) {
                *diagnostic = (ta_tinyscript_diagnostic){"invalid identifier", 0, invalid};
                tinyparse_parser_free(parser);
                return TA_TINYSCRIPT_INVALID;
            }
        }
        *out = parser;
        return TA_TINYSCRIPT_OK;
    }
    const tinyparse_diagnostic *d = parser ? tinyparse_parser_diagnostic(parser, 0) : NULL;
    uint32_t offset = d && d->label_count ? d->labels[0].start_byte : 0;
    if (expression && offset) --offset;
    if (offset > source->text.length) offset = (uint32_t)source->text.length;
    bool limit = status == TINYPARSE_OUT_OF_MEMORY;
    bool syntax = status == TINYPARSE_OK || status == TINYPARSE_SYNTAX_ERROR;
    *diagnostic = (ta_tinyscript_diagnostic){limit ? "parser workspace exhausted" :
        syntax ? "unsupported token or invalid source" : "generated parser failed", 0, offset};
    if (parser) tinyparse_parser_free(parser);
    return limit ? TA_TINYSCRIPT_LIMIT : syntax ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_UNSUPPORTED;
}

tinyparse_parser *ta_tree_parse(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                const ta_grammar_table **grammar)
{
    tinyparse_parser *parser = NULL;
    ta_tinyscript_diagnostic diagnostic;
    if (ta_parse_source(scanner, (ta_parse_request){.source = source}, (ta_parse_output){&parser, &diagnostic}) != TA_TINYSCRIPT_OK) return NULL;
    *grammar = ta_typescript_source(source) ? &ta_typescript_grammar : &ta_javascript_grammar;
    return parser;
}

ta_tinyscript_status ta_tinyscript_check_syntax(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_syntax_request *request,
                                                ta_tinyscript_diagnostic *diagnostic)
{
    if (!compiler || !request || !diagnostic) return TA_TINYSCRIPT_INVALID;
    const ta_tinyscript_source *source = request->source;
    ta_tinyscript_syntax_goal goal = request->goal;
    if (!source || (source->name.length && !source->name.data) ||
        (source->text.length && !source->text.data) ||
        (goal != TA_TINYSCRIPT_PROGRAM_SYNTAX && goal != TA_TINYSCRIPT_EXPRESSION_SYNTAX)) return TA_TINYSCRIPT_INVALID;
    *diagnostic = (ta_tinyscript_diagnostic){0};
    bool expression = goal == TA_TINYSCRIPT_EXPRESSION_SYNTAX;
    if (source->text.length > UINT32_MAX - (expression ? 3u : 0u)) return TA_TINYSCRIPT_LIMIT;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_status status = ta_parse_source(compiler, (ta_parse_request){source, expression}, (ta_parse_output){&parser, diagnostic});
    if (parser) tinyparse_parser_free(parser);
    return status;
}

/* A field of a node and the bytes its child must span. */
typedef struct { ta_grammar_field field; uint32_t start, end; } ta_field_span;

/* Whether the node has a child under the field spanning exactly the bytes given. */
static bool ta_field_spans(ta_syntax_node node, const ta_field_span *span)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    return ta_goto_field(node.syntax, cursor, span->field) &&
        tinyparse_tree_cursor_start_byte(cursor) == span->start && tinyparse_tree_cursor_end_byte(cursor) == span->end;
}

/* Whether a function compiled at run time has its parameters and its body each where the wrapper put
 * them (ta_wrapped_function): the first function expression, in document order, is the wrapper's,
 * and neither part reached past its own delimiters, as parsing each alone would show
 * (CreateDynamicFunction, 20.2.1.1.1: new Function("", "}; {") is a SyntaxError). */
static bool ta_wrapped_parts(const ta_syntax *syntax, const ta_wrapped_function *wrapped)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_function_expression) break;
        if (tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    }
    return tinyparse_tree_cursor_start_byte(cursor) == wrapped->function_start &&
        ta_field_spans((ta_syntax_node){syntax, storage},
                       &(ta_field_span){TA_GRAMMAR_FIELD_parameters, wrapped->parameters_open, wrapped->parameters_close + 1}) &&
        ta_field_spans((ta_syntax_node){syntax, storage},
                       &(ta_field_span){TA_GRAMMAR_FIELD_body, wrapped->body_open, wrapped->body_close + 1});
}

bool ta_scan(ta_tinyscript_compiler *scanner, ta_scan_request request)
{
    ta_compilation *compilation = request.compilation;
    uint32_t index = request.source;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_diagnostic diagnostic;
    ta_tinyscript_status status = ta_parse_source(scanner, (ta_parse_request){.source = &compilation->sources[index]}, (ta_parse_output){&parser, &diagnostic});
    if (status == TA_TINYSCRIPT_OK && index == 0 && compilation->wrapped.body_close &&
        !ta_wrapped_parts(&(ta_syntax){tinyparse_parser_tree(parser), ta_typescript_source(&compilation->sources[index]) ?
                                       &ta_typescript_grammar : &ta_javascript_grammar}, &compilation->wrapped)) {
        tinyparse_parser_free(parser);
        status = TA_TINYSCRIPT_INVALID;
        diagnostic = (ta_tinyscript_diagnostic){"the parameters or the body of a function compiled at run time are not valid alone",
            0, compilation->wrapped.parameters_open};
    }
    if (status != TA_TINYSCRIPT_OK) {
        diagnostic.source = index;
        ta_fail(compilation, status, diagnostic);
        return false;
    }
    bool good = ta_scan_one((ta_scan_operation){compilation, request.output, index, parser});
    /* The resolve pass's tables, made while the tree is alive (lower-tree.c). */
    good = good && ta_tree_scan(&(ta_resolve_request){compilation, &(ta_syntax){tinyparse_parser_tree(parser),
        ta_typescript_source(&compilation->sources[index]) ? &ta_typescript_grammar : &ta_javascript_grammar}, index}, request.output);
#ifdef TA_RESOLVE_CHECK
    const ta_syntax syntax = {tinyparse_parser_tree(parser),
        ta_typescript_source(&compilation->sources[index]) ? &ta_typescript_grammar : &ta_javascript_grammar};
    good = good && ta_resolve_check(&(ta_resolve_request){compilation, &syntax, index}, request.output);
#endif
    tinyparse_parser_free(parser);
    return good;
}

ta_tinyscript_compiler *ta_scanner_open(ta_arena *arena, size_t grant_size)
{
    ta_tinyscript_compiler *scanner = ta_allocate(arena, sizeof *scanner, _Alignof(ta_tinyscript_compiler));
    if (scanner == NULL) return NULL;
    size_t available = arena->capacity - arena->used;
    if (grant_size > available) grant_size = available >= 16 ? available - 16 : 0;
    void *grant = ta_allocate(arena, grant_size, 16);
    if (grant == NULL) return NULL;
    *scanner = (ta_tinyscript_compiler){ .engine = tinyparse_open((tinyparse_configuration){
        .memory = { .base = grant, .size = grant_size },
    }) };
    if (scanner->engine == NULL) return NULL;
    return scanner;
}


ta_tinyscript_status ta_tinyscript_compiler_init(ta_tinyscript_buffer workspace,
                                                ta_tinyscript_compiler **compiler)
{
    if (workspace.data == NULL || compiler == NULL) return TA_TINYSCRIPT_INVALID;
    ta_arena arena = {workspace.data, workspace.capacity, 0, NULL};
    *compiler = ta_scanner_open(&arena, workspace.capacity);
    return *compiler == NULL ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_parse_tree(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                   ta_parsed_tree *tree)
{
    tree->grammar = ta_typescript_source(source) ? &ta_typescript_grammar : &ta_javascript_grammar;
    tree->parser = NULL;
    return ta_parse_source(scanner, (ta_parse_request){.source = source}, (ta_parse_output){&tree->parser, &tree->diagnostic});
}
