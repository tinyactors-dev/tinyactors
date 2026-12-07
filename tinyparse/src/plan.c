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
