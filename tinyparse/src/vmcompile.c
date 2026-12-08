/*
** vmcompile.c -- lower the rule/token IR to a flat linear bytecode program.
**
** Every rule body lowers to a contiguous linear stream of 32-byte
** tp_instruction records ending in TP_VM_RET (with the start rule body at pc 0
** ending in TP_VM_HALT):
**   - SEQ lays its children out back to back (zero wrapper instructions).
**   - FIELD and ALIAS propagate statically at lower time directly into
**     TP_VM_MATCH_* and TP_VM_CALL operands (zero runtime wrapper ops).
**   - CHOICE builds an O(1) 256-entry first-byte bitmask dispatch table
**     (masks8 for <= 8 alternatives, masks64 for <= 64) on the arena.
**   - Calls enqueue target rules on a worklist and patch body PCs once every
**     reachable rule has been lowered.
**
** Freestanding throughout: every allocation comes from the supplied arena.
*/
#include "internal.h"

typedef struct tp_rule_entry {
    uint32_t           symbol;
    const tp_rule_def *def;
    uint32_t           body_pc;
} tp_rule_entry;

typedef struct tp_inject_entry {
    const tp_ir *region;
    uint32_t     insn_pc;
} tp_inject_entry;

typedef struct tp_lower {
    tp_program              *program;
    const tinyparse_grammar *grammar;
    tp_rule_entry           *rules;
    uint32_t                 rule_count;
    uint32_t                 rule_capacity;
    tp_inject_entry         *injects;
    uint32_t                 inject_count;
    uint32_t                 inject_capacity;
    const tp_rule_def      **rule_def_by_sym;
    const tp_token_def     **token_by_sym;
    uint32_t                *work_by_sym;
    uint32_t                 sym_table_size;
    int                      has_recover;
    int                      ok;
} tp_lower;

typedef struct tp_lower_context {
    uint32_t field;
    uint32_t alias;
    uint8_t  in_tail;
    uint8_t  seq_item;
    uint8_t  at_rule_root;
} tp_lower_context;

/* ** Append one instruction to the linear stream, returning its pc or
** TP_NO_INDEX on allocation failure. */
static uint32_t tp_emit(tp_lower *lower, tp_vm_op op)
{
    tp_program *program = lower->program;
    tp_instruction *slot;
    uint32_t index;
    if (program->instruction_count == program->instruction_capacity) {
        uint32_t nc = program->instruction_capacity == 0
                          ? 64u : program->instruction_capacity * 2u;
        tp_instruction *grown = (tp_instruction *)tp_alloc(
            program->arena, nc * sizeof *grown);
        uint32_t i;
        if (grown == 0) { lower->ok = 0; return TP_NO_INDEX; }
        for (i = 0; i < program->instruction_count; i++)
            grown[i] = program->instructions[i];
        program->instructions         = grown;
        program->instruction_capacity = nc;
    }
    index = program->instruction_count++;
    slot  = &program->instructions[index];
    slot->pattern = 0;
    slot->target  = TP_NO_INDEX;
    slot->symbol  = TP_NO_SYMBOL;
    slot->aux     = TP_NO_SYMBOL;
    slot->aux2    = TP_NO_SYMBOL;
    slot->op      = (uint16_t)op;
    slot->flags   = 0;
    slot->fast_id = 0;
    return index;
}

/* ** Append one choice descriptor, returning its index or TP_NO_INDEX. */
static uint32_t tp_emit_choice_desc(tp_lower *lower)
{
    tp_program *program = lower->program;
    uint32_t index;
    if (program->choice_count == program->choice_capacity) {
        uint32_t nc = program->choice_capacity == 0
                          ? 16u : program->choice_capacity * 2u;
        tp_vm_choice *grown = (tp_vm_choice *)tp_alloc(
            program->arena, nc * sizeof *grown);
        uint32_t i;
        if (grown == 0) { lower->ok = 0; return TP_NO_INDEX; }
        for (i = 0; i < program->choice_count; i++)
            grown[i] = program->choices[i];
        program->choices         = grown;
        program->choice_capacity = nc;
    }
    index = program->choice_count++;
    program->choices[index].count     = 0;
    program->choices[index].alt_start = 0;
    program->choices[index].eof_mask  = 0;
    program->choices[index].masks8    = 0;
    program->choices[index].masks64   = 0;
    return index;
}

