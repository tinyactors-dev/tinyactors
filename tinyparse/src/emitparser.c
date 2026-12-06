/*
** emitparser.c -- the compiled-parser C emitter (stackless single-switch C11).
**
** This is tinyparse's embedding backend: it turns a compiled grammar into a
** self-contained, stackless ISO C11 parser.
**
** The emitter walks the compiled grammar's IR (grammar->rules[i].body and
** grammar->tokens[i].pattern) and emits:
**
**   - deduplicated byte-class tables and 32-byte FIRST-set choice masks;
**   - one function per reachable token (`<prefix>_scan_<token>`) with baked
**     matchers and static lexical-goal redirects;
**   - one single-switch stackless executor (`<prefix>_run_entry`) containing
**     every entry point (start body, optional buffer-friendly top_item, inject
**     regions) and every reachable rule body as labeled blocks (`L_parse_<rule>`),
**     calling rules by pushing a frame onto `tp_stackless_stack` and jumping with
**     `goto`, returning through one `switch (fr->pc)` dispatcher;
**   - an explicit savepoint stack (`tp_stackless_save`) for choice/repeat/
**     optional/not/goal/no_extras/recover scopes that cross a rule call, while
**     purely inline leaf subtrees use plain C locals.
**
** Because rule calls never recurse on the host C stack, generated parsers have
** no C-stack depth limit and survive arbitrarily deep inputs under a 512 KiB
** stack (bounded only by the caller's parse arena). Every CST node, diagnostic,
** recovery insert, and injection goes through the shared runtime helpers
** (`tp_stackless_enter` / `tp_stackless_exit`, `tp_vm_consume_extras`,
** `tp_vm_recover_insert`, `tp_vm_do_inject`) so the CST is byte-identical to
** the bytecode VM.
**
** Like emit.c (and all of src/ except cli.c) this file is freestanding: it builds
** the C text into the engine arena in two passes (measure with a NULL buffer, then
** fill a block of that exact size, because arenas never realloc) and does no IO.
** The hosted cli.c writes the bytes. It holds no static mutable state. The W16-3
** symbol prefix (--name) renames every emitted file-scope symbol so two generated
** parsers link into one program collision-free.
*/
#include "internal.h"

/* ** Append one byte, or just count it during the measuring pass. */
static void tp_parser_byte(tp_parser_cursor *cursor, char value)
{
    if (cursor->bytes != 0)
        cursor->bytes[cursor->length] = value;
    cursor->length++;
}

/* ** Append a NUL-terminated C literal (the NUL itself is not written). */
static void tp_parser_text(tp_parser_cursor *cursor, const char *text)
{
    while (*text != '\0')
        tp_parser_byte(cursor, *text++);
}

/* ** Append a non-negative integer in decimal. */
static void tp_parser_u32(tp_parser_cursor *cursor, uint32_t value)
{
    char     digits[10];
    uint32_t count = 0;
    if (value == 0) {
        tp_parser_byte(cursor, '0');
        return;
    }
    while (value > 0 && count < sizeof digits) {
        digits[count++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (count > 0)
        tp_parser_byte(cursor, digits[--count]);
}

/* ** Append a slice verbatim, folding newlines to spaces so it stays inside a C
** line comment (used only for the banner's grammar name). */
static void tp_parser_slice(tp_parser_cursor *cursor, tinyparse_string slice)
{
    uint32_t i;
    for (i = 0; i < slice.length; i++) {
        char c = (char)slice.pointer[i];
        tp_parser_byte(cursor, (c == '\n' || c == '\r') ? ' ' : c);
    }
}

/* ** Append a grammar symbol's name as a C-identifier-safe slug, for the readable
** half of an emitted function name (parse_<slug>, scan_<slug>). Every byte that is
** not [A-Za-z0-9_] becomes `_', and a name that does not begin with a letter or
** underscore is prefixed with `s' -- so a name like "+" or "1" still yields a legal
** identifier. The slug alone is NOT guaranteed unique (two names could slug to the
** same text); the caller appends the symbol id, which IS unique, to disambiguate.
** An empty/unknown name yields nothing here, so the id suffix carries the whole
** name -- still legal and unique. */
static void tp_parser_slug(tp_parser_cursor *cursor, tinyparse_string name)
{
    uint32_t i;
    for (i = 0; i < name.length; i++) {
        char c = (char)name.pointer[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '_';
        if (i == 0 && c >= '0' && c <= '9')
            tp_parser_byte(cursor, 's'); /* keep the leading digit legal */
        tp_parser_byte(cursor, ok ? c : '_');
    }
}

/* ** Emit an emitted file-scope symbol's NAME, honouring the W16-3 prefix. When
** `prefix' is NULL the historical `default_name' is emitted verbatim, so the
** default-name path (the cc-diff oracle, every existing caller) is byte-for-byte
** unchanged. When `prefix' is set the symbol becomes `<prefix>_<suffix>', so two
** parsers generated with distinct prefixes carry disjoint symbol names and link
** into one program with no collision. */
static void tp_parser_name(tp_parser_cursor *cursor, const char *prefix,
                           const char *default_name, const char *suffix)
{
    if (prefix == 0) {
        tp_parser_text(cursor, default_name);
        return;
    }
    tp_parser_text(cursor, prefix);
    tp_parser_byte(cursor, '_');
    tp_parser_text(cursor, suffix);
}

/* ** Emit `<symbol>u' or `TP_NO_SYMBOL' for an interned id operand. */
static void tp_parser_emit_symbol(tp_parser_cursor *cursor, uint32_t symbol)
{
    if (symbol == TP_NO_SYMBOL)
        tp_parser_text(cursor, "TP_NO_SYMBOL");
    else { tp_parser_u32(cursor, symbol); tp_parser_byte(cursor, 'u'); }
}

/* ** Emit the NAME of the function that parses the rule with this symbol:
** `<prefix>_parse_<slug>_<symbol>'. The slug is the rule's source name (readable);
** the trailing symbol id makes the name unique even if two names slug alike. With
** no prefix the stem is the plain `tp_parse_<slug>_<symbol>' -- still no rule_0. */
static void tp_parser_rule_fn(tp_parser_cursor *cursor, const char *prefix,
                              const tinyparse_grammar *grammar, uint32_t symbol)
{
    tinyparse_string name = tp_intern_name(&grammar->interner, symbol);
    if (prefix != 0) {
        tp_parser_text(cursor, prefix);
        tp_parser_text(cursor, "_parse_");
    } else {
        tp_parser_text(cursor, "tp_parse_");
    }
    tp_parser_slug(cursor, name);
    tp_parser_byte(cursor, '_');
    tp_parser_u32(cursor, symbol);
}

/* ** Emit the NAME of the function that scans the token with this symbol:
** `<prefix>_scan_<slug>_<symbol>'. Parallel to tp_parser_rule_fn; the distinct
** `scan_'/`parse_' stems keep a token and a rule of the same name apart. */
static void tp_parser_token_fn(tp_parser_cursor *cursor, const char *prefix,
                               const tinyparse_grammar *grammar, uint32_t symbol)
{
    tinyparse_string name = tp_intern_name(&grammar->interner, symbol);
    if (prefix != 0) {
        tp_parser_text(cursor, prefix);
        tp_parser_text(cursor, "_scan_");
    } else {
        tp_parser_text(cursor, "tp_scan_");
    }
    tp_parser_slug(cursor, name);
    tp_parser_byte(cursor, '_');
    tp_parser_u32(cursor, symbol);
}

/* ** Whether a symbol names a rule in this grammar (resolution is rule-first, then
** token, exactly as tp_lower_ir_inner / the recursive descent resolve TP_OP_REF). */
static int tp_parser_is_rule(const tinyparse_grammar *grammar, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->rule_count; i++)
        if (grammar->rules[i].symbol == symbol)
            return 1;
    return 0;
}

/* ** Whether a symbol names a token in this grammar. */
static int tp_parser_is_token(const tinyparse_grammar *grammar, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->token_count; i++)
        if (grammar->tokens[i].symbol == symbol)
            return 1;
    return 0;
}

/* ====================================================================== */
/* The IR walk: translate one rule body / sub-pattern IR node to idiomatic C. */
/* ====================================================================== */

/* ** The emit context threaded through the IR walk: the text cursor, the symbol
** prefix, the grammar (so a REF resolves rule-vs-token and a child looks up its
** sub-rule's function name), and a monotonically increasing label counter that
** keeps the per-combinator C local names unique across the whole rule body (each
** combinator opens its own `{ }` scope, but a shared counter is simpler to read
** than nesting-depth reasoning and immune to it). */
typedef struct tp_parser_class_entry {
    uint8_t table[256];
} tp_parser_class_entry;

typedef struct tp_parser_choice_mask {
    uint8_t bits[32];
} tp_parser_choice_mask;

typedef struct tp_parser_choice_table {
    uint8_t  width;
    uint64_t entries[256];
} tp_parser_choice_table;

typedef struct tp_parser_choice_plan {
    uint64_t entries[256];
    uint64_t eof_mask;
    uint64_t used_mask;
    uint64_t multi_mask;
    uint8_t  width;
} tp_parser_choice_plan;

typedef struct tp_parser_table_emit {
    const char                   *prefix;
    uint32_t                      id;
    const tp_parser_choice_table *table;
} tp_parser_table_emit;

typedef struct tp_parser_rule_target {
    uint32_t symbol;
    uint32_t field_symbol;
    uint32_t alias_symbol;
    int      has_field;
    int      has_alias;
} tp_parser_rule_target;

typedef struct tp_parser_ladder_step {
    uint32_t     symbol;
    uint32_t     rule_index;
    uint32_t     head_field;
    int          has_head_field;
    const tp_ir *tail;
    uint32_t     seq_unwrap_depth;
    uint32_t     union_mask_id;
} tp_parser_ladder_step;

typedef struct tp_parser_ladder {
    tp_parser_ladder_step *steps;
    uint32_t               length;
    uint32_t               base_symbol;
} tp_parser_ladder;

typedef struct tp_parser_emit {
    tp_parser_cursor          *cursor;
    const char                *prefix;
    const tinyparse_grammar   *grammar;
    uint32_t                   label;
    uint32_t                   next_pc;
    /* Inject region functions (W62 language embedding). Each distinct TP_OP_INJECT
    ** node gets one region-body function (tp_parser_inject_region_<n>) emitted before
    ** the rule functions; at the inject site, tp_parser_inject is handed that function
    ** and the inject node, so tp_vm_do_inject matches the region and splices. The
    ** inject node's region structure is walked at emit time off the captured region
    ** IR; at run time the region function navigates ((tp_ir *)inject)->children[0]. */
    const tp_ir              **inject_nodes;   /* the inject IR nodes, in emit order */
    uint32_t                   inject_count;
    uint32_t                   inject_capacity;
    /* Deduplicated 256-byte character class lookup tables across all baked token
    ** matchers, emitted once at file scope and shared by index. */
    tp_parser_class_entry     *class_tables;
    uint32_t                   class_count;
    uint32_t                   class_capacity;
    /* Deduplicated 32-byte choice_first bitsets across all ordered choices whose
    ** closed first-byte set has more than one byte, emitted once at file scope. */
    tp_parser_choice_mask     *choice_masks;
    uint32_t                   choice_mask_count;
    uint32_t                   choice_mask_capacity;
    /* Deduplicated 256-entry O(1) choice dispatch bitmask tables. */
    tp_parser_choice_table    *choice_tables;
    uint32_t                   choice_table_count;
    uint32_t                   choice_table_capacity;
    /* Detected hidden precedence ladders (R_0 -> R_1 -> ... -> BASE) collapsed
    ** into one frame + union-FIRST fast-exit + bottom-up tail unwind. */
    tp_parser_ladder          *ladders;
    uint32_t                   ladder_count;
    /* Set when the baked extras scanner (<prefix>_extras_match) was emitted (every
    ** extras token bakeable), so the driver wires state->extras_match to it. */
    int                        extras_baked;
    /* Set when a same-TU <prefix>_consume_extras fast loop is emitted. */
    int                        extras_fast;
    /* Single-byte fast class table for grammar->extras[0] (e.g. ASCII Space)
    ** used by pure lookahead in <prefix>_first_rejects_*, or TP_NO_INDEX. */
    uint32_t                   space_fast_class_id;
    uint32_t                   space_rest_class_id;
    int                        space_rest_closed;
    uint8_t                    space_fast_bytes[256];
    /* Non-zero immediately after <prefix>_enter at a rule body root (before any
    ** input can be consumed), so a leading CHOICE/LITERAL skips a duplicate
    ** <prefix>_extras call. */
    int                        at_rule_root;
    /* W17-4: set when the start rule is a shallow top-level-item loop, so the
    ** buffer-friendly per-item function + chunk driver were emitted and the lib tail
    ** should also expose <prefix>_run_chunk. */
    int                        chunk_loop;
    int                        chunk_has_eof;
    uint32_t                   chunk_min;
    /* Set when ANY rule declares a deferred slot (slot_count > 0). The speculative
    ** combinators (choice/optional/repeat) then emit the slot-save push/restore/commit
    ** calls so (defer …) is rolled back on backtrack -- byte-identical to the VM. A
    ** grammar with no slots emits none, keeping the common parser lean. */
    int                        uses_slots;
    int                        uses_recover;
} tp_parser_emit;

/* ** The region-function index already assigned to this inject IR node (by pointer
** identity), or TP_NO_INDEX if it was never registered. */
static uint32_t tp_parser_inject_lookup(const tp_parser_emit *ctx, const tp_ir *ir)
{
    uint32_t i;
    for (i = 0; i < ctx->inject_count; i++)
        if (ctx->inject_nodes[i] == ir)
            return i;
    return TP_NO_INDEX;
}

/* ** Record one inject IR node, returning the region-function index assigned to it
** (its position in the inject_nodes array). A node already recorded keeps its index.
** Returns TP_NO_INDEX on allocation failure. */
static uint32_t tp_parser_register_inject(tp_parser_emit *ctx, const tp_ir *ir)
{
    uint32_t existing = tp_parser_inject_lookup(ctx, ir);
    if (existing != TP_NO_INDEX)
        return existing;
    if (ctx->inject_count == ctx->inject_capacity) {
        uint32_t nc = ctx->inject_capacity == 0 ? 8 : ctx->inject_capacity * 2;
        const tp_ir **grown = (const tp_ir **)tp_alloc(
            ctx->grammar->arena, nc * sizeof *grown);
        uint32_t i;
        if (grown == 0)
            return TP_NO_INDEX;
        for (i = 0; i < ctx->inject_count; i++)
            grown[i] = ctx->inject_nodes[i];
        ctx->inject_nodes    = grown;
        ctx->inject_capacity = nc;
    }
    ctx->inject_nodes[ctx->inject_count] = ir;
    return ctx->inject_count++;
}

/* ** Emit a non-empty literal's bytes as a C11 compound byte-array literal. */
static void tp_parser_emit_literal_bytes(tp_parser_cursor *c, tinyparse_string text)
{
    uint32_t i;
    tp_parser_text(c, "(const uint8_t[]){");
    for (i = 0; i < text.length; i++) {
        if (i > 0)
            tp_parser_byte(c, ',');
        tp_parser_u32(c, (uint32_t)text.pointer[i]);
        tp_parser_byte(c, 'u');
    }
    tp_parser_byte(c, '}');
}

/* ** Compare two byte buffers of equal length (freestanding). */
static int tp_parser_bytes_equal(const uint8_t *left, const uint8_t *right, uint32_t length)
{
    uint32_t i;
    for (i = 0; i < length; i++)
        if (left[i] != right[i])
            return 0;
    return 1;
}

/* ** Intern a 256-byte lookup table, deduplicated by content. */
static uint32_t tp_parser_intern_byte_table(tp_parser_emit *context,
                                            const uint8_t expanded[256])
{
    uint32_t i;
    for (i = 0; i < context->class_count; i++)
        if (tp_parser_bytes_equal(context->class_tables[i].table, expanded, 256))
            return i;
    if (context->class_count == context->class_capacity) {
        uint32_t capacity = context->class_capacity == 0 ? 32u : context->class_capacity * 2u;
        tp_parser_class_entry *grown = (tp_parser_class_entry *)tp_alloc(
            context->grammar->arena, capacity * sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (i = 0; i < context->class_count; i++)
            grown[i] = context->class_tables[i];
        context->class_tables   = grown;
        context->class_capacity = capacity;
    }
    for (i = 0; i < 256; i++)
        context->class_tables[context->class_count].table[i] = expanded[i];
    return context->class_count++;
}

/* ** Intern a 256-byte character class table, deduplicated by content. */
static uint32_t tp_parser_intern_class(tp_parser_emit *context, const tp_class *cls)
{
    uint8_t expanded[256];
    uint32_t i;
    for (i = 0; i < 256; i++) {
        int present = ((cls->bits[i >> 3] >> (i & 7)) & 1) ? 1 : 0;
        if (cls->negated)
            present = !present;
        expanded[i] = (uint8_t)present;
    }
    return tp_parser_intern_byte_table(context, expanded);
}

typedef struct tp_parser_lex_choice {
    uint32_t lead_count;
    int      rest_closed;
    uint8_t  fast_bytes[256];
    uint8_t  rest_bytes[256];
} tp_parser_lex_choice;

/* ** Unwrap single-child TP_OP_SEQ wrappers produced by regex lowering. */
static const tp_ir *tp_parser_unwrap_single_seq(const tp_ir *ir)
{
    while (ir != 0 && ir->op == TP_OP_SEQ && ir->child_count == 1u)
        ir = ir->children[0];
    return ir;
}

/* ** Partition a lexer TP_OP_CHOICE into its leading single-byte alternatives
** (TP_OP_CLASS or 1-byte TP_OP_LITERAL, merged into fast_bytes[256]) and the
** remaining alternatives (with their union FIRST table in rest_bytes[256] when
** every remaining alternative has a closed first_byte_set). */
static void tp_parser_split_lex_choice(const tp_ir *ir, tp_parser_lex_choice *out)
{
    uint32_t k, b;
    out->lead_count  = 0;
    out->rest_closed = 1;
    for (b = 0; b < 256u; b++) {
        out->fast_bytes[b] = 0;
        out->rest_bytes[b] = 0;
    }
    if (ir == 0 || ir->op != TP_OP_CHOICE) {
        out->rest_closed = 0;
        return;
    }
    for (k = 0; k < ir->child_count; k++) {
        const tp_ir *alt = tp_parser_unwrap_single_seq(ir->children[k]);
        if (alt != 0 && alt->op == TP_OP_CLASS) {
            for (b = 0; b < 256u; b++) {
                int present = ((alt->cls.bits[b >> 3] >> (b & 7)) & 1) ? 1 : 0;
                if (alt->cls.negated)
                    present = !present;
                if (present)
                    out->fast_bytes[b] = 1;
            }
            out->lead_count++;
        } else if (alt != 0 && alt->op == TP_OP_LITERAL && alt->text.length == 1u) {
            out->fast_bytes[alt->text.pointer[0]] = 1;
            out->lead_count++;
        } else {
            break;
        }
    }
    for (k = out->lead_count; k < ir->child_count; k++) {
        const tp_ir *alt = tp_parser_unwrap_single_seq(ir->children[k]);
        if (alt == 0 || !alt->first_byte_state || alt->first_byte_any) {
            out->rest_closed = 0;
            break;
        }
        for (b = 0; b < 256u; b++) {
            if (((alt->first_byte_set[b >> 3] >> (b & 7)) & 1u) != 0u)
                out->rest_bytes[b] = 1;
        }
    }
}

/* ** Register every TP_OP_CLASS and merged lexer-choice table in a token pattern. */
static void tp_parser_collect_classes(tp_parser_emit *context, const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_CLASS) {
        tp_parser_intern_class(context, &ir->cls);
        return;
    }
    if (ir->op == TP_OP_CHOICE) {
        tp_parser_lex_choice split;
        tp_parser_split_lex_choice(ir, &split);
        if (split.lead_count > 0u) {
            tp_parser_intern_byte_table(context, split.fast_bytes);
            if (split.rest_closed && split.lead_count < ir->child_count)
                tp_parser_intern_byte_table(context, split.rest_bytes);
            for (i = split.lead_count; i < ir->child_count; i++)
                tp_parser_collect_classes(context, ir->children[i]);
            return;
        }
    }
    for (i = 0; i < ir->child_count; i++)
        tp_parser_collect_classes(context, ir->children[i]);
}

/* ** Count the set bits in a 32-byte first-set mask; when exactly one bit is
** set, write that byte value into `single_byte'. */
static uint32_t tp_parser_mask_popcount(const uint8_t *bits, uint32_t *single_byte)
{
    uint32_t count = 0;
    uint32_t byte;
    for (byte = 0; byte < 256; byte++) {
        if ((bits[byte >> 3] >> (byte & 7)) & 1) {
            if (single_byte != 0)
                *single_byte = byte;
            count++;
        }
    }
    return count;
}

/* ** Intern a 32-byte choice_first bitset, deduplicated by content. */
static uint32_t tp_parser_intern_choice_mask(tp_parser_emit *context, const uint8_t *bits)
{
    uint32_t i;
    for (i = 0; i < context->choice_mask_count; i++)
        if (tp_parser_bytes_equal(context->choice_masks[i].bits, bits, 32))
            return i;
    if (context->choice_mask_count == context->choice_mask_capacity) {
        uint32_t capacity = context->choice_mask_capacity == 0 ? 32u : context->choice_mask_capacity * 2u;
        tp_parser_choice_mask *grown = (tp_parser_choice_mask *)tp_alloc(
            context->grammar->arena, capacity * sizeof *grown);
        if (grown == 0)
            return TP_NO_INDEX;
        for (i = 0; i < context->choice_mask_count; i++)
            grown[i] = context->choice_masks[i];
        context->choice_masks         = grown;
        context->choice_mask_capacity = capacity;
    }
    for (i = 0; i < 32; i++)
        context->choice_masks[context->choice_mask_count].bits[i] = bits[i];
    return context->choice_mask_count++;
}

/* ** Emit a uint64_t constant in hexadecimal with ULL suffix (ISO C11). */
static void tp_parser_u64_hex(tp_parser_cursor *c, uint64_t value)
{
    static const char hex[] = "0123456789abcdef";
    char digits[16];
    uint32_t count = 0;
    uint32_t i;
    tp_parser_text(c, "0x");
    if (value == 0ULL) {
        tp_parser_byte(c, '0');
    } else {
        while (value > 0ULL) {
            digits[count++] = hex[value & 0xfULL];
            value >>= 4;
        }
        for (i = count; i > 0; i--)
            tp_parser_byte(c, digits[i - 1u]);
    }
    tp_parser_text(c, "ULL");
}

/* ** Build the 256-entry O(1) bitmask dispatch plan for a TP_OP_CHOICE with
** 2..64 alternatives. */
static void tp_parser_build_choice_plan(const tp_ir *ir,
                                        tp_parser_choice_plan *plan)
{
    uint32_t n = ir->child_count;
    uint32_t b, k;
    plan->width = (uint8_t)(n <= 8u ? 1u : n <= 16u ? 2u : n <= 32u ? 4u : 8u);
    plan->eof_mask   = 0ULL;
    plan->used_mask  = 0ULL;
    plan->multi_mask = 0ULL;
    for (b = 0; b < 256u; b++)
        plan->entries[b] = 0ULL;
    for (k = 0; k < n; k++) {
        uint64_t bit = 1ULL << k;
        const tp_ir *child = ir->children[k];
        if (child == 0 || !child->choice_first_state || child->choice_first_open) {
            plan->eof_mask |= bit;
            for (b = 0; b < 256u; b++)
                plan->entries[b] |= bit;
        } else {
            for (b = 0; b < 256u; b++) {
                if (((child->choice_first_set[b >> 3] >> (b & 7)) & 1u) != 0u)
                    plan->entries[b] |= bit;
            }
        }
    }
    plan->used_mask |= plan->eof_mask;
    if ((plan->eof_mask & (plan->eof_mask - 1ULL)) != 0ULL)
        plan->multi_mask |= plan->eof_mask;
    for (b = 0; b < 256u; b++) {
        uint64_t mask = plan->entries[b];
        plan->used_mask |= mask;
        if ((mask & (mask - 1ULL)) != 0ULL)
            plan->multi_mask |= mask;
    }
}

/* ** Intern a 256-entry choice dispatch bitmask table, deduplicated by content. */
static uint32_t tp_parser_intern_choice_table(tp_parser_emit *context,
                                              const tp_parser_choice_plan *plan)
{
    uint32_t i, b;
    for (i = 0; i < context->choice_table_count; i++) {
        const tp_parser_choice_table *entry = &context->choice_tables[i];
        int match = (entry->width == plan->width);
        for (b = 0; match && b < 256u; b++)
            if (entry->entries[b] != plan->entries[b])
                match = 0;
        if (match)
            return i;
    }
    if (context->choice_table_count == context->choice_table_capacity) {
        uint32_t capacity = context->choice_table_capacity == 0 ? 16u : context->choice_table_capacity * 2u;
        tp_parser_choice_table *grown = (tp_parser_choice_table *)tp_alloc(
            context->grammar->arena, capacity * sizeof *grown);
        if (grown == 0)
            return 0;
        for (i = 0; i < context->choice_table_count; i++)
            grown[i] = context->choice_tables[i];
        context->choice_tables         = grown;
        context->choice_table_capacity = capacity;
    }
    context->choice_tables[context->choice_table_count].width = plan->width;
    for (b = 0; b < 256u; b++)
        context->choice_tables[context->choice_table_count].entries[b] = plan->entries[b];
    return context->choice_table_count++;
}

/* ** Unwrap FIELD/ALIAS decorators around a direct rule TP_OP_REF. Returns 1 if
** `ir' is a pure rule invocation (eligible for zero-save 1-bit CHOICE dispatch). */
static int tp_parser_unwrap_rule_call(const tinyparse_grammar *grammar,
                                      const tp_ir *ir,
                                      tp_parser_rule_target *out)
{
    out->symbol       = TP_NO_SYMBOL;
    out->field_symbol = TP_NO_SYMBOL;
    out->alias_symbol = TP_NO_SYMBOL;
    out->has_field    = 0;
    out->has_alias    = 0;
    while (ir != 0 && (ir->op == TP_OP_FIELD || ir->op == TP_OP_ALIAS)) {
        if (ir->child_count < 1u || ir->children[0] == 0)
            return 0;
        if (ir->op == TP_OP_FIELD) {
            out->field_symbol = ir->symbol;
            out->has_field    = 1;
        } else {
            out->alias_symbol = ir->symbol;
            out->has_alias    = 1;
        }
        ir = ir->children[0];
    }
    if (ir == 0 || ir->op != TP_OP_REF || !tp_parser_is_rule(grammar, ir->symbol))
        return 0;
    out->symbol = ir->symbol;
    return 1;
}

/* ** Walk a rule body registering every choice dispatch table and multi-byte
** closed choice_first mask. */
static void tp_parser_collect_choice_masks(tp_parser_emit *context, const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_CHOICE) {
        if (ir->child_count >= 2u && ir->child_count <= 64u) {
            tp_parser_choice_plan plan;
            tp_parser_build_choice_plan(ir, &plan);
            if (plan.used_mask != 0ULL)
                tp_parser_intern_choice_table(context, &plan);
        } else {
            for (i = 0; i < ir->child_count; i++) {
                const tp_ir *child = ir->children[i];
                if (child != 0 && child->choice_first_state && !child->choice_first_open &&
                    tp_parser_mask_popcount(child->choice_first_set, 0) > 1u)
                    tp_parser_intern_choice_mask(context, child->choice_first_set);
            }
        }
    } else if ((ir->op == TP_OP_REPEAT || ir->op == TP_OP_OPTIONAL) &&
               ir->child_count >= 1) {
        const tp_ir *child = ir->children[0];
        if (child != 0 && child->choice_first_state && !child->choice_first_open &&
            tp_parser_mask_popcount(child->choice_first_set, 0) > 1u)
            tp_parser_intern_choice_mask(context, child->choice_first_set);
    }
    for (i = 0; i < ir->child_count; i++)
        tp_parser_collect_choice_masks(context, ir->children[i]);
}

/* ** Whether any lex_goal entry (static or parametrized) redirects `symbol'. */
static int tp_parser_has_goal_trigger(const tinyparse_grammar *grammar, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->lex_goal_count; i++)
        if (grammar->lex_goals[i].trigger_symbol == symbol)
            return 1;
    return 0;
}

/* ** Whether a static lex_goal entry for `(goal, trigger)' is shadowed by a
** parametrized entry for the same pair or chains into another redirect. */
static int tp_parser_can_bake_goal_redirect(const tinyparse_grammar *grammar, uint32_t goal_index)
{
    const tp_lex_goal *entry = &grammar->lex_goals[goal_index];
    uint32_t i;
    if (entry->is_parametrized)
        return 0;
    for (i = 0; i < grammar->lex_goal_count; i++) {
        const tp_lex_goal *other = &grammar->lex_goals[i];
        if (other->is_parametrized &&
            other->goal_symbol == entry->goal_symbol &&
            other->trigger_symbol == entry->trigger_symbol)
            return 0;
        if (other->goal_symbol == entry->goal_symbol &&
            other->trigger_symbol == entry->target_symbol)
            return 0;
    }
    return 1;
}

