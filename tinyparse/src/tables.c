/*
** tables.c -- a grammar as static tables: the form a generated parser carries
** its grammar in, read in place with nothing loaded or decoded at run time.
**
** A generated parser (tinyparse c --parser, --parser-lib) navigates the IR of
** its grammar by index, so until now it embedded the packed image (pack.c) and
** decoded it into engine memory on every load. Here the generator does that
** load once, at generation time, then:
**
**   - tp_grammar_freeze fills every cache the engine would otherwise fill lazily
**     while it parses (each IR node's lead-byte and FIRST sets and its token
**     program, the grammar's token and hidden-rule indexes, its extras lead set,
**     its program for the start rule), and interns into the grammar every name
**     a parse could add (an injection's), so that nothing writes to the grammar
**     afterwards;
**   - tp_tables_build numbers every object of the frozen grammar, its embedded
**     grammars included, and tp_tables_emit writes them as C initializers in the
**     engine's own layout (tinyparse_grammar, tp_ir, tp_token_def, ...), each a
**     `static const' object whose pointers name the others.
**
** The emitted grammar has no arena. That marks it as read-only for the engine:
** tp_vm_state_init builds no index for it, tp_grammar_program lowers another
** start rule into the parser's arena instead of caching it, and tp_intern only
** looks names up. Every engine still builds the same tree (gate:cc-diff), and the
** grammar is shared by every engine and thread of the process.
**
** Freestanding, like the rest of src/ except cli.c: memory from the engine arena.
*/
#include "internal.h"

/* ** A pointer of the frozen graph and the object it maps to: the grammar's
** number (0 is the generated parser's own grammar, then each embedded one) and
** the object's index in that grammar's table. */
typedef struct tp_tables_slot {
    const void *key;
    uint32_t    grammar;
    uint32_t    index;
} tp_tables_slot;

/* ** A growable list of pointers in the engine arena; arenas never reallocate,
** so growing allocates a larger block and copies. */
typedef struct tp_tables_list {
    const void **items;
    uint32_t     count;
    uint32_t     capacity;
} tp_tables_list;

/* ** One grammar of the graph: its IR nodes in preorder (tokens' patterns, then
** rules' bodies) and its token programs in node order. */
typedef struct tp_tables_grammar {
    const tinyparse_grammar *grammar;
    tp_tables_list           nodes;
    tp_tables_list           token_programs;
} tp_tables_grammar;

struct tp_tables {
    tp_arena          *arena;
    tp_tables_slot    *slots;      /* open addressing, a power of two */
    uint32_t           slot_mask;
    uint32_t           slot_count;
    tp_tables_grammar *grammars;
    uint32_t           grammar_count;
    uint32_t           grammar_capacity;
    int                failed;     /* the arena ran out */
};

/* ** Append to a list, growing it twofold. 0 when the arena is spent. */
static int tp_list_push(tp_arena *arena, tp_tables_list *list, const void *item)
{
    if (list->count == list->capacity) {
        uint32_t capacity = list->capacity == 0 ? 64u : list->capacity * 2u;
        const void **grown = (const void **)tp_alloc(arena, capacity * sizeof *grown);
        uint32_t i;
        if (grown == 0)
            return 0;
        for (i = 0; i < list->count; i++)
            grown[i] = list->items[i];
        list->items    = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = item;
    return 1;
}

/* ** Append to one of the tables' lists; a spent arena marks the tables failed. */
static void tp_tables_push(tp_tables *tables, tp_tables_list *list, const void *item)
{
    if (!tp_list_push(tables->arena, list, item))
        tables->failed = 1;
}

static uint32_t tp_tables_hash(const tp_tables *tables, const void *key)
{
    uint64_t value = (uint64_t)(uintptr_t)key;
    value ^= value >> 29;
    value *= 0x9E3779B97F4A7C15u;
    return (uint32_t)(value >> 32) & tables->slot_mask;
}

/* ** The slot of `key', or NULL when it is not in the map. */
static const tp_tables_slot *tp_tables_find(const tp_tables *tables, const void *key)
{
    uint32_t at = tp_tables_hash(tables, key);
    while (tables->slots[at].key != 0) {
        if (tables->slots[at].key == key)
            return &tables->slots[at];
        at = (at + 1u) & tables->slot_mask;
    }
    return 0;
}

/* ** Map `key' to (grammar, index) unless it is mapped; 1 when it was new. The
** map doubles at half full. */
static int tp_tables_add(tp_tables *tables, const void *key, tp_tables_slot value)
{
    uint32_t at;
    if (tp_tables_find(tables, key) != 0)
        return 0;
    if ((tables->slot_count + 1u) * 2u > tables->slot_mask + 1u) {
        tp_tables_slot *old = tables->slots;
        uint32_t old_size = tables->slot_mask + 1u, i;
        tables->slots = (tp_tables_slot *)tp_alloc(tables->arena, old_size * 2u * sizeof *tables->slots);
        if (tables->slots == 0) {
            tables->slots = old;
            tables->failed = 1;
            return 0;
        }
        tables->slot_mask = old_size * 2u - 1u;
        for (i = 0; i < old_size; i++) {
            if (old[i].key == 0)
                continue;
            at = tp_tables_hash(tables, old[i].key);
            while (tables->slots[at].key != 0)
                at = (at + 1u) & tables->slot_mask;
            tables->slots[at] = old[i];
        }
    }
    at = tp_tables_hash(tables, key);
    while (tables->slots[at].key != 0)
        at = (at + 1u) & tables->slot_mask;
    value.key = key;
    tables->slots[at] = value;
    tables->slot_count++;
    return 1;
}

/* ** Number a grammar, once; its number. */
static uint32_t tp_tables_add_grammar(tp_tables *tables, const tinyparse_grammar *grammar)
{
    const tp_tables_slot *found = tp_tables_find(tables, grammar);
    tp_tables_grammar *entry;
    if (found != 0)
        return found->grammar;
    if (tables->grammar_count == tables->grammar_capacity) {
        uint32_t capacity = tables->grammar_capacity == 0 ? 4u : tables->grammar_capacity * 2u;
        tp_tables_grammar *grown = (tp_tables_grammar *)tp_alloc(tables->arena, capacity * sizeof *grown);
        uint32_t i;
        if (grown == 0) {
            tables->failed = 1;
            return 0;
        }
        for (i = 0; i < tables->grammar_count; i++)
            grown[i] = tables->grammars[i];
        tables->grammars         = grown;
        tables->grammar_capacity = capacity;
    }
    entry = &tables->grammars[tables->grammar_count];
    entry->grammar = grammar;
    entry->nodes.items = 0; entry->nodes.count = 0; entry->nodes.capacity = 0;
    entry->token_programs = entry->nodes;
    tp_tables_add(tables, grammar, (tp_tables_slot){0, tables->grammar_count, 0});
    return tables->grammar_count++;
}

/* ** Number the IR subtree at `root' into grammar `which', in preorder, with an
** explicit stack (the authored grammar bounds its depth, but the walk needs no
** C stack for it). */
static void tp_tables_add_tree(tp_tables *tables, uint32_t which, const tp_ir *root)
{
    tp_tables_list stack = {0, 0, 0};
    tp_tables_push(tables, &stack, root);
    while (stack.count > 0 && !tables->failed) {
        const tp_ir *ir = (const tp_ir *)stack.items[--stack.count];
        uint32_t i;
        tp_tables_list *nodes = &tables->grammars[which].nodes;
        if (ir == 0 || !tp_tables_add(tables, ir, (tp_tables_slot){0, which, nodes->count}))
            continue;
        tp_tables_push(tables, nodes, ir);
        for (i = ir->child_count; i > 0; i--)
            tp_tables_push(tables, &stack, ir->children[i - 1]);
    }
}

/* ** Number everything a node refers to outside its children: its embedded
** grammar, its token program and the nodes the program's instructions name. */
static void tp_tables_add_node_refs(tp_tables *tables, uint32_t which, const tp_ir *ir)
{
    if (ir->op == TP_OP_INJECT && ir->embedded_grammar != 0)
        tp_tables_add_grammar(tables, ir->embedded_grammar);
    if (ir->token_program != 0) {
        const tp_token_program *program = ir->token_program;
        uint32_t i;
        tp_tables_list *programs = &tables->grammars[which].token_programs;
        if (tp_tables_add(tables, program, (tp_tables_slot){0, which, programs->count}))
            tp_tables_push(tables, programs, program);
        for (i = 0; i < program->instruction_count; i++)
            tp_tables_add_tree(tables, which, program->instructions[i].source);
    }
}

/* ** Number grammar `which': its nodes, then what they refer to, then the nodes
** its program names. A node an instruction names is one of the grammar's, so
** those walks add nothing in practice; they keep the map total if one is not. */
static void tp_tables_add_grammar_objects(tp_tables *tables, uint32_t which)
{
    const tinyparse_grammar *grammar = tables->grammars[which].grammar;
    uint32_t i;
    for (i = 0; i < grammar->token_count; i++)
        tp_tables_add_tree(tables, which, grammar->tokens[i].pattern);
    for (i = 0; i < grammar->rule_count; i++)
        tp_tables_add_tree(tables, which, grammar->rules[i].body);
    if (grammar->vm_program != 0) {
        for (i = 0; i < grammar->vm_program->instruction_count; i++)
            tp_tables_add_tree(tables, which, grammar->vm_program->instructions[i].pattern);
        for (i = 0; i < grammar->vm_program->choice_alt_count; i++)
            tp_tables_add_tree(tables, which, grammar->vm_program->choice_sources[i]);
    }
    for (i = 0; i < tables->grammars[which].nodes.count && !tables->failed; i++)
        tp_tables_add_node_refs(tables, which, (const tp_ir *)tables->grammars[which].nodes.items[i]);
}

tinyparse_result tp_tables_build(tinyparse_engine *engine,
                                 const tinyparse_grammar *grammar,
                                 tp_tables **out_tables)
{
    tp_tables *tables;
    uint32_t which;
    *out_tables = 0;
    tables = (tp_tables *)tp_alloc(engine->arena, sizeof *tables);
    if (tables == 0)
        return TINYPARSE_OUT_OF_MEMORY;
    tables->arena     = engine->arena;
    tables->slot_mask = 1023u;
    tables->slots     = (tp_tables_slot *)tp_alloc(engine->arena, 1024u * sizeof *tables->slots);
    if (tables->slots == 0)
        return TINYPARSE_OUT_OF_MEMORY;
    tp_tables_add_grammar(tables, grammar);
    for (which = 0; which < tables->grammar_count && !tables->failed; which++)
        tp_tables_add_grammar_objects(tables, which);
    if (tables->failed)
        return TINYPARSE_OUT_OF_MEMORY;
    *out_tables = tables;
    return TINYPARSE_OK;
}

/* ====================================================================== */
/* Freezing: every lazily built cache filled ahead of time.               */
/* ====================================================================== */

/* ** A freeze in progress: the engine whose arena holds the caches, the grammar
** they are filled for, and the walk's stack, reused from tree to tree. */
typedef struct tp_freeze {
    tinyparse_engine  *engine;
    tinyparse_grammar *grammar;
    tp_tables_list     stack;
} tp_freeze;

/* ** Whether an IR subtree contains any TP_OP_REF (matching vmcompile.c's
** rule-level vs byte-level NOT split). */
static int tp_freeze_subtree_has_reference(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF)
        return 1;
    for (i = 0; i < ir->child_count; i++)
        if (tp_freeze_subtree_has_reference(ir->children[i]))
            return 1;
    return 0;
}