/* ** Reserve `count' contiguous slots in program->choice_alts[] and
** program->choice_sources[], returning the first slot index. */
static uint32_t tp_reserve_choice_alts(tp_lower *lower, uint32_t count)
{
    tp_program *program = lower->program;
    uint32_t first;
    if (count == 0)
        return program->choice_alt_count;
    if (program->choice_alt_count + count > program->choice_alt_capacity) {
        uint32_t nc = program->choice_alt_capacity == 0
                          ? 64u : program->choice_alt_capacity;
        uint32_t *grown_alts;
        tp_ir **grown_sources;
        uint32_t i;
        while (program->choice_alt_count + count > nc)
            nc *= 2u;
        grown_alts = (uint32_t *)tp_alloc(program->arena, nc * sizeof *grown_alts);
        grown_sources = (tp_ir **)tp_alloc(program->arena, nc * sizeof *grown_sources);
        if (grown_alts == 0 || grown_sources == 0) {
            lower->ok = 0;
            return TP_NO_INDEX;
        }
        for (i = 0; i < program->choice_alt_count; i++) {
            grown_alts[i]    = program->choice_alts[i];
            grown_sources[i] = program->choice_sources[i];
        }
        program->choice_alts         = grown_alts;
        program->choice_sources      = grown_sources;
        program->choice_alt_capacity = nc;
    }
    first = program->choice_alt_count;
    program->choice_alt_count += count;
    return first;
}

static int tp_ir_subtree_has_ref(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_REF)
        return 1;
    for (i = 0; i < ir->child_count; i++)
        if (tp_ir_subtree_has_ref(ir->children[i]))
            return 1;
    return 0;
}

static int tp_ir_subtree_has_recover(const tp_ir *ir)
{
    uint32_t i;
    if (ir == 0)
        return 0;
    if (ir->op == TP_OP_RECOVER)
        return 1;
    for (i = 0; i < ir->child_count; i++)
        if (tp_ir_subtree_has_recover(ir->children[i]))
            return 1;
    return 0;
}

static int tp_grammar_has_recover(const tinyparse_grammar *grammar)
{
    uint32_t i;
    for (i = 0; i < grammar->rule_count; i++)
        if (tp_ir_subtree_has_recover(grammar->rules[i].body))
            return 1;
    return 0;
}

/* ** True when lowering `ir' emits strictly one leaf or CALL instruction, so a
** direct SEQ element can carry TP_BC_FLAG_SEQ_ITEM instead of a SEQ_STEP pair. */
static int tp_ir_is_single_insn(const tp_ir *ir)
{
    while (ir != 0 && (ir->op == TP_OP_FIELD || ir->op == TP_OP_ALIAS)) {
        if (ir->child_count < 1u)
            return 1;
        ir = ir->children[0];
    }
    if (ir == 0)
        return 1;
    switch (ir->op) {
    case TP_OP_REF:
    case TP_OP_LITERAL:
    case TP_OP_EOF:
    case TP_OP_ANY:
    case TP_OP_CLASS:
    case TP_OP_CLASS_NAME:
    case TP_OP_NOT_KEYWORD:
    case TP_OP_PARAM_REF:
    case TP_OP_DEFERRED_SLOT:
        return 1;
    case TP_OP_NOT:
        return (ir->child_count != 2u || !tp_ir_subtree_has_ref(ir->children[1]));
    default:
        return 0;
    }
}

static const tp_token_def *tp_lower_find_token(const tp_lower *lower,
                                               uint32_t symbol)
{
    uint32_t i;
    if (lower->token_by_sym != 0 && symbol < lower->sym_table_size)
        return lower->token_by_sym[symbol];
    for (i = 0; i < lower->grammar->token_count; i++)
        if (lower->grammar->tokens[i].symbol == symbol)
            return &lower->grammar->tokens[i];
    return 0;
}

static const tp_rule_def *tp_lower_find_rule_def(const tinyparse_grammar *grammar,
                                                 uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->rule_count; i++)
        if (grammar->rules[i].symbol == symbol)
            return &grammar->rules[i];
    return 0;
}

static int tp_symbol_is_goal_trigger(const tinyparse_grammar *grammar,
                                     uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < grammar->lex_goal_count; i++)
        if (grammar->lex_goals[i].trigger_symbol == symbol)
            return 1;
    return 0;
}

/* ** Find or enqueue a rule in the lowering worklist, returning its index. */
static uint32_t tp_lower_enqueue_rule(tp_lower *lower, uint32_t symbol)
{
    uint32_t i;
    const tp_rule_def *def;
    if (lower->work_by_sym != 0 && symbol < lower->sym_table_size) {
        if (lower->work_by_sym[symbol] != TP_NO_INDEX)
            return lower->work_by_sym[symbol];
        def = lower->rule_def_by_sym[symbol];
    } else {
        for (i = 0; i < lower->rule_count; i++)
            if (lower->rules[i].symbol == symbol)
                return i;
        def = tp_lower_find_rule_def(lower->grammar, symbol);
    }
    if (def == 0)
        return TP_NO_INDEX;
    if (lower->rule_count == lower->rule_capacity) {
        uint32_t nc = lower->rule_capacity == 0 ? 32u : lower->rule_capacity * 2u;
        tp_rule_entry *grown = (tp_rule_entry *)tp_alloc_raw(
            lower->program->arena, nc * sizeof *grown);
        if (grown == 0) { lower->ok = 0; return TP_NO_INDEX; }
        for (i = 0; i < lower->rule_count; i++)
            grown[i] = lower->rules[i];
        lower->rules         = grown;
        lower->rule_capacity = nc;
    }
    i = lower->rule_count++;
    lower->rules[i].symbol  = symbol;
    lower->rules[i].def     = def;
    lower->rules[i].body_pc = TP_NO_INDEX;
    if (lower->work_by_sym != 0 && symbol < lower->sym_table_size)
        lower->work_by_sym[symbol] = i;
    return i;
}

