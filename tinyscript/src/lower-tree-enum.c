/* TypeScript enums (d-typescript-enums): what tsc emits for them, and nothing more.
 *
 * The scan, after a source's resolve pass, lists each enum declaration and its members in document
 * order and works out each member's value when it is a constant: an initializer that is a constant
 * enum expression, or the previous numeric member plus one (the first member 0). An enum
 * declaration then lowers to the object tsc's emit builds: a new object for the first declaration
 * of an enum in its scope, the same object for each declaration merged with it, each member set on
 * it by name, and a numeric member's value mapped back to its name (E[E.A] === "A"); the name is
 * bound to the object as tsc's var (a let inside a block). A const enum and a declare enum bind
 * nothing; a const enum's member reads are its constants, a declare enum's are read as tsc emits them.
 * A member whose initializer is not a constant runs it when the declaration does, the enum's
 * members it names read from the object (E.Name), its value mapped back to its name too. A
 * declaration tsc refuses (a member name that is not an identifier or a string, a member it cannot
 * number) is an early error of the source. */
#include "lower-tree.h"
#include "number.h"

enum { TA_ENUM_INITIAL_FRAMES = 64 };

/* A value an initializer gives: a number, a string literal as written, or not a constant. */
typedef struct {
    uint8_t kind; /* ta_enum_value */
    double number;
    ta_literal text;
} ta_enum_result;

typedef struct {
    const ta_resolve_request *request;
    const ta_resolved_source *resolved;
    ta_bytes text;
    ta_tree_enums *table;
    uint32_t current; /* The declaration being scanned. */
    bool exhausted;   /* The compilation workspace ran out while evaluating an initializer. */
} ta_enum_scan;

static ta_grammar_symbol ta_enum_symbol(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node)
{
    return ta_symbol(scan->request->syntax, (const tinyparse_tree_cursor *)node);
}

static ta_bytes ta_enum_text(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node)
{
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)node);
    return (ta_bytes){scan->text.data + start, end - start};
}

static bool ta_enum_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment;
}

/* The first child that is not trivia; false when there is none. */
static bool ta_enum_first(const ta_enum_scan *scan, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_enum_trivia(ta_enum_symbol(scan, node)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    return true;
}

static bool ta_enum_next(const ta_enum_scan *scan, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    do if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    while (ta_enum_trivia(ta_enum_symbol(scan, node)));
    return true;
}

/* Whether a member's name, a word or a string literal without escapes, is text. */
static bool ta_enum_name_is(ta_literal name, ta_bytes text)
{
    if (name.kind == TA_WORD) return ta_equal(name.text, text);
    if (name.kind == TA_TEMPLATE_CHUNK) {
        for (size_t i = 0; i < name.text.length; ++i) if (name.text.data[i] == '\\') return false;
        return ta_equal(name.text, text);
    }
    if (name.text.length < 2) return false;
    ta_bytes inner = {name.text.data + 1, name.text.length - 2};
    for (size_t i = 0; i < inner.length; ++i) if (inner.data[i] == '\\') return false;
    return ta_equal(inner, text);
}

/* A string literal's text without its quotes, when it has no escape; empty otherwise. */
static ta_bytes ta_enum_plain_string(ta_bytes literal)
{
    if (literal.length < 2) return (ta_bytes){0};
    ta_bytes inner = {literal.data + 1, literal.length - 2};
    for (size_t i = 0; i < inner.length; ++i) if (inner.data[i] == '\\') return (ta_bytes){0};
    return inner;
}

/* The innermost scope of the resolve pass around the byte. */
static uint32_t ta_enum_scope(const ta_resolved_source *resolved, uint32_t start)
{
    uint32_t found = 0;
    for (uint32_t scope = 0; scope < resolved->scope_count; ++scope)
        if (resolved->scopes[scope].start <= start && start < resolved->scopes[scope].end) found = scope;
    return found;
}

static bool ta_enum_encloses(const ta_resolved_source *resolved, uint32_t scope, uint32_t start)
{
    return resolved->scopes[scope].start <= start && start < resolved->scopes[scope].end;
}

/* The member of the enum (all its merged declarations) named text, declared before the member
 * being scanned; NULL when there is none. */
static const ta_tree_enum_member *ta_enum_member_named(const ta_enum_scan *scan, uint32_t group, ta_bytes text)
{
    const ta_tree_enums *table = scan->table;
    const ta_tree_enum_member *found = NULL;
    for (uint32_t index = 0; index <= scan->current && index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        if (declaration->merged != group) continue;
        for (uint32_t m = declaration->first; m < declaration->first + declaration->count && m < table->member_count; ++m)
            if (ta_enum_name_is(table->members[m].name, text)) found = &table->members[m];
    }
    return found;
}

/* The enum a name refers to at start: the latest declared before it in a scope around it, a
 * regular one when the resolve pass binds the name to an enum's binding, a const or declare one
 * when it binds it to nothing. Its group (the first declaration's index), or UINT32_MAX. */
static uint32_t ta_enum_named(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *name)
{
    const ta_resolved_source *resolved = scan->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)name);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    uint32_t binding = reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
    if (binding != TA_RESOLVE_NONE && !resolved->bindings[binding].enumeration) return UINT32_MAX;
    ta_bytes text = ta_enum_text(scan, name);
    uint32_t found = UINT32_MAX;
    for (uint32_t index = 0; index < scan->table->count && scan->table->enums[index].start < start; ++index) {
        const ta_tree_enum *declaration = &scan->table->enums[index];
        bool bound = !declaration->constant && !declaration->ambient;
        /* A declare enum that is not const has no known values (tsc reads them at run time). */
        if (declaration->ambient && !declaration->constant) continue;
        if (bound != (binding != TA_RESOLVE_NONE) || !ta_equal(declaration->name, text) ||
            !ta_enum_encloses(resolved, declaration->scope, start)) continue;
        found = declaration->merged;
    }
    return found;
}

/* ToInt32 (7.1.6) of a number. */
static int32_t ta_enum_int32(double value)
{
    if (value != value || value - value != 0) return 0;
    double rest = ta_number_remainder(value, 4294967296.0);
    int64_t whole = (int64_t)rest;
    if (whole < 0) whole += 4294967296LL;
    if (whole >= 2147483648LL) whole -= 4294967296LL;
    return (int32_t)whole;
}

/* A binary operator on two numbers: left operator right. */
typedef struct { ta_bytes operator; double left, right; } ta_enum_operation;