typedef struct tp_parser_ir_site {
    const char  *node;
    const tp_ir *ir;
    const char  *field;
    const char  *alias;
} tp_parser_ir_site;

typedef struct tp_parser_cf_guard {
    const tp_ir *alt;
    const char  *look;
    const char  *skip;
} tp_parser_cf_guard;

typedef struct tp_parser_call_site {
    uint32_t    target;
    const char *field;
    const char *alias;
} tp_parser_call_site;

typedef struct tp_parser_defer_site {
    uint32_t    slot_symbol;
    const char *start_expr;
    const char *look_expr;
} tp_parser_defer_site;

static void tp_parser_emit_inline_ir(tp_parser_emit *ctx, tp_parser_ir_site site);
static void tp_parser_emit_flat_ir(tp_parser_emit *ctx, tp_parser_ir_site site);
static void tp_parser_token_pattern_expr(char *buffer, uint32_t token_index);
static uint32_t tp_parser_token_index(const tinyparse_grammar *grammar,
                                      uint32_t symbol);
static int tp_parser_can_bake(const tp_ir *ir);

/* ** Return 1 if any node in this subtree is a rule reference (TP_OP_REF). Mirrors
** vmcompile.c's tp_ir_subtree_has_ref EXACTLY so the generated parser splits a
** `(not GUARD BODY)' into the byte-level / rule-level path on the SAME condition the
** VM lowerer uses -- byte-identity by construction. */
static int tp_parser_subtree_has_ref(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF)
        return 1;
    for (i = 0; i < ir->child_count; i++)
        if (tp_parser_subtree_has_ref(ir->children[i]))
            return 1;
    return 0;
}

/* ** The template rule index for a parametrized goal entry, addressed by its COMPACT
** index (the index over only the parametrized lex_goals[] entries -- the value
** TP_OP_PARSE_DEFERRED carries in ir->max). Mirrors vmcompile.c's `aux'
** computation, so the generated drain instantiates the SAME template the VM does.
** TP_NO_INDEX when the compact index has no entry (the non-parametrized drain). */
static uint32_t tp_parser_param_template_rule(const tinyparse_grammar *grammar,
                                              uint32_t compact_goal)
{
    uint32_t k, compact = 0;
    if (compact_goal == TP_NO_INDEX)
        return TP_NO_INDEX;
    for (k = 0; k < grammar->lex_goal_count; k++) {
        if (!grammar->lex_goals[k].is_parametrized)
            continue;
        if (compact == compact_goal)
            return grammar->lex_goals[k].template_rule_index;
        compact++;
    }
    return TP_NO_INDEX;
}

/* ** Return 1 if `ir' or any descendant invokes a grammar rule (a rule TP_OP_REF
** or a TP_OP_PARSE_DEFERRED drain). Subtrees with no rule invocation run inline
** using ordinary C locals without pushing savepoints or emitting switch cases. */
static int tp_parser_subtree_has_rule_ref(const tinyparse_grammar *grammar,
                                          const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF)
        return tp_parser_is_rule(grammar, ir->symbol);
    if (ir->op == TP_OP_PARSE_DEFERRED)
        return 1;
    if (ir->op == TP_OP_INJECT)
        return 0;
    for (i = 0; i < ir->child_count; i++)
        if (tp_parser_subtree_has_rule_ref(grammar, ir->children[i]))
            return 1;
    return 0;
}

/* ** Return 1 if `ir' or any descendant contains a TP_OP_RECOVER node. */
static int tp_parser_subtree_has_recover(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_RECOVER)
        return 1;
    for (i = 0; i < ir->child_count; i++)
        if (tp_parser_subtree_has_recover(ir->children[i]))
            return 1;
    return 0;
}

/* ** Emit the C expression that, at runtime, is the IR node `node's child[k]:
** simply `(<node>)->children[<k>]'. The structural path the emitter walked at emit
** time reaches the same node at run time because pack.c round-trips children in
** order. Allocates the small expression into a caller-supplied buffer so it can be
** passed down as the child's `node' argument. */
static void tp_parser_child_expr(char *buffer, const char *node, uint32_t k)
{
    /* buffer is sized generously by every caller (>= strlen(node)+24). */
    uint32_t i = 0, j = 0;
    char     digits[10];
    uint32_t dc = 0, v = k;
    buffer[i++] = '(';
    while (node[j] != '\0') buffer[i++] = node[j++];
    buffer[i++] = ')';
    buffer[i++] = '-'; buffer[i++] = '>';
    buffer[i++] = 'c'; buffer[i++] = 'h'; buffer[i++] = 'i';
    buffer[i++] = 'l'; buffer[i++] = 'd'; buffer[i++] = 'r';
    buffer[i++] = 'e'; buffer[i++] = 'n'; buffer[i++] = '[';
    if (v == 0) { digits[dc++] = '0'; }
    else { while (v > 0) { digits[dc++] = (char)('0' + v % 10u); v /= 10u; } }
    while (dc > 0) buffer[i++] = digits[--dc];
    buffer[i++] = ']';
    buffer[i] = '\0';
}

/* ** Emit an inline choice_first guard for one ordered-choice alternative:
**   - returns  0 when the alternative is open (always admitted; caller emits no skip label);
**   - returns -1 when the first-byte mask is empty (never admitted; caller skips the alt);
**   - returns  1 after emitting `if (...) goto <skip>;' (caller emits `<skip>:;'). */
static int tp_parser_emit_cf_guard(tp_parser_emit *ctx, tp_parser_cf_guard guard)
{
    tp_parser_cursor *c = ctx->cursor;
    uint32_t single_byte = 0;
    uint32_t bit_count;
    if (guard.alt == 0 || !guard.alt->choice_first_state || guard.alt->choice_first_open)
        return 0;
    bit_count = tp_parser_mask_popcount(guard.alt->choice_first_set, &single_byte);
    if (bit_count == 0u)
        return -1;
    if (bit_count == 1u) {
        tp_parser_text(c, "    if ((");
        tp_parser_text(c, guard.look);
        tp_parser_text(c, ") >= state->length || state->input[");
        tp_parser_text(c, guard.look);
        tp_parser_text(c, "] != ");
        tp_parser_u32(c, single_byte);
        tp_parser_text(c, "u) goto ");
        tp_parser_text(c, guard.skip);
        tp_parser_text(c, ";\n");
        return 1;
    }
    {
        uint32_t mask_id = tp_parser_intern_choice_mask(ctx, guard.alt->choice_first_set);
        tp_parser_text(c, "    { uint32_t cf_look = (");
        tp_parser_text(c, guard.look);
        tp_parser_text(c, "); if (cf_look >= state->length) goto ");
        tp_parser_text(c, guard.skip);
        tp_parser_text(c, "; { uint8_t cf_byte = state->input[cf_look]; if (((");
        tp_parser_name(c, ctx->prefix, "tp_parser_choice_mask", "choice_mask");
        tp_parser_byte(c, '_');
        tp_parser_u32(c, mask_id);
        tp_parser_text(c, "[cf_byte >> 3] >> (cf_byte & 7)) & 1) == 0) goto ");
        tp_parser_text(c, guard.skip);
        tp_parser_text(c, "; } }\n");
    }
    return 1;
}

/* ** Whether `child' has a closed non-empty FIRST set usable for a zero-extras
** fast-reject check on REPEAT/OPTIONAL. */
static int tp_parser_has_first_reject(const tp_ir *child)
{
    if (child == 0 || !child->choice_first_state || child->choice_first_open)
        return 0;
    return tp_parser_mask_popcount(child->choice_first_set, 0) > 0u;
}

/* ** True when the 256-bit FIRST mask `bits' has zero overlap with the
** single-byte fast whitespace class `ctx->space_fast_bytes'. */
static int tp_parser_mask_disjoint_space(const tp_parser_emit *ctx,
                                         const uint8_t bits[32])
{
    uint32_t b;
    if (ctx->space_fast_class_id == TP_NO_INDEX)
        return 0;
    for (b = 0; b < 256u; b++) {
        if (ctx->space_fast_bytes[b] != 0 &&
            ((bits[b >> 3] >> (b & 7)) & 1u) != 0u)
            return 0;
    }
    return 1;
}

/* ** Emit the boolean expression testing whether `child's closed FIRST set
** provably rejects the cursor byte without consuming extras (or after purely
** peeking past the leading single-byte whitespace class when disjoint). */
static void tp_parser_emit_first_reject(tp_parser_emit *ctx, const tp_ir *child)
{
    tp_parser_cursor *c = ctx->cursor;
    uint32_t single_byte = 0;
    uint32_t bit_count = tp_parser_mask_popcount(child->choice_first_set, &single_byte);
    if (bit_count == 1u) {
        if (ctx->space_fast_class_id != TP_NO_INDEX &&
            ctx->space_fast_bytes[single_byte] == 0) {
            tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_byte", "first_rejects_byte");
            tp_parser_text(c, "(state, ");
        } else {
            tp_parser_text(c, "tp_stackless_first_rejects_byte(state, ");
        }
        tp_parser_u32(c, single_byte);
        tp_parser_text(c, "u)");
    } else {
        uint32_t mask_id = tp_parser_intern_choice_mask(ctx, child->choice_first_set);
        if (tp_parser_mask_disjoint_space(ctx, child->choice_first_set)) {
            tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_mask", "first_rejects_mask");
            tp_parser_text(c, "(state, ");
        } else {
            tp_parser_text(c, "tp_stackless_first_rejects_mask(state, ");
        }
        tp_parser_name(c, ctx->prefix, "tp_parser_choice_mask", "choice_mask");
        tp_parser_byte(c, '_');
        tp_parser_u32(c, mask_id);
        tp_parser_text(c, ")");
    }
}

/* ** Emit a stackless rule call: push a new frame on `stack', save the return pc
** on the caller frame, jump directly to the callee's rule label, and emit the
** `case <pc>u:;' resumption point inside the single switch. */
static void tp_parser_emit_rule_call(tp_parser_emit *ctx, tp_parser_call_site call)
{
    tp_parser_cursor *c = ctx->cursor;
    uint32_t pc = ctx->next_pc++;
    tp_parser_text(c,
        "    { tp_stackless_frame *nf = tp_stackless_frame_push(&stack);\n"
        "      if (nf == 0) goto rule_oom;\n"
        "      fr->pc = ");
    tp_parser_u32(c, pc);
    tp_parser_text(c, "u;\n"
        "      nf->sink = fr->children;\n"
        "      nf->field = ");
    tp_parser_text(c, call.field);
    tp_parser_text(c, ";\n"
        "      nf->alias = ");
    tp_parser_text(c, call.alias);
    tp_parser_text(c, ";\n"
        "      fr = nf;\n"
        "      goto L_");
    tp_parser_rule_fn(c, ctx->prefix, ctx->grammar, call.target);
    tp_parser_text(c, "; }\n"
        "    case ");
    tp_parser_u32(c, pc);
    tp_parser_text(c, "u:;\n");
}

/* ** Emit `<prefix>_extras(state, <sink_expr>)', the same-TU inline extras
** wrapper (or direct tp_vm_extras fallback when extras are not all bakeable). */
static void tp_parser_emit_extras_call(tp_parser_emit *ctx, const char *sink_expr)
{
    tp_parser_cursor *c = ctx->cursor;
    tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
    tp_parser_text(c, "(state, ");
    tp_parser_text(c, sink_expr);
    tp_parser_byte(c, ')');
}

/* ** Emit the lookahead guard for a rule-level `(not GUARD BODY)'. If the guard
** matches at the cursor, set `sig = TP_VM_FAIL' and jump to `done_label'. */
static void tp_parser_emit_not_guard(tp_parser_emit *ctx, tp_parser_ir_site site,
                                     const char *done_label)
{
    tp_parser_cursor *c = ctx->cursor;
    const tp_ir *guard = site.ir->children[0];
    int guard_is_token_ref =
        guard != 0 && guard->op == TP_OP_REF &&
        tp_parser_is_token(ctx->grammar, guard->symbol);
    int guard_baked = 0;
    if (guard_is_token_ref && !tp_parser_has_goal_trigger(ctx->grammar, guard->symbol)) {
        uint32_t ti = tp_parser_token_index(ctx->grammar, guard->symbol);
        if (ti != TP_NO_INDEX && tp_parser_can_bake(ctx->grammar->tokens[ti].pattern))
            guard_baked = 1;
    }
    if (guard_baked) {
        tp_parser_text(c, "    { uint32_t nr_end; if (");
        tp_parser_token_fn(c, ctx->prefix, ctx->grammar, guard->symbol);
        tp_parser_text(c, "_match(state->parser->engine, state->input, state->length, state->position, &nr_end)) { sig = TP_VM_FAIL; goto ");
        tp_parser_text(c, done_label);
        tp_parser_text(c, "; } }\n");
    } else {
        tp_parser_text(c, "    if (tp_vm_not_rule_guard(state, ");
        if (guard_is_token_ref) {
            uint32_t ti = tp_parser_token_index(ctx->grammar, guard->symbol);
            char patexpr[64];
            tp_parser_token_pattern_expr(patexpr, ti == TP_NO_INDEX ? 0u : ti);
            tp_parser_text(c, patexpr);
            tp_parser_text(c, ", ");
            tp_parser_emit_symbol(c, guard->symbol);
        } else {
            char guardbuf[256];
            tp_parser_child_expr(guardbuf, site.node, 0);
            tp_parser_text(c, "(tp_ir *)(");
            tp_parser_text(c, guardbuf);
            tp_parser_text(c, "), TP_NO_SYMBOL");
        }
        tp_parser_text(c, ")) { sig = TP_VM_FAIL; goto ");
        tp_parser_text(c, done_label);
        tp_parser_text(c, "; }\n");
    }
}

/* ** Emit the post-match enqueue step of TP_OP_DEFER: copy the matched span into
** the parse arena and push it onto the resolved deferred slot. */
static void tp_parser_emit_defer_enqueue(tp_parser_emit *ctx, tp_parser_defer_site defer)
{
    tp_parser_cursor *c = ctx->cursor;
    tp_parser_text(c,
        "    if (sig == TP_VM_MATCH_OK) {\n"
        "        uint32_t df_start = ");
    tp_parser_text(c, defer.start_expr);
    tp_parser_text(c, ";\n"
        "        uint32_t df_look = ");
    tp_parser_text(c, defer.look_expr);
    tp_parser_text(c, ";\n"
        "        uint32_t df_len = state->position - df_start;\n"
        "        tp_slot_frame *df_slot;\n"
        "        tp_deferred_item df_item;\n"
        "        uint8_t *df_copy = 0;\n"
        "        if (df_len > 0u) {\n"
        "            uint32_t df_b;\n"
        "            df_copy = (uint8_t *)tp_alloc(state->parser->arena, df_len);\n"
        "            if (df_copy == 0) goto rule_oom;\n"
        "            for (df_b = 0; df_b < df_len; df_b++)\n"
        "                df_copy[df_b] = state->input[df_start + df_b];\n"
        "        }\n"
        "        df_item.text = df_copy;\n"
        "        df_item.text_len = df_len;\n"
        "        df_item.node_index = (fr->children != 0 && fr->children->count > df_look)\n"
        "            ? fr->children->items[df_look] : TP_NO_INDEX;\n"
        "        df_item._pad = 0;\n"
        "        df_slot = tp_slot_resolve(state, ");
    tp_parser_emit_symbol(c, defer.slot_symbol);
    tp_parser_text(c, ");\n"
        "        if (df_slot != 0) {\n"
        "            if (!tp_slot_push(state->parser->arena, df_slot, df_item)) goto rule_oom;\n"
        "        }\n"
        "    }\n");
}

