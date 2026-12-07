/*
** plan.c -- Tier 1 shared grammar analyses and plans.
**
** Computes target-independent grammar, extras, choice, tail-call, precedence-
** ladder, and lexer plans once from tinyparse_grammar so the runtime VM
** (vm.c / vmcompile.c / token.c), the generated C parser (emitparser.c), and
** future zero-FFI backends consume the same decisions without duplicating
** analyses.
**
** Freestanding C11: includes only internal.h, allocates from the supplied
** arena, and defines no writable static state.
*/
#include "internal.h"

/* ** Unwrap single-child SEQ wrappers around an IR node. */
const tp_ir *tp_plan_unwrap_single_seq(const tp_ir *ir)
{
    while (ir != 0 && ir->op == TP_OP_SEQ && ir->child_count == 1u)
        ir = ir->children[0];
    return ir;
}

/* ** Count set bits in a 32-byte (256-bit) byte mask; when single_byte is
** non-NULL and count == 1, store that single byte value. */
uint32_t tp_plan_mask_popcount(const uint8_t *bits, uint32_t *single_byte)
{
    uint32_t count = 0;
    uint32_t found = 0;
    uint32_t byte;
    for (byte = 0; byte < 256u; byte++) {
        if (((bits[byte >> 3] >> (byte & 7)) & 1u) != 0u) {
            found = byte;
            count++;
        }
    }
    if (count == 1u && single_byte != 0)
        *single_byte = found;
    return count;
}

/* ** True when no byte present in 32-byte bitset `mask' is set in 256-byte
** table `bytes256'. */
int tp_plan_mask_disjoint_bytes(const uint8_t *mask, const uint8_t *bytes256)
{
    uint32_t byte;
    if (mask == 0 || bytes256 == 0)
        return 0;
    for (byte = 0; byte < 256u; byte++) {
        if (bytes256[byte] && ((mask[byte >> 3] >> (byte & 7)) & 1u) != 0u)
            return 0;
    }
    return 1;
}

/* ** Split a lexical TP_OP_CHOICE into its leading single-byte alternatives
** (TP_OP_CLASS or 1-byte TP_OP_LITERAL, merged into fast_bytes[256]) and the
** remaining alternatives (with their union FIRST table in rest_bytes[256] when
** every remaining alternative has a closed first_byte_set). */
void tp_plan_split_lex_choice(const tp_ir *ir, tp_lex_choice_split *out)
{
    uint32_t byte;
    uint32_t index;
    out->lead_count  = 0;
    out->rest_closed = 1;
    for (byte = 0; byte < 256u; byte++) {
        out->fast_bytes[byte] = 0;
        out->rest_bytes[byte] = 0;
    }
    if (ir == 0 || ir->op != TP_OP_CHOICE) {
        out->rest_closed = 0;
        return;
    }
    for (index = 0; index < ir->child_count; index++) {
        const tp_ir *alt = tp_plan_unwrap_single_seq(ir->children[index]);
        if (alt != 0 && alt->op == TP_OP_CLASS) {
            for (byte = 0; byte < 256u; byte++) {
                int present = ((alt->cls.bits[byte >> 3] >> (byte & 7)) & 1) ? 1 : 0;
                if (alt->cls.negated)
                    present = !present;
                if (present)
                    out->fast_bytes[byte] = 1;
            }
            out->lead_count++;
        } else if (alt != 0 && alt->op == TP_OP_LITERAL && alt->text.length == 1u) {
            out->fast_bytes[alt->text.pointer[0]] = 1;
            out->lead_count++;
        } else {
            break;
        }
    }
    for (index = out->lead_count; index < ir->child_count; index++) {
        const tp_ir *alt = tp_plan_unwrap_single_seq(ir->children[index]);
        if (alt == 0 || !alt->first_byte_state || alt->first_byte_any) {
            out->rest_closed = 0;
            return;
        }
        for (byte = 0; byte < 256u; byte++) {
            if (((alt->first_byte_set[byte >> 3] >> (byte & 7)) & 1u) != 0u)
                out->rest_bytes[byte] = 1;
        }
    }
}

/* ** Find the index of `symbol' in `grammar->rules[]', or TP_NO_INDEX. */
static uint32_t tp_plan_rule_index(const tinyparse_grammar *grammar,
                                   uint32_t symbol)
{
    uint32_t index;
    for (index = 0; index < grammar->rule_count; index++)
        if (grammar->rules[index].symbol == symbol)
            return index;
    return TP_NO_INDEX;
}