/* The operation's number in *out; false for an operator that is not a constant one. */
static bool ta_enum_operate(ta_enum_operation operation, double *out)
{
    ta_bytes operator = operation.operator;
    double left = operation.left, right = operation.right;
    int32_t a = ta_enum_int32(left), b = ta_enum_int32(right);
    uint32_t shift = (uint32_t)b & 31u;
    if (ta_equal(operator, ta_text("+"))) *out = left + right;
    else if (ta_equal(operator, ta_text("-"))) *out = left - right;
    else if (ta_equal(operator, ta_text("*"))) *out = left * right;
    else if (ta_equal(operator, ta_text("/"))) *out = left / right;
    else if (ta_equal(operator, ta_text("%"))) *out = ta_number_remainder(left, right);
    else if (ta_equal(operator, ta_text("**"))) *out = ta_number_power(left, right);
    else if (ta_equal(operator, ta_text("<<"))) *out = (double)(int32_t)((uint32_t)a << shift);
    else if (ta_equal(operator, ta_text(">>"))) *out = (double)(a >> shift);
    else if (ta_equal(operator, ta_text(">>>"))) *out = (double)((uint32_t)a >> shift);
    else if (ta_equal(operator, ta_text("&"))) *out = (double)(a & b);
    else if (ta_equal(operator, ta_text("|"))) *out = (double)(a | b);
    else if (ta_equal(operator, ta_text("^"))) *out = (double)(a ^ b);
    else return false;
    return true;
}

/* A member read: Enum.Name or Enum["Name"], of this enum or another, declared before. */
static void ta_enum_member_read(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node, ta_enum_result *out)
{
    *out = (ta_enum_result){.kind = TA_ENUM_RUNTIME};
    tinyparse_tree_cursor_storage head = *node, tail = *node;
    if (!ta_enum_first(scan, &head) || ta_enum_symbol(scan, &head) != TA_GRAMMAR_identifier) return;
    tail = head;
    if (!ta_enum_next(scan, &tail) || ta_enum_symbol(scan, &tail) != TA_GRAMMAR_call_tail) return;
    tinyparse_tree_cursor_storage after = tail;
    if (ta_enum_next(scan, &after)) return; /* A longer chain. */
    tinyparse_tree_cursor_storage part = tail;
    if (!ta_enum_first(scan, &part)) return;
    ta_bytes key = {0};
    if (ta_enum_symbol(scan, &part) == TA_GRAMMAR_TOKEN_DOT) {
        if (!ta_enum_next(scan, &part) || ta_enum_symbol(scan, &part) != TA_GRAMMAR_identifier_name) return;
        key = ta_enum_text(scan, &part);
    } else if (ta_enum_symbol(scan, &part) == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
        if (!ta_enum_next(scan, &part) || ta_enum_symbol(scan, &part) != TA_GRAMMAR_string) return;
        key = ta_enum_plain_string(ta_enum_text(scan, &part));
        if (key.length == 0) return;
    } else return;
    uint32_t group = ta_enum_named(scan, &head);
    /* The enum's own name inside its initializers is its object (tsc's parameter of that name). */
    const ta_tree_enum *current = &scan->table->enums[scan->current];
    if (group == UINT32_MAX && ta_equal(ta_enum_text(scan, &head), current->name)) group = current->merged;
    if (group == UINT32_MAX) return;
    const ta_tree_enum_member *member = ta_enum_member_named(scan, group, key);
    if (member != NULL) *out = (ta_enum_result){member->kind, member->number, member->text};
}

typedef enum { TA_ENUM_FRAME_UNARY = 1, TA_ENUM_FRAME_CHAIN = 2 } ta_enum_frame_kind;

typedef struct {
    uint8_t kind;
    bool has_left;
    ta_grammar_symbol unary_op;
    tinyparse_tree_cursor_storage cursor;
    ta_bytes operator;
    ta_enum_result acc;
} ta_enum_frame;

typedef struct {
    ta_arena *arena;
    ta_enum_frame *frames;
    uint32_t depth;
    uint32_t capacity;
} ta_enum_stack;

static bool ta_enum_push_frame(ta_enum_stack *stack, ta_enum_frame frame)
{
    if (stack->depth == stack->capacity) {
        uint32_t next = stack->capacity ? stack->capacity * 2u : TA_ENUM_INITIAL_FRAMES;
        if (next < stack->capacity || (size_t)next > SIZE_MAX / sizeof *stack->frames) return false;
        ta_enum_frame *grown = ta_allocate(stack->arena, (size_t)next * sizeof *grown, _Alignof(ta_enum_frame));
        if (grown == NULL) return false;
        if (stack->depth) ta_copy(grown, stack->frames, (size_t)stack->depth * sizeof *grown);
        stack->frames = grown;
        stack->capacity = next;
    }
    stack->frames[stack->depth++] = frame;
    return true;
}

static bool ta_enum_is_chain(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_bitwise_or_expression || symbol == TA_GRAMMAR_bitwise_xor_expression ||
           symbol == TA_GRAMMAR_bitwise_and_expression || symbol == TA_GRAMMAR_shift_expression ||
           symbol == TA_GRAMMAR_additive_expression || symbol == TA_GRAMMAR_multiplicative_expression ||
           symbol == TA_GRAMMAR_exponent_expression;
}

/* The value of an initializer's node: a constant, or TA_ENUM_RUNTIME. Evaluated iteratively with an
 * arena-backed stack (no fixed nesting limit); false only when the compilation workspace runs out. */
