/*
** emitgo.c -- zero-FFI Go AOT parser backend for tinyparse.
**
** Consumes the shared Tier 1 grammar analyses from plan.c and emits a single
** self-contained pure-Go source file with zero cgo/FFI and zero external
** dependencies. All runtime state lives in flat primitive slices ([]int32 CST
** nodes at 8 ints/node, flat frame/save/sink/held slices). Control flow uses
** per-rule Go functions with function-local labels and a thin outer switch
** trampoline so deeply nested input uses O(1) Go call stack.
**
** Freestanding C11: no libc headers, no static mutables, arena-allocated,
** at most three parameters per function.
*/
#include "internal.h"

/* ** Fixed limits and sentinels for the Go emitter. */
enum {
    TP_GO_MAX_CHOICE_ALTS = 64,
    TP_GO_MAX_DIGITS = 16,
    TP_GO_MAX_HEX = 16
};

/* ** Two-pass text cursor (measure when bytes == NULL, fill otherwise). */
typedef struct tp_go_cursor {
    char    *bytes;
    uint32_t length;
} tp_go_cursor;

/* ** Deduplicated 256-byte lookup table (byte classes). */
typedef struct tp_go_class_table {
    uint8_t bytes[256];
} tp_go_class_table;

/* ** Deduplicated 32-byte FIRST bitmask. */
typedef struct tp_go_first_mask {
    uint8_t bits[32];
} tp_go_first_mask;

/* ** Deduplicated 256-entry choice dispatch table (1, 2, 4, or 8 bytes/entry). */
typedef struct tp_go_choice_table {
    uint8_t  width;
    uint64_t entries[256];
} tp_go_choice_table;

/* ** Reachable rules and tokens for one grammar. */
typedef struct tp_go_reach {
    uint32_t                *rule_symbols;
    uint32_t                 rule_count;
    uint32_t                *token_symbols;
    uint32_t                 token_count;
    const tinyparse_grammar *grammar;
} tp_go_reach;

/* ** Registered recover IR node for static recoverSpecs table emission. */
typedef struct tp_go_recover_entry {
    const tp_ir *ir;
    uint32_t     kind_symbol;
} tp_go_recover_entry;

/* ** Unified symbol table shared across the host grammar and all embedded
** grammars (so spliced subtrees emit unified symbol IDs directly with zero
** runtime re-interning). */
typedef struct tp_go_symtab {
    tinyparse_string *names;
    uint32_t          count;
    uint32_t          capacity;
    uint32_t          injection_symbol;
} tp_go_symtab;

typedef struct tp_go_unit tp_go_unit;

/* ** Precomputed analysis & constant pools shared across all grammar units. */
typedef struct tp_go_plan {
    tp_arena                *arena;
    int                      library_mode;
    tinyparse_string         package_name;

    tp_go_symtab             symtab;

    tp_go_class_table       *classes;
    uint32_t                 class_count;
    uint32_t                 class_capacity;

    tp_go_first_mask        *masks;
    uint32_t                 mask_count;
    uint32_t                 mask_capacity;

    tp_go_choice_table      *choices;
    uint32_t                 choice_count;
    uint32_t                 choice_capacity;

    tp_go_recover_entry     *recovers;
    uint32_t                 recover_count;
    uint32_t                 recover_capacity;

    tp_go_unit              *units;
    uint32_t                 unit_count;
    uint32_t                 unit_capacity;

    int                      uses_recover;
    int                      uses_slots;
    int                      has_class_name;
    int                      has_inject;
    int                      uses_bits_pkg;
    uint32_t                 max_param_goals;
} tp_go_plan;

/* ** Per-grammar compiled unit (unit 0 = host grammar, 1..N = embedded grammars). */
struct tp_go_unit {
    uint32_t                 unit_id;
    const tinyparse_grammar *grammar;
    uint32_t                 start_symbol;
    uint32_t                *sym_map; /* local grammar symbol -> unified symbol */

    tp_go_reach              reach;

    tp_extras_plan           extras;
    uint32_t                 extras_lead_mask_id;
    uint32_t                 space_fast_class_id;
    uint32_t                 space_rest_class_id;
    int                      fast_peek_eligible;

    tp_ladder_set            ladders;
    tp_tail_plan            *tail_plans;      /* indexed by grammar rule index */
    uint32_t                *rule_resumes;    /* indexed by reach.rule_symbols index */
    uint32_t                *ladder_resumes;  /* indexed by ladder index */

    int                      uses_recover;
    int                      uses_slots;
    int                      has_leading_trivia;
    uint32_t                 param_goal_count;
};

/* ** Mutable emission context passed across codegen helpers. */
typedef struct tp_go_emit {
    tp_go_cursor *cursor;
    tp_go_plan   *plan;
    tp_go_unit   *unit;
    uint32_t      label_counter;
    uint32_t      resume_pc;
    int           at_rule_root;
    int           collecting_tables;
} tp_go_emit;

/* ** Site descriptor for emitting a rule-level IR node. */
typedef struct tp_go_ir_site {
    const tp_ir *ir;
    uint32_t     field_symbol;
    uint32_t     alias_symbol;
} tp_go_ir_site;

/* ** Site descriptor for emitting a rule call. */
typedef struct tp_go_call_site {
    uint32_t rule_symbol;
    uint32_t field_symbol;
    uint32_t alias_symbol;
} tp_go_call_site;

/* ** Site descriptor for emitting a token/lex IR pattern. */
typedef struct tp_go_lex_site {
    const tp_ir *ir;
    const char  *cursor_var;
    const char  *fail_label;
    int         *fail_used;
    const char  *param_var;
} tp_go_lex_site;

/* ====================================================================== */
/* Text cursor helpers.                                                   */
/* ====================================================================== */

static void tp_go_byte(tp_go_cursor *cursor, char value)
{
    if (cursor->bytes != 0)
        cursor->bytes[cursor->length] = value;
    cursor->length++;
}

static void tp_go_text(tp_go_cursor *cursor, const char *text)
{
    while (*text != '\0')
        tp_go_byte(cursor, *text++);
}

static void tp_go_u32(tp_go_cursor *cursor, uint32_t value);

/* ** Emit the statement a `with' or `without' context form opens with: set or
** clear its flag's bit in the parser's context word. */
static void tp_go_context_change(tp_go_cursor *cursor, const tp_ir *ir)
{
    tp_go_text(cursor, ir->max == TP_CONTEXT_WITH ? "\tp.context |= " : "\tp.context &^= ");
    tp_go_u32(cursor, ir->min);
    tp_go_text(cursor, "\n");
}

/* ** Emit the test an `if' or `unless' context form opens with: when the flag is
** not as the form requires, fail and skip the child to the label `ctxDone_N'
** the caller emits after it. */
static void tp_go_context_test(tp_go_cursor *cursor, const tp_ir *ir, uint32_t label)
{
    tp_go_text(cursor, "\tif p.context&");
    tp_go_u32(cursor, ir->min);
    tp_go_text(cursor, ir->max == TP_CONTEXT_IF ? " == 0 {\n" : " != 0 {\n");
    tp_go_text(cursor, "\t\tsig = sigFail\n\t\tgoto ctxDone_");
    tp_go_u32(cursor, label);
    tp_go_text(cursor, "\n\t}\n");
}

static void tp_go_u32(tp_go_cursor *cursor, uint32_t value)
{
    char     digits[TP_GO_MAX_DIGITS];
    uint32_t count = 0;

    if (value == 0u) {
        tp_go_byte(cursor, '0');
        return;
    }
    while (value > 0u && count < TP_GO_MAX_DIGITS) {
        digits[count++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (count > 0u)
        tp_go_byte(cursor, digits[--count]);
}

static void tp_go_u64_hex(tp_go_cursor *cursor, uint64_t value)
{
    static const char hex_digits[] = "0123456789abcdef";
    char     digits[TP_GO_MAX_HEX];
    uint32_t count = 0;

    tp_go_text(cursor, "0x");
    if (value == 0ULL) {
        tp_go_byte(cursor, '0');
        return;
    }
    while (value > 0ULL && count < TP_GO_MAX_HEX) {
        digits[count++] = hex_digits[value & 0xFULL];
        value >>= 4;
    }
    while (count > 0u)
        tp_go_byte(cursor, digits[--count]);
}

static void tp_go_symbol(tp_go_cursor *cursor, uint32_t symbol)
{
    if (symbol == TP_NO_SYMBOL)
        tp_go_text(cursor, "noSym");
    else
        tp_go_u32(cursor, symbol);
}

static void tp_go_string_literal(tp_go_cursor *cursor, tinyparse_string text)
{
    static const char hex_digits[] = "0123456789abcdef";
    uint32_t index;

    tp_go_byte(cursor, '"');
    for (index = 0u; index < text.length; index++) {
        uint8_t byte_value = text.pointer[index];
        if (byte_value == '\\') {
            tp_go_text(cursor, "\\\\");
        } else if (byte_value == '"') {
            tp_go_text(cursor, "\\\"");
        } else if (byte_value == '\n') {
            tp_go_text(cursor, "\\n");
        } else if (byte_value == '\r') {
            tp_go_text(cursor, "\\r");
        } else if (byte_value == '\t') {
            tp_go_text(cursor, "\\t");
        } else if (byte_value >= 0x20u && byte_value <= 0x7Eu) {
            tp_go_byte(cursor, (char)byte_value);
        } else {
            tp_go_text(cursor, "\\x");
            tp_go_byte(cursor, hex_digits[(byte_value >> 4) & 0xFu]);
            tp_go_byte(cursor, hex_digits[byte_value & 0xFu]);
        }
    }
    tp_go_byte(cursor, '"');
}

static void tp_go_package_slug(tp_go_cursor *cursor, tinyparse_string name)
{
    uint32_t index;
    int      wrote = 0;

    for (index = 0u; index < name.length; index++) {
        uint8_t byte_value = name.pointer[index];
        if (byte_value >= 'A' && byte_value <= 'Z')
            byte_value = (uint8_t)(byte_value - 'A' + 'a');
        if ((byte_value >= 'a' && byte_value <= 'z') ||
            (wrote && byte_value >= '0' && byte_value <= '9') ||
            (wrote && byte_value == '_')) {
            tp_go_byte(cursor, (char)byte_value);
            wrote = 1;
        }
    }
    if (!wrote)
        tp_go_text(cursor, "parser");
}

/* ====================================================================== */
/* Grammar lookup helpers.                                                */
/* ====================================================================== */

static uint32_t tp_go_rule_index(const tinyparse_grammar *grammar,
                                 uint32_t symbol)
{
    uint32_t index;
    for (index = 0u; index < grammar->rule_count; index++)
        if (grammar->rules[index].symbol == symbol)
            return index;
    return TP_NO_INDEX;
}

static uint32_t tp_go_token_index(const tinyparse_grammar *grammar,
                                  uint32_t symbol)
{
    uint32_t index;
    for (index = 0u; index < grammar->token_count; index++)
        if (grammar->tokens[index].symbol == symbol)
            return index;
    return TP_NO_INDEX;
}

static int tp_go_is_rule(const tinyparse_grammar *grammar, uint32_t symbol)
{
    return tp_go_rule_index(grammar, symbol) != TP_NO_INDEX;
}

static int tp_go_is_token(const tinyparse_grammar *grammar, uint32_t symbol)
{
    return tp_go_token_index(grammar, symbol) != TP_NO_INDEX;
}

static int tp_go_bytes_equal(const uint8_t *left, const uint8_t *right,
                             uint32_t length)
{
    uint32_t index;
    for (index = 0u; index < length; index++)
        if (left[index] != right[index])
            return 0;
    return 1;
}

static int tp_go_subtree_has_ref(const tp_ir *ir)
{
    uint32_t index;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF || ir->op == TP_OP_INJECT ||
        ir->op == TP_OP_DEFERRED_SLOT || ir->op == TP_OP_DEFER ||
        ir->op == TP_OP_PARSE_DEFERRED)
        return 1;
    for (index = 0u; index < ir->child_count; index++)
        if (tp_go_subtree_has_ref(ir->children[index]))
            return 1;
    return 0;
}

static int tp_go_subtree_has_rule_ref(const tinyparse_grammar *grammar,
                                      const tp_ir *ir)
{
    uint32_t index;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF)
        return tp_go_is_rule(grammar, ir->symbol);
    if (ir->op == TP_OP_PARSE_DEFERRED)
        return 1;
    for (index = 0u; index < ir->child_count; index++)
        if (tp_go_subtree_has_rule_ref(grammar, ir->children[index]))
            return 1;
    return 0;
}

/* ====================================================================== */
/* Constant pool interning (classes, FIRST masks, choice tables, recover).*/
/* ====================================================================== */