static void tp_lower_enqueue_inject(tp_lower *lower, const tp_ir *region,
                                    uint32_t insn_pc)
{
    uint32_t i;
    if (lower->inject_count == lower->inject_capacity) {
        uint32_t nc = lower->inject_capacity == 0 ? 8u : lower->inject_capacity * 2u;
        tp_inject_entry *grown = (tp_inject_entry *)tp_alloc(
            lower->program->arena, nc * sizeof *grown);
        if (grown == 0) { lower->ok = 0; return; }
        for (i = 0; i < lower->inject_count; i++)
            grown[i] = lower->injects[i];
        lower->injects         = grown;
        lower->inject_capacity = nc;
    }
    i = lower->inject_count++;
    lower->injects[i].region  = region;
    lower->injects[i].insn_pc = insn_pc;
}

/* ** Emit one TP_VM_CALL instruction to worklist rule `rule_index', baking its
** rule marks, deferred-slot count, field, alias, tail, and seq-item flags. */
static uint32_t tp_emit_rule_call(tp_lower *lower, uint32_t rule_index,
                                  tp_lower_context ctx)
{
    const tp_rule_def *def = lower->rules[rule_index].def;
    uint32_t pc = tp_emit(lower, TP_VM_CALL);
    uint16_t flags = 0;
    if (pc == TP_NO_INDEX)
        return TP_NO_INDEX;
    if (ctx.alias == TP_NO_SYMBOL)
        flags |= (uint16_t)(def->flags & (TP_RULE_HIDDEN | TP_RULE_TRANSPARENT_ALWAYS));
    if (ctx.seq_item)
        flags |= (uint16_t)TP_BC_FLAG_SEQ_ITEM;
    if (ctx.in_tail)
        flags |= (uint16_t)TP_BC_FLAG_TAIL;
    if (def->slot_count > 0)
        flags |= (uint16_t)((def->slot_count & 0xFFu) << TP_BC_SLOT_SHIFT);
    lower->program->instructions[pc].target = rule_index; /* patched to body_pc */
    lower->program->instructions[pc].symbol = def->symbol;
    lower->program->instructions[pc].aux    = ctx.field;
    lower->program->instructions[pc].aux2   = ctx.alias;
    lower->program->instructions[pc].flags  = flags;
    return pc;
}

/* ** Build the O(1) first-byte bitmask dispatch table for `choice_index'
** (masks8 for <= 8 alternatives, masks64 for <= 64). Called lazily on first
** execution of a choice in a dynamic program so cold-start parses only pay
** for choices actually reached. */
void tp_vm_choice_build_masks(const tinyparse_grammar *grammar,
                              tp_program *program, uint32_t choice_index)
{
    tp_vm_choice *ch = &program->choices[choice_index];
    tp_choice_plan plan;
    uint32_t i, b;
    if (program->arena == 0 || ch->count == 0 || ch->count > 64u ||
        ch->masks8 != 0 || ch->masks64 != 0)
        return;
    for (i = 0; i < ch->count; i++) {
        tp_ir *src = program->choice_sources[ch->alt_start + i];
        if (src != 0 && src->choice_first_state == 0)
            tp_ir_cache_choice_first(grammar, src);
    }
    tp_plan_build_choice(&program->choice_sources[ch->alt_start], ch->count, &plan);
    if (ch->count <= 8u) {
        uint8_t *masks = (uint8_t *)tp_alloc_raw(program->arena, 256u);
        if (masks == 0)
            return;
        for (b = 0; b < 256u; b++)
            masks[b] = (uint8_t)plan.entries[b];
        ch->masks8   = masks;
        ch->eof_mask = plan.eof_mask;
    } else {
        uint64_t *masks = (uint64_t *)tp_alloc_raw(program->arena, 256u * sizeof *masks);
        if (masks == 0)
            return;
        for (b = 0; b < 256u; b++)
            masks[b] = plan.entries[b];
        ch->masks64  = masks;
        ch->eof_mask = plan.eof_mask;
    }
}

static void tp_lower_ir(tp_lower *lower, const tp_ir *ir, tp_lower_context ctx);