static bool ta_enum_evaluate(ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node, ta_enum_result *out)
{
    ta_arena *arena = &scan->request->compilation->arena;
    size_t mark = arena->used;
    ta_enum_stack stack = {.arena = arena};
    tinyparse_tree_cursor_storage current = *node;
    *out = (ta_enum_result){.kind = TA_ENUM_RUNTIME};
    for (;;) {
        ta_enum_result value = {.kind = TA_ENUM_RUNTIME};
        for (;;) {
            ta_grammar_symbol symbol = ta_enum_symbol(scan, &current);
            if (symbol == TA_GRAMMAR_parenthesized_expression) {
                tinyparse_tree_cursor_storage child = current;
                if (ta_enum_first(scan, &child) && ta_enum_next(scan, &child)) {
                    tinyparse_tree_cursor_storage close = child;
                    if (ta_enum_next(scan, &close) && ta_enum_symbol(scan, &close) == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS) {
                        current = child;
                        continue;
                    }
                }
                break;
            }
            if (symbol == TA_GRAMMAR_prefixed_unary_expression) {
                tinyparse_tree_cursor_storage child = current, operand;
                if (ta_enum_first(scan, &child) && (operand = child, ta_enum_next(scan, &operand))) {
                    if (!ta_enum_push_frame(&stack, (ta_enum_frame){.kind = TA_ENUM_FRAME_UNARY,
                        .unary_op = ta_enum_symbol(scan, &child)})) {
                        arena->used = mark;
                        scan->exhausted = true;
                        return false;
                    }
                    current = operand;
                    continue;
                }
                break;
            }
            if (ta_enum_is_chain(symbol)) {
                tinyparse_tree_cursor_storage child = current;
                if (ta_enum_first(scan, &child)) {
                    if (!ta_enum_push_frame(&stack, (ta_enum_frame){.kind = TA_ENUM_FRAME_CHAIN, .cursor = child})) {
                        arena->used = mark;
                        scan->exhausted = true;
                        return false;
                    }
                    current = child;
                    continue;
                }
                break;
            }
            if (symbol == TA_GRAMMAR_number) {
                ta_bytes text = ta_enum_text(scan, &current);
                double number;
                bool bigint = text.length && text.data[text.length - 1] == 'n';
                if (!bigint && ta_parse_number(text, TA_NUMBER_SOURCE, &number))
                    value = (ta_enum_result){.kind = TA_ENUM_NUMBER, .number = number};
            } else if (symbol == TA_GRAMMAR_string) {
                value = (ta_enum_result){.kind = TA_ENUM_STRING, .text = {ta_enum_text(scan, &current), TA_LITERAL_STRING}};
            } else if (symbol == TA_GRAMMAR_identifier) {
                const ta_tree_enum *declaration = &scan->table->enums[scan->current];
                const ta_tree_enum_member *member = ta_enum_member_named(scan, declaration->merged, ta_enum_text(scan, &current));
                if (member != NULL) value = (ta_enum_result){member->kind, member->number, member->text};
            } else if (symbol == TA_GRAMMAR_member_or_call) {
                ta_enum_member_read(scan, &current, &value);
            }
            break;
        }
        bool descend = false;
        while (stack.depth > 0) {
            ta_enum_frame *frame = &stack.frames[stack.depth - 1];
            if (frame->kind == TA_ENUM_FRAME_UNARY) {
                if (value.kind == TA_ENUM_NUMBER) {
                    if (frame->unary_op == TA_GRAMMAR_unary_minus) value.number = -value.number;
                    else if (frame->unary_op == TA_GRAMMAR_TOKEN_TILDE) value.number = (double)~ta_enum_int32(value.number);
                    else if (frame->unary_op != TA_GRAMMAR_unary_plus) value.kind = TA_ENUM_RUNTIME;
                } else value.kind = TA_ENUM_RUNTIME;
                --stack.depth;
                continue;
            }
            if (!frame->has_left) {
                frame->acc = value;
                frame->has_left = true;
            } else if (frame->acc.kind == TA_ENUM_RUNTIME || value.kind == TA_ENUM_RUNTIME ||
                       frame->acc.kind != TA_ENUM_NUMBER || value.kind != TA_ENUM_NUMBER ||
                       !ta_enum_operate((ta_enum_operation){frame->operator, frame->acc.number, value.number}, &frame->acc.number)) {
                frame->acc.kind = TA_ENUM_RUNTIME;
            }
            if (ta_enum_next(scan, &frame->cursor)) {
                frame->operator = ta_enum_text(scan, &frame->cursor);
                if (ta_enum_next(scan, &frame->cursor)) {
                    current = frame->cursor;
                    descend = true;
                    break;
                }
            }
            value = frame->acc;
            --stack.depth;
        }
        if (descend) continue;
        *out = value;
        arena->used = mark;
        return true;
    }
}

/* A member's name: an identifier, a string, or a computed name that is a string or a template
 * without substitutions. NULL, or tsc's error for any other name. */
static const char *ta_enum_member_name(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *member, ta_literal *name)
{
    tinyparse_tree_cursor_storage key = *member;
    if (!ta_goto_field(scan->request->syntax, (tinyparse_tree_cursor *)&key, TA_GRAMMAR_FIELD_name) || !ta_enum_first(scan, &key))
        return "an enum member must have a name";
    ta_grammar_symbol symbol = ta_enum_symbol(scan, &key);
    if (symbol == TA_GRAMMAR_identifier_name || symbol == TA_GRAMMAR_identifier) {
        *name = (ta_literal){ta_enum_text(scan, &key), TA_WORD};
        return NULL;
    }
    bool computed = symbol == TA_GRAMMAR_computed_property_name;
    if (computed) {
        tinyparse_tree_cursor_storage inner = key;
        if (!ta_goto_field(scan->request->syntax, (tinyparse_tree_cursor *)&inner, TA_GRAMMAR_FIELD_expression))
            return "computed property names are not allowed in enums";
        key = inner;
        symbol = ta_enum_symbol(scan, &key);
    }
    if (symbol == TA_GRAMMAR_string) {
        *name = (ta_literal){ta_enum_text(scan, &key), TA_LITERAL_STRING};
        return NULL;
    }
    if (symbol == TA_GRAMMAR_number) return "an enum member cannot have a numeric name";
    if (computed && symbol == TA_GRAMMAR_template_string) {
        /* `name`: its text between the backticks, without a substitution. */
        tinyparse_tree_cursor_storage part = key;
        for (bool more = ta_enum_first(scan, &part); more; more = ta_enum_next(scan, &part))
            if (ta_enum_symbol(scan, &part) == TA_GRAMMAR_template_substitution) return "computed property names are not allowed in enums";
        ta_bytes text = ta_enum_text(scan, &key);
        if (text.length < 2) return "computed property names are not allowed in enums";
        *name = (ta_literal){{text.data + 1, text.length - 2}, TA_TEMPLATE_CHUNK};
        return NULL;
    }
    return computed ? "computed property names are not allowed in enums" : "an enum member must have a name";
}

static void ta_enum_refuse(ta_tree_enum *declaration, const char *reason, uint32_t at)
{
    if (declaration->refused != NULL) return;
    declaration->refused = reason;
    declaration->refused_at = at;
}

/* One member: its name and value, appended to the table. */
static bool ta_enum_member(ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_enums *table = scan->table;
    ta_tree_enum *declaration = &table->enums[scan->current];
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    ta_tree_enum_member member = {.start = start, .kind = TA_ENUM_RUNTIME};
    const char *invalid = ta_enum_member_name(scan, node, &member.name);
    if (invalid != NULL) {
        ta_enum_refuse(declaration, invalid, start);
        member.name = (ta_literal){{0}, TA_WORD};
    }
    tinyparse_tree_cursor_storage value = *node;
    if (ta_goto_field(scan->request->syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_value)) {
        while (ta_enum_trivia(ta_enum_symbol(scan, &value)))
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&value)) break;
        ta_enum_result result;
        if (!ta_enum_evaluate(scan, &value, &result)) return false;
        member.kind = result.kind;
        member.number = result.number;
        member.text = result.text;
    } else if (declaration->count == 0) {
        /* The first member: 0, unless an earlier declaration of the enum has members (tsc refuses
         * a later declaration whose first member has no initializer). */
        member.kind = TA_ENUM_NUMBER;
        if (declaration->merged != scan->current)
            ta_enum_refuse(declaration, "In an enum with multiple declarations, only one declaration can omit an initializer for its first member", start);
    } else {
        const ta_tree_enum_member *previous = &table->members[table->member_count - 1];
        if (previous->kind == TA_ENUM_NUMBER) member = (ta_tree_enum_member){start, member.name, {{0}, 0}, previous->number + 1, TA_ENUM_NUMBER};
        else ta_enum_refuse(declaration, "Enum member must have initializer: the member before it is not a constant number", start);
    }
    table->members[table->member_count++] = member;
    ++declaration->count;
    return true;
}