/* ** Unwrap FIELD/ALIAS decorators around a direct rule TP_OP_REF. Returns 1
** when `ir' is a direct rule call (eligible for zero-save 1-bit CHOICE
** dispatch, pre-enter tail-call dispatch, or ladder head detection). */
int tp_plan_unwrap_rule_call(const tinyparse_grammar *grammar,
                             const tp_ir *ir,
                             tp_rule_target *out)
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
    if (ir == 0 || ir->op != TP_OP_REF ||
        tp_plan_rule_index(grammar, ir->symbol) == TP_NO_INDEX)
        return 0;
    out->symbol = ir->symbol;
    return 1;
}

/* ** Build the 256-entry O(1) bitmask dispatch plan for an ordered choice of
** `count' alternatives (1..64). Each alternative's `choice_first_*' cache must
** already be populated if closed; open/uncached alternatives set their bit in
** every byte entry and in `eof_mask'. */
void tp_plan_build_choice(tp_ir *const *alts, uint32_t count,
                          tp_choice_plan *out)
{
    uint32_t byte;
    uint32_t index;
    out->width      = (uint8_t)(count <= 8u ? 1u : count <= 16u ? 2u :
                                count <= 32u ? 4u : 8u);
    out->eof_mask   = 0ULL;
    out->used_mask  = 0ULL;
    out->multi_mask = 0ULL;
    for (byte = 0; byte < 256u; byte++)
        out->entries[byte] = 0ULL;
    if (count == 0u || count > 64u)
        return;
    for (index = 0; index < count; index++) {
        uint64_t bit = 1ULL << index;
        const tp_ir *child = alts[index];
        if (child == 0 || !child->choice_first_state || child->choice_first_open) {
            out->eof_mask |= bit;
            for (byte = 0; byte < 256u; byte++)
                out->entries[byte] |= bit;
        } else {
            uint32_t bi;
            for (bi = 0; bi < 32u; bi++) {
                uint8_t bits = child->choice_first_set[bi];
                if (bits == 0)
                    continue;
                for (byte = 0; byte < 8u; byte++)
                    if ((bits & (uint8_t)(1u << byte)) != 0u)
                        out->entries[(bi << 3) | byte] |= bit;
            }
        }
    }
    out->used_mask |= out->eof_mask;
    if ((out->eof_mask & (out->eof_mask - 1ULL)) != 0ULL)
        out->multi_mask |= out->eof_mask;
    for (byte = 0; byte < 256u; byte++) {
        uint64_t mask = out->entries[byte];
        out->used_mask |= mask;
        if ((mask & (mask - 1ULL)) != 0ULL)
            out->multi_mask |= mask;
    }
}

/* ** Find the index of `symbol' in `grammar->tokens[]', or TP_NO_INDEX. */
static uint32_t tp_plan_token_index(const tinyparse_grammar *grammar,
                                    uint32_t symbol)
{
    uint32_t index;
    if (grammar->token_index != 0 && symbol < grammar->token_index_size) {
        const tp_token_def *tok = grammar->token_index[symbol];
        return tok != 0 ? (uint32_t)(tok - grammar->tokens) : TP_NO_INDEX;
    }
    for (index = 0; index < grammar->token_count; index++)
        if (grammar->tokens[index].symbol == symbol)
            return index;
    return TP_NO_INDEX;
}

/* ** True when an IR subtree contains TP_OP_RECOVER. */
static int tp_plan_ir_has_recover(const tp_ir *ir)
{
    uint32_t index;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_RECOVER)
        return 1;
    for (index = 0; index < ir->child_count; index++)
        if (tp_plan_ir_has_recover(ir->children[index]))
            return 1;
    return 0;
}

/* ** Extract a leading 2-byte literal prefix from a token pattern, if present
** (e.g. "//", block-comment opener, "<!--", "-->"). */
static int tp_plan_extra_prefix2(const tp_ir *ir, uint8_t out[2])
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

