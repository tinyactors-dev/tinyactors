/*
** vm.c -- the bytecode VM dispatch loop (W59), the tinyparse engine.
**
** A flat dispatch loop over the bytecode tp_compile_program lowers (see
** vmcompile.c), driving the tree builder (tp_tree_builder_*) and the token matcher
** (tp_token_match_memo, first-byte dispatch). Since W14-5 this is the SOLE engine:
** the recursive-descent IR interpreter that once lived in parse.c was retired once
** the VM was the only production path. The concrete syntax tree the
** VM builds is byte-identical to the C-compiled parser's (mise run gate:cc-diff),
** with the conformance suite (296 independent expected outputs) the standing
** correctness anchor. The VM replaces a per-node C call frame and pointer chase
** with one loop over a contiguous instruction stream and explicit, arena-grown
** control stacks.
**
** The control stack is the explicit form of the recursion a recursive descent
** would use: each frame is an in-progress combinator (a seq stepping through its
** children, a choice trying alternatives, a repeat iterating, a rule whose body is
** running) with the marks it would have held in C locals -- the saved builder
** count, input position, and child-sink count -- so backtracking restores them and
** FAIL unwinds without the C stack. Terminals, extras, recovery, lexical goals,
** and reserved words are handled by dedicated helpers below.
**
** W14-6: the dispatch is now FULLY iterative. The earlier cut still C-recursed per
** rule call (tp_vm_run -> tp_vm_run_call -> tp_vm_run), so a deeply nested input
** overflowed the C stack. The driver below (tp_vm_run) drives EVERY combinator --
** rule calls included -- on one explicit, arena-backed frame stack, so a ~200k-deep
** input grows the arena instead of crashing (mise run gate:vm-nocrash). It is
** the single source of truth: the generated compiled parser (emitparser.c) calls
** this same tp_vm_run rather than emitting its own loop. A CALL the lowerer marks
** tail-position is exploited via FIELD/ALIAS frame reuse (see the driver comment).
**
** Freestanding: every stack grows from the parse arena.
*/
#include "internal.h"

#ifdef TP_DEBUG_INTERN_GUARD
#include <assert.h>
#endif

/* ** The tp_vm_sink, tp_rule_slot, tp_rule_memo, tp_vm_state and tp_vm_signal
** types now live in internal.h so the compiled recursive-descent C the emitter
** generates (W14-3) shares the same runtime. vm.c keeps the helpers' bodies and
** the dispatch loop; the generated parser calls the same helpers but bakes the
** rule structure into C control flow instead of interpreting tp_vm_run. */

/* ** Append a node index to a sink, growing geometrically. Returns 0 on OOM.
** Geometric growth policy (start 8, double), matching the tree builder's so the
** arena layout and any downstream behaviour stay predictable. */
/* ** The slow path of tp_vm_sink_push (the geometric grow), factored out so the
** inline fast path in internal.h stays a tiny append. Returns 0 on OOM. */
int tp_vm_sink_grow(tp_arena *arena, tp_vm_sink *sink)
{
    uint32_t nc = sink->capacity == 0 ? 8 : sink->capacity * 2;
    /* RAW: the live prefix [0,count) is copied in below and every later slot is
    ** written before it is read (count grows one at a time), so zeroing the
    ** block would be wasted (W16-1). */
    uint32_t *grown = (uint32_t *)tp_alloc_raw(arena, nc * sizeof *grown);
    uint32_t i;
    if (grown == 0)
        return 0;
    for (i = 0; i < sink->count; i++)
        grown[i] = sink->items[i];
    sink->items    = grown;
    sink->capacity = nc;
    return 1;
}

/* ** The injection splice (W62) pushes its injection node into the active child
** sink through a generic callback (tp_inject_run), so inject.c needs no knowledge
** of tp_vm_sink. This bundles the arena and the sink the callback writes through. */
typedef struct tp_vm_inject_sink {
    tp_tree_builder *builder;
    tp_arena        *arena;
    tp_vm_sink      *sink;
} tp_vm_inject_sink;

/* ** Append callback for tp_inject_run: push one node index into the bundled VM
** sink. Returns 1 on success, 0 on allocation failure. */
static int tp_vm_inject_sink_append(void *sink_user, uint32_t node_index)
{
    tp_vm_inject_sink *bundle = (tp_vm_inject_sink *)sink_user;
    if (bundle->sink == 0)
        return 1;
    return tp_vm_sink_push(bundle->builder, bundle->arena, bundle->sink,
                           node_index);
}

/* ** The rule memo (W67) is keyed by (program index, offset, lexical goal,
** field, alias): a rule body produces the same verdict every time it is retried,
** so the verdict is cached and a later attempt short-circuits instead of
** re-descending the body. A FAILURE caches just the verdict; a SUCCESS caches a
** self-contained SNAPSHOT of the subtree it built (relocated to base 0), which
** replaying copies into the builder as FRESH nodes. Both verdicts are cached only
** when no recovery is armed, no_extras is clear, and the body emitted no
** diagnostic. The tp_rule_slot / tp_rule_memo / tp_vm_state types now live in
** internal.h (shared with the generated recursive-descent C). */

/* ** The slot verdict codes (TP_RULE_FAIL/SUCCESS/SEEN) and the snapshot
** threshold (TP_RULE_MEMO_MIN_SUBTREE) now live in internal.h so the generated
** compiled parser (emitparser.c), which inlines the CALL memo logic into its
** explicit-stack frame machine, reproduces the same verdicts byte-for-byte. */