static uint32_t tp_go_intern_byte_table(tp_go_plan *plan, const uint8_t *table)
{
    uint32_t index;
    for (index = 0u; index < plan->class_count; index++)
        if (tp_go_bytes_equal(plan->classes[index].bytes, table, 256u))
            return index;
    if (plan->class_count == plan->class_capacity) {
        uint32_t new_cap = plan->class_capacity == 0u ? 16u : plan->class_capacity * 2u;
        tp_go_class_table *grown = (tp_go_class_table *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (index = 0u; index < plan->class_count; index++)
            grown[index] = plan->classes[index];
        plan->classes = grown;
        plan->class_capacity = new_cap;
    }
    for (index = 0u; index < 256u; index++)
        plan->classes[plan->class_count].bytes[index] = table[index] ? 1u : 0u;
    return plan->class_count++;
}

static uint32_t tp_go_intern_class(tp_go_plan *plan, const tp_class *cls)
{
    uint8_t  table[256];
    uint32_t byte_value;
    for (byte_value = 0u; byte_value < 256u; byte_value++) {
        uint8_t bit = (uint8_t)((cls->bits[byte_value >> 3] >> (byte_value & 7u)) & 1u);
        table[byte_value] = cls->negated ? (uint8_t)(bit == 0u) : bit;
    }
    return tp_go_intern_byte_table(plan, table);
}

static uint32_t tp_go_intern_mask(tp_go_plan *plan, const uint8_t *bits)
{
    uint32_t index;
    for (index = 0u; index < plan->mask_count; index++)
        if (tp_go_bytes_equal(plan->masks[index].bits, bits, 32u))
            return index;
    if (plan->mask_count == plan->mask_capacity) {
        uint32_t new_cap = plan->mask_capacity == 0u ? 16u : plan->mask_capacity * 2u;
        tp_go_first_mask *grown = (tp_go_first_mask *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (index = 0u; index < plan->mask_count; index++)
            grown[index] = plan->masks[index];
        plan->masks = grown;
        plan->mask_capacity = new_cap;
    }
    for (index = 0u; index < 32u; index++)
        plan->masks[plan->mask_count].bits[index] = bits[index];
    return plan->mask_count++;
}

static uint32_t tp_go_intern_choice_table(tp_go_plan *plan,
                                          const tp_choice_plan *choice)
{
    uint32_t index;
    uint32_t byte_value;

    for (index = 0u; index < plan->choice_count; index++) {
        int equal = (plan->choices[index].width == choice->width);
        if (equal) {
            for (byte_value = 0u; byte_value < 256u; byte_value++) {
                if (plan->choices[index].entries[byte_value] != choice->entries[byte_value]) {
                    equal = 0;
                    break;
                }
            }
        }
        if (equal)
            return index;
    }
    if (plan->choice_count == plan->choice_capacity) {
        uint32_t new_cap = plan->choice_capacity == 0u ? 16u : plan->choice_capacity * 2u;
        tp_go_choice_table *grown = (tp_go_choice_table *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (index = 0u; index < plan->choice_count; index++)
            grown[index] = plan->choices[index];
        plan->choices = grown;
        plan->choice_capacity = new_cap;
    }
    plan->choices[plan->choice_count].width = choice->width;
    for (byte_value = 0u; byte_value < 256u; byte_value++)
        plan->choices[plan->choice_count].entries[byte_value] = choice->entries[byte_value];
    plan->uses_bits_pkg = 1;
    return plan->choice_count++;
}

static uint32_t tp_go_symtab_intern(tp_go_plan *plan, tinyparse_string name)
{
    uint32_t index;
    for (index = 0u; index < plan->symtab.count; index++) {
        tinyparse_string existing = plan->symtab.names[index];
        if (existing.length == name.length &&
            tp_go_bytes_equal(existing.pointer, name.pointer, name.length))
            return index;
    }
    if (plan->symtab.count == plan->symtab.capacity) {
        uint32_t new_cap = plan->symtab.capacity == 0u ? 64u : plan->symtab.capacity * 2u;
        tinyparse_string *grown = (tinyparse_string *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_SYMBOL;
        for (index = 0u; index < plan->symtab.count; index++)
            grown[index] = plan->symtab.names[index];
        plan->symtab.names = grown;
        plan->symtab.capacity = new_cap;
    }
    plan->symtab.names[plan->symtab.count] = name;
    return plan->symtab.count++;
}

static uint32_t tp_go_map_sym(const tp_go_unit *unit, uint32_t local_symbol)
{
    if (local_symbol == TP_NO_SYMBOL)
        return TP_NO_SYMBOL;
    if (local_symbol < unit->grammar->interner.count)
        return unit->sym_map[local_symbol];
    return TP_NO_SYMBOL;
}

static void tp_go_unit_sym(tp_go_emit *emit, uint32_t local_symbol)
{
    tp_go_symbol(emit->cursor, tp_go_map_sym(emit->unit, local_symbol));
}

static void tp_go_unit_prefix(tp_go_emit *emit)
{
    tp_go_byte(emit->cursor, 'g');
    tp_go_u32(emit->cursor, emit->unit->unit_id);
    tp_go_byte(emit->cursor, '_');
}

static uint32_t tp_go_find_unit(const tp_go_plan *plan,
                                const tinyparse_grammar *grammar)
{
    uint32_t index;
    for (index = 0u; index < plan->unit_count; index++)
        if (plan->units[index].grammar == grammar)
            return index;
    return TP_NO_INDEX;
}

static uint32_t tp_go_register_unit(tp_go_plan *plan,
                                    const tinyparse_grammar *grammar)
{
    uint32_t existing;
    uint32_t index;
    tp_go_unit *unit;

    if (grammar == 0)
        return TP_NO_INDEX;
    existing = tp_go_find_unit(plan, grammar);
    if (existing != TP_NO_INDEX)
        return existing;
    if (plan->unit_count == plan->unit_capacity) {
        uint32_t new_cap = plan->unit_capacity == 0u ? 4u : plan->unit_capacity * 2u;
        tp_go_unit *grown = (tp_go_unit *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (index = 0u; index < plan->unit_count; index++)
            grown[index] = plan->units[index];
        plan->units = grown;
        plan->unit_capacity = new_cap;
    }
    unit = &plan->units[plan->unit_count];
    {
        uint8_t *raw = (uint8_t *)unit;
        uint32_t k;
        for (k = 0u; k < (uint32_t)sizeof *unit; k++)
            raw[k] = 0u;
    }
    unit->unit_id = plan->unit_count;
    unit->grammar = grammar;
    unit->start_symbol = grammar->start_symbol;
    unit->extras_lead_mask_id = TP_NO_INDEX;
    unit->space_fast_class_id = TP_NO_INDEX;
    unit->space_rest_class_id = TP_NO_INDEX;
    unit->sym_map = (uint32_t *)tp_alloc(
        plan->arena, (grammar->interner.count + 1u) * (uint32_t)sizeof(uint32_t));
    if (unit->sym_map == 0)
        return TP_NO_INDEX;
    for (index = 0u; index < grammar->interner.count; index++) {
        uint32_t mapped = tp_go_symtab_intern(plan, grammar->interner.names[index]);
        if (mapped == TP_NO_SYMBOL)
            return TP_NO_INDEX;
        unit->sym_map[index] = mapped;
    }
    return plan->unit_count++;
}

static uint32_t tp_go_param_template_rule(const tinyparse_grammar *grammar,
                                          uint32_t compact_goal)
{
    uint32_t index;
    uint32_t compact = 0u;
    if (compact_goal == TP_NO_INDEX)
        return TP_NO_INDEX;
    for (index = 0u; index < grammar->lex_goal_count; index++) {
        if (!grammar->lex_goals[index].is_parametrized)
            continue;
        if (compact == compact_goal)
            return grammar->lex_goals[index].template_rule_index;
        compact++;
    }
    return TP_NO_INDEX;
}

static uint32_t tp_go_intern_recover(tp_go_plan *plan, const tp_go_unit *unit,
                                     const tp_ir *ir)
{
    uint32_t index;
    for (index = 0u; index < plan->recover_count; index++)
        if (plan->recovers[index].ir == ir)
            return index;
    if (plan->recover_count == plan->recover_capacity) {
        uint32_t new_cap = plan->recover_capacity == 0u ? 8u : plan->recover_capacity * 2u;
        tp_go_recover_entry *grown = (tp_go_recover_entry *)tp_alloc(
            plan->arena, new_cap * (uint32_t)sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (index = 0u; index < plan->recover_count; index++)
            grown[index] = plan->recovers[index];
        plan->recovers = grown;
        plan->recover_capacity = new_cap;
    }
    plan->recovers[plan->recover_count].ir = ir;
    plan->recovers[plan->recover_count].kind_symbol = tp_go_map_sym(unit, ir->symbol);
    return plan->recover_count++;
}

/* ====================================================================== */
/* Reachability walk.                                                     */
/* ====================================================================== */

static int tp_go_reach_has(const uint32_t *set, uint32_t count, uint32_t symbol)
{
    uint32_t index;
    for (index = 0u; index < count; index++)
        if (set[index] == symbol)
            return 1;
    return 0;
}

static void tp_go_reach_ir(tp_go_reach *reach, const tp_ir *ir);

static void tp_go_reach_token(tp_go_reach *reach, uint32_t symbol)
{
    uint32_t index;
    if (tp_go_reach_has(reach->token_symbols, reach->token_count, symbol))
        return;
    index = tp_go_token_index(reach->grammar, symbol);
    if (index == TP_NO_INDEX)
        return;
    reach->token_symbols[reach->token_count++] = symbol;
    tp_go_reach_ir(reach, reach->grammar->tokens[index].pattern);
}

static void tp_go_reach_rule(tp_go_reach *reach, uint32_t symbol)
{
    uint32_t index;
    if (tp_go_reach_has(reach->rule_symbols, reach->rule_count, symbol))
        return;
    index = tp_go_rule_index(reach->grammar, symbol);
    if (index == TP_NO_INDEX)
        return;
    reach->rule_symbols[reach->rule_count++] = symbol;
    tp_go_reach_ir(reach, reach->grammar->rules[index].body);
}

static void tp_go_reach_ir(tp_go_reach *reach, const tp_ir *ir)
{
    uint32_t index;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_REF) {
        if (tp_go_is_rule(reach->grammar, ir->symbol))
            tp_go_reach_rule(reach, ir->symbol);
        else if (tp_go_is_token(reach->grammar, ir->symbol))
            tp_go_reach_token(reach, ir->symbol);
    } else if (ir->op == TP_OP_PARSE_DEFERRED) {
        if (ir->min != TP_NO_INDEX && ir->min < reach->grammar->rule_count)
            tp_go_reach_rule(reach, reach->grammar->rules[ir->min].symbol);
    }
    for (index = 0u; index < ir->child_count; index++)
        tp_go_reach_ir(reach, ir->children[index]);
}

static void tp_go_scan_features(tp_go_plan *plan, tp_go_unit *unit,
                                const tp_ir *ir)
{
    uint32_t index;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_RECOVER) {
        unit->uses_recover = 1;
        plan->uses_recover = 1;
        tp_go_intern_recover(plan, unit, ir);
    } else if (ir->op == TP_OP_DEFERRED_SLOT || ir->op == TP_OP_DEFER ||
               ir->op == TP_OP_PARSE_DEFERRED) {
        unit->uses_slots = 1;
        plan->uses_slots = 1;
    } else if (ir->op == TP_OP_CLASS_NAME) {
        plan->has_class_name = 1;
    } else if (ir->op == TP_OP_INJECT) {
        plan->has_inject = 1;
        if (ir->embedded_grammar != 0)
            tp_go_register_unit(plan, ir->embedded_grammar);
    }
    for (index = 0u; index < ir->child_count; index++)
        tp_go_scan_features(plan, unit, ir->children[index]);
}

static int tp_go_find_ladder_entry(const tp_go_unit *unit, uint32_t symbol,
                                   uint32_t *out_step)
{
    uint32_t ladder_index;
    uint32_t step_index;
    for (ladder_index = 0u; ladder_index < unit->ladders.count; ladder_index++) {
        const tp_ladder *ladder = &unit->ladders.ladders[ladder_index];
        for (step_index = 0u; step_index < ladder->length; step_index++) {
            if (ladder->steps[step_index].symbol == symbol) {
                *out_step = step_index;
                return (int)ladder_index;
            }
        }
    }
    return -1;
}

/* ====================================================================== */
/* Token / lexical pattern compiler (pure structured Go).                 */
/* ====================================================================== */

static void tp_go_make_name(char *buffer, const char *stem, uint32_t number)
{
    tp_go_cursor local;
    local.bytes = buffer;
    local.length = 0u;
    tp_go_text(&local, stem);
    tp_go_u32(&local, number);
    buffer[local.length] = '\0';
}

static void tp_go_emit_fail_jump(tp_go_emit *emit, const tp_go_lex_site *site)
{
    *site->fail_used = 1;
    tp_go_text(emit->cursor, "goto ");
    tp_go_text(emit->cursor, site->fail_label);
}

static void tp_go_emit_lex_ir(tp_go_emit *emit, tp_go_lex_site site);

static void tp_go_emit_lex_repeat_choice(tp_go_emit *emit, tp_go_lex_site site,
                                         const tp_lex_choice_split *split)
{
    tp_go_cursor *cursor = emit->cursor;
    const tp_ir  *ir = site.ir;
    const tp_ir  *body = ir->children[0];
    uint32_t      fast_id = tp_go_intern_byte_table(emit->plan, split->fast_bytes);
    uint32_t      my = emit->label_counter++;
    uint32_t      alt;

    tp_go_text(cursor, "\t{\n\t\tcnt_");
    tp_go_u32(cursor, my);
    tp_go_text(cursor, " := 0\n\t\tfor {\n");
    if (ir->max != 0u) {
        tp_go_text(cursor, "\t\t\tif cnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " >= ");
        tp_go_u32(cursor, ir->max);
        tp_go_text(cursor, " {\n\t\t\t\tbreak\n\t\t\t}\n");
    }
    tp_go_text(cursor, "\t\t\tif ");
    tp_go_text(cursor, site.cursor_var);
    tp_go_text(cursor, " < len(input) && tpClass_");
    tp_go_u32(cursor, fast_id);
    tp_go_text(cursor, "[input[");
    tp_go_text(cursor, site.cursor_var);
    tp_go_text(cursor, "]] != 0 {\n");
    if (ir->max == 0u) {
        tp_go_text(cursor, "\t\t\t\ts0_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "\n\t\t\t\tfor ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " < len(input) && tpClass_");
        tp_go_u32(cursor, fast_id);
        tp_go_text(cursor, "[input[");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "]] != 0 {\n\t\t\t\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "++\n\t\t\t\t}\n\t\t\t\tcnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " += ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " - s0_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t\t\tcontinue\n\t\t\t}\n");
    } else {
        tp_go_text(cursor, "\t\t\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "++\n\t\t\t\tcnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "++\n\t\t\t\tcontinue\n\t\t\t}\n");
    }
    if (split->lead_count < body->child_count) {
        if (split->rest_closed) {
            uint32_t rest_id = tp_go_intern_byte_table(emit->plan, split->rest_bytes);
            tp_go_text(cursor, "\t\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " >= len(input) || tpClass_");
            tp_go_u32(cursor, rest_id);
            tp_go_text(cursor, "[input[");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "]] == 0 {\n\t\t\t\tbreak\n\t\t\t}\n");
        }
        tp_go_text(cursor, "\t\t\tsav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "\n\t\t\tok_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := false\n");
        for (alt = split->lead_count; alt < body->child_count; alt++) {
            char alt_fail[40];
            int  alt_used = 0;
            uint32_t sub = emit->label_counter++;
            tp_go_make_name(alt_fail, "lrcf_", sub);
            tp_go_text(cursor, "\t\t\tif !ok_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " {\n\t\t\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " = sav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n");
            tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                body->children[alt], site.cursor_var, alt_fail, &alt_used, site.param_var
            });
            tp_go_text(cursor, "\t\t\t\tok_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " = true\n");
            if (alt_used) {
                tp_go_text(cursor, "\t\t\t");
                tp_go_text(cursor, alt_fail);
                tp_go_text(cursor, ":\n\t\t\t\t;\n");
            }
            tp_go_text(cursor, "\t\t\t}\n");
        }
        tp_go_text(cursor, "\t\t\tif !ok_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " || ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " == sav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " {\n\t\t\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " = sav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t\t\tbreak\n\t\t\t}\n\t\t\tcnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "++\n");
    } else {
        tp_go_text(cursor, "\t\t\tbreak\n");
    }
    tp_go_text(cursor, "\t\t}\n");
    if (ir->min > 0u) {
        tp_go_text(cursor, "\t\tif cnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " < ");
        tp_go_u32(cursor, ir->min);
        tp_go_text(cursor, " {\n\t\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n\t\t}\n");
    } else {
        tp_go_text(cursor, "\t\t_ = cnt_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n");
    }
    tp_go_text(cursor, "\t}\n");
}

static void tp_go_emit_lex_ir(tp_go_emit *emit, tp_go_lex_site site)
{
    tp_go_cursor *cursor = emit->cursor;
    const tp_ir  *ir = site.ir;
    uint32_t      index;

    if (ir == 0) {
        tp_go_text(cursor, "\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n");
        return;
    }

    switch (ir->op) {
    case TP_OP_LITERAL:
        if (ir->text.length == 0u)
            return;
        if (ir->text.length == 1u) {
            tp_go_text(cursor, "\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " >= len(input) || input[");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "] != ");
            tp_go_u32(cursor, (uint32_t)ir->text.pointer[0]);
            tp_go_text(cursor, " {\n\t\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n\t\t}\n\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "++\n");
        } else {
            tp_go_text(cursor, "\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "+");
            tp_go_u32(cursor, ir->text.length);
            tp_go_text(cursor, " > len(input) || string(input[");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, ":");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "+");
            tp_go_u32(cursor, ir->text.length);
            tp_go_text(cursor, "]) != ");
            tp_go_string_literal(cursor, ir->text);
            tp_go_text(cursor, " {\n\t\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n\t\t}\n\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " += ");
            tp_go_u32(cursor, ir->text.length);
            tp_go_text(cursor, "\n");
        }
        break;

    case TP_OP_PARAM_REF:
        if (site.param_var == 0) {
            tp_go_text(cursor, "\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n");
        } else {
            tp_go_text(cursor, "\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "+len(");
            tp_go_text(cursor, site.param_var);
            tp_go_text(cursor, ") > len(input) || string(input[");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, ":");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "+len(");
            tp_go_text(cursor, site.param_var);
            tp_go_text(cursor, ")]) != string(");
            tp_go_text(cursor, site.param_var);
            tp_go_text(cursor, ") {\n\t\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n\t\t}\n\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " += len(");
            tp_go_text(cursor, site.param_var);
            tp_go_text(cursor, ")\n");
        }
        break;

    case TP_OP_ANY:
        tp_go_text(cursor, "\t\tif ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " >= len(input) {\n\t\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n\t\t}\n\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "++\n");
        break;

    case TP_OP_CLASS: {
        uint32_t class_id = tp_go_intern_class(emit->plan, &ir->cls);
        tp_go_text(cursor, "\t\tif ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " >= len(input) || tpClass_");
        tp_go_u32(cursor, class_id);
        tp_go_text(cursor, "[input[");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "]] == 0 {\n\t\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n\t\t}\n\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "++\n");
        break;
    }

    case TP_OP_CLASS_NAME:
        tp_go_text(cursor, "\t\tif ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " >= len(input) || !p.matchClassName(");
        tp_go_string_literal(cursor, ir->text);
        tp_go_text(cursor, ", input[");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "]) {\n\t\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n\t\t}\n\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "++\n");
        break;

    case TP_OP_SEQ:
        for (index = 0u; index < ir->child_count; index++) {
            tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                ir->children[index], site.cursor_var, site.fail_label,
                site.fail_used, site.param_var
            });
        }
        break;

    case TP_OP_CHOICE: {
        uint32_t my = emit->label_counter++;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n");
            return;
        }
        tp_go_text(cursor, "\t{\n\t\tsav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "\n\t\tok_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := false\n");
        for (index = 0u; index < ir->child_count; index++) {
            char alt_fail[40];
            int  alt_used = 0;
            uint32_t sub = emit->label_counter++;
            tp_go_make_name(alt_fail, "lchf_", sub);
            tp_go_text(cursor, "\t\tif !ok_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " {\n\t\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " = sav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n");
            tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                ir->children[index], site.cursor_var, alt_fail,
                &alt_used, site.param_var
            });
            tp_go_text(cursor, "\t\t\tok_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " = true\n");
            if (alt_used) {
                tp_go_text(cursor, "\t\t");
                tp_go_text(cursor, alt_fail);
                tp_go_text(cursor, ":\n\t\t\t;\n");
            }
            tp_go_text(cursor, "\t\t}\n");
        }
        tp_go_text(cursor, "\t\tif !ok_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " {\n\t\t\t");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, " = sav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n\t\t}\n\t}\n");
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t my = emit->label_counter++;
        char opt_fail[40];
        int  opt_used = 0;
        if (ir->child_count == 0u)
            return;
        tp_go_make_name(opt_fail, "lopf_", my);
        tp_go_text(cursor, "\t{\n\t\tsav_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "\n");
        tp_go_emit_lex_ir(emit, (tp_go_lex_site){
            ir->children[0], site.cursor_var, opt_fail,
            &opt_used, site.param_var
        });
        if (opt_used) {
            tp_go_text(cursor, "\t\tgoto lopd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t");
            tp_go_text(cursor, opt_fail);
            tp_go_text(cursor, ":\n\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " = sav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\tlopd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, ":\n\t\t;\n");
        } else {
            tp_go_text(cursor, "\t\t_ = sav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t}\n");
        break;
    }

    case TP_OP_REPEAT: {
        const tp_ir *body = ir->child_count >= 1u ? ir->children[0] : 0;
        if (body == 0) {
            if (ir->min > 0u) {
                tp_go_text(cursor, "\t\t");
                tp_go_emit_fail_jump(emit, &site);
                tp_go_text(cursor, "\n");
            }
            return;
        }
        if (body->op == TP_OP_CLASS) {
            uint32_t class_id = tp_go_intern_class(emit->plan, &body->cls);
            uint32_t my = emit->label_counter++;
            tp_go_text(cursor, "\t{\n\t\ts0_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " := ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "\n\t\tfor ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " < len(input) && tpClass_");
            tp_go_u32(cursor, class_id);
            tp_go_text(cursor, "[input[");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "]] != 0");
            if (ir->max != 0u) {
                tp_go_text(cursor, " && ");
                tp_go_text(cursor, site.cursor_var);
                tp_go_text(cursor, "-s0_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, " < ");
                tp_go_u32(cursor, ir->max);
            }
            tp_go_text(cursor, " {\n\t\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "++\n\t\t}\n");
            if (ir->min > 0u) {
                tp_go_text(cursor, "\t\tif ");
                tp_go_text(cursor, site.cursor_var);
                tp_go_text(cursor, "-s0_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, " < ");
                tp_go_u32(cursor, ir->min);
                tp_go_text(cursor, " {\n\t\t\t");
                tp_go_emit_fail_jump(emit, &site);
                tp_go_text(cursor, "\n\t\t}\n");
            } else {
                tp_go_text(cursor, "\t\t_ = s0_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n");
            }
            tp_go_text(cursor, "\t}\n");
            return;
        }
        if (body->op == TP_OP_CHOICE) {
            tp_lex_choice_split split;
            tp_plan_split_lex_choice(body, &split);
            if (split.lead_count > 0u) {
                tp_go_emit_lex_repeat_choice(emit, site, &split);
                return;
            }
        }
        {
            uint32_t my = emit->label_counter++;
            char rep_fail[40];
            int  rep_used = 0;
            tp_go_make_name(rep_fail, "lrpf_", my);
            tp_go_text(cursor, "\t{\n\t\tcnt_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " := 0\n\t\tfor {\n");
            if (ir->max != 0u) {
                tp_go_text(cursor, "\t\t\tif cnt_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, " >= ");
                tp_go_u32(cursor, ir->max);
                tp_go_text(cursor, " {\n\t\t\t\tbreak\n\t\t\t}\n");
            }
            tp_go_text(cursor, "\t\t\tsav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " := ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "\n");
            tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                body, site.cursor_var, rep_fail, &rep_used, site.param_var
            });
            tp_go_text(cursor, "\t\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " == sav_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " {\n\t\t\t\tbreak\n\t\t\t}\n\t\t\tcnt_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "++\n\t\t\tcontinue\n");
            if (rep_used) {
                tp_go_text(cursor, "\t\t");
                tp_go_text(cursor, rep_fail);
                tp_go_text(cursor, ":\n\t\t\t");
                tp_go_text(cursor, site.cursor_var);
                tp_go_text(cursor, " = sav_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t\t\tbreak\n");
            }
            tp_go_text(cursor, "\t\t}\n");
            if (ir->min > 0u) {
                tp_go_text(cursor, "\t\tif cnt_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, " < ");
                tp_go_u32(cursor, ir->min);
                tp_go_text(cursor, " {\n\t\t\t");
                tp_go_emit_fail_jump(emit, &site);
                tp_go_text(cursor, "\n\t\t}\n");
            } else {
                tp_go_text(cursor, "\t\t_ = cnt_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n");
            }
            tp_go_text(cursor, "\t}\n");
        }
        break;
    }

    case TP_OP_NOT_KEYWORD: {
        uint32_t my = emit->label_counter++;
        tp_keyword_plan kw_plan;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n");
            return;
        }
        tp_go_text(cursor, "\t{\n\t\tkws_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, " := ");
        tp_go_text(cursor, site.cursor_var);
        tp_go_text(cursor, "\n");
        tp_go_emit_lex_ir(emit, (tp_go_lex_site){
            ir->children[0], site.cursor_var, site.fail_label,
            site.fail_used, site.param_var
        });
        if (tp_plan_build_keywords(emit->plan->arena, ir, &kw_plan) &&
            kw_plan.bucket_count > 0u) {
            uint32_t bucket_index;
            tp_go_text(cursor, "\t\tswitch ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " - kws_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, " {\n");
            for (bucket_index = 0u; bucket_index < kw_plan.bucket_count; bucket_index++) {
                const tp_keyword_bucket *bucket = &kw_plan.buckets[bucket_index];
                uint32_t word_index;
                tp_go_text(cursor, "\t\tcase ");
                tp_go_u32(cursor, bucket->length);
                tp_go_text(cursor, ":\n");
                if (bucket->length == 0u) {
                    tp_go_text(cursor, "\t\t\t");
                    tp_go_emit_fail_jump(emit, &site);
                    tp_go_text(cursor, "\n");
                } else {
                    tp_go_text(cursor, "\t\t\tswitch string(input[kws_");
                    tp_go_u32(cursor, my);
                    tp_go_text(cursor, ":");
                    tp_go_text(cursor, site.cursor_var);
                    tp_go_text(cursor, "]) {\n\t\t\tcase ");
                    for (word_index = 0u; word_index < bucket->word_count; word_index++) {
                        const tp_ir *word = ir->children[
                            kw_plan.word_indices[bucket->word_start + word_index]];
                        if (word_index > 0u)
                            tp_go_text(cursor, ", ");
                        tp_go_string_literal(cursor, word->text);
                    }
                    tp_go_text(cursor, ":\n\t\t\t\t");
                    tp_go_emit_fail_jump(emit, &site);
                    tp_go_text(cursor, "\n\t\t\t}\n");
                }
            }
            tp_go_text(cursor, "\t\t}\n");
        } else {
            tp_go_text(cursor, "\t\t_ = kws_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t}\n");
        break;
    }

    case TP_OP_NOT: {
        uint32_t my = emit->label_counter++;
        if (ir->child_count >= 1u) {
            char guard_var[40];
            char guard_fail[40];
            int  guard_used = 0;
            tp_go_make_name(guard_var, "ng_", my);
            tp_go_make_name(guard_fail, "ngf_", my);
            tp_go_text(cursor, "\t{\n\t\t");
            tp_go_text(cursor, guard_var);
            tp_go_text(cursor, " := ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "\n");
            tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                ir->children[0], guard_var, guard_fail, &guard_used, site.param_var
            });
            tp_go_text(cursor, "\t\t_ = ");
            tp_go_text(cursor, guard_var);
            tp_go_text(cursor, "\n\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n");
            if (guard_used) {
                tp_go_text(cursor, "\t");
                tp_go_text(cursor, guard_fail);
                tp_go_text(cursor, ":\n\t\t;\n");
            }
            tp_go_text(cursor, "\t}\n");
        }
        if (ir->child_count >= 2u) {
            for (index = 1u; index < ir->child_count; index++) {
                tp_go_emit_lex_ir(emit, (tp_go_lex_site){
                    ir->children[index], site.cursor_var, site.fail_label,
                    site.fail_used, site.param_var
                });
            }
        } else {
            tp_go_text(cursor, "\t\tif ");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, " >= len(input) {\n\t\t\t");
            tp_go_emit_fail_jump(emit, &site);
            tp_go_text(cursor, "\n\t\t}\n\t\t");
            tp_go_text(cursor, site.cursor_var);
            tp_go_text(cursor, "++\n");
        }
        break;
    }

    default:
        tp_go_text(cursor, "\t\t");
        tp_go_emit_fail_jump(emit, &site);
        tp_go_text(cursor, "\n");
        break;
    }
}

static void tp_go_emit_token_matcher_fn(tp_go_emit *emit, uint32_t token_index)
{
    tp_go_cursor       *cursor = emit->cursor;
    const tp_token_def *token = &emit->unit->grammar->tokens[token_index];
    int                 fail_used = 0;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "scanTok_");
    tp_go_u32(cursor, token_index);
    tp_go_text(cursor, "(pos int) (int, bool) {\n"
        "\tinput := p.input\n"
        "\t_ = input\n"
        "\tcur := pos\n");
    tp_go_emit_lex_ir(emit, (tp_go_lex_site){
        token->pattern, "cur", "fail", &fail_used, 0
    });
    tp_go_text(cursor, "\treturn cur, true\n");
    if (fail_used) {
        tp_go_text(cursor, "fail:\n\treturn pos, false\n");
    }
    tp_go_text(cursor, "}\n\n");
}

static void tp_go_emit_param_matcher_fn(tp_go_emit *emit, uint32_t compact_index)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tinyparse_grammar *grammar = emit->unit->grammar;
    uint32_t                 template_index = tp_go_param_template_rule(grammar, compact_index);
    const tp_ir             *body = (template_index != TP_NO_INDEX && template_index < grammar->rule_count)
        ? grammar->rules[template_index].body : 0;
    int                      fail_used = 0;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "scanParam_");
    tp_go_u32(cursor, compact_index);
    tp_go_text(cursor, "(pos int, param []byte) (int, bool) {\n"
        "\tinput := p.input\n"
        "\t_ = input\n"
        "\t_ = param\n"
        "\tcur := pos\n");
    tp_go_emit_lex_ir(emit, (tp_go_lex_site){
        body, "cur", "fail", &fail_used, "param"
    });
    tp_go_text(cursor, "\treturn cur, true\n");
    if (fail_used) {
        tp_go_text(cursor, "fail:\n\treturn pos, false\n");
    }
    tp_go_text(cursor, "}\n\n");
}

static void tp_go_emit_token_rule_fn(tp_go_emit *emit, uint32_t token_index)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tinyparse_grammar *grammar = emit->unit->grammar;
    const tp_token_def      *token = &grammar->tokens[token_index];
    tp_goal_redirect_plan    redirects;
    uint32_t                 index;
    uint32_t                 compact;
    int                      has_param_redirect = 0;

    tp_plan_build_goal_redirects(emit->plan->arena, (tp_goal_redirect_query){
        grammar, token->symbol
    }, &redirects);

    for (index = 0u; index < grammar->lex_goal_count; index++) {
        if (grammar->lex_goals[index].is_parametrized &&
            grammar->lex_goals[index].trigger_symbol == token->symbol) {
            has_param_redirect = 1;
            break;
        }
    }

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "matchTok_");
    tp_go_u32(cursor, token_index);
    tp_go_text(cursor, "(field, alias int32) int {\n\tp.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "consumeExtras()\n");

    if (has_param_redirect) {
        compact = 0u;
        tp_go_text(cursor, "\tif p.activeGoal != noSym {\n");
        for (index = 0u; index < grammar->lex_goal_count; index++) {
            if (!grammar->lex_goals[index].is_parametrized)
                continue;
            if (grammar->lex_goals[index].trigger_symbol == token->symbol) {
                tp_go_text(cursor, "\t\tif p.activeGoal == ");
                tp_go_unit_sym(emit, grammar->lex_goals[index].goal_symbol);
                tp_go_text(cursor, " {\n"
                    "\t\t\tif st := p.paramStacks[");
                tp_go_u32(cursor, compact);
                tp_go_text(cursor, "]; len(st) > 0 {\n"
                    "\t\t\t\tend, ok := p.");
                tp_go_unit_prefix(emit);
                tp_go_text(cursor, "scanParam_");
                tp_go_u32(cursor, compact);
                tp_go_text(cursor, "(p.pos, st[len(st)-1])\n"
                    "\t\t\t\treturn p.emitTok(end, ok, ");
                tp_go_unit_sym(emit, token->symbol);
                tp_go_text(cursor, ", field, alias)\n"
                    "\t\t\t}\n"
                    "\t\t}\n");
            }
            compact++;
        }
        tp_go_text(cursor, "\t}\n");
    }

    if (redirects.count > 0u) {
        tp_go_text(cursor, "\tif p.activeGoal != noSym {\n"
            "\t\tswitch p.activeGoal {\n");
        for (index = 0u; index < redirects.count; index++) {
            const tp_goal_redirect_entry *entry = &redirects.entries[index];
            tp_go_text(cursor, "\t\tcase ");
            tp_go_unit_sym(emit, entry->goal_symbol);
            tp_go_text(cursor, ":\n"
                "\t\t\tend, ok := p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "scanTok_");
            tp_go_u32(cursor, entry->target_token_index);
            tp_go_text(cursor, "(p.pos)\n"
                "\t\t\treturn p.emitTok(end, ok, ");
            tp_go_unit_sym(emit, entry->target_symbol);
            tp_go_text(cursor, ", field, alias)\n");
        }
        tp_go_text(cursor, "\t\t}\n\t}\n");
    }
    tp_go_text(cursor, "\tend, ok := p.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "scanTok_");
    tp_go_u32(cursor, token_index);
    tp_go_text(cursor, "(p.pos)\n\treturn p.emitTok(end, ok, ");
    tp_go_unit_sym(emit, token->symbol);
    tp_go_text(cursor, ", field, alias)\n}\n\n");
}

/* ====================================================================== */
/* Extras scanner & FIRST-set rejection helpers.                          */
/* ====================================================================== */

static void tp_go_emit_extras_scanner(tp_go_emit *emit)
{
    tp_go_cursor         *cursor = emit->cursor;
    const tp_go_unit     *unit = emit->unit;
    const tp_extras_plan *extras = &unit->extras;
    uint32_t              index;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "consumeExtras() {\n");
    if (extras->count == 0u) {
        if (unit->has_leading_trivia) {
            tp_go_text(cursor, "\tif p.heldBase < len(p.held) {\n"
                "\t\tp.flushHeld()\n"
                "\t}\n");
        }
        tp_go_text(cursor, "}\n\n");
        return;
    }

    if (extras->lead_closed) {
        tp_go_text(cursor, "\tif ");
        if (unit->has_leading_trivia)
            tp_go_text(cursor, "p.heldBase == len(p.held) && (");
        tp_go_text(cursor, "p.noExtras || p.pos >= len(p.input) || (tpMask_");
        tp_go_u32(cursor, unit->extras_lead_mask_id);
        tp_go_text(cursor, "[p.input[p.pos]>>3]>>(p.input[p.pos]&7))&1 == 0");
        if (unit->has_leading_trivia)
            tp_go_text(cursor, ")");
        tp_go_text(cursor, " {\n\t\treturn\n\t}\n\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtrasSlow()\n}\n\nfunc (p *Parser) ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtrasSlow() {\n");
    }
    if (unit->has_leading_trivia) {
        tp_go_text(cursor, "\tif p.heldBase < len(p.held) {\n"
            "\t\tp.flushHeld()\n"
            "\t}\n");
    }
    tp_go_text(cursor, "\tif p.noExtras {\n"
        "\t\treturn\n"
        "\t}\n");

    tp_go_text(cursor, "\tfor {\n"
        "\t\tpos := p.pos\n"
        "\t\tif pos >= len(p.input) {\n"
        "\t\t\treturn\n"
        "\t\t}\n"
        "\t\tb := p.input[pos]\n");

    if (extras->lead_closed) {
        tp_go_text(cursor, "\t\tif (tpMask_");
        tp_go_u32(cursor, unit->extras_lead_mask_id);
        tp_go_text(cursor, "[b>>3]>>(b&7))&1 == 0 {\n"
            "\t\t\treturn\n"
            "\t\t}\n");
    }

    if (unit->space_fast_class_id != TP_NO_INDEX && extras->space_rest_closed) {
        const tp_extra_entry_plan *first = &extras->entries[0];
        tp_go_text(cursor, "\t\tif tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[b] != 0");
        if (first->policy == (uint8_t)TP_EXTRA_TRIVIA) {
            if (first->attach == (uint8_t)TP_EXTRA_ATTACH_LEADING)
                tp_go_text(cursor, " && false");
            else
                tp_go_text(cursor, " && p.heldBase == len(p.held)");
        }
        tp_go_text(cursor, " {\n"
            "\t\t\tend := pos + 1\n"
            "\t\t\tfor end < len(p.input) && tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[p.input[end]] != 0 {\n"
            "\t\t\t\tend++\n"
            "\t\t\t}\n");
        if (unit->space_rest_class_id != TP_NO_INDEX) {
            tp_go_text(cursor, "\t\t\tif end < len(p.input) && tpClass_");
            tp_go_u32(cursor, unit->space_rest_class_id);
            tp_go_text(cursor, "[p.input[end]] != 0 {\n"
                "\t\t\t\tvar ok bool\n"
                "\t\t\t\tend, ok = p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "scanTok_");
            tp_go_u32(cursor, first->token_index);
            tp_go_text(cursor, "(pos)\n"
                "\t\t\t\tif !ok || end <= pos {\n"
                "\t\t\t\t\tend = pos\n"
                "\t\t\t\t}\n"
                "\t\t\t}\n");
        }
        tp_go_text(cursor, "\t\t\tif end > pos {\n");
        if (first->policy != (uint8_t)TP_EXTRA_SKIP) {
            tp_go_text(cursor, "\t\t\t\tn := p.pushNode(");
            tp_go_unit_sym(emit, first->token_symbol);
            tp_go_text(cursor, ", noSym, int32(pos), int32(end))\n"
                "\t\t\t\tp.sinks = append(p.sinks, n)\n");
            if (first->policy == (uint8_t)TP_EXTRA_ERROR) {
                tp_go_text(cursor, "\t\t\t\tp.addDiag(\"extra.error\", \"error: unexpected input\", \"\", \"unexpected here\", int32(pos), int32(end))\n");
            }
        }
        tp_go_text(cursor, "\t\t\t\tp.contentEnd = end\n"
            "\t\t\t\tp.pos = end\n"
            "\t\t\t\tcontinue\n"
            "\t\t\t}\n"
            "\t\t}\n");
    }

    for (index = 0u; index < extras->count; index++) {
        const tp_extra_entry_plan *entry = &extras->entries[index];
        if (entry->token_index == TP_NO_INDEX)
            continue;
        tp_go_text(cursor, "\t\tif ");
        if (entry->has_prefix2) {
            tp_go_text(cursor, "b == ");
            tp_go_u32(cursor, (uint32_t)entry->prefix2[0]);
            tp_go_text(cursor, " && pos+1 < len(p.input) && p.input[pos+1] == ");
            tp_go_u32(cursor, (uint32_t)entry->prefix2[1]);
        } else if (entry->has_first_mask && entry->first_popcount == 1u) {
            tp_go_text(cursor, "b == ");
            tp_go_u32(cursor, (uint32_t)entry->single_byte);
        } else if (entry->has_first_mask) {
            uint32_t mask_id = tp_go_intern_mask(emit->plan, entry->first_mask);
            tp_go_text(cursor, "(tpMask_");
            tp_go_u32(cursor, mask_id);
            tp_go_text(cursor, "[b>>3]>>(b&7))&1 != 0");
        } else {
            tp_go_text(cursor, "true");
        }
        tp_go_text(cursor, " {\n"
            "\t\t\tif end, ok := p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "scanTok_");
        tp_go_u32(cursor, entry->token_index);
        tp_go_text(cursor, "(pos); ok && end > pos {\n");
        if (entry->policy == (uint8_t)TP_EXTRA_TRIVIA) {
            if (entry->attach == (uint8_t)TP_EXTRA_ATTACH_LEADING) {
                tp_go_text(cursor, "\t\t\t\tp.held = append(p.held, tpHeld{sym: ");
                tp_go_unit_sym(emit, entry->token_symbol);
                tp_go_text(cursor, ", start: int32(pos), end: int32(end)})\n");
            } else {
                tp_go_text(cursor, "\t\t\t\tif p.heldBase < len(p.held) {\n"
                    "\t\t\t\t\tp.held = append(p.held, tpHeld{sym: ");
                tp_go_unit_sym(emit, entry->token_symbol);
                tp_go_text(cursor, ", start: int32(pos), end: int32(end)})\n"
                    "\t\t\t\t} else {\n"
                    "\t\t\t\t\tn := p.pushNode(");
                tp_go_unit_sym(emit, entry->token_symbol);
                tp_go_text(cursor, ", noSym, int32(pos), int32(end))\n"
                    "\t\t\t\t\tp.sinks = append(p.sinks, n)\n"
                    "\t\t\t\t\tp.contentEnd = end\n"
                    "\t\t\t\t}\n");
            }
        } else if (entry->policy == (uint8_t)TP_EXTRA_ERROR) {
            tp_go_text(cursor, "\t\t\t\tn := p.pushNode(");
            tp_go_unit_sym(emit, entry->token_symbol);
            tp_go_text(cursor, ", noSym, int32(pos), int32(end))\n"
                "\t\t\t\tp.sinks = append(p.sinks, n)\n"
                "\t\t\t\tp.addDiag(\"extra.error\", \"error: unexpected input\", \"\", \"unexpected here\", int32(pos), int32(end))\n"
                "\t\t\t\tp.contentEnd = end\n");
        } else {
            tp_go_text(cursor, "\t\t\t\tp.contentEnd = end\n");
        }
        tp_go_text(cursor, "\t\t\t\tp.pos = end\n"
            "\t\t\t\tcontinue\n"
            "\t\t\t}\n"
            "\t\t}\n");
    }

    tp_go_text(cursor, "\t\t_ = b\n\t\treturn\n\t}\n}\n\n");
}

/* ====================================================================== */
/* FIRST-set rejection helpers.                                           */
/* ====================================================================== */

static int tp_go_has_first_reject(const tp_go_unit *unit, const tp_ir *child)
{
    if (unit->grammar->param_goal_count > 0u)
        return 0;
    return child != 0 && child->choice_first_state == 1u && !child->choice_first_open;
}

static int tp_go_mask_disjoint_space(const tp_go_unit *unit, const uint8_t *bits)
{
    if (!unit->fast_peek_eligible || unit->space_fast_class_id == TP_NO_INDEX)
        return 0;
    return tp_plan_mask_disjoint_bytes(bits, unit->extras.space_fast_bytes);
}

static void tp_go_emit_first_reject(tp_go_emit *emit, const tp_ir *child)
{
    tp_go_cursor *cursor = emit->cursor;
    uint32_t      single_byte = 0u;
    uint32_t      popcount = tp_plan_mask_popcount(child->choice_first_set, &single_byte);
    int           use_peek = tp_go_mask_disjoint_space(emit->unit, child->choice_first_set);

    if (popcount == 0u) {
        tp_go_text(cursor, "true");
        return;
    }
    if (popcount == 1u) {
        tp_go_text(cursor, "p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, use_peek ? "firstRejectBytePeek(" : "firstRejectByte(");
        tp_go_u32(cursor, single_byte);
        tp_go_byte(cursor, ')');
        return;
    }
    {
        uint32_t mask_id = tp_go_intern_mask(emit->plan, child->choice_first_set);
        tp_go_text(cursor, "p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, use_peek ? "firstRejectMaskPeek(&tpMask_" : "firstRejectMask(&tpMask_");
        tp_go_u32(cursor, mask_id);
        tp_go_byte(cursor, ')');
    }
}

static void tp_go_emit_unit_first_helpers(tp_go_emit *emit)
{
    tp_go_cursor     *cursor = emit->cursor;
    const tp_go_unit *unit = emit->unit;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "firstRejectByte(want byte) bool {\n"
        "\tif p.pos >= len(p.input) {\n\t\treturn true\n\t}\n"
        "\tb := p.input[p.pos]\n");
    if (unit->extras.lead_closed) {
        tp_go_text(cursor, "\tif (tpMask_");
        tp_go_u32(cursor, unit->extras_lead_mask_id);
        tp_go_text(cursor, "[b>>3]>>(b&7))&1 != 0 && !p.noExtras {\n\t\treturn false\n\t}\n");
    } else if (unit->extras.count > 0u) {
        tp_go_text(cursor, "\tif !p.noExtras {\n\t\treturn false\n\t}\n");
    }
    tp_go_text(cursor, "\treturn b != want\n}\n\nfunc (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "firstRejectMask(mask *[32]uint8) bool {\n"
        "\tif p.pos >= len(p.input) {\n\t\treturn true\n\t}\n"
        "\tb := p.input[p.pos]\n");
    if (unit->extras.lead_closed) {
        tp_go_text(cursor, "\tif (tpMask_");
        tp_go_u32(cursor, unit->extras_lead_mask_id);
        tp_go_text(cursor, "[b>>3]>>(b&7))&1 != 0 && !p.noExtras {\n\t\treturn false\n\t}\n");
    } else if (unit->extras.count > 0u) {
        tp_go_text(cursor, "\tif !p.noExtras {\n\t\treturn false\n\t}\n");
    }
    tp_go_text(cursor, "\treturn (mask[b>>3]>>(b&7))&1 == 0\n}\n\n");

    if (unit->fast_peek_eligible && unit->space_fast_class_id != TP_NO_INDEX) {
        tp_go_text(cursor, "func (p *Parser) ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "firstRejectBytePeek(want byte) bool {\n"
            "\tpos := p.pos\n\tif pos >= len(p.input) {\n\t\treturn true\n\t}\n"
            "\tb := p.input[pos]\n\tif !p.noExtras && p.fastPeek && tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[b] != 0 {\n\t\tfor pos < len(p.input) && tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[p.input[pos]] != 0 {\n\t\t\tpos++\n\t\t}\n"
            "\t\tif pos >= len(p.input) {\n\t\t\treturn true\n\t\t}\n\t\tb = p.input[pos]\n\t}\n");
        if (unit->extras.lead_closed) {
            tp_go_text(cursor, "\tif (tpMask_");
            tp_go_u32(cursor, unit->extras_lead_mask_id);
            tp_go_text(cursor, "[b>>3]>>(b&7))&1 != 0 && !p.noExtras {\n\t\treturn false\n\t}\n");
        }
        tp_go_text(cursor, "\treturn b != want\n}\n\nfunc (p *Parser) ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "firstRejectMaskPeek(mask *[32]uint8) bool {\n"
            "\tpos := p.pos\n\tif pos >= len(p.input) {\n\t\treturn true\n\t}\n"
            "\tb := p.input[pos]\n\tif !p.noExtras && p.fastPeek && tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[b] != 0 {\n\t\tfor pos < len(p.input) && tpClass_");
        tp_go_u32(cursor, unit->space_fast_class_id);
        tp_go_text(cursor, "[p.input[pos]] != 0 {\n\t\t\tpos++\n\t\t}\n"
            "\t\tif pos >= len(p.input) {\n\t\t\treturn true\n\t\t}\n\t\tb = p.input[pos]\n\t}\n");
        if (unit->extras.lead_closed) {
            tp_go_text(cursor, "\tif (tpMask_");
            tp_go_u32(cursor, unit->extras_lead_mask_id);
            tp_go_text(cursor, "[b>>3]>>(b&7))&1 != 0 && !p.noExtras {\n\t\treturn false\n\t}\n");
        }
        tp_go_text(cursor, "\treturn (mask[b>>3]>>(b&7))&1 == 0\n}\n\n");
    }
}

/* ====================================================================== */
/* Rule-level IR codegen: inline (call-free) and flat (suspending).       */
/* ====================================================================== */

static void tp_go_emit_inline_ir(tp_go_emit *emit, tp_go_ir_site site);
static void tp_go_emit_flat_ir(tp_go_emit *emit, tp_go_ir_site site);

static void tp_go_emit_rule_call(tp_go_emit *emit, tp_go_call_site call)
{
    tp_go_cursor *cursor = emit->cursor;
    uint32_t      resume_id = ++emit->resume_pc;
    uint32_t      rule_index = tp_go_rule_index(emit->unit->grammar, call.rule_symbol);

    if (rule_index == TP_NO_INDEX) {
        tp_go_text(cursor, "\tsig = sigFail\n");
        return;
    }
    tp_go_text(cursor, "\tfr.pc = ");
    tp_go_u32(cursor, resume_id);
    tp_go_text(cursor, "\n\treturn p.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "pushCall(");
    tp_go_u32(cursor, rule_index);
    tp_go_text(cursor, ", ");
    tp_go_unit_sym(emit, call.field_symbol);
    tp_go_text(cursor, ", ");
    tp_go_unit_sym(emit, call.alias_symbol);
    tp_go_text(cursor, ")\nR");
    tp_go_u32(cursor, resume_id);
    tp_go_text(cursor, ":\n\tsig = p.retSig\n");
}

static void tp_go_emit_byte_pattern(tp_go_emit *emit, const tp_ir *ir)
{
    tp_go_cursor *cursor = emit->cursor;
    uint32_t      my = emit->label_counter++;
    char          fail_label[40];
    int           fail_used = 0;

    tp_go_make_name(fail_label, "bpf_", my);
    tp_go_text(cursor, "\t{\n\t\tp.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "consumeExtras()\n"
        "\t\tinput := p.input\n\t\t_ = input\n"
        "\t\tcur := p.pos\n");
    tp_go_emit_lex_ir(emit, (tp_go_lex_site){
        ir, "cur", fail_label, &fail_used, 0
    });
    tp_go_text(cursor, "\t\tp.pos = cur\n\t\tp.contentEnd = cur\n\t\tsig = sigOk\n");
    if (fail_used) {
        tp_go_text(cursor, "\t\tgoto bpd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t");
        tp_go_text(cursor, fail_label);
        tp_go_text(cursor, ":\n\t\tp.noteFailure(noSym)\n\t\tsig = sigFail\n\tbpd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t\t;\n");
    }
    tp_go_text(cursor, "\t}\n");
}

static void tp_go_emit_not_guard(tp_go_emit *emit, const tp_ir *guard,
                                 const char *done_label)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tinyparse_grammar *grammar = emit->unit->grammar;
    int                      is_token_ref =
        guard != 0 && guard->op == TP_OP_REF &&
        tp_go_is_token(grammar, guard->symbol);

    if (is_token_ref) {
        uint32_t              token_index = tp_go_token_index(grammar, guard->symbol);
        tp_goal_redirect_plan redirects;
        uint32_t              index;
        uint32_t              compact;
        int                   has_param_redirect = 0;

        tp_plan_build_goal_redirects(emit->plan->arena, (tp_goal_redirect_query){
            grammar, guard->symbol
        }, &redirects);

        for (index = 0u; index < grammar->lex_goal_count; index++) {
            if (grammar->lex_goals[index].is_parametrized &&
                grammar->lex_goals[index].trigger_symbol == guard->symbol) {
                has_param_redirect = 1;
                break;
            }
        }

        if (redirects.count == 0u && !has_param_redirect) {
            tp_go_text(cursor, "\tif _, ok := p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "scanTok_");
            tp_go_u32(cursor, token_index);
            tp_go_text(cursor, "(p.pos); ok {\n\t\tsig = sigFail\n\t\tgoto ");
            tp_go_text(cursor, done_label);
            tp_go_text(cursor, "\n\t}\n");
            return;
        }
        tp_go_text(cursor, "\t{\n\t\tvar ngOk bool\n\t\tngHit := false\n");
        if (has_param_redirect) {
            compact = 0u;
            tp_go_text(cursor, "\t\tif p.activeGoal != noSym {\n");
            for (index = 0u; index < grammar->lex_goal_count; index++) {
                if (!grammar->lex_goals[index].is_parametrized)
                    continue;
                if (grammar->lex_goals[index].trigger_symbol == guard->symbol) {
                    tp_go_text(cursor, "\t\t\tif p.activeGoal == ");
                    tp_go_unit_sym(emit, grammar->lex_goals[index].goal_symbol);
                    tp_go_text(cursor, " {\n\t\t\t\tif st := p.paramStacks[");
                    tp_go_u32(cursor, compact);
                    tp_go_text(cursor, "]; len(st) > 0 {\n\t\t\t\t\t_, ngOk = p.");
                    tp_go_unit_prefix(emit);
                    tp_go_text(cursor, "scanParam_");
                    tp_go_u32(cursor, compact);
                    tp_go_text(cursor, "(p.pos, st[len(st)-1])\n\t\t\t\t\tngHit = true\n"
                        "\t\t\t\t}\n\t\t\t}\n");
                }
                compact++;
            }
            tp_go_text(cursor, "\t\t}\n");
        }
        tp_go_text(cursor, "\t\tif !ngHit {\n\t\t\tswitch p.activeGoal {\n");
        for (index = 0u; index < redirects.count; index++) {
            const tp_goal_redirect_entry *entry = &redirects.entries[index];
            tp_go_text(cursor, "\t\t\tcase ");
            tp_go_unit_sym(emit, entry->goal_symbol);
            tp_go_text(cursor, ":\n\t\t\t\t_, ngOk = p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "scanTok_");
            tp_go_u32(cursor, entry->target_token_index);
            tp_go_text(cursor, "(p.pos)\n");
        }
        tp_go_text(cursor, "\t\t\tdefault:\n\t\t\t\t_, ngOk = p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "scanTok_");
        tp_go_u32(cursor, token_index);
        tp_go_text(cursor, "(p.pos)\n\t\t\t}\n\t\t}\n"
            "\t\tif ngOk {\n\t\t\tsig = sigFail\n\t\t\tgoto ");
        tp_go_text(cursor, done_label);
        tp_go_text(cursor, "\n\t\t}\n\t}\n");
        return;
    }

    {
        uint32_t my = emit->label_counter++;
        char     fail_label[40];
        int      fail_used = 0;
        tp_go_make_name(fail_label, "nrgf_", my);
        tp_go_text(cursor, "\t{\n\t\tinput := p.input\n\t\t_ = input\n"
            "\t\tcur := p.pos\n");
        tp_go_emit_lex_ir(emit, (tp_go_lex_site){
            guard, "cur", fail_label, &fail_used, 0
        });
        tp_go_text(cursor, "\t\t_ = cur\n\t\tsig = sigFail\n\t\tgoto ");
        tp_go_text(cursor, done_label);
        tp_go_text(cursor, "\n");
        if (fail_used) {
            tp_go_text(cursor, "\t");
            tp_go_text(cursor, fail_label);
            tp_go_text(cursor, ":\n\t\t;\n");
        }
        tp_go_text(cursor, "\t}\n");
    }
}

static void tp_go_emit_inline_ir(tp_go_emit *emit, tp_go_ir_site site)
{
    tp_go_cursor *cursor = emit->cursor;
    const tp_ir  *ir = site.ir;
    int           at_root = emit->at_rule_root;
    emit->at_rule_root = 0;

    if (ir == 0) {
        tp_go_text(cursor, "\tsig = sigFail\n");
        return;
    }

    switch (ir->op) {
    case TP_OP_REF:
        if (tp_go_is_token(emit->unit->grammar, ir->symbol)) {
            uint32_t token_index = tp_go_token_index(emit->unit->grammar, ir->symbol);
            tp_go_text(cursor, "\tsig = p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "matchTok_");
            tp_go_u32(cursor, token_index);
            tp_go_text(cursor, "(");
            tp_go_unit_sym(emit, site.field_symbol);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, site.alias_symbol);
            tp_go_text(cursor, ")\n");
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        break;

    case TP_OP_LITERAL:
        if (!at_root || ir->text.length == 0u) {
            tp_go_text(cursor, "\tp.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "consumeExtras()\n");
        }
        if (ir->text.length == 1u) {
            tp_go_text(cursor, "\tsig = p.matchByteNoExtras(");
            tp_go_u32(cursor, (uint32_t)ir->text.pointer[0]);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, ir->symbol);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, site.field_symbol);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, site.alias_symbol);
            tp_go_text(cursor, ")\n");
        } else {
            tp_go_text(cursor, "\tsig = p.matchLiteralNoExtras(");
            tp_go_string_literal(cursor, ir->text);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, ir->symbol);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, site.field_symbol);
            tp_go_text(cursor, ", ");
            tp_go_unit_sym(emit, site.alias_symbol);
            tp_go_text(cursor, ")\n");
        }
        break;

    case TP_OP_NOT:
        if (ir->child_count == 2u && tp_go_subtree_has_ref(ir->children[1])) {
            uint32_t my = emit->label_counter++;
            char     done_label[40];
            tp_go_make_name(done_label, "inrd_", my);
            tp_go_emit_not_guard(emit, ir->children[0], done_label);
            tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                ir->children[1], site.field_symbol, site.alias_symbol
            });
            tp_go_text(cursor, "\t");
            tp_go_text(cursor, done_label);
            tp_go_text(cursor, ":\n\t\t;\n");
            break;
        }
        tp_go_emit_byte_pattern(emit, ir);
        break;

    case TP_OP_ANY:
    case TP_OP_CLASS:
    case TP_OP_CLASS_NAME:
    case TP_OP_NOT_KEYWORD:
        tp_go_emit_byte_pattern(emit, ir);
        break;

    case TP_OP_EOF:
        tp_go_text(cursor, "\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtras()\n\tsig = p.matchEOFNoExtras()\n");
        break;

    case TP_OP_INJECT: {
        uint32_t my = emit->label_counter++;
        uint32_t sub_unit = tp_go_find_unit(emit->plan, ir->embedded_grammar);
        tp_go_text(cursor, "\t{\n\t\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtras()\n"
            "\t\tinjN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
            "\t\tinjS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
            "\t\tinjHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
            "\t\tinjHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
            "\t\tinjP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n");
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, TP_NO_SYMBOL, TP_NO_SYMBOL
        });
        tp_go_text(cursor, "\t\tif sig == sigOk {\n"
            "\t\t\tinjE := p.pos\n"
            "\t\t\tp.nodes = p.nodes[:injN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.sinks = p.sinks[:injS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.heldBase = injHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.held = p.held[:injHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.spliceEmbedded(");
        if (sub_unit == TP_NO_INDEX)
            tp_go_text(cursor, "-1");
        else
            tp_go_u32(cursor, sub_unit);
        tp_go_text(cursor, ", ");
        tp_go_unit_sym(emit, ir->language_symbol);
        tp_go_text(cursor, ", injP_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, ", injE)\n\t\t}\n\t}\n");
        break;
    }

    case TP_OP_DEFERRED_SLOT:
        tp_go_text(cursor, "\tif p.slotClaim(");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, ") {\n\t\tsig = sigOk\n\t} else {\n\t\tsig = sigFail\n\t}\n");
        break;

    case TP_OP_DEFER: {
        uint32_t my = emit->label_counter++;
        tp_go_text(cursor, "\t{\n\t\tidfP_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, " := p.pos\n");
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t\tif sig == sigOk {\n\t\t\tp.slotEnqueue(");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, ", p.input[idfP_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, ":p.pos])\n\t\t}\n\t}\n");
        break;
    }

    case TP_OP_FIELD:
        if (ir->child_count >= 1u && ir->children[0] != 0) {
            emit->at_rule_root = at_root;
            tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                ir->children[0], ir->symbol, site.alias_symbol
            });
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        break;

    case TP_OP_ALIAS:
        if (ir->child_count >= 1u && ir->children[0] != 0) {
            emit->at_rule_root = at_root;
            tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                ir->children[0], site.field_symbol, ir->symbol
            });
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        break;

    case TP_OP_SEQ: {
        uint32_t my = emit->label_counter++;
        uint32_t index;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\tsig = sigOk\n");
            break;
        }
        for (index = 0u; index < ir->child_count; index++) {
            if (index == 0u)
                emit->at_rule_root = at_root;
            tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                ir->children[index], TP_NO_SYMBOL, TP_NO_SYMBOL
            });
            if (emit->unit->uses_recover) {
                tp_go_text(cursor, "\tif sig != sigOk {\n"
                    "\t\tif p.recoverID >= 0 && p.pos >= len(p.input) && p.pos > p.recoverStart {\n"
                    "\t\t\tp.recoverInsert()\n"
                    "\t\t} else {\n\t\t\tsig = sigFail\n\t\t\tgoto iseq_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t\t}\n\t}\n");
            } else {
                tp_go_text(cursor, "\tif sig != sigOk {\n\t\tsig = sigFail\n\t\tgoto iseq_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t}\n");
            }
        }
        tp_go_text(cursor, "\tsig = sigOk\niseq_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t;\n");
        break;
    }

    case TP_OP_CHOICE: {
        uint32_t my = emit->label_counter++;
        uint32_t index;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\tsig = sigFail\n");
            break;
        }
        if (ir->child_count >= 2u && ir->child_count <= TP_GO_MAX_CHOICE_ALTS) {
            tp_choice_plan choice;
            tp_plan_build_choice(ir->children, ir->child_count, &choice);
            if (choice.used_mask == 0ULL) {
                tp_go_text(cursor, "\tp.");
                tp_go_unit_prefix(emit);
                tp_go_text(cursor, "consumeExtras()\n\tsig = sigFail\n");
                break;
            }
            {
                uint32_t table_id = tp_go_intern_choice_table(emit->plan, &choice);
                tp_go_text(cursor, "\t{\n"
                    "\t\ticN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
                    "\t\ticP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n"
                    "\t\ticS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
                    "\t\ticHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
                    "\t\ticHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
                    "\t\ticCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.contentEnd\n");
                if (emit->unit->uses_recover) {
                    tp_go_text(cursor, "\t\ticR_"); tp_go_u32(cursor, my);
                    tp_go_text(cursor, " := p.recoverID\n\t\tp.recoverID = -1\n");
                }
                if (!at_root) {
                    tp_go_text(cursor, "\t\tp.");
                    tp_go_unit_prefix(emit);
                    tp_go_text(cursor, "consumeExtras()\n");
                } else {
                    tp_go_text(cursor, "\t\tif p.heldBase < len(p.held) {\n\t\t\tp.flushHeld()\n\t\t}\n");
                }
                tp_go_text(cursor, "\t\tvar icM_"); tp_go_u32(cursor, my);
                tp_go_text(cursor, " uint64\n\t\tif p.pos < len(p.input) {\n\t\t\ticM_");
                tp_go_u32(cursor, my); tp_go_text(cursor, " = uint64(tpChTab_");
                tp_go_u32(cursor, table_id);
                tp_go_text(cursor, "[p.input[p.pos]])\n\t\t} else {\n\t\t\ticM_");
                tp_go_u32(cursor, my); tp_go_text(cursor, " = ");
                tp_go_u64_hex(cursor, choice.eof_mask);
                tp_go_text(cursor, "\n\t\t}\n\t\tsig = sigFail\n"
                    "\t\tfor icM_"); tp_go_u32(cursor, my); tp_go_text(cursor, " != 0 {\n"
                    "\t\t\talt := bits.TrailingZeros64(icM_"); tp_go_u32(cursor, my);
                tp_go_text(cursor, ")\n\t\t\ticM_"); tp_go_u32(cursor, my);
                tp_go_text(cursor, " &= icM_"); tp_go_u32(cursor, my); tp_go_text(cursor, " - 1\n");
                if (emit->unit->uses_slots)
                    tp_go_text(cursor, "\t\t\tp.slotSavePush()\n");
                tp_go_text(cursor, "\t\t\tswitch alt {\n");
                for (index = 0u; index < ir->child_count; index++) {
                    if ((choice.used_mask & (1ULL << index)) == 0ULL)
                        continue;
                    tp_go_text(cursor, "\t\t\tcase ");
                    tp_go_u32(cursor, index);
                    tp_go_text(cursor, ":\n");
                    tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                        ir->children[index], site.field_symbol, site.alias_symbol
                    });
                }
                tp_go_text(cursor, "\t\t\tdefault:\n\t\t\t\tsig = sigFail\n\t\t\t}\n"
                    "\t\t\tif sig == sigOk {\n");
                if (emit->unit->uses_slots)
                    tp_go_text(cursor, "\t\t\t\tp.slotSaveCommitPop()\n");
                tp_go_text(cursor, "\t\t\t\tbreak\n\t\t\t}\n");
                if (emit->unit->uses_slots)
                    tp_go_text(cursor, "\t\t\tp.slotSaveRestorePop()\n");
                tp_go_text(cursor,
                    "\t\t\tp.nodes = p.nodes[:icN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                    "\t\t\tp.pos = icP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
                    "\t\t\tp.sinks = p.sinks[:icS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                    "\t\t\tp.heldBase = icHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
                    "\t\t\tp.held = p.held[:icHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                    "\t\t\tp.contentEnd = icCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n\t\t}\n");
                if (emit->unit->uses_recover) {
                    tp_go_text(cursor, "\t\tp.recoverID = icR_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n");
                }
                tp_go_text(cursor, "\t}\n");
                break;
            }
        }
        tp_go_text(cursor, "\t{\n"
            "\t\ticN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
            "\t\ticP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n"
            "\t\ticS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
            "\t\ticHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
            "\t\ticHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
            "\t\ticCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.contentEnd\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\ticR_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " := p.recoverID\n\t\tp.recoverID = -1\n");
        }
        tp_go_text(cursor, "\t\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtras()\n");
        for (index = 0u; index < ir->child_count; index++) {
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\t\tp.slotSavePush()\n");
            tp_go_emit_inline_ir(emit, (tp_go_ir_site){
                ir->children[index], site.field_symbol, site.alias_symbol
            });
            tp_go_text(cursor, "\t\tif sig == sigOk {\n");
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\t\t\tp.slotSaveCommitPop()\n");
            tp_go_text(cursor, "\t\t\tgoto ichd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t\t}\n");
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\t\tp.slotSaveRestorePop()\n");
            tp_go_text(cursor,
                "\t\tp.nodes = p.nodes[:icN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                "\t\tp.pos = icP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
                "\t\tp.sinks = p.sinks[:icS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                "\t\tp.heldBase = icHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
                "\t\tp.held = p.held[:icHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
                "\t\tp.contentEnd = icCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t\tsig = sigFail\n\tichd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tp.recoverID = icR_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t\t;\n\t}\n");
        break;
    }

    case TP_OP_REPEAT: {
        uint32_t     my = emit->label_counter++;
        const tp_ir *child = ir->child_count >= 1u ? ir->children[0] : 0;
        int          can_reject = tp_go_has_first_reject(emit->unit, child);
        tp_go_text(cursor, "\t{\n");
        if (ir->min == 0u && can_reject) {
            tp_go_text(cursor, "\t\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\t\tsig = sigOk\n\t\t} else {\n");
        }
        tp_go_text(cursor, "\t\tirpR_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := 0\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tirpRec_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " := p.recoverID\n\t\tp.recoverID = -1\n");
        }
        tp_go_text(cursor, "\t\tfor {\n");
        if (ir->max != 0u) {
            tp_go_text(cursor, "\t\t\tif irpR_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " >= "); tp_go_u32(cursor, ir->max);
            tp_go_text(cursor, " {\n\t\t\t\tbreak\n\t\t\t}\n");
        }
        tp_go_text(cursor, "\t\t\tirpN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
            "\t\t\tirpP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n"
            "\t\t\tirpS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
            "\t\t\tirpHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
            "\t\t\tirpHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
            "\t\t\tirpCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.contentEnd\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\t\t\tp.slotSavePush()\n");
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            child, TP_NO_SYMBOL, TP_NO_SYMBOL
        });
        tp_go_text(cursor, "\t\t\tif sig != sigOk || p.pos == irpP_");
        tp_go_u32(cursor, my); tp_go_text(cursor, " {\n");
        if (emit->unit->uses_slots) {
            tp_go_text(cursor, "\t\t\t\tif sig != sigOk {\n\t\t\t\t\tp.slotSaveRestorePop()\n"
                "\t\t\t\t} else {\n\t\t\t\t\tp.slotSaveCommitPop()\n\t\t\t\t}\n");
        }
        tp_go_text(cursor,
            "\t\t\t\tp.nodes = p.nodes[:irpN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\t\tp.pos = irpP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\t\tp.sinks = p.sinks[:irpS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\t\tp.heldBase = irpHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\t\tp.held = p.held[:irpHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\t\tp.contentEnd = irpCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\t\tbreak\n\t\t\t}\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\t\t\tp.slotSaveCommitPop()\n");
        tp_go_text(cursor, "\t\t\tirpR_"); tp_go_u32(cursor, my); tp_go_text(cursor, "++\n");
        if (can_reject) {
            tp_go_text(cursor, "\t\t\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\t\t\tbreak\n\t\t\t}\n");
        }
        tp_go_text(cursor, "\t\t}\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tp.recoverID = irpRec_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n");
        }
        if (ir->min > 0u) {
            tp_go_text(cursor, "\t\tif irpR_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " >= "); tp_go_u32(cursor, ir->min);
            tp_go_text(cursor, " {\n\t\t\tsig = sigOk\n\t\t} else {\n\t\t\tsig = sigFail\n\t\t}\n");
        } else {
            tp_go_text(cursor, "\t\t_ = irpR_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t\tsig = sigOk\n");
        }
        if (ir->min == 0u && can_reject)
            tp_go_text(cursor, "\t\t}\n");
        tp_go_text(cursor, "\t}\n");
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t     my = emit->label_counter++;
        const tp_ir *child = ir->child_count >= 1u ? ir->children[0] : 0;
        int          can_reject = tp_go_has_first_reject(emit->unit, child);
        tp_go_text(cursor, "\t{\n");
        if (can_reject) {
            tp_go_text(cursor, "\t\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\t\tsig = sigOk\n\t\t} else {\n");
        }
        tp_go_text(cursor, "\t\tiopN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
            "\t\tiopP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n"
            "\t\tiopS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
            "\t\tiopHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
            "\t\tiopHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
            "\t\tiopCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.contentEnd\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tiopR_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " := p.recoverID\n\t\tp.recoverID = -1\n");
        }
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\t\tp.slotSavePush()\n");
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            child, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t\tif sig != sigOk {\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\t\t\tp.slotSaveRestorePop()\n");
        tp_go_text(cursor,
            "\t\t\tp.nodes = p.nodes[:iopN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.pos = iopP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.sinks = p.sinks[:iopS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.heldBase = iopHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.held = p.held[:iopHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.contentEnd = iopCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n\t\t}");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, " else {\n\t\t\tp.slotSaveCommitPop()\n\t\t}");
        tp_go_text(cursor, "\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tp.recoverID = iopR_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t\tsig = sigOk\n");
        if (can_reject)
            tp_go_text(cursor, "\t\t}\n");
        tp_go_text(cursor, "\t}\n");
        break;
    }

    case TP_OP_GOAL: {
        uint32_t my = emit->label_counter++;
        tp_go_text(cursor, "\t{\n\t\tigl_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, " := p.activeGoal\n\t\tp.activeGoal = ");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, "\n");
        emit->at_rule_root = at_root;
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t\tp.activeGoal = igl_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t}\n");
        break;
    }

    case TP_OP_CONTEXT: {
        uint32_t my = emit->label_counter++;
        int scoped = ir->max == TP_CONTEXT_WITH || ir->max == TP_CONTEXT_WITHOUT;
        if (scoped) {
            tp_go_text(cursor, "\t{\n\t\tictx_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, " := p.context\n");
            tp_go_context_change(cursor, ir);
        } else {
            tp_go_context_test(cursor, ir, my);
        }
        emit->at_rule_root = at_root;
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        if (scoped) {
            tp_go_text(cursor, "\t\tp.context = ictx_"); tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
        } else {
            tp_go_text(cursor, "ctxDone_"); tp_go_u32(cursor, my); tp_go_text(cursor, ":\n\t;\n");
        }
        break;
    }

    case TP_OP_NO_EXTRAS: {
        uint32_t my = emit->label_counter++;
        tp_go_text(cursor, "\t{\n\t\tine_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, " := p.noExtras\n\t\tp.noExtras = ");
        tp_go_text(cursor, ir->min == 0u ? "true\n" : "false\n");
        emit->at_rule_root = at_root;
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t\tp.noExtras = ine_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t}\n");
        break;
    }

    case TP_OP_RECOVER: {
        uint32_t my = emit->label_counter++;
        uint32_t rec_id = tp_go_intern_recover(emit->plan, emit->unit, ir);
        tp_go_text(cursor, "\t{\n"
            "\t\tircN_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.nodes)\n"
            "\t\tircP_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.pos\n"
            "\t\tircS_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.sinks)\n"
            "\t\tircHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.heldBase\n"
            "\t\tircHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := len(p.held)\n"
            "\t\tircCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.contentEnd\n"
            "\t\tircR_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.recoverID\n"
            "\t\tircF_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.recoverFired\n"
            "\t\tircST_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := p.recoverStart\n"
            "\t\tfor ircTry_"); tp_go_u32(cursor, my); tp_go_text(cursor, " := 0; ircTry_");
        tp_go_u32(cursor, my); tp_go_text(cursor, " < 2; ircTry_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, "++ {\n");
        tp_go_emit_inline_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t\t\tif sig == sigOk || ircTry_"); tp_go_u32(cursor, my);
        tp_go_text(cursor, " != 0 {\n\t\t\t\tbreak\n\t\t\t}\n"
            "\t\t\tp.nodes = p.nodes[:ircN_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.pos = ircP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.sinks = p.sinks[:ircS_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.heldBase = ircHB_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.held = p.held[:ircHL_"); tp_go_u32(cursor, my); tp_go_text(cursor, "]\n"
            "\t\t\tp.contentEnd = ircCE_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\t\tp.recoverID = "); tp_go_u32(cursor, rec_id); tp_go_text(cursor, "\n"
            "\t\t\tp.recoverFired = false\n"
            "\t\t\tp.recoverStart = ircP_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n\t\t}\n"
            "\t\tp.recoverID = ircR_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\tp.recoverFired = ircF_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n"
            "\t\tp.recoverStart = ircST_"); tp_go_u32(cursor, my); tp_go_text(cursor, "\n\t}\n");
        break;
    }

    default:
        tp_go_text(cursor, "\tsig = sigFail\n");
        break;
    }
}

static void tp_go_emit_flat_ir(tp_go_emit *emit, tp_go_ir_site site)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tinyparse_grammar *grammar = emit->unit->grammar;
    const tp_ir             *ir = site.ir;
    int                      at_root = emit->at_rule_root;

    if (!tp_go_subtree_has_rule_ref(grammar, ir)) {
        tp_go_emit_inline_ir(emit, site);
        return;
    }
    emit->at_rule_root = 0;

    switch (ir->op) {
    case TP_OP_REF:
        tp_go_emit_rule_call(emit, (tp_go_call_site){
            ir->symbol, site.field_symbol, site.alias_symbol
        });
        break;

    case TP_OP_FIELD:
        if (ir->child_count >= 1u && ir->children[0] != 0) {
            emit->at_rule_root = at_root;
            tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                ir->children[0], ir->symbol, site.alias_symbol
            });
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        break;

    case TP_OP_ALIAS:
        if (ir->child_count >= 1u && ir->children[0] != 0) {
            emit->at_rule_root = at_root;
            tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                ir->children[0], site.field_symbol, ir->symbol
            });
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        break;

    case TP_OP_INJECT: {
        uint32_t sub_unit = tp_go_find_unit(emit->plan, ir->embedded_grammar);
        tp_go_text(cursor, "\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtras()\n\tp.pushSaveNow(0)\n");
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, TP_NO_SYMBOL, TP_NO_SYMBOL
        });
        tp_go_text(cursor, "\t{\n\t\tsv := p.saves[len(p.saves)-1]\n"
            "\t\tp.saves = p.saves[:len(p.saves)-1]\n"
            "\t\tif sig == sigOk {\n"
            "\t\t\tinjE := p.pos\n"
            "\t\t\tp.nodes = p.nodes[:sv.nodes]\n"
            "\t\t\tp.sinks = p.sinks[:sv.sink]\n"
            "\t\t\tp.heldBase = int(sv.heldBase)\n"
            "\t\t\tp.held = p.held[:sv.heldLen]\n"
            "\t\t\tp.spliceEmbedded(");
        if (sub_unit == TP_NO_INDEX)
            tp_go_text(cursor, "-1");
        else
            tp_go_u32(cursor, sub_unit);
        tp_go_text(cursor, ", ");
        tp_go_unit_sym(emit, ir->language_symbol);
        tp_go_text(cursor, ", int(sv.pos), injE)\n\t\t}\n\t}\n");
        break;
    }

    case TP_OP_DEFER: {
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n");
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t{\n\t\tsv := p.saves[len(p.saves)-1]\n"
            "\t\tp.saves = p.saves[:len(p.saves)-1]\n"
            "\t\tif sig == sigOk {\n"
            "\t\t\tp.slotEnqueue(");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, ", p.input[sv.pos:p.pos])\n\t\t}\n\t}\n");
        break;
    }

    case TP_OP_PARSE_DEFERRED: {
        uint32_t my = emit->label_counter++;
        uint32_t goal_idx = ir->max;
        uint32_t target_sym = (ir->min != TP_NO_INDEX && ir->min < grammar->rule_count)
            ? grammar->rules[ir->min].symbol : TP_NO_SYMBOL;
        tp_go_text(cursor, "\t{\n\t\tpdSc, pdSl := p.slotResolve(");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, ")\n\t\tif pdSc < 0 || len(p.slotScopes[pdSc][pdSl].items) == 0 {\n"
            "\t\t\tsig = sigOk\n\t\t\tgoto fpdd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t}\n\t\tp.pushSaveNow(0)\n"
            "\t\tsv := &p.saves[len(p.saves)-1]\n"
            "\t\tsv.slotScopeIdx = int32(pdSc)\n"
            "\t\tsv.slotIdx = int32(pdSl)\n"
            "\t\tsv.aux = 0\n\t}\nfpdl_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t{\n\t\tsv := &p.saves[len(p.saves)-1]\n"
            "\t\titems := p.slotScopes[sv.slotScopeIdx][sv.slotIdx].items\n"
            "\t\tif int(sv.aux) >= len(items) {\n"
            "\t\t\tp.saves = p.saves[:len(p.saves)-1]\n"
            "\t\t\tsig = sigOk\n\t\t\tgoto fpdd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t}\n");
        if (goal_idx != TP_NO_INDEX) {
            tp_go_text(cursor, "\t\tp.paramPush(");
            tp_go_u32(cursor, goal_idx);
            tp_go_text(cursor, ", items[sv.aux])\n");
        }
        tp_go_text(cursor, "\t}\n");
        if (target_sym != TP_NO_SYMBOL) {
            tp_go_emit_rule_call(emit, (tp_go_call_site){
                target_sym, TP_NO_SYMBOL, TP_NO_SYMBOL
            });
        } else {
            tp_go_text(cursor, "\tsig = sigFail\n");
        }
        if (goal_idx != TP_NO_INDEX) {
            tp_go_text(cursor, "\tp.paramPop(");
            tp_go_u32(cursor, goal_idx);
            tp_go_text(cursor, ")\n");
        }
        tp_go_text(cursor, "\tp.saves[len(p.saves)-1].aux++\n\tgoto fpdl_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\nfpdd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t;\n");
        break;
    }

    case TP_OP_SEQ: {
        uint32_t my = emit->label_counter++;
        uint32_t index;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\tsig = sigOk\n");
            break;
        }
        for (index = 0u; index < ir->child_count; index++) {
            if (index == 0u)
                emit->at_rule_root = at_root;
            tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                ir->children[index], TP_NO_SYMBOL, TP_NO_SYMBOL
            });
            if (emit->unit->uses_recover) {
                tp_go_text(cursor, "\tif sig != sigOk {\n"
                    "\t\tif p.recoverID >= 0 && p.pos >= len(p.input) && p.pos > p.recoverStart {\n"
                    "\t\t\tp.recoverInsert()\n"
                    "\t\t} else {\n\t\t\tsig = sigFail\n\t\t\tgoto fseq_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t\t}\n\t}\n");
            } else {
                tp_go_text(cursor, "\tif sig != sigOk {\n\t\tsig = sigFail\n\t\tgoto fseq_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t}\n");
            }
        }
        tp_go_text(cursor, "\tsig = sigOk\nfseq_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t;\n");
        break;
    }

    case TP_OP_CHOICE: {
        uint32_t my = emit->label_counter++;
        uint32_t index;
        if (ir->child_count == 0u) {
            tp_go_text(cursor, "\tsig = sigFail\n");
            break;
        }
        if (ir->child_count >= 2u && ir->child_count <= TP_GO_MAX_CHOICE_ALTS) {
            tp_choice_plan choice;
            tp_plan_build_choice(ir->children, ir->child_count, &choice);
            if (choice.used_mask == 0ULL) {
                tp_go_text(cursor, "\tp.");
                tp_go_unit_prefix(emit);
                tp_go_text(cursor, "consumeExtras()\n\tsig = sigFail\n");
                break;
            }
            {
                uint32_t       table_id = tp_go_intern_choice_table(emit->plan, &choice);
                tp_rule_target targets[TP_GO_MAX_CHOICE_ALTS];
                uint64_t       direct_mask = 0ULL;
                uint32_t       done_pc = 0u;
                int            use_direct;

                for (index = 0u; index < ir->child_count; index++) {
                    if ((choice.used_mask & (1ULL << index)) != 0ULL &&
                        tp_plan_unwrap_rule_call(grammar, ir->children[index], &targets[index])) {
                        direct_mask |= (1ULL << index);
                    }
                }
                use_direct = (!emit->unit->uses_slots && direct_mask != 0ULL);
                if (use_direct)
                    done_pc = ++emit->resume_pc;

                tp_go_text(cursor, "\t{\n"
                    "\t\tvar chN, chP, chS, chHB, chHL, chCE int\n"
                    "\t\tchN, chP, chS, chHB, chHL, chCE = len(p.nodes), p.pos, len(p.sinks), p.heldBase, len(p.held), p.contentEnd\n");
                if (!at_root) {
                    tp_go_text(cursor, "\t\tp.");
                    tp_go_unit_prefix(emit);
                    tp_go_text(cursor, "consumeExtras()\n");
                } else {
                    tp_go_text(cursor, "\t\tif p.heldBase < len(p.held) {\n\t\t\tp.flushHeld()\n\t\t}\n");
                }
                tp_go_text(cursor, "\t\tvar chM uint64\n"
                    "\t\tif p.pos < len(p.input) {\n\t\t\tchM = uint64(tpChTab_");
                tp_go_u32(cursor, table_id);
                tp_go_text(cursor, "[p.input[p.pos]])\n\t\t} else {\n\t\t\tchM = ");
                tp_go_u64_hex(cursor, choice.eof_mask);
                tp_go_text(cursor, "\n\t\t}\n\t\tif chM == 0 {\n"
                    "\t\t\tsig = sigFail\n\t\t\tgoto fchd_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t\t}\n");
                if (use_direct) {
                    tp_go_text(cursor, "\t\tif chM&(chM-1) == 0");
                    if (emit->unit->uses_recover)
                        tp_go_text(cursor, " && p.recoverID < 0");
                    if (direct_mask != choice.used_mask) {
                        tp_go_text(cursor, " && (chM&");
                        tp_go_u64_hex(cursor, direct_mask);
                        tp_go_text(cursor, ") != 0");
                    }
                    tp_go_text(cursor, " {\n\t\t\tfr.pc = ");
                    tp_go_u32(cursor, done_pc);
                    tp_go_text(cursor, "\n\t\t\tswitch bits.TrailingZeros64(chM) {\n");
                    for (index = 0u; index < ir->child_count; index++) {
                        uint32_t rule_index;
                        uint32_t call_field;
                        uint32_t call_alias;
                        if ((direct_mask & (1ULL << index)) == 0ULL)
                            continue;
                        rule_index = tp_go_rule_index(grammar, targets[index].symbol);
                        call_field = targets[index].has_field ? targets[index].field_symbol : site.field_symbol;
                        call_alias = targets[index].has_alias ? targets[index].alias_symbol : site.alias_symbol;
                        tp_go_text(cursor, "\t\t\tcase ");
                        tp_go_u32(cursor, index);
                        tp_go_text(cursor, ":\n\t\t\t\treturn p.");
                        tp_go_unit_prefix(emit);
                        tp_go_text(cursor, "pushCall(");
                        tp_go_u32(cursor, rule_index);
                        tp_go_text(cursor, ", ");
                        tp_go_unit_sym(emit, call_field);
                        tp_go_text(cursor, ", ");
                        tp_go_unit_sym(emit, call_alias);
                        tp_go_text(cursor, ")\n");
                    }
                    tp_go_text(cursor, "\t\t\t}\n\t\t}\n");
                }
                tp_go_text(cursor, "\t\tp.pushSave(chN, chP, chS, chHB, chHL, chCE, chM)\n");
                if (emit->unit->uses_recover) {
                    tp_go_text(cursor, "\t\tp.saves[len(p.saves)-1].recoverID = p.recoverID\n\t\tp.recoverID = -1\n");
                }
                tp_go_text(cursor, "\t}\nfchn_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, ":\n\t{\n\t\tsv := &p.saves[len(p.saves)-1]\n"
                    "\t\tif sv.mask == 0 {\n");
                if (emit->unit->uses_recover) {
                    tp_go_text(cursor, "\t\t\tp.recoverID = sv.recoverID\n");
                }
                tp_go_text(cursor, "\t\t\tp.saves = p.saves[:len(p.saves)-1]\n"
                    "\t\t\tsig = sigFail\n\t\t\tgoto fchd_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, "\n\t\t}\n"
                    "\t\talt := bits.TrailingZeros64(sv.mask)\n"
                    "\t\tsv.mask &= sv.mask - 1\n");
                if (emit->unit->uses_slots)
                    tp_go_text(cursor, "\t\tp.slotSavePush()\n");
                tp_go_text(cursor, "\t\tswitch alt {\n");
                for (index = 0u; index < ir->child_count; index++) {
                    if ((choice.used_mask & (1ULL << index)) == 0ULL)
                        continue;
                    tp_go_text(cursor, "\t\tcase ");
                    tp_go_u32(cursor, index);
                    tp_go_text(cursor, ":\n\t\t\tgoto fcha_");
                    tp_go_u32(cursor, my);
                    tp_go_byte(cursor, '_');
                    tp_go_u32(cursor, index);
                    tp_go_text(cursor, "\n");
                }
                tp_go_text(cursor, "\t\t}\n\t}\n");
                for (index = 0u; index < ir->child_count; index++) {
                    if ((choice.used_mask & (1ULL << index)) == 0ULL)
                        continue;
                    tp_go_text(cursor, "fcha_");
                    tp_go_u32(cursor, my);
                    tp_go_byte(cursor, '_');
                    tp_go_u32(cursor, index);
                    tp_go_text(cursor, ":\n");
                    tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                        ir->children[index], site.field_symbol, site.alias_symbol
                    });
                    tp_go_text(cursor, "\tif sig == sigOk {\n");
                    if (emit->unit->uses_slots)
                        tp_go_text(cursor, "\t\tp.slotSaveCommitPop()\n");
                    tp_go_text(cursor, "\t\tgoto fchc_");
                    tp_go_u32(cursor, my);
                    tp_go_text(cursor, "\n\t}\n");
                    if (emit->unit->uses_slots)
                        tp_go_text(cursor, "\tp.slotSaveRestorePop()\n");
                    tp_go_text(cursor, "\tp.restoreTopSave()\n\tgoto fchn_");
                    tp_go_u32(cursor, my);
                    tp_go_text(cursor, "\n");
                }
                tp_go_text(cursor, "fchc_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, ":\n");
                if (emit->unit->uses_recover) {
                    tp_go_text(cursor, "\tp.recoverID = p.saves[len(p.saves)-1].recoverID\n");
                }
                tp_go_text(cursor, "\tp.saves = p.saves[:len(p.saves)-1]\n");
                if (use_direct) {
                    tp_go_text(cursor, "\tgoto fchd_");
                    tp_go_u32(cursor, my);
                    tp_go_text(cursor, "\nR");
                    tp_go_u32(cursor, done_pc);
                    tp_go_text(cursor, ":\n\tsig = p.retSig\n");
                }
                tp_go_text(cursor, "fchd_");
                tp_go_u32(cursor, my);
                tp_go_text(cursor, ":\n\t;\n");
                break;
            }
        }
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\tp.saves[len(p.saves)-1].recoverID = p.recoverID\n\tp.recoverID = -1\n");
        }
        tp_go_text(cursor, "\tp.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "consumeExtras()\n");
        for (index = 0u; index < ir->child_count; index++) {
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\tp.slotSavePush()\n");
            tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                ir->children[index], site.field_symbol, site.alias_symbol
            });
            tp_go_text(cursor, "\tif sig == sigOk {\n");
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\t\tp.slotSaveCommitPop()\n");
            tp_go_text(cursor, "\t\tgoto fchd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
            if (emit->unit->uses_slots)
                tp_go_text(cursor, "\tp.slotSaveRestorePop()\n");
            tp_go_text(cursor, "\tp.restoreTopSave()\n");
        }
        tp_go_text(cursor, "\tsig = sigFail\nfchd_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\tp.recoverID = p.saves[len(p.saves)-1].recoverID\n");
        }
        tp_go_text(cursor, "\tp.saves = p.saves[:len(p.saves)-1]\n");
        break;
    }

    case TP_OP_REPEAT: {
        uint32_t     my = emit->label_counter++;
        const tp_ir *child = ir->child_count >= 1u ? ir->children[0] : 0;
        int          can_reject = tp_go_has_first_reject(emit->unit, child);
        if (ir->min == 0u && can_reject) {
            tp_go_text(cursor, "\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\tsig = sigOk\n\t\tgoto frpd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
        }
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\tp.saves[len(p.saves)-1].recoverID = p.recoverID\n\tp.recoverID = -1\n");
        }
        tp_go_text(cursor, "frpl_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n");
        if (ir->max != 0u) {
            tp_go_text(cursor, "\tif p.saves[len(p.saves)-1].aux >= ");
            tp_go_u32(cursor, ir->max);
            tp_go_text(cursor, " {\n\t\tgoto frpe_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
        }
        tp_go_text(cursor, "\tp.refreshTopSave()\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\tp.slotSavePush()\n");
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            child, TP_NO_SYMBOL, TP_NO_SYMBOL
        });
        tp_go_text(cursor, "\tif sig != sigOk || p.pos == int(p.saves[len(p.saves)-1].pos) {\n");
        if (emit->unit->uses_slots) {
            tp_go_text(cursor, "\t\tif sig != sigOk {\n\t\t\tp.slotSaveRestorePop()\n"
                "\t\t} else {\n\t\t\tp.slotSaveCommitPop()\n\t\t}\n");
        }
        tp_go_text(cursor, "\t\tp.restoreTopSave()\n\t\tgoto frpe_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t}\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\tp.slotSaveCommitPop()\n");
        tp_go_text(cursor, "\tp.saves[len(p.saves)-1].aux++\n");
        if (can_reject) {
            tp_go_text(cursor, "\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\tgoto frpe_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
        }
        tp_go_text(cursor, "\tgoto frpl_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\nfrpe_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n\t{\n\t\tsv := &p.saves[len(p.saves)-1]\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\t\tp.recoverID = sv.recoverID\n");
        }
        if (ir->min > 0u) {
            tp_go_text(cursor, "\t\tif sv.aux >= ");
            tp_go_u32(cursor, ir->min);
            tp_go_text(cursor, " {\n\t\t\tsig = sigOk\n\t\t} else {\n\t\t\tsig = sigFail\n\t\t}\n");
        } else {
            tp_go_text(cursor, "\t\t_ = sv\n\t\tsig = sigOk\n");
        }
        tp_go_text(cursor, "\t\tp.saves = p.saves[:len(p.saves)-1]\n\t}\n");
        if (ir->min == 0u && can_reject) {
            tp_go_text(cursor, "frpd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, ":\n\t;\n");
        }
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t     my = emit->label_counter++;
        const tp_ir *child = ir->child_count >= 1u ? ir->children[0] : 0;
        int          can_reject = tp_go_has_first_reject(emit->unit, child);
        if (can_reject) {
            tp_go_text(cursor, "\tif ");
            tp_go_emit_first_reject(emit, child);
            tp_go_text(cursor, " {\n\t\tsig = sigOk\n\t\tgoto fopd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, "\n\t}\n");
        }
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\tp.saves[len(p.saves)-1].recoverID = p.recoverID\n\tp.recoverID = -1\n");
        }
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\tp.slotSavePush()\n");
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            child, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\tif sig != sigOk {\n");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, "\t\tp.slotSaveRestorePop()\n");
        tp_go_text(cursor, "\t\tp.restoreTopSave()\n\t}");
        if (emit->unit->uses_slots)
            tp_go_text(cursor, " else {\n\t\tp.slotSaveCommitPop()\n\t}");
        tp_go_text(cursor, "\n");
        if (emit->unit->uses_recover) {
            tp_go_text(cursor, "\tp.recoverID = p.saves[len(p.saves)-1].recoverID\n");
        }
        tp_go_text(cursor, "\tp.saves = p.saves[:len(p.saves)-1]\n\tsig = sigOk\n");
        if (can_reject) {
            tp_go_text(cursor, "fopd_");
            tp_go_u32(cursor, my);
            tp_go_text(cursor, ":\n\t;\n");
        }
        break;
    }

    case TP_OP_GOAL:
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n"
            "\tp.saves[len(p.saves)-1].aux = p.activeGoal\n"
            "\tp.activeGoal = ");
        tp_go_unit_sym(emit, ir->symbol);
        tp_go_text(cursor, "\n");
        emit->at_rule_root = at_root;
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\tp.activeGoal = p.saves[len(p.saves)-1].aux\n"
            "\tp.saves = p.saves[:len(p.saves)-1]\n");
        break;

    case TP_OP_CONTEXT: {
        uint32_t my = emit->label_counter++;
        int scoped = ir->max == TP_CONTEXT_WITH || ir->max == TP_CONTEXT_WITHOUT;
        if (scoped) {
            tp_go_text(cursor, "\tp.pushSaveNow(0)\n"
                "\tp.saves[len(p.saves)-1].aux = int32(p.context)\n");
            tp_go_context_change(cursor, ir);
        } else {
            tp_go_context_test(cursor, ir, my);
        }
        emit->at_rule_root = at_root;
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        if (scoped) {
            tp_go_text(cursor, "\tp.context = uint32(p.saves[len(p.saves)-1].aux)\n"
                "\tp.saves = p.saves[:len(p.saves)-1]\n");
        } else {
            tp_go_text(cursor, "ctxDone_"); tp_go_u32(cursor, my); tp_go_text(cursor, ":\n\t;\n");
        }
        break;
    }

    case TP_OP_NO_EXTRAS:
        tp_go_text(cursor, "\tp.pushSaveNow(0)\n"
            "\tif p.noExtras {\n\t\tp.saves[len(p.saves)-1].aux = 1\n\t}\n"
            "\tp.noExtras = ");
        tp_go_text(cursor, ir->min == 0u ? "true\n" : "false\n");
        emit->at_rule_root = at_root;
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\tp.noExtras = p.saves[len(p.saves)-1].aux != 0\n"
            "\tp.saves = p.saves[:len(p.saves)-1]\n");
        break;

    case TP_OP_RECOVER: {
        uint32_t my = emit->label_counter++;
        uint32_t rec_id = tp_go_intern_recover(emit->plan, emit->unit, ir);
        tp_go_text(cursor, "\tp.pushRecoverSave()\nfrct_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, ":\n");
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            ir->child_count >= 1u ? ir->children[0] : 0, site.field_symbol, site.alias_symbol
        });
        tp_go_text(cursor, "\t{\n\t\tsv := &p.saves[len(p.saves)-1]\n"
            "\t\tif sig != sigOk && sv.aux == 0 {\n"
            "\t\t\tsv.aux = 1\n"
            "\t\t\tp.restoreTopSave()\n"
            "\t\t\tp.recoverID = ");
        tp_go_u32(cursor, rec_id);
        tp_go_text(cursor, "\n\t\t\tp.recoverFired = false\n"
            "\t\t\tp.recoverStart = int(sv.pos)\n"
            "\t\t\tgoto frct_");
        tp_go_u32(cursor, my);
        tp_go_text(cursor, "\n\t\t}\n"
            "\t\tp.recoverID = sv.recoverID\n"
            "\t\tp.recoverFired = sv.recoverFired\n"
            "\t\tp.recoverStart = sv.recoverStart\n"
            "\t\tp.saves = p.saves[:len(p.saves)-1]\n\t}\n");
        break;
    }

    case TP_OP_NOT: {
        uint32_t my = emit->label_counter++;
        char     done_label[40];
        tp_go_make_name(done_label, "fnrd_", my);
        tp_go_emit_not_guard(emit, ir->child_count >= 1u ? ir->children[0] : 0, done_label);
        if (ir->child_count < 2u || ir->children[1] == 0) {
            tp_go_text(cursor, "\tsig = sigFail\n");
        } else {
            tp_go_emit_flat_ir(emit, (tp_go_ir_site){
                ir->children[1], site.field_symbol, site.alias_symbol
            });
        }
        tp_go_text(cursor, done_label);
        tp_go_text(cursor, ":\n\t;\n");
        break;
    }

    default:
        tp_go_text(cursor, "\tsig = sigFail\n");
        break;
    }
}