/* One declaration: its name, flags and scope, the declaration it merges into, then its members. */
static bool ta_enum_declaration(ta_enum_scan *scan, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_enums *table = scan->table;
    const tinyparse_tree_cursor *at = (const tinyparse_tree_cursor *)node;
    uint32_t index = table->count++;
    ta_tree_enum *declaration = &table->enums[index];
    *declaration = (ta_tree_enum){.start = tinyparse_tree_cursor_start_byte(at), .end = tinyparse_tree_cursor_end_byte(at),
        .first = table->member_count, .merged = index};
    tinyparse_tree_cursor_storage part = *node;
    if (ta_enum_first(scan, &part) && ta_enum_symbol(scan, &part) == TA_GRAMMAR_kw_const) declaration->constant = true;
    tinyparse_tree_cursor_storage parent = *node;
    if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) &&
        ta_enum_symbol(scan, &parent) == TA_GRAMMAR_ambient_declaration) declaration->ambient = true;
    tinyparse_tree_cursor_storage name = *node;
    if (!ta_goto_field(scan->request->syntax, (tinyparse_tree_cursor *)&name, TA_GRAMMAR_FIELD_name)) return false;
    declaration->name = ta_enum_text(scan, &name);
    declaration->name_start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&name);
    declaration->scope = ta_enum_scope(scan->resolved, declaration->start);
    for (uint32_t other = 0; other < index; ++other) {
        const ta_tree_enum *earlier = &table->enums[other];
        if (earlier->scope == declaration->scope && ta_equal(earlier->name, declaration->name) &&
            earlier->constant == declaration->constant && earlier->ambient == declaration->ambient) {
            declaration->merged = earlier->merged;
            break;
        }
    }
    scan->current = index;
    tinyparse_tree_cursor_storage body = *node;
    if (!ta_goto_field(scan->request->syntax, (tinyparse_tree_cursor *)&body, TA_GRAMMAR_FIELD_body)) return false;
    tinyparse_tree_cursor_storage member = body;
    for (bool more = ta_enum_first(scan, &member); more; more = ta_enum_next(scan, &member))
        if (ta_enum_symbol(scan, &member) == TA_GRAMMAR_enum_member && !ta_enum_member(scan, &member)) return false;
    return true;
}

/* Every node of the tree in document order, an enclosing node first: count (scan NULL) or scan. */
typedef struct { uint32_t declarations, members; } ta_enum_counts;

static bool ta_enum_walk(ta_enum_scan *scan, ta_enum_counts *counts)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    tinyparse_tree_cursor_init(&storage, scan->request->syntax->tree);
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(scan->request->syntax, cursor);
        if (symbol == TA_GRAMMAR_enum_declaration) {
            if (counts) ++counts->declarations;
            else if (!ta_enum_declaration(scan, &storage)) return false;
        } else if (symbol == TA_GRAMMAR_enum_member && counts) ++counts->members;
        if (tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return true;
    }
}

/* Whether the reference at the cursor (an identifier) only reads a member of what it names: it is
 * the head of a chain whose first link is .name or [key], the link after it is not a call, and a
 * chain of that one link is not written (assigned, updated, deleted, a pattern's or a for head's
 * target). Anything else lets the enum's object escape or change. */
static bool ta_enum_member_use(const ta_enum_scan *scan, const tinyparse_tree_cursor_storage *identifier)
{
    const ta_syntax *syntax = scan->request->syntax;
    if (ta_field(syntax, (const tinyparse_tree_cursor *)identifier) != TA_GRAMMAR_FIELD_head) return false;
    tinyparse_tree_cursor_storage chain = *identifier;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain) || ta_enum_symbol(scan, &chain) != TA_GRAMMAR_member_or_call)
        return false;
    tinyparse_tree_cursor_storage link = *identifier, first;
    if (!ta_enum_next(scan, &link) || ta_enum_symbol(scan, &link) != TA_GRAMMAR_call_tail) return false;
    first = link;
    if (!ta_enum_first(scan, &first)) return false;
    ta_grammar_symbol opening = ta_enum_symbol(scan, &first);
    if (opening != TA_GRAMMAR_TOKEN_DOT && opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET) return false;
    tinyparse_tree_cursor_storage second = link;
    if (ta_enum_next(scan, &second)) {
        tinyparse_tree_cursor_storage part = second;
        for (bool more = ta_enum_first(scan, &part); more; more = ta_enum_next(scan, &part)) {
            ta_grammar_symbol symbol = ta_enum_symbol(scan, &part);
            if (symbol == TA_GRAMMAR_arguments || symbol == TA_GRAMMAR_template_string) return false;
        }
        return true;
    }
    tinyparse_tree_cursor_storage parent = chain;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent)) return true;
    ta_grammar_symbol owner = ta_enum_symbol(scan, &parent);
    if (owner == TA_GRAMMAR_update_expression || owner == TA_GRAMMAR_for_in_of || owner == TA_GRAMMAR_array_element ||
        owner == TA_GRAMMAR_object_member || owner == TA_GRAMMAR_pair || owner == TA_GRAMMAR_spread_element ||
        owner == TA_GRAMMAR_parenthesized_expression || owner == TA_GRAMMAR_array || owner == TA_GRAMMAR_object)
        return false;
    if (owner == TA_GRAMMAR_assignment_expression && ta_field(syntax, (const tinyparse_tree_cursor *)&chain) == TA_GRAMMAR_FIELD_left)
        return false;
    if (owner == TA_GRAMMAR_prefixed_unary_expression) {
        tinyparse_tree_cursor_storage operator = parent;
        if (ta_enum_first(scan, &operator) && ta_enum_symbol(scan, &operator) == TA_GRAMMAR_kw_delete) return false;
    }
    return true;
}

/* Each regular enum's binding, whether it is exported, and whether every reference to it in the
 * source is a member read (ta_enum_member_use). */