/* ** Round up to a power of two (mirrors tp_round_pow2 in token.c). */
static uint32_t tp_vm_round_pow2(uint32_t n)
{
    uint32_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

/* ** Allocate the rule memo's tables, sized to the input. On allocation failure
** the table is left empty (capacity 0), which simply disables memoisation. The
** allocation is the input-scaled `live' column whose zeroing (one byte per slot,
** pow2(2*input+64) for a clean parse) was the single largest memset in the profile.
** It is split out of the init so the COMMON CASE -- a clean, linear parse that
** never goes super-linear -- can skip it entirely (W17-GOAL): the memo is dormant
** until tp_vm_call_enter flips memo_active on, and only then is the table built.
** Returns 1 if the memo is usable (capacity != 0), 0 otherwise. */
static int tp_rule_memo_ensure(tp_rule_memo *memo)
{
    uint32_t cap;
    if (memo->capacity != 0)
        return 1;            /* already allocated */
    cap = tp_vm_round_pow2(memo->pending_length * 2u + 64u);
    /* The slot table is RAW: read only after the `live' column reports a slot
    ** occupied, so clearing it would be a memset the parse discards. Only the
    ** one-byte-per-slot `live' column is zeroed, which marks every slot empty
    ** -- this dormant table's zeroing dominated the profile once the token memo
    ** was fixed (W15-1). */
    memo->slots = (tp_rule_slot *)tp_alloc_raw(memo->arena, cap * sizeof *memo->slots);
    memo->live  = (uint8_t *)tp_alloc(memo->arena, cap * sizeof *memo->live);
    if (memo->slots == 0 || memo->live == 0) {
        memo->slots    = 0;
        memo->live     = 0;
        memo->capacity = 0;
        memo->mask     = 0;
        return 0;
    }
    memo->capacity = cap;
    memo->mask     = cap - 1;
    return 1;
}

/* ** Prepare the rule memo for a parse WITHOUT allocating its tables: record the
** arena and the size the input wants, and leave the table empty (capacity 0). A
** clean parse, which never activates the memo, then never allocates or zeroes the
** input-scaled `live' column at all (W17-GOAL). tp_rule_memo_ensure builds the
** tables the first time the parse goes super-linear; the differential's force-on
** path calls ensure right after this so the replay path is exercised. */
static void tp_rule_memo_init(tp_rule_memo *memo, tp_arena *arena,
                              uint32_t input_length)
{
    memo->arena          = arena;
    memo->count          = 0;
    memo->slots          = 0;
    memo->live           = 0;
    memo->capacity       = 0;
    memo->mask           = 0;
    memo->pending_length = input_length;
}

/* ** Hash a memo key. */
static uint32_t tp_rule_memo_hash(const tp_rule_key *key)
{
    uint32_t h = 2166136261u;
    h = (h ^ key->program) * 16777619u;
    h = (h ^ key->offset)  * 16777619u;
    h = (h ^ key->goal)    * 16777619u;
    h = (h ^ key->context) * 16777619u;
    h = (h ^ key->field)   * 16777619u;
    h = (h ^ key->alias)   * 16777619u;
    return h;
}

/* ** Whether two memo keys are the same key. */
static int tp_rule_key_equal(const tp_rule_key *a, const tp_rule_key *b)
{
    return a->program == b->program && a->offset == b->offset &&
           a->goal == b->goal && a->context == b->context &&
           a->field == b->field && a->alias == b->alias;
}

/* ** Whether a probed rule slot is occupied. Occupancy is the memo's `live'
** column, not a field in the (raw) slot, so callers must ask here rather than
** read the slot directly -- an empty slot's fields are uninitialised (W15-1).
** A NULL slot (a full table) is treated as not live. */
int tp_rule_slot_live(const tp_rule_memo *memo, const tp_rule_slot *slot)
{
    if (slot == 0)
        return 0;
    return memo->live[(uint32_t)(slot - memo->slots)] != 0;
}

/* ** Probe for a key: returns the matching occupied slot, the empty slot where
** it would be inserted, or NULL when the table is full. Occupancy is read from
** the `live' column (tp_rule_slot_live), never from the raw slot. */
tp_rule_slot *tp_rule_memo_probe(tp_rule_memo *memo, const tp_rule_key *key)
{
    uint32_t i = tp_rule_memo_hash(key) & memo->mask;
    uint32_t steps = 0;
    while (steps <= memo->mask) {
        tp_rule_slot *slot = &memo->slots[i];
        if (!memo->live[i])
            return slot;
        if (tp_rule_key_equal(&slot->key, key))
            return slot;
        i = (i + 1) & memo->mask;
        steps++;
    }
    return 0;
}

/* ** Double the rule memo's tables and re-insert every live key. The table is
** first sized to the input, but the number of keys a parse produces is not bounded
** by the input length: every rule program, under every field, alias and lexical
** goal, can be tried at the same offset. A grammar with a thousand programs fills a
** table sized for a short input almost at once, and a table that stops admitting
** keys stops bounding the re-descent -- an unclosed `(' in std.typescript then
** costs twice as much per byte. So the table grows like any hash table, out of
** the parser arena; the old arrays are simply abandoned there (the arena frees
** them with the parser), which keeps the total at most twice the final table.
** Returns 1 on success, 0 if the new tables could not be allocated (the old
** table is kept and simply stops admitting keys, as before). */
static int tp_rule_memo_grow(tp_rule_memo *memo)
{
    tp_rule_memo   grown = *memo;
    uint32_t       i;
    if (memo->capacity > 0x7FFFFFFFu / 2u ||
        (size_t)memo->capacity * 2u > ((size_t)-1) / sizeof *memo->slots)
        return 0;
    grown.capacity = memo->capacity * 2u;
    grown.mask     = grown.capacity - 1u;
    grown.count    = 0;
    grown.slots = (tp_rule_slot *)tp_alloc_raw(memo->arena,
                                               grown.capacity * sizeof *grown.slots);
    grown.live  = (uint8_t *)tp_alloc(memo->arena, grown.capacity * sizeof *grown.live);
    if (grown.slots == 0 || grown.live == 0)
        return 0;
    for (i = 0; i < memo->capacity; i++) {
        const tp_rule_slot *old = &memo->slots[i];
        tp_rule_slot       *slot;
        if (!memo->live[i])
            continue;
        slot = tp_rule_memo_probe(&grown, &old->key);
        *slot = *old;
        grown.live[(uint32_t)(slot - grown.slots)] = 1;
        grown.count++;
    }
    *memo = grown;
    return 1;
}

/* ** Record a verdict at a probed empty slot. Past ~3/4 load the table doubles
** (tp_rule_memo_grow) so probe chains stay short and every key is still admitted;
** only when the arena cannot supply the larger table does a key go unrecorded.
** `entry' holds the key and the verdict; for a success, its snapshot,
** snap_count and end carry the subtree. */
void tp_rule_memo_store(tp_rule_memo *memo, tp_rule_slot *slot,
                        const tp_rule_slot *entry)
{
    if (slot == 0)
        return;
    if (tp_rule_slot_live(memo, slot)) {
        /* In-place upgrade: a SEEN success becoming a snapshotted SUCCESS. The
        ** key already occupies this slot, so no new insertion and no load check. */
        if (slot->matched == TP_RULE_SEEN && entry->matched == TP_RULE_SUCCESS)
            *slot = *entry;
        return;
    }
    if (memo->count >= memo->capacity - (memo->capacity >> 2)) {
        if (!tp_rule_memo_grow(memo))
            return;
        slot = tp_rule_memo_probe(memo, &entry->key);
    }
    *slot = *entry;
    memo->live[(uint32_t)(slot - memo->slots)] = 1;
    memo->count++;
}

/* ** Snapshot the subtree the builder holds in [root, end_count) into a fresh,
** self-contained array whose internal node references are relocated to base 0
** (so the root sits at index 0). Returns the array (and its size through
** *out_count) or NULL on allocation failure / an empty range. The builder's own
** nodes are left untouched. */
tp_node *tp_vm_snapshot_subtree(tp_tree_builder *builder, uint32_t root,
                                uint32_t end_count, uint32_t *out_count)
{
    uint32_t size = end_count - root;
    tp_node *snap;
    uint32_t i;
    if (size == 0)
        return 0;
    snap = (tp_node *)tp_alloc(builder->arena, size * sizeof *snap);
    if (snap == 0)
        return 0;
    for (i = 0; i < size; i++) {
        tp_node n = builder->nodes[root + i];
        if (n.parent != TP_NO_INDEX)
            n.parent -= root;
        if (n.first_child != TP_NO_INDEX)
            n.first_child -= root;
        if (n.next_sibling != TP_NO_INDEX)
            n.next_sibling -= root;
        snap[i] = n;
    }
    *out_count = size;
    return snap;
}

/* ** Replay a cached success: copy the snapshot subtree into the builder as fresh
** nodes (relocating its base-0 references to the new base), append the copied
** root to the sink, and advance the cursor to the cached end offset. The copy is
** independent of every other use, so the caller's later link step mutates only
** this copy. Returns 1 on success, 0 on allocation failure. */
int tp_vm_replay_success(tp_vm_state *state, tp_vm_sink *sink,
                         const tp_rule_slot *slot)
{
    tp_tree_builder *builder = &state->parser->builder;
    uint32_t base = builder->count;
    uint32_t i;
    for (i = 0; i < slot->snap_count; i++) {
        const tp_node *s = &slot->snapshot[i];
        uint32_t idx = tp_tree_builder_push(builder, s->kind, s->field,
                                            s->start_byte, s->end_byte,
                                            TP_NO_INDEX);
        tp_node *d;
        if (idx == TP_NO_INDEX)
            return 0;
        d = &builder->nodes[idx];
        d->parent       = (s->parent == TP_NO_INDEX) ? TP_NO_INDEX
                                                     : s->parent + base;
        d->first_child  = (s->first_child == TP_NO_INDEX) ? TP_NO_INDEX
                                                          : s->first_child + base;
        d->next_sibling = (s->next_sibling == TP_NO_INDEX) ? TP_NO_INDEX
                                                           : s->next_sibling + base;
        d->child_count  = s->child_count;
        d->flags        = s->flags;
        d->language_tag = s->language_tag;
    }
    if (sink != 0 && !tp_vm_sink_push(&state->parser->builder,
                                      state->parser->arena, sink, base))
        return 0;
    state->position = slot->end;
    return 1;
}

/* ====================================================================== */
/* The executor helpers, over VM state. (These were once mirrored by the   */
/* recursive IR interpreter in parse.c, retired in W14-5; the rationale     */
/* that lived alongside it now lives at each helper below.)                 */
/* ====================================================================== */

/* ** Build the grammar's token-by-symbol index (W66): an array indexed by symbol
** id holding each token def, so tp_vm_find_token is O(1) instead of a linear scan
** over the token table on every terminal match. Built once and cached on the
** grammar (a runtime cache like vm_program). On allocation failure the index is
** left NULL and tp_vm_find_token falls back to the scan, so it is purely an
** optimization. */
static void tp_vm_build_token_index(tinyparse_grammar *grammar)
{
    uint32_t i, max_symbol = 0, size;
    tp_token_def **index;
    if (grammar->token_count == 0)
        return;
    for (i = 0; i < grammar->token_count; i++)
        if (grammar->tokens[i].symbol != TP_NO_SYMBOL &&
            grammar->tokens[i].symbol > max_symbol)
            max_symbol = grammar->tokens[i].symbol;
    size = max_symbol + 1;
    index = (tp_token_def **)tp_alloc(grammar->arena, size * sizeof *index);
    if (index == 0)
        return; /* fall back to the linear scan */
    for (i = 0; i < grammar->token_count; i++) {
        uint32_t sym = grammar->tokens[i].symbol;
        if (sym != TP_NO_SYMBOL && sym < size)
            index[sym] = &grammar->tokens[i];
    }
    grammar->token_index      = index;
    grammar->token_index_size = size;
}

/* ** Build the grammar's hidden-rule-by-symbol index (W17-FLAT): a byte array
** indexed by symbol id holding 1 for a rule marked TP_RULE_HIDDEN and 0
** otherwise, so the shared node-close path resolves "is this rule hidden?" in
** O(1) instead of scanning the rule table per close. Built once and cached on the
** grammar (a runtime cache like token_index). On allocation failure the index is
** left NULL and tp_grammar_rule_hidden returns 0, so a hidden rule simply stays
** visible -- sound, merely un-collapsed. */
static void tp_vm_build_hidden_index(tinyparse_grammar *grammar)
{
    uint32_t i, max_symbol = 0, size, any = 0;
    uint8_t *index;
    grammar->hidden_index_built = 1;
    for (i = 0; i < grammar->rule_count; i++) {
        if ((grammar->rules[i].flags & TP_RULE_HIDDEN) == 0)
            continue;
        any = 1;
        if (grammar->rules[i].symbol != TP_NO_SYMBOL &&
            grammar->rules[i].symbol > max_symbol)
            max_symbol = grammar->rules[i].symbol;
    }
    if (!any)
        return; /* no hidden rule: leave the index NULL (lookup returns 0) */
    size  = max_symbol + 1;
    index = (uint8_t *)tp_alloc(grammar->arena, size * sizeof *index);
    if (index == 0)
        return; /* fall back to treating every rule as visible */
    for (i = 0; i < size; i++)
        index[i] = 0;
    for (i = 0; i < grammar->rule_count; i++) {
        uint32_t sym = grammar->rules[i].symbol;
        if ((grammar->rules[i].flags & TP_RULE_HIDDEN) == 0 ||
            sym == TP_NO_SYMBOL || sym >= size)
            continue;
        /* Bit 0 marks a hidden rule (the W17-FLAT exit-time collapse candidate);
        ** bit 1 additionally marks a TRANSPARENT_ALWAYS rule (W17-RECLAIM), whose
        ** wrapper node the entry path skips outright. The two share one byte array
        ** so the hot path is still a single read. */
        index[sym] = TP_RULE_HIDDEN;
        if (grammar->rules[i].flags & TP_RULE_TRANSPARENT_ALWAYS)
            index[sym] |= TP_RULE_TRANSPARENT_ALWAYS;
    }
    grammar->hidden_index      = index;
    grammar->hidden_index_size = size;
}

/* ** Build the hidden-rule index once (W17-FLAT). Idempotent: the
** `hidden_index_built' flag makes a second call a no-op, so it is cheap to call
** unconditionally before each parse loop. */
void tp_grammar_build_hidden_index(tinyparse_grammar *grammar)
{
    if (!grammar->hidden_index_built)
        tp_vm_build_hidden_index(grammar);
}

/* ** Build the grammar's caches once per grammar: the O(1) token-by-symbol index
** (W66); the extras lead-byte fast-path set (W16-1), so the per-terminal
** consume_extras can reject a non-extra cursor byte in O(1); and the O(1)
** hidden-rule-by-symbol index (W17-FLAT), so the shared node-close can decide
** collapse with one array read. Shared by the VM and the generated parser (both
** run tp_vm_state_init), so they flatten identically, and by tp_grammar_freeze. */
void tp_grammar_build_caches(tinyparse_grammar *grammar)
{
    if (grammar->token_index == 0)
        tp_vm_build_token_index(grammar);
    if (grammar->extras_lead_state == 0)
        tp_extras_lead_build(grammar);
    tp_grammar_build_hidden_index(grammar);
}

/* ** True when `symbol' names a hidden rule (W17-FLAT): one array read against the
** index tp_grammar_build_hidden_index already built. Returns 0 when no rule is
** hidden or the index was not built. */
int tp_grammar_rule_hidden(const tinyparse_grammar *grammar, uint32_t symbol)
{
    if (grammar->hidden_index != 0 && symbol < grammar->hidden_index_size)
        return (grammar->hidden_index[symbol] & TP_RULE_HIDDEN) != 0;
    return 0;
}

/* ** Find a token definition by symbol, or NULL. Uses the O(1) token index when
** built (the common case); falls back to a linear scan otherwise. */
static const tp_token_def *tp_vm_find_token(const tinyparse_grammar *grammar,
                                            uint32_t symbol)
{
    uint32_t i;
    if (grammar->token_index != 0) {
        if (symbol < grammar->token_index_size)
            return grammar->token_index[symbol];
        return 0;
    }
    for (i = 0; i < grammar->token_count; i++)
        if (grammar->tokens[i].symbol == symbol)
            return &grammar->tokens[i];
    return 0;
}

/* ** Resolve a terminal reference under the active lexical goal: when the active
** goal redirects this trigger to a different token, return that token (so the same
** lexeme scans differently in this context), else NULL. */
static const tp_token_def *tp_vm_goal_redirect(const tp_vm_state *state,
                                               uint32_t trigger_symbol)
{
    const tinyparse_grammar *grammar = state->grammar;
    uint32_t i;
    if (state->active_goal == TP_NO_SYMBOL || grammar->lex_goal_count == 0)
        return 0;
    for (i = 0; i < grammar->lex_goal_count; i++) {
        if (grammar->lex_goals[i].goal_symbol == state->active_goal &&
            grammar->lex_goals[i].trigger_symbol == trigger_symbol) {
            uint32_t j;
            uint32_t target = grammar->lex_goals[i].target_symbol;
            for (j = 0; j < grammar->token_count; j++)
                if (grammar->tokens[j].symbol == target)
                    return &grammar->tokens[j];
            return 0;
        }
    }
    return 0;
}

/* ** Resolve a lexical-goal redirect for a PARAMETRIZED entry (the Phase-8 heredoc
** hook). Returns 1 and sets *out_pat / *out_kind when `trigger' resolves, under the
** active goal, to a parametrized lex-goal entry WITH a pattern currently on its
** stack; 0 otherwise (not a trigger, not parametrized, or the stack is empty). On
** the 0 path the caller falls through to the static redirect / base pattern -- and
** the parametrized token's base pattern is an empty class that never matches, so an
** empty stack (depth 0) yields no match, exactly the spec's "depth zero -> ERROR"
** behaviour, with no special-casing here.
**
** The emitted leaf KIND is the trigger symbol itself (the parametrized token), not
** a redirect target: the instantiated literal carries TP_NO_SYMBOL, so the kind
** must come from here. The entry's compact index (count of parametrized entries
** before it in lex_goals[]) selects the param stack. */
static int tp_vm_goal_redirect_param(const tp_vm_state *state, uint32_t trigger,
                                     const tp_ir **out_pat, uint32_t *out_kind)
{
    const tinyparse_grammar *grammar = state->grammar;
    uint32_t i, compact = 0;
    if (state->active_goal == TP_NO_SYMBOL || grammar->lex_goal_count == 0)
        return 0;
    for (i = 0; i < grammar->lex_goal_count; i++) {
        if (!grammar->lex_goals[i].is_parametrized) {
            /* Static entries do not consume a compact index and are handled by the
            ** static tp_vm_goal_redirect path. */
            continue;
        }
        if (grammar->lex_goals[i].goal_symbol == state->active_goal &&
            grammar->lex_goals[i].trigger_symbol == trigger) {
            tp_param_stack *stack = state->parser->param_stacks
                ? &state->parser->param_stacks[compact] : 0;
            if (stack != 0 && stack->depth > 0) {
                *out_pat  = stack->patterns[stack->depth - 1];
                *out_kind = trigger;
                return 1;
            }
            return 0; /* depth 0 -> base empty-class -> no match */
        }
        compact++;
    }
    return 0;
}

/* ** Append one held `attach: leading' trivia span, growing the buffer
** geometrically. Returns 1, or 0 on allocation failure. The span is NOT yet a tree
** node -- it materializes only at the next flush (tp_vm_flush_held). */
static int tp_vm_hold_extra(tp_vm_state *state, uint32_t symbol,
                            uint32_t start, uint32_t end)
{
    if (state->held_count == state->held_capacity) {
        uint32_t new_cap = state->held_capacity == 0 ? 8
                                                     : state->held_capacity * 2;
        tp_held_extra *grown = (tp_held_extra *)tp_alloc(
            state->parser->arena, new_cap * sizeof *grown);
        uint32_t i;
        if (grown == 0)
            return 0;
        for (i = 0; i < state->held_count; i++)
            grown[i] = state->held[i];
        state->held          = grown;
        state->held_capacity = new_cap;
    }
    state->held[state->held_count].symbol = symbol;
    state->held[state->held_count].start  = start;
    state->held[state->held_count].end    = end;
    state->held_count++;
    return 1;
}

/* ** Flush every held `attach: leading' trivia into `sink' as leaf nodes, in held
** order, then clear the buffer. See the declaration in internal.h. */
int tp_vm_flush_held(tp_vm_state *state, tp_vm_sink *sink)
{
    uint32_t i;
    if (tp_vm_held_pending(state) == 0)
        return 1;
    for (i = state->held_base; i < state->held_count; i++) {
        uint32_t node = tp_tree_builder_push(
            &state->parser->builder, state->held[i].symbol, TP_NO_SYMBOL,
            state->held[i].start, state->held[i].end, TP_NO_INDEX);
        if (node == TP_NO_INDEX)
            return 0;
        if (sink != 0 && !tp_vm_sink_push(&state->parser->builder,
                                          state->parser->arena, sink, node))
            return 0;
        /* A flushed comment IS materialized content of THIS sink (a real sibling), so
        ** it advances the content high-water mark past its bytes. */
        if (state->held[i].end > state->content_end)
            state->content_end = state->held[i].end;
    }
    state->held_base = state->held_count;
    return 1;
}

/* ** Consume extras (trivia/skip/error tokens) at the current position: trivia and
** error become leaf nodes appended to `sink', skip is dropped, error also raises a
** diagnostic; the per-position "no extras" memo short-circuits revisits. A trivia
** kind marked `attach: leading' is HELD (tp_vm_hold_extra) instead of linked, and the
** held buffer is flushed into `sink' at entry so a comment a closing node tried to
** claim re-emerges ahead of the next sibling. Returns 0 only on allocation failure. */
int tp_vm_consume_extras(tp_vm_state *state, tp_vm_sink *sink)
{
    const tinyparse_grammar *grammar = state->grammar;
    int progress = 1;
    uint32_t start = state->position;
    int memoable;
    /* Flush any held `attach: leading' trivia FIRST: this consume sits at a sibling
    ** boundary (a rule entry or a terminal), so a comment held when the previous node
    ** closed lands here, ahead of the node about to fill this sink. Done before every
    ** other early return so the buffer drains at the boundary even when the cursor byte
    ** begins no further extra. */
    if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, sink))
        return 0;
    if (state->no_extras)
        return 1;
    /* W16-1/W16-GOAL fast path FIRST: at the overwhelming majority of positions the
    ** cursor byte begins no extra (an identifier/operator/string byte, not
    ** whitespace or a comment opener). One lead-byte bitset probe proves that and
    ** returns, skipping the per-entry token-match loop AND the extras-memo machinery
    ** -- the bitset reject is itself O(1), so caching it (a write per terminal) was
    ** pure memory traffic. The lead set is sound (the union of every extra's
    ** first-byte set, disabled when an extra's lead byte cannot be pinned down), so a
    ** byte outside it provably begins no extra and the cursor stays put. Ordering
    ** this ahead of the memoable computation makes the dominant no-extra case the
    ** cheapest path through the function. */
    if (!grammar->extras_lead_open && grammar->extras_lead_state) {
        if (start >= state->length)
            return 1; /* end of input: no extra can match */
        {
            uint8_t b = state->input[start];
            if (((grammar->extras_lead[b >> 3] >> (b & 7)) & 1) == 0)
                return 1; /* this byte begins no extra: nothing to consume */
        }
    }
    /* A byte that COULD begin an extra: fall to the full scan. The extras memo
    ** short-circuits a position already proven to consume no extra (e.g. a comment
    ** opener `/` that turned out to be a divide, revisited on a backtrack). */
    memoable = (state->active_goal == TP_NO_SYMBOL &&
                state->extras_memo.marks != 0 &&
                start < state->extras_memo.length);
    if (memoable && state->extras_memo.marks[start] != 0)
        return 1;
    /* W17-2 baked extras fast path: the generated parser supplies a baked scanner
    ** that finds the first matching extra (in table order) and its end without the
    ** token VM. The matched extra's policy / node / diagnostic logic below is shared
    ** verbatim, so the tree and diagnostics are byte-identical.
    **
    ** W18-EXTRAS: the baked scanner runs REGARDLESS of the active lexical goal. A
    ** lexical goal is purely about a TERMINAL REFERENCE in a rule body: under a goal,
    ** tp_vm_goal_redirect rewrites a trigger terminal to a different token (the
    ** regex-vs-divide, template-body, JSX-text mechanism). An EXTRA is never a goal
    ** trigger nor target -- the extras loop matches each extra's fixed pattern
    ** directly and never redirects -- so which bytes are trivia (whitespace,
    ** comments) does not depend on the goal at all. The generic fallback below even
    ** passes memo=0, so the `goal' it forwards to tp_token_match_memo (which uses it
    ** only as a memo-probe key) is dead. The earlier `active_goal == TP_NO_SYMBOL'
    ** guard was therefore conservative, not load-bearing: the baked scanner and the
    ** generic loop produce byte-identical spans in both the goal and no-goal cases.
    ** Dropping the guard lets the straight-line scanner replace the per-extra
    ** token_match_memo->token_run loop in the goal-active path -- which, in TSX, is
    ** almost everywhere a lexical goal is live. The per-position extras memo stays
    ** gated to the no-goal case (its `memoable' flag is computed there), unchanged. */
    if (state->extras_match != 0) {
        while (progress) {
            uint32_t e = 0;
            uint32_t end = 0;
            if (!grammar->extras_lead_open && grammar->extras_lead_state) {
                if (state->position >= state->length)
                    break;
                {
                    uint8_t b = state->input[state->position];
                    if (((grammar->extras_lead[b >> 3] >> (b & 7)) & 1) == 0)
                        break;
                }
            }
            progress = 0;
            if (!state->extras_match(state->parser->engine, state->input,
                                     state->length, state->position, &e, &end))
                break;
            if (end == state->position)
                break;
            if (grammar->extras[e].policy == TP_EXTRA_TRIVIA &&
                (grammar->extras[e].attach == TP_EXTRA_ATTACH_LEADING ||
                 tp_vm_held_pending(state) != 0)) {
                /* Hold this span when it is `attach: leading' OR when a leading comment
                ** is already held: everything after a held comment belongs to the NEXT
                ** sibling, so attaching it here would extend the closing node across the
                ** floated comment and overlap it. Both re-emerge in held order at the
                ** next sibling boundary. content_end does NOT advance -- these bytes are
                ** not content of the node now closing. */
                if (!tp_vm_hold_extra(state, grammar->extras[e].token_symbol,
                                      state->position, end))
                    return 0;
            } else {
                if (grammar->extras[e].policy != TP_EXTRA_SKIP) {
                    uint32_t node = tp_tree_builder_push(
                        &state->parser->builder, grammar->extras[e].token_symbol,
                        TP_NO_SYMBOL, state->position, end, TP_NO_INDEX);
                    if (node == TP_NO_INDEX)
                        return 0;
                    if (sink != 0 && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))
                        return 0;
                    if (grammar->extras[e].policy == TP_EXTRA_ERROR)
                        tp_diag_error(&state->parser->diagnostics, "extra.error",
                                      "error: unexpected input",
                                      state->position, end, "unexpected here");
                }
                /* An attached trivia / skip / error extra is consumed content of the
                ** enclosing node, so it advances the content high-water mark. */
                state->content_end = end;
            }
            state->position = end;
            progress = 1;
        }
        if (memoable && state->position == start)
            state->extras_memo.marks[start] = 1;
        return 1;
    }
    if (state->extras_plan != 0 && state->extras_plan->lead_closed) {
        const tp_extras_plan *plan = state->extras_plan;
        while (progress) {
            uint32_t pos = state->position;
            uint32_t e;
            uint8_t b;
            if (pos >= state->length)
                break;
            b = state->input[pos];
            if (((plan->lead_bits[b >> 3] >> (b & 7)) & 1u) == 0u)
                break;
            progress = 0;

            /* Fast in-place scan for extras[0] leading single-byte whitespace class. */
            if (plan->has_space_fast && plan->space_rest_closed &&
                (plan->entries[0].policy == (uint8_t)TP_EXTRA_SKIP ||
                 (plan->entries[0].policy == (uint8_t)TP_EXTRA_TRIVIA &&
                  plan->entries[0].attach != (uint8_t)TP_EXTRA_ATTACH_LEADING &&
                  tp_vm_held_pending(state) == 0))) {
                if (plan->space_fast_bytes[b]) {
                    uint32_t end = pos + 1u;
                    while (end < state->length && plan->space_fast_bytes[state->input[end]])
                        end++;
                    if (plan->has_space_rest && end < state->length &&
                        plan->space_rest_bytes[state->input[end]]) {
                        uint32_t ti = plan->entries[0].token_index;
                        if (ti == TP_NO_INDEX ||
                            !tp_token_match_memo(state->parser->engine,
                                                 grammar->tokens[ti].pattern,
                                                 state->input, state->length,
                                                 pos, state->active_goal, 0, &end) ||
                            end <= pos)
                            end = pos;
                    }
                    if (end > pos) {
                        if (plan->entries[0].policy != (uint8_t)TP_EXTRA_SKIP) {
                            uint32_t node = tp_tree_builder_push(
                                &state->parser->builder, plan->entries[0].token_symbol,
                                TP_NO_SYMBOL, pos, end, TP_NO_INDEX);
                            if (node == TP_NO_INDEX)
                                return 0;
                            if (sink != 0 &&
                                !tp_vm_sink_push(&state->parser->builder,
                                                 state->parser->arena, sink, node))
                                return 0;
                        }
                        state->content_end = end;
                        state->position    = end;
                        progress           = 1;
                        continue;
                    }
                }
            }

            for (e = 0; e < plan->count; e++) {
                const tp_extra_entry_plan *ep = &plan->entries[e];
                uint32_t end;
                if (ep->token_index == TP_NO_INDEX)
                    continue;
                if (ep->has_prefix2) {
                    if (b != ep->prefix2[0] || pos + 1u >= state->length ||
                        state->input[pos + 1u] != ep->prefix2[1])
                        continue;
                } else if (ep->has_first_mask) {
                    if (ep->first_popcount == 1u) {
                        if (b != ep->single_byte)
                            continue;
                    } else if (((ep->first_mask[b >> 3] >> (b & 7)) & 1u) == 0u) {
                        continue;
                    }
                }
                if (!tp_token_match_memo(state->parser->engine,
                                         grammar->tokens[ep->token_index].pattern,
                                         state->input, state->length, pos,
                                         state->active_goal, 0, &end))
                    continue;
                if (end == pos)
                    continue;
                if (ep->policy == (uint8_t)TP_EXTRA_TRIVIA &&
                    (ep->attach == (uint8_t)TP_EXTRA_ATTACH_LEADING ||
                     tp_vm_held_pending(state) != 0)) {
                    if (!tp_vm_hold_extra(state, ep->token_symbol, pos, end))
                        return 0;
                } else {
                    if (ep->policy != (uint8_t)TP_EXTRA_SKIP) {
                        uint32_t node = tp_tree_builder_push(
                            &state->parser->builder, ep->token_symbol, TP_NO_SYMBOL,
                            pos, end, TP_NO_INDEX);
                        if (node == TP_NO_INDEX)
                            return 0;
                        if (sink != 0 &&
                            !tp_vm_sink_push(&state->parser->builder,
                                             state->parser->arena, sink, node))
                            return 0;
                        if (ep->policy == (uint8_t)TP_EXTRA_ERROR)
                            tp_diag_error(&state->parser->diagnostics, "extra.error",
                                          "error: unexpected input",
                                          pos, end, "unexpected here");
                    }
                    state->content_end = end;
                }
                state->position = end;
                progress        = 1;
                break;
            }
        }
        if (memoable && state->position == start)
            state->extras_memo.marks[start] = 1;
        return 1;
    }
    while (progress) {
        uint32_t e;
        if (!grammar->extras_lead_open && grammar->extras_lead_state) {
            if (state->position >= state->length)
                break;
            {
                uint8_t b = state->input[state->position];
                if (((grammar->extras_lead[b >> 3] >> (b & 7)) & 1) == 0)
                    break;
            }
        }
        progress = 0;
        for (e = 0; e < grammar->extra_count; e++) {
            const tp_token_def *token =
                tp_vm_find_token(grammar, grammar->extras[e].token_symbol);
            uint32_t end;
            if (token == 0)
                continue;
            /* W16-GOAL: match the extra token WITHOUT the per-position token memo
            ** (pass 0). The extras scan has its own per-position memo
            ** (extras_memo.marks) that short-circuits a fully-revisited offset, and
            ** the rule memo bounds re-descent once a parse goes super-linear, so the
            ** token memo's probe/store here was near-pure churn -- measured ~6%
            ** faster on the React corpus to skip it. The verdict is identical
            ** (the memo is a pure cache), so cc-diff stays byte-for-byte. The
            ** terminal path (tp_vm_terminal) KEEPS the token memo, where it hits ~43%
            ** of the time on the same corpus and genuinely saves re-matches. */
            if (!tp_token_match_memo(state->parser->engine, token->pattern,
                                     state->input, state->length, state->position,
                                     state->active_goal, 0, &end))
                continue;
            if (end == state->position)
                continue;
            if (grammar->extras[e].policy == TP_EXTRA_TRIVIA &&
                (grammar->extras[e].attach == TP_EXTRA_ATTACH_LEADING ||
                 tp_vm_held_pending(state) != 0)) {
                /* `attach: leading', or any trivia after a held comment: hold it (see
                ** the baked branch above); content_end does NOT advance across it. */
                if (!tp_vm_hold_extra(state, token->symbol, state->position, end))
                    return 0;
            } else {
                if (grammar->extras[e].policy != TP_EXTRA_SKIP) {
                    uint32_t node = tp_tree_builder_push(
                        &state->parser->builder, token->symbol, TP_NO_SYMBOL,
                        state->position, end, TP_NO_INDEX);
                    if (node == TP_NO_INDEX)
                        return 0;
                    if (sink != 0 && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))
                        return 0;
                    if (grammar->extras[e].policy == TP_EXTRA_ERROR)
                        tp_diag_error(&state->parser->diagnostics, "extra.error",
                                      "error: unexpected input",
                                      state->position, end, "unexpected here");
                }
                state->content_end = end; /* attached/skip/error: consumed content */
            }
            state->position = end;
            progress = 1;
            break;
        }
    }
    if (memoable && state->position == start)
        state->extras_memo.marks[start] = 1;
    return 1;
}

/* ** Synthesize the active recover node's insert: a zero-width MISSING node of the
** recover kind at the cursor, appended to the sink, plus the author-supplied
** diagnostic on the first fire. */
int tp_vm_recover_insert(tp_vm_state *state, tp_vm_sink *sink)
{
    const tp_ir *r = state->recover;
    uint32_t     kind = r->symbol;
    uint32_t     at = state->position;
    uint32_t     node = tp_tree_builder_push(&state->parser->builder, kind,
                                             TP_NO_SYMBOL, at, at, TP_NO_INDEX);
    if (node == TP_NO_INDEX)
        return 0;
    state->parser->builder.nodes[node].flags |= TP_NODE_MISSING;
    if (sink != 0 && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))
        return 0;
    if (at > state->content_end) /* a recovery insert is materialized content */
        state->content_end = at;
    if (!state->recover_fired) {
        state->recover_fired = 1;
        tp_diag_recover(&state->parser->diagnostics, r->recover_message,
                        r->recover_help, r->recover_label, at, at);
    }
    return 1;
}

/* ** Link a vector of child indices into a parent node, wiring each child's
** parent/sibling links and extending the parent's byte span to cover them. */
void tp_vm_link_children(tp_tree_builder *builder, uint32_t parent,
                         const tp_vm_sink *children)
{
    tp_node *p = &builder->nodes[parent];
    uint32_t i;
    p->child_count = children->count;
    p->first_child = children->count > 0 ? children->items[0] : TP_NO_INDEX;
    for (i = 0; i < children->count; i++) {
        tp_node *child = &builder->nodes[children->items[i]];
        child->parent = parent;
        child->next_sibling = (i + 1 < children->count)
                                  ? children->items[i + 1] : TP_NO_INDEX;
    }
    if (children->count > 0) {
        uint32_t first = children->items[0];
        uint32_t last  = children->items[children->count - 1];
        uint32_t s = builder->nodes[first].start_byte;
        uint32_t en = builder->nodes[last].end_byte;
        if (s < p->start_byte)
            p->start_byte = s;
        if (en > p->end_byte)
            p->end_byte = en;
    }
}

/* ** Emit a rule/token trace event by symbol name, gated on a plug being
** installed (with no plug the seam costs one pointer compare). */
void tp_vm_trace_symbol(tp_vm_state *state, const char *event,
                        uint32_t symbol)
{
    tinyparse_string name;
    if (state->parser->engine->plug_count == 0)
        return;
    name = tp_intern_name(&state->grammar->interner, symbol);
    tp_trace(state->parser->engine, event, name);
}