/* ====================================================================== */
/* Per-rule and collapsed-ladder Go function emitters.                    */
/* ====================================================================== */

static void tp_go_emit_rule_fn(tp_go_emit *emit, uint32_t reach_index)
{
    tp_go_cursor       *cursor = emit->cursor;
    const tp_go_unit   *unit = emit->unit;
    uint32_t            symbol = unit->reach.rule_symbols[reach_index];
    uint32_t            rule_index = tp_go_rule_index(unit->grammar, symbol);
    const tp_rule_def  *rule = &unit->grammar->rules[rule_index];
    uint32_t            resumes = unit->rule_resumes[reach_index];
    uint32_t            pc;

    emit->label_counter = 0u;
    emit->resume_pc = 0u;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "rule_");
    tp_go_u32(cursor, rule_index);
    tp_go_text(cursor, "(fr *tpFrame) int {\n"
        "\tvar sig int\n");
    if (resumes > 0u) {
        tp_go_text(cursor, "\tswitch fr.pc {\n");
        for (pc = 1u; pc <= resumes; pc++) {
            tp_go_text(cursor, "\tcase ");
            tp_go_u32(cursor, pc);
            tp_go_text(cursor, ":\n\t\tgoto R");
            tp_go_u32(cursor, pc);
            tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t}\n");
    } else {
        tp_go_text(cursor, "\t_ = fr\n");
    }
    emit->at_rule_root = 1;
    tp_go_emit_flat_ir(emit, (tp_go_ir_site){
        rule->body, TP_NO_SYMBOL, TP_NO_SYMBOL
    });
    tp_go_text(cursor, "\treturn sig\n}\n\n");
}