/* ** Emit a leaf or combinator subtree that contains NO rule invocations. Because
** it never suspends across a rule call, it uses ordinary C local variables with
** zero savepoint pushes and zero switch cases, targeting `fr->children'. */
static void tp_parser_emit_inline_ir(tp_parser_emit *ctx, tp_parser_ir_site site)
{
    tp_parser_cursor *c = ctx->cursor;
    const tp_ir *ir = site.ir;
    int at_root = ctx->at_rule_root;
    ctx->at_rule_root = 0;

    switch (ir->op) {

    case TP_OP_REF:
        if (tp_parser_is_token(ctx->grammar, ir->symbol)) {
            tp_parser_text(c, "    sig = ");
            tp_parser_token_fn(c, ctx->prefix, ctx->grammar, ir->symbol);
            tp_parser_text(c, "(state, fr->children, ");
            tp_parser_text(c, site.field);
            tp_parser_text(c, ", ");
            tp_parser_text(c, site.alias);
            tp_parser_text(c, ");\n");
        } else {
            tp_parser_text(c, "    sig = tp_vm_do_match_pattern(state, 0, TP_NO_SYMBOL, fr->children, ");
            tp_parser_text(c, site.field);
            tp_parser_text(c, ", ");
            tp_parser_text(c, site.alias);
            tp_parser_text(c, ");\n");
        }
        break;

    case TP_OP_LITERAL: {
        if (ir->text.length == 0) {
            tp_parser_text(c, "    sig = tp_vm_do_match_pattern(state, (tp_ir *)(");
            tp_parser_text(c, site.node);
            tp_parser_text(c, "), ");
            tp_parser_emit_symbol(c, ir->symbol);
            tp_parser_text(c, ", fr->children, ");
            tp_parser_text(c, site.field);
            tp_parser_text(c, ", ");
            tp_parser_text(c, site.alias);
            tp_parser_text(c, ");\n");
        } else {
            tp_parser_text(c, "    sig = ");
            if (at_root)
                tp_parser_text(c, "tp_stackless_match_literal");
            else
                tp_parser_name(c, ctx->prefix, "tp_parser_match_literal", "match_literal");
            tp_parser_text(c, "(state, &(tp_literal_spec){ fr->children, ");
            tp_parser_emit_literal_bytes(c, ir->text);
            tp_parser_text(c, ", ");
            tp_parser_u32(c, ir->text.length);
            tp_parser_text(c, "u, ");
            tp_parser_emit_symbol(c, ir->symbol);
            tp_parser_text(c, ", ");
            tp_parser_text(c, site.field);
            tp_parser_text(c, ", ");
            tp_parser_text(c, site.alias);
            tp_parser_text(c, " });\n");
        }
        break;
    }

    case TP_OP_NOT:
        if (ir->child_count == 2 && tp_parser_subtree_has_ref(ir->children[1])) {
            uint32_t my = ctx->label++;
            char done_lbl[32];
            char child1buf[256];
            tp_parser_cursor t;
            t.bytes = done_lbl; t.length = 0;
            tp_parser_text(&t, "inr_done_"); tp_parser_u32(&t, my); done_lbl[t.length] = '\0';
            tp_parser_emit_not_guard(ctx, site, done_lbl);
            if (ir->children[1] == 0) {
                tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
            } else {
                tp_parser_child_expr(child1buf, site.node, 1);
                tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                    child1buf, ir->children[1], site.field, site.alias
                });
            }
            tp_parser_text(c, "    "); tp_parser_text(c, done_lbl); tp_parser_text(c, ":;\n");
            break;
        }
        /* FALLTHROUGH */
    case TP_OP_ANY:
    case TP_OP_CLASS:
    case TP_OP_CLASS_NAME:
    case TP_OP_NOT_KEYWORD:
        tp_parser_text(c, "    sig = tp_vm_do_byte_pattern(state, (tp_ir *)(");
        tp_parser_text(c, site.node);
        tp_parser_text(c, "), fr->children);\n");
        break;

    case TP_OP_EOF:
        tp_parser_text(c, "    sig = tp_vm_do_eof(state, fr->children);\n");
        break;

    case TP_OP_INJECT: {
        uint32_t which = tp_parser_inject_lookup(ctx, ir);
        tp_parser_text(c, "    sig = tp_vm_do_inject(state, fr->children, (tp_ir *)(");
        tp_parser_text(c, site.node);
        tp_parser_text(c, "), ");
        tp_parser_name(c, ctx->prefix, "tp_parser_inject_region", "inject_region");
        tp_parser_byte(c, '_');
        tp_parser_u32(c, which == TP_NO_INDEX ? 0u : which);
        tp_parser_text(c, ", (void *)(");
        tp_parser_text(c, site.node);
        tp_parser_text(c, "));\n");
        break;
    }

    case TP_OP_DEFERRED_SLOT:
        tp_parser_text(c, "    sig = tp_slot_claim(state, ");
        tp_parser_emit_symbol(c, ir->symbol);
        tp_parser_text(c, ") ? TP_VM_MATCH_OK : TP_VM_FAIL;\n");
        break;

    case TP_OP_FIELD: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            char childbuf[256];
            char fieldlit[32];
            tp_parser_cursor tmp;
            tp_parser_child_expr(childbuf, site.node, 0);
            tmp.bytes = fieldlit; tmp.length = 0;
            tp_parser_emit_symbol(&tmp, ir->symbol);
            fieldlit[tmp.length] = '\0';
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, fieldlit, site.alias
            });
        }
        break;
    }

    case TP_OP_ALIAS: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            char childbuf[256];
            char aliaslit[32];
            tp_parser_cursor tmp;
            tp_parser_child_expr(childbuf, site.node, 0);
            tmp.bytes = aliaslit; tmp.length = 0;
            tp_parser_emit_symbol(&tmp, ir->symbol);
            aliaslit[tmp.length] = '\0';
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, aliaslit
            });
        }
        break;
    }

    case TP_OP_SEQ: {
        uint32_t my = ctx->label++;
        uint32_t k;
        if (ir->child_count == 0) {
            tp_parser_text(c, "    sig = TP_VM_MATCH_OK;\n");
            break;
        }
        for (k = 0; k < ir->child_count; k++) {
            char childbuf[256];
            tp_parser_child_expr(childbuf, site.node, k);
            if (k == 0)
                ctx->at_rule_root = at_root;
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, ir->children[k], "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
            tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
            if (ctx->uses_recover) {
                tp_parser_text(c,
                    "    if (sig != TP_VM_MATCH_OK) {\n"
                    "        if (state->recover != 0 && state->position >= state->length &&\n"
                    "            state->position > state->recover_start) {\n"
                    "            if (!tp_vm_recover_insert(state, fr->children)) goto rule_oom;\n"
                    "        } else { sig = TP_VM_FAIL; goto iseq_");
                tp_parser_u32(c, my);
                tp_parser_text(c, "; }\n    }\n");
            } else {
                tp_parser_text(c, "    if (sig != TP_VM_MATCH_OK) { sig = TP_VM_FAIL; goto iseq_");
                tp_parser_u32(c, my);
                tp_parser_text(c, "; }\n");
            }
        }
        tp_parser_text(c, "    sig = TP_VM_MATCH_OK;\n    iseq_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n");
        break;
    }

    case TP_OP_CHOICE: {
        uint32_t my = ctx->label++;
        uint32_t k;
        if (ir->child_count >= 2u && ir->child_count <= 64u) {
            tp_parser_choice_plan plan;
            tp_parser_build_choice_plan(ir, &plan);
            if (plan.used_mask == 0ULL) {
                tp_parser_text(c, "    if (!");
                tp_parser_emit_extras_call(ctx, "fr->children");
                tp_parser_text(c, ") goto rule_oom;\n    sig = TP_VM_FAIL;\n");
                break;
            }
            {
                uint32_t tab_id = tp_parser_intern_choice_table(ctx, &plan);
                tp_parser_text(c, "    {\n");
                tp_parser_text(c, "    uint32_t ich_c_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = state->parser->builder.count;\n");
                tp_parser_text(c, "    uint32_t ich_p_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = state->position;\n");
                tp_parser_text(c, "    uint32_t ich_s_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
                tp_parser_text(c, "    uint64_t ich_h_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = tp_vm_held_mark(state);\n");
                tp_parser_text(c, "    uint32_t ich_ce_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = state->content_end;\n");
                if (ctx->uses_recover) {
                    tp_parser_text(c, "    const tp_ir *ich_r_"); tp_parser_u32(c, my);
                    tp_parser_text(c, " = state->recover;\n    state->recover = 0;\n");
                }
                tp_parser_text(c, "    uint64_t ich_m_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                if (!at_root) {
                    tp_parser_text(c, "    if (!");
                    tp_parser_emit_extras_call(ctx, "fr->children");
                    tp_parser_text(c, ") goto rule_oom;\n");
                } else {
                    tp_parser_text(c,
                        "    if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, fr->children)) goto rule_oom;\n");
                }
                tp_parser_text(c, "    ich_m_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = (state->position < state->length) ? (uint64_t)");
                tp_parser_name(c, ctx->prefix, "tp_parser_chtab", "chtab");
                tp_parser_byte(c, '_'); tp_parser_u32(c, tab_id);
                tp_parser_text(c, "[state->input[state->position]] : ");
                tp_parser_u64_hex(c, plan.eof_mask);
                tp_parser_text(c, ";\n    sig = TP_VM_FAIL;\n");
                tp_parser_text(c, "    while (ich_m_"); tp_parser_u32(c, my);
                tp_parser_text(c, " != 0ULL) {\n        uint32_t ich_a_"); tp_parser_u32(c, my);
                tp_parser_text(c, " = tp_ctz64(ich_m_"); tp_parser_u32(c, my);
                tp_parser_text(c, ");\n        ich_m_"); tp_parser_u32(c, my);
                tp_parser_text(c, " &= ich_m_"); tp_parser_u32(c, my); tp_parser_text(c, " - 1ULL;\n");
                if (ctx->uses_slots)
                    tp_parser_text(c, "        if (!tp_slot_save_push(state)) goto rule_oom;\n");
                tp_parser_text(c, "        switch (ich_a_"); tp_parser_u32(c, my); tp_parser_text(c, ") {\n");
                for (k = 0; k < ir->child_count; k++) {
                    char childbuf[256];
                    if ((plan.used_mask & (1ULL << k)) == 0ULL)
                        continue;
                    tp_parser_text(c, "        case "); tp_parser_u32(c, k); tp_parser_text(c, "u:\n");
                    tp_parser_child_expr(childbuf, site.node, k);
                    tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                        childbuf, ir->children[k], site.field, site.alias
                    });
                    tp_parser_text(c, "            break;\n");
                }
                tp_parser_text(c, "        default: sig = TP_VM_FAIL; break;\n        }\n");
                tp_parser_text(c, "        if (sig == TP_VM_OOM) goto rule_oom;\n");
                tp_parser_text(c, "        if (sig == TP_VM_MATCH_OK) { ");
                if (ctx->uses_slots)
                    tp_parser_text(c, "tp_slot_save_commit_pop(state); ");
                tp_parser_text(c, "break; }\n");
                if (ctx->uses_slots)
                    tp_parser_text(c, "        tp_slot_save_restore_pop(state);\n");
                tp_parser_text(c, "        state->parser->builder.count = ich_c_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                tp_parser_text(c, "        state->position = ich_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                tp_parser_text(c, "        if (fr->children) fr->children->count = ich_s_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                tp_parser_text(c, "        tp_vm_held_reset(state, ich_h_"); tp_parser_u32(c, my); tp_parser_text(c, ");\n");
                tp_parser_text(c, "        state->content_end = ich_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n    }\n");
                if (ctx->uses_recover) {
                    tp_parser_text(c, "    state->recover = ich_r_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                }
                tp_parser_text(c, "    }\n");
            }
            break;
        }
        {
        uint32_t emitted_alts = 0;
        char look_name[32];
        tp_parser_cursor t;
        t.bytes = look_name; t.length = 0;
        tp_parser_text(&t, "ich_lk_"); tp_parser_u32(&t, my); look_name[t.length] = '\0';
        tp_parser_text(c, "    {\n");
        tp_parser_text(c, "    uint32_t ich_c_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->parser->builder.count;\n");
        tp_parser_text(c, "    uint32_t ich_p_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->position;\n");
        tp_parser_text(c, "    uint32_t ich_s_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
        tp_parser_text(c, "    uint64_t ich_h_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = tp_vm_held_mark(state);\n");
        tp_parser_text(c, "    uint32_t ich_ce_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->content_end;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c, "    const tp_ir *ich_r_"); tp_parser_u32(c, my);
            tp_parser_text(c, " = state->recover;\n    state->recover = 0;\n");
        }
        tp_parser_text(c, "    uint32_t "); tp_parser_text(c, look_name); tp_parser_text(c, ";\n    if (!");
        tp_parser_emit_extras_call(ctx, "fr->children");
        tp_parser_text(c, ") goto rule_oom;\n");
        tp_parser_text(c, "    "); tp_parser_text(c, look_name);
        tp_parser_text(c, " = state->position;\n");
        tp_parser_text(c, "    (void)"); tp_parser_text(c, look_name); tp_parser_text(c, ";\n");
        for (k = 0; k < ir->child_count; k++) {
            char childbuf[256];
            char skip_lbl[48];
            int guarded;
            t.bytes = skip_lbl; t.length = 0;
            tp_parser_text(&t, "ich_sk_"); tp_parser_u32(&t, my);
            tp_parser_byte(&t, '_'); tp_parser_u32(&t, k); skip_lbl[t.length] = '\0';
            guarded = tp_parser_emit_cf_guard(ctx, (tp_parser_cf_guard){
                ir->children[k], look_name, skip_lbl
            });
            if (guarded < 0)
                continue;
            emitted_alts++;
            if (ctx->uses_slots)
                tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
            tp_parser_child_expr(childbuf, site.node, k);
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, ir->children[k], site.field, site.alias
            });
            tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
            tp_parser_text(c, "    if (sig == TP_VM_MATCH_OK) { ");
            if (ctx->uses_slots)
                tp_parser_text(c, "tp_slot_save_commit_pop(state); ");
            if (ctx->uses_recover) {
                tp_parser_text(c, "state->recover = ich_r_"); tp_parser_u32(c, my); tp_parser_text(c, "; ");
            }
            tp_parser_text(c, "goto ich_d_"); tp_parser_u32(c, my); tp_parser_text(c, "; }\n");
            if (ctx->uses_slots)
                tp_parser_text(c, "    tp_slot_save_restore_pop(state);\n");
            tp_parser_text(c, "    state->parser->builder.count = ich_c_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
            tp_parser_text(c, "    state->position = ich_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
            tp_parser_text(c, "    if (fr->children) fr->children->count = ich_s_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
            tp_parser_text(c, "    tp_vm_held_reset(state, ich_h_"); tp_parser_u32(c, my); tp_parser_text(c, ");\n");
            tp_parser_text(c, "    state->content_end = ich_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
            if (guarded > 0) {
                tp_parser_text(c, "    "); tp_parser_text(c, skip_lbl); tp_parser_text(c, ":;\n");
            }
        }
        if (ctx->uses_recover) {
            tp_parser_text(c, "    state->recover = ich_r_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        if (emitted_alts > 0) {
            tp_parser_text(c, "    ich_d_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
        } else {
            tp_parser_text(c, "    (void)ich_c_"); tp_parser_u32(c, my);
            tp_parser_text(c, "; (void)ich_p_"); tp_parser_u32(c, my);
            tp_parser_text(c, "; (void)ich_s_"); tp_parser_u32(c, my);
            tp_parser_text(c, "; (void)ich_h_"); tp_parser_u32(c, my);
            tp_parser_text(c, "; (void)ich_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    }\n");
        }
        break;
    }

    case TP_OP_REPEAT: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        int can_reject = tp_parser_has_first_reject(child);
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    {\n");
        if (ir->min == 0 && can_reject) {
            tp_parser_text(c, "    if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { sig = TP_VM_MATCH_OK; } else {\n");
        }
        tp_parser_text(c, "    uint32_t irp_r_"); tp_parser_u32(c, my); tp_parser_text(c, " = 0u;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c, "    const tp_ir *irp_rec_"); tp_parser_u32(c, my);
            tp_parser_text(c, " = state->recover;\n    state->recover = 0;\n");
        }
        tp_parser_text(c, "    for (;;) {\n");
        if (ir->max != 0) {
            tp_parser_text(c, "        if (irp_r_"); tp_parser_u32(c, my);
            tp_parser_text(c, " >= "); tp_parser_u32(c, ir->max); tp_parser_text(c, "u) { ");
            if (ctx->uses_recover) {
                tp_parser_text(c, "state->recover = irp_rec_"); tp_parser_u32(c, my); tp_parser_text(c, "; ");
            }
            tp_parser_text(c, "sig = (irp_r_"); tp_parser_u32(c, my);
            tp_parser_text(c, " >= "); tp_parser_u32(c, ir->min);
            tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL; break; }\n");
        }
        tp_parser_text(c, "        uint32_t irp_c_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->parser->builder.count;\n");
        tp_parser_text(c, "        uint32_t irp_p_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->position;\n");
        tp_parser_text(c, "        uint32_t irp_s_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
        tp_parser_text(c, "        uint64_t irp_h_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = tp_vm_held_mark(state);\n");
        tp_parser_text(c, "        uint32_t irp_ce_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->content_end;\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "        if (!tp_slot_save_push(state)) goto rule_oom;\n");
        if (child == 0) {
            tp_parser_text(c, "        sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
        }
        tp_parser_text(c, "        if (sig == TP_VM_OOM) goto rule_oom;\n");
        tp_parser_text(c, "        if (sig != TP_VM_MATCH_OK || state->position == irp_p_");
        tp_parser_u32(c, my); tp_parser_text(c, ") {\n");
        if (ctx->uses_slots)
            tp_parser_text(c,
                "            if (sig != TP_VM_MATCH_OK) tp_slot_save_restore_pop(state);\n"
                "            else tp_slot_save_commit_pop(state);\n");
        tp_parser_text(c, "            state->parser->builder.count = irp_c_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "            state->position = irp_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "            if (fr->children) fr->children->count = irp_s_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "            tp_vm_held_reset(state, irp_h_"); tp_parser_u32(c, my); tp_parser_text(c, ");\n");
        tp_parser_text(c, "            state->content_end = irp_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        if (ctx->uses_recover) {
            tp_parser_text(c, "            state->recover = irp_rec_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "            sig = (irp_r_"); tp_parser_u32(c, my);
        tp_parser_text(c, " >= "); tp_parser_u32(c, ir->min);
        tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL; break;\n        }\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "        tp_slot_save_commit_pop(state);\n");
        tp_parser_text(c, "        irp_r_"); tp_parser_u32(c, my); tp_parser_text(c, "++;\n");
        if (can_reject) {
            tp_parser_text(c, "        if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { ");
            if (ctx->uses_recover) {
                tp_parser_text(c, "state->recover = irp_rec_"); tp_parser_u32(c, my); tp_parser_text(c, "; ");
            }
            tp_parser_text(c, "sig = (irp_r_"); tp_parser_u32(c, my);
            tp_parser_text(c, " >= "); tp_parser_u32(c, ir->min);
            tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL; break; }\n");
        }
        tp_parser_text(c, "    }\n");
        if (ir->min == 0 && can_reject)
            tp_parser_text(c, "    }\n");
        tp_parser_text(c, "    }\n");
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        int can_reject = tp_parser_has_first_reject(child);
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    {\n");
        if (can_reject) {
            tp_parser_text(c, "    if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { sig = TP_VM_MATCH_OK; } else {\n");
        }
        tp_parser_text(c, "    uint32_t iop_c_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->parser->builder.count;\n");
        tp_parser_text(c, "    uint32_t iop_p_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->position;\n");
        tp_parser_text(c, "    uint32_t iop_s_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
        tp_parser_text(c, "    uint64_t iop_h_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = tp_vm_held_mark(state);\n");
        tp_parser_text(c, "    uint32_t iop_ce_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->content_end;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c, "    const tp_ir *iop_r_"); tp_parser_u32(c, my);
            tp_parser_text(c, " = state->recover;\n    state->recover = 0;\n");
        }
        if (ctx->uses_slots)
            tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
        tp_parser_text(c, "    if (sig != TP_VM_MATCH_OK) {\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "        tp_slot_save_restore_pop(state);\n");
        tp_parser_text(c, "        state->parser->builder.count = iop_c_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        state->position = iop_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        if (fr->children) fr->children->count = iop_s_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        tp_vm_held_reset(state, iop_h_"); tp_parser_u32(c, my); tp_parser_text(c, ");\n");
        tp_parser_text(c, "        state->content_end = iop_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n    }");
        if (ctx->uses_slots)
            tp_parser_text(c, " else { tp_slot_save_commit_pop(state); }");
        tp_parser_text(c, "\n");
        if (ctx->uses_recover) {
            tp_parser_text(c, "    state->recover = iop_r_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    sig = TP_VM_MATCH_OK;\n");
        if (can_reject)
            tp_parser_text(c, "    }\n");
        tp_parser_text(c, "    }\n");
        break;
    }

    case TP_OP_GOAL: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    { uint32_t igl_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->active_goal;\n    state->active_goal = ");
        tp_parser_emit_symbol(c, ir->symbol); tp_parser_text(c, ";\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            ctx->at_rule_root = at_root;
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c, "    state->active_goal = igl_"); tp_parser_u32(c, my); tp_parser_text(c, "; }\n");
        break;
    }

    case TP_OP_NO_EXTRAS: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    { int ine_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->no_extras;\n    state->no_extras = ");
        tp_parser_text(c, ir->min == 0 ? "1" : "0"); tp_parser_text(c, ";\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c, "    state->no_extras = ine_"); tp_parser_u32(c, my); tp_parser_text(c, "; }\n");
        break;
    }

    case TP_OP_RECOVER: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    {\n");
        tp_parser_text(c, "    uint32_t irc_c_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->parser->builder.count;\n");
        tp_parser_text(c, "    uint32_t irc_p_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->position;\n");
        tp_parser_text(c, "    uint32_t irc_s_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
        tp_parser_text(c, "    uint64_t irc_h_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = tp_vm_held_mark(state);\n");
        tp_parser_text(c, "    uint32_t irc_ce_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->content_end;\n");
        tp_parser_text(c, "    const tp_ir *irc_r_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->recover;\n");
        tp_parser_text(c, "    int irc_f_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->recover_fired;\n");
        tp_parser_text(c, "    uint32_t irc_st_"); tp_parser_u32(c, my);
        tp_parser_text(c, " = state->recover_start;\n");
        tp_parser_text(c, "    int irc_try_"); tp_parser_u32(c, my); tp_parser_text(c, " = 0;\n");
        tp_parser_text(c, "    irc_retry_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
        tp_parser_text(c, "    if (sig != TP_VM_MATCH_OK && irc_try_"); tp_parser_u32(c, my);
        tp_parser_text(c, " == 0) {\n        irc_try_"); tp_parser_u32(c, my); tp_parser_text(c, " = 1;\n");
        tp_parser_text(c, "        state->parser->builder.count = irc_c_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        state->position = irc_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        if (fr->children) fr->children->count = irc_s_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        tp_vm_held_reset(state, irc_h_"); tp_parser_u32(c, my); tp_parser_text(c, ");\n");
        tp_parser_text(c, "        state->content_end = irc_ce_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        state->recover = (const tp_ir *)("); tp_parser_text(c, site.node); tp_parser_text(c, ");\n");
        tp_parser_text(c, "        state->recover_fired = 0;\n");
        tp_parser_text(c, "        state->recover_start = irc_p_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        goto irc_retry_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n    }\n");
        tp_parser_text(c, "    state->recover = irc_r_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    state->recover_fired = irc_f_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    state->recover_start = irc_st_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n    }\n");
        break;
    }

    case TP_OP_DEFER: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        char pos_var[32], look_var[32];
        tp_parser_cursor t;
        t.bytes = pos_var; t.length = 0;
        tp_parser_text(&t, "idf_p_"); tp_parser_u32(&t, my); pos_var[t.length] = '\0';
        t.bytes = look_var; t.length = 0;
        tp_parser_text(&t, "idf_l_"); tp_parser_u32(&t, my); look_var[t.length] = '\0';
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, pos_var);
        tp_parser_text(c, " = state->position; uint32_t "); tp_parser_text(c, look_var);
        tp_parser_text(c, " = fr->children ? fr->children->count : 0u;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_inline_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
        tp_parser_emit_defer_enqueue(ctx, (tp_parser_defer_site){
            ir->symbol, pos_var, look_var
        });
        tp_parser_text(c, "    }\n");
        break;
    }

    default:
        tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        break;
    }
}

/* ** Emit an IR subtree that may suspend across one or more rule calls (part of
** the single-switch stackless state machine). Subtrees with no rule calls delegate
** directly to tp_parser_emit_inline_ir with zero savepoint overhead. Combinators
** spanning rule calls keep live marks on `stack`'s segmented savepoint stack so
** zero C local variables cross a `case <pc>u:;' resumption boundary. */
static void tp_parser_emit_flat_ir(tp_parser_emit *ctx, tp_parser_ir_site site)
{
    tp_parser_cursor *c = ctx->cursor;
    const tp_ir *ir = site.ir;
    int at_root = ctx->at_rule_root;

    if (!tp_parser_subtree_has_rule_ref(ctx->grammar, ir)) {
        tp_parser_emit_inline_ir(ctx, site);
        return;
    }
    ctx->at_rule_root = 0;

    switch (ir->op) {

    case TP_OP_REF:
        tp_parser_emit_rule_call(ctx, (tp_parser_call_site){
            ir->symbol, site.field, site.alias
        });
        break;

    case TP_OP_FIELD: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            char childbuf[256];
            char fieldlit[32];
            tp_parser_cursor tmp;
            tp_parser_child_expr(childbuf, site.node, 0);
            tmp.bytes = fieldlit; tmp.length = 0;
            tp_parser_emit_symbol(&tmp, ir->symbol);
            fieldlit[tmp.length] = '\0';
            ctx->at_rule_root = at_root;
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, fieldlit, site.alias
            });
        }
        break;
    }

    case TP_OP_ALIAS: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            char childbuf[256];
            char aliaslit[32];
            tp_parser_cursor tmp;
            tp_parser_child_expr(childbuf, site.node, 0);
            tmp.bytes = aliaslit; tmp.length = 0;
            tp_parser_emit_symbol(&tmp, ir->symbol);
            aliaslit[tmp.length] = '\0';
            ctx->at_rule_root = at_root;
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, aliaslit
            });
        }
        break;
    }

    case TP_OP_SEQ: {
        uint32_t my = ctx->label++;
        uint32_t k;
        if (ir->child_count == 0) {
            tp_parser_text(c, "    sig = TP_VM_MATCH_OK;\n");
            break;
        }
        for (k = 0; k < ir->child_count; k++) {
            char childbuf[256];
            tp_parser_child_expr(childbuf, site.node, k);
            if (k == 0)
                ctx->at_rule_root = at_root;
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, ir->children[k], "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
            tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
            if (ctx->uses_recover) {
                tp_parser_text(c,
                    "    if (sig != TP_VM_MATCH_OK) {\n"
                    "        if (state->recover != 0 && state->position >= state->length &&\n"
                    "            state->position > state->recover_start) {\n"
                    "            if (!tp_vm_recover_insert(state, fr->children)) goto rule_oom;\n"
                    "        } else { sig = TP_VM_FAIL; goto seq_done_");
                tp_parser_u32(c, my);
                tp_parser_text(c, "; }\n    }\n");
            } else {
                tp_parser_text(c, "    if (sig != TP_VM_MATCH_OK) { sig = TP_VM_FAIL; goto seq_done_");
                tp_parser_u32(c, my);
                tp_parser_text(c, "; }\n");
            }
        }
        tp_parser_text(c, "    sig = TP_VM_MATCH_OK;\n    seq_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n");
        break;
    }

    case TP_OP_CHOICE: {
        uint32_t my = ctx->label++;
        uint32_t k;
        if (ir->child_count >= 2u && ir->child_count <= 64u) {
            tp_parser_choice_plan plan;
            tp_parser_build_choice_plan(ir, &plan);
            if (plan.used_mask == 0ULL) {
                tp_parser_text(c, "    if (!");
                tp_parser_emit_extras_call(ctx, "fr->children");
                tp_parser_text(c, ") goto rule_oom;\n    sig = TP_VM_FAIL;\n");
                break;
            }
            {
                uint32_t tab_id = tp_parser_intern_choice_table(ctx, &plan);
                uint64_t direct_rule_mask = 0ULL;
                tp_parser_rule_target targets[64];
                uint64_t retry_mask;
                int use_direct;
                uint32_t done_pc = 0;

                for (k = 0; k < ir->child_count; k++) {
                    if ((plan.used_mask & (1ULL << k)) != 0ULL &&
                        tp_parser_unwrap_rule_call(ctx->grammar, ir->children[k], &targets[k])) {
                        direct_rule_mask |= (1ULL << k);
                    }
                }
                use_direct = (!ctx->uses_slots && direct_rule_mask != 0ULL);
                if (use_direct)
                    done_pc = ctx->next_pc++;
                if (!ctx->uses_recover && !ctx->uses_slots)
                    retry_mask = (plan.used_mask & ~direct_rule_mask) | (plan.used_mask & plan.multi_mask);
                else
                    retry_mask = plan.used_mask;

                tp_parser_text(c, "    {\n");
                if (retry_mask != 0ULL) {
                    tp_parser_text(c,
                        "      uint32_t ch_sc = state->parser->builder.count;\n"
                        "      uint32_t ch_sp = state->position;\n"
                        "      uint32_t ch_ss = fr->children ? fr->children->count : 0u;\n"
                        "      uint64_t ch_sh = tp_vm_held_mark(state);\n"
                        "      uint32_t ch_sce = state->content_end;\n");
                }
                tp_parser_text(c,
                    "      uint64_t ch_m;\n");
                if (!at_root) {
                    tp_parser_text(c, "      if (!");
                    tp_parser_emit_extras_call(ctx, "fr->children");
                    tp_parser_text(c, ") goto rule_oom;\n");
                } else {
                    tp_parser_text(c,
                        "      if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, fr->children)) goto rule_oom;\n");
                }
                tp_parser_text(c,
                    "      ch_m = (state->position < state->length) ? (uint64_t)");
                tp_parser_name(c, ctx->prefix, "tp_parser_chtab", "chtab");
                tp_parser_byte(c, '_'); tp_parser_u32(c, tab_id);
                tp_parser_text(c, "[state->input[state->position]] : ");
                tp_parser_u64_hex(c, plan.eof_mask);
                tp_parser_text(c, ";\n"
                    "      if (ch_m == 0ULL) { sig = TP_VM_FAIL; goto ch_done_");
                tp_parser_u32(c, my);
                tp_parser_text(c, "; }\n"
                    "      ch_alt = tp_ctz64(ch_m);\n"
                    "      ch_m &= ch_m - 1ULL;\n");
                if (use_direct) {
                    tp_parser_text(c, "      if (ch_m == 0ULL");
                    if (ctx->uses_recover)
                        tp_parser_text(c, " && state->recover == 0");
                    if (direct_rule_mask != plan.used_mask) {
                        tp_parser_text(c, " && (((1ULL << ch_alt) & ");
                        tp_parser_u64_hex(c, direct_rule_mask);
                        tp_parser_text(c, ") != 0ULL)");
                    }
                    tp_parser_text(c, ") {\n"
                        "          tp_stackless_frame *nf = tp_stackless_frame_push(&stack);\n"
                        "          if (nf == 0) goto rule_oom;\n"
                        "          fr->pc = ");
                    tp_parser_u32(c, done_pc);
                    tp_parser_text(c, "u;\n"
                        "          nf->sink = fr->children;\n"
                        "          switch (ch_alt) {\n");
                    for (k = 0; k < ir->child_count; k++) {
                        if ((direct_rule_mask & (1ULL << k)) == 0ULL)
                            continue;
                        tp_parser_text(c, "          case "); tp_parser_u32(c, k);
                        tp_parser_text(c, "u: nf->field = ");
                        if (targets[k].has_field)
                            tp_parser_emit_symbol(c, targets[k].field_symbol);
                        else
                            tp_parser_text(c, site.field);
                        tp_parser_text(c, "; nf->alias = ");
                        if (targets[k].has_alias)
                            tp_parser_emit_symbol(c, targets[k].alias_symbol);
                        else
                            tp_parser_text(c, site.alias);
                        tp_parser_text(c, "; fr = nf; goto L_");
                        tp_parser_rule_fn(c, ctx->prefix, ctx->grammar, targets[k].symbol);
                        tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "          default: goto ch_done_");
                    tp_parser_u32(c, my);
                    tp_parser_text(c, ";\n          }\n      }\n");
                }
                if (retry_mask != 0ULL) {
                    tp_parser_text(c,
                        "      { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
                        "        if (sv == 0) goto rule_oom;\n"
                        "        sv->saved_count = ch_sc;\n"
                        "        sv->saved_pos = ch_sp;\n"
                        "        sv->saved_sink = ch_ss;\n"
                        "        sv->saved_held = ch_sh;\n"
                        "        sv->saved_content = ch_sce;\n"
                        "        sv->saved_mask = ch_m;\n");
                    if (ctx->uses_recover) {
                        tp_parser_text(c,
                            "        sv->saved_ptr = state->recover;\n"
                            "        state->recover = 0;\n");
                    }
                    tp_parser_text(c, "      }\n    }\n");
                    tp_parser_text(c, "    ch_disp_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
                    if (ctx->uses_slots)
                        tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
                    tp_parser_text(c, "    switch (ch_alt) {\n");
                    for (k = 0; k < ir->child_count; k++) {
                        if ((retry_mask & (1ULL << k)) == 0ULL)
                            continue;
                        tp_parser_text(c, "    case "); tp_parser_u32(c, k);
                        tp_parser_text(c, "u: goto ch_alt_"); tp_parser_u32(c, my);
                        tp_parser_byte(c, '_'); tp_parser_u32(c, k); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "    default: sig = TP_VM_FAIL; goto ch_end_");
                    tp_parser_u32(c, my); tp_parser_text(c, ";\n    }\n");
                    for (k = 0; k < ir->child_count; k++) {
                        char childbuf[256];
                        if ((retry_mask & (1ULL << k)) == 0ULL)
                            continue;
                        tp_parser_text(c, "    ch_alt_"); tp_parser_u32(c, my);
                        tp_parser_byte(c, '_'); tp_parser_u32(c, k); tp_parser_text(c, ":;\n");
                        tp_parser_child_expr(childbuf, site.node, k);
                        tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                            childbuf, ir->children[k], site.field, site.alias
                        });
                        tp_parser_text(c, "    goto ch_end_"); tp_parser_u32(c, my); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "    ch_end_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
                    tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
                    tp_parser_text(c, "    if (sig == TP_VM_MATCH_OK) { ");
                    if (ctx->uses_slots)
                        tp_parser_text(c, "tp_slot_save_commit_pop(state); ");
                    if (ctx->uses_recover)
                        tp_parser_text(c, "state->recover = (const tp_ir *)tp_stackless_save_top(&stack)->saved_ptr; ");
                    tp_parser_text(c, "tp_stackless_save_pop(&stack); goto ch_done_");
                    tp_parser_u32(c, my); tp_parser_text(c, "; }\n");
                    if (ctx->uses_slots)
                        tp_parser_text(c, "    tp_slot_save_restore_pop(state);\n");
                    tp_parser_text(c,
                        "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
                        "      state->parser->builder.count = sv->saved_count;\n"
                        "      state->position = sv->saved_pos;\n"
                        "      if (fr->children) fr->children->count = sv->saved_sink;\n"
                        "      tp_vm_held_reset(state, sv->saved_held);\n"
                        "      state->content_end = sv->saved_content;\n"
                        "      if (sv->saved_mask != 0ULL) {\n"
                        "          uint64_t next_m = sv->saved_mask;\n"
                        "          ch_alt = tp_ctz64(next_m);\n"
                        "          sv->saved_mask = next_m & (next_m - 1ULL);\n"
                        "          goto ch_disp_");
                    tp_parser_u32(c, my);
                    tp_parser_text(c, ";\n      }\n");
                    if (ctx->uses_recover)
                        tp_parser_text(c, "      state->recover = (const tp_ir *)sv->saved_ptr;\n");
                    tp_parser_text(c, "      tp_stackless_save_pop(&stack); }\n    sig = TP_VM_FAIL;\n");
                } else {
                    tp_parser_text(c, "    }\n");
                }
                if (use_direct) {
                    tp_parser_text(c, "    case "); tp_parser_u32(c, done_pc); tp_parser_text(c, "u:;\n");
                }
                tp_parser_text(c, "    ch_done_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
            }
            break;
        }
        {
        uint32_t emitted_alts = 0;
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->saved_count = state->parser->builder.count;\n"
            "      sv->saved_pos = state->position;\n"
            "      sv->saved_sink = fr->children ? fr->children->count : 0u;\n"
            "      sv->saved_held = tp_vm_held_mark(state);\n"
            "      sv->saved_content = state->content_end;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c,
                "      sv->saved_ptr = state->recover;\n"
                "      state->recover = 0;\n");
        }
        tp_parser_text(c, "      if (!");
        tp_parser_emit_extras_call(ctx, "fr->children");
        tp_parser_text(c, ") goto rule_oom;\n      sv->aux = state->position; }\n");
        for (k = 0; k < ir->child_count; k++) {
            char childbuf[256];
            char skip_lbl[48];
            tp_parser_cursor t;
            int guarded;
            t.bytes = skip_lbl; t.length = 0;
            tp_parser_text(&t, "ch_sk_"); tp_parser_u32(&t, my);
            tp_parser_byte(&t, '_'); tp_parser_u32(&t, k); skip_lbl[t.length] = '\0';
            guarded = tp_parser_emit_cf_guard(ctx, (tp_parser_cf_guard){
                ir->children[k], "tp_stackless_save_top(&stack)->aux", skip_lbl
            });
            if (guarded < 0)
                continue;
            emitted_alts++;
            if (ctx->uses_slots)
                tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
            tp_parser_child_expr(childbuf, site.node, k);
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, ir->children[k], site.field, site.alias
            });
            tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");
            tp_parser_text(c, "    if (sig == TP_VM_MATCH_OK) { ");
            if (ctx->uses_slots)
                tp_parser_text(c, "tp_slot_save_commit_pop(state); ");
            if (ctx->uses_recover)
                tp_parser_text(c, "state->recover = (const tp_ir *)tp_stackless_save_top(&stack)->saved_ptr; ");
            tp_parser_text(c, "tp_stackless_save_pop(&stack); goto ch_done_");
            tp_parser_u32(c, my); tp_parser_text(c, "; }\n");
            if (ctx->uses_slots)
                tp_parser_text(c, "    tp_slot_save_restore_pop(state);\n");
            tp_parser_text(c,
                "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
                "      state->parser->builder.count = sv->saved_count;\n"
                "      state->position = sv->saved_pos;\n"
                "      if (fr->children) fr->children->count = sv->saved_sink;\n"
                "      tp_vm_held_reset(state, sv->saved_held);\n"
                "      state->content_end = sv->saved_content; }\n");
            if (guarded > 0) {
                tp_parser_text(c, "    "); tp_parser_text(c, skip_lbl); tp_parser_text(c, ":;\n");
            }
        }
        if (ctx->uses_recover)
            tp_parser_text(c, "    state->recover = (const tp_ir *)tp_stackless_save_top(&stack)->saved_ptr;\n");
        tp_parser_text(c, "    tp_stackless_save_pop(&stack);\n    sig = TP_VM_FAIL;\n");
        if (emitted_alts > 0) {
            tp_parser_text(c, "    ch_done_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
        }
        }
        break;
    }

    case TP_OP_REPEAT: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        int can_reject = tp_parser_has_first_reject(child);
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        if (ir->min == 0 && can_reject) {
            tp_parser_text(c, "    if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { sig = TP_VM_MATCH_OK; goto rp_done_");
            tp_parser_u32(c, my);
            tp_parser_text(c, "; }\n");
        }
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->aux = 0u;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c,
                "      sv->saved_ptr = state->recover;\n"
                "      state->recover = 0;\n");
        }
        tp_parser_text(c, "    }\n    rp_loop_"); tp_parser_u32(c, my); tp_parser_text(c, ":;\n");
        if (ir->max != 0) {
            tp_parser_text(c,
                "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
                "      if (sv->aux >= ");
            tp_parser_u32(c, ir->max);
            tp_parser_text(c, "u) { ");
            if (ctx->uses_recover)
                tp_parser_text(c, "state->recover = (const tp_ir *)sv->saved_ptr; ");
            tp_parser_text(c, "sig = (sv->aux >= ");
            tp_parser_u32(c, ir->min);
            tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL; tp_stackless_save_pop(&stack); goto rp_done_");
            tp_parser_u32(c, my); tp_parser_text(c, "; } }\n");
        }
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      sv->saved_count = state->parser->builder.count;\n"
            "      sv->saved_pos = state->position;\n"
            "      sv->saved_sink = fr->children ? fr->children->count : 0u;\n"
            "      sv->saved_held = tp_vm_held_mark(state);\n"
            "      sv->saved_content = state->content_end; }\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
        }
        tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      if (sig != TP_VM_MATCH_OK || state->position == sv->saved_pos) {\n");
        if (ctx->uses_slots)
            tp_parser_text(c,
                "          if (sig != TP_VM_MATCH_OK) tp_slot_save_restore_pop(state);\n"
                "          else tp_slot_save_commit_pop(state);\n");
        tp_parser_text(c,
            "          state->parser->builder.count = sv->saved_count;\n"
            "          state->position = sv->saved_pos;\n"
            "          if (fr->children) fr->children->count = sv->saved_sink;\n"
            "          tp_vm_held_reset(state, sv->saved_held);\n"
            "          state->content_end = sv->saved_content;\n");
        if (ctx->uses_recover)
            tp_parser_text(c, "          state->recover = (const tp_ir *)sv->saved_ptr;\n");
        tp_parser_text(c, "          sig = (sv->aux >= ");
        tp_parser_u32(c, ir->min);
        tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL;\n"
            "          tp_stackless_save_pop(&stack);\n"
            "          goto rp_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n      }\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "      tp_slot_save_commit_pop(state);\n");
        tp_parser_text(c, "      sv->aux++;\n");
        if (can_reject) {
            tp_parser_text(c, "      if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { ");
            if (ctx->uses_recover)
                tp_parser_text(c, "state->recover = (const tp_ir *)sv->saved_ptr; ");
            tp_parser_text(c, "sig = (sv->aux >= ");
            tp_parser_u32(c, ir->min);
            tp_parser_text(c, "u) ? TP_VM_MATCH_OK : TP_VM_FAIL; tp_stackless_save_pop(&stack); goto rp_done_");
            tp_parser_u32(c, my);
            tp_parser_text(c, "; }\n");
        }
        tp_parser_text(c, "    }\n    goto rp_loop_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n    rp_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n");
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        int can_reject = tp_parser_has_first_reject(child);
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        if (can_reject) {
            tp_parser_text(c, "    if (");
            tp_parser_emit_first_reject(ctx, child);
            tp_parser_text(c, ") { sig = TP_VM_MATCH_OK; goto op_done_");
            tp_parser_u32(c, my);
            tp_parser_text(c, "; }\n");
        }
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->saved_count = state->parser->builder.count;\n"
            "      sv->saved_pos = state->position;\n"
            "      sv->saved_sink = fr->children ? fr->children->count : 0u;\n"
            "      sv->saved_held = tp_vm_held_mark(state);\n"
            "      sv->saved_content = state->content_end;\n");
        if (ctx->uses_recover) {
            tp_parser_text(c,
                "      sv->saved_ptr = state->recover;\n"
                "      state->recover = 0;\n");
        }
        tp_parser_text(c, "    }\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "    if (!tp_slot_save_push(state)) goto rule_oom;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c,
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      if (sig != TP_VM_MATCH_OK) {\n");
        if (ctx->uses_slots)
            tp_parser_text(c, "          tp_slot_save_restore_pop(state);\n");
        tp_parser_text(c,
            "          state->parser->builder.count = sv->saved_count;\n"
            "          state->position = sv->saved_pos;\n"
            "          if (fr->children) fr->children->count = sv->saved_sink;\n"
            "          tp_vm_held_reset(state, sv->saved_held);\n"
            "          state->content_end = sv->saved_content;\n      }");
        if (ctx->uses_slots)
            tp_parser_text(c, " else { tp_slot_save_commit_pop(state); }");
        tp_parser_text(c, "\n");
        if (ctx->uses_recover)
            tp_parser_text(c, "      state->recover = (const tp_ir *)sv->saved_ptr;\n");
        tp_parser_text(c, "      tp_stackless_save_pop(&stack); }\n    sig = TP_VM_MATCH_OK;\n");
        if (can_reject) {
            tp_parser_text(c, "    op_done_");
            tp_parser_u32(c, my);
            tp_parser_text(c, ":;\n");
        }
        break;
    }

    case TP_OP_GOAL: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->aux = state->active_goal; }\n"
            "    state->active_goal = ");
        tp_parser_emit_symbol(c, ir->symbol);
        tp_parser_text(c, ";\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            ctx->at_rule_root = at_root;
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c,
            "    state->active_goal = tp_stackless_save_top(&stack)->aux;\n"
            "    tp_stackless_save_pop(&stack);\n");
        break;
    }

    case TP_OP_NO_EXTRAS: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->aux = (uint32_t)state->no_extras; }\n"
            "    state->no_extras = ");
        tp_parser_text(c, ir->min == 0 ? "1" : "0");
        tp_parser_text(c, ";\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c,
            "    state->no_extras = (int)tp_stackless_save_top(&stack)->aux;\n"
            "    tp_stackless_save_pop(&stack);\n");
        break;
    }

    case TP_OP_RECOVER: {
        uint32_t my = ctx->label++;
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->saved_count = state->parser->builder.count;\n"
            "      sv->saved_pos = state->position;\n"
            "      sv->saved_sink = fr->children ? fr->children->count : 0u;\n"
            "      sv->saved_held = tp_vm_held_mark(state);\n"
            "      sv->saved_content = state->content_end;\n"
            "      sv->saved_ptr = state->recover;\n"
            "      sv->saved_recover_fired = state->recover_fired;\n"
            "      sv->saved_recover_start = state->recover_start;\n"
            "      sv->aux = 0u; }\n"
            "    rc_try_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c,
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      if (sig != TP_VM_MATCH_OK && sv->aux == 0u) {\n"
            "          sv->aux = 1u;\n"
            "          state->parser->builder.count = sv->saved_count;\n"
            "          state->position = sv->saved_pos;\n"
            "          if (fr->children) fr->children->count = sv->saved_sink;\n"
            "          tp_vm_held_reset(state, sv->saved_held);\n"
            "          state->content_end = sv->saved_content;\n"
            "          state->recover = (const tp_ir *)(");
        tp_parser_text(c, site.node);
        tp_parser_text(c, ");\n"
            "          state->recover_fired = 0;\n"
            "          state->recover_start = sv->saved_pos;\n"
            "          goto rc_try_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n"
            "      }\n"
            "      state->recover = (const tp_ir *)sv->saved_ptr;\n"
            "      state->recover_fired = sv->saved_recover_fired;\n"
            "      state->recover_start = sv->saved_recover_start;\n"
            "      tp_stackless_save_pop(&stack); }\n");
        break;
    }

    case TP_OP_NOT: {
        uint32_t my = ctx->label++;
        char done_lbl[32];
        char child1buf[256];
        tp_parser_cursor t;
        t.bytes = done_lbl; t.length = 0;
        tp_parser_text(&t, "nr_done_"); tp_parser_u32(&t, my); done_lbl[t.length] = '\0';
        tp_parser_emit_not_guard(ctx, site, done_lbl);
        if (ir->child_count < 2 || ir->children[1] == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_child_expr(child1buf, site.node, 1);
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                child1buf, ir->children[1], site.field, site.alias
            });
        }
        tp_parser_text(c, "    "); tp_parser_text(c, done_lbl); tp_parser_text(c, ":;\n");
        break;
    }

    case TP_OP_DEFER: {
        const tp_ir *child = ir->child_count >= 1 ? ir->children[0] : 0;
        char childbuf[256];
        tp_parser_child_expr(childbuf, site.node, 0);
        tp_parser_text(c,
            "    { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "      if (sv == 0) goto rule_oom;\n"
            "      sv->saved_pos = state->position;\n"
            "      sv->saved_sink = fr->children ? fr->children->count : 0u; }\n");
        if (child == 0) {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        } else {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                childbuf, child, site.field, site.alias
            });
        }
        tp_parser_text(c,
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      uint32_t df_pos = sv->saved_pos;\n"
            "      uint32_t df_sink = sv->saved_sink;\n"
            "      tp_stackless_save_pop(&stack);\n");
        tp_parser_emit_defer_enqueue(ctx, (tp_parser_defer_site){
            ir->symbol, "df_pos", "df_sink"
        });
        tp_parser_text(c, "    }\n");
        break;
    }

    case TP_OP_PARSE_DEFERRED: {
        uint32_t my = ctx->label++;
        uint32_t goal_idx = ir->max;
        uint32_t tmpl = tp_parser_param_template_rule(ctx->grammar, ir->max);
        uint32_t target_sym = (ir->min != TP_NO_INDEX &&
                               ir->min < ctx->grammar->rule_count)
            ? ctx->grammar->rules[ir->min].symbol : TP_NO_SYMBOL;
        tp_parser_text(c,
            "    { tp_slot_frame *pd_slot = tp_slot_resolve(state, ");
        tp_parser_emit_symbol(c, ir->symbol);
        tp_parser_text(c, ");\n"
            "      if (pd_slot == 0 || pd_slot->count == 0u) {\n"
            "          sig = TP_VM_MATCH_OK; goto pd_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n      }\n"
            "      { tp_stackless_save *sv = tp_stackless_save_push(&stack);\n"
            "        if (sv == 0) goto rule_oom;\n"
            "        sv->saved_ptr = pd_slot;\n"
            "        sv->aux = 0u; } }\n"
            "    pd_loop_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n"
            "    { tp_stackless_save *sv = tp_stackless_save_top(&stack);\n"
            "      const tp_slot_frame *pd_slot = (const tp_slot_frame *)sv->saved_ptr;\n"
            "      if (sv->aux >= pd_slot->count) {\n"
            "          tp_stackless_save_pop(&stack);\n"
            "          sig = TP_VM_MATCH_OK; goto pd_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n      }\n");
        if (goal_idx != TP_NO_INDEX) {
            tp_parser_text(c,
                "      { tp_deferred_item pd_item = pd_slot->items[sv->aux];\n"
                "        const tp_ir *pd_pat = tp_param_instantiate(state->parser->arena,\n"
                "            state->grammar, ");
            tp_parser_u32(c, tmpl);
            tp_parser_text(c, "u, pd_item.text, pd_item.text_len);\n"
                "        if (pd_pat == 0) goto rule_oom;\n"
                "        if (!tp_param_stack_push(state->parser->arena,\n"
                "            &state->parser->param_stacks[");
            tp_parser_u32(c, goal_idx);
            tp_parser_text(c, "u], pd_pat)) goto rule_oom; }\n");
        }
        tp_parser_text(c, "    }\n");
        if (target_sym != TP_NO_SYMBOL) {
            tp_parser_emit_rule_call(ctx, (tp_parser_call_site){
                target_sym, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
        } else {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        }
        if (goal_idx != TP_NO_INDEX) {
            tp_parser_text(c, "    tp_param_stack_pop(&state->parser->param_stacks[");
            tp_parser_u32(c, goal_idx);
            tp_parser_text(c, "u]);\n");
        }
        tp_parser_text(c,
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    tp_stackless_save_top(&stack)->aux++;\n"
            "    goto pd_loop_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ";\n    pd_done_");
        tp_parser_u32(c, my);
        tp_parser_text(c, ":;\n");
        break;
    }

    default:
        tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        break;
    }
}

/* ====================================================================== */
/* Walk the IR collecting which rules and tokens are reachable, so only the   */
/* parse_/scan_ functions actually used are emitted (and forward-declared).   */
/* ====================================================================== */

/* ** A small set of reachable rule / token symbols. Sized once from the grammar's
** rule+token count (an upper bound on distinct reachable symbols). */
typedef struct tp_parser_reach {
    uint32_t *rule_symbols;   uint32_t rule_count;
    uint32_t *token_symbols;  uint32_t token_count;
    const tinyparse_grammar *grammar;
} tp_parser_reach;

/* ** Whether `symbol' is already in the `set' array of `count' ids. */
static int tp_parser_reach_has(const uint32_t *set, uint32_t count, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < count; i++)
        if (set[i] == symbol)
            return 1;
    return 0;
}