/* ** Match a terminal at the cursor after consuming leading extras and emit a
** leaf, exactly as tp_parse_terminal does. Returns 1 on a match (cursor advanced,
** leaf emitted into `sink'), 0 on no-match, -1 on allocation failure. */
static int tp_vm_terminal(tp_vm_state *state, const tp_ir *pattern, uint32_t kind,
                          tp_vm_sink *sink, uint32_t field, uint32_t alias)
{
    uint32_t end;
    uint32_t node;
    uint32_t emit_kind = (alias != TP_NO_SYMBOL) ? alias : kind;
    if (pattern == 0)
        return 0;
    if (!tp_vm_extras(state, sink))
        return -1;
    /* W16-GOAL: match the terminal WITHOUT the per-position token memo (pass 0).
    ** On a clean predictive parse the first-byte dispatch + jump-threaded token
    ** bytecode (tp_token_run) is so cheap that the memo's hash, random-access slot
    ** probe, and store cost MORE than simply re-running the matcher -- and the memo
    ** churn thrashes the cache. Measured ~38% faster on the React corpus to skip it.
    ** The verdict is identical (a pure cache), so cc-diff stays byte-for-byte.
    ** Pathological backtracking is still bounded: once a parse goes super-linear the
    ** rule memo (tp_rule_memo) wakes and short-circuits re-descent, so a terminal is
    ** not re-matched unboundedly even without its own memo. */
    if (!tp_token_match_memo(state->parser->engine, (tp_ir *)pattern, state->input,
                             state->length, state->position, state->active_goal,
                             0, &end)) {
        tp_vm_note_failure(state, kind);
        return 0;
    }
    /* A leading comment this terminal's own extras consume held lies between the
    ** previous sibling and this token: it precedes the token, so it lands first (else
    ** it would wait for the next boundary and follow the token, as in `for <comment> (`). */
    if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, sink))
        return -1;
    node = tp_tree_builder_push(&state->parser->builder, emit_kind, field,
                                state->position, end, TP_NO_INDEX);
    if (node == TP_NO_INDEX)
        return -1;
    state->position = end;
    state->content_end = end; /* a real token leaf is materialized content */
    if (state->parser->engine->plug_count != 0)
        tp_vm_trace_symbol(state, "token", emit_kind);
    if (sink && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))
        return -1;
    return 1;
}

/* ** Match a terminal whose pattern is matched by a BAKED per-token matcher
** (W17-2): the generated parser's scan_<token> functions reproduce tp_match_ir for
** their token's pattern as straight-line C and pass that pure matcher here, so the
** generic token VM (tp_token_run, the ~30% profile slice) is replaced by the
** straight-line code a hand lexer is. Byte-identical to tp_vm_terminal by
** construction: the extras consume, the lexical-goal redirect, the leaf push and the
** cursor advance are this same shared logic; only the inner "where does the token end"
** call changes -- and the baked matcher returns the IDENTICAL end offset tp_token_run
** would (both mirror tp_match_ir). `kind' is the token's kind symbol and `pattern'
** its IR (needed to detect a goal redirect: a redirect keys on the token symbol, and
** when one is active the redirected token is matched through the generic path, exactly
** as tp_vm_do_match_pattern does -- the baked fast path covers only the common,
** no-redirect case, so soundness is total). Returns 1 match, 0 no-match, -1 OOM. */
int tp_vm_terminal_baked(tp_vm_state *state, tp_ir *pattern, uint32_t kind,
                         tp_vm_sink *sink, uint32_t field, uint32_t alias,
                         int (*matchfn)(const tinyparse_engine *,
                                        const uint8_t *, uint32_t, uint32_t,
                                        uint32_t *))
{
    uint32_t end;
    uint32_t node;
    uint32_t emit_kind = (alias != TP_NO_SYMBOL) ? alias : kind;
    /* tp_vm_extras is the inline fast-reject wrapper (W17-GOAL): the dominant
    ** "no extra at this byte" position is proven and skipped inline, byte-identically
    ** to tp_vm_consume_extras, without the cross-TU call. This path is generated-only
    ** (the VM's terminal keeps tp_vm_consume_extras, the cc-diff reference). */
    if (!tp_vm_extras(state, sink))
        return -1;
    /* A lexical-goal redirect (the regex-vs-divide / heredoc mechanism) keys on the
    ** token symbol. When one is active for this kind, the SAME byte scans as a
    ** different token, so the baked matcher (which is this token's pattern) does not
    ** apply -- fall back to the generic terminal on the redirect's pattern, exactly as
    ** tp_vm_do_match_pattern does. This is cold (only inside a (goal ...) scope). */
    if (kind != TP_NO_SYMBOL && state->active_goal != TP_NO_SYMBOL) {
        const tp_token_def *redirect;
        const tp_ir *param_pat;
        uint32_t param_kind;
        /* Phase 8: parametrized goal entry first (the live heredoc delimiter). */
        if (tp_vm_goal_redirect_param(state, kind, &param_pat, &param_kind))
            return tp_vm_terminal(state, param_pat, param_kind,
                                  sink, field, alias);
        redirect = tp_vm_goal_redirect(state, kind);
        if (redirect != 0)
            return tp_vm_terminal(state, redirect->pattern, redirect->symbol,
                                  sink, field, alias);
    }
    (void)pattern;
    if (!matchfn(state->parser->engine, state->input, state->length,
                 state->position, &end)) {
        tp_vm_note_failure(state, kind);
        return 0;
    }
    /* As tp_vm_terminal: a leading comment held by this consume precedes the token. */
    if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, sink))
        return -1;
    node = tp_tree_builder_push(&state->parser->builder, emit_kind, field,
                                state->position, end, TP_NO_INDEX);
    if (node == TP_NO_INDEX)
        return -1;
    state->position = end;
    state->content_end = end; /* a real token leaf is materialized content */
    if (state->parser->engine->plug_count != 0)
        tp_vm_trace_symbol(state, "token", emit_kind);
    if (sink && !tp_vm_sink_push(&state->parser->builder, state->parser->arena, sink, node))
        return -1;
    return 1;
}

/* ** Run a MATCH given its pattern/kind directly (the instruction-free form the
** generated recursive descent calls; the VM's TP_VM_MATCH case forwards to it).
** A token reference, literal, or unresolved reference: a token reference applies
** the active lexical-goal redirect; a bare literal does not. Returns 1 match,
** 0 no-match, -1 OOM. */
int tp_vm_do_match_pattern(tp_vm_state *state, tp_ir *pattern, uint32_t kind,
                           tp_vm_sink *sink, uint32_t field, uint32_t alias)
{
    if (pattern == 0)
        return 0;
    /* Only a token reference (one whose symbol names a grammar token) is subject
    ** to goal redirection, and only when a lexical goal is active. A literal's
    ** pattern is its own bytes and its kind is the literal text; a bare literal
    ** is never goal-redirected. */
    if (state->active_goal != TP_NO_SYMBOL &&
        state->grammar->lex_goal_count != 0 &&
        kind != TP_NO_SYMBOL) {
        const tp_token_def *token = tp_vm_find_token(state->grammar, kind);
        if (token != 0 && token->pattern == pattern) {
            const tp_token_def *redirect;
            const tp_ir *param_pat;
            uint32_t param_kind;
            /* Phase 8: a parametrized goal entry takes precedence -- its live
            ** instantiated pattern (the captured heredoc delimiter) overrides the
            ** token's empty base pattern when one is on the stack. */
            if (tp_vm_goal_redirect_param(state, kind, &param_pat, &param_kind))
                return tp_vm_terminal(state, param_pat, param_kind,
                                      sink, field, alias);
            redirect = tp_vm_goal_redirect(state, kind);
            if (redirect != 0)
                return tp_vm_terminal(state, redirect->pattern, redirect->symbol,
                                      sink, field, alias);
        }
    }
    return tp_vm_terminal(state, pattern, kind, sink, field, alias);
}

/* ** Run a byte-level op given its pattern directly (the instruction-free form the
** generated recursive descent calls): an anonymous one-byte operator used in a
** rule body (any/class/class-name/not/not-keyword). Consumes extras, matches, and
** advances WITHOUT emitting a node. Returns 1 match, 0 no-match, -1 OOM. */
int tp_vm_do_byte_pattern(tp_vm_state *state, tp_ir *pattern, tp_vm_sink *sink)
{
    uint32_t end;
    if (pattern == 0)
        return 0;
    if (!tp_vm_extras(state, sink))
        return -1;
    /* W16-GOAL: like the terminal path, match WITHOUT the per-position token memo
    ** (pass 0). On the clean predictive parse the memo churned the cache faster than
    ** it saved re-matches; the verdict is identical (a pure cache), so cc-diff stays
    ** byte-for-byte. The rule memo still bounds pathological backtracking. */
    if (!tp_token_match_memo(state->parser->engine, pattern, state->input,
                             state->length, state->position, state->active_goal,
                             0, &end)) {
        tp_vm_note_failure(state, TP_NO_SYMBOL);
        return 0;
    }
    state->position = end;
    state->content_end = end; /* matched bytes are content, though no node is emitted */
    return 1;
}

/* ** Evaluate a rule-level NOT's token-level guard PURELY: return 1 if the guard
** matches at the current position (so the NOT must FAIL), 0 otherwise (so the NOT's
** body runs). `guard' is child[0]'s base token pattern; `trigger' is its token
** symbol when the guard references a token (TP_NO_SYMBOL for a literal/class guard).
** A live parametrized goal (the heredoc delimiter) overrides the base pattern --
** the SAME tp_vm_goal_redirect_param / tp_vm_goal_redirect resolution the terminal
** match and the VM's TP_VM_NOT_RULE use, so a parametrized guard (HeredocDelimLine)
** resolves identically. The match does NOT advance state->position (pure lookahead).
** Both the VM dispatch and the generated parser call this so the guard is evaluated
** byte-for-byte the same (lex-goal-implementation, "Rule-level NOT"). */
int tp_vm_not_rule_guard(tp_vm_state *state, const tp_ir *guard, uint32_t trigger)
{
    const tp_ir *look = guard;
    uint32_t end;
    if (trigger != TP_NO_SYMBOL) {
        const tp_ir *param_pat;
        uint32_t param_kind;
        if (tp_vm_goal_redirect_param(state, trigger, &param_pat, &param_kind)) {
            look = param_pat;
        } else {
            const tp_token_def *redirect = tp_vm_goal_redirect(state, trigger);
            if (redirect != 0) look = redirect->pattern;
        }
    }
    return (look != 0) &&
        tp_token_match_memo(state->parser->engine, (tp_ir *)look,
                            state->input, state->length, state->position,
                            state->active_goal, 0, &end);
}

/* ** Run the EOF op: consume extras, then succeed iff at end of input. EOF is a
** finalizer that opens no node, so a trailing `attach: leading' comment scanned here
** would be held with nothing following to flush it: drain the buffer into the sink so
** an end-of-input doc comment lands as a trailing top-level sibling rather than being
** stranded. */
int tp_vm_do_eof(tp_vm_state *state, tp_vm_sink *sink)
{
    if (!tp_vm_extras(state, sink))
        return TP_VM_OOM;
    if (!tp_vm_flush_held(state, sink))
        return TP_VM_OOM;
    if (state->position >= state->length)
        return TP_VM_MATCH_OK;
    tp_vm_note_failure(state, TP_VM_EXPECTED_END);
    return TP_VM_FAIL;
}

/* ** Run the INJECT op (W62), with the region body supplied as a callback. Consume
** leading extras, match the REGION (via `body') to delimit the span, discard the
** host nodes REGION produced (the embedded parse replaces them), then run the
** inline sub-VM splice under an injection node. `inject' is the inject IR node
** carrying the embedded grammar and language tag. Drives the VM's TP_VM_INJECT
** case. Returns the signal. */
int tp_vm_do_inject(tp_vm_state *state, tp_vm_sink *sink, tp_ir *inject,
                    int (*body)(tp_vm_state *, tp_vm_sink *,
                                uint32_t, uint32_t, void *),
                    void *body_user)
{
    uint32_t   saved_count;
    uint32_t   span_start;
    uint32_t   span_end;
    tp_vm_sink region_sink;
    int        sig;
    if (!tp_vm_extras(state, sink))
        return TP_VM_OOM;
    saved_count = state->parser->builder.count;
    span_start  = state->position;
    tp_vm_sink_init(&region_sink, TP_NO_INDEX);
    sig = body(state, &region_sink, TP_NO_SYMBOL, TP_NO_SYMBOL, body_user);
    if (sig == TP_VM_OOM)
        return TP_VM_OOM;
    if (sig != TP_VM_MATCH_OK)
        return TP_VM_FAIL;
    span_end = state->position;
    state->parser->builder.count = saved_count;
    {
        tp_vm_inject_sink bundle;
        bundle.builder = &state->parser->builder;
        bundle.arena   = state->parser->arena;
        bundle.sink    = sink;
        if (!tp_inject_run(state->parser, inject, span_start, span_end,
                           tp_vm_inject_sink_append, &bundle))
            return TP_VM_OOM;
    }
    return TP_VM_MATCH_OK;
}

/* ====================================================================== */
/* The dispatch loop.                                                      */
/* ====================================================================== */

/* ** The tp_vm_signal enum (matched/failed/OOM) and the tp_vm_frame / tp_vm_stack
** types now live in internal.h, shared with the generated compiled parser. */

/* ** Append one captured item onto a slot's FIFO, growing the arena-backed item
** array by doubling. arenas never realloc in place, so a full slot allocates a
** fresh block of twice the capacity and copies the existing items across; the old
** block is abandoned in the arena (it cannot be freed -- that is expected). The
** first push (items == NULL) allocates an initial block of 4 items. Returns 0 only
** on allocation failure (lex-goal-implementation, "Slot frame"). */
int tp_slot_push(tp_arena *arena, tp_slot_frame *slot, tp_deferred_item item)
{
    if (slot->items == 0) {
        slot->items = (tp_deferred_item *)tp_alloc(arena, 4 * sizeof *slot->items);
        if (slot->items == 0) return 0;
        slot->capacity = 4;
        slot->count    = 0;
    } else if (slot->count == slot->capacity) {
        uint32_t nc = slot->capacity * 2;
        tp_deferred_item *grown =
            (tp_deferred_item *)tp_alloc(arena, nc * sizeof *grown);
        uint32_t k;
        if (grown == 0) return 0;
        for (k = 0; k < slot->count; k++)
            grown[k] = slot->items[k];
        slot->items    = grown;
        slot->capacity = nc;
    }
    slot->items[slot->count++] = item;
    return 1;
}

/* ** Push an instantiated pattern onto a parametrized goal entry's stack, growing
** the arena-backed patterns array by doubling. arenas never realloc in place,
** so a full stack allocates a fresh block of twice the capacity and copies the
** existing pointers across; the old block is abandoned in the arena (it cannot be
** freed -- that is expected). The first push (patterns == NULL) allocates an
** initial block of 4 entries. Returns 0 only on allocation failure. Mirrors
** tp_slot_push's growth policy (lex-goal-implementation, "Goal-table stack"). */
int tp_param_stack_push(tp_arena *arena, tp_param_stack *stack, const tp_ir *pattern)
{
    if (stack->patterns == 0) {
        stack->patterns =
            (const tp_ir **)tp_alloc(arena, 4 * sizeof *stack->patterns);
        if (stack->patterns == 0) return 0;
        stack->capacity = 4;
        stack->depth    = 0;
    } else if (stack->depth == stack->capacity) {
        uint32_t nc = stack->capacity * 2;
        const tp_ir **grown =
            (const tp_ir **)tp_alloc(arena, nc * sizeof *grown);
        uint32_t k;
        if (grown == 0) return 0;
        for (k = 0; k < stack->depth; k++)
            grown[k] = stack->patterns[k];
        stack->patterns = grown;
        stack->capacity = nc;
    }
    stack->patterns[stack->depth++] = pattern;
    return 1;
}

/* ** Pop the top instantiated pattern off a parametrized goal entry's stack. The
** arena block stays (append-only); only the depth shrinks. A pop on an empty stack
** is a defensive no-op (lex-goal-implementation, "Goal-table stack"). */
void tp_param_stack_pop(tp_param_stack *stack)
{
    if (stack->depth > 0)
        stack->depth--;
}

/* ** Allocate `slot_count' fresh slot frames and push them as the innermost active
** slot scope (Option A's unified resolution stack). Each frame starts unclaimed
** (slot_name == TP_NO_SYMBOL -- not 0, a valid interned id) with an empty FIFO;
** TP_OP_DEFERRED_SLOT claims a frame, TP_OP_DEFER fills it, TP_OP_PARSE_DEFERRED
** drains it. The scope array (tp_slot_scope entries) grows by doubling off the
** parse arena; arenas never realloc, so a full array allocates a fresh, larger
** block and copies. Returns the slot array, or NULL on any allocation failure (the
** caller maps that to TP_VM_OOM). slot_count is always > 0 at the call sites
** (lex-goal-implementation, "Slot name resolution"). */
tp_slot_frame *tp_slot_scope_push(tinyparse_parser *parser, tp_arena *arena,
                                  uint32_t slot_count)
{
    tp_slot_frame *slots;
    uint32_t k;
    slots = (tp_slot_frame *)tp_alloc(arena, slot_count * sizeof *slots);
    if (slots == 0)
        return 0;
    for (k = 0; k < slot_count; k++) {
        slots[k].slot_name = TP_NO_SYMBOL;
        slots[k].items     = 0;
        slots[k].count     = 0;
        slots[k].capacity  = 0;
    }
    if (parser->slot_scopes == 0) {
        parser->slot_scopes = (tp_slot_scope *)tp_alloc(
            arena, 8 * sizeof *parser->slot_scopes);
        if (parser->slot_scopes == 0)
            return 0;
        parser->slot_scope_capacity = 8;
        parser->slot_scope_count    = 0;
    } else if (parser->slot_scope_count == parser->slot_scope_capacity) {
        uint32_t nc = parser->slot_scope_capacity * 2;
        tp_slot_scope *grown =
            (tp_slot_scope *)tp_alloc(arena, nc * sizeof *grown);
        if (grown == 0)
            return 0;
        for (k = 0; k < parser->slot_scope_count; k++)
            grown[k] = parser->slot_scopes[k];
        parser->slot_scopes         = grown;
        parser->slot_scope_capacity = nc;
    }
    parser->slot_scopes[parser->slot_scope_count].slots      = slots;
    parser->slot_scopes[parser->slot_scope_count].slot_count = slot_count;
    parser->slot_scope_count++;
    return slots;
}

/* ** Pop the innermost active slot scope (pairs with tp_slot_scope_push). The arena
** memory stays (append-only); only the scope count shrinks. A pop on an empty stack
** is a defensive no-op. */
void tp_slot_scope_pop(tinyparse_parser *parser)
{
    if (parser->slot_scope_count > 0)
        parser->slot_scope_count--;
}

/* ** Allocate a parser's per-parametrized-goal stack array: one zeroed tp_param_stack
** per parametrized goal entry (grammar->param_goal_count). The count is precomputed
** at grammar-compile time and on .tpg load, so no scan of lex_goals[] is needed
** here. tp_alloc zeroes the block, but the fields are set explicitly for clarity.
** Writes the array (or 0 when the grammar has no parametrized goals) to *out;
** returns 0 only on allocation failure (lex-goal-implementation,
** "Pattern instantiation"). Shared by tinyparse_parser_new and the inject.c
** sub-parser so the host and an embedded grammar are initialized identically. */
int tp_param_stacks_alloc(tp_arena *arena, const tinyparse_grammar *grammar,
                          tp_param_stack **out)
{
    uint32_t i;

    if (grammar->param_goal_count == 0) {
        *out = 0;
        return 1;
    }

    *out = (tp_param_stack *)tp_alloc(
        arena, grammar->param_goal_count * sizeof **out);
    if (*out == 0)
        return 0;

    for (i = 0; i < grammar->param_goal_count; i++) {
        (*out)[i].patterns = 0;
        (*out)[i].depth    = 0;
        (*out)[i].capacity = 0;
    }
    return 1;
}

/* ** The INJECT region body callback: tp_vm_do_inject calls this to match the
** region. The region is a single child program, so it runs through a nested
** tp_vm_run driver call -- bounded by injection nesting depth (host languages
** embedded in host languages), not by input nesting, so it cannot overflow the C
** stack on a deeply nested ordinary input (that runs on the one explicit stack). */
static int tp_vm_inject_body_run(tp_vm_state *state, tp_vm_sink *children,
                                 uint32_t field, uint32_t alias, void *body_user)
{
    uint32_t region = *(const uint32_t *)body_user;
    (void)field; (void)alias;
    return tp_vm_run(state, region, children, TP_NO_SYMBOL, TP_NO_SYMBOL);
}

/* ** Find the slot frame for a DEFERRED_SLOT declaration and claim it under
** `slot_name'. The enclosing rule invocation is the nearest frame below the
** declaration's own top frame whose instruction is a TP_VM_CALL with allocated
** slots. Within that frame, an entry already named `slot_name' is reused
** (idempotent re-init); otherwise the first unclaimed entry (slot_name ==
** TP_NO_SYMBOL -- not 0, which is a valid interned id) is claimed. Returns 0 only
** if no enclosing CALL frame has a free slot, which means the compile-time
** slot_count under-counted the declarations -- an internal invariant break that
** should never happen (lex-goal-implementation, "Slot name resolution"). */
int tp_slot_claim(tp_vm_state *state, uint32_t slot_name)
{
    tinyparse_parser *parser = state->parser;
    uint32_t si = parser->slot_scope_count;
    if (si == 0)
        return 0;
    {
        /* The innermost scope is THIS rule invocation's own scope (pushed at its
        ** entry), so the declaration claims a frame there -- not in an enclosing
        ** rule. Scanning only the top scope matches the VM's old "nearest enclosing
        ** CALL frame" behaviour now that every invocation pushes exactly one scope. */
        tp_slot_scope *sc = &parser->slot_scopes[si - 1];
        uint32_t k;
        for (k = 0; k < sc->slot_count; k++)
            if (sc->slots[k].slot_name == slot_name)
                return 1; /* already declared this invocation; idempotent */
        for (k = 0; k < sc->slot_count; k++)
            if (sc->slots[k].slot_name == TP_NO_SYMBOL) {
                sc->slots[k].slot_name = slot_name;
                return 1;
            }
        return 0; /* no free slot: slot_count under-counted (invariant break) */
    }
}