static void ta_enum_stability(ta_enum_scan *scan)
{
    ta_tree_enums *table = scan->table;
    const ta_resolved_source *resolved = scan->resolved;
    for (uint32_t index = 0; index < table->count; ++index) {
        ta_tree_enum *declaration = &table->enums[index];
        if (index == declaration->merged) {
            uint32_t binding = ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings},
                                               declaration->name_start);
            declaration->binding = binding != TA_RESOLVE_NONE && resolved->bindings[binding].start == declaration->name_start &&
                resolved->bindings[binding].enumeration ? binding : TA_RESOLVE_NONE;
            declaration->stable = !declaration->constant && !declaration->ambient && declaration->binding != TA_RESOLVE_NONE;
        }
    }
    /* The declarations' export: an export statement around one. */
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    tinyparse_tree_cursor_init(&storage, scan->request->syntax->tree);
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(scan->request->syntax, cursor);
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
        if (symbol == TA_GRAMMAR_enum_declaration) {
            tinyparse_tree_cursor_storage parent = storage;
            for (uint32_t index = 0; index < table->count; ++index)
                if (table->enums[index].start == start && tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) &&
                    ta_enum_symbol(scan, &parent) == TA_GRAMMAR_export_statement) {
                    table->enums[table->enums[index].merged].exported = true;
                }
        } else if (symbol == TA_GRAMMAR_identifier) {
            uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                                    sizeof *resolved->references}, start);
            uint32_t binding = reference == TA_RESOLVE_NONE || resolved->references[reference].start != start ?
                TA_RESOLVE_NONE : resolved->references[reference].binding;
            if (binding != TA_RESOLVE_NONE && table->escaping != NULL && resolved->bindings[binding].kind == TA_BIND_IMPORT &&
                !ta_enum_member_use(scan, &storage)) table->escaping[binding] = 1;
            if (binding != TA_RESOLVE_NONE && resolved->bindings[binding].enumeration) {
                bool declaring = false;
                for (uint32_t index = 0; index < table->count; ++index) declaring = declaring || table->enums[index].name_start == start;
                for (uint32_t index = 0; !declaring && index < table->count; ++index)
                    if (table->enums[index].merged == index && table->enums[index].binding == binding && !ta_enum_member_use(scan, &storage))
                        table->enums[index].stable = false;
            }
        }
        if (tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return;
    }
}

bool ta_tree_enum_scan(const ta_resolve_request *request, struct ta_tree_facts *facts)
{
    ta_compilation *compilation = request->compilation;
    facts->enums = (ta_tree_enums){0};
    ta_enum_scan scan = {.request = request, .resolved = &facts->resolved, .text = compilation->sources[request->source].text,
        .table = &facts->enums};
    ta_enum_counts counts = {0};
    /* The resolve walk saw every symbol but an ambient declaration's contents: without an enum or an
     * ambient declaration there, the source declares no enum. */
    const uint64_t *seen = facts->resolved.symbols;
    bool may_declare = (seen[TA_GRAMMAR_enum_declaration / 64] >> (TA_GRAMMAR_enum_declaration % 64) & 1) ||
        (seen[TA_GRAMMAR_ambient_declaration / 64] >> (TA_GRAMMAR_ambient_declaration % 64) & 1);
    if (may_declare && !ta_enum_walk(&scan, &counts)) return false;
    bool imports = false;
    for (uint32_t binding = 0; binding < facts->resolved.binding_count; ++binding)
        imports = imports || facts->resolved.bindings[binding].kind == TA_BIND_IMPORT;
    if (imports) {
        facts->enums.escaping = ta_allocate(&compilation->arena, (size_t)facts->resolved.binding_count + 1, 1);
        if (facts->enums.escaping == NULL) {
            ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"enum tables exceed workspace", request->source, 0, {0}});
            return false;
        }
        for (uint32_t binding = 0; binding < facts->resolved.binding_count; ++binding) facts->enums.escaping[binding] = 0;
    }
    if (counts.declarations == 0) {
        if (imports) ta_enum_stability(&scan);
        return true;
    }
    facts->enums.enums = ta_allocate(&compilation->arena, (size_t)counts.declarations * sizeof *facts->enums.enums, 8);
    facts->enums.members = ta_allocate(&compilation->arena, (size_t)counts.members * sizeof *facts->enums.members + 1, 8);
    if (facts->enums.enums == NULL || facts->enums.members == NULL) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"enum tables exceed workspace", request->source, 0, {0}});
        return false;
    }
    if (ta_enum_walk(&scan, NULL)) {
        /* tsc's errors in a declaration (a numeric or computed member name, a member it cannot number)
         * are early errors of the source. */
        for (uint32_t index = 0; index < facts->enums.count; ++index) {
            const ta_tree_enum *declaration = &facts->enums.enums[index];
            if (declaration->refused == NULL) continue;
            ta_fail(compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){declaration->refused, request->source, declaration->refused_at, {0}});
            return false;
        }
        ta_enum_stability(&scan);
        return true;
    }
    if (scan.exhausted) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"enum evaluation exceeds workspace", request->source, 0, {0}});
        return false;
    }
    ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){"internal lowering error: malformed enum declaration", request->source, 0, {0}});
    return false;
}

/* ---- Lowering. */

/* The enum declaration at start in the lowering's source, or NULL. */
static const ta_tree_enum *ta_tree_enum_at(const ta_tree_lowering *lowering, uint32_t start)
{
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    for (uint32_t index = 0; index < table->count; ++index)
        if (table->enums[index].start == start) return &table->enums[index];
    return NULL;
}

/* An interned string's constant, boxed. */
static uint32_t ta_tree_enum_string(ta_tree_lowering *lowering, ta_literal literal)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = literal}, &offset)) return 0;
    ta_ir *ir = &lowering->ir;
    return ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}), 0);
}

/* object[key] = value, its result dropped. */
typedef struct { uint32_t object, key, value; } ta_tree_enum_write;

static uint32_t ta_tree_enum_set(ta_tree_lowering *lowering, ta_tree_enum_write write)
{
    ta_ir *ir = &lowering->ir;
    if (write.key == 0 || write.value == 0) return 0;
    uint32_t object = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = write.object, .type = TA_DYNAMIC});
    return ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .arguments = {(uint32_t[]){object, write.key, write.value}, 3}})});
}

/* A member whose initializer is not a constant: the initializer, lowered with the enum's members in
 * scope (ta_tree_enum_member_read), its value boxed; 0 refuses. */
typedef struct {
    const tinyparse_tree_cursor_storage *member;
    uint32_t object, group, index; /* index: the member's, in the table's members. */
} ta_tree_enum_initializer;