/* ** Fill the lead-byte and FIRST caches of every node of the subtree at
** `root'. When `in_rule_body' is set, token bytecode programs are also lowered
** at the pattern roots tp_token_match_memo can receive (rule-body leaf
** patterns), never on interior token subnodes or non-leaf rule combinators.
** Saves and restores the stack base so a byte-level NOT can descend its token
** subnodes without clobbering the outer traversal. Returns 0 on OOM. */
static int tp_freeze_tree(tp_freeze *freeze, tp_ir *root, int in_rule_body)
{
    uint32_t base = freeze->stack.count;
    if (!tp_list_push(freeze->engine->arena, &freeze->stack, root))
        return 0;
    while (freeze->stack.count > base) {
        tp_ir *ir = (tp_ir *)freeze->stack.items[--freeze->stack.count];
        uint32_t i;
        if (ir == 0)
            continue;
        tp_ir_cache_first_bytes(ir);
        tp_ir_cache_choice_first(freeze->grammar, ir);
        if (in_rule_body) {
            if (ir->op == TP_OP_LITERAL || ir->op == TP_OP_ANY ||
                ir->op == TP_OP_CLASS || ir->op == TP_OP_CLASS_NAME ||
                ir->op == TP_OP_NOT_KEYWORD) {
                tp_ir_cache_token_program(freeze->engine, ir);
            } else if (ir->op == TP_OP_NOT) {
                if (ir->child_count == 2 &&
                    tp_freeze_subtree_has_reference(ir->children[1])) {
                    tp_ir *guard = ir->children[0];
                    if (guard != 0 && guard->op != TP_OP_REF)
                        tp_ir_cache_token_program(freeze->engine, guard);
                } else {
                    tp_ir_cache_token_program(freeze->engine, ir);
                    for (i = 0; i < ir->child_count; i++)
                        if (!tp_freeze_tree(freeze, ir->children[i], 0))
                            return 0;
                    continue;
                }
            }
        }
        for (i = 0; i < ir->child_count; i++)
            if (!tp_list_push(freeze->engine->arena, &freeze->stack, ir->children[i]))
                return 0;
    }
    return 1;
}

/* ** Intern into `host' the names a splice of `embedded''s tree adds to it
** (tp_inject_run): the injection marker, then every name of the embedded grammar,
** which holds every name of its own trees once it is frozen. */
static void tp_freeze_injection_names(tinyparse_grammar *host, const tinyparse_grammar *embedded)
{
    uint32_t i;
    tp_intern_c(&host->interner, "injection");
    for (i = 0; i < embedded->interner.count; i++)
        tp_intern(&host->interner, embedded->interner.names[i]);
}

/* ** Freeze the embedded grammars of the subtree at `root' and intern their names
** into `grammar'. Recursion follows injection nesting, which the grammar's author
** bounds, as the packed image's loader does (pack.c). */
static tinyparse_result tp_freeze_injections(tinyparse_engine *engine, tinyparse_grammar *grammar,
                                             const tp_ir *root)
{
    uint32_t i;
    tinyparse_result result;
    if (root == 0)
        return TINYPARSE_OK;
    if (root->op == TP_OP_INJECT && root->embedded_grammar != 0) {
        result = tp_grammar_freeze(engine, root->embedded_grammar);
        if (result != TINYPARSE_OK)
            return result;
        tp_freeze_injection_names(grammar, root->embedded_grammar);
    }
    for (i = 0; i < root->child_count; i++) {
        result = tp_freeze_injections(engine, grammar, root->children[i]);
        if (result != TINYPARSE_OK)
            return result;
    }
    return TINYPARSE_OK;
}