/* ** Resolve a slot by name for DEFER (and Phase 4 PARSE_DEFERRED): scan frames
** innermost to outermost for the first TP_VM_CALL frame holding a slot named
** `slot_name', returning a pointer to that tp_slot_frame. This is the lexical-
** scope resolution the spec requires -- a (defer NAME ...) writes into the
** innermost enclosing rule that declared NAME. Returns NULL if no enclosing slot
** carries the name (lex-goal-implementation, "Slot name resolution"). */
tp_slot_frame *tp_slot_resolve(tp_vm_state *state, uint32_t slot_name)
{
    tinyparse_parser *parser = state->parser;
    uint32_t si = parser->slot_scope_count;
    while (si > 0) {
        tp_slot_scope *sc = &parser->slot_scopes[si - 1];
        uint32_t k;
        for (k = 0; k < sc->slot_count; k++)
            if (sc->slots[k].slot_name == slot_name)
                return &sc->slots[k];
        si--;
    }
    return 0;
}

/* ** Append one uint32 onto the parser's flat slot-save stack, growing the arena-
** backed array by doubling (initial capacity 16). arenas never realloc in
** place, so a full array allocates a fresh block of twice the capacity and copies
** the live prefix across; the old block is abandoned. Returns 0 only on
** allocation failure (lex-goal-implementation, "Parallel slot-save stack"). */
static int tp_slot_save_emit(tinyparse_parser *parser, uint32_t value)
{
    if (parser->slot_save_stack == 0) {
        parser->slot_save_stack = (uint32_t *)tp_alloc(
            parser->arena, 16 * sizeof *parser->slot_save_stack);
        if (parser->slot_save_stack == 0) return 0;
        parser->slot_save_capacity = 16;
        parser->slot_save_count    = 0;
    } else if (parser->slot_save_count == parser->slot_save_capacity) {
        uint32_t nc = parser->slot_save_capacity * 2;
        uint32_t *grown =
            (uint32_t *)tp_alloc(parser->arena, nc * sizeof *grown);
        uint32_t k;
        if (grown == 0) return 0;
        for (k = 0; k < parser->slot_save_count; k++)
            grown[k] = parser->slot_save_stack[k];
        parser->slot_save_stack    = grown;
        parser->slot_save_capacity = nc;
    }
    parser->slot_save_stack[parser->slot_save_count++] = value;
    return 1;
}

/* ** Save the state of every active slot before entering a speculative branch.
** Pushes a sentinel (TP_NO_INDEX) batch marker, then the `count' of every active
** slot in the SAME innermost-to-outermost frame order tp_slot_resolve uses
** (TP_VM_CALL frames with allocated slots only). On any allocation failure mid-
** batch the partial batch is abandoned -- slot_save_count is reset to its value
** before the push, so no malformed batch is ever read -- and 0 is returned. The
** matching pop is tp_slot_save_restore_pop (on the branch's failure) or
** tp_slot_save_commit_pop (on its success); each push pairs with exactly one pop
** (lex-goal-implementation, "Saving slot state on choice entry"). */
int tp_slot_save_push_slow(tp_vm_state *state)
{
    tinyparse_parser *parser = state->parser;
    uint32_t start = parser->slot_save_count;
    uint32_t si;
    if (!tp_slot_save_emit(parser, TP_NO_INDEX)) {
        parser->slot_save_count = start;
        return 0;
    }
    for (si = parser->slot_scope_count; si > 0; si--) {
        tp_slot_scope *sc = &parser->slot_scopes[si - 1];
        uint32_t k;
        for (k = 0; k < sc->slot_count; k++)
            if (!tp_slot_save_emit(parser, sc->slots[k].count)) {
                parser->slot_save_count = start;
                return 0;
            }
    }
    return 1;
}

/* ** Restore every active slot's `count' from the top batch and pop it. Finds the
** nearest TP_NO_INDEX sentinel at index S below slot_save_count; the saved counts
** sit at S+1.. in innermost-first order. Re-scans the active slots in the SAME
** order and assigns each its saved count, then drops the batch (sentinel
** included) by setting slot_save_count = S. The failed branch's frames have
** already been popped, so the active-slot set matches push time. Truncating
** `count' makes items appended during the failed branch invisible (the arena
** memory is unreclaimable but unreachable). If the active-slot count and batch
** size disagree -- an invariant break that should never happen -- only the common
** prefix is restored, never reading past the sentinel (lex-goal-implementation,
** "Restoring slot state on backtrack"). */
void tp_slot_save_restore_pop_slow(tp_vm_state *state)
{
    tinyparse_parser *parser = state->parser;
    uint32_t s = parser->slot_save_count;
    uint32_t j, si;
    while (s > 0 && parser->slot_save_stack[s - 1] != TP_NO_INDEX)
        s--;
    if (s == 0) return;            /* no sentinel: nothing was pushed */
    s--;                           /* s now indexes the sentinel itself */
    j = 0;
    for (si = parser->slot_scope_count; si > 0; si--) {
        tp_slot_scope *sc = &parser->slot_scopes[si - 1];
        uint32_t k;
        for (k = 0; k < sc->slot_count; k++) {
            if (s + 1 + j >= parser->slot_save_count) break;
            sc->slots[k].count = parser->slot_save_stack[s + 1 + j];
            j++;
        }
    }
    parser->slot_save_count = s;
}

/* ** Pop the top batch WITHOUT restoring -- the speculative branch committed, so
** its enqueued items stay in their slots. Finds the nearest TP_NO_INDEX sentinel
** at index S below slot_save_count and drops everything from S upward. Pairs with
** tp_slot_save_push as the success path (lex-goal-implementation, "Saving slot
** state on choice entry"). */
void tp_slot_save_commit_pop_slow(tp_vm_state *state)
{
    tinyparse_parser *parser = state->parser;
    uint32_t s = parser->slot_save_count;
    while (s > 0 && parser->slot_save_stack[s - 1] != TP_NO_INDEX)
        s--;
    if (s == 0) return;            /* no sentinel: nothing was pushed */
    parser->slot_save_count = s - 1;
}

/* ====================================================================== */
/* Stackless linear-bytecode VM runtime.                                   */
/* ====================================================================== */

enum {
    TP_VM_INLINE_CALLS    = 128u,
    TP_VM_CALL_SEG_SHIFT  = 7u,
    TP_VM_CALL_SEG_SIZE   = 128u,
    TP_VM_CALL_SEG_MASK   = 127u,
    TP_VM_INLINE_SAVES    = 256u,
    TP_VM_SAVE_SEG_SHIFT  = 8u,
    TP_VM_SAVE_SEG_SIZE   = 256u,
    TP_VM_SAVE_SEG_MASK   = 255u
};

enum {
    TP_CALL_HIDDEN       = 1u << 0,
    TP_CALL_TRANSPARENT  = 1u << 1,
    TP_CALL_MEMOABLE     = 1u << 2,
    TP_CALL_SEEN_SUCCESS = 1u << 3,
    TP_CALL_SEQ_ITEM     = 1u << 4,
    TP_CALL_HIDDEN_LAZY  = 1u << 5,
    TP_CALL_LADDER       = 1u << 6
};

static const uint32_t TP_VM_LADDER_RESUME_PC = 0xFFFFFFFEu;

typedef enum tp_vm_save_kind {
    TP_SAVE_CHOICE_MASK = 0,
    TP_SAVE_CHOICE_OPEN,
    TP_SAVE_OPT,
    TP_SAVE_REPEAT,
    TP_SAVE_GOAL,
    TP_SAVE_CONTEXT,
    TP_SAVE_NO_EXTRAS,
    TP_SAVE_RECOVER,
    TP_SAVE_DEFER,
    TP_SAVE_SEQ_STEP,
    TP_SAVE_PARSE_DEFERRED
} tp_vm_save_kind;

typedef struct tp_vm_call_frame {
    tp_vm_sink *sink;
    tp_vm_sink *children;
    tp_vm_sink  children_storage;
    uint64_t    saved_held;
    uint32_t    return_pc;
    uint32_t    target;
    uint32_t    field;
    uint32_t    alias;
    uint32_t    kind;
    uint32_t    node;
    uint32_t    saved_count;
    uint32_t    saved_pos;
    uint32_t    saved_sink;
    uint32_t    saved_content;
    uint32_t    memo_pos;
    uint32_t    diag_before;
    uint8_t     flags;
    uint8_t     slot_count;
} tp_vm_call_frame;

typedef struct tp_vm_save {
    uint64_t     saved_held;
    uint64_t     remaining_mask;
    const tp_ir *outer_recover;
    const tp_ir *ir;
    uint32_t     call_depth;
    uint32_t     target;
    uint32_t     saved_count;
    uint32_t     saved_pos;
    uint32_t     saved_sink;
    uint32_t     saved_content;
    uint32_t     aux;
    uint32_t     aux2;
    uint32_t     aux3;
    uint32_t     reps;
    uint8_t      kind;
    uint8_t      step;
} tp_vm_save;

typedef struct tp_vm_call_stack {
    tp_arena          *arena;
    tp_vm_call_frame **segments;
    uint32_t           segment_count;
    uint32_t           segment_capacity;
    uint32_t           depth;
    tp_vm_call_frame   inline_frames[TP_VM_INLINE_CALLS];
} tp_vm_call_stack;

typedef struct tp_vm_save_stack {
    tp_arena    *arena;
    tp_vm_save **segments;
    uint32_t     segment_count;
    uint32_t     segment_capacity;
    uint32_t     depth;
    tp_vm_save   inline_saves[TP_VM_INLINE_SAVES];
} tp_vm_save_stack;

static tp_vm_call_frame *tp_vm_call_push_slow(tp_vm_call_stack *stack)
{
    uint32_t offset = stack->depth - TP_VM_INLINE_CALLS;
    uint32_t seg    = offset >> TP_VM_CALL_SEG_SHIFT;
    if (seg >= stack->segment_count) {
        tp_vm_call_frame *block;
        if (stack->segment_count == stack->segment_capacity) {
            uint32_t nc = stack->segment_capacity == 0 ? 8u : stack->segment_capacity * 2u;
            tp_vm_call_frame **grown = (tp_vm_call_frame **)tp_alloc_raw(
                stack->arena, nc * sizeof *grown);
            uint32_t i;
            if (grown == 0) return 0;
            for (i = 0; i < stack->segment_count; i++)
                grown[i] = stack->segments[i];
            stack->segments         = grown;
            stack->segment_capacity = nc;
        }
        block = (tp_vm_call_frame *)tp_alloc_raw(
            stack->arena, TP_VM_CALL_SEG_SIZE * sizeof *block);
        if (block == 0) return 0;
        stack->segments[stack->segment_count++] = block;
    }
    stack->depth++;
    return &stack->segments[seg][offset & TP_VM_CALL_SEG_MASK];
}

static inline tp_vm_call_frame *tp_vm_call_push(tp_vm_call_stack *stack)
{
    uint32_t index = stack->depth;
    if (index < TP_VM_INLINE_CALLS) {
        stack->depth = index + 1u;
        return &stack->inline_frames[index];
    }
    return tp_vm_call_push_slow(stack);
}

static inline tp_vm_call_frame *tp_vm_call_at(tp_vm_call_stack *stack,
                                              uint32_t index)
{
    if (index < TP_VM_INLINE_CALLS)
        return &stack->inline_frames[index];
    {
        uint32_t offset = index - TP_VM_INLINE_CALLS;
        return &stack->segments[offset >> TP_VM_CALL_SEG_SHIFT]
                               [offset & TP_VM_CALL_SEG_MASK];
    }
}

static tp_vm_save *tp_vm_save_push_slow(tp_vm_save_stack *stack)
{
    uint32_t offset = stack->depth - TP_VM_INLINE_SAVES;
    uint32_t seg    = offset >> TP_VM_SAVE_SEG_SHIFT;
    if (seg >= stack->segment_count) {
        tp_vm_save *block;
        if (stack->segment_count == stack->segment_capacity) {
            uint32_t nc = stack->segment_capacity == 0 ? 8u : stack->segment_capacity * 2u;
            tp_vm_save **grown = (tp_vm_save **)tp_alloc_raw(
                stack->arena, nc * sizeof *grown);
            uint32_t i;
            if (grown == 0) return 0;
            for (i = 0; i < stack->segment_count; i++)
                grown[i] = stack->segments[i];
            stack->segments         = grown;
            stack->segment_capacity = nc;
        }
        block = (tp_vm_save *)tp_alloc_raw(
            stack->arena, TP_VM_SAVE_SEG_SIZE * sizeof *block);
        if (block == 0) return 0;
        stack->segments[stack->segment_count++] = block;
    }
    stack->depth++;
    return &stack->segments[seg][offset & TP_VM_SAVE_SEG_MASK];
}

static inline tp_vm_save *tp_vm_save_push(tp_vm_save_stack *stack)
{
    uint32_t index = stack->depth;
    if (index < TP_VM_INLINE_SAVES) {
        stack->depth = index + 1u;
        return &stack->inline_saves[index];
    }
    return tp_vm_save_push_slow(stack);
}

static inline tp_vm_save *tp_vm_save_top(tp_vm_save_stack *stack)
{
    uint32_t index = stack->depth - 1u;
    if (index < TP_VM_INLINE_SAVES)
        return &stack->inline_saves[index];
    {
        uint32_t offset = index - TP_VM_INLINE_SAVES;
        return &stack->segments[offset >> TP_VM_SAVE_SEG_SHIFT]
                               [offset & TP_VM_SAVE_SEG_MASK];
    }
}

/* ** True when the cursor byte provably excludes `in->pattern's non-nullable
** FIRST set without consuming any extras (or after pure lookahead past the
** leading single-byte whitespace class when `fast_peek' is active and the
** FIRST set is disjoint from that class). Static lex-goal targets are already
** unioned into `choice_first_set' by tp_first_set_ref. */
static inline int tp_vm_first_rejects(const tp_vm_state *state,
                                      const tp_instruction *in)
{
    const tinyparse_grammar *grammar = state->grammar;
    const tp_ir *guard = in->pattern;
    uint32_t pos;
    uint8_t byte;
    if (guard == 0)
        return 0;
    if (guard->choice_first_state == 0) {
        if (state->program->arena == 0)
            return 0;
        tp_ir_cache_choice_first(grammar, (tp_ir *)guard);
    }
    if (guard->choice_first_open)
        return 0;
    pos = state->position;
    if (pos >= state->length)
        return 1;
    byte = state->input[pos];
    if (state->no_extras == 0) {
        const tp_extras_plan *plan = state->extras_plan;
        if (state->fast_peek != 0 && plan != 0 && plan->fast_peek_eligible &&
            plan->space_fast_bytes[byte]) {
            uint16_t flags = in->flags;
            if ((flags & TP_BC_FLAG_PEEK_CHECKED) == 0u) {
                int ok = tp_plan_mask_disjoint_bytes(guard->choice_first_set,
                                                     plan->space_fast_bytes);
                flags |= (uint16_t)(TP_BC_FLAG_PEEK_CHECKED |
                                    (ok ? TP_BC_FLAG_PEEK_OK : 0u));
                if (state->program->arena != 0)
                    ((tp_instruction *)in)->flags = flags;
            }
            if ((flags & TP_BC_FLAG_PEEK_OK) != 0u) {
                do {
                    pos++;
                } while (pos < state->length &&
                         plan->space_fast_bytes[state->input[pos]]);
                if (pos >= state->length)
                    return 1;
                byte = state->input[pos];
            }
        }
        if (grammar->extras_lead_open || !grammar->extras_lead_state ||
            ((grammar->extras_lead[byte >> 3] >> (byte & 7)) & 1u) != 0)
            return 0;
    }
    return ((guard->choice_first_set[byte >> 3] >> (byte & 7)) & 1u) == 0;
}

/* ** True when the cursor byte provably excludes a closed 256-bit FIRST mask
** (used by collapsed precedence ladders for union-FIRST fast-exit). */
static inline int tp_vm_mask_rejects(const tp_vm_state *state,
                                     const uint8_t *mask, uint8_t peek_ok)
{
    const tinyparse_grammar *grammar = state->grammar;
    uint32_t pos = state->position;
    uint8_t byte;
    if (pos >= state->length)
        return 1;
    byte = state->input[pos];
    if (state->no_extras == 0) {
        const tp_extras_plan *plan = state->extras_plan;
        if (peek_ok != 0 && state->fast_peek != 0 && plan != 0 &&
            plan->space_fast_bytes[byte]) {
            do {
                pos++;
            } while (pos < state->length &&
                     plan->space_fast_bytes[state->input[pos]]);
            if (pos >= state->length)
                return 1;
            byte = state->input[pos];
        }
        if (grammar->extras_lead_open || !grammar->extras_lead_state ||
            ((grammar->extras_lead[byte >> 3] >> (byte & 7)) & 1u) != 0)
            return 0;
    }
    return ((mask[byte >> 3] >> (byte & 7)) & 1u) == 0;
}

/* ** Find the worklist index of `symbol' in `program->rule_symbols[]', or TP_NO_INDEX. */
static uint32_t tp_vm_find_rule_index(const tp_program *program, uint32_t symbol)
{
    uint32_t i;
    for (i = 0; i < program->rule_count; i++)
        if (program->rule_symbols[i] == symbol)
            return i;
    return TP_NO_INDEX;
}

/* ** Populate a direct rule-call descriptor for `symbol' from `program'. */
static void tp_vm_fill_rule_target(const tp_program *program, uint32_t symbol,
                                   tp_vm_rule_target *out)
{
    const tinyparse_grammar *grammar = program->grammar;
    uint32_t ri = tp_vm_find_rule_index(program, symbol);
    uint32_t gi;
    uint16_t flags = 0;

    out->body_pc    = TP_NO_INDEX;
    out->symbol     = symbol;
    out->call_flags = 0;
    out->_pad       = 0;
    out->fast_id    = 0;
    if (ri == TP_NO_INDEX)
        return;
    out->body_pc = program->rule_pcs[ri];
    for (gi = 0; gi < grammar->rule_count; gi++) {
        if (grammar->rules[gi].symbol == symbol) {
            const tp_rule_def *def = &grammar->rules[gi];
            flags = (uint16_t)(def->flags & (TP_RULE_HIDDEN | TP_RULE_TRANSPARENT_ALWAYS));
            if (def->slot_count > 0) {
                uint32_t sc = def->slot_count > 255u ? 255u : def->slot_count;
                flags |= (uint16_t)(sc << TP_BC_SLOT_SHIFT);
            }
            break;
        }
    }
    out->call_flags = flags;
}