static uint32_t ta_tree_enum_runtime(ta_tree_lowering *lowering, const ta_tree_enum_initializer *initializer)
{
    tinyparse_tree_cursor_storage value = *initializer->member;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return 0;
    uint32_t saved_object = lowering->enum_object, saved_group = lowering->enum_group, saved_member = lowering->enum_member;
    uint32_t height = lowering->value_count;
    lowering->enum_object = initializer->object + 1;
    lowering->enum_group = initializer->group;
    lowering->enum_member = initializer->index;
    bool lowered = ta_tree_lower(lowering, &value) && lowering->value_count == height + 1;
    lowering->enum_object = saved_object;
    lowering->enum_group = saved_group;
    lowering->enum_member = saved_member;
    if (!lowered) return 0;
    uint32_t made = lowering->values[--lowering->value_count];
    uint8_t type = lowering->ir.nodes[made].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return 0;
    return type == TA_DYNAMIC ? made : ta_ir_box(&lowering->ir, made, 0);
}

/* An enum declaration: nothing for a const or declare enum; else its object, made or (merged) read,
 * each member set on it in order, and, for the first declaration, its name bound to it. */
static bool ta_tree_enum_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    const ta_tree_enum *declaration = ta_tree_enum_at(lowering, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node));
    if (declaration == NULL) return false;
    if (declaration->constant) {
        const ta_tree_enums *members = &lowering->place->source->tree_facts->enums;
        for (uint32_t m = declaration->first; m < declaration->first + declaration->count; ++m)
            if (members->members[m].kind == TA_ENUM_RUNTIME)
                return ta_tree_early_error(lowering, &frame->node, "a const enum member initializer must be a constant expression");
    }
    if (declaration->constant || declaration->ambient) return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}));
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    bool first = declaration->merged == (uint32_t)(declaration - table->enums);
    tinyparse_tree_cursor_storage name = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return false;
    if (function->parameter_count + function->local_count + 1 >= TA_MAX_LOCALS) return false;
    uint32_t object = function->parameter_count + function->local_count; /* and object + 1: a run-time member's value */
    if (!ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return false;
    if (!ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return false;
    uint32_t made;
    if (first) {
        made = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_LITERAL, .type = TA_RECORD,
            .site = ta_tree_site(lowering, &frame->node), .arguments = {NULL, 0}});
        made = ta_ir_box(ir, made, 0);
    } else {
        /* A later declaration's name refers to the first's binding (the resolve pass). */
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &name) || lowering->value_count != height + 1) return false;
        made = lowering->values[--lowering->value_count];
        if (ir->nodes[made].type != TA_DYNAMIC) made = ta_ir_box(ir, made, 0);
    }
    uint32_t list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, list, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = object, .variable = TA_DYNAMIC, .value = made}));
    /* The name is bound before the members, as tsc's E || (E = {}): an initializer reads it. */
    if (first) {
        uint8_t kind = TA_TREE_BIND_VAR;
        const ta_resolved_source *resolved = lowering->resolved;
        uint32_t binding = ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings},
                                           declaration->name_start);
        if (binding != TA_RESOLVE_NONE && resolved->bindings[binding].kind == TA_BIND_LET) kind = TA_TREE_BIND_LET;
        if (!ta_tree_bind(lowering, &(ta_tree_bind_request){.target = name,
                .value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = object, .type = TA_DYNAMIC}), .kind = kind}))
            return false;
        ta_ir_attach(ir, list, lowering->values[--lowering->value_count]);
    }
    tinyparse_tree_cursor_storage node = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &node) || !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&node)) return false;
    for (uint32_t m = declaration->first; m < declaration->first + declaration->count; ++m) {
        const ta_tree_enum_member *member = &table->members[m];
        while (tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&node) != member->start ||
               ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&node) != TA_GRAMMAR_enum_member)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&node)) return false;
        uint32_t value;
        if (member->kind == TA_ENUM_RUNTIME) {
            value = ta_tree_enum_runtime(lowering, &(ta_tree_enum_initializer){&node, object, declaration->merged, m});
            if (value == 0) return false;
            ta_ir_attach(ir, list, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = object + 1, .variable = TA_DYNAMIC, .value = value}));
            value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = object + 1, .type = TA_DYNAMIC});
        } else value = member->kind == TA_ENUM_STRING ? ta_tree_enum_string(lowering, member->text) :
            ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = member->number}), 0);
        uint32_t set = ta_tree_enum_set(lowering, (ta_tree_enum_write){object, ta_tree_enum_string(lowering, member->name), value});
        if (set == 0) return false;
        ta_ir_attach(ir, list, set);
        /* The reverse map: the value, as a key, names the member; a string constant has none. */
        if (member->kind == TA_ENUM_STRING) continue;
        uint32_t key = member->kind == TA_ENUM_RUNTIME ? ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = object + 1, .type = TA_DYNAMIC}) :
            ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = member->number}), 0);
        uint32_t back = ta_tree_enum_set(lowering, (ta_tree_enum_write){object, key, ta_tree_enum_string(lowering, member->name)});
        if (back == 0) return false;
        ta_ir_attach(ir, list, back);
    }
    return !ir->failed && ta_tree_push(lowering, list);
}

/* The const enum (declared or not) a name refers to at node: the resolve pass binds it to nothing,
 * and one of that name is declared in a scope around it (the latest before it, or the first). Its
 * group (the first declaration's index), or UINT32_MAX. */
static uint32_t ta_tree_enum_constant_named(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    if (table->count == 0 || ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier) return UINT32_MAX;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    if (reference != TA_RESOLVE_NONE && resolved->references[reference].binding != TA_RESOLVE_NONE) return UINT32_MAX;
    ta_bytes text = ta_tree_text(lowering, node);
    uint32_t found = UINT32_MAX;
    for (uint32_t index = 0; index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        /* A declare enum that is not const is a value from elsewhere, read as tsc emits it. */
        if (!declaration->constant || !ta_equal(declaration->name, text) || !ta_enum_encloses(resolved, declaration->scope, start)) continue;
        if (found == UINT32_MAX || declaration->start < start) found = declaration->merged;
    }
    return found;
}

bool ta_tree_enum_bare(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_tree_enum_constant_named(lowering, node) != UINT32_MAX;
}

/* The member of the group named text, in any of its declarations; NULL when there is none. */
static const ta_tree_enum_member *ta_tree_enum_member_of(const ta_tree_enums *table, uint32_t group, ta_bytes text)
{
    for (uint32_t index = 0; index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        if (declaration->merged != group) continue;
        for (uint32_t m = declaration->first; m < declaration->first + declaration->count; ++m)
            if (ta_enum_name_is(table->members[m].name, text)) return &table->members[m];
    }
    return NULL;
}

/* The key of a chain's one link, .Name or ["Name"]: empty when the chain is longer, the link
 * optional, or its key not a name or a plain string. */