tinyparse_result tp_grammar_freeze(tinyparse_engine *engine, tinyparse_grammar *grammar)
{
    tp_freeze freeze;
    uint32_t i;
    tinyparse_result result;
    if (grammar->arena == 0)
        return TINYPARSE_OK; /* static tables: frozen when they were generated */
    for (i = 0; i < grammar->token_count; i++) {
        result = tp_freeze_injections(engine, grammar, grammar->tokens[i].pattern);
        if (result != TINYPARSE_OK)
            return result;
    }
    for (i = 0; i < grammar->rule_count; i++) {
        result = tp_freeze_injections(engine, grammar, grammar->rules[i].body);
        if (result != TINYPARSE_OK)
            return result;
    }
    freeze.engine  = engine;
    freeze.grammar = grammar;
    freeze.stack.items = 0; freeze.stack.count = 0; freeze.stack.capacity = 0;
    for (i = 0; i < grammar->token_count; i++) {
        if (!tp_freeze_tree(&freeze, grammar->tokens[i].pattern, 0))
            return TINYPARSE_OUT_OF_MEMORY;
        if (grammar->tokens[i].pattern != 0)
            tp_ir_cache_token_program(engine, grammar->tokens[i].pattern);
    }
    for (i = 0; i < grammar->rule_count; i++)
        if (!tp_freeze_tree(&freeze, grammar->rules[i].body, 1))
            return TINYPARSE_OUT_OF_MEMORY;
    tp_grammar_build_caches(grammar);
    if (grammar->vm_program == 0 || grammar->vm_program_start != grammar->start_symbol) {
        tp_program *program = tp_compile_program(grammar->arena, grammar, grammar->start_symbol);
        if (program != 0) {
            grammar->vm_program       = program;
            grammar->vm_program_start = grammar->start_symbol;
        }
    }
    return TINYPARSE_OK;
}

/* ====================================================================== */
/* Emitting: the frozen graph as C initializers.                          */
/* ====================================================================== */

static void tp_tables_byte(tp_parser_cursor *cursor, char value)
{
    if (cursor->bytes != 0)
        cursor->bytes[cursor->length] = value;
    cursor->length++;
}

static void tp_tables_text(tp_parser_cursor *cursor, const char *text)
{
    while (*text != '\0')
        tp_tables_byte(cursor, *text++);
}

static void tp_tables_u32(tp_parser_cursor *cursor, uint32_t value)
{
    char digits[10];
    uint32_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value > 0);
    while (count > 0)
        tp_tables_byte(cursor, digits[--count]);
}

/* ** What every emitted name starts with: the parser's prefix, or tp_parser. */
typedef struct tp_tables_out {
    tp_parser_cursor *cursor;
    const char       *base;
    const tp_tables  *tables;
} tp_tables_out;

/* ** `<base>_g<which><suffix>': the name of grammar `which''s object. */
static void tp_tables_name(const tp_tables_out *out, uint32_t which, const char *suffix)
{
    tp_tables_text(out->cursor, out->base);
    tp_tables_text(out->cursor, "_g");
    tp_tables_u32(out->cursor, which);
    tp_tables_text(out->cursor, suffix);
}

/* ** `(TYPE *)&<base>_g<which><suffix>[index]', the address of a table entry as
** a field's (non-const) pointer: the tables are const, the engine's fields are not,
** and nothing writes through them (the grammar has no arena). */
typedef struct tp_tables_address {
    const char *type;
    uint32_t    grammar;
    const char *suffix;
    uint32_t    index;
} tp_tables_address;

static void tp_tables_address_of(const tp_tables_out *out, tp_tables_address address)
{
    tp_tables_text(out->cursor, "(");
    tp_tables_text(out->cursor, address.type);
    tp_tables_text(out->cursor, " *)&");
    tp_tables_name(out, address.grammar, address.suffix);
    tp_tables_text(out->cursor, "[");
    tp_tables_u32(out->cursor, address.index);
    tp_tables_text(out->cursor, "]");
}

/* ** `, .NAME = VALUE' when VALUE is not zero. */
static void tp_tables_field(tp_parser_cursor *cursor, const char *name, uint32_t value)
{
    if (value == 0)
        return;
    tp_tables_text(cursor, ", .");
    tp_tables_text(cursor, name);
    tp_tables_text(cursor, " = ");
    tp_tables_u32(cursor, value);
    tp_tables_text(cursor, "u");
}

/* ** `, .context_flags = {...}' naming the grammar's context flags by bit, when
** it has any: tinyparse_parser_set_flag looks a name up in it. */
static void tp_tables_context_flags(tp_parser_cursor *cursor, const tp_context_flags *flags)
{
    uint32_t i;
    if (flags->count == 0)
        return;
    tp_tables_text(cursor, ",\n    .context_flags = {.names = {");
    for (i = 0; i < flags->count; i++) {
        if (i > 0)
            tp_tables_byte(cursor, ',');
        tp_tables_u32(cursor, flags->names[i]);
        tp_tables_text(cursor, "u");
    }
    tp_tables_text(cursor, "}, .count = ");
    tp_tables_u32(cursor, flags->count);
    tp_tables_text(cursor, "u}");
}

/* ** `, .NAME = {b0, b1, ...}' for a 32-byte set, when it is not all zero. */
static void tp_tables_set(tp_parser_cursor *cursor, const char *name, const uint8_t *set)
{
    uint32_t i, any = 0;
    for (i = 0; i < 32; i++)
        any |= set[i];
    if (any == 0)
        return;
    tp_tables_text(cursor, ", .");
    tp_tables_text(cursor, name);
    tp_tables_text(cursor, " = {");
    for (i = 0; i < 32; i++) {
        if (i > 0)
            tp_tables_byte(cursor, ',');
        tp_tables_u32(cursor, set[i]);
    }
    tp_tables_byte(cursor, '}');
}

/* ** Where the emission of grammar `grammar''s nodes stands: the text pool's
** offset (strings are emitted in pool order) and the children array's. */
typedef struct tp_tables_strings {
    const tp_tables_out *out;
    uint32_t             grammar;
    uint32_t             offset;
    uint32_t             child_offset;
} tp_tables_strings;

/* ** `, .NAME = {<base>_g<k>_text + OFFSET, LENGTH}' for a non-empty string,
** advancing the pool offset as the pool was written. Empty strings stay zero-
** initialized ({0, 0}) so they emit no relocation entry. */
static void tp_tables_string(tp_tables_strings *strings, const char *name, tinyparse_string value)
{
    tp_parser_cursor *cursor = strings->out->cursor;
    if (value.pointer == 0 || value.length == 0)
        return;
    tp_tables_text(cursor, ", .");
    tp_tables_text(cursor, name);
    tp_tables_text(cursor, " = {");
    tp_tables_name(strings->out, strings->grammar, "_text + ");
    tp_tables_u32(cursor, strings->offset);
    tp_tables_text(cursor, ", ");
    tp_tables_u32(cursor, value.length);
    tp_tables_text(cursor, "}");
    strings->offset += value.length;
}

/* ** Append a string's bytes to the pool (comma-separated decimal octets). */
static void tp_tables_pool(tp_parser_cursor *cursor, tinyparse_string value, uint32_t *written)
{
    uint32_t i;
    if (value.pointer == 0)
        return;
    for (i = 0; i < value.length; i++) {
        if (*written % 24u == 0u)
            tp_tables_text(cursor, "\n   ");
        tp_tables_byte(cursor, ' ');
        tp_tables_u32(cursor, value.pointer[i]);
        tp_tables_byte(cursor, ',');
        (*written)++;
    }
}

static const tp_ir *tp_tables_node(const tp_tables *tables, uint32_t which, uint32_t index)
{
    return (const tp_ir *)tables->grammars[which].nodes.items[index];
}