/* ** Lazily build VM tail-call dispatch and collapsed precedence-ladder tables
** from Tier 1 analyses (plan.c) and patch TP_VM_CALL.fast_id in place. */
static void tp_vm_build_fast(tp_program *program, const tp_extras_plan *extras_plan)
{
    const tinyparse_grammar *grammar;
    tp_arena *arena;
    tp_ladder_set ladder_set;
    uint32_t *rule_fast_id;
    tp_vm_fast_entry *entries;
    tp_vm_ladder_rt *ladders_rt = 0;
    uint32_t ladder_rt_count = 0;
    uint32_t entry_count = 0;
    tp_vm_fast *fast;
    int uses_slots = 0;
    uint32_t i, lid, k, b;

    if (program == 0 || program->arena == 0 || program->fast_attempted ||
        program->rule_count == 0 || program->rule_symbols == 0 ||
        program->rule_pcs == 0)
        return;
    program->fast_attempted = 1;
    grammar = program->grammar;
    arena   = program->arena;

    for (i = 0; i < grammar->rule_count; i++) {
        if (grammar->rules[i].slot_count > 0) {
            uses_slots = 1;
            break;
        }
    }

    ladder_set.ladders = 0;
    ladder_set.count   = 0;
    if (!tp_plan_detect_ladders(
            arena,
            (tp_ladder_spec){ grammar, program->rule_symbols,
                              program->rule_count, uses_slots },
            &ladder_set))
        return;

    rule_fast_id = (uint32_t *)tp_alloc(arena, program->rule_count * sizeof *rule_fast_id);
    entries      = (tp_vm_fast_entry *)tp_alloc(arena, program->rule_count * sizeof *entries);
    if (rule_fast_id == 0 || entries == 0)
        return;

    if (ladder_set.count > 0) {
        ladders_rt = (tp_vm_ladder_rt *)tp_alloc(arena, ladder_set.count * sizeof *ladders_rt);
        if (ladders_rt == 0)
            return;
        for (lid = 0; lid < ladder_set.count; lid++) {
            const tp_ladder *src = &ladder_set.ladders[lid];
            tp_vm_ladder_step_rt *steps_rt;
            int valid = 1;
            if (tp_vm_find_rule_index(program, src->base_symbol) == TP_NO_INDEX)
                continue;
            steps_rt = (tp_vm_ladder_step_rt *)tp_alloc(
                arena, src->length * sizeof *steps_rt);
            if (steps_rt == 0)
                return;
            for (k = 0; k < src->length; k++) {
                const tp_ladder_step *st = &src->steps[k];
                uint32_t ri = tp_vm_find_rule_index(program, st->symbol);
                uint32_t scan_pc;
                uint32_t expected_next = (k + 1u < src->length)
                    ? src->steps[k + 1u].symbol : src->base_symbol;
                if (ri == TP_NO_INDEX) { valid = 0; break; }
                scan_pc = program->rule_pcs[ri];
                while (scan_pc < program->instruction_count &&
                       program->instructions[scan_pc].op == (uint16_t)TP_VM_SEQ_STEP)
                    scan_pc++;
                if (scan_pc + 1u >= program->instruction_count ||
                    program->instructions[scan_pc].op != (uint16_t)TP_VM_CALL ||
                    program->instructions[scan_pc].symbol != expected_next) {
                    valid = 0;
                    break;
                }
                steps_rt[k].symbol         = st->symbol;
                steps_rt[k].head_field     = st->head_field;
                steps_rt[k].has_head_field = (uint8_t)(st->has_head_field ? 1u : 0u);
                steps_rt[k].tail_pc        = scan_pc + 1u;
                for (b = 0; b < 32u; b++)
                    steps_rt[k].union_bits[b] = st->union_bits[b];
                steps_rt[k].union_peek_ok = (uint8_t)(
                    extras_plan != 0 && extras_plan->fast_peek_eligible &&
                    tp_plan_mask_disjoint_bytes(st->union_bits,
                                                extras_plan->space_fast_bytes)
                        ? 1u : 0u);
            }
            if (!valid)
                continue;
            ladders_rt[ladder_rt_count].steps  = steps_rt;
            ladders_rt[ladder_rt_count].length = src->length;
            tp_vm_fill_rule_target(program, src->base_symbol,
                                   &ladders_rt[ladder_rt_count].base);
            for (k = 0; k + 1u < src->length; k++) {
                uint32_t ri = tp_vm_find_rule_index(program, src->steps[k].symbol);
                if (ri != TP_NO_INDEX && rule_fast_id[ri] == 0) {
                    tp_vm_fast_entry *fe = &entries[entry_count++];
                    fe->kind        = (uint8_t)TP_VM_FAST_LADDER;
                    fe->ladder_id   = ladder_rt_count;
                    fe->ladder_step = k;
                    rule_fast_id[ri] = entry_count;
                }
            }
            ladder_rt_count++;
        }
    }

    for (i = 0; i < program->rule_count; i++) {
        tp_tail_plan plan;
        if (rule_fast_id[i] != 0)
            continue;
        tp_plan_analyze_tail(
            grammar,
            (tp_tail_query){ program->rule_symbols, program->rule_count,
                             program->rule_symbols[i] },
            &plan);
        if (plan.kind == (uint8_t)TP_TAIL_DIRECT) {
            tp_vm_fast_entry *fe = &entries[entry_count++];
            fe->kind = (uint8_t)TP_VM_FAST_TAIL_DIRECT;
            tp_vm_fill_rule_target(program, plan.direct_symbol, &fe->direct);
            if (fe->direct.body_pc != TP_NO_INDEX)
                rule_fast_id[i] = entry_count;
            else
                entry_count--;
        } else if (plan.kind == (uint8_t)TP_TAIL_CHOICE) {
            tp_vm_rule_target *targets = (tp_vm_rule_target *)tp_alloc(
                arena, plan.alt_count * sizeof *targets);
            if (targets == 0)
                return;
            for (k = 0; k < plan.alt_count; k++) {
                if ((plan.tail_mask & (1ULL << k)) != 0ULL)
                    tp_vm_fill_rule_target(program, plan.target_symbols[k], &targets[k]);
            }
            if (plan.alt_count <= 8u) {
                uint8_t *masks = (uint8_t *)tp_alloc_raw(arena, 256u);
                if (masks == 0)
                    return;
                for (b = 0; b < 256u; b++)
                    masks[b] = (uint8_t)plan.choice.entries[b];
                {
                    tp_vm_fast_entry *fe = &entries[entry_count++];
                    fe->kind           = (uint8_t)TP_VM_FAST_TAIL_CHOICE;
                    fe->choice_masks8  = masks;
                    fe->choice_masks64 = 0;
                    fe->tail_mask      = plan.tail_mask;
                    fe->choice_targets = targets;
                    rule_fast_id[i]    = entry_count;
                }
            } else {
                uint64_t *masks = (uint64_t *)tp_alloc_raw(arena, 256u * sizeof *masks);
                if (masks == 0)
                    return;
                for (b = 0; b < 256u; b++)
                    masks[b] = plan.choice.entries[b];
                {
                    tp_vm_fast_entry *fe = &entries[entry_count++];
                    fe->kind           = (uint8_t)TP_VM_FAST_TAIL_CHOICE;
                    fe->choice_masks8  = 0;
                    fe->choice_masks64 = masks;
                    fe->tail_mask      = plan.tail_mask;
                    fe->choice_targets = targets;
                    rule_fast_id[i]    = entry_count;
                }
            }
        }
    }

    if (entry_count == 0)
        return;

    /* Wire chained fast_ids on direct targets, choice targets, and ladder bases. */
    for (i = 0; i < entry_count; i++) {
        tp_vm_fast_entry *fe = &entries[i];
        if (fe->kind == (uint8_t)TP_VM_FAST_TAIL_DIRECT) {
            uint32_t ri = tp_vm_find_rule_index(program, fe->direct.symbol);
            if (ri != TP_NO_INDEX)
                fe->direct.fast_id = rule_fast_id[ri];
        } else if (fe->kind == (uint8_t)TP_VM_FAST_TAIL_CHOICE) {
            uint64_t m = fe->tail_mask;
            while (m != 0ULL) {
                uint32_t alt = tp_ctz64(m);
                uint32_t ri;
                m &= (m - 1ULL);
                ri = tp_vm_find_rule_index(program, fe->choice_targets[alt].symbol);
                if (ri != TP_NO_INDEX)
                    fe->choice_targets[alt].fast_id = rule_fast_id[ri];
            }
        }
    }
    for (lid = 0; lid < ladder_rt_count; lid++) {
        uint32_t ri = tp_vm_find_rule_index(program, ladders_rt[lid].base.symbol);
        if (ri != TP_NO_INDEX)
            ladders_rt[lid].base.fast_id = rule_fast_id[ri];
    }

    /* Patch TP_VM_CALL.fast_id across the instruction stream. */
    for (i = 0; i < program->instruction_count; i++) {
        tp_instruction *ins = &program->instructions[i];
        if (ins->op == (uint16_t)TP_VM_CALL && ins->aux2 == TP_NO_SYMBOL &&
            (ins->flags >> TP_BC_SLOT_SHIFT) == 0u) {
            uint32_t ri = tp_vm_find_rule_index(program, ins->symbol);
            if (ri != TP_NO_INDEX)
                ins->fast_id = rule_fast_id[ri];
        }
    }

    fast = (tp_vm_fast *)tp_alloc(arena, sizeof *fast);
    if (fast == 0)
        return;
    fast->entries      = entries;
    fast->entry_count  = entry_count;
    fast->ladders      = ladders_rt;
    fast->ladder_count = ladder_rt_count;
    program->fast      = fast;
}

/* ** Materialize a wrapper node for a lazy-hidden rule call whose body emitted
** 0 or >= 2 children directly into its parent sink. Reparents those children
** under the new node and replaces their slice in the parent sink with it. */
int tp_vm_wrap_lazy_hidden(tp_vm_state *state, const tp_lazy_wrap *wrap)
{
    tp_tree_builder *builder = &state->parser->builder;
    tp_vm_sink      *sink    = wrap->sink;
    uint32_t         start   = wrap->start;
    uint32_t         added   = sink->count - start;
    uint32_t         node    = tp_tree_builder_push(
        builder, wrap->kind, wrap->field, wrap->start_byte, wrap->start_byte,
        TP_NO_INDEX);
    tp_node         *parent;
    if (node == TP_NO_INDEX)
        return 0;
    parent = &builder->nodes[node];
    parent->child_count = added;
    if (added > 0) {
        uint32_t first = sink->items[start];
        uint32_t last  = sink->items[sink->count - 1u];
        uint32_t s     = builder->nodes[first].start_byte;
        uint32_t en    = builder->nodes[last].end_byte;
        uint32_t k;
        for (k = start; k < sink->count; k++) {
            builder->nodes[sink->items[k]].parent = node;
            builder->nodes[sink->items[k]].next_sibling =
                (k + 1u < sink->count) ? sink->items[k + 1u] : TP_NO_INDEX;
        }
        parent->first_child = first;
        if (s < parent->start_byte)
            parent->start_byte = s;
        if (en > parent->end_byte)
            parent->end_byte = en;
    } else {
        parent->first_child = TP_NO_INDEX;
    }
    if (state->content_end > parent->end_byte)
        parent->end_byte = state->content_end;
    sink->count = start;
    return tp_vm_sink_push(builder, state->parser->arena, sink, node);
}