static ta_bytes ta_tree_enum_key(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head)
{
    tinyparse_tree_cursor_storage tail = *head;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    bool found = false;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (!ta_trivia_symbol(ta_symbol(lowering->syntax, cursor))) { found = true; break; }
    if (!found || ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail) return (ta_bytes){0};
    tinyparse_tree_cursor_storage after = tail;
    while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&after))
        if (!ta_trivia_symbol(ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&after))) return (ta_bytes){0};
    tinyparse_tree_cursor_storage first = tail;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_TOKEN_QUESTION_DOT) return (ta_bytes){0};
    tinyparse_tree_cursor_storage part = tail;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &part)) return ta_tree_text(lowering, &part);
    part = tail;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &part) && ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_string)
        return ta_enum_plain_string(ta_tree_text(lowering, &part));
    return (ta_bytes){0};
}

/* A member's constant as a typed IR node: a number, or an interned string; 0 on failure. */
static uint32_t ta_tree_enum_constant(ta_tree_lowering *lowering, const ta_tree_enum_member *member)
{
    ta_ir *ir = &lowering->ir;
    if (member->kind == TA_ENUM_NUMBER) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = member->number});
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = member->text}, &offset)) return 0;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* Whether an exported enum's object stays its module's: no namespace object or import() can reach
 * it, and every import of it in the program is used only for member reads (escaping). */
static bool ta_tree_enum_shared(const ta_tree_lowering *lowering, const ta_module_binding *binding)
{
    const ta_program *program = lowering->program;
    if (program->namespace_count != 0 || program->dynamic_imports != NULL) return false;
    for (uint32_t index = 0; index < program->import_count; ++index) {
        const ta_import *item = &program->imports[index];
        if (item->resolved.binding != binding) continue;
        if (item->source >= program->source_capacity || program->sources[item->source] == NULL ||
            program->sources[item->source]->tree_facts == NULL) return false;
        const ta_tree_enums *importer = &program->sources[item->source]->tree_facts->enums;
        const ta_resolved_source *resolved = &program->sources[item->source]->tree_facts->resolved;
        bool found = false;
        for (uint32_t at = 0; at < resolved->binding_count; ++at) {
            const ta_resolved_binding *entry = &resolved->bindings[at];
            if (entry->kind != TA_BIND_IMPORT || !ta_equal(entry->name, item->name) ||
                resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) continue;
            if (importer->escaping == NULL || importer->escaping[at]) return false;
            found = true;
        }
        if (!found) return false;
    }
    return true;
}

/* A constant member's read of a stable enum (ta_enum_stability): its constant. Where the read may
 * run before the declaration that sets the member (another function, before it, a switch's case),
 * the enum's binding is read first and undefined throws the TypeError tsc's emit throws. False when
 * the chain is not such a read: it is lowered as any other. */
static bool ta_tree_enum_fold_regular(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head, uint32_t *value)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)head);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].start != start) return false;
    uint32_t binding = resolved->references[reference].binding, group = UINT32_MAX;
    if (binding == TA_RESOLVE_NONE) return false;
    bool imported = resolved->bindings[binding].kind == TA_BIND_IMPORT;
    const ta_module_binding *shared = NULL;
    if (imported) {
        /* An enum another module exports: its table, through the import's resolution. */
        const ta_program *program = lowering->program;
        for (uint32_t index = 0; index < program->import_count && shared == NULL; ++index) {
            const ta_import *item = &program->imports[index];
            if (item->source == lowering->place->source_index && ta_equal(item->name, resolved->bindings[binding].name) &&
                item->resolved.kind == TA_RESOLVED_VALUE) shared = item->resolved.binding;
        }
        if (shared == NULL || shared->source >= program->source_capacity || program->sources[shared->source] == NULL ||
            program->sources[shared->source]->tree_facts == NULL) return false;
        table = &program->sources[shared->source]->tree_facts->enums;
        const ta_resolved_source *exporter = &program->sources[shared->source]->tree_facts->resolved;
        for (uint32_t index = 0; index < table->count; ++index)
            if (table->enums[index].merged == index && table->enums[index].exported && table->enums[index].stable &&
                ta_equal(table->enums[index].name, shared->name) && exporter->scopes[table->enums[index].scope].kind == TA_SCOPE_MODULE)
                group = index;
    } else {
        for (uint32_t index = 0; index < table->count; ++index)
            if (table->enums[index].merged == index && table->enums[index].binding == binding && table->enums[index].stable) group = index;
        if (group != UINT32_MAX && table->enums[group].exported)
            shared = ta_own_binding(lowering->program, lowering->place->source_index, table->enums[group].name);
        if (group != UINT32_MAX && table->enums[group].exported && shared == NULL) return false;
    }
    if (group == UINT32_MAX || (shared != NULL && !ta_tree_enum_shared(lowering, shared))) return false;
    ta_bytes key = ta_tree_enum_key(lowering, head);
    const ta_tree_enum_member *member = key.length ? ta_tree_enum_member_of(table, group, key) : NULL;
    if (member == NULL || member->kind == TA_ENUM_RUNTIME) return false;
    const ta_tree_enum *declaration = NULL;
    for (uint32_t index = 0; index < table->count; ++index)
        if (table->enums[index].merged == group && member >= table->members + table->enums[index].first &&
            member < table->members + table->enums[index].first + table->enums[index].count) declaration = &table->enums[index];
    if (declaration == NULL) return false;
    bool settled = false;
    if (!imported) {
        const ta_resolved_scope *scope = &resolved->scopes[declaration->scope];
        settled = resolved->references[reference].function == scope->function && start > declaration->end &&
            scope->symbol != TA_GRAMMAR_switch_body;
    }
    uint32_t constant = ta_tree_enum_constant(lowering, member);
    if (constant == 0) return true;
    if (settled) {
        *value = constant;
        return true;
    }
    ta_ir *ir = &lowering->ir;
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, head) || lowering->value_count != height + 1) return true;
    uint32_t object = lowering->values[--lowering->value_count];
    if (ir->nodes[object].type != TA_DYNAMIC) {
        *value = constant; /* A typed binding is never undefined. */
        return true;
    }
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return true;
    uint32_t slot = function->parameter_count + function->local_count;
    if (!ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return true;
    uint32_t message;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){
            ta_text("Cannot read properties of undefined"), TA_WORD}}, &message)) return true;
    lowering->program->exception_tag = true;
    uint32_t site = ta_tree_site(lowering, head);
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)message, .site = site});
    uint32_t steps[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = object}),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = slot}),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})}),
        constant,
    };
    *value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[constant].type, .body = {steps, 3}});
    return true;
}

/* A const enum another module exports, which the name at node imports directly: the exporting
 * source's enum table, *group its top-level declaration's; *group UINT32_MAX when it is none. */