static void tp_go_emit_ladder_fn(tp_go_emit *emit, uint32_t ladder_index)
{
    tp_go_cursor     *cursor = emit->cursor;
    const tp_go_unit *unit = emit->unit;
    const tp_ladder  *ladder = &unit->ladders.ladders[ladder_index];
    uint32_t          length = ladder->length;
    uint32_t          resumes = unit->ladder_resumes[ladder_index];
    uint32_t          base_rule_index = tp_go_rule_index(unit->grammar, ladder->base_symbol);
    uint32_t          u0_mask = ladder->steps[0].union_mask_id;
    int               u0_peek = tp_go_mask_disjoint_space(unit,
                                    emit->plan->masks[u0_mask].bits);
    uint32_t          pc;
    uint32_t          step_iter;

    emit->label_counter = 0u;
    emit->resume_pc = 0u;

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "ladder_");
    tp_go_u32(cursor, ladder_index);
    tp_go_text(cursor, "(fr *tpFrame) int {\n"
        "\tvar sig int\n");
    if (resumes > 0u) {
        tp_go_text(cursor, "\tswitch fr.pc {\n");
        for (pc = 1u; pc <= resumes; pc++) {
            tp_go_text(cursor, "\tcase ");
            tp_go_u32(cursor, pc);
            tp_go_text(cursor, ":\n\t\tgoto R");
            tp_go_u32(cursor, pc);
            tp_go_text(cursor, "\n");
        }
        tp_go_text(cursor, "\t}\n");
    }
    {
        uint32_t base_pc = ++emit->resume_pc;
        tp_go_text(cursor, "\tfr.pc = ");
        tp_go_u32(cursor, base_pc);
        tp_go_text(cursor, "\n\treturn p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "pushCall(");
        tp_go_u32(cursor, base_rule_index);
        tp_go_text(cursor, ", ");
        if (ladder->steps[length - 1u].has_head_field)
            tp_go_unit_sym(emit, ladder->steps[length - 1u].head_field);
        else
            tp_go_text(cursor, "noSym");
        tp_go_text(cursor, ", noSym)\nR");
        tp_go_u32(cursor, base_pc);
        tp_go_text(cursor, ":\n\tsig = p.retSig\n"
            "\tif sig != sigOk {\n\t\treturn sigFail\n\t}\n"
            "\tif len(p.sinks)-int(fr.sinkBase) == 1 && p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, u0_peek ? "firstRejectMaskPeek(&tpMask_" : "firstRejectMask(&tpMask_");
        tp_go_u32(cursor, u0_mask);
        tp_go_text(cursor, ") {\n"
            "\t\tp.nodes[p.sinks[fr.sinkBase]*nodeStride+slotField] = fr.field\n"
            "\t\tfr.flags |= flagLadderDone\n"
            "\t\treturn sigOk\n\t}\n");
    }

    for (step_iter = length; step_iter > 0u; step_iter--) {
        uint32_t              step = step_iter - 1u;
        const tp_ladder_step *st = &ladder->steps[step];
        emit->at_rule_root = 0;
        tp_go_emit_flat_ir(emit, (tp_go_ir_site){
            st->tail, TP_NO_SYMBOL, TP_NO_SYMBOL
        });
        if (step == 0u) {
            tp_go_text(cursor, "\tif len(p.sinks)-int(fr.sinkBase) == 1 {\n"
                "\t\tp.nodes[p.sinks[fr.sinkBase]*nodeStride+slotField] = fr.field\n"
                "\t} else {\n"
                "\t\tp.wrapLazyHidden(int(fr.sinkBase), ");
            tp_go_unit_sym(emit, st->symbol);
            tp_go_text(cursor, ", fr.field, fr.startByte)\n"
                "\t}\n"
                "\tfr.flags |= flagLadderDone\n"
                "\treturn sigOk\n");
        } else {
            const tp_ladder_step *parent = &ladder->steps[step - 1u];
            tp_go_text(cursor, "\t{\n\t\tldField := int32(");
            if (parent->has_head_field)
                tp_go_unit_sym(emit, parent->head_field);
            else
                tp_go_text(cursor, "noSym");
            tp_go_text(cursor, ")\n\t\tif fr.ladderStep == ");
            tp_go_u32(cursor, step);
            tp_go_text(cursor, " {\n\t\t\tldField = fr.field\n\t\t}\n"
                "\t\tif len(p.sinks)-int(fr.sinkBase) == 1 {\n"
                "\t\t\tp.nodes[p.sinks[fr.sinkBase]*nodeStride+slotField] = ldField\n"
                "\t\t} else {\n"
                "\t\t\tp.wrapLazyHidden(int(fr.sinkBase), ");
            tp_go_unit_sym(emit, st->symbol);
            tp_go_text(cursor, ", ldField, fr.startByte)\n"
                "\t\t}\n\t}\n"
                "\tif fr.ladderStep == ");
            tp_go_u32(cursor, step);
            tp_go_text(cursor, " {\n\t\tfr.flags |= flagLadderDone\n\t\treturn sigOk\n\t}\n"
                "\tif p.");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, u0_peek ? "firstRejectMaskPeek(&tpMask_" : "firstRejectMask(&tpMask_");
            tp_go_u32(cursor, u0_mask);
            tp_go_text(cursor, ") {\n"
                "\t\tp.nodes[p.sinks[fr.sinkBase]*nodeStride+slotField] = fr.field\n"
                "\t\tfr.flags |= flagLadderDone\n"
                "\t\treturn sigOk\n\t}\n");
        }
    }
    tp_go_text(cursor, "}\n\n");
}

/* ====================================================================== */
/* Static Go constant tables.                                             */
/* ====================================================================== */

static void tp_go_emit_tables(tp_go_emit *emit)
{
    tp_go_cursor     *cursor = emit->cursor;
    const tp_go_plan *plan = emit->plan;
    uint32_t          index;
    uint32_t          item;

    tp_go_text(cursor, "var tpSymbolNames = [...]string{\n");
    for (index = 0u; index < plan->symtab.count; index++) {
        tp_go_byte(cursor, '\t');
        tp_go_string_literal(cursor, plan->symtab.names[index]);
        tp_go_text(cursor, ",\n");
    }
    tp_go_text(cursor, "}\n\n");

    for (index = 0u; index < plan->class_count; index++) {
        tp_go_text(cursor, "var tpClass_");
        tp_go_u32(cursor, index);
        tp_go_text(cursor, " = [256]uint8{");
        for (item = 0u; item < 256u; item++) {
            if (item % 32u == 0u)
                tp_go_text(cursor, "\n\t");
            tp_go_byte(cursor, plan->classes[index].bytes[item] ? '1' : '0');
            tp_go_byte(cursor, ',');
        }
        tp_go_text(cursor, "\n}\n\n");
    }

    for (index = 0u; index < plan->mask_count; index++) {
        tp_go_text(cursor, "var tpMask_");
        tp_go_u32(cursor, index);
        tp_go_text(cursor, " = [32]uint8{");
        for (item = 0u; item < 32u; item++) {
            if (item % 16u == 0u)
                tp_go_text(cursor, "\n\t");
            tp_go_u32(cursor, (uint32_t)plan->masks[index].bits[item]);
            tp_go_byte(cursor, ',');
        }
        tp_go_text(cursor, "\n}\n\n");
    }

    for (index = 0u; index < plan->choice_count; index++) {
        const tp_go_choice_table *table = &plan->choices[index];
        const char *go_type = table->width == 1u ? "uint8"
                            : table->width == 2u ? "uint16"
                            : table->width == 4u ? "uint32" : "uint64";
        uint32_t per_line = table->width <= 2u ? 16u : 8u;
        tp_go_text(cursor, "var tpChTab_");
        tp_go_u32(cursor, index);
        tp_go_text(cursor, " = [256]");
        tp_go_text(cursor, go_type);
        tp_go_text(cursor, "{");
        for (item = 0u; item < 256u; item++) {
            if (item % per_line == 0u)
                tp_go_text(cursor, "\n\t");
            tp_go_u64_hex(cursor, table->entries[item]);
            tp_go_byte(cursor, ',');
        }
        tp_go_text(cursor, "\n}\n\n");
    }

    if (plan->recover_count > 0u) {
        tp_go_text(cursor, "var tpRecoverSpecs = [...]tpRecoverSpec{\n");
        for (index = 0u; index < plan->recover_count; index++) {
            const tp_ir *ir = plan->recovers[index].ir;
            tp_go_text(cursor, "\t{kind: ");
            tp_go_symbol(cursor, plan->recovers[index].kind_symbol);
            tp_go_text(cursor, ", message: ");
            tp_go_string_literal(cursor, ir->recover_message);
            tp_go_text(cursor, ", help: ");
            tp_go_string_literal(cursor, ir->recover_help);
            tp_go_text(cursor, ", label: ");
            tp_go_string_literal(cursor, ir->recover_label);
            tp_go_text(cursor, "},\n");
        }
        tp_go_text(cursor, "}\n\n");
    }
}

/* ====================================================================== */
/* Per-unit trampoline, pushCall (tail + ladders), dispatch, and parse.   */
/* ====================================================================== */

static void tp_go_emit_push_call(tp_go_emit *emit)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tp_go_unit        *unit = emit->unit;
    const tinyparse_grammar *grammar = unit->grammar;
    uint32_t                 reach_index;

    tp_go_text(cursor, "var ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "ruleTable = [...]tpRuleMeta{\n");
    for (reach_index = 0u; reach_index < grammar->rule_count; reach_index++) {
        uint32_t step = 0u;
        int      lid = tp_go_find_ladder_entry(unit, grammar->rules[reach_index].symbol, &step);
        tp_go_text(cursor, "\t{symbol: ");
        tp_go_unit_sym(emit, grammar->rules[reach_index].symbol);
        tp_go_text(cursor, ", ladderID: ");
        if (lid >= 0) {
            tp_go_u32(cursor, (uint32_t)lid);
            tp_go_text(cursor, ", ladderStep: ");
            tp_go_u32(cursor, step);
        } else {
            tp_go_text(cursor, "-1");
        }
        tp_go_text(cursor, ", flags: ");
        tp_go_u32(cursor, grammar->rules[reach_index].flags);
        if (emit->plan->uses_slots) {
            tp_go_text(cursor, ", slotCount: ");
            tp_go_u32(cursor, grammar->rules[reach_index].slot_count);
        }
        tp_go_text(cursor, "},\n");
    }
    tp_go_text(cursor, "}\n\nfunc (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "pushCall(ruleID int32, field, alias int32) int {\n"
        "\tsavedNodes := int32(len(p.nodes))\n"
        "\tsavedPos := int32(p.pos)\n"
        "\tsavedSink := int32(len(p.sinks))\n"
        "\tsavedHeldBase := int32(p.heldBase)\n"
        "\tsavedHeldLen := int32(len(p.held))\n"
        "\tsavedContent := int32(p.contentEnd)\n");

    {
        int any_tail = 0;
        for (reach_index = 0u; reach_index < unit->reach.rule_count; reach_index++) {
            uint32_t ri = tp_go_rule_index(grammar, unit->reach.rule_symbols[reach_index]);
            if (ri != TP_NO_INDEX && unit->tail_plans[ri].kind != TP_TAIL_NONE) {
                any_tail = 1;
                break;
            }
        }
        if (any_tail) {
            tp_go_text(cursor, "\tif alias == noSym && p.heldBase == len(p.held) {\n"
                "\t\tfor {\n"
                "\t\t\tswitch ruleID {\n");
            for (reach_index = 0u; reach_index < unit->reach.rule_count; reach_index++) {
                uint32_t symbol = unit->reach.rule_symbols[reach_index];
                uint32_t ri = tp_go_rule_index(grammar, symbol);
                const tp_tail_plan *tail = &unit->tail_plans[ri];
                if (tail->kind == TP_TAIL_DIRECT) {
                    uint32_t target_ri = tp_go_rule_index(grammar, tail->direct_symbol);
                    if (target_ri == TP_NO_INDEX)
                        continue;
                    tp_go_text(cursor, "\t\t\tcase ");
                    tp_go_u32(cursor, ri);
                    tp_go_text(cursor, ":\n\t\t\t\truleID = ");
                    tp_go_u32(cursor, target_ri);
                    tp_go_text(cursor, "\n\t\t\t\tcontinue\n");
                } else if (tail->kind == TP_TAIL_CHOICE) {
                    uint32_t table_id = tp_go_intern_choice_table(emit->plan, &tail->choice);
                    uint32_t alt;
                    tp_go_text(cursor, "\t\t\tcase ");
                    tp_go_u32(cursor, ri);
                    tp_go_text(cursor, ":\n\t\t\t\tp.");
                    tp_go_unit_prefix(emit);
                    tp_go_text(cursor, "consumeExtras()\n"
                        "\t\t\t\tif p.heldBase == len(p.held) {\n"
                        "\t\t\t\t\tvar tm uint64\n"
                        "\t\t\t\t\tif p.pos < len(p.input) {\n"
                        "\t\t\t\t\t\ttm = uint64(tpChTab_");
                    tp_go_u32(cursor, table_id);
                    tp_go_text(cursor, "[p.input[p.pos]])\n\t\t\t\t\t} else {\n\t\t\t\t\t\ttm = ");
                    tp_go_u64_hex(cursor, tail->choice.eof_mask);
                    tp_go_text(cursor, "\n\t\t\t\t\t}\n"
                        "\t\t\t\t\tif tm != 0 && tm&(tm-1) == 0 && (tm&");
                    tp_go_u64_hex(cursor, tail->tail_mask);
                    tp_go_text(cursor, ") != 0 {\n"
                        "\t\t\t\t\t\tswitch bits.TrailingZeros64(tm) {\n");
                    for (alt = 0u; alt < tail->alt_count; alt++) {
                        uint32_t target_ri;
                        if ((tail->tail_mask & (1ULL << alt)) == 0ULL)
                            continue;
                        target_ri = tp_go_rule_index(grammar, tail->target_symbols[alt]);
                        if (target_ri == TP_NO_INDEX)
                            continue;
                        tp_go_text(cursor, "\t\t\t\t\t\tcase ");
                        tp_go_u32(cursor, alt);
                        tp_go_text(cursor, ":\n\t\t\t\t\t\t\truleID = ");
                        tp_go_u32(cursor, target_ri);
                        tp_go_text(cursor, "\n\t\t\t\t\t\t\tcontinue\n");
                    }
                    tp_go_text(cursor, "\t\t\t\t\t\t}\n\t\t\t\t\t}\n\t\t\t\t}\n");
                }
            }
            tp_go_text(cursor, "\t\t\t}\n\t\t\tbreak\n\t\t}\n\t}\n");
        }
    }

    tp_go_text(cursor, "\tmeta := ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "ruleTable[ruleID]\n"
        "\tladderID := int16(-1)\n"
        "\tladderStep := int16(0)\n"
        "\tif alias == noSym && p.heldBase == len(p.held) && meta.ladderID >= 0 {\n"
        "\t\tladderID = meta.ladderID\n"
        "\t\tladderStep = meta.ladderStep\n"
        "\t}\n"
        "\tkind := meta.symbol\n"
        "\tmarks := meta.flags\n"
        "\tif alias != noSym {\n"
        "\t\tkind = alias\n"
        "\t\tmarks = 0\n"
        "\t}\n"
        "\tp.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "consumeExtras()\n"
        "\tn := len(p.frames)\n"
        "\tif n < cap(p.frames) {\n"
        "\t\tp.frames = p.frames[:n+1]\n"
        "\t} else {\n"
        "\t\tp.frames = append(p.frames, tpFrame{})\n"
        "\t}\n"
        "\tfr := &p.frames[n]\n"
        "\tfr.ruleID = ruleID\n"
        "\tfr.pc = 0\n"
        "\tfr.ladderID = ladderID\n"
        "\tfr.ladderStep = ladderStep\n"
        "\tfr.flags = marks\n"
        "\tfr.kind = kind\n"
        "\tfr.field = field\n"
        "\tfr.savedNodes = savedNodes\n"
        "\tfr.savedPos = savedPos\n"
        "\tfr.savedSink = savedSink\n"
        "\tfr.savedHeldBase = savedHeldBase\n"
        "\tfr.savedHeldLen = savedHeldLen\n"
        "\tfr.savedContent = savedContent\n");
    if (emit->plan->uses_slots) {
        tp_go_text(cursor, "\tfr.slotCount = meta.slotCount\n"
            "\tif meta.slotCount > 0 {\n"
            "\t\tp.slotScopePush(int(meta.slotCount))\n\t}\n");
    }
    tp_go_text(cursor,
        "\tif ladderID >= 0 || (marks&ruleTransparent) != 0 || (marks&ruleHidden) != 0 {\n"
        "\t\tfr.sinkBase = int32(len(p.sinks))\n"
        "\t\tfr.startByte = int32(p.contentEnd)\n"
        "\t\tif ladderID < 0 && (marks&ruleTransparent) == 0 {\n"
        "\t\t\tfr.flags |= flagLazyHidden\n"
        "\t\t}\n"
        "\t} else {\n"
        "\t\tstart := int32(p.contentEnd)\n"
        "\t\tfr.node = p.pushNode(kind, field, start, start)\n"
        "\t\tfr.sinkBase = int32(len(p.sinks))\n"
        "\t}\n"
        "\treturn sigCall\n"
        "}\n\n");
}

static void tp_go_emit_dispatch(tp_go_emit *emit)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tp_go_unit        *unit = emit->unit;
    const tinyparse_grammar *grammar = unit->grammar;
    uint32_t                 index;

    if (unit->ladders.count > 0u) {
        tp_go_text(cursor, "var ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "ladderFns [");
        tp_go_u32(cursor, unit->ladders.count);
        tp_go_text(cursor, "]func(*Parser, *tpFrame) int\n");
    }
    tp_go_text(cursor, "var ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "ruleFns [");
    tp_go_u32(cursor, grammar->rule_count);
    tp_go_text(cursor, "]func(*Parser, *tpFrame) int\n\nfunc init() {\n");
    if (unit->ladders.count > 0u) {
        tp_go_text(cursor, "\t");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "ladderFns = [");
        tp_go_u32(cursor, unit->ladders.count);
        tp_go_text(cursor, "]func(*Parser, *tpFrame) int{\n");
        for (index = 0u; index < unit->ladders.count; index++) {
            tp_go_text(cursor, "\t\t(*Parser).");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "ladder_");
            tp_go_u32(cursor, index);
            tp_go_text(cursor, ",\n");
        }
        tp_go_text(cursor, "\t}\n");
    }
    tp_go_text(cursor, "\t");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "ruleFns = [");
    tp_go_u32(cursor, grammar->rule_count);
    tp_go_text(cursor, "]func(*Parser, *tpFrame) int{\n");
    for (index = 0u; index < grammar->rule_count; index++) {
        if (tp_go_reach_has(unit->reach.rule_symbols, unit->reach.rule_count,
                            grammar->rules[index].symbol)) {
            tp_go_text(cursor, "\t\t");
            tp_go_u32(cursor, index);
            tp_go_text(cursor, ": (*Parser).");
            tp_go_unit_prefix(emit);
            tp_go_text(cursor, "rule_");
            tp_go_u32(cursor, index);
            tp_go_text(cursor, ",\n");
        }
    }
    tp_go_text(cursor, "\t}\n}\n\n");
}

static void tp_go_emit_unit_run(tp_go_emit *emit)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tp_go_unit        *unit = emit->unit;
    const tinyparse_grammar *grammar = unit->grammar;
    uint32_t                 start_rule_index = tp_go_rule_index(grammar, unit->start_symbol);
    uint32_t                 start_slots = (start_rule_index != TP_NO_INDEX)
        ? grammar->rules[start_rule_index].slot_count : 0u;
    int                      use_fast_peek =
        (unit->fast_peek_eligible && unit->space_fast_class_id != TP_NO_INDEX);

    tp_go_text(cursor, "func (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "runStart() int {\n"
        "\tp.frames = p.frames[:0]\n"
        "\tp.saves = p.saves[:0]\n");
    if (start_slots > 0u) {
        tp_go_text(cursor, "\tp.slotScopePush(");
        tp_go_u32(cursor, start_slots);
        tp_go_text(cursor, ")\n");
    }
    tp_go_text(cursor, "\tp.frames = append(p.frames, tpFrame{\n"
        "\t\truleID:   ");
    tp_go_u32(cursor, start_rule_index);
    tp_go_text(cursor, ",\n"
        "\t\tladderID: -1,\n"
        "\t\tkind:     ");
    tp_go_unit_sym(emit, unit->start_symbol);
    tp_go_text(cursor, ",\n"
        "\t\tfield:    noSym,\n"
        "\t\tflags:    flagLadderDone,\n"
        "\t})\n"
        "\tfor len(p.frames) > 0 {\n"
        "\t\tfr := &p.frames[len(p.frames)-1]\n");
    if (unit->ladders.count > 0u) {
        tp_go_text(cursor, "\t\tvar sig int\n"
            "\t\tif fr.ladderID >= 0 {\n"
            "\t\t\tsig = ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "ladderFns[fr.ladderID](p, fr)\n"
            "\t\t} else {\n"
            "\t\t\tsig = ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "ruleFns[fr.ruleID](p, fr)\n"
            "\t\t}\n");
    } else {
        tp_go_text(cursor, "\t\tsig := ");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "ruleFns[fr.ruleID](p, fr)\n");
    }
    tp_go_text(cursor,
        "\t\tif sig == sigCall {\n"
        "\t\t\tcontinue\n"
        "\t\t}\n"
        "\t\tif len(p.frames) == 1 {\n"
        "\t\t\tp.frames = p.frames[:0]\n");
    if (start_slots > 0u) {
        tp_go_text(cursor, "\t\t\tp.slotScopePop()\n");
    }
    tp_go_text(cursor, "\t\t\treturn sig\n"
        "\t\t}\n"
        "\t\tp.exitFrame(sig)\n"
        "\t\tp.retSig = sig\n"
        "\t}\n");
    if (start_slots > 0u) {
        tp_go_text(cursor, "\tp.slotScopePop()\n");
    }
    tp_go_text(cursor, "\treturn sigFail\n}\n\nfunc (p *Parser) ");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "parse(input []byte) (*Tree, []Diagnostic, bool) {\n"
        "\troot := p.resetState(input, ");
    tp_go_unit_sym(emit, unit->start_symbol);
    tp_go_text(cursor, ", ");
    tp_go_text(cursor, use_fast_peek ? "true" : "false");
    tp_go_text(cursor, ")\n\tsig := p.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "runStart()\n");
    if (use_fast_peek) {
        tp_go_text(cursor, "\tif sig != sigOk && p.fastPeek {\n"
            "\t\troot = p.resetState(input, ");
        tp_go_unit_sym(emit, unit->start_symbol);
        tp_go_text(cursor, ", false)\n\t\tsig = p.");
        tp_go_unit_prefix(emit);
        tp_go_text(cursor, "runStart()\n\t}\n");
    }
    tp_go_text(cursor, "\tif sig != sigOk {\n"
        "\t\tep := int32(p.errorPosition())\n"
        "\t\tee := ep\n"
        "\t\tif int(ep) < len(input) {\n"
        "\t\t\tee = ep + 1\n"
        "\t\t}\n"
        "\t\tp.addDiag(\"parse.syntax\", \"error: unexpected input\", p.expectedHelp(), \"parse failed here\", ep, ee)\n"
        "\t\tp.closeNode(root, 0)\n"
        "\t\treturn p.makeTree(input, root), p.diags, false\n"
        "\t}\n"
        "\tp.");
    tp_go_unit_prefix(emit);
    tp_go_text(cursor, "consumeExtras()\n"
        "\tif p.heldBase < len(p.held) {\n"
        "\t\tp.flushHeld()\n"
        "\t}\n"
        "\tp.closeNode(root, 0)\n"
        "\tp.nodes[int(root)*nodeStride+slotEnd] = int32(len(input))\n"
        "\tif p.pos < len(input) {\n"
        "\t\tp.addDiag(\"parse.trailing\", \"error: unexpected trailing input\", \"\", \"unexpected here\", int32(p.pos), int32(p.pos+1))\n"
        "\t\treturn p.makeTree(input, root), p.diags, false\n"
        "\t}\n"
        "\treturn p.makeTree(input, root), p.diags, len(p.diags) == 0\n"
        "}\n\n");
}

static void tp_go_emit_runtime(tp_go_emit *emit)
{
    tp_go_cursor            *cursor = emit->cursor;
    const tp_go_plan        *plan = emit->plan;
    const tinyparse_grammar *root_grammar = plan->units[0].grammar;
    uint32_t                 unit_index;

    tp_go_text(cursor, "// Code generated by tinyparse -- DO NOT EDIT.\n\npackage ");
    if (!plan->library_mode) {
        tp_go_text(cursor, "main");
    } else if (plan->package_name.length > 0u) {
        tp_go_package_slug(cursor, plan->package_name);
    } else if (root_grammar->name_symbol != TP_NO_SYMBOL) {
        tp_go_package_slug(cursor, tp_intern_name(&root_grammar->interner, root_grammar->name_symbol));
    } else {
        tp_go_text(cursor, "parser");
    }
    tp_go_text(cursor, "\n\n");

    if (!plan->library_mode || plan->uses_bits_pkg) {
        tp_go_text(cursor, "import (\n");
        if (!plan->library_mode) {
            tp_go_text(cursor, "\t\"bufio\"\n\t\"io\"\n");
        }
        if (plan->uses_bits_pkg) {
            tp_go_text(cursor, "\t\"math/bits\"\n");
        }
        if (!plan->library_mode) {
            tp_go_text(cursor, "\t\"os\"\n\t\"strconv\"\n");
        }
        tp_go_text(cursor, ")\n\n");
    }

    tp_go_text(cursor,
        "const (\n"
        "\tnoIndex     int32 = -1\n"
        "\tnoSym       int32 = -1\n"
        "\texpectedEnd int32 = -2\n"
        "\n"
        "\tnodeStride     = 8\n"
        "\tslotKind       = 0\n"
        "\tslotField      = 1\n"
        "\tslotStart      = 2\n"
        "\tslotEnd        = 3\n"
        "\tslotParent     = 4\n"
        "\tslotFirstChild = 5\n"
        "\tslotNextSib    = 6\n"
        "\tslotCountFlags = 7\n"
        "\n"
        "\tnodeMissingBit int32 = 1 << 30\n"
        "\tnodeCountMask  int32 = (1 << 30) - 1\n"
        "\n"
        "\tsigFail = 0\n"
        "\tsigOk   = 1\n"
        "\tsigCall = 2\n"
        "\n"
        "\truleHidden      uint8 = 1 << 0\n"
        "\truleTransparent uint8 = 1 << 1\n"
        "\tflagLazyHidden  uint8 = 1 << 2\n"
        "\tflagLadderDone  uint8 = 1 << 3\n"
        ")\n\n"
        "type Diagnostic struct {\n"
        "\tCode      string\n"
        "\tMessage   string\n"
        "\tHelp      string\n"
        "\tLabel     string\n"
        "\tStartByte int32\n"
        "\tEndByte   int32\n"
        "}\n\n"
        "type Tree struct {\n"
        "\tNodes         []int32\n"
        "\tNodeLanguages []int32\n"
        "\tInput         []byte\n"
        "\tRoot          int32\n"
        "}\n\n"
        "func (t *Tree) NodeCount() int             { return len(t.Nodes) / nodeStride }\n"
        "func (t *Tree) Kind(id int32) int32        { return t.Nodes[id*nodeStride+slotKind] }\n"
        "func (t *Tree) Field(id int32) int32       { return t.Nodes[id*nodeStride+slotField] }\n"
        "func (t *Tree) StartByte(id int32) int32   { return t.Nodes[id*nodeStride+slotStart] }\n"
        "func (t *Tree) EndByte(id int32) int32     { return t.Nodes[id*nodeStride+slotEnd] }\n"
        "func (t *Tree) Parent(id int32) int32      { return t.Nodes[id*nodeStride+slotParent] }\n"
        "func (t *Tree) FirstChild(id int32) int32  { return t.Nodes[id*nodeStride+slotFirstChild] }\n"
        "func (t *Tree) NextSibling(id int32) int32 { return t.Nodes[id*nodeStride+slotNextSib] }\n"
        "func (t *Tree) ChildCount(id int32) int32  { return t.Nodes[id*nodeStride+slotCountFlags] & nodeCountMask }\n"
        "func (t *Tree) IsMissing(id int32) bool    { return (t.Nodes[id*nodeStride+slotCountFlags] & nodeMissingBit) != 0 }\n"
        "func (t *Tree) SymbolName(sym int32) string {\n"
        "\tif sym < 0 || int(sym) >= len(tpSymbolNames) {\n"
        "\t\treturn \"\"\n"
        "\t}\n"
        "\treturn tpSymbolNames[sym]\n"
        "}\n"
        "func (t *Tree) KindName(id int32) string  { return t.SymbolName(t.Kind(id)) }\n"
        "func (t *Tree) FieldName(id int32) string { return t.SymbolName(t.Field(id)) }\n"
        "func (t *Tree) LanguageName(id int32) string {\n"
        "\tif int(id) >= len(t.NodeLanguages) {\n"
        "\t\treturn \"\"\n"
        "\t}\n"
        "\treturn t.SymbolName(t.NodeLanguages[id])\n"
        "}\n\n");

    tp_go_text(cursor, "type tpRuleMeta struct {\n"
        "\tsymbol     int32\n"
        "\tladderID   int16\n"
        "\tladderStep int16\n"
        "\tflags      uint8\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tslotCount  uint8\n");
    }
    tp_go_text(cursor, "}\n\n"
        "type tpFrame struct {\n"
        "\truleID        int32\n"
        "\tpc            int32\n"
        "\tkind          int32\n"
        "\tfield         int32\n"
        "\tnode          int32\n"
        "\tsinkBase      int32\n"
        "\tstartByte     int32\n"
        "\tsavedNodes    int32\n"
        "\tsavedPos      int32\n"
        "\tsavedSink     int32\n"
        "\tsavedHeldBase int32\n"
        "\tsavedHeldLen  int32\n"
        "\tsavedContent  int32\n"
        "\tladderID      int16\n"
        "\tladderStep    int16\n"
        "\tflags         uint8\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tslotCount     uint8\n");
    }
    tp_go_text(cursor, "}\n\n"
        "type tpSave struct {\n"
        "\tmask         uint64\n"
        "\tnodes        int32\n"
        "\tpos          int32\n"
        "\tsink         int32\n"
        "\theldBase     int32\n"
        "\theldLen      int32\n"
        "\tcontent      int32\n"
        "\taux          int32\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tslotScopeIdx int32\n\tslotIdx      int32\n");
    }
    if (plan->uses_recover) {
        tp_go_text(cursor,
            "\trecoverID    int\n"
            "\trecoverStart int\n"
            "\trecoverFired bool\n");
    }
    tp_go_text(cursor, "}\n\n"
        "type tpHeld struct {\n"
        "\tsym   int32\n"
        "\tstart int32\n"
        "\tend   int32\n"
        "}\n\n");

    if (plan->uses_slots) {
        tp_go_text(cursor,
            "type tpSlotFrame struct {\n"
            "\tname  int32\n"
            "\titems [][]byte\n"
            "}\n\n");
    }

    if (plan->recover_count > 0u) {
        tp_go_text(cursor,
            "type tpRecoverSpec struct {\n"
            "\tkind    int32\n"
            "\tmessage string\n"
            "\thelp    string\n"
            "\tlabel   string\n"
            "}\n\n");
    }

    tp_go_text(cursor,
        "type Parser struct {\n"
        "\tClasses      map[string]func(byte) bool\n"
        "\tinput        []byte\n"
        "\tpos          int\n"
        "\tcontentEnd   int\n"
        "\tactiveGoal   int32\n"
        "\tcontext      uint32\n"
        "\tflags        uint32\n"
        "\tnoExtras     bool\n"
        "\tfastPeek     bool\n"
        "\tfarthest     int\n"
        "\texpected     [4]int32\n"
        "\texpectedLen  int\n"
        "\trecoverID    int\n"
        "\trecoverStart int\n"
        "\trecoverFired bool\n"
        "\tretSig       int\n"
        "\tnodes        []int32\n");
    if (plan->has_inject) {
        tp_go_text(cursor, "\tnodeLangs    []int32\n");
    }
    tp_go_text(cursor,
        "\tframes       []tpFrame\n"
        "\tsaves        []tpSave\n"
        "\tsinks        []int32\n"
        "\theld         []tpHeld\n"
        "\theldBase     int\n"
        "\tdiags        []Diagnostic\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tslotScopes   [][]tpSlotFrame\n\tslotSaves    []int\n");
    }
    if (plan->max_param_goals > 0u) {
        tp_go_text(cursor, "\tparamStacks  [][][]byte\n");
    }
    tp_go_text(cursor, "}\n\n"
        "func NewParser() *Parser {\n"
        "\treturn &Parser{activeGoal: noSym, recoverID: -1");
    if (plan->max_param_goals > 0u) {
        tp_go_text(cursor, ", paramStacks: make([][][]byte, ");
        tp_go_u32(cursor, plan->max_param_goals);
        tp_go_text(cursor, ")");
    }
    tp_go_text(cursor, "}\n}\n\n"
        "func Parse(input []byte) (*Tree, []Diagnostic, bool) {\n"
        "\treturn NewParser().Parse(input)\n"
        "}\n\n"
        "func (p *Parser) Parse(input []byte) (*Tree, []Diagnostic, bool) {\n"
        "\treturn p.g0_parse(input)\n"
        "}\n\n"
        "// SetFlag sets or clears the grammar's context flag name for the parses to\n"
        "// come, which otherwise start with every flag clear. It reports false for a\n"
        "// name no with, without, if or unless form of the grammar uses.\n"
        "func (p *Parser) SetFlag(name string, set bool) bool {\n"
        "\tvar bit uint32\n"
        "\tswitch name {\n");
    {
        uint32_t flag;
        for (flag = 0; flag < root_grammar->context_flags.count; flag++) {
            tp_go_text(cursor, "\tcase ");
            tp_go_string_literal(cursor, tp_intern_name(&root_grammar->interner,
                                                        root_grammar->context_flags.names[flag]));
            tp_go_text(cursor, ":\n\t\tbit = 1 << ");
            tp_go_u32(cursor, flag);
            tp_go_text(cursor, "\n");
        }
    }
    tp_go_text(cursor,
        "\tdefault:\n"
        "\t\treturn false\n"
        "\t}\n"
        "\tif set {\n"
        "\t\tp.flags |= bit\n"
        "\t} else {\n"
        "\t\tp.flags &^= bit\n"
        "\t}\n"
        "\treturn true\n"
        "}\n\n");

    tp_go_text(cursor,
        "func (p *Parser) pushNode(kind, field, startByte, endByte int32) int32 {\n"
        "\tid := int32(len(p.nodes) / nodeStride)\n"
        "\tp.nodes = append(p.nodes, kind, field, startByte, endByte, noIndex, noIndex, noIndex, 0)\n");
    if (plan->has_inject) {
        tp_go_text(cursor, "\tif int(id) < len(p.nodeLangs) {\n"
            "\t\tp.nodeLangs[id] = noSym\n\t}\n");
    }
    tp_go_text(cursor, "\treturn id\n}\n\n"
        "func (p *Parser) makeTree(input []byte, root int32) *Tree {\n");
    if (plan->has_inject) {
        tp_go_text(cursor, "\tn := len(p.nodes) / nodeStride\n"
            "\tif len(p.nodeLangs) > n {\n\t\tp.nodeLangs = p.nodeLangs[:n]\n\t}\n"
            "\treturn &Tree{Nodes: p.nodes, NodeLanguages: p.nodeLangs, Input: input, Root: root}\n");
    } else {
        tp_go_text(cursor, "\treturn &Tree{Nodes: p.nodes, Input: input, Root: root}\n");
    }
    tp_go_text(cursor, "}\n\n"
        "func (p *Parser) flushHeld() {\n"
        "\tfor i := p.heldBase; i < len(p.held); i++ {\n"
        "\t\th := p.held[i]\n"
        "\t\tn := p.pushNode(h.sym, noSym, h.start, h.end)\n"
        "\t\tp.sinks = append(p.sinks, n)\n"
        "\t\tif int(h.end) > p.contentEnd {\n"
        "\t\t\tp.contentEnd = int(h.end)\n"
        "\t\t}\n"
        "\t}\n"
        "\tp.heldBase = len(p.held)\n"
        "}\n\n"
        "func (p *Parser) closeNode(parent int32, sinkBase int) {\n"
        "\tchildren := p.sinks[sinkBase:]\n"
        "\tcount := len(children)\n"
        "\tnodes := p.nodes\n"
        "\tpOff := int(parent) * nodeStride\n"
        "\tnodes[pOff+slotCountFlags] = (nodes[pOff+slotCountFlags] & nodeMissingBit) | int32(count)\n"
        "\tif count > 0 {\n"
        "\t\tfirst := children[0]\n"
        "\t\tlast := children[count-1]\n"
        "\t\tnodes[pOff+slotFirstChild] = first\n"
        "\t\tlastIdx := count - 1\n"
        "\t\tfor i := 0; i < lastIdx; i++ {\n"
        "\t\t\tcOff := int(children[i]) * nodeStride\n"
        "\t\t\tnodes[cOff+slotParent] = parent\n"
        "\t\t\tnodes[cOff+slotNextSib] = children[i+1]\n"
        "\t\t}\n"
        "\t\tlOff := int(last) * nodeStride\n"
        "\t\tnodes[lOff+slotParent] = parent\n"
        "\t\tnodes[lOff+slotNextSib] = noIndex\n"
        "\t\ts := nodes[int(first)*nodeStride+slotStart]\n"
        "\t\te := nodes[lOff+slotEnd]\n"
        "\t\tif s < nodes[pOff+slotStart] {\n"
        "\t\t\tnodes[pOff+slotStart] = s\n"
        "\t\t}\n"
        "\t\tif e > nodes[pOff+slotEnd] {\n"
        "\t\t\tnodes[pOff+slotEnd] = e\n"
        "\t\t}\n"
        "\t} else {\n"
        "\t\tnodes[pOff+slotFirstChild] = noIndex\n"
        "\t}\n"
        "}\n\n"
        "func (p *Parser) wrapLazyHidden(sinkBase int, kind, field, startByte int32) {\n"
        "\tnode := p.pushNode(kind, field, startByte, startByte)\n"
        "\tp.closeNode(node, sinkBase)\n"
        "\tnOff := int(node) * nodeStride\n"
        "\tif int32(p.contentEnd) > p.nodes[nOff+slotEnd] {\n"
        "\t\tp.nodes[nOff+slotEnd] = int32(p.contentEnd)\n"
        "\t}\n"
        "\tp.sinks = append(p.sinks[:sinkBase], node)\n"
        "}\n\n"
        "func (p *Parser) addDiag(code, msg, help, label string, startByte, endByte int32) {\n"
        "\tp.diags = append(p.diags, Diagnostic{\n"
        "\t\tCode: code, Message: msg, Help: help, Label: label,\n"
        "\t\tStartByte: startByte, EndByte: endByte,\n"
        "\t})\n"
        "}\n\n"
        "func (p *Parser) noteFailure(kind int32) {\n"
        "\tif p.pos < p.farthest {\n"
        "\t\treturn\n"
        "\t}\n"
        "\tif p.pos > p.farthest {\n"
        "\t\tp.farthest = p.pos\n"
        "\t\tp.expectedLen = 0\n"
        "\t}\n"
        "\tif kind == noSym {\n"
        "\t\treturn\n"
        "\t}\n"
        "\tfor i := 0; i < p.expectedLen; i++ {\n"
        "\t\tif p.expected[i] == kind {\n"
        "\t\t\treturn\n"
        "\t\t}\n"
        "\t}\n"
        "\tif p.expectedLen == 4 {\n"
        "\t\tp.expected[0], p.expected[1], p.expected[2] = p.expected[1], p.expected[2], p.expected[3]\n"
        "\t\tp.expectedLen = 3\n"
        "\t}\n"
        "\tp.expected[p.expectedLen] = kind\n"
        "\tp.expectedLen++\n"
        "}\n\n"
        "func (p *Parser) errorPosition() int {\n"
        "\tat := p.pos\n"
        "\tif p.farthest > at {\n"
        "\t\tat = p.farthest\n"
        "\t}\n"
        "\tif at > len(p.input) {\n"
        "\t\tat = len(p.input)\n"
        "\t}\n"
        "\treturn at\n"
        "}\n\n"
        "func (p *Parser) expectedHelp() string {\n"
        "\tif p.expectedLen == 0 {\n"
        "\t\treturn \"\"\n"
        "\t}\n"
        "\tvar buf []byte\n"
        "\tbuf = append(buf, \"expected \"...)\n"
        "\tfor i := 0; i < p.expectedLen; i++ {\n"
        "\t\tif i > 0 {\n"
        "\t\t\tif i+1 == p.expectedLen {\n"
        "\t\t\t\tbuf = append(buf, \" or \"...)\n"
        "\t\t\t} else {\n"
        "\t\t\t\tbuf = append(buf, \", \"...)\n"
        "\t\t\t}\n"
        "\t\t}\n"
        "\t\tk := p.expected[i]\n"
        "\t\tif k == expectedEnd {\n"
        "\t\t\tbuf = append(buf, \"end of input\"...)\n"
        "\t\t\tcontinue\n"
        "\t\t}\n"
        "\t\tname := \"\"\n"
        "\t\tif k >= 0 && int(k) < len(tpSymbolNames) {\n"
        "\t\t\tname = tpSymbolNames[k]\n"
        "\t\t}\n"
        "\t\tword := len(name) > 0 && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z') || name[0] == '_')\n"
        "\t\tif !word {\n"
        "\t\t\tbuf = append(buf, '`')\n"
        "\t\t}\n"
        "\t\tbuf = append(buf, name...)\n"
        "\t\tif !word {\n"
        "\t\t\tbuf = append(buf, '`')\n"
        "\t\t}\n"
        "\t}\n"
        "\treturn string(buf)\n"
        "}\n\n");

    if (plan->recover_count > 0u) {
        tp_go_text(cursor,
            "func (p *Parser) recoverInsert() {\n"
            "\tspec := tpRecoverSpecs[p.recoverID]\n"
            "\tat := int32(p.pos)\n"
            "\tn := p.pushNode(spec.kind, noSym, at, at)\n"
            "\tp.nodes[int(n)*nodeStride+slotCountFlags] |= nodeMissingBit\n"
            "\tp.sinks = append(p.sinks, n)\n"
            "\tif p.pos > p.contentEnd {\n"
            "\t\tp.contentEnd = p.pos\n"
            "\t}\n"
            "\tif !p.recoverFired {\n"
            "\t\tp.recoverFired = true\n"
            "\t\tp.addDiag(\"parse.recover\", spec.message, spec.help, spec.label, at, at)\n"
            "\t}\n"
            "}\n\n");
    }

    if (plan->has_class_name) {
        tp_go_text(cursor,
            "func (p *Parser) matchClassName(name string, b byte) bool {\n"
            "\tif p.Classes != nil {\n"
            "\t\tif fn, ok := p.Classes[name]; ok {\n"
            "\t\t\treturn fn(b)\n"
            "\t\t}\n"
            "\t}\n"
            "\tswitch name {\n"
            "\tcase \"alpha\":\n"
            "\t\treturn (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z')\n"
            "\tcase \"digit\":\n"
            "\t\treturn b >= '0' && b <= '9'\n"
            "\tcase \"alnum\":\n"
            "\t\treturn (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9')\n"
            "\tcase \"space\":\n"
            "\t\treturn b == ' ' || b == '\\t' || b == '\\n' || b == '\\r'\n"
            "\t}\n"
            "\treturn false\n"
            "}\n\n");
    }

    if (plan->uses_slots) {
        tp_go_text(cursor,
            "func (p *Parser) slotScopePush(count int) {\n"
            "\tslots := make([]tpSlotFrame, count)\n"
            "\tfor i := range slots {\n"
            "\t\tslots[i].name = noSym\n"
            "\t}\n"
            "\tp.slotScopes = append(p.slotScopes, slots)\n"
            "}\n\n"
            "func (p *Parser) slotScopePop() {\n"
            "\tif len(p.slotScopes) > 0 {\n"
            "\t\tp.slotScopes = p.slotScopes[:len(p.slotScopes)-1]\n"
            "\t}\n"
            "}\n\n"
            "func (p *Parser) slotClaim(name int32) bool {\n"
            "\tif len(p.slotScopes) == 0 {\n"
            "\t\treturn false\n"
            "\t}\n"
            "\tsc := p.slotScopes[len(p.slotScopes)-1]\n"
            "\tfor i := range sc {\n"
            "\t\tif sc[i].name == name {\n"
            "\t\t\treturn true\n"
            "\t\t}\n"
            "\t}\n"
            "\tfor i := range sc {\n"
            "\t\tif sc[i].name == noSym {\n"
            "\t\t\tsc[i].name = name\n"
            "\t\t\treturn true\n"
            "\t\t}\n"
            "\t}\n"
            "\treturn false\n"
            "}\n\n"
            "func (p *Parser) slotResolve(name int32) (int, int) {\n"
            "\tfor si := len(p.slotScopes) - 1; si >= 0; si-- {\n"
            "\t\tsc := p.slotScopes[si]\n"
            "\t\tfor k := range sc {\n"
            "\t\t\tif sc[k].name == name {\n"
            "\t\t\t\treturn si, k\n"
            "\t\t\t}\n"
            "\t\t}\n"
            "\t}\n"
            "\treturn -1, -1\n"
            "}\n\n"
            "func (p *Parser) slotEnqueue(name int32, text []byte) {\n"
            "\tsi, k := p.slotResolve(name)\n"
            "\tif si >= 0 {\n"
            "\t\tp.slotScopes[si][k].items = append(p.slotScopes[si][k].items, text)\n"
            "\t}\n"
            "}\n\n"
            "func (p *Parser) slotSavePush() {\n"
            "\tp.slotSaves = append(p.slotSaves, -1)\n"
            "\tfor si := len(p.slotScopes) - 1; si >= 0; si-- {\n"
            "\t\tsc := p.slotScopes[si]\n"
            "\t\tfor k := range sc {\n"
            "\t\t\tp.slotSaves = append(p.slotSaves, len(sc[k].items))\n"
            "\t\t}\n"
            "\t}\n"
            "}\n\n"
            "func (p *Parser) slotSaveRestorePop() {\n"
            "\ts := len(p.slotSaves)\n"
            "\tfor s > 0 && p.slotSaves[s-1] != -1 {\n"
            "\t\ts--\n"
            "\t}\n"
            "\tif s == 0 {\n"
            "\t\treturn\n"
            "\t}\n"
            "\ts--\n"
            "\tj := 0\n"
            "\tfor si := len(p.slotScopes) - 1; si >= 0; si-- {\n"
            "\t\tsc := p.slotScopes[si]\n"
            "\t\tfor k := range sc {\n"
            "\t\t\tif s+1+j >= len(p.slotSaves) {\n"
            "\t\t\t\tbreak\n"
            "\t\t\t}\n"
            "\t\t\tsc[k].items = sc[k].items[:p.slotSaves[s+1+j]]\n"
            "\t\t\tj++\n"
            "\t\t}\n"
            "\t}\n"
            "\tp.slotSaves = p.slotSaves[:s]\n"
            "}\n\n"
            "func (p *Parser) slotSaveCommitPop() {\n"
            "\ts := len(p.slotSaves)\n"
            "\tfor s > 0 && p.slotSaves[s-1] != -1 {\n"
            "\t\ts--\n"
            "\t}\n"
            "\tif s == 0 {\n"
            "\t\treturn\n"
            "\t}\n"
            "\tp.slotSaves = p.slotSaves[:s-1]\n"
            "}\n\n");
    }

    if (plan->max_param_goals > 0u) {
        tp_go_text(cursor,
            "func (p *Parser) paramPush(goalIdx int, param []byte) {\n"
            "\tp.paramStacks[goalIdx] = append(p.paramStacks[goalIdx], param)\n"
            "}\n\n"
            "func (p *Parser) paramPop(goalIdx int) {\n"
            "\tst := p.paramStacks[goalIdx]\n"
            "\tif len(st) > 0 {\n"
            "\t\tp.paramStacks[goalIdx] = st[:len(st)-1]\n"
            "\t}\n"
            "}\n\n");
    }

    if (plan->has_inject) {
        tp_go_text(cursor,
            "func (p *Parser) setNodeLang(id, lang int32) {\n"
            "\tneed := int(id) + 1\n"
            "\tfor len(p.nodeLangs) < need {\n"
            "\t\tp.nodeLangs = append(p.nodeLangs, noSym)\n"
            "\t}\n"
            "\tp.nodeLangs[id] = lang\n"
            "}\n\n"
            "func (p *Parser) parseUnit(unitID int, input []byte) (*Tree, []Diagnostic, bool) {\n"
            "\tswitch unitID {\n");
        for (unit_index = 0u; unit_index < plan->unit_count; unit_index++) {
            tp_go_text(cursor, "\tcase ");
            tp_go_u32(cursor, unit_index);
            tp_go_text(cursor, ":\n\t\treturn p.g");
            tp_go_u32(cursor, unit_index);
            tp_go_text(cursor, "_parse(input)\n");
        }
        tp_go_text(cursor,
            "\t}\n\treturn nil, nil, false\n}\n\n"
            "func (p *Parser) spliceEmbedded(subUnit int, langSym int32, spanStart, spanEnd int) {\n"
            "\tif p.heldBase < len(p.held) {\n"
            "\t\tp.flushHeld()\n"
            "\t}\n"
            "\tinjNode := p.pushNode(");
        tp_go_symbol(cursor, plan->symtab.injection_symbol);
        tp_go_text(cursor, ", noSym, int32(spanStart), int32(spanEnd))\n"
            "\tp.setNodeLang(injNode, langSym)\n"
            "\tif subUnit >= 0 {\n"
            "\t\tsub := NewParser()\n"
            "\t\tsub.Classes = p.Classes\n"
            "\t\tsubTree, _, _ := sub.parseUnit(subUnit, p.input[spanStart:spanEnd])\n"
            "\t\tif subTree != nil && subTree.NodeCount() > 0 {\n"
            "\t\t\tshift := int32(spanStart)\n"
            "\t\t\tcopyOne := func(srcID, dstParent int32) int32 {\n"
            "\t\t\t\tsOff := int(srcID) * nodeStride\n"
            "\t\t\t\tdstID := p.pushNode(\n"
            "\t\t\t\t\tsubTree.Nodes[sOff+slotKind],\n"
            "\t\t\t\t\tsubTree.Nodes[sOff+slotField],\n"
            "\t\t\t\t\tsubTree.Nodes[sOff+slotStart]+shift,\n"
            "\t\t\t\t\tsubTree.Nodes[sOff+slotEnd]+shift,\n"
            "\t\t\t\t)\n"
            "\t\t\t\tdOff := int(dstID) * nodeStride\n"
            "\t\t\t\tp.nodes[dOff+slotParent] = dstParent\n"
            "\t\t\t\tp.nodes[dOff+slotCountFlags] = subTree.Nodes[sOff+slotCountFlags] & nodeMissingBit\n"
            "\t\t\t\tp.setNodeLang(dstID, langSym)\n"
            "\t\t\t\treturn dstID\n"
            "\t\t\t}\n"
            "\t\t\ttype copyFrame struct {\n"
            "\t\t\t\tdstID      int32\n"
            "\t\t\t\tnextChild  int32\n"
            "\t\t\t\tfirstChild int32\n"
            "\t\t\t\tprevChild  int32\n"
            "\t\t\t\tchildCount int32\n"
            "\t\t\t}\n"
            "\t\t\trootDst := copyOne(subTree.Root, injNode)\n"
            "\t\t\tstack := []copyFrame{{\n"
            "\t\t\t\tdstID:      rootDst,\n"
            "\t\t\t\tnextChild:  subTree.FirstChild(subTree.Root),\n"
            "\t\t\t\tfirstChild: noIndex,\n"
            "\t\t\t\tprevChild:  noIndex,\n"
            "\t\t\t}}\n"
            "\t\t\tfor len(stack) > 0 {\n"
            "\t\t\t\ttop := &stack[len(stack)-1]\n"
            "\t\t\t\tif top.nextChild != noIndex {\n"
            "\t\t\t\t\tcSrc := top.nextChild\n"
            "\t\t\t\t\ttop.nextChild = subTree.NextSibling(cSrc)\n"
            "\t\t\t\t\tcDst := copyOne(cSrc, top.dstID)\n"
            "\t\t\t\t\tif top.firstChild == noIndex {\n"
            "\t\t\t\t\t\ttop.firstChild = cDst\n"
            "\t\t\t\t\t}\n"
            "\t\t\t\t\tif top.prevChild != noIndex {\n"
            "\t\t\t\t\t\tp.nodes[int(top.prevChild)*nodeStride+slotNextSib] = cDst\n"
            "\t\t\t\t\t}\n"
            "\t\t\t\t\ttop.prevChild = cDst\n"
            "\t\t\t\t\ttop.childCount++\n"
            "\t\t\t\t\tif fc := subTree.FirstChild(cSrc); fc != noIndex {\n"
            "\t\t\t\t\t\tstack = append(stack, copyFrame{\n"
            "\t\t\t\t\t\t\tdstID:      cDst,\n"
            "\t\t\t\t\t\t\tnextChild:  fc,\n"
            "\t\t\t\t\t\t\tfirstChild: noIndex,\n"
            "\t\t\t\t\t\t\tprevChild:  noIndex,\n"
            "\t\t\t\t\t\t})\n"
            "\t\t\t\t\t}\n"
            "\t\t\t\t} else {\n"
            "\t\t\t\t\tdOff := int(top.dstID) * nodeStride\n"
            "\t\t\t\t\tp.nodes[dOff+slotFirstChild] = top.firstChild\n"
            "\t\t\t\t\tp.nodes[dOff+slotCountFlags] = (p.nodes[dOff+slotCountFlags] & nodeMissingBit) | top.childCount\n"
            "\t\t\t\t\tstack = stack[:len(stack)-1]\n"
            "\t\t\t\t}\n"
            "\t\t\t}\n"
            "\t\t\tiOff := int(injNode) * nodeStride\n"
            "\t\t\tp.nodes[iOff+slotFirstChild] = rootDst\n"
            "\t\t\tp.nodes[iOff+slotCountFlags] = 1\n"
            "\t\t\tp.nodes[int(rootDst)*nodeStride+slotNextSib] = noIndex\n"
            "\t\t}\n"
            "\t}\n"
            "\tp.sinks = append(p.sinks, injNode)\n"
            "\tif spanEnd > p.contentEnd {\n"
            "\t\tp.contentEnd = spanEnd\n"
            "\t}\n"
            "}\n\n");
    }

    tp_go_text(cursor,
        "func (p *Parser) pushSave(nodes, pos, sink, heldBase, heldLen, content int, mask uint64) {\n"
        "\tn := len(p.saves)\n"
        "\tif n < cap(p.saves) {\n"
        "\t\tp.saves = p.saves[:n+1]\n"
        "\t} else {\n"
        "\t\tp.saves = append(p.saves, tpSave{})\n"
        "\t}\n"
        "\tsv := &p.saves[n]\n"
        "\tsv.mask = mask\n"
        "\tsv.nodes = int32(nodes)\n"
        "\tsv.pos = int32(pos)\n"
        "\tsv.sink = int32(sink)\n"
        "\tsv.heldBase = int32(heldBase)\n"
        "\tsv.heldLen = int32(heldLen)\n"
        "\tsv.content = int32(content)\n"
        "\tsv.aux = 0\n");
    if (plan->uses_recover) {
        tp_go_text(cursor, "\tsv.recoverID = -1\n");
    }
    tp_go_text(cursor, "}\n\n"
        "func (p *Parser) pushSaveNow(mask uint64) {\n"
        "\tp.pushSave(len(p.nodes), p.pos, len(p.sinks), p.heldBase, len(p.held), p.contentEnd, mask)\n"
        "}\n\n");
    if (plan->uses_recover) {
        tp_go_text(cursor,
            "func (p *Parser) pushRecoverSave() {\n"
            "\tp.saves = append(p.saves, tpSave{\n"
            "\t\tnodes: int32(len(p.nodes)), pos: int32(p.pos), sink: int32(len(p.sinks)),\n"
            "\t\theldBase: int32(p.heldBase), heldLen: int32(len(p.held)), content: int32(p.contentEnd),\n"
            "\t\trecoverID: p.recoverID, recoverStart: p.recoverStart, recoverFired: p.recoverFired,\n"
            "\t})\n"
            "}\n\n");
    }
    tp_go_text(cursor,
        "func (p *Parser) refreshTopSave() {\n"
        "\tsv := &p.saves[len(p.saves)-1]\n"
        "\tsv.nodes = int32(len(p.nodes))\n"
        "\tsv.pos = int32(p.pos)\n"
        "\tsv.sink = int32(len(p.sinks))\n"
        "\tsv.heldBase = int32(p.heldBase)\n"
        "\tsv.heldLen = int32(len(p.held))\n"
        "\tsv.content = int32(p.contentEnd)\n"
        "}\n\n"
        "func (p *Parser) restoreTopSave() {\n"
        "\tsv := &p.saves[len(p.saves)-1]\n"
        "\tp.nodes = p.nodes[:sv.nodes]\n"
        "\tp.pos = int(sv.pos)\n"
        "\tp.sinks = p.sinks[:sv.sink]\n"
        "\tp.heldBase = int(sv.heldBase)\n"
        "\tp.held = p.held[:sv.heldLen]\n"
        "\tp.contentEnd = int(sv.content)\n"
        "}\n\n"
        "func (p *Parser) matchByteNoExtras(want byte, kind, field, alias int32) int {\n"
        "\tif p.pos >= len(p.input) || p.input[p.pos] != want {\n"
        "\t\tp.noteFailure(kind)\n"
        "\t\treturn sigFail\n"
        "\t}\n"
        "\tif p.heldBase < len(p.held) {\n"
        "\t\tp.flushHeld()\n"
        "\t}\n"
        "\temitKind := kind\n"
        "\tif alias != noSym {\n"
        "\t\temitKind = alias\n"
        "\t}\n"
        "\tn := p.pushNode(emitKind, field, int32(p.pos), int32(p.pos+1))\n"
        "\tp.pos++\n"
        "\tp.contentEnd = p.pos\n"
        "\tp.sinks = append(p.sinks, n)\n"
        "\treturn sigOk\n"
        "}\n\n"
        "func (p *Parser) matchLiteralNoExtras(lit string, kind, field, alias int32) int {\n"
        "\tend := p.pos + len(lit)\n"
        "\tif end > len(p.input) || string(p.input[p.pos:end]) != lit {\n"
        "\t\tp.noteFailure(kind)\n"
        "\t\treturn sigFail\n"
        "\t}\n"
        "\tif p.heldBase < len(p.held) {\n"
        "\t\tp.flushHeld()\n"
        "\t}\n"
        "\temitKind := kind\n"
        "\tif alias != noSym {\n"
        "\t\temitKind = alias\n"
        "\t}\n"
        "\tn := p.pushNode(emitKind, field, int32(p.pos), int32(end))\n"
        "\tp.pos = end\n"
        "\tp.contentEnd = end\n"
        "\tp.sinks = append(p.sinks, n)\n"
        "\treturn sigOk\n"
        "}\n\n"
        "func (p *Parser) emitTok(end int, ok bool, kind, field, alias int32) int {\n"
        "\tif !ok {\n"
        "\t\tp.noteFailure(kind)\n"
        "\t\treturn sigFail\n"
        "\t}\n"
        "\tif p.heldBase < len(p.held) {\n"
        "\t\tp.flushHeld()\n"
        "\t}\n"
        "\temitKind := kind\n"
        "\tif alias != noSym {\n"
        "\t\temitKind = alias\n"
        "\t}\n"
        "\tn := p.pushNode(emitKind, field, int32(p.pos), int32(end))\n"
        "\tp.pos = end\n"
        "\tp.contentEnd = end\n"
        "\tp.sinks = append(p.sinks, n)\n"
        "\treturn sigOk\n"
        "}\n\n"
        "func (p *Parser) matchEOFNoExtras() int {\n"
        "\tif p.heldBase < len(p.held) {\n"
        "\t\tp.flushHeld()\n"
        "\t}\n"
        "\tif p.pos >= len(p.input) {\n"
        "\t\treturn sigOk\n"
        "\t}\n"
        "\tp.noteFailure(expectedEnd)\n"
        "\treturn sigFail\n"
        "}\n\n"
        "func (p *Parser) exitFrame(sig int) {\n"
        "\tidx := len(p.frames) - 1\n"
        "\tfr := &p.frames[idx]\n"
        "\tp.frames = p.frames[:idx]\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tif fr.slotCount > 0 {\n\t\tp.slotScopePop()\n\t}\n");
    }
    tp_go_text(cursor,
        "\tif sig != sigOk {\n"
        "\t\tp.nodes = p.nodes[:fr.savedNodes]\n"
        "\t\tp.pos = int(fr.savedPos)\n"
        "\t\tp.sinks = p.sinks[:fr.savedSink]\n"
        "\t\tp.heldBase = int(fr.savedHeldBase)\n"
        "\t\tp.held = p.held[:fr.savedHeldLen]\n"
        "\t\tp.contentEnd = int(fr.savedContent)\n"
        "\t\treturn\n"
        "\t}\n"
        "\tif (fr.flags & flagLadderDone) != 0 {\n"
        "\t\treturn\n"
        "\t}\n"
        "\tsb := int(fr.sinkBase)\n"
        "\tif (fr.flags & flagLazyHidden) != 0 {\n"
        "\t\tif len(p.sinks)-sb == 1 {\n"
        "\t\t\tp.nodes[int(p.sinks[sb])*nodeStride+slotField] = fr.field\n"
        "\t\t\treturn\n"
        "\t\t}\n"
        "\t\tp.wrapLazyHidden(sb, fr.kind, fr.field, fr.startByte)\n"
        "\t\treturn\n"
        "\t}\n"
        "\tif (fr.flags & ruleTransparent) != 0 {\n"
        "\t\tif len(p.sinks) > sb {\n"
        "\t\t\tp.nodes[int(p.sinks[sb])*nodeStride+slotField] = fr.field\n"
        "\t\t}\n"
        "\t\treturn\n"
        "\t}\n"
        "\tp.closeNode(fr.node, sb)\n"
        "\tnOff := int(fr.node) * nodeStride\n"
        "\tif int32(p.contentEnd) > p.nodes[nOff+slotEnd] {\n"
        "\t\tp.nodes[nOff+slotEnd] = int32(p.contentEnd)\n"
        "\t}\n"
        "\tp.sinks = append(p.sinks[:sb], fr.node)\n"
        "}\n\n"
        "func (p *Parser) resetState(input []byte, startSym int32, fastPeek bool) int32 {\n"
        "\tp.input = input\n"
        "\tp.pos = 0\n"
        "\tp.contentEnd = 0\n"
        "\tp.activeGoal = noSym\n"
        "\tp.context = p.flags\n"
        "\tp.noExtras = false\n"
        "\tp.fastPeek = fastPeek\n"
        "\tp.farthest = 0\n"
        "\tp.expectedLen = 0\n"
        "\tp.recoverID = -1\n"
        "\tp.recoverStart = 0\n"
        "\tp.recoverFired = false\n"
        "\tp.retSig = 0\n"
        "\tp.nodes = p.nodes[:0]\n");
    if (plan->has_inject) {
        tp_go_text(cursor, "\tp.nodeLangs = p.nodeLangs[:0]\n");
    }
    tp_go_text(cursor,
        "\tp.frames = p.frames[:0]\n"
        "\tp.saves = p.saves[:0]\n"
        "\tp.sinks = p.sinks[:0]\n"
        "\tp.held = p.held[:0]\n"
        "\tp.heldBase = 0\n"
        "\tp.diags = p.diags[:0]\n");
    if (plan->uses_slots) {
        tp_go_text(cursor, "\tp.slotScopes = p.slotScopes[:0]\n\tp.slotSaves = p.slotSaves[:0]\n");
    }
    if (plan->max_param_goals > 0u) {
        tp_go_text(cursor, "\tfor i := range p.paramStacks {\n\t\tp.paramStacks[i] = p.paramStacks[i][:0]\n\t}\n");
    }
    tp_go_text(cursor, "\treturn p.pushNode(startSym, noSym, 0, int32(len(input)))\n}\n\n");
}