/* ** Execute one lowered linear-bytecode program starting at `start_pc'. */
int tp_vm_run(tp_vm_state *state, uint32_t start_pc, tp_vm_sink *root_sink,
              uint32_t root_field, uint32_t root_alias)
{
    tp_vm_call_stack calls;
    tp_vm_save_stack saves;
    const tp_program *program = state->program;
    const tp_instruction *code = program->instructions;
    const tp_vm_fast *fast = program->fast;
    tp_arena *arena = state->parser->arena;
    tp_vm_sink *cur_sink = root_sink;
    uint32_t plug_count = state->parser->engine->plug_count;
    uint32_t pc = start_pc;
    (void)root_field;
    (void)root_alias;

    if (start_pc == TP_NO_INDEX)
        return TP_VM_FAIL;

    calls.arena            = arena;
    calls.segments         = 0;
    calls.segment_count    = 0;
    calls.segment_capacity = 0;
    calls.depth            = 1u;
    calls.inline_frames[0].sink      = 0;
    calls.inline_frames[0].children  = root_sink;
    calls.inline_frames[0].return_pc = TP_NO_INDEX;
    calls.inline_frames[0].flags     = 0;
    calls.inline_frames[0].slot_count = 0;

    saves.arena            = arena;
    saves.segments         = 0;
    saves.segment_count    = 0;
    saves.segment_capacity = 0;
    saves.depth            = 0;

    for (;;) {
        const tp_instruction *in = &code[pc];
        switch ((tp_vm_op)in->op) {

        case TP_VM_MATCH_LIT: {
            tinyparse_string lit = in->pattern->text;
            uint32_t end;
            if ((in->flags & TP_BC_FLAG_SKIP_EXTRAS) == 0u &&
                !tp_vm_extras(state, cur_sink))
                return TP_VM_OOM;
            if (lit.length == 1u) {
                if (state->position >= state->length ||
                    state->input[state->position] != lit.pointer[0]) {
                    tp_vm_note_failure(state, in->symbol);
                    goto fail_seq_check;
                }
                end = state->position + 1u;
            } else if (lit.length == 2u) {
                if (state->position + 2u > state->length ||
                    state->input[state->position] != lit.pointer[0] ||
                    state->input[state->position + 1u] != lit.pointer[1]) {
                    tp_vm_note_failure(state, in->symbol);
                    goto fail_seq_check;
                }
                end = state->position + 2u;
            } else {
                uint32_t j;
                if (state->position + lit.length > state->length) {
                    tp_vm_note_failure(state, in->symbol);
                    goto fail_seq_check;
                }
                for (j = 0; j < lit.length; j++) {
                    if (state->input[state->position + j] != lit.pointer[j]) {
                        tp_vm_note_failure(state, in->symbol);
                        goto fail_seq_check;
                    }
                }
                end = state->position + lit.length;
            }
            if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, cur_sink))
                return TP_VM_OOM;
            {
                uint32_t emit_kind = (in->aux2 != TP_NO_SYMBOL) ? in->aux2 : in->symbol;
                uint32_t node = tp_tree_builder_push(
                    &state->parser->builder, emit_kind, in->aux,
                    state->position, end, TP_NO_INDEX);
                if (node == TP_NO_INDEX)
                    return TP_VM_OOM;
                state->position    = end;
                state->content_end = end;
                if (plug_count != 0)
                    tp_vm_trace_symbol(state, "token", emit_kind);
                if (cur_sink != 0 &&
                    !tp_vm_sink_push(&state->parser->builder, arena, cur_sink, node))
                    return TP_VM_OOM;
            }
            pc++;
            continue;
        }

        case TP_VM_MATCH_TOK: {
            tp_ir   *pat  = in->pattern;
            uint32_t kind = in->symbol;
            uint32_t end;
            int      matched = -1;
            if ((in->flags & TP_BC_FLAG_SKIP_EXTRAS) == 0u &&
                !tp_vm_extras(state, cur_sink))
                return TP_VM_OOM;
            if ((in->flags & TP_BC_FLAG_REDIRECT) != 0 &&
                state->active_goal != TP_NO_SYMBOL) {
                const tp_ir *param_pat;
                uint32_t param_kind;
                if (tp_vm_goal_redirect_param(state, kind, &param_pat, &param_kind)) {
                    pat  = (tp_ir *)param_pat;
                    kind = param_kind;
                } else {
                    const tp_token_def *redirect = tp_vm_goal_redirect(state, kind);
                    if (redirect != 0) {
                        pat  = redirect->pattern;
                        kind = redirect->symbol;
                    }
                }
            }
            if (pat == 0) {
                matched = 0;
            } else {
                if (pat->first_byte_state != 0 && !pat->first_byte_any) {
                    if (state->position >= state->length ||
                        ((pat->first_byte_set[state->input[state->position] >> 3] >>
                          (state->input[state->position] & 7)) & 1u) == 0)
                        matched = 0;
                }
                if (matched < 0) {
                    const tp_token_program *tprog = pat->token_program;
                    if (tprog != 0 && tprog->ok && tprog->fast_kind != TP_TFAST_NONE) {
                        tp_token_cursor cursor;
                        cursor.input  = state->input;
                        cursor.length = state->length;
                        cursor.start  = state->position;
                        matched = tp_token_try_fast(tprog, cursor, &end);
                    }
                    if (matched < 0)
                        matched = tp_token_match_memo(
                            state->parser->engine, pat, state->input,
                            state->length, state->position,
                            state->active_goal, 0, &end);
                }
            }
            if (!matched) {
                tp_vm_note_failure(state, kind);
                goto fail_seq_check;
            }
            if (tp_vm_held_pending(state) != 0 && !tp_vm_flush_held(state, cur_sink))
                return TP_VM_OOM;
            {
                uint32_t emit_kind = (in->aux2 != TP_NO_SYMBOL) ? in->aux2 : kind;
                uint32_t node = tp_tree_builder_push(
                    &state->parser->builder, emit_kind, in->aux,
                    state->position, end, TP_NO_INDEX);
                if (node == TP_NO_INDEX)
                    return TP_VM_OOM;
                state->position    = end;
                state->content_end = end;
                if (plug_count != 0)
                    tp_vm_trace_symbol(state, "token", emit_kind);
                if (cur_sink != 0 &&
                    !tp_vm_sink_push(&state->parser->builder, arena, cur_sink, node))
                    return TP_VM_OOM;
            }
            pc++;
            continue;
        }

        case TP_VM_CALL: {
            uint32_t field      = in->aux;
            uint32_t alias      = in->aux2;
            uint32_t kind       = (alias != TP_NO_SYMBOL) ? alias : in->symbol;
            uint8_t  slot_count = (uint8_t)(in->flags >> TP_BC_SLOT_SHIFT);
            uint8_t  seq_bit    = (in->flags & TP_BC_FLAG_SEQ_ITEM) ? (uint8_t)TP_CALL_SEQ_ITEM : 0u;

            /* Fast clean path: no rule memo active, below threshold, no trace plug. */
            if (!state->memo_active &&
                ++state->call_attempts <= state->memo_threshold &&
                plug_count == 0) {
                uint32_t target_pc  = in->target;
                uint16_t call_flags = in->flags;
                uint32_t fast_id    = in->fast_id;
                uint32_t ret_pc     = pc + 1u;
                uint32_t call_field = field;
                uint8_t  call_seq   = seq_bit;

                if (fast_id != 0 && fast != 0 && alias == TP_NO_SYMBOL &&
                    tp_vm_held_pending(state) == 0 && state->recover == 0) {
                    for (;;) {
                        const tp_vm_fast_entry *fe = &fast->entries[fast_id - 1u];
                        if (fe->kind == (uint8_t)TP_VM_FAST_TAIL_DIRECT) {
                            if (state->no_extras != 0 || state->position >= state->length ||
                                (!state->grammar->extras_lead_open && state->grammar->extras_lead_state &&
                                 ((state->grammar->extras_lead[state->input[state->position] >> 3] >>
                                   (state->input[state->position] & 7)) & 1u) == 0u)) {
                                if (++state->call_attempts > state->memo_threshold)
                                    break;
                                target_pc  = fe->direct.body_pc;
                                kind       = fe->direct.symbol;
                                call_flags = fe->direct.call_flags;
                                slot_count = (uint8_t)(call_flags >> TP_BC_SLOT_SHIFT);
                                fast_id    = fe->direct.fast_id;
                                if (fast_id != 0)
                                    continue;
                            }
                            break;
                        }
                        if (fe->kind == (uint8_t)TP_VM_FAST_TAIL_CHOICE) {
                            if (state->position < state->length) {
                                uint8_t b = state->input[state->position];
                                if (state->no_extras != 0 ||
                                    (!state->grammar->extras_lead_open && state->grammar->extras_lead_state &&
                                     ((state->grammar->extras_lead[b >> 3] >> (b & 7)) & 1u) == 0u)) {
                                    uint64_t m = fe->choice_masks8 != 0
                                        ? (uint64_t)fe->choice_masks8[b]
                                        : fe->choice_masks64[b];
                                    if (m != 0ULL && (m & (m - 1ULL)) == 0ULL &&
                                        (m & fe->tail_mask) != 0ULL) {
                                        const tp_vm_rule_target *rt = &fe->choice_targets[tp_ctz64(m)];
                                        if (++state->call_attempts > state->memo_threshold)
                                            break;
                                        target_pc  = rt->body_pc;
                                        kind       = rt->symbol;
                                        call_flags = rt->call_flags;
                                        slot_count = (uint8_t)(call_flags >> TP_BC_SLOT_SHIFT);
                                        fast_id    = rt->fast_id;
                                        if (fast_id != 0)
                                            continue;
                                    }
                                }
                            }
                            break;
                        }
                        if (fe->kind == (uint8_t)TP_VM_FAST_LADDER && cur_sink != 0) {
                            const tp_vm_ladder_rt *ld = &fast->ladders[fe->ladder_id];
                            tp_vm_call_frame *lcf;
                            uint32_t l_sc  = state->parser->builder.count;
                            uint32_t l_sp  = state->position;
                            uint32_t l_ss  = cur_sink->count;
                            uint64_t l_sh  = tp_vm_held_mark(state);
                            uint32_t l_sce = state->content_end;
                            state->call_attempts += (ld->length - fe->ladder_step);
                            if (!tp_vm_extras(state, cur_sink))
                                return TP_VM_OOM;
                            lcf = tp_vm_call_push(&calls);
                            if (lcf == 0)
                                return TP_VM_OOM;
                            lcf->sink          = cur_sink;
                            lcf->children      = cur_sink;
                            lcf->return_pc     = ret_pc;
                            lcf->target        = fe->ladder_id;
                            lcf->field         = call_field;
                            lcf->alias         = fe->ladder_step;
                            lcf->kind          = ld->length;
                            lcf->node          = cur_sink->count;
                            lcf->saved_count   = l_sc;
                            lcf->saved_pos     = l_sp;
                            lcf->saved_sink    = l_ss;
                            lcf->saved_held    = l_sh;
                            lcf->saved_content = l_sce;
                            lcf->memo_pos      = state->content_end;
                            lcf->slot_count    = 0;
                            lcf->flags         = (uint8_t)(TP_CALL_LADDER | call_seq);
                            ret_pc     = TP_VM_LADDER_RESUME_PC;
                            call_field = ld->steps[ld->length - 1u].has_head_field
                                             ? ld->steps[ld->length - 1u].head_field
                                             : TP_NO_SYMBOL;
                            call_seq   = 0u;
                            target_pc  = ld->base.body_pc;
                            kind       = ld->base.symbol;
                            call_flags = ld->base.call_flags;
                            slot_count = (uint8_t)(call_flags >> TP_BC_SLOT_SHIFT);
                            fast_id    = ld->base.fast_id;
                            if (fast_id != 0 && tp_vm_held_pending(state) == 0)
                                continue;
                        }
                        break;
                    }
                }

                {
                    tp_vm_call_frame *cf = tp_vm_call_push(&calls);
                    if (cf == 0)
                        return TP_VM_OOM;
                    cf->sink          = cur_sink;
                    cf->return_pc     = ret_pc;
                    cf->target        = target_pc;
                    cf->field         = call_field;
                    cf->alias         = alias;
                    cf->kind          = kind;
                    cf->saved_count   = state->parser->builder.count;
                    cf->saved_pos     = state->position;
                    cf->saved_sink    = cur_sink ? cur_sink->count : 0u;
                    cf->saved_held    = tp_vm_held_mark(state);
                    cf->saved_content = state->content_end;
                    cf->slot_count    = slot_count;
                    if (!tp_vm_extras(state, cur_sink))
                        return TP_VM_OOM;
                    if ((call_flags & TP_BC_FLAG_TRANSPARENT) != 0) {
                        cf->children = cur_sink;
                        cf->node     = cur_sink ? cur_sink->count : 0u;
                        cf->flags    = (uint8_t)(TP_CALL_TRANSPARENT | call_seq);
                    } else if ((call_flags & TP_BC_FLAG_HIDDEN) != 0 && cur_sink != 0) {
                        cf->children = cur_sink;
                        cf->node     = cur_sink->count;
                        cf->memo_pos = state->content_end;
                        cf->flags    = (uint8_t)(TP_CALL_HIDDEN_LAZY | call_seq);
                    } else {
                        uint32_t node = tp_tree_builder_push(
                            &state->parser->builder, kind, call_field,
                            state->content_end, state->content_end, TP_NO_INDEX);
                        if (node == TP_NO_INDEX)
                            return TP_VM_OOM;
                        cf->children = &cf->children_storage;
                        cf->node     = node;
                        tp_vm_sink_init(cf->children, node);
                        cf->flags    = (uint8_t)((call_flags & TP_BC_FLAG_HIDDEN ? TP_CALL_HIDDEN : 0u) | call_seq);
                    }
                    if (slot_count > 0 &&
                        tp_slot_scope_push(state->parser, arena, slot_count) == 0)
                        return TP_VM_OOM;
                    cur_sink = cf->children;
                    pc       = target_pc;
                    continue;
                }
            }

            /* Slow path: adaptive/forced rule memo or trace plug active. */
            {
                uint32_t memo_pos = state->position;
                int memoable;
                int seen_success = 0;
                if (!state->memo_active && state->call_attempts > state->memo_threshold) {
                    state->memo_active = 1;
                    tp_vm_trace_symbol(state, "rule.memo-on", kind);
                    tp_rule_memo_ensure(&state->rule_memo);
                    tp_extras_memo_ensure(&state->extras_memo);
                }
                memoable = (state->memo_active && state->recover == 0 &&
                            state->no_extras == 0 && tp_vm_held_pending(state) == 0 &&
                            state->rule_memo.capacity != 0);
                if (memoable) {
                    tp_rule_key key = { in->target, memo_pos, state->active_goal,
                                        state->context, field, alias };
                    tp_rule_slot *hit = tp_rule_memo_probe(&state->rule_memo, &key);
                    if (tp_rule_slot_live(&state->rule_memo, hit)) {
                        if (hit->matched == TP_RULE_FAIL)
                            goto fail_seq_check;
                        if (hit->matched == TP_RULE_SUCCESS) {
                            if (!tp_vm_extras(state, cur_sink))
                                return TP_VM_OOM;
                            tp_vm_trace_symbol(state, "rule.replay", kind);
                            if (!tp_vm_replay_success(state, cur_sink, hit))
                                return TP_VM_OOM;
                            pc++;
                            continue;
                        }
                        seen_success = 1;
                    }
                }
                {
                    tp_vm_call_frame *cf = tp_vm_call_push(&calls);
                    if (cf == 0)
                        return TP_VM_OOM;
                    cf->sink          = cur_sink;
                    cf->return_pc     = pc + 1u;
                    cf->target        = in->target;
                    cf->field         = field;
                    cf->alias         = alias;
                    cf->kind          = kind;
                    cf->saved_count   = state->parser->builder.count;
                    cf->saved_pos     = state->position;
                    cf->saved_sink    = cur_sink ? cur_sink->count : 0u;
                    cf->saved_held    = tp_vm_held_mark(state);
                    cf->saved_content = state->content_end;
                    cf->memo_pos      = memo_pos;
                    cf->diag_before   = state->parser->diagnostics.count;
                    cf->slot_count    = slot_count;
                    if (!tp_vm_extras(state, cur_sink))
                        return TP_VM_OOM;
                    if (tp_vm_held_pending(state) != 0)
                        memoable = 0;
                    if (!memoable && (in->flags & TP_BC_FLAG_TRANSPARENT) != 0) {
                        cf->children = cur_sink;
                        cf->node     = cur_sink ? cur_sink->count : 0u;
                        cf->flags    = (uint8_t)(TP_CALL_TRANSPARENT | seq_bit);
                    } else {
                        uint32_t node = tp_tree_builder_push(
                            &state->parser->builder, kind, field,
                            state->content_end, state->content_end, TP_NO_INDEX);
                        if (node == TP_NO_INDEX)
                            return TP_VM_OOM;
                        cf->children = &cf->children_storage;
                        cf->node     = node;
                        tp_vm_sink_init(cf->children, node);
                        cf->flags = (uint8_t)(
                            (in->flags & TP_BC_FLAG_HIDDEN ? TP_CALL_HIDDEN : 0u) |
                            (memoable ? TP_CALL_MEMOABLE : 0u) |
                            (seen_success ? TP_CALL_SEEN_SUCCESS : 0u) |
                            seq_bit);
                    }
                    if (plug_count != 0)
                        tp_vm_trace_symbol(state, "rule.enter", kind);
                    if (slot_count > 0 &&
                        tp_slot_scope_push(state->parser, arena, slot_count) == 0)
                        return TP_VM_OOM;
                    cur_sink = cf->children;
                    pc       = in->target;
                    continue;
                }
            }
        }

        case TP_VM_RET: {
            tp_vm_call_frame *cf = tp_vm_call_at(&calls, calls.depth - 1u);
            tp_vm_sink *parent_sink = cf->sink;
            if ((cf->flags & TP_CALL_LADDER) != 0)
                goto ladder_resume;
            if (cf->slot_count > 0)
                tp_slot_scope_pop(state->parser);
            if ((cf->flags & TP_CALL_HIDDEN_LAZY) != 0) {
                if (parent_sink->count - cf->node == 1u) {
                    state->parser->builder.nodes[parent_sink->items[cf->node]].field = cf->field;
                } else {
                    tp_lazy_wrap wrap;
                    wrap.sink       = parent_sink;
                    wrap.start      = cf->node;
                    wrap.kind       = cf->kind;
                    wrap.field      = cf->field;
                    wrap.start_byte = cf->memo_pos;
                    if (!tp_vm_wrap_lazy_hidden(state, &wrap))
                        return TP_VM_OOM;
                }
            } else if ((cf->flags & TP_CALL_TRANSPARENT) != 0) {
                if (parent_sink != 0 && parent_sink->count > cf->node)
                    state->parser->builder.nodes[parent_sink->items[cf->node]].field = cf->field;
                if (plug_count != 0)
                    tp_vm_trace_symbol(state, "rule.exit", cf->kind);
            } else if ((cf->flags & TP_CALL_HIDDEN) != 0 && cf->children->count == 1u) {
                tp_tree_builder *builder = &state->parser->builder;
                uint32_t child = cf->children->items[0];
                if (plug_count != 0)
                    tp_vm_trace_symbol(state, "rule.exit", cf->kind);
                builder->nodes[child].field        = cf->field;
                builder->nodes[child].parent       = TP_NO_INDEX;
                builder->nodes[child].next_sibling = TP_NO_INDEX;
                if (parent_sink != 0 &&
                    !tp_vm_sink_push(builder, arena, parent_sink, child))
                    return TP_VM_OOM;
            } else {
                tp_vm_sink_close(&state->parser->builder, cf->node, cf->children);
                if (state->content_end > state->parser->builder.nodes[cf->node].end_byte)
                    state->parser->builder.nodes[cf->node].end_byte = state->content_end;
                if (plug_count != 0)
                    tp_vm_trace_symbol(state, "rule.exit", cf->kind);
                if (parent_sink != 0 &&
                    !tp_vm_sink_push(&state->parser->builder, arena, parent_sink, cf->node))
                    return TP_VM_OOM;
                if ((cf->flags & TP_CALL_MEMOABLE) != 0 &&
                    tp_vm_held_pending(state) == 0 &&
                    state->parser->diagnostics.count == cf->diag_before &&
                    state->parser->builder.count - cf->node >= TP_RULE_MEMO_MIN_SUBTREE) {
                    tp_rule_slot entry = {
                        { cf->target, cf->memo_pos, state->active_goal,
                          state->context, cf->field, cf->alias },
                        TP_RULE_SEEN, 0, 0, 0 };
                    tp_rule_slot *slot = tp_rule_memo_probe(&state->rule_memo, &entry.key);
                    if ((cf->flags & TP_CALL_SEEN_SUCCESS) != 0) {
                        entry.snapshot = tp_vm_snapshot_subtree(
                            &state->parser->builder, cf->node,
                            state->parser->builder.count, &entry.snap_count);
                        entry.matched = TP_RULE_SUCCESS;
                        entry.end     = state->position;
                        if (entry.snapshot != 0)
                            tp_rule_memo_store(&state->rule_memo, slot, &entry);
                    } else {
                        tp_rule_memo_store(&state->rule_memo, slot, &entry);
                    }
                }
            }
            calls.depth--;
            cur_sink = parent_sink;
            pc       = cf->return_pc;
            if (pc != TP_VM_LADDER_RESUME_PC)
                continue;

        ladder_resume:
            for (;;) {
                tp_vm_call_frame *lcf = tp_vm_call_at(&calls, calls.depth - 1u);
                const tp_vm_ladder_rt *ld = &fast->ladders[lcf->target];
                uint32_t entry_step = lcf->alias;
                uint32_t cur_step   = lcf->kind;
                tp_vm_sink *lsink   = lcf->sink;

                if (cur_step == ld->length) {
                    if (lsink->count - lcf->node == 1u &&
                        tp_vm_mask_rejects(state, ld->steps[entry_step].union_bits,
                                           ld->steps[entry_step].union_peek_ok)) {
                        state->parser->builder.nodes[lsink->items[lcf->node]].field = lcf->field;
                        calls.depth--;
                        cur_sink = lsink;
                        pc       = lcf->return_pc;
                        if (pc == TP_VM_LADDER_RESUME_PC)
                            continue;
                        break;
                    }
                    lcf->kind = ld->length - 1u;
                    cur_sink  = lsink;
                    pc        = ld->steps[ld->length - 1u].tail_pc;
                    break;
                }
                {
                    const tp_vm_ladder_step_rt *st = &ld->steps[cur_step];
                    uint32_t ld_field = (cur_step == entry_step)
                        ? lcf->field
                        : (ld->steps[cur_step - 1u].has_head_field
                               ? ld->steps[cur_step - 1u].head_field
                               : TP_NO_SYMBOL);
                    if (lsink->count - lcf->node == 1u) {
                        state->parser->builder.nodes[lsink->items[lcf->node]].field = ld_field;
                    } else {
                        tp_lazy_wrap wrap;
                        wrap.sink       = lsink;
                        wrap.start      = lcf->node;
                        wrap.kind       = st->symbol;
                        wrap.field      = ld_field;
                        wrap.start_byte = lcf->memo_pos;
                        if (!tp_vm_wrap_lazy_hidden(state, &wrap))
                            return TP_VM_OOM;
                    }
                    if (cur_step == entry_step) {
                        calls.depth--;
                        cur_sink = lsink;
                        pc       = lcf->return_pc;
                        if (pc == TP_VM_LADDER_RESUME_PC)
                            continue;
                        break;
                    }
                    if (tp_vm_mask_rejects(state, ld->steps[entry_step].union_bits,
                                           ld->steps[entry_step].union_peek_ok)) {
                        state->parser->builder.nodes[lsink->items[lcf->node]].field = lcf->field;
                        calls.depth--;
                        cur_sink = lsink;
                        pc       = lcf->return_pc;
                        if (pc == TP_VM_LADDER_RESUME_PC)
                            continue;
                        break;
                    }
                    lcf->kind = cur_step - 1u;
                    cur_sink  = lsink;
                    pc        = ld->steps[cur_step - 1u].tail_pc;
                    break;
                }
            }
            continue;
        }

        case TP_VM_CHOICE: {
            const tp_vm_choice *ch = &program->choices[in->aux];
            uint32_t saved_count   = state->parser->builder.count;
            uint32_t saved_pos     = state->position;
            uint32_t saved_sink    = cur_sink ? cur_sink->count : 0u;
            uint64_t saved_held    = tp_vm_held_mark(state);
            uint32_t saved_content = state->content_end;
            const tp_ir *outer_recover = state->recover;
            state->recover = 0;
            if ((in->flags & TP_BC_FLAG_SKIP_EXTRAS) == 0u) {
                if (!tp_vm_extras(state, cur_sink)) {
                    state->recover = outer_recover;
                    return TP_VM_OOM;
                }
            } else if (tp_vm_held_pending(state) != 0 &&
                       !tp_vm_flush_held(state, cur_sink)) {
                state->recover = outer_recover;
                return TP_VM_OOM;
            }
        choice_dispatch:
            if (ch->masks8 != 0) {
                uint8_t m = (state->position < state->length)
                                ? ch->masks8[state->input[state->position]]
                                : (uint8_t)ch->eof_mask;
                if (m == 0) {
                    state->recover = outer_recover;
                    goto fail;
                }
                {
                    uint32_t alt = tp_ctz64((uint64_t)m);
                    uint8_t  rem = (uint8_t)(m & (uint8_t)(m - 1u));
                    if (rem == 0 && outer_recover == 0 &&
                        state->parser->slot_scope_count == 0) {
                        pc = program->choice_alts[ch->alt_start + alt];
                        continue;
                    }
                    {
                        tp_vm_save *sv;
                        if (!tp_slot_save_push(state)) {
                            state->recover = outer_recover;
                            return TP_VM_OOM;
                        }
                        sv = tp_vm_save_push(&saves);
                        if (sv == 0) {
                            state->recover = outer_recover;
                            return TP_VM_OOM;
                        }
                        sv->kind           = (uint8_t)TP_SAVE_CHOICE_MASK;
                        sv->call_depth     = calls.depth;
                        sv->saved_count    = saved_count;
                        sv->saved_pos      = saved_pos;
                        sv->saved_sink     = saved_sink;
                        sv->saved_held     = saved_held;
                        sv->saved_content  = saved_content;
                        sv->outer_recover  = outer_recover;
                        sv->aux            = in->aux;
                        sv->remaining_mask = (uint64_t)rem;
                        pc = program->choice_alts[ch->alt_start + alt];
                        continue;
                    }
                }
            } else if (ch->masks64 != 0) {
                uint64_t m = (state->position < state->length)
                                 ? ch->masks64[state->input[state->position]]
                                 : ch->eof_mask;
                if (m == 0) {
                    state->recover = outer_recover;
                    goto fail;
                }
                {
                    uint32_t alt = tp_ctz64(m);
                    uint64_t rem = m & (m - 1ULL);
                    if (rem == 0 && outer_recover == 0 &&
                        state->parser->slot_scope_count == 0) {
                        pc = program->choice_alts[ch->alt_start + alt];
                        continue;
                    }
                    {
                        tp_vm_save *sv;
                        if (!tp_slot_save_push(state)) {
                            state->recover = outer_recover;
                            return TP_VM_OOM;
                        }
                        sv = tp_vm_save_push(&saves);
                        if (sv == 0) {
                            state->recover = outer_recover;
                            return TP_VM_OOM;
                        }
                        sv->kind           = (uint8_t)TP_SAVE_CHOICE_MASK;
                        sv->call_depth     = calls.depth;
                        sv->saved_count    = saved_count;
                        sv->saved_pos      = saved_pos;
                        sv->saved_sink     = saved_sink;
                        sv->saved_held     = saved_held;
                        sv->saved_content  = saved_content;
                        sv->outer_recover  = outer_recover;
                        sv->aux            = in->aux;
                        sv->remaining_mask = rem;
                        pc = program->choice_alts[ch->alt_start + alt];
                        continue;
                    }
                }
            } else {
                if (program->arena != 0 && ch->count >= 1u && ch->count <= 64u) {
                    tp_vm_choice_build_masks(state->grammar, (tp_program *)program, in->aux);
                    if (ch->masks8 != 0 || ch->masks64 != 0)
                        goto choice_dispatch;
                }
                {
                uint32_t look = state->position;
                uint32_t i = 0;
                while (i < ch->count) {
                    tp_ir *src = program->choice_sources[ch->alt_start + i];
                    if (src != 0 &&
                        !tp_choice_first_admits_fast(state->grammar, src,
                                                     state->input, state->length, look)) {
                        i++;
                        continue;
                    }
                    break;
                }
                if (i >= ch->count) {
                    state->recover = outer_recover;
                    goto fail;
                }
                {
                    tp_vm_save *sv;
                    if (!tp_slot_save_push(state)) {
                        state->recover = outer_recover;
                        return TP_VM_OOM;
                    }
                    sv = tp_vm_save_push(&saves);
                    if (sv == 0) {
                        state->recover = outer_recover;
                        return TP_VM_OOM;
                    }
                    sv->kind          = (uint8_t)TP_SAVE_CHOICE_OPEN;
                    sv->call_depth    = calls.depth;
                    sv->saved_count   = saved_count;
                    sv->saved_pos     = saved_pos;
                    sv->saved_sink    = saved_sink;
                    sv->saved_held    = saved_held;
                    sv->saved_content = saved_content;
                    sv->outer_recover = outer_recover;
                    sv->aux           = in->aux;
                    sv->aux2          = look;
                    sv->reps          = i;
                    pc = program->choice_alts[ch->alt_start + i];
                    continue;
                }
                }
            }
        }

        case TP_VM_COMMIT: {
            if (saves.depth > 0) {
                tp_vm_save *sv = tp_vm_save_top(&saves);
                if (sv->call_depth == calls.depth && sv->aux == in->aux &&
                    sv->kind <= (uint8_t)TP_SAVE_CHOICE_OPEN) {
                    tp_slot_save_commit_pop(state);
                    state->recover = sv->outer_recover;
                    saves.depth--;
                }
            }
            pc = in->target;
            continue;
        }

        case TP_VM_COMMIT_OPT: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            tp_slot_save_commit_pop(state);
            state->recover = sv->outer_recover;
            saves.depth--;
            pc = in->target;
            continue;
        }

        case TP_VM_SAVE_OPT: {
            tp_vm_save *sv;
            if (tp_vm_first_rejects(state, in)) {
                pc = in->target;
                continue;
            }
            sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind          = (uint8_t)TP_SAVE_OPT;
            sv->call_depth    = calls.depth;
            sv->target        = in->target;
            sv->saved_count   = state->parser->builder.count;
            sv->saved_pos     = state->position;
            sv->saved_sink    = cur_sink ? cur_sink->count : 0u;
            sv->saved_held    = tp_vm_held_mark(state);
            sv->saved_content = state->content_end;
            sv->outer_recover = state->recover;
            state->recover    = 0;
            if (!tp_slot_save_push(state)) {
                state->recover = sv->outer_recover;
                return TP_VM_OOM;
            }
            pc++;
            continue;
        }

        case TP_VM_REPEAT_BEGIN: {
            tp_vm_save *sv;
            if (in->aux == 0 && tp_vm_first_rejects(state, in)) {
                pc = in->target;
                continue;
            }
            sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind          = (uint8_t)TP_SAVE_REPEAT;
            sv->call_depth    = calls.depth;
            sv->target        = in->target;
            sv->aux           = in->aux;  /* min */
            sv->aux2          = in->aux2; /* max */
            sv->reps          = 0;
            sv->saved_count   = state->parser->builder.count;
            sv->saved_pos     = state->position;
            sv->saved_sink    = cur_sink ? cur_sink->count : 0u;
            sv->saved_held    = tp_vm_held_mark(state);
            sv->saved_content = state->content_end;
            sv->outer_recover = state->recover;
            state->recover    = 0;
            if (!tp_slot_save_push(state)) {
                state->recover = sv->outer_recover;
                return TP_VM_OOM;
            }
            pc++;
            continue;
        }

        case TP_VM_REPEAT_STEP: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            tp_slot_save_commit_pop(state);
            if (state->position == sv->saved_pos) {
                uint32_t ok = (sv->reps >= sv->aux);
                state->recover = sv->outer_recover;
                saves.depth--;
                if (ok) {
                    pc++;
                    continue;
                }
                goto fail;
            }
            sv->reps++;
            if ((sv->aux2 != 0 && sv->reps >= sv->aux2) ||
                tp_vm_first_rejects(state, in)) {
                uint32_t ok = (sv->reps >= sv->aux);
                state->recover = sv->outer_recover;
                saves.depth--;
                if (ok) {
                    pc++;
                    continue;
                }
                goto fail;
            }
            sv->saved_count   = state->parser->builder.count;
            sv->saved_pos     = state->position;
            sv->saved_sink    = cur_sink ? cur_sink->count : 0u;
            sv->saved_held    = tp_vm_held_mark(state);
            sv->saved_content = state->content_end;
            if (!tp_slot_save_push(state)) {
                state->recover = sv->outer_recover;
                return TP_VM_OOM;
            }
            pc = in->target;
            continue;
        }

        case TP_VM_NOT_RULE: {
            const tp_ir *guard = in->pattern;
            if (in->symbol == TP_NO_SYMBOL && guard != 0) {
                if (guard->op == TP_OP_LITERAL) {
                    tinyparse_string lit = guard->text;
                    if (lit.length == 1u) {
                        if (state->position < state->length &&
                            state->input[state->position] == lit.pointer[0])
                            goto fail;
                        pc++;
                        continue;
                    }
                    if (lit.length == 2u) {
                        if (state->position + 2u <= state->length &&
                            state->input[state->position] == lit.pointer[0] &&
                            state->input[state->position + 1u] == lit.pointer[1])
                            goto fail;
                        pc++;
                        continue;
                    }
                } else if (guard->op == TP_OP_CLASS) {
                    if (state->position < state->length &&
                        tp_class_has(&guard->cls, state->input[state->position]))
                        goto fail;
                    pc++;
                    continue;
                }
            }
            if (tp_vm_not_rule_guard(state, guard, in->symbol))
                goto fail;
            pc++;
            continue;
        }

        case TP_VM_BYTE: {
            int sig = tp_vm_do_byte_pattern(state, in->pattern, cur_sink);
            if (sig == TP_VM_OOM)
                return TP_VM_OOM;
            if (sig != TP_VM_MATCH_OK)
                goto fail_seq_check;
            pc++;
            continue;
        }

        case TP_VM_EOF: {
            int sig = tp_vm_do_eof(state, cur_sink);
            if (sig == TP_VM_OOM)
                return TP_VM_OOM;
            if (sig != TP_VM_MATCH_OK)
                goto fail_seq_check;
            pc++;
            continue;
        }

        case TP_VM_JMP:
            pc = in->target;
            continue;

        case TP_VM_OP_FAIL:
            goto fail_seq_check;

        case TP_VM_HALT:
            return TP_VM_MATCH_OK;

        case TP_VM_SEQ_STEP:
            if (state->recover != 0) {
                tp_vm_save *sv = tp_vm_save_push(&saves);
                if (sv == 0)
                    return TP_VM_OOM;
                sv->kind       = (uint8_t)TP_SAVE_SEQ_STEP;
                sv->call_depth = calls.depth;
                sv->target     = in->target;
            }
            pc++;
            continue;

        case TP_VM_SEQ_STEP_END:
            if (saves.depth > 0) {
                tp_vm_save *sv = tp_vm_save_top(&saves);
                if (sv->call_depth == calls.depth && sv->kind == (uint8_t)TP_SAVE_SEQ_STEP)
                    saves.depth--;
            }
            pc++;
            continue;

        case TP_VM_GOAL_PUSH: {
            tp_vm_save *sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind           = (uint8_t)TP_SAVE_GOAL;
            sv->call_depth     = calls.depth;
            sv->aux            = state->active_goal;
            state->active_goal = in->symbol;
            pc++;
            continue;
        }

        case TP_VM_GOAL_POP: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            state->active_goal = sv->aux;
            saves.depth--;
            pc++;
            continue;
        }

        case TP_VM_CONTEXT_PUSH: {
            tp_vm_save *sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind       = (uint8_t)TP_SAVE_CONTEXT;
            sv->call_depth = calls.depth;
            sv->aux        = state->context;
            state->context = in->aux2 == TP_CONTEXT_WITH ? state->context | in->aux
                                                         : state->context & ~in->aux;
            pc++;
            continue;
        }

        case TP_VM_CONTEXT_POP: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            state->context = sv->aux;
            saves.depth--;
            pc++;
            continue;
        }

        case TP_VM_CONTEXT_TEST:
            if (((state->context & in->aux) != 0) != (in->aux2 == TP_CONTEXT_IF))
                goto fail;
            pc++;
            continue;

        case TP_VM_NO_EXTRAS_PUSH: {
            tp_vm_save *sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind         = (uint8_t)TP_SAVE_NO_EXTRAS;
            sv->call_depth   = calls.depth;
            sv->aux          = (uint32_t)state->no_extras;
            state->no_extras = (in->aux == 0) ? 1 : 0;
            pc++;
            continue;
        }

        case TP_VM_NO_EXTRAS_POP: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            state->no_extras = (int)sv->aux;
            saves.depth--;
            pc++;
            continue;
        }

        case TP_VM_RECOVER_BEGIN: {
            tp_vm_save *sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind          = (uint8_t)TP_SAVE_RECOVER;
            sv->step          = 0;
            sv->call_depth    = calls.depth;
            sv->target        = in->target;
            sv->ir            = in->pattern;
            sv->saved_count   = state->parser->builder.count;
            sv->saved_pos     = state->position;
            sv->saved_sink    = cur_sink ? cur_sink->count : 0u;
            sv->saved_held    = tp_vm_held_mark(state);
            sv->saved_content = state->content_end;
            sv->outer_recover = state->recover;
            sv->aux           = (uint32_t)state->recover_fired;
            sv->aux2          = state->recover_start;
            pc++;
            continue;
        }

        case TP_VM_RECOVER_END: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            if (sv->step != 0) {
                state->recover       = sv->outer_recover;
                state->recover_fired = (int)sv->aux;
                state->recover_start = sv->aux2;
            }
            saves.depth--;
            pc++;
            continue;
        }

        case TP_VM_INJECT: {
            uint32_t region = in->target;
            int sig = tp_vm_do_inject(state, cur_sink, in->pattern,
                                      tp_vm_inject_body_run, &region);
            if (sig == TP_VM_OOM)
                return TP_VM_OOM;
            if (sig != TP_VM_MATCH_OK)
                goto fail;
            pc++;
            continue;
        }

        case TP_VM_DEFERRED_SLOT:
            if (!tp_slot_claim(state, in->symbol))
                goto fail_seq_check;
            pc++;
            continue;

        case TP_VM_DEFER_BEGIN: {
            tp_vm_save *sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind       = (uint8_t)TP_SAVE_DEFER;
            sv->call_depth = calls.depth;
            sv->saved_pos  = state->position;
            sv->saved_sink = cur_sink ? cur_sink->count : 0u;
            pc++;
            continue;
        }

        case TP_VM_DEFER_END: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            uint32_t start = sv->saved_pos;
            uint32_t look  = sv->saved_sink;
            uint32_t len   = state->position - start;
            tp_slot_frame *slot;
            tp_deferred_item item;
            uint8_t *copy = 0;
            saves.depth--;
            if (len > 0) {
                uint32_t b;
                copy = (uint8_t *)tp_alloc(arena, len);
                if (copy == 0)
                    return TP_VM_OOM;
                for (b = 0; b < len; b++)
                    copy[b] = state->input[start + b];
            }
            item.text       = copy;
            item.text_len   = len;
            item.node_index = (cur_sink != 0 && cur_sink->count > look)
                                  ? cur_sink->items[look] : TP_NO_INDEX;
            item._pad       = 0;
            slot = tp_slot_resolve(state, in->symbol);
            if (slot != 0 && !tp_slot_push(arena, slot, item))
                return TP_VM_OOM;
            pc++;
            continue;
        }

        case TP_VM_PARSE_DEFERRED: {
            tp_slot_frame *slot = tp_slot_resolve(state, in->symbol);
            tp_vm_save *sv;
            if (slot == 0 || slot->count == 0) {
                pc = in->target;
                continue;
            }
            sv = tp_vm_save_push(&saves);
            if (sv == 0)
                return TP_VM_OOM;
            sv->kind       = (uint8_t)TP_SAVE_PARSE_DEFERRED;
            sv->call_depth = calls.depth;
            sv->target     = in->target; /* done_pc */
            sv->aux        = in->symbol; /* slot name */
            sv->aux2       = in->aux;    /* param_goal compact idx or TP_NO_INDEX */
            sv->aux3       = in->aux2;   /* template_rule_index */
            sv->saved_pos  = pc + 1u;    /* call_pc */
            sv->reps       = 0;
            if (sv->aux2 != TP_NO_INDEX) {
                tp_deferred_item item = slot->items[0];
                const tp_ir *pat = tp_param_instantiate(
                    arena, state->grammar, sv->aux3, item.text, item.text_len);
                if (pat == 0 ||
                    !tp_param_stack_push(arena, &state->parser->param_stacks[sv->aux2], pat))
                    return TP_VM_OOM;
            }
            pc++;
            continue;
        }

        case TP_VM_PARSE_DEFERRED_NEXT: {
            tp_vm_save *sv = tp_vm_save_top(&saves);
            tp_slot_frame *slot;
            if (sv->aux2 != TP_NO_INDEX)
                tp_param_stack_pop(&state->parser->param_stacks[sv->aux2]);
            sv->reps++;
            slot = tp_slot_resolve(state, sv->aux);
            if (slot != 0 && sv->reps < slot->count) {
                if (sv->aux2 != TP_NO_INDEX) {
                    tp_deferred_item item = slot->items[sv->reps];
                    const tp_ir *pat = tp_param_instantiate(
                        arena, state->grammar, sv->aux3, item.text, item.text_len);
                    if (pat == 0 ||
                        !tp_param_stack_push(arena, &state->parser->param_stacks[sv->aux2], pat))
                        return TP_VM_OOM;
                }
                pc = in->target;
                continue;
            }
            pc = sv->target;
            saves.depth--;
            continue;
        }

        default:
            goto fail;
        }

    fail_seq_check:
        if (state->recover != 0 && (in->flags & TP_BC_FLAG_SEQ_ITEM) != 0 &&
            state->position >= state->length &&
            state->position > state->recover_start) {
            if (!tp_vm_recover_insert(state, cur_sink))
                return TP_VM_OOM;
            pc++;
            continue;
        }

    fail:
        for (;;) {
            if (saves.depth > 0) {
                tp_vm_save *sv = tp_vm_save_top(&saves);
                if (sv->call_depth == calls.depth) {
                    switch ((tp_vm_save_kind)sv->kind) {
                    case TP_SAVE_CHOICE_MASK:
                        tp_slot_save_restore_pop(state);
                        state->parser->builder.count = sv->saved_count;
                        state->position              = sv->saved_pos;
                        if (cur_sink != 0)
                            cur_sink->count = sv->saved_sink;
                        tp_vm_held_reset(state, sv->saved_held);
                        state->content_end = sv->saved_content;
                        if (sv->remaining_mask != 0) {
                            uint32_t alt = tp_ctz64(sv->remaining_mask);
                            const tp_vm_choice *ch = &program->choices[sv->aux];
                            sv->remaining_mask &= (sv->remaining_mask - 1ULL);
                            if (!tp_slot_save_push(state)) {
                                state->recover = sv->outer_recover;
                                return TP_VM_OOM;
                            }
                            pc = program->choice_alts[ch->alt_start + alt];
                            goto resumed;
                        }
                        state->recover = sv->outer_recover;
                        saves.depth--;
                        continue;

                    case TP_SAVE_CHOICE_OPEN: {
                        const tp_vm_choice *ch = &program->choices[sv->aux];
                        uint32_t i = sv->reps + 1u;
                        tp_slot_save_restore_pop(state);
                        state->parser->builder.count = sv->saved_count;
                        state->position              = sv->saved_pos;
                        if (cur_sink != 0)
                            cur_sink->count = sv->saved_sink;
                        tp_vm_held_reset(state, sv->saved_held);
                        state->content_end = sv->saved_content;
                        while (i < ch->count) {
                            tp_ir *src = program->choice_sources[ch->alt_start + i];
                            if (src != 0 &&
                                !tp_choice_first_admits_fast(state->grammar, src,
                                                             state->input, state->length,
                                                             sv->aux2)) {
                                i++;
                                continue;
                            }
                            break;
                        }
                        if (i < ch->count) {
                            sv->reps = i;
                            if (!tp_slot_save_push(state)) {
                                state->recover = sv->outer_recover;
                                return TP_VM_OOM;
                            }
                            pc = program->choice_alts[ch->alt_start + i];
                            goto resumed;
                        }
                        state->recover = sv->outer_recover;
                        saves.depth--;
                        continue;
                    }

                    case TP_SAVE_OPT:
                        tp_slot_save_restore_pop(state);
                        state->parser->builder.count = sv->saved_count;
                        state->position              = sv->saved_pos;
                        if (cur_sink != 0)
                            cur_sink->count = sv->saved_sink;
                        tp_vm_held_reset(state, sv->saved_held);
                        state->content_end = sv->saved_content;
                        state->recover     = sv->outer_recover;
                        pc                 = sv->target;
                        saves.depth--;
                        goto resumed;

                    case TP_SAVE_REPEAT: {
                        uint32_t ok      = (sv->reps >= sv->aux);
                        uint32_t done_pc = sv->target;
                        tp_slot_save_restore_pop(state);
                        state->parser->builder.count = sv->saved_count;
                        state->position              = sv->saved_pos;
                        if (cur_sink != 0)
                            cur_sink->count = sv->saved_sink;
                        tp_vm_held_reset(state, sv->saved_held);
                        state->content_end = sv->saved_content;
                        state->recover     = sv->outer_recover;
                        saves.depth--;
                        if (ok) {
                            pc = done_pc;
                            goto resumed;
                        }
                        continue;
                    }

                    case TP_SAVE_GOAL:
                        state->active_goal = sv->aux;
                        saves.depth--;
                        continue;

                    case TP_SAVE_CONTEXT:
                        state->context = sv->aux;
                        saves.depth--;
                        continue;

                    case TP_SAVE_NO_EXTRAS:
                        state->no_extras = (int)sv->aux;
                        saves.depth--;
                        continue;

                    case TP_SAVE_RECOVER:
                        if (sv->step == 0) {
                            state->parser->builder.count = sv->saved_count;
                            state->position              = sv->saved_pos;
                            if (cur_sink != 0)
                                cur_sink->count = sv->saved_sink;
                            tp_vm_held_reset(state, sv->saved_held);
                            state->content_end   = sv->saved_content;
                            state->recover       = sv->ir;
                            state->recover_fired = 0;
                            state->recover_start = sv->saved_pos;
                            sv->step             = 1u;
                            pc                   = sv->target;
                            goto resumed;
                        }
                        state->recover       = sv->outer_recover;
                        state->recover_fired = (int)sv->aux;
                        state->recover_start = sv->aux2;
                        saves.depth--;
                        continue;

                    case TP_SAVE_DEFER:
                        saves.depth--;
                        continue;

                    case TP_SAVE_SEQ_STEP: {
                        uint32_t next_pc = sv->target;
                        saves.depth--;
                        if (state->recover != 0 &&
                            state->position >= state->length &&
                            state->position > state->recover_start) {
                            if (!tp_vm_recover_insert(state, cur_sink))
                                return TP_VM_OOM;
                            pc = next_pc;
                            goto resumed;
                        }
                        continue;
                    }

                    case TP_SAVE_PARSE_DEFERRED: {
                        tp_slot_frame *slot;
                        if (sv->aux2 != TP_NO_INDEX)
                            tp_param_stack_pop(&state->parser->param_stacks[sv->aux2]);
                        sv->reps++;
                        slot = tp_slot_resolve(state, sv->aux);
                        if (slot != 0 && sv->reps < slot->count) {
                            if (sv->aux2 != TP_NO_INDEX) {
                                tp_deferred_item item = slot->items[sv->reps];
                                const tp_ir *pat = tp_param_instantiate(
                                    arena, state->grammar, sv->aux3,
                                    item.text, item.text_len);
                                if (pat == 0 ||
                                    !tp_param_stack_push(
                                        arena, &state->parser->param_stacks[sv->aux2], pat))
                                    return TP_VM_OOM;
                            }
                            pc = sv->saved_pos;
                            goto resumed;
                        }
                        pc = sv->target;
                        saves.depth--;
                        goto resumed;
                    }
                    }
                }
            }

            if (calls.depth <= 1u)
                return TP_VM_FAIL;

            {
                tp_vm_call_frame *cf = tp_vm_call_at(&calls, calls.depth - 1u);
                tp_vm_sink *parent_sink = cf->sink;
                if (cf->slot_count > 0)
                    tp_slot_scope_pop(state->parser);
                state->parser->builder.count = cf->saved_count;
                state->position              = cf->saved_pos;
                if (parent_sink != 0)
                    parent_sink->count = cf->saved_sink;
                tp_vm_held_reset(state, cf->saved_held);
                state->content_end = cf->saved_content;
                if ((cf->flags & TP_CALL_MEMOABLE) != 0 &&
                    state->parser->diagnostics.count == cf->diag_before) {
                    tp_rule_slot entry = {
                        { cf->target, cf->memo_pos, state->active_goal,
                          state->context, cf->field, cf->alias },
                        TP_RULE_FAIL, 0, 0, 0 };
                    tp_rule_memo_store(&state->rule_memo,
                                       tp_rule_memo_probe(&state->rule_memo, &entry.key),
                                       &entry);
                }
                calls.depth--;
                cur_sink = parent_sink;
                if (state->recover != 0 &&
                    (cf->flags & TP_CALL_SEQ_ITEM) != 0 &&
                    state->position >= state->length &&
                    state->position > state->recover_start) {
                    if (!tp_vm_recover_insert(state, cur_sink))
                        return TP_VM_OOM;
                    pc = cf->return_pc;
                    goto resumed;
                }
            }
        }

    resumed:
        continue;
    }
}