static void tp_parser_reach_ir(tp_parser_reach *reach, const tp_ir *ir);

/* ** Mark a rule reachable (recording its symbol and walking its body once) so a
** parse_<rule> function is emitted for it. Recursion is bounded by the rule set
** (each rule is walked at most once). */
static void tp_parser_reach_rule(tp_parser_reach *reach, uint32_t symbol)
{
    uint32_t i;
    if (tp_parser_reach_has(reach->rule_symbols, reach->rule_count, symbol))
        return;
    reach->rule_symbols[reach->rule_count++] = symbol;
    for (i = 0; i < reach->grammar->rule_count; i++)
        if (reach->grammar->rules[i].symbol == symbol) {
            tp_parser_reach_ir(reach, reach->grammar->rules[i].body);
            return;
        }
}

/* ** Mark a token reachable (recording its symbol) so a scan_<token> function is
** emitted for it, along with any static lex_goal redirect targets. */
static void tp_parser_reach_token(tp_parser_reach *reach, uint32_t symbol)
{
    uint32_t i;
    if (tp_parser_reach_has(reach->token_symbols, reach->token_count, symbol))
        return;
    reach->token_symbols[reach->token_count++] = symbol;
    for (i = 0; i < reach->grammar->lex_goal_count; i++) {
        if (reach->grammar->lex_goals[i].trigger_symbol == symbol &&
            !reach->grammar->lex_goals[i].is_parametrized &&
            tp_parser_is_token(reach->grammar, reach->grammar->lex_goals[i].target_symbol))
            tp_parser_reach_token(reach, reach->grammar->lex_goals[i].target_symbol);
    }
}

/* ** Walk an IR node, marking every rule/token a REF reaches and descending into
** combinator children, so the reachable-symbol sets are complete. */
static void tp_parser_reach_ir(tp_parser_reach *reach, const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_REF) {
        if (tp_parser_is_rule(reach->grammar, ir->symbol))
            tp_parser_reach_rule(reach, ir->symbol);
        else if (tp_parser_is_token(reach->grammar, ir->symbol))
            tp_parser_reach_token(reach, ir->symbol);
    } else if (ir->op == TP_OP_PARSE_DEFERRED) {
        /* The drained rule is referenced by index (ir->min), not as a TP_OP_REF, so
        ** mark it (and its body's references) reachable explicitly -- otherwise its
        ** parse_<rule> function is never emitted and the generated drain fails to link
        ** (lex-goal-implementation, generated PARSE_DEFERRED). */
        if (ir->min != TP_NO_INDEX && ir->min < reach->grammar->rule_count)
            tp_parser_reach_rule(reach, reach->grammar->rules[ir->min].symbol);
    }
    for (i = 0; i < ir->child_count; i++)
        tp_parser_reach_ir(reach, ir->children[i]);
}

/* ** The C-expression for a rule's body root IR node, at runtime:
** `state->grammar->rules[<i>].body', where <i> is the rule's index in the grammar's
** rule table (which round-trips in order through pack.c). */
static void tp_parser_rule_body_expr(char *buffer, uint32_t rule_index)
{
    tp_parser_cursor tmp;
    tmp.bytes = buffer; tmp.length = 0;
    tp_parser_text(&tmp, "state->grammar->rules[");
    tp_parser_u32(&tmp, rule_index);
    tp_parser_text(&tmp, "].body");
    buffer[tmp.length] = '\0';
}

/* ** The C-expression for a token's pattern root IR node, at runtime:
** `state->grammar->tokens[<i>].pattern'. */
static void tp_parser_token_pattern_expr(char *buffer, uint32_t token_index)
{
    tp_parser_cursor tmp;
    tmp.bytes = buffer; tmp.length = 0;
    tp_parser_text(&tmp, "state->grammar->tokens[");
    tp_parser_u32(&tmp, token_index);
    tp_parser_text(&tmp, "].pattern");
    buffer[tmp.length] = '\0';
}

/* ** Find a rule's index in the grammar table (TP_NO_INDEX if absent). */
static uint32_t tp_parser_rule_index(const tinyparse_grammar *grammar,
                                     uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->rule_count; i++)
        if (grammar->rules[i].symbol == symbol)
            return i;
    return TP_NO_INDEX;
}

/* ** Find a token's index in the grammar table (TP_NO_INDEX if absent). */
static uint32_t tp_parser_token_index(const tinyparse_grammar *grammar,
                                      uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->token_count; i++)
        if (grammar->tokens[i].symbol == symbol)
            return i;
    return TP_NO_INDEX;
}

/* ====================================================================== */
/* The per-token baked lexer (W17-2): reproduce tp_match_ir for a token's      */
/* pattern as straight-line / looped C, so the generic token VM (tp_token_run, */
/* the ~30% profile slice) is replaced by the code a hand lexer is. A baked     */
/* matcher is a PURE function (input,length,start -> matched + end); the        */
/* extras/goal/leaf logic stays the shared tp_vm_terminal_baked. The baked      */
/* subset is the common token shapes (literal keywords/punctuation, byte        */
/* classes, class repeats, seq/choice/optional/repeat over those); a pattern    */
/* using a host class binding, a `not' lookahead, or a not-keyword falls back   */
/* to the generic matcher, so byte-identity is total.                          */
/* ====================================================================== */

/* ** Whether a token pattern is bakeable to straight-line C: the shapes whose
** tp_match_ir semantics are reproduced exactly below. CLASS_NAME (host binding),
** NOT/NOT_KEYWORD (lookahead / reserved-word), REF and the rule-only ops are NOT
** baked -- the token keeps the generic matcher, which is always correct. */
static int tp_parser_can_bake(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    switch (ir->op) {
    case TP_OP_LITERAL:
    case TP_OP_CLASS:
    case TP_OP_ANY:
        return 1;
    case TP_OP_SEQ:
    case TP_OP_CHOICE:
        for (i = 0; i < ir->child_count; i++)
            if (!tp_parser_can_bake(ir->children[i]))
                return 0;
        return ir->child_count > 0;
    case TP_OP_REPEAT:
    case TP_OP_OPTIONAL:
        return ir->child_count >= 1 && tp_parser_can_bake(ir->children[0]);
    case TP_OP_NOT_KEYWORD:
        /* Match the inner pattern (child[0]); reject if the matched slice equals a
        ** reserved word (children[1..], all literals). The inner pattern must be
        ** bakeable; the reserved words are compared by bytes -- fully deterministic. */
        if (ir->child_count < 1 || !tp_parser_can_bake(ir->children[0]))
            return 0;
        for (i = 1; i < ir->child_count; i++)
            if (ir->children[i]->op != TP_OP_LITERAL)
                return 0;
        return 1;
    case TP_OP_NOT:
        /* (not GUARD BODY...): the GUARD (child[0]) and each BODY element
        ** (children[1..]) must be bakeable. The common (not GUARD any) -- a comment /
        ** string body byte -- bakes; this unlocks comments, strings and slash. */
        for (i = 0; i < ir->child_count; i++)
            if (!tp_parser_can_bake(ir->children[i]))
                return 0;
        return 1;
    default:
        return 0;
    }
}

/* ** Emit a `static const uint8_t <name>[256]' membership table from its pre-computed
** 256-byte lookup table. The table is `static const' (the no-statics gate forbids
** only MUTABLE statics). */
static void tp_parser_emit_class_table(tp_parser_cursor *c, const char *prefix,
                                       uint32_t id, const uint8_t *table)
{
    uint32_t b;
    tp_parser_text(c, "static const uint8_t ");
    tp_parser_name(c, prefix, "tp_parser_class", "class");
    tp_parser_byte(c, '_');
    tp_parser_u32(c, id);
    tp_parser_text(c, "[256] = {");
    for (b = 0; b < 256; b++) {
        if (b % 32u == 0u)
            tp_parser_text(c, "\n    ");
        tp_parser_byte(c, table[b] ? '1' : '0');
        tp_parser_byte(c, ',');
    }
    tp_parser_text(c, "\n};\n");
}

/* ** Emit a deduplicated 32-byte FIRST-set bitmask used by inline TP_OP_CHOICE
** guards (replacing runtime tp_choice_first_admits_fast pointer chasing). */
static void tp_parser_emit_choice_mask_table(tp_parser_cursor *c, const char *prefix,
                                             uint32_t id, const uint8_t *bits)
{
    uint32_t b;
    tp_parser_text(c, "static const uint8_t ");
    tp_parser_name(c, prefix, "tp_parser_choice_mask", "choice_mask");
    tp_parser_byte(c, '_');
    tp_parser_u32(c, id);
    tp_parser_text(c, "[32] = {");
    for (b = 0; b < 32; b++) {
        if (b % 16u == 0u)
            tp_parser_text(c, "\n    ");
        tp_parser_u32(c, (uint32_t)bits[b]);
        tp_parser_text(c, "u,");
    }
    tp_parser_text(c, "\n};\n");
}

/* ** Emit a deduplicated 256-entry O(1) choice dispatch bitmask table. */
static void tp_parser_emit_choice_table(tp_parser_cursor *c,
                                        tp_parser_table_emit spec)
{
    uint32_t b;
    const char *type_name = spec.table->width == 1u ? "uint8_t" :
                            spec.table->width == 2u ? "uint16_t" :
                            spec.table->width == 4u ? "uint32_t" : "uint64_t";
    uint32_t per_line = spec.table->width <= 2u ? 16u : 8u;
    tp_parser_text(c, "static const ");
    tp_parser_text(c, type_name);
    tp_parser_byte(c, ' ');
    tp_parser_name(c, spec.prefix, "tp_parser_chtab", "chtab");
    tp_parser_byte(c, '_');
    tp_parser_u32(c, spec.id);
    tp_parser_text(c, "[256] = {");
    for (b = 0; b < 256u; b++) {
        if (b % per_line == 0u)
            tp_parser_text(c, "\n    ");
        if (spec.table->width <= 4u) {
            tp_parser_u32(c, (uint32_t)spec.table->entries[b]);
            tp_parser_text(c, "u,");
        } else {
            tp_parser_u64_hex(c, spec.table->entries[b]);
            tp_parser_byte(c, ',');
        }
    }
    tp_parser_text(c, "\n};\n");
}

/* ** The label context threaded through the matcher emitter, plus the emitter
** context for looking up deduplicated class tables. */
typedef struct tp_parser_lex {
    tp_parser_emit   *ctx;
    tp_parser_cursor *cursor;
    const char       *prefix;
    uint32_t          label;
} tp_parser_lex;

/* ** Emit a short C-identifier label `<stem><my>' (optionally `<stem><my>_<k>') into
** `buffer'. */
static void tp_parser_label(char *buffer, const char *stem, uint32_t my,
                            int two, uint32_t k)
{
    tp_parser_cursor t;
    t.bytes = buffer; t.length = 0;
    tp_parser_text(&t, stem);
    tp_parser_u32(&t, my);
    if (two) { tp_parser_byte(&t, '_'); tp_parser_u32(&t, k); }
    buffer[t.length] = '\0';
}