static void tp_go_emit_cli_main(tp_go_emit *emit)
{
    tp_go_cursor *cursor = emit->cursor;

    tp_go_text(cursor,
        "type tpLineIndex struct {\n"
        "\tstarts []int32\n"
        "\tsrcLen int32\n"
        "}\n\n"
        "func buildLineIndex(src []byte) tpLineIndex {\n"
        "\tstarts := make([]int32, 1, 64)\n"
        "\tstarts[0] = 0\n"
        "\tfor i, b := range src {\n"
        "\t\tif b == '\\n' {\n"
        "\t\t\tstarts = append(starts, int32(i+1))\n"
        "\t\t}\n"
        "\t}\n"
        "\treturn tpLineIndex{starts: starts, srcLen: int32(len(src))}\n"
        "}\n\n"
        "func (ix *tpLineIndex) lineCol(bytePos int32) (int32, int32) {\n"
        "\tif bytePos > ix.srcLen {\n"
        "\t\tbytePos = ix.srcLen\n"
        "\t}\n"
        "\tlo, hi, line := 0, len(ix.starts)-1, 0\n"
        "\tfor lo <= hi {\n"
        "\t\tmid := lo + (hi-lo)/2\n"
        "\t\tif ix.starts[mid] <= bytePos {\n"
        "\t\t\tline = mid\n"
        "\t\t\tlo = mid + 1\n"
        "\t\t} else {\n"
        "\t\t\thi = mid - 1\n"
        "\t\t}\n"
        "\t}\n"
        "\treturn int32(line), bytePos - ix.starts[line]\n"
        "}\n\n"
        "func dumpTree(w *bufio.Writer, tree *Tree, ix *tpLineIndex) {\n"
        "\tif tree.NodeCount() == 0 {\n"
        "\t\treturn\n"
        "\t}\n"
        "\tvar line []byte\n"
        "\tid := tree.Root\n"
        "\tdepth := 0\n"
        "\tfor {\n"
        "\t\tline = line[:0]\n"
        "\t\tfor i := 0; i < depth; i++ {\n"
        "\t\t\tline = append(line, ' ', ' ')\n"
        "\t\t}\n"
        "\t\tif tree.IsMissing(id) {\n"
        "\t\t\tline = append(line, \"MISSING \"...)\n"
        "\t\t}\n"
        "\t\tif f := tree.FieldName(id); f != \"\" {\n"
        "\t\t\tline = append(line, f...)\n"
        "\t\t\tline = append(line, ':', ' ')\n"
        "\t\t}\n"
        "\t\tline = append(line, tree.KindName(id)...)\n"
        "\t\tif lang := tree.LanguageName(id); lang != \"\" {\n"
        "\t\t\tline = append(line, ' ', '[')\n"
        "\t\t\tline = append(line, lang...)\n"
        "\t\t\tline = append(line, ']')\n"
        "\t\t}\n"
        "\t\tsb, eb := tree.StartByte(id), tree.EndByte(id)\n"
        "\t\tsl, sc := ix.lineCol(sb)\n"
        "\t\tel, ec := ix.lineCol(eb)\n"
        "\t\tline = append(line, ' ', '[')\n"
        "\t\tline = strconv.AppendInt(line, int64(sb), 10)\n"
        "\t\tline = append(line, '-')\n"
        "\t\tline = strconv.AppendInt(line, int64(eb), 10)\n"
        "\t\tline = append(line, ']', ' ', '[')\n"
        "\t\tline = strconv.AppendInt(line, int64(sl), 10)\n"
        "\t\tline = append(line, ',')\n"
        "\t\tline = strconv.AppendInt(line, int64(sc), 10)\n"
        "\t\tline = append(line, ']', '-', '[')\n"
        "\t\tline = strconv.AppendInt(line, int64(el), 10)\n"
        "\t\tline = append(line, ',')\n"
        "\t\tline = strconv.AppendInt(line, int64(ec), 10)\n"
        "\t\tline = append(line, ']', '\\n')\n"
        "\t\t_, _ = w.Write(line)\n"
        "\t\tif fc := tree.FirstChild(id); fc != noIndex {\n"
        "\t\t\tid = fc\n"
        "\t\t\tdepth++\n"
        "\t\t\tcontinue\n"
        "\t\t}\n"
        "\t\tfor {\n"
        "\t\t\tif ns := tree.NextSibling(id); ns != noIndex {\n"
        "\t\t\t\tid = ns\n"
        "\t\t\t\tbreak\n"
        "\t\t\t}\n"
        "\t\t\tp := tree.Parent(id)\n"
        "\t\t\tif p == noIndex {\n"
        "\t\t\t\treturn\n"
        "\t\t\t}\n"
        "\t\t\tid = p\n"
        "\t\t\tdepth--\n"
        "\t\t}\n"
        "\t}\n"
        "}\n\n"
        "func writeDiags(diags []Diagnostic) {\n"
        "\tw := bufio.NewWriter(os.Stderr)\n"
        "\tfor _, d := range diags {\n"
        "\t\t_, _ = w.WriteString(d.Message)\n"
        "\t\tif d.Code != \"\" {\n"
        "\t\t\t_, _ = w.WriteString(\" [\")\n"
        "\t\t\t_, _ = w.WriteString(d.Code)\n"
        "\t\t\t_ = w.WriteByte(']')\n"
        "\t\t}\n"
        "\t\t_ = w.WriteByte('\\n')\n"
        "\t\tvar b []byte\n"
        "\t\tb = append(b, \"  --> bytes \"...)\n"
        "\t\tb = strconv.AppendInt(b, int64(d.StartByte), 10)\n"
        "\t\tb = append(b, '-')\n"
        "\t\tb = strconv.AppendInt(b, int64(d.EndByte), 10)\n"
        "\t\tb = append(b, '\\n')\n"
        "\t\t_, _ = w.Write(b)\n"
        "\t\tif d.Help != \"\" {\n"
        "\t\t\t_, _ = w.WriteString(\"  help: \")\n"
        "\t\t\t_, _ = w.WriteString(d.Help)\n"
        "\t\t\t_ = w.WriteByte('\\n')\n"
        "\t\t}\n"
        "\t}\n"
        "\t_ = w.Flush()\n"
        "}\n\n"
        "func main() {\n"
        "\tinput, err := io.ReadAll(os.Stdin)\n"
        "\tif err != nil {\n"
        "\t\tos.Exit(1)\n"
        "\t}\n"
        "\tparser := NewParser()\n"
        "\tfor i := 1; i < len(os.Args); i++ {\n"
        "\t\tif os.Args[i] != \"--flag\" || i+1 == len(os.Args) || !parser.SetFlag(os.Args[i+1], true) {\n"
        "\t\t\t_, _ = os.Stderr.WriteString(\"error: usage: [--flag NAME]... naming the grammar's context flags\\n\")\n"
        "\t\t\tos.Exit(1)\n"
        "\t\t}\n"
        "\t\ti++\n"
        "\t}\n"
        "\ttree, diags, ok := parser.Parse(input)\n"
        "\tif !ok && len(diags) > 0 && (diags[len(diags)-1].Code == \"parse.syntax\" || diags[len(diags)-1].Code == \"parse.trailing\") {\n"
        "\t\twriteDiags(diags)\n"
        "\t\tos.Exit(1)\n"
        "\t}\n"
        "\tix := buildLineIndex(input)\n"
        "\tw := bufio.NewWriterSize(os.Stdout, 65536)\n"
        "\tdumpTree(w, tree, &ix)\n"
        "\t_ = w.Flush()\n"
        "\tif len(diags) > 0 {\n"
        "\t\twriteDiags(diags)\n"
        "\t\tos.Exit(1)\n"
        "\t}\n"
        "}\n");
}