/* ** The (grammar, index) of a node of the graph. */
static tp_tables_slot tp_tables_lookup(const tp_tables *tables, const void *key)
{
    const tp_tables_slot *slot = tp_tables_find(tables, key);
    tp_tables_slot none = {0, 0, 0};
    return slot != 0 ? *slot : none;
}

/* ** `, .NAME = (tp_ir *)&...ir[i]' for a node pointer field, when it is set. */
static void tp_tables_node_field(const tp_tables_out *out, const char *name, const tp_ir *ir)
{
    tp_tables_slot slot;
    if (ir == 0)
        return;
    slot = tp_tables_lookup(out->tables, ir);
    tp_tables_text(out->cursor, ", .");
    tp_tables_text(out->cursor, name);
    tp_tables_text(out->cursor, " = ");
    tp_tables_address_of(out, (tp_tables_address){"tp_ir", slot.grammar, "_ir", slot.index});
}

/* ** Declare every table of grammar `which' ahead of the definitions, which refer
** to one another (a node to its children's array, a token program to its nodes,
** a grammar to an embedded one). */
static void tp_tables_declare(const tp_tables_out *out, uint32_t which)
{
    const tp_tables_grammar *entry = &out->tables->grammars[which];
    tp_parser_cursor *cursor = out->cursor;
    tp_tables_text(cursor, "static const tinyparse_grammar ");
    tp_tables_name(out, which, ";\n");
    if (entry->nodes.count > 0) {
        tp_tables_text(cursor, "static const tp_ir ");
        tp_tables_name(out, which, "_ir[");
        tp_tables_u32(cursor, entry->nodes.count);
        tp_tables_text(cursor, "];\n");
    }
    if (entry->grammar->token_count > 0) {
        tp_tables_text(cursor, "static const tp_token_def ");
        tp_tables_name(out, which, "_tokens[");
        tp_tables_u32(cursor, entry->grammar->token_count);
        tp_tables_text(cursor, "];\n");
    }
    if (entry->token_programs.count > 0) {
        tp_tables_text(cursor, "static const tp_token_program ");
        tp_tables_name(out, which, "_token_programs[");
        tp_tables_u32(cursor, entry->token_programs.count);
        tp_tables_text(cursor, "];\n");
    }
}

/* ** The text pool: the interner's names, then each node's text and recovery
** strings, in node order. A byte follows them, so the pool is never empty. */
static void tp_tables_emit_pool(const tp_tables_out *out, uint32_t which)
{
    const tp_tables_grammar *entry = &out->tables->grammars[which];
    tp_parser_cursor *cursor = out->cursor;
    uint32_t i, written = 0;
    tp_tables_text(cursor, "static const uint8_t ");
    tp_tables_name(out, which, "_text[] = {");
    for (i = 0; i < entry->grammar->interner.count; i++)
        tp_tables_pool(cursor, entry->grammar->interner.names[i], &written);
    for (i = 0; i < entry->nodes.count; i++) {
        const tp_ir *ir = tp_tables_node(out->tables, which, i);
        tp_tables_pool(cursor, ir->text, &written);
        tp_tables_pool(cursor, ir->recover_message, &written);
        tp_tables_pool(cursor, ir->recover_help, &written);
        tp_tables_pool(cursor, ir->recover_label, &written);
        tp_tables_pool(cursor, ir->recover_insert, &written);
    }
    tp_tables_text(cursor, "\n    0\n};\n");
}

/* ** The interner's names, as slices of the pool. Returns the pool offset after
** them, where the nodes' strings begin. */
static uint32_t tp_tables_emit_names(const tp_tables_out *out, uint32_t which)
{
    const tinyparse_grammar *grammar = out->tables->grammars[which].grammar;
    uint32_t i, offset = 0;
    if (grammar->interner.count == 0)
        return 0;
    tp_tables_text(out->cursor, "static const tinyparse_string ");
    tp_tables_name(out, which, "_names[] = {\n");
    for (i = 0; i < grammar->interner.count; i++) {
        tinyparse_string name = grammar->interner.names[i];
        tp_tables_text(out->cursor, "    {");
        if (name.pointer == 0)
            tp_tables_text(out->cursor, "0");
        else {
            tp_tables_name(out, which, "_text + ");
            tp_tables_u32(out->cursor, offset);
            offset += name.length;
        }
        tp_tables_text(out->cursor, ", ");
        tp_tables_u32(out->cursor, name.length);
        tp_tables_text(out->cursor, "u},\n");
    }
    tp_tables_text(out->cursor, "};\n");
    return offset;
}

/* ** The children's arrays of every node, one after another in node order. */
static void tp_tables_emit_children(const tp_tables_out *out, uint32_t which)
{
    const tp_tables_grammar *entry = &out->tables->grammars[which];
    uint32_t i, k, total = 0;
    for (i = 0; i < entry->nodes.count; i++)
        total += tp_tables_node(out->tables, which, i)->child_count;
    if (total == 0)
        return;
    tp_tables_text(out->cursor, "static tp_ir *const ");
    tp_tables_name(out, which, "_children[] = {");
    total = 0;
    for (i = 0; i < entry->nodes.count; i++) {
        const tp_ir *ir = tp_tables_node(out->tables, which, i);
        for (k = 0; k < ir->child_count; k++) {
            tp_tables_slot slot = tp_tables_lookup(out->tables, ir->children[k]);
            tp_tables_text(out->cursor, total % 4u == 0u ? "\n    " : " ");
            tp_tables_address_of(out, (tp_tables_address){"tp_ir", slot.grammar, "_ir", slot.index});
            tp_tables_byte(out->cursor, ',');
            total++;
        }
    }
    tp_tables_text(out->cursor, "\n};\n");
}

/* ** One IR node's initializer. */
static void tp_tables_emit_node(tp_tables_strings *strings, const tp_ir *ir)
{
    const tp_tables_out *out = strings->out;
    tp_parser_cursor *cursor = out->cursor;
    tp_tables_text(cursor, "    {.op = (tp_op)");
    tp_tables_u32(cursor, (uint32_t)ir->op);
    tp_tables_string(strings, "text", ir->text);
    {
        uint32_t k, any = (uint32_t)ir->cls.negated;
        for (k = 0; k < 32; k++)
            any |= ir->cls.bits[k];
        if (any != 0) {
            tp_tables_text(cursor, ", .cls = {.negated = ");
            tp_tables_u32(cursor, (uint32_t)ir->cls.negated);
            tp_tables_set(cursor, "bits", ir->cls.bits);
            tp_tables_text(cursor, "}");
        }
    }
    tp_tables_field(cursor, "symbol", ir->symbol);
    tp_tables_field(cursor, "min", ir->min);
    tp_tables_field(cursor, "max", ir->max);
    if (ir->child_count > 0) {
        tp_tables_text(cursor, ", .children = ");
        tp_tables_address_of(out, (tp_tables_address){"tp_ir *", strings->grammar, "_children", strings->child_offset});
        strings->child_offset += ir->child_count;
    }
    tp_tables_field(cursor, "child_count", ir->child_count);
    tp_tables_string(strings, "recover_message", ir->recover_message);
    tp_tables_string(strings, "recover_help", ir->recover_help);
    tp_tables_string(strings, "recover_label", ir->recover_label);
    tp_tables_string(strings, "recover_insert", ir->recover_insert);
    tp_tables_field(cursor, "first_byte_state", ir->first_byte_state);
    tp_tables_field(cursor, "first_byte_any", ir->first_byte_any);
    tp_tables_set(cursor, "first_byte_set", ir->first_byte_set);
    tp_tables_field(cursor, "choice_first_state", ir->choice_first_state);
    tp_tables_field(cursor, "choice_first_open", ir->choice_first_open);
    tp_tables_set(cursor, "choice_first_set", ir->choice_first_set);
    if (ir->embedded_grammar != 0) {
        tp_tables_text(cursor, ", .embedded_grammar = (tinyparse_grammar *)&");
        tp_tables_name(out, tp_tables_lookup(out->tables, ir->embedded_grammar).grammar, "");
    }
    tp_tables_field(cursor, "language_symbol", ir->language_symbol);
    if (ir->token_program != 0) {
        tp_tables_text(cursor, ", .token_program = ");
        tp_tables_address_of(out, (tp_tables_address){"tp_token_program", strings->grammar, "_token_programs",
                                                      tp_tables_lookup(out->tables, ir->token_program).index});
    }
    tp_tables_field(cursor, "token_program_tried", ir->token_program_tried);
    tp_tables_text(cursor, "},\n");
}