/* ** Emit the matcher body for one token-pattern node: C that, starting from the
** cursor variable `cur', advances it on a match or `goto <fail>' on a mismatch,
** reproducing tp_match_ir op-for-op (possessive, greedy, left-to-right). The class-
** table id counter is advanced in the SAME pre-order tp_parser_emit_class_tables used,
** so the [256] table names line up. */
static void tp_parser_emit_match(tp_parser_lex *lex, const tp_ir *ir,
                                 const char *cur, const char *fail)
{
    tp_parser_cursor *c = lex->cursor;
    switch (ir->op) {

    case TP_OP_LITERAL: {
        uint32_t i;
        if (ir->text.length == 0)
            break;
        tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
        tp_parser_text(c, " + "); tp_parser_u32(c, ir->text.length);
        tp_parser_text(c, "u > length) goto "); tp_parser_text(c, fail);
        tp_parser_text(c, ";\n");
        for (i = 0; i < ir->text.length; i++) {
            tp_parser_text(c, "    if (input["); tp_parser_text(c, cur);
            if (i > 0) { tp_parser_text(c, " + "); tp_parser_u32(c, i); tp_parser_text(c, "u"); }
            tp_parser_text(c, "] != "); tp_parser_u32(c, (uint32_t)ir->text.pointer[i]);
            tp_parser_text(c, "u) goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    "); tp_parser_text(c, cur);
        tp_parser_text(c, " += "); tp_parser_u32(c, ir->text.length);
        tp_parser_text(c, "u;\n");
        break;
    }

    case TP_OP_ANY:
        tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
        tp_parser_text(c, " >= length) goto "); tp_parser_text(c, fail);
        tp_parser_text(c, ";\n    "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
        break;

    case TP_OP_CLASS: {
        uint32_t id = tp_parser_intern_class(lex->ctx, &ir->cls);
        tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
        tp_parser_text(c, " >= length || !");
        tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
        tp_parser_byte(c, '_'); tp_parser_u32(c, id);
        tp_parser_text(c, "[input["); tp_parser_text(c, cur);
        tp_parser_text(c, "]]) goto "); tp_parser_text(c, fail);
        tp_parser_text(c, ";\n    "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
        break;
    }

    case TP_OP_SEQ: {
        uint32_t i;
        for (i = 0; i < ir->child_count; i++)
            tp_parser_emit_match(lex, ir->children[i], cur, fail);
        break;
    }

    case TP_OP_OPTIONAL: {
        uint32_t my = lex->label++;
        char save[40], ok[40], flbl[40];
        tp_parser_label(save, "opt_save_", my, 0, 0);
        tp_parser_label(ok,   "opt_ok_",   my, 0, 0);
        tp_parser_label(flbl, "opt_fail_", my, 0, 0);
        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, save);
        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
        tp_parser_emit_match(lex, ir->children[0], cur, flbl);
        tp_parser_text(c, "    goto "); tp_parser_text(c, ok); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    "); tp_parser_text(c, flbl); tp_parser_text(c, ": ");
        tp_parser_text(c, cur); tp_parser_text(c, " = "); tp_parser_text(c, save);
        tp_parser_text(c, ";\n    "); tp_parser_text(c, ok); tp_parser_text(c, ": ; }\n");
        break;
    }

    case TP_OP_REPEAT: {
        uint32_t my = lex->label++;
        const tp_ir *child = tp_parser_unwrap_single_seq(ir->children[0]);
        if (ir->max == 0 && child != 0 && child->op == TP_OP_CLASS) {
            uint32_t id = tp_parser_intern_class(lex->ctx, &child->cls);
            if (ir->min != 0) {
                char start_var[40];
                tp_parser_label(start_var, "rep_s_", my, 0, 0);
                tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, start_var);
                tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
                tp_parser_text(c, "    while ("); tp_parser_text(c, cur);
                tp_parser_text(c, " < length && ");
                tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_'); tp_parser_u32(c, id);
                tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                tp_parser_text(c, "]]) "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
                tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
                tp_parser_text(c, " - "); tp_parser_text(c, start_var);
                tp_parser_text(c, " < "); tp_parser_u32(c, ir->min);
                tp_parser_text(c, "u) goto "); tp_parser_text(c, fail); tp_parser_text(c, "; }\n");
            } else {
                tp_parser_text(c, "    while ("); tp_parser_text(c, cur);
                tp_parser_text(c, " < length && ");
                tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_'); tp_parser_u32(c, id);
                tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                tp_parser_text(c, "]]) "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
            }
            break;
        }
        if (ir->max == 0 && child != 0 && child->op == TP_OP_CHOICE) {
            tp_parser_lex_choice split;
            tp_parser_split_lex_choice(child, &split);
            if (split.lead_count > 0u) {
                uint32_t fast_id = tp_parser_intern_byte_table(lex->ctx, split.fast_bytes);
                if (split.lead_count == child->child_count) {
                    if (ir->min != 0) {
                        char start_var[40];
                        tp_parser_label(start_var, "rep_s_", my, 0, 0);
                        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, start_var);
                        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
                        tp_parser_text(c, "    while ("); tp_parser_text(c, cur);
                        tp_parser_text(c, " < length && ");
                        tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                        tp_parser_byte(c, '_'); tp_parser_u32(c, fast_id);
                        tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                        tp_parser_text(c, "]]) "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
                        tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
                        tp_parser_text(c, " - "); tp_parser_text(c, start_var);
                        tp_parser_text(c, " < "); tp_parser_u32(c, ir->min);
                        tp_parser_text(c, "u) goto "); tp_parser_text(c, fail); tp_parser_text(c, "; }\n");
                    } else {
                        tp_parser_text(c, "    while ("); tp_parser_text(c, cur);
                        tp_parser_text(c, " < length && ");
                        tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                        tp_parser_byte(c, '_'); tp_parser_u32(c, fast_id);
                        tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                        tp_parser_text(c, "]]) "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
                    }
                    break;
                }
                {
                    uint32_t rest_id = split.rest_closed
                        ? tp_parser_intern_byte_table(lex->ctx, split.rest_bytes) : 0u;
                    uint32_t k;
                    char reps[40], runs[40], save[40], hit[40];
                    tp_parser_label(reps, "rep_n_",    my, 0, 0);
                    tp_parser_label(runs, "rep_r_",    my, 0, 0);
                    tp_parser_label(save, "rep_save_", my, 0, 0);
                    tp_parser_label(hit,  "rep_hit_",  my, 0, 0);
                    tp_parser_text(c, "    {\n");
                    if (ir->min != 0) {
                        tp_parser_text(c, "    uint32_t "); tp_parser_text(c, reps);
                        tp_parser_text(c, " = 0, "); tp_parser_text(c, runs); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "    uint32_t "); tp_parser_text(c, save); tp_parser_text(c, ";\n");
                    tp_parser_text(c, "    for (;;) {\n");
                    if (ir->min != 0) {
                        tp_parser_text(c, "        "); tp_parser_text(c, runs);
                        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "        while ("); tp_parser_text(c, cur);
                    tp_parser_text(c, " < length && ");
                    tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                    tp_parser_byte(c, '_'); tp_parser_u32(c, fast_id);
                    tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                    tp_parser_text(c, "]]) "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
                    if (ir->min != 0) {
                        tp_parser_text(c, "        "); tp_parser_text(c, reps);
                        tp_parser_text(c, " += "); tp_parser_text(c, cur);
                        tp_parser_text(c, " - "); tp_parser_text(c, runs); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "        if ("); tp_parser_text(c, cur);
                    tp_parser_text(c, " >= length");
                    if (split.rest_closed) {
                        tp_parser_text(c, " || !");
                        tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                        tp_parser_byte(c, '_'); tp_parser_u32(c, rest_id);
                        tp_parser_text(c, "[input["); tp_parser_text(c, cur); tp_parser_text(c, "]]");
                    }
                    tp_parser_text(c, ") break;\n");
                    tp_parser_text(c, "        "); tp_parser_text(c, save);
                    tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
                    for (k = split.lead_count; k < child->child_count; k++) {
                        char flbl[48];
                        tp_parser_label(flbl, "rep_alt_", my, 1, k);
                        tp_parser_emit_match(lex, child->children[k], cur, flbl);
                        tp_parser_text(c, "        goto "); tp_parser_text(c, hit); tp_parser_text(c, ";\n");
                        tp_parser_text(c, "        "); tp_parser_text(c, flbl); tp_parser_text(c, ": ");
                        tp_parser_text(c, cur); tp_parser_text(c, " = "); tp_parser_text(c, save);
                        tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "        break;\n        ");
                    tp_parser_text(c, hit); tp_parser_text(c, ": if (");
                    tp_parser_text(c, cur); tp_parser_text(c, " == "); tp_parser_text(c, save);
                    tp_parser_text(c, ") break;\n");
                    if (ir->min != 0) {
                        tp_parser_text(c, "        "); tp_parser_text(c, reps); tp_parser_text(c, "++;\n");
                    }
                    tp_parser_text(c, "    }\n");
                    if (ir->min != 0) {
                        tp_parser_text(c, "    if ("); tp_parser_text(c, reps);
                        tp_parser_text(c, " < "); tp_parser_u32(c, ir->min);
                        tp_parser_text(c, "u) goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
                    }
                    tp_parser_text(c, "    }\n");
                    break;
                }
            }
        }
        {
        char reps[40], save[40], flbl[40], done[40];
        tp_parser_label(reps, "rep_n_",    my, 0, 0);
        tp_parser_label(save, "rep_save_", my, 0, 0);
        tp_parser_label(flbl, "rep_fail_", my, 0, 0);
        tp_parser_label(done, "rep_done_", my, 0, 0);
        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, reps);
        tp_parser_text(c, " = 0, "); tp_parser_text(c, save); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    for (;;) {\n");
        if (ir->max != 0) {
            tp_parser_text(c, "        if ("); tp_parser_text(c, reps);
            tp_parser_text(c, " >= "); tp_parser_u32(c, ir->max);
            tp_parser_text(c, "u) goto "); tp_parser_text(c, done); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "        "); tp_parser_text(c, save);
        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
        tp_parser_emit_match(lex, ir->children[0], cur, flbl);
        tp_parser_text(c, "        if ("); tp_parser_text(c, cur);
        tp_parser_text(c, " == "); tp_parser_text(c, save);
        tp_parser_text(c, ") goto "); tp_parser_text(c, done); tp_parser_text(c, ";\n");
        tp_parser_text(c, "        "); tp_parser_text(c, reps); tp_parser_text(c, "++;\n");
        tp_parser_text(c, "        continue;\n");
        tp_parser_text(c, "    "); tp_parser_text(c, flbl); tp_parser_text(c, ": ");
        tp_parser_text(c, cur); tp_parser_text(c, " = "); tp_parser_text(c, save);
        tp_parser_text(c, "; goto "); tp_parser_text(c, done); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    }\n");
        tp_parser_text(c, "    "); tp_parser_text(c, done); tp_parser_text(c, ": ;\n");
        if (ir->min != 0) {
            tp_parser_text(c, "    if ("); tp_parser_text(c, reps);
            tp_parser_text(c, " < "); tp_parser_u32(c, ir->min);
            tp_parser_text(c, "u) goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    }\n");
        }
        break;
    }

    case TP_OP_CHOICE: {
        uint32_t my = lex->label++;
        uint32_t k;
        tp_parser_lex_choice split;
        tp_parser_split_lex_choice(ir, &split);
        if (split.lead_count > 0u) {
            uint32_t fast_id = tp_parser_intern_byte_table(lex->ctx, split.fast_bytes);
            if (split.lead_count == ir->child_count) {
                tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
                tp_parser_text(c, " >= length || !");
                tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_'); tp_parser_u32(c, fast_id);
                tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                tp_parser_text(c, "]]) goto "); tp_parser_text(c, fail);
                tp_parser_text(c, ";\n    "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
                break;
            }
            {
                uint32_t rest_id = split.rest_closed
                    ? tp_parser_intern_byte_table(lex->ctx, split.rest_bytes) : 0u;
                char save[40], ok[40];
                tp_parser_label(save, "ch_save_", my, 0, 0);
                tp_parser_label(ok,   "ch_ok_",   my, 0, 0);
                tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
                tp_parser_text(c, " < length && ");
                tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_'); tp_parser_u32(c, fast_id);
                tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                tp_parser_text(c, "]]) { "); tp_parser_text(c, cur);
                tp_parser_text(c, "++; } else {\n");
                if (split.rest_closed) {
                    tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
                    tp_parser_text(c, " >= length || !");
                    tp_parser_name(c, lex->prefix, "tp_parser_class", "class");
                    tp_parser_byte(c, '_'); tp_parser_u32(c, rest_id);
                    tp_parser_text(c, "[input["); tp_parser_text(c, cur);
                    tp_parser_text(c, "]]) goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
                }
                tp_parser_text(c, "    uint32_t "); tp_parser_text(c, save);
                tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
                for (k = split.lead_count; k < ir->child_count; k++) {
                    char flbl[48];
                    tp_parser_label(flbl, "ch_alt_", my, 1, k);
                    tp_parser_emit_match(lex, ir->children[k], cur, flbl);
                    tp_parser_text(c, "    goto "); tp_parser_text(c, ok); tp_parser_text(c, ";\n");
                    tp_parser_text(c, "    "); tp_parser_text(c, flbl); tp_parser_text(c, ": ");
                    tp_parser_text(c, cur); tp_parser_text(c, " = "); tp_parser_text(c, save);
                    tp_parser_text(c, ";\n");
                }
                tp_parser_text(c, "    goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
                tp_parser_text(c, "    "); tp_parser_text(c, ok); tp_parser_text(c, ": ; }\n");
                break;
            }
        }
        {
        char save[40], ok[40];
        tp_parser_label(save, "ch_save_", my, 0, 0);
        tp_parser_label(ok,   "ch_ok_",   my, 0, 0);
        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, save);
        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
        for (k = 0; k < ir->child_count; k++) {
            char flbl[48];
            tp_parser_label(flbl, "ch_alt_", my, 1, k);
            tp_parser_emit_match(lex, ir->children[k], cur, flbl);
            tp_parser_text(c, "    goto "); tp_parser_text(c, ok); tp_parser_text(c, ";\n");
            tp_parser_text(c, "    "); tp_parser_text(c, flbl); tp_parser_text(c, ": ");
            tp_parser_text(c, cur); tp_parser_text(c, " = "); tp_parser_text(c, save);
            tp_parser_text(c, ";\n");
        }
        tp_parser_text(c, "    goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
        tp_parser_text(c, "    "); tp_parser_text(c, ok); tp_parser_text(c, ": ; }\n");
        }
        break;
    }

    case TP_OP_NOT_KEYWORD: {
        /* Match the inner pattern (child[0]) advancing the cursor, then fail if the
        ** matched slice [kw_start,pos) equals one of the reserved-word literals
        ** (children[1..]) exactly -- dispatched by slice length via switch. */
        uint32_t my = lex->label++;
        uint32_t k, k2;
        char start[40];
        tp_parser_label(start, "nk_start_", my, 0, 0);
        tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, start);
        tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
        tp_parser_emit_match(lex, ir->children[0], cur, fail);
        if (ir->child_count > 1u) {
            tp_parser_text(c, "    switch ("); tp_parser_text(c, cur);
            tp_parser_text(c, " - "); tp_parser_text(c, start); tp_parser_text(c, ") {\n");
            for (k = 1u; k < ir->child_count; k++) {
                uint32_t wlen = ir->children[k]->text.length;
                int seen = 0;
                for (k2 = 1u; k2 < k; k2++)
                    if (ir->children[k2]->text.length == wlen) { seen = 1; break; }
                if (seen)
                    continue;
                tp_parser_text(c, "    case "); tp_parser_u32(c, wlen); tp_parser_text(c, "u:\n");
                for (k2 = k; k2 < ir->child_count; k2++) {
                    const tp_ir *w = ir->children[k2];
                    uint32_t j;
                    if (w->text.length != wlen)
                        continue;
                    if (wlen == 0u) {
                        tp_parser_text(c, "        goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
                    } else {
                        tp_parser_text(c, "        if (");
                        for (j = 0; j < wlen; j++) {
                            if (j > 0) tp_parser_text(c, " && ");
                            tp_parser_text(c, "input["); tp_parser_text(c, start);
                            if (j > 0) { tp_parser_text(c, " + "); tp_parser_u32(c, j); tp_parser_text(c, "u"); }
                            tp_parser_text(c, "] == "); tp_parser_u32(c, (uint32_t)w->text.pointer[j]);
                            tp_parser_text(c, "u");
                        }
                        tp_parser_text(c, ") goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
                    }
                }
                tp_parser_text(c, "        break;\n");
            }
            tp_parser_text(c, "    default: break;\n    }\n");
        }
        tp_parser_text(c, "    }\n");
        break;
    }

    case TP_OP_NOT: {
        /* (not GUARD BODY...): fail if GUARD (child[0]) matches at the cursor; else
        ** match BODY (children[1..]) in sequence, or consume one byte when there is no
        ** body -- exactly like tp_match_ir's TP_OP_NOT. The GUARD is run on a scratch
        ** cursor with a local "guard failed" label: reaching its end means it matched,
        ** so the not fails; jumping to gfail means it did not, so we proceed. The class
        ** tables are still walked GUARD-first then BODY, matching emit_class_tables. */
        uint32_t my = lex->label++;
        uint32_t k;
        char guard[40], gfail[40];
        tp_parser_label(guard, "nt_g_",     my, 0, 0);
        tp_parser_label(gfail, "nt_gfail_", my, 0, 0);
        if (ir->child_count >= 1) {
            tp_parser_text(c, "    { uint32_t "); tp_parser_text(c, guard);
            tp_parser_text(c, " = "); tp_parser_text(c, cur); tp_parser_text(c, ";\n");
            tp_parser_emit_match(lex, ir->children[0], guard, gfail);
            /* GUARD matched -> the not fails. */
            tp_parser_text(c, "    goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
            tp_parser_text(c, "    "); tp_parser_text(c, gfail); tp_parser_text(c, ": ; }\n");
        }
        if (ir->child_count >= 2) {
            for (k = 1; k < ir->child_count; k++)
                tp_parser_emit_match(lex, ir->children[k], cur, fail);
        } else {
            /* (not X) with no body: consume a single byte not starting X. */
            tp_parser_text(c, "    if ("); tp_parser_text(c, cur);
            tp_parser_text(c, " >= length) goto "); tp_parser_text(c, fail);
            tp_parser_text(c, ";\n    "); tp_parser_text(c, cur); tp_parser_text(c, "++;\n");
        }
        break;
    }

    default:
        tp_parser_text(c, "    goto "); tp_parser_text(c, fail); tp_parser_text(c, ";\n");
        break;
    }
}

/* ** Emit one token's baked pure matcher (engine,input,length,start -> matched + end)
** reproducing tp_match_ir for the token's pattern, used by scan_<token> through
** tp_vm_terminal_baked. Only emitted for a bakeable pattern. */
static void tp_parser_emit_token_matcher(tp_parser_emit *ctx, uint32_t symbol)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t token_index = tp_parser_token_index(grammar, symbol);
    const tp_ir *pat;
    tp_parser_lex lex;
    if (token_index == TP_NO_INDEX)
        return;
    pat = grammar->tokens[token_index].pattern;
    if (!tp_parser_can_bake(pat))
        return;

    lex.ctx = ctx; lex.cursor = c; lex.prefix = ctx->prefix; lex.label = 0;

    tp_parser_text(c, "/* baked matcher for token `");
    {
        tinyparse_string name = tp_intern_name(&grammar->interner, symbol);
        tp_parser_slice(c, name);
    }
    tp_parser_text(c, "' (pure: input,start -> end). */\n");
    tp_parser_text(c, "static int ");
    tp_parser_token_fn(c, ctx->prefix, grammar, symbol);
    tp_parser_text(c,
        "_match(const tinyparse_engine *engine, const uint8_t *input,\n"
        "       uint32_t length, uint32_t start, uint32_t *out_end)\n"
        "{\n"
        "    uint32_t pos = start;\n"
        "    (void)engine;\n");
    tp_parser_emit_match(&lex, pat, "pos", "no_match");
    tp_parser_text(c,
        "    *out_end = pos;\n"
        "    return 1;\n"
        "no_match:\n"
        "    return 0;\n"
        "}\n\n");
}

/* ** Emit one token's scan function: consume leading extras, apply the lexical-goal
** redirect, match the token at the cursor and emit a leaf. A bakeable token routes
** through tp_vm_terminal_baked + its baked pure matcher (the per-token straight-line
** lexer, no token VM); any other token keeps the generic tp_vm_do_match_pattern. Both
** are byte-identical to the VM's terminal match. */
static void tp_parser_emit_token_fn(tp_parser_emit *ctx, uint32_t symbol)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t token_index = tp_parser_token_index(grammar, symbol);
    char patexpr[64];
    int baked;

    if (token_index == TP_NO_INDEX)
        return;
    baked = tp_parser_can_bake(grammar->tokens[token_index].pattern);

    /* The baked pure matcher comes first (scan_ references it). */
    if (baked)
        tp_parser_emit_token_matcher(ctx, symbol);

    tp_parser_text(c, "/* scan the token `");
    {
        tinyparse_string name = tp_intern_name(&grammar->interner, symbol);
        tp_parser_slice(c, name);
    }
    tp_parser_text(c, "' at the cursor and emit its leaf. */\n");
    tp_parser_text(c, "static int ");
    tp_parser_token_fn(c, ctx->prefix, grammar, symbol);
    tp_parser_token_pattern_expr(patexpr, token_index);
    if (baked) {
        uint32_t g;
        int has_trigger = tp_parser_has_goal_trigger(grammar, symbol);
        int has_unbaked = 0;
        tp_parser_text(c,
            "(tp_vm_state *state, tp_vm_sink *sink, uint32_t field, uint32_t alias)\n"
            "{\n"
            "    uint32_t end;\n");
        if (has_trigger) {
            tp_parser_text(c, "    if (state->active_goal != TP_NO_SYMBOL) {\n");
            for (g = 0; g < grammar->lex_goal_count; g++) {
                const tp_lex_goal *lg = &grammar->lex_goals[g];
                uint32_t target_index;
                uint32_t prev;
                int shadowed = 0;
                if (lg->trigger_symbol != symbol)
                    continue;
                for (prev = 0; prev < g; prev++) {
                    if (grammar->lex_goals[prev].goal_symbol == lg->goal_symbol &&
                        grammar->lex_goals[prev].trigger_symbol == symbol) {
                        shadowed = 1;
                        break;
                    }
                }
                if (shadowed)
                    continue;
                target_index = tp_parser_token_index(grammar, lg->target_symbol);
                if (!tp_parser_can_bake_goal_redirect(grammar, g) ||
                    target_index == TP_NO_INDEX ||
                    !tp_parser_can_bake(grammar->tokens[target_index].pattern)) {
                    has_unbaked = 1;
                    continue;
                }
                tp_parser_text(c, "        if (state->active_goal == ");
                tp_parser_emit_symbol(c, lg->goal_symbol);
                tp_parser_text(c, ") {\n"
                    "            if (!");
                tp_parser_emit_extras_call(ctx, "sink");
                tp_parser_text(c, ") return TP_VM_OOM;\n"
                    "            if (!");
                tp_parser_token_fn(c, ctx->prefix, grammar, lg->target_symbol);
                tp_parser_text(c, "_match(state->parser->engine, state->input, state->length, state->position, &end)) {\n"
                    "                tp_vm_note_failure(state, ");
                tp_parser_emit_symbol(c, lg->target_symbol);
                tp_parser_text(c, ");\n"
                    "                return TP_VM_FAIL;\n"
                    "            }\n"
                    "            return tp_stackless_emit_leaf(state, &(tp_leaf_spec){ sink, ");
                tp_parser_emit_symbol(c, lg->target_symbol);
                tp_parser_text(c, ", field, alias, end });\n"
                    "        }\n");
            }
            if (has_unbaked) {
                tp_parser_text(c, "        return tp_vm_terminal_baked(state, 0, ");
                tp_parser_emit_symbol(c, symbol);
                tp_parser_text(c, ", sink, field, alias, ");
                tp_parser_token_fn(c, ctx->prefix, grammar, symbol);
                tp_parser_text(c, "_match);\n");
            }
            tp_parser_text(c, "    }\n");
        }
        tp_parser_text(c, "    if (!");
        tp_parser_emit_extras_call(ctx, "sink");
        tp_parser_text(c, ") return TP_VM_OOM;\n    if (!");
        tp_parser_token_fn(c, ctx->prefix, grammar, symbol);
        tp_parser_text(c,
            "_match(state->parser->engine, state->input, state->length, state->position, &end)) {\n"
            "        tp_vm_note_failure(state, ");
        tp_parser_emit_symbol(c, symbol);
        tp_parser_text(c, ");\n"
            "        return TP_VM_FAIL;\n"
            "    }\n"
            "    return tp_stackless_emit_leaf(state, &(tp_leaf_spec){ sink, ");
        tp_parser_emit_symbol(c, symbol);
        tp_parser_text(c, ", field, alias, end });\n"
            "}\n\n");
    } else {
        tp_parser_text(c,
            "(tp_vm_state *state, tp_vm_sink *sink, uint32_t field, uint32_t alias)\n"
            "{\n"
            "    return tp_vm_do_match_pattern(state, ");
        tp_parser_text(c, patexpr);
        tp_parser_text(c, ", ");
        tp_parser_emit_symbol(c, symbol);
        tp_parser_text(c, ", sink, field, alias);\n"
            "}\n\n");
    }
}

/* ** Emit one inject node's region-body callback: enters the shared stackless
** executor at entry `2 + which', keeping rule recursion inside the region
** completely stackless. */
static void tp_parser_emit_inject_region_fn(tp_parser_emit *ctx, uint32_t which)
{
    tp_parser_cursor *c = ctx->cursor;
    tp_parser_text(c,
        "/* Match the region delimiting an embedded span (inject region ");
    tp_parser_u32(c, which);
    tp_parser_text(c, "). */\n"
        "static int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_inject_region", "inject_region");
    tp_parser_byte(c, '_');
    tp_parser_u32(c, which);
    tp_parser_text(c,
        "(tp_vm_state *state, tp_vm_sink *children,\n"
        "                                   uint32_t field, uint32_t alias, void *body_user)\n"
        "{\n"
        "    const tp_ir *region = ((tp_ir *)body_user)->child_count >= 1\n"
        "        ? ((tp_ir *)body_user)->children[0] : 0;\n"
        "    (void)field; (void)alias;\n"
        "    if (region == 0) return TP_VM_FAIL;\n"
        "    return ");
    tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
    tp_parser_text(c, "(state, children, ");
    tp_parser_u32(c, 2u + which);
    tp_parser_text(c, "u, region);\n"
        "}\n\n");
}

/* ** Walk a rule body and register every inject node it contains, in deterministic
** (pre-order) order, so each gets a stable region-function index BEFORE any inject
** site looks it up. Recurses into children. */
static void tp_parser_register_injects_ir(tp_parser_emit *ctx, const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return;
    if (ir->op == TP_OP_INJECT)
        tp_parser_register_inject(ctx, ir);
    for (i = 0; i < ir->child_count; i++)
        tp_parser_register_injects_ir(ctx, ir->children[i]);
}

/* ** Emit the baked extras scanner (<prefix>_extras_match): a PURE function that, for
** the cursor position, returns the FIRST extras-table entry (in order) whose baked
** matcher matches with a non-empty span, and its end. tp_vm_consume_extras calls it
** in place of the generic token-VM loop, so whitespace/comment scanning is the
** straight-line C a hand lexer is -- the last large token-VM slice the profile named.
** Emitted only when EVERY extras token is bakeable; then ctx->extras_baked is set so
** the driver wires state->extras_match. The matchers for extras tokens not already
** emitted as reachable scan_ tokens are emitted here first. */
/* ** If a lexer pattern unconditionally starts with a literal of length >= 2
** (e.g. line/block/HTML comment openers), write its first two bytes to `out'. */
static int tp_parser_extra_prefix2(const tp_ir *ir, uint8_t out[2])
{
    while (ir != 0 && ir->op == TP_OP_SEQ && ir->child_count >= 1u)
        ir = ir->children[0];
    if (ir != 0 && ir->op == TP_OP_LITERAL && ir->text.length >= 2u) {
        out[0] = ir->text.pointer[0];
        out[1] = ir->text.pointer[1];
        return 1;
    }
    return 0;
}

static void tp_parser_emit_extras_scanner(tp_parser_emit *ctx,
                                          const tp_parser_reach *reach)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t e;

    ctx->extras_baked = 0;
    if (grammar->extra_count == 0)
        return;
    /* Every extras token must be bakeable, else keep the generic loop. */
    for (e = 0; e < grammar->extra_count; e++) {
        uint32_t ti = tp_parser_token_index(grammar, grammar->extras[e].token_symbol);
        if (ti == TP_NO_INDEX || !tp_parser_can_bake(grammar->tokens[ti].pattern))
            return;
    }
    /* Emit a baked matcher for each extras token not already emitted as a reachable
    ** token (a reachable token already has its <fn>_match). */
    for (e = 0; e < grammar->extra_count; e++) {
        uint32_t sym = grammar->extras[e].token_symbol;
        uint32_t e2;
        int dup = 0;
        if (tp_parser_reach_has(reach->token_symbols, reach->token_count, sym))
            continue; /* already emitted as a reachable scan_ token's _match */
        for (e2 = 0; e2 < e; e2++)
            if (grammar->extras[e2].token_symbol == sym) { dup = 1; break; }
        if (dup)
            continue;
        tp_parser_emit_token_matcher(ctx, sym);
    }
    /* The scanner: try each extras token's baked matcher in table order. */
    tp_parser_text(c,
        "/* Baked extras scanner: the first extras-table entry whose baked matcher\n"
        "** matches a non-empty span at `start', and its end. Replaces the token VM in\n"
        "** tp_vm_consume_extras for whitespace/comment scanning. */\n"
        "static int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_extras_match", "extras_match");
    tp_parser_text(c,
        "(const tinyparse_engine *engine, const uint8_t *input,\n"
        "                                  uint32_t length, uint32_t start,\n"
        "                                  uint32_t *out_extra, uint32_t *out_end)\n"
        "{\n"
        "    uint32_t end;\n");
    for (e = 0; e < grammar->extra_count; e++) {
        uint32_t sym = grammar->extras[e].token_symbol;
        tp_parser_text(c, "    if (");
        tp_parser_token_fn(c, ctx->prefix, grammar, sym);
        tp_parser_text(c, "_match(engine, input, length, start, &end) && end > start) {\n");
        tp_parser_text(c, "        *out_extra = "); tp_parser_u32(c, e);
        tp_parser_text(c, "u; *out_end = end; return 1;\n");
        tp_parser_text(c, "    }\n");
    }
    tp_parser_text(c,
        "    return 0;\n"
        "}\n\n");
    ctx->extras_baked = 1;

    if (ctx->extras_fast) {
        tp_parser_text(c,
            "/* Same-TU extras loop: consumes skip and trailing-trivia extras directly\n"
            "** without cross-TU calls or indirect function pointers; delegates held,\n"
            "** leading-attach, and error extras to tp_vm_consume_extras. */\n"
            "static int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_consume_extras", "consume_extras");
        tp_parser_text(c,
            "(tp_vm_state *state, tp_vm_sink *sink)\n"
            "{\n"
            "    (void)sink;\n"
            "    if (tp_vm_held_pending(state) != 0)\n"
            "        return tp_vm_consume_extras(state, sink);\n"
            "    if (state->no_extras)\n"
            "        return 1;\n"
            "    for (;;) {\n"
            "        uint32_t pos = state->position;\n"
            "        uint32_t end;\n"
            "        uint8_t b;\n"
            "        if (pos >= state->length)\n"
            "            return 1;\n"
            "        b = state->input[pos];\n"
            "        if (((");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras_lead", "extras_lead");
        tp_parser_text(c, "[b >> 3] >> (b & 7)) & 1u) == 0u)\n"
            "            return 1;\n");
        for (e = 0; e < grammar->extra_count; e++) {
            uint32_t sym = grammar->extras[e].token_symbol;
            uint32_t ti = tp_parser_token_index(grammar, sym);
            const tp_ir *pat = ti != TP_NO_INDEX ? grammar->tokens[ti].pattern : 0;
            uint32_t single_byte = 0;
            uint32_t bit_count = 0;
            uint8_t pfx2[2];

            /* Fast in-place scan for extras[0] when its leading class is known
            ** (e.g. ASCII Space), avoiding a function call on every whitespace span. */
            if (e == 0u && ctx->space_fast_class_id != TP_NO_INDEX &&
                ctx->space_rest_closed &&
                (grammar->extras[0].policy == TP_EXTRA_SKIP ||
                 (grammar->extras[0].policy == TP_EXTRA_TRIVIA &&
                  grammar->extras[0].attach != TP_EXTRA_ATTACH_LEADING))) {
                tp_parser_text(c, "        if (");
                tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_');
                tp_parser_u32(c, ctx->space_fast_class_id);
                tp_parser_text(c, "[b]) {\n"
                    "            end = pos + 1u;\n"
                    "            while (end < state->length && ");
                tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
                tp_parser_byte(c, '_');
                tp_parser_u32(c, ctx->space_fast_class_id);
                tp_parser_text(c, "[state->input[end]]) end++;\n");
                if (ctx->space_rest_class_id != TP_NO_INDEX) {
                    tp_parser_text(c, "            if (end < state->length && ");
                    tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
                    tp_parser_byte(c, '_');
                    tp_parser_u32(c, ctx->space_rest_class_id);
                    tp_parser_text(c, "[state->input[end]]) {\n"
                        "                if (!");
                    tp_parser_token_fn(c, ctx->prefix, grammar, sym);
                    tp_parser_text(c, "_match(state->parser->engine, state->input, state->length, pos, &end) || end <= pos)\n"
                        "                    end = pos;\n"
                        "            }\n");
                }
                tp_parser_text(c, "            if (end > pos) {\n");
                if (grammar->extras[0].policy == TP_EXTRA_SKIP) {
                    tp_parser_text(c,
                        "                state->content_end = end;\n"
                        "                state->position = end;\n"
                        "                continue;\n");
                } else {
                    tp_parser_text(c,
                        "                uint32_t node = tp_tree_builder_push(&state->parser->builder, ");
                    tp_parser_emit_symbol(c, sym);
                    tp_parser_text(c, ", TP_NO_SYMBOL, pos, end, TP_NO_INDEX);\n"
                        "                if (node == TP_NO_INDEX) return 0;\n"
                        "                if (sink != 0 && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))\n"
                        "                    return 0;\n"
                        "                state->content_end = end;\n"
                        "                state->position = end;\n"
                        "                continue;\n");
                }
                tp_parser_text(c, "            }\n        }\n");
                if (ctx->space_rest_class_id == TP_NO_INDEX)
                    continue;
            }

            tp_parser_text(c, "        if (");
            if (tp_parser_extra_prefix2(pat, pfx2)) {
                tp_parser_text(c, "b == ");
                tp_parser_u32(c, (uint32_t)pfx2[0]);
                tp_parser_text(c, "u && pos + 1u < state->length && state->input[pos + 1u] == ");
                tp_parser_u32(c, (uint32_t)pfx2[1]);
                tp_parser_text(c, "u && ");
            } else if (pat != 0 && pat->first_byte_state != 0 && !pat->first_byte_any) {
                bit_count = tp_parser_mask_popcount(pat->first_byte_set, &single_byte);
                if (bit_count == 1u) {
                    tp_parser_text(c, "b == ");
                    tp_parser_u32(c, single_byte);
                    tp_parser_text(c, "u && ");
                } else if (bit_count > 1u) {
                    uint32_t mask_id = tp_parser_intern_choice_mask(ctx, pat->first_byte_set);
                    tp_parser_text(c, "((");
                    tp_parser_name(c, ctx->prefix, "tp_parser_choice_mask", "choice_mask");
                    tp_parser_byte(c, '_');
                    tp_parser_u32(c, mask_id);
                    tp_parser_text(c, "[b >> 3] >> (b & 7)) & 1u) != 0u && ");
                }
            }
            tp_parser_token_fn(c, ctx->prefix, grammar, sym);
            tp_parser_text(c, "_match(state->parser->engine, state->input, state->length, pos, &end) && end > pos) {\n");
            if (grammar->extras[e].policy == TP_EXTRA_SKIP) {
                tp_parser_text(c,
                    "            state->content_end = end;\n"
                    "            state->position = end;\n"
                    "            continue;\n");
            } else if (grammar->extras[e].policy == TP_EXTRA_TRIVIA &&
                       grammar->extras[e].attach != TP_EXTRA_ATTACH_LEADING) {
                tp_parser_text(c,
                    "            uint32_t node = tp_tree_builder_push(&state->parser->builder, ");
                tp_parser_emit_symbol(c, sym);
                tp_parser_text(c, ", TP_NO_SYMBOL, pos, end, TP_NO_INDEX);\n"
                    "            if (node == TP_NO_INDEX) return 0;\n"
                    "            if (sink != 0 && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))\n"
                    "                return 0;\n"
                    "            state->content_end = end;\n"
                    "            state->position = end;\n"
                    "            continue;\n");
            } else {
                tp_parser_text(c,
                    "            return tp_vm_consume_extras(state, sink);\n");
            }
            tp_parser_text(c, "        }\n");
        }
        tp_parser_text(c,
            "        return 1;\n"
            "    }\n"
            "}\n\n");
    }
}

static int tp_parser_top_level_loop(const tp_ir *body, const tp_ir **out_repeat,
                                    const tp_ir **out_item, uint32_t *out_min,
                                    int *out_has_eof);

/* ** Strip single-child SEQ / CHOICE wrappers from a rule body to inspect its
** effective root operator for pre-enter tail-call dispatch. */
static const tp_ir *tp_parser_unwrap_singleton(const tp_ir *ir)
{
    while (ir != 0 && (ir->op == TP_OP_SEQ || ir->op == TP_OP_CHOICE) &&
           ir->child_count == 1u) {
        ir = ir->children[0];
    }
    return ir;
}

/* ** True when a hidden/transparent rule with `caller_marks' can tail-call a
** direct target rule `target_symbol' in the same stackless frame without
** changing node wrapping or field assignment. */
static int tp_parser_tail_target_ok(const tinyparse_grammar *grammar,
                                    uint32_t caller_marks,
                                    uint32_t target_symbol)
{
    if ((caller_marks & TP_RULE_TRANSPARENT_ALWAYS) != 0u)
        return 1;
    if ((caller_marks & TP_RULE_HIDDEN) != 0u) {
        uint32_t target_marks = tp_grammar_rule_marks(grammar, target_symbol);
        return (target_marks & TP_RULE_TRANSPARENT_ALWAYS) == 0u;
    }
    return 0;
}

/* ** Conservative zero-width cycle check along potential pre-enter tail-call
** edges: returns 1 if `symbol' could reach `forbidden' without consuming input
** through wrapper or choice tail edges (or exceeds the bounded depth). */
static int tp_parser_tail_may_cycle(const tinyparse_grammar *grammar,
                                    uint32_t symbol, uint32_t forbidden)
{
    enum { MAX_VISIT = 64 };
    uint32_t stack[MAX_VISIT];
    uint32_t seen[MAX_VISIT];
    uint32_t sp = 0;
    uint32_t seen_count = 0;
    stack[sp++] = symbol;
    while (sp > 0) {
        uint32_t cur = stack[--sp];
        uint32_t ri;
        const tp_ir *body;
        uint32_t j;
        if (cur == forbidden)
            return 1;
        for (j = 0; j < seen_count; j++)
            if (seen[j] == cur)
                break;
        if (j < seen_count)
            continue;
        if (seen_count == MAX_VISIT)
            return 1;
        seen[seen_count++] = cur;
        ri = tp_parser_rule_index(grammar, cur);
        if (ri == TP_NO_INDEX)
            continue;
        body = tp_parser_unwrap_singleton(grammar->rules[ri].body);
        if (body == 0)
            continue;
        if (body->op == TP_OP_CHOICE && body->child_count >= 2u && body->child_count <= 64u) {
            for (j = 0; j < body->child_count; j++) {
                tp_parser_rule_target target;
                if (tp_parser_unwrap_rule_call(grammar, body->children[j], &target) &&
                    !target.has_alias) {
                    if (sp == MAX_VISIT)
                        return 1;
                    stack[sp++] = target.symbol;
                }
            }
        } else {
            tp_parser_rule_target target;
            if (tp_parser_unwrap_rule_call(grammar, body, &target) && !target.has_alias) {
                if (sp == MAX_VISIT)
                    return 1;
                stack[sp++] = target.symbol;
            }
        }
    }
    return 0;
}

/* ** Emit pre-enter tail-call dispatch for a hidden/transparent rule whose body
** is either a single rule wrapper (e.g. expression -> assignment_expression,
** postfix_expression -> member_or_call) or a CHOICE with uniquely-selected
** direct rule alternatives (e.g. call_head -> primary_expression, statement).
** Bypasses frame push, enter/exit, and sl_return when unaliased and untraced. */
static void tp_parser_emit_rule_tail_dispatch(tp_parser_emit *ctx,
                                              const tp_parser_reach *reach,
                                              uint32_t symbol)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t ri = tp_parser_rule_index(grammar, symbol);
    const tp_rule_def *def;
    uint32_t marks;
    const tp_ir *body;
    tp_parser_rule_target single;

    if (ri == TP_NO_INDEX)
        return;
    def = &grammar->rules[ri];
    if (def->slot_count > 0)
        return;
    marks = tp_grammar_rule_marks(grammar, symbol);
    if ((marks & (TP_RULE_HIDDEN | TP_RULE_TRANSPARENT_ALWAYS)) == 0u)
        return;
    body = tp_parser_unwrap_singleton(def->body);
    if (body == 0)
        return;

    /* Case 1: single-target wrapper rule (only when no held leading trivia and
    ** cursor cannot begin an extra, so skipping R's enter preserves exact
    ** leading-comment flush boundaries between R and target). */
    if (tp_parser_unwrap_rule_call(grammar, body, &single) &&
        !single.has_alias && single.symbol != symbol &&
        tp_parser_reach_has(reach->rule_symbols, reach->rule_count, single.symbol) &&
        tp_parser_tail_target_ok(grammar, marks, single.symbol) &&
        !tp_parser_tail_may_cycle(grammar, single.symbol, symbol)) {
        tp_parser_text(c,
            "    if (fr->alias == TP_NO_SYMBOL && state->has_plugs == 0u &&\n"
            "        tp_vm_held_pending(state) == 0 &&\n"
            "        (state->no_extras != 0 || state->position >= state->length ||\n"
            "         (!state->grammar->extras_lead_open && state->grammar->extras_lead_state &&\n"
            "          ((state->grammar->extras_lead[state->input[state->position] >> 3] >>\n"
            "            (state->input[state->position] & 7)) & 1u) == 0u)))\n"
            "        goto L_");
        tp_parser_rule_fn(c, ctx->prefix, grammar, single.symbol);
        tp_parser_text(c, ";\n");
        return;
    }

    /* Case 2: top-level CHOICE with 1-bit direct-rule dispatch when the cursor
    ** byte cannot start an extra and no held leading trivia is pending. */
    if (body->op == TP_OP_CHOICE && body->child_count >= 2u && body->child_count <= 64u) {
        tp_parser_choice_plan plan;
        tp_parser_rule_target targets[64];
        uint64_t tail_mask = 0ULL;
        uint32_t k;
        tp_parser_build_choice_plan(body, &plan);
        if (plan.used_mask == 0ULL)
            return;
        for (k = 0; k < body->child_count; k++) {
            if ((plan.used_mask & (1ULL << k)) != 0ULL &&
                tp_parser_unwrap_rule_call(grammar, body->children[k], &targets[k]) &&
                !targets[k].has_alias && targets[k].symbol != symbol &&
                tp_parser_reach_has(reach->rule_symbols, reach->rule_count, targets[k].symbol) &&
                tp_parser_tail_target_ok(grammar, marks, targets[k].symbol) &&
                !tp_parser_tail_may_cycle(grammar, targets[k].symbol, symbol)) {
                tail_mask |= (1ULL << k);
            }
        }
        {
            uint32_t b;
            int has_single_tail = 0;
            for (b = 0; b < 256u; b++) {
                uint64_t m = plan.entries[b];
                if (m != 0ULL && (m & (m - 1ULL)) == 0ULL && (m & tail_mask) != 0ULL) {
                    has_single_tail = 1;
                    break;
                }
            }
            if (!has_single_tail)
                return;
        }
        {
            uint32_t tab_id = tp_parser_intern_choice_table(ctx, &plan);
            tp_parser_text(c,
                "    if (fr->alias == TP_NO_SYMBOL && state->has_plugs == 0u &&\n"
                "        tp_vm_held_pending(state) == 0");
            if (ctx->uses_recover)
                tp_parser_text(c, " && state->recover == 0");
            tp_parser_text(c, " && state->position < state->length) {\n"
                "        uint8_t tc_b = state->input[state->position];\n"
                "        if (state->no_extras != 0 ||\n"
                "            (!state->grammar->extras_lead_open && state->grammar->extras_lead_state &&\n"
                "             ((state->grammar->extras_lead[tc_b >> 3] >> (tc_b & 7)) & 1u) == 0u)) {\n"
                "            uint64_t tc_m = (uint64_t)");
            tp_parser_name(c, ctx->prefix, "tp_parser_chtab", "chtab");
            tp_parser_byte(c, '_'); tp_parser_u32(c, tab_id);
            tp_parser_text(c, "[tc_b];\n"
                "            if (tc_m != 0ULL && (tc_m & (tc_m - 1ULL)) == 0ULL");
            if (tail_mask != plan.used_mask) {
                tp_parser_text(c, " && (tc_m & ");
                tp_parser_u64_hex(c, tail_mask);
                tp_parser_text(c, ") != 0ULL");
            }
            tp_parser_text(c, ") {\n"
                "                switch (tp_ctz64(tc_m)) {\n");
            for (k = 0; k < body->child_count; k++) {
                if ((tail_mask & (1ULL << k)) == 0ULL)
                    continue;
                tp_parser_text(c, "                case "); tp_parser_u32(c, k);
                tp_parser_text(c, "u: goto L_");
                tp_parser_rule_fn(c, ctx->prefix, grammar, targets[k].symbol);
                tp_parser_text(c, ";\n");
            }
            tp_parser_text(c,
                "                default: break;\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n");
        }
    }
}

/* ** Check whether a reachable hidden rule has the left-associative ladder-step
** shape `(seq [field] next_rule (optional|repeat(min=0) tail_body))` with a
** closed tail FIRST set and no slots or recover. Returns 1 on match and writes
** `out_step' and `*out_next'. */
typedef struct tp_parser_ladder_query {
    const tinyparse_grammar *grammar;
    const tp_parser_reach   *reach;
    uint32_t                 symbol;
} tp_parser_ladder_query;

static int tp_parser_match_ladder_step(tp_parser_ladder_query query,
                                       tp_parser_ladder_step *out_step,
                                       uint32_t *out_next)
{
    const tinyparse_grammar *grammar = query.grammar;
    uint32_t ri = tp_parser_rule_index(grammar, query.symbol);
    const tp_rule_def *def;
    uint32_t marks;
    const tp_ir *body;
    uint32_t unwrap_depth = 0;
    tp_parser_rule_target head;
    const tp_ir *tail;
    const tp_ir *tail_body;

    if (ri == TP_NO_INDEX)
        return 0;
    def = &grammar->rules[ri];
    if (def->slot_count > 0)
        return 0;
    marks = tp_grammar_rule_marks(grammar, query.symbol);
    if ((marks & TP_RULE_HIDDEN) == 0u || (marks & TP_RULE_TRANSPARENT_ALWAYS) != 0u)
        return 0;
    body = def->body;
    while (body != 0 && body->op == TP_OP_SEQ && body->child_count == 1u) {
        body = body->children[0];
        unwrap_depth++;
    }
    if (body == 0 || body->op != TP_OP_SEQ || body->child_count != 2u)
        return 0;
    if (tp_parser_subtree_has_recover(body))
        return 0;
    if (!tp_parser_unwrap_rule_call(grammar, body->children[0], &head))
        return 0;
    if (head.has_alias || head.symbol == query.symbol)
        return 0;
    if (!tp_parser_reach_has(query.reach->rule_symbols, query.reach->rule_count, head.symbol))
        return 0;
    tail = body->children[1];
    if (tail == 0 || tail->child_count < 1u || tail->children[0] == 0)
        return 0;
    if (tail->op != TP_OP_OPTIONAL &&
        !(tail->op == TP_OP_REPEAT && tail->min == 0u))
        return 0;
    tail_body = tail->children[0];
    if (tail_body->choice_first_state == 0 || tail_body->choice_first_open)
        return 0;

    out_step->symbol           = query.symbol;
    out_step->rule_index       = ri;
    out_step->head_field       = head.field_symbol;
    out_step->has_head_field   = head.has_field;
    out_step->tail             = tail;
    out_step->seq_unwrap_depth = unwrap_depth;
    out_step->union_mask_id    = 0;
    *out_next                  = head.symbol;
    return 1;
}

/* ** Discover maximal hidden precedence ladders (`R_0 -> R_1 -> ... -> BASE` of
** length >= 2) among reachable rules and intern each ladder's union FIRST masks. */
static void tp_parser_detect_ladders(tp_parser_emit *ctx,
                                     const tp_parser_reach *reach)
{
    enum { MAX_LADDER_LENGTH = 64 };
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t count = reach->rule_count;
    uint8_t *is_step;
    uint8_t *has_pred;
    uint32_t *next_sym;
    tp_parser_ladder_step *step_info;
    tp_parser_ladder *ladders;
    uint32_t i;

    ctx->ladders      = 0;
    ctx->ladder_count = 0;
    if (count < 2u || ctx->uses_slots)
        return;
    is_step   = (uint8_t *)tp_alloc(grammar->arena, count);
    has_pred  = (uint8_t *)tp_alloc(grammar->arena, count);
    next_sym  = (uint32_t *)tp_alloc(grammar->arena, count * sizeof *next_sym);
    step_info = (tp_parser_ladder_step *)tp_alloc(grammar->arena, count * sizeof *step_info);
    ladders   = (tp_parser_ladder *)tp_alloc(grammar->arena, count * sizeof *ladders);
    if (is_step == 0 || has_pred == 0 || next_sym == 0 || step_info == 0 || ladders == 0)
        return;

    for (i = 0; i < count; i++) {
        has_pred[i] = 0;
        next_sym[i] = TP_NO_SYMBOL;
        is_step[i]  = (uint8_t)tp_parser_match_ladder_step(
            (tp_parser_ladder_query){ grammar, reach, reach->rule_symbols[i] },
            &step_info[i], &next_sym[i]);
    }
    for (i = 0; i < count; i++) {
        uint32_t j;
        if (!is_step[i])
            continue;
        for (j = 0; j < count; j++) {
            if (is_step[j] && reach->rule_symbols[j] == next_sym[i]) {
                has_pred[j] = 1;
                break;
            }
        }
    }

    for (i = 0; i < count; i++) {
        uint32_t chain_idx[MAX_LADDER_LENGTH];
        uint32_t len = 0;
        uint32_t cur = i;
        uint32_t base_symbol = TP_NO_SYMBOL;
        tp_parser_ladder_step *steps;
        uint32_t k, b;
        uint8_t union_bits[32];

        if (!is_step[i] || has_pred[i])
            continue;
        while (len < MAX_LADDER_LENGTH) {
            uint32_t next_i = TP_NO_INDEX;
            uint32_t j;
            int cycle = 0;
            chain_idx[len++] = cur;
            base_symbol = next_sym[cur];
            for (j = 0; j < count; j++) {
                if (is_step[j] && reach->rule_symbols[j] == base_symbol) {
                    next_i = j;
                    break;
                }
            }
            if (next_i == TP_NO_INDEX)
                break;
            for (j = 0; j < len; j++)
                if (chain_idx[j] == next_i)
                    cycle = 1;
            if (cycle) {
                len = 0;
                break;
            }
            cur = next_i;
        }
        if (len < 2u || base_symbol == TP_NO_SYMBOL)
            continue;
        if ((tp_grammar_rule_marks(grammar, base_symbol) & TP_RULE_TRANSPARENT_ALWAYS) != 0u)
            continue;

        steps = (tp_parser_ladder_step *)tp_alloc(grammar->arena, len * sizeof *steps);
        if (steps == 0)
            continue;
        for (k = 0; k < len; k++)
            steps[k] = step_info[chain_idx[k]];

        for (b = 0; b < 32u; b++)
            union_bits[b] = 0;
        for (k = len; k > 0; k--) {
            const uint8_t *tail_bits = steps[k - 1u].tail->children[0]->choice_first_set;
            for (b = 0; b < 32u; b++)
                union_bits[b] |= tail_bits[b];
            steps[k - 1u].union_mask_id = tp_parser_intern_choice_mask(ctx, union_bits);
        }

        ladders[ctx->ladder_count].steps       = steps;
        ladders[ctx->ladder_count].length      = len;
        ladders[ctx->ladder_count].base_symbol = base_symbol;
        ctx->ladder_count++;
    }
    ctx->ladders = ladders;
}

/* ** If `symbol' is a non-final step (m < length - 1) of a collapsed precedence
** ladder, write its ladder index and step index and return 1. */
static int tp_parser_find_ladder_entry(const tp_parser_emit *ctx,
                                       uint32_t symbol,
                                       uint32_t *out_pair)
{
    uint32_t lid, m;
    for (lid = 0; lid < ctx->ladder_count; lid++) {
        const tp_parser_ladder *ld = &ctx->ladders[lid];
        for (m = 0; m + 1u < ld->length; m++) {
            if (ld->steps[m].symbol == symbol) {
                out_pair[0] = lid;
                out_pair[1] = m;
                return 1;
            }
        }
    }
    return 0;
}

/* ** Emit the shared base-call + union-FIRST fast-exit + bottom-up tail unwind
** blocks for every detected hidden precedence ladder inside run_entry. */
static void tp_parser_emit_ladder_bodies(tp_parser_emit *ctx)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t lid;

    for (lid = 0; lid < ctx->ladder_count; lid++) {
        const tp_parser_ladder *ld = &ctx->ladders[lid];
        uint32_t len = ld->length;
        uint32_t base_pc = ctx->next_pc++;
        uint32_t u0_mask = ld->steps[0].union_mask_id;
        int u0_peek = tp_parser_mask_disjoint_space(ctx, ctx->choice_masks[u0_mask].bits);
        uint32_t k;

        tp_parser_text(c, "L_ladder_");
        tp_parser_u32(c, lid);
        tp_parser_text(c, "_base:;\n"
            "    { tp_stackless_frame *nf = tp_stackless_frame_push(&stack);\n"
            "      if (nf == 0) goto rule_oom;\n"
            "      fr->pc = ");
        tp_parser_u32(c, base_pc);
        tp_parser_text(c, "u;\n"
            "      nf->sink = fr->children;\n"
            "      nf->field = ");
        if (ld->steps[len - 1u].has_head_field)
            tp_parser_emit_symbol(c, ld->steps[len - 1u].head_field);
        else
            tp_parser_text(c, "TP_NO_SYMBOL");
        tp_parser_text(c, ";\n"
            "      nf->alias = TP_NO_SYMBOL;\n"
            "      fr = nf;\n"
            "      goto L_");
        tp_parser_rule_fn(c, ctx->prefix, grammar, ld->base_symbol);
        tp_parser_text(c, "; }\n"
            "    case ");
        tp_parser_u32(c, base_pc);
        tp_parser_text(c, "u:;\n"
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    if (sig != TP_VM_MATCH_OK) {\n"
            "        sig = tp_stackless_exit(state, fr, TP_VM_FAIL);\n"
            "        if (sig == TP_VM_OOM) goto rule_oom;\n"
            "        goto sl_return;\n"
            "    }\n"
            "    if (fr->sink->count - fr->node == 1u &&\n"
            "        ");
        if (u0_peek)
            tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_mask", "first_rejects_mask");
        else
            tp_parser_text(c, "tp_stackless_first_rejects_mask");
        tp_parser_text(c, "(state, ");
        tp_parser_name(c, ctx->prefix, "tp_parser_choice_mask", "choice_mask");
        tp_parser_byte(c, '_');
        tp_parser_u32(c, u0_mask);
        tp_parser_text(c, ")) {\n"
            "        state->parser->builder.nodes[fr->sink->items[fr->node]].field = fr->field;\n"
            "        sig = TP_VM_MATCH_OK;\n"
            "        goto sl_return;\n"
            "    }\n");

        for (k = len; k > 0; k--) {
            uint32_t step = k - 1u;
            const tp_parser_ladder_step *st = &ld->steps[step];
            char node_expr[256];
            char next_expr[256];
            uint32_t d;

            tp_parser_rule_body_expr(node_expr, st->rule_index);
            for (d = 0; d < st->seq_unwrap_depth; d++) {
                tp_parser_child_expr(next_expr, node_expr, 0);
                {
                    uint32_t p = 0;
                    while (next_expr[p] != '\0' && p + 1u < sizeof node_expr) {
                        node_expr[p] = next_expr[p];
                        p++;
                    }
                    node_expr[p] = '\0';
                }
            }
            tp_parser_child_expr(next_expr, node_expr, 1);

            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                next_expr, st->tail, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
            tp_parser_text(c, "    if (sig == TP_VM_OOM) goto rule_oom;\n");

            if (step == 0u) {
                tp_parser_text(c,
                    "    if (fr->sink->count - fr->node == 1u) {\n"
                    "        state->parser->builder.nodes[fr->sink->items[fr->node]].field = fr->field;\n"
                    "    } else {\n"
                    "        tp_lazy_wrap ld_wrap;\n"
                    "        ld_wrap.sink = fr->sink;\n"
                    "        ld_wrap.start = fr->node;\n"
                    "        ld_wrap.kind = ");
                tp_parser_emit_symbol(c, st->symbol);
                tp_parser_text(c, ";\n"
                    "        ld_wrap.field = fr->field;\n"
                    "        ld_wrap.start_byte = fr->start_byte;\n"
                    "        if (!tp_vm_wrap_lazy_hidden(state, &ld_wrap)) goto rule_oom;\n"
                    "    }\n"
                    "    sig = TP_VM_MATCH_OK;\n"
                    "    goto sl_return;\n\n");
            } else {
                const tp_parser_ladder_step *parent = &ld->steps[step - 1u];
                tp_parser_text(c, "    {\n        uint32_t ld_field = (fr->aux == ");
                tp_parser_u32(c, step);
                tp_parser_text(c, "u) ? fr->field : ");
                if (parent->has_head_field)
                    tp_parser_emit_symbol(c, parent->head_field);
                else
                    tp_parser_text(c, "TP_NO_SYMBOL");
                tp_parser_text(c, ";\n"
                    "        if (fr->sink->count - fr->node == 1u) {\n"
                    "            state->parser->builder.nodes[fr->sink->items[fr->node]].field = ld_field;\n"
                    "        } else {\n"
                    "            tp_lazy_wrap ld_wrap;\n"
                    "            ld_wrap.sink = fr->sink;\n"
                    "            ld_wrap.start = fr->node;\n"
                    "            ld_wrap.kind = ");
                tp_parser_emit_symbol(c, st->symbol);
                tp_parser_text(c, ";\n"
                    "            ld_wrap.field = ld_field;\n"
                    "            ld_wrap.start_byte = fr->start_byte;\n"
                    "            if (!tp_vm_wrap_lazy_hidden(state, &ld_wrap)) goto rule_oom;\n"
                    "        }\n"
                    "    }\n"
                    "    if (fr->aux == ");
                tp_parser_u32(c, step);
                tp_parser_text(c, "u) { sig = TP_VM_MATCH_OK; goto sl_return; }\n"
                    "    if (");
                if (u0_peek)
                    tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_mask", "first_rejects_mask");
                else
                    tp_parser_text(c, "tp_stackless_first_rejects_mask");
                tp_parser_text(c, "(state, ");
                tp_parser_name(c, ctx->prefix, "tp_parser_choice_mask", "choice_mask");
                tp_parser_byte(c, '_');
                tp_parser_u32(c, u0_mask);
                tp_parser_text(c, ")) {\n"
                    "        state->parser->builder.nodes[fr->sink->items[fr->node]].field = fr->field;\n"
                    "        sig = TP_VM_MATCH_OK;\n"
                    "        goto sl_return;\n"
                    "    }\n");
            }
        }
    }
}

/* ** Emit the single-function stackless parser executor (<prefix>_run_entry):
** all entry points (start body, optional buffer-friendly top_item, inject regions)
** and every reachable rule live in one function with direct `goto' rule calls and
** one `switch (fr->pc)' return dispatcher -- zero C stack recursion, zero depth
** limit, strict ISO C11. */
static void tp_parser_emit_run_entry(tp_parser_emit *ctx, uint32_t start_symbol,
                                     const tp_parser_reach *reach)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    uint32_t start_index = tp_parser_rule_index(grammar, start_symbol);
    const tp_ir *chunk_repeat = 0;
    const tp_ir *chunk_item = 0;
    uint32_t i;
    char bodyexpr[64];

    if (start_index != TP_NO_INDEX) {
        uint32_t loop_min = 0;
        int loop_has_eof = 0;
        if (tp_parser_top_level_loop(grammar->rules[start_index].body,
                                     &chunk_repeat, &chunk_item, &loop_min, &loop_has_eof)) {
            ctx->chunk_loop    = 1;
            ctx->chunk_has_eof = loop_has_eof;
            ctx->chunk_min     = loop_min;
        }
    }

    tp_parser_text(c,
        "/* Stackless single-switch executor: entry 0 = start body, 1 = top_item\n"
        "** (when buffer-friendly), 2+k = inject region k. */\n"
        "static int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
    tp_parser_text(c,
        "(tp_vm_state *state, tp_vm_sink *root_children,\n"
        "       uint32_t entry, const tp_ir *entry_node)\n"
        "{\n"
        "    tp_stackless_stack stack;\n"
        "    tp_stackless_frame *fr = tp_stackless_init(&stack, state, root_children);\n"
        "    int sig = TP_VM_FAIL;\n"
        "    uint32_t ch_alt = 0u;\n"
        "    (void)entry_node;\n"
        "    (void)ch_alt;\n"
        "    switch (entry) {\n"
        "    case 0u: goto L_start_body;\n");
    if (ctx->chunk_loop)
        tp_parser_text(c, "    case 1u: goto L_top_item;\n");
    for (i = 0; i < ctx->inject_count; i++) {
        tp_parser_text(c, "    case ");
        tp_parser_u32(c, 2u + i);
        tp_parser_text(c, "u: goto L_inject_region_");
        tp_parser_u32(c, i);
        tp_parser_text(c, ";\n");
    }
    tp_parser_text(c,
        "    default: return TP_VM_FAIL;\n"
        "    }\n");

    if (reach->rule_count > 0) {
        tp_parser_text(c,
            "sl_return:\n"
            "    stack.frame_depth--;\n"
            "    fr = tp_stackless_frame_at(&stack, stack.frame_depth - 1u);\n"
            "    switch (fr->pc) {\n");
    }

    /* Entry 0: start rule body (runs directly into the root's child sink). */
    tp_parser_text(c, "L_start_body:;\n");
    if (start_index != TP_NO_INDEX) {
        const tp_rule_def *start_def = &grammar->rules[start_index];
        if (start_def->slot_count > 0) {
            tp_parser_text(c,
                "    if (tp_slot_scope_push(state->parser, state->parser->arena, ");
            tp_parser_u32(c, start_def->slot_count);
            tp_parser_text(c, "u) == 0) goto rule_oom;\n");
        }
        tp_parser_rule_body_expr(bodyexpr, start_index);
        tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
            bodyexpr, start_def->body, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
        });
        if (start_def->slot_count > 0)
            tp_parser_text(c, "    tp_slot_scope_pop(state->parser);\n");
    } else {
        tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
    }
    tp_parser_text(c, "    goto sl_done;\n\n");

    /* Entry 1 (optional): single top-level item for run_chunk. */
    if (ctx->chunk_loop && start_index != TP_NO_INDEX) {
        char repeatexpr[96];
        char itemexpr[128];
        tp_parser_rule_body_expr(bodyexpr, start_index);
        if (grammar->rules[start_index].body == chunk_repeat) {
            tp_parser_child_expr(itemexpr, bodyexpr, 0);
        } else {
            tp_parser_child_expr(repeatexpr, bodyexpr, 0);
            tp_parser_child_expr(itemexpr, repeatexpr, 0);
        }
        tp_parser_text(c, "L_top_item:;\n");
        tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
            itemexpr, chunk_item, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
        });
        tp_parser_text(c, "    goto sl_done;\n\n");
    }

    /* Entries 2+k: inject region bodies. */
    for (i = 0; i < ctx->inject_count; i++) {
        const tp_ir *inj = ctx->inject_nodes[i];
        const tp_ir *reg = (inj != 0 && inj->child_count >= 1) ? inj->children[0] : 0;
        tp_parser_text(c, "L_inject_region_");
        tp_parser_u32(c, i);
        tp_parser_text(c, ":;\n");
        if (reg != 0) {
            tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
                "entry_node", reg, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
            });
        } else {
            tp_parser_text(c, "    sig = TP_VM_FAIL;\n");
        }
        tp_parser_text(c, "    goto sl_done;\n\n");
    }

    /* Every called rule body. */
    for (i = 0; i < reach->rule_count; i++) {
        uint32_t sym = reach->rule_symbols[i];
        uint32_t ri = tp_parser_rule_index(grammar, sym);
        const tp_rule_def *def;
        uint32_t marks;
        if (ri == TP_NO_INDEX)
            continue;
        def = &grammar->rules[ri];
        marks = tp_grammar_rule_marks(grammar, sym);
        tp_parser_text(c, "L_");
        tp_parser_rule_fn(c, ctx->prefix, grammar, sym);
        tp_parser_text(c, ":;\n");
        {
            uint32_t ld_pair[2];
            int is_ladder = tp_parser_find_ladder_entry(ctx, sym, ld_pair);
            if (!is_ladder)
                tp_parser_emit_rule_tail_dispatch(ctx, reach, sym);
            tp_parser_text(c, "    fr->flags = ");
            tp_parser_u32(c, marks);
            tp_parser_text(c, "u;\n    if (!");
            tp_parser_name(c, ctx->prefix, "tp_parser_enter", "enter");
            tp_parser_text(c, "(state, fr, ");
            tp_parser_emit_symbol(c, sym);
            tp_parser_text(c, ")) goto rule_oom;\n");
            if (is_ladder) {
                tp_parser_text(c,
                    "    if (fr->alias == TP_NO_SYMBOL && fr->sink != 0 &&\n"
                    "        state->has_plugs == 0u && tp_vm_held_pending(state) == 0");
                if (ctx->uses_recover)
                    tp_parser_text(c, " && state->recover == 0");
                tp_parser_text(c, ") {\n"
                    "        fr->aux = ");
                tp_parser_u32(c, ld_pair[1]);
                tp_parser_text(c, "u;\n"
                    "        goto L_ladder_");
                tp_parser_u32(c, ld_pair[0]);
                tp_parser_text(c, "_base;\n    }\n");
            }
        }
        if (def->slot_count > 0) {
            tp_parser_text(c,
                "    if (tp_slot_scope_push(state->parser, state->parser->arena, ");
            tp_parser_u32(c, def->slot_count);
            tp_parser_text(c, "u) == 0) goto rule_oom;\n");
        }
        tp_parser_rule_body_expr(bodyexpr, ri);
        ctx->at_rule_root = 1;
        tp_parser_emit_flat_ir(ctx, (tp_parser_ir_site){
            bodyexpr, def->body, "TP_NO_SYMBOL", "TP_NO_SYMBOL"
        });
        ctx->at_rule_root = 0;
        if (def->slot_count > 0)
            tp_parser_text(c, "    tp_slot_scope_pop(state->parser);\n");
        tp_parser_text(c,
            "    sig = tp_stackless_exit(state, fr, sig);\n"
            "    if (sig == TP_VM_OOM) goto rule_oom;\n"
            "    goto sl_return;\n\n");
    }

    tp_parser_emit_ladder_bodies(ctx);

    if (reach->rule_count > 0) {
        tp_parser_text(c,
            "    default: goto sl_done;\n"
            "    }\n");
    }
    tp_parser_text(c,
        "sl_done:\n"
        "    if (sig == TP_VM_OOM) goto rule_oom;\n"
        "    return sig;\n"
        "rule_oom:\n"
        "    return TP_VM_OOM;\n"
        "}\n\n");
}

/* ** Emit the whole IR-walking body: deduplicated byte-class and choice-mask
** tables, baked literal and token matchers, inject region callbacks, baked extras
** scanner, and the single-switch stackless executor. */
static void tp_parser_emit_body(tp_parser_emit *ctx, uint32_t start_symbol,
                                tp_parser_reach *out_reach)
{
    tp_parser_cursor *c = ctx->cursor;
    const tinyparse_grammar *grammar = ctx->grammar;
    tp_parser_reach reach;
    uint32_t cap = grammar->rule_count + grammar->token_count + 1;
    uint32_t start_index = tp_parser_rule_index(grammar, start_symbol);
    uint32_t i;
    tp_arena *arena = grammar->arena;

    reach.rule_symbols  = (uint32_t *)tp_alloc(arena, (cap == 0 ? 1 : cap) * sizeof(uint32_t));
    reach.token_symbols = (uint32_t *)tp_alloc(arena, (cap == 0 ? 1 : cap) * sizeof(uint32_t));
    reach.rule_count    = 0;
    reach.token_count   = 0;
    reach.grammar       = grammar;
    if (out_reach != 0) { out_reach->rule_count = 0; out_reach->token_count = 0; }
    if (reach.rule_symbols == 0 || reach.token_symbols == 0)
        return; /* OOM: tp_emit_parser checks the buffer below and bails */

    /* Walk the start rule's BODY (not reach_rule(start_symbol)), so reach.rule_symbols
    ** holds only rules that are actually called by a REF or PARSE_DEFERRED -- avoiding
    ** dead labels for non-recursive start rules inside the single-switch executor. */
    if (start_index != TP_NO_INDEX)
        tp_parser_reach_ir(&reach, grammar->rules[start_index].body);
    if (out_reach != 0)
        *out_reach = reach;

    /* Pre-pass: register every inject node in start body + all called rules. */
    if (start_index != TP_NO_INDEX)
        tp_parser_register_injects_ir(ctx, grammar->rules[start_index].body);
    for (i = 0; i < reach.rule_count; i++) {
        uint32_t ri = tp_parser_rule_index(grammar, reach.rule_symbols[i]);
        if (ri != TP_NO_INDEX && reach.rule_symbols[i] != start_symbol)
            tp_parser_register_injects_ir(ctx, grammar->rules[ri].body);
    }

    /* Pre-pass: detect whether any reachable body uses TP_OP_RECOVER. */
    ctx->uses_recover = 0;
    if (start_index != TP_NO_INDEX &&
        tp_parser_subtree_has_recover(grammar->rules[start_index].body))
        ctx->uses_recover = 1;
    for (i = 0; !ctx->uses_recover && i < reach.rule_count; i++) {
        uint32_t ri = tp_parser_rule_index(grammar, reach.rule_symbols[i]);
        if (ri != TP_NO_INDEX && tp_parser_subtree_has_recover(grammar->rules[ri].body))
            ctx->uses_recover = 1;
    }
    for (i = 0; !ctx->uses_recover && i < ctx->inject_count; i++) {
        const tp_ir *inj = ctx->inject_nodes[i];
        if (inj != 0 && inj->child_count >= 1 &&
            tp_parser_subtree_has_recover(inj->children[0]))
            ctx->uses_recover = 1;
    }

    /* Pre-pass: collect and emit deduplicated lexer byte-class tables and
    ** choice_first bitmasks before any function references them. */
    for (i = 0; i < reach.token_count; i++) {
        uint32_t ti = tp_parser_token_index(grammar, reach.token_symbols[i]);
        if (ti != TP_NO_INDEX && tp_parser_can_bake(grammar->tokens[ti].pattern))
            tp_parser_collect_classes(ctx, grammar->tokens[ti].pattern);
    }
    ctx->extras_fast = 0;
    if (grammar->extra_count > 0) {
        int all_extras_bake = 1;
        for (i = 0; i < grammar->extra_count; i++) {
            uint32_t ti = tp_parser_token_index(grammar, grammar->extras[i].token_symbol);
            if (ti == TP_NO_INDEX || !tp_parser_can_bake(grammar->tokens[ti].pattern)) {
                all_extras_bake = 0;
                break;
            }
        }
        if (all_extras_bake) {
            for (i = 0; i < grammar->extra_count; i++) {
                uint32_t ti = tp_parser_token_index(grammar, grammar->extras[i].token_symbol);
                const tp_ir *pat = grammar->tokens[ti].pattern;
                tp_parser_collect_classes(ctx, pat);
                if (pat != 0 && pat->first_byte_state != 0 && !pat->first_byte_any &&
                    tp_parser_mask_popcount(pat->first_byte_set, 0) > 1u)
                    tp_parser_intern_choice_mask(ctx, pat->first_byte_set);
            }
            if (grammar->extras_lead_state && !grammar->extras_lead_open) {
                ctx->extras_fast = 1;
                if (!ctx->uses_recover && !ctx->uses_slots && grammar->extra_count > 0) {
                    int has_error_extra = 0;
                    for (i = 0; i < grammar->extra_count; i++)
                        if (grammar->extras[i].policy == TP_EXTRA_ERROR)
                            has_error_extra = 1;
                    if (!has_error_extra) {
                        uint32_t ti0 = tp_parser_token_index(grammar, grammar->extras[0].token_symbol);
                        const tp_ir *pat0 = (ti0 != TP_NO_INDEX)
                            ? tp_parser_unwrap_single_seq(grammar->tokens[ti0].pattern) : 0;
                        if (pat0 != 0 && pat0->op == TP_OP_REPEAT &&
                            pat0->min >= 1u && pat0->max == 0u && pat0->child_count >= 1u) {
                            const tp_ir *elem0 = tp_parser_unwrap_single_seq(pat0->children[0]);
                            if (elem0 != 0 && elem0->op == TP_OP_CLASS) {
                                uint32_t b;
                                for (b = 0; b < 256u; b++) {
                                    int present = ((elem0->cls.bits[b >> 3] >> (b & 7)) & 1) ? 1 : 0;
                                    if (elem0->cls.negated)
                                        present = !present;
                                    ctx->space_fast_bytes[b] = (uint8_t)present;
                                }
                                ctx->space_fast_class_id = tp_parser_intern_byte_table(
                                    ctx, ctx->space_fast_bytes);
                                ctx->space_rest_class_id = TP_NO_INDEX;
                                ctx->space_rest_closed   = (pat0->min == 1u);
                            } else if (elem0 != 0 && elem0->op == TP_OP_CHOICE) {
                                tp_parser_lex_choice split;
                                tp_parser_split_lex_choice(elem0, &split);
                                if (split.lead_count > 0u) {
                                    uint32_t b;
                                    for (b = 0; b < 256u; b++)
                                        ctx->space_fast_bytes[b] = split.fast_bytes[b];
                                    ctx->space_fast_class_id = tp_parser_intern_byte_table(
                                        ctx, ctx->space_fast_bytes);
                                    if (pat0->min == 1u && split.rest_closed) {
                                        ctx->space_rest_closed = 1;
                                        if (split.lead_count < elem0->child_count) {
                                            ctx->space_rest_class_id = tp_parser_intern_byte_table(
                                                ctx, split.rest_bytes);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (start_index != TP_NO_INDEX)
        tp_parser_collect_choice_masks(ctx, grammar->rules[start_index].body);
    for (i = 0; i < reach.rule_count; i++) {
        uint32_t ri = tp_parser_rule_index(grammar, reach.rule_symbols[i]);
        if (ri != TP_NO_INDEX && reach.rule_symbols[i] != start_symbol)
            tp_parser_collect_choice_masks(ctx, grammar->rules[ri].body);
    }
    for (i = 0; i < ctx->inject_count; i++) {
        const tp_ir *inj = ctx->inject_nodes[i];
        if (inj != 0 && inj->child_count >= 1)
            tp_parser_collect_choice_masks(ctx, inj->children[0]);
    }
    tp_parser_detect_ladders(ctx, &reach);
    for (i = 0; i < ctx->class_count; i++)
        tp_parser_emit_class_table(c, ctx->prefix, i, ctx->class_tables[i].table);
    for (i = 0; i < ctx->choice_mask_count; i++)
        tp_parser_emit_choice_mask_table(c, ctx->prefix, i, ctx->choice_masks[i].bits);
    for (i = 0; i < ctx->choice_table_count; i++)
        tp_parser_emit_choice_table(c, (tp_parser_table_emit){
            ctx->prefix, i, &ctx->choice_tables[i]
        });
    if (ctx->extras_fast) {
        uint32_t b;
        tp_parser_text(c, "static const uint8_t ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras_lead", "extras_lead");
        tp_parser_text(c, "[32] = {");
        for (b = 0; b < 32u; b++) {
            if (b % 16u == 0u)
                tp_parser_text(c, "\n    ");
            tp_parser_u32(c, (uint32_t)grammar->extras_lead[b]);
            tp_parser_text(c, "u,");
        }
        tp_parser_text(c, "\n};\n");
        tp_parser_text(c, "static int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_consume_extras", "consume_extras");
        tp_parser_text(c, "(tp_vm_state *state, tp_vm_sink *sink);\n"
            "static inline int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
        tp_parser_text(c, "(tp_vm_state *state, tp_vm_sink *sink)\n"
            "{\n"
            "    if (tp_vm_held_pending(state) == 0) {\n"
            "        if (state->no_extras)\n"
            "            return 1;\n"
            "        if (state->position >= state->length)\n"
            "            return 1;\n"
            "        {\n"
            "            uint8_t b = state->input[state->position];\n"
            "            if (((");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras_lead", "extras_lead");
        tp_parser_text(c, "[b >> 3] >> (b & 7)) & 1u) == 0u)\n"
            "                return 1;\n"
            "        }\n"
            "    }\n"
            "    return ");
        tp_parser_name(c, ctx->prefix, "tp_parser_consume_extras", "consume_extras");
        tp_parser_text(c, "(state, sink);\n"
            "}\n");
        if (ctx->space_fast_class_id != TP_NO_INDEX) {
            tp_parser_text(c, "static inline int ");
            tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_byte", "first_rejects_byte");
            tp_parser_text(c, "(const tp_vm_state *state, uint8_t expected)\n"
                "{\n"
                "    uint32_t pos = state->position;\n"
                "    uint32_t length = state->length;\n"
                "    uint8_t byte;\n"
                "    if (pos >= length)\n"
                "        return 1;\n"
                "    byte = state->input[pos];\n"
                "    if (state->no_extras == 0) {\n"
                "        if (state->fast_peek != 0 && ");
            tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
            tp_parser_byte(c, '_');
            tp_parser_u32(c, ctx->space_fast_class_id);
            tp_parser_text(c, "[byte]) {\n"
                "            do { pos++; } while (pos < length && ");
            tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
            tp_parser_byte(c, '_');
            tp_parser_u32(c, ctx->space_fast_class_id);
            tp_parser_text(c, "[state->input[pos]]);\n"
                "            if (pos >= length)\n"
                "                return 1;\n"
                "            byte = state->input[pos];\n"
                "        }\n"
                "        if (((");
            tp_parser_name(c, ctx->prefix, "tp_parser_extras_lead", "extras_lead");
            tp_parser_text(c, "[byte >> 3] >> (byte & 7)) & 1u) != 0u)\n"
                "            return 0;\n"
                "    }\n"
                "    return byte != expected;\n"
                "}\n"
                "static inline int ");
            tp_parser_name(c, ctx->prefix, "tp_parser_first_rejects_mask", "first_rejects_mask");
            tp_parser_text(c, "(const tp_vm_state *state, const uint8_t *mask)\n"
                "{\n"
                "    uint32_t pos = state->position;\n"
                "    uint32_t length = state->length;\n"
                "    uint8_t byte;\n"
                "    if (pos >= length)\n"
                "        return 1;\n"
                "    byte = state->input[pos];\n"
                "    if (state->no_extras == 0) {\n"
                "        if (state->fast_peek != 0 && ");
            tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
            tp_parser_byte(c, '_');
            tp_parser_u32(c, ctx->space_fast_class_id);
            tp_parser_text(c, "[byte]) {\n"
                "            do { pos++; } while (pos < length && ");
            tp_parser_name(c, ctx->prefix, "tp_parser_class", "class");
            tp_parser_byte(c, '_');
            tp_parser_u32(c, ctx->space_fast_class_id);
            tp_parser_text(c, "[state->input[pos]]);\n"
                "            if (pos >= length)\n"
                "                return 1;\n"
                "            byte = state->input[pos];\n"
                "        }\n"
                "        if (((");
            tp_parser_name(c, ctx->prefix, "tp_parser_extras_lead", "extras_lead");
            tp_parser_text(c, "[byte >> 3] >> (byte & 7)) & 1u) != 0u)\n"
                "            return 0;\n"
                "    }\n"
                "    return ((mask[byte >> 3] >> (byte & 7)) & 1u) == 0u;\n"
                "}\n");
        }
    } else if (grammar->extra_count == 0) {
        tp_parser_text(c, "static inline int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
        tp_parser_text(c, "(tp_vm_state *state, tp_vm_sink *sink)\n"
            "{\n"
            "    (void)state; (void)sink;\n"
            "    return 1;\n"
            "}\n");
    } else {
        tp_parser_text(c, "static inline int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
        tp_parser_text(c, "(tp_vm_state *state, tp_vm_sink *sink)\n"
            "{\n"
            "    return tp_vm_extras(state, sink);\n"
            "}\n");
    }
    if (reach.rule_count > 0) {
        tp_parser_text(c, "static int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_enter", "enter");
        tp_parser_text(c, "(tp_vm_state *state, tp_stackless_frame *frame, uint32_t symbol)\n"
            "{\n"
            "    tp_stackless_enter_save(state, frame, symbol);\n"
            "    if (!");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
        tp_parser_text(c, "(state, frame->sink))\n"
            "        return 0;\n"
            "    return tp_stackless_enter_open(state, frame);\n"
            "}\n");
    }
    tp_parser_text(c, "static inline int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_match_literal", "match_literal");
    tp_parser_text(c, "(tp_vm_state *state, const tp_literal_spec *spec)\n"
        "{\n"
        "    if (!");
    tp_parser_name(c, ctx->prefix, "tp_parser_extras", "extras");
    tp_parser_text(c, "(state, spec->sink))\n"
        "        return TP_VM_OOM;\n"
        "    return tp_stackless_match_literal(state, spec);\n"
        "}\n\n");

    /* Forward declarations for matchers, scanners, inject callbacks, and executor. */
    tp_parser_text(c, "static int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
    tp_parser_text(c,
        "(tp_vm_state *state, tp_vm_sink *root_children,\n"
        "       uint32_t entry, const tp_ir *entry_node);\n");
    for (i = 0; i < ctx->inject_count; i++) {
        tp_parser_text(c, "static int ");
        tp_parser_name(c, ctx->prefix, "tp_parser_inject_region", "inject_region");
        tp_parser_byte(c, '_');
        tp_parser_u32(c, i);
        tp_parser_text(c,
            "(tp_vm_state *state, tp_vm_sink *children,\n"
            "                                   uint32_t field, uint32_t alias, void *body_user);\n");
    }
    for (i = 0; i < reach.token_count; i++) {
        uint32_t ti = tp_parser_token_index(grammar, reach.token_symbols[i]);
        if (ti != TP_NO_INDEX && tp_parser_can_bake(grammar->tokens[ti].pattern)) {
            tp_parser_text(c, "static int ");
            tp_parser_token_fn(c, ctx->prefix, grammar, reach.token_symbols[i]);
            tp_parser_text(c,
                "_match(const tinyparse_engine *engine, const uint8_t *input,\n"
                "       uint32_t length, uint32_t start, uint32_t *out_end);\n");
        }
        tp_parser_text(c, "static int ");
        tp_parser_token_fn(c, ctx->prefix, grammar, reach.token_symbols[i]);
        tp_parser_text(c,
            "(tp_vm_state *state, tp_vm_sink *sink, uint32_t field, uint32_t alias);\n");
    }
    tp_parser_text(c, "\n");

    /* One region callback per registered inject node. */
    for (i = 0; i < ctx->inject_count; i++)
        tp_parser_emit_inject_region_fn(ctx, i);

    /* One scan_ function per reachable token. */
    for (i = 0; i < reach.token_count; i++)
        tp_parser_emit_token_fn(ctx, reach.token_symbols[i]);

    /* The baked extras scanner, if every extras token is bakeable. */
    tp_parser_emit_extras_scanner(ctx, &reach);

    /* Single-switch stackless executor containing all entry points and rules. */
    tp_parser_emit_run_entry(ctx, start_symbol, &reach);
}

/* ** Emit the outer driver: verify start symbol, init state (no lowered VM
** program, no recursion depth limit), push the root node, run entry 0 of the
** stackless executor, consume trailing extras, link children, and freeze. */
static void tp_parser_emit_driver(tp_parser_emit *ctx, uint32_t start_symbol)
{
    tp_parser_cursor *c = ctx->cursor;

    tp_parser_text(c, "static tinyparse_result ");
    tp_parser_name(c, ctx->prefix, "tp_execute_parser", "execute");
    tp_parser_text(c,
        "(tinyparse_parser *parser)\n"
        "{\n"
        "    tp_vm_state state_storage;\n"
        "    tp_vm_state *state = &state_storage;\n"
        "    tp_vm_sink children;\n"
        "    uint32_t root;\n"
        "    int sig;\n"
        "    if (parser->start_symbol != ");
    tp_parser_emit_symbol(c, start_symbol);
    tp_parser_text(c,
        ") {\n"
        "        tp_diag_error(&parser->diagnostics, \"parse.no-start\",\n"
        "                      \"error: start rule not found\", 0, 0, \"missing start rule\");\n"
        "        return TINYPARSE_SYNTAX_ERROR;\n"
        "    }\n"
        "    tp_vm_state_init(state, parser, 0);\n"
        "    state->memo_threshold = 0xFFFFFFFFu;\n"
        "    state->memo_active    = 0;\n");
    if (ctx->extras_baked) {
        tp_parser_text(c, "    state->extras_match = ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras_match", "extras_match");
        tp_parser_text(c, ";\n");
    }
    tp_parser_text(c,
        "    state->children_inline = 1;\n");
    if (ctx->space_fast_class_id != TP_NO_INDEX) {
        tp_parser_text(c,
            "    state->fast_peek = (parser->engine->plug_count == 0u) ? 1u : 0u;\n");
    }
    tp_parser_text(c,
        "    children.items = 0; children.count = 0; children.capacity = 0;\n"
        "    children.parent = TP_NO_INDEX;\n"
        "    root = tp_tree_builder_push(&parser->builder, ");
    tp_parser_emit_symbol(c, start_symbol);
    tp_parser_text(c,
        ", TP_NO_SYMBOL,\n"
        "                                0, parser->input_length, TP_NO_INDEX);\n"
        "    if (root == TP_NO_INDEX) return TINYPARSE_OUT_OF_MEMORY;\n"
        "    sig = ");
    tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
    tp_parser_text(c,
        "(state, &children, 0u, 0);\n"
        "    if (sig == TP_VM_OOM) return TINYPARSE_OUT_OF_MEMORY;\n");
    if (ctx->space_fast_class_id != TP_NO_INDEX) {
        tp_parser_text(c,
            "    if (sig != TP_VM_MATCH_OK && state->fast_peek != 0) {\n"
            "        parser->builder.count = root + 1u;\n"
            "        children.count = 0;\n"
            "        tp_vm_state_init(state, parser, 0);\n"
            "        state->memo_threshold = 0xFFFFFFFFu;\n"
            "        state->memo_active    = 0;\n");
        if (ctx->extras_baked) {
            tp_parser_text(c, "        state->extras_match = ");
            tp_parser_name(c, ctx->prefix, "tp_parser_extras_match", "extras_match");
            tp_parser_text(c, ";\n");
        }
        tp_parser_text(c,
            "        state->children_inline = 1;\n"
            "        state->fast_peek = 0;\n"
            "        sig = ");
        tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
        tp_parser_text(c,
            "(state, &children, 0u, 0);\n"
            "        if (sig == TP_VM_OOM) return TINYPARSE_OUT_OF_MEMORY;\n"
            "    }\n");
    }
    tp_parser_text(c,
        "    if (sig != TP_VM_MATCH_OK) {\n"
        "        uint32_t ep = tp_vm_error_position(state);\n"
        "        tp_diag_error(&parser->diagnostics, \"parse.syntax\",\n"
        "                      \"error: unexpected input\", ep,\n"
        "                      ep < parser->input_length ? ep + 1u : ep,\n"
        "                      \"parse failed here\");\n"
        "        if (!tp_vm_expected_help(state)) return TINYPARSE_OUT_OF_MEMORY;\n"
        "        tp_vm_link_children(&parser->builder, root, &children);\n"
        "        tp_vm_freeze_tree(parser, root);\n"
        "        return TINYPARSE_SYNTAX_ERROR;\n"
        "    }\n");
    if (ctx->extras_fast) {
        tp_parser_text(c, "    ");
        tp_parser_name(c, ctx->prefix, "tp_parser_consume_extras", "consume_extras");
        tp_parser_text(c, "(state, &children);\n");
    } else {
        tp_parser_text(c, "    tp_vm_consume_extras(state, &children);\n");
    }
    tp_parser_text(c,
        "    tp_vm_flush_held(state, &children);\n"
        "    tp_vm_link_children(&parser->builder, root, &children);\n"
        "    parser->builder.nodes[root].end_byte = parser->input_length;\n"
        "    if (state->position < parser->input_length) {\n"
        "        tp_diag_error(&parser->diagnostics, \"parse.trailing\",\n"
        "                      \"error: unexpected trailing input\", state->position,\n"
        "                      state->position + 1u, \"unexpected here\");\n"
        "        tp_vm_freeze_tree(parser, root);\n"
        "        return TINYPARSE_SYNTAX_ERROR;\n"
        "    }\n"
        "    return tp_vm_freeze_tree(parser, root);\n"
        "}\n\n");
}

/* ** Whether the start rule has a SHALLOW top-level-item loop the buffer-friendly
** path can suspend at (W17-4). The native generated parser cannot suspend
** mid-stack, so it can only suspend where the C stack is empty: the start rule's
** repeat of top-level items. The recognised shapes are a bare `(repeat ITEM)' as
** the whole start body, or `(seq (repeat ITEM))' / `(seq (repeat ITEM) EOF)' -- the
** common "a document is a sequence of statements/values" form (sexpr's
** `(seq (repeat Form) EOF)', std.json's value sequence, the import/words example).
** On a match it writes the repeat node, its item child, the repeat's min bound, and
** whether a trailing EOF follows, and returns 1; otherwise returns 0 and the
** grammar gets no run_chunk entry (it is parsed whole, as before). */
static int tp_parser_top_level_loop(const tp_ir *body, const tp_ir **out_repeat,
                                    const tp_ir **out_item, uint32_t *out_min,
                                    int *out_has_eof)
{
    const tp_ir *repeat = 0;
    int          has_eof = 0;

    if (body == 0)
        return 0;
    if (body->op == TP_OP_REPEAT) {
        repeat = body;
    } else if (body->op == TP_OP_SEQ && body->child_count >= 1 &&
               body->children[0] != 0 &&
               body->children[0]->op == TP_OP_REPEAT) {
        uint32_t k;
        repeat = body->children[0];
        /* Every child after the leading repeat must be EOF -- anything else means the
        ** start body is not a plain item sequence and the boundary is not shallow. */
        for (k = 1; k < body->child_count; k++) {
            if (body->children[k] == 0 || body->children[k]->op != TP_OP_EOF)
                return 0;
            has_eof = 1;
        }
    } else {
        return 0;
    }
    if (repeat->child_count < 1 || repeat->children[0] == 0)
        return 0;
    /* A bounded repeat (max != 0) is a fixed-count head, not an open item stream;
    ** keep it on the whole-input path. */
    if (repeat->max != 0)
        return 0;
    *out_repeat   = repeat;
    *out_item     = repeat->children[0];
    *out_min      = repeat->min;
    *out_has_eof  = has_eof;
    return 1;
}

/* ** Emit the per-item parse wrapper for the buffer-friendly loop: enters entry 1
** of the shared stackless executor so each item parses without C stack recursion. */
static void tp_parser_emit_top_item_fn(tp_parser_emit *ctx)
{
    tp_parser_cursor *c = ctx->cursor;
    tp_parser_text(c,
        "/* Parse ONE top-level item (the start repeat's child) into `sink'. The\n"
        "** buffer-friendly loop tp_parser_chunk_loop calls this once per item. */\n"
        "static int ");
    tp_parser_name(c, ctx->prefix, "tp_parser_top_item", "top_item");
    tp_parser_text(c,
        "(tp_vm_state *state, tp_vm_sink *sink, uint32_t field, uint32_t alias)\n"
        "{\n"
        "    (void)field; (void)alias;\n"
        "    return ");
    tp_parser_name(c, ctx->prefix, "tp_parser_run_entry", "run_entry");
    tp_parser_text(c, "(state, sink, 1u, 0);\n"
        "}\n\n");
}

/* ** Emit the buffer-friendly driver: initializes state without a lowered VM
** program or depth limit and delegates the top-level item loop to
** tp_parser_chunk_loop with the stackless per-item callback. */
static void tp_parser_emit_chunk_driver(tp_parser_emit *ctx, int has_eof,
                                        uint32_t min)
{
    tp_parser_cursor *c = ctx->cursor;

    tp_parser_text(c, "static tinyparse_result ");
    tp_parser_name(c, ctx->prefix, "tp_execute_parser_chunk", "execute_chunk");
    tp_parser_text(c,
        "(tinyparse_parser *parser)\n"
        "{\n"
        "    tp_vm_state state_storage;\n"
        "    tp_vm_state *state = &state_storage;\n"
        "    tp_vm_state_init(state, parser, 0);\n"
        "    state->memo_threshold = 0xFFFFFFFFu;\n"
        "    state->memo_active    = 0;\n");
    if (ctx->extras_baked) {
        tp_parser_text(c, "    state->extras_match = ");
        tp_parser_name(c, ctx->prefix, "tp_parser_extras_match", "extras_match");
        tp_parser_text(c, ";\n");
    }
    tp_parser_text(c,
        "    state->children_inline = 1;\n"
        "    return tp_parser_chunk_loop(state, ");
    tp_parser_name(c, ctx->prefix, "tp_parser_top_item", "top_item");
    tp_parser_text(c, ", ");
    tp_parser_u32(c, (uint32_t)(has_eof ? 1 : 0));
    tp_parser_text(c, ", ");
    tp_parser_u32(c, min);
    tp_parser_text(c, "u);\n"
        "}\n\n");
}

/* ** Emit the library tail: the callable entries a host links and drives
** in-process, in place of the standalone main(). Always the <prefix>_load and
** <prefix>_run (whole-input) entries; when `has_chunk' the grammar has a shallow
** top-level-item loop, so the buffer-friendly <prefix>_run_chunk is emitted too. */
static void tp_parser_emit_lib_entries(tp_parser_cursor *cursor, const char *prefix,
                                       int has_chunk)
{
    tp_parser_text(cursor,
        "/* Hand out the grammar this parser carries as static tables. Nothing is\n"
        "** loaded, decoded or allocated, and `engine' is only checked: the grammar is\n"
        "** read in place and shared by every engine and thread. The generated\n"
        "** functions navigate the IR of THIS grammar by index, so a host must parse\n"
        "** with the grammar this returns (not a separately loaded copy). */\n"
        "tinyparse_result ");
    tp_parser_name(cursor, prefix, "tp_compiled_parser_load", "load");
    tp_parser_text(cursor,
        "(tinyparse_engine *engine,\n"
        "                                           tinyparse_grammar **out_grammar)\n"
        "{\n"
        "    if (engine == 0 || out_grammar == 0)\n"
        "        return TINYPARSE_INVALID;\n"
        "    *out_grammar = (tinyparse_grammar *)&");
    tp_parser_name(cursor, prefix, "tp_parser_g0", "g0");
    tp_parser_text(cursor, ";\n"
        "    return TINYPARSE_OK;\n"
        "}\n\n");

    tp_parser_text(cursor,
        "/* Run the compiled parser over a parser whose input has already been pushed.\n"
        "** Takes the parser lifecycle's finishing transition (tp_parser_run) with the\n"
        "** generated recursive descent as the executor. A push that failed (a dropped\n"
        "** chunk) is surfaced here rather than letting the run produce a successful-\n"
        "** looking tree over a truncated buffer. */\n"
        "tinyparse_result ");
    tp_parser_name(cursor, prefix, "tp_compiled_parser_run", "run");
    tp_parser_text(cursor,
        "(tinyparse_parser *parser)\n"
        "{\n"
        "    if (parser == 0)\n"
        "        return TINYPARSE_INVALID;\n"
        "    return tp_parser_run(parser, ");
    tp_parser_name(cursor, prefix, "tp_execute_parser", "execute");
    tp_parser_text(cursor, ");\n"
        "}\n");

    if (has_chunk) {
        tp_parser_text(cursor,
            "\n/* Buffer-friendly run (W17-4): drive the parser over a GROWING buffer.\n"
            "** Call it after pushing the bytes available so far, with\n"
            "** parser->input_complete set to 0 while more may still arrive and 1 on the\n"
            "** final chunk. It parses every top-level item that completes within the\n"
            "** buffer; when the cursor reaches the buffer end with input still\n"
            "** incomplete it returns TINYPARSE_MORE without freezing -- append more\n"
            "** bytes and call again, and the parse RESUMES at the next item. On the\n"
            "** final chunk it finalises and the tree is byte-identical to one whole run.\n"
            "** Native recursion cannot suspend mid-stack, so the boundary is the shallow\n"
            "** top-level-item loop only; arbitrary mid-item async push stays the VM's job. */\n"
            "tinyparse_result ");
        tp_parser_name(cursor, prefix, "tp_compiled_parser_run_chunk", "run_chunk");
        tp_parser_text(cursor,
            "(tinyparse_parser *parser)\n"
            "{\n"
            "    if (parser == 0)\n"
            "        return TINYPARSE_INVALID;\n"
            "    return ");
        tp_parser_name(cursor, prefix, "tp_execute_parser_chunk", "execute_chunk");
        tp_parser_text(cursor, "(parser);\n"
            "}\n");
    }
}

/* ** Emit the whole compiled-parser file: banner, includes, embedded packed
** grammar + accessor, the IR-walking body (forward declarations, inject helper,
** scan_/parse_ functions), the outer driver, and -- depending on `lib' -- either a
** standalone main() that loads the grammar, parses stdin and dumps the CST (byte-
** identical to the VM's --dump-tree), or the two callable library entries. */
static void tp_parser_emit_all(tp_parser_cursor *cursor, const char *prefix,
                           const tinyparse_grammar *grammar,
                           tinyparse_string source_name,
                           tinyparse_string start_name,
                           const tp_tables *tables,
                           uint32_t start_symbol,
                           int lib)
{
    tp_parser_emit ctx;
    tp_parser_reach reach;
    ctx.cursor          = cursor;
    ctx.prefix          = prefix;
    ctx.grammar         = grammar;
    ctx.label           = 0;
    ctx.next_pc         = 1u;
    ctx.inject_nodes    = 0;
    ctx.inject_count    = 0;
    ctx.inject_capacity = 0;
    ctx.class_tables          = 0;
    ctx.class_count           = 0;
    ctx.class_capacity        = 0;
    ctx.choice_masks          = 0;
    ctx.choice_mask_count     = 0;
    ctx.choice_mask_capacity  = 0;
    ctx.choice_tables         = 0;
    ctx.choice_table_count    = 0;
    ctx.choice_table_capacity = 0;
    ctx.ladders               = 0;
    ctx.ladder_count          = 0;
    ctx.extras_baked          = 0;
    ctx.extras_fast           = 0;
    ctx.space_fast_class_id   = TP_NO_INDEX;
    ctx.space_rest_class_id   = TP_NO_INDEX;
    ctx.space_rest_closed     = 0;
    ctx.at_rule_root          = 0;
    {
        uint32_t sb;
        for (sb = 0; sb < 256u; sb++)
            ctx.space_fast_bytes[sb] = 0;
    }
    ctx.chunk_loop      = 0;
    ctx.chunk_has_eof   = 0;
    ctx.chunk_min       = 0;
    ctx.uses_recover = 0;
    {
        uint32_t ri;
        ctx.uses_slots = 0;
        for (ri = 0; ri < grammar->rule_count; ri++)
            if (grammar->rules[ri].slot_count > 0) { ctx.uses_slots = 1; break; }
    }

    tp_parser_text(cursor,
        "/*\n"
        "** Generated by tinyparse c --parser -- do not edit.\n"
        "**\n"
        "** A stackless single-switch ISO C11 parser generated from the grammar IR:\n"
        "** rule calls push frames onto an explicit segmented stack (zero C stack\n"
        "** recursion, no artificial depth limit) and build the same arena CST as the\n"
        "** tinyparse bytecode VM. Build it with the tinyparse library:\n"
        "**\n");
    if (lib) {
        tp_parser_text(cursor,
        "**   cc -std=c11 -O2 -c this.c   (then link with libtinyparse)\n"
        "**\n"
        "** This is the LIBRARY shape: no main(), no stdin/dump. It exposes two\n"
        "** entries -- ");
        tp_parser_name(cursor, prefix, "tp_compiled_parser_load", "load");
        tp_parser_text(cursor,
        "(engine, &grammar) hands out the grammar,\n"
        "** static tables read in place; ");
        tp_parser_name(cursor, prefix, "tp_compiled_parser_run", "run");
        tp_parser_text(cursor,
        "(parser) runs the generated stackless parser.\n"
        "**\n");
    }
    else
        tp_parser_text(cursor,
        "**   cc -std=c11 -O2 this.c -ltinyparse -lax -o parser\n"
        "**\n"
        "** then feed input on stdin; it prints a pre-order dump of the CST.\n"
        "**\n");
    tp_parser_text(cursor,
        "** Source grammar: ");
    tp_parser_slice(cursor, source_name);
    tp_parser_text(cursor, "\n** Start rule:     ");
    tp_parser_slice(cursor, start_name);
    tp_parser_text(cursor, "\n*/\n");

    tp_parser_text(cursor,
        "#include \"tinyparse.h\"\n"
        "#include \"internal.h\"\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n\n");

    /* Static grammar metadata: minimal (names + extras only) when the generated
    ** stackless parser never reads IR nodes, rules, tokens, or lex_goals at run
    ** time; full frozen tables otherwise. */
    if (tables != 0)
        tp_tables_emit(cursor, prefix, tables);
    else
        tp_tables_emit_minimal(cursor, prefix, grammar);

    /* The IR-walking body, then the outer driver. The body's pre-pass registers the
    ** inject region indices; the driver walks the start body inline and looks them up. */
    tp_parser_emit_body(&ctx, start_symbol, &reach);
    tp_parser_emit_driver(&ctx, start_symbol);
    (void)reach;

    /* W17-4: when the start rule is a shallow top-level-item loop, emit the
    ** buffer-friendly per-item wrapper + chunk driver. */
    if (ctx.chunk_loop) {
        tp_parser_emit_top_item_fn(&ctx);
        tp_parser_emit_chunk_driver(&ctx, ctx.chunk_has_eof, ctx.chunk_min);
    }

    if (lib) {
        tp_parser_emit_lib_entries(cursor, prefix, ctx.chunk_loop);
        return;
    }

    /* main(): open engine, load grammar, parse stdin via tp_execute_parser, dump. */
    tp_parser_text(cursor,
        "/* A generous parse arena. It is a BSS array, so the pages it does not touch\n"
        "** cost nothing (lazy-allocated by the OS); a deeply nested input grows its\n"
        "** frames and CST into it while using O(1) C stack space. */\n"
        "static unsigned char tp_parser_grant[((size_t)1024u * 1024u * 1024u)];\n\n"
        "/* A source line index, identical to the CLI's dump_line_index: the byte\n"
        "** offset each line begins at, so a node byte offset converts to a 0-based\n"
        "** (line, column) without rescanning the source per node. */\n"
        "typedef struct { uint32_t *starts; uint32_t count;\n"
        "                 const unsigned char *src; uint32_t src_len; } tp_parser_lines;\n"
        "static void tp_parser_lines_build(tp_parser_lines *ix,\n"
        "                                  const unsigned char *src, uint32_t len)\n"
        "{\n"
        "    uint32_t i, lines = 1;\n"
        "    ix->src = src; ix->src_len = len; ix->starts = NULL; ix->count = 0;\n"
        "    for (i = 0; i < len; i++) if (src[i] == '\\n') lines++;\n"
        "    ix->starts = (uint32_t *)malloc(lines * sizeof *ix->starts);\n"
        "    if (ix->starts == NULL) return;\n"
        "    ix->starts[0] = 0; ix->count = 1;\n"
        "    for (i = 0; i < len; i++) if (src[i] == '\\n') ix->starts[ix->count++] = i + 1;\n"
        "}\n"
        "static void tp_parser_line_col(const tp_parser_lines *ix, uint32_t byte,\n"
        "                               uint32_t *ol, uint32_t *oc)\n"
        "{\n"
        "    if (byte > ix->src_len) byte = ix->src_len;\n"
        "    if (ix->starts == NULL) {\n"
        "        uint32_t i, line = 0, ls = 0;\n"
        "        for (i = 0; i < byte; i++) if (ix->src[i] == '\\n') { line++; ls = i + 1; }\n"
        "        *ol = line; *oc = byte - ls; return;\n"
        "    }\n"
        "    {\n"
        "        uint32_t lo = 0, hi = ix->count - 1, line = 0;\n"
        "        while (lo <= hi) {\n"
        "            uint32_t mid = lo + (hi - lo) / 2;\n"
        "            if (ix->starts[mid] <= byte) { line = mid; lo = mid + 1; }\n"
        "            else { if (mid == 0) break; hi = mid - 1; }\n"
        "        }\n"
        "        *ol = line; *oc = byte - ix->starts[line];\n"
        "    }\n"
        "}\n\n"
        "/* Print one node (indented by its depth), byte-identical to the CLI dump,\n"
        "** including the `[s-e] [l,c]-[l,c]' span. */\n"
        "static void tp_parser_dump_node(const tinyparse_tree *tree,\n"
        "                                tinyparse_tree_cursor *cursor,\n"
        "                                const tp_parser_lines *ix)\n"
        "{\n"
        "    uint32_t depth = tinyparse_tree_cursor_depth(cursor);\n"
        "    uint32_t i;\n"
        "    tinyparse_symbol kind  = tinyparse_tree_cursor_kind(cursor);\n"
        "    tinyparse_symbol field = tinyparse_tree_cursor_field(cursor);\n"
        "    uint32_t flags = tinyparse_tree_cursor_flags(cursor);\n"
        "    tinyparse_string kn = tinyparse_tree_symbol_name(tree, kind);\n"
        "    for (i = 0; i < depth; i++) fputs(\"  \", stdout);\n"
        "    if (flags & TINYPARSE_NODE_MISSING) fputs(\"MISSING \", stdout);\n"
        "    if (field.id != TINYPARSE_NO_FIELD) {\n"
        "        tinyparse_string fn = tinyparse_tree_symbol_name(tree, field);\n"
        "        printf(\"%.*s: \", (int)fn.length, (const char *)fn.pointer);\n"
        "    }\n"
        "    printf(\"%.*s\", (int)kn.length, (const char *)kn.pointer);\n"
        "    {\n"
        "        uint32_t lang = tp_tree_cursor_language_tag(cursor);\n"
        "        if (lang != TP_NO_SYMBOL) {\n"
        "            tinyparse_symbol ls; tinyparse_string ln;\n"
        "            ls.id = lang; ln = tinyparse_tree_symbol_name(tree, ls);\n"
        "            if (ln.length > 0)\n"
        "                printf(\" [%.*s]\", (int)ln.length, (const char *)ln.pointer);\n"
        "        }\n"
        "    }\n"
        "    {\n"
        "        uint32_t sb = tinyparse_tree_cursor_start_byte(cursor);\n"
        "        uint32_t eb = tinyparse_tree_cursor_end_byte(cursor);\n"
        "        uint32_t sl, sc, el, ec;\n"
        "        tp_parser_line_col(ix, sb, &sl, &sc);\n"
        "        tp_parser_line_col(ix, eb, &el, &ec);\n"
        "        printf(\" [%u-%u] [%u,%u]-[%u,%u]\", sb, eb, sl, sc, el, ec);\n"
        "    }\n"
        "    printf(\"\\n\");\n"
        "}\n\n");
    /* Two calls, not one: ISO C caps a string literal at 4095 bytes. */
    tp_parser_text(cursor,
        "/* Pre-order dump of the subtree under `cursor', ITERATIVELY (cursor-driven,\n"
        "** no C recursion) so a pathologically deep tree cannot overflow the C stack\n"
        "** here either. Output byte-identical to the CLI's recursive dump. */\n"
        "static void tp_parser_dump(const tinyparse_tree *tree,\n"
        "                       tinyparse_tree_cursor *cursor,\n"
        "                       const tp_parser_lines *ix)\n"
        "{\n"
        "    for (;;) {\n"
        "        tp_parser_dump_node(tree, cursor, ix);\n"
        "        if (tinyparse_tree_cursor_goto_first_child(cursor))\n"
        "            continue;\n"
        "        for (;;) {\n"
        "            if (tinyparse_tree_cursor_goto_next_sibling(cursor))\n"
        "                break;\n"
        "            if (!tinyparse_tree_cursor_goto_parent(cursor))\n"
        "                return;\n"
        "        }\n"
        "    }\n"
        "}\n\n");

    tp_parser_text(cursor,
        "static void tp_parser_diag(const tinyparse_diagnostic *diag)\n"
        "{\n"
        "    fprintf(stderr, \"%.*s\", (int)diag->message.length,\n"
        "            (const char *)diag->message.pointer);\n"
        "    if (diag->code.length > 0)\n"
        "        fprintf(stderr, \" [%.*s]\", (int)diag->code.length,\n"
        "                (const char *)diag->code.pointer);\n"
        "    fputc('\\n', stderr);\n"
        "    if (diag->label_count > 0)\n"
        "        fprintf(stderr, \"  --> bytes %u-%u\\n\", (unsigned)diag->labels[0].start_byte,\n"
        "                (unsigned)diag->labels[0].end_byte);\n"
        "    if (diag->help.length > 0)\n"
        "        fprintf(stderr, \"  help: %.*s\\n\", (int)diag->help.length,\n"
        "                (const char *)diag->help.pointer);\n"
        "}\n\n");

    tp_parser_text(cursor,
        "int main(void)\n"
        "{\n"
        "    tinyparse_configuration cfg;\n"
        "    tinyparse_engine  *engine;\n"
        "    tinyparse_grammar *grammar = NULL;\n"
        "    tinyparse_parser  *parser  = NULL;\n"
        "    tinyparse_string   empty;\n"
        "    tinyparse_result   result;\n"
        "    const tinyparse_tree  *tree;\n"
        "    tinyparse_tree_cursor *cursor = NULL;\n"
        "    unsigned char *input = NULL;\n"
        "    size_t length = 0, capacity = 0;\n"
        "    uint32_t count, d; int had_error = 0;\n"
        "    cfg.memory.base = tp_parser_grant;\n"
        "    cfg.memory.size = ((size_t)1024u * 1024u * 1024u);\n"
        "    cfg.memory.grow = NULL; cfg.memory.user = NULL;\n"
        "    cfg.memory.chunk_minimum = 0; cfg.flags = 0;\n"
        "    engine = tinyparse_open(cfg);\n"
        "    if (engine == NULL) { fputs(\"out of memory\\n\", stderr); return 1; }\n"
        "    grammar = (tinyparse_grammar *)&");
    tp_parser_name(cursor, prefix, "tp_parser_g0", "g0");
    tp_parser_text(cursor, ";\n"
        "    empty.pointer = NULL; empty.length = 0;\n"
        "    if (tinyparse_parser_new(engine, grammar, empty, &parser)\n"
        "            != TINYPARSE_OK || parser == NULL) {\n"
        "        tinyparse_string f = tinyparse_fault(engine);\n"
        "        fprintf(stderr, \"error: %.*s\\n\", (int)f.length, (const char *)f.pointer);\n"
        "        return 1;\n"
        "    }\n"
        "    for (;;) {\n"
        "        size_t got;\n"
        "        if (length + 65536 > capacity) {\n"
        "            size_t nc = capacity == 0 ? 65536 : capacity * 2;\n"
        "            unsigned char *grown = realloc(input, nc);\n"
        "            if (grown == NULL) { free(input); return 1; }\n"
        "            input = grown; capacity = nc;\n"
        "        }\n"
        "        got = fread(input + length, 1, 65536, stdin);\n"
        "        length += got;\n"
        "        if (got < 65536) break;\n"
        "    }\n"
        "    {\n"
        "        tinyparse_string bytes;\n"
        "        bytes.pointer = input; bytes.length = (uint32_t)length;\n"
        "        tinyparse_push(parser, bytes);\n"
        "    }\n"
        "    result = tp_parser_run(parser, ");
    tp_parser_name(cursor, prefix, "tp_execute_parser", "execute");
    tp_parser_text(cursor, ");\n"
        "    if (result == TINYPARSE_OUT_OF_MEMORY) {\n"
        "        fprintf(stderr, \"error: out of memory\\n\");\n"
        "        free(input);\n"
        "        return 2;\n"
        "    }\n"
        "    if (result == TINYPARSE_SYNTAX_ERROR || result == TINYPARSE_ERROR) {\n"
        "        count = tinyparse_parser_diagnostic_count(parser);\n"
        "        if (count == 0) fprintf(stderr, \"error: parse failed\\n\");\n"
        "        for (d = 0; d < count; d++) {\n"
        "            const tinyparse_diagnostic *diag =\n"
        "                tinyparse_parser_diagnostic(parser, d);\n"
        "            if (diag != NULL) tp_parser_diag(diag);\n"
        "        }\n"
        "        free(input);\n"
        "        return 1;\n"
        "    }\n"
        "    tree = tinyparse_parser_tree(parser);\n"
        "    if (tree != NULL &&\n"
        "        tinyparse_tree_cursor_new(tree, &cursor) == TINYPARSE_OK) {\n"
        "        tp_parser_lines ix;\n"
        "        tp_parser_lines_build(&ix, input, (uint32_t)length);\n"
        "        tp_parser_dump(tree, cursor, &ix);\n"
        "        free(ix.starts);\n"
        "        tinyparse_tree_cursor_free(cursor);\n"
        "    }\n"
        "    count = tinyparse_parser_diagnostic_count(parser);\n"
        "    for (d = 0; d < count; d++) {\n"
        "        const tinyparse_diagnostic *diag =\n"
        "            tinyparse_parser_diagnostic(parser, d);\n"
        "        if (diag == NULL) continue;\n"
        "        tp_parser_diag(diag);\n"
        "        if (diag->severity == TINYPARSE_SEVERITY_ERROR) had_error = 1;\n"
        "    }\n"
        "    free(input);\n"
        "    return had_error ? 1 : 0;\n"
        "}\n");
}

/* ** Emit compiled-parser C source for a compiled grammar into the engine arena,
** in two passes (measure, then fill). Returns the bytes through out_source. The
** caller (tinyparse_emit_c, behind TINYPARSE_EMIT_PARSER) does the file IO. */
/* ** Derive the DEFAULT symbol prefix from a grammar's captured name (W17-3),
** returning a NUL-terminated C identifier allocated from the grammar arena, or
** NULL when the grammar has no usable name (so the caller keeps the historical
** default symbol names). The grammar name is sanitized exactly like tp_parser_slug:
** every byte outside [A-Za-z0-9_] becomes `_', and a leading digit is prefixed with
** `s', so any grammar name yields a legal identifier. An empty name yields NULL. */
static const char *tp_parser_default_prefix(const tinyparse_grammar *grammar)
{
    tinyparse_string name;
    char              *buffer;
    uint32_t           i;
    uint32_t           length;
    uint32_t           extra;

    if (grammar->name_symbol == TP_NO_SYMBOL)
        return 0;
    name = tp_intern_name(&grammar->interner, grammar->name_symbol);
    if (name.length == 0)
        return 0;

    /* A leading digit needs one extra `s' byte; size the buffer for that plus the
    ** terminating NUL. */
    extra  = (name.pointer[0] >= '0' && name.pointer[0] <= '9') ? 1u : 0u;
    buffer = (char *)tp_alloc(grammar->arena, name.length + extra + 1u);
    if (buffer == 0)
        return 0;

    length = 0;
    for (i = 0; i < name.length; i++) {
        char c  = (char)name.pointer[i];
        int  ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_';
        if (i == 0 && c >= '0' && c <= '9')
            buffer[length++] = 's';
        buffer[length++] = ok ? c : '_';
    }
    buffer[length] = '\0';
    return buffer;
}

/* ** Whether an IR subtree emits any runtime reference to `state->grammar->rules',
** `state->grammar->tokens', or a `tp_ir *' (recovery, injection, unbaked literal,
** byte-level pattern, or unbaked rule-level NOT guard). */
static int tp_parser_ir_needs_tables(const tinyparse_grammar *grammar, const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    switch (ir->op) {
    case TP_OP_RECOVER:
    case TP_OP_INJECT:
    case TP_OP_ANY:
    case TP_OP_CLASS:
    case TP_OP_CLASS_NAME:
    case TP_OP_NOT_KEYWORD:
        return 1;
    case TP_OP_LITERAL:
        return ir->text.length == 0 || !tp_parser_can_bake(ir);
    case TP_OP_NOT:
        if (ir->child_count == 2 && tp_parser_subtree_has_ref(ir->children[1])) {
            const tp_ir *guard = ir->children[0];
            int is_token = guard != 0 && guard->op == TP_OP_REF &&
                           tp_parser_is_token(grammar, guard->symbol);
            uint32_t ti;
            if (!is_token || tp_parser_has_goal_trigger(grammar, guard->symbol))
                return 1;
            ti = tp_parser_token_index(grammar, guard->symbol);
            if (ti == TP_NO_INDEX || !tp_parser_can_bake(grammar->tokens[ti].pattern))
                return 1;
            return tp_parser_ir_needs_tables(grammar, ir->children[1]);
        }
        return 1;
    default:
        for (i = 0; i < ir->child_count; i++)
            if (tp_parser_ir_needs_tables(grammar, ir->children[i]))
                return 1;
        return 0;
    }
}

/* ** Whether the generated parser for `(grammar, start_symbol)' needs full static
** grammar tables (IR, rules, tokens, lex_goals, vm_program) at runtime, or only
** minimal metadata (interner, extras, extras_lead, start_symbol, name_symbol). */
static int tp_parser_needs_full_tables(const tinyparse_grammar *grammar,
                                       uint32_t start_symbol)
{
    tp_parser_reach reach;
    uint32_t cap = grammar->rule_count + grammar->token_count + 1u;
    uint32_t start_index = tp_parser_rule_index(grammar, start_symbol);
    uint32_t i;

    if (grammar->param_goal_count > 0)
        return 1;
    for (i = 0; i < grammar->extra_count; i++) {
        uint32_t ti = tp_parser_token_index(grammar, grammar->extras[i].token_symbol);
        if (ti == TP_NO_INDEX || !tp_parser_can_bake(grammar->tokens[ti].pattern))
            return 1;
    }

    reach.rule_symbols  = (uint32_t *)tp_alloc(grammar->arena, cap * sizeof(uint32_t));
    reach.token_symbols = (uint32_t *)tp_alloc(grammar->arena, cap * sizeof(uint32_t));
    reach.rule_count    = 0;
    reach.token_count   = 0;
    reach.grammar       = grammar;
    if (reach.rule_symbols == 0 || reach.token_symbols == 0)
        return 1;

    if (start_index != TP_NO_INDEX)
        tp_parser_reach_ir(&reach, grammar->rules[start_index].body);

    for (i = 0; i < reach.token_count; i++) {
        uint32_t sym = reach.token_symbols[i];
        uint32_t ti = tp_parser_token_index(grammar, sym);
        uint32_t g;
        if (ti == TP_NO_INDEX || !tp_parser_can_bake(grammar->tokens[ti].pattern))
            return 1;
        for (g = 0; g < grammar->lex_goal_count; g++) {
            const tp_lex_goal *lg = &grammar->lex_goals[g];
            uint32_t target_index;
            if (lg->trigger_symbol != sym)
                continue;
            if (!tp_parser_can_bake_goal_redirect(grammar, g))
                return 1;
            target_index = tp_parser_token_index(grammar, lg->target_symbol);
            if (target_index == TP_NO_INDEX ||
                !tp_parser_can_bake(grammar->tokens[target_index].pattern))
                return 1;
        }
    }

    if (start_index != TP_NO_INDEX &&
        tp_parser_ir_needs_tables(grammar, grammar->rules[start_index].body))
        return 1;
    for (i = 0; i < reach.rule_count; i++) {
        uint32_t ri = tp_parser_rule_index(grammar, reach.rule_symbols[i]);
        if (ri != TP_NO_INDEX && reach.rule_symbols[i] != start_symbol &&
            tp_parser_ir_needs_tables(grammar, grammar->rules[ri].body))
            return 1;
    }
    return 0;
}

tinyparse_result tp_emit_parser(tinyparse_engine *engine,
                              const tinyparse_grammar *grammar,
                              int lib,
                              tinyparse_string *out_source)
{
    tp_parser_cursor   measure;
    tp_parser_cursor   emit;
    tinyparse_string packed;
    tinyparse_grammar *loaded = 0;
    tp_tables         *tables = 0;
    tinyparse_string source_name;
    tinyparse_string start_name;
    tinyparse_result result;
    char              *buffer;
    const char        *prefix;

    if (out_source != 0) { out_source->pointer = 0; out_source->length = 0; }
    if (engine == 0 || grammar == 0 || out_source == 0)
        return TINYPARSE_INVALID;

    /* Resolve the symbol prefix. An explicit --name (engine->emit_parser_prefix)
    ** always wins. With no --name, default the prefix from the grammar's own name
    ** (W17-3): "json" -> json_..., "javascript" -> javascript_..., so two parsers
    ** compiled from differently named grammars carry disjoint symbols and nest/coexist
    ** in one binary with no flag. A grammar with no captured name (e.g. an old binary
    ** .tpg) falls back to the historical default symbol names (prefix NULL), keeping
    ** every legacy caller byte-for-byte unchanged. */
    prefix = engine->emit_parser_prefix;
    if (prefix != 0 && prefix[0] == '\0')
        prefix = 0;
    if (prefix == 0)
        prefix = tp_parser_default_prefix(grammar);

    /* Round-trip the compiled grammar through its packed image and freeze caches
    ** (choice_first, extras_lead, etc.) so emission sees the exact runtime layout.
    ** Full static tables are only built when the generated code reads IR/rules/
    ** tokens/lex_goals at runtime; otherwise tp_tables_emit_minimal writes only
    ** the symbol interner and extras metadata. */
    result = tinyparse_grammar_serialize(grammar, &packed);
    if (result == TINYPARSE_OK) {
        tinyparse_source image;
        image.name.pointer  = 0;
        image.name.length   = 0;
        image.bytes         = packed;
        result = tinyparse_load_binary_grammar(engine, image, &loaded);
    }
    if (result == TINYPARSE_OK)
        result = tp_grammar_freeze(engine, loaded);
    if (result == TINYPARSE_OK &&
        tp_parser_needs_full_tables(loaded, loaded->start_symbol))
        result = tp_tables_build(engine, loaded, &tables);
    if (result != TINYPARSE_OK)
        return result;

    source_name = tp_text("grammar");
    if (loaded->start_symbol == TP_NO_SYMBOL)
        start_name = tp_text("");
    else
        start_name = tp_intern_name(&loaded->interner, loaded->start_symbol);

    measure.bytes = 0; measure.length = 0;
    tp_parser_emit_all(&measure, prefix, loaded, source_name, start_name, tables,
                       loaded->start_symbol, lib);

    buffer = (char *)tp_alloc(grammar->arena, measure.length);
    if (buffer == 0)
        return TINYPARSE_OUT_OF_MEMORY;

    emit.bytes = buffer; emit.length = 0;
    tp_parser_emit_all(&emit, prefix, loaded, source_name, start_name, tables,
                       loaded->start_symbol, lib);

    out_source->pointer = (const uint8_t *)buffer;
    out_source->length  = emit.length;
    return TINYPARSE_OK;
}