/* ** Populate first_byte caches along a lexical choice's children when the
** grammar is mutable (arena != NULL), so split_lex_choice sees closed FIRST
** sets for VM grammars too. */
static void tp_plan_ensure_lex_choice_first(const tinyparse_grammar *grammar,
                                            const tp_ir *choice)
{
    uint32_t index;
    if (grammar->arena == 0 || choice == 0 || choice->op != TP_OP_CHOICE)
        return;
    for (index = 0; index < choice->child_count; index++) {
        tp_ir *alt = (tp_ir *)tp_plan_unwrap_single_seq(choice->children[index]);
        if (alt != 0 && alt->first_byte_state == 0)
            tp_ir_cache_first_bytes(alt);
    }
}

/* ** Build the shared extras execution plan from `spec.grammar' into `out',
** allocating the entry array from `arena'. Returns 1 on success, 0 on OOM. */
int tp_plan_build_extras(tp_arena *arena, tp_extras_plan_spec spec,
                         tp_extras_plan *out)
{
    const tinyparse_grammar *grammar = spec.grammar;
    uint32_t byte;
    uint32_t index;
    int uses_recover = spec.uses_recover;
    int uses_slots   = spec.uses_slots;
    int has_error_extra = 0;

    out->entries            = 0;
    out->count              = 0;
    out->lead_closed        = 0;
    out->fast_peek_eligible = 0;
    out->has_space_fast     = 0;
    out->space_rest_closed  = 0;
    out->has_space_rest     = 0;
    for (byte = 0; byte < 32u; byte++)
        out->lead_bits[byte] = 0;
    for (byte = 0; byte < 256u; byte++) {
        out->space_fast_bytes[byte] = 0;
        out->space_rest_bytes[byte] = 0;
    }
    if (grammar == 0 || grammar->extra_count == 0)
        return 1;

    if (uses_recover < 0) {
        uses_recover = 0;
        for (index = 0; index < grammar->rule_count; index++) {
            if (tp_plan_ir_has_recover(grammar->rules[index].body)) {
                uses_recover = 1;
                break;
            }
        }
    }
    if (uses_slots < 0) {
        uses_slots = 0;
        for (index = 0; index < grammar->rule_count; index++) {
            if (grammar->rules[index].slot_count > 0) {
                uses_slots = 1;
                break;
            }
        }
    }

    if (grammar->extras_lead_state && !grammar->extras_lead_open) {
        out->lead_closed = 1;
        for (byte = 0; byte < 32u; byte++)
            out->lead_bits[byte] = grammar->extras_lead[byte];
    }

    out->entries = (tp_extra_entry_plan *)tp_alloc(
        arena, grammar->extra_count * sizeof *out->entries);
    if (out->entries == 0)
        return 0;
    out->count = grammar->extra_count;

    for (index = 0; index < grammar->extra_count; index++) {
        tp_extra_entry_plan *entry = &out->entries[index];
        uint32_t symbol = grammar->extras[index].token_symbol;
        uint32_t token_index = tp_plan_token_index(grammar, symbol);
        tp_ir *pattern = (token_index != TP_NO_INDEX)
            ? grammar->tokens[token_index].pattern : 0;

        entry->token_index    = token_index;
        entry->token_symbol   = symbol;
        entry->policy         = (uint8_t)grammar->extras[index].policy;
        entry->attach         = (uint8_t)grammar->extras[index].attach;
        entry->has_prefix2    = 0;
        entry->prefix2[0]     = 0;
        entry->prefix2[1]     = 0;
        entry->has_first_mask = 0;
        entry->single_byte    = 0;
        entry->first_popcount = 0;
        for (byte = 0; byte < 32u; byte++)
            entry->first_mask[byte] = 0;

        if (grammar->extras[index].policy == TP_EXTRA_ERROR)
            has_error_extra = 1;

        if (pattern != 0) {
            if (pattern->first_byte_state == 0 && grammar->arena != 0)
                tp_ir_cache_first_bytes(pattern);
            if (tp_plan_extra_prefix2(pattern, entry->prefix2))
                entry->has_prefix2 = 1;
            if (pattern->first_byte_state != 0 && !pattern->first_byte_any) {
                uint32_t single = 0;
                uint32_t pop = tp_plan_mask_popcount(pattern->first_byte_set, &single);
                if (pop > 0u) {
                    entry->has_first_mask = 1;
                    entry->first_popcount = pop;
                    entry->single_byte    = (uint8_t)single;
                    for (byte = 0; byte < 32u; byte++)
                        entry->first_mask[byte] = pattern->first_byte_set[byte];
                }
            }
        }
    }

    /* Analyze extras[0] for pure single-byte leading-class whitespace loop
    ** and fast_peek eligibility. Guarded by !uses_recover && !uses_slots &&
    ** !has_error_extra so fast_peek never suppresses recover, slots, or
    ** TP_EXTRA_ERROR diagnostics. */
    if (out->lead_closed && !uses_recover && !uses_slots && !has_error_extra) {
        uint32_t first_token = out->entries[0].token_index;
        const tp_ir *pattern0 = (first_token != TP_NO_INDEX)
            ? tp_plan_unwrap_single_seq(grammar->tokens[first_token].pattern) : 0;
        if (pattern0 != 0 && pattern0->op == TP_OP_REPEAT &&
            pattern0->min >= 1u && pattern0->max == 0u &&
            pattern0->child_count >= 1u) {
            const tp_ir *element0 = tp_plan_unwrap_single_seq(pattern0->children[0]);
            if (element0 != 0 && element0->op == TP_OP_CLASS) {
                for (byte = 0; byte < 256u; byte++) {
                    int present = ((element0->cls.bits[byte >> 3] >> (byte & 7)) & 1)
                        ? 1 : 0;
                    if (element0->cls.negated)
                        present = !present;
                    out->space_fast_bytes[byte] = (uint8_t)present;
                }
                out->has_space_fast     = 1;
                out->has_space_rest     = 0;
                out->space_rest_closed  = (pattern0->min == 1u) ? 1u : 0u;
                out->fast_peek_eligible = 1;
            } else if (element0 != 0 && element0->op == TP_OP_CHOICE) {
                tp_lex_choice_split split;
                tp_plan_ensure_lex_choice_first(grammar, element0);
                tp_plan_split_lex_choice(element0, &split);
                if (split.lead_count > 0u) {
                    for (byte = 0; byte < 256u; byte++)
                        out->space_fast_bytes[byte] = split.fast_bytes[byte];
                    out->has_space_fast     = 1;
                    out->fast_peek_eligible = 1;
                    if (pattern0->min == 1u && split.rest_closed) {
                        out->space_rest_closed = 1;
                        if (split.lead_count < element0->child_count) {
                            out->has_space_rest = 1;
                            for (byte = 0; byte < 256u; byte++)
                                out->space_rest_bytes[byte] = split.rest_bytes[byte];
                        }
                    }
                }
            }
        }
    }

    return 1;
}