/* ** Freeze the parser's node builder into an immutable tree. */
tinyparse_result tp_vm_freeze_tree(tinyparse_parser *parser,
                                     uint32_t root)
{
    tinyparse_tree *tree = (tinyparse_tree *)tp_alloc(
        parser->arena, sizeof *tree);
    if (tree == 0)
        return TINYPARSE_OUT_OF_MEMORY;
    tree->arena         = parser->arena;
    tree->interner      = &parser->grammar->interner;
    tree->nodes         = parser->builder.nodes;
    tree->node_count    = parser->builder.count;
    tree->node_capacity = parser->builder.capacity;
    tree->root          = root;
    parser->tree = tree;
    return TINYPARSE_OK;
}

/* ** Initialise a tp_vm_state for a fresh parse of `parser' over `program',
** building the token index and the (adaptive) rule memo. Factored out of
** tp_execute_vm so the generated recursive descent (W14-3) starts from
** byte-identical state. */
void tp_vm_state_init(tp_vm_state *state, tinyparse_parser *parser,
                      const tp_program *program)
{
    state->parser        = parser;
    state->grammar       = parser->grammar;
    state->program       = program;
    state->input         = parser->input;
    state->length        = parser->input_length;
    state->position      = 0;
    state->recover       = 0;
    state->recover_fired = 0;
    state->recover_start = 0;
    state->active_goal   = TP_NO_SYMBOL;
    state->context       = parser->context;
    state->no_extras     = 0;
    /* The held `attach: leading' trivia buffer starts empty; it grows lazily from
    ** parser->arena the first time a LEADING comment is scanned. */
    state->held          = 0;
    state->held_base     = 0;
    state->farthest      = 0;
    state->expected_count = 0;
    state->held_count    = 0;
    state->held_capacity = 0;
    state->content_end   = 0;
    /* Default: heap-allocate each rule's child sink (safe for the VM's relocatable
    ** frame stack). The generated stackless parser sets children_inline = 1 after
    ** init, since its segmented frame stack never relocates frames. */
    state->children_inline = 0;
    state->fast_peek       = 0;
    state->has_plugs       = (parser->engine != 0 && parser->engine->plug_count != 0) ? 1u : 0u;
    state->extras_plan     = 0;
    /* The baked extras scanner is OFF by default (the VM keeps its generic, goal-aware
    ** extras loop). The generated parser sets it after init (W17-2). */
    state->extras_match = 0;
    /* The per-position TOKEN memo is no longer consulted on the parse path (W16-GOAL:
    ** every caller passes 0 -- it churned the cache faster than it saved re-matches on
    ** a clean predictive parse). Leave it DISABLED (capacity 0) rather than allocating
    ** an input-scaled slot table the parse never reads. tp_token_match_memo still takes
    ** the parameter (and honours a live table) so the matcher's contract is unchanged;
    ** the parse simply never hands it one. */
    state->memo.slots    = 0;
    state->memo.live     = 0;
    state->memo.capacity = 0;
    state->memo.mask     = 0;
    state->memo.count    = 0;
    state->memo.arena    = parser->arena;
    tp_extras_memo_init(&state->extras_memo, parser->arena, parser->input_length);

    /* W17-CST: pre-size the CST node array from the input length. The node array
    ** grew by doubling from 32, and arenas never realloc in place, so each
    ** doubling COPIED every node already built -- the copy loop in
    ** tp_tree_builder_push and the memcpy it drives were a top profile slice. A real
    ** parse settles near one node per few input bytes, so reserving input_length/4
    ** up front (when the builder is still empty -- it is, this is the first push of
    ** the parse) absorbs essentially all the growth into one allocation. It is a
    ** pure capacity hint: the tree contents are byte-identical, only the realloc
    ** schedule changes. The reserve is skipped for an empty input and never shrinks
    ** an already-grown builder (the buffer-friendly resume path keeps its array). */
    if (parser->builder.capacity == 0 && parser->input_length >= 256u) {
        uint32_t want = parser->input_length / 2u;
        tp_node *nodes = (tp_node *)tp_alloc_raw(parser->builder.arena,
                                                 want * sizeof *nodes);
        if (nodes != 0) {
            parser->builder.nodes    = nodes;
            parser->builder.capacity = want;
        }
    }

    /* A grammar with no arena is a generated parser's static tables
    ** (tp_grammar_freeze): every cache below was built when it was generated, and
    ** the tables are read-only. */
    if (parser->grammar->arena != 0)
        tp_grammar_build_caches(parser->grammar);
    if (program != 0) {
        if (program->extras_plan != 0) {
            state->extras_plan = program->extras_plan;
        } else if (program->arena != 0 && parser->grammar->extra_count > 0) {
            tp_extras_plan *built = (tp_extras_plan *)tp_alloc(
                program->arena, sizeof *built);
            if (built != 0 &&
                tp_plan_build_extras(program->arena,
                                     (tp_extras_plan_spec){
                                         parser->grammar, -1, -1
                                     },
                                     built)) {
                ((tp_program *)program)->extras_plan = built;
                state->extras_plan = built;
            }
        }
        if (program->arena != 0 && !program->fast_attempted)
            tp_vm_build_fast((tp_program *)program, state->extras_plan);
    }

    /* The rule memo (W67) bounds PEG backtracking; scoped to this parse. It is
    ** dormant until the parse goes super-linear (see tp_vm_state), so a clean parse
    ** never pays for it. TINYPARSE_RULEMEMO=always forces it on from the first
    ** call (used by the differential to exercise the replay path); =off disables it. */
    tp_rule_memo_init(&state->rule_memo, parser->arena, parser->input_length);
    state->call_attempts = 0;
    state->memo_active   = 0;
    /* Threshold: a linear parse does O(input) attempts; this multiple of the input
    ** plus a fixed floor sits above a clean parse's count yet far below any
    ** pathological (super-linear) one, so the memo wakes early on a blowup without
    ** taxing the common case. */
    state->memo_threshold = parser->input_length * 32u + 65536u;
    if (parser->engine->vm_rule_memo_force == 1) {       /* always on */
        state->memo_active = 1;
        tp_rule_memo_ensure(&state->rule_memo);          /* build now: forced on */
        tp_extras_memo_ensure(&state->extras_memo);
    } else if (parser->engine->vm_rule_memo_force == 2) {/* off */
        state->memo_threshold = 0xFFFFFFFFu;
    }
}