static void tp_lower_ir(tp_lower *lower, const tp_ir *ir, tp_lower_context ctx)
{
    uint16_t seq_flag = ctx.seq_item ? (uint16_t)TP_BC_FLAG_SEQ_ITEM : 0u;
    if (!lower->ok)
        return;
    if (ir == 0) {
        uint32_t pc = tp_emit(lower, TP_VM_OP_FAIL);
        if (pc != TP_NO_INDEX)
            lower->program->instructions[pc].flags = seq_flag;
        return;
    }

    switch (ir->op) {
    case TP_OP_REF: {
        const tp_rule_def *rule = tp_lower_find_rule_def(lower->grammar, ir->symbol);
        const tp_token_def *token;
        if (rule != 0) {
            uint32_t r = tp_lower_enqueue_rule(lower, ir->symbol);
            if (!lower->ok || r == TP_NO_INDEX) return;
            tp_emit_rule_call(lower, r, ctx);
            return;
        }
        token = tp_lower_find_token(lower, ir->symbol);
        if (token != 0 && token->pattern != 0) {
            int redirect = tp_symbol_is_goal_trigger(lower->grammar, token->symbol);
            tp_vm_op op = (!redirect && token->pattern->op == TP_OP_LITERAL)
                              ? TP_VM_MATCH_LIT : TP_VM_MATCH_TOK;
            uint32_t pc = tp_emit(lower, op);
            if (pc == TP_NO_INDEX) return;
            lower->program->instructions[pc].pattern = token->pattern;
            lower->program->instructions[pc].symbol  = token->symbol;
            lower->program->instructions[pc].aux     = ctx.field;
            lower->program->instructions[pc].aux2    = ctx.alias;
            lower->program->instructions[pc].flags   =
                (uint16_t)(seq_flag | (redirect ? TP_BC_FLAG_REDIRECT : 0u) |
                           (ctx.at_rule_root ? TP_BC_FLAG_SKIP_EXTRAS : 0u));
            return;
        }
        {
            uint32_t pc = tp_emit(lower, TP_VM_OP_FAIL);
            if (pc != TP_NO_INDEX)
                lower->program->instructions[pc].flags = seq_flag;
            return;
        }
    }

    case TP_OP_LITERAL: {
        uint32_t pc = tp_emit(lower, TP_VM_MATCH_LIT);
        if (pc == TP_NO_INDEX) return;
        lower->program->instructions[pc].pattern = (tp_ir *)ir;
        lower->program->instructions[pc].symbol  = ir->symbol;
        lower->program->instructions[pc].aux     = ctx.field;
        lower->program->instructions[pc].aux2    = ctx.alias;
        lower->program->instructions[pc].flags   =
            (uint16_t)(seq_flag | (ctx.at_rule_root ? TP_BC_FLAG_SKIP_EXTRAS : 0u));
        return;
    }

    case TP_OP_EOF: {
        uint32_t pc = tp_emit(lower, TP_VM_EOF);
        if (pc != TP_NO_INDEX)
            lower->program->instructions[pc].flags = seq_flag;
        return;
    }

    case TP_OP_SEQ: {
        uint32_t i;
        for (i = 0; i < ir->child_count; i++) {
            const tp_ir *child = ir->children[i];
            int last = (i + 1u == ir->child_count);
            tp_lower_context child_ctx;
            child_ctx.field        = TP_NO_SYMBOL;
            child_ctx.alias        = TP_NO_SYMBOL;
            child_ctx.in_tail      = last ? ctx.in_tail : 0u;
            child_ctx.seq_item     = 0u;
            child_ctx.at_rule_root = (i == 0u) ? ctx.at_rule_root : 0u;
            if (lower->has_recover) {
                if (tp_ir_is_single_insn(child)) {
                    child_ctx.seq_item = 1u;
                    tp_lower_ir(lower, child, child_ctx);
                } else {
                    uint32_t step_pc = tp_emit(lower, TP_VM_SEQ_STEP);
                    if (step_pc == TP_NO_INDEX) return;
                    tp_lower_ir(lower, child, child_ctx);
                    if (!lower->ok) return;
                    if (tp_emit(lower, TP_VM_SEQ_STEP_END) == TP_NO_INDEX) return;
                    lower->program->instructions[step_pc].target =
                        lower->program->instruction_count;
                }
            } else {
                tp_lower_ir(lower, child, child_ctx);
            }
            if (!lower->ok) return;
        }
        return;
    }

    case TP_OP_CHOICE: {
        uint32_t ch_idx = tp_emit_choice_desc(lower);
        uint32_t alt_start;
        uint32_t choice_pc;
        uint32_t *commits = 0;
        uint32_t i;
        if (ch_idx == TP_NO_INDEX) return;
        alt_start = tp_reserve_choice_alts(lower, ir->child_count);
        if (!lower->ok) return;
        lower->program->choices[ch_idx].count     = ir->child_count;
        lower->program->choices[ch_idx].alt_start = alt_start;
        choice_pc = tp_emit(lower, TP_VM_CHOICE);
        if (choice_pc == TP_NO_INDEX) return;
        lower->program->instructions[choice_pc].aux   = ch_idx;
        lower->program->instructions[choice_pc].flags =
            (uint16_t)(ctx.at_rule_root ? TP_BC_FLAG_SKIP_EXTRAS : 0u);
        if (ir->child_count == 0)
            return;
        commits = (uint32_t *)tp_alloc_raw(lower->program->arena,
                                           ir->child_count * sizeof *commits);
        if (commits == 0) { lower->ok = 0; return; }
        for (i = 0; i < ir->child_count; i++) {
            tp_lower_context alt_ctx;
            alt_ctx.field        = ctx.field;
            alt_ctx.alias        = ctx.alias;
            alt_ctx.in_tail      = ctx.in_tail;
            alt_ctx.seq_item     = 0u;
            alt_ctx.at_rule_root = 0u;
            lower->program->choice_alts[alt_start + i]    = lower->program->instruction_count;
            lower->program->choice_sources[alt_start + i] = (tp_ir *)ir->children[i];
            tp_lower_ir(lower, ir->children[i], alt_ctx);
            if (!lower->ok) return;
            commits[i] = tp_emit(lower, TP_VM_COMMIT);
            if (commits[i] == TP_NO_INDEX) return;
            lower->program->instructions[commits[i]].aux = ch_idx;
        }
        {
            uint32_t join_pc = lower->program->instruction_count;
            for (i = 0; i < ir->child_count; i++)
                lower->program->instructions[commits[i]].target = join_pc;
        }
        return;
    }

    case TP_OP_OPTIONAL: {
        uint32_t save_pc, commit_pc, done_pc;
        tp_ir *body = ir->child_count >= 1u ? (tp_ir *)ir->children[0] : 0;
        tp_lower_context child_ctx;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = 0u;
        save_pc = tp_emit(lower, TP_VM_SAVE_OPT);
        if (save_pc == TP_NO_INDEX) return;
        if (body != 0 && lower->grammar->param_goal_count == 0)
            lower->program->instructions[save_pc].pattern = body;
        tp_lower_ir(lower, body, child_ctx);
        if (!lower->ok) return;
        commit_pc = tp_emit(lower, TP_VM_COMMIT_OPT);
        if (commit_pc == TP_NO_INDEX) return;
        done_pc = lower->program->instruction_count;
        lower->program->instructions[save_pc].target   = done_pc;
        lower->program->instructions[commit_pc].target = done_pc;
        return;
    }

    case TP_OP_REPEAT: {
        uint32_t begin_pc, body_pc, step_pc;
        tp_ir *body = ir->child_count >= 1u ? (tp_ir *)ir->children[0] : 0;
        tp_ir *first_guard = 0;
        tp_lower_context child_ctx;
        child_ctx.field        = TP_NO_SYMBOL;
        child_ctx.alias        = TP_NO_SYMBOL;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = 0u;
        if (body != 0 && lower->grammar->param_goal_count == 0)
            first_guard = body;
        begin_pc = tp_emit(lower, TP_VM_REPEAT_BEGIN);
        if (begin_pc == TP_NO_INDEX) return;
        lower->program->instructions[begin_pc].aux  = ir->min;
        lower->program->instructions[begin_pc].aux2 = ir->max;
        if (ir->min == 0)
            lower->program->instructions[begin_pc].pattern = first_guard;
        body_pc = lower->program->instruction_count;
        tp_lower_ir(lower, body, child_ctx);
        if (!lower->ok) return;
        step_pc = tp_emit(lower, TP_VM_REPEAT_STEP);
        if (step_pc == TP_NO_INDEX) return;
        lower->program->instructions[step_pc].target  = body_pc;
        lower->program->instructions[step_pc].pattern = first_guard;
        lower->program->instructions[begin_pc].target = lower->program->instruction_count;
        return;
    }

    case TP_OP_FIELD: {
        tp_lower_context child_ctx;
        child_ctx.field        = ir->symbol;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = ctx.seq_item;
        child_ctx.at_rule_root = ctx.at_rule_root;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        return;
    }

    case TP_OP_ALIAS: {
        tp_lower_context child_ctx;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ir->symbol;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = ctx.seq_item;
        child_ctx.at_rule_root = ctx.at_rule_root;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        return;
    }

    case TP_OP_GOAL: {
        uint32_t push_pc = tp_emit(lower, TP_VM_GOAL_PUSH);
        tp_lower_context child_ctx;
        if (push_pc == TP_NO_INDEX) return;
        lower->program->instructions[push_pc].symbol = ir->symbol;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = ctx.at_rule_root;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        if (!lower->ok) return;
        tp_emit(lower, TP_VM_GOAL_POP);
        return;
    }

    case TP_OP_CONTEXT: {
        /* `with' and `without' bracket the child with a push and a pop; `if' and
        ** `unless' test the flag before it. Neither changes the field or alias the
        ** child's node takes. */
        int scoped = ir->max == TP_CONTEXT_WITH || ir->max == TP_CONTEXT_WITHOUT;
        uint32_t enter_pc = tp_emit(lower, scoped ? TP_VM_CONTEXT_PUSH : TP_VM_CONTEXT_TEST);
        tp_lower_context child_ctx;
        if (enter_pc == TP_NO_INDEX) return;
        lower->program->instructions[enter_pc].aux  = ir->min;
        lower->program->instructions[enter_pc].aux2 = ir->max;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = ctx.at_rule_root;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        if (!lower->ok || !scoped) return;
        tp_emit(lower, TP_VM_CONTEXT_POP);
        return;
    }

    case TP_OP_NO_EXTRAS: {
        uint32_t push_pc = tp_emit(lower, TP_VM_NO_EXTRAS_PUSH);
        tp_lower_context child_ctx;
        if (push_pc == TP_NO_INDEX) return;
        lower->program->instructions[push_pc].aux = ir->min;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = 0u;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        if (!lower->ok) return;
        tp_emit(lower, TP_VM_NO_EXTRAS_POP);
        return;
    }

    case TP_OP_RECOVER: {
        uint32_t begin_pc = tp_emit(lower, TP_VM_RECOVER_BEGIN);
        tp_lower_context child_ctx;
        if (begin_pc == TP_NO_INDEX) return;
        lower->program->instructions[begin_pc].pattern = (tp_ir *)ir;
        lower->program->instructions[begin_pc].target  = lower->program->instruction_count;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = 0u;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        if (!lower->ok) return;
        tp_emit(lower, TP_VM_RECOVER_END);
        return;
    }

    case TP_OP_INJECT: {
        uint32_t inj_pc = tp_emit(lower, TP_VM_INJECT);
        if (inj_pc == TP_NO_INDEX) return;
        lower->program->instructions[inj_pc].pattern = (tp_ir *)ir;
        tp_lower_enqueue_inject(lower, ir->child_count >= 1u ? ir->children[0] : 0,
                                inj_pc);
        return;
    }

    case TP_OP_DEFERRED_SLOT: {
        uint32_t pc = tp_emit(lower, TP_VM_DEFERRED_SLOT);
        if (pc != TP_NO_INDEX) {
            lower->program->instructions[pc].symbol = ir->symbol;
            lower->program->instructions[pc].flags  = seq_flag;
        }
        return;
    }

    case TP_OP_DEFER: {
        uint32_t begin_pc = tp_emit(lower, TP_VM_DEFER_BEGIN);
        uint32_t end_pc;
        tp_lower_context child_ctx;
        if (begin_pc == TP_NO_INDEX) return;
        lower->program->instructions[begin_pc].symbol = ir->symbol;
        child_ctx.field        = ctx.field;
        child_ctx.alias        = ctx.alias;
        child_ctx.in_tail      = 0u;
        child_ctx.seq_item     = 0u;
        child_ctx.at_rule_root = 0u;
        tp_lower_ir(lower, ir->child_count >= 1u ? ir->children[0] : 0, child_ctx);
        if (!lower->ok) return;
        end_pc = tp_emit(lower, TP_VM_DEFER_END);
        if (end_pc != TP_NO_INDEX)
            lower->program->instructions[end_pc].symbol = ir->symbol;
        return;
    }

    case TP_OP_PARSE_DEFERRED: {
        uint32_t rule_index;
        uint32_t pd_pc, call_pc, next_pc;
        uint32_t template_rule = TP_NO_INDEX;
        tp_lower_context call_ctx;
        if (ir->min == TP_NO_INDEX || ir->min >= lower->grammar->rule_count)
            return;
        rule_index = tp_lower_enqueue_rule(lower, lower->grammar->rules[ir->min].symbol);
        if (!lower->ok || rule_index == TP_NO_INDEX) return;
        if (ir->max != TP_NO_INDEX) {
            uint32_t k, compact = 0;
            for (k = 0; k < lower->grammar->lex_goal_count; k++) {
                if (!lower->grammar->lex_goals[k].is_parametrized)
                    continue;
                if (compact == ir->max) {
                    template_rule = lower->grammar->lex_goals[k].template_rule_index;
                    break;
                }
                compact++;
            }
        }
        pd_pc = tp_emit(lower, TP_VM_PARSE_DEFERRED);
        if (pd_pc == TP_NO_INDEX) return;
        lower->program->instructions[pd_pc].symbol = ir->symbol;
        lower->program->instructions[pd_pc].aux    = ir->max;
        lower->program->instructions[pd_pc].aux2   = template_rule;
        call_ctx.field        = TP_NO_SYMBOL;
        call_ctx.alias        = TP_NO_SYMBOL;
        call_ctx.in_tail      = 0u;
        call_ctx.seq_item     = 0u;
        call_ctx.at_rule_root = 0u;
        call_pc = tp_emit_rule_call(lower, rule_index, call_ctx);
        if (call_pc == TP_NO_INDEX) return;
        next_pc = tp_emit(lower, TP_VM_PARSE_DEFERRED_NEXT);
        if (next_pc == TP_NO_INDEX) return;
        lower->program->instructions[next_pc].target = call_pc;
        lower->program->instructions[pd_pc].target   = lower->program->instruction_count;
        return;
    }

    case TP_OP_NOT: {
        const tp_ir *child0;
        tp_ir       *base;
        uint32_t     trigger;
        uint32_t     nr_pc;
        tp_lower_context body_ctx;
        if (ir->child_count != 2u || !tp_ir_subtree_has_ref(ir->children[1])) {
            uint32_t pc = tp_emit(lower, TP_VM_BYTE);
            if (pc != TP_NO_INDEX) {
                lower->program->instructions[pc].pattern = (tp_ir *)ir;
                lower->program->instructions[pc].flags   = seq_flag;
            }
            return;
        }
        child0 = ir->children[0];
        if (child0->op == TP_OP_REF) {
            const tp_token_def *tok = tp_lower_find_token(lower, child0->symbol);
            trigger = child0->symbol;
            base    = tok ? tok->pattern : 0;
        } else {
            trigger = TP_NO_SYMBOL;
            base    = (tp_ir *)child0;
        }
        nr_pc = tp_emit(lower, TP_VM_NOT_RULE);
        if (nr_pc == TP_NO_INDEX) return;
        lower->program->instructions[nr_pc].pattern = base;
        lower->program->instructions[nr_pc].symbol  = trigger;
        body_ctx.field        = ctx.field;
        body_ctx.alias        = ctx.alias;
        body_ctx.in_tail      = 0u;
        body_ctx.seq_item     = 0u;
        body_ctx.at_rule_root = 0u;
        tp_lower_ir(lower, ir->children[1], body_ctx);
        return;
    }

    case TP_OP_ANY:
    case TP_OP_CLASS:
    case TP_OP_CLASS_NAME:
    case TP_OP_NOT_KEYWORD: {
        uint32_t pc = tp_emit(lower, TP_VM_BYTE);
        if (pc != TP_NO_INDEX) {
            lower->program->instructions[pc].pattern = (tp_ir *)ir;
            lower->program->instructions[pc].flags   = seq_flag;
        }
        return;
    }

    default: {
        uint32_t pc = tp_emit(lower, TP_VM_OP_FAIL);
        if (pc != TP_NO_INDEX)
            lower->program->instructions[pc].flags = seq_flag;
        return;
    }
    }
}