/* ====================================================================== */
/* Plan construction and whole-file emission.                             */
/* ====================================================================== */

static void tp_go_emit_unit_body(tp_go_emit *emit, tp_go_unit *unit)
{
    const tinyparse_grammar *grammar = unit->grammar;
    uint32_t                 index;

    emit->unit = unit;
    tp_go_emit_extras_scanner(emit);
    tp_go_emit_unit_first_helpers(emit);

    for (index = 0u; index < unit->param_goal_count; index++)
        tp_go_emit_param_matcher_fn(emit, index);

    for (index = 0u; index < grammar->token_count; index++) {
        if (!tp_go_reach_has(unit->reach.token_symbols, unit->reach.token_count,
                             grammar->tokens[index].symbol))
            continue;
        tp_go_emit_token_matcher_fn(emit, index);
        tp_go_emit_token_rule_fn(emit, index);
    }

    tp_go_emit_push_call(emit);
    tp_go_emit_dispatch(emit);
    tp_go_emit_unit_run(emit);

    for (index = 0u; index < unit->reach.rule_count; index++)
        tp_go_emit_rule_fn(emit, index);

    for (index = 0u; index < unit->ladders.count; index++)
        tp_go_emit_ladder_fn(emit, index);
}

static void tp_go_emit_all_body(tp_go_emit *emit)
{
    tp_go_plan *plan = emit->plan;
    uint32_t    unit_index;

    emit->unit = &plan->units[0];
    tp_go_emit_runtime(emit);
    tp_go_emit_tables(emit);

    for (unit_index = 0u; unit_index < plan->unit_count; unit_index++)
        tp_go_emit_unit_body(emit, &plan->units[unit_index]);

    if (!plan->library_mode)
        tp_go_emit_cli_main(emit);
}