static const ta_tree_enums *ta_tree_enum_imported(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node,
                                                  uint32_t *group)
{
    *group = UINT32_MAX;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].start != start) return NULL;
    uint32_t binding = resolved->references[reference].binding;
    if (binding == TA_RESOLVE_NONE || resolved->bindings[binding].kind != TA_BIND_IMPORT) return NULL;
    const ta_program *program = lowering->program;
    ta_bytes local = resolved->bindings[binding].name;
    for (uint32_t index = 0; index < program->import_count; ++index) {
        const ta_import *item = &program->imports[index];
        if (item->source != lowering->place->source_index || !ta_equal(item->name, local) ||
            item->resolved.kind != TA_RESOLVED_TYPE || item->target >= program->source_capacity) continue;
        const ta_source_facts *facts = program->sources[item->target];
        if (facts == NULL || facts->tree_facts == NULL) return NULL;
        const ta_tree_enums *table = &facts->tree_facts->enums;
        const ta_resolved_source *exporter = &facts->tree_facts->resolved;
        for (uint32_t at = 0; at < table->count; ++at) {
            const ta_tree_enum *declaration = &table->enums[at];
            if (declaration->constant && ta_equal(declaration->name, item->original) &&
                exporter->scopes[declaration->scope].kind == TA_SCOPE_MODULE) *group = declaration->merged;
        }
        return *group == UINT32_MAX ? NULL : table;
    }
    return NULL;
}

bool ta_tree_enum_fold(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, uint32_t *value)
{
    *value = 0;
    tinyparse_tree_cursor_storage head = *chain;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    uint32_t group = ta_tree_enum_constant_named(lowering, &head);
    if (group == UINT32_MAX) table = ta_tree_enum_imported(lowering, &head, &group);
    if (group == UINT32_MAX) return ta_tree_enum_fold_regular(lowering, &head, value);
    /* head .Name or head ["Name"], and nothing after it. */
    tinyparse_tree_cursor_storage tail = head;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    bool found = false;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (!ta_trivia_symbol(ta_symbol(lowering->syntax, cursor))) { found = true; break; }
    tinyparse_tree_cursor_storage after = tail;
    bool more = false;
    while (found && tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&after))
        if (!ta_trivia_symbol(ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&after))) { more = true; break; }
    if (!found || ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail)
        return (void)ta_tree_early_error(lowering, chain, "a const enum can only be read through its members"), true;
    /* A longer chain goes on from the constant: its head and this link lower to nothing. */
    if (more) {
        lowering->enum_skip_head = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&head) + 1;
        lowering->enum_skip_link = tinyparse_tree_cursor_start_byte(cursor) + 1;
    }
    ta_bytes key = {0};
    tinyparse_tree_cursor_storage part = tail;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &part)) key = ta_tree_text(lowering, &part);
    else if (part = tail, ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &part) &&
             ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_string)
        key = ta_enum_plain_string(ta_tree_text(lowering, &part));
    tinyparse_tree_cursor_storage first = tail;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_TOKEN_QUESTION_DOT) key = (ta_bytes){0};
    if (key.length == 0)
        return (void)ta_tree_early_error(lowering, chain, "a const enum member can only be read by its name or a string literal"), true;
    const ta_tree_enum_member *member = ta_tree_enum_member_of(table, group, key);
    if (member == NULL) return (void)ta_tree_early_error(lowering, chain, "a const enum has no member of that name"), true;
    if (member->kind == TA_ENUM_RUNTIME)
        return (void)ta_tree_early_error(lowering, chain, "a const enum member initializer must be a constant expression"), true;
    ta_ir *ir = &lowering->ir;
    if (member->kind == TA_ENUM_NUMBER) {
        *value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = member->number});
        return true;
    }
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = member->text}, &offset)) return true;
    *value = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
    return true;
}

uint32_t ta_tree_enum_member_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_tree_enums *table = &lowering->place->source->tree_facts->enums;
    if (lowering->enum_object == 0 || lowering->enum_group >= table->count) return 0;
    ta_bytes text = ta_tree_text(lowering, node);
    const ta_tree_enum_member *named = ta_tree_enum_member_of(table, lowering->enum_group, text);
    if (named == NULL) return 0;
    /* A name the initializer itself declares (an arrow's parameter) is that name, not the member. */
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    uint32_t binding = reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
    for (uint32_t index = 0; binding != TA_RESOLVE_NONE && index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        uint32_t declared = resolved->bindings[binding].start;
        if (declaration->merged == lowering->enum_group && declared > declaration->name_start && declared < declaration->end) return 0;
    }
    /* tsc's TS2651: an initializer names no member declared after it. */
    if ((uint32_t)(named - table->members) >= lowering->enum_member)
        return (void)ta_tree_early_error(lowering, node, "an enum member initializer cannot name a member declared after it"), 0;
    ta_ir *ir = &lowering->ir;
    uint32_t key = ta_tree_enum_string(lowering, (ta_literal){text, TA_WORD});
    if (key == 0) return 0;
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
        .site = ta_tree_site(lowering, node), .arguments = {(uint32_t[]){
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->enum_object - 1, .type = TA_DYNAMIC}), key}, 2}});
}

uint8_t ta_enum_annotation(const ta_source_facts *facts, ta_bytes name, uint32_t offset)
{
    if (facts == NULL || facts->tree_facts == NULL) return 0;
    const ta_tree_enums *table = &facts->tree_facts->enums;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    uint32_t group = UINT32_MAX;
    for (uint32_t index = 0; index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        if (!ta_equal(declaration->name, name) || !ta_enum_encloses(resolved, declaration->scope, offset)) continue;
        if (group == UINT32_MAX || declaration->start < offset) group = declaration->merged;
    }
    if (group == UINT32_MAX) return 0;
    uint8_t kind = TA_ENUM_RUNTIME;
    bool first = true;
    for (uint32_t index = 0; index < table->count; ++index) {
        const ta_tree_enum *declaration = &table->enums[index];
        if (declaration->merged != group) continue;
        for (uint32_t m = declaration->first; m < declaration->first + declaration->count; ++m) {
            uint8_t member = table->members[m].kind;
            if (member == TA_ENUM_RUNTIME || (!first && member != kind)) return 0;
            kind = member;
            first = false;
        }
    }
    return first ? 0 : kind == TA_ENUM_NUMBER ? TA_NUMBER : TA_STRING;
}

static const ta_tree_case ta_tree_enum_rows[] = {
    {TA_GRAMMAR_enum_declaration, TA_TREE_OPAQUE, NULL, ta_tree_enum_declaration},
    {TA_GRAMMAR_enum_body, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_enum, TA_TREE_OPAQUE, NULL, NULL},
};
const ta_tree_cases ta_tree_enum_cases = {ta_tree_enum_rows, sizeof ta_tree_enum_rows / sizeof ta_tree_enum_rows[0]};