/* ** Reset mutable parse state in place for a retry with `fast_peek = 0'
** after a speculative fast-peek parse ended in a syntax error. Performs zero
** arena allocations so tight memory grants never OOM on retry. */
void tp_vm_state_reset_retry(tp_vm_state *state, uint32_t root)
{
    tinyparse_parser *parser = state->parser;
    uint32_t i;

    parser->builder.count     = root + 1u;
    parser->diagnostics.count = 0;
    parser->slot_scope_count  = 0;
    parser->slot_save_count   = 0;
    if (parser->param_stacks != 0) {
        for (i = 0; i < state->grammar->param_goal_count; i++)
            parser->param_stacks[i].depth = 0;
    }

    state->position       = 0;
    state->recover        = 0;
    state->recover_fired  = 0;
    state->recover_start  = 0;
    state->active_goal    = TP_NO_SYMBOL;
    state->context        = parser->context;
    state->no_extras      = 0;
    state->held_base      = 0;
    state->held_count     = 0;
    state->farthest       = 0;
    state->expected_count = 0;
    state->content_end    = 0;
    state->fast_peek      = 0;
    state->call_attempts  = 0;
    if (parser->engine != 0 && parser->engine->vm_rule_memo_force != 1)
        state->memo_active = 0;

    if (state->extras_memo.marks != 0) {
        for (i = 0; i <= state->extras_memo.length; i++)
            state->extras_memo.marks[i] = 0;
    }
    if (state->rule_memo.live != 0) {
        for (i = 0; i < state->rule_memo.capacity; i++)
            state->rule_memo.live[i] = 0;
        state->rule_memo.count = 0;
    }
}

/* ** The grammar lowered for the parser's start symbol. The lowering is a pure
** function of (grammar, start symbol), so it is cached on the grammar and reused
** across parses; it comes from the grammar's (persistent) arena, not the parser's
** -- a parser's child arena is reset on parser_free, and a cache pointing into
** reset memory would dangle on the next parse. A grammar a generated parser
** carries as static tables (no arena) holds the program for its own start symbol;
** another start symbol is lowered into the parser's arena for this parse alone.
** NULL when the arena is spent. */
tp_program *tp_grammar_program(tinyparse_parser *parser)
{
    tinyparse_grammar *grammar = parser->grammar;
    tp_program *program;
    if (grammar->vm_program != 0 && grammar->vm_program_start == parser->start_symbol)
        return grammar->vm_program;
    if (grammar->arena == 0)
        return tp_compile_program(parser->arena, grammar, parser->start_symbol);
    program = tp_compile_program(grammar->arena, grammar, parser->start_symbol);
    if (program != 0) {
        grammar->vm_program       = program;
        grammar->vm_program_start = parser->start_symbol;
    }
    return program;
}

/* ** Run the compiled grammar over the buffered input via the bytecode VM -- the
** engine since W14-5. It pushes the Source node, parses the start body into the
** root's children through the VM dispatch loop, consumes trailing extras, links,
** and reports trailing/leftover input. The tree and diagnostics are byte-identical
** to the C-compiled parser's (mise run gate:cc-diff), anchored by the conformance suite. */
tinyparse_result tp_execute_vm(tinyparse_parser *parser)
{
    tp_vm_state         state;
    tp_program         *program;
    const tp_rule_def  *start;
    tp_vm_sink          children;
    uint32_t            root;
    int                 sig;
#ifdef TP_DEBUG_INTERN_GUARD
    /* W44 tripwire: no name may be interned during the parse. Snapshot the global
    ** call counter and assert at every return that it has not moved. */
    unsigned long       interns_before = tp_intern_call_count;
#define TP_GUARD_NO_INTERN() \
    assert(tp_intern_call_count == interns_before && \
           "W44: tp_intern called on the parse hot path")
#else
#define TP_GUARD_NO_INTERN() ((void)0)
#endif

    /* Locate the start rule, then lower the grammar. */
    {
        uint32_t i;
        start = 0;
        for (i = 0; i < parser->grammar->rule_count; i++)
            if (parser->grammar->rules[i].symbol == parser->start_symbol) {
                start = &parser->grammar->rules[i];
                break;
            }
    }
    if (start == 0) {
        tp_diag_error(&parser->diagnostics, "parse.no-start",
                      "error: start rule not found", 0, 0, "missing start rule");
        return TINYPARSE_SYNTAX_ERROR;
    }

    program = tp_grammar_program(parser);
    if (program == 0)
        return TINYPARSE_OUT_OF_MEMORY;
    tp_vm_state_init(&state, parser, program);
    /* tp_vm_stack stores frames in fixed-size segments that never relocate, so
    ** each CALL frame's inline children_storage stays at a stable address for the
    ** body's whole lifetime. */
    state.children_inline = 1;
    if (state.extras_plan != 0 && state.extras_plan->fast_peek_eligible &&
        parser->engine->plug_count == 0u)
        state.fast_peek = 1u;

    tp_vm_sink_init(&children, TP_NO_INDEX);
    children.parent = TP_NO_INDEX;   /* root: legacy full tp_vm_link_children pass */
    root = tp_tree_builder_push(&parser->builder, start->symbol, TP_NO_SYMBOL,
                                0, parser->input_length, TP_NO_INDEX);
    if (root == TP_NO_INDEX)
        return TINYPARSE_OUT_OF_MEMORY;

    sig = tp_vm_run(&state, program->start_program, &children,
                    TP_NO_SYMBOL, TP_NO_SYMBOL);
    if (sig == TP_VM_OOM)
        return TINYPARSE_OUT_OF_MEMORY;

    if (sig != TP_VM_MATCH_OK && state.fast_peek != 0) {
        tp_vm_state_reset_retry(&state, root);
        children.count = 0;
        sig = tp_vm_run(&state, program->start_program, &children,
                        TP_NO_SYMBOL, TP_NO_SYMBOL);
        if (sig == TP_VM_OOM)
            return TINYPARSE_OUT_OF_MEMORY;
    }

    if (sig != TP_VM_MATCH_OK) {
        tp_diag_error(&parser->diagnostics, "parse.syntax",
                      "error: unexpected input", tp_vm_error_position(&state),
                      tp_vm_error_position(&state) < parser->input_length
                          ? tp_vm_error_position(&state) + 1 : tp_vm_error_position(&state),
                      "parse failed here");
        if (!tp_vm_expected_help(&state))
            return TINYPARSE_OUT_OF_MEMORY;
        tp_vm_link_children(&parser->builder, root, &children);
        tp_vm_freeze_tree(parser, root);
        TP_GUARD_NO_INTERN();
        return TINYPARSE_SYNTAX_ERROR;
    }

    /* Trailing extras after the start rule, then drain any held `attach: leading'
    ** comment (an end-of-input doc comment with nothing following): this is a
    ** finalizer that opens no node, so the buffer must be flushed explicitly or the
    ** comment is stranded. */
    tp_vm_consume_extras(&state, &children);
    tp_vm_flush_held(&state, &children);

    tp_vm_link_children(&parser->builder, root, &children);
    parser->builder.nodes[root].end_byte = parser->input_length;

    if (state.position < parser->input_length) {
        tp_diag_error(&parser->diagnostics, "parse.trailing",
                      "error: unexpected trailing input", state.position,
                      state.position + 1, "unexpected here");
        tp_vm_freeze_tree(parser, root);
        TP_GUARD_NO_INTERN();
        return TINYPARSE_SYNTAX_ERROR;
    }

    TP_GUARD_NO_INTERN();
    return tp_vm_freeze_tree(parser, root);
}
#undef TP_GUARD_NO_INTERN

/* ** The buffer-friendly top-level item loop (W17-4). See the contract in
** internal.h. The generated <prefix>_run_chunk has already built the lowered
** program and called tp_vm_state_init + set depth_limit / extras_match /
** children_inline, so `state' is ready; here we only own the resumable top-level
** loop and the finalisation. The native generated parser cannot suspend mid-stack,
** so the ONLY suspension point is this loop's item boundary, where the C stack is
** empty.
**
** Byte-identity with one whole parse: the committed items live in the parser's
** builder and the persistent child sink (parser->bf_children); each call restores
** state->position from parser->bf_position and continues the same loop. An item is
** committed only when it completes strictly before the buffer end OR the input is
** complete, so no item is ever committed on a truncated buffer and then re-parsed
** differently. With input_complete set on the final chunk the loop runs the exact
** same finalisation (trailing extras, link, EOF/trailing check, freeze) as the
** whole-input driver, over the same items in the same order. */
/* ** Appends `text' to the help being built at out[*length] (out NULL: counts only). */
static void tp_vm_help_append(char *out, uint32_t *length, tinyparse_string text)
{
    uint32_t i;
    for (i = 0; i < text.length; i++) {
        if (out)
            out[*length] = (char)text.pointer[i];
        ++*length;
    }
}

/* ** Whether a kind's name reads as a word (identifier, kw_return) rather than the text of a
** literal token (`)`), which the help quotes. */
static int tp_vm_word_name(tinyparse_string name)
{
    uint8_t first = name.length ? name.pointer[0] : 0;
    return (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || first == '_';
}

/* ** Writes the help (measuring with out NULL): "expected A, B or C". */
static uint32_t tp_vm_help_text(const tp_vm_state *state, char *out)
{
    uint32_t length = 0, i;
    tp_vm_help_append(out, &length, tp_text("expected "));
    for (i = 0; i < state->expected_count; i++) {
        uint32_t         kind = state->expected[i];
        tinyparse_string name = kind == TP_VM_EXPECTED_END ? tp_text("end of input")
                              : tp_intern_name(&state->grammar->interner, kind);
        int              quoted = kind != TP_VM_EXPECTED_END && !tp_vm_word_name(name);
        if (i > 0)
            tp_vm_help_append(out, &length, tp_text(i + 1 == state->expected_count ? " or " : ", "));
        if (quoted)
            tp_vm_help_append(out, &length, tp_text("`"));
        tp_vm_help_append(out, &length, name);
        if (quoted)
            tp_vm_help_append(out, &length, tp_text("`"));
    }
    return length;
}

int tp_vm_expected_help(tp_vm_state *state)
{
    tp_diag_list *list = &state->parser->diagnostics;
    uint32_t      length;
    char         *text;
    if (state->expected_count == 0 || list->count == 0)
        return 1;
    length = tp_vm_help_text(state, 0);
    text   = (char *)tp_alloc_raw(list->arena, length);
    if (text == 0)
        return 0;
    tp_vm_help_text(state, text);
    list->items[list->count - 1].help.pointer = (const uint8_t *)text;
    list->items[list->count - 1].help.length  = length;
    return 1;
}

tinyparse_result tp_parser_chunk_loop(
    tp_vm_state *state,
    int (*item_fn)(tp_vm_state *, tp_vm_sink *, uint32_t, uint32_t),
    int has_eof, uint32_t min)
{
    tinyparse_parser *parser = state->parser;
    tp_vm_sink         *children = &parser->bf_children;
    uint32_t            reps;
    uint32_t            saved_recover_start;

    /* First activation on this parser: open the root node (spanning the whole
    ** input, extended on freeze) and reset the persistent child sink. The root is
    ** built once and kept across MORE returns. */
    if (!parser->bf_active) {
        uint32_t root = tp_tree_builder_push(&parser->builder, parser->start_symbol,
                                             TP_NO_SYMBOL, 0, parser->input_length,
                                             TP_NO_INDEX);
        if (root == TP_NO_INDEX)
            return TINYPARSE_OUT_OF_MEMORY;
        parser->bf_root           = root;
        parser->bf_position       = 0;
        parser->bf_children.items = 0;
        parser->bf_children.count = 0;
        parser->bf_children.capacity = 0;
        parser->bf_children.parent = TP_NO_INDEX; /* root: legacy link pass */
        parser->bf_active         = 1;
    }

    /* Resume at the saved boundary. The repeat count only gates the min bound; the
    ** committed items already in the sink are what matter for the tree. */
    state->position = parser->bf_position;
    reps = children->count;

    /* The top-level item loop. Each iteration mirrors one turn of the generated
    ** REPEAT: save the marks, parse one item, and on a terminating failure restore
    ** the marks. Recovery is disarmed inside, as in the repeat combinator. */
    saved_recover_start = state->recover_start;
    state->recover = 0;
    for (;;) {
        uint32_t mark_count = parser->builder.count;
        uint32_t mark_pos   = state->position;
        uint32_t mark_sink  = children->count;
        uint64_t mark_held  = tp_vm_held_mark(state);
        uint32_t mark_content = state->content_end;
        int      sig;

        /* The buffer-friendly boundary: before committing to a new item, if the
        ** cursor is already at the buffer end and more input may still come, the
        ** next item cannot be known to fit -- suspend here (the stack is empty) and
        ** ask for more. bf_position already names this item start. */
        if (!parser->input_complete && mark_pos >= parser->input_length) {
            parser->bf_position = mark_pos;
            return TINYPARSE_MORE;
        }

        sig = item_fn(state, children, TP_NO_SYMBOL, TP_NO_SYMBOL);
        if (sig == TP_VM_OOM)
            return TINYPARSE_OUT_OF_MEMORY;

        if (sig != TP_VM_MATCH_OK || state->position == mark_pos) {
            /* The item did not match (or made no progress): the repeat ends here.
            ** Roll the marks back to before the attempt. */
            parser->builder.count = mark_count;
            state->position       = mark_pos;
            children->count       = mark_sink;
            tp_vm_held_reset(state, mark_held);
            state->content_end    = mark_content;
            break;
        }

        /* The item matched and advanced. But if it consumed right up to the buffer
        ** end while input is still incomplete, the next bytes might have extended
        ** it (an identifier continuing, a list still open) -- so it is NOT yet safe
        ** to commit. Roll back to this item's start and ask for more. */
        if (!parser->input_complete && state->position >= parser->input_length) {
            parser->builder.count = mark_count;
            state->position       = mark_pos;
            children->count       = mark_sink;
            tp_vm_held_reset(state, mark_held);
            state->content_end    = mark_content;
            parser->bf_position   = mark_pos;
            return TINYPARSE_MORE;
        }

        /* Commit this item and continue. */
        reps++;
    }
    state->recover       = 0;
    state->recover_start = saved_recover_start;
    parser->bf_position  = state->position;

    /* More input may still arrive: hold off finalising. The repeat has consumed
    ** every item that fits; the next call (with more bytes, or input_complete) does
    ** the rest. We return MORE rather than freeze a partial tree. */
    if (!parser->input_complete)
        return TINYPARSE_MORE;

    /* Input is complete: finalise exactly as the whole-input driver does. */
    if (reps < min) {
        tp_diag_error(&parser->diagnostics, "parse.syntax",
                      "error: unexpected input", tp_vm_error_position(state),
                      tp_vm_error_position(state) < parser->input_length
                          ? tp_vm_error_position(state) + 1 : tp_vm_error_position(state),
                      "parse failed here");
        if (!tp_vm_expected_help(state))
            return TINYPARSE_OUT_OF_MEMORY;
        tp_vm_link_children(&parser->builder, parser->bf_root, children);
        tp_vm_freeze_tree(parser, parser->bf_root);
        return TINYPARSE_SYNTAX_ERROR;
    }

    /* Trailing extras after the last item, then the optional EOF. When the start
    ** body ends in EOF, tp_vm_do_eof consumes the trailing extras itself (exactly
    ** as the whole-input driver runs the SEQ's EOF child), so do not consume them
    ** twice; otherwise consume them here as the driver's tail does. */
    if (has_eof) {
        int sig = tp_vm_do_eof(state, children);
        if (sig == TP_VM_OOM)
            return TINYPARSE_OUT_OF_MEMORY;
        if (sig != TP_VM_MATCH_OK) {
            tp_diag_error(&parser->diagnostics, "parse.syntax",
                          "error: unexpected input", tp_vm_error_position(state),
                          tp_vm_error_position(state) < parser->input_length
                              ? tp_vm_error_position(state) + 1 : tp_vm_error_position(state),
                          "parse failed here");
            if (!tp_vm_expected_help(state))
                return TINYPARSE_OUT_OF_MEMORY;
            tp_vm_link_children(&parser->builder, parser->bf_root, children);
            tp_vm_freeze_tree(parser, parser->bf_root);
            return TINYPARSE_SYNTAX_ERROR;
        }
    } else {
        tp_vm_consume_extras(state, children);
        tp_vm_flush_held(state, children); /* drain a stranded end-of-input doc comment */
    }

    tp_vm_link_children(&parser->builder, parser->bf_root, children);
    parser->builder.nodes[parser->bf_root].end_byte = parser->input_length;

    if (state->position < parser->input_length) {
        tp_diag_error(&parser->diagnostics, "parse.trailing",
                      "error: unexpected trailing input", state->position,
                      state->position + 1, "unexpected here");
        tp_vm_freeze_tree(parser, parser->bf_root);
        return TINYPARSE_SYNTAX_ERROR;
    }

    return tp_vm_freeze_tree(parser, parser->bf_root);
}

/* ** Slow-path arena spill for the stackless call stack (depths >= 64). Each
** segment is a fixed-size block of TP_STACKLESS_FRAME_SEG_SIZE frames allocated
** from the parse arena, so existing frame addresses never relocate. */
tp_stackless_frame *tp_stackless_frame_push_slow(tp_stackless_stack *stack)
{
    uint32_t offset  = stack->frame_depth - TP_STACKLESS_INLINE_FRAMES;
    uint32_t segment = offset >> TP_STACKLESS_FRAME_SEG_SHIFT;
    if (segment >= stack->frame_segment_count) {
        tp_stackless_frame *block;
        if (segment >= stack->frame_segment_capacity) {
            uint32_t             next = stack->frame_segment_capacity
                ? stack->frame_segment_capacity * 2u : 16u;
            tp_stackless_frame **grown = (tp_stackless_frame **)tp_alloc_raw(
                stack->state->parser->arena, next * sizeof *grown);
            uint32_t i;
            if (grown == 0)
                return 0;
            for (i = 0; i < stack->frame_segment_count; i++)
                grown[i] = stack->frame_segments[i];
            stack->frame_segments         = grown;
            stack->frame_segment_capacity = next;
        }
        block = (tp_stackless_frame *)tp_alloc_raw(
            stack->state->parser->arena, TP_STACKLESS_FRAME_SEG_SIZE * sizeof *block);
        if (block == 0)
            return 0;
        stack->frame_segments[stack->frame_segment_count++] = block;
    }
    stack->frame_depth++;
    return &stack->frame_segments[segment][offset & TP_STACKLESS_FRAME_SEG_MASK];
}

/* ** Slow-path arena spill for the stackless savepoint stack (depths >= 128). */
tp_stackless_save *tp_stackless_save_push_slow(tp_stackless_stack *stack)
{
    uint32_t offset  = stack->save_depth - TP_STACKLESS_INLINE_SAVES;
    uint32_t segment = offset >> TP_STACKLESS_SAVE_SEG_SHIFT;
    if (segment >= stack->save_segment_count) {
        tp_stackless_save *block;
        if (segment >= stack->save_segment_capacity) {
            uint32_t            next = stack->save_segment_capacity
                ? stack->save_segment_capacity * 2u : 16u;
            tp_stackless_save **grown = (tp_stackless_save **)tp_alloc_raw(
                stack->state->parser->arena, next * sizeof *grown);
            uint32_t i;
            if (grown == 0)
                return 0;
            for (i = 0; i < stack->save_segment_count; i++)
                grown[i] = stack->save_segments[i];
            stack->save_segments         = grown;
            stack->save_segment_capacity = next;
        }
        block = (tp_stackless_save *)tp_alloc_raw(
            stack->state->parser->arena, TP_STACKLESS_SAVE_SEG_SIZE * sizeof *block);
        if (block == 0)
            return 0;
        stack->save_segments[stack->save_segment_count++] = block;
    }
    stack->save_depth++;
    return &stack->save_segments[segment][offset & TP_STACKLESS_SAVE_SEG_MASK];
}