/* ** True when a token instruction carries a 32-byte pre-negated bitmap in
** data.bitmap. */
static int tp_tables_token_has_bitmap(tp_token_op op)
{
    return op == TP_TOK_CLASS || op == TP_TOK_CLASS_JUMP ||
           op == TP_TOK_GUARD_JUMP || op == TP_TOK_STAR_CLASS ||
           op == TP_TOK_STAR_CLASS_JUMP;
}

/* ** Emit a uint64_t decimal literal with ULL suffix. */
static void tp_tables_u64(tp_parser_cursor *cursor, uint64_t value)
{
    char digits[24];
    uint32_t count = 0;
    if (value == 0) {
        tp_tables_text(cursor, "0ULL");
        return;
    }
    while (value > 0) {
        digits[count++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (count > 0)
        tp_tables_byte(cursor, digits[--count]);
    tp_tables_text(cursor, "ULL");
}

/* ** The nodes, then the token programs and their instructions. */
static void tp_tables_emit_nodes(const tp_tables_out *out, uint32_t which, uint32_t pool_offset)
{
    const tp_tables_grammar *entry = &out->tables->grammars[which];
    tp_parser_cursor *cursor = out->cursor;
    tp_tables_strings strings = {out, which, pool_offset, 0};
    uint32_t i, k, instruction = 0;
    uint32_t bitmap_count = 0, kw_set_count = 0, kw_slot_count = 0;
    if (entry->nodes.count > 0) {
        tp_tables_text(cursor, "static const tp_ir ");
        tp_tables_name(out, which, "_ir[");
        tp_tables_u32(cursor, entry->nodes.count);
        tp_tables_text(cursor, "] = {\n");
        for (i = 0; i < entry->nodes.count; i++)
            tp_tables_emit_node(&strings, tp_tables_node(out->tables, which, i));
        tp_tables_text(cursor, "};\n");
    }
    if (entry->token_programs.count == 0)
        return;
    for (i = 0; i < entry->token_programs.count; i++) {
        const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
        for (k = 0; k < program->instruction_count; k++) {
            const tp_token_instruction *in = &program->instructions[k];
            if (tp_tables_token_has_bitmap(in->op) && in->data.bitmap != 0)
                bitmap_count++;
            else if (in->op == TP_TOK_NOT_KEYWORD && in->data.keywords != 0) {
                kw_set_count++;
                kw_slot_count += in->data.keywords->table_mask + 1u;
            }
        }
    }
    if (bitmap_count > 0) {
        tp_tables_text(cursor, "static const uint8_t ");
        tp_tables_name(out, which, "_token_bitmaps[] = {\n");
        for (i = 0; i < entry->token_programs.count; i++) {
            const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
            for (k = 0; k < program->instruction_count; k++) {
                const tp_token_instruction *in = &program->instructions[k];
                uint32_t b;
                if (!tp_tables_token_has_bitmap(in->op) || in->data.bitmap == 0)
                    continue;
                tp_tables_text(cursor, "    ");
                for (b = 0; b < 32u; b++) {
                    if (b > 0) tp_tables_byte(cursor, ',');
                    tp_tables_u32(cursor, in->data.bitmap[b]);
                }
                tp_tables_text(cursor, ",\n");
            }
        }
        tp_tables_text(cursor, "};\n");
    }
    if (kw_set_count > 0) {
        uint32_t slot_offset = 0;
        tp_tables_text(cursor, "static const uint32_t ");
        tp_tables_name(out, which, "_kw_slots[");
        tp_tables_u32(cursor, kw_slot_count);
        tp_tables_text(cursor, "] = {\n");
        for (i = 0; i < entry->token_programs.count; i++) {
            const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
            for (k = 0; k < program->instruction_count; k++) {
                const tp_token_instruction *in = &program->instructions[k];
                uint32_t s, cap;
                if (in->op != TP_TOK_NOT_KEYWORD || in->data.keywords == 0)
                    continue;
                cap = in->data.keywords->table_mask + 1u;
                tp_tables_text(cursor, "    ");
                for (s = 0; s < cap; s++) {
                    if (s > 0) tp_tables_byte(cursor, ',');
                    tp_tables_u32(cursor, in->data.keywords->slots[s]);
                }
                tp_tables_text(cursor, ",\n");
            }
        }
        tp_tables_text(cursor, "};\n");
        tp_tables_text(cursor, "static const tp_keyword_set ");
        tp_tables_name(out, which, "_kw_sets[");
        tp_tables_u32(cursor, kw_set_count);
        tp_tables_text(cursor, "] = {\n");
        for (i = 0; i < entry->token_programs.count; i++) {
            const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
            for (k = 0; k < program->instruction_count; k++) {
                const tp_token_instruction *in = &program->instructions[k];
                const tp_keyword_set *kw;
                uint32_t b;
                if (in->op != TP_TOK_NOT_KEYWORD || in->data.keywords == 0)
                    continue;
                kw = in->data.keywords;
                tp_tables_text(cursor, "    {.length_mask = ");
                tp_tables_u64(cursor, kw->length_mask);
                tp_tables_field(cursor, "max_length", kw->max_length);
                tp_tables_field(cursor, "table_mask", kw->table_mask);
                tp_tables_text(cursor, ", .first_bits = {");
                for (b = 0; b < 32u; b++) {
                    if (b > 0) tp_tables_byte(cursor, ',');
                    tp_tables_u32(cursor, kw->first_bits[b]);
                }
                tp_tables_text(cursor, "}");
                tp_tables_field(cursor, "has_empty", kw->has_empty);
                tp_tables_text(cursor, ", .slots = &");
                tp_tables_name(out, which, "_kw_slots[");
                tp_tables_u32(cursor, slot_offset);
                tp_tables_text(cursor, "]},\n");
                slot_offset += kw->table_mask + 1u;
            }
        }
        tp_tables_text(cursor, "};\n");
    }
    bitmap_count = 0;
    kw_set_count = 0;
    tp_tables_text(cursor, "static const tp_token_instruction ");
    tp_tables_name(out, which, "_token_code[] = {\n");
    for (i = 0; i < entry->token_programs.count; i++) {
        const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
        for (k = 0; k < program->instruction_count; k++) {
            const tp_token_instruction *in = &program->instructions[k];
            tp_tables_text(cursor, "    {.op = (tp_token_op)");
            tp_tables_u32(cursor, (uint32_t)in->op);
            tp_tables_node_field(out, "source", in->source);
            if (tp_tables_token_has_bitmap(in->op) && in->data.bitmap != 0) {
                tp_tables_text(cursor, ", .data = {.bitmap = &");
                tp_tables_name(out, which, "_token_bitmaps[");
                tp_tables_u32(cursor, bitmap_count * 32u);
                tp_tables_text(cursor, "]}");
                bitmap_count++;
            } else if (in->op == TP_TOK_NOT_KEYWORD && in->data.keywords != 0) {
                tp_tables_text(cursor, ", .data = {.keywords = &");
                tp_tables_name(out, which, "_kw_sets[");
                tp_tables_u32(cursor, kw_set_count);
                tp_tables_text(cursor, "]}");
                kw_set_count++;
            }
            tp_tables_field(cursor, "target", in->target);
            tp_tables_text(cursor, ", .op2 = (tp_token_op)");
            tp_tables_u32(cursor, (uint32_t)in->op2);
            tp_tables_field(cursor, "min", in->min);
            tp_tables_field(cursor, "max", in->max);
            tp_tables_text(cursor, "},\n");
        }
    }
    tp_tables_text(cursor, "};\n");
    tp_tables_text(cursor, "static const tp_token_program ");
    tp_tables_name(out, which, "_token_programs[");
    tp_tables_u32(cursor, entry->token_programs.count);
    tp_tables_text(cursor, "] = {\n");
    for (i = 0; i < entry->token_programs.count; i++) {
        const tp_token_program *program = (const tp_token_program *)entry->token_programs.items[i];
        tp_tables_text(cursor, "    {.instructions = ");
        if (program->instruction_count > 0)
            tp_tables_address_of(out, (tp_tables_address){"tp_token_instruction", which, "_token_code", instruction});
        else
            tp_tables_text(cursor, "0");
        tp_tables_field(cursor, "instruction_count", program->instruction_count);
        tp_tables_field(cursor, "instruction_capacity", program->instruction_count);
        tp_tables_field(cursor, "start_program", program->start_program);
        tp_tables_field(cursor, "ok", (uint32_t)program->ok);
        tp_tables_text(cursor, "},\n");
        instruction += program->instruction_count;
    }
    tp_tables_text(cursor, "};\n");
}

/* ** The token, rule, extras and lexical-goal tables and the two indexes. */
static void tp_tables_emit_definitions(const tp_tables_out *out, uint32_t which)
{
    const tinyparse_grammar *grammar = out->tables->grammars[which].grammar;
    tp_parser_cursor *cursor = out->cursor;
    uint32_t i;
    if (grammar->token_count > 0) {
        tp_tables_text(cursor, "static const tp_token_def ");
        tp_tables_name(out, which, "_tokens[");
        tp_tables_u32(cursor, grammar->token_count);
        tp_tables_text(cursor, "] = {\n");
        for (i = 0; i < grammar->token_count; i++) {
            tp_tables_text(cursor, "    {.symbol = ");
            tp_tables_u32(cursor, grammar->tokens[i].symbol);
            tp_tables_text(cursor, "u");
            tp_tables_node_field(out, "pattern", grammar->tokens[i].pattern);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (grammar->rule_count > 0) {
        tp_tables_text(cursor, "static const tp_rule_def ");
        tp_tables_name(out, which, "_rules[] = {\n");
        for (i = 0; i < grammar->rule_count; i++) {
            tp_tables_text(cursor, "    {.symbol = ");
            tp_tables_u32(cursor, grammar->rules[i].symbol);
            tp_tables_text(cursor, "u");
            tp_tables_field(cursor, "flags", grammar->rules[i].flags);
            tp_tables_field(cursor, "slot_count", grammar->rules[i].slot_count);
            tp_tables_node_field(out, "body", grammar->rules[i].body);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (grammar->extra_count > 0) {
        tp_tables_text(cursor, "static const tp_extra ");
        tp_tables_name(out, which, "_extras[] = {\n");
        for (i = 0; i < grammar->extra_count; i++) {
            tp_tables_text(cursor, "    {.token_symbol = ");
            tp_tables_u32(cursor, grammar->extras[i].token_symbol);
            tp_tables_text(cursor, "u, .policy = (tp_extra_policy)");
            tp_tables_u32(cursor, (uint32_t)grammar->extras[i].policy);
            tp_tables_text(cursor, ", .attach = (tp_extra_attach)");
            tp_tables_u32(cursor, (uint32_t)grammar->extras[i].attach);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (grammar->lex_goal_count > 0) {
        tp_tables_text(cursor, "static const tp_lex_goal ");
        tp_tables_name(out, which, "_lex_goals[] = {\n");
        for (i = 0; i < grammar->lex_goal_count; i++) {
            tp_tables_text(cursor, "    {.goal_symbol = ");
            tp_tables_u32(cursor, grammar->lex_goals[i].goal_symbol);
            tp_tables_text(cursor, "u, .trigger_symbol = ");
            tp_tables_u32(cursor, grammar->lex_goals[i].trigger_symbol);
            tp_tables_text(cursor, "u, .target_symbol = ");
            tp_tables_u32(cursor, grammar->lex_goals[i].target_symbol);
            tp_tables_text(cursor, "u, .is_parametrized = ");
            tp_tables_u32(cursor, grammar->lex_goals[i].is_parametrized);
            tp_tables_text(cursor, "u},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (grammar->token_index != 0 && grammar->token_index_size > 0) {
        tp_tables_text(cursor, "static tp_token_def *const ");
        tp_tables_name(out, which, "_token_index[] = {");
        for (i = 0; i < grammar->token_index_size; i++) {
            tp_tables_text(cursor, i % 4u == 0u ? "\n    " : " ");
            if (grammar->token_index[i] == 0)
                tp_tables_text(cursor, "0");
            else
                tp_tables_address_of(out, (tp_tables_address){"tp_token_def", which, "_tokens",
                                                              (uint32_t)(grammar->token_index[i] - grammar->tokens)});
            tp_tables_byte(cursor, ',');
        }
        tp_tables_text(cursor, "\n};\n");
    }
    if (grammar->hidden_index != 0 && grammar->hidden_index_size > 0) {
        tp_tables_text(cursor, "static const uint8_t ");
        tp_tables_name(out, which, "_hidden_index[] = {");
        for (i = 0; i < grammar->hidden_index_size; i++) {
            tp_tables_text(cursor, i % 24u == 0u ? "\n    " : " ");
            tp_tables_u32(cursor, grammar->hidden_index[i]);
            tp_tables_byte(cursor, ',');
        }
        tp_tables_text(cursor, "\n};\n");
    }
}

/* ** The program lowered for the start rule (tp_compile_program), which the VM
** runs and the generated parser's state carries. */
static void tp_tables_emit_program(const tp_tables_out *out, uint32_t which)
{
    const tp_program *program = out->tables->grammars[which].grammar->vm_program;
    tp_parser_cursor *cursor = out->cursor;
    uint32_t i;
    if (program == 0)
        return;
    if (program->instruction_count > 0) {
        tp_tables_text(cursor, "static const tp_instruction ");
        tp_tables_name(out, which, "_program_code[] = {\n");
        for (i = 0; i < program->instruction_count; i++) {
            const tp_instruction *in = &program->instructions[i];
            tp_tables_text(cursor, "    {.op = ");
            tp_tables_u32(cursor, (uint32_t)in->op);
            tp_tables_text(cursor, "u");
            tp_tables_node_field(out, "pattern", in->pattern);
            tp_tables_field(cursor, "target", in->target);
            tp_tables_text(cursor, ", .symbol = ");
            tp_tables_u32(cursor, in->symbol);
            tp_tables_text(cursor, "u");
            tp_tables_text(cursor, ", .aux = ");
            tp_tables_u32(cursor, in->aux);
            tp_tables_text(cursor, "u");
            tp_tables_text(cursor, ", .aux2 = ");
            tp_tables_u32(cursor, in->aux2);
            tp_tables_text(cursor, "u");
            tp_tables_field(cursor, "flags", (uint32_t)in->flags);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (program->choice_alt_count > 0) {
        tp_tables_text(cursor, "static const uint32_t ");
        tp_tables_name(out, which, "_program_choice_alts[] = {");
        for (i = 0; i < program->choice_alt_count; i++) {
            tp_tables_text(cursor, i % 12u == 0u ? "\n    " : " ");
            tp_tables_u32(cursor, program->choice_alts[i]);
            tp_tables_text(cursor, "u,");
        }
        tp_tables_text(cursor, "\n};\n");
        tp_tables_text(cursor, "static tp_ir *const ");
        tp_tables_name(out, which, "_program_choice_sources[] = {");
        for (i = 0; i < program->choice_alt_count; i++) {
            const tp_ir *src = program->choice_sources[i];
            tp_tables_text(cursor, i % 4u == 0u ? "\n    " : " ");
            if (src == 0)
                tp_tables_text(cursor, "0,");
            else {
                tp_tables_slot slot = tp_tables_lookup(out->tables, src);
                tp_tables_address_of(out, (tp_tables_address){"tp_ir", slot.grammar, "_ir", slot.index});
                tp_tables_byte(cursor, ',');
            }
        }
        tp_tables_text(cursor, "\n};\n");
    }
    if (program->choice_count > 0) {
        tp_tables_text(cursor, "static const tp_vm_choice ");
        tp_tables_name(out, which, "_program_choices[] = {\n");
        for (i = 0; i < program->choice_count; i++) {
            const tp_vm_choice *ch = &program->choices[i];
            tp_tables_text(cursor, "    {.count = ");
            tp_tables_u32(cursor, ch->count);
            tp_tables_text(cursor, "u");
            tp_tables_field(cursor, "alt_start", ch->alt_start);
            tp_tables_text(cursor, ", .eof_mask = ");
            tp_tables_u64(cursor, ch->eof_mask);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    tp_tables_text(cursor, "static const tp_program ");
    tp_tables_name(out, which, "_program = {.instructions = ");
    if (program->instruction_count > 0)
        tp_tables_address_of(out, (tp_tables_address){"tp_instruction", which, "_program_code", 0});
    else
        tp_tables_text(cursor, "0");
    tp_tables_field(cursor, "instruction_count", program->instruction_count);
    tp_tables_field(cursor, "instruction_capacity", program->instruction_count);
    if (program->choice_count > 0) {
        tp_tables_text(cursor, ", .choices = ");
        tp_tables_address_of(out, (tp_tables_address){"tp_vm_choice", which, "_program_choices", 0});
    }
    tp_tables_field(cursor, "choice_count", program->choice_count);
    tp_tables_field(cursor, "choice_capacity", program->choice_count);
    if (program->choice_alt_count > 0) {
        tp_tables_text(cursor, ", .choice_alts = ");
        tp_tables_address_of(out, (tp_tables_address){"uint32_t", which, "_program_choice_alts", 0});
        tp_tables_text(cursor, ", .choice_sources = (tp_ir **)");
        tp_tables_name(out, which, "_program_choice_sources");
    }
    tp_tables_field(cursor, "choice_alt_count", program->choice_alt_count);
    tp_tables_field(cursor, "choice_alt_capacity", program->choice_alt_count);
    tp_tables_field(cursor, "start_program", program->start_program);
    tp_tables_text(cursor, ", .grammar = &");
    tp_tables_name(out, which, "};\n");
}

/* ** A grammar's field that points at one of its tables: `, .NAME = (CAST)
** <base>_g<grammar>SUFFIX', emitted when the table has entries. */
typedef struct tp_tables_array {
    const char *name;
    const char *cast;
    const char *suffix;
    uint32_t    count;
} tp_tables_array;

static void tp_tables_array_field(const tp_tables_out *out, uint32_t which, tp_tables_array array)
{
    if (array.count == 0)
        return;
    tp_tables_text(out->cursor, ", .");
    tp_tables_text(out->cursor, array.name);
    tp_tables_text(out->cursor, " = (");
    tp_tables_text(out->cursor, array.cast);
    tp_tables_text(out->cursor, ")");
    tp_tables_name(out, which, array.suffix);
}

/* ** The grammar object itself. Its arena (and its interner's) is NULL: the
** engine reads the tables and never writes them. */
static void tp_tables_emit_grammar(const tp_tables_out *out, uint32_t which)
{
    const tinyparse_grammar *grammar = out->tables->grammars[which].grammar;
    tp_parser_cursor *cursor = out->cursor;
    tp_tables_text(cursor, "static const tinyparse_grammar ");
    tp_tables_name(out, which, " = {.interner = {.count = ");
    tp_tables_u32(cursor, grammar->interner.count);
    tp_tables_text(cursor, "u, .capacity = ");
    tp_tables_u32(cursor, grammar->interner.count);
    tp_tables_text(cursor, "u");
    if (grammar->interner.count > 0) {
        tp_tables_text(cursor, ", .names = (tinyparse_string *)");
        tp_tables_name(out, which, "_names");
    }
    tp_tables_text(cursor, "},\n    .name_symbol = ");
    tp_tables_u32(cursor, grammar->name_symbol);
    tp_tables_text(cursor, "u");
    tp_tables_array_field(out, which, (tp_tables_array){"tokens", "tp_token_def *", "_tokens", grammar->token_count});
    tp_tables_field(cursor, "token_count", grammar->token_count);
    tp_tables_array_field(out, which, (tp_tables_array){"rules", "tp_rule_def *", "_rules", grammar->rule_count});
    tp_tables_field(cursor, "rule_count", grammar->rule_count);
    tp_tables_array_field(out, which, (tp_tables_array){"extras", "tp_extra *", "_extras", grammar->extra_count});
    tp_tables_field(cursor, "extra_count", grammar->extra_count);
    tp_tables_array_field(out, which, (tp_tables_array){"lex_goals", "tp_lex_goal *", "_lex_goals", grammar->lex_goal_count});
    tp_tables_field(cursor, "lex_goal_count", grammar->lex_goal_count);
    tp_tables_field(cursor, "param_goal_count", grammar->param_goal_count);
    tp_tables_context_flags(cursor, &grammar->context_flags);
    tp_tables_text(cursor, ",\n    .start_symbol = ");
    tp_tables_u32(cursor, grammar->start_symbol);
    tp_tables_text(cursor, "u");
    if (grammar->vm_program != 0) {
        tp_tables_text(cursor, ", .vm_program = (tp_program *)&");
        tp_tables_name(out, which, "_program");
    }
    tp_tables_text(cursor, ", .vm_program_start = ");
    tp_tables_u32(cursor, grammar->vm_program_start);
    tp_tables_text(cursor, "u");
    tp_tables_array_field(out, which, (tp_tables_array){"token_index", "tp_token_def **", "_token_index", grammar->token_index != 0 ? grammar->token_index_size : 0});
    tp_tables_field(cursor, "token_index_size", grammar->token_index != 0 ? grammar->token_index_size : 0);
    tp_tables_array_field(out, which, (tp_tables_array){"hidden_index", "uint8_t *", "_hidden_index", grammar->hidden_index != 0 ? grammar->hidden_index_size : 0});
    tp_tables_field(cursor, "hidden_index_size", grammar->hidden_index != 0 ? grammar->hidden_index_size : 0);
    tp_tables_field(cursor, "hidden_index_built", grammar->hidden_index_built);
    tp_tables_field(cursor, "extras_lead_state", grammar->extras_lead_state);
    tp_tables_field(cursor, "extras_lead_open", grammar->extras_lead_open);
    tp_tables_set(cursor, "extras_lead", grammar->extras_lead);
    tp_tables_text(cursor, "};\n");
}

void tp_tables_emit(tp_parser_cursor *cursor, const char *prefix, const tp_tables *tables)
{
    tp_tables_out out;
    uint32_t which;
    out.cursor = cursor;
    out.base   = prefix != 0 ? prefix : "tp_parser";
    out.tables = tables;
    tp_tables_text(cursor,
        "/* The grammar as static tables in the engine's own layout (tp_grammar_freeze,\n"
        "** tp_tables_emit): every cache the engine fills while it parses is filled, the\n"
        "** grammar has no arena, and nothing is loaded, decoded or written at run time.\n"
        "** The generated functions navigate these tables by index. */\n");
    /* The enums the tables spell as numbers, as this tinyparse numbered them. */
    tp_tables_text(cursor, "_Static_assert(TP_OP_CONTEXT == ");
    tp_tables_u32(cursor, (uint32_t)TP_OP_CONTEXT);
    tp_tables_text(cursor, " && TP_TOK_MATCH == ");
    tp_tables_u32(cursor, (uint32_t)TP_TOK_MATCH);
    tp_tables_text(cursor, " && TP_VM_CONTEXT_TEST == ");
    tp_tables_u32(cursor, (uint32_t)TP_VM_CONTEXT_TEST);
    tp_tables_text(cursor, " && TP_EXTRA_ERROR == ");
    tp_tables_u32(cursor, (uint32_t)TP_EXTRA_ERROR);
    tp_tables_text(cursor, " && TP_EXTRA_ATTACH_LEADING == ");
    tp_tables_u32(cursor, (uint32_t)TP_EXTRA_ATTACH_LEADING);
    tp_tables_text(cursor, ", \"the grammar tables were generated by another tinyparse\");\n");
    for (which = 0; which < tables->grammar_count; which++)
        tp_tables_declare(&out, which);
    for (which = tables->grammar_count; which > 0; which--) {
        uint32_t pool_offset;
        tp_tables_emit_pool(&out, which - 1);
        pool_offset = tp_tables_emit_names(&out, which - 1);
        tp_tables_emit_children(&out, which - 1);
        tp_tables_emit_nodes(&out, which - 1, pool_offset);
        tp_tables_emit_definitions(&out, which - 1);
        tp_tables_emit_program(&out, which - 1);
        tp_tables_emit_grammar(&out, which - 1);
    }
    tp_tables_byte(cursor, '\n');
}

/* ** Emit minimal static const metadata for a self-contained stackless parser
** that never dereferences grammar->rules, grammar->tokens, grammar->lex_goals,
** grammar->vm_program, or any tp_ir at runtime. Keeps only the symbol interner,
** extras policy table + lead-byte bitset, name_symbol, and start_symbol. */
void tp_tables_emit_minimal(tp_parser_cursor *cursor, const char *prefix,
                            const tinyparse_grammar *grammar)
{
    tp_tables_out out;
    uint32_t i, written = 0, offset = 0;
    int any_name = 0;

    out.cursor = cursor;
    out.base   = prefix != 0 ? prefix : "tp_parser";
    out.tables = 0;

    tp_tables_text(cursor,
        "/* Minimal static grammar metadata (tp_tables_emit_minimal): all rule,\n"
        "** token, choice-first, and lexical-goal logic is compiled into the C code\n"
        "** below, so only symbol names, extras policies, and lead-byte bitsets live\n"
        "** in static data. */\n");
    tp_tables_text(cursor, "_Static_assert(TP_EXTRA_ERROR == ");
    tp_tables_u32(cursor, (uint32_t)TP_EXTRA_ERROR);
    tp_tables_text(cursor, " && TP_EXTRA_ATTACH_LEADING == ");
    tp_tables_u32(cursor, (uint32_t)TP_EXTRA_ATTACH_LEADING);
    tp_tables_text(cursor, ", \"the grammar tables were generated by another tinyparse\");\n");

    for (i = 0; i < grammar->interner.count; i++) {
        if (grammar->interner.names[i].pointer != 0 &&
            grammar->interner.names[i].length > 0) {
            any_name = 1;
            break;
        }
    }
    if (any_name) {
        tp_tables_text(cursor, "static const uint8_t ");
        tp_tables_name(&out, 0, "_text[] = {");
        for (i = 0; i < grammar->interner.count; i++)
            tp_tables_pool(cursor, grammar->interner.names[i], &written);
        tp_tables_text(cursor, "\n    0\n};\n");
    }
    if (grammar->interner.count > 0) {
        tp_tables_text(cursor, "static const tinyparse_string ");
        tp_tables_name(&out, 0, "_names[] = {\n");
        for (i = 0; i < grammar->interner.count; i++) {
            tinyparse_string name = grammar->interner.names[i];
            tp_tables_text(cursor, "    {");
            if (name.pointer == 0 || name.length == 0)
                tp_tables_text(cursor, "0");
            else {
                tp_tables_name(&out, 0, "_text + ");
                tp_tables_u32(cursor, offset);
                offset += name.length;
            }
            tp_tables_text(cursor, ", ");
            tp_tables_u32(cursor, name.length);
            tp_tables_text(cursor, "u},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    if (grammar->extra_count > 0) {
        tp_tables_text(cursor, "static const tp_extra ");
        tp_tables_name(&out, 0, "_extras[] = {\n");
        for (i = 0; i < grammar->extra_count; i++) {
            tp_tables_text(cursor, "    {.token_symbol = ");
            tp_tables_u32(cursor, grammar->extras[i].token_symbol);
            tp_tables_text(cursor, "u, .policy = (tp_extra_policy)");
            tp_tables_u32(cursor, (uint32_t)grammar->extras[i].policy);
            tp_tables_text(cursor, ", .attach = (tp_extra_attach)");
            tp_tables_u32(cursor, (uint32_t)grammar->extras[i].attach);
            tp_tables_text(cursor, "},\n");
        }
        tp_tables_text(cursor, "};\n");
    }
    tp_tables_text(cursor, "static const tinyparse_grammar ");
    tp_tables_name(&out, 0, " = {.interner = {.count = ");
    tp_tables_u32(cursor, grammar->interner.count);
    tp_tables_text(cursor, "u, .capacity = ");
    tp_tables_u32(cursor, grammar->interner.count);
    tp_tables_text(cursor, "u");
    if (grammar->interner.count > 0) {
        tp_tables_text(cursor, ", .names = (tinyparse_string *)");
        tp_tables_name(&out, 0, "_names");
    }
    tp_tables_text(cursor, "},\n    .name_symbol = ");
    tp_tables_u32(cursor, grammar->name_symbol);
    tp_tables_text(cursor, "u");
    tp_tables_array_field(&out, 0, (tp_tables_array){"extras", "tp_extra *", "_extras", grammar->extra_count});
    tp_tables_field(cursor, "extra_count", grammar->extra_count);
    tp_tables_context_flags(cursor, &grammar->context_flags);
    tp_tables_text(cursor, ",\n    .start_symbol = ");
    tp_tables_u32(cursor, grammar->start_symbol);
    tp_tables_text(cursor, "u, .vm_program_start = ");
    tp_tables_u32(cursor, TP_NO_SYMBOL);
    tp_tables_text(cursor, "u");
    tp_tables_field(cursor, "extras_lead_state", grammar->extras_lead_state);
    tp_tables_field(cursor, "extras_lead_open", grammar->extras_lead_open);
    tp_tables_set(cursor, "extras_lead", grammar->extras_lead);
    tp_tables_text(cursor, "};\n\n");
}