/* ** Strip single-child SEQ / CHOICE wrappers from a rule body to inspect its
** effective root operator for pre-enter tail-call dispatch. */
static const tp_ir *tp_plan_unwrap_singleton(const tp_ir *ir)
{
    while (ir != 0 && (ir->op == TP_OP_SEQ || ir->op == TP_OP_CHOICE) &&
           ir->child_count == 1u) {
        ir = ir->children[0];
    }
    return ir;
}

/* ** True when `symbol' is present in the optional reachable-rule set (or when
** no reachable set was supplied, meaning all grammar rules are eligible). */
static int tp_plan_symbol_reachable(const uint32_t *reachable_symbols,
                                    uint32_t reachable_count,
                                    uint32_t symbol)
{
    uint32_t index;
    if (reachable_symbols == 0)
        return 1;
    for (index = 0; index < reachable_count; index++)
        if (reachable_symbols[index] == symbol)
            return 1;
    return 0;
}

/* ** True when a hidden/transparent rule with `caller_marks' can tail-call a
** direct target rule `target_symbol' in the same frame without changing node
** wrapping or field assignment. */
static int tp_plan_tail_target_ok(const tinyparse_grammar *grammar,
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
static int tp_plan_tail_may_cycle(const tinyparse_grammar *grammar,
                                  uint32_t symbol, uint32_t forbidden)
{
    enum { MAX_VISIT = 64 };
    uint32_t stack[MAX_VISIT];
    uint32_t seen[MAX_VISIT];
    uint32_t sp = 0;
    uint32_t seen_count = 0;

    stack[sp++] = symbol;
    while (sp > 0) {
        uint32_t current = stack[--sp];
        uint32_t rule_index;
        const tp_ir *body;
        uint32_t j;
        if (current == forbidden)
            return 1;
        for (j = 0; j < seen_count; j++)
            if (seen[j] == current)
                break;
        if (j < seen_count)
            continue;
        if (seen_count == MAX_VISIT)
            return 1;
        seen[seen_count++] = current;
        rule_index = tp_plan_rule_index(grammar, current);
        if (rule_index == TP_NO_INDEX)
            continue;
        body = tp_plan_unwrap_singleton(grammar->rules[rule_index].body);
        if (body == 0)
            continue;
        if (body->op == TP_OP_CHOICE && body->child_count >= 2u &&
            body->child_count <= 64u) {
            for (j = 0; j < body->child_count; j++) {
                tp_rule_target target;
                if (tp_plan_unwrap_rule_call(grammar, body->children[j], &target) &&
                    !target.has_alias) {
                    if (sp == MAX_VISIT)
                        return 1;
                    stack[sp++] = target.symbol;
                }
            }
        } else {
            tp_rule_target target;
            if (tp_plan_unwrap_rule_call(grammar, body, &target) && !target.has_alias) {
                if (sp == MAX_VISIT)
                    return 1;
                stack[sp++] = target.symbol;
            }
        }
    }
    return 0;
}

/* ** Analyze a hidden/transparent rule for pre-enter tail-call dispatch:
** either a single direct wrapper rule (TP_TAIL_DIRECT) or a top-level CHOICE
** with uniquely-selected direct rule alternatives (TP_TAIL_CHOICE). */
void tp_plan_analyze_tail(const tinyparse_grammar *grammar,
                          tp_tail_query query, tp_tail_plan *out)
{
    uint32_t rule_index;
    const tp_rule_def *def;
    uint32_t marks;
    const tp_ir *body;
    tp_rule_target single;

    out->kind          = (uint8_t)TP_TAIL_NONE;
    out->direct_symbol = TP_NO_SYMBOL;
    out->tail_mask     = 0ULL;
    out->alt_count     = 0;

    rule_index = tp_plan_rule_index(grammar, query.symbol);
    if (rule_index == TP_NO_INDEX)
        return;
    def = &grammar->rules[rule_index];
    if (def->slot_count > 0)
        return;
    marks = tp_grammar_rule_marks(grammar, query.symbol);
    if ((marks & (TP_RULE_HIDDEN | TP_RULE_TRANSPARENT_ALWAYS)) == 0u)
        return;
    body = tp_plan_unwrap_singleton(def->body);
    if (body == 0)
        return;

    /* Case 1: single-target wrapper rule. */
    if (tp_plan_unwrap_rule_call(grammar, body, &single) &&
        !single.has_alias && single.symbol != query.symbol &&
        tp_plan_symbol_reachable(query.reachable_symbols, query.reachable_count,
                                 single.symbol) &&
        tp_plan_tail_target_ok(grammar, marks, single.symbol) &&
        !tp_plan_tail_may_cycle(grammar, single.symbol, query.symbol)) {
        out->kind          = (uint8_t)TP_TAIL_DIRECT;
        out->direct_symbol = single.symbol;
        return;
    }

    /* Case 2: top-level CHOICE with 1-bit direct-rule dispatch. */
    if (body->op == TP_OP_CHOICE && body->child_count >= 2u &&
        body->child_count <= 64u) {
        uint64_t tail_mask = 0ULL;
        uint32_t k, byte;
        int has_single_tail = 0;

        if (grammar->arena != 0) {
            for (k = 0; k < body->child_count; k++) {
                tp_ir *child = body->children[k];
                if (child != 0 && child->choice_first_state == 0)
                    tp_ir_cache_choice_first(grammar, child);
            }
        }
        tp_plan_build_choice(body->children, body->child_count, &out->choice);
        if (out->choice.used_mask == 0ULL)
            return;

        for (k = 0; k < body->child_count; k++) {
            tp_rule_target target;
            out->target_symbols[k] = TP_NO_SYMBOL;
            if ((out->choice.used_mask & (1ULL << k)) != 0ULL &&
                tp_plan_unwrap_rule_call(grammar, body->children[k], &target) &&
                !target.has_alias && target.symbol != query.symbol &&
                tp_plan_symbol_reachable(query.reachable_symbols,
                                         query.reachable_count, target.symbol) &&
                tp_plan_tail_target_ok(grammar, marks, target.symbol) &&
                !tp_plan_tail_may_cycle(grammar, target.symbol, query.symbol)) {
                tail_mask |= (1ULL << k);
                out->target_symbols[k] = target.symbol;
            }
        }
        for (byte = 0; byte < 256u; byte++) {
            uint64_t mask = out->choice.entries[byte];
            if (mask != 0ULL && (mask & (mask - 1ULL)) == 0ULL &&
                (mask & tail_mask) != 0ULL) {
                has_single_tail = 1;
                break;
            }
        }
        if (!has_single_tail)
            return;
        out->kind      = (uint8_t)TP_TAIL_CHOICE;
        out->tail_mask = tail_mask;
        out->alt_count = body->child_count;
    }
}

typedef struct tp_plan_ladder_query {
    const tinyparse_grammar *grammar;
    const uint32_t          *reachable_symbols;
    uint32_t                 reachable_count;
    uint32_t                 symbol;
} tp_plan_ladder_query;

/* ** Check whether one hidden rule has the left-associative ladder-step shape
** `(seq [field] next_rule (optional|repeat(min=0) tail_body))` with a closed
** tail FIRST set and no slots or recover. */
static int tp_plan_match_ladder_step(tp_plan_ladder_query query,
                                     tp_ladder_step *out_step,
                                     uint32_t *out_next)
{
    const tinyparse_grammar *grammar = query.grammar;
    uint32_t rule_index = tp_plan_rule_index(grammar, query.symbol);
    const tp_rule_def *def;
    uint32_t marks;
    const tp_ir *body;
    uint32_t unwrap_depth = 0;
    tp_rule_target head;
    const tp_ir *tail;
    tp_ir *tail_body;
    uint32_t byte;

    if (rule_index == TP_NO_INDEX)
        return 0;
    def = &grammar->rules[rule_index];
    if (def->slot_count > 0)
        return 0;
    marks = tp_grammar_rule_marks(grammar, query.symbol);
    if ((marks & TP_RULE_HIDDEN) == 0u ||
        (marks & TP_RULE_TRANSPARENT_ALWAYS) != 0u)
        return 0;
    body = def->body;
    while (body != 0 && body->op == TP_OP_SEQ && body->child_count == 1u) {
        body = body->children[0];
        unwrap_depth++;
    }
    if (body == 0 || body->op != TP_OP_SEQ || body->child_count != 2u)
        return 0;
    if (tp_plan_ir_has_recover(body))
        return 0;
    if (!tp_plan_unwrap_rule_call(grammar, body->children[0], &head))
        return 0;
    if (head.has_alias || head.symbol == query.symbol)
        return 0;
    if (!tp_plan_symbol_reachable(query.reachable_symbols,
                                  query.reachable_count, head.symbol))
        return 0;
    tail = body->children[1];
    if (tail == 0 || tail->child_count < 1u || tail->children[0] == 0)
        return 0;
    if (tail->op != TP_OP_OPTIONAL &&
        !(tail->op == TP_OP_REPEAT && tail->min == 0u))
        return 0;
    tail_body = tail->children[0];
    if (tail_body->choice_first_state == 0 && grammar->arena != 0)
        tp_ir_cache_choice_first(grammar, tail_body);
    if (tail_body->choice_first_state == 0 || tail_body->choice_first_open)
        return 0;

    out_step->symbol           = query.symbol;
    out_step->rule_index       = rule_index;
    out_step->head_field       = head.field_symbol;
    out_step->has_head_field   = head.has_field;
    out_step->tail             = tail;
    out_step->seq_unwrap_depth = unwrap_depth;
    out_step->union_mask_id    = 0;
    for (byte = 0; byte < 32u; byte++)
        out_step->union_bits[byte] = 0;
    *out_next                  = head.symbol;
    return 1;
}

/* ** Discover maximal hidden precedence ladders (`R_0 -> R_1 -> ... -> BASE`
** of length >= 2) among the reachable rules and compute each step's suffix
** union FIRST mask `union_bits[32]`. Returns 1 on success, 0 on OOM. */
int tp_plan_detect_ladders(tp_arena *arena, tp_ladder_spec spec,
                           tp_ladder_set *out)
{
    enum { MAX_LADDER_LENGTH = 64 };
    const tinyparse_grammar *grammar = spec.grammar;
    const uint32_t *symbols = spec.reachable_symbols;
    uint32_t count = spec.reachable_count;
    uint8_t *is_step;
    uint8_t *has_pred;
    uint32_t *next_sym;
    tp_ladder_step *step_info;
    tp_ladder *ladders;
    uint32_t i;

    out->ladders = 0;
    out->count   = 0;
    if (grammar == 0 || spec.uses_slots)
        return 1;
    if (symbols == 0) {
        uint32_t *all;
        count = grammar->rule_count;
        if (count < 2u)
            return 1;
        all = (uint32_t *)tp_alloc_raw(arena, count * sizeof *all);
        if (all == 0)
            return 0;
        for (i = 0; i < count; i++)
            all[i] = grammar->rules[i].symbol;
        symbols = all;
    } else if (count < 2u) {
        return 1;
    }

    is_step   = (uint8_t *)tp_alloc(arena, count);
    has_pred  = (uint8_t *)tp_alloc(arena, count);
    next_sym  = (uint32_t *)tp_alloc(arena, count * sizeof *next_sym);
    step_info = (tp_ladder_step *)tp_alloc(arena, count * sizeof *step_info);
    ladders   = (tp_ladder *)tp_alloc(arena, count * sizeof *ladders);
    if (is_step == 0 || has_pred == 0 || next_sym == 0 ||
        step_info == 0 || ladders == 0)
        return 0;

    for (i = 0; i < count; i++) {
        has_pred[i] = 0;
        next_sym[i] = TP_NO_SYMBOL;
        is_step[i]  = (uint8_t)tp_plan_match_ladder_step(
            (tp_plan_ladder_query){ grammar, symbols, count, symbols[i] },
            &step_info[i], &next_sym[i]);
    }
    for (i = 0; i < count; i++) {
        uint32_t j;
        if (!is_step[i])
            continue;
        for (j = 0; j < count; j++) {
            if (is_step[j] && symbols[j] == next_sym[i]) {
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
        tp_ladder_step *steps;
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
                if (is_step[j] && symbols[j] == base_symbol) {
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
        if ((tp_grammar_rule_marks(grammar, base_symbol) &
             TP_RULE_TRANSPARENT_ALWAYS) != 0u)
            continue;

        steps = (tp_ladder_step *)tp_alloc(arena, len * sizeof *steps);
        if (steps == 0)
            return 0;
        for (k = 0; k < len; k++)
            steps[k] = step_info[chain_idx[k]];

        for (b = 0; b < 32u; b++)
            union_bits[b] = 0;
        for (k = len; k > 0; k--) {
            const uint8_t *tail_bits = steps[k - 1u].tail->children[0]->choice_first_set;
            for (b = 0; b < 32u; b++) {
                union_bits[b] |= tail_bits[b];
                steps[k - 1u].union_bits[b] = union_bits[b];
            }
        }

        ladders[out->count].steps       = steps;
        ladders[out->count].length      = len;
        ladders[out->count].base_symbol = base_symbol;
        out->count++;
    }
    out->ladders = ladders;
    return 1;
}

/* ** True when any lex_goal entry (static or parametrized) redirects `symbol'. */
int tp_plan_has_goal_trigger(const tinyparse_grammar *grammar, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->lex_goal_count; i++)
        if (grammar->lex_goals[i].trigger_symbol == symbol)
            return 1;
    return 0;
}

/* ** True when a static lex_goal entry at `goal_index' is neither shadowed by
** a parametrized entry for the same `(goal, trigger)' pair nor chained into
** another redirect under the same goal. */
int tp_plan_can_bake_goal_redirect(const tinyparse_grammar *grammar,
                                   uint32_t goal_index)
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

/* ** Build the deduplicated lexical-goal redirect plan for `query.trigger_symbol'.
** Entries shadowed by an earlier entry for the same `(goal, trigger)' pair are
** dropped; parametrized or chaining entries mark `out->has_unbakeable = 1'.
** Returns 1 on success, 0 on OOM. */
int tp_plan_build_goal_redirects(tp_arena *arena, tp_goal_redirect_query query,
                                 tp_goal_redirect_plan *out)
{
    const tinyparse_grammar *grammar = query.grammar;
    uint32_t symbol = query.trigger_symbol;
    uint32_t count = 0;
    uint32_t g, prev;
    tp_goal_redirect_entry *entries = 0;

    out->entries        = 0;
    out->count          = 0;
    out->has_unbakeable = 0;
    if (grammar == 0 || grammar->lex_goal_count == 0)
        return 1;

    for (g = 0; g < grammar->lex_goal_count; g++) {
        if (grammar->lex_goals[g].trigger_symbol == symbol)
            count++;
    }
    if (count == 0)
        return 1;

    entries = (tp_goal_redirect_entry *)tp_alloc(arena, count * sizeof *entries);
    if (entries == 0)
        return 0;

    for (g = 0; g < grammar->lex_goal_count; g++) {
        const tp_lex_goal *lg = &grammar->lex_goals[g];
        int shadowed = 0;
        int bakeable;
        uint32_t target_index;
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
        bakeable = tp_plan_can_bake_goal_redirect(grammar, g);
        target_index = bakeable
            ? tp_plan_token_index(grammar, lg->target_symbol)
            : TP_NO_INDEX;
        if (!bakeable || target_index == TP_NO_INDEX) {
            out->has_unbakeable = 1;
            continue;
        }
        entries[out->count].goal_symbol        = lg->goal_symbol;
        entries[out->count].target_symbol      = lg->target_symbol;
        entries[out->count].target_token_index = target_index;
        entries[out->count].bakeable           = 1;
        out->count++;
    }
    out->entries = entries;
    return 1;
}

/* ** Group a TP_OP_NOT_KEYWORD node's reserved words (children[1..]) into
** length-sorted buckets with bitset metadata for switch(len) AOT emission and
** portable backends. Returns 1 on success, 0 on OOM. */
int tp_plan_build_keywords(tp_arena *arena, const tp_ir *ir,
                           tp_keyword_plan *out)
{
    uint32_t count;
    tp_keyword_bucket *buckets;
    uint32_t *indices;
    uint32_t i, j, write_pos;

    out->buckets      = 0;
    out->bucket_count = 0;
    out->word_indices = 0;
    out->word_count   = 0;
    out->length_mask  = 0ULL;
    out->max_length   = 0;
    out->has_empty    = 0;
    for (i = 0; i < 32u; i++)
        out->first_bits[i] = 0;

    if (ir == 0 || ir->child_count <= 1u)
        return 1;
    count = ir->child_count - 1u;

    buckets = (tp_keyword_bucket *)tp_alloc(arena, count * sizeof *buckets);
    indices = (uint32_t *)tp_alloc_raw(arena, count * sizeof *indices);
    if (buckets == 0 || indices == 0)
        return 0;

    /* Collect distinct lengths and word metadata. */
    for (i = 1u; i < ir->child_count; i++) {
        tinyparse_string word = ir->children[i]->text;
        int found = 0;
        if (word.length == 0) {
            out->has_empty = 1;
            out->length_mask |= 1ULL;
        } else {
            if (word.length < 64u)
                out->length_mask |= (1ULL << word.length);
            if (word.length > out->max_length)
                out->max_length = word.length;
            out->first_bits[word.pointer[0] >> 3] |=
                (uint8_t)(1u << (word.pointer[0] & 7));
        }
        for (j = 0; j < out->bucket_count; j++) {
            if (buckets[j].length == word.length) {
                buckets[j].word_count++;
                found = 1;
                break;
            }
        }
        if (!found) {
            buckets[out->bucket_count].length     = word.length;
            buckets[out->bucket_count].word_start = 0;
            buckets[out->bucket_count].word_count = 1u;
            out->bucket_count++;
        }
    }

    /* Insertion-sort buckets by ascending word length for deterministic output. */
    for (i = 1u; i < out->bucket_count; i++) {
        tp_keyword_bucket key = buckets[i];
        j = i;
        while (j > 0 && buckets[j - 1u].length > key.length) {
            buckets[j] = buckets[j - 1u];
            j--;
        }
        buckets[j] = key;
    }

    /* Fill word_indices grouped by bucket. */
    write_pos = 0;
    for (j = 0; j < out->bucket_count; j++) {
        uint32_t want = buckets[j].length;
        buckets[j].word_start = write_pos;
        for (i = 1u; i < ir->child_count; i++) {
            if (ir->children[i]->text.length == want)
                indices[write_pos++] = i;
        }
    }

    out->buckets      = buckets;
    out->word_indices = indices;
    out->word_count   = count;
    return 1;
}