static int tp_go_plan_build_unit(tp_go_plan *plan, uint32_t unit_index)
{
    tp_go_unit              *unit = &plan->units[unit_index];
    const tinyparse_grammar *grammar = unit->grammar;
    uint32_t                 cap = grammar->rule_count + grammar->token_count + 1u;
    uint32_t                 index;
    uint32_t                 param_count = 0u;

    unit->reach.grammar = grammar;
    unit->reach.rule_symbols = (uint32_t *)tp_alloc(plan->arena, cap * (uint32_t)sizeof(uint32_t));
    unit->reach.token_symbols = (uint32_t *)tp_alloc(plan->arena, cap * (uint32_t)sizeof(uint32_t));
    if (unit->reach.rule_symbols == 0 || unit->reach.token_symbols == 0)
        return 0;

    tp_go_reach_rule(&unit->reach, unit->start_symbol);

    for (index = 0u; index < grammar->extra_count; index++)
        tp_go_reach_token(&unit->reach, grammar->extras[index].token_symbol);
    for (index = 0u; index < grammar->lex_goal_count; index++) {
        if (!grammar->lex_goals[index].is_parametrized) {
            tp_go_reach_token(&unit->reach, grammar->lex_goals[index].target_symbol);
        } else {
            uint32_t tmpl = grammar->lex_goals[index].template_rule_index;
            if (tmpl < grammar->rule_count)
                tp_go_reach_ir(&unit->reach, grammar->rules[tmpl].body);
            param_count++;
        }
    }
    unit->param_goal_count = param_count;
    if (param_count > plan->max_param_goals)
        plan->max_param_goals = param_count;

    for (index = 0u; index < grammar->rule_count; index++) {
        if (grammar->rules[index].slot_count > 0u) {
            unit->uses_slots = 1;
            plan->uses_slots = 1;
        }
    }

    for (index = 0u; index < unit->reach.rule_count; index++) {
        uint32_t ri = tp_go_rule_index(grammar, unit->reach.rule_symbols[index]);
        if (ri != TP_NO_INDEX) {
            tp_go_scan_features(plan, &plan->units[unit_index], grammar->rules[ri].body);
            unit = &plan->units[unit_index];
        }
    }
    for (index = 0u; index < unit->reach.token_count; index++) {
        uint32_t ti = tp_go_token_index(grammar, unit->reach.token_symbols[index]);
        if (ti != TP_NO_INDEX) {
            tp_go_scan_features(plan, &plan->units[unit_index], grammar->tokens[ti].pattern);
            unit = &plan->units[unit_index];
        }
    }
    for (index = 0u; index < grammar->lex_goal_count; index++) {
        if (grammar->lex_goals[index].is_parametrized &&
            grammar->lex_goals[index].template_rule_index < grammar->rule_count) {
            tp_go_scan_features(plan, &plan->units[unit_index],
                grammar->rules[grammar->lex_goals[index].template_rule_index].body);
            unit = &plan->units[unit_index];
        }
    }

    if (!tp_plan_build_extras(plan->arena, (tp_extras_plan_spec){
            grammar, unit->uses_recover, unit->uses_slots
        }, &unit->extras))
        return 0;

    unit->extras_lead_mask_id = TP_NO_INDEX;
    unit->space_fast_class_id = TP_NO_INDEX;
    unit->space_rest_class_id = TP_NO_INDEX;
    unit->fast_peek_eligible = unit->extras.fast_peek_eligible ? 1 : 0;
    unit->has_leading_trivia = 0;
    for (index = 0u; index < unit->extras.count; index++) {
        if (unit->extras.entries[index].policy == (uint8_t)TP_EXTRA_TRIVIA &&
            unit->extras.entries[index].attach == (uint8_t)TP_EXTRA_ATTACH_LEADING) {
            unit->has_leading_trivia = 1;
            break;
        }
    }

    if (unit->extras.lead_closed)
        unit->extras_lead_mask_id = tp_go_intern_mask(plan, unit->extras.lead_bits);
    if (unit->extras.has_space_fast)
        unit->space_fast_class_id = tp_go_intern_byte_table(plan, unit->extras.space_fast_bytes);
    if (unit->extras.has_space_rest)
        unit->space_rest_class_id = tp_go_intern_byte_table(plan, unit->extras.space_rest_bytes);

    if (!tp_plan_detect_ladders(plan->arena, (tp_ladder_spec){
            grammar, unit->reach.rule_symbols, unit->reach.rule_count, unit->uses_slots
        }, &unit->ladders))
        return 0;

    for (index = 0u; index < unit->ladders.count; index++) {
        uint32_t step;
        for (step = 0u; step < unit->ladders.ladders[index].length; step++) {
            unit->ladders.ladders[index].steps[step].union_mask_id =
                tp_go_intern_mask(plan, unit->ladders.ladders[index].steps[step].union_bits);
        }
    }

    unit->tail_plans = (tp_tail_plan *)tp_alloc(
        plan->arena, (grammar->rule_count + 1u) * (uint32_t)sizeof *unit->tail_plans);
    unit->rule_resumes = (uint32_t *)tp_alloc(
        plan->arena, (unit->reach.rule_count + 1u) * (uint32_t)sizeof(uint32_t));
    unit->ladder_resumes = (uint32_t *)tp_alloc(
        plan->arena, (unit->ladders.count + 1u) * (uint32_t)sizeof(uint32_t));
    if (unit->tail_plans == 0 || unit->rule_resumes == 0 || unit->ladder_resumes == 0)
        return 0;

    for (index = 0u; index < grammar->rule_count; index++)
        unit->tail_plans[index].kind = TP_TAIL_NONE;

    for (index = 0u; index < unit->reach.rule_count; index++) {
        uint32_t symbol = unit->reach.rule_symbols[index];
        uint32_t ri = tp_go_rule_index(grammar, symbol);
        if (ri != TP_NO_INDEX) {
            tp_plan_analyze_tail(grammar, (tp_tail_query){
                unit->reach.rule_symbols, unit->reach.rule_count, symbol
            }, &unit->tail_plans[ri]);
        }
    }

    return 1;
}