void tp_count_tail_calls(const tp_program *program,
                         uint32_t *out_total, uint32_t *out_tail)
{
    uint32_t i, total = 0, tail = 0;
    if (program != 0) {
        for (i = 0; i < program->instruction_count; i++) {
            if (program->instructions[i].op != (uint16_t)TP_VM_CALL)
                continue;
            total++;
            if ((program->instructions[i].flags & TP_BC_FLAG_TAIL) != 0)
                tail++;
        }
    }
    if (out_total != 0) *out_total = total;
    if (out_tail  != 0) *out_tail  = tail;
}

void tp_grammar_tail_call_counts(const tinyparse_grammar *grammar,
                                 uint32_t *out_total, uint32_t *out_tail)
{
    tp_program *program;
    if (out_total != 0) *out_total = 0;
    if (out_tail  != 0) *out_tail  = 0;
    if (grammar == 0)
        return;
    program = tp_compile_program(grammar->arena, grammar, grammar->start_symbol);
    if (program == 0)
        return;
    tp_count_tail_calls(program, out_total, out_tail);
}

tp_program *tp_compile_program(tp_arena *arena,
                               const tinyparse_grammar *grammar,
                               uint32_t start_symbol)
{
    tp_program *program;
    tp_lower    lower;
    const tp_rule_def *start;
    tp_lower_context root_ctx;
    uint32_t i;

    program = (tp_program *)tp_alloc(arena, sizeof *program);
    if (program == 0)
        return 0;
    program->arena                = arena;
    program->instructions         = 0;
    program->instruction_count    = 0;
    program->instruction_capacity = 0;
    program->choices              = 0;
    program->choice_count         = 0;
    program->choice_capacity      = 0;
    program->choice_alts          = 0;
    program->choice_sources       = 0;
    program->choice_alt_count     = 0;
    program->choice_alt_capacity  = 0;
    program->start_program        = TP_NO_INDEX;
    program->grammar              = grammar;

    start = tp_lower_find_rule_def(grammar, start_symbol);
    if (start == 0)
        return program;

    lower.program         = program;
    lower.grammar         = grammar;
    lower.rules           = 0;
    lower.rule_count      = 0;
    lower.rule_capacity   = 0;
    lower.injects         = 0;
    lower.inject_count    = 0;
    lower.inject_capacity = 0;
    lower.rule_def_by_sym = 0;
    lower.token_by_sym    = 0;
    lower.work_by_sym     = 0;
    lower.sym_table_size  = 0;
    lower.has_recover     = tp_grammar_has_recover(grammar);
    lower.ok              = 1;

    if (grammar->interner.count > 0) {
        uint32_t sz = grammar->interner.count;
        const tp_rule_def  **r_tab = (const tp_rule_def **)tp_alloc(arena, sz * sizeof *r_tab);
        const tp_token_def **t_tab = (const tp_token_def **)tp_alloc(arena, sz * sizeof *t_tab);
        uint32_t            *w_tab = (uint32_t *)tp_alloc_raw(arena, sz * sizeof *w_tab);
        if (r_tab != 0 && t_tab != 0 && w_tab != 0) {
            for (i = 0; i < sz; i++)
                w_tab[i] = TP_NO_INDEX;
            for (i = 0; i < grammar->rule_count; i++)
                if (grammar->rules[i].symbol < sz)
                    r_tab[grammar->rules[i].symbol] = &grammar->rules[i];
            for (i = 0; i < grammar->token_count; i++)
                if (grammar->tokens[i].symbol < sz)
                    t_tab[grammar->tokens[i].symbol] = &grammar->tokens[i];
            lower.rule_def_by_sym = r_tab;
            lower.token_by_sym    = t_tab;
            lower.work_by_sym     = w_tab;
            lower.sym_table_size  = sz;
        }
    }

    /* Lower the start rule body at pc 0, terminated by TP_VM_HALT. */
    program->start_program = 0;
    root_ctx.field        = TP_NO_SYMBOL;
    root_ctx.alias        = TP_NO_SYMBOL;
    root_ctx.in_tail      = 1u;
    root_ctx.seq_item     = 0u;
    root_ctx.at_rule_root = 0u;
    tp_lower_ir(&lower, start->body, root_ctx);
    if (!lower.ok || tp_emit(&lower, TP_VM_HALT) == TP_NO_INDEX)
        return 0;

    /* Lower every reachable rule body (ending in RET) and inject region body
    ** (ending in HALT) until both worklists drain: an inject region may call
    ** rules not referenced outside it, and those rules may contain injects. */
    {
        uint32_t rule_i = 0;
        uint32_t inject_i = 0;
        while (rule_i < lower.rule_count || inject_i < lower.inject_count) {
            while (rule_i < lower.rule_count) {
                tp_lower_context body_ctx;
                lower.rules[rule_i].body_pc = program->instruction_count;
                body_ctx.field        = TP_NO_SYMBOL;
                body_ctx.alias        = TP_NO_SYMBOL;
                body_ctx.in_tail      = 1u;
                body_ctx.seq_item     = 0u;
                body_ctx.at_rule_root = 1u;
                tp_lower_ir(&lower, lower.rules[rule_i].def->body, body_ctx);
                if (!lower.ok || tp_emit(&lower, TP_VM_RET) == TP_NO_INDEX)
                    return 0;
                rule_i++;
            }
            while (inject_i < lower.inject_count) {
                uint32_t region_pc = program->instruction_count;
                tp_lower_context reg_ctx;
                reg_ctx.field        = TP_NO_SYMBOL;
                reg_ctx.alias        = TP_NO_SYMBOL;
                reg_ctx.in_tail      = 0u;
                reg_ctx.seq_item     = 0u;
                reg_ctx.at_rule_root = 0u;
                tp_lower_ir(&lower, lower.injects[inject_i].region, reg_ctx);
                if (!lower.ok || tp_emit(&lower, TP_VM_HALT) == TP_NO_INDEX)
                    return 0;
                program->instructions[lower.injects[inject_i].insn_pc].target = region_pc;
                inject_i++;
            }
        }
    }

    /* Patch every TP_VM_CALL target from worklist index to final body_pc. */
    for (i = 0; i < program->instruction_count; i++) {
        if (program->instructions[i].op == (uint16_t)TP_VM_CALL) {
            uint32_t r = program->instructions[i].target;
            program->instructions[i].target = lower.rules[r].body_pc;
        }
    }
    if (lower.rule_count > 0) {
        uint32_t *syms = (uint32_t *)tp_alloc_raw(arena, lower.rule_count * sizeof *syms);
        uint32_t *pcs  = (uint32_t *)tp_alloc_raw(arena, lower.rule_count * sizeof *pcs);
        if (syms != 0 && pcs != 0) {
            for (i = 0; i < lower.rule_count; i++) {
                syms[i] = lower.rules[i].symbol;
                pcs[i]  = lower.rules[i].body_pc;
            }
            program->rule_symbols = syms;
            program->rule_pcs     = pcs;
            program->rule_count   = lower.rule_count;
        }
    }
    return program;
}