static int tp_go_plan_build(tp_go_plan *plan, const tinyparse_grammar *root)
{
    uint32_t     unit_index;
    uint32_t     index;
    tp_go_cursor sink;
    tp_go_emit   dry;

    plan->symtab.injection_symbol = TP_NO_SYMBOL;
    if (tp_go_register_unit(plan, root) == TP_NO_INDEX)
        return 0;

    for (unit_index = 0u; unit_index < plan->unit_count; unit_index++) {
        if (!tp_go_plan_build_unit(plan, unit_index))
            return 0;
    }

    if (plan->has_inject) {
        static const uint8_t inj_name[9] = {
            'i','n','j','e','c','t','i','o','n'
        };
        tinyparse_string s;
        s.pointer = inj_name;
        s.length = 9u;
        plan->symtab.injection_symbol = tp_go_symtab_intern(plan, s);
        if (plan->symtab.injection_symbol == TP_NO_SYMBOL)
            return 0;
    }

    sink.bytes = 0;
    sink.length = 0u;
    dry.cursor = &sink;
    dry.plan = plan;
    dry.label_counter = 0u;
    dry.resume_pc = 0u;
    dry.at_rule_root = 0;
    dry.collecting_tables = 1;

    for (unit_index = 0u; unit_index < plan->unit_count; unit_index++) {
        tp_go_unit              *unit = &plan->units[unit_index];
        const tinyparse_grammar *grammar = unit->grammar;

        dry.unit = unit;
        tp_go_emit_extras_scanner(&dry);
        for (index = 0u; index < unit->param_goal_count; index++)
            tp_go_emit_param_matcher_fn(&dry, index);
        for (index = 0u; index < grammar->token_count; index++) {
            if (!tp_go_reach_has(unit->reach.token_symbols, unit->reach.token_count,
                                 grammar->tokens[index].symbol))
                continue;
            tp_go_emit_token_matcher_fn(&dry, index);
            tp_go_emit_token_rule_fn(&dry, index);
        }
        tp_go_emit_push_call(&dry);
        for (index = 0u; index < unit->reach.rule_count; index++) {
            unit->rule_resumes[index] = 0u;
            tp_go_emit_rule_fn(&dry, index);
            unit->rule_resumes[index] = dry.resume_pc;
        }
        for (index = 0u; index < unit->ladders.count; index++) {
            unit->ladder_resumes[index] = 0u;
            tp_go_emit_ladder_fn(&dry, index);
            unit->ladder_resumes[index] = dry.resume_pc;
        }
    }

    return 1;
}

tinyparse_result tinyparse_emit_go(
    tinyparse_engine     *engine,
    tinyparse_go_options  options,
    tinyparse_string     *out_source)
{
    tinyparse_string   packed;
    tinyparse_grammar *loaded = 0;
    tinyparse_result   result;
    tp_go_plan         plan;
    tp_go_cursor       measure;
    tp_go_cursor       fill;
    tp_go_emit         emit;
    char              *buffer;

    if (out_source != 0) {
        out_source->pointer = 0;
        out_source->length = 0u;
    }
    if (engine == 0 || options.grammar == 0 || out_source == 0)
        return TINYPARSE_INVALID;

    result = tinyparse_grammar_serialize(options.grammar, &packed);
    if (result == TINYPARSE_OK) {
        tinyparse_source image;
        image.name.pointer = 0;
        image.name.length = 0u;
        image.bytes = packed;
        result = tinyparse_load_binary_grammar(engine, image, &loaded);
    }
    if (result == TINYPARSE_OK)
        result = tp_grammar_freeze(engine, loaded);
    if (result != TINYPARSE_OK)
        return result;
    if (loaded->start_symbol == TP_NO_SYMBOL ||
        tp_go_rule_index(loaded, loaded->start_symbol) == TP_NO_INDEX)
        return TINYPARSE_INVALID;

    {
        uint8_t *raw = (uint8_t *)&plan;
        uint32_t k;
        for (k = 0u; k < (uint32_t)sizeof plan; k++)
            raw[k] = 0u;
    }
    plan.arena = loaded->arena;
    plan.library_mode = (options.flags & TINYPARSE_EMIT_GO_LIBRARY) != 0u;
    plan.package_name = options.package_name;

    if (!tp_go_plan_build(&plan, loaded))
        return TINYPARSE_OUT_OF_MEMORY;

    measure.bytes = 0;
    measure.length = 0u;
    emit.cursor = &measure;
    emit.plan = &plan;
    emit.unit = &plan.units[0];
    emit.label_counter = 0u;
    emit.resume_pc = 0u;
    emit.at_rule_root = 0;
    emit.collecting_tables = 0;
    tp_go_emit_all_body(&emit);

    buffer = (char *)tp_alloc(options.grammar->arena, measure.length);
    if (buffer == 0)
        return TINYPARSE_OUT_OF_MEMORY;

    fill.bytes = buffer;
    fill.length = 0u;
    emit.cursor = &fill;
    emit.unit = &plan.units[0];
    emit.label_counter = 0u;
    emit.resume_pc = 0u;
    emit.at_rule_root = 0;
    tp_go_emit_all_body(&emit);

    out_source->pointer = (const uint8_t *)buffer;
    out_source->length = fill.length;
    return TINYPARSE_OK;
}


